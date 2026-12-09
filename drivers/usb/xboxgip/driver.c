/*
 * PROJECT:     ReactOS Game Controller Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Gaming Input Protocol driver: filter setup and transport I/O
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "xboxgip.h"

#define NDEBUG
#include <debug.h>

#define GIP_STOP_POLL_MS  50

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD GipEvtDeviceAdd;
static EVT_WDF_DEVICE_D0_ENTRY GipEvtD0Entry;
static EVT_WDF_DEVICE_D0_EXIT GipEvtD0Exit;
static EVT_WDF_DEVICE_SELF_MANAGED_IO_INIT GipEvtSelfManagedIoInit;
static EVT_WDF_DEVICE_SELF_MANAGED_IO_FLUSH GipEvtSelfManagedIoFlush;
static EVT_WDF_OBJECT_CONTEXT_CLEANUP GipEvtDeviceCleanup;
static EVT_WDF_TIMER GipEvtTimer;
static EVT_WDF_REQUEST_COMPLETION_ROUTINE GipEvtReadComplete;
static EVT_WDF_REQUEST_COMPLETION_ROUTINE GipEvtSendComplete;

#ifdef ALLOC_PRAGMA
#pragma alloc_text(INIT, DriverEntry)
#endif

/* Numbers the devices for the HID children's instance ids */
static LONG GipBusCount;

ULONGLONG
NTAPI
GipNow(VOID)
{
    return KeQueryInterruptTime() / 10000;
}

static
VOID
NTAPI
GipEvtSendComplete(
    _In_ WDFREQUEST Request,
    _In_ WDFIOTARGET Target,
    _In_ PWDF_REQUEST_COMPLETION_PARAMS Params,
    _In_ WDFCONTEXT Context)
{
    UNREFERENCED_PARAMETER(Target);
    UNREFERENCED_PARAMETER(Context);

    if (!NT_SUCCESS(Params->IoStatus.Status))
        DPRINT1("Send failed 0x%08lx\n", Params->IoStatus.Status);

    WdfObjectDelete(Request);
}

/**
 * @brief
 * Sends the queued messages to the transport, each behind an empty link header.
 */
VOID
NTAPI
GipFlushOutbox(
    _In_ PGIP_BUS Bus,
    _In_ PGIP_OUTBOX Outbox)
{
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDFREQUEST Request;
    WDFMEMORY Memory;
    PUCHAR Buffer;
    ULONG Index;
    NTSTATUS Status;

    for (Index = 0; Index < Outbox->Count; Index++)
    {
        WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
        Attributes.ParentObject = Bus->Device;
        Status = WdfRequestCreate(&Attributes, Bus->Lower, &Request);
        if (!NT_SUCCESS(Status))
            continue;

        WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
        Attributes.ParentObject = Request;
        Status = WdfMemoryCreate(&Attributes, NonPagedPoolNx, GIP_POOL_TAG,
                                 GIP_LINK_HEADER + Outbox->Length[Index], &Memory, (PVOID *)&Buffer);
        if (NT_SUCCESS(Status))
        {
            RtlZeroMemory(Buffer, GIP_LINK_HEADER);
            RtlCopyMemory(Buffer + GIP_LINK_HEADER, Outbox->Data[Index], Outbox->Length[Index]);
            Status = WdfIoTargetFormatRequestForIoctl(Bus->Lower, Request, GIP_IOCTL_SEND, Memory, NULL, NULL, NULL);
        }

        if (NT_SUCCESS(Status))
        {
            WdfRequestSetCompletionRoutine(Request, GipEvtSendComplete, Bus);
            if (WdfRequestSend(Request, Bus->Lower, WDF_NO_SEND_OPTIONS))
                continue;
        }

        WdfObjectDelete(Request);
    }

    Outbox->Count = 0;
}

/**
 * @brief
 * Puts one receive request back on the transport. Returns FALSE if it is not
 * pending afterwards.
 */
static
BOOLEAN
NTAPI
GipPostRead(
    _In_ PGIP_BUS Bus,
    _In_ ULONG Slot)
{
    WDF_REQUEST_REUSE_PARAMS Reuse;
    WDFREQUEST Request = Bus->Reads[Slot];
    NTSTATUS Status;

    if (Bus->Stopping)
        return FALSE;

    WDF_REQUEST_REUSE_PARAMS_INIT(&Reuse, WDF_REQUEST_REUSE_NO_FLAGS, STATUS_SUCCESS);
    Status = WdfRequestReuse(Request, &Reuse);
    if (!NT_SUCCESS(Status))
        return FALSE;

    Status = WdfIoTargetFormatRequestForIoctl(Bus->Lower, Request, GIP_IOCTL_RECEIVE,
                                              NULL, NULL, Bus->ReadBuffers[Slot], NULL);
    if (!NT_SUCCESS(Status))
        return FALSE;

    WdfRequestSetCompletionRoutine(Request, GipEvtReadComplete, Bus);
    return WdfRequestSend(Request, Bus->Lower, WDF_NO_SEND_OPTIONS);
}

static
VOID
NTAPI
GipReadEnded(
    _In_ PGIP_BUS Bus)
{
    if (InterlockedDecrement(&Bus->ReadsPending) == 0)
        KeSetEvent(&Bus->ReadsDone, IO_NO_INCREMENT, FALSE);
}

static
VOID
NTAPI
GipEvtReadComplete(
    _In_ WDFREQUEST Request,
    _In_ WDFIOTARGET Target,
    _In_ PWDF_REQUEST_COMPLETION_PARAMS Params,
    _In_ WDFCONTEXT Context)
{
    PGIP_BUS Bus = Context;
    PUCHAR Buffer;
    size_t Size;
    ULONG Slot;

    UNREFERENCED_PARAMETER(Target);

    for (Slot = 0; Slot < GIP_PENDING_READS; Slot++)
    {
        if (Bus->Reads[Slot] == Request)
            break;
    }

    if (Slot == GIP_PENDING_READS)
        return;

    if (!NT_SUCCESS(Params->IoStatus.Status))
    {
        if (Params->IoStatus.Status != STATUS_CANCELLED)
            DPRINT1("Receive failed 0x%08lx\n", Params->IoStatus.Status);

        GipReadEnded(Bus);
        return;
    }

    Buffer = WdfMemoryGetBuffer(Bus->ReadBuffers[Slot], &Size);
    GipProcessPacket(Bus, Buffer, min(Size, Params->IoStatus.Information));

    if (!GipPostRead(Bus, Slot))
        GipReadEnded(Bus);
}

static
NTSTATUS
NTAPI
GipCreateReads(
    _In_ PGIP_BUS Bus)
{
    WDF_OBJECT_ATTRIBUTES Attributes;
    ULONG Slot;
    NTSTATUS Status;

    for (Slot = 0; Slot < GIP_PENDING_READS; Slot++)
    {
        WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
        Attributes.ParentObject = Bus->Device;
        Status = WdfRequestCreate(&Attributes, Bus->Lower, &Bus->Reads[Slot]);
        if (!NT_SUCCESS(Status))
            return Status;

        WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
        Attributes.ParentObject = Bus->Reads[Slot];
        Status = WdfMemoryCreate(&Attributes, NonPagedPoolNx, GIP_POOL_TAG, GIP_RECEIVE_SIZE,
                                 &Bus->ReadBuffers[Slot], NULL);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Keeps eight receives pending on the transport for as long as the device exists,
 * power changes included, so the power off notice always finds one.
 */
static
NTSTATUS
NTAPI
GipEvtSelfManagedIoInit(
    _In_ WDFDEVICE Device)
{
    PGIP_BUS Bus = GipBusGet(Device);
    ULONG Slot;

    Bus->Stopping = FALSE;
    KeClearEvent(&Bus->ReadsDone);

    for (Slot = 0; Slot < GIP_PENDING_READS; Slot++)
    {
        InterlockedIncrement(&Bus->ReadsPending);
        if (!GipPostRead(Bus, Slot))
            GipReadEnded(Bus);
    }

    return STATUS_SUCCESS;
}

static
VOID
NTAPI
GipEvtSelfManagedIoFlush(
    _In_ WDFDEVICE Device)
{
    PGIP_BUS Bus = GipBusGet(Device);
    LARGE_INTEGER Poll;
    ULONG Slot;

    Bus->Stopping = TRUE;
    if (Bus->ReadsPending == 0)
        return;

    /* A completion may repost just before it sees the flag, so cancel until all are back */
    Poll.QuadPart = -10000LL * GIP_STOP_POLL_MS;
    do
    {
        for (Slot = 0; Slot < GIP_PENDING_READS; Slot++)
            WdfRequestCancelSentRequest(Bus->Reads[Slot]);
    } while (KeWaitForSingleObject(&Bus->ReadsDone, Executive, KernelMode, FALSE, &Poll) == STATUS_TIMEOUT);
}

static
NTSTATUS
NTAPI
GipEvtD0Entry(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE PreviousState)
{
    UNREFERENCED_PARAMETER(PreviousState);

    WdfTimerStart(GipBusGet(Device)->Timer, WDF_REL_TIMEOUT_IN_MS(GIP_TICK_MS));
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
GipEvtD0Exit(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE TargetState)
{
    UNREFERENCED_PARAMETER(TargetState);

    WdfTimerStop(GipBusGet(Device)->Timer, TRUE);
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
GipEvtTimer(
    _In_ WDFTIMER Timer)
{
    GipProcessDevice(GipBusGet(WdfTimerGetParentObject(Timer)));
}

static
VOID
NTAPI
GipEvtDeviceCleanup(
    _In_ WDFOBJECT Object)
{
    PGIP_BUS Bus = GipBusGet(Object);
    ULONG Index;

    for (Index = 0; Index < GIP_MAX_CLIENTS; Index++)
    {
        if (Bus->Clients[Index].Assembly != NULL)
        {
            ExFreePoolWithTag(Bus->Clients[Index].Assembly, GIP_POOL_TAG);
            Bus->Clients[Index].Assembly = NULL;
        }
    }
}

static
NTSTATUS
NTAPI
GipEvtDeviceAdd(
    _In_ WDFDRIVER Driver,
    _Inout_ PWDFDEVICE_INIT DeviceInit)
{
    WDF_PNPPOWER_EVENT_CALLBACKS PnpPower;
    WDF_CHILD_LIST_CONFIG ChildConfig;
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDF_TIMER_CONFIG TimerConfig;
    WDFDEVICE Device;
    PGIP_BUS Bus;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Driver);

    WdfFdoInitSetFilter(DeviceInit);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&PnpPower);
    PnpPower.EvtDeviceD0Entry = GipEvtD0Entry;
    PnpPower.EvtDeviceD0Exit = GipEvtD0Exit;
    PnpPower.EvtDeviceSelfManagedIoInit = GipEvtSelfManagedIoInit;
    PnpPower.EvtDeviceSelfManagedIoFlush = GipEvtSelfManagedIoFlush;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &PnpPower);

    WDF_CHILD_LIST_CONFIG_INIT(&ChildConfig, sizeof(GIP_CHILD_ID), GipEvtChildCreate);
    WdfFdoInitSetDefaultChildListConfig(DeviceInit, &ChildConfig, WDF_NO_OBJECT_ATTRIBUTES);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, GIP_BUS);
    Attributes.EvtCleanupCallback = GipEvtDeviceCleanup;

    Status = WdfDeviceCreate(&DeviceInit, &Attributes, &Device);
    if (!NT_SUCCESS(Status))
        return Status;

    Bus = GipBusGet(Device);
    Bus->Device = Device;
    Bus->Lower = WdfDeviceGetIoTarget(Device);
    Bus->Index = (ULONG)(InterlockedIncrement(&GipBusCount) - 1) & 0xFF;
    Bus->SystemSequence = 1;
    Bus->SecuritySequence = 1;
    KeInitializeSpinLock(&Bus->Lock);
    KeInitializeEvent(&Bus->ReadsDone, NotificationEvent, FALSE);

    Status = GipCreateReads(Bus);
    if (!NT_SUCCESS(Status))
        return Status;

    WDF_TIMER_CONFIG_INIT_PERIODIC(&TimerConfig, GipEvtTimer, GIP_TICK_MS);
    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.ParentObject = Device;
    return WdfTimerCreate(&TimerConfig, &Attributes, &Bus->Timer);
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG Config;

    WDF_DRIVER_CONFIG_INIT(&Config, GipEvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &Config, WDF_NO_HANDLE);
}
