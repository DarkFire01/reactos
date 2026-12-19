/*
 * PROJECT:     ReactOS SSL Protocol Provider
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Entry points, objects and the provider function table
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "ncryptsslp.h"

static
SECURITY_STATUS
WINAPI
NspOpenProvider(
    _Out_ NCRYPT_PROV_HANDLE *phSslProvider,
    _In_opt_ LPCWSTR pszProviderName,
    _In_ DWORD dwFlags);

static
SECURITY_STATUS
WINAPI
NspFreeBuffer(
    _In_ PVOID pvInput);

static
SECURITY_STATUS
WINAPI
NspFreeObject(
    _In_ NCRYPT_HANDLE hObject,
    _In_ DWORD dwFlags);

static
SECURITY_STATUS
WINAPI
NspCombineKeys(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ USHORT wGroup,
    _In_ NCRYPT_KEY_HANDLE hFirstKey,
    _In_ NCRYPT_KEY_HANDLE hSecondKey,
    _Out_ NCRYPT_KEY_HANDLE *phCombinedKey,
    _In_ DWORD dwFlags);

static NCRYPT_SSL_FUNCTION_TABLE NspFunctionTable =
{
    { 8, 0 },
    NspComputeClientAuthHash,
    NspComputeEapKeyBlock,
    NspComputeFinishedHash,
    NspCreateEphemeralKey,
    NspCreateHandshakeHash,
    NspDecryptPacket,
    NspEncryptPacket,
    NspEnumCipherSuites,
    NspExportKey,
    NspFreeBuffer,
    NspFreeObject,
    NspGenerateMasterKey,
    NspGenerateSessionKeys,
    NspGetKeyProperty,
    NspGetProviderProperty,
    NspHashHandshake,
    NspImportMasterKey,
    NspImportKey,
    NspLookupCipherSuiteInfo,
    NspOpenPrivateKey,
    NspOpenProvider,
    NspSignHash,
    NspVerifySignature,
    NspLookupCipherLengths,
    NspCreateClientAuthHash,
    NspGetCipherSuitePRFHashAlgorithm,
    NspComputeSessionHash,
    NspGeneratePreMasterKey,
    NspEnumEccCurves,
    NspExportKeyingMaterial,
    NspExtractEarlyKey,
    NspExtractHandshakeKey,
    NspExtractMasterKey,
    NspExpandTrafficKeys,
    NspExpandWriteKey,
    NspExpandExporterMasterKey,
    NspEnumCipherSuitesEx,
    NspExpandResumptionMasterKey,
    NspDuplicateTranscriptHash,
    NspExpandBinderKey,
    NspExpandPreSharedKey,
    NspExpandNextGenTrafficKey,
    NspDeriveSessionTicketKey,
    NspGetSessionTicketProtectionHeaderSize,
    NspProtectSessionTicket,
    NspUnprotectSessionTicket,
    NspCombineKeys,
    NspEnumGroups,
};

_Ret_maybenull_
PVOID
NspAlloc(
    _In_ SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

VOID
NspFree(
    _In_opt_ PVOID Buffer)
{
    if (Buffer)
        HeapFree(GetProcessHeap(), 0, Buffer);
}

VOID
NspFreeSecure(
    _In_opt_ PVOID Buffer,
    _In_ SIZE_T Size)
{
    if (!Buffer)
        return;
    SecureZeroMemory(Buffer, Size);
    HeapFree(GetProcessHeap(), 0, Buffer);
}

static
PNSP_HEADER
NspObject(
    _In_ ULONG_PTR Handle,
    _In_ ULONG Tag,
    _In_ ULONG MinSize)
{
    PNSP_HEADER Header = (PNSP_HEADER)Handle;

    if (!Header || Header->Tag != Tag || Header->Size < MinSize)
        return NULL;
    return Header;
}

PNSP_PROVIDER
NspProvider(
    _In_ NCRYPT_PROV_HANDLE Handle)
{
    return (PNSP_PROVIDER)NspObject(Handle, NSP_TAG_PROVIDER, sizeof(NSP_PROVIDER));
}

PNSP_KEY
NspKey(
    _In_ NCRYPT_KEY_HANDLE Handle)
{
    return (PNSP_KEY)NspObject(Handle, NSP_TAG_KEY, sizeof(NSP_KEY));
}

PNSP_HASH
NspHashObject(
    _In_ NCRYPT_HASH_HANDLE Handle)
{
    return (PNSP_HASH)NspObject(Handle, NSP_TAG_HASH, sizeof(NSP_HASH));
}

_Ret_maybenull_
PNSP_KEY
NspNewKey(
    _In_ NSP_KEY_KIND Kind,
    _In_ ULONG Protocol,
    _In_opt_ PCNSP_SUITE Suite)
{
    PNSP_KEY Key = NspAlloc(sizeof(*Key));

    if (!Key)
        return NULL;
    Key->Header.Size = sizeof(*Key);
    Key->Header.Tag = NSP_TAG_KEY;
    Key->Kind = Kind;
    Key->Protocol = Protocol;
    Key->Suite = Suite;
    return Key;
}

VOID
NspDeleteKey(
    _In_ PNSP_KEY Key)
{
    if (Key->Ecc)
        SymCryptEckeyFree(Key->Ecc);
    if (Key->Rsa)
        SymCryptRsakeyFree(Key->Rsa);
    if (Key->Kind == NspKeyPrivate)
        NspPrivateClose(&Key->Private);
    NspRecordFree(Key);
    Key->Header.Tag = 0;
    NspFreeSecure(Key, sizeof(*Key));
}

static
SECURITY_STATUS
WINAPI
NspOpenProvider(
    _Out_ NCRYPT_PROV_HANDLE *phSslProvider,
    _In_opt_ LPCWSTR pszProviderName,
    _In_ DWORD dwFlags)
{
    PNSP_PROVIDER Provider;

    UNREFERENCED_PARAMETER(pszProviderName);

    if (!phSslProvider)
        return NTE_INVALID_PARAMETER;
    if (dwFlags & ~1)
        return NTE_BAD_FLAGS;

    Provider = NspAlloc(sizeof(*Provider));
    if (!Provider)
        return NTE_NO_MEMORY;

    Provider->Header.Size = sizeof(*Provider);
    Provider->Header.Tag = NSP_TAG_PROVIDER;
    Provider->Flags = dwFlags;
    *phSslProvider = (NCRYPT_PROV_HANDLE)Provider;
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
WINAPI
NspFreeBuffer(
    _In_ PVOID pvInput)
{
    if (!pvInput)
        return NTE_INVALID_PARAMETER;
    NspFree(pvInput);
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
WINAPI
NspFreeObject(
    _In_ NCRYPT_HANDLE hObject,
    _In_ DWORD dwFlags)
{
    PNSP_HEADER Header = (PNSP_HEADER)hObject;
    PNSP_KEY Key;
    PNSP_HASH Hash;

    if (dwFlags)
        return NTE_BAD_FLAGS;
    if (!Header)
        return NTE_INVALID_HANDLE;

    Key = NspKey(hObject);
    if (Key)
    {
        NspDeleteKey(Key);
        return ERROR_SUCCESS;
    }

    Hash = NspHashObject(hObject);
    if (Hash)
    {
        Hash->Header.Tag = 0;
        NspFreeSecure(Hash, sizeof(*Hash));
        return ERROR_SUCCESS;
    }

    if (NspProvider(hObject))
    {
        Header->Tag = 0;
        NspFree(Header);
        return ERROR_SUCCESS;
    }

    return NTE_INVALID_HANDLE;
}

/* Hybrid and post-quantum groups are not provided */
static
SECURITY_STATUS
WINAPI
NspCombineKeys(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ USHORT wGroup,
    _In_ NCRYPT_KEY_HANDLE hFirstKey,
    _In_ NCRYPT_KEY_HANDLE hSecondKey,
    _Out_ NCRYPT_KEY_HANDLE *phCombinedKey,
    _In_ DWORD dwFlags)
{
    UNREFERENCED_PARAMETER(wGroup);
    UNREFERENCED_PARAMETER(hFirstKey);
    UNREFERENCED_PARAMETER(hSecondKey);
    UNREFERENCED_PARAMETER(dwFlags);

    if (!NspProvider(hSslProvider))
        return NTE_INVALID_HANDLE;
    if (phCombinedKey)
        *phCombinedKey = 0;
    return NTE_NOT_SUPPORTED;
}

NTSTATUS
WINAPI
GetSChannelInterface(
    _In_ LPCWSTR pszProviderName,
    _Out_ NCRYPT_SSL_FUNCTION_TABLE **ppFunctionTable,
    _In_ ULONG dwFlags)
{
    UNREFERENCED_PARAMETER(pszProviderName);
    UNREFERENCED_PARAMETER(dwFlags);

    *ppFunctionTable = &NspFunctionTable;
    return STATUS_SUCCESS;
}

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE hInstance,
    _In_ DWORD dwReason,
    _In_ PVOID pvReserved)
{
    switch (dwReason)
    {
        case DLL_PROCESS_ATTACH:
            DisableThreadLibraryCalls(hInstance);
            SymCryptInit();
            break;

        case DLL_PROCESS_DETACH:
            if (!pvReserved)
                NspCurvesFree();
            break;
    }
    return TRUE;
}
