/*
 * PROJECT:     ReactOS SSL Protocol Provider
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Handshake transcript hashes
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "ncryptsslp.h"

static
BOOLEAN
NspProtocolKnown(
    _In_ ULONG Protocol)
{
    return (Protocol >= NSP_TLS1_0 && Protocol <= NSP_TLS1_3) || Protocol == 0xFEFF || Protocol == 0xFEFD;
}

static
SECURITY_STATUS
NspNewHash(
    _In_ ULONG Protocol,
    _In_ NSP_HASH_ID Id,
    _Out_ NCRYPT_HASH_HANDLE *Handle)
{
    PNSP_HASH Hash = NspAlloc(sizeof(*Hash));

    if (!Hash)
        return NTE_NO_MEMORY;

    Hash->Header.Size = sizeof(*Hash);
    Hash->Header.Tag = NSP_TAG_HASH;
    Hash->Protocol = Protocol;
    Hash->Id = Id;
    if (Id == NspHashMd5Sha1)
    {
        SymCryptHashInit(SymCryptMd5Algorithm, &Hash->State);
        SymCryptHashInit(SymCryptSha1Algorithm, &Hash->Second);
    }
    else
    {
        SymCryptHashInit(NspHashAlgorithm(Id), &Hash->State);
    }

    *Handle = (NCRYPT_HASH_HANDLE)Hash;
    return ERROR_SUCCESS;
}

/* Digest of everything hashed so far, without disturbing the running state */
SECURITY_STATUS
NspHashValue(
    _In_ PNSP_HASH Hash,
    _Out_writes_bytes_(NSP_MAX_HASH * 2) PBYTE Value,
    _Out_ PULONG Size)
{
    SYMCRYPT_HASH_STATE Copy;

    if (Hash->Id == NspHashMd5Sha1)
    {
        SymCryptHashStateCopy(SymCryptMd5Algorithm, &Hash->State, &Copy);
        SymCryptHashResult(SymCryptMd5Algorithm, &Copy, Value, 16);
        SymCryptHashStateCopy(SymCryptSha1Algorithm, &Hash->Second, &Copy);
        SymCryptHashResult(SymCryptSha1Algorithm, &Copy, Value + 16, 20);
    }
    else
    {
        SymCryptHashStateCopy(NspHashAlgorithm(Hash->Id), &Hash->State, &Copy);
        SymCryptHashResult(NspHashAlgorithm(Hash->Id), &Copy, Value, NspHashSize(Hash->Id));
    }

    SecureZeroMemory(&Copy, sizeof(Copy));
    *Size = NspHashSize(Hash->Id);
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NspCreateHandshakeHash(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Out_ NCRYPT_HASH_HANDLE *phHandshakeHash,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_ DWORD dwFlags)
{
    PCNSP_SUITE Suite = NULL;

    if (dwFlags)
        return NTE_BAD_FLAGS;
    if (!NspProvider(hSslProvider))
        return NTE_INVALID_HANDLE;
    if (!phHandshakeHash)
        return NTE_INVALID_PARAMETER;

    if (dwProtocol >= NSP_TLS1_2 && dwProtocol != 0xFEFF)
    {
        Suite = NspFindSuite(dwProtocol, dwCipherSuite);
        if (!Suite)
            return NTE_NOT_SUPPORTED;
    }
    else if (!NspProtocolKnown(dwProtocol))
    {
        return NTE_NOT_SUPPORTED;
    }

    return NspNewHash(dwProtocol, NspSuitePrf(Suite, dwProtocol), phHandshakeHash);
}

SECURITY_STATUS
WINAPI
NspCreateClientAuthHash(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Out_ NCRYPT_HASH_HANDLE *phHandshakeHash,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_ LPCWSTR pszHashAlgId,
    _In_ DWORD dwFlags)
{
    NSP_HASH_ID Id;

    UNREFERENCED_PARAMETER(dwCipherSuite);

    if (dwFlags)
        return NTE_BAD_FLAGS;
    if (!NspProvider(hSslProvider))
        return NTE_INVALID_HANDLE;
    if (!phHandshakeHash || !NspProtocolKnown(dwProtocol))
        return NTE_INVALID_PARAMETER;

    if (dwProtocol < NSP_TLS1_2 || dwProtocol == 0xFEFF)
    {
        Id = NspHashMd5Sha1;
    }
    else
    {
        Id = NspHashFromName(pszHashAlgId);
        if (Id == NspHashNone)
            return NTE_NOT_SUPPORTED;
    }
    return NspNewHash(dwProtocol, Id, phHandshakeHash);
}

SECURITY_STATUS
WINAPI
NspHashHandshake(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Inout_ NCRYPT_HASH_HANDLE hHandshakeHash,
    _In_reads_bytes_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _In_ DWORD dwFlags)
{
    PNSP_HASH Hash = NspHashObject(hHandshakeHash);

    if (!NspProvider(hSslProvider) || !Hash)
        return NTE_INVALID_HANDLE;
    if (dwFlags)
        return NTE_BAD_FLAGS;
    if (!pbInput && cbInput)
        return NTE_INVALID_PARAMETER;

    if (Hash->Id == NspHashMd5Sha1)
    {
        SymCryptHashAppend(SymCryptMd5Algorithm, &Hash->State, pbInput, cbInput);
        SymCryptHashAppend(SymCryptSha1Algorithm, &Hash->Second, pbInput, cbInput);
    }
    else
    {
        SymCryptHashAppend(NspHashAlgorithm(Hash->Id), &Hash->State, pbInput, cbInput);
    }
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NspDuplicateTranscriptHash(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_HASH_HANDLE hTranscriptHash,
    _Out_ NCRYPT_HASH_HANDLE *phDuplicateHash,
    _In_ DWORD dwFlags)
{
    PNSP_HASH Hash = NspHashObject(hTranscriptHash);
    PNSP_HASH Copy;

    UNREFERENCED_PARAMETER(dwFlags);

    if (!NspProvider(hSslProvider) || !Hash)
        return NTE_INVALID_HANDLE;
    if (!phDuplicateHash)
        return NTE_INVALID_PARAMETER;

    Copy = NspAlloc(sizeof(*Copy));
    if (!Copy)
        return NTE_NO_MEMORY;

    Copy->Header = Hash->Header;
    Copy->Protocol = Hash->Protocol;
    Copy->Id = Hash->Id;
    if (Hash->Id == NspHashMd5Sha1)
    {
        SymCryptHashStateCopy(SymCryptMd5Algorithm, &Hash->State, &Copy->State);
        SymCryptHashStateCopy(SymCryptSha1Algorithm, &Hash->Second, &Copy->Second);
    }
    else
    {
        SymCryptHashStateCopy(NspHashAlgorithm(Hash->Id), &Hash->State, &Copy->State);
    }

    *phDuplicateHash = (NCRYPT_HASH_HANDLE)Copy;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NspComputeSessionHash(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_HASH_HANDLE hHandshakeHash,
    _In_ DWORD dwProtocol,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    PNSP_HASH Hash = NspHashObject(hHandshakeHash);
    BYTE Value[NSP_MAX_HASH * 2];
    ULONG Size;

    if (!NspProvider(hSslProvider) || !Hash)
        return NTE_INVALID_HANDLE;
    if (!NspProtocolKnown(dwProtocol) || !pcbResult)
        return NTE_INVALID_PARAMETER;
    if (dwFlags)
        return NTE_BAD_FLAGS;

    NspHashValue(Hash, Value, &Size);
    *pcbResult = Size;
    if (cbOutput < Size)
    {
        *pcbResult = 0;
        SecureZeroMemory(Value, sizeof(Value));
        return NTE_BUFFER_TOO_SMALL;
    }
    if (pbOutput)
        CopyMemory(pbOutput, Value, Size);
    SecureZeroMemory(Value, sizeof(Value));
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NspComputeClientAuthHash(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hMasterKey,
    _In_ NCRYPT_HASH_HANDLE hHandshakeHash,
    _In_ LPCWSTR pszAlgId,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    PNSP_HASH Hash = NspHashObject(hHandshakeHash);
    BYTE Value[NSP_MAX_HASH * 2];
    ULONG Size;

    UNREFERENCED_PARAMETER(hMasterKey);
    UNREFERENCED_PARAMETER(pszAlgId);

    if (!NspProvider(hSslProvider) || !Hash)
        return NTE_INVALID_HANDLE;
    if (!pcbResult)
        return NTE_INVALID_PARAMETER;
    if (dwFlags)
        return NTE_BAD_FLAGS;
    if (Hash->Protocol == 0x0300)
        return NTE_NOT_SUPPORTED;

    NspHashValue(Hash, Value, &Size);
    *pcbResult = Size;
    if (pbOutput)
    {
        if (cbOutput < Size)
            return NTE_BUFFER_TOO_SMALL;
        CopyMemory(pbOutput, Value, Size);
    }
    SecureZeroMemory(Value, sizeof(Value));
    return ERROR_SUCCESS;
}
