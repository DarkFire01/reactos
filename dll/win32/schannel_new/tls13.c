/*
 * PROJECT:     ReactOS Schannel
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     TLS 1.3 handshake and post-handshake messages
 */

#include "schanp.h"

#define NDEBUG
#include <debug.h>

/* ServerHello.random of a HelloRetryRequest, RFC 8446 section 4.1.3 */
static const BYTE SchanRetryRandom[SCHAN_RANDOM_SIZE] =
{
    0xCF, 0x21, 0xAD, 0x74, 0xE5, 0x9A, 0x61, 0x11, 0xBE, 0x1D, 0x8C, 0x02, 0x1E, 0x65, 0xB8, 0x91,
    0xC2, 0xA2, 0x11, 0x16, 0x7A, 0xBB, 0x8C, 0x5E, 0x07, 0x9E, 0x09, 0xE2, 0xC8, 0xA8, 0x33, 0x9C
};

/* Groups the client hello carries key shares for */
static const USHORT SchanShareGroups[SCHAN_MAX_SHARES] =
{
    TLS_GROUP_X25519,
    TLS_GROUP_P256
};

/* Key shares are made before the suite is known, under the first TLS 1.3 suite */
#define SCHAN_SHARE_SUITE 0x1301

static const BYTE SchanKeyUpdateMessage[] = { TLS_HS_KEY_UPDATE, 0, 0, 1, 0 };

/* Records written under one key before a KeyUpdate is forced */
#define SCHAN_MAX_RECORDS_PER_KEY 23726566

static
SCHAN_HASH
SchanTls13Hash(
    _In_ PSCHAN_CTX Ctx)
{
    return (SCHAN_HASH)Ctx->Suite->PrfHash;
}

static
VOID
SchanTranscriptHash(
    _In_ PSCHAN_CTX Ctx,
    _Out_writes_bytes_(SCHAN_MAX_HASH) PBYTE Digest)
{
    SchanHashData(SchanTls13Hash(Ctx), Ctx->Transcript.Data, Ctx->Transcript.Length, Digest);
}

static
VOID
SchanFinishedMac(
    _In_ PSCHAN_CTX Ctx,
    _In_ NCRYPT_KEY_HANDLE Traffic,
    _Out_writes_bytes_(SCHAN_MAX_HASH) PBYTE Verify)
{
    /* A failure leaves a value no peer can match */
    if (SchanTls13Finished(Ctx, Traffic, Verify) != SEC_E_OK)
        SchanRandom(Verify, SCHAN_MAX_HASH);
}

static
BOOLEAN
SchanAddTranscript(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    return SchanBufAppend(&Ctx->Transcript, Message, Size);
}

/* Signature schemes TLS 1.3 accepts, with the curve ECDSA is bound to */
static
BOOLEAN
SchanTls13SchemeUsable(
    _In_ USHORT Scheme,
    _In_ SCHAN_KEYTYPE KeyType,
    _In_ ULONG KeyBits)
{
    switch (Scheme)
    {
        case TLS_SIG_PSS_SHA256:
        case TLS_SIG_PSS_SHA384:
        case TLS_SIG_PSS_SHA512:
            return KeyType == SchanKeyRsa;
        case TLS_SIG_ECDSA_SHA256:
            return KeyType == SchanKeyEcdsa && KeyBits == 256;
        case TLS_SIG_ECDSA_SHA384:
            return KeyType == SchanKeyEcdsa && KeyBits == 384;
        case TLS_SIG_ECDSA_SHA512:
            return KeyType == SchanKeyEcdsa && KeyBits == 521;
        default:
            return FALSE;
    }
}

/* CertificateVerify input: 64 spaces, context string, a zero and the transcript hash */
static
BOOLEAN
SchanVerifyContent(
    _In_ PSCHAN_CTX Ctx,
    _In_ BOOLEAN FromServer,
    _Out_ PSCHAN_BUF Content)
{
    static const CHAR ServerLabel[] = "TLS 1.3, server CertificateVerify";
    static const CHAR ClientLabel[] = "TLS 1.3, client CertificateVerify";
    BYTE Pad[64];
    BYTE Digest[SCHAN_MAX_HASH];

    ZeroMemory(Content, sizeof(*Content));
    FillMemory(Pad, sizeof(Pad), 0x20);
    SchanTranscriptHash(Ctx, Digest);

    /* The labels include their terminating zero, which is the separator */
    return SchanBufAppend(Content, Pad, sizeof(Pad)) &&
           SchanBufAppend(Content, FromServer ? ServerLabel : ClientLabel, sizeof(ServerLabel)) &&
           SchanBufAppend(Content, Digest, SchanHashSize(SchanTls13Hash(Ctx)));
}

VOID
SchanTls13Cleanup(
    _Inout_ PSCHAN_CTX Ctx)
{
    ULONG i;

    for (i = 0; i < SCHAN_MAX_SHARES; i++)
        SchanEphemeralFree(&Ctx->Shares[i]);
    Ctx->ShareCount = 0;
    SchanBufFree(&Ctx->Cookie);
    SchanBufFree(&Ctx->PostPlain);
    Ctx->PostRecordSize = 0;
    SchanSslFreeKey(&Ctx->Secret);
    SchanSslFreeKey(&Ctx->ClientHsTraffic);
    SchanSslFreeKey(&Ctx->ServerHsTraffic);
    SchanSslFreeKey(&Ctx->ClientApTraffic);
    SchanSslFreeKey(&Ctx->ExporterSecret);
    SchanSslFreeKey(&Ctx->ResumptionSecret);
}

SECURITY_STATUS
SchanTls13MakeShares(
    _Inout_ PSCHAN_CTX Ctx)
{
    SECURITY_STATUS Status;
    ULONG i;

    for (i = 0; i < SCHAN_MAX_SHARES; i++)
        SchanEphemeralFree(&Ctx->Shares[i]);
    Ctx->ShareCount = 0;

    for (i = 0; i < ARRAYSIZE(SchanShareGroups); i++)
    {
        Status = SchanEphemeralCreate(&Ctx->Shares[Ctx->ShareCount], SchanShareGroups[i],
                                      TLS_VERSION_1_3, SCHAN_SHARE_SUITE);
        if (Status != SEC_E_OK)
            return Status;
        Ctx->ShareCount++;
    }
    return SEC_E_OK;
}

BOOLEAN
SchanTls13PutKeyShare(
    _In_ PSCHAN_CTX Ctx,
    _Inout_ PSCHAN_BUF Msg)
{
    BYTE Point[160];
    ULONG PointSize, i;
    SIZE_T Offset = Msg->Length;
    BOOLEAN Ok = SchanBufPut16(Msg, 0);

    for (i = 0; Ok && i < Ctx->ShareCount; i++)
    {
        PointSize = SchanEphemeralPublic(&Ctx->Shares[i], Point, sizeof(Point));
        Ok = PointSize != 0;
        Ok = Ok && SchanBufPut16(Msg, Ctx->Shares[i].Group);
        Ok = Ok && SchanBufPut16(Msg, PointSize);
        Ok = Ok && SchanBufAppend(Msg, Point, PointSize);
    }

    if (Ok)
        SchanBufPatch16(Msg, Offset, (ULONG)(Msg->Length - Offset - 2));
    return Ok;
}

/* Replaces the first ClientHello with its message_hash stand in, RFC 8446 section 4.4.1 */
static
BOOLEAN
SchanCollapseHello(
    _Inout_ PSCHAN_CTX Ctx)
{
    BYTE Digest[SCHAN_MAX_HASH];
    BYTE Header[4];
    ULONG Size = SchanHashSize(SchanTls13Hash(Ctx));

    SchanTranscriptHash(Ctx, Digest);
    Header[0] = TLS_HS_MESSAGE_HASH;
    Header[1] = 0;
    Header[2] = 0;
    Header[3] = (BYTE)Size;

    Ctx->Transcript.Length = 0;
    return SchanBufAppend(&Ctx->Transcript, Header, sizeof(Header)) &&
           SchanBufAppend(&Ctx->Transcript, Digest, Size);
}

static
SECURITY_STATUS
SchanSendCompatCcs(
    _Inout_ PSCHAN_CTX Ctx)
{
    static const BYTE Ccs = 1;

    if (Ctx->CcsSent)
        return SEC_E_OK;
    Ctx->CcsSent = TRUE;
    return SchanQueueRecord(Ctx, TLS_CONTENT_CCS, &Ccs, 1);
}

static
SECURITY_STATUS
SchanClientRetry(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size,
    _In_ USHORT Group,
    _In_opt_ PSCHAN_READER Cookie)
{
    SECURITY_STATUS Status;
    ULONG i;

    if (Ctx->Retried)
        return SchanFail(Ctx, TLS1_ALERT_UNEXPECTED_MESSAGE, SEC_E_ILLEGAL_MESSAGE);
    Ctx->Retried = TRUE;

    /* The retry has to change something we sent */
    if (Group)
    {
        if (!SchanGroupSupported(Group) || !SchanGroupOffered(Group))
            return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);
        for (i = 0; i < Ctx->ShareCount; i++)
        {
            if (Ctx->Shares[i].Group == Group)
                return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);
        }
    }
    else if (!Cookie)
    {
        return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);
    }

    if (!SchanCollapseHello(Ctx) || !SchanAddTranscript(Ctx, Message, Size))
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INSUFFICIENT_MEMORY);

    SchanBufFree(&Ctx->Cookie);
    if (Cookie && !SchanBufAppend(&Ctx->Cookie, Cookie->Ptr, Cookie->Left))
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INSUFFICIENT_MEMORY);

    if (Group)
    {
        for (i = 0; i < SCHAN_MAX_SHARES; i++)
            SchanEphemeralFree(&Ctx->Shares[i]);
        Ctx->ShareCount = 0;
        Status = SchanEphemeralCreate(&Ctx->Shares[0], Group, TLS_VERSION_1_3, SCHAN_SHARE_SUITE);
        if (Status != SEC_E_OK)
            return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);
        Ctx->ShareCount = 1;
    }

    Status = SchanSendCompatCcs(Ctx);
    if (Status == SEC_E_OK)
        Status = SchanClientHello(Ctx, TRUE);
    if (Status != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);
    return SEC_E_OK;
}

SECURITY_STATUS
SchanTls13ClientServerHello(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    SCHAN_READER Reader, Session, Exts, Ext, Key, CookieData;
    ULONG Version, SuiteId, Compression, Type, Value, i;
    PCBYTE Random;
    USHORT Group = 0;
    BOOLEAN Retry, HaveKey = FALSE, HaveCookie = FALSE;
    PCSCHAN_SUITE Suite;
    PSCHAN_EPHEMERAL Share = NULL;
    NCRYPT_KEY_HANDLE Peer = 0;
    SECURITY_STATUS Status;

    SchanReaderInit(&Reader, Message + 4, Size - 4);
    if (!SchanRead16(&Reader, &Version) ||
        !SchanReadBytes(&Reader, SCHAN_RANDOM_SIZE, &Random) ||
        !SchanReadVector(&Reader, 1, &Session) ||
        !SchanRead16(&Reader, &SuiteId) ||
        !SchanRead8(&Reader, &Compression) ||
        !SchanReadVector(&Reader, 2, &Exts) || Reader.Left)
    {
        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
    }

    Retry = RtlEqualMemory(Random, SchanRetryRandom, SCHAN_RANDOM_SIZE);

    if (Version != TLS_VERSION_1_2 || Compression != 0 ||
        Session.Left != Ctx->SessionIdSize || !RtlEqualMemory(Session.Ptr, Ctx->SessionId, Session.Left))
    {
        return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);
    }

    Suite = SchanFindSuite(SuiteId);
    if (!Suite || !SchanSuiteIsTls13(Suite) || !SchanSuiteAllowed(Ctx->Cred, Suite) ||
        (Ctx->Retried && Suite != Ctx->Suite))
    {
        return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);
    }

    while (Exts.Left)
    {
        if (!SchanRead16(&Exts, &Type) || !SchanReadVector(&Exts, 2, &Ext))
            return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);

        switch (Type)
        {
            case TLS_EXT_VERSIONS:
                if (!SchanRead16(&Ext, &Value) || Ext.Left)
                    return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
                if (Value != TLS_VERSION_1_3)
                    return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);
                break;

            case TLS_EXT_KEY_SHARE:
                if (!SchanRead16(&Ext, &Value))
                    return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
                Group = (USHORT)Value;
                if (!Retry)
                {
                    if (!SchanReadVector(&Ext, 2, &Key) || !Key.Left)
                        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
                    HaveKey = TRUE;
                }
                if (Ext.Left)
                    return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
                break;

            case TLS_EXT_COOKIE:
                if (!Retry || !SchanReadVector(&Ext, 2, &CookieData) || !CookieData.Left || Ext.Left)
                    return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);
                HaveCookie = TRUE;
                break;

            default:
                return SchanFail(Ctx, TLS1_ALERT_UNSUPPORTED_EXT, SEC_E_ILLEGAL_MESSAGE);
        }
    }

    Ctx->Suite = Suite;
    Ctx->Version = TLS_VERSION_1_3;
    Ctx->Protocol = SP_PROT_TLS1_3_CLIENT;

    if (Retry)
        return SchanClientRetry(Ctx, Message, Size, Group, HaveCookie ? &CookieData : NULL);

    if (!HaveKey)
        return SchanFail(Ctx, SCHAN_ALERT_MISSING_EXT, SEC_E_ILLEGAL_MESSAGE);

    for (i = 0; i < Ctx->ShareCount; i++)
    {
        if (Ctx->Shares[i].Group == Group)
            Share = &Ctx->Shares[i];
    }
    if (!Share)
        return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);

    Status = SchanEphemeralImportPeer(Share, Key.Ptr, (ULONG)Key.Left, &Peer);
    if (Status != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);

    CopyMemory(Ctx->ServerRandom, Random, SCHAN_RANDOM_SIZE);
    Ctx->Group = Group;
    Ctx->ExchangeBits = SchanGroupBits(Group);

    if (!SchanAddTranscript(Ctx, Message, Size))
    {
        SchanSslFreeKey(&Peer);
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INSUFFICIENT_MEMORY);
    }

    Status = SchanTls13HandshakeSecrets(Ctx, Share, Peer);
    SchanSslFreeKey(&Peer);
    if (Status == SEC_E_OK)
        Status = SchanTrafficKeys(&Ctx->Read, Ctx->Suite, &Ctx->ServerHsTraffic, FALSE);
    if (Status != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);

    for (i = 0; i < SCHAN_MAX_SHARES; i++)
        SchanEphemeralFree(&Ctx->Shares[i]);
    Ctx->ShareCount = 0;

    Ctx->State = SchanState13WaitExtensions;
    return SEC_E_OK;
}

static
SECURITY_STATUS
SchanClientExtensions(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    SCHAN_READER Reader, Exts, Ext;
    ULONG Type;
    SECURITY_STATUS Status;

    SchanReaderInit(&Reader, Message + 4, Size - 4);
    if (!SchanReadVector(&Reader, 2, &Exts) || Reader.Left)
        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);

    while (Exts.Left)
    {
        if (!SchanRead16(&Exts, &Type) || !SchanReadVector(&Exts, 2, &Ext))
            return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);

        switch (Type)
        {
            case TLS_EXT_SERVER_NAME:
                if (Ext.Left)
                    return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
                break;
            case TLS_EXT_GROUPS:
                break;
            case TLS_EXT_ALPN:
                Status = SchanClientTakeAlpn(Ctx, &Ext);
                if (Status != SEC_E_OK)
                    return Status;
                break;
            default:
                return SchanFail(Ctx, TLS1_ALERT_UNSUPPORTED_EXT, SEC_E_ILLEGAL_MESSAGE);
        }
    }

    Ctx->State = SchanState13WaitCertificate;
    return SchanAddTranscript(Ctx, Message, Size) ? SEC_E_OK : SEC_E_INSUFFICIENT_MEMORY;
}

static
SECURITY_STATUS
SchanClientCertRequest13(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    SCHAN_READER Reader, Context, Exts, Ext, List;
    ULONG Type, Value;
    BOOLEAN HaveSchemes = FALSE;

    if (Ctx->CertRequested)
        return SchanFail(Ctx, TLS1_ALERT_UNEXPECTED_MESSAGE, SEC_E_ILLEGAL_MESSAGE);

    SchanReaderInit(&Reader, Message + 4, Size - 4);
    if (!SchanReadVector(&Reader, 1, &Context) ||
        !SchanReadVector(&Reader, 2, &Exts) || Reader.Left)
    {
        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
    }

    /* The context is empty during the handshake */
    if (Context.Left)
        return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);

    Ctx->PeerSigCount = 0;
    while (Exts.Left)
    {
        if (!SchanRead16(&Exts, &Type) || !SchanReadVector(&Exts, 2, &Ext))
            return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
        if (Type != TLS_EXT_SIG_ALGS)
            continue;

        if (!SchanReadVector(&Ext, 2, &List))
            return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
        HaveSchemes = TRUE;
        while (SchanRead16(&List, &Value))
        {
            if (Ctx->PeerSigCount < SCHAN_MAX_SIG_SCHEMES)
                Ctx->PeerSigSchemes[Ctx->PeerSigCount++] = (USHORT)Value;
        }
    }

    if (!HaveSchemes)
        return SchanFail(Ctx, SCHAN_ALERT_MISSING_EXT, SEC_E_ILLEGAL_MESSAGE);

    Ctx->CertContextSize = 0;
    Ctx->CertRequested = TRUE;
    return SchanAddTranscript(Ctx, Message, Size) ? SEC_E_OK : SEC_E_INSUFFICIENT_MEMORY;
}

static
SECURITY_STATUS
SchanPeerCertificate13(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    SCHAN_READER Reader, Context, Entries, Data, Exts, Flat;
    SCHAN_BUF List = { 0 };
    SECURITY_STATUS Status;
    BOOLEAN Ok = TRUE;

    SchanReaderInit(&Reader, Message + 4, Size - 4);
    if (!SchanReadVector(&Reader, 1, &Context) ||
        !SchanReadVector(&Reader, 3, &Entries) || Reader.Left)
    {
        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
    }
    if (Context.Left != (Ctx->Server ? Ctx->CertContextSize : 0) ||
        !RtlEqualMemory(Context.Ptr, Ctx->CertContext, Context.Left))
    {
        return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);
    }

    /* A client may answer a certificate request with an empty list */
    if (!Entries.Left)
    {
        if (!Ctx->Server)
            return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
        Ctx->State = SchanState13WaitFinished;
        return SchanAddTranscript(Ctx, Message, Size) ? SEC_E_OK : SEC_E_INSUFFICIENT_MEMORY;
    }

    /* Keep a stapled OCSP response of the leaf, drop the other entry extensions */
    while (Ok && Entries.Left)
    {
        if (!SchanReadVector(&Entries, 3, &Data) || !Data.Left || !SchanReadVector(&Entries, 2, &Exts))
        {
            SchanBufFree(&List);
            return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
        }
        while (!Ctx->Server && !List.Length && Exts.Left)
        {
            SCHAN_READER Ext;
            ULONG ExtType;

            if (!SchanRead16(&Exts, &ExtType) || !SchanReadVector(&Exts, 2, &Ext))
            {
                SchanBufFree(&List);
                return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
            }
            if (ExtType != TLS_EXT_STATUS_REQUEST)
                continue;
            if (!SchanWantsStatus(Ctx))
            {
                SchanBufFree(&List);
                return SchanFail(Ctx, TLS1_ALERT_UNSUPPORTED_EXT, SEC_E_ILLEGAL_MESSAGE);
            }
            Status = SchanTakeOcspResponse(Ctx, &Ext);
            if (Status != SEC_E_OK)
            {
                SchanBufFree(&List);
                return Status;
            }
        }
        Ok = SchanBufPut24(&List, (ULONG)Data.Left) && SchanBufAppend(&List, Data.Ptr, Data.Left);
    }
    if (!Ok)
    {
        SchanBufFree(&List);
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INSUFFICIENT_MEMORY);
    }

    SchanReaderInit(&Flat, List.Data, List.Length);
    Status = SchanStorePeerCertificates(Ctx, &Flat);
    SchanBufFree(&List);
    if (Status != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_BAD_CERTIFICATE, Status == SEC_E_ILLEGAL_MESSAGE ? Status : SEC_E_CERT_UNKNOWN);

    if (Ctx->PeerKey.Type != SchanKeyRsa && Ctx->PeerKey.Type != SchanKeyEcdsa)
        return SchanFail(Ctx, TLS1_ALERT_UNSUPPORTED_CERT, SEC_E_CERT_UNKNOWN);

    if (!Ctx->Server)
    {
        Status = SchanVerifyServerChain(Ctx);
        if (Status != SEC_E_OK)
            return Status;
    }

    Ctx->PeerSentCert = TRUE;
    Ctx->State = SchanState13WaitCertVerify;
    return SchanAddTranscript(Ctx, Message, Size) ? SEC_E_OK : SEC_E_INSUFFICIENT_MEMORY;
}

static
SECURITY_STATUS
SchanPeerCertVerify13(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    SCHAN_READER Reader, Sig;
    SCHAN_BUF Content;
    ULONG Scheme;
    SECURITY_STATUS Status;

    SchanReaderInit(&Reader, Message + 4, Size - 4);
    if (!SchanRead16(&Reader, &Scheme) || !SchanReadVector(&Reader, 2, &Sig) || Reader.Left)
        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);

    if (!SchanVerifySchemeKnown((USHORT)Scheme) ||
        !SchanTls13SchemeUsable((USHORT)Scheme, Ctx->PeerKey.Type, Ctx->PeerKey.Bits))
    {
        return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);
    }

    if (!SchanVerifyContent(Ctx, !Ctx->Server, &Content))
    {
        SchanBufFree(&Content);
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INSUFFICIENT_MEMORY);
    }

    Status = SchanPubKeyVerify(&Ctx->PeerKey, (USHORT)Scheme, Content.Data, Content.Length, Sig.Ptr, Sig.Left);
    SchanBufFree(&Content);
    if (Status != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_DECRYPT_ERROR, SEC_E_MESSAGE_ALTERED);

    Ctx->State = SchanState13WaitFinished;
    return SchanAddTranscript(Ctx, Message, Size) ? SEC_E_OK : SEC_E_INSUFFICIENT_MEMORY;
}

USHORT
SchanTls13PickScheme(
    _In_ PSCHAN_CTX Ctx)
{
    PSCHAN_PRIVKEY Key = &Ctx->Cred->Key;
    ULONG i;

    if (!Ctx->Cred->Cert)
        return 0;

    for (i = 0; i < Ctx->PeerSigCount; i++)
    {
        if (SchanTls13SchemeUsable(Ctx->PeerSigSchemes[i], Key->Type, Key->Bits) &&
            SchanPrivKeyCanSign(Key, Ctx->PeerSigSchemes[i]))
        {
            return Ctx->PeerSigSchemes[i];
        }
    }
    return 0;
}

static
SECURITY_STATUS
SchanSendCertificate13(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ BOOLEAN WithCert)
{
    PSCHAN_CRED Cred = Ctx->Cred;
    SCHAN_BUF Msg;
    SIZE_T Offset;
    ULONG i;
    BOOLEAN Ok;

    Ok = SchanBeginMessage(&Msg, TLS_HS_CERTIFICATE);
    Ok = Ok && SchanBufPut8(&Msg, Ctx->CertContextSize);
    Ok = Ok && SchanBufAppend(&Msg, Ctx->CertContext, Ctx->CertContextSize);
    Offset = Msg.Length;
    Ok = Ok && SchanBufPut24(&Msg, 0);

    if (Ok && WithCert)
    {
        Ok = SchanBufPut24(&Msg, Cred->Cert->cbCertEncoded);
        Ok = Ok && SchanBufAppend(&Msg, Cred->Cert->pbCertEncoded, Cred->Cert->cbCertEncoded);
        Ok = Ok && SchanBufPut16(&Msg, 0);
        for (i = 0; Ok && i < Cred->ChainCount; i++)
        {
            Ok = SchanBufPut24(&Msg, Cred->Chain[i]->cbCertEncoded);
            Ok = Ok && SchanBufAppend(&Msg, Cred->Chain[i]->pbCertEncoded, Cred->Chain[i]->cbCertEncoded);
            Ok = Ok && SchanBufPut16(&Msg, 0);
        }
    }

    if (!Ok)
    {
        SchanBufFree(&Msg);
        return SEC_E_INSUFFICIENT_MEMORY;
    }
    SchanBufPatch24(&Msg, Offset, (ULONG)(Msg.Length - Offset - 3));
    return SchanSendMessage(Ctx, &Msg);
}

static
SECURITY_STATUS
SchanSendCertVerify13(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ USHORT Scheme)
{
    SCHAN_BUF Content, Sig = { 0 }, Msg;
    SECURITY_STATUS Status;
    BOOLEAN Ok;

    if (!SchanVerifyContent(Ctx, Ctx->Server, &Content))
    {
        SchanBufFree(&Content);
        return SEC_E_INSUFFICIENT_MEMORY;
    }

    Status = SchanPrivKeySign(&Ctx->Cred->Key, Scheme, Content.Data, Content.Length, &Sig);
    SchanBufFree(&Content);
    if (Status != SEC_E_OK)
    {
        SchanBufFree(&Sig);
        return Status;
    }

    Ok = SchanBeginMessage(&Msg, TLS_HS_CERT_VERIFY);
    Ok = Ok && SchanBufPut16(&Msg, Scheme);
    Ok = Ok && SchanBufPut16(&Msg, (ULONG)Sig.Length);
    Ok = Ok && SchanBufAppend(&Msg, Sig.Data, Sig.Length);
    SchanBufFree(&Sig);
    if (!Ok)
    {
        SchanBufFree(&Msg);
        return SEC_E_INSUFFICIENT_MEMORY;
    }
    return SchanSendMessage(Ctx, &Msg);
}

/* Client flight after the server Finished, sent at once or after SEC_I_INCOMPLETE_CREDENTIALS */
SECURITY_STATUS
SchanTls13ClientFlight(
    _Inout_ PSCHAN_CTX Ctx)
{
    BYTE Verify[SCHAN_MAX_HASH];
    ULONG HashSize = SchanHashSize(SchanTls13Hash(Ctx));
    SCHAN_BUF Msg;
    USHORT Scheme = 0;
    SECURITY_STATUS Status;

    Status = SchanSendCompatCcs(Ctx);
    if (Status == SEC_E_OK)
        Status = SchanTrafficKeys(&Ctx->Write, Ctx->Suite, &Ctx->ClientHsTraffic, FALSE);

    if (Status == SEC_E_OK && Ctx->CertRequested)
    {
        Scheme = SchanTls13PickScheme(Ctx);
        Status = SchanSendCertificate13(Ctx, Scheme != 0);
        Ctx->SentClientCert = (Scheme != 0);
        if (Status == SEC_E_OK && Scheme)
            Status = SchanSendCertVerify13(Ctx, Scheme);
    }

    if (Status == SEC_E_OK)
    {
        SchanFinishedMac(Ctx, Ctx->ClientHsTraffic, Verify);
        if (!SchanBeginMessage(&Msg, TLS_HS_FINISHED) || !SchanBufAppend(&Msg, Verify, HashSize))
        {
            SchanBufFree(&Msg);
            Status = SEC_E_INSUFFICIENT_MEMORY;
        }
        else
        {
            Status = SchanSendMessage(Ctx, &Msg);
        }
    }

    if (Status == SEC_E_OK)
        Status = SchanTls13ResumptionSecret(Ctx);
    if (Status == SEC_E_OK)
        Status = SchanTrafficKeys(&Ctx->Write, Ctx->Suite, &Ctx->ClientApTraffic, TRUE);
    if (Status != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);

    SchanSslFreeKey(&Ctx->ClientHsTraffic);
    SchanSslFreeKey(&Ctx->ServerHsTraffic);
    SchanBufFree(&Ctx->Transcript);
    SchanBufFree(&Ctx->Cookie);
    Ctx->State = SchanStateConnected;
    return SEC_E_OK;
}

static
SECURITY_STATUS
SchanClientFinished13(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    BYTE Verify[SCHAN_MAX_HASH];
    NCRYPT_KEY_HANDLE ServerAp = 0;
    ULONG HashSize = SchanHashSize(SchanTls13Hash(Ctx));
    SECURITY_STATUS Status;

    if (Size != 4 + HashSize)
        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);

    SchanFinishedMac(Ctx, Ctx->ServerHsTraffic, Verify);
    if (!SchanTimingSafeEqual(Verify, Message + 4, HashSize))
        return SchanFail(Ctx, TLS1_ALERT_DECRYPT_ERROR, SEC_E_MESSAGE_ALTERED);

    if (!SchanAddTranscript(Ctx, Message, Size))
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INSUFFICIENT_MEMORY);

    /* Application secrets cover the transcript up to the server Finished */
    SchanSslFreeKey(&Ctx->ClientApTraffic);
    Status = SchanTls13AppSecrets(Ctx, &Ctx->ClientApTraffic, &ServerAp);
    if (Status == SEC_E_OK)
        Status = SchanTrafficKeys(&Ctx->Read, Ctx->Suite, &ServerAp, TRUE);
    SchanSslFreeKey(&ServerAp);
    if (Status != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);

    if (SchanClientCredsDeferred(Ctx))
        return SEC_I_INCOMPLETE_CREDENTIALS;
    return SchanTls13ClientFlight(Ctx);
}

/* Server side */

static
SECURITY_STATUS
SchanSendServerHello13(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ BOOLEAN Retry)
{
    SCHAN_BUF Msg;
    BYTE Point[160];
    ULONG PointSize = 0;
    SIZE_T Offset, Inner;
    BOOLEAN Ok;

    if (!Retry)
    {
        PointSize = SchanEphemeralPublic(&Ctx->Ephemeral, Point, sizeof(Point));
        if (!PointSize)
            return SEC_E_INTERNAL_ERROR;
    }

    Ok = SchanBeginMessage(&Msg, TLS_HS_SERVER_HELLO);
    Ok = Ok && SchanBufPut16(&Msg, TLS_VERSION_1_2);
    Ok = Ok && SchanBufAppend(&Msg, Retry ? SchanRetryRandom : Ctx->ServerRandom, SCHAN_RANDOM_SIZE);
    Ok = Ok && SchanBufPut8(&Msg, Ctx->SessionIdSize);
    Ok = Ok && SchanBufAppend(&Msg, Ctx->SessionId, Ctx->SessionIdSize);
    Ok = Ok && SchanBufPut16(&Msg, Ctx->Suite->Id);
    Ok = Ok && SchanBufPut8(&Msg, 0);

    Offset = Msg.Length;
    Ok = Ok && SchanBufPut16(&Msg, 0);

    Inner = SchanBeginExtension(&Msg, TLS_EXT_VERSIONS);
    Ok = Ok && SchanBufPut16(&Msg, TLS_VERSION_1_3);
    SchanEndExtension(&Msg, Inner);

    Inner = SchanBeginExtension(&Msg, TLS_EXT_KEY_SHARE);
    if (Retry)
    {
        Ok = Ok && SchanBufPut16(&Msg, Ctx->HrrGroup);
    }
    else
    {
        Ok = Ok && SchanBufPut16(&Msg, Ctx->Group);
        Ok = Ok && SchanBufPut16(&Msg, PointSize);
        Ok = Ok && SchanBufAppend(&Msg, Point, PointSize);
    }
    SchanEndExtension(&Msg, Inner);

    if (!Ok)
    {
        SchanBufFree(&Msg);
        return SEC_E_INSUFFICIENT_MEMORY;
    }
    SchanBufPatch16(&Msg, Offset, (ULONG)(Msg.Length - Offset - 2));
    return SchanSendMessage(Ctx, &Msg);
}

static
SECURITY_STATUS
SchanSendCertRequest13(
    _Inout_ PSCHAN_CTX Ctx)
{
    static const USHORT Schemes[] =
    {
        TLS_SIG_ECDSA_SHA256,
        TLS_SIG_ECDSA_SHA384,
        TLS_SIG_ECDSA_SHA512,
        TLS_SIG_PSS_SHA256,
        TLS_SIG_PSS_SHA384,
        TLS_SIG_PSS_SHA512
    };
    SCHAN_BUF Msg;
    SIZE_T Offset, Inner;
    ULONG i;
    BOOLEAN Ok;

    Ok = SchanBeginMessage(&Msg, TLS_HS_CERT_REQUEST);
    Ok = Ok && SchanBufPut8(&Msg, 0);
    Offset = Msg.Length;
    Ok = Ok && SchanBufPut16(&Msg, 0);

    Inner = SchanBeginExtension(&Msg, TLS_EXT_SIG_ALGS);
    Ok = Ok && SchanBufPut16(&Msg, ARRAYSIZE(Schemes) * 2);
    for (i = 0; Ok && i < ARRAYSIZE(Schemes); i++)
        Ok = SchanBufPut16(&Msg, Schemes[i]);
    SchanEndExtension(&Msg, Inner);

    if (!Ok)
    {
        SchanBufFree(&Msg);
        return SEC_E_INSUFFICIENT_MEMORY;
    }
    SchanBufPatch16(&Msg, Offset, (ULONG)(Msg.Length - Offset - 2));

    Ctx->CertContextSize = 0;
    Ctx->CertRequested = TRUE;
    return SchanSendMessage(Ctx, &Msg);
}

/* Picks the most preferred group the client sent a key share for */
static
BOOLEAN
SchanFindClientShare(
    _In_ PSCHAN_READER Shares,
    _Out_ PUSHORT Group,
    _Out_ PSCHAN_READER Chosen,
    _Out_ PBOOLEAN Malformed)
{
    SCHAN_READER List, Key;
    USHORT Seen[SCHAN_MAX_GROUPS];
    ULONG Value, Count = 0, Rank, Best = 0xFFFFFFFF, i;

    *Group = 0;
    *Malformed = FALSE;
    ZeroMemory(Chosen, sizeof(*Chosen));

    List = *Shares;
    while (List.Left)
    {
        if (!SchanRead16(&List, &Value) || !SchanReadVector(&List, 2, &Key) || !Key.Left)
        {
            *Malformed = TRUE;
            return FALSE;
        }

        /* Each group may appear once */
        for (i = 0; i < Count; i++)
        {
            if (Seen[i] == Value)
            {
                *Malformed = TRUE;
                return FALSE;
            }
        }
        if (Count < ARRAYSIZE(Seen))
            Seen[Count++] = (USHORT)Value;

        for (Rank = 0; SchanPreferredGroup(Rank); Rank++)
        {
            if (SchanPreferredGroup(Rank) == Value)
                break;
        }
        if (SchanPreferredGroup(Rank) && Rank < Best && SchanGroupSupported((USHORT)Value))
        {
            Best = Rank;
            *Group = (USHORT)Value;
            *Chosen = Key;
        }
    }
    return *Group != 0;
}

static
SECURITY_STATUS
SchanServerRetry(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    SECURITY_STATUS Status;
    USHORT Group = 0;
    ULONG Rank;

    if (Ctx->Retried)
        return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);

    for (Rank = 0; SchanPreferredGroup(Rank) && !Group; Rank++)
    {
        if (SchanListHas(Ctx->PeerGroups, Ctx->PeerGroupCount, SchanPreferredGroup(Rank)) &&
            SchanGroupSupported(SchanPreferredGroup(Rank)))
        {
            Group = SchanPreferredGroup(Rank);
        }
    }
    if (!Group)
        return SchanFail(Ctx, TLS1_ALERT_HANDSHAKE_FAILURE, SEC_E_ALGORITHM_MISMATCH);

    Ctx->Retried = TRUE;
    Ctx->HrrGroup = Group;

    if (!SchanAddTranscript(Ctx, Message, Size) || !SchanCollapseHello(Ctx))
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INSUFFICIENT_MEMORY);

    Status = SchanSendServerHello13(Ctx, TRUE);
    if (Status == SEC_E_OK && Ctx->SessionIdSize)
        Status = SchanSendCompatCcs(Ctx);
    if (Status != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);

    Ctx->State = SchanStateServerWaitClientHello;
    return SEC_E_OK;
}

static
SECURITY_STATUS
SchanServerFlight13(
    _Inout_ PSCHAN_CTX Ctx)
{
    BYTE Verify[SCHAN_MAX_HASH];
    NCRYPT_KEY_HANDLE ServerAp = 0;
    ULONG HashSize = SchanHashSize(SchanTls13Hash(Ctx));
    SCHAN_BUF Msg;
    SIZE_T Offset;
    SECURITY_STATUS Status;
    BOOLEAN Ok;

    if (Ctx->SessionIdSize)
    {
        Status = SchanSendCompatCcs(Ctx);
        if (Status != SEC_E_OK)
            return Status;
    }

    Status = SchanTrafficKeys(&Ctx->Write, Ctx->Suite, &Ctx->ServerHsTraffic, FALSE);
    if (Status == SEC_E_OK)
        Status = SchanTrafficKeys(&Ctx->Read, Ctx->Suite, &Ctx->ClientHsTraffic, FALSE);
    if (Status != SEC_E_OK)
        return Status;

    /* EncryptedExtensions */
    Ok = SchanBeginMessage(&Msg, TLS_HS_ENCRYPTED_EXT);
    Offset = Msg.Length;
    Ok = Ok && SchanBufPut16(&Msg, 0) && SchanPutAlpnChoice(Ctx, &Msg);
    if (Ok)
        SchanBufPatch16(&Msg, Offset, (ULONG)(Msg.Length - Offset - 2));
    if (!Ok)
    {
        SchanBufFree(&Msg);
        return SEC_E_INSUFFICIENT_MEMORY;
    }
    Status = SchanSendMessage(Ctx, &Msg);

    if (Status == SEC_E_OK && (Ctx->ReqFlags & ASC_REQ_MUTUAL_AUTH))
        Status = SchanSendCertRequest13(Ctx);
    if (Status == SEC_E_OK)
        Status = SchanSendCertificate13(Ctx, TRUE);
    if (Status == SEC_E_OK)
        Status = SchanSendCertVerify13(Ctx, Ctx->SignScheme);
    if (Status != SEC_E_OK)
        return Status;

    SchanFinishedMac(Ctx, Ctx->ServerHsTraffic, Verify);
    if (!SchanBeginMessage(&Msg, TLS_HS_FINISHED) || !SchanBufAppend(&Msg, Verify, HashSize))
    {
        SchanBufFree(&Msg);
        return SEC_E_INSUFFICIENT_MEMORY;
    }
    Status = SchanSendMessage(Ctx, &Msg);
    if (Status != SEC_E_OK)
        return Status;

    /* Application secrets cover the transcript up to the server Finished */
    SchanSslFreeKey(&Ctx->ClientApTraffic);
    Status = SchanTls13AppSecrets(Ctx, &Ctx->ClientApTraffic, &ServerAp);
    if (Status == SEC_E_OK)
        Status = SchanTrafficKeys(&Ctx->Write, Ctx->Suite, &ServerAp, TRUE);
    SchanSslFreeKey(&ServerAp);
    if (Status != SEC_E_OK)
        return Status;

    Ctx->State = Ctx->CertRequested ? SchanState13WaitCertificate : SchanState13WaitFinished;
    return SEC_E_OK;
}

SECURITY_STATUS
SchanTls13ServerClientHello(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size,
    _In_reads_(SuiteCount) const USHORT *Suites,
    _In_ ULONG SuiteCount,
    _In_opt_ PSCHAN_READER Shares,
    _Out_ PBOOLEAN Handled)
{
    PCSCHAN_SUITE Suite = NULL, Candidate;
    SCHAN_READER Chosen;
    USHORT Scheme, Group = 0;
    BOOLEAN Malformed = FALSE;
    NCRYPT_KEY_HANDLE Peer = 0;
    ULONG i, j;
    SECURITY_STATUS Status;

    *Handled = FALSE;

    for (i = 0; i < SchanSuiteCount() && !Suite; i++)
    {
        Candidate = SchanSuiteAt(i);
        if (!SchanSuiteIsTls13(Candidate) || !SchanSuiteAllowed(Ctx->Cred, Candidate))
            continue;
        for (j = 0; j < SuiteCount; j++)
        {
            if (Suites[j] == Candidate->Id)
            {
                Suite = Candidate;
                break;
            }
        }
    }

    /* Without a common suite or a usable signature the TLS 1.2 path decides */
    Scheme = SchanTls13PickScheme(Ctx);
    if (!Suite || !Scheme)
    {
        if (Ctx->Retried)
            return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);
        return SEC_E_OK;
    }
    *Handled = TRUE;

    if (Ctx->Retried && Suite != Ctx->Suite)
        return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);

    Ctx->Suite = Suite;
    Ctx->Version = TLS_VERSION_1_3;
    Ctx->Protocol = SP_PROT_TLS1_3_SERVER;
    Ctx->SignScheme = Scheme;

    if (Shares)
        SchanFindClientShare(Shares, &Group, &Chosen, &Malformed);
    if (Malformed)
        return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);
    if (!Group)
        return SchanServerRetry(Ctx, Message, Size);
    if (Ctx->Retried && Group != Ctx->HrrGroup)
        return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);

    Status = SchanEphemeralCreate(&Ctx->Ephemeral, Group, TLS_VERSION_1_3, Suite->Id);
    if (Status != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);
    Status = SchanEphemeralImportPeer(&Ctx->Ephemeral, Chosen.Ptr, (ULONG)Chosen.Left, &Peer);
    if (Status != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);

    Ctx->Group = Group;
    Ctx->ExchangeBits = SchanGroupBits(Group);

    if (!SchanRandom(Ctx->ServerRandom, SCHAN_RANDOM_SIZE) || !SchanAddTranscript(Ctx, Message, Size))
    {
        SchanSslFreeKey(&Peer);
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INTERNAL_ERROR);
    }

    /* The handshake secrets need the transcript through ServerHello */
    Status = SchanSendServerHello13(Ctx, FALSE);
    if (Status == SEC_E_OK)
        Status = SchanTls13HandshakeSecrets(Ctx, &Ctx->Ephemeral, Peer);
    SchanSslFreeKey(&Peer);
    if (Status == SEC_E_OK)
        Status = SchanServerFlight13(Ctx);
    if (Status != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);
    return SEC_E_OK;
}

static
SECURITY_STATUS
SchanServerFinished13(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    BYTE Verify[SCHAN_MAX_HASH];
    ULONG HashSize = SchanHashSize(SchanTls13Hash(Ctx));
    SECURITY_STATUS Status;

    if (Size != 4 + HashSize)
        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);

    SchanFinishedMac(Ctx, Ctx->ClientHsTraffic, Verify);
    if (!SchanTimingSafeEqual(Verify, Message + 4, HashSize))
        return SchanFail(Ctx, TLS1_ALERT_DECRYPT_ERROR, SEC_E_MESSAGE_ALTERED);

    if (!SchanAddTranscript(Ctx, Message, Size))
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INSUFFICIENT_MEMORY);
    Status = SchanTls13ResumptionSecret(Ctx);
    if (Status == SEC_E_OK)
        Status = SchanTrafficKeys(&Ctx->Read, Ctx->Suite, &Ctx->ClientApTraffic, TRUE);
    if (Status != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);

    SchanSslFreeKey(&Ctx->ClientHsTraffic);
    SchanSslFreeKey(&Ctx->ServerHsTraffic);
    SchanEphemeralFree(&Ctx->Ephemeral);
    SchanBufFree(&Ctx->Transcript);
    Ctx->State = SchanStateConnected;
    return SEC_E_OK;
}

SECURITY_STATUS
SchanTls13Message(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    UCHAR Type = Message[0];

    switch (Ctx->State)
    {
        case SchanState13WaitExtensions:
            if (Type == TLS_HS_ENCRYPTED_EXT && !Ctx->Server)
                return SchanClientExtensions(Ctx, Message, Size);
            break;

        case SchanState13WaitCertificate:
            if (Type == TLS_HS_CERT_REQUEST && !Ctx->Server)
                return SchanClientCertRequest13(Ctx, Message, Size);
            if (Type == TLS_HS_CERTIFICATE)
                return SchanPeerCertificate13(Ctx, Message, Size);
            break;

        case SchanState13WaitCertVerify:
            if (Type == TLS_HS_CERT_VERIFY)
                return SchanPeerCertVerify13(Ctx, Message, Size);
            break;

        case SchanState13WaitFinished:
            if (Type == TLS_HS_FINISHED)
                return Ctx->Server ? SchanServerFinished13(Ctx, Message, Size) : SchanClientFinished13(Ctx, Message, Size);
            break;

        default:
            break;
    }

    return SchanFail(Ctx, TLS1_ALERT_UNEXPECTED_MESSAGE, SEC_E_ILLEGAL_MESSAGE);
}

static
SECURITY_STATUS
SchanClientNewTicket(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    SCHAN_READER Reader, Nonce, Ticket, Exts;
    PCBYTE Fixed;

    /* ticket_lifetime and ticket_age_add, then the vectors */
    SchanReaderInit(&Reader, Message + 4, Size - 4);
    if (!SchanReadBytes(&Reader, 8, &Fixed) ||
        !SchanReadVector(&Reader, 1, &Nonce) ||
        !SchanReadVector(&Reader, 2, &Ticket) || !Ticket.Left ||
        !SchanReadVector(&Reader, 2, &Exts) || Reader.Left)
    {
        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_INVALID_TOKEN);
    }

    /* Resumption is not offered, so the ticket is only validated */
    return SEC_E_OK;
}

static
SECURITY_STATUS
SchanPeerKeyUpdate(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    if (Size != 5)
        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_INVALID_TOKEN);
    if (Message[4] > 1)
        return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_INVALID_TOKEN);

    /* The reply goes out with the next EncryptMessage */
    if (Message[4] == 1)
        Ctx->KeyUpdatePending = TRUE;

    if (SchanTrafficUpdate(&Ctx->Read) != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INTERNAL_ERROR);
    return SEC_E_OK;
}

SECURITY_STATUS
SchanTls13PostHandshake(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    switch (Message[0])
    {
        case TLS_HS_NEW_TICKET:
            if (!Ctx->Server)
                return SchanClientNewTicket(Ctx, Message, Size);
            break;

        case TLS_HS_KEY_UPDATE:
            return SchanPeerKeyUpdate(Ctx, Message, Size);

        default:
            break;
    }

    return SchanFail(Ctx, TLS1_ALERT_UNEXPECTED_MESSAGE, SEC_E_ILLEGAL_MESSAGE);
}

BOOLEAN
SchanTls13KeyUpdateDue(
    _In_ PSCHAN_CTX Ctx)
{
    if (Ctx->Version != TLS_VERSION_1_3)
        return FALSE;
    return Ctx->KeyUpdatePending || Ctx->Write.Sequence >= SCHAN_MAX_RECORDS_PER_KEY;
}

SIZE_T
SchanTls13KeyUpdateSize(VOID)
{
    return SCHAN_RECORD_HEADER + sizeof(SchanKeyUpdateMessage) + 1 + SCHAN_TLS13_TAG;
}

/* KeyUpdate(update_not_requested) under the old key, then the write key moves on */
SECURITY_STATUS
SchanTls13SealKeyUpdate(
    _Inout_ PSCHAN_CTX Ctx,
    _Inout_ PSCHAN_BUF Out)
{
    SECURITY_STATUS Status;

    Status = SchanSealRecord(&Ctx->Write, TLS_CONTENT_HANDSHAKE, TLS_VERSION_1_2,
                             SchanKeyUpdateMessage, sizeof(SchanKeyUpdateMessage), Out);
    if (Status != SEC_E_OK)
        return Status;

    Status = SchanTrafficUpdate(&Ctx->Write);
    if (Status == SEC_E_OK)
        Ctx->KeyUpdatePending = FALSE;
    return Status;
}
