/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Driver host process state and the IWudfHost2 interface
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "hostp.h"

HostGlobalState g_Host;
HostObjectTable g_IrpTable;
HostObjectTable g_DeviceStackTable;
HostObjectTable g_ModuleTable;

IUMDFPlatform *g_Platform;
IUMDFPlatformModule *g_PlatformModule;
IUMDFLPCInterface *g_LpcFactory;
GUID g_LifetimeId;
HOST_COMMAND_LINE g_CommandLine;
ULONG g_ModuleLoadTimeoutSeconds;
WCHAR g_SystemPath[MAX_PATH];
ULONG g_SystemPathCch;
WCHAR g_DiagnosticsRoot[MAX_PATH];
PWSTR g_DriverRootPath;
ULONG g_DriverRootPathCch;

/* The host's own reference to the platform and its security object */
static IUMDFPlatform *g_LibraryPlatform;
static IUMDFPlatformSecurity *g_LibrarySecurity;

/* Host IWudfHost2 */

HostGlobalState::HostGlobalState() :
    m_TlsIndex(TLS_OUT_OF_INDEXES),
    m_BootMode(WUDF_BOOT_MODE_NORMAL)
{
}

/* The impersonation flag lives in a TLS slot that starts out clear on every thread */
HRESULT
HostGlobalState::Initialize(VOID)
{
    HRESULT Result = S_OK;
    ULONG Mode = 0;

    m_TlsIndex = TlsAlloc();
    if (m_TlsIndex == TLS_OUT_OF_INDEXES || !TlsSetValue(m_TlsIndex, NULL))
        Result = HRESULT_FROM_WIN32(GetLastError());

    if (!HostQuerySafeBootMode(&Mode))
        return HRESULT_FROM_WIN32(GetLastError());

    m_BootMode = (WUDF_BOOT_MODE)Mode;
    HOST_TRACE("WUDFHost: boot mode %lu\n", Mode);

    return Result;
}

VOID
HostGlobalState::Shutdown(VOID)
{
    if (m_TlsIndex == TLS_OUT_OF_INDEXES)
        return;

    TlsFree(m_TlsIndex);
    m_TlsIndex = TLS_OUT_OF_INDEXES;
}

HRESULT
STDMETHODCALLTYPE
HostGlobalState::QueryInterface(
    _In_ REFIID Iid,
    _Out_ PVOID *Object)
{
    if (Object == NULL)
        return E_INVALIDARG;

    if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_IWudfHost) || IsEqualIID(Iid, IID_IWudfHost2))
    {
        *Object = static_cast<IWudfHost2 *>(this);
        return S_OK;
    }

    *Object = NULL;
    return E_NOINTERFACE;
}

/* A static object: the reference count is not tracked */
ULONG
STDMETHODCALLTYPE
HostGlobalState::AddRef(VOID)
{
    return 1;
}

ULONG
STDMETHODCALLTYPE
HostGlobalState::Release(VOID)
{
    return 1;
}

BOOL
STDMETHODCALLTYPE
HostGlobalState::IsCurrentThreadImpersonated(VOID)
{
    ULONG_PTR Flags = (ULONG_PTR)TlsGetValue(m_TlsIndex);

    if (Flags == 0)
        HOST_VERIFY_INTERNAL("Invalid data in TLS", GetLastError() == ERROR_SUCCESS);

    return (Flags & 1) != 0;
}

LPCGUID
STDMETHODCALLTYPE
HostGlobalState::GetLifetimeId(VOID)
{
    return &g_LifetimeId;
}

WUDF_BOOT_MODE
STDMETHODCALLTYPE
HostGlobalState::GetUmdfBootMode(VOID)
{
    return m_BootMode;
}

/* Framework queues link IRPs through the entry GetListEntry handed out */
IWudfIrp *
STDMETHODCALLTYPE
HostGlobalState::GetIrpFromListEntry(
    _In_ PLIST_ENTRY ListEntry)
{
    return HostIrpFromQueueEntry(ListEntry);
}

/* Host object tables */

HostObjectTable::HostObjectTable() :
    m_Initialized(FALSE)
{
    InitializeListHead(&m_Head);
}

HostObjectTable::~HostObjectTable()
{
    HOST_VERIFY_INTERNAL("Host object table is not empty", IsListEmpty(&m_Head));

    if (m_Initialized)
    {
        DeleteCriticalSection(&m_Lock);
        m_Initialized = FALSE;
    }
}

HRESULT
HostObjectTable::Initialize(VOID)
{
    if (!InitializeCriticalSectionAndSpinCount(&m_Lock, 0x80000400))
        return HRESULT_FROM_WIN32(GetLastError());

    m_Initialized = TRUE;
    return S_OK;
}

VOID
HostObjectTable::Lock(VOID)
{
    EnterCriticalSection(&m_Lock);
}

VOID
HostObjectTable::Unlock(VOID)
{
    LeaveCriticalSection(&m_Lock);
}

BOOLEAN
HostObjectTable::IsEmpty(VOID)
{
    BOOLEAN Empty;

    Lock();
    Empty = IsListEmpty(&m_Head);
    Unlock();

    return Empty;
}

VOID
HostObjectTable::Insert(
    _Inout_ PLIST_ENTRY Entry)
{
    Lock();
    InsertTailList(&m_Head, Entry);
    Unlock();
}

VOID
HostObjectTable::Remove(
    _Inout_ PLIST_ENTRY Entry)
{
    Lock();
    RemoveEntryList(Entry);
    InitializeListHead(Entry);
    Unlock();
}

/* Platform library state */

HRESULT
NTAPI
HostLibraryInitialize(
    _In_ IUMDFPlatform *Platform)
{
    Platform->AddRef();
    Platform->GetPlatformSecurity(&g_LibrarySecurity);
    g_LibraryPlatform = Platform;

    return S_OK;
}

VOID
NTAPI
HostLibraryShutdown(VOID)
{
    if (g_LibrarySecurity != NULL)
    {
        g_LibrarySecurity->Release();
        g_LibrarySecurity = NULL;
    }

    if (g_LibraryPlatform != NULL)
    {
        g_LibraryPlatform->Release();
        g_LibraryPlatform = NULL;
    }
}

/*
 * A failed check stops the host through the platform. The code carries the
 * component in the top byte, then the stop kind, the error class and the error.
 */
VOID
NTAPI
HostVerify(
    _In_ PCSTR File,
    _In_ ULONG Line,
    _In_ PCSTR Function,
    _In_ WdfDriverStopType Kind,
    _In_ WdfErrorClass Class,
    _In_ ULONG Error,
    _In_ PCSTR Message,
    _In_ BOOLEAN Condition,
    _In_opt_ PSTR ActiveDriver)
{
    IUMDFPlatform2 *Platform2 = NULL;
    WCHAR Location[MAX_PATH * 2];
    PCWSTR Where = Location;
    CONTEXT Context;
    ULONG64 Code;

    if (Condition)
        return;

    HOST_TRACE("WUDFHost: verify failed in %s (%s:%lu): %s\n", Function, File, Line, Message);

    if (g_Platform == NULL)
        return;

    ZeroMemory(Location, sizeof(Location));
    RtlCaptureContext(&Context);

    if (FAILED(StringCbPrintfW(Location, sizeof(Location), L"%S:%u(%S)", File, Line, Function)))
        Where = L"WUDFHost";

    if (FAILED(g_Platform->QueryInterface(IID_IUMDFPlatform2, (PVOID *)&Platform2)))
        return;

    Code = ((ULONG64)WdfComponentHost << 56) |
           ((ULONG64)(ULONG)Kind << 48) |
           ((ULONG64)(ULONG)Class << 32) |
           Error;

    Platform2->SetVerifierErrorCode(Error);
    Platform2->UmdfDriverStopWithActiveDriver(Kind, Code, Where, Message, &Context, ActiveDriver);
    Platform2->Release();
}

/* Every request must be completed before the host goes away */
VOID
NTAPI
HostVerifyIrpTableEmpty(VOID)
{
    /* An early startup failure leaves the table without a lock */
    if (!g_IrpTable.IsInitialized())
        return;

    g_IrpTable.Lock();

    HOST_VERIFY(WdfDriverError,
                WdfErrorClass_HostGlobalIrpTableNotEmpty,
                2,
                "Pending requests found in IRP table after device removal.  Driver module NOT identified.",
                IsListEmpty(&g_IrpTable.m_Head));

    g_IrpTable.Unlock();
}
