/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "ws2_32.h"

static
SOCKET
DuplicateEndpoint(
    _In_ SOCKET Socket)
{
    WSAPROTOCOL_INFOW Info;

    if (WSADuplicateSocketW(Socket, GetCurrentProcessId(), &Info))
        return INVALID_SOCKET;

    return WSASocketW(FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO,
                      FROM_PROTOCOL_INFO, &Info, 0, 0);
}

static
VOID
TestInheritance(VOID)
{
    SOCKET Listener = INVALID_SOCKET, Client = INVALID_SOCKET;
    SOCKET Accepted = INVALID_SOCKET, Duplicate = INVALID_SOCKET;
    struct sockaddr_in Address = {0};
    INT Length = sizeof(Address);
    WCHAR Path[MAX_PATH], Command[MAX_PATH + 32];
    STARTUPINFOW Startup = {sizeof(Startup)};
    PROCESS_INFORMATION Process;
    DWORD Flags, Status;
    CHAR Value;

    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    Client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (Listener == INVALID_SOCKET || Client == INVALID_SOCKET ||
        bind(Listener, (struct sockaddr *)&Address, sizeof(Address)) ||
        getsockname(Listener, (struct sockaddr *)&Address, &Length) ||
        listen(Listener, 1) ||
        connect(Client, (struct sockaddr *)&Address, Length))
    {
        skip("Loopback unavailable, error %d\n", WSAGetLastError());
        goto Done;
    }

    Accepted = accept(Listener, NULL, NULL);
    ok(Accepted != INVALID_SOCKET, "accept failed %d\n", WSAGetLastError());
    if (Accepted == INVALID_SOCKET)
        goto Done;

    SetHandleInformation((HANDLE)Listener, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation((HANDLE)Client, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation((HANDLE)Accepted, HANDLE_FLAG_INHERIT, 0);
    Duplicate = DuplicateEndpoint(Accepted);
    ok(Duplicate != INVALID_SOCKET, "Duplicate failed %d\n", WSAGetLastError());
    if (Duplicate == INVALID_SOCKET)
        goto Done;

    Flags = 0;
    ok(GetHandleInformation((HANDLE)Duplicate, &Flags), "GetHandleInformation failed %lu\n", GetLastError());
    ok(Flags & HANDLE_FLAG_INHERIT, "Duplicate is not inheritable\n");
    if (!(Flags & HANDLE_FLAG_INHERIT))
        goto Done;

    ok(GetHandleInformation((HANDLE)Accepted, &Flags), "GetHandleInformation failed %lu\n", GetLastError());
    ok(!(Flags & HANDLE_FLAG_INHERIT), "Source socket inheritance changed\n");

    Startup.dwFlags = STARTF_USESTDHANDLES;
    Startup.hStdInput = (HANDLE)Duplicate;
    Startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    Startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    Status = GetModuleFileNameW(NULL, Path, ARRAYSIZE(Path));
    if (!Status || Status >= ARRAYSIZE(Path))
    {
        ok(0, "GetModuleFileName failed %lu\n", GetLastError());
        goto Done;
    }

    swprintf_s(Command, ARRAYSIZE(Command), L"\"%ls\" inherit child", Path);
    if (!CreateProcessW(Path, Command, NULL, NULL, TRUE, CREATE_SUSPENDED,
                        NULL, NULL, &Startup, &Process))
    {
        ok(0, "CreateProcess failed %lu\n", GetLastError());
        goto Done;
    }

    /* The child must be able to import the endpoint after both parent handles close. */
    closesocket(Duplicate);
    closesocket(Accepted);
    Duplicate = Accepted = INVALID_SOCKET;
    ResumeThread(Process.hThread);
    Status = 10000;
    setsockopt(Client, SOL_SOCKET, SO_RCVTIMEO, (char *)&Status, sizeof(Status));
    ok(recv(Client, &Value, 1, 0) == 1 && Value == 'x', "Missing child data\n");
    shutdown(Client, SD_SEND);
    Status = WaitForSingleObject(Process.hProcess, 15000);
    ok(Status == WAIT_OBJECT_0, "Child wait returned %lu\n", Status);
    if (Status != WAIT_OBJECT_0)
        TerminateProcess(Process.hProcess, 1);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);

Done:
    if (Duplicate != INVALID_SOCKET)
        closesocket(Duplicate);
    if (Accepted != INVALID_SOCKET)
        closesocket(Accepted);
    if (Client != INVALID_SOCKET)
        closesocket(Client);
    if (Listener != INVALID_SOCKET)
        closesocket(Listener);
}

START_TEST(inherit)
{
    WSADATA Data;
    char **Arguments;
    int Count = winetest_get_mainargs(&Arguments);

    if (WSAStartup(MAKEWORD(2, 2), &Data))
    {
        skip("Winsock startup failed\n");
        return;
    }

    if (Count >= 3 && !strcmp(Arguments[2], "child"))
    {
        SOCKET Socket = DuplicateEndpoint((SOCKET)GetStdHandle(STD_INPUT_HANDLE));

        ok(Socket != INVALID_SOCKET, "Child duplication failed %d\n", WSAGetLastError());
        if (Socket != INVALID_SOCKET)
        {
            CHAR Value;

            ok(send(Socket, "x", 1, 0) == 1, "send failed %d\n", WSAGetLastError());
            ok(recv(Socket, &Value, 1, 0) == 0, "Expected end of stream\n");
            closesocket(Socket);
            closesocket((SOCKET)GetStdHandle(STD_INPUT_HANDLE));
        }
    }
    else
        TestInheritance();

    WSACleanup();
}
