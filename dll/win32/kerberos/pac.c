/*
 * PROJECT:     ReactOS Kerberos Security Package
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Privilege attribute certificate (MS-PAC) and token information
 */

#include "kerbp.h"

WINE_DEFAULT_DEBUG_CHANNEL(kerberos);

/* PAC buffer types, MS-PAC 2.4 */
#define PAC_LOGON_INFO          1
#define PAC_SERVER_CHECKSUM     6
#define PAC_PRIVSVR_CHECKSUM    7
#define PAC_CLIENT_INFO         10
#define PAC_UPN_DNS_INFO        12

/* KERB_VALIDATION_INFO UserFlags */
#define KRB_LOGON_EXTRA_SIDS        0x0020
#define KRB_LOGON_RESOURCE_GROUPS   0x0200

#define KRB_PAC_MAX_BUFFERS     64
#define KRB_MAX_SID_LENGTH      (8 + 4 * SID_MAX_SUB_AUTHORITIES)

/* Byte reader for the PAC and its NDR payload */
typedef struct _KRB_NDR
{
    const UCHAR *Base;
    ULONG Length;
    ULONG Offset;
    BOOLEAN Failed;
} KRB_NDR, *PKRB_NDR;

/* One RPC_UNICODE_STRING header waiting for its deferred buffer */
typedef struct _KRB_NDR_STRING
{
    USHORT Length;
    ULONG Referent;
    PUNICODE_STRING Target;
} KRB_NDR_STRING;


static
VOID
KrbNdrAlign(
    _Inout_ PKRB_NDR Ndr,
    _In_ ULONG Alignment)
{
    ULONG Aligned = (Ndr->Offset + Alignment - 1) & ~(Alignment - 1);

    if (Aligned > Ndr->Length)
        Ndr->Failed = TRUE;
    else
        Ndr->Offset = Aligned;
}


static
const UCHAR *
KrbNdrTake(
    _Inout_ PKRB_NDR Ndr,
    _In_ ULONG Size)
{
    const UCHAR *Data;

    if (Ndr->Failed || Size > Ndr->Length - Ndr->Offset)
    {
        Ndr->Failed = TRUE;
        return NULL;
    }

    Data = Ndr->Base + Ndr->Offset;
    Ndr->Offset += Size;
    return Data;
}


static
ULONG
KrbNdrUlong(
    _Inout_ PKRB_NDR Ndr)
{
    const UCHAR *Data;

    KrbNdrAlign(Ndr, 4);
    Data = KrbNdrTake(Ndr, 4);
    return Data ? *(const ULONG UNALIGNED *)Data : 0;
}


static
USHORT
KrbNdrUshort(
    _Inout_ PKRB_NDR Ndr)
{
    const UCHAR *Data;

    KrbNdrAlign(Ndr, 2);
    Data = KrbNdrTake(Ndr, 2);
    return Data ? *(const USHORT UNALIGNED *)Data : 0;
}


static
VOID
KrbNdrFiletime(
    _Inout_ PKRB_NDR Ndr,
    _Out_ PLARGE_INTEGER Time)
{
    Time->LowPart = KrbNdrUlong(Ndr);
    Time->HighPart = (LONG)KrbNdrUlong(Ndr);
}


static
VOID
KrbNdrStringHeader(
    _Inout_ PKRB_NDR Ndr,
    _Out_ KRB_NDR_STRING *Header,
    _In_ PUNICODE_STRING Target)
{
    Header->Length = KrbNdrUshort(Ndr);
    KrbNdrUshort(Ndr);
    Header->Referent = KrbNdrUlong(Ndr);
    Header->Target = Target;
}


static
VOID
KrbNdrStringBody(
    _Inout_ PKRB_NDR Ndr,
    _In_ const KRB_NDR_STRING *Header)
{
    const UCHAR *Chars;
    ULONG Actual;

    if (Header->Referent == 0)
    {
        KrbDupWide(Header->Target, L"", 0);
        return;
    }

    KrbNdrUlong(Ndr);
    KrbNdrUlong(Ndr);
    Actual = KrbNdrUlong(Ndr);

    Chars = KrbNdrTake(Ndr, Actual * sizeof(WCHAR));
    if (Chars == NULL)
        return;

    /* The length field may stop short of the transmitted characters */
    Actual = min(Actual, (ULONG)Header->Length / sizeof(WCHAR));
    if (!NT_SUCCESS(KrbDupWide(Header->Target, (PCWSTR)Chars, Actual)))
        Ndr->Failed = TRUE;
}


/* Reads a conformant RPC_SID into a new allocation */
static
PSID
KrbNdrSid(
    _Inout_ PKRB_NDR Ndr)
{
    const UCHAR *Body;
    ULONG Count;
    PSID Sid;

    Count = KrbNdrUlong(Ndr);
    if (Count > SID_MAX_SUB_AUTHORITIES)
    {
        Ndr->Failed = TRUE;
        return NULL;
    }

    Body = KrbNdrTake(Ndr, 8 + 4 * Count);
    if (Body == NULL || Body[1] != Count)
    {
        Ndr->Failed = TRUE;
        return NULL;
    }

    Sid = KrbAlloc(8 + 4 * Count);
    if (Sid == NULL)
    {
        Ndr->Failed = TRUE;
        return NULL;
    }

    RtlCopyMemory(Sid, Body, 8 + 4 * Count);
    if (!RtlValidSid(Sid))
    {
        KrbFree(Sid);
        Ndr->Failed = TRUE;
        return NULL;
    }

    return Sid;
}


/* Builds DomainSid + Rid */
static
PSID
KrbAppendRid(
    _In_ PSID Domain,
    _In_ ULONG Rid)
{
    UCHAR Count = *RtlSubAuthorityCountSid(Domain);
    PSID Sid;

    if (Count >= SID_MAX_SUB_AUTHORITIES)
        return NULL;

    Sid = KrbAlloc(RtlLengthRequiredSid(Count + 1));
    if (Sid == NULL)
        return NULL;

    RtlCopySid(RtlLengthRequiredSid(Count + 1), Sid, Domain);
    *RtlSubAuthorityCountSid(Sid) = Count + 1;
    *RtlSubAuthoritySid(Sid, Count) = Rid;
    return Sid;
}


/* PAC CONTAINER ************************************************************/

typedef struct _KRB_PAC_ENTRY
{
    ULONG Type;
    ULONG Size;
    ULONG Offset;
} KRB_PAC_ENTRY;


static
NTSTATUS
KrbReadPacEntries(
    _In_ const KRB_DATA *Pac,
    _Out_writes_(KRB_PAC_MAX_BUFFERS) KRB_PAC_ENTRY *Entries,
    _Out_ PULONG Count)
{
    const UCHAR *Data = Pac->Data;
    ULONG Buffers;
    ULONG Index;

    *Count = 0;

    if (Pac->Length < 8)
        return SEC_E_INVALID_TOKEN;

    Buffers = *(const ULONG UNALIGNED *)Data;
    if (Buffers == 0 || Buffers > KRB_PAC_MAX_BUFFERS || *(const ULONG UNALIGNED *)(Data + 4) != 0)
        return SEC_E_INVALID_TOKEN;
    if (8 + Buffers * 16 > Pac->Length)
        return SEC_E_INVALID_TOKEN;

    for (Index = 0; Index < Buffers; Index++)
    {
        const UCHAR *Info = Data + 8 + Index * 16;
        ULONG64 Offset = *(const ULONG64 UNALIGNED *)(Info + 8);

        Entries[Index].Type = *(const ULONG UNALIGNED *)Info;
        Entries[Index].Size = *(const ULONG UNALIGNED *)(Info + 4);

        if (Offset > Pac->Length || Entries[Index].Size > Pac->Length - Offset)
            return SEC_E_INVALID_TOKEN;
        Entries[Index].Offset = (ULONG)Offset;
    }

    *Count = Buffers;
    return STATUS_SUCCESS;
}


static
const KRB_PAC_ENTRY *
KrbFindPacEntry(
    _In_reads_(Count) const KRB_PAC_ENTRY *Entries,
    _In_ ULONG Count,
    _In_ ULONG Type)
{
    ULONG Index;

    for (Index = 0; Index < Count; Index++)
    {
        if (Entries[Index].Type == Type)
            return &Entries[Index];
    }

    return NULL;
}


/* Digs AD-WIN2K-PAC out of the AD-IF-RELEVANT wrapper */
NTSTATUS
KrbFindPac(
    _In_ const KRB_DATA *AuthData,
    _Out_ PKRB_DATA Pac)
{
    KRB_DER Outer;
    KRB_DER List;

    RtlZeroMemory(Pac, sizeof(*Pac));
    KrbDerInit(&Outer, AuthData);

    if (!KrbDerRead(&Outer, DER_SEQUENCE, &List, NULL))
        return SEC_E_NO_AUTHENTICATING_AUTHORITY;

    while (List.Left != 0)
    {
        KRB_DER Element;
        KRB_DATA Value;
        LONGLONG Type;

        if (!KrbDerRead(&List, DER_SEQUENCE, &Element, NULL) ||
            !KrbDerFieldInt(&Element, 0, &Type) ||
            !KrbDerFieldOctets(&Element, 1, &Value))
        {
            return SEC_E_INVALID_TOKEN;
        }

        if (Type == KRB_AD_WIN2K_PAC)
        {
            *Pac = Value;
            return STATUS_SUCCESS;
        }

        if (Type == KRB_AD_IF_RELEVANT && NT_SUCCESS(KrbFindPac(&Value, Pac)))
            return STATUS_SUCCESS;
    }

    return SEC_E_NO_AUTHENTICATING_AUTHORITY;
}


NTSTATUS
KrbVerifyPac(
    _In_ const KRB_DATA *Pac,
    _In_ const KRB_KEY *ServerKey,
    _In_ PLARGE_INTEGER AuthTime,
    _In_ PCUNICODE_STRING ClientName)
{
    KRB_PAC_ENTRY Entries[KRB_PAC_MAX_BUFFERS];
    const KRB_PAC_ENTRY *Server;
    const KRB_PAC_ENTRY *Kdc;
    const KRB_PAC_ENTRY *Client;
    const UCHAR *Signature;
    PUCHAR Copy;
    ULONG Count;
    ULONG SignatureLength;
    LONG SignatureType;
    NTSTATUS Status;

    Status = KrbReadPacEntries(Pac, Entries, &Count);
    if (!NT_SUCCESS(Status))
        return Status;

    Server = KrbFindPacEntry(Entries, Count, PAC_SERVER_CHECKSUM);
    Kdc = KrbFindPacEntry(Entries, Count, PAC_PRIVSVR_CHECKSUM);
    if (Server == NULL || Kdc == NULL || Server->Size < 4 || Kdc->Size < 4 ||
        KrbFindPacEntry(Entries, Count, PAC_LOGON_INFO) == NULL)
    {
        return SEC_E_INVALID_TOKEN;
    }

    SignatureType = *(const LONG UNALIGNED *)(Pac->Data + Server->Offset);
    Signature = Pac->Data + Server->Offset + 4;
    SignatureLength = Server->Size - 4;

    /* Both signatures are zeroed while the server one is computed */
    Copy = KrbAlloc(Pac->Length);
    if (Copy == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlCopyMemory(Copy, Pac->Data, Pac->Length);
    RtlZeroMemory(Copy + Server->Offset + 4, Server->Size - 4);
    RtlZeroMemory(Copy + Kdc->Offset + 4, Kdc->Size - 4);

    Status = KrbVerifyChecksum(ServerKey, SignatureType, KRB_USAGE_PAC_SIGNATURE,
                               Copy, Pac->Length, Signature,
                               min(SignatureLength, KrbChecksumLength(SignatureType)));
    KrbFree(Copy);
    if (!NT_SUCCESS(Status))
    {
        WARN("PAC server signature does not verify (0x%08lx)\n", Status);
        return SEC_E_INVALID_TOKEN;
    }

    /* PAC_CLIENT_INFO ties the PAC to this ticket */
    Client = KrbFindPacEntry(Entries, Count, PAC_CLIENT_INFO);
    if (Client != NULL && Client->Size >= 10)
    {
        const UCHAR *Info = Pac->Data + Client->Offset;
        USHORT NameLength = *(const USHORT UNALIGNED *)(Info + 8);
        UNICODE_STRING Name;

        if (*(const LONGLONG UNALIGNED *)Info != AuthTime->QuadPart || 10u + NameLength > Client->Size)
            return SEC_E_INVALID_TOKEN;

        Name.Buffer = (PWSTR)(Info + 10);
        Name.Length = NameLength;
        Name.MaximumLength = NameLength;
        if (ClientName != NULL && ClientName->Length != 0 &&
            !RtlEqualUnicodeString(&Name, ClientName, TRUE))
        {
            /* Enterprise names come back as the account name, only warn */
            TRACE("PAC client %wZ, ticket client %wZ\n", &Name, ClientName);
        }
    }

    return STATUS_SUCCESS;
}


/* LOGON INFO ***************************************************************/

static
NTSTATUS
KrbParseLogonInfo(
    _In_ const UCHAR *Data,
    _In_ ULONG Length,
    _Inout_ PKRB_PAC_INFO Info)
{
    KRB_NDR Ndr;
    KRB_NDR_STRING Strings[8];
    PSID DomainSid = NULL;
    PSID ResourceDomain = NULL;
    PULONG GroupRids = NULL;
    PULONG GroupAttrs = NULL;
    PULONG ResourceRids = NULL;
    PULONG ResourceAttrs = NULL;
    PSID *ExtraSids = NULL;
    PULONG ExtraAttrs = NULL;
    ULONG GroupCount;
    ULONG GroupsRef;
    ULONG DomainRef;
    ULONG SidCount;
    ULONG ExtraRef;
    ULONG ResourceDomainRef;
    ULONG ResourceCount;
    ULONG ResourceRef;
    ULONG UserId;
    ULONG PrimaryGroupId;
    ULONG Total;
    ULONG Index;
    ULONG Slot = 0;
    NTSTATUS Status = STATUS_SUCCESS;

    RtlZeroMemory(&Ndr, sizeof(Ndr));
    Ndr.Base = Data;
    Ndr.Length = Length;

    /* Type serialization header, private header, top level referent */
    if (Length < 20 || Data[0] != 1 || Data[1] != 0x10)
        return SEC_E_INVALID_TOKEN;
    Ndr.Offset = 16;
    if (KrbNdrUlong(&Ndr) == 0)
        return SEC_E_INVALID_TOKEN;

    KrbNdrFiletime(&Ndr, &Info->LogonTime);
    KrbNdrFiletime(&Ndr, &Info->LogoffTime);
    KrbNdrFiletime(&Ndr, &Info->KickOffTime);
    KrbNdrFiletime(&Ndr, &Info->PasswordLastSet);
    KrbNdrFiletime(&Ndr, &Info->PasswordCanChange);
    KrbNdrFiletime(&Ndr, &Info->PasswordMustChange);
    KrbNdrStringHeader(&Ndr, &Strings[0], &Info->EffectiveName);
    KrbNdrStringHeader(&Ndr, &Strings[1], &Info->FullName);
    KrbNdrStringHeader(&Ndr, &Strings[2], &Info->LogonScript);
    KrbNdrStringHeader(&Ndr, &Strings[3], &Info->ProfilePath);
    KrbNdrStringHeader(&Ndr, &Strings[4], &Info->HomeDirectory);
    KrbNdrStringHeader(&Ndr, &Strings[5], &Info->HomeDirectoryDrive);
    Info->LogonCount = KrbNdrUshort(&Ndr);
    Info->BadPasswordCount = KrbNdrUshort(&Ndr);
    UserId = KrbNdrUlong(&Ndr);
    PrimaryGroupId = KrbNdrUlong(&Ndr);
    GroupCount = KrbNdrUlong(&Ndr);
    GroupsRef = KrbNdrUlong(&Ndr);
    Info->UserFlags = KrbNdrUlong(&Ndr);
    KrbNdrTake(&Ndr, 16);
    KrbNdrStringHeader(&Ndr, &Strings[6], &Info->LogonServer);
    KrbNdrStringHeader(&Ndr, &Strings[7], &Info->LogonDomainName);
    DomainRef = KrbNdrUlong(&Ndr);
    KrbNdrUlong(&Ndr);
    KrbNdrUlong(&Ndr);
    Info->UserAccountControl = KrbNdrUlong(&Ndr);
    KrbNdrUlong(&Ndr);
    KrbNdrTake(&Ndr, 16);
    KrbNdrUlong(&Ndr);
    KrbNdrUlong(&Ndr);
    SidCount = KrbNdrUlong(&Ndr);
    ExtraRef = KrbNdrUlong(&Ndr);
    ResourceDomainRef = KrbNdrUlong(&Ndr);
    ResourceCount = KrbNdrUlong(&Ndr);
    ResourceRef = KrbNdrUlong(&Ndr);

    if (Ndr.Failed || GroupCount > 0x10000 || SidCount > 0x10000 || ResourceCount > 0x10000)
        return SEC_E_INVALID_TOKEN;

    /* Deferred pointees follow in declaration order */
    for (Index = 0; Index < 6; Index++)
        KrbNdrStringBody(&Ndr, &Strings[Index]);

    if (GroupsRef != 0)
    {
        if (KrbNdrUlong(&Ndr) != GroupCount)
            Ndr.Failed = TRUE;

        GroupRids = KrbAlloc((GroupCount + 1) * sizeof(ULONG));
        GroupAttrs = KrbAlloc((GroupCount + 1) * sizeof(ULONG));
        if (GroupRids == NULL || GroupAttrs == NULL)
            Status = STATUS_INSUFFICIENT_RESOURCES;

        for (Index = 0; NT_SUCCESS(Status) && Index < GroupCount && !Ndr.Failed; Index++)
        {
            GroupRids[Index] = KrbNdrUlong(&Ndr);
            GroupAttrs[Index] = KrbNdrUlong(&Ndr);
        }
    }
    else
    {
        GroupCount = 0;
    }

    KrbNdrStringBody(&Ndr, &Strings[6]);
    KrbNdrStringBody(&Ndr, &Strings[7]);

    if (DomainRef != 0)
        DomainSid = KrbNdrSid(&Ndr);

    if (ExtraRef != 0 && NT_SUCCESS(Status))
    {
        PULONG Referents = KrbAlloc((SidCount + 1) * sizeof(ULONG));

        ExtraSids = KrbAlloc((SidCount + 1) * sizeof(PSID));
        ExtraAttrs = KrbAlloc((SidCount + 1) * sizeof(ULONG));
        if (Referents == NULL || ExtraSids == NULL || ExtraAttrs == NULL)
            Status = STATUS_INSUFFICIENT_RESOURCES;

        if (NT_SUCCESS(Status) && KrbNdrUlong(&Ndr) != SidCount)
            Ndr.Failed = TRUE;

        for (Index = 0; NT_SUCCESS(Status) && Index < SidCount && !Ndr.Failed; Index++)
        {
            Referents[Index] = KrbNdrUlong(&Ndr);
            ExtraAttrs[Index] = KrbNdrUlong(&Ndr);
        }

        for (Index = 0; NT_SUCCESS(Status) && Index < SidCount && !Ndr.Failed; Index++)
        {
            if (Referents[Index] != 0)
                ExtraSids[Index] = KrbNdrSid(&Ndr);
        }

        KrbFree(Referents);
    }
    else
    {
        SidCount = 0;
    }

    if (ResourceDomainRef != 0)
        ResourceDomain = KrbNdrSid(&Ndr);

    if (ResourceRef != 0 && NT_SUCCESS(Status))
    {
        if (KrbNdrUlong(&Ndr) != ResourceCount)
            Ndr.Failed = TRUE;

        ResourceRids = KrbAlloc((ResourceCount + 1) * sizeof(ULONG));
        ResourceAttrs = KrbAlloc((ResourceCount + 1) * sizeof(ULONG));
        if (ResourceRids == NULL || ResourceAttrs == NULL)
            Status = STATUS_INSUFFICIENT_RESOURCES;

        for (Index = 0; NT_SUCCESS(Status) && Index < ResourceCount && !Ndr.Failed; Index++)
        {
            ResourceRids[Index] = KrbNdrUlong(&Ndr);
            ResourceAttrs[Index] = KrbNdrUlong(&Ndr);
        }
    }
    else
    {
        ResourceCount = 0;
    }

    if (NT_SUCCESS(Status) && (Ndr.Failed || DomainSid == NULL))
        Status = SEC_E_INVALID_TOKEN;

    if (!(Info->UserFlags & KRB_LOGON_EXTRA_SIDS))
        SidCount = 0;
    if (!(Info->UserFlags & KRB_LOGON_RESOURCE_GROUPS) || ResourceDomain == NULL)
        ResourceCount = 0;

    /* Account groups, extra SIDs and resource groups make the token groups */
    if (NT_SUCCESS(Status))
    {
        Info->UserSid = KrbAppendRid(DomainSid, UserId);
        Info->PrimaryGroupSid = KrbAppendRid(DomainSid, PrimaryGroupId);

        Total = GroupCount + SidCount + ResourceCount;
        Info->Groups = KrbAlloc(FIELD_OFFSET(TOKEN_GROUPS, Groups[Total + 1]));
        if (Info->UserSid == NULL || Info->PrimaryGroupSid == NULL || Info->Groups == NULL)
            Status = STATUS_INSUFFICIENT_RESOURCES;
    }

    for (Index = 0; NT_SUCCESS(Status) && Index < GroupCount; Index++)
    {
        Info->Groups->Groups[Slot].Sid = KrbAppendRid(DomainSid, GroupRids[Index]);
        Info->Groups->Groups[Slot].Attributes = GroupAttrs[Index];
        if (Info->Groups->Groups[Slot].Sid == NULL)
            Status = STATUS_INSUFFICIENT_RESOURCES;
        Slot++;
    }

    for (Index = 0; NT_SUCCESS(Status) && Index < SidCount; Index++)
    {
        if (ExtraSids[Index] == NULL)
            continue;
        Info->Groups->Groups[Slot].Sid = ExtraSids[Index];
        Info->Groups->Groups[Slot].Attributes = ExtraAttrs[Index];
        ExtraSids[Index] = NULL;
        Slot++;
    }

    for (Index = 0; NT_SUCCESS(Status) && Index < ResourceCount; Index++)
    {
        Info->Groups->Groups[Slot].Sid = KrbAppendRid(ResourceDomain, ResourceRids[Index]);
        Info->Groups->Groups[Slot].Attributes = ResourceAttrs[Index];
        if (Info->Groups->Groups[Slot].Sid == NULL)
            Status = STATUS_INSUFFICIENT_RESOURCES;
        Slot++;
    }

    if (Info->Groups != NULL)
        Info->Groups->GroupCount = Slot;

    if (ExtraSids != NULL)
    {
        for (Index = 0; Index < SidCount; Index++)
            KrbFree(ExtraSids[Index]);
    }

    KrbFree(ExtraSids);
    KrbFree(ExtraAttrs);
    KrbFree(GroupRids);
    KrbFree(GroupAttrs);
    KrbFree(ResourceRids);
    KrbFree(ResourceAttrs);
    KrbFree(DomainSid);
    KrbFree(ResourceDomain);
    return Status;
}


NTSTATUS
KrbParsePac(
    _In_ const KRB_DATA *Pac,
    _Out_ PKRB_PAC_INFO Info)
{
    KRB_PAC_ENTRY Entries[KRB_PAC_MAX_BUFFERS];
    const KRB_PAC_ENTRY *Logon;
    const KRB_PAC_ENTRY *Upn;
    ULONG Count;
    NTSTATUS Status;

    RtlZeroMemory(Info, sizeof(*Info));

    Status = KrbReadPacEntries(Pac, Entries, &Count);
    if (!NT_SUCCESS(Status))
        return Status;

    Logon = KrbFindPacEntry(Entries, Count, PAC_LOGON_INFO);
    if (Logon == NULL)
        return SEC_E_INVALID_TOKEN;

    Status = KrbParseLogonInfo(Pac->Data + Logon->Offset, Logon->Size, Info);
    if (!NT_SUCCESS(Status))
    {
        KrbFreePacInfo(Info);
        return Status;
    }

    Upn = KrbFindPacEntry(Entries, Count, PAC_UPN_DNS_INFO);
    if (Upn != NULL && Upn->Size >= 12)
    {
        const UCHAR *Base = Pac->Data + Upn->Offset;
        USHORT UpnLength = *(const USHORT UNALIGNED *)Base;
        USHORT UpnOffset = *(const USHORT UNALIGNED *)(Base + 2);
        USHORT DnsLength = *(const USHORT UNALIGNED *)(Base + 4);
        USHORT DnsOffset = *(const USHORT UNALIGNED *)(Base + 6);

        if ((ULONG)UpnOffset + UpnLength <= Upn->Size)
            KrbDupWide(&Info->Upn, (PCWSTR)(Base + UpnOffset), UpnLength / sizeof(WCHAR));
        if ((ULONG)DnsOffset + DnsLength <= Upn->Size)
            KrbDupWide(&Info->DnsDomainName, (PCWSTR)(Base + DnsOffset), DnsLength / sizeof(WCHAR));
    }

    return STATUS_SUCCESS;
}


VOID
KrbFreePacInfo(
    _Inout_ PKRB_PAC_INFO Info)
{
    ULONG Index;

    KrbFree(Info->UserSid);
    KrbFree(Info->PrimaryGroupSid);
    if (Info->Groups != NULL)
    {
        for (Index = 0; Index < Info->Groups->GroupCount; Index++)
            KrbFree(Info->Groups->Groups[Index].Sid);
        KrbFree(Info->Groups);
    }

    KrbFreeString(&Info->EffectiveName);
    KrbFreeString(&Info->FullName);
    KrbFreeString(&Info->LogonScript);
    KrbFreeString(&Info->ProfilePath);
    KrbFreeString(&Info->HomeDirectory);
    KrbFreeString(&Info->HomeDirectoryDrive);
    KrbFreeString(&Info->LogonServer);
    KrbFreeString(&Info->LogonDomainName);
    KrbFreeString(&Info->Upn);
    KrbFreeString(&Info->DnsDomainName);
    RtlZeroMemory(Info, sizeof(*Info));
}


/* TOKEN INFORMATION ********************************************************/

static
PSID
KrbLsaCopySid(
    _In_ PSID Sid)
{
    ULONG Length = RtlLengthSid(Sid);
    PSID Copy = KrbLsa->AllocateLsaHeap(Length);

    if (Copy != NULL)
        RtlCopySid(Length, Copy, Sid);
    return Copy;
}


VOID
KrbFreeTokenInfo(
    _In_opt_ PLSA_TOKEN_INFORMATION_V1 TokenInfo)
{
    ULONG Index;

    if (TokenInfo == NULL)
        return;

    if (TokenInfo->User.User.Sid != NULL)
        KrbLsa->FreeLsaHeap(TokenInfo->User.User.Sid);
    if (TokenInfo->PrimaryGroup.PrimaryGroup != NULL)
        KrbLsa->FreeLsaHeap(TokenInfo->PrimaryGroup.PrimaryGroup);
    if (TokenInfo->Groups != NULL)
    {
        for (Index = 0; Index < TokenInfo->Groups->GroupCount; Index++)
        {
            if (TokenInfo->Groups->Groups[Index].Sid != NULL)
                KrbLsa->FreeLsaHeap(TokenInfo->Groups->Groups[Index].Sid);
        }
        KrbLsa->FreeLsaHeap(TokenInfo->Groups);
    }
    if (TokenInfo->DefaultDacl.DefaultDacl != NULL)
        KrbLsa->FreeLsaHeap(TokenInfo->DefaultDacl.DefaultDacl);

    KrbLsa->FreeLsaHeap(TokenInfo);
}


/*
 * V1 token information in LSA heap pieces, the way lsasrv frees them.
 * LSA adds the well known logon groups, owner, DACL and privileges.
 */
NTSTATUS
KrbBuildTokenInfo(
    _In_ PKRB_PAC_INFO Info,
    _In_ PLARGE_INTEGER Expiration,
    _Out_ PLSA_TOKEN_INFORMATION_V1 *TokenInfo)
{
    static SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
    PLSA_TOKEN_INFORMATION_V1 Token;
    UCHAR OrgBuffer[SECURITY_MAX_SID_SIZE];
    PSID ThisOrg = (PSID)OrgBuffer;
    ULONG Count = Info->Groups ? Info->Groups->GroupCount : 0;
    ULONG Index;
    ULONG Slot = 0;

    *TokenInfo = NULL;

    Token = KrbLsa->AllocateLsaHeap(sizeof(*Token));
    if (Token == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Token, sizeof(*Token));

    Token->ExpirationTime = *Expiration;
    Token->User.User.Sid = KrbLsaCopySid(Info->UserSid);
    Token->PrimaryGroup.PrimaryGroup = KrbLsaCopySid(Info->PrimaryGroupSid);
    Token->Groups = KrbLsa->AllocateLsaHeap(FIELD_OFFSET(TOKEN_GROUPS, Groups[Count + 1]));

    if (Token->User.User.Sid == NULL || Token->PrimaryGroup.PrimaryGroup == NULL || Token->Groups == NULL)
    {
        KrbFreeTokenInfo(Token);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory(Token->Groups, FIELD_OFFSET(TOKEN_GROUPS, Groups[Count + 1]));

    for (Index = 0; Index < Count; Index++)
    {
        Token->Groups->Groups[Slot].Sid = KrbLsaCopySid(Info->Groups->Groups[Index].Sid);
        Token->Groups->Groups[Slot].Attributes = Info->Groups->Groups[Index].Attributes;
        if (Token->Groups->Groups[Slot].Sid == NULL)
        {
            Token->Groups->GroupCount = Slot;
            KrbFreeTokenInfo(Token);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        Slot++;
    }

    /* Domain logons are from this organization */
    RtlInitializeSid(ThisOrg, &NtAuthority, 1);
    *RtlSubAuthoritySid(ThisOrg, 0) = SECURITY_THIS_ORGANIZATION_RID;
    Token->Groups->Groups[Slot].Sid = KrbLsaCopySid(ThisOrg);
    Token->Groups->Groups[Slot].Attributes = SE_GROUP_MANDATORY | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_ENABLED;
    if (Token->Groups->Groups[Slot].Sid != NULL)
        Slot++;

    Token->Groups->GroupCount = Slot;
    *TokenInfo = Token;
    return STATUS_SUCCESS;
}
