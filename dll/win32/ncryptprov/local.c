/*
 * PROJECT:     ReactOS Microsoft Software Key Storage Provider
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     In-process provider: key objects, properties and operations
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "ncryptprov.h"

WINE_DEFAULT_DEBUG_CHANNEL(ncryptprov);

#define NKP_ALLOW_ALL_USAGES    0x00FFFFFF

/* Algorithm classes and operations as the provider reports them */
#define NKP_CLASS_ASYMMETRIC    NCRYPT_ASYMMETRIC_ENCRYPTION_INTERFACE
#define NKP_CLASS_AGREEMENT     NCRYPT_SECRET_AGREEMENT_INTERFACE
#define NKP_CLASS_SIGNATURE     NCRYPT_SIGNATURE_INTERFACE

#define NKP_OPS_RSA         (NCRYPT_ASYMMETRIC_ENCRYPTION_OPERATION | NCRYPT_SIGNATURE_OPERATION)
#define NKP_OPS_AGREEMENT   NCRYPT_SECRET_AGREEMENT_OPERATION
#define NKP_OPS_SIGNATURE   NCRYPT_SIGNATURE_OPERATION

static const NKP_ALGORITHM NkpAlgorithms[] =
{
    { L"RSA", L"RSA", NKP_CLASS_ASYMMETRIC, NKP_OPS_RSA, 0x30001, BCRYPT_RSAPRIVATE_BLOB, BCRYPT_RSAPUBLIC_BLOB,
      AT_KEYEXCHANGE, 512, 16384, 64, 1024, NULL, BCRYPT_RSA_ALGORITHM },
    { L"DH", L"DH", NKP_CLASS_AGREEMENT, NKP_OPS_AGREEMENT, 0x30002, BCRYPT_DH_PRIVATE_BLOB, BCRYPT_DH_PUBLIC_BLOB,
      AT_KEYEXCHANGE, 512, 4096, 8, 1024, NULL, BCRYPT_DH_ALGORITHM },
    { L"DSA", L"DSA", NKP_CLASS_SIGNATURE, NKP_OPS_SIGNATURE, 0x30003, BCRYPT_DSA_PRIVATE_BLOB, BCRYPT_DSA_PUBLIC_BLOB,
      AT_SIGNATURE, 512, 3072, 64, 1024, NULL, BCRYPT_DSA_ALGORITHM },
    { L"ECDH", L"ECDH", NKP_CLASS_AGREEMENT, NKP_OPS_AGREEMENT, 0x3000A, BCRYPT_ECCPRIVATE_BLOB, BCRYPT_ECCPUBLIC_BLOB,
      0, 112, 528, 1, 0, NULL, BCRYPT_ECDH_ALGORITHM },
    { L"ECDH_P256", L"ECDH", NKP_CLASS_AGREEMENT, NKP_OPS_AGREEMENT, 0x30007, BCRYPT_ECCPRIVATE_BLOB, BCRYPT_ECCPUBLIC_BLOB,
      0, 256, 256, 0, 256, BCRYPT_ECC_CURVE_NISTP256, BCRYPT_ECDH_P256_ALGORITHM },
    { L"ECDH_P384", L"ECDH", NKP_CLASS_AGREEMENT, NKP_OPS_AGREEMENT, 0x30008, BCRYPT_ECCPRIVATE_BLOB, BCRYPT_ECCPUBLIC_BLOB,
      0, 384, 384, 0, 384, BCRYPT_ECC_CURVE_NISTP384, BCRYPT_ECDH_P384_ALGORITHM },
    { L"ECDH_P521", L"ECDH", NKP_CLASS_AGREEMENT, NKP_OPS_AGREEMENT, 0x30009, BCRYPT_ECCPRIVATE_BLOB, BCRYPT_ECCPUBLIC_BLOB,
      0, 521, 521, 0, 521, BCRYPT_ECC_CURVE_NISTP521, BCRYPT_ECDH_P521_ALGORITHM },
    { L"ECDSA", L"ECDSA", NKP_CLASS_SIGNATURE, NKP_OPS_SIGNATURE, 0x3000B, BCRYPT_ECCPRIVATE_BLOB, BCRYPT_ECCPUBLIC_BLOB,
      0, 112, 528, 1, 0, NULL, BCRYPT_ECDSA_ALGORITHM },
    { L"ECDSA_P256", L"ECDSA", NKP_CLASS_SIGNATURE, NKP_OPS_SIGNATURE, 0x30004, BCRYPT_ECCPRIVATE_BLOB, BCRYPT_ECCPUBLIC_BLOB,
      0, 256, 256, 0, 256, BCRYPT_ECC_CURVE_NISTP256, BCRYPT_ECDSA_P256_ALGORITHM },
    { L"ECDSA_P384", L"ECDSA", NKP_CLASS_SIGNATURE, NKP_OPS_SIGNATURE, 0x30005, BCRYPT_ECCPRIVATE_BLOB, BCRYPT_ECCPUBLIC_BLOB,
      0, 384, 384, 0, 384, BCRYPT_ECC_CURVE_NISTP384, BCRYPT_ECDSA_P384_ALGORITHM },
    { L"ECDSA_P521", L"ECDSA", NKP_CLASS_SIGNATURE, NKP_OPS_SIGNATURE, 0x30006, BCRYPT_ECCPRIVATE_BLOB, BCRYPT_ECCPUBLIC_BLOB,
      0, 521, 521, 0, 521, BCRYPT_ECC_CURVE_NISTP521, BCRYPT_ECDSA_P521_ALGORITHM },
};

static BCRYPT_ALG_HANDLE NkpAlgHandles[ARRAYSIZE(NkpAlgorithms)];

/* Curve names accepted for the generic ECDH and ECDSA algorithms */
typedef struct _NKP_CURVE_NAME
{
    LPCWSTR Name;
    DWORD Bits;
} NKP_CURVE_NAME;

static const NKP_CURVE_NAME NkpCurveNames[] =
{
    { BCRYPT_ECC_CURVE_NISTP256, 256 },
    { BCRYPT_ECC_CURVE_SECP256R1, 256 },
    { BCRYPT_ECC_CURVE_NISTP384, 384 },
    { BCRYPT_ECC_CURVE_SECP384R1, 384 },
    { BCRYPT_ECC_CURVE_NISTP521, 521 },
    { BCRYPT_ECC_CURVE_SECP521R1, 521 },
};

SECURITY_STATUS
NkpMapStatus(
    _In_ NTSTATUS Status)
{
    switch (Status)
    {
        case STATUS_SUCCESS:
            return ERROR_SUCCESS;
        case STATUS_INVALID_PARAMETER:
            return NTE_INVALID_PARAMETER;
        case STATUS_BUFFER_TOO_SMALL:
            return NTE_BUFFER_TOO_SMALL;
        case STATUS_NO_MEMORY:
            return NTE_NO_MEMORY;
        case STATUS_NOT_SUPPORTED:
        case STATUS_NOT_IMPLEMENTED:
            return NTE_NOT_SUPPORTED;
        case STATUS_INVALID_SIGNATURE:
            return NTE_BAD_SIGNATURE;
        case STATUS_INVALID_HANDLE:
            return NTE_INVALID_HANDLE;
        case STATUS_NOT_FOUND:
            return NTE_NOT_FOUND;
        case STATUS_DATA_ERROR:
        case STATUS_INVALID_BUFFER_SIZE:
            return NTE_BAD_DATA;
        case STATUS_INTERNAL_ERROR:
            return NTE_FAIL;
    }
    return (SECURITY_STATUS)Status;
}

PCNKP_ALGORITHM
NkpFindAlgorithm(
    _In_ LPCWSTR Name)
{
    ULONG Index;

    for (Index = 0; Index < ARRAYSIZE(NkpAlgorithms); Index++)
    {
        if (!wcscmp(NkpAlgorithms[Index].Name, Name))
            return &NkpAlgorithms[Index];
    }
    return NULL;
}

PCNKP_ALGORITHM
NkpFindAlgorithmByType(
    _In_ DWORD TypeId)
{
    ULONG Index;

    for (Index = 0; Index < ARRAYSIZE(NkpAlgorithms); Index++)
    {
        if (NkpAlgorithms[Index].TypeId == TypeId)
            return &NkpAlgorithms[Index];
    }
    return NULL;
}

/* Specific curve algorithm of a group for a curve size */
static
PCNKP_ALGORITHM
NkpFindCurveAlgorithm(
    _In_ LPCWSTR Group,
    _In_ DWORD Bits)
{
    ULONG Index;

    for (Index = 0; Index < ARRAYSIZE(NkpAlgorithms); Index++)
    {
        if (NkpAlgorithms[Index].Curve &&
            NkpAlgorithms[Index].MinLength == Bits &&
            !wcscmp(NkpAlgorithms[Index].Group, Group))
        {
            return &NkpAlgorithms[Index];
        }
    }
    return NULL;
}

SECURITY_STATUS
NkpGetAlgHandle(
    _In_ PCNKP_ALGORITHM Algorithm,
    _Out_ BCRYPT_ALG_HANDLE *Handle)
{
    BCRYPT_ALG_HANDLE NewHandle;
    ULONG Index;
    NTSTATUS Status;

    Index = (ULONG)(Algorithm - NkpAlgorithms);
    if (Index >= ARRAYSIZE(NkpAlgorithms))
        return NTE_BAD_ALGID;

    if (NkpAlgHandles[Index])
    {
        *Handle = NkpAlgHandles[Index];
        return ERROR_SUCCESS;
    }

    Status = BCryptOpenAlgorithmProvider(&NewHandle, Algorithm->BCryptName, NULL, 0);
    if (!NT_SUCCESS(Status))
        return NkpMapStatus(Status);

    if (InterlockedCompareExchangePointer((PVOID *)&NkpAlgHandles[Index], NewHandle, NULL) != NULL)
        BCryptCloseAlgorithmProvider(NewHandle, 0);

    *Handle = NkpAlgHandles[Index];
    return ERROR_SUCCESS;
}

/** Algorithm that does the math: the curve specific entry for the generic ECC names. */
PCNKP_ALGORITHM
NkpExecAlgorithm(
    _In_ PNKP_KEY Key)
{
    if (Key->CurveAlgorithm)
        return Key->CurveAlgorithm;
    return Key->Algorithm;
}

static
PNKP_PROVIDER
NkpValidateProvider(
    _In_ NCRYPT_PROV_HANDLE hProvider)
{
    PNKP_PROVIDER Provider = (PNKP_PROVIDER)hProvider;

    if (!Provider || Provider->Magic != NKP_PROVIDER_MAGIC)
        return NULL;
    return Provider;
}

static
PNKP_KEY
NkpValidateKey(
    _In_ NCRYPT_KEY_HANDLE hKey)
{
    PNKP_KEY Key = (PNKP_KEY)hKey;

    if (!Key || Key->Magic != NKP_KEY_MAGIC)
        return NULL;
    return Key;
}

static
SIZE_T
NkpNameLength(
    _In_ LPCWSTR Name)
{
    return wcslen(Name);
}

static
PWSTR
NkpDuplicateString(
    _In_ LPCWSTR Source)
{
    SIZE_T Bytes = (wcslen(Source) + 1) * sizeof(WCHAR);
    PWSTR Copy;

    Copy = NkpAlloc(Bytes);
    if (Copy)
        memcpy(Copy, Source, Bytes);
    return Copy;
}

/* Copies a value into a caller buffer with the usual size query rules */
static
SECURITY_STATUS
NkpReturnBytes(
    _In_reads_bytes_(Size) const VOID *Value,
    _In_ DWORD Size,
    _Out_writes_bytes_to_opt_(OutputSize, *Result) PBYTE Output,
    _In_ DWORD OutputSize,
    _Out_ DWORD *Result)
{
    *Result = Size;
    if (!Output)
        return ERROR_SUCCESS;
    if (OutputSize < Size)
        return NTE_BUFFER_TOO_SMALL;
    memcpy(Output, Value, Size);
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
NkpReturnDword(
    _In_ DWORD Value,
    _Out_writes_bytes_to_opt_(OutputSize, *Result) PBYTE Output,
    _In_ DWORD OutputSize,
    _Out_ DWORD *Result)
{
    return NkpReturnBytes(&Value, sizeof(Value), Output, OutputSize, Result);
}

static
SECURITY_STATUS
NkpReturnString(
    _In_ LPCWSTR Value,
    _Out_writes_bytes_to_opt_(OutputSize, *Result) PBYTE Output,
    _In_ DWORD OutputSize,
    _Out_ DWORD *Result)
{
    return NkpReturnBytes(Value, (DWORD)((wcslen(Value) + 1) * sizeof(WCHAR)), Output, OutputSize, Result);
}

PNKP_PROPERTY
NkpFindProperty(
    _In_ PNKP_KEY Key,
    _In_ LPCWSTR Name)
{
    PLIST_ENTRY Entry;
    PNKP_PROPERTY Property;

    for (Entry = Key->Properties.Flink; Entry != &Key->Properties; Entry = Entry->Flink)
    {
        Property = CONTAINING_RECORD(Entry, NKP_PROPERTY, Link);
        if (!wcscmp(Property->Name, Name))
            return Property;
    }
    return NULL;
}

SECURITY_STATUS
NkpSetProperty(
    _Inout_ PNKP_KEY Key,
    _In_ DWORD Id,
    _In_ LPCWSTR Name,
    _In_reads_bytes_(Size) const VOID *Value,
    _In_ DWORD Size,
    _In_ BOOLEAN Persist,
    _In_ BOOLEAN Private)
{
    PNKP_PROPERTY Property;
    PNKP_PROPERTY Old;

    if (wcslen(Name) > NKP_MAX_PROPERTY_NAME)
        return NTE_INVALID_PARAMETER;

    Property = NkpAllocZero(FIELD_OFFSET(NKP_PROPERTY, Value) + Size);
    if (!Property)
        return NTE_NO_MEMORY;

    Property->Id = Id;
    Property->Persist = Persist;
    Property->Private = Private;
    StringCchCopyW(Property->Name, ARRAYSIZE(Property->Name), Name);
    Property->Size = Size;
    if (Size)
        memcpy(Property->Value, Value, Size);

    Old = NkpFindProperty(Key, Name);
    if (Old)
    {
        RemoveEntryList(&Old->Link);
        SecureZeroMemory(Old->Value, Old->Size);
        NkpFree(Old);
    }

    InsertTailList(&Key->Properties, &Property->Link);
    return ERROR_SUCCESS;
}

DWORD
NkpGetDwordProperty(
    _In_ PNKP_KEY Key,
    _In_ LPCWSTR Name)
{
    PNKP_PROPERTY Property;

    Property = NkpFindProperty(Key, Name);
    if (!Property || Property->Size < sizeof(DWORD))
        return 0;
    return *(DWORD *)Property->Value;
}

VOID
NkpFreeKeyObject(
    _In_ PNKP_KEY Key)
{
    PNKP_PROPERTY Property;

    while (!IsListEmpty(&Key->Properties))
    {
        Property = CONTAINING_RECORD(RemoveHeadList(&Key->Properties), NKP_PROPERTY, Link);
        SecureZeroMemory(Property->Value, Property->Size);
        NkpFree(Property);
    }

    if (Key->Handle)
        BCryptDestroyKey(Key->Handle);
    if (Key->SignHandle)
        BCryptDestroyKey(Key->SignHandle);

    if (Key->PendingBlob)
    {
        SecureZeroMemory(Key->PendingBlob, Key->PendingBlobSize);
        NkpFree(Key->PendingBlob);
    }

    NkpFree(Key->Parameters);
    NkpFree(Key->PendingSddl);
    NkpFree(Key->Name);
    Key->Magic = 0;
    NkpFree(Key);
}

static
SECURITY_STATUS
NkpCreateKeyObject(
    _In_ PNKP_PROVIDER Provider,
    _In_opt_ PCNKP_ALGORITHM Algorithm,
    _In_opt_ LPCWSTR Name,
    _In_ DWORD LegacyKeySpec,
    _In_ DWORD Flags,
    _Out_ PNKP_KEY *Result)
{
    PNKP_KEY Key;

    Key = NkpAllocZero(sizeof(*Key));
    if (!Key)
        return NTE_NO_MEMORY;

    Key->Magic = NKP_KEY_MAGIC;
    Key->Provider = Provider;
    Key->Algorithm = Algorithm;
    Key->LegacyKeySpec = LegacyKeySpec;
    Key->CreateFlags = Flags;
    Key->Machine = (Flags & NCRYPT_MACHINE_KEY_FLAG) != 0;
    Key->KeyUsage = NKP_ALLOW_ALL_USAGES;
    InitializeListHead(&Key->Properties);

    if (Algorithm)
        Key->Length = Algorithm->DefaultLength;

    if (Name)
    {
        Key->Name = NkpDuplicateString(Name);
        if (!Key->Name)
        {
            NkpFreeKeyObject(Key);
            return NTE_NO_MEMORY;
        }
    }

    *Result = Key;
    return ERROR_SUCCESS;
}

/* Rejects names in the reserved "\\~\" namespace */
static
BOOLEAN
NkpIsReservedName(
    _In_ LPCWSTR Name)
{
    return wcslen(Name) >= 4 && !_wcsnicmp(Name, L"\\\\~\\", 4);
}

/* Provider */

static
SECURITY_STATUS
WINAPI
NkpOpenProvider(
    _Out_ NCRYPT_PROV_HANDLE *phProvider,
    _In_ LPCWSTR pszProviderName,
    _In_ DWORD dwFlags)
{
    PNKP_PROVIDER Provider;
    SIZE_T Length;

    if (!phProvider)
        return NTE_INVALID_PARAMETER;
    if (dwFlags & ~NCRYPT_SILENT_FLAG)
        return NTE_BAD_FLAGS;
    if (!pszProviderName)
        return NTE_INVALID_PARAMETER;

    Length = (wcslen(pszProviderName) + 1) * sizeof(WCHAR);
    if (Length > 0xFFFF)
        return NTE_INVALID_PARAMETER;

    Provider = NkpAllocZero(sizeof(*Provider) + Length);
    if (!Provider)
        return NTE_NO_MEMORY;

    Provider->Magic = NKP_PROVIDER_MAGIC;
    Provider->Name = (PWSTR)(Provider + 1);
    memcpy(Provider->Name, pszProviderName, Length);

    *phProvider = (NCRYPT_PROV_HANDLE)Provider;
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
WINAPI
NkpFreeProvider(
    _In_ NCRYPT_PROV_HANDLE hProvider)
{
    PNKP_PROVIDER Provider = NkpValidateProvider(hProvider);

    if (!Provider)
        return NTE_INVALID_HANDLE;

    NkpFree(Provider->UseContext);
    NkpFree(Provider->AlternateLocation);
    Provider->Magic = 0;
    NkpFree(Provider);
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
WINAPI
NkpGetProviderProperty(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ LPCWSTR pszProperty,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    PNKP_PROVIDER Provider = NkpValidateProvider(hProvider);
    DWORD ImplType;

    if (!Provider)
        return NTE_INVALID_HANDLE;
    if (!pszProperty || NkpNameLength(pszProperty) > NKP_MAX_PROPERTY_NAME || !pcbResult)
        return NTE_INVALID_PARAMETER;
    if (dwFlags & ~NCRYPT_SILENT_FLAG)
        return NTE_BAD_FLAGS;

    if (!wcscmp(pszProperty, NCRYPT_IMPL_TYPE_PROPERTY))
    {
        ImplType = NCRYPT_IMPL_SOFTWARE_FLAG;
        if (!wcscmp(Provider->Name, MS_KEY_STORAGE_PROVIDER))
            ImplType |= NCRYPT_IMPL_VIRTUAL_ISOLATION_FLAG;
        return NkpReturnDword(ImplType, pbOutput, cbOutput, pcbResult);
    }
    if (!wcscmp(pszProperty, NCRYPT_MAX_NAME_LENGTH_PROPERTY))
        return NkpReturnDword(MAX_PATH, pbOutput, cbOutput, pcbResult);
    if (!wcscmp(pszProperty, NCRYPT_NAME_PROPERTY))
        return NkpReturnString(Provider->Name, pbOutput, cbOutput, pcbResult);
    if (!wcscmp(pszProperty, NCRYPT_VERSION_PROPERTY))
        return NkpReturnDword(0x10000, pbOutput, cbOutput, pcbResult);
    if (!wcscmp(pszProperty, NCRYPT_SECURITY_DESCR_SUPPORT_PROPERTY))
        return NkpReturnDword(1, pbOutput, cbOutput, pcbResult);
    if (!wcscmp(pszProperty, NCRYPT_USE_CONTEXT_PROPERTY))
    {
        if (!Provider->UseContext)
            return NTE_NOT_FOUND;
        return NkpReturnString(Provider->UseContext, pbOutput, cbOutput, pcbResult);
    }
    if (!wcscmp(pszProperty, NCRYPT_ALTERNATE_KEY_STORAGE_LOCATION_PROPERTY))
    {
        if (!Provider->AlternateLocation)
            return NTE_NOT_FOUND;
        return NkpReturnString(Provider->AlternateLocation, pbOutput, cbOutput, pcbResult);
    }

    return NTE_NOT_SUPPORTED;
}

/* Replaces an optional string member from a property value */
static
SECURITY_STATUS
NkpReplaceString(
    _Inout_ PWSTR *Target,
    _In_reads_bytes_opt_(Size) PBYTE Value,
    _In_ DWORD Size)
{
    PWSTR Copy;
    DWORD Chars;

    NkpFree(*Target);
    *Target = NULL;

    if (!Size)
        return ERROR_SUCCESS;
    if (Size < sizeof(WCHAR) || !Value)
        return NTE_INVALID_PARAMETER;

    Chars = Size / sizeof(WCHAR);
    Copy = NkpAlloc((Chars + 1) * sizeof(WCHAR));
    if (!Copy)
        return NTE_NO_MEMORY;

    memcpy(Copy, Value, Chars * sizeof(WCHAR));
    Copy[Chars] = UNICODE_NULL;
    *Target = Copy;
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
WINAPI
NkpSetProviderProperty(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ LPCWSTR pszProperty,
    _In_reads_bytes_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _In_ DWORD dwFlags)
{
    PNKP_PROVIDER Provider = NkpValidateProvider(hProvider);
    BOOLEAN Alternate;

    if (!Provider)
        return NTE_INVALID_HANDLE;
    if (!pszProperty || NkpNameLength(pszProperty) > NKP_MAX_PROPERTY_NAME)
        return NTE_INVALID_PARAMETER;

    Alternate = !wcscmp(pszProperty, NCRYPT_ALTERNATE_KEY_STORAGE_LOCATION_PROPERTY);
    if ((!pbInput && !Alternate) || cbInput > 0x7FFFFFFF)
        return NTE_INVALID_PARAMETER;
    if (dwFlags & ~NCRYPT_SILENT_FLAG)
        return NTE_BAD_FLAGS;

    if (!wcscmp(pszProperty, NCRYPT_USE_CONTEXT_PROPERTY))
        return NkpReplaceString(&Provider->UseContext, pbInput, cbInput);

    if (!wcscmp(pszProperty, NKP_CLIENT_PID_PROPERTY))
    {
        if (cbInput != sizeof(DWORD))
            return NTE_BAD_DATA;
        Provider->ClientProcessId = *(DWORD *)pbInput;
        return ERROR_SUCCESS;
    }

    if (!Alternate)
        return NTE_NOT_SUPPORTED;

    return NkpReplaceString(&Provider->AlternateLocation, pbInput, cbInput);
}

/* Keys */

static
SECURITY_STATUS
WINAPI
NkpOpenKey(
    _Inout_ NCRYPT_PROV_HANDLE hProvider,
    _Out_ NCRYPT_KEY_HANDLE *phKey,
    _In_ LPCWSTR pszKeyName,
    _In_opt_ DWORD dwLegacyKeySpec,
    _In_ DWORD dwFlags)
{
    PNKP_PROVIDER Provider = NkpValidateProvider(hProvider);
    SECURITY_STATUS Status;
    PNKP_KEY Key;

    if (!Provider)
        return NTE_INVALID_HANDLE;
    if (!phKey || !pszKeyName || !*pszKeyName)
        return NTE_INVALID_PARAMETER;
    if (dwFlags & ~(NCRYPT_MACHINE_KEY_FLAG | NCRYPT_SILENT_FLAG | 0x8000 | 0x4000))
        return NTE_BAD_FLAGS;
    if (dwLegacyKeySpec > AT_SIGNATURE)
        return NTE_INVALID_PARAMETER;
    if (NkpIsReservedName(pszKeyName))
        return NTE_INVALID_PARAMETER;

    Status = NkpCreateKeyObject(Provider, NULL, pszKeyName, dwLegacyKeySpec, dwFlags, &Key);
    if (Status != ERROR_SUCCESS)
        return Status;

    Status = NkpReadKey(Key);
    if (Status != ERROR_SUCCESS)
    {
        NkpFreeKeyObject(Key);
        return Status;
    }

    Key->Finalized = TRUE;
    Key->Persisted = TRUE;
    *phKey = (NCRYPT_KEY_HANDLE)Key;
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
WINAPI
NkpCreatePersistedKey(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _Out_ NCRYPT_KEY_HANDLE *phKey,
    _In_ LPCWSTR pszAlgId,
    _In_opt_ LPCWSTR pszKeyName,
    _In_ DWORD dwLegacyKeySpec,
    _In_ DWORD dwFlags)
{
    PNKP_PROVIDER Provider = NkpValidateProvider(hProvider);
    PCNKP_ALGORITHM Algorithm;
    SECURITY_STATUS Status;
    PNKP_KEY Key;

    if (!Provider)
        return NTE_INVALID_HANDLE;
    if (!phKey || !pszAlgId)
        return NTE_INVALID_PARAMETER;
    if (dwFlags & ~0x000740E0)
        return NTE_BAD_FLAGS;

    Algorithm = NkpFindAlgorithm(pszAlgId);
    if (!Algorithm)
        return NTE_NOT_SUPPORTED;

    if (dwLegacyKeySpec && !Algorithm->DefaultKeySpec && dwLegacyKeySpec > AT_SIGNATURE)
        return NTE_INVALID_PARAMETER;

    if (pszKeyName && NkpIsReservedName(pszKeyName))
        return NTE_INVALID_PARAMETER;

    Status = NkpCreateKeyObject(Provider, Algorithm, pszKeyName, dwLegacyKeySpec, dwFlags, &Key);
    if (Status != ERROR_SUCCESS)
        return Status;

    Key->CreatedHere = TRUE;
    *phKey = (NCRYPT_KEY_HANDLE)Key;
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
WINAPI
NkpFreeKey(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_KEY_HANDLE hKey)
{
    PNKP_KEY Key = NkpValidateKey(hKey);

    UNREFERENCED_PARAMETER(hProvider);

    if (!Key)
        return NTE_INVALID_HANDLE;

    NkpFreeKeyObject(Key);
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
WINAPI
NkpDeleteKey(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _Inout_ NCRYPT_KEY_HANDLE hKey,
    _In_ DWORD dwFlags)
{
    PNKP_KEY Key;

    if (!NkpValidateProvider(hProvider))
        return NTE_INVALID_HANDLE;
    Key = NkpValidateKey(hKey);
    if (!Key)
        return NTE_INVALID_HANDLE;
    if (dwFlags & ~NCRYPT_SILENT_FLAG)
        return NTE_BAD_FLAGS;

    /* The caller frees the object; this only removes what was stored */
    if (!Key->Persisted || !Key->Name)
        return ERROR_SUCCESS;

    return NkpDeleteKeyFile(Key);
}

/* Builds the BCrypt key for a key that has not been finalized yet */
static
SECURITY_STATUS
NkpGenerateKey(
    _Inout_ PNKP_KEY Key)
{
    PCNKP_ALGORITHM Exec = NkpExecAlgorithm(Key);
    BCRYPT_ALG_HANDLE Alg;
    SECURITY_STATUS Status;
    NTSTATUS NtStatus;
    DWORD Bits;

    Status = NkpGetAlgHandle(Exec, &Alg);
    if (Status != ERROR_SUCCESS)
        return Status;

    Bits = Exec->Curve ? Exec->MinLength : Key->Length;
    if (!Bits)
        return NTE_INVALID_PARAMETER;

    NtStatus = BCryptGenerateKeyPair(Alg, &Key->Handle, Bits, 0);
    if (!NT_SUCCESS(NtStatus))
        return NkpMapStatus(NtStatus);

    if (Key->Parameters)
    {
        NtStatus = BCryptSetProperty(Key->Handle, BCRYPT_DH_PARAMETERS, Key->Parameters, Key->ParametersSize, 0);
        if (!NT_SUCCESS(NtStatus))
            goto Fail;
    }

    NtStatus = BCryptFinalizeKeyPair(Key->Handle, 0);
    if (NT_SUCCESS(NtStatus))
    {
        Key->Length = Bits;
        return ERROR_SUCCESS;
    }

Fail:
    BCryptDestroyKey(Key->Handle);
    Key->Handle = NULL;
    return NkpMapStatus(NtStatus);
}

static
SECURITY_STATUS
WINAPI
NkpFinalizeKey(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_ DWORD dwFlags)
{
    SECURITY_STATUS Status;
    BOOLEAN Exists;
    PNKP_KEY Key;

    if (!NkpValidateProvider(hProvider))
        return NTE_INVALID_HANDLE;
    Key = NkpValidateKey(hKey);
    if (!Key)
        return NTE_INVALID_HANDLE;
    if (dwFlags & ~(NCRYPT_SILENT_FLAG | NCRYPT_NO_KEY_VALIDATION | NCRYPT_WRITE_KEY_TO_LEGACY_STORE_FLAG | 0x8000))
        return NTE_BAD_FLAGS;
    if (Key->Finalized)
        return NTE_BAD_KEY_STATE;
    if (!Key->Algorithm)
        return NTE_BAD_KEY_STATE;

    /* A generic ECC name needs its curve before the key can exist */
    if (!Key->Algorithm->Curve && Key->Algorithm->Group[0] == L'E' && !Key->CurveAlgorithm)
        return NTE_INVALID_PARAMETER;

    if (Key->Name && !(Key->CreateFlags & NCRYPT_OVERWRITE_KEY_FLAG))
    {
        Status = NkpKeyFileExists(Key, &Exists);
        if (Status != ERROR_SUCCESS)
            return Status;
        if (Exists)
            return NTE_EXISTS;
    }

    if (Key->PendingBlob)
    {
        Status = NkpImportKeyBlob(Key, Key->PendingBlobType, Key->PendingBlob, Key->PendingBlobSize);
        if (Status != ERROR_SUCCESS)
            return Status;

        SecureZeroMemory(Key->PendingBlob, Key->PendingBlobSize);
        NkpFree(Key->PendingBlob);
        Key->PendingBlob = NULL;
        Key->PendingBlobSize = 0;
    }
    else
    {
        Status = NkpGenerateKey(Key);
        if (Status != ERROR_SUCCESS)
            return Status;
    }

    if (Key->Name)
    {
        Status = NkpWriteKey(Key);
        if (Status != ERROR_SUCCESS)
            return Status;
        Key->Persisted = TRUE;

        if (Key->PendingSddl)
        {
            Status = NkpSetKeyFileSecurity(Key, Key->PendingSddl, Key->PendingSddlFlags);
            NkpFree(Key->PendingSddl);
            Key->PendingSddl = NULL;
            if (Status != ERROR_SUCCESS)
                return Status;
        }
    }

    Key->Finalized = TRUE;
    return ERROR_SUCCESS;
}

/* Properties */

static
SECURITY_STATUS
NkpQueryBCryptDword(
    _In_ BCRYPT_KEY_HANDLE Handle,
    _In_ LPCWSTR Name,
    _Out_ DWORD *Value)
{
    ULONG Result;
    NTSTATUS Status;

    Status = BCryptGetProperty(Handle, Name, (PUCHAR)Value, sizeof(*Value), &Result, 0);
    return NkpMapStatus(Status);
}

/* ECC curve parameters: the BCRYPT_ECC_PARAMETER_HEADER layout for the NIST curves is not kept, only the name */
static
LPCWSTR
NkpCurveName(
    _In_ PNKP_KEY Key)
{
    PCNKP_ALGORITHM Exec = NkpExecAlgorithm(Key);

    return Exec->Curve;
}

static
SECURITY_STATUS
WINAPI
NkpGetKeyProperty(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_ LPCWSTR pszProperty,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    NCRYPT_SUPPORTED_LENGTHS Lengths;
    PCNKP_ALGORITHM Algorithm;
    PNKP_PROPERTY Property;
    LPCWSTR Curve;
    DWORD Value;
    PNKP_KEY Key;
    BOOLEAN IsSd;

    if (!NkpValidateProvider(hProvider))
        return NTE_INVALID_HANDLE;
    Key = NkpValidateKey(hKey);
    if (!Key)
        return NTE_INVALID_HANDLE;
    if (!pszProperty || NkpNameLength(pszProperty) > NKP_MAX_PROPERTY_NAME || !pcbResult)
        return NTE_INVALID_PARAMETER;

    IsSd = !wcscmp(pszProperty, NCRYPT_SECURITY_DESCR_PROPERTY);
    if (IsSd)
    {
        if (!(dwFlags & ~NCRYPT_SILENT_FLAG) || (dwFlags & 0xFFFFFFA0))
            return NTE_BAD_FLAGS;
    }
    else if (dwFlags & ~(NCRYPT_SILENT_FLAG | NCRYPT_PERSIST_ONLY_FLAG))
    {
        return NTE_BAD_FLAGS;
    }

    /* Persisted values only */
    if (dwFlags & NCRYPT_PERSIST_ONLY_FLAG)
    {
        Property = NkpFindProperty(Key, pszProperty);
        if (!Property || !Property->Persist)
            return NTE_NOT_FOUND;
        return NkpReturnBytes(Property->Value, Property->Size, pbOutput, cbOutput, pcbResult);
    }

    Algorithm = Key->Algorithm;

    if (!wcscmp(pszProperty, NCRYPT_ALGORITHM_PROPERTY))
        return Algorithm ? NkpReturnString(Algorithm->Name, pbOutput, cbOutput, pcbResult) : NTE_BAD_KEY_STATE;
    if (!wcscmp(pszProperty, NCRYPT_ALGORITHM_GROUP_PROPERTY))
        return Algorithm ? NkpReturnString(Algorithm->Group, pbOutput, cbOutput, pcbResult) : NTE_BAD_KEY_STATE;
    if (!wcscmp(pszProperty, NCRYPT_NAME_PROPERTY) || !wcscmp(pszProperty, NCRYPT_UNIQUE_NAME_PROPERTY))
    {
        if (!Key->Name)
            return NTE_NOT_SUPPORTED;
        return NkpReturnString(Key->Name, pbOutput, cbOutput, pcbResult);
    }
    if (!wcscmp(pszProperty, NCRYPT_LENGTH_PROPERTY))
    {
        if (Key->Handle && NkpQueryBCryptDword(Key->Handle, BCRYPT_KEY_STRENGTH, &Value) == ERROR_SUCCESS)
            return NkpReturnDword(Value, pbOutput, cbOutput, pcbResult);
        return NkpReturnDword(Key->Length, pbOutput, cbOutput, pcbResult);
    }
    if (!wcscmp(pszProperty, NCRYPT_LENGTHS_PROPERTY))
    {
        if (!Algorithm)
            return NTE_BAD_KEY_STATE;
        Lengths.dwMinLength = Algorithm->MinLength;
        Lengths.dwMaxLength = Algorithm->MaxLength;
        Lengths.dwIncrement = Algorithm->Increment;
        Lengths.dwDefaultLength = Algorithm->DefaultLength;
        return NkpReturnBytes(&Lengths, sizeof(Lengths), pbOutput, cbOutput, pcbResult);
    }
    if (!wcscmp(pszProperty, NCRYPT_BLOCK_LENGTH_PROPERTY))
    {
        if (!Algorithm || Algorithm->Class != NKP_CLASS_ASYMMETRIC)
            return NTE_NOT_SUPPORTED;
        return NkpReturnDword((Key->Length + 7) / 8, pbOutput, cbOutput, pcbResult);
    }
    if (!wcscmp(pszProperty, NCRYPT_SIGNATURE_LENGTH_PROPERTY) || !wcscmp(pszProperty, NCRYPT_PUBLIC_LENGTH_PROPERTY))
    {
        if (!Key->Handle)
            return NTE_BAD_KEY_STATE;
        if (NkpQueryBCryptDword(Key->Handle, pszProperty, &Value) != ERROR_SUCCESS)
            Value = Key->Length;
        return NkpReturnDword(Value, pbOutput, cbOutput, pcbResult);
    }
    if (!wcscmp(pszProperty, NCRYPT_EXPORT_POLICY_PROPERTY))
        return NkpReturnDword(Key->ExportPolicy, pbOutput, cbOutput, pcbResult);
    if (!wcscmp(pszProperty, NCRYPT_KEY_USAGE_PROPERTY))
        return NkpReturnDword(Key->KeyUsage, pbOutput, cbOutput, pcbResult);
    if (!wcscmp(pszProperty, NCRYPT_KEY_TYPE_PROPERTY))
        return NkpReturnDword(Key->Machine ? NCRYPT_MACHINE_KEY_FLAG : 0, pbOutput, cbOutput, pcbResult);
    if (!wcscmp(pszProperty, NCRYPT_IMPL_TYPE_PROPERTY))
        return NkpReturnDword(NCRYPT_IMPL_SOFTWARE_FLAG, pbOutput, cbOutput, pcbResult);
    if (!wcscmp(pszProperty, NCRYPT_ECC_CURVE_NAME_PROPERTY))
    {
        if (!Algorithm || Algorithm->Group[0] != L'E')
            return NTE_NOT_SUPPORTED;
        Curve = NkpCurveName(Key);
        if (!Curve)
            return NTE_NOT_FOUND;
        return NkpReturnString(Curve, pbOutput, cbOutput, pcbResult);
    }
    if (!wcscmp(pszProperty, NCRYPT_DH_PARAMETERS_PROPERTY))
    {
        if (Key->Parameters)
            return NkpReturnBytes(Key->Parameters, Key->ParametersSize, pbOutput, cbOutput, pcbResult);
        if (!Key->Handle || !Algorithm || wcscmp(Algorithm->Group, NCRYPT_DH_ALGORITHM_GROUP))
            return NTE_NOT_SUPPORTED;
        return NkpMapStatus(BCryptGetProperty(Key->Handle, BCRYPT_DH_PARAMETERS, pbOutput, cbOutput, pcbResult, 0));
    }
    if (IsSd)
    {
        if (!Key->Name)
            return NTE_NOT_SUPPORTED;
        if (!Key->Persisted)
            return NTE_BAD_KEY_STATE;
        return NkpGetKeyFileSecurity(Key, dwFlags & 0x1F, pbOutput, cbOutput, pcbResult);
    }
    if (!wcscmp(pszProperty, NCRYPT_PROVIDER_HANDLE_PROPERTY))
        return NkpReturnBytes(&Key->Provider, sizeof(Key->Provider), pbOutput, cbOutput, pcbResult);

    Property = NkpFindProperty(Key, pszProperty);
    if (!Property)
        return NTE_NOT_FOUND;
    return NkpReturnBytes(Property->Value, Property->Size, pbOutput, cbOutput, pcbResult);
}

static
SECURITY_STATUS
NkpSetCurveName(
    _Inout_ PNKP_KEY Key,
    _In_reads_bytes_(Size) PBYTE Value,
    _In_ DWORD Size)
{
    PCNKP_ALGORITHM Curve;
    WCHAR Name[64];
    ULONG Index;

    if (Key->Finalized)
        return NTE_BAD_KEY_STATE;
    if (!Key->Algorithm || Key->Algorithm->Curve || Key->Algorithm->Group[0] != L'E')
        return NTE_NOT_SUPPORTED;
    if (Size < sizeof(WCHAR) || Size > sizeof(Name))
        return NTE_INVALID_PARAMETER;

    memcpy(Name, Value, Size);
    Name[Size / sizeof(WCHAR) - 1] = UNICODE_NULL;

    for (Index = 0; Index < ARRAYSIZE(NkpCurveNames); Index++)
    {
        if (!_wcsicmp(NkpCurveNames[Index].Name, Name))
        {
            Curve = NkpFindCurveAlgorithm(Key->Algorithm->Group, NkpCurveNames[Index].Bits);
            if (!Curve)
                break;
            Key->CurveAlgorithm = Curve;
            Key->Length = Curve->MinLength;
            return ERROR_SUCCESS;
        }
    }
    return NTE_NOT_SUPPORTED;
}

static
SECURITY_STATUS
WINAPI
NkpSetKeyProperty(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _Inout_ NCRYPT_KEY_HANDLE hKey,
    _In_ LPCWSTR pszProperty,
    _In_reads_bytes_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _In_ DWORD dwFlags)
{
    PCNKP_ALGORITHM Algorithm;
    SECURITY_STATUS Status;
    BOOLEAN Persist;
    DWORD Value;
    PNKP_KEY Key;

    if (!NkpValidateProvider(hProvider))
        return NTE_INVALID_HANDLE;
    Key = NkpValidateKey(hKey);
    if (!Key)
        return NTE_INVALID_HANDLE;
    if (!pszProperty || NkpNameLength(pszProperty) > NKP_MAX_PROPERTY_NAME)
        return NTE_INVALID_PARAMETER;

    if (!wcscmp(pszProperty, NCRYPT_SECURITY_DESCR_PROPERTY))
    {
        if (!(dwFlags & ~NCRYPT_SILENT_FLAG) || (dwFlags & 0x7FFFFFA0))
            return NTE_BAD_FLAGS;
        if (!pbInput || cbInput > 0x7FFFFFFF || cbInput < sizeof(WCHAR))
            return NTE_INVALID_PARAMETER;
        if (!Key->Name)
            return NTE_NOT_SUPPORTED;

        if (Key->Persisted)
            return NkpSetKeyFileSecurity(Key, (LPCWSTR)pbInput, dwFlags & 0x1F);

        Status = NkpReplaceString(&Key->PendingSddl, pbInput, cbInput);
        Key->PendingSddlFlags = dwFlags & 0x1F;
        return Status;
    }

    if (dwFlags & 0x3FFFFFBF)
        return NTE_BAD_FLAGS;
    if (!pbInput || cbInput > 0x7FFFFFFF)
        return NTE_INVALID_PARAMETER;

    Persist = (dwFlags & NCRYPT_PERSIST_FLAG) != 0;
    Algorithm = Key->Algorithm;

    if (!wcscmp(pszProperty, NCRYPT_EXPORT_POLICY_PROPERTY))
    {
        if (cbInput != sizeof(DWORD))
            return NTE_BAD_DATA;
        if (Key->Finalized)
            return NTE_BAD_KEY_STATE;
        Value = *(DWORD *)pbInput;
        if (Value & ~0x1F)
            return NTE_NOT_SUPPORTED;
        if (Key->PublicOnly && Value)
            return NTE_NOT_SUPPORTED;
        Key->ExportPolicy = Value;
        return ERROR_SUCCESS;
    }

    if (!wcscmp(pszProperty, NCRYPT_KEY_USAGE_PROPERTY))
    {
        if (cbInput != sizeof(DWORD))
            return NTE_BAD_DATA;
        Value = *(DWORD *)pbInput;
        if (Value != NKP_ALLOW_ALL_USAGES && (Value & 0x10))
            return NTE_INVALID_PARAMETER;
        if (Key->Finalized)
            return NTE_BAD_KEY_STATE;
        Key->KeyUsage = Value;
        return ERROR_SUCCESS;
    }

    if (!wcscmp(pszProperty, NCRYPT_LENGTH_PROPERTY))
    {
        if (!Algorithm || Algorithm->Curve)
            return NTE_NOT_SUPPORTED;
        if (cbInput != sizeof(DWORD))
            return NTE_BAD_DATA;
        if (Key->Finalized)
            return NTE_BAD_KEY_STATE;
        Value = *(DWORD *)pbInput;
        if (Algorithm->Group[0] == L'E')
            return NTE_INVALID_PARAMETER;
        if (Value < Algorithm->MinLength || Value > Algorithm->MaxLength)
            return NTE_NOT_SUPPORTED;
        if (Algorithm->Increment && (Value % Algorithm->Increment))
            return NTE_NOT_SUPPORTED;
        Key->Length = Value;
        return ERROR_SUCCESS;
    }

    if (!wcscmp(pszProperty, NCRYPT_ECC_CURVE_NAME_PROPERTY))
        return NkpSetCurveName(Key, pbInput, cbInput);

    if (!wcscmp(pszProperty, NCRYPT_DH_PARAMETERS_PROPERTY))
    {
        if (!Algorithm || wcscmp(Algorithm->Group, NCRYPT_DH_ALGORITHM_GROUP))
            return NTE_NOT_SUPPORTED;
        if (Key->Finalized)
            return NTE_BAD_KEY_STATE;

        NkpFree(Key->Parameters);
        Key->Parameters = NkpAlloc(cbInput);
        if (!Key->Parameters)
            return NTE_NO_MEMORY;
        memcpy(Key->Parameters, pbInput, cbInput);
        Key->ParametersSize = cbInput;
        if (cbInput >= sizeof(BCRYPT_DH_PARAMETER_HEADER))
            Key->Length = ((BCRYPT_DH_PARAMETER_HEADER *)pbInput)->cbKeyLength * 8;
        return ERROR_SUCCESS;
    }

    if (!wcscmp(pszProperty, NCRYPT_UI_POLICY_PROPERTY))
    {
        if (cbInput < 3 * sizeof(DWORD))
            return NTE_BAD_DATA;
        if (((DWORD *)pbInput)[1] & ~7)
            return NTE_INVALID_PARAMETER;
        return NkpSetProperty(Key, NKP_PROPID_UI_POLICY, pszProperty, pbInput, cbInput, !Key->Finalized, TRUE);
    }

    if (!wcscmp(pszProperty, NCRYPT_WINDOW_HANDLE_PROPERTY))
    {
        if (cbInput != sizeof(HWND))
            return NTE_BAD_DATA;
        return NkpSetProperty(Key, NKP_PROPID_CUSTOM, pszProperty, pbInput, cbInput, FALSE, FALSE);
    }

    if (!wcscmp(pszProperty, NCRYPT_USE_CONTEXT_PROPERTY))
        return NkpSetProperty(Key, NKP_PROPID_CUSTOM, pszProperty, pbInput, cbInput, FALSE, FALSE);

    /* Names the provider owns cannot be shadowed by custom values */
    if (!wcscmp(pszProperty, NCRYPT_NAME_PROPERTY) ||
        !wcscmp(pszProperty, NCRYPT_UNIQUE_NAME_PROPERTY) ||
        !wcscmp(pszProperty, NCRYPT_ALGORITHM_PROPERTY) ||
        !wcscmp(pszProperty, NCRYPT_ALGORITHM_GROUP_PROPERTY) ||
        !wcscmp(pszProperty, NCRYPT_LENGTHS_PROPERTY) ||
        !wcscmp(pszProperty, NCRYPT_KEY_TYPE_PROPERTY) ||
        !wcscmp(pszProperty, NCRYPT_IMPL_TYPE_PROPERTY))
    {
        return NTE_NOT_SUPPORTED;
    }

    Status = NkpSetProperty(Key, NKP_PROPID_CUSTOM, pszProperty, pbInput, cbInput, Persist, Persist);
    if (Status != ERROR_SUCCESS || !Persist || !Key->Persisted)
        return Status;

    /* A persisted custom value on a stored key goes to the file now */
    return NkpWriteKey(Key);
}

/* Operations */

static
SECURITY_STATUS
NkpCheckPadding(
    _In_ DWORD Flags,
    _In_opt_ PVOID PaddingInfo)
{
    if ((Flags & NCRYPT_PAD_OAEP_FLAG) && !PaddingInfo)
        return NTE_INVALID_PARAMETER;
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
WINAPI
NkpEncrypt(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_reads_bytes_opt_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _In_opt_ VOID *pPaddingInfo,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    PNKP_KEY Key;
    NTSTATUS Status;
    ULONG Result = 0;

    if (!NkpValidateProvider(hProvider))
        return NTE_INVALID_HANDLE;
    Key = NkpValidateKey(hKey);
    if (!Key)
        return NTE_INVALID_HANDLE;
    if (!Key->Finalized || !Key->Handle)
        return NTE_BAD_KEY_STATE;
    if (!pcbResult)
        return NTE_INVALID_PARAMETER;
    if (dwFlags & 0xFFFFFFA8)
        return NTE_BAD_FLAGS;
    if (Key->Algorithm->Class != NKP_CLASS_ASYMMETRIC)
        return NTE_BAD_ALGID;
    if (dwFlags & 0x10)
        return NTE_BAD_FLAGS;
    if (NkpCheckPadding(dwFlags, pPaddingInfo) != ERROR_SUCCESS)
        return NTE_INVALID_PARAMETER;

    Status = BCryptEncrypt(Key->Handle, pbInput, cbInput, pPaddingInfo, NULL, 0, pbOutput, cbOutput, &Result,
                           dwFlags & ~NCRYPT_SILENT_FLAG);
    *pcbResult = Result;
    return NkpMapStatus(Status);
}

static
SECURITY_STATUS
WINAPI
NkpDecrypt(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_reads_bytes_opt_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _In_opt_ VOID *pPaddingInfo,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    PNKP_KEY Key;
    NTSTATUS Status;
    ULONG Result = 0;

    if (!NkpValidateProvider(hProvider))
        return NTE_INVALID_HANDLE;
    Key = NkpValidateKey(hKey);
    if (!Key)
        return NTE_INVALID_HANDLE;
    if (!pcbResult)
        return NTE_INVALID_PARAMETER;
    if (dwFlags & 0xFFFFFFA8)
        return NTE_BAD_FLAGS;
    if (!Key->Algorithm || Key->Algorithm->Class != NKP_CLASS_ASYMMETRIC)
        return NTE_BAD_ALGID;
    if (!(Key->KeyUsage & NCRYPT_ALLOW_DECRYPT_FLAG))
        return NTE_PERM;
    if (dwFlags & 0x10)
        return NTE_INVALID_PARAMETER;
    if (!Key->Finalized || !Key->Handle || Key->PublicOnly)
        return NTE_BAD_KEY_STATE;
    if (NkpCheckPadding(dwFlags, pPaddingInfo) != ERROR_SUCCESS)
        return NTE_INVALID_PARAMETER;

    Status = BCryptDecrypt(Key->Handle, pbInput, cbInput, pPaddingInfo, NULL, 0, pbOutput, cbOutput, &Result,
                           dwFlags & ~NCRYPT_SILENT_FLAG);
    *pcbResult = Result;
    return NkpMapStatus(Status);
}

/* ECDH keys sign through an ECDSA copy of the same private key */
static
SECURITY_STATUS
NkpGetSignHandle(
    _Inout_ PNKP_KEY Key,
    _Out_ BCRYPT_KEY_HANDLE *Handle)
{
    PCNKP_ALGORITHM Exec = NkpExecAlgorithm(Key);
    PCNKP_ALGORITHM Signer;
    BCRYPT_ECCKEY_BLOB *Header;
    BCRYPT_ALG_HANDLE Alg;
    SECURITY_STATUS Status;
    LPCWSTR BlobType;
    NTSTATUS NtStatus;
    ULONG Size = 0;
    PBYTE Blob;

    if (wcscmp(Exec->Group, NCRYPT_ECDH_ALGORITHM_GROUP))
    {
        *Handle = Key->Handle;
        return ERROR_SUCCESS;
    }

    if (Key->SignHandle)
    {
        *Handle = Key->SignHandle;
        return ERROR_SUCCESS;
    }

    Signer = NkpFindCurveAlgorithm(NCRYPT_ECDSA_ALGORITHM_GROUP, Exec->MinLength);
    if (!Signer)
        return NTE_NOT_SUPPORTED;

    Status = NkpGetAlgHandle(Signer, &Alg);
    if (Status != ERROR_SUCCESS)
        return Status;

    BlobType = Key->PublicOnly ? BCRYPT_ECCPUBLIC_BLOB : BCRYPT_ECCPRIVATE_BLOB;
    NtStatus = BCryptExportKey(Key->Handle, NULL, BlobType, NULL, 0, &Size, 0);
    if (!NT_SUCCESS(NtStatus))
        return NkpMapStatus(NtStatus);

    Blob = NkpAlloc(Size);
    if (!Blob)
        return NTE_NO_MEMORY;

    NtStatus = BCryptExportKey(Key->Handle, NULL, BlobType, Blob, Size, &Size, 0);
    if (NT_SUCCESS(NtStatus))
    {
        /* ECDH and ECDSA magics differ only in the third byte: 'K' versus 'S' */
        Header = (BCRYPT_ECCKEY_BLOB *)Blob;
        Header->dwMagic = (Header->dwMagic & ~0xFF0000) | ('S' << 16);
        NtStatus = BCryptImportKeyPair(Alg, NULL, BlobType, &Key->SignHandle, Blob, Size, 0);
    }

    SecureZeroMemory(Blob, Size);
    NkpFree(Blob);
    if (!NT_SUCCESS(NtStatus))
        return NkpMapStatus(NtStatus);

    *Handle = Key->SignHandle;
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
WINAPI
NkpSignHash(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_opt_ VOID *pPaddingInfo,
    _In_reads_bytes_(cbHashValue) PBYTE pbHashValue,
    _In_ DWORD cbHashValue,
    _Out_writes_bytes_to_opt_(cbSignature, *pcbResult) PBYTE pbSignature,
    _In_ DWORD cbSignature,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    BCRYPT_KEY_HANDLE Handle;
    SECURITY_STATUS Status;
    NTSTATUS NtStatus;
    BOOLEAN IsRsa;
    ULONG Result = 0;
    DWORD Length;
    PNKP_KEY Key;

    if (!NkpValidateProvider(hProvider))
        return NTE_INVALID_HANDLE;
    Key = NkpValidateKey(hKey);
    if (!Key)
        return NTE_INVALID_HANDLE;
    if (!pcbResult)
        return NTE_INVALID_PARAMETER;
    if (dwFlags & 0xFFFFFF15)
        return NTE_BAD_FLAGS;
    if (!(Key->KeyUsage & NCRYPT_ALLOW_SIGNING_FLAG))
        return NTE_PERM;
    if (!Key->Finalized || !Key->Handle || !Key->Algorithm)
        return NTE_BAD_KEY_STATE;

    IsRsa = Key->Algorithm->TypeId == 0x30001;
    if (!IsRsa && (pPaddingInfo || (dwFlags & (NCRYPT_PAD_PKCS1_FLAG | NCRYPT_PAD_PSS_FLAG))))
        return NTE_INVALID_PARAMETER;
    if (Key->PublicOnly)
        return NTE_BAD_KEY_STATE;

    Status = NkpGetSignHandle(Key, &Handle);
    if (Status != ERROR_SUCCESS)
        return Status;

    if (!pbSignature)
    {
        if (NkpQueryBCryptDword(Handle, BCRYPT_SIGNATURE_LENGTH, &Length) == ERROR_SUCCESS)
        {
            *pcbResult = Length;
            return ERROR_SUCCESS;
        }
    }

    if (!pbHashValue || !cbHashValue)
        return NTE_INVALID_PARAMETER;

    NtStatus = BCryptSignHash(Handle, pPaddingInfo, pbHashValue, cbHashValue, pbSignature, cbSignature, &Result,
                              dwFlags & ~NCRYPT_SILENT_FLAG);
    *pcbResult = Result;
    return NkpMapStatus(NtStatus);
}

static
SECURITY_STATUS
WINAPI
NkpVerifySignature(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_opt_ VOID *pPaddingInfo,
    _In_reads_bytes_(cbHashValue) PBYTE pbHashValue,
    _In_ DWORD cbHashValue,
    _In_reads_bytes_(cbSignature) PBYTE pbSignature,
    _In_ DWORD cbSignature,
    _In_ DWORD dwFlags)
{
    BCRYPT_KEY_HANDLE Handle;
    SECURITY_STATUS Status;
    NTSTATUS NtStatus;
    PNKP_KEY Key;

    if (!NkpValidateProvider(hProvider))
        return NTE_INVALID_HANDLE;
    Key = NkpValidateKey(hKey);
    if (!Key)
        return NTE_INVALID_HANDLE;
    if (!pbHashValue || !pbSignature)
        return NTE_INVALID_PARAMETER;
    if (dwFlags & 0xFFFFFF15)
        return NTE_BAD_FLAGS;
    if (!Key->Finalized || !Key->Handle || !Key->Algorithm)
        return NTE_BAD_KEY_STATE;
    if (!wcscmp(Key->Algorithm->Group, NCRYPT_DH_ALGORITHM_GROUP))
        return NTE_BAD_ALGID;

    Status = NkpGetSignHandle(Key, &Handle);
    if (Status != ERROR_SUCCESS)
        return Status;

    NtStatus = BCryptVerifySignature(Handle, pPaddingInfo, pbHashValue, cbHashValue, pbSignature, cbSignature,
                                     dwFlags & ~NCRYPT_SILENT_FLAG);
    return NkpMapStatus(NtStatus);
}

static
SECURITY_STATUS
WINAPI
NkpIsAlgSupported(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ LPCWSTR pszAlgId,
    _In_ DWORD dwFlags)
{
    if (!NkpValidateProvider(hProvider))
        return NTE_INVALID_HANDLE;
    if (!pszAlgId)
        return NTE_INVALID_PARAMETER;
    if (dwFlags & ~NCRYPT_SILENT_FLAG)
        return NTE_BAD_FLAGS;

    return NkpFindAlgorithm(pszAlgId) ? ERROR_SUCCESS : NTE_NOT_SUPPORTED;
}

/* Class bits as NCryptEnumAlgorithms takes them */
static
DWORD
NkpOperationBit(
    _In_ PCNKP_ALGORITHM Algorithm)
{
    return Algorithm->Operations;
}

static
SECURITY_STATUS
WINAPI
NkpEnumAlgorithms(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ DWORD dwAlgClass,
    _Out_ DWORD *pdwAlgCount,
    _Outptr_result_buffer_(*pdwAlgCount) NCryptAlgorithmName **ppAlgList,
    _In_ DWORD dwFlags)
{
    NCryptAlgorithmName *List;
    SIZE_T Bytes;
    PWCHAR Strings;
    ULONG Index;
    DWORD Count;
    DWORD Mask;

    if (!NkpValidateProvider(hProvider))
        return NTE_INVALID_HANDLE;
    if (!pdwAlgCount || !ppAlgList)
        return NTE_INVALID_PARAMETER;
    if (dwFlags & ~NCRYPT_SILENT_FLAG)
        return NTE_BAD_FLAGS;

    Mask = dwAlgClass;
    if (!Mask)
        Mask = NCRYPT_CIPHER_OPERATION | NCRYPT_HASH_OPERATION | NCRYPT_ASYMMETRIC_ENCRYPTION_OPERATION |
               NCRYPT_SECRET_AGREEMENT_OPERATION | NCRYPT_SIGNATURE_OPERATION;
    if (Mask & ~(NCRYPT_CIPHER_OPERATION | NCRYPT_HASH_OPERATION | NCRYPT_ASYMMETRIC_ENCRYPTION_OPERATION |
                 NCRYPT_SECRET_AGREEMENT_OPERATION | NCRYPT_SIGNATURE_OPERATION | NCRYPT_KEY_DERIVATION_OPERATION))
    {
        return NTE_INVALID_PARAMETER;
    }

    Count = 0;
    Bytes = 0;
    for (Index = 0; Index < ARRAYSIZE(NkpAlgorithms); Index++)
    {
        if (!(NkpOperationBit(&NkpAlgorithms[Index]) & Mask))
            continue;
        Count++;
        Bytes += sizeof(*List) + (wcslen(NkpAlgorithms[Index].Name) + 1) * sizeof(WCHAR);
    }

    if (!Count)
    {
        *pdwAlgCount = 0;
        *ppAlgList = NULL;
        return NTE_NOT_SUPPORTED;
    }

    List = NkpAlloc(Bytes);
    if (!List)
        return NTE_NO_MEMORY;

    Strings = (PWCHAR)(List + Count);
    Count = 0;
    for (Index = 0; Index < ARRAYSIZE(NkpAlgorithms); Index++)
    {
        PCNKP_ALGORITHM Algorithm = &NkpAlgorithms[Index];

        if (!(NkpOperationBit(Algorithm) & Mask))
            continue;

        List[Count].pszName = Strings;
        List[Count].dwClass = Algorithm->Class;
        List[Count].dwAlgOperations = Algorithm->Operations;
        List[Count].dwFlags = 0;
        wcscpy(Strings, Algorithm->Name);
        Strings += wcslen(Algorithm->Name) + 1;
        Count++;
    }

    *pdwAlgCount = Count;
    *ppAlgList = List;
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
WINAPI
NkpEnumKeys(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_opt_ LPCWSTR pszScope,
    _Outptr_ NCryptKeyName **ppKeyName,
    _Inout_ PVOID *ppEnumState,
    _In_ DWORD dwFlags)
{
    PNKP_ENUM_STATE State;
    SECURITY_STATUS Status;

    UNREFERENCED_PARAMETER(pszScope);

    if (!NkpValidateProvider(hProvider))
        return NTE_INVALID_HANDLE;
    if (!ppKeyName || !ppEnumState)
        return NTE_INVALID_PARAMETER;
    if (dwFlags & ~(NCRYPT_MACHINE_KEY_FLAG | NCRYPT_SILENT_FLAG))
        return NTE_BAD_FLAGS;

    State = *ppEnumState;
    if (!State)
    {
        State = NkpAllocZero(sizeof(*State));
        if (!State)
            return NTE_NO_MEMORY;
        State->Magic = NKP_ENUM_MAGIC;
        State->Machine = (dwFlags & NCRYPT_MACHINE_KEY_FLAG) != 0;
        State->Find = INVALID_HANDLE_VALUE;
        *ppEnumState = State;
    }
    else if (State->Magic != NKP_ENUM_MAGIC)
    {
        return NTE_INVALID_PARAMETER;
    }

    Status = NkpEnumNextKey(State, ppKeyName);
    return Status;
}

static
SECURITY_STATUS
WINAPI
NkpFreeBuffer(
    _Pre_notnull_ PVOID pvInput)
{
    if (!pvInput)
        return NTE_INVALID_PARAMETER;

    /* Enumeration state is freed through here too */
    if (NkpIsEnumState(pvInput))
    {
        NkpCloseEnum(pvInput);
        return ERROR_SUCCESS;
    }

    NkpFree(pvInput);
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
WINAPI
NkpImportKey(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_opt_ NCRYPT_KEY_HANDLE hImportKey,
    _In_ LPCWSTR pszBlobType,
    _In_opt_ NCryptBufferDesc *pParameterList,
    _Out_ NCRYPT_KEY_HANDLE *phKey,
    _In_reads_bytes_(cbData) PBYTE pbData,
    _In_ DWORD cbData,
    _In_ DWORD dwFlags)
{
    PNKP_PROVIDER Provider = NkpValidateProvider(hProvider);
    PCNKP_ALGORITHM Algorithm;
    SECURITY_STATUS Status;
    LPCWSTR KeyName = NULL;
    ULONG Index;
    PNKP_KEY Key;

    if (!Provider)
        return NTE_INVALID_HANDLE;
    if (!phKey || !pszBlobType || !pbData || !cbData)
        return NTE_INVALID_PARAMETER;
    if (dwFlags & 0xFFF89917)
        return NTE_BAD_FLAGS;
    if (hImportKey && !NkpValidateKey(hImportKey))
        return NTE_INVALID_HANDLE;
    if (hImportKey)
        return NTE_NOT_SUPPORTED;

    if (pParameterList)
    {
        if (pParameterList->ulVersion != NCRYPTBUFFER_VERSION)
            return NTE_INVALID_PARAMETER;
        for (Index = 0; Index < pParameterList->cBuffers; Index++)
        {
            NCryptBuffer *Buffer = &pParameterList->pBuffers[Index];

            if (Buffer->BufferType == NCRYPTBUFFER_PKCS_KEY_NAME && Buffer->pvBuffer && Buffer->cbBuffer >= sizeof(WCHAR))
                KeyName = Buffer->pvBuffer;
        }
    }

    Status = NkpAlgorithmFromBlob(pszBlobType, pbData, cbData, &Algorithm);
    if (Status != ERROR_SUCCESS)
        return Status;

    if (KeyName && NkpIsReservedName(KeyName))
        return NTE_INVALID_PARAMETER;

    Status = NkpCreateKeyObject(Provider, Algorithm, KeyName, Algorithm->DefaultKeySpec, dwFlags, &Key);
    if (Status != ERROR_SUCCESS)
        return Status;

    Key->CreatedHere = TRUE;
    Key->PublicOnly = !NkpIsPrivateBlobType(pszBlobType);

    if (dwFlags & NCRYPT_DO_NOT_FINALIZE_FLAG)
    {
        Key->PendingBlob = NkpAlloc(cbData);
        if (!Key->PendingBlob)
        {
            NkpFreeKeyObject(Key);
            return NTE_NO_MEMORY;
        }
        memcpy(Key->PendingBlob, pbData, cbData);
        Key->PendingBlobSize = cbData;
        Key->PendingBlobType = NkpCanonicalBlobType(pszBlobType);

        *phKey = (NCRYPT_KEY_HANDLE)Key;
        return ERROR_SUCCESS;
    }

    if (Key->Name)
    {
        Key->PendingBlob = pbData;
        Key->PendingBlobSize = cbData;
        Key->PendingBlobType = pszBlobType;
        Status = NkpFinalizeKey(hProvider, (NCRYPT_KEY_HANDLE)Key, dwFlags & NCRYPT_SILENT_FLAG);
        Key->PendingBlob = NULL;
        Key->PendingBlobSize = 0;
        Key->PendingBlobType = NULL;
    }
    else
    {
        Status = NkpImportKeyBlob(Key, pszBlobType, pbData, cbData);
        if (Status == ERROR_SUCCESS)
            Key->Finalized = TRUE;
    }

    if (Status != ERROR_SUCCESS)
    {
        NkpFreeKeyObject(Key);
        return Status;
    }

    *phKey = (NCRYPT_KEY_HANDLE)Key;
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
WINAPI
NkpExportKey(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_opt_ NCRYPT_KEY_HANDLE hExportKey,
    _In_ LPCWSTR pszBlobType,
    _In_opt_ NCryptBufferDesc *pParameterList,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    PNKP_KEY Key;

    if (!NkpValidateProvider(hProvider))
        return NTE_INVALID_HANDLE;
    Key = NkpValidateKey(hKey);
    if (!Key)
        return NTE_INVALID_HANDLE;
    if (!pcbResult || !pszBlobType)
        return NTE_INVALID_PARAMETER;
    if (!Key->Finalized)
        return NTE_BAD_KEY_STATE;
    if (dwFlags & ~(NCRYPT_EXPORT_LEGACY_FLAG | NCRYPT_SILENT_FLAG))
        return NTE_BAD_FLAGS;
    if (hExportKey && !NkpValidateKey(hExportKey))
        return NTE_INVALID_HANDLE;

    return NkpExportKeyBlob(Key, pszBlobType, pParameterList, pbOutput, cbOutput, pcbResult);
}

static
SECURITY_STATUS
WINAPI
NkpNotifyChangeKey(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _Inout_ HANDLE *phEvent,
    _In_ DWORD dwFlags)
{
    if (!NkpValidateProvider(hProvider))
        return NTE_INVALID_HANDLE;
    if (!phEvent)
        return NTE_INVALID_PARAMETER;

    /* Change notification needs a directory watch thread that is not implemented */
    UNREFERENCED_PARAMETER(dwFlags);
    return NTE_NOT_SUPPORTED;
}

/* Imports the public half of one key into the algorithm of another */
static
SECURITY_STATUS
NkpPublicCopy(
    _In_ PNKP_KEY Source,
    _In_ PCNKP_ALGORITHM Target,
    _Out_ BCRYPT_KEY_HANDLE *Handle)
{
    BCRYPT_ALG_HANDLE Alg;
    SECURITY_STATUS Status;
    NTSTATUS NtStatus;
    ULONG Size = 0;
    PBYTE Blob;

    Status = NkpGetAlgHandle(Target, &Alg);
    if (Status != ERROR_SUCCESS)
        return Status;

    NtStatus = BCryptExportKey(Source->Handle, NULL, Target->PublicBlob, NULL, 0, &Size, 0);
    if (!NT_SUCCESS(NtStatus))
        return NkpMapStatus(NtStatus);

    Blob = NkpAlloc(Size);
    if (!Blob)
        return NTE_NO_MEMORY;

    NtStatus = BCryptExportKey(Source->Handle, NULL, Target->PublicBlob, Blob, Size, &Size, 0);
    if (NT_SUCCESS(NtStatus))
        NtStatus = BCryptImportKeyPair(Alg, NULL, Target->PublicBlob, Handle, Blob, Size, 0);

    NkpFree(Blob);
    return NkpMapStatus(NtStatus);
}

static
SECURITY_STATUS
WINAPI
NkpSecretAgreement(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_KEY_HANDLE hPrivKey,
    _In_ NCRYPT_KEY_HANDLE hPubKey,
    _Out_ NCRYPT_SECRET_HANDLE *phAgreedSecret,
    _In_ DWORD dwFlags)
{
    BCRYPT_KEY_HANDLE PublicHandle = NULL;
    PNKP_KEY Private;
    PNKP_KEY Public;
    PNKP_SECRET Secret;
    SECURITY_STATUS Status;
    NTSTATUS NtStatus;

    if (!NkpValidateProvider(hProvider))
        return NTE_INVALID_HANDLE;
    Private = NkpValidateKey(hPrivKey);
    Public = NkpValidateKey(hPubKey);
    if (!Private || !Public)
        return NTE_INVALID_HANDLE;
    if (!phAgreedSecret)
        return NTE_INVALID_PARAMETER;
    if (dwFlags & ~NCRYPT_SILENT_FLAG)
        return NTE_BAD_FLAGS;
    if (!(Private->KeyUsage & NCRYPT_ALLOW_KEY_AGREEMENT_FLAG) || !(Public->KeyUsage & NCRYPT_ALLOW_KEY_AGREEMENT_FLAG))
        return NTE_PERM;
    if (!Private->Finalized || !Public->Finalized || !Private->Handle || !Public->Handle)
        return NTE_BAD_KEY_STATE;
    if (Private->Algorithm->Class != NKP_CLASS_AGREEMENT || Public->Algorithm->Class != NKP_CLASS_AGREEMENT)
        return NTE_BAD_ALGID;
    if (Private->PublicOnly)
        return NTE_BAD_KEY_STATE;

    Status = NkpPublicCopy(Public, NkpExecAlgorithm(Private), &PublicHandle);
    if (Status != ERROR_SUCCESS)
        return Status;

    Secret = NkpAllocZero(sizeof(*Secret));
    if (!Secret)
    {
        BCryptDestroyKey(PublicHandle);
        return NTE_NO_MEMORY;
    }

    NtStatus = BCryptSecretAgreement(Private->Handle, PublicHandle, &Secret->Handle, 0);
    BCryptDestroyKey(PublicHandle);
    if (!NT_SUCCESS(NtStatus))
    {
        NkpFree(Secret);
        return NkpMapStatus(NtStatus);
    }

    Secret->Magic = NKP_SECRET_MAGIC;
    *phAgreedSecret = (NCRYPT_SECRET_HANDLE)Secret;
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
WINAPI
NkpDeriveKey(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_opt_ NCRYPT_SECRET_HANDLE hSharedSecret,
    _In_ LPCWSTR pwszKDF,
    _In_opt_ NCryptBufferDesc *pParameterList,
    _Out_writes_bytes_to_opt_(cbDerivedKey, *pcbResult) PUCHAR pbDerivedKey,
    _In_ DWORD cbDerivedKey,
    _Out_ DWORD *pcbResult,
    _In_ ULONG dwFlags)
{
    PNKP_SECRET Secret = (PNKP_SECRET)hSharedSecret;
    NTSTATUS Status;
    ULONG Result = 0;

    if (!NkpValidateProvider(hProvider))
        return NTE_INVALID_HANDLE;
    if (!Secret || Secret->Magic != NKP_SECRET_MAGIC)
        return NTE_INVALID_HANDLE;
    if (!pwszKDF || !pcbResult)
        return NTE_INVALID_PARAMETER;

    Status = BCryptDeriveKey(Secret->Handle, pwszKDF, (BCryptBufferDesc *)pParameterList, pbDerivedKey,
                             cbDerivedKey, &Result, dwFlags & ~NCRYPT_SILENT_FLAG);
    *pcbResult = Result;
    return NkpMapStatus(Status);
}

static
SECURITY_STATUS
WINAPI
NkpFreeSecret(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_SECRET_HANDLE hSharedSecret)
{
    PNKP_SECRET Secret = (PNKP_SECRET)hSharedSecret;

    if (!NkpValidateProvider(hProvider))
        return NTE_INVALID_HANDLE;
    if (!Secret || Secret->Magic != NKP_SECRET_MAGIC)
        return NTE_INVALID_HANDLE;

    BCryptDestroySecret(Secret->Handle);
    Secret->Magic = 0;
    NkpFree(Secret);
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
WINAPI
NkpKeyDerivation(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_opt_ NCryptBufferDesc *pParameterList,
    _Out_writes_bytes_to_(cbDerivedKey, *pcbResult) PUCHAR pbDerivedKey,
    _In_ DWORD cbDerivedKey,
    _Out_ DWORD *pcbResult,
    _In_ ULONG dwFlags)
{
    UNREFERENCED_PARAMETER(pParameterList);
    UNREFERENCED_PARAMETER(pbDerivedKey);
    UNREFERENCED_PARAMETER(cbDerivedKey);
    UNREFERENCED_PARAMETER(dwFlags);

    if (!NkpValidateProvider(hProvider))
        return NTE_INVALID_HANDLE;
    if (!NkpValidateKey(hKey))
        return NTE_INVALID_HANDLE;
    if (!pcbResult)
        return NTE_INVALID_PARAMETER;

    /* The KDF key types (SP800_108_CTR_HMAC and friends) are not stored by this provider */
    return NTE_NOT_SUPPORTED;
}

static
SECURITY_STATUS
WINAPI
NkpCreateClaim(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_opt_ NCRYPT_KEY_HANDLE hSubjectKey,
    _In_opt_ NCRYPT_KEY_HANDLE hAuthorityKey,
    _In_ DWORD dwClaimType,
    _In_opt_ NCryptBufferDesc *pParameterList,
    _Out_writes_bytes_to_opt_(cbClaimBlob, *pcbResult) PBYTE pbClaimBlob,
    _In_ DWORD cbClaimBlob,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    UNREFERENCED_PARAMETER(hProvider);
    UNREFERENCED_PARAMETER(hSubjectKey);
    UNREFERENCED_PARAMETER(hAuthorityKey);
    UNREFERENCED_PARAMETER(dwClaimType);
    UNREFERENCED_PARAMETER(pParameterList);
    UNREFERENCED_PARAMETER(pbClaimBlob);
    UNREFERENCED_PARAMETER(cbClaimBlob);
    UNREFERENCED_PARAMETER(pcbResult);
    UNREFERENCED_PARAMETER(dwFlags);

    /* Claims need VBS key isolation */
    return NTE_NOT_SUPPORTED;
}

static
SECURITY_STATUS
WINAPI
NkpVerifyClaim(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_opt_ NCRYPT_KEY_HANDLE hSubjectKey,
    _In_opt_ NCRYPT_KEY_HANDLE hAuthorityKey,
    _In_ DWORD dwClaimType,
    _In_opt_ NCryptBufferDesc *pParameterList,
    _In_reads_bytes_(cbClaimBlob) PBYTE pbClaimBlob,
    _In_ DWORD cbClaimBlob,
    _Out_ NCryptBufferDesc *pOutput,
    _In_ DWORD dwFlags)
{
    UNREFERENCED_PARAMETER(hProvider);
    UNREFERENCED_PARAMETER(hSubjectKey);
    UNREFERENCED_PARAMETER(hAuthorityKey);
    UNREFERENCED_PARAMETER(dwClaimType);
    UNREFERENCED_PARAMETER(pParameterList);
    UNREFERENCED_PARAMETER(pbClaimBlob);
    UNREFERENCED_PARAMETER(cbClaimBlob);
    UNREFERENCED_PARAMETER(pOutput);
    UNREFERENCED_PARAMETER(dwFlags);

    return NTE_NOT_SUPPORTED;
}

static
SECURITY_STATUS
WINAPI
NkpEncapsulate(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_KEY_HANDLE hKey,
    _Out_writes_bytes_to_opt_(cbSecretKey, *pcbSecretKey) PUCHAR pbSecretKey,
    _In_ ULONG cbSecretKey,
    _Out_ ULONG *pcbSecretKey,
    _Out_writes_bytes_to_opt_(cbCipherText, *pcbCipherText) PUCHAR pbCipherText,
    _In_ ULONG cbCipherText,
    _Out_ ULONG *pcbCipherText,
    _In_ ULONG dwFlags)
{
    UNREFERENCED_PARAMETER(hProvider);
    UNREFERENCED_PARAMETER(hKey);
    UNREFERENCED_PARAMETER(pbSecretKey);
    UNREFERENCED_PARAMETER(cbSecretKey);
    UNREFERENCED_PARAMETER(pcbSecretKey);
    UNREFERENCED_PARAMETER(pbCipherText);
    UNREFERENCED_PARAMETER(cbCipherText);
    UNREFERENCED_PARAMETER(pcbCipherText);
    UNREFERENCED_PARAMETER(dwFlags);

    /* ML-KEM keys are not supported */
    return NTE_NOT_SUPPORTED;
}

static
SECURITY_STATUS
WINAPI
NkpDecapsulate(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_reads_bytes_(cbCipherText) PUCHAR pbCipherText,
    _In_ ULONG cbCipherText,
    _Out_writes_bytes_to_opt_(cbSecretKey, *pcbSecretKey) PUCHAR pbSecretKey,
    _In_ ULONG cbSecretKey,
    _Out_ ULONG *pcbSecretKey,
    _In_ ULONG dwFlags)
{
    UNREFERENCED_PARAMETER(hProvider);
    UNREFERENCED_PARAMETER(hKey);
    UNREFERENCED_PARAMETER(pbCipherText);
    UNREFERENCED_PARAMETER(cbCipherText);
    UNREFERENCED_PARAMETER(pbSecretKey);
    UNREFERENCED_PARAMETER(cbSecretKey);
    UNREFERENCED_PARAMETER(pcbSecretKey);
    UNREFERENCED_PARAMETER(dwFlags);

    return NTE_NOT_SUPPORTED;
}

const NCRYPT_KEY_STORAGE_FUNCTION_TABLE NkpLocalTable =
{
    { 4, 0 },
    NkpOpenProvider,
    NkpOpenKey,
    NkpCreatePersistedKey,
    NkpGetProviderProperty,
    NkpGetKeyProperty,
    NkpSetProviderProperty,
    NkpSetKeyProperty,
    NkpFinalizeKey,
    NkpDeleteKey,
    NkpFreeProvider,
    NkpFreeKey,
    NkpFreeBuffer,
    NkpEncrypt,
    NkpDecrypt,
    NkpIsAlgSupported,
    NkpEnumAlgorithms,
    NkpEnumKeys,
    NkpImportKey,
    NkpExportKey,
    NkpSignHash,
    NkpVerifySignature,
    NULL,
    NkpNotifyChangeKey,
    NkpSecretAgreement,
    NkpDeriveKey,
    NkpFreeSecret,
    NkpKeyDerivation,
    NkpCreateClaim,
    NkpVerifyClaim,
    NkpEncapsulate,
    NkpDecapsulate,
};
