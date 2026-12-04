/*
 * PROJECT:         ReactOS system libraries
 * LICENSE:         GPLv2+ - See COPYING in the top level directory
 * PURPOSE:         Safer functions
 * PROGRAMMER:      Thomas Faber <thomas.faber@reactos.org>
 */

/* INCLUDES ******************************************************************/

#include <advapi32.h>
#include "../resource.h"
WINE_DEFAULT_DEBUG_CHANNEL(advapi);

/* GLOBALS *******************************************************************/

/* Level handles are a slot index tagged with this value in the top byte */
#define SAFER_HANDLE_TAG        0x74000000
#define SAFER_HANDLE_TAG_MASK   0xFF000000
#define SAFER_HANDLE_SLOTS      1024

/* Rule entry that names one SID exactly; any other value is a prefix length */
#define SAFER_MATCH_EXACT       0xFF

/* Flags reported through SAFER_TOKEN_WANT_FLAGS */
#define SAFER_FLAG_INERT        0x00020000

/* Open flags that are not supported for builtin levels */
#define SAFER_OPEN_UNSUPPORTED  0x00000006

typedef struct _SAFER_SID_RULE
{
    UCHAR Authority;
    UCHAR SubAuthorityCount;
    UCHAR Match;
    ULONG SubAuthority[2];
} SAFER_SID_RULE, *PSAFER_SID_RULE;

typedef const SAFER_SID_RULE *PCSAFER_SID_RULE;

typedef struct _SAFER_LEVEL
{
    DWORD LevelId;
    USHORT NameId;
    BOOLEAN Disallowed;
    BOOLEAN Listed;
    BOOLEAN OwnerIsUser;
    DWORD FilterFlags;
    DWORD ReportFlags;

    /* Groups to make deny only; with DisableKeep the list is what survives */
    PCSAFER_SID_RULE Disable;
    ULONG DisableCount;
    BOOLEAN DisableKeep;

    /* Restricting SIDs; with RestrictKeep the token groups not listed are used */
    PCSAFER_SID_RULE Restrict;
    ULONG RestrictCount;
    BOOLEAN RestrictKeep;
    PCSAFER_SID_RULE RestrictAdd;
    ULONG RestrictAddCount;
} SAFER_LEVEL, *PSAFER_LEVEL;

typedef const SAFER_LEVEL *PCSAFER_LEVEL;

typedef struct _SAFER_HANDLE_SLOT
{
    LONG InUse;
    DWORD LevelId;
    DWORD ScopeId;
} SAFER_HANDLE_SLOT, *PSAFER_HANDLE_SLOT;

static SAFER_HANDLE_SLOT SaferHandles[SAFER_HANDLE_SLOTS];

#define RULE_NT(Sub)            { 5, 1, SAFER_MATCH_EXACT, { (Sub), 0 } }
#define RULE_BUILTIN(Rid)       { 5, 2, SAFER_MATCH_EXACT, { SECURITY_BUILTIN_DOMAIN_RID, (Rid) } }
#define RULE_DOMAIN(Rid)        { 5, 2, 1, { SECURITY_NT_NON_UNIQUE, (Rid) } }
#define RULE_WORLD              { 1, 1, SAFER_MATCH_EXACT, { SECURITY_WORLD_RID, 0 } }

/* Administrative groups, local and of any domain */
static const SAFER_SID_RULE SaferAdminGroups[] =
{
    RULE_BUILTIN(DOMAIN_ALIAS_RID_ADMINS),
    RULE_BUILTIN(DOMAIN_ALIAS_RID_POWER_USERS),
    RULE_DOMAIN(DOMAIN_GROUP_RID_ADMINS),
    RULE_DOMAIN(DOMAIN_GROUP_RID_CERT_ADMINS),
    RULE_DOMAIN(DOMAIN_GROUP_RID_SCHEMA_ADMINS),
    RULE_DOMAIN(DOMAIN_GROUP_RID_ENTERPRISE_ADMINS),
    RULE_DOMAIN(DOMAIN_GROUP_RID_POLICY_ADMINS)
};

/* Self plus the administrative groups */
static const SAFER_SID_RULE SaferSelfAndAdminGroups[] =
{
    RULE_NT(SECURITY_PRINCIPAL_SELF_RID),
    RULE_BUILTIN(DOMAIN_ALIAS_RID_ADMINS),
    RULE_BUILTIN(DOMAIN_ALIAS_RID_POWER_USERS),
    RULE_DOMAIN(DOMAIN_GROUP_RID_ADMINS),
    RULE_DOMAIN(DOMAIN_GROUP_RID_CERT_ADMINS),
    RULE_DOMAIN(DOMAIN_GROUP_RID_SCHEMA_ADMINS),
    RULE_DOMAIN(DOMAIN_GROUP_RID_ENTERPRISE_ADMINS),
    RULE_DOMAIN(DOMAIN_GROUP_RID_POLICY_ADMINS)
};

/* Well known groups an untrusted program keeps */
static const SAFER_SID_RULE SaferOpenGroups[] =
{
    RULE_WORLD,
    RULE_NT(SECURITY_INTERACTIVE_RID),
    RULE_NT(SECURITY_PRINCIPAL_SELF_RID),
    RULE_NT(SECURITY_AUTHENTICATED_USER_RID),
    RULE_BUILTIN(DOMAIN_ALIAS_RID_USERS)
};

static const SAFER_SID_RULE SaferUntrustedRestrict[] =
{
    RULE_NT(SECURITY_RESTRICTED_CODE_RID),
    RULE_WORLD,
    RULE_NT(SECURITY_INTERACTIVE_RID),
    RULE_NT(SECURITY_AUTHENTICATED_USER_RID),
    RULE_BUILTIN(DOMAIN_ALIAS_RID_USERS)
};

static const SAFER_SID_RULE SaferRestrictedCode[] =
{
    RULE_NT(SECURITY_RESTRICTED_CODE_RID)
};

/* Ordered by level id, which is also the order the level list reports */
static const SAFER_LEVEL SaferLevels[] =
{
    {
        SAFER_LEVELID_DISALLOWED, IDS_SAFER_DISALLOWED, TRUE, TRUE, FALSE, 0, 0,
        NULL, 0, FALSE,
        NULL, 0, FALSE, NULL, 0
    },
    {
        SAFER_LEVELID_UNTRUSTED, IDS_SAFER_UNTRUSTED, FALSE, FALSE, TRUE, DISABLE_MAX_PRIVILEGE, 0x03000000,
        SaferOpenGroups, ARRAYSIZE(SaferOpenGroups), TRUE,
        SaferUntrustedRestrict, ARRAYSIZE(SaferUntrustedRestrict), FALSE, NULL, 0
    },
    {
        SAFER_LEVELID_CONSTRAINED, IDS_SAFER_RESTRICTED, FALSE, FALSE, TRUE, DISABLE_MAX_PRIVILEGE, 0x04000000,
        SaferAdminGroups, ARRAYSIZE(SaferAdminGroups), FALSE,
        SaferSelfAndAdminGroups, ARRAYSIZE(SaferSelfAndAdminGroups), TRUE,
        SaferRestrictedCode, ARRAYSIZE(SaferRestrictedCode)
    },
    {
        SAFER_LEVELID_NORMALUSER, IDS_SAFER_BASICUSER, FALSE, TRUE, TRUE, DISABLE_MAX_PRIVILEGE, 0,
        SaferAdminGroups, ARRAYSIZE(SaferAdminGroups), FALSE,
        NULL, 0, FALSE, NULL, 0
    },
    {
        SAFER_LEVELID_FULLYTRUSTED, IDS_SAFER_UNRESTRICTED, FALSE, TRUE, FALSE, 0, 0,
        NULL, 0, FALSE,
        NULL, 0, FALSE, NULL, 0
    }
};

/* PRIVATE FUNCTIONS *********************************************************/

static
BOOL
SaferFail(
    _In_ NTSTATUS Status)
{
    SetLastError(RtlNtStatusToDosError(Status));
    return FALSE;
}

static
PCSAFER_LEVEL
SaferFindLevel(
    _In_ DWORD LevelId)
{
    ULONG i;

    for (i = 0; i < ARRAYSIZE(SaferLevels); i++)
    {
        if (SaferLevels[i].LevelId == LevelId)
            return &SaferLevels[i];
    }

    return NULL;
}

static
PSAFER_HANDLE_SLOT
SaferSlotFromHandle(
    _In_opt_ SAFER_LEVEL_HANDLE LevelHandle)
{
    ULONG_PTR Value = (ULONG_PTR)LevelHandle;
    ULONG Index;

    if ((Value & ~(ULONG_PTR)0xFFFFFFFF) ||
        (Value & SAFER_HANDLE_TAG_MASK) != SAFER_HANDLE_TAG)
    {
        return NULL;
    }

    Index = (ULONG)(Value & ~SAFER_HANDLE_TAG_MASK);
    if (Index >= SAFER_HANDLE_SLOTS || !SaferHandles[Index].InUse)
        return NULL;

    return &SaferHandles[Index];
}

static
BOOLEAN
SaferScopeIsValid(
    _In_ DWORD ScopeId)
{
    return (ScopeId == SAFER_SCOPEID_MACHINE || ScopeId == SAFER_SCOPEID_USER);
}

/* Fills Sid, which must hold two sub-authorities, from a rule */
static
VOID
SaferSidFromRule(
    _In_ PCSAFER_SID_RULE Rule,
    _Out_ PSID Sid)
{
    SID_IDENTIFIER_AUTHORITY Authority = { { 0, 0, 0, 0, 0, 0 } };
    UCHAR i;

    Authority.Value[5] = Rule->Authority;
    RtlInitializeSid(Sid, &Authority, Rule->SubAuthorityCount);
    for (i = 0; i < Rule->SubAuthorityCount; i++)
        *RtlSubAuthoritySid(Sid, i) = Rule->SubAuthority[i];
}

static
BOOLEAN
SaferRuleIsSelf(
    _In_ PCSAFER_SID_RULE Rule)
{
    return (Rule->Authority == 5 &&
            Rule->SubAuthorityCount == 1 &&
            Rule->Match == SAFER_MATCH_EXACT &&
            Rule->SubAuthority[0] == SECURITY_PRINCIPAL_SELF_RID);
}

/* A partial rule matches a SID with the same leading sub-authorities and the rest at its end */
static
BOOLEAN
SaferRuleMatches(
    _In_ PCSAFER_SID_RULE Rule,
    _In_ PSID Sid,
    _In_ PSID UserSid)
{
    static const UCHAR Zero[5] = { 0 };
    PSID_IDENTIFIER_AUTHORITY Authority;
    UCHAR Count, Tail, i;

    if (SaferRuleIsSelf(Rule))
        return RtlEqualSid(Sid, UserSid);

    Authority = RtlIdentifierAuthoritySid(Sid);
    if (Authority->Value[5] != Rule->Authority ||
        RtlCompareMemory(Authority->Value, Zero, sizeof(Zero)) != sizeof(Zero))
    {
        return FALSE;
    }

    Count = *RtlSubAuthorityCountSid(Sid);
    if (Rule->Match == SAFER_MATCH_EXACT)
    {
        if (Count != Rule->SubAuthorityCount)
            return FALSE;

        for (i = 0; i < Count; i++)
        {
            if (*RtlSubAuthoritySid(Sid, i) != Rule->SubAuthority[i])
                return FALSE;
        }

        return TRUE;
    }

    if (Count < Rule->SubAuthorityCount)
        return FALSE;

    for (i = 0; i < Rule->Match; i++)
    {
        if (*RtlSubAuthoritySid(Sid, i) != Rule->SubAuthority[i])
            return FALSE;
    }

    Tail = Count - Rule->SubAuthorityCount;
    for (i = Rule->Match; i < Rule->SubAuthorityCount; i++)
    {
        if (*RtlSubAuthoritySid(Sid, Tail + i) != Rule->SubAuthority[i])
            return FALSE;
    }

    return TRUE;
}

static
BOOLEAN
SaferAnyRuleMatches(
    _In_reads_(RuleCount) PCSAFER_SID_RULE Rules,
    _In_ ULONG RuleCount,
    _In_ PSID Sid,
    _In_ PSID UserSid)
{
    ULONG i;

    for (i = 0; i < RuleCount; i++)
    {
        if (SaferRuleMatches(&Rules[i], Sid, UserSid))
            return TRUE;
    }

    return FALSE;
}

static
PVOID
SaferQueryToken(
    _In_ HANDLE Token,
    _In_ TOKEN_INFORMATION_CLASS InfoClass)
{
    NTSTATUS Status;
    ULONG Length = 0;
    PVOID Buffer;

    Status = NtQueryInformationToken(Token, InfoClass, NULL, 0, &Length);
    if (Status != STATUS_BUFFER_TOO_SMALL)
        return NULL;

    Buffer = RtlAllocateHeap(RtlGetProcessHeap(), 0, Length);
    if (!Buffer)
        return NULL;

    Status = NtQueryInformationToken(Token, InfoClass, Buffer, Length, &Length);
    if (!NT_SUCCESS(Status))
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
        return NULL;
    }

    return Buffer;
}

/*
 * Collects the token groups a rule list selects, or with Keep the ones it does
 * not, then appends the SIDs of Extra. The SIDs are copied after the array.
 */
static
NTSTATUS
SaferBuildSidList(
    _In_ HANDLE Token,
    _In_ PSID UserSid,
    _In_reads_(RuleCount) PCSAFER_SID_RULE Rules,
    _In_ ULONG RuleCount,
    _In_ BOOLEAN Keep,
    _In_reads_opt_(ExtraCount) PCSAFER_SID_RULE Extra,
    _In_ ULONG ExtraCount,
    _Out_ PULONG SidCount,
    _Outptr_result_maybenull_ PSID_AND_ATTRIBUTES *Sids)
{
    PTOKEN_GROUPS Groups;
    PSID_AND_ATTRIBUTES List;
    PUCHAR Next;
    ULONG Count = 0, Size = 0, i, Length;
    BOOLEAN Picked;

    *SidCount = 0;
    *Sids = NULL;

    Groups = SaferQueryToken(Token, TokenGroups);
    if (!Groups)
        return STATUS_UNSUCCESSFUL;

    for (i = 0; i < Groups->GroupCount; i++)
    {
        Picked = SaferAnyRuleMatches(Rules, RuleCount, Groups->Groups[i].Sid, UserSid);
        if (Picked != Keep)
        {
            Count++;
            Size += RtlLengthSid(Groups->Groups[i].Sid);
        }
    }

    Count += ExtraCount;
    Size += ExtraCount * RtlLengthRequiredSid(2);
    if (!Count)
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, Groups);
        return STATUS_SUCCESS;
    }

    List = RtlAllocateHeap(RtlGetProcessHeap(), 0, Count * sizeof(*List) + Size);
    if (!List)
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, Groups);
        return STATUS_NO_MEMORY;
    }

    Next = (PUCHAR)&List[Count];
    Count = 0;
    for (i = 0; i < Groups->GroupCount; i++)
    {
        Picked = SaferAnyRuleMatches(Rules, RuleCount, Groups->Groups[i].Sid, UserSid);
        if (Picked == Keep)
            continue;

        Length = RtlLengthSid(Groups->Groups[i].Sid);
        RtlCopyMemory(Next, Groups->Groups[i].Sid, Length);
        List[Count].Sid = Next;
        List[Count].Attributes = 0;
        Next += Length;
        Count++;
    }

    for (i = 0; i < ExtraCount; i++)
    {
        SaferSidFromRule(&Extra[i], Next);
        List[Count].Sid = Next;
        List[Count].Attributes = 0;
        Next += RtlLengthSid(Next);
        Count++;
    }

    RtlFreeHeap(RtlGetProcessHeap(), 0, Groups);
    *SidCount = Count;
    *Sids = List;
    return STATUS_SUCCESS;
}

/* Lets the user, and restricted code when the token is restricted, inherit full access */
static
NTSTATUS
SaferGrantDefaultDacl(
    _In_ HANDLE Token,
    _In_ PSID UserSid,
    _In_opt_ PSID RestrictedSid)
{
    PTOKEN_DEFAULT_DACL Current;
    TOKEN_DEFAULT_DACL NewDacl;
    PACL Acl;
    ULONG Size;
    NTSTATUS Status;

    Current = SaferQueryToken(Token, TokenDefaultDacl);
    if (!Current)
        return STATUS_UNSUCCESSFUL;

    if (!Current->DefaultDacl)
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, Current);
        return STATUS_SUCCESS;
    }

    Size = Current->DefaultDacl->AclSize + FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) + RtlLengthSid(UserSid);
    if (RestrictedSid)
        Size += FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) + RtlLengthSid(RestrictedSid);
    Size = min(Size, MAXUSHORT);

    Acl = RtlAllocateHeap(RtlGetProcessHeap(), 0, Size);
    if (!Acl)
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, Current);
        return STATUS_NO_MEMORY;
    }

    RtlCopyMemory(Acl, Current->DefaultDacl, Current->DefaultDacl->AclSize);
    Acl->AclSize = (USHORT)Size;

    Status = RtlAddAccessAllowedAceEx(Acl, ACL_REVISION, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE, GENERIC_ALL, UserSid);
    if (NT_SUCCESS(Status) && RestrictedSid)
        Status = RtlAddAccessAllowedAceEx(Acl, ACL_REVISION, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE, GENERIC_ALL, RestrictedSid);

    if (NT_SUCCESS(Status))
    {
        NewDacl.DefaultDacl = Acl;
        Status = NtSetInformationToken(Token, TokenDefaultDacl, &NewDacl, sizeof(NewDacl));
    }

    RtlFreeHeap(RtlGetProcessHeap(), 0, Acl);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Current);
    return Status;
}

/* Makes an inheritable primary copy of Token that is owned by the user */
static
NTSTATUS
SaferDuplicatePrimary(
    _In_ HANDLE Token,
    _In_ PSID UserSid,
    _Out_ PHANDLE NewToken)
{
    SECURITY_QUALITY_OF_SERVICE Qos;
    SECURITY_DESCRIPTOR Sd;
    OBJECT_ATTRIBUTES ObjectAttributes;
    NTSTATUS Status;

    Qos.Length = sizeof(Qos);
    Qos.ImpersonationLevel = SecurityAnonymous;
    Qos.ContextTrackingMode = SECURITY_DYNAMIC_TRACKING;
    Qos.EffectiveOnly = FALSE;

    Status = RtlCreateSecurityDescriptor(&Sd, SECURITY_DESCRIPTOR_REVISION);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = RtlSetOwnerSecurityDescriptor(&Sd, UserSid, FALSE);
    if (!NT_SUCCESS(Status))
        return Status;

    InitializeObjectAttributes(&ObjectAttributes, NULL, OBJ_INHERIT, NULL, &Sd);
    ObjectAttributes.SecurityQualityOfService = &Qos;

    Status = NtDuplicateToken(Token, TOKEN_ALL_ACCESS, &ObjectAttributes, FALSE, TokenPrimary, NewToken);
    if (Status == STATUS_INVALID_OWNER)
    {
        ObjectAttributes.SecurityDescriptor = NULL;
        Status = NtDuplicateToken(Token, TOKEN_ALL_ACCESS, &ObjectAttributes, FALSE, TokenPrimary, NewToken);
    }

    return Status;
}

/* Programs started by the system and its service accounts are never restricted */
static
BOOLEAN
SaferIsServiceAccount(
    _In_ PSID UserSid)
{
    static const ULONG ServiceRids[] =
    {
        SECURITY_LOCAL_SYSTEM_RID,
        SECURITY_LOCAL_SERVICE_RID,
        SECURITY_NETWORK_SERVICE_RID
    };
    SAFER_SID_RULE Rule = RULE_NT(0);
    ULONG i;

    for (i = 0; i < ARRAYSIZE(ServiceRids); i++)
    {
        Rule.SubAuthority[0] = ServiceRids[i];
        if (SaferRuleMatches(&Rule, UserSid, UserSid))
            return TRUE;
    }

    return FALSE;
}

static
NTSTATUS
SaferComputeToken(
    _In_ PCSAFER_LEVEL Level,
    _In_ HANDLE Token,
    _Out_ PHANDLE OutToken,
    _In_ DWORD Flags)
{
    UCHAR RestrictedBuffer[SECURITY_MAX_SID_SIZE];
    PSID RestrictedSid = (PSID)RestrictedBuffer;
    PTOKEN_USER User;
    PSID_AND_ATTRIBUTES DisableSids = NULL, RestrictSids = NULL;
    ULONG DisableCount = 0, RestrictCount = 0, Inert = 0, Length;
    DWORD FilterFlags;
    HANDLE Filtered = NULL, Primary = NULL;
    BOOLEAN Equal, Service;
    NTSTATUS Status;

    User = SaferQueryToken(Token, TokenUser);
    if (!User)
        return STATUS_UNSUCCESSFUL;

    Service = SaferIsServiceAccount(User->User.Sid);
    Status = NtQueryInformationToken(Token, TokenSandBoxInert, &Inert, sizeof(Inert), &Length);
    if (!NT_SUCCESS(Status))
        Inert = 0;

    if (!Inert && !Service && Level->Disallowed)
    {
        Status = STATUS_ACCESS_DISABLED_BY_POLICY_DEFAULT;
        goto Quit;
    }

    /* An inert token, or one of a service account, is passed on as it is */
    if (Inert || Service)
    {
        if (Flags & SAFER_TOKEN_NULL_IF_EQUAL)
        {
            *OutToken = NULL;
            Status = STATUS_SUCCESS;
        }
        else
        {
            Status = SaferDuplicatePrimary(Token, User->User.Sid, OutToken);
        }
        goto Quit;
    }

    FilterFlags = Level->FilterFlags;
    if (Flags & SAFER_TOKEN_MAKE_INERT)
        FilterFlags |= SANDBOX_INERT;

    Status = SaferBuildSidList(Token, User->User.Sid, Level->Disable, Level->DisableCount,
                               Level->DisableKeep, NULL, 0, &DisableCount, &DisableSids);
    if (!NT_SUCCESS(Status))
        goto Quit;

    if (Level->RestrictKeep)
    {
        Status = SaferBuildSidList(Token, User->User.Sid, Level->Restrict, Level->RestrictCount,
                                   TRUE, Level->RestrictAdd, Level->RestrictAddCount,
                                   &RestrictCount, &RestrictSids);
    }
    else
    {
        Status = SaferBuildSidList(Token, User->User.Sid, NULL, 0, FALSE,
                                   Level->Restrict, Level->RestrictCount,
                                   &RestrictCount, &RestrictSids);
    }
    if (!NT_SUCCESS(Status))
        goto Quit;

    if (!FilterFlags && !DisableCount && !RestrictCount && (Flags & SAFER_TOKEN_NULL_IF_EQUAL))
    {
        *OutToken = NULL;
        Status = STATUS_SUCCESS;
        goto Quit;
    }

    if (!CreateRestrictedToken(Token, FilterFlags, DisableCount, DisableSids, 0, NULL,
                               RestrictCount, RestrictSids, &Filtered))
    {
        Status = STATUS_UNSUCCESSFUL;
        goto Quit;
    }

    if ((Flags & SAFER_TOKEN_NULL_IF_EQUAL) && !(FilterFlags & SANDBOX_INERT))
    {
        Status = NtCompareTokens(Token, Filtered, &Equal);
        if (!NT_SUCCESS(Status))
            goto Quit;

        if (Equal)
        {
            *OutToken = NULL;
            goto Quit;
        }
    }

    Status = SaferDuplicatePrimary(Filtered, User->User.Sid, &Primary);
    if (!NT_SUCCESS(Status))
        goto Quit;

    SaferSidFromRule(&SaferRestrictedCode[0], RestrictedSid);
    Status = SaferGrantDefaultDacl(Primary, User->User.Sid, RestrictCount ? RestrictedSid : NULL);
    if (NT_SUCCESS(Status) && Level->OwnerIsUser)
    {
        TOKEN_OWNER Owner;

        Owner.Owner = User->User.Sid;
        Status = NtSetInformationToken(Primary, TokenOwner, &Owner, sizeof(Owner));
    }

    if (NT_SUCCESS(Status))
    {
        *OutToken = Primary;
        Primary = NULL;
    }

Quit:
    if (Primary)
        NtClose(Primary);
    if (Filtered)
        NtClose(Filtered);
    if (DisableSids)
        RtlFreeHeap(RtlGetProcessHeap(), 0, DisableSids);
    if (RestrictSids)
        RtlFreeHeap(RtlGetProcessHeap(), 0, RestrictSids);
    RtlFreeHeap(RtlGetProcessHeap(), 0, User);
    return Status;
}

/* Points String at a level string in this module's string table */
static
BOOLEAN
SaferLoadLevelString(
    _In_ UINT StringId,
    _Out_ PCWSTR *String,
    _Out_ PUSHORT Length)
{
    HMODULE Module;
    HRSRC Resource;
    HGLOBAL Data;
    PCWSTR Entry;
    UINT i;

    Module = GetModuleHandleW(L"advapi32.dll");
    if (!Module)
        return FALSE;

    Resource = FindResourceW(Module, MAKEINTRESOURCEW((StringId >> 4) + 1), (LPCWSTR)RT_STRING);
    if (!Resource)
        return FALSE;

    Data = LoadResource(Module, Resource);
    if (!Data)
        return FALSE;

    /* A block holds sixteen counted strings */
    Entry = LockResource(Data);
    for (i = 0; i < (StringId & 15); i++)
        Entry += *Entry + 1;

    *Length = *Entry * sizeof(WCHAR);
    *String = Entry + 1;
    return TRUE;
}

/* FUNCTIONS *****************************************************************/

/**********************************************************************
 *  SaferCreateLevel
 *
 * @implemented
 */
BOOL
WINAPI
SaferCreateLevel(
    _In_ DWORD dwScopeId,
    _In_ DWORD dwLevelId,
    _In_ DWORD OpenFlags,
    _Outptr_ SAFER_LEVEL_HANDLE *pLevelHandle,
    _Reserved_ PVOID pReserved)
{
    ULONG i;

    if (!pLevelHandle)
        return SaferFail(STATUS_ACCESS_VIOLATION);

    if (!SaferScopeIsValid(dwScopeId))
        return SaferFail(STATUS_INVALID_PARAMETER_MIX);

    if (OpenFlags & SAFER_OPEN_UNSUPPORTED)
        return SaferFail(STATUS_NOT_IMPLEMENTED);

    if (!SaferFindLevel(dwLevelId))
        return SaferFail(STATUS_NOT_FOUND);

    for (i = 0; i < SAFER_HANDLE_SLOTS; i++)
    {
        if (InterlockedCompareExchange(&SaferHandles[i].InUse, 1, 0) == 0)
        {
            SaferHandles[i].LevelId = dwLevelId;
            SaferHandles[i].ScopeId = dwScopeId;
            *pLevelHandle = (SAFER_LEVEL_HANDLE)(ULONG_PTR)(SAFER_HANDLE_TAG | i);
            return TRUE;
        }
    }

    return SaferFail(STATUS_NO_MEMORY);
}


/**********************************************************************
 *  SaferIdentifyLevel
 *
 * @unimplemented
 */
BOOL
WINAPI
SaferIdentifyLevel(
    _In_ DWORD dwNumProperties,
    _In_reads_opt_(dwNumProperties) PSAFER_CODE_PROPERTIES pCodeProperties,
    _Outptr_ SAFER_LEVEL_HANDLE *pLevelHandle,
    _Reserved_ PVOID pReserved)
{
    DWORD i;

    if (pLevelHandle == NULL)
    {
        SetLastError(ERROR_NOACCESS);
        return FALSE;
    }

    for (i = 0; i < dwNumProperties; i++)
    {
        if (pCodeProperties[i].cbSize != sizeof(SAFER_CODE_PROPERTIES_V1))
        {
            SetLastError(ERROR_BAD_LENGTH);
            return FALSE;
        }
    }

    /* There are no code rules, so everything gets the default level */
    FIXME("(%lu, %p, %p, %p) no code rules\n", dwNumProperties, pCodeProperties, pLevelHandle, pReserved);
    return SaferCreateLevel(SAFER_SCOPEID_MACHINE, SAFER_LEVELID_FULLYTRUSTED, SAFER_LEVEL_OPEN, pLevelHandle, NULL);
}


/**********************************************************************
 *  SaferCloseLevel
 *
 * @implemented
 */
BOOL
WINAPI
SaferCloseLevel(
    _In_ SAFER_LEVEL_HANDLE hLevelHandle)
{
    PSAFER_HANDLE_SLOT Slot;

    Slot = SaferSlotFromHandle(hLevelHandle);
    if (!Slot || InterlockedExchange(&Slot->InUse, 0) == 0)
        return SaferFail(STATUS_INVALID_HANDLE);

    return TRUE;
}


/**********************************************************************
 *  SaferGetLevelInformation
 *
 * @implemented
 */
BOOL
WINAPI
SaferGetLevelInformation(
    _In_ SAFER_LEVEL_HANDLE LevelHandle,
    _In_ SAFER_OBJECT_INFO_CLASS dwInfoType,
    _Out_writes_bytes_opt_(dwInBufferSize) PVOID pQueryBuffer,
    _In_ DWORD dwInBufferSize,
    _Out_ PDWORD pdwOutBufferSize)
{
    PSAFER_HANDLE_SLOT Slot;
    PCSAFER_LEVEL Level;
    PCWSTR String = NULL;
    USHORT StringLength = 0;
    DWORD Needed, Value = 0;

    if (!pdwOutBufferSize)
        return SaferFail(STATUS_INVALID_PARAMETER);

    Slot = SaferSlotFromHandle(LevelHandle);
    if (!Slot)
        return SaferFail(STATUS_INVALID_HANDLE);

    Level = SaferFindLevel(Slot->LevelId);
    if (!Level)
        return SaferFail(STATUS_INVALID_HANDLE);

    *pdwOutBufferSize = 0;

    switch (dwInfoType)
    {
        case SaferObjectLevelId:
            Value = Level->LevelId;
            Needed = sizeof(DWORD);
            break;

        case SaferObjectScopeId:
            Value = Slot->ScopeId;
            Needed = sizeof(DWORD);
            break;

        case SaferObjectFriendlyName:
        case SaferObjectDescription:
            if (!SaferLoadLevelString(Level->NameId + (dwInfoType == SaferObjectDescription),
                                      &String, &StringLength))
            {
                return SaferFail(STATUS_NOT_FOUND);
            }
            Needed = StringLength + sizeof(UNICODE_NULL);
            break;

        case SaferObjectBuiltin:
            Value = TRUE;
            Needed = sizeof(DWORD);
            break;

        case SaferObjectAllIdentificationGuids:
            /* No code rules exist for any level */
            return SaferFail(STATUS_NOT_FOUND);

        case SaferObjectSingleIdentification:
            *pdwOutBufferSize = sizeof(SAFER_IDENTIFICATION_HEADER);
            if (!pQueryBuffer ||
                dwInBufferSize < sizeof(SAFER_IDENTIFICATION_HEADER) ||
                ((PSAFER_IDENTIFICATION_HEADER)pQueryBuffer)->cbStructSize < sizeof(SAFER_IDENTIFICATION_HEADER))
            {
                return SaferFail(STATUS_BUFFER_TOO_SMALL);
            }
            return SaferFail(STATUS_NOT_FOUND);

        case SaferObjectExtendedError:
            Value = 0;
            Needed = sizeof(DWORD);
            break;

        default:
            return SaferFail(STATUS_INVALID_INFO_CLASS);
    }

    *pdwOutBufferSize = Needed;
    if (!pQueryBuffer || dwInBufferSize < Needed)
        return SaferFail(STATUS_BUFFER_TOO_SMALL);

    if (String)
    {
        RtlCopyMemory(pQueryBuffer, String, StringLength);
        ((PWSTR)pQueryBuffer)[StringLength / sizeof(WCHAR)] = UNICODE_NULL;
    }
    else
    {
        *(PDWORD)pQueryBuffer = Value;
    }

    return TRUE;
}


BOOL
WINAPI
SaferSetLevelInformation(
    _In_ SAFER_LEVEL_HANDLE LevelHandle,
    _In_ SAFER_OBJECT_INFO_CLASS dwInfoType,
    _In_reads_bytes_(dwInBufferSize) PVOID pQueryBuffer,
    _In_ DWORD dwInBufferSize);


/**********************************************************************
 *  SaferGetPolicyInformation
 *
 * @unimplemented
 */
BOOL
WINAPI
SaferGetPolicyInformation(
    _In_ DWORD dwScopeId,
    _In_ SAFER_POLICY_INFO_CLASS SaferPolicyInfoClass,
    _In_ DWORD InfoBufferSize,
    _Out_writes_bytes_opt_(InfoBufferSize) PVOID InfoBuffer,
    _Out_ PDWORD InfoBufferRetSize,
    _Reserved_ PVOID pReserved)
{
    PDWORD Ids = InfoBuffer;
    DWORD Needed = 0, i;

    if (!SaferScopeIsValid(dwScopeId))
        return SaferFail(STATUS_INVALID_PARAMETER_MIX);

    switch (SaferPolicyInfoClass)
    {
        case SaferPolicyLevelList:
            for (i = 0; i < ARRAYSIZE(SaferLevels); i++)
            {
                if (SaferLevels[i].Listed)
                    Needed += sizeof(DWORD);
            }

            if (!InfoBuffer || InfoBufferSize < Needed)
            {
                if (InfoBufferRetSize)
                    *InfoBufferRetSize = Needed;
                return SaferFail(STATUS_BUFFER_TOO_SMALL);
            }

            for (i = 0; i < ARRAYSIZE(SaferLevels); i++)
            {
                if (SaferLevels[i].Listed)
                    *Ids++ = SaferLevels[i].LevelId;
            }

            if (InfoBufferRetSize)
                *InfoBufferRetSize = Needed;
            return TRUE;

        case SaferPolicyDefaultLevel:
            /* No policy is stored, so the default level is the builtin one */
            if (InfoBufferRetSize)
                *InfoBufferRetSize = sizeof(DWORD);
            if (!InfoBuffer || InfoBufferSize < sizeof(DWORD))
                return SaferFail(STATUS_BUFFER_TOO_SMALL);

            *Ids = SAFER_LEVELID_FULLYTRUSTED;
            return TRUE;

        default:
            break;
    }

    FIXME("(%lu, %d, %lu, %p, %p, %p) stub\n", dwScopeId, SaferPolicyInfoClass, InfoBufferSize, InfoBuffer, InfoBufferRetSize, pReserved);
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}


BOOL
WINAPI
SaferSetPolicyInformation(
    _In_ DWORD dwScopeId,
    _In_ SAFER_POLICY_INFO_CLASS SaferPolicyInfoClass,
    _In_ DWORD InfoBufferSize,
    _In_reads_bytes_(InfoBufferSize) PVOID InfoBuffer,
    _Reserved_ PVOID pReserved);


/**********************************************************************
 *  SaferComputeTokenFromLevel
 *
 * @implemented
 */
BOOL
WINAPI
SaferComputeTokenFromLevel(
    _In_ SAFER_LEVEL_HANDLE LevelHandle,
    _In_opt_ HANDLE InAccessToken,
    _Out_ PHANDLE OutAccessToken,
    _In_ DWORD dwFlags,
    _Inout_opt_ PVOID pReserved)
{
    PSAFER_HANDLE_SLOT Slot;
    PCSAFER_LEVEL Level;
    HANDLE Token = InAccessToken;
    NTSTATUS Status;

    Slot = SaferSlotFromHandle(LevelHandle);
    if (!Slot)
        return SaferFail(STATUS_INVALID_HANDLE);

    Level = SaferFindLevel(Slot->LevelId);
    if (!Level)
        return SaferFail(STATUS_INVALID_HANDLE);

    if (dwFlags & SAFER_TOKEN_COMPARE_ONLY)
    {
        FIXME("Level comparison is not supported\n");
        SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
        return FALSE;
    }

    if (!OutAccessToken)
        return SaferFail(STATUS_ACCESS_VIOLATION);

    if (!Token)
    {
        Status = NtOpenThreadToken(NtCurrentThread(), TOKEN_DUPLICATE | TOKEN_QUERY | READ_CONTROL, TRUE, &Token);
        if (Status == STATUS_NO_TOKEN)
            Status = NtOpenProcessToken(NtCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | READ_CONTROL, &Token);
        if (!NT_SUCCESS(Status))
            return SaferFail(Status);
    }

    Status = SaferComputeToken(Level, Token, OutAccessToken, dwFlags);

    if (Token != InAccessToken)
        NtClose(Token);

    if (Status == STATUS_ACCESS_DISABLED_BY_POLICY_DEFAULT)
    {
        SetLastError(ERROR_ACCESS_DISABLED_BY_POLICY);
        return FALSE;
    }

    if (!NT_SUCCESS(Status))
        return SaferFail(Status);

    if ((dwFlags & SAFER_TOKEN_WANT_FLAGS) && pReserved)
    {
        *(PDWORD)pReserved = Level->ReportFlags |
                             ((dwFlags & SAFER_TOKEN_MAKE_INERT) ? SAFER_FLAG_INERT : 0);
    }

    return TRUE;
}


/**********************************************************************
 *  SaferRecordEventLogEntry
 *
 * @unimplemented
 */
BOOL
WINAPI
SaferRecordEventLogEntry(
    _In_ SAFER_LEVEL_HANDLE hLevel,
    _In_ PCWSTR szTargetPath,
    _Reserved_ PVOID pReserved)
{
    FIXME("(%p, %s, %p) stub\n", hLevel, wine_dbgstr_w(szTargetPath), pReserved);
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}


/* Hash rules stored under the Safer policy keys */
#define SAFER_RULES_KEY         L"Software\\Policies\\Microsoft\\Windows\\Safer\\CodeIdentifiers"
#define SAFER_HASH_MAX          64
#define SAFER_FLAG_RESERVED     0x00010000

static const GUID SaferNullGuid = { 0 };

typedef struct _SAFER_HASH_RULE
{
    BYTE Md5[16];
    BYTE Sha256[32];
    BOOLEAN HasSha256;
    ULONGLONG ImageSize;
    DWORD Flags;
} SAFER_HASH_RULE, *PSAFER_HASH_RULE;

typedef struct _SAFER_HASH_SEARCH
{
    ALG_ID Algorithm;
    PBYTE Hash;
    DWORD ImageSize;

    /* Rule ids already seen; a later copy of the same id is ignored */
    GUID *Seen;
    ULONG SeenCount;
    ULONG SeenMax;

    BOOLEAN Found;
    DWORD LevelId;
    DWORD Flags;
    GUID RuleId;
} SAFER_HASH_SEARCH, *PSAFER_HASH_SEARCH;

/* Reads the ItemData and HashAlg pair of a hash rule key */
static
BOOLEAN
SaferReadRuleHash(
    _In_ HKEY Key,
    _In_ ALG_ID Algorithm,
    _In_ DWORD HashSize,
    _Out_writes_bytes_(HashSize) PBYTE Hash)
{
    BYTE Data[SAFER_HASH_MAX];
    DWORD Type, Size, Alg;

    Size = sizeof(Data);
    if (RegQueryValueExW(Key, L"ItemData", NULL, &Type, Data, &Size) != ERROR_SUCCESS ||
        Type != REG_BINARY || Size == 0 || Size != HashSize)
    {
        return FALSE;
    }

    Size = sizeof(Alg);
    if (RegQueryValueExW(Key, L"HashAlg", NULL, &Type, (PBYTE)&Alg, &Size) != ERROR_SUCCESS ||
        Type != REG_DWORD || Size != sizeof(Alg) ||
        GET_ALG_CLASS(Alg) != ALG_CLASS_HASH || Alg != Algorithm)
    {
        return FALSE;
    }

    CopyMemory(Hash, Data, HashSize);
    return TRUE;
}

/* Loads one hash rule; FALSE when the rule is incomplete and has to be skipped */
static
BOOLEAN
SaferLoadHashRule(
    _In_ HKEY Key,
    _Out_ PSAFER_HASH_RULE Rule)
{
    HKEY Sha256Key;
    DWORD Type, Size, Flags;
    ULONGLONG ItemSize = 0;
    LONG Error;

    ZeroMemory(Rule, sizeof(*Rule));

    if (!SaferReadRuleHash(Key, CALG_MD5, sizeof(Rule->Md5), Rule->Md5))
        return FALSE;

    Size = sizeof(ItemSize);
    if (RegQueryValueExW(Key, L"ItemSize", NULL, &Type, (PBYTE)&ItemSize, &Size) != ERROR_SUCCESS)
        return FALSE;
    if (Type == REG_DWORD && Size == sizeof(DWORD))
        Rule->ImageSize = (DWORD)ItemSize;
    else if (Type == REG_QWORD && Size == sizeof(ULONGLONG))
        Rule->ImageSize = ItemSize;
    else
        return FALSE;

    Size = sizeof(Flags);
    if (RegQueryValueExW(Key, L"SaferFlags", NULL, &Type, (PBYTE)&Flags, &Size) == ERROR_SUCCESS &&
        Type == REG_DWORD && Size == sizeof(Flags))
    {
        Rule->Flags = Flags & ~SAFER_FLAG_RESERVED;
    }

    Error = RegOpenKeyExW(Key, L"SHA256", 0, KEY_READ, &Sha256Key);
    if (Error == ERROR_FILE_NOT_FOUND)
        return TRUE;
    if (Error != ERROR_SUCCESS)
        return FALSE;

    Rule->HasSha256 = SaferReadRuleHash(Sha256Key, CALG_SHA_256, sizeof(Rule->Sha256), Rule->Sha256);
    RegCloseKey(Sha256Key);
    return Rule->HasSha256;
}

/* Tells whether a rule id was already taken from an earlier key */
static
BOOLEAN
SaferRuleWasSeen(
    _In_ PSAFER_HASH_SEARCH Search,
    _In_ const GUID *RuleId)
{
    ULONG i;

    for (i = 0; i < Search->SeenCount; i++)
    {
        if (IsEqualGUID(&Search->Seen[i], RuleId))
            return TRUE;
    }

    return FALSE;
}

/* Remembers the id of a rule that was loaded */
static
VOID
SaferRememberRule(
    _Inout_ PSAFER_HASH_SEARCH Search,
    _In_ const GUID *RuleId)
{
    GUID *Grown;
    ULONG Max;

    if (Search->SeenCount == Search->SeenMax)
    {
        Max = Search->SeenMax ? Search->SeenMax * 2 : 16;
        if (Search->Seen)
            Grown = HeapReAlloc(GetProcessHeap(), 0, Search->Seen, Max * sizeof(*Grown));
        else
            Grown = HeapAlloc(GetProcessHeap(), 0, Max * sizeof(*Grown));
        if (!Grown)
            return;

        Search->Seen = Grown;
        Search->SeenMax = Max;
    }

    Search->Seen[Search->SeenCount++] = *RuleId;
}

/* Checks one rule against the hash; the most restrictive level wins */
static
VOID
SaferMatchHashRule(
    _Inout_ PSAFER_HASH_SEARCH Search,
    _In_ DWORD LevelId,
    _In_ const GUID *RuleId,
    _In_ PSAFER_HASH_RULE Rule)
{
    if (Search->ImageSize && Search->ImageSize != Rule->ImageSize)
        return;

    if (Search->Algorithm == CALG_MD5)
    {
        if (memcmp(Rule->Md5, Search->Hash, sizeof(Rule->Md5)) != 0)
            return;
    }
    else if (!Rule->HasSha256 || memcmp(Rule->Sha256, Search->Hash, sizeof(Rule->Sha256)) != 0)
    {
        return;
    }

    /* Equal levels go to the lowest rule id, the order rules are kept in */
    if (Search->Found)
    {
        if (LevelId > Search->LevelId)
            return;
        if (LevelId == Search->LevelId && memcmp(RuleId, &Search->RuleId, sizeof(*RuleId)) > 0)
            return;
    }

    Search->Found = TRUE;
    Search->LevelId = LevelId;
    Search->Flags = Rule->Flags;
    Search->RuleId = *RuleId;
}

/* Goes through the hash rules of every level under one policy root */
static
VOID
SaferSearchHashRules(
    _In_ HKEY Root,
    _Inout_ PSAFER_HASH_SEARCH Search)
{
    WCHAR Path[ARRAYSIZE(SAFER_RULES_KEY) + 32];
    WCHAR Name[256];
    UNICODE_STRING NameString;
    SAFER_HASH_RULE Rule;
    HKEY HashesKey, RuleKey;
    DWORD NameLength, Index;
    GUID RuleId;
    ULONG i;

    for (i = 0; i < ARRAYSIZE(SaferLevels); i++)
    {
        _swprintf(Path, L"%s\\%lu\\Hashes", SAFER_RULES_KEY, SaferLevels[i].LevelId);
        if (RegOpenKeyExW(Root, Path, 0, KEY_READ, &HashesKey) != ERROR_SUCCESS)
            continue;

        for (Index = 0; ; Index++)
        {
            NameLength = ARRAYSIZE(Name);
            if (RegEnumKeyExW(HashesKey, Index, Name, &NameLength, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
                break;

            RtlInitUnicodeString(&NameString, Name);
            if (!NT_SUCCESS(RtlGUIDFromString(&NameString, &RuleId)) ||
                IsEqualGUID(&RuleId, &SaferNullGuid))
            {
                continue;
            }

            if (SaferRuleWasSeen(Search, &RuleId) ||
                RegOpenKeyExW(HashesKey, Name, 0, KEY_READ, &RuleKey) != ERROR_SUCCESS)
            {
                continue;
            }

            if (SaferLoadHashRule(RuleKey, &Rule))
            {
                SaferRememberRule(Search, &RuleId);
                SaferMatchHashRule(Search, SaferLevels[i].LevelId, &RuleId, &Rule);
            }

            RegCloseKey(RuleKey);
        }

        RegCloseKey(HashesKey);
    }
}


/**********************************************************************
 *  SaferiSearchMatchingHashRules
 *
 * @implemented
 */
BOOL
WINAPI
SaferiSearchMatchingHashRules(
    _In_opt_ ALG_ID HashAlgorithm,
    _In_reads_bytes_(dwHashSize) PBYTE pHashBytes,
    _In_ DWORD dwHashSize,
    _In_opt_ DWORD dwOriginalImageSize,
    _Out_ PDWORD pdwFoundLevel,
    _Out_ PDWORD pdwSaferFlags)
{
    SAFER_HASH_SEARCH Search;

    if (!pHashBytes)
        return SaferFail(STATUS_INVALID_PARAMETER);

    if (!((HashAlgorithm == CALG_MD5 && dwHashSize == 16) ||
          (HashAlgorithm == CALG_SHA_256 && dwHashSize == 32)))
    {
        return SaferFail(STATUS_INVALID_PARAMETER);
    }

    if (!pdwFoundLevel || !pdwSaferFlags)
        return SaferFail(STATUS_ACCESS_VIOLATION);

    ZeroMemory(&Search, sizeof(Search));
    Search.Algorithm = HashAlgorithm;
    Search.Hash = pHashBytes;
    Search.ImageSize = dwOriginalImageSize;

    /* Machine rules come first, so a user rule with the same id is ignored */
    SaferSearchHashRules(HKEY_LOCAL_MACHINE, &Search);
    SaferSearchHashRules(HKEY_CURRENT_USER, &Search);

    if (Search.Seen)
        HeapFree(GetProcessHeap(), 0, Search.Seen);

    if (!Search.Found)
        return SaferFail(STATUS_NOT_FOUND);

    *pdwFoundLevel = Search.LevelId;
    *pdwSaferFlags = Search.Flags;
    return TRUE;
}


BOOL
WINAPI
SaferiIsExecutableFileType(
    _In_ PCWSTR szFullPath,
    _In_ BOOLEAN bFromShellExecute);

/* EOF */
