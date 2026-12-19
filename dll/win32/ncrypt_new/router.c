/*
 * PROJECT:     ReactOS CNG Key Storage Router
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Key storage provider routing (NCrypt* exports)
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "ncryptp.h"

WINE_DEFAULT_DEBUG_CHANNEL(ncrypt);

/* Longest property name the router forwards */
#define NCP_MAX_PROPERTY_CHARS  64

PNCP_PROVIDER
NcpReferenceProvider(
    _In_ NCRYPT_PROV_HANDLE Handle)
{
    PNCP_PROVIDER Provider = (PNCP_PROVIDER)Handle;

    if (!Provider || Provider->Magic != NCP_PROVIDER_MAGIC)
        return NULL;

    InterlockedIncrement(&Provider->References);
    return Provider;
}

VOID
NcpDereferenceProvider(
    _In_ PNCP_PROVIDER Provider)
{
    if (InterlockedDecrement(&Provider->References) != 0)
        return;

    if (Provider->Table.FreeProvider)
        Provider->Table.FreeProvider(Provider->Handle);
    NcpUnloadProvider(Provider->Image);
    NcpFree(Provider);
}

PNCP_OBJECT
NcpValidateKey(
    _In_ NCRYPT_KEY_HANDLE Handle)
{
    PNCP_OBJECT Key = (PNCP_OBJECT)Handle;

    if (!Key || Key->Magic != NCP_KEY_MAGIC)
        return NULL;
    return Key;
}

static
PNCP_OBJECT
NcpValidateSecret(
    _In_ NCRYPT_SECRET_HANDLE Handle)
{
    PNCP_OBJECT Secret = (PNCP_OBJECT)Handle;

    if (!Secret || Secret->Magic != NCP_SECRET_MAGIC)
        return NULL;
    return Secret;
}

/**
 * @brief Handles NTE_UI_REQUIRED from a provider. Success means retry the call.
 */
static
SECURITY_STATUS
NcpPromptUser(
    _In_ PNCP_PROVIDER Provider,
    _In_opt_ NCRYPT_KEY_HANDLE ProviderKey,
    _In_ LPCWSTR Operation,
    _In_ DWORD Flags)
{
    if (Flags & NCRYPT_SILENT_FLAG)
        return NTE_SILENT_CONTEXT;
    if (!Provider->Table.PromptUser)
        return NTE_UI_REQUIRED;

    return Provider->Table.PromptUser(Provider->Handle, ProviderKey, Operation, 0);
}

static
VOID
NcpReleaseProviderBuffer(
    _In_ PVOID Owner,
    _In_ PVOID Buffer)
{
    PNCP_PROVIDER Provider = Owner;

    Provider->Table.FreeBuffer(Buffer);
    NcpDereferenceProvider(Provider);
}

/**
 * @brief Records a provider allocation so NCryptFreeBuffer can return it to that provider.
 */
static
SECURITY_STATUS
NcpTrackProviderBuffer(
    _In_ PNCP_PROVIDER Provider,
    _In_opt_ PVOID Buffer)
{
    if (!Buffer)
        return ERROR_SUCCESS;

    InterlockedIncrement(&Provider->References);
    if (!NT_SUCCESS(NcpTrackBuffer(Provider, Buffer, NcpReleaseProviderBuffer)))
    {
        InterlockedDecrement(&Provider->References);
        return NTE_NO_MEMORY;
    }
    return ERROR_SUCCESS;
}

static
_Ret_maybenull_
PNCP_OBJECT
NcpNewObject(
    _In_ ULONG Magic,
    _In_ PNCP_PROVIDER Provider)
{
    PNCP_OBJECT Object = NcpAllocZero(sizeof(*Object));

    if (Object)
    {
        Object->Magic = Magic;
        Object->Provider = Provider;
    }
    return Object;
}

static
VOID
NcpDeleteObject(
    _In_ PNCP_OBJECT Object)
{
    SecureZeroMemory(Object, sizeof(*Object));
    NcpFree(Object);
}

SECURITY_STATUS
WINAPI
NCryptOpenStorageProvider(
    _Out_ NCRYPT_PROV_HANDLE *phProvider,
    _In_opt_ LPCWSTR pszProviderName,
    _In_ DWORD dwFlags)
{
    PCRYPT_PROVIDER_REFS Refs = NULL;
    ULONG cbRefs = 0;
    PNCP_PROVIDER Provider = NULL;
    LPCWSTR Name;
    SIZE_T NameBytes = 0;
    NTSTATUS Status;

    TRACE("(%p, %s, 0x%lx)\n", phProvider, debugstr_w(pszProviderName), dwFlags);

    if (!phProvider)
        return NTE_INVALID_PARAMETER;
    *phProvider = 0;

    Status = BCryptResolveProviders(NULL, NCRYPT_KEY_STORAGE_INTERFACE, NCRYPT_KEY_STORAGE_ALGORITHM,
                                    pszProviderName, CRYPT_UM, 0, &cbRefs, &Refs);
    if (!NT_SUCCESS(Status))
        goto Done;

    /* No name, or an empty one, opens the first registered provider */
    Name = pszProviderName;
    if (!Name || !*Name)
        Name = Refs->rgpProviders[0]->pszProvider;
    if (Name)
        NameBytes = (wcslen(Name) + 1) * sizeof(WCHAR);

    Provider = NcpAllocZero(sizeof(*Provider) + NameBytes);
    if (!Provider)
    {
        Status = NTE_NO_MEMORY;
        goto Done;
    }

    if (NameBytes)
    {
        Provider->Name = (PWSTR)(Provider + 1);
        CopyMemory(Provider->Name, Name, NameBytes);
    }

    Status = NcpLoadProvider(Refs->rgpProviders[0], Name, &Provider->Table, sizeof(Provider->Table), &Provider->Image);
    if (!NT_SUCCESS(Status))
        goto Done;

    Status = Provider->Table.OpenProvider(&Provider->Handle, Name, dwFlags);
    if (Status < 0)
    {
        if (Provider->Handle && Provider->Table.FreeProvider)
            Provider->Table.FreeProvider(Provider->Handle);
        goto Done;
    }

    Provider->Magic = NCP_PROVIDER_MAGIC;
    Provider->References = 1;
    *phProvider = (NCRYPT_PROV_HANDLE)Provider;
    Provider = NULL;
    Status = ERROR_SUCCESS;

Done:
    if (Provider)
    {
        NcpUnloadProvider(Provider->Image);
        NcpFree(Provider);
    }
    if (Refs)
        BCryptFreeBuffer(Refs);
    return NcpNormalizeStatus(Status);
}

SECURITY_STATUS
WINAPI
NCryptEnumStorageProviders(
    _Out_ DWORD *pdwProviderCount,
    _Outptr_ NCryptProviderName **ppProviderList,
    _In_ DWORD dwFlags)
{
    PCRYPT_PROVIDER_REFS Refs = NULL;
    ULONG cbRefs = 0;
    NCryptProviderName *List;
    SIZE_T Strings = 0;
    SIZE_T Bytes;
    PBYTE Cursor;
    NTSTATUS Status;
    ULONG i;

    if (!pdwProviderCount || !ppProviderList)
        return NTE_INVALID_PARAMETER;
    if (dwFlags & ~NCRYPT_SILENT_FLAG)
        return NTE_BAD_FLAGS;

    *pdwProviderCount = 0;
    *ppProviderList = NULL;

    Status = BCryptResolveProviders(NULL, NCRYPT_KEY_STORAGE_INTERFACE, NCRYPT_KEY_STORAGE_ALGORITHM, NULL,
                                    CRYPT_UM, CRYPT_ALL_PROVIDERS, &cbRefs, &Refs);
    if (!NT_SUCCESS(Status))
        return NcpNormalizeStatus(Status);

    for (i = 0; i < Refs->cProviders; i++)
        Strings += (wcslen(Refs->rgpProviders[i]->pszProvider) + 1) * sizeof(WCHAR);

    List = NcpAlloc(Refs->cProviders * sizeof(*List) + Strings);
    if (!List)
    {
        BCryptFreeBuffer(Refs);
        return NTE_NO_MEMORY;
    }

    Cursor = (PBYTE)(List + Refs->cProviders);
    for (i = 0; i < Refs->cProviders; i++)
    {
        Bytes = (wcslen(Refs->rgpProviders[i]->pszProvider) + 1) * sizeof(WCHAR);
        CopyMemory(Cursor, Refs->rgpProviders[i]->pszProvider, Bytes);
        List[i].pszName = (LPWSTR)Cursor;
        List[i].pszComment = NULL;
        Cursor += Bytes;
    }

    *pdwProviderCount = Refs->cProviders;
    *ppProviderList = List;
    BCryptFreeBuffer(Refs);
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NCryptFreeObject(
    _In_ NCRYPT_HANDLE hObject)
{
    PNCP_OBJECT Object = (PNCP_OBJECT)hObject;
    PNCP_PROVIDER Provider;
    SECURITY_STATUS Status;

    if (!Object)
        return NTE_INVALID_HANDLE;

    switch (Object->Magic)
    {
        case NCP_PROVIDER_MAGIC:
            NcpDereferenceProvider((PNCP_PROVIDER)hObject);
            return ERROR_SUCCESS;

        case NCP_KEY_MAGIC:
            Provider = Object->Provider;
            Status = Provider->Table.FreeKey(Provider->Handle, Object->Handle);
            break;

        case NCP_SECRET_MAGIC:
            Provider = Object->Provider;
            Status = Provider->Table.FreeSecret(Provider->Handle, Object->Handle);
            break;

        default:
            return NTE_INVALID_HANDLE;
    }

    if (Status != ERROR_SUCCESS)
        return NcpNormalizeStatus(Status);

    NcpDereferenceProvider(Provider);
    NcpDeleteObject(Object);
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NCryptFreeBuffer(
    _In_ PVOID pvInput)
{
    if (!pvInput)
        return ERROR_SUCCESS;

    if (!NcpReleaseTrackedBuffer(pvInput))
        NcpFree(pvInput);
    return ERROR_SUCCESS;
}

BOOL
WINAPI
NCryptIsKeyHandle(
    _In_ NCRYPT_KEY_HANDLE hKey)
{
    return NcpValidateKey(hKey) != NULL;
}

SECURITY_STATUS
WINAPI
NCryptOpenKey(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _Out_ NCRYPT_KEY_HANDLE *phKey,
    _In_ LPCWSTR pszKeyName,
    _In_opt_ DWORD dwLegacyKeySpec,
    _In_ DWORD dwFlags)
{
    PNCP_PROVIDER Provider;
    PNCP_OBJECT Key;
    SECURITY_STATUS Status;

    TRACE("(0x%Ix, %p, %s, %lu, 0x%lx)\n", hProvider, phKey, debugstr_w(pszKeyName), dwLegacyKeySpec, dwFlags);

    if (!phKey)
        return NTE_INVALID_PARAMETER;

    Provider = NcpReferenceProvider(hProvider);
    if (!Provider)
        return NTE_INVALID_HANDLE;

    Key = NcpNewObject(NCP_KEY_MAGIC, Provider);
    if (!Key)
    {
        NcpDereferenceProvider(Provider);
        return NTE_NO_MEMORY;
    }

    for (;;)
    {
        Status = Provider->Table.OpenKey(Provider->Handle, &Key->Handle, pszKeyName, dwLegacyKeySpec, dwFlags);
        if (Status != NTE_UI_REQUIRED)
            break;
        Status = NcpPromptUser(Provider, 0, L"NCryptOpenKey", dwFlags);
        if (Status != ERROR_SUCCESS)
            break;
    }

    if (Status != ERROR_SUCCESS)
    {
        NcpDeleteObject(Key);
        NcpDereferenceProvider(Provider);
        return NcpNormalizeStatus(Status);
    }

    *phKey = (NCRYPT_KEY_HANDLE)Key;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NCryptCreatePersistedKey(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _Out_ NCRYPT_KEY_HANDLE *phKey,
    _In_ LPCWSTR pszAlgId,
    _In_opt_ LPCWSTR pszKeyName,
    _In_ DWORD dwLegacyKeySpec,
    _In_ DWORD dwFlags)
{
    PNCP_PROVIDER Provider;
    PNCP_OBJECT Key;
    SECURITY_STATUS Status;

    TRACE("(0x%Ix, %p, %s, %s, %lu, 0x%lx)\n", hProvider, phKey, debugstr_w(pszAlgId), debugstr_w(pszKeyName),
          dwLegacyKeySpec, dwFlags);

    if (!phKey)
        return NTE_INVALID_PARAMETER;

    Provider = NcpReferenceProvider(hProvider);
    if (!Provider)
        return NTE_INVALID_HANDLE;

    Key = NcpNewObject(NCP_KEY_MAGIC, Provider);
    if (!Key)
    {
        NcpDereferenceProvider(Provider);
        return NTE_NO_MEMORY;
    }

    Status = Provider->Table.CreatePersistedKey(Provider->Handle, &Key->Handle, pszAlgId, pszKeyName,
                                                dwLegacyKeySpec, dwFlags);
    if (Status != ERROR_SUCCESS)
    {
        NcpDeleteObject(Key);
        NcpDereferenceProvider(Provider);
        return NcpNormalizeStatus(Status);
    }

    *phKey = (NCRYPT_KEY_HANDLE)Key;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NCryptFinalizeKey(
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_ DWORD dwFlags)
{
    PNCP_OBJECT Key = NcpValidateKey(hKey);
    PNCP_PROVIDER Provider;
    SECURITY_STATUS Status;

    if (!Key)
        return NTE_INVALID_HANDLE;
    Provider = Key->Provider;

    for (;;)
    {
        Status = Provider->Table.FinalizeKey(Provider->Handle, Key->Handle, dwFlags);
        if (Status != NTE_UI_REQUIRED)
            break;
        Status = NcpPromptUser(Provider, Key->Handle, L"NCryptFinalizeKey", dwFlags);
        if (Status != ERROR_SUCCESS)
            break;
    }
    return NcpNormalizeStatus(Status);
}

SECURITY_STATUS
WINAPI
NCryptDeleteKey(
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_ DWORD dwFlags)
{
    PNCP_OBJECT Key = NcpValidateKey(hKey);
    PNCP_PROVIDER Provider;
    SECURITY_STATUS Status;

    if (!Key)
        return NTE_INVALID_HANDLE;
    Provider = Key->Provider;

    for (;;)
    {
        Status = Provider->Table.DeleteKey(Provider->Handle, Key->Handle, dwFlags);
        if (Status != NTE_UI_REQUIRED)
            break;
        Status = NcpPromptUser(Provider, Key->Handle, L"NCryptDeleteKey", dwFlags);
        if (Status != ERROR_SUCCESS)
            break;
    }

    if (Status != ERROR_SUCCESS)
        return NcpNormalizeStatus(Status);

    /* The provider released its key, so the handle is gone as well */
    NcpDereferenceProvider(Provider);
    NcpDeleteObject(Key);
    return ERROR_SUCCESS;
}

/**
 * @brief Rebuilds an NCRYPT_UI_POLICY from the provider's packed form.
 */
static
VOID
NcpUnpackUiPolicy(
    _Out_ NCRYPT_UI_POLICY *Policy,
    _In_reads_bytes_(Size) PBYTE Packed,
    _In_ DWORD Size)
{
    PDWORD Header = (PDWORD)Packed;
    PBYTE Strings = Packed + 5 * sizeof(DWORD);

    UNREFERENCED_PARAMETER(Size);

    Policy->dwVersion = Header[0];
    Policy->dwFlags = Header[1];
    Policy->pszCreationTitle = Header[2] ? (LPCWSTR)Strings : NULL;
    Policy->pszFriendlyName = Header[3] ? (LPCWSTR)(Strings + Header[2]) : NULL;
    Policy->pszDescription = Header[4] ? (LPCWSTR)(Strings + Header[2] + Header[3]) : NULL;
}

/**
 * @brief Packs an NCRYPT_UI_POLICY into the flat form providers store.
 */
static
SECURITY_STATUS
NcpPackUiPolicy(
    _In_ const NCRYPT_UI_POLICY *Policy,
    _Out_writes_bytes_opt_(Size) PBYTE Packed,
    _In_ DWORD Size,
    _Out_ DWORD *Needed)
{
    LPCWSTR Text[3];
    DWORD Lengths[3] = {0};
    DWORD Total = 5 * sizeof(DWORD);
    PBYTE Cursor;
    ULONG i;

    if (Policy->dwVersion != 1)
        return NTE_NOT_SUPPORTED;

    Text[0] = Policy->pszCreationTitle;
    Text[1] = Policy->pszFriendlyName;
    Text[2] = Policy->pszDescription;
    for (i = 0; i < 3; i++)
    {
        if (Text[i])
            Lengths[i] = (DWORD)(wcslen(Text[i]) + 1) * sizeof(WCHAR);
        Total += Lengths[i];
    }

    *Needed = Total;
    if (Total > 0x100000)
    {
        *Needed = 0;
        return NTE_INVALID_PARAMETER;
    }
    if (!Packed)
        return ERROR_SUCCESS;
    if (Size < Total)
        return NTE_BUFFER_TOO_SMALL;

    ZeroMemory(Packed, Total);
    ((PDWORD)Packed)[0] = 1;
    ((PDWORD)Packed)[1] = Policy->dwFlags;
    Cursor = Packed + 5 * sizeof(DWORD);
    for (i = 0; i < 3; i++)
    {
        if (!Text[i])
            continue;
        ((PDWORD)Packed)[2 + i] = Lengths[i];
        CopyMemory(Cursor, Text[i], Lengths[i]);
        Cursor += Lengths[i];
    }
    return ERROR_SUCCESS;
}

/**
 * @brief Expands the provider's curve list (count, then packed names) into BCRYPT_ECC_CURVE_NAMES.
 */
static
SECURITY_STATUS
NcpUnpackCurveList(
    _In_reads_bytes_(Size) PBYTE Packed,
    _In_ DWORD Size,
    _Out_writes_bytes_opt_(OutputSize) PBYTE Output,
    _In_ DWORD OutputSize,
    _Out_ DWORD *Needed)
{
    BCRYPT_ECC_CURVE_NAMES *List = (BCRYPT_ECC_CURVE_NAMES *)Output;
    DWORD Count;
    DWORD Total;
    LPCWSTR Source;
    LPWSTR Target;
    SIZE_T Chars;
    DWORD i;

    if (!Packed || Size < sizeof(DWORD))
        return NTE_INVALID_PARAMETER;

    Count = Packed[0];
    Total = Size - sizeof(DWORD) + sizeof(*List) + Count * sizeof(LPWSTR);
    *Needed = Total;
    if (!Output)
        return ERROR_SUCCESS;
    if (OutputSize < Total)
        return NTE_BUFFER_TOO_SMALL;

    List->dwEccCurveNames = Count;
    List->pEccCurveNames = (LPWSTR *)(List + 1);
    Target = (LPWSTR)(List->pEccCurveNames + Count);
    Source = (LPCWSTR)(Packed + sizeof(DWORD));
    for (i = 0; i < Count; i++)
    {
        Chars = wcslen(Source) + 1;
        List->pEccCurveNames[i] = Target;
        if (FAILED(StringCchCopyW(Target, Chars, Source)))
            return STATUS_INTERNAL_ERROR;
        Source += Chars;
        Target += Chars;
    }
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
NcpGetKeyPropertyRaw(
    _In_ PNCP_OBJECT Key,
    _In_ LPCWSTR Property,
    _Out_writes_bytes_opt_(Size) PBYTE Output,
    _In_ DWORD Size,
    _Out_ DWORD *Result,
    _In_ DWORD Flags)
{
    PNCP_PROVIDER Provider = Key->Provider;
    SECURITY_STATUS Status;

    for (;;)
    {
        Status = Provider->Table.GetKeyProperty(Provider->Handle, Key->Handle, Property, Output, Size, Result, Flags);
        if (Status != NTE_UI_REQUIRED)
            break;
        Status = NcpPromptUser(Provider, Key->Handle, L"NCryptGetProperty", Flags);
        if (Status != ERROR_SUCCESS)
            break;
    }
    return Status;
}

static
SECURITY_STATUS
NcpGetKeyProperty(
    _In_ PNCP_OBJECT Key,
    _In_ LPCWSTR Property,
    _Out_writes_bytes_opt_(Size) PBYTE Output,
    _In_ DWORD Size,
    _Out_ DWORD *Result,
    _In_ DWORD Flags)
{
    NCRYPT_PROV_HANDLE ProviderHandle;
    SECURITY_STATUS Status;
    PBYTE Packed;
    DWORD PackedSize;

    if (!wcscmp(Property, NCRYPT_PROVIDER_HANDLE_PROPERTY))
    {
        /* Hands out a router provider handle the caller must free */
        *Result = sizeof(ProviderHandle);
        if (!Output)
            return ERROR_SUCCESS;
        if (Size < sizeof(ProviderHandle))
            return NTE_BUFFER_TOO_SMALL;
        ProviderHandle = (NCRYPT_PROV_HANDLE)NcpReferenceProvider((NCRYPT_PROV_HANDLE)Key->Provider);
        CopyMemory(Output, &ProviderHandle, sizeof(ProviderHandle));
        return ERROR_SUCCESS;
    }

    if (!wcscmp(Property, NCRYPT_UI_POLICY_PROPERTY))
    {
        /* The caller's buffer holds the structure followed by the packed strings */
        if (Output && Size <= sizeof(NCRYPT_UI_POLICY))
        {
            NcpGetKeyPropertyRaw(Key, Property, NULL, 0, Result, Flags);
            *Result += sizeof(NCRYPT_UI_POLICY);
            return NTE_BUFFER_TOO_SMALL;
        }

        Packed = Output ? Output + sizeof(NCRYPT_UI_POLICY) : NULL;
        PackedSize = Output ? Size - sizeof(NCRYPT_UI_POLICY) : 0;
        Status = NcpGetKeyPropertyRaw(Key, Property, Packed, PackedSize, Result, Flags);
        *Result += sizeof(NCRYPT_UI_POLICY);
        if (Status == ERROR_SUCCESS && Output)
            NcpUnpackUiPolicy((NCRYPT_UI_POLICY *)Output, Packed, *Result - sizeof(NCRYPT_UI_POLICY));
        return Status;
    }

    if (!wcscmp(Property, NCRYPT_ECC_CURVE_NAME_LIST_PROPERTY))
    {
        PackedSize = 0;
        Status = NcpGetKeyPropertyRaw(Key, Property, NULL, 0, &PackedSize, Flags);
        if (Status != ERROR_SUCCESS && Status != NTE_BUFFER_TOO_SMALL)
            return Status;

        Packed = NcpAlloc(PackedSize);
        if (!Packed)
            return NTE_NO_MEMORY;

        Status = NcpGetKeyPropertyRaw(Key, Property, Packed, PackedSize, &PackedSize, Flags);
        if (Status == ERROR_SUCCESS)
            Status = NcpUnpackCurveList(Packed, PackedSize, Output, Size, Result);
        NcpFree(Packed);
        return Status;
    }

    return NcpGetKeyPropertyRaw(Key, Property, Output, Size, Result, Flags);
}

SECURITY_STATUS
WINAPI
NCryptGetProperty(
    _In_ NCRYPT_HANDLE hObject,
    _In_ LPCWSTR pszProperty,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    PNCP_PROVIDER Provider;
    PNCP_OBJECT Key = NULL;
    SECURITY_STATUS Status;

    TRACE("(0x%Ix, %s, %p, %lu, %p, 0x%lx)\n", hObject, debugstr_w(pszProperty), pbOutput, cbOutput, pcbResult, dwFlags);

    Provider = NcpReferenceProvider(hObject);
    if (!Provider)
    {
        Key = NcpValidateKey(hObject);
        if (!Key)
            return NTE_INVALID_HANDLE;
    }

    if (!pszProperty || !pcbResult || wcslen(pszProperty) > NCP_MAX_PROPERTY_CHARS)
    {
        Status = NTE_INVALID_PARAMETER;
        goto Done;
    }

    if (Key)
    {
        Status = NcpGetKeyProperty(Key, pszProperty, pbOutput, cbOutput, pcbResult, dwFlags);
        goto Done;
    }

    for (;;)
    {
        Status = Provider->Table.GetProviderProperty(Provider->Handle, pszProperty, pbOutput, cbOutput, pcbResult,
                                                     dwFlags);
        if (Status != NTE_UI_REQUIRED)
            break;
        Status = NcpPromptUser(Provider, 0, L"NCryptGetProperty", dwFlags);
        if (Status != ERROR_SUCCESS)
            break;
    }

Done:
    if (Provider)
        NcpDereferenceProvider(Provider);
    return NcpNormalizeStatus(Status);
}

/**
 * @brief Puts a security descriptor into the form the provider stores.
 *
 * The software KSP takes SDDL text; others get a self-relative descriptor.
 */
static
SECURITY_STATUS
NcpPrepareSecurityDescriptor(
    _In_opt_ PNCP_OBJECT Key,
    _In_reads_bytes_(Size) PBYTE Input,
    _In_ DWORD Size,
    _Outptr_ PBYTE *Converted,
    _Out_ DWORD *ConvertedSize,
    _Outptr_result_maybenull_ PVOID *Allocation,
    _Outptr_result_maybenull_ HLOCAL *LocalAllocation)
{
    SECURITY_DESCRIPTOR_CONTROL Control = 0;
    DWORD Revision = 0;
    DWORD Length;
    LPWSTR Sddl = NULL;
    PBYTE Relative;

    *Allocation = NULL;
    *LocalAllocation = NULL;

    if (!IsValidSecurityDescriptor(Input))
        return NTE_BAD_DATA;

    if (Key && Key->Provider->Name && !wcscmp(Key->Provider->Name, MS_KEY_STORAGE_PROVIDER))
    {
        if (!ConvertSecurityDescriptorToStringSecurityDescriptorW(Input, SDDL_REVISION_1,
                                                                  OWNER_SECURITY_INFORMATION |
                                                                  GROUP_SECURITY_INFORMATION |
                                                                  DACL_SECURITY_INFORMATION |
                                                                  SACL_SECURITY_INFORMATION,
                                                                  &Sddl, NULL))
        {
            return HRESULT_FROM_WIN32(GetLastError());
        }
        *LocalAllocation = Sddl;
        *Converted = (PBYTE)Sddl;
        *ConvertedSize = (DWORD)(wcslen(Sddl) + 1) * sizeof(WCHAR);
        return ERROR_SUCCESS;
    }

    Length = GetSecurityDescriptorLength(Input);
    if (Size < Length)
        return NTE_BAD_DATA;
    if (!GetSecurityDescriptorControl(Input, &Control, &Revision))
        return GetLastError();

    if (Control & SE_SELF_RELATIVE)
    {
        *Converted = Input;
        *ConvertedSize = Length;
        return ERROR_SUCCESS;
    }

    Relative = NcpAlloc(Length);
    if (!Relative)
        return NTE_NO_MEMORY;
    if (!MakeSelfRelativeSD(Input, Relative, &Length))
    {
        NcpFree(Relative);
        return GetLastError();
    }

    *Allocation = Relative;
    *Converted = Relative;
    *ConvertedSize = Length;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NCryptSetProperty(
    _In_ NCRYPT_HANDLE hObject,
    _In_ LPCWSTR pszProperty,
    _In_reads_bytes_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _In_ DWORD dwFlags)
{
    PNCP_PROVIDER Provider;
    PNCP_OBJECT Key = NULL;
    PVOID Allocation = NULL;
    HLOCAL LocalAllocation = NULL;
    SECURITY_STATUS Status;
    DWORD Needed;

    TRACE("(0x%Ix, %s, %p, %lu, 0x%lx)\n", hObject, debugstr_w(pszProperty), pbInput, cbInput, dwFlags);

    Provider = NcpReferenceProvider(hObject);
    if (!Provider)
    {
        Key = NcpValidateKey(hObject);
        if (!Key)
            return NTE_INVALID_HANDLE;
    }

    if (!pszProperty || wcslen(pszProperty) > NCP_MAX_PROPERTY_CHARS)
    {
        Status = NTE_INVALID_PARAMETER;
        goto Done;
    }

    if (!wcscmp(pszProperty, NCRYPT_SECURITY_DESCR_PROPERTY))
    {
        Status = NcpPrepareSecurityDescriptor(Key, pbInput, cbInput, &pbInput, &cbInput, &Allocation,
                                              &LocalAllocation);
        if (Status != ERROR_SUCCESS)
            goto Done;
    }
    else if (!wcscmp(pszProperty, NCRYPT_UI_POLICY_PROPERTY))
    {
        if (cbInput < sizeof(NCRYPT_UI_POLICY) || ((NCRYPT_UI_POLICY *)pbInput)->dwVersion != 1)
        {
            Status = NTE_INVALID_PARAMETER;
            goto Done;
        }

        Status = NcpPackUiPolicy((NCRYPT_UI_POLICY *)pbInput, NULL, 0, &Needed);
        if (Status != ERROR_SUCCESS)
            goto Done;
        Allocation = NcpAlloc(Needed);
        if (!Allocation)
        {
            Status = NTE_NO_MEMORY;
            goto Done;
        }
        Status = NcpPackUiPolicy((NCRYPT_UI_POLICY *)pbInput, Allocation, Needed, &Needed);
        if (Status != ERROR_SUCCESS)
            goto Done;
        pbInput = Allocation;
        cbInput = Needed;
    }

    for (;;)
    {
        if (Key)
        {
            Status = Key->Provider->Table.SetKeyProperty(Key->Provider->Handle, Key->Handle, pszProperty, pbInput,
                                                         cbInput, dwFlags);
        }
        else
        {
            Status = Provider->Table.SetProviderProperty(Provider->Handle, pszProperty, pbInput, cbInput, dwFlags);
        }
        if (Status != NTE_UI_REQUIRED)
            break;

        Status = NcpPromptUser(Key ? Key->Provider : Provider, Key ? Key->Handle : 0, L"NCryptSetProperty", dwFlags);
        if (Status != ERROR_SUCCESS)
            break;
    }

Done:
    if (LocalAllocation)
        LocalFree(LocalAllocation);
    NcpFree(Allocation);
    if (Provider)
        NcpDereferenceProvider(Provider);
    return NcpNormalizeStatus(Status);
}

SECURITY_STATUS
WINAPI
NCryptEncrypt(
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_reads_bytes_opt_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _In_opt_ VOID *pPaddingInfo,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    PNCP_OBJECT Key = NcpValidateKey(hKey);
    PNCP_PROVIDER Provider;
    SECURITY_STATUS Status;

    if (!Key)
        return NTE_INVALID_HANDLE;
    Provider = Key->Provider;

    for (;;)
    {
        Status = Provider->Table.Encrypt(Provider->Handle, Key->Handle, pbInput, cbInput, pPaddingInfo, pbOutput,
                                         cbOutput, pcbResult, dwFlags);
        if (Status != NTE_UI_REQUIRED)
            break;
        Status = NcpPromptUser(Provider, Key->Handle, L"NCryptEncrypt", dwFlags);
        if (Status != ERROR_SUCCESS)
            break;
    }
    return NcpNormalizeStatus(Status);
}

SECURITY_STATUS
WINAPI
NCryptDecrypt(
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_reads_bytes_opt_(cbInput) PBYTE pbInput,
    _In_ DWORD cbInput,
    _In_opt_ VOID *pPaddingInfo,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    PNCP_OBJECT Key = NcpValidateKey(hKey);
    PNCP_PROVIDER Provider;
    SECURITY_STATUS Status;

    if (!Key)
        return NTE_INVALID_HANDLE;
    Provider = Key->Provider;

    for (;;)
    {
        Status = Provider->Table.Decrypt(Provider->Handle, Key->Handle, pbInput, cbInput, pPaddingInfo, pbOutput,
                                         cbOutput, pcbResult, dwFlags);
        if (Status != NTE_UI_REQUIRED)
            break;
        Status = NcpPromptUser(Provider, Key->Handle, L"NCryptDecrypt", dwFlags);
        if (Status != ERROR_SUCCESS)
            break;
    }
    return NcpNormalizeStatus(Status);
}

SECURITY_STATUS
WINAPI
NCryptSignHash(
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_opt_ VOID *pPaddingInfo,
    _In_reads_bytes_(cbHashValue) PBYTE pbHashValue,
    _In_ DWORD cbHashValue,
    _Out_writes_bytes_to_opt_(cbSignature, *pcbResult) PBYTE pbSignature,
    _In_ DWORD cbSignature,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    PNCP_OBJECT Key = NcpValidateKey(hKey);
    PNCP_PROVIDER Provider;
    SECURITY_STATUS Status;

    if (!Key)
        return NTE_INVALID_HANDLE;
    Provider = Key->Provider;

    for (;;)
    {
        Status = Provider->Table.SignHash(Provider->Handle, Key->Handle, pPaddingInfo, pbHashValue, cbHashValue,
                                          pbSignature, cbSignature, pcbResult, dwFlags);
        if (Status != NTE_UI_REQUIRED)
            break;
        Status = NcpPromptUser(Provider, Key->Handle, L"NCryptSignHash", dwFlags);
        if (Status != ERROR_SUCCESS)
            break;
    }
    return NcpNormalizeStatus(Status);
}

SECURITY_STATUS
WINAPI
NCryptVerifySignature(
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_opt_ VOID *pPaddingInfo,
    _In_reads_bytes_(cbHashValue) PBYTE pbHashValue,
    _In_ DWORD cbHashValue,
    _In_reads_bytes_(cbSignature) PBYTE pbSignature,
    _In_ DWORD cbSignature,
    _In_ DWORD dwFlags)
{
    PNCP_OBJECT Key = NcpValidateKey(hKey);
    PNCP_PROVIDER Provider;
    SECURITY_STATUS Status;

    if (!Key)
        return NTE_INVALID_HANDLE;
    Provider = Key->Provider;

    for (;;)
    {
        Status = Provider->Table.VerifySignature(Provider->Handle, Key->Handle, pPaddingInfo, pbHashValue,
                                                 cbHashValue, pbSignature, cbSignature, dwFlags);
        if (Status != NTE_UI_REQUIRED)
            break;
        Status = NcpPromptUser(Provider, Key->Handle, L"NCryptVerifySignature", dwFlags);
        if (Status != ERROR_SUCCESS)
            break;
    }
    return NcpNormalizeStatus(Status);
}

SECURITY_STATUS
WINAPI
NCryptExportKey(
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_opt_ NCRYPT_KEY_HANDLE hExportKey,
    _In_ LPCWSTR pszBlobType,
    _In_opt_ NCryptBufferDesc *pParameterList,
    _Out_writes_bytes_to_opt_(cbOutput, *pcbResult) PBYTE pbOutput,
    _In_ DWORD cbOutput,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    PNCP_OBJECT Key;
    PNCP_OBJECT WrapKey = NULL;
    PNCP_PROVIDER Provider;
    SECURITY_STATUS Status;

    if (!pszBlobType)
        return NTE_INVALID_PARAMETER;

    Key = NcpValidateKey(hKey);
    if (!Key)
        return NTE_INVALID_HANDLE;
    if (hExportKey && !(WrapKey = NcpValidateKey(hExportKey)))
        return NTE_INVALID_HANDLE;
    Provider = Key->Provider;

    for (;;)
    {
        Status = Provider->Table.ExportKey(Provider->Handle, Key->Handle, WrapKey ? WrapKey->Handle : 0,
                                           pszBlobType, pParameterList, pbOutput, cbOutput, pcbResult, dwFlags);
        if (Status != NTE_UI_REQUIRED)
            break;
        Status = NcpPromptUser(Provider, Key->Handle, L"NCryptExportKey", dwFlags);
        if (Status != ERROR_SUCCESS)
            break;
    }
    return NcpNormalizeStatus(Status);
}

SECURITY_STATUS
WINAPI
NCryptImportKey(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_opt_ NCRYPT_KEY_HANDLE hImportKey,
    _In_ LPCWSTR pszBlobType,
    _In_opt_ NCryptBufferDesc *pParameterList,
    _Out_ NCRYPT_KEY_HANDLE *phKey,
    _In_reads_bytes_(cbData) PBYTE pbData,
    _In_ DWORD cbData,
    _In_ DWORD dwFlags)
{
    PNCP_PROVIDER Provider;
    PNCP_OBJECT UnwrapKey = NULL;
    PNCP_OBJECT Key = NULL;
    PBYTE Converted = NULL;
    SECURITY_STATUS Status;

    TRACE("(0x%Ix, 0x%Ix, %s, %p, %p, %p, %lu, 0x%lx)\n", hProvider, hImportKey, debugstr_w(pszBlobType),
          pParameterList, phKey, pbData, cbData, dwFlags);

    if (!pszBlobType || !phKey)
        return NTE_INVALID_PARAMETER;

    Provider = NcpReferenceProvider(hProvider);
    if (!Provider)
        return NTE_INVALID_HANDLE;

    if (hImportKey && !(UnwrapKey = NcpValidateKey(hImportKey)))
    {
        Status = NTE_INVALID_HANDLE;
        goto Done;
    }

    /* CAPI public blobs become their CNG equivalents before the provider sees them */
    Status = NcpConvertLegacyPublicBlob(&pszBlobType, &pbData, &cbData, &Converted);
    if (Status != ERROR_SUCCESS)
        goto Done;

    Key = NcpNewObject(NCP_KEY_MAGIC, Provider);
    if (!Key)
    {
        Status = NTE_NO_MEMORY;
        goto Done;
    }

    for (;;)
    {
        Status = Provider->Table.ImportKey(Provider->Handle, UnwrapKey ? UnwrapKey->Handle : 0, pszBlobType,
                                           pParameterList, &Key->Handle, pbData, cbData, dwFlags);
        if (Status != NTE_UI_REQUIRED)
            break;
        Status = NcpPromptUser(Provider, 0, L"NCryptImportKey", dwFlags);
        if (Status != ERROR_SUCCESS)
            break;
    }

    if (Status == ERROR_SUCCESS)
    {
        /* The key keeps the provider reference taken above */
        *phKey = (NCRYPT_KEY_HANDLE)Key;
        Key = NULL;
        Provider = NULL;
    }

Done:
    if (Key)
        NcpDeleteObject(Key);
    if (Converted)
    {
        SecureZeroMemory(Converted, cbData);
        NcpFree(Converted);
    }
    if (Provider)
        NcpDereferenceProvider(Provider);
    return NcpNormalizeStatus(Status);
}

SECURITY_STATUS
WINAPI
NCryptIsAlgSupported(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ LPCWSTR pszAlgId,
    _In_ DWORD dwFlags)
{
    PNCP_PROVIDER Provider = NcpReferenceProvider(hProvider);
    SECURITY_STATUS Status;

    if (!Provider)
        return NTE_INVALID_HANDLE;

    for (;;)
    {
        Status = Provider->Table.IsAlgSupported(Provider->Handle, pszAlgId, dwFlags);
        if (Status != NTE_UI_REQUIRED)
            break;
        Status = NcpPromptUser(Provider, 0, L"NCryptIsAlgSupported", dwFlags);
        if (Status != ERROR_SUCCESS)
            break;
    }

    NcpDereferenceProvider(Provider);
    return NcpNormalizeStatus(Status);
}

SECURITY_STATUS
WINAPI
NCryptEnumAlgorithms(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_ DWORD dwAlgOperations,
    _Out_ DWORD *pdwAlgCount,
    _Outptr_result_buffer_(*pdwAlgCount) NCryptAlgorithmName **ppAlgList,
    _In_ DWORD dwFlags)
{
    PNCP_PROVIDER Provider = NcpReferenceProvider(hProvider);
    SECURITY_STATUS Status;

    if (!Provider)
        return NTE_INVALID_HANDLE;

    if (!pdwAlgCount || !ppAlgList)
    {
        Status = NTE_INVALID_PARAMETER;
        goto Done;
    }

    for (;;)
    {
        Status = Provider->Table.EnumAlgorithms(Provider->Handle, dwAlgOperations, pdwAlgCount, ppAlgList, dwFlags);
        if (Status != NTE_UI_REQUIRED)
            break;
        Status = NcpPromptUser(Provider, 0, L"NCryptEnumAlgorithms", dwFlags);
        if (Status != ERROR_SUCCESS)
            break;
    }

    if (Status == ERROR_SUCCESS)
        Status = NcpTrackProviderBuffer(Provider, *ppAlgList);

Done:
    NcpDereferenceProvider(Provider);
    return NcpNormalizeStatus(Status);
}

SECURITY_STATUS
WINAPI
NCryptEnumKeys(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _In_opt_ LPCWSTR pszScope,
    _Outptr_ NCryptKeyName **ppKeyName,
    _Inout_ PVOID *ppEnumState,
    _In_ DWORD dwFlags)
{
    PNCP_PROVIDER Provider = NcpReferenceProvider(hProvider);
    PVOID State;
    SECURITY_STATUS Status;

    if (!Provider)
        return NTE_INVALID_HANDLE;

    if (!ppKeyName || !ppEnumState)
    {
        Status = NTE_INVALID_PARAMETER;
        goto Done;
    }

    State = *ppEnumState;
    for (;;)
    {
        Status = Provider->Table.EnumKeys(Provider->Handle, pszScope, ppKeyName, &State, dwFlags);
        if (Status != NTE_UI_REQUIRED)
            break;
        Status = NcpPromptUser(Provider, 0, L"NCryptEnumKeys", dwFlags);
        if (Status != ERROR_SUCCESS)
            break;
    }
    if (Status != ERROR_SUCCESS)
        goto Done;

    /* The state buffer is tracked once, when the enumeration starts */
    if (!*ppEnumState)
    {
        Status = NcpTrackProviderBuffer(Provider, State);
        if (Status != ERROR_SUCCESS)
            goto Done;
    }
    else if (State != *ppEnumState)
    {
        Status = NTE_FAIL;
        goto Done;
    }

    *ppEnumState = State;
    Status = NcpTrackProviderBuffer(Provider, *ppKeyName);

Done:
    NcpDereferenceProvider(Provider);
    return NcpNormalizeStatus(Status);
}

SECURITY_STATUS
WINAPI
NCryptNotifyChangeKey(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _Inout_ HANDLE *phEvent,
    _In_ DWORD dwFlags)
{
    PNCP_PROVIDER Provider = NcpReferenceProvider(hProvider);
    SECURITY_STATUS Status;

    if (!Provider)
        return NTE_INVALID_HANDLE;

    Status = Provider->Table.NotifyChangeKey(Provider->Handle, phEvent, dwFlags);
    NcpDereferenceProvider(Provider);
    return NcpNormalizeStatus(Status);
}

SECURITY_STATUS
WINAPI
NCryptSecretAgreement(
    _In_ NCRYPT_KEY_HANDLE hPrivKey,
    _In_ NCRYPT_KEY_HANDLE hPubKey,
    _Out_ NCRYPT_SECRET_HANDLE *phAgreedSecret,
    _In_ DWORD dwFlags)
{
    PNCP_OBJECT PrivateKey = NcpValidateKey(hPrivKey);
    PNCP_OBJECT PublicKey = NcpValidateKey(hPubKey);
    PNCP_PROVIDER Provider;
    PNCP_OBJECT Secret;
    SECURITY_STATUS Status;

    if (!PrivateKey || !PublicKey)
        return NTE_INVALID_HANDLE;
    Provider = PrivateKey->Provider;

    Secret = NcpNewObject(NCP_SECRET_MAGIC, Provider);
    if (!Secret)
        return NTE_NO_MEMORY;

    for (;;)
    {
        Status = Provider->Table.SecretAgreement(Provider->Handle, PrivateKey->Handle, PublicKey->Handle,
                                                 &Secret->Handle, dwFlags);
        if (Status != NTE_UI_REQUIRED)
            break;
        Status = NcpPromptUser(Provider, PrivateKey->Handle, L"NCryptSecretAgreement", dwFlags);
        if (Status != ERROR_SUCCESS)
            break;
    }

    if (Status != ERROR_SUCCESS)
    {
        NcpDeleteObject(Secret);
        return NcpNormalizeStatus(Status);
    }

    InterlockedIncrement(&Provider->References);
    *phAgreedSecret = (NCRYPT_SECRET_HANDLE)Secret;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
WINAPI
NCryptDeriveKey(
    _In_ NCRYPT_SECRET_HANDLE hSharedSecret,
    _In_ LPCWSTR pwszKDF,
    _In_opt_ NCryptBufferDesc *pParameterList,
    _Out_writes_bytes_to_opt_(cbDerivedKey, *pcbResult) PBYTE pbDerivedKey,
    _In_ DWORD cbDerivedKey,
    _Out_ DWORD *pcbResult,
    _In_ ULONG dwFlags)
{
    PNCP_OBJECT Secret = NcpValidateSecret(hSharedSecret);
    PNCP_PROVIDER Provider;

    if (!Secret)
        return NTE_INVALID_HANDLE;
    Provider = Secret->Provider;

    return NcpNormalizeStatus(Provider->Table.DeriveKey(Provider->Handle, Secret->Handle, pwszKDF, pParameterList,
                                                        pbDerivedKey, cbDerivedKey, pcbResult, dwFlags));
}

SECURITY_STATUS
WINAPI
NCryptKeyDerivation(
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_opt_ NCryptBufferDesc *pParameterList,
    _Out_writes_bytes_to_(cbDerivedKey, *pcbResult) PUCHAR pbDerivedKey,
    _In_ DWORD cbDerivedKey,
    _Out_ DWORD *pcbResult,
    _In_ ULONG dwFlags)
{
    PNCP_OBJECT Key;
    PNCP_PROVIDER Provider;
    SECURITY_STATUS Status;

    if (!pcbResult || !pbDerivedKey || !cbDerivedKey)
        return NTE_INVALID_PARAMETER;

    Key = NcpValidateKey(hKey);
    if (!Key)
        return NTE_INVALID_HANDLE;
    Provider = Key->Provider;

    if (Provider->Table.Version.MajorVersion < 2 || !Provider->Table.KeyDerivation)
        return NTE_NOT_SUPPORTED;

    for (;;)
    {
        Status = Provider->Table.KeyDerivation(Provider->Handle, Key->Handle, pParameterList, pbDerivedKey,
                                               cbDerivedKey, pcbResult, dwFlags);
        if (Status != NTE_UI_REQUIRED)
            break;
        Status = NcpPromptUser(Provider, Key->Handle, L"NCryptKeyDerivation", dwFlags);
        if (Status != ERROR_SUCCESS)
            break;
    }
    return NcpNormalizeStatus(Status);
}

SECURITY_STATUS
WINAPI
NCryptCreateClaim(
    _In_ NCRYPT_KEY_HANDLE hSubjectKey,
    _In_opt_ NCRYPT_KEY_HANDLE hAuthorityKey,
    _In_ DWORD dwClaimType,
    _In_opt_ NCryptBufferDesc *pParameterList,
    _Out_writes_bytes_to_opt_(cbClaimBlob, *pcbResult) PBYTE pbClaimBlob,
    _In_ DWORD cbClaimBlob,
    _Out_ DWORD *pcbResult,
    _In_ DWORD dwFlags)
{
    PNCP_OBJECT Subject = NULL;
    PNCP_OBJECT Authority = NULL;
    PNCP_PROVIDER Provider;

    if (hSubjectKey && !(Subject = NcpValidateKey(hSubjectKey)))
        return NTE_INVALID_HANDLE;
    if (hAuthorityKey && !(Authority = NcpValidateKey(hAuthorityKey)))
        return NTE_INVALID_HANDLE;
    if (!Subject && !Authority)
        return NTE_INVALID_HANDLE;

    Provider = Subject ? Subject->Provider : Authority->Provider;
    if (Provider->Table.Version.MajorVersion < 3 || !Provider->Table.CreateClaim)
        return NTE_NOT_SUPPORTED;

    return NcpNormalizeStatus(Provider->Table.CreateClaim(Provider->Handle, Subject ? Subject->Handle : 0,
                                                          Authority ? Authority->Handle : 0, dwClaimType,
                                                          pParameterList, pbClaimBlob, cbClaimBlob, pcbResult,
                                                          dwFlags));
}

SECURITY_STATUS
WINAPI
NCryptVerifyClaim(
    _In_ NCRYPT_KEY_HANDLE hSubjectKey,
    _In_opt_ NCRYPT_KEY_HANDLE hAuthorityKey,
    _In_ DWORD dwClaimType,
    _In_opt_ NCryptBufferDesc *pParameterList,
    _In_reads_bytes_(cbClaimBlob) PBYTE pbClaimBlob,
    _In_ DWORD cbClaimBlob,
    _Out_ NCryptBufferDesc *pOutput,
    _In_ DWORD dwFlags)
{
    PNCP_OBJECT Subject = NcpValidateKey(hSubjectKey);
    PNCP_OBJECT Authority = NULL;
    PNCP_PROVIDER Provider;

    if (!Subject)
        return NTE_INVALID_HANDLE;
    if (hAuthorityKey && !(Authority = NcpValidateKey(hAuthorityKey)))
        return NTE_INVALID_HANDLE;
    if (!pbClaimBlob)
        return NTE_INVALID_PARAMETER;

    Provider = Subject->Provider;
    if (Provider->Table.Version.MajorVersion < 3 || !Provider->Table.VerifyClaim)
        return NTE_NOT_SUPPORTED;

    return NcpNormalizeStatus(Provider->Table.VerifyClaim(Provider->Handle, Subject->Handle,
                                                          Authority ? Authority->Handle : 0, dwClaimType,
                                                          pParameterList, pbClaimBlob, cbClaimBlob, pOutput,
                                                          dwFlags));
}

SECURITY_STATUS
WINAPI
NCryptEncapsulate(
    _In_ NCRYPT_KEY_HANDLE hKey,
    _Out_writes_bytes_to_opt_(cbSecretKey, *pcbSecretKey) PUCHAR pbSecretKey,
    _In_ ULONG cbSecretKey,
    _Out_ ULONG *pcbSecretKey,
    _Out_writes_bytes_to_opt_(cbCipherText, *pcbCipherText) PUCHAR pbCipherText,
    _In_ ULONG cbCipherText,
    _Out_ ULONG *pcbCipherText,
    _In_ ULONG dwFlags)
{
    PNCP_OBJECT Key;
    PNCP_PROVIDER Provider;
    SECURITY_STATUS Status;

    if (!pcbSecretKey || !pcbCipherText)
        return NTE_INVALID_PARAMETER;

    Key = NcpValidateKey(hKey);
    if (!Key)
        return NTE_INVALID_HANDLE;
    Provider = Key->Provider;

    if (Provider->Table.Version.MajorVersion < 4 || !Provider->Table.Encapsulate)
        return NTE_NOT_SUPPORTED;

    for (;;)
    {
        Status = Provider->Table.Encapsulate(Provider->Handle, Key->Handle, pbSecretKey, cbSecretKey, pcbSecretKey,
                                             pbCipherText, cbCipherText, pcbCipherText, dwFlags);
        if (Status != NTE_UI_REQUIRED)
            break;
        Status = NcpPromptUser(Provider, Key->Handle, L"NCryptEncapsulate", dwFlags);
        if (Status != ERROR_SUCCESS)
            break;
    }
    return NcpNormalizeStatus(Status);
}

SECURITY_STATUS
WINAPI
NCryptDecapsulate(
    _In_ NCRYPT_KEY_HANDLE hKey,
    _In_reads_bytes_(cbCipherText) PUCHAR pbCipherText,
    _In_ ULONG cbCipherText,
    _Out_writes_bytes_to_opt_(cbSecretKey, *pcbSecretKey) PUCHAR pbSecretKey,
    _In_ ULONG cbSecretKey,
    _Out_ ULONG *pcbSecretKey,
    _In_ ULONG dwFlags)
{
    PNCP_OBJECT Key;
    PNCP_PROVIDER Provider;
    SECURITY_STATUS Status;

    if (!pbCipherText || !pcbSecretKey)
        return NTE_INVALID_PARAMETER;

    Key = NcpValidateKey(hKey);
    if (!Key)
        return NTE_INVALID_HANDLE;
    Provider = Key->Provider;

    if (Provider->Table.Version.MajorVersion < 4 || !Provider->Table.Decapsulate)
        return NTE_NOT_SUPPORTED;

    for (;;)
    {
        Status = Provider->Table.Decapsulate(Provider->Handle, Key->Handle, pbCipherText, cbCipherText, pbSecretKey,
                                             cbSecretKey, pcbSecretKey, dwFlags);
        if (Status != NTE_UI_REQUIRED)
            break;
        Status = NcpPromptUser(Provider, Key->Handle, L"NCryptDecapsulate", dwFlags);
        if (Status != ERROR_SUCCESS)
            break;
    }
    return NcpNormalizeStatus(Status);
}
