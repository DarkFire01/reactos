/*
 * PROJECT:     ReactOS Kerberos Security Package
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     AS and TGS exchanges, referrals and S4U
 */

#include "kerbp.h"

WINE_DEFAULT_DEBUG_CHANNEL(kerberos);

/* PA-PAC-OPTIONS bits, MS-KILE 2.2.10 */
#define KRB_PAC_OPTION_CLAIMS   0x80000000
#define KRB_PAC_OPTION_RBCD     0x10000000

/* Etype preference and the SupportedEncryptionTypes bit of each */
static const struct
{
    LONG EType;
    ULONG PolicyBit;
} KrbETypeOrder[] =
{
    {KRB_ETYPE_AES256_SHA1, 0x10},
    {KRB_ETYPE_AES128_SHA1, 0x08},
    {KRB_ETYPE_RC4_HMAC, 0x04},
};

LONGLONG KrbClockOffset;

/* NAMES ********************************************************************/

VOID
KrbFreeName(
    _Inout_ PKRB_NAME Name)
{
    ULONG Index;

    if (Name->Owned)
    {
        for (Index = 0; Index < Name->Count; Index++)
            KrbFreeData(&Name->Part[Index]);
    }

    RtlZeroMemory(Name, sizeof(*Name));
}


static
NTSTATUS
KrbAddNamePart(
    _Inout_ PKRB_NAME Name,
    _In_reads_(Chars) PCWSTR Text,
    _In_ ULONG Chars)
{
    UNICODE_STRING Part;

    if (Name->Count >= KRB_MAX_NAME_PARTS)
        return STATUS_NAME_TOO_LONG;

    Part.Buffer = (PWSTR)Text;
    Part.Length = (USHORT)(Chars * sizeof(WCHAR));
    Part.MaximumLength = Part.Length;

    Name->Owned = TRUE;
    return KrbUnicodeToUtf8(&Part, &Name->Part[Name->Count++]);
}


/* Splits on '/' only, enterprise names stay whole */
NTSTATUS
KrbSplitName(
    _In_ PCUNICODE_STRING Text,
    _In_ LONG Type,
    _Out_ PKRB_NAME Name)
{
    ULONG Chars = Text->Length / sizeof(WCHAR);
    ULONG Start = 0;
    ULONG Index;
    NTSTATUS Status = STATUS_SUCCESS;

    RtlZeroMemory(Name, sizeof(*Name));
    Name->Type = Type;
    Name->Owned = TRUE;

    if (Type == KRB_NT_ENTERPRISE_PRINCIPAL)
        return KrbAddNamePart(Name, Text->Buffer, Chars);

    for (Index = 0; Index <= Chars && NT_SUCCESS(Status); Index++)
    {
        if (Index == Chars || Text->Buffer[Index] == L'/')
        {
            Status = KrbAddNamePart(Name, Text->Buffer + Start, Index - Start);
            Start = Index + 1;
        }
    }

    if (!NT_SUCCESS(Status))
        KrbFreeName(Name);
    return Status;
}


/*
 * Takes "svc/host@REALM", "svc/host", "user@upn.suffix" or "user".
 * A name with an '@' but no '/' is an enterprise name without realm.
 */
NTSTATUS
KrbParsePrincipal(
    _In_ PCUNICODE_STRING Text,
    _In_ LONG DefaultType,
    _Out_ PKRB_NAME Name,
    _Out_ PUNICODE_STRING Realm)
{
    UNICODE_STRING Body = *Text;
    ULONG Chars = Text->Length / sizeof(WCHAR);
    ULONG At = Chars;
    BOOLEAN HasSlash = FALSE;
    LONG Type = DefaultType;
    ULONG Index;
    NTSTATUS Status;

    RtlZeroMemory(Realm, sizeof(*Realm));

    for (Index = 0; Index < Chars; Index++)
    {
        if (Text->Buffer[Index] == L'/')
            HasSlash = TRUE;
        else if (Text->Buffer[Index] == L'@')
            At = Index;
    }

    if (At != Chars && (HasSlash || DefaultType == KRB_NT_SRV_INST))
    {
        Body.Length = (USHORT)(At * sizeof(WCHAR));
        Status = KrbDupWide(Realm, Text->Buffer + At + 1, Chars - At - 1);
        if (!NT_SUCCESS(Status))
            return Status;
        KrbUpcaseString(Realm);
    }
    else if (At != Chars)
    {
        Type = KRB_NT_ENTERPRISE_PRINCIPAL;
    }
    else if (HasSlash && DefaultType == KRB_NT_PRINCIPAL)
    {
        Type = KRB_NT_SRV_INST;
    }

    Status = KrbSplitName(&Body, Type, Name);
    if (!NT_SUCCESS(Status))
        KrbFreeString(Realm);
    return Status;
}


NTSTATUS
KrbNameToString(
    _In_ const KRB_NAME *Name,
    _Out_ PUNICODE_STRING String)
{
    UNICODE_STRING Parts[KRB_MAX_NAME_PARTS];
    ULONG Total = 0;
    ULONG Index;
    PWCHAR Out;
    NTSTATUS Status = STATUS_SUCCESS;

    RtlZeroMemory(String, sizeof(*String));
    RtlZeroMemory(Parts, sizeof(Parts));

    for (Index = 0; Index < Name->Count && NT_SUCCESS(Status); Index++)
    {
        Status = KrbUtf8ToUnicode(&Name->Part[Index], &Parts[Index]);
        Total += Parts[Index].Length / sizeof(WCHAR) + 1;
    }

    if (NT_SUCCESS(Status))
    {
        if (Total > MAXUSHORT / sizeof(WCHAR))
            Status = STATUS_NAME_TOO_LONG;
        else
        {
            String->Buffer = KrbAlloc((Total + 1) * sizeof(WCHAR));
            if (String->Buffer == NULL)
                Status = STATUS_INSUFFICIENT_RESOURCES;
        }
    }

    if (NT_SUCCESS(Status))
    {
        Out = String->Buffer;
        for (Index = 0; Index < Name->Count; Index++)
        {
            if (Index != 0)
                *Out++ = L'/';
            RtlCopyMemory(Out, Parts[Index].Buffer, Parts[Index].Length);
            Out += Parts[Index].Length / sizeof(WCHAR);
        }
        *Out = UNICODE_NULL;
        String->Length = (USHORT)((Out - String->Buffer) * sizeof(WCHAR));
        String->MaximumLength = String->Length + sizeof(WCHAR);
    }

    for (Index = 0; Index < Name->Count; Index++)
        KrbFreeString(&Parts[Index]);

    return Status;
}


static
NTSTATUS
KrbBuildTgsName(
    _In_ PCUNICODE_STRING Realm,
    _Out_ PKRB_NAME Name)
{
    NTSTATUS Status;

    RtlZeroMemory(Name, sizeof(*Name));
    Name->Type = KRB_NT_SRV_INST;

    Status = KrbAddNamePart(Name, L"krbtgt", 6);
    if (NT_SUCCESS(Status))
        Status = KrbAddNamePart(Name, Realm->Buffer, Realm->Length / sizeof(WCHAR));
    if (!NT_SUCCESS(Status))
        KrbFreeName(Name);
    return Status;
}


/* Realm the holder of a krbtgt/X ticket talks to, which is X */
static
BOOLEAN
KrbTgtTargetRealm(
    _In_ PCUNICODE_STRING ServerName,
    _Out_ PUNICODE_STRING Realm)
{
    static const WCHAR Prefix[] = L"krbtgt/";
    ULONG PrefixChars = ARRAYSIZE(Prefix) - 1;

    if (ServerName->Length <= PrefixChars * sizeof(WCHAR) ||
        _wcsnicmp(ServerName->Buffer, Prefix, PrefixChars) != 0)
    {
        return FALSE;
    }

    Realm->Buffer = ServerName->Buffer + PrefixChars;
    Realm->Length = ServerName->Length - (USHORT)(PrefixChars * sizeof(WCHAR));
    Realm->MaximumLength = Realm->Length;
    return TRUE;
}


static
NTSTATUS
KrbConcatSalt(
    _In_ PCUNICODE_STRING Realm,
    _In_ const KRB_NAME *Name,
    _In_reads_opt_(ExtraCount) const KRB_DATA *Extra,
    _In_ ULONG ExtraCount,
    _Out_ PKRB_DATA Salt)
{
    KRB_DATA RealmUtf8;
    ULONG Total;
    ULONG Index;
    PUCHAR Out;
    NTSTATUS Status;

    Salt->Data = NULL;
    Salt->Length = 0;

    Status = KrbUnicodeToUtf8(Realm, &RealmUtf8);
    if (!NT_SUCCESS(Status))
        return Status;

    Total = RealmUtf8.Length;
    for (Index = 0; Name != NULL && Index < Name->Count; Index++)
        Total += Name->Part[Index].Length;
    for (Index = 0; Index < ExtraCount; Index++)
        Total += Extra[Index].Length;

    Salt->Data = KrbAlloc(Total);
    if (Salt->Data == NULL)
    {
        KrbFreeData(&RealmUtf8);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Out = Salt->Data;
    RtlCopyMemory(Out, RealmUtf8.Data, RealmUtf8.Length);
    Out += RealmUtf8.Length;
    for (Index = 0; Name != NULL && Index < Name->Count; Index++)
    {
        RtlCopyMemory(Out, Name->Part[Index].Data, Name->Part[Index].Length);
        Out += Name->Part[Index].Length;
    }
    for (Index = 0; Index < ExtraCount; Index++)
    {
        RtlCopyMemory(Out, Extra[Index].Data, Extra[Index].Length);
        Out += Extra[Index].Length;
    }

    Salt->Length = Total;
    KrbFreeData(&RealmUtf8);
    return STATUS_SUCCESS;
}


NTSTATUS
KrbBuildDefaultSalt(
    _In_ PCUNICODE_STRING Realm,
    _In_ const KRB_NAME *Name,
    _Out_ PKRB_DATA Salt)
{
    return KrbConcatSalt(Realm, Name, NULL, 0, Salt);
}


/* AD salts computer accounts as REALMhost<name>.<dns domain>, lower case */
NTSTATUS
KrbBuildMachineSalt(
    _Out_ PKRB_DATA Salt)
{
    UNICODE_STRING Host;
    KRB_DATA Extra[2];
    ULONG Chars;
    ULONG Index;
    NTSTATUS Status;

    Chars = (KrbMachineName.Length + KrbDnsDomain.Length) / sizeof(WCHAR) + 1;
    Host.Buffer = KrbAlloc((Chars + 1) * sizeof(WCHAR));
    if (Host.Buffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlCopyMemory(Host.Buffer, KrbMachineName.Buffer, KrbMachineName.Length);
    Host.Buffer[KrbMachineName.Length / sizeof(WCHAR)] = L'.';
    RtlCopyMemory(Host.Buffer + KrbMachineName.Length / sizeof(WCHAR) + 1,
                  KrbDnsDomain.Buffer,
                  KrbDnsDomain.Length);
    Host.Length = (USHORT)(Chars * sizeof(WCHAR));
    Host.MaximumLength = Host.Length + sizeof(WCHAR);
    for (Index = 0; Index < Chars; Index++)
        Host.Buffer[Index] = RtlDowncaseUnicodeChar(Host.Buffer[Index]);

    Extra[0].Data = (PUCHAR)"host";
    Extra[0].Length = 4;
    Status = KrbUnicodeToUtf8(&Host, &Extra[1]);
    KrbFreeString(&Host);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = KrbConcatSalt(&KrbMachineRealm, NULL, Extra, 2, Salt);
    KrbFreeData(&Extra[1]);
    return Status;
}


/* SHARED PIECES ************************************************************/

static
ULONG
KrbBuildETypeList(
    _Out_writes_(KRB_MAX_ETYPES) PLONG ETypes)
{
    ULONG Count = 0;
    ULONG Index;

    for (Index = 0; Index < ARRAYSIZE(KrbETypeOrder); Index++)
    {
        if (KrbParams.SupportedEncryptionTypes & KrbETypeOrder[Index].PolicyBit)
            ETypes[Count++] = KrbETypeOrder[Index].EType;
    }

    /* A policy that allows nothing we know still gets AES */
    if (Count == 0)
        ETypes[Count++] = KRB_ETYPE_AES256_SHA1;

    return Count;
}


static
BOOLEAN
KrbETypeAllowed(
    _In_ LONG EType)
{
    LONG ETypes[KRB_MAX_ETYPES];
    ULONG Count = KrbBuildETypeList(ETypes);
    ULONG Index;

    for (Index = 0; Index < Count; Index++)
    {
        if (ETypes[Index] == EType)
            return TRUE;
    }

    return FALSE;
}


static
ULONG
KrbNewNonce(VOID)
{
    ULONG Nonce = 0;

    KrbRandomBytes(&Nonce, sizeof(Nonce));
    return Nonce & 0x7FFFFFFF;
}


VOID
KrbSkewedTime(
    _Out_ PLARGE_INTEGER Now,
    _Out_ PULONG Usec)
{
    KrbGetTime(Now, Usec);
    Now->QuadPart += KrbClockOffset;
}


/* Fills a cache entry from a decrypted KDC reply */
static
NTSTATUS
KrbTicketFromReply(
    _In_ const KRB_KDC_REP *Rep,
    _In_ const KRB_ENC_KDC_REP *Part,
    _In_opt_ PCUNICODE_STRING TargetName,
    _In_opt_ PCUNICODE_STRING TargetRealm,
    _Out_ PKRB_TICKET_ENTRY *Out)
{
    PKRB_TICKET_ENTRY Ticket;
    UNICODE_STRING Issuer;
    NTSTATUS Status;

    *Out = NULL;

    Ticket = KrbAllocTicket();
    if (Ticket == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = KrbNameToString(&Rep->CName, &Ticket->ClientName);
    if (NT_SUCCESS(Status))
        Status = KrbUtf8ToUnicode(&Rep->CRealm, &Ticket->ClientRealm);
    if (NT_SUCCESS(Status))
        Status = KrbNameToString(&Part->SName, &Ticket->ServerName);
    if (NT_SUCCESS(Status))
        Status = KrbUtf8ToUnicode(&Part->SRealm, &Ticket->ServerRealm);
    if (NT_SUCCESS(Status))
        Status = KrbDupString(&Ticket->TargetName, TargetName ? TargetName : &Ticket->ServerName);
    if (NT_SUCCESS(Status))
        Status = KrbDupString(&Ticket->TargetRealm, TargetRealm ? TargetRealm : &Ticket->ServerRealm);

    if (NT_SUCCESS(Status))
    {
        Ticket->Ticket = KrbAlloc(Rep->Ticket.Raw.Length);
        if (Ticket->Ticket == NULL)
            Status = STATUS_INSUFFICIENT_RESOURCES;
    }

    if (!NT_SUCCESS(Status))
    {
        KrbReleaseTicket(Ticket);
        return Status;
    }

    RtlCopyMemory(Ticket->Ticket, Rep->Ticket.Raw.Data, Rep->Ticket.Raw.Length);
    Ticket->TicketLength = Rep->Ticket.Raw.Length;
    Ticket->TicketEType = Rep->Ticket.EncPart.EType;
    Ticket->ClientNameType = Rep->CName.Type;
    Ticket->ServerNameType = Part->SName.Type;
    Ticket->TicketFlags = Part->Flags;
    Ticket->AuthTime = Part->AuthTime;
    Ticket->StartTime = Part->StartTime;
    Ticket->EndTime = Part->EndTime;
    Ticket->RenewUntil = Part->RenewTill;
    Ticket->SessionKey = Part->Key;

    if (KrbTgtTargetRealm(&Ticket->ServerName, &Issuer))
        Ticket->CacheFlags |= KRB_CACHE_TGT;

    *Out = Ticket;
    return STATUS_SUCCESS;
}


/* Splits a KDC answer into an error code or a decoded reply */
static
NTSTATUS
KrbParseKdcAnswer(
    _In_ const KRB_DATA *Reply,
    _Out_ PKRB_KDC_REP Rep,
    _Out_ PKRB_ERROR Error,
    _Out_ PBOOLEAN IsError)
{
    *IsError = FALSE;

    if (Reply->Length != 0 && Reply->Data[0] == DER_APPLICATION(KRB_MSG_ERROR))
    {
        *IsError = TRUE;
        return KrbDecodeError(Reply, Error);
    }

    return KrbDecodeKdcRep(Reply, Rep);
}


/* AS EXCHANGE **************************************************************/

typedef struct _KRB_AS_STATE
{
    KRB_NAME CName;
    UNICODE_STRING Realm;
    KRB_KEY Key;
    BOOLEAN HaveKey;
    BOOLEAN PreAuth;
    BOOLEAN SkewFixed;
    ULONG Referrals;
} KRB_AS_STATE, *PKRB_AS_STATE;


/* Picks the first etype in ETYPE-INFO2 we are willing to use */
static
NTSTATUS
KrbKeyFromETypeInfo(
    _In_ PKRB_LOGON_SESSION Session,
    _In_ PKRB_AS_STATE State,
    _In_ const KRB_PA_LIST *PaList)
{
    const KRB_PA_DATA *Pa = KrbFindPa(PaList, KRB_PA_ETYPE_INFO2);
    KRB_ETYPE_INFO Info;
    KRB_DATA Salt;
    ULONG Index;
    NTSTATUS Status;

    if (Pa == NULL)
        return STATUS_NOT_FOUND;

    Status = KrbDecodeETypeInfo2(&Pa->Value, &Info);
    if (!NT_SUCCESS(Status))
        return Status;

    for (Index = 0; Index < Info.Count; Index++)
    {
        if (!KrbIsKnownEType(Info.Entry[Index].EType) || !KrbETypeAllowed(Info.Entry[Index].EType))
            continue;

        if (Info.Entry[Index].HasSalt)
        {
            Status = KrbSessionKeyForEType(Session,
                                           Info.Entry[Index].EType,
                                           &Info.Entry[Index].Salt,
                                           Info.Entry[Index].Params.Length ? &Info.Entry[Index].Params : NULL,
                                           &State->Key);
        }
        else
        {
            Status = KrbBuildDefaultSalt(&State->Realm, &State->CName, &Salt);
            if (NT_SUCCESS(Status))
            {
                Status = KrbSessionKeyForEType(Session,
                                               Info.Entry[Index].EType,
                                               &Salt,
                                               Info.Entry[Index].Params.Length ? &Info.Entry[Index].Params : NULL,
                                               &State->Key);
                KrbFreeData(&Salt);
            }
        }

        if (NT_SUCCESS(Status))
            State->HaveKey = TRUE;
        return Status;
    }

    return STATUS_KDC_UNKNOWN_ETYPE;
}


static
NTSTATUS
KrbBuildAsRequest(
    _In_ PKRB_AS_STATE State,
    _In_ const KRB_NAME *Service,
    _In_ ULONG Nonce,
    _Out_ PKRB_DATA Request)
{
    KRB_REQ_BODY Body;
    KRB_PA_DATA Pa[3];
    KRB_DATA RealmUtf8;
    KRB_DATA BodyBytes = {0, NULL};
    KRB_DATA TsPlain = {0, NULL};
    KRB_DATA TsCipher = {0, NULL};
    KRB_DATA PacRequest = {0, NULL};
    KRB_DATA PacOptions = {0, NULL};
    KRB_ENC_DATA EncData;
    LARGE_INTEGER Now;
    ULONG Usec;
    ULONG PaCount = 0;
    NTSTATUS Status;

    Status = KrbUnicodeToUtf8(&State->Realm, &RealmUtf8);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlZeroMemory(&Body, sizeof(Body));
    Body.Options = KRB_KDC_DEFAULT_OPTIONS | (KrbParams.RequestOptions & ~KRB_KDC_RENEW);
    Body.CName = &State->CName;
    Body.Realm = &RealmUtf8;
    Body.SName = Service;
    Body.Till.QuadPart = KRB_NEVER_EXPIRES;
    Body.HasRTime = TRUE;
    Body.RTime.QuadPart = KRB_NEVER_EXPIRES;
    Body.Nonce = Nonce;
    Body.ETypeCount = KrbBuildETypeList(Body.ETypes);

    Status = KrbEncodeReqBody(&Body, &BodyBytes);

    /* Encrypted timestamp once the KDC asked for pre-authentication */
    if (NT_SUCCESS(Status) && State->PreAuth && State->HaveKey)
    {
        KrbSkewedTime(&Now, &Usec);
        Status = KrbEncodePaEncTs(&Now, Usec, &TsPlain);
        if (NT_SUCCESS(Status))
        {
            Status = KrbEncrypt(&State->Key, KRB_USAGE_AS_REQ_PA_ENC_TS,
                                TsPlain.Data, TsPlain.Length, &TsCipher);
        }
        if (NT_SUCCESS(Status))
        {
            RtlZeroMemory(&EncData, sizeof(EncData));
            EncData.EType = State->Key.EType;
            EncData.Cipher = TsCipher;
            Status = KrbEncodeEncData(&EncData, &Pa[PaCount].Value);
            if (NT_SUCCESS(Status))
                Pa[PaCount++].Type = KRB_PA_ENC_TIMESTAMP;
        }
    }

    if (NT_SUCCESS(Status))
        Status = KrbEncodePacRequest(TRUE, &PacRequest);
    if (NT_SUCCESS(Status))
    {
        Pa[PaCount].Type = KRB_PA_PAC_REQUEST;
        Pa[PaCount++].Value = PacRequest;
        Status = KrbEncodePacOptions(KRB_PAC_OPTION_CLAIMS, &PacOptions);
    }
    if (NT_SUCCESS(Status))
    {
        Pa[PaCount].Type = KRB_PA_PAC_OPTIONS;
        Pa[PaCount++].Value = PacOptions;
        Status = KrbEncodeKdcReq(KRB_MSG_AS_REQ, Pa, PaCount, &BodyBytes, Request);
    }

    if (State->PreAuth && State->HaveKey && PaCount != 0 && Pa[0].Type == KRB_PA_ENC_TIMESTAMP)
        KrbFreeData(&Pa[0].Value);
    KrbFreeData(&PacRequest);
    KrbFreeData(&PacOptions);
    KrbFreeData(&TsPlain);
    KrbFreeData(&TsCipher);
    KrbFreeData(&BodyBytes);
    KrbFreeData(&RealmUtf8);
    return Status;
}


NTSTATUS
KrbAsExchange(
    _In_ PKRB_LOGON_SESSION Session,
    _In_opt_ const KRB_NAME *Service,
    _Out_ PKRB_TICKET_ENTRY *Ticket)
{
    KRB_AS_STATE State;
    KRB_NAME TgsName;
    UNICODE_STRING NameRealm;
    KRB_DATA Request = {0, NULL};
    KRB_DATA Reply = {0, NULL};
    KRB_DATA Plain = {0, NULL};
    KRB_KDC_REP Rep;
    KRB_ENC_KDC_REP Part;
    KRB_ERROR Error;
    BOOLEAN IsError;
    ULONG Nonce;
    ULONG Attempt;
    NTSTATUS Status;

    *Ticket = NULL;
    RtlZeroMemory(&State, sizeof(State));
    RtlZeroMemory(&TgsName, sizeof(TgsName));

    if (!(Session->Flags & KRB_SESSION_PASSWORD))
        return SEC_E_NO_CREDENTIALS;

    Status = KrbDupString(&State.Realm, &Session->Realm);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = KrbParsePrincipal(&Session->UserName, KRB_NT_PRINCIPAL, &State.CName, &NameRealm);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* user@REALM style input names its realm */
    if (NameRealm.Length != 0)
    {
        KrbFreeString(&State.Realm);
        State.Realm = NameRealm;
    }

    /* An enterprise name may carry its own realm guess in the suffix */
    if (State.Realm.Length == 0 && State.CName.Type == KRB_NT_ENTERPRISE_PRINCIPAL)
    {
        PWCHAR At = wcschr(Session->UserName.Buffer, L'@');

        KrbFreeString(&State.Realm);
        Status = KrbDupWide(&State.Realm, At + 1, (ULONG)wcslen(At + 1));
        if (!NT_SUCCESS(Status))
            goto Quit;
        KrbUpcaseString(&State.Realm);
    }

    for (Attempt = 0; Attempt < 6; Attempt++)
    {
        if (Service == NULL)
        {
            KrbFreeName(&TgsName);
            Status = KrbBuildTgsName(&State.Realm, &TgsName);
            if (!NT_SUCCESS(Status))
                break;
        }

        Nonce = KrbNewNonce();
        KrbFreeData(&Request);
        Status = KrbBuildAsRequest(&State, Service ? Service : &TgsName, Nonce, &Request);
        if (!NT_SUCCESS(Status))
            break;

        KrbFreeData(&Reply);
        Status = KrbCallKdc(&State.Realm, &Request, &Reply, FALSE);
        if (!NT_SUCCESS(Status))
            break;

        Status = KrbParseKdcAnswer(&Reply, &Rep, &Error, &IsError);
        if (!NT_SUCCESS(Status))
            break;

        if (IsError)
        {
            KRB_PA_LIST Hints;

            RtlZeroMemory(&Hints, sizeof(Hints));
            if (Error.EData.Length != 0)
                KrbDecodePaList(&Error.EData, &Hints);

            TRACE("AS-REQ for %wZ@%wZ: KDC error %ld\n", &Session->UserName, &State.Realm, Error.Code);

            if (Error.Code == KRB_ERR_PREAUTH_REQUIRED && !State.PreAuth)
            {
                Status = KrbKeyFromETypeInfo(Session, &State, &Hints);
                if (!NT_SUCCESS(Status))
                    break;
                State.PreAuth = TRUE;
                continue;
            }

            if (Error.Code == KRB_AP_ERR_SKEW && !State.SkewFixed && Error.STime.QuadPart != 0)
            {
                LARGE_INTEGER Now;

                KrbGetTime(&Now, NULL);
                KrbClockOffset = Error.STime.QuadPart - Now.QuadPart;
                State.SkewFixed = TRUE;
                continue;
            }

            /* Client referral to the realm that holds the account */
            if (Error.Code == KRB_ERR_WRONG_REALM && Error.CRealm.Length != 0 &&
                State.Referrals++ < KrbParams.MaxReferralCount)
            {
                KrbFreeString(&State.Realm);
                Status = KrbUtf8ToUnicode(&Error.CRealm, &State.Realm);
                if (!NT_SUCCESS(Status))
                    break;
                State.PreAuth = FALSE;
                State.HaveKey = FALSE;
                continue;
            }

            /* A changed salt shows up as a failure with new ETYPE-INFO2 */
            if (Error.Code == KRB_ERR_PREAUTH_FAILED && Attempt == 1 &&
                KrbFindPa(&Hints, KRB_PA_ETYPE_INFO2) != NULL)
            {
                KRB_KEY OldKey = State.Key;

                Status = KrbKeyFromETypeInfo(Session, &State, &Hints);
                if (NT_SUCCESS(Status) &&
                    (OldKey.EType != State.Key.EType ||
                     !RtlEqualMemory(OldKey.Value, State.Key.Value, OldKey.Length)))
                {
                    continue;
                }
            }

            Status = KrbMapKdcError(Error.Code);
            break;
        }

        if (Rep.MsgType != KRB_MSG_AS_REP)
        {
            Status = SEC_E_INVALID_TOKEN;
            break;
        }

        /* No pre-authentication needed, the reply says how to salt */
        if (!State.HaveKey || State.Key.EType != Rep.EncPart.EType)
        {
            Status = KrbKeyFromETypeInfo(Session, &State, &Rep.PaData);
            if (!NT_SUCCESS(Status) || State.Key.EType != Rep.EncPart.EType)
            {
                KRB_DATA Salt;

                Status = KrbBuildDefaultSalt(&State.Realm, &State.CName, &Salt);
                if (!NT_SUCCESS(Status))
                    break;
                Status = KrbSessionKeyForEType(Session, Rep.EncPart.EType, &Salt, NULL, &State.Key);
                KrbFreeData(&Salt);
                if (!NT_SUCCESS(Status))
                    break;
            }
        }

        Status = KrbDecrypt(&State.Key, KRB_USAGE_AS_REP, Rep.EncPart.Cipher.Data,
                            Rep.EncPart.Cipher.Length, &Plain);
        if (!NT_SUCCESS(Status))
        {
            Status = STATUS_WRONG_PASSWORD;
            break;
        }

        Status = KrbDecodeEncKdcRep(&Plain, &Part);
        if (NT_SUCCESS(Status) && Part.Nonce != Nonce)
            Status = SEC_E_INVALID_TOKEN;
        if (NT_SUCCESS(Status))
            Status = KrbTicketFromReply(&Rep, &Part, NULL, NULL, Ticket);
        break;
    }

    if (Attempt == 6 && NT_SUCCESS(Status))
        Status = STATUS_LOGON_FAILURE;

Quit:
    KrbFreeData(&Plain);
    KrbFreeData(&Request);
    KrbFreeData(&Reply);
    KrbFreeName(&State.CName);
    KrbFreeName(&TgsName);
    KrbFreeString(&State.Realm);
    RtlSecureZeroMemory(&State.Key, sizeof(State.Key));
    return Status;
}


NTSTATUS
KrbGetTgt(
    _In_ PKRB_LOGON_SESSION Session,
    _Out_ PKRB_TICKET_ENTRY *Tgt)
{
    PKRB_TICKET_ENTRY Ticket;
    NTSTATUS Status;

    *Tgt = KrbFindTicket(Session, NULL, NULL, KRB_CACHE_PRIMARY_TGT);
    if (*Tgt != NULL)
        return STATUS_SUCCESS;

    Status = KrbAsExchange(Session, NULL, &Ticket);
    if (!NT_SUCCESS(Status))
        return Status;

    Ticket->CacheFlags |= KRB_CACHE_TGT | KRB_CACHE_PRIMARY_TGT;
    KrbCacheTicket(Session, Ticket);
    *Tgt = Ticket;
    return STATUS_SUCCESS;
}


/* TGS EXCHANGE *************************************************************/

typedef struct _KRB_TGS_EXTRA
{
    ULONG Options;
    ULONG PacOptions;
    const KRB_PA_DATA *Pa;
    ULONG PaCount;
    const KRB_DATA *AdditionalTicket;
} KRB_TGS_EXTRA, *PKRB_TGS_EXTRA;


static
NTSTATUS
KrbTgsExchange(
    _In_ PKRB_TICKET_ENTRY Tgt,
    _In_ const KRB_NAME *SName,
    _In_opt_ PCUNICODE_STRING TargetName,
    _In_opt_ PCUNICODE_STRING TargetRealm,
    _In_opt_ const KRB_TGS_EXTRA *Extra,
    _Out_ PKRB_TICKET_ENTRY *Ticket,
    _Out_opt_ PLONG KdcError)
{
    UNICODE_STRING KdcRealm;
    KRB_REQ_BODY Body;
    KRB_AUTHENTICATOR Auth;
    KRB_ENC_DATA EncAuth;
    KRB_PA_DATA Pa[KRB_MAX_PA];
    KRB_DATA RealmUtf8 = {0, NULL};
    KRB_DATA ClientRealmUtf8 = {0, NULL};
    KRB_DATA BodyBytes = {0, NULL};
    KRB_DATA AuthPlain = {0, NULL};
    KRB_DATA ApReq = {0, NULL};
    KRB_DATA PacOptions = {0, NULL};
    KRB_DATA Request = {0, NULL};
    KRB_DATA Reply = {0, NULL};
    KRB_DATA Plain = {0, NULL};
    KRB_KDC_REP Rep;
    KRB_ENC_KDC_REP Part;
    KRB_ERROR Error;
    BOOLEAN IsError;
    UCHAR Checksum[KRB_MAX_CHECKSUM_SIZE];
    ULONG ChecksumLength;
    ULONG PaCount = 0;
    ULONG Index;
    NTSTATUS Status;

    *Ticket = NULL;
    if (KdcError != NULL)
        *KdcError = 0;

    RtlZeroMemory(&Auth, sizeof(Auth));
    RtlZeroMemory(&EncAuth, sizeof(EncAuth));

    if (!KrbTgtTargetRealm(&Tgt->ServerName, &KdcRealm))
        return SEC_E_INVALID_TOKEN;

    Status = KrbUnicodeToUtf8(&KdcRealm, &RealmUtf8);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlZeroMemory(&Body, sizeof(Body));
    Body.Options = (KRB_KDC_FORWARDABLE | KRB_KDC_RENEWABLE | KRB_KDC_CANONICALIZE) |
                   (KrbParams.RequestOptions & ~KRB_KDC_RENEW);
    if (Extra != NULL)
        Body.Options |= Extra->Options;
    Body.Realm = &RealmUtf8;
    Body.SName = SName;
    Body.Till.QuadPart = KRB_NEVER_EXPIRES;
    Body.Nonce = KrbNewNonce();
    Body.ETypeCount = KrbBuildETypeList(Body.ETypes);
    Body.AdditionalTicket = Extra ? Extra->AdditionalTicket : NULL;

    Status = KrbEncodeReqBody(&Body, &BodyBytes);

    /* The authenticator vouches for the body through a keyed checksum */
    if (NT_SUCCESS(Status))
    {
        Status = KrbChecksum(&Tgt->SessionKey,
                             KrbChecksumForEType(Tgt->SessionKey.EType),
                             KRB_USAGE_TGS_REQ_CKSUM,
                             BodyBytes.Data,
                             BodyBytes.Length,
                             Checksum,
                             &ChecksumLength);
    }
    if (NT_SUCCESS(Status))
        Status = KrbUnicodeToUtf8(&Tgt->ClientRealm, &ClientRealmUtf8);
    if (NT_SUCCESS(Status))
        Status = KrbSplitName(&Tgt->ClientName, Tgt->ClientNameType, &Auth.CName);

    if (NT_SUCCESS(Status))
    {
        Auth.CRealm = ClientRealmUtf8;
        Auth.HasChecksum = TRUE;
        Auth.ChecksumType = KrbChecksumForEType(Tgt->SessionKey.EType);
        Auth.Checksum.Data = Checksum;
        Auth.Checksum.Length = ChecksumLength;
        KrbSkewedTime(&Auth.CTime, &Auth.CUsec);
        Status = KrbEncodeAuthenticator(&Auth, &AuthPlain);
    }
    if (NT_SUCCESS(Status))
    {
        EncAuth.EType = Tgt->SessionKey.EType;
        Status = KrbEncrypt(&Tgt->SessionKey, KRB_USAGE_TGS_REQ_AUTH, AuthPlain.Data,
                            AuthPlain.Length, &EncAuth.Cipher);
    }
    if (NT_SUCCESS(Status))
    {
        KRB_DATA TgtBytes;

        TgtBytes.Data = Tgt->Ticket;
        TgtBytes.Length = Tgt->TicketLength;
        Status = KrbEncodeApReq(0, &TgtBytes, &EncAuth, &ApReq);
    }

    if (NT_SUCCESS(Status))
    {
        Pa[PaCount].Type = KRB_PA_TGS_REQ;
        Pa[PaCount++].Value = ApReq;

        Status = KrbEncodePacOptions(Extra && Extra->PacOptions ? Extra->PacOptions : KRB_PAC_OPTION_CLAIMS,
                                     &PacOptions);
    }
    if (NT_SUCCESS(Status))
    {
        Pa[PaCount].Type = KRB_PA_PAC_OPTIONS;
        Pa[PaCount++].Value = PacOptions;

        for (Index = 0; Extra != NULL && Index < Extra->PaCount && PaCount < KRB_MAX_PA; Index++)
            Pa[PaCount++] = Extra->Pa[Index];

        Status = KrbEncodeKdcReq(KRB_MSG_TGS_REQ, Pa, PaCount, &BodyBytes, &Request);
    }

    if (NT_SUCCESS(Status))
        Status = KrbCallKdc(&KdcRealm, &Request, &Reply, FALSE);
    if (NT_SUCCESS(Status))
        Status = KrbParseKdcAnswer(&Reply, &Rep, &Error, &IsError);

    if (NT_SUCCESS(Status) && IsError)
    {
        TRACE("TGS-REQ to %wZ: KDC error %ld\n", &KdcRealm, Error.Code);
        if (KdcError != NULL)
            *KdcError = Error.Code;
        Status = KrbMapKdcError(Error.Code);
    }
    else if (NT_SUCCESS(Status))
    {
        if (Rep.MsgType != KRB_MSG_TGS_REP)
            Status = SEC_E_INVALID_TOKEN;
        if (NT_SUCCESS(Status))
        {
            Status = KrbDecrypt(&Tgt->SessionKey, KRB_USAGE_TGS_REP_SESSION, Rep.EncPart.Cipher.Data,
                                Rep.EncPart.Cipher.Length, &Plain);
        }
        if (NT_SUCCESS(Status))
            Status = KrbDecodeEncKdcRep(&Plain, &Part);
        if (NT_SUCCESS(Status) && Part.Nonce != Body.Nonce)
            Status = SEC_E_INVALID_TOKEN;
        if (NT_SUCCESS(Status))
            Status = KrbTicketFromReply(&Rep, &Part, TargetName, TargetRealm, Ticket);
    }

    KrbFreeData(&Plain);
    KrbFreeData(&Reply);
    KrbFreeData(&Request);
    KrbFreeData(&PacOptions);
    KrbFreeData(&ApReq);
    KrbFreeData(&EncAuth.Cipher);
    KrbFreeData(&AuthPlain);
    KrbFreeName(&Auth.CName);
    KrbFreeData(&ClientRealmUtf8);
    KrbFreeData(&BodyBytes);
    KrbFreeData(&RealmUtf8);
    RtlSecureZeroMemory(Checksum, sizeof(Checksum));
    return Status;
}


/*
 * Walks referrals until the KDC hands out the ticket itself. Each
 * referral TGT is cached so the next request skips the walk.
 */
static
NTSTATUS
KrbFollowReferrals(
    _In_ PKRB_LOGON_SESSION Session,
    _In_ PKRB_TICKET_ENTRY StartTgt,
    _In_ const KRB_NAME *SName,
    _In_ PCUNICODE_STRING TargetName,
    _In_ PCUNICODE_STRING TargetRealm,
    _In_opt_ const KRB_TGS_EXTRA *Extra,
    _Out_ PKRB_TICKET_ENTRY *Ticket)
{
    PKRB_TICKET_ENTRY Tgt = StartTgt;
    PKRB_TICKET_ENTRY Result = NULL;
    ULONG Hop;
    LONG KdcError;
    NTSTATUS Status = STATUS_NO_LOGON_SERVERS;

    *Ticket = NULL;
    InterlockedIncrement(&Tgt->RefCount);

    for (Hop = 0; Hop <= KrbParams.MaxReferralCount; Hop++)
    {
        UNICODE_STRING Issued;
        UNICODE_STRING KdcRealm;

        Status = KrbTgsExchange(Tgt, SName, TargetName, TargetRealm, Extra, &Result, &KdcError);

        /* The local KDC may not know the name, ask the named realm */
        if (Status == STATUS_NO_TRUST_SAM_ACCOUNT && TargetRealm->Length != 0 &&
            KrbTgtTargetRealm(&Tgt->ServerName, &KdcRealm) &&
            !RtlEqualUnicodeString(&KdcRealm, TargetRealm, TRUE))
        {
            KRB_NAME CrossName;

            Status = KrbBuildTgsName(TargetRealm, &CrossName);
            if (NT_SUCCESS(Status))
            {
                Status = KrbTgsExchange(Tgt, &CrossName, NULL, NULL, NULL, &Result, NULL);
                KrbFreeName(&CrossName);
            }
            if (!NT_SUCCESS(Status))
                break;
        }
        else if (!NT_SUCCESS(Status))
        {
            break;
        }

        /* A krbtgt for another realm we did not ask for is a referral */
        if (KrbTgtTargetRealm(&Result->ServerName, &Issued) &&
            !(SName->Count == 2 && SName->Part[0].Length == 6 &&
              RtlEqualMemory(SName->Part[0].Data, "krbtgt", 6)))
        {
            KrbTgtTargetRealm(&Tgt->ServerName, &KdcRealm);
            if (RtlEqualUnicodeString(&Issued, &KdcRealm, TRUE))
            {
                Status = SEC_E_TARGET_UNKNOWN;
                KrbReleaseTicket(Result);
                Result = NULL;
                break;
            }

            Result->CacheFlags |= KRB_CACHE_TGT;
            KrbFreeString(&Result->TargetName);
            KrbFreeString(&Result->TargetRealm);
            KrbDupString(&Result->TargetName, &Result->ServerName);
            KrbDupString(&Result->TargetRealm, &Result->ServerRealm);
            KrbCacheTicket(Session, Result);

            KrbReleaseTicket(Tgt);
            Tgt = Result;
            Result = NULL;
            Status = STATUS_NO_LOGON_SERVERS;
            continue;
        }

        break;
    }

    KrbReleaseTicket(Tgt);

    if (NT_SUCCESS(Status) && Result != NULL)
    {
        *Ticket = Result;
        return STATUS_SUCCESS;
    }

    KrbReleaseTicket(Result);
    return NT_SUCCESS(Status) ? SEC_E_TARGET_UNKNOWN : Status;
}


NTSTATUS
KrbGetServiceTicket(
    _In_ PKRB_LOGON_SESSION Session,
    _In_ PCUNICODE_STRING Target,
    _In_ ULONG KdcOptions,
    _Out_ PKRB_TICKET_ENTRY *Ticket)
{
    PKRB_TICKET_ENTRY Tgt = NULL;
    PKRB_TICKET_ENTRY Result = NULL;
    KRB_TGS_EXTRA Extra;
    KRB_NAME SName;
    UNICODE_STRING Realm;
    NTSTATUS Status;

    *Ticket = KrbFindTicket(Session, Target, NULL, 0);
    if (*Ticket != NULL && !((*Ticket)->CacheFlags & KRB_CACHE_TGT))
        return STATUS_SUCCESS;
    KrbReleaseTicket(*Ticket);
    *Ticket = NULL;

    Status = KrbParsePrincipal(Target, KRB_NT_SRV_INST, &SName, &Realm);
    if (!NT_SUCCESS(Status))
        return Status;

    /* A session from an S4U logon has no TGT, it asks as the service */
    if (Session->Evidence != NULL && Session->ServiceSession != NULL)
    {
        Status = KrbS4UProxy(Session->ServiceSession, Session->Evidence, Target, &Result);
        if (NT_SUCCESS(Status))
        {
            KrbCacheTicket(Session, Result);
            *Ticket = Result;
        }
        KrbFreeName(&SName);
        KrbFreeString(&Realm);
        return Status;
    }

    Status = KrbGetTgt(Session, &Tgt);
    if (NT_SUCCESS(Status))
    {
        RtlZeroMemory(&Extra, sizeof(Extra));
        Extra.Options = KdcOptions;
        Status = KrbFollowReferrals(Session, Tgt, &SName, Target, &Realm, &Extra, &Result);
    }

    if (NT_SUCCESS(Status))
    {
        KrbCacheTicket(Session, Result);
        *Ticket = Result;
    }

    KrbReleaseTicket(Tgt);
    KrbFreeName(&SName);
    KrbFreeString(&Realm);
    return Status;
}


/* A forwarded TGT for delegation, never cached */
NTSTATUS
KrbGetForwardedTgt(
    _In_ PKRB_LOGON_SESSION Session,
    _In_ PCUNICODE_STRING Realm,
    _Out_ PKRB_TICKET_ENTRY *Ticket)
{
    PKRB_TICKET_ENTRY Tgt = NULL;
    KRB_TGS_EXTRA Extra;
    KRB_NAME SName;
    NTSTATUS Status;

    *Ticket = NULL;

    Status = KrbGetTgt(Session, &Tgt);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!(Tgt->TicketFlags & KRB_TKT_FORWARDABLE))
    {
        KrbReleaseTicket(Tgt);
        return SEC_E_DELEGATION_POLICY;
    }

    Status = KrbBuildTgsName(Realm, &SName);
    if (NT_SUCCESS(Status))
    {
        RtlZeroMemory(&Extra, sizeof(Extra));
        Extra.Options = KRB_KDC_FORWARDABLE | KRB_KDC_FORWARDED | KRB_KDC_RENEWABLE | KRB_KDC_CANONICALIZE;
        Status = KrbTgsExchange(Tgt, &SName, NULL, NULL, &Extra, Ticket, NULL);
        KrbFreeName(&SName);
    }

    KrbReleaseTicket(Tgt);
    return Status;
}


/* S4U **********************************************************************/

/* MS-SFU 2.2.1: HMAC-MD5 over name type, name parts, realm and package */
static
NTSTATUS
KrbBuildPaForUser(
    _In_ PKRB_TICKET_ENTRY Tgt,
    _In_ const KRB_NAME *User,
    _In_ const KRB_DATA *UserRealm,
    _Out_ PKRB_DATA Out)
{
    UCHAR Checksum[KRB_MAX_CHECKSUM_SIZE];
    ULONG ChecksumLength;
    ULONG Total = 4 + UserRealm->Length + 8;
    ULONG Index;
    PUCHAR Input;
    PUCHAR Cursor;
    NTSTATUS Status;

    for (Index = 0; Index < User->Count; Index++)
        Total += User->Part[Index].Length;

    Input = KrbAlloc(Total);
    if (Input == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Cursor = Input;
    *(PULONG)Cursor = (ULONG)User->Type;
    Cursor += 4;
    for (Index = 0; Index < User->Count; Index++)
    {
        RtlCopyMemory(Cursor, User->Part[Index].Data, User->Part[Index].Length);
        Cursor += User->Part[Index].Length;
    }
    RtlCopyMemory(Cursor, UserRealm->Data, UserRealm->Length);
    Cursor += UserRealm->Length;
    RtlCopyMemory(Cursor, "Kerberos", 8);

    Status = KrbChecksum(&Tgt->SessionKey, KRB_CKSUM_HMAC_MD5, KRB_USAGE_PAC_SIGNATURE,
                         Input, Total, Checksum, &ChecksumLength);
    KrbFree(Input);
    if (!NT_SUCCESS(Status))
        return Status;

    return KrbEncodePaForUser(User, UserRealm, Checksum, ChecksumLength, Out);
}


NTSTATUS
KrbS4USelf(
    _In_ PKRB_LOGON_SESSION Service,
    _In_ PCUNICODE_STRING ClientName,
    _In_ PCUNICODE_STRING ClientRealm,
    _Out_ PKRB_TICKET_ENTRY *Ticket)
{
    PKRB_TICKET_ENTRY Tgt = NULL;
    KRB_TGS_EXTRA Extra;
    KRB_PA_DATA ForUser;
    KRB_NAME User;
    KRB_NAME Self;
    KRB_DATA UserRealm = {0, NULL};
    UNICODE_STRING Realm;
    UNICODE_STRING SelfName;
    NTSTATUS Status;

    *Ticket = NULL;
    RtlZeroMemory(&ForUser, sizeof(ForUser));
    RtlZeroMemory(&Self, sizeof(Self));

    Status = KrbParsePrincipal(ClientName, KRB_NT_PRINCIPAL, &User, &Realm);
    if (!NT_SUCCESS(Status))
        return Status;
    KrbFreeString(&Realm);

    Status = KrbUnicodeToUtf8((ClientRealm && ClientRealm->Length) ? ClientRealm : &Service->Realm,
                              &UserRealm);
    if (NT_SUCCESS(Status))
        Status = KrbGetTgt(Service, &Tgt);
    if (NT_SUCCESS(Status))
        Status = KrbBuildPaForUser(Tgt, &User, &UserRealm, &ForUser.Value);

    /* The ticket is for the service itself, by account name */
    if (NT_SUCCESS(Status))
    {
        ForUser.Type = KRB_PA_FOR_USER;
        SelfName = Service->UserName;
        Status = KrbSplitName(&SelfName, KRB_NT_PRINCIPAL, &Self);
    }

    if (NT_SUCCESS(Status))
    {
        RtlZeroMemory(&Extra, sizeof(Extra));
        Extra.Pa = &ForUser;
        Extra.PaCount = 1;
        Status = KrbTgsExchange(Tgt, &Self, ClientName, ClientRealm, &Extra, Ticket, NULL);
    }

    if (NT_SUCCESS(Status))
        (*Ticket)->CacheFlags |= KRB_CACHE_S4U;

    KrbReleaseTicket(Tgt);
    KrbFreeData(&ForUser.Value);
    KrbFreeData(&UserRealm);
    KrbFreeName(&User);
    KrbFreeName(&Self);
    return Status;
}


NTSTATUS
KrbS4UProxy(
    _In_ PKRB_LOGON_SESSION Service,
    _In_ PKRB_TICKET_ENTRY Evidence,
    _In_ PCUNICODE_STRING Target,
    _Out_ PKRB_TICKET_ENTRY *Ticket)
{
    PKRB_TICKET_ENTRY Tgt = NULL;
    KRB_TGS_EXTRA Extra;
    KRB_DATA EvidenceBytes;
    KRB_NAME SName;
    UNICODE_STRING Realm;
    NTSTATUS Status;

    *Ticket = NULL;

    if (!(Evidence->TicketFlags & KRB_TKT_FORWARDABLE))
        return SEC_E_DELEGATION_POLICY;

    Status = KrbParsePrincipal(Target, KRB_NT_SRV_INST, &SName, &Realm);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = KrbGetTgt(Service, &Tgt);
    if (NT_SUCCESS(Status))
    {
        EvidenceBytes.Data = Evidence->Ticket;
        EvidenceBytes.Length = Evidence->TicketLength;

        RtlZeroMemory(&Extra, sizeof(Extra));
        Extra.Options = KRB_KDC_CNAME_IN_ADDL;
        Extra.PacOptions = KRB_PAC_OPTION_CLAIMS | KRB_PAC_OPTION_RBCD;
        Extra.AdditionalTicket = &EvidenceBytes;
        Status = KrbFollowReferrals(Service, Tgt, &SName, Target, &Realm, &Extra, Ticket);
    }

    KrbReleaseTicket(Tgt);
    KrbFreeName(&SName);
    KrbFreeString(&Realm);
    return Status;
}
