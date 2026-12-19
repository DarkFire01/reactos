/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1+
 * PURPOSE:     Test socket polling with a separate completion event
 */

#include "precomp.h"

C_ASSERT(FIELD_OFFSET(AFD_POLL_INFO, Exclusive) == 12);
C_ASSERT(FIELD_OFFSET(AFD_POLL_INFO, Handles) == 16);
#ifdef _WIN64
C_ASSERT(sizeof(AFD_POLL_INFO) == 32);
#endif

START_TEST(poll)
{
    WSADATA Data;
    SOCKET Receiver = INVALID_SOCKET, Sender = INVALID_SOCKET;
    struct sockaddr_in Address = {0};
    INT Length = sizeof(Address);
    AFD_POLL_INFO Request = {0};
    const ULONG PollSize = FIELD_OFFSET(AFD_POLL_INFO, Handles) + sizeof(AFD_HANDLE);
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS Status;
    HANDLE Event;
    DWORD Wait;
    INT Result;

    Result = WSAStartup(MAKEWORD(2, 2), &Data);
    ok(Result == 0, "WSAStartup failed with %d\n", Result);
    if (Result)
        return;

    Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    ok(Event != NULL, "CreateEvent failed with %lu\n", GetLastError());
    if (!Event)
        goto Cleanup;

    Receiver = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    Sender = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    ok(Receiver != INVALID_SOCKET && Sender != INVALID_SOCKET,
       "socket failed with %d\n", WSAGetLastError());
    if (Receiver == INVALID_SOCKET || Sender == INVALID_SOCKET)
        goto Cleanup;

    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Result = bind(Receiver, (struct sockaddr *)&Address, sizeof(Address));
    ok(Result == 0, "bind failed with %d\n", WSAGetLastError());
    if (Result)
        goto Cleanup;
    Result = getsockname(Receiver, (struct sockaddr *)&Address, &Length);
    ok(Result == 0, "getsockname failed with %d\n", WSAGetLastError());
    if (Result)
        goto Cleanup;

    Request.HandleCount = 1;
    Request.Timeout.QuadPart = -50000000;
    Request.Handles[0].Handle = Receiver;
    Request.Handles[0].Events = AFD_EVENT_RECEIVE;
    Status = NtDeviceIoControlFile((HANDLE)Receiver, Event, NULL, NULL, &IoStatus,
                                   IOCTL_AFD_SELECT, &Request, PollSize,
                                   &Request, PollSize);
    ok(Status == STATUS_PENDING, "Expected a pending read poll, got %lx\n", Status);
    if (Status != STATUS_PENDING)
        goto Cleanup;

    Result = sendto(Sender, "a", 1, 0, (struct sockaddr *)&Address, sizeof(Address));
    ok(Result == 1, "sendto failed with %d\n", WSAGetLastError());
    Wait = WaitForSingleObject(Event, 7000);
    ok(Wait == WAIT_OBJECT_0, "Poll wait returned %lu\n", Wait);
    if (Wait != WAIT_OBJECT_0)
        goto Cleanup;

    ok(IoStatus.Status == STATUS_SUCCESS, "Poll returned %lx\n", IoStatus.Status);
    ok(IoStatus.Information == PollSize, "Got %Iu bytes\n", IoStatus.Information);
    ok(Request.HandleCount == 1, "Got %lu sockets\n", Request.HandleCount);
    ok(Request.Handles[0].Handle == Receiver, "Unexpected socket\n");
    ok(Request.Handles[0].Events == AFD_EVENT_RECEIVE, "Got events %lx\n", Request.Handles[0].Events);
    ok(Request.Handles[0].Status == STATUS_SUCCESS, "Got status %lx\n", Request.Handles[0].Status);

Cleanup:
    if (Sender != INVALID_SOCKET)
        closesocket(Sender);
    if (Receiver != INVALID_SOCKET)
        closesocket(Receiver);
    if (Event)
        CloseHandle(Event);
    WSACleanup();
}
