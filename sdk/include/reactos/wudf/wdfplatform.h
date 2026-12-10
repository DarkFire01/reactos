/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Interfaces exported by WUDFPlatform.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <unknwn.h>
#include "wudfmsgtypes.h"

DEFINE_GUID(CLSID_UMDFPlatform, 0xb8c76b81, 0xb846, 0x4b4c, 0x82, 0xb6, 0x68, 0xb7, 0xce, 0x73, 0x62, 0x43);
DEFINE_GUID(IID_IUMDFPlatform, 0xa3e226e8, 0xc3ab, 0x4f66, 0x83, 0x09, 0x4c, 0x6a, 0x79, 0x01, 0x76, 0xe7);
DEFINE_GUID(IID_IUMDFPlatform2, 0x601c2a5b, 0x0ce5, 0x432b, 0xb7, 0x64, 0xeb, 0xcf, 0xcf, 0x66, 0x43, 0xb3);
DEFINE_GUID(IID_IUMDFPlatformModule, 0xc7d487cd, 0x679e, 0x4a10, 0x94, 0x79, 0xd0, 0xe8, 0x0d, 0xca, 0x6c, 0xc6);
DEFINE_GUID(IID_IUMDFLock, 0x9eabe604, 0x35ef, 0x4624, 0xb2, 0x1f, 0x04, 0x30, 0x22, 0x20, 0xab, 0x60);
DEFINE_GUID(IID_IUMDFEvent, 0x901aa332, 0xf7d8, 0x40ba, 0xb3, 0x45, 0x10, 0xe0, 0xd6, 0x57, 0x6d, 0x22);
DEFINE_GUID(IID_IUMDFSemaphore, 0x2c0c0a1a, 0x9611, 0x4216, 0x9c, 0xb6, 0x17, 0x66, 0x9a, 0xe2, 0xe9, 0xce);
DEFINE_GUID(IID_IUMDFTimer, 0x86638b83, 0x18ae, 0x4aaf, 0xb0, 0x4a, 0xbf, 0x90, 0x3b, 0x1a, 0x20, 0xe6);
DEFINE_GUID(IID_IUMDFPlatformIo, 0x34d785cc, 0xaee2, 0x4804, 0xaa, 0x3b, 0xee, 0xbe, 0x11, 0xf6, 0x05, 0x2f);
DEFINE_GUID(IID_IUMDFPlatformSecurity, 0x82cb0f63, 0x40f7, 0x480d, 0x92, 0x18, 0x99, 0x73, 0x2b, 0x10, 0x19, 0xd2);
DEFINE_GUID(IID_IUMDFTraceSession, 0xe164ce61, 0x1906, 0x4507, 0x83, 0xfd, 0x79, 0xde, 0x89, 0x26, 0x51, 0x40);
DEFINE_GUID(IID_IUMDFStackTracker, 0x5ca6b8be, 0x0d24, 0x422d, 0xac, 0x0b, 0xbe, 0x09, 0x31, 0xa4, 0x0e, 0xb5);

typedef enum WdfDriverStopType
{
    WdfInternalError = 0,
    WdfDriverError = 1,
    WdfCallerError = 2,
    WdfExternalError = 3,
    WdfUnhandledExceptionError = 4,
    WdfDriverStopTypeMax = 5
} WdfDriverStopType;

typedef enum WdfErrorClass
{
    WdfErrorClass_Undefined = 0,
    WdfErrorClass_BadArgument = 1,
    WdfErrorClass_BadState = 2,
    WdfErrorClass_BadResponse = 3,
    WdfErrorClass_BadAction = 4,
    WdfErrorClass_LostReference = 5,
    WdfErrorClass_DDIFunctionTableMismatched = 6,
    WdfErrorClass_GlobalMax = 7,

    /* Component specific classes start after the global ones */
    WdfErrorClass_HostStart = WdfErrorClass_GlobalMax,
    WdfErrorClass_HostGlobalIrpTableNotEmpty = 8,
    WdfErrorClass_HostMax = 9
} WdfErrorClass;

typedef enum WudfBreakPointType
{
    WudfPlatformUserBreakin = 1,
    WudfPlatformKernelBreakin = 2,
    WudfPlatformUserOrKernelBreakin = 3
} WudfBreakPointType;

typedef enum WudfDebuggerType
{
    WudfPlatformUserDebugger = 0,
    WudfPlatformUserOrKernelDebugger = 1
} WudfDebuggerType;

typedef enum WDF_HOST_DUMP_MODE
{
    WdfHostDumpModeDefault = 0,
    WdfHostDumpModeHeapDump = 1,
    WdfHostDumpModeHeapMax = 2
} WDF_HOST_DUMP_MODE;

typedef enum WDF_HOST_UNHANDLED_EXCEPTION_MODE
{
    WdfHostUnhandledExceptionModeDefault = 0,
    WdfHostUnhandledExceptionModeNoWer = 1,
    WdfHostUnhandledExceptionModeDisabled = 2,
    WdfHostUnhandledExceptionModeMax = 3
} WDF_HOST_UNHANDLED_EXCEPTION_MODE;

typedef enum WDF_REGISTRY_READ_RESULT
{
    ValuePresent = 0,
    ValueNotPresent = 1,
    ValueInvalid = 2
} WDF_REGISTRY_READ_RESULT;

typedef enum WDF_MODULE_INFO_CHANGE_TYPE
{
    ModuleLoaded = 0,
    ModuleUnloaded = 1
} WDF_MODULE_INFO_CHANGE_TYPE;

typedef struct _WDF_CUSTOMPOOL_OPTIONS
{
    WDF_HOST_UNHANDLED_EXCEPTION_MODE UnhandledExceptionMode;
    WDF_HOST_DUMP_MODE DumpMode;
} WDF_CUSTOMPOOL_OPTIONS, *PWDF_CUSTOMPOOL_OPTIONS;

typedef struct _DO_DEVINFO_DATA
{
    ULONG cbSize;
    GUID ClassGuid;
    ULONG DevInst;
    ULONG Flags;
    ULONG64 Reserved;
    ULONG64 UserContext;
} DO_DEVINFO_DATA, *PDO_DEVINFO_DATA;

typedef struct _FX_EXT_RDP_DATA
{
    GUID ActivityId;
    LUID TerminalLuid;
    ULONG SessionId;
} FX_EXT_RDP_DATA, *PFX_EXT_RDP_DATA;

typedef struct _WUDF_TRACE_SESSION_SETTINGS
{
    BOOL StartNewTraceSession;
    BOOL PrivateTrace;
    BOOL TruncateExistingLog;
    ULONG MaximumLogFileMb;
} WUDF_TRACE_SESSION_SETTINGS, *PWUDF_TRACE_SESSION_SETTINGS;

typedef struct _WUDF_TRACE_PROVIDER
{
    GUID TraceGuid;
    ULONG Flags;
    ULONG Level;
} WUDF_TRACE_PROVIDER, *PWUDF_TRACE_PROVIDER;

typedef struct _WUDF_OBJECT_TRACKING_SETTINGS
{
    BOOL TrackObjects;
    BOOL TrackRefCounts;
    ULONG MaxRefCountChangesToTrack;
    ULONG MaxStackDepthToTrack;
} WUDF_OBJECT_TRACKING_SETTINGS, *PWUDF_OBJECT_TRACKING_SETTINGS;

typedef struct _WUDF_LOADED_MODULE
{
    PVOID DllBase;
    PVOID EntryPoint;
    ULONG SizeOfImage;
    HMODULE ModuleHandle;
    BOOL IsWudfComponent;
    PWSTR FullModuleName;
    PWSTR BaseModuleName;
} WUDF_LOADED_MODULE, *PWUDF_LOADED_MODULE;

DECLARE_HANDLE(WUDF_LOADED_MODULE_LIST);
DECLARE_HANDLE(WUDF_MODULE_VERSION_DATA);

/* One frame per DDI call in progress, linked through a per thread list */
typedef struct _WDF_ACTIVATION_FRAME
{
    struct _WDF_ACTIVATION_FRAME **ListHead;
    struct _WDF_ACTIVATION_FRAME *NextFrame;
    PVOID Caller;
} WDF_ACTIVATION_FRAME, *PWDF_ACTIVATION_FRAME;

typedef
VOID
(NTAPI *PFN_WUDF_TIMER_CALLBACK)(
    _In_opt_ PVOID Context);

typedef
VOID
(NTAPI *PFN_WUDF_MODULE_CHANGE)(
    _In_opt_ PVOID Context,
    _In_ const WUDF_LOADED_MODULE *Module,
    _In_ WDF_MODULE_INFO_CHANGE_TYPE Change);

#ifdef __cplusplus

struct DECLSPEC_NOVTABLE IUMDFLock : public IUnknown
{
    virtual VOID STDMETHODCALLTYPE Lock(VOID) = 0;
    virtual BOOLEAN STDMETHODCALLTYPE TryLock(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE Unlock(VOID) = 0;
};

struct DECLSPEC_NOVTABLE IUMDFEvent : public IUnknown
{
    virtual VOID STDMETHODCALLTYPE Set(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE Clear(VOID) = 0;
    virtual BOOLEAN STDMETHODCALLTYPE Wait(_In_ ULONG Milliseconds) = 0;
    virtual HANDLE STDMETHODCALLTYPE GetHandle(VOID) = 0;
};

struct DECLSPEC_NOVTABLE IUMDFSemaphore : public IUnknown
{
    virtual VOID STDMETHODCALLTYPE Signal(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE Wait(VOID) = 0;
    virtual HANDLE STDMETHODCALLTYPE GetHandle(VOID) = 0;
};

struct DECLSPEC_NOVTABLE IUMDFTimer : public IUnknown
{
    virtual BOOLEAN STDMETHODCALLTYPE Set(_In_ LARGE_INTEGER DueTime,
                                          _In_ LONG Period,
                                          _In_ PFN_WUDF_TIMER_CALLBACK Callback,
                                          _In_opt_ PVOID Context) = 0;
    virtual BOOLEAN STDMETHODCALLTYPE Cancel(VOID) = 0;
};

struct DECLSPEC_NOVTABLE IUMDFPlatformIo : public IUnknown
{
    virtual BOOL STDMETHODCALLTYPE CancelIoEx(_In_ PCWSTR Caller,
                                              _In_ HANDLE File,
                                              _In_opt_ LPOVERLAPPED Overlapped) = 0;
    virtual BOOL STDMETHODCALLTYPE CancelSynchronousIo(_In_ PCWSTR Caller,
                                                       _In_ HANDLE Thread) = 0;
};

struct DECLSPEC_NOVTABLE IUMDFPlatformSecurity : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE AllocateGUIDString(_In_opt_ PCWSTR Prefix,
                                                         _In_opt_ PCWSTR Separator,
                                                         _Out_opt_ PWSTR *String,
                                                         _Out_opt_ GUID *Guid) = 0;
    virtual PSECURITY_DESCRIPTOR STDMETHODCALLTYPE AllocateSecurityDescriptor(_In_ PSID *Sids,
                                                                              _In_ ULONG SidCount) = 0;
    virtual PSID STDMETHODCALLTYPE AllocateWellKnownSid(_In_ ULONG SidType) = 0;
    virtual PSID STDMETHODCALLTYPE AllocateServiceSid(_In_ PCWSTR ServiceName) = 0;
    virtual PSID STDMETHODCALLTYPE AllocateMySid(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE FreeSid(_In_ PSID Sid) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateHostTokenAndSid(_In_ PCWSTR UserName,
                                                            _In_ PCWSTR Domain,
                                                            _Out_ HANDLE *Token,
                                                            _Out_ PSID *Sid) = 0;
    virtual VOID STDMETHODCALLTYPE FreeHostTokenAndSid(_In_opt_ HANDLE Token,
                                                       _In_opt_ PSID Sid) = 0;
};

struct DECLSPEC_NOVTABLE IUMDFTraceSession : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE ConfigureSession(_In_ PWUDF_TRACE_SESSION_SETTINGS Settings,
                                                       _In_opt_ PCWSTR RegistryPath,
                                                       _In_ ULONG ProviderCount,
                                                       _In_ const WUDF_TRACE_PROVIDER *Providers) = 0;
    virtual VOID STDMETHODCALLTYPE GetSettings(_Out_ PWUDF_TRACE_SESSION_SETTINGS Settings) = 0;
    virtual HRESULT STDMETHODCALLTYPE EnableGuid(_In_ ULONG Flags, _In_ ULONG Level, _In_ GUID Guid) = 0;
    virtual HRESULT STDMETHODCALLTYPE DisableGuid(_In_ GUID Guid) = 0;
    virtual HRESULT STDMETHODCALLTYPE Start(VOID) = 0;
    virtual HRESULT STDMETHODCALLTYPE Flush(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE Stop(VOID) = 0;
};

struct DECLSPEC_NOVTABLE IUMDFStackTracker : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE LoadModule(_In_ PCWSTR Path, _In_ HMODULE Module) = 0;
    virtual HRESULT STDMETHODCALLTYPE UnloadModule(_In_ HMODULE Module) = 0;
    virtual VOID STDMETHODCALLTYPE GetStackFrames(_Inout_ struct _STACKFRAME64 *Frames,
                                                  _Inout_ PULONG FrameCount) = 0;
};

struct DECLSPEC_NOVTABLE IUMDFPlatform : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Initialize(_In_ WdfComponentType Component,
                                                 _In_ PCWSTR RootDirectoryPath,
                                                 _In_ BOOL AddContextToProcessThreads,
                                                 _In_ BOOL CustomDriverHostPool,
                                                 _In_opt_ PWDF_CUSTOMPOOL_OPTIONS Options,
                                                 _In_opt_ PCWSTR Identifier,
                                                 _In_opt_ PCWSTR GlobalTraceSessionName,
                                                 _In_opt_ const GUID *HostLifetimeId) = 0;
    virtual const GUID * STDMETHODCALLTYPE GetLifetimeId(VOID) = 0;
    virtual BOOL STDMETHODCALLTYPE AllocateLock(_Out_ IUMDFLock **Lock) = 0;
    virtual BOOL STDMETHODCALLTYPE AllocateEvent(_In_ EVENT_TYPE Type, _Out_ IUMDFEvent **Event) = 0;
    virtual BOOL STDMETHODCALLTYPE AllocateSemaphore(_Out_ IUMDFSemaphore **Semaphore) = 0;
    virtual BOOL STDMETHODCALLTYPE CreateTimer(_Out_ IUMDFTimer **Timer) = 0;
    virtual LARGE_INTEGER STDMETHODCALLTYPE ConvertSecondsToTimerUnit(_In_ ULONG Seconds) = 0;
    virtual LONG STDMETHODCALLTYPE ConvertSecondsToTimerPeriodUnit(_In_ ULONG Seconds) = 0;
    virtual PVOID STDMETHODCALLTYPE AllocateMemory(_In_ POOL_TYPE PoolType,
                                                   _In_ SIZE_T Size,
                                                   _In_ ULONG Tag) = 0;
    virtual VOID STDMETHODCALLTYPE FreeMemory(_In_ PVOID Memory) = 0;
    virtual WDF_REGISTRY_READ_RESULT STDMETHODCALLTYPE ReadRegistryDword(_In_ HKEY Key,
                                                                         _In_ PCWSTR ValueName,
                                                                         _Out_ PULONG Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE WriteRegistryDword(_In_ HKEY Key,
                                                         _In_ PCWSTR ValueName,
                                                         _In_ ULONG Value) = 0;
    virtual PCWSTR STDMETHODCALLTYPE GetLogDirectory(VOID) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPlatformIo(_Out_ IUMDFPlatformIo **PlatformIo) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPlatformSecurity(_Out_ IUMDFPlatformSecurity **Security) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateActivityTrace(_In_ PCWSTR SessionName,
                                                          _In_ PCWSTR LogFilePrefix,
                                                          _In_ BOOLEAN AppendTimeStamp,
                                                          _Out_ IUMDFTraceSession **Session) = 0;
    virtual VOID STDMETHODCALLTYPE UmdfDriverStop(_In_ WdfDriverStopType Kind,
                                                  _In_ ULONG64 Code,
                                                  _In_opt_ PCWSTR Location,
                                                  _In_opt_ PCSTR Message,
                                                  _In_opt_ PCONTEXT Context) = 0;
    virtual BOOL STDMETHODCALLTYPE IsUserDebuggerPresent(VOID) = 0;
    virtual BOOL STDMETHODCALLTYPE IsKernelDebuggerPresent(VOID) = 0;
    virtual BOOL STDMETHODCALLTYPE IsAnyDebuggerPresent(VOID) = 0;
    virtual BOOL STDMETHODCALLTYPE IsRunningInSecureMode(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE DebugBreakPoint(_In_ WudfBreakPointType Type) = 0;
    virtual VOID STDMETHODCALLTYPE WaitForDebugger(_In_ ULONG Seconds, _In_ WudfDebuggerType Type) = 0;
    virtual ULONG STDMETHODCALLTYPE GetDeviceRegistryPropertyString(_In_ HANDLE DevInfoSet,
                                                                    _In_ PDO_DEVINFO_DATA DevInfoData,
                                                                    _In_ ULONG Property,
                                                                    _Out_ PWSTR *Value,
                                                                    _Out_opt_ PULONG ValueCch) = 0;
    virtual BOOL STDMETHODCALLTYPE ReportHostProblem(_In_ HANDLE Process,
                                                     _In_ PWUDF_PROBLEM Problem,
                                                     _In_ BOOLEAN HostInDebugMode,
                                                     _In_opt_ PCWSTR RootLogDirectory,
                                                     _In_opt_ PCWSTR InstanceId,
                                                     _In_opt_ const GUID *HostLifetimeId,
                                                     _In_ WDF_HOST_DUMP_MODE DumpMode,
                                                     _In_opt_ PCWSTR HardwareId) = 0;
    virtual VOID STDMETHODCALLTYPE SetCrashReportHardwareId(_In_ PCWSTR HardwareId) = 0;
    virtual VOID STDMETHODCALLTYPE RemoveCrashReportHardwareId(_In_ PCWSTR HardwareId) = 0;
    virtual HRESULT STDMETHODCALLTYPE ConfigureObjectTracking(_In_ PWUDF_OBJECT_TRACKING_SETTINGS Settings) = 0;
    virtual VOID STDMETHODCALLTYPE GetObjectTrackingSettings(_Out_ PWUDF_OBJECT_TRACKING_SETTINGS Settings) = 0;
    virtual IUMDFStackTracker * STDMETHODCALLTYPE GetStackTracker(VOID) = 0;
    virtual HRESULT STDMETHODCALLTYPE DuplicateString(_In_ ULONG Tag,
                                                      _In_ PCWSTR String,
                                                      _Out_ PWSTR *Copy,
                                                      _Out_opt_ SIZE_T *CopyCch) = 0;
    virtual HRESULT STDMETHODCALLTYPE ConcatenateStrings(_In_ ULONG Tag,
                                                         _In_ PCWSTR First,
                                                         _In_ PCWSTR Second,
                                                         _Out_ PWSTR *Result,
                                                         _Out_opt_ SIZE_T *ResultCch) = 0;
    virtual HRESULT STDMETHODCALLTYPE CanonicalizePath(_In_ PCWSTR Path,
                                                       _Out_ PWSTR *Canonical,
                                                       _Out_opt_ SIZE_T *CanonicalCch) = 0;
    virtual ULONG STDMETHODCALLTYPE GetTlsIndex(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE SetDebugMode(_In_ BOOLEAN DebugMode) = 0;
    virtual BOOLEAN STDMETHODCALLTYPE IsSecureProcess(VOID) = 0;
};

struct DECLSPEC_NOVTABLE IUMDFPlatform2 : public IUMDFPlatform
{
    virtual VOID STDMETHODCALLTYPE UmdfDriverStopWithActiveDriver(_In_ WdfDriverStopType Kind,
                                                                  _In_ ULONG64 Code,
                                                                  _In_opt_ PCWSTR Location,
                                                                  _In_opt_ PCSTR Message,
                                                                  _In_opt_ PCONTEXT Context,
                                                                  _In_opt_ PSTR ActiveDriver) = 0;
    virtual BOOL STDMETHODCALLTYPE QueryExtRdpData(_In_ HANDLE DevInfoSet,
                                                   _In_ PDO_DEVINFO_DATA DevInfoData,
                                                   _Out_ PFX_EXT_RDP_DATA Data) = 0;
    virtual VOID STDMETHODCALLTYPE StoreExtRdpData(_In_ PFX_EXT_RDP_DATA Data) = 0;
    virtual VOID STDMETHODCALLTYPE SetVerifierErrorCode(_In_ ULONG Code) = 0;
    virtual VOID STDMETHODCALLTYPE SetVerifierBugCheckParameters(_In_ ULONG Code,
                                                                 _In_ ULONG64 Parameter1,
                                                                 _In_ ULONG64 Parameter2,
                                                                 _In_ ULONG64 Parameter3,
                                                                 _In_ ULONG64 Parameter4) = 0;
    virtual BOOL STDMETHODCALLTYPE ReportHostProblem2(_In_ HANDLE Process,
                                                      _In_ PWUDF_PROBLEM Problem,
                                                      _In_ BOOLEAN HostInDebugMode,
                                                      _In_opt_ PCWSTR RootLogDirectory,
                                                      _In_opt_ PCWSTR LogFileName,
                                                      _In_ WDF_HOST_DUMP_MODE DumpMode,
                                                      _In_opt_ PCWSTR ModuleName,
                                                      _In_opt_ PCWSTR HardwareId) = 0;
};

struct DECLSPEC_NOVTABLE IUMDFPlatformModule : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE CaptureLoadedModuleList(_Out_ WUDF_LOADED_MODULE_LIST *List) = 0;
    virtual const WUDF_LOADED_MODULE * STDMETHODCALLTYPE FindLoadedModule(_In_ WUDF_LOADED_MODULE_LIST List,
                                                                          _In_ PVOID Address) = 0;
    virtual const WUDF_LOADED_MODULE * STDMETHODCALLTYPE FindDriverModule(_In_ WUDF_LOADED_MODULE_LIST List,
                                                                          _In_opt_ PWDF_ACTIVATION_FRAME Start,
                                                                          _Out_opt_ PWDF_ACTIVATION_FRAME *Found) = 0;
    virtual VOID STDMETHODCALLTYPE CompareLoadedModuleLists(_In_ WUDF_LOADED_MODULE_LIST Old,
                                                            _In_ WUDF_LOADED_MODULE_LIST New,
                                                            _In_ PFN_WUDF_MODULE_CHANGE Callback,
                                                            _In_opt_ PVOID Context) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetModuleVersionData(_In_ PCWSTR Path,
                                                           _Out_ WUDF_MODULE_VERSION_DATA *Data) = 0;
    virtual VS_FIXEDFILEINFO * STDMETHODCALLTYPE QueryVersionFixedFileInfo(_In_ WUDF_MODULE_VERSION_DATA Data) = 0;
    virtual PCWSTR STDMETHODCALLTYPE QueryVersionString(_In_ WUDF_MODULE_VERSION_DATA Data,
                                                        _In_ PCWSTR ValueName,
                                                        _In_opt_ PCWSTR NotFoundValue) = 0;
    virtual HRESULT STDMETHODCALLTYPE QueryVersionValue(_In_ WUDF_MODULE_VERSION_DATA Data,
                                                        _In_ PCWSTR Name,
                                                        _Out_ PVOID *Value,
                                                        _Out_ PULONG ValueCb) = 0;
    virtual VOID STDMETHODCALLTYPE ReleaseModuleVersionData(_In_ WUDF_MODULE_VERSION_DATA Data) = 0;
    virtual VOID STDMETHODCALLTYPE ReleaseLoadedModuleList(_In_ WUDF_LOADED_MODULE_LIST List) = 0;
    virtual PWDF_ACTIVATION_FRAME * STDMETHODCALLTYPE GetActivationListHead(VOID) = 0;
};

#endif /* __cplusplus */

/* Hooks a test harness can swap in before forcing a driver stop */
typedef struct _WUDF_PLATFORM_TESTING_CALLBACKS
{
    BOOL (NTAPI *PreDriverStop)(VOID);
    BOOL (WINAPI *TerminateProcess)(HANDLE Process, UINT ExitCode);
    BOOL (NTAPI *IsUserDebuggerPresent)(VOID);
    BOOL (NTAPI *IsKernelDebuggerPresent)(VOID);
    VOID (NTAPI *UserBreakpoint)(VOID);
    VOID (NTAPI *KernelBreakpoint)(VOID);
    BOOLEAN SubmitWerReport;
} WUDF_PLATFORM_TESTING_CALLBACKS, *PWUDF_PLATFORM_TESTING_CALLBACKS;

#ifdef __cplusplus
extern "C" {
#endif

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
    _Out_ struct IUMDFPlatform **Platform);

HRESULT
NTAPI
InitializePlatformLibrary(
    _In_ struct IUMDFPlatform *Platform);

VOID
NTAPI
ShutdownPlatformLibrary(VOID);

VOID
NTAPI
SetPlatformTestingCallbacks(
    _In_ PWUDF_PLATFORM_TESTING_CALLBACKS Callbacks);

VOID
NTAPI
ClearPlatformTestingCallbacks(VOID);

LONG
NTAPI
PlatformUnhandledExceptionFilter(
    _In_ PEXCEPTION_POINTERS Exception);

BOOLEAN
NTAPI
PlatformSimulateUnhandledException(
    _In_ PCWSTR FullMinidumpPath);

VOID
NTAPI
SetPlatformErrorReportingCallbacks(
    _In_opt_ PVOID CheckModule,
    _In_opt_ PVOID BuildLogList);

BOOL
NTAPI
WudfIsUserDebuggerPresent(VOID);

BOOL
NTAPI
WudfIsKernelDebuggerPresent(VOID);

BOOL
NTAPI
WudfIsAnyDebuggerPresent(VOID);

VOID
NTAPI
WudfDebugBreakPoint(
    _In_ WudfBreakPointType Type);

VOID
NTAPI
WudfWaitForDebugger(
    _In_ ULONG TimeoutSeconds,
    _In_ WudfDebuggerType Type);

#ifdef __cplusplus
}
#endif
