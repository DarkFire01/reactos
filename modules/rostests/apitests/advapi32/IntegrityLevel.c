/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for mandatory integrity and write-restricted tokens
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"
#include <ndk/obfuncs.h>

static GENERIC_MAPPING FileMapping =
{
    FILE_GENERIC_READ,
    FILE_GENERIC_WRITE,
    FILE_GENERIC_EXECUTE,
    FILE_ALL_ACCESS
};

static SID_IDENTIFIER_AUTHORITY LabelAuthority = {SECURITY_MANDATORY_LABEL_AUTHORITY};

static
PSID
AllocateLabelSid(
    _In_ DWORD Rid)
{
    PSID Sid = NULL;

    ok(AllocateAndInitializeSid(&LabelAuthority, 1, Rid, 0, 0, 0, 0, 0, 0, 0, &Sid),
       "AllocateAndInitializeSid failed %lu\n", GetLastError());
    return Sid;
}

static
DWORD
QueryIntegrityRid(
    _In_ HANDLE Token)
{
    BYTE Buffer[64];
    PTOKEN_MANDATORY_LABEL Label = (PTOKEN_MANDATORY_LABEL)Buffer;
    DWORD Length = 0;

    if (!GetTokenInformation(Token, TokenIntegrityLevel, Label, sizeof(Buffer), &Length))
        return MAXDWORD;

    return *GetSidSubAuthority(Label->Label.Sid, *GetSidSubAuthorityCount(Label->Label.Sid) - 1);
}

static
BOOL
SetIntegrityRid(
    _In_ HANDLE Token,
    _In_ DWORD Rid)
{
    TOKEN_MANDATORY_LABEL Label;
    BOOL Result;

    Label.Label.Sid = AllocateLabelSid(Rid);
    Label.Label.Attributes = SE_GROUP_INTEGRITY;
    Result = SetTokenInformation(Token,
                                 TokenIntegrityLevel,
                                 &Label,
                                 sizeof(Label) + GetLengthSid(Label.Label.Sid));
    FreeSid(Label.Label.Sid);
    return Result;
}

/* Impersonation copy of the process token, optionally lowered to a level */
static
HANDLE
MakeImpersonationToken(
    _In_ HANDLE Source,
    _In_ DWORD Rid)
{
    HANDLE Token = NULL;

    ok(DuplicateTokenEx(Source,
                        TOKEN_ALL_ACCESS,
                        NULL,
                        SecurityImpersonation,
                        TokenImpersonation,
                        &Token),
       "DuplicateTokenEx failed %lu\n", GetLastError());

    if (Token && Rid != MAXDWORD)
        ok(SetIntegrityRid(Token, Rid), "Lowering the level failed %lu\n", GetLastError());

    return Token;
}

static
PSID
QueryTokenUser(
    _In_ HANDLE Token,
    _Out_writes_bytes_(Size) PBYTE Buffer,
    _In_ DWORD Size)
{
    DWORD Length = 0;

    if (!GetTokenInformation(Token, TokenUser, Buffer, Size, &Length))
        return NULL;

    return ((PTOKEN_USER)Buffer)->User.Sid;
}

/*
 * Builds an absolute descriptor owned by Owner. The DACL grants Grant to
 * everyone and, when given, Extra to ExtraSid. LabelRid adds a label.
 */
static
BOOL
BuildDescriptor(
    _Out_ PSECURITY_DESCRIPTOR Descriptor,
    _Out_writes_bytes_(DaclSize) PACL Dacl,
    _In_ DWORD DaclSize,
    _Out_writes_bytes_(SaclSize) PACL Sacl,
    _In_ DWORD SaclSize,
    _In_ PSID Owner,
    _In_opt_ PSID GrantSid,
    _In_ ACCESS_MASK Grant,
    _In_opt_ PSID ExtraSid,
    _In_ ACCESS_MASK Extra,
    _In_ DWORD LabelRid)
{
    PSID LabelSid;
    NTSTATUS Status;

    if (!InitializeSecurityDescriptor(Descriptor, SECURITY_DESCRIPTOR_REVISION) ||
        !InitializeAcl(Dacl, DaclSize, ACL_REVISION) ||
        !SetSecurityDescriptorOwner(Descriptor, Owner, FALSE) ||
        !SetSecurityDescriptorGroup(Descriptor, Owner, FALSE))
    {
        return FALSE;
    }

    if (GrantSid && !AddAccessAllowedAce(Dacl, ACL_REVISION, Grant, GrantSid))
        return FALSE;

    if (ExtraSid && !AddAccessAllowedAce(Dacl, ACL_REVISION, Extra, ExtraSid))
        return FALSE;

    if (!SetSecurityDescriptorDacl(Descriptor, TRUE, Dacl, FALSE))
        return FALSE;

    if (LabelRid == MAXDWORD)
        return TRUE;

    if (!InitializeAcl(Sacl, SaclSize, ACL_REVISION))
        return FALSE;

    LabelSid = AllocateLabelSid(LabelRid);
    Status = RtlAddMandatoryAce(Sacl,
                                ACL_REVISION,
                                0,
                                LabelSid,
                                SYSTEM_MANDATORY_LABEL_ACE_TYPE,
                                SYSTEM_MANDATORY_LABEL_NO_WRITE_UP);
    FreeSid(LabelSid);

    return NT_SUCCESS(Status) && SetSecurityDescriptorSacl(Descriptor, TRUE, Sacl, FALSE);
}

static
BOOL
CheckAccess(
    _In_ PSECURITY_DESCRIPTOR Descriptor,
    _In_ HANDLE Token,
    _In_ ACCESS_MASK Desired,
    _Out_ PACCESS_MASK Granted)
{
    BYTE PrivilegeBuffer[256];
    DWORD PrivilegeLength = sizeof(PrivilegeBuffer);
    BOOL Status = FALSE;

    *Granted = 0;
    ok(AccessCheck(Descriptor,
                   Token,
                   Desired,
                   &FileMapping,
                   (PPRIVILEGE_SET)PrivilegeBuffer,
                   &PrivilegeLength,
                   Granted,
                   &Status),
       "AccessCheck failed %lu\n", GetLastError());
    return Status;
}

static
VOID
TestLowTokenAgainstUnlabeled(
    _In_ HANDLE ProcessToken)
{
    BYTE UserBuffer[128], DaclBuffer[256], SaclBuffer[64];
    SECURITY_DESCRIPTOR Descriptor;
    SID_IDENTIFIER_AUTHORITY WorldAuthority = {SECURITY_WORLD_SID_AUTHORITY};
    PSID WorldSid = NULL;
    PSID UserSid;
    ACCESS_MASK Granted;
    HANDLE LowToken;

    UserSid = QueryTokenUser(ProcessToken, UserBuffer, sizeof(UserBuffer));
    ok(UserSid != NULL, "TokenUser failed %lu\n", GetLastError());
    ok(AllocateAndInitializeSid(&WorldAuthority, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &WorldSid),
       "AllocateAndInitializeSid failed %lu\n", GetLastError());
    if (!UserSid || !WorldSid)
        return;

    LowToken = MakeImpersonationToken(ProcessToken, SECURITY_MANDATORY_LOW_RID);
    if (!LowToken)
        goto Done;

    ok_long(QueryIntegrityRid(LowToken), SECURITY_MANDATORY_LOW_RID);

    /* No label means medium with no-write-up, so a low token may read but not write */
    ok(BuildDescriptor(&Descriptor, (PACL)DaclBuffer, sizeof(DaclBuffer),
                       (PACL)SaclBuffer, sizeof(SaclBuffer), UserSid,
                       WorldSid, FILE_ALL_ACCESS, NULL, 0, MAXDWORD),
       "BuildDescriptor failed %lu\n", GetLastError());

    ok(CheckAccess(&Descriptor, LowToken, FILE_READ_DATA, &Granted), "Read was denied\n");
    ok_hex(Granted, FILE_READ_DATA);

    SetLastError(0xdeadbeef);
    ok(!CheckAccess(&Descriptor, LowToken, FILE_WRITE_DATA, &Granted), "Write up was granted\n");
    ok_hex(Granted, 0);

    ok(CheckAccess(&Descriptor, LowToken, MAXIMUM_ALLOWED, &Granted), "Maximum was denied\n");
    ok((Granted & FILE_WRITE_DATA) == 0, "Maximum included write up, 0x%lx\n", Granted);
    ok((Granted & FILE_READ_DATA) != 0, "Maximum lost read, 0x%lx\n", Granted);

    /* A low label on the object lets the same token write */
    ok(BuildDescriptor(&Descriptor, (PACL)DaclBuffer, sizeof(DaclBuffer),
                       (PACL)SaclBuffer, sizeof(SaclBuffer), UserSid,
                       WorldSid, FILE_ALL_ACCESS, NULL, 0, SECURITY_MANDATORY_LOW_RID),
       "BuildDescriptor failed %lu\n", GetLastError());

    ok(CheckAccess(&Descriptor, LowToken, FILE_WRITE_DATA, &Granted), "Write at the same level was denied\n");
    ok_hex(Granted, FILE_WRITE_DATA);

    CloseHandle(LowToken);

Done:
    FreeSid(WorldSid);
}

static
VOID
TestNoReadUpOnProcess(
    _In_ HANDLE ProcessToken)
{
    HANDLE LowToken, Process;

    LowToken = MakeImpersonationToken(ProcessToken, SECURITY_MANDATORY_LOW_RID);
    if (!LowToken)
        return;

    ok(SetThreadToken(NULL, LowToken), "SetThreadToken failed %lu\n", GetLastError());

    /* Process objects refuse reads from below */
    SetLastError(0xdeadbeef);
    Process = OpenProcess(PROCESS_VM_READ, FALSE, GetCurrentProcessId());
    ok(Process == NULL, "Low token could read process memory\n");
    ok_err(ERROR_ACCESS_DENIED);
    if (Process)
        CloseHandle(Process);

    SetLastError(0xdeadbeef);
    Process = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, GetCurrentProcessId());
    ok(Process == NULL, "Low token could query the process\n");
    if (Process)
        CloseHandle(Process);

    /* The limited query right is part of execute, which the label allows */
    Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, GetCurrentProcessId());
    ok(Process != NULL, "Low token could not open with limited query %lu\n", GetLastError());
    if (Process)
        CloseHandle(Process);

    ok(RevertToSelf(), "RevertToSelf failed %lu\n", GetLastError());
    CloseHandle(LowToken);
}

static
VOID
TestLabelRights(
    _In_ HANDLE ProcessToken)
{
    BYTE DaclBuffer[256], SaclBuffer[64], UserBuffer[128], QueryBuffer[256];
    SECURITY_DESCRIPTOR Descriptor;
    SECURITY_ATTRIBUTES Attributes;
    WCHAR Name[64];
    HANDLE Event, ReadOnly, LowToken;
    PSID UserSid;
    PACL Sacl;
    BOOL Present, Defaulted;
    PSYSTEM_MANDATORY_LABEL_ACE Ace;
    DWORD Length;
    NTSTATUS Status;

    UserSid = QueryTokenUser(ProcessToken, UserBuffer, sizeof(UserBuffer));
    if (!UserSid)
        return;

    /* Unnamed events carry no security, so use a named one */
    StringCchPrintfW(Name, ARRAYSIZE(Name), L"Local\\IntegrityLevelTest%lu", GetCurrentProcessId());
    Event = CreateEventW(NULL, TRUE, FALSE, Name);
    ok(Event != NULL, "CreateEventW failed %lu\n", GetLastError());
    if (!Event)
        return;

    /* Querying the label takes READ_CONTROL only */
    ok(DuplicateHandle(GetCurrentProcess(), Event, GetCurrentProcess(), &ReadOnly,
                       READ_CONTROL, FALSE, 0),
       "DuplicateHandle failed %lu\n", GetLastError());
    ok(GetKernelObjectSecurity(ReadOnly, LABEL_SECURITY_INFORMATION,
                               (PSECURITY_DESCRIPTOR)QueryBuffer, sizeof(QueryBuffer), &Length),
       "Label query with READ_CONTROL failed %lu\n", GetLastError());

    /* Setting it takes WRITE_OWNER */
    ok(BuildDescriptor(&Descriptor, (PACL)DaclBuffer, sizeof(DaclBuffer),
                       (PACL)SaclBuffer, sizeof(SaclBuffer), UserSid,
                       NULL, 0, NULL, 0, SECURITY_MANDATORY_LOW_RID),
       "BuildDescriptor failed %lu\n", GetLastError());
    SetLastError(0xdeadbeef);
    ok(!SetKernelObjectSecurity(ReadOnly, LABEL_SECURITY_INFORMATION, &Descriptor),
       "Label set without WRITE_OWNER worked\n");
    ok_err(ERROR_ACCESS_DENIED);
    CloseHandle(ReadOnly);

    ok(SetKernelObjectSecurity(Event, LABEL_SECURITY_INFORMATION, &Descriptor),
       "Label set failed %lu\n", GetLastError());

    ok(GetKernelObjectSecurity(Event, LABEL_SECURITY_INFORMATION,
                               (PSECURITY_DESCRIPTOR)QueryBuffer, sizeof(QueryBuffer), &Length),
       "Label query failed %lu\n", GetLastError());
    Sacl = NULL;
    ok(GetSecurityDescriptorSacl((PSECURITY_DESCRIPTOR)QueryBuffer, &Present, &Sacl, &Defaulted),
       "GetSecurityDescriptorSacl failed %lu\n", GetLastError());
    ok(Present && Sacl && Sacl->AceCount == 1, "Label missing\n");
    if (Present && Sacl && Sacl->AceCount == 1 && GetAce(Sacl, 0, (PVOID*)&Ace))
    {
        ok_int(Ace->Header.AceType, SYSTEM_MANDATORY_LABEL_ACE_TYPE);
        ok_hex(Ace->Mask, SYSTEM_MANDATORY_LABEL_NO_WRITE_UP);
        ok_long(*GetSidSubAuthority((PSID)&Ace->SidStart, 0), SECURITY_MANDATORY_LOW_RID);
    }

    /* A low caller may not put a label above itself */
    LowToken = MakeImpersonationToken(ProcessToken, SECURITY_MANDATORY_LOW_RID);
    if (LowToken)
    {
        ok(BuildDescriptor(&Descriptor, (PACL)DaclBuffer, sizeof(DaclBuffer),
                           (PACL)SaclBuffer, sizeof(SaclBuffer), UserSid,
                           NULL, 0, NULL, 0, SECURITY_MANDATORY_MEDIUM_RID),
           "BuildDescriptor failed %lu\n", GetLastError());

        ok(SetThreadToken(NULL, LowToken), "SetThreadToken failed %lu\n", GetLastError());
        Status = NtSetSecurityObject(Event, LABEL_SECURITY_INFORMATION, &Descriptor);
        ok_hex(Status, STATUS_INVALID_LABEL);

        /* The named object directory is labeled low, so a low caller may create in it */
        StringCchPrintfW(Name, ARRAYSIZE(Name), L"Local\\IntegrityLevelLow%lu", GetCurrentProcessId());
        ReadOnly = CreateEventW(NULL, TRUE, FALSE, Name);
        ok(ReadOnly != NULL, "Low caller could not create a named event %lu\n", GetLastError());
        if (ReadOnly)
            CloseHandle(ReadOnly);

        /* But not one labeled above itself */
        Attributes.nLength = sizeof(Attributes);
        Attributes.lpSecurityDescriptor = &Descriptor;
        Attributes.bInheritHandle = FALSE;
        StringCchPrintfW(Name, ARRAYSIZE(Name), L"Local\\IntegrityLevelHigh%lu", GetCurrentProcessId());
        SetLastError(0xdeadbeef);
        ReadOnly = CreateEventW(&Attributes, TRUE, FALSE, Name);
        ok(ReadOnly == NULL, "Low caller created an object labeled medium\n");
        ok_err(ERROR_PRIVILEGE_NOT_HELD);
        if (ReadOnly)
            CloseHandle(ReadOnly);

        ok(RevertToSelf(), "RevertToSelf failed %lu\n", GetLastError());
        CloseHandle(LowToken);
    }

    CloseHandle(Event);
}

static
BOOL
HasEnabledTcb(
    _In_ HANDLE Token)
{
    BYTE Buffer[1024];
    PTOKEN_PRIVILEGES Privileges = (PTOKEN_PRIVILEGES)Buffer;
    DWORD Length, Index;
    LUID Tcb;

    if (!LookupPrivilegeValueW(NULL, SE_TCB_NAME, &Tcb) ||
        !GetTokenInformation(Token, TokenPrivileges, Buffer, sizeof(Buffer), &Length))
    {
        return FALSE;
    }

    for (Index = 0; Index < Privileges->PrivilegeCount; Index++)
    {
        if (Privileges->Privileges[Index].Luid.HighPart == Tcb.HighPart &&
            Privileges->Privileges[Index].Luid.LowPart == Tcb.LowPart &&
            (Privileges->Privileges[Index].Attributes & SE_PRIVILEGE_ENABLED))
        {
            return TRUE;
        }
    }

    return FALSE;
}

static
VOID
TestTokenLevelRules(
    _In_ HANDLE ProcessToken)
{
    HANDLE Token;
    DWORD Rid, UIAccess, Length;
    BOOL Tcb;

    Rid = QueryIntegrityRid(ProcessToken);
    ok(Rid != MAXDWORD, "TokenIntegrityLevel failed %lu\n", GetLastError());
    Tcb = HasEnabledTcb(ProcessToken);

    Token = MakeImpersonationToken(ProcessToken, MAXDWORD);
    if (!Token)
        return;

    /* Lowering is free, raising back takes TCB */
    ok(SetIntegrityRid(Token, SECURITY_MANDATORY_LOW_RID), "Lowering failed %lu\n", GetLastError());
    ok_long(QueryIntegrityRid(Token), SECURITY_MANDATORY_LOW_RID);

    if (!Tcb)
    {
        SetLastError(0xdeadbeef);
        ok(!SetIntegrityRid(Token, Rid), "Raising without TCB worked\n");
        ok_err(ERROR_PRIVILEGE_NOT_HELD);
    }

    /* Nothing above system */
    SetLastError(0xdeadbeef);
    ok(!SetIntegrityRid(Token, SECURITY_MANDATORY_PROTECTED_PROCESS_RID), "A level above system was taken\n");
    ok_err(ERROR_INVALID_LABEL);

    /* Granting UI access takes TCB, dropping it does not */
    if (!Tcb)
    {
        UIAccess = 1;
        SetLastError(0xdeadbeef);
        ok(!SetTokenInformation(Token, TokenUIAccess, &UIAccess, sizeof(UIAccess)), "UIAccess was granted\n");
        ok_err(ERROR_PRIVILEGE_NOT_HELD);
    }

    UIAccess = 0;
    ok(SetTokenInformation(Token, TokenUIAccess, &UIAccess, sizeof(UIAccess)),
       "Dropping UIAccess failed %lu\n", GetLastError());

    UIAccess = 0xdeadbeef;
    ok(GetTokenInformation(Token, TokenUIAccess, &UIAccess, sizeof(UIAccess), &Length),
       "TokenUIAccess query failed %lu\n", GetLastError());
    ok_long(UIAccess, 0);

    CloseHandle(Token);
}

static
VOID
TestWriteRestricted(
    _In_ HANDLE ProcessToken)
{
    BYTE UserBuffer[128], DaclBuffer[256], SaclBuffer[64];
    SECURITY_DESCRIPTOR Descriptor;
    SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
    SID_AND_ATTRIBUTES Restricting;
    HANDLE Restricted = NULL, Token = NULL;
    PSID RestrictedSid = NULL;
    PSID UserSid;
    ACCESS_MASK Granted;

    UserSid = QueryTokenUser(ProcessToken, UserBuffer, sizeof(UserBuffer));
    if (!UserSid)
        return;

    ok(AllocateAndInitializeSid(&NtAuthority, 1, SECURITY_RESTRICTED_CODE_RID, 0, 0, 0, 0, 0, 0, 0, &RestrictedSid),
       "AllocateAndInitializeSid failed %lu\n", GetLastError());
    if (!RestrictedSid)
        return;

    Restricting.Sid = RestrictedSid;
    Restricting.Attributes = 0;
    ok(CreateRestrictedToken(ProcessToken, WRITE_RESTRICTED, 0, NULL, 0, NULL, 1, &Restricting, &Restricted),
       "CreateRestrictedToken failed %lu\n", GetLastError());
    if (!Restricted)
        goto Done;

    Token = MakeImpersonationToken(Restricted, MAXDWORD);
    if (!Token)
        goto Done;

    /* Only the user is granted: reads pass, writes also need the restricting SID */
    ok(BuildDescriptor(&Descriptor, (PACL)DaclBuffer, sizeof(DaclBuffer),
                       (PACL)SaclBuffer, sizeof(SaclBuffer), UserSid,
                       UserSid, FILE_ALL_ACCESS, NULL, 0, MAXDWORD),
       "BuildDescriptor failed %lu\n", GetLastError());

    ok(CheckAccess(&Descriptor, Token, FILE_READ_DATA, &Granted), "Read was denied\n");
    ok_hex(Granted, FILE_READ_DATA);

    ok(!CheckAccess(&Descriptor, Token, FILE_WRITE_DATA, &Granted), "Write was granted\n");

    ok(CheckAccess(&Descriptor, Token, MAXIMUM_ALLOWED, &Granted), "Maximum was denied\n");
    ok((Granted & FILE_WRITE_DATA) == 0, "Maximum included write, 0x%lx\n", Granted);
    ok((Granted & FILE_READ_DATA) != 0, "Maximum lost read, 0x%lx\n", Granted);

    /* Granting the restricting SID write as well lets the write through */
    ok(BuildDescriptor(&Descriptor, (PACL)DaclBuffer, sizeof(DaclBuffer),
                       (PACL)SaclBuffer, sizeof(SaclBuffer), UserSid,
                       UserSid, FILE_ALL_ACCESS, RestrictedSid, FILE_GENERIC_WRITE, MAXDWORD),
       "BuildDescriptor failed %lu\n", GetLastError());

    ok(CheckAccess(&Descriptor, Token, FILE_WRITE_DATA, &Granted), "Write was denied\n");
    ok_hex(Granted, FILE_WRITE_DATA);

Done:
    if (Token)
        CloseHandle(Token);
    if (Restricted)
        CloseHandle(Restricted);
    FreeSid(RestrictedSid);
}

START_TEST(IntegrityLevel)
{
    HANDLE ProcessToken;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &ProcessToken))
    {
        skip("OpenProcessToken failed %lu\n", GetLastError());
        return;
    }

    TestLowTokenAgainstUnlabeled(ProcessToken);
    TestNoReadUpOnProcess(ProcessToken);
    TestLabelRights(ProcessToken);
    TestTokenLevelRules(ProcessToken);
    TestWriteRestricted(ProcessToken);

    CloseHandle(ProcessToken);
}
