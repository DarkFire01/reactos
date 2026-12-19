/*
 * PROJECT:     ReactOS TS Service Security Package
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Credentials delegation policy (AllowDefaultCredentials and friends)
 */

#include "tspkg.h"

WINE_DEFAULT_DEBUG_CHANNEL(tspkg);

NTSTATUS
NTAPI
LsaIQueryInformationPolicyTrusted(
    _In_ POLICY_INFORMATION_CLASS InformationClass,
    _Out_ PVOID *Buffer);

VOID
NTAPI
LsaIFree_LSAPR_POLICY_INFORMATION(
    _In_ POLICY_INFORMATION_CLASS InformationClass,
    _In_opt_ PVOID Buffer);

#define TSP_POLICY_KEY      L"SOFTWARE\\Policies\\Microsoft\\Windows\\CredentialsDelegation"
#define TSP_DEFAULTS_KEY    L"SYSTEM\\CurrentControlSet\\Control\\Lsa\\Credssp\\PolicyDefaults"

/* Longest server name a policy list entry may hold, in characters */
#define TSP_POLICY_VALUE_CHARS  1024

typedef struct _TSP_POLICY_RULE
{
    PCWSTR Name;
    PCWSTR WorkgroupDefault;
    PCWSTR DomainDefault;
    PCWSTR ConcatName;
} TSP_POLICY_RULE, *PTSP_POLICY_RULE;

typedef struct _TSP_POLICY
{
    TSP_POLICY_RULE Allow;
    TSP_POLICY_RULE Deny;
} TSP_POLICY, *PTSP_POLICY;

/* Indexed by credential source, plus three for the NTLM only variants */
static const TSP_POLICY TspPolicies[] =
{
    {
        {L"AllowDefaultCredentials", NULL, NULL, L"ConcatenateDefaults_AllowDefault"},
        {L"DenyDefaultCredentials", NULL, NULL, L"ConcatenateDefaults_DenyDefault"}
    },
    {
        {L"AllowSavedCredentials", L"TERMSRV/*", L"TERMSRV/*", L"ConcatenateDefaults_AllowSaved"},
        {L"DenySavedCredentials", NULL, NULL, L"ConcatenateDefaults_DenySaved"}
    },
    {
        {L"AllowFreshCredentials", L"TERMSRV/*", L"TERMSRV/*", L"ConcatenateDefaults_AllowFresh"},
        {L"DenyFreshCredentials", NULL, NULL, L"ConcatenateDefaults_DenyFresh"}
    },
    {
        {L"AllowDefCredentialsWhenNTLMOnly", NULL, NULL, L"ConcatenateDefaults_AllowDefNTLMOnly"},
        {NULL, NULL, NULL, NULL}
    },
    {
        {L"AllowSavedCredentialsWhenNTLMOnly", L"TERMSRV/*", NULL, L"ConcatenateDefaults_AllowSavedNTLMOnly"},
        {NULL, NULL, NULL, NULL}
    },
    {
        {L"AllowFreshCredentialsWhenNTLMOnly", L"TERMSRV/*", L"TERMSRV/*", L"ConcatenateDefaults_AllowFreshNTLMOnly"},
        {NULL, NULL, NULL, NULL}
    }
};

#define TSP_POLICY_NTLM_ONLY    3


static
NTSTATUS
TspWin32ToStatus(
    _In_ LSTATUS Error)
{
    return (Error > 0) ? (NTSTATUS)HRESULT_FROM_WIN32(Error) : (NTSTATUS)Error;
}


/* A missing key is not an error, the key handle just stays NULL */
static
NTSTATUS
TspOpenPolicyKey(
    _In_ PCWSTR Path,
    _Out_ PHKEY Key)
{
    LSTATUS Error;

    *Key = NULL;
    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_READ, Key);
    if (Error == ERROR_FILE_NOT_FOUND)
    {
        *Key = NULL;
        return STATUS_SUCCESS;
    }

    return TspWin32ToStatus(Error);
}


/* Reads a DWORD switch; Value keeps Default when it is not there */
static
NTSTATUS
TspQuerySwitch(
    _In_ HKEY Key,
    _In_ PCWSTR Name,
    _In_ BOOLEAN Default,
    _Out_ PBOOLEAN Value)
{
    DWORD Type = 0;
    DWORD Data = 0;
    DWORD Size = sizeof(Data);
    LSTATUS Error;

    *Value = Default;

    Error = RegQueryValueExW(Key, Name, NULL, &Type, (PBYTE)&Data, &Size);
    if (Error == ERROR_FILE_NOT_FOUND)
        return STATUS_SUCCESS;
    if (Error != ERROR_SUCCESS)
        return TspWin32ToStatus(Error);
    if (Type != REG_DWORD)
        return (NTSTATUS)HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

    *Value = (Data != 0);
    return STATUS_SUCCESS;
}


/**
 * @brief Matches a target against one policy entry.
 *
 * A '*' stands for any middle part; everything else compares without case.
 */
static
BOOLEAN
TspMatchEntry(
    _In_opt_ PCWSTR Target,
    _In_ SIZE_T TargetLength,
    _In_opt_ PCWSTR Entry,
    _In_ SIZE_T EntryLength)
{
    PCWSTR Star;
    SIZE_T Head;
    SIZE_T Tail;

    if (Target == NULL || TargetLength == 0 || Entry == NULL || EntryLength == 0)
        return FALSE;

    Star = wcschr(Entry, L'*');
    if (Star == NULL)
        return _wcsicmp(Entry, Target) == 0;

    Head = Star - Entry;
    Tail = EntryLength - Head - 1;
    if (EntryLength - 1 > TargetLength)
        return FALSE;

    return _wcsnicmp(Entry, Target, Head) == 0 &&
           _wcsnicmp(Entry + EntryLength - Tail, Target + TargetLength - Tail, Tail) == 0;
}


/**
 * @brief Walks the REG_SZ values of a server list key.
 *
 * Without a target any entry in the list is a match.
 */
static
NTSTATUS
TspMatchList(
    _In_ HKEY List,
    _In_opt_ PCWSTR Target,
    _In_ SIZE_T TargetLength,
    _Out_ PBOOLEAN Match)
{
    WCHAR ValueName[256];
    DWORD NameLength;
    DWORD Type;
    DWORD Size;
    DWORD Index;
    SIZE_T Length;
    PWSTR Entry;
    LSTATUS Error;
    NTSTATUS Status = STATUS_SUCCESS;

    *Match = FALSE;

    Entry = TspAlloc(TSP_POLICY_VALUE_CHARS * sizeof(WCHAR));
    if (Entry == NULL)
        return E_OUTOFMEMORY;

    for (Index = 0; ; Index++)
    {
        NameLength = ARRAYSIZE(ValueName);
        Size = (TSP_POLICY_VALUE_CHARS - 1) * sizeof(WCHAR);
        Error = RegEnumValueW(List, Index, ValueName, &NameLength, NULL, &Type, (PBYTE)Entry, &Size);
        if (Error == ERROR_NO_MORE_ITEMS)
            break;
        if (Error == ERROR_SUCCESS && (Type != REG_SZ || Size / sizeof(WCHAR) >= TSP_POLICY_VALUE_CHARS))
            Error = ERROR_INVALID_DATA;
        if (Error != ERROR_SUCCESS)
        {
            Status = TspWin32ToStatus(Error);
            break;
        }

        /* The stored length counts the terminator */
        Length = Size / sizeof(WCHAR);
        Entry[Length] = UNICODE_NULL;
        if (Length != 0)
            Length--;

        if (Target == NULL || TspMatchEntry(Target, TargetLength, Entry, Length))
        {
            *Match = TRUE;
            break;
        }
    }

    TspFree(Entry);
    return Status;
}


static
BOOLEAN
TspIsDomainMember(VOID)
{
    PPOLICY_DNS_DOMAIN_INFO Info = NULL;
    BOOLEAN Member;

    if (!NT_SUCCESS(LsaIQueryInformationPolicyTrusted(PolicyDnsDomainInformation, (PVOID*)&Info)))
    {
        LsaIFree_LSAPR_POLICY_INFORMATION(PolicyDnsDomainInformation, Info);
        return FALSE;
    }

    Member = (Info != NULL && Info->Sid != NULL);
    LsaIFree_LSAPR_POLICY_INFORMATION(PolicyDnsDomainInformation, Info);
    return Member;
}


/**
 * @brief Checks one rule: the Group Policy list first, then the built in defaults.
 *
 * A policy that is present but switched off matches nothing. The defaults
 * only count when the policy list is missing or asks to be combined with them.
 */
static
NTSTATUS
TspCheckRule(
    _In_opt_ HKEY PolicyKey,
    _In_opt_ HKEY DefaultsKey,
    _In_ const TSP_POLICY_RULE *Rule,
    _In_opt_ PCWSTR Target,
    _In_ SIZE_T TargetLength,
    _Out_ PBOOLEAN Match)
{
    WCHAR DefaultsName[256];
    PCWSTR Default;
    HKEY List = NULL;
    BOOLEAN Disabled;
    BOOLEAN Concatenate;
    BOOLEAN Domain;
    LSTATUS Error;
    NTSTATUS Status = STATUS_SUCCESS;

    *Match = FALSE;

    if (Rule->Name == NULL)
        return STATUS_SUCCESS;

    if (PolicyKey != NULL)
    {
        Status = TspQuerySwitch(PolicyKey, Rule->Name, TRUE, &Disabled);
        if (!NT_SUCCESS(Status))
            return Status;
        Disabled = !Disabled;
        if (Disabled)
            return STATUS_SUCCESS;

        Error = RegOpenKeyExW(PolicyKey, Rule->Name, 0, KEY_READ, &List);
        if (Error != ERROR_FILE_NOT_FOUND)
        {
            if (Error != ERROR_SUCCESS)
                return TspWin32ToStatus(Error);

            Status = TspMatchList(List, Target, TargetLength, Match);
            RegCloseKey(List);
            List = NULL;
            if (!NT_SUCCESS(Status) || *Match || Rule->ConcatName == NULL)
                return Status;

            Status = TspQuerySwitch(PolicyKey, Rule->ConcatName, TRUE, &Concatenate);
            if (!NT_SUCCESS(Status) || !Concatenate)
                return Status;
        }
    }

    Domain = TspIsDomainMember();
    Default = Domain ? Rule->DomainDefault : Rule->WorkgroupDefault;

    if (DefaultsKey != NULL)
    {
        /* Domain members read the list with "Domain" appended to its name */
        wcsncpy(DefaultsName, Rule->Name, ARRAYSIZE(DefaultsName) - 1);
        DefaultsName[ARRAYSIZE(DefaultsName) - 1] = UNICODE_NULL;
        if (Domain)
            wcsncat(DefaultsName, L"Domain", ARRAYSIZE(DefaultsName) - wcslen(DefaultsName) - 1);

        Error = RegOpenKeyExW(DefaultsKey, DefaultsName, 0, KEY_READ, &List);
        if (Error == ERROR_SUCCESS)
        {
            Status = TspMatchList(List, Target, TargetLength, Match);
            RegCloseKey(List);
            if (!NT_SUCCESS(Status) || *Match)
                return Status;
        }
        else if (Error != ERROR_FILE_NOT_FOUND)
        {
            return TspWin32ToStatus(Error);
        }
    }

    if (Default == NULL)
        return STATUS_SUCCESS;

    if (Target == NULL)
        *Match = TRUE;
    else
        *Match = TspMatchEntry(Target, TargetLength, Default, wcslen(Default));

    return STATUS_SUCCESS;
}


/* A deny list hit wins over the allow list; without a target only allow counts */
static
NTSTATUS
TspCheckPolicy(
    _In_opt_ HKEY PolicyKey,
    _In_opt_ HKEY DefaultsKey,
    _In_opt_ PCWSTR Target,
    _In_ ULONG Index,
    _Out_ PBOOLEAN Allowed)
{
    SIZE_T Length = 0;
    BOOLEAN Denied = FALSE;
    NTSTATUS Status;

    *Allowed = FALSE;

    if (Target != NULL)
    {
        Length = wcslen(Target);
        Status = TspCheckRule(PolicyKey, DefaultsKey, &TspPolicies[Index].Deny, Target, Length, &Denied);
        if (!NT_SUCCESS(Status) || Denied)
            return Status;
    }

    return TspCheckRule(PolicyKey, DefaultsKey, &TspPolicies[Index].Allow, Target, Length, Allowed);
}


static
NTSTATUS
TspEvaluate(
    _In_opt_ PCWSTR Target,
    _In_ ULONG Index,
    _Out_ PBOOLEAN Allowed)
{
    HKEY PolicyKey = NULL;
    HKEY DefaultsKey = NULL;
    NTSTATUS Status;

    *Allowed = FALSE;

    Status = TspOpenPolicyKey(TSP_POLICY_KEY, &PolicyKey);
    if (!NT_SUCCESS(Status))
        return Status;

    TspOpenPolicyKey(TSP_DEFAULTS_KEY, &DefaultsKey);

    Status = TspCheckPolicy(PolicyKey, DefaultsKey, Target, Index, Allowed);

    if (PolicyKey != NULL)
        RegCloseKey(PolicyKey);
    if (DefaultsKey != NULL)
        RegCloseKey(DefaultsKey);
    return Status;
}


/**
 * @brief Decides whether credentials of the given source may go to the target.
 */
NTSTATUS
TspIsDelegationAllowed(
    _In_opt_ PCWSTR Target,
    _In_ ULONG Source,
    _Out_ PBOOLEAN Allowed)
{
    *Allowed = FALSE;

    if (Target == NULL && Source != TSP_SOURCE_DEFAULT)
        return E_INVALIDARG;
    if (Source > TSP_SOURCE_FRESH)
        return E_INVALIDARG;

    return TspEvaluate(Target, Source, Allowed);
}


/**
 * @brief Decides whether delegation may go ahead when only NTLM authenticated the server.
 */
NTSTATUS
TspIsNtlmServerAuthAllowed(
    _In_opt_ PCWSTR Target,
    _In_ ULONG Source,
    _Out_ PBOOLEAN Allowed)
{
    *Allowed = FALSE;

    if (Source > TSP_SOURCE_FRESH)
        return E_INVALIDARG;

    return TspEvaluate(Target, TSP_POLICY_NTLM_ONLY + Source, Allowed);
}


/**
 * @brief Whether any target may receive default credentials, so logons should keep them.
 */
NTSTATUS
TspDefaultCredsAllowed(
    _Out_ PBOOLEAN Allowed)
{
    HKEY PolicyKey = NULL;
    HKEY DefaultsKey = NULL;
    NTSTATUS Status;

    *Allowed = FALSE;

    Status = TspOpenPolicyKey(TSP_POLICY_KEY, &PolicyKey);
    if (!NT_SUCCESS(Status))
        return Status;

    TspOpenPolicyKey(TSP_DEFAULTS_KEY, &DefaultsKey);

    Status = TspCheckRule(PolicyKey,
                          DefaultsKey,
                          &TspPolicies[TSP_SOURCE_DEFAULT].Allow,
                          NULL,
                          0,
                          Allowed);

    if (PolicyKey != NULL)
        RegCloseKey(PolicyKey);
    if (DefaultsKey != NULL)
        RegCloseKey(DefaultsKey);
    return Status;
}
