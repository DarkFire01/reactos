/*
 * PROJECT:     ReactOS User Mode Driver Framework Reflector
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Private declarations for the UMDF reflector
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <ntifs.h>
#include <ntstrsafe.h>
#include <wdf.h>
#include <wdfminiport.h>
#include <wudfmessage.h>
#include <wudfprocmgmt.h>
#include <wudfpnp.h>

/* The NDK ALPC prototypes carry no C linkage of their own */
extern "C"
{
#include <ndk/lpcfuncs.h>
}

/* Pool tag for everything the reflector allocates */
#define RD_POOL_TAG 'dRuW'

/* Remove lock tag and hold limit shared by every reflector device */
#define RD_REMOVE_LOCK_TAG 'XFDW'
#define RD_REMOVE_LOCK_MINUTES 1

/* Port the driver manager listens on for reflectors */
#define RD_PROCESS_MANAGEMENT_PORT L"\\UMDFCommunicationPorts\\ProcessManagement"

/* Connect and message sizes for the driver manager port */
#define RD_CONNECT_DATA_LENGTH 0x10
#define RD_MAX_MESSAGE_LENGTH 0x400
#define RD_COMPANION_MAX_MESSAGE_LENGTH 0xFFFF
#define RD_MAX_VIEW_SIZE 0x400000
#define RD_MAX_TOTAL_SECTION_SIZE 0x2000000

/* Relative timeouts in 100 ns units */
#define RD_CONNECT_TIMEOUT (-150000000LL)
#define RD_MANAGER_REPLY_TIMEOUT (-100000000LL)
#define RD_QUERY_PROCESS_TIMEOUT (-150000000LL)
#define RD_ONE_SECOND (-10000000LL)

/* Host timeout used before the driver manager names one */
#define RD_DEFAULT_HOST_TIMEOUT_SECONDS 60

/* A power request leaves the host this many seconds of the watchdog */
#define RD_WATCHDOG_MARGIN_SECONDS 10

/* Prefix of the control devices the driver manager and the host open */
#define RD_MANAGER_CONTROL_PREFIX L"UMDFCtrlDev-"

/* Reference strings that select the host's control handle and its null file */
#define RD_ELEVATION_PREFIX L"\\WudfElevation-"
#define RD_NULL_FILE_PREFIX L"\\WudfNullFile-"

/* Registry locations read by the reflector */
#define RD_WUDF_ROOT_KEY L"\\Registry\\Machine\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\WUDF"
#define RD_WUDF_SERVICES_KEY RD_WUDF_ROOT_KEY L"\\Services"
#define RD_WDF_CONTROL_KEY L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Wdf"
#define RD_DIAGNOSTICS_KEY L"WUDFDiagnosticInfo"

/* Smallest transfer the reflector maps straight into the host */
#define RD_MIN_DIRECT_THRESHOLD 0x2000

/* Class extensions may name class extensions; this bounds the chain */
#define RD_MAX_EXTENSION_DEPTH 4

#ifndef LPC_KERNELMODE_MESSAGE
#define LPC_KERNELMODE_MESSAGE 0x8000
#endif

#ifndef ALPC_VIEWFLG_AUTO_RELEASE
#define ALPC_VIEWFLG_AUTO_RELEASE 0x20000
#endif

#ifndef DO_FORCE_NEITHER_IO
#define DO_FORCE_NEITHER_IO 0x00080000
#endif

#ifndef STATUS_DRIVER_PROCESS_TERMINATED
#define STATUS_DRIVER_PROCESS_TERMINATED ((NTSTATUS)0xC0000450L)
#endif

/* Values of HostFailKdDebugBreak and KernelModeClientPolicy */
#define RD_HOST_FAIL_BREAK_DEFAULT 1
#define RD_HOST_FAIL_BREAK_LIMIT 3
#define RD_KERNEL_CLIENTS_REJECT 0
#define RD_KERNEL_CLIENTS_ALLOW 1
#define RD_KERNEL_CLIENTS_LIMIT 2

/* Values of HidMarshalling */
#define RD_HID_MARSHALLING_DISABLED 0
#define RD_HID_MARSHALLING_ENABLED 1
#define RD_HID_MARSHALLING_DEFAULT 2

class ReflectorDriver;
class ReflectorDevice;
class ReflectorFdo;
class RdProcess;
class RdPnpTracker;

/* Device extension shared by the FDOs and the control devices */
typedef struct _RD_DEVICE_EXTENSION
{
    ReflectorDevice *Owner;
    IO_REMOVE_LOCK RemoveLock;
} RD_DEVICE_EXTENSION, *PRD_DEVICE_EXTENSION;

/* Context of the WDF miniport device that shadows each FDO */
typedef struct _RD_FDO_CONTEXT
{
    WDFWAITLOCK Lock;
    class ReflectorFdo *Fdo;
    PVOID UsbPackage;
} RD_FDO_CONTEXT, *PRD_FDO_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RD_FDO_CONTEXT, RdGetFdoContext)

/* The four host ports, in the order the reflector connects them */
typedef enum _RD_HOST_PORT
{
    RdHostPortIoEvent = 0,
    RdHostPortIoCancel,
    RdHostPortSystemEvent,
    RdHostPortNonStateChanging,
    RdHostPortCount
} RD_HOST_PORT;

/* One driver or class extension of the device stack */
typedef struct _RD_MODULE
{
    LIST_ENTRY Link;
    PWSTR ServiceName;
    PWSTR ImageName;
    ULONG ImageNameCb;
    ULONG MajorVersion;
    ULONG MinorVersion;
    BOOLEAN HasPdbInfo;
    WUDF_MODULE_PDB_INFO PdbInfo;
} RD_MODULE, *PRD_MODULE;

/* Every reflector object lives in nonpaged pool */
class RdPoolObject
{
public:
    static
    PVOID
    operator new(
        _In_ size_t Size) noexcept
    {
        return ExAllocatePool2(POOL_FLAG_NON_PAGED, Size, RD_POOL_TAG);
    }

    static
    VOID
    operator delete(
        _In_opt_ PVOID Pointer)
    {
        if (Pointer != NULL)
            ExFreePoolWithTag(Pointer, RD_POOL_TAG);
    }
};

/* Kernel side client of an ALPC port owned by the driver manager or a host */
class KmLpcClient : public RdPoolObject
{
public:
    KmLpcClient();
    ~KmLpcClient();

    NTSTATUS
    Connect(
        _In_ PCWSTR PortName,
        _In_opt_ PSID ServerSid,
        _In_ HANDLE PeerProcessId,
        _In_ WUDF_LPC_CLIENT_IDENTIFIER ClientIdentifier,
        _In_ SIZE_T MaxMessageLength);

    VOID Disconnect(VOID);
    VOID Sever(VOID);

    HANDLE PortHandle(VOID) const { return m_Port; }
    HANDLE PeerProcessId(VOID) const { return m_PeerProcessId; }

private:
    HANDLE m_Port;
    HANDLE m_PeerProcessId;
};

/* One request with its attributes, optional data section and reserve */
class KmLpcRequest : public RdPoolObject
{
public:
    static
    NTSTATUS
    Create(
        _In_ KmLpcClient *Client,
        _In_ SIZE_T BodyCb,
        _In_ SIZE_T ReplyCb,
        _In_ SIZE_T DataCb,
        _In_ SIZE_T ReplyDataCb,
        _In_ BOOLEAN Reserve,
        _Outptr_ KmLpcRequest **Request);

    ~KmLpcRequest();

    PVOID
    Body(
        _In_ SIZE_T BodyCb);

    VOID
    ExpectReply(
        _In_ SIZE_T ReplyCb);

    VOID
    CopyData(
        _In_reads_bytes_(DataCb) const VOID *Data,
        _In_ SIZE_T DataCb,
        _In_ SIZE_T Offset);

    VOID
    ReadData(
        _Out_writes_bytes_(DataCb) PVOID Data,
        _In_ SIZE_T DataCb,
        _In_ SIZE_T Offset);

    VOID DropData(VOID);

    SIZE_T ReplyDataLength(VOID) const { return m_ReplyDataCb; }

    PWUDFMESSAGE_REPLY_HEADER
    SendWait(
        _In_ LONGLONG Timeout,
        _Out_opt_ NTSTATUS *Status);

private:
    KmLpcRequest(
        _In_ KmLpcClient *Client,
        _In_ SIZE_T BodyCb,
        _In_ SIZE_T ReplyCb);

    NTSTATUS
    Setup(
        _In_ SIZE_T AttributesCb,
        _In_ SIZE_T DataCb,
        _In_ SIZE_T ReplyDataCb,
        _In_ BOOLEAN Reserve);

    VOID ReleaseView(VOID);

    KmLpcClient *m_Client;
    PALPC_MESSAGE_ATTRIBUTES m_Attributes;
    PPORT_MESSAGE m_Header;
    SIZE_T m_BodyCb;
    SIZE_T m_ReplyCb;
    SIZE_T m_BufferCb;
    SIZE_T m_ViewCb;
    SIZE_T m_ReplyDataCb;
    HANDLE m_Reserve;
};

/* A host process the driver manager handed over, shared by every FDO it serves */
class RdProcess : public RdPoolObject
{
public:
    RdProcess(
        _In_ PEPROCESS Process,
        _In_ const WDFPROCMGMT_IOCTL_SET_PROCESS_ID *Request);

    ~RdProcess();

    VOID
    UpdateHostProcessTimeout(
        _In_ ULONG Seconds);

    VOID
    CountDebugDevice(
        _In_ ULONG DebugFlags);

    NTSTATUS ConnectToProcess(VOID);
    VOID DisableProcess(VOID);

    ULONG HostTimeoutSeconds(VOID) const;

    KmLpcClient *
    Port(
        _In_ RD_HOST_PORT Which) const
    {
        return m_Ports[Which];
    }

    NTSTATUS Status(VOID) const { return m_Status; }
    ULONG TimeoutSeconds(VOID) const { return m_TimeoutSeconds; }
    HANDLE ProcessId(VOID) const { return PsGetProcessId(m_Process); }

    LIST_ENTRY m_Link;
    LONG m_References;
    PEPROCESS m_Process;
    PWSTR m_LifetimeId;
    PWSTR m_IoEventPortName;
    PWSTR m_IoCancelPortName;
    PWSTR m_SystemEventPortName;
    PWSTR m_NonStateChangingPortName;
    BOOLEAN m_IsCompanion;

private:
    NTSTATUS m_Status;
    ULONG m_TimeoutSeconds;
    LONG m_DebugDevices;
    LONG m_NoPoolingDevices;
    LONG m_NoTimeoutDevices;
    KEVENT m_ConnectLock;
    KmLpcClient *m_Ports[RdHostPortCount];
};

/* WDM device object owned by the reflector */
class ReflectorDevice : public RdPoolObject
{
public:
    ReflectorDevice(
        _In_ ReflectorDriver *Driver,
        _In_ PCWSTR Name,
        _In_opt_ PCWSTR WdmName,
        _In_ ULONG DeviceType);

    virtual ~ReflectorDevice();

    NTSTATUS
    DispatchIrp(
        _In_ PIRP Irp);

    virtual
    VOID
    ReleaseRemoveLock(
        _In_ PVOID Tag,
        _In_ UCHAR MajorFunction);

    VOID MarkForDelete(VOID);

    NTSTATUS Status(VOID) const { return m_Status; }
    PDEVICE_OBJECT DeviceObject(VOID) const { return m_DeviceObject; }
    PDEVICE_OBJECT LowerDevice(VOID) const { return m_LowerDevice; }
    PCWSTR Name(VOID) const { return m_Name; }
    BOOLEAN IsDeleting(VOID) const { return m_Deleting; }

protected:
    virtual NTSTATUS OnCreate(_In_ PIRP Irp) { return ForwardOrComplete(Irp); }
    virtual NTSTATUS OnClose(_In_ PIRP Irp) { return ForwardOrComplete(Irp); }
    virtual NTSTATUS OnQuerySetInformation(_In_ PIRP Irp) { return ForwardOrComplete(Irp); }
    virtual NTSTATUS OnDeviceControl(_In_ PIRP Irp) { return ForwardOrComplete(Irp); }
    virtual NTSTATUS OnPnp(_In_ PIRP Irp) { return ForwardOrComplete(Irp); }
    virtual NTSTATUS OnPower(_In_ PIRP Irp) { return ForwardOrComplete(Irp); }
    virtual NTSTATUS OnOther(_In_ PIRP Irp) { return ForwardOrComplete(Irp); }

    NTSTATUS
    ForwardOrComplete(
        _In_ PIRP Irp);

    NTSTATUS
    CompleteAndRelease(
        _In_ PIRP Irp,
        _In_ NTSTATUS Status);

    static IO_COMPLETION_ROUTINE ForwardCompletion;

    ReflectorDriver *m_Driver;
    NTSTATUS m_Status;
    PWSTR m_Name;
    PDEVICE_OBJECT m_DeviceObject;
    PDEVICE_OBJECT m_LowerDevice;
    PIO_REMOVE_LOCK m_RemoveLock;
    UNICODE_STRING m_DosName;
    BOOLEAN m_Deleting;
};

/* Control device the driver manager opens to talk to this reflector */
class MgrControlDevice : public ReflectorDevice
{
public:
    MgrControlDevice(
        _In_ ReflectorDriver *Driver,
        _In_ PCWSTR Name,
        _In_ HANDLE ServiceProcessId);

    VOID
    ReleaseRemoveLock(
        _In_ PVOID Tag,
        _In_ UCHAR MajorFunction) override;

protected:
    NTSTATUS OnCreate(_In_ PIRP Irp) override;
    NTSTATUS OnClose(_In_ PIRP Irp) override;
    NTSTATUS OnQuerySetInformation(_In_ PIRP Irp) override;
    NTSTATUS OnDeviceControl(_In_ PIRP Irp) override;

private:
    HANDLE m_ServiceProcessId;
};

/* Per device control object the host opens through one of two reference strings */
class RdCtrlDevice : public ReflectorDevice
{
public:
    RdCtrlDevice(
        _In_ ReflectorDriver *Driver,
        _In_ PCWSTR Name,
        _In_ PDEVICE_OBJECT Pdo,
        _In_ PDEVICE_OBJECT LowerDevice,
        _In_ HANDLE HostProcessId);

    ~RdCtrlDevice() override;

    VOID
    ReleaseRemoveLock(
        _In_ PVOID Tag,
        _In_ UCHAR MajorFunction) override;

    VOID
    InheritTransferFlags(
        _In_ PDEVICE_OBJECT Source);

    LONGLONG OpenHandles(VOID) const { return m_ControlOpens + m_LowerOpens; }

    PCWSTR
    ReferenceString(
        _In_ ULONG Index) const
    {
        return m_ReferenceStrings[Index].Buffer;
    }

protected:
    NTSTATUS OnCreate(_In_ PIRP Irp) override;
    NTSTATUS OnClose(_In_ PIRP Irp) override;
    NTSTATUS OnQuerySetInformation(_In_ PIRP Irp) override;
    NTSTATUS OnDeviceControl(_In_ PIRP Irp) override;
    NTSTATUS OnPnp(_In_ PIRP Irp) override;
    NTSTATUS OnPower(_In_ PIRP Irp) override;
    NTSTATUS OnOther(_In_ PIRP Irp) override;

private:
    NTSTATUS Secure(VOID);
    NTSTATUS BuildReferenceStrings(VOID);

    BOOLEAN
    IsControlFile(
        _In_ PIRP Irp) const;

    static IO_COMPLETION_ROUTINE LowerCreateCompletion;
    static IO_COMPLETION_ROUTINE LowerCloseCompletion;

    HANDLE m_HostProcessId;
    UNICODE_STRING m_ReferenceStrings[2];
    volatile LONG64 m_ControlOpens;
    volatile LONG64 m_LowerOpens;
};

/* Stages of a PnP or power request on its way through the reflector */
typedef enum _RD_PNP_STAGE
{
    RdPnpStageNew = 0,
    RdPnpStagePreProcessed,
    RdPnpStageProcessedByHost,
    RdPnpStagePostProcessed,
    RdPnpStageForwardAndForget,
    RdPnpStageCompletedByLower,
    RdPnpStagePreCompleted,
    RdPnpStageCompletedByHost,
    RdPnpStagePostCompleted
} RD_PNP_STAGE;

/* Carries one PnP or power request through the host and the lower stack */
class RdPnpTracker : public RdPoolObject
{
public:
    static
    NTSTATUS
    Create(
        _In_ ReflectorFdo *Fdo,
        _In_opt_ PIRP Irp,
        _In_ UCHAR MajorFunction,
        _In_ UCHAR MinorFunction,
        _In_ BOOLEAN AssumeDisabled,
        _Outptr_ RdPnpTracker **Tracker);

    VOID AddRef(VOID);
    VOID Release(VOID);

    VOID
    Start(
        _In_ PIRP Irp);

private:
    RdPnpTracker(
        _In_ ReflectorFdo *Fdo,
        _In_ UCHAR MajorFunction,
        _In_ UCHAR MinorFunction);

    ~RdPnpTracker();

    VOID Run(VOID);
    VOID Advance(VOID);
    VOID CheckHostOutcome(VOID);
    BOOLEAN WantsLowerCompletion(VOID) const;

    VOID
    ForwardToHost(
        _In_ BOOLEAN Completion);

    VOID
    FillMessage(
        _In_ BOOLEAN Completion);

    VOID
    OnHostReply(
        _In_ const WUDFMESSAGE_IRP_REPLY *Reply,
        _In_opt_ PWUDF_PROBLEM Problem);

    VOID
    OnHostCompletionReply(
        _In_ const WUDFMESSAGE_IRP_COMPLETION_REPLY *Reply,
        _In_opt_ PWUDF_PROBLEM Problem);

    VOID SendDown(VOID);

    VOID
    Finish(
        _In_ BOOLEAN CompleteHere);

    VOID ForwardAndForget(VOID);
    VOID Rewind(VOID);
    BOOLEAN SignalWaiter(VOID);

    VOID PreProcess(VOID);
    VOID PostProcess(VOID);
    VOID PreCompletion(VOID);
    VOID PostCompletion(VOID);

    VOID RemoveAfterHost(VOID);
    VOID CopyCapabilities(VOID);

    static IO_COMPLETION_ROUTINE LowerCompletion;
    static IO_WORKITEM_ROUTINE Worker;

    friend class ReflectorFdo;

    ReflectorFdo *m_Fdo;
    PIRP m_Irp;
    UCHAR m_Major;
    UCHAR m_Minor;
    ULONG m_Route;
    RD_PNP_STAGE m_Stage;
    KmLpcRequest *m_Request;
    PIO_WORKITEM m_WorkItem;
    PKEVENT m_Event;
    IRP_COMPLETION_CONTEXT m_CompletionContext;
    WUDFMESSAGE_IRP_PARAMETERS m_Parameters;
    SIZE_T m_RawCb;
    SIZE_T m_TranslatedCb;
    volatile LONG m_References;
};

/* Function device the reflector puts on top of each UMDF device's PDO */
class ReflectorFdo : public ReflectorDevice
{
public:
    ReflectorFdo(
        _In_ ReflectorDriver *Driver,
        _In_ PDEVICE_OBJECT Pdo,
        _In_ PCWSTR PdoName);

    ~ReflectorFdo() override;

    NTSTATUS
    CreateMiniport(VOID);

    NTSTATUS
    OpenHostProcess(VOID);

    NTSTATUS
    SetHostProcess(
        _In_ RdProcess *Process);

    /* stack.cpp */
    NTSTATUS PopulateDriverInfo(VOID);
    NTSTATUS PrepareToCommunicateWithHost(VOID);
    NTSTATUS SendCreateDeviceStack(VOID);
    NTSTATUS PrepareToSendAddDevice(VOID);
    NTSTATUS SendAddDevice(VOID);

    VOID
    SendTeardownOnAddDeviceFailure(
        _In_ BOOLEAN CreateSent,
        _In_ BOOLEAN OpenSent);

    VOID PrepareForDelete(VOID);

    VOID
    DisableDevice(
        _In_ const WUDF_PROBLEM *Problem);

    NTSTATUS
    SendCloseProcess(VOID);

    BOOLEAN IsDisabled(VOID) const { return m_Disabled != 0; }
    NTSTATUS HostReadyStatus(VOID) const { return m_CreateDeviceStackStatus; }

    ULONG
    HostTimeoutSeconds(
        _In_ BOOLEAN PowerRequest);

    LIST_ENTRY m_Link;
    ULONG m_DebugModeFlags;

protected:
    NTSTATUS OnPnp(_In_ PIRP Irp) override;
    NTSTATUS OnPower(_In_ PIRP Irp) override;

private:
    NTSTATUS LoadDeviceSettings(VOID);
    VOID OpenDiagnosticsKey(VOID);
    VOID CloseDiagnosticsKey(VOID);

    VOID
    WriteDiagnosticsDword(
        _In_ PCWSTR ValueName,
        _In_ ULONG Value);

    VOID TerminateHost(_In_ NTSTATUS ExitStatus);
    VOID FreeDriverInfo(VOID);

    NTSTATUS
    AddModules(
        _In_ PCWSTR ServiceName,
        _In_ ULONG Depth);

    ULONG AddDeviceReplyDataSize(VOID);

    NTSTATUS
    ReadModuleRecords(
        _In_ KmLpcRequest *Request,
        _In_ const WUDFMESSAGE_ADD_DEVICE_REPLY *Reply);

    VOID
    ApplyAddDeviceReply(
        _In_ const WUDFMESSAGE_ADD_DEVICE_REPLY *Reply);

    NTSTATUS SendCloseDeviceStack(VOID);

    NTSTATUS
    StoreResources(
        _In_ PIRP Irp);

    VOID ClearResources(VOID);

    NTSTATUS
    DispatchPnpPower(
        _In_ PIRP Irp);

    RdPnpTracker *
    TakePreallocatedTracker(
        _In_ PIO_STACK_LOCATION Stack);

    VOID
    ReturnPowerTracker(
        _In_ RdPnpTracker *Tracker,
        _In_ POWER_STATE_TYPE Type);

    NTSTATUS
    PreallocateTracker(
        _In_ UCHAR MajorFunction,
        _In_ UCHAR MinorFunction,
        _Inout_ RdPnpTracker **Slot);

    VOID ReleaseTrackers(VOID);
    NTSTATUS CheckUpperDrivers(VOID);

    friend class RdPnpTracker;

    PDEVICE_OBJECT m_Pdo;
    WDFDEVICE m_Miniport;
    PIO_WORKITEM m_RundownWorkItem;
    NTSTATUS m_SharedStatus;
    ULONG m_KernelModeClientPolicy;
    ULONG m_HidMarshalling;
    BOOLEAN m_MethodNeitherIoctls;
    KmLpcRequest *m_CloseProcess;
    KEVENT m_CloseProcessDone;
    RdProcess *m_Process;
    NTSTATUS m_OpenProcessStatus;
    BOOLEAN m_IsCompanion;
    PWSTR m_KernelServiceName;
    BOOLEAN m_HasProblem;
    WUDF_PROBLEM m_HostProblem;
    volatile LONG m_Disabled;
    BOOLEAN m_MarkedForDelete;
    HANDLE m_DiagnosticsKey;

    /* Device stack in the host */
    LIST_ENTRY m_Modules;
    ULONG m_ModuleCount;
    BOOLEAN m_IsLegacyStack;
    NTSTATUS m_CreateDeviceStackStatus;
    WUDF_DEVNODE_CONTEXT m_DevnodeContext;
    KmLpcRequest *m_CloseDeviceStack;
    RdCtrlDevice *m_Ctrl;

    /* Transfer settings the host chose in its ADD_DEVICE reply */
    BOOLEAN m_DeferBufferRetrieval;
    BOOLEAN m_DirectIoForReadWrite;
    BOOLEAN m_DirectIoForIoctl;
    BOOLEAN m_PowerPolicyOwner;
    ULONG m_DirectThreshold;
    BOOLEAN m_HasWudfxPdb;
    BOOLEAN m_HasWppPdb;
    WUDF_MODULE_PDB_INFO m_WudfxPdb;
    WUDF_MODULE_PDB_INFO m_WppPdb;

    /* PnP state */
    NTSTATUS m_StartDeviceStatus;
    PCM_RESOURCE_LIST m_RawResources;
    PCM_RESOURCE_LIST m_TranslatedResources;
    RdPnpTracker *m_RemoveTracker;
    RdPnpTracker *m_SurpriseTracker;
    RdPnpTracker *m_CancelTracker;
    RdPnpTracker *m_SystemPowerTracker;
    RdPnpTracker *m_DevicePowerTracker;
};

/* Driver wide state, reachable through the driver object extension */
class ReflectorDriver : public RdPoolObject
{
public:
    ReflectorDriver(
        _In_ PDRIVER_OBJECT DriverObject,
        _In_opt_ PUNICODE_STRING RegistryPath,
        _In_ BOOLEAN Companion);

    ~ReflectorDriver();

    static
    ReflectorDriver *
    FromDriverObject(
        _In_ PDRIVER_OBJECT DriverObject);

    VOID MarkForDelete(VOID);

    NTSTATUS PrepareSharedResources(VOID);
    VOID UnprepareSharedResources(VOID);

    VOID LockFdoList(VOID);
    VOID UnlockFdoList(VOID);

    ReflectorFdo *
    FindFdoLocked(
        _In_ PCWSTR PdoName);

    VOID
    InsertFdoLocked(
        _In_ ReflectorFdo *Fdo);

    VOID
    RemoveFdo(
        _In_ ReflectorFdo *Fdo);

    NTSTATUS Status(VOID) const { return m_Status; }
    PDRIVER_OBJECT DriverObject(VOID) const { return m_DriverObject; }
    BOOLEAN IsManagerConnected(VOID) const { return m_Manager != NULL; }
    BOOLEAN IsCompanion(VOID) const { return m_IsCompanion; }

    KmLpcRequest *
    BuildProcessRequest(
        _In_ WUDFMESSAGE Message,
        _In_ PCWSTR PdoName,
        _In_ BOOLEAN Companion,
        _In_opt_ PCWSTR KernelServiceName,
        _In_ SIZE_T ReplyCb);

    KmLpcRequest *
    BuildCloseProcess(VOID);

    NTSTATUS
    SetProcessId(
        _In_ PIRP Irp);

    VOID
    ReferenceProcess(
        _In_ RdProcess *Process);

    VOID
    ReleaseProcess(
        _In_ RdProcess *Process);

private:
    NTSTATUS ConnectToManager(VOID);
    VOID ReadRootSettings(_In_ HANDLE RootKey);
    VOID ReadGlobalSettings(VOID);

    KmLpcRequest *
    BuildControlObjectName(
        _In_ PCWSTR ControlName);

    VOID DeleteManagerControl(VOID);

    RdProcess *
    FindOrCreateProcess(
        _In_ PEPROCESS Process,
        _In_ const WDFPROCMGMT_IOCTL_SET_PROCESS_ID *Request);

    VOID
    WaitForDeviceRundown(
        _In_ PDEVICE_OBJECT DeviceObject);

    BOOLEAN
    DeviceStillListed(
        _In_ PDEVICE_OBJECT DeviceObject);

    NTSTATUS m_Status;
    PDRIVER_OBJECT m_DriverObject;
    UNICODE_STRING m_RegistryPath;
    FAST_IO_DISPATCH m_FastIo;
    ERESOURCE m_Lock;
    ERESOURCE m_FdoLock;
    BOOLEAN m_LocksReady;
    LIST_ENTRY m_FdoList;
    LIST_ENTRY m_ProcessList;
    PEPROCESS m_ManagerProcess;
    KmLpcClient *m_Manager;
    MgrControlDevice *m_ManagerControl;
    ULONG m_SharedUsers;
    ULONG m_HostFailKdDebugBreak;
    BOOLEAN m_IfrFromPagedPool;
    BOOLEAN m_IfrDisabled;
    BOOLEAN m_IsCompanion;
    BOOLEAN m_Deleting;
};

/* driver.cpp */

extern "C" DRIVER_INITIALIZE DriverEntry;

DRIVER_DISPATCH RdDispatch;
DRIVER_ADD_DEVICE RdAddDevice;

BOOLEAN
NTAPI
RdReadDword(
    _In_ HANDLE Key,
    _In_ PCWSTR ValueName,
    _Out_ PULONG Value);

NTSTATUS
NTAPI
RdOpenKey(
    _In_opt_ HANDLE Root,
    _In_ PCWSTR Path,
    _In_ ACCESS_MASK DesiredAccess,
    _Out_ PHANDLE Key);

NTSTATUS
NTAPI
RdQueryValue(
    _In_ HANDLE Key,
    _In_ PCWSTR ValueName,
    _Outptr_ PKEY_VALUE_PARTIAL_INFORMATION *Information);

PWSTR
NTAPI
RdCreateUniqueName(
    _In_ PCWSTR Prefix);

/* device.cpp */

PWSTR
NTAPI
RdDuplicateString(
    _In_ PCWSTR Source);

PSECURITY_DESCRIPTOR
NTAPI
RdBuildSidOnlyDescriptor(
    _In_ PSID Sid);

/* stack.cpp */

WudfProblem
NTAPI
RdMapSendProblem(
    _In_ NTSTATUS Status);

VOID
NTAPI
RdFillProblem(
    _Out_ PWUDF_PROBLEM Problem,
    _In_ WudfProblem Code,
    _In_ UCHAR Message,
    _In_ NTSTATUS Status);

LONGLONG
NTAPI
RdSecondsToTimeout(
    _In_ ULONG Seconds);
