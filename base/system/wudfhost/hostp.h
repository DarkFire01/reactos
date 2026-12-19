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

/* loader.cpp */

#include <wudfbind.h>

typedef struct _HOST_LOADED_MODULE HOST_LOADED_MODULE, *PHOST_LOADED_MODULE;

/* Framework entry points handed to the host by FxFrameworkEntryUm through RegisterLibrary */
typedef
NTSTATUS
(NTAPI *PFN_HOST_LIBRARY_COMMISSION)(VOID);

typedef
NTSTATUS
(NTAPI *PFN_HOST_LIBRARY_REGISTER_CLIENT)(
    _In_ PWDF_BIND_INFO BindInfo,
    _Out_ PVOID **ComponentGlobals,
    _Inout_ PVOID *Context);

typedef
NTSTATUS
(NTAPI *PFN_HOST_LIBRARY_UNREGISTER_CLIENT)(
    _In_ PWDF_BIND_INFO BindInfo,
    _In_ PVOID *ComponentGlobals);

/* Same layout as the open source WDF loader record */
struct _WDF_LIBRARY_INFO
{
    ULONG Size;
    PFN_HOST_LIBRARY_COMMISSION LibraryCommission;
    PFN_HOST_LIBRARY_COMMISSION LibraryDecommission;
    PFN_HOST_LIBRARY_REGISTER_CLIENT LibraryRegisterClient;
    PFN_HOST_LIBRARY_UNREGISTER_CLIENT LibraryUnregisterClient;
    WDF_VERSION Version;
};

/* Client record the framework expects behind the register client context */
typedef struct _HOST_CLIENT_INFO
{
    ULONG Size;
    PUNICODE_STRING RegistryPath;
} HOST_CLIENT_INFO, *PHOST_CLIENT_INFO;

#define HOST_DRIVER_DISPATCH_COUNT 0x1C

typedef struct _DRIVER_OBJECT_UM DRIVER_OBJECT_UM, *PDRIVER_OBJECT_UM;

typedef
NTSTATUS
(NTAPI *PFN_HOST_DRIVER_ADD_DEVICE)(
    _In_ PDRIVER_OBJECT_UM DriverObject,
    _In_opt_ PVOID Context,
    _In_ PWUDF_DRIVER_LOAD_CONTEXT LoadContext,
    _In_ PCWSTR KernelDeviceName,
    _In_opt_ HKEY PdoKey,
    _In_ PCWSTR ServiceName,
    _In_ PCWSTR InstanceId,
    _In_ ULONG DriverId);

typedef
VOID
(NTAPI *PFN_HOST_DRIVER_UNLOAD)(
    _In_ PDRIVER_OBJECT_UM DriverObject);

/* The framework's 2.x driver object, laid out as the framework sources define it */
struct _DRIVER_OBJECT_UM
{
    ULONG Size;
    ULONG Flags;
    UNICODE_STRING DriverName;
    PVOID FxDriver;
    PWUDF_DRIVER_LOAD_CONTEXT DriverLoadContext;
    TP_CALLBACK_ENVIRON ThreadPoolEnv;
    PTP_CLEANUP_GROUP ThreadPoolGroup;
    LONG IfrSequenceNumber;
    PFN_HOST_DRIVER_ADD_DEVICE AddDevice;
    PFN_HOST_DRIVER_UNLOAD DriverUnload;
    PVOID MajorFunction[HOST_DRIVER_DISPATCH_COUNT];
};

#ifdef _WIN64
C_ASSERT(FIELD_OFFSET(DRIVER_OBJECT_UM, DriverLoadContext) == 0x20);
C_ASSERT(FIELD_OFFSET(DRIVER_OBJECT_UM, ThreadPoolGroup) == 0x70);
C_ASSERT(FIELD_OFFSET(DRIVER_OBJECT_UM, AddDevice) == 0x80);
C_ASSERT(sizeof(DRIVER_OBJECT_UM) == 0x170);
#endif

HRESULT
NTAPI
HostLoadDriver(
    _In_ PWUDF_DRIVER_LOAD_CONTEXT LoadContext,
    _In_ PCWSTR ImagePath,
    _In_ PCWSTR ServiceName,
    _Out_ PHOST_LOADED_MODULE *Module);

NTSTATUS
NTAPI
HostCallAddDevice(
    _In_ PHOST_LOADED_MODULE Module,
    _In_ PWUDF_DRIVER_LOAD_CONTEXT LoadContext,
    _In_ PCWSTR KernelDeviceName,
    _In_opt_ HKEY PdoKey,
    _In_ PCWSTR ServiceName,
    _In_ PCWSTR InstanceId,
    _In_ ULONG DriverId);

VOID
NTAPI
HostGetModuleVersion(
    _In_ PHOST_LOADED_MODULE Module,
    _Out_ PUMDF_VERSION_DATA Version);

VOID
NTAPI
HostReleaseModule(
    _In_ PHOST_LOADED_MODULE Module);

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

/* devstack.cpp */

/* A module the stack runs: a DriverList entry or a class extension one of them names */
typedef struct _HOST_MODULE
{
    LIST_ENTRY Link;
    ULONG MinorVersion;
    BOOLEAN IsDriver;
    PWSTR ServiceName;
    PHOST_LOADED_MODULE Loaded;
    WCHAR ImagePath[ANYSIZE_ARRAY];
} HOST_MODULE, *PHOST_MODULE;

class HostStackObject;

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
    HANDLE ControlHandles[2];
    PWSTR InstanceId;
    HKEY PdoKey;
    LIST_ENTRY Modules;
    ULONG ModuleCount;
    HostStackObject *Object;
} HOST_DEVICE_STACK, *PHOST_DEVICE_STACK;

BOOLEAN
NTAPI
HostIsDeviceStackAdded(
    _In_opt_ WUDF_DEVNODE_CONTEXT Context);

HostStackObject *
NTAPI
HostReferenceStackObject(
    _In_opt_ WUDF_DEVNODE_CONTEXT Context);

VOID
NTAPI
HostCloseControlHandles(
    _Inout_ PHOST_DEVICE_STACK Stack);

VOID
NTAPI
HostFreeDeviceStacks(VOID);

/* hoststack.cpp */

class HostDeviceObject;

/* IWudfDeviceStack2 for the framework; one per device stack */
class HostStackObject : public IWudfDeviceStack2
{
public:
    static HRESULT
    Create(
        _In_ PHOST_DEVICE_STACK Stack,
        _Out_ HostStackObject **Object);

    VOID
    SetMinDriverVersion(
        _In_ const UMDF_VERSION_DATA *Version);

    IWudfDevice *
    GetTopDevice(VOID)
    {
        return m_TopDevice;
    }

    BOOLEAN
    HasDevices(VOID)
    {
        return m_TopDevice != NULL;
    }

    PHOST_DEVICE_STACK
    GetHostStack(VOID)
    {
        return m_Stack;
    }

    /* IUnknown */
    HRESULT STDMETHODCALLTYPE QueryInterface(_In_ REFIID Iid, _Out_ PVOID *Object) override;
    ULONG STDMETHODCALLTYPE AddRef(VOID) override;
    ULONG STDMETHODCALLTYPE Release(VOID) override;

    /* IWudfDeviceStack */
    HRESULT STDMETHODCALLTYPE CreateDevice(_In_ ULONG DriverId, _In_ IFxMessageDispatch *Dispatch, _Out_ IWudfDevice **Device) override;
    HRESULT STDMETHODCALLTYPE AttachDevice(_In_ IWudfDevice *Device, _Out_ IWudfDevice **AttachedTo) override;
    HRESULT STDMETHODCALLTYPE DetachDevice(_In_ IWudfDevice *Device) override;
    HRESULT STDMETHODCALLTYPE CreateWdfFile(_In_ IWudfDevice *Device, _In_ IWudfDevice *RelatedDevice, _In_opt_ PCWSTR FileName, _Out_ IWudfFile **File) override;
    HRESULT STDMETHODCALLTYPE CreateWdfFileForOpenHandle(_In_ IWudfDevice *Device, _In_ IWudfDevice *RelatedDevice, _In_ HANDLE Handle, _Out_ IWudfFile **File) override;
    VOID STDMETHODCALLTYPE CloseFile(_In_ IWudfFile *File) override;
    HRESULT STDMETHODCALLTYPE AllocateIoIrp(_In_ IWudfDevice *Device, _In_ ULONG StackSize, _Out_ IWudfIoIrp **Irp) override;
    HRESULT STDMETHODCALLTYPE CreateDeviceInterface(_In_ LPCGUID InterfaceGuid, _In_opt_ PCWSTR ReferenceString) override;
    HRESULT STDMETHODCALLTYPE SetDeviceInterfaceState(_In_ LPCGUID InterfaceGuid, _In_opt_ PCWSTR ReferenceString, _In_ BOOL Enable) override;
    HRESULT STDMETHODCALLTYPE CreateSymbolicLink(_In_ PCWSTR SymbolicLink, _In_opt_ PCWSTR ReferenceString) override;
    VOID STDMETHODCALLTYPE RegisterMultiTransportDispatcher(_In_ IFxMessageDispatch *Dispatch) override;
    HRESULT STDMETHODCALLTYPE RegisterRemoteInterfaceNotification(_In_ IFxMessageDispatch *Dispatch, _In_ LPCGUID InterfaceGuid, _In_ BOOL IncludeExisting) override;
    HRESULT STDMETHODCALLTYPE PostEvent(_In_ REFGUID EventGuid, _In_ WDF_EVENT_TYPE EventType, _In_reads_bytes_opt_(DataCb) PUCHAR Data, _In_ ULONG DataCb) override;
    VOID STDMETHODCALLTYPE InvalidateDeviceState(VOID) override;
    VOID STDMETHODCALLTYPE SetPowerState(_In_ ULONG PowerStateType, _In_ ULONG PowerState, _Out_opt_ PULONG PreviousState) override;
    HRESULT STDMETHODCALLTYPE RequestPowerIrp(_In_ UCHAR MinorFunction, _In_ POWER_STATE PowerState, _In_ PFN_WUDF_POWER_COMPLETION Completion, _In_opt_ PVOID Context) override;
    WUDF_DISPATCHER_TYPE STDMETHODCALLTYPE GetDispatcherType(VOID) override;
    HRESULT STDMETHODCALLTYPE SaveIdleState(_In_ BOOL Enabled) override;
    HRESULT STDMETHODCALLTYPE RetrieveIdleState(_Out_ BOOL *Enabled) override;
    HRESULT STDMETHODCALLTYPE CreateRegistryEntry(_In_ UMINT::PWDF_PROPERTY_STORE_ROOT Root, _In_ UMINT::WDF_PROPERTY_STORE_RETRIEVE_FLAGS Flags, _In_ REGSAM DesiredAccess, _In_opt_ PCWSTR SubkeyPath, _Out_ HKEY *Key, _Out_opt_ UMINT::WDF_PROPERTY_STORE_DISPOSITION *Disposition) override;
    VOID STDMETHODCALLTYPE GetDeviceStackPreferredTransferMode(_Out_ UMINT::WDF_DEVICE_IO_BUFFER_RETRIEVAL *RetrievalMode, _Out_ UMINT::WDF_DEVICE_IO_TYPE *ReadWritePreference, _Out_ UMINT::WDF_DEVICE_IO_TYPE *IoctlPreference) override;
    HRESULT STDMETHODCALLTYPE GetStackCapabilities(_Out_ PSTACK_DEVICE_CAPABILITIES Capabilities) override;
    VOID STDMETHODCALLTYPE SetD3ColdSupport(_In_ BOOLEAN Enable) override;
    BOOL STDMETHODCALLTYPE InitializeUsbSS(VOID) override;
    VOID STDMETHODCALLTYPE SubmitUsbIdleNotification(_In_ PUSB_IDLE_CALLBACK_INFO CallbackInfo, _In_ PFN_WUDF_COMPLETION_ROUTINE Completion, _In_opt_ PVOID Context) override;
    VOID STDMETHODCALLTYPE CancelUsbSS(VOID) override;
    VOID STDMETHODCALLTYPE SignalUsbSSCallbackProcessingComplete(VOID) override;
    BOOL STDMETHODCALLTYPE UpdateIdleWakeWmiInstance(_In_ WmiIdleWakeInstanceUpdate Update) override;
    HKEY STDMETHODCALLTYPE GetDeviceRegistryKey(VOID) override;
    IWudfDevice * STDMETHODCALLTYPE GetPPO(VOID) override;
    VOID STDMETHODCALLTYPE SetPPO(_In_opt_ IWudfDevice *Device) override;
    HRESULT STDMETHODCALLTYPE RegisterTargetDeviceNotification(_In_ IWudfTargetCallbackDeviceChange *Callback, _In_ HANDLE Target, _Out_ PULONG64 Context) override;
    HRESULT STDMETHODCALLTYPE UnregisterTargetDeviceNotification(_In_ ULONG64 Context) override;
    ULONG64 STDMETHODCALLTYPE GetNextRemoteInterfaceID(VOID) override;
    HRESULT STDMETHODCALLTYPE CreateRemoteDispatcher(_Out_ IWudfIoDispatcher **IoDispatcher, _Out_ IWudfRemoteDispatcher **RemoteDispatcher) override;
    PUMDF_VERSION_DATA STDMETHODCALLTYPE GetMinDriverVersion(VOID) override;
    BOOL STDMETHODCALLTYPE ShouldPreserveIrpCompletionStatusCompatibility(VOID) override;
    BOOL STDMETHODCALLTYPE IsNullFileObjectSupportEnabled(VOID) override;
    HRESULT STDMETHODCALLTYPE MapIoSpace(_In_ PHYSICAL_ADDRESS PhysicalAddress, _In_ SIZE_T NumberOfBytes, _In_ MEMORY_CACHING_TYPE CacheType, _Out_ PVOID *PseudoBaseAddress, _Out_ PVOID *UsermodeBaseAddress) override;
    VOID STDMETHODCALLTYPE UnmapIoSpace(_In_ PVOID PseudoBaseAddress, _In_ SIZE_T NumberOfBytes) override;
    VOID STDMETHODCALLTYPE ReadFromHardware(_In_ UMINT::WDF_DEVICE_HWACCESS_TARGET_TYPE Type, _In_ UMINT::WDF_DEVICE_HWACCESS_TARGET_SIZE Size, _In_ PVOID Register, _Out_opt_ PULONG64 Value, _Out_opt_ PVOID Buffer, _In_ ULONG Count) override;
    VOID STDMETHODCALLTYPE WriteToHardware(_In_ UMINT::WDF_DEVICE_HWACCESS_TARGET_TYPE Type, _In_ UMINT::WDF_DEVICE_HWACCESS_TARGET_SIZE Size, _In_ PVOID Register, _In_ ULONG64 Value, _In_opt_ PVOID Buffer, _In_ ULONG Count) override;
    HRESULT STDMETHODCALLTYPE InitializeInterrupt(_In_ WUDF_INTERRUPT_CONTEXT InterruptContext, _In_ HANDLE Event, _In_ CM_SHARE_DISPOSITION ShareVector, _Out_ RD_INTERRUPT_CONTEXT *RdInterruptContext) override;
    HRESULT STDMETHODCALLTYPE ControlInterrupt(_In_ RD_INTERRUPT_CONTEXT RdInterruptContext, _In_ InterruptControlType ControlType) override;
    HRESULT STDMETHODCALLTYPE AssignInterruptResources(_In_ RD_INTERRUPT_CONTEXT RdInterruptContext, _In_ PCM_PARTIAL_RESOURCE_DESCRIPTOR Raw, _In_ PCM_PARTIAL_RESOURCE_DESCRIPTOR Translated, _In_ PWDF_INTERRUPT_INFO InterruptInfo, _In_ BOOLEAN PassiveHandling) override;
    HRESULT STDMETHODCALLTYPE AcknowledgeInterrupt(_In_ RD_INTERRUPT_CONTEXT RdInterruptContext, _In_ BOOLEAN Claimed) override;
    HRESULT STDMETHODCALLTYPE SetInterruptPolicy(_In_ RD_INTERRUPT_CONTEXT RdInterruptContext, _In_ WDF_INTERRUPT_POLICY Policy, _In_ WDF_INTERRUPT_PRIORITY Priority, _In_ PGROUP_AFFINITY TargetProcessorSet) override;
    HRESULT STDMETHODCALLTYPE SetUnifiedPropertyData(_In_ UMINT::PWDF_PROPERTY_STORE_ROOT Root, _In_ const DEVPROPKEY *PropertyKey, _In_ LCID Lcid, _In_ ULONG Flags, _In_ DEVPROPTYPE Type, _In_ ULONG BufferCb, _In_opt_ PVOID Buffer) override;
    HRESULT STDMETHODCALLTYPE GetUnifiedPropertyData(_In_ UMINT::PWDF_PROPERTY_STORE_ROOT Root, _In_ const DEVPROPKEY *PropertyKey, _In_ LCID Lcid, _In_ ULONG Flags, _In_ ULONG BufferCb, _Out_ DEVPROPTYPE *Type, _Out_ PULONG RequiredCb, _Out_opt_ PVOID Buffer) override;
    VOID STDMETHODCALLTYPE SetHidInterfaceSupport(VOID) override;
    HRESULT STDMETHODCALLTYPE HidNotifyPresence(_In_ BOOLEAN IsPresent) override;
    VOID STDMETHODCALLTYPE GetPdoProperties(_Out_opt_ PCWSTR *DeviceInstanceId, _Out_opt_ PCWSTR *HardwareIds, _Out_opt_ PCWSTR *CompatibleIds, _Out_opt_ PCWSTR *DriverKeyName) override;

    /* IWudfDeviceStack2 */
    HRESULT STDMETHODCALLTYPE GetInterfaceSymbolicLink(_In_ LPCGUID InterfaceGuid, _In_opt_ PCWSTR ReferenceString, _Out_ PCWSTR *SymbolicLink) override;
    HRESULT STDMETHODCALLTYPE PoFxRegisterDevice(_In_ ULONG64 DeviceFlags, _In_ BOOLEAN DirectedPowerTransitionEnabled) override;
    VOID STDMETHODCALLTYPE PoFxUnregisterDevice(VOID) override;
    VOID STDMETHODCALLTYPE PoFxStartDevicePowerManagement(VOID) override;
    VOID STDMETHODCALLTYPE PoFxIdleComponent(VOID) override;
    VOID STDMETHODCALLTYPE PoFxActivateComponent(VOID) override;
    VOID STDMETHODCALLTYPE PoFxCompleteDevicePowerNotRequired(VOID) override;
    VOID STDMETHODCALLTYPE PoFxReportDevicePoweredOn(VOID) override;
    VOID STDMETHODCALLTYPE PoFxSetDeviceIdleTimeout(_In_ ULONG64 IdleTimeout) override;
    VOID STDMETHODCALLTYPE PoFxSimulateDevicePowerRequiredInReflector(VOID) override;
    HRESULT STDMETHODCALLTYPE AllocateIfrMemory(_In_ PCWSTR ServiceName, _In_ ULONG BufferSizeInPages, _In_ BOOL IsDriverIfr, _In_ BOOL ReuseExisting, _Out_ PVOID *Buffer, _Out_ PULONG BufferCb) override;
    HRESULT STDMETHODCALLTYPE OpenUSBCommunicationChannel(_In_ IWudfDevice *Device, _In_ IWudfDevice *RelatedDevice, _Out_ IWudfFile **File) override;
    HRESULT STDMETHODCALLTYPE UpdateProcessKeepAliveCount(_In_ IWudfFile *File, _In_ BOOL Increment) override;
    HRESULT STDMETHODCALLTYPE ReenumerateSelf(VOID) override;
    HRESULT STDMETHODCALLTYPE CreateDevice2(_In_ ULONG DriverId, _In_ IFxMessageDispatch *Dispatch, _In_ ULONG DeviceExtensionSize, _Out_ IWudfDevice2 **Device) override;
    HRESULT STDMETHODCALLTYPE ConnectInterrupt(_In_ RD_INTERRUPT_CONTEXT RdInterruptContext, _Out_ PBOOLEAN IsConnectingOrConnected) override;
    HRESULT STDMETHODCALLTYPE GetDeviceDirectory(_Out_ PCWSTR *Directory) override;
    HRESULT STDMETHODCALLTYPE GetDriverDataDirectory(_In_ PCWSTR ServiceName, _Out_ PCWSTR *Directory) override;
    VOID STDMETHODCALLTYPE PoFxCompleteDirectedPowerDown(VOID) override;
    HRESULT STDMETHODCALLTYPE DmaAction(_In_ PDMA_INPUT_PARAMS Input, _Out_ PDMA_OUTPUT_PARAMS Output) override;
    VOID STDMETHODCALLTYPE SetAlignmentRequirement(_In_ ULONG AlignmentRequirement) override;
    ULONG STDMETHODCALLTYPE GetAlignmentRequirement(VOID) override;
    HRESULT STDMETHODCALLTYPE QueryForInterface(_In_ ULONG InterfaceType, _In_opt_ PVOID InterfaceSpecificData, _In_ ULONG InterfaceSize, _Inout_ struct _INTERFACE *Interface) override;

private:
    HostStackObject(
        _In_ PHOST_DEVICE_STACK Stack);

    ~HostStackObject();

    LONG m_References;
    PHOST_DEVICE_STACK m_Stack;
    IWudfDevice *m_TopDevice;
    IWudfDevice *m_PPO;
    UMDF_VERSION_DATA m_MinDriverVersion;
    BOOLEAN m_HaveDriverVersion;
    ULONG m_AlignmentRequirement;
    PWSTR m_HardwareIds;
    PWSTR m_CompatibleIds;
    PWSTR m_DriverKeyName;
};

HRESULT
NTAPI
HostSendToControl(
    _In_ HANDLE Control,
    _In_ ULONG IoControlCode,
    _In_reads_bytes_opt_(InputCb) PVOID Input,
    _In_ ULONG InputCb,
    _Out_writes_bytes_opt_(OutputCb) PVOID Output,
    _In_ ULONG OutputCb);

/* irp.cpp */

#include "hostirp.h"
