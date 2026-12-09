/*
 * PROJECT:     ReactOS Game Controller Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Xbox peripherals USB transport: driver and device setup
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "dc1ctrl.h"

#include <initguid.h>

#define NDEBUG
#include <debug.h>

/* {020BC73C-0DCA-4EE3-96D5-AB006ADA5938} */
DEFINE_GUID(GUID_DEVINTERFACE_DC1_CONTROLLER,
            0x020BC73C, 0x0DCA, 0x4EE3, 0x96, 0xD5, 0xAB, 0x00, 0x6A, 0xDA, 0x59, 0x38);

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD DccEvtDeviceAdd;
static EVT_WDF_DEVICE_PREPARE_HARDWARE DccEvtPrepareHardware;
static EVT_WDF_DEVICE_RELEASE_HARDWARE DccEvtReleaseHardware;
static EVT_WDF_DEVICE_D0_ENTRY DccEvtD0Entry;
static EVT_WDF_DEVICE_D0_EXIT DccEvtD0Exit;
static EVT_WDF_DEVICE_SELF_MANAGED_IO_INIT DccEvtSelfManagedIoInit;
static EVT_WDF_DEVICE_SELF_MANAGED_IO_RESTART DccEvtSelfManagedIoRestart;
static EVT_WDF_DEVICE_SELF_MANAGED_IO_SUSPEND DccEvtSelfManagedIoSuspend;
static EVT_WDF_OBJECT_CONTEXT_CLEANUP DccEvtDeviceCleanup;
static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL DccEvtIoDeviceControl;
static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL DccEvtIoSend;

#ifdef ALLOC_PRAGMA
#pragma alloc_text(INIT, DriverEntry)
#endif

/* Every transport instance, so one device id is only served once */
static LIST_ENTRY DccDevices;
static KSPIN_LOCK DccDevicesLock;

VOID
NTAPI
DccListDevice(
    _In_ PDCC_DEVICE Context)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&DccDevicesLock, &OldIrql);
    if (!Context->Listed)
    {
        InsertTailList(&DccDevices, &Context->Link);
        Context->Listed = TRUE;
    }
    KeReleaseSpinLock(&DccDevicesLock, OldIrql);
}

VOID
NTAPI
DccUnlistDevice(
    _In_ PDCC_DEVICE Context)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&DccDevicesLock, &OldIrql);
    if (Context->Listed)
    {
        RemoveEntryList(&Context->Link);
        Context->Listed = FALSE;
    }
    KeReleaseSpinLock(&DccDevicesLock, OldIrql);
}

BOOLEAN
NTAPI
DccIsIdClaimedElsewhere(
    _In_ PDCC_DEVICE Context,
    _In_ ULONGLONG DeviceId)
{
    PLIST_ENTRY Entry;
    PDCC_DEVICE Other;
    BOOLEAN Claimed = FALSE;
    KIRQL OldIrql;

    KeAcquireSpinLock(&DccDevicesLock, &OldIrql);
    for (Entry = DccDevices.Flink; Entry != &DccDevices; Entry = Entry->Flink)
    {
        Other = CONTAINING_RECORD(Entry, DCC_DEVICE, Link);
        if (Other != Context && Other->DeviceId == DeviceId)
        {
            Claimed = TRUE;
            break;
        }
    }
    KeReleaseSpinLock(&DccDevicesLock, OldIrql);

    return Claimed;
}

static
NTSTATUS
NTAPI
DccEvtPrepareHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesRaw,
    _In_ WDFCMRESLIST ResourcesTranslated)
{
    PDCC_DEVICE Context = DccDeviceGet(Device);
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(ResourcesRaw);
    UNREFERENCED_PARAMETER(ResourcesTranslated);

    if (Context->Configured)
        return STATUS_SUCCESS;

    Status = DccConfigureUsbDevice(Context);
    if (!NT_SUCCESS(Status))
        DPRINT1("USB configuration failed 0x%08lx\n", Status);

    return Status;
}

static
NTSTATUS
NTAPI
DccEvtReleaseHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesTranslated)
{
    PDCC_DEVICE Context = DccDeviceGet(Device);

    UNREFERENCED_PARAMETER(ResourcesTranslated);

    DccUnlistDevice(Context);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
DccEvtD0Entry(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE PreviousState)
{
    PDCC_DEVICE Context = DccDeviceGet(Device);
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(PreviousState);

    InterlockedExchange(&Context->IoState, DCC_IO_STARTING);

    /* The device starts every power up from a clean port */
    Status = WdfUsbTargetDeviceResetPortSynchronously(Context->UsbDevice);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Port reset failed 0x%08lx\n", Status);
        return Status;
    }

    Status = DccStartPipes(Context);
    if (!NT_SUCCESS(Status))
        return Status;

    WdfIoQueueStart(Context->SendQueue);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
DccEvtD0Exit(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE TargetState)
{
    PDCC_DEVICE Context = DccDeviceGet(Device);

    UNREFERENCED_PARAMETER(TargetState);

    DccStopPipes(Context);
    WdfIoQueuePurgeSynchronously(Context->SendQueue);
    InterlockedExchange(&Context->IoState, DCC_IO_STOPPED);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
DccEvtSelfManagedIoInit(
    _In_ WDFDEVICE Device)
{
    InterlockedExchange(&DccDeviceGet(Device)->IoState, DCC_IO_RUNNING);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
DccEvtSelfManagedIoRestart(
    _In_ WDFDEVICE Device)
{
    InterlockedExchange(&DccDeviceGet(Device)->IoState, DCC_IO_RUNNING);
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Reports the device as gone to the protocol driver and gives it a moment to send
 * the power off command while the pipes still run.
 */
static
NTSTATUS
NTAPI
DccEvtSelfManagedIoSuspend(
    _In_ WDFDEVICE Device)
{
    PDCC_DEVICE Context = DccDeviceGet(Device);
    LARGE_INTEGER Timeout;

    if (!Context->Listed || Context->Duplicate)
    {
        InterlockedExchange(&Context->IoState, DCC_IO_SUSPENDING);
        return STATUS_SUCCESS;
    }

    KeClearEvent(&Context->PowerOffSent);
    InterlockedExchangePointer((PVOID *)&Context->PowerOffSend, NULL);
    InterlockedExchange(&Context->IoState, DCC_IO_SUSPENDING);

    DccSendBye(Context);

    Timeout.QuadPart = -10000LL * DCC_STOP_TIMEOUT_MS;
    if (KeWaitForSingleObject(&Context->PowerOffSent, Executive, KernelMode, FALSE, &Timeout) == STATUS_TIMEOUT)
        DPRINT1("Device was not switched off before power down\n");

    return STATUS_SUCCESS;
}

static
VOID
NTAPI
DccEvtDeviceCleanup(
    _In_ WDFOBJECT Object)
{
    DccUnlistDevice(DccDeviceGet(Object));
}

static
VOID
NTAPI
DccEvtIoDeviceControl(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputBufferLength,
    _In_ size_t InputBufferLength,
    _In_ ULONG IoControlCode)
{
    PDCC_DEVICE Context = DccQueueGet(Queue)->Owner;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(OutputBufferLength);

    switch (IoControlCode)
    {
        case DCC_IOCTL_RECEIVE:
            Status = WdfRequestForwardToIoQueue(Request, Context->ReceiveQueue);
            if (NT_SUCCESS(Status))
                return;
            break;

        case DCC_IOCTL_SEND:
            Status = WdfRequestForwardToIoQueue(Request, Context->SendQueue);
            if (NT_SUCCESS(Status))
                return;
            break;

        case DCC_IOCTL_AUDIO_ENABLE:
            /* Isochronous audio is not carried by this transport */
            Status = (InputBufferLength < sizeof(ULONG)) ? STATUS_INVALID_PARAMETER : STATUS_NOT_SUPPORTED;
            break;

        case DCC_IOCTL_TEST:
            Status = STATUS_SUCCESS;
            break;

        default:
            Status = STATUS_INVALID_DEVICE_REQUEST;
            break;
    }

    WdfRequestComplete(Request, Status);
}

static
VOID
NTAPI
DccEvtIoSend(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputBufferLength,
    _In_ size_t InputBufferLength,
    _In_ ULONG IoControlCode)
{
    PDCC_DEVICE Context = DccQueueGet(Queue)->Owner;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(InputBufferLength);
    UNREFERENCED_PARAMETER(IoControlCode);

    Status = DccProcessSendRequest(Context, Request);
    if (Status != STATUS_PENDING)
        WdfRequestComplete(Request, Status);
}

static
NTSTATUS
NTAPI
DccCreateQueue(
    _In_ PDCC_DEVICE Context,
    _In_ WDF_IO_QUEUE_DISPATCH_TYPE Dispatch,
    _In_ BOOLEAN IsDefault,
    _In_opt_ PFN_WDF_IO_QUEUE_IO_DEVICE_CONTROL Handler,
    _Out_ WDFQUEUE *Queue)
{
    WDF_IO_QUEUE_CONFIG Config;
    WDF_OBJECT_ATTRIBUTES Attributes;
    NTSTATUS Status;

    if (IsDefault)
        WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&Config, Dispatch);
    else
        WDF_IO_QUEUE_CONFIG_INIT(&Config, Dispatch);

    Config.PowerManaged = WdfFalse;
    Config.EvtIoDeviceControl = Handler;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, DCC_QUEUE);
    Status = WdfIoQueueCreate(Context->Device, &Config, &Attributes, Queue);
    if (!NT_SUCCESS(Status))
        return Status;

    DccQueueGet(*Queue)->Owner = Context;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
DccEvtDeviceAdd(
    _In_ WDFDRIVER Driver,
    _Inout_ PWDFDEVICE_INIT DeviceInit)
{
    WDF_PNPPOWER_EVENT_CALLBACKS PnpPower;
    WDF_OBJECT_ATTRIBUTES Attributes;
    PDCC_DEVICE Context;
    WDFQUEUE DefaultQueue;
    WDFDEVICE Device;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Driver);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&PnpPower);
    PnpPower.EvtDevicePrepareHardware = DccEvtPrepareHardware;
    PnpPower.EvtDeviceReleaseHardware = DccEvtReleaseHardware;
    PnpPower.EvtDeviceD0Entry = DccEvtD0Entry;
    PnpPower.EvtDeviceD0Exit = DccEvtD0Exit;
    PnpPower.EvtDeviceSelfManagedIoInit = DccEvtSelfManagedIoInit;
    PnpPower.EvtDeviceSelfManagedIoRestart = DccEvtSelfManagedIoRestart;
    PnpPower.EvtDeviceSelfManagedIoSuspend = DccEvtSelfManagedIoSuspend;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &PnpPower);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, DCC_DEVICE);
    Attributes.EvtCleanupCallback = DccEvtDeviceCleanup;

    Status = WdfDeviceCreate(&DeviceInit, &Attributes, &Device);
    if (!NT_SUCCESS(Status))
        return Status;

    Context = DccDeviceGet(Device);
    Context->Device = Device;
    Context->IoState = DCC_IO_STOPPED;
    InitializeListHead(&Context->Link);
    KeInitializeEvent(&Context->PowerOffSent, NotificationEvent, FALSE);

    Status = DccCreateQueue(Context, WdfIoQueueDispatchParallel, TRUE, DccEvtIoDeviceControl, &DefaultQueue);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = DccCreateQueue(Context, WdfIoQueueDispatchManual, FALSE, NULL, &Context->ReceiveQueue);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = DccCreateQueue(Context, WdfIoQueueDispatchSequential, FALSE, DccEvtIoSend, &Context->SendQueue);
    if (!NT_SUCCESS(Status))
        return Status;

    return WdfDeviceCreateDeviceInterface(Device, &GUID_DEVINTERFACE_DC1_CONTROLLER, NULL);
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG Config;

    InitializeListHead(&DccDevices);
    KeInitializeSpinLock(&DccDevicesLock);

    WDF_DRIVER_CONFIG_INIT(&Config, DccEvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &Config, WDF_NO_HANDLE);
}
