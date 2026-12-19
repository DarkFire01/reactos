/*
 * PROJECT:     ReactOS Remote Desktop
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Standard RDP security: proprietary certificate, session keys, RC4 and FIPS
 */

#include "rdpwdp.h"
#include <bcrypt.h>

WINE_DEFAULT_DEBUG_CHANNEL(rdpwd);

#define RDP_KEY_UPDATE_INTERVAL     4096
#define RDP_SERVER_KEY_BITS         2048
#define RDP_CERT_SIGNATURE_SIZE     64
#define RDP_CERT_SIGNATURE_PAD      8

/* Proprietary certificate fields (MS-RDPBCGR 2.2.1.4.3.1.1) */
#define RDP_CERT_CHAIN_VERSION_1    1
#define RDP_SIGNATURE_ALG_RSA       1
#define RDP_KEY_EXCHANGE_ALG_RSA    1
#define RDP_BB_RSA_KEY_BLOB         6
#define RDP_BB_RSA_SIGNATURE_BLOB   8
#define RDP_RSA1_MAGIC              0x31415352

#define RDP_CERT_STORE_KEY          L"Software\\Microsoft\\RDPEncoder\\"
#define RDP_CERT_PRIVATE_VALUE      L"RDPWDUMX_PK{5FCD4FC5-F4E6-4D09-B551-2438BC9BE87F}"
#define RDP_CERT_PUBLIC_VALUE       L"RDPWDUMX_PC{4DFD12BA-40A6-4999-A563-3AD5440C5648}"

/* Terminal Services signing key of MS-RDPBCGR 5.3.3.1.1 as a BCRYPT_RSAPRIVATE_BLOB */
static const BYTE RdpTsSigningKey[] =
{
    0x52, 0x53, 0x41, 0x32, 0x00, 0x02, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00,
    0x40, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00,
    /* exponent */
    0xC0, 0x88, 0x7B, 0x5B,
    /* modulus */
    0x87, 0xEA, 0x6D, 0x05, 0x5F, 0x09, 0x93, 0x20, 0xBB, 0x61, 0xF5, 0x1A, 0x09, 0x06, 0x5E, 0x6C,
    0x7D, 0x5C, 0xF6, 0x3D, 0xFE, 0xBF, 0xE7, 0x7C, 0xEF, 0xFE, 0x3A, 0x58, 0x6B, 0x65, 0x63, 0xCE,
    0x95, 0x45, 0x52, 0xF2, 0x9A, 0x6B, 0xB7, 0xD7, 0xE2, 0xC1, 0xF5, 0xEF, 0x87, 0x20, 0x88, 0x3E,
    0xCB, 0x5F, 0xBA, 0x4A, 0x1E, 0xC1, 0xBB, 0x4D, 0xC9, 0x3E, 0x43, 0x72, 0xBD, 0x5E, 0x3A, 0x3D,
    /* first prime */
    0xEB, 0x95, 0x6F, 0xC6, 0x58, 0x57, 0xF0, 0x55, 0x57, 0x88, 0xAD, 0x2B, 0x46, 0x2A, 0xC1, 0xEA,
    0x95, 0xE4, 0x31, 0x16, 0xC1, 0xDF, 0xFA, 0x07, 0xF1, 0x3B, 0xD2, 0x57, 0x20, 0x29, 0xBD, 0x3F,
    /* second prime */
    0x93, 0xB1, 0xCB, 0xC4, 0x5B, 0x6A, 0x83, 0x45, 0x78, 0xD6, 0xE7, 0x03, 0x6A, 0x5F, 0x83, 0x52,
    0xB0, 0xDF, 0x3E, 0x43, 0x02, 0x63, 0xB4, 0x9E, 0x9B, 0x5A, 0xB1, 0x03, 0xD0, 0x9D, 0xDD, 0x83
};

/* Initial vector of the FIPS 3DES streams */
static const BYTE RdpFipsIv[8] = { 0x12, 0x34, 0x56, 0x78, 0x90, 0xAB, 0xCD, 0xEF };

typedef struct _RDP_HASH_PART
{
    const VOID *Data;
    ULONG Size;
} RDP_HASH_PART;

typedef struct _RDP_CRYPTO
{
    BOOL Ready;
    BCRYPT_ALG_HANDLE Md5;
    BCRYPT_ALG_HANDLE Sha1;
    BCRYPT_ALG_HANDLE HmacSha1;
    BCRYPT_ALG_HANDLE Rsa;
    HCRYPTPROV Capi;
} RDP_CRYPTO;

/** @brief The server key pair and certificate, shared by every connection. */
typedef struct _RDP_SERVER_CERT
{
    BCRYPT_KEY_HANDLE Key;
    PBYTE Certificate;
    ULONG CertificateSize;
    ULONG ModulusSize;
} RDP_SERVER_CERT;

static CRITICAL_SECTION RdpCryptoLock;
static RDP_CRYPTO RdpCrypto;
static RDP_SERVER_CERT RdpCert;

VOID
RdpSecProcessAttach()
{
    InitializeCriticalSection(&RdpCryptoLock);
}

VOID
RdpSecProcessDetach()
{
    if (RdpCert.Key)
        BCryptDestroyKey(RdpCert.Key);
    RdpWdFree(RdpCert.Certificate);
    if (RdpCrypto.Md5)
        BCryptCloseAlgorithmProvider(RdpCrypto.Md5, 0);
    if (RdpCrypto.Sha1)
        BCryptCloseAlgorithmProvider(RdpCrypto.Sha1, 0);
    if (RdpCrypto.HmacSha1)
        BCryptCloseAlgorithmProvider(RdpCrypto.HmacSha1, 0);
    if (RdpCrypto.Rsa)
        BCryptCloseAlgorithmProvider(RdpCrypto.Rsa, 0);
    if (RdpCrypto.Capi)
        CryptReleaseContext(RdpCrypto.Capi, 0);
    DeleteCriticalSection(&RdpCryptoLock);
}

static
BOOL
RdpCryptoStartup()
{
    BOOL Ready;

    EnterCriticalSection(&RdpCryptoLock);
    if (!RdpCrypto.Ready)
    {
        if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&RdpCrypto.Md5, BCRYPT_MD5_ALGORITHM, NULL, 0)) &&
            BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&RdpCrypto.Sha1, BCRYPT_SHA1_ALGORITHM, NULL, 0)) &&
            BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&RdpCrypto.HmacSha1, BCRYPT_SHA1_ALGORITHM, NULL,
                                                       BCRYPT_ALG_HANDLE_HMAC_FLAG)) &&
            BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&RdpCrypto.Rsa, BCRYPT_RSA_ALGORITHM, NULL, 0)) &&
            CryptAcquireContextW(&RdpCrypto.Capi, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT))
        {
            RdpCrypto.Ready = TRUE;
        }
        else
        {
            ERR("Crypto providers are missing\n");
        }
    }
    Ready = RdpCrypto.Ready;
    LeaveCriticalSection(&RdpCryptoLock);
    return Ready;
}

static
BOOL
RdpHash(
    _In_ BCRYPT_ALG_HANDLE Algorithm,
    _In_reads_bytes_opt_(SecretSize) const BYTE *Secret,
    _In_ ULONG SecretSize,
    _In_reads_(Count) const RDP_HASH_PART *Parts,
    _In_ ULONG Count,
    _Out_writes_bytes_(OutputSize) PBYTE Output,
    _In_ ULONG OutputSize)
{
    BCRYPT_HASH_HANDLE Hash;
    NTSTATUS Status;

    Status = BCryptCreateHash(Algorithm, &Hash, NULL, 0, (PUCHAR)Secret, SecretSize, 0);
    if (!BCRYPT_SUCCESS(Status))
        return FALSE;

    for (ULONG i = 0; i < Count && BCRYPT_SUCCESS(Status); i++)
    {
        if (Parts[i].Size)
            Status = BCryptHashData(Hash, (PUCHAR)Parts[i].Data, Parts[i].Size, 0);
    }
    if (BCRYPT_SUCCESS(Status))
        Status = BCryptFinishHash(Hash, Output, OutputSize, 0);
    BCryptDestroyHash(Hash);
    return BCRYPT_SUCCESS(Status);
}

static
VOID
RdpReverse(
    _Out_writes_bytes_(Size) PBYTE Output,
    _In_reads_bytes_(Size) const BYTE *Input,
    _In_ ULONG Size)
{
    for (ULONG i = 0; i < Size; i++)
        Output[i] = Input[Size - 1 - i];
}

/* RC4 */

static
VOID
RdpRc4Init(
    _Out_ PRDP_RC4 State,
    _In_reads_bytes_(Size) const BYTE *Key,
    _In_ ULONG Size)
{
    BYTE Swap;
    BYTE j = 0;

    for (ULONG i = 0; i < 256; i++)
        State->S[i] = (BYTE)i;

    for (ULONG i = 0; i < 256; i++)
    {
        j = (BYTE)(j + State->S[i] + Key[i % Size]);
        Swap = State->S[i];
        State->S[i] = State->S[j];
        State->S[j] = Swap;
    }

    State->I = 0;
    State->J = 0;
}

static
VOID
RdpRc4Crypt(
    _Inout_ PRDP_RC4 State,
    _Inout_updates_bytes_(Size) PBYTE Data,
    _In_ ULONG Size)
{
    BYTE i = State->I;
    BYTE j = State->J;
    BYTE Swap;

    while (Size--)
    {
        i++;
        j = (BYTE)(j + State->S[i]);
        Swap = State->S[i];
        State->S[i] = State->S[j];
        State->S[j] = Swap;
        *Data++ ^= State->S[(BYTE)(State->S[i] + State->S[j])];
    }

    State->I = i;
    State->J = j;
}

/* Proprietary certificate */

static
BOOL
RdpSignWithTsKey(
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size,
    _Out_writes_bytes_(RDP_CERT_SIGNATURE_SIZE) PBYTE Signature)
{
    BCRYPT_KEY_HANDLE Key;
    BYTE Block[RDP_CERT_SIGNATURE_SIZE];
    BYTE Big[RDP_CERT_SIGNATURE_SIZE];
    BYTE Result[RDP_CERT_SIGNATURE_SIZE];
    RDP_HASH_PART Part = { Data, Size };
    ULONG Done;
    NTSTATUS Status;

    /* MD5, a zero, 0xFF filler, then 0x01 and the top zero byte */
    FillMemory(Block, sizeof(Block), 0xFF);
    if (!RdpHash(RdpCrypto.Md5, NULL, 0, &Part, 1, Block, 16))
        return FALSE;
    Block[16] = 0x00;
    Block[RDP_CERT_SIGNATURE_SIZE - 2] = 0x01;
    Block[RDP_CERT_SIGNATURE_SIZE - 1] = 0x00;

    Status = BCryptImportKeyPair(RdpCrypto.Rsa, NULL, BCRYPT_RSAPRIVATE_BLOB, &Key,
                                 (PUCHAR)RdpTsSigningKey, sizeof(RdpTsSigningKey), 0);
    if (!BCRYPT_SUCCESS(Status))
    {
        ERR("Signing key import failed: 0x%lx\n", Status);
        return FALSE;
    }

    RdpReverse(Big, Block, sizeof(Block));
    Status = BCryptDecrypt(Key, Big, sizeof(Big), NULL, NULL, 0, Result, sizeof(Result), &Done, BCRYPT_PAD_NONE);
    BCryptDestroyKey(Key);
    if (!BCRYPT_SUCCESS(Status) || Done != sizeof(Result))
        return FALSE;

    RdpReverse(Signature, Result, sizeof(Result));
    return TRUE;
}

/* Builds the certificate from an exported BCRYPT_RSAPUBLIC_BLOB */
static
BOOL
RdpBuildCertificate(
    _In_reads_bytes_(BlobSize) const BYTE *Blob,
    _In_ ULONG BlobSize,
    _Inout_ PRDP_WRITER Cert)
{
    const BCRYPT_RSAKEY_BLOB *Header = (const BCRYPT_RSAKEY_BLOB *)Blob;
    BYTE Signature[RDP_CERT_SIGNATURE_SIZE];
    const BYTE *Exponent;
    const BYTE *Modulus;
    ULONG ExponentValue = 0;

    if (BlobSize < sizeof(*Header) ||
        Header->cbPublicExp > sizeof(ULONG) ||
        BlobSize < sizeof(*Header) + Header->cbPublicExp + Header->cbModulus)
    {
        return FALSE;
    }

    Exponent = Blob + sizeof(*Header);
    Modulus = Exponent + Header->cbPublicExp;
    for (ULONG i = 0; i < Header->cbPublicExp; i++)
        ExponentValue = (ExponentValue << 8) | Exponent[i];

    RdpWrite32(Cert, RDP_CERT_CHAIN_VERSION_1);
    RdpWrite32(Cert, RDP_SIGNATURE_ALG_RSA);
    RdpWrite32(Cert, RDP_KEY_EXCHANGE_ALG_RSA);
    RdpWrite16(Cert, RDP_BB_RSA_KEY_BLOB);
    RdpWrite16(Cert, (USHORT)(20 + Header->cbModulus + 8));

    /* RSA_PUBLIC_KEY: little endian modulus with eight bytes of zero padding */
    RdpWrite32(Cert, RDP_RSA1_MAGIC);
    RdpWrite32(Cert, Header->cbModulus + 8);
    RdpWrite32(Cert, Header->BitLength);
    RdpWrite32(Cert, Header->BitLength / 8 - 1);
    RdpWrite32(Cert, ExponentValue);
    for (ULONG i = 0; i < Header->cbModulus; i++)
        RdpWrite8(Cert, Modulus[Header->cbModulus - 1 - i]);
    RdpWriteZero(Cert, 8);
    if (Cert->Error)
        return FALSE;

    /* The signature covers everything up to the end of the key blob */
    if (!RdpSignWithTsKey(Cert->Data, Cert->Size, Signature))
        return FALSE;

    RdpWrite16(Cert, RDP_BB_RSA_SIGNATURE_BLOB);
    RdpWrite16(Cert, RDP_CERT_SIGNATURE_SIZE + RDP_CERT_SIGNATURE_PAD);
    RdpWriteBytes(Cert, Signature, sizeof(Signature));
    RdpWriteZero(Cert, RDP_CERT_SIGNATURE_PAD);
    return !Cert->Error;
}

static
HRESULT
RdpWriteProtected(
    _In_z_ PCWSTR ValueName,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    DATA_BLOB In;
    DATA_BLOB Out;
    HKEY Key;
    LONG Error;
    DWORD Disposition;

    In.cbData = Size;
    In.pbData = (PBYTE)Data;
    ZeroMemory(&Out, sizeof(Out));
    if (!CryptProtectData(&In, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &Out))
        return HRESULT_FROM_WIN32(GetLastError());

    Error = RegCreateKeyExW(HKEY_CURRENT_USER, RDP_CERT_STORE_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &Key, &Disposition);
    if (Error == ERROR_SUCCESS)
    {
        Error = RegSetValueExW(Key, ValueName, 0, REG_BINARY, Out.pbData, Out.cbData);
        RegCloseKey(Key);
    }
    LocalFree(Out.pbData);
    return HRESULT_FROM_WIN32(Error);
}

/* LocalFree the result after wiping it */
static
HRESULT
RdpReadProtected(
    _In_z_ PCWSTR ValueName,
    _Outptr_result_bytebuffer_(*Size) PBYTE *Data,
    _Out_ PULONG Size)
{
    DATA_BLOB In;
    DATA_BLOB Out;
    HKEY Key;
    DWORD Type;
    DWORD Length = 0;
    LONG Error;
    HRESULT hr;

    *Data = NULL;
    *Size = 0;

    Error = RegOpenKeyExW(HKEY_CURRENT_USER, RDP_CERT_STORE_KEY, 0, KEY_READ, &Key);
    if (Error != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Error);

    Error = RegQueryValueExW(Key, ValueName, NULL, &Type, NULL, &Length);
    if (Error == ERROR_SUCCESS && (Type != REG_BINARY || Length == 0))
        Error = ERROR_INVALID_DATA;
    if (Error != ERROR_SUCCESS)
    {
        RegCloseKey(Key);
        return HRESULT_FROM_WIN32(Error);
    }

    In.cbData = Length;
    In.pbData = (PBYTE)RdpWdAlloc(Length);
    if (!In.pbData)
    {
        RegCloseKey(Key);
        return E_OUTOFMEMORY;
    }

    Error = RegQueryValueExW(Key, ValueName, NULL, &Type, In.pbData, &Length);
    RegCloseKey(Key);
    if (Error != ERROR_SUCCESS)
    {
        RdpWdFree(In.pbData);
        return HRESULT_FROM_WIN32(Error);
    }

    ZeroMemory(&Out, sizeof(Out));
    In.cbData = Length;
    if (CryptUnprotectData(&In, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &Out))
    {
        *Data = Out.pbData;
        *Size = Out.cbData;
        hr = S_OK;
    }
    else
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
    }
    RdpWdFree(In.pbData);
    return hr;
}

static
HRESULT
RdpLoadServerCert(
    _Out_ RDP_SERVER_CERT *Cert)
{
    PBYTE Private = NULL;
    PBYTE Public = NULL;
    ULONG PrivateSize;
    ULONG PublicSize;
    ULONG Bits;
    ULONG Done;
    HRESULT hr;

    ZeroMemory(Cert, sizeof(*Cert));

    hr = RdpReadProtected(RDP_CERT_PRIVATE_VALUE, &Private, &PrivateSize);
    if (SUCCEEDED(hr))
        hr = RdpReadProtected(RDP_CERT_PUBLIC_VALUE, &Public, &PublicSize);

    if (SUCCEEDED(hr) &&
        !BCRYPT_SUCCESS(BCryptImportKeyPair(RdpCrypto.Rsa, NULL, BCRYPT_RSAPRIVATE_BLOB, &Cert->Key,
                                            Private, PrivateSize, 0)))
    {
        hr = E_FAIL;
    }

    if (SUCCEEDED(hr))
    {
        if (!BCRYPT_SUCCESS(BCryptGetProperty(Cert->Key, BCRYPT_KEY_LENGTH, (PUCHAR)&Bits, sizeof(Bits), &Done, 0)) ||
            PublicSize < 36 + Bits / 8 + 8)
        {
            hr = E_FAIL;
        }
    }

    if (SUCCEEDED(hr))
    {
        Cert->Certificate = (PBYTE)RdpWdAlloc(PublicSize);
        if (!Cert->Certificate)
        {
            hr = E_OUTOFMEMORY;
        }
        else
        {
            CopyMemory(Cert->Certificate, Public, PublicSize);
            Cert->CertificateSize = PublicSize;
            Cert->ModulusSize = Bits / 8;
        }
    }

    if (FAILED(hr) && Cert->Key)
    {
        BCryptDestroyKey(Cert->Key);
        Cert->Key = NULL;
    }
    if (Private)
    {
        SecureZeroMemory(Private, PrivateSize);
        LocalFree(Private);
    }
    if (Public)
        LocalFree(Public);
    return hr;
}

static
HRESULT
RdpCreateServerCert(
    _Out_ RDP_SERVER_CERT *Cert)
{
    PBYTE Public = NULL;
    PBYTE Private = NULL;
    ULONG PublicSize = 0;
    ULONG PrivateSize = 0;
    RDP_WRITER Writer;
    HRESULT hr = E_FAIL;

    ZeroMemory(Cert, sizeof(*Cert));
    RdpWriterInit(&Writer);

    if (!BCRYPT_SUCCESS(BCryptGenerateKeyPair(RdpCrypto.Rsa, &Cert->Key, RDP_SERVER_KEY_BITS, 0)) ||
        !BCRYPT_SUCCESS(BCryptFinalizeKeyPair(Cert->Key, 0)))
    {
        ERR("Server key generation failed\n");
        goto Done;
    }

    BCryptExportKey(Cert->Key, NULL, BCRYPT_RSAPUBLIC_BLOB, NULL, 0, &PublicSize, 0);
    BCryptExportKey(Cert->Key, NULL, BCRYPT_RSAPRIVATE_BLOB, NULL, 0, &PrivateSize, 0);
    Public = (PBYTE)RdpWdAlloc(PublicSize);
    Private = (PBYTE)RdpWdAlloc(PrivateSize);
    if (!Public || !Private ||
        !BCRYPT_SUCCESS(BCryptExportKey(Cert->Key, NULL, BCRYPT_RSAPUBLIC_BLOB, Public, PublicSize, &PublicSize, 0)) ||
        !BCRYPT_SUCCESS(BCryptExportKey(Cert->Key, NULL, BCRYPT_RSAPRIVATE_BLOB, Private, PrivateSize, &PrivateSize, 0)))
    {
        goto Done;
    }

    if (!RdpBuildCertificate(Public, PublicSize, &Writer))
        goto Done;

    Cert->Certificate = Writer.Data;
    Cert->CertificateSize = Writer.Size;
    Cert->ModulusSize = ((const BCRYPT_RSAKEY_BLOB *)Public)->cbModulus;
    Writer.Data = NULL;
    hr = S_OK;

    /* Losing the store only costs a new key next time */
    if (FAILED(RdpWriteProtected(RDP_CERT_PRIVATE_VALUE, Private, PrivateSize)) ||
        FAILED(RdpWriteProtected(RDP_CERT_PUBLIC_VALUE, Cert->Certificate, Cert->CertificateSize)))
    {
        WARN("Could not store the server certificate\n");
    }

Done:
    if (FAILED(hr) && Cert->Key)
    {
        BCryptDestroyKey(Cert->Key);
        Cert->Key = NULL;
    }
    if (Private)
        SecureZeroMemory(Private, PrivateSize);
    RdpWdFree(Private);
    RdpWdFree(Public);
    RdpWriterFree(&Writer);
    return hr;
}

static
HRESULT
RdpGetServerCert()
{
    HRESULT hr = S_OK;

    if (!RdpCryptoStartup())
        return E_FAIL;

    EnterCriticalSection(&RdpCryptoLock);
    if (!RdpCert.Key)
    {
        hr = RdpLoadServerCert(&RdpCert);
        if (FAILED(hr))
            hr = RdpCreateServerCert(&RdpCert);
    }
    LeaveCriticalSection(&RdpCryptoLock);
    return hr;
}

/* Session keys */

/* SaltedHash of MS-RDPBCGR 5.3.5.1 over a 48 byte secret */
static
BOOL
RdpSaltedHash(
    _In_reads_bytes_(48) const BYTE *Secret,
    _In_reads_bytes_(SaltSize) const BYTE *Salt,
    _In_ ULONG SaltSize,
    _In_reads_bytes_(RDP_RANDOM_SIZE) const BYTE *ClientRandom,
    _In_reads_bytes_(RDP_RANDOM_SIZE) const BYTE *ServerRandom,
    _Out_writes_bytes_(16) PBYTE Output)
{
    BYTE Sha[20];
    RDP_HASH_PART Inner[4] =
    {
        { Salt, SaltSize }, { Secret, 48 }, { ClientRandom, RDP_RANDOM_SIZE }, { ServerRandom, RDP_RANDOM_SIZE }
    };
    RDP_HASH_PART Outer[2] = { { Secret, 48 }, { Sha, sizeof(Sha) } };

    return RdpHash(RdpCrypto.Sha1, NULL, 0, Inner, _countof(Inner), Sha, sizeof(Sha)) &&
           RdpHash(RdpCrypto.Md5, NULL, 0, Outer, _countof(Outer), Output, 16);
}

/* Three salted hashes with 'A', 'BB', 'CCC' style salts make 48 bytes */
static
BOOL
RdpExpandSecret(
    _In_reads_bytes_(48) const BYTE *Secret,
    _In_ CHAR First,
    _In_reads_bytes_(RDP_RANDOM_SIZE) const BYTE *ClientRandom,
    _In_reads_bytes_(RDP_RANDOM_SIZE) const BYTE *ServerRandom,
    _Out_writes_bytes_(48) PBYTE Output)
{
    BYTE Salt[3];

    for (ULONG i = 0; i < 3; i++)
    {
        FillMemory(Salt, sizeof(Salt), (BYTE)(First + i));
        if (!RdpSaltedHash(Secret, Salt, i + 1, ClientRandom, ServerRandom, Output + i * 16))
            return FALSE;
    }
    return TRUE;
}

static
VOID
RdpSaltKey(
    _Inout_updates_bytes_(8) PBYTE Key,
    _In_ ULONG Method)
{
    if (Method == RDP_ENCRYPTION_40BIT)
    {
        Key[0] = 0xD1;
        Key[1] = 0x26;
        Key[2] = 0x9E;
    }
    else if (Method == RDP_ENCRYPTION_56BIT)
    {
        Key[0] = 0xD1;
    }
}

/* 21 bytes of key material become a 24 byte 3DES key with odd parity */
static
VOID
RdpFipsExpandKey(
    _In_reads_bytes_(20) const BYTE *Hash,
    _Out_writes_bytes_(24) PBYTE Key)
{
    BYTE Material[22];
    ULONG Bit;
    ULONG Ones;
    USHORT Pair;

    CopyMemory(Material, Hash, 20);
    Material[20] = Hash[0];
    Material[21] = 0;

    for (ULONG i = 0; i < 24; i++)
    {
        Bit = i * 7;
        Pair = (USHORT)(Material[Bit / 8] | (Material[Bit / 8 + 1] << 8));
        Key[i] = (BYTE)((Pair >> (Bit % 8)) & 0x7F);

        Ones = 0;
        for (BYTE Value = Key[i]; Value; Value &= (BYTE)(Value - 1))
            Ones++;
        if (!(Ones & 1))
            Key[i] ^= 1;
    }
}

static
BOOL
RdpFipsImportKey(
    _In_reads_bytes_(24) const BYTE *KeyBytes,
    _Out_ HCRYPTKEY *Key)
{
    struct
    {
        BLOBHEADER Header;
        DWORD Size;
        BYTE Key[24];
    } Blob;
    DWORD Mode = CRYPT_MODE_CBC;
    BOOL Ok;

    Blob.Header.bType = PLAINTEXTKEYBLOB;
    Blob.Header.bVersion = CUR_BLOB_VERSION;
    Blob.Header.reserved = 0;
    Blob.Header.aiKeyAlg = CALG_3DES;
    Blob.Size = sizeof(Blob.Key);
    CopyMemory(Blob.Key, KeyBytes, sizeof(Blob.Key));

    Ok = CryptImportKey(RdpCrypto.Capi, (const BYTE *)&Blob, sizeof(Blob), 0, 0, Key) &&
         CryptSetKeyParam(*Key, KP_MODE, (const BYTE *)&Mode, 0) &&
         CryptSetKeyParam(*Key, KP_IV, RdpFipsIv, 0);
    SecureZeroMemory(&Blob, sizeof(Blob));
    return Ok;
}

/* CRdpStdSecurity */

CRdpStdSecurity::CRdpStdSecurity()
    : m_Level(RDP_ENCRYPTION_LEVEL_NONE),
      m_ConfiguredLevel(RDP_ENCRYPTION_LEVEL_NONE),
      m_ServerMethods(0),
      m_Method(0),
      m_KeyLength(0),
      m_HaveKeys(FALSE),
      m_EncryptedLicensing(FALSE)
{
    ZeroMemory(m_ServerRandom, sizeof(m_ServerRandom));
    ZeroMemory(m_MacKey, sizeof(m_MacKey));
    ZeroMemory(m_HmacKey, sizeof(m_HmacKey));
    ZeroMemory(&m_Encrypt, sizeof(m_Encrypt));
    ZeroMemory(&m_Decrypt, sizeof(m_Decrypt));
}

CRdpStdSecurity::~CRdpStdSecurity()
{
    if (m_Encrypt.Des)
        CryptDestroyKey(m_Encrypt.Des);
    if (m_Decrypt.Des)
        CryptDestroyKey(m_Decrypt.Des);
    SecureZeroMemory(m_MacKey, sizeof(m_MacKey));
    SecureZeroMemory(m_HmacKey, sizeof(m_HmacKey));
    SecureZeroMemory(&m_Encrypt, sizeof(m_Encrypt));
    SecureZeroMemory(&m_Decrypt, sizeof(m_Decrypt));
}

VOID
CRdpStdSecurity::Configure(
    _In_ ULONG Level,
    _In_ BOOL EnhancedSecurity)
{
    m_ConfiguredLevel = min(Level, (ULONG)RDP_ENCRYPTION_LEVEL_FIPS);

    /* TLS and CredSSP carry their own encryption; the level is only reported */
    if (EnhancedSecurity)
    {
        m_Level = RDP_ENCRYPTION_LEVEL_NONE;
        m_ServerMethods = 0;
        return;
    }

    /* Standard security always encrypts at least the client side */
    m_Level = max(m_ConfiguredLevel, (ULONG)RDP_ENCRYPTION_LEVEL_LOW);
    switch (m_Level)
    {
        case RDP_ENCRYPTION_LEVEL_HIGH:
            m_ServerMethods = RDP_ENCRYPTION_128BIT | RDP_ENCRYPTION_FIPS;
            break;
        case RDP_ENCRYPTION_LEVEL_FIPS:
            m_ServerMethods = RDP_ENCRYPTION_FIPS;
            break;
        default:
            m_ServerMethods = RDP_ENCRYPTION_40BIT | RDP_ENCRYPTION_56BIT | RDP_ENCRYPTION_128BIT | RDP_ENCRYPTION_FIPS;
            break;
    }
}

BOOL
CRdpStdSecurity::SelectMethod(
    _In_ ULONG ClientMethods,
    _In_ ULONG ClientExtMethods,
    _In_ BOOL HaveExtMethods)
{
    ULONG Common;

    if (m_Level == RDP_ENCRYPTION_LEVEL_NONE)
    {
        m_Method = 0;
        return TRUE;
    }

    /* French clients put the methods in the second field */
    if (ClientMethods == 0)
        ClientMethods = HaveExtMethods ? ClientExtMethods : RDP_ENCRYPTION_40BIT;

    /* FIPS only when one side offers nothing else */
    if ((ClientMethods == RDP_ENCRYPTION_FIPS && (m_ServerMethods & RDP_ENCRYPTION_FIPS)) ||
        (m_ServerMethods == RDP_ENCRYPTION_FIPS && (ClientMethods & RDP_ENCRYPTION_FIPS)))
    {
        m_Method = RDP_ENCRYPTION_FIPS;
        return TRUE;
    }

    Common = ClientMethods & m_ServerMethods;
    if (Common & RDP_ENCRYPTION_128BIT)
        m_Method = RDP_ENCRYPTION_128BIT;
    else if (Common & RDP_ENCRYPTION_56BIT)
        m_Method = RDP_ENCRYPTION_56BIT;
    else if (Common & RDP_ENCRYPTION_40BIT)
        m_Method = RDP_ENCRYPTION_40BIT;
    else
        return FALSE;

    return TRUE;
}

HRESULT
CRdpStdSecurity::WriteServerData(
    _Inout_ PRDP_WRITER Writer)
{
    HRESULT hr;

    RdpWrite32(Writer, m_Method);
    RdpWrite32(Writer, m_Level);
    if (m_Method == 0)
        return Writer->Error ? E_OUTOFMEMORY : S_OK;

    hr = RdpGetServerCert();
    if (FAILED(hr))
        return hr;

    if (!BCRYPT_SUCCESS(BCryptGenRandom(NULL, m_ServerRandom, sizeof(m_ServerRandom), BCRYPT_USE_SYSTEM_PREFERRED_RNG)))
        return E_FAIL;

    RdpWrite32(Writer, sizeof(m_ServerRandom));
    RdpWrite32(Writer, RdpCert.CertificateSize);
    RdpWriteBytes(Writer, m_ServerRandom, sizeof(m_ServerRandom));
    RdpWriteBytes(Writer, RdpCert.Certificate, RdpCert.CertificateSize);
    return Writer->Error ? E_OUTOFMEMORY : S_OK;
}

HRESULT
CRdpStdSecurity::ProcessExchange(
    _In_ USHORT Flags,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    BYTE Encrypted[RDP_SERVER_KEY_BITS / 8];
    BYTE Plain[RDP_SERVER_KEY_BITS / 8];
    BYTE ClientRandom[RDP_RANDOM_SIZE];
    ULONG Length;
    ULONG Done;
    HRESULT hr;

    if (m_HaveKeys || m_Method == 0 || !RdpCert.Key)
        return E_UNEXPECTED;
    if (Size < 4)
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

    Length = Data[0] | (Data[1] << 8) | (Data[2] << 16) | ((ULONG)Data[3] << 24);
    if (Length > Size - 4 || Length < RdpCert.ModulusSize || RdpCert.ModulusSize > sizeof(Encrypted))
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

    m_EncryptedLicensing = (Flags & RDP_SEC_LICENSE_ENCRYPT) != 0;

    /* The value is little endian, padded with zeros past the modulus */
    RdpReverse(Encrypted, Data + 4, RdpCert.ModulusSize);
    if (!BCRYPT_SUCCESS(BCryptDecrypt(RdpCert.Key, Encrypted, RdpCert.ModulusSize, NULL, NULL, 0,
                                      Plain, RdpCert.ModulusSize, &Done, BCRYPT_PAD_NONE)) ||
        Done != RdpCert.ModulusSize)
    {
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }

    for (ULONG i = 0; i < sizeof(ClientRandom); i++)
        ClientRandom[i] = Plain[Done - 1 - i];

    hr = (m_Method == RDP_ENCRYPTION_FIPS) ? MakeFipsKeys(ClientRandom) : MakeRc4Keys(ClientRandom);
    SecureZeroMemory(ClientRandom, sizeof(ClientRandom));
    SecureZeroMemory(Plain, sizeof(Plain));
    if (SUCCEEDED(hr))
        m_HaveKeys = TRUE;
    return hr;
}

HRESULT
CRdpStdSecurity::MakeRc4Keys(
    _In_reads_bytes_(RDP_RANDOM_SIZE) const BYTE *ClientRandom)
{
    BYTE PreMaster[48];
    BYTE Master[48];
    BYTE Blob[48];
    RDP_HASH_PART Parts[3];
    HRESULT hr = E_FAIL;

    CopyMemory(PreMaster, ClientRandom, 24);
    CopyMemory(PreMaster + 24, m_ServerRandom, 24);

    if (!RdpExpandSecret(PreMaster, 'A', ClientRandom, m_ServerRandom, Master) ||
        !RdpExpandSecret(Master, 'X', ClientRandom, m_ServerRandom, Blob))
    {
        goto Done;
    }

    /* FinalHash: MD5 of a 16 byte slice and both randoms */
    Parts[1].Data = ClientRandom;
    Parts[1].Size = RDP_RANDOM_SIZE;
    Parts[2].Data = m_ServerRandom;
    Parts[2].Size = RDP_RANDOM_SIZE;

    Parts[0].Data = Blob + 16;
    Parts[0].Size = 16;
    if (!RdpHash(RdpCrypto.Md5, NULL, 0, Parts, 3, m_Encrypt.Initial, 16))
        goto Done;
    Parts[0].Data = Blob + 32;
    if (!RdpHash(RdpCrypto.Md5, NULL, 0, Parts, 3, m_Decrypt.Initial, 16))
        goto Done;
    CopyMemory(m_MacKey, Blob, 16);

    m_KeyLength = (m_Method == RDP_ENCRYPTION_128BIT) ? 16 : 8;
    RdpSaltKey(m_MacKey, m_Method);
    RdpSaltKey(m_Encrypt.Initial, m_Method);
    RdpSaltKey(m_Decrypt.Initial, m_Method);

    CopyMemory(m_Encrypt.Current, m_Encrypt.Initial, sizeof(m_Encrypt.Current));
    CopyMemory(m_Decrypt.Current, m_Decrypt.Initial, sizeof(m_Decrypt.Current));
    RdpRc4Init(&m_Encrypt.Rc4, m_Encrypt.Current, m_KeyLength);
    RdpRc4Init(&m_Decrypt.Rc4, m_Decrypt.Current, m_KeyLength);
    hr = S_OK;

Done:
    SecureZeroMemory(PreMaster, sizeof(PreMaster));
    SecureZeroMemory(Master, sizeof(Master));
    SecureZeroMemory(Blob, sizeof(Blob));
    return hr;
}

HRESULT
CRdpStdSecurity::MakeFipsKeys(
    _In_reads_bytes_(RDP_RANDOM_SIZE) const BYTE *ClientRandom)
{
    BYTE EncryptHash[20];
    BYTE DecryptHash[20];
    BYTE Key[24];
    RDP_HASH_PART Parts[2];
    HRESULT hr = E_FAIL;

    /* Server decrypts what the client encrypts: the second halves */
    Parts[0].Data = ClientRandom + 16;
    Parts[0].Size = 16;
    Parts[1].Data = m_ServerRandom + 16;
    Parts[1].Size = 16;
    if (!RdpHash(RdpCrypto.Sha1, NULL, 0, Parts, 2, DecryptHash, sizeof(DecryptHash)))
        goto Done;

    Parts[0].Data = ClientRandom;
    Parts[1].Data = m_ServerRandom;
    if (!RdpHash(RdpCrypto.Sha1, NULL, 0, Parts, 2, EncryptHash, sizeof(EncryptHash)))
        goto Done;

    RdpFipsExpandKey(DecryptHash, Key);
    if (!RdpFipsImportKey(Key, &m_Decrypt.Des))
        goto Done;
    RdpFipsExpandKey(EncryptHash, Key);
    if (!RdpFipsImportKey(Key, &m_Encrypt.Des))
        goto Done;

    /* HMAC key: the client's decrypt hash, then its encrypt hash */
    Parts[0].Data = EncryptHash;
    Parts[0].Size = sizeof(EncryptHash);
    Parts[1].Data = DecryptHash;
    Parts[1].Size = sizeof(DecryptHash);
    if (!RdpHash(RdpCrypto.Sha1, NULL, 0, Parts, 2, m_HmacKey, sizeof(m_HmacKey)))
        goto Done;
    hr = S_OK;

Done:
    SecureZeroMemory(EncryptHash, sizeof(EncryptHash));
    SecureZeroMemory(DecryptHash, sizeof(DecryptHash));
    SecureZeroMemory(Key, sizeof(Key));
    return hr;
}

/* Every 4096 packets a key is rehashed with its initial value and RC4 */
VOID
CRdpStdSecurity::UpdateKey(
    _Inout_ PRDP_SEC_KEY Key)
{
    static const BYTE Pad1[40] =
    {
        0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36,
        0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36,
        0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36
    };
    static const BYTE Pad2[48] =
    {
        0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C,
        0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C,
        0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C
    };
    BYTE Sha[20];
    BYTE Temp[16];
    RDP_RC4 Rc4;
    RDP_HASH_PART Inner[3] = { { Key->Initial, m_KeyLength }, { Pad1, sizeof(Pad1) }, { Key->Current, m_KeyLength } };
    RDP_HASH_PART Outer[3] = { { Key->Initial, m_KeyLength }, { Pad2, sizeof(Pad2) }, { Sha, sizeof(Sha) } };

    if (RdpHash(RdpCrypto.Sha1, NULL, 0, Inner, 3, Sha, sizeof(Sha)) &&
        RdpHash(RdpCrypto.Md5, NULL, 0, Outer, 3, Temp, sizeof(Temp)))
    {
        RdpRc4Init(&Rc4, Temp, m_KeyLength);
        RdpRc4Crypt(&Rc4, Temp, m_KeyLength);
        RdpSaltKey(Temp, m_Method);
        CopyMemory(Key->Current, Temp, m_KeyLength);
    }

    RdpRc4Init(&Key->Rc4, Key->Current, m_KeyLength);
    Key->UseCount = 0;
    SecureZeroMemory(Temp, sizeof(Temp));
    SecureZeroMemory(&Rc4, sizeof(Rc4));
}

BOOL
CRdpStdSecurity::ComputeMac(
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size,
    _In_ BOOL Salted,
    _In_ ULONG Count,
    _Out_writes_bytes_(8) PBYTE Mac)
{
    static const BYTE Pad1[40] =
    {
        0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36,
        0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36,
        0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x36
    };
    static const BYTE Pad2[48] =
    {
        0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C,
        0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C,
        0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C, 0x5C
    };
    BYTE Sha[20];
    BYTE Md5[16];
    BYTE Length[4];
    BYTE Counter[4];
    RDP_HASH_PART Inner[5];
    RDP_HASH_PART Outer[3] = { { m_MacKey, m_KeyLength }, { Pad2, sizeof(Pad2) }, { Sha, sizeof(Sha) } };

    Length[0] = (BYTE)Size;
    Length[1] = (BYTE)(Size >> 8);
    Length[2] = (BYTE)(Size >> 16);
    Length[3] = (BYTE)(Size >> 24);
    Counter[0] = (BYTE)Count;
    Counter[1] = (BYTE)(Count >> 8);
    Counter[2] = (BYTE)(Count >> 16);
    Counter[3] = (BYTE)(Count >> 24);

    Inner[0].Data = m_MacKey;
    Inner[0].Size = m_KeyLength;
    Inner[1].Data = Pad1;
    Inner[1].Size = sizeof(Pad1);
    Inner[2].Data = Length;
    Inner[2].Size = sizeof(Length);
    Inner[3].Data = Data;
    Inner[3].Size = Size;
    Inner[4].Data = Counter;
    Inner[4].Size = Salted ? sizeof(Counter) : 0;

    if (!RdpHash(RdpCrypto.Sha1, NULL, 0, Inner, 5, Sha, sizeof(Sha)) ||
        !RdpHash(RdpCrypto.Md5, NULL, 0, Outer, 3, Md5, sizeof(Md5)))
    {
        return FALSE;
    }

    CopyMemory(Mac, Md5, 8);
    return TRUE;
}

BOOL
CRdpStdSecurity::ComputeFipsMac(
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size,
    _In_ ULONG Count,
    _Out_writes_bytes_(8) PBYTE Mac)
{
    BYTE Hmac[20];
    BYTE Counter[4];
    RDP_HASH_PART Parts[2] = { { Data, Size }, { Counter, sizeof(Counter) } };

    Counter[0] = (BYTE)Count;
    Counter[1] = (BYTE)(Count >> 8);
    Counter[2] = (BYTE)(Count >> 16);
    Counter[3] = (BYTE)(Count >> 24);
    if (!RdpHash(RdpCrypto.HmacSha1, m_HmacKey, sizeof(m_HmacKey), Parts, 2, Hmac, sizeof(Hmac)))
        return FALSE;
    CopyMemory(Mac, Hmac, 8);
    return TRUE;
}

BOOL
CRdpStdSecurity::DecryptBody(
    _Inout_updates_bytes_(Size) PBYTE Data,
    _In_ ULONG Size,
    _In_reads_bytes_(8) const BYTE *Mac,
    _In_ BOOL Salted,
    _In_ ULONG Padding,
    _Out_ PULONG PlainSize)
{
    BYTE Check[8];
    DWORD Length = Size;

    *PlainSize = 0;
    if (!m_HaveKeys)
        return FALSE;

    if (m_Method == RDP_ENCRYPTION_FIPS)
    {
        if (Size == 0 || (Size % 8) != 0 || Padding > Size ||
            !CryptDecrypt(m_Decrypt.Des, 0, FALSE, 0, Data, &Length))
        {
            return FALSE;
        }
        Size -= Padding;
        if (!ComputeFipsMac(Data, Size, m_Decrypt.PacketCount, Check))
            return FALSE;
    }
    else
    {
        if (m_Decrypt.UseCount == RDP_KEY_UPDATE_INTERVAL)
            UpdateKey(&m_Decrypt);
        RdpRc4Crypt(&m_Decrypt.Rc4, Data, Size);
        m_Decrypt.UseCount++;
        if (!ComputeMac(Data, Size, Salted, m_Decrypt.PacketCount, Check))
            return FALSE;
    }

    m_Decrypt.PacketCount++;
    if (RtlCompareMemory(Check, Mac, sizeof(Check)) != sizeof(Check))
    {
        WARN("Bad packet signature\n");
        return FALSE;
    }

    *PlainSize = Size;
    return TRUE;
}

BOOL
CRdpStdSecurity::Unwrap(
    _Inout_updates_bytes_(Size) PBYTE Data,
    _In_ ULONG Size,
    _Out_ PUSHORT Flags,
    _Out_ PULONG Offset,
    _Out_ PULONG PlainSize)
{
    *Flags = 0;
    *Offset = 0;
    *PlainSize = 0;
    if (Size < 4)
        return FALSE;

    *Flags = (USHORT)(Data[0] | (Data[1] << 8));
    if (!(*Flags & RDP_SEC_ENCRYPT))
    {
        *Offset = 4;
        *PlainSize = Size - 4;
        return TRUE;
    }

    if (m_Method == RDP_ENCRYPTION_FIPS)
    {
        /* Length, version and padding in front of the signature */
        if (Size < 16 || (Data[4] | (Data[5] << 8)) != 0x10 || Data[6] != 1)
            return FALSE;
        *Offset = 16;
        return DecryptBody(Data + 16, Size - 16, Data + 8, FALSE, Data[7], PlainSize);
    }

    if (Size < 12)
        return FALSE;
    *Offset = 12;
    return DecryptBody(Data + 12, Size - 12, Data + 4, (*Flags & RDP_SEC_SECURE_CHECKSUM) != 0, 0, PlainSize);
}

BOOL
CRdpStdSecurity::UnwrapFastPath(
    _In_ BYTE Header,
    _Inout_updates_bytes_(Size) PBYTE Data,
    _In_ ULONG Size,
    _Out_ PULONG Offset,
    _Out_ PULONG PlainSize)
{
    *Offset = 0;
    *PlainSize = Size;
    if (!(Header & RDP_FASTPATH_INPUT_ENCRYPTED))
        return TRUE;

    if (m_Method == RDP_ENCRYPTION_FIPS)
    {
        /* fipsInformation: length, version, padding */
        if (Size < 12 || (Data[0] | (Data[1] << 8)) != 0x10 || Data[2] != 1)
            return FALSE;
        *Offset = 12;
        return DecryptBody(Data + 12, Size - 12, Data + 4, FALSE, Data[3], PlainSize);
    }

    if (Size < 8)
        return FALSE;
    *Offset = 8;
    return DecryptBody(Data + 8, Size - 8, Data, (Header & RDP_FASTPATH_INPUT_SECURE_CHECKSUM) != 0, 0, PlainSize);
}

HRESULT
CRdpStdSecurity::Wrap(
    _Inout_ PRDP_WRITER Writer,
    _In_ USHORT Flags,
    _In_ BOOL Encrypt,
    _In_ BOOL Salted,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    BYTE Mac[8];
    ULONG Start;
    ULONG Padding;
    DWORD Length;

    if (!Encrypt)
    {
        RdpWrite16(Writer, Flags);
        RdpWrite16(Writer, 0);
        RdpWriteBytes(Writer, Data, Size);
        return Writer->Error ? E_OUTOFMEMORY : S_OK;
    }

    if (!m_HaveKeys)
        return E_UNEXPECTED;

    if (m_Method == RDP_ENCRYPTION_FIPS)
    {
        Padding = 8 - (Size & 7);
        if (!ComputeFipsMac(Data, Size, m_Encrypt.PacketCount, Mac))
            return E_FAIL;

        RdpWrite16(Writer, (USHORT)(Flags | RDP_SEC_ENCRYPT));
        RdpWrite16(Writer, 0);
        RdpWrite16(Writer, 0x10);
        RdpWrite8(Writer, 1);
        RdpWrite8(Writer, (BYTE)Padding);
        RdpWriteBytes(Writer, Mac, sizeof(Mac));
        Start = Writer->Size;
        RdpWriteBytes(Writer, Data, Size);
        RdpWriteZero(Writer, Padding);
        if (Writer->Error)
            return E_OUTOFMEMORY;

        Length = Size + Padding;
        if (!CryptEncrypt(m_Encrypt.Des, 0, FALSE, 0, Writer->Data + Start, &Length, Length))
            return HRESULT_FROM_WIN32(GetLastError());
    }
    else
    {
        if (!ComputeMac(Data, Size, Salted, m_Encrypt.PacketCount, Mac))
            return E_FAIL;

        RdpWrite16(Writer, (USHORT)(Flags | RDP_SEC_ENCRYPT | (Salted ? RDP_SEC_SECURE_CHECKSUM : 0)));
        RdpWrite16(Writer, 0);
        RdpWriteBytes(Writer, Mac, sizeof(Mac));
        Start = Writer->Size;
        RdpWriteBytes(Writer, Data, Size);
        if (Writer->Error)
            return E_OUTOFMEMORY;

        if (m_Encrypt.UseCount == RDP_KEY_UPDATE_INTERVAL)
            UpdateKey(&m_Encrypt);
        RdpRc4Crypt(&m_Encrypt.Rc4, Writer->Data + Start, Size);
        m_Encrypt.UseCount++;
    }

    m_Encrypt.PacketCount++;
    return S_OK;
}
