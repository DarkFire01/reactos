/*
 * PROJECT:     ReactOS CNG Key Isolation Service
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Key storage operations run on behalf of a client
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "keyiso.h"

WINE_DEFAULT_DEBUG_CHANNEL(keyiso);

/* HELPERS ******************************************************************/

static
PKIP_PROVIDER
KipGetProvider(
    _In_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Id)
{
    PKIP_OBJECT Object = KipLookupObject(&Context->Providers, Id, FALSE);

    return Object ? CONTAINING_RECORD(Object, KIP_PROVIDER, Header) : NULL;
}

static
PKIP_KEY
KipGetKey(
    _In_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Id)
{
    PKIP_OBJECT Object = KipLookupObject(&Context->Keys, Id, FALSE);

    return Object ? CONTAINING_RECORD(Object, KIP_KEY, Header) : NULL;
}

/**
 * @brief Folds a release failure into a result that is still successful.
 */
static
SECURITY_STATUS
KipMergeRelease(
    _In_ SECURITY_STATUS Status,
    _In_ PKIP_OBJECT Object)
{
    NTSTATUS ReleaseStatus = KipReleaseObject(Object);

    if (ReleaseStatus < 0 && Status >= 0)
        return ReleaseStatus;
    return Status;
}

static
SECURITY_STATUS
KipProviderResult(
    _In_ SECURITY_STATUS Status)
{
    return (Status != ERROR_SUCCESS) ? KipNormalizeStatus(Status) : ERROR_SUCCESS;
}

/**
 * @brief Builds a provider view of a parameter list. Buffer data stays in the RPC copy.
 */
static
SECURITY_STATUS
KipWrapBufferDesc(
    _In_opt_ KEYISO_BUFFER_DESC *Source,
    _Out_ NCryptBufferDesc **Result)
{
    NCryptBufferDesc *Desc;
    NCryptBuffer *Buffers = NULL;
    ULONG Index;

    *Result = NULL;
    if (!Source)
        return ERROR_SUCCESS;

    if (Source->Count)
    {
        Buffers = KipAlloc(Source->Count * sizeof(*Buffers));
        if (!Buffers)
            return NTE_NO_MEMORY;

        for (Index = 0; Index < Source->Count; Index++)
        {
            Buffers[Index].cbBuffer = Source->Buffers[Index].Size;
            Buffers[Index].BufferType = Source->Buffers[Index].Type;
            Buffers[Index].pvBuffer = Source->Buffers[Index].Data;
        }
    }

    Desc = KipAlloc(sizeof(*Desc));
    if (!Desc)
    {
        KipFree(Buffers);
        return NTE_NO_MEMORY;
    }

    Desc->ulVersion = Source->Version;
    Desc->cBuffers = Source->Count;
    Desc->pBuffers = Buffers;
    *Result = Desc;
    return ERROR_SUCCESS;
}

static
VOID
KipFreeBufferDesc(
    _In_opt_ NCryptBufferDesc *Desc)
{
    if (!Desc)
        return;

    KipFree(Desc->pBuffers);
    KipFree(Desc);
}

/**
 * @brief Deep copies a provider output descriptor into RPC owned memory.
 */
static
BOOLEAN
KipCopyBufferDescOut(
    _In_ NCryptBufferDesc *Source,
    _Out_ KEYISO_BUFFER_DESC *Target)
{
    KEYISO_BUFFER *Buffers = NULL;
    ULONG Index;

    RtlZeroMemory(Target, sizeof(*Target));

    if (Source->cBuffers)
    {
        Buffers = MIDL_user_allocate(Source->cBuffers * sizeof(*Buffers));
        if (!Buffers)
            return FALSE;

        for (Index = 0; Index < Source->cBuffers; Index++)
        {
            Buffers[Index].Size = Source->pBuffers[Index].cbBuffer;
            Buffers[Index].Type = Source->pBuffers[Index].BufferType;
            Buffers[Index].Data = MIDL_user_allocate(Buffers[Index].Size);
            if (!Buffers[Index].Data)
            {
                while (Index--)
                    MIDL_user_free(Buffers[Index].Data);
                MIDL_user_free(Buffers);
                return FALSE;
            }
            RtlCopyMemory(Buffers[Index].Data, Source->pBuffers[Index].pvBuffer, Buffers[Index].Size);
        }
    }

    Target->Version = Source->ulVersion;
    Target->Count = Source->cBuffers;
    Target->Buffers = Buffers;
    return TRUE;
}

/**
 * @brief Copies a provider string into RPC owned memory. Strings of
 * KIP_MAX_NAME_CHARS characters or more are refused.
 */
static
SECURITY_STATUS
KipCopyName(
    _In_opt_ LPCWSTR Source,
    _Out_ LPWSTR *Target)
{
    SIZE_T Chars;

    *Target = NULL;
    if (!Source)
        return NTE_FAIL;

    Chars = wcsnlen(Source, KIP_MAX_NAME_CHARS);
    if (Chars == KIP_MAX_NAME_CHARS)
        return NTE_FAIL;

    *Target = MIDL_user_allocate((Chars + 1) * sizeof(WCHAR));
    if (!*Target)
        return NTE_NO_MEMORY;

    RtlCopyMemory(*Target, Source, (Chars + 1) * sizeof(WCHAR));
    return ERROR_SUCCESS;
}

static
BOOLEAN
KipPropertyNameValid(
    _In_opt_ LPCWSTR Property)
{
    return Property && wcsnlen(Property, KIP_MAX_PROPERTY_CHARS) < KIP_MAX_PROPERTY_CHARS;
}

/**
 * @brief Wraps a fresh provider key handle in a key object owning ProviderRef.
 */
static
SECURITY_STATUS
KipPublishKey(
    _In_ PKIP_CONTEXT Context,
    _In_ PKIP_KEY Key,
    _In_ PKIP_PROVIDER Provider,
    _Out_ ULONGLONG *Id)
{
    Key->Provider = Provider;
    Key->Header.RefCount = 1;
    Key->Header.Closing = FALSE;
    Key->Header.Destroy = KipDestroyKey;
    KipInsertObject(&Context->Keys, &Key->Header, Id);
    return ERROR_SUCCESS;
}

/* PROVIDER OPERATIONS ******************************************************/

SECURITY_STATUS
KipIsAlgSupported(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Provider,
    _In_ LPCWSTR AlgId,
    _In_ DWORD Flags)
{
    PKIP_PROVIDER Prov;
    SECURITY_STATUS Status;

    if (!Context || !(Prov = KipGetProvider(Context, Provider)))
        return NTE_INVALID_HANDLE;

    Status = KipProviderResult(Prov->Table.IsAlgSupported(Prov->Handle, AlgId, Flags));
    return KipMergeRelease(Status, &Prov->Header);
}

/**
 * @brief Enumerates algorithms and returns a deep copy the RPC runtime can free.
 */
SECURITY_STATUS
KipEnumAlgorithms(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Provider,
    _In_ DWORD AlgOperations,
    _Inout_ DWORD *AlgCount,
    _Out_ KEYISO_ALGORITHM_NAME **AlgList,
    _In_ DWORD Flags)
{
    PKIP_PROVIDER Prov;
    NCryptAlgorithmName *Source = NULL;
    KEYISO_ALGORITHM_NAME *List;
    SECURITY_STATUS Status;
    SECURITY_STATUS FreeStatus;
    ULONGLONG Bytes;
    DWORD Index;

    if (!Context || !(Prov = KipGetProvider(Context, Provider)))
        return NTE_INVALID_HANDLE;

    if (!AlgCount || !AlgList)
    {
        Status = NTE_INVALID_PARAMETER;
        goto Done;
    }

    Status = Prov->Table.EnumAlgorithms(Prov->Handle, AlgOperations, AlgCount, &Source, Flags);
    if (Status != ERROR_SUCCESS)
    {
        Status = KipNormalizeStatus(Status);
        goto Done;
    }

    Bytes = (ULONGLONG)*AlgCount * sizeof(*List);
    if (!*AlgCount || Bytes > MAXULONG)
    {
        Status = NTE_FAIL;
        goto Done;
    }

    List = MIDL_user_allocate((SIZE_T)Bytes);
    if (!List)
    {
        Status = NTE_NO_MEMORY;
        goto Done;
    }
    RtlZeroMemory(List, (SIZE_T)Bytes);

    for (Index = 0; Index < *AlgCount; Index++)
    {
        List[Index].Class = Source[Index].dwClass;
        List[Index].Operations = Source[Index].dwAlgOperations;
        List[Index].Flags = Source[Index].dwFlags;

        Status = KipCopyName(Source[Index].pszName, &List[Index].Name);
        if (Status != ERROR_SUCCESS)
            break;
    }

    if (Status != ERROR_SUCCESS)
    {
        for (Index = 0; Index < *AlgCount; Index++)
            MIDL_user_free(List[Index].Name);
        MIDL_user_free(List);
        goto Done;
    }

    *AlgList = List;

Done:
    if (Source)
    {
        FreeStatus = Prov->Table.FreeBuffer(Source);
        if (FreeStatus < 0 && Status >= 0)
            Status = KipNormalizeStatus(FreeStatus);
    }
    return KipMergeRelease(Status, &Prov->Header);
}

/**
 * @brief Returns the next key name. The provider state is kept in the service
 * and the client only sees its id.
 */
SECURITY_STATUS
KipEnumKeys(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Provider,
    _In_opt_ LPCWSTR Scope,
    _Out_ KEYISO_KEY_NAME **KeyName,
    _Inout_ ULONGLONG *EnumState,
    _In_ DWORD Flags)
{
    PKIP_PROVIDER Prov;
    PKIP_ENUM_STATE Existing = NULL;
    PKIP_ENUM_STATE Created = NULL;
    NCryptKeyName *Source = NULL;
    KEYISO_KEY_NAME *Name = NULL;
    PVOID State = NULL;
    SECURITY_STATUS Status;
    SECURITY_STATUS FreeStatus;

    if (!Context || !(Prov = KipGetProvider(Context, Provider)))
        return NTE_INVALID_HANDLE;

    if (!KeyName || !EnumState)
    {
        Status = NTE_INVALID_PARAMETER;
        goto Done;
    }

    if (*EnumState)
    {
        Existing = KipLookupEnumState(Context, *EnumState, FALSE);
        if (!Existing)
        {
            Status = NTE_INVALID_PARAMETER;
            goto Done;
        }
        State = Existing->State;
    }
    else
    {
        Created = KipAlloc(sizeof(*Created));
        if (!Created)
        {
            Status = NTE_NO_MEMORY;
            goto Done;
        }
        RtlZeroMemory(Created, sizeof(*Created));
    }

    Status = Prov->Table.EnumKeys(Prov->Handle, Scope, &Source, &State, Flags);
    if (Status != ERROR_SUCCESS)
    {
        Status = KipNormalizeStatus(Status);
        goto Done;
    }

    Name = MIDL_user_allocate(sizeof(*Name));
    if (!Name)
    {
        Status = NTE_NO_MEMORY;
        goto Done;
    }
    RtlZeroMemory(Name, sizeof(*Name));
    Name->LegacyKeySpec = Source->dwLegacyKeySpec;
    Name->Flags = Source->dwFlags;

    Status = KipCopyName(Source->pszName, &Name->Name);
    if (Status == ERROR_SUCCESS)
        Status = KipCopyName(Source->pszAlgid, &Name->AlgId);
    if (Status != ERROR_SUCCESS)
    {
        Status = (Status == NTE_NO_MEMORY) ? NTE_NO_MEMORY : NTE_FAIL;
        goto Done;
    }

    if (Created)
    {
        KipReferenceObject(&Prov->Header);
        Created->Provider = Prov;
        Created->State = State;
        RtlInitializeCriticalSection(&Created->Lock);
        KipInsertEnumState(Context, Created, EnumState);
        Created = NULL;
    }
    else if (State != Existing->State)
    {
        /* Providers must keep the state they handed out first */
        Status = NTE_FAIL;
        goto Done;
    }

    *KeyName = Name;
    Name = NULL;

Done:
    if (Name)
    {
        MIDL_user_free(Name->Name);
        MIDL_user_free(Name->AlgId);
        MIDL_user_free(Name);
    }
    if (Source)
    {
        FreeStatus = Prov->Table.FreeBuffer(Source);
        if (FreeStatus < 0 && Status >= 0)
            Status = KipNormalizeStatus(FreeStatus);
    }
    if (Created)
        KipFreeSecure(Created);
    if (Existing)
        RtlLeaveCriticalSection(&Existing->Lock);
    return KipMergeRelease(Status, &Prov->Header);
}

SECURITY_STATUS
KipFreeEnumBuffer(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Buffer)
{
    PKIP_ENUM_STATE EnumState;

    if (!Context)
        return NTE_INVALID_HANDLE;

    EnumState = KipLookupEnumState(Context, Buffer, TRUE);
    if (!EnumState)
        return NTE_INVALID_PARAMETER;

    KipDestroyEnumState(EnumState);
    return ERROR_SUCCESS;
}

SECURITY_STATUS
KipOpenKey(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Provider,
    _Out_ ULONGLONG *Key,
    _In_ LPCWSTR KeyName,
    _In_ DWORD LegacyKeySpec,
    _In_ DWORD Flags)
{
    PKIP_PROVIDER Prov;
    PKIP_KEY NewKey;
    SECURITY_STATUS Status;

    if (!Context || !(Prov = KipGetProvider(Context, Provider)))
        return NTE_INVALID_HANDLE;

    if (!Key)
    {
        Status = NTE_INVALID_PARAMETER;
        goto Fail;
    }

    NewKey = KipAlloc(sizeof(*NewKey));
    if (!NewKey)
    {
        Status = NTE_NO_MEMORY;
        goto Fail;
    }
    RtlZeroMemory(NewKey, sizeof(*NewKey));

    Status = Prov->Table.OpenKey(Prov->Handle, &NewKey->Handle, KeyName, LegacyKeySpec, Flags);
    if (Status == ERROR_SUCCESS)
        return KipPublishKey(Context, NewKey, Prov, Key);

    if (NewKey->Handle)
        Prov->Table.FreeKey(Prov->Handle, NewKey->Handle);
    KipFreeSecure(NewKey);

Fail:
    return KipProviderResult(KipMergeRelease(Status, &Prov->Header));
}

SECURITY_STATUS
KipCreatePersistedKey(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Provider,
    _Out_ ULONGLONG *Key,
    _In_ LPCWSTR AlgId,
    _In_opt_ LPCWSTR KeyName,
    _In_ DWORD LegacyKeySpec,
    _In_ DWORD Flags)
{
    PKIP_PROVIDER Prov;
    PKIP_KEY NewKey;
    SECURITY_STATUS Status;

    if (!Context || !(Prov = KipGetProvider(Context, Provider)))
        return KipNormalizeStatus(NTE_INVALID_HANDLE);

    if (!Key)
    {
        Status = NTE_INVALID_PARAMETER;
        goto Fail;
    }

    NewKey = KipAlloc(sizeof(*NewKey));
    if (!NewKey)
    {
        Status = NTE_NO_MEMORY;
        goto Fail;
    }
    RtlZeroMemory(NewKey, sizeof(*NewKey));

    Status = Prov->Table.CreatePersistedKey(Prov->Handle, &NewKey->Handle, AlgId, KeyName, LegacyKeySpec, Flags);
    if (Status == ERROR_SUCCESS)
        return KipPublishKey(Context, NewKey, Prov, Key);

    if (NewKey->Handle)
        Prov->Table.FreeKey(Prov->Handle, NewKey->Handle);
    KipFreeSecure(NewKey);

Fail:
    return KipProviderResult(KipMergeRelease(Status, &Prov->Header));
}

SECURITY_STATUS
KipGetProviderProperty(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Provider,
    _In_ LPCWSTR Property,
    _Out_writes_bytes_opt_(OutputSize) PBYTE Output,
    _In_ DWORD OutputSize,
    _Out_ DWORD *Result,
    _In_ DWORD Flags)
{
    PKIP_PROVIDER Prov;
    SECURITY_STATUS Status;

    if (!Context || !(Prov = KipGetProvider(Context, Provider)))
        return NTE_INVALID_HANDLE;

    if (!KipPropertyNameValid(Property) || !Result)
        Status = NTE_INVALID_PARAMETER;
    else
        Status = KipProviderResult(Prov->Table.GetProviderProperty(Prov->Handle, Property, Output, OutputSize, Result, Flags));

    return KipMergeRelease(Status, &Prov->Header);
}

SECURITY_STATUS
KipSetProviderProperty(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Provider,
    _In_ LPCWSTR Property,
    _In_reads_bytes_(InputSize) PBYTE Input,
    _In_ DWORD InputSize,
    _In_ DWORD Flags)
{
    PKIP_PROVIDER Prov;
    SECURITY_STATUS Status;

    if (!Context || !(Prov = KipGetProvider(Context, Provider)))
        return NTE_INVALID_HANDLE;

    if (Property && !wcscmp(Property, KIP_CLIENT_PID_PROPERTY))
    {
        /* Only the service decides which process a provider works for */
        Status = NTE_PERM;
    }
    else if (!KipPropertyNameValid(Property) || !Input || InputSize > MAXLONG)
    {
        Status = NTE_INVALID_PARAMETER;
    }
    else
    {
        Status = KipProviderResult(Prov->Table.SetProviderProperty(Prov->Handle, Property, Input, InputSize, Flags));
    }

    return KipMergeRelease(Status, &Prov->Header);
}

/* KEY OPERATIONS ***********************************************************/

SECURITY_STATUS
KipGetKeyProperty(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Key,
    _In_ LPCWSTR Property,
    _Out_writes_bytes_opt_(OutputSize) PBYTE Output,
    _In_ DWORD OutputSize,
    _Out_ DWORD *Result,
    _In_ DWORD Flags)
{
    PKIP_KEY KeyObj;
    PKIP_PROVIDER Prov;
    SECURITY_STATUS Status;

    if (!Context || !(KeyObj = KipGetKey(Context, Key)))
        return NTE_INVALID_HANDLE;

    Prov = KeyObj->Provider;
    if (!KipPropertyNameValid(Property) || !Result)
        Status = NTE_INVALID_PARAMETER;
    else
        Status = KipProviderResult(Prov->Table.GetKeyProperty(Prov->Handle, KeyObj->Handle, Property, Output, OutputSize, Result, Flags));

    return KipMergeRelease(Status, &KeyObj->Header);
}

SECURITY_STATUS
KipSetKeyProperty(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Key,
    _In_ LPCWSTR Property,
    _In_reads_bytes_opt_(InputSize) PBYTE Input,
    _In_ DWORD InputSize,
    _In_ DWORD Flags)
{
    PKIP_KEY KeyObj;
    PKIP_PROVIDER Prov;
    SECURITY_STATUS Status;

    if (!Context || !(KeyObj = KipGetKey(Context, Key)))
        return NTE_INVALID_HANDLE;

    Prov = KeyObj->Provider;
    if (!KipPropertyNameValid(Property) || InputSize > MAXLONG)
        Status = NTE_INVALID_PARAMETER;
    else
        Status = KipProviderResult(Prov->Table.SetKeyProperty(Prov->Handle, KeyObj->Handle, Property, Input, InputSize, Flags));

    return KipMergeRelease(Status, &KeyObj->Header);
}

SECURITY_STATUS
KipFinalizeKey(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Key,
    _In_ DWORD Flags)
{
    PKIP_KEY KeyObj;
    SECURITY_STATUS Status;

    if (!Context || !(KeyObj = KipGetKey(Context, Key)))
        return NTE_INVALID_HANDLE;

    /* Finalize reports the provider status unchanged */
    Status = KeyObj->Provider->Table.FinalizeKey(KeyObj->Provider->Handle, KeyObj->Handle, Flags);
    return KipMergeRelease(Status, &KeyObj->Header);
}

/**
 * @brief Deletes a key. The handle stays valid when the provider refuses.
 */
SECURITY_STATUS
KipDeleteKey(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Key,
    _In_ DWORD Flags)
{
    PKIP_OBJECT Object;
    PKIP_KEY KeyObj;
    SECURITY_STATUS Status;

    if (!Context)
        return NTE_INVALID_HANDLE;

    Object = KipLookupObject(&Context->Keys, Key, TRUE);
    if (!Object)
        return NTE_INVALID_HANDLE;
    KeyObj = CONTAINING_RECORD(Object, KIP_KEY, Header);

    Status = KeyObj->Provider->Table.DeleteKey(KeyObj->Provider->Handle, KeyObj->Handle, Flags);
    if (Status < 0)
    {
        KipReviveObject(&Context->Keys, Object);
        return KipNormalizeStatus(Status);
    }

    KipUnlinkObject(&Context->Keys, Object);
    return KipReleaseObject(Object);
}

SECURITY_STATUS
KipEncrypt(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Key,
    _In_reads_bytes_(InputSize) PBYTE Input,
    _In_ DWORD InputSize,
    _In_opt_ PVOID PaddingInfo,
    _Out_writes_bytes_opt_(OutputSize) PBYTE Output,
    _In_ DWORD OutputSize,
    _Out_ DWORD *Result,
    _In_ DWORD Flags)
{
    PKIP_KEY KeyObj;
    PKIP_PROVIDER Prov;
    SECURITY_STATUS Status;

    if (!Context || !(KeyObj = KipGetKey(Context, Key)))
        return NTE_INVALID_HANDLE;

    Prov = KeyObj->Provider;
    if (!Input || !InputSize || !Result)
        Status = NTE_INVALID_PARAMETER;
    else
        Status = KipProviderResult(Prov->Table.Encrypt(Prov->Handle, KeyObj->Handle, Input, InputSize, PaddingInfo, Output, OutputSize, Result, Flags));

    return KipMergeRelease(Status, &KeyObj->Header);
}

SECURITY_STATUS
KipDecrypt(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Key,
    _In_reads_bytes_(InputSize) PBYTE Input,
    _In_ DWORD InputSize,
    _In_opt_ PVOID PaddingInfo,
    _Out_writes_bytes_opt_(OutputSize) PBYTE Output,
    _In_ DWORD OutputSize,
    _Out_ DWORD *Result,
    _In_ DWORD Flags)
{
    PKIP_KEY KeyObj;
    PKIP_PROVIDER Prov;
    SECURITY_STATUS Status;

    if (!Context || !(KeyObj = KipGetKey(Context, Key)))
        return NTE_INVALID_HANDLE;

    Prov = KeyObj->Provider;
    if (!Input || !InputSize || !Result)
        Status = NTE_INVALID_PARAMETER;
    else
        Status = KipProviderResult(Prov->Table.Decrypt(Prov->Handle, KeyObj->Handle, Input, InputSize, PaddingInfo, Output, OutputSize, Result, Flags));

    return KipMergeRelease(Status, &KeyObj->Header);
}

SECURITY_STATUS
KipImportKey(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Provider,
    _In_ ULONGLONG ImportKey,
    _In_ LPCWSTR BlobType,
    _In_opt_ KEYISO_BUFFER_DESC *ParameterList,
    _Out_ ULONGLONG *Key,
    _In_reads_bytes_(DataSize) PBYTE Data,
    _In_ DWORD DataSize,
    _In_ DWORD Flags)
{
    PKIP_PROVIDER Prov;
    PKIP_KEY Wrapping = NULL;
    PKIP_KEY NewKey = NULL;
    NCryptBufferDesc *Params = NULL;
    SECURITY_STATUS Status;

    if (!Context || !(Prov = KipGetProvider(Context, Provider)))
        return NTE_INVALID_HANDLE;

    if (ImportKey)
    {
        Wrapping = KipGetKey(Context, ImportKey);
        if (!Wrapping)
        {
            Status = NTE_INVALID_HANDLE;
            goto Done;
        }
    }

    if (!Key || !Data || !DataSize)
    {
        Status = NTE_INVALID_PARAMETER;
        goto Done;
    }

    Status = KipWrapBufferDesc(ParameterList, &Params);
    if (Status != ERROR_SUCCESS)
        goto Done;

    NewKey = KipAlloc(sizeof(*NewKey));
    if (!NewKey)
    {
        Status = NTE_NO_MEMORY;
        goto Done;
    }
    RtlZeroMemory(NewKey, sizeof(*NewKey));

    Status = Prov->Table.ImportKey(Prov->Handle,
                                   Wrapping ? Wrapping->Handle : 0,
                                   BlobType,
                                   Params,
                                   &NewKey->Handle,
                                   Data,
                                   DataSize,
                                   Flags);
    if (Status != ERROR_SUCCESS)
    {
        Status = KipNormalizeStatus(Status);
        goto Done;
    }

    /* The key keeps its own provider reference; the lookup one is dropped below */
    KipReferenceObject(&Prov->Header);
    KipPublishKey(Context, NewKey, Prov, Key);
    NewKey = NULL;

Done:
    KipFreeBufferDesc(Params);
    if (NewKey)
        KipFreeSecure(NewKey);
    if (Wrapping)
        Status = KipMergeRelease(Status, &Wrapping->Header);
    return KipMergeRelease(Status, &Prov->Header);
}

/**
 * @brief Exports a key. The blob leaves the service encrypted for the
 * caller's logon session, so the output size must be a multiple of 8.
 */
SECURITY_STATUS
KipExportKey(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Key,
    _In_ ULONGLONG ExportKey,
    _In_ LPCWSTR BlobType,
    _In_opt_ KEYISO_BUFFER_DESC *ParameterList,
    _Out_writes_bytes_opt_(OutputSize) PBYTE Output,
    _In_ DWORD OutputSize,
    _Out_ DWORD *Result,
    _In_ DWORD Flags)
{
    PKIP_KEY KeyObj;
    PKIP_KEY Wrapping = NULL;
    PKIP_PROVIDER Prov;
    NCryptBufferDesc *Params = NULL;
    SECURITY_STATUS Status;

    if (!Context || !(KeyObj = KipGetKey(Context, Key)))
        return NTE_INVALID_HANDLE;
    Prov = KeyObj->Provider;

    if (ExportKey)
    {
        Wrapping = KipGetKey(Context, ExportKey);
        if (!Wrapping)
        {
            Status = NTE_INVALID_HANDLE;
            goto Done;
        }
    }

    if (!Result)
    {
        Status = NTE_INVALID_PARAMETER;
        goto Done;
    }

    Status = KipWrapBufferDesc(ParameterList, &Params);
    if (Status != ERROR_SUCCESS)
        goto Done;

    if (OutputSize)
    {
        if (OutputSize % 8)
        {
            Status = NTE_INVALID_PARAMETER;
            goto Done;
        }
        RtlZeroMemory(Output, OutputSize);
    }

    Status = Prov->Table.ExportKey(Prov->Handle,
                                   KeyObj->Handle,
                                   Wrapping ? Wrapping->Handle : 0,
                                   BlobType,
                                   Params,
                                   Output,
                                   OutputSize,
                                   Result,
                                   Flags);
    if (Status != ERROR_SUCCESS)
    {
        Status = KipNormalizeStatus(Status);
    }
    else if (OutputSize)
    {
        if (!NT_SUCCESS(RtlEncryptMemory(Output, OutputSize, RTL_ENCRYPT_OPTION_SAME_LOGON)))
            Status = NTE_INTERNAL_ERROR;
    }

Done:
    KipFreeBufferDesc(Params);
    Status = KipMergeRelease(Status, &KeyObj->Header);
    if (Wrapping)
        Status = KipMergeRelease(Status, &Wrapping->Header);
    return Status;
}

SECURITY_STATUS
KipSignHash(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Key,
    _In_opt_ PVOID PaddingInfo,
    _In_reads_bytes_(HashSize) PBYTE Hash,
    _In_ DWORD HashSize,
    _Out_writes_bytes_opt_(SignatureSize) PBYTE Signature,
    _In_ DWORD SignatureSize,
    _Out_ DWORD *Result,
    _In_ DWORD Flags)
{
    PKIP_KEY KeyObj;
    PKIP_PROVIDER Prov;
    SECURITY_STATUS Status;

    if (!Context || !(KeyObj = KipGetKey(Context, Key)))
        return NTE_INVALID_HANDLE;

    Prov = KeyObj->Provider;
    Status = KipProviderResult(Prov->Table.SignHash(Prov->Handle, KeyObj->Handle, PaddingInfo, Hash, HashSize, Signature, SignatureSize, Result, Flags));
    return KipMergeRelease(Status, &KeyObj->Header);
}

SECURITY_STATUS
KipVerifySignature(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Key,
    _In_opt_ PVOID PaddingInfo,
    _In_reads_bytes_(HashSize) PBYTE Hash,
    _In_ DWORD HashSize,
    _In_reads_bytes_(SignatureSize) PBYTE Signature,
    _In_ DWORD SignatureSize,
    _In_ DWORD Flags)
{
    PKIP_KEY KeyObj;
    PKIP_PROVIDER Prov;
    SECURITY_STATUS Status;

    if (!Context || !(KeyObj = KipGetKey(Context, Key)))
        return NTE_INVALID_HANDLE;

    Prov = KeyObj->Provider;
    Status = KipProviderResult(Prov->Table.VerifySignature(Prov->Handle, KeyObj->Handle, PaddingInfo, Hash, HashSize, Signature, SignatureSize, Flags));
    return KipMergeRelease(Status, &KeyObj->Header);
}

/* NOTIFICATIONS ************************************************************/

/**
 * @brief Duplicates a provider event into the client process.
 */
static
NTSTATUS
KipDuplicateToClient(
    _In_ PKIP_CONTEXT Context,
    _In_ HANDLE Event,
    _Out_ HANDLE *ClientEvent)
{
    OBJECT_ATTRIBUTES Attributes;
    CLIENT_ID ClientId;
    HANDLE Process = NULL;
    HANDLE Target = NULL;
    NTSTATUS Status;
    DWORD Error;

    *ClientEvent = INVALID_HANDLE_VALUE;

    InitializeObjectAttributes(&Attributes, NULL, 0, NULL, NULL);
    ClientId.UniqueProcess = ULongToHandle(Context->ClientPid);
    ClientId.UniqueThread = NULL;

    Status = NtOpenProcess(&Process, PROCESS_DUP_HANDLE | PROCESS_QUERY_INFORMATION, &Attributes, &ClientId);
    if (!NT_SUCCESS(Status))
        return Status;

    if (DuplicateHandle(GetCurrentProcess(), Event, Process, &Target, 0, FALSE, DUPLICATE_SAME_ACCESS))
    {
        *ClientEvent = Target;
    }
    else
    {
        Error = GetLastError();
        Status = ((LONG)Error > 0) ? (NTSTATUS)(0xC0070000 | (Error & 0xFFFF)) : (NTSTATUS)Error;
    }

    NtClose(Process);
    return Status;
}

static
PKIP_NOTIFY_EVENT
KipFindNotifyEvent(
    _In_ PKIP_PROVIDER Provider,
    _In_ ULONGLONG ClientEvent)
{
    PLIST_ENTRY Entry;
    PKIP_NOTIFY_EVENT Found = NULL;

    RtlEnterCriticalSection(&Provider->EventLock);
    for (Entry = Provider->Events.Flink; Entry != &Provider->Events; Entry = Entry->Flink)
    {
        PKIP_NOTIFY_EVENT Event = CONTAINING_RECORD(Entry, KIP_NOTIFY_EVENT, Link);

        if (Event->ClientEvent == ClientEvent)
        {
            Found = Event;
            break;
        }
    }
    RtlLeaveCriticalSection(&Provider->EventLock);

    return Found;
}

/**
 * @brief Registers, queries or drops a key change notification. On register
 * the provider event is duplicated into the client and that handle returned.
 */
SECURITY_STATUS
KipNotifyChangeKey(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Provider,
    _Inout_ ULONGLONG *Event,
    _In_ DWORD Flags)
{
    PKIP_PROVIDER Prov;
    PKIP_NOTIFY_EVENT Mapping;
    HANDLE ProviderEvent = NULL;
    HANDLE ClientEvent;
    SECURITY_STATUS Status;
    SECURITY_STATUS UnregisterStatus;

    if (!Context || !(Prov = KipGetProvider(Context, Provider)))
        return NTE_INVALID_HANDLE;

    if (!Event)
    {
        Status = NTE_INVALID_PARAMETER;
        goto Done;
    }

    if (!(Flags & NCRYPT_REGISTER_NOTIFY_FLAG))
    {
        Mapping = KipFindNotifyEvent(Prov, *Event);
        if (!Mapping)
        {
            Status = NTE_INVALID_PARAMETER;
            goto Done;
        }

        ProviderEvent = Mapping->ProviderEvent;
        if (Flags & NCRYPT_UNREGISTER_NOTIFY_FLAG)
        {
            RtlEnterCriticalSection(&Prov->EventLock);
            RemoveEntryList(&Mapping->Link);
            RtlLeaveCriticalSection(&Prov->EventLock);
            *Event = (ULONGLONG)-1;
            KipFree(Mapping);
        }
    }

    Status = Prov->Table.NotifyChangeKey(Prov->Handle, &ProviderEvent, Flags);
    if (Status != ERROR_SUCCESS)
    {
        Status = KipNormalizeStatus(Status);
        goto Done;
    }

    if (Flags & NCRYPT_REGISTER_NOTIFY_FLAG)
    {
        *Event = (ULONGLONG)-1;

        Mapping = KipAlloc(sizeof(*Mapping));
        if (!Mapping)
        {
            Status = STATUS_NO_MEMORY;
            goto Done;
        }

        Status = KipDuplicateToClient(Context, ProviderEvent, &ClientEvent);
        if (!NT_SUCCESS(Status))
        {
            KipFree(Mapping);
            goto Done;
        }

        Mapping->ProviderEvent = ProviderEvent;
        Mapping->ClientEvent = (ULONGLONG)(ULONG_PTR)ClientEvent;
        *Event = Mapping->ClientEvent;

        RtlEnterCriticalSection(&Prov->EventLock);
        InsertHeadList(&Prov->Events, &Mapping->Link);
        RtlLeaveCriticalSection(&Prov->EventLock);
    }

    /* The provider event now belongs to the mapping or was already released */
    ProviderEvent = NULL;
    Status = ERROR_SUCCESS;

Done:
    if (ProviderEvent && ProviderEvent != INVALID_HANDLE_VALUE)
    {
        UnregisterStatus = Prov->Table.NotifyChangeKey(Prov->Handle, &ProviderEvent, NCRYPT_UNREGISTER_NOTIFY_FLAG);
        if (UnregisterStatus < 0 && Status >= 0)
            Status = KipNormalizeStatus(UnregisterStatus);
    }
    return KipMergeRelease(Status, &Prov->Header);
}

/* SECRETS AND DERIVATION ***************************************************/

SECURITY_STATUS
KipSecretAgreement(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG PrivateKey,
    _In_ ULONGLONG PublicKey,
    _Out_ ULONGLONG *Secret,
    _In_ DWORD Flags)
{
    PKIP_KEY PrivObj;
    PKIP_KEY PubObj;
    PKIP_PROVIDER Prov;
    PKIP_SECRET NewSecret;
    SECURITY_STATUS Status;

    if (!Context || !(PrivObj = KipGetKey(Context, PrivateKey)))
        return NTE_INVALID_HANDLE;

    PubObj = KipGetKey(Context, PublicKey);
    if (!PubObj)
        return KipMergeRelease(NTE_INVALID_HANDLE, &PrivObj->Header);

    Prov = PrivObj->Provider;
    if (!Secret)
    {
        Status = NTE_INVALID_PARAMETER;
        goto Done;
    }

    NewSecret = KipAlloc(sizeof(*NewSecret));
    if (!NewSecret)
    {
        Status = NTE_NO_MEMORY;
        goto Done;
    }
    RtlZeroMemory(NewSecret, sizeof(*NewSecret));

    Status = Prov->Table.SecretAgreement(Prov->Handle, PrivObj->Handle, PubObj->Handle, &NewSecret->Handle, Flags);
    if (Status != ERROR_SUCCESS)
    {
        KipFreeSecure(NewSecret);
        Status = KipNormalizeStatus(Status);
        goto Done;
    }

    KipReferenceObject(&Prov->Header);
    NewSecret->Provider = Prov;
    NewSecret->Header.RefCount = 1;
    NewSecret->Header.Destroy = KipDestroySecret;
    KipInsertObject(&Context->Secrets, &NewSecret->Header, Secret);

Done:
    Status = KipMergeRelease(Status, &PubObj->Header);
    return KipMergeRelease(Status, &PrivObj->Header);
}

SECURITY_STATUS
KipDeriveKey(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Secret,
    _In_ LPCWSTR Kdf,
    _In_opt_ KEYISO_BUFFER_DESC *ParameterList,
    _Out_writes_bytes_opt_(DerivedKeySize) PBYTE DerivedKey,
    _In_ DWORD DerivedKeySize,
    _Out_ DWORD *Result,
    _In_ DWORD Flags)
{
    PKIP_OBJECT Object;
    PKIP_SECRET SecretObj;
    NCryptBufferDesc *Params = NULL;
    SECURITY_STATUS Status;

    if (!Context || !(Object = KipLookupObject(&Context->Secrets, Secret, FALSE)))
        return KipNormalizeStatus(NTE_INVALID_HANDLE);
    SecretObj = CONTAINING_RECORD(Object, KIP_SECRET, Header);

    if (!Result)
    {
        Status = NTE_INVALID_PARAMETER;
    }
    else
    {
        Status = KipWrapBufferDesc(ParameterList, &Params);
        if (Status == ERROR_SUCCESS)
        {
            Status = KipProviderResult(SecretObj->Provider->Table.DeriveKey(SecretObj->Provider->Handle,
                                                                            SecretObj->Handle,
                                                                            Kdf,
                                                                            Params,
                                                                            DerivedKey,
                                                                            DerivedKeySize,
                                                                            Result,
                                                                            Flags));
            KipFreeBufferDesc(Params);
        }
    }

    return KipNormalizeStatus(KipMergeRelease(Status, Object));
}

SECURITY_STATUS
KipKeyDerivation(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Key,
    _In_opt_ KEYISO_BUFFER_DESC *ParameterList,
    _Out_writes_bytes_opt_(DerivedKeySize) PBYTE DerivedKey,
    _In_ DWORD DerivedKeySize,
    _Out_ DWORD *Result,
    _In_ DWORD Flags)
{
    PKIP_KEY KeyObj;
    PKIP_PROVIDER Prov;
    NCryptBufferDesc *Params = NULL;
    SECURITY_STATUS Status;

    if (!Context || !(KeyObj = KipGetKey(Context, Key)))
        return NTE_INVALID_HANDLE;

    Prov = KeyObj->Provider;
    if (!Result)
    {
        Status = NTE_INVALID_PARAMETER;
    }
    else if (!Prov->Table.KeyDerivation)
    {
        Status = NTE_NOT_SUPPORTED;
    }
    else
    {
        Status = KipWrapBufferDesc(ParameterList, &Params);
        if (Status == ERROR_SUCCESS)
        {
            Status = KipProviderResult(Prov->Table.KeyDerivation(Prov->Handle, KeyObj->Handle, Params, DerivedKey, DerivedKeySize, Result, Flags));
            KipFreeBufferDesc(Params);
        }
    }

    return KipMergeRelease(Status, &KeyObj->Header);
}

/* CLAIMS AND ENCAPSULATION *************************************************/

SECURITY_STATUS
KipCreateClaim(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG SubjectKey,
    _In_ ULONGLONG AuthorityKey,
    _In_ DWORD ClaimType,
    _In_opt_ KEYISO_BUFFER_DESC *ParameterList,
    _Out_writes_bytes_opt_(ClaimBlobSize) PBYTE ClaimBlob,
    _In_ DWORD ClaimBlobSize,
    _Out_ DWORD *Result,
    _In_ DWORD Flags)
{
    PKIP_KEY Subject;
    PKIP_KEY Authority = NULL;
    PKIP_PROVIDER Prov;
    NCryptBufferDesc *Params = NULL;
    SECURITY_STATUS Status;

    if (!Context || !(Subject = KipGetKey(Context, SubjectKey)))
        return NTE_INVALID_HANDLE;

    Prov = Subject->Provider;
    if (AuthorityKey && !(Authority = KipGetKey(Context, AuthorityKey)))
    {
        Status = NTE_INVALID_HANDLE;
    }
    else if (!Prov->Table.CreateClaim)
    {
        Status = NTE_NOT_SUPPORTED;
    }
    else
    {
        Status = KipWrapBufferDesc(ParameterList, &Params);
        if (Status == ERROR_SUCCESS)
        {
            Status = KipProviderResult(Prov->Table.CreateClaim(Prov->Handle,
                                                               Subject->Handle,
                                                               Authority ? Authority->Handle : 0,
                                                               ClaimType,
                                                               Params,
                                                               ClaimBlob,
                                                               ClaimBlobSize,
                                                               Result,
                                                               Flags));
            KipFreeBufferDesc(Params);
        }
    }

    Status = KipMergeRelease(Status, &Subject->Header);
    if (Authority)
        Status = KipMergeRelease(Status, &Authority->Header);
    return Status;
}

/**
 * @brief Verifies a claim and copies the provider's output buffers back to the client.
 */
SECURITY_STATUS
KipVerifyClaim(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG SubjectKey,
    _In_ ULONGLONG AuthorityKey,
    _In_ DWORD ClaimType,
    _In_opt_ KEYISO_BUFFER_DESC *ParameterList,
    _In_reads_bytes_(ClaimBlobSize) PBYTE ClaimBlob,
    _In_ DWORD ClaimBlobSize,
    _Out_ KEYISO_BUFFER_DESC *Output,
    _In_ DWORD Flags)
{
    PKIP_KEY Subject;
    PKIP_KEY Authority = NULL;
    PKIP_PROVIDER Prov;
    NCryptBufferDesc *Params = NULL;
    NCryptBufferDesc Verified;
    SECURITY_STATUS Status;
    ULONG Index;

    RtlZeroMemory(&Verified, sizeof(Verified));

    if (!Context || !(Subject = KipGetKey(Context, SubjectKey)))
        return NTE_INVALID_HANDLE;

    Prov = Subject->Provider;
    if (AuthorityKey && !(Authority = KipGetKey(Context, AuthorityKey)))
    {
        Status = NTE_INVALID_HANDLE;
    }
    else if (!Prov->Table.VerifyClaim)
    {
        Status = NTE_NOT_SUPPORTED;
    }
    else
    {
        Status = KipWrapBufferDesc(ParameterList, &Params);
        if (Status == ERROR_SUCCESS)
        {
            Status = Prov->Table.VerifyClaim(Prov->Handle,
                                             Subject->Handle,
                                             Authority ? Authority->Handle : 0,
                                             ClaimType,
                                             Params,
                                             ClaimBlob,
                                             ClaimBlobSize,
                                             &Verified,
                                             Flags);
            if (Status != ERROR_SUCCESS)
                Status = KipNormalizeStatus(Status);
            else if (!KipCopyBufferDescOut(&Verified, Output))
                Status = NTE_NO_MEMORY;
            KipFreeBufferDesc(Params);
        }
    }

    /* Output buffers came from the provider and go back to it */
    for (Index = 0; Index < Verified.cBuffers; Index++)
    {
        if (Verified.pBuffers[Index].pvBuffer)
            Prov->Table.FreeBuffer(Verified.pBuffers[Index].pvBuffer);
    }
    if (Verified.pBuffers)
        Prov->Table.FreeBuffer(Verified.pBuffers);

    Status = KipMergeRelease(Status, &Subject->Header);
    if (Authority)
        Status = KipMergeRelease(Status, &Authority->Header);
    return Status;
}

SECURITY_STATUS
KipEncapsulate(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Key,
    _Out_writes_bytes_opt_(SecretKeySize) PBYTE SecretKey,
    _In_ DWORD SecretKeySize,
    _Out_ DWORD *SecretKeyResult,
    _Out_writes_bytes_opt_(CipherTextSize) PBYTE CipherText,
    _In_ DWORD CipherTextSize,
    _Out_ DWORD *CipherTextResult,
    _In_ DWORD Flags)
{
    PKIP_KEY KeyObj;
    PKIP_PROVIDER Prov;
    SECURITY_STATUS Status;

    if (!SecretKeyResult || !CipherTextResult)
        return NTE_INVALID_PARAMETER;

    if (!Context || !(KeyObj = KipGetKey(Context, Key)))
        return NTE_INVALID_HANDLE;

    Prov = KeyObj->Provider;
    if (!Prov->Table.Encapsulate)
        Status = NTE_NOT_SUPPORTED;
    else
        Status = KipProviderResult(Prov->Table.Encapsulate(Prov->Handle, KeyObj->Handle, SecretKey, SecretKeySize, SecretKeyResult, CipherText, CipherTextSize, CipherTextResult, Flags));

    return KipMergeRelease(Status, &KeyObj->Header);
}

SECURITY_STATUS
KipDecapsulate(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Key,
    _In_reads_bytes_(CipherTextSize) PBYTE CipherText,
    _In_ DWORD CipherTextSize,
    _Out_writes_bytes_opt_(SecretKeySize) PBYTE SecretKey,
    _In_ DWORD SecretKeySize,
    _Out_ DWORD *SecretKeyResult,
    _In_ DWORD Flags)
{
    PKIP_KEY KeyObj;
    PKIP_PROVIDER Prov;
    SECURITY_STATUS Status;

    if (!SecretKeyResult)
        return NTE_INVALID_PARAMETER;

    if (!Context || !(KeyObj = KipGetKey(Context, Key)))
        return NTE_INVALID_HANDLE;

    Prov = KeyObj->Provider;
    if (!Prov->Table.Decapsulate)
        Status = NTE_NOT_SUPPORTED;
    else
        Status = KipProviderResult(Prov->Table.Decapsulate(Prov->Handle, KeyObj->Handle, CipherText, CipherTextSize, SecretKey, SecretKeySize, SecretKeyResult, Flags));

    return KipMergeRelease(Status, &KeyObj->Header);
}
