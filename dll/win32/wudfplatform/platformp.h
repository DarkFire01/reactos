/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Private declarations for WUDFPlatform.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <winreg.h>
#include <winsvc.h>
#include <objbase.h>
#include <rpc.h>
#include <winver.h>
#include <setupapi.h>
#include <devpropdef.h>
#include <wmistr.h>
#include <evntrace.h>
#include <dbghelp.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>

#define NTOS_MODE_USER
#include <ndk/exfuncs.h>
#include <ndk/iofuncs.h>
#include <ndk/kefuncs.h>
#include <ndk/ldrfuncs.h>
extern "C"
{
#include <ndk/lpcfuncs.h>
}
#include <ndk/obfuncs.h>
#include <ndk/psfuncs.h>
#include <ndk/rtlfuncs.h>
#include <ndk/setypes.h>

#include <strsafe.h>

#include <wdfplatform.h>
#include <wudflpc.h>

#ifndef FILE_VER_GET_LOCALISED
#define FILE_VER_GET_LOCALISED 0x01
#endif

extern "C"
{
BOOL
WINAPI
GetFileVersionInfoExW(
    _In_ DWORD Flags,
    _In_ LPCWSTR FileName,
    _Reserved_ DWORD Handle,
    _In_ DWORD Length,
    _Out_writes_bytes_(Length) LPVOID Data);

NTSYSAPI
ULONG
NTAPI
vDbgPrintEx(
    _In_ ULONG ComponentId,
    _In_ ULONG Level,
    _In_z_ PCCH Format,
    _In_ va_list Arguments);

NTSYSCALLAPI
NTSTATUS
NTAPI
NtCancelSynchronousIoFile(
    _In_ HANDLE ThreadHandle,
    _In_opt_ PIO_STATUS_BLOCK IoRequestToCancel,
    _Out_ PIO_STATUS_BLOCK IoStatusBlock);

NTSYSAPI
NTSTATUS
NTAPI
RtlCreateServiceSid(
    _In_ PUNICODE_STRING ServiceName,
    _Out_writes_bytes_opt_(*ServiceSidLength) PSID ServiceSid,
    _Inout_ PULONG ServiceSidLength);
}

/* Debug print component the platform logs under */
#define WUDF_DPFLTR_ID 0x65

/* View flags the NDK does not carry yet */
#ifndef ALPC_VIEWFLG_UNMAP_EXISTING
#define ALPC_VIEWFLG_UNMAP_EXISTING 0x10000
#endif
#ifndef ALPC_VIEWFLG_AUTO_RELEASE
#define ALPC_VIEWFLG_AUTO_RELEASE 0x20000
#endif

#define WUDF_REGISTRY_ROOT L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\WUDF"
#define WUDF_TESTING_EVENT_NAME L"Global\\UMDF-testing-92c4b11a-9712-4668-8a7f-e8b1e9979719"

/* Bit 0x80000000 of the process parameter flags marks a secure (IUM) process */
#define WUDF_SECURE_PROCESS_FLAG 0x80000000

#define PLAT_WIDEN2(x) L##x
#define PLAT_WIDEN(x) PLAT_WIDEN2(x)
#define PLAT_FILE PLAT_WIDEN(__FILE__)

class PlatformCore;

/* Raises a platform verifier stop through IUMDFPlatform2 when Test is false */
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
    _In_ BOOLEAN Test);

/* Internal stop through the library's core platform when Test is false */
VOID
PlatformVerifyStatic(
    _In_ PCWSTR File,
    _In_ ULONG Line,
    _In_ PCSTR Function,
    _In_ PCSTR Message,
    _In_ BOOLEAN Test);

#define VERIFY_EXTERNAL(Platform, Class, Message, Test) \
    PlatformVerify((Platform), PLAT_FILE, __LINE__, __FUNCTION__, \
                   WdfExternalError, (Class), __LINE__, (Message), (BOOLEAN)!!(Test))

#define VERIFY_INTERNAL(Platform, Message, Test) \
    PlatformVerify((Platform), PLAT_FILE, __LINE__, __FUNCTION__, \
                   WdfInternalError, WdfErrorClass_Undefined, 0, (Message), (BOOLEAN)!!(Test))

#define VERIFY_STATIC(Message, Test) \
    PlatformVerifyStatic(PLAT_FILE, __LINE__, __FUNCTION__, (Message), (BOOLEAN)!!(Test))

ULONG
__cdecl
UmdfDbgPrint(
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...);

inline
HRESULT
HresultFromLastError(VOID)
{
    DWORD Error = GetLastError();

    return (Error > 0) ? HRESULT_FROM_WIN32(Error) : (HRESULT)Error;
}

inline
HRESULT
HresultFromWin32Code(
    _In_ LONG Error)
{
    return (Error > 0) ? HRESULT_FROM_WIN32(Error) : (HRESULT)Error;
}

/* Library globals set up by InitializePlatformLibrary */
extern IUMDFPlatform *g_LibraryPlatform;
extern IUMDFPlatformSecurity *g_LibrarySecurity;

/* Process wide platform state */
extern PlatformCore *g_CorePlatform;
extern HANDLE g_DriverStopLock;
extern DWORD g_ThreadDataIndex;
extern HMODULE g_PlatformModule;
extern BOOLEAN g_SecureMode;
extern BOOLEAN g_AttachThreadContext;
extern LPTOP_LEVEL_EXCEPTION_FILTER g_PreviousExceptionFilter;
extern USHORT g_MiniDumpType;
extern BOOLEAN g_PauseWatsonReportAllowed;

extern const PCWSTR g_ComponentNames[WdfComponentMax];
extern const PCWSTR g_ErrorTypeNames[WdfDriverStopTypeMax];

PCWSTR
ComponentName(
    _In_ WdfComponentType Component);

PCWSTR
ProblemName(
    _In_ WudfProblem Problem);

/* Testing hooks, kept encoded like the rest of the process pointers */
typedef BOOL (NTAPI *PFN_WUDF_PRE_DRIVER_STOP)(VOID);
typedef BOOL (WINAPI *PFN_WUDF_TERMINATE_PROCESS)(HANDLE Process, UINT ExitCode);
typedef BOOL (NTAPI *PFN_WUDF_DEBUGGER_CHECK)(VOID);
typedef VOID (NTAPI *PFN_WUDF_BREAKPOINT)(VOID);

BOOLEAN
PlatformTestingWerReportIsEnabled(VOID);

BOOL
PlatformCallPreDriverStop(VOID);

VOID
PlatformTerminate(
    _In_ WDF_HOST_EXIT_CODE ExitCode);

BOOLEAN
PlatformStopBreakpoint(VOID);

VOID
PlatformStopTail(
    _In_ WDF_HOST_EXIT_CODE ExitCode);

BOOL
NTAPI
WudfIsKdIgnoringUmExceptions(VOID);

extern "C"
{
BOOL NTAPI WudfIsUserDebuggerPresent(VOID);
BOOL NTAPI WudfIsKernelDebuggerPresent(VOID);
BOOL NTAPI WudfIsAnyDebuggerPresent(VOID);
VOID NTAPI WudfDebugBreakPoint(_In_ WudfBreakPointType Type);
VOID NTAPI WudfWaitForDebugger(_In_ ULONG TimeoutSeconds, _In_ WudfDebuggerType Type);
}

/* Shared reference counting for the platform helper objects */
template <typename Interface>
class PlatformObject : public Interface
{
public:
    ULONG
    STDMETHODCALLTYPE
    AddRef(VOID) override
    {
        return (ULONG)InterlockedIncrement(&m_References);
    }

    ULONG
    STDMETHODCALLTYPE
    Release(VOID) override
    {
        LONG Count = InterlockedDecrement(&m_References);

        if (Count == 0)
            delete this;

        return (ULONG)Count;
    }

protected:
    explicit PlatformObject(
        _In_opt_ PlatformCore *Owner) :
        m_References(1),
        m_Owner(Owner)
    {
    }

    virtual ~PlatformObject();

    /* Own interface or IUnknown hand back this with a reference */
    HRESULT
    QueryOwn(
        _In_ REFIID Requested,
        _In_ REFIID Own,
        _Out_ PVOID *Object)
    {
        if (IsEqualIID(Requested, Own) || IsEqualIID(Requested, IID_IUnknown))
        {
            AddRef();
            *Object = this;
            return S_OK;
        }

        *Object = NULL;
        return E_NOINTERFACE;
    }

    LONG m_References;
    PlatformCore *m_Owner;
};

class PlatformLock : public PlatformObject<IUMDFLock>
{
public:
    explicit PlatformLock(_In_ PlatformCore *Owner);
    ~PlatformLock() override;

    BOOL Initialize(VOID);

    HRESULT STDMETHODCALLTYPE QueryInterface(_In_ REFIID Iid, _Out_ PVOID *Object) override;
    VOID STDMETHODCALLTYPE Lock(VOID) override;
    BOOLEAN STDMETHODCALLTYPE TryLock(VOID) override;
    VOID STDMETHODCALLTYPE Unlock(VOID) override;

private:
    CRITICAL_SECTION m_Section;
    BOOLEAN m_Ready;
};

class PlatformEvent : public PlatformObject<IUMDFEvent>
{
public:
    explicit PlatformEvent(_In_ PlatformCore *Owner);
    ~PlatformEvent() override;

    BOOL Initialize(_In_ EVENT_TYPE Type);

    HRESULT STDMETHODCALLTYPE QueryInterface(_In_ REFIID Iid, _Out_ PVOID *Object) override;
    VOID STDMETHODCALLTYPE Set(VOID) override;
    VOID STDMETHODCALLTYPE Clear(VOID) override;
    BOOLEAN STDMETHODCALLTYPE Wait(_In_ ULONG Milliseconds) override;
    HANDLE STDMETHODCALLTYPE GetHandle(VOID) override;

private:
    HANDLE m_Handle;
};

class PlatformSemaphore : public PlatformObject<IUMDFSemaphore>
{
public:
    explicit PlatformSemaphore(_In_ PlatformCore *Owner);
    ~PlatformSemaphore() override;

    HRESULT Initialize(VOID);

    HRESULT STDMETHODCALLTYPE QueryInterface(_In_ REFIID Iid, _Out_ PVOID *Object) override;
    VOID STDMETHODCALLTYPE Signal(VOID) override;
    VOID STDMETHODCALLTYPE Wait(VOID) override;
    HANDLE STDMETHODCALLTYPE GetHandle(VOID) override;

private:
    HANDLE m_Handle;
};

class PlatformTimer : public PlatformObject<IUMDFTimer>
{
public:
    explicit PlatformTimer(_In_ PlatformCore *Owner);
    ~PlatformTimer() override;

    HRESULT Initialize(VOID);

    HRESULT STDMETHODCALLTYPE QueryInterface(_In_ REFIID Iid, _Out_ PVOID *Object) override;
    BOOLEAN STDMETHODCALLTYPE Set(_In_ LARGE_INTEGER DueTime,
                                  _In_ LONG Period,
                                  _In_ PFN_WUDF_TIMER_CALLBACK Callback,
                                  _In_opt_ PVOID Context) override;
    BOOLEAN STDMETHODCALLTYPE Cancel(VOID) override;

private:
    static VOID CALLBACK ApcRoutine(_In_opt_ PVOID Argument, _In_ DWORD Low, _In_ DWORD High);

    HANDLE m_Handle;
    PFN_WUDF_TIMER_CALLBACK m_Callback;
    PVOID m_Context;
};

class PlatformIo : public PlatformObject<IUMDFPlatformIo>
{
public:
    PlatformIo();

    HRESULT STDMETHODCALLTYPE QueryInterface(_In_ REFIID Iid, _Out_ PVOID *Object) override;
    BOOL STDMETHODCALLTYPE CancelIoEx(_In_ PCWSTR Caller,
                                      _In_ HANDLE File,
                                      _In_opt_ LPOVERLAPPED Overlapped) override;
    BOOL STDMETHODCALLTYPE CancelSynchronousIo(_In_ PCWSTR Caller, _In_ HANDLE Thread) override;
};

class PlatformSecurity : public PlatformObject<IUMDFPlatformSecurity>
{
public:
    PlatformSecurity();

    HRESULT STDMETHODCALLTYPE QueryInterface(_In_ REFIID Iid, _Out_ PVOID *Object) override;
    HRESULT STDMETHODCALLTYPE AllocateGUIDString(_In_opt_ PCWSTR Prefix,
                                                 _In_opt_ PCWSTR Separator,
                                                 _Out_opt_ PWSTR *String,
                                                 _Out_opt_ GUID *Guid) override;
    PSECURITY_DESCRIPTOR STDMETHODCALLTYPE AllocateSecurityDescriptor(_In_ PSID *Sids,
                                                                      _In_ ULONG SidCount) override;
    PSID STDMETHODCALLTYPE AllocateWellKnownSid(_In_ ULONG SidType) override;
    PSID STDMETHODCALLTYPE AllocateServiceSid(_In_ PCWSTR ServiceName) override;
    PSID STDMETHODCALLTYPE AllocateMySid(VOID) override;
    VOID STDMETHODCALLTYPE FreeSid(_In_ PSID Sid) override;
    HRESULT STDMETHODCALLTYPE CreateHostTokenAndSid(_In_ PCWSTR UserName,
                                                    _In_ PCWSTR Domain,
                                                    _Out_ HANDLE *Token,
                                                    _Out_ PSID *Sid) override;
    VOID STDMETHODCALLTYPE FreeHostTokenAndSid(_In_opt_ HANDLE Token, _In_opt_ PSID Sid) override;
};

class PlatformStackTracker : public PlatformObject<IUMDFStackTracker>
{
public:
    explicit PlatformStackTracker(_In_ PlatformCore *Owner);
    ~PlatformStackTracker() override;

    HRESULT Initialize(VOID);
    HRESULT Configure(_In_ BOOL TrackStacks);

    HRESULT STDMETHODCALLTYPE QueryInterface(_In_ REFIID Iid, _Out_ PVOID *Object) override;
    HRESULT STDMETHODCALLTYPE LoadModule(_In_ PCWSTR Path, _In_ HMODULE Module) override;
    HRESULT STDMETHODCALLTYPE UnloadModule(_In_ HMODULE Module) override;
    VOID STDMETHODCALLTYPE GetStackFrames(_Inout_ STACKFRAME64 *Frames,
                                          _Inout_ PULONG FrameCount) override;

private:
    HRESULT LoadSymbolEngine(VOID);

    CRITICAL_SECTION m_Section;
    BOOLEAN m_SectionReady;
    BOOLEAN m_SymbolsReady;
    HMODULE m_DbgHelp;
};

enum TRACE_SESSION_STATE
{
    TraceSessionStopped = 0,
    TraceSessionDisabled = 1,
    TraceSessionOwned = 2,
    TraceSessionForeign = 3
};

class PlatformTraceSession : public PlatformObject<IUMDFTraceSession>
{
public:
    PlatformTraceSession(_In_ PlatformCore *Owner,
                         _In_ PCWSTR SessionName,
                         _In_ PCWSTR FilePrefix,
                         _In_ BOOLEAN AppendTimeStamp);
    ~PlatformTraceSession() override;

    static BOOLEAN IsLoggingEnabled(_In_ PCWSTR RegistryPath);
    static VOID FlushByName(_In_ PCWSTR SessionName);

    HRESULT STDMETHODCALLTYPE QueryInterface(_In_ REFIID Iid, _Out_ PVOID *Object) override;
    HRESULT STDMETHODCALLTYPE ConfigureSession(_In_ PWUDF_TRACE_SESSION_SETTINGS Settings,
                                               _In_opt_ PCWSTR RegistryPath,
                                               _In_ ULONG ProviderCount,
                                               _In_ const WUDF_TRACE_PROVIDER *Providers) override;
    VOID STDMETHODCALLTYPE GetSettings(_Out_ PWUDF_TRACE_SESSION_SETTINGS Settings) override;
    HRESULT STDMETHODCALLTYPE EnableGuid(_In_ ULONG Flags, _In_ ULONG Level, _In_ GUID Guid) override;
    HRESULT STDMETHODCALLTYPE DisableGuid(_In_ GUID Guid) override;
    HRESULT STDMETHODCALLTYPE Start(VOID) override;
    HRESULT STDMETHODCALLTYPE Flush(VOID) override;
    VOID STDMETHODCALLTYPE Stop(VOID) override;

private:
    HRESULT ReadRegistrySettings(_In_ PCWSTR RegistryPath);

    TRACEHANDLE m_Handle;
    TRACE_SESSION_STATE m_State;
    BOOLEAN m_LogEnabled;
    BOOLEAN m_LogToKd;
    ULONG m_FlushPeriod;
    ULONG m_LogLevel;
    ULONG m_LogFlags;
    ULONG m_ProviderCount;
    PWUDF_TRACE_PROVIDER m_Providers;
    WUDF_TRACE_SESSION_SETTINGS m_Settings;
    WCHAR m_SessionName[32];
    WCHAR m_FileName[MAX_PATH];
};

/* Strings built while the platform initializes */
typedef struct _PLATFORM_PROCESS_INFO
{
    WdfComponentType Component;
    PWSTR GlobalTraceSessionName;
    PWSTR RootDirectoryPath;
    PWSTR TraceFilePath;
    PWSTR FullDumpFileName;
    PWSTR HeapDumpFileName;
    PWSTR HardwareIdListFileName;
    PWSTR ConfigLogName;
    BOOLEAN TraceEnabled;
} PLATFORM_PROCESS_INFO;

class PlatformCore : public IUMDFPlatform2, public IUMDFPlatformModule
{
public:
    static HRESULT Create(_Out_ PlatformCore **Platform);
    static HRESULT InitializeClass(_In_ HMODULE Module);
    static VOID CleanupClass(VOID);
    static HRESULT AttachThreadContext(VOID);
    static VOID DetachThreadContext(VOID);
    static LONG WINAPI UnhandledExceptionFilter(_In_ PEXCEPTION_POINTERS Exception);
    static WDF_REGISTRY_READ_RESULT ReadDword(_In_ HKEY Key, _In_ PCWSTR ValueName, _Out_ PULONG Value);
    static HRESULT CopyString(_In_opt_ PCWSTR Source, _Out_ PWSTR *Copy, _Out_opt_ SIZE_T *CopyCch);
    static HRESULT JoinStrings(_In_ SIZE_T Count,
                               _In_reads_(Count) PCWSTR *Strings,
                               _Out_ PWSTR *Result,
                               _Out_opt_ SIZE_T *ResultCch);

    /* IUnknown */
    HRESULT STDMETHODCALLTYPE QueryInterface(_In_ REFIID Iid, _Out_ PVOID *Object) override;
    ULONG STDMETHODCALLTYPE AddRef(VOID) override;
    ULONG STDMETHODCALLTYPE Release(VOID) override;

    /* IUMDFPlatform */
    HRESULT STDMETHODCALLTYPE Initialize(_In_ WdfComponentType Component,
                                         _In_ PCWSTR RootDirectoryPath,
                                         _In_ BOOL AddContextToProcessThreads,
                                         _In_ BOOL CustomDriverHostPool,
                                         _In_opt_ PWDF_CUSTOMPOOL_OPTIONS Options,
                                         _In_opt_ PCWSTR Identifier,
                                         _In_opt_ PCWSTR GlobalTraceSessionName,
                                         _In_opt_ const GUID *HostLifetimeId) override;
    const GUID * STDMETHODCALLTYPE GetLifetimeId(VOID) override;
    BOOL STDMETHODCALLTYPE AllocateLock(_Out_ IUMDFLock **Lock) override;
    BOOL STDMETHODCALLTYPE AllocateEvent(_In_ EVENT_TYPE Type, _Out_ IUMDFEvent **Event) override;
    BOOL STDMETHODCALLTYPE AllocateSemaphore(_Out_ IUMDFSemaphore **Semaphore) override;
    BOOL STDMETHODCALLTYPE CreateTimer(_Out_ IUMDFTimer **Timer) override;
    LARGE_INTEGER STDMETHODCALLTYPE ConvertSecondsToTimerUnit(_In_ ULONG Seconds) override;
    LONG STDMETHODCALLTYPE ConvertSecondsToTimerPeriodUnit(_In_ ULONG Seconds) override;
    PVOID STDMETHODCALLTYPE AllocateMemory(_In_ POOL_TYPE PoolType, _In_ SIZE_T Size, _In_ ULONG Tag) override;
    VOID STDMETHODCALLTYPE FreeMemory(_In_ PVOID Memory) override;
    WDF_REGISTRY_READ_RESULT STDMETHODCALLTYPE ReadRegistryDword(_In_ HKEY Key,
                                                                 _In_ PCWSTR ValueName,
                                                                 _Out_ PULONG Value) override;
    HRESULT STDMETHODCALLTYPE WriteRegistryDword(_In_ HKEY Key,
                                                 _In_ PCWSTR ValueName,
                                                 _In_ ULONG Value) override;
    PCWSTR STDMETHODCALLTYPE GetLogDirectory(VOID) override;
    HRESULT STDMETHODCALLTYPE GetPlatformIo(_Out_ IUMDFPlatformIo **Io) override;
    HRESULT STDMETHODCALLTYPE GetPlatformSecurity(_Out_ IUMDFPlatformSecurity **Security) override;
    HRESULT STDMETHODCALLTYPE CreateActivityTrace(_In_ PCWSTR SessionName,
                                                  _In_ PCWSTR LogFilePrefix,
                                                  _In_ BOOLEAN AppendTimeStamp,
                                                  _Out_ IUMDFTraceSession **Session) override;
    VOID STDMETHODCALLTYPE UmdfDriverStop(_In_ WdfDriverStopType Kind,
                                          _In_ ULONG64 Code,
                                          _In_opt_ PCWSTR Location,
                                          _In_opt_ PCSTR Message,
                                          _In_opt_ PCONTEXT Context) override;
    BOOL STDMETHODCALLTYPE IsUserDebuggerPresent(VOID) override;
    BOOL STDMETHODCALLTYPE IsKernelDebuggerPresent(VOID) override;
    BOOL STDMETHODCALLTYPE IsAnyDebuggerPresent(VOID) override;
    BOOL STDMETHODCALLTYPE IsRunningInSecureMode(VOID) override;
    VOID STDMETHODCALLTYPE DebugBreakPoint(_In_ WudfBreakPointType Type) override;
    VOID STDMETHODCALLTYPE WaitForDebugger(_In_ ULONG Seconds, _In_ WudfDebuggerType Type) override;
    ULONG STDMETHODCALLTYPE GetDeviceRegistryPropertyString(_In_ HANDLE DevInfoSet,
                                                            _In_ PDO_DEVINFO_DATA DevInfoData,
                                                            _In_ ULONG Property,
                                                            _Out_ PWSTR *Value,
                                                            _Out_opt_ PULONG ValueCch) override;
    BOOL STDMETHODCALLTYPE ReportHostProblem(_In_ HANDLE Process,
                                             _In_ PWUDF_PROBLEM Problem,
                                             _In_ BOOLEAN HostInDebugMode,
                                             _In_opt_ PCWSTR RootLogDirectory,
                                             _In_opt_ PCWSTR InstanceId,
                                             _In_opt_ const GUID *HostLifetimeId,
                                             _In_ WDF_HOST_DUMP_MODE DumpMode,
                                             _In_opt_ PCWSTR HardwareId) override;
    VOID STDMETHODCALLTYPE SetCrashReportHardwareId(_In_ PCWSTR HardwareId) override;
    VOID STDMETHODCALLTYPE RemoveCrashReportHardwareId(_In_ PCWSTR HardwareId) override;
    HRESULT STDMETHODCALLTYPE ConfigureObjectTracking(_In_ PWUDF_OBJECT_TRACKING_SETTINGS Settings) override;
    VOID STDMETHODCALLTYPE GetObjectTrackingSettings(_Out_ PWUDF_OBJECT_TRACKING_SETTINGS Settings) override;
    IUMDFStackTracker * STDMETHODCALLTYPE GetStackTracker(VOID) override;
    HRESULT STDMETHODCALLTYPE DuplicateString(_In_ ULONG Tag,
                                              _In_ PCWSTR String,
                                              _Out_ PWSTR *Copy,
                                              _Out_opt_ SIZE_T *CopyCch) override;
    HRESULT STDMETHODCALLTYPE ConcatenateStrings(_In_ ULONG Tag,
                                                 _In_ PCWSTR First,
                                                 _In_ PCWSTR Second,
                                                 _Out_ PWSTR *Result,
                                                 _Out_opt_ SIZE_T *ResultCch) override;
    HRESULT STDMETHODCALLTYPE CanonicalizePath(_In_ PCWSTR Path,
                                               _Out_ PWSTR *Canonical,
                                               _Out_opt_ SIZE_T *CanonicalCch) override;
    ULONG STDMETHODCALLTYPE GetTlsIndex(VOID) override;
    VOID STDMETHODCALLTYPE SetDebugMode(_In_ BOOLEAN DebugMode) override;
    BOOLEAN STDMETHODCALLTYPE IsSecureProcess(VOID) override;

    /* IUMDFPlatform2 */
    VOID STDMETHODCALLTYPE UmdfDriverStopWithActiveDriver(_In_ WdfDriverStopType Kind,
                                                          _In_ ULONG64 Code,
                                                          _In_opt_ PCWSTR Location,
                                                          _In_opt_ PCSTR Message,
                                                          _In_opt_ PCONTEXT Context,
                                                          _In_opt_ PSTR ActiveDriver) override;
    BOOL STDMETHODCALLTYPE QueryExtRdpData(_In_ HANDLE DevInfoSet,
                                           _In_ PDO_DEVINFO_DATA DevInfoData,
                                           _Out_ PFX_EXT_RDP_DATA Data) override;
    VOID STDMETHODCALLTYPE StoreExtRdpData(_In_ PFX_EXT_RDP_DATA Data) override;
    VOID STDMETHODCALLTYPE SetVerifierErrorCode(_In_ ULONG Code) override;
    VOID STDMETHODCALLTYPE SetVerifierBugCheckParameters(_In_ ULONG Code,
                                                         _In_ ULONG64 Parameter1,
                                                         _In_ ULONG64 Parameter2,
                                                         _In_ ULONG64 Parameter3,
                                                         _In_ ULONG64 Parameter4) override;
    BOOL STDMETHODCALLTYPE ReportHostProblem2(_In_ HANDLE Process,
                                              _In_ PWUDF_PROBLEM Problem,
                                              _In_ BOOLEAN HostInDebugMode,
                                              _In_opt_ PCWSTR RootLogDirectory,
                                              _In_opt_ PCWSTR LogFileName,
                                              _In_ WDF_HOST_DUMP_MODE DumpMode,
                                              _In_opt_ PCWSTR ModuleName,
                                              _In_opt_ PCWSTR HardwareId) override;

    /* IUMDFPlatformModule */
    HRESULT STDMETHODCALLTYPE CaptureLoadedModuleList(_Out_ WUDF_LOADED_MODULE_LIST *List) override;
    const WUDF_LOADED_MODULE * STDMETHODCALLTYPE FindLoadedModule(_In_ WUDF_LOADED_MODULE_LIST List,
                                                                  _In_ PVOID Address) override;
    const WUDF_LOADED_MODULE * STDMETHODCALLTYPE FindDriverModule(_In_ WUDF_LOADED_MODULE_LIST List,
                                                                  _In_opt_ PWDF_ACTIVATION_FRAME Start,
                                                                  _Out_opt_ PWDF_ACTIVATION_FRAME *Found) override;
    VOID STDMETHODCALLTYPE CompareLoadedModuleLists(_In_ WUDF_LOADED_MODULE_LIST Old,
                                                    _In_ WUDF_LOADED_MODULE_LIST New,
                                                    _In_ PFN_WUDF_MODULE_CHANGE Callback,
                                                    _In_opt_ PVOID Context) override;
    HRESULT STDMETHODCALLTYPE GetModuleVersionData(_In_ PCWSTR Path,
                                                   _Out_ WUDF_MODULE_VERSION_DATA *Data) override;
    VS_FIXEDFILEINFO * STDMETHODCALLTYPE QueryVersionFixedFileInfo(_In_ WUDF_MODULE_VERSION_DATA Data) override;
    PCWSTR STDMETHODCALLTYPE QueryVersionString(_In_ WUDF_MODULE_VERSION_DATA Data,
                                                _In_ PCWSTR ValueName,
                                                _In_opt_ PCWSTR NotFoundValue) override;
    HRESULT STDMETHODCALLTYPE QueryVersionValue(_In_ WUDF_MODULE_VERSION_DATA Data,
                                                _In_ PCWSTR Name,
                                                _Out_ PVOID *Value,
                                                _Out_ PULONG ValueCb) override;
    VOID STDMETHODCALLTYPE ReleaseModuleVersionData(_In_ WUDF_MODULE_VERSION_DATA Data) override;
    VOID STDMETHODCALLTYPE ReleaseLoadedModuleList(_In_ WUDF_LOADED_MODULE_LIST List) override;
    PWDF_ACTIVATION_FRAME * STDMETHODCALLTYPE GetActivationListHead(VOID) override;

    /* Used by the debug and exception paths */
    VOID StopProcess(_In_ WdfDriverStopType Kind,
                     _In_ ULONG64 Code,
                     _In_opt_ PCWSTR Location,
                     _In_opt_ PCSTR Message,
                     _In_opt_ PCONTEXT Context,
                     _In_opt_ PSTR ActiveDriver);
    LONG HandleUnhandledException(_In_ PEXCEPTION_POINTERS Exception);
    VOID FlushAllTraceSessions(VOID);
    HRESULT DumpHardwareIdList(_In_ PCWSTR FileName);

    PLATFORM_PROCESS_INFO m_Process;

private:
    PlatformCore();
    ~PlatformCore();

    HRESULT SetupInstance(VOID);
    HRESULT BuildProcessStrings(_In_ WdfComponentType Component,
                                _In_ PCWSTR RootDirectoryPath,
                                _In_opt_ PCWSTR Identifier,
                                _In_opt_ PCWSTR GlobalTraceSessionName);
    PCWSTR FindVersionString(_In_ WUDF_MODULE_VERSION_DATA Data,
                             _In_ PCWSTR ValueName,
                             _In_reads_(LanguageCount) const ULONG *Languages,
                             _In_ ULONG LanguageCount,
                             _In_ BOOLEAN UnicodeOnly,
                             _Out_writes_(BufferCch) PWSTR Buffer,
                             _In_ SIZE_T BufferCch);
    BOOL ReportHostProblemCommon(_In_ HANDLE Process,
                                 _In_ PWUDF_PROBLEM Problem,
                                 _In_ BOOLEAN HostInDebugMode,
                                 _In_opt_ PCWSTR RootLogDirectory,
                                 _In_opt_ PCWSTR LogName);

    LONG m_References;
    PlatformCore *m_Parent;
    PlatformIo *m_Io;
    PlatformSecurity *m_Security;
    PlatformStackTracker *m_Tracker;
    PWSTR m_LogPath;
    BOOLEAN m_HasLifetimeId;
    BOOLEAN m_CustomDriverHostPool;
    BOOLEAN m_ExceptionFilterActive;
    BOOLEAN m_TrackingConfigured;
    LONG m_DebugModeCount;
    GUID m_LifetimeId;
    PWDF_CUSTOMPOOL_OPTIONS m_PoolOptions;
    LIST_ENTRY m_HardwareIds;
    WUDF_OBJECT_TRACKING_SETTINGS m_Tracking;
};

template <typename Interface>
PlatformObject<Interface>::~PlatformObject()
{
    VERIFY_EXTERNAL(m_Owner, WdfErrorClass_LostReference,
                    "Should not be deleting object that has non-zero reference count",
                    m_References == 0);
    m_Owner = NULL;
}
