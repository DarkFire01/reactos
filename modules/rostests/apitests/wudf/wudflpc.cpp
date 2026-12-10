/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Two process test for the WUDFPlatform ALPC transport
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wudftest.h"

#define TEST_PORT_FORMAT L"\\RPC Control\\WudfLpcTest_%lu"
#define TEST_READY_FORMAT L"Local\\WudfLpcTestReady_%lu"
#define TEST_DONE_FORMAT L"Local\\WudfLpcTestDone_%lu"

#define TEST_COMMAND_ECHO 1
#define TEST_COMMAND_FAST 2
#define TEST_COMMAND_IGNORE 3
#define TEST_COMMAND_UNREAD 4

#define TEST_DATA_SIZE 0x10000
#define TEST_FAST_STATUS STATUS_MORE_ENTRIES
#define TEST_WAIT_MS 30000

/* Custom_Event is the only request with room for a test payload */
typedef struct _TEST_LPC_REQUEST
{
    WUDFMESSAGE_HEADER Header;
    UCHAR Padding[3];
    ULONG Command;
    ULONG DataCb;
    ULONG Sequence;
    UCHAR Reserved[0x20];
} TEST_LPC_REQUEST, *PTEST_LPC_REQUEST;

C_ASSERT(sizeof(TEST_LPC_REQUEST) == 0x30);

static
UCHAR
TestPatternByte(
    _In_ SIZE_T Index)
{
    return (UCHAR)(Index * 7 + 3);
}

static
VOID
TestFormatName(
    _Out_writes_(Cch) PWSTR Buffer,
    _In_ SIZE_T Cch,
    _In_ PCWSTR Format,
    _In_ ULONG ProcessId)
{
    StringCchPrintfW(Buffer, Cch, Format, ProcessId);
}

static
PTEST_LPC_REQUEST
TestPrepareRequest(
    _In_ IUMDFLPCMessage *Message,
    _In_ ULONG Command,
    _In_ ULONG DataCb)
{
    PTEST_LPC_REQUEST Request;

    Request = (PTEST_LPC_REQUEST)Message->MessageBody(sizeof(*Request));
    ZeroMemory(Request, sizeof(*Request));
    Request->Header.Message = WudfMsg_Custom_Event;
    Request->Command = Command;
    Request->DataCb = DataCb;
    return Request;
}

/* Server side */

class TestServer : public IUMDFLPCNotification
{
public:
    TestServer() :
        m_Factory(NULL),
        m_Port(NULL),
        m_ClientProcessId(NULL),
        m_ConnectMode(MaximumMode),
        m_Connects(0),
        m_Closed(FALSE),
        m_Echoes(0),
        m_FastReplies(0),
        m_Ignored(0),
        m_BadRequests(0)
    {
    }

    VOID
    STDMETHODCALLTYPE
    PortIsClosed(
        _In_ IUMDFLPCCommPortInterface *Port) override
    {
        ok(Port == m_Port, "closed port %p, expected %p\n", Port, m_Port);
        m_Closed = TRUE;
    }

    /* Keeps the creation reference; the test retires the port at the end */
    NTSTATUS
    STDMETHODCALLTYPE
    PortIsConnected(
        _In_ IUMDFLPCConnPortInterface *Listener,
        _In_ IUMDFLPCCommPortInterface *Port,
        _In_opt_ PVOID ConnectionData,
        _In_ MODE RequestorMode) override
    {
        UNREFERENCED_PARAMETER(Listener);

        m_Connects++;
        m_Port = Port;
        m_ClientProcessId = (HANDLE)ConnectionData;
        m_ConnectMode = RequestorMode;
        return STATUS_SUCCESS;
    }

    VOID
    STDMETHODCALLTYPE
    Message(
        _In_ IUMDFLPCPortInterface *Port,
        _In_ PPORT_MESSAGE Message,
        _In_ MODE RequestorMode,
        _In_ ULONG MessageId,
        _In_ PVOID Body,
        _In_ USHORT BodyCb,
        _In_opt_ PVOID ViewBase,
        _In_ SIZE_T ViewSize) override
    {
        PTEST_LPC_REQUEST Request = (PTEST_LPC_REQUEST)Body;
        WUDFMESSAGE_REPLY_HEADER Fast;

        UNREFERENCED_PARAMETER(Message);

            ok_eq_int(RequestorMode, UserMode);
        ok(MessageId != 0, "request without a message id\n");

        if (BodyCb != sizeof(*Request) || Request->Header.Message != WudfMsg_Custom_Event)
        {
            m_BadRequests++;
            return;
        }

        switch (Request->Command)
        {
            case TEST_COMMAND_ECHO:
                Echo(Port, MessageId, Request, ViewBase, ViewSize);
                break;

            case TEST_COMMAND_FAST:
                ok_eq_pointer(ViewBase, NULL);
                Fast.NtStatus = TEST_FAST_STATUS;
                Port->FastReply(MessageId, &Fast, sizeof(Fast));
                m_FastReplies++;
                break;

            case TEST_COMMAND_IGNORE:
                m_Ignored++;
                break;

            default:
                m_BadRequests++;
                break;
        }
    }

    IUMDFLPCInterface *m_Factory;
    IUMDFLPCCommPortInterface *m_Port;
    HANDLE m_ClientProcessId;
    MODE m_ConnectMode;
    volatile LONG m_Connects;
    volatile BOOL m_Closed;
    LONG m_Echoes;
    LONG m_FastReplies;
    LONG m_Ignored;
    LONG m_BadRequests;

private:
    /* Checks the client's data, flips every byte in place and answers through a reply object */
    VOID
    Echo(
        _In_ IUMDFLPCPortInterface *Port,
        _In_ ULONG MessageId,
        _In_ PTEST_LPC_REQUEST Request,
        _In_opt_ PVOID ViewBase,
        _In_ SIZE_T ViewSize)
    {
        IUMDFLPCReply *Reply = NULL;
        PWUDFMESSAGE_REPLY_HEADER ReplyBody;
        PUCHAR Data = (PUCHAR)ViewBase;
        SIZE_T Index;
        SIZE_T Mismatch = 0;
        NTSTATUS Status;

        ok(Data != NULL, "echo request carried no view\n");
        ok(ViewSize >= Request->DataCb, "view of %Iu bytes for %lu bytes of data\n", ViewSize, Request->DataCb);
        if (Data != NULL && ViewSize >= Request->DataCb)
        {
            for (Index = 0; Index < Request->DataCb; Index++)
            {
                if (Data[Index] != TestPatternByte(Index))
                    Mismatch++;

                Data[Index] = (UCHAR)~Data[Index];
            }
        }
        ok_eq_size(Mismatch, 0);

        Status = m_Factory->WdfGetLpcReply(&Reply, Port, sizeof(*ReplyBody), MessageId, TRUE);
        ok_hex(Status, STATUS_SUCCESS);
        if (!NT_SUCCESS(Status))
            return;

        ok_eq_pointer(Reply->GetContext(), NULL);
        Reply->SetContext(Request);
        ok_eq_pointer(Reply->GetContext(), (PVOID)Request);

        ReplyBody = (PWUDFMESSAGE_REPLY_HEADER)Reply->MessageBody(sizeof(*ReplyBody));
        ok(ReplyBody != NULL, "reply has no body\n");
        if (ReplyBody != NULL)
        {
            ReplyBody->NtStatus = STATUS_SUCCESS;
            ok_hex(Reply->Reply(0, NULL), STATUS_SUCCESS);
            m_Echoes++;
        }

        Reply->Release();
    }
};

typedef struct _TEST_ASYNC_RESULT
{
    HANDLE Done;
    IUMDFLPCMessage *Message;
    LONG Calls;
    NTSTATUS ReplyStatus;
    SIZE_T ReplyCb;
    BOOLEAN HadProblem;
    WUDF_PROBLEM Problem;
} TEST_ASYNC_RESULT, *PTEST_ASYNC_RESULT;

static
VOID
NTAPI
TestAsyncReply(
    _In_ IUMDFLPCMessage *Message,
    _In_opt_ PVOID Context,
    _In_opt_ PWUDFMESSAGE_REPLY_HEADER Reply,
    _In_ SIZE_T ReplyCb,
    _In_opt_ PWUDF_PROBLEM Problem)
{
    PTEST_ASYNC_RESULT Result = (PTEST_ASYNC_RESULT)Context;

    ok_eq_pointer(Message, Result->Message);

    Result->Calls++;
    Result->ReplyCb = ReplyCb;
    Result->ReplyStatus = (Reply != NULL) ? Reply->NtStatus : STATUS_UNSUCCESSFUL;
    Result->HadProblem = (Problem != NULL);
    if (Problem != NULL)
        Result->Problem = *Problem;

    SetEvent(Result->Done);
}

static LONG g_PeriodicHits;

static
VOID
NTAPI
TestPeriodicCallback(
    _In_opt_ PVOID Context)
{
    ok_eq_pointer(Context, (PVOID)&g_PeriodicHits);
    InterlockedIncrement(&g_PeriodicHits);
}

/* Lets queued timer APCs run on this thread until Event is set or the wait runs out */
static
BOOLEAN
TestWaitAlertable(
    _In_opt_ HANDLE Event,
    _In_ volatile LONG *Counter,
    _In_ ULONG Milliseconds)
{
    ULONG Waited;

    for (Waited = 0; Waited < Milliseconds; Waited += 50)
    {
        if (Event != NULL && WaitForSingleObjectEx(Event, 50, TRUE) == WAIT_OBJECT_0)
            return TRUE;

        if (Event == NULL)
            SleepEx(50, TRUE);

        if (Counter != NULL && *Counter != 0)
            return TRUE;
    }

    return FALSE;
}

static
VOID
TestDrainApcs(VOID)
{
    while (SleepEx(0, TRUE) == WAIT_IO_COMPLETION)
        ;
}

static
VOID
TestFactory(
    _In_ IUMDFLPCInterface *Factory)
{
    IUMDFPeriodicTimer *Timer = NULL;
    IUMDFPeriodicTimerCallbackPacket *Packet = NULL;
    PVOID Unknown = NULL;
    HANDLE Directory = (HANDLE)InvalidPointer;
    NTSTATUS Status;

    /* Transport objects hand out interfaces without taking a reference */
    ok_hex(Factory->QueryInterface(IID_IUMDFUnknown, &Unknown), STATUS_SUCCESS);
    ok(Unknown != NULL, "no IUMDFUnknown\n");

    ok_eq_wstr(Factory->WdfGetLpcPortBaseName(WdfComponentReflector), L"\\UMDFCommunicationPorts");
    ok_eq_wstr(Factory->WdfGetLpcPortBaseName(WdfComponentDriverManager), L"\\UMDFCommunicationPorts");
    ok_eq_wstr(Factory->WdfGetLpcPortBaseName(WdfComponentHost), L"\\UMDFCommunicationPorts\\WUDF");
    ok_eq_wstr(Factory->WdfGetProcessManagementName(), L"\\UMDFCommunicationPorts\\ProcessManagement");

    /* No name means no directory, and that is not an error */
    ok_hex(Factory->WdfCreateHostProcessLpcObjectDirectory(NULL, &Directory), STATUS_SUCCESS);
    ok_eq_pointer(Directory, NULL);

    Status = Factory->GetPeriodicTimer(&Timer, 1, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    Status = Factory->GetPeriodicTimerCallbackPacket(&Packet, TestPeriodicCallback, &g_PeriodicHits);
    ok_hex(Status, STATUS_SUCCESS);

    if (Timer != NULL && Packet != NULL)
    {
        Timer->InstallCallbackPacket(Packet);
        ok(TestWaitAlertable(NULL, &g_PeriodicHits, 5000), "periodic packet never ran\n");
        Timer->UninstallCallbackPacket(Packet);
        Timer->FlushQueuedCallbackPacket();
        TestDrainApcs();
    }

    if (Packet != NULL)
        Packet->Release();

    if (Timer != NULL)
    {
        Timer->MarkForDelete();
        Timer->Release();
    }
}

static
VOID
TestReplyValidation(
    _In_ IUMDFLPC *Lpc)
{
    WUDFMESSAGE_REPLY_HEADER Reply;

    Reply.NtStatus = STATUS_SUCCESS;
    ok(Lpc->ValidateReplyMessage(&Reply, WudfMsg_Custom_Event, sizeof(Reply)), "valid reply rejected\n");
    ok(!Lpc->ValidateReplyMessage(&Reply, WudfMsg_Custom_Event, sizeof(Reply) * 2), "oversized reply accepted\n");
    ok(!Lpc->ValidateReplyMessage(&Reply, WudfMsg_Custom_Event, 2), "short reply accepted\n");
    ok(!Lpc->ValidateReplyMessage(&Reply, WudfMsg_Max, sizeof(Reply)), "reply to an unknown message accepted\n");
    ok(Lpc->ValidateReplyMessage(&Reply, WudfMsg_READ, 0x10), "largest READ reply rejected\n");

    Reply.NtStatus = STATUS_PENDING;
    ok(!Lpc->ValidateReplyMessage(&Reply, WudfMsg_Custom_Event, sizeof(Reply)), "pending reply accepted\n");
}

static TestServer *g_Server;

static
DWORD
WINAPI
TestServerThread(
    _In_ PVOID Parameter)
{
    IUMDFLPC *Lpc = (IUMDFLPC *)Parameter;

    while (!g_Server->m_Closed)
        Lpc->RetrieveMessage();

    return 0;
}

/* Sends a request nobody reads and expects the transport to time it out */
static
VOID
TestUnansweredRequest(
    _In_ IUMDFLPCInterface *Factory,
    _In_ IUMDFLPCCommPortInterface *Port)
{
    TEST_ASYNC_RESULT Result;
    IUMDFLPCMessage *Message = NULL;
    NTSTATUS Status;

    ZeroMemory(&Result, sizeof(Result));
    Result.Done = CreateEventW(NULL, TRUE, FALSE, NULL);

    Status = Factory->WdfGetLpcMessage(&Message, sizeof(TEST_LPC_REQUEST), sizeof(WUDFMESSAGE_REPLY_HEADER),
                                       Port, 0, 0, NULL, TRUE);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        CloseHandle(Result.Done);
        return;
    }

    Result.Message = Message;
    TestPrepareRequest(Message, TEST_COMMAND_UNREAD, 0);

    Status = Message->Send(TestAsyncReply, &Result, 1, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        /* The expiry timer is an APC on this thread */
        ok(TestWaitAlertable(Result.Done, NULL, 15000), "timed out request was never completed\n");
        TestDrainApcs();

        ok_eq_long(Result.Calls, 1L);
        ok_hex(Result.ReplyStatus, STATUS_DRIVER_PROCESS_TERMINATED);
        ok_eq_size(Result.ReplyCb, sizeof(WUDFMESSAGE_REPLY_HEADER));
        ok(Result.HadProblem, "no problem record for a timed out request\n");
        if (Result.HadProblem)
        {
            ok_eq_int(Result.Problem.ProblemCode, WudfProblem_Timeout);
            ok_eq_int(Result.Problem.Detector, WdfComponentReflector);
            ok_hex(Result.Problem.ExitCode, WdfHostExit_CodeUnknown);
            ok_eq_int(Result.Problem.Operation, WudfOperation_Invalid);
            ok_hex(Result.Problem.Status, (NTSTATUS)-1);
        }
    }

    Message->Release();
    CloseHandle(Result.Done);
}

static
VOID
TestRunServer(VOID)
{
    WUDF_TEST_PLATFORM Test;
    IUMDFLPCInterface *Factory = NULL;
    IUMDFPlatformSecurity *Security = NULL;
    IUMDFLPC *Lpc = NULL;
    IUMDFLPCConnPortInterface *Listener = NULL;
    TestServer Server;
    PSID Sids[2] = { NULL, NULL };
    WCHAR PortName[MAX_PATH];
    WCHAR ReadyName[MAX_PATH];
    WCHAR DoneName[MAX_PATH];
    CHAR CommandLine[MAX_PATH * 2];
    CHAR ModulePath[MAX_PATH];
    STARTUPINFOA Startup;
    PROCESS_INFORMATION Child;
    HANDLE Ready = NULL;
    HANDLE Done = NULL;
    HANDLE Thread = NULL;
    HANDLE Waits[2];
    ULONG ProcessId = GetCurrentProcessId();
    NTSTATUS Status;

    if (!WudfTestLoadPlatform(&Test, WdfComponentTest, L"wudflpc_server"))
        return;

    g_Server = &Server;

    Status = Test.GetLpcInterface(&Factory);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        goto Exit;

    Server.m_Factory = Factory;
    TestFactory(Factory);

    Status = Factory->WdfGetLpc(&Lpc, WdfComponentReflector, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        goto Exit;

    TestReplyValidation(Lpc);

    Test.Platform->GetPlatformSecurity(&Security);
    if (Security != NULL)
    {
        Sids[0] = Security->AllocateWellKnownSid(WinWorldSid);
        Sids[1] = Security->AllocateWellKnownSid(WinLocalSystemSid);
    }

    TestFormatName(PortName, RTL_NUMBER_OF(PortName), TEST_PORT_FORMAT, ProcessId);
    Listener = Lpc->Listen(PortName, &Server, Sids, RTL_NUMBER_OF(Sids), TRUE, WUDF_LPC_MAX_MESSAGE_LENGTH);
    ok(Listener != NULL, "Listen on %ls failed\n", PortName);
    if (Listener == NULL)
        goto Exit;

    ok(Listener->GetPortHandle() != NULL, "listener has no handle\n");
    ok_eq_pointer(Listener->GetContext(), NULL);

    TestFormatName(ReadyName, RTL_NUMBER_OF(ReadyName), TEST_READY_FORMAT, ProcessId);
    TestFormatName(DoneName, RTL_NUMBER_OF(DoneName), TEST_DONE_FORMAT, ProcessId);
    Ready = CreateEventW(NULL, TRUE, FALSE, ReadyName);
    Done = CreateEventW(NULL, TRUE, FALSE, DoneName);
    ok(Ready != NULL && Done != NULL, "creating the handshake events failed\n");
    if (Ready == NULL || Done == NULL)
        goto Exit;

    Thread = CreateThread(NULL, 0, TestServerThread, Lpc, 0, NULL);
    ok(Thread != NULL, "CreateThread failed\n");
    if (Thread == NULL)
        goto Exit;

    GetModuleFileNameA(NULL, ModulePath, sizeof(ModulePath));
    StringCbPrintfA(CommandLine, sizeof(CommandLine), "\"%s\" wudflpc client %lu", ModulePath, ProcessId);
    ZeroMemory(&Startup, sizeof(Startup));
    Startup.cb = sizeof(Startup);
    if (!CreateProcessA(NULL, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Child))
    {
        ok(FALSE, "starting the client failed (%lu)\n", GetLastError());
        SetEvent(Done);
        goto Exit;
    }

    /* The client is connected and done with its own requests once Ready is set */
    Waits[0] = Ready;
    Waits[1] = Child.hProcess;
    ok_eq_ulong(WaitForMultipleObjects(2, Waits, FALSE, TEST_WAIT_MS), (ULONG)WAIT_OBJECT_0);

    ok_eq_long(Server.m_Connects, 1L);
    ok(Server.m_Port != NULL, "no client port\n");
    ok_eq_pointer(Server.m_ClientProcessId, ULongToHandle(Child.dwProcessId));
    ok_eq_int(Server.m_ConnectMode, UserMode);
    ok_eq_long(Server.m_Echoes, 1L);
    ok_eq_long(Server.m_FastReplies, 1L);
    ok_eq_long(Server.m_Ignored, 1L);
    ok_eq_long(Server.m_BadRequests, 0L);

    if (Server.m_Port != NULL && !Server.m_Closed)
    {
        /* The process id check was bypassed, so the port has no peer filter */
        ok_eq_pointer(Server.m_Port->PeerProcessId(), NULL);
        ok_eq_int(Server.m_Port->GetClientIdentifier(), ClientIdUmdfReflector);
        TestUnansweredRequest(Factory, Server.m_Port);
    }

    SetEvent(Done);
    wait_child_process(Child.hProcess);
    CloseHandle(Child.hThread);
    CloseHandle(Child.hProcess);

    /* The client going away closes the port, which ends the receive loop */
    if (WaitForSingleObject(Thread, TEST_WAIT_MS) != WAIT_OBJECT_0)
    {
        ok(FALSE, "server thread did not see the port close\n");
        TerminateThread(Thread, 1);
    }
    ok(Server.m_Closed, "port close was not reported\n");

Exit:
    if (Thread != NULL)
        CloseHandle(Thread);

    if (Server.m_Port != NULL)
    {
        Server.m_Port->MarkForDelete();
        Server.m_Port->Release();
    }

    if (Listener != NULL)
    {
        Listener->MarkForDelete();
        Listener->Release();
    }

    if (Lpc != NULL)
        Lpc->Release();

    if (Security != NULL)
    {
        Security->FreeSid(Sids[0]);
        Security->FreeSid(Sids[1]);
        Security->Release();
    }

    if (Factory != NULL)
        Factory->Release();

    if (Ready != NULL)
        CloseHandle(Ready);

    if (Done != NULL)
        CloseHandle(Done);

    g_Server = NULL;
    WudfTestUnloadPlatform(&Test);
}

/* Client side */

class TestClient : public IUMDFLPCNotification
{
public:
    TestClient() : m_Calls(0) {}

    VOID
    STDMETHODCALLTYPE
    PortIsClosed(
        _In_ IUMDFLPCCommPortInterface *Port) override
    {
        UNREFERENCED_PARAMETER(Port);
        m_Calls++;
    }

    NTSTATUS
    STDMETHODCALLTYPE
    PortIsConnected(
        _In_ IUMDFLPCConnPortInterface *Listener,
        _In_ IUMDFLPCCommPortInterface *Port,
        _In_opt_ PVOID ConnectionData,
        _In_ MODE RequestorMode) override
    {
        UNREFERENCED_PARAMETER(Listener);
        UNREFERENCED_PARAMETER(Port);
        UNREFERENCED_PARAMETER(ConnectionData);
        UNREFERENCED_PARAMETER(RequestorMode);
        m_Calls++;
        return STATUS_UNSUCCESSFUL;
    }

    VOID
    STDMETHODCALLTYPE
    Message(
        _In_ IUMDFLPCPortInterface *Port,
        _In_ PPORT_MESSAGE Message,
        _In_ MODE RequestorMode,
        _In_ ULONG MessageId,
        _In_ PVOID Body,
        _In_ USHORT BodyCb,
        _In_opt_ PVOID ViewBase,
        _In_ SIZE_T ViewSize) override
    {
        UNREFERENCED_PARAMETER(Port);
        UNREFERENCED_PARAMETER(Message);
        UNREFERENCED_PARAMETER(RequestorMode);
        UNREFERENCED_PARAMETER(MessageId);
        UNREFERENCED_PARAMETER(Body);
        UNREFERENCED_PARAMETER(BodyCb);
        UNREFERENCED_PARAMETER(ViewBase);
        UNREFERENCED_PARAMETER(ViewSize);
        m_Calls++;
    }

    LONG m_Calls;
};

static
VOID
TestClientEcho(
    _In_ IUMDFLPCInterface *Factory,
    _In_ IUMDFLPC *Lpc,
    _In_ IUMDFLPCCommPortInterface *Port)
{
    IUMDFLPCMessage *Message = NULL;
    PWUDFMESSAGE_REPLY_HEADER Reply;
    LARGE_INTEGER Timeout;
    PUCHAR Data;
    SIZE_T Index;
    SIZE_T Mismatch = 0;
    NTSTATUS Status;

    Data = (PUCHAR)HeapAlloc(GetProcessHeap(), 0, TEST_DATA_SIZE);
    if (Data == NULL)
    {
        skip("no memory for the echo buffer\n");
        return;
    }

    Status = Factory->WdfGetLpcMessage(&Message, sizeof(TEST_LPC_REQUEST), sizeof(WUDFMESSAGE_REPLY_HEADER),
                                       Port, TEST_DATA_SIZE, TEST_DATA_SIZE, NULL, FALSE);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        HeapFree(GetProcessHeap(), 0, Data);
        return;
    }

    ok_eq_size(Message->GetMessageDataLength(), TEST_DATA_SIZE);
    ok_eq_size(Message->GetMessageReplyDataLength(), TEST_DATA_SIZE);

    for (Index = 0; Index < TEST_DATA_SIZE; Index++)
        Data[Index] = TestPatternByte(Index);

    Message->CopyMessageData(Data, TEST_DATA_SIZE, 0, TRUE);
    TestPrepareRequest(Message, TEST_COMMAND_ECHO, TEST_DATA_SIZE);

    Timeout.QuadPart = -100000000LL;
    Status = STATUS_UNSUCCESSFUL;
    Reply = Message->SendWait(Timeout, &Status);
    ok_hex(Status, STATUS_SUCCESS);
    ok(Reply != NULL, "echo got no reply\n");
    if (Reply != NULL)
    {
        ok_hex(Reply->NtStatus, STATUS_SUCCESS);
        ok(Lpc->ValidateReplyMessage(Reply, WudfMsg_Custom_Event, sizeof(*Reply)), "echo reply rejected\n");

        /* The server flipped the shared view in place */
        ZeroMemory(Data, TEST_DATA_SIZE);
        Message->CopyMessageData(Data, TEST_DATA_SIZE, 0, FALSE);
        for (Index = 0; Index < TEST_DATA_SIZE; Index++)
        {
            if (Data[Index] != (UCHAR)~TestPatternByte(Index))
                Mismatch++;
        }
        ok_eq_size(Mismatch, 0);
    }

    /* Dropping the view leaves a plain message behind */
    ok_hex(Message->ResetDataBuffer(0, 0), STATUS_SUCCESS);
    ok_eq_size(Message->GetMessageDataLength(), 0);
    ok_eq_size(Message->GetMessageReplyDataLength(), 0);

    Message->Release();
    HeapFree(GetProcessHeap(), 0, Data);
}

static
VOID
TestClientSimple(
    _In_ IUMDFLPCInterface *Factory,
    _In_ IUMDFLPCCommPortInterface *Port,
    _In_ ULONG Command,
    _In_ LONGLONG Timeout100ns,
    _In_ NTSTATUS ExpectedStatus,
    _In_ NTSTATUS ExpectedReply)
{
    IUMDFLPCMessage *Message = NULL;
    PWUDFMESSAGE_REPLY_HEADER Reply;
    LARGE_INTEGER Timeout;
    NTSTATUS Status;

    Status = Factory->WdfGetLpcMessage(&Message, sizeof(TEST_LPC_REQUEST), sizeof(WUDFMESSAGE_REPLY_HEADER),
                                       Port, 0, 0, NULL, FALSE);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    TestPrepareRequest(Message, Command, 0);

    Timeout.QuadPart = Timeout100ns;
    Status = STATUS_UNSUCCESSFUL;
    Reply = Message->SendWait(Timeout, &Status);
    ok_hex(Status, ExpectedStatus);

    /* The transport reports a wait that ran out as STATUS_IO_TIMEOUT */
    if (ExpectedStatus == STATUS_SUCCESS)
    {
        ok(Reply != NULL, "command %lu got no reply\n", Command);
        if (Reply != NULL)
            ok_hex(Reply->NtStatus, ExpectedReply);
    }
    else
    {
        ok_eq_pointer(Reply, NULL);
    }

    Message->Release();
}

static
VOID
TestRunClient(
    _In_ ULONG ServerProcessId)
{
    WUDF_TEST_PLATFORM Test;
    IUMDFLPCInterface *Factory = NULL;
    IUMDFLPC *Lpc = NULL;
    IUMDFLPCCommPortInterface *Port = NULL;
    IUMDFLPCMessage *Found = (IUMDFLPCMessage *)InvalidPointer;
    PVOID Ticket = InvalidPointer;
    TestClient Client;
    WCHAR PortName[MAX_PATH];
    WCHAR ReadyName[MAX_PATH];
    WCHAR DoneName[MAX_PATH];
    HANDLE Ready;
    HANDLE Done;
    NTSTATUS Status;

    TestFormatName(PortName, RTL_NUMBER_OF(PortName), TEST_PORT_FORMAT, ServerProcessId);
    TestFormatName(ReadyName, RTL_NUMBER_OF(ReadyName), TEST_READY_FORMAT, ServerProcessId);
    TestFormatName(DoneName, RTL_NUMBER_OF(DoneName), TEST_DONE_FORMAT, ServerProcessId);

    Ready = OpenEventW(EVENT_MODIFY_STATE | SYNCHRONIZE, FALSE, ReadyName);
    Done = OpenEventW(EVENT_MODIFY_STATE | SYNCHRONIZE, FALSE, DoneName);
    ok(Ready != NULL && Done != NULL, "opening the handshake events failed (%lu)\n", GetLastError());
    if (Ready == NULL || Done == NULL)
        return;

    if (!WudfTestLoadPlatform(&Test, WdfComponentTest, L"wudflpc_client"))
        goto Exit;

    Status = Test.GetLpcInterface(&Factory);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        goto Exit;

    Status = Factory->WdfGetLpc(&Lpc, WdfComponentHost, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        goto Exit;

    Status = Lpc->Connect(PortName, &Client, NULL, NULL, NULL, ClientIdUmdfReflector,
                          WUDF_LPC_MAX_MESSAGE_LENGTH, &Port);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        goto Exit;

    ok_eq_int(Port->GetClientIdentifier(), ClientIdUmdfReflector);
    ok_eq_pointer(Port->PeerProcessId(), NULL);
    ok_eq_pointer(Port->GetContext(), NULL);

    /* Nothing is in flight yet */
    ok(!Port->FindMessage(0, &Found, &Ticket), "found message id 0\n");
    ok_eq_pointer(Found, NULL);
    ok_eq_pointer(Ticket, NULL);

    TestClientEcho(Factory, Lpc, Port);
    TestClientSimple(Factory, Port, TEST_COMMAND_FAST, -100000000LL, STATUS_SUCCESS, TEST_FAST_STATUS);
    TestClientSimple(Factory, Port, TEST_COMMAND_IGNORE, -10000000LL, STATUS_IO_TIMEOUT, STATUS_SUCCESS);

    /* The server now sends a request this side never reads */
    SetEvent(Ready);
    ok_eq_ulong(WaitForSingleObject(Done, TEST_WAIT_MS), (ULONG)WAIT_OBJECT_0);

    ok_eq_long(Client.m_Calls, 0L);

Exit:
    SetEvent(Ready);

    if (Port != NULL)
    {
        Port->MarkForDelete();
        Port->Release();
    }

    if (Lpc != NULL)
        Lpc->Release();

    if (Factory != NULL)
        Factory->Release();

    WudfTestUnloadPlatform(&Test);
    CloseHandle(Ready);
    CloseHandle(Done);
}

START_TEST(wudflpc)
{
    char **Argv;
    int Argc;

    Argc = winetest_get_mainargs(&Argv);
    if (Argc >= 4 && strcmp(Argv[2], "client") == 0)
    {
        TestRunClient(strtoul(Argv[3], NULL, 10));
        return;
    }

    TestRunServer();
}
