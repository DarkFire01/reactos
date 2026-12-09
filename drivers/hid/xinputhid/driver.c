/*
 * PROJECT:     ReactOS Game Controller Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     XInput filter for HID game controllers, entry, PnP and I/O routing
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "xinputhid.h"

#define NDEBUG
#include <debug.h>

XIH_GLOBALS XihGlobals;

const GUID XihInterfaceGuid =
    {0xEC87F1E3, 0xC13B, 0x4100, {0xB5, 0xF7, 0x8B, 0x84, 0xD5, 0x42, 0x60, 0xCB}};

/* Bit of WakeOnInputDeviceTypes that lets game controllers wake the display */
#define XIH_WAKE_GAMEPAD  0x40

/**
 * Report descriptor HID clients see instead of the pad's own: X/Y and Rx/Ry sticks,
 * both triggers folded into Z, 16 buttons and a hat switch.
 */
static const UCHAR XihSubstituteDescriptor[] =
{
    0x05, 0x01, 0x09, 0x05, 0xA1, 0x01,
    0xA1, 0x00, 0x09, 0x30, 0x09, 0x31, 0x15, 0x00, 0x26, 0xFF, 0xFF,
    0x35, 0x00, 0x46, 0xFF, 0xFF, 0x95, 0x02, 0x75, 0x10, 0x81, 0x02, 0xC0,
    0xA1, 0x00, 0x09, 0x33, 0x09, 0x34, 0x15, 0x00, 0x26, 0xFF, 0xFF,
    0x35, 0x00, 0x46, 0xFF, 0xFF, 0x95, 0x02, 0x75, 0x10, 0x81, 0x02, 0xC0,
    0xA1, 0x00, 0x09, 0x32, 0x15, 0x00, 0x26, 0xFF, 0xFF,
    0x35, 0x00, 0x46, 0xFF, 0xFF, 0x95, 0x01, 0x75, 0x10, 0x81, 0x02, 0xC0,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x10, 0x95, 0x10, 0x75, 0x01, 0x81, 0x02,
    0x05, 0x01, 0x09, 0x39, 0x15, 0x01, 0x25, 0x08, 0x35, 0x00, 0x46, 0x3B, 0x10,
    0x66, 0x0E, 0x00, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42,
    0x75, 0x04, 0x95, 0x01, 0x81, 0x03,
    0x75, 0x08, 0x95, 0x02, 0x81, 0x03,
    0xC0
};

C_ASSERT(sizeof(XihSubstituteDescriptor) == 120);

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD XihEvtDeviceAdd;
static EVT_WDF_DRIVER_UNLOAD XihEvtDriverUnload;
static EVT_WDF_DEVICE_PREPARE_HARDWARE XihEvtPrepareHardware;
static EVT_WDF_DEVICE_RELEASE_HARDWARE XihEvtReleaseHardware;
static EVT_WDF_DEVICE_FILE_CREATE XihEvtFileCreate;
static EVT_WDF_REQUEST_COMPLETION_ROUTINE XihEvtCreateComplete;
static EVT_WDF_REQUEST_COMPLETION_ROUTINE XihEvtCollectionInfoComplete;
static EVT_WDF_IO_IN_CALLER_CONTEXT XihEvtIoInCallerContext;
static EVT_WDF_IO_QUEUE_IO_READ XihEvtIoRead;
static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL XihEvtIoDeviceControl;

#ifdef ALLOC_PRAGMA
#pragma alloc_text(INIT, DriverEntry)
#endif

/**
 * @brief
 * Completes every request left on a manual queue as it goes away.
 */
VOID
NTAPI
XihEvtQueueCleanup(
    _In_ WDFOBJECT Object)
{
    WDFREQUEST Request = NULL;

    while (NT_SUCCESS(WdfIoQueueRetrieveNextRequest((WDFQUEUE)Object, &Request)) && Request)
    {
        WdfRequestCompleteWithPriorityBoost(Request, STATUS_CANCELLED, IO_KEYBOARD_INCREMENT);
        Request = NULL;
    }
}

static
VOID
NTAPI
XihForward(
    _In_ WDFDEVICE Device,
    _In_ WDFREQUEST Request)
{
    WDF_REQUEST_SEND_OPTIONS Options;

    WDF_REQUEST_SEND_OPTIONS_INIT(&Options, WDF_REQUEST_SEND_OPTION_SEND_AND_FORGET);
    if (!WdfRequestSend(Request, WdfDeviceGetIoTarget(Device), &Options))
    {
        WdfRequestCompleteWithPriorityBoost(Request, WdfRequestGetStatus(Request),
                                            IO_KEYBOARD_INCREMENT);
    }
}

/**
 * @brief
 * Reads DevicePropertyFlags from the driver key. Only the low byte is used.
 */
static
NTSTATUS
NTAPI
XihReadPropertyFlags(
    _In_ PDEVICE_OBJECT Pdo,
    _Out_ PULONG Flags)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"DevicePropertyFlags");
    KEY_VALUE_PARTIAL_INFORMATION Value;
    ULONG Length;
    NTSTATUS Status;
    HANDLE Key;

    *Flags = 0;

    Status = IoOpenDeviceRegistryKey(Pdo, PLUGPLAY_REGKEY_DRIVER, KEY_QUERY_VALUE, &Key);
    if (NT_ERROR(Status))
        return Status;

    RtlZeroMemory(&Value, sizeof(Value));
    Status = ZwQueryValueKey(Key, &Name, KeyValuePartialInformation, &Value, sizeof(Value),
                             &Length);
    ZwClose(Key);
    if (NT_ERROR(Status))
        return Status;

    *Flags = Value.Data[0] & XIH_PROP_MASK;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
XihCreateManualQueue(
    _In_ WDFDEVICE Device,
    _Out_ WDFQUEUE *Queue)
{
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDF_IO_QUEUE_CONFIG Config;

    WDF_IO_QUEUE_CONFIG_INIT(&Config, WdfIoQueueDispatchManual);
    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.EvtCleanupCallback = XihEvtQueueCleanup;
    return WdfIoQueueCreate(Device, &Config, &Attributes, Queue);
}

static
NTSTATUS
NTAPI
XihEvtDeviceAdd(
    _In_ WDFDRIVER Driver,
    _Inout_ PWDFDEVICE_INIT DeviceInit)
{
    WDF_PNPPOWER_EVENT_CALLBACKS PnpPower;
    WDF_FILEOBJECT_CONFIG FileConfig;
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDF_IO_QUEUE_CONFIG Config;
    PDEVICE_OBJECT Pdo;
    PXIH_DEVICE Dev;
    WDFDEVICE Device;
    NTSTATUS Status;
    ULONG Flags;

    UNREFERENCED_PARAMETER(Driver);

    Pdo = WdfFdoInitWdmGetPhysicalDevice(DeviceInit);
    if (!Pdo)
        return STATUS_NO_SUCH_DEVICE;

    Status = XihReadPropertyFlags(Pdo, &Flags);
    if (!NT_SUCCESS(Status))
        return Status;

    /* The INF decides which halves of the filter run */
    if (!Flags)
        return STATUS_INVALID_PARAMETER;

    WdfFdoInitSetFilter(DeviceInit);

    if (!(Flags & XIH_PROP_BUS_CHILD))
    {
        WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&PnpPower);
        PnpPower.EvtDevicePrepareHardware = XihEvtPrepareHardware;
        PnpPower.EvtDeviceReleaseHardware = XihEvtReleaseHardware;
        WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &PnpPower);
    }

    if (Flags & XIH_PROP_HID_FILTER)
    {
        WdfDeviceInitSetIoInCallerContextCallback(DeviceInit, XihEvtIoInCallerContext);

        /* hidclass keeps its own state in FsContext */
        WDF_FILEOBJECT_CONFIG_INIT(&FileConfig, XihEvtFileCreate, WDF_NO_EVENT_CALLBACK,
                                   WDF_NO_EVENT_CALLBACK);
        FileConfig.FileObjectClass = WdfFileObjectWdfCannotUseFsContexts;
        WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, XIH_FILE);
        Attributes.SynchronizationScope = WdfSynchronizationScopeNone;
        WdfDeviceInitSetFileObjectConfig(DeviceInit, &FileConfig, &Attributes);

        WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, XIH_REQUEST);
        WdfDeviceInitSetRequestAttributes(DeviceInit, &Attributes);
    }

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, XIH_DEVICE);
    Status = WdfDeviceCreate(&DeviceInit, &Attributes, &Device);
    if (!NT_SUCCESS(Status))
        return Status;

    Dev = XihGetDevice(Device);
    Dev->Device = Device;
    Dev->PropertyFlags = Flags;
    InitializeListHead(&Dev->Unfiltered);

    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.ParentObject = Device;
    Status = WdfSpinLockCreate(&Attributes, &Dev->Lock);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Flags & XIH_PROP_XINPUT)
    {
        WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&Config, WdfIoQueueDispatchParallel);
        Config.EvtIoDeviceControl = XihEvtIoDeviceControl;
        Status = WdfIoQueueCreate(Device, &Config, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (Flags & XIH_PROP_HID_FILTER)
    {
        Status = XihCreateManualQueue(Device, &Dev->HidReads);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (Flags & (XIH_PROP_HID_FILTER | XIH_PROP_XINPUT))
    {
        Status = XihCreateManualQueue(Device, &Dev->Spare);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (Flags & XIH_PROP_XINPUT)
    {
        Status = XihCreateManualQueue(Device, &Dev->Waits);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (Flags & XIH_PROP_HID_FILTER)
    {
        WDF_IO_QUEUE_CONFIG_INIT(&Config, WdfIoQueueDispatchParallel);
        Config.EvtIoRead = XihEvtIoRead;
        WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
        Attributes.EvtCleanupCallback = XihEvtQueueCleanup;
        Status = WdfIoQueueCreate(Device, &Config, &Attributes, &Dev->ReadQueue);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = WdfDeviceConfigureRequestDispatching(Device, Dev->ReadQueue, WdfRequestTypeRead);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (Flags & XIH_PROP_XINPUT)
    {
        WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
        Attributes.ParentObject = Device;
        Status = WdfStringCreate(NULL, &Attributes, &Dev->InterfaceName);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = WdfDeviceCreateDeviceInterface(Device, &XihInterfaceGuid, NULL);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
XihEvtPrepareHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesRaw,
    _In_ WDFCMRESLIST ResourcesTranslated)
{
    PXIH_DEVICE Dev = XihGetDevice(Device);
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(ResourcesRaw);
    UNREFERENCED_PARAMETER(ResourcesTranslated);

    if (!(Dev->PropertyFlags & XIH_PROP_XINPUT))
        return STATUS_SUCCESS;

    /* A collection hidclass can't describe fails the start */
    Status = XihProbeCollection(Dev);
    if (NT_SUCCESS(Status) && XihIsGamepad(Dev))
    {
        Status = WdfDeviceRetrieveDeviceInterfaceString(Device, &XihInterfaceGuid, NULL,
                                                        Dev->InterfaceName);
    }

    return Status;
}

static
NTSTATUS
NTAPI
XihEvtReleaseHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesTranslated)
{
    PXIH_DEVICE Dev = XihGetDevice(Device);
    WDFREQUEST Sent[XIH_READ_SLOTS];
    PXIH_UNFILTERED Entry;
    WDFIOTARGET Target;
    LIST_ENTRY Unfiltered;
    ULONG Index;

    UNREFERENCED_PARAMETER(ResourcesTranslated);

    WdfDeviceSetDeviceInterfaceState(Device, &XihInterfaceGuid, NULL, FALSE);

    WdfSpinLockAcquire(Dev->Lock);
    Dev->Removed = TRUE;
    for (Index = 0; Index < XIH_READ_SLOTS; Index++)
        Sent[Index] = Dev->Slots[Index].Request;

    InitializeListHead(&Unfiltered);
    while (!IsListEmpty(&Dev->Unfiltered))
        InsertTailList(&Unfiltered, RemoveHeadList(&Dev->Unfiltered));
    WdfSpinLockRelease(Dev->Lock);

    while (!IsListEmpty(&Unfiltered))
    {
        Entry = CONTAINING_RECORD(RemoveHeadList(&Unfiltered), XIH_UNFILTERED, Link);
        WdfIoQueuePurgeSynchronously(Entry->Queue);
        ExFreePoolWithTag(Entry, XIH_POOL_TAG);
    }

    for (Index = 0; Index < XIH_READ_SLOTS; Index++)
    {
        if (Sent[Index])
            WdfRequestCancelSentRequest(Sent[Index]);
    }

    if (Dev->Waits)
        WdfIoQueuePurgeSynchronously(Dev->Waits);
    if (Dev->HidReads)
        WdfIoQueuePurgeSynchronously(Dev->HidReads);
    if (Dev->Spare)
        WdfIoQueuePurgeSynchronously(Dev->Spare);
    if (Dev->ReadQueue)
        WdfIoQueuePurgeSynchronously(Dev->ReadQueue);

    if (Dev->SelfTarget)
        WdfIoTargetPurge(Dev->SelfTarget, WdfIoTargetPurgeIoAndWait);

    WdfSpinLockAcquire(Dev->Lock);
    for (Index = 0; Index < XIH_READ_SLOTS; Index++)
    {
        if (Dev->Slots[Index].Request)
            WdfObjectDelete(Dev->Slots[Index].Request);
        Dev->Slots[Index].Request = NULL;
    }
    Target = Dev->SelfTarget;
    Dev->SelfTarget = NULL;
    WdfSpinLockRelease(Dev->Lock);

    if (Target)
        WdfObjectDelete(Target);

    return STATUS_SUCCESS;
}

static
VOID
NTAPI
XihEvtCreateComplete(
    _In_ WDFREQUEST Request,
    _In_ WDFIOTARGET Target,
    _In_ PWDF_REQUEST_COMPLETION_PARAMS Params,
    _In_ WDFCONTEXT Context)
{
    UNREFERENCED_PARAMETER(Target);
    UNREFERENCED_PARAMETER(Context);

    WdfRequestCompleteWithInformation(Request, Params->IoStatus.Status,
                                      Params->IoStatus.Information);
}

static
VOID
NTAPI
XihEvtFileCreate(
    _In_ WDFDEVICE Device,
    _In_ WDFREQUEST Request,
    _In_ WDFFILEOBJECT FileObject)
{
    XihGetFile(FileObject)->Pid = IoGetRequestorProcessId(WdfRequestWdmGetIrp(Request));

    WdfRequestFormatRequestUsingCurrentType(Request);
    WdfRequestSetCompletionRoutine(Request, XihEvtCreateComplete, NULL);
    if (!WdfRequestSend(Request, WdfDeviceGetIoTarget(Device), WDF_NO_SEND_OPTIONS))
        WdfRequestComplete(Request, STATUS_INVALID_DEVICE_STATE);
}

/**
 * @brief
 * Captures the caller's buffer for the substitute preparsed data and runs the
 * requests that must see the caller's process.
 */
static
VOID
NTAPI
XihEvtIoInCallerContext(
    _In_ WDFDEVICE Device,
    _In_ WDFREQUEST Request)
{
    PXIH_DEVICE Dev = XihGetDevice(Device);
    PXIH_REQUEST Context = XihGetRequest(Request);
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDF_REQUEST_PARAMETERS Params;
    NTSTATUS Status;
    size_t Length;
    PVOID Buffer;
    ULONG Code;

    WDF_REQUEST_PARAMETERS_INIT(&Params);
    WdfRequestGetParameters(Request, &Params);

    Context->Request = Request;
    InitializeListHead(&Context->Link);

    if (Params.Type == WdfRequestTypeDeviceControl)
    {
        Code = Params.Parameters.DeviceIoControl.IoControlCode;

        if (Code == XIH_IOCTL_SYSTEM_BUTTON || Code == XIH_IOCTL_SHARE_BUTTON)
        {
            XihDispatchXInput(Dev, Request, Code);
            return;
        }

        if (Code == XIH_IOCTL_UNFILTERED && !XihIsLocalSystem())
        {
            WdfRequestComplete(Request, STATUS_ACCESS_DENIED);
            return;
        }

        if (Code == IOCTL_HID_GET_COLLECTION_DESCRIPTOR && XihIsGamepad(Dev))
        {
            Status = WdfRequestRetrieveUnsafeUserOutputBuffer(Request, 0, &Buffer, &Length);
            if (!NT_SUCCESS(Status))
                goto Fail;

            if (Buffer && Length)
            {
                if (WdfRequestGetRequestorMode(Request) == UserMode)
                {
                    Status = WdfRequestProbeAndLockUserBufferForWrite(Request, Buffer, Length,
                                                                      &Context->UserBuffer);
                }
                else
                {
                    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
                    Attributes.ParentObject = Request;
                    Status = WdfMemoryCreatePreallocated(&Attributes, Buffer, Length,
                                                         &Context->UserBuffer);
                }

                if (!NT_SUCCESS(Status))
                    goto Fail;
            }
        }
    }

    Status = WdfDeviceEnqueueRequest(Device, Request);
    if (NT_SUCCESS(Status))
        return;

Fail:
    WdfRequestComplete(Request, Status);
}

/**
 * @brief
 * Client reads wait for translated reports. Reads on the self target go to hidclass.
 */
static
VOID
NTAPI
XihEvtIoRead(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t Length)
{
    WDFDEVICE Device = WdfIoQueueGetDevice(Queue);
    PXIH_DEVICE Dev = XihGetDevice(Device);
    PFILE_OBJECT FileObject;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Length);

    if (Dev->Removed)
    {
        WdfRequestCompleteWithPriorityBoost(Request, STATUS_CANCELLED, IO_KEYBOARD_INCREMENT);
        return;
    }

    FileObject = IoGetCurrentIrpStackLocation(WdfRequestWdmGetIrp(Request))->FileObject;
    if (!Dev->SelfTarget || FileObject == WdfIoTargetWdmGetTargetFileObject(Dev->SelfTarget))
    {
        XihForward(Device, Request);
        return;
    }

    XihGetRequest(Request)->XboxApp = FALSE;

    WdfSpinLockAcquire(Dev->Lock);
    Status = WdfRequestForwardToIoQueue(Request, Dev->HidReads);
    WdfSpinLockRelease(Dev->Lock);

    if (NT_ERROR(Status))
        WdfRequestCompleteWithPriorityBoost(Request, Status, IO_KEYBOARD_INCREMENT);
}

static
VOID
NTAPI
XihEvtCollectionInfoComplete(
    _In_ WDFREQUEST Request,
    _In_ WDFIOTARGET Target,
    _In_ PWDF_REQUEST_COMPLETION_PARAMS Params,
    _In_ WDFCONTEXT Context)
{
    PHID_COLLECTION_INFORMATION Info;
    ULONG_PTR Information;
    NTSTATUS Status = Params->IoStatus.Status;

    UNREFERENCED_PARAMETER(Target);
    UNREFERENCED_PARAMETER(Context);

    /* Clients size their preparsed buffer from this */
    if (NT_SUCCESS(Status) && Params->IoStatus.Information)
    {
        Status = WdfRequestRetrieveOutputBuffer(Request, sizeof(*Info), (PVOID *)&Info, NULL);
        if (NT_SUCCESS(Status))
            Info->DescriptorSize = XihGlobals.Substitute.CollectionDesc[0].PreparsedDataLength;
    }

    Information = WdfRequestGetInformation(Request);
    if (Information)
        WdfRequestSetInformation(Request, Information);

    WdfRequestCompleteWithPriorityBoost(Request, Status, IO_KEYBOARD_INCREMENT);
}

static
VOID
NTAPI
XihServeDescriptor(
    _In_ WDFREQUEST Request)
{
    PHIDP_COLLECTION_DESC Collection = &XihGlobals.Substitute.CollectionDesc[0];
    PXIH_REQUEST Context = XihGetRequest(Request);
    size_t Length = 0;
    PVOID Buffer;

    if (Context && Context->UserBuffer)
    {
        Buffer = WdfMemoryGetBuffer(Context->UserBuffer, &Length);
        Length = min(Length, Collection->PreparsedDataLength);
        RtlCopyMemory(Buffer, Collection->PreparsedData, Length);
    }

    WdfRequestSetInformation(Request, Length);
    WdfRequestCompleteWithPriorityBoost(Request, STATUS_SUCCESS, IO_KEYBOARD_INCREMENT);
}

static
VOID
NTAPI
XihEvtIoDeviceControl(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputBufferLength,
    _In_ size_t InputBufferLength,
    _In_ ULONG IoControlCode)
{
    WDFDEVICE Device = WdfIoQueueGetDevice(Queue);
    PXIH_DEVICE Dev = XihGetDevice(Device);

    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(InputBufferLength);

    if (Dev->Removed)
    {
        WdfRequestCompleteWithPriorityBoost(Request, STATUS_DEVICE_NOT_CONNECTED,
                                            IO_KEYBOARD_INCREMENT);
        return;
    }

    /* Collections that are not pads pass straight through */
    if (Dev->PreparsedMemory && !XihIsGamepad(Dev))
    {
        XihForward(Device, Request);
        return;
    }

    XihStartInput(Dev);

    switch (IoControlCode)
    {
        case XIH_IOCTL_GET_INFORMATION:
        case XIH_IOCTL_SHARE_BUTTON:
        case XIH_IOCTL_SET_STATE:
        case XIH_IOCTL_POWER_DOWN:
        case XIH_IOCTL_SEND_NEXUS:
        case XIH_IOCTL_GET_CAPABILITIES:
        case XIH_IOCTL_GET_LED_STATE:
        case XIH_IOCTL_GET_STATE:
        case XIH_IOCTL_WAIT_GUIDE:
        case XIH_IOCTL_GET_BATTERY:
        case XIH_IOCTL_GET_AUDIO:
        case XIH_IOCTL_SYSTEM_BUTTON:
        case XIH_IOCTL_UNFILTERED:
        case XIH_IOCTL_WAIT_INPUT:
        case XIH_IOCTL_GET_INFORMATION_EX:
            XihDispatchXInput(Dev, Request, IoControlCode);
            break;

        case IOCTL_HID_GET_COLLECTION_DESCRIPTOR:
            XihServeDescriptor(Request);
            break;

        case IOCTL_HID_GET_COLLECTION_INFORMATION:
            WdfRequestSetCompletionRoutine(Request, XihEvtCollectionInfoComplete, NULL);
            WdfRequestFormatRequestUsingCurrentType(Request);
            if (!WdfRequestSend(Request, WdfDeviceGetIoTarget(Device), WDF_NO_SEND_OPTIONS))
            {
                WdfRequestCompleteWithPriorityBoost(Request, WdfRequestGetStatus(Request),
                                                    IO_KEYBOARD_INCREMENT);
            }
            break;

        default:
            XihForward(Device, Request);
            break;
    }
}

static
VOID
NTAPI
XihEvtDriverUnload(
    _In_ WDFDRIVER Driver)
{
    UNREFERENCED_PARAMETER(Driver);

    if (XihGlobals.Substitute.CollectionDesc)
        HidP_FreeCollectionDescription(&XihGlobals.Substitute);
}

/**
 * @brief
 * Wake on gamepad input stays on unless WakeOnInputDeviceTypes exists and clears it.
 */
static
VOID
NTAPI
XihReadWakePolicy(VOID)
{
    DECLARE_CONST_UNICODE_STRING(Path, L"\\Registry\\Machine\\System\\Input");
    DECLARE_CONST_UNICODE_STRING(Name, L"WakeOnInputDeviceTypes");
    ULONG Types = 0;
    WDFKEY Key;

    if (!NT_SUCCESS(WdfRegistryOpenKey(NULL, &Path, KEY_QUERY_VALUE,
                                       WDF_NO_OBJECT_ATTRIBUTES, &Key)))
    {
        return;
    }

    XihGlobals.SuppressWake =
        NT_SUCCESS(WdfRegistryQueryValue(Key, &Name, sizeof(Types), &Types, NULL, NULL)) &&
        !(Types & XIH_WAKE_GAMEPAD);
    WdfRegistryClose(Key);
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG Config;
    PHIDP_PREPARSED_DATA Preparsed;
    NTSTATUS Status;

    WDF_DRIVER_CONFIG_INIT(&Config, XihEvtDeviceAdd);
    Config.EvtDriverUnload = XihEvtDriverUnload;

    Status = WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &Config,
                             WDF_NO_HANDLE);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = HidP_GetCollectionDescription((PHIDP_REPORT_DESCRIPTOR)XihSubstituteDescriptor,
                                           sizeof(XihSubstituteDescriptor), NonPagedPoolNx,
                                           &XihGlobals.Substitute);
    if (!NT_SUCCESS(Status))
        return Status;

    Preparsed = XihSubstitutePreparsed();
    Status = HidP_GetCaps(Preparsed, &XihGlobals.SubstituteCaps);
    if (!NT_SUCCESS(Status))
        return Status;

    XihReadWakePolicy();
    return STATUS_SUCCESS;
}
