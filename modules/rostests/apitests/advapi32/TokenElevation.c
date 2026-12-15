/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the UAC token classes and linked tokens
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"
#include <ndk/sefuncs.h>
#include <ndk/obfuncs.h>

static
TOKEN_ELEVATION_TYPE
QueryElevationType(
    _In_ HANDLE Token)
{
    TOKEN_ELEVATION_TYPE Type = 0;
    DWORD Length = 0;

    ok(GetTokenInformation(Token, TokenElevationType, &Type, sizeof(Type), &Length),
       "TokenElevationType failed %lu\n", GetLastError());
    ok_long(Length, sizeof(Type));
    return Type;
}

static
BOOL
QueryElevated(
    _In_ HANDLE Token)
{
    TOKEN_ELEVATION Elevation = { 0 };
    DWORD Length = 0;

    ok(GetTokenInformation(Token, TokenElevation, &Elevation, sizeof(Elevation), &Length),
       "TokenElevation failed %lu\n", GetLastError());
    ok_long(Length, sizeof(Elevation));
    return Elevation.TokenIsElevated != 0;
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
        return 0;

    return *GetSidSubAuthority(Label->Label.Sid, *GetSidSubAuthorityCount(Label->Label.Sid) - 1);
}

static
DWORD
QueryAdminsAttributes(
    _In_ HANDLE Token)
{
    BYTE AdminsSid[SECURITY_MAX_SID_SIZE];
    DWORD SidSize = sizeof(AdminsSid);
    PTOKEN_GROUPS Groups;
    DWORD Length = 0;
    DWORD Attributes = 0;
    DWORD Index;

    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, AdminsSid, &SidSize))
        return 0;

    GetTokenInformation(Token, TokenGroups, NULL, 0, &Length);
    Groups = HeapAlloc(GetProcessHeap(), 0, Length);
    if (!Groups)
        return 0;

    if (GetTokenInformation(Token, TokenGroups, Groups, Length, &Length))
    {
        for (Index = 0; Index < Groups->GroupCount; Index++)
        {
            if (EqualSid(Groups->Groups[Index].Sid, AdminsSid))
            {
                Attributes = Groups->Groups[Index].Attributes;
                break;
            }
        }
    }

    HeapFree(GetProcessHeap(), 0, Groups);
    return Attributes;
}

static
BOOL
HoldsTcb(
    _In_ HANDLE Token)
{
    PRIVILEGE_SET Set;
    BOOL Result = FALSE;

    Set.PrivilegeCount = 1;
    Set.Control = PRIVILEGE_SET_ALL_NECESSARY;
    Set.Privilege[0].Attributes = 0;
    if (!LookupPrivilegeValueW(NULL, SE_TCB_NAME, &Set.Privilege[0].Luid))
        return FALSE;

    PrivilegeCheck(Token, &Set, &Result);
    return Result;
}

static
VOID
CheckLinkedToken(
    _In_ HANDLE Token,
    _In_ TOKEN_ELEVATION_TYPE ExpectedType,
    _In_ BOOL CallerHasTcb)
{
    TOKEN_LINKED_TOKEN Linked = { 0 };
    TOKEN_TYPE Type = 0;
    SECURITY_IMPERSONATION_LEVEL Level = 0;
    DWORD Length = 0;

    ok(GetTokenInformation(Token, TokenLinkedToken, &Linked, sizeof(Linked), &Length),
       "TokenLinkedToken failed %lu\n", GetLastError());
    ok_long(Length, sizeof(Linked));
    if (!Linked.LinkedToken)
        return;

    ok_long(QueryElevationType(Linked.LinkedToken), ExpectedType);
    ok_int(QueryElevated(Linked.LinkedToken), ExpectedType == TokenElevationTypeFull);

    /* Without TCB the caller only gets to look at the other token */
    ok(GetTokenInformation(Linked.LinkedToken, TokenType, &Type, sizeof(Type), &Length),
       "TokenType failed %lu\n", GetLastError());
    if (CallerHasTcb)
    {
        ok_long(Type, TokenPrimary);
    }
    else
    {
        ok_long(Type, TokenImpersonation);
        ok(GetTokenInformation(Linked.LinkedToken, TokenImpersonationLevel, &Level, sizeof(Level), &Length),
           "TokenImpersonationLevel failed %lu\n", GetLastError());
        ok_long(Level, SecurityIdentification);
    }

    if (ExpectedType == TokenElevationTypeFull)
    {
        ok_long(QueryIntegrityRid(Linked.LinkedToken), SECURITY_MANDATORY_HIGH_RID);
        ok_long(QueryAdminsAttributes(Linked.LinkedToken) & SE_GROUP_USE_FOR_DENY_ONLY, 0);
    }
    else
    {
        ok_long(QueryIntegrityRid(Linked.LinkedToken), SECURITY_MANDATORY_MEDIUM_RID);
        ok_long(QueryAdminsAttributes(Linked.LinkedToken) & SE_GROUP_USE_FOR_DENY_ONLY,
                SE_GROUP_USE_FOR_DENY_ONLY);
    }

    CloseHandle(Linked.LinkedToken);
}

START_TEST(TokenElevation)
{
    TOKEN_ELEVATION_TYPE Type;
    TOKEN_LINKED_TOKEN Linked;
    HANDLE Token;
    ULONG Small = 0;
    ULONG Length = 0;
    NTSTATUS Status;
    BOOL Elevated;
    BOOL Tcb;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_ADJUST_DEFAULT, &Token))
    {
        skip("OpenProcessToken failed %lu\n", GetLastError());
        return;
    }

    /* Size rules of the classes */
    Length = 0;
    Status = NtQueryInformationToken(Token, TokenElevationType, &Small, sizeof(USHORT), &Length);
    ok_hex(Status, STATUS_BUFFER_TOO_SMALL);
    ok_long(Length, sizeof(TOKEN_ELEVATION_TYPE));

    Length = 0;
    Status = NtQueryInformationToken(Token, TokenLinkedToken, &Small, sizeof(Small), &Length);
    ok_hex(Status, STATUS_INFO_LENGTH_MISMATCH);
    ok_long(Length, sizeof(TOKEN_LINKED_TOKEN));

    Type = QueryElevationType(Token);
    Elevated = QueryElevated(Token);
    Tcb = HoldsTcb(Token);
    trace("Elevation type %d, elevated %d\n", Type, Elevated);

    switch (Type)
    {
        case TokenElevationTypeDefault:
            Linked.LinkedToken = NULL;
            ok(!GetTokenInformation(Token, TokenLinkedToken, &Linked, sizeof(Linked), &Length),
               "TokenLinkedToken succeeded on an unlinked token\n");
            ok_long(GetLastError(), ERROR_NO_SUCH_LOGON_SESSION);
            skip("The token is not split, log on as an administrator with UAC on\n");
            break;

        case TokenElevationTypeLimited:
            ok(!Elevated, "A limited token is elevated\n");
            ok_long(QueryIntegrityRid(Token), SECURITY_MANDATORY_MEDIUM_RID);
            ok_long(QueryAdminsAttributes(Token) & (SE_GROUP_USE_FOR_DENY_ONLY | SE_GROUP_ENABLED),
                    SE_GROUP_USE_FOR_DENY_ONLY);
            CheckLinkedToken(Token, TokenElevationTypeFull, Tcb);
            break;

        case TokenElevationTypeFull:
            ok(Elevated, "A full token is not elevated\n");
            CheckLinkedToken(Token, TokenElevationTypeLimited, Tcb);
            break;

        default:
            ok(FALSE, "Unknown elevation type %d\n", Type);
            break;
    }

    /* Linking takes the token creation privilege */
    Linked.LinkedToken = Token;
    Status = NtSetInformationToken(Token, TokenLinkedToken, &Linked, sizeof(Linked));
    ok_hex(Status, STATUS_PRIVILEGE_NOT_HELD);

    Status = NtSetInformationToken(Token, TokenLinkedToken, &Linked, sizeof(ULONG));
    ok_hex(Status, STATUS_INFO_LENGTH_MISMATCH);

    CloseHandle(Token);
}
