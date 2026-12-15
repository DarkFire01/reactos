/*
 * PROJECT:     Authentication Package DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NTLM functions returned from SpLsaModeInitialize (PSECPKG_FUNCTION_TABLE)
 * COPYRIGHT:   Copyright 2019-2020 Andreas Maier <staubim@quantentunnel.de>
 */

#include "precomp.h"

#include "wine/debug.h"
WINE_DEFAULT_DEBUG_CHANNEL(msv1_0);

/* lsasrv export, applies remote UAC filtering to network tokens */
NTSTATUS
NTAPI
LsaISetSupplementalTokenInfo(
    _Inout_ PHANDLE Token,
    _In_opt_ PVOID Information,
    _Out_ PULONG Flags);

#ifndef MSV1_0_ALLOW_FORCE_GUEST
#define MSV1_0_ALLOW_FORCE_GUEST 0x00002000
#endif

#define NTLM_EXPIRY_LOW     0xFFFFFFFF
#define NTLM_EXPIRY_HIGH    0x7FFFFFFF

#define NTLM_LSA_KEY        L"SYSTEM\\CurrentControlSet\\Control\\Lsa"
#define NTLM_MSV_KEY        NTLM_LSA_KEY L"\\MSV1_0"

/* An NTLMv2 response: proof, client blob header, AV pairs, four zero bytes */
#define NTLM_V2_PAIRS_OFFSET    (NTLM_HASH_LENGTH + sizeof(NTLM_CLIENT_BLOB))
#define NTLM_V2_MINIMUM_LENGTH  (NTLM_V2_PAIRS_OFFSET + sizeof(ULONG))

/* Product version sent in NTLM messages: 10.0.26100, NTLM revision 15 */
#define NTLM_PRODUCT_MAJOR  10
#define NTLM_PRODUCT_MINOR  0
#define NTLM_PRODUCT_BUILD  26100
#define NTLM_REVISION       15

/* Requirement bits that carry straight into the returned attributes */
#define NTLM_ASC_PASSTHROUGH (ASC_REQ_IDENTIFY | ASC_REQ_DATAGRAM | ASC_REQ_CONNECTION | \
                              ASC_REQ_INTEGRITY | ASC_REQ_REPLAY_DETECT | ASC_REQ_SEQUENCE_DETECT | \
                              ASC_REQ_CONFIDENTIALITY | ASC_REQ_ALLOW_NON_USER_LOGONS)

/* Flags a client puts in its NEGOTIATE message */
#define NTLM_CLIENT_FLAGS   (NTLM_NEGOTIATE_56 | NTLM_NEGOTIATE_KEY_EXCH | NTLM_NEGOTIATE_128 | \
                             NTLM_NEGOTIATE_VERSION | NTLM_NEGOTIATE_EXTENDED_SESSIONSECURITY | \
                             NTLM_NEGOTIATE_ALWAYS_SIGN | NTLM_NEGOTIATE_NTLM | NTLM_NEGOTIATE_LM_KEY | \
                             NTLM_NEGOTIATE_SIGN | NTLM_REQUEST_TARGET | NTLM_NEGOTIATE_OEM | \
                             NTLM_NEGOTIATE_UNICODE)

/* Bits the AUTHENTICATE message may drop from what CHALLENGE offered */
#define NTLM_DROPPABLE_FLAGS (NTLM_NEGOTIATE_KEY_EXCH | NTLM_NEGOTIATE_EXTENDED_SESSIONSECURITY | \
                              NTLM_NEGOTIATE_SIGN | NTLM_NEGOTIATE_SEAL | NTLM_NEGOTIATE_128 | \
                              NTLM_NEGOTIATE_56 | NTLM_NEGOTIATE_LM_KEY)

static const UCHAR NtlmSignature[8] = {'N', 'T', 'L', 'M', 'S', 'S', 'P', 0};

typedef struct _NTLM_CREDENTIAL
{
    ULONG Use;
    LUID LogonId;
    UNICODE_STRING UserName;
    UNICODE_STRING DomainName;
    UCHAR NtHash[NTLM_HASH_LENGTH];
    BOOLEAN HasSecret;
} NTLM_CREDENTIAL, *PNTLM_CREDENTIAL;

typedef enum _NTLM_CONTEXT_STATE
{
    NtlmStateNegotiateSent = 1,
    NtlmStateChallengeSent,
    NtlmStateMicPending,
    NtlmStateDone
} NTLM_CONTEXT_STATE;

typedef struct _NTLM_CONTEXT
{
    NTLM_CONTEXT_STATE State;
    BOOLEAN Server;
    BOOLEAN HasMic;
    BOOLEAN PeerMicVerified;
    ULONG NegotiateFlags;
    ULONG ContextRequirements;
    ULONG ContextAttributes;
    UCHAR ServerChallenge[MSV1_0_CHALLENGE_LENGTH];
    ULONGLONG ChallengeTime;
    UCHAR SessionKey[NTLM_HASH_LENGTH];
    ULONG SendSeq;
    ULONG RecvSeq;
    PUCHAR NegotiateMessage;
    ULONG NegotiateLength;
    PUCHAR ChallengeMessage;
    ULONG ChallengeLength;
    HANDLE Token;
    UNICODE_STRING UserName;
    UNICODE_STRING DomainName;
    BOOLEAN HasClientTarget;
    UNICODE_STRING ClientTarget;
    PNTLM_CREDENTIAL Credential;
} NTLM_CONTEXT, *PNTLM_CONTEXT;

static ULONG_PTR NtlmPackageId;
static ULONG NtlmMinServerSec = NTLM_NEGOTIATE_128;
static ULONG NtlmMinClientSec = NTLM_NEGOTIATE_128;


/* HELPERS ******************************************************************/

static
PVOID
NtlmLsaAlloc(
    _In_ ULONG Size)
{
    PVOID Buffer = LsaFunctions->AllocateLsaHeap(Size);

    if (Buffer != NULL)
        RtlZeroMemory(Buffer, Size);
    return Buffer;
}


static
VOID
NtlmLsaFree(
    _In_opt_ PVOID Buffer)
{
    if (Buffer != NULL)
        LsaFunctions->FreeLsaHeap(Buffer);
}


static
VOID
NtlmFreeString(
    _Inout_ PUNICODE_STRING String)
{
    if (String->Buffer != NULL)
    {
        RtlSecureZeroMemory(String->Buffer, String->MaximumLength);
        RtlFreeHeap(RtlGetProcessHeap(), 0, String->Buffer);
    }

    RtlZeroMemory(String, sizeof(*String));
}


static
NTSTATUS
NtlmCopyString(
    _Out_ PUNICODE_STRING Destination,
    _In_reads_bytes_opt_(Length) const VOID *Source,
    _In_ ULONG Length)
{
    RtlZeroMemory(Destination, sizeof(*Destination));

    if (Length > 0xFFFC || (Length & 1))
        return STATUS_INVALID_PARAMETER;

    Destination->Buffer = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Length + sizeof(WCHAR));
    if (Destination->Buffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (Length != 0)
        RtlCopyMemory(Destination->Buffer, Source, Length);

    Destination->Length = (USHORT)Length;
    Destination->MaximumLength = (USHORT)(Length + sizeof(WCHAR));
    return STATUS_SUCCESS;
}


static
ULONG
NtlmReadRegistryValue(
    _In_z_ PCWSTR KeyPath,
    _In_z_ PCWSTR Name,
    _In_ ULONG Default)
{
    HKEY Key;
    DWORD Value = Default;
    DWORD Size = sizeof(Value);
    DWORD Type;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      KeyPath,
                      0,
                      KEY_QUERY_VALUE,
                      &Key) != ERROR_SUCCESS)
    {
        return Default;
    }

    if (RegQueryValueExW(Key, Name, NULL, &Type, (LPBYTE)&Value, &Size) != ERROR_SUCCESS ||
        Type != REG_DWORD)
    {
        Value = Default;
    }

    RegCloseKey(Key);
    return Value;
}


static
VOID
NtlmSetVersion(
    _Out_ PNTLM_VERSION Version)
{
    RtlZeroMemory(Version, sizeof(*Version));
    Version->ProductMajorVersion = NTLM_PRODUCT_MAJOR;
    Version->ProductMinorVersion = NTLM_PRODUCT_MINOR;
    Version->ProductBuild = NTLM_PRODUCT_BUILD;
    Version->NtlmRevisionCurrent = NTLM_REVISION;
}


static
BOOLEAN
NtlmCheckHeader(
    _In_reads_bytes_(Length) const UCHAR *Message,
    _In_ ULONG Length,
    _In_ ULONG MinimumLength,
    _In_ ULONG MessageType)
{
    ULONG Type;

    if (Message == NULL || Length < MinimumLength || Length < 12)
        return FALSE;

    if (RtlCompareMemory(Message, NtlmSignature, sizeof(NtlmSignature)) != sizeof(NtlmSignature))
        return FALSE;

    RtlCopyMemory(&Type, Message + 8, sizeof(Type));
    return Type == MessageType;
}


static
BOOLEAN
NtlmGetField(
    _In_reads_bytes_(Length) const UCHAR *Message,
    _In_ ULONG Length,
    _In_ NTLM_FIELD Field,
    _Out_ const UCHAR **Data,
    _Out_ PULONG DataLength)
{
    *Data = NULL;
    *DataLength = 0;

    if (Field.Length == 0)
        return TRUE;

    if (Field.Offset > Length || Field.Length > Length - Field.Offset)
        return FALSE;

    *Data = Message + Field.Offset;
    *DataLength = Field.Length;
    return TRUE;
}


static
VOID
NtlmSetField(
    _Out_ PNTLM_FIELD Field,
    _In_ ULONG Length,
    _In_ ULONG Offset)
{
    NTLM_FIELD Value;

    Value.Length = (USHORT)Length;
    Value.MaximumLength = (USHORT)Length;
    Value.Offset = Offset;
    RtlCopyMemory(Field, &Value, sizeof(Value));
}


/* Turns a message string into a counted Unicode string */
static
NTSTATUS
NtlmCaptureMessageString(
    _In_reads_bytes_opt_(Length) const UCHAR *Data,
    _In_ ULONG Length,
    _In_ BOOLEAN Unicode,
    _Out_ PUNICODE_STRING String)
{
    OEM_STRING Oem;
    UNICODE_STRING Converted;
    NTSTATUS Status;

    if (Unicode)
        return NtlmCopyString(String, Data, Length);

    RtlZeroMemory(String, sizeof(*String));
    if (Length == 0)
        return NtlmCopyString(String, NULL, 0);
    if (Length > 0x7FFE)
        return STATUS_INVALID_PARAMETER;

    Oem.Length = (USHORT)Length;
    Oem.MaximumLength = (USHORT)Length;
    Oem.Buffer = (PCHAR)Data;

    Status = RtlOemStringToUnicodeString(&Converted, &Oem, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = NtlmCopyString(String, Converted.Buffer, Converted.Length);
    RtlFreeUnicodeString(&Converted);
    return Status;
}


static
ULONG
NtlmGetAvFlags(
    _In_reads_bytes_(Length) const UCHAR *Pairs,
    _In_ ULONG Length)
{
    NTLM_AV_PAIR Pair;
    ULONG Flags;

    while (Length >= sizeof(Pair))
    {
        RtlCopyMemory(&Pair, Pairs, sizeof(Pair));
        if (Pair.AvId == NTLM_AV_EOL || Pair.AvLen > Length - sizeof(Pair))
            break;

        if (Pair.AvId == NTLM_AV_FLAGS && Pair.AvLen == sizeof(Flags))
        {
            RtlCopyMemory(&Flags, Pairs + sizeof(Pair), sizeof(Flags));
            return Flags;
        }

        Pairs += sizeof(Pair) + Pair.AvLen;
        Length -= sizeof(Pair) + Pair.AvLen;
    }

    return 0;
}


static
BOOLEAN
NtlmFindAvPair(
    _In_reads_bytes_(Length) const UCHAR *Pairs,
    _In_ ULONG Length,
    _In_ USHORT AvId,
    _Out_ const UCHAR **Value,
    _Out_ PUSHORT ValueLength)
{
    NTLM_AV_PAIR Pair;

    while (Length >= sizeof(Pair))
    {
        RtlCopyMemory(&Pair, Pairs, sizeof(Pair));
        if (Pair.AvId == NTLM_AV_EOL || Pair.AvLen > Length - sizeof(Pair))
            break;

        if (Pair.AvId == AvId)
        {
            *Value = Pairs + sizeof(Pair);
            *ValueLength = Pair.AvLen;
            return TRUE;
        }

        Pairs += sizeof(Pair) + Pair.AvLen;
        Length -= sizeof(Pair) + Pair.AvLen;
    }

    return FALSE;
}


static
PUCHAR
NtlmPutAvPair(
    _Out_ PUCHAR Out,
    _In_ USHORT AvId,
    _In_reads_bytes_opt_(Length) const VOID *Value,
    _In_ USHORT Length)
{
    NTLM_AV_PAIR Pair;

    Pair.AvId = AvId;
    Pair.AvLen = Length;
    RtlCopyMemory(Out, &Pair, sizeof(Pair));
    Out += sizeof(Pair);

    if (Length != 0)
        RtlCopyMemory(Out, Value, Length);

    return Out + Length;
}


/* Rewrites the MsvAvFlags value of a pair list, FALSE when there is none */
static
BOOLEAN
NtlmSetAvFlags(
    _Inout_updates_bytes_(Length) PUCHAR Pairs,
    _In_ ULONG Length,
    _In_ ULONG Flags)
{
    const UCHAR *Value;
    USHORT ValueLength;

    if (!NtlmFindAvPair(Pairs, Length, NTLM_AV_FLAGS, &Value, &ValueLength) ||
        ValueLength != sizeof(Flags))
    {
        return FALSE;
    }

    RtlCopyMemory((PUCHAR)Value, &Flags, sizeof(Flags));
    return TRUE;
}


/**
 * @brief Checks a channel bindings buffer and reads its triples.
 *
 * Both the original and the extended layout are accepted. Offsets in the
 * returned layout are relative to the start of Data in either case.
 */
static
NTSTATUS
NtlmReadBindings(
    _In_reads_bytes_opt_(Length) const UCHAR *Data,
    _In_ ULONG Length,
    _Out_ PSEC_CHANNEL_BINDINGS Layout,
    _Out_ PBOOLEAN Audit)
{
    SEC_CHANNEL_BINDINGS_EX Extended;
    ULONGLONG Limit;

    RtlZeroMemory(Layout, sizeof(*Layout));
    *Audit = FALSE;

    if (Data == NULL || Length < sizeof(*Layout))
        return STATUS_INVALID_PARAMETER;

    RtlCopyMemory(&Extended.magicNumber, Data, sizeof(Extended.magicNumber));
    if (Extended.magicNumber == SEC_CHANNEL_BINDINGS_EX_MAGIC)
    {
        if (Length < sizeof(Extended))
            return STATUS_INVALID_PARAMETER;

        RtlCopyMemory(&Extended, Data, sizeof(Extended));
        if (Extended.cbStructureLength > Length ||
            Extended.cbHeaderLength < sizeof(Extended) ||
            Extended.cbHeaderLength > Extended.cbStructureLength ||
            Extended.dwInitiatorOffset < Extended.cbHeaderLength ||
            Extended.dwAcceptorOffset < Extended.cbHeaderLength ||
            Extended.dwApplicationDataOffset < Extended.cbHeaderLength)
        {
            return STATUS_INVALID_PARAMETER;
        }

        /* The extended triples are laid out like the original structure */
        RtlCopyMemory(Layout, &Extended.dwInitiatorAddrType, sizeof(*Layout));
        Limit = Extended.cbStructureLength;
        *Audit = (Extended.flags & SEC_CHANNEL_BINDINGS_AUDIT_BINDINGS) != 0;
    }
    else
    {
        RtlCopyMemory(Layout, Data, sizeof(*Layout));
        Limit = (ULONGLONG)Layout->cbInitiatorLength + Layout->cbAcceptorLength +
                Layout->cbApplicationDataLength + sizeof(*Layout);
        if (Limit > Length)
            return STATUS_INVALID_PARAMETER;
    }

    if ((ULONGLONG)Layout->dwInitiatorOffset + Layout->cbInitiatorLength > Limit ||
        (ULONGLONG)Layout->dwAcceptorOffset + Layout->cbAcceptorLength > Limit ||
        (ULONGLONG)Layout->dwApplicationDataOffset + Layout->cbApplicationDataLength > Limit)
    {
        return STATUS_INVALID_PARAMETER;
    }

    return STATUS_SUCCESS;
}


/* Looks up and checks the caller's channel bindings, NULL when none were passed */
static
NTSTATUS
NtlmCaptureBindings(
    _In_opt_ PSecBufferDesc InputBuffers,
    _Outptr_result_maybenull_ PSecBuffer *Bindings)
{
    PSecBuffer Buffer = NtlmFindBuffer(InputBuffers, SECBUFFER_CHANNEL_BINDINGS);
    SEC_CHANNEL_BINDINGS Layout;
    BOOLEAN Audit;
    NTSTATUS Status;

    *Bindings = NULL;
    if (Buffer == NULL)
        return STATUS_SUCCESS;

    Status = NtlmReadBindings(Buffer->pvBuffer, Buffer->cbBuffer, &Layout, &Audit);
    if (NT_SUCCESS(Status))
        *Bindings = Buffer;
    return Status;
}


/* MD5 over the address types, lengths and data the way GSS hashes bindings */
static
VOID
NtlmHashBindings(
    _In_ const UCHAR *Data,
    _In_ const SEC_CHANNEL_BINDINGS *Layout,
    _Out_writes_bytes_(NTLM_HASH_LENGTH) PUCHAR Hash)
{
    NTLM_MD5 Md5;

    NtlmMd5Init(&Md5);
    NtlmMd5Update(&Md5, &Layout->dwInitiatorAddrType, sizeof(ULONG));
    NtlmMd5Update(&Md5, &Layout->cbInitiatorLength, sizeof(ULONG));
    if (Layout->cbInitiatorLength != 0)
        NtlmMd5Update(&Md5, Data + Layout->dwInitiatorOffset, Layout->cbInitiatorLength);
    NtlmMd5Update(&Md5, &Layout->dwAcceptorAddrType, sizeof(ULONG));
    NtlmMd5Update(&Md5, &Layout->cbAcceptorLength, sizeof(ULONG));
    if (Layout->cbAcceptorLength != 0)
        NtlmMd5Update(&Md5, Data + Layout->dwAcceptorOffset, Layout->cbAcceptorLength);
    NtlmMd5Update(&Md5, &Layout->cbApplicationDataLength, sizeof(ULONG));
    if (Layout->cbApplicationDataLength != 0)
        NtlmMd5Update(&Md5, Data + Layout->dwApplicationDataOffset, Layout->cbApplicationDataLength);
    NtlmMd5Final(&Md5, Hash);
    RtlSecureZeroMemory(&Md5, sizeof(Md5));
}


/**
 * @brief Matches the client's bindings hash against the server's bindings.
 *
 * Audit mode bindings only log a failure. Without server bindings the
 * client hash matters only when the caller asked for proxy bindings.
 */
static
NTSTATUS
NtlmVerifyBindings(
    _In_opt_ PSecBuffer Bindings,
    _In_ ULONG ContextRequirements,
    _In_ BOOLEAN PairPresent,
    _In_reads_bytes_opt_(HashLength) const UCHAR *ClientHash,
    _In_ ULONG HashLength)
{
    static const UCHAR Zero[NTLM_HASH_LENGTH] = {0};
    SEC_CHANNEL_BINDINGS Layout;
    UCHAR Hash[NTLM_HASH_LENGTH];
    BOOLEAN Audit = FALSE;
    BOOLEAN Absent;
    NTSTATUS Status;

    if (Bindings != NULL)
    {
        Status = NtlmReadBindings(Bindings->pvBuffer, Bindings->cbBuffer, &Layout, &Audit);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (HashLength != 0 && HashLength != sizeof(Hash))
        return SEC_E_INVALID_TOKEN;

    Absent = (HashLength == 0 || RtlCompareMemory(ClientHash, Zero, sizeof(Zero)) == sizeof(Zero));

    if (Bindings != NULL && !Absent)
    {
        NtlmHashBindings(Bindings->pvBuffer, &Layout, Hash);
        if (RtlCompareMemory(Hash, ClientHash, sizeof(Hash)) == sizeof(Hash) || Audit)
            return STATUS_SUCCESS;

        ERR("Channel bindings do not match\n");
        return STATUS_BAD_BINDINGS;
    }

    if (Bindings == NULL)
    {
        /* A proxy forwards the client hash it cannot check */
        if (!(ContextRequirements & ASC_REQ_PROXY_BINDINGS) || !Absent)
            return STATUS_SUCCESS;
    }

    /* Missing bindings pass only when allowed and the client sent no pair */
    if (!PairPresent && (ContextRequirements & ASC_REQ_ALLOW_MISSING_BINDINGS))
        return STATUS_SUCCESS;
    if (Audit)
        return STATUS_SUCCESS;

    ERR("Channel bindings are missing\n");
    return STATUS_BAD_BINDINGS;
}


/* Hands a token back, allocating it when the caller left no buffer */
static
NTSTATUS
NtlmReturnToken(
    _Inout_ PSecBufferDesc OutputBuffers,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    PSecBuffer Token = NtlmFindBuffer(OutputBuffers, SECBUFFER_TOKEN);

    if (Token == NULL)
        return SEC_E_INVALID_TOKEN;

    if (Token->pvBuffer == NULL)
    {
        if (Length == 0)
        {
            Token->cbBuffer = 0;
            return STATUS_SUCCESS;
        }

        Token->pvBuffer = NtlmLsaAlloc(Length);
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


static
PUCHAR
NtlmDuplicateBlob(
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    PUCHAR Copy = RtlAllocateHeap(RtlGetProcessHeap(), 0, Length);

    if (Copy != NULL)
        RtlCopyMemory(Copy, Data, Length);
    return Copy;
}


static
VOID
NtlmFreeBlob(
    _Inout_ PUCHAR *Blob,
    _Inout_ PULONG Length)
{
    if (*Blob != NULL)
    {
        RtlSecureZeroMemory(*Blob, *Length);
        RtlFreeHeap(RtlGetProcessHeap(), 0, *Blob);
    }

    *Blob = NULL;
    *Length = 0;
}


static
PNTLM_CONTEXT
NtlmCreateContext(
    _In_ BOOLEAN Server,
    _In_ ULONG ContextRequirements)
{
    PNTLM_CONTEXT Context;

    Context = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Context));
    if (Context == NULL)
        return NULL;

    Context->Server = Server;
    Context->ContextRequirements = ContextRequirements;
    return Context;
}


static
VOID
NtlmDestroyContext(
    _In_ PNTLM_CONTEXT Context)
{
    NtlmFreeBlob(&Context->NegotiateMessage, &Context->NegotiateLength);
    NtlmFreeBlob(&Context->ChallengeMessage, &Context->ChallengeLength);
    NtlmFreeString(&Context->UserName);
    NtlmFreeString(&Context->DomainName);
    NtlmFreeString(&Context->ClientTarget);

    if (Context->Token != NULL)
        NtClose(Context->Token);

    RtlSecureZeroMemory(Context, sizeof(*Context));
    RtlFreeHeap(RtlGetProcessHeap(), 0, Context);
}


static
VOID
NtlmSetExpiry(
    _Out_ PTimeStamp Expiry)
{
    Expiry->LowPart = NTLM_EXPIRY_LOW;
    Expiry->HighPart = NTLM_EXPIRY_HIGH;
}


/* Fails when the negotiated flags fall short of the configured minimum */
static
BOOLEAN
NtlmMeetsMinimumSecurity(
    _In_ ULONG Flags,
    _In_ ULONG Minimum)
{
    ULONG Required = Minimum & (NTLM_NEGOTIATE_SIGN | NTLM_NEGOTIATE_SEAL |
                                NTLM_NEGOTIATE_EXTENDED_SESSIONSECURITY |
                                NTLM_NEGOTIATE_128 | NTLM_NEGOTIATE_KEY_EXCH);

    return (Flags & Required) == Required;
}


/**
 * @brief Serializes a finished context for the user mode half of the package.
 *
 * The token is duplicated into the caller and the LSA copy closed.
 */
static
NTSTATUS
NtlmMapContext(
    _Inout_ PNTLM_CONTEXT Context,
    _Out_ PBOOLEAN MappedContext,
    _Out_ PSecBuffer ContextData)
{
    PNTLM_PACKED_CONTEXT Packed;
    HANDLE ClientToken = NULL;
    ULONG Size;
    PUCHAR Strings;
    NTSTATUS Status;

    Size = sizeof(*Packed) + Context->UserName.Length + Context->DomainName.Length +
           Context->ClientTarget.Length;
    Packed = NtlmLsaAlloc(Size);
    if (Packed == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (Context->Token != NULL)
    {
        Status = LsaFunctions->DuplicateTokenHandle(Context->Token, &ClientToken);
        if (!NT_SUCCESS(Status))
        {
            NtlmLsaFree(Packed);
            return Status;
        }

        NtClose(Context->Token);
        Context->Token = NULL;
    }

    Packed->Size = Size;
    Packed->NegotiateFlags = Context->NegotiateFlags;
    Packed->ContextAttributes = Context->ContextAttributes;
    Packed->SendSeq = Context->SendSeq;
    Packed->RecvSeq = Context->RecvSeq;
    Packed->Server = Context->Server;
    Packed->Token = (ULONG64)(ULONG_PTR)ClientToken;
    NtlmSetExpiry((PTimeStamp)&Packed->Expiry);
    RtlCopyMemory(Packed->SessionKey, Context->SessionKey, sizeof(Packed->SessionKey));
    Packed->UserNameLength = Context->UserName.Length;
    Packed->DomainNameLength = Context->DomainName.Length;
    Packed->ClientTargetLength = Context->ClientTarget.Length;
    Packed->HasClientTarget = Context->HasClientTarget;

    Strings = (PUCHAR)(Packed + 1);
    if (Context->UserName.Length != 0)
        RtlCopyMemory(Strings, Context->UserName.Buffer, Context->UserName.Length);
    Strings += Context->UserName.Length;
    if (Context->DomainName.Length != 0)
        RtlCopyMemory(Strings, Context->DomainName.Buffer, Context->DomainName.Length);
    Strings += Context->DomainName.Length;
    if (Context->ClientTarget.Length != 0)
        RtlCopyMemory(Strings, Context->ClientTarget.Buffer, Context->ClientTarget.Length);

    ContextData->BufferType = SECBUFFER_TOKEN;
    ContextData->cbBuffer = Size;
    ContextData->pvBuffer = Packed;
    *MappedContext = TRUE;
    Context->State = NtlmStateDone;
    return STATUS_SUCCESS;
}


/**
 * @brief Signs and checks the SPNEGO mechListMIC with the session keys.
 *
 * Returns SEC_I_CONTINUE_NEEDED while the peer MIC is still due. The
 * sequence numbers used here carry over into the user mode context.
 */
static
NTSTATUS
NtlmHandleMechListMic(
    _Inout_ PNTLM_CONTEXT Context,
    _In_opt_ PSecBufferDesc InputBuffers,
    _Inout_opt_ PSecBufferDesc OutputBuffers)
{
    PSecBuffer MechList = NtlmFindBuffer(InputBuffers, SECBUFFER_MECHLIST);
    PSecBuffer PeerMic = NtlmFindBuffer(InputBuffers, SECBUFFER_MECHLIST_SIGNATURE);
    PSecBuffer OwnMic = NtlmFindBuffer(OutputBuffers, SECBUFFER_MECHLIST_SIGNATURE);
    NTLM_SESSION Session;
    PUCHAR Signature;
    NTSTATUS Status = STATUS_SUCCESS;

    /* Raw NTLM, outside SPNEGO */
    if (MechList == NULL && PeerMic == NULL && Context->State != NtlmStateMicPending)
        return STATUS_SUCCESS;

    if (PeerMic != NULL && (PeerMic->cbBuffer == 0 || PeerMic->cbBuffer > NTLM_MESSAGE_SIGNATURE_SIZE))
        PeerMic = NULL;

    if (PeerMic == NULL)
    {
        if (!Context->HasMic)
            return STATUS_SUCCESS;
        if (OwnMic == NULL && Context->State != NtlmStateMicPending)
            return STATUS_SUCCESS;
    }

    if (MechList == NULL || MechList->pvBuffer == NULL)
        return SEC_E_INVALID_TOKEN;

    /* Without session security there is nothing to sign with */
    if (!(Context->NegotiateFlags & (NTLM_NEGOTIATE_SIGN | NTLM_NEGOTIATE_SEAL)))
        return STATUS_SUCCESS;

    NtlmSessionInit(&Session,
                    Context->NegotiateFlags,
                    Context->Server,
                    Context->SessionKey,
                    Context->SendSeq,
                    Context->RecvSeq);

    if (PeerMic != NULL)
    {
        Status = NtlmSessionVerifyBlob(&Session,
                                       MechList->pvBuffer,
                                       MechList->cbBuffer,
                                       PeerMic->pvBuffer,
                                       PeerMic->cbBuffer);
        if (!NT_SUCCESS(Status))
            goto Quit;

        Context->PeerMicVerified = TRUE;
    }

    if (OwnMic != NULL && Context->State != NtlmStateMicPending)
    {
        Signature = NtlmLsaAlloc(NTLM_MESSAGE_SIGNATURE_SIZE);
        if (Signature == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Quit;
        }

        Status = NtlmSessionSignBlob(&Session, MechList->pvBuffer, MechList->cbBuffer, Signature);
        if (!NT_SUCCESS(Status))
        {
            NtlmLsaFree(Signature);
            goto Quit;
        }

        if (OwnMic->pvBuffer != NULL && OwnMic->cbBuffer >= NTLM_MESSAGE_SIGNATURE_SIZE)
        {
            RtlCopyMemory(OwnMic->pvBuffer, Signature, NTLM_MESSAGE_SIGNATURE_SIZE);
            NtlmLsaFree(Signature);
        }
        else
        {
            OwnMic->pvBuffer = Signature;
        }
        OwnMic->cbBuffer = NTLM_MESSAGE_SIGNATURE_SIZE;
    }

    Context->SendSeq = Session.SendSeq;
    Context->RecvSeq = Session.RecvSeq;

    if (!Context->PeerMicVerified)
    {
        Context->State = NtlmStateMicPending;
        Status = SEC_I_CONTINUE_NEEDED;
    }

Quit:
    RtlSecureZeroMemory(&Session, sizeof(Session));
    return Status;
}


/* SERVER *******************************************************************/

/* Level 2 of the inbound NTLM policy refuses everything but local calls */
static
BOOLEAN
NtlmInboundBlocked(
    _In_ ULONG Flags)
{
    if (Flags & NTLM_NEGOTIATE_LOCAL_CALL)
        return FALSE;

    if (NtlmReadRegistryValue(NTLM_MSV_KEY, L"RestrictReceivingNTLMTraffic", 0) < 2)
        return FALSE;

    WARN("Inbound NTLM is blocked by policy\n");
    return TRUE;
}


/* Builds the target info AV pairs the way a workgroup machine does */
static
NTSTATUS
NtlmBuildTargetInfo(
    _Out_ PUCHAR *TargetInfo,
    _Out_ PULONG TargetInfoLength,
    _Out_ PUNICODE_STRING NetbiosName,
    _Out_ PULONG TargetFlags,
    _Out_ PULONGLONG Timestamp)
{
    WCHAR Netbios[MAX_COMPUTERNAME_LENGTH + 1];
    WCHAR DnsHost[256];
    WCHAR DnsDomain[256];
    WCHAR DnsFull[256];
    DWORD Size;
    USHORT NetbiosLength;
    USHORT DnsDomainLength;
    USHORT DnsComputerLength;
    PCWSTR DnsDomainName;
    PCWSTR DnsComputerName;
    LARGE_INTEGER Now;
    ULONG Length;
    PUCHAR Out;
    NTSTATUS Status;

    *TargetInfo = NULL;
    *TargetInfoLength = 0;

    Size = ARRAYSIZE(Netbios);
    if (!GetComputerNameExW(ComputerNameNetBIOS, Netbios, &Size))
        return STATUS_INTERNAL_ERROR;

    Size = ARRAYSIZE(DnsHost);
    if (!GetComputerNameExW(ComputerNameDnsHostname, DnsHost, &Size) || DnsHost[0] == UNICODE_NULL)
        wcscpy(DnsHost, Netbios);

    Size = ARRAYSIZE(DnsDomain);
    if (!GetComputerNameExW(ComputerNameDnsDomain, DnsDomain, &Size))
        DnsDomain[0] = UNICODE_NULL;

    Size = ARRAYSIZE(DnsFull);
    if (!GetComputerNameExW(ComputerNameDnsFullyQualified, DnsFull, &Size))
        wcscpy(DnsFull, DnsHost);

    /* A workgroup machine names itself in every slot */
    if (DnsDomain[0] == UNICODE_NULL)
    {
        DnsDomainName = DnsHost;
        DnsComputerName = DnsHost;
    }
    else
    {
        DnsDomainName = DnsDomain;
        DnsComputerName = DnsFull;
    }

    NetbiosLength = (USHORT)(wcslen(Netbios) * sizeof(WCHAR));
    DnsDomainLength = (USHORT)(wcslen(DnsDomainName) * sizeof(WCHAR));
    DnsComputerLength = (USHORT)(wcslen(DnsComputerName) * sizeof(WCHAR));

    Length = 2 * (sizeof(NTLM_AV_PAIR) + NetbiosLength) +
             sizeof(NTLM_AV_PAIR) + DnsDomainLength +
             sizeof(NTLM_AV_PAIR) + DnsComputerLength +
             sizeof(NTLM_AV_PAIR) + sizeof(Now) +
             sizeof(NTLM_AV_PAIR);

    *TargetInfo = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Length);
    if (*TargetInfo == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    NtQuerySystemTime(&Now);
    *Timestamp = Now.QuadPart;

    Out = *TargetInfo;
    Out = NtlmPutAvPair(Out, NTLM_AV_NB_DOMAIN_NAME, Netbios, NetbiosLength);
    Out = NtlmPutAvPair(Out, NTLM_AV_NB_COMPUTER_NAME, Netbios, NetbiosLength);
    Out = NtlmPutAvPair(Out, NTLM_AV_DNS_DOMAIN_NAME, DnsDomainName, DnsDomainLength);
    Out = NtlmPutAvPair(Out, NTLM_AV_DNS_COMPUTER_NAME, DnsComputerName, DnsComputerLength);
    Out = NtlmPutAvPair(Out, NTLM_AV_TIMESTAMP, &Now, sizeof(Now));
    NtlmPutAvPair(Out, NTLM_AV_EOL, NULL, 0);

    *TargetInfoLength = Length;
    *TargetFlags = (DnsDomain[0] == UNICODE_NULL) ? NTLM_TARGET_TYPE_SERVER : NTLM_TARGET_TYPE_DOMAIN;

    Status = NtlmCopyString(NetbiosName, Netbios, NetbiosLength);
    if (!NT_SUCCESS(Status))
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, *TargetInfo);
        *TargetInfo = NULL;
    }

    return Status;
}


/**
 * @brief Answers a NEGOTIATE message with a CHALLENGE.
 */
static
NTSTATUS
NtlmServerNegotiate(
    _Inout_ PNTLM_CONTEXT Context,
    _In_reads_bytes_(Length) const UCHAR *Message,
    _In_ ULONG Length,
    _Inout_ PSecBufferDesc OutputBuffers)
{
    NTLM_NEGOTIATE Negotiate;
    NTLM_CHALLENGE Challenge;
    UNICODE_STRING Netbios = {0, 0, NULL};
    OEM_STRING OemName = {0, 0, NULL};
    PUCHAR TargetInfo = NULL;
    ULONG TargetInfoLength = 0;
    ULONG TargetFlags = 0;
    ULONG ClientFlags;
    ULONG Flags;
    ULONG Attributes;
    const VOID *TargetName;
    ULONG TargetNameLength;
    PUCHAR Reply = NULL;
    ULONG ReplyLength;
    NTSTATUS Status;

    /* The message ends before the version on older clients */
    if (!NtlmCheckHeader(Message, Length, FIELD_OFFSET(NTLM_NEGOTIATE, DomainName), NTLM_NEGOTIATE_MESSAGE))
        return SEC_E_INVALID_TOKEN;

    RtlZeroMemory(&Negotiate, sizeof(Negotiate));
    RtlCopyMemory(&Negotiate, Message, min(Length, sizeof(Negotiate)));
    ClientFlags = Negotiate.NegotiateFlags;

    Flags = NTLM_NEGOTIATE_VERSION | NTLM_NEGOTIATE_NTLM;
    Attributes = Context->ContextRequirements & NTLM_ASC_PASSTHROUGH;

    if (ClientFlags & NTLM_NEGOTIATE_EXTENDED_SESSIONSECURITY)
        Flags |= NTLM_NEGOTIATE_EXTENDED_SESSIONSECURITY;
    else if (ClientFlags & NTLM_NEGOTIATE_LM_KEY)
        Flags |= NTLM_NEGOTIATE_LM_KEY;

    if (ClientFlags & NTLM_NEGOTIATE_ALWAYS_SIGN)
        Flags |= NTLM_NEGOTIATE_ALWAYS_SIGN;

    if (ClientFlags & NTLM_NEGOTIATE_IDENTIFY)
    {
        Flags |= NTLM_NEGOTIATE_IDENTIFY;
        Attributes |= ASC_RET_IDENTIFY;
    }

    if (ClientFlags & NTLM_NEGOTIATE_UNICODE)
        Flags |= NTLM_NEGOTIATE_UNICODE;
    else if (ClientFlags & NTLM_NEGOTIATE_OEM)
        Flags |= NTLM_NEGOTIATE_OEM;
    else
        return SEC_E_INVALID_TOKEN;

    if (ClientFlags & NTLM_NEGOTIATE_SIGN)
    {
        Flags |= NTLM_NEGOTIATE_SIGN;
        Attributes |= ASC_RET_REPLAY_DETECT | ASC_RET_SEQUENCE_DETECT;
    }

    if (ClientFlags & NTLM_NEGOTIATE_SEAL)
    {
        Flags |= NTLM_NEGOTIATE_SEAL;
        Attributes |= ASC_RET_CONFIDENTIALITY;
    }

    Flags |= ClientFlags & (NTLM_NEGOTIATE_KEY_EXCH | NTLM_NEGOTIATE_56 |
                            NTLM_NEGOTIATE_128 | NTLM_NEGOTIATE_DATAGRAM);

    if (!NtlmMeetsMinimumSecurity(Flags, NtlmMinServerSec))
        return SEC_E_UNSUPPORTED_FUNCTION;

    if (NtlmInboundBlocked(Flags))
        return SEC_E_UNSUPPORTED_FUNCTION;

    Status = NtlmBuildTargetInfo(&TargetInfo, &TargetInfoLength, &Netbios, &TargetFlags, &Context->ChallengeTime);
    if (!NT_SUCCESS(Status))
        return Status;

    Flags |= TargetFlags | NTLM_NEGOTIATE_TARGET_INFO | NTLM_REQUEST_TARGET;

    if (Flags & NTLM_NEGOTIATE_UNICODE)
    {
        TargetName = Netbios.Buffer;
        TargetNameLength = Netbios.Length;
    }
    else
    {
        Status = RtlUpcaseUnicodeStringToOemString(&OemName, &Netbios, TRUE);
        if (!NT_SUCCESS(Status))
            goto Quit;
        TargetName = OemName.Buffer;
        TargetNameLength = OemName.Length;
    }

    Status = NtlmRandom(Context->ServerChallenge, sizeof(Context->ServerChallenge));
    if (!NT_SUCCESS(Status))
        goto Quit;

    ReplyLength = sizeof(Challenge) + TargetNameLength + TargetInfoLength;
    Reply = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, ReplyLength);
    if (Reply == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quit;
    }

    RtlZeroMemory(&Challenge, sizeof(Challenge));
    RtlCopyMemory(Challenge.Signature, NtlmSignature, sizeof(NtlmSignature));
    Challenge.MessageType = NTLM_CHALLENGE_MESSAGE;
    NtlmSetField(&Challenge.TargetName, TargetNameLength, sizeof(Challenge));
    Challenge.NegotiateFlags = Flags;
    RtlCopyMemory(Challenge.ServerChallenge, Context->ServerChallenge, sizeof(Challenge.ServerChallenge));
    NtlmSetField(&Challenge.TargetInfo, TargetInfoLength, sizeof(Challenge) + TargetNameLength);
    NtlmSetVersion(&Challenge.Version);

    RtlCopyMemory(Reply, &Challenge, sizeof(Challenge));
    RtlCopyMemory(Reply + sizeof(Challenge), TargetName, TargetNameLength);
    RtlCopyMemory(Reply + sizeof(Challenge) + TargetNameLength, TargetInfo, TargetInfoLength);

    /* Both messages feed the MIC of the AUTHENTICATE message */
    Context->NegotiateMessage = NtlmDuplicateBlob(Message, Length);
    if (Context->NegotiateMessage == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quit;
    }
    Context->NegotiateLength = Length;

    Status = NtlmReturnToken(OutputBuffers, Reply, ReplyLength);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Context->ChallengeMessage = Reply;
    Context->ChallengeLength = ReplyLength;
    Reply = NULL;

    Context->NegotiateFlags = Flags;
    Context->ContextAttributes = Attributes;
    Context->State = NtlmStateChallengeSent;
    Status = SEC_I_CONTINUE_NEEDED;

Quit:
    if (Reply != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Reply);
    if (TargetInfo != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, TargetInfo);
    if (OemName.Buffer != NULL)
        RtlFreeOemString(&OemName);
    NtlmFreeString(&Netbios);
    return Status;
}


/**
 * @brief Checks that an NTLMv2 client blob echoes our CHALLENGE.
 *
 * The timestamp must be the one we sent. The NetBIOS names must come back
 * unchanged, the DNS names may be dropped but not altered.
 */
static
NTSTATUS
NtlmCheckEchoedPairs(
    _In_ PNTLM_CONTEXT Context,
    _In_reads_bytes_(Length) const UCHAR *Pairs,
    _In_ ULONG Length)
{
    static const USHORT EchoedIds[] = {NTLM_AV_NB_COMPUTER_NAME, NTLM_AV_NB_DOMAIN_NAME,
                                       NTLM_AV_DNS_COMPUTER_NAME, NTLM_AV_DNS_DOMAIN_NAME,
                                       NTLM_AV_DNS_TREE_NAME};
    NTLM_CHALLENGE Challenge;
    const UCHAR *TargetInfo;
    ULONG TargetInfoLength;
    const UCHAR *Ours;
    const UCHAR *Theirs;
    USHORT OursLength;
    USHORT TheirsLength;
    ULONGLONG Timestamp;
    ULONG Index;

    if (!NtlmFindAvPair(Pairs, Length, NTLM_AV_TIMESTAMP, &Theirs, &TheirsLength) ||
        TheirsLength != sizeof(Timestamp))
    {
        return SEC_E_INVALID_TOKEN;
    }

    RtlCopyMemory(&Timestamp, Theirs, sizeof(Timestamp));
    if (Timestamp != Context->ChallengeTime)
        return SEC_E_INVALID_TOKEN;

    if (Context->ChallengeMessage == NULL || Context->ChallengeLength < sizeof(Challenge))
        return SEC_E_INVALID_TOKEN;

    RtlCopyMemory(&Challenge, Context->ChallengeMessage, sizeof(Challenge));
    if (!(Challenge.NegotiateFlags & NTLM_NEGOTIATE_TARGET_INFO) ||
        !NtlmGetField(Context->ChallengeMessage, Context->ChallengeLength, Challenge.TargetInfo,
                      &TargetInfo, &TargetInfoLength))
    {
        return SEC_E_INVALID_TOKEN;
    }

    for (Index = 0; Index < ARRAYSIZE(EchoedIds); Index++)
    {
        if (!NtlmFindAvPair(Pairs, Length, EchoedIds[Index], &Theirs, &TheirsLength))
        {
            /* Only the NetBIOS names have to come back */
            if (EchoedIds[Index] == NTLM_AV_NB_COMPUTER_NAME || EchoedIds[Index] == NTLM_AV_NB_DOMAIN_NAME)
                return SEC_E_INVALID_TOKEN;
            continue;
        }

        if (TargetInfo == NULL ||
            !NtlmFindAvPair(TargetInfo, TargetInfoLength, EchoedIds[Index], &Ours, &OursLength) ||
            OursLength != TheirsLength ||
            RtlCompareMemory(Ours, Theirs, OursLength) != OursLength)
        {
            return SEC_E_INVALID_TOKEN;
        }
    }

    return STATUS_SUCCESS;
}


/* Sets the context names of a null session to the anonymous account */
static
VOID
NtlmNameAnonymousContext(
    _Inout_ PNTLM_CONTEXT Context)
{
    SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
    UCHAR SidBuffer[SECURITY_MAX_SID_SIZE];
    PSID AnonymousSid = (PSID)SidBuffer;
    LSAPR_SID_INFORMATION SidInfo;
    LSAPR_SID_ENUM_BUFFER SidList;
    PLSAPR_REFERENCED_DOMAIN_LIST Domains = NULL;
    PLSAPR_TRANSLATED_NAMES Names;
    LSAPR_HANDLE Policy = NULL;
    ULONG MappedCount = 0;
    LONG DomainIndex;
    NTSTATUS Status;

    /* A failed lookup leaves the name empty */
    NtlmFreeString(&Context->UserName);
    NtlmFreeString(&Context->DomainName);

    RtlInitializeSid(AnonymousSid, &NtAuthority, 1);
    *RtlSubAuthoritySid(AnonymousSid, 0) = SECURITY_ANONYMOUS_LOGON_RID;

    Names = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Names));
    if (Names == NULL)
        return;

    Status = LsaIOpenPolicyTrusted(&Policy);
    if (NT_SUCCESS(Status))
    {
        SidInfo.Sid = (PRPC_SID)AnonymousSid;
        SidList.Entries = 1;
        SidList.SidInfo = &SidInfo;
        Status = LsarLookupSids(Policy, &SidList, &Domains, Names, LsapLookupWksta, &MappedCount);
        LsarClose(&Policy);
    }

    if (NT_SUCCESS(Status) && Names->Entries == 1 && Names->Names != NULL)
    {
        NtlmCopyString(&Context->UserName, Names->Names[0].Name.Buffer, Names->Names[0].Name.Length);

        DomainIndex = Names->Names[0].DomainIndex;
        if (Domains != NULL && DomainIndex >= 0 && (ULONG)DomainIndex < Domains->Entries)
        {
            NtlmCopyString(&Context->DomainName,
                           Domains->Domains[DomainIndex].Name.Buffer,
                           Domains->Domains[DomainIndex].Name.Length);
        }
    }

    LsaIFree_LSAPR_TRANSLATED_NAMES(Names);
    LsaIFree_LSAPR_REFERENCED_DOMAIN_LIST(Domains);
}


/* Releases token information a logon returned but CreateTokenEx never took */
static
VOID
NtlmFreeTokenInformation(
    _In_ LSA_TOKEN_INFORMATION_TYPE Type,
    _In_ PVOID Information)
{
    PLSA_TOKEN_INFORMATION_V1 Info = Information;
    ULONG Index;

    if (Type != LsaTokenInformationV1)
    {
        DispatchTable.FreeLsaHeap(Information);
        return;
    }

    if (Info->User.User.Sid != NULL)
        DispatchTable.FreeLsaHeap(Info->User.User.Sid);
    if (Info->PrimaryGroup.PrimaryGroup != NULL)
        DispatchTable.FreeLsaHeap(Info->PrimaryGroup.PrimaryGroup);
    if (Info->Privileges != NULL)
        DispatchTable.FreeLsaHeap(Info->Privileges);
    if (Info->Owner.Owner != NULL)
        DispatchTable.FreeLsaHeap(Info->Owner.Owner);
    if (Info->DefaultDacl.DefaultDacl != NULL)
        DispatchTable.FreeLsaHeap(Info->DefaultDacl.DefaultDacl);

    if (Info->Groups != NULL)
    {
        for (Index = 0; Index < Info->Groups->GroupCount; Index++)
        {
            if (Info->Groups->Groups[Index].Sid != NULL)
                DispatchTable.FreeLsaHeap(Info->Groups->Groups[Index].Sid);
        }
        DispatchTable.FreeLsaHeap(Info->Groups);
    }

    DispatchTable.FreeLsaHeap(Info);
}


static
VOID
NtlmFreeLogonString(
    _In_opt_ PUNICODE_STRING String)
{
    if (String == NULL)
        return;

    if (String->Buffer != NULL)
        DispatchTable.FreeLsaHeap(String->Buffer);
    DispatchTable.FreeLsaHeap(String);
}


/**
 * @brief Validates the AUTHENTICATE message and builds the network logon token.
 */
static
NTSTATUS
NtlmServerAuthenticate(
    _Inout_ PNTLM_CONTEXT Context,
    _In_reads_bytes_(Length) const UCHAR *Message,
    _In_ ULONG Length,
    _In_ ULONG ContextRequirements,
    _In_opt_ PSecBuffer Bindings)
{
    NTLM_AUTHENTICATE Auth;
    const UCHAR *LmResponse;
    const UCHAR *NtResponse;
    const UCHAR *Domain;
    const UCHAR *User;
    const UCHAR *Workstation;
    const UCHAR *EncryptedKey;
    ULONG LmLength, NtLength, DomainLength, UserLength, WorkstationLength, EncryptedKeyLength;
    BOOLEAN Unicode;
    UNICODE_STRING DomainName = {0, 0, NULL};
    UNICODE_STRING UserName = {0, 0, NULL};
    UNICODE_STRING WorkstationName = {0, 0, NULL};
    PMSV1_0_LM20_LOGON Logon = NULL;
    ULONG LogonSize;
    PUCHAR Cursor;
    PMSV1_0_LM20_LOGON_PROFILE Profile = NULL;
    ULONG ProfileSize = 0;
    LUID LogonId = {0, 0};
    NTSTATUS SubStatus = STATUS_SUCCESS;
    LSA_TOKEN_INFORMATION_TYPE TokenInfoType = LsaTokenInformationNull;
    PVOID TokenInfo = NULL;
    PUNICODE_STRING AccountName = NULL;
    PUNICODE_STRING Authority = NULL;
    PUNICODE_STRING MachineName = NULL;
    SECPKG_PRIMARY_CRED PrimaryCred;
    PSECPKG_SUPPLEMENTAL_CRED_ARRAY SupplementalCreds = NULL;
    TOKEN_SOURCE TokenSource;
    HANDLE Token = NULL;
    UCHAR KeyExchangeKey[NTLM_HASH_LENGTH];
    UCHAR Mic[NTLM_HASH_LENGTH];
    NTLM_HMAC_MD5 Hmac;
    NTLM_RC4 Rc4;
    PUCHAR AuthCopy = NULL;
    ULONG SupplementalFlags = 0;
    ULONG Flags;
    NTLM_CLIENT_BLOB Blob;
    const UCHAR *Pairs = NULL;
    ULONG PairsLength = 0;
    ULONG AvFlags = 0;
    const UCHAR *ClientHash = NULL;
    USHORT ClientHashLength = 0;
    BOOLEAN HasBindingPair = FALSE;
    const UCHAR *Target = NULL;
    USHORT TargetLength = 0;
    BOOLEAN HasTargetPair = FALSE;
    BOOLEAN Anonymous;
    BOOLEAN LoggedOn = FALSE;
    NTSTATUS Status;

    if (!NtlmCheckHeader(Message, Length, FIELD_OFFSET(NTLM_AUTHENTICATE, Mic), NTLM_AUTHENTICATE_MESSAGE))
        return SEC_E_INVALID_TOKEN;

    RtlZeroMemory(&Auth, sizeof(Auth));
    RtlCopyMemory(&Auth, Message, min(Length, sizeof(Auth)));

    if (!NtlmGetField(Message, Length, Auth.LmChallengeResponse, &LmResponse, &LmLength) ||
        !NtlmGetField(Message, Length, Auth.NtChallengeResponse, &NtResponse, &NtLength) ||
        !NtlmGetField(Message, Length, Auth.DomainName, &Domain, &DomainLength) ||
        !NtlmGetField(Message, Length, Auth.UserName, &User, &UserLength) ||
        !NtlmGetField(Message, Length, Auth.Workstation, &Workstation, &WorkstationLength) ||
        !NtlmGetField(Message, Length, Auth.EncryptedRandomSessionKey, &EncryptedKey, &EncryptedKeyLength))
    {
        return SEC_E_INVALID_TOKEN;
    }

    /* The client may turn down what the challenge offered, never add to it */
    Flags = Context->NegotiateFlags;
    if (Auth.NegotiateFlags != 0)
        Flags &= Auth.NegotiateFlags | ~NTLM_DROPPABLE_FLAGS;

    Unicode = (Flags & NTLM_NEGOTIATE_UNICODE) != 0;

    if (NtlmInboundBlocked(Flags))
        return SEC_E_UNSUPPORTED_FUNCTION;

    /* No name and no response, or a lone zero byte for LM, is a null session */
    Anonymous = (UserLength == 0 && NtLength == 0 &&
                 (LmLength == 0 || (LmLength == 1 && LmResponse[0] == 0)));

    if (NtLength >= NTLM_V2_PAIRS_OFFSET)
    {
        RtlCopyMemory(&Blob, NtResponse + NTLM_HASH_LENGTH, sizeof(Blob));
        if (Blob.RespType > 1 || Blob.HiRespType == 0 || NtLength < NTLM_V2_MINIMUM_LENGTH)
            return SEC_E_INVALID_TOKEN;

        Pairs = NtResponse + NTLM_V2_PAIRS_OFFSET;
        PairsLength = NtLength - NTLM_V2_MINIMUM_LENGTH;

        Status = NtlmCheckEchoedPairs(Context, Pairs, PairsLength);
        if (!NT_SUCCESS(Status))
            return Status;

        AvFlags = NtlmGetAvFlags(Pairs, PairsLength);
        HasBindingPair = NtlmFindAvPair(Pairs, PairsLength, NTLM_AV_CHANNEL_BINDINGS, &ClientHash, &ClientHashLength);
        HasTargetPair = NtlmFindAvPair(Pairs, PairsLength, NTLM_AV_TARGET_NAME, &Target, &TargetLength);
    }

    if (!Anonymous)
    {
        Status = NtlmVerifyBindings(Bindings,
                                    ContextRequirements,
                                    HasBindingPair,
                                    ClientHash,
                                    HasBindingPair ? ClientHashLength : 0);
        if (!NT_SUCCESS(Status))
            return Status;

        /* The name the client aimed at, blank when it could not vouch for it */
        if (HasTargetPair)
        {
            if (AvFlags & NTLM_AV_FLAG_UNTRUSTED_SPN)
                TargetLength = 0;

            Status = NtlmCopyString(&Context->ClientTarget, Target, TargetLength & ~1);
            if (!NT_SUCCESS(Status))
                return Status;
            Context->HasClientTarget = TRUE;
        }
    }

    /* The client flags tell whether the AUTHENTICATE message carries a MIC */
    if (AvFlags & NTLM_AV_FLAG_MIC_PRESENT)
    {
        if (Length < sizeof(NTLM_AUTHENTICATE))
            return SEC_E_INVALID_TOKEN;
        Context->HasMic = TRUE;
    }

    Status = NtlmCaptureMessageString(Domain, DomainLength, Unicode, &DomainName);
    if (NT_SUCCESS(Status))
        Status = NtlmCaptureMessageString(User, UserLength, Unicode, &UserName);
    if (NT_SUCCESS(Status))
        Status = NtlmCaptureMessageString(Workstation, WorkstationLength, Unicode, &WorkstationName);
    if (!NT_SUCCESS(Status))
    {
        Status = (Status == STATUS_INVALID_PARAMETER) ? SEC_E_INVALID_TOKEN : Status;
        goto Quit;
    }

    /* Submit buffer for the network logon, strings follow the header */
    LogonSize = sizeof(*Logon) + DomainName.Length + UserName.Length + WorkstationName.Length + NtLength + LmLength;
    Logon = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, LogonSize);
    if (Logon == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quit;
    }

    Logon->MessageType = MsV1_0NetworkLogon;
    Cursor = (PUCHAR)(Logon + 1);

    Logon->LogonDomainName.Buffer = (PWSTR)Cursor;
    Logon->LogonDomainName.Length = DomainName.Length;
    Logon->LogonDomainName.MaximumLength = DomainName.Length;
    RtlCopyMemory(Cursor, DomainName.Buffer, DomainName.Length);
    Cursor += DomainName.Length;

    Logon->UserName.Buffer = (PWSTR)Cursor;
    Logon->UserName.Length = UserName.Length;
    Logon->UserName.MaximumLength = UserName.Length;
    RtlCopyMemory(Cursor, UserName.Buffer, UserName.Length);
    Cursor += UserName.Length;

    Logon->Workstation.Buffer = (PWSTR)Cursor;
    Logon->Workstation.Length = WorkstationName.Length;
    Logon->Workstation.MaximumLength = WorkstationName.Length;
    RtlCopyMemory(Cursor, WorkstationName.Buffer, WorkstationName.Length);
    Cursor += WorkstationName.Length;

    RtlCopyMemory(Logon->ChallengeToClient, Context->ServerChallenge, sizeof(Logon->ChallengeToClient));

    Logon->CaseSensitiveChallengeResponse.Buffer = (PCHAR)Cursor;
    Logon->CaseSensitiveChallengeResponse.Length = (USHORT)NtLength;
    Logon->CaseSensitiveChallengeResponse.MaximumLength = (USHORT)NtLength;
    if (NtLength != 0)
        RtlCopyMemory(Cursor, NtResponse, NtLength);
    Cursor += NtLength;

    Logon->CaseInsensitiveChallengeResponse.Buffer = (PCHAR)Cursor;
    Logon->CaseInsensitiveChallengeResponse.Length = (USHORT)LmLength;
    Logon->CaseInsensitiveChallengeResponse.MaximumLength = (USHORT)LmLength;
    if (LmLength != 0)
        RtlCopyMemory(Cursor, LmResponse, LmLength);

    Logon->ParameterControl = MSV1_0_ALLOW_SERVER_TRUST_ACCOUNT |
                              MSV1_0_RETURN_PASSWORD_EXPIRY |
                              MSV1_0_ALLOW_FORCE_GUEST;
    if ((Flags & NTLM_NEGOTIATE_EXTENDED_SESSIONSECURITY) && LmLength >= MSV1_0_CHALLENGE_LENGTH)
        Logon->ParameterControl |= MSV1_0_USE_CLIENT_CHALLENGE;

    RtlZeroMemory(&PrimaryCred, sizeof(PrimaryCred));

    Status = LsaApLogonUserEx2((PLSA_CLIENT_REQUEST)INVALID_HANDLE_VALUE,
                               Network,
                               Logon,
                               Logon,
                               LogonSize,
                               (PVOID*)&Profile,
                               &ProfileSize,
                               &LogonId,
                               &SubStatus,
                               &TokenInfoType,
                               &TokenInfo,
                               &AccountName,
                               &Authority,
                               &MachineName,
                               &PrimaryCred,
                               &SupplementalCreds);
    if (!NT_SUCCESS(Status))
    {
        TRACE("Network logon of %wZ failed 0x%08lx/0x%08lx\n", &UserName, Status, SubStatus);
        goto Quit;
    }
    LoggedOn = TRUE;

    if (Profile == NULL || ProfileSize < sizeof(*Profile))
    {
        Status = STATUS_INTERNAL_ERROR;
        goto Quit;
    }

    /* NTLMv2 and extended session security use the user session key directly */
    RtlCopyMemory(KeyExchangeKey, Profile->UserSessionKey, sizeof(KeyExchangeKey));

    if ((Flags & NTLM_NEGOTIATE_KEY_EXCH) && EncryptedKeyLength == NTLM_HASH_LENGTH)
    {
        RtlCopyMemory(Context->SessionKey, EncryptedKey, sizeof(Context->SessionKey));
        NtlmRc4Init(&Rc4, KeyExchangeKey, sizeof(KeyExchangeKey));
        NtlmRc4(&Rc4, Context->SessionKey, sizeof(Context->SessionKey));
        RtlSecureZeroMemory(&Rc4, sizeof(Rc4));
    }
    else
    {
        Flags &= ~NTLM_NEGOTIATE_KEY_EXCH;
        RtlCopyMemory(Context->SessionKey, KeyExchangeKey, sizeof(Context->SessionKey));
    }
    RtlSecureZeroMemory(KeyExchangeKey, sizeof(KeyExchangeKey));

    if (Context->HasMic)
    {
        AuthCopy = NtlmDuplicateBlob(Message, Length);
        if (AuthCopy == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Quit;
        }
        RtlZeroMemory(AuthCopy + FIELD_OFFSET(NTLM_AUTHENTICATE, Mic), sizeof(Auth.Mic));

        NtlmHmacMd5Init(&Hmac, Context->SessionKey, sizeof(Context->SessionKey));
        NtlmHmacMd5Update(&Hmac, Context->NegotiateMessage, Context->NegotiateLength);
        NtlmHmacMd5Update(&Hmac, Context->ChallengeMessage, Context->ChallengeLength);
        NtlmHmacMd5Update(&Hmac, AuthCopy, Length);
        NtlmHmacMd5Final(&Hmac, Mic);

        if (RtlCompareMemory(Mic, Auth.Mic, sizeof(Mic)) != sizeof(Mic))
        {
            ERR("AUTHENTICATE MIC mismatch for %wZ\n", &UserName);
            Status = SEC_E_INVALID_TOKEN;
            goto Quit;
        }
    }

    /* The context owns the names reported back through NAMES */
    Status = NtlmCopyString(&Context->UserName,
                            AccountName ? AccountName->Buffer : UserName.Buffer,
                            AccountName ? AccountName->Length : UserName.Length);
    if (NT_SUCCESS(Status))
    {
        Status = NtlmCopyString(&Context->DomainName,
                                Profile->LogonDomainName.Buffer,
                                Profile->LogonDomainName.Length);
    }
    if (!NT_SUCCESS(Status))
        goto Quit;

    PrimaryCred.LogonId = LogonId;
    PrimaryCred.DownlevelName = Context->UserName;
    PrimaryCred.DomainName = Context->DomainName;

    RtlCopyMemory(TokenSource.SourceName, "NtLmSsp ", sizeof(TokenSource.SourceName));
    NtAllocateLocallyUniqueId(&TokenSource.SourceIdentifier);

    /* CreateTokenEx owns the token information from here on */
    Status = LsaFunctions->CreateTokenEx(&LogonId,
                                         &TokenSource,
                                         Network,
                                         (Flags & NTLM_NEGOTIATE_IDENTIFY) ? SecurityIdentification : SecurityImpersonation,
                                         TokenInfoType,
                                         TokenInfo,
                                         NULL,
                                         &WorkstationName,
                                         NULL,
                                         &PrimaryCred,
                                         SecSessionPrimaryCred,
                                         &Token,
                                         &SubStatus);
    TokenInfo = NULL;
    if (!NT_SUCCESS(Status))
    {
        ERR("CreateTokenEx failed 0x%08lx\n", Status);
        goto Quit;
    }

    Status = LsaISetSupplementalTokenInfo(&Token, NULL, &SupplementalFlags);
    if (!NT_SUCCESS(Status))
    {
        ERR("LsaISetSupplementalTokenInfo failed 0x%08lx\n", Status);
        goto Quit;
    }

    Context->Token = Token;
    Token = NULL;

    if (TokenInfoType == LsaTokenInformationNull)
    {
        Flags |= NTLM_NEGOTIATE_ANONYMOUS;
        Context->ContextAttributes |= ASC_RET_NULL_SESSION;
        NtlmNameAnonymousContext(Context);
    }

    Context->NegotiateFlags = Flags;

    if (Flags & NTLM_NEGOTIATE_SIGN)
        Context->ContextAttributes |= ASC_RET_INTEGRITY;
    if (Profile->UserFlags & LOGON_GUEST)
        TRACE("%wZ logged on as guest\n", &UserName);

    LoggedOn = FALSE;
    Status = STATUS_SUCCESS;

Quit:
    if (Token != NULL)
        NtClose(Token);

    if (LoggedOn)
        LsaFunctions->DeleteLogonSession(&LogonId);

    if (TokenInfo != NULL)
        NtlmFreeTokenInformation(TokenInfoType, TokenInfo);

    if (Profile != NULL)
    {
        RtlSecureZeroMemory(Profile, ProfileSize);
        NtlmFree(Profile, false);
    }

    NtlmFreeLogonString(AccountName);
    NtlmFreeLogonString(Authority);
    NtlmFreeLogonString(MachineName);
    if (SupplementalCreds != NULL)
        DispatchTable.FreeLsaHeap(SupplementalCreds);

    if (AuthCopy != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, AuthCopy);

    if (Logon != NULL)
    {
        RtlSecureZeroMemory(Logon, LogonSize);
        RtlFreeHeap(RtlGetProcessHeap(), 0, Logon);
    }

    NtlmFreeString(&DomainName);
    NtlmFreeString(&UserName);
    NtlmFreeString(&WorkstationName);
    return Status;
}


/* CLIENT *******************************************************************/

static
NTSTATUS
NtlmClientNegotiate(
    _Inout_ PNTLM_CONTEXT Context,
    _Inout_ PSecBufferDesc OutputBuffers)
{
    NTLM_NEGOTIATE Negotiate;
    ULONG Flags = NTLM_CLIENT_FLAGS;
    NTSTATUS Status;

    if (Context->ContextRequirements & ISC_REQ_CONFIDENTIALITY)
        Flags |= NTLM_NEGOTIATE_SEAL;
    if (Context->ContextRequirements & ISC_REQ_IDENTIFY)
        Flags |= NTLM_NEGOTIATE_IDENTIFY;
    if (Context->ContextRequirements & ISC_REQ_DATAGRAM)
        Flags |= NTLM_NEGOTIATE_DATAGRAM;

    RtlZeroMemory(&Negotiate, sizeof(Negotiate));
    RtlCopyMemory(Negotiate.Signature, NtlmSignature, sizeof(NtlmSignature));
    Negotiate.MessageType = NTLM_NEGOTIATE_MESSAGE;
    Negotiate.NegotiateFlags = Flags;
    NtlmSetField(&Negotiate.DomainName, 0, sizeof(Negotiate));
    NtlmSetField(&Negotiate.Workstation, 0, sizeof(Negotiate));
    NtlmSetVersion(&Negotiate.Version);

    Context->NegotiateMessage = NtlmDuplicateBlob(&Negotiate, sizeof(Negotiate));
    if (Context->NegotiateMessage == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    Context->NegotiateLength = sizeof(Negotiate);

    Status = NtlmReturnToken(OutputBuffers, &Negotiate, sizeof(Negotiate));
    if (!NT_SUCCESS(Status))
        return Status;

    Context->NegotiateFlags = Flags;
    Context->State = NtlmStateNegotiateSent;
    return SEC_I_CONTINUE_NEEDED;
}


/**
 * @brief Answers a CHALLENGE with an NTLMv2 AUTHENTICATE message.
 */
static
NTSTATUS
NtlmClientAuthenticate(
    _Inout_ PNTLM_CONTEXT Context,
    _In_reads_bytes_(Length) const UCHAR *Message,
    _In_ ULONG Length,
    _In_opt_ PUNICODE_STRING TargetName,
    _In_opt_ PSecBuffer Bindings,
    _Inout_ PSecBufferDesc OutputBuffers)
{
    PNTLM_CREDENTIAL Credential = Context->Credential;
    NTLM_CHALLENGE Challenge;
    NTLM_AUTHENTICATE Auth;
    NTLM_CLIENT_BLOB Blob;
    const UCHAR *TargetInfo;
    ULONG TargetInfoLength;
    const UCHAR *Timestamp = NULL;
    USHORT TimestampLength = 0;
    WCHAR Workstation[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD WorkstationChars = ARRAYSIZE(Workstation);
    ULONG WorkstationLength;
    UCHAR ResponseKey[NTLM_HASH_LENGTH];
    UCHAR Proof[NTLM_HASH_LENGTH];
    UCHAR BaseKey[NTLM_HASH_LENGTH];
    UCHAR EncryptedKey[NTLM_HASH_LENGTH];
    UCHAR LmResponse[24];
    UCHAR BindingsHash[NTLM_HASH_LENGTH];
    SEC_CHANNEL_BINDINGS Layout;
    BOOLEAN Audit;
    BOOLEAN Suppress = FALSE;
    USHORT TargetLength = 0;
    const UCHAR *FlagsValue;
    USHORT FlagsLength;
    ULONG AvFlags = 0;
    BOOLEAN AddFlags = FALSE;
    PUCHAR NtResponse = NULL;
    ULONG NtLength;
    ULONG PairsLength;
    PUCHAR Reply = NULL;
    ULONG ReplyLength;
    ULONG Offset;
    PUCHAR Out;
    NTLM_HMAC_MD5 Hmac;
    NTLM_RC4 Rc4;
    NTSTATUS Status;

    if (!NtlmCheckHeader(Message, Length, FIELD_OFFSET(NTLM_CHALLENGE, TargetInfo), NTLM_CHALLENGE_MESSAGE))
        return SEC_E_INVALID_TOKEN;

    RtlZeroMemory(&Challenge, sizeof(Challenge));
    RtlCopyMemory(&Challenge, Message, min(Length, sizeof(Challenge)));

    TargetInfo = NULL;
    TargetInfoLength = 0;
    if ((Challenge.NegotiateFlags & NTLM_NEGOTIATE_TARGET_INFO) &&
        Length >= FIELD_OFFSET(NTLM_CHALLENGE, Version) &&
        !NtlmGetField(Message, Length, Challenge.TargetInfo, &TargetInfo, &TargetInfoLength))
    {
        return SEC_E_INVALID_TOKEN;
    }

    if (!(Challenge.NegotiateFlags & NTLM_NEGOTIATE_UNICODE))
        return SEC_E_UNSUPPORTED_FUNCTION;

    Context->NegotiateFlags &= Challenge.NegotiateFlags | ~NTLM_DROPPABLE_FLAGS;
    Context->NegotiateFlags &= ~NTLM_NEGOTIATE_OEM;

    if (!NtlmMeetsMinimumSecurity(Context->NegotiateFlags, NtlmMinClientSec))
        return SEC_E_UNSUPPORTED_FUNCTION;

    RtlCopyMemory(Context->ServerChallenge, Challenge.ServerChallenge, sizeof(Context->ServerChallenge));

    if (TargetInfo != NULL)
        NtlmFindAvPair(TargetInfo, TargetInfoLength, NTLM_AV_TIMESTAMP, &Timestamp, &TimestampLength);
    Context->HasMic = (Timestamp != NULL && TimestampLength == sizeof(ULONGLONG));

    if (!GetComputerNameW(Workstation, &WorkstationChars))
        Workstation[0] = UNICODE_NULL;
    WorkstationLength = (ULONG)wcslen(Workstation) * sizeof(WCHAR);

    /* Client blob: header, the server's pairs, our pairs, terminator */
    RtlZeroMemory(&Blob, sizeof(Blob));
    Blob.RespType = 1;
    Blob.HiRespType = 1;
    if (Context->HasMic)
        RtlCopyMemory(&Blob.TimeStamp, Timestamp, sizeof(Blob.TimeStamp));
    else
        NtQuerySystemTime((PLARGE_INTEGER)&Blob.TimeStamp);

    Status = NtlmRandom(Blob.ClientChallenge, sizeof(Blob.ClientChallenge));
    if (!NT_SUCCESS(Status))
        return Status;

    /* Copy the server's pairs up to the terminator */
    PairsLength = 0;
    while (TargetInfo != NULL && PairsLength + sizeof(NTLM_AV_PAIR) <= TargetInfoLength)
    {
        NTLM_AV_PAIR Pair;

        RtlCopyMemory(&Pair, TargetInfo + PairsLength, sizeof(Pair));
        if (Pair.AvId == NTLM_AV_EOL || Pair.AvLen > TargetInfoLength - PairsLength - sizeof(Pair))
            break;
        PairsLength += sizeof(Pair) + Pair.AvLen;
    }

    /* With no bindings passed the policy may keep the EPA pairs out entirely */
    RtlZeroMemory(BindingsHash, sizeof(BindingsHash));
    if (Bindings != NULL)
    {
        Status = NtlmReadBindings(Bindings->pvBuffer, Bindings->cbBuffer, &Layout, &Audit);
        if (!NT_SUCCESS(Status))
            return Status;
        NtlmHashBindings(Bindings->pvBuffer, &Layout, BindingsHash);
    }
    else
    {
        Suppress = NtlmReadRegistryValue(NTLM_LSA_KEY, L"SuppressExtendedProtection", 0) & 1;
    }

    if (TargetName != NULL)
        TargetLength = TargetName->Length & ~1;

    /* Room for the pairs, a flags pair, the bindings and target pairs, EOL and the trailer */
    NtLength = NTLM_V2_PAIRS_OFFSET + PairsLength +
               sizeof(NTLM_AV_PAIR) + sizeof(AvFlags) +
               sizeof(NTLM_AV_PAIR) + sizeof(BindingsHash) +
               sizeof(NTLM_AV_PAIR) + TargetLength +
               sizeof(NTLM_AV_PAIR) + sizeof(ULONG);
    if (NtLength > MAXUSHORT)
        return STATUS_NOT_SUPPORTED;

    NtResponse = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, NtLength);
    if (NtResponse == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Out = NtResponse + NTLM_HASH_LENGTH;
    RtlCopyMemory(Out, &Blob, sizeof(Blob));
    Out += sizeof(Blob);
    if (PairsLength != 0)
    {
        RtlCopyMemory(Out, TargetInfo, PairsLength);
        Out += PairsLength;
    }

    /* Flags the server put in its own list are updated in place */
    if (NtlmFindAvPair(NtResponse + NTLM_V2_PAIRS_OFFSET, PairsLength, NTLM_AV_FLAGS, &FlagsValue, &FlagsLength) &&
        FlagsLength == sizeof(AvFlags))
    {
        RtlCopyMemory(&AvFlags, FlagsValue, sizeof(AvFlags));
    }
    else
    {
        AddFlags = TRUE;
    }

    if (Context->HasMic)
        AvFlags |= NTLM_AV_FLAG_MIC_PRESENT;
    if (!Suppress && (Context->ContextRequirements & ISC_REQ_UNVERIFIED_TARGET_NAME))
        AvFlags |= NTLM_AV_FLAG_UNTRUSTED_SPN;

    if (AddFlags)
    {
        if (AvFlags != 0)
            Out = NtlmPutAvPair(Out, NTLM_AV_FLAGS, &AvFlags, sizeof(AvFlags));
    }
    else
    {
        NtlmSetAvFlags(NtResponse + NTLM_V2_PAIRS_OFFSET, PairsLength, AvFlags);
    }

    if (!Suppress)
    {
        Out = NtlmPutAvPair(Out, NTLM_AV_CHANNEL_BINDINGS, BindingsHash, sizeof(BindingsHash));
        Out = NtlmPutAvPair(Out, NTLM_AV_TARGET_NAME, TargetName ? TargetName->Buffer : NULL, TargetLength);
    }

    Out = NtlmPutAvPair(Out, NTLM_AV_EOL, NULL, 0);
    NtLength = (ULONG)(Out - NtResponse) + sizeof(ULONG);

    Status = NtlmComputeResponseKeyV2(Credential->NtHash, &Credential->UserName, &Credential->DomainName, ResponseKey);
    if (!NT_SUCCESS(Status))
        goto Quit;

    NtlmHmacMd5Init(&Hmac, ResponseKey, sizeof(ResponseKey));
    NtlmHmacMd5Update(&Hmac, Context->ServerChallenge, sizeof(Context->ServerChallenge));
    NtlmHmacMd5Update(&Hmac, NtResponse + NTLM_HASH_LENGTH, NtLength - NTLM_HASH_LENGTH);
    NtlmHmacMd5Final(&Hmac, Proof);
    RtlCopyMemory(NtResponse, Proof, sizeof(Proof));

    NtlmHmacMd5(ResponseKey, sizeof(ResponseKey), Proof, sizeof(Proof), BaseKey);

    /* LMv2 is left empty once the server sends a timestamp */
    RtlZeroMemory(LmResponse, sizeof(LmResponse));
    if (!Context->HasMic)
    {
        NtlmHmacMd5Init(&Hmac, ResponseKey, sizeof(ResponseKey));
        NtlmHmacMd5Update(&Hmac, Context->ServerChallenge, sizeof(Context->ServerChallenge));
        NtlmHmacMd5Update(&Hmac, Blob.ClientChallenge, sizeof(Blob.ClientChallenge));
        NtlmHmacMd5Final(&Hmac, LmResponse);
        RtlCopyMemory(LmResponse + NTLM_HASH_LENGTH, Blob.ClientChallenge, sizeof(Blob.ClientChallenge));
    }

    if (Context->NegotiateFlags & NTLM_NEGOTIATE_KEY_EXCH)
    {
        Status = NtlmRandom(Context->SessionKey, sizeof(Context->SessionKey));
        if (!NT_SUCCESS(Status))
            goto Quit;

        RtlCopyMemory(EncryptedKey, Context->SessionKey, sizeof(EncryptedKey));
        NtlmRc4Init(&Rc4, BaseKey, sizeof(BaseKey));
        NtlmRc4(&Rc4, EncryptedKey, sizeof(EncryptedKey));
        RtlSecureZeroMemory(&Rc4, sizeof(Rc4));
    }
    else
    {
        RtlCopyMemory(Context->SessionKey, BaseKey, sizeof(Context->SessionKey));
    }

    ReplyLength = sizeof(Auth) + sizeof(LmResponse) + NtLength +
                  Credential->DomainName.Length + Credential->UserName.Length + WorkstationLength;
    if (Context->NegotiateFlags & NTLM_NEGOTIATE_KEY_EXCH)
        ReplyLength += sizeof(EncryptedKey);

    Reply = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, ReplyLength);
    if (Reply == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quit;
    }

    RtlZeroMemory(&Auth, sizeof(Auth));
    RtlCopyMemory(Auth.Signature, NtlmSignature, sizeof(NtlmSignature));
    Auth.MessageType = NTLM_AUTHENTICATE_MESSAGE;
    Auth.NegotiateFlags = Context->NegotiateFlags;
    NtlmSetVersion(&Auth.Version);

    Offset = sizeof(Auth);
    NtlmSetField(&Auth.DomainName, Credential->DomainName.Length, Offset);
    RtlCopyMemory(Reply + Offset, Credential->DomainName.Buffer, Credential->DomainName.Length);
    Offset += Credential->DomainName.Length;

    NtlmSetField(&Auth.UserName, Credential->UserName.Length, Offset);
    RtlCopyMemory(Reply + Offset, Credential->UserName.Buffer, Credential->UserName.Length);
    Offset += Credential->UserName.Length;

    NtlmSetField(&Auth.Workstation, WorkstationLength, Offset);
    RtlCopyMemory(Reply + Offset, Workstation, WorkstationLength);
    Offset += WorkstationLength;

    NtlmSetField(&Auth.LmChallengeResponse, sizeof(LmResponse), Offset);
    RtlCopyMemory(Reply + Offset, LmResponse, sizeof(LmResponse));
    Offset += sizeof(LmResponse);

    NtlmSetField(&Auth.NtChallengeResponse, NtLength, Offset);
    RtlCopyMemory(Reply + Offset, NtResponse, NtLength);
    Offset += NtLength;

    if (Context->NegotiateFlags & NTLM_NEGOTIATE_KEY_EXCH)
    {
        NtlmSetField(&Auth.EncryptedRandomSessionKey, sizeof(EncryptedKey), Offset);
        RtlCopyMemory(Reply + Offset, EncryptedKey, sizeof(EncryptedKey));
        Offset += sizeof(EncryptedKey);
    }
    else
    {
        NtlmSetField(&Auth.EncryptedRandomSessionKey, 0, Offset);
    }

    RtlCopyMemory(Reply, &Auth, sizeof(Auth));

    if (Context->HasMic)
    {
        NtlmHmacMd5Init(&Hmac, Context->SessionKey, sizeof(Context->SessionKey));
        NtlmHmacMd5Update(&Hmac, Context->NegotiateMessage, Context->NegotiateLength);
        NtlmHmacMd5Update(&Hmac, Message, Length);
        NtlmHmacMd5Update(&Hmac, Reply, ReplyLength);
        NtlmHmacMd5Final(&Hmac, Reply + FIELD_OFFSET(NTLM_AUTHENTICATE, Mic));
    }

    Status = NtlmReturnToken(OutputBuffers, Reply, ReplyLength);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Status = NtlmCopyString(&Context->UserName, Credential->UserName.Buffer, Credential->UserName.Length);
    if (NT_SUCCESS(Status))
        Status = NtlmCopyString(&Context->DomainName, Credential->DomainName.Buffer, Credential->DomainName.Length);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Context->ContextAttributes = ISC_RET_CONNECTION;
    if (Context->NegotiateFlags & NTLM_NEGOTIATE_SIGN)
        Context->ContextAttributes |= ISC_RET_INTEGRITY | ISC_RET_REPLAY_DETECT | ISC_RET_SEQUENCE_DETECT;
    if (Context->NegotiateFlags & NTLM_NEGOTIATE_SEAL)
        Context->ContextAttributes |= ISC_RET_CONFIDENTIALITY;
    if (Context->NegotiateFlags & NTLM_NEGOTIATE_IDENTIFY)
        Context->ContextAttributes |= ISC_RET_IDENTIFY;

    Status = STATUS_SUCCESS;

Quit:
    RtlSecureZeroMemory(ResponseKey, sizeof(ResponseKey));
    RtlSecureZeroMemory(BaseKey, sizeof(BaseKey));
    RtlSecureZeroMemory(&Hmac, sizeof(Hmac));
    if (Reply != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Reply);
    if (NtResponse != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, NtResponse);
    return Status;
}


/* PACKAGE FUNCTIONS ********************************************************/

NTSTATUS
NTAPI
SpInitialize(
    _In_ ULONG_PTR PackageId,
    _In_ PSECPKG_PARAMETERS Parameters,
    _In_ PLSA_SECPKG_FUNCTION_TABLE FunctionTable)
{
    TRACE("SpInitialize(0x%Ix, %p, %p)\n", PackageId, Parameters, FunctionTable);

    NtlmPackageId = PackageId;
    LsaFunctions = FunctionTable;
    NtlmMode = NtlmLsaMode;

    NtlmMinServerSec = NtlmReadRegistryValue(NTLM_MSV_KEY, L"NtlmMinServerSec", NTLM_NEGOTIATE_128);
    NtlmMinClientSec = NtlmReadRegistryValue(NTLM_MSV_KEY, L"NtlmMinClientSec", NTLM_NEGOTIATE_128);

    return STATUS_SUCCESS;
}


NTSTATUS
NTAPI
LsaSpShutDown(VOID)
{
    TRACE("LsaSpShutDown\n");
    return STATUS_SUCCESS;
}


/* MS doc says name must be SpAcceptCredentials! */
NTSTATUS
NTAPI
SpAcceptCredentials(
    _In_ SECURITY_LOGON_TYPE LogonType,
    _In_ PUNICODE_STRING AccountName,
    _In_ PSECPKG_PRIMARY_CRED PrimaryCredentials,
    _In_ PSECPKG_SUPPLEMENTAL_CRED SupplementalCredentials)
{
    TRACE("LsaSpAcceptCredentials(%li %wZ 0x%p 0x%p)\n",
          LogonType, AccountName, PrimaryCredentials, SupplementalCredentials);
    return STATUS_SUCCESS;
}


/* Reads an explicit identity from the caller's address space */
static
NTSTATUS
NtlmCaptureIdentity(
    _In_ PVOID ClientIdentity,
    _Inout_ PNTLM_CREDENTIAL Credential)
{
    SEC_WINNT_AUTH_IDENTITY_EXW IdentityEx;
    SEC_WINNT_AUTH_IDENTITY_W Identity;
    UNICODE_STRING Password = {0, 0, NULL};
    PVOID Strings[3];
    ULONG Lengths[3];
    PUNICODE_STRING Targets[3];
    ULONG Index;
    ULONG Multiplier;
    NTSTATUS Status;

    Status = LsaFunctions->CopyFromClientBuffer(NULL, sizeof(IdentityEx), &IdentityEx, ClientIdentity);
    if (!NT_SUCCESS(Status))
    {
        Status = LsaFunctions->CopyFromClientBuffer(NULL, sizeof(Identity), &Identity, ClientIdentity);
        if (!NT_SUCCESS(Status))
            return Status;
        IdentityEx.Version = 0;
    }

    if (IdentityEx.Version == SEC_WINNT_AUTH_IDENTITY_VERSION)
    {
        if (IdentityEx.Length < sizeof(IdentityEx))
            return SEC_E_INVALID_TOKEN;

        Identity.User = IdentityEx.User;
        Identity.UserLength = IdentityEx.UserLength;
        Identity.Domain = IdentityEx.Domain;
        Identity.DomainLength = IdentityEx.DomainLength;
        Identity.Password = IdentityEx.Password;
        Identity.PasswordLength = IdentityEx.PasswordLength;
        Identity.Flags = IdentityEx.Flags;
    }
    else
    {
        RtlCopyMemory(&Identity, &IdentityEx, sizeof(Identity));
    }

    if (Identity.Flags & SEC_WINNT_AUTH_IDENTITY_UNICODE)
        Multiplier = sizeof(WCHAR);
    else if (Identity.Flags & SEC_WINNT_AUTH_IDENTITY_ANSI)
        Multiplier = sizeof(CHAR);
    else
        return SEC_E_UNKNOWN_CREDENTIALS;

    Strings[0] = Identity.User;
    Strings[1] = Identity.Domain;
    Strings[2] = Identity.Password;
    Lengths[0] = Identity.UserLength;
    Lengths[1] = Identity.DomainLength;
    Lengths[2] = Identity.PasswordLength;
    Targets[0] = &Credential->UserName;
    Targets[1] = &Credential->DomainName;
    Targets[2] = &Password;

    for (Index = 0; Index < ARRAYSIZE(Strings); Index++)
    {
        PUCHAR Raw;
        ULONG Bytes;

        if (Lengths[Index] > 0x7FFE / sizeof(WCHAR))
        {
            Status = SEC_E_INVALID_TOKEN;
            break;
        }

        Bytes = Lengths[Index] * Multiplier;
        Raw = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Bytes + sizeof(WCHAR));
        if (Raw == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }

        if (Bytes != 0 && Strings[Index] != NULL)
            Status = LsaFunctions->CopyFromClientBuffer(NULL, Bytes, Raw, Strings[Index]);

        if (NT_SUCCESS(Status))
            Status = NtlmCaptureMessageString(Raw, Bytes, Multiplier == sizeof(WCHAR), Targets[Index]);

        if (Multiplier == sizeof(CHAR) && NT_SUCCESS(Status))
        {
            /* ANSI strings convert with the ANSI code page, not OEM */
            ANSI_STRING Ansi;
            UNICODE_STRING Converted;

            NtlmFreeString(Targets[Index]);
            Ansi.Length = (USHORT)Bytes;
            Ansi.MaximumLength = (USHORT)Bytes;
            Ansi.Buffer = (PCHAR)Raw;
            Status = RtlAnsiStringToUnicodeString(&Converted, &Ansi, TRUE);
            if (NT_SUCCESS(Status))
            {
                Status = NtlmCopyString(Targets[Index], Converted.Buffer, Converted.Length);
                RtlFreeUnicodeString(&Converted);
            }
        }

        RtlSecureZeroMemory(Raw, Bytes);
        RtlFreeHeap(RtlGetProcessHeap(), 0, Raw);
        if (!NT_SUCCESS(Status))
            break;
    }

    if (NT_SUCCESS(Status))
    {
        Status = SystemFunction007(&Password, Credential->NtHash);
        Credential->HasSecret = NT_SUCCESS(Status);
    }

    NtlmFreeString(&Password);
    return Status;
}


NTSTATUS
NTAPI
LsaSpAcquireCredentialsHandle(
    _In_ PUNICODE_STRING PrincipalName,
    _In_ ULONG CredentialUseFlags,
    _In_ PLUID LogonId,
    _In_ PVOID AuthorizationData,
    _In_ PVOID GetKeyFunciton,
    _In_ PVOID GetKeyArgument,
    _Out_ PLSA_SEC_HANDLE CredentialHandle,
    _Out_ PTimeStamp ExpirationTime)
{
    PNTLM_CREDENTIAL Credential;
    NTSTATUS Status = STATUS_SUCCESS;

    TRACE("LsaSpAcquireCredentialsHandle(%wZ 0x%lx %p %p)\n",
          PrincipalName, CredentialUseFlags, LogonId, AuthorizationData);

    UNREFERENCED_PARAMETER(GetKeyFunciton);
    UNREFERENCED_PARAMETER(GetKeyArgument);

    *CredentialHandle = 0;

    if (!(CredentialUseFlags & (SECPKG_CRED_INBOUND | SECPKG_CRED_OUTBOUND)))
        return SEC_E_UNKNOWN_CREDENTIALS;

    Credential = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Credential));
    if (Credential == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Credential->Use = CredentialUseFlags & (SECPKG_CRED_INBOUND | SECPKG_CRED_OUTBOUND);
    if (LogonId != NULL)
        Credential->LogonId = *LogonId;

    if (AuthorizationData != NULL)
        Status = NtlmCaptureIdentity(AuthorizationData, Credential);

    if (!NT_SUCCESS(Status))
    {
        NtlmFreeString(&Credential->UserName);
        NtlmFreeString(&Credential->DomainName);
        RtlSecureZeroMemory(Credential, sizeof(*Credential));
        RtlFreeHeap(RtlGetProcessHeap(), 0, Credential);
        return Status;
    }

    *CredentialHandle = (LSA_SEC_HANDLE)Credential;
    NtlmSetExpiry(ExpirationTime);
    return STATUS_SUCCESS;
}


NTSTATUS
NTAPI
LsaSpQueryCredentialsAttributes(
    _In_ LSA_SEC_HANDLE CredentialHandle,
    _In_ ULONG CredentialAttribute,
    _Inout_ PVOID Buffer)
{
    TRACE("LsaSpQueryCredentialsAttributes(0x%Ix 0x%lx %p)\n",
          CredentialHandle, CredentialAttribute, Buffer);
    return SEC_E_UNSUPPORTED_FUNCTION;
}


NTSTATUS
NTAPI
LsaSpFreeCredentialsHandle(
    _In_ LSA_SEC_HANDLE CredentialHandle)
{
    PNTLM_CREDENTIAL Credential = (PNTLM_CREDENTIAL)CredentialHandle;

    TRACE("LsaSpFreeCredentialsHandle(0x%Ix)\n", CredentialHandle);

    if (Credential == NULL)
        return SEC_E_INVALID_HANDLE;

    NtlmFreeString(&Credential->UserName);
    NtlmFreeString(&Credential->DomainName);
    RtlSecureZeroMemory(Credential, sizeof(*Credential));
    RtlFreeHeap(RtlGetProcessHeap(), 0, Credential);
    return STATUS_SUCCESS;
}


NTSTATUS
NTAPI
LsaSpSaveCredentials(
    _In_ LSA_SEC_HANDLE CredentialHandle,
    _In_ PSecBuffer Credentials)
{
    TRACE("LsaSpSaveCredentials(0x%Ix %p)\n", CredentialHandle, Credentials);
    return STATUS_NOT_IMPLEMENTED;
}


NTSTATUS
NTAPI
LsaSpGetCredentials(
    _In_ LSA_SEC_HANDLE CredentialHandle,
    _Inout_ PSecBuffer Credentials)
{
    TRACE("LsaSpGetCredentials(0x%Ix %p)\n", CredentialHandle, Credentials);
    return STATUS_NOT_IMPLEMENTED;
}


NTSTATUS
NTAPI
LsaSpDeleteCredentials(
    _In_ LSA_SEC_HANDLE CredentialHandle,
    _In_ PSecBuffer Key)
{
    TRACE("LsaSpDeleteCredentials(0x%Ix %p)\n", CredentialHandle, Key);
    return STATUS_NOT_IMPLEMENTED;
}


NTSTATUS
NTAPI
LsaSpGetInfoW(
    _Out_ PSecPkgInfoW PackageInfo)
{
    TRACE("LsaSpGetInfoW(%p)\n", PackageInfo);

    PackageInfo->fCapabilities = NTLM_CAPABILITIES;
    PackageInfo->wVersion = 1;
    PackageInfo->wRPCID = NTLM_RPC_ID;
    PackageInfo->cbMaxToken = NTLM_MAX_TOKEN;
    PackageInfo->Name = (SEC_WCHAR*)NTLM_PACKAGE_NAME;
    PackageInfo->Comment = (SEC_WCHAR*)NTLM_PACKAGE_COMMENT;
    return STATUS_SUCCESS;
}


NTSTATUS
NTAPI
LsaSpInitLsaModeContext(
    _In_ LSA_SEC_HANDLE CredentialHandle,
    _In_ LSA_SEC_HANDLE ContextHandle,
    _In_ PUNICODE_STRING TargetName,
    _In_ ULONG ContextRequirements,
    _In_ ULONG TargetDataRep,
    _In_ PSecBufferDesc InputBuffers,
    _Out_ PLSA_SEC_HANDLE NewContextHandle,
    _Inout_ PSecBufferDesc OutputBuffers,
    _Out_ PULONG ContextAttributes,
    _Out_ PTimeStamp ExpirationTime,
    _Out_ PBOOLEAN MappedContext,
    _Out_ PSecBuffer ContextData)
{
    PNTLM_CREDENTIAL Credential = (PNTLM_CREDENTIAL)CredentialHandle;
    PNTLM_CONTEXT Context = (PNTLM_CONTEXT)ContextHandle;
    PSecBuffer Bindings;
    PSecBuffer Input;
    NTSTATUS Status;

    TRACE("LsaSpInitLsaModeContext(0x%Ix 0x%Ix %wZ 0x%lx)\n",
          CredentialHandle, ContextHandle, TargetName, ContextRequirements);

    UNREFERENCED_PARAMETER(TargetDataRep);

    *NewContextHandle = 0;
    *ContextAttributes = 0;
    *MappedContext = FALSE;
    ContextData->pvBuffer = NULL;
    ContextData->cbBuffer = 0;

    Status = NtlmCaptureBindings(InputBuffers, &Bindings);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Context == NULL)
    {
        if (Credential == NULL)
            return SEC_E_INVALID_HANDLE;
        if (!(Credential->Use & SECPKG_CRED_OUTBOUND))
            return SEC_E_UNSUPPORTED_FUNCTION;
        if (!Credential->HasSecret)
            return SEC_E_NO_CREDENTIALS;

        Context = NtlmCreateContext(FALSE, ContextRequirements);
        if (Context == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;
        Context->Credential = Credential;

        Status = NtlmClientNegotiate(Context, OutputBuffers);
        if (!NT_SUCCESS(Status))
        {
            NtlmDestroyContext(Context);
            return Status;
        }
    }
    else
    {
        if (Context->Server)
            return SEC_E_INVALID_HANDLE;

        if (Context->State == NtlmStateNegotiateSent)
        {
            Input = NtlmFindBuffer(InputBuffers, SECBUFFER_TOKEN);
            if (Input == NULL || Input->pvBuffer == NULL)
                return SEC_E_INVALID_TOKEN;

            Status = NtlmClientAuthenticate(Context,
                                            Input->pvBuffer,
                                            Input->cbBuffer,
                                            TargetName,
                                            Bindings,
                                            OutputBuffers);
            if (NT_SUCCESS(Status))
                Status = NtlmHandleMechListMic(Context, InputBuffers, OutputBuffers);
        }
        else if (Context->State == NtlmStateMicPending)
        {
            NtlmReturnToken(OutputBuffers, NULL, 0);
            Status = NtlmHandleMechListMic(Context, InputBuffers, NULL);
            if (Status == SEC_I_CONTINUE_NEEDED)
                Status = SEC_E_INVALID_TOKEN;
        }
        else
        {
            return SEC_E_OUT_OF_SEQUENCE;
        }

        if (Status == STATUS_SUCCESS)
            Status = NtlmMapContext(Context, MappedContext, ContextData);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    *ContextAttributes = Context->ContextAttributes;
    NtlmSetExpiry(ExpirationTime);
    *NewContextHandle = (LSA_SEC_HANDLE)Context;
    return Status;
}


NTSTATUS
NTAPI
LsaSpAcceptLsaModeContext(
    _In_ LSA_SEC_HANDLE CredentialHandle,
    _In_ LSA_SEC_HANDLE ContextHandle,
    _In_ PSecBufferDesc InputBuffer,
    _In_ ULONG ContextRequirements,
    _In_ ULONG TargetDataRep,
    _Out_ PLSA_SEC_HANDLE NewContextHandle,
    _Inout_ PSecBufferDesc OutputBuffer,
    _Out_ PULONG ContextAttributes,
    _Out_ PTimeStamp ExpirationTime,
    _Out_ PBOOLEAN MappedContext,
    _Out_ PSecBuffer ContextData)
{
    PNTLM_CREDENTIAL Credential = (PNTLM_CREDENTIAL)CredentialHandle;
    PNTLM_CONTEXT Context = (PNTLM_CONTEXT)ContextHandle;
    PSecBuffer Bindings;
    PSecBuffer Input;
    NTSTATUS Status;

    TRACE("LsaSpAcceptLsaModeContext(0x%Ix 0x%Ix 0x%lx)\n",
          CredentialHandle, ContextHandle, ContextRequirements);

    UNREFERENCED_PARAMETER(TargetDataRep);

    *NewContextHandle = 0;
    *ContextAttributes = 0;
    *MappedContext = FALSE;
    ContextData->pvBuffer = NULL;
    ContextData->cbBuffer = 0;

    Status = NtlmCaptureBindings(InputBuffer, &Bindings);
    if (!NT_SUCCESS(Status))
        return Status;

    Input = NtlmFindBuffer(InputBuffer, SECBUFFER_TOKEN);

    if (Context == NULL)
    {
        if (Credential == NULL)
            return SEC_E_INVALID_HANDLE;
        if (!(Credential->Use & SECPKG_CRED_INBOUND))
            return SEC_E_UNSUPPORTED_FUNCTION;
        if (Input == NULL || Input->pvBuffer == NULL)
            return SEC_E_INVALID_TOKEN;

        Context = NtlmCreateContext(TRUE, ContextRequirements);
        if (Context == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        Status = NtlmServerNegotiate(Context, Input->pvBuffer, Input->cbBuffer, OutputBuffer);
        if (!NT_SUCCESS(Status))
        {
            NtlmDestroyContext(Context);
            return Status;
        }
    }
    else
    {
        if (!Context->Server)
            return SEC_E_INVALID_HANDLE;

        if (Context->State == NtlmStateChallengeSent)
        {
            if (Input == NULL || Input->pvBuffer == NULL)
                return SEC_E_INVALID_TOKEN;

            Status = NtlmServerAuthenticate(Context,
                                            Input->pvBuffer,
                                            Input->cbBuffer,
                                            ContextRequirements,
                                            Bindings);
            if (NT_SUCCESS(Status))
                Status = NtlmReturnToken(OutputBuffer, NULL, 0);
            if (NT_SUCCESS(Status))
                Status = NtlmHandleMechListMic(Context, InputBuffer, OutputBuffer);
        }
        else if (Context->State == NtlmStateMicPending)
        {
            NtlmReturnToken(OutputBuffer, NULL, 0);
            Status = NtlmHandleMechListMic(Context, InputBuffer, NULL);
            if (Status == SEC_I_CONTINUE_NEEDED)
                Status = SEC_E_INVALID_TOKEN;
        }
        else
        {
            return SEC_E_OUT_OF_SEQUENCE;
        }

        if (Status == STATUS_SUCCESS)
            Status = NtlmMapContext(Context, MappedContext, ContextData);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    *ContextAttributes = Context->ContextAttributes;
    NtlmSetExpiry(ExpirationTime);
    *NewContextHandle = (LSA_SEC_HANDLE)Context;
    return Status;
}


NTSTATUS
NTAPI
LsaSpDeleteContext(
    _In_ LSA_SEC_HANDLE ContextHandle)
{
    PNTLM_CONTEXT Context = (PNTLM_CONTEXT)ContextHandle;

    TRACE("LsaSpDeleteContext(0x%Ix)\n", ContextHandle);

    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    NtlmDestroyContext(Context);
    return STATUS_SUCCESS;
}


NTSTATUS
NTAPI
LsaSpQueryContextAttributes(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _In_ ULONG ContextAttribute,
    _Inout_ PVOID Buffer)
{
    PNTLM_CONTEXT Context = (PNTLM_CONTEXT)ContextHandle;

    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    switch (ContextAttribute)
    {
        case SECPKG_ATTR_SIZES:
        {
            PSecPkgContext_Sizes Sizes = Buffer;

            Sizes->cbMaxToken = NTLM_MAX_TOKEN;
            Sizes->cbMaxSignature = NTLM_MESSAGE_SIGNATURE_SIZE;
            Sizes->cbBlockSize = 0;
            Sizes->cbSecurityTrailer = NTLM_MESSAGE_SIGNATURE_SIZE;
            return STATUS_SUCCESS;
        }

        case SECPKG_ATTR_FLAGS:
        {
            PSecPkgContext_Flags ContextFlags = Buffer;

            ContextFlags->Flags = Context->ContextAttributes;
            return STATUS_SUCCESS;
        }

        case SECPKG_ATTR_LIFESPAN:
        {
            PSecPkgContext_Lifespan Lifespan = Buffer;

            Lifespan->tsStart.LowPart = 0;
            Lifespan->tsStart.HighPart = 0;
            NtlmSetExpiry(&Lifespan->tsExpiry);
            return STATUS_SUCCESS;
        }
    }

    return SEC_E_UNSUPPORTED_FUNCTION;
}


NTSTATUS
NTAPI
LsaSpApplyControlToken(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _In_ PSecBufferDesc ControlToken)
{
    TRACE("LsaSpApplyControlToken(0x%Ix %p)\n", ContextHandle, ControlToken);
    return SEC_E_UNSUPPORTED_FUNCTION;
}


NTSTATUS
NTAPI
LsaSpGetUserInfo(
    _In_ PLUID LogonId,
    _In_ ULONG Flags,
    _Out_ PSecurityUserData *UserData)
{
    TRACE("LsaSpGetUserInfo(%p 0x%lx %p)\n", LogonId, Flags, UserData);
    return STATUS_NOT_IMPLEMENTED;
}


NTSTATUS
NTAPI
LsaSpGetExtendedInformation(
    _In_ SECPKG_EXTENDED_INFORMATION_CLASS Class,
    _Out_ PSECPKG_EXTENDED_INFORMATION *ppInfo)
{
    TRACE("LsaSpGetExtendedInformation(%d %p)\n", Class, ppInfo);
    return STATUS_NOT_IMPLEMENTED;
}


NTSTATUS
NTAPI
LsaSpSetExtendedInformation(
    _In_ SECPKG_EXTENDED_INFORMATION_CLASS Class,
    _In_ PSECPKG_EXTENDED_INFORMATION Info)
{
    TRACE("LsaSpSetExtendedInformation(%d %p)\n", Class, Info);
    return STATUS_NOT_IMPLEMENTED;
}

/* EOF */
