/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Starts WUDFHost.exe by hand and talks to its four ports
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wudftest.h"

#include <ndk/exfuncs.h>

#define TEST_PORT_DIRECTORY L"\\RPC Control"
#define TEST_PORT_FORMAT L"WudfHostTest%lu_%lu_%s"
#define TEST_START_WAIT_MS 10000
#define TEST_EXIT_WAIT_MS 10000

typedef enum _TEST_PORT
{
    TestPortIo,
    TestPortIoCancel,
    TestPortSystem,
    TestPortNonStateChanging,
    TestPortCount
} TEST_PORT;

static const struct
{
    PCWSTR Suffix;
    PCWSTR Switch;
} g_TestPorts[TestPortCount] =
{
    { L"Io", L"-IoEventPortName:" },
    { L"IoCancel", L"-IoCancelEventPortName:" },
    { L"System", L"-SystemEventPortName:" },
    { L"NonStateChanging", L"-NonStateChangingEventPortName:" },
};

typedef struct _TEST_HOST
{
    WCHAR ShortNames[TestPortCount][64];
    WCHAR FullNames[TestPortCount][MAX_PATH];
    PROCESS_INFORMATION Process;
} TEST_HOST, *PTEST_HOST;

/* Request bodies the host routes to its common handler or to cancel */
typedef struct _TEST_REMOVE_REQUEST
{
    WUDFMESSAGE_HEADER Header;
    UCHAR Padding[0x10 - sizeof(WUDFMESSAGE_HEADER)];
} TEST_REMOVE_REQUEST;

typedef struct _TEST_CANCEL_REQUEST
{
    WUDFMESSAGE_HEADER Header;
    UCHAR Padding[0x38 - sizeof(WUDFMESSAGE_HEADER)];
} TEST_CANCEL_REQUEST;

typedef struct _TEST_EXIT_REQUEST
{
    WUDFMESSAGE_HEADER Header;
} TEST_EXIT_REQUEST;

C_ASSERT(sizeof(TEST_REMOVE_REQUEST) == 0x10);
C_ASSERT(sizeof(TEST_CANCEL_REQUEST) == 0x38);

/* Device stack messages as the reflector lays them out on x64 */
typedef struct _TEST_STATUS_BLOCK
{
    union
    {
        NTSTATUS Status;
        PVOID Pointer;
    };
    ULONG_PTR Information;
} TEST_STATUS_BLOCK;

typedef struct _TEST_CREATE_STACK_REQUEST
{
    WUDFMESSAGE_HEADER Header;
    ULONG DebugModeFlags;
    UCHAR IsLegacyStack;
    USHORT MarshallersNeeded;
} TEST_CREATE_STACK_REQUEST;

typedef struct _TEST_CREATE_STACK_REPLY
{
    NTSTATUS Status;
    PVOID DevnodeContext;
} TEST_CREATE_STACK_REPLY;

typedef struct _TEST_IRP_REQUEST
{
    WUDFMESSAGE_HEADER Header;
    PVOID Irp;
    PVOID DevnodeContext;
    TEST_STATUS_BLOCK IoStatus;
    UCHAR MajorCode;
    UCHAR MinorCode;
    ULONG64 Parameters[8];
} TEST_IRP_REQUEST;

typedef struct _TEST_IRP_REPLY
{
    NTSTATUS Status;
    ULONG64 Information;
    ULONG64 Parameters[8];
    ULONG IrpHandling;
    PVOID CompletionContext;
} TEST_IRP_REPLY;

typedef struct _TEST_COMPLETION_REQUEST
{
    WUDFMESSAGE_HEADER Header;
    PVOID CompletionContext;
    TEST_STATUS_BLOCK IoStatus;
    ULONG64 Parameters[8];
} TEST_COMPLETION_REQUEST;

typedef struct _TEST_COMPLETION_REPLY
{
    NTSTATUS Status;
    ULONG64 Information;
    ULONG64 Parameters[8];
} TEST_COMPLETION_REPLY;

typedef struct _TEST_CLOSE_STACK_REQUEST
{
    WUDFMESSAGE_HEADER Header;
    PVOID DevnodeContext;
} TEST_CLOSE_STACK_REQUEST;

#ifdef _WIN64
C_ASSERT(sizeof(TEST_CREATE_STACK_REQUEST) == 0x0C);
C_ASSERT(sizeof(TEST_CREATE_STACK_REPLY) == 0x10);
C_ASSERT(sizeof(TEST_IRP_REQUEST) == 0x70);
C_ASSERT(sizeof(TEST_IRP_REPLY) == 0x60);
C_ASSERT(sizeof(TEST_COMPLETION_REQUEST) == 0x60);
C_ASSERT(sizeof(TEST_COMPLETION_REPLY) == 0x50);
C_ASSERT(sizeof(TEST_CLOSE_STACK_REQUEST) == 0x10);
#endif

#define TEST_IRP_MJ_PNP 0x1B
#define TEST_IRP_MN_START_DEVICE 0x00
#define TEST_IRP_HANDLING_FORWARD 1

static WCHAR g_HostPath[MAX_PATH];
static ULONG g_HostRun;

class TestHostClient : public IUMDFLPCNotification
{
public:
    TestHostClient() : m_Closed(0), m_Unexpected(0) {}

    VOID
    STDMETHODCALLTYPE
    PortIsClosed(
        _In_ IUMDFLPCCommPortInterface *Port) override
    {
        UNREFERENCED_PARAMETER(Port);
        InterlockedIncrement(&m_Closed);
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
        InterlockedIncrement(&m_Unexpected);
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
        InterlockedIncrement(&m_Unexpected);
    }

    volatile LONG m_Closed;
    volatile LONG m_Unexpected;
};

static
BOOLEAN
TestIsLocalSystem(VOID)
{
    BYTE Sid[SECURITY_MAX_SID_SIZE];
    DWORD SidCb = sizeof(Sid);
    BOOL Member = FALSE;

    if (!CreateWellKnownSid(WinLocalSystemSid, NULL, Sid, &SidCb))
        return FALSE;

    if (!CheckTokenMembership(NULL, Sid, &Member))
        return FALSE;

    return Member != FALSE;
}

static
VOID
TestFormatGuid(
    _Out_writes_(Cch) PWSTR Buffer,
    _In_ SIZE_T Cch,
    _In_ BOOLEAN Braces)
{
    WCHAR Text[40];
    GUID Guid;

    CoCreateGuid(&Guid);
    StringFromGUID2(Guid, Text, RTL_NUMBER_OF(Text));

    /* The host feeds LifetimeId to UuidFromStringW, which takes no braces */
    if (Braces)
    {
        StringCchCopyW(Buffer, Cch, Text);
    }
    else
    {
        StringCchCopyNW(Buffer, Cch, Text + 1, wcslen(Text) - 2);
    }
}

static
BOOLEAN
TestStartHost(
    _Out_ PTEST_HOST Host,
    _In_opt_ PCWSTR LifetimeOverride)
{
    STARTUPINFOW Startup;
    WCHAR HostGuid[40];
    WCHAR LifetimeId[40];
    WCHAR Argument[MAX_PATH];
    PWSTR CommandLine;
    SIZE_T CommandCch = 4096;
    ULONG Index;

    ZeroMemory(Host, sizeof(*Host));

    CommandLine = (PWSTR)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, CommandCch * sizeof(WCHAR));
    if (CommandLine == NULL)
    {
        skip("no memory for the command line\n");
        return FALSE;
    }

    g_HostRun++;
    TestFormatGuid(HostGuid, RTL_NUMBER_OF(HostGuid), TRUE);
    TestFormatGuid(LifetimeId, RTL_NUMBER_OF(LifetimeId), FALSE);
    if (LifetimeOverride != NULL)
        StringCchCopyW(LifetimeId, RTL_NUMBER_OF(LifetimeId), LifetimeOverride);

    StringCchPrintfW(CommandLine, CommandCch, L"\"%s\" \"-HostGUID:%s\"", g_HostPath, HostGuid);
    for (Index = 0; Index < TestPortCount; Index++)
    {
        StringCchPrintfW(Host->ShortNames[Index],
                         RTL_NUMBER_OF(Host->ShortNames[Index]),
                         TEST_PORT_FORMAT,
                         GetCurrentProcessId(),
                         g_HostRun,
                         g_TestPorts[Index].Suffix);
        StringCchPrintfW(Host->FullNames[Index],
                         RTL_NUMBER_OF(Host->FullNames[Index]),
                         L"%s\\%s",
                         TEST_PORT_DIRECTORY,
                         Host->ShortNames[Index]);
        StringCchPrintfW(Argument, RTL_NUMBER_OF(Argument), L" \"%s%s\"", g_TestPorts[Index].Switch, Host->FullNames[Index]);
        StringCchCatW(CommandLine, CommandCch, Argument);
    }

    StringCchPrintfW(Argument, RTL_NUMBER_OF(Argument), L" -LifetimeId:%s -DeviceGroupId: -HostArg:0", LifetimeId);
    StringCchCatW(CommandLine, CommandCch, Argument);

    ZeroMemory(&Startup, sizeof(Startup));
    Startup.cb = sizeof(Startup);
    if (!CreateProcessW(g_HostPath, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Host->Process))
    {
        ok(FALSE, "starting %S failed (%lu)\n", g_HostPath, GetLastError());
        HeapFree(GetProcessHeap(), 0, CommandLine);
        return FALSE;
    }

    HeapFree(GetProcessHeap(), 0, CommandLine);
    return TRUE;
}

static
VOID
TestCloseHost(
    _Inout_ PTEST_HOST Host)
{
    if (Host->Process.hProcess == NULL)
        return;

    if (WaitForSingleObject(Host->Process.hProcess, 0) == WAIT_TIMEOUT)
    {
        TerminateProcess(Host->Process.hProcess, 1);
        WaitForSingleObject(Host->Process.hProcess, TEST_EXIT_WAIT_MS);
    }

    CloseHandle(Host->Process.hThread);
    CloseHandle(Host->Process.hProcess);
    ZeroMemory(&Host->Process, sizeof(Host->Process));
}

/* Returns how many of the host's ports exist as ALPC ports */
static
ULONG
TestCountPorts(
    _In_ PTEST_HOST Host,
    _Out_writes_(TestPortCount) BOOLEAN *Present)
{
    OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING Name;
    HANDLE Directory;
    ULONG_PTR Buffer[0x200 / sizeof(ULONG_PTR)];
    POBJECT_DIRECTORY_INFORMATION Entry = (POBJECT_DIRECTORY_INFORMATION)Buffer;
    BOOLEAN Restart = TRUE;
    ULONG Context = 0;
    ULONG Length;
    ULONG Count = 0;
    ULONG Index;
    NTSTATUS Status;

    for (Index = 0; Index < TestPortCount; Index++)
        Present[Index] = FALSE;

    RtlInitUnicodeString(&Name, TEST_PORT_DIRECTORY);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenDirectoryObject(&Directory, DIRECTORY_QUERY, &Attributes);
    if (!NT_SUCCESS(Status))
        return 0;

    for (;;)
    {
        Status = NtQueryDirectoryObject(Directory, Buffer, sizeof(Buffer), TRUE, Restart, &Context, &Length);
        if (!NT_SUCCESS(Status) || Status == STATUS_NO_MORE_ENTRIES)
            break;

        Restart = FALSE;
        for (Index = 0; Index < TestPortCount; Index++)
        {
            if (Entry->Name.Length != wcslen(Host->ShortNames[Index]) * sizeof(WCHAR) ||
                _wcsnicmp(Entry->Name.Buffer, Host->ShortNames[Index], Entry->Name.Length / sizeof(WCHAR)) != 0)
            {
                continue;
            }

            ok(Entry->TypeName.Length == sizeof(L"ALPC Port") - sizeof(WCHAR) &&
               _wcsnicmp(Entry->TypeName.Buffer, L"ALPC Port", Entry->TypeName.Length / sizeof(WCHAR)) == 0,
               "%S is a %.*S\n", Host->ShortNames[Index], Entry->TypeName.Length / sizeof(WCHAR), Entry->TypeName.Buffer);
            Present[Index] = TRUE;
            Count++;
        }
    }

    NtClose(Directory);
    return Count;
}

/* SystemEvent is the host's last port, so its arrival means all four are up */
static
BOOLEAN
TestWaitForPorts(
    _In_ PTEST_HOST Host)
{
    BOOLEAN Present[TestPortCount];
    ULONG Delay = 10;
    ULONG Waited = 0;

    while (Waited < TEST_START_WAIT_MS)
    {
        TestCountPorts(Host, Present);
        if (Present[TestPortSystem])
            return TRUE;

        if (WaitForSingleObject(Host->Process.hProcess, Delay) == WAIT_OBJECT_0)
            return FALSE;

        Waited += Delay;
        Delay = min(Delay * 2, 500);
    }

    return FALSE;
}

static
NTSTATUS
TestConnect(
    _In_ IUMDFLPCInterface *Factory,
    _In_ PCWSTR PortName,
    _In_ TestHostClient *Client,
    _Out_ IUMDFLPC **Lpc,
    _Out_ IUMDFLPCCommPortInterface **Port)
{
    NTSTATUS Status;

    *Port = NULL;
    Status = Factory->WdfGetLpc(Lpc, WdfComponentReflector, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        *Lpc = NULL;
        return Status;
    }

    return (*Lpc)->Connect(PortName, Client, NULL, NULL, NULL, ClientIdUmdfReflector,
                           WUDF_LPC_MAX_MESSAGE_LENGTH, Port);
}

static
VOID
TestDisconnect(
    _Inout_ IUMDFLPC **Lpc,
    _Inout_ IUMDFLPCCommPortInterface **Port)
{
    if (*Port != NULL)
    {
        (*Port)->MarkForDelete();
        (*Port)->Release();
        *Port = NULL;
    }

    if (*Lpc != NULL)
    {
        (*Lpc)->Release();
        *Lpc = NULL;
    }
}

/* The DACL a user mode reflector stand in needs to reach every port */
static
PSECURITY_DESCRIPTOR
TestBuildOpenDescriptor(VOID)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    PTOKEN_USER User;
    ULONG_PTR Buffer[(sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE) / sizeof(ULONG_PTR) + 1];
    PWSTR SidText = NULL;
    WCHAR Sddl[256];
    HANDLE Token;
    DWORD Length;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return NULL;

    User = (PTOKEN_USER)Buffer;
    if (GetTokenInformation(Token, TokenUser, User, sizeof(Buffer), &Length) &&
        ConvertSidToStringSidW(User->User.Sid, &SidText))
    {
        StringCchPrintfW(Sddl, RTL_NUMBER_OF(Sddl), L"D:(A;;GA;;;SY)(A;;GA;;;%s)", SidText);
        ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Descriptor, NULL);
        LocalFree(SidText);
    }

    CloseHandle(Token);
    return Descriptor;
}

static
BOOLEAN
TestUnicodeEquals(
    _In_ PCUNICODE_STRING String,
    _In_ PCWSTR Text)
{
    return String->Length == wcslen(Text) * sizeof(WCHAR) &&
           _wcsnicmp(String->Buffer, Text, String->Length / sizeof(WCHAR)) == 0;
}

/*
 * The host listens with an empty DACL on three ports and SY on SystemEvent,
 * so only the kernel reflector gets in. Borrow the host's own port handles
 * and open them up to this user.
 */
static
ULONG
TestOpenUpPorts(
    _In_ PTEST_HOST Host)
{
    PSYSTEM_HANDLE_INFORMATION_EX Handles = NULL;
    PSECURITY_DESCRIPTOR Descriptor;
    ULONG_PTR Query[0x400 / sizeof(ULONG_PTR)];
    POBJECT_TYPE_INFORMATION TypeInfo = (POBJECT_TYPE_INFORMATION)Query;
    POBJECT_NAME_INFORMATION NameInfo = (POBJECT_NAME_INFORMATION)Query;
    ULONG HandlesCb = 0x10000;
    ULONG Opened = 0;
    ULONG_PTR Index;
    ULONG Port;
    HANDLE Copy;
    NTSTATUS Status;

    Descriptor = TestBuildOpenDescriptor();
    ok(Descriptor != NULL, "building the open descriptor failed (%lu)\n", GetLastError());
    if (Descriptor == NULL)
        return 0;

    for (;;)
    {
        Handles = (PSYSTEM_HANDLE_INFORMATION_EX)HeapAlloc(GetProcessHeap(), 0, HandlesCb);
        if (Handles == NULL)
            break;

        Status = NtQuerySystemInformation(SystemExtendedHandleInformation, Handles, HandlesCb, NULL);
        if (Status != STATUS_INFO_LENGTH_MISMATCH)
            break;

        HeapFree(GetProcessHeap(), 0, Handles);
        Handles = NULL;
        HandlesCb *= 2;
    }

    ok(Handles != NULL && NT_SUCCESS(Status), "handle query failed (0x%lx)\n", Status);
    if (Handles == NULL || !NT_SUCCESS(Status))
        goto Exit;

    for (Index = 0; Index < Handles->NumberOfHandles; Index++)
    {
        if (Handles->Handles[Index].UniqueProcessId != Host->Process.dwProcessId)
            continue;

        if (!DuplicateHandle(Host->Process.hProcess,
                             (HANDLE)Handles->Handles[Index].HandleValue,
                             GetCurrentProcess(),
                             &Copy,
                             0,
                             FALSE,
                             DUPLICATE_SAME_ACCESS))
        {
            continue;
        }

        Status = NtQueryObject(Copy, ObjectTypeInformation, Query, sizeof(Query), NULL);
        if (NT_SUCCESS(Status) && TestUnicodeEquals(&TypeInfo->TypeName, L"ALPC Port"))
        {
            Status = NtQueryObject(Copy, ObjectNameInformation, Query, sizeof(Query), NULL);
            for (Port = 0; NT_SUCCESS(Status) && Port < TestPortCount; Port++)
            {
                if (!TestUnicodeEquals(&NameInfo->Name, Host->FullNames[Port]))
                    continue;

                Status = NtSetSecurityObject(Copy, DACL_SECURITY_INFORMATION, Descriptor);
                ok_hex(Status, STATUS_SUCCESS);
                if (NT_SUCCESS(Status))
                    Opened++;
                break;
            }
        }

        CloseHandle(Copy);
    }

Exit:
    if (Handles != NULL)
        HeapFree(GetProcessHeap(), 0, Handles);

    LocalFree(Descriptor);
    return Opened;
}

static
VOID
TestSendRequest(
    _In_ IUMDFLPCInterface *Factory,
    _In_ IUMDFLPCCommPortInterface *Port,
    _In_ WUDFMESSAGE Kind,
    _In_ SIZE_T BodyCb,
    _In_ NTSTATUS ExpectedReply)
{
    IUMDFLPCMessage *Message = NULL;
    PWUDFMESSAGE_HEADER Body;
    PWUDFMESSAGE_REPLY_HEADER Reply;
    LARGE_INTEGER Timeout;
    NTSTATUS Status;

    Status = Factory->WdfGetLpcMessage(&Message, BodyCb, sizeof(WUDFMESSAGE_REPLY_HEADER),
                                       Port, 0, 0, NULL, FALSE);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    Body = (PWUDFMESSAGE_HEADER)Message->MessageBody(BodyCb);
    ZeroMemory(Body, BodyCb);
    Body->Message = Kind;

    Timeout.QuadPart = -100000000LL;
    Status = STATUS_UNSUCCESSFUL;
    Reply = Message->SendWait(Timeout, &Status);
    ok(Status == STATUS_SUCCESS, "message 0x%x: send returned 0x%lx\n", Kind, Status);
    ok(Reply != NULL, "message 0x%x got no reply\n", Kind);
    if (Reply != NULL)
        ok(Reply->NtStatus == ExpectedReply, "message 0x%x: reply 0x%lx, expected 0x%lx\n", Kind, Reply->NtStatus, ExpectedReply);

    Message->Release();
}

/* Sends a whole request and copies out a reply of the expected size */
static
BOOLEAN
TestSendForReply(
    _In_ IUMDFLPCInterface *Factory,
    _In_ IUMDFLPCCommPortInterface *Port,
    _In_reads_bytes_(BodyCb) const VOID *Request,
    _In_ SIZE_T BodyCb,
    _Out_writes_bytes_(ReplyCb) PVOID ReplyCopy,
    _In_ SIZE_T ReplyCb)
{
    IUMDFLPCMessage *Message = NULL;
    PWUDFMESSAGE_REPLY_HEADER Reply;
    LARGE_INTEGER Timeout;
    NTSTATUS Status;

    ZeroMemory(ReplyCopy, ReplyCb);

    Status = Factory->WdfGetLpcMessage(&Message, BodyCb, ReplyCb, Port, 0, 0, NULL, FALSE);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return FALSE;

    CopyMemory(Message->MessageBody(BodyCb), Request, BodyCb);

    Timeout.QuadPart = -100000000LL;
    Status = STATUS_UNSUCCESSFUL;
    Reply = Message->SendWait(Timeout, &Status);
    ok(Status == STATUS_SUCCESS, "message 0x%x: send returned 0x%lx\n", ((PWUDFMESSAGE_HEADER)Request)->Message, Status);
    if (Reply != NULL)
        CopyMemory(ReplyCopy, Reply, ReplyCb);

    Message->Release();
    return (Reply != NULL);
}

/* With no driver to load the host still keeps stacks and answers for them */
static
VOID
TestDeviceStackMessages(
    _In_ IUMDFLPCInterface *Factory,
    _In_ IUMDFLPCCommPortInterface *Port)
{
    TEST_CREATE_STACK_REQUEST Create;
    TEST_CREATE_STACK_REPLY Created;
    TEST_IRP_REQUEST Irp;
    TEST_IRP_REPLY IrpReply;
    TEST_COMPLETION_REQUEST Done;
    TEST_COMPLETION_REPLY DoneReply;
    TEST_CLOSE_STACK_REQUEST Close;
    WUDFMESSAGE_REPLY_HEADER Closed;

    ZeroMemory(&Create, sizeof(Create));
    Create.Header.Message = WudfMsg_CREATE_DEVICE_STACK;
    if (!TestSendForReply(Factory, Port, &Create, sizeof(Create), &Created, sizeof(Created)))
        return;

    ok_hex(Created.Status, STATUS_SUCCESS);
    ok(Created.DevnodeContext != NULL, "no devnode context\n");

    /* Before ADD_DEVICE a request passes through untouched */
    ZeroMemory(&Irp, sizeof(Irp));
    Irp.Header.Message = WudfMsg_IRP;
    Irp.DevnodeContext = Created.DevnodeContext;
    Irp.IoStatus.Status = STATUS_NOT_SUPPORTED;
    Irp.MajorCode = TEST_IRP_MJ_PNP;
    Irp.MinorCode = TEST_IRP_MN_START_DEVICE;
    Irp.Parameters[0] = 0x1234;
    if (TestSendForReply(Factory, Port, &Irp, sizeof(Irp), &IrpReply, sizeof(IrpReply)))
    {
        ok_hex(IrpReply.Status, STATUS_SUCCESS);
        ok_eq_ulong(IrpReply.IrpHandling, (ULONG)TEST_IRP_HANDLING_FORWARD);
        ok(IrpReply.CompletionContext == NULL, "completion context %p\n", IrpReply.CompletionContext);
        ok(IrpReply.Parameters[0] == 0, "parameters were kept\n");
    }

    /* The lower stack's answer goes back unchanged */
    ZeroMemory(&Done, sizeof(Done));
    Done.Header.Message = WudfMsg_IRP_Completion;
    Done.CompletionContext = Created.DevnodeContext;
    Done.IoStatus.Status = STATUS_DEVICE_BUSY;
    Done.IoStatus.Information = 5;
    Done.Parameters[7] = 0x77;
    if (TestSendForReply(Factory, Port, &Done, sizeof(Done), &DoneReply, sizeof(DoneReply)))
    {
        ok_hex(DoneReply.Status, STATUS_DEVICE_BUSY);
        ok(DoneReply.Information == 5, "information %I64u\n", DoneReply.Information);
        ok(DoneReply.Parameters[7] == 0x77, "parameters were not echoed\n");
    }

    ZeroMemory(&Close, sizeof(Close));
    Close.Header.Message = WudfMsg_CLOSE_DEVICE_STACK;
    Close.DevnodeContext = Created.DevnodeContext;
    if (TestSendForReply(Factory, Port, &Close, sizeof(Close), &Closed, sizeof(Closed)))
        ok_hex(Closed.NtStatus, STATUS_SUCCESS);
}

static
VOID
TestHostPorts(
    _In_ IUMDFLPCInterface *Factory)
{
    TEST_HOST Host;
    TestHostClient Client;
    IUMDFLPC *Lpc[TestPortCount] = { NULL };
    IUMDFLPCCommPortInterface *Ports[TestPortCount] = { NULL };
    BOOLEAN Present[TestPortCount];
    BOOLEAN System = TestIsLocalSystem();
    DWORD ExitCode = STILL_ACTIVE;
    NTSTATUS Status;
    ULONG Index;

    if (!TestStartHost(&Host, NULL))
        return;

    ok(TestWaitForPorts(&Host), "the host never published SystemEvent\n");
    ok_eq_ulong(TestCountPorts(&Host, Present), (ULONG)TestPortCount);
    for (Index = 0; Index < TestPortCount; Index++)
        ok(Present[Index], "%S is missing\n", Host.ShortNames[Index]);

    /* Out of the box only the kernel, or LocalSystem on SystemEvent, may connect */
    for (Index = 0; Index < TestPortCount; Index++)
    {
        Status = TestConnect(Factory, Host.FullNames[Index], &Client, &Lpc[Index], &Ports[Index]);
        if (Index == TestPortSystem && System)
            ok_hex(Status, STATUS_SUCCESS);
        else
            ok_hex(Status, STATUS_ACCESS_DENIED);

        TestDisconnect(&Lpc[Index], &Ports[Index]);
    }

    ok_eq_ulong(TestOpenUpPorts(&Host), (ULONG)TestPortCount);

    for (Index = 0; Index < TestPortCount; Index++)
    {
        Status = TestConnect(Factory, Host.FullNames[Index], &Client, &Lpc[Index], &Ports[Index]);
        ok(Status == STATUS_SUCCESS, "connecting to %S returned 0x%lx\n", Host.ShortNames[Index], Status);
    }

    /* Messages without a handler of their own get STATUS_NOT_SUPPORTED */
    if (Ports[TestPortIo] != NULL)
        TestSendRequest(Factory, Ports[TestPortIo], WudfMsg_COMPANION_REMOVE, sizeof(TEST_REMOVE_REQUEST), STATUS_NOT_SUPPORTED);

    /* Cancelling a request the host never saw asks the reflector to retry */
    if (Ports[TestPortIoCancel] != NULL)
        TestSendRequest(Factory, Ports[TestPortIoCancel], WudfMsg_Cancel, sizeof(TEST_CANCEL_REQUEST), STATUS_RETRY);

    if (Ports[TestPortSystem] != NULL)
        TestDeviceStackMessages(Factory, Ports[TestPortSystem]);

    if (Ports[TestPortSystem] != NULL)
        TestSendRequest(Factory, Ports[TestPortSystem], WudfMsg_ExitProcess, sizeof(TEST_EXIT_REQUEST), STATUS_SUCCESS);

    ok_eq_ulong(WaitForSingleObject(Host.Process.hProcess, TEST_EXIT_WAIT_MS), (ULONG)WAIT_OBJECT_0);
    GetExitCodeProcess(Host.Process.hProcess, &ExitCode);
    ok_eq_ulong(ExitCode, 0UL);

    for (Index = 0; Index < TestPortCount; Index++)
        TestDisconnect(&Lpc[Index], &Ports[Index]);

    ok_eq_long(Client.m_Unexpected, 0L);
    TestCountPorts(&Host, Present);
    for (Index = 0; Index < TestPortCount; Index++)
        ok(!Present[Index], "%S outlived the host\n", Host.ShortNames[Index]);

    TestCloseHost(&Host);
}

/* A LifetimeId UuidFromStringW rejects stops the host before it listens */
static
VOID
TestBadLifetimeId(VOID)
{
    TEST_HOST Host;
    BOOLEAN Present[TestPortCount];
    DWORD ExitCode = STILL_ACTIVE;

    if (!TestStartHost(&Host, L"{11111111-2222-3333-4444-555555555555}"))
        return;

    ok_eq_ulong(WaitForSingleObject(Host.Process.hProcess, TEST_EXIT_WAIT_MS), (ULONG)WAIT_OBJECT_0);
    GetExitCodeProcess(Host.Process.hProcess, &ExitCode);

    /* Windows faults in its own cleanup here, on an IRP table it never set up */
    ok(ExitCode == 0 || ExitCode == (DWORD)STATUS_ACCESS_VIOLATION, "exit code 0x%lx\n", ExitCode);
    if (ExitCode != 0)
        trace("host exited with 0x%lx\n", ExitCode);

    ok_eq_ulong(TestCountPorts(&Host, Present), 0UL);
    TestCloseHost(&Host);
}

START_TEST(wudfhost)
{
    WUDF_TEST_PLATFORM Test;
    IUMDFLPCInterface *Factory = NULL;
    char **Argv;
    int Argc;
    NTSTATUS Status;

    Argc = winetest_get_mainargs(&Argv);
    if (Argc >= 3)
    {
        MultiByteToWideChar(CP_ACP, 0, Argv[2], -1, g_HostPath, RTL_NUMBER_OF(g_HostPath));
    }
    else
    {
        GetSystemDirectoryW(g_HostPath, RTL_NUMBER_OF(g_HostPath));
        StringCchCatW(g_HostPath, RTL_NUMBER_OF(g_HostPath), L"\\WUDFHost.exe");
    }

    if (GetFileAttributesW(g_HostPath) == INVALID_FILE_ATTRIBUTES)
    {
        skip("%S not found\n", g_HostPath);
        return;
    }

    if (!WudfTestLoadPlatform(&Test, WdfComponentTest, L"wudfhost_client"))
        return;

    Status = Test.GetLpcInterface(&Factory);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        TestHostPorts(Factory);
        TestBadLifetimeId();
        Factory->Release();
    }

    WudfTestUnloadPlatform(&Test);
}
