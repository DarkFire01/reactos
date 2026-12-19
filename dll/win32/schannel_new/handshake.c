/*
 * PROJECT:     ReactOS Schannel
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     TLS client and server handshake
 */

#include "schanp.h"

#define NDEBUG
#include <debug.h>

/* Signature schemes we can verify, in the order we advertise them */
static const USHORT SchanVerifySchemes[] =
{
    TLS_SIG_ECDSA_SHA256,
    TLS_SIG_ECDSA_SHA384,
    TLS_SIG_ECDSA_SHA512,
    TLS_SIG_PSS_SHA256,
    TLS_SIG_PSS_SHA384,
    TLS_SIG_PSS_SHA512,
    TLS_SIG_RSA_SHA256,
    TLS_SIG_RSA_SHA384,
    TLS_SIG_RSA_SHA512,
    TLS_SIG_ECDSA_SHA1,
    TLS_SIG_RSA_SHA1
};

/* Key exchange groups in preference order */
static const USHORT SchanGroups[] =
{
    TLS_GROUP_X25519,
    TLS_GROUP_P256,
    TLS_GROUP_P384
};

SECURITY_STATUS
SchanFail(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ UCHAR Alert,
    _In_ SECURITY_STATUS Status)
{
    if (Ctx->State != SchanStateFailed)
    {
        Ctx->State = SchanStateFailed;
        Ctx->AlertLevel = TLS_ALERT_LEVEL_FATAL;
        Ctx->AlertNumber = Alert;
        SchanQueueAlert(Ctx, TLS_ALERT_LEVEL_FATAL, Alert);
    }
    return Status;
}

static
BOOLEAN
SchanTranscriptAdd(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    return SchanBufAppend(&Ctx->Transcript, Message, Size);
}

BOOLEAN
SchanBeginMessage(
    _Out_ PSCHAN_BUF Msg,
    _In_ UCHAR Type)
{
    ZeroMemory(Msg, sizeof(*Msg));
    return SchanBufPut8(Msg, Type) && SchanBufPut24(Msg, 0);
}

SECURITY_STATUS
SchanSendMessage(
    _Inout_ PSCHAN_CTX Ctx,
    _Inout_ PSCHAN_BUF Msg)
{
    SECURITY_STATUS Status;

    SchanBufPatch24(Msg, 1, (ULONG)(Msg->Length - 4));
    if (!SchanTranscriptAdd(Ctx, Msg->Data, Msg->Length))
    {
        SchanBufFree(Msg);
        return SEC_E_INSUFFICIENT_MEMORY;
    }
    Status = SchanQueueRecord(Ctx, TLS_CONTENT_HANDSHAKE, Msg->Data, Msg->Length);
    SchanBufFree(Msg);
    return Status;
}

BOOLEAN
SchanListHas(
    _In_reads_(Count) const USHORT *List,
    _In_ ULONG Count,
    _In_ USHORT Value)
{
    ULONG i;

    for (i = 0; i < Count; i++)
    {
        if (List[i] == Value)
            return TRUE;
    }
    return FALSE;
}

BOOLEAN
SchanTimingSafeEqual(
    _In_reads_bytes_(Size) PCBYTE A,
    _In_reads_bytes_(Size) PCBYTE B,
    _In_ SIZE_T Size)
{
    BYTE Diff = 0;
    SIZE_T i;

    for (i = 0; i < Size; i++)
        Diff |= A[i] ^ B[i];
    return Diff == 0;
}

BOOLEAN
SchanVerifySchemeKnown(
    _In_ USHORT Scheme)
{
    return SchanListHas(SchanVerifySchemes, ARRAYSIZE(SchanVerifySchemes), Scheme);
}

BOOLEAN
SchanGroupOffered(
    _In_ USHORT Group)
{
    return SchanListHas(SchanGroups, ARRAYSIZE(SchanGroups), Group);
}

USHORT
SchanPreferredGroup(
    _In_ ULONG Index)
{
    return (Index < ARRAYSIZE(SchanGroups)) ? SchanGroups[Index] : 0;
}

/* Puts the extension header and returns the offset of its length field */
SIZE_T
SchanBeginExtension(
    _Inout_ PSCHAN_BUF Msg,
    _In_ ULONG Type)
{
    SIZE_T Offset;

    SchanBufPut16(Msg, Type);
    Offset = Msg->Length;
    SchanBufPut16(Msg, 0);
    return Offset;
}

VOID
SchanEndExtension(
    _Inout_ PSCHAN_BUF Msg,
    _In_ SIZE_T Offset)
{
    SchanBufPatch16(Msg, Offset, (ULONG)(Msg->Length - Offset - 2));
}

static
BOOLEAN
SchanTargetIsDnsName(
    _In_z_ PCWSTR Name)
{
    PCWSTR p;
    BOOLEAN Digits = TRUE;

    if (!*Name || wcslen(Name) > 255)
        return FALSE;

    for (p = Name; *p; p++)
    {
        if (*p >= 0x80 || *p == L':' || *p == L'/' || *p == L'\\')
            return FALSE;
        if (!(*p >= L'0' && *p <= L'9') && *p != L'.')
            Digits = FALSE;
    }

    /* A dotted IPv4 literal is not a host name */
    return !Digits;
}

SECURITY_STATUS
SchanStorePeerCertificates(
    _Inout_ PSCHAN_CTX Ctx,
    _Inout_ PSCHAN_READER List)
{
    SCHAN_READER Entry;
    PCCERT_CONTEXT Added;
    BOOLEAN First = TRUE;

    if (Ctx->PeerStore)
        CertCloseStore(Ctx->PeerStore, 0);
    if (Ctx->PeerCert)
        CertFreeCertificateContext(Ctx->PeerCert);
    Ctx->PeerCert = NULL;
    SchanPubKeyFree(&Ctx->PeerKey);

    Ctx->PeerStore = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL);
    if (!Ctx->PeerStore)
        return SEC_E_INSUFFICIENT_MEMORY;

    while (List->Left)
    {
        if (!SchanReadVector(List, 3, &Entry) || !Entry.Left)
            return SEC_E_ILLEGAL_MESSAGE;

        if (!CertAddEncodedCertificateToStore(Ctx->PeerStore, X509_ASN_ENCODING,
                                              Entry.Ptr, (DWORD)Entry.Left,
                                              CERT_STORE_ADD_ALWAYS, &Added))
        {
            return SEC_E_CERT_UNKNOWN;
        }

        if (First)
        {
            Ctx->PeerCert = Added;
            First = FALSE;
        }
        else
        {
            CertFreeCertificateContext(Added);
        }
    }

    if (!Ctx->PeerCert)
        return SEC_E_CERT_UNKNOWN;
    return SchanPubKeyFromCert(Ctx->PeerCert, &Ctx->PeerKey);
}

/* Credential bits that only steer how the server chain is built */
#define SCHAN_CRED_REVOCATION_CACHE_ONLY    0x4000
#define SCHAN_CRED_URL_CACHE_ONLY           0x8000

/* Turns a chain policy error into the SSPI status and the alert to send */
static
SECURITY_STATUS
SchanChainPolicyStatus(
    _In_ DWORD PolicyError,
    _In_ DWORD CredFlags,
    _Out_ PUCHAR Alert)
{
    *Alert = TLS1_ALERT_UNSUPPORTED_CERT;

    switch (PolicyError)
    {
        case ERROR_SUCCESS:
            return SEC_E_OK;

        case CRYPT_E_NO_REVOCATION_CHECK:
            return (CredFlags & SCH_CRED_IGNORE_NO_REVOCATION_CHECK) ? SEC_E_OK : (SECURITY_STATUS)PolicyError;

        case CRYPT_E_REVOCATION_OFFLINE:
            return (CredFlags & SCH_CRED_IGNORE_REVOCATION_OFFLINE) ? SEC_E_OK : (SECURITY_STATUS)PolicyError;

        case CERT_E_UNTRUSTEDROOT:
        case CERT_E_UNTRUSTEDCA:
            *Alert = TLS1_ALERT_UNKNOWN_CA;
            return SEC_E_UNTRUSTED_ROOT;

        case CERT_E_EXPIRED:
        case CERT_E_VALIDITYPERIODNESTING:
            *Alert = TLS1_ALERT_CERTIFICATE_EXPIRED;
            return SEC_E_CERT_EXPIRED;

        case CERT_E_REVOKED:
        case CRYPT_E_REVOKED:
            *Alert = TLS1_ALERT_CERTIFICATE_REVOKED;
            return CRYPT_E_REVOKED;

        case CERT_E_CN_NO_MATCH:
            return SEC_E_WRONG_PRINCIPAL;

        case CERT_E_WRONG_USAGE:
            return SEC_E_CERT_WRONG_USAGE;
    }

    *Alert = TLS1_ALERT_CERTIFICATE_UNKNOWN;
    if (HRESULT_FACILITY(PolicyError) == FACILITY_SECURITY)
        return (SECURITY_STATUS)PolicyError;
    return SEC_E_CERT_UNKNOWN;
}

/* Automatic validation of the server chain, skipped under manual validation */
SECURITY_STATUS
SchanVerifyServerChain(
    _Inout_ PSCHAN_CTX Ctx)
{
    static LPSTR ServerUsages[] =
    {
        szOID_PKIX_KP_SERVER_AUTH,
        szOID_SERVER_GATED_CRYPTO,
        szOID_SGC_NETSCAPE
    };
    DWORD CredFlags = Ctx->Cred->Flags;
    CERT_CHAIN_PARA ChainPara;
    CERT_CHAIN_POLICY_PARA PolicyPara;
    CERT_CHAIN_POLICY_STATUS PolicyStatus;
    SSL_EXTRA_CERT_CHAIN_POLICY_PARA SslPara;
    PCCERT_CHAIN_CONTEXT Chain = NULL;
    PWSTR ServerName = NULL;
    DWORD ChainFlags = 0;
    SECURITY_STATUS Status;
    UCHAR Alert;

    if ((Ctx->ReqFlags & ISC_REQ_MANUAL_CRED_VALIDATION) || (CredFlags & SCH_CRED_MANUAL_CRED_VALIDATION))
        return SEC_E_OK;
    if (!Ctx->PeerCert)
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_CERT_UNKNOWN);

    if (CredFlags & SCH_CRED_REVOCATION_CHECK_CHAIN_END_CERT)
        ChainFlags |= CERT_CHAIN_REVOCATION_CHECK_END_CERT;
    if (CredFlags & SCH_CRED_REVOCATION_CHECK_CHAIN)
        ChainFlags |= CERT_CHAIN_REVOCATION_CHECK_CHAIN;
    if (CredFlags & SCH_CRED_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT)
        ChainFlags |= CERT_CHAIN_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT;
    if (CredFlags & SCHAN_CRED_URL_CACHE_ONLY)
        ChainFlags |= CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL;
    if (CredFlags & SCHAN_CRED_REVOCATION_CACHE_ONLY)
        ChainFlags |= CERT_CHAIN_REVOCATION_CHECK_CACHE_ONLY;

    /* A stapled response lets the revocation check skip the network */
    if (Ctx->OcspResponse.Length)
    {
        CRYPT_DATA_BLOB Ocsp;

        Ocsp.cbData = (DWORD)Ctx->OcspResponse.Length;
        Ocsp.pbData = Ctx->OcspResponse.Data;
        CertSetCertificateContextProperty(Ctx->PeerCert, CERT_OCSP_RESPONSE_PROP_ID, 0, &Ocsp);
    }

    ZeroMemory(&ChainPara, sizeof(ChainPara));
    ChainPara.cbSize = sizeof(ChainPara);
    ChainPara.RequestedUsage.dwType = USAGE_MATCH_TYPE_OR;
    ChainPara.RequestedUsage.Usage.cUsageIdentifier = ARRAYSIZE(ServerUsages);
    ChainPara.RequestedUsage.Usage.rgpszUsageIdentifier = ServerUsages;

    if (!CertGetCertificateChain(NULL, Ctx->PeerCert, NULL, Ctx->PeerCert->hCertStore, &ChainPara, ChainFlags,
                                 NULL, &Chain))
    {
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, HRESULT_FROM_WIN32(GetLastError()));
    }

    if (!(CredFlags & SCH_CRED_NO_SERVERNAME_CHECK))
    {
        ServerName = Ctx->TargetName;
        if (!ServerName || !*ServerName)
        {
            CertFreeCertificateChain(Chain);
            return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_WRONG_PRINCIPAL);
        }
    }

    ZeroMemory(&SslPara, sizeof(SslPara));
    SslPara.cbSize = sizeof(SslPara);
    SslPara.dwAuthType = AUTHTYPE_SERVER;
    SslPara.pwszServerName = ServerName;
    ZeroMemory(&PolicyPara, sizeof(PolicyPara));
    PolicyPara.cbSize = sizeof(PolicyPara);
    PolicyPara.pvExtraPolicyPara = &SslPara;
    ZeroMemory(&PolicyStatus, sizeof(PolicyStatus));
    PolicyStatus.cbSize = sizeof(PolicyStatus);

    if (!CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, Chain, &PolicyPara, &PolicyStatus))
    {
        Status = HRESULT_FROM_WIN32(GetLastError());
        CertFreeCertificateChain(Chain);
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);
    }

    Ctx->PeerPolicyError = PolicyStatus.dwError;
    Ctx->PeerChainStatus = Chain->TrustStatus.dwErrorStatus;
    CertFreeCertificateChain(Chain);

    Status = SchanChainPolicyStatus(PolicyStatus.dwError, CredFlags, &Alert);
    if (Status != SEC_E_OK)
    {
        DPRINT1("Server chain rejected, policy error 0x%lx\n", PolicyStatus.dwError);
        return SchanFail(Ctx, Alert, Status);
    }
    return SEC_E_OK;
}

static
BOOLEAN
SchanPutCertificateList(
    _Inout_ PSCHAN_BUF Msg,
    _In_opt_ PSCHAN_CRED Cred)
{
    SIZE_T Offset = Msg->Length;
    ULONG i;
    BOOLEAN Ok = SchanBufPut24(Msg, 0);

    if (Cred && Cred->Cert)
    {
        Ok = Ok && SchanBufPut24(Msg, Cred->Cert->cbCertEncoded);
        Ok = Ok && SchanBufAppend(Msg, Cred->Cert->pbCertEncoded, Cred->Cert->cbCertEncoded);
        for (i = 0; Ok && i < Cred->ChainCount; i++)
        {
            Ok = SchanBufPut24(Msg, Cred->Chain[i]->cbCertEncoded);
            Ok = Ok && SchanBufAppend(Msg, Cred->Chain[i]->pbCertEncoded, Cred->Chain[i]->cbCertEncoded);
        }
    }

    if (Ok)
        SchanBufPatch24(Msg, Offset, (ULONG)(Msg->Length - Offset - 3));
    return Ok;
}

static
SECURITY_STATUS
SchanActivateWrite(
    _Inout_ PSCHAN_CTX Ctx)
{
    static const BYTE Ccs = 1;
    SECURITY_STATUS Status;

    Status = SchanQueueRecord(Ctx, TLS_CONTENT_CCS, &Ccs, 1);
    if (Status != SEC_E_OK)
        return Status;

    SchanDirectionClear(&Ctx->Write);
    Ctx->Write = Ctx->PendingWrite;
    Ctx->Write.Active = TRUE;
    ZeroMemory(&Ctx->PendingWrite, sizeof(Ctx->PendingWrite));
    return SEC_E_OK;
}

static
SECURITY_STATUS
SchanSendFinished(
    _Inout_ PSCHAN_CTX Ctx)
{
    SCHAN_BUF Msg;
    PBYTE Verify = Ctx->Server ? Ctx->ServerVerify : Ctx->ClientVerify;
    SECURITY_STATUS Status;

    Status = SchanComputeFinished(Ctx, !Ctx->Server, Verify);
    if (Status != SEC_E_OK)
        return Status;
    if (!SchanBeginMessage(&Msg, TLS_HS_FINISHED) || !SchanBufAppend(&Msg, Verify, SCHAN_VERIFY_SIZE))
    {
        SchanBufFree(&Msg);
        return SEC_E_INSUFFICIENT_MEMORY;
    }
    return SchanSendMessage(Ctx, &Msg);
}

static
SECURITY_STATUS
SchanCheckFinished(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    PBYTE Expected = Ctx->Server ? Ctx->ClientVerify : Ctx->ServerVerify;

    if (Size != 4 + SCHAN_VERIFY_SIZE)
        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);

    if (SchanComputeFinished(Ctx, Ctx->Server, Expected) != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INTERNAL_ERROR);
    if (!SchanTimingSafeEqual(Expected, Message + 4, SCHAN_VERIFY_SIZE))
        return SchanFail(Ctx, TLS1_ALERT_DECRYPT_ERROR, SEC_E_MESSAGE_ALTERED);

    if (!SchanTranscriptAdd(Ctx, Message, Size))
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INSUFFICIENT_MEMORY);
    return SEC_E_OK;
}

static
VOID
SchanFinishHandshake(
    _Inout_ PSCHAN_CTX Ctx)
{
    Ctx->State = SchanStateConnected;
    SchanEphemeralFree(&Ctx->Ephemeral);
    SchanBufFree(&Ctx->Transcript);
}

/* Client side */

static
BOOLEAN
SchanPutServerName(
    _In_ PSCHAN_CTX Ctx,
    _Inout_ PSCHAN_BUF Msg)
{
    CHAR Host[256];
    int HostSize;
    SIZE_T Inner;
    BOOLEAN Ok;

    if (!Ctx->TargetName || !SchanTargetIsDnsName(Ctx->TargetName))
        return TRUE;

    HostSize = WideCharToMultiByte(CP_ACP, 0, Ctx->TargetName, -1, Host, sizeof(Host), NULL, NULL);
    if (HostSize <= 1)
        return TRUE;

    Inner = SchanBeginExtension(Msg, TLS_EXT_SERVER_NAME);
    Ok = SchanBufPut16(Msg, HostSize - 1 + 3);
    Ok = Ok && SchanBufPut8(Msg, 0);
    Ok = Ok && SchanBufPut16(Msg, HostSize - 1);
    Ok = Ok && SchanBufAppend(Msg, Host, HostSize - 1);
    SchanEndExtension(Msg, Inner);
    return Ok;
}

static
BOOLEAN
SchanPutList16(
    _Inout_ PSCHAN_BUF Msg,
    _In_ ULONG Type,
    _In_reads_(Count) const USHORT *List,
    _In_ ULONG Count)
{
    SIZE_T Inner = SchanBeginExtension(Msg, Type);
    BOOLEAN Ok = SchanBufPut16(Msg, Count * 2);
    ULONG i;

    for (i = 0; Ok && i < Count; i++)
        Ok = SchanBufPut16(Msg, List[i]);
    SchanEndExtension(Msg, Inner);
    return Ok;
}

/* Builds the ClientHello, again with the same random after a HelloRetryRequest */
SECURITY_STATUS
SchanClientHello(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ BOOLEAN Retry)
{
    SCHAN_BUF Msg;
    SIZE_T Offset, Inner, i;
    BOOLEAN Ok;
    BOOLEAN Offer13 = (Ctx->Protocols & SP_PROT_TLS1_3_CLIENT) != 0;
    BOOLEAN Offer12 = (Ctx->Protocols & SP_PROT_TLS1_2_CLIENT) != 0;
    PCSCHAN_SUITE Suite;
    SECURITY_STATUS Status;

    if (!Retry)
    {
        if (!SchanRandom(Ctx->ClientRandom, SCHAN_RANDOM_SIZE))
            return SEC_E_INTERNAL_ERROR;

        /* TLS 1.3 sends a random legacy session id for middlebox compatibility */
        Ctx->SessionIdSize = 0;
        if (Offer13)
        {
            if (!SchanRandom(Ctx->SessionId, 32))
                return SEC_E_INTERNAL_ERROR;
            Ctx->SessionIdSize = 32;

            Status = SchanTls13MakeShares(Ctx);
            if (Status != SEC_E_OK)
                return Status;
        }

        /* Offer a cached TLS 1.2 session by its id */
        SchanCacheRelease(Ctx->Session);
        Ctx->Session = Offer12 ? SchanCacheFindClient(Ctx) : NULL;
        if (Ctx->Session)
        {
            Ctx->SessionIdSize = Ctx->Session->IdSize;
            CopyMemory(Ctx->SessionId, Ctx->Session->Id, Ctx->Session->IdSize);
        }
    }

    Ctx->HelloVersion = TLS_VERSION_1_2;

    Ok = SchanBeginMessage(&Msg, TLS_HS_CLIENT_HELLO);
    Ok = Ok && SchanBufPut16(&Msg, Ctx->HelloVersion);
    Ok = Ok && SchanBufAppend(&Msg, Ctx->ClientRandom, SCHAN_RANDOM_SIZE);
    Ok = Ok && SchanBufPut8(&Msg, Ctx->SessionIdSize);
    Ok = Ok && SchanBufAppend(&Msg, Ctx->SessionId, Ctx->SessionIdSize);

    Offset = Msg.Length;
    Ok = Ok && SchanBufPut16(&Msg, 0);
    for (i = 0; Ok && i < SchanSuiteCount(); i++)
    {
        Suite = SchanSuiteAt((ULONG)i);
        if (SchanSuiteIsTls13(Suite) ? !Offer13 : !Offer12)
            continue;
        if (SchanSuiteAllowed(Ctx->Cred, Suite))
            Ok = SchanBufPut16(&Msg, Suite->Id);
    }
    if (!Ok)
        goto Oom;
    if (Msg.Length == Offset + 2)
    {
        SchanBufFree(&Msg);
        return SEC_E_ALGORITHM_MISMATCH;
    }
    SchanBufPatch16(&Msg, Offset, (ULONG)(Msg.Length - Offset - 2));

    Ok = SchanBufPut8(&Msg, 1) && SchanBufPut8(&Msg, 0);

    /* Extensions */
    Offset = Msg.Length;
    Ok = Ok && SchanBufPut16(&Msg, 0);
    Ok = Ok && SchanPutServerName(Ctx, &Msg);
    Ok = Ok && SchanPutStatusRequest(Ctx, &Msg);

    if (Offer13)
    {
        Inner = SchanBeginExtension(&Msg, TLS_EXT_VERSIONS);
        Ok = Ok && SchanBufPut8(&Msg, Offer12 ? 4 : 2);
        Ok = Ok && SchanBufPut16(&Msg, TLS_VERSION_1_3);
        if (Offer12)
            Ok = Ok && SchanBufPut16(&Msg, TLS_VERSION_1_2);
        SchanEndExtension(&Msg, Inner);

        Ok = Ok && SchanPutList16(&Msg, TLS_EXT_SIG_ALGS, SchanVerifySchemes, ARRAYSIZE(SchanVerifySchemes));

        Inner = SchanBeginExtension(&Msg, TLS_EXT_TICKET);
        SchanEndExtension(&Msg, Inner);

        Ok = Ok && SchanPutList16(&Msg, TLS_EXT_GROUPS, SchanGroups, ARRAYSIZE(SchanGroups));

        Inner = SchanBeginExtension(&Msg, TLS_EXT_POINT_FORMATS);
        Ok = Ok && SchanBufPut8(&Msg, 1) && SchanBufPut8(&Msg, 0);
        SchanEndExtension(&Msg, Inner);

        Ok = Ok && SchanPutAlpnOffer(Ctx, &Msg);

        Inner = SchanBeginExtension(&Msg, TLS_EXT_KEY_SHARE);
        Ok = Ok && SchanTls13PutKeyShare(Ctx, &Msg);
        SchanEndExtension(&Msg, Inner);

        if (Offer12)
        {
            Inner = SchanBeginExtension(&Msg, TLS_EXT_EMS);
            SchanEndExtension(&Msg, Inner);

            Inner = SchanBeginExtension(&Msg, TLS_EXT_RENEGOTIATION);
            Ok = Ok && SchanBufPut8(&Msg, 0);
            SchanEndExtension(&Msg, Inner);
        }

        if (Ctx->Cookie.Length)
        {
            Inner = SchanBeginExtension(&Msg, TLS_EXT_COOKIE);
            Ok = Ok && SchanBufPut16(&Msg, (ULONG)Ctx->Cookie.Length);
            Ok = Ok && SchanBufAppend(&Msg, Ctx->Cookie.Data, Ctx->Cookie.Length);
            SchanEndExtension(&Msg, Inner);
        }

        /* Only psk_dhe_ke */
        Inner = SchanBeginExtension(&Msg, TLS_EXT_PSK_MODES);
        Ok = Ok && SchanBufPut8(&Msg, 1) && SchanBufPut8(&Msg, 1);
        SchanEndExtension(&Msg, Inner);
    }
    else
    {
        Ok = Ok && SchanPutList16(&Msg, TLS_EXT_GROUPS, SchanGroups, ARRAYSIZE(SchanGroups));

        Inner = SchanBeginExtension(&Msg, TLS_EXT_POINT_FORMATS);
        Ok = Ok && SchanBufPut8(&Msg, 1) && SchanBufPut8(&Msg, 0);
        SchanEndExtension(&Msg, Inner);

        Ok = Ok && SchanPutList16(&Msg, TLS_EXT_SIG_ALGS, SchanVerifySchemes, ARRAYSIZE(SchanVerifySchemes));
        Ok = Ok && SchanPutAlpnOffer(Ctx, &Msg);

        Inner = SchanBeginExtension(&Msg, TLS_EXT_EMS);
        SchanEndExtension(&Msg, Inner);

        Inner = SchanBeginExtension(&Msg, TLS_EXT_RENEGOTIATION);
        Ok = Ok && SchanBufPut8(&Msg, 0);
        SchanEndExtension(&Msg, Inner);
    }

    if (!Ok)
        goto Oom;
    SchanBufPatch16(&Msg, Offset, (ULONG)(Msg.Length - Offset - 2));

    Ctx->State = SchanStateClientWaitServerHello;
    return SchanSendMessage(Ctx, &Msg);

Oom:
    SchanBufFree(&Msg);
    return SEC_E_INSUFFICIENT_MEMORY;
}

/* Finds the version the server picked through supported_versions */
static
ULONG
SchanSelectedVersion(
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    SCHAN_READER Reader, Session, Exts, Ext;
    ULONG Version = 0, Value, Type;
    PCBYTE Skip;

    SchanReaderInit(&Reader, Message + 4, Size - 4);
    if (!SchanRead16(&Reader, &Version) ||
        !SchanReadBytes(&Reader, SCHAN_RANDOM_SIZE, &Skip) ||
        !SchanReadVector(&Reader, 1, &Session) ||
        !SchanReadBytes(&Reader, 3, &Skip) ||
        !SchanReadVector(&Reader, 2, &Exts))
    {
        return Version;
    }

    while (SchanRead16(&Exts, &Type) && SchanReadVector(&Exts, 2, &Ext))
    {
        if (Type == TLS_EXT_VERSIONS && SchanRead16(&Ext, &Value))
            return Value;
    }
    return Version;
}

static
SECURITY_STATUS
SchanClientServerHello(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    static const BYTE Downgrade[8] = { 'D', 'O', 'W', 'N', 'G', 'R', 'D', 1 };
    SCHAN_READER Reader, Session, Exts, Ext;
    ULONG Version, SuiteId, Compression, Type;
    PCBYTE Random;
    BOOLEAN Offer13 = (Ctx->Protocols & SP_PROT_TLS1_3_CLIENT) != 0;
    SECURITY_STATUS Status;

    if (Offer13 && SchanSelectedVersion(Message, Size) == TLS_VERSION_1_3)
        return SchanTls13ClientServerHello(Ctx, Message, Size);
    if (Ctx->Retried)
        return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);

    SchanReaderInit(&Reader, Message + 4, Size - 4);
    if (!SchanRead16(&Reader, &Version) ||
        !SchanReadBytes(&Reader, SCHAN_RANDOM_SIZE, &Random) ||
        !SchanReadVector(&Reader, 1, &Session) || Session.Left > 32 ||
        !SchanRead16(&Reader, &SuiteId) ||
        !SchanRead8(&Reader, &Compression))
    {
        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
    }

    if (Version != TLS_VERSION_1_2 || !(Ctx->Protocols & SP_PROT_TLS1_2_CLIENT))
        return SchanFail(Ctx, TLS1_ALERT_PROTOCOL_VERSION, SEC_E_UNSUPPORTED_FUNCTION);

    /* A TLS 1.3 server marks a forced downgrade in its random */
    if (Offer13 && RtlEqualMemory(Random + SCHAN_RANDOM_SIZE - sizeof(Downgrade), Downgrade, sizeof(Downgrade)))
        return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);

    Ctx->Suite = SchanFindSuite(SuiteId);
    if (!Ctx->Suite || SchanSuiteIsTls13(Ctx->Suite) || !SchanSuiteAllowed(Ctx->Cred, Ctx->Suite) ||
        Compression != 0)
    {
        return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);
    }

    Ctx->Version = (USHORT)Version;
    CopyMemory(Ctx->ServerRandom, Random, SCHAN_RANDOM_SIZE);
    Ctx->SessionIdSize = (ULONG)Session.Left;
    CopyMemory(Ctx->SessionId, Session.Ptr, Session.Left);

    if (Reader.Left)
    {
        if (!SchanReadVector(&Reader, 2, &Exts) || Reader.Left)
            return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);

        while (Exts.Left)
        {
            if (!SchanRead16(&Exts, &Type) || !SchanReadVector(&Exts, 2, &Ext))
                return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);

            switch (Type)
            {
                case TLS_EXT_RENEGOTIATION:
                    if (Ext.Left != 1 || Ext.Ptr[0] != 0)
                        return SchanFail(Ctx, TLS1_ALERT_HANDSHAKE_FAILURE, SEC_E_ILLEGAL_MESSAGE);
                    Ctx->SecureRenegotiation = TRUE;
                    break;
                case TLS_EXT_EMS:
                    Ctx->UseEms = TRUE;
                    break;
                case TLS_EXT_TICKET:
                    if (!Offer13 || Ext.Left)
                        return SchanFail(Ctx, TLS1_ALERT_UNSUPPORTED_EXT, SEC_E_ILLEGAL_MESSAGE);
                    Ctx->TicketExpected = TRUE;
                    break;
                case TLS_EXT_ALPN:
                    Status = SchanClientTakeAlpn(Ctx, &Ext);
                    if (Status != SEC_E_OK)
                        return Status;
                    break;
                case TLS_EXT_STATUS_REQUEST:
                    if (Ext.Left || !SchanWantsStatus(Ctx))
                        return SchanFail(Ctx, TLS1_ALERT_UNSUPPORTED_EXT, SEC_E_ILLEGAL_MESSAGE);
                    Ctx->StatusExpected = TRUE;
                    break;
                case TLS_EXT_SERVER_NAME:
                case TLS_EXT_POINT_FORMATS:
                case TLS_EXT_GROUPS:
                case TLS_EXT_SIG_ALGS:
                    break;
                default:
                    return SchanFail(Ctx, TLS1_ALERT_UNSUPPORTED_EXT, SEC_E_ILLEGAL_MESSAGE);
            }
        }
    }

    Ctx->Protocol = SP_PROT_TLS1_2_CLIENT;
    if (!SchanTranscriptAdd(Ctx, Message, Size))
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INSUFFICIENT_MEMORY);

    /* The server echoing the offered id resumes that session */
    if (Ctx->Session && Ctx->SessionIdSize == Ctx->Session->IdSize &&
        RtlEqualMemory(Ctx->SessionId, Ctx->Session->Id, Ctx->Session->IdSize))
    {
        if (Ctx->Session->Version != Version || Ctx->Session->SuiteId != SuiteId ||
            Ctx->Session->Ems != Ctx->UseEms)
        {
            return SchanFail(Ctx, TLS1_ALERT_HANDSHAKE_FAILURE, SEC_E_ILLEGAL_MESSAGE);
        }

        SchanCacheResume(Ctx);
        Status = SchanGenerateSessionKeys(Ctx);
        if (Status != SEC_E_OK)
            return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);
        Ctx->State = SchanStateClientWaitCcs;
        return SEC_E_OK;
    }

    SchanCacheRelease(Ctx->Session);
    Ctx->Session = NULL;
    Ctx->State = SchanStateClientWaitCertificate;
    return SEC_E_OK;
}

static
SECURITY_STATUS
SchanClientCertificate(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    SCHAN_READER Reader, List;
    SECURITY_STATUS Status;
    SCHAN_KEYTYPE Want;

    SchanReaderInit(&Reader, Message + 4, Size - 4);
    if (!SchanReadVector(&Reader, 3, &List) || Reader.Left || !List.Left)
        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);

    Status = SchanStorePeerCertificates(Ctx, &List);
    if (Status != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_BAD_CERTIFICATE, Status == SEC_E_ILLEGAL_MESSAGE ? Status : SEC_E_CERT_UNKNOWN);

    Want = (Ctx->Suite->Exchange == SchanKxEcdheEcdsa) ? SchanKeyEcdsa : SchanKeyRsa;
    if (Ctx->PeerKey.Type != Want)
        return SchanFail(Ctx, TLS1_ALERT_UNSUPPORTED_CERT, SEC_E_CERT_UNKNOWN);

    /* A stapled OCSP response may follow, the chain is checked after it */
    if (Ctx->StatusExpected)
    {
        Ctx->ChainPending = TRUE;
    }
    else
    {
        Status = SchanVerifyServerChain(Ctx);
        if (Status != SEC_E_OK)
            return Status;
    }

    if (Ctx->Suite->Exchange == SchanKxRsa)
    {
        Ctx->ExchangeBits = Ctx->PeerKey.Bits;
        Ctx->State = SchanStateClientWaitHelloDone;
    }
    else
    {
        Ctx->State = SchanStateClientWaitKeyExchange;
    }

    return SchanTranscriptAdd(Ctx, Message, Size) ? SEC_E_OK : SEC_E_INSUFFICIENT_MEMORY;
}

/* Server chain check held back for a CertificateStatus that did not come */
static
SECURITY_STATUS
SchanClientPendingChain(
    _Inout_ PSCHAN_CTX Ctx)
{
    if (!Ctx->ChainPending)
        return SEC_E_OK;
    Ctx->ChainPending = FALSE;
    return SchanVerifyServerChain(Ctx);
}

static
SECURITY_STATUS
SchanClientCertificateStatus(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    SCHAN_READER Reader;
    SECURITY_STATUS Status;

    SchanReaderInit(&Reader, Message + 4, Size - 4);
    Status = SchanTakeOcspResponse(Ctx, &Reader);
    if (Status != SEC_E_OK)
        return Status;
    if (!SchanTranscriptAdd(Ctx, Message, Size))
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INSUFFICIENT_MEMORY);
    return SchanClientPendingChain(Ctx);
}

static
SECURITY_STATUS
SchanClientServerKeyExchange(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    SCHAN_READER Reader, Point, Sig;
    ULONG CurveType, Group, Scheme;
    SCHAN_BUF Signed = { 0 };
    SIZE_T ParamsSize;
    SECURITY_STATUS Status;

    SchanReaderInit(&Reader, Message + 4, Size - 4);
    if (!SchanRead8(&Reader, &CurveType) || CurveType != 3 ||
        !SchanRead16(&Reader, &Group) ||
        !SchanReadVector(&Reader, 1, &Point) || !Point.Left || Point.Left > sizeof(Ctx->PeerPoint))
    {
        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
    }
    ParamsSize = (Size - 4) - Reader.Left;

    if (!SchanRead16(&Reader, &Scheme) || !SchanReadVector(&Reader, 2, &Sig) || Reader.Left)
        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);

    if (!SchanListHas(SchanGroups, ARRAYSIZE(SchanGroups), (USHORT)Group) ||
        !SchanListHas(SchanVerifySchemes, ARRAYSIZE(SchanVerifySchemes), (USHORT)Scheme))
    {
        return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);
    }

    if (!SchanBufAppend(&Signed, Ctx->ClientRandom, SCHAN_RANDOM_SIZE) ||
        !SchanBufAppend(&Signed, Ctx->ServerRandom, SCHAN_RANDOM_SIZE) ||
        !SchanBufAppend(&Signed, Message + 4, ParamsSize))
    {
        SchanBufFree(&Signed);
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INSUFFICIENT_MEMORY);
    }

    Status = SchanPubKeyVerify(&Ctx->PeerKey, (USHORT)Scheme, Signed.Data, Signed.Length, Sig.Ptr, Sig.Left);
    SchanBufFree(&Signed);
    if (Status != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_DECRYPT_ERROR, SEC_E_MESSAGE_ALTERED);

    Ctx->Ephemeral.Group = (USHORT)Group;
    Ctx->Group = (USHORT)Group;
    Ctx->PeerPointSize = (ULONG)Point.Left;
    CopyMemory(Ctx->PeerPoint, Point.Ptr, Point.Left);
    Ctx->ExchangeBits = SchanGroupBits((USHORT)Group);
    Ctx->State = SchanStateClientWaitHelloDone;

    return SchanTranscriptAdd(Ctx, Message, Size) ? SEC_E_OK : SEC_E_INSUFFICIENT_MEMORY;
}

static
SECURITY_STATUS
SchanClientCertificateRequest(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    SCHAN_READER Reader, Types, Schemes, Names;
    ULONG Scheme;

    if (Ctx->CertRequested)
        return SchanFail(Ctx, TLS1_ALERT_UNEXPECTED_MESSAGE, SEC_E_ILLEGAL_MESSAGE);

    SchanReaderInit(&Reader, Message + 4, Size - 4);
    if (!SchanReadVector(&Reader, 1, &Types) ||
        !SchanReadVector(&Reader, 2, &Schemes) ||
        !SchanReadVector(&Reader, 2, &Names) || Reader.Left)
    {
        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
    }

    Ctx->PeerSigCount = 0;
    while (SchanRead16(&Schemes, &Scheme))
    {
        if (Ctx->PeerSigCount < SCHAN_MAX_SIG_SCHEMES)
            Ctx->PeerSigSchemes[Ctx->PeerSigCount++] = (USHORT)Scheme;
    }

    Ctx->CertRequested = TRUE;
    return SchanTranscriptAdd(Ctx, Message, Size) ? SEC_E_OK : SEC_E_INSUFFICIENT_MEMORY;
}

USHORT
SchanPickSignScheme(
    _In_ PSCHAN_CTX Ctx)
{
    ULONG i;

    for (i = 0; i < Ctx->PeerSigCount; i++)
    {
        if (SchanPrivKeyCanSign(&Ctx->Cred->Key, Ctx->PeerSigSchemes[i]))
            return Ctx->PeerSigSchemes[i];
    }
    return 0;
}

static
SECURITY_STATUS
SchanClientFlight(
    _Inout_ PSCHAN_CTX Ctx);

/*
 * Without a usable client certificate the first pass stops with
 * SEC_I_INCOMPLETE_CREDENTIALS, unless the caller asked for supplied credentials only.
 */
BOOLEAN
SchanClientCredsDeferred(
    _Inout_ PSCHAN_CTX Ctx)
{
    USHORT Scheme = 0;

    if (!Ctx->CertRequested || Ctx->CredsDeferred || (Ctx->ReqFlags & ISC_REQ_USE_SUPPLIED_CREDS))
        return FALSE;

    if (Ctx->Cred->Cert)
        Scheme = (Ctx->Version == TLS_VERSION_1_3) ? SchanTls13PickScheme(Ctx) : SchanPickSignScheme(Ctx);
    if (Scheme)
        return FALSE;

    Ctx->CredsDeferred = TRUE;
    Ctx->ResumeState = Ctx->State;
    Ctx->State = SchanStateClientWaitCreds;
    return TRUE;
}

/* Second ISC call after SEC_I_INCOMPLETE_CREDENTIALS */
SECURITY_STATUS
SchanClientResume(
    _Inout_ PSCHAN_CTX Ctx)
{
    Ctx->State = Ctx->ResumeState;
    if (Ctx->Version == TLS_VERSION_1_3)
        return SchanTls13ClientFlight(Ctx);
    return SchanClientFlight(Ctx);
}

static
SECURITY_STATUS
SchanClientFlight(
    _Inout_ PSCHAN_CTX Ctx)
{
    SCHAN_BUF Msg;
    USHORT Scheme = 0;
    SECURITY_STATUS Status;
    BOOLEAN Ok;

    /* Client certificate, empty when there is nothing usable */
    if (Ctx->CertRequested)
    {
        if (Ctx->Cred->Cert)
            Scheme = SchanPickSignScheme(Ctx);

        Ok = SchanBeginMessage(&Msg, TLS_HS_CERTIFICATE);
        Ok = Ok && SchanPutCertificateList(&Msg, Scheme ? Ctx->Cred : NULL);
        if (!Ok)
        {
            SchanBufFree(&Msg);
            return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INSUFFICIENT_MEMORY);
        }
        Status = SchanSendMessage(Ctx, &Msg);
        if (Status != SEC_E_OK)
            return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);
        Ctx->SentClientCert = (Scheme != 0);
    }

    /* Key exchange */
    if (!SchanBeginMessage(&Msg, TLS_HS_CLIENT_KX))
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INSUFFICIENT_MEMORY);
    Status = SchanClientExchange(Ctx, &Msg);
    if (Status != SEC_E_OK)
    {
        SchanBufFree(&Msg);
        return SchanFail(Ctx, Status == SEC_E_ILLEGAL_MESSAGE ? TLS1_ALERT_ILLEGAL_PARAMETER :
                                                                TLS1_ALERT_INTERNAL_ERROR, Status);
    }
    Status = SchanSendMessage(Ctx, &Msg);
    if (Status != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);

    Status = SchanGenerateMaster(Ctx);
    if (Status != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);

    /* Proof of possession for the client certificate */
    if (Ctx->SentClientCert)
    {
        SCHAN_BUF Sig = { 0 };

        Status = SchanPrivKeySign(&Ctx->Cred->Key, Scheme, Ctx->Transcript.Data,
                                  Ctx->Transcript.Length, &Sig);
        if (Status != SEC_E_OK)
        {
            SchanBufFree(&Sig);
            return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);
        }

        Ok = SchanBeginMessage(&Msg, TLS_HS_CERT_VERIFY);
        Ok = Ok && SchanBufPut16(&Msg, Scheme);
        Ok = Ok && SchanBufPut16(&Msg, (ULONG)Sig.Length);
        Ok = Ok && SchanBufAppend(&Msg, Sig.Data, Sig.Length);
        SchanBufFree(&Sig);
        if (!Ok)
        {
            SchanBufFree(&Msg);
            return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INSUFFICIENT_MEMORY);
        }
        Status = SchanSendMessage(Ctx, &Msg);
        if (Status != SEC_E_OK)
            return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);
    }

    Status = SchanGenerateSessionKeys(Ctx);
    if (Status == SEC_E_OK)
        Status = SchanActivateWrite(Ctx);
    if (Status == SEC_E_OK)
        Status = SchanSendFinished(Ctx);
    if (Status != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);

    Ctx->State = SchanStateClientWaitCcs;
    return SEC_E_OK;
}

/* Server side */

static
BOOLEAN
SchanServerSuiteUsable(
    _In_ PSCHAN_CTX Ctx,
    _In_ PCSCHAN_SUITE Suite,
    _In_ USHORT Group,
    _In_ USHORT Scheme)
{
    PSCHAN_PRIVKEY Key = &Ctx->Cred->Key;

    if (!SchanSuiteAllowed(Ctx->Cred, Suite))
        return FALSE;

    switch (Suite->Exchange)
    {
        case SchanKxRsa:
            return SchanPrivKeyCanDecrypt(Key);
        case SchanKxEcdheRsa:
            return Key->Type == SchanKeyRsa && Group && Scheme;
        case SchanKxEcdheEcdsa:
            return Key->Type == SchanKeyEcdsa && Group && Scheme;
    }
    return FALSE;
}

static
SECURITY_STATUS
SchanServerSendFlight(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ BOOLEAN ClientSentPointFormats,
    _In_ BOOLEAN Downgrade)
{
    static const BYTE Sentinel[8] = { 'D', 'O', 'W', 'N', 'G', 'R', 'D', 1 };
    SCHAN_BUF Msg, Signed = { 0 }, Sig = { 0 };
    BYTE Point[160];
    ULONG PointSize, i;
    SIZE_T Offset, Inner, ParamsStart;
    SECURITY_STATUS Status;
    BOOLEAN Ok;

    /* ServerHello, a resumed session keeps the id the client sent */
    if (!SchanRandom(Ctx->ServerRandom, SCHAN_RANDOM_SIZE))
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INTERNAL_ERROR);
    if (!Ctx->Resumed)
    {
        if (!SchanRandom(Ctx->SessionId, 32))
            return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INTERNAL_ERROR);
        Ctx->SessionIdSize = 32;
    }
    if (Downgrade)
        CopyMemory(Ctx->ServerRandom + SCHAN_RANDOM_SIZE - sizeof(Sentinel), Sentinel, sizeof(Sentinel));

    Ok = SchanBeginMessage(&Msg, TLS_HS_SERVER_HELLO);
    Ok = Ok && SchanBufPut16(&Msg, Ctx->Version);
    Ok = Ok && SchanBufAppend(&Msg, Ctx->ServerRandom, SCHAN_RANDOM_SIZE);
    Ok = Ok && SchanBufPut8(&Msg, Ctx->SessionIdSize);
    Ok = Ok && SchanBufAppend(&Msg, Ctx->SessionId, Ctx->SessionIdSize);
    Ok = Ok && SchanBufPut16(&Msg, Ctx->Suite->Id);
    Ok = Ok && SchanBufPut8(&Msg, 0);

    Offset = Msg.Length;
    Ok = Ok && SchanBufPut16(&Msg, 0);
    if (Ctx->SecureRenegotiation)
    {
        Inner = SchanBeginExtension(&Msg, TLS_EXT_RENEGOTIATION);
        Ok = Ok && SchanBufPut8(&Msg, 0);
        SchanEndExtension(&Msg, Inner);
    }
    if (Ctx->UseEms)
    {
        Inner = SchanBeginExtension(&Msg, TLS_EXT_EMS);
        SchanEndExtension(&Msg, Inner);
    }
    if (ClientSentPointFormats && Ctx->Suite->Exchange != SchanKxRsa)
    {
        Inner = SchanBeginExtension(&Msg, TLS_EXT_POINT_FORMATS);
        Ok = Ok && SchanBufPut8(&Msg, 1) && SchanBufPut8(&Msg, 0);
        SchanEndExtension(&Msg, Inner);
    }
    Ok = Ok && SchanPutAlpnChoice(Ctx, &Msg);
    if (!Ok)
        goto Oom;
    if (Msg.Length == Offset + 2)
        Msg.Length = Offset;
    else
        SchanBufPatch16(&Msg, Offset, (ULONG)(Msg.Length - Offset - 2));

    Status = SchanSendMessage(Ctx, &Msg);
    if (Status != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);

    /* Abbreviated handshake: the server Finished follows at once */
    if (Ctx->Resumed)
    {
        Status = SchanGenerateSessionKeys(Ctx);
        if (Status == SEC_E_OK)
            Status = SchanActivateWrite(Ctx);
        if (Status == SEC_E_OK)
            Status = SchanSendFinished(Ctx);
        if (Status != SEC_E_OK)
            return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);
        Ctx->State = SchanStateServerWaitCcs;
        return SEC_E_OK;
    }

    /* Certificate */
    Ok = SchanBeginMessage(&Msg, TLS_HS_CERTIFICATE) && SchanPutCertificateList(&Msg, Ctx->Cred);
    if (!Ok)
        goto Oom;
    Status = SchanSendMessage(Ctx, &Msg);
    if (Status != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);

    /* ServerKeyExchange */
    if (Ctx->Suite->Exchange != SchanKxRsa)
    {
        Status = SchanEphemeralCreate(&Ctx->Ephemeral, Ctx->Ephemeral.Group, Ctx->Version, Ctx->Suite->Id);
        if (Status != SEC_E_OK)
            return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);
        PointSize = SchanEphemeralPublic(&Ctx->Ephemeral, Point, sizeof(Point));
        if (!PointSize)
            return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INTERNAL_ERROR);

        Ok = SchanBeginMessage(&Msg, TLS_HS_SERVER_KX);
        ParamsStart = Msg.Length;
        Ok = Ok && SchanBufPut8(&Msg, 3);
        Ok = Ok && SchanBufPut16(&Msg, Ctx->Ephemeral.Group);
        Ok = Ok && SchanBufPut8(&Msg, PointSize);
        Ok = Ok && SchanBufAppend(&Msg, Point, PointSize);

        Ok = Ok && SchanBufAppend(&Signed, Ctx->ClientRandom, SCHAN_RANDOM_SIZE);
        Ok = Ok && SchanBufAppend(&Signed, Ctx->ServerRandom, SCHAN_RANDOM_SIZE);
        Ok = Ok && SchanBufAppend(&Signed, Msg.Data + ParamsStart, Msg.Length - ParamsStart);
        if (!Ok)
        {
            SchanBufFree(&Signed);
            goto Oom;
        }

        Status = SchanPrivKeySign(&Ctx->Cred->Key, Ctx->SignScheme, Signed.Data, Signed.Length, &Sig);
        SchanBufFree(&Signed);
        if (Status != SEC_E_OK)
        {
            SchanBufFree(&Sig);
            SchanBufFree(&Msg);
            return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);
        }

        Ok = SchanBufPut16(&Msg, Ctx->SignScheme);
        Ok = Ok && SchanBufPut16(&Msg, (ULONG)Sig.Length);
        Ok = Ok && SchanBufAppend(&Msg, Sig.Data, Sig.Length);
        SchanBufFree(&Sig);
        if (!Ok)
            goto Oom;

        Status = SchanSendMessage(Ctx, &Msg);
        if (Status != SEC_E_OK)
            return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);
        Ctx->ExchangeBits = SchanGroupBits(Ctx->Ephemeral.Group);
    }
    else
    {
        Ctx->ExchangeBits = Ctx->Cred->Key.Bits;
    }

    /* CertificateRequest when the caller wants mutual authentication */
    if (Ctx->ReqFlags & ASC_REQ_MUTUAL_AUTH)
    {
        Ok = SchanBeginMessage(&Msg, TLS_HS_CERT_REQUEST);
        Ok = Ok && SchanBufPut8(&Msg, 2) && SchanBufPut8(&Msg, 1) && SchanBufPut8(&Msg, 64);
        Ok = Ok && SchanBufPut16(&Msg, ARRAYSIZE(SchanVerifySchemes) * 2);
        for (i = 0; Ok && i < ARRAYSIZE(SchanVerifySchemes); i++)
            Ok = SchanBufPut16(&Msg, SchanVerifySchemes[i]);
        Ok = Ok && SchanBufPut16(&Msg, 0);
        if (!Ok)
            goto Oom;
        Status = SchanSendMessage(Ctx, &Msg);
        if (Status != SEC_E_OK)
            return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);
        Ctx->CertRequested = TRUE;
    }

    /* ServerHelloDone */
    if (!SchanBeginMessage(&Msg, TLS_HS_SERVER_DONE))
        goto Oom;
    Status = SchanSendMessage(Ctx, &Msg);
    if (Status != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);

    Ctx->State = Ctx->CertRequested ? SchanStateServerWaitCertificate : SchanStateServerWaitKeyExchange;
    return SEC_E_OK;

Oom:
    SchanBufFree(&Msg);
    return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INSUFFICIENT_MEMORY);
}

static
SECURITY_STATUS
SchanServerClientHello(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    SCHAN_READER Reader, Session, Suites, Methods, Exts, Ext, List, Shares;
    ULONG Version, Value, Type, i, j;
    PCBYTE Random;
    BOOLEAN NullCompression = FALSE, PointFormats = FALSE;
    BOOLEAN HaveVersions = FALSE, Offers12 = FALSE, Offers13 = FALSE, HaveShares = FALSE, Handled;
    SECURITY_STATUS Status;
    USHORT ClientSuites[128];
    ULONG SuiteCount = 0;
    USHORT Group = 0, Scheme = 0;
    PCSCHAN_SUITE Suite;

    SchanReaderInit(&Reader, Message + 4, Size - 4);
    if (!SchanRead16(&Reader, &Version) ||
        !SchanReadBytes(&Reader, SCHAN_RANDOM_SIZE, &Random) ||
        !SchanReadVector(&Reader, 1, &Session) || Session.Left > 32 ||
        !SchanReadVector(&Reader, 2, &Suites) || !Suites.Left || (Suites.Left & 1) ||
        !SchanReadVector(&Reader, 1, &Methods) || !Methods.Left)
    {
        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
    }

    if ((Version >> 8) != 3 || Version < TLS_VERSION_1_2)
        return SchanFail(Ctx, TLS1_ALERT_PROTOCOL_VERSION, SEC_E_UNSUPPORTED_FUNCTION);

    CopyMemory(Ctx->ClientRandom, Random, SCHAN_RANDOM_SIZE);
    Ctx->HelloVersion = (USHORT)Version;
    Ctx->Version = TLS_VERSION_1_2;

    while (SchanRead16(&Suites, &Value))
    {
        if (Value == TLS_SCSV_RENEGOTIATION)
            Ctx->SecureRenegotiation = TRUE;
        if (SuiteCount < ARRAYSIZE(ClientSuites))
            ClientSuites[SuiteCount++] = (USHORT)Value;
    }

    while (SchanRead8(&Methods, &Value))
    {
        if (Value == 0)
            NullCompression = TRUE;
    }
    if (!NullCompression)
        return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);

    /* Without the extension TLS 1.2 assumes SHA-1 signatures */
    Ctx->PeerSigSchemes[0] = TLS_SIG_RSA_SHA1;
    Ctx->PeerSigSchemes[1] = TLS_SIG_ECDSA_SHA1;
    Ctx->PeerSigCount = 2;

    if (Reader.Left)
    {
        if (!SchanReadVector(&Reader, 2, &Exts) || Reader.Left)
            return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);

        while (Exts.Left)
        {
            if (!SchanRead16(&Exts, &Type) || !SchanReadVector(&Exts, 2, &Ext))
                return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);

            switch (Type)
            {
                case TLS_EXT_GROUPS:
                    if (!SchanReadVector(&Ext, 2, &List))
                        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
                    Ctx->PeerSentGroups = TRUE;
                    Ctx->PeerGroupCount = 0;
                    while (SchanRead16(&List, &Value))
                    {
                        if (Ctx->PeerGroupCount < SCHAN_MAX_GROUPS)
                            Ctx->PeerGroups[Ctx->PeerGroupCount++] = (USHORT)Value;
                    }
                    break;

                case TLS_EXT_POINT_FORMATS:
                    PointFormats = TRUE;
                    break;

                case TLS_EXT_SIG_ALGS:
                    if (!SchanReadVector(&Ext, 2, &List))
                        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
                    Ctx->PeerSigCount = 0;
                    while (SchanRead16(&List, &Value))
                    {
                        if (Ctx->PeerSigCount < SCHAN_MAX_SIG_SCHEMES)
                            Ctx->PeerSigSchemes[Ctx->PeerSigCount++] = (USHORT)Value;
                    }
                    break;

                case TLS_EXT_EMS:
                    Ctx->UseEms = TRUE;
                    break;

                case TLS_EXT_RENEGOTIATION:
                    if (Ext.Left != 1 || Ext.Ptr[0] != 0)
                        return SchanFail(Ctx, TLS1_ALERT_HANDSHAKE_FAILURE, SEC_E_ILLEGAL_MESSAGE);
                    Ctx->SecureRenegotiation = TRUE;
                    break;

                case TLS_EXT_VERSIONS:
                    if (!SchanReadVector(&Ext, 1, &List) || !List.Left || (List.Left & 1))
                        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
                    HaveVersions = TRUE;
                    while (SchanRead16(&List, &Value))
                    {
                        if (Value == TLS_VERSION_1_3)
                            Offers13 = TRUE;
                        else if (Value == TLS_VERSION_1_2)
                            Offers12 = TRUE;
                    }
                    break;

                case TLS_EXT_KEY_SHARE:
                    if (!SchanReadVector(&Ext, 2, &Shares) || Ext.Left)
                        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
                    HaveShares = TRUE;
                    break;

                case TLS_EXT_ALPN:
                    Status = SchanServerPickAlpn(Ctx, &Ext);
                    if (Status != SEC_E_OK)
                        return Status;
                    break;

                default:
                    break;
            }
        }
    }

    /* Clients without the groups extension still get P-256 */
    if (!Ctx->PeerSentGroups)
    {
        Ctx->PeerGroups[0] = TLS_GROUP_P256;
        Ctx->PeerGroupCount = 1;
    }

    for (i = 0; i < ARRAYSIZE(SchanGroups) && !Group; i++)
    {
        if (SchanListHas(Ctx->PeerGroups, Ctx->PeerGroupCount, SchanGroups[i]) &&
            SchanGroupSupported(SchanGroups[i]))
        {
            Group = SchanGroups[i];
        }
    }

    for (i = 0; i < Ctx->PeerSigCount && !Scheme; i++)
    {
        if (SchanPrivKeyCanSign(&Ctx->Cred->Key, Ctx->PeerSigSchemes[i]))
            Scheme = Ctx->PeerSigSchemes[i];
    }

    /* Without supported_versions the legacy version field decides */
    if (!HaveVersions)
        Offers12 = TRUE;

    if (Offers13 && (Ctx->Protocols & SP_PROT_TLS1_3_SERVER))
    {
        /* TLS 1.3 echoes the legacy session id */
        Ctx->SessionIdSize = (ULONG)Session.Left;
        CopyMemory(Ctx->SessionId, Session.Ptr, Session.Left);

        Status = SchanTls13ServerClientHello(Ctx, Message, Size, ClientSuites, SuiteCount,
                                             HaveShares ? &Shares : NULL, &Handled);
        if (Handled || Status != SEC_E_OK)
            return Status;
        Ctx->SessionIdSize = 0;
        Ctx->Version = TLS_VERSION_1_2;
    }

    if (!Offers12 || !(Ctx->Protocols & SP_PROT_TLS1_2_SERVER))
        return SchanFail(Ctx, TLS1_ALERT_PROTOCOL_VERSION, SEC_E_UNSUPPORTED_FUNCTION);

    /* Session ID resumption needs the same suite and the same extended master secret use */
    Ctx->Session = SchanCacheFindServer(Ctx, Session.Ptr, (ULONG)Session.Left);
    if (Ctx->Session)
    {
        Suite = SchanFindSuite(Ctx->Session->SuiteId);
        if (Suite && Ctx->Session->Version == TLS_VERSION_1_2 && Ctx->Session->Ems == Ctx->UseEms &&
            SchanListHas(ClientSuites, SuiteCount, Suite->Id) && SchanSuiteAllowed(Ctx->Cred, Suite))
        {
            Ctx->Suite = Suite;
            Ctx->Protocol = SP_PROT_TLS1_2_SERVER;
            Ctx->SessionIdSize = Ctx->Session->IdSize;
            CopyMemory(Ctx->SessionId, Ctx->Session->Id, Ctx->Session->IdSize);
            SchanCacheResume(Ctx);
            if (!SchanTranscriptAdd(Ctx, Message, Size))
                return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INSUFFICIENT_MEMORY);
            return SchanServerSendFlight(Ctx, PointFormats, FALSE);
        }
        SchanCacheRelease(Ctx->Session);
        Ctx->Session = NULL;
    }

    Ctx->Suite = NULL;
    for (i = 0; i < SchanSuiteCount() && !Ctx->Suite; i++)
    {
        Suite = SchanSuiteAt(i);
        for (j = 0; j < SuiteCount; j++)
        {
            if (ClientSuites[j] == Suite->Id && SchanServerSuiteUsable(Ctx, Suite, Group, Scheme))
            {
                Ctx->Suite = Suite;
                break;
            }
        }
    }

    if (!Ctx->Suite)
        return SchanFail(Ctx, TLS1_ALERT_HANDSHAKE_FAILURE, SEC_E_ALGORITHM_MISMATCH);

    Ctx->Ephemeral.Group = Group;
    Ctx->Group = (Ctx->Suite->Exchange != SchanKxRsa) ? Group : 0;
    Ctx->SignScheme = Scheme;
    Ctx->Protocol = SP_PROT_TLS1_2_SERVER;

    if (!SchanTranscriptAdd(Ctx, Message, Size))
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INSUFFICIENT_MEMORY);

    /* A TLS 1.3 server marks a downgrade for clients that could have done better */
    return SchanServerSendFlight(Ctx, PointFormats, !Offers13 && (Ctx->Protocols & SP_PROT_TLS1_3_SERVER));
}

static
SECURITY_STATUS
SchanServerCertificate(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    SCHAN_READER Reader, List;
    SECURITY_STATUS Status;

    SchanReaderInit(&Reader, Message + 4, Size - 4);
    if (!SchanReadVector(&Reader, 3, &List) || Reader.Left)
        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);

    if (List.Left)
    {
        Status = SchanStorePeerCertificates(Ctx, &List);
        if (Status != SEC_E_OK)
            return SchanFail(Ctx, TLS1_ALERT_BAD_CERTIFICATE, SEC_E_CERT_UNKNOWN);
        Ctx->PeerSentCert = TRUE;
    }

    Ctx->State = SchanStateServerWaitKeyExchange;
    return SchanTranscriptAdd(Ctx, Message, Size) ? SEC_E_OK : SEC_E_INSUFFICIENT_MEMORY;
}

static
SECURITY_STATUS
SchanServerClientKeyExchange(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    SCHAN_READER Reader, Value;
    SECURITY_STATUS Status;

    SchanReaderInit(&Reader, Message + 4, Size - 4);

    /* RSA carries a two byte length, ECDHE a one byte point length */
    if (!SchanReadVector(&Reader, Ctx->Suite->Exchange == SchanKxRsa ? 2 : 1, &Value) || Reader.Left || !Value.Left)
        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);

    /* A bad RSA block still yields a master key, so that failures look alike (RFC 5246 7.4.7.1) */
    Status = SchanServerExchange(Ctx, Value.Ptr, Value.Left);
    if (Status != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);

    if (!SchanTranscriptAdd(Ctx, Message, Size))
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INSUFFICIENT_MEMORY);

    Status = SchanGenerateMaster(Ctx);
    if (Status == SEC_E_OK)
        Status = SchanGenerateSessionKeys(Ctx);
    if (Status != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);

    Ctx->State = Ctx->PeerSentCert ? SchanStateServerWaitCertVerify : SchanStateServerWaitCcs;
    return SEC_E_OK;
}

static
SECURITY_STATUS
SchanServerCertificateVerify(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    SCHAN_READER Reader, Sig;
    ULONG Scheme;
    SECURITY_STATUS Status;

    SchanReaderInit(&Reader, Message + 4, Size - 4);
    if (!SchanRead16(&Reader, &Scheme) || !SchanReadVector(&Reader, 2, &Sig) || Reader.Left)
        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);

    if (!SchanListHas(SchanVerifySchemes, ARRAYSIZE(SchanVerifySchemes), (USHORT)Scheme))
        return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);

    Status = SchanPubKeyVerify(&Ctx->PeerKey, (USHORT)Scheme, Ctx->Transcript.Data,
                               Ctx->Transcript.Length, Sig.Ptr, Sig.Left);
    if (Status != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_DECRYPT_ERROR, SEC_E_MESSAGE_ALTERED);

    Ctx->State = SchanStateServerWaitCcs;
    return SchanTranscriptAdd(Ctx, Message, Size) ? SEC_E_OK : SEC_E_INSUFFICIENT_MEMORY;
}

static
SECURITY_STATUS
SchanServerFinished(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    SECURITY_STATUS Status;

    Status = SchanCheckFinished(Ctx, Message, Size);
    if (Status != SEC_E_OK)
        return Status;

    /* A resumed session already sent its Finished */
    if (Ctx->Resumed)
    {
        SchanFinishHandshake(Ctx);
        return SEC_E_OK;
    }

    Status = SchanActivateWrite(Ctx);
    if (Status == SEC_E_OK)
        Status = SchanSendFinished(Ctx);
    if (Status != SEC_E_OK)
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);

    SchanFinishHandshake(Ctx);
    SchanCacheStore(Ctx);
    return SEC_E_OK;
}

/* A renegotiation request after the handshake is declined with a warning */
static
SECURITY_STATUS
SchanRefuseRenegotiation(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ UCHAR Type)
{
    if ((Ctx->Server && Type == TLS_HS_CLIENT_HELLO) || (!Ctx->Server && Type == TLS_HS_HELLO_REQUEST))
        return SchanQueueAlert(Ctx, TLS_ALERT_LEVEL_WARNING, TLS1_ALERT_NO_RENEGOTIATION);

    /* Tickets after the handshake carry nothing we keep */
    if (!Ctx->Server && Type == TLS_HS_NEW_TICKET)
        return SEC_E_OK;

    return SchanFail(Ctx, TLS1_ALERT_UNEXPECTED_MESSAGE, SEC_E_ILLEGAL_MESSAGE);
}

static
SECURITY_STATUS
SchanDispatchMessage(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size)
{
    UCHAR Type = Message[0];

    if (Ctx->State == SchanStateConnected)
    {
        if (Ctx->Version == TLS_VERSION_1_3)
            return SchanTls13PostHandshake(Ctx, Message, Size);
        return SchanRefuseRenegotiation(Ctx, Type);
    }

    /* A client ignores HelloRequest while a handshake runs */
    if (!Ctx->Server && Type == TLS_HS_HELLO_REQUEST && Ctx->Version != TLS_VERSION_1_3)
        return SEC_E_OK;

    switch (Ctx->State)
    {
        case SchanStateClientWaitServerHello:
            if (Type == TLS_HS_SERVER_HELLO)
                return SchanClientServerHello(Ctx, Message, Size);
            break;

        case SchanStateClientWaitCertificate:
            if (Type == TLS_HS_CERTIFICATE)
                return SchanClientCertificate(Ctx, Message, Size);
            break;

        case SchanStateClientWaitKeyExchange:
            if (Type == TLS_HS_CERT_STATUS && Ctx->ChainPending)
                return SchanClientCertificateStatus(Ctx, Message, Size);
            if (Type == TLS_HS_SERVER_KX)
            {
                SECURITY_STATUS Status = SchanClientPendingChain(Ctx);

                if (Status != SEC_E_OK)
                    return Status;
                return SchanClientServerKeyExchange(Ctx, Message, Size);
            }
            break;

        case SchanStateClientWaitHelloDone:
            if (Type == TLS_HS_CERT_STATUS && Ctx->ChainPending)
                return SchanClientCertificateStatus(Ctx, Message, Size);
            if (Ctx->ChainPending)
            {
                SECURITY_STATUS Status = SchanClientPendingChain(Ctx);

                if (Status != SEC_E_OK)
                    return Status;
            }
            if (Type == TLS_HS_CERT_REQUEST)
                return SchanClientCertificateRequest(Ctx, Message, Size);
            if (Type == TLS_HS_SERVER_DONE)
            {
                if (Size != 4)
                    return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
                if (!SchanTranscriptAdd(Ctx, Message, Size))
                    return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INSUFFICIENT_MEMORY);
                if (SchanClientCredsDeferred(Ctx))
                    return SEC_I_INCOMPLETE_CREDENTIALS;
                return SchanClientFlight(Ctx);
            }
            break;

        case SchanStateClientWaitCcs:
            if (Type == TLS_HS_NEW_TICKET && Ctx->TicketExpected)
            {
                Ctx->TicketExpected = FALSE;
                if (!SchanTranscriptAdd(Ctx, Message, Size))
                    return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INSUFFICIENT_MEMORY);
                return SEC_E_OK;
            }
            break;

        case SchanState13WaitExtensions:
        case SchanState13WaitCertificate:
        case SchanState13WaitCertVerify:
        case SchanState13WaitFinished:
            return SchanTls13Message(Ctx, Message, Size);

        case SchanStateClientWaitFinished:
            if (Type == TLS_HS_FINISHED)
            {
                SECURITY_STATUS Status = SchanCheckFinished(Ctx, Message, Size);

                if (Status != SEC_E_OK)
                    return Status;

                /* In an abbreviated handshake the client answers the server Finished */
                if (Ctx->Resumed)
                {
                    Status = SchanActivateWrite(Ctx);
                    if (Status == SEC_E_OK)
                        Status = SchanSendFinished(Ctx);
                    if (Status != SEC_E_OK)
                        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, Status);
                    SchanFinishHandshake(Ctx);
                    return SEC_E_OK;
                }

                SchanFinishHandshake(Ctx);
                SchanCacheStore(Ctx);
                return SEC_E_OK;
            }
            break;

        case SchanStateServerWaitClientHello:
            if (Type == TLS_HS_CLIENT_HELLO)
                return SchanServerClientHello(Ctx, Message, Size);
            break;

        case SchanStateServerWaitCertificate:
            if (Type == TLS_HS_CERTIFICATE)
                return SchanServerCertificate(Ctx, Message, Size);
            break;

        case SchanStateServerWaitKeyExchange:
            if (Type == TLS_HS_CLIENT_KX)
                return SchanServerClientKeyExchange(Ctx, Message, Size);
            break;

        case SchanStateServerWaitCertVerify:
            if (Type == TLS_HS_CERT_VERIFY)
                return SchanServerCertificateVerify(Ctx, Message, Size);
            break;

        case SchanStateServerWaitFinished:
            if (Type == TLS_HS_FINISHED)
                return SchanServerFinished(Ctx, Message, Size);
            break;

        default:
            break;
    }

    return SchanFail(Ctx, TLS1_ALERT_UNEXPECTED_MESSAGE, SEC_E_ILLEGAL_MESSAGE);
}

static
SECURITY_STATUS
SchanHandshakeRecord(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Plain,
    _In_ SIZE_T Size)
{
    SIZE_T Length;
    SECURITY_STATUS Status;

    if (!Size)
        return SchanFail(Ctx, TLS1_ALERT_UNEXPECTED_MESSAGE, SEC_E_ILLEGAL_MESSAGE);
    if (!SchanBufAppend(&Ctx->Message, Plain, Size))
        return SchanFail(Ctx, TLS1_ALERT_INTERNAL_ERROR, SEC_E_INSUFFICIENT_MEMORY);

    while (Ctx->Message.Length >= 4)
    {
        Length = ((SIZE_T)Ctx->Message.Data[1] << 16) | ((SIZE_T)Ctx->Message.Data[2] << 8) |
                 Ctx->Message.Data[3];
        if (Length > SCHAN_MAX_HANDSHAKE)
            return SchanFail(Ctx, TLS1_ALERT_ILLEGAL_PARAMETER, SEC_E_ILLEGAL_MESSAGE);
        if (Ctx->Message.Length < 4 + Length)
            break;

        Status = SchanDispatchMessage(Ctx, Ctx->Message.Data, 4 + Length);
        if (Status == SEC_I_INCOMPLETE_CREDENTIALS)
            SchanBufConsume(&Ctx->Message, 4 + Length);
        if (Status != SEC_E_OK)
            return Status;
        SchanBufConsume(&Ctx->Message, 4 + Length);
    }
    return SEC_E_OK;
}

static
SECURITY_STATUS
SchanChangeCipherSpec(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Plain,
    _In_ SIZE_T Size)
{
    if (Size != 1 || Plain[0] != 1)
        return SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);

    if (Ctx->Message.Length ||
        (Ctx->State != SchanStateClientWaitCcs && Ctx->State != SchanStateServerWaitCcs))
    {
        return SchanFail(Ctx, TLS1_ALERT_UNEXPECTED_MESSAGE, SEC_E_ILLEGAL_MESSAGE);
    }

    SchanDirectionClear(&Ctx->Read);
    Ctx->Read = Ctx->PendingRead;
    Ctx->Read.Active = TRUE;
    ZeroMemory(&Ctx->PendingRead, sizeof(Ctx->PendingRead));

    Ctx->State = Ctx->Server ? SchanStateServerWaitFinished : SchanStateClientWaitFinished;
    return SEC_E_OK;
}

SECURITY_STATUS
SchanHandshakeStart(
    _Inout_ PSCHAN_CTX Ctx)
{
    if (!SchanSslReady())
        return SEC_E_INTERNAL_ERROR;
    if (Ctx->Server)
    {
        Ctx->State = SchanStateServerWaitClientHello;
        return SEC_E_OK;
    }
    return SchanClientHello(Ctx, FALSE);
}

SECURITY_STATUS
SchanHandshakeInput(
    _Inout_ PSCHAN_CTX Ctx,
    _Inout_updates_bytes_(Size) PBYTE Data,
    _In_ SIZE_T Size,
    _Out_ PSIZE_T Consumed,
    _Out_ PSIZE_T Needed)
{
    BOOLEAN WasConnected = (Ctx->State == SchanStateConnected);
    SIZE_T Offset = 0, RecordSize, PlainSize;
    SECURITY_STATUS Status;
    PBYTE Plain;
    UCHAR Alert, Type;

    *Consumed = 0;
    *Needed = 0;

    /* A post-handshake record DecryptMessage already opened */
    if (Ctx->PostRecordSize)
    {
        *Consumed = min(Ctx->PostRecordSize, Size);
        Ctx->PostRecordSize = 0;
        Status = SchanHandshakeRecord(Ctx, Ctx->PostPlain.Data, Ctx->PostPlain.Length);
        SchanBufFree(&Ctx->PostPlain);
        return Status;
    }

    while (Offset < Size)
    {
        if (!WasConnected && Ctx->State == SchanStateConnected)
            break;

        Status = SchanScanRecord(Data + Offset, Size - Offset, &RecordSize);
        if (Status == SEC_E_INCOMPLETE_MESSAGE)
        {
            *Needed = RecordSize - (Size - Offset);
            return SEC_E_INCOMPLETE_MESSAGE;
        }
        if (Status != SEC_E_OK)
            return SchanFail(Ctx, TLS1_ALERT_UNEXPECTED_MESSAGE, SEC_E_ILLEGAL_MESSAGE);

        /* TLS 1.3 compatibility change_cipher_spec records carry nothing */
        if (Ctx->Version == TLS_VERSION_1_3 && !WasConnected && Data[Offset] == TLS_CONTENT_CCS)
        {
            if (RecordSize != SCHAN_RECORD_HEADER + 1 || Data[Offset + SCHAN_RECORD_HEADER] != 1)
                return SchanFail(Ctx, TLS1_ALERT_UNEXPECTED_MESSAGE, SEC_E_ILLEGAL_MESSAGE);
            Offset += RecordSize;
            *Consumed = Offset;
            continue;
        }

        Status = SchanOpenRecord(&Ctx->Read, Data + Offset, RecordSize, &Type, &Plain, &PlainSize, &Alert);
        if (Status != SEC_E_OK)
            return SchanFail(Ctx, Alert, Status);

        Offset += RecordSize;
        *Consumed = Offset;

        switch (Type)
        {
            case TLS_CONTENT_HANDSHAKE:
                Status = SchanHandshakeRecord(Ctx, Plain, PlainSize);
                break;

            case TLS_CONTENT_CCS:
                Status = SchanChangeCipherSpec(Ctx, Plain, PlainSize);
                break;

            case TLS_CONTENT_ALERT:
                if (PlainSize != 2)
                {
                    Status = SchanFail(Ctx, TLS1_ALERT_DECODE_ERROR, SEC_E_ILLEGAL_MESSAGE);
                    break;
                }
                Status = SchanAlertToStatus(Plain[0], Plain[1]);
                if (Plain[0] == TLS_ALERT_LEVEL_FATAL)
                {
                    Ctx->State = SchanStateFailed;
                    return Status;
                }
                if (Status == SEC_I_CONTEXT_EXPIRED)
                {
                    Ctx->State = SchanStateClosed;
                    return Status;
                }
                if (++Ctx->Warnings > SCHAN_MAX_WARNINGS)
                    return SEC_I_CONTEXT_EXPIRED;
                Status = SEC_E_OK;
                break;

            default:
                if (WasConnected)
                {
                    Status = SEC_E_OK;
                    break;
                }
                Status = SchanFail(Ctx, TLS1_ALERT_UNEXPECTED_MESSAGE, SEC_E_ILLEGAL_MESSAGE);
                break;
        }

        if (Status != SEC_E_OK)
            return Status;

        /* After the handshake one record is handled per call */
        if (WasConnected)
            break;
    }

    if (WasConnected || Ctx->State == SchanStateConnected)
        return SEC_E_OK;
    return SEC_I_CONTINUE_NEEDED;
}

VOID
SchanHandshakeCleanup(
    _Inout_ PSCHAN_CTX Ctx)
{
    SchanTls13Cleanup(Ctx);
    SchanEphemeralFree(&Ctx->Ephemeral);
    SchanBufFree(&Ctx->Transcript);
    SchanBufFree(&Ctx->Message);
    SchanBufFree(&Ctx->Output);
    SchanDirectionClear(&Ctx->Read);
    SchanDirectionClear(&Ctx->Write);
    SchanDirectionClear(&Ctx->PendingRead);
    SchanDirectionClear(&Ctx->PendingWrite);
    SchanPubKeyFree(&Ctx->PeerKey);
    if (Ctx->PeerCert)
        CertFreeCertificateContext(Ctx->PeerCert);
    if (Ctx->PeerStore)
        CertCloseStore(Ctx->PeerStore, 0);
    Ctx->PeerCert = NULL;
    Ctx->PeerStore = NULL;
    SchanKeyScheduleFree(Ctx);
    SchanFree(Ctx->AlpnList);
    Ctx->AlpnList = NULL;
    Ctx->AlpnListSize = 0;
    SchanBufFree(&Ctx->OcspResponse);
}
