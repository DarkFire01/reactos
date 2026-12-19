/*
 * PROJECT:     ReactOS Schannel
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     QueryContextAttributes for TLS contexts
 */

#include "schanp.h"

#define NDEBUG
#include <debug.h>

typedef struct _SecPkgContext_ConnectionInfoEx
{
    DWORD dwVersion;
    DWORD dwProtocol;
    WCHAR szCipher[SZ_ALG_MAX_SIZE];
    DWORD dwCipherStrength;
    WCHAR szHash[SZ_ALG_MAX_SIZE];
    DWORD dwHashStrength;
    WCHAR szExchange[SZ_ALG_MAX_SIZE];
    DWORD dwExchStrength;
} SecPkgContext_ConnectionInfoEx, *PSecPkgContext_ConnectionInfoEx;

#define SCHAN_CONNECTION_INFO_EX_V1 1

static const CHAR SchanUniquePrefix[] = "tls-unique:";
static const CHAR SchanEndpointPrefix[] = "tls-server-end-point:";

/* Names used by the provider cipher suite table */
static const WCHAR SchanCipherNameW[] = L"AES";
static const WCHAR SchanExchangeEcdhW[] = L"ECDH";
static const WCHAR SchanExchangeRsaW[] = L"RSA";
static const WCHAR SchanCertRsaW[] = L"RSA";
static const WCHAR SchanCertEcdsaW[] = L"ECDSA";
static const WCHAR SchanChaChaNameW[] = L"CHACHA20_POLY1305";
static const WCHAR SchanEmptyW[] = L"";

static
PWSTR
SchanDupStringW(
    _In_z_ PCWSTR Source)
{
    SIZE_T Size = (wcslen(Source) + 1) * sizeof(WCHAR);
    PWSTR Copy = SchanAlloc(Size);

    if (Copy)
        CopyMemory(Copy, Source, Size);
    return Copy;
}

static
PSTR
SchanDupStringA(
    _In_z_ PCWSTR Source)
{
    int Size = WideCharToMultiByte(CP_ACP, 0, Source, -1, NULL, 0, NULL, NULL);
    PSTR Copy;

    if (Size <= 0)
        return NULL;
    Copy = SchanAlloc(Size);
    if (Copy)
        WideCharToMultiByte(CP_ACP, 0, Source, -1, Copy, Size, NULL, NULL);
    return Copy;
}

/* Returns a string the caller frees with FreeContextBuffer in the wanted width */
static
PVOID
SchanDupString(
    _In_z_ PCWSTR Source,
    _In_ BOOLEAN Unicode)
{
    if (Unicode)
        return SchanDupStringW(Source);
    return SchanDupStringA(Source);
}

static
VOID
SchanCopyName(
    _Out_writes_(SZ_ALG_MAX_SIZE) PWSTR Dest,
    _In_z_ PCWSTR Source)
{
    wcsncpy(Dest, Source, SZ_ALG_MAX_SIZE - 1);
    Dest[SZ_ALG_MAX_SIZE - 1] = UNICODE_NULL;
}

static
PCWSTR
SchanCipherName(
    _In_ PCSCHAN_SUITE Suite)
{
    return (Suite->Bulk == SchanBulkChaCha20) ? SchanChaChaNameW : SchanCipherNameW;
}

/* TLS 1.3 suites name no exchange or certificate algorithm */
static
PCWSTR
SchanExchangeName(
    _In_ PCSCHAN_SUITE Suite)
{
    switch (Suite->Exchange)
    {
        case SchanKxRsa:
            return SchanExchangeRsaW;
        case SchanKxTls13:
            return SchanEmptyW;
        default:
            return SchanExchangeEcdhW;
    }
}

static
PCWSTR
SchanSuiteCertName(
    _In_ PCSCHAN_SUITE Suite)
{
    switch (Suite->Exchange)
    {
        case SchanKxEcdheEcdsa:
            return SchanCertEcdsaW;
        case SchanKxTls13:
            return SchanEmptyW;
        default:
            return SchanCertRsaW;
    }
}

static
BOOLEAN
SchanSuiteIsAead(
    _In_ PCSCHAN_SUITE Suite)
{
    return Suite->Bulk != SchanBulkAesCbc;
}

static
SCHAN_HASH
SchanSuiteHash(
    _In_ PCSCHAN_SUITE Suite)
{
    if (SchanSuiteIsAead(Suite))
        return (SCHAN_HASH)Suite->PrfHash;
    return (SCHAN_HASH)Suite->MacHash;
}

/* Fixed and variable trailer sizes reported by the cipher length lookup */
static
VOID
SchanTrailerParts(
    _In_ PCSCHAN_SUITE Suite,
    _Out_ PULONG Fixed,
    _Out_ PULONG Variable)
{
    if (SchanSuiteIsAead(Suite))
    {
        *Fixed = 16;
        *Variable = 0;
    }
    else
    {
        *Fixed = SchanHashSize((SCHAN_HASH)Suite->MacHash);
        *Variable = 16;
    }
}

/* Record header and worst case trailer, as reported in the stream sizes */
VOID
SchanStreamOverhead(
    _In_ PCSCHAN_SUITE Suite,
    _Out_ PULONG Header,
    _Out_ PULONG Trailer)
{
    ULONG Fixed, Variable;

    SchanTrailerParts(Suite, &Fixed, &Variable);
    *Header = (ULONG)SchanRecordHeaderSize(Suite);
    *Trailer = Fixed + Variable;

    /* Room for the inner type and a KeyUpdate record after the data */
    if (SchanSuiteIsTls13(Suite))
        *Trailer = 2 * (Fixed + Variable) + SCHAN_RECORD_HEADER + 7;
}

static
PCCERT_CONTEXT
SchanServerCertificate(
    _In_ PSCHAN_CTX Ctx)
{
    if (Ctx->Server)
        return Ctx->Cred->Cert;
    return Ctx->PeerCert;
}

static
SCHAN_HASH
SchanEndpointHash(
    _In_ PCCERT_CONTEXT Cert)
{
    PCCRYPT_OID_INFO Info;

    Info = CryptFindOIDInfo(CRYPT_OID_INFO_OID_KEY,
                            Cert->pCertInfo->SignatureAlgorithm.pszObjId,
                            CRYPT_SIGN_ALG_OID_GROUP_ID);
    if (Info)
    {
        if (Info->Algid == CALG_SHA_384)
            return SchanHashSha384;
        if (Info->Algid == CALG_SHA_512)
            return SchanHashSha512;
    }

    /* MD5, SHA1 and unknown algorithms all map to SHA256 */
    return SchanHashSha256;
}

static
SECURITY_STATUS
SchanBuildBindings(
    _In_z_ PCSTR Prefix,
    _In_reads_bytes_(Size) PCBYTE Data,
    _In_ ULONG Size,
    _Out_ SecPkgContext_Bindings *Bindings)
{
    SEC_CHANNEL_BINDINGS *Block;
    ULONG PrefixSize = (ULONG)strlen(Prefix);
    ULONG Total = sizeof(*Block) + PrefixSize + Size;

    Block = SchanAlloc(Total);
    if (!Block)
        return SEC_E_INSUFFICIENT_MEMORY;

    Block->cbApplicationDataLength = PrefixSize + Size;
    Block->dwApplicationDataOffset = sizeof(*Block);
    CopyMemory((PBYTE)Block + sizeof(*Block), Prefix, PrefixSize);
    CopyMemory((PBYTE)Block + sizeof(*Block) + PrefixSize, Data, Size);

    Bindings->BindingsLength = Total;
    Bindings->Bindings = Block;
    return SEC_E_OK;
}

static
SECURITY_STATUS
SchanQueryNames(
    _In_ PSCHAN_CTX Ctx,
    _Out_ PVOID Buffer,
    _In_ BOOLEAN Unicode)
{
    DWORD Flags = CERT_X500_NAME_STR | CERT_NAME_STR_NO_PLUS_FLAG;
    PCCERT_CONTEXT Cert = Ctx->PeerCert;
    DWORD Chars;
    PWSTR Name;
    PVOID Result;

    if (!Cert)
        return SEC_E_UNSUPPORTED_FUNCTION;

    Chars = CertNameToStrW(Cert->dwCertEncodingType, &Cert->pCertInfo->Subject, Flags, NULL, 0);
    if (Chars <= 1)
        return SEC_E_UNSUPPORTED_FUNCTION;

    Name = SchanAlloc(Chars * sizeof(WCHAR));
    if (!Name)
        return SEC_E_INSUFFICIENT_MEMORY;

    if (CertNameToStrW(Cert->dwCertEncodingType, &Cert->pCertInfo->Subject, Flags, Name, Chars) <= 1)
    {
        SchanFree(Name);
        return SEC_E_UNSUPPORTED_FUNCTION;
    }

    if (Unicode)
    {
        ((PSecPkgContext_NamesW)Buffer)->sUserName = Name;
        return SEC_E_OK;
    }

    Result = SchanDupStringA(Name);
    SchanFree(Name);
    if (!Result)
        return SEC_E_INSUFFICIENT_MEMORY;
    ((PSecPkgContext_NamesA)Buffer)->sUserName = Result;
    return SEC_E_OK;
}

static
SECURITY_STATUS
SchanQueryKeyInfo(
    _In_ PSCHAN_CTX Ctx,
    _Out_ PVOID Buffer,
    _In_ BOOLEAN Unicode)
{
    PSecPkgContext_KeyInfoW Info = Buffer;
    PCSCHAN_SUITE Suite = Ctx->Suite;
    PCWSTR CertName;
    BOOLEAN Ecdsa;

    ZeroMemory(Info, sizeof(*Info));
    if (!Suite)
        return SEC_E_INTERNAL_ERROR;

    if (SchanSuiteIsTls13(Suite))
        Ecdsa = (Ctx->Server ? Ctx->Cred->Key.Type : Ctx->PeerKey.Type) == SchanKeyEcdsa;
    else
        Ecdsa = (Suite->Exchange == SchanKxEcdheEcdsa);
    CertName = Ecdsa ? SchanCertEcdsaW : SchanCertRsaW;

    Info->KeySize = Suite->KeyBytes * 8;
    Info->EncryptAlgorithm = Suite->CipherAlg;
    Info->SignatureAlgorithm = Ecdsa ? CALG_ECDSA : CALG_RSA_SIGN;
    Info->sEncryptAlgorithmName = SchanDupString(SchanCipherName(Suite), Unicode);
    Info->sSignatureAlgorithmName = SchanDupString(CertName, Unicode);

    if (!Info->sEncryptAlgorithmName || !Info->sSignatureAlgorithmName)
    {
        SchanFree(Info->sEncryptAlgorithmName);
        SchanFree(Info->sSignatureAlgorithmName);
        Info->sEncryptAlgorithmName = NULL;
        Info->sSignatureAlgorithmName = NULL;
        return SEC_E_INSUFFICIENT_MEMORY;
    }
    return SEC_E_OK;
}

static
SECURITY_STATUS
SchanQueryPackageInfo(
    _Out_ PVOID Buffer,
    _In_ BOOLEAN Unicode)
{
    static const WCHAR Name[] = SCHANNEL_NAME_W;
    static const WCHAR Comment[] = L"Schannel Security Package";
    SIZE_T NameSize, CommentSize, CharSize = Unicode ? sizeof(WCHAR) : sizeof(CHAR);
    PSecPkgInfoW Info;
    PBYTE Strings;

    NameSize = (wcslen(Name) + 1) * CharSize;
    CommentSize = (wcslen(Comment) + 1) * CharSize;

    /* One block so a single FreeContextBuffer releases everything */
    Info = SchanAlloc(sizeof(*Info) + NameSize + CommentSize);
    if (!Info)
        return SEC_E_INSUFFICIENT_MEMORY;

    Info->fCapabilities = SCHAN_PACKAGE_CAPS;
    Info->wVersion = 1;
    Info->wRPCID = UNISP_RPC_ID;
    Info->cbMaxToken = SCHAN_PACKAGE_MAX_TOKEN;

    Strings = (PBYTE)(Info + 1);
    if (Unicode)
    {
        CopyMemory(Strings, Name, NameSize);
        CopyMemory(Strings + NameSize, Comment, CommentSize);
    }
    else
    {
        WideCharToMultiByte(CP_ACP, 0, Name, -1, (PSTR)Strings, (int)NameSize, NULL, NULL);
        WideCharToMultiByte(CP_ACP, 0, Comment, -1, (PSTR)(Strings + NameSize), (int)CommentSize, NULL, NULL);
    }
    Info->Name = (SEC_WCHAR *)Strings;
    Info->Comment = (SEC_WCHAR *)(Strings + NameSize);

    ((PSecPkgContext_PackageInfoW)Buffer)->PackageInfo = Info;
    return SEC_E_OK;
}

static
SECURITY_STATUS
SchanQueryConnectionInfo(
    _In_ PSCHAN_CTX Ctx,
    _Out_ PSecPkgContext_ConnectionInfo Info)
{
    PCSCHAN_SUITE Suite = Ctx->Suite;
    SCHAN_HASH Hash;

    ZeroMemory(Info, sizeof(*Info));
    if (!Suite)
        return SEC_E_INTERNAL_ERROR;

    Hash = SchanSuiteHash(Suite);

    Info->dwProtocol = Ctx->Protocol;
    Info->aiCipher = Suite->CipherAlg;
    Info->dwCipherStrength = Suite->KeyBytes * 8;
    Info->aiHash = SchanHashAlgId(Hash);
    Info->dwHashStrength = SchanSuiteIsAead(Suite) ? 0 : SchanHashSize(Hash) * 8;
    if (Suite->Exchange == SchanKxRsa)
        Info->aiExch = CALG_RSA_KEYX;
    else if (Suite->Exchange != SchanKxTls13)
        Info->aiExch = CALG_ECDH_EPHEM;
    Info->dwExchStrength = Ctx->ExchangeBits;
    return SEC_E_OK;
}

static
SECURITY_STATUS
SchanQueryConnectionInfoEx(
    _In_ PSCHAN_CTX Ctx,
    _Out_ PSecPkgContext_ConnectionInfoEx Info)
{
    PCSCHAN_SUITE Suite = Ctx->Suite;
    SCHAN_HASH Hash;

    if (Info->dwVersion != SCHAN_CONNECTION_INFO_EX_V1)
        return SEC_E_INVALID_PARAMETER;
    if (!Suite)
        return SEC_E_INTERNAL_ERROR;

    Hash = SchanSuiteHash(Suite);

    Info->dwProtocol = Ctx->Protocol;
    SchanCopyName(Info->szCipher, SchanCipherName(Suite));
    Info->dwCipherStrength = Suite->KeyBytes * 8;

    /* The provider table names no hash for AEAD suites */
    SchanCopyName(Info->szHash, SchanSuiteIsAead(Suite) ? SchanEmptyW : SchanHashName(Hash));
    Info->dwHashStrength = SchanSuiteIsAead(Suite) ? 0 : SchanHashSize(Hash) * 8;
    SchanCopyName(Info->szExchange, SchanExchangeName(Suite));
    Info->dwExchStrength = Ctx->ExchangeBits;
    return SEC_E_OK;
}

/* The cipher info is the provider's own suite record */
static
SECURITY_STATUS
SchanQueryCipherInfo(
    _In_ PSCHAN_CTX Ctx,
    _Out_ PSecPkgContext_CipherInfo Info)
{
    NCRYPT_SSL_CIPHER_SUITE Suite;
    SECURITY_STATUS Status;

    ZeroMemory(Info, sizeof(*Info));
    if (!Ctx->Suite)
        return SEC_E_INTERNAL_ERROR;

    ZeroMemory(&Suite, sizeof(Suite));
    Status = SchanSslSuiteInfo(Ctx->Version, Ctx->Suite->Id, Ctx->Group, &Suite);
    if (Status != ERROR_SUCCESS)
        return Status;

    C_ASSERT(sizeof(Info->szCipherSuite) == sizeof(Suite.szCipherSuite));
    Info->dwVersion = SECPKGCONTEXT_CIPHERINFO_V1;
    Info->dwProtocol = Suite.dwProtocol;
    Info->dwCipherSuite = Suite.dwCipherSuite;
    Info->dwBaseCipherSuite = Suite.dwBaseCipherSuite;
    CopyMemory(Info->szCipherSuite, Suite.szCipherSuite, sizeof(Info->szCipherSuite));
    CopyMemory(Info->szCipher, Suite.szCipher, sizeof(Info->szCipher));
    Info->dwCipherLen = Suite.dwCipherLen;
    Info->dwCipherBlockLen = Suite.dwCipherBlockLen;
    CopyMemory(Info->szHash, Suite.szHash, sizeof(Info->szHash));
    Info->dwHashLen = Suite.dwHashLen;
    CopyMemory(Info->szExchange, Suite.szExchange, sizeof(Info->szExchange));
    Info->dwMinExchangeLen = Suite.dwMinExchangeLen;
    Info->dwMaxExchangeLen = Suite.dwMaxExchangeLen;
    CopyMemory(Info->szCertificate, Suite.szCertificate, sizeof(Info->szCertificate));
    Info->dwKeyType = Ctx->Group;
    return SEC_E_OK;
}

SECURITY_STATUS
SchanQueryContext(
    _In_ PSCHAN_CTX Ctx,
    _In_ ULONG Attribute,
    _Out_ PVOID Buffer,
    _In_ BOOLEAN Unicode)
{
    PCSCHAN_SUITE Suite = Ctx->Suite;
    ULONG Fixed, Variable;

    switch (Attribute)
    {
        case SECPKG_ATTR_SIZES:
        {
            PSecPkgContext_Sizes Sizes = Buffer;

            if (!Suite)
                return SEC_E_INTERNAL_ERROR;
            SchanTrailerParts(Suite, &Fixed, &Variable);
            Sizes->cbMaxToken = SCHAN_MAX_PLAINTEXT - Fixed - Variable;
            Sizes->cbMaxSignature = Fixed;
            Sizes->cbBlockSize = 16;
            Sizes->cbSecurityTrailer = Fixed + Variable + (ULONG)SchanRecordHeaderSize(Suite);
            return SEC_E_OK;
        }

        case SECPKG_ATTR_NAMES:
            return SchanQueryNames(Ctx, Buffer, Unicode);

        case SECPKG_ATTR_LIFESPAN:
        {
            PSecPkgContext_Lifespan Life = Buffer;

            if (Ctx->PeerCert)
            {
                Life->tsStart.LowPart = Ctx->PeerCert->pCertInfo->NotBefore.dwLowDateTime;
                Life->tsStart.HighPart = Ctx->PeerCert->pCertInfo->NotBefore.dwHighDateTime;
                Life->tsExpiry.LowPart = Ctx->PeerCert->pCertInfo->NotAfter.dwLowDateTime;
                Life->tsExpiry.HighPart = Ctx->PeerCert->pCertInfo->NotAfter.dwHighDateTime;
            }
            else
            {
                Life->tsStart.LowPart = 0;
                Life->tsStart.HighPart = 0;
                Life->tsExpiry.LowPart = (ULONG)SCHAN_DEFAULT_EXPIRY;
                Life->tsExpiry.HighPart = (LONG)(SCHAN_DEFAULT_EXPIRY >> 32);
            }
            return SEC_E_OK;
        }

        case SECPKG_ATTR_STREAM_SIZES:
        {
            PSecPkgContext_StreamSizes Sizes = Buffer;

            if (!Suite)
                return SEC_E_INTERNAL_ERROR;
            SchanStreamOverhead(Suite, &Sizes->cbHeader, &Sizes->cbTrailer);
            Sizes->cbMaximumMessage = SCHAN_MAX_PLAINTEXT;
            Sizes->cbBuffers = 4;
            Sizes->cbBlockSize = 16;
            return SEC_E_OK;
        }

        case SECPKG_ATTR_KEY_INFO:
            return SchanQueryKeyInfo(Ctx, Buffer, Unicode);

        case SECPKG_ATTR_PROTO_INFO:
        {
            PSecPkgContext_ProtoInfoW Info = Buffer;

            if (Ctx->Version != TLS_VERSION_1_2 && Ctx->Version != TLS_VERSION_1_3)
                return SEC_E_UNSUPPORTED_FUNCTION;
            Info->sProtocolName = SchanDupString(L"TLS", Unicode);
            if (!Info->sProtocolName)
                return SEC_E_INSUFFICIENT_MEMORY;
            Info->majorVersion = 1;
            Info->minorVersion = (Ctx->Version == TLS_VERSION_1_3) ? 3 : 2;
            return SEC_E_OK;
        }

        case SECPKG_ATTR_PACKAGE_INFO:
            return SchanQueryPackageInfo(Buffer, Unicode);

        case SECPKG_ATTR_UNIQUE_BINDINGS:
            if (Ctx->State != SchanStateConnected || Ctx->Version == TLS_VERSION_1_3)
                return SEC_E_UNSUPPORTED_FUNCTION;
            /* The first Finished of a full handshake is always the client one */
            return SchanBuildBindings(SchanUniquePrefix, Ctx->ClientVerify, SCHAN_VERIFY_SIZE, Buffer);

        case SECPKG_ATTR_ENDPOINT_BINDINGS:
        {
            PCCERT_CONTEXT Cert = SchanServerCertificate(Ctx);
            BYTE Digest[SCHAN_MAX_HASH];
            SCHAN_HASH Hash;

            if (!Cert)
                return SEC_E_UNSUPPORTED_FUNCTION;
            Hash = SchanEndpointHash(Cert);
            SchanHashData(Hash, Cert->pbCertEncoded, Cert->cbCertEncoded, Digest);
            return SchanBuildBindings(SchanEndpointPrefix, Digest, SchanHashSize(Hash), Buffer);
        }

        case SECPKG_ATTR_REMOTE_CERT_CONTEXT:
            if (!Ctx->PeerCert)
                return SEC_E_NO_CREDENTIALS;
            *(PCCERT_CONTEXT *)Buffer = CertDuplicateCertificateContext(Ctx->PeerCert);
            return SEC_E_OK;

        case SECPKG_ATTR_LOCAL_CERT_CONTEXT:
        {
            PCCERT_CONTEXT Local = Ctx->Server || Ctx->SentClientCert ? Ctx->Cred->Cert : NULL;

            if (!Local)
                return SEC_E_NO_CREDENTIALS;
            *(PCCERT_CONTEXT *)Buffer = CertDuplicateCertificateContext(Local);
            return SEC_E_OK;
        }

        case SECPKG_ATTR_CONNECTION_INFO:
            return SchanQueryConnectionInfo(Ctx, Buffer);

        case SECPKG_ATTR_SESSION_INFO:
        {
            PSecPkgContext_SessionInfo Info = Buffer;

            ZeroMemory(Info, sizeof(*Info));
            if (Ctx->Resumed)
                Info->dwFlags = SSL_SESSION_RECONNECT;
            Info->cbSessionId = min(Ctx->SessionIdSize, sizeof(Info->rgbSessionId));
            CopyMemory(Info->rgbSessionId, Ctx->SessionId, Info->cbSessionId);
            return SEC_E_OK;
        }

        case SECPKG_ATTR_CIPHER_INFO:
            return SchanQueryCipherInfo(Ctx, Buffer);

        case SECPKG_ATTR_APPLICATION_PROTOCOL:
            SchanQueryAppProtocol(Ctx, Buffer);
            return SEC_E_OK;

        case SECPKG_ATTR_CONNECTION_INFO_EX:
            return SchanQueryConnectionInfoEx(Ctx, Buffer);

        default:
            return SEC_E_UNSUPPORTED_FUNCTION;
    }
}

static
SECURITY_STATUS
SchanQueryContextCommon(
    _In_ PCtxtHandle Context,
    _In_ ULONG Attribute,
    _Out_ PVOID Buffer,
    _In_ BOOLEAN Unicode)
{
    PSCHAN_CTX Ctx;
    SECURITY_STATUS Status;

    if (!Buffer)
        return SEC_E_INVALID_PARAMETER;

    Ctx = (PSCHAN_CTX)SchanHandleReference(Context, SCHAN_HANDLE_CTX);
    if (!Ctx)
        return SEC_E_INVALID_HANDLE;

    EnterCriticalSection(&Ctx->Lock);
    Status = SchanQueryContext(Ctx, Attribute, Buffer, Unicode);
    LeaveCriticalSection(&Ctx->Lock);

    SchanObjectRelease(&Ctx->Header);
    return Status;
}

SECURITY_STATUS
SEC_ENTRY
SchanQueryContextAttributesW(
    _In_ PCtxtHandle Context,
    _In_ ULONG Attribute,
    _Out_ PVOID Buffer)
{
    return SchanQueryContextCommon(Context, Attribute, Buffer, TRUE);
}

SECURITY_STATUS
SEC_ENTRY
SchanQueryContextAttributesA(
    _In_ PCtxtHandle Context,
    _In_ ULONG Attribute,
    _Out_ PVOID Buffer)
{
    return SchanQueryContextCommon(Context, Attribute, Buffer, FALSE);
}
