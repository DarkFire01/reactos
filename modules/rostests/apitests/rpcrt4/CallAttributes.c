/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for RpcServerInqCallAttributes and transport type queries
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <apitest.h>
#include <rpc.h>
#include <rpcndr.h>
#include <rpcasync.h>
#include <rpcdcep.h>
#include <stdio.h>

#define TEST_PROC_LRPC 0
#define TEST_PROC_PIPE 1

/* What the server routine saw, checked on the calling thread */
typedef struct _CALL_RESULTS
{
    RPC_STATUS TransportStatus;
    unsigned int TransportType;
    RPC_STATUS ServerTransportStatus;
    unsigned int ServerTransportType;
    RPC_STATUS LocalStatus;
    unsigned int IsLocal;
    RPC_STATUS PidStatus;
    ULONG Pid;
    RPC_STATUS HandleStatus;
    RPC_BINDING_HANDLE Handle;
    RPC_STATUS ServerFromClientStatus;
    char ServerFromClientProtseq[32];
    RPC_STATUS NoAuthStatus;
    RPC_STATUS V2Status;
    RPC_CALL_ATTRIBUTES_V2_W V2;
    RPC_STATUS V1Status;
    RPC_CALL_ATTRIBUTES_V1_W V1;
    RPC_STATUS ClientPidStatus;
    RPC_STATUS LocalAddressStatus;
    RPC_STATUS NullLocalAddressStatus;
    RPC_STATUS NameSizeStatus;
    ULONG NameSize;
    RPC_STATUS NameStatus;
    WCHAR Name[256];
    RPC_STATUS IdSizeStatus;
    ULONG IdSize;
    RPC_STATUS IdStatus;
    ULONGLONG Id[2];
    RPC_STATUS AnsiStatus;
    RPC_CALL_ATTRIBUTES_V2_A Ansi;
} CALL_RESULTS;

static CALL_RESULTS Results;
static const GUID TestInterfaceGuid =
    { 0x5c1d8a61, 0x9f2e, 0x4b77, { 0x8e, 0x31, 0x64, 0x0a, 0xd2, 0x57, 0x1b, 0x9c } };

static
VOID
InitAttributes(
    _Out_ RPC_CALL_ATTRIBUTES_V3_W *Attributes,
    _In_ unsigned int Version,
    _In_ ULONG Flags)
{
    ZeroMemory(Attributes, sizeof(*Attributes));
    Attributes->Version = Version;
    Attributes->Flags = Flags;
}

static
VOID
QueryPipeCall(VOID)
{
    RPC_CALL_ATTRIBUTES_V3_W Attributes;
    RPC_CALL_LOCAL_ADDRESS_V1 LocalAddress;
    UCHAR AddressBuffer[128];

    InitAttributes(&Attributes, 2, RPC_QUERY_IS_CLIENT_LOCAL);
    Results.NoAuthStatus = RpcServerInqCallAttributesW(NULL, &Attributes);

    InitAttributes(&Attributes, 2, RPC_QUERY_IS_CLIENT_LOCAL | RPC_QUERY_NO_AUTH_REQUIRED);
    Results.V2Status = RpcServerInqCallAttributesW(NULL, &Attributes);
    memcpy(&Results.V2, &Attributes, sizeof(Results.V2));

    InitAttributes(&Attributes, 2, RPC_QUERY_CLIENT_PID | RPC_QUERY_NO_AUTH_REQUIRED);
    Results.ClientPidStatus = RpcServerInqCallAttributesW(NULL, &Attributes);

    InitAttributes(&Attributes, 2, RPC_QUERY_CALL_LOCAL_ADDRESS | RPC_QUERY_NO_AUTH_REQUIRED);
    Results.NullLocalAddressStatus = RpcServerInqCallAttributesW(NULL, &Attributes);

    ZeroMemory(&LocalAddress, sizeof(LocalAddress));
    LocalAddress.Version = 1;
    LocalAddress.Buffer = AddressBuffer;
    LocalAddress.BufferSize = sizeof(AddressBuffer);
    InitAttributes(&Attributes, 2, RPC_QUERY_CALL_LOCAL_ADDRESS | RPC_QUERY_NO_AUTH_REQUIRED);
    Attributes.CallLocalAddress = &LocalAddress;
    Results.LocalAddressStatus = RpcServerInqCallAttributesW(NULL, &Attributes);

    InitAttributes(&Attributes, 3, RPC_QUERY_CLIENT_ID | RPC_QUERY_NO_AUTH_REQUIRED);
    Results.IdSizeStatus = RpcServerInqCallAttributesW(NULL, &Attributes);
    Results.IdSize = Attributes.ClientIdentifierBufferLength;

    InitAttributes(&Attributes, 3, RPC_QUERY_CLIENT_ID | RPC_QUERY_NO_AUTH_REQUIRED);
    Attributes.ClientIdentifier = (unsigned char *)Results.Id;
    Attributes.ClientIdentifierBufferLength = sizeof(Results.Id);
    Results.IdStatus = RpcServerInqCallAttributesW(NULL, &Attributes);

    InitAttributes(&Attributes, 1, RPC_QUERY_CLIENT_PRINCIPAL_NAME | RPC_QUERY_NO_AUTH_REQUIRED);
    Attributes.ClientPrincipalNameBufferLength = 16;
    Attributes.ClientPrincipalName = (unsigned short *)Results.Name;
    Results.NameStatus = RpcServerInqCallAttributesW(NULL, &Attributes);
    Results.NameSize = Attributes.ClientPrincipalNameBufferLength;

    ZeroMemory(&Results.Ansi, sizeof(Results.Ansi));
    Results.Ansi.Version = 2;
    Results.Ansi.Flags = RPC_QUERY_IS_CLIENT_LOCAL | RPC_QUERY_NO_AUTH_REQUIRED;
    Results.AnsiStatus = RpcServerInqCallAttributesA(NULL, &Results.Ansi);
}

static
VOID
QueryLrpcCall(VOID)
{
    RPC_CALL_ATTRIBUTES_V3_W Attributes;
    RPC_CALL_LOCAL_ADDRESS_V1 LocalAddress;
    UCHAR AddressBuffer[128];

    InitAttributes(&Attributes, 2, RPC_QUERY_IS_CLIENT_LOCAL | RPC_QUERY_CLIENT_PID);
    Results.V2Status = RpcServerInqCallAttributesW(NULL, &Attributes);
    memcpy(&Results.V2, &Attributes, sizeof(Results.V2));

    InitAttributes(&Attributes, 1, 0);
    Results.V1Status = RpcServerInqCallAttributesW(NULL, &Attributes);
    memcpy(&Results.V1, &Attributes, sizeof(Results.V1));

    ZeroMemory(&LocalAddress, sizeof(LocalAddress));
    LocalAddress.Version = 1;
    LocalAddress.Buffer = AddressBuffer;
    LocalAddress.BufferSize = sizeof(AddressBuffer);
    InitAttributes(&Attributes, 2, RPC_QUERY_CALL_LOCAL_ADDRESS);
    Attributes.CallLocalAddress = &LocalAddress;
    Results.LocalAddressStatus = RpcServerInqCallAttributesW(NULL, &Attributes);

    InitAttributes(&Attributes, 2, RPC_QUERY_CLIENT_PRINCIPAL_NAME);
    Results.NameSizeStatus = RpcServerInqCallAttributesW(NULL, &Attributes);
    Results.NameSize = Attributes.ClientPrincipalNameBufferLength;

    InitAttributes(&Attributes, 2, RPC_QUERY_CLIENT_PRINCIPAL_NAME | RPC_QUERY_SERVER_PRINCIPAL_NAME);
    Attributes.ClientPrincipalName = (unsigned short *)Results.Name;
    Attributes.ClientPrincipalNameBufferLength = sizeof(Results.Name);
    Attributes.ServerPrincipalNameBufferLength = 8;
    Attributes.ServerPrincipalName = (unsigned short *)AddressBuffer;
    Results.NameStatus = RpcServerInqCallAttributesW(NULL, &Attributes);
    if (Attributes.ServerPrincipalNameBufferLength != 0)
        Results.NameStatus = ERROR_INVALID_DATA;
}

static
VOID
__RPC_STUB
TestDispatch(
    _Inout_ PRPC_MESSAGE Message)
{
    RPC_BINDING_HANDLE ServerBinding = NULL;
    RPC_CSTR StringBinding = NULL;
    RPC_CSTR Protseq = NULL;

    Results.TransportStatus = I_RpcBindingInqTransportType(NULL, &Results.TransportType);
    Results.ServerTransportStatus = I_RpcServerInqTransportType(&Results.ServerTransportType);
    Results.LocalStatus = I_RpcBindingIsClientLocal(NULL, &Results.IsLocal);
    Results.PidStatus = I_RpcBindingInqLocalClientPID(NULL, &Results.Pid);
    Results.HandleStatus = RpcServerInqBindingHandle(&Results.Handle);

    Results.ServerFromClientStatus = RpcBindingServerFromClient(NULL, &ServerBinding);
    if (Results.ServerFromClientStatus == RPC_S_OK)
    {
        if (RpcBindingToStringBindingA(ServerBinding, &StringBinding) == RPC_S_OK &&
            RpcStringBindingParseA(StringBinding, NULL, &Protseq, NULL, NULL, NULL) == RPC_S_OK)
        {
            strncpy(Results.ServerFromClientProtseq, (char *)Protseq,
                    sizeof(Results.ServerFromClientProtseq) - 1);
            RpcStringFreeA(&Protseq);
        }
        if (StringBinding)
            RpcStringFreeA(&StringBinding);
        RpcBindingFree(&ServerBinding);
    }

    if (Message->ProcNum == TEST_PROC_PIPE)
        QueryPipeCall();
    else
        QueryLrpcCall();

    Message->BufferLength = sizeof(ULONG);
    if (I_RpcGetBuffer(Message) == RPC_S_OK)
        *(ULONG *)Message->Buffer = 0;
}

static RPC_DISPATCH_FUNCTION TestDispatchFunctions[] = { TestDispatch, TestDispatch };
static RPC_DISPATCH_TABLE TestDispatchTable = { 2, TestDispatchFunctions, 0 };

static RPC_SERVER_INTERFACE TestServerInterface =
{
    sizeof(RPC_SERVER_INTERFACE),
    { { 0x5c1d8a61, 0x9f2e, 0x4b77, { 0x8e, 0x31, 0x64, 0x0a, 0xd2, 0x57, 0x1b, 0x9c } }, { 1, 0 } },
    { { 0x8a885d04, 0x1ceb, 0x11c9, { 0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60 } }, { 2, 0 } },
    &TestDispatchTable,
    0,
    NULL,
    NULL,
    NULL,
    0
};

static RPC_CLIENT_INTERFACE TestClientInterface =
{
    sizeof(RPC_CLIENT_INTERFACE),
    { { 0x5c1d8a61, 0x9f2e, 0x4b77, { 0x8e, 0x31, 0x64, 0x0a, 0xd2, 0x57, 0x1b, 0x9c } }, { 1, 0 } },
    { { 0x8a885d04, 0x1ceb, 0x11c9, { 0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60 } }, { 2, 0 } },
    NULL,
    0,
    NULL,
    0,
    NULL,
    0
};

static
RPC_STATUS
CallTestServer(
    _In_ RPC_CSTR StringBinding,
    _In_ unsigned int ProcNum)
{
    RPC_BINDING_HANDLE Binding;
    RPC_MESSAGE Message;
    RPC_STATUS Status;

    Status = RpcBindingFromStringBindingA(StringBinding, &Binding);
    if (Status != RPC_S_OK)
        return Status;

    ZeroMemory(&Message, sizeof(Message));
    Message.Handle = Binding;
    Message.RpcInterfaceInformation = &TestClientInterface;
    Message.ProcNum = ProcNum | RPC_FLAGS_VALID_BIT;
    Message.BufferLength = sizeof(ULONG);

    Status = I_RpcGetBuffer(&Message);
    if (Status == RPC_S_OK)
    {
        *(ULONG *)Message.Buffer = 0;
        Status = I_RpcSendReceive(&Message);
        I_RpcFreeBuffer(&Message);
    }

    RpcBindingFree(&Binding);
    return Status;
}

static
VOID
TestOutsideCall(VOID)
{
    RPC_CALL_ATTRIBUTES_V3_W Attributes;
    RPC_BINDING_HANDLE Binding;
    RPC_STATUS Status;
    unsigned int Value;
    ULONG Pid;

    Status = I_RpcBindingInqTransportType(NULL, &Value);
    ok_long(Status, RPC_S_NO_CALL_ACTIVE);
    Status = I_RpcServerInqTransportType(&Value);
    ok_long(Status, RPC_S_NO_CALL_ACTIVE);
    Status = I_RpcBindingIsClientLocal(NULL, &Value);
    ok_long(Status, RPC_S_NO_CALL_ACTIVE);
    Status = RpcServerInqBindingHandle(&Binding);
    ok_long(Status, RPC_S_NO_CALL_ACTIVE);
    Binding = (RPC_BINDING_HANDLE)1;
    Status = RpcBindingServerFromClient(NULL, &Binding);
    ok_long(Status, RPC_S_NO_CALL_ACTIVE);
    ok(Binding == NULL, "Binding is %p\n", Binding);

    InitAttributes(&Attributes, 0, 0);
    Status = RpcServerInqCallAttributesW(NULL, &Attributes);
    ok_long(Status, ERROR_INVALID_PARAMETER);
    InitAttributes(&Attributes, 4, 0);
    Status = RpcServerInqCallAttributesW(NULL, &Attributes);
    ok_long(Status, ERROR_INVALID_PARAMETER);
    InitAttributes(&Attributes, 2, RPC_QUERY_CLIENT_PRINCIPAL_NAME);
    Attributes.ClientPrincipalNameBufferLength = 8;
    Status = RpcServerInqCallAttributesW(NULL, &Attributes);
    ok_long(Status, ERROR_INVALID_PARAMETER);
    InitAttributes(&Attributes, 2, 0);
    Status = RpcServerInqCallAttributesW(NULL, &Attributes);
    ok_long(Status, RPC_S_NO_CALL_ACTIVE);

    /* Client bindings know their transport but are not calls */
    Status = RpcBindingFromStringBindingA((RPC_CSTR)"ncalrpc:[callattr_none]", &Binding);
    ok_long(Status, RPC_S_OK);
    if (Status == RPC_S_OK)
    {
        Value = 0;
        Status = I_RpcBindingInqTransportType(Binding, &Value);
        ok_long(Status, RPC_S_OK);
        ok_long(Value, TRANSPORT_TYPE_LPC);

        InitAttributes(&Attributes, 2, 0);
        Status = RpcServerInqCallAttributesW(Binding, &Attributes);
        ok_long(Status, RPC_S_INVALID_BINDING);
        Status = I_RpcBindingInqLocalClientPID(Binding, &Pid);
        ok_long(Status, RPC_S_INVALID_BINDING);
        Status = I_RpcBindingIsClientLocal(Binding, &Value);
        ok_long(Status, RPC_S_INVALID_BINDING);
        RpcBindingFree(&Binding);
    }

    Status = RpcBindingFromStringBindingA((RPC_CSTR)"ncacn_np:[\\pipe\\callattr_none]", &Binding);
    ok_long(Status, RPC_S_OK);
    if (Status == RPC_S_OK)
    {
        Value = 0;
        Status = I_RpcBindingInqTransportType(Binding, &Value);
        ok_long(Status, RPC_S_OK);
        ok_long(Value, TRANSPORT_TYPE_CN);
        RpcBindingFree(&Binding);
    }

    Status = RpcBindingFromStringBindingA((RPC_CSTR)"ncacn_ip_tcp:127.0.0.1[49999]", &Binding);
    ok_long(Status, RPC_S_OK);
    if (Status == RPC_S_OK)
    {
        Value = 0;
        Status = I_RpcBindingInqTransportType(Binding, &Value);
        ok_long(Status, RPC_S_OK);
        ok_long(Value, TRANSPORT_TYPE_CN);
        RpcBindingFree(&Binding);
    }
}

static
VOID
TestLrpcCall(
    _In_ RPC_CSTR StringBinding)
{
    RPC_STATUS Status;

    ZeroMemory(&Results, sizeof(Results));
    Status = CallTestServer(StringBinding, TEST_PROC_LRPC);
    ok_long(Status, RPC_S_OK);
    if (Status != RPC_S_OK)
        return;

    ok_long(Results.TransportStatus, RPC_S_OK);
    ok_long(Results.TransportType, TRANSPORT_TYPE_LPC);
    ok_long(Results.ServerTransportStatus, RPC_S_OK);
    ok_long(Results.ServerTransportType, TRANSPORT_TYPE_LPC);
    ok_long(Results.LocalStatus, RPC_S_OK);
    ok_long(Results.IsLocal, TRUE);
    ok_long(Results.PidStatus, RPC_S_OK);
    ok_long(Results.Pid, GetCurrentProcessId());
    ok_long(Results.HandleStatus, RPC_S_OK);
    ok(Results.Handle != NULL, "No call handle\n");
    ok_long(Results.ServerFromClientStatus, RPC_S_OK);
    ok_str(Results.ServerFromClientProtseq, "ncalrpc");

    ok_long(Results.V2Status, RPC_S_OK);
    ok_long(Results.V2.Version, 2);
    ok_long(Results.V2.ProtocolSequence, RPC_PROTSEQ_LRPC);
    ok_long(Results.V2.IsClientLocal, rcclLocal);
    ok(HandleToUlong(Results.V2.ClientPID) == GetCurrentProcessId(),
       "ClientPID is %p\n", Results.V2.ClientPID);
    ok_long(Results.V2.AuthenticationLevel, RPC_C_AUTHN_LEVEL_PKT_PRIVACY);
    ok_long(Results.V2.AuthenticationService, RPC_C_AUTHN_WINNT);
    ok_long(Results.V2.NullSession, FALSE);
    ok_long(Results.V2.KernelModeCaller, FALSE);
    ok_long(Results.V2.CallStatus, 0);
    ok_long(Results.V2.CallType, rctNormal);
    ok_long(Results.V2.OpNum, TEST_PROC_LRPC);
    ok(IsEqualGUID(&Results.V2.InterfaceUuid, &TestInterfaceGuid), "Wrong interface UUID\n");

    ok_long(Results.V1Status, RPC_S_OK);
    ok_long(Results.V1.Version, 1);
    ok_long(Results.V1.AuthenticationLevel, RPC_C_AUTHN_LEVEL_PKT_PRIVACY);
    ok_long(Results.V1.AuthenticationService, RPC_C_AUTHN_WINNT);

    ok_long(Results.LocalAddressStatus, RPC_S_CANNOT_SUPPORT);

    ok_long(Results.NameSizeStatus, ERROR_MORE_DATA);
    ok(Results.NameSize > sizeof(WCHAR), "Name size is %lu\n", Results.NameSize);
    ok_long(Results.NameStatus, RPC_S_OK);
    ok(wcschr(Results.Name, L'\\') != NULL, "Client name is %S\n", Results.Name);
}

static
VOID
TestPipeCall(
    _In_ RPC_CSTR StringBinding)
{
    RPC_STATUS Status;

    ZeroMemory(&Results, sizeof(Results));
    Status = CallTestServer(StringBinding, TEST_PROC_PIPE);
    ok_long(Status, RPC_S_OK);
    if (Status != RPC_S_OK)
        return;

    ok_long(Results.TransportStatus, RPC_S_OK);
    ok_long(Results.TransportType, TRANSPORT_TYPE_CN);
    ok_long(Results.ServerTransportStatus, RPC_S_OK);
    ok_long(Results.ServerTransportType, TRANSPORT_TYPE_CN);
    ok_long(Results.LocalStatus, RPC_S_OK);
    ok_long(Results.IsLocal, TRUE);
    ok_long(Results.PidStatus, RPC_S_INVALID_BINDING);
    ok_long(Results.HandleStatus, RPC_S_OK);
    ok_long(Results.ServerFromClientStatus, RPC_S_OK);
    ok_str(Results.ServerFromClientProtseq, "ncacn_np");

    /* Unauthenticated pipe calls need RPC_QUERY_NO_AUTH_REQUIRED */
    ok_long(Results.NoAuthStatus, RPC_S_BINDING_HAS_NO_AUTH);

    ok_long(Results.V2Status, RPC_S_OK);
    ok_long(Results.V2.Version, 2);
    ok_long(Results.V2.ProtocolSequence, RPC_PROTSEQ_NMP);
    ok_long(Results.V2.IsClientLocal, rcclLocal);
    ok_long(Results.V2.AuthenticationLevel, RPC_C_AUTHN_LEVEL_NONE);
    ok_long(Results.V2.AuthenticationService, RPC_C_AUTHN_NONE);
    ok_long(Results.V2.CallType, rctNormal);
    ok_long(Results.V2.OpNum, TEST_PROC_PIPE);
    ok(IsEqualGUID(&Results.V2.InterfaceUuid, &TestInterfaceGuid), "Wrong interface UUID\n");

    ok_long(Results.ClientPidStatus, RPC_S_CANNOT_SUPPORT);
    ok_long(Results.NullLocalAddressStatus, ERROR_INVALID_PARAMETER);
    ok_long(Results.LocalAddressStatus, RPC_S_CANNOT_SUPPORT);

    ok_long(Results.IdSizeStatus, ERROR_MORE_DATA);
    ok_long(Results.IdSize, sizeof(Results.Id));
    ok_long(Results.IdStatus, RPC_S_OK);
    ok(Results.Id[0] == 0, "Session marker is %I64x\n", Results.Id[0]);
    ok(Results.Id[1] == GetCurrentProcessId(), "Client process is %I64u\n", Results.Id[1]);

    /* Connection oriented calls report no client principal */
    ok_long(Results.NameStatus, RPC_S_OK);
    ok_long(Results.NameSize, 0);

    ok_long(Results.AnsiStatus, RPC_S_OK);
    ok_long(Results.Ansi.Version, 2);
    ok_long(Results.Ansi.ProtocolSequence, RPC_PROTSEQ_NMP);
    ok_long(Results.Ansi.IsClientLocal, rcclLocal);
}

START_TEST(CallAttributes)
{
    char LrpcEndpoint[64];
    char PipeEndpoint[64];
    char StringBinding[128];
    RPC_STATUS Status;

    TestOutsideCall();

    sprintf(LrpcEndpoint, "callattr_%lu", GetCurrentProcessId());
    sprintf(PipeEndpoint, "\\pipe\\callattr_%lu", GetCurrentProcessId());

    Status = RpcServerUseProtseqEpA((RPC_CSTR)"ncalrpc", 20, (RPC_CSTR)LrpcEndpoint, NULL);
    ok_long(Status, RPC_S_OK);
    Status = RpcServerUseProtseqEpA((RPC_CSTR)"ncacn_np", 20, (RPC_CSTR)PipeEndpoint, NULL);
    ok_long(Status, RPC_S_OK);
    Status = RpcServerRegisterIf(&TestServerInterface, NULL, NULL);
    ok_long(Status, RPC_S_OK);
    Status = RpcServerListen(1, 20, TRUE);
    ok_long(Status, RPC_S_OK);
    if (Status != RPC_S_OK)
    {
        skip("Server did not start\n");
        return;
    }

    sprintf(StringBinding, "ncalrpc:[%s]", LrpcEndpoint);
    TestLrpcCall((RPC_CSTR)StringBinding);

    sprintf(StringBinding, "ncacn_np:[%s]", PipeEndpoint);
    TestPipeCall((RPC_CSTR)StringBinding);

    RpcMgmtStopServerListening(NULL);
    RpcMgmtWaitServerListen();
    RpcServerUnregisterIf(&TestServerInterface, NULL, TRUE);
}
