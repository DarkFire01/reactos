/*
 * PROJECT:     ReactOS Microsoft Software Key Storage Provider
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     DLL entry, exports and the choice between local and isolated keys
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "ncryptprov.h"

WINE_DEFAULT_DEBUG_CHANNEL(ncryptprov);

#define NKP_KEYISO_ENABLED_FLAG     0x00010000

static LONG NkpInLsa = -1;
static LONG NkpKeyIsoDisabled = -1;
static PVOID NkpAuditFunctions;

_Ret_maybenull_
PVOID
NkpAlloc(
    _In_ SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), 0, Size);
}

_Ret_maybenull_
PVOID
NkpAllocZero(
    _In_ SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

VOID
NkpFree(
    _In_opt_ PVOID Buffer)
{
    if (Buffer)
        HeapFree(GetProcessHeap(), 0, Buffer);
}

/* lsass writes its process id to the Lsa key at startup */
BOOLEAN
NkpIsIsolationHost(VOID)
{
    DWORD Pid = 0;
    DWORD Size = sizeof(Pid);
    DWORD Type = 0;
    LONG InLsa;
    HKEY Key;

    InLsa = NkpInLsa;
    if (InLsa != -1)
        return InLsa == 1;

    InLsa = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"System\\CurrentControlSet\\Control\\Lsa", 0, KEY_QUERY_VALUE,
                      &Key) == ERROR_SUCCESS)
    {
        if (RegQueryValueExW(Key, L"LsaPid", NULL, &Type, (PBYTE)&Pid, &Size) == ERROR_SUCCESS &&
            Pid == GetCurrentProcessId())
        {
            InLsa = 1;
        }
        RegCloseKey(Key);
    }

    InterlockedExchange(&NkpInLsa, InLsa);
    return InLsa == 1;
}

/* Isolation is on unless the provider registration clears the enable bit */
static
BOOLEAN
NkpIsKeyIsoDisabled(VOID)
{
    DWORD Flags = NKP_KEYISO_ENABLED_FLAG;
    DWORD Size = sizeof(Flags);
    DWORD Type = REG_DWORD;
    LONG Disabled;
    HKEY Key;

    Disabled = NkpKeyIsoDisabled;
    if (Disabled != -1)
        return Disabled != 0;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"System\\CurrentControlSet\\Control\\Cryptography\\Providers\\"
                      L"Microsoft Software Key Storage Provider\\UM\\00010001",
                      0, KEY_QUERY_VALUE, &Key) == ERROR_SUCCESS)
    {
        if (RegQueryValueExW(Key, L"Flags", NULL, &Type, (PBYTE)&Flags, &Size) == ERROR_SUCCESS &&
            Type != REG_DWORD)
        {
            Flags = NKP_KEYISO_ENABLED_FLAG;
        }
        RegCloseKey(Key);
    }

    InterlockedCompareExchange(&NkpKeyIsoDisabled, (Flags & NKP_KEYISO_ENABLED_FLAG) == 0, -1);
    return NkpKeyIsoDisabled != 0;
}

NTSTATUS
WINAPI
GetKeyStorageInterface(
    _In_ LPCWSTR pszProviderName,
    _Outptr_ NCRYPT_KEY_STORAGE_FUNCTION_TABLE **ppFunctionTable,
    _In_ DWORD dwFlags)
{
    BOOLEAN Local;

    if (!pszProviderName || !ppFunctionTable)
        return STATUS_INVALID_PARAMETER;

    TRACE("%s %p %#lx\n", debugstr_w(pszProviderName), ppFunctionTable, dwFlags);

    /* Flag 1: the isolation service wants the table that owns the keys */
    if (dwFlags & 1)
    {
        *ppFunctionTable = (NCRYPT_KEY_STORAGE_FUNCTION_TABLE *)&NkpLocalTable;
        return STATUS_SUCCESS;
    }

    Local = NkpIsIsolationHost() || NkpIsKeyIsoDisabled();
    if (Local)
        *ppFunctionTable = (NCRYPT_KEY_STORAGE_FUNCTION_TABLE *)NkpGetInProcessTable();
    else
        *ppFunctionTable = (NCRYPT_KEY_STORAGE_FUNCTION_TABLE *)NkpGetIsolationClientTable();

    return STATUS_SUCCESS;
}

NTSTATUS
WINAPI
SetAuditingInterface(
    _In_ PVOID AuditFunctions)
{
    /* Key operation auditing is not generated; the table is only kept */
    NkpAuditFunctions = AuditFunctions;
    return STATUS_SUCCESS;
}

VOID
WINAPI
SKCacheFlush(
    _In_ ULONG ClientProcessId)
{
    /* No per client key cache is kept */
    UNREFERENCED_PARAMETER(ClientProcessId);
}

NTSTATUS
WINAPI
BCryptIsoDoStateChangeWork(
    _In_opt_ PVOID Context,
    _In_ ULONG Flags)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Flags);

    /* No VBS key isolation state to refresh */
    return STATUS_SUCCESS;
}

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE hInstance,
    _In_ DWORD dwReason,
    _In_ LPVOID lpReserved)
{
    switch (dwReason)
    {
        case DLL_PROCESS_ATTACH:
            DisableThreadLibraryCalls(hInstance);
            NkpStoreInitialize();
            break;

        case DLL_PROCESS_DETACH:
            if (!lpReserved)
                NkpStoreUninitialize();
            break;
    }
    return TRUE;
}
