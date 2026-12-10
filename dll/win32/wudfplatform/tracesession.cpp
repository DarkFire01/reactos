/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ETW sessions behind IUMDFTraceSession
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "platformp.h"

#ifndef EVENT_TRACE_KD_FILTER_MODE
#define EVENT_TRACE_KD_FILTER_MODE 0x00080000
#endif

/* Properties with room for the session and log file names right behind them */
typedef struct _TRACE_PROPERTIES_BLOCK
{
    EVENT_TRACE_PROPERTIES Properties;
    WCHAR SessionName[32];
    WCHAR LogFileName[MAX_PATH];
} TRACE_PROPERTIES_BLOCK, *PTRACE_PROPERTIES_BLOCK;

static
VOID
ResetProperties(
    _Out_ PTRACE_PROPERTIES_BLOCK Block)
{
    RtlZeroMemory(Block, sizeof(*Block));
    Block->Properties.Wnode.BufferSize = sizeof(*Block);
    Block->Properties.Wnode.Flags |= WNODE_FLAG_TRACED_GUID;
    Block->Properties.LoggerNameOffset = FIELD_OFFSET(TRACE_PROPERTIES_BLOCK, SessionName);
    Block->Properties.LogFileNameOffset = FIELD_OFFSET(TRACE_PROPERTIES_BLOCK, LogFileName);
}

/* "<dir>\<prefix>" with an optional ".yymmdd_hhmmss" stamp */
static
HRESULT
FormatLogFileName(
    _In_ PCWSTR Directory,
    _In_ PCWSTR Prefix,
    _In_opt_ const SYSTEMTIME *Stamp,
    _Out_writes_(MAX_PATH) PWSTR Buffer)
{
    SIZE_T DirectoryCch = 0;
    SIZE_T PrefixCch = 0;
    HRESULT Result;

    Result = StringCchLengthW(Directory, STRSAFE_MAX_CCH, &DirectoryCch);
    if (FAILED(Result))
        return Result;

    Result = StringCchLengthW(Prefix, STRSAFE_MAX_CCH, &PrefixCch);
    if (FAILED(Result))
        return Result;

    if (DirectoryCch + PrefixCch + ((Stamp != NULL) ? 16 : 2) > MAX_PATH)
        return E_INVALIDARG;

    if (Stamp == NULL)
        return StringCchPrintfW(Buffer, MAX_PATH, L"%s\\%s", Directory, Prefix);

    return StringCchPrintfW(Buffer, MAX_PATH, L"%s\\%s.%02d%02d%02d_%02d%02d%02d",
                            Directory, Prefix,
                            Stamp->wYear % 100, Stamp->wMonth, Stamp->wDay,
                            Stamp->wHour, Stamp->wMinute, Stamp->wSecond);
}

PlatformTraceSession::PlatformTraceSession(
    _In_ PlatformCore *Owner,
    _In_ PCWSTR SessionName,
    _In_ PCWSTR FilePrefix,
    _In_ BOOLEAN AppendTimeStamp) :
    PlatformObject<IUMDFTraceSession>(Owner),
    m_Handle(0),
    m_State(TraceSessionStopped),
    m_LogEnabled(TRUE),
    m_LogToKd(FALSE),
    m_FlushPeriod(0),
    m_LogLevel(3),
    m_LogFlags(0xFFFFFF),
    m_ProviderCount(0),
    m_Providers(NULL)
{
    SYSTEMTIME Now;
    HRESULT Result;

    RtlZeroMemory(m_SessionName, sizeof(m_SessionName));
    RtlZeroMemory(m_FileName, sizeof(m_FileName));
    RtlZeroMemory(&Now, sizeof(Now));

    m_Settings.StartNewTraceSession = TRUE;
    m_Settings.PrivateTrace = TRUE;
    m_Settings.TruncateExistingLog = FALSE;
    m_Settings.MaximumLogFileMb = 1;

    Result = StringCchCopyW(m_SessionName, RTL_NUMBER_OF(m_SessionName), SessionName);
    VERIFY_EXTERNAL(m_Owner, WdfErrorClass_BadArgument, "Caller provided too long SessionName",
                    SUCCEEDED(Result));

    if (AppendTimeStamp)
        GetLocalTime(&Now);

    Result = FormatLogFileName(Owner->m_Process.RootDirectoryPath, FilePrefix,
                               AppendTimeStamp ? &Now : NULL, m_FileName);
    VERIFY_EXTERNAL(m_Owner, WdfErrorClass_BadArgument, "Caller provided too long TraceDirectory or prefix",
                    SUCCEEDED(Result));
}

PlatformTraceSession::~PlatformTraceSession()
{
    Stop();

    delete[] m_Providers;
    m_Providers = NULL;
}

BOOLEAN
PlatformTraceSession::IsLoggingEnabled(
    _In_ PCWSTR RegistryPath)
{
    HKEY Key = NULL;
    ULONG LogEnable = 0;
    ULONG LogKd = 0;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, RegistryPath, 0, KEY_READ, &Key) != ERROR_SUCCESS)
        return FALSE;

    PlatformCore::ReadDword(Key, L"LogEnable", &LogEnable);
    PlatformCore::ReadDword(Key, L"Logkd", &LogKd);
    RegCloseKey(Key);

    return (LogEnable != 0 || LogKd != 0);
}

VOID
PlatformTraceSession::FlushByName(
    _In_ PCWSTR SessionName)
{
    TRACE_PROPERTIES_BLOCK Block;

    ResetProperties(&Block);
    ControlTraceW(0, SessionName, &Block.Properties, EVENT_TRACE_CONTROL_FLUSH);
}

HRESULT
STDMETHODCALLTYPE
PlatformTraceSession::QueryInterface(
    _In_ REFIID Iid,
    _Out_ PVOID *Object)
{
    return QueryOwn(Iid, IID_IUMDFTraceSession, Object);
}

/* Registry values override the caller's levels and flags for every provider */
HRESULT
PlatformTraceSession::ReadRegistrySettings(
    _In_ PCWSTR RegistryPath)
{
    HKEY Key = NULL;
    ULONG Value = 0;
    ULONG Level = 0;
    ULONG Flags = 0;
    BOOLEAN HaveLevel = FALSE;
    BOOLEAN HaveFlags = FALSE;
    ULONG Index;
    LONG Error;

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, RegistryPath, 0, KEY_READ, &Key);
    if (Error != ERROR_SUCCESS)
        return HresultFromWin32Code(Error);

    if (PlatformCore::ReadDword(Key, L"LogEnable", &Value) == ValuePresent)
        m_LogEnabled = (Value != 0);

    if (m_Owner->IsKernelDebuggerPresent())
        m_LogEnabled = TRUE;

    if (PlatformCore::ReadDword(Key, L"Logkd", &Value) == ValuePresent)
        m_LogToKd = (Value != 0);

    if (m_LogToKd)
        m_LogEnabled = TRUE;

    if (m_LogEnabled)
    {
        if (PlatformCore::ReadDword(Key, L"LogStartNewSession", &Value) == ValuePresent)
            m_Settings.StartNewTraceSession = (Value != 0);

        if (PlatformCore::ReadDword(Key, L"LogFlushPeriodSeconds", &Value) == ValuePresent)
            m_FlushPeriod = Value;

        if (PlatformCore::ReadDword(Key, L"LogLevel", &Level) == ValuePresent && Level <= 0xFF)
        {
            m_LogLevel = Level;
            HaveLevel = TRUE;
        }

        if (PlatformCore::ReadDword(Key, L"LogFlags", &Flags) == ValuePresent)
        {
            m_LogFlags = Flags;
            HaveFlags = TRUE;
        }

        for (Index = 0; Index < m_ProviderCount; Index++)
        {
            if (HaveFlags)
                m_Providers[Index].Flags = Flags;

            if (HaveLevel)
                m_Providers[Index].Level = Level;
        }
    }

    RegCloseKey(Key);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
PlatformTraceSession::ConfigureSession(
    _In_ PWUDF_TRACE_SESSION_SETTINGS Settings,
    _In_opt_ PCWSTR RegistryPath,
    _In_ ULONG ProviderCount,
    _In_ const WUDF_TRACE_PROVIDER *Providers)
{
    PWUDF_TRACE_PROVIDER Copy;

    VERIFY_EXTERNAL(m_Owner, WdfErrorClass_BadArgument,
                    "Cannot configure running trace session.  Use Enable/DisableGuid methods instead.",
                    m_State == TraceSessionStopped);

    if (m_State != TraceSessionStopped)
        return E_FAIL;

    m_Settings = *Settings;

    if (ProviderCount != 0)
    {
        Copy = new WUDF_TRACE_PROVIDER[ProviderCount];
        if (Copy == NULL)
            return E_OUTOFMEMORY;

        RtlCopyMemory(Copy, Providers, ProviderCount * sizeof(*Copy));
        m_ProviderCount = ProviderCount;
        m_Providers = Copy;
    }

    if (RegistryPath == NULL)
        return S_OK;

    return ReadRegistrySettings(RegistryPath);
}

VOID
STDMETHODCALLTYPE
PlatformTraceSession::GetSettings(
    _Out_ PWUDF_TRACE_SESSION_SETTINGS Settings)
{
    *Settings = m_Settings;
}

HRESULT
STDMETHODCALLTYPE
PlatformTraceSession::EnableGuid(
    _In_ ULONG Flags,
    _In_ ULONG Level,
    _In_ GUID Guid)
{
    if (m_Handle == 0)
        return S_OK;

    return HresultFromWin32Code(EnableTrace(TRUE, Flags, Level, &Guid, m_Handle));
}

HRESULT
STDMETHODCALLTYPE
PlatformTraceSession::DisableGuid(
    _In_ GUID Guid)
{
    if (m_Handle == 0)
        return S_OK;

    return HresultFromWin32Code(EnableTrace(FALSE, 0, 0, &Guid, m_Handle));
}

/* Starts our own session, or adopts one that is already running under the same name */
HRESULT
STDMETHODCALLTYPE
PlatformTraceSession::Start(VOID)
{
    TRACE_PROPERTIES_BLOCK Block;
    SYSTEM_INFO System;
    ULONG Error;
    ULONG Index;

    VERIFY_EXTERNAL(m_Owner, WdfErrorClass_BadArgument, "Cannot start an already started session.",
                    m_State == TraceSessionStopped);

    if (m_State != TraceSessionStopped)
        return S_OK;

    if (!m_LogEnabled)
    {
        m_State = TraceSessionDisabled;
        return S_OK;
    }

    ResetProperties(&Block);
    Error = ControlTraceW(0, m_SessionName, &Block.Properties, EVENT_TRACE_CONTROL_QUERY);
    if (Error == ERROR_SUCCESS)
    {
        if (m_Settings.StartNewTraceSession != TRUE)
        {
            m_State = TraceSessionForeign;
            return S_OK;
        }

        ResetProperties(&Block);
        Error = ControlTraceW(0, m_SessionName, &Block.Properties, EVENT_TRACE_CONTROL_STOP);
        if (Error != ERROR_SUCCESS)
            return HresultFromWin32Code(Error);
    }

    ResetProperties(&Block);
    Block.Properties.LogFileMode = EVENT_TRACE_USE_GLOBAL_SEQUENCE | EVENT_TRACE_FILE_MODE_CIRCULAR;
    Block.Properties.MaximumFileSize = 1;
    Block.Properties.BufferSize = 4;

    /* Verbose levels get bigger buffers, and more of them on small machines */
    if (m_LogLevel >= 5)
    {
        Block.Properties.BufferSize = 64;
        RtlZeroMemory(&System, sizeof(System));
        GetSystemInfo(&System);
        if (System.dwNumberOfProcessors < 8)
            Block.Properties.MinimumBuffers = 16;
    }

    if (m_Settings.PrivateTrace)
    {
        Block.Properties.LogFileMode |= EVENT_TRACE_PRIVATE_LOGGER_MODE;

        /* A private logger is keyed by its first provider */
        if (m_ProviderCount == 0)
            return S_OK;

        Block.Properties.Wnode.Guid = m_Providers[0].TraceGuid;
    }

    if (m_LogToKd)
    {
        Block.Properties.BufferSize = 3;
        Block.Properties.LogFileMode |= EVENT_TRACE_KD_FILTER_MODE;
    }

    Block.Properties.FlushTimer = m_FlushPeriod;
    StringCchCopyW(Block.SessionName, RTL_NUMBER_OF(Block.SessionName), m_SessionName);
    StringCchCopyW(Block.LogFileName, RTL_NUMBER_OF(Block.LogFileName), m_FileName);

    Error = StartTraceW(&m_Handle, m_SessionName, &Block.Properties);
    if (Error != ERROR_SUCCESS)
        return HresultFromWin32Code(Error);

    m_State = TraceSessionOwned;

    for (Index = 0; Index < m_ProviderCount; Index++)
        EnableGuid(m_Providers[Index].Flags, m_Providers[Index].Level, m_Providers[Index].TraceGuid);

    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
PlatformTraceSession::Flush(VOID)
{
    TRACE_PROPERTIES_BLOCK Block;

    ResetProperties(&Block);

    switch (m_State)
    {
        case TraceSessionOwned:
            return HresultFromWin32Code(ControlTraceW(m_Handle, NULL, &Block.Properties,
                                                      EVENT_TRACE_CONTROL_FLUSH));

        case TraceSessionForeign:
            return HresultFromWin32Code(ControlTraceW(0, m_SessionName, &Block.Properties,
                                                      EVENT_TRACE_CONTROL_FLUSH));

        default:
            return S_OK;
    }
}

VOID
STDMETHODCALLTYPE
PlatformTraceSession::Stop(VOID)
{
    TRACE_PROPERTIES_BLOCK Block;

    if (m_State == TraceSessionDisabled)
        return;

    if (m_State != TraceSessionOwned)
    {
        VERIFY_EXTERNAL(m_Owner, WdfErrorClass_BadArgument,
                        "Handle for a stopped or external trace session should be null",
                        m_Handle == 0);
        return;
    }

    ResetProperties(&Block);
    VERIFY_INTERNAL(m_Owner, "Handle for a trace session we started shouldn't be null", m_Handle != 0);

    if (m_Settings.PrivateTrace)
        Block.Properties.Wnode.Guid = m_Providers[0].TraceGuid;

    ControlTraceW(m_Handle, NULL, &Block.Properties, EVENT_TRACE_CONTROL_STOP);
    m_Handle = 0;
    m_State = TraceSessionStopped;
}
