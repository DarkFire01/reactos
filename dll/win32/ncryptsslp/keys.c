/*
 * PROJECT:     ReactOS SSL Protocol Provider
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Ephemeral, public and certificate private keys
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "ncryptsslp.h"

#ifndef CRYPT_ACQUIRE_ALLOW_NCRYPT_KEY_FLAG
#define CRYPT_ACQUIRE_ALLOW_NCRYPT_KEY_FLAG 0x00010000
#endif

#ifndef CERT_NCRYPT_KEY_SPEC
#define CERT_NCRYPT_KEY_SPEC 0xFFFFFFFF
#endif

#define NSP_GROUP_P256      23
#define NSP_GROUP_P384      24
#define NSP_GROUP_P521      25
#define NSP_GROUP_X25519    29

#define NSP_ALG_RSA         1
#define NSP_ALG_DSA         2
#define NSP_ALG_ECDSA       3

#define NSP_OPAQUE_MAGIC    0x4F50534E

/* Sign and verify flags: the hash value starts with the hash algorithm name */
#define NSP_SIGN_PKCS1      0x1
#define NSP_SIGN_PSS        0x2

typedef struct _NSP_OPAQUE
{
    ULONG Magic;
    ULONG Kind;
    ULONG Protocol;
    ULONG Suite;
    ULONG Stage;
    ULONG SecretSize;
} NSP_OPAQUE, *PNSP_OPAQUE;

static struct
{
    USHORT Group;
    PSYMCRYPT_ECURVE Curve;
} NspCurves[] =
{
    { NSP_GROUP_X25519, NULL },
    { NSP_GROUP_P256, NULL },
    { NSP_GROUP_P384, NULL },
    { NSP_GROUP_P521, NULL },
};

static INIT_ONCE NspCurveOnce = INIT_ONCE_STATIC_INIT;

static
BOOL
CALLBACK
NspCurveInit(
    _Inout_ PINIT_ONCE Once,
    _Inout_opt_ PVOID Parameter,
    _Out_opt_ PVOID *Context)
{
    PCSYMCRYPT_ECURVE_PARAMS Params;
    ULONG i;

    UNREFERENCED_PARAMETER(Once);
    UNREFERENCED_PARAMETER(Parameter);
    UNREFERENCED_PARAMETER(Context);

    for (i = 0; i < ARRAYSIZE(NspCurves); i++)
    {
        switch (NspCurves[i].Group)
        {
            case NSP_GROUP_X25519:
                Params = SymCryptEcurveParamsCurve25519;
                break;
            case NSP_GROUP_P256:
                Params = SymCryptEcurveParamsNistP256;
                break;
            case NSP_GROUP_P384:
                Params = SymCryptEcurveParamsNistP384;
                break;
            default:
                Params = SymCryptEcurveParamsNistP521;
                break;
        }
        NspCurves[i].Curve = SymCryptEcurveAllocate(Params, 0);
    }
    return TRUE;
}

PSYMCRYPT_ECURVE
NspCurve(
    _In_ USHORT Group)
{
    ULONG i;

    InitOnceExecuteOnce(&NspCurveOnce, NspCurveInit, NULL, NULL);
    for (i = 0; i < ARRAYSIZE(NspCurves); i++)
    {
        if (NspCurves[i].Group == Group)
            return NspCurves[i].Curve;
    }
    return NULL;
}

VOID
NspCurvesFree(VOID)
{
    ULONG i;

    for (i = 0; i < ARRAYSIZE(NspCurves); i++)
    {
        if (NspCurves[i].Curve)
            SymCryptEcurveFree(NspCurves[i].Curve);
        NspCurves[i].Curve = NULL;
    }
}

static
ULONG
NspEccMagic(
    _In_ USHORT Group)
{
    switch (Group)
    {
        case NSP_GROUP_P256:
            return BCRYPT_ECDH_PUBLIC_P256_MAGIC;
        case NSP_GROUP_P384:
            return BCRYPT_ECDH_PUBLIC_P384_MAGIC;
        case NSP_GROUP_P521:
            return BCRYPT_ECDH_PUBLIC_P521_MAGIC;
        default:
            return BCRYPT_ECDH_PUBLIC_GENERIC_MAGIC;
    }
}

static
USHORT
NspGroupFromMagic(
    _In_ ULONG Magic,
    _In_ ULONG KeySize)
{
    switch (Magic)
    {
        case BCRYPT_ECDH_PUBLIC_P256_MAGIC:
        case BCRYPT_ECDSA_PUBLIC_P256_MAGIC:
            return NSP_GROUP_P256;
        case BCRYPT_ECDH_PUBLIC_P384_MAGIC:
        case BCRYPT_ECDSA_PUBLIC_P384_MAGIC:
            return NSP_GROUP_P384;
        case BCRYPT_ECDH_PUBLIC_P521_MAGIC:
        case BCRYPT_ECDSA_PUBLIC_P521_MAGIC:
            return NSP_GROUP_P521;
        case BCRYPT_ECDH_PUBLIC_GENERIC_MAGIC:
            return KeySize == 32 ? NSP_GROUP_X25519 : 0;
        default:
            return 0;
    }
}

SECURITY_STATUS
WINAPI
NspCreateEphemeralKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Out_ NCRYPT_KEY_HANDLE *phEphemeralKey,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_ DWORD dwKeyType,
    _In_ DWORD dwKeyBitLen,
    _In_reads_bytes_opt_(cbParams) PBYTE pbParams,
    _In_ DWORD cbParams,
    _In_ DWORD dwFlags)
{
    PCNSP_SUITE Suite;
    PSYMCRYPT_ECURVE Curve;
    PNSP_KEY Key;

    UNREFERENCED_PARAMETER(dwKeyBitLen);
    UNREFERENCED_PARAMETER(pbParams);
    UNREFERENCED_PARAMETER(cbParams);

    if (!NspProvider(hSslProvider))
        return NTE_INVALID_HANDLE;
    if (!phEphemeralKey || (dwFlags & ~2))
        return NTE_INVALID_PARAMETER;

    Suite = NspFindSuite(dwProtocol, dwCipherSuite);
    if (!Suite)
        return NTE_NOT_SUPPORTED;

    /* Only elliptic curve exchanges are offered, which covers every TLS 1.3 group we know */
    if (Suite->Kx != NspKxEcdh && Suite->Kx != NspKxNone)
        return NTE_NOT_SUPPORTED;

    Curve = NspCurve((USHORT)dwKeyType);
    if (!Curve)
        return NTE_NOT_SUPPORTED;

    Key = NspNewKey(NspKeyEcc, dwProtocol, Suite);
    if (!Key)
        return NTE_NO_MEMORY;
    Key->Group = (USHORT)dwKeyType;
    Key->Ecc = SymCryptEckeyAllocate(Curve);
    if (!Key->Ecc || SymCryptEckeySetRandom(SYMCRYPT_FLAG_ECKEY_ECDH, Key->Ecc) != SYMCRYPT_NO_ERROR)
    {
        NspDeleteKey(Key);
        return NTE_FAIL;
    }

    *phEphemeralKey = (NCRYPT_KEY_HANDLE)Key;
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
NspExportEcc(
    _In_ PNSP_KEY Key,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult)
{
    PSYMCRYPT_ECURVE Curve = NspCurve(Key->Group);
    BCRYPT_ECCKEY_BLOB *Blob = (BCRYPT_ECCKEY_BLOB *)pbOutput;
    SIZE_T Field;
    ULONG Size;

    if (!Curve || !Key->Ecc)
        return NTE_BAD_KEY;

    Field = SymCryptEcurveSizeofFieldElement(Curve);
    Size = (ULONG)(sizeof(*Blob) + 2 * Field);
    *pcbResult = Size;
    if (!pbOutput)
        return ERROR_SUCCESS;
    if (cbOutput < Size)
        return NTE_BUFFER_TOO_SMALL;

    ZeroMemory(pbOutput, Size);
    Blob->dwMagic = NspEccMagic(Key->Group);
    Blob->cbKey = (ULONG)Field;

    /* X25519 keeps the wire byte order in X and leaves Y zero */
    if (Key->Group == NSP_GROUP_X25519)
    {
        if (SymCryptEckeyGetValue(Key->Ecc, NULL, 0, (PBYTE)(Blob + 1), Field,
                                  SYMCRYPT_NUMBER_FORMAT_LSB_FIRST, SYMCRYPT_ECPOINT_FORMAT_X, 0) != SYMCRYPT_NO_ERROR)
        {
            return NTE_FAIL;
        }
        return ERROR_SUCCESS;
    }

    if (SymCryptEckeyGetValue(Key->Ecc, NULL, 0, (PBYTE)(Blob + 1), 2 * Field,
                              SYMCRYPT_NUMBER_FORMAT_MSB_FIRST, SYMCRYPT_ECPOINT_FORMAT_XY, 0) != SYMCRYPT_NO_ERROR)
    {
        return NTE_FAIL;
    }
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
NspExportOpaque(
    _In_ PNSP_KEY Key,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult)
{
    PNSP_OPAQUE Blob = (PNSP_OPAQUE)pbOutput;
    ULONG Size;

    if (Key->Kind != NspKeyMaster && Key->Kind != NspKeySecret && Key->Kind != NspKeyPsk)
        return NTE_NOT_SUPPORTED;

    Size = sizeof(*Blob) + Key->SecretSize;
    *pcbResult = Size;
    if (!pbOutput)
        return ERROR_SUCCESS;
    if (cbOutput < Size)
        return NTE_BUFFER_TOO_SMALL;

    Blob->Magic = NSP_OPAQUE_MAGIC;
    Blob->Kind = Key->Kind;
    Blob->Protocol = Key->Protocol;
    Blob->Suite = Key->Suite ? Key->Suite->Id : 0;
    Blob->Stage = Key->Stage;
    Blob->SecretSize = Key->SecretSize;
    CopyMemory(Blob + 1, Key->Secret, Key->SecretSize);
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NspExportKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_ LPCWSTR pszBlobType,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    PNSP_KEY Key = NspKey(hKey);

    if (!NspProvider(hSslProvider) || !Key)
        return NTE_INVALID_HANDLE;
    if (!pszBlobType || !pcbResult)
        return NTE_INVALID_PARAMETER;
    if (dwFlags)
        return NTE_BAD_FLAGS;

    if (!wcscmp(pszBlobType, L"OpaqueKeyBlob"))
        return NspExportOpaque(Key, pbOutput, cbOutput, pcbResult);

    if (Key->Kind == NspKeyEcc && !wcscmp(pszBlobType, BCRYPT_ECCPUBLIC_BLOB))
        return NspExportEcc(Key, pbOutput, cbOutput, pcbResult);

    return NTE_NOT_SUPPORTED;
}

static
SECURITY_STATUS
NspImportEcc(
    _In_ PBYTE Blob,
    _In_ DWORD Size,
    _In_ BOOLEAN CurveInMagic,
    _Out_ PNSP_KEY *Result)
{
    BCRYPT_ECCKEY_BLOB *Header = (BCRYPT_ECCKEY_BLOB *)Blob;
    PSYMCRYPT_ECURVE Curve;
    USHORT Group;
    SIZE_T Field;
    PNSP_KEY Key;
    SYMCRYPT_ERROR Error;

    if (Size < sizeof(*Header))
        return NTE_BAD_DATA;

    Group = CurveInMagic ? (USHORT)Header->dwMagic : NspGroupFromMagic(Header->dwMagic, Header->cbKey);
    Curve = NspCurve(Group);
    if (!Curve)
        return NTE_NOT_SUPPORTED;

    Field = SymCryptEcurveSizeofFieldElement(Curve);
    if (Header->cbKey != Field || Size < sizeof(*Header) + (Group == NSP_GROUP_X25519 ? Field : 2 * Field))
        return NTE_BAD_DATA;

    Key = NspNewKey(NspKeyEcc, 0, NULL);
    if (!Key)
        return NTE_NO_MEMORY;
    Key->Group = Group;
    Key->Ecc = SymCryptEckeyAllocate(Curve);
    if (!Key->Ecc)
    {
        NspDeleteKey(Key);
        return NTE_NO_MEMORY;
    }

    if (Group == NSP_GROUP_X25519)
    {
        Error = SymCryptEckeySetValue(NULL, 0, (PCBYTE)(Header + 1), Field, SYMCRYPT_NUMBER_FORMAT_LSB_FIRST,
                                      SYMCRYPT_ECPOINT_FORMAT_X, SYMCRYPT_FLAG_ECKEY_ECDH, Key->Ecc);
    }
    else
    {
        Error = SymCryptEckeySetValue(NULL, 0, (PCBYTE)(Header + 1), 2 * Field, SYMCRYPT_NUMBER_FORMAT_MSB_FIRST,
                                      SYMCRYPT_ECPOINT_FORMAT_XY,
                                      SYMCRYPT_FLAG_ECKEY_ECDH | SYMCRYPT_FLAG_ECKEY_ECDSA, Key->Ecc);
    }
    if (Error != SYMCRYPT_NO_ERROR)
    {
        NspDeleteKey(Key);
        return NTE_BAD_DATA;
    }

    *Result = Key;
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
NspImportRsa(
    _In_ PBYTE Blob,
    _In_ DWORD Size,
    _Out_ PNSP_KEY *Result)
{
    BCRYPT_RSAKEY_BLOB *Header = (BCRYPT_RSAKEY_BLOB *)Blob;
    SYMCRYPT_RSA_PARAMS Params;
    UINT64 Exponent = 0;
    PCBYTE Data;
    PNSP_KEY Key;
    ULONG i;

    if (Size < sizeof(*Header) || Header->Magic != BCRYPT_RSAPUBLIC_MAGIC)
        return NTE_BAD_DATA;
    if (!Header->cbPublicExp || Header->cbPublicExp > 8 || !Header->cbModulus ||
        Size < sizeof(*Header) + Header->cbPublicExp + Header->cbModulus)
    {
        return NTE_BAD_DATA;
    }

    Data = (PCBYTE)(Header + 1);
    for (i = 0; i < Header->cbPublicExp; i++)
        Exponent = (Exponent << 8) | Data[i];

    Params.version = 1;
    Params.nBitsOfModulus = Header->BitLength;
    Params.nPrimes = 0;
    Params.nPubExp = 1;

    Key = NspNewKey(NspKeyRsaPublic, 0, NULL);
    if (!Key)
        return NTE_NO_MEMORY;
    Key->Rsa = SymCryptRsakeyAllocate(&Params, 0);
    if (!Key->Rsa ||
        SymCryptRsakeySetValue(Data + Header->cbPublicExp, Header->cbModulus, &Exponent, 1, NULL, NULL, 0,
                               SYMCRYPT_NUMBER_FORMAT_MSB_FIRST,
                               SYMCRYPT_FLAG_KEY_NO_FIPS | SYMCRYPT_FLAG_RSAKEY_ENCRYPT | SYMCRYPT_FLAG_RSAKEY_SIGN,
                               Key->Rsa) != SYMCRYPT_NO_ERROR)
    {
        NspDeleteKey(Key);
        return NTE_BAD_DATA;
    }

    *Result = Key;
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
NspImportOpaque(
    _In_ PBYTE Blob,
    _In_ DWORD Size,
    _Out_ PNSP_KEY *Result)
{
    PNSP_OPAQUE Header = (PNSP_OPAQUE)Blob;
    PCNSP_SUITE Suite = NULL;
    PNSP_KEY Key;

    if (Size < sizeof(*Header) || Header->Magic != NSP_OPAQUE_MAGIC ||
        Header->SecretSize > NSP_MAX_HASH || Size < sizeof(*Header) + Header->SecretSize)
    {
        return NTE_BAD_DATA;
    }
    if (Header->Kind != NspKeyMaster && Header->Kind != NspKeySecret && Header->Kind != NspKeyPsk)
        return NTE_BAD_DATA;
    if (Header->Suite)
    {
        Suite = NspFindSuite(Header->Protocol, Header->Suite);
        if (!Suite)
            return NTE_BAD_DATA;
    }

    Key = NspNewKey((NSP_KEY_KIND)Header->Kind, Header->Protocol, Suite);
    if (!Key)
        return NTE_NO_MEMORY;
    Key->Stage = (NSP_STAGE)Header->Stage;
    Key->SecretSize = Header->SecretSize;
    CopyMemory(Key->Secret, Header + 1, Header->SecretSize);
    *Result = Key;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NspImportKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Out_ NCRYPT_KEY_HANDLE *phKey,
    _In_ LPCWSTR pszBlobType,
    _In_reads_bytes_(cbKeyBlob) PBYTE pbKeyBlob,
    _In_ DWORD cbKeyBlob,
    _In_ DWORD dwFlags)
{
    PNSP_KEY Key = NULL;
    SECURITY_STATUS Status;

    if (!NspProvider(hSslProvider))
        return NTE_INVALID_HANDLE;
    if (!phKey || !pbKeyBlob || !pszBlobType)
        return NTE_INVALID_PARAMETER;
    if (dwFlags)
        return NTE_BAD_FLAGS;

    if (!wcscmp(pszBlobType, L"OpaqueKeyBlob"))
    {
        Status = NspImportOpaque(pbKeyBlob, cbKeyBlob, &Key);
    }
    else if (!wcscmp(pszBlobType, L"TLS13PRESHAREDKEY"))
    {
        if (cbKeyBlob > NSP_MAX_HASH)
            return NTE_BAD_DATA;
        Key = NspNewKey(NspKeyPsk, NSP_TLS1_3, NULL);
        if (!Key)
            return NTE_NO_MEMORY;
        Key->SecretSize = cbKeyBlob;
        CopyMemory(Key->Secret, pbKeyBlob, cbKeyBlob);
        Status = ERROR_SUCCESS;
    }
    else if (!wcscmp(pszBlobType, BCRYPT_ECCPUBLIC_BLOB))
    {
        Status = NspImportEcc(pbKeyBlob, cbKeyBlob, FALSE, &Key);
    }
    else if (!wcscmp(pszBlobType, SSL_ECCPUBLIC_BLOB))
    {
        Status = NspImportEcc(pbKeyBlob, cbKeyBlob, TRUE, &Key);
    }
    else if (!wcscmp(pszBlobType, BCRYPT_RSAPUBLIC_BLOB))
    {
        Status = NspImportRsa(pbKeyBlob, cbKeyBlob, &Key);
    }
    else
    {
        Status = NTE_NOT_SUPPORTED;
    }

    if (Status == ERROR_SUCCESS)
        *phKey = (NCRYPT_KEY_HANDLE)Key;
    return Status;
}

SECURITY_STATUS
NspAgree(
    _In_ PNSP_KEY Private,
    _In_ PNSP_KEY Public,
    _Out_writes_bytes_(132) PBYTE Secret,
    _Out_ PULONG SecretSize)
{
    PSYMCRYPT_ECURVE Curve = NspCurve(Private->Group);
    SIZE_T Field;

    *SecretSize = 0;
    if (!Curve || Private->Kind != NspKeyEcc || Public->Kind != NspKeyEcc || Private->Group != Public->Group)
        return NTE_INVALID_PARAMETER;

    Field = SymCryptEcurveSizeofFieldElement(Curve);
    if (SymCryptEcDhSecretAgreement(Private->Ecc, Public->Ecc,
                                    Private->Group == NSP_GROUP_X25519 ? SYMCRYPT_NUMBER_FORMAT_LSB_FIRST :
                                                                         SYMCRYPT_NUMBER_FORMAT_MSB_FIRST,
                                    0, Secret, Field) != SYMCRYPT_NO_ERROR)
    {
        return NTE_BAD_DATA;
    }
    *SecretSize = (ULONG)Field;
    return ERROR_SUCCESS;
}

static
VOID
NspReverse(
    _Inout_updates_bytes_(Size) PBYTE Data,
    _In_ SIZE_T Size)
{
    SIZE_T i;
    BYTE Swap;

    for (i = 0; i < Size / 2; i++)
    {
        Swap = Data[i];
        Data[i] = Data[Size - 1 - i];
        Data[Size - 1 - i] = Swap;
    }
}

/* CryptoAPI cannot do RSA-PSS, so an exportable key is mirrored into SymCrypt */
static
PSYMCRYPT_RSAKEY
NspMirrorCapiKey(
    _In_ HCRYPTPROV Prov,
    _In_ DWORD KeySpec)
{
    HCRYPTKEY Handle;
    DWORD Permissions = 0, Size = sizeof(Permissions), BlobSize = 0, Half;
    PBYTE Blob = NULL;
    RSAPUBKEY *Rsa;
    SYMCRYPT_RSA_PARAMS Params;
    PSYMCRYPT_RSAKEY Soft = NULL;
    PCBYTE Primes[2];
    SIZE_T PrimeSizes[2];
    UINT64 Exponent;

    if (!CryptGetUserKey(Prov, KeySpec, &Handle))
        return NULL;

    if (CryptGetKeyParam(Handle, KP_PERMISSIONS, (PBYTE)&Permissions, &Size, 0) &&
        (Permissions & CRYPT_EXPORT) &&
        CryptExportKey(Handle, 0, PRIVATEKEYBLOB, 0, NULL, &BlobSize))
    {
        Blob = NspAlloc(BlobSize);
        if (Blob && !CryptExportKey(Handle, 0, PRIVATEKEYBLOB, 0, Blob, &BlobSize))
        {
            NspFree(Blob);
            Blob = NULL;
        }
    }
    CryptDestroyKey(Handle);
    if (!Blob)
        return NULL;

    Rsa = (RSAPUBKEY *)(Blob + sizeof(BLOBHEADER));
    Half = Rsa->bitlen / 16;
    if (BlobSize >= sizeof(BLOBHEADER) + sizeof(*Rsa) + 4 * Half)
    {
        Params.version = 1;
        Params.nBitsOfModulus = Rsa->bitlen;
        Params.nPrimes = 2;
        Params.nPubExp = 1;
        Exponent = Rsa->pubexp;
        Primes[0] = (PCBYTE)(Rsa + 1) + 2 * Half;
        Primes[1] = Primes[0] + Half;
        PrimeSizes[0] = Half;
        PrimeSizes[1] = Half;

        Soft = SymCryptRsakeyAllocate(&Params, 0);
        if (Soft && SymCryptRsakeySetValue((PCBYTE)(Rsa + 1), 2 * Half, &Exponent, 1, Primes, PrimeSizes, 2,
                                           SYMCRYPT_NUMBER_FORMAT_LSB_FIRST,
                                           SYMCRYPT_FLAG_KEY_NO_FIPS | SYMCRYPT_FLAG_RSAKEY_SIGN,
                                           Soft) != SYMCRYPT_NO_ERROR)
        {
            SymCryptRsakeyFree(Soft);
            Soft = NULL;
        }
    }

    NspFreeSecure(Blob, BlobSize);
    return Soft;
}

/* Legacy RSA_FULL containers cannot hash SHA-2, so open the same container through the AES CSP */
static
HCRYPTPROV
NspCapiHashProvider(
    _In_ HCRYPTPROV Prov)
{
    CHAR Container[MAX_PATH];
    DWORD Size = sizeof(Container), Type = 0, TypeSize = sizeof(Type);
    DWORD Keyset = 0, KeysetSize = sizeof(Keyset);
    HCRYPTPROV Aes = 0;

    if (CryptGetProvParam(Prov, PP_PROVTYPE, (PBYTE)&Type, &TypeSize, 0) && Type == PROV_RSA_AES)
    {
        if (!CryptContextAddRef(Prov, NULL, 0))
            return 0;
        return Prov;
    }

    if (!CryptGetProvParam(Prov, PP_CONTAINER, (PBYTE)Container, &Size, 0))
        return 0;
    if (!CryptGetProvParam(Prov, PP_KEYSET_TYPE, (PBYTE)&Keyset, &KeysetSize, 0))
        Keyset = 0;

    if (!CryptAcquireContextA(&Aes, Container, MS_ENH_RSA_AES_PROV_A, PROV_RSA_AES,
                              (Keyset & CRYPT_MACHINE_KEYSET) | CRYPT_SILENT))
    {
        return 0;
    }
    return Aes;
}

SECURITY_STATUS
WINAPI
NspOpenPrivateKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Out_ NCRYPT_KEY_HANDLE *phPrivateKey,
    _In_ PCCERT_CONTEXT pCertContext,
    _In_ DWORD dwFlags)
{
    PCERT_PUBLIC_KEY_INFO Info;
    HCRYPTPROV_OR_NCRYPT_KEY_HANDLE Handle = 0;
    DWORD KeySpec = 0;
    BOOL CallerFree = FALSE;
    ULONG Algorithm;
    PNSP_KEY Key;

    if (!NspProvider(hSslProvider))
        return NTE_INVALID_HANDLE;
    if (dwFlags & ~NCRYPT_SILENT_FLAG)
        return NTE_BAD_FLAGS;
    if (!phPrivateKey || !pCertContext)
        return NTE_INVALID_PARAMETER;

    Info = &pCertContext->pCertInfo->SubjectPublicKeyInfo;
    if (!strcmp(Info->Algorithm.pszObjId, szOID_RSA_RSA))
        Algorithm = NSP_ALG_RSA;
    else if (!strcmp(Info->Algorithm.pszObjId, szOID_ECC_PUBLIC_KEY))
        Algorithm = NSP_ALG_ECDSA;
    else if (!strcmp(Info->Algorithm.pszObjId, szOID_X957_DSA))
        Algorithm = NSP_ALG_DSA;
    else
        return NTE_NOT_SUPPORTED;

    if (!CryptAcquireCertificatePrivateKey(pCertContext,
                                           CRYPT_ACQUIRE_CACHE_FLAG | CRYPT_ACQUIRE_SILENT_FLAG |
                                           CRYPT_ACQUIRE_ALLOW_NCRYPT_KEY_FLAG,
                                           NULL, &Handle, &KeySpec, &CallerFree))
    {
        return NTE_NO_KEY;
    }

    Key = NspNewKey(NspKeyPrivate, 0, NULL);
    if (!Key)
    {
        if (CallerFree)
        {
            if (KeySpec == CERT_NCRYPT_KEY_SPEC)
                NCryptFreeObject((NCRYPT_KEY_HANDLE)Handle);
            else
                CryptReleaseContext((HCRYPTPROV)Handle, 0);
        }
        return NTE_NO_MEMORY;
    }

    Key->Private.Algorithm = Algorithm;
    Key->Private.FreeProv = CallerFree ? TRUE : FALSE;
    Key->Private.KeySpec = KeySpec;

    if (KeySpec == CERT_NCRYPT_KEY_SPEC)
    {
        Key->Private.Type = NspPrivateNcrypt;
        Key->Private.Ncrypt = (NCRYPT_KEY_HANDLE)Handle;
    }
    else
    {
        Key->Private.Type = NspPrivateCapi;
        Key->Private.Prov = (HCRYPTPROV)Handle;
        if (Algorithm == NSP_ALG_RSA)
        {
            Key->Private.HashProv = NspCapiHashProvider(Key->Private.Prov);
            Key->Private.Soft = NspMirrorCapiKey(Key->Private.Prov, KeySpec);
        }
    }

    *phPrivateKey = (NCRYPT_KEY_HANDLE)Key;
    return ERROR_SUCCESS;
}

VOID
NspPrivateClose(
    _Inout_ PNSP_PRIVATE Private)
{
    if (Private->Soft)
        SymCryptRsakeyFree(Private->Soft);
    if (Private->HashProv)
        CryptReleaseContext(Private->HashProv, 0);
    if (Private->FreeProv)
    {
        if (Private->Type == NspPrivateNcrypt)
            NCryptFreeObject(Private->Ncrypt);
        else if (Private->Prov)
            CryptReleaseContext(Private->Prov, 0);
    }
    ZeroMemory(Private, sizeof(*Private));
}

/* Splits "SHA256\0<digest>" into the algorithm name and the digest */
static
BOOLEAN
NspSplitNamedHash(
    _In_reads_bytes_(Size) PBYTE Input,
    _In_ DWORD Size,
    _Out_ PCWSTR *Name,
    _Out_ PBYTE *Digest,
    _Out_ PDWORD DigestSize)
{
    DWORD Offset;

    for (Offset = 0; Offset + 1 < Size && Offset < 128; Offset += 2)
    {
        if (!Input[Offset] && !Input[Offset + 1])
        {
            *Name = (PCWSTR)Input;
            *Digest = Input + Offset + 2;
            *DigestSize = Size - Offset - 2;
            return Offset != 0;
        }
    }
    return FALSE;
}

static
ALG_ID
NspCapiHashAlg(
    _In_ NSP_HASH_ID Hash)
{
    switch (Hash)
    {
        case NspHashMd5:
            return CALG_MD5;
        case NspHashSha1:
            return CALG_SHA1;
        case NspHashSha256:
            return CALG_SHA_256;
        case NspHashSha384:
            return CALG_SHA_384;
        case NspHashSha512:
            return CALG_SHA_512;
        default:
            return CALG_SSL3_SHAMD5;
    }
}

static
SECURITY_STATUS
NspCapiSign(
    _In_ PNSP_PRIVATE Private,
    _In_ NSP_HASH_ID Hash,
    _In_reads_bytes_(DigestSize) PBYTE Digest,
    _In_ DWORD DigestSize,
    _Out_writes_bytes_to_opt_(cbSignature, *pcbResult) PBYTE pbSignature,
    _In_ DWORD cbSignature,
    _Out_ DWORD *pcbResult)
{
    HCRYPTPROV Prov = Private->HashProv ? Private->HashProv : Private->Prov;
    HCRYPTHASH Object;
    BYTE Sig[1024];
    DWORD SigSize = sizeof(Sig);
    BOOL Ok;

    if (Private->Algorithm != NSP_ALG_RSA)
        return NTE_NOT_SUPPORTED;
    if (Hash != NspHashMd5Sha1 && Hash != NspHashSha1 && Hash != NspHashMd5 && !Private->HashProv)
        return NTE_NOT_SUPPORTED;
    if (DigestSize != NspHashSize(Hash))
        return NTE_BAD_DATA;

    if (!CryptCreateHash(Prov, NspCapiHashAlg(Hash), 0, 0, &Object))
        return NTE_BAD_ALGID;
    Ok = CryptSetHashParam(Object, HP_HASHVAL, Digest, 0);
    if (Ok)
        Ok = CryptSignHashW(Object, Private->KeySpec, NULL, 0, Sig, &SigSize);
    CryptDestroyHash(Object);
    if (!Ok)
        return NTE_FAIL;

    *pcbResult = SigSize;
    if (!pbSignature)
        return ERROR_SUCCESS;
    if (cbSignature < SigSize)
        return NTE_BUFFER_TOO_SMALL;
    NspReverse(Sig, SigSize);
    CopyMemory(pbSignature, Sig, SigSize);
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
NspSoftPssSign(
    _In_ PNSP_PRIVATE Private,
    _In_ NSP_HASH_ID Hash,
    _In_reads_bytes_(DigestSize) PBYTE Digest,
    _In_ DWORD DigestSize,
    _In_ DWORD Salt,
    _Out_writes_bytes_to_opt_(cbSignature, *pcbResult) PBYTE pbSignature,
    _In_ DWORD cbSignature,
    _Out_ DWORD *pcbResult)
{
    SIZE_T SigSize;

    if (!Private->Soft)
        return NTE_NOT_SUPPORTED;

    SigSize = SymCryptRsakeySizeofModulus(Private->Soft);
    *pcbResult = (DWORD)SigSize;
    if (!pbSignature)
        return ERROR_SUCCESS;
    if (cbSignature < SigSize)
        return NTE_BUFFER_TOO_SMALL;

    if (SymCryptRsaPssSign(Private->Soft, Digest, DigestSize, NspHashAlgorithm(Hash), Salt, 0,
                           SYMCRYPT_NUMBER_FORMAT_MSB_FIRST, pbSignature, SigSize, &SigSize) != SYMCRYPT_NO_ERROR)
    {
        return NTE_FAIL;
    }
    *pcbResult = (DWORD)SigSize;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NspSignHash(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hPrivateKey,
    _In_reads_bytes_(cbHashValue) PBYTE pbHashValue,
    _In_ DWORD cbHashValue,
    _Out_writes_bytes_to_opt_(cbSignature, *pcbResult) PBYTE pbSignature,
    _In_ DWORD cbSignature,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    PNSP_KEY Key = NspKey(hPrivateKey);
    PNSP_PRIVATE Private;
    BCRYPT_PKCS1_PADDING_INFO Pkcs1 = { NULL };
    BCRYPT_PSS_PADDING_INFO Pss = { NULL, 0 };
    PCWSTR Name = NULL;
    PBYTE Digest = pbHashValue;
    DWORD DigestSize = cbHashValue;
    NSP_HASH_ID Hash = NspHashMd5Sha1;

    if (!NspProvider(hSslProvider) || !Key || Key->Kind != NspKeyPrivate)
        return NTE_INVALID_HANDLE;
    if (!pcbResult || !pbHashValue)
        return NTE_INVALID_PARAMETER;
    Private = &Key->Private;

    if (Private->Algorithm == NSP_ALG_RSA)
    {
        if ((dwFlags & ~3) || (dwFlags & 3) == 3)
            return NTE_INVALID_PARAMETER;
        if (dwFlags)
        {
            if (!NspSplitNamedHash(pbHashValue, cbHashValue, &Name, &Digest, &DigestSize))
                return NTE_INVALID_PARAMETER;
            Hash = NspHashFromName(Name);
            if (Hash == NspHashNone)
                return NTE_NOT_SUPPORTED;
        }
    }
    else if (dwFlags)
    {
        return NTE_INVALID_PARAMETER;
    }

    if (Private->Type == NspPrivateNcrypt)
    {
        PVOID Padding = NULL;
        DWORD Flags = 0;

        if (Private->Algorithm == NSP_ALG_RSA)
        {
            if (dwFlags & NSP_SIGN_PSS)
            {
                Pss.pszAlgId = Name;
                Pss.cbSalt = DigestSize;
                Padding = &Pss;
                Flags = NCRYPT_PAD_PSS_FLAG;
            }
            else
            {
                Pkcs1.pszAlgId = Name;
                Padding = &Pkcs1;
                Flags = NCRYPT_PAD_PKCS1_FLAG;
            }
        }
        return NCryptSignHash(Private->Ncrypt, Padding, Digest, DigestSize, pbSignature, cbSignature,
                              pcbResult, Flags);
    }

    if (dwFlags & NSP_SIGN_PSS)
        return NspSoftPssSign(Private, Hash, Digest, DigestSize, DigestSize, pbSignature, cbSignature, pcbResult);
    return NspCapiSign(Private, Hash, Digest, DigestSize, pbSignature, cbSignature, pcbResult);
}

SECURITY_STATUS
WINAPI
NspVerifySignature(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hPublicKey,
    _In_reads_bytes_(cbHashValue) PBYTE pbHashValue,
    _In_ DWORD cbHashValue,
    _In_reads_bytes_(cbSignature) PBYTE pbSignature,
    _In_ DWORD cbSignature,
    _In_ DWORD dwFlags)
{
    PNSP_KEY Key = NspKey(hPublicKey);
    PCWSTR Name = NULL;
    PBYTE Digest = pbHashValue;
    DWORD DigestSize = cbHashValue;
    NSP_HASH_ID Hash;
    SYMCRYPT_ERROR Error;

    if (!NspProvider(hSslProvider) || !Key)
        return NTE_INVALID_HANDLE;
    if (!pbHashValue || !pbSignature)
        return NTE_INVALID_PARAMETER;

    if (Key->Kind == NspKeyEcc)
    {
        if (dwFlags)
            return NTE_BAD_FLAGS;
        Error = SymCryptEcDsaVerify(Key->Ecc, pbHashValue, cbHashValue, pbSignature, cbSignature,
                                    SYMCRYPT_NUMBER_FORMAT_MSB_FIRST, 0);
        return Error == SYMCRYPT_NO_ERROR ? ERROR_SUCCESS : NTE_BAD_SIGNATURE;
    }

    if (Key->Kind != NspKeyRsaPublic)
        return NTE_INVALID_HANDLE;
    if (!(dwFlags & 3) || (dwFlags & ~3) || (dwFlags & 3) == 3)
        return NTE_NOT_SUPPORTED;
    if (!NspSplitNamedHash(pbHashValue, cbHashValue, &Name, &Digest, &DigestSize))
        return NTE_INVALID_PARAMETER;
    Hash = NspHashFromName(Name);
    if (Hash == NspHashNone)
        return NTE_NOT_SUPPORTED;

    if (dwFlags & NSP_SIGN_PSS)
    {
        Error = SymCryptRsaPssVerify(Key->Rsa, Digest, DigestSize, pbSignature, cbSignature,
                                     SYMCRYPT_NUMBER_FORMAT_MSB_FIRST, NspHashAlgorithm(Hash), DigestSize, 0);
    }
    else
    {
        PCSYMCRYPT_OID Oids;
        SIZE_T Count;

        switch (Hash)
        {
            case NspHashSha1:
                Oids = SymCryptSha1OidList;
                Count = SYMCRYPT_SHA1_OID_COUNT;
                break;
            case NspHashSha384:
                Oids = SymCryptSha384OidList;
                Count = SYMCRYPT_SHA384_OID_COUNT;
                break;
            case NspHashSha512:
                Oids = SymCryptSha512OidList;
                Count = SYMCRYPT_SHA512_OID_COUNT;
                break;
            default:
                Oids = SymCryptSha256OidList;
                Count = SYMCRYPT_SHA256_OID_COUNT;
                break;
        }
        Error = SymCryptRsaPkcs1Verify(Key->Rsa, Digest, DigestSize, pbSignature, cbSignature,
                                       SYMCRYPT_NUMBER_FORMAT_MSB_FIRST, Oids, Count, 0);
    }
    return Error == SYMCRYPT_NO_ERROR ? ERROR_SUCCESS : NTE_BAD_SIGNATURE;
}

SECURITY_STATUS
NspPrivateDecrypt(
    _In_ PNSP_PRIVATE Private,
    _In_reads_bytes_(Size) PBYTE Data,
    _In_ ULONG Size,
    _Out_writes_bytes_(OutMax) PBYTE Out,
    _In_ ULONG OutMax,
    _Out_ PULONG OutSize)
{
    BYTE Work[1024];
    DWORD WorkSize;
    HCRYPTKEY Handle;
    BOOL Ok;

    *OutSize = 0;
    if (Private->Algorithm != NSP_ALG_RSA || Size > sizeof(Work))
        return NTE_BAD_KEY;

    if (Private->Type == NspPrivateNcrypt)
    {
        DWORD Result = 0;
        SECURITY_STATUS Status;

        Status = NCryptDecrypt(Private->Ncrypt, Data, Size, NULL, Work, sizeof(Work), &Result,
                               NCRYPT_PAD_PKCS1_FLAG | NCRYPT_SILENT_FLAG);
        if (Status != ERROR_SUCCESS || Result > OutMax)
        {
            SecureZeroMemory(Work, sizeof(Work));
            return NTE_BAD_DATA;
        }
        CopyMemory(Out, Work, Result);
        *OutSize = Result;
        SecureZeroMemory(Work, sizeof(Work));
        return ERROR_SUCCESS;
    }

    if (Private->KeySpec != AT_KEYEXCHANGE || !CryptGetUserKey(Private->Prov, Private->KeySpec, &Handle))
        return NTE_BAD_KEY;

    CopyMemory(Work, Data, Size);
    NspReverse(Work, Size);
    WorkSize = Size;
    Ok = CryptDecrypt(Handle, 0, TRUE, 0, Work, &WorkSize);
    CryptDestroyKey(Handle);
    if (!Ok || WorkSize > OutMax)
    {
        SecureZeroMemory(Work, sizeof(Work));
        return NTE_BAD_DATA;
    }

    CopyMemory(Out, Work, WorkSize);
    *OutSize = WorkSize;
    SecureZeroMemory(Work, sizeof(Work));
    return ERROR_SUCCESS;
}
