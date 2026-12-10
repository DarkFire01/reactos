/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Core platform object behind IUMDFPlatform2
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "platformp.h"

PlatformCore *g_CorePlatform;
HANDLE g_DriverStopLock;
DWORD g_ThreadDataIndex = TLS_OUT_OF_INDEXES;
HMODULE g_PlatformModule;
BOOLEAN g_SecureMode;
BOOLEAN g_AttachThreadContext;
LPTOP_LEVEL_EXCEPTION_FILTER g_PreviousExceptionFilter;
USHORT g_MiniDumpType;
BOOLEAN g_PauseWatsonReportAllowed;

static LONG g_PlatformCount;

/* Verifier details kept for whoever inspects a crashed host */
static struct
{
    ULONG ErrorCode;
    ULONG BugCheckCode;
    ULONG64 Parameter1;
    ULONG64 Parameter2;
    ULONG64 Parameter3;
    ULONG64 Parameter4;
} g_VerifierData;

static FX_EXT_RDP_DATA g_RdpData;

typedef struct _HARDWARE_ID_ENTRY
{
    LIST_ENTRY Links;
    PWSTR HardwareId;
} HARDWARE_ID_ENTRY, *PHARDWARE_ID_ENTRY;

/* Device properties the remote desktop redirection stamps on a device */
static const DEVPROPKEY WudfRdpTerminalLuidKey =
    { { 0xc50a3f10, 0xaa5c, 0x4247, { 0xb8, 0x30, 0xd6, 0xa6, 0xf8, 0xea, 0xa3, 0x10 } }, 2 };
static const DEVPROPKEY WudfRdpSessionIdKey =
    { { 0x83da6326, 0x97a6, 0x4088, { 0x94, 0x53, 0xa1, 0x92, 0x3f, 0x57, 0x3b, 0x29 } }, 6 };
static const DEVPROPKEY WudfRdpActivityIdKey =
    { { 0xc50a3f10, 0xaa5c, 0x4247, { 0xb8, 0x30, 0xd6, 0xa6, 0xf8, 0xea, 0xa3, 0x10 } }, 4 };

/* Maps the DevObj style device record onto the setupapi one */
static
VOID
ToSetupDeviceData(
    _In_ PDO_DEVINFO_DATA Source,
    _Out_ PSP_DEVINFO_DATA Target)
{
    Target->cbSize = sizeof(*Target);
    Target->ClassGuid = Source->ClassGuid;
    Target->DevInst = Source->DevInst;
    Target->Reserved = (ULONG_PTR)Source->Reserved;
}

/* Reads the stop settings from the WUDF key; fails when the key is missing */
static
LONG
ReadDriverStopSettings(VOID)
{
    HKEY Key = NULL;
    ULONG Value = 0;
    ULONG Pause = 0;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, WUDF_REGISTRY_ROOT, 0, GENERIC_READ, &Key) != ERROR_SUCCESS)
        return ERROR_BAD_CONFIGURATION;

    if (PlatformCore::ReadDword(Key, L"LogMinidumpType", &Value) == ValuePresent)
        g_MiniDumpType = (USHORT)Value;

    if (PlatformCore::ReadDword(Key, L"PauseWatsonReportAllowed", &Pause) == ValuePresent)
        g_PauseWatsonReportAllowed = (Pause != 0);

    RegCloseKey(Key);
    return ERROR_SUCCESS;
}

HRESULT
PlatformCore::InitializeClass(
    _In_ HMODULE Module)
{
    g_DriverStopLock = CreateSemaphoreExW(NULL, 1, 1, NULL, 0, SEMAPHORE_ALL_ACCESS);
    if (g_DriverStopLock == NULL)
        return HresultFromLastError();

    if (g_PlatformModule == NULL)
    {
        g_ThreadDataIndex = TlsAlloc();
        if (g_ThreadDataIndex == TLS_OUT_OF_INDEXES)
        {
            CloseHandle(g_DriverStopLock);
            g_DriverStopLock = NULL;
            return CO_E_INIT_TLS;
        }

        g_PlatformModule = Module;
    }

    g_SecureMode = (NtCurrentPeb()->ProcessParameters->Flags & WUDF_SECURE_PROCESS_FLAG) != 0;
    if (g_SecureMode)
        return S_OK;

    return HresultFromWin32Code(ReadDriverStopSettings());
}

VOID
PlatformCore::CleanupClass(VOID)
{
    if (g_PlatformModule == NULL)
        return;

    g_PlatformModule = NULL;
    TlsFree(g_ThreadDataIndex);
    g_ThreadDataIndex = TLS_OUT_OF_INDEXES;

    if (g_DriverStopLock != NULL)
    {
        CloseHandle(g_DriverStopLock);
        g_DriverStopLock = NULL;
    }
}

/* Each thread gets one slot that heads its DDI activation frames */
HRESULT
PlatformCore::AttachThreadContext(VOID)
{
    PVOID *Slot;

    if (TlsGetValue(g_ThreadDataIndex) != NULL)
        return S_OK;

    Slot = new PVOID;
    if (Slot == NULL)
        return E_OUTOFMEMORY;

    *Slot = NULL;
    TlsSetValue(g_ThreadDataIndex, Slot);
    return S_OK;
}

VOID
PlatformCore::DetachThreadContext(VOID)
{
    PVOID *Slot = (PVOID *)TlsGetValue(g_ThreadDataIndex);

    if (Slot == NULL)
        return;

    TlsSetValue(g_ThreadDataIndex, NULL);
    delete Slot;
}

PlatformCore::PlatformCore() :
    m_References(1),
    m_Parent(NULL),
    m_Io(NULL),
    m_Security(NULL),
    m_Tracker(NULL),
    m_LogPath(NULL),
    m_HasLifetimeId(FALSE),
    m_CustomDriverHostPool(FALSE),
    m_ExceptionFilterActive(FALSE),
    m_TrackingConfigured(FALSE),
    m_DebugModeCount(0),
    m_PoolOptions(NULL)
{
    InterlockedIncrement(&g_PlatformCount);
    InitializeListHead(&m_HardwareIds);
    RtlZeroMemory(&m_Process, sizeof(m_Process));
    RtlZeroMemory(&m_LifetimeId, sizeof(m_LifetimeId));
    RtlZeroMemory(&m_Tracking, sizeof(m_Tracking));
}

PlatformCore::~PlatformCore()
{
    PLIST_ENTRY Entry;
    PHARDWARE_ID_ENTRY HardwareId;

    delete[] m_LogPath;
    InterlockedDecrement(&g_PlatformCount);

    delete[] m_Process.GlobalTraceSessionName;
    delete[] m_Process.RootDirectoryPath;
    delete[] m_Process.TraceFilePath;
    delete[] m_Process.FullDumpFileName;
    delete[] m_Process.HeapDumpFileName;
    delete[] m_Process.HardwareIdListFileName;
    delete[] m_Process.ConfigLogName;
    RtlZeroMemory(&m_Process, sizeof(m_Process));

    delete m_PoolOptions;
    m_PoolOptions = NULL;

    while (!IsListEmpty(&m_HardwareIds))
    {
        Entry = RemoveHeadList(&m_HardwareIds);
        HardwareId = CONTAINING_RECORD(Entry, HARDWARE_ID_ENTRY, Links);
        delete[] HardwareId->HardwareId;
        delete HardwareId;
    }

    if (m_Security != NULL)
    {
        m_Security->Release();
        m_Security = NULL;
    }

    if (m_Io != NULL)
    {
        m_Io->Release();
        m_Io = NULL;
    }

    if (m_Tracker != NULL)
    {
        m_Tracker->Release();
        m_Tracker = NULL;
    }

    m_TrackingConfigured = FALSE;

    VERIFY_INTERNAL(this,
                    "Platform must either be core platform or have a parent platform object.",
                    m_Parent != NULL || this == g_CorePlatform);

    if (m_Parent != NULL)
    {
        m_Parent->Release();
    }
    else
    {
        if (g_PreviousExceptionFilter != NULL)
        {
            SetUnhandledExceptionFilter(g_PreviousExceptionFilter);
            g_PreviousExceptionFilter = NULL;
        }

        g_CorePlatform = NULL;
    }

    VERIFY_EXTERNAL(this, WdfErrorClass_LostReference,
                    "Should not be deleting object that has non-zero reference count",
                    m_References == 0);
}

/* Hands out the one platform object of the process, creating it on first use */
HRESULT
PlatformCore::Create(
    _Out_ PlatformCore **Platform)
{
    PlatformCore *Created;
    HRESULT Result;

    if (g_CorePlatform != NULL)
    {
        g_CorePlatform->AddRef();
        *Platform = g_CorePlatform;
        return S_OK;
    }

    Created = new PlatformCore();
    if (Created == NULL)
        return E_OUTOFMEMORY;

    Result = Created->SetupInstance();
    if (FAILED(Result))
    {
        Created->Release();
        Created = NULL;
    }

    VERIFY_INTERNAL(Created, "s_CorePlatform has already been assigned", g_CorePlatform == NULL);
    g_CorePlatform = Created;

    if (FAILED(Result))
        return Result;

    *Platform = Created;
    return S_OK;
}

HRESULT
PlatformCore::SetupInstance(VOID)
{
    static const WCHAR LogRoot[] = L"%ProgramData%\\Microsoft\\WDF\\";
    DWORD Needed;
    DWORD Written;
    PWSTR Path;
    HRESULT Result;

    if (m_LogPath == NULL)
    {
        Needed = ExpandEnvironmentStringsW(LogRoot, NULL, 0);
        if (Needed == 0)
            return HresultFromLastError();

        Path = new WCHAR[Needed];
        if (Path == NULL)
            return E_OUTOFMEMORY;

        Written = ExpandEnvironmentStringsW(LogRoot, Path, Needed);
        if (Written == 0)
        {
            Result = HresultFromLastError();
            delete[] Path;
            return Result;
        }

        if (Written > Needed)
        {
            delete[] Path;
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        }

        m_LogPath = Path;
    }

    m_Io = new PlatformIo();
    if (m_Io == NULL)
        return E_OUTOFMEMORY;

    m_Tracker = new PlatformStackTracker(this);
    if (m_Tracker == NULL)
        return E_OUTOFMEMORY;

    Result = m_Tracker->Initialize();
    if (FAILED(Result))
    {
        m_Tracker->Release();
        m_Tracker = NULL;
        return Result;
    }

    m_Security = new PlatformSecurity();
    if (m_Security == NULL)
        return E_OUTOFMEMORY;

    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
PlatformCore::QueryInterface(
    _In_ REFIID Iid,
    _Out_ PVOID *Object)
{
    if (IsEqualIID(Iid, IID_IUMDFPlatform) ||
        IsEqualIID(Iid, IID_IUMDFPlatform2) ||
        IsEqualIID(Iid, IID_IUnknown))
    {
        AddRef();
        *Object = static_cast<IUMDFPlatform2 *>(this);
        return S_OK;
    }

    if (IsEqualIID(Iid, IID_IUMDFPlatformModule))
    {
        AddRef();
        *Object = static_cast<IUMDFPlatformModule *>(this);
        return S_OK;
    }

    *Object = NULL;
    return E_NOINTERFACE;
}

ULONG
STDMETHODCALLTYPE
PlatformCore::AddRef(VOID)
{
    return (ULONG)InterlockedIncrement(&m_References);
}

ULONG
STDMETHODCALLTYPE
PlatformCore::Release(VOID)
{
    LONG Count = InterlockedDecrement(&m_References);

    if (Count == 0)
        delete this;

    return (ULONG)Count;
}

HRESULT
STDMETHODCALLTYPE
PlatformCore::Initialize(
    _In_ WdfComponentType Component,
    _In_ PCWSTR RootDirectoryPath,
    _In_ BOOL AddContextToProcessThreads,
    _In_ BOOL CustomDriverHostPool,
    _In_opt_ PWDF_CUSTOMPOOL_OPTIONS Options,
    _In_opt_ PCWSTR Identifier,
    _In_opt_ PCWSTR GlobalTraceSessionName,
    _In_opt_ const GUID *HostLifetimeId)
{
    HRESULT Result;

    VERIFY_EXTERNAL(this, WdfErrorClass_BadArgument, "Process component out of range.",
                    Component >= WdfComponentInvalid && (ULONG)Component < WdfComponentMax);
    VERIFY_EXTERNAL(this, WdfErrorClass_BadArgument,
                    "Host process must provide LifetimeID when initializing platform.",
                    Component != WdfComponentHost || HostLifetimeId != NULL);

    m_Process.Component = Component;

    if (Options != NULL)
    {
        m_PoolOptions = new WDF_CUSTOMPOOL_OPTIONS;
        if (m_PoolOptions == NULL)
            return E_OUTOFMEMORY;

        *m_PoolOptions = *Options;
    }

    /* Only the host installs the platform's last chance exception filter */
    if (this == g_CorePlatform && Component == WdfComponentHost)
    {
        if (m_PoolOptions == NULL ||
            m_PoolOptions->UnhandledExceptionMode != WdfHostUnhandledExceptionModeDisabled)
        {
            g_PreviousExceptionFilter = SetUnhandledExceptionFilter(PlatformCore::UnhandledExceptionFilter);
        }
    }

    if (HostLifetimeId != NULL)
    {
        m_HasLifetimeId = TRUE;
        m_LifetimeId = *HostLifetimeId;
    }

    Result = BuildProcessStrings(Component, RootDirectoryPath, Identifier, GlobalTraceSessionName);
    if (SUCCEEDED(Result))
    {
        if (!g_SecureMode && AddContextToProcessThreads)
            g_AttachThreadContext = TRUE;

        m_CustomDriverHostPool = (CustomDriverHostPool != FALSE);
    }

    return Result;
}

HRESULT
PlatformCore::BuildProcessStrings(
    _In_ WdfComponentType Component,
    _In_ PCWSTR RootDirectoryPath,
    _In_opt_ PCWSTR Identifier,
    _In_opt_ PCWSTR GlobalTraceSessionName)
{
    PCWSTR Name = (Identifier != NULL) ? Identifier : g_ComponentNames[Component];
    RPC_WSTR LifetimeText = NULL;
    const GUID *Lifetime;
    PWSTR UniqueName = NULL;
    SIZE_T NameCch = 0;
    SIZE_T RootCch = 0;
    SIZE_T UniqueCch;
    PCWSTR Parts[4];
    RPC_STATUS RpcStatus;
    HRESULT Result;
    HRESULT LengthResult;

    VERIFY_EXTERNAL(this, WdfErrorClass_BadArgument, "Identifier string must not be NULL", Name != NULL);

    Result = StringCchLengthW(Name, STRSAFE_MAX_CCH, &NameCch);
    if (FAILED(Result))
        goto Exit;

    /* Room for "_", the process id and the terminator */
    UniqueCch = NameCch + 13;
    if (UniqueCch < NameCch)
    {
        Result = HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
        goto Exit;
    }

    UniqueName = new WCHAR[UniqueCch];
    if (UniqueName == NULL)
    {
        Result = E_OUTOFMEMORY;
        goto Exit;
    }

    Result = StringCchPrintfW(UniqueName, UniqueCch, L"%s_%d", Name, GetCurrentProcessId());
    if (FAILED(Result))
        goto Exit;

    Result = CopyString(GlobalTraceSessionName, &m_Process.GlobalTraceSessionName, NULL);
    if (FAILED(Result))
        goto Exit;

    m_Process.TraceEnabled = PlatformTraceSession::IsLoggingEnabled(WUDF_REGISTRY_ROOT);

    VERIFY_EXTERNAL(this, WdfErrorClass_BadArgument, "Root Directory may not be null",
                    RootDirectoryPath != NULL);

    LengthResult = StringCchLengthW(RootDirectoryPath, MAX_PATH, &RootCch);
    VERIFY_EXTERNAL(this, WdfErrorClass_BadArgument, "Root directory path is longer than MAX_PATH",
                    SUCCEEDED(LengthResult));
    VERIFY_EXTERNAL(this, WdfErrorClass_BadArgument, "Root directory path cannot be empty string",
                    RootCch != 0);
    VERIFY_EXTERNAL(this, WdfErrorClass_BadArgument, "Root directory path must end in \\",
                    RootCch != 0 && RootDirectoryPath[RootCch - 1] == L'\\');

    Result = CopyString(RootDirectoryPath, &m_Process.RootDirectoryPath, NULL);
    if (FAILED(Result))
        goto Exit;

    Parts[0] = m_Process.RootDirectoryPath;
    Parts[1] = L"WUDFTrace.etl";
    Result = JoinStrings(2, Parts, &m_Process.TraceFilePath, NULL);
    if (FAILED(Result))
        goto Exit;

    Parts[1] = UniqueName;
    Parts[2] = L".mdmp";
    Result = JoinStrings(3, Parts, &m_Process.FullDumpFileName, NULL);
    if (FAILED(Result))
        goto Exit;

    Parts[2] = L"Heap";
    Parts[3] = L".hdmp";
    Result = JoinStrings(4, Parts, &m_Process.HeapDumpFileName, NULL);
    if (FAILED(Result))
        goto Exit;

    /* The hardware id list is named after the host lifetime id when there is one */
    Lifetime = GetLifetimeId();
    if (Lifetime != NULL)
    {
        RpcStatus = UuidToStringW((UUID *)Lifetime, &LifetimeText);
        if (RpcStatus != RPC_S_OK)
        {
            Result = HresultFromWin32Code(RpcStatus);
            goto Exit;
        }
    }

    Parts[1] = (PCWSTR)LifetimeText;
    Parts[2] = L".txt";
    Result = JoinStrings(3, Parts, &m_Process.HardwareIdListFileName, NULL);
    if (FAILED(Result))
        goto Exit;

    Parts[1] = UniqueName;
    Parts[2] = L".config.evtx";
    Result = JoinStrings(3, Parts, &m_Process.ConfigLogName, NULL);

Exit:
    if (LifetimeText != NULL)
        RpcStringFreeW(&LifetimeText);

    delete[] UniqueName;
    return Result;
}

const GUID *
STDMETHODCALLTYPE
PlatformCore::GetLifetimeId(VOID)
{
    return m_HasLifetimeId ? &m_LifetimeId : NULL;
}

LARGE_INTEGER
STDMETHODCALLTYPE
PlatformCore::ConvertSecondsToTimerUnit(
    _In_ ULONG Seconds)
{
    LARGE_INTEGER DueTime;

    /* Negative means relative, in 100ns units */
    DueTime.QuadPart = -10000000LL * (LONGLONG)Seconds;
    return DueTime;
}

LONG
STDMETHODCALLTYPE
PlatformCore::ConvertSecondsToTimerPeriodUnit(
    _In_ ULONG Seconds)
{
    return (LONG)(Seconds * 1000);
}

PVOID
STDMETHODCALLTYPE
PlatformCore::AllocateMemory(
    _In_ POOL_TYPE PoolType,
    _In_ SIZE_T Size,
    _In_ ULONG Tag)
{
    UNREFERENCED_PARAMETER(PoolType);
    UNREFERENCED_PARAMETER(Tag);

    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

VOID
STDMETHODCALLTYPE
PlatformCore::FreeMemory(
    _In_ PVOID Memory)
{
    if (Memory != NULL)
        HeapFree(GetProcessHeap(), 0, Memory);
}

WDF_REGISTRY_READ_RESULT
PlatformCore::ReadDword(
    _In_ HKEY Key,
    _In_ PCWSTR ValueName,
    _Out_ PULONG Value)
{
    DWORD Type = 0;
    DWORD Size = 0;
    DWORD Data = 0;

    if (RegQueryValueExW(Key, ValueName, NULL, &Type, NULL, &Size) != ERROR_SUCCESS)
        return ValueNotPresent;

    if (Type != REG_DWORD)
        return ValueInvalid;

    Size = sizeof(Data);
    if (RegQueryValueExW(Key, ValueName, NULL, &Type, (LPBYTE)&Data, &Size) != ERROR_SUCCESS)
        return ValueNotPresent;

    *Value = Data;
    return ValuePresent;
}

WDF_REGISTRY_READ_RESULT
STDMETHODCALLTYPE
PlatformCore::ReadRegistryDword(
    _In_ HKEY Key,
    _In_ PCWSTR ValueName,
    _Out_ PULONG Value)
{
    return ReadDword(Key, ValueName, Value);
}

HRESULT
STDMETHODCALLTYPE
PlatformCore::WriteRegistryDword(
    _In_ HKEY Key,
    _In_ PCWSTR ValueName,
    _In_ ULONG Value)
{
    return HresultFromWin32Code(RegSetValueExW(Key, ValueName, 0, REG_DWORD, (const BYTE *)&Value, sizeof(Value)));
}

PCWSTR
STDMETHODCALLTYPE
PlatformCore::GetLogDirectory(VOID)
{
    return m_LogPath;
}

HRESULT
STDMETHODCALLTYPE
PlatformCore::GetPlatformIo(
    _Out_ IUMDFPlatformIo **Io)
{
    if (m_Io == NULL)
    {
        *Io = NULL;
        return E_POINTER;
    }

    m_Io->AddRef();
    *Io = m_Io;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
PlatformCore::GetPlatformSecurity(
    _Out_ IUMDFPlatformSecurity **Security)
{
    if (m_Security == NULL)
    {
        *Security = NULL;
        return E_POINTER;
    }

    m_Security->AddRef();
    *Security = m_Security;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
PlatformCore::CreateActivityTrace(
    _In_ PCWSTR SessionName,
    _In_ PCWSTR LogFilePrefix,
    _In_ BOOLEAN AppendTimeStamp,
    _Out_ IUMDFTraceSession **Session)
{
    PlatformTraceSession *Created;

    Created = new PlatformTraceSession(this, SessionName, LogFilePrefix, AppendTimeStamp);
    if (Created == NULL)
        return E_OUTOFMEMORY;

    *Session = Created;
    return S_OK;
}

BOOL
STDMETHODCALLTYPE
PlatformCore::IsRunningInSecureMode(VOID)
{
    return g_SecureMode;
}

BOOLEAN
STDMETHODCALLTYPE
PlatformCore::IsSecureProcess(VOID)
{
    return g_SecureMode;
}

ULONG
STDMETHODCALLTYPE
PlatformCore::GetTlsIndex(VOID)
{
    return g_ThreadDataIndex;
}

VOID
STDMETHODCALLTYPE
PlatformCore::SetDebugMode(
    _In_ BOOLEAN DebugMode)
{
    if (DebugMode)
        InterlockedIncrement(&m_DebugModeCount);
    else
        InterlockedDecrement(&m_DebugModeCount);
}

HRESULT
PlatformCore::CopyString(
    _In_opt_ PCWSTR Source,
    _Out_ PWSTR *Copy,
    _Out_opt_ SIZE_T *CopyCch)
{
    SIZE_T Length = 0;
    PWSTR Buffer = NULL;
    HRESULT Result;

    if (Source != NULL)
    {
        if (FAILED(StringCchLengthW(Source, STRSAFE_MAX_CCH, &Length)))
            return E_INVALIDARG;

        Buffer = new WCHAR[Length + 1];
        if (Buffer == NULL)
            return E_OUTOFMEMORY;

        Result = StringCchCopyW(Buffer, Length + 1, Source);
        if (FAILED(Result))
        {
            delete[] Buffer;
            return Result;
        }
    }

    *Copy = Buffer;
    if (CopyCch != NULL)
        *CopyCch = Length + 1;

    return S_OK;
}

/* NULL entries are skipped, the rest are appended in order */
HRESULT
PlatformCore::JoinStrings(
    _In_ SIZE_T Count,
    _In_reads_(Count) PCWSTR *Strings,
    _Out_ PWSTR *Result,
    _Out_opt_ SIZE_T *ResultCch)
{
    SIZE_T Total = 0;
    SIZE_T Length;
    SIZE_T Index;
    PWSTR Buffer;
    HRESULT Status = S_OK;

    for (Index = 0; Index < Count; Index++)
    {
        if (Strings[Index] == NULL)
            continue;

        if (FAILED(StringCchLengthW(Strings[Index], STRSAFE_MAX_CCH, &Length)))
            return E_INVALIDARG;

        Total += Length;
    }

    Buffer = new WCHAR[Total + 1];
    if (ResultCch != NULL)
        *ResultCch = Total + 1;

    if (Buffer == NULL)
        return E_OUTOFMEMORY;

    for (Index = 0; Index < Count; Index++)
    {
        if (Strings[Index] == NULL)
            continue;

        Status = StringCchCatW(Buffer, Total + 1, Strings[Index]);
        if (FAILED(Status))
        {
            delete[] Buffer;
            return Status;
        }
    }

    *Result = Buffer;
    return Status;
}

HRESULT
STDMETHODCALLTYPE
PlatformCore::DuplicateString(
    _In_ ULONG Tag,
    _In_ PCWSTR String,
    _Out_ PWSTR *Copy,
    _Out_opt_ SIZE_T *CopyCch)
{
    UNREFERENCED_PARAMETER(Tag);

    return CopyString(String, Copy, CopyCch);
}

HRESULT
STDMETHODCALLTYPE
PlatformCore::ConcatenateStrings(
    _In_ ULONG Tag,
    _In_ PCWSTR First,
    _In_ PCWSTR Second,
    _Out_ PWSTR *Result,
    _Out_opt_ SIZE_T *ResultCch)
{
    PCWSTR Parts[2] = { First, Second };

    UNREFERENCED_PARAMETER(Tag);

    return JoinStrings(RTL_NUMBER_OF(Parts), Parts, Result, ResultCch);
}

/* Accepts only full drive paths and returns the long, lower case form */
HRESULT
STDMETHODCALLTYPE
PlatformCore::CanonicalizePath(
    _In_ PCWSTR Path,
    _Out_ PWSTR *Canonical,
    _Out_opt_ SIZE_T *CanonicalCch)
{
    PWSTR FullPath = NULL;
    PWSTR LongPath = NULL;
    SIZE_T Length = 0;
    DWORD Needed;
    DWORD Written = 0;
    DWORD Index;
    HRESULT Result;

    Result = StringCchLengthW(Path, MAX_PATH, &Length);
    if (FAILED(Result))
        goto Exit;

    if (Length + 1 < 4 ||
        Path[Length - 1] == L'.' ||
        Path[Length - 1] == L' ' ||
        !iswalpha(Path[0]) ||
        Path[1] != L':' ||
        Path[2] != L'\\' ||
        wcscspn(Path + 2, L"<>:\"|") + 2 != Length)
    {
        Result = E_INVALIDARG;
        goto Exit;
    }

    Needed = GetFullPathNameW(Path, 0, NULL, NULL);
    if (Needed == 0)
    {
        Result = HresultFromLastError();
        goto Exit;
    }

    FullPath = new WCHAR[Needed + 1];
    if (FullPath == NULL)
    {
        Result = E_OUTOFMEMORY;
        goto Exit;
    }

    if (GetFullPathNameW(Path, Needed + 1, FullPath, NULL) == 0)
    {
        Result = HresultFromLastError();
        goto Exit;
    }

    Needed = GetLongPathNameW(FullPath, NULL, 0);
    if (Needed == 0)
    {
        Result = HresultFromLastError();
        goto Exit;
    }

    LongPath = new WCHAR[Needed + 1];
    if (LongPath == NULL)
    {
        Result = E_OUTOFMEMORY;
        goto Exit;
    }

    Written = GetLongPathNameW(FullPath, LongPath, Needed + 1);
    if (Written == 0)
    {
        Result = HresultFromLastError();
        goto Exit;
    }

    /* Same folding as the C runtime in the "C" locale: ASCII letters only */
    for (Index = 0; Index < Written; Index++)
    {
        if (LongPath[Index] >= L'A' && LongPath[Index] <= L'Z')
            LongPath[Index] += (L'a' - L'A');
    }

    Result = S_OK;

Exit:
    delete[] FullPath;

    if (FAILED(Result))
    {
        delete[] LongPath;
        return Result;
    }

    *Canonical = LongPath;
    if (CanonicalCch != NULL)
        *CanonicalCch = Written;

    return Result;
}

ULONG
STDMETHODCALLTYPE
PlatformCore::GetDeviceRegistryPropertyString(
    _In_ HANDLE DevInfoSet,
    _In_ PDO_DEVINFO_DATA DevInfoData,
    _In_ ULONG Property,
    _Out_ PWSTR *Value,
    _Out_opt_ PULONG ValueCch)
{
    SP_DEVINFO_DATA Device;
    PBYTE Buffer = NULL;
    DWORD Type = 0;
    DWORD Size = 0;
    ULONG Error;

    ToSetupDeviceData(DevInfoData, &Device);

    /* The size query has to fail for want of a buffer */
    if (SetupDiGetDeviceRegistryPropertyW(DevInfoSet, &Device, Property, &Type, NULL, 0, &Size))
    {
        Error = ERROR_GEN_FAILURE;
        goto Fail;
    }

    Error = GetLastError();
    if (Error != ERROR_INSUFFICIENT_BUFFER)
        goto Fail;

    if (Type != REG_SZ && Type != REG_EXPAND_SZ && Type != REG_MULTI_SZ)
    {
        Error = ERROR_INVALID_DATATYPE;
        goto Fail;
    }

    /* Extra room so the string is always terminated */
    if (Size + 4 < Size)
    {
        Error = ERROR_ARITHMETIC_OVERFLOW;
        goto Fail;
    }

    Size += 4;
    Buffer = new BYTE[Size];
    if (Buffer == NULL)
    {
        Error = ERROR_NOT_ENOUGH_MEMORY;
        goto Fail;
    }

    if (!SetupDiGetDeviceRegistryPropertyW(DevInfoSet, &Device, Property, NULL, Buffer, Size, &Size))
    {
        Error = GetLastError();
        if (Error != ERROR_SUCCESS)
            goto Fail;
    }

    *Value = (PWSTR)Buffer;
    if (ValueCch != NULL)
        *ValueCch = Size / sizeof(WCHAR);

    return ERROR_SUCCESS;

Fail:
    delete[] Buffer;
    *Value = NULL;
    if (ValueCch != NULL)
        *ValueCch = 0;

    return Error;
}

BOOL
STDMETHODCALLTYPE
PlatformCore::QueryExtRdpData(
    _In_ HANDLE DevInfoSet,
    _In_ PDO_DEVINFO_DATA DevInfoData,
    _Out_ PFX_EXT_RDP_DATA Data)
{
    SP_DEVINFO_DATA Device;
    DEVPROPTYPE Type = 0;
    DWORD Required = 0;
    LUID TerminalLuid = { 0, 0 };
    ULONG SessionId = 0;
    GUID ActivityId;

    RtlZeroMemory(Data, sizeof(*Data));
    RtlZeroMemory(&ActivityId, sizeof(ActivityId));
    ToSetupDeviceData(DevInfoData, &Device);

    if (!SetupDiGetDevicePropertyW(DevInfoSet, &Device, &WudfRdpTerminalLuidKey, &Type,
                                   (PBYTE)&TerminalLuid, sizeof(TerminalLuid), &Required, 0))
    {
        return FALSE;
    }

    if (TerminalLuid.LowPart == 0 && TerminalLuid.HighPart == 0)
        return FALSE;

    if (!SetupDiGetDevicePropertyW(DevInfoSet, &Device, &WudfRdpSessionIdKey, &Type,
                                   (PBYTE)&SessionId, sizeof(SessionId), &Required, 0) ||
        !SetupDiGetDevicePropertyW(DevInfoSet, &Device, &WudfRdpActivityIdKey, &Type,
                                   (PBYTE)&ActivityId, sizeof(ActivityId), &Required, 0))
    {
        return FALSE;
    }

    Data->ActivityId = ActivityId;
    Data->TerminalLuid = TerminalLuid;
    Data->SessionId = SessionId;
    return TRUE;
}

/* The first device with a terminal LUID wins until the data is cleared with NULL */
VOID
STDMETHODCALLTYPE
PlatformCore::StoreExtRdpData(
    _In_ PFX_EXT_RDP_DATA Data)
{
    if (Data == NULL)
    {
        RtlZeroMemory(&g_RdpData, sizeof(g_RdpData));
        return;
    }

    if (g_RdpData.TerminalLuid.LowPart != 0 || g_RdpData.TerminalLuid.HighPart != 0)
        return;

    if (Data->TerminalLuid.LowPart == 0 && Data->TerminalLuid.HighPart == 0)
        return;

    g_RdpData = *Data;
}

VOID
STDMETHODCALLTYPE
PlatformCore::SetVerifierErrorCode(
    _In_ ULONG Code)
{
    g_VerifierData.ErrorCode = Code;
}

VOID
STDMETHODCALLTYPE
PlatformCore::SetVerifierBugCheckParameters(
    _In_ ULONG Code,
    _In_ ULONG64 Parameter1,
    _In_ ULONG64 Parameter2,
    _In_ ULONG64 Parameter3,
    _In_ ULONG64 Parameter4)
{
    g_VerifierData.BugCheckCode = Code;
    g_VerifierData.Parameter1 = Parameter1;
    g_VerifierData.Parameter2 = Parameter2;
    g_VerifierData.Parameter3 = Parameter3;
    g_VerifierData.Parameter4 = Parameter4;
}

VOID
STDMETHODCALLTYPE
PlatformCore::SetCrashReportHardwareId(
    _In_ PCWSTR HardwareId)
{
    PHARDWARE_ID_ENTRY Entry;
    SIZE_T Length;

    if (HardwareId == NULL)
        return;

    if (FAILED(StringCchLengthW(HardwareId, STRSAFE_MAX_CCH, &Length)))
        return;

    Entry = new HARDWARE_ID_ENTRY;
    if (Entry == NULL)
        return;

    Entry->HardwareId = new WCHAR[Length + 1];
    if (Entry->HardwareId == NULL ||
        FAILED(StringCchCopyW(Entry->HardwareId, Length + 1, HardwareId)))
    {
        delete[] Entry->HardwareId;
        delete Entry;
        return;
    }

    InsertHeadList(&m_HardwareIds, &Entry->Links);
}

VOID
STDMETHODCALLTYPE
PlatformCore::RemoveCrashReportHardwareId(
    _In_ PCWSTR HardwareId)
{
    PLIST_ENTRY Link;
    PHARDWARE_ID_ENTRY Entry;

    for (Link = m_HardwareIds.Flink; Link != &m_HardwareIds; Link = Link->Flink)
    {
        Entry = CONTAINING_RECORD(Link, HARDWARE_ID_ENTRY, Links);
        if (lstrcmpW(Entry->HardwareId, HardwareId) != 0)
            continue;

        RemoveEntryList(Link);
        delete[] Entry->HardwareId;
        delete Entry;
        return;
    }
}

HRESULT
PlatformCore::DumpHardwareIdList(
    _In_ PCWSTR FileName)
{
    static const WCHAR ByteOrderMark = 0xFEFF;
    WCHAR Line[203];
    PHARDWARE_ID_ENTRY Entry;
    PLIST_ENTRY Link;
    SIZE_T Length;
    DWORD Written = 0;
    DWORD Error;
    HANDLE File;
    HRESULT Result = S_OK;

    File = CreateFileW(FileName, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
    {
        Error = GetLastError();
        UmdfDbgPrint("UMDF: Create hardware id file %S failed with error %d\n", FileName, Error);
        return HresultFromWin32Code(Error);
    }

    if (!WriteFile(File, &ByteOrderMark, sizeof(ByteOrderMark), &Written, NULL))
    {
        Result = HresultFromLastError();
    }
    else
    {
        for (Link = m_HardwareIds.Flink; Link != &m_HardwareIds; Link = Link->Flink)
        {
            Entry = CONTAINING_RECORD(Link, HARDWARE_ID_ENTRY, Links);

            Result = StringCchPrintfW(Line, RTL_NUMBER_OF(Line), L"%s\r\n", Entry->HardwareId);
            if (FAILED(Result))
                break;

            Length = 0;
            Result = StringCchLengthW(Line, RTL_NUMBER_OF(Line), &Length);
            if (FAILED(Result))
                break;

            if (!WriteFile(File, Line, (DWORD)(Length * sizeof(WCHAR)), &Written, NULL))
            {
                Result = HresultFromLastError();
                break;
            }
        }
    }

    CloseHandle(File);

    if (FAILED(Result))
        DeleteFileW(FileName);

    return Result;
}

/* Logs the problem; the report itself would go to Windows Error Reporting */
BOOL
PlatformCore::ReportHostProblemCommon(
    _In_ HANDLE Process,
    _In_ PWUDF_PROBLEM Problem,
    _In_ BOOLEAN HostInDebugMode,
    _In_opt_ PCWSTR RootLogDirectory,
    _In_opt_ PCWSTR LogName)
{
    PCWSTR Parts[3];
    PWSTR ConfigLog = NULL;

    UmdfDbgPrint("\n**** WUDF Host Problem %S (%d) detected in host %#x by %S - exit code %d\n\n",
                 ProblemName(Problem->ProblemCode),
                 Problem->ProblemCode,
                 GetProcessId(Process),
                 ComponentName(Problem->Detector),
                 Problem->ExitCode);

    FlushAllTraceSessions();

    if (!HostInDebugMode && !g_SecureMode && PlatformTestingWerReportIsEnabled())
    {
        Parts[0] = RootLogDirectory;
        Parts[1] = LogName;
        Parts[2] = L".config.evtx";

        if (SUCCEEDED(JoinStrings(RTL_NUMBER_OF(Parts), Parts, &ConfigLog, NULL)))
            delete[] ConfigLog;
    }

    return Problem->ExitCode == WdfHostExit_StillActive;
}

BOOL
STDMETHODCALLTYPE
PlatformCore::ReportHostProblem(
    _In_ HANDLE Process,
    _In_ PWUDF_PROBLEM Problem,
    _In_ BOOLEAN HostInDebugMode,
    _In_opt_ PCWSTR RootLogDirectory,
    _In_opt_ PCWSTR InstanceId,
    _In_opt_ const GUID *HostLifetimeId,
    _In_ WDF_HOST_DUMP_MODE DumpMode,
    _In_opt_ PCWSTR HardwareId)
{
    UNREFERENCED_PARAMETER(HostLifetimeId);
    UNREFERENCED_PARAMETER(DumpMode);
    UNREFERENCED_PARAMETER(HardwareId);

    return ReportHostProblemCommon(Process, Problem, HostInDebugMode, RootLogDirectory, InstanceId);
}

BOOL
STDMETHODCALLTYPE
PlatformCore::ReportHostProblem2(
    _In_ HANDLE Process,
    _In_ PWUDF_PROBLEM Problem,
    _In_ BOOLEAN HostInDebugMode,
    _In_opt_ PCWSTR RootLogDirectory,
    _In_opt_ PCWSTR LogFileName,
    _In_ WDF_HOST_DUMP_MODE DumpMode,
    _In_opt_ PCWSTR ModuleName,
    _In_opt_ PCWSTR HardwareId)
{
    UNREFERENCED_PARAMETER(DumpMode);
    UNREFERENCED_PARAMETER(ModuleName);
    UNREFERENCED_PARAMETER(HardwareId);

    return ReportHostProblemCommon(Process, Problem, HostInDebugMode, RootLogDirectory, LogFileName);
}

HRESULT
STDMETHODCALLTYPE
PlatformCore::ConfigureObjectTracking(
    _In_ PWUDF_OBJECT_TRACKING_SETTINGS Settings)
{
    VERIFY_EXTERNAL(this, WdfErrorClass_BadState,
                    "Host should not configure object tracking settings more than once.",
                    !m_TrackingConfigured);

    m_TrackingConfigured = TRUE;
    m_Tracking = *Settings;

    return m_Tracker->Configure(m_Tracking.TrackRefCounts);
}

VOID
STDMETHODCALLTYPE
PlatformCore::GetObjectTrackingSettings(
    _Out_ PWUDF_OBJECT_TRACKING_SETTINGS Settings)
{
    *Settings = m_Tracking;
}

IUMDFStackTracker *
STDMETHODCALLTYPE
PlatformCore::GetStackTracker(VOID)
{
    m_Tracker->AddRef();
    return m_Tracker;
}

VOID
PlatformCore::FlushAllTraceSessions(VOID)
{
    if (m_Process.GlobalTraceSessionName != NULL)
        PlatformTraceSession::FlushByName(m_Process.GlobalTraceSessionName);
}
