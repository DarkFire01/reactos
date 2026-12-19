/*
 * PROJECT:     Local Security Authority Server DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Virtual account logons of the built in Negotiate package
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "lsasrv.h"

/* Virtual accounts live in S-1-5-80 through S-1-5-111 */
#define VIRTUAL_RID_FIRST           80
#define VIRTUAL_RID_LAST            111
#define VIRTUAL_RID_SERVICE         80
#define VIRTUAL_RID_TASK            87

/* The PRIMARY_CRED_UPDATE flag, the store never keeps it */
#define NEG_CRED_UPDATE             0x00000004

#define VIRTUAL_GROUP_ATTRIBUTES    (SE_GROUP_MANDATORY | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_ENABLED)

/* Passwords that mark a logon as a virtual account logon */
static const WCHAR VirtualMarkerMachine[] = L"_VIRTUALACCOUNT_fe6855ca-7a08-4edd-9134-767b823cbd01";
static const WCHAR VirtualMarkerUser[] = L"_VIRTUALACCOUNT_fd9d2ee1-ff72-459c-b66f-71135f5e41ca";

/* The first process to log on an NT SERVICE account owns that range */
static ULONG ServiceRangeOwner;

static const LUID SystemLogonId = SYSTEM_LUID;

VOID
NTAPI
LsaIFree_LSAPR_POLICY_INFORMATION(
    _In_ POLICY_INFORMATION_CLASS InformationClass,
    _In_ PLSAPR_POLICY_INFORMATION PolicyInformation);


static
BOOLEAN
NegRelocateString(
    _Inout_ PUNICODE_STRING String,
    _In_ PVOID LocalBase,
    _In_ PVOID ClientBase,
    _In_ ULONG BufferSize)
{
    ULONG_PTR Offset;

    if (String->Length == 0)
    {
        String->Buffer = NULL;
        String->MaximumLength = 0;
        return TRUE;
    }

    if ((String->Length & 1) || String->Buffer == NULL)
        return FALSE;

    Offset = (ULONG_PTR)String->Buffer - (ULONG_PTR)ClientBase;
    if (Offset < sizeof(MSV1_0_INTERACTIVE_LOGON) ||
        Offset > BufferSize ||
        BufferSize - Offset < String->Length)
    {
        return FALSE;
    }

    String->Buffer = (PWSTR)((PUCHAR)LocalBase + Offset);
    String->MaximumLength = String->Length;
    return TRUE;
}


static
BOOLEAN
NegPasswordIs(
    _In_ PCUNICODE_STRING Password,
    _In_ PCWSTR Marker)
{
    UNICODE_STRING MarkerString;

    RtlInitUnicodeString(&MarkerString, Marker);
    return RtlEqualUnicodeString(Password, &MarkerString, FALSE);
}


static
PUNICODE_STRING
NegDuplicateString(
    _In_ PCUNICODE_STRING Source)
{
    PUNICODE_STRING Copy;

    Copy = LsapAllocateHeapZero(sizeof(*Copy));
    if (Copy == NULL)
        return NULL;

    Copy->MaximumLength = Source->Length + sizeof(WCHAR);
    Copy->Buffer = LsapAllocateHeapZero(Copy->MaximumLength);
    if (Copy->Buffer == NULL)
    {
        LsapFreeHeap(Copy);
        return NULL;
    }

    RtlCopyUnicodeString(Copy, Source);
    return Copy;
}


static
VOID
NegFreeString(
    _In_opt_ PUNICODE_STRING String)
{
    if (String == NULL)
        return;

    if (String->Buffer != NULL)
        LsapFreeHeap(String->Buffer);

    LsapFreeHeap(String);
}


static
PSID
NegCopySid(
    _In_ PSID Sid)
{
    ULONG Length = RtlLengthSid(Sid);
    PSID Copy;

    Copy = LsapAllocateHeapZero(Length);
    if (Copy != NULL)
        RtlCopySid(Length, Copy, Sid);

    return Copy;
}


/* Resolves Domain\User through the LSA lookup, mapped names included */
static
NTSTATUS
NegLookupAccountSid(
    _In_ PCUNICODE_STRING DomainName,
    _In_ PCUNICODE_STRING UserName,
    _Outptr_ PSID *AccountSid)
{
    PLSAPR_REFERENCED_DOMAIN_LIST Domains = NULL;
    LSAPR_TRANSLATED_SIDS_EX2 Sids = {0, NULL};
    RPC_UNICODE_STRING FullName;
    DWORD MappedCount = 0;
    ULONG Length;
    ULONG i;
    NTSTATUS Status;

    *AccountSid = NULL;

    Length = DomainName->Length + sizeof(WCHAR) + UserName->Length;
    if (Length > MAXUSHORT - sizeof(WCHAR))
        return STATUS_INVALID_PARAMETER;

    FullName.Buffer = LsapAllocateHeapZero(Length + sizeof(WCHAR));
    if (FullName.Buffer == NULL)
        return STATUS_NO_MEMORY;

    RtlCopyMemory(FullName.Buffer, DomainName->Buffer, DomainName->Length);
    FullName.Buffer[DomainName->Length / sizeof(WCHAR)] = L'\\';
    RtlCopyMemory(&FullName.Buffer[DomainName->Length / sizeof(WCHAR) + 1],
                  UserName->Buffer,
                  UserName->Length);
    FullName.Length = (USHORT)Length;
    FullName.MaximumLength = (USHORT)(Length + sizeof(WCHAR));

    Status = LsapLookupNames(1,
                             &FullName,
                             &Domains,
                             &Sids,
                             LsapLookupWksta,
                             &MappedCount,
                             0,
                             0);

    LsapFreeHeap(FullName.Buffer);

    if (NT_SUCCESS(Status) && Status != STATUS_SOME_NOT_MAPPED && Sids.Entries == 1 && Sids.Sids[0].Sid != NULL)
    {
        *AccountSid = NegCopySid(Sids.Sids[0].Sid);
        if (*AccountSid == NULL)
            Status = STATUS_NO_MEMORY;
    }
    else if (NT_SUCCESS(Status))
    {
        Status = STATUS_NONE_MAPPED;
    }

    if (Sids.Sids != NULL)
    {
        for (i = 0; i < Sids.Entries; i++)
        {
            if (Sids.Sids[i].Sid != NULL)
                MIDL_user_free(Sids.Sids[i].Sid);
        }
        MIDL_user_free(Sids.Sids);
    }

    if (Domains != NULL)
    {
        for (i = 0; i < Domains->Entries; i++)
        {
            if (Domains->Domains[i].Name.Buffer != NULL)
                MIDL_user_free(Domains->Domains[i].Name.Buffer);
            if (Domains->Domains[i].Sid != NULL)
                MIDL_user_free(Domains->Domains[i].Sid);
        }
        if (Domains->Domains != NULL)
            MIDL_user_free(Domains->Domains);
        MIDL_user_free(Domains);
    }

    return Status;
}


static
BOOLEAN
NegIsVirtualAccountSid(
    _In_ PSID Sid,
    _Out_ PULONG RangeRid)
{
    static const SID_IDENTIFIER_AUTHORITY NtAuth = {SECURITY_NT_AUTHORITY};
    UCHAR Count = *RtlSubAuthorityCountSid(Sid);
    ULONG Rid;

    *RangeRid = 0;

    if (Count == 0)
        return FALSE;

    if (RtlCompareMemory(RtlIdentifierAuthoritySid(Sid), &NtAuth, sizeof(NtAuth)) != sizeof(NtAuth))
        return FALSE;

    Rid = *RtlSubAuthoritySid(Sid, 0);
    if (Rid < VIRTUAL_RID_FIRST || Rid > VIRTUAL_RID_LAST)
        return FALSE;

    /* S-1-5-X-0 is the group of the range, never an account */
    if (Count == 2 && *RtlSubAuthoritySid(Sid, 1) == 0)
        return FALSE;

    *RangeRid = Rid;
    return TRUE;
}


static
NTSTATUS
NegCheckRangeRestriction(
    _In_ ULONG RangeRid,
    _In_ ULONG CallerProcessId)
{
    ULONG Owner;

    if (RangeRid == VIRTUAL_RID_SERVICE)
    {
        Owner = InterlockedCompareExchange((PLONG)&ServiceRangeOwner, (LONG)CallerProcessId, 0);
        if (Owner != 0 && Owner != CallerProcessId)
            return STATUS_ACCESS_DENIED;
    }
    else if (RangeRid == VIRTUAL_RID_TASK)
    {
        /* Only the task scheduler may log on task accounts */
        return STATUS_ACCESS_DENIED;
    }

    return STATUS_SUCCESS;
}


/* Tokens of the built in and virtual accounts expire on 1 January 3000, 01:01:01.001 */
static
VOID
NegSetTokenExpiry(
    _Out_ PLARGE_INTEGER Expiry)
{
    TIME_FIELDS Fields;

    Fields.Year = 3000;
    Fields.Month = 1;
    Fields.Day = 1;
    Fields.Hour = 1;
    Fields.Minute = 1;
    Fields.Second = 1;
    Fields.Milliseconds = 1;
    Fields.Weekday = 1;

    if (!RtlTimeFieldsToTime(&Fields, Expiry))
        Expiry->QuadPart = MAXLONGLONG;
}


static
VOID
NegFreeTokenInformation(
    _In_ PLSA_TOKEN_INFORMATION_V1 TokenInfo)
{
    ULONG i;

    if (TokenInfo->User.User.Sid != NULL)
        LsapFreeHeap(TokenInfo->User.User.Sid);

    if (TokenInfo->Groups != NULL)
    {
        for (i = 0; i < TokenInfo->Groups->GroupCount; i++)
        {
            if (TokenInfo->Groups->Groups[i].Sid != NULL)
                LsapFreeHeap(TokenInfo->Groups->Groups[i].Sid);
        }
        LsapFreeHeap(TokenInfo->Groups);
    }

    if (TokenInfo->PrimaryGroup.PrimaryGroup != NULL)
        LsapFreeHeap(TokenInfo->PrimaryGroup.PrimaryGroup);

    if (TokenInfo->Privileges != NULL)
        LsapFreeHeap(TokenInfo->Privileges);

    if (TokenInfo->Owner.Owner != NULL)
        LsapFreeHeap(TokenInfo->Owner.Owner);

    if (TokenInfo->DefaultDacl.DefaultDacl != NULL)
        LsapFreeHeap(TokenInfo->DefaultDacl.DefaultDacl);

    LsapFreeHeap(TokenInfo);
}


/*
 * Token of a virtual or built in service account: the user SID also owns the
 * token and is its primary group, groups are BUILTIN\Users, for a virtual
 * account the S-1-5-X-0 range group, and the SAM resource groups of the
 * account. The default DACL gives SYSTEM and the account full access.
 * RangeRid is 0 for a built in service account.
 */
static
NTSTATUS
NegBuildTokenInformation(
    _In_ PSID UserSid,
    _In_ ULONG RangeRid,
    _Outptr_ PLSA_TOKEN_INFORMATION_V1 *TokenInformation)
{
    static SID_IDENTIFIER_AUTHORITY NtAuth = {SECURITY_NT_AUTHORITY};
    PLSA_TOKEN_INFORMATION_V1 TokenInfo;
    PTOKEN_GROUPS ResourceGroups = NULL;
    PSID RangeGroupSid = NULL;
    PSID UsersSid = NULL;
    PACL Dacl;
    ULONG DaclSize;
    ULONG Count;
    ULONG i;
    NTSTATUS Status;

    *TokenInformation = NULL;

    TokenInfo = LsapAllocateHeapZero(sizeof(*TokenInfo));
    if (TokenInfo == NULL)
        return STATUS_NO_MEMORY;

    NegSetTokenExpiry(&TokenInfo->ExpirationTime);

    Status = LsapQueryResourceGroups(UserSid, &ResourceGroups);
    if (!NT_SUCCESS(Status))
        goto Done;

    Count = 2 + (ResourceGroups ? ResourceGroups->GroupCount : 0);

    if (RangeRid != 0)
    {
        Status = RtlAllocateAndInitializeSid(&NtAuth, 2, RangeRid, 0, 0, 0, 0, 0, 0, 0, &RangeGroupSid);
        if (!NT_SUCCESS(Status))
            goto Done;
    }

    Status = RtlAllocateAndInitializeSid(&NtAuth, 2,
                                         SECURITY_BUILTIN_DOMAIN_RID,
                                         DOMAIN_ALIAS_RID_USERS,
                                         0, 0, 0, 0, 0, 0, &UsersSid);
    if (!NT_SUCCESS(Status))
        goto Done;

    TokenInfo->User.User.Sid = NegCopySid(UserSid);
    TokenInfo->PrimaryGroup.PrimaryGroup = NegCopySid(UserSid);
    TokenInfo->Owner.Owner = NegCopySid(UserSid);
    TokenInfo->Groups = LsapAllocateHeapZero(FIELD_OFFSET(TOKEN_GROUPS, Groups[Count]));
    if (TokenInfo->User.User.Sid == NULL ||
        TokenInfo->PrimaryGroup.PrimaryGroup == NULL ||
        TokenInfo->Owner.Owner == NULL ||
        TokenInfo->Groups == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Done;
    }

    TokenInfo->Groups->Groups[0].Sid = NegCopySid(UsersSid);
    TokenInfo->Groups->Groups[0].Attributes = VIRTUAL_GROUP_ATTRIBUTES;
    TokenInfo->Groups->GroupCount = 1;
    if (TokenInfo->Groups->Groups[0].Sid == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Done;
    }

    if (RangeGroupSid != NULL)
    {
        TokenInfo->Groups->Groups[1].Sid = NegCopySid(RangeGroupSid);
        TokenInfo->Groups->Groups[1].Attributes = VIRTUAL_GROUP_ATTRIBUTES;
        TokenInfo->Groups->GroupCount = 2;
        if (TokenInfo->Groups->Groups[1].Sid == NULL)
        {
            Status = STATUS_NO_MEMORY;
            goto Done;
        }
    }

    /* The SIDs move over, the list itself is freed below */
    for (i = 0; ResourceGroups != NULL && i < ResourceGroups->GroupCount; i++)
    {
        TokenInfo->Groups->Groups[TokenInfo->Groups->GroupCount++] = ResourceGroups->Groups[i];
        ResourceGroups->Groups[i].Sid = NULL;
    }

    DaclSize = sizeof(ACL) +
               2 * FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) +
               RtlLengthSid(LsapLocalSystemSid) +
               RtlLengthSid(UserSid);
    Dacl = LsapAllocateHeapZero(DaclSize);
    if (Dacl == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Done;
    }
    TokenInfo->DefaultDacl.DefaultDacl = Dacl;

    Status = RtlCreateAcl(Dacl, DaclSize, ACL_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlAddAccessAllowedAce(Dacl, ACL_REVISION, GENERIC_ALL, LsapLocalSystemSid);
    if (NT_SUCCESS(Status))
        Status = RtlAddAccessAllowedAce(Dacl, ACL_REVISION, GENERIC_ALL, UserSid);

Done:
    if (ResourceGroups != NULL)
    {
        for (i = 0; i < ResourceGroups->GroupCount; i++)
        {
            if (ResourceGroups->Groups[i].Sid != NULL)
                LsapFreeHeap(ResourceGroups->Groups[i].Sid);
        }
        LsapFreeHeap(ResourceGroups);
    }
    if (RangeGroupSid != NULL)
        RtlFreeSid(RangeGroupSid);
    if (UsersSid != NULL)
        RtlFreeSid(UsersSid);

    if (!NT_SUCCESS(Status))
    {
        NegFreeTokenInformation(TokenInfo);
        return Status;
    }

    *TokenInformation = TokenInfo;
    return STATUS_SUCCESS;
}


static
NTSTATUS
NegCopySystemCreds(
    _Inout_ PLSAP_PRIMARY_CRED Creds);


NTSTATUS
LsapNegVirtualLogon(
    _In_ SECURITY_LOGON_TYPE LogonType,
    _Inout_updates_bytes_(SubmitBufferSize) PVOID ProtocolSubmitBuffer,
    _In_ PVOID ClientBufferBase,
    _In_ ULONG SubmitBufferSize,
    _Out_ PLUID LogonId,
    _Out_ PLSA_TOKEN_INFORMATION_TYPE TokenInformationType,
    _Outptr_ PVOID *TokenInformation,
    _Outptr_ PUNICODE_STRING *AccountName,
    _Outptr_ PUNICODE_STRING *AuthenticatingAuthority,
    _Outptr_ PUNICODE_STRING *MachineName,
    _Inout_ PLSAP_PRIMARY_CRED PrimaryCredentials)
{
    PMSV1_0_INTERACTIVE_LOGON Logon = ProtocolSubmitBuffer;
    PLSA_TOKEN_INFORMATION_V1 TokenInfo = NULL;
    LSAP_CLIENT_INFO ClientInfo;
    BOOLEAN SessionCreated = FALSE;
    PSID UserSid = NULL;
    ULONG RangeRid;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(LogonType);

    *TokenInformation = NULL;
    *AccountName = NULL;
    *AuthenticatingAuthority = NULL;
    *MachineName = NULL;

    if (SubmitBufferSize < sizeof(*Logon))
        return STATUS_INVALID_PARAMETER;

    /* From here on the request is treated as an interactive one */
    Logon->MessageType = MsV1_0InteractiveLogon;

    if (!NegRelocateString(&Logon->LogonDomainName, Logon, ClientBufferBase, SubmitBufferSize) ||
        !NegRelocateString(&Logon->UserName, Logon, ClientBufferBase, SubmitBufferSize) ||
        !NegRelocateString(&Logon->Password, Logon, ClientBufferBase, SubmitBufferSize))
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* An empty password counts as the machine credential marker */
    if (Logon->Password.Length != 0 &&
        !NegPasswordIs(&Logon->Password, VirtualMarkerMachine) &&
        !NegPasswordIs(&Logon->Password, VirtualMarkerUser))
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* Only SYSTEM holding TCB may create virtual account logons */
    Status = LsapGetClientInfo(&ClientInfo);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!ClientInfo.HasTcbPrivilege || !RtlEqualLuid(&ClientInfo.LogonId, &SystemLogonId))
        return STATUS_ACCESS_DENIED;

    if (Logon->UserName.Length == 0)
        return STATUS_INVALID_PARAMETER;

    Status = NegLookupAccountSid(&Logon->LogonDomainName, &Logon->UserName, &UserSid);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!NegIsVirtualAccountSid(UserSid, &RangeRid))
    {
        Status = STATUS_ACCESS_DENIED;
        goto Done;
    }

    Status = NegCheckRangeRestriction(RangeRid, ClientInfo.ProcessID);
    if (!NT_SUCCESS(Status))
        goto Done;

    Status = NtAllocateLocallyUniqueId(LogonId);
    if (!NT_SUCCESS(Status))
        goto Done;

    /* With the machine marker the account uses the machine credentials off the box */
    if (Logon->Password.Length == 0 || NegPasswordIs(&Logon->Password, VirtualMarkerMachine))
    {
        Status = NegCopySystemCreds(PrimaryCredentials);
        if (!NT_SUCCESS(Status))
            goto Done;

        if (PrimaryCredentials->UserSid != NULL)
        {
            LsapFreeHeap(PrimaryCredentials->UserSid);
            PrimaryCredentials->UserSid = NULL;
        }
    }

    PrimaryCredentials->LogonId = *LogonId;

    Status = LsapCreateLogonSession(LogonId);
    if (!NT_SUCCESS(Status))
        goto Done;
    SessionCreated = TRUE;

    Status = NegBuildTokenInformation(UserSid, RangeRid, &TokenInfo);
    if (!NT_SUCCESS(Status))
        goto Done;

    *AccountName = NegDuplicateString(&Logon->UserName);
    *AuthenticatingAuthority = NegDuplicateString(&Logon->LogonDomainName);
    *MachineName = LsapAllocateHeapZero(sizeof(UNICODE_STRING));
    if (*AccountName == NULL || *AuthenticatingAuthority == NULL || *MachineName == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Done;
    }

    *TokenInformationType = LsaTokenInformationV1;
    *TokenInformation = TokenInfo;
    TokenInfo = NULL;

Done:
    if (Logon->Password.Buffer != NULL)
        RtlSecureZeroMemory(Logon->Password.Buffer, Logon->Password.Length);

    if (UserSid != NULL)
        LsapFreeHeap(UserSid);

    if (!NT_SUCCESS(Status))
    {
        if (TokenInfo != NULL)
            NegFreeTokenInformation(TokenInfo);

        NegFreeString(*AccountName);
        NegFreeString(*AuthenticatingAuthority);
        if (*MachineName != NULL)
            LsapFreeHeap(*MachineName);
        *AccountName = NULL;
        *AuthenticatingAuthority = NULL;
        *MachineName = NULL;

        if (SessionCreated)
            LsapDeleteLogonSession(LogonId);
    }

    return Status;
}

typedef struct _NEG_SERVICE_ACCOUNT
{
    PCWSTR Name;
    ULONG Rid;
    ULONG LogonIdLow;
} NEG_SERVICE_ACCOUNT, *PNEG_SERVICE_ACCOUNT;

/* NT AUTHORITY accounts that log on without a password, in the order they are matched */
static const NEG_SERVICE_ACCOUNT NegServiceAccounts[] =
{
    {L"LocalService",   SECURITY_LOCAL_SERVICE_RID,   0x3E5},
    {L"NetworkService", SECURITY_NETWORK_SERVICE_RID, 0x3E4},
    {L"SYSTEM",         SECURITY_LOCAL_SYSTEM_RID,    0x3E7},
    {L"IUSR",           SECURITY_IUSER_RID,           0x3E3},
};

static const UNICODE_STRING NegNtAuthorityName = RTL_CONSTANT_STRING(L"NT AUTHORITY");

/* Machine account credentials that SYSTEM and NETWORK SERVICE use off the box */
static RTL_SRWLOCK NegSystemCredsLock = RTL_SRWLOCK_INIT;
static LSAP_PRIMARY_CRED NegSystemCreds;
static BOOLEAN NegSystemCredsValid;


static
VOID
NegServiceSid(
    _In_ const NEG_SERVICE_ACCOUNT *Account,
    _Out_ PSID Sid)
{
    static SID_IDENTIFIER_AUTHORITY NtAuth = {SECURITY_NT_AUTHORITY};

    RtlInitializeSid(Sid, &NtAuth, 1);
    *RtlSubAuthoritySid(Sid, 0) = Account->Rid;
}


/* Localized names of the account, the English ones when the SID has no entry */
static
VOID
NegServiceNames(
    _In_ const NEG_SERVICE_ACCOUNT *Account,
    _Out_ PUNICODE_STRING Name,
    _Out_ PUNICODE_STRING Domain)
{
    SID Sid;

    NegServiceSid(Account, &Sid);
    if (LsapGetWellKnownNames(&Sid, Name, Domain))
        return;

    RtlInitUnicodeString(Name, Account->Name);
    *Domain = NegNtAuthorityName;
}


/* Works on a copy, MSV1_0 still needs the untouched buffer when this is no built in account */
static
const NEG_SERVICE_ACCOUNT *
NegFindServiceAccount(
    _In_ PVOID ProtocolSubmitBuffer,
    _In_ PVOID ClientBufferBase,
    _In_ ULONG SubmitBufferSize)
{
    const NEG_SERVICE_ACCOUNT *Found = NULL;
    PMSV1_0_INTERACTIVE_LOGON Logon;
    UNICODE_STRING Name;
    UNICODE_STRING Domain;
    ULONG i;

    if (SubmitBufferSize < sizeof(*Logon) ||
        ((PMSV1_0_INTERACTIVE_LOGON)ProtocolSubmitBuffer)->MessageType != MsV1_0InteractiveLogon)
    {
        return NULL;
    }

    Logon = LsapAllocateHeapZero(SubmitBufferSize);
    if (Logon == NULL)
        return NULL;

    RtlCopyMemory(Logon, ProtocolSubmitBuffer, SubmitBufferSize);

    if (!NegRelocateString(&Logon->LogonDomainName, Logon, ClientBufferBase, SubmitBufferSize) ||
        !NegRelocateString(&Logon->UserName, Logon, ClientBufferBase, SubmitBufferSize))
    {
        goto Done;
    }

    /* The English names are always accepted */
    if (RtlEqualUnicodeString(&Logon->LogonDomainName, &NegNtAuthorityName, TRUE))
    {
        for (i = 0; i < ARRAYSIZE(NegServiceAccounts); i++)
        {
            RtlInitUnicodeString(&Name, NegServiceAccounts[i].Name);
            if (RtlEqualUnicodeString(&Logon->UserName, &Name, TRUE))
            {
                Found = &NegServiceAccounts[i];
                goto Done;
            }
        }
    }

    /* Then the names of the installed language */
    for (i = 0; i < ARRAYSIZE(NegServiceAccounts); i++)
    {
        NegServiceNames(&NegServiceAccounts[i], &Name, &Domain);
        if (RtlEqualUnicodeString(&Logon->LogonDomainName, &Domain, TRUE) &&
            RtlEqualUnicodeString(&Logon->UserName, &Name, TRUE))
        {
            Found = &NegServiceAccounts[i];
            break;
        }
    }

Done:
    RtlSecureZeroMemory(Logon, SubmitBufferSize);
    LsapFreeHeap(Logon);
    return Found;
}


static
NTSTATUS
NegCopyString(
    _Out_ PUNICODE_STRING Destination,
    _In_ PCUNICODE_STRING Source)
{
    RtlInitEmptyUnicodeString(Destination, NULL, 0);
    if (Source->Buffer == NULL)
        return STATUS_SUCCESS;

    Destination->Buffer = LsapAllocateHeapZero(Source->Length + sizeof(WCHAR));
    if (Destination->Buffer == NULL)
        return STATUS_NO_MEMORY;

    RtlCopyMemory(Destination->Buffer, Source->Buffer, Source->Length);
    Destination->Length = Source->Length;
    Destination->MaximumLength = Source->Length + sizeof(WCHAR);
    return STATUS_SUCCESS;
}


static
VOID
NegFreeCredString(
    _Inout_ PUNICODE_STRING String)
{
    if (String->Buffer != NULL)
    {
        RtlSecureZeroMemory(String->Buffer, String->MaximumLength);
        LsapFreeHeap(String->Buffer);
    }

    RtlInitEmptyUnicodeString(String, NULL, 0);
}


/* Releases the names, secrets and SID that NegCopyCreds put into Creds */
static
VOID
NegFreeCreds(
    _Inout_ PLSAP_PRIMARY_CRED Creds)
{
    NegFreeCredString(&Creds->DownlevelName);
    NegFreeCredString(&Creds->DomainName);
    NegFreeCredString(&Creds->DnsDomainName);
    NegFreeCredString(&Creds->Password);
    NegFreeCredString(&Creds->OldPassword);

    if (Creds->UserSid != NULL)
    {
        LsapFreeHeap(Creds->UserSid);
        Creds->UserSid = NULL;
    }
}


/* Replaces the names, secrets, SID and flags of Destination with copies of Source */
static
NTSTATUS
NegCopyCreds(
    _In_ PLSAP_PRIMARY_CRED Source,
    _Inout_ PLSAP_PRIMARY_CRED Destination)
{
    NTSTATUS Status;

    NegFreeCreds(Destination);

    Status = NegCopyString(&Destination->DomainName, &Source->DomainName);
    if (NT_SUCCESS(Status))
        Status = NegCopyString(&Destination->DnsDomainName, &Source->DnsDomainName);
    if (NT_SUCCESS(Status))
        Status = NegCopyString(&Destination->DownlevelName, &Source->DownlevelName);
    if (NT_SUCCESS(Status))
        Status = NegCopyString(&Destination->Password, &Source->Password);
    if (NT_SUCCESS(Status))
        Status = NegCopyString(&Destination->OldPassword, &Source->OldPassword);
    if (NT_SUCCESS(Status) && Source->UserSid != NULL)
    {
        Destination->UserSid = NegCopySid(Source->UserSid);
        if (Destination->UserSid == NULL)
            Status = STATUS_NO_MEMORY;
    }

    if (!NT_SUCCESS(Status))
    {
        NegFreeCreds(Destination);
        return Status;
    }

    Destination->Flags = Source->Flags;
    return STATUS_SUCCESS;
}


/*
 * Until the SYSTEM session is given credentials the machine account is
 * COMPUTERNAME$ in the primary domain or workgroup, with no password.
 */
static
NTSTATUS
NegLoadDefaultSystemCreds(
    _Out_ PLSAP_PRIMARY_CRED Creds)
{
    WCHAR Computer[MAX_COMPUTERNAME_LENGTH + 2];
    PLSAPR_POLICY_INFORMATION PolicyInfo = NULL;
    LSAPR_HANDLE PolicyHandle = NULL;
    UNICODE_STRING Name;
    DWORD Length = MAX_COMPUTERNAME_LENGTH + 1;
    NTSTATUS Status;

    RtlZeroMemory(Creds, sizeof(*Creds));

    if (!GetComputerNameW(Computer, &Length))
        return STATUS_UNSUCCESSFUL;

    Computer[Length++] = L'$';
    Name.Buffer = Computer;
    Name.Length = (USHORT)(Length * sizeof(WCHAR));
    Name.MaximumLength = Name.Length;

    Status = NegCopyString(&Creds->DownlevelName, &Name);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = LsarOpenPolicy(NULL, NULL, POLICY_VIEW_LOCAL_INFORMATION, &PolicyHandle);
    if (NT_SUCCESS(Status))
    {
        Status = LsarQueryInformationPolicy(PolicyHandle, PolicyPrimaryDomainInformation, &PolicyInfo);
        LsarClose(&PolicyHandle);
    }

    if (NT_SUCCESS(Status))
    {
        Status = NegCopyString(&Creds->DomainName,
                               (PUNICODE_STRING)&PolicyInfo->PolicyPrimaryDomInfo.Name);
        LsaIFree_LSAPR_POLICY_INFORMATION(PolicyPrimaryDomainInformation, PolicyInfo);
    }

    if (!NT_SUCCESS(Status))
        NegFreeCreds(Creds);

    return Status;
}


/* Copies the machine account credentials into Creds */
static
NTSTATUS
NegCopySystemCreds(
    _Inout_ PLSAP_PRIMARY_CRED Creds)
{
    LSAP_PRIMARY_CRED Defaults;
    NTSTATUS Status;

    RtlAcquireSRWLockExclusive(&NegSystemCredsLock);

    if (!NegSystemCredsValid)
    {
        Status = NegLoadDefaultSystemCreds(&Defaults);
        if (NT_SUCCESS(Status))
        {
            NegSystemCreds = Defaults;
            NegSystemCredsValid = TRUE;
        }
    }

    if (NegSystemCredsValid)
        Status = NegCopyCreds(&NegSystemCreds, Creds);
    else
        Status = STATUS_NO_SUCH_LOGON_SESSION;

    RtlReleaseSRWLockExclusive(&NegSystemCredsLock);
    return Status;
}


/**
 * @brief Keeps the credentials given to the SYSTEM logon session as the machine account.
 */
VOID
LsapNegAcceptCredentials(
    _In_ PLSAP_PRIMARY_CRED PrimaryCredentials)
{
    NTSTATUS Status;

    if (!RtlEqualLuid(&PrimaryCredentials->LogonId, &SystemLogonId))
        return;

    RtlAcquireSRWLockExclusive(&NegSystemCredsLock);

    Status = NegCopyCreds(PrimaryCredentials, &NegSystemCreds);
    NegSystemCredsValid = NT_SUCCESS(Status);
    NegSystemCreds.Flags &= ~NEG_CRED_UPDATE;

    RtlReleaseSRWLockExclusive(&NegSystemCredsLock);
}


static
NTSTATUS
NegQueryToken(
    _In_ HANDLE Token,
    _In_ TOKEN_INFORMATION_CLASS Class,
    _Outptr_ PVOID *Buffer)
{
    ULONG Length = 0;
    NTSTATUS Status;

    *Buffer = NULL;

    Status = NtQueryInformationToken(Token, Class, NULL, 0, &Length);
    if (Status != STATUS_BUFFER_TOO_SMALL || Length == 0)
        return NT_SUCCESS(Status) ? STATUS_INVALID_PARAMETER : Status;

    *Buffer = LsapAllocateHeapZero(Length);
    if (*Buffer == NULL)
        return STATUS_NO_MEMORY;

    Status = NtQueryInformationToken(Token, Class, *Buffer, Length, &Length);
    if (!NT_SUCCESS(Status))
    {
        LsapFreeHeap(*Buffer);
        *Buffer = NULL;
    }

    return Status;
}


/*
 * SYSTEM logons take the groups, privileges, owner, primary group and default
 * DACL of the token the calling SYSTEM thread runs with, impersonation token
 * included, with LocalSystem as the user.
 */
static
NTSTATUS
NegBuildSystemTokenInformation(
    _Outptr_ PLSA_TOKEN_INFORMATION_V1 *TokenInformation)
{
    PLSA_TOKEN_INFORMATION_V1 TokenInfo;
    PTOKEN_GROUPS Groups = NULL;
    PTOKEN_PRIVILEGES Privileges = NULL;
    PTOKEN_PRIMARY_GROUP PrimaryGroup = NULL;
    PTOKEN_OWNER Owner = NULL;
    PTOKEN_DEFAULT_DACL DefaultDacl = NULL;
    HANDLE Token = NULL;
    ULONG Length;
    ULONG i;
    NTSTATUS Status;

    *TokenInformation = NULL;

    TokenInfo = LsapAllocateHeapZero(sizeof(*TokenInfo));
    if (TokenInfo == NULL)
        return STATUS_NO_MEMORY;

    NegSetTokenExpiry(&TokenInfo->ExpirationTime);

    Status = LsapOpenClientToken(&Token);
    if (!NT_SUCCESS(Status))
        goto Done;

    Status = NegQueryToken(Token, TokenDefaultDacl, (PVOID *)&DefaultDacl);
    if (NT_SUCCESS(Status))
        Status = NegQueryToken(Token, TokenPrivileges, (PVOID *)&Privileges);
    if (NT_SUCCESS(Status))
        Status = NegQueryToken(Token, TokenGroups, (PVOID *)&Groups);
    if (NT_SUCCESS(Status))
        Status = NegQueryToken(Token, TokenPrimaryGroup, (PVOID *)&PrimaryGroup);
    if (NT_SUCCESS(Status))
        Status = NegQueryToken(Token, TokenOwner, (PVOID *)&Owner);
    if (!NT_SUCCESS(Status))
        goto Done;

    TokenInfo->User.User.Sid = NegCopySid(LsapLocalSystemSid);
    TokenInfo->PrimaryGroup.PrimaryGroup = NegCopySid(PrimaryGroup->PrimaryGroup);
    TokenInfo->Owner.Owner = NegCopySid(Owner->Owner);
    TokenInfo->Groups = LsapAllocateHeapZero(FIELD_OFFSET(TOKEN_GROUPS, Groups[Groups->GroupCount]));
    if (TokenInfo->User.User.Sid == NULL ||
        TokenInfo->PrimaryGroup.PrimaryGroup == NULL ||
        TokenInfo->Owner.Owner == NULL ||
        TokenInfo->Groups == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Done;
    }

    for (i = 0; i < Groups->GroupCount; i++)
    {
        TokenInfo->Groups->Groups[i].Sid = NegCopySid(Groups->Groups[i].Sid);
        if (TokenInfo->Groups->Groups[i].Sid == NULL)
        {
            Status = STATUS_NO_MEMORY;
            goto Done;
        }

        TokenInfo->Groups->Groups[i].Attributes = Groups->Groups[i].Attributes;
        TokenInfo->Groups->GroupCount++;
    }

    Length = FIELD_OFFSET(TOKEN_PRIVILEGES, Privileges[Privileges->PrivilegeCount]);
    TokenInfo->Privileges = LsapAllocateHeapZero(Length);
    if (TokenInfo->Privileges == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Done;
    }
    RtlCopyMemory(TokenInfo->Privileges, Privileges, Length);

    if (DefaultDacl->DefaultDacl != NULL)
    {
        Length = DefaultDacl->DefaultDacl->AclSize;
        TokenInfo->DefaultDacl.DefaultDacl = LsapAllocateHeapZero(Length);
        if (TokenInfo->DefaultDacl.DefaultDacl == NULL)
        {
            Status = STATUS_NO_MEMORY;
            goto Done;
        }
        RtlCopyMemory(TokenInfo->DefaultDacl.DefaultDacl, DefaultDacl->DefaultDacl, Length);
    }

Done:
    if (Token != NULL)
        NtClose(Token);
    if (Groups != NULL)
        LsapFreeHeap(Groups);
    if (Privileges != NULL)
        LsapFreeHeap(Privileges);
    if (PrimaryGroup != NULL)
        LsapFreeHeap(PrimaryGroup);
    if (Owner != NULL)
        LsapFreeHeap(Owner);
    if (DefaultDacl != NULL)
        LsapFreeHeap(DefaultDacl);

    if (!NT_SUCCESS(Status))
    {
        NegFreeTokenInformation(TokenInfo);
        return Status;
    }

    *TokenInformation = TokenInfo;
    return STATUS_SUCCESS;
}


/**
 * @brief Service logon of SYSTEM, LOCAL SERVICE, NETWORK SERVICE or IUSR.
 *
 * Sets Handled when the request names one of these accounts, by its English or
 * localized name. Only SYSTEM may log them on, no password is checked and the
 * fixed logon session is used. SYSTEM and NETWORK SERVICE carry the machine
 * account credentials.
 */
NTSTATUS
LsapNegServiceLogon(
    _In_ PVOID ProtocolSubmitBuffer,
    _In_ PVOID ClientBufferBase,
    _In_ ULONG SubmitBufferSize,
    _Out_ PBOOLEAN Handled,
    _Out_ PLUID LogonId,
    _Out_ PLSA_TOKEN_INFORMATION_TYPE TokenInformationType,
    _Outptr_ PVOID *TokenInformation,
    _Outptr_ PUNICODE_STRING *AccountName,
    _Outptr_ PUNICODE_STRING *AuthenticatingAuthority,
    _Outptr_ PUNICODE_STRING *MachineName,
    _Inout_ PLSAP_PRIMARY_CRED PrimaryCredentials)
{
    const NEG_SERVICE_ACCOUNT *Account;
    PLSA_TOKEN_INFORMATION_V1 TokenInfo = NULL;
    LSAP_CLIENT_INFO ClientInfo;
    UNICODE_STRING Name;
    UNICODE_STRING Domain;
    SID UserSid;
    NTSTATUS Status;

    *Handled = FALSE;
    *TokenInformation = NULL;
    *AccountName = NULL;
    *AuthenticatingAuthority = NULL;
    *MachineName = NULL;

    Account = NegFindServiceAccount(ProtocolSubmitBuffer, ClientBufferBase, SubmitBufferSize);
    if (Account == NULL)
        return STATUS_SUCCESS;

    *Handled = TRUE;

    Status = LsapGetClientInfo(&ClientInfo);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!RtlEqualLuid(&ClientInfo.LogonId, &SystemLogonId))
        return STATUS_ACCESS_DENIED;

    LogonId->LowPart = Account->LogonIdLow;
    LogonId->HighPart = 0;
    NegServiceSid(Account, &UserSid);

    if (Account->Rid == SECURITY_LOCAL_SYSTEM_RID || Account->Rid == SECURITY_NETWORK_SERVICE_RID)
    {
        Status = NegCopySystemCreds(PrimaryCredentials);
        if (!NT_SUCCESS(Status))
            goto Done;

        if (PrimaryCredentials->UserSid != NULL)
            LsapFreeHeap(PrimaryCredentials->UserSid);
    }

    PrimaryCredentials->LogonId = *LogonId;
    PrimaryCredentials->UserSid = NegCopySid(&UserSid);
    if (PrimaryCredentials->UserSid == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Done;
    }

    Status = LsapReferenceBuiltinLogonSession(LogonId);
    if (!NT_SUCCESS(Status))
        goto Done;

    /* The NETWORK SERVICE session is listed under the machine account */
    if (Account->Rid == SECURITY_NETWORK_SERVICE_RID)
    {
        LsapSetLogonSessionData(LogonId,
                                Service,
                                &PrimaryCredentials->DownlevelName,
                                &PrimaryCredentials->DomainName,
                                &UserSid);
    }

    if (Account->Rid == SECURITY_LOCAL_SYSTEM_RID)
        Status = NegBuildSystemTokenInformation(&TokenInfo);
    else
        Status = NegBuildTokenInformation(&UserSid, 0, &TokenInfo);
    if (!NT_SUCCESS(Status))
        goto Done;

    NegServiceNames(Account, &Name, &Domain);
    *AccountName = NegDuplicateString(&Name);
    *AuthenticatingAuthority = NegDuplicateString(&Domain);
    *MachineName = LsapAllocateHeapZero(sizeof(UNICODE_STRING));
    if (*AccountName == NULL || *AuthenticatingAuthority == NULL || *MachineName == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Done;
    }

    *TokenInformationType = LsaTokenInformationV1;
    *TokenInformation = TokenInfo;
    TokenInfo = NULL;

Done:
    if (!NT_SUCCESS(Status))
    {
        if (TokenInfo != NULL)
            NegFreeTokenInformation(TokenInfo);

        NegFreeCreds(PrimaryCredentials);
        NegFreeString(*AccountName);
        NegFreeString(*AuthenticatingAuthority);
        if (*MachineName != NULL)
            LsapFreeHeap(*MachineName);
        *AccountName = NULL;
        *AuthenticatingAuthority = NULL;
        *MachineName = NULL;
    }

    return Status;
}

/* EOF */
