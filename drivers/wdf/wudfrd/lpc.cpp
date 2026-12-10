/*
 * PROJECT:     ReactOS User Mode Driver Framework Reflector
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Kernel ALPC client used to reach the driver manager
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wudfrd.h"

#define NDEBUG
#include <debug.h>

/* Every request has room for these attributes whether it uses them or not */
#define RD_REQUEST_ATTRIBUTES \
    (ALPC_MESSAGE_SECURITY_ATTRIBUTE | ALPC_MESSAGE_VIEW_ATTRIBUTE | ALPC_MESSAGE_CONTEXT_ATTRIBUTE)

/* Port messages carry a 16 bit total length */
#define RD_MAX_TOTAL_LENGTH 0xFFFF

static
SIZE_T
RdRoundToQuad(
    _In_ SIZE_T Value)
{
    return (Value + sizeof(ULONGLONG) - 1) & ~(SIZE_T)(sizeof(ULONGLONG) - 1);
}

static
BOOLEAN
RdBodyFits(
    _In_ SIZE_T BodyCb)
{
    if (BodyCb + sizeof(PORT_MESSAGE) < BodyCb)
        return FALSE;

    return (BodyCb + sizeof(PORT_MESSAGE) <= RD_MAX_TOTAL_LENGTH);
}

/* Client port */

KmLpcClient::KmLpcClient() :
    m_Port(NULL),
    m_PeerProcessId(NULL)
{
}

KmLpcClient::~KmLpcClient()
{
    Disconnect();
}

NTSTATUS
KmLpcClient::Connect(
    _In_ PCWSTR PortName,
    _In_opt_ PSID ServerSid,
    _In_ HANDLE PeerProcessId,
    _In_ WUDF_LPC_CLIENT_IDENTIFIER ClientIdentifier,
    _In_ SIZE_T MaxMessageLength)
{
    struct
    {
        PORT_MESSAGE Header;
        UCHAR Body[RD_CONNECT_DATA_LENGTH];
    } Request;
    PWUDFMESSAGE_CONNECT Connect;
    OBJECT_ATTRIBUTES ObjectAttributes;
    ALPC_PORT_ATTRIBUTES PortAttributes;
    UNICODE_STRING Name;
    LARGE_INTEGER Timeout;
    SIZE_T RequestCb;
    HANDLE Port = NULL;
    NTSTATUS Status;

    m_PeerProcessId = PeerProcessId;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Header.u1.s1.DataLength = RD_CONNECT_DATA_LENGTH;
    Request.Header.u1.s1.TotalLength = sizeof(Request);
    Request.Header.u2.s2.Type |= LPC_KERNELMODE_MESSAGE;

    Connect = (PWUDFMESSAGE_CONNECT)Request.Body;
    Connect->Header.Message = WudfMsg_Connect;
    Connect->ClientIdentifier = ClientIdentifier;

    RtlZeroMemory(&PortAttributes, sizeof(PortAttributes));
    PortAttributes.Flags = ALPC_PORFLG_ALLOW_LPC_REQUESTS | ALPC_PORFLG_SYSTEM_PROCESS;
    PortAttributes.SecurityQos.Length = sizeof(PortAttributes.SecurityQos);
    PortAttributes.SecurityQos.ImpersonationLevel = SecurityAnonymous;
    PortAttributes.SecurityQos.ContextTrackingMode = SECURITY_DYNAMIC_TRACKING;
    PortAttributes.SecurityQos.EffectiveOnly = TRUE;
    PortAttributes.MaxMessageLength = (MaxMessageLength != 0) ? MaxMessageLength : RD_MAX_MESSAGE_LENGTH;
    PortAttributes.MaxPoolUsage = RD_MAX_VIEW_SIZE;
    PortAttributes.MaxSectionSize = RD_MAX_VIEW_SIZE;
    PortAttributes.MaxViewSize = RD_MAX_VIEW_SIZE;
    PortAttributes.MaxTotalSectionSize = RD_MAX_TOTAL_SECTION_SIZE;

    RtlInitUnicodeString(&Name, PortName);
    InitializeObjectAttributes(&ObjectAttributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Timeout.QuadPart = RD_CONNECT_TIMEOUT;
    RequestCb = Request.Header.u1.s1.TotalLength;

    Status = ZwAlpcConnectPort(&Port,
                               &Name,
                               &ObjectAttributes,
                               &PortAttributes,
                               ALPC_MSGFLG_SYNC_REQUEST,
                               ServerSid,
                               &Request.Header,
                               &RequestCb,
                               NULL,
                               NULL,
                               &Timeout);
    if (Status == STATUS_TIMEOUT)
        return STATUS_IO_TIMEOUT;

    if (!NT_SUCCESS(Status))
        return Status;

    if (Port == NULL)
        return STATUS_UNSUCCESSFUL;

    m_Port = Port;
    return STATUS_SUCCESS;
}

VOID
KmLpcClient::Disconnect(VOID)
{
    if (m_Port == NULL)
        return;

    ZwAlpcDisconnectPort(m_Port, 0);
    ZwClose(m_Port);
    m_Port = NULL;
}

/* Request */

KmLpcRequest::KmLpcRequest(
    _In_ KmLpcClient *Client,
    _In_ SIZE_T BodyCb,
    _In_ SIZE_T ReplyCb) :
    m_Client(Client),
    m_Attributes(NULL),
    m_Header(NULL),
    m_BodyCb(BodyCb),
    m_ReplyCb(ReplyCb),
    m_DataCb(0),
    m_Reserve(NULL)
{
}

KmLpcRequest::~KmLpcRequest()
{
    if (m_Attributes != NULL)
        ReleaseView();

    if (m_Reserve != NULL)
        ZwAlpcDeleteResourceReserve(m_Client->PortHandle(), 0, m_Reserve);

    if (m_Attributes != NULL)
        ExFreePoolWithTag(m_Attributes, RD_POOL_TAG);
}

NTSTATUS
KmLpcRequest::Create(
    _In_ KmLpcClient *Client,
    _In_ SIZE_T BodyCb,
    _In_ SIZE_T ReplyCb,
    _In_ SIZE_T DataCb,
    _In_ BOOLEAN Reserve,
    _Outptr_ KmLpcRequest **Request)
{
    KmLpcRequest *Created;
    SIZE_T AttributesCb = 0;
    NTSTATUS Status;

    *Request = NULL;

    if (BodyCb == 0 || !RdBodyFits(BodyCb) || !RdBodyFits(ReplyCb))
        return STATUS_NO_MEMORY;

    Status = AlpcInitializeMessageAttribute(RD_REQUEST_ATTRIBUTES, NULL, 0, &AttributesCb);
    if (Status != STATUS_BUFFER_TOO_SMALL || AttributesCb < sizeof(ALPC_MESSAGE_ATTRIBUTES))
        return STATUS_NO_MEMORY;

    Created = new KmLpcRequest(Client, BodyCb, ReplyCb);
    if (Created == NULL)
        return STATUS_NO_MEMORY;

    Status = Created->Setup(RdRoundToQuad(AttributesCb), DataCb, Reserve);
    if (!NT_SUCCESS(Status))
    {
        delete Created;
        return Status;
    }

    *Request = Created;
    return STATUS_SUCCESS;
}

NTSTATUS
KmLpcRequest::Setup(
    _In_ SIZE_T AttributesCb,
    _In_ SIZE_T DataCb,
    _In_ BOOLEAN Reserve)
{
    SIZE_T LargestBody = (m_BodyCb > m_ReplyCb) ? m_BodyCb : m_ReplyCb;
    SIZE_T MessageCb = RdRoundToQuad(LargestBody + sizeof(PORT_MESSAGE));
    PALPC_CONTEXT_ATTR Context;
    PALPC_DATA_VIEW_ATTR View;
    SIZE_T Needed;
    SIZE_T ActualCb = 0;
    PUCHAR Block;
    NTSTATUS Status;

    /* Attributes first, the port message right behind them */
    Block = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, AttributesCb + MessageCb, RD_POOL_TAG);
    if (Block == NULL)
        return STATUS_NO_MEMORY;

    m_Attributes = (PALPC_MESSAGE_ATTRIBUTES)Block;
    m_Header = (PPORT_MESSAGE)(Block + AttributesCb);

    Status = AlpcInitializeMessageAttribute(RD_REQUEST_ATTRIBUTES, m_Attributes, AttributesCb, &Needed);
    if (!NT_SUCCESS(Status))
        return Status;

    /* The reply finds its request through the message context */
    m_Attributes->ValidAttributes |= ALPC_MESSAGE_CONTEXT_ATTRIBUTE;
    Context = (PALPC_CONTEXT_ATTR)AlpcGetMessageAttribute(m_Attributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    Context->MessageContext = this;

    m_Header->u1.s1.DataLength = (CSHORT)m_BodyCb;
    m_Header->u1.s1.TotalLength = (CSHORT)(m_BodyCb + sizeof(PORT_MESSAGE));

    if (Reserve)
    {
        /* A reserved message still goes out when the port is over its quota */
        Status = ZwAlpcCreateResourceReserve(m_Client->PortHandle(),
                                             0,
                                             LargestBody + sizeof(PORT_MESSAGE),
                                             &m_Reserve);
        if (!NT_SUCCESS(Status))
        {
            m_Reserve = NULL;
            return Status;
        }
    }

    m_DataCb = DataCb;
    if (DataCb == 0)
        return STATUS_SUCCESS;

    View = (PALPC_DATA_VIEW_ATTR)AlpcGetMessageAttribute(m_Attributes, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    Status = ZwAlpcCreatePortSection(m_Client->PortHandle(),
                                     0,
                                     NULL,
                                     DataCb,
                                     (PHANDLE)&View->SectionHandle,
                                     &ActualCb);
    if (!NT_SUCCESS(Status))
        return Status;

    m_Attributes->ValidAttributes |= ALPC_MESSAGE_VIEW_ATTRIBUTE;
    View->Flags = 0;
    View->ViewBase = NULL;
    View->ViewSize = DataCb;

    Status = ZwAlpcCreateSectionView(m_Client->PortHandle(), 0, View);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Nothing comes back in the section, so ALPC drops it with the reply */
    View->Flags |= ALPC_VIEWFLG_AUTO_RELEASE;
    return STATUS_SUCCESS;
}

VOID
KmLpcRequest::ReleaseView(VOID)
{
    PALPC_DATA_VIEW_ATTR View;

    if (!(m_Attributes->ValidAttributes & ALPC_MESSAGE_VIEW_ATTRIBUTE))
        return;

    View = (PALPC_DATA_VIEW_ATTR)AlpcGetMessageAttribute(m_Attributes, ALPC_MESSAGE_VIEW_ATTRIBUTE);

    /* An auto released view is already gone along with the reply */
    if (View->Flags & ALPC_VIEWFLG_AUTO_RELEASE)
    {
        View->Flags &= ~ALPC_VIEWFLG_AUTO_RELEASE;
        View->ViewBase = NULL;
    }

    if (View->ViewBase != NULL)
    {
        ZwAlpcDeleteSectionView(m_Client->PortHandle(), 0, View->ViewBase);
        View->ViewBase = NULL;
    }

    if (View->SectionHandle != NULL)
    {
        ZwAlpcDeletePortSection(m_Client->PortHandle(), 0, (HANDLE)View->SectionHandle);
        View->SectionHandle = NULL;
    }

    m_Attributes->ValidAttributes &= ~ALPC_MESSAGE_VIEW_ATTRIBUTE;
}

PVOID
KmLpcRequest::Body(
    _In_ SIZE_T BodyCb)
{
    m_Header->u1.s1.DataLength = (CSHORT)BodyCb;
    m_Header->u1.s1.TotalLength = (CSHORT)(BodyCb + sizeof(PORT_MESSAGE));

    return m_Header + 1;
}

VOID
KmLpcRequest::CopyData(
    _In_reads_bytes_(DataCb) const VOID *Data,
    _In_ SIZE_T DataCb,
    _In_ SIZE_T Offset)
{
    PALPC_DATA_VIEW_ATTR View;

    ASSERT(Offset < m_DataCb);
    ASSERT(DataCb <= m_DataCb - Offset);

    View = (PALPC_DATA_VIEW_ATTR)AlpcGetMessageAttribute(m_Attributes, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    RtlCopyMemory((PUCHAR)View->ViewBase + Offset, Data, DataCb);
}

PWUDFMESSAGE_REPLY_HEADER
KmLpcRequest::SendWait(
    _In_ LONGLONG Timeout,
    _Out_opt_ NTSTATUS *Status)
{
    PWUDFMESSAGE_REPLY_HEADER Reply = NULL;
    LARGE_INTEGER Wait;
    SIZE_T ExpectedCb;
    SIZE_T ReceivedCb;
    NTSTATUS Result;

    ASSERT(m_ReplyCb != 0);

    if (Timeout == 0)
    {
        Result = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    m_Header->u2.s2.Type = LPC_REQUEST | LPC_KERNELMODE_MESSAGE;
    m_Header->MessageId = (ULONG)(ULONG_PTR)m_Reserve;

    ExpectedCb = m_ReplyCb + sizeof(PORT_MESSAGE);
    ReceivedCb = ExpectedCb;
    Wait.QuadPart = Timeout;

    Result = ZwAlpcSendWaitReceivePort(m_Client->PortHandle(),
                                       ALPC_MSGFLG_SYNC_REQUEST,
                                       m_Header,
                                       m_Attributes,
                                       m_Header,
                                       &ReceivedCb,
                                       NULL,
                                       &Wait);
    if (NT_SUCCESS(Result))
    {
        if (ReceivedCb >= ExpectedCb)
            Reply = (PWUDFMESSAGE_REPLY_HEADER)(m_Header + 1);
        else
            Result = STATUS_BUFFER_TOO_SMALL;
    }

Exit:
    if (Status != NULL)
        *Status = Result;

    return Reply;
}
