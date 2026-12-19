/*
 * PROJECT:     ReactOS Microsoft Software Key Storage Provider
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Table handed to the router when keys live in this process
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "ncryptprov.h"

WINE_DEFAULT_DEBUG_CHANNEL(ncryptprov);

static NCRYPT_KEY_STORAGE_FUNCTION_TABLE NkpInProcessTable;
static LONG NkpInProcessReady;

/*
 * The router drops its key wrapper after a successful delete without freeing the
 * provider object, so the in-process path frees it here. The isolation service
 * frees the object itself and uses the raw local table instead.
 */
static
SECURITY_STATUS
WINAPI
NkpDispatchDeleteKey(
    _In_ NCRYPT_PROV_HANDLE hProvider,
    _Inout_ NCRYPT_KEY_HANDLE hKey,
    _In_ DWORD dwFlags)
{
    SECURITY_STATUS Status;

    Status = NkpLocalTable.DeleteKey(hProvider, hKey, dwFlags);
    if (Status == ERROR_SUCCESS)
        NkpLocalTable.FreeKey(hProvider, hKey);
    return Status;
}

const NCRYPT_KEY_STORAGE_FUNCTION_TABLE *
NkpGetInProcessTable(VOID)
{
    NCRYPT_KEY_STORAGE_FUNCTION_TABLE Table;

    if (!NkpInProcessReady)
    {
        Table = NkpLocalTable;
        Table.DeleteKey = NkpDispatchDeleteKey;
        NkpInProcessTable = Table;
        InterlockedExchange(&NkpInProcessReady, 1);
    }
    return &NkpInProcessTable;
}
