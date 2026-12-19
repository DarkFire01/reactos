/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later
 * PURPOSE:     Repeated Winsock connections
 */

#include "ws2_32.h"

static VOID
TestStreamConnect(
    _In_ BOOLEAN NonBlocking)
{
    SOCKET Listener, Client = INVALID_SOCKET;
    SOCKADDR_IN Address = {0};
    INT Size = sizeof(Address);
    INT Result, Error;
    ULONG Mode = 1;
    struct timeval Timeout = {5, 0};
    fd_set Writable;

    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok(Listener != INVALID_SOCKET, "socket failed: %d\n", WSAGetLastError());
    if (Listener == INVALID_SOCKET)
        return;

    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(Listener, (SOCKADDR *)&Address, Size) ||
        getsockname(Listener, (SOCKADDR *)&Address, &Size) ||
        listen(Listener, 1))
    {
        ok(0, "Listener setup failed: %d\n", WSAGetLastError());
        goto Cleanup;
    }

    Client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (Client == INVALID_SOCKET || (NonBlocking && ioctlsocket(Client, FIONBIO, &Mode)))
    {
        ok(0, "Client setup failed: %d\n", WSAGetLastError());
        goto Cleanup;
    }

    Result = WSAConnect(Client, (SOCKADDR *)&Address, Size, NULL, NULL, NULL, NULL);
    if (Result == SOCKET_ERROR)
    {
        Error = WSAGetLastError();
        if (!NonBlocking || Error != WSAEWOULDBLOCK)
        {
            ok(0, "Initial connect failed: %d\n", Error);
            goto Cleanup;
        }

        FD_ZERO(&Writable);
        FD_SET(Client, &Writable);
        Result = select(0, NULL, &Writable, NULL, &Timeout);
        ok_int(Result, 1);
        if (Result != 1)
            goto Cleanup;
    }

    Result = WSAConnect(Client, (SOCKADDR *)&Address, Size, NULL, NULL, NULL, NULL);
    Error = WSAGetLastError();
    ok_int(Result, SOCKET_ERROR);
    ok_int(Error, WSAEISCONN);

Cleanup:
    if (Client != INVALID_SOCKET)
        closesocket(Client);
    closesocket(Listener);
}

START_TEST(WSAConnect)
{
    WSADATA Data;
    SOCKET Datagram;
    SOCKADDR_IN Address = {0};
    INT Result;

    Result = WSAStartup(MAKEWORD(2, 2), &Data);
    ok_int(Result, 0);
    if (Result)
        return;

    TestStreamConnect(FALSE);
    TestStreamConnect(TRUE);

    Datagram = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    ok(Datagram != INVALID_SOCKET, "socket failed: %d\n", WSAGetLastError());
    if (Datagram != INVALID_SOCKET)
    {
        Address.sin_family = AF_INET;
        Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        Address.sin_port = htons(1234);
        ok_int(WSAConnect(Datagram, (SOCKADDR *)&Address, sizeof(Address), NULL, NULL, NULL, NULL), 0);
        Address.sin_port = htons(1235);
        ok_int(WSAConnect(Datagram, (SOCKADDR *)&Address, sizeof(Address), NULL, NULL, NULL, NULL), 0);
        closesocket(Datagram);
    }

    WSACleanup();
}
