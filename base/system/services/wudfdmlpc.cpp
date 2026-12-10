/*
 * PROJECT:     ReactOS Service Control Manager
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Driver manager side of the ProcessManagement port
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *****************************************************************/

#include "wudfdmp.h"

#define NDEBUG
#include <debug.h>

/* FUNCTIONS ****************************************************************/

DrvMgrNotification::DrvMgrNotification(VOID)
{
    ULONG Index;

    m_LockReady = FALSE;
    m_Deleting = FALSE;
    m_LpcInterface = NULL;
    m_Lpc = NULL;
    m_Listener = NULL;
    for (Index = 0; Index < WUDFDM_CLIENT_SLOTS; Index++)
        m_Clients[Index] = NULL;
    m_Thread = NULL;
    m_StopEvent = NULL;
    m_ListenerHandle = NULL;

    if (InitializeCriticalSectionAndSpinCount(&m_Lock, 0))
        m_LockReady = TRUE;
}

DrvMgrNotification::~DrvMgrNotification(VOID)
{
    ASSERT(m_Deleting || m_Thread == NULL);

    if (m_Listener != NULL)
        m_Listener->Release();

    if (m_Lpc != NULL)
        m_Lpc->Release();

    if (m_LockReady)
        DeleteCriticalSection(&m_Lock);
}

/**
 * @brief Starts listening on ProcessManagement and starts the dispatch thread.
 */
NTSTATUS
DrvMgrNotification::Initialize(
    _In_ IUMDFLPCInterface *LpcInterface,
    _In_opt_ PCWSTR PortName)
{
    NTSTATUS Status;

    if (!m_LockReady)
        return STATUS_INSUFFICIENT_RESOURCES;

    m_LpcInterface = LpcInterface;

    Status = LpcInterface->WdfGetLpc(&m_Lpc, WdfComponentDriverManager, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    if (PortName == NULL)
        PortName = LpcInterface->WdfGetProcessManagementName();

    /* Any server SID; the reflector's process id is not checked */
    m_Listener = m_Lpc->Listen(PortName, this, NULL, 0, TRUE, WUDF_LPC_MAX_MESSAGE_LENGTH);
    if (m_Listener == NULL)
        return STATUS_OBJECT_NAME_COLLISION;

    m_StopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (m_StopEvent == NULL)
        return STATUS_UNSUCCESSFUL;

    m_ListenerHandle = m_Listener->GetPortHandle();

    m_Thread = CreateThread(NULL, 0, WorkerThreadStart, this, 0, NULL);
    if (m_Thread == NULL)
        return STATUS_UNSUCCESSFUL;

    return STATUS_SUCCESS;
}

VOID
DrvMgrNotification::MarkForDelete(VOID)
{
    ULONG Index;

    if (m_StopEvent != NULL && !SetEvent(m_StopEvent))
    {
        ASSERT(FALSE);
        return;
    }

    if (m_Thread != NULL)
    {
        if (WaitForSingleObject(m_Thread, INFINITE) != WAIT_OBJECT_0)
            ASSERT(FALSE);

        CloseHandle(m_Thread);
        m_Thread = NULL;
    }

    if (m_StopEvent != NULL)
    {
        CloseHandle(m_StopEvent);
        m_StopEvent = NULL;
    }

    if (m_LockReady)
        EnterCriticalSection(&m_Lock);

    m_Deleting = TRUE;

    for (Index = 0; Index < WUDFDM_CLIENT_SLOTS; Index++)
    {
        if (m_Clients[Index] == NULL)
            continue;

        DropPortReply(m_Clients[Index]);
        m_Clients[Index]->MarkForDelete();
        m_Clients[Index]->Release();
        m_Clients[Index] = NULL;
    }

    if (m_Listener != NULL)
        m_Listener->MarkForDelete();

    if (m_LockReady)
        LeaveCriticalSection(&m_Lock);
}

DWORD
WINAPI
DrvMgrNotification::WorkerThreadStart(
    _In_ PVOID Context)
{
    ((DrvMgrNotification *)Context)->WorkerThread();
    return 0;
}

/**
 * @brief Pumps the listener until the stop event fires. The port handle is waitable.
 */
VOID
DrvMgrNotification::WorkerThread(VOID)
{
    HANDLE Handles[2];
    DWORD Wait;

    Handles[0] = m_StopEvent;
    Handles[1] = m_ListenerHandle;

    for (;;)
    {
        Wait = WaitForMultipleObjectsEx(RTL_NUMBER_OF(Handles), Handles, FALSE, INFINITE, FALSE);
        if (Wait == WAIT_OBJECT_0)
            break;

        if (Wait == WAIT_OBJECT_0 + 1)
        {
            m_Lpc->RetrieveMessage();
        }
        else if (Wait == WAIT_FAILED)
        {
            DPRINT1("WUDF: ProcessManagement wait failed (%lu)\n", GetLastError());
            break;
        }
        else
        {
            ASSERT(FALSE);
        }
    }
}

/* Releases the reply object kept as the port's context */
VOID
DrvMgrNotification::DropPortReply(
    _In_ IUMDFLPCPortInterface *Port)
{
    IUMDFLPCReply *Reply = (IUMDFLPCReply *)Port->GetContext();

    if (Reply == NULL)
        return;

    Port->SetContext(NULL);
    Reply->Release();
}

NTSTATUS
STDMETHODCALLTYPE
DrvMgrNotification::PortIsConnected(
    _In_ IUMDFLPCConnPortInterface *Listener,
    _In_ IUMDFLPCCommPortInterface *Port,
    _In_opt_ PVOID ConnectionData,
    _In_ MODE RequestorMode)
{
    WUDF_LPC_CLIENT_IDENTIFIER Client;
    IUMDFLPCReply *Reply = NULL;
    IUMDFLPCCommPortInterface *Previous;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(ConnectionData);
    ASSERT(Listener == m_Listener);

    /* Only the reflector, from kernel mode, talks to the driver manager */
    if (RequestorMode != KernelMode)
        return STATUS_ACCESS_DENIED;

    Client = Port->GetClientIdentifier();
    if (Client > ClientIdNotSpecified)
        return STATUS_INVALID_PARAMETER;

    Status = m_LpcInterface->WdfGetLpcReply(&Reply, Listener, WUDFDM_REPLY_BODY_SIZE, 0, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    Port->SetContext(Reply);

    EnterCriticalSection(&m_Lock);

    if (m_Deleting)
    {
        Status = STATUS_INVALID_DEVICE_STATE;
    }
    else
    {
        if (Client < WUDFDM_CLIENT_SLOTS)
        {
            /* A reconnecting reflector replaces its old connection */
            Previous = m_Clients[Client];
            if (Previous != NULL)
            {
                DropPortReply(Previous);
                Previous->MarkForDelete();
                Previous->Release();
            }

            m_Clients[Client] = Port;
        }

        Status = STATUS_SUCCESS;
    }

    LeaveCriticalSection(&m_Lock);

    if (!NT_SUCCESS(Status))
    {
        Port->SetContext(NULL);
        Reply->Release();
    }

    DPRINT("WUDF: Reflector client %d connected, 0x%lx\n", Client, Status);
    return Status;
}

VOID
STDMETHODCALLTYPE
DrvMgrNotification::PortIsClosed(
    _In_ IUMDFLPCCommPortInterface *Port)
{
    ULONG Index;

    EnterCriticalSection(&m_Lock);

    DropPortReply(Port);

    for (Index = 0; Index < WUDFDM_CLIENT_SLOTS; Index++)
    {
        if (m_Clients[Index] != Port)
            continue;

        Port->MarkForDelete();
        m_Clients[Index]->Release();
        m_Clients[Index] = NULL;
        break;
    }

    LeaveCriticalSection(&m_Lock);
}

/**
 * @brief Records the reflector control device name sent in the message view.
 * @return TRUE once a reply went out.
 */
BOOLEAN
DrvMgrNotification::ControlObjectName(
    _In_ PWDFPROCMGMT_MESSAGE_CONTROL_OBJECT_NAME Request,
    _In_ IUMDFLPCPortInterface *Port,
    _In_ IUMDFLPCReply *Reply,
    _In_ ULONG MessageId,
    _In_opt_ PVOID ViewBase,
    _In_ SIZE_T ViewSize)
{
    PWDFPROCMGMT_MESSAGE_CONTROL_OBJECT_NAME_REPLY Answer;
    PCWSTR Name;
    SIZE_T MaxCch;
    SIZE_T Cch;
    BOOLEAN Stored;

    if (ViewBase == NULL || ViewSize <= Request->ControlObjectNameOffset)
        return FALSE;

    Name = (PCWSTR)((PUCHAR)ViewBase + Request->ControlObjectNameOffset);
    MaxCch = (ViewSize - Request->ControlObjectNameOffset) / sizeof(WCHAR);
    if (FAILED(StringCchLengthW(Name, MaxCch, &Cch)))
        return FALSE;

    Stored = g_DriverManager->SetControlObject(Name, MaxCch, Request->ServiceType);

    Answer = (PWDFPROCMGMT_MESSAGE_CONTROL_OBJECT_NAME_REPLY)Reply->MessageBody(sizeof(*Answer));
    Answer->Header.NtStatus = Stored ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
    Reply->Reply(MessageId, Port);

    return TRUE;
}

/**
 * @brief Pulls the PDO name, and for companions the kernel service name, out of the request view.
 */
static
BOOLEAN
DmReadProcessNames(
    _In_ ULONG PdoNameOffset,
    _In_ WUDF_SERVICE_TYPE ServiceType,
    _In_ ULONG KernelSvcNameOffset,
    _In_opt_ PVOID ViewBase,
    _In_ SIZE_T ViewSize,
    _Out_ PCWSTR *PdoName,
    _Out_ PCWSTR *KernelServiceName)
{
    SIZE_T Cch;

    *PdoName = NULL;
    *KernelServiceName = NULL;

    if (ViewBase == NULL)
        return FALSE;

    /* Drivers carry no kernel service name, companions must */
    if (ServiceType == WudfServiceTypeDriver)
    {
        if (KernelSvcNameOffset != 0)
            return FALSE;
    }
    else if (ServiceType == WudfServiceTypeCompanion)
    {
        if (KernelSvcNameOffset == 0 || KernelSvcNameOffset >= ViewSize)
            return FALSE;
    }
    else
    {
        return FALSE;
    }

    if ((SIZE_T)PdoNameOffset + KernelSvcNameOffset >= ViewSize)
        return FALSE;

    Cch = (ViewSize - PdoNameOffset - KernelSvcNameOffset) / sizeof(WCHAR);
    if (FAILED(StringCchLengthW((PCWSTR)((PUCHAR)ViewBase + PdoNameOffset), Cch, NULL)))
        return FALSE;

    *PdoName = (PCWSTR)((PUCHAR)ViewBase + PdoNameOffset);

    if (ServiceType == WudfServiceTypeCompanion)
    {
        Cch = (ViewSize - KernelSvcNameOffset) / sizeof(WCHAR);
        if (FAILED(StringCchLengthW((PCWSTR)((PUCHAR)ViewBase + KernelSvcNameOffset), Cch, NULL)))
            return FALSE;

        *KernelServiceName = (PCWSTR)((PUCHAR)ViewBase + KernelSvcNameOffset);
    }

    return TRUE;
}

static
BOOLEAN
DmIsTestSigningEnabled(VOID)
{
    /* kb has no code integrity policy to ask; nonsecure companions stay off */
    return FALSE;
}

/**
 * @brief Tells the reflector how long to wait for OpenProcess and whether debug mode is on.
 */
BOOLEAN
DrvMgrNotification::QueryProcess(
    _In_ PWDFPROCMGMT_MESSAGE_QUERY_PROCESS Request,
    _In_ IUMDFLPCPortInterface *Port,
    _In_ IUMDFLPCReply *Reply,
    _In_ ULONG MessageId,
    _In_opt_ PVOID ViewBase,
    _In_ SIZE_T ViewSize)
{
    PWDFPROCMGMT_MESSAGE_QUERY_PROCESS_REPLY Answer;
    PCWSTR KernelServiceName;
    PCWSTR PdoName;
    DmDevNode *DevNode = NULL;
    BOOLEAN Created = FALSE;
    ULONG Timeout = 0;
    NTSTATUS Status;

    if (!DmReadProcessNames(Request->PdoNameOffset,
                            Request->ServiceType,
                            Request->KernelSvcNameOffset,
                            ViewBase,
                            ViewSize,
                            &PdoName,
                            &KernelServiceName))
    {
        return FALSE;
    }

    g_DriverManager->ReloadDebugMode();

    Status = g_DriverManager->DeviceArrival(PdoName, Request->ServiceType, KernelServiceName, &Created, &DevNode);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WUDF: QueryProcess for %S failed (0x%lx)\n", PdoName, Status);
        return FALSE;
    }

    /* A companion is only ever queried once, and only secure ones run without test signing */
    if (Request->ServiceType != WudfServiceTypeDriver)
    {
        if (!Created ||
            (DevNode->m_ServiceType != WudfServiceTypeCompanionSecure && !DmIsTestSigningEnabled()))
        {
            DevNode->Release();
            return FALSE;
        }
    }

    Status = DmQueryProcessTimeout(DevNode->m_HostGuid, DevNode->m_HostTimeoutSeconds, &Timeout);

    Answer = (PWDFPROCMGMT_MESSAGE_QUERY_PROCESS_REPLY)Reply->MessageBody(sizeof(*Answer));
    Answer->Header.NtStatus = Status;
    Answer->ProcessTimeout = NT_SUCCESS(Status) ? Timeout : 0;
    Answer->DebugModeFlags = NT_SUCCESS(Status) ? WudfReportedDebugMode(DevNode->m_DebugFlags) : 0;
    Reply->Reply(MessageId, Port);

    DPRINT1("WUDF: QueryProcess %S timeout %lu, 0x%lx\n", PdoName, Answer->ProcessTimeout, Status);

    DevNode->Release();
    return TRUE;
}

/**
 * @brief Gives the devnode a host and answers with the devnode as the CloseProcess cookie.
 */
BOOLEAN
DrvMgrNotification::OpenProcess(
    _In_ PWDFPROCMGMT_MESSAGE_OPEN_PROCESS Request,
    _In_ IUMDFLPCPortInterface *Port,
    _In_ IUMDFLPCReply *Reply,
    _In_ ULONG MessageId,
    _In_opt_ PVOID ViewBase,
    _In_ SIZE_T ViewSize)
{
    PWDFPROCMGMT_MESSAGE_OPEN_PROCESS_REPLY Answer;
    PCWSTR KernelServiceName;
    PCWSTR PdoName;
    DmDevNode *DevNode = NULL;
    NTSTATUS ReplyStatus;
    NTSTATUS Status;

    if (!DmReadProcessNames(Request->PdoNameOffset,
                            Request->ServiceType,
                            Request->KernelSvcNameOffset,
                            ViewBase,
                            ViewSize,
                            &PdoName,
                            &KernelServiceName))
    {
        return FALSE;
    }

    if (!g_DriverManager->TryEnterOpenProcess())
    {
        Status = STATUS_DEVICE_NOT_READY;
    }
    else
    {
        Status = g_DriverManager->DeviceArrival(PdoName, Request->ServiceType, KernelServiceName, NULL, &DevNode);

        /* A devnode that still has a host never got its CloseProcess; start it over */
        if (NT_SUCCESS(Status) && DevNode->m_Process != NULL)
        {
            DPRINT1("WUDF: %S opened again without a close\n", PdoName);
            DevNode->Release();
            g_DriverManager->DeviceRemoval(DevNode);
            DevNode->Release();
            DevNode = NULL;

            Status = g_DriverManager->DeviceArrival(PdoName,
                                                    Request->ServiceType,
                                                    KernelServiceName,
                                                    NULL,
                                                    &DevNode);
        }

        if (NT_SUCCESS(Status))
            Status = DevNode->LoadProcess();

        g_DriverManager->LeaveOpenProcess();
    }

    Answer = (PWDFPROCMGMT_MESSAGE_OPEN_PROCESS_REPLY)Reply->MessageBody(sizeof(*Answer));
    Answer->Header.NtStatus = Status;
    Answer->ProcessHandle = NULL;
    if (NT_SUCCESS(Status))
    {
        /* The reflector holds this reference until it sends CloseProcess */
        DevNode->AddRef();
        Answer->ProcessHandle = DevNode;
    }

    ReplyStatus = Reply->Reply(MessageId, Port);

    DPRINT1("WUDF: OpenProcess %S, 0x%lx\n", PdoName, Status);

    if (DevNode == NULL)
        return TRUE;

    if (!NT_SUCCESS(Status) || !NT_SUCCESS(ReplyStatus))
    {
        g_DriverManager->DeviceRemoval(DevNode);
        DevNode->Release();
        if (!NT_SUCCESS(Status))
            return TRUE;
    }

    DevNode->Release();
    return TRUE;
}

/**
 * @brief Tears a devnode's host down; a failed host may get its device restarted.
 */
BOOLEAN
DrvMgrNotification::CloseProcess(
    _In_ PWDFPROCMGMT_MESSAGE_CLOSE_PROCESS Request,
    _In_ IUMDFLPCPortInterface *Port,
    _In_ IUMDFLPCReply *Reply,
    _In_ ULONG MessageId)
{
    PWDFPROCMGMT_MESSAGE_CLOSE_PROCESS_REPLY Answer;
    DmDevNode *DevNode = (DmDevNode *)Request->ProcessHandle;
    WdfDeviceStartStateType Started;
    BOOLEAN StillRunning = FALSE;
    BOOLEAN Remove = TRUE;

    /* kb checks the cookie before trusting it */
    if (!g_DriverManager->HoldsDevNode(DevNode))
    {
        DPRINT1("WUDF: CloseProcess for unknown devnode %p\n", DevNode);
        DevNode = NULL;
    }

    if (DevNode != NULL && Request->HasProblem == TRUE)
    {
        if (DevNode->m_Process != NULL)
        {
            StillRunning = DevNode->m_Process->Terminate(&Request->HostProblem);
            if (!(DevNode->m_DebugFlags & WUDF_DEBUG_MODE_ENABLED))
                DevNode->UpdateRestartParameters();

            DevNode->UnloadProcess();
        }

        Started = Request->HostProblem.DeviceStarted;
        if (DevNode->IsCurrentlyPooled())
            Remove = (Started == WudfDeviceStartState_Removed);
        else
            Remove = (Started != WudfDeviceStartState_Started);

        if (!Remove)
        {
            if (DevNode->m_DebugFlags & WUDF_DEBUG_MODE_ENABLED)
                Remove = TRUE;
            else
                Remove = !g_DriverManager->PostRestartDevice(DevNode);
        }
    }

    /* A queued restart keeps the cookie reference until it is done */
    if (DevNode != NULL && Remove)
    {
        g_DriverManager->DeviceRemoval(DevNode);
        DevNode->Release();
    }

    Answer = (PWDFPROCMGMT_MESSAGE_CLOSE_PROCESS_REPLY)Reply->MessageBody(sizeof(*Answer));
    Answer->Header.NtStatus = StillRunning ? STATUS_UNSUCCESSFUL : STATUS_SUCCESS;
    Reply->Reply(MessageId, Port);

    return TRUE;
}

/**
 * @brief Client connection to a host port; only a LocalService server is accepted.
 */
NTSTATUS
DrvMgrNotification::ConnectToHost(
    _In_ PCWSTR PortName,
    _In_ HANDLE HostProcessId,
    _Out_ IUMDFLPCCommPortInterface **Port)
{
    BYTE SidBuffer[SECURITY_MAX_SID_SIZE];
    DWORD SidCb = sizeof(SidBuffer);

    *Port = NULL;

    if (!CreateWellKnownSid(WinLocalServiceSid, NULL, SidBuffer, &SidCb))
        return STATUS_INSUFFICIENT_RESOURCES;

    return m_Lpc->Connect(PortName,
                          this,
                          HostProcessId,
                          (PSID)SidBuffer,
                          NULL,
                          ClientIdNotSpecified,
                          WUDF_LPC_MAX_MESSAGE_LENGTH,
                          Port);
}

NTSTATUS
DrvMgrNotification::SetAccessControl(
    _In_ HANDLE Process,
    _In_ PWSTR PortName)
{
    return m_Listener->SetAccessControl(Process, PortName);
}

VOID
STDMETHODCALLTYPE
DrvMgrNotification::Message(
    _In_ IUMDFLPCPortInterface *Port,
    _In_ PPORT_MESSAGE Message,
    _In_ MODE RequestorMode,
    _In_ ULONG MessageId,
    _In_ PVOID Body,
    _In_ USHORT BodyCb,
    _In_opt_ PVOID ViewBase,
    _In_ SIZE_T ViewSize)
{
    PWUDFMESSAGE_HEADER Header = (PWUDFMESSAGE_HEADER)Body;
    IUMDFLPCReply *Reply;
    BOOLEAN Answered = FALSE;
    ULONG FailureCb;
    struct
    {
        NTSTATUS Status;
        UCHAR Padding[12];
    } Failure;

    UNREFERENCED_PARAMETER(Message);

    /* Empty bodies and user mode senders get no answer at all */
    if (BodyCb == 0 || RequestorMode != KernelMode)
        return;

    EnterCriticalSection(&m_Lock);
    Reply = m_Deleting ? NULL : (IUMDFLPCReply *)Port->GetContext();
    if (Reply != NULL)
        Reply->AddRef();
    LeaveCriticalSection(&m_Lock);

    /* Handlers run unlocked; OpenProcess waits for a whole host to start */
    if (Reply != NULL)
    {
        switch (Header->Message)
        {
            case WdfProcMgmt_Message_ControlObjectName:
                if (BodyCb >= sizeof(WDFPROCMGMT_MESSAGE_CONTROL_OBJECT_NAME))
                {
                    Answered = ControlObjectName((PWDFPROCMGMT_MESSAGE_CONTROL_OBJECT_NAME)Body,
                                                 Port,
                                                 Reply,
                                                 MessageId,
                                                 ViewBase,
                                                 ViewSize);
                }
                break;

            case WdfProcMgmt_Message_QueryProcess:
                if (BodyCb >= sizeof(WDFPROCMGMT_MESSAGE_QUERY_PROCESS))
                {
                    Answered = QueryProcess((PWDFPROCMGMT_MESSAGE_QUERY_PROCESS)Body,
                                            Port,
                                            Reply,
                                            MessageId,
                                            ViewBase,
                                            ViewSize);
                }
                break;

            case WdfProcMgmt_Message_OpenProcess:
                if (BodyCb >= sizeof(WDFPROCMGMT_MESSAGE_OPEN_PROCESS))
                {
                    Answered = OpenProcess((PWDFPROCMGMT_MESSAGE_OPEN_PROCESS)Body,
                                           Port,
                                           Reply,
                                           MessageId,
                                           ViewBase,
                                           ViewSize);
                }
                break;

            case WdfProcMgmt_Message_CloseProcess:
                if (BodyCb >= sizeof(WDFPROCMGMT_MESSAGE_CLOSE_PROCESS))
                {
                    Answered = CloseProcess((PWDFPROCMGMT_MESSAGE_CLOSE_PROCESS)Body,
                                            Port,
                                            Reply,
                                            MessageId);
                }
                break;

            default:
                DPRINT1("WUDF: Unknown process management message 0x%x\n", Header->Message);
                break;
        }

        Reply->Release();
    }

    if (Answered)
        return;

    /* Fail the request with a reply sized for its message type */
    switch (Header->Message)
    {
        case WdfProcMgmt_Message_ControlObjectName:
        case WdfProcMgmt_Message_CloseProcess:
            FailureCb = sizeof(WDFPROCMGMT_MESSAGE_CONTROL_OBJECT_NAME_REPLY);
            break;

        case WdfProcMgmt_Message_QueryProcess:
            FailureCb = sizeof(WDFPROCMGMT_MESSAGE_QUERY_PROCESS_REPLY);
            break;

        case WdfProcMgmt_Message_OpenProcess:
            FailureCb = sizeof(WDFPROCMGMT_MESSAGE_OPEN_PROCESS_REPLY);
            break;

        default:
            return;
    }

    RtlZeroMemory(&Failure, sizeof(Failure));
    Failure.Status = STATUS_UNSUCCESSFUL;
    Port->FastReply(MessageId, &Failure, FailureCb);
}
