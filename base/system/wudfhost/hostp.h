/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Private declarations for the driver host process
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winnls.h>
#include <winver.h>
#include <objbase.h>
#include <rpc.h>
#include <sddl.h>
#include <strsafe.h>
#undef WIN32_NO_STATUS

/* The framework's view of WDM comes first, the NDK only adds the ALPC types */
#include <wdmdefs.h>
#include <wdf.h>
#include <wudfhost.h>
#include <wudfpnp.h>

#define NTOS_MODE_USER
#ifndef _NTDEF_
#define _NTDEF_
#endif

typedef SHORT CSHORT;

typedef struct _CLIENT_ID
{
    HANDLE UniqueProcess;
    HANDLE UniqueThread;
} CLIENT_ID, *PCLIENT_ID;

#include <ndk/lpctypes.h>

#include <wdfplatform.h>
#include <wudflpc.h>

#if DBG
#define HOST_TRACE(...) DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL, __VA_ARGS__)
#else
#define HOST_TRACE(...) ((void)0)
#endif

/* Host internal consistency check, reported through the platform as a driver stop */
#define HOST_VERIFY(Kind, Class, Error, Message, Condition) \
    HostVerify(__FILE__, __LINE__, __FUNCTION__, (Kind), (Class), (Error), (Message), (Condition), NULL)

#define HOST_VERIFY_INTERNAL(Message, Condition) \
    HOST_VERIFY(WdfInternalError, WdfErrorClass_Undefined, 0, (Message), (Condition))

/* cmdline.cpp */

typedef struct _HOST_COMMAND_LINE
{
    PWSTR IoEventPortName;
    PWSTR SystemEventPortName;
    PWSTR IoCancelEventPortName;
    PWSTR NonStateChangingEventPortName;
    PWSTR HostGuid;
    PCWSTR LifetimeId;
    PCWSTR DeviceGroupId;
    PCWSTR ImagePath;
    ULONG DebugBreakTimeoutSeconds;
    ULONG ModuleLoadTimeoutSeconds;
    ULONG64 HostArgs;
} HOST_COMMAND_LINE, *PHOST_COMMAND_LINE;

VOID
NTAPI
HostParseCommandLine(
    _Out_ PHOST_COMMAND_LINE CommandLine,
    _In_ INT Argc,
    _In_reads_(Argc) PWSTR *Argv);

VOID
NTAPI
HostGetCustomPoolOptions(
    _In_ const HOST_COMMAND_LINE *CommandLine,
    _Out_ PWDF_CUSTOMPOOL_OPTIONS Options);

BOOLEAN
NTAPI
HostIsDevicePoolingEnabled(VOID);

/* settings.cpp */

ULONG
NTAPI
HostReadDwordSetting(
    _In_opt_ PCWSTR HostGuid,
    _In_ PCWSTR ValueName,
    _In_ ULONG DefaultValue);

VOID
NTAPI
HostBreakOnStart(
    _In_opt_ PCWSTR HostGuid,
    _In_ ULONG TimeoutSeconds);

HRESULT
NTAPI
HostGetDiagnosticsRoot(
    _Out_writes_(Cch) PWSTR Buffer,
    _In_ ULONG Cch);

BOOL
NTAPI
HostQuerySafeBootMode(
    _Out_ PULONG Mode);

BOOL
NTAPI
HostIsWin8OrLater(VOID);

VOID
NTAPI
HostConfigureObjectTracking(
    _In_opt_ PCWSTR HostGuid);

VOID
NTAPI
HostCleanupObjectTracking(VOID);

/* globals.cpp */

/* IWudfHost2 for the framework; one static instance per process */
class HostGlobalState : public IWudfHost2
{
public:
    HostGlobalState();

    HRESULT
    Initialize(VOID);

    VOID
    Shutdown(VOID);

    HRESULT STDMETHODCALLTYPE QueryInterface(_In_ REFIID Iid, _Out_ PVOID *Object) override;
    ULONG STDMETHODCALLTYPE AddRef(VOID) override;
    ULONG STDMETHODCALLTYPE Release(VOID) override;

    BOOL STDMETHODCALLTYPE IsCurrentThreadImpersonated(VOID) override;
    LPCGUID STDMETHODCALLTYPE GetLifetimeId(VOID) override;
    WUDF_BOOT_MODE STDMETHODCALLTYPE GetUmdfBootMode(VOID) override;
    IWudfIrp * STDMETHODCALLTYPE GetIrpFromListEntry(_In_ PLIST_ENTRY ListEntry) override;

private:
    ULONG m_TlsIndex;
    WUDF_BOOT_MODE m_BootMode;
};

/* A locked list of host objects: IRPs, device stacks or modules */
class HostObjectTable
{
public:
    HostObjectTable();
    ~HostObjectTable();

    HRESULT
    Initialize(VOID);

    VOID
    Lock(VOID);

    VOID
    Unlock(VOID);

    BOOLEAN
    IsEmpty(VOID);

    VOID
    Insert(
        _Inout_ PLIST_ENTRY Entry);

    VOID
    Remove(
        _Inout_ PLIST_ENTRY Entry);

    BOOLEAN
    IsInitialized(VOID)
    {
        return m_Initialized;
    }

    LIST_ENTRY m_Head;

private:
    CRITICAL_SECTION m_Lock;
    BOOLEAN m_Initialized;
};

extern HostGlobalState g_Host;
extern HostObjectTable g_IrpTable;
extern HostObjectTable g_DeviceStackTable;
extern HostObjectTable g_ModuleTable;

extern IUMDFPlatform *g_Platform;
extern IUMDFPlatformModule *g_PlatformModule;
extern IUMDFLPCInterface *g_LpcFactory;
extern GUID g_LifetimeId;
extern HOST_COMMAND_LINE g_CommandLine;
extern ULONG g_ModuleLoadTimeoutSeconds;
extern WCHAR g_SystemPath[MAX_PATH];
extern ULONG g_SystemPathCch;
extern WCHAR g_DiagnosticsRoot[MAX_PATH];
extern PWSTR g_DriverRootPath;
extern ULONG g_DriverRootPathCch;

HRESULT
NTAPI
HostLibraryInitialize(
    _In_ IUMDFPlatform *Platform);

VOID
NTAPI
HostLibraryShutdown(VOID);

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
    _In_opt_ PSTR ActiveDriver);

VOID
NTAPI
HostVerifyIrpTableEmpty(VOID);

/* waiter.cpp */

typedef
VOID
(NTAPI *PFN_HOST_WAIT_CALLBACK)(
    _In_ PVOID Context,
    _In_ IUMDFLPCConnPortInterface *Listener);

/* Runs a callback whenever a listener's port handle is signaled */
class HostWaiter
{
public:
    virtual ~HostWaiter() {}

    virtual HRESULT
    WaitOnHandle(
        _In_ HANDLE Object,
        _In_ PFN_HOST_WAIT_CALLBACK Callback,
        _In_ PVOID Context,
        _In_ IUMDFLPCConnPortInterface *Listener) = 0;

    virtual VOID
    StopWaitingOnHandle(VOID) = 0;

    virtual HRESULT
    SetMinimumThreadCount(
        _In_ ULONG Count) = 0;

    virtual VOID
    SetMaximumThreadCount(
        _In_ ULONG Count) = 0;
};

HRESULT
NTAPI
HostCreatePoolWaiter(
    _In_ ULONG MaximumThreads,
    _Out_ HostWaiter **Waiter);

HRESULT
NTAPI
HostCreateThreadWaiter(
    _In_ ULONG ThreadCount,
    _Out_ HostWaiter **Waiter);

/* lpcserver.cpp, pnp.cpp, devstack.cpp, io.cpp */

typedef enum _HOST_PORT_KIND
{
    HostPortIo = 0,
    HostPortIoCancel,
    HostPortSystem,
    HostPortNonStateChanging,
    HostPortCount
} HOST_PORT_KIND;

/* One request as the transport hands it to the host */
typedef struct _HOST_LPC_REQUEST
{
    IUMDFLPCPortInterface *Port;
    PPORT_MESSAGE PortMessage;
    MODE RequestorMode;
    ULONG MessageId;
    PWUDFMESSAGE_HEADER Body;
    USHORT BodyCb;
    PVOID ViewBase;
    SIZE_T ViewSize;
} HOST_LPC_REQUEST, *PHOST_LPC_REQUEST;

typedef
VOID
(NTAPI *PFN_HOST_PNP_HANDLER)(
    _In_ PHOST_LPC_REQUEST Request);

#define HOST_PNP_MINOR_COUNT (IRP_MN_SURPRISE_REMOVAL + 1)
#define HOST_POWER_MINOR_COUNT (IRP_MN_QUERY_POWER + 1)

/* Server side of the four reflector ports and the exit event */
class HostPortServer : public IUMDFLPCNotification
{
public:
    static HRESULT
    Create(
        _Out_ HostPortServer **Server);

    virtual ~HostPortServer();

    HRESULT
    Start(
        _In_ const HOST_COMMAND_LINE *CommandLine);

    HRESULT
    WaitForExit(VOID);

    HRESULT
    UseStaticThreadCounts(VOID);

    VOID STDMETHODCALLTYPE PortIsClosed(_In_ IUMDFLPCCommPortInterface *Port) override;

    NTSTATUS STDMETHODCALLTYPE PortIsConnected(_In_ IUMDFLPCConnPortInterface *Listener,
                                               _In_ IUMDFLPCCommPortInterface *Port,
                                               _In_opt_ PVOID ConnectionData,
                                               _In_ MODE RequestorMode) override;

    VOID STDMETHODCALLTYPE Message(_In_ IUMDFLPCPortInterface *Port,
                                   _In_ PPORT_MESSAGE Message,
                                   _In_ MODE RequestorMode,
                                   _In_ ULONG MessageId,
                                   _In_ PVOID Body,
                                   _In_ USHORT BodyCb,
                                   _In_opt_ PVOID ViewBase,
                                   _In_ SIZE_T ViewSize) override;

private:
    HostPortServer();

    typedef struct _PORT_CHANNEL
    {
        IUMDFLPC *Lpc;
        HostWaiter *Waiter;
        IUMDFLPCConnPortInterface *Listener;
    } PORT_CHANNEL;

    HRESULT
    CreateChannel(
        _In_ HOST_PORT_KIND Kind,
        _In_ ULONG MaximumThreads);

    HRESULT
    ListenOnChannel(
        _In_ HOST_PORT_KIND Kind,
        _In_opt_ PCWSTR PortName,
        _In_opt_ PSID *Sids,
        _In_ ULONG SidCount);

    HRESULT
    CreateExitEvent(VOID);

    VOID
    CommonMessage(
        _In_ PHOST_LPC_REQUEST Request);

    /* pnp.cpp */
    VOID
    InitializePnpTables(VOID);

    VOID
    OnPnpPowerIrp(
        _In_ PHOST_LPC_REQUEST Request);

    VOID
    OnIrpCompletion(
        _In_ PHOST_LPC_REQUEST Request);

    VOID
    OnPowerIrpComplete(
        _In_ PHOST_LPC_REQUEST Request);

    /* devstack.cpp */
    VOID
    OnCreateDeviceStack(
        _In_ PHOST_LPC_REQUEST Request);

    VOID
    OnAddDevice(
        _In_ PHOST_LPC_REQUEST Request);

    VOID
    OnCloseDeviceStack(
        _In_ PHOST_LPC_REQUEST Request);

    VOID
    OnDeviceNotification(
        _In_ PHOST_LPC_REQUEST Request);

    /* io.cpp */
    VOID
    OnCreate(
        _In_ PHOST_LPC_REQUEST Request);

    VOID
    OnCloseOrCleanup(
        _In_ PHOST_LPC_REQUEST Request);

    VOID
    OnIo(
        _In_ PHOST_LPC_REQUEST Request);

    VOID
    OnCancel(
        _In_ PHOST_LPC_REQUEST Request);

    PORT_CHANNEL m_Channels[HostPortCount];
    HANDLE m_ExitEvent;

    PFN_HOST_PNP_HANDLER m_PnpHandlers[HOST_PNP_MINOR_COUNT];
    PFN_HOST_PNP_HANDLER m_PowerHandlers[HOST_POWER_MINOR_COUNT];
    BOOLEAN m_PnpStateChanging[HOST_PNP_MINOR_COUNT];
    BOOLEAN m_PowerStateChanging[HOST_POWER_MINOR_COUNT];
};

VOID
NTAPI
HostReplyStatus(
    _In_ PHOST_LPC_REQUEST Request,
    _In_ NTSTATUS Status);

/* devstack.cpp */

/* A module the stack runs; D1 loads it, until then it only answers ADD_DEVICE */
typedef struct _HOST_MODULE
{
    LIST_ENTRY Link;
    ULONG MinorVersion;
    WCHAR ImagePath[ANYSIZE_ARRAY];
} HOST_MODULE, *PHOST_MODULE;

/* One device stack; its address is the devnode context the reflector sends back */
typedef struct _HOST_DEVICE_STACK
{
    LIST_ENTRY Link;
    ULONG DebugModeFlags;
    BOOLEAN IsLegacyStack;
    BOOLEAN Added;
    USHORT MarshallersNeeded;
    PVOID KernelDevice;
    PWSTR PdoName;
    PWSTR ControlName;
    LIST_ENTRY Modules;
    ULONG ModuleCount;
} HOST_DEVICE_STACK, *PHOST_DEVICE_STACK;

BOOLEAN
NTAPI
HostIsDeviceStackAdded(
    _In_opt_ WUDF_DEVNODE_CONTEXT Context);

VOID
NTAPI
HostFreeDeviceStacks(VOID);

/* loader.cpp */

ULONG
NTAPI
HostCheckForIfrInformation(
    _In_opt_ PWSTR ServiceName,
    _Inout_ PWSTR ImagePath);

HRESULT
NTAPI
HostSearchForMatchingIfrInformation(
    _In_ PWSTR ImagePath,
    _Out_ PUSHORT NumberOfLogs,
    _Out_ PUSHORT SizeOfHeader,
    _Out_ PVOID *LogInformation,
    _Out_ PVOID *LogHeader);
