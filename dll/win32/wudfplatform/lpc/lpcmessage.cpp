/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Requests sent over a communication port and the replies to them
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "lpcp.h"

/* Every request carries room for these three attributes */
#define LPC_MESSAGE_ATTRIBUTES \
    (ALPC_MESSAGE_SECURITY_ATTRIBUTE | ALPC_MESSAGE_VIEW_ATTRIBUTE | ALPC_MESSAGE_CONTEXT_ATTRIBUTE)

/* Port messages are limited to a 16 bit total length */
#define LPC_MAX_TOTAL_LENGTH 0xFFFF

static
SIZE_T
LpcLarger(
    _In_ SIZE_T First,
    _In_ SIZE_T Second)
{
    return (First > Second) ? First : Second;
}

static
SIZE_T
LpcRoundToQuad(
    _In_ SIZE_T Value)
{
    return (Value + sizeof(ULONGLONG) - 1) & ~(SIZE_T)(sizeof(ULONGLONG) - 1);
}

/* An overflowing length is simply refused; a merely oversized one is a caller bug */
static
BOOLEAN
LpcBodyFits(
    _In_ SIZE_T BodyCb)
{
    if (BodyCb + sizeof(PORT_MESSAGE) < BodyCb)
        return FALSE;

    if (BodyCb + sizeof(PORT_MESSAGE) > LPC_MAX_TOTAL_LENGTH)
    {
        VERIFY_STATIC("message body does not fit a port message", FALSE);
        return FALSE;
    }

    return TRUE;
}

/* Request */

NTSTATUS
LpcMessage::Create(
    _In_ LpcCommPort *Port,
    _In_ BOOLEAN Reserve,
    _In_ SIZE_T BodyCb,
    _In_ SIZE_T ReplyCb,
    _In_ SIZE_T DataCb,
    _In_ SIZE_T ReplyDataCb,
    _In_opt_ PALPC_SECURITY_ATTR Security,
    _Out_ IUMDFLPCMessage **Message)
{
    IUMDFLPCCorePortInterface *Core = Port->m_Core;
    SIZE_T AttributesCb = 0;
    LpcMessage *Created;
    NTSTATUS Status;

    *Message = NULL;

    VERIFY_STATIC("request body length must not be zero", BodyCb != 0);

    if (!LpcBodyFits(BodyCb) || !LpcBodyFits(ReplyCb))
        return STATUS_NO_MEMORY;

    /* The buffer is sized for the full attribute set no matter what is used */
    Status = Core->InitializeMessageAttribute(LPC_MESSAGE_ATTRIBUTES, NULL, 0, &AttributesCb);
    if (Status != STATUS_BUFFER_TOO_SMALL || AttributesCb < sizeof(ALPC_MESSAGE_ATTRIBUTES))
        return STATUS_NO_MEMORY;

    AttributesCb = LpcRoundToQuad(AttributesCb);

    Created = new LpcMessage(Port, Reserve, BodyCb, ReplyCb, DataCb, ReplyDataCb, Security,
                             AttributesCb, LPC_MESSAGE_ATTRIBUTES);
    if (Created == NULL)
        return STATUS_NO_MEMORY;

    Status = Created->m_Status;
    if (!NT_SUCCESS(Status))
    {
        Created->ReleaseObject();
        return Status;
    }

    *Message = Created;
    return STATUS_SUCCESS;
}

LpcMessage::LpcMessage(
    _In_ LpcCommPort *Port,
    _In_ BOOLEAN Reserve,
    _In_ SIZE_T BodyCb,
    _In_ SIZE_T ReplyCb,
    _In_ SIZE_T DataCb,
    _In_ SIZE_T ReplyDataCb,
    _In_opt_ PALPC_SECURITY_ATTR Security,
    _In_ SIZE_T AttributesCb,
    _In_ ULONG AttributeFlags) :
    LpcObject(L"LpcMessage", Port),
    m_SecondsLeft(0),
    m_TimedOut(FALSE),
    m_HasTimeout(FALSE),
    m_MessageId(0),
    m_Port(Port),
    m_ReplyGate(NULL),
    m_Replied(FALSE),
    m_ReplyRoutine(NULL),
    m_TimeoutRoutine(NULL),
    m_ReplyContext(NULL),
    m_Header(NULL),
    m_BodyCb(BodyCb),
    m_ReplyCb(ReplyCb),
    m_DataCb(0),
    m_ReplyDataCb(0),
    m_AttributesCb(AttributesCb),
    m_Attributes(NULL),
    m_Reserved(Reserve),
    m_Core(Port->m_Core)
{
    SIZE_T LargestBody = LpcLarger(BodyCb, ReplyCb);
    SIZE_T MessageCb = LpcRoundToQuad(LargestBody + sizeof(PORT_MESSAGE));
    ULONG Wanted = ALPC_MESSAGE_CONTEXT_ATTRIBUTE;
    PALPC_CONTEXT_ATTR Context;
    PALPC_SECURITY_ATTR Copy;
    PUCHAR Block;
    SIZE_T Needed;
    NTSTATUS Status = m_Status;

    if (!NT_SUCCESS(Status))
        goto Exit;

    /* Attributes first, the port message right behind them */
    Block = new UCHAR[AttributesCb + MessageCb];
    if (Block == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Exit;
    }

    RtlZeroMemory(Block, AttributesCb + MessageCb);
    m_Attributes = (PALPC_MESSAGE_ATTRIBUTES)Block;
    m_Header = (PPORT_MESSAGE)(Block + AttributesCb);

    Status = m_Core->InitializeMessageAttribute(AttributeFlags, m_Attributes, AttributesCb, &Needed);
    if (!NT_SUCCESS(Status))
        goto Exit;

    if (Security != NULL)
        Wanted |= ALPC_MESSAGE_SECURITY_ATTRIBUTE;

    if (LpcLarger(DataCb, ReplyDataCb) != 0)
        Wanted |= ALPC_MESSAGE_VIEW_ATTRIBUTE;

    if ((m_Attributes->AllocatedAttributes & Wanted) != Wanted)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    /* Replies and cancels find their request through the message context */
    m_Attributes->ValidAttributes |= ALPC_MESSAGE_CONTEXT_ATTRIBUTE;
    Context = ContextAttribute();
    Context->MessageContext = this;

    if (Security != NULL)
    {
        Copy = (PALPC_SECURITY_ATTR)AlpcGetMessageAttribute(m_Attributes, ALPC_MESSAGE_SECURITY_ATTRIBUTE);
        *Copy = *Security;
        VERIFY_STATIC("security attribute needs a context handle", Copy->ContextHandle != NULL);
        m_Attributes->ValidAttributes |= ALPC_MESSAGE_SECURITY_ATTRIBUTE;
    }

    m_Header->u1.s1.DataLength = (CSHORT)m_BodyCb;
    m_Header->u1.s1.TotalLength = (CSHORT)(m_BodyCb + sizeof(PORT_MESSAGE));

    if (m_Reserved)
    {
        /* A reserved message can always be sent, even when the port is out of quota */
        Status = m_Core->CreateResourceReserve(m_Port->m_Handle,
                                               0,
                                               LargestBody + sizeof(PORT_MESSAGE),
                                               &m_MessageId);
        if (!NT_SUCCESS(Status))
            goto Exit;

        if (!g_LibraryPlatform->AllocateEvent(SynchronizationEvent, &m_ReplyGate) || m_ReplyGate == NULL)
        {
            m_ReplyGate = NULL;
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Exit;
        }

        m_ReplyGate->Set();
    }

    Status = ResetDataBuffer(DataCb, ReplyDataCb);
    if (NT_SUCCESS(Status))
        VERIFY_STATIC("unexpected attribute set after setup", m_Attributes->ValidAttributes == Wanted);

Exit:
    if (!NT_SUCCESS(Status) && m_ReplyGate != NULL)
    {
        m_ReplyGate->Release();
        m_ReplyGate = NULL;
    }

    SetStatus(Status);
}

LpcMessage::~LpcMessage()
{
    NTSTATUS Status;

    if (m_Attributes != NULL)
    {
        Status = ResetDataBuffer(0, 0);
        VERIFY_STATIC("releasing the data view failed", NT_SUCCESS(Status));
    }

    if (m_Reserved && m_MessageId != 0)
    {
        Status = m_Core->DeleteResourceReserve(m_Port->m_Handle, 0, m_MessageId);
        VERIFY_STATIC("m_LpcCorePortInterface->DeleteResourceReserve failed", NT_SUCCESS(Status));
    }

    if (m_ReplyGate != NULL)
        m_ReplyGate->Release();

    delete[] (PUCHAR)m_Attributes;
}

ULONG
STDMETHODCALLTYPE
LpcMessage::AddRef(VOID)
{
    return AddRefObject();
}

ULONG
STDMETHODCALLTYPE
LpcMessage::Release(VOID)
{
    return ReleaseObject();
}

NTSTATUS
STDMETHODCALLTYPE
LpcMessage::QueryInterface(
    _In_ REFIID Iid,
    _Out_ PVOID *Object)
{
    if (IsEqualIID(Iid, IID_IUMDFUnknown))
    {
        *Object = static_cast<IUMDFLPCMessage *>(this);
        return STATUS_SUCCESS;
    }

    *Object = NULL;
    return STATUS_NOINTERFACE;
}

PALPC_CONTEXT_ATTR
LpcMessage::ContextAttribute(VOID)
{
    return (PALPC_CONTEXT_ATTR)AlpcGetMessageAttribute(m_Attributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
}

VOID
LpcMessage::ReleaseDataView(VOID)
{
    PALPC_DATA_VIEW_ATTR View;
    NTSTATUS Status;

    VERIFY_STATIC("view attribute without any data length", m_DataCb != 0 || m_ReplyDataCb != 0);

    View = (PALPC_DATA_VIEW_ATTR)AlpcGetMessageAttribute(m_Attributes, ALPC_MESSAGE_VIEW_ATTRIBUTE);

    /* The kernel already dropped an auto released view along with the reply */
    if (View->Flags & ALPC_VIEWFLG_AUTO_RELEASE)
    {
        View->Flags &= ~ALPC_VIEWFLG_AUTO_RELEASE;
        View->ViewBase = NULL;
    }

    if (View->ViewBase != NULL)
    {
        VERIFY_STATIC("mapped view without a size", View->ViewSize != 0);
        Status = m_Core->DeleteSectionView(m_Port->m_Handle, 0, View->ViewBase);
        VERIFY_STATIC("DeleteSectionView failed", NT_SUCCESS(Status));
    }

    if (View->SectionHandle != NULL)
    {
        Status = m_Core->DeletePortSection(m_Port->m_Handle, 0, (HANDLE)View->SectionHandle);
        View->SectionHandle = NULL;
        VERIFY_STATIC("DeletePortSection failed", NT_SUCCESS(Status));
    }

    m_Attributes->ValidAttributes &= ~ALPC_MESSAGE_VIEW_ATTRIBUTE;
}

NTSTATUS
STDMETHODCALLTYPE
LpcMessage::ResetDataBuffer(
    _In_ SIZE_T DataCb,
    _In_ SIZE_T ReplyDataCb)
{
    PALPC_DATA_VIEW_ATTR View;
    SIZE_T SectionCb;
    SIZE_T ActualCb = 0;
    NTSTATUS Status;

    m_Replied = FALSE;

    if (m_Attributes != NULL && (m_Attributes->ValidAttributes & ALPC_MESSAGE_VIEW_ATTRIBUTE))
        ReleaseDataView();

    m_DataCb = DataCb;
    m_ReplyDataCb = ReplyDataCb;

    /* One section serves both directions */
    SectionCb = LpcLarger(DataCb, ReplyDataCb);
    if (SectionCb == 0)
        return STATUS_SUCCESS;

    View = (PALPC_DATA_VIEW_ATTR)AlpcGetMessageAttribute(m_Attributes, ALPC_MESSAGE_VIEW_ATTRIBUTE);

    Status = m_Core->CreatePortSection(m_Port->m_Handle,
                                       0,
                                       NULL,
                                       SectionCb,
                                       (PHANDLE)&View->SectionHandle,
                                       &ActualCb);
    if (NT_SUCCESS(Status))
    {
        VERIFY_STATIC("CreatePortSection returned no section", View->SectionHandle != NULL);

        m_Attributes->ValidAttributes |= ALPC_MESSAGE_VIEW_ATTRIBUTE;
        View->Flags = 0;
        View->ViewSize = SectionCb;
        View->ViewBase = NULL;

        Status = m_Core->CreateSectionView(m_Port->m_Handle, 0, View);
        if (NT_SUCCESS(Status))
        {
            VERIFY_STATIC("CreateSectionView returned no view", View->ViewBase != NULL);

            /* Without reply data the view goes away with the message */
            if (m_ReplyDataCb == 0)
                View->Flags |= ALPC_VIEWFLG_AUTO_RELEASE;

            return STATUS_SUCCESS;
        }
    }

    NTSTATUS CleanupStatus = ResetDataBuffer(0, 0);
    VERIFY_STATIC("cleaning up the data view failed", NT_SUCCESS(CleanupStatus));

    return Status;
}

PVOID
STDMETHODCALLTYPE
LpcMessage::MessageBody(
    _In_ SIZE_T BodyCb)
{
    m_Header->u1.s1.DataLength = (CSHORT)BodyCb;
    m_Header->u1.s1.TotalLength = (CSHORT)(BodyCb + sizeof(PORT_MESSAGE));

    return m_Header + 1;
}

VOID
STDMETHODCALLTYPE
LpcMessage::ResetMessageBody(
    _In_ SIZE_T BodyCb,
    _In_ SIZE_T ReplyCb)
{
    m_BodyCb = BodyCb;
    m_ReplyCb = ReplyCb;

    RtlZeroMemory(m_Header, sizeof(*m_Header));
    m_Header->u1.s1.DataLength = (CSHORT)BodyCb;
    m_Header->u1.s1.TotalLength = (CSHORT)(BodyCb + sizeof(PORT_MESSAGE));
}

SIZE_T
STDMETHODCALLTYPE
LpcMessage::GetMessageDataLength(VOID)
{
    return m_DataCb;
}

SIZE_T
STDMETHODCALLTYPE
LpcMessage::GetMessageReplyDataLength(VOID)
{
    return m_ReplyDataCb;
}

VOID
STDMETHODCALLTYPE
LpcMessage::CopyMessageData(
    _Inout_updates_bytes_(DataCb) PVOID Data,
    _In_ SIZE_T DataCb,
    _In_ SIZE_T Offset,
    _In_ BOOLEAN CopyToSection)
{
    PALPC_DATA_VIEW_ATTR View;
    SIZE_T Limit;
    PUCHAR Section;

    /* Writes into the section are bounded by the request data, reads by the reply data */
    Limit = CopyToSection ? m_DataCb : m_ReplyDataCb;

    VERIFY_STATIC("offset is past the data buffer", Offset < Limit);
    VERIFY_STATIC("copy runs past the data buffer", DataCb <= Limit - Offset);

    View = (PALPC_DATA_VIEW_ATTR)AlpcGetMessageAttribute(m_Attributes, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    Section = (PUCHAR)View->ViewBase + Offset;

    if (CopyToSection)
        RtlCopyMemory(Section, Data, DataCb);
    else
        RtlCopyMemory(Data, Section, DataCb);
}

PWUDFMESSAGE_REPLY_HEADER
STDMETHODCALLTYPE
LpcMessage::SendWait(
    _In_ LARGE_INTEGER Timeout,
    _Out_ NTSTATUS *Status)
{
    PWUDFMESSAGE_REPLY_HEADER Reply = NULL;
    SIZE_T ExpectedCb;
    SIZE_T ReceivedCb;
    NTSTATUS Result;

    VERIFY_STATIC("SendWait needs a reply body", m_ReplyCb != 0);

    if (Timeout.QuadPart == 0)
    {
        VERIFY_STATIC("SendWait needs a timeout", FALSE);
        Result = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    m_Replied = FALSE;
    m_Header->u2.s2.Type = LPC_REQUEST;
    m_Header->MessageId = m_MessageId;

    ExpectedCb = m_ReplyCb + sizeof(PORT_MESSAGE);
    ReceivedCb = ExpectedCb;

    if (m_Reserved)
        VERIFY_STATIC("reserved message has no message id", m_Header->MessageId != 0);

    Result = m_Core->SendWaitReceivePort(m_Port->m_Handle,
                                         ALPC_MSGFLG_SYNC_REQUEST,
                                         m_Header,
                                         m_Attributes,
                                         m_Header,
                                         &ReceivedCb,
                                         NULL,
                                         &Timeout);
    if (NT_SUCCESS(Result))
    {
        if (ReceivedCb >= ExpectedCb)
            Reply = (PWUDFMESSAGE_REPLY_HEADER)(m_Header + 1);
        else
            Result = STATUS_BUFFER_TOO_SMALL;
    }
    else if (m_Reserved)
    {
        VERIFY_STATIC("ALPC should never fail here", Result != STATUS_NO_MEMORY);
    }

Exit:
    if (Status != NULL)
        *Status = Result;

    return Reply;
}

NTSTATUS
STDMETHODCALLTYPE
LpcMessage::Send(
    _In_ PFN_WUDF_LPC_REPLY ReplyRoutine,
    _In_opt_ PVOID Context,
    _In_ ULONG TimeoutSeconds,
    _In_opt_ PFN_WUDF_LPC_TIMEOUT TimeoutRoutine)
{
    BOOLEAN ReplyExpected = (m_ReplyCb != 0);
    NTSTATUS Status;

    m_HasTimeout = (TimeoutSeconds != 0);
    if (!m_HasTimeout)
    {
        VERIFY_STATIC("ExtendTimeout callback not allowed when no timeout is specified",
                      TimeoutRoutine == NULL);
    }

    m_TimeoutRoutine = TimeoutRoutine;
    m_ReplyRoutine = ReplyRoutine;
    m_ReplyContext = Context;

    if (ReplyExpected && ReplyRoutine == NULL)
    {
        VERIFY_STATIC("a request with a reply body needs a reply routine", FALSE);
        return STATUS_INVALID_PARAMETER;
    }

    if (!ReplyExpected && ReplyRoutine != NULL)
    {
        VERIFY_STATIC("a one way message cannot take a reply routine", FALSE);
        return STATUS_INVALID_PARAMETER;
    }

    if (!ReplyExpected && (TimeoutSeconds != 0 || TimeoutRoutine != NULL))
    {
        VERIFY_STATIC("a one way message cannot time out", FALSE);
        return STATUS_INVALID_PARAMETER;
    }

    m_Replied = FALSE;
    m_Header->u2.s2.Type = LPC_REQUEST;
    m_Header->MessageId = m_MessageId;
    VERIFY_STATIC("asynchronous send needs a reserved message id", m_Header->MessageId != 0);

    Status = m_Port->Transmit(0,
                              m_Header,
                              ReplyExpected ? m_Attributes : NULL,
                              TimeoutSeconds,
                              ReplyExpected);
    if (NT_SUCCESS(Status))
    {
        /* Nothing comes back for a one way message, so the caller's reference ends here */
        if (!ReplyExpected)
            ReleaseObject();
    }
    else
    {
        VERIFY_STATIC("ALPC should never fail here", Status != STATUS_NO_MEMORY);
    }

    return Status;
}

VOID
LpcMessage::CheckTicket(
    _In_opt_ PVOID Ticket)
{
    VERIFY_STATIC("LockTicket is NULL or does not match expected value for this message",
                  Ticket == &m_Replied);
}

/* Returns a ticket while the message is still unanswered, NULL once it was */
PVOID
LpcMessage::LockForReply(VOID)
{
    if (m_Replied)
        return NULL;

    if (m_ReplyGate != NULL)
        m_ReplyGate->Wait(INFINITE);

    if (!m_Replied)
        return &m_Replied;

    if (m_ReplyGate != NULL)
        m_ReplyGate->Set();

    return NULL;
}

VOID
STDMETHODCALLTYPE
LpcMessage::UnlockPendingMessage(
    _In_opt_ PVOID Context)
{
    CheckTicket(Context);

    if (m_ReplyGate != NULL)
        m_ReplyGate->Set();
}

PVOID
STDMETHODCALLTYPE
LpcMessage::GetReplyContextLocked(
    _In_opt_ PVOID Context)
{
    CheckTicket(Context);
    return m_ReplyContext;
}

VOID
LpcMessage::CompleteReply(
    _In_reads_bytes_(ReplyCb) PWUDFMESSAGE_REPLY_HEADER Reply,
    _In_ SIZE_T ReplyCb,
    _In_opt_ PWUDF_PROBLEM Problem)
{
    PVOID Ticket;

    VERIFY_STATIC("reply message too small", ReplyCb >= sizeof(*Reply));

    Ticket = LockForReply();
    VERIFY_STATIC("Message has not been replied to yet (or it wouldn't still exist) "
                  "and so the lock operation should not fail",
                  Ticket != NULL);

    m_Replied = TRUE;
    UnlockPendingMessage(Ticket);

    if (ReplyCb >= sizeof(*Reply) && m_ReplyRoutine != NULL)
        m_ReplyRoutine(this, m_ReplyContext, Reply, ReplyCb, Problem);
}

NTSTATUS
LpcMessage::AskForMoreTime(
    _Out_ PULONG NewTimeoutSeconds)
{
    if (m_TimeoutRoutine == NULL)
        return STATUS_UNSUCCESSFUL;

    return m_TimeoutRoutine(this, m_ReplyContext, NewTimeoutSeconds);
}

/* Reply */

LpcReply::LpcReply(
    _In_ LpcPort *Port,
    _In_ SIZE_T BodyCb,
    _In_ ULONG MessageId,
    _In_ BOOLEAN UnmapView) :
    LpcObject(L"ReplyMessage", Port),
    m_Port(Port),
    m_MaxBodyCb(BodyCb),
    m_Attributes(NULL),
    m_Context(NULL),
    m_Header(NULL)
{
    IUMDFLPCCorePortInterface *Core = Port->m_Core;
    PALPC_DATA_VIEW_ATTR View;
    SIZE_T Needed = 0;
    NTSTATUS Status = m_Status;

    VERIFY_STATIC("reply body length must not be zero", BodyCb != 0);

    if (!NT_SUCCESS(Status))
        goto Exit;

    if (!LpcBodyFits(BodyCb))
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    if (UnmapView)
    {
        /* Tells ALPC to drop the view the request mapped into this process */
        Status = Core->InitializeMessageAttribute(ALPC_MESSAGE_VIEW_ATTRIBUTE, NULL, 0, &Needed);
        if (Status != STATUS_BUFFER_TOO_SMALL)
        {
            if (NT_SUCCESS(Status))
                Status = STATUS_INVALID_DEVICE_STATE;
            goto Exit;
        }

        m_Attributes = (PALPC_MESSAGE_ATTRIBUTES)new UCHAR[Needed];
        if (m_Attributes == NULL)
        {
            Status = STATUS_NO_MEMORY;
            goto Exit;
        }

        RtlZeroMemory(m_Attributes, Needed);
        Status = Core->InitializeMessageAttribute(ALPC_MESSAGE_VIEW_ATTRIBUTE, m_Attributes, Needed, &Needed);
        if (!NT_SUCCESS(Status))
            goto Exit;

        m_Attributes->ValidAttributes |= ALPC_MESSAGE_VIEW_ATTRIBUTE;
        View = (PALPC_DATA_VIEW_ATTR)AlpcGetMessageAttribute(m_Attributes, ALPC_MESSAGE_VIEW_ATTRIBUTE);
        View->Flags = ALPC_VIEWFLG_UNMAP_EXISTING;
    }

    m_Header = (PPORT_MESSAGE)new UCHAR[BodyCb + sizeof(PORT_MESSAGE)];
    if (m_Header == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Exit;
    }

    RtlZeroMemory(m_Header, sizeof(*m_Header));
    m_Header->u1.s1.DataLength = (CSHORT)BodyCb;
    m_Header->u1.s1.TotalLength = (CSHORT)(BodyCb + sizeof(PORT_MESSAGE));
    m_Header->MessageId = MessageId;

Exit:
    SetStatus(Status);
}

LpcReply::~LpcReply()
{
    delete[] (PUCHAR)m_Header;
    delete[] (PUCHAR)m_Attributes;
}

ULONG
STDMETHODCALLTYPE
LpcReply::AddRef(VOID)
{
    return AddRefObject();
}

ULONG
STDMETHODCALLTYPE
LpcReply::Release(VOID)
{
    return ReleaseObject();
}

NTSTATUS
STDMETHODCALLTYPE
LpcReply::QueryInterface(
    _In_ REFIID Iid,
    _Out_ PVOID *Object)
{
    if (IsEqualIID(Iid, IID_IUMDFUnknown))
    {
        *Object = static_cast<IUMDFLPCReply *>(this);
        return STATUS_SUCCESS;
    }

    *Object = NULL;
    return STATUS_NOINTERFACE;
}

PVOID
STDMETHODCALLTYPE
LpcReply::MessageBody(
    _In_ SIZE_T BodyCb)
{
    VERIFY_STATIC("reply body larger than allocated", BodyCb <= m_MaxBodyCb);

    if (BodyCb > m_MaxBodyCb)
        return NULL;

    m_Header->u1.s1.DataLength = (CSHORT)BodyCb;
    m_Header->u1.s1.TotalLength = (CSHORT)(BodyCb + sizeof(PORT_MESSAGE));
    return m_Header + 1;
}

NTSTATUS
STDMETHODCALLTYPE
LpcReply::Reply(
    _In_ ULONG MessageId,
    _In_opt_ IUMDFLPCPortInterface *Port)
{
    LpcPort *Target = m_Port;
    NTSTATUS Status;

    VERIFY_STATIC("reply has no message id to answer", m_Header->MessageId != 0 || MessageId != 0);

    m_Header->u2.s2.Type = LPC_REPLY;
    if (MessageId != 0)
        m_Header->MessageId = MessageId;

    if (m_Header->MessageId == 0)
        return STATUS_INVALID_PARAMETER;

    /* Replies may go out through a different port than the one they were built for */
    if (Port != NULL)
    {
        Status = Port->QueryInterface(IID_WdfLpcPort, (PVOID *)&Target);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    return Target->Transmit(ALPC_MSGFLG_RELEASE_MESSAGE, m_Header, m_Attributes, 0, FALSE);
}

VOID
STDMETHODCALLTYPE
LpcReply::SetContext(
    _In_opt_ PVOID Context)
{
    m_Context = Context;
}

PVOID
STDMETHODCALLTYPE
LpcReply::GetContext(VOID)
{
    return m_Context;
}

VOID
STDMETHODCALLTYPE
LpcReply::SetMessageID(
    _In_ ULONG MessageId)
{
    m_Header->MessageId = MessageId;
}
