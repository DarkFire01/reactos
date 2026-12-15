/*
 * PROJECT:     Authentication Package DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NTLM session security: signing and sealing (MS-NLMP 3.4)
 */

#include "../precomp.h"

#include "wine/debug.h"
WINE_DEFAULT_DEBUG_CHANNEL(ntlm);

static const CHAR NtlmClientSignMagic[] = "session key to client-to-server signing key magic constant";
static const CHAR NtlmServerSignMagic[] = "session key to server-to-client signing key magic constant";
static const CHAR NtlmClientSealMagic[] = "session key to client-to-server sealing key magic constant";
static const CHAR NtlmServerSealMagic[] = "session key to server-to-client sealing key magic constant";


PSecBuffer
NtlmFindBuffer(
    _In_opt_ PSecBufferDesc Desc,
    _In_ ULONG Type)
{
    ULONG Index;

    if (Desc == NULL || Desc->pBuffers == NULL)
        return NULL;

    for (Index = 0; Index < Desc->cBuffers; Index++)
    {
        if ((Desc->pBuffers[Index].BufferType & ~SECBUFFER_ATTRMASK) == Type)
            return &Desc->pBuffers[Index];
    }

    return NULL;
}


/* Magic constants are hashed with their terminating NUL */
static
VOID
NtlmDeriveKey(
    _In_reads_bytes_(KeyLength) const UCHAR *Key,
    _In_ ULONG KeyLength,
    _In_z_ const CHAR *Magic,
    _In_ ULONG MagicSize,
    _Out_writes_bytes_(16) PUCHAR Result)
{
    NTLM_MD5 Md5;

    NtlmMd5Init(&Md5);
    NtlmMd5Update(&Md5, Key, KeyLength);
    NtlmMd5Update(&Md5, Magic, MagicSize);
    NtlmMd5Final(&Md5, Result);
}


/**
 * @brief Derives the signing and sealing state of one side of a context.
 *
 * Only extended session security is implemented. The RC4 handles restart
 * from the keys, which is also what happens after the SPNEGO mechListMIC.
 */
VOID
NtlmSessionInit(
    _Out_ PNTLM_SESSION Session,
    _In_ ULONG NegotiateFlags,
    _In_ BOOLEAN Server,
    _In_reads_bytes_(16) const UCHAR *SessionKey,
    _In_ ULONG SendSeq,
    _In_ ULONG RecvSeq)
{
    UCHAR ClientSign[16];
    UCHAR ServerSign[16];
    UCHAR ClientSeal[16];
    UCHAR ServerSeal[16];
    ULONG SealKeyLength;

    RtlZeroMemory(Session, sizeof(*Session));
    Session->NegotiateFlags = NegotiateFlags;
    Session->Server = Server;
    Session->SendSeq = SendSeq;
    Session->RecvSeq = RecvSeq;
    RtlCopyMemory(Session->SessionKey, SessionKey, 16);

    if (NegotiateFlags & NTLM_NEGOTIATE_128)
        SealKeyLength = 16;
    else if (NegotiateFlags & NTLM_NEGOTIATE_56)
        SealKeyLength = 7;
    else
        SealKeyLength = 5;

    NtlmDeriveKey(SessionKey, 16, NtlmClientSignMagic, sizeof(NtlmClientSignMagic), ClientSign);
    NtlmDeriveKey(SessionKey, 16, NtlmServerSignMagic, sizeof(NtlmServerSignMagic), ServerSign);
    NtlmDeriveKey(SessionKey, SealKeyLength, NtlmClientSealMagic, sizeof(NtlmClientSealMagic), ClientSeal);
    NtlmDeriveKey(SessionKey, SealKeyLength, NtlmServerSealMagic, sizeof(NtlmServerSealMagic), ServerSeal);

    if (Server)
    {
        RtlCopyMemory(Session->SendSignKey, ServerSign, 16);
        RtlCopyMemory(Session->RecvSignKey, ClientSign, 16);
        NtlmRc4Init(&Session->SendSeal, ServerSeal, 16);
        NtlmRc4Init(&Session->RecvSeal, ClientSeal, 16);
    }
    else
    {
        RtlCopyMemory(Session->SendSignKey, ClientSign, 16);
        RtlCopyMemory(Session->RecvSignKey, ServerSign, 16);
        NtlmRc4Init(&Session->SendSeal, ClientSeal, 16);
        NtlmRc4Init(&Session->RecvSeal, ServerSeal, 16);
    }

    RtlSecureZeroMemory(ClientSign, sizeof(ClientSign));
    RtlSecureZeroMemory(ServerSign, sizeof(ServerSign));
    RtlSecureZeroMemory(ClientSeal, sizeof(ClientSeal));
    RtlSecureZeroMemory(ServerSeal, sizeof(ServerSeal));
}


static
BOOLEAN
NtlmIsSignedData(
    _In_ PSecBuffer Buffer)
{
    return (Buffer->BufferType & ~SECBUFFER_ATTRMASK) == SECBUFFER_DATA &&
           Buffer->pvBuffer != NULL &&
           Buffer->cbBuffer != 0;
}


static
BOOLEAN
NtlmIsSealedData(
    _In_ PSecBuffer Buffer)
{
    return NtlmIsSignedData(Buffer) &&
           !(Buffer->BufferType & (SECBUFFER_READONLY | SECBUFFER_READONLY_WITH_CHECKSUM));
}


/* Builds the MAC over all data buffers with the given direction state */
static
VOID
NtlmComputeMac(
    _In_reads_bytes_(16) const UCHAR *SignKey,
    _Inout_ PNTLM_RC4 SealState,
    _In_ ULONG NegotiateFlags,
    _In_ ULONG SeqNum,
    _In_opt_ PSecBufferDesc Message,
    _In_reads_bytes_opt_(BlobLength) const VOID *Blob,
    _In_ ULONG BlobLength,
    _Out_ PNTLM_MESSAGE_SIGNATURE Signature)
{
    NTLM_HMAC_MD5 Hmac;
    UCHAR Digest[16];
    ULONG Index;

    NtlmHmacMd5Init(&Hmac, SignKey, 16);
    NtlmHmacMd5Update(&Hmac, &SeqNum, sizeof(SeqNum));

    if (Message != NULL)
    {
        for (Index = 0; Index < Message->cBuffers; Index++)
        {
            if (NtlmIsSignedData(&Message->pBuffers[Index]))
            {
                NtlmHmacMd5Update(&Hmac,
                                  Message->pBuffers[Index].pvBuffer,
                                  Message->pBuffers[Index].cbBuffer);
            }
        }
    }

    if (Blob != NULL)
        NtlmHmacMd5Update(&Hmac, Blob, BlobLength);

    NtlmHmacMd5Final(&Hmac, Digest);

    Signature->Version = NTLM_SIGNATURE_VERSION;
    RtlCopyMemory(Signature->Checksum, Digest, sizeof(Signature->Checksum));
    Signature->SeqNum = SeqNum;

    if (NegotiateFlags & NTLM_NEGOTIATE_KEY_EXCH)
        NtlmRc4(SealState, Signature->Checksum, sizeof(Signature->Checksum));

    RtlSecureZeroMemory(Digest, sizeof(Digest));
}


static
BOOLEAN
NtlmSessionCanSign(
    _In_ PNTLM_SESSION Session)
{
    return (Session->NegotiateFlags & NTLM_NEGOTIATE_EXTENDED_SESSIONSECURITY) != 0;
}


static
BOOLEAN
NtlmSessionNeedsSignature(
    _In_ PNTLM_SESSION Session)
{
    return (Session->NegotiateFlags & (NTLM_NEGOTIATE_SIGN | NTLM_NEGOTIATE_SEAL)) != 0;
}


NTSTATUS
NtlmSessionMakeSignature(
    _Inout_ PNTLM_SESSION Session,
    _In_ PSecBufferDesc Message,
    _In_ BOOLEAN Seal)
{
    PSecBuffer Token = NtlmFindBuffer(Message, SECBUFFER_TOKEN);
    NTLM_MESSAGE_SIGNATURE Signature;
    NTLM_MESSAGE_SIGNATURE Dummy;
    ULONG Index;

    if (Token == NULL || Token->pvBuffer == NULL || Token->cbBuffer < sizeof(Signature))
        return SEC_E_BUFFER_TOO_SMALL;

    /* Without negotiated integrity the signature is a fixed placeholder */
    if (!NtlmSessionNeedsSignature(Session))
    {
        if (Seal)
            return SEC_E_UNSUPPORTED_FUNCTION;

        RtlZeroMemory(&Dummy, sizeof(Dummy));
        Dummy.Version = NTLM_SIGNATURE_VERSION;
        RtlCopyMemory(Token->pvBuffer, &Dummy, sizeof(Dummy));
        Token->cbBuffer = sizeof(Dummy);
        return STATUS_SUCCESS;
    }

    if (!NtlmSessionCanSign(Session))
        return SEC_E_UNSUPPORTED_FUNCTION;

    if (Seal && !(Session->NegotiateFlags & NTLM_NEGOTIATE_SEAL))
        return SEC_E_UNSUPPORTED_FUNCTION;

    /* The MAC covers the plaintext; the RC4 stream runs over the data first */
    if (Seal)
    {
        NtlmComputeMac(Session->SendSignKey,
                       &Session->SendSeal,
                       0,
                       Session->SendSeq,
                       Message,
                       NULL,
                       0,
                       &Signature);

        for (Index = 0; Index < Message->cBuffers; Index++)
        {
            if (NtlmIsSealedData(&Message->pBuffers[Index]))
            {
                NtlmRc4(&Session->SendSeal,
                        Message->pBuffers[Index].pvBuffer,
                        Message->pBuffers[Index].cbBuffer);
            }
        }

        if (Session->NegotiateFlags & NTLM_NEGOTIATE_KEY_EXCH)
            NtlmRc4(&Session->SendSeal, Signature.Checksum, sizeof(Signature.Checksum));
    }
    else
    {
        NtlmComputeMac(Session->SendSignKey,
                       &Session->SendSeal,
                       Session->NegotiateFlags,
                       Session->SendSeq,
                       Message,
                       NULL,
                       0,
                       &Signature);
    }

    Session->SendSeq++;

    RtlCopyMemory(Token->pvBuffer, &Signature, sizeof(Signature));
    Token->cbBuffer = sizeof(Signature);
    return STATUS_SUCCESS;
}


NTSTATUS
NtlmSessionVerifySignature(
    _Inout_ PNTLM_SESSION Session,
    _In_ PSecBufferDesc Message,
    _In_ BOOLEAN Unseal)
{
    PSecBuffer Token = NtlmFindBuffer(Message, SECBUFFER_TOKEN);
    NTLM_MESSAGE_SIGNATURE Expected;
    ULONG Index;

    if (Token == NULL || Token->pvBuffer == NULL || Token->cbBuffer < sizeof(Expected))
        return SEC_E_INVALID_TOKEN;

    if (!NtlmSessionNeedsSignature(Session))
    {
        if (Unseal)
            return SEC_E_UNSUPPORTED_FUNCTION;

        RtlZeroMemory(&Expected, sizeof(Expected));
        Expected.Version = NTLM_SIGNATURE_VERSION;
        if (RtlCompareMemory(Token->pvBuffer, &Expected, sizeof(Expected)) != sizeof(Expected))
            return SEC_E_MESSAGE_ALTERED;
        return STATUS_SUCCESS;
    }

    if (!NtlmSessionCanSign(Session))
        return SEC_E_UNSUPPORTED_FUNCTION;

    if (Unseal)
    {
        if (!(Session->NegotiateFlags & NTLM_NEGOTIATE_SEAL))
            return SEC_E_UNSUPPORTED_FUNCTION;

        for (Index = 0; Index < Message->cBuffers; Index++)
        {
            if (NtlmIsSealedData(&Message->pBuffers[Index]))
            {
                NtlmRc4(&Session->RecvSeal,
                        Message->pBuffers[Index].pvBuffer,
                        Message->pBuffers[Index].cbBuffer);
            }
        }
    }

    NtlmComputeMac(Session->RecvSignKey,
                   &Session->RecvSeal,
                   Session->NegotiateFlags,
                   Session->RecvSeq,
                   Message,
                   NULL,
                   0,
                   &Expected);

    if (RtlCompareMemory(Token->pvBuffer, &Expected, sizeof(Expected)) != sizeof(Expected))
        return SEC_E_MESSAGE_ALTERED;

    Session->RecvSeq++;
    return STATUS_SUCCESS;
}


NTSTATUS
NtlmSessionSignBlob(
    _Inout_ PNTLM_SESSION Session,
    _In_reads_bytes_(Length) PVOID Data,
    _In_ ULONG Length,
    _Out_writes_bytes_(NTLM_MESSAGE_SIGNATURE_SIZE) PUCHAR Signature)
{
    NTLM_MESSAGE_SIGNATURE Mac;

    if (!NtlmSessionCanSign(Session))
        return SEC_E_UNSUPPORTED_FUNCTION;

    NtlmComputeMac(Session->SendSignKey,
                   &Session->SendSeal,
                   Session->NegotiateFlags,
                   Session->SendSeq,
                   NULL,
                   Data,
                   Length,
                   &Mac);
    Session->SendSeq++;

    RtlCopyMemory(Signature, &Mac, sizeof(Mac));
    return STATUS_SUCCESS;
}


NTSTATUS
NtlmSessionVerifyBlob(
    _Inout_ PNTLM_SESSION Session,
    _In_reads_bytes_(Length) PVOID Data,
    _In_ ULONG Length,
    _In_reads_bytes_(SignatureLength) PUCHAR Signature,
    _In_ ULONG SignatureLength)
{
    NTLM_MESSAGE_SIGNATURE Expected;

    if (!NtlmSessionCanSign(Session))
        return SEC_E_UNSUPPORTED_FUNCTION;

    if (SignatureLength != sizeof(Expected))
        return SEC_E_MESSAGE_ALTERED;

    NtlmComputeMac(Session->RecvSignKey,
                   &Session->RecvSeal,
                   Session->NegotiateFlags,
                   Session->RecvSeq,
                   NULL,
                   Data,
                   Length,
                   &Expected);

    if (RtlCompareMemory(Signature, &Expected, sizeof(Expected)) != sizeof(Expected))
        return SEC_E_MESSAGE_ALTERED;

    Session->RecvSeq++;
    return STATUS_SUCCESS;
}
