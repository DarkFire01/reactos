/*
 * PROJECT:     ReactOS Microsoft Software Key Storage Provider
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Key blob import, export and PKCS8 conversion
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "ncryptprov.h"

WINE_DEFAULT_DEBUG_CHANNEL(ncryptprov);

#define NKP_TYPE_RSA        0x30001
#define NKP_TYPE_DH         0x30002
#define NKP_TYPE_DSA        0x30003

/* Blob kinds the provider knows, with the algorithm family each one needs */
typedef enum _NKP_BLOB_FAMILY
{
    NkpFamilyAny,
    NkpFamilyRsa,
    NkpFamilyDsa,
    NkpFamilyDh,
    NkpFamilyEcc
} NKP_BLOB_FAMILY;

typedef struct _NKP_BLOB_TYPE
{
    LPCWSTR Name;
    NKP_BLOB_FAMILY Family;
    BOOLEAN Private;
    BOOLEAN Native;
} NKP_BLOB_TYPE, *PNKP_BLOB_TYPE;
typedef const NKP_BLOB_TYPE *PCNKP_BLOB_TYPE;

static const NKP_BLOB_TYPE NkpBlobTypes[] =
{
    { BCRYPT_PUBLIC_KEY_BLOB, NkpFamilyAny, FALSE, FALSE },
    { BCRYPT_PRIVATE_KEY_BLOB, NkpFamilyAny, TRUE, FALSE },
    { BCRYPT_RSAPUBLIC_BLOB, NkpFamilyRsa, FALSE, TRUE },
    { BCRYPT_RSAPRIVATE_BLOB, NkpFamilyRsa, TRUE, TRUE },
    { BCRYPT_RSAFULLPRIVATE_BLOB, NkpFamilyRsa, TRUE, TRUE },
    { LEGACY_RSAPUBLIC_BLOB, NkpFamilyRsa, FALSE, FALSE },
    { LEGACY_RSAPRIVATE_BLOB, NkpFamilyRsa, TRUE, FALSE },
    { BCRYPT_DSA_PUBLIC_BLOB, NkpFamilyDsa, FALSE, TRUE },
    { BCRYPT_DSA_PRIVATE_BLOB, NkpFamilyDsa, TRUE, TRUE },
    { LEGACY_DSA_PUBLIC_BLOB, NkpFamilyDsa, FALSE, FALSE },
    { LEGACY_DSA_PRIVATE_BLOB, NkpFamilyDsa, TRUE, FALSE },
    { LEGACY_DSA_V2_PUBLIC_BLOB, NkpFamilyDsa, FALSE, TRUE },
    { LEGACY_DSA_V2_PRIVATE_BLOB, NkpFamilyDsa, TRUE, TRUE },
    { BCRYPT_DH_PUBLIC_BLOB, NkpFamilyDh, FALSE, TRUE },
    { BCRYPT_DH_PRIVATE_BLOB, NkpFamilyDh, TRUE, TRUE },
    { L"CAPIDHPUBLICBLOB", NkpFamilyDh, FALSE, FALSE },
    { L"CAPIDHPRIVATEBLOB", NkpFamilyDh, TRUE, FALSE },
    { BCRYPT_ECCPUBLIC_BLOB, NkpFamilyEcc, FALSE, TRUE },
    { BCRYPT_ECCPRIVATE_BLOB, NkpFamilyEcc, TRUE, TRUE },
    { L"ECCFULLPUBLICBLOB", NkpFamilyEcc, FALSE, FALSE },
    { L"ECCFULLPRIVATEBLOB", NkpFamilyEcc, TRUE, FALSE },
    { NCRYPT_PKCS8_PRIVATE_KEY_BLOB, NkpFamilyAny, TRUE, FALSE },
    { NCRYPT_PKCS7_ENVELOPE_BLOB, NkpFamilyAny, TRUE, FALSE },
    { NCRYPT_PROTECTED_KEY_BLOB, NkpFamilyAny, TRUE, FALSE },
    { NCRYPT_OPAQUETRANSPORT_BLOB, NkpFamilyAny, TRUE, FALSE },
};

static
PCNKP_BLOB_TYPE
NkpLookupBlobType(
    _In_ LPCWSTR BlobType)
{
    ULONG Index;

    for (Index = 0; Index < ARRAYSIZE(NkpBlobTypes); Index++)
    {
        if (!wcscmp(NkpBlobTypes[Index].Name, BlobType))
            return &NkpBlobTypes[Index];
    }
    return NULL;
}

LPCWSTR
NkpCanonicalBlobType(
    _In_ LPCWSTR BlobType)
{
    PCNKP_BLOB_TYPE Type = NkpLookupBlobType(BlobType);

    return Type ? Type->Name : NULL;
}

BOOLEAN
NkpIsPrivateBlobType(
    _In_ LPCWSTR BlobType)
{
    PCNKP_BLOB_TYPE Type = NkpLookupBlobType(BlobType);

    return Type ? Type->Private : FALSE;
}

static
NKP_BLOB_FAMILY
NkpFamilyOf(
    _In_ PCNKP_ALGORITHM Algorithm)
{
    switch (Algorithm->TypeId)
    {
        case NKP_TYPE_RSA:
            return NkpFamilyRsa;
        case NKP_TYPE_DSA:
            return NkpFamilyDsa;
        case NKP_TYPE_DH:
            return NkpFamilyDh;
    }
    return NkpFamilyEcc;
}

/* Algorithm named by a BCrypt blob magic */
static
PCNKP_ALGORITHM
NkpAlgorithmFromMagic(
    _In_ ULONG Magic)
{
    switch (Magic)
    {
        case BCRYPT_RSAPUBLIC_MAGIC:
        case BCRYPT_RSAPRIVATE_MAGIC:
        case BCRYPT_RSAFULLPRIVATE_MAGIC:
            return NkpFindAlgorithm(BCRYPT_RSA_ALGORITHM);
        case BCRYPT_DSA_PUBLIC_MAGIC:
        case BCRYPT_DSA_PRIVATE_MAGIC:
        case BCRYPT_DSA_PUBLIC_MAGIC_V2:
        case BCRYPT_DSA_PRIVATE_MAGIC_V2:
            return NkpFindAlgorithm(BCRYPT_DSA_ALGORITHM);
        case BCRYPT_DH_PUBLIC_MAGIC:
        case BCRYPT_DH_PRIVATE_MAGIC:
            return NkpFindAlgorithm(BCRYPT_DH_ALGORITHM);
        case BCRYPT_ECDH_PUBLIC_P256_MAGIC:
        case BCRYPT_ECDH_PRIVATE_P256_MAGIC:
            return NkpFindAlgorithm(BCRYPT_ECDH_P256_ALGORITHM);
        case BCRYPT_ECDH_PUBLIC_P384_MAGIC:
        case BCRYPT_ECDH_PRIVATE_P384_MAGIC:
            return NkpFindAlgorithm(BCRYPT_ECDH_P384_ALGORITHM);
        case BCRYPT_ECDH_PUBLIC_P521_MAGIC:
        case BCRYPT_ECDH_PRIVATE_P521_MAGIC:
            return NkpFindAlgorithm(BCRYPT_ECDH_P521_ALGORITHM);
        case BCRYPT_ECDSA_PUBLIC_P256_MAGIC:
        case BCRYPT_ECDSA_PRIVATE_P256_MAGIC:
            return NkpFindAlgorithm(BCRYPT_ECDSA_P256_ALGORITHM);
        case BCRYPT_ECDSA_PUBLIC_P384_MAGIC:
        case BCRYPT_ECDSA_PRIVATE_P384_MAGIC:
            return NkpFindAlgorithm(BCRYPT_ECDSA_P384_ALGORITHM);
        case BCRYPT_ECDSA_PUBLIC_P521_MAGIC:
        case BCRYPT_ECDSA_PRIVATE_P521_MAGIC:
            return NkpFindAlgorithm(BCRYPT_ECDSA_P521_ALGORITHM);
    }
    return NULL;
}

/* Minimal DER reader */

typedef struct _NKP_DER
{
    const BYTE *Data;
    DWORD Size;
} NKP_DER, *PNKP_DER;

static
BOOLEAN
NkpDerNext(
    _Inout_ PNKP_DER Cursor,
    _In_ BYTE Tag,
    _Out_ PNKP_DER Content)
{
    const BYTE *Data = Cursor->Data;
    DWORD Size = Cursor->Size;
    DWORD Length;
    DWORD Header = 2;
    DWORD Count;

    if (Size < 2 || Data[0] != Tag)
        return FALSE;

    Length = Data[1];
    if (Length & 0x80)
    {
        Count = Length & 0x7F;
        if (!Count || Count > 3 || Size < 2 + Count)
            return FALSE;
        Length = 0;
        while (Count--)
            Length = (Length << 8) | Data[Header++];
    }

    if (Length > Size - Header)
        return FALSE;

    Content->Data = Data + Header;
    Content->Size = Length;
    Cursor->Data = Data + Header + Length;
    Cursor->Size = Size - Header - Length;
    return TRUE;
}

/* INTEGER content without sign padding */
static
BOOLEAN
NkpDerInteger(
    _Inout_ PNKP_DER Cursor,
    _Out_ PNKP_DER Value)
{
    if (!NkpDerNext(Cursor, 0x02, Value))
        return FALSE;
    while (Value->Size > 1 && Value->Data[0] == 0)
    {
        Value->Data++;
        Value->Size--;
    }
    return TRUE;
}

static
BOOLEAN
NkpDerEqual(
    _In_ PNKP_DER Value,
    _In_reads_bytes_(Size) const BYTE *Expected,
    _In_ DWORD Size)
{
    return Value->Size == Size && !memcmp(Value->Data, Expected, Size);
}

/* Object identifiers as DER content */
static const BYTE NkpOidRsa[] = { 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x01 };
static const BYTE NkpOidEcPublicKey[] = { 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x02, 0x01 };
static const BYTE NkpOidP256[] = { 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x03, 0x01, 0x07 };
static const BYTE NkpOidP384[] = { 0x2B, 0x81, 0x04, 0x00, 0x22 };
static const BYTE NkpOidP521[] = { 0x2B, 0x81, 0x04, 0x00, 0x23 };

typedef struct _NKP_PKCS8
{
    BOOLEAN IsRsa;
    DWORD CurveBits;
    NKP_DER PrivateKey;
} NKP_PKCS8, *PNKP_PKCS8;

static
SECURITY_STATUS
NkpParsePkcs8(
    _In_reads_bytes_(Size) PBYTE Blob,
    _In_ DWORD Size,
    _Out_ PNKP_PKCS8 Info)
{
    NKP_DER Cursor = { Blob, Size };
    NKP_DER Outer;
    NKP_DER Version;
    NKP_DER AlgId;
    NKP_DER Oid;
    NKP_DER Param;

    ZeroMemory(Info, sizeof(*Info));

    if (!NkpDerNext(&Cursor, 0x30, &Outer) ||
        !NkpDerInteger(&Outer, &Version) ||
        !NkpDerNext(&Outer, 0x30, &AlgId) ||
        !NkpDerNext(&AlgId, 0x06, &Oid) ||
        !NkpDerNext(&Outer, 0x04, &Info->PrivateKey))
    {
        return NTE_BAD_DATA;
    }

    if (NkpDerEqual(&Oid, NkpOidRsa, sizeof(NkpOidRsa)))
    {
        Info->IsRsa = TRUE;
        return ERROR_SUCCESS;
    }

    if (!NkpDerEqual(&Oid, NkpOidEcPublicKey, sizeof(NkpOidEcPublicKey)) || !NkpDerNext(&AlgId, 0x06, &Param))
        return NTE_NOT_SUPPORTED;

    if (NkpDerEqual(&Param, NkpOidP256, sizeof(NkpOidP256)))
        Info->CurveBits = 256;
    else if (NkpDerEqual(&Param, NkpOidP384, sizeof(NkpOidP384)))
        Info->CurveBits = 384;
    else if (NkpDerEqual(&Param, NkpOidP521, sizeof(NkpOidP521)))
        Info->CurveBits = 521;
    else
        return NTE_NOT_SUPPORTED;

    return ERROR_SUCCESS;
}

static
PCNKP_ALGORITHM
NkpPkcs8Algorithm(
    _In_ PNKP_PKCS8 Info)
{
    if (Info->IsRsa)
        return NkpFindAlgorithm(BCRYPT_RSA_ALGORITHM);

    /* Imported EC keys land as ECDH keys; they still sign through the ECDSA view */
    switch (Info->CurveBits)
    {
        case 256:
            return NkpFindAlgorithm(BCRYPT_ECDH_P256_ALGORITHM);
        case 384:
            return NkpFindAlgorithm(BCRYPT_ECDH_P384_ALGORITHM);
    }
    return NkpFindAlgorithm(BCRYPT_ECDH_P521_ALGORITHM);
}

/* Right aligns a big endian number into a field of fixed size */
static
BOOLEAN
NkpPutNumber(
    _Out_writes_bytes_(Field) PBYTE Out,
    _In_ DWORD Field,
    _In_ PNKP_DER Value)
{
    if (Value->Size > Field)
        return FALSE;
    ZeroMemory(Out, Field - Value->Size);
    memcpy(Out + Field - Value->Size, Value->Data, Value->Size);
    return TRUE;
}

/* RSAPrivateKey to an RSAFULLPRIVATEBLOB */
static
SECURITY_STATUS
NkpRsaFromPkcs8(
    _In_ PNKP_DER PrivateKey,
    _Outptr_result_bytebuffer_(*Size) PBYTE *Blob,
    _Out_ DWORD *Size)
{
    NKP_DER Cursor = *PrivateKey;
    NKP_DER Sequence;
    NKP_DER Fields[9];
    BCRYPT_RSAKEY_BLOB *Header;
    DWORD Modulus;
    DWORD Prime;
    DWORD Total;
    PBYTE Out;
    ULONG Index;

    if (!NkpDerNext(&Cursor, 0x30, &Sequence))
        return NTE_BAD_DATA;

    for (Index = 0; Index < ARRAYSIZE(Fields); Index++)
    {
        if (!NkpDerInteger(&Sequence, &Fields[Index]))
            return NTE_BAD_DATA;
    }

    /* version, n, e, d, p, q, dp, dq, qinv */
    Modulus = Fields[1].Size;
    Prime = max(Fields[4].Size, Fields[5].Size);
    Total = sizeof(*Header) + Fields[2].Size + Modulus + 2 * Prime + 3 * Prime + Modulus;

    Out = NkpAllocZero(Total);
    if (!Out)
        return NTE_NO_MEMORY;

    Header = (BCRYPT_RSAKEY_BLOB *)Out;
    Header->Magic = BCRYPT_RSAFULLPRIVATE_MAGIC;
    Header->BitLength = Modulus * 8;
    Header->cbPublicExp = Fields[2].Size;
    Header->cbModulus = Modulus;
    Header->cbPrime1 = Prime;
    Header->cbPrime2 = Prime;

    Index = sizeof(*Header);
    if (!NkpPutNumber(Out + Index, Fields[2].Size, &Fields[2]))
        goto Bad;
    Index += Fields[2].Size;
    if (!NkpPutNumber(Out + Index, Modulus, &Fields[1]))
        goto Bad;
    Index += Modulus;
    if (!NkpPutNumber(Out + Index, Prime, &Fields[4]) ||
        !NkpPutNumber(Out + Index + Prime, Prime, &Fields[5]) ||
        !NkpPutNumber(Out + Index + 2 * Prime, Prime, &Fields[6]) ||
        !NkpPutNumber(Out + Index + 3 * Prime, Prime, &Fields[7]) ||
        !NkpPutNumber(Out + Index + 4 * Prime, Prime, &Fields[8]))
    {
        goto Bad;
    }
    Index += 5 * Prime;
    if (!NkpPutNumber(Out + Index, Modulus, &Fields[3]))
        goto Bad;

    *Blob = Out;
    *Size = Total;
    return ERROR_SUCCESS;

Bad:
    SecureZeroMemory(Out, Total);
    NkpFree(Out);
    return NTE_BAD_DATA;
}

/* ECPrivateKey to an ECCPRIVATEBLOB; the public point has to be present */
static
SECURITY_STATUS
NkpEccFromPkcs8(
    _In_ PNKP_DER PrivateKey,
    _In_ PCNKP_ALGORITHM Algorithm,
    _Outptr_result_bytebuffer_(*Size) PBYTE *Blob,
    _Out_ DWORD *Size)
{
    NKP_DER Cursor = *PrivateKey;
    NKP_DER Sequence;
    NKP_DER Version;
    NKP_DER Secret;
    NKP_DER Item;
    NKP_DER Bits;
    BCRYPT_ECCKEY_BLOB *Header;
    DWORD Field;
    DWORD Total;
    PBYTE Out;
    BOOLEAN HavePoint = FALSE;

    Field = (Algorithm->MinLength + 7) / 8;

    if (!NkpDerNext(&Cursor, 0x30, &Sequence) ||
        !NkpDerInteger(&Sequence, &Version) ||
        !NkpDerNext(&Sequence, 0x04, &Secret))
    {
        return NTE_BAD_DATA;
    }

    /* Optional [0] parameters come before the [1] public key */
    NkpDerNext(&Sequence, 0xA0, &Item);
    if (NkpDerNext(&Sequence, 0xA1, &Item) && NkpDerNext(&Item, 0x03, &Bits))
        HavePoint = Bits.Size == 2 + 2 * Field && Bits.Data[0] == 0 && Bits.Data[1] == 0x04;

    if (!HavePoint || Secret.Size > Field)
        return NTE_BAD_DATA;

    Total = sizeof(*Header) + 3 * Field;
    Out = NkpAllocZero(Total);
    if (!Out)
        return NTE_NO_MEMORY;

    Header = (BCRYPT_ECCKEY_BLOB *)Out;
    switch (Algorithm->MinLength)
    {
        case 256:
            Header->dwMagic = BCRYPT_ECDH_PRIVATE_P256_MAGIC;
            break;
        case 384:
            Header->dwMagic = BCRYPT_ECDH_PRIVATE_P384_MAGIC;
            break;
        default:
            Header->dwMagic = BCRYPT_ECDH_PRIVATE_P521_MAGIC;
            break;
    }
    if (!wcscmp(Algorithm->Group, NCRYPT_ECDSA_ALGORITHM_GROUP))
        Header->dwMagic = (Header->dwMagic & ~0xFF0000) | ('S' << 16);
    Header->cbKey = Field;

    memcpy(Out + sizeof(*Header), Bits.Data + 2, 2 * Field);
    NkpPutNumber(Out + sizeof(*Header) + 2 * Field, Field, &Secret);

    *Blob = Out;
    *Size = Total;
    return ERROR_SUCCESS;
}

/* PUBLICKEYBLOB with an RSA1 key to RSAPUBLICBLOB */
static
SECURITY_STATUS
NkpRsaFromCapiPublic(
    _In_reads_bytes_(Size) PBYTE Blob,
    _In_ DWORD Size,
    _Outptr_result_bytebuffer_(*OutSize) PBYTE *Out,
    _Out_ DWORD *OutSize)
{
    BLOBHEADER *Capi = (BLOBHEADER *)Blob;
    RSAPUBKEY *RsaKey;
    BCRYPT_RSAKEY_BLOB *Header;
    DWORD Modulus;
    DWORD Exponent;
    DWORD Index;
    PBYTE Result;

    if (Size < sizeof(*Capi) + sizeof(*RsaKey) || Capi->bType != PUBLICKEYBLOB)
        return NTE_BAD_DATA;

    RsaKey = (RSAPUBKEY *)(Capi + 1);
    if (RsaKey->magic != 0x31415352)
        return NTE_BAD_DATA;

    Modulus = RsaKey->bitlen / 8;
    if (!Modulus || Size < sizeof(*Capi) + sizeof(*RsaKey) + Modulus)
        return NTE_BAD_DATA;

    Result = NkpAllocZero(sizeof(*Header) + sizeof(DWORD) + Modulus);
    if (!Result)
        return NTE_NO_MEMORY;

    Header = (BCRYPT_RSAKEY_BLOB *)Result;
    Header->Magic = BCRYPT_RSAPUBLIC_MAGIC;
    Header->BitLength = RsaKey->bitlen;
    Header->cbModulus = Modulus;

    /* Big endian exponent without leading zero bytes */
    Exponent = 0;
    for (Index = 0; Index < sizeof(DWORD); Index++)
    {
        BYTE Byte = (BYTE)(RsaKey->pubexp >> (8 * (sizeof(DWORD) - 1 - Index)));

        if (!Byte && !Exponent && Index < sizeof(DWORD) - 1)
            continue;
        Result[sizeof(*Header) + Exponent++] = Byte;
    }
    Header->cbPublicExp = Exponent;

    for (Index = 0; Index < Modulus; Index++)
        Result[sizeof(*Header) + Exponent + Index] = Blob[sizeof(*Capi) + sizeof(*RsaKey) + Modulus - 1 - Index];

    *Out = Result;
    *OutSize = sizeof(*Header) + Exponent + Modulus;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
NkpAlgorithmFromBlob(
    _In_ LPCWSTR BlobType,
    _In_reads_bytes_(Size) PBYTE Blob,
    _In_ DWORD Size,
    _Out_ PCNKP_ALGORITHM *Algorithm)
{
    PCNKP_BLOB_TYPE Type;
    PCNKP_ALGORITHM Found = NULL;
    NKP_PKCS8 Info;
    SECURITY_STATUS Status;

    Type = NkpLookupBlobType(BlobType);
    if (!Type)
        return NTE_NOT_SUPPORTED;

    if (!wcscmp(BlobType, NCRYPT_PKCS8_PRIVATE_KEY_BLOB))
    {
        Status = NkpParsePkcs8(Blob, Size, &Info);
        if (Status != ERROR_SUCCESS)
            return Status;
        *Algorithm = NkpPkcs8Algorithm(&Info);
        return *Algorithm ? ERROR_SUCCESS : NTE_NOT_SUPPORTED;
    }

    switch (Type->Family)
    {
        case NkpFamilyRsa:
            Found = NkpFindAlgorithm(BCRYPT_RSA_ALGORITHM);
            break;
        case NkpFamilyDsa:
            Found = NkpFindAlgorithm(BCRYPT_DSA_ALGORITHM);
            break;
        case NkpFamilyDh:
            Found = NkpFindAlgorithm(BCRYPT_DH_ALGORITHM);
            break;
        case NkpFamilyEcc:
        case NkpFamilyAny:
            if (Size < sizeof(ULONG))
                return NTE_BAD_DATA;
            Found = NkpAlgorithmFromMagic(*(ULONG *)Blob);
            break;
    }

    if (!Found)
        return Type->Native || Type->Family == NkpFamilyAny ? NTE_BAD_DATA : NTE_NOT_SUPPORTED;

    if (Type->Family != NkpFamilyAny && Type->Family != NkpFamilyOf(Found))
        return NTE_BAD_TYPE;

    *Algorithm = Found;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
NkpImportKeyBlob(
    _Inout_ PNKP_KEY Key,
    _In_ LPCWSTR BlobType,
    _In_reads_bytes_(Size) PBYTE Blob,
    _In_ DWORD Size)
{
    PCNKP_ALGORITHM BlobAlgorithm;
    PCNKP_ALGORITHM Exec;
    BCRYPT_ALG_HANDLE Alg;
    SECURITY_STATUS Status;
    PBYTE Converted = NULL;
    DWORD ConvertedSize = 0;
    LPCWSTR ImportType;
    NKP_PKCS8 Info;
    NTSTATUS NtStatus;
    ULONG Result;
    DWORD Bits;

    Status = NkpAlgorithmFromBlob(BlobType, Blob, Size, &BlobAlgorithm);
    if (Status != ERROR_SUCCESS)
        return Status;

    if (!Key->Algorithm)
        Key->Algorithm = BlobAlgorithm;
    if (NkpFamilyOf(Key->Algorithm) != NkpFamilyOf(BlobAlgorithm))
        return NTE_BAD_TYPE;
    if (!Key->Algorithm->Curve && NkpFamilyOf(Key->Algorithm) == NkpFamilyEcc)
        Key->CurveAlgorithm = BlobAlgorithm;

    Exec = NkpExecAlgorithm(Key);
    ImportType = BlobType;

    if (!wcscmp(BlobType, NCRYPT_PKCS8_PRIVATE_KEY_BLOB))
    {
        Status = NkpParsePkcs8(Blob, Size, &Info);
        if (Status == ERROR_SUCCESS)
        {
            if (Info.IsRsa)
            {
                Status = NkpRsaFromPkcs8(&Info.PrivateKey, &Converted, &ConvertedSize);
                ImportType = BCRYPT_RSAFULLPRIVATE_BLOB;
            }
            else
            {
                Status = NkpEccFromPkcs8(&Info.PrivateKey, Exec, &Converted, &ConvertedSize);
                ImportType = BCRYPT_ECCPRIVATE_BLOB;
            }
        }
        if (Status != ERROR_SUCCESS)
            return Status;
    }
    else if (!wcscmp(BlobType, LEGACY_RSAPUBLIC_BLOB))
    {
        Status = NkpRsaFromCapiPublic(Blob, Size, &Converted, &ConvertedSize);
        if (Status != ERROR_SUCCESS)
            return Status;
        ImportType = BCRYPT_RSAPUBLIC_BLOB;
    }
    else if (!wcscmp(BlobType, BCRYPT_PUBLIC_KEY_BLOB))
    {
        ImportType = Exec->PublicBlob;
    }
    else if (!wcscmp(BlobType, BCRYPT_PRIVATE_KEY_BLOB))
    {
        ImportType = *(ULONG *)Blob == BCRYPT_RSAFULLPRIVATE_MAGIC ? BCRYPT_RSAFULLPRIVATE_BLOB : Exec->PrivateBlob;
    }
    else if (!wcscmp(BlobType, LEGACY_DSA_PUBLIC_BLOB) ||
             !wcscmp(BlobType, LEGACY_DSA_PRIVATE_BLOB) ||
             !wcscmp(BlobType, L"CAPIDHPUBLICBLOB") ||
             !wcscmp(BlobType, L"CAPIDHPRIVATEBLOB") ||
             !wcscmp(BlobType, L"ECCFULLPUBLICBLOB") ||
             !wcscmp(BlobType, L"ECCFULLPRIVATEBLOB"))
    {
        return NTE_NOT_SUPPORTED;
    }

    Status = NkpGetAlgHandle(Exec, &Alg);
    if (Status == ERROR_SUCCESS)
    {
        if (Key->Handle)
        {
            BCryptDestroyKey(Key->Handle);
            Key->Handle = NULL;
        }

        NtStatus = BCryptImportKeyPair(Alg, NULL, ImportType, &Key->Handle,
                                       Converted ? Converted : Blob,
                                       Converted ? ConvertedSize : Size,
                                       0);
        Status = NkpMapStatus(NtStatus);
    }

    if (Converted)
    {
        SecureZeroMemory(Converted, ConvertedSize);
        NkpFree(Converted);
    }

    if (Status != ERROR_SUCCESS)
        return Status;

    if (NT_SUCCESS(BCryptGetProperty(Key->Handle, BCRYPT_KEY_STRENGTH, (PUCHAR)&Bits, sizeof(Bits), &Result, 0)))
        Key->Length = Bits;
    else if (Exec->Curve)
        Key->Length = Exec->MinLength;

    return ERROR_SUCCESS;
}

SECURITY_STATUS
NkpInitializeKeyFromStore(
    _Inout_ PNKP_KEY Key,
    _In_ DWORD TypeId,
    _In_reads_bytes_(PrivateSize) PBYTE PrivateBlob,
    _In_ DWORD PrivateSize)
{
    PCNKP_ALGORITHM Algorithm;
    ULONG Magic;

    Algorithm = NkpFindAlgorithmByType(TypeId);
    if (!Algorithm || PrivateSize < sizeof(Magic))
        return NTE_BAD_KEYSET;

    Key->Algorithm = Algorithm;

    /* A key imported from a public blob is stored as one */
    Magic = *(ULONG *)PrivateBlob;
    switch (Magic)
    {
        case BCRYPT_RSAPUBLIC_MAGIC:
        case BCRYPT_DSA_PUBLIC_MAGIC:
        case BCRYPT_DSA_PUBLIC_MAGIC_V2:
        case BCRYPT_DH_PUBLIC_MAGIC:
        case BCRYPT_ECDH_PUBLIC_P256_MAGIC:
        case BCRYPT_ECDH_PUBLIC_P384_MAGIC:
        case BCRYPT_ECDH_PUBLIC_P521_MAGIC:
        case BCRYPT_ECDSA_PUBLIC_P256_MAGIC:
        case BCRYPT_ECDSA_PUBLIC_P384_MAGIC:
        case BCRYPT_ECDSA_PUBLIC_P521_MAGIC:
            Key->PublicOnly = TRUE;
            return NkpImportKeyBlob(Key, BCRYPT_PUBLIC_KEY_BLOB, PrivateBlob, PrivateSize);
    }

    return NkpImportKeyBlob(Key, BCRYPT_PRIVATE_KEY_BLOB, PrivateBlob, PrivateSize);
}

SECURITY_STATUS
NkpExportPrivateForStorage(
    _In_ PNKP_KEY Key,
    _Outptr_result_bytebuffer_(*Size) PBYTE *Blob,
    _Out_ DWORD *Size)
{
    PCNKP_ALGORITHM Exec = NkpExecAlgorithm(Key);
    LPCWSTR Type = Key->PublicOnly ? Exec->PublicBlob : Exec->PrivateBlob;
    NTSTATUS Status;
    ULONG Length = 0;
    PBYTE Buffer;

    Status = BCryptExportKey(Key->Handle, NULL, Type, NULL, 0, &Length, 0);
    if (!NT_SUCCESS(Status))
        return NkpMapStatus(Status);

    Buffer = NkpAlloc(Length);
    if (!Buffer)
        return NTE_NO_MEMORY;

    Status = BCryptExportKey(Key->Handle, NULL, Type, Buffer, Length, &Length, 0);
    if (!NT_SUCCESS(Status))
    {
        NkpFree(Buffer);
        return NkpMapStatus(Status);
    }

    *Blob = Buffer;
    *Size = Length;
    return ERROR_SUCCESS;
}

/* DER writer */

static
DWORD
NkpDerHeaderSize(
    _In_ DWORD Length)
{
    if (Length < 0x80)
        return 2;
    if (Length < 0x100)
        return 3;
    if (Length < 0x10000)
        return 4;
    return 5;
}

static
PBYTE
NkpDerPutHeader(
    _Out_ PBYTE Out,
    _In_ BYTE Tag,
    _In_ DWORD Length)
{
    *Out++ = Tag;
    if (Length < 0x80)
    {
        *Out++ = (BYTE)Length;
    }
    else if (Length < 0x100)
    {
        *Out++ = 0x81;
        *Out++ = (BYTE)Length;
    }
    else if (Length < 0x10000)
    {
        *Out++ = 0x82;
        *Out++ = (BYTE)(Length >> 8);
        *Out++ = (BYTE)Length;
    }
    else
    {
        *Out++ = 0x83;
        *Out++ = (BYTE)(Length >> 16);
        *Out++ = (BYTE)(Length >> 8);
        *Out++ = (BYTE)Length;
    }
    return Out;
}

/* Size of an INTEGER holding an unsigned big endian number */
static
DWORD
NkpDerIntegerContent(
    _In_reads_bytes_(Size) const BYTE *Number,
    _In_ DWORD Size,
    _Out_ DWORD *Skip,
    _Out_ BOOLEAN *Pad)
{
    DWORD Lead = 0;

    while (Lead + 1 < Size && !Number[Lead])
        Lead++;

    *Skip = Lead;
    *Pad = (Number[Lead] & 0x80) != 0;
    return Size - Lead + (*Pad ? 1 : 0);
}

static
PBYTE
NkpDerPutInteger(
    _Out_ PBYTE Out,
    _In_reads_bytes_(Size) const BYTE *Number,
    _In_ DWORD Size)
{
    DWORD Content;
    DWORD Skip;
    BOOLEAN Pad;

    Content = NkpDerIntegerContent(Number, Size, &Skip, &Pad);
    Out = NkpDerPutHeader(Out, 0x02, Content);
    if (Pad)
        *Out++ = 0;
    memcpy(Out, Number + Skip, Size - Skip);
    return Out + Size - Skip;
}

static
DWORD
NkpDerIntegerSize(
    _In_reads_bytes_(Size) const BYTE *Number,
    _In_ DWORD Size)
{
    DWORD Content;
    DWORD Skip;
    BOOLEAN Pad;

    Content = NkpDerIntegerContent(Number, Size, &Skip, &Pad);
    return NkpDerHeaderSize(Content) + Content;
}

/* Wraps an inner private key into PrivateKeyInfo */
static
SECURITY_STATUS
NkpWrapPrivateKeyInfo(
    _In_reads_bytes_(AlgSize) const BYTE *AlgId,
    _In_ DWORD AlgSize,
    _In_reads_bytes_(InnerSize) const BYTE *Inner,
    _In_ DWORD InnerSize,
    _Out_writes_bytes_to_opt_(OutputSize, *Result) PBYTE Output,
    _In_ DWORD OutputSize,
    _Out_ DWORD *Result)
{
    static const BYTE Version[] = { 0x02, 0x01, 0x00 };
    DWORD Content;
    DWORD Total;
    PBYTE Out;

    Content = sizeof(Version) + AlgSize + NkpDerHeaderSize(InnerSize) + InnerSize;
    Total = NkpDerHeaderSize(Content) + Content;

    *Result = Total;
    if (!Output)
        return ERROR_SUCCESS;
    if (OutputSize < Total)
        return NTE_BUFFER_TOO_SMALL;

    Out = NkpDerPutHeader(Output, 0x30, Content);
    memcpy(Out, Version, sizeof(Version));
    Out += sizeof(Version);
    memcpy(Out, AlgId, AlgSize);
    Out += AlgSize;
    Out = NkpDerPutHeader(Out, 0x04, InnerSize);
    memcpy(Out, Inner, InnerSize);
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
NkpExportRsaPkcs8(
    _In_ PNKP_KEY Key,
    _Out_writes_bytes_to_opt_(OutputSize, *Result) PBYTE Output,
    _In_ DWORD OutputSize,
    _Out_ DWORD *Result)
{
    static const BYTE AlgId[] = { 0x30, 0x0D, 0x06, 0x09, 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x01,
                                  0x05, 0x00 };
    static const BYTE Zero = 0;
    BCRYPT_RSAKEY_BLOB *Header;
    const BYTE *Parts[9];
    DWORD Sizes[9];
    SECURITY_STATUS Status;
    NTSTATUS NtStatus;
    ULONG Length = 0;
    DWORD Content;
    DWORD Inner;
    PBYTE Blob;
    PBYTE Der;
    PBYTE Out;
    PBYTE Cursor;
    ULONG Index;

    NtStatus = BCryptExportKey(Key->Handle, NULL, BCRYPT_RSAFULLPRIVATE_BLOB, NULL, 0, &Length, 0);
    if (!NT_SUCCESS(NtStatus))
        return NkpMapStatus(NtStatus);

    Blob = NkpAlloc(Length);
    if (!Blob)
        return NTE_NO_MEMORY;

    NtStatus = BCryptExportKey(Key->Handle, NULL, BCRYPT_RSAFULLPRIVATE_BLOB, Blob, Length, &Length, 0);
    if (!NT_SUCCESS(NtStatus))
    {
        NkpFree(Blob);
        return NkpMapStatus(NtStatus);
    }

    Header = (BCRYPT_RSAKEY_BLOB *)Blob;
    Cursor = Blob + sizeof(*Header);

    /* version, n, e, d, p, q, dp, dq, qinv */
    Parts[0] = &Zero;
    Sizes[0] = 1;
    Parts[2] = Cursor;
    Sizes[2] = Header->cbPublicExp;
    Cursor += Header->cbPublicExp;
    Parts[1] = Cursor;
    Sizes[1] = Header->cbModulus;
    Cursor += Header->cbModulus;
    Parts[4] = Cursor;
    Sizes[4] = Header->cbPrime1;
    Cursor += Header->cbPrime1;
    Parts[5] = Cursor;
    Sizes[5] = Header->cbPrime2;
    Cursor += Header->cbPrime2;
    Parts[6] = Cursor;
    Sizes[6] = Header->cbPrime1;
    Cursor += Header->cbPrime1;
    Parts[7] = Cursor;
    Sizes[7] = Header->cbPrime2;
    Cursor += Header->cbPrime2;
    Parts[8] = Cursor;
    Sizes[8] = Header->cbPrime1;
    Cursor += Header->cbPrime1;
    Parts[3] = Cursor;
    Sizes[3] = Header->cbModulus;

    Content = 0;
    for (Index = 0; Index < ARRAYSIZE(Parts); Index++)
        Content += NkpDerIntegerSize(Parts[Index], Sizes[Index]);
    Inner = NkpDerHeaderSize(Content) + Content;

    Der = NkpAlloc(Inner);
    if (!Der)
    {
        SecureZeroMemory(Blob, Length);
        NkpFree(Blob);
        return NTE_NO_MEMORY;
    }

    Out = NkpDerPutHeader(Der, 0x30, Content);
    for (Index = 0; Index < ARRAYSIZE(Parts); Index++)
        Out = NkpDerPutInteger(Out, Parts[Index], Sizes[Index]);

    Status = NkpWrapPrivateKeyInfo(AlgId, sizeof(AlgId), Der, Inner, Output, OutputSize, Result);

    SecureZeroMemory(Der, Inner);
    NkpFree(Der);
    SecureZeroMemory(Blob, Length);
    NkpFree(Blob);
    return Status;
}

static
SECURITY_STATUS
NkpExportEccPkcs8(
    _In_ PNKP_KEY Key,
    _Out_writes_bytes_to_opt_(OutputSize, *Result) PBYTE Output,
    _In_ DWORD OutputSize,
    _Out_ DWORD *Result)
{
    PCNKP_ALGORITHM Exec = NkpExecAlgorithm(Key);
    BCRYPT_ECCKEY_BLOB *Header;
    const BYTE *CurveOid;
    BYTE AlgId[32];
    DWORD AlgSize;
    DWORD CurveSize;
    SECURITY_STATUS Status;
    NTSTATUS NtStatus;
    ULONG Length = 0;
    DWORD Field;
    DWORD Content;
    DWORD Point;
    DWORD Inner;
    PBYTE Blob;
    PBYTE Der;
    PBYTE Out;

    switch (Exec->MinLength)
    {
        case 256:
            CurveOid = NkpOidP256;
            CurveSize = sizeof(NkpOidP256);
            break;
        case 384:
            CurveOid = NkpOidP384;
            CurveSize = sizeof(NkpOidP384);
            break;
        case 521:
            CurveOid = NkpOidP521;
            CurveSize = sizeof(NkpOidP521);
            break;
        default:
            return NTE_NOT_SUPPORTED;
    }

    AlgSize = 2 + 2 + sizeof(NkpOidEcPublicKey) + 2 + CurveSize;
    AlgId[0] = 0x30;
    AlgId[1] = (BYTE)(AlgSize - 2);
    AlgId[2] = 0x06;
    AlgId[3] = sizeof(NkpOidEcPublicKey);
    memcpy(&AlgId[4], NkpOidEcPublicKey, sizeof(NkpOidEcPublicKey));
    AlgId[4 + sizeof(NkpOidEcPublicKey)] = 0x06;
    AlgId[5 + sizeof(NkpOidEcPublicKey)] = (BYTE)CurveSize;
    memcpy(&AlgId[6 + sizeof(NkpOidEcPublicKey)], CurveOid, CurveSize);

    NtStatus = BCryptExportKey(Key->Handle, NULL, BCRYPT_ECCPRIVATE_BLOB, NULL, 0, &Length, 0);
    if (!NT_SUCCESS(NtStatus))
        return NkpMapStatus(NtStatus);

    Blob = NkpAlloc(Length);
    if (!Blob)
        return NTE_NO_MEMORY;

    NtStatus = BCryptExportKey(Key->Handle, NULL, BCRYPT_ECCPRIVATE_BLOB, Blob, Length, &Length, 0);
    if (!NT_SUCCESS(NtStatus))
    {
        NkpFree(Blob);
        return NkpMapStatus(NtStatus);
    }

    Header = (BCRYPT_ECCKEY_BLOB *)Blob;
    Field = Header->cbKey;

    /* ECPrivateKey: version 1, the secret, [1] the uncompressed public point */
    Point = 2 + 2 * Field;
    Content = 3 + NkpDerHeaderSize(Field) + Field + NkpDerHeaderSize(NkpDerHeaderSize(Point) + Point) +
              NkpDerHeaderSize(Point) + Point;
    Inner = NkpDerHeaderSize(Content) + Content;

    Der = NkpAlloc(Inner);
    if (!Der)
    {
        SecureZeroMemory(Blob, Length);
        NkpFree(Blob);
        return NTE_NO_MEMORY;
    }

    Out = NkpDerPutHeader(Der, 0x30, Content);
    *Out++ = 0x02;
    *Out++ = 0x01;
    *Out++ = 0x01;
    Out = NkpDerPutHeader(Out, 0x04, Field);
    memcpy(Out, Blob + sizeof(*Header) + 2 * Field, Field);
    Out += Field;
    Out = NkpDerPutHeader(Out, 0xA1, NkpDerHeaderSize(Point) + Point);
    Out = NkpDerPutHeader(Out, 0x03, Point);
    *Out++ = 0;
    *Out++ = 0x04;
    memcpy(Out, Blob + sizeof(*Header), 2 * Field);

    Status = NkpWrapPrivateKeyInfo(AlgId, AlgSize, Der, Inner, Output, OutputSize, Result);

    SecureZeroMemory(Der, Inner);
    NkpFree(Der);
    SecureZeroMemory(Blob, Length);
    NkpFree(Blob);
    return Status;
}

/* RSAPUBLICBLOB or RSAFULLPRIVATEBLOB to the CAPI layout */
static
SECURITY_STATUS
NkpExportRsaCapi(
    _In_ PNKP_KEY Key,
    _In_ BOOLEAN Private,
    _Out_writes_bytes_to_opt_(OutputSize, *Result) PBYTE Output,
    _In_ DWORD OutputSize,
    _Out_ DWORD *Result)
{
    LPCWSTR Type = Private ? BCRYPT_RSAFULLPRIVATE_BLOB : BCRYPT_RSAPUBLIC_BLOB;
    BCRYPT_RSAKEY_BLOB *Header;
    BLOBHEADER *Capi;
    RSAPUBKEY *RsaKey;
    NTSTATUS NtStatus;
    ULONG Length = 0;
    DWORD Modulus;
    DWORD Half;
    DWORD Total;
    DWORD Index;
    PBYTE Source;
    PBYTE Blob;
    PBYTE Out;

    NtStatus = BCryptExportKey(Key->Handle, NULL, Type, NULL, 0, &Length, 0);
    if (!NT_SUCCESS(NtStatus))
        return NkpMapStatus(NtStatus);

    Blob = NkpAlloc(Length);
    if (!Blob)
        return NTE_NO_MEMORY;

    NtStatus = BCryptExportKey(Key->Handle, NULL, Type, Blob, Length, &Length, 0);
    if (!NT_SUCCESS(NtStatus))
    {
        NkpFree(Blob);
        return NkpMapStatus(NtStatus);
    }

    Header = (BCRYPT_RSAKEY_BLOB *)Blob;
    Modulus = (Header->BitLength + 7) / 8;
    Half = (Header->BitLength + 15) / 16;
    Total = sizeof(*Capi) + sizeof(*RsaKey) + Modulus;
    if (Private)
        Total += 5 * Half + Modulus;

    *Result = Total;
    if (!Output)
        goto Done;
    if (OutputSize < Total || Header->cbPublicExp > sizeof(DWORD) || Header->cbModulus > Modulus ||
        (Private && (Header->cbPrime1 > Half || Header->cbPrime2 > Half)))
    {
        NtStatus = OutputSize < Total ? STATUS_BUFFER_TOO_SMALL : STATUS_INVALID_PARAMETER;
        goto Done;
    }

    ZeroMemory(Output, Total);
    Capi = (BLOBHEADER *)Output;
    Capi->bType = Private ? PRIVATEKEYBLOB : PUBLICKEYBLOB;
    Capi->bVersion = CUR_BLOB_VERSION;
    Capi->aiKeyAlg = Key->LegacyKeySpec == AT_SIGNATURE ? CALG_RSA_SIGN : CALG_RSA_KEYX;

    RsaKey = (RSAPUBKEY *)(Capi + 1);
    RsaKey->magic = Private ? 0x32415352 : 0x31415352;
    RsaKey->bitlen = Header->BitLength;
    Source = Blob + sizeof(*Header);
    for (Index = 0; Index < Header->cbPublicExp; Index++)
        RsaKey->pubexp = (RsaKey->pubexp << 8) | Source[Index];
    Source += Header->cbPublicExp;

    /* CAPI numbers are little endian and padded to the field size */
    Out = (PBYTE)(RsaKey + 1);
    for (Index = 0; Index < Header->cbModulus; Index++)
        Out[Index] = Source[Header->cbModulus - 1 - Index];
    Source += Header->cbModulus;
    Out += Modulus;

    if (Private)
    {
        DWORD Sizes[6];
        DWORD Fields[6];
        DWORD Part;

        Sizes[0] = Header->cbPrime1;
        Sizes[1] = Header->cbPrime2;
        Sizes[2] = Header->cbPrime1;
        Sizes[3] = Header->cbPrime2;
        Sizes[4] = Header->cbPrime1;
        Sizes[5] = Header->cbModulus;
        Fields[0] = Fields[1] = Fields[2] = Fields[3] = Fields[4] = Half;
        Fields[5] = Modulus;

        for (Part = 0; Part < ARRAYSIZE(Sizes); Part++)
        {
            for (Index = 0; Index < Sizes[Part]; Index++)
                Out[Index] = Source[Sizes[Part] - 1 - Index];
            Source += Sizes[Part];
            Out += Fields[Part];
        }
    }
    NtStatus = STATUS_SUCCESS;

Done:
    SecureZeroMemory(Blob, Length);
    NkpFree(Blob);
    return NkpMapStatus(NtStatus);
}

/* Effective policy: the archiving bits count only for the handle that created the key */
static
DWORD
NkpEffectiveExportPolicy(
    _In_ PNKP_KEY Key)
{
    DWORD Policy = Key->ExportPolicy;

    if (Key->CreatedHere)
    {
        if (Policy & NCRYPT_ALLOW_ARCHIVING_FLAG)
            Policy |= NCRYPT_ALLOW_EXPORT_FLAG;
        if (Policy & NCRYPT_ALLOW_PLAINTEXT_ARCHIVING_FLAG)
            Policy |= NCRYPT_ALLOW_PLAINTEXT_EXPORT_FLAG;
    }
    return Policy;
}

static
BOOLEAN
NkpHasPkcsAlgOid(
    _In_opt_ NCryptBufferDesc *Parameters)
{
    ULONG Index;

    if (!Parameters || Parameters->ulVersion != NCRYPTBUFFER_VERSION || !Parameters->pBuffers)
        return FALSE;

    for (Index = 0; Index < Parameters->cBuffers; Index++)
    {
        if (Parameters->pBuffers[Index].BufferType == NCRYPTBUFFER_PKCS_ALG_OID &&
            Parameters->pBuffers[Index].pvBuffer)
        {
            return TRUE;
        }
    }
    return FALSE;
}

SECURITY_STATUS
NkpExportKeyBlob(
    _In_ PNKP_KEY Key,
    _In_ LPCWSTR BlobType,
    _In_opt_ NCryptBufferDesc *Parameters,
    _Out_writes_bytes_to_opt_(OutputSize, *Result) PBYTE Output,
    _In_ DWORD OutputSize,
    _Out_ DWORD *Result)
{
    PCNKP_ALGORITHM Exec = NkpExecAlgorithm(Key);
    PCNKP_BLOB_TYPE Type;
    BOOLEAN Pkcs8;
    NTSTATUS NtStatus;
    LPCWSTR Native;
    DWORD Policy;
    ULONG Length = 0;

    Type = NkpLookupBlobType(BlobType);
    if (!Type)
        return NTE_INVALID_PARAMETER;
    if (Type->Family != NkpFamilyAny && Type->Family != NkpFamilyOf(Key->Algorithm))
        return NTE_BAD_TYPE;

    Pkcs8 = !wcscmp(BlobType, NCRYPT_PKCS8_PRIVATE_KEY_BLOB);

    if (!wcscmp(BlobType, NCRYPT_PKCS7_ENVELOPE_BLOB) ||
        !wcscmp(BlobType, NCRYPT_PROTECTED_KEY_BLOB) ||
        !wcscmp(BlobType, NCRYPT_OPAQUETRANSPORT_BLOB))
    {
        return NTE_NOT_SUPPORTED;
    }

    if (Type->Private)
    {
        Policy = NkpEffectiveExportPolicy(Key);
        if (!(Policy & NCRYPT_ALLOW_PLAINTEXT_EXPORT_FLAG))
        {
            if (!Pkcs8 || !(Policy & NCRYPT_ALLOW_EXPORT_FLAG) || !NkpHasPkcsAlgOid(Parameters))
                return NTE_NOT_SUPPORTED;

            /* Password based PKCS8 encryption is not implemented */
            return NTE_NOT_SUPPORTED;
        }
        if (Key->PublicOnly)
            return NTE_BAD_KEY_STATE;
    }

    if (Pkcs8)
    {
        if (NkpFamilyOf(Key->Algorithm) == NkpFamilyRsa)
            return NkpExportRsaPkcs8(Key, Output, OutputSize, Result);
        if (NkpFamilyOf(Key->Algorithm) == NkpFamilyEcc)
            return NkpExportEccPkcs8(Key, Output, OutputSize, Result);
        return NTE_NOT_SUPPORTED;
    }

    if (!wcscmp(BlobType, LEGACY_RSAPUBLIC_BLOB))
        return NkpExportRsaCapi(Key, FALSE, Output, OutputSize, Result);
    if (!wcscmp(BlobType, LEGACY_RSAPRIVATE_BLOB))
        return NkpExportRsaCapi(Key, TRUE, Output, OutputSize, Result);

    if (!wcscmp(BlobType, BCRYPT_PUBLIC_KEY_BLOB))
        Native = Exec->PublicBlob;
    else if (!wcscmp(BlobType, BCRYPT_PRIVATE_KEY_BLOB))
        Native = Exec->PrivateBlob;
    else if (Type->Native)
        Native = BlobType;
    else
        return NTE_NOT_SUPPORTED;

    NtStatus = BCryptExportKey(Key->Handle, NULL, Native, Output, OutputSize, &Length, 0);
    *Result = Length;
    return NkpMapStatus(NtStatus);
}
