/*
 * PROJECT:     ReactOS CNG Key Storage Router
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     CryptoAPI interop: legacy public blobs and handle translation
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "ncryptp.h"

WINE_DEFAULT_DEBUG_CHANNEL(ncrypt);

/* CryptoAPI public key magics found after the BLOBHEADER */
#define NCP_CAPI_RSA1   0x31415352
#define NCP_CAPI_DSS1   0x31535344
#define NCP_CAPI_DSS3   0x33535344
#define NCP_CAPI_DH3    0x33484400

static const WCHAR NcpLegacyPublicBlob[] = L"PUBLICBLOB";
static const WCHAR NcpCapiRsaBlob[] = L"CAPIPUBLICBLOB";
static const WCHAR NcpCapiDsaBlob[] = L"CAPIDSAPUBLICBLOB";
static const WCHAR NcpCapiDsaV2Blob[] = L"V2CAPIDSAPUBLICBLOB";
static const WCHAR NcpCapiDhBlob[] = L"CAPIDHPUBLICBLOB";

typedef struct _NCP_CAPI_HEADER
{
    BYTE Type;
    BYTE Version;
    WORD Reserved;
    ALG_ID Algorithm;
    DWORD Magic;
    DWORD BitLength;
} NCP_CAPI_HEADER, *PNCP_CAPI_HEADER;

/** Third version DSS and DH public key header, seed included. */
typedef struct _NCP_CAPI_V3_HEADER
{
    BYTE Type;
    BYTE Version;
    WORD Reserved;
    ALG_ID Algorithm;
    DWORD Magic;
    DWORD BitLengthP;
    DWORD BitLengthQ;
    DWORD BitLengthJ;
    DWORD Counter;
    BYTE Seed[20];
} NCP_CAPI_V3_HEADER, *PNCP_CAPI_V3_HEADER;

/** Copies little endian CryptoAPI integers into big endian CNG order. */
static
VOID
NcpCopyReversed(
    _Out_writes_bytes_(Size) PBYTE Target,
    _In_reads_bytes_(Size) const BYTE *Source,
    _In_ SIZE_T Size)
{
    SIZE_T i;

    for (i = 0; i < Size; i++)
        Target[i] = Source[Size - 1 - i];
}

static
SECURITY_STATUS
NcpRsaFromCapi(
    _In_reads_bytes_(Size) const BYTE *Blob,
    _In_ DWORD Size,
    _Outptr_ PBYTE *Output,
    _Out_ DWORD *OutputSize)
{
    const NCP_CAPI_HEADER *Header = (const NCP_CAPI_HEADER *)Blob;
    BCRYPT_RSAKEY_BLOB *Rsa;
    DWORD Exponent;
    DWORD ExponentBytes;
    DWORD ModulusBytes;
    DWORD Total;
    DWORD i;

    if (Size < sizeof(*Header) + sizeof(DWORD) ||
        Header->Type != PUBLICKEYBLOB ||
        Header->Version != 2 ||
        Header->Reserved != 0 ||
        (Header->Algorithm != CALG_RSA_SIGN && Header->Algorithm != CALG_RSA_KEYX) ||
        Header->Magic != NCP_CAPI_RSA1)
    {
        return NTE_BAD_DATA;
    }

    if (Header->BitLength < 256 || Header->BitLength > 16384)
        return NTE_NOT_SUPPORTED;

    ModulusBytes = (Header->BitLength + 7) / 8;
    if (Size < sizeof(*Header) + sizeof(DWORD) + ModulusBytes)
        return NTE_BAD_DATA;

    CopyMemory(&Exponent, Blob + sizeof(*Header), sizeof(Exponent));
    if (Exponent & 0xFF000000)
        ExponentBytes = 4;
    else if (Exponent & 0x00FF0000)
        ExponentBytes = 3;
    else if (Exponent & 0x0000FF00)
        ExponentBytes = 2;
    else
        ExponentBytes = 1;

    Total = sizeof(*Rsa) + ExponentBytes + ModulusBytes;
    Rsa = NcpAllocZero(Total);
    if (!Rsa)
        return NTE_NO_MEMORY;

    Rsa->Magic = BCRYPT_RSAPUBLIC_MAGIC;
    Rsa->BitLength = Header->BitLength;
    Rsa->cbPublicExp = ExponentBytes;
    Rsa->cbModulus = ModulusBytes;
    for (i = 0; i < ExponentBytes; i++)
        ((PBYTE)(Rsa + 1))[ExponentBytes - 1 - i] = (BYTE)(Exponent >> (8 * i));
    NcpCopyReversed((PBYTE)(Rsa + 1) + ExponentBytes, Blob + sizeof(*Header) + sizeof(DWORD), ModulusBytes);

    *Output = (PBYTE)Rsa;
    *OutputSize = Total;
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
NcpDsaFromCapi(
    _In_reads_bytes_(Size) const BYTE *Blob,
    _In_ DWORD Size,
    _Outptr_ PBYTE *Output,
    _Out_ DWORD *OutputSize)
{
    const NCP_CAPI_HEADER *Header = (const NCP_CAPI_HEADER *)Blob;
    const NCP_CAPI_V3_HEADER *Header3 = (const NCP_CAPI_V3_HEADER *)Blob;
    BCRYPT_DSA_KEY_BLOB *Dsa;
    const BYTE *Values;
    const BYTE *Counter;
    const BYTE *Seed;
    DWORD KeyBytes;
    DWORD JBytes = 0;
    DWORD Total;
    PBYTE Target;

    if (!Blob || Size < 8)
        return NTE_INVALID_PARAMETER;
    if (Header->Type != PUBLICKEYBLOB ||
        (Header->Version != 2 && Header->Version != 3) ||
        Header->Algorithm != CALG_DSS_SIGN)
    {
        return NTE_BAD_KEY;
    }

    if (Header->Version == 2)
    {
        if (Size < sizeof(*Header) ||
            Header->Magic != NCP_CAPI_DSS1 ||
            Header->BitLength < 512 || Header->BitLength > 3072 ||
            (Header->BitLength % 64) != 0)
        {
            return NTE_BAD_KEY;
        }

        KeyBytes = Header->BitLength / 8;
        if (Size < 3 * KeyBytes + 60)
            return NTE_BAD_KEY;

        /* p, q, g, y, then the seed structure */
        Values = Blob + sizeof(*Header);
        Counter = Values + 3 * KeyBytes + 20;
        Seed = Counter + sizeof(DWORD);
    }
    else
    {
        if (Size < sizeof(*Header3) ||
            Header3->Magic != NCP_CAPI_DSS3 ||
            Header3->BitLengthP < 512 || Header3->BitLengthP > 3072 ||
            (Header3->BitLengthP % 64) != 0 ||
            Header3->BitLengthQ != 160 ||
            Header3->BitLengthJ > 3072)
        {
            return NTE_BAD_KEY;
        }

        KeyBytes = Header3->BitLengthP / 8;
        JBytes = (Header3->BitLengthJ + 7) / 8;
        if (Size < 3 * KeyBytes + JBytes + 68)
            return NTE_BAD_KEY;

        /* p, q, g, j, y follow the header that carries the seed */
        Values = Blob + sizeof(*Header3);
        Counter = (const BYTE *)&Header3->Counter;
        Seed = Header3->Seed;
    }

    Total = sizeof(*Dsa) + 3 * KeyBytes;
    Dsa = NcpAllocZero(Total);
    if (!Dsa)
        return NTE_NO_MEMORY;

    Dsa->dwMagic = BCRYPT_DSA_PUBLIC_MAGIC;
    Dsa->cbKey = KeyBytes;
    NcpCopyReversed(Dsa->Count, Counter, sizeof(Dsa->Count));
    NcpCopyReversed(Dsa->Seed, Seed, sizeof(Dsa->Seed));
    NcpCopyReversed(Dsa->q, Values + KeyBytes, sizeof(Dsa->q));

    Target = (PBYTE)(Dsa + 1);
    NcpCopyReversed(Target, Values, KeyBytes);
    NcpCopyReversed(Target + KeyBytes, Values + KeyBytes + 20, KeyBytes);
    NcpCopyReversed(Target + 2 * KeyBytes, Values + 2 * KeyBytes + 20 + JBytes, KeyBytes);

    *Output = (PBYTE)Dsa;
    *OutputSize = Total;
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
NcpDhFromCapi(
    _In_reads_bytes_(Size) const BYTE *Blob,
    _In_ DWORD Size,
    _Outptr_ PBYTE *Output,
    _Out_ DWORD *OutputSize)
{
    const NCP_CAPI_V3_HEADER *Header = (const NCP_CAPI_V3_HEADER *)Blob;
    BCRYPT_DH_KEY_BLOB *Dh;
    const BYTE *Values;
    DWORD KeyBytes;
    DWORD QBytes;
    DWORD JBytes;
    DWORD Total;
    PBYTE Target;

    if (!Blob)
        return NTE_INVALID_PARAMETER;

    if (Size < sizeof(*Header) ||
        Header->Type != PUBLICKEYBLOB ||
        Header->Version != 3 ||
        (Header->Algorithm != CALG_DH_SF && Header->Algorithm != CALG_DH_EPHEM) ||
        Header->Magic != NCP_CAPI_DH3 ||
        Header->BitLengthP < 512 || Header->BitLengthP > 4096 ||
        (Header->BitLengthP % 64) != 0 ||
        Header->BitLengthJ > Header->BitLengthP ||
        Header->BitLengthQ > Header->BitLengthP)
    {
        return NTE_BAD_KEY;
    }

    KeyBytes = Header->BitLengthP / 8;
    QBytes = Header->BitLengthQ / 8;
    JBytes = (Header->BitLengthJ + 7) / 8;
    if (Size < 3 * KeyBytes + JBytes + QBytes + sizeof(*Header))
        return NTE_BAD_KEY;

    Total = sizeof(*Dh) + 3 * KeyBytes;
    Dh = NcpAllocZero(Total);
    if (!Dh)
        return NTE_NO_MEMORY;

    Dh->dwMagic = BCRYPT_DH_PUBLIC_MAGIC;
    Dh->cbKey = KeyBytes;

    /* p, q, g, j, y */
    Values = Blob + sizeof(*Header);
    Target = (PBYTE)(Dh + 1);
    NcpCopyReversed(Target, Values, KeyBytes);
    NcpCopyReversed(Target + KeyBytes, Values + KeyBytes + QBytes, KeyBytes);
    NcpCopyReversed(Target + 2 * KeyBytes, Values + 2 * KeyBytes + QBytes + JBytes, KeyBytes);

    *Output = (PBYTE)Dh;
    *OutputSize = Total;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
NcpConvertLegacyPublicBlob(
    _Inout_ LPCWSTR *BlobType,
    _Inout_ PBYTE *Data,
    _Inout_ DWORD *DataSize,
    _Outptr_result_maybenull_ PBYTE *Converted)
{
    LPCWSTR Type = *BlobType;
    PBYTE Output = NULL;
    DWORD OutputSize = 0;
    SECURITY_STATUS Status;
    DWORD Magic;

    *Converted = NULL;

    /* A plain PUBLICBLOB names its algorithm through the magic */
    if (!wcscmp(Type, NcpLegacyPublicBlob))
    {
        if (*DataSize < sizeof(NCP_CAPI_HEADER))
            return NTE_INVALID_PARAMETER;

        Magic = ((PNCP_CAPI_HEADER)*Data)->Magic;
        if (Magic == NCP_CAPI_RSA1)
            Type = NcpCapiRsaBlob;
        else if (Magic == NCP_CAPI_DSS1 || Magic == NCP_CAPI_DSS3)
            Type = NcpCapiDsaBlob;
        else if (Magic == NCP_CAPI_DH3)
            Type = NcpCapiDhBlob;
    }

    if (!wcscmp(Type, NcpCapiRsaBlob))
    {
        Status = NcpRsaFromCapi(*Data, *DataSize, &Output, &OutputSize);
        Type = BCRYPT_RSAPUBLIC_BLOB;
    }
    else if (!wcscmp(Type, NcpCapiDsaBlob) || !wcscmp(Type, NcpCapiDsaV2Blob))
    {
        Status = NcpDsaFromCapi(*Data, *DataSize, &Output, &OutputSize);
        Type = BCRYPT_DSA_PUBLIC_BLOB;
    }
    else if (!wcscmp(Type, NcpCapiDhBlob))
    {
        Status = NcpDhFromCapi(*Data, *DataSize, &Output, &OutputSize);
        Type = BCRYPT_DH_PUBLIC_BLOB;
    }
    else
    {
        *BlobType = Type;
        return ERROR_SUCCESS;
    }

    if (Status != ERROR_SUCCESS)
        return Status;

    *BlobType = Type;
    *Data = Output;
    *DataSize = OutputSize;
    *Converted = Output;
    return ERROR_SUCCESS;
}

/**
 * @brief Reads a string CSP parameter and widens it.
 */
static
SECURITY_STATUS
NcpGetProvString(
    _In_ HCRYPTPROV Provider,
    _In_ DWORD Parameter,
    _Outptr_ LPWSTR *Value)
{
    DWORD Size = 0;
    PBYTE Ansi;
    LPWSTR Wide;

    if (!CryptGetProvParam(Provider, Parameter, NULL, &Size, 0))
        return GetLastError();

    Ansi = NcpAlloc(Size);
    Wide = NcpAlloc((SIZE_T)Size * sizeof(WCHAR));
    if (!Ansi || !Wide)
    {
        NcpFree(Ansi);
        NcpFree(Wide);
        return NTE_NO_MEMORY;
    }

    if (!CryptGetProvParam(Provider, Parameter, Ansi, &Size, 0) ||
        !MultiByteToWideChar(CP_ACP, MB_COMPOSITE, (LPCSTR)Ansi, Size, Wide, Size))
    {
        NcpFree(Ansi);
        NcpFree(Wide);
        return GetLastError();
    }

    NcpFree(Ansi);
    *Value = Wide;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NCryptTranslateHandle(
    _Out_opt_ NCRYPT_PROV_HANDLE *phProvider,
    _Out_ NCRYPT_KEY_HANDLE *phKey,
    _In_ HCRYPTPROV hLegacyProv,
    _In_opt_ HCRYPTKEY hLegacyKey,
    _In_opt_ DWORD dwLegacyKeySpec,
    _In_ DWORD dwFlags)
{
    NCRYPT_PROV_HANDLE Provider = 0;
    NCRYPT_KEY_HANDLE Key = 0;
    LPWSTR ProviderName = NULL;
    LPWSTR Container = NULL;
    DWORD KeysetType = 0;
    DWORD OpenFlags = 0;
    ALG_ID Algorithm = 0;
    DWORD Size;
    SECURITY_STATUS Status;

    TRACE("(%p, %p, 0x%Ix, 0x%Ix, %lu, 0x%lx)\n", phProvider, phKey, hLegacyProv, hLegacyKey, dwLegacyKeySpec,
          dwFlags);

    if (!phKey || !hLegacyProv)
        return NTE_INVALID_PARAMETER;
    if (dwFlags)
        return NTE_BAD_FLAGS;

    /* The software KSP registers the legacy CSP names as aliases */
    Status = NcpGetProvString(hLegacyProv, PP_NAME, &ProviderName);
    if (Status != ERROR_SUCCESS)
        goto Done;

    Size = sizeof(KeysetType);
    if (CryptGetProvParam(hLegacyProv, PP_KEYSET_TYPE, (PBYTE)&KeysetType, &Size, 0) &&
        (KeysetType & CRYPT_MACHINE_KEYSET))
    {
        OpenFlags = NCRYPT_MACHINE_KEY_FLAG;
    }

    Status = NCryptOpenStorageProvider(&Provider, ProviderName, 0);
    if (Status != ERROR_SUCCESS)
        goto Done;

    Status = NcpGetProvString(hLegacyProv, PP_CONTAINER, &Container);
    if (Status != ERROR_SUCCESS)
        goto Done;

    /* Without a key spec, the legacy key's algorithm says which pair is meant */
    if (!dwLegacyKeySpec && hLegacyKey)
    {
        Size = sizeof(Algorithm);
        if (!CryptGetKeyParam(hLegacyKey, KP_ALGID, (PBYTE)&Algorithm, &Size, 0))
        {
            Status = GetLastError();
            goto Done;
        }

        if (Algorithm == CALG_DSS_SIGN || Algorithm == CALG_RSA_SIGN)
            dwLegacyKeySpec = AT_SIGNATURE;
        else if (Algorithm == CALG_RSA_KEYX || Algorithm == CALG_DH_SF || Algorithm == CALG_DH_EPHEM)
            dwLegacyKeySpec = AT_KEYEXCHANGE;
    }

    Status = NCryptOpenKey(Provider, &Key, Container, dwLegacyKeySpec, OpenFlags);
    if (Status != ERROR_SUCCESS)
        goto Done;

    if (phProvider)
    {
        *phProvider = Provider;
        Provider = 0;
    }
    *phKey = Key;

Done:
    NcpFree(ProviderName);
    NcpFree(Container);
    if (Provider)
        NCryptFreeObject(Provider);
    return NcpNormalizeStatus(Status);
}
