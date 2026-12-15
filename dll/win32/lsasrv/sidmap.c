/*
 * PROJECT:     Local Security Authority Server DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SID name mappings registered with LsaManageSidNameMapping
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "lsasrv.h"

/* Operation types and error codes of LsaManageSidNameMapping */
#define SIDMAP_OP_ADD               0
#define SIDMAP_OP_REMOVE            1
#define SIDMAP_OP_ADD_MULTIPLE      2

#define SIDMAP_OK                   0
#define SIDMAP_NON_MAPPING_ERROR    1
#define SIDMAP_NAME_COLLISION       2
#define SIDMAP_SID_COLLISION        3
#define SIDMAP_DOMAIN_NOT_FOUND     4
#define SIDMAP_DOMAIN_SID_MISMATCH  5
#define SIDMAP_NOT_FOUND            6

#define SIDMAP_MAX_DOMAINS          16
#define SIDMAP_VIRTUAL_RID_FIRST    80
#define SIDMAP_VIRTUAL_RID_LAST     111

/* Translated entry flag: the name is not a SAM account */
#define SIDMAP_TRANSLATED_NOT_SAM   0x4
#define SIDMAP_MAX_NAME_BYTES       0x800
#define SIDMAP_MAX_ADD_MULTIPLE     4096

typedef struct _SIDMAP_ENTRY
{
    LIST_ENTRY AllLink;
    LIST_ENTRY Members;
    LIST_ENTRY MemberLink;
    struct _SIDMAP_ENTRY *Domain;
    UNICODE_STRING DomainName;
    UNICODE_STRING AccountName;
    PSID Sid;
} SIDMAP_ENTRY, *PSIDMAP_ENTRY;

static LIST_ENTRY SidMapList;
static ULONG SidMapDomainCount;
static RTL_RESOURCE SidMapLock;
static BOOLEAN SidMapReady;


VOID
LsapInitSidNameMapping(VOID)
{
    InitializeListHead(&SidMapList);
    SidMapDomainCount = 0;
    RtlInitializeResource(&SidMapLock);
    SidMapReady = TRUE;
}


static
BOOLEAN
SidMapIsDomain(
    _In_ PSIDMAP_ENTRY Entry)
{
    return (Entry->Domain == NULL);
}


static
BOOLEAN
SidMapNamesMatch(
    _In_ PCUNICODE_STRING First,
    _In_ PCUNICODE_STRING Second)
{
    return (RtlCompareUnicodeString(First, Second, TRUE) == 0);
}


static
PSIDMAP_ENTRY
SidMapFindDomain(
    _In_ PCUNICODE_STRING DomainName)
{
    PLIST_ENTRY Link;
    PSIDMAP_ENTRY Entry;

    for (Link = SidMapList.Flink; Link != &SidMapList; Link = Link->Flink)
    {
        Entry = CONTAINING_RECORD(Link, SIDMAP_ENTRY, AllLink);
        if (SidMapIsDomain(Entry) && SidMapNamesMatch(&Entry->DomainName, DomainName))
            return Entry;
    }

    return NULL;
}


static
PSIDMAP_ENTRY
SidMapFindAccount(
    _In_ PCUNICODE_STRING DomainName,
    _In_ PCUNICODE_STRING AccountName)
{
    PLIST_ENTRY Link;
    PSIDMAP_ENTRY Entry;

    for (Link = SidMapList.Flink; Link != &SidMapList; Link = Link->Flink)
    {
        Entry = CONTAINING_RECORD(Link, SIDMAP_ENTRY, AllLink);
        if (SidMapIsDomain(Entry))
            continue;

        if (SidMapNamesMatch(&Entry->AccountName, AccountName) &&
            SidMapNamesMatch(&Entry->DomainName, DomainName))
        {
            return Entry;
        }
    }

    return NULL;
}


static
PSIDMAP_ENTRY
SidMapFindSid(
    _In_ PSID Sid)
{
    PLIST_ENTRY Link;
    PSIDMAP_ENTRY Entry;

    for (Link = SidMapList.Flink; Link != &SidMapList; Link = Link->Flink)
    {
        Entry = CONTAINING_RECORD(Link, SIDMAP_ENTRY, AllLink);
        if (RtlEqualSid(Entry->Sid, Sid))
            return Entry;
    }

    return NULL;
}


/* Returns TRUE when Sid lives directly or indirectly under DomainSid */
static
BOOLEAN
SidMapSidIsUnderDomain(
    _In_ PSID DomainSid,
    _In_ PSID Sid)
{
    UCHAR DomainCount = *RtlSubAuthorityCountSid(DomainSid);
    UCHAR Index;

    if (*RtlSubAuthorityCountSid(Sid) <= DomainCount)
        return FALSE;

    if (RtlCompareMemory(RtlIdentifierAuthoritySid(DomainSid),
                         RtlIdentifierAuthoritySid(Sid),
                         sizeof(SID_IDENTIFIER_AUTHORITY)) != sizeof(SID_IDENTIFIER_AUTHORITY))
    {
        return FALSE;
    }

    for (Index = 0; Index < DomainCount; Index++)
    {
        if (*RtlSubAuthoritySid(DomainSid, Index) != *RtlSubAuthoritySid(Sid, Index))
            return FALSE;
    }

    return TRUE;
}


static
VOID
SidMapFreeEntry(
    _In_ PSIDMAP_ENTRY Entry)
{
    RemoveEntryList(&Entry->AllLink);

    if (SidMapIsDomain(Entry))
        SidMapDomainCount--;
    else
        RemoveEntryList(&Entry->MemberLink);

    RtlFreeHeap(RtlGetProcessHeap(), 0, Entry);
}


static
NTSTATUS
SidMapCreateEntry(
    _In_ PCUNICODE_STRING DomainName,
    _In_ PCUNICODE_STRING AccountName,
    _In_ PSID Sid,
    _Out_ PSIDMAP_ENTRY *NewEntry)
{
    PSIDMAP_ENTRY Entry;
    ULONG SidLength = RtlLengthSid(Sid);
    ULONG Size;
    PUCHAR Tail;

    Size = sizeof(*Entry) + DomainName->Length + sizeof(WCHAR) +
           AccountName->Length + sizeof(WCHAR) + sizeof(ULONG) + SidLength;

    Entry = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Size);
    if (Entry == NULL)
        return STATUS_NO_MEMORY;

    Tail = (PUCHAR)(Entry + 1);

    Entry->DomainName.Buffer = (PWSTR)Tail;
    Entry->DomainName.MaximumLength = DomainName->Length + sizeof(WCHAR);
    RtlCopyUnicodeString(&Entry->DomainName, DomainName);
    Tail += Entry->DomainName.MaximumLength;

    Entry->AccountName.Buffer = (PWSTR)Tail;
    Entry->AccountName.MaximumLength = AccountName->Length + sizeof(WCHAR);
    RtlCopyUnicodeString(&Entry->AccountName, AccountName);
    Tail += Entry->AccountName.MaximumLength;

    Entry->Sid = (PSID)ALIGN_UP_POINTER_BY(Tail, sizeof(ULONG));
    RtlCopySid(SidLength, Entry->Sid, Sid);

    InitializeListHead(&Entry->Members);
    InitializeListHead(&Entry->MemberLink);

    *NewEntry = Entry;
    return STATUS_SUCCESS;
}


/* A domain only mapping must be S-1-5-X with X in the virtual account range */
static
BOOLEAN
SidMapIsValidDomainSid(
    _In_ PSID Sid)
{
    static const SID_IDENTIFIER_AUTHORITY NtAuth = {SECURITY_NT_AUTHORITY};
    ULONG Rid;

    if (*RtlSubAuthorityCountSid(Sid) != 1)
        return FALSE;

    if (RtlCompareMemory(RtlIdentifierAuthoritySid(Sid),
                         &NtAuth,
                         sizeof(NtAuth)) != sizeof(NtAuth))
    {
        return FALSE;
    }

    Rid = *RtlSubAuthoritySid(Sid, 0);
    return (Rid >= SIDMAP_VIRTUAL_RID_FIRST && Rid <= SIDMAP_VIRTUAL_RID_LAST);
}


static
BOOLEAN
SidMapIsValidString(
    _In_ PCUNICODE_STRING String,
    _In_ BOOLEAN AllowEmpty)
{
    if (String->Length == 0)
        return AllowEmpty;

    if (String->Buffer == NULL || (String->Length & 1) || String->Length > String->MaximumLength)
        return FALSE;

    return (String->Length < SIDMAP_MAX_NAME_BYTES);
}


static
BOOLEAN
SidMapValidateAdd(
    _In_ PLSAPR_SID_NAME_MAPPING_ADD_INPUT Input)
{
    if (Input->Flags != 0)
        return FALSE;

    if (!SidMapIsValidString((PCUNICODE_STRING)&Input->DomainName, FALSE) ||
        !SidMapIsValidString((PCUNICODE_STRING)&Input->AccountName, TRUE))
    {
        return FALSE;
    }

    if (Input->Sid == NULL || !RtlValidSid(Input->Sid))
        return FALSE;

    if (Input->AccountName.Length == 0 && !SidMapIsValidDomainSid(Input->Sid))
        return FALSE;

    return TRUE;
}


static
BOOLEAN
SidMapValidateInput(
    _In_ ULONG OpType,
    _In_opt_ PLSAPR_SID_NAME_MAPPING_INPUT Input)
{
    PLSAPR_SID_NAME_MAPPING_REMOVE_INPUT Remove;
    ULONG Index;

    if (Input == NULL)
        return FALSE;

    switch (OpType)
    {
        case SIDMAP_OP_ADD:
            return SidMapValidateAdd(&Input->AddInput);

        case SIDMAP_OP_REMOVE:
            Remove = &Input->RemoveInput;
            return SidMapIsValidString((PCUNICODE_STRING)&Remove->DomainName, FALSE) &&
                   SidMapIsValidString((PCUNICODE_STRING)&Remove->AccountName, TRUE);

        case SIDMAP_OP_ADD_MULTIPLE:
            if (Input->AddMultipleInput.Count == 0 ||
                Input->AddMultipleInput.Count > SIDMAP_MAX_ADD_MULTIPLE ||
                Input->AddMultipleInput.Mappings == NULL)
            {
                return FALSE;
            }

            for (Index = 0; Index < Input->AddMultipleInput.Count; Index++)
            {
                if (!SidMapValidateAdd(&Input->AddMultipleInput.Mappings[Index]))
                    return FALSE;
            }
            return TRUE;
    }

    return FALSE;
}


static
NTSTATUS
SidMapAdd(
    _In_ PLSAPR_SID_NAME_MAPPING_ADD_INPUT Input,
    _Inout_ PLSAPR_SID_NAME_MAPPING_OUTPUT Output)
{
    PCUNICODE_STRING DomainName = (PCUNICODE_STRING)&Input->DomainName;
    PCUNICODE_STRING AccountName = (PCUNICODE_STRING)&Input->AccountName;
    PSIDMAP_ENTRY Domain;
    PSIDMAP_ENTRY Entry;
    NTSTATUS Status;

    Domain = SidMapFindDomain(DomainName);

    if (AccountName->Length != 0)
    {
        /* Accounts go under a domain that is already mapped */
        if (Domain == NULL)
        {
            Output->ErrorCode = SIDMAP_DOMAIN_NOT_FOUND;
            return STATUS_INVALID_PARAMETER;
        }

        if (!SidMapSidIsUnderDomain(Domain->Sid, Input->Sid))
        {
            Output->ErrorCode = SIDMAP_DOMAIN_SID_MISMATCH;
            return STATUS_INVALID_PARAMETER;
        }
    }
    else if (Domain != NULL)
    {
        Output->ErrorCode = SIDMAP_NAME_COLLISION;
        return STATUS_INVALID_PARAMETER;
    }

    if (SidMapFindSid(Input->Sid) != NULL)
    {
        Output->ErrorCode = SIDMAP_SID_COLLISION;
        return STATUS_INVALID_PARAMETER;
    }

    if (AccountName->Length != 0 && SidMapFindAccount(DomainName, AccountName) != NULL)
    {
        Output->ErrorCode = SIDMAP_NAME_COLLISION;
        return STATUS_INVALID_PARAMETER;
    }

    if (AccountName->Length == 0 && SidMapDomainCount >= SIDMAP_MAX_DOMAINS)
        return STATUS_NO_MEMORY;

    Status = SidMapCreateEntry(DomainName, AccountName, Input->Sid, &Entry);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Domain != NULL)
    {
        Entry->Domain = Domain;
        InsertTailList(&Domain->Members, &Entry->MemberLink);
    }
    else
    {
        SidMapDomainCount++;
    }

    InsertTailList(&SidMapList, &Entry->AllLink);
    return STATUS_SUCCESS;
}


static
NTSTATUS
SidMapRemove(
    _In_ PCUNICODE_STRING DomainName,
    _In_ PCUNICODE_STRING AccountName,
    _Inout_opt_ PLSAPR_SID_NAME_MAPPING_OUTPUT Output)
{
    PSIDMAP_ENTRY Entry;
    PSIDMAP_ENTRY Member;

    if (AccountName->Length != 0)
        Entry = SidMapFindAccount(DomainName, AccountName);
    else
        Entry = SidMapFindDomain(DomainName);

    if (Entry == NULL)
    {
        if (Output != NULL)
            Output->ErrorCode = SIDMAP_NOT_FOUND;
        return STATUS_NOT_FOUND;
    }

    /* Dropping a domain drops every account mapped under it */
    while (!IsListEmpty(&Entry->Members))
    {
        Member = CONTAINING_RECORD(Entry->Members.Flink, SIDMAP_ENTRY, MemberLink);
        SidMapFreeEntry(Member);
    }

    SidMapFreeEntry(Entry);
    return STATUS_SUCCESS;
}


static
NTSTATUS
SidMapAddMultiple(
    _In_ PLSAPR_SID_NAME_MAPPING_ADD_MULTIPLE_INPUT Input,
    _Inout_ PLSAPR_SID_NAME_MAPPING_OUTPUT Output)
{
    PLSAPR_SID_NAME_MAPPING_ADD_INPUT Mapping;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Added;

    for (Added = 0; Added < Input->Count; Added++)
    {
        Status = SidMapAdd(&Input->Mappings[Added], Output);
        if (!NT_SUCCESS(Status))
            break;
    }

    if (NT_SUCCESS(Status))
        return Status;

    /* Undo the mappings this call added, newest first */
    while (Added > 0)
    {
        Added--;
        Mapping = &Input->Mappings[Added];
        SidMapRemove((PCUNICODE_STRING)&Mapping->DomainName,
                     (PCUNICODE_STRING)&Mapping->AccountName,
                     NULL);
    }

    return Status;
}


static
NTSTATUS
SidMapCheckCallerTcb(VOID)
{
    PRIVILEGE_SET Required;
    HANDLE TokenHandle;
    BOOLEAN Granted = FALSE;
    NTSTATUS Status;
    NTSTATUS RevertStatus;

    Status = I_RpcMapWin32Status(RpcImpersonateClient(NULL));
    if (!NT_SUCCESS(Status))
        return Status;

    Status = NtOpenThreadToken(NtCurrentThread(), TOKEN_QUERY, TRUE, &TokenHandle);
    if (NT_SUCCESS(Status))
    {
        Required.PrivilegeCount = 1;
        Required.Control = PRIVILEGE_SET_ALL_NECESSARY;
        Required.Privilege[0].Luid.LowPart = SE_TCB_PRIVILEGE;
        Required.Privilege[0].Luid.HighPart = 0;
        Required.Privilege[0].Attributes = 0;

        Status = NtPrivilegeCheck(TokenHandle, &Required, &Granted);
        if (NT_SUCCESS(Status) && !Granted)
            Status = STATUS_PRIVILEGE_NOT_HELD;

        NtClose(TokenHandle);
    }

    RevertStatus = I_RpcMapWin32Status(RpcRevertToSelf());
    if (NT_SUCCESS(Status) && !NT_SUCCESS(RevertStatus))
        Status = RevertStatus;

    return Status;
}


/* Function 95 */
NTSTATUS
WINAPI
LsarManageSidNameMapping(
    _In_opt_ PLSAPR_SERVER_NAME SystemName,
    _In_ ULONG OpType,
    _In_ PLSAPR_SID_NAME_MAPPING_INPUT OpInput,
    _Out_ PLSAPR_SID_NAME_MAPPING_OUTPUT *OpOutput)
{
    PLSAPR_SID_NAME_MAPPING_OUTPUT Output;
    NTSTATUS Status;

    TRACE("LsarManageSidNameMapping(%lu %p %p)\n", OpType, OpInput, OpOutput);

    if (OpOutput == NULL)
        return STATUS_INVALID_PARAMETER;

    *OpOutput = NULL;

    if (OpType > SIDMAP_OP_ADD_MULTIPLE)
        return STATUS_INVALID_PARAMETER;

    Status = SidMapCheckCallerTcb();
    if (!NT_SUCCESS(Status))
        return Status;

    if (!SidMapValidateInput(OpType, OpInput))
        return STATUS_INVALID_PARAMETER;

    Output = MIDL_user_allocate(sizeof(*Output));
    if (Output == NULL)
        return STATUS_NO_MEMORY;

    Output->ErrorCode = SIDMAP_OK;
    *OpOutput = Output;

    RtlAcquireResourceExclusive(&SidMapLock, TRUE);

    switch (OpType)
    {
        case SIDMAP_OP_ADD:
            Status = SidMapAdd(&OpInput->AddInput, Output);
            break;

        case SIDMAP_OP_REMOVE:
            Status = SidMapRemove((PCUNICODE_STRING)&OpInput->RemoveInput.DomainName,
                                  (PCUNICODE_STRING)&OpInput->RemoveInput.AccountName,
                                  Output);
            break;

        default:
            Status = SidMapAddMultiple(&OpInput->AddMultipleInput, Output);
            break;
    }

    RtlReleaseResource(&SidMapLock);

    if (!NT_SUCCESS(Status) && Output->ErrorCode == SIDMAP_OK)
        Output->ErrorCode = SIDMAP_NON_MAPPING_ERROR;

    return Status;
}


static
NTSTATUS
SidMapReferenceDomain(
    _Inout_ PLSAPR_REFERENCED_DOMAIN_LIST DomainsBuffer,
    _In_ PSIDMAP_ENTRY Domain,
    _Out_ PLONG DomainIndex)
{
    ULONG Index;
    NTSTATUS Status;

    Status = LsapAddDomainToDomainsList(DomainsBuffer,
                                        &Domain->DomainName,
                                        Domain->Sid,
                                        &Index);
    if (NT_SUCCESS(Status))
        *DomainIndex = (LONG)Index;

    return Status;
}


static
PSID
SidMapCopySid(
    _In_ PSID Sid)
{
    ULONG Length = RtlLengthSid(Sid);
    PSID Copy;

    Copy = MIDL_user_allocate(Length);
    if (Copy != NULL)
        RtlCopySid(Length, Copy, Sid);

    return Copy;
}


/*
 * Resolves names that are still unmapped against the registered mappings.
 * An isolated name only matches a mapped domain.
 */
NTSTATUS
LsapLookupMappedNames(
    _In_ DWORD Count,
    _In_ PRPC_UNICODE_STRING DomainNames,
    _In_ PRPC_UNICODE_STRING AccountNames,
    _Inout_ PLSAPR_REFERENCED_DOMAIN_LIST DomainsBuffer,
    _Inout_ PLSAPR_TRANSLATED_SID_EX2 SidsBuffer,
    _Inout_ PULONG Mapped)
{
    PCUNICODE_STRING DomainName;
    PCUNICODE_STRING AccountName;
    PSIDMAP_ENTRY Domain;
    PSIDMAP_ENTRY Entry;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Index;

    if (!SidMapReady)
        return STATUS_SUCCESS;

    RtlAcquireResourceShared(&SidMapLock, TRUE);

    for (Index = 0; Index < Count; Index++)
    {
        if (SidsBuffer[Index].Use != SidTypeUnknown)
            continue;

        if (DomainNames[Index].Length != 0)
        {
            DomainName = (PCUNICODE_STRING)&DomainNames[Index];
            AccountName = (PCUNICODE_STRING)&AccountNames[Index];
        }
        else
        {
            DomainName = (PCUNICODE_STRING)&AccountNames[Index];
            AccountName = NULL;
        }

        Domain = SidMapFindDomain(DomainName);
        if (Domain == NULL)
            continue;

        Entry = Domain;
        if (AccountName != NULL)
        {
            Entry = SidMapFindAccount(DomainName, AccountName);
            if (Entry == NULL)
                continue;
        }

        SidsBuffer[Index].Sid = SidMapCopySid(Entry->Sid);
        if (SidsBuffer[Index].Sid == NULL)
        {
            Status = STATUS_NO_MEMORY;
            break;
        }

        Status = SidMapReferenceDomain(DomainsBuffer, Domain, &SidsBuffer[Index].DomainIndex);
        if (!NT_SUCCESS(Status))
            break;

        SidsBuffer[Index].Use = (Entry == Domain) ? SidTypeDomain : SidTypeWellKnownGroup;
        SidsBuffer[Index].Flags = SIDMAP_TRANSLATED_NOT_SAM;
        (*Mapped)++;
    }

    RtlReleaseResource(&SidMapLock);
    return Status;
}


NTSTATUS
LsapLookupMappedSids(
    _In_ PLSAPR_SID_ENUM_BUFFER SidEnumBuffer,
    _Inout_ PLSAPR_TRANSLATED_NAME_EX NamesBuffer,
    _Inout_ PLSAPR_REFERENCED_DOMAIN_LIST DomainsBuffer,
    _Inout_ PULONG Mapped)
{
    PSIDMAP_ENTRY Entry;
    PSIDMAP_ENTRY Domain;
    PCUNICODE_STRING Name;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Index;

    if (!SidMapReady)
        return STATUS_SUCCESS;

    RtlAcquireResourceShared(&SidMapLock, TRUE);

    for (Index = 0; Index < SidEnumBuffer->Entries; Index++)
    {
        if (NamesBuffer[Index].Use != SidTypeUnknown)
            continue;

        Entry = SidMapFindSid(SidEnumBuffer->SidInfo[Index].Sid);
        if (Entry == NULL)
            continue;

        Domain = SidMapIsDomain(Entry) ? Entry : Entry->Domain;
        Name = SidMapIsDomain(Entry) ? &Entry->DomainName : &Entry->AccountName;

        NamesBuffer[Index].Name.Buffer = MIDL_user_allocate(Name->MaximumLength);
        if (NamesBuffer[Index].Name.Buffer == NULL)
        {
            Status = STATUS_NO_MEMORY;
            break;
        }

        NamesBuffer[Index].Name.Length = 0;
        NamesBuffer[Index].Name.MaximumLength = Name->MaximumLength;
        RtlCopyUnicodeString((PUNICODE_STRING)&NamesBuffer[Index].Name, Name);

        Status = SidMapReferenceDomain(DomainsBuffer, Domain, &NamesBuffer[Index].DomainIndex);
        if (!NT_SUCCESS(Status))
            break;

        NamesBuffer[Index].Use = SidMapIsDomain(Entry) ? SidTypeDomain : SidTypeWellKnownGroup;
        NamesBuffer[Index].Flags = SIDMAP_TRANSLATED_NOT_SAM;
        (*Mapped)++;
    }

    RtlReleaseResource(&SidMapLock);
    return Status;
}

/* EOF */
