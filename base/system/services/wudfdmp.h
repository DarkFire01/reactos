/*
 * PROJECT:     ReactOS Service Control Manager
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Private declarations for the user mode driver framework driver manager
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <objbase.h>
#include <rpc.h>
#include <winver.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <userenv.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>

#define NTOS_MODE_USER
#include <ndk/rtlfuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/lpctypes.h>

#include <strsafe.h>

#include <wdfplatform.h>
#include <wudflpc.h>

#include "wudfdm.h"
#include "wudfdmpolicy.h"

/* Most device stacks one host may hold */
#define WUDFDM_MAX_DEVICE_STACKS 3

/* Values used when the WUDF key leaves a setting out */
#define WUDFDM_DEFAULT_POOL_RESTART_LIMIT 1
#define WUDFDM_DEFAULT_DEVICE_RESTART_LIMIT 5
#define WUDFDM_DEFAULT_MIN_RUN_TIME_SECONDS 1800
#define WUDFDM_DEFAULT_HOST_SHARING 2
#define WUDFDM_DEFAULT_HOST_TIMEOUT_SECONDS 60

/* Reflector connections the driver manager keeps, one per client identifier */
#define WUDFDM_CLIENT_SLOTS 2

/* Body of the reply object kept on each reflector connection */
#define WUDFDM_REPLY_BODY_SIZE 0x10

/* kb only: how long deferred start waits for the Plug and Play service */
#define WUDFDM_PNP_WAIT_SECONDS 300

/* Host GUID every companion devnode uses unless its service names one */
#define WUDFDM_COMPANION_HOST_GUID L"{2c0a6c48-3046-7713-a07b-18ab5d813333}"

/* Connect retry to a new host's SystemEvent port: first wait and cap, in ms */
#define WUDFDM_CONNECT_FIRST_WAIT_MS 10
#define WUDFDM_CONNECT_MAX_WAIT_MS 5000

/* Restart of a failed device waits this long for its devnode to show the problem */
#define WUDFDM_RESTART_POLLS 30
#define WUDFDM_RESTART_POLL_MS 100

/* Host port names are this long at most, terminator included */
#define WUDFDM_PORT_NAME_CCH 128

/* Ports every host listens on, in the order WdfProcess keeps them */
typedef enum _DM_HOST_PORT
{
    DmHostPortIoEvent = 0,
    DmHostPortIoCancel,
    DmHostPortSystemEvent,
    DmHostPortNonStateChanging,
    DmHostPortCount
} DM_HOST_PORT;

/* One entry of a devnode's DriverList, read from WUDF\Services\<name> */
typedef struct _DM_DRIVER_SERVICE
{
    PWSTR Name;
    PWSTR HostGuid;
    PWSTR ImagePath;
    PCWSTR BinaryName;
    ULONG MajorVersion;
    ULONG MinorVersion;
    ULONG ServiceType;
} DM_DRIVER_SERVICE, *PDM_DRIVER_SERVICE;

typedef HRESULT (NTAPI *PFN_WUDFDM_GET_PLATFORM)(WdfComponentType,
                                                 PCWSTR,
                                                 BOOL,
                                                 BOOL,
                                                 PWDF_CUSTOMPOOL_OPTIONS,
                                                 PCWSTR,
                                                 PCWSTR,
                                                 const GUID *,
                                                 IUMDFPlatform **);
typedef HRESULT (NTAPI *PFN_WUDFDM_INIT_PLATFORM)(IUMDFPlatform *);
typedef VOID (NTAPI *PFN_WUDFDM_SHUTDOWN_PLATFORM)(VOID);
typedef NTSTATUS (NTAPI *PFN_WUDFDM_GET_LPC)(IUMDFLPCInterface **);

extern "C"
NTSYSCALLAPI
NTSTATUS
NTAPI
NtQueryLicenseValue(
    _In_ PUNICODE_STRING ValueName,
    _Out_opt_ PULONG Type,
    _Out_writes_bytes_to_opt_(DataSize, *ResultDataSize) PVOID Data,
    _In_ ULONG DataSize,
    _Out_ PULONG ResultDataSize);

/* Objects of the driver manager come from the process heap, zeroed */
class DmHeapObject
{
public:
    static
    PVOID
    operator new(
        _In_ size_t Size);

    static
    VOID
    operator delete(
        _In_opt_ PVOID Memory);
};

class DrvMgrNotification : public IUMDFLPCNotification, public DmHeapObject
{
public:
    DrvMgrNotification(VOID);
    ~DrvMgrNotification(VOID);

    NTSTATUS
    Initialize(
        _In_ IUMDFLPCInterface *LpcInterface,
        _In_opt_ PCWSTR PortName);

    VOID
    MarkForDelete(VOID);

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
    static
    DWORD
    WINAPI
    WorkerThreadStart(
        _In_ PVOID Context);

    VOID
    WorkerThread(VOID);

    BOOLEAN
    ControlObjectName(
        _In_ PWDFPROCMGMT_MESSAGE_CONTROL_OBJECT_NAME Request,
        _In_ IUMDFLPCPortInterface *Port,
        _In_ IUMDFLPCReply *Reply,
        _In_ ULONG MessageId,
        _In_opt_ PVOID ViewBase,
        _In_ SIZE_T ViewSize);

    BOOLEAN
    QueryProcess(
        _In_ PWDFPROCMGMT_MESSAGE_QUERY_PROCESS Request,
        _In_ IUMDFLPCPortInterface *Port,
        _In_ IUMDFLPCReply *Reply,
        _In_ ULONG MessageId,
        _In_opt_ PVOID ViewBase,
        _In_ SIZE_T ViewSize);

    BOOLEAN
    OpenProcess(
        _In_ PWDFPROCMGMT_MESSAGE_OPEN_PROCESS Request,
        _In_ IUMDFLPCPortInterface *Port,
        _In_ IUMDFLPCReply *Reply,
        _In_ ULONG MessageId,
        _In_opt_ PVOID ViewBase,
        _In_ SIZE_T ViewSize);

    BOOLEAN
    CloseProcess(
        _In_ PWDFPROCMGMT_MESSAGE_CLOSE_PROCESS Request,
        _In_ IUMDFLPCPortInterface *Port,
        _In_ IUMDFLPCReply *Reply,
        _In_ ULONG MessageId);

    static
    VOID
    DropPortReply(
        _In_ IUMDFLPCPortInterface *Port);

    CRITICAL_SECTION m_Lock;
    BOOLEAN m_LockReady;
    BOOLEAN m_Deleting;
    IUMDFLPCInterface *m_LpcInterface;
    IUMDFLPC *m_Lpc;
    IUMDFLPCConnPortInterface *m_Listener;
    IUMDFLPCCommPortInterface *m_Clients[WUDFDM_CLIENT_SLOTS];
    HANDLE m_Thread;
    HANDLE m_StopEvent;
    HANDLE m_ListenerHandle;

public:
    NTSTATUS
    ConnectToHost(
        _In_ PCWSTR PortName,
        _In_ HANDLE HostProcessId,
        _Out_ IUMDFLPCCommPortInterface **Port);

    NTSTATUS
    SetAccessControl(
        _In_ HANDLE Process,
        _In_ PWSTR PortName);
};

class DmHostProcess;

/* A device whose function driver runs in a host, keyed by PDO name */
class DmDevNode : public DmHeapObject
{
public:
    DmDevNode(
        _In_ WUDF_SERVICE_TYPE ServiceType,
        _In_ ULONG DefaultTimeoutSeconds);

    ~DmDevNode(VOID);

    NTSTATUS
    Initialize(
        _In_ PCWSTR PdoName,
        _In_opt_ PCWSTR KernelServiceName);

    ULONG AddRef(VOID);
    ULONG Release(VOID);

    BOOLEAN
    Matches(
        _In_ PCWSTR PdoName,
        _In_ WUDF_SERVICE_TYPE ServiceType,
        _In_opt_ PCWSTR KernelServiceName) const;

    BOOLEAN IsCompanion(VOID) const;
    BOOLEAN IsCurrentlyPooled(VOID) const;

    NTSTATUS
    SetDefaultProcessSharing(
        _In_ ULONG SharingMode);

    VOID ApplyPoolPolicyOverrides(VOID);
    NTSTATUS LoadProcess(VOID);
    VOID UnloadProcess(VOID);
    VOID UpdateRestartParameters(VOID);

    LIST_ENTRY m_Link;
    BOOLEAN m_Listed;
    PWSTR m_PdoName;
    PWSTR m_KernelServiceName;
    PWSTR m_InstanceId;
    WUDF_SERVICE_TYPE m_ServiceType;
    ULONG m_DriverCount;
    PDM_DRIVER_SERVICE m_Drivers;
    PCWSTR m_HostGuid;
    ULONG m_HostTimeoutSeconds;
    ULONG m_SharingEnabled;
    ULONG m_HostPriority;
    PWSTR m_DeviceGroupId;
    PWSTR m_Group;
    BOOLEAN m_LeftPool;
    BOOLEAN m_RestartInOwnProcess;
    ULONG m_TagFlags;
    ULONG m_DebugFlags;
    ULONG m_UnhandledExceptionMode;
    ULONG m_DumpMode;
    ULONG m_RestartCount;
    ULONGLONG m_LastRestartTick;
    DmHostProcess *m_Process;

private:
    NTSTATUS
    FindDeviceInfo(
        _Out_ HDEVINFO *List,
        _Out_ PSP_DEVINFO_DATA Device);

    BOOLEAN
    LoadRegistrySettings(
        _In_ HDEVINFO List,
        _In_ PSP_DEVINFO_DATA Device);

    BOOLEAN
    LoadDriverServices(VOID);

    VOID
    GrantHostKeyAccess(
        _In_ HDEVINFO List,
        _In_ PSP_DEVINFO_DATA Device);

    LONG m_References;
    PWSTR m_DriverList;
};

/* A running WUDFHost.exe and the four ports it listens on */
class DmHostProcess : public DmHeapObject
{
public:
    DmHostProcess(
        _In_ DmDevNode *Owner,
        _In_ ULONG HostPriority,
        _In_ ULONG TimeoutSeconds);

    ~DmHostProcess(VOID);

    NTSTATUS
    Launch(
        _In_ PCWSTR HostGuid,
        _In_opt_ PCWSTR Group,
        _In_ ULONGLONG HostArgument,
        _In_ BOOLEAN WaitForever);

    ULONG AddRef(VOID);
    ULONG Release(VOID);

    BOOLEAN
    Matches(
        _In_ DmDevNode *DevNode,
        _In_opt_ PCWSTR Group) const;

    BOOLEAN
    Terminate(
        _Inout_ PWUDF_PROBLEM Problem);

    VOID
    Shutdown(VOID);

    LIST_ENTRY m_Link;
    BOOLEAN m_Listed;
    volatile BOOLEAN m_Dying;
    DmDevNode *m_Owner;
    PWSTR m_HostGuid;
    PWSTR m_Group;
    UUID m_LifetimeId;
    PWSTR m_ImagePath;
    PROCESS_INFORMATION m_Info;
    ULONG m_TimeoutSeconds;
    ULONG m_HostPriority;
    WCHAR m_PortNames[DmHostPortCount][WUDFDM_PORT_NAME_CCH];
    IUMDFLPCCommPortInterface *m_SystemEventPort;
    LONG m_DebugDevNodes;
    ULONG m_DevNodeCount;

private:
    NTSTATUS
    LoadRegistrySettings(
        _In_ PCWSTR HostGuid);

    NTSTATUS
    CreatePortNames(VOID);

    NTSTATUS
    WaitForSystemEventPort(
        _In_ BOOLEAN WaitForever);

    VOID
    LoadHostProfile(VOID);

    static
    VOID
    CALLBACK
    HostExited(
        _In_opt_ PVOID Context,
        _In_ BOOLEAN TimedOut);

    LONG m_References;
    HANDLE m_Token;
    HANDLE m_Profile;
    PSID m_HostSid;
    HANDLE m_ExitWait;
    BOOLEAN m_Terminated;
};

class WudfDriverManager : public DmHeapObject
{
public:
    WudfDriverManager(VOID);
    ~WudfDriverManager(VOID);

    DWORD
    Initialize(
        _In_opt_ PCWSTR PortName);

    VOID
    MarkForDelete(VOID);

    BOOLEAN
    SetControlObject(
        _In_reads_(NameCch) PCWSTR Name,
        _In_ SIZE_T NameCch,
        _In_ WUDF_SERVICE_TYPE ServiceType);

    BOOLEAN
    IsDeleting(VOID) const
    {
        return m_Deleting;
    }

    NTSTATUS
    DeviceArrival(
        _In_ PCWSTR PdoName,
        _In_ WUDF_SERVICE_TYPE ServiceType,
        _In_opt_ PCWSTR KernelServiceName,
        _Out_opt_ PBOOLEAN Created,
        _Outptr_ class DmDevNode **DevNode);

    VOID
    DeviceRemoval(
        _In_ class DmDevNode *DevNode);

    NTSTATUS
    FindOrLaunchHost(
        _In_ class DmDevNode *DevNode,
        _Outptr_ class DmHostProcess **Process);

    VOID
    UnlinkHost(
        _In_ class DmHostProcess *Process);

    VOID
    DetachHost(
        _In_ class DmHostProcess *Process);

    BOOLEAN
    HoldsDevNode(
        _In_opt_ PVOID Cookie);

    BOOLEAN
    PostRestartDevice(
        _In_ class DmDevNode *DevNode);

    BOOLEAN
    SetRdProcessId(
        _In_ class DmHostProcess *Process,
        _In_ class DmDevNode *DevNode);

    VOID ReloadDebugMode(VOID);

    ULONG
    DebugModeForBinary(
        _In_ PCWSTR BinaryName);

    BOOLEAN TryEnterOpenProcess(VOID);
    VOID LeaveOpenProcess(VOID);

    ULONG HostDefaultTimeout(VOID) const { return m_HostDefaultTimeoutSeconds; }
    ULONG NumDeviceStacksMax(VOID) const { return m_NumDeviceStacksMax; }
    ULONG PoolRestartLimit(VOID) const { return m_PoolRestartLimit; }
    ULONG DeviceRestartLimit(VOID) const { return m_DeviceRestartLimit; }
    ULONGLONG MinRunTimeMs(VOID) const { return m_MinRunTimeMs; }
    BOOLEAN RestartInOwnProcessByDefault(VOID) const { return m_RestartInOwnProcessByDefault; }
    PCWSTR DefaultHostProcessGuid(VOID) const { return m_DefaultHostProcessGuid; }
    IUMDFLPCInterface *LpcInterface(VOID) const { return m_LpcInterface; }
    DrvMgrNotification *Notification(VOID) const { return m_Notification; }

private:
    static
    VOID
    CALLBACK
    RestartFailedDevice(
        _Inout_ PTP_CALLBACK_INSTANCE Instance,
        _Inout_opt_ PVOID Context);

    DWORD
    LoadRegistrySettings(VOID);

    BOOLEAN
    PostDeferredInitialization(VOID);

    static
    VOID
    CALLBACK
    DeferredInitialization(
        _Inout_ PTP_CALLBACK_INSTANCE Instance,
        _Inout_opt_ PVOID Context);

    BOOLEAN
    WaitForPlugPlay(VOID);

    ULONG
    EnableFailedDevices(
        _In_ BOOLEAN KeepGoing);

    CRITICAL_SECTION m_Lock;
    BOOLEAN m_LockReady;
    volatile BOOLEAN m_Deleting;
    BOOLEAN m_ReconfigureAllowed;
    BOOLEAN m_RestartInOwnProcessByDefault;
    ULONG m_NumDeviceStacksMax;
    ULONG m_HostProcessSharedByDefault;
    ULONG m_HostDefaultTimeoutSeconds;
    ULONG m_PoolRestartLimit;
    ULONG m_DeviceRestartLimit;
    ULONGLONG m_MinRunTimeMs;
    PWSTR m_DefaultHostProcessGuid;
    PWSTR m_ControlObjectNames[WudfServiceTypeCompanion + 1];
    HANDLE m_HostDirectory;
    HANDLE m_StopEvent;
    IUMDFLPCInterface *m_LpcInterface;
    DrvMgrNotification *m_Notification;
    PTP_POOL m_Pool;
    PTP_CLEANUP_GROUP m_CleanupGroup;
    TP_CALLBACK_ENVIRON m_CallbackEnvironment;
    LIST_ENTRY m_DevNodes;
    LIST_ENTRY m_Processes;
    HANDLE m_OpenProcessGate;
    ULONG m_DebugMode;
    PWSTR m_DebugModeBinaries;
    FILETIME m_DebugModeChecked;
    FILETIME m_DebugModeWritten;
};

extern WudfDriverManager *g_DriverManager;
extern IUMDFPlatformSecurity *g_PlatformSecurity;

typedef BOOL (WINAPI *PFN_DM_DESTROY_LIST)(HDEVINFO);
typedef HDEVINFO (WINAPI *PFN_DM_GET_CLASS_DEVS)(const GUID *, PCWSTR, HWND, DWORD);
typedef BOOL (WINAPI *PFN_DM_ENUM_DEVICE)(HDEVINFO, DWORD, PSP_DEVINFO_DATA);
typedef HKEY (WINAPI *PFN_DM_OPEN_DEV_KEY)(HDEVINFO, PSP_DEVINFO_DATA, DWORD, DWORD, DWORD, REGSAM);
typedef BOOL (WINAPI *PFN_DM_GET_PROPERTY)(HDEVINFO, PSP_DEVINFO_DATA, DWORD, PDWORD, PBYTE, DWORD, PDWORD);
typedef BOOL (WINAPI *PFN_DM_GET_INSTANCE_ID)(HDEVINFO, PSP_DEVINFO_DATA, PWSTR, DWORD, PDWORD);
typedef CONFIGRET (WINAPI *PFN_DM_GET_STATUS)(PULONG, PULONG, DEVINST, ULONG);
typedef CONFIGRET (WINAPI *PFN_DM_SETUP_DEVNODE)(DEVINST, ULONG);
typedef CONFIGRET (WINAPI *PFN_DM_LOCATE_DEVNODE)(PDEVINST, DEVINSTID_W, ULONG);
typedef CONFIGRET (WINAPI *PFN_DM_WAIT_PNP)(HMACHINE);

/* Device installer entry points, bound on first use */
typedef struct _DM_DEVICE_API
{
    PFN_DM_GET_CLASS_DEVS GetClassDevs;
    PFN_DM_ENUM_DEVICE EnumDeviceInfo;
    PFN_DM_OPEN_DEV_KEY OpenDevRegKey;
    PFN_DM_DESTROY_LIST DestroyDeviceInfoList;
    PFN_DM_GET_PROPERTY GetDeviceRegistryProperty;
    PFN_DM_GET_INSTANCE_ID GetDeviceInstanceId;
    PFN_DM_GET_STATUS GetDevNodeStatus;
    PFN_DM_SETUP_DEVNODE SetupDevNode;
    PFN_DM_LOCATE_DEVNODE LocateDevNode;
    PFN_DM_WAIT_PNP WaitServicesAvailable;
} DM_DEVICE_API;

extern DM_DEVICE_API g_DevApi;

BOOLEAN
DmBindDeviceApi(VOID);

PWSTR
DmAllocateString(
    _In_ SIZE_T Cch);

VOID
DmFreeString(
    _In_opt_ PWSTR String);

PWSTR
DmDuplicateString(
    _In_ PCWSTR Source);

BOOLEAN
DmQueryDword(
    _In_ HKEY Key,
    _In_ PCWSTR Name,
    _Out_ PULONG Value);

PWSTR
DmQueryString(
    _In_ HKEY Key,
    _In_ PCWSTR Name);

BOOLEAN
DmIsGuidString(
    _In_ PCWSTR String);

LONG
DmOpenServiceKey(
    _In_ PCWSTR Name,
    _Out_ PHKEY Key);

NTSTATUS
DmQueryProcessTimeout(
    _In_ PCWSTR HostGuid,
    _In_ ULONG DefaultSeconds,
    _Out_ PULONG Seconds);

PWSTR
DmLocateImage(
    _In_ PCWSTR Path);
