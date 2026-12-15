/*
 * PROJECT:     Local Security Authority Server DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     User Account Control split tokens
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "lsasrv.h"

VOID
NTAPI
LsaIFree_LSAPR_PRIVILEGE_SET(
    _In_ PLSAPR_PRIVILEGE_SET Ptr);

static SID_IDENTIFIER_AUTHORITY LsapLabelAuthority = {SECURITY_MANDATORY_LABEL_AUTHORITY};

/* Integrity RID of the elevated half when the account would otherwise run at medium */
#define LSAP_MEDIUM_PLUS_RID (SECURITY_MANDATORY_MEDIUM_RID + 0x100)

/**
 * @brief Reads a REG_DWORD value, falling back to a default.
 *
 * @param[in] KeyPath
 * Full NT path of the key.
 *
 * @param[in] ValueName
 * Name of the value.
 *
 * @param[in] Default
 * Result when the key or value is missing or not a REG_DWORD.
 */
static
ULONG
LsapReadPolicyDword(
    _In_ PCWSTR KeyPath,
    _In_ PCWSTR ValueName,
    _In_ ULONG Default)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING KeyName;
    UNICODE_STRING Name;
    HANDLE KeyHandle;
    ULONG Length;
    ULONG Result = Default;
    NTSTATUS Status;
    struct
    {
        KEY_VALUE_PARTIAL_INFORMATION Info;
        ULONG Extra;
    } Buffer;

    RtlInitUnicodeString(&KeyName, KeyPath);
    InitializeObjectAttributes(&ObjectAttributes, &KeyName, OBJ_CASE_INSENSITIVE, NULL, NULL);

    Status = NtOpenKey(&KeyHandle, KEY_QUERY_VALUE, &ObjectAttributes);
    if (!NT_SUCCESS(Status))
        return Default;

    RtlInitUnicodeString(&Name, ValueName);
    Status = NtQueryValueKey(KeyHandle,
                             &Name,
                             KeyValuePartialInformation,
                             &Buffer,
                             sizeof(Buffer),
                             &Length);
    if (NT_SUCCESS(Status) &&
        Buffer.Info.Type == REG_DWORD &&
        Buffer.Info.DataLength == sizeof(ULONG))
    {
        Result = *(PULONG)Buffer.Info.Data;
    }

    NtClose(KeyHandle);
    return Result;
}

/**
 * @brief Tells whether UAC filters logons of this account at all.
 *
 * @param[in] UserSid
 * The account. The built-in Administrator (RID 500) is left alone unless
 * FilterAdministratorToken is set.
 */
static
BOOLEAN
LsapUacCoversAccount(
    _In_ PSID UserSid)
{
    ULONG Flags = 0;
    UCHAR Count;

    if (LsapReadPolicyDword(L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\LsaInformation",
                            L"UACInstalled",
                            0) == 0)
    {
        return FALSE;
    }

    /* Safe mode never splits */
    if (LsapReadPolicyDword(L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\SafeBoot\\Option",
                            L"OptionValue",
                            0) != 0)
    {
        return FALSE;
    }

    /* EnableLUA is read by the kernel at boot, so a change needs a restart */
    RtlQueryElevationFlags(&Flags);
    if (!(Flags & 0x1))
        return FALSE;

    if (LsapReadPolicyDword(L"\\Registry\\Machine\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System",
                            L"FilterAdministratorToken",
                            0) != 0)
    {
        return TRUE;
    }

    Count = *RtlSubAuthorityCountSid(UserSid);
    if (Count == 0)
        return TRUE;

    return *RtlSubAuthoritySid(UserSid, Count - 1) != DOMAIN_USER_RID_ADMIN;
}

/**
 * @brief Decides whether a new logon token gets a filtered twin.
 *
 * @param[in] UserSid
 * The account that logged on.
 *
 * @param[in] TokenHandle
 * The full token, opened with TOKEN_QUERY.
 *
 * @param[out] Split
 * TRUE when UAC covers the account and the token is elevated.
 */
NTSTATUS
LsapShouldSplitToken(
    _In_ PSID UserSid,
    _In_ HANDLE TokenHandle,
    _Out_ PBOOLEAN Split)
{
    TOKEN_ELEVATION Elevation;
    ULONG Length;
    NTSTATUS Status;

    *Split = FALSE;

    if (!LsapUacCoversAccount(UserSid))
        return STATUS_SUCCESS;

    Status = NtQueryInformationToken(TokenHandle,
                                     TokenElevation,
                                     &Elevation,
                                     sizeof(Elevation),
                                     &Length);
    if (!NT_SUCCESS(Status))
        return Status;

    *Split = (Elevation.TokenIsElevated != 0);
    return STATUS_SUCCESS;
}

/**
 * @brief Tells whether a SID is one of the five labels that fix the integrity level.
 */
static
BOOLEAN
LsapIsFixedIntegrityLabel(
    _In_ PSID Sid)
{
    PSID_IDENTIFIER_AUTHORITY Authority;
    ULONG Rid;

    if (*RtlSubAuthorityCountSid(Sid) != 1)
        return FALSE;

    Authority = RtlIdentifierAuthoritySid(Sid);
    if (RtlCompareMemory(Authority, &LsapLabelAuthority, sizeof(*Authority)) != sizeof(*Authority))
        return FALSE;

    Rid = *RtlSubAuthoritySid(Sid, 0);
    return (Rid == SECURITY_MANDATORY_UNTRUSTED_RID ||
            Rid == SECURITY_MANDATORY_LOW_RID ||
            Rid == SECURITY_MANDATORY_MEDIUM_RID ||
            Rid == SECURITY_MANDATORY_HIGH_RID ||
            Rid == SECURITY_MANDATORY_SYSTEM_RID);
}

/**
 * @brief Looks for a well known SID in the user and the groups of a token.
 */
static
BOOLEAN
LsapTokenInfoHasSid(
    _In_ PLSA_TOKEN_INFORMATION_V1 TokenInfo,
    _In_ WELL_KNOWN_SID_TYPE Type)
{
    ULONG Index;

    if (IsWellKnownSid(TokenInfo->User.User.Sid, Type))
        return TRUE;

    for (Index = 0; TokenInfo->Groups && Index < TokenInfo->Groups->GroupCount; Index++)
    {
        if (IsWellKnownSid(TokenInfo->Groups->Groups[Index].Sid, Type))
            return TRUE;
    }

    return FALSE;
}

/**
 * @brief Chooses the integrity level a new token starts with.
 *
 * @param[in] TokenInfo
 * The token contents, privileges included.
 *
 * @param[in] Lua
 * TRUE for the filtered half of a split token, which never gets system or high.
 *
 * @param[out] Rid
 * The mandatory label RID.
 *
 * @return FALSE when the groups already carry a label and none must be added.
 */
BOOLEAN
LsapChooseIntegrityRid(
    _In_ PLSA_TOKEN_INFORMATION_V1 TokenInfo,
    _In_ BOOLEAN Lua,
    _Out_ PULONG Rid)
{
    ULONG Index;
    LUID Luid;

    *Rid = SECURITY_MANDATORY_UNTRUSTED_RID;

    for (Index = 0; TokenInfo->Groups && Index < TokenInfo->Groups->GroupCount; Index++)
    {
        if (LsapIsFixedIntegrityLabel(TokenInfo->Groups->Groups[Index].Sid))
            return FALSE;
    }

    if (!Lua)
    {
        if (LsapTokenInfoHasSid(TokenInfo, WinLocalSystemSid) ||
            LsapTokenInfoHasSid(TokenInfo, WinLocalServiceSid) ||
            LsapTokenInfoHasSid(TokenInfo, WinNetworkServiceSid))
        {
            *Rid = SECURITY_MANDATORY_SYSTEM_RID;
            return TRUE;
        }

        if (LsapTokenInfoHasSid(TokenInfo, WinBuiltinAdministratorsSid))
        {
            *Rid = SECURITY_MANDATORY_HIGH_RID;
            return TRUE;
        }

        for (Index = 0; TokenInfo->Privileges && Index < TokenInfo->Privileges->PrivilegeCount; Index++)
        {
            Luid = TokenInfo->Privileges->Privileges[Index].Luid;
            if (LsapIsElevatedPrivilege(&Luid))
            {
                *Rid = SECURITY_MANDATORY_HIGH_RID;
                return TRUE;
            }
        }
    }

    if (LsapTokenInfoHasSid(TokenInfo, WinBuiltinUsersSid) ||
        LsapTokenInfoHasSid(TokenInfo, WinWorldSid))
    {
        *Rid = SECURITY_MANDATORY_MEDIUM_RID;
    }

    return TRUE;
}

/**
 * @brief Tells whether a privilege is one UAC keeps out of filtered tokens.
 */
BOOLEAN
LsapIsElevatedPrivilege(
    _In_ PLUID Luid)
{
    if (Luid->HighPart != 0)
        return FALSE;

    switch (Luid->LowPart)
    {
        case SE_CREATE_TOKEN_PRIVILEGE:
        case SE_TCB_PRIVILEGE:
        case SE_TAKE_OWNERSHIP_PRIVILEGE:
        case SE_LOAD_DRIVER_PRIVILEGE:
        case SE_BACKUP_PRIVILEGE:
        case SE_RESTORE_PRIVILEGE:
        case SE_DEBUG_PRIVILEGE:
        case SE_IMPERSONATE_PRIVILEGE:
        case SE_RELABEL_PRIVILEGE:
        case 36: /* SeDelegateSessionUserImpersonatePrivilege */
            return TRUE;

        default:
            return FALSE;
    }
}

/**
 * @brief Raises a full token from medium to medium plus once it is known to be split.
 */
NTSTATUS
LsapSetMediumPlusIntegrity(
    _In_ HANDLE TokenHandle)
{
    TOKEN_MANDATORY_LABEL Label;
    PSID LabelSid;
    NTSTATUS Status;

    Status = RtlAllocateAndInitializeSid(&LsapLabelAuthority, 1, LSAP_MEDIUM_PLUS_RID,
                                         0, 0, 0, 0, 0, 0, 0, &LabelSid);
    if (!NT_SUCCESS(Status))
        return Status;

    Label.Label.Sid = LabelSid;
    Label.Label.Attributes = SE_GROUP_INTEGRITY | SE_GROUP_INTEGRITY_ENABLED;
    Status = NtSetInformationToken(TokenHandle,
                                   TokenIntegrityLevel,
                                   &Label,
                                   sizeof(Label) + RtlLengthSid(LabelSid));

    RtlFreeSid(LabelSid);
    return Status;
}

/**
 * @brief Builds the default DACL of the filtered half of a split token.
 *
 * @param[in] UserSid
 * The account.
 *
 * @param[in] Groups
 * The token groups, searched for the logon SID.
 *
 * @param[out] Dacl
 * Receives a heap DACL: the user and SYSTEM get full access, the logon
 * SID gets read and execute.
 */
NTSTATUS
LsapBuildLimitedDefaultDacl(
    _In_ PSID UserSid,
    _In_opt_ PTOKEN_GROUPS Groups,
    _Out_ PACL *Dacl)
{
    PSID LogonSid = NULL;
    PACL NewDacl;
    ULONG Length;
    ULONG Index;

    *Dacl = NULL;

    for (Index = 0; Groups && Index < Groups->GroupCount; Index++)
    {
        if ((Groups->Groups[Index].Attributes & SE_GROUP_LOGON_ID) == SE_GROUP_LOGON_ID)
        {
            LogonSid = Groups->Groups[Index].Sid;
            break;
        }
    }

    Length = sizeof(ACL) +
             2 * FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) +
             RtlLengthSid(UserSid) +
             RtlLengthSid(LsapLocalSystemSid);
    if (LogonSid != NULL)
        Length += FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) + RtlLengthSid(LogonSid);

    NewDacl = RtlAllocateHeap(RtlGetProcessHeap(), 0, Length);
    if (NewDacl == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlCreateAcl(NewDacl, Length, ACL_REVISION);
    RtlAddAccessAllowedAce(NewDacl, ACL_REVISION, GENERIC_ALL, UserSid);
    RtlAddAccessAllowedAce(NewDacl, ACL_REVISION, GENERIC_ALL, LsapLocalSystemSid);
    if (LogonSid != NULL)
        RtlAddAccessAllowedAce(NewDacl, ACL_REVISION, GENERIC_READ | GENERIC_EXECUTE, LogonSid);

    *Dacl = NewDacl;
    return STATUS_SUCCESS;
}

/**
 * @brief Queries a variable sized token class into a heap buffer.
 */
static
NTSTATUS
LsapQueryTokenBuffer(
    _In_ HANDLE TokenHandle,
    _In_ TOKEN_INFORMATION_CLASS Class,
    _Out_ PVOID *Buffer)
{
    ULONG Length = 0;
    PVOID Data;
    NTSTATUS Status;

    *Buffer = NULL;

    Status = NtQueryInformationToken(TokenHandle, Class, NULL, 0, &Length);
    if (Status != STATUS_BUFFER_TOO_SMALL)
        return NT_SUCCESS(Status) ? STATUS_UNSUCCESSFUL : Status;

    Data = RtlAllocateHeap(RtlGetProcessHeap(), 0, Length);
    if (Data == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = NtQueryInformationToken(TokenHandle, Class, Data, Length, &Length);
    if (!NT_SUCCESS(Status))
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, Data);
        return Status;
    }

    *Buffer = Data;
    return STATUS_SUCCESS;
}

/**
 * @brief Marks the token privileges that an LSA account grants to a SID.
 */
static
VOID
LsapMarkGrantedPrivileges(
    _In_ LSAPR_HANDLE PolicyHandle,
    _In_ PSID Sid,
    _In_ PTOKEN_PRIVILEGES Privileges,
    _Inout_ PBOOLEAN Granted)
{
    LSAPR_HANDLE AccountHandle = NULL;
    PLSAPR_PRIVILEGE_SET Set = NULL;
    ULONG Have, Want;
    NTSTATUS Status;

    Status = LsarOpenAccount(PolicyHandle, Sid, ACCOUNT_VIEW, &AccountHandle);
    if (!NT_SUCCESS(Status))
        return;

    Status = LsarEnumeratePrivilegesAccount(AccountHandle, &Set);
    if (NT_SUCCESS(Status))
    {
        for (Have = 0; Have < Privileges->PrivilegeCount; Have++)
        {
            for (Want = 0; Want < Set->PrivilegeCount; Want++)
            {
                if (RtlEqualLuid(&Privileges->Privileges[Have].Luid, &Set->Privilege[Want].Luid))
                {
                    Granted[Have] = TRUE;
                    break;
                }
            }
        }

        LsaIFree_LSAPR_PRIVILEGE_SET(Set);
    }

    LsarClose(&AccountHandle);
}

/**
 * @brief Makes the filtered copy of an elevated token.
 *
 * Privileged groups turn deny-only and only the privileges that the user and
 * the remaining groups are granted through LSA accounts stay.
 *
 * @param[in] TokenHandle
 * The elevated token.
 *
 * @param[out] FilteredHandle
 * Receives the filtered token.
 */
NTSTATUS
LsapFilterElevatedToken(
    _In_ HANDLE TokenHandle,
    _Out_ PHANDLE FilteredHandle)
{
    PTOKEN_USER User = NULL;
    PTOKEN_GROUPS Groups = NULL;
    PTOKEN_PRIVILEGES Privileges = NULL;
    PTOKEN_GROUPS Disable = NULL;
    PTOKEN_PRIVILEGES Delete = NULL;
    PBOOLEAN Granted = NULL;
    LSAPR_HANDLE PolicyHandle = NULL;
    ULONG Index;
    NTSTATUS Status;

    *FilteredHandle = NULL;

    Status = LsapQueryTokenBuffer(TokenHandle, TokenUser, (PVOID*)&User);
    if (NT_SUCCESS(Status))
        Status = LsapQueryTokenBuffer(TokenHandle, TokenGroups, (PVOID*)&Groups);
    if (NT_SUCCESS(Status))
        Status = LsapQueryTokenBuffer(TokenHandle, TokenPrivileges, (PVOID*)&Privileges);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Disable = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY,
                              FIELD_OFFSET(TOKEN_GROUPS, Groups[Groups->GroupCount + 1]));
    Delete = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY,
                             FIELD_OFFSET(TOKEN_PRIVILEGES, Privileges[Privileges->PrivilegeCount + 1]));
    Granted = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY,
                              (Privileges->PrivilegeCount + 1) * sizeof(*Granted));
    if (Disable == NULL || Delete == NULL || Granted == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quit;
    }

    Status = LsarOpenPolicy(NULL, NULL, 0, &PolicyHandle);
    if (!NT_SUCCESS(Status))
        goto Quit;

    LsapMarkGrantedPrivileges(PolicyHandle, User->User.Sid, Privileges, Granted);

    for (Index = 0; Index < Groups->GroupCount; Index++)
    {
        if (RtlIsElevatedRid(&Groups->Groups[Index]))
        {
            Disable->Groups[Disable->GroupCount].Sid = Groups->Groups[Index].Sid;
            Disable->Groups[Disable->GroupCount].Attributes = 0;
            Disable->GroupCount++;
        }
        else
        {
            LsapMarkGrantedPrivileges(PolicyHandle, Groups->Groups[Index].Sid, Privileges, Granted);
        }
    }

    LsarClose(&PolicyHandle);

    for (Index = 0; Index < Privileges->PrivilegeCount; Index++)
    {
        if (Granted[Index])
            continue;

        Delete->Privileges[Delete->PrivilegeCount].Luid = Privileges->Privileges[Index].Luid;
        Delete->Privileges[Delete->PrivilegeCount].Attributes = 0;
        Delete->PrivilegeCount++;
    }

    Status = NtFilterToken(TokenHandle,
                           LUA_TOKEN,
                           Disable->GroupCount ? Disable : NULL,
                           Delete->PrivilegeCount ? Delete : NULL,
                           NULL,
                           FilteredHandle);
    if (!NT_SUCCESS(Status))
        ERR("NtFilterToken failed (Status 0x%08lx)\n", Status);

Quit:
    if (Granted != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Granted);
    if (Delete != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Delete);
    if (Disable != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Disable);
    if (Privileges != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Privileges);
    if (Groups != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Groups);
    if (User != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, User);

    return Status;
}

/**
 * @brief Applies remote UAC to a network logon token.
 *
 * Local accounts that UAC covers get the filtered token at medium integrity
 * unless LocalAccountTokenFilterPolicy is set. Domain accounts keep their token.
 *
 * @param[in,out] TokenHandle
 * The network token. Replaced by the filtered one when filtering applies.
 */
NTSTATUS
LsapFilterNetworkToken(
    _Inout_ PHANDLE TokenHandle)
{
    TOKEN_MANDATORY_LABEL Label;
    PTOKEN_USER User = NULL;
    HANDLE Filtered = NULL;
    PSID LabelSid = NULL;
    BOOLEAN Split = FALSE;
    UCHAR Count;
    NTSTATUS Status;

    if (LsapReadPolicyDword(L"\\Registry\\Machine\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System",
                            L"LocalAccountTokenFilterPolicy",
                            0) != 0)
    {
        return STATUS_SUCCESS;
    }

    Status = LsapQueryTokenBuffer(*TokenHandle, TokenUser, (PVOID*)&User);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Only accounts of this machine's account domain are filtered */
    Count = *RtlSubAuthorityCountSid(User->User.Sid);
    if (AccountDomainSid == NULL ||
        Count != *RtlSubAuthorityCountSid(AccountDomainSid) + 1 ||
        !RtlEqualPrefixSid(User->User.Sid, AccountDomainSid))
    {
        goto Quit;
    }

    Status = LsapShouldSplitToken(User->User.Sid, *TokenHandle, &Split);
    if (!NT_SUCCESS(Status) || !Split)
        goto Quit;

    Status = LsapFilterElevatedToken(*TokenHandle, &Filtered);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Status = RtlAllocateAndInitializeSid(&LsapLabelAuthority, 1, SECURITY_MANDATORY_MEDIUM_RID,
                                         0, 0, 0, 0, 0, 0, 0, &LabelSid);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Label.Label.Sid = LabelSid;
    Label.Label.Attributes = SE_GROUP_INTEGRITY | SE_GROUP_INTEGRITY_ENABLED;
    Status = NtSetInformationToken(Filtered,
                                   TokenIntegrityLevel,
                                   &Label,
                                   sizeof(Label) + RtlLengthSid(LabelSid));
    if (!NT_SUCCESS(Status))
        goto Quit;

    NtClose(*TokenHandle);
    *TokenHandle = Filtered;
    Filtered = NULL;

Quit:
    if (LabelSid != NULL)
        RtlFreeSid(LabelSid);
    if (Filtered != NULL)
        NtClose(Filtered);
    RtlFreeHeap(RtlGetProcessHeap(), 0, User);
    return Status;
}

/* EOF */
