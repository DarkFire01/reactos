/*
 * PROJECT:     ReactOS Indirect Display Driver Class Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Driver entry, client binding and the class function table
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "iddcxp.h"

ULONG IddOsFeatureFlags;
BOOLEAN IddCheckOsFeatureSupportCalled;

/* Linear default for the 3x4 color space transform lookup table */
static IDDCX_RGB IddDefaultGammaTable[4096];

static
NTSTATUS
NTAPI
IddCxLibraryInitialize(VOID)
{
    IDD_TRACE("IddCx: library initialize\n");
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
IddCxLibraryDeinitialize(VOID)
{
    IDD_TRACE("IddCx: library deinitialize\n");
}

/**
 * @brief
 * Checks a client function count against the table sizes earlier IddCx versions had.
 */
static
BOOLEAN
IddIsKnownFunctionCount(
    _In_ ULONG Count)
{
    static const ULONG KnownCounts[] = { 39, 36, 31, 30, 29, 25, 23, 16 };
    ULONG Index;

    for (Index = 0; Index < ARRAYSIZE(KnownCounts); Index++)
    {
        if (KnownCounts[Index] == Count)
            return TRUE;
    }

    return Count >= IDD_CX_FUNCTION_COUNT;
}

/**
 * @brief
 * Checks the version globals of a client against this class extension.
 *
 * A client newer than the framework gets the framework's own table sizes and
 * structure sizes back through its version globals.
 */
static
BOOLEAN
IddCheckClientVersion(
    _Inout_ PWDF_CLASS_BIND_INFO ClassBindInfo)
{
    PWUDF_CLASS_BIND_INFO_V2 Long = (PWUDF_CLASS_BIND_INFO_V2)ClassBindInfo;
    ULONG ClientMinor = ClassBindInfo->Version.Minor;
    BOOLEAN Newer;

    if (ClassBindInfo->Version.Major != IDD_CX_MAJOR)
        return FALSE;

    if (ClassBindInfo->Size == sizeof(WDF_CLASS_BIND_INFO))
    {
        return ClientMinor <= IDD_CX_MINOR &&
               ClassBindInfo->FunctionTableCount <= IDD_CX_FUNCTION_COUNT;
    }

    if (ClassBindInfo->Size != sizeof(WUDF_CLASS_BIND_INFO_V2))
        return FALSE;

    if (*Long->MinimumVersionRequired > ClientMinor ||
        *Long->MinimumVersionRequired > IDD_CX_MINOR)
    {
        return FALSE;
    }

    Newer = (ClientMinor > IDD_CX_MINOR);
    *Long->ClientVersionHigherThanFramework = Newer;

    if (!Newer)
    {
        return *Long->StructCountPtr <= IDD_CX_STRUCTURE_COUNT &&
               ClassBindInfo->FunctionTableCount <= IDD_CX_FUNCTION_COUNT;
    }

    if (*Long->StructCountPtr < IDD_CX_STRUCTURE_COUNT ||
        ClassBindInfo->FunctionTableCount < IDD_CX_FUNCTION_COUNT)
    {
        return FALSE;
    }

    /* Slots past ours stay NULL for the client to test with IDD_IS_FUNCTION_AVAILABLE */
    RtlZeroMemory(ClassBindInfo->FunctionTable,
                  ClassBindInfo->FunctionTableCount * sizeof(*ClassBindInfo->FunctionTable));
    ClassBindInfo->FunctionTableCount = IDD_CX_FUNCTION_COUNT;
    *Long->FuncCountPtr = IDD_CX_FUNCTION_COUNT;
    *Long->StructTable = (size_t *)IddStructureSizes;
    *Long->StructCountPtr = IDD_CX_STRUCTURE_COUNT;
    return TRUE;
}

extern const PFN_IDD_CX IddFunctionTable[IDD_CX_FUNCTION_COUNT];

/**
 * @brief
 * Binds a client driver: checks its version, fills its function table and
 * hands it a driver globals record.
 *
 * @param[in] ClassBindInfo
 * The client's class bind record. ClassBindInfo->ClassBindInfo points at the
 * client's IddDriverGlobals.
 *
 * @param[in] ComponentGlobals
 * The client's WDF driver globals.
 *
 * @return
 * STATUS_SUCCESS, STATUS_INVALID_PARAMETER or STATUS_INSUFFICIENT_RESOURCES.
 */
static
NTSTATUS
NTAPI
IddCxLibraryBindClient(
    _Inout_ PWDF_CLASS_BIND_INFO ClassBindInfo,
    _In_ PVOID *ComponentGlobals)
{
    PIDD_DRIVER_GLOBALS *ClientGlobals = (PIDD_DRIVER_GLOBALS *)ClassBindInfo->ClassBindInfo;
    PIDD_CLIENT Client;
    ULONG Minor;

    UNREFERENCED_PARAMETER(ComponentGlobals);

    *ClientGlobals = NULL;

    if (!IddIsKnownFunctionCount(ClassBindInfo->FunctionTableCount))
    {
        IDD_ERROR("IddCx: unexpected client function count %lu\n", ClassBindInfo->FunctionTableCount);
        return STATUS_INVALID_PARAMETER;
    }

    Client = (PIDD_CLIENT)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Client));
    if (Client == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* A 1.12 client is served as 1.11; anything newer keeps its own minor */
    Minor = ClassBindInfo->Version.Minor;
    if (Minor <= IDD_CX_MINOR + 1)
        Minor = min(Minor, (ULONG)IDD_CX_MINOR);

    Client->Signature = IDD_CLIENT_SIGNATURE;
    Client->Major = ClassBindInfo->Version.Major;
    Client->Minor = Minor;
    Client->Build = ClassBindInfo->Version.Build;
    Client->OpmMode = 1;
    Client->Globals.Reserved = 0;

    if (!IddCheckClientVersion(ClassBindInfo))
    {
        IDD_ERROR("IddCx: client version %lu.%lu cannot bind\n",
                  ClassBindInfo->Version.Major, ClassBindInfo->Version.Minor);
        HeapFree(GetProcessHeap(), 0, Client);
        return STATUS_INVALID_PARAMETER;
    }

    RtlCopyMemory(ClassBindInfo->FunctionTable,
                  IddFunctionTable,
                  ClassBindInfo->FunctionTableCount * sizeof(*ClassBindInfo->FunctionTable));

    *ClientGlobals = &Client->Globals;
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
IddCxLibraryUnbindClient(
    _In_ PWDF_CLASS_BIND_INFO ClassBindInfo,
    _In_ PVOID *ComponentGlobals)
{
    PIDD_DRIVER_GLOBALS *ClientGlobals = (PIDD_DRIVER_GLOBALS *)ClassBindInfo->ClassBindInfo;
    PIDD_CLIENT Client;

    UNREFERENCED_PARAMETER(ComponentGlobals);

    if (*ClientGlobals == NULL)
        return;

    Client = CONTAINING_RECORD(*ClientGlobals, IDD_CLIENT, Globals);
    if (Client->Signature != IDD_CLIENT_SIGNATURE)
    {
        IDD_ERROR("IddCx: unbind with a foreign globals pointer %p\n", *ClientGlobals);
        return;
    }

    HeapFree(GetProcessHeap(), 0, Client);
    *ClientGlobals = NULL;
}

/**
 * @brief
 * Returns the client record behind a driver globals pointer.
 */
PIDD_CLIENT
IddClientFromGlobals(
    _In_ PIDD_DRIVER_GLOBALS DriverGlobals)
{
    PIDD_CLIENT Client;

    if (DriverGlobals == NULL)
        return NULL;

    Client = CONTAINING_RECORD(DriverGlobals, IDD_CLIENT, Globals);
    if (Client->Signature != IDD_CLIENT_SIGNATURE)
        return NULL;

    return Client;
}

static WDF_CLASS_LIBRARY_INFO IddClassLibraryInfo =
{
    sizeof(WDF_CLASS_LIBRARY_INFO),
    { IDD_CX_MAJOR, IDD_CX_MINOR, 0 },
    IddCxLibraryInitialize,
    IddCxLibraryDeinitialize,
    IddCxLibraryBindClient,
    IddCxLibraryUnbindClient
};

static
NTSTATUS
NTAPI
IddCxGetVersionImpl(
    _In_ PIDD_DRIVER_GLOBALS DriverGlobals,
    _Out_ IDARG_OUT_GETVERSION *pOutArgs)
{
    UNREFERENCED_PARAMETER(DriverGlobals);

    pOutArgs->IddCxVersion = IDDCX_VERSION_SELENIUM;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
IddCxCheckOsFeatureSupportImpl(
    _In_ PIDD_DRIVER_GLOBALS DriverGlobals,
    _Out_ IDARG_OUT_FEATURES_SUPPORTED *pOutArgs)
{
    PIDD_CLIENT Client = IddClientFromGlobals(DriverGlobals);
    ULONG Size;

    if (Client == NULL || Client->Major != IDD_CX_MAJOR)
        return STATUS_INVALID_PARAMETER;

    Size = pOutArgs->Size;
    if (Size < sizeof(*pOutArgs))
    {
        IDD_ERROR("IddCx: IDARG_OUT_FEATURES_SUPPORTED size %lu is too small\n", Size);
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(pOutArgs, Size);
    pOutArgs->Size = Size;
    pOutArgs->Features_1_11 = (IDDCX_DEVICE_FEATURES_1_11)(IddOsFeatureFlags &
        (IDD_OS_FLAG_D3D12 | IDD_OS_FLAG_DISPLAY_ID_ONLY | IDD_OS_FLAG_UPDATE_REENCODE_COUNT));

    IddCheckOsFeatureSupportCalled = TRUE;
    return STATUS_SUCCESS;
}

/* Entries this class extension does not implement yet */

#define IDD_STUB_NTSTATUS(Name) \
    static \
    NTSTATUS \
    NTAPI \
    Name##Stub(VOID) \
    { \
        IDD_UNIMPLEMENTED(#Name); \
        return STATUS_NOT_IMPLEMENTED; \
    }

#define IDD_STUB_HRESULT(Name) \
    static \
    HRESULT \
    NTAPI \
    Name##Stub(VOID) \
    { \
        IDD_UNIMPLEMENTED(#Name); \
        return E_NOTIMPL; \
    }

IDD_STUB_NTSTATUS(IddCxMonitorUpdateModes)
IDD_STUB_NTSTATUS(IddCxAdapterUpdateMaxDisplayPipelineRate)
IDD_STUB_NTSTATUS(IddCxMonitorSetupHardwareCursor)
IDD_STUB_NTSTATUS(IddCxMonitorQueryHardwareCursor)
IDD_STUB_HRESULT(IddCxSwapChainSetDevice)
IDD_STUB_HRESULT(IddCxSwapChainReleaseAndAcquireBuffer)
IDD_STUB_HRESULT(IddCxSwapChainGetDirtyRects)
IDD_STUB_HRESULT(IddCxSwapChainGetMoveRegions)
IDD_STUB_HRESULT(IddCxSwapChainFinishedProcessingFrame)
IDD_STUB_NTSTATUS(IddCxSwapChainReportFrameStatistics)
IDD_STUB_NTSTATUS(IddCxMonitorOpmSetMftContext)
IDD_STUB_HRESULT(IddCxSwapChainGetFrameLatency)
IDD_STUB_NTSTATUS(IddCxReportCriticalError)
IDD_STUB_NTSTATUS(IddCxMonitorSetSrmList)
IDD_STUB_NTSTATUS(IddCxMonitorGetSrmListVersion)
IDD_STUB_NTSTATUS(IddCxAdapterDisplayConfigUpdate)
IDD_STUB_NTSTATUS(IddCxAdapterDisplayConfigUpdateForContainer)
IDD_STUB_HRESULT(IddCxSwapChainInSystemMemory)
IDD_STUB_HRESULT(IddCxSwapChainReleaseAndAcquireSystemBuffer)
IDD_STUB_HRESULT(IddCxSwapChainGetPhysicallyContiguousAddress)
IDD_STUB_NTSTATUS(IddCxMonitorQueryHardwareCursor2)
IDD_STUB_HRESULT(IddCxSetRealtimeGPUPriority)
IDD_STUB_HRESULT(IddCxSwapChainReleaseAndAcquireBuffer2)
IDD_STUB_HRESULT(IddCxMonitorQueryHardwareCursor3)
IDD_STUB_HRESULT(IddCxAdapterDisplayConfigUpdate2)
IDD_STUB_NTSTATUS(IddCxMonitorUpdateModes2)
IDD_STUB_HRESULT(IddCxAdapterDisplayConfigUpdateForContainer2)
IDD_STUB_HRESULT(IddCxSwapChainSetDevice2)
IDD_STUB_HRESULT(IddCxSwapChainUpdateStaticDesktopReencodeFrameCount)

static
VOID
NTAPI
IddCxAdapterSetRenderAdapterStub(VOID)
{
    IDD_UNIMPLEMENTED("IddCxAdapterSetRenderAdapter");
}

#define IDD_SLOT(Function) ((PFN_IDD_CX)(Function))

const PFN_IDD_CX IddFunctionTable[IDD_CX_FUNCTION_COUNT] =
{
    IDD_SLOT(IddCxDeviceInitConfigImpl),
    IDD_SLOT(IddCxDeviceInitializeImpl),
    IDD_SLOT(IddCxAdapterInitAsyncImpl),
    IDD_SLOT(IddCxMonitorCreateImpl),
    IDD_SLOT(IddCxMonitorArrivalImpl),
    IDD_SLOT(IddCxMonitorDepartureImpl),
    IDD_SLOT(IddCxMonitorUpdateModesStub),
    IDD_SLOT(IddCxAdapterUpdateMaxDisplayPipelineRateStub),
    IDD_SLOT(IddCxMonitorSetupHardwareCursorStub),
    IDD_SLOT(IddCxMonitorQueryHardwareCursorStub),
    IDD_SLOT(IddCxSwapChainSetDeviceStub),
    IDD_SLOT(IddCxSwapChainReleaseAndAcquireBufferStub),
    IDD_SLOT(IddCxSwapChainGetDirtyRectsStub),
    IDD_SLOT(IddCxSwapChainGetMoveRegionsStub),
    IDD_SLOT(IddCxSwapChainFinishedProcessingFrameStub),
    IDD_SLOT(IddCxSwapChainReportFrameStatisticsStub),
    IDD_SLOT(IddCxDeviceInitOpmModeImpl),
    IDD_SLOT(IddCxMonitorOpmSetMftContextStub),
    IDD_SLOT(IddCxSwapChainGetFrameLatencyStub),
    IDD_SLOT(IddCxGetVersionImpl),
    IDD_SLOT(IddCxReportCriticalErrorStub),
    IDD_SLOT(IddCxMonitorSetSrmListStub),
    IDD_SLOT(IddCxMonitorGetSrmListVersionStub),
    IDD_SLOT(IddCxAdapterSetRenderAdapterStub),
    IDD_SLOT(IddCxAdapterDisplayConfigUpdateStub),
    IDD_SLOT(IddCxAdapterDisplayConfigUpdateForContainerStub),
    IDD_SLOT(IddCxSwapChainInSystemMemoryStub),
    IDD_SLOT(IddCxSwapChainReleaseAndAcquireSystemBufferStub),
    IDD_SLOT(IddCxSwapChainGetPhysicallyContiguousAddressStub),
    IDD_SLOT(IddCxMonitorQueryHardwareCursor2Stub),
    IDD_SLOT(IddCxSetRealtimeGPUPriorityStub),
    IDD_SLOT(IddCxSwapChainReleaseAndAcquireBuffer2Stub),
    IDD_SLOT(IddCxMonitorQueryHardwareCursor3Stub),
    IDD_SLOT(IddCxAdapterDisplayConfigUpdate2Stub),
    IDD_SLOT(IddCxMonitorUpdateModes2Stub),
    IDD_SLOT(IddCxAdapterDisplayConfigUpdateForContainer2Stub),
    IDD_SLOT(IddCxCheckOsFeatureSupportImpl),
    IDD_SLOT(IddCxSwapChainSetDevice2Stub),
    IDD_SLOT(IddCxSwapChainUpdateStaticDesktopReencodeFrameCountStub),
};

static
VOID
NTAPI
IddCxEvtDriverUnload(
    _In_ WDFDRIVER Driver)
{
    UNREFERENCED_PARAMETER(Driver);
    IDD_TRACE("IddCx: driver unload\n");
}

/**
 * @brief
 * Asks dxgkrnl which indirect display features this system turned on.
 */
static
ULONG64
IddQueryOsFlags(VOID)
{
    IDD_ESCAPE_DATA Data;
    D3DKMT_ESCAPE Escape;
    ULONG64 Flags = 0;
    NTSTATUS Status;

    RtlZeroMemory(&Data, sizeof(Data));
    Data.EscapeCode = IddEscapeQueryOsIddFlags;
    Data.OutputSize = sizeof(Flags);
    Data.OutputBuffer = &Flags;

    RtlZeroMemory(&Escape, sizeof(Escape));
    Escape.Type = (D3DKMT_ESCAPETYPE)IDD_ESCAPE_TYPE;
    Escape.pPrivateDriverData = &Data;
    Escape.PrivateDriverDataSize = sizeof(Data);

    Status = D3DKMTEscape(&Escape);
    if (!NT_SUCCESS(Status))
    {
        IDD_TRACE("IddCx: OS IDD flags query failed 0x%lx\n", Status);
        return ~0ULL;
    }

    return Flags;
}

EXTERN_C
NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG Config;
    ULONG64 OsFlags;
    NTSTATUS Status;
    ULONG Index;

    OsFlags = IddQueryOsFlags();
    IddOsFeatureFlags = (ULONG)(OsFlags & (IDD_OS_FLAG_D3D12 |
                                           IDD_OS_FLAG_DISPLAY_ID_ONLY |
                                           IDD_OS_FLAG_UPDATE_REENCODE_COUNT));

    WDF_DRIVER_CONFIG_INIT(&Config, NULL);
    Config.EvtDriverUnload = IddCxEvtDriverUnload;
    Config.DriverInitFlags = WdfDriverInitNonPnpDriver;
    Config.DriverPoolTag = IDD_CLIENT_SIGNATURE;

    Status = WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &Config, WDF_NO_HANDLE);
    if (!NT_SUCCESS(Status))
    {
        IDD_ERROR("IddCx: WdfDriverCreate failed 0x%lx\n", Status);
        return Status;
    }

    if (WdfRegisterClassLibrary == NULL)
        return STATUS_INVALID_DEVICE_STATE;

    Status = WdfRegisterClassLibrary(&IddClassLibraryInfo, RegistryPath, NULL);
    if (!NT_SUCCESS(Status))
    {
        IDD_ERROR("IddCx: class library registration failed 0x%lx\n", Status);
        return Status;
    }

    for (Index = 0; Index < ARRAYSIZE(IddDefaultGammaTable); Index++)
    {
        float Level = (float)Index / (float)(ARRAYSIZE(IddDefaultGammaTable) - 1);

        IddDefaultGammaTable[Index].Red = Level;
        IddDefaultGammaTable[Index].Green = Level;
        IddDefaultGammaTable[Index].Blue = Level;
    }

    return STATUS_SUCCESS;
}
