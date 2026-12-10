/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Communication and connection ports
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "lpcp.h"

/* Connection request body: message number and client kind */
typedef struct _LPC_CONNECT_REQUEST
{
    PORT_MESSAGE Header;
    UCHAR Body[LPC_CONNECT_DATA_LENGTH];
} LPC_CONNECT_REQUEST, *PLPC_CONNECT_REQUEST;

static
NTSTATUS
LpcStatusFromWin32(
    _In_ DWORD Error)
{
    switch (Error)
    {
        case ERROR_SUCCESS:
            return STATUS_SUCCESS;
        case ERROR_NOT_ENOUGH_MEMORY:
        case ERROR_OUTOFMEMORY:
            return STATUS_NO_MEMORY;
        case ERROR_INVALID_PARAMETER:
            return STATUS_INVALID_PARAMETER;
        case ERROR_ACCESS_DENIED:
            return STATUS_ACCESS_DENIED;
        case ERROR_INVALID_HANDLE:
            return STATUS_INVALID_HANDLE;
        case ERROR_NO_SYSTEM_RESOURCES:
            return STATUS_INSUFFICIENT_RESOURCES;
        default:
            return STATUS_UNSUCCESSFUL;
    }
}

static
MODE
LpcSenderMode(
    _In_ PPORT_MESSAGE Message)
{
    return (Message->u2.s2.Type & LPC_KERNELMODE_MESSAGE) ? KernelMode : UserMode;
}

/* Base port */

LpcPort::LpcPort(
    _In_ PLPC_PORT_SETUP Setup,
    _In_opt_ LpcObject *Parent) :
    LpcObject(Setup->Name, Parent),
    m_ReceiveAttributes(NULL),
    m_Notification(NULL),
    m_Context(NULL),
    m_Core(Setup->Engine->m_Core),
    m_Handle(NULL),
    m_Engine(Setup->Engine),
    m_MaxMessageLength(Setup->MaxMessageLength != 0 ? Setup->MaxMessageLength : WUDF_LPC_MAX_MESSAGE_LENGTH),
    m_Owner(Setup->Owner)
{
    SIZE_T Needed = 0;
    NTSTATUS Status = m_Status;

    if (!NT_SUCCESS(Status))
        goto Exit;

    if (Setup->Name == NULL || Setup->Notification == NULL)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    /* Room for the context and view attributes of every received message */
    Status = m_Core->InitializeMessageAttribute(ALPC_MESSAGE_CONTEXT_ATTRIBUTE | ALPC_MESSAGE_VIEW_ATTRIBUTE,
                                                NULL,
                                                0,
                                                &Needed);
    if (Status != STATUS_BUFFER_TOO_SMALL)
    {
        if (NT_SUCCESS(Status))
            Status = STATUS_INVALID_DEVICE_STATE;
        goto Exit;
    }

    m_ReceiveAttributes = (PALPC_MESSAGE_ATTRIBUTES)new UCHAR[Needed];
    if (m_ReceiveAttributes == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Exit;
    }

    Status = m_Core->InitializeMessageAttribute(ALPC_MESSAGE_CONTEXT_ATTRIBUTE | ALPC_MESSAGE_VIEW_ATTRIBUTE,
                                                m_ReceiveAttributes,
                                                Needed,
                                                &Needed);
    if (NT_SUCCESS(Status))
        m_Notification = Setup->Notification;

Exit:
    SetStatus(Status);
}

LpcPort::~LpcPort()
{
    VERIFY_STATIC("port context still set at teardown", m_Context == NULL);

    if (m_Handle != NULL)
        m_Core->DeletePort(m_Handle);

    delete[] (PUCHAR)m_ReceiveAttributes;
}

NTSTATUS
LpcPort::QueryPort(
    _In_ REFIID Iid,
    _Out_ PVOID *Object)
{
    if (IsEqualIID(Iid, IID_WdfLpcPort))
    {
        *Object = this;
        return STATUS_SUCCESS;
    }

    *Object = NULL;
    return STATUS_NOINTERFACE;
}

NTSTATUS
LpcPort::Impersonate(
    _In_ SECURITY_IMPERSONATION_LEVEL Level,
    _In_ PPORT_MESSAGE Message)
{
    return m_Core->ImpersonateClientOfPort(m_Handle, Message, Level, NULL);
}

BOOLEAN
LpcPort::Dispatch(
    _In_ PPORT_MESSAGE Message,
    _In_ PALPC_MESSAGE_ATTRIBUTES Attributes)
{
    PALPC_CONTEXT_ATTR Context;
    PALPC_DATA_VIEW_ATTR View = NULL;
    LpcMessage *Pending;
    PVOID Body = Message + 1;

    Context = (PALPC_CONTEXT_ATTR)AlpcGetMessageAttribute(Attributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    if (Attributes->ValidAttributes & ALPC_MESSAGE_VIEW_ATTRIBUTE)
        View = (PALPC_DATA_VIEW_ATTR)AlpcGetMessageAttribute(Attributes, ALPC_MESSAGE_VIEW_ATTRIBUTE);

    Pending = (LpcMessage *)Context->MessageContext;

    switch (LPC_MESSAGE_KIND(Message))
    {
        case LPC_REQUEST:
        case LPC_DATAGRAM:
        {
            if (!LpcValidateRequest((PWUDFMESSAGE_HEADER)Body, Message->u1.s1.DataLength))
                return FALSE;

            m_Notification->Message(AsPortInterface(),
                                    Message,
                                    LpcSenderMode(Message),
                                    Message->MessageId,
                                    Body,
                                    Message->u1.s1.DataLength,
                                    View ? View->ViewBase : NULL,
                                    View ? View->ViewSize : 0);
            return TRUE;
        }

        case LPC_REPLY:
        {
            if (Pending != NULL)
            {
                Pending->CompleteReply((PWUDFMESSAGE_REPLY_HEADER)Body,
                                       Message->u1.s1.DataLength,
                                       NULL);
            }
            return TRUE;
        }

        case LPC_PORT_CLOSED:
        {
            m_Notification->PortIsClosed(AsCommPort());
            return TRUE;
        }

        case LPC_CONNECTION_REPLY:
            return TRUE;

        case LPC_CANCELED:
        {
            WUDFMESSAGE_REPLY_HEADER Reply;
            WUDF_PROBLEM Problem;

            if (Pending == NULL)
                return TRUE;

            RtlZeroMemory(&Problem, sizeof(Problem));
            Problem.Detector = m_Owner;
            Problem.ExitCode = WdfHostExit_CodeUnknown;
            Problem.Operation = WudfOperation_Invalid;
            Problem.Message = WudfMsg_Reserved;
            Problem.IrpInfo = 0;
            Problem.Status = (NTSTATUS)-1;
            Problem.DeviceStarted = WudfDeviceStartState_Unknown;

            /* A canceled request either ran out of time or lost its peer */
            Problem.ProblemCode = Pending->m_TimedOut ? WudfProblem_Timeout : WudfProblem_Disconnect;
            Pending->m_TimedOut = FALSE;

            Reply.NtStatus = STATUS_DRIVER_PROCESS_TERMINATED;
            Pending->CompleteReply(&Reply, sizeof(Reply), &Problem);
            return TRUE;
        }

        default:
            VERIFY_STATIC("Unknown Message Type", FALSE);
            return FALSE;
    }
}

/* Communication port */

LpcCommPort::LpcCommPort(
    _In_ PLPC_PORT_SETUP Setup,
    _In_opt_ LpcList *List) :
    LpcPort(Setup, List),
    m_HomeList(NULL),
    m_Pending(NULL),
    m_PeerProcessId(Setup->PeerProcessId),
    m_TimerPacket(NULL),
    m_FastReply(NULL),
    m_FastReplyAttributes(NULL),
    m_FastReplyBody(NULL),
    m_TimedRequests(0),
    m_TimerPacketActive(FALSE),
    m_CloseSeen(FALSE),
    m_ClientIdentifier(Setup->ClientIdentifier)
{
    LPC_CONNECT_REQUEST Request;
    PALPC_DATA_VIEW_ATTR View;
    SIZE_T Needed = 0;
    NTSTATUS Status = m_Status;

    if (!NT_SUCCESS(Status))
        goto Exit;

    /* The fast reply message is built once and reused under the port lock */
    m_FastReply = (PPORT_MESSAGE)new UCHAR[sizeof(PORT_MESSAGE) + LPC_FAST_REPLY_MAX_BODY];
    if (m_FastReply == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Exit;
    }

    RtlZeroMemory(m_FastReply, sizeof(PORT_MESSAGE) + LPC_FAST_REPLY_MAX_BODY);
    m_FastReply->u2.s2.Type = LPC_REPLY;
    m_FastReplyBody = m_FastReply + 1;

    Status = m_Core->InitializeMessageAttribute(ALPC_MESSAGE_VIEW_ATTRIBUTE, NULL, 0, &Needed);
    if (Status != STATUS_BUFFER_TOO_SMALL)
    {
        if (NT_SUCCESS(Status))
            Status = STATUS_INVALID_DEVICE_STATE;
        goto Exit;
    }

    m_FastReplyAttributes = (PALPC_MESSAGE_ATTRIBUTES)new UCHAR[Needed];
    if (m_FastReplyAttributes == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Exit;
    }

    RtlZeroMemory(m_FastReplyAttributes, Needed);
    Status = m_Core->InitializeMessageAttribute(ALPC_MESSAGE_VIEW_ATTRIBUTE,
                                                m_FastReplyAttributes,
                                                Needed,
                                                &Needed);
    if (!NT_SUCCESS(Status))
        goto Exit;

    /* Replies always unmap the view the request carried */
    m_FastReplyAttributes->ValidAttributes |= ALPC_MESSAGE_VIEW_ATTRIBUTE;
    View = (PALPC_DATA_VIEW_ATTR)AlpcGetMessageAttribute(m_FastReplyAttributes, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    View->Flags = ALPC_VIEWFLG_UNMAP_EXISTING;

    m_TimerPacket = new LpcTimerPacket(TimerTick, this);
    if (m_TimerPacket == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Exit;
    }

    m_Pending = new LpcList();
    if (m_Pending == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Exit;
    }

    Status = m_Pending->m_Status;
    if (!NT_SUCCESS(Status))
    {
        m_Pending->Retire();
        m_Pending->ReleaseAndWait();
        m_Pending = NULL;
        goto Exit;
    }

    if (Setup->ServerSide)
    {
        /* Accepted ports get their handle from AcceptConnectPort */
        m_Handle = Setup->PortHandle;
    }
    else
    {
        RtlZeroMemory(&Request, sizeof(Request));
        Request.Header.u1.s1.DataLength = LPC_CONNECT_DATA_LENGTH;
        Request.Header.u1.s1.TotalLength = sizeof(Request);
        ((PWUDFMESSAGE_CONNECT)Request.Body)->Header.Message = WudfMsg_Connect;
        ((PWUDFMESSAGE_CONNECT)Request.Body)->ClientIdentifier = m_ClientIdentifier;

        Status = m_Core->Connect(&m_Handle,
                                 m_Name,
                                 Setup->ServerSid,
                                 &Request.Header,
                                 Setup->AsyncConnect,
                                 m_MaxMessageLength,
                                 NULL);
        if (!NT_SUCCESS(Status))
            goto Exit;

        Status = STATUS_SUCCESS;
    }

    m_HomeList = List;
    if (List != NULL)
        List->Push(this);

Exit:
    SetStatus(Status);
}

LpcCommPort::~LpcCommPort()
{
    VERIFY_STATIC("communication port destroyed before MarkForDelete", m_Retired);

    delete[] (PUCHAR)m_FastReply;
    delete[] (PUCHAR)m_FastReplyAttributes;

    if (m_Pending != NULL)
    {
        m_Pending->Retire();
        m_Pending->ReleaseAndWait();
    }

    if (m_TimerPacket != NULL)
        m_TimerPacket->Release();
}

ULONG
STDMETHODCALLTYPE
LpcCommPort::AddRef(VOID)
{
    return AddRefObject();
}

ULONG
STDMETHODCALLTYPE
LpcCommPort::Release(VOID)
{
    return ReleaseObject();
}

NTSTATUS
STDMETHODCALLTYPE
LpcCommPort::QueryInterface(
    _In_ REFIID Iid,
    _Out_ PVOID *Object)
{
    if (IsEqualIID(Iid, IID_IUMDFUnknown))
    {
        *Object = static_cast<IUMDFLPCCommPortInterface *>(this);
        return STATUS_SUCCESS;
    }

    return QueryPort(Iid, Object);
}

VOID
STDMETHODCALLTYPE
LpcCommPort::MarkForDelete(VOID)
{
    Retire();
}

VOID
LpcCommPort::Retire(VOID)
{
    if (m_HomeList != NULL)
        m_HomeList->Unlink(this, NULL);

    if (NT_SUCCESS(m_Status))
        Disconnect();

    m_Retired = TRUE;
}

VOID
STDMETHODCALLTYPE
LpcCommPort::SetContext(
    _In_opt_ PVOID Context)
{
    m_Context = Context;
}

PVOID
STDMETHODCALLTYPE
LpcCommPort::GetContext(VOID)
{
    return m_Context;
}

NTSTATUS
STDMETHODCALLTYPE
LpcCommPort::ImpersonateClient(
    _In_ SECURITY_IMPERSONATION_LEVEL Level,
    _In_ PPORT_MESSAGE Message)
{
    return Impersonate(Level, Message);
}

VOID
STDMETHODCALLTYPE
LpcCommPort::FastReply(
    _In_ ULONG MessageId,
    _In_reads_bytes_(BodyCb) PVOID Body,
    _In_ ULONG BodyCb)
{
    VERIFY_STATIC("reply buffer too large", BodyCb <= LPC_FAST_REPLY_MAX_BODY);
    VERIFY_STATIC("reply buffer too large", BodyCb + sizeof(PORT_MESSAGE) <= MAXSHORT);

    LockObject();

    m_FastReply->u1.s1.DataLength = (CSHORT)BodyCb;
    m_FastReply->u1.s1.TotalLength = (CSHORT)(BodyCb + sizeof(PORT_MESSAGE));
    m_FastReply->MessageId = MessageId;
    RtlCopyMemory(m_FastReplyBody, Body, BodyCb);

    Transmit(ALPC_MSGFLG_RELEASE_MESSAGE, m_FastReply, m_FastReplyAttributes, 0, FALSE);

    UnlockObject();
}

HANDLE
STDMETHODCALLTYPE
LpcCommPort::PeerProcessId(VOID)
{
    return m_PeerProcessId;
}

VOID
STDMETHODCALLTYPE
LpcCommPort::Disconnect(VOID)
{
    if (m_Handle != NULL)
        m_Core->DisconnectPort(m_Handle, 0);

    /* Anything still waiting on a reply is canceled now */
    LockObject();
    ExpireMessages(TRUE);
    UnlockObject();
}

NTSTATUS
STDMETHODCALLTYPE
LpcCommPort::CreateSecurityContext(
    _In_ PSECURITY_QUALITY_OF_SERVICE Qos,
    _In_opt_ PVOID Reserved,
    _Out_ PHANDLE SecurityContext)
{
    return m_Core->CreateSecurityContext(m_Handle, Qos, Reserved, SecurityContext);
}

NTSTATUS
STDMETHODCALLTYPE
LpcCommPort::DeleteSecurityContext(
    _In_ HANDLE SecurityContext)
{
    return m_Core->DeleteSecurityContext(m_Handle, SecurityContext);
}

BOOL
STDMETHODCALLTYPE
LpcCommPort::FindMessage(
    _In_ ULONG MessageId,
    _Out_ IUMDFLPCMessage **Message,
    _Out_opt_ PVOID *LockTicket)
{
    LpcObject *Object;
    LpcMessage *Match = NULL;

    m_Pending->LockObject();

    if (MessageId != 0)
    {
        for (Object = m_Pending->m_First; Object != NULL; Object = Object->m_Next)
        {
            LpcMessage *Candidate = static_cast<LpcMessage *>(Object);

            if (!Candidate->m_Retired && Candidate->ContextAttribute()->MessageId == MessageId)
            {
                Match = Candidate;
                Match->AddRefObject();
                break;
            }
        }
    }

    m_Pending->UnlockObject();

    if (LockTicket != NULL)
    {
        *LockTicket = NULL;

        if (Match != NULL)
        {
            *LockTicket = Match->LockForReply();

            /* Already answered; the caller has nothing left to complete */
            if (*LockTicket == NULL)
            {
                Match->ReleaseObject();
                Match = NULL;
            }
        }
    }

    *Message = Match;
    return Match != NULL;
}

WUDF_LPC_CLIENT_IDENTIFIER
STDMETHODCALLTYPE
LpcCommPort::GetClientIdentifier(VOID)
{
    return m_ClientIdentifier;
}

/* Called with the port lock held after a timed request leaves the pending list */
VOID
LpcCommPort::DropTimedRequest(VOID)
{
    ULONG Previous = m_TimedRequests;

    m_TimedRequests -= 1;

    if (Previous != 1 || !m_TimerPacketActive)
        return;

    if (m_Engine->m_Timer != NULL)
        m_Engine->m_Timer->UninstallCallbackPacket(m_TimerPacket);

    m_TimerPacketActive = FALSE;
}

BOOLEAN
LpcCommPort::Dispatch(
    _In_ PPORT_MESSAGE Message,
    _In_ PALPC_MESSAGE_ATTRIBUTES Attributes)
{
    PALPC_CONTEXT_ATTR Context;
    LpcMessage *Pending;
    BOOLEAN Found = FALSE;

    switch (LPC_MESSAGE_KIND(Message))
    {
        case LPC_REQUEST:
        case LPC_DATAGRAM:
        {
            /* Drop traffic from anything but the process this port was opened for */
            if (m_PeerProcessId != NULL && Message->ClientId.UniqueProcess != m_PeerProcessId)
                return TRUE;
            break;
        }

        case LPC_PORT_CLOSED:
        {
            LockObject();
            m_CloseSeen = TRUE;
            UnlockObject();
            break;
        }

        case LPC_REPLY:
        case LPC_CANCELED:
        {
            Context = (PALPC_CONTEXT_ATTR)AlpcGetMessageAttribute(Attributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
            Pending = (LpcMessage *)Context->MessageContext;
            if (Pending == NULL)
                break;

            /* Only the first reply or cancel for a request gets through */
            LockObject();
            m_Pending->Unlink(Pending, &Found);
            if (Found && Pending->m_HasTimeout)
                DropTimedRequest();
            UnlockObject();

            if (!Found)
                return FALSE;
            break;
        }

        default:
            break;
    }

    return LpcPort::Dispatch(Message, Attributes);
}

NTSTATUS
LpcCommPort::Transmit(
    _In_ ULONG Flags,
    _In_ PPORT_MESSAGE Message,
    _In_opt_ PALPC_MESSAGE_ATTRIBUTES Attributes,
    _In_ ULONG TimeoutSeconds,
    _In_ BOOLEAN ReplyExpected)
{
    PALPC_CONTEXT_ATTR Context;
    LpcMessage *Request;
    NTSTATUS Status;

    if (!ReplyExpected)
    {
        /* Waits out any timer pass that is walking the pending list */
        LockObject();
        UnlockObject();

        Status = m_Core->SendMessage(m_Handle, Flags, Message, Attributes);

        LockObject();
        UnlockObject();
        return Status;
    }

    Context = (PALPC_CONTEXT_ATTR)AlpcGetMessageAttribute(Attributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    Request = (LpcMessage *)Context->MessageContext;
    Request->AddRefObject();

    LockObject();

    if (Request->m_HasTimeout)
    {
        if (m_TimedRequests == MAXULONG)
        {
            Request->ReleaseObject();
            UnlockObject();
            return STATUS_IMPLEMENTATION_LIMIT;
        }

        m_TimedRequests++;
        Request->m_SecondsLeft = 0;
    }

    /* Listed before sending so a fast reply always finds it */
    m_Pending->Push(Request);
    UnlockObject();

    Status = m_Core->SendMessage(m_Handle, Flags, Message, Attributes);

    LockObject();

    if (NT_SUCCESS(Status))
    {
        Request->m_SecondsLeft = TimeoutSeconds;

        if (Request->m_HasTimeout && m_TimedRequests != 0 && !m_TimerPacketActive)
        {
            if (m_Engine->m_Timer != NULL)
                m_Engine->m_Timer->InstallCallbackPacket(m_TimerPacket);

            m_TimerPacketActive = TRUE;
        }
    }
    else
    {
        m_Pending->Unlink(Request, NULL);
        if (Request->m_HasTimeout)
            DropTimedRequest();
    }

    UnlockObject();
    Request->ReleaseObject();

    return Status;
}

/* Caller holds the port lock */
VOID
LpcCommPort::ExpireMessages(
    _In_ BOOLEAN Force)
{
    LpcObject *Object;
    ULONG Extension;
    NTSTATUS Status;

    if (m_Pending == NULL)
        return;

    m_Pending->LockObject();

    for (Object = m_Pending->m_First; Object != NULL; Object = Object->m_Next)
    {
        LpcMessage *Request = static_cast<LpcMessage *>(Object);

        if (Request->m_Retired)
            continue;

        if (!Force)
        {
            /* Zero means no deadline is running for this request */
            if (Request->m_SecondsLeft == 0)
                continue;

            Request->m_SecondsLeft -= 1;
            if (Request->m_SecondsLeft != 0)
                continue;

            Extension = 0;
            if (NT_SUCCESS(Request->AskForMoreTime(&Extension)) && Extension != 0)
            {
                Request->m_SecondsLeft = Extension;
                continue;
            }
        }

        DbgPrintEx(WUDF_DPFLTR_ID, 0, "UMDF: IPC detected that the message to host timed out\n");

        Status = m_Core->CancelMessage(m_Handle, LPC_CANCEL_FLAGS, Request->ContextAttribute());
        if (NT_SUCCESS(Status))
            Request->m_TimedOut = TRUE;
    }

    m_Pending->UnlockObject();
}

VOID
NTAPI
LpcCommPort::TimerTick(
    _In_opt_ PVOID Context)
{
    LpcCommPort *Port = (LpcCommPort *)Context;

    Port->LockObject();
    Port->ExpireMessages(FALSE);
    Port->UnlockObject();
}

/* Connection port */

LpcConnPort::LpcConnPort(
    _In_ PLPC_PORT_SETUP Setup,
    _In_ LpcList *List) :
    LpcPort(Setup, List),
    m_HomeList(NULL),
    m_CommPorts(NULL),
    m_BypassProcessIdCheck(Setup->BypassProcessIdCheck),
    m_ExpectSecureClient(FALSE),
    m_SecureClientEvent(NULL)
{
    PSECURITY_DESCRIPTOR Descriptor;
    NTSTATUS Status = m_Status;

    if (!NT_SUCCESS(Status))
        goto Exit;

    if (IsSecureCompanionHost())
    {
        m_SecureClientEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
        if (m_SecureClientEvent == NULL)
        {
            Status = LpcStatusFromWin32(GetLastError());
            goto Exit;
        }
    }

    if (Setup->CommPorts == NULL)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    m_CommPorts = Setup->CommPorts;
    m_CommPorts->AddRefObject();

    Descriptor = g_LibrarySecurity->AllocateSecurityDescriptor(Setup->ServerSids, Setup->ServerSidCount);
    if (Descriptor == NULL)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    Status = m_Core->Listen(m_Name, Descriptor, m_MaxMessageLength, &m_Handle);
    if (NT_SUCCESS(Status))
    {
        m_HomeList = List;
        if (List != NULL)
            List->Push(this);
    }
    else
    {
        UmdfDbgPrint("UMDF: listening on %S failed %#x\n", m_Name, Status);
    }

    delete[] (PUCHAR)Descriptor;

Exit:
    SetStatus(Status);
}

LpcConnPort::~LpcConnPort()
{
    VERIFY_STATIC("connection port destroyed before MarkForDelete", m_Retired);

    if (m_CommPorts != NULL)
        m_CommPorts->ReleaseObject();

    if (m_SecureClientEvent != NULL)
        CloseHandle(m_SecureClientEvent);
}

ULONG
STDMETHODCALLTYPE
LpcConnPort::AddRef(VOID)
{
    return AddRefObject();
}

ULONG
STDMETHODCALLTYPE
LpcConnPort::Release(VOID)
{
    return ReleaseObject();
}

NTSTATUS
STDMETHODCALLTYPE
LpcConnPort::QueryInterface(
    _In_ REFIID Iid,
    _Out_ PVOID *Object)
{
    if (IsEqualIID(Iid, IID_IUMDFUnknown))
    {
        *Object = static_cast<IUMDFLPCConnPortInterface *>(this);
        return STATUS_SUCCESS;
    }

    return QueryPort(Iid, Object);
}

VOID
STDMETHODCALLTYPE
LpcConnPort::MarkForDelete(VOID)
{
    Retire();
}

VOID
LpcConnPort::Retire(VOID)
{
    if (m_HomeList != NULL)
        m_HomeList->Unlink(this, NULL);

    m_Retired = TRUE;
}

VOID
STDMETHODCALLTYPE
LpcConnPort::SetContext(
    _In_opt_ PVOID Context)
{
    m_Context = Context;
}

PVOID
STDMETHODCALLTYPE
LpcConnPort::GetContext(VOID)
{
    return m_Context;
}

NTSTATUS
STDMETHODCALLTYPE
LpcConnPort::ImpersonateClient(
    _In_ SECURITY_IMPERSONATION_LEVEL Level,
    _In_ PPORT_MESSAGE Message)
{
    return Impersonate(Level, Message);
}

VOID
STDMETHODCALLTYPE
LpcConnPort::FastReply(
    _In_ ULONG MessageId,
    _In_reads_bytes_(BodyCb) PVOID Body,
    _In_ ULONG BodyCb)
{
    UNREFERENCED_PARAMETER(MessageId);
    UNREFERENCED_PARAMETER(Body);
    UNREFERENCED_PARAMETER(BodyCb);

    VERIFY_STATIC("not supported", FALSE);
}

NTSTATUS
STDMETHODCALLTYPE
LpcConnPort::SetAccessControl(
    _In_ HANDLE Token,
    _In_opt_ PWSTR Sddl)
{
    return m_Core->SetAccessControl(m_Handle, Token, Sddl);
}

NTSTATUS
STDMETHODCALLTYPE
LpcConnPort::ClearAccessControl(
    _In_ HANDLE Token)
{
    return m_Core->ClearAccessControl(m_Handle, Token);
}

HANDLE
STDMETHODCALLTYPE
LpcConnPort::GetPortHandle(VOID)
{
    return m_Handle;
}

BOOLEAN
LpcConnPort::IsSecureCompanionHost(VOID)
{
    return m_Owner == WdfComponentHost && g_SecureMode;
}

NTSTATUS
LpcConnPort::Transmit(
    _In_ ULONG Flags,
    _In_ PPORT_MESSAGE Message,
    _In_opt_ PALPC_MESSAGE_ATTRIBUTES Attributes,
    _In_ ULONG TimeoutSeconds,
    _In_ BOOLEAN ReplyExpected)
{
    UNREFERENCED_PARAMETER(TimeoutSeconds);
    UNREFERENCED_PARAMETER(ReplyExpected);

    return m_Core->SendMessage(m_Handle, Flags, Message, Attributes);
}

BOOLEAN
LpcConnPort::AcceptClient(
    _In_ PPORT_MESSAGE Message,
    _In_ PALPC_MESSAGE_ATTRIBUTES Attributes)
{
    PWUDFMESSAGE_CONNECT Request = (PWUDFMESSAGE_CONNECT)(Message + 1);
    ALPC_PORT_ATTRIBUTES PortAttributes;
    LPC_PORT_SETUP Setup;
    LpcCommPort *Port;
    IUMDFLPCCommPortInterface *PortInterface;
    NTSTATUS Status;

    VERIFY_STATIC("connection port dispatched a non connection message",
                  LPC_MESSAGE_KIND(Message) == LPC_CONNECTION_REQUEST);

    if (Message->u1.s1.DataLength < sizeof(*Request))
        return FALSE;

    RtlZeroMemory(&Setup, sizeof(Setup));
    Setup.Name = m_Name;
    Setup.Notification = m_Notification;
    Setup.Engine = m_Engine;
    Setup.MaxMessageLength = m_MaxMessageLength;
    Setup.Owner = m_Owner;
    Setup.PeerProcessId = m_BypassProcessIdCheck ? NULL : Message->ClientId.UniqueProcess;
    Setup.ClientIdentifier = Request->ClientIdentifier;
    Setup.ServerSide = TRUE;

    Port = LpcCreateCommPort(m_CommPorts, &Setup, &Status);
    if (Port == NULL)
        return FALSE;

    PortInterface = Port;
    Port->AddRefObject();

    Status = m_Notification->PortIsConnected(this,
                                             PortInterface,
                                             Message->ClientId.UniqueProcess,
                                             LpcSenderMode(Message));
    if (!NT_SUCCESS(Status))
    {
        Port->ReleaseObject();
        return FALSE;
    }

    /* A kernel client of a secure companion may race its first request ahead of us */
    if (IsSecureCompanionHost() && (Message->u2.s2.Type & LPC_KERNELMODE_MESSAGE))
        m_ExpectSecureClient = TRUE;

    LpcFillPortLimits(&PortAttributes, ALPC_PORFLG_ALLOW_LPC_REQUESTS, m_MaxMessageLength);

    Status = m_Core->AcceptConnectPort(&Port->m_Handle,
                                       m_Handle,
                                       0,
                                       NULL,
                                       &PortAttributes,
                                       NULL,
                                       Message,
                                       Attributes,
                                       TRUE);
    Port->ReleaseObject();

    if (!NT_SUCCESS(Status))
    {
        m_Notification->PortIsClosed(PortInterface);
        return FALSE;
    }

    if (m_ExpectSecureClient)
    {
        SetEvent(m_SecureClientEvent);
        m_ExpectSecureClient = FALSE;
    }

    return TRUE;
}

BOOLEAN
LpcConnPort::Dispatch(
    _In_ PPORT_MESSAGE Message,
    _In_ PALPC_MESSAGE_ATTRIBUTES Attributes)
{
    PALPC_CONTEXT_ATTR Context;
    LpcPort *Target;
    BOOLEAN Handled;

    if (LPC_MESSAGE_KIND(Message) == LPC_CONNECTION_REQUEST)
        return AcceptClient(Message, Attributes);

    /* Everything else belongs to one of the accepted communication ports */
    Context = (PALPC_CONTEXT_ATTR)AlpcGetMessageAttribute(Attributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);

    Target = LpcFindPortByHandle(m_CommPorts, Context->PortContext);
    if (Target == NULL && m_ExpectSecureClient && (Message->u2.s2.Type & LPC_KERNELMODE_MESSAGE))
    {
        if (WaitForSingleObject(m_SecureClientEvent, LPC_SECURE_CLIENT_WAIT_MS) == WAIT_OBJECT_0)
            Target = LpcFindPortByHandle(m_CommPorts, Context->PortContext);
    }

    if (Target == NULL)
    {
        UmdfDbgPrint("UMDF: no communication port for message type %#x\n", LPC_MESSAGE_KIND(Message));
        return FALSE;
    }

    Handled = Target->Dispatch(Message, Attributes);
    Target->ReleaseObject();
    return Handled;
}
