/*
 * PROJECT:     ReactOS Game Controller Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Xbox 360 common controller driver entry, PnP and power
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "xusb22.h"
#include <ntstrsafe.h>

#define NDEBUG
#include <debug.h>

/* Pool tag the framework stamps on its own allocations for this driver */
#define XUSB_WDF_POOL_TAG 'CANX'

/* {EC87F1E3-C13B-4100-B5F7-8B84D54260CB}, opened by XInput */
static const GUID XusbInterfaceGuid =
    {0xEC87F1E3, 0xC13B, 0x4100, {0xB5, 0xF7, 0x8B, 0x84, 0xD5, 0x42, 0x60, 0xCB}};

/* GUID_BUS_TYPE_USB */
static const GUID XusbUsbBusType =
    {0x9D7DEBBC, 0xC85D, 0x11D1, {0x9E, 0xB4, 0x00, 0x60, 0x08, 0xC3, 0xA1, 0x9A}};

/* USB_BUS_INTERFACE_USBDI_GUID */
static const GUID XusbUsbdiInterface =
    {0xB1A96A13, 0x3DE0, 0x4574, {0x9B, 0x01, 0xC0, 0x8F, 0xEA, 0xB3, 0x18, 0xD6}};

#define XUSB_IOCTL_SYSTEM_BUTTON   0x8000E384
#define XUSB_IOCTL_UNFILTERED      0x8000E388
#define XUSB_SYSTEM_BUTTON_OUTPUT  12

XUSB_GLOBALS XusbGlobals;

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD XusbEvtDeviceAdd;
static EVT_WDF_DRIVER_UNLOAD XusbEvtDriverUnload;
static EVT_WDF_DEVICE_PREPARE_HARDWARE XusbEvtPrepareHardware;
static EVT_WDF_DEVICE_RELEASE_HARDWARE XusbEvtReleaseHardware;
static EVT_WDF_DEVICE_D0_ENTRY_POST_INTERRUPTS_ENABLED XusbEvtD0Entry;
static EVT_WDF_DEVICE_D0_EXIT_PRE_INTERRUPTS_DISABLED XusbEvtD0Exit;
static EVT_WDF_DEVICE_SURPRISE_REMOVAL XusbEvtSurpriseRemoval;
static EVT_WDF_DEVICE_SELF_MANAGED_IO_FLUSH XusbEvtSelfManagedIoFlush;
static EVT_WDF_OBJECT_CONTEXT_CLEANUP XusbEvtDeviceCleanup;
static EVT_WDF_OBJECT_CONTEXT_DESTROY XusbEvtDeviceDestroy;
static EVT_WDF_IO_IN_CALLER_CONTEXT XusbEvtIoInCallerContext;
static DRIVER_CANCEL XusbSystemButtonCancel;

#ifdef ALLOC_PRAGMA
#pragma alloc_text(INIT, DriverEntry)
#endif

/**
 * @brief
 * Returns the player slot of a pad, claiming the lowest free one if it has none.
 */
UCHAR
NTAPI
XusbGetPort(
    _In_ PXUSB_PAD Pad)
{
    UCHAR Port = XUSB_NO_PORT;
    UCHAR Slot;
    KIRQL Irql;

    KeAcquireSpinLock(&XusbGlobals.Lock, &Irql);

    for (Slot = 0; Slot < XUSB_MAX_PORTS; Slot++)
    {
        if (XusbGlobals.Ports[Slot] == Pad)
        {
            Port = Slot;
            break;
        }
    }

    for (Slot = 0; Port == XUSB_NO_PORT && Slot < XUSB_MAX_PORTS; Slot++)
    {
        if (XusbGlobals.Ports[Slot] == NULL)
        {
            XusbGlobals.Ports[Slot] = Pad;
            Port = Slot;
        }
    }

    KeReleaseSpinLock(&XusbGlobals.Lock, Irql);
    return Port;
}

/**
 * @brief
 * Claims the lowest free interface slot. Returns XUSB_NO_SLOT if all are taken.
 */
UCHAR
NTAPI
XusbAllocateSlot(VOID)
{
    UCHAR Slot;
    KIRQL Irql;

    KeAcquireSpinLock(&XusbGlobals.Lock, &Irql);
    for (Slot = 0; Slot < XUSB_MAX_SLOTS; Slot++)
    {
        if (!XusbGlobals.SlotsInUse[Slot])
        {
            XusbGlobals.SlotsInUse[Slot] = TRUE;
            KeReleaseSpinLock(&XusbGlobals.Lock, Irql);
            return Slot;
        }
    }
    KeReleaseSpinLock(&XusbGlobals.Lock, Irql);

    return XUSB_NO_SLOT;
}

VOID
NTAPI
XusbFreeSlot(
    _In_ UCHAR Slot)
{
    KIRQL Irql;

    if (Slot >= XUSB_MAX_SLOTS)
        return;

    KeAcquireSpinLock(&XusbGlobals.Lock, &Irql);
    XusbGlobals.SlotsInUse[Slot] = FALSE;
    KeReleaseSpinLock(&XusbGlobals.Lock, Irql);
}

/**
 * @brief
 * Position of the bus in the global bus table, 0xFF if it has none.
 */
UCHAR
NTAPI
XusbBusIndex(
    _In_ PXUSB_BUS Bus)
{
    UCHAR Index = 0xFF;
    UCHAR Slot;
    KIRQL Irql;

    KeAcquireSpinLock(&XusbGlobals.Lock, &Irql);
    for (Slot = 0; Slot < XUSB_MAX_BUSES; Slot++)
    {
        if (XusbGlobals.Buses[Slot] == Bus)
        {
            Index = Slot;
            break;
        }
    }
    KeReleaseSpinLock(&XusbGlobals.Lock, Irql);

    return Index;
}

VOID
NTAPI
XusbClearPort(
    _In_ PXUSB_PAD Pad)
{
    UCHAR Slot;
    KIRQL Irql;

    KeAcquireSpinLock(&XusbGlobals.Lock, &Irql);
    for (Slot = 0; Slot < XUSB_MAX_PORTS; Slot++)
    {
        if (XusbGlobals.Ports[Slot] == Pad)
            XusbGlobals.Ports[Slot] = NULL;
    }
    KeReleaseSpinLock(&XusbGlobals.Lock, Irql);
}

/**
 * @brief
 * Reports a child of the bus present or missing. Owner and Kind name the child.
 */
NTSTATUS
NTAPI
XusbIndicate(
    _In_ PXUSB_BUS Bus,
    _In_ PVOID Owner,
    _In_ ULONG Kind,
    _In_ BOOLEAN Present)
{
    XUSB_CHILD_ID ChildId;
    WDFCHILDLIST List;

    List = WdfFdoGetDefaultChildList(Bus->Device);
    if (List == NULL)
        return STATUS_UNSUCCESSFUL;

    /* Descriptions are compared byte for byte, padding included */
    RtlZeroMemory(&ChildId, sizeof(ChildId));
    WDF_CHILD_IDENTIFICATION_DESCRIPTION_HEADER_INIT(&ChildId.Header, sizeof(ChildId));
    ChildId.Owner = Owner;
    ChildId.Kind = Kind;

    if (Present)
        return WdfChildListAddOrUpdateChildDescriptionAsPresent(List, &ChildId.Header, NULL);

    return WdfChildListUpdateChildDescriptionAsMissing(List, &ChildId.Header);
}

/**
 * @brief
 * Fails every parked system button request with STATUS_DEVICE_REMOVED.
 */
static
VOID
NTAPI
XusbFlushSystemButtons(VOID)
{
    LIST_ENTRY Done;
    PLIST_ENTRY Entry;
    PLIST_ENTRY Next;
    PXUSB_REQUEST Context;
    KIRQL Irql;

    InitializeListHead(&Done);

    KeAcquireSpinLock(&XusbGlobals.Lock, &Irql);
    for (Entry = XusbGlobals.SystemButtonRequests.Flink;
         Entry != &XusbGlobals.SystemButtonRequests;
         Entry = Next)
    {
        Next = Entry->Flink;
        Context = CONTAINING_RECORD(Entry, XUSB_REQUEST, Link);

        /* A NULL routine means the cancel routine owns it now */
        if (IoSetCancelRoutine(Context->Irp, NULL) == NULL)
            continue;

        RemoveEntryList(Entry);
        Context->Queued = FALSE;
        InsertTailList(&Done, Entry);
    }
    KeReleaseSpinLock(&XusbGlobals.Lock, Irql);

    while (!IsListEmpty(&Done))
    {
        Entry = RemoveHeadList(&Done);
        Context = CONTAINING_RECORD(Entry, XUSB_REQUEST, Link);
        WdfRequestComplete((WDFREQUEST)WdfObjectContextGetObject(Context), STATUS_DEVICE_REMOVED);
    }
}

static
VOID
NTAPI
XusbSystemButtonCancel(
    _Inout_ PDEVICE_OBJECT DeviceObject,
    _Inout_ _IRQL_uses_cancel_ PIRP Irp)
{
    PLIST_ENTRY Entry;
    PXUSB_REQUEST Context;
    PXUSB_REQUEST Found = NULL;
    KIRQL Irql;

    UNREFERENCED_PARAMETER(DeviceObject);

    IoReleaseCancelSpinLock(Irp->CancelIrql);

    KeAcquireSpinLock(&XusbGlobals.Lock, &Irql);
    for (Entry = XusbGlobals.SystemButtonRequests.Flink;
         Entry != &XusbGlobals.SystemButtonRequests;
         Entry = Entry->Flink)
    {
        Context = CONTAINING_RECORD(Entry, XUSB_REQUEST, Link);
        if (Context->Irp == Irp)
        {
            RemoveEntryList(Entry);
            Context->Queued = FALSE;
            Found = Context;
            break;
        }
    }
    KeReleaseSpinLock(&XusbGlobals.Lock, Irql);

    if (Found != NULL)
        WdfRequestComplete((WDFREQUEST)WdfObjectContextGetObject(Found), STATUS_CANCELLED);
}

/**
 * @brief
 * Parks a system button request. Nothing ever answers it; it ends on cancel or when
 * the last controller device goes away.
 */
static
VOID
NTAPI
XusbQueueSystemButton(
    _In_ WDFREQUEST Request)
{
    PXUSB_REQUEST Context = XusbRequestGet(Request);
    PVOID Buffer;
    size_t Length = 0;
    NTSTATUS Status;
    KIRQL Irql;

    Status = WdfRequestRetrieveOutputBuffer(Request, 0, &Buffer, &Length);
    if (!NT_SUCCESS(Status) || Length < XUSB_SYSTEM_BUTTON_OUTPUT)
    {
        WdfRequestComplete(Request, STATUS_BUFFER_TOO_SMALL);
        return;
    }

    Context->Irp = WdfRequestWdmGetIrp(Request);
    Context->Buffer = Buffer;

    KeAcquireSpinLock(&XusbGlobals.Lock, &Irql);

    IoSetCancelRoutine(Context->Irp, XusbSystemButtonCancel);
    if (Context->Irp->Cancel && IoSetCancelRoutine(Context->Irp, NULL) != NULL)
    {
        KeReleaseSpinLock(&XusbGlobals.Lock, Irql);
        WdfRequestComplete(Request, STATUS_CANCELLED);
        return;
    }

    Context->Queued = TRUE;
    InsertTailList(&XusbGlobals.SystemButtonRequests, &Context->Link);
    KeReleaseSpinLock(&XusbGlobals.Lock, Irql);
}

static
VOID
NTAPI
XusbEvtIoInCallerContext(
    _In_ WDFDEVICE Device,
    _In_ WDFREQUEST Request)
{
    WDF_REQUEST_PARAMETERS Params;
    PXUSB_REQUEST Context;
    NTSTATUS Status;

    /* Every request starts clean, whatever the framework left in the context */
    Context = XusbRequestGet(Request);
    RtlZeroMemory(Context, sizeof(*Context));
    InitializeListHead(&Context->Link);

    WDF_REQUEST_PARAMETERS_INIT(&Params);
    WdfRequestGetParameters(Request, &Params);

    if (Params.Type == WdfRequestTypeDeviceControl)
    {
        if (Params.Parameters.DeviceIoControl.IoControlCode == XUSB_IOCTL_SYSTEM_BUTTON)
        {
            XusbQueueSystemButton(Request);
            return;
        }

        /* The token check has to run in the requester's thread */
        if (Params.Parameters.DeviceIoControl.IoControlCode == XUSB_IOCTL_UNFILTERED)
            XusbRequestGet(Request)->SystemCaller = XusbIsLocalSystem();
    }

    Status = WdfDeviceEnqueueRequest(Device, Request);
    if (!NT_SUCCESS(Status))
        WdfRequestComplete(Request, Status);
}

/**
 * @brief
 * Detaches every pad from XInput and takes the headsets down. The objects stay
 * allocated until the device is destroyed.
 */
VOID
NTAPI
XusbCleanupChildren(
    _In_ PXUSB_BUS Bus)
{
    PXUSB_PAD Pad;
    UCHAR Index;

    if (Bus->ChildrenGone)
        return;

    Bus->ChildrenGone = TRUE;

    while (Bus->PadCount != 0)
    {
        Bus->PadCount -= 1;
        Pad = Bus->Pads[Bus->PadCount];

        Pad->AcceptReports = FALSE;
        Pad->Led.Pad = NULL;
        Pad->Rumble.Pad = NULL;

        XusbClearPort(Pad);
        XusbPadDisconnected(Pad);
    }

    for (Index = 0; Index < Bus->AudioCount; Index++)
        XusbAudioSurpriseRemoval(Bus->Audio[Index]);

    XusbChargeD0Exit(Bus);
}

/**
 * @brief
 * Reads the iProduct string in US English. A failure leaves the name unset.
 */
static
VOID
NTAPI
XusbQueryProductName(
    _In_ PXUSB_BUS Bus)
{
    WDFMEMORY Memory = NULL;
    size_t Size = 0;
    PVOID Text;
    NTSTATUS Status;

    Status = WdfUsbTargetDeviceAllocAndQueryString(Bus->UsbDevice,
                                                   WDF_NO_OBJECT_ATTRIBUTES,
                                                   &Memory,
                                                   NULL,
                                                   Bus->Descriptor.iProduct,
                                                   0x409);
    if (NT_ERROR(Status) || Memory == NULL)
        return;

    Text = WdfMemoryGetBuffer(Memory, &Size);
    Bus->ProductName = ExAllocatePoolZero(NonPagedPoolNx, Size + sizeof(WCHAR), XUSB_POOL_TAG);
    if (Bus->ProductName != NULL)
        RtlCopyMemory(Bus->ProductName, Text, Size);

    WdfObjectDelete(Memory);
}

static
NTSTATUS
NTAPI
XusbEvtPrepareHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesRaw,
    _In_ WDFCMRESLIST ResourcesTranslated)
{
    PXUSB_BUS Bus = XusbBusGet(Device);
    NTSTATUS Status;
    KIRQL Irql;

    UNREFERENCED_PARAMETER(ResourcesRaw);
    UNREFERENCED_PARAMETER(ResourcesTranslated);

    PAGED_CODE();

    if (!Bus->Prepared)
    {
        Bus->Prepared = TRUE;
        KeAcquireSpinLock(&XusbGlobals.Lock, &Irql);
        XusbGlobals.PreparedCount++;
        KeReleaseSpinLock(&XusbGlobals.Lock, Irql);
    }

    Status = WdfFdoQueryForInterface(Device,
                                     &XusbUsbdiInterface,
                                     (PINTERFACE)&Bus->Usbdi,
                                     sizeof(Bus->Usbdi),
                                     USB_BUSIF_USBDI_VERSION_1,
                                     NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("xusb22: no USBDI interface 0x%08lx\n", Status);
        RtlZeroMemory(&Bus->Usbdi, sizeof(Bus->Usbdi));
        return Status;
    }

    if (Bus->UsbDevice == NULL)
    {
        Status = XusbOpenUsbDevice(Bus);
        if (!NT_SUCCESS(Status))
            return STATUS_INSUFFICIENT_RESOURCES;

        /* The call button borrows the device's IDs unless the registry names others */
        if (Bus->Settings.LiveCallButtonVidPid == 0)
            Bus->Settings.LiveCallButtonVidPid = ((ULONG)Bus->Descriptor.idVendor << 16) | Bus->Descriptor.idProduct;
    }

    /* Names the HID children, so it has to be there before they are created */
    if (Bus->ProductName == NULL)
        XusbQueryProductName(Bus);

    if (!Bus->Enumerated && !Bus->ChildrenGone)
    {
        Bus->Enumerated = TRUE;
        XusbCreateChildren(Bus);
    }

    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
XusbEvtReleaseHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesTranslated)
{
    PXUSB_BUS Bus = XusbBusGet(Device);
    BOOLEAN Last = FALSE;
    KIRQL Irql;

    UNREFERENCED_PARAMETER(ResourcesTranslated);

    PAGED_CODE();

    if (Bus->Usbdi.InterfaceDereference != NULL)
        Bus->Usbdi.InterfaceDereference(Bus->Usbdi.BusContext);
    RtlZeroMemory(&Bus->Usbdi, sizeof(Bus->Usbdi));

    if (Bus->Prepared)
    {
        Bus->Prepared = FALSE;
        KeAcquireSpinLock(&XusbGlobals.Lock, &Irql);
        XusbGlobals.PreparedCount -= 1;
        Last = (XusbGlobals.PreparedCount == 0);
        KeReleaseSpinLock(&XusbGlobals.Lock, Irql);
    }

    if (Last)
        XusbFlushSystemButtons();

    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
XusbEvtD0Entry(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE PreviousState)
{
    PXUSB_BUS Bus = XusbBusGet(Device);
    PXUSB_PAD Pad;
    UCHAR Index;

    if (PreviousState >= WdfPowerDeviceD1 && PreviousState <= WdfPowerDeviceD3)
        WdfUsbTargetDeviceResetPortSynchronously(Bus->UsbDevice);

    if (Bus->HasWireless && !Bus->BindValid && !Bus->BindPending)
        XusbQueryBindInfo(Bus);

    for (Index = 0; Index < Bus->PadCount; Index++)
    {
        Pad = Bus->Pads[Index];
        XusbStartPadPipes(Pad);

        Pad->Led.Force = TRUE;
        XusbSetLed(Pad, (UCHAR)Pad->Led.Latest);

        if (!Pad->IdValid && !Pad->Wireless && !Pad->IdPending)
            XusbQueryDeviceId(Pad);
    }

    for (Index = 0; Index < Bus->AudioCount; Index++)
        XusbAudioD0Entry(Bus->Audio[Index]);

    XusbChargeD0Entry(Bus);
    XusbWorkResume(&Bus->Work);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
XusbEvtD0Exit(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE TargetState)
{
    PXUSB_BUS Bus = XusbBusGet(Device);
    UCHAR Index;

    UNREFERENCED_PARAMETER(TargetState);

    for (Index = 0; Index < Bus->PadCount; Index++)
        XusbStopPadPipes(Bus->Pads[Index]);

    for (Index = 0; Index < Bus->AudioCount; Index++)
        XusbAudioD0Exit(Bus->Audio[Index]);

    XusbChargeD0Exit(Bus);
    XusbWorkPause(&Bus->Work);
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
XusbEvtSurpriseRemoval(
    _In_ WDFDEVICE Device)
{
    PXUSB_BUS Bus = XusbBusGet(Device);
    UCHAR Index;

    XusbWorkHalt(&Bus->Work);

    for (Index = 0; Index < Bus->AudioCount; Index++)
        XusbAudioSurpriseRemoval(Bus->Audio[Index]);

    XusbChargeD0Exit(Bus);
    XusbCleanupChildren(Bus);
}

/**
 * @brief
 * Ends the guide button waits before the framework purges the queues, and stops
 * the periodic work for good while its objects still exist.
 */
static
VOID
NTAPI
XusbEvtSelfManagedIoFlush(
    _In_ WDFDEVICE Device)
{
    PXUSB_BUS Bus = XusbBusGet(Device);
    WDFREQUEST Request;
    UCHAR Index;

    XusbWorkFlush(&Bus->Work);

    for (Index = 0; Index < Bus->PadsCreated; Index++)
    {
        if (Bus->Pads[Index]->GuideQueue == NULL)
            continue;

        while (NT_SUCCESS(WdfIoQueueRetrieveNextRequest(Bus->Pads[Index]->GuideQueue, &Request)))
            WdfRequestCompleteWithInformation(Request, STATUS_DEVICE_NOT_CONNECTED, 0);
    }
}

static
VOID
NTAPI
XusbEvtDeviceCleanup(
    _In_ WDFOBJECT Object)
{
    PXUSB_BUS Bus = XusbBusGet((WDFDEVICE)Object);
    BOOLEAN Empty = TRUE;
    ULONG Slot;
    KIRQL Irql;

    KeAcquireSpinLock(&XusbGlobals.Lock, &Irql);
    for (Slot = 0; Slot < XUSB_MAX_BUSES; Slot++)
    {
        if (XusbGlobals.Buses[Slot] == Bus)
            XusbGlobals.Buses[Slot] = NULL;

        if (XusbGlobals.Buses[Slot] != NULL)
            Empty = FALSE;
    }
    KeReleaseSpinLock(&XusbGlobals.Lock, Irql);

    if (Empty)
        XusbFlushSystemButtons();

    XusbCleanupChildren(Bus);
}

/**
 * @brief
 * Frees the pads after every child object, the child list included, is gone.
 */
static
VOID
NTAPI
XusbEvtDeviceDestroy(
    _In_ WDFOBJECT Object)
{
    PXUSB_BUS Bus = XusbBusGet((WDFDEVICE)Object);

    while (Bus->PadsCreated != 0)
    {
        Bus->PadsCreated -= 1;
        XusbDestroyPad(Bus->Pads[Bus->PadsCreated]);
        Bus->Pads[Bus->PadsCreated] = NULL;
    }

    while (Bus->AudioCount != 0)
    {
        Bus->AudioCount -= 1;
        XusbDestroyAudio(Bus->Audio[Bus->AudioCount]);
        Bus->Audio[Bus->AudioCount] = NULL;
    }

    XusbDestroyCharge(Bus);

    if (Bus->PmdPresent)
    {
        Bus->PmdPresent = FALSE;
        XusbFreeSlot(Bus->PmdSlot);
    }

    if (Bus->ProductName != NULL)
    {
        ExFreePoolWithTag(Bus->ProductName, XUSB_POOL_TAG);
        Bus->ProductName = NULL;
    }

    if (Bus->Config != NULL)
    {
        ExFreePoolWithTag(Bus->Config, XUSB_POOL_TAG);
        Bus->Config = NULL;
    }
}

/**
 * @brief
 * Reads one DWORD setting. A missing value leaves Value as it was.
 */
static
VOID
NTAPI
XusbQuerySetting(
    _In_ WDFKEY Key,
    _In_ PCWSTR Name,
    _Inout_ PULONG Value)
{
    UNICODE_STRING Text;
    ULONG Data = 0;

    RtlInitUnicodeString(&Text, Name);
    if (NT_SUCCESS(WdfRegistryQueryValue(Key, &Text, sizeof(Data), &Data, NULL, NULL)))
        *Value = Data;
}

static
VOID
NTAPI
XusbReadKeySettings(
    _In_ WDFKEY Key,
    _Inout_ PXUSB_SETTINGS Settings)
{
    UNICODE_STRING Text;
    WCHAR Name[8];
    WDFKEY VidPids;
    ULONG Index;
    ULONG Value;

    XusbQuerySetting(Key, L"GamepadTriggerUsage", &Settings->TriggerUsage);
    XusbQuerySetting(Key, L"GamepadStickUsage", &Settings->StickUsage);
    XusbQuerySetting(Key, L"WheelUsage", &Settings->WheelUsage);
    XusbQuerySetting(Key, L"WheelPedalUsage", &Settings->PedalUsage);
    XusbQuerySetting(Key, L"FlightStickUsage", &Settings->FlightUsage);
    XusbQuerySetting(Key, L"AudioOutTerminalType", &Settings->AudioOutTerminalType);
    XusbQuerySetting(Key, L"LiveCallButtonVidPid", &Settings->LiveCallButtonVidPid);

    /* Opened with the same access the original asks for */
    RtlInitUnicodeString(&Text, L"WirelessVidPids");
    if (!NT_SUCCESS(WdfRegistryOpenKey(Key, &Text, STANDARD_RIGHTS_READ, WDF_NO_OBJECT_ATTRIBUTES, &VidPids)))
        return;

    for (Index = 0; Index < XUSB_VIDPID_ENTRIES; Index++)
    {
        if (NT_ERROR(RtlStringCchPrintfW(Name, RTL_NUMBER_OF(Name), L"%d", Index)))
            continue;

        RtlInitUnicodeString(&Text, Name);
        Value = 0;
        if (NT_SUCCESS(WdfRegistryQueryULong(VidPids, &Text, &Value)))
            Settings->WirelessVidPids[Index] = Value;
    }

    WdfRegistryClose(VidPids);
}

/**
 * @brief
 * Loads the HID usage overrides: driver parameters first, then the device's
 * software key, which wins.
 */
static
VOID
NTAPI
XusbReadSettings(
    _In_ WDFDRIVER Driver,
    _In_ PXUSB_BUS Bus)
{
    WDFKEY Key;

    PAGED_CODE();

    if (NT_SUCCESS(WdfDriverOpenParametersRegistryKey(Driver, KEY_QUERY_VALUE, WDF_NO_OBJECT_ATTRIBUTES, &Key)))
    {
        XusbReadKeySettings(Key, &Bus->Settings);
        WdfRegistryClose(Key);
    }

    if (NT_SUCCESS(WdfDeviceOpenRegistryKey(Bus->Device,
                                            PLUGPLAY_REGKEY_DRIVER,
                                            KEY_QUERY_VALUE,
                                            WDF_NO_OBJECT_ATTRIBUTES,
                                            &Key)))
    {
        XusbReadKeySettings(Key, &Bus->Settings);
        WdfRegistryClose(Key);
    }
}

static
NTSTATUS
NTAPI
XusbCreateQueue(
    _In_ PXUSB_BUS Bus)
{
    WDF_IO_QUEUE_CONFIG QueueConfig;
    WDFQUEUE Queue;

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&QueueConfig, WdfIoQueueDispatchParallel);
    QueueConfig.EvtIoDeviceControl = XusbEvtIoDeviceControl;
    QueueConfig.EvtIoDefault = XusbEvtIoDefault;
    QueueConfig.EvtIoStop = XusbEvtIoStop;

    return WdfIoQueueCreate(Bus->Device, &QueueConfig, WDF_NO_OBJECT_ATTRIBUTES, &Queue);
}

static
NTSTATUS
NTAPI
XusbEvtDeviceAdd(
    _In_ WDFDRIVER Driver,
    _Inout_ PWDFDEVICE_INIT DeviceInit)
{
    WDF_PNPPOWER_EVENT_CALLBACKS PnpPower;
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDF_CHILD_LIST_CONFIG ChildConfig;
    WDF_DEVICE_PNP_CAPABILITIES PnpCaps;
    WDF_DEVICE_POWER_CAPABILITIES PowerCaps;
    PNP_BUS_INFORMATION BusInfo;
    WDFDEVICE Device;
    PXUSB_BUS Bus;
    NTSTATUS Status;
    ULONG Slot;
    KIRQL Irql;

    PAGED_CODE();

    WdfDeviceInitSetDeviceType(DeviceInit, FILE_DEVICE_BUS_EXTENDER);
    WdfDeviceInitSetExclusive(DeviceInit, FALSE);

    /* Children are named by owner and kind, see XUSB_CHILD_ID */
    WDF_CHILD_LIST_CONFIG_INIT(&ChildConfig, sizeof(XUSB_CHILD_ID), XusbEvtChildCreate);
    ChildConfig.EvtChildListIdentificationDescriptionCleanup = XusbEvtChildIdCleanup;
    WdfFdoInitSetDefaultChildListConfig(DeviceInit, &ChildConfig, WDF_NO_OBJECT_ATTRIBUTES);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&PnpPower);
    PnpPower.EvtDeviceD0EntryPostInterruptsEnabled = XusbEvtD0Entry;
    PnpPower.EvtDeviceD0ExitPreInterruptsDisabled = XusbEvtD0Exit;
    PnpPower.EvtDevicePrepareHardware = XusbEvtPrepareHardware;
    PnpPower.EvtDeviceReleaseHardware = XusbEvtReleaseHardware;
    PnpPower.EvtDeviceSurpriseRemoval = XusbEvtSurpriseRemoval;
    PnpPower.EvtDeviceSelfManagedIoFlush = XusbEvtSelfManagedIoFlush;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &PnpPower);

    WdfDeviceInitSetIoInCallerContextCallback(DeviceInit, XusbEvtIoInCallerContext);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, XUSB_REQUEST);
    WdfDeviceInitSetRequestAttributes(DeviceInit, &Attributes);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, XUSB_BUS);
    Attributes.EvtCleanupCallback = XusbEvtDeviceCleanup;
    Attributes.EvtDestroyCallback = XusbEvtDeviceDestroy;

    Status = WdfDeviceCreate(&DeviceInit, &Attributes, &Device);
    if (!NT_SUCCESS(Status))
        return Status;

    Bus = XusbBusGet(Device);
    Bus->Device = Device;

    XusbReadSettings(Driver, Bus);

    WDF_DEVICE_PNP_CAPABILITIES_INIT(&PnpCaps);
    PnpCaps.SurpriseRemovalOK = WdfTrue;
    PnpCaps.Address = MAXULONG;
    PnpCaps.UINumber = MAXULONG;
    WdfDeviceSetPnpCapabilities(Device, &PnpCaps);

    BusInfo.BusTypeGuid = XusbUsbBusType;
    BusInfo.LegacyBusType = PNPBus;
    BusInfo.BusNumber = 0;
    WdfDeviceSetBusInformationForChildren(Device, &BusInfo);

    WDF_DEVICE_POWER_CAPABILITIES_INIT(&PowerCaps);
    PowerCaps.IdealDxStateForSx = PowerDeviceD3;
    WdfDeviceSetPowerCapabilities(Device, &PowerCaps);

    Status = XusbCreateQueue(Bus);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = XusbWorkCreate(Bus);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = WdfDeviceCreateDeviceInterface(Device, &XusbInterfaceGuid, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    /* A seventeenth device still works, it is only missing from the bus listing */
    KeAcquireSpinLock(&XusbGlobals.Lock, &Irql);
    for (Slot = 0; Slot < XUSB_MAX_BUSES; Slot++)
    {
        if (XusbGlobals.Buses[Slot] == NULL)
        {
            XusbGlobals.Buses[Slot] = Bus;
            break;
        }
    }
    KeReleaseSpinLock(&XusbGlobals.Lock, Irql);

    return STATUS_SUCCESS;
}

static
VOID
NTAPI
XusbEvtDriverUnload(
    _In_ WDFDRIVER Driver)
{
    UNREFERENCED_PARAMETER(Driver);
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG Config;

    RtlZeroMemory(&XusbGlobals, sizeof(XusbGlobals));
    KeInitializeSpinLock(&XusbGlobals.Lock);
    InitializeListHead(&XusbGlobals.SystemButtonRequests);

    WDF_DRIVER_CONFIG_INIT(&Config, XusbEvtDeviceAdd);
    Config.EvtDriverUnload = XusbEvtDriverUnload;
    Config.DriverPoolTag = XUSB_WDF_POOL_TAG;

    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &Config, WDF_NO_HANDLE);
}
