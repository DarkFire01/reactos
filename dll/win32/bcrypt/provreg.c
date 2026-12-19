/*
 * PROJECT:     ReactOS Cryptography Next Generation
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Provider registration lookup and resolution
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <wchar.h>

#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <bcrypt.h>

#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#endif

#define REG_PROVIDERS_PATH  L"SYSTEM\\CurrentControlSet\\Control\\Cryptography\\Providers"
#define REG_CONFIG_PATH     L"SYSTEM\\CurrentControlSet\\Control\\Cryptography\\Configuration\\Local"

/** One resolved provider before it is packed into the caller buffer. */
typedef struct _PROVREG_ENTRY
{
    ULONG Interface;
    WCHAR Function[64];
    WCHAR Provider[128];
    WCHAR Image[MAX_PATH];
    BOOLEAN HasImage;
} PROVREG_ENTRY, *PPROVREG_ENTRY;

typedef struct _PROVREG_LIST
{
    PPROVREG_ENTRY Entries;
    ULONG Count;
    ULONG Capacity;
} PROVREG_LIST, *PPROVREG_LIST;

static
PWSTR
ProvRegReadMultiSz(
    _In_ HKEY Key,
    _In_ PCWSTR ValueName)
{
    DWORD Type;
    DWORD Size = 0;
    PWSTR Data;

    if (RegQueryValueExW(Key, ValueName, NULL, &Type, NULL, &Size) != ERROR_SUCCESS)
        return NULL;
    if (Type != REG_MULTI_SZ && Type != REG_SZ)
        return NULL;

    Data = calloc(1, Size + 2 * sizeof(WCHAR));
    if (!Data)
        return NULL;

    if (RegQueryValueExW(Key, ValueName, NULL, &Type, (PBYTE)Data, &Size) != ERROR_SUCCESS)
    {
        free(Data);
        return NULL;
    }

    return Data;
}

/**
 * @brief Maps an alias such as a legacy CSP name to the registered provider name.
 */
static
BOOLEAN
ProvRegCanonicalName(
    _In_ PCWSTR Name,
    _Out_writes_(cchOut) PWSTR Out,
    _In_ ULONG cchOut)
{
    HKEY Root;
    HKEY Provider;
    WCHAR SubName[128];
    DWORD Index;
    DWORD cchSub;
    PWSTR Aliases;
    PWSTR Alias;
    BOOLEAN Found = FALSE;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, REG_PROVIDERS_PATH, 0, KEY_READ, &Root) != ERROR_SUCCESS)
        return FALSE;

    if (RegOpenKeyExW(Root, Name, 0, KEY_READ, &Provider) == ERROR_SUCCESS)
    {
        RegCloseKey(Provider);
        lstrcpynW(Out, Name, cchOut);
        RegCloseKey(Root);
        return TRUE;
    }

    for (Index = 0; !Found; Index++)
    {
        cchSub = ARRAYSIZE(SubName);
        if (RegEnumKeyExW(Root, Index, SubName, &cchSub, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        if (RegOpenKeyExW(Root, SubName, 0, KEY_READ, &Provider) != ERROR_SUCCESS)
            continue;

        Aliases = ProvRegReadMultiSz(Provider, L"Aliases");
        RegCloseKey(Provider);
        if (!Aliases)
            continue;

        for (Alias = Aliases; *Alias; Alias += wcslen(Alias) + 1)
        {
            if (!_wcsicmp(Alias, Name))
            {
                lstrcpynW(Out, SubName, cchOut);
                Found = TRUE;
                break;
            }
        }
        free(Aliases);
    }

    RegCloseKey(Root);
    return Found;
}

static
BOOLEAN
ProvRegLookupImage(
    _In_ PCWSTR Provider,
    _In_ ULONG Mode,
    _Out_writes_(cchImage) PWSTR Image,
    _In_ ULONG cchImage)
{
    WCHAR Path[MAX_PATH];
    HKEY Key;
    DWORD Type;
    DWORD Size = cchImage * sizeof(WCHAR);
    LONG Error;

    _snwprintf(Path, ARRAYSIZE(Path), L"%s\\%s\\%s",
               REG_PROVIDERS_PATH, Provider, (Mode == CRYPT_KM) ? L"KM" : L"UM");
    Path[ARRAYSIZE(Path) - 1] = UNICODE_NULL;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_READ, &Key) != ERROR_SUCCESS)
        return FALSE;

    Error = RegQueryValueExW(Key, L"Image", NULL, &Type, (PBYTE)Image, &Size);
    RegCloseKey(Key);
    if (Error != ERROR_SUCCESS || (Type != REG_SZ && Type != REG_EXPAND_SZ))
        return FALSE;

    Image[cchImage - 1] = UNICODE_NULL;
    return TRUE;
}

static
NTSTATUS
ProvRegAppend(
    _Inout_ PPROVREG_LIST List,
    _In_ ULONG Interface,
    _In_ PCWSTR Function,
    _In_ PCWSTR Provider,
    _In_ ULONG Mode)
{
    PPROVREG_ENTRY Entry;
    PPROVREG_ENTRY Grown;
    ULONG i;

    for (i = 0; i < List->Count; i++)
    {
        if (List->Entries[i].Interface == Interface &&
            !_wcsicmp(List->Entries[i].Function, Function) &&
            !_wcsicmp(List->Entries[i].Provider, Provider))
        {
            return STATUS_SUCCESS;
        }
    }

    if (List->Count == List->Capacity)
    {
        Grown = realloc(List->Entries, (List->Capacity + 8) * sizeof(*Grown));
        if (!Grown)
            return STATUS_NO_MEMORY;
        List->Entries = Grown;
        List->Capacity += 8;
    }

    Entry = &List->Entries[List->Count];
    ZeroMemory(Entry, sizeof(*Entry));
    Entry->Interface = Interface;
    lstrcpynW(Entry->Function, Function, ARRAYSIZE(Entry->Function));
    lstrcpynW(Entry->Provider, Provider, ARRAYSIZE(Entry->Provider));
    if (Mode != CRYPT_ANY)
        Entry->HasImage = ProvRegLookupImage(Provider, Mode, Entry->Image, ARRAYSIZE(Entry->Image));
    else
        Entry->HasImage = ProvRegLookupImage(Provider, CRYPT_UM, Entry->Image, ARRAYSIZE(Entry->Image));

    List->Count++;
    return STATUS_SUCCESS;
}

/**
 * @brief Collects the providers configured for one function of an interface.
 */
static
NTSTATUS
ProvRegScanFunction(
    _Inout_ PPROVREG_LIST List,
    _In_ HKEY InterfaceKey,
    _In_ ULONG Interface,
    _In_ PCWSTR Function,
    _In_opt_ PCWSTR Provider,
    _In_ ULONG Mode,
    _In_ ULONG Flags)
{
    HKEY FunctionKey;
    PWSTR Providers;
    PWSTR Current;
    NTSTATUS Status = STATUS_SUCCESS;
    WCHAR Image[MAX_PATH];

    if (RegOpenKeyExW(InterfaceKey, Function, 0, KEY_READ, &FunctionKey) != ERROR_SUCCESS)
        return STATUS_SUCCESS;

    Providers = ProvRegReadMultiSz(FunctionKey, L"Providers");
    RegCloseKey(FunctionKey);
    if (!Providers)
        return STATUS_SUCCESS;

    for (Current = Providers; *Current && NT_SUCCESS(Status); Current += wcslen(Current) + 1)
    {
        if (Provider && _wcsicmp(Current, Provider))
            continue;

        /* Skip providers that have no image for the requested mode */
        if (Mode != CRYPT_ANY && !ProvRegLookupImage(Current, Mode, Image, ARRAYSIZE(Image)))
            continue;

        Status = ProvRegAppend(List, Interface, Function, Current, Mode);
        if (!Provider && !(Flags & CRYPT_ALL_PROVIDERS))
            break;
    }

    free(Providers);
    return Status;
}

static
NTSTATUS
ProvRegScanInterface(
    _Inout_ PPROVREG_LIST List,
    _In_ HKEY ContextKey,
    _In_ ULONG Interface,
    _In_opt_ PCWSTR Function,
    _In_opt_ PCWSTR Provider,
    _In_ ULONG Mode,
    _In_ ULONG Flags)
{
    WCHAR Name[16];
    WCHAR SubName[64];
    HKEY InterfaceKey;
    DWORD Index;
    DWORD cchSub;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Before = List->Count;

    _snwprintf(Name, ARRAYSIZE(Name), L"%08X", Interface);
    Name[ARRAYSIZE(Name) - 1] = UNICODE_NULL;
    if (RegOpenKeyExW(ContextKey, Name, 0, KEY_READ, &InterfaceKey) != ERROR_SUCCESS)
        return STATUS_SUCCESS;

    if (Function)
    {
        Status = ProvRegScanFunction(List, InterfaceKey, Interface, Function, Provider, Mode, Flags);
    }
    else
    {
        for (Index = 0; NT_SUCCESS(Status); Index++)
        {
            cchSub = ARRAYSIZE(SubName);
            if (RegEnumKeyExW(InterfaceKey, Index, SubName, &cchSub, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
                break;

            Status = ProvRegScanFunction(List, InterfaceKey, Interface, SubName, Provider, Mode, Flags);

            /* Without CRYPT_ALL_FUNCTIONS the first match is enough */
            if (!(Flags & CRYPT_ALL_FUNCTIONS) && List->Count > Before)
                break;
        }
    }

    RegCloseKey(InterfaceKey);
    return Status;
}

/**
 * @brief Falls back to the provider registration when the configuration has no entry.
 */
static
NTSTATUS
ProvRegScanRegistration(
    _Inout_ PPROVREG_LIST List,
    _In_ ULONG Interface,
    _In_ PCWSTR Function,
    _In_ PCWSTR Provider,
    _In_ ULONG Mode)
{
    WCHAR Path[MAX_PATH];
    WCHAR Image[MAX_PATH];
    HKEY Key;

    _snwprintf(Path, ARRAYSIZE(Path), L"%s\\%s\\%s\\%08X",
               REG_PROVIDERS_PATH, Provider, (Mode == CRYPT_KM) ? L"KM" : L"UM", Interface);
    Path[ARRAYSIZE(Path) - 1] = UNICODE_NULL;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_READ, &Key) != ERROR_SUCCESS)
        return STATUS_SUCCESS;
    RegCloseKey(Key);

    if (!ProvRegLookupImage(Provider, Mode, Image, ARRAYSIZE(Image)))
        return STATUS_SUCCESS;

    return ProvRegAppend(List, Interface, Function ? Function : L"", Provider, Mode);
}

static
SIZE_T
ProvRegStringBytes(
    _In_ PCWSTR String)
{
    return (wcslen(String) + 1) * sizeof(WCHAR);
}

static
PWSTR
ProvRegPackString(
    _Inout_ PBYTE *Cursor,
    _In_ PCWSTR String)
{
    PWSTR Out = (PWSTR)*Cursor;
    SIZE_T Bytes = ProvRegStringBytes(String);

    CopyMemory(Out, String, Bytes);
    *Cursor += Bytes;
    return Out;
}

/**
 * @brief Packs the list into one self-contained CRYPT_PROVIDER_REFS block.
 */
static
NTSTATUS
ProvRegPack(
    _In_ PPROVREG_LIST List,
    _In_ ULONG Mode,
    _Inout_ ULONG *pcbBuffer,
    _Inout_ PCRYPT_PROVIDER_REFS *ppBuffer)
{
    SIZE_T Needed;
    ULONG i;
    PBYTE Block;
    PBYTE Cursor;
    PCRYPT_PROVIDER_REFS Refs;
    PCRYPT_PROVIDER_REF Ref;
    PCRYPT_IMAGE_REF ImageRef;

    Needed = sizeof(*Refs) + List->Count * (sizeof(PCRYPT_PROVIDER_REF) + sizeof(*Ref) + sizeof(*ImageRef));
    for (i = 0; i < List->Count; i++)
    {
        Needed += ProvRegStringBytes(List->Entries[i].Function);
        Needed += ProvRegStringBytes(List->Entries[i].Provider);
        Needed += ProvRegStringBytes(List->Entries[i].Image);
    }
    Needed = (Needed + 7) & ~(SIZE_T)7;

    if (*ppBuffer)
    {
        if (*pcbBuffer < Needed)
        {
            *pcbBuffer = (ULONG)Needed;
            return STATUS_BUFFER_TOO_SMALL;
        }
        Block = (PBYTE)*ppBuffer;
    }
    else
    {
        Block = malloc(Needed);
        if (!Block)
            return STATUS_NO_MEMORY;
    }

    ZeroMemory(Block, Needed);
    Refs = (PCRYPT_PROVIDER_REFS)Block;
    Refs->cProviders = List->Count;
    Refs->rgpProviders = (PCRYPT_PROVIDER_REF *)(Refs + 1);
    Ref = (PCRYPT_PROVIDER_REF)(Refs->rgpProviders + List->Count);
    ImageRef = (PCRYPT_IMAGE_REF)(Ref + List->Count);
    Cursor = (PBYTE)(ImageRef + List->Count);

    for (i = 0; i < List->Count; i++)
    {
        Refs->rgpProviders[i] = &Ref[i];
        Ref[i].dwInterface = List->Entries[i].Interface;
        Ref[i].pszFunction = ProvRegPackString(&Cursor, List->Entries[i].Function);
        Ref[i].pszProvider = ProvRegPackString(&Cursor, List->Entries[i].Provider);
        ImageRef[i].pszImage = ProvRegPackString(&Cursor, List->Entries[i].Image);
        if (List->Entries[i].HasImage)
        {
            if (Mode == CRYPT_KM)
                Ref[i].pKM = &ImageRef[i];
            else
                Ref[i].pUM = &ImageRef[i];
        }
    }

    *pcbBuffer = (ULONG)Needed;
    *ppBuffer = Refs;
    return STATUS_SUCCESS;
}

NTSTATUS
WINAPI
BCryptResolveProviders(
    _In_opt_ LPCWSTR pszContext,
    _In_opt_ ULONG dwInterface,
    _In_opt_ LPCWSTR pszFunction,
    _In_opt_ LPCWSTR pszProvider,
    _In_ ULONG dwMode,
    _In_ ULONG dwFlags,
    _Inout_ ULONG *pcbBuffer,
    _Inout_ PCRYPT_PROVIDER_REFS *ppBuffer)
{
    WCHAR Canonical[128];
    WCHAR Path[MAX_PATH];
    PCWSTR Provider = NULL;
    HKEY ContextKey;
    HKEY Key;
    PROVREG_LIST List = {0};
    NTSTATUS Status = STATUS_SUCCESS;
    WCHAR SubName[16];
    DWORD Index;
    DWORD cchSub;
    ULONG Interface;

    if (!pcbBuffer || !ppBuffer)
        return STATUS_INVALID_PARAMETER;
    if (dwMode < CRYPT_UM || dwMode > CRYPT_ANY)
        return STATUS_INVALID_PARAMETER;
    if (dwFlags & ~(CRYPT_ALL_FUNCTIONS | CRYPT_ALL_PROVIDERS))
        return STATUS_INVALID_PARAMETER;

    if (pszProvider)
    {
        if (!ProvRegCanonicalName(pszProvider, Canonical, ARRAYSIZE(Canonical)))
            return STATUS_NOT_FOUND;
        Provider = Canonical;
    }

    _snwprintf(Path, ARRAYSIZE(Path), L"%s\\%s", REG_CONFIG_PATH, pszContext ? pszContext : CRYPT_DEFAULT_CONTEXT);
    Path[ARRAYSIZE(Path) - 1] = UNICODE_NULL;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_READ, &ContextKey) == ERROR_SUCCESS)
    {
        if (dwInterface)
        {
            Status = ProvRegScanInterface(&List, ContextKey, dwInterface, pszFunction, Provider, dwMode, dwFlags);
        }
        else
        {
            for (Index = 0; NT_SUCCESS(Status); Index++)
            {
                cchSub = ARRAYSIZE(SubName);
                if (RegEnumKeyExW(ContextKey, Index, SubName, &cchSub, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
                    break;
                Interface = wcstoul(SubName, NULL, 16);
                if (!Interface)
                    continue;
                if (RegOpenKeyExW(ContextKey, SubName, 0, KEY_READ, &Key) != ERROR_SUCCESS)
                    continue;
                RegCloseKey(Key);
                Status = ProvRegScanInterface(&List, ContextKey, Interface, pszFunction, Provider, dwMode, dwFlags);
            }
        }
        RegCloseKey(ContextKey);
    }

    if (NT_SUCCESS(Status) && !List.Count && Provider && dwInterface)
        Status = ProvRegScanRegistration(&List, dwInterface, pszFunction, Provider, (dwMode == CRYPT_ANY) ? CRYPT_UM : dwMode);

    if (NT_SUCCESS(Status) && !List.Count)
        Status = STATUS_NOT_FOUND;

    if (NT_SUCCESS(Status))
        Status = ProvRegPack(&List, dwMode, pcbBuffer, ppBuffer);

    free(List.Entries);
    return Status;
}

NTSTATUS
WINAPI
BCryptEnumRegisteredProviders(
    _Inout_ ULONG *pcbBuffer,
    _Inout_ PCRYPT_PROVIDERS *ppBuffer)
{
    HKEY Root;
    WCHAR Name[128];
    DWORD cchName;
    DWORD Index;
    ULONG Count = 0;
    SIZE_T Needed;
    SIZE_T Strings = 0;
    PCRYPT_PROVIDERS Out;
    PBYTE Cursor;

    if (!pcbBuffer || !ppBuffer)
        return STATUS_INVALID_PARAMETER;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, REG_PROVIDERS_PATH, 0, KEY_READ, &Root) != ERROR_SUCCESS)
        return STATUS_NOT_FOUND;

    for (Index = 0; ; Index++)
    {
        cchName = ARRAYSIZE(Name);
        if (RegEnumKeyExW(Root, Index, Name, &cchName, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        Count++;
        Strings += (cchName + 1) * sizeof(WCHAR);
    }

    Needed = sizeof(*Out) + Count * sizeof(PWSTR) + Strings;
    if (*ppBuffer)
    {
        if (*pcbBuffer < Needed)
        {
            RegCloseKey(Root);
            *pcbBuffer = (ULONG)Needed;
            return STATUS_BUFFER_TOO_SMALL;
        }
        Out = *ppBuffer;
    }
    else
    {
        Out = malloc(Needed);
        if (!Out)
        {
            RegCloseKey(Root);
            return STATUS_NO_MEMORY;
        }
    }

    Out->cProviders = 0;
    Out->rgpszProviders = (PWSTR *)(Out + 1);
    Cursor = (PBYTE)(Out->rgpszProviders + Count);
    for (Index = 0; Index < Count; Index++)
    {
        cchName = ARRAYSIZE(Name);
        if (RegEnumKeyExW(Root, Index, Name, &cchName, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        Out->rgpszProviders[Out->cProviders++] = ProvRegPackString(&Cursor, Name);
    }

    RegCloseKey(Root);
    *pcbBuffer = (ULONG)Needed;
    *ppBuffer = Out;
    return STATUS_SUCCESS;
}
