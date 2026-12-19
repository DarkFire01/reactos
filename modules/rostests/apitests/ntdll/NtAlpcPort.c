/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Tests for ALPC ports: connect, accept, messages, attributes, sections, security,
 *              cancel, reserves, message queries, secure views and completion lists
 */

#include "precomp.h"

typedef
NTSTATUS
(NTAPI *FN_NtAlpcCreatePort)(
    _Out_ PHANDLE PortHandle,
    _In_opt_ POBJECT_ATTRIBUTES ObjectAttributes,
    _In_opt_ PALPC_PORT_ATTRIBUTES PortAttributes);

typedef
NTSTATUS
(NTAPI *FN_NtAlpcConnectPort)(
    _Out_ PHANDLE PortHandle,
    _In_ PUNICODE_STRING PortName,
    _In_opt_ POBJECT_ATTRIBUTES ObjectAttributes,
    _In_opt_ PALPC_PORT_ATTRIBUTES PortAttributes,
    _In_ ULONG Flags,
    _In_opt_ PSID RequiredServerSid,
    _Inout_opt_ PPORT_MESSAGE ConnectionMessage,
    _Inout_opt_ PSIZE_T BufferLength,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES OutMessageAttributes,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES InMessageAttributes,
    _In_opt_ PLARGE_INTEGER Timeout);

typedef
NTSTATUS
(NTAPI *FN_NtAlpcAcceptConnectPort)(
    _Out_ PHANDLE PortHandle,
    _In_ HANDLE ConnectionPortHandle,
    _In_ ULONG Flags,
    _In_opt_ POBJECT_ATTRIBUTES ObjectAttributes,
    _In_opt_ PALPC_PORT_ATTRIBUTES PortAttributes,
    _In_opt_ PVOID PortContext,
    _In_ PPORT_MESSAGE ConnectionRequest,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES ConnectionMessageAttributes,
    _In_ BOOLEAN AcceptConnection);

typedef
NTSTATUS
(NTAPI *FN_NtAlpcSendWaitReceivePort)(
    _In_ HANDLE PortHandle,
    _In_ ULONG Flags,
    _In_opt_ PPORT_MESSAGE SendMessage,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES SendMessageAttributes,
    _Out_opt_ PPORT_MESSAGE ReceiveMessage,
    _Inout_opt_ PSIZE_T BufferLength,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES ReceiveMessageAttributes,
    _In_opt_ PLARGE_INTEGER Timeout);

typedef
NTSTATUS
(NTAPI *FN_NtAlpcDisconnectPort)(
    _In_ HANDLE PortHandle,
    _In_ ULONG Flags);

typedef
NTSTATUS
(NTAPI *FN_NtAlpcQueryInformation)(
    _In_opt_ HANDLE PortHandle,
    _In_ ALPC_PORT_INFORMATION_CLASS PortInformationClass,
    _Inout_ PVOID PortInformation,
    _In_ ULONG Length,
    _Out_opt_ PULONG ReturnLength);

typedef
NTSTATUS
(NTAPI *FN_NtAlpcCreatePortSection)(
    _In_ HANDLE PortHandle,
    _In_ ULONG Flags,
    _In_opt_ HANDLE SectionHandle,
    _In_ SIZE_T SectionSize,
    _Out_ PALPC_HANDLE AlpcSectionHandle,
    _Out_ PSIZE_T ActualSectionSize);

typedef
NTSTATUS
(NTAPI *FN_NtAlpcDeleteResource)(
    _In_ HANDLE PortHandle,
    _In_ ULONG Flags,
    _In_ ALPC_HANDLE Handle);

typedef
NTSTATUS
(NTAPI *FN_NtAlpcCreateSectionView)(
    _In_ HANDLE PortHandle,
    _In_ ULONG Flags,
    _Inout_ PALPC_DATA_VIEW_ATTR ViewAttributes);

typedef
NTSTATUS
(NTAPI *FN_NtAlpcDeleteSectionView)(
    _In_ HANDLE PortHandle,
    _In_ ULONG Flags,
    _In_ PVOID ViewBase);

typedef
NTSTATUS
(NTAPI *FN_NtAlpcCreateSecurityContext)(
    _In_ HANDLE PortHandle,
    _In_ ULONG Flags,
    _Inout_ PALPC_SECURITY_ATTR SecurityAttribute);

typedef
NTSTATUS
(NTAPI *FN_NtAlpcImpersonateClientOfPort)(
    _In_ HANDLE PortHandle,
    _In_ PPORT_MESSAGE Message,
    _In_ PVOID Flags);

typedef
NTSTATUS
(NTAPI *FN_AlpcInitializeMessageAttribute)(
    _In_ ULONG AttributeFlags,
    _Out_opt_ PALPC_MESSAGE_ATTRIBUTES Buffer,
    _In_ SIZE_T BufferSize,
    _Out_ PSIZE_T RequiredBufferSize);

typedef
PVOID
(NTAPI *FN_AlpcGetMessageAttribute)(
    _In_ PALPC_MESSAGE_ATTRIBUTES Buffer,
    _In_ ULONG AttributeFlag);

typedef
NTSTATUS
(NTAPI *FN_NtAlpcCancelMessage)(
    _In_ HANDLE PortHandle,
    _In_ ULONG Flags,
    _In_ PALPC_CONTEXT_ATTR MessageContext);

typedef
NTSTATUS
(NTAPI *FN_NtAlpcCreateResourceReserve)(
    _In_ HANDLE PortHandle,
    _Reserved_ ULONG Flags,
    _In_ SIZE_T MessageSize,
    _Out_ PALPC_HANDLE ResourceId);

typedef
NTSTATUS
(NTAPI *FN_NtAlpcOpenSender)(
    _Out_ PHANDLE Handle,
    _In_ HANDLE PortHandle,
    _In_ PPORT_MESSAGE PortMessage,
    _In_ ULONG Flags,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ POBJECT_ATTRIBUTES ObjectAttributes);

typedef
NTSTATUS
(NTAPI *FN_NtAlpcQueryInformationMessage)(
    _In_ HANDLE PortHandle,
    _In_ PPORT_MESSAGE PortMessage,
    _In_ ALPC_MESSAGE_INFORMATION_CLASS MessageInformationClass,
    _Out_writes_bytes_to_opt_(Length, *ReturnLength) PVOID MessageInformation,
    _In_ ULONG Length,
    _Out_opt_ PULONG ReturnLength);

typedef
NTSTATUS
(NTAPI *FN_NtAlpcSetInformation)(
    _In_ HANDLE PortHandle,
    _In_ ALPC_PORT_INFORMATION_CLASS PortInformationClass,
    _In_reads_bytes_opt_(Length) PVOID PortInformation,
    _In_ ULONG Length);

static FN_NtAlpcCreatePort pfnCreatePort;
static FN_NtAlpcConnectPort pfnConnectPort;
static FN_NtAlpcAcceptConnectPort pfnAcceptConnectPort;
static FN_NtAlpcSendWaitReceivePort pfnSendWaitReceivePort;
static FN_NtAlpcDisconnectPort pfnDisconnectPort;
static FN_NtAlpcQueryInformation pfnQueryInformation;
static FN_NtAlpcCreatePortSection pfnCreatePortSection;
static FN_NtAlpcDeleteResource pfnDeletePortSection;
static FN_NtAlpcCreateSectionView pfnCreateSectionView;
static FN_NtAlpcDeleteSectionView pfnDeleteSectionView;
static FN_NtAlpcCreateSecurityContext pfnCreateSecurityContext;
static FN_NtAlpcDeleteResource pfnDeleteSecurityContext;
static FN_NtAlpcDeleteResource pfnRevokeSecurityContext;
static FN_NtAlpcImpersonateClientOfPort pfnImpersonateClientOfPort;
static FN_AlpcInitializeMessageAttribute pfnInitializeMessageAttribute;
static FN_AlpcGetMessageAttribute pfnGetMessageAttribute;
static FN_NtAlpcCancelMessage pfnCancelMessage;
static FN_NtAlpcCreateResourceReserve pfnCreateResourceReserve;
static FN_NtAlpcDeleteResource pfnDeleteResourceReserve;
static FN_NtAlpcOpenSender pfnOpenSenderProcess;
static FN_NtAlpcOpenSender pfnOpenSenderThread;
static FN_NtAlpcQueryInformationMessage pfnQueryInformationMessage;
static FN_NtAlpcSetInformation pfnSetInformation;

typedef
NTSTATUS
(NTAPI *FN_AlpcRegisterCompletionList)(
    _In_ HANDLE PortHandle,
    _Out_ PVOID Buffer,
    _In_ ULONG Size,
    _In_ ULONG ConcurrencyCount,
    _In_ ULONG AttributeFlags);

typedef
NTSTATUS
(NTAPI *FN_AlpcUnregisterCompletionList)(
    _In_ HANDLE PortHandle);

typedef
PPORT_MESSAGE
(NTAPI *FN_AlpcGetMessageFromCompletionList)(
    _In_ PVOID CompletionList,
    _Out_opt_ PALPC_MESSAGE_ATTRIBUTES *MessageAttributes);

typedef
VOID
(NTAPI *FN_AlpcFreeCompletionListMessage)(
    _Inout_ PVOID CompletionList,
    _In_ PPORT_MESSAGE PortMessage);

typedef
ULONG
(NTAPI *FN_AlpcGetOutstandingCompletionListMessageCount)(
    _In_ PVOID CompletionList);

typedef
VOID
(NTAPI *FN_AlpcGetCompletionListLastMessageInformation)(
    _In_ PVOID CompletionList,
    _Out_ PULONG LastMessageId,
    _Out_ PULONG LastCallbackId);

typedef
BOOLEAN
(NTAPI *FN_AlpcCompletionListWorker)(
    _Inout_ PVOID CompletionList);

static FN_AlpcRegisterCompletionList pfnRegisterCompletionList;
static FN_AlpcUnregisterCompletionList pfnUnregisterCompletionList;
static FN_AlpcGetMessageFromCompletionList pfnGetMessageFromCompletionList;
static FN_AlpcFreeCompletionListMessage pfnFreeCompletionListMessage;
static FN_AlpcGetOutstandingCompletionListMessageCount pfnGetOutstandingCount;
static FN_AlpcGetCompletionListLastMessageInformation pfnGetLastMessageInformation;
static FN_AlpcCompletionListWorker pfnRegisterWorkerThread;
static FN_AlpcCompletionListWorker pfnUnregisterWorkerThread;

#define TEST_DATA_MAX 0x100

typedef struct _TEST_MESSAGE
{
    PORT_MESSAGE Header;
    UCHAR Data[TEST_DATA_MAX];
} TEST_MESSAGE, *PTEST_MESSAGE;

/* Room for every attribute at once */
typedef struct _ATTRIBUTE_BUFFER
{
    ULONGLONG Data[24];
} ATTRIBUTE_BUFFER, *PATTRIBUTE_BUFFER;

#define RECEIVE_ATTRIBUTES (ALPC_MESSAGE_SECURITY_ATTRIBUTE | ALPC_MESSAGE_VIEW_ATTRIBUTE | \
                            ALPC_MESSAGE_CONTEXT_ATTRIBUTE | ALPC_MESSAGE_HANDLE_ATTRIBUTE | \
                            ALPC_MESSAGE_TOKEN_ATTRIBUTE)

#define TEST_SECURITY_RELEASE       0x00010000
#define TEST_SECURITY_CREATE_HANDLE 0x00020000
#define TEST_SECURITY_NEW_CONTEXT   ((ALPC_HANDLE)(LONG_PTR)-2)
#define TEST_VIEW_AUTO_RELEASE      0x00020000
#define TEST_HANDLE_SAME_ACCESS     0x00010000
#define TEST_HANDLE_INDIRECT        0x00040000
#define TEST_OBJECT_EVENT           0x00000010
#define TEST_CANCEL_TRY             0x00000001
#define TEST_CANCEL_NOTIFY_SENDER   0x00000002
#define TEST_CANCEL_CHECK_CONTEXT   0x00000008
#define TEST_RECEIVE_DIRECT         0x01000000
#define TEST_RESERVE_ID             0x80000000
#define TEST_SECTION_SECURE         0x00040000
#define TEST_VIEW_SECURE            0x00040000
#define TEST_IMPERSONATE_EXTENDED   0x00000001

/* What the server thread does with each connection request */
typedef enum _SERVER_MODE
{
    ServerAccept,
    ServerRefuse,
    ServerIgnore
} SERVER_MODE;

typedef struct _SERVER_CONTEXT
{
    HANDLE ConnectionPort;
    SERVER_MODE Mode;
    PALPC_PORT_ATTRIBUTES AcceptAttributes;
    PALPC_MESSAGE_ATTRIBUTES ReceiveAttributes;
    PALPC_MESSAGE_ATTRIBUTES AcceptMessageAttributes;
    HANDLE CommunicationPort;
    NTSTATUS ReceiveStatus;
    NTSTATUS AcceptStatus;
    USHORT RequestType;
    CHAR RequestData[16];
} SERVER_CONTEXT, *PSERVER_CONTEXT;

static WCHAR PortNameBuffer[64];
static UNICODE_STRING PortName;

static
VOID
InitTestMessage(
    _Out_ PTEST_MESSAGE Message,
    _In_reads_bytes_opt_(Length) PCSTR Data,
    _In_ USHORT Length)
{
    RtlZeroMemory(Message, sizeof(*Message));
    Message->Header.u1.s1.DataLength = Length;
    Message->Header.u1.s1.TotalLength = (USHORT)(sizeof(PORT_MESSAGE) + Length);
    if (Data && Length)
        RtlCopyMemory(Message->Data, Data, Length);
}

static
NTSTATUS
CreateServerPort(
    _Out_ PHANDLE PortHandle,
    _In_ ULONG Flags)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    ALPC_PORT_ATTRIBUTES Attributes;

    RtlZeroMemory(&Attributes, sizeof(Attributes));
    Attributes.Flags = Flags;
    Attributes.MaxMessageLength = sizeof(TEST_MESSAGE);
    Attributes.SecurityQos.Length = sizeof(Attributes.SecurityQos);
    Attributes.SecurityQos.ImpersonationLevel = SecurityImpersonation;
    Attributes.SecurityQos.ContextTrackingMode = SECURITY_DYNAMIC_TRACKING;

    InitializeObjectAttributes(&ObjectAttributes, &PortName, 0, NULL, NULL);
    return pfnCreatePort(PortHandle, &ObjectAttributes, &Attributes);
}

static
NTSTATUS
ReceiveWithAttributes(
    _In_ HANDLE PortHandle,
    _Out_ PTEST_MESSAGE Message,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES Attributes,
    _In_ LONG TimeoutMs)
{
    LARGE_INTEGER Timeout;
    SIZE_T Length = sizeof(*Message);

    Timeout.QuadPart = (LONGLONG)TimeoutMs * -10000;
    RtlZeroMemory(Message, sizeof(*Message));
    return pfnSendWaitReceivePort(PortHandle, 0, NULL, NULL, &Message->Header, &Length, Attributes, &Timeout);
}

static
NTSTATUS
ReceiveMessage(
    _In_ HANDLE PortHandle,
    _Out_ PTEST_MESSAGE Message,
    _In_ LONG TimeoutMs)
{
    return ReceiveWithAttributes(PortHandle, Message, NULL, TimeoutMs);
}

static
PALPC_MESSAGE_ATTRIBUTES
PrepareAttributes(
    _Out_ PATTRIBUTE_BUFFER Buffer,
    _In_ ULONG Allocated)
{
    PALPC_MESSAGE_ATTRIBUTES Attributes = (PALPC_MESSAGE_ATTRIBUTES)Buffer->Data;
    SIZE_T Required = 0;
    NTSTATUS Status;

    RtlZeroMemory(Buffer, sizeof(*Buffer));
    Status = pfnInitializeMessageAttribute(Allocated, Attributes, sizeof(*Buffer), &Required);
    ok_ntstatus(Status, STATUS_SUCCESS);
    return Attributes;
}

static
PVOID
GetAttribute(
    _In_ PALPC_MESSAGE_ATTRIBUTES Attributes,
    _In_ ULONG Attribute)
{
    return pfnGetMessageAttribute(Attributes, Attribute);
}

/**
 * @brief Send a new message. A datagram carries the release flag, a request does not.
 */
static
NTSTATUS
SendText(
    _In_ HANDLE PortHandle,
    _In_ ULONG Flags,
    _In_ PCSTR Text,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES Attributes)
{
    TEST_MESSAGE Message;

    InitTestMessage(&Message, Text, (USHORT)(strlen(Text) + 1));
    return pfnSendWaitReceivePort(PortHandle, Flags, &Message.Header, Attributes, NULL, NULL, NULL, NULL);
}

static
NTSTATUS
SendOnMessage(
    _In_ HANDLE PortHandle,
    _In_ ULONG Flags,
    _In_ PTEST_MESSAGE Request,
    _In_ PCSTR Text,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES Attributes)
{
    TEST_MESSAGE Message;

    InitTestMessage(&Message, Text, (USHORT)(strlen(Text) + 1));
    Message.Header.MessageId = Request->Header.MessageId;
    Message.Header.CallbackId = Request->Header.CallbackId;
    return pfnSendWaitReceivePort(PortHandle, Flags, &Message.Header, Attributes, NULL, NULL, NULL, NULL);
}

static
DWORD
WINAPI
ServerThread(
    _In_ PVOID Parameter)
{
    PSERVER_CONTEXT Context = Parameter;
    TEST_MESSAGE Message;
    TEST_MESSAGE Reply;
    SIZE_T Length;

    Context->ReceiveStatus = ReceiveWithAttributes(Context->ConnectionPort,
                                                   &Message,
                                                   Context->ReceiveAttributes,
                                                   5000);
    if (!NT_SUCCESS(Context->ReceiveStatus) || (Context->ReceiveStatus == STATUS_TIMEOUT))
        return 0;

    Context->RequestType = Message.Header.u2.s2.Type & 0xFF;
    Length = Message.Header.u1.s1.DataLength;
    if (Length > sizeof(Context->RequestData) - 1)
        Length = sizeof(Context->RequestData) - 1;
    RtlCopyMemory(Context->RequestData, Message.Data, Length);

    if (Context->Mode == ServerIgnore)
        return 0;

    InitTestMessage(&Reply, "welcome", 8);
    Reply.Header.MessageId = Message.Header.MessageId;
    Reply.Header.CallbackId = Message.Header.CallbackId;
    Context->AcceptStatus = pfnAcceptConnectPort(&Context->CommunicationPort,
                                                 Context->ConnectionPort,
                                                 0,
                                                 NULL,
                                                 Context->AcceptAttributes,
                                                 NULL,
                                                 &Reply.Header,
                                                 Context->AcceptMessageAttributes,
                                                 Context->Mode == ServerAccept);
    return 0;
}

static
HANDLE
StartServer(
    _Inout_ PSERVER_CONTEXT Context)
{
    return CreateThread(NULL, 0, ServerThread, Context, 0, NULL);
}

static
VOID
FinishServer(
    _In_ HANDLE Thread)
{
    ok(WaitForSingleObject(Thread, 10000) == WAIT_OBJECT_0, "Server thread did not finish\n");
    CloseHandle(Thread);
}

static
NTSTATUS
ConnectClient(
    _Out_ PHANDLE PortHandle,
    _Inout_opt_ PTEST_MESSAGE Message,
    _In_ ULONG Flags,
    _In_opt_ PLARGE_INTEGER Timeout)
{
    SIZE_T Length = sizeof(TEST_MESSAGE);

    return pfnConnectPort(PortHandle,
                          &PortName,
                          NULL,
                          NULL,
                          Flags,
                          NULL,
                          Message ? &Message->Header : NULL,
                          Message ? &Length : NULL,
                          NULL,
                          NULL,
                          Timeout);
}

/**
 * @brief Connect a client through a server thread that accepts it.
 */
static
BOOLEAN
OpenConnectionWith(
    _In_ HANDLE ServerPort,
    _In_opt_ PALPC_PORT_ATTRIBUTES AcceptAttributes,
    _Out_ PHANDLE ClientPort,
    _Out_ PHANDLE ServerCommunicationPort)
{
    SERVER_CONTEXT Context;
    TEST_MESSAGE Message;
    HANDLE Thread;
    NTSTATUS Status;

    RtlZeroMemory(&Context, sizeof(Context));
    Context.ConnectionPort = ServerPort;
    Context.Mode = ServerAccept;
    Context.AcceptAttributes = AcceptAttributes;
    Thread = StartServer(&Context);

    InitTestMessage(&Message, "hi", 3);
    *ClientPort = NULL;
    Status = ConnectClient(ClientPort, &Message, ALPC_SYNC_CONNECTION, NULL);
    FinishServer(Thread);

    *ServerCommunicationPort = Context.CommunicationPort;
    return NT_SUCCESS(Status) && NT_SUCCESS(Context.AcceptStatus);
}

static
BOOLEAN
OpenConnection(
    _In_ HANDLE ServerPort,
    _Out_ PHANDLE ClientPort,
    _Out_ PHANDLE ServerCommunicationPort)
{
    return OpenConnectionWith(ServerPort, NULL, ClientPort, ServerCommunicationPort);
}

static
VOID
TestCreateAndQuery(VOID)
{
    ALPC_PORT_ATTRIBUTES Attributes;
    ALPC_BASIC_INFORMATION Basic;
    OBJECT_ATTRIBUTES ObjectAttributes;
    TEST_MESSAGE Message;
    HANDLE Port;
    ULONG ReturnLength;
    NTSTATUS Status;

    RtlZeroMemory(&Attributes, sizeof(Attributes));
    Attributes.MaxMessageLength = 0x10;
    Status = pfnCreatePort(&Port, NULL, &Attributes);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Attributes.MaxMessageLength = 0x10000;
    Status = pfnCreatePort(&Port, NULL, &Attributes);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Attributes.MaxMessageLength = 0x100;
    Attributes.Flags = ALPC_PORFLG_SYSTEM_PROCESS;
    Status = pfnCreatePort(&Port, NULL, &Attributes);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Attributes.Flags = 0;
    Attributes.SecurityQos.ImpersonationLevel = (SECURITY_IMPERSONATION_LEVEL)(SecurityDelegation + 1);
    Status = pfnCreatePort(&Port, NULL, &Attributes);
    ok_ntstatus(Status, STATUS_BAD_IMPERSONATION_LEVEL);

    /* OBJ_OPENIF is not valid for ALPC ports */
    InitializeObjectAttributes(&ObjectAttributes, &PortName, OBJ_OPENIF, NULL, NULL);
    Status = pfnCreatePort(&Port, &ObjectAttributes, NULL);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Status = pfnCreatePort(&Port, NULL, NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    ReturnLength = 0xdeadbeef;
    RtlFillMemory(&Basic, sizeof(Basic), 0xcc);
    Status = pfnQueryInformation(Port, AlpcBasicInformation, &Basic, sizeof(Basic), &ReturnLength);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_ulong(ReturnLength, (ULONG)sizeof(Basic));
    ok(Basic.Flags & ALPC_PORFLG_ALLOW_LPC_REQUESTS, "Flags 0x%lx lack ALLOW_LPC_REQUESTS\n", Basic.Flags);
    ok_eq_ulong(Basic.SequenceNo, 0UL);
    ok(Basic.PortContext == NULL, "PortContext %p\n", Basic.PortContext);

    ReturnLength = 0xdeadbeef;
    Status = pfnQueryInformation(Port, AlpcBasicInformation, &Basic, sizeof(Basic) - 1, &ReturnLength);
    ok_ntstatus(Status, STATUS_INFO_LENGTH_MISMATCH);
    ok_eq_ulong(ReturnLength, (ULONG)sizeof(Basic));

    Status = pfnQueryInformation(Port, (ALPC_PORT_INFORMATION_CLASS)99, &Basic, sizeof(Basic), NULL);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Status = pfnQueryInformation(Port, AlpcBasicInformation, NULL, sizeof(Basic), NULL);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    /* Nothing is queued, so the wait times out */
    Status = ReceiveMessage(Port, &Message, 50);
    ok_ntstatus(Status, STATUS_TIMEOUT);

    NtClose(Port);
}

static
VOID
TestConnectErrors(VOID)
{
    UNICODE_STRING Missing = RTL_CONSTANT_STRING(L"\\RPC Control\\AlpcApiTestMissingPort");
    TEST_MESSAGE Message;
    HANDLE Port = NULL;
    NTSTATUS Status;

    Status = pfnConnectPort(&Port, &Missing, NULL, NULL, ALPC_SYNC_CONNECTION, NULL, NULL, NULL, NULL, NULL, NULL);
    ok_ntstatus(Status, STATUS_OBJECT_NAME_NOT_FOUND);

    Status = pfnConnectPort(&Port, &PortName, NULL, NULL, ALPC_MSGFLG_RELEASE_MESSAGE, NULL, NULL, NULL, NULL, NULL, NULL);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    /* Mismatched lengths in the connection message */
    InitTestMessage(&Message, "x", 1);
    Message.Header.u1.s1.TotalLength += 1;
    Status = ConnectClient(&Port, &Message, ALPC_SYNC_CONNECTION, NULL);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
}

static
VOID
TestAcceptErrors(
    _In_ HANDLE ServerPort)
{
    TEST_MESSAGE Message;
    HANDLE Port;
    NTSTATUS Status;

    InitTestMessage(&Message, NULL, 0);
    Status = pfnAcceptConnectPort(&Port, ServerPort, 0, NULL, NULL, NULL, &Message.Header, NULL, TRUE);
    ok_ntstatus(Status, STATUS_REPLY_MESSAGE_MISMATCH);

    Message.Header.MessageId = 0x1234;
    Status = pfnAcceptConnectPort(&Port, NULL, 0, NULL, NULL, NULL, &Message.Header, NULL, TRUE);
    ok_ntstatus(Status, STATUS_INVALID_CONNECTION);
}

static
VOID
TestConnectAccept(
    _In_ HANDLE ServerPort)
{
    SERVER_CONTEXT Context;
    TEST_MESSAGE Message;
    ALPC_SERVER_SESSION_INFORMATION Session;
    ALPC_BASIC_INFORMATION Basic;
    HANDLE Thread, Client = NULL;
    SIZE_T Length = sizeof(Message);
    NTSTATUS Status;

    RtlZeroMemory(&Context, sizeof(Context));
    Context.ConnectionPort = ServerPort;
    Context.Mode = ServerAccept;
    Thread = StartServer(&Context);

    InitTestMessage(&Message, "hello", 6);
    Status = pfnConnectPort(&Client,
                            &PortName,
                            NULL,
                            NULL,
                            ALPC_SYNC_CONNECTION,
                            NULL,
                            &Message.Header,
                            &Length,
                            NULL,
                            NULL,
                            NULL);
    FinishServer(Thread);

    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_ntstatus(Context.ReceiveStatus, STATUS_SUCCESS);
    ok_ntstatus(Context.AcceptStatus, STATUS_SUCCESS);
    ok_eq_uint(Context.RequestType, LPC_CONNECTION_REQUEST);
    ok_eq_str(Context.RequestData, "hello");
    ok(Client != NULL, "No client handle\n");
    ok(Context.CommunicationPort != NULL, "No server communication handle\n");

    /* The client receives the accept reply in its connection buffer */
    ok_eq_uint(Message.Header.u2.s2.Type & 0xFF, LPC_CONNECTION_REPLY);
    ok_eq_uint(Message.Header.u1.s1.DataLength, 8);
    ok_eq_uint(Message.Header.u1.s1.TotalLength, sizeof(PORT_MESSAGE) + 8);
    ok_eq_str((PCSTR)Message.Data, "welcome");
    ok_eq_size(Length, sizeof(PORT_MESSAGE) + 8);
    ok(Message.Header.ClientId.UniqueThread != NULL, "Reply has no sender thread\n");

    if (Client)
    {
        Status = pfnQueryInformation(Client, AlpcBasicInformation, &Basic, sizeof(Basic), NULL);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok(Basic.PortContext == Client, "Client context %p, handle %p\n", Basic.PortContext, Client);

        Status = pfnQueryInformation(Client, AlpcServerSessionInformation, &Session, sizeof(Session), NULL);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok_eq_ulong(Session.ProcessId, GetCurrentProcessId());

        NtClose(Client);
    }

    if (Context.CommunicationPort)
        NtClose(Context.CommunicationPort);

    /* The client close leaves LPC_PORT_CLOSED on the connection port */
    Status = ReceiveMessage(ServerPort, &Message, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_uint(Message.Header.u2.s2.Type & 0xFF, LPC_PORT_CLOSED);
    ok_eq_uint(Message.Header.u1.s1.DataLength, sizeof(LARGE_INTEGER));
}

static
VOID
TestRefuse(
    _In_ HANDLE ServerPort)
{
    SERVER_CONTEXT Context;
    TEST_MESSAGE Message;
    HANDLE Thread, Client = (HANDLE)(ULONG_PTR)0x1234;
    NTSTATUS Status;

    RtlZeroMemory(&Context, sizeof(Context));
    Context.ConnectionPort = ServerPort;
    Context.Mode = ServerRefuse;
    Thread = StartServer(&Context);

    InitTestMessage(&Message, "go away", 8);
    Status = ConnectClient(&Client, &Message, ALPC_SYNC_CONNECTION, NULL);
    FinishServer(Thread);

    ok_ntstatus(Status, STATUS_PORT_CONNECTION_REFUSED);
    ok_ntstatus(Context.AcceptStatus, STATUS_SUCCESS);
    ok(Client == (HANDLE)(ULONG_PTR)0x1234, "Handle was written: %p\n", Client);
}

static
VOID
TestConnectTimeout(
    _In_ HANDLE ServerPort)
{
    SERVER_CONTEXT Context;
    LARGE_INTEGER Timeout;
    HANDLE Thread, Client = NULL;
    NTSTATUS Status;

    RtlZeroMemory(&Context, sizeof(Context));
    Context.ConnectionPort = ServerPort;
    Context.Mode = ServerIgnore;
    Thread = StartServer(&Context);

    Timeout.QuadPart = -100 * 10000;
    Status = ConnectClient(&Client, NULL, ALPC_SYNC_CONNECTION, &Timeout);
    FinishServer(Thread);

    ok_ntstatus(Status, STATUS_TIMEOUT);
    ok(Client == NULL, "Handle was written: %p\n", Client);
}

static
DWORD
WINAPI
EchoServerThread(
    _In_ PVOID Parameter)
{
    PSERVER_CONTEXT Context = Parameter;
    TEST_MESSAGE Message;
    TEST_MESSAGE Reply;
    ULONG Count;

    /* Expect a datagram first, then one request to answer */
    for (Count = 0; Count < 2; Count++)
    {
        Context->ReceiveStatus = ReceiveMessage(Context->ConnectionPort, &Message, 5000);
        if (Context->ReceiveStatus != STATUS_SUCCESS)
            return 0;

        if ((Message.Header.u2.s2.Type & 0xFF) == LPC_DATAGRAM)
        {
            Context->RequestType = LPC_DATAGRAM;
            continue;
        }

        InitTestMessage(&Reply, (PCSTR)Message.Data, Message.Header.u1.s1.DataLength);
        Reply.Header.MessageId = Message.Header.MessageId;
        Reply.Header.CallbackId = Message.Header.CallbackId;
        Context->AcceptStatus = pfnSendWaitReceivePort(Context->CommunicationPort,
                                                       ALPC_MSGFLG_RELEASE_MESSAGE,
                                                       &Reply.Header,
                                                       NULL,
                                                       NULL,
                                                       NULL,
                                                       NULL,
                                                       NULL);
    }

    return 0;
}

static
VOID
TestMessages(
    _In_ HANDLE ServerPort)
{
    SERVER_CONTEXT Context;
    TEST_MESSAGE Message, Reply;
    HANDLE Client, ServerComm, Thread;
    SIZE_T Length;
    NTSTATUS Status;

    if (!OpenConnection(ServerPort, &Client, &ServerComm))
    {
        skip("Connection failed\n");
        return;
    }

    /* Argument checks */
    InitTestMessage(&Message, "bad", 3);
    Message.Header.u1.s1.TotalLength += 4;
    Status = pfnSendWaitReceivePort(Client, ALPC_MSGFLG_RELEASE_MESSAGE, &Message.Header, NULL, NULL, NULL, NULL, NULL);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    InitTestMessage(&Message, "x", 1);
    Status = pfnSendWaitReceivePort(Client, ALPC_MSGFLG_SYNC_REQUEST, &Message.Header, NULL, NULL, NULL, NULL, NULL);
    ok_ntstatus(Status, STATUS_LPC_RECEIVE_BUFFER_EXPECTED);

    Length = sizeof(Reply);
    Status = pfnSendWaitReceivePort(Client,
                                    ALPC_MSGFLG_SYNC_REQUEST | ALPC_MSGFLG_RELEASE_MESSAGE,
                                    &Message.Header,
                                    NULL,
                                    &Reply.Header,
                                    &Length,
                                    NULL,
                                    NULL);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER_2);

    Status = pfnSendWaitReceivePort(Client, ALPC_MSGFLG_SYNC_REQUEST, NULL, NULL, &Reply.Header, &Length, NULL, NULL);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER_2);

    /* A new message must not carry a client id */
    InitTestMessage(&Message, "x", 1);
    Message.Header.ClientId.UniqueThread = (HANDLE)(ULONG_PTR)4;
    Status = pfnSendWaitReceivePort(Client, ALPC_MSGFLG_RELEASE_MESSAGE, &Message.Header, NULL, NULL, NULL, NULL, NULL);
    ok_ntstatus(Status, STATUS_INVALID_MESSAGE);

    /* A client without ALLOW_LPC_REQUESTS takes no new messages from the server */
    InitTestMessage(&Message, "x", 1);
    Status = pfnSendWaitReceivePort(ServerComm, ALPC_MSGFLG_RELEASE_MESSAGE, &Message.Header, NULL, NULL, NULL, NULL, NULL);
    ok_ntstatus(Status, STATUS_LPC_REQUESTS_NOT_ALLOWED);

    /* Datagram and a synchronous request answered by the echo server */
    RtlZeroMemory(&Context, sizeof(Context));
    Context.ConnectionPort = ServerPort;
    Context.CommunicationPort = ServerComm;
    Thread = CreateThread(NULL, 0, EchoServerThread, &Context, 0, NULL);

    InitTestMessage(&Message, "datagram", 9);
    Status = pfnSendWaitReceivePort(Client, ALPC_MSGFLG_RELEASE_MESSAGE, &Message.Header, NULL, NULL, NULL, NULL, NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);

    InitTestMessage(&Message, "request", 8);
    Length = sizeof(Reply);
    RtlZeroMemory(&Reply, sizeof(Reply));
    Status = pfnSendWaitReceivePort(Client,
                                    ALPC_MSGFLG_SYNC_REQUEST,
                                    &Message.Header,
                                    NULL,
                                    &Reply.Header,
                                    &Length,
                                    NULL,
                                    NULL);
    FinishServer(Thread);

    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_ntstatus(Context.ReceiveStatus, STATUS_SUCCESS);
    ok_ntstatus(Context.AcceptStatus, STATUS_SUCCESS);
    ok_eq_uint(Context.RequestType, LPC_DATAGRAM);
    ok_eq_uint(Reply.Header.u2.s2.Type & 0xFF, LPC_REPLY);
    ok_eq_uint(Reply.Header.u1.s1.DataLength, 8);
    ok_eq_str((PCSTR)Reply.Data, "request");
    ok_eq_size(Length, sizeof(PORT_MESSAGE) + 8);

    /* A message too large for the receive buffer stays queued */
    InitTestMessage(&Message, "0123456789abcdef", 17);
    Status = pfnSendWaitReceivePort(Client, ALPC_MSGFLG_RELEASE_MESSAGE, &Message.Header, NULL, NULL, NULL, NULL, NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);

    Length = sizeof(PORT_MESSAGE);
    Status = pfnSendWaitReceivePort(ServerPort, 0, NULL, NULL, &Reply.Header, &Length, NULL, NULL);
    ok_ntstatus(Status, STATUS_BUFFER_TOO_SMALL);
    ok_eq_size(Length, sizeof(PORT_MESSAGE) + 17);

    Status = ReceiveMessage(ServerPort, &Reply, 1000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_uint(Reply.Header.u2.s2.Type & 0xFF, LPC_DATAGRAM);
    ok_eq_str((PCSTR)Reply.Data, "0123456789abcdef");

    /* Disconnect */
    Status = pfnDisconnectPort(Client, 2);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Status = pfnDisconnectPort(Client, 0);
    ok_ntstatus(Status, STATUS_SUCCESS);

    Status = pfnDisconnectPort(Client, 0);
    ok_ntstatus(Status, STATUS_PORT_DISCONNECTED);

    InitTestMessage(&Message, "late", 5);
    Status = pfnSendWaitReceivePort(Client, ALPC_MSGFLG_RELEASE_MESSAGE, &Message.Header, NULL, NULL, NULL, NULL, NULL);
    ok_ntstatus(Status, STATUS_PORT_DISCONNECTED);

    NtClose(Client);
    NtClose(ServerComm);

    /* Drain a close notification, if one was queued */
    ReceiveMessage(ServerPort, &Reply, 200);
}

static
VOID
TestAttributeErrors(
    _In_ HANDLE Client)
{
    ATTRIBUTE_BUFFER Buffer;
    PALPC_MESSAGE_ATTRIBUTES Attributes;
    PALPC_SECURITY_ATTR Security;
    PALPC_DATA_VIEW_ATTR View;
    PALPC_HANDLE_ATTR Handle;
    NTSTATUS Status;

    /* Every valid attribute must also be allocated */
    Attributes = PrepareAttributes(&Buffer, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    Attributes->ValidAttributes = ALPC_MESSAGE_VIEW_ATTRIBUTE;
    Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE, "x", Attributes);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    /* A direct event needs a context attribute */
    Attributes = PrepareAttributes(&Buffer, ALPC_MESSAGE_DIRECT_ATTRIBUTE);
    Attributes->ValidAttributes = ALPC_MESSAGE_DIRECT_ATTRIBUTE;
    Status = SendText(Client, 0, "x", Attributes);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Attributes = PrepareAttributes(&Buffer, ALPC_MESSAGE_SECURITY_ATTRIBUTE);
    Attributes->ValidAttributes = ALPC_MESSAGE_SECURITY_ATTRIBUTE;
    Security = GetAttribute(Attributes, ALPC_MESSAGE_SECURITY_ATTRIBUTE);

    Security->Flags = TEST_SECURITY_RELEASE | TEST_SECURITY_CREATE_HANDLE;
    Security->ContextHandle = TEST_SECURITY_NEW_CONTEXT;
    Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE, "x", Attributes);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Security->Flags = 0x100;
    Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE, "x", Attributes);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Security->Flags = TEST_SECURITY_RELEASE;
    Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE, "x", Attributes);
    ok_ntstatus(Status, STATUS_INVALID_HANDLE);

    Security->Flags = 0;
    Security->ContextHandle = (ALPC_HANDLE)(ULONG_PTR)0x1234;
    Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE, "x", Attributes);
    ok_ntstatus(Status, STATUS_INVALID_HANDLE);

    Attributes = PrepareAttributes(&Buffer, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    Attributes->ValidAttributes = ALPC_MESSAGE_VIEW_ATTRIBUTE;
    View = GetAttribute(Attributes, ALPC_MESSAGE_VIEW_ATTRIBUTE);

    View->Flags = 0x80000;
    Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE, "x", Attributes);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    View->Flags = 0;
    View->SectionHandle = (ALPC_HANDLE)(ULONG_PTR)0x1234;
    Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE, "x", Attributes);
    ok_ntstatus(Status, STATUS_INVALID_ADDRESS);

    View->ViewBase = (PVOID)(ULONG_PTR)0x10000;
    Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE, "x", Attributes);
    ok_ntstatus(Status, STATUS_INVALID_HANDLE);

    Attributes = PrepareAttributes(&Buffer, ALPC_MESSAGE_HANDLE_ATTRIBUTE);
    Attributes->ValidAttributes = ALPC_MESSAGE_HANDLE_ATTRIBUTE;
    Handle = GetAttribute(Attributes, ALPC_MESSAGE_HANDLE_ATTRIBUTE);

    Handle->Flags = 0x100000;
    Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE, "x", Attributes);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    /* For an indirect attribute ObjectType holds the handle count */
    Handle->Flags = TEST_HANDLE_INDIRECT;
    Handle->ObjectType = 0x201;
    Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE, "x", Attributes);
    ok_ntstatus(Status, STATUS_LPC_HANDLE_COUNT_EXCEEDED);

    Handle->ObjectType = 1;
    Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE, "x", Attributes);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Handle->Flags = 0;
    Handle->ObjectType = 0;
    Handle->Handle = (HANDLE)(ULONG_PTR)0x1234;
    Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE, "x", Attributes);
    ok_ntstatus(Status, STATUS_INVALID_HANDLE);
}

static
VOID
TestContextAttribute(
    _In_ HANDLE Client,
    _In_ HANDLE ServerPort,
    _In_ HANDLE ServerComm)
{
    ATTRIBUTE_BUFFER SendBuffer, ReceiveBuffer;
    PALPC_MESSAGE_ATTRIBUTES Attributes, Received;
    PALPC_CONTEXT_ATTR Context;
    TEST_MESSAGE Request, Reply;
    ULONG MessageId;
    NTSTATUS Status;

    Attributes = PrepareAttributes(&SendBuffer, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    Attributes->ValidAttributes = ALPC_MESSAGE_CONTEXT_ATTRIBUTE;
    Context = GetAttribute(Attributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    Context->MessageContext = (PVOID)(ULONG_PTR)0x1111;
    Context->Sequence = 0xdead;
    Status = SendText(Client, 0, "context", Attributes);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok(Context->MessageId != 0, "No message id\n");
    ok_eq_ulong(Context->Sequence, 0UL);
    ok(Context->PortContext == (PVOID)Client, "Port context %p\n", Context->PortContext);
    MessageId = Context->MessageId;

    /* The server side has its own, still empty, message context */
    Received = PrepareAttributes(&ReceiveBuffer, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    Status = ReceiveWithAttributes(ServerPort, &Request, Received, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_hex(Received->ValidAttributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    Context = GetAttribute(Received, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    ok_eq_ulong(Context->MessageId, MessageId);
    ok_eq_ulong(Request.Header.MessageId, MessageId);
    ok_eq_ulong(Context->CallbackId, Request.Header.CallbackId);
    ok(Context->MessageContext == NULL, "Server context %p\n", Context->MessageContext);
    ok(Context->PortContext == (PVOID)ServerComm, "Port context %p\n", Context->PortContext);
    ok(Context->Sequence != 0, "No sequence\n");

    Attributes = PrepareAttributes(&SendBuffer, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    Attributes->ValidAttributes = ALPC_MESSAGE_CONTEXT_ATTRIBUTE;
    Context = GetAttribute(Attributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    Context->MessageContext = (PVOID)(ULONG_PTR)0x3333;
    Status = SendOnMessage(ServerComm, ALPC_MSGFLG_RELEASE_MESSAGE, &Request, "reply", Attributes);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_ulong(Context->MessageId, MessageId);
    ok(Context->PortContext == (PVOID)ServerComm, "Port context %p\n", Context->PortContext);

    /* The client gets its own context back with the reply */
    Received = PrepareAttributes(&ReceiveBuffer, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    Status = ReceiveWithAttributes(Client, &Reply, Received, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_uint(Reply.Header.u2.s2.Type & 0xFF, LPC_REPLY);
    ok_eq_hex(Received->ValidAttributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    Context = GetAttribute(Received, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    ok(Context->MessageContext == (PVOID)(ULONG_PTR)0x1111, "Client context %p\n", Context->MessageContext);
    ok(Context->PortContext == (PVOID)Client, "Port context %p\n", Context->PortContext);
    ok_eq_ulong(Context->MessageId, MessageId);
}

static
VOID
TestSecurityContexts(
    _In_ HANDLE Client,
    _In_ HANDLE ServerPort,
    _In_ HANDLE ServerComm)
{
    SECURITY_QUALITY_OF_SERVICE Qos;
    ATTRIBUTE_BUFFER SendBuffer, ReceiveBuffer;
    PALPC_MESSAGE_ATTRIBUTES Attributes, Received;
    PALPC_SECURITY_ATTR Security;
    PALPC_TOKEN_ATTR Token;
    ALPC_SECURITY_ATTR Create;
    ALPC_HANDLE Context, Revoked;
    HANDLE NoToken;
    TEST_MESSAGE Request, Reply, Broken;
    NTSTATUS Status;

    RtlZeroMemory(&Qos, sizeof(Qos));
    Qos.Length = sizeof(Qos);
    Qos.ImpersonationLevel = SecurityImpersonation;
    Qos.ContextTrackingMode = SECURITY_STATIC_TRACKING;

    RtlZeroMemory(&Create, sizeof(Create));
    Create.QoS = &Qos;
    Status = pfnCreateSecurityContext(Client, 1, &Create);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Status = pfnCreateSecurityContext(Client, 0, &Create);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    ok((ULONG_PTR)Create.ContextHandle >= 16, "Context handle %p\n", Create.ContextHandle);
    Context = Create.ContextHandle;

    /* The handle table is shared, but only the creating port may change a context */
    Status = pfnDeleteSecurityContext(ServerComm, 0, Context);
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);
    Status = pfnRevokeSecurityContext(ServerComm, 0, Context);
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);
    Status = pfnDeleteSecurityContext(Client, 1, Context);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = pfnDeleteSecurityContext(Client, 0, (ALPC_HANDLE)(ULONG_PTR)0x1234);
    ok_ntstatus(Status, STATUS_INVALID_HANDLE);

    Attributes = PrepareAttributes(&SendBuffer, ALPC_MESSAGE_SECURITY_ATTRIBUTE);
    Attributes->ValidAttributes = ALPC_MESSAGE_SECURITY_ATTRIBUTE;
    Security = GetAttribute(Attributes, ALPC_MESSAGE_SECURITY_ATTRIBUTE);
    Security->ContextHandle = Context;
    Status = SendText(Client, 0, "secure", Attributes);
    ok_ntstatus(Status, STATUS_SUCCESS);

    Received = PrepareAttributes(&ReceiveBuffer, ALPC_MESSAGE_SECURITY_ATTRIBUTE | ALPC_MESSAGE_TOKEN_ATTRIBUTE);
    Status = ReceiveWithAttributes(ServerPort, &Request, Received, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_hex(Received->ValidAttributes, ALPC_MESSAGE_SECURITY_ATTRIBUTE | ALPC_MESSAGE_TOKEN_ATTRIBUTE);
    Security = GetAttribute(Received, ALPC_MESSAGE_SECURITY_ATTRIBUTE);
    ok(Security->ContextHandle == Context, "Context %p, sent %p\n", Security->ContextHandle, Context);
    Token = GetAttribute(Received, ALPC_MESSAGE_TOKEN_ATTRIBUTE);
    ok(Token->TokenId != 0, "No token id\n");
    ok(Token->AuthenticationId != 0, "No logon id\n");

    Broken = Request;
    Broken.Header.MessageId = 0;
    Status = pfnImpersonateClientOfPort(ServerPort, &Broken.Header, NULL);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = pfnImpersonateClientOfPort(ServerPort, &Request.Header, (PVOID)(ULONG_PTR)0x10);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Status = pfnImpersonateClientOfPort(ServerPort, &Request.Header, NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    NoToken = NULL;
    Status = NtSetInformationThread(NtCurrentThread(), ThreadImpersonationToken, &NoToken, sizeof(NoToken));
    ok_ntstatus(Status, STATUS_SUCCESS);

    /* An impersonated context can no longer be revoked */
    Status = pfnRevokeSecurityContext(Client, 0, Context);
    ok_ntstatus(Status, STATUS_UNSUCCESSFUL);

    Status = SendOnMessage(ServerComm, ALPC_MSGFLG_RELEASE_MESSAGE, &Request, "done", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = ReceiveMessage(Client, &Reply, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);

    /* A finished request cannot be impersonated */
    Status = pfnImpersonateClientOfPort(ServerPort, &Request.Header, NULL);
    ok_ntstatus(Status, STATUS_INVALID_MESSAGE);

    /* A revoked context refuses impersonation */
    RtlZeroMemory(&Create, sizeof(Create));
    Create.QoS = &Qos;
    Status = pfnCreateSecurityContext(Client, 0, &Create);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Revoked = Create.ContextHandle;
    Status = pfnRevokeSecurityContext(Client, 0, Revoked);
    ok_ntstatus(Status, STATUS_SUCCESS);

    Attributes = PrepareAttributes(&SendBuffer, ALPC_MESSAGE_SECURITY_ATTRIBUTE);
    Attributes->ValidAttributes = ALPC_MESSAGE_SECURITY_ATTRIBUTE;
    Security = GetAttribute(Attributes, ALPC_MESSAGE_SECURITY_ATTRIBUTE);
    Security->ContextHandle = Revoked;
    Status = SendText(Client, 0, "revoked", Attributes);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = ReceiveMessage(ServerPort, &Request, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = pfnImpersonateClientOfPort(ServerPort, &Request.Header, NULL);
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);
    Status = SendOnMessage(ServerComm, ALPC_MSGFLG_RELEASE_MESSAGE, &Request, "done", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = ReceiveMessage(Client, &Reply, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);

    Status = pfnDeleteSecurityContext(Client, 0, Context);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = pfnDeleteSecurityContext(Client, 0, Context);
    ok_ntstatus(Status, STATUS_INVALID_HANDLE);
    Status = pfnDeleteSecurityContext(Client, 0, Revoked);
    ok_ntstatus(Status, STATUS_SUCCESS);

    /* A context made for the message and put in the table on the way */
    Attributes = PrepareAttributes(&SendBuffer, ALPC_MESSAGE_SECURITY_ATTRIBUTE);
    Attributes->ValidAttributes = ALPC_MESSAGE_SECURITY_ATTRIBUTE;
    Security = GetAttribute(Attributes, ALPC_MESSAGE_SECURITY_ATTRIBUTE);
    Security->Flags = TEST_SECURITY_CREATE_HANDLE;
    Security->QoS = &Qos;
    Security->ContextHandle = TEST_SECURITY_NEW_CONTEXT;
    Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE, "created", Attributes);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Context = Security->ContextHandle;
    ok((ULONG_PTR)Context >= 16 && Context != TEST_SECURITY_NEW_CONTEXT, "Context handle %p\n", Context);

    Received = PrepareAttributes(&ReceiveBuffer, ALPC_MESSAGE_SECURITY_ATTRIBUTE);
    Status = ReceiveWithAttributes(ServerPort, &Request, Received, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_hex(Received->ValidAttributes, ALPC_MESSAGE_SECURITY_ATTRIBUTE);
    Security = GetAttribute(Received, ALPC_MESSAGE_SECURITY_ATTRIBUTE);
    ok(Security->ContextHandle == Context, "Context %p, created %p\n", Security->ContextHandle, Context);

    Status = pfnDeleteSecurityContext(Client, 0, Context);
    ok_ntstatus(Status, STATUS_SUCCESS);
}

static
VOID
TestSections(
    _In_ HANDLE Client,
    _In_ HANDLE ServerPort,
    _In_ HANDLE ServerComm)
{
    ATTRIBUTE_BUFFER SendBuffer, ReceiveBuffer;
    PALPC_MESSAGE_ATTRIBUTES Attributes, Received;
    PALPC_DATA_VIEW_ATTR View;
    ALPC_DATA_VIEW_ATTR Local, Second;
    ALPC_HANDLE Section;
    TEST_MESSAGE Message;
    SIZE_T Actual;
    PVOID ServerView;
    NTSTATUS Status;

    Status = pfnCreatePortSection(Client, 1, NULL, 0x1000, &Section, &Actual);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = pfnCreatePortSection(Client, 0x40000, (HANDLE)(ULONG_PTR)4, 0x1000, &Section, &Actual);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = pfnCreatePortSection(Client, 0, NULL, 0, &Section, &Actual);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Actual = 0;
    Section = NULL;
    Status = pfnCreatePortSection(Client, 0, NULL, 0x1000, &Section, &Actual);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    ok_eq_size(Actual, 0x10000);
    ok((ULONG_PTR)Section >= 16, "Section handle %p\n", Section);

    RtlZeroMemory(&Local, sizeof(Local));
    Local.SectionHandle = Section;
    Local.ViewSize = 0x1000;
    Status = pfnCreateSectionView(Client, 1, &Local);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Local.Flags = 1;
    Status = pfnCreateSectionView(Client, 0, &Local);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Local.Flags = 0;

    Local.ViewSize = 0;
    Status = pfnCreateSectionView(Client, 0, &Local);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Local.ViewSize = 0x1000;

    Local.ViewBase = (PVOID)(ULONG_PTR)0x10000;
    Status = pfnCreateSectionView(Client, 0, &Local);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Local.ViewBase = NULL;

    Local.SectionHandle = (ALPC_HANDLE)(ULONG_PTR)0x1234;
    Status = pfnCreateSectionView(Client, 0, &Local);
    ok_ntstatus(Status, STATUS_INVALID_HANDLE);
    Local.SectionHandle = Section;

    Status = pfnCreateSectionView(Client, 0, &Local);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        pfnDeletePortSection(Client, 0, Section);
        return;
    }
    ok(Local.ViewBase != NULL, "No view\n");
    ok_eq_size(Local.ViewSize, 0x1000);
    StringCbCopyA(Local.ViewBase, Local.ViewSize, "shared text");

    /* The 64K section holds one region, so a second view does not fit */
    RtlZeroMemory(&Second, sizeof(Second));
    Second.SectionHandle = Section;
    Second.ViewSize = 0x1000;
    Status = pfnCreateSectionView(Client, 0, &Second);
    ok_ntstatus(Status, STATUS_INSUFFICIENT_RESOURCES);

    /* A view the port does not own */
    Attributes = PrepareAttributes(&SendBuffer, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    Attributes->ValidAttributes = ALPC_MESSAGE_VIEW_ATTRIBUTE;
    View = GetAttribute(Attributes, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    *View = Local;
    View->ViewBase = (PUCHAR)Local.ViewBase + 0x1000;
    Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE, "x", Attributes);
    ok_ntstatus(Status, STATUS_INVALID_ADDRESS);

    /* The receiver gets its own mapping of the same pages */
    *View = Local;
    Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE, "view", Attributes);
    ok_ntstatus(Status, STATUS_SUCCESS);

    Received = PrepareAttributes(&ReceiveBuffer, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    Status = ReceiveWithAttributes(ServerPort, &Message, Received, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_hex(Received->ValidAttributes, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    View = GetAttribute(Received, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    ServerView = View->ViewBase;
    ok(ServerView != NULL && ServerView != Local.ViewBase, "Server view %p, client view %p\n", ServerView, Local.ViewBase);
    ok_eq_size(View->ViewSize, 0x1000);
    ok(View->SectionHandle == NULL, "Section handle %p\n", View->SectionHandle);
    if (ServerView)
    {
        ok_eq_str((PCSTR)ServerView, "shared text");
        StringCbCopyA(ServerView, 0x1000, "answer");
        ok_eq_str((PCSTR)Local.ViewBase, "answer");
    }

    Status = pfnDeleteSectionView(ServerPort, 0, ServerView);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = pfnDeleteSectionView(ServerPort, 0, ServerView);
    ok_ntstatus(Status, STATUS_INVALID_ADDRESS);

    /* An auto release view goes away once the receiver has its own */
    Attributes = PrepareAttributes(&SendBuffer, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    Attributes->ValidAttributes = ALPC_MESSAGE_VIEW_ATTRIBUTE;
    View = GetAttribute(Attributes, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    *View = Local;
    View->Flags = TEST_VIEW_AUTO_RELEASE;
    Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE, "release", Attributes);
    ok_ntstatus(Status, STATUS_SUCCESS);

    Received = PrepareAttributes(&ReceiveBuffer, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    Status = ReceiveWithAttributes(ServerPort, &Message, Received, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_hex(Received->ValidAttributes, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    View = GetAttribute(Received, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    if (View->ViewBase)
        ok_eq_str((PCSTR)View->ViewBase, "answer");

    Status = pfnDeleteSectionView(Client, 0, Local.ViewBase);
    ok_ntstatus(Status, STATUS_INVALID_ADDRESS);
    Status = pfnDeleteSectionView(ServerPort, 0, View->ViewBase);
    ok_ntstatus(Status, STATUS_SUCCESS);

    Status = pfnDeleteSectionView(Client, 1, Local.ViewBase);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = pfnDeleteSectionView(Client, 0, (PVOID)(ULONG_PTR)0x1000);
    ok_ntstatus(Status, STATUS_INVALID_ADDRESS);

    /* Sections live in the connection table and have no owner check */
    Status = pfnDeletePortSection(Client, 1, Section);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = pfnDeletePortSection(ServerComm, 0, Section);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = pfnDeletePortSection(Client, 0, Section);
    ok_ntstatus(Status, STATUS_INVALID_HANDLE);
}

static
VOID
TestExistingMessage(
    _In_ HANDLE Client,
    _In_ HANDLE ServerPort,
    _In_ HANDLE ServerComm)
{
    TEST_MESSAGE Request, Message;
    NTSTATUS Status;

    Status = SendText(Client, 0, "first", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = ReceiveMessage(ServerPort, &Request, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_uint(Request.Header.u2.s2.Type & 0xFF, LPC_REQUEST);

    /* Without the release flag the server asks back on the same message */
    Status = SendOnMessage(ServerComm, 0, &Request, "callback", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);

    Status = ReceiveMessage(Client, &Message, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_uint(Message.Header.u2.s2.Type & 0xFF, LPC_REQUEST);
    ok_eq_ulong(Message.Header.MessageId, Request.Header.MessageId);
    ok_eq_str((PCSTR)Message.Data, "callback");

    Status = SendOnMessage(Client, ALPC_MSGFLG_RELEASE_MESSAGE, &Message, "answer", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);

    Status = ReceiveMessage(ServerPort, &Message, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_uint(Message.Header.u2.s2.Type & 0xFF, LPC_REPLY);
    ok_eq_str((PCSTR)Message.Data, "answer");

    /* The answer released the message */
    Status = SendOnMessage(ServerComm, ALPC_MSGFLG_RELEASE_MESSAGE, &Request, "late", NULL);
    ok_ntstatus(Status, STATUS_INVALID_MESSAGE);
}

static
VOID
TestConnectionPortCallback(
    _In_ HANDLE Client,
    _In_ HANDLE ServerPort,
    _In_ HANDLE ServerComm)
{
    TEST_MESSAGE Message;
    ATTRIBUTE_BUFFER Buffer;
    PALPC_MESSAGE_ATTRIBUTES Attributes;
    PALPC_CONTEXT_ATTR Context;
    NTSTATUS Status;
    ULONG Sequence;

    Status = SendText(Client, 0, "first", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Attributes = PrepareAttributes(&Buffer, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    Status = ReceiveWithAttributes(ServerPort, &Message, Attributes, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (Status != STATUS_SUCCESS)
        return;

    Context = GetAttribute(Attributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    ok(Context->PortContext == ServerComm, "First context %p\n", Context->PortContext);
    Sequence = Context->Sequence;

    /* A callback sent through the listener still belongs to the accepted connection. */
    Status = SendOnMessage(ServerPort, 0, &Message, "command", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = ReceiveMessage(Client, &Message, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (Status != STATUS_SUCCESS)
        return;

    Status = SendOnMessage(Client, 0, &Message, "next", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Attributes = PrepareAttributes(&Buffer, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    Status = ReceiveWithAttributes(ServerPort, &Message, Attributes, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (Status != STATUS_SUCCESS)
        return;

    ok_eq_hex(Attributes->ValidAttributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    Context = GetAttribute(Attributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    ok(Context->PortContext == ServerComm, "Callback context %p, expected %p\n",
       Context->PortContext, ServerComm);
    ok_eq_ulong(Context->Sequence, Sequence + 1);
    Status = SendOnMessage(ServerPort, ALPC_MSGFLG_RELEASE_MESSAGE, &Message, "done", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = ReceiveMessage(Client, &Message, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
}

static
VOID
TestDirectAttribute(
    _In_ HANDLE Client,
    _In_ HANDLE ServerPort,
    _In_ HANDLE ServerComm)
{
    ATTRIBUTE_BUFFER Buffer;
    PALPC_MESSAGE_ATTRIBUTES Attributes;
    PALPC_DIRECT_ATTR Direct;
    TEST_MESSAGE Request, Reply;
    LARGE_INTEGER Timeout;
    SIZE_T Length;
    HANDLE Event;
    NTSTATUS Status;

    Event = CreateEventW(NULL, FALSE, FALSE, NULL);
    ok(Event != NULL, "CreateEvent failed\n");
    if (!Event)
        return;

    Attributes = PrepareAttributes(&Buffer, ALPC_MESSAGE_CONTEXT_ATTRIBUTE | ALPC_MESSAGE_DIRECT_ATTRIBUTE);
    Attributes->ValidAttributes = ALPC_MESSAGE_CONTEXT_ATTRIBUTE | ALPC_MESSAGE_DIRECT_ATTRIBUTE;
    Direct = GetAttribute(Attributes, ALPC_MESSAGE_DIRECT_ATTRIBUTE);
    Direct->Event = Event;

    /* Only a request can ask for a direct completion */
    Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE, "x", Attributes);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    Status = SendText(Client, 0, "direct", Attributes);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = ReceiveMessage(ServerPort, &Request, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_ulong(WaitForSingleObject(Event, 0), WAIT_TIMEOUT);

    if (pfnQueryInformationMessage)
    {
        Status = pfnQueryInformationMessage(Client, &Request.Header, AlpcMessageDirectStatusInformation, NULL, 0, NULL);
        ok_ntstatus(Status, STATUS_PENDING);
    }

    Status = SendOnMessage(ServerComm, ALPC_MSGFLG_RELEASE_MESSAGE, &Request, "done", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_ulong(WaitForSingleObject(Event, 2000), WAIT_OBJECT_0);

    /* The reply sits on the direct queue, out of reach of a plain receive */
    Status = ReceiveMessage(Client, &Reply, 200);
    ok_ntstatus(Status, STATUS_TIMEOUT);
    if (pfnQueryInformationMessage)
    {
        Status = pfnQueryInformationMessage(Client, &Request.Header, AlpcMessageDirectStatusInformation, NULL, 0, NULL);
        ok_ntstatus(Status, STATUS_SUCCESS);
    }

    /* Sending with the direct receive flag is refused */
    Status = SendText(Client, TEST_RECEIVE_DIRECT, "x", NULL);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER_2);

    RtlZeroMemory(&Reply, sizeof(Reply));
    Reply.Header.MessageId = Request.Header.MessageId;
    Reply.Header.CallbackId = Request.Header.CallbackId;
    Length = sizeof(Reply);
    Timeout.QuadPart = -20000000LL;
    Status = pfnSendWaitReceivePort(Client, TEST_RECEIVE_DIRECT, NULL, NULL, &Reply.Header, &Length, NULL, &Timeout);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_uint(Reply.Header.u2.s2.Type & 0xFF, LPC_REPLY);
    ok_eq_ulong(Reply.Header.MessageId, Request.Header.MessageId);
    ok_eq_str((PCSTR)Reply.Data, "done");

    CloseHandle(Event);
}

/**
 * @brief Send an object to the server and return what the server got for it.
 */
static
NTSTATUS
PassHandle(
    _In_ HANDLE Client,
    _In_ HANDLE ServerPort,
    _In_ HANDLE Object,
    _In_ ULONG Flags,
    _In_ ACCESS_MASK DesiredAccess,
    _Out_ PALPC_HANDLE_ATTR Result,
    _Out_ PULONG Valid)
{
    ATTRIBUTE_BUFFER SendBuffer, ReceiveBuffer;
    PALPC_MESSAGE_ATTRIBUTES Attributes, Received;
    PALPC_HANDLE_ATTR Handle;
    TEST_MESSAGE Message;
    NTSTATUS Status;

    RtlZeroMemory(Result, sizeof(*Result));
    *Valid = 0;

    Attributes = PrepareAttributes(&SendBuffer, ALPC_MESSAGE_HANDLE_ATTRIBUTE);
    Attributes->ValidAttributes = ALPC_MESSAGE_HANDLE_ATTRIBUTE;
    Handle = GetAttribute(Attributes, ALPC_MESSAGE_HANDLE_ATTRIBUTE);
    Handle->Flags = Flags;
    Handle->Handle = Object;
    Handle->DesiredAccess = DesiredAccess;
    Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE, "handle", Attributes);
    if (!NT_SUCCESS(Status))
        return Status;

    Received = PrepareAttributes(&ReceiveBuffer, ALPC_MESSAGE_HANDLE_ATTRIBUTE);
    Status = ReceiveWithAttributes(ServerPort, &Message, Received, 2000);
    *Valid = Received->ValidAttributes;
    Handle = GetAttribute(Received, ALPC_MESSAGE_HANDLE_ATTRIBUTE);
    *Result = *Handle;
    return Status;
}

static
VOID
TestHandleAttribute(
    _In_ HANDLE ServerPort,
    _In_ HANDLE PlainClient)
{
    ALPC_PORT_ATTRIBUTES Accept;
    ALPC_HANDLE_ATTR Result;
    TEST_MESSAGE Message;
    HANDLE Client, ServerComm, Event, Limited, Semaphore;
    ULONG Valid;
    NTSTATUS Status;

    Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    Semaphore = CreateSemaphoreW(NULL, 0, 1, NULL);
    ok(Event != NULL && Semaphore != NULL, "Object creation failed\n");
    if (!Event || !Semaphore)
        return;

    /* A server port without ALLOW_DUP_OBJECT gets no handles */
    Status = PassHandle(PlainClient, ServerPort, Event, 0, SYNCHRONIZE, &Result, &Valid);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_hex(Valid, 0UL);

    RtlZeroMemory(&Accept, sizeof(Accept));
    Accept.Flags = ALPC_PORFLG_ALLOW_DUP_OBJECT;
    Accept.DupObjectTypes = TEST_OBJECT_EVENT;
    Accept.MaxMessageLength = sizeof(TEST_MESSAGE);
    Accept.SecurityQos.Length = sizeof(Accept.SecurityQos);
    Accept.SecurityQos.ImpersonationLevel = SecurityImpersonation;
    Accept.SecurityQos.ContextTrackingMode = SECURITY_DYNAMIC_TRACKING;
    if (!OpenConnectionWith(ServerPort, &Accept, &Client, &ServerComm))
    {
        skip("Connection failed\n");
        CloseHandle(Event);
        CloseHandle(Semaphore);
        return;
    }

    Status = PassHandle(Client, ServerPort, Event, 0, EVENT_MODIFY_STATE | SYNCHRONIZE, &Result, &Valid);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_hex(Valid, ALPC_MESSAGE_HANDLE_ATTRIBUTE);
    ok(Result.Handle != NULL && Result.Handle != Event, "Handle %p\n", Result.Handle);
    ok_eq_ulong(Result.ObjectType, TEST_OBJECT_EVENT);
    ok_eq_hex(Result.DesiredAccess, EVENT_MODIFY_STATE | SYNCHRONIZE);
    if (Result.Handle)
    {
        ok(SetEvent(Result.Handle), "SetEvent failed\n");
        ok_eq_ulong(WaitForSingleObject(Event, 0), WAIT_OBJECT_0);
        CloseHandle(Result.Handle);
    }

    /* The server only takes events */
    Status = PassHandle(Client, ServerPort, Semaphore, TEST_HANDLE_SAME_ACCESS, 0, &Result, &Valid);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_hex(Valid, 0UL);

    /* More access than the sender's handle has */
    if (DuplicateHandle(GetCurrentProcess(), Event, GetCurrentProcess(), &Limited, SYNCHRONIZE, FALSE, 0))
    {
        Status = PassHandle(Client, ServerPort, Limited, 0, EVENT_ALL_ACCESS, &Result, &Valid);
        ok_ntstatus(Status, STATUS_ACCESS_DENIED);
        CloseHandle(Limited);
    }
    else
    {
        ok(FALSE, "DuplicateHandle failed\n");
    }

    NtClose(Client);
    NtClose(ServerComm);
    ReceiveMessage(ServerPort, &Message, 200);

    CloseHandle(Event);
    CloseHandle(Semaphore);
}

static
VOID
TestConnectAttributes(
    _In_ HANDLE ServerPort)
{
    ATTRIBUTE_BUFFER OutBuffer, InBuffer, ServerBuffer, AcceptBuffer;
    PALPC_MESSAGE_ATTRIBUTES Out, In;
    PALPC_CONTEXT_ATTR OutContext, Context;
    SERVER_CONTEXT Server;
    TEST_MESSAGE Message;
    HANDLE Thread, Client = NULL;
    SIZE_T Length = sizeof(Message);
    NTSTATUS Status;

    Out = PrepareAttributes(&OutBuffer, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    Out->ValidAttributes = ALPC_MESSAGE_CONTEXT_ATTRIBUTE;
    OutContext = GetAttribute(Out, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    OutContext->MessageContext = (PVOID)(ULONG_PTR)0x4444;
    In = PrepareAttributes(&InBuffer, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);

    RtlZeroMemory(&Server, sizeof(Server));
    Server.ConnectionPort = ServerPort;
    Server.Mode = ServerAccept;
    Server.ReceiveAttributes = PrepareAttributes(&ServerBuffer,
                                                 ALPC_MESSAGE_CONTEXT_ATTRIBUTE | ALPC_MESSAGE_TOKEN_ATTRIBUTE);
    Server.AcceptMessageAttributes = PrepareAttributes(&AcceptBuffer, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    Server.AcceptMessageAttributes->ValidAttributes = ALPC_MESSAGE_CONTEXT_ATTRIBUTE;
    Context = GetAttribute(Server.AcceptMessageAttributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    Context->MessageContext = (PVOID)(ULONG_PTR)0x5555;
    Thread = StartServer(&Server);

    InitTestMessage(&Message, "attrs", 6);
    Status = pfnConnectPort(&Client,
                            &PortName,
                            NULL,
                            NULL,
                            ALPC_SYNC_CONNECTION,
                            NULL,
                            &Message.Header,
                            &Length,
                            Out,
                            In,
                            NULL);
    FinishServer(Thread);

    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_ntstatus(Server.AcceptStatus, STATUS_SUCCESS);
    ok(OutContext->MessageId != 0, "No message id\n");

    /* The connection request has no port context yet, but does carry the client token */
    ok_eq_hex(Server.ReceiveAttributes->ValidAttributes, ALPC_MESSAGE_TOKEN_ATTRIBUTE);
    Context = GetAttribute(Server.ReceiveAttributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    ok_eq_ulong(Context->MessageId, OutContext->MessageId);

    Context = GetAttribute(Server.AcceptMessageAttributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    ok_eq_ulong(Context->MessageId, OutContext->MessageId);
    ok(Context->PortContext == (PVOID)Server.CommunicationPort, "Port context %p\n", Context->PortContext);

    ok_eq_hex(In->ValidAttributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    Context = GetAttribute(In, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    ok(Context->MessageContext == (PVOID)(ULONG_PTR)0x4444, "Client context %p\n", Context->MessageContext);
    ok(Context->PortContext == (PVOID)Client, "Port context %p\n", Context->PortContext);

    if (Client)
        NtClose(Client);
    if (Server.CommunicationPort)
        NtClose(Server.CommunicationPort);
    ReceiveMessage(ServerPort, &Message, 200);
}

/**
 * @brief Send a new message with a context attribute and return what the kernel wrote back.
 */
static
NTSTATUS
SendTracked(
    _In_ HANDLE PortHandle,
    _In_ ULONG Flags,
    _In_ PCSTR Text,
    _In_opt_ PVOID MessageContext,
    _Out_ PALPC_CONTEXT_ATTR Sent)
{
    ATTRIBUTE_BUFFER Buffer;
    PALPC_MESSAGE_ATTRIBUTES Attributes;
    PALPC_CONTEXT_ATTR Context;
    NTSTATUS Status;

    Attributes = PrepareAttributes(&Buffer, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    Attributes->ValidAttributes = ALPC_MESSAGE_CONTEXT_ATTRIBUTE;
    Context = GetAttribute(Attributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    Context->MessageContext = MessageContext;
    Status = SendText(PortHandle, Flags, Text, Attributes);
    *Sent = *Context;
    return Status;
}

static
NTSTATUS
CancelById(
    _In_ HANDLE PortHandle,
    _In_ ULONG Flags,
    _In_ ULONG MessageId,
    _In_ ULONG CallbackId,
    _In_opt_ PVOID MessageContext)
{
    ALPC_CONTEXT_ATTR Context;

    RtlZeroMemory(&Context, sizeof(Context));
    Context.MessageContext = MessageContext;
    Context.MessageId = MessageId;
    Context.CallbackId = CallbackId;
    return pfnCancelMessage(PortHandle, Flags, &Context);
}

static
NTSTATUS
QueryDirectStatus(
    _In_ HANDLE PortHandle,
    _In_ PPORT_MESSAGE Header)
{
    return pfnQueryInformationMessage(PortHandle, Header, AlpcMessageDirectStatusInformation, NULL, 0, NULL);
}

static
VOID
TestCancel(
    _In_ HANDLE Client,
    _In_ HANDLE ServerPort,
    _In_ HANDLE ServerComm)
{
    ALPC_CONTEXT_ATTR Sent;
    TEST_MESSAGE Request, Message;
    NTSTATUS Status;

    Status = CancelById(Client, 0x10, 1, 0, NULL);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = CancelById(Client, 0, 0, 0, NULL);
    ok_ntstatus(Status, STATUS_MESSAGE_NOT_FOUND);
    Status = pfnCancelMessage(Client, 0, (PALPC_CONTEXT_ATTR)((ULONG_PTR)&Sent + 1));
    ok_ntstatus(Status, STATUS_DATATYPE_MISALIGNMENT);

    /* Sender side while still queued: the receiver sees LPC_CANCELED, the sender gets a notice */
    Status = SendTracked(Client, 0, "c1", NULL, &Sent);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = CancelById(Client, TEST_CANCEL_NOTIFY_SENDER, Sent.MessageId, Sent.CallbackId, NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = CancelById(Client, 0, Sent.MessageId, Sent.CallbackId, NULL);
    ok_ntstatus(Status, STATUS_REQUEST_CANCELED);

    Status = ReceiveMessage(ServerPort, &Message, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_uint(Message.Header.u2.s2.Type & 0xFF, LPC_CANCELED);
    ok_eq_uint(Message.Header.u1.s1.DataLength, 0);
    ok_eq_ulong(Message.Header.MessageId, Sent.MessageId);

    Status = ReceiveMessage(Client, &Message, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_uint(Message.Header.u2.s2.Type & 0xFF, LPC_CANCELED);
    ok_eq_uint(Message.Header.u1.s1.TotalLength, sizeof(PORT_MESSAGE));
    ok_eq_ulong(Message.Header.MessageId, Sent.MessageId);

    /* Sender side after the receiver took it: TRY only reports */
    Status = SendTracked(Client, 0, "c2", NULL, &Sent);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = ReceiveMessage(ServerPort, &Request, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = CancelById(Client, TEST_CANCEL_TRY, Sent.MessageId, Sent.CallbackId, NULL);
    ok_ntstatus(Status, STATUS_MESSAGE_RETRIEVED);
    Status = SendOnMessage(ServerComm, ALPC_MSGFLG_RELEASE_MESSAGE, &Request, "r2", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = ReceiveMessage(Client, &Message, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_uint(Message.Header.u2.s2.Type & 0xFF, LPC_REPLY);

    /* Without TRY it is canceled anyway and the late reply fails */
    Status = SendTracked(Client, 0, "c3", NULL, &Sent);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = ReceiveMessage(ServerPort, &Request, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = CancelById(Client, 0, Sent.MessageId, Sent.CallbackId, NULL);
    ok_ntstatus(Status, STATUS_MESSAGE_RETRIEVED);
    Status = SendOnMessage(ServerComm, ALPC_MSGFLG_RELEASE_MESSAGE, &Request, "r3", NULL);
    ok_ntstatus(Status, STATUS_REQUEST_CANCELED);
    Status = ReceiveMessage(Client, &Message, 200);
    ok_ntstatus(Status, STATUS_TIMEOUT);

    /* Receiver side: the sender is told */
    Status = SendTracked(Client, 0, "c4", NULL, &Sent);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = ReceiveMessage(ServerPort, &Request, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = CancelById(ServerPort, 0, Request.Header.MessageId, Request.Header.CallbackId, NULL);
    ok_ntstatus(Status, STATUS_PENDING);
    Status = CancelById(ServerPort, 0, Request.Header.MessageId, Request.Header.CallbackId, NULL);
    ok_ntstatus(Status, STATUS_REQUEST_CANCELED);
    Status = QueryDirectStatus(ServerPort, &Request.Header);
    ok_ntstatus(Status, STATUS_REQUEST_CANCELED);
    Status = ReceiveMessage(Client, &Message, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_uint(Message.Header.u2.s2.Type & 0xFF, LPC_CANCELED);
    ok_eq_ulong(Message.Header.MessageId, Sent.MessageId);
    Status = SendOnMessage(ServerComm, ALPC_MSGFLG_RELEASE_MESSAGE, &Request, "r4", NULL);
    ok_ntstatus(Status, STATUS_REQUEST_CANCELED);

    /* Receiver side TRY leaves a message nobody took yet alone */
    Status = SendTracked(Client, 0, "c5", NULL, &Sent);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = CancelById(ServerPort, TEST_CANCEL_TRY, Sent.MessageId, Sent.CallbackId, NULL);
    ok_ntstatus(Status, STATUS_PENDING);
    Status = ReceiveMessage(ServerPort, &Request, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_uint(Request.Header.u2.s2.Type & 0xFF, LPC_REQUEST);
    ok_eq_str((PCSTR)Request.Data, "c5");
    Status = SendOnMessage(ServerComm, ALPC_MSGFLG_RELEASE_MESSAGE, &Request, "r5", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = ReceiveMessage(Client, &Message, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);

    /* The context check compares the caller's side of the message context */
    Status = SendTracked(Client, 0, "c6", (PVOID)(ULONG_PTR)0x77, &Sent);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = CancelById(Client, TEST_CANCEL_CHECK_CONTEXT, Sent.MessageId, Sent.CallbackId, (PVOID)(ULONG_PTR)0x78);
    ok_ntstatus(Status, STATUS_CONTEXT_MISMATCH);
    Status = CancelById(Client, TEST_CANCEL_CHECK_CONTEXT, Sent.MessageId, Sent.CallbackId, (PVOID)(ULONG_PTR)0x77);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = ReceiveMessage(ServerPort, &Message, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_uint(Message.Header.u2.s2.Type & 0xFF, LPC_CANCELED);
    Status = ReceiveMessage(Client, &Message, 200);
    ok_ntstatus(Status, STATUS_TIMEOUT);
}

typedef struct _SYNC_SENDER
{
    HANDLE Port;
    NTSTATUS Status;
    TEST_MESSAGE Reply;
} SYNC_SENDER, *PSYNC_SENDER;

static
DWORD
WINAPI
SyncSenderThread(
    _In_ PVOID Parameter)
{
    PSYNC_SENDER Sender = Parameter;
    LARGE_INTEGER Timeout;
    TEST_MESSAGE Message;
    SIZE_T Length = sizeof(Sender->Reply);

    Timeout.QuadPart = -50000000LL;
    InitTestMessage(&Message, "sync", 5);
    Sender->Status = pfnSendWaitReceivePort(Sender->Port,
                                            ALPC_MSGFLG_SYNC_REQUEST,
                                            &Message.Header,
                                            NULL,
                                            &Sender->Reply.Header,
                                            &Length,
                                            NULL,
                                            &Timeout);
    return 0;
}

static
VOID
TestOpenSender(
    _In_ HANDLE Client,
    _In_ HANDLE ServerPort,
    _In_ HANDLE ServerComm)
{
    OBJECT_ATTRIBUTES ObjectAttributes, Named;
    PROCESS_BASIC_INFORMATION ProcessInfo;
    THREAD_BASIC_INFORMATION ThreadInfo;
    TEST_MESSAGE Request, Wrong, Message;
    SYNC_SENDER Sender;
    HANDLE Thread, Opened;
    DWORD ThreadId;
    NTSTATUS Status;

    InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, NULL);
    InitializeObjectAttributes(&Named, &PortName, 0, NULL, NULL);

    RtlZeroMemory(&Sender, sizeof(Sender));
    Sender.Port = Client;
    Thread = CreateThread(NULL, 0, SyncSenderThread, &Sender, 0, &ThreadId);
    ok(Thread != NULL, "CreateThread failed\n");
    if (!Thread)
        return;

    Status = ReceiveMessage(ServerPort, &Request, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);

    /* A synchronous sender is still waiting, so both its thread and process can be opened */
    Opened = NULL;
    Status = pfnOpenSenderThread(&Opened, ServerPort, &Request.Header, 0, THREAD_QUERY_INFORMATION, &ObjectAttributes);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Status = NtQueryInformationThread(Opened, ThreadBasicInformation, &ThreadInfo, sizeof(ThreadInfo), NULL);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok(ThreadInfo.ClientId.UniqueThread == ULongToHandle(ThreadId), "Thread %p\n", ThreadInfo.ClientId.UniqueThread);
        NtClose(Opened);
    }

    Opened = NULL;
    Status = pfnOpenSenderProcess(&Opened, ServerPort, &Request.Header, 0, PROCESS_QUERY_INFORMATION, &ObjectAttributes);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        Status = NtQueryInformationProcess(Opened, ProcessBasicInformation, &ProcessInfo, sizeof(ProcessInfo), NULL);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok_eq_ulong((ULONG)ProcessInfo.UniqueProcessId, GetCurrentProcessId());
        NtClose(Opened);
    }

    /* The header must name the thread that is waiting */
    Wrong = Request;
    Wrong.Header.ClientId.UniqueThread = (HANDLE)((ULONG_PTR)Wrong.Header.ClientId.UniqueThread + 4);
    Status = pfnOpenSenderProcess(&Opened, ServerPort, &Wrong.Header, 0, PROCESS_QUERY_INFORMATION, &ObjectAttributes);
    ok_ntstatus(Status, STATUS_INVALID_CID);
    Status = pfnOpenSenderThread(&Opened, ServerPort, &Wrong.Header, 0, THREAD_QUERY_INFORMATION, &ObjectAttributes);
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);

    Status = pfnOpenSenderProcess(&Opened, ServerPort, &Request.Header, 0, PROCESS_QUERY_INFORMATION, &Named);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER_MIX);

    Status = SendOnMessage(ServerComm, ALPC_MSGFLG_RELEASE_MESSAGE, &Request, "sync reply", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok(WaitForSingleObject(Thread, 5000) == WAIT_OBJECT_0, "Sender did not finish\n");
    CloseHandle(Thread);
    ok_ntstatus(Sender.Status, STATUS_SUCCESS);
    ok_eq_str((PCSTR)Sender.Reply.Data, "sync reply");

    /* An async sender has no waiting thread; its port names the process */
    Status = SendText(Client, 0, "async", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = ReceiveMessage(ServerPort, &Request, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);

    Status = pfnOpenSenderThread(&Opened, ServerPort, &Request.Header, 0, THREAD_QUERY_INFORMATION, &ObjectAttributes);
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);

    Opened = NULL;
    Status = pfnOpenSenderProcess(&Opened, ServerPort, &Request.Header, 0, PROCESS_QUERY_INFORMATION, &ObjectAttributes);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
        NtClose(Opened);

    Wrong = Request;
    Wrong.Header.ClientId.UniqueProcess = (HANDLE)((ULONG_PTR)Wrong.Header.ClientId.UniqueProcess + 4);
    Status = pfnOpenSenderProcess(&Opened, ServerPort, &Wrong.Header, 0, PROCESS_QUERY_INFORMATION, &ObjectAttributes);
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);

    Status = SendOnMessage(ServerComm, ALPC_MSGFLG_RELEASE_MESSAGE, &Request, "done", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = ReceiveMessage(Client, &Message, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
}

static
VOID
TestQueryMessage(
    _In_ HANDLE Client,
    _In_ HANDLE ServerPort,
    _In_ HANDLE ServerComm)
{
    SECURITY_QUALITY_OF_SERVICE Qos;
    ATTRIBUTE_BUFFER SendBuffer, ReceiveBuffer;
    PALPC_MESSAGE_ATTRIBUTES Attributes, Received;
    PALPC_SECURITY_ATTR Security;
    PALPC_TOKEN_ATTR TokenAttribute;
    ALPC_SECURITY_ATTR Create;
    TEST_MESSAGE Request, Zero, Message;
    ULONG Buffer[32], UserBuffer[32];
    PTOKEN_USER User = (PTOKEN_USER)UserBuffer;
    HANDLE Token;
    ULONG ReturnLength;
    NTSTATUS Status;

    /* A plain async request: no token can be named for it from the connection port */
    Status = SendText(Client, 0, "q1", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = ReceiveMessage(ServerPort, &Request, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);

    Zero = Request;
    Zero.Header.MessageId = 0;
    Status = QueryDirectStatus(ServerPort, &Zero.Header);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = pfnQueryInformationMessage(ServerPort,
                                        (PPORT_MESSAGE)((ULONG_PTR)&Request.Header + 1),
                                        AlpcMessageDirectStatusInformation,
                                        NULL,
                                        0,
                                        NULL);
    ok_ntstatus(Status, STATUS_DATATYPE_MISALIGNMENT);

    Status = QueryDirectStatus(ServerPort, &Request.Header);
    ok_ntstatus(Status, STATUS_PENDING);
    Status = pfnQueryInformationMessage(ServerPort,
                                        &Request.Header,
                                        AlpcMessageDirectStatusInformation,
                                        Buffer,
                                        sizeof(Buffer),
                                        NULL);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = pfnQueryInformationMessage(ServerPort, &Request.Header, MaxAlpcMessageInfoClass, NULL, 0, NULL);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    ReturnLength = 0;
    Status = pfnQueryInformationMessage(ServerPort,
                                        &Request.Header,
                                        AlpcMessageTokenModifiedIdInformation,
                                        Buffer,
                                        sizeof(ULONG),
                                        &ReturnLength);
    ok_ntstatus(Status, STATUS_BUFFER_TOO_SMALL);
    ok_eq_ulong(ReturnLength, (ULONG)sizeof(LUID));

    RtlZeroMemory(Buffer, sizeof(Buffer));
    Status = pfnQueryInformationMessage(ServerPort,
                                        &Request.Header,
                                        AlpcMessageHandleInformation,
                                        Buffer,
                                        sizeof(ALPC_MESSAGE_HANDLE_INFORMATION),
                                        NULL);
    ok_ntstatus(Status, STATUS_INVALID_HANDLE);

    Status = SendOnMessage(ServerComm, ALPC_MSGFLG_RELEASE_MESSAGE, &Request, "q1", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = ReceiveMessage(Client, &Message, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = QueryDirectStatus(ServerPort, &Request.Header);
    ok_ntstatus(Status, STATUS_INVALID_MESSAGE);

    /* A message with a security context names its sender */
    RtlZeroMemory(&Qos, sizeof(Qos));
    Qos.Length = sizeof(Qos);
    Qos.ImpersonationLevel = SecurityImpersonation;
    Qos.ContextTrackingMode = SECURITY_STATIC_TRACKING;
    RtlZeroMemory(&Create, sizeof(Create));
    Create.QoS = &Qos;
    Status = pfnCreateSecurityContext(Client, 0, &Create);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    Attributes = PrepareAttributes(&SendBuffer, ALPC_MESSAGE_SECURITY_ATTRIBUTE);
    Attributes->ValidAttributes = ALPC_MESSAGE_SECURITY_ATTRIBUTE;
    Security = GetAttribute(Attributes, ALPC_MESSAGE_SECURITY_ATTRIBUTE);
    Security->ContextHandle = Create.ContextHandle;
    Status = SendText(Client, 0, "q2", Attributes);
    ok_ntstatus(Status, STATUS_SUCCESS);

    Received = PrepareAttributes(&ReceiveBuffer, ALPC_MESSAGE_TOKEN_ATTRIBUTE);
    Status = ReceiveWithAttributes(ServerPort, &Request, Received, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    TokenAttribute = GetAttribute(Received, ALPC_MESSAGE_TOKEN_ATTRIBUTE);

    Status = NtOpenProcessToken(NtCurrentProcess(), TOKEN_QUERY, &Token);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = NtQueryInformationToken(Token, TokenUser, UserBuffer, sizeof(UserBuffer), &ReturnLength);
    ok_ntstatus(Status, STATUS_SUCCESS);
    NtClose(Token);

    ReturnLength = 0;
    Status = pfnQueryInformationMessage(ServerPort, &Request.Header, AlpcMessageSidInformation, Buffer, 4, &ReturnLength);
    ok_ntstatus(Status, STATUS_BUFFER_TOO_SMALL);
    ok_eq_ulong(ReturnLength, RtlLengthSid(User->User.Sid));

    RtlZeroMemory(Buffer, sizeof(Buffer));
    Status = pfnQueryInformationMessage(ServerPort,
                                        &Request.Header,
                                        AlpcMessageSidInformation,
                                        Buffer,
                                        sizeof(Buffer),
                                        &ReturnLength);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_ulong(ReturnLength, RtlLengthSid(User->User.Sid));
    ok(RtlEqualSid(Buffer, User->User.Sid), "Sender SID differs\n");

    RtlZeroMemory(Buffer, sizeof(Buffer));
    Status = pfnQueryInformationMessage(ServerPort,
                                        &Request.Header,
                                        AlpcMessageTokenModifiedIdInformation,
                                        Buffer,
                                        sizeof(LUID),
                                        &ReturnLength);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_ulong(ReturnLength, (ULONG)sizeof(LUID));
    ok(*(PULONGLONG)Buffer == TokenAttribute->ModifiedId, "Modified id differs\n");

    Status = SendOnMessage(ServerComm, ALPC_MSGFLG_RELEASE_MESSAGE, &Request, "q2", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = ReceiveMessage(Client, &Message, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);

    pfnDeleteSecurityContext(Client, 0, Create.ContextHandle);
}

static
VOID
TestQueryHandles(
    _In_ HANDLE ServerPort)
{
    ALPC_PORT_ATTRIBUTES Accept;
    ATTRIBUTE_BUFFER SendBuffer, ReceiveBuffer;
    PALPC_MESSAGE_ATTRIBUTES Attributes, Received;
    ALPC_MESSAGE_HANDLE_INFORMATION Info;
    PALPC_HANDLE_ATTR Handle;
    TEST_MESSAGE Request, Message;
    HANDLE Client, ServerComm, Event;
    ULONG ReturnLength;
    NTSTATUS Status;

    RtlZeroMemory(&Accept, sizeof(Accept));
    Accept.Flags = ALPC_PORFLG_ALLOW_DUP_OBJECT | ALPC_PORFLG_ALLOW_MULTIHANDLE_ATTRIBUTE;
    Accept.DupObjectTypes = TEST_OBJECT_EVENT;
    Accept.MaxMessageLength = sizeof(TEST_MESSAGE);
    Accept.SecurityQos.Length = sizeof(Accept.SecurityQos);
    Accept.SecurityQos.ImpersonationLevel = SecurityImpersonation;
    Accept.SecurityQos.ContextTrackingMode = SECURITY_DYNAMIC_TRACKING;
    if (!OpenConnectionWith(ServerPort, &Accept, &Client, &ServerComm))
    {
        skip("Connection failed\n");
        return;
    }

    Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    ok(Event != NULL, "CreateEvent failed\n");

    Attributes = PrepareAttributes(&SendBuffer, ALPC_MESSAGE_HANDLE_ATTRIBUTE);
    Attributes->ValidAttributes = ALPC_MESSAGE_HANDLE_ATTRIBUTE;
    Handle = GetAttribute(Attributes, ALPC_MESSAGE_HANDLE_ATTRIBUTE);
    Handle->Handle = Event;
    Handle->DesiredAccess = EVENT_MODIFY_STATE | SYNCHRONIZE;
    Status = SendText(Client, 0, "handles", Attributes);
    ok_ntstatus(Status, STATUS_SUCCESS);

    /* A multihandle port only learns how many handles there are */
    Received = PrepareAttributes(&ReceiveBuffer, ALPC_MESSAGE_HANDLE_ATTRIBUTE);
    Status = ReceiveWithAttributes(ServerPort, &Request, Received, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_hex(Received->ValidAttributes, ALPC_MESSAGE_HANDLE_ATTRIBUTE);
    Handle = GetAttribute(Received, ALPC_MESSAGE_HANDLE_ATTRIBUTE);
    ok_eq_hex(Handle->Flags, TEST_HANDLE_INDIRECT);
    ok_eq_ulong(Handle->ObjectType, 1UL);

    /* Each query duplicates the handle again; it stays on the message */
    RtlZeroMemory(&Info, sizeof(Info));
    ReturnLength = 0;
    Status = pfnQueryInformationMessage(ServerComm, &Request.Header, AlpcMessageHandleInformation, &Info, sizeof(Info), &ReturnLength);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_ulong(ReturnLength, (ULONG)sizeof(Info));
    ok_eq_ulong(Info.Index, 0UL);
    ok_eq_ulong(Info.ObjectType, TEST_OBJECT_EVENT);
    ok_eq_hex(Info.GrantedAccess, EVENT_MODIFY_STATE | SYNCHRONIZE);
    ok(Info.Handle != 0, "No handle\n");
    if (Info.Handle)
    {
        ok(SetEvent(ULongToHandle(Info.Handle)), "SetEvent failed\n");
        ok_eq_ulong(WaitForSingleObject(Event, 0), WAIT_OBJECT_0);
        CloseHandle(ULongToHandle(Info.Handle));
    }

    RtlZeroMemory(&Info, sizeof(Info));
    Status = pfnQueryInformationMessage(ServerComm, &Request.Header, AlpcMessageHandleInformation, &Info, sizeof(Info), NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
        CloseHandle(ULongToHandle(Info.Handle));

    Info.Index = 1;
    Status = pfnQueryInformationMessage(ServerComm, &Request.Header, AlpcMessageHandleInformation, &Info, sizeof(Info), NULL);
    ok_ntstatus(Status, STATUS_INVALID_HANDLE);

    Info.Index = 0;
    Status = pfnQueryInformationMessage(ServerComm, &Request.Header, AlpcMessageHandleInformation, &Info, sizeof(Info) - 4, NULL);
    ok_ntstatus(Status, STATUS_INFO_LENGTH_MISMATCH);

    /* The connection port takes no object types */
    Status = pfnQueryInformationMessage(ServerPort, &Request.Header, AlpcMessageHandleInformation, &Info, sizeof(Info), NULL);
    ok_ntstatus(Status, STATUS_OBJECT_TYPE_MISMATCH);

    Status = SendOnMessage(ServerComm, ALPC_MSGFLG_RELEASE_MESSAGE, &Request, "done", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = ReceiveMessage(Client, &Message, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);

    NtClose(Client);
    NtClose(ServerComm);
    ReceiveMessage(ServerPort, &Message, 200);
    if (Event)
        CloseHandle(Event);
}

static
VOID
TestReserves(
    _In_ HANDLE Client,
    _In_ HANDLE ServerPort,
    _In_ HANDLE ServerComm)
{
    TEST_MESSAGE Message, Request;
    ALPC_HANDLE Reserve = NULL;
    ULONG Id;
    NTSTATUS Status;

    Status = pfnCreateResourceReserve(Client, 1, sizeof(TEST_MESSAGE), &Reserve);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = pfnCreateResourceReserve(Client, 0, sizeof(PORT_MESSAGE) - 1, &Reserve);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = pfnCreateResourceReserve(Client, 0, 0x10000, &Reserve);
    ok_ntstatus(Status, STATUS_BUFFER_OVERFLOW);

    Status = pfnCreateResourceReserve(Client, 0, sizeof(TEST_MESSAGE), &Reserve);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    Id = (ULONG)(ULONG_PTR)Reserve;
    ok(Id & TEST_RESERVE_ID, "Reserve id %lx\n", Id);

    /* A reserve id sends its parked message under the message's own id */
    InitTestMessage(&Message, "reserved", 9);
    Message.Header.MessageId = Id;
    Status = pfnSendWaitReceivePort(Client, 0, &Message.Header, NULL, NULL, NULL, NULL, NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = pfnSendWaitReceivePort(Client, 0, &Message.Header, NULL, NULL, NULL, NULL, NULL);
    ok_ntstatus(Status, STATUS_RESOURCE_IN_USE);

    Status = ReceiveMessage(ServerPort, &Request, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_uint(Request.Header.u2.s2.Type & 0xFF, LPC_REQUEST);
    ok(!(Request.Header.MessageId & TEST_RESERVE_ID), "Message id %lx\n", Request.Header.MessageId);
    ok_eq_str((PCSTR)Request.Data, "reserved");

    Status = pfnImpersonateClientOfPort(ServerComm, &Message.Header, NULL);
    ok_ntstatus(Status, STATUS_RESOURCE_IN_USE);

    Status = SendOnMessage(ServerComm, ALPC_MSGFLG_RELEASE_MESSAGE, &Request, "back", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = ReceiveMessage(Client, &Message, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_uint(Message.Header.u2.s2.Type & 0xFF, LPC_REPLY);
    ok_eq_ulong(Message.Header.MessageId, Request.Header.MessageId);

    /* Free again once the reply was taken */
    InitTestMessage(&Message, "again", 6);
    Message.Header.MessageId = Id;
    Status = pfnSendWaitReceivePort(Client, ALPC_MSGFLG_RELEASE_MESSAGE, &Message.Header, NULL, NULL, NULL, NULL, NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = ReceiveMessage(ServerPort, &Request, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_uint(Request.Header.u2.s2.Type & 0xFF, LPC_DATAGRAM);
    ok_eq_str((PCSTR)Request.Data, "again");

    /* An idle reserve has nothing to impersonate */
    Message.Header.MessageId = Id;
    Status = pfnImpersonateClientOfPort(ServerComm, &Message.Header, NULL);
    ok_ntstatus(Status, STATUS_ACCESS_DENIED);

    Message.Header.MessageId = TEST_RESERVE_ID | 0x1234;
    Status = pfnSendWaitReceivePort(Client, 0, &Message.Header, NULL, NULL, NULL, NULL, NULL);
    ok_ntstatus(Status, STATUS_OBJECTID_NOT_FOUND);

    Status = pfnDeleteResourceReserve(Client, 1, Reserve);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = pfnDeleteResourceReserve(Client, 0, (ALPC_HANDLE)(ULONG_PTR)(Id & ~TEST_RESERVE_ID));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = pfnDeleteResourceReserve(Client, 0, Reserve);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = pfnDeleteResourceReserve(Client, 0, Reserve);
    ok_ntstatus(Status, STATUS_INVALID_HANDLE);

    Message.Header.MessageId = Id;
    Status = pfnSendWaitReceivePort(Client, 0, &Message.Header, NULL, NULL, NULL, NULL, NULL);
    ok_ntstatus(Status, STATUS_OBJECTID_NOT_FOUND);
}

static
VOID
TestShortReceive(
    _In_ HANDLE Client,
    _In_ HANDLE ServerPort)
{
    ATTRIBUTE_BUFFER Buffer;
    PALPC_MESSAGE_ATTRIBUTES Received;
    PALPC_CONTEXT_ATTR Context;
    ALPC_CONTEXT_ATTR Sent;
    TEST_MESSAGE Message;
    SIZE_T Length = sizeof(PORT_MESSAGE);
    LARGE_INTEGER Timeout;
    NTSTATUS Status;

    Status = SendTracked(Client, ALPC_MSGFLG_RELEASE_MESSAGE, "too long for a header", NULL, &Sent);
    ok_ntstatus(Status, STATUS_SUCCESS);

    /* The caller learns the size and which message it was; the message stays queued */
    Received = PrepareAttributes(&Buffer, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    Timeout.QuadPart = -20000000LL;
    Status = pfnSendWaitReceivePort(ServerPort, 0, NULL, NULL, &Message.Header, &Length, Received, &Timeout);
    ok_ntstatus(Status, STATUS_BUFFER_TOO_SMALL);
    ok_eq_size(Length, sizeof(PORT_MESSAGE) + sizeof("too long for a header"));
    Context = GetAttribute(Received, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    ok_eq_ulong(Context->MessageId, Sent.MessageId);

    Status = ReceiveMessage(ServerPort, &Message, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_str((PCSTR)Message.Data, "too long for a header");
}

static
VOID
TestSetInformation(
    _In_ HANDLE ServerPort)
{
    ALPC_PORT_ATTRIBUTES Attributes;
    ALPC_PORT_ASSOCIATE_COMPLETION_PORT Associate;
    ALPC_PORT_CALLBACK_INFORMATION Callback;
    ALPC_PORT_COMPLETION_LIST_INFORMATION List;
    ULONG Big[0x50 / sizeof(ULONG)];
    ULONGLONG Zone[2];
    TEST_MESSAGE Message;
    HANDLE Client, ServerComm, Completion;
    LPOVERLAPPED Overlapped;
    ULONG_PTR Key;
    DWORD Bytes;
    NTSTATUS Status;

    RtlZeroMemory(&Attributes, sizeof(Attributes));
    RtlZeroMemory(Big, sizeof(Big));

    Status = pfnSetInformation(NULL, AlpcPortInformation, &Attributes, sizeof(Attributes));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = pfnSetInformation(ServerPort, AlpcPortInformation, NULL, sizeof(Attributes));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = pfnSetInformation(ServerPort, AlpcPortInformation, Big, sizeof(Big));
    ok_ntstatus(Status, STATUS_INFO_LENGTH_MISMATCH);
    Status = pfnSetInformation(ServerPort, AlpcPortInformation, &Attributes, sizeof(Attributes) - 8);
    ok_ntstatus(Status, STATUS_INFO_LENGTH_MISMATCH);
    Attributes.Flags = 0x1;
    Status = pfnSetInformation(ServerPort, AlpcPortInformation, &Attributes, sizeof(Attributes));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Attributes.Flags = ALPC_PORFLG_ALLOW_LPC_REQUESTS;
    Status = pfnSetInformation(ServerPort, AlpcPortInformation, &Attributes, sizeof(Attributes));
    ok_ntstatus(Status, STATUS_SUCCESS);

    /* Classes that only Query knows */
    Status = pfnSetInformation(ServerPort, AlpcBasicInformation, Big, sizeof(ALPC_BASIC_INFORMATION));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = pfnSetInformation(ServerPort, AlpcServerInformation, Big, sizeof(ALPC_SERVER_INFORMATION));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    /* Message zones are gone */
    Status = pfnSetInformation(ServerPort, AlpcMessageZoneInformation, Zone, sizeof(Zone));
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = pfnSetInformation(ServerPort, AlpcMessageZoneInformation, Zone, sizeof(ULONG));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    /* Callback registration is for kernel callers only */
    RtlZeroMemory(&Callback, sizeof(Callback));
    Status = pfnSetInformation(ServerPort, AlpcRegisterCallbackInformation, &Callback, sizeof(Callback));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    /* Completion lists */
    Status = pfnSetInformation(ServerPort, AlpcUnregisterCompletionListInformation, NULL, 0);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = pfnSetInformation(ServerPort, AlpcUnregisterCompletionListInformation, Big, 4);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = pfnSetInformation(ServerPort, AlpcCompletionListRundownInformation, NULL, 0);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Big[0] = 1;
    Status = pfnSetInformation(ServerPort, AlpcAdjustCompletionListConcurrencyCountInformation, Big, sizeof(ULONG));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    RtlZeroMemory(&List, sizeof(List));
    List.Buffer = Big;
    List.Size = 0x4000;
    List.ConcurrencyCount = 1;
    Status = pfnSetInformation(ServerPort, AlpcRegisterCompletionListInformation, &List, sizeof(List));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = pfnSetInformation(ServerPort, AlpcRegisterCompletionListInformation, &List, sizeof(List) + 4);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    /* I/O completion port association on a client port */
    if (!OpenConnection(ServerPort, &Client, &ServerComm))
    {
        skip("Connection failed\n");
        return;
    }

    Completion = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 1);
    ok(Completion != NULL, "CreateIoCompletionPort failed\n");

    RtlZeroMemory(&Associate, sizeof(Associate));
    Associate.CompletionKey = (PVOID)(ULONG_PTR)0x1234;
    Status = pfnSetInformation(Client, AlpcAssociateCompletionPortInformation, &Associate, sizeof(Associate));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Associate.CompletionPort = Completion;
    Status = pfnSetInformation(Client, AlpcAssociateCompletionPortInformation, &Associate, sizeof(Associate) - 4);
    ok_ntstatus(Status, STATUS_INFO_LENGTH_MISMATCH);
    Status = pfnSetInformation(Client, AlpcAssociateCompletionPortInformation, &Associate, sizeof(Associate));
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = pfnSetInformation(Client, AlpcAssociateCompletionPortInformation, &Associate, sizeof(Associate));
    ok_ntstatus(Status, STATUS_PORT_ALREADY_SET);

    /* With nothing queued a completion port user is sent to the completion port */
    Status = ReceiveMessage(Client, &Message, 200);
    ok_ntstatus(Status, STATUS_UNSUCCESSFUL);

    Status = SendText(ServerComm, ALPC_MSGFLG_RELEASE_MESSAGE, "packet", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Key = 0;
    Overlapped = (LPOVERLAPPED)(ULONG_PTR)1;
    ok(GetQueuedCompletionStatus(Completion, &Bytes, &Key, &Overlapped, 2000), "No completion packet\n");
    ok_eq_size(Key, (ULONG_PTR)0x1234);
    ok(Overlapped == NULL, "Overlapped %p\n", Overlapped);
    Status = ReceiveMessage(Client, &Message, 200);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_str((PCSTR)Message.Data, "packet");

    NtClose(Client);
    NtClose(ServerComm);
    ReceiveMessage(ServerPort, &Message, 200);
    if (Completion)
        CloseHandle(Completion);
}

static
VOID
TestStage3(
    _In_ HANDLE ServerPort)
{
    TEST_MESSAGE Message;
    HANDLE Client, ServerComm;

    if (!pfnCancelMessage || !pfnCreateResourceReserve || !pfnDeleteResourceReserve ||
        !pfnOpenSenderProcess || !pfnOpenSenderThread || !pfnQueryInformationMessage ||
        !pfnSetInformation || !pfnInitializeMessageAttribute || !pfnGetMessageAttribute ||
        !pfnCreateSecurityContext || !pfnDeleteSecurityContext || !pfnImpersonateClientOfPort)
    {
        skip("ALPC message calls are not available\n");
        return;
    }

    if (!OpenConnection(ServerPort, &Client, &ServerComm))
    {
        skip("Connection failed\n");
        return;
    }

    TestCancel(Client, ServerPort, ServerComm);
    TestOpenSender(Client, ServerPort, ServerComm);
    TestQueryMessage(Client, ServerPort, ServerComm);
    TestReserves(Client, ServerPort, ServerComm);
    TestShortReceive(Client, ServerPort);

    NtClose(Client);
    NtClose(ServerComm);
    ReceiveMessage(ServerPort, &Message, 200);

    TestQueryHandles(ServerPort);
    TestSetInformation(ServerPort);
}

static
VOID
TestAttributes(
    _In_ HANDLE ServerPort)
{
    TEST_MESSAGE Message;
    HANDLE Client, ServerComm;

    if (!pfnCreatePortSection || !pfnDeletePortSection || !pfnCreateSectionView ||
        !pfnDeleteSectionView || !pfnCreateSecurityContext || !pfnDeleteSecurityContext ||
        !pfnRevokeSecurityContext || !pfnImpersonateClientOfPort ||
        !pfnInitializeMessageAttribute || !pfnGetMessageAttribute)
    {
        skip("ALPC attribute calls are not available\n");
        return;
    }

    if (!OpenConnection(ServerPort, &Client, &ServerComm))
    {
        skip("Connection failed\n");
        return;
    }

    TestAttributeErrors(Client);
    TestContextAttribute(Client, ServerPort, ServerComm);
    TestSecurityContexts(Client, ServerPort, ServerComm);
    TestSections(Client, ServerPort, ServerComm);
    TestExistingMessage(Client, ServerPort, ServerComm);
    TestConnectionPortCallback(Client, ServerPort, ServerComm);
    TestDirectAttribute(Client, ServerPort, ServerComm);
    TestHandleAttribute(ServerPort, Client);

    NtClose(Client);
    NtClose(ServerComm);
    ReceiveMessage(ServerPort, &Message, 200);

    TestConnectAttributes(ServerPort);
}

/**
 * @brief A sender view marked for release is gone as soon as the send returns.
 */
static
VOID
TestDispatchViews(
    _In_ HANDLE Client,
    _In_ HANDLE ServerPort)
{
    ATTRIBUTE_BUFFER SendBuffer, ReceiveBuffer;
    PALPC_MESSAGE_ATTRIBUTES Attributes, Received;
    PALPC_DATA_VIEW_ATTR View;
    ALPC_DATA_VIEW_ATTR Local;
    ALPC_HANDLE Section;
    TEST_MESSAGE Message;
    SIZE_T Actual;
    NTSTATUS Status;

    Status = pfnCreatePortSection(Client, 0, NULL, 0x1000, &Section, &Actual);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    RtlZeroMemory(&Local, sizeof(Local));
    Local.SectionHandle = Section;
    Local.ViewSize = 0x1000;
    Status = pfnCreateSectionView(Client, 0, &Local);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        pfnDeletePortSection(Client, 0, Section);
        return;
    }
    StringCbCopyA(Local.ViewBase, Local.ViewSize, "dispatch");

    Attributes = PrepareAttributes(&SendBuffer, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    Attributes->ValidAttributes = ALPC_MESSAGE_VIEW_ATTRIBUTE;
    View = GetAttribute(Attributes, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    *View = Local;
    View->Flags = TEST_VIEW_AUTO_RELEASE;
    Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE, "early", Attributes);
    ok_ntstatus(Status, STATUS_SUCCESS);

    /* The receiver view was made during the send, so the sender view is already released */
    Status = pfnDeleteSectionView(Client, 0, Local.ViewBase);
    ok_ntstatus(Status, STATUS_INVALID_ADDRESS);

    Received = PrepareAttributes(&ReceiveBuffer, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    Status = ReceiveWithAttributes(ServerPort, &Message, Received, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_hex(Received->ValidAttributes, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    View = GetAttribute(Received, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    ok(View->ViewBase != NULL, "No receiver view\n");
    if (View->ViewBase)
    {
        ok_eq_str((PCSTR)View->ViewBase, "dispatch");
        Status = pfnDeleteSectionView(ServerPort, 0, View->ViewBase);
        ok_ntstatus(Status, STATUS_SUCCESS);
    }

    Status = pfnDeletePortSection(Client, 0, Section);
    ok_ntstatus(Status, STATUS_SUCCESS);
}

static
ULONG
QueryProtection(
    _In_ PVOID Address)
{
    MEMORY_BASIC_INFORMATION Info;
    NTSTATUS Status;

    RtlZeroMemory(&Info, sizeof(Info));
    Status = NtQueryVirtualMemory(NtCurrentProcess(), Address, MemoryBasicInformation, &Info, sizeof(Info), NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    return Info.Protect;
}

/**
 * @brief Sending a secure view makes the sender mapping read only until the receiver view goes.
 */
static
VOID
TestSecureView(
    _In_ HANDLE Client,
    _In_ HANDLE ServerPort)
{
    ATTRIBUTE_BUFFER SendBuffer, ReceiveBuffer;
    PALPC_MESSAGE_ATTRIBUTES Attributes, Received;
    PALPC_DATA_VIEW_ATTR View;
    ALPC_DATA_VIEW_ATTR Local;
    ALPC_HANDLE Section;
    TEST_MESSAGE Message;
    SIZE_T Actual, Size;
    PVOID Base, ServerView = NULL;
    ULONG Old;
    NTSTATUS Status;

    Status = pfnCreatePortSection(Client, TEST_SECTION_SECURE, NULL, 0x1000, &Section, &Actual);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    RtlZeroMemory(&Local, sizeof(Local));
    Local.SectionHandle = Section;
    Local.ViewSize = 0x1000;
    Status = pfnCreateSectionView(Client, 0, &Local);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        pfnDeletePortSection(Client, 0, Section);
        return;
    }
    StringCbCopyA(Local.ViewBase, Local.ViewSize, "locked");
    ok_eq_hex(QueryProtection(Local.ViewBase), PAGE_READWRITE);

    Attributes = PrepareAttributes(&SendBuffer, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    Attributes->ValidAttributes = ALPC_MESSAGE_VIEW_ATTRIBUTE;
    View = GetAttribute(Attributes, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    *View = Local;
    View->Flags = TEST_VIEW_SECURE;
    Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE, "secure", Attributes);
    ok_ntstatus(Status, STATUS_SUCCESS);

    /* Only the receiver may write now */
    ok_eq_hex(QueryProtection(Local.ViewBase), PAGE_READONLY);
    Base = Local.ViewBase;
    Size = 0x1000;
    Status = NtProtectVirtualMemory(NtCurrentProcess(), &Base, &Size, PAGE_READWRITE, &Old);
    ok(!NT_SUCCESS(Status), "Protection change succeeded\n");
    ok_eq_hex(QueryProtection(Local.ViewBase), PAGE_READONLY);

    Received = PrepareAttributes(&ReceiveBuffer, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    Status = ReceiveWithAttributes(ServerPort, &Message, Received, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_hex(Received->ValidAttributes, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    View = GetAttribute(Received, ALPC_MESSAGE_VIEW_ATTRIBUTE);
    ok_eq_hex(View->Flags, TEST_VIEW_SECURE);
    ServerView = View->ViewBase;
    if (ServerView)
    {
        ok_eq_str((PCSTR)ServerView, "locked");
        StringCbCopyA(ServerView, 0x1000, "written");
        ok_eq_str((PCSTR)Local.ViewBase, "written");

        /* Losing the writable view hands writing back to the sender */
        Status = pfnDeleteSectionView(ServerPort, 0, ServerView);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok_eq_hex(QueryProtection(Local.ViewBase), PAGE_READWRITE);
    }

    Status = pfnDeleteSectionView(Client, 0, Local.ViewBase);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = pfnDeletePortSection(Client, 0, Section);
    ok_ntstatus(Status, STATUS_SUCCESS);
}

typedef struct _IDENTIFY_SENDER
{
    HANDLE Port;
    NTSTATUS ImpersonateStatus;
    NTSTATUS Status;
    TEST_MESSAGE Reply;
} IDENTIFY_SENDER, *PIDENTIFY_SENDER;

/**
 * @brief Send a synchronous request while impersonating at identification level.
 */
static
DWORD
WINAPI
IdentifySenderThread(
    _In_ PVOID Parameter)
{
    PIDENTIFY_SENDER Sender = Parameter;
    LARGE_INTEGER Timeout;
    TEST_MESSAGE Message;
    SIZE_T Length = sizeof(Sender->Reply);

    Sender->ImpersonateStatus = RtlImpersonateSelf(SecurityIdentification);
    Timeout.QuadPart = -50000000LL;
    InitTestMessage(&Message, "identify", 9);
    Sender->Status = pfnSendWaitReceivePort(Sender->Port,
                                            ALPC_MSGFLG_SYNC_REQUEST,
                                            &Message.Header,
                                            NULL,
                                            &Sender->Reply.Header,
                                            &Length,
                                            NULL,
                                            &Timeout);
    return 0;
}

/**
 * @brief Flag bit 0 hands out an anonymous token where a plain capture fails.
 */
static
VOID
TestImpersonateExtended(
    _In_ HANDLE Client,
    _In_ HANDLE ServerPort,
    _In_ HANDLE ServerComm)
{
    IDENTIFY_SENDER Sender;
    TEST_MESSAGE Request;
    HANDLE Thread, NoToken;
    NTSTATUS Status;

    RtlZeroMemory(&Sender, sizeof(Sender));
    Sender.Port = Client;
    Thread = CreateThread(NULL, 0, IdentifySenderThread, &Sender, 0, NULL);
    ok(Thread != NULL, "CreateThread failed\n");
    if (!Thread)
        return;

    Status = ReceiveMessage(ServerPort, &Request, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);

    if (NT_SUCCESS(Status))
    {
        Status = pfnImpersonateClientOfPort(ServerPort, &Request.Header, NULL);
        ok_ntstatus(Status, STATUS_BAD_IMPERSONATION_LEVEL);

        Status = pfnImpersonateClientOfPort(ServerPort, &Request.Header, (PVOID)(ULONG_PTR)TEST_IMPERSONATE_EXTENDED);
        ok_ntstatus(Status, STATUS_SUCCESS);
        NoToken = NULL;
        NtSetInformationThread(NtCurrentThread(), ThreadImpersonationToken, &NoToken, sizeof(NoToken));

        Status = SendOnMessage(ServerComm, ALPC_MSGFLG_RELEASE_MESSAGE, &Request, "done", NULL);
        ok_ntstatus(Status, STATUS_SUCCESS);
    }

    WaitForSingleObject(Thread, 10000);
    CloseHandle(Thread);
    ok_ntstatus(Sender.ImpersonateStatus, STATUS_SUCCESS);
    ok_ntstatus(Sender.Status, STATUS_SUCCESS);
}

/**
 * @brief Completion list registration, concurrency, rundown and removal on a connection port.
 */
static
VOID
TestCompletionList(VOID)
{
    ALPC_PORT_COMPLETION_LIST_INFORMATION List;
    ALPC_PORT_ASSOCIATE_COMPLETION_PORT Associate;
    ALPC_PORT_ATTRIBUTES Attributes;
    HANDLE Port, Completion;
    PUCHAR Buffer, Other;
    ULONG Count;
    NTSTATUS Status;

    RtlZeroMemory(&Attributes, sizeof(Attributes));
    Attributes.MaxMessageLength = sizeof(TEST_MESSAGE);
    Status = pfnCreatePort(&Port, NULL, &Attributes);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    Buffer = VirtualAlloc(NULL, 0x4000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    Other = VirtualAlloc(NULL, 0x4000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    ok(Buffer != NULL && Other != NULL, "VirtualAlloc failed\n");
    if (!Buffer || !Other)
    {
        NtClose(Port);
        return;
    }

    RtlZeroMemory(&List, sizeof(List));
    List.Buffer = Buffer;
    List.Size = 0x4000;
    List.ConcurrencyCount = 0;
    Status = pfnSetInformation(Port, AlpcRegisterCompletionListInformation, &List, sizeof(List));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    List.ConcurrencyCount = 1;
    List.AttributeFlags = ALPC_MESSAGE_VIEW_ATTRIBUTE;
    Status = pfnSetInformation(Port, AlpcRegisterCompletionListInformation, &List, sizeof(List));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    List.AttributeFlags = 0;
    List.Size = 0x3000;
    Status = pfnSetInformation(Port, AlpcRegisterCompletionListInformation, &List, sizeof(List));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    List.Size = 0x4000;

    List.AttributeFlags = ALPC_MESSAGE_CONTEXT_ATTRIBUTE;
    Status = pfnSetInformation(Port, AlpcRegisterCompletionListInformation, &List, sizeof(List));
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        goto Done;

    /* Header page, ring entries, bitmap, then data */
    ok_eq_ulonglong(*(PULONGLONG)Buffer, 0xDEADBEEFBAADF00DULL);
    ok_eq_ulonglong(*(PULONGLONG)(Buffer + 0x148), 0xBAADF00DDEADBEEFULL);
    ok_eq_ulong(*(PULONG)(Buffer + 0x08), 0x4000);
    ok_eq_ulong(*(PULONG)(Buffer + 0x0C), 0x1000);
    ok_eq_ulong(*(PULONG)(Buffer + 0x10), 0x1000);
    ok_eq_ulong(*(PULONG)(Buffer + 0x14), 0x2000);
    ok_eq_ulong(*(PULONG)(Buffer + 0x18), 0x1000);
    ok_eq_ulong(*(PULONG)(Buffer + 0x1C), 0x3000);
    ok_eq_ulong(*(PULONG)(Buffer + 0x20), 0x1000);
    ok_eq_hex(*(PULONG)(Buffer + 0x24), ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    ok_eq_ulonglong(*(PULONGLONG)(Buffer + 0x40) & 0xFFFFFFFFFFFFULL, 0xFFFFFFFFFFFFULL);
    ok_eq_ulong(*(PULONG)(Buffer + 0x1000), 0xFFFFFFFF);

    /* The same range cannot hold a second list, another range finds the port taken */
    Status = pfnSetInformation(Port, AlpcRegisterCompletionListInformation, &List, sizeof(List));
    ok_ntstatus(Status, STATUS_CONFLICTING_ADDRESSES);
    List.Buffer = Other;
    Status = pfnSetInformation(Port, AlpcRegisterCompletionListInformation, &List, sizeof(List));
    ok_ntstatus(Status, STATUS_PORT_ALREADY_HAS_COMPLETION_LIST);

    /* A list rules out a completion port that comes later */
    Completion = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 1);
    ok(Completion != NULL, "CreateIoCompletionPort failed\n");
    RtlZeroMemory(&Associate, sizeof(Associate));
    Associate.CompletionPort = Completion;
    Status = pfnSetInformation(Port, AlpcAssociateCompletionPortInformation, &Associate, sizeof(Associate));
    ok_ntstatus(Status, STATUS_NOT_SUPPORTED);
    if (Completion)
        CloseHandle(Completion);

    Count = 0;
    Status = pfnSetInformation(Port, AlpcAdjustCompletionListConcurrencyCountInformation, &Count, sizeof(Count));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Count = 4;
    Status = pfnSetInformation(Port, AlpcAdjustCompletionListConcurrencyCountInformation, &Count, sizeof(Count) + 4);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = pfnSetInformation(Port, AlpcAdjustCompletionListConcurrencyCountInformation, &Count, sizeof(Count));
    ok_ntstatus(Status, STATUS_SUCCESS);

    Status = pfnSetInformation(Port, AlpcCompletionListRundownInformation, &Count, sizeof(Count));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = pfnSetInformation(Port, AlpcCompletionListRundownInformation, NULL, 0);
    ok_ntstatus(Status, STATUS_SUCCESS);

    Status = pfnSetInformation(Port, AlpcUnregisterCompletionListInformation, NULL, 0);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = pfnSetInformation(Port, AlpcAdjustCompletionListConcurrencyCountInformation, &Count, sizeof(Count));
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = pfnSetInformation(Port, AlpcCompletionListRundownInformation, NULL, 0);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    /* The range is free again once the list is gone */
    List.Buffer = Buffer;
    Status = pfnSetInformation(Port, AlpcRegisterCompletionListInformation, &List, sizeof(List));
    ok_ntstatus(Status, STATUS_SUCCESS);

Done:
    NtClose(Port);
    VirtualFree(Buffer, 0, MEM_RELEASE);
    VirtualFree(Other, 0, MEM_RELEASE);
}

static
VOID
TestStage4(
    _In_ HANDLE ServerPort)
{
    TEST_MESSAGE Message;
    HANDLE Client, ServerComm;

    if (!pfnCreatePortSection || !pfnDeletePortSection || !pfnCreateSectionView ||
        !pfnDeleteSectionView || !pfnImpersonateClientOfPort || !pfnSetInformation ||
        !pfnInitializeMessageAttribute || !pfnGetMessageAttribute)
    {
        skip("ALPC calls are not available\n");
        return;
    }

    if (!OpenConnection(ServerPort, &Client, &ServerComm))
    {
        skip("Connection failed\n");
        return;
    }

    TestDispatchViews(Client, ServerPort);
    TestSecureView(Client, ServerPort);
    TestImpersonateExtended(Client, ServerPort, ServerComm);

    NtClose(Client);
    NtClose(ServerComm);
    ReceiveMessage(ServerPort, &Message, 200);

    TestCompletionList();
}

/**
 * @brief Messages sent to a connection port with a list go into the list instead of its queue.
 */
static
VOID
TestCompletionListDispatch(
    _In_ HANDLE ServerPort)
{
    PALPC_MESSAGE_ATTRIBUTES Attributes;
    PPORT_MESSAGE Posted;
    TEST_MESSAGE Message;
    HANDLE Client, ServerComm;
    ULONG MessageId, CallbackId;
    PUCHAR Buffer;
    NTSTATUS Status;

    if (!pfnRegisterCompletionList || !pfnUnregisterCompletionList || !pfnGetMessageFromCompletionList ||
        !pfnFreeCompletionListMessage || !pfnGetOutstandingCount || !pfnGetLastMessageInformation ||
        !pfnRegisterWorkerThread || !pfnUnregisterWorkerThread)
    {
        skip("Completion list helpers are not available\n");
        return;
    }

    if (!OpenConnection(ServerPort, &Client, &ServerComm))
    {
        skip("Connection failed\n");
        return;
    }

    Buffer = VirtualAlloc(NULL, 0x10000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    ok(Buffer != NULL, "VirtualAlloc failed\n");
    if (!Buffer)
        goto Close;

    Status = pfnRegisterCompletionList(ServerPort, Buffer, 0x10000, 1, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        goto Free;

    ok(pfnGetMessageFromCompletionList(Buffer, NULL) == NULL, "Empty list returned a message\n");

    /* A datagram lands in the list and the receiver is told to look there */
    Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE, "one", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = ReceiveMessage(ServerPort, &Message, 100);
    ok_ntstatus(Status, STATUS_ALPC_CHECK_COMPLETION_LIST);
    ok_eq_ulong(pfnGetOutstandingCount(Buffer), 1);

    Attributes = NULL;
    Posted = pfnGetMessageFromCompletionList(Buffer, &Attributes);
    ok(Posted != NULL, "No message in the list\n");
    if (Posted)
    {
        ok_eq_uint(Posted->u1.s1.DataLength, 4);
        ok_eq_uint(Posted->u1.s1.TotalLength, sizeof(PORT_MESSAGE) + 4);
        ok(((ULONG_PTR)Posted & 63) == 0, "Message %p is not block aligned\n", Posted);
        ok(!strcmp((PCSTR)(Posted + 1), "one"), "Wrong data\n");
        ok(Attributes != NULL, "No attributes\n");
        if (Attributes)
            ok_eq_hex(Attributes->AllocatedAttributes, ALPC_MESSAGE_CONTEXT_ATTRIBUTE);

        pfnGetLastMessageInformation(Buffer, &MessageId, &CallbackId);
        ok_eq_ulong(MessageId, Posted->MessageId);
        ok_eq_ulong(CallbackId, Posted->CallbackId);

        pfnFreeCompletionListMessage(Buffer, Posted);
    }
    ok_eq_ulong(pfnGetOutstandingCount(Buffer), 0);
    ok(pfnGetMessageFromCompletionList(Buffer, NULL) == NULL, "Ring is not empty\n");

    /* A request waits in the pending queue for its answer */
    Status = SendText(Client, 0, "two", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Posted = pfnGetMessageFromCompletionList(Buffer, NULL);
    ok(Posted != NULL, "No request in the list\n");
    if (Posted)
    {
        ok(Posted->u2.s2.Type & LPC_CONTINUATION_REQUIRED, "Type %x has no continuation bit\n", Posted->u2.s2.Type);
        RtlZeroMemory(&Message, sizeof(Message));
        Message.Header.MessageId = Posted->MessageId;
        Message.Header.CallbackId = Posted->CallbackId;
        Status = SendOnMessage(ServerComm, ALPC_MSGFLG_RELEASE_MESSAGE, &Message, "ok", NULL);
        ok_ntstatus(Status, STATUS_SUCCESS);
        pfnFreeCompletionListMessage(Buffer, Posted);
    }
    Status = ReceiveMessage(Client, &Message, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);

    /* Worker threads only leave once the ring is empty */
    ok(pfnRegisterWorkerThread(Buffer), "Register worker failed\n");
    ok(pfnUnregisterWorkerThread(Buffer), "Unregister worker failed\n");
    ok(!pfnUnregisterWorkerThread(Buffer), "Unregister without workers succeeded\n");

    Status = pfnUnregisterCompletionList(ServerPort);
    ok_ntstatus(Status, STATUS_SUCCESS);

    /* Without the list the queue takes messages again */
    Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE, "three", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Status = ReceiveMessage(ServerPort, &Message, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);

Free:
    /* Harmless when the list is already gone */
    pfnUnregisterCompletionList(ServerPort);
    VirtualFree(Buffer, 0, MEM_RELEASE);
Close:
    NtClose(Client);
    NtClose(ServerComm);
    ReceiveMessage(ServerPort, &Message, 200);
}

typedef struct _WAIT_REFERENCES
{
    HANDLE Port;
    ULONG Target;
    NTSTATUS Status;
} WAIT_REFERENCES, *PWAIT_REFERENCES;

static
DWORD
WINAPI
WaitReferencesThread(
    _In_ PVOID Parameter)
{
    PWAIT_REFERENCES Wait = Parameter;

    Wait->Status = pfnQueryInformation(Wait->Port, AlpcWaitForPortReferences, &Wait->Target, sizeof(Wait->Target), NULL);
    return 0;
}

/**
 * @brief Sends with ALPC_MSGFLG_TRACK_PORT_REFERENCES count up, and a waiter wakes at its count.
 */
static
VOID
TestPortReferences(
    _In_ HANDLE ServerPort)
{
    WAIT_REFERENCES Wait;
    TEST_MESSAGE Message;
    HANDLE Client, ServerComm, Thread;
    ULONG Target = 0, Returned = 0xFFFF;
    NTSTATUS Status;

    if (!OpenConnection(ServerPort, &Client, &ServerComm))
    {
        skip("Connection failed\n");
        return;
    }

    Status = pfnQueryInformation(NULL, AlpcWaitForPortReferences, &Target, sizeof(Target), NULL);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = pfnQueryInformation(Client, AlpcWaitForPortReferences, &Target, sizeof(Target) + 4, NULL);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = pfnQueryInformation(Client, AlpcWaitForPortReferences, &Target, sizeof(Target), &Returned);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_ulong(Returned, 0);

    Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE | ALPC_MSGFLG_TRACK_PORT_REFERENCES, "ref", NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ReceiveMessage(ServerPort, &Message, 2000);
    Target = 1;
    Status = pfnQueryInformation(Client, AlpcWaitForPortReferences, &Target, sizeof(Target), NULL);
    ok_ntstatus(Status, STATUS_SUCCESS);

    RtlZeroMemory(&Wait, sizeof(Wait));
    Wait.Port = Client;
    Wait.Target = 2;
    Wait.Status = STATUS_PENDING;
    Thread = CreateThread(NULL, 0, WaitReferencesThread, &Wait, 0, NULL);
    ok(Thread != NULL, "CreateThread failed\n");
    if (Thread)
    {
        ok(WaitForSingleObject(Thread, 200) == WAIT_TIMEOUT, "Waiter returned early\n");
        Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE | ALPC_MSGFLG_TRACK_PORT_REFERENCES, "ref", NULL);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ReceiveMessage(ServerPort, &Message, 2000);
        ok(WaitForSingleObject(Thread, 5000) == WAIT_OBJECT_0, "Waiter did not wake\n");
        ok_ntstatus(Wait.Status, STATUS_SUCCESS);
        CloseHandle(Thread);
    }

    NtClose(Client);
    NtClose(ServerComm);
    ReceiveMessage(ServerPort, &Message, 200);
}

static
DWORD
WINAPI
BlockedSenderThread(
    _In_ PVOID Parameter)
{
    PSYNC_SENDER Sender = Parameter;
    LARGE_INTEGER Timeout;
    TEST_MESSAGE Message;
    SIZE_T Length = sizeof(Sender->Reply);

    Timeout.QuadPart = -50000000LL;
    InitTestMessage(&Message, "blocked", 8);
    Sender->Status = pfnSendWaitReceivePort(Sender->Port,
                                            ALPC_MSGFLG_SYNC_REQUEST,
                                            &Message.Header,
                                            NULL,
                                            &Sender->Reply.Header,
                                            &Length,
                                            NULL,
                                            &Timeout);
    return 0;
}

/**
 * @brief AlpcServerInformation names the server a thread waits on in a synchronous request.
 */
static
VOID
TestServerInformation(
    _In_ HANDLE ServerPort)
{
    union
    {
        ALPC_SERVER_INFORMATION Info;
        UCHAR Raw[sizeof(ALPC_SERVER_INFORMATION) + 256];
    } Buffer;
    SYNC_SENDER Sender;
    TEST_MESSAGE Request;
    HANDLE Client, ServerComm, Thread;
    ULONG Returned;
    NTSTATUS Status;

    RtlZeroMemory(&Buffer, sizeof(Buffer));
    Buffer.Info.In.ThreadHandle = NtCurrentThread();
    Status = pfnQueryInformation(ServerPort, AlpcServerInformation, &Buffer, sizeof(Buffer), NULL);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);
    Status = pfnQueryInformation(NULL, AlpcServerInformation, &Buffer, 4, NULL);
    ok_ntstatus(Status, STATUS_INVALID_PARAMETER);

    /* A thread that waits on nobody */
    Returned = 0;
    Status = pfnQueryInformation(NULL, AlpcServerInformation, &Buffer, sizeof(Buffer), &Returned);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_ulong(Returned, sizeof(ALPC_SERVER_INFORMATION));
    ok(!Buffer.Info.Out.ThreadBlocked, "Current thread reported as blocked\n");
    ok(Buffer.Info.Out.ConnectionPortName.Buffer == NULL, "Name buffer set\n");

    if (!OpenConnection(ServerPort, &Client, &ServerComm))
    {
        skip("Connection failed\n");
        return;
    }

    RtlZeroMemory(&Sender, sizeof(Sender));
    Sender.Port = Client;
    Thread = CreateThread(NULL, 0, BlockedSenderThread, &Sender, 0, NULL);
    ok(Thread != NULL, "CreateThread failed\n");
    if (!Thread)
        goto Close;

    Status = ReceiveMessage(ServerPort, &Request, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        /* Too small for the name */
        RtlZeroMemory(&Buffer, sizeof(Buffer));
        Buffer.Info.In.ThreadHandle = Thread;
        Returned = 0;
        Status = pfnQueryInformation(NULL, AlpcServerInformation, &Buffer, sizeof(ALPC_SERVER_INFORMATION), &Returned);
        ok_ntstatus(Status, STATUS_INFO_LENGTH_MISMATCH);
        ok(Returned > sizeof(ALPC_SERVER_INFORMATION), "Returned %lu\n", Returned);

        RtlZeroMemory(&Buffer, sizeof(Buffer));
        Buffer.Info.In.ThreadHandle = Thread;
        Status = pfnQueryInformation(NULL, AlpcServerInformation, &Buffer, sizeof(Buffer), &Returned);
        ok_ntstatus(Status, STATUS_SUCCESS);
        ok(Buffer.Info.Out.ThreadBlocked, "Thread not reported as blocked\n");
        ok(Buffer.Info.Out.ConnectedProcessId == UlongToHandle(GetCurrentProcessId()), "Wrong process id\n");
        ok(Buffer.Info.Out.ConnectionPortName.Buffer == (PWSTR)(&Buffer.Info + 1), "Name is not behind the output\n");
        ok(RtlEqualUnicodeString(&Buffer.Info.Out.ConnectionPortName, &PortName, TRUE), "Wrong port name %wZ\n",
           &Buffer.Info.Out.ConnectionPortName);
        ok_eq_ulong(Returned, sizeof(ALPC_SERVER_INFORMATION) + Buffer.Info.Out.ConnectionPortName.MaximumLength);

        Status = SendOnMessage(ServerComm, ALPC_MSGFLG_RELEASE_MESSAGE, &Request, "done", NULL);
        ok_ntstatus(Status, STATUS_SUCCESS);
    }

    WaitForSingleObject(Thread, 10000);
    CloseHandle(Thread);
    ok_ntstatus(Sender.Status, STATUS_SUCCESS);

Close:
    NtClose(Client);
    NtClose(ServerComm);
    ReceiveMessage(ServerPort, &Request, 200);
}

/**
 * @brief A work on behalf attribute reports no ticket for a thread outside work on behalf.
 */
static
VOID
TestWorkOnBehalf(
    _In_ HANDLE ServerPort)
{
    ATTRIBUTE_BUFFER Send, Receive;
    PALPC_MESSAGE_ATTRIBUTES SendAttributes, ReceiveAttributes;
    PALPC_WORK_ON_BEHALF_ATTR Ticket;
    TEST_MESSAGE Message;
    HANDLE Client, ServerComm;
    NTSTATUS Status;

    if (!pfnInitializeMessageAttribute || !pfnGetMessageAttribute)
    {
        skip("Attribute helpers are not available\n");
        return;
    }

    if (!OpenConnection(ServerPort, &Client, &ServerComm))
    {
        skip("Connection failed\n");
        return;
    }

    SendAttributes = PrepareAttributes(&Send, ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE);
    SendAttributes->ValidAttributes = ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE;
    Status = SendText(Client, ALPC_MSGFLG_RELEASE_MESSAGE, "wob", SendAttributes);
    ok_ntstatus(Status, STATUS_SUCCESS);

    ReceiveAttributes = PrepareAttributes(&Receive, ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE);
    Ticket = GetAttribute(ReceiveAttributes, ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE);
    Ticket->Ticket = 0x1234;
    Status = ReceiveWithAttributes(ServerPort, &Message, ReceiveAttributes, 2000);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_hex(ReceiveAttributes->ValidAttributes & ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE, 0);

    /* Only connection requests report the ticket; a datagram leaves the buffer alone */
    ok_eq_ulonglong(Ticket->Ticket, 0x1234ULL);

    NtClose(Client);
    NtClose(ServerComm);
    ReceiveMessage(ServerPort, &Message, 200);
}

static
VOID
TestStage5(
    _In_ HANDLE ServerPort)
{
    TestCompletionListDispatch(ServerPort);
    TestPortReferences(ServerPort);
    TestServerInformation(ServerPort);
    TestWorkOnBehalf(ServerPort);
}

START_TEST(NtAlpcPort)
{
    HMODULE Ntdll = GetModuleHandleW(L"ntdll.dll");
    HANDLE ServerPort;
    NTSTATUS Status;

    pfnCreatePort = (FN_NtAlpcCreatePort)GetProcAddress(Ntdll, "NtAlpcCreatePort");
    pfnConnectPort = (FN_NtAlpcConnectPort)GetProcAddress(Ntdll, "NtAlpcConnectPort");
    pfnAcceptConnectPort = (FN_NtAlpcAcceptConnectPort)GetProcAddress(Ntdll, "NtAlpcAcceptConnectPort");
    pfnSendWaitReceivePort = (FN_NtAlpcSendWaitReceivePort)GetProcAddress(Ntdll, "NtAlpcSendWaitReceivePort");
    pfnDisconnectPort = (FN_NtAlpcDisconnectPort)GetProcAddress(Ntdll, "NtAlpcDisconnectPort");
    pfnQueryInformation = (FN_NtAlpcQueryInformation)GetProcAddress(Ntdll, "NtAlpcQueryInformation");
    pfnCreatePortSection = (FN_NtAlpcCreatePortSection)GetProcAddress(Ntdll, "NtAlpcCreatePortSection");
    pfnDeletePortSection = (FN_NtAlpcDeleteResource)GetProcAddress(Ntdll, "NtAlpcDeletePortSection");
    pfnCreateSectionView = (FN_NtAlpcCreateSectionView)GetProcAddress(Ntdll, "NtAlpcCreateSectionView");
    pfnDeleteSectionView = (FN_NtAlpcDeleteSectionView)GetProcAddress(Ntdll, "NtAlpcDeleteSectionView");
    pfnCreateSecurityContext = (FN_NtAlpcCreateSecurityContext)GetProcAddress(Ntdll, "NtAlpcCreateSecurityContext");
    pfnDeleteSecurityContext = (FN_NtAlpcDeleteResource)GetProcAddress(Ntdll, "NtAlpcDeleteSecurityContext");
    pfnRevokeSecurityContext = (FN_NtAlpcDeleteResource)GetProcAddress(Ntdll, "NtAlpcRevokeSecurityContext");
    pfnImpersonateClientOfPort = (FN_NtAlpcImpersonateClientOfPort)GetProcAddress(Ntdll, "NtAlpcImpersonateClientOfPort");
    pfnInitializeMessageAttribute = (FN_AlpcInitializeMessageAttribute)GetProcAddress(Ntdll, "AlpcInitializeMessageAttribute");
    pfnGetMessageAttribute = (FN_AlpcGetMessageAttribute)GetProcAddress(Ntdll, "AlpcGetMessageAttribute");
    pfnCancelMessage = (FN_NtAlpcCancelMessage)GetProcAddress(Ntdll, "NtAlpcCancelMessage");
    pfnCreateResourceReserve = (FN_NtAlpcCreateResourceReserve)GetProcAddress(Ntdll, "NtAlpcCreateResourceReserve");
    pfnDeleteResourceReserve = (FN_NtAlpcDeleteResource)GetProcAddress(Ntdll, "NtAlpcDeleteResourceReserve");
    pfnOpenSenderProcess = (FN_NtAlpcOpenSender)GetProcAddress(Ntdll, "NtAlpcOpenSenderProcess");
    pfnOpenSenderThread = (FN_NtAlpcOpenSender)GetProcAddress(Ntdll, "NtAlpcOpenSenderThread");
    pfnQueryInformationMessage = (FN_NtAlpcQueryInformationMessage)GetProcAddress(Ntdll, "NtAlpcQueryInformationMessage");
    pfnSetInformation = (FN_NtAlpcSetInformation)GetProcAddress(Ntdll, "NtAlpcSetInformation");
    pfnRegisterCompletionList = (FN_AlpcRegisterCompletionList)GetProcAddress(Ntdll, "AlpcRegisterCompletionList");
    pfnUnregisterCompletionList = (FN_AlpcUnregisterCompletionList)GetProcAddress(Ntdll, "AlpcUnregisterCompletionList");
    pfnGetMessageFromCompletionList = (FN_AlpcGetMessageFromCompletionList)GetProcAddress(Ntdll, "AlpcGetMessageFromCompletionList");
    pfnFreeCompletionListMessage = (FN_AlpcFreeCompletionListMessage)GetProcAddress(Ntdll, "AlpcFreeCompletionListMessage");
    pfnGetOutstandingCount = (FN_AlpcGetOutstandingCompletionListMessageCount)GetProcAddress(Ntdll, "AlpcGetOutstandingCompletionListMessageCount");
    pfnGetLastMessageInformation = (FN_AlpcGetCompletionListLastMessageInformation)GetProcAddress(Ntdll, "AlpcGetCompletionListLastMessageInformation");
    pfnRegisterWorkerThread = (FN_AlpcCompletionListWorker)GetProcAddress(Ntdll, "AlpcRegisterCompletionListWorkerThread");
    pfnUnregisterWorkerThread = (FN_AlpcCompletionListWorker)GetProcAddress(Ntdll, "AlpcUnregisterCompletionListWorkerThread");

    if (!pfnCreatePort || !pfnConnectPort || !pfnAcceptConnectPort ||
        !pfnSendWaitReceivePort || !pfnDisconnectPort || !pfnQueryInformation)
    {
        skip("ALPC is not available\n");
        return;
    }

    StringCbPrintfW(PortNameBuffer,
                    sizeof(PortNameBuffer),
                    L"\\RPC Control\\AlpcApiTest_%lu",
                    GetCurrentProcessId());
    RtlInitUnicodeString(&PortName, PortNameBuffer);

    TestCreateAndQuery();

    Status = CreateServerPort(&ServerPort, 0);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    TestConnectErrors();
    TestAcceptErrors(ServerPort);
    TestConnectAccept(ServerPort);
    TestRefuse(ServerPort);
    TestConnectTimeout(ServerPort);
    TestMessages(ServerPort);
    TestAttributes(ServerPort);
    TestStage3(ServerPort);
    TestStage4(ServerPort);
    TestStage5(ServerPort);

    NtClose(ServerPort);
}
