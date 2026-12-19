/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Client data, remote address and listeners served by TermService
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H

#include <apitest.h>
#include <winuser.h>
#include <wtsapi32.h>
#include <winsta_undoc.h>

#define LISTENER_ID_BASE 0x10000

BOOLEAN
WINAPI
WinStationNameFromLogonIdW(
    _In_opt_ HANDLE hServer,
    _In_ ULONG SessionId,
    _Out_writes_(WINSTATIONNAME_LENGTH + 1) PWSTR WinStationName);

static
BOOLEAN
IsRemoteSession(VOID)
{
    return GetSystemMetrics(SM_REMOTESESSION) != 0;
}

static
VOID
TestClientData(VOID)
{
    WINSTATIONCLIENTW Client;
    ULONG Length = 0;
    BOOLEAN Result;

    FillMemory(&Client, sizeof(Client), 0xCC);
    Result = WinStationQueryInformationW(SERVERNAME_CURRENT,
                                         LOGONID_CURRENT,
                                         WinStationClient,
                                         &Client,
                                         sizeof(Client),
                                         &Length);
    ok(Result, "WinStationClient failed, %lu\n", GetLastError());
    if (!Result)
        return;

    ok(Length == sizeof(Client), "Length is %lu\n", Length);
    if (!IsRemoteSession())
    {
        ok(Client.ProtocolType == PROTOCOL_CONSOLE, "ProtocolType is %u\n", Client.ProtocolType);
        ok(Client.ClientName[0] == UNICODE_NULL, "ClientName is %S\n", Client.ClientName);
    }
    else
    {
        ok(Client.ProtocolType == PROTOCOL_RDP, "ProtocolType is %u\n", Client.ProtocolType);
    }

    ok(Client.Password[0] == UNICODE_NULL, "the password came back\n");
}

static
VOID
TestRemoteAddress(VOID)
{
    BYTE Buffer[sizeof(WINSTATIONREMOTEADDRESS) * 2];
    ULONG Length = 0;
    BOOLEAN Result;

    /* The buffer must be exactly one WINSTATIONREMOTEADDRESS */
    SetLastError(0xDEADBEEF);
    Result = WinStationQueryInformationW(SERVERNAME_CURRENT,
                                         LOGONID_CURRENT,
                                         WinStationRemoteAddress,
                                         Buffer,
                                         sizeof(Buffer),
                                         &Length);
    ok(!Result, "a large buffer was accepted\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "error is %lu\n", GetLastError());

    SetLastError(0xDEADBEEF);
    Result = WinStationQueryInformationW(SERVERNAME_CURRENT,
                                         LOGONID_CURRENT,
                                         WinStationRemoteAddress,
                                         Buffer,
                                         sizeof(WINSTATIONREMOTEADDRESS) - 1,
                                         &Length);
    ok(!Result, "a short buffer was accepted\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "error is %lu\n", GetLastError());
}

static
VOID
TestWtsClientClasses(VOID)
{
    PWTS_CLIENT_ADDRESS Address = NULL;
    PWTS_CLIENT_DISPLAY Display = NULL;
    PUSHORT Protocol = NULL;
    PWSTR Name = NULL;
    DWORD Bytes = 0;

    if (WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE,
                                    WTS_CURRENT_SESSION,
                                    WTSClientProtocolType,
                                    (LPWSTR *)&Protocol,
                                    &Bytes))
    {
        ok(Bytes == sizeof(USHORT), "Bytes is %lu\n", Bytes);
        ok(*Protocol == (IsRemoteSession() ? PROTOCOL_RDP : PROTOCOL_CONSOLE), "protocol is %u\n", *Protocol);
        WTSFreeMemory(Protocol);
    }
    else
    {
        ok(0, "WTSClientProtocolType failed, %lu\n", GetLastError());
    }

    Bytes = 0;
    if (WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE,
                                    WTS_CURRENT_SESSION,
                                    WTSClientDisplay,
                                    (LPWSTR *)&Display,
                                    &Bytes))
    {
        ok(Bytes == sizeof(*Display), "Bytes is %lu\n", Bytes);
        WTSFreeMemory(Display);
    }
    else
    {
        ok(0, "WTSClientDisplay failed, %lu\n", GetLastError());
    }

    Bytes = 0;
    if (WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE,
                                    WTS_CURRENT_SESSION,
                                    WTSClientAddress,
                                    (LPWSTR *)&Address,
                                    &Bytes))
    {
        ok(Bytes == sizeof(*Address), "Bytes is %lu\n", Bytes);
        WTSFreeMemory(Address);
    }
    else
    {
        ok(0, "WTSClientAddress failed, %lu\n", GetLastError());
    }

    Bytes = 0;
    if (WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE,
                                    WTS_CURRENT_SESSION,
                                    WTSClientName,
                                    &Name,
                                    &Bytes))
    {
        ok(Bytes == (wcslen(Name) + 1) * sizeof(WCHAR), "Bytes is %lu\n", Bytes);
        WTSFreeMemory(Name);
    }
    else
    {
        ok(0, "WTSClientName failed, %lu\n", GetLastError());
    }
}

static
VOID
TestListener(
    _In_ const SESSIONIDW *Entry)
{
    WCHAR Name[WINSTATIONNAME_LENGTH + 1];
    WINSTATIONINFORMATION Information;
    WINSTATIONCLIENTW Client;
    ULONG Length = 0;
    BOOLEAN Result;

    ok(Entry->State == State_Listen || Entry->State == State_Down,
       "listener %S is in state %d\n", Entry->WinStationName, Entry->State);

    RtlZeroMemory(Name, sizeof(Name));
    Result = WinStationNameFromLogonIdW(SERVERNAME_CURRENT, Entry->SessionId, Name);
    ok(Result, "WinStationNameFromLogonIdW failed, %lu\n", GetLastError());
    if (Result)
        ok(!wcscmp(Name, Entry->WinStationName), "name is %S, not %S\n", Name, Entry->WinStationName);

    Result = WinStationQueryInformationW(SERVERNAME_CURRENT,
                                         Entry->SessionId,
                                         WinStationInformation,
                                         &Information,
                                         sizeof(Information),
                                         &Length);
    ok(Result, "WinStationInformation failed, %lu\n", GetLastError());
    if (Result)
    {
        ok(Length == sizeof(Information), "Length is %lu\n", Length);
        ok(Information.ConnectState == Entry->State, "ConnectState is %d\n", Information.ConnectState);
        ok(!wcscmp(Information.WinStationName, Entry->WinStationName),
           "name is %S\n", Information.WinStationName);
    }

    /* Everything else about a listener reads as zero */
    FillMemory(&Client, sizeof(Client), 0xCC);
    Result = WinStationQueryInformationW(SERVERNAME_CURRENT,
                                         Entry->SessionId,
                                         WinStationClient,
                                         &Client,
                                         sizeof(Client),
                                         &Length);
    ok(Result, "WinStationClient failed, %lu\n", GetLastError());
    if (Result)
        ok(Client.ClientName[0] == UNICODE_NULL && Client.ProtocolType == 0, "client data is not zero\n");
}

static
VOID
TestListeners(VOID)
{
    PSESSIONIDW Ids = NULL;
    ULONG Count = 0, Index, Listeners = 0;

    if (!WinStationEnumerateW(SERVERNAME_CURRENT, &Ids, &Count))
    {
        skip("WinStationEnumerateW failed, %lu\n", GetLastError());
        return;
    }

    for (Index = 0; Index < Count; Index++)
    {
        if (Ids[Index].SessionId < LISTENER_ID_BASE)
        {
            ok(Listeners == 0, "session %lu follows a listener\n", Ids[Index].SessionId);
            continue;
        }

        Listeners++;
        TestListener(&Ids[Index]);
    }

    if (Listeners == 0)
        skip("TermService has no listeners\n");

    WinStationFreeMemory(Ids);
}

START_TEST(RemoteClient)
{
    TestClientData();
    TestRemoteAddress();
    TestWtsClientClasses();
    TestListeners();
}
