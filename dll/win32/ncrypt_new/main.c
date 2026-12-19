/*
 * PROJECT:     ReactOS CNG Key Storage Router
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Module setup, memory, status mapping and buffer tracking
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "ncryptp.h"

WINE_DEFAULT_DEBUG_CHANNEL(ncrypt);

/** Buffer returned by a provider, freed through that provider later. */
typedef struct _NCP_TRACKED_BUFFER
{
    LIST_ENTRY Link;
    PVOID Owner;
    PVOID Buffer;
    PNCP_BUFFER_RELEASE Release;
} NCP_TRACKED_BUFFER, *PNCP_TRACKED_BUFFER;

static LIST_ENTRY NcpBufferList;
static CRITICAL_SECTION NcpBufferLock;

_Ret_maybenull_
PVOID
NcpAlloc(
    _In_ SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), 0, Size);
}

_Ret_maybenull_
PVOID
NcpAllocZero(
    _In_ SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

VOID
NcpFree(
    _In_opt_ PVOID Buffer)
{
    if (Buffer)
        HeapFree(GetProcessHeap(), 0, Buffer);
}

/**
 * @brief Maps Win32 and NT codes coming back from providers to NTE codes.
 */
SECURITY_STATUS
NcpNormalizeStatus(
    _In_ LONG Status)
{
    ULONG Code = (ULONG)Status;

    if (Code == 0)
        return ERROR_SUCCESS;

    /* Already a security or SSPI facility code */
    if ((Code & 0x1FFF0000) == 0x00090000 || (Code & 0x1FFF0000) == 0x00100000)
        return Status;

    switch (Code)
    {
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:
            return NTE_NOT_FOUND;
        case ERROR_ACCESS_DENIED:
            return NTE_PERM;
        case ERROR_NOT_ENOUGH_MEMORY:
        case ERROR_OUTOFMEMORY:
        case STATUS_NO_MEMORY:
        case STATUS_INSUFFICIENT_RESOURCES:
            return NTE_NO_MEMORY;
        case ERROR_INVALID_PARAMETER:
        case STATUS_INVALID_PARAMETER:
            return NTE_INVALID_PARAMETER;
        case ERROR_DISK_FULL:
            return HRESULT_FROM_WIN32(ERROR_DISK_FULL);
        case ERROR_INSUFFICIENT_BUFFER:
        case STATUS_BUFFER_TOO_SMALL:
            return NTE_BUFFER_TOO_SMALL;
        case ERROR_ALREADY_EXISTS:
            return NTE_EXISTS;
        case ERROR_ARITHMETIC_OVERFLOW:
            return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
        case ERROR_INTERNAL_ERROR:
        case STATUS_INTERNAL_ERROR:
            return NTE_INTERNAL_ERROR;
        case STATUS_INVALID_HANDLE:
            return NTE_INVALID_HANDLE;
        case STATUS_INVALID_IMAGE_FORMAT:
        case STATUS_ENTRYPOINT_NOT_FOUND:
        case STATUS_DLL_INIT_FAILED:
            return NTE_PROVIDER_DLL_FAIL;
        case STATUS_DLL_NOT_FOUND:
            return NTE_PROV_DLL_NOT_FOUND;
        case STATUS_NOT_SUPPORTED:
            return NTE_NOT_SUPPORTED;
        case STATUS_INVALID_SIGNATURE:
            return NTE_BAD_SIGNATURE;
        default:
            return Status;
    }
}

NTSTATUS
NcpTrackBuffer(
    _In_ PVOID Owner,
    _In_ PVOID Buffer,
    _In_ PNCP_BUFFER_RELEASE Release)
{
    PNCP_TRACKED_BUFFER Entry;

    Entry = NcpAlloc(sizeof(*Entry));
    if (!Entry)
        return STATUS_NO_MEMORY;

    Entry->Owner = Owner;
    Entry->Buffer = Buffer;
    Entry->Release = Release;

    EnterCriticalSection(&NcpBufferLock);
    InsertTailList(&NcpBufferList, &Entry->Link);
    LeaveCriticalSection(&NcpBufferLock);
    return STATUS_SUCCESS;
}

/**
 * @brief Hands a tracked buffer back to its provider. Returns FALSE when unknown.
 */
BOOLEAN
NcpReleaseTrackedBuffer(
    _In_ PVOID Buffer)
{
    PLIST_ENTRY Link;
    PNCP_TRACKED_BUFFER Entry;
    PNCP_TRACKED_BUFFER Found = NULL;

    EnterCriticalSection(&NcpBufferLock);
    for (Link = NcpBufferList.Flink; Link != &NcpBufferList; Link = Link->Flink)
    {
        Entry = CONTAINING_RECORD(Link, NCP_TRACKED_BUFFER, Link);
        if (Entry->Buffer == Buffer)
        {
            RemoveEntryList(&Entry->Link);
            Found = Entry;
            break;
        }
    }
    LeaveCriticalSection(&NcpBufferLock);

    if (!Found)
        return FALSE;

    Found->Release(Found->Owner, Found->Buffer);
    NcpFree(Found);
    return TRUE;
}

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE hInstDLL,
    _In_ DWORD fdwReason,
    _In_ LPVOID lpvReserved)
{
    switch (fdwReason)
    {
        case DLL_PROCESS_ATTACH:
            DisableThreadLibraryCalls(hInstDLL);
            InitializeListHead(&NcpBufferList);
            InitializeCriticalSection(&NcpBufferLock);
            if (!NT_SUCCESS(NcpLoaderInitialize()))
                return FALSE;
            NcpSslInitialize();
            break;

        case DLL_PROCESS_DETACH:
            if (lpvReserved)
                break;
            NcpSslUninitialize();
            NcpLoaderUninitialize();
            DeleteCriticalSection(&NcpBufferLock);
            break;
    }

    return TRUE;
}

/**
 * @brief ncrypt hosts no provider itself. The interface getters exist for export parity.
 */
NTSTATUS
WINAPI
GetKeyStorageInterface(
    _In_ LPCWSTR pszProviderName,
    _Outptr_ NCRYPT_KEY_STORAGE_FUNCTION_TABLE **ppFunctionTable,
    _In_ DWORD dwFlags)
{
    UNREFERENCED_PARAMETER(pszProviderName);
    UNREFERENCED_PARAMETER(ppFunctionTable);
    UNREFERENCED_PARAMETER(dwFlags);
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
WINAPI
GetSChannelInterface(
    _In_ LPCWSTR pszProviderName,
    _Out_ NCRYPT_SSL_FUNCTION_TABLE **ppFunctionTable,
    _In_ ULONG dwFlags)
{
    UNREFERENCED_PARAMETER(pszProviderName);
    UNREFERENCED_PARAMETER(ppFunctionTable);
    UNREFERENCED_PARAMETER(dwFlags);
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
WINAPI
GetIsolationServerInterface(
    _In_ LPCWSTR pszProviderName,
    _Out_ PVOID *ppFunctionTable,
    _In_ ULONG dwFlags)
{
    UNREFERENCED_PARAMETER(pszProviderName);
    UNREFERENCED_PARAMETER(ppFunctionTable);
    UNREFERENCED_PARAMETER(dwFlags);
    return STATUS_NOT_SUPPORTED;
}

SECURITY_STATUS
WINAPI
NCryptSetAuditingInterface(
    _In_ PVOID pFunctionTable)
{
    UNREFERENCED_PARAMETER(pFunctionTable);
    return ERROR_SUCCESS;
}
