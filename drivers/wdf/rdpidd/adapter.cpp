/*
 * PROJECT:     ReactOS Remote Desktop Indirect Display Driver
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Adapter state, IddCx adapter callbacks and control commands
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "rdpiddp.h"

#define RDPIDD_WINSTATIONS_KEY L"SYSTEM\\CurrentControlSet\\Control\\Terminal Server\\WinStations"
#define RDPIDD_SETTINGS_KEY    L"SYSTEM\\CurrentControlSet\\Control\\Terminal Server\\RdpIdd"
#define RDPIDD_POLICY_KEY      L"SOFTWARE\\Policies\\Microsoft\\Windows NT\\Terminal Services"

/* Versions the built in encoder seam reports when no encoder module loads */
#define RDPIDD_SEAM_ENCODER_MAJOR   1
#define RDPIDD_SEAM_ENCODER_MINOR   20
#define RDPIDD_SEAM_PROTOCOL_MAJOR  1
#define RDPIDD_SEAM_PROTOCOL_MINOR  6

static EVT_WDF_OBJECT_CONTEXT_CLEANUP RdpIddEvtAdapterCleanup;

static
BOOLEAN
RdpIddIsZeroLuid(
    _In_ const LUID *Luid)
{
    return (Luid->LowPart == 0 && Luid->HighPart == 0);
}

static
BOOLEAN
RdpIddIsZeroGuid(
    _In_ const GUID *Guid)
{
    static const GUID Zero = { 0 };

    return IsEqualGUID(*Guid, Zero) ? TRUE : FALSE;
}

/**
 * @brief
 * Reads one device property and checks its type and size.
 */
static
NTSTATUS
RdpIddReadProperty(
    _In_ WDFDEVICE Device,
    _In_ const DEVPROPKEY *Key,
    _In_ DEVPROPTYPE ExpectedType,
    _Out_writes_bytes_(Size) PVOID Buffer,
    _In_ SIZE_T Size)
{
    WDF_DEVICE_PROPERTY_DATA Property;
    WDFMEMORY Memory;
    DEVPROPTYPE Type = DEVPROP_TYPE_EMPTY;
    SIZE_T Length = 0;
    PVOID Data;
    NTSTATUS Status;

    WDF_DEVICE_PROPERTY_DATA_INIT(&Property, Key);

    Status = WdfDeviceAllocAndQueryPropertyEx(Device,
                                              &Property,
                                              PagedPool,
                                              WDF_NO_OBJECT_ATTRIBUTES,
                                              &Memory,
                                              &Type);
    if (!NT_SUCCESS(Status))
        return Status;

    Data = WdfMemoryGetBuffer(Memory, &Length);
    if (Type != ExpectedType || Length != Size)
        Status = STATUS_INVALID_PARAMETER;
    else
        RtlCopyMemory(Buffer, Data, Size);

    WdfObjectDelete(Memory);
    return Status;
}

static
BOOLEAN
RdpIddReadDword(
    _In_ HKEY Key,
    _In_ PCWSTR Name,
    _Out_ PULONG Value)
{
    DWORD Type;
    DWORD Size = sizeof(*Value);

    if (RegQueryValueExW(Key, Name, NULL, &Type, (LPBYTE)Value, &Size) != ERROR_SUCCESS)
        return FALSE;

    return (Type == REG_DWORD && Size == sizeof(*Value));
}

static
NTSTATUS
RdpIddReadSettings(
    _Inout_ PRDPIDD_ADAPTER Adapter)
{
    WCHAR DumpPath[MAX_PATH];
    DWORD Type;
    DWORD Size;
    HKEY Key;
    ULONG Value;
    ULONG Rate = 0;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, RDPIDD_WINSTATIONS_KEY, 0, KEY_READ, &Key) != ERROR_SUCCESS)
    {
        DPRINT1("RdpIdd: no WinStations key\n");
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }

    /* A frame interval in milliseconds stands in when no rate is set */
    if (!RdpIddReadDword(Key, L"DisplayRefreshRate", &Rate) &&
        RdpIddReadDword(Key, L"DWMFRAMEINTERVAL", &Value) &&
        Value != 0)
    {
        Rate = 1000 / Value;
    }

    if (Rate != 0)
        Adapter->RefreshRate = (Rate >= 5 && Rate <= 500) ? Rate : RDPIDD_DEFAULT_REFRESH;

    if (RdpIddReadDword(Key, L"SetGpuRealtimePriority", &Value))
        Adapter->GpuPriorityMode = Value;

    RegCloseKey(Key);

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, RDPIDD_SETTINGS_KEY, 0, KEY_READ, &Key) != ERROR_SUCCESS)
        return STATUS_SUCCESS;

    if (RdpIddReadDword(Key, L"HandleLostGpu", &Value))
        Adapter->HandleLostGpu = (Value != 0);

    Size = sizeof(DumpPath) - sizeof(WCHAR);
    RtlZeroMemory(DumpPath, sizeof(DumpPath));
    if (RegQueryValueExW(Key, L"DwmDumpFramesPath", NULL, &Type, (LPBYTE)DumpPath, &Size) == ERROR_SUCCESS &&
        (Type == REG_SZ || Type == REG_EXPAND_SZ) &&
        DumpPath[0] != UNICODE_NULL)
    {
        Adapter->FrameDumpEnabled = TRUE;
        if (RdpIddReadDword(Key, L"DwmDumpFramesAutoStart", &Value))
            Adapter->FrameDumpAutoStart = (Value != 0);
    }

    RegCloseKey(Key);
    return STATUS_SUCCESS;
}

static
VOID
RdpIddReadPolicy(
    _Inout_ PRDPIDD_ADAPTER Adapter)
{
    HKEY Key;
    ULONG Value;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, RDPIDD_POLICY_KEY, 0, KEY_READ, &Key) != ERROR_SUCCESS)
        return;

    if (RdpIddReadDword(Key, L"fPreferPrecisePresentRegions", &Value))
        Adapter->PreciseRegions = (Value != 0);

    RegCloseKey(Key);
}

/* Fills the capabilities handed to IddCxAdapterInitAsync */
static
VOID
RdpIddBuildCaps(
    _Inout_ PRDPIDD_ADAPTER Adapter)
{
    IDDCX_ADAPTER_CAPS *Caps = &Adapter->Caps;
    IDDCX_ADAPTER_FLAGS Flags;

    RtlZeroMemory(Caps, sizeof(*Caps));
    Caps->Size = sizeof(*Caps);

    Flags = IDDCX_ADAPTER_FLAGS_USE_SMALLEST_MODE | IDDCX_ADAPTER_FLAGS_CAN_PROCESS_FP16;
    if (Adapter->PreciseRegions)
        Flags |= IDDCX_ADAPTER_FLAGS_PREFER_PRECISE_PRESENT_REGIONS;

    if (!RdpIddIsZeroLuid(&Adapter->TerminalLuid))
    {
        Flags |= IDDCX_ADAPTER_FLAGS_REMOTE_SESSION_DRIVER |
                 IDDCX_ADAPTER_FLAGS_REMOTE_ALL_TARGET_MODES_MONITOR_COMPATIBLE;
    }
    else
    {
        Adapter->ConsoleMode = TRUE;
    }

    Caps->Flags = Flags;
    Caps->MaxDisplayPipelineRate = ~0ULL;
    Caps->MaxMonitorsSupported = RDPIDD_MAX_MONITORS;

    Adapter->HardwareVersion.Size = sizeof(Adapter->HardwareVersion);
    Adapter->HardwareVersion.MajorVer = RDPIDD_DRIVER_VERSION;
    Adapter->HardwareVersion.MinorVer = 4;

    Adapter->FirmwareVersion.Size = sizeof(Adapter->FirmwareVersion);
    Adapter->FirmwareVersion.MajorVer = 1;
    Adapter->FirmwareVersion.MinorVer = 11;
    Adapter->FirmwareVersion.Build = 111;

    Caps->EndPointDiagnostics.Size = sizeof(Caps->EndPointDiagnostics);
    Caps->EndPointDiagnostics.TransmissionType = IDDCX_TRANSMISSION_TYPE_WIRED_USB;
    Caps->EndPointDiagnostics.pEndPointFriendlyName = L"RdpIdd friendly name";
    Caps->EndPointDiagnostics.pEndPointModelName = L"RdpIdd model";
    Caps->EndPointDiagnostics.pEndPointManufacturerName = L"Microsoft";
    Caps->EndPointDiagnostics.pHardwareVersion = &Adapter->HardwareVersion;
    Caps->EndPointDiagnostics.pFirmwareVersion = &Adapter->FirmwareVersion;
    Caps->EndPointDiagnostics.GammaSupport = IDDCX_FEATURE_IMPLEMENTATION_NONE;
}

/**
 * @brief
 * Builds the adapter from the devnode properties and the registry.
 */
_Must_inspect_result_
NTSTATUS
RdpIddAdapterCreate(
    _In_ WDFDEVICE Device,
    _Out_ PRDPIDD_ADAPTER *Adapter)
{
    PRDPIDD_ADAPTER NewAdapter;
    IDARG_OUT_FEATURES_SUPPORTED Features;
    RTL_OSVERSIONINFOW Version;
    ULONG Index;
    NTSTATUS Status;

    *Adapter = NULL;

    NewAdapter = (PRDPIDD_ADAPTER)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*NewAdapter));
    if (NewAdapter == NULL)
        return STATUS_NO_MEMORY;

    NewAdapter->Device = Device;
    NewAdapter->SessionId = MAXULONG;
    NewAdapter->HandleLostGpu = TRUE;
    NewAdapter->GpuPriorityMode = 1;
    NewAdapter->CursorMode = RDPIDD_CURSOR_SOFTWARE;
    InitializeCriticalSection(&NewAdapter->Lock);

    /* Connectors leave from the top of the stack, lowest index first */
    for (Index = 0; Index < RDPIDD_MAX_MONITORS; Index++)
        NewAdapter->FreeConnectors[Index] = RDPIDD_MAX_MONITORS - 1 - Index;
    NewAdapter->FreeConnectorCount = RDPIDD_MAX_MONITORS;

    *Adapter = NewAdapter;

    Status = RdpIddReadProperty(Device, &DEVPKEY_Device_ActivityId, DEVPROP_TYPE_BINARY,
                                &NewAdapter->ActivityId, sizeof(NewAdapter->ActivityId));
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("RdpIdd: no activity id (0x%08lx)\n", Status);
        return Status;
    }

    Status = RdpIddReadProperty(Device, &DEVPKEY_Device_SessionId, DEVPROP_TYPE_UINT32,
                                &NewAdapter->SessionId, sizeof(NewAdapter->SessionId));
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("RdpIdd: no session id (0x%08lx)\n", Status);
        return Status;
    }

    if (NewAdapter->SessionId == MAXULONG)
        return STATUS_UNSUCCESSFUL;

    Status = RdpIddReadProperty(Device, &DEVPKEY_Device_TerminalLuid, DEVPROP_TYPE_BINARY,
                                &NewAdapter->TerminalLuid, sizeof(NewAdapter->TerminalLuid));
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("RdpIdd: no terminal LUID (0x%08lx)\n", Status);
        return Status;
    }

    Status = RdpIddReadProperty(Device, &DEVPKEY_Device_AdapterLuid, DEVPROP_TYPE_BINARY,
                                &NewAdapter->RenderLuid, sizeof(NewAdapter->RenderLuid));
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("RdpIdd: no render adapter LUID (0x%08lx)\n", Status);
        return Status;
    }

    Status = RdpIddReadSettings(NewAdapter);
    if (!NT_SUCCESS(Status))
        return Status;

    RdpIddReadPolicy(NewAdapter);

    RtlZeroMemory(&Version, sizeof(Version));
    Version.dwOSVersionInfoSize = sizeof(Version);
    RtlGetVersion(&Version);
    DPRINT1("RdpIdd: adapter for session %lu on OS %lu.%lu.%lu\n",
            NewAdapter->SessionId, Version.dwMajorVersion, Version.dwMinorVersion, Version.dwBuildNumber);

    if (IDD_IS_FUNCTION_AVAILABLE(IddCxCheckOsFeatureSupport))
    {
        RtlZeroMemory(&Features, sizeof(Features));
        Features.Size = sizeof(Features);
        Status = IddCxCheckOsFeatureSupport(&Features);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("RdpIdd: IddCxCheckOsFeatureSupport failed (0x%08lx)\n", Status);
            return Status;
        }

        NewAdapter->OsFeatures = (ULONG)Features.Features_1_11;
    }

    RdpIddBuildCaps(NewAdapter);
    return STATUS_SUCCESS;
}

VOID
RdpIddAdapterDestroy(
    _In_ PRDPIDD_ADAPTER Adapter)
{
    if (Adapter->EncoderModule != NULL)
        FreeLibrary(Adapter->EncoderModule);

    DeleteCriticalSection(&Adapter->Lock);
    HeapFree(GetProcessHeap(), 0, Adapter);
}

static
VOID
NTAPI
RdpIddEvtAdapterCleanup(
    _In_ WDFOBJECT Object)
{
    PRDPIDD_ADAPTER_CONTEXT Context = RdpIddGetAdapterContext(Object);

    if (Context->Adapter != NULL)
        Context->Adapter->AdapterObject = NULL;
}

/**
 * @brief
 * Starts IddCx adapter initialization. Completion arrives in RdpIddEvtAdapterInitFinished.
 */
NTSTATUS
RdpIddAdapterStart(
    _In_ PRDPIDD_ADAPTER Adapter)
{
    IDARG_IN_ADAPTER_INIT In;
    IDARG_OUT_ADAPTER_INIT Out;
    WDF_OBJECT_ATTRIBUTES Attributes;
    NTSTATUS Status;

    if (Adapter == NULL)
        return STATUS_INVALID_DEVICE_STATE;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, RDPIDD_ADAPTER_CONTEXT);
    Attributes.EvtCleanupCallback = RdpIddEvtAdapterCleanup;

    RtlZeroMemory(&In, sizeof(In));
    RtlZeroMemory(&Out, sizeof(Out));
    In.WdfDevice = Adapter->Device;
    In.pCaps = &Adapter->Caps;
    In.ObjectAttributes = &Attributes;

    Status = IddCxAdapterInitAsync(&In, &Out);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Out.AdapterObject == NULL)
        return STATUS_INVALID_STATE_TRANSITION;

    Adapter->AdapterObject = Out.AdapterObject;
    RdpIddGetAdapterContext(Out.AdapterObject)->Adapter = Adapter;

    DPRINT1("RdpIdd: adapter init started, version 0x%lx.%lu\n", RDPIDD_DRIVER_VERSION, RDPIDD_DRIVER_REVISION);
    return STATUS_SUCCESS;
}

/* Stops the encoding processor and lets go of the encoder module */
VOID
RdpIddAdapterStop(
    _In_ PRDPIDD_ADAPTER Adapter)
{
    if (Adapter == NULL)
        return;

    EnterCriticalSection(&Adapter->Lock);

    Adapter->ProcessorStarted = FALSE;
    Adapter->EncoderLoaded = FALSE;
    if (Adapter->EncoderModule != NULL)
    {
        FreeLibrary(Adapter->EncoderModule);
        Adapter->EncoderModule = NULL;
    }

    LeaveCriticalSection(&Adapter->Lock);
}

BOOLEAN
RdpIddAdapterIsReady(
    _In_ PRDPIDD_ADAPTER Adapter)
{
    return (Adapter != NULL && Adapter->ProcessorStarted);
}

VOID
RdpIddAdapterFileClosed(
    _In_ PRDPIDD_ADAPTER Adapter,
    _In_ PRDPIDD_FILE_CONTEXT File)
{
    if (Adapter == NULL)
        return;

    EnterCriticalSection(&Adapter->Lock);

    if (File->RailLockHeld)
    {
        DPRINT1("RdpIdd: releasing the RAIL lock of process %lu\n", File->ProcessId);
        File->RailLockHeld = FALSE;
    }

    if (Adapter->FileChannelOwner == File)
    {
        DPRINT1("RdpIdd: closing the file channel of process %lu\n", File->ProcessId);
        Adapter->FileChannelOwner = NULL;
        Adapter->FileChannelMode = 0;
        RtlZeroMemory(&Adapter->FileChannelId, sizeof(Adapter->FileChannelId));
    }

    LeaveCriticalSection(&Adapter->Lock);
}

VOID
RdpIddAdapterSetRenderAdapter(
    _In_ PRDPIDD_ADAPTER Adapter)
{
    IDARG_IN_ADAPTERSETRENDERADAPTER In;

    if (Adapter->AdapterObject == NULL || !IDD_IS_FUNCTION_AVAILABLE(IddCxAdapterSetRenderAdapter))
        return;

    In.PreferredRenderAdapter = Adapter->RenderLuid;
    IddCxAdapterSetRenderAdapter(Adapter->AdapterObject, &In);

    DPRINT1("RdpIdd: preferred render adapter %08lx:%08lx\n",
            Adapter->RenderLuid.HighPart, Adapter->RenderLuid.LowPart);
}

VOID
RdpIddAdapterReportCritical(
    _In_ PRDPIDD_ADAPTER Adapter,
    _In_ ULONG Major,
    _In_ ULONG Minor)
{
    IDARG_IN_REPORTCRITICALERROR In;
    NTSTATUS Status;

    DPRINT1("RdpIdd: critical error %lu.%lu\n", Major, Minor);

    In.MajorErrorCode = Major;
    In.MinorErrorCode = Minor;
    Status = IddCxReportCriticalError(Adapter->AdapterObject, &In);
    if (!NT_SUCCESS(Status))
        DPRINT1("RdpIdd: IddCxReportCriticalError failed (0x%08lx)\n", Status);
}

NTSTATUS
NTAPI
RdpIddEvtAdapterInitFinished(
    _In_ IDDCX_ADAPTER AdapterObject,
    _In_ const IDARG_IN_ADAPTER_INIT_FINISHED *pInArgs)
{
    PRDPIDD_ADAPTER Adapter = RdpIddGetAdapterContext(AdapterObject)->Adapter;

    DPRINT1("RdpIdd: adapter init finished (0x%08lx)\n", pInArgs->AdapterInitStatus);

    if (!NT_SUCCESS(pInArgs->AdapterInitStatus))
        return pInArgs->AdapterInitStatus;

    if (Adapter != NULL && !RdpIddIsZeroLuid(&Adapter->RenderLuid))
        RdpIddAdapterSetRenderAdapter(Adapter);

    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
RdpIddEvtAdapterQueryTargetInfo(
    _In_ IDDCX_ADAPTER AdapterObject,
    _In_ IDARG_IN_QUERYTARGET_INFO *pInArgs,
    _Out_ IDARG_OUT_QUERYTARGET_INFO *pOutArgs)
{
    UNREFERENCED_PARAMETER(AdapterObject);
    UNREFERENCED_PARAMETER(pInArgs);

    pOutArgs->TargetCaps = IDDCX_TARGET_CAPS_WIDE_COLOR_SPACE | IDDCX_TARGET_CAPS_HIGH_COLOR_SPACE;
    pOutArgs->DitheringSupport.Rgb = IDDCX_BITS_PER_COMPONENT_8 | IDDCX_BITS_PER_COMPONENT_10;
    pOutArgs->DitheringSupport.YCbCr444 = IDDCX_BITS_PER_COMPONENT_NONE;
    pOutArgs->DitheringSupport.YCbCr422 = IDDCX_BITS_PER_COMPONENT_NONE;
    pOutArgs->DitheringSupport.YCbCr420 = IDDCX_BITS_PER_COMPONENT_NONE;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
RdpIddEvtAdapterCommitModes2(
    _In_ IDDCX_ADAPTER AdapterObject,
    _In_ const IDARG_IN_COMMITMODES2 *pInArgs)
{
    PRDPIDD_ADAPTER Adapter = RdpIddGetAdapterContext(AdapterObject)->Adapter;
    const IDDCX_PATH2 *Path;
    PRDPIDD_MONITOR Monitor;
    UINT Index;

    if (Adapter == NULL)
        return STATUS_SUCCESS;

    for (Index = 0; Index < pInArgs->PathCount; Index++)
    {
        Path = &pInArgs->pPaths[Index];
        if ((Path->Flags & (IDDCX_PATH_FLAGS_CHANGED | IDDCX_PATH_FLAGS_ACTIVE)) !=
            (IDDCX_PATH_FLAGS_CHANGED | IDDCX_PATH_FLAGS_ACTIVE))
        {
            continue;
        }

        Monitor = RdpIddGetMonitorContext(Path->MonitorObject)->Monitor;
        if (Monitor == NULL)
            continue;

        EnterCriticalSection(&Monitor->Lock);
        Monitor->CommittedSignal = Path->TargetVideoSignalInfo;
        Monitor->CommittedWire = Path->WireFormatInfo;
        LeaveCriticalSection(&Monitor->Lock);

        DPRINT1("RdpIdd: connector %lu committed %lux%lu\n",
                Monitor->ConnectorIndex,
                Path->TargetVideoSignalInfo.activeSize.cx,
                Path->TargetVideoSignalInfo.activeSize.cy);

        RdpIddMonitorSetCursorMode(Monitor, (ULONG)Adapter->CursorMode);
    }

    return STATUS_SUCCESS;
}

/* Command handlers. Each fills Io->Information on success. */

static
NTSTATUS
RdpIddStartProcessor(
    _Inout_ PRDPIDD_ADAPTER Adapter,
    _In_ const GUID *ProcessorId)
{
    if (!Adapter->EncoderLoaded)
        return STATUS_INVALID_PARAMETER;

    if (Adapter->ProcessorStarted)
        return STATUS_INVALID_PARAMETER;

    /* Seam: the encoding processor is not implemented, frames stop at RdpIddFrameSink */
    Adapter->ProcessorId = *ProcessorId;
    Adapter->ProcessorStarted = TRUE;

    DPRINT1("RdpIdd: encoding processor {%08lx-%04hx-%04hx} started\n",
            ProcessorId->Data1, ProcessorId->Data2, ProcessorId->Data3);
    return STATUS_SUCCESS;
}

static
VOID
RdpIddStopProcessor(
    _Inout_ PRDPIDD_ADAPTER Adapter)
{
    Adapter->ProcessorStarted = FALSE;
    RtlZeroMemory(&Adapter->ProcessorId, sizeof(Adapter->ProcessorId));
}

static
VOID
RdpIddUnloadEncoder(
    _Inout_ PRDPIDD_ADAPTER Adapter)
{
    RdpIddStopProcessor(Adapter);

    if (Adapter->EncoderModule != NULL)
    {
        FreeLibrary(Adapter->EncoderModule);
        Adapter->EncoderModule = NULL;
    }

    Adapter->EncoderLoaded = FALSE;
    RtlZeroMemory(&Adapter->EncoderVersion, sizeof(Adapter->EncoderVersion));
    RtlZeroMemory(&Adapter->ProtocolVersion, sizeof(Adapter->ProtocolVersion));
    Adapter->EncoderName[0] = UNICODE_NULL;
}

static
NTSTATUS
RdpIddBind(
    _Inout_ PRDPIDD_ADAPTER Adapter,
    _In_ PRDPIDD_FILE_CONTEXT File,
    _Inout_ PRDPIDD_IO Io)
{
    PRDPIDD_BIND_REQUEST Bind = (PRDPIDD_BIND_REQUEST)Io->Input;
    PRDPIDD_BIND_REPLY Reply;

    if (!File->Privileged)
        return STATUS_ACCESS_DENIED;

    if (Io->InputLength < sizeof(*Bind) || Io->OutputLength < sizeof(*Reply) ||
        Io->InputLength < Bind->Header.Size)
    {
        return STATUS_BUFFER_TOO_SMALL;
    }

    if (Adapter->Bound)
        return STATUS_INVALID_PARAMETER;

    Adapter->SessionKind = Bind->SessionKind;
    Adapter->BindCapabilities = Bind->Capabilities;
    Adapter->BinderProcessId = File->ProcessId;
    Adapter->Bound = TRUE;

    if (Bind->Capabilities & RDPIDD_BIND_HARDWARE_CURSOR)
        InterlockedExchange(&Adapter->CursorMode, RDPIDD_CURSOR_HARDWARE);

    Reply = (PRDPIDD_BIND_REPLY)Io->Output;
    Reply->Size = sizeof(*Reply);
    Reply->DriverVersion = RDPIDD_DRIVER_VERSION;
    Reply->DriverRevision = RDPIDD_DRIVER_REVISION;
    Io->Information = Reply->Size;

    DPRINT1("RdpIdd: bound by process %lu, session kind %lu, caps 0x%lx\n",
            File->ProcessId, Bind->SessionKind, Bind->Capabilities);
    return STATUS_SUCCESS;
}

static
NTSTATUS
RdpIddLoadEncoder(
    _Inout_ PRDPIDD_ADAPTER Adapter,
    _In_ PRDPIDD_FILE_CONTEXT File,
    _Inout_ PRDPIDD_IO Io)
{
    PRDPIDD_LOAD_ENCODER_REQUEST Load = (PRDPIDD_LOAD_ENCODER_REQUEST)Io->Input;
    PRDPIDD_LOAD_ENCODER_REPLY Reply = NULL;
    PFN_RDPIDD_NEGOTIATE_VERSIONS Negotiate;
    RDPIDD_VERSION_INFO DriverVersion;
    HRESULT Result;

    if (!File->Privileged)
        return STATUS_ACCESS_DENIED;

    if (Io->InputLength < sizeof(*Load))
        return STATUS_BUFFER_TOO_SMALL;

    if (Io->OutputLength != 0)
    {
        if (Io->OutputLength < sizeof(*Reply))
            return STATUS_BUFFER_TOO_SMALL;
        Reply = (PRDPIDD_LOAD_ENCODER_REPLY)Io->Output;
        Io->Information = sizeof(*Reply);
    }

    if (Adapter->EncoderLoaded)
        return STATUS_INVALID_PARAMETER;

    RtlCopyMemory(Adapter->EncoderName, Load->ModuleName, sizeof(Adapter->EncoderName));
    Adapter->EncoderName[RDPIDD_ENCODER_NAME_CHARS - 1] = UNICODE_NULL;

    RtlZeroMemory(&DriverVersion, sizeof(DriverVersion));
    DriverVersion.Size = sizeof(DriverVersion);
    DriverVersion.Major = RDPIDD_DRIVER_VERSION;
    DriverVersion.Minor = RDPIDD_DRIVER_REVISION;

    Adapter->EncoderModule = LoadLibraryW(Adapter->EncoderName);
    if (Adapter->EncoderModule != NULL)
    {
        Negotiate = (PFN_RDPIDD_NEGOTIATE_VERSIONS)GetProcAddress(Adapter->EncoderModule, "NegotiateVersions");
        if (Negotiate == NULL)
        {
            Result = HRESULT_FROM_WIN32(GetLastError());
            FreeLibrary(Adapter->EncoderModule);
            Adapter->EncoderModule = NULL;
            return RdpIddStatusFromHr(Result);
        }

        Adapter->EncoderVersion.Size = sizeof(Adapter->EncoderVersion);
        Adapter->ProtocolVersion.Size = sizeof(Adapter->ProtocolVersion);
        Result = Negotiate(&DriverVersion, &Adapter->EncoderVersion, &Adapter->ProtocolVersion);
        if (FAILED(Result))
        {
            FreeLibrary(Adapter->EncoderModule);
            Adapter->EncoderModule = NULL;
            return RdpIddStatusFromHr(Result);
        }
    }
    else
    {
        /* Seam: no encoder module in this tree, answer with the built in versions */
        DPRINT1("RdpIdd: encoder %S not loaded (%lu), using the frame seam\n",
                Adapter->EncoderName, GetLastError());
        Adapter->EncoderVersion.Size = sizeof(Adapter->EncoderVersion);
        Adapter->EncoderVersion.Major = RDPIDD_SEAM_ENCODER_MAJOR;
        Adapter->EncoderVersion.Minor = RDPIDD_SEAM_ENCODER_MINOR;
        Adapter->ProtocolVersion.Size = sizeof(Adapter->ProtocolVersion);
        Adapter->ProtocolVersion.Major = RDPIDD_SEAM_PROTOCOL_MAJOR;
        Adapter->ProtocolVersion.Minor = RDPIDD_SEAM_PROTOCOL_MINOR;
    }

    Adapter->EncoderLoaded = TRUE;

    if (Reply != NULL)
    {
        Reply->Size = sizeof(*Reply);
        Reply->ProtocolMajor = Adapter->ProtocolVersion.Major;
        Reply->ProtocolMinor = Adapter->ProtocolVersion.Minor;
        Reply->EncoderMajor = Adapter->EncoderVersion.Major;
        Reply->EncoderMinor = Adapter->EncoderVersion.Minor;
    }

    if (!RdpIddIsZeroGuid(&Load->ProcessorId))
        return RdpIddStartProcessor(Adapter, &Load->ProcessorId);

    return STATUS_SUCCESS;
}

static
NTSTATUS
RdpIddQueryVersion(
    _In_ PRDPIDD_ADAPTER Adapter,
    _Inout_ PRDPIDD_IO Io)
{
    PRDPIDD_VERSION_REPLY Reply = (PRDPIDD_VERSION_REPLY)Io->Output;

    if (Io->OutputLength < sizeof(*Reply))
        return STATUS_BUFFER_TOO_SMALL;

    RtlZeroMemory(Reply, sizeof(*Reply));
    Reply->Size = sizeof(*Reply);
    Reply->DriverVersion = RDPIDD_DRIVER_VERSION;
    Reply->DriverRevision = RDPIDD_DRIVER_REVISION;
    Reply->EncoderMajor = Adapter->EncoderVersion.Major;
    Reply->EncoderMinor = Adapter->EncoderVersion.Minor;
    Reply->ProtocolMajor = Adapter->ProtocolVersion.Major;
    Reply->ProtocolMinor = Adapter->ProtocolVersion.Minor;
    RtlCopyMemory(Reply->EncoderName, Adapter->EncoderName, sizeof(Reply->EncoderName));

    Io->Information = Reply->Size;
    return STATUS_SUCCESS;
}

static
NTSTATUS
RdpIddSetCursorMode(
    _Inout_ PRDPIDD_ADAPTER Adapter,
    _In_ PRDPIDD_IO Io)
{
    PRDPIDD_CMD_VALUE Command = (PRDPIDD_CMD_VALUE)Io->Input;
    ULONG Mode;
    ULONG Index;

    if (Io->InputLength < sizeof(*Command))
        return STATUS_BUFFER_TOO_SMALL;

    if (!Adapter->ProcessorStarted)
        return STATUS_INVALID_PARAMETER;

    Mode = Command->Value;
    if (Mode != RDPIDD_CURSOR_HARDWARE && Mode != RDPIDD_CURSOR_SOFTWARE && Mode != RDPIDD_CURSOR_COMPOSED)
        return STATUS_INVALID_PARAMETER;

    if ((ULONG)InterlockedExchange(&Adapter->CursorMode, (LONG)Mode) != Mode)
    {
        for (Index = 0; Index < RDPIDD_MAX_MONITORS; Index++)
        {
            if (Adapter->Monitors[Index] != NULL)
                RdpIddMonitorSetCursorMode(Adapter->Monitors[Index], Mode);
        }
    }

    return STATUS_SUCCESS;
}

static
NTSTATUS
RdpIddSetReencodeCount(
    _Inout_ PRDPIDD_ADAPTER Adapter,
    _In_ PRDPIDD_FILE_CONTEXT File,
    _In_ PRDPIDD_IO Io)
{
    PRDPIDD_CMD_VALUE Command = (PRDPIDD_CMD_VALUE)Io->Input;
    PRDPIDD_MONITOR Monitor;
    ULONG Index;

    if (!File->Privileged)
        return STATUS_ACCESS_DENIED;

    if (Io->InputLength < sizeof(*Command))
        return STATUS_BUFFER_TOO_SMALL;

    if (!(Adapter->OsFeatures & IDDCX_DEVICE_FEATURES_1_11_UPDATE_REENCODE_COUNT))
        return RdpIddStatusFromHr(E_NOTIMPL);

    Adapter->ReencodeFrameCount = Command->Value;

    for (Index = 0; Index < RDPIDD_MAX_MONITORS; Index++)
    {
        Monitor = Adapter->Monitors[Index];
        if (Monitor == NULL)
            continue;

        EnterCriticalSection(&Monitor->Lock);
        if (Monitor->SwapChain != NULL)
            RdpIddSwapChainApplyReencodeCount(Monitor->SwapChain, Command->Value);
        LeaveCriticalSection(&Monitor->Lock);
    }

    return STATUS_SUCCESS;
}

static
NTSTATUS
RdpIddRailCommand(
    _In_ PRDPIDD_ADAPTER Adapter,
    _In_ ULONG Command,
    _In_ PRDPIDD_IO Io)
{
    PRDPIDD_CMD_HEADER Header = (PRDPIDD_CMD_HEADER)Io->Input;

    if (Adapter->SessionKind != RDPIDD_SESSION_RAIL)
        return STATUS_NOT_SUPPORTED;

    switch (Command)
    {
        case RDPIDD_CMD_RAIL_FRAME_MARKER:
            if (Io->InputLength < 36)
                return STATUS_BUFFER_TOO_SMALL;
            break;

        case RDPIDD_CMD_RAIL_SURFACE_UPDATE:
            if (Io->InputLength < 36 || Io->InputLength < Header->Size)
                return STATUS_BUFFER_TOO_SMALL;
            break;

        default:
            if (Io->InputLength < sizeof(*Header) + 1)
                return STATUS_BUFFER_TOO_SMALL;
            break;
    }

    /* RAIL surfaces belong to the encoding processor, which is not implemented */
    DPRINT1("RdpIdd: RAIL command 0x%lx acknowledged\n", Command);
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Runs one command from IOCTL_RDPIDD_COMMAND or IOCTL_RDPIDD_DEFERRED_COMMAND.
 */
NTSTATUS
RdpIddAdapterCommand(
    _In_ PRDPIDD_ADAPTER Adapter,
    _In_ PRDPIDD_FILE_CONTEXT File,
    _Inout_ PRDPIDD_IO Io)
{
    PRDPIDD_CMD_HEADER Header = (PRDPIDD_CMD_HEADER)Io->Input;
    PRDPIDD_START_PROCESSOR_REQUEST Start;
    PRDPIDD_FILE_CHANNEL_REQUEST Channel;
    PRDPIDD_FILE_CHANNEL_PEEK Peek;
    PRDPIDD_CMD_VALUE Value;
    NTSTATUS Status;

    if (Adapter == NULL)
        return STATUS_INVALID_DEVICE_STATE;

    EnterCriticalSection(&Adapter->Lock);

    switch (Header->Command)
    {
        case RDPIDD_CMD_BIND:
            Status = RdpIddBind(Adapter, File, Io);
            break;

        case RDPIDD_CMD_LOAD_ENCODER:
            Status = RdpIddLoadEncoder(Adapter, File, Io);
            break;

        case RDPIDD_CMD_FORCE_BUGCHECK:
            Status = (Io->InputLength < sizeof(*Header)) ? STATUS_BUFFER_TOO_SMALL : STATUS_NOT_SUPPORTED;
            break;

        case RDPIDD_CMD_FRAME_DUMP:
            Value = (PRDPIDD_CMD_VALUE)Io->Input;
            if (Io->InputLength < sizeof(*Value))
                Status = STATUS_BUFFER_TOO_SMALL;
            else if (!Adapter->FrameDumpEnabled)
                Status = STATUS_ACCESS_DENIED;
            else
            {
                Adapter->FrameDumpAutoStart = (Value->Value != 0);
                Status = STATUS_SUCCESS;
            }
            break;

        case RDPIDD_CMD_SET_CURSOR_MODE:
            Status = RdpIddSetCursorMode(Adapter, Io);
            break;

        case RDPIDD_CMD_START_PROCESSOR:
            Start = (PRDPIDD_START_PROCESSOR_REQUEST)Io->Input;
            if (!File->Privileged)
                Status = STATUS_ACCESS_DENIED;
            else if (Io->InputLength < sizeof(*Start))
                Status = STATUS_BUFFER_TOO_SMALL;
            else
                Status = RdpIddStartProcessor(Adapter, &Start->ProcessorId);
            break;

        case RDPIDD_CMD_STOP_PROCESSOR:
            if (!File->Privileged)
                Status = STATUS_ACCESS_DENIED;
            else if (Io->InputLength < sizeof(*Header))
                Status = STATUS_BUFFER_TOO_SMALL;
            else if (!Adapter->ProcessorStarted)
                Status = STATUS_INVALID_PARAMETER;
            else
            {
                RdpIddStopProcessor(Adapter);
                Status = STATUS_SUCCESS;
            }
            break;

        case RDPIDD_CMD_OPEN_FILE_CHANNEL:
            Channel = (PRDPIDD_FILE_CHANNEL_REQUEST)Io->Input;
            if (!File->Privileged)
                Status = STATUS_ACCESS_DENIED;
            else if (Io->InputLength < sizeof(*Channel))
                Status = STATUS_BUFFER_TOO_SMALL;
            else
            {
                /* Seam: file channels belong to the encoding processor */
                Adapter->FileChannelOwner = File;
                Adapter->FileChannelId = Channel->ChannelId;
                Adapter->FileChannelMode = Channel->Mode;
                DPRINT1("RdpIdd: file channel mode 0x%lx opened\n", Channel->Mode);
                Status = STATUS_SUCCESS;
            }
            break;

        case RDPIDD_CMD_QUERY_VERSION:
            Status = RdpIddQueryVersion(Adapter, Io);
            break;

        case RDPIDD_CMD_SET_MONITORS:
            Status = RdpIddSetMonitors(Adapter, Io);
            break;

        case RDPIDD_CMD_UNLOAD_ENCODER:
            if (!File->Privileged)
                Status = STATUS_ACCESS_DENIED;
            else if (Io->InputLength < sizeof(*Header))
                Status = STATUS_BUFFER_TOO_SMALL;
            else if (!Adapter->EncoderLoaded)
                Status = STATUS_INVALID_PARAMETER;
            else
            {
                RdpIddUnloadEncoder(Adapter);
                Status = STATUS_SUCCESS;
            }
            break;

        case RDPIDD_CMD_UNBIND:
            if (!File->Privileged)
                Status = STATUS_ACCESS_DENIED;
            else if (Io->InputLength < sizeof(*Header))
                Status = STATUS_BUFFER_TOO_SMALL;
            else if (!Adapter->Bound)
                Status = STATUS_INVALID_PARAMETER;
            else if (Adapter->BinderProcessId != File->ProcessId)
                Status = RdpIddStatusFromHr(E_ACCESSDENIED);
            else
            {
                Adapter->SessionKind = 0;
                Adapter->BindCapabilities = 0;
                Adapter->BinderProcessId = 0;
                Adapter->Bound = FALSE;
                if (Adapter->EncoderLoaded)
                    RdpIddUnloadEncoder(Adapter);
                DPRINT1("RdpIdd: unbound by process %lu\n", File->ProcessId);
                Status = STATUS_SUCCESS;
            }
            break;

        case RDPIDD_CMD_PEEK_FILE_CHANNEL:
            Peek = (PRDPIDD_FILE_CHANNEL_PEEK)Io->Output;
            if (Io->OutputLength < sizeof(*Peek))
                Status = STATUS_BUFFER_TOO_SMALL;
            else if (Adapter->FileChannelOwner != File)
                Status = STATUS_INVALID_PARAMETER;
            else
            {
                /* Seam: nothing is ever pending on the channel */
                RtlZeroMemory(Peek, sizeof(*Peek));
                Peek->Size = sizeof(*Peek);
                Io->Information = sizeof(*Peek);
                Status = STATUS_SUCCESS;
            }
            break;

        case RDPIDD_CMD_SET_PROPERTIES:
            if (!File->Privileged)
                Status = STATUS_ACCESS_DENIED;
            else if (Io->InputLength < sizeof(RDPIDD_SET_PROPERTIES_REQUEST) || Io->InputLength < Header->Size)
                Status = STATUS_BUFFER_TOO_SMALL;
            else if (!Adapter->ProcessorStarted)
                Status = STATUS_INVALID_PARAMETER;
            else
            {
                /* Seam: properties are for the encoding processor */
                DPRINT1("RdpIdd: property bag of %lu bytes acknowledged\n", Header->Size);
                Status = STATUS_SUCCESS;
            }
            break;

        case RDPIDD_CMD_SET_REENCODE_COUNT:
            Status = RdpIddSetReencodeCount(Adapter, File, Io);
            break;

        case RDPIDD_CMD_LIMIT_ENCODER_ACCESS:
            /* Needs IddCx 1.12 */
            Status = STATUS_NOT_SUPPORTED;
            break;

        case RDPIDD_CMD_RAIL_FRAME_MARKER:
        case RDPIDD_CMD_RAIL_SURFACE_UPDATE:
        case RDPIDD_CMD_RAIL_PASSTHROUGH:
            Status = RdpIddRailCommand(Adapter, Header->Command, Io);
            break;

        default:
            Status = STATUS_NOT_SUPPORTED;
            break;
    }

    LeaveCriticalSection(&Adapter->Lock);

    if (!NT_SUCCESS(Status))
        DPRINT1("RdpIdd: command 0x%lx failed (0x%08lx)\n", Header->Command, Status);

    return Status;
}

/**
 * @brief
 * Hands an encoder request to the encoding processor.
 *
 * Seam: there is no encoding processor yet, so requests are acknowledged.
 */
NTSTATUS
RdpIddAdapterEncoderRequest(
    _In_ PRDPIDD_ADAPTER Adapter,
    _In_ ULONG IoControlCode,
    _Inout_ PRDPIDD_IO Io)
{
    if (Adapter == NULL || !Adapter->ProcessorStarted)
        return STATUS_INVALID_PARAMETER;

    DPRINT1("RdpIdd: encoder request 0x%08lx with %Iu input bytes acknowledged\n",
            IoControlCode, Io->InputLength);
    Io->Information = 0;
    return STATUS_SUCCESS;
}
