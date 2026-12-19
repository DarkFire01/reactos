/*
 * PROJECT:     ReactOS Kerberos Security Package
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     LSA mode credentials and security contexts
 */

#include "kerbp.h"

WINE_DEFAULT_DEBUG_CHANNEL(kerberos);


/* Flags of the 0x8003 authenticator checksum, RFC 4121 4.1.1.1 */
#define KRB_GSS_DELEG           0x0001
#define KRB_GSS_MUTUAL          0x0002
#define KRB_GSS_REPLAY          0x0004
#define KRB_GSS_SEQUENCE        0x0008
#define KRB_GSS_CONF            0x0010
#define KRB_GSS_INTEG           0x0020
#define KRB_GSS_DCE_STYLE       0x1000
#define KRB_GSS_IDENTIFY        0x2000
#define KRB_GSS_EXTENDED_ERROR  0x4000

#define KRB_GSS_BINDINGS_SIZE   16
#define KRB_GSS_CHECKSUM_SIZE   24

/* GSS token identifiers around AP messages */
#define KRB_TOK_AP_REQ          0x0100
#define KRB_TOK_AP_REP          0x0200
#define KRB_TOK_ERROR           0x0300

#define KRB_AP_ERR_TKT_NYV      33
#define KRB_AP_ERR_REPEAT       34
#define KRB_AP_ERR_BADMATCH     36
#define KRB_AP_ERR_SKEW_CODE    37
#define KRB_AP_ERR_MODIFIED     41
#define KRB_ERR_GENERIC         60

/* Requirements Kerberos can grant */
#define KRB_ISC_GRANTABLE  (ISC_REQ_MUTUAL_AUTH | ISC_REQ_REPLAY_DETECT | ISC_REQ_SEQUENCE_DETECT | \
                            ISC_REQ_CONFIDENTIALITY | ISC_REQ_USE_SESSION_KEY | ISC_REQ_USE_DCE_STYLE | \
                            ISC_REQ_CONNECTION | ISC_REQ_EXTENDED_ERROR | ISC_REQ_INTEGRITY | \
                            ISC_REQ_IDENTIFY)


/* HELPERS ******************************************************************/

static
PSecBuffer
KrbFindBuffer(
    _In_opt_ PSecBufferDesc Desc,
    _In_ ULONG Type)
{
    ULONG Index;

    if (Desc == NULL)
        return NULL;

    for (Index = 0; Index < Desc->cBuffers; Index++)
    {
        if ((Desc->pBuffers[Index].BufferType & ~SECBUFFER_ATTRMASK) == Type)
            return &Desc->pBuffers[Index];
    }

    return NULL;
}


/* Copies a token into the output, allocating it when the caller did not */
static
NTSTATUS
KrbReturnToken(
    _Inout_opt_ PSecBufferDesc Output,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    PSecBuffer Token = KrbFindBuffer(Output, SECBUFFER_TOKEN);

    if (Token == NULL)
        return (Length == 0) ? STATUS_SUCCESS : SEC_E_BUFFER_TOO_SMALL;

    if (Token->pvBuffer == NULL)
    {
        Token->cbBuffer = 0;
        if (Length == 0)
            return STATUS_SUCCESS;

        Token->pvBuffer = KrbLsa->AllocateLsaHeap(Length);
        if (Token->pvBuffer == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;
    }
    else if (Token->cbBuffer < Length)
    {
        return SEC_E_BUFFER_TOO_SMALL;
    }

    if (Length != 0)
        RtlCopyMemory(Token->pvBuffer, Data, Length);
    Token->cbBuffer = Length;
    return STATUS_SUCCESS;
}


/* The SSPI answer for statuses that callers know better as SEC_E codes */
NTSTATUS
KrbMapSecStatus(
    _In_ NTSTATUS Status)
{
    switch (Status)
    {
        case STATUS_NO_LOGON_SERVERS:
            return SEC_E_NO_AUTHENTICATING_AUTHORITY;
        case STATUS_NO_TRUST_SAM_ACCOUNT:
            return SEC_E_TARGET_UNKNOWN;
        case STATUS_TIME_DIFFERENCE_AT_DC:
            return SEC_E_TIME_SKEW;
        case STATUS_WRONG_PASSWORD:
        case STATUS_LOGON_FAILURE:
        case STATUS_NO_SUCH_USER:
        case STATUS_ACCOUNT_DISABLED:
        case STATUS_ACCOUNT_EXPIRED:
        case STATUS_ACCOUNT_LOCKED_OUT:
        case STATUS_ACCOUNT_RESTRICTION:
        case STATUS_PASSWORD_EXPIRED:
        case STATUS_PASSWORD_MUST_CHANGE:
        case STATUS_INVALID_LOGON_HOURS:
        case STATUS_INVALID_WORKSTATION:
            return SEC_E_LOGON_DENIED;
        case STATUS_NO_TRUST_LSA_SECRET:
            return SEC_E_NO_CREDENTIALS;
        case STATUS_INSUFFICIENT_RESOURCES:
        case STATUS_NO_MEMORY:
            return SEC_E_INSUFFICIENT_MEMORY;
        case STATUS_NOT_SUPPORTED:
            return SEC_E_UNSUPPORTED_FUNCTION;
    }

    return Status;
}


static
VOID
KrbToLocalTime(
    _In_ PLARGE_INTEGER SystemTime,
    _Out_ PTimeStamp Expiry)
{
    LARGE_INTEGER Local;

    if (SystemTime->QuadPart >= KRB_NEVER_EXPIRES - 1 || SystemTime->QuadPart == 0)
        Local.QuadPart = KRB_NEVER_EXPIRES;
    else
        RtlSystemTimeToLocalTime(SystemTime, &Local);

    Expiry->LowPart = Local.LowPart;
    Expiry->HighPart = Local.HighPart;
}


/* ISC_RET form to ASC_RET form, the bits below 0x1000 are shared */
static
ULONG
KrbServerAttributes(
    _In_ ULONG Attributes)
{
    ULONG Result = Attributes & 0xF3F;

    if (Attributes & ISC_RET_EXTENDED_ERROR)
        Result |= ASC_RET_EXTENDED_ERROR;
    if (Attributes & ISC_RET_INTEGRITY)
        Result |= ASC_RET_INTEGRITY;
    if (Attributes & ISC_RET_IDENTIFY)
        Result |= ASC_RET_IDENTIFY;
    if (Attributes & ISC_RET_NULL_SESSION)
        Result |= ASC_RET_NULL_SESSION;
    return Result;
}


static
ULONG
KrbRequirementsToGss(
    _In_ ULONG Requirements)
{
    ULONG Flags = 0;

    if (Requirements & ISC_REQ_MUTUAL_AUTH)
        Flags |= KRB_GSS_MUTUAL;
    if (Requirements & ISC_REQ_REPLAY_DETECT)
        Flags |= KRB_GSS_REPLAY;
    if (Requirements & ISC_REQ_SEQUENCE_DETECT)
        Flags |= KRB_GSS_SEQUENCE;
    if (Requirements & ISC_REQ_CONFIDENTIALITY)
        Flags |= KRB_GSS_CONF;
    if (Requirements & ISC_REQ_INTEGRITY)
        Flags |= KRB_GSS_INTEG;
    if (Requirements & ISC_REQ_USE_DCE_STYLE)
        Flags |= KRB_GSS_DCE_STYLE;
    if (Requirements & ISC_REQ_IDENTIFY)
        Flags |= KRB_GSS_IDENTIFY;
    if (Requirements & ISC_REQ_EXTENDED_ERROR)
        Flags |= KRB_GSS_EXTENDED_ERROR;
    return Flags;
}


static
ULONG
KrbGssToAttributes(
    _In_ ULONG Flags)
{
    ULONG Attributes = 0;

    if (Flags & KRB_GSS_DELEG)
        Attributes |= ISC_RET_DELEGATE;
    if (Flags & KRB_GSS_MUTUAL)
        Attributes |= ISC_RET_MUTUAL_AUTH;
    if (Flags & KRB_GSS_REPLAY)
        Attributes |= ISC_RET_REPLAY_DETECT;
    if (Flags & KRB_GSS_SEQUENCE)
        Attributes |= ISC_RET_SEQUENCE_DETECT;
    if (Flags & KRB_GSS_CONF)
        Attributes |= ISC_RET_CONFIDENTIALITY;
    if (Flags & KRB_GSS_INTEG)
        Attributes |= ISC_RET_INTEGRITY;
    if (Flags & KRB_GSS_DCE_STYLE)
        Attributes |= ISC_RET_USED_DCE_STYLE;
    if (Flags & KRB_GSS_IDENTIFY)
        Attributes |= ISC_RET_IDENTIFY;
    if (Flags & KRB_GSS_EXTENDED_ERROR)
        Attributes |= ISC_RET_EXTENDED_ERROR;
    return Attributes;
}


/* MD5 over the channel bindings in RFC 4121 order, zeros without any */
static
NTSTATUS
KrbHashBindings(
    _In_opt_ PSecBufferDesc Input,
    _Out_writes_bytes_(KRB_GSS_BINDINGS_SIZE) PUCHAR Hash,
    _Out_ PBOOLEAN Present)
{
    PSecBuffer Buffer = KrbFindBuffer(Input, SECBUFFER_CHANNEL_BINDINGS);
    const SEC_CHANNEL_BINDINGS *Bindings;
    const UCHAR *Base;
    ULONG Offsets[3];
    ULONG Lengths[3];
    ULONG Types[3];
    PUCHAR Blob;
    PUCHAR Cursor;
    ULONG Total = 0;
    ULONG Index;
    NTSTATUS Status;

    RtlZeroMemory(Hash, KRB_GSS_BINDINGS_SIZE);
    *Present = FALSE;

    if (Buffer == NULL || Buffer->pvBuffer == NULL || Buffer->cbBuffer < sizeof(*Bindings))
        return STATUS_SUCCESS;

    Base = Buffer->pvBuffer;
    Bindings = Buffer->pvBuffer;
    Types[0] = Bindings->dwInitiatorAddrType;
    Lengths[0] = Bindings->cbInitiatorLength;
    Offsets[0] = Bindings->dwInitiatorOffset;
    Types[1] = Bindings->dwAcceptorAddrType;
    Lengths[1] = Bindings->cbAcceptorLength;
    Offsets[1] = Bindings->dwAcceptorOffset;
    Types[2] = 0;
    Lengths[2] = Bindings->cbApplicationDataLength;
    Offsets[2] = Bindings->dwApplicationDataOffset;

    for (Index = 0; Index < 3; Index++)
    {
        if (Lengths[Index] != 0 &&
            (Offsets[Index] > Buffer->cbBuffer || Lengths[Index] > Buffer->cbBuffer - Offsets[Index]))
        {
            return SEC_E_BAD_BINDINGS;
        }
        Total += 8 + Lengths[Index];
    }

    Blob = KrbAlloc(Total);
    if (Blob == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* Application data has no address type in front */
    Cursor = Blob;
    for (Index = 0; Index < 3; Index++)
    {
        if (Index != 2)
        {
            *(PULONG)Cursor = Types[Index];
            Cursor += 4;
        }
        *(PULONG)Cursor = Lengths[Index];
        Cursor += 4;
        if (Lengths[Index] != 0)
        {
            RtlCopyMemory(Cursor, Base + Offsets[Index], Lengths[Index]);
            Cursor += Lengths[Index];
        }
    }

    Status = KrbMd5(Blob, (ULONG)(Cursor - Blob), NULL, 0, Hash);
    KrbFree(Blob);
    *Present = NT_SUCCESS(Status);
    return Status;
}


static
BOOLEAN
KrbSameName(
    _In_ const KRB_NAME *A,
    _In_ const KRB_NAME *B)
{
    ULONG Index;

    if (A->Count != B->Count)
        return FALSE;

    for (Index = 0; Index < A->Count; Index++)
    {
        if (A->Part[Index].Length != B->Part[Index].Length ||
            _strnicmp((PCSTR)A->Part[Index].Data, (PCSTR)B->Part[Index].Data, A->Part[Index].Length) != 0)
        {
            return FALSE;
        }
    }

    return TRUE;
}


static
VOID
KrbContextGss(
    _In_ PKRB_CONTEXT Context,
    _Out_ PKRB_GSS_STATE State)
{
    RtlZeroMemory(State, sizeof(*State));

    if (Context->HasAcceptorSubkey)
        State->Key = Context->AcceptorSubkey;
    else if (Context->HasInitiatorSubkey)
        State->Key = Context->InitiatorSubkey;
    else
        State->Key = Context->TicketKey;

    State->Flags = Context->Flags;
    if (Context->HasAcceptorSubkey)
        State->Flags |= KRB_CTX_ACCEPTOR_SUBKEY;
    State->Attributes = Context->Attributes;
    State->SendSeq = Context->SendSeq;
    State->RecvSeq = Context->RecvSeq;
}


static
ULONG
KrbNewSequence(VOID)
{
    ULONG Seq = 0;

    KrbRandomBytes(&Seq, sizeof(Seq));
    return Seq & 0x3FFFFFFF;
}


static
VOID
KrbFreeContext(
    _In_ PKRB_CONTEXT Context)
{
    if (Context->Token != NULL)
        NtClose(Context->Token);
    if (Context->Ticket != NULL)
        KrbReleaseTicket(Context->Ticket);
    if (Context->Session != NULL)
        KrbReleaseSession(Context->Session);

    KrbFreeString(&Context->TargetName);
    KrbFreeString(&Context->ClientName);
    KrbFreeString(&Context->ClientRealm);
    RtlSecureZeroMemory(Context, sizeof(*Context));
    KrbFree(Context);
}


/* Serializes a finished context for the user mode half */
static
NTSTATUS
KrbMapContext(
    _Inout_ PKRB_CONTEXT Context,
    _Out_ PBOOLEAN MappedContext,
    _Out_ PSecBuffer ContextData)
{
    PKRB_PACKED_CONTEXT Packed;
    KRB_GSS_STATE State;
    HANDLE ClientToken = NULL;
    PUCHAR Strings;
    ULONG Size;
    NTSTATUS Status;

    Size = sizeof(*Packed) + Context->ClientName.Length + Context->ClientRealm.Length +
           Context->TargetName.Length;
    Packed = KrbLsa->AllocateLsaHeap(Size);
    if (Packed == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Packed, Size);

    if (Context->Token != NULL)
    {
        Status = KrbLsa->DuplicateTokenHandle(Context->Token, &ClientToken);
        if (!NT_SUCCESS(Status))
        {
            KrbLsa->FreeLsaHeap(Packed);
            return Status;
        }
    }

    KrbContextGss(Context, &State);

    Packed->Size = Size;
    Packed->Flags = State.Flags;
    Packed->Attributes = Context->Attributes;
    Packed->KeyType = State.Key.EType;
    Packed->KeyLength = State.Key.Length;
    RtlCopyMemory(Packed->Key, State.Key.Value, State.Key.Length);
    Packed->SendSeq = Context->SendSeq;
    Packed->RecvSeq = Context->RecvSeq;
    Packed->Token = (ULONG64)(ULONG_PTR)ClientToken;
    Packed->StartTime = Context->StartTime;
    Packed->EndTime = Context->EndTime;
    Packed->LogonId = Context->LogonId;
    Packed->ClientNameLength = Context->ClientName.Length;
    Packed->ClientRealmLength = Context->ClientRealm.Length;
    Packed->TargetNameLength = Context->TargetName.Length;

    Strings = (PUCHAR)(Packed + 1);
    if (Context->ClientName.Length != 0)
        RtlCopyMemory(Strings, Context->ClientName.Buffer, Context->ClientName.Length);
    Strings += Context->ClientName.Length;
    if (Context->ClientRealm.Length != 0)
        RtlCopyMemory(Strings, Context->ClientRealm.Buffer, Context->ClientRealm.Length);
    Strings += Context->ClientRealm.Length;
    if (Context->TargetName.Length != 0)
        RtlCopyMemory(Strings, Context->TargetName.Buffer, Context->TargetName.Length);

    /* The client process owns its copy of the token now */
    if (Context->Token != NULL)
    {
        NtClose(Context->Token);
        Context->Token = NULL;
    }

    ContextData->BufferType = SECBUFFER_TOKEN;
    ContextData->cbBuffer = Size;
    ContextData->pvBuffer = Packed;
    *MappedContext = TRUE;
    Context->State = KrbStateDone;
    RtlSecureZeroMemory(&State, sizeof(State));
    return STATUS_SUCCESS;
}


/* SPNEGO mechListMIC, a GSS MIC over the DER mechTypes list */
static
NTSTATUS
KrbHandleMechListMic(
    _Inout_ PKRB_CONTEXT Context,
    _In_opt_ PSecBufferDesc Input,
    _Inout_opt_ PSecBufferDesc Output)
{
    PSecBuffer MechList = KrbFindBuffer(Input, SECBUFFER_MECHLIST);
    PSecBuffer PeerMic = KrbFindBuffer(Input, SECBUFFER_MECHLIST_SIGNATURE);
    PSecBuffer OwnMic = KrbFindBuffer(Output, SECBUFFER_MECHLIST_SIGNATURE);
    SecPkgContext_Sizes Sizes;
    KRB_GSS_STATE State;
    SecBuffer Parts[2];
    SecBufferDesc Desc;
    ULONG Qop;
    PVOID Signature;
    NTSTATUS Status = STATUS_SUCCESS;

    if (MechList == NULL || MechList->pvBuffer == NULL)
        return STATUS_SUCCESS;

    KrbContextGss(Context, &State);
    Desc.ulVersion = SECBUFFER_VERSION;
    Desc.cBuffers = 2;
    Desc.pBuffers = Parts;

    if (PeerMic != NULL && PeerMic->pvBuffer != NULL && PeerMic->cbBuffer != 0)
    {
        Parts[0].BufferType = SECBUFFER_DATA;
        Parts[0].cbBuffer = MechList->cbBuffer;
        Parts[0].pvBuffer = MechList->pvBuffer;
        Parts[1].BufferType = SECBUFFER_TOKEN;
        Parts[1].cbBuffer = PeerMic->cbBuffer;
        Parts[1].pvBuffer = PeerMic->pvBuffer;

        Status = KrbGssVerifySignature(&State, &Desc, &Qop);
        if (!NT_SUCCESS(Status))
            goto Quit;
        Context->MicVerified = TRUE;
    }

    if (OwnMic != NULL)
    {
        KrbGssSizes(&State, &Sizes);
        Signature = KrbLsa->AllocateLsaHeap(Sizes.cbMaxSignature);
        if (Signature == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Quit;
        }

        Parts[0].BufferType = SECBUFFER_DATA;
        Parts[0].cbBuffer = MechList->cbBuffer;
        Parts[0].pvBuffer = MechList->pvBuffer;
        Parts[1].BufferType = SECBUFFER_TOKEN;
        Parts[1].cbBuffer = Sizes.cbMaxSignature;
        Parts[1].pvBuffer = Signature;

        Status = KrbGssMakeSignature(&State, &Desc);
        if (!NT_SUCCESS(Status))
        {
            KrbLsa->FreeLsaHeap(Signature);
            goto Quit;
        }

        if (OwnMic->pvBuffer != NULL && OwnMic->cbBuffer >= Parts[1].cbBuffer)
        {
            RtlCopyMemory(OwnMic->pvBuffer, Signature, Parts[1].cbBuffer);
            KrbLsa->FreeLsaHeap(Signature);
        }
        else
        {
            OwnMic->pvBuffer = Signature;
        }
        OwnMic->cbBuffer = Parts[1].cbBuffer;
    }

    Context->SendSeq = State.SendSeq;
    Context->RecvSeq = State.RecvSeq;

Quit:
    RtlSecureZeroMemory(&State, sizeof(State));
    return Status;
}


/* Error token for the peer, GSS framed unless DCE style */
static
VOID
KrbReturnError(
    _In_ LONG Code,
    _In_ BOOLEAN Framed,
    _In_opt_ const KRB_TICKET *Ticket,
    _Inout_opt_ PSecBufferDesc Output)
{
    KRB_DATA Realm = {0, NULL};
    KRB_DATA Error = {0, NULL};
    KRB_DATA Wrapped = {0, NULL};
    KRB_NAME Empty;
    NTSTATUS Status;

    if (Code == 0 || KrbFindBuffer(Output, SECBUFFER_TOKEN) == NULL)
        return;

    RtlZeroMemory(&Empty, sizeof(Empty));
    if (Ticket != NULL)
        Realm = Ticket->Realm;

    Status = KrbEncodeError(Code, &Realm, Ticket ? &Ticket->Name : &Empty, &Error);
    if (NT_SUCCESS(Status) && Framed)
    {
        Status = KrbWrapGss(KRB_TOK_ERROR, &Error, &Wrapped);
        if (NT_SUCCESS(Status))
            KrbReturnToken(Output, Wrapped.Data, Wrapped.Length);
    }
    else if (NT_SUCCESS(Status))
    {
        KrbReturnToken(Output, Error.Data, Error.Length);
    }

    KrbFreeData(&Wrapped);
    KrbFreeData(&Error);
}


/* CREDENTIALS **************************************************************/

/* Reads one string of an auth identity from the caller */
static
NTSTATUS
KrbCaptureString(
    _In_opt_ PVOID ClientString,
    _In_ ULONG Chars,
    _In_ BOOLEAN Unicode,
    _Out_ PUNICODE_STRING Target)
{
    ULONG Bytes = Chars * (Unicode ? sizeof(WCHAR) : sizeof(CHAR));
    PUCHAR Raw;
    NTSTATUS Status = STATUS_SUCCESS;

    RtlZeroMemory(Target, sizeof(*Target));

    if (Chars > 0x7FFE / sizeof(WCHAR))
        return SEC_E_INVALID_TOKEN;
    if (Chars == 0 || ClientString == NULL)
        return KrbDupWide(Target, L"", 0);

    Raw = KrbAlloc(Bytes + sizeof(WCHAR));
    if (Raw == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = KrbLsa->CopyFromClientBuffer(NULL, Bytes, Raw, ClientString);
    if (NT_SUCCESS(Status))
    {
        if (Unicode)
        {
            Status = KrbDupWide(Target, (PCWSTR)Raw, Chars);
        }
        else
        {
            ANSI_STRING Ansi;
            UNICODE_STRING Wide;

            Ansi.Buffer = (PCHAR)Raw;
            Ansi.Length = (USHORT)Bytes;
            Ansi.MaximumLength = (USHORT)Bytes;
            Status = RtlAnsiStringToUnicodeString(&Wide, &Ansi, TRUE);
            if (NT_SUCCESS(Status))
            {
                Status = KrbDupString(Target, &Wide);
                RtlFreeUnicodeString(&Wide);
            }
        }
    }

    RtlSecureZeroMemory(Raw, Bytes);
    KrbFree(Raw);
    return Status;
}


static
NTSTATUS
KrbCaptureIdentity(
    _In_ PVOID ClientIdentity,
    _Out_ PUNICODE_STRING User,
    _Out_ PUNICODE_STRING Domain,
    _Out_ PUNICODE_STRING Password)
{
    SEC_WINNT_AUTH_IDENTITY_EXW Ex;
    SEC_WINNT_AUTH_IDENTITY_W Plain;
    BOOLEAN Unicode;
    NTSTATUS Status;

    RtlZeroMemory(User, sizeof(*User));
    RtlZeroMemory(Domain, sizeof(*Domain));
    RtlZeroMemory(Password, sizeof(*Password));

    Status = KrbLsa->CopyFromClientBuffer(NULL, sizeof(Ex), &Ex, ClientIdentity);
    if (!NT_SUCCESS(Status))
    {
        RtlZeroMemory(&Ex, sizeof(Ex));
        Status = KrbLsa->CopyFromClientBuffer(NULL, sizeof(Plain), &Plain, ClientIdentity);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    else if (Ex.Version == SEC_WINNT_AUTH_IDENTITY_VERSION)
    {
        if (Ex.Length < sizeof(Ex))
            return SEC_E_INVALID_TOKEN;

        Plain.User = Ex.User;
        Plain.UserLength = Ex.UserLength;
        Plain.Domain = Ex.Domain;
        Plain.DomainLength = Ex.DomainLength;
        Plain.Password = Ex.Password;
        Plain.PasswordLength = Ex.PasswordLength;
        Plain.Flags = Ex.Flags;
    }
    else
    {
        RtlCopyMemory(&Plain, &Ex, sizeof(Plain));
    }

    if (Plain.Flags & SEC_WINNT_AUTH_IDENTITY_UNICODE)
        Unicode = TRUE;
    else if (Plain.Flags & SEC_WINNT_AUTH_IDENTITY_ANSI)
        Unicode = FALSE;
    else
        return SEC_E_UNKNOWN_CREDENTIALS;

    Status = KrbCaptureString(Plain.User, Plain.UserLength, Unicode, User);
    if (NT_SUCCESS(Status))
        Status = KrbCaptureString(Plain.Domain, Plain.DomainLength, Unicode, Domain);
    if (NT_SUCCESS(Status))
        Status = KrbCaptureString(Plain.Password, Plain.PasswordLength, Unicode, Password);

    if (!NT_SUCCESS(Status))
    {
        KrbFreeString(User);
        KrbFreeString(Domain);
        if (Password->Buffer != NULL)
            RtlSecureZeroMemory(Password->Buffer, Password->Length);
        KrbFreeString(Password);
    }

    return Status;
}


/* NetBIOS names of our own domain become the DNS realm */
static
NTSTATUS
KrbRealmForDomain(
    _In_ PCUNICODE_STRING Domain,
    _Out_ PUNICODE_STRING Realm)
{
    if (Domain->Length == 0 || RtlEqualUnicodeString(Domain, &KrbNetbiosDomain, TRUE))
        return KrbDupString(Realm, &KrbMachineRealm);

    return KrbDupString(Realm, Domain);
}


/* Explicit credentials live in a private session of their own */
static
NTSTATUS
KrbSessionFromIdentity(
    _In_ PLUID LogonId,
    _In_ PVOID ClientIdentity,
    _Out_ PKRB_LOGON_SESSION *Session)
{
    UNICODE_STRING User;
    UNICODE_STRING Domain;
    UNICODE_STRING Password;
    UNICODE_STRING Realm = {0};
    UNICODE_STRING Name;
    ULONG Index;
    NTSTATUS Status;

    *Session = NULL;

    Status = KrbCaptureIdentity(ClientIdentity, &User, &Domain, &Password);
    if (!NT_SUCCESS(Status))
        return Status;

    /* An empty identity means the caller's own logon */
    if (User.Length == 0 && Domain.Length == 0 && Password.Length == 0)
    {
        Status = STATUS_NO_SUCH_LOGON_SESSION;
        goto Quit;
    }

    Name = User;
    for (Index = 0; Index < User.Length / sizeof(WCHAR); Index++)
    {
        if (User.Buffer[Index] == L'@' && Domain.Length == 0)
        {
            UNICODE_STRING Suffix;

            Name.Length = (USHORT)(Index * sizeof(WCHAR));
            Suffix.Buffer = User.Buffer + Index + 1;
            Suffix.Length = User.Length - (USHORT)((Index + 1) * sizeof(WCHAR));
            Suffix.MaximumLength = Suffix.Length;
            Status = KrbDupString(&Realm, &Suffix);
            break;
        }
    }

    if (NT_SUCCESS(Status) && Realm.Buffer == NULL)
        Status = KrbRealmForDomain(&Domain, &Realm);
    if (NT_SUCCESS(Status) && Realm.Length == 0)
        Status = SEC_E_NO_AUTHENTICATING_AUTHORITY;

    if (NT_SUCCESS(Status))
        Status = KrbCreateSession(LogonId, &Name, &Realm, &Password, KRB_SESSION_PRIVATE, Session);

Quit:
    KrbFreeString(&User);
    KrbFreeString(&Domain);
    KrbFreeString(&Realm);
    if (Password.Buffer != NULL)
        RtlSecureZeroMemory(Password.Buffer, Password.Length);
    KrbFreeString(&Password);
    return Status;
}


NTSTATUS
NTAPI
KrbSpAcceptCredentials(
    _In_ SECURITY_LOGON_TYPE LogonType,
    _In_ PUNICODE_STRING AccountName,
    _In_ PSECPKG_PRIMARY_CRED PrimaryCredentials,
    _In_ PSECPKG_SUPPLEMENTAL_CRED SupplementalCredentials)
{
    PKRB_LOGON_SESSION Session;
    UNICODE_STRING Realm;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(AccountName);
    UNREFERENCED_PARAMETER(SupplementalCredentials);

    if (LogonType == Network || PrimaryCredentials == NULL ||
        !(PrimaryCredentials->Flags & PRIMARY_CRED_CLEAR_PASSWORD) ||
        PrimaryCredentials->Password.Length == 0 || KrbMachineRealm.Length == 0)
    {
        return STATUS_SUCCESS;
    }

    /* Only accounts of our domain can get tickets with this password */
    if (!RtlEqualUnicodeString(&PrimaryCredentials->DomainName, &KrbNetbiosDomain, TRUE) &&
        !RtlEqualUnicodeString(&PrimaryCredentials->DomainName, &KrbDnsDomain, TRUE))
    {
        return STATUS_SUCCESS;
    }

    Session = KrbReferenceSession(&PrimaryCredentials->LogonId);
    if (Session != NULL)
    {
        KrbReleaseSession(Session);
        return STATUS_SUCCESS;
    }

    Status = KrbDupString(&Realm, &KrbMachineRealm);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = KrbCreateSession(&PrimaryCredentials->LogonId,
                              &PrimaryCredentials->DownlevelName,
                              &Realm,
                              &PrimaryCredentials->Password,
                              0,
                              &Session);
    KrbFreeString(&Realm);
    if (NT_SUCCESS(Status))
        KrbReleaseSession(Session);
    return STATUS_SUCCESS;
}


NTSTATUS
NTAPI
KrbSpAcquireCredentialsHandle(
    _In_opt_ PUNICODE_STRING PrincipalName,
    _In_ ULONG CredentialUseFlags,
    _In_opt_ PLUID LogonId,
    _In_opt_ PVOID AuthorizationData,
    _In_opt_ PVOID GetKeyFunction,
    _In_opt_ PVOID GetKeyArgument,
    _Out_ PLSA_SEC_HANDLE CredentialHandle,
    _Out_ PTimeStamp ExpirationTime)
{
    SECPKG_CLIENT_INFO ClientInfo;
    PKRB_CREDENTIAL Credential;
    PKRB_LOGON_SESSION Session = NULL;
    PKRB_TICKET_ENTRY Tgt;
    LARGE_INTEGER Expiry;
    LUID Luid;
    ULONG Use = CredentialUseFlags & ~SECPKG_CRED_AUTOLOGON_RESTRICTED;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(PrincipalName);
    UNREFERENCED_PARAMETER(GetKeyFunction);
    UNREFERENCED_PARAMETER(GetKeyArgument);

    TRACE("SpAcquireCredentialsHandle(0x%lx %p %p)\n", CredentialUseFlags, LogonId, AuthorizationData);

    *CredentialHandle = 0;

    if (Use == 0 || (Use & ~(SECPKG_CRED_INBOUND | SECPKG_CRED_OUTBOUND)))
        return STATUS_INVALID_PARAMETER;

    Status = KrbLsa->GetClientInfo(&ClientInfo);
    if (!NT_SUCCESS(Status))
        return Status;

    Luid = ClientInfo.LogonId;
    if (LogonId != NULL && (LogonId->LowPart != 0 || LogonId->HighPart != 0))
    {
        if (!RtlEqualLuid(LogonId, &ClientInfo.LogonId) && !ClientInfo.HasTcbPrivilege)
            return STATUS_PRIVILEGE_NOT_HELD;
        Luid = *LogonId;
    }

    if (AuthorizationData != NULL)
    {
        Status = KrbSessionFromIdentity(&Luid, AuthorizationData, &Session);
        if (!NT_SUCCESS(Status) && Status != STATUS_NO_SUCH_LOGON_SESSION)
            return Status;
    }

    if (Session == NULL)
        Session = KrbReferenceSession(&Luid);
    if (Session == NULL)
    {
        TRACE("No Kerberos logon session for %lx:%lx\n", Luid.HighPart, Luid.LowPart);
        return SEC_E_NO_CREDENTIALS;
    }

    Credential = KrbAlloc(sizeof(*Credential));
    if (Credential == NULL)
    {
        KrbReleaseSession(Session);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Credential->Use = Use;
    Credential->LogonId = Luid;
    Credential->Session = Session;
    Credential->ProcessId = ClientInfo.ProcessID;

    Expiry.QuadPart = KRB_NEVER_EXPIRES;
    Tgt = KrbFindTicket(Session, NULL, NULL, KRB_CACHE_PRIMARY_TGT);
    if (Tgt != NULL)
    {
        Expiry = Tgt->EndTime;
        KrbReleaseTicket(Tgt);
    }
    KrbToLocalTime(&Expiry, ExpirationTime);

    *CredentialHandle = (LSA_SEC_HANDLE)Credential;
    return STATUS_SUCCESS;
}


NTSTATUS
NTAPI
KrbSpQueryCredentialsAttributes(
    _In_ LSA_SEC_HANDLE CredentialHandle,
    _In_ ULONG CredentialAttribute,
    _Inout_ PVOID Buffer)
{
    PKRB_CREDENTIAL Credential = (PKRB_CREDENTIAL)CredentialHandle;
    PKRB_LOGON_SESSION Session;
    PVOID ClientName = NULL;
    PWSTR Name;
    ULONG Size;
    NTSTATUS Status;

    if (Credential == NULL || Credential->Session == NULL)
        return SEC_E_NO_CREDENTIALS;

    if (CredentialAttribute != SECPKG_CRED_ATTR_NAMES)
        return STATUS_INVALID_PARAMETER;

    /* user@REALM in the caller's memory */
    Session = Credential->Session;
    RtlEnterCriticalSection(&KrbLock);
    Size = Session->UserName.Length + Session->Realm.Length + 2 * sizeof(WCHAR);
    Name = KrbAlloc(Size);
    if (Name != NULL)
    {
        RtlCopyMemory(Name, Session->UserName.Buffer, Session->UserName.Length);
        Size = Session->UserName.Length;
        if (Session->Realm.Length != 0)
        {
            Name[Size / sizeof(WCHAR)] = L'@';
            Size += sizeof(WCHAR);
            RtlCopyMemory((PUCHAR)Name + Size, Session->Realm.Buffer, Session->Realm.Length);
            Size += Session->Realm.Length;
        }
        Name[Size / sizeof(WCHAR)] = UNICODE_NULL;
        Size += sizeof(WCHAR);
    }
    RtlLeaveCriticalSection(&KrbLock);

    if (Name == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = KrbLsa->AllocateClientBuffer(NULL, Size, &ClientName);
    if (NT_SUCCESS(Status))
        Status = KrbLsa->CopyToClientBuffer(NULL, Size, ClientName, Name);
    if (NT_SUCCESS(Status))
        ((PSecPkgCredentials_NamesW)Buffer)->sUserName = ClientName;
    else if (ClientName != NULL)
        KrbLsa->FreeClientBuffer(NULL, ClientName);

    KrbFree(Name);
    return Status;
}


NTSTATUS
NTAPI
KrbSpFreeCredentialsHandle(
    _In_ LSA_SEC_HANDLE CredentialHandle)
{
    PKRB_CREDENTIAL Credential = (PKRB_CREDENTIAL)CredentialHandle;

    if (Credential == NULL)
        return SEC_E_INVALID_HANDLE;

    if (Credential->Session != NULL)
        KrbReleaseSession(Credential->Session);

    RtlSecureZeroMemory(Credential, sizeof(*Credential));
    KrbFree(Credential);
    return STATUS_SUCCESS;
}


/* CLIENT *******************************************************************/

/* Forwarded TGT as a KRB_CRED sealed with the service ticket key */
static
NTSTATUS
KrbBuildDelegation(
    _In_ PKRB_CONTEXT Context,
    _Out_ PKRB_DATA Cred)
{
    PKRB_TICKET_ENTRY Forwarded = NULL;
    NTSTATUS Status;

    RtlZeroMemory(Cred, sizeof(*Cred));

    Status = KrbGetForwardedTgt(Context->Session, &Context->Ticket->ClientRealm, &Forwarded);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = KrbTicketToKrbCred(Forwarded, &Context->Ticket->SessionKey, Cred);
    KrbReleaseTicket(Forwarded);
    return Status;
}


static
NTSTATUS
KrbBuildApRequest(
    _Inout_ PKRB_CONTEXT Context,
    _In_opt_ PSecBufferDesc Input,
    _Out_ PKRB_DATA Token)
{
    PKRB_TICKET_ENTRY Ticket = Context->Ticket;
    KRB_AUTHENTICATOR Auth;
    KRB_ENC_DATA EncAuth;
    KRB_DATA Deleg = {0, NULL};
    KRB_DATA Plain = {0, NULL};
    KRB_DATA ApReq = {0, NULL};
    KRB_DATA ClientRealm = {0, NULL};
    KRB_DATA TicketBytes;
    BOOLEAN HasBindings;
    PUCHAR Gss = NULL;
    ULONG GssLength;
    ULONG ApOptions = 0;
    NTSTATUS Status;

    RtlZeroMemory(Token, sizeof(*Token));
    RtlZeroMemory(&Auth, sizeof(Auth));
    RtlZeroMemory(&EncAuth, sizeof(EncAuth));

    Context->GssFlags = KrbRequirementsToGss(Context->Requirements);

    /* Delegation only to targets the KDC marks as trusted */
    if ((Context->Requirements & ISC_REQ_DELEGATE) && (Ticket->TicketFlags & KRB_TKT_OK_AS_DELEGATE))
    {
        Status = KrbBuildDelegation(Context, &Deleg);
        if (NT_SUCCESS(Status))
            Context->GssFlags |= KRB_GSS_DELEG;
        else
            TRACE("No forwarded TGT (0x%08lx), delegation dropped\n", Status);
    }

    GssLength = KRB_GSS_CHECKSUM_SIZE + (Deleg.Length ? 4 + Deleg.Length : 0);
    Gss = KrbAlloc(GssLength);
    if (Gss == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quit;
    }

    *(PULONG)Gss = KRB_GSS_BINDINGS_SIZE;
    Status = KrbHashBindings(Input, Gss + 4, &HasBindings);
    if (!NT_SUCCESS(Status))
        goto Quit;
    *(PULONG)(Gss + 20) = Context->GssFlags;
    if (Deleg.Length != 0)
    {
        *(PUSHORT)(Gss + 24) = 1;
        *(PUSHORT)(Gss + 26) = (USHORT)Deleg.Length;
        RtlCopyMemory(Gss + 28, Deleg.Data, Deleg.Length);
    }

    /* A fresh subkey of the session key type protects the messages */
    Status = KrbRandomKey(Ticket->SessionKey.EType, &Context->InitiatorSubkey);
    if (!NT_SUCCESS(Status))
        goto Quit;
    Context->HasInitiatorSubkey = TRUE;
    Context->SendSeq = KrbNewSequence();

    Status = KrbUnicodeToUtf8(&Ticket->ClientRealm, &ClientRealm);
    if (NT_SUCCESS(Status))
        Status = KrbSplitName(&Ticket->ClientName, Ticket->ClientNameType, &Auth.CName);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Auth.CRealm = ClientRealm;
    Auth.HasChecksum = TRUE;
    Auth.ChecksumType = KRB_CKSUM_GSSAPI;
    Auth.Checksum.Data = Gss;
    Auth.Checksum.Length = GssLength;
    KrbSkewedTime(&Auth.CTime, &Auth.CUsec);
    Auth.HasSubkey = TRUE;
    Auth.Subkey = Context->InitiatorSubkey;
    Auth.HasSeq = TRUE;
    Auth.Seq = Context->SendSeq;
    Context->CTime = Auth.CTime;
    Context->CUsec = Auth.CUsec;

    Status = KrbEncodeAuthenticator(&Auth, &Plain);
    if (NT_SUCCESS(Status))
    {
        EncAuth.EType = Ticket->SessionKey.EType;
        Status = KrbEncrypt(&Ticket->SessionKey, KRB_USAGE_AP_REQ_AUTH, Plain.Data, Plain.Length, &EncAuth.Cipher);
    }
    if (!NT_SUCCESS(Status))
        goto Quit;

    if (Context->Requirements & (ISC_REQ_MUTUAL_AUTH | ISC_REQ_USE_DCE_STYLE))
        ApOptions |= KRB_AP_MUTUAL_REQUIRED;
    if (Context->Requirements & ISC_REQ_USE_SESSION_KEY)
        ApOptions |= KRB_AP_USE_SESSION_KEY;

    TicketBytes.Data = Ticket->Ticket;
    TicketBytes.Length = Ticket->TicketLength;
    Status = KrbEncodeApReq(ApOptions, &TicketBytes, &EncAuth, &ApReq);
    if (!NT_SUCCESS(Status))
        goto Quit;

    if (Context->Flags & KRB_CTX_DCE)
    {
        *Token = ApReq;
        RtlZeroMemory(&ApReq, sizeof(ApReq));
    }
    else
    {
        Status = KrbWrapGss(KRB_TOK_AP_REQ, &ApReq, Token);
    }

Quit:
    KrbFreeData(&ApReq);
    KrbFreeData(&EncAuth.Cipher);
    KrbFreeData(&Plain);
    KrbFreeData(&ClientRealm);
    KrbFreeData(&Deleg);
    KrbFreeName(&Auth.CName);
    if (Gss != NULL)
    {
        RtlSecureZeroMemory(Gss, GssLength);
        KrbFree(Gss);
    }
    return Status;
}


/* Splits a peer token into its message, unframing GSS when needed */
static
NTSTATUS
KrbPeelToken(
    _In_ const SecBuffer *Token,
    _Out_ PKRB_DATA Body,
    _Out_ PBOOLEAN Framed)
{
    KRB_DATA Whole;
    USHORT Id;
    NTSTATUS Status;

    *Framed = FALSE;
    if (Token == NULL || Token->pvBuffer == NULL || Token->cbBuffer == 0)
        return SEC_E_INVALID_TOKEN;

    Whole.Data = Token->pvBuffer;
    Whole.Length = Token->cbBuffer;

    if (Whole.Data[0] != DER_APPLICATION(0))
    {
        *Body = Whole;
        return STATUS_SUCCESS;
    }

    Status = KrbUnwrapGss(&Whole, &Id, Body);
    if (!NT_SUCCESS(Status))
        return SEC_E_INVALID_TOKEN;

    *Framed = TRUE;
    return STATUS_SUCCESS;
}


/* The acceptor said no, learn what can be learned and report it */
static
NTSTATUS
KrbHandleApError(
    _Inout_ PKRB_CONTEXT Context,
    _In_ const KRB_DATA *Body)
{
    KRB_ERROR Error;
    LARGE_INTEGER Now;
    NTSTATUS Status;

    Status = KrbDecodeError(Body, &Error);
    if (!NT_SUCCESS(Status))
        return SEC_E_INVALID_TOKEN;

    WARN("Acceptor returned KRB error %ld\n", Error.Code);

    switch (Error.Code)
    {
        case KRB_AP_ERR_MODIFIED:
            /* The cached ticket no longer matches the service key */
            KrbPurgeTickets(Context->Session, &Context->Ticket->ServerName, &Context->Ticket->ServerRealm);
            return SEC_E_WRONG_PRINCIPAL;

        case KRB_AP_ERR_TKT_NYV:
            KrbPurgeTickets(Context->Session, &Context->Ticket->ServerName, &Context->Ticket->ServerRealm);
            return STATUS_TIME_DIFFERENCE_AT_DC;

        case KRB_AP_ERR_SKEW_CODE:
            KrbGetTime(&Now, NULL);
            if (Error.STime.QuadPart != 0)
                KrbClockOffset = Error.STime.QuadPart - Now.QuadPart;
            return STATUS_TIME_DIFFERENCE_AT_DC;
    }

    Status = KrbMapKdcError(Error.Code);
    return NT_SUCCESS(Status) ? STATUS_INTERNAL_ERROR : Status;
}


static
NTSTATUS
KrbVerifyApReply(
    _Inout_ PKRB_CONTEXT Context,
    _In_ const KRB_DATA *Body,
    _Out_opt_ PKRB_AP_REP_PART Reply)
{
    KRB_ENC_DATA EncPart;
    KRB_AP_REP_PART Part;
    KRB_DATA Plain = {0, NULL};
    NTSTATUS Status;

    Status = KrbDecodeApRep(Body, &EncPart);
    if (!NT_SUCCESS(Status))
        return SEC_E_INVALID_TOKEN;

    Status = KrbDecrypt(&Context->TicketKey, KRB_USAGE_AP_REP, EncPart.Cipher.Data, EncPart.Cipher.Length, &Plain);
    if (!NT_SUCCESS(Status))
        return SEC_E_INVALID_TOKEN;

    Status = KrbDecodeApRepPart(&Plain, &Part);
    if (NT_SUCCESS(Status) &&
        (Part.CTime.QuadPart != Context->CTime.QuadPart || Part.CUsec != Context->CUsec))
    {
        WARN("AP-REP does not echo our authenticator time\n");
        Status = STATUS_INVALID_NETWORK_RESPONSE;
    }

    if (NT_SUCCESS(Status))
    {
        if (Part.HasSubkey && !(Context->Flags & KRB_CTX_SERVER))
        {
            Context->AcceptorSubkey = Part.Subkey;
            Context->HasAcceptorSubkey = TRUE;
        }
        if (Part.HasSeq)
            Context->RecvSeq = Part.Seq;
        if (Reply != NULL)
            *Reply = Part;
    }

    RtlSecureZeroMemory(&Part, sizeof(Part));
    KrbFreeData(&Plain);
    return Status;
}


/* The DCE third leg, an AP-REP that echoes the acceptor's */
static
NTSTATUS
KrbBuildDceReply(
    _In_ PKRB_CONTEXT Context,
    _In_ const KRB_AP_REP_PART *Peer,
    _Out_ PKRB_DATA Token)
{
    KRB_AP_REP_PART Part;
    KRB_ENC_DATA EncPart;
    KRB_DATA Plain = {0, NULL};
    NTSTATUS Status;

    RtlZeroMemory(&Part, sizeof(Part));
    RtlZeroMemory(&EncPart, sizeof(EncPart));

    Part.CTime = Peer->CTime;
    Part.CUsec = Peer->CUsec;
    Part.HasSeq = TRUE;
    Part.Seq = Context->SendSeq;

    Status = KrbEncodeApRepPart(&Part, &Plain);
    if (NT_SUCCESS(Status))
    {
        EncPart.EType = Context->TicketKey.EType;
        Status = KrbEncrypt(&Context->TicketKey, KRB_USAGE_AP_REP, Plain.Data, Plain.Length, &EncPart.Cipher);
    }
    if (NT_SUCCESS(Status))
        Status = KrbEncodeApRep(&EncPart, Token);

    KrbFreeData(&EncPart.Cipher);
    KrbFreeData(&Plain);
    return Status;
}


static
NTSTATUS
KrbClientStart(
    _In_ PKRB_CREDENTIAL Credential,
    _In_ PUNICODE_STRING TargetName,
    _In_ ULONG Requirements,
    _In_opt_ PSecBufferDesc Input,
    _Inout_opt_ PSecBufferDesc Output,
    _Out_ PKRB_CONTEXT *NewContext)
{
    PKRB_CONTEXT Context;
    KRB_DATA Token = {0, NULL};
    NTSTATUS Status;

    *NewContext = NULL;

    if (Credential->Session == NULL || !(Credential->Use & SECPKG_CRED_OUTBOUND))
        return SEC_E_NO_CREDENTIALS;
    if (TargetName == NULL || TargetName->Length == 0)
        return SEC_E_TARGET_UNKNOWN;

    Context = KrbAlloc(sizeof(*Context));
    if (Context == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Context->Requirements = Requirements;
    Context->Session = Credential->Session;
    InterlockedIncrement(&Context->Session->RefCount);
    if (Requirements & ISC_REQ_USE_DCE_STYLE)
        Context->Flags |= KRB_CTX_DCE;

    Status = KrbDupString(&Context->TargetName, TargetName);
    if (NT_SUCCESS(Status))
        Status = KrbGetServiceTicket(Context->Session, TargetName, 0, &Context->Ticket);
    if (!NT_SUCCESS(Status))
    {
        TRACE("No ticket for %wZ (0x%08lx)\n", TargetName, Status);
        goto Fail;
    }

    Context->TicketKey = Context->Ticket->SessionKey;
    Context->StartTime = Context->Ticket->StartTime;
    Context->EndTime = Context->Ticket->EndTime;
    Context->AuthTime = Context->Ticket->AuthTime;

    Status = KrbDupString(&Context->ClientName, &Context->Ticket->ClientName);
    if (NT_SUCCESS(Status))
        Status = KrbDupString(&Context->ClientRealm, &Context->Ticket->ClientRealm);
    if (NT_SUCCESS(Status))
        Status = KrbBuildApRequest(Context, Input, &Token);
    if (NT_SUCCESS(Status))
        Status = KrbReturnToken(Output, Token.Data, Token.Length);
    KrbFreeData(&Token);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Context->Attributes = KrbGssToAttributes(Context->GssFlags) |
                          (Requirements & (ISC_REQ_CONNECTION | ISC_REQ_USE_SESSION_KEY));
    Context->State = KrbStateApReqSent;
    *NewContext = Context;
    return STATUS_SUCCESS;

Fail:
    KrbFreeContext(Context);
    return Status;
}


NTSTATUS
NTAPI
KrbSpInitLsaModeContext(
    _In_opt_ LSA_SEC_HANDLE CredentialHandle,
    _In_opt_ LSA_SEC_HANDLE ContextHandle,
    _In_opt_ PUNICODE_STRING TargetName,
    _In_ ULONG ContextRequirements,
    _In_ ULONG TargetDataRep,
    _In_opt_ PSecBufferDesc InputBuffers,
    _Out_ PLSA_SEC_HANDLE NewContextHandle,
    _Inout_opt_ PSecBufferDesc OutputBuffers,
    _Out_ PULONG ContextAttributes,
    _Out_ PTimeStamp ExpirationTime,
    _Out_ PBOOLEAN MappedContext,
    _Out_ PSecBuffer ContextData)
{
    PKRB_CONTEXT Context = (PKRB_CONTEXT)ContextHandle;
    PKRB_CREDENTIAL Credential = (PKRB_CREDENTIAL)CredentialHandle;
    KRB_AP_REP_PART Reply;
    KRB_DATA Body;
    KRB_DATA Third = {0, NULL};
    BOOLEAN Framed;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(TargetDataRep);

    TRACE("SpInitLsaModeContext(0x%Ix 0x%Ix %wZ 0x%lx)\n",
          CredentialHandle, ContextHandle, TargetName, ContextRequirements);

    *NewContextHandle = 0;
    *MappedContext = FALSE;
    *ContextAttributes = 0;

    if (Context == NULL)
    {
        if (Credential == NULL)
            return SEC_E_INVALID_HANDLE;

        Status = KrbClientStart(Credential, TargetName, ContextRequirements, InputBuffers, OutputBuffers, &Context);
        if (!NT_SUCCESS(Status))
            return KrbMapSecStatus(Status);

        *NewContextHandle = (LSA_SEC_HANDLE)Context;
        *ContextAttributes = Context->Attributes;
        KrbToLocalTime(&Context->EndTime, ExpirationTime);

        if (Context->Requirements & (ISC_REQ_MUTUAL_AUTH | ISC_REQ_USE_DCE_STYLE))
            return SEC_I_CONTINUE_NEEDED;

        /* Without mutual auth both sides count from the initiator number */
        Context->RecvSeq = Context->SendSeq;
        Status = KrbMapContext(Context, MappedContext, ContextData);
        return NT_SUCCESS(Status) ? SEC_E_OK : Status;
    }

    *NewContextHandle = ContextHandle;
    KrbToLocalTime(&Context->EndTime, ExpirationTime);

    if (Context->State == KrbStateMicPending || Context->State == KrbStateDone)
    {
        Status = KrbHandleMechListMic(Context, InputBuffers, OutputBuffers);
        if (NT_SUCCESS(Status))
            Status = KrbMapContext(Context, MappedContext, ContextData);
        *ContextAttributes = Context->Attributes;
        return NT_SUCCESS(Status) ? SEC_E_OK : Status;
    }

    if (Context->State != KrbStateApReqSent)
        return SEC_E_INVALID_HANDLE;

    Status = KrbPeelToken(KrbFindBuffer(InputBuffers, SECBUFFER_TOKEN), &Body, &Framed);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Body.Data[0] == DER_APPLICATION(KRB_MSG_ERROR))
        return KrbMapSecStatus(KrbHandleApError(Context, &Body));

    Status = KrbVerifyApReply(Context, &Body, &Reply);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Context->Flags & KRB_CTX_DCE)
    {
        Status = KrbBuildDceReply(Context, &Reply, &Third);
        if (NT_SUCCESS(Status))
            Status = KrbReturnToken(OutputBuffers, Third.Data, Third.Length);
        KrbFreeData(&Third);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    Context->Attributes |= ISC_RET_MUTUAL_AUTH;
    Status = KrbHandleMechListMic(Context, InputBuffers, OutputBuffers);
    if (NT_SUCCESS(Status))
        Status = KrbMapContext(Context, MappedContext, ContextData);

    *ContextAttributes = Context->Attributes;
    return NT_SUCCESS(Status) ? SEC_E_OK : Status;
}


/* SERVER *******************************************************************/

/* Pulls a forwarded TGT out of the authenticator checksum */
static
VOID
KrbAcceptDelegation(
    _In_ PKRB_CONTEXT Context,
    _In_ PKRB_LOGON_SESSION NetSession,
    _In_ const KRB_DATA *Cred,
    _In_ const KRB_ENC_TICKET *Part)
{
    PKRB_TICKET_ENTRY Entry;
    NTSTATUS Status;

    Status = KrbTicketFromKrbCred(Cred,
                                  &Part->Key,
                                  Context->HasInitiatorSubkey ? &Context->InitiatorSubkey : NULL,
                                  &Entry);
    if (!NT_SUCCESS(Status))
    {
        WARN("Cannot open the delegated credentials (0x%08lx)\n", Status);
        return;
    }

    Entry->CacheFlags = KRB_CACHE_TGT | KRB_CACHE_PRIMARY_TGT;
    KrbCacheTicket(NetSession, Entry);
    KrbReleaseTicket(Entry);
    Context->Attributes |= ISC_RET_DELEGATE;
}


static
NTSTATUS
KrbBuildApReply(
    _Inout_ PKRB_CONTEXT Context,
    _In_ const KRB_AUTHENTICATOR *Auth,
    _Out_ PKRB_DATA Token)
{
    KRB_AP_REP_PART Part;
    KRB_ENC_DATA EncPart;
    KRB_DATA Plain = {0, NULL};
    KRB_DATA ApRep = {0, NULL};
    LONG EType;
    NTSTATUS Status;

    RtlZeroMemory(Token, sizeof(*Token));
    RtlZeroMemory(&Part, sizeof(Part));
    RtlZeroMemory(&EncPart, sizeof(EncPart));

    /* AES contexts always get a new acceptor subkey, RC4 echoes the client's */
    EType = Context->HasInitiatorSubkey ? Context->InitiatorSubkey.EType : Context->TicketKey.EType;
    if (EType != KERB_ETYPE_RC4_HMAC_NT || !Context->HasInitiatorSubkey)
        Status = KrbRandomKey(EType, &Context->AcceptorSubkey);
    else
    {
        Context->AcceptorSubkey = Context->InitiatorSubkey;
        Status = STATUS_SUCCESS;
    }
    if (!NT_SUCCESS(Status))
        return Status;
    Context->HasAcceptorSubkey = TRUE;

    Context->SendSeq = KrbNewSequence();

    Part.CTime = Auth->CTime;
    Part.CUsec = Auth->CUsec;
    Part.HasSubkey = TRUE;
    Part.Subkey = Context->AcceptorSubkey;
    Part.HasSeq = TRUE;
    Part.Seq = Context->SendSeq;

    Status = KrbEncodeApRepPart(&Part, &Plain);
    if (NT_SUCCESS(Status))
    {
        EncPart.EType = Context->TicketKey.EType;
        Status = KrbEncrypt(&Context->TicketKey, KRB_USAGE_AP_REP, Plain.Data, Plain.Length, &EncPart.Cipher);
    }
    if (NT_SUCCESS(Status))
        Status = KrbEncodeApRep(&EncPart, &ApRep);

    if (NT_SUCCESS(Status))
    {
        if (Context->Flags & KRB_CTX_DCE)
        {
            *Token = ApRep;
            RtlZeroMemory(&ApRep, sizeof(ApRep));
        }
        else
        {
            Status = KrbWrapGss(KRB_TOK_AP_REP, &ApRep, Token);
        }
    }

    RtlSecureZeroMemory(&Part, sizeof(Part));
    KrbFreeData(&ApRep);
    KrbFreeData(&EncPart.Cipher);
    KrbFreeData(&Plain);
    return Status;
}


static
NTSTATUS
KrbServerStart(
    _In_ PKRB_CREDENTIAL Credential,
    _In_ ULONG Requirements,
    _In_opt_ PSecBufferDesc Input,
    _Inout_opt_ PSecBufferDesc Output,
    _Out_ PKRB_CONTEXT *NewContext)
{
    PKRB_CONTEXT Context;
    PKRB_LOGON_SESSION NetSession = NULL;
    KRB_AP_REQ ApReq;
    KRB_ENC_TICKET Part;
    KRB_AUTHENTICATOR Auth;
    KRB_PAC_INFO PacInfo;
    KRB_DATA Body;
    KRB_DATA TicketPlain = {0, NULL};
    KRB_DATA AuthPlain = {0, NULL};
    KRB_DATA Reply = {0, NULL};
    KRB_DATA Deleg = {0, NULL};
    KRB_KEY ServerKey;
    UCHAR Bindings[KRB_GSS_BINDINGS_SIZE];
    BOOLEAN HasBindings;
    BOOLEAN Framed;
    BOOLEAN TicketOpen = FALSE;
    LONG KrbError = 0;
    SECURITY_IMPERSONATION_LEVEL Level;
    NTSTATUS Status;

    *NewContext = NULL;
    RtlZeroMemory(&PacInfo, sizeof(PacInfo));
    RtlZeroMemory(&ServerKey, sizeof(ServerKey));

    if (Credential->Session == NULL || !(Credential->Use & SECPKG_CRED_INBOUND))
        return SEC_E_NO_CREDENTIALS;

    Status = KrbPeelToken(KrbFindBuffer(Input, SECBUFFER_TOKEN), &Body, &Framed);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = KrbDecodeApReq(&Body, &ApReq);
    if (!NT_SUCCESS(Status))
        return SEC_E_INVALID_TOKEN;

    Context = KrbAlloc(sizeof(*Context));
    if (Context == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Context->Flags = KRB_CTX_SERVER;
    if (!Framed || (Requirements & ASC_REQ_USE_DCE_STYLE))
        Context->Flags |= KRB_CTX_DCE;
    Context->Requirements = Requirements;

    Status = KrbDecryptTicket(Credential, &ApReq.Ticket, &Part, &TicketPlain, &ServerKey, &KrbError);
    if (!NT_SUCCESS(Status))
        goto Fail;
    TicketOpen = TRUE;

    if (ApReq.Authenticator.EType != Part.Key.EType)
    {
        KrbError = KRB_AP_ERR_MODIFIED;
        Status = KrbMapKdcError(KrbError);
        goto Fail;
    }

    Status = KrbDecrypt(&Part.Key, KRB_USAGE_AP_REQ_AUTH, ApReq.Authenticator.Cipher.Data,
                        ApReq.Authenticator.Cipher.Length, &AuthPlain);
    if (!NT_SUCCESS(Status))
    {
        KrbError = KRB_AP_ERR_MODIFIED;
        Status = KrbMapKdcError(KrbError);
        goto Fail;
    }

    Status = KrbDecodeAuthenticator(&AuthPlain, &Auth);
    if (!NT_SUCCESS(Status))
    {
        KrbError = 39;
        Status = SEC_E_INVALID_TOKEN;
        goto Fail;
    }

    if (!KrbSameName(&Auth.CName, &Part.CName) ||
        Auth.CRealm.Length != Part.CRealm.Length ||
        _strnicmp((PCSTR)Auth.CRealm.Data, (PCSTR)Part.CRealm.Data, Part.CRealm.Length) != 0)
    {
        KrbError = KRB_AP_ERR_BADMATCH;
        Status = KrbMapKdcError(KrbError);
        goto Fail;
    }

    KrbError = (LONG)KrbCheckReplay(&ApReq.Authenticator.Cipher, &Auth.CTime);
    if (KrbError != 0)
    {
        WARN("Authenticator rejected, KRB error %ld\n", KrbError);
        Status = KrbMapKdcError(KrbError);
        goto Fail;
    }

    /* The GSS checksum carries flags, bindings and delegated credentials */
    if (Auth.HasChecksum && Auth.ChecksumType == KRB_CKSUM_GSSAPI)
    {
        const UCHAR *Gss = Auth.Checksum.Data;

        if (Auth.Checksum.Length < KRB_GSS_CHECKSUM_SIZE || *(const ULONG UNALIGNED *)Gss != KRB_GSS_BINDINGS_SIZE)
        {
            Status = SEC_E_INVALID_TOKEN;
            goto Fail;
        }

        Status = KrbHashBindings(Input, Bindings, &HasBindings);
        if (!NT_SUCCESS(Status))
            goto Fail;

        if (HasBindings)
        {
            static const UCHAR Zero[KRB_GSS_BINDINGS_SIZE] = {0};

            if (!RtlEqualMemory(Gss + 4, Zero, sizeof(Zero)) && !RtlEqualMemory(Gss + 4, Bindings, sizeof(Bindings)))
            {
                Status = SEC_E_BAD_BINDINGS;
                goto Fail;
            }
        }

        Context->GssFlags = *(const ULONG UNALIGNED *)(Gss + 20);
        if ((Context->GssFlags & KRB_GSS_DELEG) && Auth.Checksum.Length >= KRB_GSS_CHECKSUM_SIZE + 4 &&
            *(const USHORT UNALIGNED *)(Gss + 24) == 1)
        {
            USHORT Length = *(const USHORT UNALIGNED *)(Gss + 26);

            if (KRB_GSS_CHECKSUM_SIZE + 4u + Length <= Auth.Checksum.Length)
            {
                Deleg.Data = (PUCHAR)Gss + 28;
                Deleg.Length = Length;
            }
        }
    }

    if (ApReq.Options & KRB_AP_MUTUAL_REQUIRED)
        Context->GssFlags |= KRB_GSS_MUTUAL;
    if (Context->GssFlags & KRB_GSS_DCE_STYLE)
        Context->Flags |= KRB_CTX_DCE;

    Context->Attributes = KrbGssToAttributes(Context->GssFlags & ~KRB_GSS_DELEG) |
                          (Requirements & ASC_REQ_CONNECTION);
    Context->TicketKey = Part.Key;
    if (Auth.HasSubkey)
    {
        Context->InitiatorSubkey = Auth.Subkey;
        Context->HasInitiatorSubkey = TRUE;
    }
    Context->RecvSeq = Auth.HasSeq ? Auth.Seq : 0;
    Context->SendSeq = Context->RecvSeq;
    Context->CTime = Auth.CTime;
    Context->CUsec = Auth.CUsec;
    Context->StartTime = Part.StartTime;
    Context->EndTime = Part.EndTime;
    Context->AuthTime = Part.AuthTime;

    Level = (Context->GssFlags & KRB_GSS_IDENTIFY) ? SecurityIdentification : SecurityImpersonation;
    Status = KrbTokenFromTicket(&Part, &ServerKey, Network, Level, &Context->LogonId, &Context->Token, &PacInfo);
    if (!NT_SUCCESS(Status))
    {
        WARN("No token from the ticket (0x%08lx)\n", Status);
        goto Fail;
    }

    Status = KrbDupString(&Context->ClientName, &PacInfo.EffectiveName);
    if (NT_SUCCESS(Status))
        Status = KrbDupString(&Context->ClientRealm, &PacInfo.LogonDomainName);
    if (!NT_SUCCESS(Status))
        goto Fail;

    /* Kerberos side of the new logon, used for S4U2Proxy and delegation */
    if (NT_SUCCESS(KrbCreateNetworkSession(&Context->LogonId, &PacInfo, &Part.CRealm, &Part,
                                           &ApReq.Ticket, Credential->Session, &NetSession)))
    {
        if (Deleg.Length != 0)
            KrbAcceptDelegation(Context, NetSession, &Deleg, &Part);
        KrbReleaseSession(NetSession);
    }

    if (Context->GssFlags & KRB_GSS_MUTUAL)
    {
        Status = KrbBuildApReply(Context, &Auth, &Reply);
        if (NT_SUCCESS(Status))
            Status = KrbReturnToken(Output, Reply.Data, Reply.Length);
        KrbFreeData(&Reply);
        if (!NT_SUCCESS(Status))
            goto Fail;
    }

    Context->State = (Context->Flags & KRB_CTX_DCE) && (Context->GssFlags & KRB_GSS_MUTUAL) ?
                     KrbStateApRepSent : KrbStateDone;

    KrbFreePacInfo(&PacInfo);
    KrbFreeData(&AuthPlain);
    KrbFreeData(&TicketPlain);
    RtlSecureZeroMemory(&ServerKey, sizeof(ServerKey));
    *NewContext = Context;
    return STATUS_SUCCESS;

Fail:
    KrbReturnError(KrbError, !(Context->Flags & KRB_CTX_DCE), TicketOpen ? &ApReq.Ticket : NULL, Output);
    KrbFreePacInfo(&PacInfo);
    KrbFreeData(&AuthPlain);
    KrbFreeData(&TicketPlain);
    RtlSecureZeroMemory(&ServerKey, sizeof(ServerKey));
    if (Context->Token != NULL)
    {
        NtClose(Context->Token);
        Context->Token = NULL;
    }
    KrbFreeContext(Context);
    return Status;
}


NTSTATUS
NTAPI
KrbSpAcceptLsaModeContext(
    _In_opt_ LSA_SEC_HANDLE CredentialHandle,
    _In_opt_ LSA_SEC_HANDLE ContextHandle,
    _In_ PSecBufferDesc InputBuffers,
    _In_ ULONG ContextRequirements,
    _In_ ULONG TargetDataRep,
    _Out_ PLSA_SEC_HANDLE NewContextHandle,
    _Inout_ PSecBufferDesc OutputBuffers,
    _Out_ PULONG ContextAttributes,
    _Out_ PTimeStamp ExpirationTime,
    _Out_ PBOOLEAN MappedContext,
    _Out_ PSecBuffer ContextData)
{
    PKRB_CONTEXT Context = (PKRB_CONTEXT)ContextHandle;
    PKRB_CREDENTIAL Credential = (PKRB_CREDENTIAL)CredentialHandle;
    KRB_AP_REP_PART Echo;
    KRB_DATA Body;
    BOOLEAN Framed;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(TargetDataRep);

    TRACE("SpAcceptLsaModeContext(0x%Ix 0x%Ix 0x%lx)\n", CredentialHandle, ContextHandle, ContextRequirements);

    *NewContextHandle = 0;
    *MappedContext = FALSE;
    *ContextAttributes = 0;

    if (Context == NULL)
    {
        if (Credential == NULL)
            return SEC_E_INVALID_HANDLE;

        Status = KrbServerStart(Credential, ContextRequirements, InputBuffers, OutputBuffers, &Context);
        if (!NT_SUCCESS(Status))
            return KrbMapSecStatus(Status);

        *NewContextHandle = (LSA_SEC_HANDLE)Context;
        *ContextAttributes = KrbServerAttributes(Context->Attributes);
        KrbToLocalTime(&Context->EndTime, ExpirationTime);

        if (Context->State == KrbStateApRepSent)
            return SEC_I_CONTINUE_NEEDED;
    }
    else
    {
        *NewContextHandle = ContextHandle;
        KrbToLocalTime(&Context->EndTime, ExpirationTime);

        /* DCE third leg, the client echoes our AP-REP */
        if (Context->State == KrbStateApRepSent)
        {
            Status = KrbPeelToken(KrbFindBuffer(InputBuffers, SECBUFFER_TOKEN), &Body, &Framed);
            if (!NT_SUCCESS(Status))
                return Status;

            Status = KrbVerifyApReply(Context, &Body, &Echo);
            if (!NT_SUCCESS(Status))
                return Status;
            Context->State = KrbStateDone;
        }
    }

    Status = KrbHandleMechListMic(Context, InputBuffers, OutputBuffers);
    if (NT_SUCCESS(Status))
        Status = KrbMapContext(Context, MappedContext, ContextData);

    *ContextAttributes = KrbServerAttributes(Context->Attributes);
    return NT_SUCCESS(Status) ? SEC_E_OK : Status;
}


NTSTATUS
NTAPI
KrbSpDeleteContext(
    _In_ LSA_SEC_HANDLE ContextHandle)
{
    PKRB_CONTEXT Context = (PKRB_CONTEXT)ContextHandle;

    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    KrbFreeContext(Context);
    return STATUS_SUCCESS;
}


/* Attributes LSA answers before the context maps */
NTSTATUS
NTAPI
KrbSpQueryContextAttributes(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _In_ ULONG ContextAttribute,
    _Inout_ PVOID Buffer)
{
    PKRB_CONTEXT Context = (PKRB_CONTEXT)ContextHandle;
    KRB_GSS_STATE State;

    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    switch (ContextAttribute)
    {
        case SECPKG_ATTR_SIZES:
            KrbContextGss(Context, &State);
            KrbGssSizes(&State, Buffer);
            RtlSecureZeroMemory(&State, sizeof(State));
            return STATUS_SUCCESS;

        case SECPKG_ATTR_FLAGS:
            ((PSecPkgContext_Flags)Buffer)->Flags = (Context->Flags & KRB_CTX_SERVER) ?
                                                    KrbServerAttributes(Context->Attributes) :
                                                    Context->Attributes;
            return STATUS_SUCCESS;

        case SECPKG_ATTR_LIFESPAN:
            KrbToLocalTime(&Context->StartTime, &((PSecPkgContext_Lifespan)Buffer)->tsStart);
            KrbToLocalTime(&Context->EndTime, &((PSecPkgContext_Lifespan)Buffer)->tsExpiry);
            return STATUS_SUCCESS;
    }

    return STATUS_NOT_SUPPORTED;
}


static
NTSTATUS
NTAPI
KrbSpNotImplemented(VOID)
{
    return SEC_E_UNSUPPORTED_FUNCTION;
}


NTSTATUS
NTAPI
LsaApInitializePackage(
    _In_ ULONG AuthenticationPackageId,
    _In_ PLSA_DISPATCH_TABLE LsaDispatchTable,
    _In_opt_ PLSA_STRING Database,
    _In_opt_ PLSA_STRING Confidentiality,
    _Out_ PLSA_STRING *AuthenticationPackageName);

NTSTATUS
NTAPI
SpInitialize(
    _In_ ULONG_PTR PackageId,
    _In_ PSECPKG_PARAMETERS Parameters,
    _In_ PLSA_SECPKG_FUNCTION_TABLE FunctionTable);

NTSTATUS
NTAPI
SpShutdown(VOID);

NTSTATUS
NTAPI
SpGetInfo(
    _Out_ PSecPkgInfoW PackageInfo);

SECPKG_FUNCTION_TABLE KrbLsaTable =
{
    LsaApInitializePackage,
    NULL,
    KrbCallPackage,
    KrbLogonTerminated,
    KrbCallPackageUntrusted,
    KrbCallPackagePassthrough,
    NULL,
    KrbLogonUserEx2,
    SpInitialize,
    SpShutdown,
    SpGetInfo,
    KrbSpAcceptCredentials,
    KrbSpAcquireCredentialsHandle,
    KrbSpQueryCredentialsAttributes,
    KrbSpFreeCredentialsHandle,
    (SpSaveCredentialsFn *)KrbSpNotImplemented,
    (SpGetCredentialsFn *)KrbSpNotImplemented,
    (SpDeleteCredentialsFn *)KrbSpNotImplemented,
    KrbSpInitLsaModeContext,
    KrbSpAcceptLsaModeContext,
    KrbSpDeleteContext,
    (SpApplyControlTokenFn *)KrbSpNotImplemented,
    (SpGetUserInfoFn *)KrbSpNotImplemented,
    (SpGetExtendedInformationFn *)KrbSpNotImplemented,
    KrbSpQueryContextAttributes,
    NULL,
    (SpSetExtendedInformationFn *)KrbSpNotImplemented,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL
};
