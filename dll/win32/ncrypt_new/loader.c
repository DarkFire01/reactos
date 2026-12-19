/*
 * PROJECT:     ReactOS CNG Key Storage Router
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Provider image loading
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "ncryptp.h"

WINE_DEFAULT_DEBUG_CHANNEL(ncrypt);

typedef NTSTATUS (WINAPI *PNCP_GET_INTERFACE)(LPCWSTR, PVOID *, DWORD);

static CRITICAL_SECTION NcpLoaderLock;
static PNCP_IMAGE NcpImageList;
static BOOLEAN NcpLoaderReady;

/* Function slots per interface version, not counting the version field */
static const UCHAR NcpKeyStorageSlots[] = { 0, 26, 27, 29, 31 };
static const UCHAR NcpSslSlots[] = { 0, 23, 26, 30, 37, 41, 42, 46, 48 };

NTSTATUS
NcpLoaderInitialize(VOID)
{
    InitializeCriticalSection(&NcpLoaderLock);
    NcpImageList = NULL;
    NcpLoaderReady = TRUE;
    return STATUS_SUCCESS;
}

VOID
NcpLoaderUninitialize(VOID)
{
    if (!NcpLoaderReady)
        return;

    NcpLoaderReady = FALSE;
    DeleteCriticalSection(&NcpLoaderLock);
}

static
PCSTR
NcpInterfaceGetter(
    _In_ ULONG Interface)
{
    switch (Interface)
    {
        case NCRYPT_KEY_STORAGE_INTERFACE:
            return "GetKeyStorageInterface";
        case NCRYPT_SCHANNEL_INTERFACE:
            return "GetSChannelInterface";
        case NCRYPT_SCHANNEL_SIGNATURE_INTERFACE:
            return "GetSChannelSignatureInterface";
        case NCRYPT_KEY_PROTECTION_INTERFACE:
            return "GetKeyProtectionInterface";
        default:
            return NULL;
    }
}

/**
 * @brief Size in bytes of the part of a provider table that its version promises.
 */
static
SIZE_T
NcpTableSize(
    _In_ ULONG Interface,
    _In_ const BCRYPT_INTERFACE_VERSION *Version,
    _In_ SIZE_T MaxSize)
{
    ULONG Slots = 0;
    USHORT Major = Version->MajorVersion;
    SIZE_T Size;

    if (Interface == NCRYPT_KEY_STORAGE_INTERFACE)
    {
        if (Major >= ARRAYSIZE(NcpKeyStorageSlots))
            Major = ARRAYSIZE(NcpKeyStorageSlots) - 1;
        Slots = NcpKeyStorageSlots[Major];
    }
    else if (Interface == NCRYPT_SCHANNEL_INTERFACE)
    {
        if (Major >= ARRAYSIZE(NcpSslSlots))
            Major = ARRAYSIZE(NcpSslSlots) - 1;
        Slots = NcpSslSlots[Major];
    }

    Size = sizeof(PVOID) * (Slots + 1);
    return min(Size, MaxSize);
}

static
NTSTATUS
NcpLoadImage(
    _In_ PCWSTR ImageName,
    _Out_ HMODULE *Module)
{
    WCHAR Expanded[MAX_PATH];
    WCHAR Full[MAX_PATH];
    PCWSTR Path = ImageName;
    DWORD Length;
    HMODULE Handle;

    Length = ExpandEnvironmentStringsW(ImageName, Expanded, ARRAYSIZE(Expanded));
    if (Length && Length <= ARRAYSIZE(Expanded))
        Path = Expanded;

    /* Bare names come from the system directory only */
    if (!wcschr(Path, L'\\'))
    {
        Length = GetSystemDirectoryW(Full, ARRAYSIZE(Full));
        if (!Length || Length >= ARRAYSIZE(Full))
            return STATUS_DLL_NOT_FOUND;
        if (FAILED(StringCchCatW(Full, ARRAYSIZE(Full), L"\\")) ||
            FAILED(StringCchCatW(Full, ARRAYSIZE(Full), Path)))
        {
            return STATUS_NAME_TOO_LONG;
        }
        Path = Full;
    }

    Handle = LoadLibraryExW(Path, NULL, 0);
    if (!Handle)
    {
        WARN("Cannot load provider image %s (%lu)\n", debugstr_w(Path), GetLastError());
        return STATUS_DLL_NOT_FOUND;
    }

    *Module = Handle;
    return STATUS_SUCCESS;
}

/**
 * @brief Loads the image for a resolved provider and copies its function table.
 */
NTSTATUS
NcpLoadProvider(
    _In_ PCRYPT_PROVIDER_REF Reference,
    _In_ LPCWSTR ProviderName,
    _Out_writes_bytes_(TableSize) PVOID Table,
    _In_ SIZE_T TableSize,
    _Out_ PNCP_IMAGE *Image)
{
    PNCP_IMAGE Current;
    PCSTR GetterName;
    PNCP_GET_INTERFACE Getter;
    PVOID ProviderTable = NULL;
    NTSTATUS Status;
    SIZE_T Copy;
    SIZE_T NameBytes;
    HMODULE Module = NULL;
    BOOLEAN Created = FALSE;

    *Image = NULL;
    ZeroMemory(Table, TableSize);

    if (!NcpLoaderReady)
        return STATUS_INTERNAL_ERROR;
    if (!Reference || !Reference->pUM || !Reference->pUM->pszImage)
        return STATUS_NOT_FOUND;

    GetterName = NcpInterfaceGetter(Reference->dwInterface);
    if (!GetterName)
        return STATUS_NOT_SUPPORTED;

    EnterCriticalSection(&NcpLoaderLock);

    for (Current = NcpImageList; Current; Current = Current->Next)
    {
        if (!_wcsicmp(Current->ImageName, Reference->pUM->pszImage))
            break;
    }

    if (!Current)
    {
        Status = NcpLoadImage(Reference->pUM->pszImage, &Module);
        if (!NT_SUCCESS(Status))
            goto Leave;

        NameBytes = (wcslen(Reference->pUM->pszImage) + 1) * sizeof(WCHAR);
        Current = NcpAllocZero(sizeof(*Current) + NameBytes);
        if (!Current)
        {
            FreeLibrary(Module);
            Status = STATUS_NO_MEMORY;
            goto Leave;
        }

        Current->ImageName = (PWSTR)(Current + 1);
        CopyMemory(Current->ImageName, Reference->pUM->pszImage, NameBytes);
        Current->Module = Module;
        Created = TRUE;
    }

    Getter = (PNCP_GET_INTERFACE)GetProcAddress(Current->Module, GetterName);
    if (!Getter)
    {
        Status = STATUS_ENTRYPOINT_NOT_FOUND;
        goto Failed;
    }

    Status = Getter(ProviderName, &ProviderTable, 0);
    if (!NT_SUCCESS(Status) || !ProviderTable)
    {
        if (NT_SUCCESS(Status))
            Status = STATUS_INTERNAL_ERROR;
        goto Failed;
    }

    Copy = NcpTableSize(Reference->dwInterface, (const BCRYPT_INTERFACE_VERSION *)ProviderTable, TableSize);
    CopyMemory(Table, ProviderTable, Copy);

    Current->References++;
    if (Created)
    {
        Current->Next = NcpImageList;
        NcpImageList = Current;
    }

    *Image = Current;
    Status = STATUS_SUCCESS;
    goto Leave;

Failed:
    if (Created)
    {
        FreeLibrary(Current->Module);
        NcpFree(Current);
    }

Leave:
    LeaveCriticalSection(&NcpLoaderLock);
    return Status;
}

VOID
NcpUnloadProvider(
    _In_opt_ PNCP_IMAGE Image)
{
    PNCP_IMAGE *Link;

    if (!Image || !NcpLoaderReady)
        return;

    EnterCriticalSection(&NcpLoaderLock);

    if (--Image->References == 0)
    {
        for (Link = &NcpImageList; *Link; Link = &(*Link)->Next)
        {
            if (*Link == Image)
            {
                *Link = Image->Next;
                break;
            }
        }

        FreeLibrary(Image->Module);
        NcpFree(Image);
    }

    LeaveCriticalSection(&NcpLoaderLock);
}
