/*
 * PROJECT:     ReactOS AppModel Deployment
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Capability SIDs a package's AppContainer token carries, and the CapAuthz store
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.hpp"
#include <wchar.h>
#include <algorithm>

/* Device capability names and the device interface classes each one opens */
#define AX_CAPABILITY_MAPPINGS L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\DeviceAccess\\CapabilityMappings"

/* The capability store kernel.appcore reads, one key per package full name */
#define AX_CAPAUTHZ_PACKAGES L"Software\\Microsoft\\SecurityManager\\CapAuthz\\ApplicationsEx"

/* S-1-15-3-1024-<hash> is the SID of a capability without a fixed RID */
#define AX_CAPABILITY_HASHED_RID 1024

namespace
{
    /* Capabilities with a fixed RID, S-1-15-3-1 to S-1-15-3-12 in this order */
    const PCWSTR FixedRidCapabilities[] = {
        L"internetClient", L"internetClientServer", L"privateNetworkClientServer", L"picturesLibrary",
        L"videosLibrary", L"musicLibrary", L"documentsLibrary", L"enterpriseAuthentication",
        L"sharedUserCertificates", L"removableStorage", L"appointments", L"contacts",
    };

    /* Restricted capabilities that only matter while installing, never part of the token */
    const PCWSTR InstallOnlyCapabilities[] = {
        L"customInstallActions", L"localSystemServices", L"packagedServices", L"unvirtualizedResources",
    };

    /* Capabilities that bring others along, as the capability access manager expands them */
    const struct
    {
        PCWSTR Name;
        PCWSTR Implied[3];
    } ImpliedCapabilities[] = {
        { L"bluetooth", { L"bluetoothAdapter", L"bluetoothSync" } },
        { L"internetClient", { L"cellularData", L"wifiData" } },
        { L"internetClientServer", { L"cellularData", L"wifiData" } },
        { L"privateNetworkClientServer", { L"cellularData", L"wifiData" } },
        { L"proximity", { L"wiFiDirect" } },
        { L"runFullTrust", { L"cellularData", L"internetClient", L"wifiData" } },
        { L"serialcommunication", { L"comPort" } },
        { L"wiFiControl", { L"location" } },
    };

    bool
    SameName(
        _In_ const std::wstring &First,
        _In_ PCWSTR Second)
    {
        return !_wcsicmp(First.c_str(), Second);
    }

    VOID
    AddUnique(
        _Inout_ std::vector<std::wstring> &List,
        _In_ const std::wstring &Item)
    {
        for (const auto &Existing : List)
        {
            if (SameName(Existing, Item.c_str()))
                return;
        }
        List.push_back(Item);
    }

    AxSid
    MakeSid(
        _In_ UCHAR Count,
        _In_reads_(Count) const DWORD *SubAuthorities)
    {
        static SID_IDENTIFIER_AUTHORITY AppPackageAuthority = SECURITY_APP_PACKAGE_AUTHORITY;
        AxSid Sid(GetSidLengthRequired(Count));

        InitializeSid((PSID)Sid.data(), &AppPackageAuthority, Count);
        for (UCHAR Index = 0; Index < Count; Index++)
            *GetSidSubAuthority((PSID)Sid.data(), Index) = SubAuthorities[Index];
        return Sid;
    }

    /* The capability SID of a name, the same one DeriveCapabilitySidsFromName gives */
    HRESULT
    NamedCapabilitySid(
        _In_ const std::wstring &Name,
        _Out_ AxSid &Sid)
    {
        std::wstring Upper = Name;
        DWORD Rids[2 + 8];
        HRESULT Status;

        Sid.clear();
        Rids[0] = SECURITY_CAPABILITY_BASE_RID;
        for (UINT Rid = 0; Rid < RTL_NUMBER_OF(FixedRidCapabilities); Rid++)
        {
            if (!SameName(Name, FixedRidCapabilities[Rid]))
                continue;
            Rids[1] = Rid + 1;
            Sid = MakeSid(2, Rids);
            return S_OK;
        }

        /* Everything else ends in the SHA-256 hash of the upper case name */
        for (WCHAR &Char : Upper)
            Char = towupper(Char);
        Status = AxSha256({ { Upper.data(), (ULONG)(Upper.size() * sizeof(WCHAR)) } }, (PUCHAR)&Rids[2]);
        if (FAILED(Status))
            return Status;
        Rids[1] = AX_CAPABILITY_HASHED_RID;
        Sid = MakeSid(RTL_NUMBER_OF(Rids), Rids);
        return S_OK;
    }

    /* A GUID as 36 characters without braces, the way a manifest names a device class */
    bool
    ParseGuid(
        _In_ const std::wstring &Text,
        _Out_ GUID *Guid)
    {
        BYTE Bytes[16] = {};
        UINT Digits = 0;

        RtlZeroMemory(Guid, sizeof(*Guid));
        if (Text.size() != 36)
            return false;
        for (size_t Index = 0; Index < Text.size(); Index++)
        {
            WCHAR Char = Text[Index];

            if (Index == 8 || Index == 13 || Index == 18 || Index == 23)
            {
                if (Char != L'-')
                    return false;
                continue;
            }
            if (!iswxdigit(Char))
                return false;
            Bytes[Digits / 2] = (BYTE)((Bytes[Digits / 2] << 4) | (iswdigit(Char) ? Char - L'0' : towlower(Char) - L'a' + 10));
            Digits++;
        }

        Guid->Data1 = ((ULONG)Bytes[0] << 24) | ((ULONG)Bytes[1] << 16) | ((ULONG)Bytes[2] << 8) | Bytes[3];
        Guid->Data2 = (USHORT)((Bytes[4] << 8) | Bytes[5]);
        Guid->Data3 = (USHORT)((Bytes[6] << 8) | Bytes[7]);
        RtlCopyMemory(Guid->Data4, Bytes + 8, sizeof(Guid->Data4));
        return true;
    }

    bool
    ParseBracedGuid(
        _In_ const std::wstring &Text,
        _Out_ GUID *Guid)
    {
        if (Text.size() != 38 || Text.front() != L'{' || Text.back() != L'}')
        {
            RtlZeroMemory(Guid, sizeof(*Guid));
            return false;
        }
        return ParseGuid(Text.substr(1, 36), Guid);
    }

    /* S-1-15-3 followed by the GUID as four little endian numbers */
    AxSid
    DeviceCapabilitySid(
        _In_ const GUID &Guid)
    {
        DWORD Rids[1 + 4];

        Rids[0] = SECURITY_CAPABILITY_BASE_RID;
        RtlCopyMemory(&Rids[1], &Guid, sizeof(Guid));
        return MakeSid(RTL_NUMBER_OF(Rids), Rids);
    }

    /* The device classes a capability name opens; a name without a mapping opens none */
    HRESULT
    MappedDeviceClasses(
        _In_ const std::wstring &Name,
        _Inout_ std::vector<GUID> &Classes)
    {
        std::vector<std::wstring> Keys;
        AxKey Mapping;
        LONG Status;

        Status = Mapping.Open(HKEY_LOCAL_MACHINE, std::wstring(AX_CAPABILITY_MAPPINGS) + L"\\" + Name);
        if (Status == ERROR_FILE_NOT_FOUND)
            return S_OK;
        if (Status == ERROR_SUCCESS)
            Status = Mapping.SubKeys(Keys);
        if (Status != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Status);

        for (const auto &Key : Keys)
        {
            GUID Guid;

            if (ParseBracedGuid(Key, &Guid))
                Classes.push_back(Guid);
        }
        return S_OK;
    }

    bool
    IsInstallOnly(
        _In_ const std::wstring &Name)
    {
        for (PCWSTR Skipped : InstallOnlyCapabilities)
        {
            if (SameName(Name, Skipped))
                return true;
        }
        return false;
    }

    /*
     * A SID list as CapAuthz stores it: the count, then the SIDs back to back. Windows sizes the
     * value for every SID twice and leaves the second half zero, so this does too.
     */
    std::vector<BYTE>
    PackSids(
        _In_ const std::vector<AxSid> &Sids)
    {
        std::vector<BYTE> Packed(sizeof(DWORD));
        DWORD Count = (DWORD)Sids.size();
        size_t Used;

        RtlCopyMemory(Packed.data(), &Count, sizeof(Count));
        for (const auto &Sid : Sids)
            Packed.insert(Packed.end(), Sid.begin(), Sid.end());
        Used = Packed.size() - sizeof(DWORD);
        Packed.resize(Packed.size() + Used, 0);
        return Packed;
    }
}

HRESULT
AxNamedCapabilitySid(
    _In_ const std::wstring &Name,
    _Out_ AxSid &Sid)
{
    return NamedCapabilitySid(Name, Sid);
}

/*
 * Names go in class order, then named device capabilities, developmentModeNetwork and what they
 * imply; the package's own capability SID ends the list. Device SIDs are the GUID device
 * capabilities, then the mapped classes of every name.
 */
HRESULT
AxBuildCapabilities(
    _In_ const AxManifest &Manifest,
    _In_ PSID PackageSid,
    _In_ bool DevelopmentMode,
    _Out_ AxCapabilitySids &Sids)
{
    static const DWORD ClassOrder[] = { AX_CAPABILITY_GENERAL, AX_CAPABILITY_RESTRICTED, AX_CAPABILITY_WINDOWS };
    std::vector<std::wstring> Names;
    std::vector<std::wstring> Custom;
    std::vector<GUID> Classes;
    AxSid Sid;
    HRESULT Status = S_OK;

    Sids = AxCapabilitySids();
    for (DWORD Class : ClassOrder)
    {
        for (const auto &Capability : Manifest.Capabilities)
        {
            if (Capability.Kind == Class && !IsInstallOnly(Capability.Name))
                AddUnique(Names, Capability.Name);
        }
    }
    for (const auto &Capability : Manifest.Capabilities)
    {
        GUID Guid;

        if (Capability.Kind == AX_CAPABILITY_CUSTOM)
            AddUnique(Custom, Capability.Name);
        else if (Capability.Kind != AX_CAPABILITY_DEVICE)
            continue;
        else if (ParseGuid(Capability.Name, &Guid))
            Classes.push_back(Guid);
        else
            AddUnique(Names, Capability.Name);
    }
    if (DevelopmentMode)
        AddUnique(Names, L"developmentModeNetwork");

    /* Implied capabilities are expanded too, so the list is walked while it grows */
    for (size_t Index = 0; Index < Names.size(); Index++)
    {
        for (const auto &Rule : ImpliedCapabilities)
        {
            if (!SameName(Names[Index], Rule.Name))
                continue;
            for (PCWSTR Implied : Rule.Implied)
            {
                if (Implied)
                    AddUnique(Names, Implied);
            }
        }
    }

    for (size_t Index = 0; SUCCEEDED(Status) && Index < Names.size(); Index++)
    {
        Status = NamedCapabilitySid(Names[Index], Sid);
        if (SUCCEEDED(Status))
            Sids.Capabilities.push_back(Sid);
    }
    if (SUCCEEDED(Status))
    {
        AxCapabilitySid(PackageSid, Sid);
        Sids.Capabilities.push_back(Sid);
    }

    for (size_t Index = 0; SUCCEEDED(Status) && Index < Names.size(); Index++)
        Status = MappedDeviceClasses(Names[Index], Classes);
    for (size_t Index = 0; SUCCEEDED(Status) && Index < Classes.size(); Index++)
    {
        Sid = DeviceCapabilitySid(Classes[Index]);
        if (std::find(Sids.Devices.begin(), Sids.Devices.end(), Sid) == Sids.Devices.end())
            Sids.Devices.push_back(Sid);
    }

    for (size_t Index = 0; SUCCEEDED(Status) && Index < Custom.size(); Index++)
    {
        Status = NamedCapabilitySid(Custom[Index], Sid);
        if (SUCCEEDED(Status))
            Sids.Custom.push_back(Sid);
    }
    return Status;
}

/* Writes the CapAuthz key of a package with the values in the order Windows writes them */
HRESULT
AxWriteCapabilities(
    _In_ const AxRoots &Roots,
    _In_ const std::wstring &FullName,
    _In_ PSID PackageSid,
    _In_ const AxCapabilitySids &Sids)
{
    std::vector<BYTE> Packed;
    AxKey Package;
    LONG Status;

    Status = Package.Create(Roots.Machine(), std::wstring(AX_CAPAUTHZ_PACKAGES) + L"\\" + FullName);
    if (Status == ERROR_SUCCESS)
        Status = Package.SetDword(L"AppPackageType", 0);
    if (Status == ERROR_SUCCESS)
        Status = Package.SetString(L"PackageSid", AxSidString(PackageSid));
    if (Status == ERROR_SUCCESS)
        Status = Package.SetDword(L"EnterpriseID", 0);
    if (Status == ERROR_SUCCESS)
    {
        Packed = PackSids(Sids.Capabilities);
        Status = Package.SetBinary(L"CapSids", Packed.data(), (DWORD)Packed.size());
    }
    if (Status == ERROR_SUCCESS && !Sids.Devices.empty())
    {
        Packed = PackSids(Sids.Devices);
        Status = Package.SetBinary(L"DeviceCapSids", Packed.data(), (DWORD)Packed.size());
    }
    if (Status == ERROR_SUCCESS && !Sids.Custom.empty())
    {
        Packed = PackSids(Sids.Custom);
        Status = Package.SetBinary(L"CustomCapSids", Packed.data(), (DWORD)Packed.size());
    }
    if (Status == ERROR_SUCCESS)
        Status = Package.SetDword(L"ApplicationFlags", 0);
    return HRESULT_FROM_WIN32(Status);
}

HRESULT
AxDeleteCapabilities(
    _In_ const AxRoots &Roots,
    _In_ const std::wstring &FullName)
{
    LONG Status = RegDeleteKeyW(Roots.Machine(), (std::wstring(AX_CAPAUTHZ_PACKAGES) + L"\\" + FullName).c_str());

    return (Status == ERROR_FILE_NOT_FOUND) ? S_OK : HRESULT_FROM_WIN32(Status);
}
