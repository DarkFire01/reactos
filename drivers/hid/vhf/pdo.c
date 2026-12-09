/*
 * PROJECT:     ReactOS HID Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Virtual HID Framework driver, the HID child device
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "vhf.h"

#define NDEBUG
#include <debug.h>

/* Namespace for instance IDs derived from the report descriptor */
static const GUID VhfInstanceNamespace =
    {0x25962787, 0x1843, 0x4367, {0x84, 0x1E, 0xBF, 0x9C, 0x83, 0xF2, 0x48, 0x17}};

static const GUID VhfNullGuid = {0};

/* "VHF\VID_xxxx&PID_xxxx" plus the terminator */
#define VHF_VIDPID_CHARS 22

/* Caller supplied buffers copied into pool before the child is built */
typedef struct _VHF_CAPTURE
{
    PUCHAR Descriptor;
    USHORT DescriptorLength;
    PWSTR HardwareIds;
    USHORT HardwareIdsLength;
    PWSTR InstanceId;
    USHORT InstanceIdLength;
} VHF_CAPTURE, *PVHF_CAPTURE;

static EVT_WDF_DEVICE_SURPRISE_REMOVAL VhfChildEvtSurpriseRemoval;
static EVT_WDF_DEVICE_D0_ENTRY VhfChildEvtD0Entry;
static EVT_WDF_DEVICE_D0_EXIT VhfChildEvtD0Exit;
static EVT_WDF_DEVICE_ENABLE_WAKE_AT_BUS VhfChildEvtEnableWakeAtBus;
static EVT_WDF_DEVICE_DISABLE_WAKE_AT_BUS VhfChildEvtDisableWakeAtBus;
static EVT_WDF_OBJECT_CONTEXT_CLEANUP VhfChildEvtCleanup;
static EVT_WDF_OBJECT_CONTEXT_DESTROY VhfChildEvtDestroy;
static EVT_WDF_IO_QUEUE_IO_INTERNAL_DEVICE_CONTROL VhfChildEvtIoInternalDeviceControl;
static EVT_WDF_IO_QUEUE_IO_STOP VhfChildEvtIoStop;
static EVT_WDF_WORKITEM VhfChildEvtIdleWork;

/**
 * @brief
 * Copies Length bytes from the caller, probing first when it came from user mode.
 * Strings get an extra terminator so parsing never runs past the copy.
 */
static
NTSTATUS
NTAPI
VhfCaptureBuffer(
    _In_reads_bytes_(Length) PVOID Source,
    _In_ USHORT Length,
    _In_ KPROCESSOR_MODE RequestorMode,
    _In_ ULONG Alignment,
    _Outptr_ PVOID *Copy)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PUCHAR Buffer;

    *Copy = NULL;
    Buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, Length + sizeof(WCHAR), VHF_TAG);
    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;

    _SEH2_TRY
    {
        if (RequestorMode != KernelMode)
            ProbeForRead(Source, Length, Alignment);
        RtlCopyMemory(Buffer, Source, Length);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Buffer, VHF_TAG);
        return Status;
    }

    Buffer[Length] = 0;
    Buffer[Length + 1] = 0;
    *Copy = Buffer;
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
VhfCaptureFree(
    _Inout_ PVHF_CAPTURE Capture)
{
    if (Capture->Descriptor)
        ExFreePoolWithTag(Capture->Descriptor, VHF_TAG);
    if (Capture->HardwareIds)
        ExFreePoolWithTag(Capture->HardwareIds, VHF_TAG);
    if (Capture->InstanceId)
        ExFreePoolWithTag(Capture->InstanceId, VHF_TAG);
    RtlZeroMemory(Capture, sizeof(*Capture));
}

/**
 * @brief
 * Takes the report descriptor, hardware IDs and instance ID out of the create request.
 * Fields past InputLength belong to a newer layout and are treated as absent.
 */
static
NTSTATUS
NTAPI
VhfCaptureCreate(
    _In_reads_bytes_(InputLength) PVHFW_CREATE_IN Input,
    _In_ size_t InputLength,
    _In_ KPROCESSOR_MODE RequestorMode,
    _In_ BOOLEAN Is32Bit,
    _Out_ PVHF_CAPTURE Capture)
{
    PVOID Source;
    NTSTATUS Status;

    RtlZeroMemory(Capture, sizeof(*Capture));

    Source = VHFW_USER_PTR(Is32Bit, Input->ReportDescriptor);
    Capture->DescriptorLength = Input->ReportDescriptorLength;
    Status = VhfCaptureBuffer(Source,
                              Capture->DescriptorLength,
                              RequestorMode,
                              sizeof(UCHAR),
                              (PVOID *)&Capture->Descriptor);
    if (!NT_SUCCESS(Status))
        return Status;

    if (InputLength >= sizeof(*Input))
    {
        Source = VHFW_USER_PTR(Is32Bit, Input->HardwareIDs);
        if (Source && Input->HardwareIDsLength)
        {
            Capture->HardwareIdsLength = Input->HardwareIDsLength;
            Status = VhfCaptureBuffer(Source,
                                      Capture->HardwareIdsLength,
                                      RequestorMode,
                                      sizeof(WCHAR),
                                      (PVOID *)&Capture->HardwareIds);
            if (!NT_SUCCESS(Status))
                goto Fail;
        }
    }

    if (InputLength >= VHFW_CREATE_IN_NO_HWIDS)
    {
        Source = VHFW_USER_PTR(Is32Bit, Input->InstanceID);
        if (Source && Input->InstanceIDLength)
        {
            Capture->InstanceIdLength = Input->InstanceIDLength;
            Status = VhfCaptureBuffer(Source,
                                      Capture->InstanceIdLength,
                                      RequestorMode,
                                      sizeof(WCHAR),
                                      (PVOID *)&Capture->InstanceId);
            if (!NT_SUCCESS(Status))
                goto Fail;
        }
    }

    return STATUS_SUCCESS;

Fail:
    VhfCaptureFree(Capture);
    return Status;
}

/**
 * @brief
 * TRUE when a child of this FDO already uses the instance ID, compared without case.
 */
static
BOOLEAN
NTAPI
VhfInstanceIdTaken(
    _In_ PVHF_FDO Fdo,
    _In_ PCWSTR InstanceId,
    _In_ USHORT Length)
{
    WDFDEVICE Next = NULL;
    BOOLEAN Taken = FALSE;

    WdfFdoLockStaticChildListForIteration(Fdo->Device);
    while ((Next = WdfFdoRetrieveNextStaticChild(Fdo->Device, Next, WdfRetrieveAllChildren)) != NULL)
    {
        PVHF_CHILD Other = VhfChildGet(Next);

        if (Other->InstanceIDLength == Length &&
            Other->InstanceID != NULL &&
            _wcsnicmp(InstanceId, Other->InstanceID, Length / sizeof(WCHAR)) == 0)
        {
            Taken = TRUE;
            break;
        }
    }
    WdfFdoUnlockStaticChildListFromIteration(Fdo->Device);

    return Taken;
}

/**
 * @brief
 * Copies a GUID string into pool owned by the child.
 */
static
NTSTATUS
NTAPI
VhfGuidToInstanceId(
    _In_ const GUID *Guid,
    _Out_ PWSTR *InstanceId,
    _Out_ PUSHORT Length)
{
    UNICODE_STRING Text;
    NTSTATUS Status;
    PWSTR Copy;

    Status = RtlStringFromGUID(Guid, &Text);
    if (!NT_SUCCESS(Status))
        return Status;

    Copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, Text.MaximumLength, VHF_TAG);
    if (!Copy)
    {
        RtlFreeUnicodeString(&Text);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlCopyMemory(Copy, Text.Buffer, Text.Length);
    Copy[Text.Length / sizeof(WCHAR)] = UNICODE_NULL;
    *InstanceId = Copy;
    *Length = Text.MaximumLength;
    RtlFreeUnicodeString(&Text);
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Without a caller instance ID the child gets a name based GUID of its report
 * descriptor, or a random one when that name is already in use.
 */
static
NTSTATUS
NTAPI
VhfMakeInstanceId(
    _In_ PVHF_FDO Fdo,
    _In_ PVHF_CAPTURE Capture,
    _Out_ PWSTR *InstanceId,
    _Out_ PUSHORT Length)
{
    NTSTATUS Status;
    GUID Guid;

    *InstanceId = NULL;
    *Length = 0;

    if (Capture->InstanceId)
    {
        USHORT Chars = Capture->InstanceIdLength / sizeof(WCHAR);
        PWSTR Copy;

        if (VhfInstanceIdTaken(Fdo, Capture->InstanceId, Capture->InstanceIdLength))
            return STATUS_INVALID_PARAMETER;

        if (Chars == 0)
            return STATUS_INVALID_PARAMETER;

        Copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, Capture->InstanceIdLength, VHF_TAG);
        if (!Copy)
            return STATUS_INSUFFICIENT_RESOURCES;

        /* Truncation keeps the last slot for the terminator, which is wanted here */
        RtlStringCchCopyNW(Copy, Chars, Capture->InstanceId, Chars);
        *InstanceId = Copy;
        *Length = Capture->InstanceIdLength;
        return STATUS_SUCCESS;
    }

    Status = RtlGenerateClass5Guid(&VhfInstanceNamespace,
                                   Capture->Descriptor,
                                   Capture->DescriptorLength,
                                   &Guid);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = VhfGuidToInstanceId(&Guid, InstanceId, Length);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!VhfInstanceIdTaken(Fdo, *InstanceId, *Length))
        return STATUS_SUCCESS;

    ExFreePoolWithTag(*InstanceId, VHF_TAG);
    *InstanceId = NULL;
    *Length = 0;

    Status = ExUuidCreate(&Guid);
    if (!NT_SUCCESS(Status))
        return Status;

    return VhfGuidToInstanceId(&Guid, InstanceId, Length);
}

/**
 * @brief
 * HID_DEVICE_SYSTEM_VHF always leads. Caller hardware IDs follow, the first of
 * them doubling as the device ID; without them a VID/PID ID is made up.
 */
static
NTSTATUS
NTAPI
VhfAssignIds(
    _In_ PWDFDEVICE_INIT Init,
    _In_ PVHFW_CREATE_IN Input,
    _In_ PVHF_CAPTURE Capture)
{
    WCHAR VidPid[VHF_VIDPID_CHARS];
    BOOLEAN HaveDeviceId = FALSE;
    UNICODE_STRING Id;
    NTSTATUS Status;

    RtlInitUnicodeString(&Id, L"HID_DEVICE_SYSTEM_VHF");
    Status = WdfPdoInitAddHardwareID(Init, &Id);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Capture->HardwareIds)
    {
        PWSTR End = (PWSTR)((PUCHAR)Capture->HardwareIds + Capture->HardwareIdsLength);
        PWSTR Cursor = Capture->HardwareIds;

        while (Cursor < End && *Cursor != UNICODE_NULL)
        {
            Status = RtlUnicodeStringInit(&Id, Cursor);
            if (!NT_SUCCESS(Status))
                return Status;

            if (!HaveDeviceId)
            {
                Status = WdfPdoInitAssignDeviceID(Init, &Id);
                if (!NT_SUCCESS(Status))
                    return Status;
                HaveDeviceId = TRUE;
            }

            Status = WdfPdoInitAddHardwareID(Init, &Id);
            if (!NT_SUCCESS(Status))
                return Status;

            Cursor = (PWSTR)((PUCHAR)Cursor + Id.MaximumLength);
        }
    }
    else if (Input->VendorID != 0)
    {
        RtlStringCchPrintfW(VidPid,
                            RTL_NUMBER_OF(VidPid),
                            L"VHF\\VID_%04X&PID_%04X",
                            Input->VendorID,
                            Input->ProductID);
        Status = RtlUnicodeStringInit(&Id, VidPid);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = WdfPdoInitAddHardwareID(Init, &Id);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (!HaveDeviceId)
    {
        RtlInitUnicodeString(&Id, L"VHF\\HID_DEVICE_SYSTEM_VHF");
        Status = WdfPdoInitAssignDeviceID(Init, &Id);
    }

    return Status;
}

static
NTSTATUS
NTAPI
VhfAssignContainer(
    _In_ PWDFDEVICE_INIT Init,
    _In_ const GUID *ContainerId)
{
    UNICODE_STRING Text;
    NTSTATUS Status;

    if (IsEqualGUID(ContainerId, &VhfNullGuid))
        return STATUS_SUCCESS;

    Status = RtlStringFromGUID(ContainerId, &Text);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = WdfPdoInitAssignContainerID(Init, &Text);
    RtlFreeUnicodeString(&Text);
    return Status;
}

static
USHORT
NTAPI
VhfChildMaxInputLength(
    _In_ PVHF_CHILD Child)
{
    USHORT Longest = 0;
    ULONG Index;

    for (Index = 0; Index < Child->Collections.ReportIDsLength; Index++)
        Longest = max(Longest, Child->Collections.ReportIDs[Index].InputLength);

    return Longest;
}

USHORT
NTAPI
VhfChildMaxReportLength(
    _In_ PVHF_CHILD Child)
{
    PHIDP_REPORT_IDS Ids = Child->Collections.ReportIDs;
    USHORT Longest = 0;
    ULONG Index;

    for (Index = 0; Index < Child->Collections.ReportIDsLength; Index++)
    {
        Longest = max(Longest, Ids[Index].InputLength);
        Longest = max(Longest, Ids[Index].OutputLength);
        Longest = max(Longest, Ids[Index].FeatureLength);
    }

    return Longest;
}

static
NTSTATUS
NTAPI
VhfChildCreateQueues(
    _In_ PVHF_FDO Fdo,
    _In_ WDFDEVICE Device,
    _In_ PVHF_CHILD Child)
{
    WDF_IO_QUEUE_CONFIG Config;
    WDFQUEUE Queue;
    NTSTATUS Status;

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&Config, WdfIoQueueDispatchParallel);
    Config.EvtIoInternalDeviceControl = VhfChildEvtIoInternalDeviceControl;
    if (Fdo->IdleSupported)
        Config.EvtIoStop = VhfChildEvtIoStop;
    Status = WdfIoQueueCreate(Device, &Config, WDF_NO_OBJECT_ATTRIBUTES, &Queue);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Reset and idle requests wait here even while the child is powered down */
    WDF_IO_QUEUE_CONFIG_INIT(&Config, WdfIoQueueDispatchManual);
    Config.PowerManaged = WdfFalse;
    Status = WdfIoQueueCreate(Device, &Config, WDF_NO_OBJECT_ATTRIBUTES, &Child->ResetQueue);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Fdo->IdleSupported)
    {
        Status = WdfIoQueueCreate(Device, &Config, WDF_NO_OBJECT_ATTRIBUTES, &Child->IdleQueue);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    Status = VhfReadLoopInit(&Child->Read, Device, VhfChildMaxInputLength(Child));
    if (!NT_SUCCESS(Status))
        return Status;

    return VhfPullLoopInit(&Child->Pull, Device, Child->Callbacks, VhfChildMaxReportLength(Child));
}

static
VOID
NTAPI
VhfChildSetCapabilities(
    _In_ PVHF_FDO Fdo,
    _In_ WDFDEVICE Device)
{
    WDF_DEVICE_POWER_CAPABILITIES PowerCaps;
    WDF_DEVICE_PNP_CAPABILITIES PnpCaps;

    WDF_DEVICE_PNP_CAPABILITIES_INIT(&PnpCaps);
    PnpCaps.UniqueID = WdfFalse;
    PnpCaps.SurpriseRemovalOK = WdfTrue;
    WdfDeviceSetPnpCapabilities(Device, &PnpCaps);

    if (!Fdo->IdleSupported)
        return;

    WDF_DEVICE_POWER_CAPABILITIES_INIT(&PowerCaps);
    PowerCaps.WakeFromD3 = WdfTrue;
    PowerCaps.DeviceWake = PowerDeviceD3;
    PowerCaps.SystemWake = PowerSystemWorking;
    WdfDeviceSetPowerCapabilities(Device, &PowerCaps);
}

NTSTATUS
NTAPI
VhfChildCreate(
    _In_ PVHF_FDO Fdo,
    _In_opt_ WDFFILEOBJECT Owner,
    _In_reads_bytes_(InputLength) PVHFW_CREATE_IN Input,
    _In_ size_t InputLength,
    _In_ KPROCESSOR_MODE RequestorMode,
    _In_ BOOLEAN Is32Bit,
    _Out_ WDFDEVICE *ChildDevice)
{
    WDF_PNPPOWER_EVENT_CALLBACKS PnpPower;
    WDF_OBJECT_ATTRIBUTES RequestAttributes;
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDF_PDO_EVENT_CALLBACKS PdoEvents;
    PWDFDEVICE_INIT Init;
    UNICODE_STRING Text;
    WDFDEVICE Device = NULL;
    PWSTR InstanceId = NULL;
    USHORT InstanceIdLength;
    VHF_CAPTURE Capture;
    PVHF_CHILD Child;
    NTSTATUS Status;

    PAGED_CODE();

    *ChildDevice = NULL;

    Init = WdfPdoInitAllocate(Fdo->Device);
    if (!Init)
        return STATUS_INSUFFICIENT_RESOURCES;

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&PnpPower);
    PnpPower.EvtDeviceSurpriseRemoval = VhfChildEvtSurpriseRemoval;
    if (Fdo->IdleSupported)
    {
        PnpPower.EvtDeviceD0Entry = VhfChildEvtD0Entry;
        PnpPower.EvtDeviceD0Exit = VhfChildEvtD0Exit;
    }
    WdfDeviceInitSetPnpPowerEventCallbacks(Init, &PnpPower);

    if (Fdo->IdleSupported)
    {
        WDF_PDO_EVENT_CALLBACKS_INIT(&PdoEvents);
        PdoEvents.EvtDeviceEnableWakeAtBus = VhfChildEvtEnableWakeAtBus;
        PdoEvents.EvtDeviceDisableWakeAtBus = VhfChildEvtDisableWakeAtBus;
        WdfPdoInitSetEventCallbacks(Init, &PdoEvents);
    }

    Status = VhfCaptureCreate(Input, InputLength, RequestorMode, Is32Bit, &Capture);
    if (!NT_SUCCESS(Status))
    {
        WdfDeviceInitFree(Init);
        return Status;
    }

    Status = VhfAssignIds(Init, Input, &Capture);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Status = VhfMakeInstanceId(Fdo, &Capture, &InstanceId, &InstanceIdLength);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Status = RtlUnicodeStringInit(&Text, InstanceId);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Status = WdfPdoInitAssignInstanceID(Init, &Text);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Status = VhfAssignContainer(Init, &Input->ContainerID);
    if (!NT_SUCCESS(Status))
        goto Fail;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&RequestAttributes, VHF_HID_REQUEST);
    WdfDeviceInitSetRequestAttributes(Init, &RequestAttributes);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, VHF_CHILD);
    Attributes.EvtCleanupCallback = VhfChildEvtCleanup;
    Attributes.EvtDestroyCallback = VhfChildEvtDestroy;
    Status = WdfDeviceCreate(&Init, &Attributes, &Device);
    if (!NT_SUCCESS(Status))
        goto Fail;

    VhfChildSetCapabilities(Fdo, Device);

    Child = VhfChildGet(Device);
    InitializeListHead(&Child->Link);
    Child->Device = Device;
    Child->Parent = Fdo->Device;
    Child->Owner = Owner;
    Child->PowerState = WdfPowerDeviceInvalid;
    Child->WakeArmed = FALSE;
    Child->VendorID = Input->VendorID;
    Child->ProductID = Input->ProductID;
    Child->VersionNumber = Input->VersionNumber;
    Child->Callbacks = Input->Callbacks;
    Child->InstanceID = InstanceId;
    Child->InstanceIDLength = InstanceIdLength;
    InstanceId = NULL;

    /* An empty descriptor still gets a buffer so the parser reports the error */
    Child->ReportDescriptorLength = Capture.DescriptorLength;
    Child->ReportDescriptor = Capture.Descriptor;
    Capture.Descriptor = NULL;

    Status = HidP_GetCollectionDescription(Child->ReportDescriptor,
                                           Child->ReportDescriptorLength,
                                           NonPagedPoolNx,
                                           &Child->Collections);
    if (!NT_SUCCESS(Status))
        goto Fail;
    Child->CollectionsValid = TRUE;

    Status = VhfChildCreateQueues(Fdo, Device, Child);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Status = WdfFdoAddStaticChild(Fdo->Device, Device);
    if (!NT_SUCCESS(Status))
        goto Fail;

    VhfCaptureFree(&Capture);
    *ChildDevice = Device;
    return STATUS_SUCCESS;

Fail:
    DPRINT1("VhfChildCreate failed 0x%08lx\n", Status);
    if (Init)
        WdfDeviceInitFree(Init);
    if (Device)
        WdfObjectDelete(Device);
    if (InstanceId)
        ExFreePoolWithTag(InstanceId, VHF_TAG);
    VhfCaptureFree(&Capture);
    return Status;
}

/**
 * @brief
 * Fails the client's parked waits and drops the child from the FDO list.
 */
static
VOID
NTAPI
VhfChildEvtCleanup(
    _In_ WDFOBJECT Object)
{
    PVHF_CHILD Child = VhfChildGet((WDFDEVICE)Object);
    PVHF_FDO Fdo;

    VhfLoopsShutdown(Child);

    if (!Child->Parent)
        return;

    Fdo = VhfFdoGet(Child->Parent);
    WdfSpinLockAcquire(Fdo->ChildLock);
    if (!IsListEmpty(&Child->Link))
    {
        RemoveEntryList(&Child->Link);
        InitializeListHead(&Child->Link);
    }
    WdfSpinLockRelease(Fdo->ChildLock);
}

static
VOID
NTAPI
VhfChildEvtDestroy(
    _In_ WDFOBJECT Object)
{
    PVHF_CHILD Child = VhfChildGet((WDFDEVICE)Object);

    if (Child->Read.Staging)
        ExFreePoolWithTag(Child->Read.Staging, VHF_TAG);
    if (Child->ReportDescriptor)
        ExFreePoolWithTag(Child->ReportDescriptor, VHF_TAG);
    if (Child->CollectionsValid)
        HidP_FreeCollectionDescription(&Child->Collections);
    if (Child->InstanceID)
        ExFreePoolWithTag(Child->InstanceID, VHF_TAG);
}

static
VOID
NTAPI
VhfChildEvtSurpriseRemoval(
    _In_ WDFDEVICE Device)
{
    DPRINT("Child %p surprise removed\n", Device);
}

static
NTSTATUS
NTAPI
VhfChildEvtD0Entry(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE PreviousState)
{
    UNREFERENCED_PARAMETER(PreviousState);

    VhfChildGet(Device)->PowerState = WdfPowerDeviceD0;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
VhfChildEvtD0Exit(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE TargetState)
{
    VhfChildGet(Device)->PowerState = TargetState;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
VhfChildEvtEnableWakeAtBus(
    _In_ WDFDEVICE Device,
    _In_ SYSTEM_POWER_STATE PowerState)
{
    UNREFERENCED_PARAMETER(PowerState);

    VhfChildGet(Device)->WakeArmed = TRUE;
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
VhfChildEvtDisableWakeAtBus(
    _In_ WDFDEVICE Device)
{
    VhfChildGet(Device)->WakeArmed = FALSE;
}

static
NTSTATUS
NTAPI
VhfGetHidDescriptor(
    _In_ PVHF_CHILD Child,
    _In_ WDFREQUEST Request)
{
    PHID_DESCRIPTOR Descriptor;
    NTSTATUS Status;

    Status = WdfRequestRetrieveOutputBuffer(Request, sizeof(*Descriptor), (PVOID *)&Descriptor, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Descriptor->bLength = sizeof(*Descriptor);
    Descriptor->bDescriptorType = HID_HID_DESCRIPTOR_TYPE;
    Descriptor->bcdHID = 0x0001;
    Descriptor->bCountry = 0;
    Descriptor->bNumDescriptors = 1;
    Descriptor->DescriptorList[0].bReportType = HID_REPORT_DESCRIPTOR_TYPE;
    Descriptor->DescriptorList[0].wReportLength = Child->ReportDescriptorLength;
    WdfRequestSetInformation(Request, sizeof(*Descriptor));
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
VhfGetReportDescriptor(
    _In_ PVHF_CHILD Child,
    _In_ WDFREQUEST Request)
{
    PVOID Buffer;
    NTSTATUS Status;

    Status = WdfRequestRetrieveOutputBuffer(Request, Child->ReportDescriptorLength, &Buffer, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlCopyMemory(Buffer, Child->ReportDescriptor, Child->ReportDescriptorLength);
    WdfRequestSetInformation(Request, Child->ReportDescriptorLength);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
VhfGetAttributes(
    _In_ PVHF_CHILD Child,
    _In_ WDFREQUEST Request)
{
    PHID_DEVICE_ATTRIBUTES Attributes;
    NTSTATUS Status;

    Status = WdfRequestRetrieveOutputBuffer(Request, sizeof(*Attributes), (PVOID *)&Attributes, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Attributes->Size = sizeof(*Attributes);
    Attributes->VendorID = Child->VendorID;
    Attributes->ProductID = Child->ProductID;
    Attributes->VersionNumber = Child->VersionNumber;
    WdfRequestSetInformation(Request, sizeof(*Attributes));
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Fixed manufacturer, product and serial strings; the language half of the ID is ignored.
 */
static
NTSTATUS
NTAPI
VhfGetString(
    _In_ WDFREQUEST Request)
{
    WDF_REQUEST_PARAMETERS Params;
    PCWSTR Text;
    size_t Bytes;
    PVOID Buffer;
    NTSTATUS Status;

    WDF_REQUEST_PARAMETERS_INIT(&Params);
    WdfRequestGetParameters(Request, &Params);

    switch ((USHORT)(ULONG_PTR)Params.Parameters.DeviceIoControl.Type3InputBuffer)
    {
        case HID_STRING_ID_IMANUFACTURER:
            Text = L"Microsoft";
            break;
        case HID_STRING_ID_IPRODUCT:
            Text = L"HID VHF Driver";
            break;
        case HID_STRING_ID_ISERIALNUMBER:
            Text = L"1.0";
            break;
        default:
            return STATUS_INVALID_PARAMETER;
    }

    Bytes = (wcslen(Text) + 1) * sizeof(WCHAR);
    if (Params.Parameters.DeviceIoControl.OutputBufferLength < Bytes)
        return STATUS_BUFFER_TOO_SMALL;

    Status = WdfRequestRetrieveOutputBuffer(Request, Bytes, &Buffer, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlCopyMemory(Buffer, Text, Bytes);
    WdfRequestSetInformation(Request, Bytes);
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Runs the idle callback at PASSIVE_LEVEL, then holds the request until it is cancelled.
 */
static
VOID
NTAPI
VhfChildEvtIdleWork(
    _In_ WDFWORKITEM WorkItem)
{
    PVHF_IDLE_ITEM Item = VhfIdleItemGet(WorkItem);
    PHID_SUBMIT_IDLE_NOTIFICATION_CALLBACK_INFO Info;
    NTSTATUS Status;

    Status = WdfRequestRetrieveInputBuffer(Item->Request, sizeof(*Info), (PVOID *)&Info, NULL);
    if (NT_SUCCESS(Status) && !Info->IdleCallback)
        Status = STATUS_INVALID_PARAMETER;

    if (NT_SUCCESS(Status))
    {
        Info->IdleCallback(Info->IdleContext);
        Status = WdfRequestForwardToIoQueue(Item->Request, VhfChildGet(Item->Child)->IdleQueue);
    }

    if (!NT_SUCCESS(Status))
        WdfRequestComplete(Item->Request, Status);

    WdfObjectDelete(WorkItem);
}

static
NTSTATUS
NTAPI
VhfQueueIdleRequest(
    _In_ PVHF_CHILD Child,
    _In_ WDFREQUEST Request)
{
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDF_WORKITEM_CONFIG Config;
    WDFWORKITEM WorkItem;
    PVHF_IDLE_ITEM Item;
    NTSTATUS Status;

    WDF_WORKITEM_CONFIG_INIT(&Config, VhfChildEvtIdleWork);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, VHF_IDLE_ITEM);
    Attributes.ParentObject = Child->Device;

    Status = WdfWorkItemCreate(&Config, &Attributes, &WorkItem);
    if (!NT_SUCCESS(Status))
        return Status;

    Item = VhfIdleItemGet(WorkItem);
    Item->Child = Child->Device;
    Item->Request = Request;
    WdfWorkItemEnqueue(WorkItem);
    return STATUS_PENDING;
}

static
VOID
NTAPI
VhfChildEvtIoInternalDeviceControl(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputBufferLength,
    _In_ size_t InputBufferLength,
    _In_ ULONG IoControlCode)
{
    PVHF_CHILD Child = VhfChildGet(WdfIoQueueGetDevice(Queue));
    PVHF_FDO Fdo = VhfFdoGet(Child->Parent);
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(InputBufferLength);

    switch (IoControlCode)
    {
        case IOCTL_HID_GET_DEVICE_DESCRIPTOR:
            Status = VhfGetHidDescriptor(Child, Request);
            break;

        case IOCTL_HID_GET_REPORT_DESCRIPTOR:
            Status = VhfGetReportDescriptor(Child, Request);
            break;

        case IOCTL_HID_READ_REPORT:
            Status = VhfReadLoopHidRead(&Child->Read, Request);
            break;

        case IOCTL_HID_WRITE_REPORT:
        case IOCTL_HID_SET_FEATURE:
        case IOCTL_HID_GET_FEATURE:
        case IOCTL_HID_GET_INPUT_REPORT:
            Status = VhfPullLoopHidRequest(&Child->Pull, Request, IoControlCode);
            break;

        case IOCTL_HID_GET_STRING:
            Status = VhfGetString(Request);
            break;

        case IOCTL_HID_GET_DEVICE_ATTRIBUTES:
            Status = VhfGetAttributes(Child, Request);
            break;

        case IOCTL_HID_SEND_IDLE_NOTIFICATION_REQUEST:
            if (Fdo->IdleSupported)
                Status = VhfQueueIdleRequest(Child, Request);
            else
                Status = STATUS_NOT_SUPPORTED;
            break;

        case IOCTL_HID_DEVICERESET_NOTIFICATION:
            Status = WdfRequestForwardToIoQueue(Request, Child->ResetQueue);
            if (NT_SUCCESS(Status))
                Status = STATUS_PENDING;
            break;

        default:
            Status = STATUS_NOT_SUPPORTED;
            break;
    }

    if (Status != STATUS_PENDING)
        WdfRequestComplete(Request, Status);
}

/**
 * @brief
 * An idle notification held by the work item is released on suspend.
 */
static
VOID
NTAPI
VhfChildEvtIoStop(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ ULONG ActionFlags)
{
    WDF_REQUEST_PARAMETERS Params;

    UNREFERENCED_PARAMETER(Queue);

    WDF_REQUEST_PARAMETERS_INIT(&Params);
    WdfRequestGetParameters(Request, &Params);

    if (Params.Type == WdfRequestTypeDeviceControlInternal &&
        Params.Parameters.DeviceIoControl.IoControlCode == IOCTL_HID_SEND_IDLE_NOTIFICATION_REQUEST &&
        (ActionFlags & WdfRequestStopActionSuspend))
    {
        WdfRequestStopAcknowledge(Request, FALSE);
    }
}

/**
 * @brief
 * Power queries only make sense when the FDO has exactly one child.
 */
static
PVHF_CHILD
NTAPI
VhfOnlyChildLocked(
    _In_ PVHF_FDO Fdo)
{
    PLIST_ENTRY First = Fdo->Children.Flink;

    if (First == &Fdo->Children || First->Flink != &Fdo->Children)
        return NULL;

    return CONTAINING_RECORD(First, VHF_CHILD, Link);
}

NTSTATUS
NTAPI
VhfChildResetDone(
    _In_ PVHF_FDO Fdo,
    _In_ WDFREQUEST Request)
{
    WDFREQUEST Pending;
    PVHF_CHILD Child;
    PULONG64 Handle;
    NTSTATUS Status;

    Status = WdfRequestRetrieveInputBuffer(Request, sizeof(*Handle), (PVOID *)&Handle, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = VhfFindChild(Fdo, *Handle, &Child);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = WdfIoQueueRetrieveNextRequest(Child->ResetQueue, &Pending);
    if (NT_SUCCESS(Status))
        WdfRequestComplete(Pending, STATUS_SUCCESS);

    return Status;
}

NTSTATUS
NTAPI
VhfChildQueryPower(
    _In_ PVHF_FDO Fdo,
    _In_ WDFREQUEST Request)
{
    PVHFW_POWER_OUT Output;
    PVHF_CHILD Child;
    NTSTATUS Status;

    Status = WdfRequestRetrieveOutputBuffer(Request, sizeof(*Output), (PVOID *)&Output, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    WdfSpinLockAcquire(Fdo->ChildLock);
    Child = VhfOnlyChildLocked(Fdo);
    if (Child)
    {
        switch (Child->PowerState)
        {
            case WdfPowerDeviceInvalid:
            case WdfPowerDeviceD0:
            case WdfPowerDeviceD1:
            case WdfPowerDeviceD2:
            case WdfPowerDeviceD3:
                Output->DeviceState = Child->PowerState;
                break;
            case WdfPowerDeviceD3Final:
                Output->DeviceState = WdfPowerDeviceD3;
                break;
            default:
                Output->DeviceState = WdfPowerDeviceInvalid;
                break;
        }
        Output->WakeArmed = Child->WakeArmed;
        WdfRequestSetInformation(Request, sizeof(*Output));
    }
    WdfSpinLockRelease(Fdo->ChildLock);

    return Child ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

NTSTATUS
NTAPI
VhfChildWakeStatus(
    _In_ PVHF_FDO Fdo,
    _In_ WDFREQUEST Request)
{
    PVHFW_WAKE_IN Input;
    PVHF_CHILD Child;
    NTSTATUS Status;

    Status = WdfRequestRetrieveInputBuffer(Request, sizeof(*Input), (PVOID *)&Input, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    WdfSpinLockAcquire(Fdo->ChildLock);
    Child = VhfOnlyChildLocked(Fdo);
    if (Child)
        Status = WdfDeviceIndicateWakeStatus(Child->Device, Input->Status);
    else
        Status = STATUS_UNSUCCESSFUL;
    WdfSpinLockRelease(Fdo->ChildLock);

    return Status;
}
