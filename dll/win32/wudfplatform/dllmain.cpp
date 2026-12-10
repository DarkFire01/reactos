/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     WUDFPlatform entry points, allocation and verifier helpers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "platformp.h"

IUMDFPlatform *g_LibraryPlatform;
IUMDFPlatformSecurity *g_LibrarySecurity;

const PCWSTR g_ComponentNames[WdfComponentMax] =
{
    L"Invalid",
    L"Platform",
    L"Reflector",
    L"DriverManager",
    L"Host",
    L"Framework",
    L"Test"
};

const PCWSTR g_ErrorTypeNames[WdfDriverStopTypeMax] =
{
    L"Internal",
    L"Driver",
    L"Caller",
    L"External",
    L"UnhandledException"
};

static const PCWSTR g_ProblemNames[WudfProblem_Max] =
{
    L"None",
    L"Cancelled",
    L"SendFailure",
    L"Timeout",
    L"InvalidRequest",
    L"InvalidReply",
    L"FailedCriticalOperation",
    L"FailedToExit",
    L"Disconnect",
    L"LeakingHandle",
    L"InvalidInterruptState",
    L"IsrTimedOut",
    L"PowerWatchdogTimeout",
    L"DmaFault"
};

/* Every allocation in the library comes zeroed from the process heap */
void *
__cdecl
operator new(
    _In_ size_t Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

void
__cdecl
operator delete(
    _In_opt_ void *Memory)
{
    if (Memory != NULL)
        HeapFree(GetProcessHeap(), 0, Memory);
}

void
__cdecl
operator delete(
    _In_opt_ void *Memory,
    _In_ size_t Size)
{
    UNREFERENCED_PARAMETER(Size);

    if (Memory != NULL)
        HeapFree(GetProcessHeap(), 0, Memory);
}

/* Arrays take the same zeroed process heap path, so FreeMemory can release them */
void *
__cdecl
operator new[](
    _In_ size_t Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

void
__cdecl
operator delete[](
    _In_opt_ void *Memory)
{
    if (Memory != NULL)
        HeapFree(GetProcessHeap(), 0, Memory);
}

void
__cdecl
operator delete[](
    _In_opt_ void *Memory,
    _In_ size_t Size)
{
    UNREFERENCED_PARAMETER(Size);

    if (Memory != NULL)
        HeapFree(GetProcessHeap(), 0, Memory);
}

PCWSTR
ComponentName(
    _In_ WdfComponentType Component)
{
    if ((ULONG)Component > WdfComponentTest)
        return L"(Unrecognized)";

    return g_ComponentNames[Component];
}

PCWSTR
ProblemName(
    _In_ WudfProblem Problem)
{
    if ((ULONG)Problem > WudfProblem_DmaFault)
        return L"(unrecognized)";

    return g_ProblemNames[Problem];
}

ULONG
__cdecl
UmdfDbgPrint(
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    va_list Arguments;
    ULONG Result;

    va_start(Arguments, Format);
    Result = vDbgPrintEx(WUDF_DPFLTR_ID, 0, Format, Arguments);
    va_end(Arguments);

    return Result;
}

VOID
PlatformVerify(
    _In_opt_ IUMDFPlatform *Platform,
    _In_ PCWSTR File,
    _In_ ULONG Line,
    _In_ PCSTR Function,
    _In_ WdfDriverStopType Kind,
    _In_ WdfErrorClass Class,
    _In_ ULONG Error,
    _In_ PCSTR Message,
    _In_ BOOLEAN Test)
{
    WCHAR Location[1060];
    CONTEXT Context;
    IUMDFPlatform2 *Platform2 = NULL;
    ULONG64 StopCode;
    HRESULT FormatResult;

    if (Test)
        return;

    RtlZeroMemory(Location, sizeof(Location));
    RtlCaptureContext(&Context);
    FormatResult = StringCbPrintfW(Location, sizeof(Location), L"%s:%u(%S)", File, Line, Function);

    /* Objects that never learned their owner report through the core platform */
    if (Platform == NULL)
        Platform = g_CorePlatform;

    if (Platform == NULL ||
        FAILED(Platform->QueryInterface(IID_IUMDFPlatform2, (PVOID *)&Platform2)))
    {
        return;
    }

    Platform2->SetVerifierErrorCode(Error);

    /* The platform component sits in the top byte of every stop code it raises */
    StopCode = ((ULONG64)WdfComponentPlatform << 56) |
               ((ULONG64)(((ULONG)Kind << 16) | (ULONG)Class) << 32) |
               Error;

    Platform2->UmdfDriverStopWithActiveDriver(Kind,
                                              StopCode,
                                              SUCCEEDED(FormatResult) ? Location : File,
                                              Message,
                                              &Context,
                                              NULL);
    Platform2->Release();
}

VOID
PlatformVerifyStatic(
    _In_ PCWSTR File,
    _In_ ULONG Line,
    _In_ PCSTR Function,
    _In_ PCSTR Message,
    _In_ BOOLEAN Test)
{
    WCHAR Location[1060];
    CONTEXT Context;
    IUMDFPlatform *Core;
    HRESULT FormatResult;

    if (Test)
        return;

    RtlZeroMemory(Location, sizeof(Location));
    FormatResult = StringCbPrintfW(Location, sizeof(Location), L"%s:%u(%S)", File, Line, Function);

    Core = (g_LibraryPlatform != NULL) ? g_LibraryPlatform : g_CorePlatform;
    if (Core == NULL)
    {
        PlatformTerminate(WdfHostExit_InternalDriverStopReported);
        return;
    }

    RtlCaptureContext(&Context);
    Core->UmdfDriverStop(WdfInternalError,
                         (ULONG64)WdfComponentPlatform << 56,
                         SUCCEEDED(FormatResult) ? Location : File,
                         Message,
                         &Context);
}

extern "C"
{

HRESULT
NTAPI
DllGetClassObject(
    _In_ REFCLSID ClassId,
    _In_ REFIID Iid,
    _Out_ PVOID *Object)
{
    PlatformCore *Platform = NULL;
    HRESULT Result;

    if (Object == NULL)
        return E_INVALIDARG;

    *Object = NULL;

    if (!IsEqualCLSID(ClassId, CLSID_UMDFPlatform))
        return CLASS_E_CLASSNOTAVAILABLE;

    Result = PlatformCore::Create(&Platform);
    if (FAILED(Result))
        return Result | 0x10000000;

    Result = Platform->QueryInterface(Iid, Object);
    Platform->Release();

    return FAILED(Result) ? (Result | 0x10000000) : S_OK;
}

}

/* Exported under its C++ name, ordinal 1 */
HRESULT
NTAPI
GetPlatformObject(
    _Out_ IUMDFPlatform **Platform)
{
    return DllGetClassObject(CLSID_UMDFPlatform, IID_IUMDFPlatform, (PVOID *)Platform);
}

extern "C"
{

HRESULT
NTAPI
GetAndInitializePlatformObject(
    _In_ WdfComponentType Component,
    _In_ PCWSTR RootDirectoryPath,
    _In_ BOOL AddContextToProcessThreads,
    _In_ BOOL CustomDriverHostPool,
    _In_opt_ PWDF_CUSTOMPOOL_OPTIONS Options,
    _In_opt_ PCWSTR Identifier,
    _In_opt_ PCWSTR GlobalTraceSessionName,
    _In_opt_ const GUID *HostLifetimeId,
    _Out_ IUMDFPlatform **Platform)
{
    PlatformCore *Core = NULL;
    IUMDFPlatform *Interface = NULL;
    HRESULT Result;

    Result = PlatformCore::Create(&Core);
    if (SUCCEEDED(Result))
    {
        Result = Core->QueryInterface(IID_IUMDFPlatform, (PVOID *)&Interface);
        Core->Release();
    }

    if (FAILED(Result))
        return Result | 0x10000000;

    Result = Interface->Initialize(Component,
                                   RootDirectoryPath,
                                   AddContextToProcessThreads,
                                   CustomDriverHostPool,
                                   Options,
                                   Identifier,
                                   GlobalTraceSessionName,
                                   HostLifetimeId);
    if (FAILED(Result))
    {
        Interface->Release();
        return Result;
    }

    *Platform = Interface;
    return Result;
}

HRESULT
NTAPI
InitializePlatformLibrary(
    _In_ IUMDFPlatform *Platform)
{
    Platform->AddRef();
    Platform->GetPlatformSecurity(&g_LibrarySecurity);
    g_LibraryPlatform = Platform;

    return S_OK;
}

VOID
NTAPI
ShutdownPlatformLibrary(VOID)
{
    if (g_LibrarySecurity != NULL)
    {
        g_LibrarySecurity->Release();
        g_LibrarySecurity = NULL;
    }

    g_LibraryPlatform->Release();
    g_LibraryPlatform = NULL;
}

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ PVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);

    switch (Reason)
    {
        case DLL_PROCESS_ATTACH:
            ClearPlatformTestingCallbacks();
            return SUCCEEDED(PlatformCore::InitializeClass(Instance));

        case DLL_THREAD_ATTACH:
            if (g_AttachThreadContext)
                PlatformCore::AttachThreadContext();
            break;

        case DLL_THREAD_DETACH:
            PlatformCore::DetachThreadContext();
            break;

        case DLL_PROCESS_DETACH:
            PlatformCore::CleanupClass();
            break;
    }

    return TRUE;
}

}
