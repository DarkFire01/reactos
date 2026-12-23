/*
 * PROJECT:     ReactOS AppModel Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Capability SIDs of packages, for the AppContainer tokens they run in
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"
#include <wchar.h>

/* The capability store deployment writes, one key per package full name */
#define AC_CAPAUTHZ_PACKAGES        L"Software\\Microsoft\\SecurityManager\\CapAuthz\\ApplicationsEx\\"

/* AppPackageType of a package the capability store marks as full trust */
#define AC_PACKAGE_TYPE_FULL_TRUST  2

namespace
{
    /* The SID lists of a package key, in the order the SIDs are returned */
    const PCWSTR SidValues[] = { L"CapSids", L"DeviceCapSids", L"CustomCapSids" };

    struct CAPABILITY_KEY
    {
        DWORD PackageType;
        PBYTE Lists[RTL_NUMBER_OF(SidValues)];
        DWORD Sizes[RTL_NUMBER_OF(SidValues)];
    };

    VOID
    FreeCapabilityKey(
        _Inout_ CAPABILITY_KEY *Key)
    {
        for (ULONG Index = 0; Index < RTL_NUMBER_OF(Key->Lists); Index++)
            AcFree(Key->Lists[Index]);
        RtlZeroMemory(Key, sizeof(*Key));
    }

    /*
     * The loose check the capability store applies to a name it does not hold: four underscores,
     * the last one followed by exactly a publisher id. Anything else is an invalid argument.
     */
    BOOLEAN
    HasFullNameShape(
        _In_ PCWSTR Name)
    {
        SIZE_T Length = wcslen(Name);
        ULONG Underscores = 0;

        if (Length < PACKAGE_PUBLISHERID_MAX_LENGTH + 4 || Name[Length - PACKAGE_PUBLISHERID_MAX_LENGTH - 1] != L'_')
            return FALSE;
        for (SIZE_T Index = Length - PACKAGE_PUBLISHERID_MAX_LENGTH; Index < Length; Index++)
        {
            WCHAR Char = towlower(Name[Index]);

            if (!((Char >= L'0' && Char <= L'9') || (Char >= L'a' && Char <= L'z')) ||
                Char == L'i' || Char == L'l' || Char == L'o' || Char == L'u')
                return FALSE;
        }
        for (SIZE_T Index = 0; Index < Length - PACKAGE_PUBLISHERID_MAX_LENGTH - 1; Index++)
        {
            if (Name[Index] == L'_')
                Underscores++;
        }
        return Underscores >= 3;
    }

    /* Reads a value that must have Type; another type means a corrupt store */
    LONG
    ReadValue(
        _In_ HKEY Key,
        _In_ PCWSTR Name,
        _In_ DWORD Type,
        _Outptr_result_bytebuffer_(*Size) PBYTE *Data,
        _Out_ PDWORD Size)
    {
        DWORD Found;
        LONG Status;

        *Data = nullptr;
        *Size = 0;
        Status = RegQueryValueExW(Key, Name, nullptr, &Found, nullptr, Size);
        if (Status != ERROR_SUCCESS)
            return Status;
        if (Found != Type)
            return ERROR_CAPAUTHZ_DB_CORRUPTED;

        *Data = (PBYTE)AcAlloc(*Size ? *Size : 1);
        if (!*Data)
            return ERROR_OUTOFMEMORY;
        Status = RegQueryValueExW(Key, Name, nullptr, &Found, *Data, Size);
        if (Status != ERROR_SUCCESS)
        {
            AcFree(*Data);
            *Data = nullptr;
        }
        return Status;
    }

    /* AppPackageType and PackageSid must be there; the lists and ApplicationFlags may be missing */
    LONG
    ReadPackageKey(
        _In_ HKEY Package,
        _Out_ CAPABILITY_KEY *Key)
    {
        PBYTE Data;
        DWORD Size;
        LONG Status;

        Status = ReadValue(Package, L"AppPackageType", REG_DWORD, &Data, &Size);
        if (Status != ERROR_SUCCESS)
            return Status;
        if (Size >= sizeof(Key->PackageType))
            RtlCopyMemory(&Key->PackageType, Data, sizeof(Key->PackageType));
        AcFree(Data);
        if (Size < sizeof(Key->PackageType))
            return ERROR_CAPAUTHZ_DB_CORRUPTED;

        Status = ReadValue(Package, L"PackageSid", REG_SZ, &Data, &Size);
        if (Status != ERROR_SUCCESS)
            return Status;
        AcFree(Data);
        if (Size < sizeof(WCHAR))
            return ERROR_CAPAUTHZ_DB_CORRUPTED;

        for (ULONG Index = 0; Index < RTL_NUMBER_OF(SidValues); Index++)
        {
            Status = ReadValue(Package, SidValues[Index], REG_BINARY, &Key->Lists[Index], &Key->Sizes[Index]);
            if (Status == ERROR_FILE_NOT_FOUND)
                continue;
            if (Status != ERROR_SUCCESS)
                return Status;
            if (!Key->Sizes[Index])
                return ERROR_CAPAUTHZ_DB_CORRUPTED;
        }

        /* Bit 0x1 asks for multi-user capabilities, which ReactOS deployment never sets */
        Status = ReadValue(Package, L"ApplicationFlags", REG_DWORD, &Data, &Size);
        if (Status == ERROR_FILE_NOT_FOUND)
            return ERROR_SUCCESS;
        AcFree(Data);
        if (Status != ERROR_SUCCESS)
            return Status;
        return (Size == sizeof(DWORD)) ? ERROR_SUCCESS : ERROR_CAPAUTHZ_DB_CORRUPTED;
    }

    HRESULT
    ReadCapabilityKey(
        _In_ PCWSTR FullName,
        _Out_ CAPABILITY_KEY *Key)
    {
        SIZE_T Length = RTL_NUMBER_OF(AC_CAPAUTHZ_PACKAGES) + wcslen(FullName);
        HKEY Package;
        PWSTR Path;
        LONG Status;

        RtlZeroMemory(Key, sizeof(*Key));
        Path = (PWSTR)AcAlloc(Length * sizeof(WCHAR));
        if (!Path)
            return E_OUTOFMEMORY;
        _snwprintf(Path, Length, L"%ls%ls", AC_CAPAUTHZ_PACKAGES, FullName);
        Path[Length - 1] = UNICODE_NULL;
        Status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_READ, &Package);
        AcFree(Path);
        if (Status == ERROR_SUCCESS)
        {
            Status = ReadPackageKey(Package, Key);
            RegCloseKey(Package);
        }
        if (Status != ERROR_SUCCESS)
            FreeCapabilityKey(Key);

        /* A package the store does not hold, or one without its required values */
        if (Status == ERROR_FILE_NOT_FOUND)
            return HasFullNameShape(FullName) ? HRESULT_FROM_WIN32(ERROR_CAPAUTHZ_NOT_PROVISIONED) : E_INVALIDARG;
        return HRESULT_FROM_WIN32(Status);
    }

    /* A list is a SID count and the SIDs back to back; anything that does not add up fails */
    HRESULT
    WalkSidList(
        _In_reads_bytes_opt_(Size) const BYTE *List,
        _In_ DWORD Size,
        _Out_writes_opt_(*Count) PSID *Sids,
        _Inout_ PDWORD Count)
    {
        DWORD Listed;
        DWORD Left;

        if (!List)
            return S_OK;
        if (Size < sizeof(Listed))
            return E_FAIL;
        RtlCopyMemory(&Listed, List, sizeof(Listed));
        List += sizeof(Listed);
        Left = Size - sizeof(Listed);

        for (DWORD Index = 0; Index < Listed; Index++)
        {
            ULONG Length;

            if (Left < RtlLengthRequiredSid(0) || !RtlValidSid((PSID)List))
                return E_FAIL;
            Length = RtlLengthSid((PSID)List);
            if (Length > Left)
                return E_FAIL;
            if (Sids)
                Sids[*Count] = (PSID)List;
            (*Count)++;
            List += Length;
            Left -= Length;
        }
        return S_OK;
    }

    SIZE_T
    AlignSid(
        _In_ SIZE_T Offset)
    {
        return (Offset + 7) & ~(SIZE_T)7;
    }

    /* One process heap block: the SID_AND_ATTRIBUTES array, then each SID on an 8 byte boundary */
    HRESULT
    BuildCapabilityArray(
        _In_ const CAPABILITY_KEY *Key,
        _Outptr_result_buffer_maybenull_(*Count) PSID_AND_ATTRIBUTES *Array,
        _Out_ PDWORD Count)
    {
        PSID_AND_ATTRIBUTES Entries;
        DWORD Found = 0;
        SIZE_T Offset;
        PSID *Sids;
        HRESULT Status = S_OK;

        *Array = nullptr;
        *Count = 0;
        for (ULONG Index = 0; SUCCEEDED(Status) && Index < RTL_NUMBER_OF(Key->Lists); Index++)
            Status = WalkSidList(Key->Lists[Index], Key->Sizes[Index], nullptr, &Found);
        if (FAILED(Status) || !Found)
            return Status;

        Sids = (PSID *)AcAlloc(Found * sizeof(*Sids));
        if (!Sids)
            return E_OUTOFMEMORY;
        Found = 0;
        for (ULONG Index = 0; Index < RTL_NUMBER_OF(Key->Lists); Index++)
            WalkSidList(Key->Lists[Index], Key->Sizes[Index], Sids, &Found);

        Offset = AlignSid(Found * sizeof(*Entries));
        for (DWORD Index = 0; Index < Found; Index++)
            Offset = AlignSid(Offset + RtlLengthSid(Sids[Index]));

        Entries = (PSID_AND_ATTRIBUTES)AcAlloc(Offset);
        if (Entries)
        {
            Offset = AlignSid(Found * sizeof(*Entries));
            for (DWORD Index = 0; Index < Found; Index++)
            {
                ULONG Length = RtlLengthSid(Sids[Index]);

                Entries[Index].Sid = (PBYTE)Entries + Offset;
                Entries[Index].Attributes = SE_GROUP_ENABLED;
                RtlCopySid(Length, Entries[Index].Sid, Sids[Index]);
                Offset = AlignSid(Offset + Length);
            }
            *Array = Entries;
            *Count = Found;
        }
        AcFree(Sids);
        return Entries ? S_OK : E_OUTOFMEMORY;
    }
}

/**
 * @brief
 * Returns the capability SIDs an AppContainer token of the package carries, all enabled.
 * fullTrust is TRUE only for a package the capability store marks as full trust (type 2);
 * it stays FALSE for AppContainer packages and for packages with runFullTrust.
 * The array is one block, released with AppXFreeMemory. The outputs are left alone on failure.
 */
extern "C"
HRESULT
WINAPI
AppXGetPackageCapabilities(
    _In_ PCWSTR packageFullName,
    _Out_ BOOL *fullTrust,
    _Outptr_result_buffer_maybenull_(*count) PSID_AND_ATTRIBUTES *capabilities,
    _Out_ DWORD *count)
{
    PSID_AND_ATTRIBUTES Array;
    CAPABILITY_KEY Key;
    DWORD Found;
    HRESULT Status;

    if (!packageFullName || !fullTrust || !capabilities || !count)
        return E_INVALIDARG;

    Status = ReadCapabilityKey(packageFullName, &Key);
    if (FAILED(Status))
        return Status;
    Status = BuildCapabilityArray(&Key, &Array, &Found);
    if (SUCCEEDED(Status))
    {
        *fullTrust = (Key.PackageType == AC_PACKAGE_TYPE_FULL_TRUST);
        *capabilities = Array;
        *count = Found;
    }
    FreeCapabilityKey(&Key);
    return Status;
}

extern "C"
VOID
WINAPI
AppXFreeMemory(
    _In_opt_ PVOID memory)
{
    AcFree(memory);
}
