/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later
 * PURPOSE:     Virtual accounts and service logon policy
 */

#include "precomp.h"
#include <ntsecapi.h>

typedef NTSTATUS (NTAPI *PMANAGE_MAPPING)(
    _In_ LSA_SID_NAME_MAPPING_OPERATION_TYPE Operation,
    _In_ PLSA_SID_NAME_MAPPING_OPERATION_INPUT Input,
    _Out_ PLSA_SID_NAME_MAPPING_OPERATION_OUTPUT *Output);

static
NTSTATUS
ChangeMapping(
    _In_ PMANAGE_MAPPING Manage,
    _Inout_ PLSA_SID_NAME_MAPPING_OPERATION_INPUT Input,
    _In_ LSA_SID_NAME_MAPPING_OPERATION_TYPE Operation,
    _Out_ PLSA_SID_NAME_MAPPING_OPERATION_ERROR Error)
{
    PLSA_SID_NAME_MAPPING_OPERATION_OUTPUT Output = NULL;
    NTSTATUS Status = Manage(Operation, Input, &Output);

    *Error = LsaSidNameMappingOperation_NonMappingError;
    if (Output)
    {
        *Error = Output->AddOutput.ErrorCode;
        LsaFreeMemory(Output);
    }
    return Status;
}

static
VOID
CheckServiceLogon(
    _In_ PWSTR Domain,
    _In_ PWSTR User,
    _In_opt_ PSID ExpectedSid)
{
    HANDLE Token;
    ULONG_PTR Buffer[32];
    DWORD Size;
    BOOL Result;

    Result = LogonUserW(User, Domain, L"", LOGON32_LOGON_SERVICE, LOGON32_PROVIDER_VIRTUAL, &Token);
    ok(Result == (ExpectedSid != NULL), "Logon %d, expected %d, error %lu\n",
       Result, ExpectedSid != NULL, GetLastError());
    if (!Result)
        return;
    Result = GetTokenInformation(Token, TokenUser, Buffer, sizeof(Buffer), &Size);
    ok(Result && ExpectedSid && EqualSid(((PTOKEN_USER)Buffer)->User.Sid, ExpectedSid),
       "Unexpected service identity\n");
    CloseHandle(Token);
}

START_TEST(LsaManageSidNameMapping)
{
    PMANAGE_MAPPING Manage;
    LSA_SID_NAME_MAPPING_OPERATION_INPUT Input = {0};
    LSA_SID_NAME_MAPPING_OPERATION_ERROR Error;
    SID_IDENTIFIER_AUTHORITY Authority = SECURITY_NT_AUTHORITY;
    WCHAR Domain[] = L"VIRTUAL USERS";
    WCHAR User[64], FullName[100], DomainBuffer[64], Name[64];
    ULONG SidBuffer[SECURITY_MAX_SID_SIZE / sizeof(ULONG)];
    PSID DomainSid, UserSid;
    SID_NAME_USE Use;
    DWORD Size, DomainSize;
    LSA_HANDLE Policy;
    LSA_OBJECT_ATTRIBUTES Attributes = {0};
    LSA_UNICODE_STRING Right;
    LSA_UNICODE_STRING DenyRight;
    HANDLE Token;
    PRIVILEGE_SET Privileges = {0};
    BOOL Trusted = FALSE, Result, CreatedDomain;
    NTSTATUS Status;

    Manage = (PMANAGE_MAPPING)GetProcAddress(GetModuleHandleW(L"advapi32.dll"), "LsaManageSidNameMapping");
    if (!Manage || !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
    {
        skip("Mapping API or process token unavailable\n");
        return;
    }
    Privileges.PrivilegeCount = 1;
    Privileges.Control = PRIVILEGE_SET_ALL_NECESSARY;
    Result = LookupPrivilegeValueW(NULL, L"SeTcbPrivilege", &Privileges.Privilege[0].Luid) &&
             PrivilegeCheck(Token, &Privileges, &Trusted);
    CloseHandle(Token);
    if (!Result || !AllocateAndInitializeSid(&Authority, 1, 111, 0, 0, 0, 0, 0, 0, 0, &DomainSid))
    {
        skip("Unable to initialize the test\n");
        return;
    }

    StringCchPrintfW(User, ARRAYSIZE(User), L"ReactOSTest%lu", GetCurrentProcessId());
    StringCchPrintfW(FullName, ARRAYSIZE(FullName), L"%s\\%s", Domain, User);
    RtlInitUnicodeString(&Input.AddInput.DomainName, Domain);
    Input.AddInput.Sid = DomainSid;
    Status = ChangeMapping(Manage, &Input, LsaSidNameMappingOperation_Add, &Error);
    CreatedDomain = Status == STATUS_SUCCESS;
    if (!Trusted)
    {
        ok(!CreatedDomain, "Unprivileged mapping succeeded\n");
        CheckServiceLogon(Domain, User, NULL);
        goto CleanupDomain;
    }
    if (!CreatedDomain && Error != LsaSidNameMappingOperation_NameCollision)
    {
        ok(0, "Virtual domain failed %lx, error %u\n", Status, Error);
        goto CleanupDomain;
    }
    if (!AllocateAndInitializeSid(&Authority, 3, 111, 2001, GetCurrentProcessId(),
                                   0, 0, 0, 0, 0, &UserSid))
        goto CleanupDomain;
    RtlInitUnicodeString(&Input.AddInput.AccountName, User);
    Input.AddInput.Sid = UserSid;
    Status = ChangeMapping(Manage, &Input, LsaSidNameMappingOperation_Add, &Error);
    ok(Status == STATUS_SUCCESS, "Add failed %lx, mapping error %u\n", Status, Error);
    if (Status != STATUS_SUCCESS)
        goto CleanupSid;

    Status = ChangeMapping(Manage, &Input, LsaSidNameMappingOperation_Add, &Error);
    ok(Status != STATUS_SUCCESS && (Error == LsaSidNameMappingOperation_NameCollision ||
                                    Error == LsaSidNameMappingOperation_SidCollision),
       "Expected collision, status %lx, error %u\n", Status, Error);

    Size = sizeof(SidBuffer);
    DomainSize = ARRAYSIZE(DomainBuffer);
    Result = LookupAccountNameW(NULL, FullName, SidBuffer, &Size, DomainBuffer, &DomainSize, &Use);
    ok(Result && Use == SidTypeUser && EqualSid(SidBuffer, UserSid), "Name lookup failed %lu\n", GetLastError());
    Size = ARRAYSIZE(Name);
    DomainSize = ARRAYSIZE(DomainBuffer);
    Result = LookupAccountSidW(NULL, UserSid, Name, &Size, DomainBuffer, &DomainSize, &Use);
    ok(Result && !_wcsicmp(Name, User) && !_wcsicmp(DomainBuffer, Domain), "SID lookup failed %lu\n", GetLastError());

    CheckServiceLogon(Domain, User, NULL);
    Attributes.Length = sizeof(Attributes);
    Status = LsaOpenPolicy(NULL, &Attributes, POLICY_LOOKUP_NAMES | POLICY_CREATE_ACCOUNT, &Policy);
    ok(Status == STATUS_SUCCESS, "Open policy returned %lx\n", Status);
    if (Status == STATUS_SUCCESS)
    {
        RtlInitUnicodeString(&Right, L"SeServiceLogonRight");
        Status = LsaAddAccountRights(Policy, UserSid, &Right, 1);
        ok(Status == STATUS_SUCCESS, "Add service right returned %lx\n", Status);
        if (Status == STATUS_SUCCESS)
        {
            CheckServiceLogon(Domain, User, UserSid);
            RtlInitUnicodeString(&DenyRight, L"SeDenyServiceLogonRight");
            Status = LsaAddAccountRights(Policy, UserSid, &DenyRight, 1);
            ok(Status == STATUS_SUCCESS, "Add deny right returned %lx\n", Status);
            if (Status == STATUS_SUCCESS)
            {
                CheckServiceLogon(Domain, User, NULL);
                Status = LsaRemoveAccountRights(Policy, UserSid, FALSE, &DenyRight, 1);
                ok(Status == STATUS_SUCCESS, "Remove deny right returned %lx\n", Status);
            }
            Status = LsaRemoveAccountRights(Policy, UserSid, FALSE, &Right, 1);
            ok(Status == STATUS_SUCCESS, "Remove service right returned %lx\n", Status);
            CheckServiceLogon(Domain, User, NULL);
        }
        LsaClose(Policy);
    }
    Status = ChangeMapping(Manage, &Input, LsaSidNameMappingOperation_Remove, &Error);
    ok(Status == STATUS_SUCCESS, "Remove returned %lx\n", Status);
    CheckServiceLogon(Domain, User, NULL);

CleanupSid:
    FreeSid(UserSid);
CleanupDomain:
    if (CreatedDomain)
    {
        RtlInitUnicodeString(&Input.RemoveInput.AccountName, NULL);
        Status = ChangeMapping(Manage, &Input, LsaSidNameMappingOperation_Remove, &Error);
        ok(Status == STATUS_SUCCESS, "Domain cleanup returned %lx\n", Status);
    }
    FreeSid(DomainSid);
}
