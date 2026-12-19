/*
 * PROJECT:     ReactOS Kerberos Security Package
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Per-message tokens, RFC 4121 for AES and RFC 4757 for RC4
 */

#include "kerbp.h"

WINE_DEFAULT_DEBUG_CHANNEL(kerberos);

/* RFC 4121 token identifiers and flags */
#define KRB_TOK_MIC             0x0404
#define KRB_TOK_WRAP            0x0504
#define KRB_FLAG_SENT_BY_ACCEPTOR   0x01
#define KRB_FLAG_SEALED             0x02
#define KRB_FLAG_ACCEPTOR_SUBKEY    0x04

#define KRB_HEADER_SIZE         16
#define KRB_AES_CONFOUNDER      16
#define KRB_AES_MAC             12
#define KRB_AES_RRC             28

/* RFC 4757 tokens, counted after the GSS framing */
#define KRB_RC4_MIC_ID          0x0101
#define KRB_RC4_WRAP_ID         0x0201
#define KRB_RC4_MIC_SIZE        22
#define KRB_RC4_WRAP_SIZE       30
#define KRB_RC4_SGN_HMAC        0x0011
#define KRB_RC4_SEAL_RC4        0x0010
#define KRB_RC4_SEAL_NONE       0xFFFF


static
BOOLEAN
KrbGssIsRc4(
    _In_ const KRB_GSS_STATE *State)
{
    return State->Key.EType == KERB_ETYPE_RC4_HMAC_NT;
}


static
PSecBuffer
KrbGssFind(
    _In_ PSecBufferDesc Message,
    _In_ ULONG Type)
{
    ULONG Index;

    for (Index = 0; Index < Message->cBuffers; Index++)
    {
        if ((Message->pBuffers[Index].BufferType & ~SECBUFFER_ATTRMASK) == Type)
            return &Message->pBuffers[Index];
    }

    return NULL;
}


/* Buffers covered by the checksum, and the ones that also get encrypted */
static
BOOLEAN
KrbGssSigned(
    _In_ const SecBuffer *Buffer)
{
    if ((Buffer->BufferType & ~SECBUFFER_ATTRMASK) != SECBUFFER_DATA)
        return FALSE;
    if (Buffer->BufferType & SECBUFFER_READONLY_WITH_CHECKSUM)
        return TRUE;
    return !(Buffer->BufferType & SECBUFFER_READONLY);
}


static
BOOLEAN
KrbGssSealed(
    _In_ const SecBuffer *Buffer)
{
    return (Buffer->BufferType & ~SECBUFFER_ATTRMASK) == SECBUFFER_DATA &&
           !(Buffer->BufferType & SECBUFFER_ATTRMASK);
}


/* Joins the selected buffers, with room before and after */
static
PUCHAR
KrbGssGather(
    _In_ PSecBufferDesc Message,
    _In_ BOOLEAN SealedOnly,
    _In_ ULONG Before,
    _In_ ULONG After,
    _Out_ PULONG DataLength)
{
    ULONG Total = 0;
    ULONG Index;
    PUCHAR Joined;
    PUCHAR Cursor;

    for (Index = 0; Index < Message->cBuffers; Index++)
    {
        PSecBuffer Buffer = &Message->pBuffers[Index];

        if (SealedOnly ? KrbGssSealed(Buffer) : KrbGssSigned(Buffer))
            Total += Buffer->cbBuffer;
    }

    *DataLength = Total;
    Joined = KrbAlloc(Before + Total + After + 1);
    if (Joined == NULL)
        return NULL;

    Cursor = Joined + Before;
    for (Index = 0; Index < Message->cBuffers; Index++)
    {
        PSecBuffer Buffer = &Message->pBuffers[Index];

        if ((SealedOnly ? KrbGssSealed(Buffer) : KrbGssSigned(Buffer)) && Buffer->cbBuffer != 0)
        {
            RtlCopyMemory(Cursor, Buffer->pvBuffer, Buffer->cbBuffer);
            Cursor += Buffer->cbBuffer;
        }
    }

    return Joined;
}


static
VOID
KrbGssScatter(
    _Inout_ PSecBufferDesc Message,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    ULONG Index;
    ULONG Offset = 0;

    for (Index = 0; Index < Message->cBuffers && Offset < Length; Index++)
    {
        PSecBuffer Buffer = &Message->pBuffers[Index];
        ULONG Chunk;

        if (!KrbGssSealed(Buffer) || Buffer->cbBuffer == 0)
            continue;

        Chunk = min(Buffer->cbBuffer, Length - Offset);
        RtlCopyMemory(Buffer->pvBuffer, Data + Offset, Chunk);
        Offset += Chunk;
    }
}


static
VOID
KrbPutBe16(
    _Out_writes_bytes_(2) PUCHAR Out,
    _In_ USHORT Value)
{
    Out[0] = (UCHAR)(Value >> 8);
    Out[1] = (UCHAR)Value;
}


static
USHORT
KrbGetBe16(
    _In_reads_bytes_(2) const UCHAR *In)
{
    return (USHORT)((In[0] << 8) | In[1]);
}


static
VOID
KrbPutBe32(
    _Out_writes_bytes_(4) PUCHAR Out,
    _In_ ULONG Value)
{
    Out[0] = (UCHAR)(Value >> 24);
    Out[1] = (UCHAR)(Value >> 16);
    Out[2] = (UCHAR)(Value >> 8);
    Out[3] = (UCHAR)Value;
}


static
ULONG
KrbGetBe32(
    _In_reads_bytes_(4) const UCHAR *In)
{
    return ((ULONG)In[0] << 24) | ((ULONG)In[1] << 16) | ((ULONG)In[2] << 8) | In[3];
}


static
ULONG
KrbGssNextSend(
    _Inout_ PKRB_GSS_STATE State)
{
    return (ULONG)InterlockedIncrement((PLONG)&State->SendSeq) - 1;
}


/* Sequence numbers are only enforced when the caller asked for detection */
static
NTSTATUS
KrbGssCheckSequence(
    _Inout_ PKRB_GSS_STATE State,
    _In_ ULONG HighSeq,
    _In_ ULONG Seq)
{
    if (HighSeq != 0)
        return SEC_E_OUT_OF_SEQUENCE;

    if ((State->Attributes & ISC_RET_SEQUENCE_DETECT) && Seq != State->RecvSeq)
    {
        WARN("Sequence %lu, expected %lu\n", Seq, State->RecvSeq);
        return SEC_E_OUT_OF_SEQUENCE;
    }

    State->RecvSeq = Seq + 1;
    return STATUS_SUCCESS;
}


static
VOID
KrbGssBuildHeader(
    _In_ const KRB_GSS_STATE *State,
    _In_ USHORT TokenId,
    _In_ UCHAR ExtraFlags,
    _In_ USHORT Ec,
    _In_ USHORT Rrc,
    _In_ ULONG Seq,
    _Out_writes_bytes_(KRB_HEADER_SIZE) PUCHAR Header)
{
    UCHAR Flags = ExtraFlags;

    if (State->Flags & KRB_CTX_SERVER)
        Flags |= KRB_FLAG_SENT_BY_ACCEPTOR;
    if (State->Flags & KRB_CTX_ACCEPTOR_SUBKEY)
        Flags |= KRB_FLAG_ACCEPTOR_SUBKEY;

    KrbPutBe16(Header, TokenId);
    Header[2] = Flags;
    Header[3] = 0xFF;
    if (TokenId == KRB_TOK_MIC)
    {
        Header[4] = Header[5] = Header[6] = Header[7] = 0xFF;
    }
    else
    {
        KrbPutBe16(Header + 4, Ec);
        KrbPutBe16(Header + 6, Rrc);
    }
    KrbPutBe32(Header + 8, 0);
    KrbPutBe32(Header + 12, Seq);
}


/* Checks the direction and subkey flags of a token from the peer */
static
NTSTATUS
KrbGssCheckFlags(
    _In_ const KRB_GSS_STATE *State,
    _In_ UCHAR Flags)
{
    BOOLEAN FromAcceptor = (Flags & KRB_FLAG_SENT_BY_ACCEPTOR) != 0;

    if (FromAcceptor == ((State->Flags & KRB_CTX_SERVER) != 0))
        return SEC_E_MESSAGE_ALTERED;

    if ((Flags & KRB_FLAG_ACCEPTOR_SUBKEY) && !(State->Flags & KRB_CTX_ACCEPTOR_SUBKEY))
        return SEC_E_MESSAGE_ALTERED;

    return STATUS_SUCCESS;
}


static
ULONG
KrbGssSignUsage(
    _In_ const KRB_GSS_STATE *State,
    _In_ BOOLEAN Sending)
{
    BOOLEAN Acceptor = (State->Flags & KRB_CTX_SERVER) != 0;

    return (Acceptor == Sending) ? KRB_USAGE_ACCEPTOR_SIGN : KRB_USAGE_INITIATOR_SIGN;
}


static
ULONG
KrbGssSealUsage(
    _In_ const KRB_GSS_STATE *State,
    _In_ BOOLEAN Sending)
{
    BOOLEAN Acceptor = (State->Flags & KRB_CTX_SERVER) != 0;

    return (Acceptor == Sending) ? KRB_USAGE_ACCEPTOR_SEAL : KRB_USAGE_INITIATOR_SEAL;
}


/* RFC 4757 ****************************************************************/

/* Ksign, then HMAC over MD5(usage || header || [confounder] || data) */
static
NTSTATUS
KrbRc4Checksum(
    _In_ const KRB_GSS_STATE *State,
    _In_ ULONG Usage,
    _In_reads_bytes_(8) const UCHAR *Header,
    _In_reads_bytes_opt_(8) const UCHAR *Confounder,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length,
    _Out_writes_bytes_(8) PUCHAR Checksum)
{
    static const CHAR SignatureKey[] = "signaturekey";
    UCHAR Ksign[16];
    UCHAR Digest[16];
    UCHAR Prefix[20];
    ULONG PrefixLength = 12;
    NTSTATUS Status;

    Status = KrbHmacMd5(State->Key.Value, State->Key.Length, SignatureKey, sizeof(SignatureKey), NULL, 0, Ksign);
    if (!NT_SUCCESS(Status))
        return Status;

    *(PULONG)Prefix = Usage;
    RtlCopyMemory(Prefix + 4, Header, 8);
    if (Confounder != NULL)
    {
        RtlCopyMemory(Prefix + 12, Confounder, 8);
        PrefixLength = 20;
    }

    Status = KrbMd5(Prefix, PrefixLength, Data, Length, Digest);
    if (NT_SUCCESS(Status))
        Status = KrbHmacMd5(Ksign, sizeof(Ksign), Digest, sizeof(Digest), NULL, 0, Digest);
    if (NT_SUCCESS(Status))
        RtlCopyMemory(Checksum, Digest, 8);

    RtlSecureZeroMemory(Ksign, sizeof(Ksign));
    return Status;
}


/* SND_SEQ is RC4 under a key tied to the checksum */
static
NTSTATUS
KrbRc4SeqCrypt(
    _In_ const KRB_GSS_STATE *State,
    _In_reads_bytes_(8) const UCHAR *Checksum,
    _Inout_updates_bytes_(8) PUCHAR SndSeq)
{
    static const ULONG Zero = 0;
    UCHAR Kseq[16];
    NTSTATUS Status;

    Status = KrbHmacMd5(State->Key.Value, State->Key.Length, &Zero, sizeof(Zero), NULL, 0, Kseq);
    if (NT_SUCCESS(Status))
        Status = KrbHmacMd5(Kseq, sizeof(Kseq), Checksum, 8, NULL, 0, Kseq);
    if (NT_SUCCESS(Status))
        Status = KrbRc4(Kseq, sizeof(Kseq), SndSeq, 8);

    RtlSecureZeroMemory(Kseq, sizeof(Kseq));
    return Status;
}


static
NTSTATUS
KrbRc4DataKey(
    _In_ const KRB_GSS_STATE *State,
    _In_reads_bytes_(4) const UCHAR *SeqBytes,
    _Out_writes_bytes_(16) PUCHAR Kcrypt)
{
    static const ULONG Zero = 0;
    UCHAR Klocal[KRB_MAX_KEY_SIZE];
    ULONG Index;
    NTSTATUS Status;

    for (Index = 0; Index < State->Key.Length; Index++)
        Klocal[Index] = State->Key.Value[Index] ^ 0xF0;

    Status = KrbHmacMd5(Klocal, State->Key.Length, &Zero, sizeof(Zero), NULL, 0, Kcrypt);
    if (NT_SUCCESS(Status))
        Status = KrbHmacMd5(Kcrypt, 16, SeqBytes, 4, NULL, 0, Kcrypt);

    RtlSecureZeroMemory(Klocal, sizeof(Klocal));
    return Status;
}


static
VOID
KrbRc4SeqPlain(
    _In_ const KRB_GSS_STATE *State,
    _In_ ULONG Seq,
    _Out_writes_bytes_(8) PUCHAR SndSeq)
{
    KrbPutBe32(SndSeq, Seq);
    RtlFillMemory(SndSeq + 4, 4, (State->Flags & KRB_CTX_SERVER) ? 0xFF : 0x00);
}


/* Emits the framed token into the TOKEN buffer */
static
NTSTATUS
KrbRc4EmitToken(
    _Inout_ PSecBuffer Token,
    _In_ USHORT TokenId,
    _In_reads_bytes_(Length) const UCHAR *Inner,
    _In_ ULONG Length)
{
    KRB_DATA Body;
    KRB_DATA Framed;
    NTSTATUS Status;

    Body.Data = (PUCHAR)Inner;
    Body.Length = Length;
    Status = KrbWrapGss(TokenId, &Body, &Framed);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Token->cbBuffer < Framed.Length)
    {
        KrbFreeData(&Framed);
        return SEC_E_BUFFER_TOO_SMALL;
    }

    RtlCopyMemory(Token->pvBuffer, Framed.Data, Framed.Length);
    Token->cbBuffer = Framed.Length;
    KrbFreeData(&Framed);
    return STATUS_SUCCESS;
}


static
NTSTATUS
KrbRc4ReadToken(
    _In_ const SecBuffer *Token,
    _In_ USHORT TokenId,
    _In_ ULONG Size,
    _Out_ const UCHAR **Inner)
{
    KRB_DATA Framed;
    KRB_DATA Body;
    USHORT Id;
    NTSTATUS Status;

    Framed.Data = Token->pvBuffer;
    Framed.Length = Token->cbBuffer;

    Status = KrbUnwrapGss(&Framed, &Id, &Body);
    if (!NT_SUCCESS(Status) || Id != TokenId || Body.Length < Size)
        return SEC_E_INVALID_TOKEN;

    *Inner = Body.Data;
    return STATUS_SUCCESS;
}


static
NTSTATUS
KrbRc4Sign(
    _Inout_ PKRB_GSS_STATE State,
    _Inout_ PSecBufferDesc Message,
    _Inout_ PSecBuffer Token)
{
    UCHAR Inner[KRB_RC4_MIC_SIZE];
    UCHAR Header[8];
    PUCHAR Data;
    ULONG Length;
    NTSTATUS Status;

    Data = KrbGssGather(Message, FALSE, 0, 0, &Length);
    if (Data == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    KrbPutBe16(Header, KRB_RC4_MIC_ID);
    Header[2] = (UCHAR)KRB_RC4_SGN_HMAC;
    Header[3] = 0;
    RtlFillMemory(Header + 4, 4, 0xFF);

    /* Inner token: SGN_ALG, filler, SND_SEQ, SGN_CKSUM */
    RtlCopyMemory(Inner, Header + 2, 6);
    KrbRc4SeqPlain(State, KrbGssNextSend(State), Inner + 6);

    Status = KrbRc4Checksum(State, 15, Header, NULL, Data, Length, Inner + 14);
    if (NT_SUCCESS(Status))
        Status = KrbRc4SeqCrypt(State, Inner + 14, Inner + 6);
    if (NT_SUCCESS(Status))
        Status = KrbRc4EmitToken(Token, KRB_RC4_MIC_ID, Inner, sizeof(Inner));

    KrbFree(Data);
    return Status;
}


static
NTSTATUS
KrbRc4Verify(
    _Inout_ PKRB_GSS_STATE State,
    _Inout_ PSecBufferDesc Message,
    _In_ PSecBuffer Token)
{
    const UCHAR *Inner;
    UCHAR Header[8];
    UCHAR SndSeq[8];
    UCHAR Expected[8];
    PUCHAR Data;
    ULONG Length;
    NTSTATUS Status;

    Status = KrbRc4ReadToken(Token, KRB_RC4_MIC_ID, KRB_RC4_MIC_SIZE, &Inner);
    if (!NT_SUCCESS(Status))
        return Status;
    if (KrbGetBe16(Inner) != 0x1100)
        return SEC_E_MESSAGE_ALTERED;

    KrbPutBe16(Header, KRB_RC4_MIC_ID);
    RtlCopyMemory(Header + 2, Inner, 6);

    Data = KrbGssGather(Message, FALSE, 0, 0, &Length);
    if (Data == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = KrbRc4Checksum(State, 15, Header, NULL, Data, Length, Expected);
    KrbFree(Data);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!KrbConstantTimeEqual(Expected, Inner + 14, 8))
        return SEC_E_MESSAGE_ALTERED;

    RtlCopyMemory(SndSeq, Inner + 6, 8);
    Status = KrbRc4SeqCrypt(State, Inner + 14, SndSeq);
    if (!NT_SUCCESS(Status))
        return Status;

    /* The direction bytes say who sent the token */
    if (SndSeq[4] != ((State->Flags & KRB_CTX_SERVER) ? 0x00 : 0xFF))
        return SEC_E_MESSAGE_ALTERED;

    return KrbGssCheckSequence(State, 0, KrbGetBe32(SndSeq));
}


static
NTSTATUS
KrbRc4Seal(
    _Inout_ PKRB_GSS_STATE State,
    _In_ BOOLEAN Encrypt,
    _Inout_ PSecBufferDesc Message,
    _Inout_ PSecBuffer Token)
{
    UCHAR Inner[KRB_RC4_WRAP_SIZE];
    UCHAR Header[8];
    UCHAR Kcrypt[16];
    PUCHAR Data;
    ULONG Length;
    NTSTATUS Status;

    /* Confounder and data run through one RC4 stream */
    Data = KrbGssGather(Message, TRUE, 8, 0, &Length);
    if (Data == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    KrbPutBe16(Header, KRB_RC4_WRAP_ID);
    KrbPutBe16(Header + 2, 0x1100);
    KrbPutBe16(Header + 4, Encrypt ? 0x1000 : 0xFFFF);
    Header[6] = Header[7] = 0xFF;

    RtlCopyMemory(Inner, Header + 2, 6);
    KrbRc4SeqPlain(State, KrbGssNextSend(State), Inner + 6);

    Status = KrbRandomBytes(Data, 8);
    if (NT_SUCCESS(Status))
        Status = KrbRc4Checksum(State, 13, Header, Data, Data + 8, Length, Inner + 14);
    if (NT_SUCCESS(Status) && Encrypt)
    {
        Status = KrbRc4DataKey(State, Inner + 6, Kcrypt);
        if (NT_SUCCESS(Status))
            Status = KrbRc4(Kcrypt, sizeof(Kcrypt), Data, 8 + Length);
        RtlSecureZeroMemory(Kcrypt, sizeof(Kcrypt));
    }
    if (NT_SUCCESS(Status))
    {
        RtlCopyMemory(Inner + 22, Data, 8);
        Status = KrbRc4SeqCrypt(State, Inner + 14, Inner + 6);
    }
    if (NT_SUCCESS(Status))
        Status = KrbRc4EmitToken(Token, KRB_RC4_WRAP_ID, Inner, sizeof(Inner));
    if (NT_SUCCESS(Status) && Encrypt)
        KrbGssScatter(Message, Data + 8, Length);

    RtlSecureZeroMemory(Data, 8 + Length);
    KrbFree(Data);
    return Status;
}


static
NTSTATUS
KrbRc4Unseal(
    _Inout_ PKRB_GSS_STATE State,
    _Inout_ PSecBufferDesc Message,
    _In_ PSecBuffer Token,
    _Out_ PULONG Qop)
{
    const UCHAR *Inner;
    UCHAR Header[8];
    UCHAR SndSeq[8];
    UCHAR Expected[8];
    UCHAR Kcrypt[16];
    BOOLEAN Encrypted;
    PUCHAR Data;
    ULONG Length;
    NTSTATUS Status;

    Status = KrbRc4ReadToken(Token, KRB_RC4_WRAP_ID, KRB_RC4_WRAP_SIZE, &Inner);
    if (!NT_SUCCESS(Status))
        return Status;
    if (KrbGetBe16(Inner) != 0x1100)
        return SEC_E_MESSAGE_ALTERED;

    Encrypted = (KrbGetBe16(Inner + 2) == 0x1000);
    if (!Encrypted && KrbGetBe16(Inner + 2) != 0xFFFF)
        return SEC_E_MESSAGE_ALTERED;
    *Qop = Encrypted ? 0 : KERB_WRAP_NO_ENCRYPT;

    KrbPutBe16(Header, KRB_RC4_WRAP_ID);
    RtlCopyMemory(Header + 2, Inner, 6);

    RtlCopyMemory(SndSeq, Inner + 6, 8);
    Status = KrbRc4SeqCrypt(State, Inner + 14, SndSeq);
    if (!NT_SUCCESS(Status))
        return Status;

    Data = KrbGssGather(Message, TRUE, 8, 0, &Length);
    if (Data == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlCopyMemory(Data, Inner + 22, 8);
    if (Encrypted)
    {
        Status = KrbRc4DataKey(State, SndSeq, Kcrypt);
        if (NT_SUCCESS(Status))
            Status = KrbRc4(Kcrypt, sizeof(Kcrypt), Data, 8 + Length);
        RtlSecureZeroMemory(Kcrypt, sizeof(Kcrypt));
    }

    if (NT_SUCCESS(Status))
        Status = KrbRc4Checksum(State, 13, Header, Data, Data + 8, Length, Expected);
    if (NT_SUCCESS(Status) && !KrbConstantTimeEqual(Expected, Inner + 14, 8))
        Status = SEC_E_MESSAGE_ALTERED;
    if (NT_SUCCESS(Status) && SndSeq[4] != ((State->Flags & KRB_CTX_SERVER) ? 0x00 : 0xFF))
        Status = SEC_E_MESSAGE_ALTERED;
    if (NT_SUCCESS(Status))
        Status = KrbGssCheckSequence(State, 0, KrbGetBe32(SndSeq));
    if (NT_SUCCESS(Status) && Encrypted)
        KrbGssScatter(Message, Data + 8, Length);

    RtlSecureZeroMemory(Data, 8 + Length);
    KrbFree(Data);
    return Status;
}


/* RFC 4121 ****************************************************************/

static
NTSTATUS
KrbAesSign(
    _Inout_ PKRB_GSS_STATE State,
    _Inout_ PSecBufferDesc Message,
    _Inout_ PSecBuffer Token)
{
    UCHAR Checksum[KRB_MAX_CHECKSUM_SIZE];
    ULONG ChecksumLength;
    PUCHAR Data;
    ULONG Length;
    NTSTATUS Status;

    if (Token->cbBuffer < KRB_HEADER_SIZE + KRB_AES_MAC)
        return SEC_E_BUFFER_TOO_SMALL;

    Data = KrbGssGather(Message, FALSE, 0, KRB_HEADER_SIZE, &Length);
    if (Data == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    KrbGssBuildHeader(State, KRB_TOK_MIC, 0, 0, 0, KrbGssNextSend(State), Data + Length);

    Status = KrbChecksum(&State->Key,
                         KrbChecksumForEType(State->Key.EType),
                         KrbGssSignUsage(State, TRUE),
                         Data,
                         Length + KRB_HEADER_SIZE,
                         Checksum,
                         &ChecksumLength);
    if (NT_SUCCESS(Status))
    {
        RtlCopyMemory(Token->pvBuffer, Data + Length, KRB_HEADER_SIZE);
        RtlCopyMemory((PUCHAR)Token->pvBuffer + KRB_HEADER_SIZE, Checksum, ChecksumLength);
        Token->cbBuffer = KRB_HEADER_SIZE + ChecksumLength;
    }

    KrbFree(Data);
    return Status;
}


static
NTSTATUS
KrbAesVerify(
    _Inout_ PKRB_GSS_STATE State,
    _Inout_ PSecBufferDesc Message,
    _In_ PSecBuffer Token)
{
    const UCHAR *Header = Token->pvBuffer;
    PUCHAR Data;
    ULONG Length;
    NTSTATUS Status;

    if (Token->cbBuffer < KRB_HEADER_SIZE + KRB_AES_MAC || KrbGetBe16(Header) != KRB_TOK_MIC ||
        Header[3] != 0xFF || KrbGetBe32(Header + 4) != 0xFFFFFFFF)
    {
        return SEC_E_INVALID_TOKEN;
    }

    Status = KrbGssCheckFlags(State, Header[2]);
    if (!NT_SUCCESS(Status))
        return Status;

    Data = KrbGssGather(Message, FALSE, 0, KRB_HEADER_SIZE, &Length);
    if (Data == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyMemory(Data + Length, Header, KRB_HEADER_SIZE);

    Status = KrbVerifyChecksum(&State->Key,
                               KrbChecksumForEType(State->Key.EType),
                               KrbGssSignUsage(State, FALSE),
                               Data,
                               Length + KRB_HEADER_SIZE,
                               Header + KRB_HEADER_SIZE,
                               Token->cbBuffer - KRB_HEADER_SIZE);
    KrbFree(Data);
    if (!NT_SUCCESS(Status))
        return SEC_E_MESSAGE_ALTERED;

    return KrbGssCheckSequence(State, KrbGetBe32(Header + 8), KrbGetBe32(Header + 12));
}


/*
 * Sealed: TOKEN = header || last 28 cipher bytes || confounder, the data
 * buffers get the cipher bytes of their own positions (RRC 28, EC 0).
 * Integrity only: TOKEN = header || checksum (RRC 12, EC 12).
 */
static
NTSTATUS
KrbAesSeal(
    _Inout_ PKRB_GSS_STATE State,
    _In_ BOOLEAN Encrypt,
    _Inout_ PSecBufferDesc Message,
    _Inout_ PSecBuffer Token)
{
    UCHAR Header[KRB_HEADER_SIZE];
    UCHAR Checksum[KRB_MAX_CHECKSUM_SIZE];
    ULONG ChecksumLength;
    KRB_DATA Cipher = {0, NULL};
    PSecBuffer Padding;
    PUCHAR Data;
    PUCHAR Out = Token->pvBuffer;
    ULONG Length;
    ULONG Seq = KrbGssNextSend(State);
    NTSTATUS Status;

    if (Token->cbBuffer < KRB_HEADER_SIZE + (Encrypt ? KRB_AES_RRC + KRB_AES_CONFOUNDER : KRB_AES_MAC))
        return SEC_E_BUFFER_TOO_SMALL;

    Padding = KrbGssFind(Message, SECBUFFER_PADDING);
    if (Padding != NULL)
        Padding->cbBuffer = 0;

    if (!Encrypt)
    {
        Data = KrbGssGather(Message, FALSE, 0, KRB_HEADER_SIZE, &Length);
        if (Data == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        /* The checksum covers the header with RRC zero */
        KrbGssBuildHeader(State, KRB_TOK_WRAP, 0, KRB_AES_MAC, 0, Seq, Data + Length);
        Status = KrbChecksum(&State->Key,
                             KrbChecksumForEType(State->Key.EType),
                             KrbGssSealUsage(State, TRUE),
                             Data,
                             Length + KRB_HEADER_SIZE,
                             Checksum,
                             &ChecksumLength);
        KrbFree(Data);
        if (!NT_SUCCESS(Status))
            return Status;

        KrbGssBuildHeader(State, KRB_TOK_WRAP, 0, KRB_AES_MAC, KRB_AES_MAC, Seq, Out);
        RtlCopyMemory(Out + KRB_HEADER_SIZE, Checksum, ChecksumLength);
        Token->cbBuffer = KRB_HEADER_SIZE + ChecksumLength;
        return STATUS_SUCCESS;
    }

    Data = KrbGssGather(Message, TRUE, 0, KRB_HEADER_SIZE, &Length);
    if (Data == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    KrbGssBuildHeader(State, KRB_TOK_WRAP, KRB_FLAG_SEALED, 0, 0, Seq, Data + Length);
    Status = KrbEncrypt(&State->Key, KrbGssSealUsage(State, TRUE), Data, Length + KRB_HEADER_SIZE, &Cipher);
    RtlSecureZeroMemory(Data, Length + KRB_HEADER_SIZE);
    KrbFree(Data);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Cipher.Length != KRB_AES_CONFOUNDER + Length + KRB_HEADER_SIZE + KRB_AES_MAC)
    {
        KrbFreeData(&Cipher);
        return SEC_E_INTERNAL_ERROR;
    }

    KrbGssBuildHeader(State, KRB_TOK_WRAP, KRB_FLAG_SEALED, 0, KRB_AES_RRC, Seq, Header);
    RtlCopyMemory(Out, Header, KRB_HEADER_SIZE);
    RtlCopyMemory(Out + KRB_HEADER_SIZE, Cipher.Data + Cipher.Length - KRB_AES_RRC, KRB_AES_RRC);
    RtlCopyMemory(Out + KRB_HEADER_SIZE + KRB_AES_RRC, Cipher.Data, KRB_AES_CONFOUNDER);
    Token->cbBuffer = KRB_HEADER_SIZE + KRB_AES_RRC + KRB_AES_CONFOUNDER;

    KrbGssScatter(Message, Cipher.Data + KRB_AES_CONFOUNDER, Length);
    KrbFreeData(&Cipher);
    return STATUS_SUCCESS;
}


/* Rebuilds the unrotated token from the TOKEN tail and the data buffers */
static
NTSTATUS
KrbAesUnseal(
    _Inout_ PKRB_GSS_STATE State,
    _Inout_ PSecBufferDesc Message,
    _In_ PSecBuffer Token,
    _Out_ PULONG Qop)
{
    const UCHAR *Header = Token->pvBuffer;
    ULONG TailLength;
    ULONG DataLength;
    ULONG Total;
    ULONG Rrc;
    ULONG Ec;
    PUCHAR Joined;
    PUCHAR Plain;
    KRB_DATA Decrypted = {0, NULL};
    BOOLEAN Sealed;
    NTSTATUS Status;

    if (Token->cbBuffer < KRB_HEADER_SIZE || KrbGetBe16(Header) != KRB_TOK_WRAP || Header[3] != 0xFF)
        return SEC_E_INVALID_TOKEN;

    Status = KrbGssCheckFlags(State, Header[2]);
    if (!NT_SUCCESS(Status))
        return Status;

    Sealed = (Header[2] & KRB_FLAG_SEALED) != 0;
    *Qop = Sealed ? 0 : KERB_WRAP_NO_ENCRYPT;
    Ec = KrbGetBe16(Header + 4);
    Rrc = KrbGetBe16(Header + 6);
    TailLength = Token->cbBuffer - KRB_HEADER_SIZE;

    /* Rotated stream is TOKEN tail followed by the data */
    Joined = KrbGssGather(Message, Sealed, TailLength, 0, &DataLength);
    if (Joined == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyMemory(Joined, Header + KRB_HEADER_SIZE, TailLength);
    Total = TailLength + DataLength;

    Plain = KrbAlloc(Total + 1);
    if (Plain == NULL)
    {
        KrbFree(Joined);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (Total != 0)
    {
        Rrc %= Total;
        RtlCopyMemory(Plain, Joined + Rrc, Total - Rrc);
        RtlCopyMemory(Plain + Total - Rrc, Joined, Rrc);
    }
    KrbFree(Joined);

    if (Sealed)
    {
        Status = KrbDecrypt(&State->Key, KrbGssSealUsage(State, FALSE), Plain, Total, &Decrypted);
        if (!NT_SUCCESS(Status))
            Status = SEC_E_MESSAGE_ALTERED;

        /* data || filler || header copy with RRC zero */
        if (NT_SUCCESS(Status) && Decrypted.Length < Ec + KRB_HEADER_SIZE)
            Status = SEC_E_MESSAGE_ALTERED;
        if (NT_SUCCESS(Status))
        {
            const UCHAR *Copy = Decrypted.Data + Decrypted.Length - KRB_HEADER_SIZE;

            if (!RtlEqualMemory(Copy, Header, 6) || !RtlEqualMemory(Copy + 8, Header + 8, 8))
                Status = SEC_E_MESSAGE_ALTERED;
        }
        if (NT_SUCCESS(Status) && Decrypted.Length - Ec - KRB_HEADER_SIZE != DataLength)
            Status = SEC_E_MESSAGE_ALTERED;
        if (NT_SUCCESS(Status))
            KrbGssScatter(Message, Decrypted.Data, DataLength);
        KrbFreeData(&Decrypted);
    }
    else
    {
        /* Plain is data || checksum, with the header appended for the MAC */
        PUCHAR Signed;

        if (Ec > Total || Total - Ec != DataLength)
            Status = SEC_E_MESSAGE_ALTERED;

        Signed = NT_SUCCESS(Status) ? KrbAlloc(DataLength + KRB_HEADER_SIZE) : NULL;
        if (NT_SUCCESS(Status) && Signed == NULL)
            Status = STATUS_INSUFFICIENT_RESOURCES;
        if (NT_SUCCESS(Status))
        {
            RtlCopyMemory(Signed, Plain, DataLength);
            RtlCopyMemory(Signed + DataLength, Header, KRB_HEADER_SIZE);
            Signed[DataLength + 6] = 0;
            Signed[DataLength + 7] = 0;

            Status = KrbVerifyChecksum(&State->Key,
                                       KrbChecksumForEType(State->Key.EType),
                                       KrbGssSealUsage(State, FALSE),
                                       Signed,
                                       DataLength + KRB_HEADER_SIZE,
                                       Plain + DataLength,
                                       Ec);
            if (!NT_SUCCESS(Status))
                Status = SEC_E_MESSAGE_ALTERED;
        }
        KrbFree(Signed);
    }

    RtlSecureZeroMemory(Plain, Total);
    KrbFree(Plain);

    if (NT_SUCCESS(Status))
        Status = KrbGssCheckSequence(State, KrbGetBe32(Header + 8), KrbGetBe32(Header + 12));
    return Status;
}


/* ENTRY POINTS *************************************************************/

NTSTATUS
KrbGssMakeSignature(
    _Inout_ PKRB_GSS_STATE State,
    _Inout_ PSecBufferDesc Message)
{
    PSecBuffer Token = KrbGssFind(Message, SECBUFFER_TOKEN);

    if (Token == NULL || Token->pvBuffer == NULL)
        return SEC_E_INVALID_TOKEN;

    return KrbGssIsRc4(State) ? KrbRc4Sign(State, Message, Token) : KrbAesSign(State, Message, Token);
}


NTSTATUS
KrbGssVerifySignature(
    _Inout_ PKRB_GSS_STATE State,
    _Inout_ PSecBufferDesc Message,
    _Out_ PULONG Qop)
{
    PSecBuffer Token = KrbGssFind(Message, SECBUFFER_TOKEN);

    *Qop = 0;
    if (Token == NULL || Token->pvBuffer == NULL)
        return SEC_E_INVALID_TOKEN;

    return KrbGssIsRc4(State) ? KrbRc4Verify(State, Message, Token) : KrbAesVerify(State, Message, Token);
}


NTSTATUS
KrbGssSeal(
    _Inout_ PKRB_GSS_STATE State,
    _In_ ULONG Qop,
    _Inout_ PSecBufferDesc Message)
{
    PSecBuffer Token = KrbGssFind(Message, SECBUFFER_TOKEN);
    BOOLEAN Encrypt = (Qop != KERB_WRAP_NO_ENCRYPT);

    if (Qop != 0 && Qop != KERB_WRAP_NO_ENCRYPT)
        return SEC_E_QOP_NOT_SUPPORTED;
    if (Token == NULL || Token->pvBuffer == NULL)
        return SEC_E_INVALID_TOKEN;

    return KrbGssIsRc4(State) ? KrbRc4Seal(State, Encrypt, Message, Token)
                              : KrbAesSeal(State, Encrypt, Message, Token);
}


/* A STREAM buffer is split into TOKEN and DATA in place first */
NTSTATUS
KrbGssUnseal(
    _Inout_ PKRB_GSS_STATE State,
    _Inout_ PSecBufferDesc Message,
    _Out_ PULONG Qop)
{
    PSecBuffer Token = KrbGssFind(Message, SECBUFFER_TOKEN);
    PSecBuffer Stream = KrbGssFind(Message, SECBUFFER_STREAM);
    SecBuffer Parts[2];
    SecBufferDesc Split;
    ULONG HeaderLength;
    NTSTATUS Status;

    *Qop = 0;

    if (Token == NULL && Stream != NULL)
    {
        PSecBuffer Data = KrbGssFind(Message, SECBUFFER_DATA);
        const UCHAR *Bytes = Stream->pvBuffer;

        if (Data == NULL || Bytes == NULL)
            return SEC_E_INVALID_TOKEN;

        if (KrbGssIsRc4(State))
        {
            /* The GSS length covers the inner token only */
            KRB_DATA Framed = {Stream->cbBuffer, (PUCHAR)Bytes};
            KRB_DATA Inner;
            USHORT Id;

            if (!NT_SUCCESS(KrbUnwrapGss(&Framed, &Id, &Inner)) || Inner.Length < KRB_RC4_WRAP_SIZE)
                return SEC_E_INVALID_TOKEN;
            HeaderLength = (ULONG)(Inner.Data - Bytes) + KRB_RC4_WRAP_SIZE;
        }
        else
        {
            if (Stream->cbBuffer < KRB_HEADER_SIZE)
                return SEC_E_INCOMPLETE_MESSAGE;
            HeaderLength = KRB_HEADER_SIZE +
                           ((Bytes[2] & KRB_FLAG_SEALED) ? KRB_AES_RRC + KRB_AES_CONFOUNDER : KrbGetBe16(Bytes + 4));
        }

        if (HeaderLength > Stream->cbBuffer)
            return SEC_E_INCOMPLETE_MESSAGE;

        Parts[0].BufferType = SECBUFFER_TOKEN;
        Parts[0].cbBuffer = HeaderLength;
        Parts[0].pvBuffer = (PUCHAR)Bytes;
        Parts[1].BufferType = SECBUFFER_DATA;
        Parts[1].cbBuffer = Stream->cbBuffer - HeaderLength;
        Parts[1].pvBuffer = (PUCHAR)Bytes + HeaderLength;
        Split.ulVersion = SECBUFFER_VERSION;
        Split.cBuffers = 2;
        Split.pBuffers = Parts;

        Status = KrbGssIsRc4(State) ? KrbRc4Unseal(State, &Split, &Parts[0], Qop)
                                    : KrbAesUnseal(State, &Split, &Parts[0], Qop);
        if (NT_SUCCESS(Status))
        {
            Data->pvBuffer = Parts[1].pvBuffer;
            Data->cbBuffer = Parts[1].cbBuffer;
        }
        return Status;
    }

    if (Token == NULL || Token->pvBuffer == NULL)
        return SEC_E_INVALID_TOKEN;

    return KrbGssIsRc4(State) ? KrbRc4Unseal(State, Message, Token, Qop)
                              : KrbAesUnseal(State, Message, Token, Qop);
}


/* SecPkgContext_Sizes for a context, following the Windows rules */
VOID
KrbGssSizes(
    _In_ const KRB_GSS_STATE *State,
    _Out_ PSecPkgContext_Sizes Sizes)
{
    ULONG Flags = State->Attributes;

    Sizes->cbMaxToken = KrbParams.MaxTokenSize ? KrbParams.MaxTokenSize : KRB_MAX_TOKEN;

    if (Flags & (ISC_RET_REPLAY_DETECT | ISC_RET_SEQUENCE_DETECT | ISC_RET_CONFIDENTIALITY | ISC_RET_INTEGRITY))
        Sizes->cbMaxSignature = KrbGssIsRc4(State) ? KrbGssHeaderLength(KRB_RC4_MIC_SIZE) + KRB_RC4_MIC_SIZE
                                                   : KRB_HEADER_SIZE + KRB_AES_MAC;
    else
        Sizes->cbMaxSignature = 4;

    if ((Flags & (ISC_RET_USED_DCE_STYLE | ISC_RET_CONFIDENTIALITY)) == ISC_RET_USED_DCE_STYLE ||
        (Flags & ISC_RET_NULL_SESSION))
    {
        Sizes->cbBlockSize = 0;
        Sizes->cbSecurityTrailer = 0;
    }
    else
    {
        Sizes->cbBlockSize = 1;
        Sizes->cbSecurityTrailer = KrbGssIsRc4(State) ? KrbGssHeaderLength(KRB_RC4_WRAP_SIZE) + KRB_RC4_WRAP_SIZE
                                                      : KRB_HEADER_SIZE + KRB_AES_RRC + KRB_AES_CONFOUNDER;
    }
}
