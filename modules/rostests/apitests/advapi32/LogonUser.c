/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for LogonUserExExW and MSV1_0 S4U logons
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"

#include <ntsecapi.h>
#include <lm.h>
#include <sddl.h>

typedef BOOL (WINAPI *PLOGON_USER_EX_EX_W)(LPWSTR, LPWSTR, LPWSTR, DWORD, DWORD,
                                           PTOKEN_GROUPS, PHANDLE, PSID *,
                                           PVOID *, LPDWORD, PQUOTA_LIMITS);

#define TEST_USER L"rostest_logon"
#define TEST_PASSWORD L"R0sTest!Pwd42"

static PLOGON_USER_EX_EX_W pLogonUserExExW;

static
BOOL
CreateTestUser(VOID)
{
    USER_INFO_1 Info;
    NET_API_STATUS Status;

    ZeroMemory(&Info, sizeof(Info));
    Info.usri1_name = TEST_USER;
    Info.usri1_password = TEST_PASSWORD;
    Info.usri1_priv = USER_PRIV_USER;
    Info.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;

    NetUserDel(NULL, TEST_USER);
    Status = NetUserAdd(NULL, 1, (LPBYTE)&Info, NULL);
    return (Status == NERR_Success);
}

static
BOOL
TokenHasSid(
    _In_ HANDLE Token,
    _In_ PCWSTR SidString)
{
    PTOKEN_GROUPS Groups;
    PSID Sid = NULL;
    DWORD Length = 0;
    DWORD Index;
    BOOL Found = FALSE;

    if (!ConvertStringSidToSidW(SidString, &Sid))
        return FALSE;

    GetTokenInformation(Token, TokenGroups, NULL, 0, &Length);
    Groups = HeapAlloc(GetProcessHeap(), 0, Length);
    if (Groups != NULL && GetTokenInformation(Token, TokenGroups, Groups, Length, &Length))
    {
        for (Index = 0; Index < Groups->GroupCount; Index++)
        {
            if (EqualSid(Groups->Groups[Index].Sid, Sid))
            {
                Found = TRUE;
                break;
            }
        }
    }

    HeapFree(GetProcessHeap(), 0, Groups);
    LocalFree(Sid);
    return Found;
}

static
BOOL
CallerHasTcb(VOID)
{
    PRIVILEGE_SET Privileges;
    HANDLE Token;
    BOOL Result = FALSE;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return FALSE;

    Privileges.PrivilegeCount = 1;
    Privileges.Control = PRIVILEGE_SET_ALL_NECESSARY;
    Privileges.Privilege[0].Attributes = 0;
    LookupPrivilegeValueW(NULL, SE_TCB_NAME, &Privileges.Privilege[0].Luid);
    PrivilegeCheck(Token, &Privileges, &Result);
    CloseHandle(Token);
    return Result;
}

static
VOID
TestParameters(VOID)
{
    HANDLE Token = (HANDLE)(ULONG_PTR)0xdeadbeef;
    PVOID Profile = NULL;
    BOOL Result;

    SetLastError(0xdeadbeef);
    Result = pLogonUserExExW(TEST_USER, L".", TEST_PASSWORD, LOGON32_LOGON_NETWORK, 5,
                             NULL, &Token, NULL, NULL, NULL, NULL);
    ok(!Result, "Expected failure for provider 5\n");
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xdeadbeef);
    Result = pLogonUserExExW(TEST_USER, L".", TEST_PASSWORD, 10, LOGON32_PROVIDER_DEFAULT,
                             NULL, &Token, NULL, NULL, NULL, NULL);
    ok(!Result, "Expected failure for logon type 10\n");
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xdeadbeef);
    Result = pLogonUserExExW(L"", L".", TEST_PASSWORD, LOGON32_LOGON_NETWORK, LOGON32_PROVIDER_DEFAULT,
                             NULL, &Token, NULL, NULL, NULL, NULL);
    ok(!Result, "Expected failure for an empty user\n");
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xdeadbeef);
    Token = (HANDLE)(ULONG_PTR)0xdeadbeef;
    Result = pLogonUserExExW(TEST_USER, L".", TEST_PASSWORD, LOGON32_LOGON_NETWORK, LOGON32_PROVIDER_DEFAULT,
                             NULL, &Token, NULL, &Profile, NULL, NULL);
    ok(!Result, "Expected failure for a profile without length\n");
    ok_err(ERROR_INVALID_PARAMETER);
    ok(Token == NULL, "Token not cleared: %p\n", Token);
}

static
VOID
TestNetworkCleartext(VOID)
{
    SECURITY_IMPERSONATION_LEVEL Level;
    TOKEN_TYPE Type;
    HANDLE Token = NULL;
    PSID LogonSid = NULL;
    PVOID Profile = NULL;
    DWORD ProfileLength = 0;
    QUOTA_LIMITS Quota;
    LPWSTR SidString = NULL;
    DWORD Length;
    BOOL Result;

    Result = pLogonUserExExW(TEST_USER, L".", TEST_PASSWORD, LOGON32_LOGON_NETWORK_CLEARTEXT,
                             LOGON32_PROVIDER_DEFAULT, NULL, &Token, &LogonSid,
                             &Profile, &ProfileLength, &Quota);
    ok(Result, "LogonUserExExW failed: %lu\n", GetLastError());
    if (!Result)
        return;

    ok(Token != NULL, "No token\n");
    ok(Profile != NULL, "No profile\n");
    ok(ProfileLength != 0, "Empty profile\n");

    ok(GetTokenInformation(Token, TokenType, &Type, sizeof(Type), &Length), "TokenType failed\n");
    ok(Type == TokenImpersonation, "Unexpected token type %d\n", Type);

    ok(GetTokenInformation(Token, TokenImpersonationLevel, &Level, sizeof(Level), &Length),
       "TokenImpersonationLevel failed\n");
    ok(Level == SecurityImpersonation, "Unexpected level %d\n", Level);

    ok(TokenHasSid(Token, L"S-1-5-2"), "NETWORK SID missing\n");
    ok(TokenHasSid(Token, L"S-1-5-11"), "Authenticated Users SID missing\n");
    ok(!TokenHasSid(Token, L"S-1-5-4"), "INTERACTIVE SID present\n");

    ok(LogonSid != NULL, "No logon SID\n");
    if (LogonSid != NULL && ConvertSidToStringSidW(LogonSid, &SidString))
    {
        ok(wcsncmp(SidString, L"S-1-5-5-", 8) == 0, "Unexpected logon SID %ls\n", SidString);
        ok(TokenHasSid(Token, SidString), "Logon SID not in token\n");
        LocalFree(SidString);
    }

    if (LogonSid != NULL)
        LocalFree(LogonSid);
    if (Profile != NULL)
        LsaFreeReturnBuffer(Profile);
    CloseHandle(Token);

    /* A wrong password reports a logon failure */
    SetLastError(0xdeadbeef);
    Token = NULL;
    Result = pLogonUserExExW(TEST_USER, L".", L"wrong", LOGON32_LOGON_NETWORK_CLEARTEXT,
                             LOGON32_PROVIDER_DEFAULT, NULL, &Token, NULL, NULL, NULL, NULL);
    ok(!Result, "Expected failure for a wrong password\n");
    ok_err(ERROR_LOGON_FAILURE);
    ok(Token == NULL, "Token returned on failure\n");

    /* LogonUserW goes through the same path */
    Result = LogonUserW(TEST_USER, L".", TEST_PASSWORD, LOGON32_LOGON_NETWORK,
                        LOGON32_PROVIDER_DEFAULT, &Token);
    ok(Result, "LogonUserW failed: %lu\n", GetLastError());
    if (Result)
        CloseHandle(Token);
}

static
NTSTATUS
S4ULogon(
    _In_ PCWSTR UserName,
    _In_ PCWSTR DomainName,
    _Out_ PHANDLE Token)
{
    PMSV1_0_S4U_LOGON LogonInfo;
    LSA_STRING PackageName;
    LSA_STRING OriginName;
    TOKEN_SOURCE Source;
    QUOTA_LIMITS Quota;
    HANDLE LsaHandle;
    ULONG Package;
    ULONG InfoLength;
    PVOID Profile = NULL;
    ULONG ProfileLength;
    LUID LogonId;
    NTSTATUS SubStatus;
    NTSTATUS Status;
    USHORT UserLength = (USHORT)(wcslen(UserName) * sizeof(WCHAR));
    USHORT DomainLength = (USHORT)(wcslen(DomainName) * sizeof(WCHAR));

    *Token = NULL;

    Status = LsaConnectUntrusted(&LsaHandle);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlInitAnsiString((PANSI_STRING)&PackageName, MSV1_0_PACKAGE_NAME);
    Status = LsaLookupAuthenticationPackage(LsaHandle, &PackageName, &Package);
    if (!NT_SUCCESS(Status))
    {
        LsaDeregisterLogonProcess(LsaHandle);
        return Status;
    }

    InfoLength = sizeof(*LogonInfo) + UserLength + DomainLength;
    LogonInfo = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, InfoLength);
    LogonInfo->MessageType = MsV1_0S4ULogon;
    LogonInfo->UserPrincipalName.Length = UserLength;
    LogonInfo->UserPrincipalName.MaximumLength = UserLength;
    LogonInfo->UserPrincipalName.Buffer = (PWSTR)(LogonInfo + 1);
    CopyMemory(LogonInfo->UserPrincipalName.Buffer, UserName, UserLength);
    LogonInfo->DomainName.Length = DomainLength;
    LogonInfo->DomainName.MaximumLength = DomainLength;
    LogonInfo->DomainName.Buffer = (PWSTR)((PUCHAR)LogonInfo->UserPrincipalName.Buffer + UserLength);
    CopyMemory(LogonInfo->DomainName.Buffer, DomainName, DomainLength);

    RtlInitAnsiString((PANSI_STRING)&OriginName, "rostest");
    CopyMemory(Source.SourceName, "rostest ", sizeof(Source.SourceName));
    AllocateLocallyUniqueId(&Source.SourceIdentifier);

    Status = LsaLogonUser(LsaHandle, &OriginName, Network, Package, LogonInfo, InfoLength,
                          NULL, &Source, &Profile, &ProfileLength, &LogonId, Token,
                          &Quota, &SubStatus);

    if (Profile != NULL)
        LsaFreeReturnBuffer(Profile);
    HeapFree(GetProcessHeap(), 0, LogonInfo);
    LsaDeregisterLogonProcess(LsaHandle);
    return Status;
}

static
VOID
TestS4U(VOID)
{
    SECURITY_IMPERSONATION_LEVEL Level;
    TOKEN_TYPE Type;
    HANDLE Token;
    DWORD Length;
    NTSTATUS Status;

    Status = S4ULogon(TEST_USER, L".", &Token);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    ok(GetTokenInformation(Token, TokenType, &Type, sizeof(Type), &Length), "TokenType failed\n");
    ok(Type == TokenImpersonation, "Unexpected token type %d\n", Type);

    /* Callers without TCB only get to identify the user */
    ok(GetTokenInformation(Token, TokenImpersonationLevel, &Level, sizeof(Level), &Length),
       "TokenImpersonationLevel failed\n");
    if (CallerHasTcb())
        ok(Level == SecurityImpersonation, "Unexpected level %d\n", Level);
    else
        ok(Level == SecurityIdentification, "Unexpected level %d\n", Level);

    ok(TokenHasSid(Token, L"S-1-5-2"), "NETWORK SID missing\n");
    CloseHandle(Token);

    Status = S4ULogon(L"rostest_no_such_user", L".", &Token);
    ok(!NT_SUCCESS(Status), "S4U for a missing user succeeded\n");

    Status = S4ULogon(TEST_USER, L"ROSTESTNODOMAIN", &Token);
    ok_hex(Status, STATUS_NOT_SUPPORTED);
}

START_TEST(LogonUser)
{
    pLogonUserExExW = (PLOGON_USER_EX_EX_W)GetProcAddress(GetModuleHandleW(L"advapi32.dll"),
                                                          "LogonUserExExW");
    if (pLogonUserExExW == NULL)
    {
        skip("LogonUserExExW is not available\n");
        return;
    }

    if (!CreateTestUser())
    {
        skip("Could not create the test user\n");
        return;
    }

    TestParameters();
    TestNetworkCleartext();
    TestS4U();

    NetUserDel(NULL, TEST_USER);
}
