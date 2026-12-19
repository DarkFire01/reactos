/*
 * PROJECT:     ReactOS CNG Key Isolation Service
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Client contexts, handle tables and provider loading
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "keyiso.h"

WINE_DEFAULT_DEBUG_CHANNEL(keyiso);

/* Longest provider image name accepted from the registry, in characters. */
#define KIP_MAX_IMAGE_CHARS     2048

static LIST_ENTRY KipContextList = { &KipContextList, &KipContextList };
static RTL_CRITICAL_SECTION KipLoaderLock;
static BOOLEAN KipLoaderReady;
static PKIP_IMAGE KipImageList;

typedef struct _KIP_STATUS_MAP
{
    ULONG From;
    ULONG To;
} KIP_STATUS_MAP;

/* Win32 and NT failures a provider may return, and what the client sees instead */
static const KIP_STATUS_MAP KipStatusMap[] =
{
    { ERROR_FILE_NOT_FOUND, (ULONG)NTE_NOT_FOUND },
    { ERROR_PATH_NOT_FOUND, (ULONG)NTE_NOT_FOUND },
    { ERROR_ACCESS_DENIED, (ULONG)NTE_PERM },
    { ERROR_NOT_ENOUGH_MEMORY, (ULONG)NTE_NO_MEMORY },
    { ERROR_OUTOFMEMORY, (ULONG)NTE_NO_MEMORY },
    { ERROR_INVALID_PARAMETER, (ULONG)NTE_INVALID_PARAMETER },
    { ERROR_DISK_FULL, (ULONG)HRESULT_FROM_WIN32(ERROR_DISK_FULL) },
    { ERROR_INSUFFICIENT_BUFFER, (ULONG)NTE_BUFFER_TOO_SMALL },
    { ERROR_ALREADY_EXISTS, (ULONG)NTE_EXISTS },
    { ERROR_ARITHMETIC_OVERFLOW, (ULONG)HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW) },
    { ERROR_INTERNAL_ERROR, (ULONG)NTE_INTERNAL_ERROR },
    { (ULONG)STATUS_INVALID_HANDLE, (ULONG)NTE_INVALID_HANDLE },
    { (ULONG)STATUS_INVALID_PARAMETER, (ULONG)NTE_INVALID_PARAMETER },
    { (ULONG)STATUS_NO_MEMORY, (ULONG)NTE_NO_MEMORY },
    { (ULONG)STATUS_BUFFER_TOO_SMALL, (ULONG)NTE_BUFFER_TOO_SMALL },
    { (ULONG)STATUS_INVALID_IMAGE_FORMAT, (ULONG)NTE_PROVIDER_DLL_FAIL },
    { (ULONG)STATUS_INSUFFICIENT_RESOURCES, (ULONG)NTE_NO_MEMORY },
    { (ULONG)STATUS_NOT_SUPPORTED, (ULONG)NTE_NOT_SUPPORTED },
    { (ULONG)STATUS_INTERNAL_ERROR, (ULONG)NTE_INTERNAL_ERROR },
    { (ULONG)STATUS_DLL_NOT_FOUND, (ULONG)NTE_PROV_DLL_NOT_FOUND },
    { (ULONG)STATUS_ENTRYPOINT_NOT_FOUND, (ULONG)NTE_PROVIDER_DLL_FAIL },
    { (ULONG)STATUS_DLL_INIT_FAILED, (ULONG)NTE_PROVIDER_DLL_FAIL },
    { (ULONG)STATUS_INVALID_SIGNATURE, (ULONG)NTE_BAD_SIGNATURE },
};

/* ALLOCATION ***************************************************************/

_Ret_maybenull_
PVOID
KipAlloc(
    _In_ SIZE_T Size)
{
    return RtlAllocateHeap(RtlGetProcessHeap(), 0, Size);
}

VOID
KipFree(
    _In_opt_ PVOID Buffer)
{
    if (Buffer)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
}

/**
 * @brief Wipes a heap block before returning it.
 */
VOID
KipFreeSecure(
    _In_opt_ PVOID Buffer)
{
    SIZE_T Size;

    if (!Buffer)
        return;

    Size = RtlSizeHeap(RtlGetProcessHeap(), 0, Buffer);
    if (Size != (SIZE_T)-1)
        SecureZeroMemory(Buffer, Size);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
}

void __RPC_FAR * __RPC_USER
MIDL_user_allocate(SIZE_T Length)
{
    return RtlAllocateHeap(RtlGetProcessHeap(), 0, Length);
}

void __RPC_USER
MIDL_user_free(void __RPC_FAR *Buffer)
{
    KipFreeSecure(Buffer);
}

/* STATUS *******************************************************************/

/**
 * @brief Converts a provider failure to the NTE_ value a CNG client expects.
 */
SECURITY_STATUS
KipNormalizeStatus(
    _In_ LONG Status)
{
    ULONG Facility = ((ULONG)Status >> 16) & 0x1FFF;
    ULONG Index;

    if (Facility == FACILITY_SECURITY || Facility == FACILITY_SCARD)
        return Status;

    for (Index = 0; Index < ARRAYSIZE(KipStatusMap); Index++)
    {
        if (KipStatusMap[Index].From == (ULONG)Status)
            return (SECURITY_STATUS)KipStatusMap[Index].To;
    }

    return Status;
}

/* HANDLE TABLES ************************************************************/

static
NTSTATUS
KipInitializeTable(
    _Out_ PKIP_TABLE Table)
{
    InitializeListHead(&Table->Head);
    Table->LastId = 0;
    return RtlInitializeCriticalSection(&Table->Lock);
}

LONG64
KipReferenceObject(
    _In_ PKIP_OBJECT Object)
{
    return InterlockedIncrement64(&Object->RefCount);
}

/**
 * @brief Drops one reference and destroys the object with the last one.
 */
NTSTATUS
KipReleaseObject(
    _In_ PKIP_OBJECT Object)
{
    NTSTATUS Status;

    if (InterlockedDecrement64(&Object->RefCount) != 0)
        return STATUS_SUCCESS;

    Status = Object->Destroy(Object);
    return (Status < 0) ? Status : STATUS_SUCCESS;
}

/**
 * @brief Publishes an object under a fresh id. The table owns one reference.
 */
VOID
KipInsertObject(
    _In_ PKIP_TABLE Table,
    _In_ PKIP_OBJECT Object,
    _Out_ ULONGLONG *Id)
{
    RtlEnterCriticalSection(&Table->Lock);
    Object->Id = ++Table->LastId;
    *Id = Object->Id;
    KipReferenceObject(Object);
    InsertHeadList(&Table->Head, &Object->Link);
    RtlLeaveCriticalSection(&Table->Lock);
}

/**
 * @brief Finds a live object by id.
 * With Claim the object is marked closing and no reference is taken,
 * otherwise the caller receives a new reference.
 */
_Ret_maybenull_
PKIP_OBJECT
KipLookupObject(
    _In_ PKIP_TABLE Table,
    _In_ ULONGLONG Id,
    _In_ BOOLEAN Claim)
{
    PLIST_ENTRY Entry;
    PKIP_OBJECT Found = NULL;

    RtlEnterCriticalSection(&Table->Lock);
    for (Entry = Table->Head.Flink; Entry != &Table->Head; Entry = Entry->Flink)
    {
        PKIP_OBJECT Object = CONTAINING_RECORD(Entry, KIP_OBJECT, Link);

        if (Object->Id != Id)
            continue;

        if (!Object->Closing)
        {
            if (Claim)
                Object->Closing = TRUE;
            else
                KipReferenceObject(Object);
            Found = Object;
        }
        break;
    }
    RtlLeaveCriticalSection(&Table->Lock);

    return Found;
}

/**
 * @brief Undoes a claim when the close it was taken for did not happen.
 */
VOID
KipReviveObject(
    _In_ PKIP_TABLE Table,
    _In_ PKIP_OBJECT Object)
{
    RtlEnterCriticalSection(&Table->Lock);
    Object->Closing = FALSE;
    RtlLeaveCriticalSection(&Table->Lock);
}

/**
 * @brief Removes an object from its table and drops the table reference.
 */
NTSTATUS
KipUnlinkObject(
    _In_ PKIP_TABLE Table,
    _In_ PKIP_OBJECT Object)
{
    NTSTATUS Status;

    RtlEnterCriticalSection(&Table->Lock);
    RemoveEntryList(&Object->Link);
    Status = KipReleaseObject(Object);
    RtlLeaveCriticalSection(&Table->Lock);

    return Status;
}

/**
 * @brief Closes a handle: drops the table reference and the creation reference.
 */
SECURITY_STATUS
KipCloseObject(
    _In_ PKIP_TABLE Table,
    _In_ ULONGLONG Id)
{
    PKIP_OBJECT Object;

    Object = KipLookupObject(Table, Id, TRUE);
    if (!Object)
        return NTE_INVALID_HANDLE;

    KipUnlinkObject(Table, Object);
    return KipReleaseObject(Object);
}

static
VOID
KipRundownTable(
    _In_ PKIP_TABLE Table)
{
    RtlEnterCriticalSection(&Table->Lock);
    while (!IsListEmpty(&Table->Head))
    {
        PKIP_OBJECT Object = CONTAINING_RECORD(Table->Head.Flink, KIP_OBJECT, Link);

        /* The client is gone, so outstanding references die with the table */
        Object->RefCount = 1;
        KipUnlinkObject(Table, Object);
    }
    RtlLeaveCriticalSection(&Table->Lock);
}

/* PROVIDER IMAGES **********************************************************/

NTSTATUS
KipInitializeLoader(VOID)
{
    NTSTATUS Status;

    Status = RtlInitializeCriticalSection(&KipLoaderLock);
    if (NT_SUCCESS(Status))
        KipLoaderReady = TRUE;
    return Status;
}

VOID
KipUninitializeLoader(VOID)
{
    if (!KipLoaderReady)
        return;

    KipLoaderReady = FALSE;
    RtlDeleteCriticalSection(&KipLoaderLock);
}

static
NTSTATUS
KipLoadImageFile(
    _In_ LPCWSTR ImageName,
    _Out_ HMODULE *Module)
{
    LPWSTR Path;
    UINT DirChars;
    SIZE_T NameChars = wcslen(ImageName);
    NTSTATUS Status = STATUS_SUCCESS;

    *Module = NULL;

    DirChars = GetSystemDirectoryW(NULL, 0);
    if (!DirChars)
        return STATUS_OBJECT_PATH_NOT_FOUND;

    Path = KipAlloc((DirChars + NameChars + 2) * sizeof(WCHAR));
    if (!Path)
        return STATUS_NO_MEMORY;

    DirChars = GetSystemDirectoryW(Path, DirChars);
    if (!DirChars)
    {
        KipFree(Path);
        return STATUS_OBJECT_PATH_NOT_FOUND;
    }

    Path[DirChars] = L'\\';
    RtlCopyMemory(&Path[DirChars + 1], ImageName, (NameChars + 1) * sizeof(WCHAR));

    *Module = LoadLibraryExW(Path, NULL, 0);
    if (!*Module)
    {
        Status = (GetLastError() == ERROR_MOD_NOT_FOUND) ? STATUS_DLL_NOT_FOUND
                                                        : STATUS_INVALID_IMAGE_FORMAT;
        ERR("Failed to load provider image %S\n", Path);
    }

    KipFree(Path);
    return Status;
}

/**
 * @brief Fetches the key storage table of a loaded provider image into Table.
 */
static
NTSTATUS
KipQueryInterface(
    _In_ HMODULE Module,
    _In_ LPCWSTR ProviderName,
    _Out_ NCRYPT_KEY_STORAGE_FUNCTION_TABLE *Table)
{
    GetKeyStorageInterfaceFn GetInterface;
    NCRYPT_KEY_STORAGE_FUNCTION_TABLE *Source = NULL;
    NTSTATUS Status;

    GetInterface = (GetKeyStorageInterfaceFn)GetProcAddress(Module, "GetKeyStorageInterface");
    if (!GetInterface)
        return STATUS_ENTRYPOINT_NOT_FOUND;

    /* The service always wants the provider's in-process table */
    Status = GetInterface(ProviderName, &Source, 1);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!Source || !Source->Version.MajorVersion)
        return STATUS_NOT_SUPPORTED;

    *Table = *Source;
    return STATUS_SUCCESS;
}

/**
 * @brief Loads (or reuses) the user mode image of a provider and copies its table.
 * Once loaded, an image stays in the cache for the life of the service.
 */
static
NTSTATUS
KipLoadProvider(
    _In_ PCRYPT_PROVIDER_REF ProviderRef,
    _Out_ PKIP_IMAGE *ImageOut,
    _Out_ NCRYPT_KEY_STORAGE_FUNCTION_TABLE *Table)
{
    LPCWSTR ImageName;
    PKIP_IMAGE Image;
    HMODULE Module = NULL;
    SIZE_T NameChars;
    NTSTATUS Status;

    *ImageOut = NULL;

    if (!KipLoaderReady)
        return STATUS_INTERNAL_ERROR;

    if (!ProviderRef->pUM || !ProviderRef->pUM->pszImage)
        return STATUS_INVALID_PARAMETER;
    ImageName = ProviderRef->pUM->pszImage;

    RtlEnterCriticalSection(&KipLoaderLock);

    for (Image = KipImageList; Image; Image = Image->Next)
    {
        if (!_wcsicmp(Image->Name, ImageName))
            break;
    }

    if (Image)
    {
        Status = KipQueryInterface(Image->Module, ProviderRef->pszProvider, Table);
        if (NT_SUCCESS(Status))
        {
            if (Image->RefCount == MAXULONG)
                Status = STATUS_INTEGER_OVERFLOW;
            else
            {
                Image->RefCount++;
                *ImageOut = Image;
            }
        }
        goto Done;
    }

    Status = KipLoadImageFile(ImageName, &Module);
    if (!NT_SUCCESS(Status))
        goto Done;

    Status = KipQueryInterface(Module, ProviderRef->pszProvider, Table);
    if (!NT_SUCCESS(Status))
        goto Done;

    NameChars = wcsnlen(ImageName, KIP_MAX_IMAGE_CHARS);
    if (NameChars == KIP_MAX_IMAGE_CHARS)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Done;
    }

    Image = KipAlloc(FIELD_OFFSET(KIP_IMAGE, Name[NameChars + 1]));
    if (!Image)
    {
        Status = STATUS_NO_MEMORY;
        goto Done;
    }

    RtlCopyMemory(Image->Name, ImageName, (NameChars + 1) * sizeof(WCHAR));
    Image->Module = Module;
    Module = NULL;

    /* One reference for the cache and one for the caller */
    Image->RefCount = 2;
    Image->Next = KipImageList;
    KipImageList = Image;
    *ImageOut = Image;

Done:
    if (Module)
        FreeLibrary(Module);
    RtlLeaveCriticalSection(&KipLoaderLock);
    return Status;
}

static
VOID
KipUnloadProvider(
    _In_opt_ PKIP_IMAGE Image)
{
    PKIP_IMAGE *Link;

    if (!Image || !KipLoaderReady)
        return;

    RtlEnterCriticalSection(&KipLoaderLock);

    if (--Image->RefCount == 0)
    {
        for (Link = &KipImageList; *Link; Link = &(*Link)->Next)
        {
            if (*Link == Image)
            {
                *Link = Image->Next;
                break;
            }
        }

        if (Image->Module)
            FreeLibrary(Image->Module);
        KipFree(Image);
    }

    RtlLeaveCriticalSection(&KipLoaderLock);
}

/* PROVIDERS ****************************************************************/

static
NTSTATUS
KipDestroyProvider(
    _In_ PKIP_OBJECT Object)
{
    PKIP_PROVIDER Provider = CONTAINING_RECORD(Object, KIP_PROVIDER, Header);
    SECURITY_STATUS Status;

    /* Drop every event the client still has registered */
    RtlEnterCriticalSection(&Provider->EventLock);
    while (!IsListEmpty(&Provider->Events))
    {
        PKIP_NOTIFY_EVENT Event = CONTAINING_RECORD(Provider->Events.Flink, KIP_NOTIFY_EVENT, Link);

        if (Provider->Table.NotifyChangeKey)
        {
            Provider->Table.NotifyChangeKey(Provider->Handle,
                                            &Event->ProviderEvent,
                                            NCRYPT_UNREGISTER_NOTIFY_FLAG);
        }
        RemoveEntryList(&Event->Link);
        KipFree(Event);
    }
    RtlLeaveCriticalSection(&Provider->EventLock);

    Status = Provider->Table.FreeProvider(Provider->Handle);
    if (Status < 0)
        Status = KipNormalizeStatus(Status);

    KipUnloadProvider(Provider->Image);
    RtlDeleteCriticalSection(&Provider->EventLock);
    KipFreeSecure(Provider);

    return Status;
}

/**
 * @brief Opens a provider for a client and tags it with the client's process id.
 */
SECURITY_STATUS
KipOpenProvider(
    _In_ PKIP_CONTEXT Context,
    _In_ LPCWSTR ProviderName,
    _In_ DWORD Flags,
    _Out_ ULONGLONG *Id)
{
    PCRYPT_PROVIDER_REFS Refs = NULL;
    PKIP_PROVIDER Provider;
    ULONG RefsSize = 0;
    SECURITY_STATUS Status;

    Status = BCryptResolveProviders(NULL,
                                    NCRYPT_KEY_STORAGE_INTERFACE,
                                    NCRYPT_KEY_STORAGE_ALGORITHM,
                                    ProviderName,
                                    CRYPT_UM,
                                    0,
                                    &RefsSize,
                                    &Refs);
    if (Status < 0)
        return Status;

    Provider = KipAlloc(sizeof(*Provider));
    if (!Provider)
    {
        Status = NTE_NO_MEMORY;
        goto Done;
    }
    RtlZeroMemory(Provider, sizeof(*Provider));

    if (!Refs->cProviders || !Refs->rgpProviders || !Refs->rgpProviders[0])
    {
        Status = STATUS_NOT_FOUND;
        goto Fail;
    }

    Status = KipLoadProvider(Refs->rgpProviders[0], &Provider->Image, &Provider->Table);
    if (Status < 0)
        goto Fail;

    if (!Provider->Table.OpenProvider || !Provider->Table.FreeProvider)
    {
        Status = STATUS_NOT_SUPPORTED;
        goto Fail;
    }

    Status = Provider->Table.OpenProvider(&Provider->Handle, ProviderName, Flags);
    if (Status < 0)
        goto Fail;

    Status = Provider->Table.SetProviderProperty(Provider->Handle,
                                                 KIP_CLIENT_PID_PROPERTY,
                                                 (PBYTE)&Context->ClientPid,
                                                 sizeof(Context->ClientPid),
                                                 0);
    if (Status != ERROR_SUCCESS)
    {
        Provider->Table.FreeProvider(Provider->Handle);
        goto Fail;
    }

    Provider->Header.RefCount = 1;
    Provider->Header.Destroy = KipDestroyProvider;
    RtlInitializeCriticalSection(&Provider->EventLock);
    InitializeListHead(&Provider->Events);
    KipInsertObject(&Context->Providers, &Provider->Header, Id);
    Status = ERROR_SUCCESS;
    goto Done;

Fail:
    KipUnloadProvider(Provider->Image);
    KipFreeSecure(Provider);
Done:
    if (Refs)
        BCryptFreeBuffer(Refs);
    return Status;
}

/* KEYS AND SECRETS *********************************************************/

NTSTATUS
KipDestroyKey(
    _In_ PKIP_OBJECT Object)
{
    PKIP_KEY Key = CONTAINING_RECORD(Object, KIP_KEY, Header);
    NTSTATUS Status;
    NTSTATUS ReleaseStatus;

    Status = Key->Provider->Table.FreeKey(Key->Provider->Handle, Key->Handle);
    if (Status < 0)
        Status = KipNormalizeStatus(Status);

    ReleaseStatus = KipReleaseObject(&Key->Provider->Header);
    if (ReleaseStatus < 0 && Status >= 0)
        Status = ReleaseStatus;

    KipFreeSecure(Key);
    return Status;
}

NTSTATUS
KipDestroySecret(
    _In_ PKIP_OBJECT Object)
{
    PKIP_SECRET Secret = CONTAINING_RECORD(Object, KIP_SECRET, Header);
    NTSTATUS Status;
    NTSTATUS ReleaseStatus;

    Status = Secret->Provider->Table.FreeSecret(Secret->Provider->Handle, Secret->Handle);
    if (Status < 0)
        Status = KipNormalizeStatus(Status);

    ReleaseStatus = KipReleaseObject(&Secret->Provider->Header);
    if (ReleaseStatus < 0 && Status >= 0)
        Status = ReleaseStatus;

    KipFreeSecure(Secret);
    return Status;
}

/* ENUMERATION STATES *******************************************************/

VOID
KipInsertEnumState(
    _In_ PKIP_CONTEXT Context,
    _In_ PKIP_ENUM_STATE EnumState,
    _Out_ ULONGLONG *Id)
{
    RtlEnterCriticalSection(&Context->EnumLock);
    EnumState->Id = ++Context->LastEnumId;
    *Id = EnumState->Id;
    InsertTailList(&Context->EnumStates, &EnumState->Link);
    RtlLeaveCriticalSection(&Context->EnumLock);
}

/**
 * @brief Finds an enumeration state and returns it locked.
 */
_Ret_maybenull_
PKIP_ENUM_STATE
KipLookupEnumState(
    _In_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Id,
    _In_ BOOLEAN Unlink)
{
    PLIST_ENTRY Entry;
    PKIP_ENUM_STATE Found = NULL;

    RtlEnterCriticalSection(&Context->EnumLock);
    for (Entry = Context->EnumStates.Flink; Entry != &Context->EnumStates; Entry = Entry->Flink)
    {
        PKIP_ENUM_STATE EnumState = CONTAINING_RECORD(Entry, KIP_ENUM_STATE, Link);

        if (EnumState->Id == Id)
        {
            RtlEnterCriticalSection(&EnumState->Lock);
            if (Unlink)
                RemoveEntryList(&EnumState->Link);
            Found = EnumState;
            break;
        }
    }
    RtlLeaveCriticalSection(&Context->EnumLock);

    return Found;
}

/**
 * @brief Frees an unlinked, locked enumeration state and its provider state.
 */
VOID
KipDestroyEnumState(
    _In_ PKIP_ENUM_STATE EnumState)
{
    PKIP_PROVIDER Provider = EnumState->Provider;

    Provider->Table.FreeBuffer(EnumState->State);
    KipReleaseObject(&Provider->Header);

    RtlLeaveCriticalSection(&EnumState->Lock);
    RtlDeleteCriticalSection(&EnumState->Lock);
    KipFree(EnumState);
}

/* CONTEXTS *****************************************************************/

/**
 * @brief Creates the per client state behind a context handle.
 */
SECURITY_STATUS
KipCreateContext(
    _In_ RPC_BINDING_HANDLE Binding,
    _Out_ PKIP_CONTEXT *ContextOut)
{
    PKIP_CONTEXT Context;
    NTSTATUS Status;
    ULONG Pid = 0;

    *ContextOut = NULL;

    Context = KipAlloc(sizeof(*Context));
    if (!Context)
        return NTE_NO_MEMORY;
    RtlZeroMemory(Context, sizeof(*Context));

    InitializeListHead(&Context->EnumStates);

    Status = KipInitializeTable(&Context->Providers);
    if (!NT_SUCCESS(Status))
        goto FreeContext;

    Status = KipInitializeTable(&Context->Keys);
    if (!NT_SUCCESS(Status))
        goto FreeProviders;

    Status = KipInitializeTable(&Context->Secrets);
    if (!NT_SUCCESS(Status))
        goto FreeKeys;

    Status = RtlInitializeCriticalSection(&Context->EnumLock);
    if (!NT_SUCCESS(Status))
        goto FreeSecrets;

    if (I_RpcBindingInqLocalClientPID(Binding, &Pid) != RPC_S_OK)
    {
        Status = NTE_NO_MEMORY;
        RtlDeleteCriticalSection(&Context->EnumLock);
        goto FreeSecrets;
    }
    Context->ClientPid = Pid;

    RtlEnterCriticalSection(&KipResourceLock);
    InsertHeadList(&KipContextList, &Context->Link);
    RtlLeaveCriticalSection(&KipResourceLock);

    *ContextOut = Context;
    return ERROR_SUCCESS;

FreeSecrets:
    RtlDeleteCriticalSection(&Context->Secrets.Lock);
FreeKeys:
    RtlDeleteCriticalSection(&Context->Keys.Lock);
FreeProviders:
    RtlDeleteCriticalSection(&Context->Providers.Lock);
FreeContext:
    KipFree(Context);
    return Status;
}

static
VOID
KipDestroyContext(
    _In_ PKIP_CONTEXT Context)
{
    KipRundownTable(&Context->Keys);
    KipRundownTable(&Context->Secrets);

    RtlEnterCriticalSection(&Context->EnumLock);
    while (!IsListEmpty(&Context->EnumStates))
    {
        PKIP_ENUM_STATE EnumState = CONTAINING_RECORD(Context->EnumStates.Flink, KIP_ENUM_STATE, Link);

        RemoveEntryList(&EnumState->Link);
        RtlEnterCriticalSection(&EnumState->Lock);
        KipDestroyEnumState(EnumState);
    }
    RtlLeaveCriticalSection(&Context->EnumLock);

    KipRundownTable(&Context->Providers);

    RtlDeleteCriticalSection(&Context->Keys.Lock);
    RtlDeleteCriticalSection(&Context->Secrets.Lock);
    RtlDeleteCriticalSection(&Context->Providers.Lock);
    RtlDeleteCriticalSection(&Context->EnumLock);
    KipFree(Context);
}

/**
 * @brief Tears down a client context: flushes the provider key cache for the
 * client process, then closes everything the client left open.
 */
SECURITY_STATUS
KipRundownContext(
    _In_opt_ PKIP_CONTEXT Context)
{
    HMODULE Module;

    if (!Context)
        return NTE_INVALID_HANDLE;

    if (GetModuleHandleExW(0, L"NCRYPTPROV", &Module))
    {
        VOID (WINAPI *CacheFlush)(ULONG);

        CacheFlush = (VOID (WINAPI *)(ULONG))GetProcAddress(Module, "SKCacheFlush");
        if (CacheFlush)
            CacheFlush(Context->ClientPid);
        FreeLibrary(Module);
    }

    RtlEnterCriticalSection(&KipResourceLock);
    RemoveEntryList(&Context->Link);
    RtlLeaveCriticalSection(&KipResourceLock);

    KipDestroyContext(Context);
    return ERROR_SUCCESS;
}

/**
 * @brief Destroys every remaining client context when the service stops.
 */
VOID
KipRundownAllContexts(VOID)
{
    RtlEnterCriticalSection(&KipResourceLock);
    while (!IsListEmpty(&KipContextList))
    {
        PKIP_CONTEXT Context = CONTAINING_RECORD(KipContextList.Flink, KIP_CONTEXT, Link);

        RemoveEntryList(&Context->Link);
        KipDestroyContext(Context);
    }
    RtlLeaveCriticalSection(&KipResourceLock);
}
