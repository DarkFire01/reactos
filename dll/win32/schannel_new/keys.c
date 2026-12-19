/*
 * PROJECT:     ReactOS Schannel
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Asymmetric keys: ECDHE, peer certificate keys and local private keys
 */

#include "schanp.h"

#define NDEBUG
#include <debug.h>

#define SCHAN_OID_P256 "1.2.840.10045.3.1.7"
#define SCHAN_OID_P384 "1.3.132.0.34"
#define SCHAN_OID_P521 "1.3.132.0.35"

typedef struct _SCHAN_CURVE_SLOT
{
    USHORT Group;
    PSYMCRYPT_ECURVE Curve;
} SCHAN_CURVE_SLOT;

static SCHAN_CURVE_SLOT SchanCurves[] =
{
    { TLS_GROUP_X25519, NULL },
    { TLS_GROUP_P256, NULL },
    { TLS_GROUP_P384, NULL },
    { TLS_GROUP_P521, NULL },
};

static INIT_ONCE SchanCurveOnce = INIT_ONCE_STATIC_INIT;

static
BOOL
CALLBACK
SchanCurveInit(
    _Inout_ PINIT_ONCE Once,
    _Inout_opt_ PVOID Parameter,
    _Out_opt_ PVOID *Context)
{
    ULONG i;
    PCSYMCRYPT_ECURVE_PARAMS Params;

    UNREFERENCED_PARAMETER(Once);
    UNREFERENCED_PARAMETER(Parameter);
    UNREFERENCED_PARAMETER(Context);

    for (i = 0; i < ARRAYSIZE(SchanCurves); i++)
    {
        switch (SchanCurves[i].Group)
        {
            case TLS_GROUP_X25519:
                Params = SymCryptEcurveParamsCurve25519;
                break;
            case TLS_GROUP_P256:
                Params = SymCryptEcurveParamsNistP256;
                break;
            case TLS_GROUP_P384:
                Params = SymCryptEcurveParamsNistP384;
                break;
            default:
                Params = SymCryptEcurveParamsNistP521;
                break;
        }
        SchanCurves[i].Curve = SymCryptEcurveAllocate(Params, 0);
    }
    return TRUE;
}

static
PSYMCRYPT_ECURVE
SchanCurve(
    _In_ USHORT Group)
{
    ULONG i;

    InitOnceExecuteOnce(&SchanCurveOnce, SchanCurveInit, NULL, NULL);

    for (i = 0; i < ARRAYSIZE(SchanCurves); i++)
    {
        if (SchanCurves[i].Group == Group)
            return SchanCurves[i].Curve;
    }
    return NULL;
}

BOOLEAN
SchanCryptoInit(VOID)
{
    InitOnceExecuteOnce(&SchanCurveOnce, SchanCurveInit, NULL, NULL);
    return TRUE;
}

VOID
SchanCryptoTerm(VOID)
{
    ULONG i;

    for (i = 0; i < ARRAYSIZE(SchanCurves); i++)
    {
        if (SchanCurves[i].Curve)
            SymCryptEcurveFree(SchanCurves[i].Curve);
        SchanCurves[i].Curve = NULL;
    }
    SchanSslTerm();
}

BOOLEAN
SchanGroupSupported(
    _In_ USHORT Group)
{
    return SchanCurve(Group) != NULL;
}

static
USHORT
SchanGroupFromOid(
    _In_ PCSTR Oid)
{
    if (!strcmp(Oid, SCHAN_OID_P256))
        return TLS_GROUP_P256;
    if (!strcmp(Oid, SCHAN_OID_P384))
        return TLS_GROUP_P384;
    if (!strcmp(Oid, SCHAN_OID_P521))
        return TLS_GROUP_P521;
    return 0;
}

static
SECURITY_STATUS
SchanImportRsaPublic(
    _In_ PCERT_PUBLIC_KEY_INFO Info,
    _Out_ PSCHAN_PUBKEY Key)
{
    BLOBHEADER *Blob = NULL;
    RSAPUBKEY *Rsa;
    DWORD Size = 0;
    SYMCRYPT_RSA_PARAMS Params;
    UINT64 Exponent;
    SECURITY_STATUS Status = SEC_E_OK;

    if (!CryptDecodeObjectEx(X509_ASN_ENCODING, RSA_CSP_PUBLICKEYBLOB,
                             Info->PublicKey.pbData, Info->PublicKey.cbData,
                             CRYPT_DECODE_ALLOC_FLAG, NULL, &Blob, &Size))
    {
        return SEC_E_CERT_UNKNOWN;
    }

    Rsa = (RSAPUBKEY *)(Blob + 1);
    if (Size < sizeof(*Blob) + sizeof(*Rsa) + Rsa->bitlen / 8)
    {
        LocalFree(Blob);
        return SEC_E_CERT_UNKNOWN;
    }

    Params.version = 1;
    Params.nBitsOfModulus = Rsa->bitlen;
    Params.nPrimes = 0;
    Params.nPubExp = 1;
    Exponent = Rsa->pubexp;

    Key->Rsa = SymCryptRsakeyAllocate(&Params, 0);
    if (!Key->Rsa)
    {
        Status = SEC_E_INSUFFICIENT_MEMORY;
    }
    else if (SymCryptRsakeySetValue((PCBYTE)(Rsa + 1), Rsa->bitlen / 8, &Exponent, 1,
                                    NULL, NULL, 0, SYMCRYPT_NUMBER_FORMAT_LSB_FIRST,
                                    SYMCRYPT_FLAG_KEY_NO_FIPS | SYMCRYPT_FLAG_RSAKEY_SIGN |
                                    SYMCRYPT_FLAG_RSAKEY_ENCRYPT,
                                    Key->Rsa) != SYMCRYPT_NO_ERROR)
    {
        SymCryptRsakeyFree(Key->Rsa);
        Key->Rsa = NULL;
        Status = SEC_E_CERT_UNKNOWN;
    }
    else
    {
        Key->Type = SchanKeyRsa;
        Key->Bits = Rsa->bitlen;
    }

    LocalFree(Blob);
    return Status;
}

static
SECURITY_STATUS
SchanImportEcPublic(
    _In_ PCERT_PUBLIC_KEY_INFO Info,
    _Out_ PSCHAN_PUBKEY Key)
{
    LPSTR *Oid = NULL;
    DWORD Size = 0;
    USHORT Group;
    PSYMCRYPT_ECURVE Curve;
    SIZE_T Field;

    if (!CryptDecodeObjectEx(X509_ASN_ENCODING, X509_OBJECT_IDENTIFIER,
                             Info->Algorithm.Parameters.pbData, Info->Algorithm.Parameters.cbData,
                             CRYPT_DECODE_ALLOC_FLAG, NULL, &Oid, &Size))
    {
        return SEC_E_CERT_UNKNOWN;
    }
    Group = SchanGroupFromOid(*Oid);
    LocalFree(Oid);

    Curve = SchanCurve(Group);
    if (!Curve)
        return SEC_E_UNSUPPORTED_FUNCTION;

    Field = SymCryptEcurveSizeofFieldElement(Curve);
    if (Info->PublicKey.cbData != 1 + 2 * Field || Info->PublicKey.pbData[0] != 0x04)
        return SEC_E_CERT_UNKNOWN;

    Key->Ec = SymCryptEckeyAllocate(Curve);
    if (!Key->Ec)
        return SEC_E_INSUFFICIENT_MEMORY;

    if (SymCryptEckeySetValue(NULL, 0, Info->PublicKey.pbData + 1, 2 * Field,
                              SYMCRYPT_NUMBER_FORMAT_MSB_FIRST, SYMCRYPT_ECPOINT_FORMAT_XY,
                              SYMCRYPT_FLAG_ECKEY_ECDSA, Key->Ec) != SYMCRYPT_NO_ERROR)
    {
        SymCryptEckeyFree(Key->Ec);
        Key->Ec = NULL;
        return SEC_E_CERT_UNKNOWN;
    }

    Key->Type = SchanKeyEcdsa;
    Key->Group = Group;
    Key->Bits = SchanGroupBits(Group);
    return SEC_E_OK;
}

SECURITY_STATUS
SchanPubKeyFromCert(
    _In_ PCCERT_CONTEXT Cert,
    _Out_ PSCHAN_PUBKEY Key)
{
    PCERT_PUBLIC_KEY_INFO Info = &Cert->pCertInfo->SubjectPublicKeyInfo;

    ZeroMemory(Key, sizeof(*Key));

    if (!strcmp(Info->Algorithm.pszObjId, szOID_RSA_RSA))
        return SchanImportRsaPublic(Info, Key);
    if (!strcmp(Info->Algorithm.pszObjId, szOID_ECC_PUBLIC_KEY))
        return SchanImportEcPublic(Info, Key);
    return SEC_E_UNSUPPORTED_FUNCTION;
}

VOID
SchanPubKeyFree(
    _Inout_ PSCHAN_PUBKEY Key)
{
    if (Key->Rsa)
        SymCryptRsakeyFree(Key->Rsa);
    if (Key->Ec)
        SymCryptEckeyFree(Key->Ec);
    ZeroMemory(Key, sizeof(*Key));
}

static
VOID
SchanHashOids(
    _In_ SCHAN_HASH Hash,
    _Out_ PCSYMCRYPT_OID *Oids,
    _Out_ PSIZE_T Count)
{
    switch (Hash)
    {
        case SchanHashSha1:
            *Oids = SymCryptSha1OidList;
            *Count = SYMCRYPT_SHA1_OID_COUNT;
            break;
        case SchanHashSha384:
            *Oids = SymCryptSha384OidList;
            *Count = SYMCRYPT_SHA384_OID_COUNT;
            break;
        case SchanHashSha512:
            *Oids = SymCryptSha512OidList;
            *Count = SYMCRYPT_SHA512_OID_COUNT;
            break;
        default:
            *Oids = SymCryptSha256OidList;
            *Count = SYMCRYPT_SHA256_OID_COUNT;
            break;
    }
}

/* DER SEQUENCE { INTEGER r, INTEGER s } to fixed width r || s */
static
BOOLEAN
SchanEcdsaDerToRaw(
    _In_reads_bytes_(Size) PCBYTE Der,
    _In_ SIZE_T Size,
    _In_ SIZE_T Half,
    _Out_writes_bytes_(Half * 2) PBYTE Raw)
{
    SCHAN_READER Reader, Seq;
    ULONG Tag, Length, Part;
    PCBYTE Value;

    ZeroMemory(Raw, Half * 2);
    SchanReaderInit(&Reader, Der, Size);

    if (!SchanRead8(&Reader, &Tag) || Tag != 0x30 || !SchanRead8(&Reader, &Length))
        return FALSE;
    if (Length & 0x80)
    {
        if (Length != 0x81 || !SchanRead8(&Reader, &Length))
            return FALSE;
    }
    if (!SchanReadBytes(&Reader, Length, &Value))
        return FALSE;
    SchanReaderInit(&Seq, Value, Length);

    for (Part = 0; Part < 2; Part++)
    {
        if (!SchanRead8(&Seq, &Tag) || Tag != 0x02 || !SchanRead8(&Seq, &Length))
            return FALSE;
        if (!SchanReadBytes(&Seq, Length, &Value))
            return FALSE;
        while (Length > 0 && Value[0] == 0)
        {
            Value++;
            Length -= 1;
        }
        if (Length > Half)
            return FALSE;
        CopyMemory(Raw + Part * Half + (Half - Length), Value, Length);
    }
    return TRUE;
}

static
VOID
SchanPutDerInteger(
    _Inout_ PSCHAN_BUF Out,
    _In_reads_bytes_(Size) PCBYTE Value,
    _In_ SIZE_T Size)
{
    while (Size > 1 && Value[0] == 0)
    {
        Value++;
        Size -= 1;
    }
    SchanBufPut8(Out, 0x02);
    if (Value[0] & 0x80)
    {
        SchanBufPut8(Out, (ULONG)Size + 1);
        SchanBufPut8(Out, 0);
    }
    else
    {
        SchanBufPut8(Out, (ULONG)Size);
    }
    SchanBufAppend(Out, Value, Size);
}

static
BOOLEAN
SchanEcdsaRawToDer(
    _In_reads_bytes_(Size) PCBYTE Raw,
    _In_ SIZE_T Size,
    _Inout_ PSCHAN_BUF Out)
{
    SCHAN_BUF Inner = { 0 };
    SIZE_T Half = Size / 2;
    BOOLEAN Ok;

    SchanPutDerInteger(&Inner, Raw, Half);
    SchanPutDerInteger(&Inner, Raw + Half, Half);

    Ok = SchanBufPut8(Out, 0x30);
    if (Inner.Length >= 0x80)
        Ok = Ok && SchanBufPut8(Out, 0x81);
    Ok = Ok && SchanBufPut8(Out, (ULONG)Inner.Length);
    Ok = Ok && SchanBufAppend(Out, Inner.Data, Inner.Length);
    SchanBufFree(&Inner);
    return Ok;
}

SECURITY_STATUS
SchanPubKeyVerify(
    _In_ PSCHAN_PUBKEY Key,
    _In_ USHORT Scheme,
    _In_reads_bytes_(DataSize) PCBYTE Data,
    _In_ SIZE_T DataSize,
    _In_reads_bytes_(SigSize) PCBYTE Sig,
    _In_ SIZE_T SigSize)
{
    BYTE Digest[SCHAN_MAX_HASH];
    BYTE Raw[2 * 66];
    SCHAN_HASH Hash = SchanSchemeHash(Scheme);
    ULONG HashSize = SchanHashSize(Hash);
    PCSYMCRYPT_OID Oids;
    SIZE_T OidCount, Half;
    SYMCRYPT_ERROR Error = SYMCRYPT_SIGNATURE_VERIFICATION_FAILURE;

    if (Hash == SchanHashNone || SchanSchemeKeyType(Scheme) != Key->Type)
        return SEC_E_ILLEGAL_MESSAGE;

    SchanHashData(Hash, Data, DataSize, Digest);

    if (Key->Type == SchanKeyRsa)
    {
        if (SchanSchemeIsPss(Scheme))
        {
            Error = SymCryptRsaPssVerify(Key->Rsa, Digest, HashSize, Sig, SigSize,
                                         SYMCRYPT_NUMBER_FORMAT_MSB_FIRST,
                                         SchanHashAlgorithm(Hash), HashSize, 0);
        }
        else
        {
            SchanHashOids(Hash, &Oids, &OidCount);
            Error = SymCryptRsaPkcs1Verify(Key->Rsa, Digest, HashSize, Sig, SigSize,
                                           SYMCRYPT_NUMBER_FORMAT_MSB_FIRST, Oids, OidCount, 0);
        }
    }
    else if (Key->Type == SchanKeyEcdsa)
    {
        Half = SymCryptEcurveSizeofScalarMultiplier(SchanCurve(Key->Group));
        if (Half * 2 <= sizeof(Raw) && SchanEcdsaDerToRaw(Sig, SigSize, Half, Raw))
        {
            Error = SymCryptEcDsaVerify(Key->Ec, Digest, HashSize, Raw, Half * 2,
                                        SYMCRYPT_NUMBER_FORMAT_MSB_FIRST, 0);
        }
    }

    return Error == SYMCRYPT_NO_ERROR ? SEC_E_OK : SEC_E_MESSAGE_ALTERED;
}

/* SslSignHash flags for RSA input that starts with the hash algorithm name */
#define SCHAN_SIGN_PKCS1    0x00000001
#define SCHAN_SIGN_PSS      0x00000002

SECURITY_STATUS
SchanPrivKeyOpen(
    _In_ PCCERT_CONTEXT Cert,
    _Out_ PSCHAN_PRIVKEY Key)
{
    PCERT_PUBLIC_KEY_INFO Info = &Cert->pCertInfo->SubjectPublicKeyInfo;
    PCRYPT_KEY_PROV_INFO ProvInfo;
    DWORD Size = 0;
    SECURITY_STATUS Status;

    ZeroMemory(Key, sizeof(*Key));

    if (!strcmp(Info->Algorithm.pszObjId, szOID_RSA_RSA))
        Key->Type = SchanKeyRsa;
    else if (!strcmp(Info->Algorithm.pszObjId, szOID_ECC_PUBLIC_KEY))
        Key->Type = SchanKeyEcdsa;
    else
        return SEC_E_UNSUPPORTED_FUNCTION;

    Key->Bits = CertGetPublicKeyLength(X509_ASN_ENCODING, Info);

    Status = SchanSslOpenPrivateKey(Cert, &Key->Handle);
    if (Status != SEC_E_OK)
    {
        DPRINT1("No private key for the credential certificate\n");
        return SEC_E_NO_CREDENTIALS;
    }

    Key->CanDecrypt = (Key->Type == SchanKeyRsa);
    Key->CanPss = (Key->Type == SchanKeyRsa);
    if (Key->Type == SchanKeyRsa && CertGetCertificateContextProperty(Cert, CERT_KEY_PROV_INFO_PROP_ID, NULL, &Size))
    {
        ProvInfo = SchanAlloc(Size);
        if (ProvInfo && CertGetCertificateContextProperty(Cert, CERT_KEY_PROV_INFO_PROP_ID, ProvInfo, &Size))
        {
            /* A legacy signature-only container cannot unwrap an RSA key exchange */
            Key->CanDecrypt = (ProvInfo->dwKeySpec != AT_SIGNATURE);

            /* CryptoAPI providers sign PKCS #1 only, so their keys stay off RSA-PSS and TLS 1.3 */
            Key->CanPss = (ProvInfo->dwProvType == 0);
        }
        SchanFree(ProvInfo);
    }
    return SEC_E_OK;
}

VOID
SchanPrivKeyClose(
    _Inout_ PSCHAN_PRIVKEY Key)
{
    SchanSslFreeKey(&Key->Handle);
    ZeroMemory(Key, sizeof(*Key));
}

BOOLEAN
SchanPrivKeyCanSign(
    _In_ PSCHAN_PRIVKEY Key,
    _In_ USHORT Scheme)
{
    SCHAN_HASH Hash = SchanSchemeHash(Scheme);

    if (Key->Type == SchanKeyNone || !Key->Handle || Hash == SchanHashNone)
        return FALSE;
    if (Key->Type == SchanKeyRsa && SchanSchemeIsPss(Scheme) && !Key->CanPss)
        return FALSE;
    return SchanSchemeKeyType(Scheme) == Key->Type;
}

BOOLEAN
SchanPrivKeyCanDecrypt(
    _In_ PSCHAN_PRIVKEY Key)
{
    return Key->Handle && Key->CanDecrypt;
}

static
PCWSTR
SchanCngHashName(
    _In_ SCHAN_HASH Hash)
{
    switch (Hash)
    {
        case SchanHashSha1:
            return BCRYPT_SHA1_ALGORITHM;
        case SchanHashSha384:
            return BCRYPT_SHA384_ALGORITHM;
        case SchanHashSha512:
            return BCRYPT_SHA512_ALGORITHM;
        default:
            return BCRYPT_SHA256_ALGORITHM;
    }
}

SECURITY_STATUS
SchanPrivKeySign(
    _In_ PSCHAN_PRIVKEY Key,
    _In_ USHORT Scheme,
    _In_reads_bytes_(DataSize) PCBYTE Data,
    _In_ SIZE_T DataSize,
    _Inout_ PSCHAN_BUF Out)
{
    SCHAN_HASH Hash = SchanSchemeHash(Scheme);
    ULONG HashSize = SchanHashSize(Hash);
    BYTE Input[2 * 16 + SCHAN_MAX_HASH];
    BYTE Sig[1024];
    ULONG InputSize = 0, SigSize = 0, Flags = 0;
    SIZE_T NameSize;
    PCWSTR Name;
    SECURITY_STATUS Status;

    if (!SchanPrivKeyCanSign(Key, Scheme))
        return SEC_E_ALGORITHM_MISMATCH;

    /* RSA input is the zero terminated hash name followed by the digest */
    if (Key->Type == SchanKeyRsa)
    {
        Name = SchanCngHashName(Hash);
        NameSize = (wcslen(Name) + 1) * sizeof(WCHAR);
        CopyMemory(Input, Name, NameSize);
        InputSize = (ULONG)NameSize;
        Flags = SchanSchemeIsPss(Scheme) ? SCHAN_SIGN_PSS : SCHAN_SIGN_PKCS1;
    }

    SchanHashData(Hash, Data, DataSize, Input + InputSize);
    InputSize += HashSize;

    Status = SchanSslSign(Key->Handle, Input, InputSize, Sig, sizeof(Sig), &SigSize, Flags);
    if (Status != SEC_E_OK)
        return Status;

    if (Key->Type == SchanKeyEcdsa)
        return SchanEcdsaRawToDer(Sig, SigSize, Out) ? SEC_E_OK : SEC_E_INSUFFICIENT_MEMORY;
    return SchanBufAppend(Out, Sig, SigSize) ? SEC_E_OK : SEC_E_INSUFFICIENT_MEMORY;
}
