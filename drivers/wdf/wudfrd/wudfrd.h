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
#include <wudfmsgtypes.h>
#include <wudfprocmgmt.h>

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

/* Prefix of the control device the driver manager opens */
#define RD_MANAGER_CONTROL_PREFIX L"UMDFCtrlDev-"

/* Registry locations read by the reflector */
#define RD_WUDF_ROOT_KEY L"\\Registry\\Machine\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\WUDF"
#define RD_WDF_CONTROL_KEY L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Wdf"

#ifndef LPC_KERNELMODE_MESSAGE
#define LPC_KERNELMODE_MESSAGE 0x8000
#endif

#ifndef ALPC_VIEWFLG_AUTO_RELEASE
#define ALPC_VIEWFLG_AUTO_RELEASE 0x20000
#endif

#ifndef DO_FORCE_NEITHER_IO
#define DO_FORCE_NEITHER_IO 0x00080000
#endif

/* Values of HostFailKdDebugBreak and KernelModeClientPolicy */
#define RD_HOST_FAIL_BREAK_DEFAULT 1
#define RD_HOST_FAIL_BREAK_LIMIT 3
#define RD_KERNEL_CLIENTS_REJECT 0
#define RD_KERNEL_CLIENTS_ALLOW 1
#define RD_KERNEL_CLIENTS_LIMIT 2

class ReflectorDriver;
class ReflectorDevice;
class RdProcess;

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
        _In_ BOOLEAN Reserve,
        _Outptr_ KmLpcRequest **Request);

    ~KmLpcRequest();

    PVOID
    Body(
        _In_ SIZE_T BodyCb);

    VOID
    CopyData(
        _In_reads_bytes_(DataCb) const VOID *Data,
        _In_ SIZE_T DataCb,
        _In_ SIZE_T Offset);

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
        _In_ BOOLEAN Reserve);

    VOID ReleaseView(VOID);

    KmLpcClient *m_Client;
    PALPC_MESSAGE_ATTRIBUTES m_Attributes;
    PPORT_MESSAGE m_Header;
    SIZE_T m_BodyCb;
    SIZE_T m_ReplyCb;
    SIZE_T m_DataCb;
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

    VOID
    CloseHostProcess(
        _In_ BOOLEAN AddDeviceFailed);

    LIST_ENTRY m_Link;
    ULONG m_DebugModeFlags;

protected:
    NTSTATUS OnPnp(_In_ PIRP Irp) override;

private:
    NTSTATUS LoadDeviceSettings(VOID);
    VOID TerminateHost(_In_ NTSTATUS ExitStatus);

    PDEVICE_OBJECT m_Pdo;
    WDFDEVICE m_Miniport;
    PIO_WORKITEM m_RundownWorkItem;
    NTSTATUS m_SharedStatus;
    ULONG m_KernelModeClientPolicy;
    BOOLEAN m_MethodNeitherIoctls;
    KmLpcRequest *m_CloseProcess;
    RdProcess *m_Process;
    NTSTATUS m_OpenProcessStatus;
    BOOLEAN m_IsCompanion;
    PWSTR m_KernelServiceName;
    BOOLEAN m_HasProblem;
    WUDF_PROBLEM m_HostProblem;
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

/* device.cpp */

PWSTR
NTAPI
RdDuplicateString(
    _In_ PCWSTR Source);

PSECURITY_DESCRIPTOR
NTAPI
RdBuildSidOnlyDescriptor(
    _In_ PSID Sid);
