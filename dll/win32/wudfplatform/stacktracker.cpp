/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Stack capture and symbol loading for reference count tracking
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "platformp.h"

typedef BOOL (WINAPI *PFN_SYM_INITIALIZE)(HANDLE Process, PCSTR SearchPath, BOOL InvadeProcess);
typedef BOOL (WINAPI *PFN_SYM_CLEANUP)(HANDLE Process);
typedef DWORD64 (WINAPI *PFN_SYM_LOAD_MODULE64)(HANDLE Process, HANDLE File, PCSTR ImageName,
                                                PCSTR ModuleName, DWORD64 BaseOfDll, DWORD SizeOfDll);
typedef BOOL (WINAPI *PFN_SYM_UNLOAD_MODULE64)(HANDLE Process, DWORD64 BaseOfDll);

/* Resolved once dbghelp is pulled in by the first Configure that asks for stacks */
static struct
{
    PFN_SYM_INITIALIZE Initialize;
    PFN_SYM_CLEANUP Cleanup;
    PFN_SYM_LOAD_MODULE64 LoadModule64;
    PFN_SYM_UNLOAD_MODULE64 UnloadModule64;
} g_SymbolApi;

/* Frames RtlCaptureStackBackTrace returns before trimming the tracker's own two */
#define TRACKER_CAPTURE_DEPTH 16
#define TRACKER_SKIPPED_FRAMES 2

/* Base and size of a loaded image, read from its own headers */
static
HRESULT
GetImageRange(
    _In_ HMODULE Module,
    _Out_ PDWORD64 Base,
    _Out_ PDWORD Size)
{
    PIMAGE_NT_HEADERS Headers;

    *Base = 0;
    *Size = 0;

    if (Module == NULL)
        return HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);

    Headers = RtlImageNtHeader(Module);
    if (Headers == NULL)
        return HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT);

    *Base = (DWORD64)(ULONG_PTR)Module;
    *Size = Headers->OptionalHeader.SizeOfImage;
    return S_OK;
}

PlatformStackTracker::PlatformStackTracker(
    _In_ PlatformCore *Owner) :
    PlatformObject<IUMDFStackTracker>(Owner),
    m_SectionReady(FALSE),
    m_SymbolsReady(FALSE),
    m_DbgHelp(NULL)
{
}

PlatformStackTracker::~PlatformStackTracker()
{
    if (m_SymbolsReady)
    {
        g_SymbolApi.Cleanup(GetCurrentProcess());
        m_SymbolsReady = FALSE;
    }

    if (m_SectionReady)
    {
        DeleteCriticalSection(&m_Section);
        m_SectionReady = FALSE;
    }
}

HRESULT
PlatformStackTracker::Initialize(VOID)
{
    if (!InitializeCriticalSectionAndSpinCount(&m_Section, 0x80000000))
        return HresultFromLastError();

    m_SectionReady = TRUE;
    return S_OK;
}

HRESULT
PlatformStackTracker::LoadSymbolEngine(VOID)
{
    if (m_DbgHelp == NULL)
    {
        m_DbgHelp = LoadLibraryW(L"dbghelp.dll");
        if (m_DbgHelp == NULL)
            return HresultFromLastError();
    }

    g_SymbolApi.Initialize = (PFN_SYM_INITIALIZE)GetProcAddress(m_DbgHelp, "SymInitialize");
    g_SymbolApi.Cleanup = (PFN_SYM_CLEANUP)GetProcAddress(m_DbgHelp, "SymCleanup");
    g_SymbolApi.LoadModule64 = (PFN_SYM_LOAD_MODULE64)GetProcAddress(m_DbgHelp, "SymLoadModule64");
    g_SymbolApi.UnloadModule64 = (PFN_SYM_UNLOAD_MODULE64)GetProcAddress(m_DbgHelp, "SymUnloadModule64");

    if (g_SymbolApi.Initialize == NULL ||
        g_SymbolApi.Cleanup == NULL ||
        g_SymbolApi.LoadModule64 == NULL ||
        g_SymbolApi.UnloadModule64 == NULL)
    {
        return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    }

    if (!g_SymbolApi.Initialize(GetCurrentProcess(), NULL, TRUE))
        return HresultFromLastError();

    return S_OK;
}

/* Symbols only get loaded once reference count tracking is turned on */
HRESULT
PlatformStackTracker::Configure(
    _In_ BOOL TrackStacks)
{
    HRESULT Result = S_OK;

    EnterCriticalSection(&m_Section);

    if (TrackStacks && !m_SymbolsReady)
    {
        Result = LoadSymbolEngine();
        if (SUCCEEDED(Result))
            m_SymbolsReady = TRUE;
        else
            UmdfDbgPrint("UMDF: Stack tracking symbol setup failed %#x\n", Result);
    }

    LeaveCriticalSection(&m_Section);
    return Result;
}

HRESULT
STDMETHODCALLTYPE
PlatformStackTracker::QueryInterface(
    _In_ REFIID Iid,
    _Out_ PVOID *Object)
{
    if (Object == NULL)
        return E_INVALIDARG;

    return QueryOwn(Iid, IID_IUMDFStackTracker, Object);
}

HRESULT
STDMETHODCALLTYPE
PlatformStackTracker::LoadModule(
    _In_ PCWSTR Path,
    _In_ HMODULE Module)
{
    CHAR AnsiPath[MAX_PATH];
    DWORD64 Base;
    DWORD Size;
    DWORD64 Loaded;
    DWORD Error;
    HRESULT Result;

    if (!m_SymbolsReady)
        return S_FALSE;

    Result = GetImageRange(Module, &Base, &Size);
    if (FAILED(Result))
        return Result;

    if (WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, Path, -1, AnsiPath, MAX_PATH, NULL, NULL) == 0)
        return HresultFromLastError();

    AnsiPath[MAX_PATH - 1] = ANSI_NULL;

    EnterCriticalSection(&m_Section);
    Loaded = g_SymbolApi.LoadModule64(GetCurrentProcess(), NULL, AnsiPath, NULL, Base, Size);
    Error = GetLastError();
    LeaveCriticalSection(&m_Section);

    if (Loaded != 0)
        return S_OK;

    /* Zero with no error means the module was already known */
    if (Error == ERROR_SUCCESS)
        return S_FALSE;

    return HresultFromWin32Code(Error);
}

HRESULT
STDMETHODCALLTYPE
PlatformStackTracker::UnloadModule(
    _In_ HMODULE Module)
{
    DWORD64 Base;
    DWORD Size;
    BOOL Unloaded;
    DWORD Error;
    HRESULT Result;

    if (!m_SymbolsReady)
        return S_FALSE;

    Result = GetImageRange(Module, &Base, &Size);
    if (FAILED(Result))
        return Result;

    EnterCriticalSection(&m_Section);
    Unloaded = g_SymbolApi.UnloadModule64(GetCurrentProcess(), Base);
    Error = GetLastError();
    LeaveCriticalSection(&m_Section);

    if (Unloaded)
        return S_OK;

    return HresultFromWin32Code(Error);
}

/* Fills the return addresses of the caller's stack, newest first */
VOID
STDMETHODCALLTYPE
PlatformStackTracker::GetStackFrames(
    _Inout_ STACKFRAME64 *Frames,
    _Inout_ PULONG FrameCount)
{
    PVOID Trace[TRACKER_CAPTURE_DEPTH];
    ULONG Captured;
    ULONG Filled = 0;
    ULONG Index;

    if (m_SymbolsReady)
    {
        EnterCriticalSection(&m_Section);

        RtlZeroMemory(Trace, sizeof(Trace));
        RtlZeroMemory(Frames, *FrameCount * sizeof(*Frames));

        Captured = RtlCaptureStackBackTrace(0, TRACKER_CAPTURE_DEPTH, Trace, NULL);
        Captured = min(Captured, *FrameCount + TRACKER_SKIPPED_FRAMES);

        if (Captured > TRACKER_SKIPPED_FRAMES)
        {
            Filled = Captured - TRACKER_SKIPPED_FRAMES;
            for (Index = 0; Index < Filled; Index++)
            {
                Frames[Index].AddrReturn.Offset = (DWORD64)(ULONG_PTR)Trace[Index + TRACKER_SKIPPED_FRAMES];
                Frames[Index].AddrReturn.Mode = AddrModeFlat;
            }
        }

        LeaveCriticalSection(&m_Section);
    }

    *FrameCount = Filled;
}
