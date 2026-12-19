/*
 * PROJECT:     ReactOS CNG Key Storage Router
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     SSL protocol provider interface (Ssl* exports)
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "ncryptp.h"

WINE_DEFAULT_DEBUG_CHANNEL(ncrypt);

static
PNCP_SSL_PROVIDER
SslpProvider(
    _In_ NCRYPT_PROV_HANDLE Handle)
{
    PNCP_SSL_PROVIDER Provider = (PNCP_SSL_PROVIDER)Handle;

    if (!Provider || Provider->Size < sizeof(*Provider) || Provider->Magic != NCP_SSL_PROVIDER_MAGIC)
        return NULL;
    if (Provider->Closed)
        return NULL;
    return Provider;
}

static
PNCP_SSL_OBJECT
SslpObject(
    _In_ NCRYPT_HANDLE Handle,
    _In_ ULONG Magic)
{
    PNCP_SSL_OBJECT Object = (PNCP_SSL_OBJECT)Handle;

    if (!Object || Object->Size < sizeof(*Object) || Object->Magic != Magic)
        return NULL;
    return Object;
}

#define SslpKey(h)  SslpObject((NCRYPT_HANDLE)(h), NCP_SSL_KEY_MAGIC)
#define SslpHash(h) SslpObject((NCRYPT_HANDLE)(h), NCP_SSL_HASH_MAGIC)

/** Provider handle carried by an optional key, or zero. */
#define SslpInner(o) ((o) ? (o)->Handle : 0)

static
BOOLEAN
SslpHasVersion(
    _In_ PNCP_SSL_PROVIDER Provider,
    _In_ USHORT Major)
{
    return Provider->Table.Version.MajorVersion >= Major;
}

/**
 * @brief Drops one reference; the last one after close frees the provider.
 */
static
LONG
SslpDereference(
    _In_ PNCP_SSL_PROVIDER Provider,
    _In_ BOOLEAN Close)
{
    LONG Remaining;

    if (Close)
        Provider->Closed = TRUE;

    Remaining = InterlockedDecrement(&Provider->References);
    if (Remaining <= 0 && Provider->Closed)
    {
        if (Provider->Table.FreeObject)
            Provider->Table.FreeObject(Provider->Handle, 0);
        NcpUnloadProvider(Provider->Image);
        SecureZeroMemory(Provider, Provider->Size);
        NcpFree(Provider);
    }

    return Remaining;
}

static
_Ret_maybenull_
PNCP_SSL_OBJECT
SslpNewObject(VOID)
{
    return NcpAllocZero(sizeof(NCP_SSL_OBJECT));
}

/**
 * @brief Finishes a wrapper around a handle the provider just created.
 */
static
VOID
SslpBindObject(
    _Inout_ PNCP_SSL_OBJECT Object,
    _In_ ULONG Magic,
    _In_ PNCP_SSL_PROVIDER Provider)
{
    Object->Size = sizeof(*Object);
    Object->Magic = Magic;
    Object->Owned = TRUE;
    Object->Provider = Provider;
    InterlockedIncrement(&Provider->References);
}

static
VOID
SslpReleaseBuffer(
    _In_ PVOID Owner,
    _In_ PVOID Buffer)
{
    PNCP_SSL_PROVIDER Provider = Owner;

    if (Provider->Table.FreeBuffer)
        Provider->Table.FreeBuffer(Buffer);
    SslpDereference(Provider, FALSE);
}

/**
 * @brief Remembers which provider allocated a buffer so SslFreeBuffer can route it.
 */
static
SECURITY_STATUS
SslpTrack(
    _In_ PNCP_SSL_PROVIDER Provider,
    _In_opt_ PVOID Buffer)
{
    if (!Buffer)
        return ERROR_SUCCESS;

    InterlockedIncrement(&Provider->References);
    if (!NT_SUCCESS(NcpTrackBuffer(Provider, Buffer, SslpReleaseBuffer)))
    {
        InterlockedDecrement(&Provider->References);
        return NTE_NO_MEMORY;
    }
    return ERROR_SUCCESS;
}

VOID
NcpSslInitialize(VOID)
{
}

VOID
NcpSslUninitialize(VOID)
{
}

SECURITY_STATUS
WINAPI
SslOpenProvider(
    _Out_ NCRYPT_PROV_HANDLE *phSslProvider,
    _In_opt_ LPCWSTR pszProviderName,
    _In_ DWORD dwFlags)
{
    PCRYPT_PROVIDER_REFS Refs = NULL;
    ULONG cbRefs = 0;
    PNCP_SSL_PROVIDER Provider = NULL;
    LPCWSTR Name = pszProviderName ? pszProviderName : MS_SCHANNEL_PROVIDER;
    NTSTATUS Status;

    if (!phSslProvider || dwFlags)
        return NcpNormalizeStatus(STATUS_INVALID_PARAMETER);

    Status = BCryptResolveProviders(NULL, NCRYPT_SCHANNEL_INTERFACE, NULL, Name, CRYPT_UM, 0, &cbRefs, &Refs);
    if (!NT_SUCCESS(Status))
        goto Done;

    Provider = NcpAllocZero(sizeof(*Provider));
    if (!Provider)
    {
        Status = STATUS_NO_MEMORY;
        goto Done;
    }

    Status = NcpLoadProvider(Refs->rgpProviders[0], Name, &Provider->Table, sizeof(Provider->Table), &Provider->Image);
    if (!NT_SUCCESS(Status))
        goto Done;

    if (!Provider->Table.OpenProvider)
    {
        Status = STATUS_ENTRYPOINT_NOT_FOUND;
        goto Done;
    }

    Status = Provider->Table.OpenProvider(&Provider->Handle, Name, 0);
    if (Status < 0)
        goto Done;

    Provider->Size = sizeof(*Provider);
    Provider->Magic = NCP_SSL_PROVIDER_MAGIC;
    Provider->References = 1;
    *phSslProvider = (NCRYPT_PROV_HANDLE)Provider;
    Provider = NULL;
    Status = STATUS_SUCCESS;

Done:
    if (Refs)
        BCryptFreeBuffer(Refs);
    if (Provider)
    {
        NcpUnloadProvider(Provider->Image);
        NcpFree(Provider);
    }
    return NcpNormalizeStatus(Status);
}

SECURITY_STATUS
WINAPI
SslEnumProtocolProviders(
    _Out_ DWORD *pdwProviderCount,
    _Outptr_ NCryptProviderName **ppProviderList,
    _In_ DWORD dwFlags)
{
    PCRYPT_PROVIDER_REFS Refs = NULL;
    ULONG cbRefs = 0;
    NTSTATUS Status;
    ULONG i;
    ULONG j;
    ULONG Count = 0;
    SIZE_T Strings = 0;
    NCryptProviderName *List;
    PBYTE Cursor;
    SIZE_T Bytes;

    if (!pdwProviderCount || !ppProviderList)
        return NTE_INVALID_PARAMETER;
    if (dwFlags)
        return NTE_BAD_FLAGS;

    *pdwProviderCount = 0;
    *ppProviderList = NULL;

    Status = BCryptResolveProviders(NULL, NCRYPT_SCHANNEL_INTERFACE, NULL, NULL, CRYPT_UM,
                                    CRYPT_ALL_FUNCTIONS | CRYPT_ALL_PROVIDERS, &cbRefs, &Refs);
    if (!NT_SUCCESS(Status))
        return NcpNormalizeStatus(Status);

    /* Every function lists its providers; keep each name once */
    for (i = 0; i < Refs->cProviders; i++)
    {
        for (j = 0; j < i; j++)
        {
            if (!wcscmp(Refs->rgpProviders[i]->pszProvider, Refs->rgpProviders[j]->pszProvider))
                break;
        }
        if (j == i)
        {
            Count++;
            Strings += (wcslen(Refs->rgpProviders[i]->pszProvider) + 1) * sizeof(WCHAR);
        }
    }

    List = NcpAlloc(Count * sizeof(*List) + Strings);
    if (!List)
    {
        BCryptFreeBuffer(Refs);
        return NTE_NO_MEMORY;
    }

    Cursor = (PBYTE)(List + Count);
    Count = 0;
    for (i = 0; i < Refs->cProviders; i++)
    {
        for (j = 0; j < i; j++)
        {
            if (!wcscmp(Refs->rgpProviders[i]->pszProvider, Refs->rgpProviders[j]->pszProvider))
                break;
        }
        if (j != i)
            continue;

        Bytes = (wcslen(Refs->rgpProviders[i]->pszProvider) + 1) * sizeof(WCHAR);
        List[Count].pszName = (LPWSTR)Cursor;
        List[Count].pszComment = NULL;
        CopyMemory(Cursor, Refs->rgpProviders[i]->pszProvider, Bytes);
        Cursor += Bytes;
        Count++;
    }

    BCryptFreeBuffer(Refs);
    *pdwProviderCount = Count;
    *ppProviderList = List;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
SslIncrementProviderReferenceCount(
    _In_ NCRYPT_PROV_HANDLE hSslProvider)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);

    if (!Provider)
        return STATUS_INVALID_HANDLE;

    InterlockedIncrement(&Provider->References);
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
SslDecrementProviderReferenceCount(
    _In_ NCRYPT_PROV_HANDLE hSslProvider)
{
    PNCP_SSL_PROVIDER Provider = (PNCP_SSL_PROVIDER)hSslProvider;

    if (!Provider || Provider->Size < sizeof(*Provider) || Provider->Magic != NCP_SSL_PROVIDER_MAGIC)
        return STATUS_INVALID_HANDLE;

    SslpDereference(Provider, FALSE);
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
SslFreeObject(
    _In_ NCRYPT_HANDLE hObject,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_OBJECT Object = (PNCP_SSL_OBJECT)hObject;
    PNCP_SSL_PROVIDER Provider;
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(dwFlags);

    if (!Object)
        return NTE_INVALID_HANDLE;

    if (Object->Magic == NCP_SSL_PROVIDER_MAGIC)
    {
        Provider = SslpProvider(hObject);
        if (!Provider)
            return NTE_INVALID_HANDLE;
        SslpDereference(Provider, TRUE);
        return ERROR_SUCCESS;
    }

    if ((Object->Magic != NCP_SSL_KEY_MAGIC && Object->Magic != NCP_SSL_HASH_MAGIC) ||
        Object->Size < sizeof(*Object))
    {
        return NTE_INVALID_HANDLE;
    }

    Provider = Object->Provider;
    Status = Provider->Table.FreeObject(Object->Handle, 0);
    SecureZeroMemory(Object, Object->Size);
    NcpFree(Object);
    SslpDereference(Provider, FALSE);
    return NcpNormalizeStatus(Status);
}

SECURITY_STATUS
WINAPI
SslFreeBuffer(
    _In_ PVOID pvInput)
{
    if (!pvInput)
        return ERROR_SUCCESS;

    if (!NcpReleaseTrackedBuffer(pvInput))
        NcpFree(pvInput);
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
SslEnumCipherSuites(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_opt_ NCRYPT_KEY_HANDLE hPrivateKey,
    _Outptr_ NCRYPT_SSL_CIPHER_SUITE **ppCipherSuite,
    _Inout_ PVOID *ppEnumState,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Key = NULL;
    BOOLEAN FirstCall;
    SECURITY_STATUS Status;

    if (!Provider)
        return NTE_INVALID_HANDLE;
    if (hPrivateKey && !(Key = SslpKey(hPrivateKey)))
        return NTE_INVALID_HANDLE;
    if (!ppCipherSuite || !ppEnumState)
        return NTE_INVALID_PARAMETER;

    FirstCall = (*ppEnumState == NULL);
    Status = Provider->Table.EnumCipherSuites(Provider->Handle, SslpInner(Key), ppCipherSuite, ppEnumState, dwFlags);
    if (Status < 0)
        return NcpNormalizeStatus(Status);

    /* The enumeration state is a provider buffer too */
    if (FirstCall)
        SslpTrack(Provider, *ppEnumState);
    return SslpTrack(Provider, *ppCipherSuite);
}

SECURITY_STATUS
WINAPI
SslEnumCipherSuitesEx(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_opt_ NCRYPT_KEY_HANDLE hPrivateKey,
    _Outptr_ PVOID *ppCipherSuite,
    _Inout_ PVOID *ppEnumState,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Key = NULL;
    BOOLEAN FirstCall;
    SECURITY_STATUS Status;

    if (!Provider)
        return NTE_INVALID_HANDLE;
    if (!SslpHasVersion(Provider, 4))
        return NTE_NOT_SUPPORTED;
    if (hPrivateKey && !(Key = SslpKey(hPrivateKey)))
        return NTE_INVALID_HANDLE;
    if (!ppCipherSuite || !ppEnumState)
        return NTE_INVALID_PARAMETER;

    FirstCall = (*ppEnumState == NULL);
    Status = Provider->Table.EnumCipherSuitesEx(Provider->Handle, SslpInner(Key), ppCipherSuite, ppEnumState, dwFlags);
    if (Status < 0)
        return NcpNormalizeStatus(Status);

    if (FirstCall)
        SslpTrack(Provider, *ppEnumState);
    return SslpTrack(Provider, *ppCipherSuite);
}

SECURITY_STATUS
WINAPI
SslEnumEccCurves(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Out_ DWORD *pEccCurveCount,
    _Outptr_ NCRYPT_SSL_ECC_CURVE **ppEccCurve,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    SECURITY_STATUS Status;

    if (!Provider)
        return NTE_INVALID_HANDLE;
    if (!pEccCurveCount || !ppEccCurve)
        return NTE_INVALID_PARAMETER;

    *pEccCurveCount = 0;
    *ppEccCurve = NULL;
    if (!SslpHasVersion(Provider, 3) || !Provider->Table.EnumEccCurves)
        return NTE_NOT_SUPPORTED;

    Status = Provider->Table.EnumEccCurves(Provider->Handle, pEccCurveCount, ppEccCurve, dwFlags);
    if (Status < 0)
        return NcpNormalizeStatus(Status);
    return SslpTrack(Provider, *ppEccCurve);
}

SECURITY_STATUS
WINAPI
SslEnumGroups(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Out_ DWORD *pdwGroupCount,
    _Outptr_ PVOID *ppGroups,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);

    if (!Provider)
        return NTE_INVALID_HANDLE;
    if (!SslpHasVersion(Provider, 8) || !Provider->Table.EnumGroups)
        return NTE_NOT_SUPPORTED;

    return NcpNormalizeStatus(Provider->Table.EnumGroups(Provider->Handle, pdwGroupCount, ppGroups, dwFlags));
}

SECURITY_STATUS
WINAPI
SslGetProviderProperty(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ LPCWSTR pszProperty,
    _Outptr_ PBYTE *ppbOutput,
    _Out_ DWORD *pcbOutput,
    _Inout_opt_ PVOID *ppEnumState,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PVOID State = NULL;
    SECURITY_STATUS Status;

    if (!Provider)
        return NTE_INVALID_HANDLE;
    if (!pszProperty || wcslen(pszProperty) > NCRYPT_SSL_MAX_NAME_SIZE || !ppbOutput || !pcbOutput)
        return NTE_INVALID_PARAMETER;

    if (ppEnumState)
        State = *ppEnumState;

    Status = Provider->Table.GetProviderProperty(Provider->Handle, pszProperty, ppbOutput, pcbOutput, &State, dwFlags);
    if (Status < 0)
        return NcpNormalizeStatus(Status);

    if (ppEnumState)
    {
        if (!*ppEnumState)
            SslpTrack(Provider, State);
        else if (State != *ppEnumState)
            return NTE_INTERNAL_ERROR;
        *ppEnumState = State;
    }
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
SslGetKeyProperty(
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_ LPCWSTR pszProperty,
    _Outptr_ PBYTE *ppbOutput,
    _Out_ DWORD *pcbOutput,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_OBJECT Key = SslpKey(hKey);

    if (!Key)
        return NTE_INVALID_HANDLE;
    if (!pszProperty || wcslen(pszProperty) > NCRYPT_SSL_MAX_NAME_SIZE || !ppbOutput || !pcbOutput)
        return NTE_INVALID_PARAMETER;

    return NcpNormalizeStatus(Key->Provider->Table.GetKeyProperty(Key->Handle, pszProperty, ppbOutput, pcbOutput, dwFlags));
}

SECURITY_STATUS
WINAPI
SslLookupCipherSuiteInfo(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_ DWORD dwKeyType,
    _Out_ NCRYPT_SSL_CIPHER_SUITE *pCipherSuite,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);

    if (!Provider)
        return NTE_INVALID_HANDLE;

    return NcpNormalizeStatus(Provider->Table.LookupCipherSuiteInfo(Provider->Handle, dwProtocol, dwCipherSuite,
                                                                    dwKeyType, pCipherSuite, dwFlags));
}

SECURITY_STATUS
WINAPI
SslLookupCipherLengths(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_ DWORD dwKeyType,
    _Out_writes_bytes_(cbCipherLengths) NCRYPT_SSL_CIPHER_LENGTHS *pCipherLengths,
    _In_ DWORD cbCipherLengths,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);

    if (!Provider)
        return NTE_INVALID_HANDLE;
    if (!pCipherLengths || cbCipherLengths < FIELD_OFFSET(NCRYPT_SSL_CIPHER_LENGTHS, dwMinPaddingLen))
        return NTE_INVALID_PARAMETER;
    if (!SslpHasVersion(Provider, 2))
        return NTE_NOT_SUPPORTED;

    return NcpNormalizeStatus(Provider->Table.LookupCipherLengths(Provider->Handle, dwProtocol, dwCipherSuite,
                                                                  dwKeyType, pCipherLengths, cbCipherLengths, dwFlags));
}

SECURITY_STATUS
WINAPI
SslGetCipherSuitePRFHashAlgorithm(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_ DWORD dwKeyType,
    _Out_writes_(NCRYPT_SSL_MAX_NAME_SIZE) LPWSTR szPRFHash,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);

    if (!Provider)
        return NTE_INVALID_HANDLE;
    if (!szPRFHash)
        return NTE_INVALID_PARAMETER;
    if (!SslpHasVersion(Provider, 2))
        return NTE_NOT_SUPPORTED;

    return NcpNormalizeStatus(Provider->Table.GetCipherSuitePRFHashAlgorithm(Provider->Handle, dwProtocol, dwCipherSuite,
                                                                             dwKeyType, szPRFHash, dwFlags));
}

SECURITY_STATUS
WINAPI
SslOpenPrivateKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Out_ NCRYPT_KEY_HANDLE *phPrivateKey,
    _In_ PCCERT_CONTEXT pCertContext,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Key;
    SECURITY_STATUS Status;

    if (!Provider)
        return NTE_INVALID_HANDLE;
    if (!phPrivateKey || !pCertContext)
        return NTE_INVALID_PARAMETER;

    Key = SslpNewObject();
    if (!Key)
        return NTE_NO_MEMORY;

    Status = Provider->Table.OpenPrivateKey(Provider->Handle, &Key->Handle, pCertContext, dwFlags);
    if (Status < 0)
    {
        NcpFree(Key);
        return NcpNormalizeStatus(Status);
    }

    SslpBindObject(Key, NCP_SSL_KEY_MAGIC, Provider);
    *phPrivateKey = (NCRYPT_KEY_HANDLE)Key;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
SslImportKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Out_ NCRYPT_KEY_HANDLE *phKey,
    _In_ LPCWSTR pszBlobType,
    _In_reads_bytes_(cbKeyBlob) PBYTE pbKeyBlob,
    _In_ DWORD cbKeyBlob,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Key;
    SECURITY_STATUS Status;

    if (!Provider)
        return NTE_INVALID_HANDLE;
    if (!phKey)
        return NTE_INVALID_PARAMETER;

    Key = SslpNewObject();
    if (!Key)
        return NTE_NO_MEMORY;

    Status = Provider->Table.ImportKey(Provider->Handle, &Key->Handle, pszBlobType, pbKeyBlob, cbKeyBlob, dwFlags);
    if (Status < 0)
    {
        NcpFree(Key);
        return NcpNormalizeStatus(Status);
    }

    SslpBindObject(Key, NCP_SSL_KEY_MAGIC, Provider);
    *phKey = (NCRYPT_KEY_HANDLE)Key;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
SslExportKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_ LPCWSTR pszBlobType,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Key = SslpKey(hKey);

    if (!Provider || !Key)
        return NTE_INVALID_HANDLE;

    return NcpNormalizeStatus(Provider->Table.ExportKey(Provider->Handle, Key->Handle, pszBlobType, pbOutput, cbOutput,
                                                        pcbResult, dwFlags));
}

SECURITY_STATUS
WINAPI
SslCreateEphemeralKey(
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
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Key;
    SECURITY_STATUS Status;

    if (!Provider)
        return NTE_INVALID_HANDLE;
    if (!phEphemeralKey)
        return NTE_INVALID_PARAMETER;

    Key = SslpNewObject();
    if (!Key)
        return NTE_NO_MEMORY;

    Status = Provider->Table.CreateEphemeralKey(Provider->Handle, &Key->Handle, dwProtocol, dwCipherSuite, dwKeyType,
                                                dwKeyBitLen, pbParams, cbParams, dwFlags);
    if (Status < 0)
    {
        NcpFree(Key);
        return NcpNormalizeStatus(Status);
    }

    SslpBindObject(Key, NCP_SSL_KEY_MAGIC, Provider);
    *phEphemeralKey = (NCRYPT_KEY_HANDLE)Key;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
SslCreateHandshakeHash(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Out_ NCRYPT_HASH_HANDLE *phHandshakeHash,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Hash;
    SECURITY_STATUS Status;

    if (!Provider)
        return NTE_INVALID_HANDLE;
    if (!phHandshakeHash)
        return NTE_INVALID_PARAMETER;

    Hash = SslpNewObject();
    if (!Hash)
        return NTE_NO_MEMORY;

    Status = Provider->Table.CreateHandshakeHash(Provider->Handle, &Hash->Handle, dwProtocol, dwCipherSuite, dwFlags);
    if (Status < 0)
    {
        NcpFree(Hash);
        return NcpNormalizeStatus(Status);
    }

    SslpBindObject(Hash, NCP_SSL_HASH_MAGIC, Provider);
    *phHandshakeHash = (NCRYPT_HASH_HANDLE)Hash;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
SslCreateClientAuthHash(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Out_ NCRYPT_HASH_HANDLE *phHandshakeHash,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_ LPCWSTR pszHashAlgId,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Hash;
    SECURITY_STATUS Status;

    if (!Provider)
        return NTE_INVALID_HANDLE;
    if (!phHandshakeHash)
        return NTE_INVALID_PARAMETER;
    if (!SslpHasVersion(Provider, 2))
        return NTE_NOT_SUPPORTED;

    Hash = SslpNewObject();
    if (!Hash)
        return NTE_NO_MEMORY;

    Status = Provider->Table.CreateClientAuthHash(Provider->Handle, &Hash->Handle, dwProtocol, dwCipherSuite,
                                                  pszHashAlgId, dwFlags);
    if (Status < 0)
    {
        NcpFree(Hash);
        return NcpNormalizeStatus(Status);
    }

    SslpBindObject(Hash, NCP_SSL_HASH_MAGIC, Provider);
    *phHandshakeHash = (NCRYPT_HASH_HANDLE)Hash;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
SslHashHandshake(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Inout_ NCRYPT_HASH_HANDLE hHandshakeHash,
    _In_reads_bytes_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Hash = SslpHash(hHandshakeHash);

    if (!Provider || !Hash)
        return NTE_INVALID_HANDLE;

    return NcpNormalizeStatus(Provider->Table.HashHandshake(Provider->Handle, Hash->Handle, pbInput, cbInput, dwFlags));
}

SECURITY_STATUS
WINAPI
SslComputeClientAuthHash(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hMasterKey,
    _In_ NCRYPT_HASH_HANDLE hHandshakeHash,
    _In_ LPCWSTR pszAlgId,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Key = SslpKey(hMasterKey);
    PNCP_SSL_OBJECT Hash = SslpHash(hHandshakeHash);

    if (!Provider || !Key || !Hash)
        return NTE_INVALID_HANDLE;

    return NcpNormalizeStatus(Provider->Table.ComputeClientAuthHash(Provider->Handle, Key->Handle, Hash->Handle, pszAlgId,
                                                                    pbOutput, cbOutput, pcbResult, dwFlags));
}

SECURITY_STATUS
WINAPI
SslComputeEapKeyBlock(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hMasterKey,
    _In_reads_bytes_(cbRandoms) PBYTE pbRandoms,
    _In_ DWORD cbRandoms,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Key = SslpKey(hMasterKey);

    if (!Provider || !Key)
        return NTE_INVALID_HANDLE;

    return NcpNormalizeStatus(Provider->Table.ComputeEapKeyBlock(Provider->Handle, Key->Handle, pbRandoms, cbRandoms,
                                                                 pbOutput, cbOutput, pcbResult, dwFlags));
}

SECURITY_STATUS
WINAPI
SslComputeFinishedHash(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hMasterKey,
    _In_ NCRYPT_HASH_HANDLE hHandshakeHash,
    _Out_writes_bytes_(cbOutput) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Key = SslpKey(hMasterKey);
    PNCP_SSL_OBJECT Hash = SslpHash(hHandshakeHash);

    if (!Provider || !Key || !Hash)
        return NTE_INVALID_HANDLE;

    return NcpNormalizeStatus(Provider->Table.ComputeFinishedHash(Provider->Handle, Key->Handle, Hash->Handle,
                                                                  pbOutput, cbOutput, dwFlags));
}

SECURITY_STATUS
WINAPI
SslComputeSessionHash(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_HASH_HANDLE hHandshakeHash,
    _In_ DWORD dwProtocol,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Hash = SslpHash(hHandshakeHash);

    if (!Provider || !Hash)
        return NTE_INVALID_HANDLE;
    if (!SslpHasVersion(Provider, 3))
        return NTE_NOT_SUPPORTED;

    return NcpNormalizeStatus(Provider->Table.ComputeSessionHash(Provider->Handle, Hash->Handle, dwProtocol,
                                                                 pbOutput, cbOutput, pcbResult, dwFlags));
}

SECURITY_STATUS
WINAPI
SslDecryptPacket(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Inout_ NCRYPT_KEY_HANDLE hKey,
    _In_reads_bytes_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ ULONGLONG SequenceNumber,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Key = SslpKey(hKey);

    if (!Provider || !Key)
        return NTE_INVALID_HANDLE;

    return NcpNormalizeStatus(Provider->Table.DecryptPacket(Provider->Handle, Key->Handle, pbInput, cbInput,
                                                            pbOutput, cbOutput, pcbResult, SequenceNumber, dwFlags));
}

SECURITY_STATUS
WINAPI
SslEncryptPacket(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _Inout_ NCRYPT_KEY_HANDLE hKey,
    _In_reads_bytes_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ ULONGLONG SequenceNumber,
    _In_ DWORD dwContentType,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Key = SslpKey(hKey);

    if (!Provider || !Key)
        return NTE_INVALID_HANDLE;

    return NcpNormalizeStatus(Provider->Table.EncryptPacket(Provider->Handle, Key->Handle, pbInput, cbInput, pbOutput,
                                                            cbOutput, pcbResult, SequenceNumber, dwContentType, dwFlags));
}

SECURITY_STATUS
WINAPI
SslExportKeyingMaterial(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hMasterKey,
    _In_ PSTR sLabel,
    _In_reads_bytes_opt_(cbRandoms) PBYTE pbRandoms,
    _In_ DWORD cbRandoms,
    _In_reads_bytes_opt_(cbContextValue) PBYTE pbContextValue,
    _In_ WORD cbContextValue,
    _Out_writes_bytes_(cbOutput) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Key = SslpKey(hMasterKey);

    if (!Provider || !Key)
        return NTE_INVALID_HANDLE;
    if (!SslpHasVersion(Provider, 3))
        return NTE_NOT_SUPPORTED;

    return NcpNormalizeStatus(Provider->Table.ExportKeyingMaterial(Provider->Handle, Key->Handle, sLabel, pbRandoms,
                                                                   cbRandoms, pbContextValue, cbContextValue,
                                                                   pbOutput, cbOutput, dwFlags));
}

SECURITY_STATUS
WINAPI
SslGenerateMasterKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hPrivateKey,
    _In_ NCRYPT_KEY_HANDLE hPublicKey,
    _Out_ NCRYPT_KEY_HANDLE *phMasterKey,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_ PNCryptBufferDesc pParameterList,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_OBJECT PrivateKey = SslpKey(hPrivateKey);
    PNCP_SSL_OBJECT PublicKey = SslpKey(hPublicKey);
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Master;
    SECURITY_STATUS Status;

    if (!Provider)
        return NTE_INVALID_HANDLE;
    if (!phMasterKey)
        return NTE_INVALID_PARAMETER;

    Master = SslpNewObject();
    if (!Master)
        return NTE_NO_MEMORY;

    Status = Provider->Table.GenerateMasterKey(Provider->Handle, SslpInner(PrivateKey),
                                               PublicKey ? PublicKey->Handle : hPublicKey, &Master->Handle,
                                               dwProtocol, dwCipherSuite, pParameterList, pbOutput, cbOutput,
                                               pcbResult, dwFlags);
    if (Status < 0)
    {
        NcpFree(Master);
        return NcpNormalizeStatus(Status);
    }

    SslpBindObject(Master, NCP_SSL_KEY_MAGIC, Provider);
    *phMasterKey = (NCRYPT_KEY_HANDLE)Master;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
SslGeneratePreMasterKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hPublicKey,
    _Out_ NCRYPT_KEY_HANDLE *phPremasterKey,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_ PNCryptBufferDesc pParameterList,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT PreMaster;
    SECURITY_STATUS Status;

    if (!Provider)
        return NTE_INVALID_HANDLE;
    if (!phPremasterKey)
        return NTE_INVALID_PARAMETER;
    if (!SslpHasVersion(Provider, 3))
        return NTE_NOT_SUPPORTED;

    PreMaster = SslpNewObject();
    if (!PreMaster)
        return NTE_NO_MEMORY;

    /* The public key here is the peer key the provider imported, passed through as is */
    Status = Provider->Table.GeneratePreMasterKey(Provider->Handle, hPublicKey, &PreMaster->Handle, dwProtocol,
                                                  dwCipherSuite, pParameterList, pbOutput, cbOutput, pcbResult, dwFlags);
    if (Status < 0)
    {
        NcpFree(PreMaster);
        return NcpNormalizeStatus(Status);
    }

    SslpBindObject(PreMaster, NCP_SSL_KEY_MAGIC, Provider);
    *phPremasterKey = (NCRYPT_KEY_HANDLE)PreMaster;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
SslGenerateSessionKeys(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hMasterKey,
    _Out_ NCRYPT_KEY_HANDLE *phReadKey,
    _Out_ NCRYPT_KEY_HANDLE *phWriteKey,
    _In_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Master;
    PNCP_SSL_OBJECT ReadKey;
    PNCP_SSL_OBJECT WriteKey;
    SECURITY_STATUS Status;

    if (!Provider)
        return NTE_INVALID_HANDLE;
    Master = SslpKey(hMasterKey);
    if (!Master)
        return NTE_INVALID_HANDLE;
    if (!phReadKey || !phWriteKey)
        return NTE_INVALID_PARAMETER;

    ReadKey = SslpNewObject();
    WriteKey = SslpNewObject();
    if (!ReadKey || !WriteKey)
    {
        NcpFree(ReadKey);
        NcpFree(WriteKey);
        return NTE_NO_MEMORY;
    }

    Status = Provider->Table.GenerateSessionKeys(Provider->Handle, Master->Handle, &ReadKey->Handle,
                                                 &WriteKey->Handle, pParameterList, dwFlags);
    if (Status < 0)
    {
        NcpFree(ReadKey);
        NcpFree(WriteKey);
        return NcpNormalizeStatus(Status);
    }

    SslpBindObject(ReadKey, NCP_SSL_KEY_MAGIC, Provider);
    SslpBindObject(WriteKey, NCP_SSL_KEY_MAGIC, Provider);
    *phReadKey = (NCRYPT_KEY_HANDLE)ReadKey;
    *phWriteKey = (NCRYPT_KEY_HANDLE)WriteKey;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
SslImportMasterKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hPrivateKey,
    _Out_ NCRYPT_KEY_HANDLE *phMasterKey,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_ PNCryptBufferDesc pParameterList,
    _In_reads_bytes_(cbEncryptedKey) PBYTE pbEncryptedKey,
    _In_ DWORD cbEncryptedKey,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT PrivateKey;
    PNCP_SSL_OBJECT Master;
    SECURITY_STATUS Status;

    if (!Provider)
        return NTE_INVALID_HANDLE;
    PrivateKey = SslpKey(hPrivateKey);
    if (!PrivateKey)
        return NTE_INVALID_HANDLE;
    if (!phMasterKey)
        return NTE_INVALID_PARAMETER;

    Master = SslpNewObject();
    if (!Master)
        return NTE_NO_MEMORY;

    Status = Provider->Table.ImportMasterKey(Provider->Handle, PrivateKey->Handle, &Master->Handle, dwProtocol,
                                             dwCipherSuite, pParameterList, pbEncryptedKey, cbEncryptedKey, dwFlags);
    if (Status < 0)
    {
        NcpFree(Master);
        return NcpNormalizeStatus(Status);
    }

    SslpBindObject(Master, NCP_SSL_KEY_MAGIC, Provider);
    *phMasterKey = (NCRYPT_KEY_HANDLE)Master;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
SslSignHash(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hPrivateKey,
    _In_reads_bytes_(cbHashValue) PBYTE pbHashValue,
    _In_ DWORD cbHashValue,
    _Out_writes_bytes_to_opt_(cbSignature, *pcbResult) PBYTE pbSignature,
    _In_ DWORD cbSignature,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Key = SslpKey(hPrivateKey);

    if (!Provider || !Key)
        return NTE_INVALID_HANDLE;

    return NcpNormalizeStatus(Provider->Table.SignHash(Provider->Handle, Key->Handle, pbHashValue, cbHashValue,
                                                       pbSignature, cbSignature, pcbResult, dwFlags));
}

SECURITY_STATUS
WINAPI
SslVerifySignature(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hPublicKey,
    _In_reads_bytes_(cbHashValue) PBYTE pbHashValue,
    _In_ DWORD cbHashValue,
    _In_reads_bytes_(cbSignature) PBYTE pbSignature,
    _In_ DWORD cbSignature,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Key;

    if (!Provider)
        return NTE_INVALID_HANDLE;
    Key = SslpKey(hPublicKey);
    if (!Key)
        return NTE_INVALID_HANDLE;

    return NcpNormalizeStatus(Provider->Table.VerifySignature(Provider->Handle, Key->Handle, pbHashValue, cbHashValue,
                                                              pbSignature, cbSignature, dwFlags));
}

SECURITY_STATUS
WINAPI
SslChangeNotify(
    _In_ HANDLE hEvent,
    _In_ DWORD dwFlags)
{
    UNREFERENCED_PARAMETER(hEvent);
    UNREFERENCED_PARAMETER(dwFlags);
    return NTE_NOT_SUPPORTED;
}

/**
 * @brief Shared body for the TLS 1.3 calls that turn one key into a new key.
 */
typedef SECURITY_STATUS (*PSSLP_DERIVE_CALL)(_In_ PNCP_SSL_PROVIDER Provider, _In_ PVOID Context, _Out_ NCRYPT_KEY_HANDLE *Inner);

static
SECURITY_STATUS
SslpDeriveKey(
    _In_ PNCP_SSL_PROVIDER Provider,
    _In_ USHORT Version,
    _Out_ NCRYPT_KEY_HANDLE *phOut,
    _In_ ULONG Magic,
    _In_ PSSLP_DERIVE_CALL Call,
    _In_ PVOID Context)
{
    PNCP_SSL_OBJECT Object;
    SECURITY_STATUS Status;

    if (!phOut)
        return NTE_INVALID_PARAMETER;
    if (!SslpHasVersion(Provider, Version))
        return NTE_NOT_SUPPORTED;

    Object = SslpNewObject();
    if (!Object)
        return NTE_NO_MEMORY;

    Status = Call(Provider, Context, &Object->Handle);
    if (Status < 0)
    {
        NcpFree(Object);
        return NcpNormalizeStatus(Status);
    }

    SslpBindObject(Object, Magic, Provider);
    *phOut = (NCRYPT_KEY_HANDLE)Object;
    return ERROR_SUCCESS;
}

typedef struct _SSLP_DERIVE_ARGS
{
    NCRYPT_KEY_HANDLE Key1;
    NCRYPT_KEY_HANDLE Key2;
    NCRYPT_KEY_HANDLE Key3;
    DWORD Value1;
    DWORD Value2;
    PBYTE Data;
    DWORD DataSize;
    PBYTE Data2;
    DWORD Data2Size;
    PNCryptBufferDesc Parameters;
    DWORD Flags;
} SSLP_DERIVE_ARGS, *PSSLP_DERIVE_ARGS;

static
SECURITY_STATUS
SslpCallExtractEarly(
    _In_ PNCP_SSL_PROVIDER Provider,
    _In_ PVOID Context,
    _Out_ NCRYPT_KEY_HANDLE *Inner)
{
    PSSLP_DERIVE_ARGS Args = Context;
    return Provider->Table.ExtractEarlyKey(Provider->Handle, Args->Key1, Inner, Args->Value1, Args->Value2,
                                           Args->Parameters, Args->Flags);
}

SECURITY_STATUS
WINAPI
SslExtractEarlyKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_opt_ NCRYPT_KEY_HANDLE hPreSharedKey,
    _Out_ NCRYPT_KEY_HANDLE *phEarlyKey,
    _In_ DWORD dwProtocol,
    _In_ DWORD dwCipherSuite,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Psk = NULL;
    SSLP_DERIVE_ARGS Args = {0};

    if (!Provider)
        return NTE_INVALID_HANDLE;
    if (hPreSharedKey && !(Psk = SslpKey(hPreSharedKey)))
        return NTE_INVALID_HANDLE;

    Args.Key1 = SslpInner(Psk);
    Args.Value1 = dwProtocol;
    Args.Value2 = dwCipherSuite;
    Args.Parameters = pParameterList;
    Args.Flags = dwFlags;
    return SslpDeriveKey(Provider, 4, phEarlyKey, NCP_SSL_KEY_MAGIC, SslpCallExtractEarly, &Args);
}

static
SECURITY_STATUS
SslpCallExtractHandshake(
    _In_ PNCP_SSL_PROVIDER Provider,
    _In_ PVOID Context,
    _Out_ NCRYPT_KEY_HANDLE *Inner)
{
    PSSLP_DERIVE_ARGS Args = Context;
    return Provider->Table.ExtractHandshakeKey(Provider->Handle, Args->Key1, Args->Key2, Args->Key3, Inner,
                                               Args->Parameters, Args->Flags);
}

SECURITY_STATUS
WINAPI
SslExtractHandshakeKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hPrivateKey,
    _In_ NCRYPT_KEY_HANDLE hPublicKey,
    _In_ NCRYPT_KEY_HANDLE hEarlyKey,
    _Out_ NCRYPT_KEY_HANDLE *phHandshakeKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT PrivateKey = SslpKey(hPrivateKey);
    PNCP_SSL_OBJECT PublicKey = SslpKey(hPublicKey);
    PNCP_SSL_OBJECT EarlyKey = SslpKey(hEarlyKey);
    SSLP_DERIVE_ARGS Args = {0};

    if (!Provider || !PrivateKey || !PublicKey || !EarlyKey)
        return NTE_INVALID_HANDLE;

    Args.Key1 = PrivateKey->Handle;
    Args.Key2 = PublicKey->Handle;
    Args.Key3 = EarlyKey->Handle;
    Args.Parameters = pParameterList;
    Args.Flags = dwFlags;
    return SslpDeriveKey(Provider, 4, phHandshakeKey, NCP_SSL_KEY_MAGIC, SslpCallExtractHandshake, &Args);
}

static
SECURITY_STATUS
SslpCallExtractMaster(
    _In_ PNCP_SSL_PROVIDER Provider,
    _In_ PVOID Context,
    _Out_ NCRYPT_KEY_HANDLE *Inner)
{
    PSSLP_DERIVE_ARGS Args = Context;
    return Provider->Table.ExtractMasterKey(Provider->Handle, Args->Key1, Inner, Args->Parameters, Args->Flags);
}

SECURITY_STATUS
WINAPI
SslExtractMasterKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hHandshakeKey,
    _Out_ NCRYPT_KEY_HANDLE *phMasterKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Key = SslpKey(hHandshakeKey);
    SSLP_DERIVE_ARGS Args = {0};

    if (!Provider || !Key)
        return NTE_INVALID_HANDLE;

    Args.Key1 = Key->Handle;
    Args.Parameters = pParameterList;
    Args.Flags = dwFlags;
    return SslpDeriveKey(Provider, 4, phMasterKey, NCP_SSL_KEY_MAGIC, SslpCallExtractMaster, &Args);
}

SECURITY_STATUS
WINAPI
SslExpandTrafficKeys(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hBaseKey,
    _In_ NCRYPT_HASH_HANDLE hHashValue,
    _Out_ NCRYPT_KEY_HANDLE *phClientTrafficKey,
    _Out_ NCRYPT_KEY_HANDLE *phServerTrafficKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT BaseKey = SslpKey(hBaseKey);
    PNCP_SSL_OBJECT Hash = SslpHash(hHashValue);
    PNCP_SSL_OBJECT ClientKey;
    PNCP_SSL_OBJECT ServerKey;
    SECURITY_STATUS Status;

    if (!Provider || !BaseKey || !Hash)
        return NTE_INVALID_HANDLE;
    if (!phClientTrafficKey || !phServerTrafficKey)
        return NTE_INVALID_PARAMETER;
    if (!SslpHasVersion(Provider, 4))
        return NTE_NOT_SUPPORTED;

    ClientKey = SslpNewObject();
    ServerKey = SslpNewObject();
    if (!ClientKey || !ServerKey)
    {
        NcpFree(ClientKey);
        NcpFree(ServerKey);
        return NTE_NO_MEMORY;
    }

    Status = Provider->Table.ExpandTrafficKeys(Provider->Handle, BaseKey->Handle, Hash->Handle, &ClientKey->Handle,
                                               &ServerKey->Handle, pParameterList, dwFlags);
    if (Status < 0)
    {
        NcpFree(ClientKey);
        NcpFree(ServerKey);
        return NcpNormalizeStatus(Status);
    }

    SslpBindObject(ClientKey, NCP_SSL_KEY_MAGIC, Provider);
    SslpBindObject(ServerKey, NCP_SSL_KEY_MAGIC, Provider);
    *phClientTrafficKey = (NCRYPT_KEY_HANDLE)ClientKey;
    *phServerTrafficKey = (NCRYPT_KEY_HANDLE)ServerKey;
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
SslpCallExpandWrite(
    _In_ PNCP_SSL_PROVIDER Provider,
    _In_ PVOID Context,
    _Out_ NCRYPT_KEY_HANDLE *Inner)
{
    PSSLP_DERIVE_ARGS Args = Context;
    return Provider->Table.ExpandWriteKey(Provider->Handle, Args->Key1, Inner, Args->Parameters, Args->Flags);
}

SECURITY_STATUS
WINAPI
SslExpandWriteKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hBaseTrafficKey,
    _Out_ NCRYPT_KEY_HANDLE *phWriteKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Key = SslpKey(hBaseTrafficKey);
    SSLP_DERIVE_ARGS Args = {0};

    if (!Provider || !Key)
        return NTE_INVALID_HANDLE;

    Args.Key1 = Key->Handle;
    Args.Parameters = pParameterList;
    Args.Flags = dwFlags;
    return SslpDeriveKey(Provider, 4, phWriteKey, NCP_SSL_KEY_MAGIC, SslpCallExpandWrite, &Args);
}

static
SECURITY_STATUS
SslpCallExpandExporter(
    _In_ PNCP_SSL_PROVIDER Provider,
    _In_ PVOID Context,
    _Out_ NCRYPT_KEY_HANDLE *Inner)
{
    PSSLP_DERIVE_ARGS Args = Context;
    return Provider->Table.ExpandExporterMasterKey(Provider->Handle, Args->Key1, Args->Key2, Inner,
                                                   Args->Parameters, Args->Flags);
}

SECURITY_STATUS
WINAPI
SslExpandExporterMasterKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hBaseKey,
    _In_ NCRYPT_HASH_HANDLE hHashValue,
    _Out_ NCRYPT_KEY_HANDLE *phExporterMasterKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Key = SslpKey(hBaseKey);
    PNCP_SSL_OBJECT Hash = SslpHash(hHashValue);
    SSLP_DERIVE_ARGS Args = {0};

    if (!Provider || !Key || !Hash)
        return NTE_INVALID_HANDLE;

    Args.Key1 = Key->Handle;
    Args.Key2 = Hash->Handle;
    Args.Parameters = pParameterList;
    Args.Flags = dwFlags;
    return SslpDeriveKey(Provider, 4, phExporterMasterKey, NCP_SSL_KEY_MAGIC, SslpCallExpandExporter, &Args);
}

static
SECURITY_STATUS
SslpCallExpandResumption(
    _In_ PNCP_SSL_PROVIDER Provider,
    _In_ PVOID Context,
    _Out_ NCRYPT_KEY_HANDLE *Inner)
{
    PSSLP_DERIVE_ARGS Args = Context;
    return Provider->Table.ExpandResumptionMasterKey(Provider->Handle, Args->Key1, Args->Key2, Inner,
                                                     Args->Parameters, Args->Flags);
}

SECURITY_STATUS
WINAPI
SslExpandResumptionMasterKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hBaseKey,
    _In_ NCRYPT_HASH_HANDLE hHashValue,
    _Out_ NCRYPT_KEY_HANDLE *phResumptionMasterKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Key = SslpKey(hBaseKey);
    PNCP_SSL_OBJECT Hash = SslpHash(hHashValue);
    SSLP_DERIVE_ARGS Args = {0};

    if (!Provider || !Key || !Hash)
        return NTE_INVALID_HANDLE;

    Args.Key1 = Key->Handle;
    Args.Key2 = Hash->Handle;
    Args.Parameters = pParameterList;
    Args.Flags = dwFlags;
    return SslpDeriveKey(Provider, 5, phResumptionMasterKey, NCP_SSL_KEY_MAGIC, SslpCallExpandResumption, &Args);
}

static
SECURITY_STATUS
SslpCallExpandBinder(
    _In_ PNCP_SSL_PROVIDER Provider,
    _In_ PVOID Context,
    _Out_ NCRYPT_KEY_HANDLE *Inner)
{
    PSSLP_DERIVE_ARGS Args = Context;
    return Provider->Table.ExpandBinderKey(Provider->Handle, Args->Key1, Inner, Args->Parameters, Args->Flags);
}

SECURITY_STATUS
WINAPI
SslExpandBinderKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hEarlyKey,
    _Out_ NCRYPT_KEY_HANDLE *phBinderKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Key = SslpKey(hEarlyKey);
    SSLP_DERIVE_ARGS Args = {0};

    if (!Provider || !Key)
        return NTE_INVALID_HANDLE;

    Args.Key1 = Key->Handle;
    Args.Parameters = pParameterList;
    Args.Flags = dwFlags;
    return SslpDeriveKey(Provider, 5, phBinderKey, NCP_SSL_KEY_MAGIC, SslpCallExpandBinder, &Args);
}

static
SECURITY_STATUS
SslpCallExpandPsk(
    _In_ PNCP_SSL_PROVIDER Provider,
    _In_ PVOID Context,
    _Out_ NCRYPT_KEY_HANDLE *Inner)
{
    PSSLP_DERIVE_ARGS Args = Context;
    return Provider->Table.ExpandPreSharedKey(Provider->Handle, Args->Key1, Args->Data, Args->DataSize, Inner,
                                              Args->Parameters, Args->Flags);
}

SECURITY_STATUS
WINAPI
SslExpandPreSharedKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hResumptionMasterKey,
    _In_reads_bytes_(cbTicketNonce) PBYTE pbTicketNonce,
    _In_ DWORD cbTicketNonce,
    _Out_ NCRYPT_KEY_HANDLE *phPreSharedKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Key = SslpKey(hResumptionMasterKey);
    SSLP_DERIVE_ARGS Args = {0};

    if (!Provider || !Key)
        return NTE_INVALID_HANDLE;

    Args.Key1 = Key->Handle;
    Args.Data = pbTicketNonce;
    Args.DataSize = cbTicketNonce;
    Args.Parameters = pParameterList;
    Args.Flags = dwFlags;
    return SslpDeriveKey(Provider, 5, phPreSharedKey, NCP_SSL_KEY_MAGIC, SslpCallExpandPsk, &Args);
}

static
SECURITY_STATUS
SslpCallNextGen(
    _In_ PNCP_SSL_PROVIDER Provider,
    _In_ PVOID Context,
    _Out_ NCRYPT_KEY_HANDLE *Inner)
{
    PSSLP_DERIVE_ARGS Args = Context;
    return Provider->Table.ExpandNextGenTrafficKey(Provider->Handle, Args->Key1, Inner, Args->Parameters, Args->Flags);
}

SECURITY_STATUS
WINAPI
SslExpandNextGenTrafficKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hTrafficKey,
    _Out_ NCRYPT_KEY_HANDLE *phNewTrafficKey,
    _In_opt_ PNCryptBufferDesc pParameterList,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Key = SslpKey(hTrafficKey);
    SSLP_DERIVE_ARGS Args = {0};

    if (!Provider || !Key)
        return NTE_INVALID_HANDLE;

    Args.Key1 = Key->Handle;
    Args.Parameters = pParameterList;
    Args.Flags = dwFlags;
    return SslpDeriveKey(Provider, 6, phNewTrafficKey, NCP_SSL_KEY_MAGIC, SslpCallNextGen, &Args);
}

static
SECURITY_STATUS
SslpCallDuplicateHash(
    _In_ PNCP_SSL_PROVIDER Provider,
    _In_ PVOID Context,
    _Out_ NCRYPT_KEY_HANDLE *Inner)
{
    PSSLP_DERIVE_ARGS Args = Context;
    return Provider->Table.DuplicateTranscriptHash(Provider->Handle, Args->Key1, Inner, 0);
}

SECURITY_STATUS
WINAPI
SslDuplicateTranscriptHash(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_HASH_HANDLE hTranscriptHash,
    _Out_ NCRYPT_HASH_HANDLE *phDuplicateHash)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Hash = SslpHash(hTranscriptHash);
    SSLP_DERIVE_ARGS Args = {0};

    if (!Provider || !Hash)
        return NTE_INVALID_HANDLE;

    Args.Key1 = Hash->Handle;
    return SslpDeriveKey(Provider, 5, phDuplicateHash, NCP_SSL_HASH_MAGIC, SslpCallDuplicateHash, &Args);
}

static
SECURITY_STATUS
SslpCallCombine(
    _In_ PNCP_SSL_PROVIDER Provider,
    _In_ PVOID Context,
    _Out_ NCRYPT_KEY_HANDLE *Inner)
{
    PSSLP_DERIVE_ARGS Args = Context;
    return Provider->Table.CombineKeys(Provider->Handle, (USHORT)Args->Value1, Args->Key1, Args->Key2, Inner,
                                       Args->Flags);
}

SECURITY_STATUS
WINAPI
SslCombineKeys(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ USHORT wGroup,
    _In_ NCRYPT_KEY_HANDLE hFirstKey,
    _In_ NCRYPT_KEY_HANDLE hSecondKey,
    _Out_ NCRYPT_KEY_HANDLE *phCombinedKey,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT First = SslpKey(hFirstKey);
    PNCP_SSL_OBJECT Second = SslpKey(hSecondKey);
    SSLP_DERIVE_ARGS Args = {0};

    if (!Provider || !First || !Second)
        return NTE_INVALID_HANDLE;

    Args.Value1 = wGroup;
    Args.Key1 = First->Handle;
    Args.Key2 = Second->Handle;
    Args.Flags = dwFlags;
    return SslpDeriveKey(Provider, 8, phCombinedKey, NCP_SSL_KEY_MAGIC, SslpCallCombine, &Args);
}

static
SECURITY_STATUS
SslpCallTicketKey(
    _In_ PNCP_SSL_PROVIDER Provider,
    _In_ PVOID Context,
    _Out_ NCRYPT_KEY_HANDLE *Inner)
{
    PSSLP_DERIVE_ARGS Args = Context;
    return Provider->Table.DeriveSessionTicketKey(Provider->Handle, Args->Value1, Args->Data, Args->DataSize,
                                                  Args->Data2, Args->Data2Size, Inner, Args->Flags);
}

SECURITY_STATUS
WINAPI
SslDeriveSessionTicketKey(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ DWORD dwKeyType,
    _In_reads_bytes_(cbKeyMaterial) PBYTE pbKeyMaterial,
    _In_ DWORD cbKeyMaterial,
    _In_reads_bytes_opt_(cbKeyName) PBYTE pbKeyName,
    _In_ DWORD cbKeyName,
    _Out_ NCRYPT_KEY_HANDLE *phTicketKey,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    SSLP_DERIVE_ARGS Args = {0};

    if (!Provider)
        return NTE_INVALID_HANDLE;

    Args.Value1 = dwKeyType;
    Args.Data = pbKeyMaterial;
    Args.DataSize = cbKeyMaterial;
    Args.Data2 = pbKeyName;
    Args.Data2Size = cbKeyName;
    Args.Flags = dwFlags;
    return SslpDeriveKey(Provider, 7, phTicketKey, NCP_SSL_KEY_MAGIC, SslpCallTicketKey, &Args);
}

SECURITY_STATUS
WINAPI
SslGetSessionTicketProtectionHeaderSize(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ DWORD dwReserved,
    _Out_ DWORD *pcbHeader,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);

    if (!Provider)
        return NTE_INVALID_HANDLE;
    if (!SslpHasVersion(Provider, 7))
        return NTE_NOT_SUPPORTED;

    return NcpNormalizeStatus(Provider->Table.GetSessionTicketProtectionHeaderSize(Provider->Handle, dwReserved,
                                                                                   pcbHeader, dwFlags));
}

SECURITY_STATUS
WINAPI
SslProtectSessionTicket(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hTicketKey,
    _In_reads_bytes_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _Out_writes_bytes_to_opt_(*pcbOutput, *pcbOutput) PBYTE pbOutput,
    _Inout_ DWORD *pcbOutput,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Key = SslpKey(hTicketKey);

    if (!Provider)
        return NTE_INVALID_HANDLE;
    if (!SslpHasVersion(Provider, 7))
        return NTE_NOT_SUPPORTED;
    if (!Key)
        return NTE_INVALID_HANDLE;

    return NcpNormalizeStatus(Provider->Table.ProtectSessionTicket(Provider->Handle, Key->Handle, pbInput, cbInput,
                                                                   pbOutput, pcbOutput, dwFlags));
}

SECURITY_STATUS
WINAPI
SslUnprotectSessionTicket(
    _In_ NCRYPT_PROV_HANDLE hSslProvider,
    _In_ NCRYPT_KEY_HANDLE hTicketKey,
    _In_reads_bytes_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _Out_writes_bytes_to_opt_(*pcbOutput, *pcbOutput) PBYTE pbOutput,
    _Inout_ DWORD *pcbOutput,
    _In_ DWORD dwFlags)
{
    PNCP_SSL_PROVIDER Provider = SslpProvider(hSslProvider);
    PNCP_SSL_OBJECT Key = SslpKey(hTicketKey);

    if (!Provider)
        return NTE_INVALID_HANDLE;
    if (!SslpHasVersion(Provider, 7))
        return NTE_NOT_SUPPORTED;
    if (!Key)
        return NTE_INVALID_HANDLE;

    return NcpNormalizeStatus(Provider->Table.UnprotectSessionTicket(Provider->Handle, Key->Handle, pbInput, cbInput,
                                                                     pbOutput, pcbOutput, dwFlags));
}
