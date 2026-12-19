/*
 * PROJECT:     ReactOS Indirect Display Driver Class Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Adapter setup and the message channel to dxgkrnl
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "iddcxp.h"

/* Adapter flag bits a 1.11 client may pass; bit 27 is reserved for the OS */
#define IDD_ADAPTER_FLAGS_ALLOWED 0x080000FF
#define IDD_ADAPTER_FLAG_OS_RESERVED 0x08000000

C_ASSERT(sizeof(IDD_START_ADAPTER_DATA) == 600);
C_ASSERT(sizeof(IDD_ESCAPE_DATA) == 48);
C_ASSERT(sizeof(IDD_KERNEL_START_ADAPTER_COMPLETE) == 48);
C_ASSERT(sizeof(IDD_KERNEL_START_ADAPTER_COMPLETE_OUT) == 16);
C_ASSERT(sizeof(IDD_KERNEL_SET_SWAPCHAIN) == 32);
C_ASSERT(sizeof(IDD_DEVICE_PROPERTY) == 28);

static
BOOLEAN
IddIsValidEndpointVersion(
    _In_opt_ const IDDCX_ENDPOINT_VERSION *Version)
{
    if (Version == NULL || Version->Size != sizeof(*Version))
        return FALSE;

    return Version->MajorVer != 0 || Version->MinorVer != 0 || Version->Build != 0 || Version->SKU != 0;
}

/**
 * @brief
 * Checks the adapter capabilities a client passes to IddCxAdapterInitAsync.
 */
static
NTSTATUS
IddValidateAdapterCaps(
    _In_opt_ const IDDCX_ADAPTER_CAPS *Caps)
{
    const IDDCX_ENDPOINT_DIAGNOSTIC_INFO *Endpoint;

    if (Caps == NULL || Caps->Size != sizeof(*Caps))
        return STATUS_INVALID_PARAMETER;

    Endpoint = &Caps->EndPointDiagnostics;
    if (Endpoint->Size != sizeof(*Endpoint))
        return STATUS_INVALID_PARAMETER;

    if (Endpoint->pEndPointFriendlyName == NULL ||
        Endpoint->pEndPointModelName == NULL ||
        Endpoint->pEndPointManufacturerName == NULL)
    {
        IDD_ERROR("IddCx: endpoint names are required\n");
        return STATUS_INVALID_PARAMETER;
    }

    if (!IddIsValidEndpointVersion(Endpoint->pHardwareVersion) ||
        !IddIsValidEndpointVersion(Endpoint->pFirmwareVersion))
    {
        IDD_ERROR("IddCx: endpoint hardware and firmware versions are required\n");
        return STATUS_INVALID_PARAMETER;
    }

    if ((Endpoint->TransmissionType < IDDCX_TRANSMISSION_TYPE_WIRED_USB ||
         Endpoint->TransmissionType > IDDCX_TRANSMISSION_TYPE_WIRELESS_OTHER) &&
        Endpoint->TransmissionType != IDDCX_TRANSMISSION_TYPE_OTHER)
    {
        IDD_ERROR("IddCx: transmission type %u is not valid\n", Endpoint->TransmissionType);
        return STATUS_INVALID_PARAMETER;
    }

    if (Endpoint->GammaSupport < IDDCX_FEATURE_IMPLEMENTATION_NONE ||
        Endpoint->GammaSupport > IDDCX_FEATURE_IMPLEMENTATION_SOFTWARE)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if ((Caps->Flags & ~IDD_ADAPTER_FLAGS_ALLOWED) != 0)
    {
        IDD_ERROR("IddCx: adapter flags 0x%x are not valid\n", Caps->Flags);
        return STATUS_INVALID_PARAMETER;
    }

    if ((Caps->Flags & IDDCX_ADAPTER_FLAGS_REMOTE_ALL_CURSOR_POSITION) &&
        !(Caps->Flags & IDDCX_ADAPTER_FLAGS_REMOTE_SESSION_DRIVER))
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (Caps->MaxMonitorsSupported > IDD_MAX_MONITORS ||
        Caps->StaticDesktopReencodeFrameCount > IDD_MAX_REENCODE_FRAMES)
    {
        return STATUS_INVALID_PARAMETER;
    }

    return STATUS_SUCCESS;
}

NTSTATUS
IddAdapterSendUserMessage(
    _In_ PIDD_ADAPTER Adapter,
    _In_ ULONG InputSize,
    _In_reads_bytes_opt_(InputSize) PVOID Input,
    _In_ ULONG OutputSize,
    _Out_writes_bytes_opt_(OutputSize) PVOID Output,
    _In_ ULONG EscapeCode,
    _Out_opt_ PULONG BytesReturned)
{
    D3DKMT_ESCAPE Escape;
    IDD_ESCAPE_DATA Data;
    NTSTATUS Status;

    RtlZeroMemory(&Data, sizeof(Data));
    Data.hAdapter = Adapter->KmtAdapter;
    Data.EscapeCode = EscapeCode;
    Data.InputSize = InputSize;
    Data.InputBuffer = Input;
    Data.OutputSize = OutputSize;
    Data.OutputBuffer = Output;

    RtlZeroMemory(&Escape, sizeof(Escape));
    Escape.Type = (D3DKMT_ESCAPETYPE)IDD_ESCAPE_TYPE;
    Escape.pPrivateDriverData = &Data;
    Escape.PrivateDriverDataSize = sizeof(Data);

    Status = D3DKMTEscape(&Escape);
    if (BytesReturned != NULL)
        *BytesReturned = Data.BytesReturned;

    return Status;
}

/**
 * @brief
 * Checks the client callbacks against the adapter flags and the client version.
 */
static
NTSTATUS
IddCheckAdapterCallbacks(
    _In_ PIDD_ADAPTER Adapter)
{
    const IDD_CX_CLIENT_CONFIG *Config = &Adapter->Device->Config;
    BOOLEAN AllTargetModes = (Adapter->Flags & IDDCX_ADAPTER_FLAGS_REMOTE_ALL_TARGET_MODES_MONITOR_COMPATIBLE) != 0;
    ULONG V2Count;

    if (Adapter->Flags & IDDCX_ADAPTER_FLAGS_REMOTE_SESSION_DRIVER)
    {
        if (!(Adapter->Flags & IDDCX_ADAPTER_FLAGS_USE_SMALLEST_MODE))
            return STATUS_NOT_SUPPORTED;
    }
    else if (AllTargetModes)
    {
        return STATUS_NOT_SUPPORTED;
    }

    if (Adapter->Device->ClientMinor >= 10)
    {
        V2Count = (Config->EvtIddCxParseMonitorDescription2 != NULL || AllTargetModes) +
                  (Config->EvtIddCxAdapterCommitModes2 != NULL) +
                  (Config->EvtIddCxMonitorQueryTargetModes2 != NULL || AllTargetModes);
        if (V2Count != 0 && V2Count != 3)
        {
            IDD_ERROR("IddCx: the 2 versions of the mode callbacks must be supplied together\n");
            return STATUS_INVALID_PARAMETER;
        }

        Adapter->ModesV2 = (V2Count == 3);
    }

    if (Config->EvtIddCxAdapterInitFinished == NULL ||
        Config->EvtIddCxMonitorAssignSwapChain == NULL ||
        Config->EvtIddCxMonitorUnassignSwapChain == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (!Adapter->ModesV2 &&
        (Config->EvtIddCxAdapterCommitModes == NULL || Config->EvtIddCxMonitorQueryTargetModes == NULL))
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (!AllTargetModes)
    {
        if (!Adapter->ModesV2 && Config->EvtIddCxParseMonitorDescription == NULL)
            return STATUS_INVALID_PARAMETER;

        if (Config->EvtIddCxMonitorGetDefaultDescriptionModes == NULL)
            return STATUS_INVALID_PARAMETER;
    }

    if (Adapter->Flags & IDDCX_ADAPTER_FLAGS_CAN_PROCESS_FP16)
    {
        if (!Adapter->ModesV2 ||
            Config->EvtIddCxAdapterQueryTargetInfo == NULL ||
            Config->EvtIddCxMonitorSetDefaultHdrMetaData == NULL)
        {
            IDD_ERROR("IddCx: FP16 adapters need the HDR callbacks\n");
            return STATUS_INVALID_PARAMETER;
        }
    }

    if (Adapter->Device->ClientMinor >= 11)
    {
        if (!IddCheckOsFeatureSupportCalled)
        {
            IDD_ERROR("IddCx: 1.11 clients must call IddCxCheckOsFeatureSupport first\n");
            return STATUS_INVALID_PARAMETER;
        }

        if (Adapter->Flags & IDDCX_ADAPTER_FLAGS_PREFER_PHYSICALLY_CONTIGUOUS)
            return STATUS_INVALID_PARAMETER;
    }

    return STATUS_SUCCESS;
}

static
NTSTATUS
IddQueryInstanceId(
    _In_ PIDD_ADAPTER Adapter,
    _Out_writes_(Count) PWCHAR Buffer,
    _In_ ULONG Count)
{
    WDF_DEVICE_PROPERTY_DATA PropertyData;
    DEVPROPTYPE Type;
    WDFMEMORY Memory;
    size_t Size;
    PWCHAR Id;
    NTSTATUS Status;

    WDF_DEVICE_PROPERTY_DATA_INIT(&PropertyData, &DEVPKEY_Device_InstanceId);
    Status = WdfDeviceAllocAndQueryPropertyEx(Adapter->Device->Device,
                                              &PropertyData,
                                              PagedPool,
                                              WDF_NO_OBJECT_ATTRIBUTES,
                                              &Memory,
                                              &Type);
    if (!NT_SUCCESS(Status))
        return Status;

    Id = (PWCHAR)WdfMemoryGetBuffer(Memory, &Size);
    Size /= sizeof(WCHAR);
    if (Size >= Count)
    {
        WdfObjectDelete(Memory);
        return STATUS_BUFFER_OVERFLOW;
    }

    RtlZeroMemory(Buffer, Count * sizeof(WCHAR));
    RtlCopyMemory(Buffer, Id, Size * sizeof(WCHAR));
    WdfObjectDelete(Memory);
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Fills in a new adapter from the client's capabilities and asks dxgkrnl to
 * start it. dxgkrnl answers later with START_ADAPTER_COMPLETE.
 */
static
NTSTATUS
IddAdapterInit(
    _In_ PIDD_ADAPTER Adapter,
    _In_ IDDCX_ADAPTER Object,
    _In_ PIDD_DEVICE IddDevice,
    _In_ const IDDCX_ADAPTER_CAPS *Caps)
{
    const IDD_CX_CLIENT_CONFIG *Config = &IddDevice->Config;
    IDD_START_ADAPTER_DATA Start;
    BOOLEAN Miracast;
    NTSTATUS Status;

    Adapter->Object = Object;
    Adapter->Device = IddDevice;
    Adapter->Flags = Caps->Flags;
    Adapter->MaxMonitors = Caps->MaxMonitorsSupported;
    Adapter->MaxDisplayPipelineRate = Caps->MaxDisplayPipelineRate;
    Adapter->TransmissionType = Caps->EndPointDiagnostics.TransmissionType;
    Adapter->GammaSupport = Caps->EndPointDiagnostics.GammaSupport;
    Adapter->StaticDesktopReencodeFrameCount = Caps->StaticDesktopReencodeFrameCount;
    InitializeSRWLock(&Adapter->MonitorLock);

    Status = IddCheckAdapterCallbacks(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!AllocateLocallyUniqueId(&Adapter->IddLuid))
        return STATUS_UNSUCCESSFUL;

    RtlZeroMemory(&Start, sizeof(Start));
    Status = IddQueryInstanceId(Adapter, Start.DeviceInstanceId, ARRAYSIZE(Start.DeviceInstanceId));
    if (!NT_SUCCESS(Status))
    {
        IDD_ERROR("IddCx: device instance ID query failed 0x%lx\n", Status);
        return Status;
    }

    Miracast = (Adapter->TransmissionType == IDDCX_TRANSMISSION_TYPE_WIRED_MIRACAST ||
                Adapter->TransmissionType == IDDCX_TRANSMISSION_TYPE_WIRELESS_MIRACAST);

    Start.IsMiracast = Miracast;
    Start.IsVirtualMonitorDevice = 0;
    Start.OpmEnabled = (IddDevice->OpmMode == 2);
    Start.UseSmallestMode = (Adapter->Flags & IDDCX_ADAPTER_FLAGS_USE_SMALLEST_MODE) != 0;
    Start.PreferPrecisePresentRegions = (Adapter->Flags & IDDCX_ADAPTER_FLAGS_PREFER_PRECISE_PRESENT_REGIONS) != 0;
    Start.AllTargetModesMonitorCompatible =
        Miracast || (Adapter->Flags & IDDCX_ADAPTER_FLAGS_REMOTE_ALL_TARGET_MODES_MONITOR_COMPATIBLE) != 0;
    Start.MiracastOrRemote = Miracast || (Adapter->Flags & IDDCX_ADAPTER_FLAGS_REMOTE_SESSION_DRIVER) != 0;
    Start.GammaSupported = (Adapter->GammaSupport != IDDCX_FEATURE_IMPLEMENTATION_NONE);
    Start.I2CSupported = (Config->EvtIddCxMonitorI2CTransmit != NULL && Config->EvtIddCxMonitorI2CReceive != NULL);
    Start.RemoteSessionDriver = (Adapter->Flags & IDDCX_ADAPTER_FLAGS_REMOTE_SESSION_DRIVER) != 0;
    Start.RemoteAllCursorPosition = (Adapter->Flags & IDDCX_ADAPTER_FLAGS_REMOTE_ALL_CURSOR_POSITION) != 0;
    Start.PreferPhysicallyContiguous = (Adapter->Flags & IDDCX_ADAPTER_FLAGS_PREFER_PHYSICALLY_CONTIGUOUS) != 0;
    Start.AdapterFlag8000000 = (Adapter->Flags & IDD_ADAPTER_FLAG_OS_RESERVED) != 0;
    Start.CanProcessFp16 = (Adapter->Flags & IDDCX_ADAPTER_FLAGS_CAN_PROCESS_FP16) != 0;
    Start.AtomicI2CSupported = 0;
    Start.MaxMonitorsSupported = Adapter->MaxMonitors;
    Start.MaxDisplayPipelineRate = Adapter->MaxDisplayPipelineRate;

    Status = IddAdapterSendUserMessage(Adapter, sizeof(Start), &Start, 0, NULL, IddEscapeStartAdapter, NULL);
    if (!NT_SUCCESS(Status))
    {
        IDD_ERROR("IddCx: START_ADAPTER escape failed 0x%lx\n", Status);
        return Status;
    }

    Adapter->State = IddAdapterStarting;
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
IddEvtAdapterDestroy(
    _In_ WDFOBJECT Object)
{
    PIDD_ADAPTER Adapter = IddGetAdapter(Object);
    D3DKMT_CLOSEADAPTER Close;

    if (Adapter == NULL)
        return;

    if (Adapter->Device != NULL && Adapter->Device->Adapter == Adapter)
        Adapter->Device->Adapter = NULL;

    if (Adapter->KmtAdapter != 0)
    {
        Close.hAdapter = Adapter->KmtAdapter;
        D3DKMTCloseAdapter(&Close);
        Adapter->KmtAdapter = 0;
    }
}

NTSTATUS
NTAPI
IddCxAdapterInitAsyncImpl(
    _In_ PIDD_DRIVER_GLOBALS DriverGlobals,
    _In_ const IDARG_IN_ADAPTER_INIT *pInArgs,
    _Out_ IDARG_OUT_ADAPTER_INIT *pOutArgs)
{
    WDF_OBJECT_ATTRIBUTES Attributes;
    PIDD_DEVICE IddDevice;
    PIDD_ADAPTER Adapter;
    WDFOBJECT Object;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(DriverGlobals);

    if (pInArgs == NULL || pOutArgs == NULL)
        return STATUS_INVALID_PARAMETER;

    Status = IddValidateAdapterCaps(pInArgs->pCaps);
    if (!NT_SUCCESS(Status))
        return Status;

    IddDevice = IddGetDevice(pInArgs->WdfDevice);
    if (IddDevice == NULL)
    {
        IDD_ERROR("IddCx: device %p was not set up with IddCxDeviceInitialize\n", pInArgs->WdfDevice);
        return STATUS_INVALID_PARAMETER;
    }

    if (pInArgs->ObjectAttributes != NULL)
        Attributes = *pInArgs->ObjectAttributes;
    else
        WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.ParentObject = pInArgs->WdfDevice;

    Status = WdfObjectCreate(&Attributes, &Object);
    if (!NT_SUCCESS(Status))
    {
        IDD_ERROR("IddCx: adapter object creation failed 0x%lx\n", Status);
        return Status;
    }

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, IDD_ADAPTER);
    Attributes.EvtDestroyCallback = IddEvtAdapterDestroy;
    Status = WdfObjectAllocateContext(Object, &Attributes, (PVOID *)&Adapter);
    if (!NT_SUCCESS(Status))
    {
        WdfObjectDelete(Object);
        return Status;
    }

    WdfObjectAcquireLock(pInArgs->WdfDevice);

    if (IddDevice->Adapter != NULL)
    {
        Status = STATUS_ALREADY_REGISTERED;
    }
    else
    {
        IddDevice->Adapter = Adapter;
        Status = IddAdapterInit(Adapter, (IDDCX_ADAPTER)Object, IddDevice, pInArgs->pCaps);
    }

    WdfObjectReleaseLock(pInArgs->WdfDevice);

    if (!NT_SUCCESS(Status))
    {
        WdfObjectDelete(Object);
        return Status;
    }

    pOutArgs->AdapterObject = (IDDCX_ADAPTER)Object;
    return STATUS_SUCCESS;
}

NTSTATUS
IddAdapterValidateState(
    _In_ PIDD_ADAPTER Adapter,
    _In_ BOOLEAN AllowStarting)
{
    switch (Adapter->State)
    {
        case IddAdapterStopped:
            return STATUS_DEVICE_REMOVED;

        case IddAdapterFailed:
            return STATUS_DEVICE_CONFIGURATION_ERROR;

        case IddAdapterStarting:
            return AllowStarting ? STATUS_SUCCESS : STATUS_OPERATION_IN_PROGRESS;

        default:
            return STATUS_SUCCESS;
    }
}

VOID
IddAdapterStop(
    _In_ PIDD_ADAPTER Adapter)
{
    Adapter->State = IddAdapterStopped;
}

static
VOID
NTAPI
IddEvtInitFinishedWork(
    _In_ WDFWORKITEM WorkItem)
{
    PIDD_INIT_FINISHED_WORK Work = IddGetInitFinishedWork(WorkItem);
    PIDD_ADAPTER Adapter = Work->Adapter;
    IDARG_IN_ADAPTER_INIT_FINISHED Args;
    NTSTATUS Status;
    DWORD Wait;

    if (NT_SUCCESS(Work->Status))
    {
        /* The miniport signals this once its side of the start is done */
        Wait = WaitForSingleObject(Work->Event, IDD_INIT_FINISHED_TIMEOUT_MS);
        CloseHandle(Work->Event);
        Work->Event = NULL;

        if (Wait == WAIT_TIMEOUT)
        {
            IDD_ERROR("IddCx: adapter %p init finished event timed out\n", Adapter);
            return;
        }
    }

    Args.AdapterInitStatus = Work->Status;
    Status = Adapter->Device->Config.EvtIddCxAdapterInitFinished(Adapter->Object, &Args);
    if (!NT_SUCCESS(Status))
        IDD_ERROR("IddCx: client AdapterInitFinished failed 0x%lx\n", Status);

    if (!NT_SUCCESS(Work->Status))
        IDD_ERROR("IddCx: miniport reported a failed adapter start 0x%lx\n", Work->Status);
}

static
NTSTATUS
IddHandleStartAdapterComplete(
    _In_ PIDD_ADAPTER Adapter,
    _In_ const IDD_KERNEL_START_ADAPTER_COMPLETE *Message,
    _Out_ PIDD_KERNEL_START_ADAPTER_COMPLETE_OUT Output,
    _Out_ PULONG BytesWritten)
{
    D3DKMT_OPENADAPTERFROMLUID Open;
    WDF_DEVICE_PROPERTY_DATA PropertyData;
    WDF_WORKITEM_CONFIG WorkConfig;
    WDF_OBJECT_ATTRIBUTES Attributes;
    PIDD_INIT_FINISHED_WORK Work;
    IDD_DEVICE_PROPERTY Property;
    D3DKMT_CLOSEADAPTER Close;
    WDFWORKITEM WorkItem;
    HANDLE Event = NULL;
    NTSTATUS Status;

    if (!NT_SUCCESS(Message->Status))
    {
        Adapter->State = IddAdapterFailed;
    }
    else
    {
        Adapter->AdapterLuid = Message->AdapterLuid;

        RtlZeroMemory(&Open, sizeof(Open));
        Open.AdapterLuid = Message->AdapterLuid;
        Status = D3DKMTOpenAdapterFromLuid(&Open);
        if (!NT_SUCCESS(Status))
        {
            IDD_ERROR("IddCx: adapter LUID %lx:%lx did not open 0x%lx\n",
                      Message->AdapterLuid.HighPart, Message->AdapterLuid.LowPart, Status);
            return Status;
        }

        Adapter->State = IddAdapterStarted;
        if (Adapter->KmtAdapter != 0)
        {
            Close.hAdapter = Adapter->KmtAdapter;
            D3DKMTCloseAdapter(&Close);
        }
        Adapter->KmtAdapter = Open.hAdapter;
        Adapter->AuxiliaryLuid = Message->AuxiliaryLuid;
        RtlCopyMemory(Adapter->AuxiliaryData, Message->AuxiliaryData, sizeof(Adapter->AuxiliaryData));
        Adapter->AuxiliaryValue = Message->AuxiliaryValue;

        Property.AdapterLuid = Adapter->AdapterLuid;
        Property.AdapterKind = (Adapter->Flags & IDDCX_ADAPTER_FLAGS_CAN_PROCESS_FP16) ? 3 : 1;
        Property.MaxMonitorsSupported = Adapter->MaxMonitors;
        Property.Reserved = IDD_OS_TARGET_BASE;
        Property.ClientMajorVersion = Adapter->Device->ClientMajor;
        Property.ClientMinorVersion = Adapter->Device->ClientMinor;

        WDF_DEVICE_PROPERTY_DATA_INIT(&PropertyData, &DEVPKEY_IndirectDisplay);
        Status = WdfDeviceAssignProperty(Adapter->Device->Device,
                                         &PropertyData,
                                         DEVPROP_TYPE_BINARY,
                                         sizeof(Property),
                                         &Property);
        if (!NT_SUCCESS(Status))
        {
            IDD_ERROR("IddCx: DEVPKEY_IndirectDisplay update failed 0x%lx\n", Status);
            return Status;
        }
    }

    WDF_WORKITEM_CONFIG_INIT(&WorkConfig, IddEvtInitFinishedWork);
    WorkConfig.AutomaticSerialization = TRUE;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, IDD_INIT_FINISHED_WORK);
    Attributes.ParentObject = Adapter->Object;
    Status = WdfWorkItemCreate(&WorkConfig, &Attributes, &WorkItem);
    if (!NT_SUCCESS(Status))
        return Status;

    if (NT_SUCCESS(Message->Status))
    {
        Event = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (Event == NULL)
        {
            WdfObjectDelete(WorkItem);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }

    Work = IddGetInitFinishedWork(WorkItem);
    Work->Adapter = Adapter;
    Work->Status = Message->Status;
    Work->Event = Event;
    WdfWorkItemEnqueue(WorkItem);

    Output->HostProcessId = GetCurrentProcessId();
    Output->Reserved = 0;
    Output->InitFinishedEvent = Event;
    *BytesWritten = sizeof(*Output);
    return STATUS_SUCCESS;
}

static
NTSTATUS
IddHandleSetSwapChain(
    _In_ PIDD_ADAPTER Adapter,
    _In_ const IDD_KERNEL_SET_SWAPCHAIN *Message)
{
    IDD_KMT_ABANDON_SWAPCHAIN Abandon;
    PIDD_MONITOR Monitor;

    Monitor = IddAdapterFindMonitor(Adapter, Message->TargetId);
    if (Monitor == NULL)
        IDD_ERROR("IddCx: swapchain for target %lu has no monitor\n", Message->TargetId);
    else
        IDD_UNIMPLEMENTED("swapchain assignment");

    /* No monitor took the swapchain, so give it back */
    Abandon.hSwapChain = Message->SwapChain;
    D3DKMTAbandonSwapChain(&Abandon);
    CloseHandle(Message->SwapChain);
    return STATUS_SUCCESS;
}

NTSTATUS
IddAdapterHandleKernelMessage(
    _In_ PIDD_ADAPTER Adapter,
    _In_ ULONG InputSize,
    _In_reads_bytes_(InputSize) PVOID Input,
    _In_ ULONG OutputSize,
    _Out_writes_bytes_opt_(OutputSize) PVOID Output,
    _Out_ PULONG BytesWritten)
{
    PIDD_KERNEL_HEADER Header = (PIDD_KERNEL_HEADER)Input;

    *BytesWritten = 0;

    if (InputSize < sizeof(*Header))
        return STATUS_BUFFER_TOO_SMALL;

    switch (Header->Type)
    {
        case IddKernelSetPowerState:
            if (InputSize < 0x14)
                return STATUS_BUFFER_TOO_SMALL;
            IDD_TRACE("IddCx: adapter %p power state message\n", Adapter);
            return STATUS_SUCCESS;

        case IddKernelSetSourceVisibility:
            if (InputSize < sizeof(IDD_KERNEL_SET_SOURCE_VISIBILITY))
                return STATUS_BUFFER_TOO_SMALL;
            return STATUS_SUCCESS;

        case IddKernelSetSwapChain:
            if (InputSize < sizeof(IDD_KERNEL_SET_SWAPCHAIN))
                return STATUS_BUFFER_TOO_SMALL;
            return IddHandleSetSwapChain(Adapter, (PIDD_KERNEL_SET_SWAPCHAIN)Input);

        case IddKernelStartAdapterComplete:
            if (InputSize < sizeof(IDD_KERNEL_START_ADAPTER_COMPLETE) ||
                OutputSize < sizeof(IDD_KERNEL_START_ADAPTER_COMPLETE_OUT) ||
                Output == NULL)
            {
                return STATUS_BUFFER_TOO_SMALL;
            }
            return IddHandleStartAdapterComplete(Adapter,
                                                 (PIDD_KERNEL_START_ADAPTER_COMPLETE)Input,
                                                 (PIDD_KERNEL_START_ADAPTER_COMPLETE_OUT)Output,
                                                 BytesWritten);

        case IddKernelTerminateOutput:
            if (InputSize < sizeof(IDD_KERNEL_TERMINATE_OUTPUT))
                return STATUS_BUFFER_TOO_SMALL;
            IDD_ERROR("IddCx: miniport terminated output on source %lu\n",
                      ((PIDD_KERNEL_TERMINATE_OUTPUT)Input)->SourceId);
            return STATUS_SUCCESS;

        case IddKernelSetGammaRamp:
        case IddKernelOpmGetCertificateSize:
        case IddKernelOpmGetCertificate:
        case IddKernelOpmCreateProtectedOutput:
        case IddKernelOpmGetRandomNumber:
        case IddKernelOpmSetSigningKeyAndSequenceNumbers:
        case IddKernelOpmGetInformation:
        case IddKernelOpmConfigureProtectedOutput:
        case IddKernelOpmDestroyProtectedOutput:
        case IddKernelI2CTransmit:
        case IddKernelI2CReceive:
        case IddKernelTriggerWppDiagDump:
        case IddKernelSetTimings:
        case IddKernelI2CTransmitAndReceive:
            IDD_ERROR("IddCx: kernel message %lu is not implemented\n", Header->Type);
            return STATUS_NOT_IMPLEMENTED;

        default:
            IDD_ERROR("IddCx: unknown kernel message %lu\n", Header->Type);
            return STATUS_NOT_SUPPORTED;
    }
}
