/*
 * PROJECT:     ReactOS User Mode Driver Framework Reflector
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Host process launch through the driver manager
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wudfrd.h"

#define NDEBUG
#include <debug.h>

/* Device property holding the host process id */
static const DEVPROPKEY RdHostProcessIdKey =
{
    { 0x5d274563, 0x08ec, 0x4bf0, { 0xad, 0x31, 0xd0, 0xa6, 0xf6, 0xe0, 0xb2, 0xd2 } },
    2
};

/* Host process */

static
PWSTR
RdCopyField(
    _In_reads_(Cch) const WCHAR *Field,
    _In_ SIZE_T Cch,
    _Inout_ NTSTATUS *Status)
{
    PWSTR Copy;
    SIZE_T Length;

    if (!NT_SUCCESS(*Status))
        return NULL;

    *Status = RtlStringCchLengthW(Field, Cch, &Length);
    if (!NT_SUCCESS(*Status))
        return NULL;

    Copy = (PWSTR)ExAllocatePool2(POOL_FLAG_NON_PAGED, (Length + 1) * sizeof(WCHAR), RD_POOL_TAG);
    if (Copy == NULL)
    {
        *Status = STATUS_INSUFFICIENT_RESOURCES;
        return NULL;
    }

    RtlCopyMemory(Copy, Field, Length * sizeof(WCHAR));
    Copy[Length] = UNICODE_NULL;
    return Copy;
}

static
VOID
RdFreeField(
    _In_opt_ PWSTR Field)
{
    if (Field != NULL)
        ExFreePoolWithTag(Field, RD_POOL_TAG);
}

RdProcess::RdProcess(
    _In_ PEPROCESS Process,
    _In_ const WDFPROCMGMT_IOCTL_SET_PROCESS_ID *Request) :
    m_References(1),
    m_Process(Process),
    m_LifetimeId(NULL),
    m_IoEventPortName(NULL),
    m_IoCancelPortName(NULL),
    m_SystemEventPortName(NULL),
    m_NonStateChangingPortName(NULL),
    m_IsCompanion(Request->ServiceType != WudfServiceTypeDriver),
    m_Status(STATUS_SUCCESS),
    m_TimeoutSeconds(Request->ProcessTimeout),
    m_DebugDevices(0),
    m_NoPoolingDevices(0),
    m_NoTimeoutDevices(0)
{
    NTSTATUS Status = STATUS_SUCCESS;

    InitializeListHead(&m_Link);
    KeInitializeEvent(&m_ConnectLock, SynchronizationEvent, TRUE);
    RtlZeroMemory(m_Ports, sizeof(m_Ports));
    KeInitializeSpinLock(&m_IoLock);
    InitializeListHead(&m_IoList);
    RtlZeroMemory(m_Sinks, sizeof(m_Sinks));
    ObReferenceObject(Process);

    m_IoEventPortName = RdCopyField(Request->IoEventPortName, RTL_NUMBER_OF(Request->IoEventPortName), &Status);
    m_IoCancelPortName = RdCopyField(Request->IoCancelPortName, RTL_NUMBER_OF(Request->IoCancelPortName), &Status);
    m_SystemEventPortName = RdCopyField(Request->SystemEventPortName,
                                        RTL_NUMBER_OF(Request->SystemEventPortName),
                                        &Status);
    if (!m_IsCompanion)
    {
        m_NonStateChangingPortName = RdCopyField(Request->NonStateChangingEventPortName,
                                                 RTL_NUMBER_OF(Request->NonStateChangingEventPortName),
                                                 &Status);
    }

    m_LifetimeId = RdCopyField(Request->LifetimeId, RTL_NUMBER_OF(Request->LifetimeId), &Status);
    m_Status = Status;
}

RdProcess::~RdProcess()
{
    ULONG Index;

    StopWatchingReplies();
    FailOutstandingIo();

    for (Index = 0; Index < RdHostPortCount; Index++)
    {
        if (m_Ports[Index] != NULL)
            delete m_Ports[Index];
    }

    RdFreeField(m_LifetimeId);
    RdFreeField(m_NonStateChangingPortName);
    RdFreeField(m_SystemEventPortName);
    RdFreeField(m_IoCancelPortName);
    RdFreeField(m_IoEventPortName);

    ObDereferenceObject(m_Process);
}

/* A shared host waits as long as its slowest device allows */
VOID
RdProcess::UpdateHostProcessTimeout(
    _In_ ULONG Seconds)
{
    if (Seconds > m_TimeoutSeconds)
        m_TimeoutSeconds = Seconds;
}

VOID
RdProcess::CountDebugDevice(
    _In_ ULONG DebugFlags)
{
    if (!(DebugFlags & WUDF_DEBUG_MODE_ENABLED))
        return;

    InterlockedIncrement(&m_DebugDevices);

    if (DebugFlags & WUDF_DEBUG_MODE_NO_POOLING)
        InterlockedIncrement(&m_NoPoolingDevices);

    if (DebugFlags & WUDF_DEBUG_MODE_NO_TIMEOUTS)
        InterlockedIncrement(&m_NoTimeoutDevices);
}

/* A debugger on the host stops every timeout of every device it serves */
ULONG
RdProcess::HostTimeoutSeconds(VOID) const
{
    if (m_NoTimeoutDevices != 0)
        return MAXULONG;

    return m_TimeoutSeconds;
}

static
BOOLEAN
RdPortWanted(
    _In_ ULONG Index,
    _In_ BOOLEAN Companion)
{
    /* A companion host only listens for I/O and system events */
    if (Companion)
        return (Index == RdHostPortIoEvent || Index == RdHostPortSystemEvent);

    return TRUE;
}

/**
 * @brief Connects the reflector to the host ports once; later FDOs of the same host reuse them.
 */
NTSTATUS
RdProcess::ConnectToProcess(VOID)
{
    PCWSTR Names[RdHostPortCount];
    KmLpcClient *Client;
    ULONG Connected = 0;
    ULONG Wanted = 0;
    ULONG Index;
    NTSTATUS Status = STATUS_SUCCESS;

    Names[RdHostPortIoEvent] = m_IoEventPortName;
    Names[RdHostPortIoCancel] = m_IoCancelPortName;
    Names[RdHostPortSystemEvent] = m_SystemEventPortName;
    Names[RdHostPortNonStateChanging] = m_NonStateChangingPortName;

    KeWaitForSingleObject(&m_ConnectLock, Executive, KernelMode, FALSE, NULL);

    for (Index = 0; Index < RdHostPortCount; Index++)
    {
        if (!RdPortWanted(Index, m_IsCompanion))
            continue;

        Wanted += 1;
        if (m_Ports[Index] != NULL)
            Connected += 1;
    }

    if (Connected == Wanted)
    {
        Status = m_IsCompanion ? STATUS_INVALID_DEVICE_STATE : STATUS_SUCCESS;
        goto Exit;
    }

    if (Connected != 0)
    {
        Status = STATUS_UNSUCCESSFUL;
        goto Exit;
    }

    for (Index = 0; Index < RdHostPortCount; Index++)
    {
        if (!RdPortWanted(Index, m_IsCompanion))
            continue;

        if (Names[Index] == NULL)
        {
            Status = STATUS_INVALID_PARAMETER;
            break;
        }

        Client = new KmLpcClient();
        if (Client == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }

        /* Only a LocalService server may answer, and that is the host */
        Status = Client->Connect(Names[Index],
                                 SeExports->SeLocalServiceSid,
                                 ProcessId(),
                                 m_IsCompanion ? ClientIdCompanionReflector : ClientIdUmdfReflector,
                                 m_IsCompanion ? RD_COMPANION_MAX_MESSAGE_LENGTH : RD_MAX_MESSAGE_LENGTH);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("WUDFRd: Connecting to host port %S failed (0x%lx)\n", Names[Index], Status);
            delete Client;
            break;
        }

        m_Ports[Index] = Client;
    }

    /* I/O replies arrive through the port callback instead of a waiting thread */
    if (NT_SUCCESS(Status))
    {
        Status = WatchReplies();
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("WUDFRd: Reply callbacks for host %lu failed (0x%lx)\n", HandleToUlong(ProcessId()), Status);
            StopWatchingReplies();
        }
    }

    if (!NT_SUCCESS(Status))
    {
        for (Index = 0; Index < RdHostPortCount; Index++)
        {
            if (m_Ports[Index] != NULL)
            {
                delete m_Ports[Index];
                m_Ports[Index] = NULL;
            }
        }
    }
    else
    {
        DPRINT1("WUDFRd: Connected to host %lu\n", HandleToUlong(ProcessId()));
    }

Exit:
    KeSetEvent(&m_ConnectLock, IO_NO_INCREMENT, FALSE);
    return Status;
}

/* Stops all traffic to a host that can no longer be trusted */
VOID
RdProcess::DisableProcess(VOID)
{
    ULONG Index;

    for (Index = 0; Index < RdHostPortCount; Index++)
    {
        if (m_Ports[Index] != NULL)
            m_Ports[Index]->Sever();
    }

    /* Nothing the host held can be answered any more */
    FailOutstandingIo();
}

/* Driver side bookkeeping */

/* One RdProcess per host EPROCESS; the caller gets a reference */
RdProcess *
ReflectorDriver::FindOrCreateProcess(
    _In_ PEPROCESS Process,
    _In_ const WDFPROCMGMT_IOCTL_SET_PROCESS_ID *Request)
{
    RdProcess *Found = NULL;
    RdProcess *Created;
    PLIST_ENTRY Entry;

    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&m_Lock, TRUE);

    for (Entry = m_ProcessList.Flink; Entry != &m_ProcessList; Entry = Entry->Flink)
    {
        Found = CONTAINING_RECORD(Entry, RdProcess, m_Link);
        if (Found->m_Process == Process)
        {
            Found->m_References += 1;
            break;
        }

        Found = NULL;
    }

    if (Found == NULL)
    {
        Created = new RdProcess(Process, Request);
        if (Created != NULL && !NT_SUCCESS(Created->Status()))
        {
            delete Created;
            Created = NULL;
        }

        if (Created != NULL)
        {
            InsertTailList(&m_ProcessList, &Created->m_Link);
            Found = Created;
        }
    }

    ExReleaseResourceLite(&m_Lock);
    KeLeaveCriticalRegion();

    return Found;
}

VOID
ReflectorDriver::ReferenceProcess(
    _In_ RdProcess *Process)
{
    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&m_Lock, TRUE);
    Process->m_References += 1;
    ExReleaseResourceLite(&m_Lock);
    KeLeaveCriticalRegion();
}

/* The last FDO to let go of a host takes it off the list */
VOID
ReflectorDriver::ReleaseProcess(
    _In_ RdProcess *Process)
{
    BOOLEAN Last;

    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&m_Lock, TRUE);

    Process->m_References -= 1;
    Last = (Process->m_References == 0);
    if (Last)
        RemoveEntryList(&Process->m_Link);

    ExReleaseResourceLite(&m_Lock);
    KeLeaveCriticalRegion();

    if (Last)
        delete Process;
}

/**
 * @brief Builds QueryProcess or OpenProcess; both carry the PDO name in the data view.
 */
KmLpcRequest *
ReflectorDriver::BuildProcessRequest(
    _In_ WUDFMESSAGE Message,
    _In_ PCWSTR PdoName,
    _In_ BOOLEAN Companion,
    _In_opt_ PCWSTR KernelServiceName,
    _In_ SIZE_T ReplyCb)
{
    PWDFPROCMGMT_MESSAGE_OPEN_PROCESS Body;
    KmLpcRequest *Request;
    SIZE_T ServiceCb = 0;
    SIZE_T NameCb;
    NTSTATUS Status;

    C_ASSERT(sizeof(WDFPROCMGMT_MESSAGE_OPEN_PROCESS) == sizeof(WDFPROCMGMT_MESSAGE_QUERY_PROCESS));

    Status = RtlStringCbLengthW(PdoName, 0xFFFE, &NameCb);
    if (!NT_SUCCESS(Status))
        return NULL;

    NameCb += sizeof(WCHAR);

    if (Companion)
    {
        if (KernelServiceName == NULL)
            return NULL;

        Status = RtlStringCbLengthW(KernelServiceName, 0xFFFF, &ServiceCb);
        if (!NT_SUCCESS(Status))
            return NULL;

        ServiceCb += sizeof(WCHAR);
    }

    Status = KmLpcRequest::Create(m_Manager, sizeof(*Body), ReplyCb, NameCb + ServiceCb, 0, TRUE, &Request);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: Process request 0x%x failed (0x%lx)\n", Message, Status);
        return NULL;
    }

    Body = (PWDFPROCMGMT_MESSAGE_OPEN_PROCESS)Request->Body(sizeof(*Body));
    Body->Header.Message = (UCHAR)Message;
    Body->PdoNameOffset = 0;
    Body->ServiceType = Companion ? WudfServiceTypeCompanion : WudfServiceTypeDriver;
    Body->KernelSvcNameOffset = 0;

    Request->CopyData(PdoName, NameCb, 0);
    if (Companion)
    {
        Body->KernelSvcNameOffset = (ULONG)NameCb;
        Request->CopyData(KernelServiceName, ServiceCb, NameCb);
    }

    return Request;
}

/* CloseProcess is built up front so tearing a device down never needs memory */
KmLpcRequest *
ReflectorDriver::BuildCloseProcess(VOID)
{
    PWDFPROCMGMT_MESSAGE_CLOSE_PROCESS Body;
    KmLpcRequest *Request;
    NTSTATUS Status;

    Status = KmLpcRequest::Create(m_Manager,
                                  sizeof(*Body),
                                  sizeof(WDFPROCMGMT_MESSAGE_CLOSE_PROCESS_REPLY),
                                  0,
                                  0,
                                  TRUE,
                                  &Request);
    if (!NT_SUCCESS(Status))
        return NULL;

    Body = (PWDFPROCMGMT_MESSAGE_CLOSE_PROCESS)Request->Body(sizeof(*Body));
    RtlZeroMemory(Body, sizeof(*Body));
    Body->Header.Message = WdfProcMgmt_Message_CloseProcess;
    return Request;
}

/**
 * @brief Control request from the driver manager naming the host of a device.
 */
NTSTATUS
ReflectorDriver::SetProcessId(
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PWDFPROCMGMT_IOCTL_SET_PROCESS_ID Request;
    RdProcess *Process;
    ReflectorFdo *Fdo;
    PEPROCESS Host = NULL;
    NTSTATUS Status;

    /* The first caller is the driver manager; later ones run in the same process */
    if (m_ManagerProcess == NULL)
        m_ManagerProcess = PsGetCurrentProcess();

    Request = (PWDFPROCMGMT_IOCTL_SET_PROCESS_ID)Irp->AssociatedIrp.SystemBuffer;
    Status = WudfCheckSetProcessId(Request, Stack->Parameters.DeviceIoControl.InputBufferLength);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: Malformed host hand off (0x%lx)\n", Status);
        return Status;
    }

    /* The handle is only good in the driver manager, which is the caller */
    Status = ObReferenceObjectByHandle(Request->ProcessHandle,
                                       PROCESS_ALL_ACCESS,
                                       *PsProcessType,
                                       UserMode,
                                       (PVOID *)&Host,
                                       NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: Host process handle %p unusable (0x%lx)\n", Request->ProcessHandle, Status);
        return Status;
    }

    LockFdoList();

    Fdo = FindFdoLocked(Request->PdoName);
    if (Fdo == NULL)
    {
        DPRINT1("WUDFRd: No FDO for host hand off to %S\n", Request->PdoName);
        Status = STATUS_NOT_FOUND;
        goto Unlock;
    }

    Fdo->m_DebugModeFlags = WudfNormalizeDebugMode(Request->DebugModeFlags);

    Process = FindOrCreateProcess(Host, Request);
    if (Process == NULL)
    {
        Status = STATUS_NOT_FOUND;
        goto Unlock;
    }

    Status = Fdo->SetHostProcess(Process);
    if (NT_SUCCESS(Status))
    {
        Process->UpdateHostProcessTimeout(Request->ProcessTimeout);
        Process->CountDebugDevice(WudfNormalizeDebugMode(Request->DebugModeFlags));
    }

    ReleaseProcess(Process);

Unlock:
    UnlockFdoList();
    ObDereferenceObject(Host);
    return Status;
}

/* FDO side */

/**
 * @brief Publishes the host on the PDO and keeps a reference to it.
 */
NTSTATUS
ReflectorFdo::SetHostProcess(
    _In_ RdProcess *Process)
{
    UNICODE_STRING Name;
    ULONGLONG Pid;
    SIZE_T LifetimeCb;
    ULONG ProcessId;
    NTSTATUS Status;

    if (m_Process != NULL)
        return STATUS_UNSUCCESSFUL;

    ProcessId = HandleToUlong(Process->ProcessId());

    if (m_DiagnosticsKey != NULL)
    {
        Pid = ProcessId;
        RtlInitUnicodeString(&Name, L"HostPid");
        ZwSetValueKey(m_DiagnosticsKey, &Name, 0, REG_QWORD, &Pid, sizeof(Pid));

        if (NT_SUCCESS(RtlStringCbLengthW(Process->m_LifetimeId, NTSTRSAFE_MAX_CCH * sizeof(WCHAR), &LifetimeCb)))
        {
            RtlInitUnicodeString(&Name, L"LifetimeID");
            ZwSetValueKey(m_DiagnosticsKey,
                          &Name,
                          0,
                          REG_SZ,
                          Process->m_LifetimeId,
                          (ULONG)(LifetimeCb + sizeof(WCHAR)));
        }
    }

    Status = IoSetDevicePropertyData(m_Pdo,
                                     &RdHostProcessIdKey,
                                     LOCALE_NEUTRAL,
                                     0,
                                     DEVPROP_TYPE_UINT32,
                                     sizeof(ProcessId),
                                     &ProcessId);
    if (!NT_SUCCESS(Status))
        DPRINT1("WUDFRd: Host process id property not set (0x%lx)\n", Status);

    /* A failed property does not stop the device */
    m_Driver->ReferenceProcess(Process);
    m_Process = Process;

    DPRINT1("WUDFRd: %S hosted by process %lu, lifetime %S\n", m_Name, ProcessId, Process->m_LifetimeId);
    return STATUS_SUCCESS;
}

/**
 * @brief QueryProcess, then OpenProcess, which returns once the driver manager handed us the host.
 */
NTSTATUS
ReflectorFdo::OpenHostProcess(VOID)
{
    PWDFPROCMGMT_MESSAGE_QUERY_PROCESS_REPLY QueryReply;
    PWDFPROCMGMT_MESSAGE_OPEN_PROCESS_REPLY OpenReply;
    PWDFPROCMGMT_MESSAGE_CLOSE_PROCESS CloseBody;
    KmLpcRequest *Query = NULL;
    KmLpcRequest *Open = NULL;
    ULONG Seconds;
    NTSTATUS Status;

    if (!m_Driver->IsManagerConnected())
        return STATUS_OBJECT_NAME_NOT_FOUND;

    m_CloseProcess = m_Driver->BuildCloseProcess();
    if (m_CloseProcess == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Query = m_Driver->BuildProcessRequest(WdfProcMgmt_Message_QueryProcess,
                                          m_Name,
                                          m_IsCompanion,
                                          m_KernelServiceName,
                                          sizeof(*QueryReply));
    Open = m_Driver->BuildProcessRequest(WdfProcMgmt_Message_OpenProcess,
                                         m_Name,
                                         m_IsCompanion,
                                         m_KernelServiceName,
                                         sizeof(*OpenReply));
    if (Query == NULL || Open == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }

    QueryReply = (PWDFPROCMGMT_MESSAGE_QUERY_PROCESS_REPLY)Query->SendWait(RD_QUERY_PROCESS_TIMEOUT, &Status);
    if (QueryReply == NULL)
    {
        DPRINT1("WUDFRd: QueryProcess for %S got no reply (0x%lx)\n", m_Name, Status);
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }

    Status = QueryReply->Header.NtStatus;
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: QueryProcess for %S failed (0x%lx)\n", m_Name, Status);
        goto Exit;
    }

    /* A debugger may sit on a new host for as long as it likes */
    Seconds = QueryReply->ProcessTimeout;
    if ((QueryReply->DebugModeFlags & (WUDF_DEBUG_MODE_ENABLED | WUDF_DEBUG_MODE_NO_TIMEOUTS)) ==
        (WUDF_DEBUG_MODE_ENABLED | WUDF_DEBUG_MODE_NO_TIMEOUTS))
    {
        Seconds = MAXULONG;
    }

    OpenReply = (PWDFPROCMGMT_MESSAGE_OPEN_PROCESS_REPLY)Open->SendWait(RD_ONE_SECOND * Seconds, &Status);
    if (OpenReply == NULL)
    {
        DPRINT1("WUDFRd: OpenProcess for %S got no reply (0x%lx)\n", m_Name, Status);
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }

    Status = OpenReply->Header.NtStatus;
    m_OpenProcessStatus = Status;
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDFRd: OpenProcess for %S failed (0x%lx)\n", m_Name, Status);
        goto Exit;
    }

    /* The driver manager's cookie goes back with CloseProcess */
    CloseBody = (PWDFPROCMGMT_MESSAGE_CLOSE_PROCESS)m_CloseProcess->Body(sizeof(*CloseBody));
    CloseBody->ProcessHandle = OpenReply->ProcessHandle;
    Status = STATUS_SUCCESS;

Exit:
    if (Open != NULL)
        delete Open;

    if (Query != NULL)
        delete Query;

    return Status;
}

/* Kills the host directly when the driver manager could not close it */
VOID
ReflectorFdo::TerminateHost(
    _In_ NTSTATUS ExitStatus)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    CLIENT_ID ClientId;
    HANDLE Handle;
    NTSTATUS Status;

    if (m_Process == NULL)
        return;

    InitializeObjectAttributes(&ObjectAttributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    ClientId.UniqueProcess = m_Process->ProcessId();
    ClientId.UniqueThread = NULL;

    Status = ZwOpenProcess(&Handle, PROCESS_ALL_ACCESS, &ObjectAttributes, &ClientId);
    if (!NT_SUCCESS(Status))
        return;

    ZwTerminateProcess(Handle, ExitStatus);
    ZwClose(Handle);
}

/**
 * @brief Sends the prebuilt CloseProcess once; the host stays referenced until the FDO goes.
 * @return STATUS_UNSUCCESSFUL when the message was already used up.
 */
NTSTATUS
ReflectorFdo::SendCloseProcess(VOID)
{
    PWDFPROCMGMT_MESSAGE_CLOSE_PROCESS Body;
    PWUDFMESSAGE_REPLY_HEADER Reply = NULL;
    KmLpcRequest *Close;
    ULONG Seconds = RD_DEFAULT_HOST_TIMEOUT_SECONDS;
    NTSTATUS Status = STATUS_UNSUCCESSFUL;

    Close = (KmLpcRequest *)InterlockedExchangePointer((PVOID *)&m_CloseProcess, NULL);
    if (Close == NULL)
        return STATUS_UNSUCCESSFUL;

    if (m_Process != NULL)
        Seconds = m_Process->HostTimeoutSeconds();

    Body = (PWDFPROCMGMT_MESSAGE_CLOSE_PROCESS)Close->Body(sizeof(*Body));
    Body->HasProblem = m_HasProblem;
    if (m_HasProblem)
    {
        Body->HostProblem = m_HostProblem;
        DPRINT1("WUDFRd: %S closes its host with problem %d\n", m_Name, m_HostProblem.ProblemCode);
    }

    /* Without a cookie the driver manager never gave this device a host */
    if (Body->ProcessHandle != NULL)
    {
        Reply = Close->SendWait(RdSecondsToTimeout(Seconds), &Status);
        if (Reply != NULL)
            Status = Reply->NtStatus;

        if (!NT_SUCCESS(Status))
        {
            /* The driver manager could not end the host, so the reflector does */
            DPRINT1("WUDFRd: CloseProcess for %S failed (0x%lx)\n", m_Name, Status);
            TerminateHost(Status);
            if (m_Process != NULL)
                m_Process->DisableProcess();
        }

        IoSetDevicePropertyData(m_Pdo, &RdHostProcessIdKey, LOCALE_NEUTRAL, 0, DEVPROP_TYPE_EMPTY, 0, NULL);
    }

    delete Close;
    KeSetEvent(&m_CloseProcessDone, IO_NO_INCREMENT, FALSE);
    return STATUS_SUCCESS;
}
