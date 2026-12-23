/*
 * PROJECT:     ReactOS AppModel Deployment
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Registering, unregistering and listing packages of the current user
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.hpp"
#include <algorithm>

namespace
{
    /* Whether this machine runs code built for Architecture */
    bool
    ArchitectureRuns(
        _In_ UINT32 Architecture)
    {
        SYSTEM_INFO Native;

        GetNativeSystemInfo(&Native);
        if (Architecture == PROCESSOR_ARCHITECTURE_NEUTRAL || Architecture == Native.wProcessorArchitecture)
            return true;
        if (Architecture == PROCESSOR_ARCHITECTURE_INTEL)
            return Native.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64 ||
                   Native.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64;
        if (Architecture == PROCESSOR_ARCHITECTURE_AMD64 || Architecture == PROCESSOR_ARCHITECTURE_IA32_ON_ARM64)
            return Native.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64;
        return false;
    }

    UINT64
    VersionOf(
        _In_ const std::wstring &FullName)
    {
        PACKAGE_ID *Id;
        BYTE Buffer[sizeof(PACKAGE_ID) + 4 * sizeof(WCHAR) * (PACKAGE_FULL_NAME_MAX_LENGTH + 1)];
        UINT32 Length = sizeof(Buffer);

        if (PackageIdFromFullName(FullName.c_str(), PACKAGE_INFORMATION_BASIC, &Length, Buffer) != ERROR_SUCCESS)
            return 0;
        Id = (PACKAGE_ID *)Buffer;
        return Id->version.Version;
    }

    std::wstring
    FormatVersion(
        _In_ UINT64 Version)
    {
        return AxFormat(L"%u.%u.%u.%u", (UINT)(Version >> 48), (UINT)(Version >> 32) & 0xFFFF,
                        (UINT)(Version >> 16) & 0xFFFF, (UINT)Version & 0xFFFF);
    }

    /* Packages of a family registered for User */
    LONG
    RegisteredInFamily(
        _In_ AxStore &Store,
        _In_ ULONG64 User,
        _In_ const std::wstring &FamilyName,
        _Out_ std::vector<AxPackageRow> &Packages)
    {
        std::vector<ULONG64> Ids;
        ULONG64 Family;
        LONG Status;

        Packages.clear();
        Status = Store.Find(L"PackageFamily", L"PackageFamilyName", FamilyName, &Family);
        if (Status == ERROR_SUCCESS && Family)
            Status = Store.Enum(L"Package", L"PackageFamily", AxFormatId(Family), Ids);
        for (ULONG64 Id : Ids)
        {
            AxPackageRow Row;

            if (Status != ERROR_SUCCESS)
                break;
            if (!AxIsRegistered(Store, User, Id))
                continue;
            Status = AxReadPackage(Store, Id, Row);
            if (Status == ERROR_SUCCESS)
                Packages.push_back(std::move(Row));
        }
        return Status;
    }

    /* Whether a package of User still depends on Package */
    bool
    HasDependents(
        _In_ AxStore &Store,
        _In_ ULONG64 User,
        _In_ ULONG64 Package)
    {
        std::wstring Prefix = AxFormatId(User) + L"^";
        std::vector<std::wstring> Keys;

        if (Store.IndexKeys(L"DependencyGraph", L"UserAndDependentPackageAndDependencyType", Keys) != ERROR_SUCCESS)
            return false;
        for (const auto &Key : Keys)
        {
            std::vector<ULONG64> Rows;

            if (Key.compare(0, Prefix.size(), Prefix) ||
                Store.Enum(L"DependencyGraph", L"UserAndDependentPackageAndDependencyType", Key, Rows) != ERROR_SUCCESS)
                continue;
            for (ULONG64 Id : Rows)
            {
                DWORD Supplier;
                AxKey Row;

                if (Store.OpenRow(L"DependencyGraph", Id, Row) == ERROR_SUCCESS &&
                    Row.ReadDword(L"SupplierPackage", &Supplier) == ERROR_SUCCESS && Supplier == Package)
                    return true;
            }
        }
        return false;
    }

    /* Undoes what registration of FullName wrote for the user */
    HRESULT
    Remove(
        _In_ const AxRoots &Roots,
        _In_ AxStore &Store,
        _In_ ULONG64 User,
        _In_ ULONG64 Package,
        _In_ const std::wstring &FullName,
        _In_ bool KeepData)
    {
        WCHAR Family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
        UINT32 Length = RTL_NUMBER_OF(Family);
        std::vector<AxPackageRow> Left;
        std::vector<BYTE> Sid;
        AxPackageRow Row;
        bool PackageRemoved;
        HRESULT Status;
        LONG Error;

        Error = PackageFamilyNameFromFullName(FullName.c_str(), &Length, Family);
        if (Error == ERROR_SUCCESS)
            Error = AxReadPackage(Store, Package, Row);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);

        /* Like Windows, the capabilities and installed files stay as long as the package itself does */
        Status = AxRemoveFromStore(Store, User, Package, PackageRemoved);
        if (SUCCEEDED(Status) && PackageRemoved)
            Status = AxDeleteCapabilities(Roots, FullName);
        if (SUCCEEDED(Status) && PackageRemoved)
            Status = AxDeleteInstalledFiles(Roots, FullName, Row.InstalledLocation);
        if (SUCCEEDED(Status))
            Status = AxDeleteClasses(Roots, FullName);
        if (FAILED(Status) || KeepData)
            return Status;

        /* The AppContainer and the data stay while another version of the family is registered */
        Error = RegisteredInFamily(Store, User, Family, Left);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);
        if (!Left.empty())
            return S_OK;
        Status = AxPackageSid(Family, Sid);
        if (SUCCEEDED(Status))
            Status = AxDeleteContainer(Roots, Family, (PSID)Sid.data());
        if (SUCCEEDED(Status))
            Status = AxDeleteAliases(Roots, Family);
        return Status;
    }
}

HRESULT
AxRegisterPackage(
    _In_ const AxRoots &Roots,
    _In_ PCWSTR Folder,
    _In_opt_ PCWSTR ExternalLocation,
    _In_ DWORD Options,
    _Out_ std::wstring &FullName,
    _Out_ std::wstring &Error)
{
    bool DevelopmentMode = !(Options & (AX_REGISTER_NO_DEVELOPMENT_MODE | AX_REGISTER_INSTALLED));
    std::vector<AxPackageRow> Registered;
    std::vector<AxResolved> Suppliers;
    std::vector<BYTE> PackageSid;
    AxCapabilitySids Capabilities;
    AxManifest Manifest;
    AxStore Store;
    ULONG64 User;
    ULONG64 Existing;
    HRESULT Status;

    FullName.clear();
    Status = AxLoadManifest(Folder, Manifest, Error);
    if (FAILED(Status))
        return Status;
    FullName = Manifest.FullName;

    if (!ArchitectureRuns(Manifest.Architecture))
    {
        Error = AxFormat(L"%ls is built for a processor architecture this machine cannot run.", FullName.c_str());
        return HRESULT_FROM_WIN32(ERROR_INSTALL_WRONG_PROCESSOR_ARCHITECTURE);
    }

    Status = AxPackageSid(Manifest.FamilyName, PackageSid);
    if (SUCCEEDED(Status))
        Status = Store.Open(Roots.Machine());
    if (SUCCEEDED(Status))
        Status = HRESULT_FROM_WIN32(AxFindUser(Store, Roots.UserSid(), true, &User));
    if (SUCCEEDED(Status))
        Status = HRESULT_FROM_WIN32(Store.Find(L"Package", L"PackageFullName", FullName, &Existing));
    if (SUCCEEDED(Status))
        Status = HRESULT_FROM_WIN32(RegisteredInFamily(Store, User, Manifest.FamilyName, Registered));
    if (FAILED(Status))
    {
        Error = AxFormat(L"Cannot read the package store (0x%08lx).", Status);
        return Status;
    }

    /* The same package again must come from the same place; frameworks of one family live side by side */
    for (const auto &Row : Registered)
    {
        if (Row.Id == Existing)
        {
            if (_wcsicmp(Row.InstalledLocation.c_str(), Manifest.Folder.c_str()))
            {
                Error = AxFormat(L"%ls is already registered from %ls; unregister it first.", FullName.c_str(),
                                 Row.InstalledLocation.c_str());
                return HRESULT_FROM_WIN32(ERROR_PACKAGE_ALREADY_EXISTS);
            }
        }
        else if (Manifest.Type == AX_TYPE_MAIN && VersionOf(Row.FullName) > Manifest.Version)
        {
            Error = AxFormat(L"%ls is registered with the higher version %ls.", Row.FullName.c_str(),
                             FormatVersion(VersionOf(Row.FullName)).c_str());
            return HRESULT_FROM_WIN32(ERROR_INSTALL_PACKAGE_DOWNGRADE);
        }
    }

    Status = AxResolveDependencies(Store, User, Manifest, Suppliers, Error);
    if (FAILED(Status))
        return Status;

    /* Resource packages never run, so like on Windows they get no capabilities */
    if (Manifest.Type != AX_TYPE_RESOURCE)
    {
        Status = AxBuildCapabilities(Manifest, (PSID)PackageSid.data(), DevelopmentMode, Capabilities);
        if (FAILED(Status))
        {
            Error = AxFormat(L"Cannot work out the capability SIDs of %ls (0x%08lx).", FullName.c_str(), Status);
            return Status;
        }
    }

    /* A main package replaces the other version of its family the user has */
    for (const auto &Row : Registered)
    {
        if (Row.Id == Existing || Manifest.Type != AX_TYPE_MAIN)
            continue;
        Status = Remove(Roots, Store, User, Row.Id, Row.FullName, true);
        if (FAILED(Status))
        {
            Error = AxFormat(L"Cannot remove %ls, the version being replaced (0x%08lx).", Row.FullName.c_str(), Status);
            return Status;
        }
    }

    Status = AxWriteStore(Store, User, Manifest, Suppliers, Options, ExternalLocation);
    if (FAILED(Status))
        Error = AxFormat(L"Cannot write the package store (0x%08lx).", Status);
    if (SUCCEEDED(Status) && Manifest.Type != AX_TYPE_RESOURCE)
    {
        Status = AxWriteCapabilities(Roots, FullName, (PSID)PackageSid.data(), Capabilities);
        if (FAILED(Status))
            Error = AxFormat(L"Cannot write the capabilities of the package (0x%08lx).", Status);
    }
    if (SUCCEEDED(Status))
    {
        Status = AxWriteClasses(Roots, Manifest, (PSID)PackageSid.data());
        if (FAILED(Status))
            Error = AxFormat(L"Cannot register the activatable classes (0x%08lx).", Status);
    }
    if (SUCCEEDED(Status))
    {
        Status = AxWriteContainer(Roots, Manifest, (PSID)PackageSid.data());
        if (FAILED(Status))
            Error = AxFormat(L"Cannot create the AppContainer of the package (0x%08lx).", Status);
    }
    if (SUCCEEDED(Status) && Manifest.Type == AX_TYPE_MAIN)
    {
        Status = AxWriteAliases(Roots, Manifest);
        if (FAILED(Status))
            Error = AxFormat(L"Cannot create the app execution aliases of the package (0x%08lx).", Status);
    }

    /* A failed first registration leaves nothing behind */
    if (FAILED(Status) && !Existing && Store.Find(L"Package", L"PackageFullName", FullName, &Existing) == ERROR_SUCCESS &&
        Existing)
        Remove(Roots, Store, User, Existing, FullName, false);
    return Status;
}

HRESULT
AxUnregisterPackage(
    _In_ const AxRoots &Roots,
    _In_ PCWSTR FullName,
    _Out_ std::wstring &Error)
{
    AxPackageRow Row;
    AxStore Store;
    ULONG64 Package;
    ULONG64 User;
    HRESULT Status;

    Error.clear();
    if (VerifyPackageFullName(FullName) != ERROR_SUCCESS)
    {
        Error = AxFormat(L"%ls is not a package full name.", FullName);
        return E_INVALIDARG;
    }

    Status = Store.Open(Roots.Machine());
    if (SUCCEEDED(Status))
        Status = HRESULT_FROM_WIN32(AxFindUser(Store, Roots.UserSid(), false, &User));
    if (SUCCEEDED(Status))
        Status = HRESULT_FROM_WIN32(Store.Find(L"Package", L"PackageFullName", FullName, &Package));
    if (FAILED(Status))
    {
        Error = AxFormat(L"Cannot read the package store (0x%08lx).", Status);
        return Status;
    }
    if (!User || !Package || !AxIsRegistered(Store, User, Package))
    {
        Error = AxFormat(L"%ls is not registered for this user.", FullName);
        return HRESULT_FROM_WIN32(ERROR_INSTALL_PACKAGE_NOT_FOUND);
    }

    Status = HRESULT_FROM_WIN32(AxReadPackage(Store, Package, Row));
    if (SUCCEEDED(Status) && Row.Type == AX_TYPE_FRAMEWORK && HasDependents(Store, User, Package))
    {
        Error = AxFormat(L"%ls is still used by another package of this user.", FullName);
        return HRESULT_FROM_WIN32(ERROR_INSTALL_RESOLVE_DEPENDENCY_FAILED);
    }
    if (SUCCEEDED(Status))
        Status = Remove(Roots, Store, User, Package, Row.FullName, false);
    if (FAILED(Status))
        Error = AxFormat(L"Cannot remove %ls (0x%08lx).", FullName, Status);
    return Status;
}

HRESULT
AxListPackages(
    _In_ const AxRoots &Roots,
    _Out_ std::vector<std::wstring> &FullNames)
{
    std::vector<std::wstring> Keys;
    std::wstring Prefix;
    AxStore Store;
    ULONG64 User;
    HRESULT Status;

    FullNames.clear();
    Status = Store.Open(Roots.Machine());
    if (SUCCEEDED(Status))
        Status = HRESULT_FROM_WIN32(AxFindUser(Store, Roots.UserSid(), false, &User));
    if (FAILED(Status) || !User)
        return Status;

    Prefix = AxFormatId(User) + L"^";
    Status = HRESULT_FROM_WIN32(Store.IndexKeys(L"PackageUser", L"UserAndPackage", Keys));
    for (const auto &Key : Keys)
    {
        AxPackageRow Row;
        ULONG64 Package;

        if (FAILED(Status))
            break;
        if (Key.compare(0, Prefix.size(), Prefix) || !AxParseId(Key.substr(Prefix.size()), &Package))
            continue;
        if (AxReadPackage(Store, Package, Row) == ERROR_SUCCESS)
            FullNames.push_back(Row.FullName);
    }
    std::sort(FullNames.begin(), FullNames.end());
    return Status;
}
