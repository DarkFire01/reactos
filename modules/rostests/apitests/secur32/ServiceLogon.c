/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Service logons of the built in NT AUTHORITY accounts
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <sddl.h>

typedef BOOL (WINAPI *PLOGON_USER_EX_EX_W)(LPWSTR, LPWSTR, LPWSTR, DWORD, DWORD,
                                           PTOKEN_GROUPS, PHANDLE, PSID *,
                                           PVOID *, LPDWORD, PQUOTA_LIMITS);

#define GROUP_ON (SE_GROUP_MANDATORY | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_ENABLED)

static PLOGON_USER_EX_EX_W pLogonUserExExW;

static
BOOL
CallerIsSystem(VOID)
{
    TOKEN_STATISTICS Statistics;
    HANDLE Token;
    DWORD Length;
    BOOL Result = FALSE;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return FALSE;

    if (GetTokenInformation(Token, TokenStatistics, &Statistics, sizeof(Statistics), &Length))
        Result = (Statistics.AuthenticationId.LowPart == 0x3E7 && Statistics.AuthenticationId.HighPart == 0);

    CloseHandle(Token);
    return Result;
}

/* Returns the attributes of Sid in the token, or MAXDWORD when it is missing */
static
DWORD
GroupAttributes(
    _In_ HANDLE Token,
    _In_ PCWSTR SidString)
{
    PTOKEN_GROUPS Groups;
    PSID Sid = NULL;
    DWORD Length = 0;
    DWORD Index;
    DWORD Attributes = MAXDWORD;

    if (!ConvertStringSidToSidW(SidString, &Sid))
        return MAXDWORD;

    GetTokenInformation(Token, TokenGroups, NULL, 0, &Length);
    Groups = HeapAlloc(GetProcessHeap(), 0, Length);
    if (Groups != NULL && GetTokenInformation(Token, TokenGroups, Groups, Length, &Length))
    {
        for (Index = 0; Index < Groups->GroupCount; Index++)
        {
            if (EqualSid(Groups->Groups[Index].Sid, Sid))
            {
                Attributes = Groups->Groups[Index].Attributes;
                break;
            }
        }
    }

    HeapFree(GetProcessHeap(), 0, Groups);
    LocalFree(Sid);
    return Attributes;
}

static
VOID
CheckUser(
    _In_ HANDLE Token,
    _In_ PCWSTR Expected,
    _In_ ULONG LogonIdLow)
{
    TOKEN_STATISTICS Statistics;
    UCHAR Buffer[SECURITY_MAX_SID_SIZE + sizeof(TOKEN_USER)];
    PTOKEN_USER User = (PTOKEN_USER)Buffer;
    PWSTR SidString = NULL;
    DWORD Length;

    ok(GetTokenInformation(Token, TokenUser, Buffer, sizeof(Buffer), &Length), "TokenUser failed %lu\n", GetLastError());
    if (ConvertSidToStringSidW(User->User.Sid, &SidString))
    {
        ok(_wcsicmp(SidString, Expected) == 0, "User %S, expected %S\n", SidString, Expected);
        LocalFree(SidString);
    }

    ok(GetTokenInformation(Token, TokenStatistics, &Statistics, sizeof(Statistics), &Length), "TokenStatistics failed\n");
    ok(Statistics.AuthenticationId.LowPart == LogonIdLow && Statistics.AuthenticationId.HighPart == 0,
       "Logon ID %lx:%lx, expected %lx\n",
       Statistics.AuthenticationId.HighPart, Statistics.AuthenticationId.LowPart, LogonIdLow);
    ok(Statistics.TokenType == TokenPrimary, "Token type %d\n", Statistics.TokenType);
}

static
VOID
TestAccount(
    _In_ PWSTR UserName,
    _In_ PCWSTR UserSid,
    _In_ ULONG LogonIdLow)
{
    struct
    {
        DWORD GroupCount;
        SID_AND_ATTRIBUTES Groups[4];
    } Groups;
    PSID ServiceA = NULL, ServiceB = NULL, Local = NULL, LogonSid = NULL;
    PSID ReturnedLogonSid = NULL;
    HANDLE Token = NULL;
    BOOL Result;

    ConvertStringSidToSidW(L"S-1-5-80-1-2-3-4-5", &ServiceA);
    ConvertStringSidToSidW(L"S-1-5-80-6-7-8-9-10", &ServiceB);
    ConvertStringSidToSidW(L"S-1-2-0", &Local);
    ConvertStringSidToSidW(L"S-1-5-5-0-424242", &LogonSid);
    if (!ServiceA || !ServiceB || !Local || !LogonSid)
    {
        skip("SID setup failed\n");
        goto Quit;
    }

    /* The starting service enabled, a co hosted one present but off */
    Groups.GroupCount = 4;
    Groups.Groups[0].Sid = ServiceA;
    Groups.Groups[0].Attributes = GROUP_ON | SE_GROUP_OWNER;
    Groups.Groups[1].Sid = ServiceB;
    Groups.Groups[1].Attributes = 0;
    Groups.Groups[2].Sid = Local;
    Groups.Groups[2].Attributes = GROUP_ON;
    Groups.Groups[3].Sid = LogonSid;
    Groups.Groups[3].Attributes = GROUP_ON | SE_GROUP_LOGON_ID;

    SetLastError(0xdeadbeef);
    Result = pLogonUserExExW(UserName, L"NT AUTHORITY", NULL, LOGON32_LOGON_SERVICE,
                             LOGON32_PROVIDER_DEFAULT, (PTOKEN_GROUPS)&Groups,
                             &Token, &ReturnedLogonSid, NULL, NULL, NULL);
    ok(Result, "%S logon failed %lu\n", UserName, GetLastError());
    if (!Result)
        goto Quit;

    CheckUser(Token, UserSid, LogonIdLow);
    ok(GroupAttributes(Token, L"S-1-5-80-1-2-3-4-5") == (GROUP_ON | SE_GROUP_OWNER),
       "%S: starting service attributes 0x%lx\n", UserName, GroupAttributes(Token, L"S-1-5-80-1-2-3-4-5"));
    ok(GroupAttributes(Token, L"S-1-5-80-6-7-8-9-10") == 0,
       "%S: co hosted service attributes 0x%lx\n", UserName, GroupAttributes(Token, L"S-1-5-80-6-7-8-9-10"));
    ok(GroupAttributes(Token, L"S-1-2-0") == GROUP_ON, "%S: LOCAL missing\n", UserName);
    ok(GroupAttributes(Token, L"S-1-5-5-0-424242") == (GROUP_ON | SE_GROUP_LOGON_ID), "%S: logon SID missing\n", UserName);
    ok(GroupAttributes(Token, L"S-1-5-6") != MAXDWORD, "%S: SERVICE missing\n", UserName);
    ok(GroupAttributes(Token, L"S-1-1-0") != MAXDWORD, "%S: Everyone missing\n", UserName);
    ok(GroupAttributes(Token, L"S-1-16-16384") != MAXDWORD, "%S: system label missing\n", UserName);
    ok(ReturnedLogonSid != NULL && EqualSid(ReturnedLogonSid, LogonSid), "%S: wrong logon SID returned\n", UserName);

    CloseHandle(Token);

Quit:
    if (ReturnedLogonSid)
        LocalFree(ReturnedLogonSid);
    LocalFree(ServiceA);
    LocalFree(ServiceB);
    LocalFree(Local);
    LocalFree(LogonSid);
}

START_TEST(ServiceLogon)
{
    HANDLE Token = NULL;
    BOOL Result;

    pLogonUserExExW = (PLOGON_USER_EX_EX_W)GetProcAddress(GetModuleHandleW(L"advapi32.dll"),
                                                          "LogonUserExExW");
    if (pLogonUserExExW == NULL)
    {
        skip("LogonUserExExW is missing\n");
        return;
    }

    if (!CallerIsSystem())
    {
        /* Only SYSTEM may log on the built in accounts */
        SetLastError(0xdeadbeef);
        Result = pLogonUserExExW(L"LocalService", L"NT AUTHORITY", NULL, LOGON32_LOGON_SERVICE,
                                 LOGON32_PROVIDER_DEFAULT, NULL, &Token, NULL, NULL, NULL, NULL);
        ok(!Result, "LocalService logon worked for a non SYSTEM caller\n");
        ok(GetLastError() == ERROR_ACCESS_DENIED, "Error %lu\n", GetLastError());
        if (Result)
            CloseHandle(Token);

        skip("Not running as SYSTEM\n");
        return;
    }

    TestAccount(L"SYSTEM", L"S-1-5-18", 0x3E7);
    TestAccount(L"LocalService", L"S-1-5-19", 0x3E5);
    TestAccount(L"NetworkService", L"S-1-5-20", 0x3E4);
    TestAccount(L"LOCAL SERVICE", L"S-1-5-19", 0x3E5);
}
