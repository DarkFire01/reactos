/*
 * PROJECT:     ReactOS AppModel Deployment
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Writing the package store, the StateRepository cache in the registry
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.hpp"
#include <wchar.h>

#define AX_STORE_ROOT L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AppModel\\StateRepository\\Cache"

/*
 * Package\Data\<id>\Flags and Flags2 as Windows writes them for a loose layout registered in
 * developer mode. Bit 0x1 of Flags is development mode; the others are not read by the runtime.
 */
#define AX_FLAGS_LOOSE_LAYOUT   0x00000409
#define AX_FLAGS_DEVELOPMENT    0x00000001
#define AX_FLAGS2_LOOSE_LAYOUT  0x00004000
#define AX_FLAGS2_MACHINE       0x00001000

/*
 * The same columns for a package staged from a package file, as Windows writes them for sideloaded
 * and Store packages. Only a main package, the highest version of its family, gets 0x400 and 0x4000.
 */
#define AX_FLAGS_INSTALLED          0x00000008
#define AX_FLAGS_INSTALLED_MAIN     0x00000408
#define AX_FLAGS2_INSTALLED         0x00000800
#define AX_FLAGS2_INSTALLED_MAIN    0x00004800

/* DependencyGraph\Data\<id>\DependencyType of a framework dependency, and the last type read */
#define AX_DEPENDENCY_FRAMEWORK 1
#define AX_DEPENDENCY_LAST      8

std::wstring
AxFormatId(
    _In_ ULONG64 Id)
{
    return AxFormat(L"%I64x", Id);
}

bool
AxParseId(
    _In_ const std::wstring &Text,
    _Out_ PULONG64 Id)
{
    ULONG64 Value = 0;

    *Id = 0;
    if (Text.empty() || Text.size() > 16)
        return false;
    for (WCHAR Char : Text)
    {
        if (!iswxdigit(Char))
            return false;
        Value = (Value << 4) | (iswdigit(Char) ? Char - L'0' : (towlower(Char) - L'a' + 10));
    }
    *Id = Value;
    return true;
}

std::wstring
AxJoinIds(
    _In_ ULONG64 First,
    _In_ ULONG64 Second)
{
    return AxFormatId(First) + L"^" + AxFormatId(Second);
}

namespace
{
    std::wstring
    IndexPath(
        _In_ PCWSTR Table,
        _In_ PCWSTR Index,
        _In_ const std::wstring &Key)
    {
        return std::wstring(Table) + L"\\Index\\" + Index + L"\\" + Key;
    }

    /* The pieces of a full name: name, version, architecture, resource id, publisher id */
    bool
    SplitFullName(
        _In_ const std::wstring &FullName,
        _Out_ std::vector<std::wstring> &Parts)
    {
        size_t Start = 0;

        Parts.clear();
        for (;;)
        {
            size_t End = FullName.find(L'_', Start);

            Parts.push_back(FullName.substr(Start, End - Start));
            if (End == std::wstring::npos)
                break;
            Start = End + 1;
        }
        return Parts.size() == 5;
    }

    UINT64
    ParseVersion(
        _In_ const std::wstring &Text)
    {
        UINT64 Version = 0;
        UINT Fields = 0;
        PCWSTR Cursor = Text.c_str();

        while (Fields < 4)
        {
            Version = (Version << 16) | (wcstoul(Cursor, (PWSTR *)&Cursor, 10) & 0xFFFF);
            Fields++;
            if (*Cursor != L'.')
                break;
            Cursor++;
        }
        return Version << (16 * (4 - Fields));
    }

    /* Whether a framework built for Supplier can serve a package built for Dependent */
    bool
    ArchitectureFits(
        _In_ const std::wstring &Supplier,
        _In_ UINT32 Dependent)
    {
        static const struct { UINT32 Value; PCWSTR Text; } Names[] = {
            { PROCESSOR_ARCHITECTURE_INTEL, L"x86" },
            { PROCESSOR_ARCHITECTURE_AMD64, L"x64" },
            { PROCESSOR_ARCHITECTURE_ARM, L"arm" },
            { PROCESSOR_ARCHITECTURE_ARM64, L"arm64" },
        };
        SYSTEM_INFO Native;

        if (!_wcsicmp(Supplier.c_str(), L"neutral"))
            return true;
        if (Dependent == PROCESSOR_ARCHITECTURE_NEUTRAL)
        {
            GetNativeSystemInfo(&Native);
            Dependent = Native.wProcessorArchitecture;
        }
        for (const auto &Name : Names)
        {
            if (Name.Value == Dependent)
                return !_wcsicmp(Supplier.c_str(), Name.Text);
        }
        return false;
    }

    LONG
    RemoveRows(
        _In_ AxStore &Store,
        _In_ PCWSTR Table,
        _In_ PCWSTR Index,
        _In_ const std::wstring &Key)
    {
        std::vector<ULONG64> Ids;
        LONG Status = Store.Enum(Table, Index, Key, Ids);

        for (ULONG64 Id : Ids)
        {
            if (Status != ERROR_SUCCESS)
                break;
            Status = Store.DeleteRow(Table, Id);
            if (Status == ERROR_SUCCESS)
                Status = Store.RemoveIndex(Table, Index, Key, Id);
        }
        return Status;
    }
}

HRESULT
AxStore::Open(
    _In_ HKEY Machine)
{
    return HRESULT_FROM_WIN32(m_Cache.Create(Machine, AX_STORE_ROOT));
}

LONG
AxStore::Find(
    _In_ PCWSTR Table,
    _In_ PCWSTR Index,
    _In_ const std::wstring &Key,
    _Out_ PULONG64 Id)
{
    std::vector<ULONG64> Ids;
    LONG Status = Enum(Table, Index, Key, Ids);

    *Id = Ids.empty() ? 0 : Ids[0];
    return Status;
}

LONG
AxStore::Enum(
    _In_ PCWSTR Table,
    _In_ PCWSTR Index,
    _In_ const std::wstring &Key,
    _Out_ std::vector<ULONG64> &Ids)
{
    std::vector<std::wstring> Names;
    AxKey Entries;
    LONG Status;

    Ids.clear();
    Status = Entries.Open(m_Cache.Get(), IndexPath(Table, Index, Key));
    if (Status == ERROR_FILE_NOT_FOUND)
        return ERROR_SUCCESS;
    if (Status == ERROR_SUCCESS)
        Status = Entries.SubKeys(Names);
    for (const auto &Name : Names)
    {
        ULONG64 Id;

        if (AxParseId(Name, &Id))
            Ids.push_back(Id);
    }
    return Status;
}

LONG
AxStore::NewRow(
    _In_ PCWSTR Table,
    _Out_ PULONG64 Id,
    _Out_ AxKey &Row)
{
    std::vector<std::wstring> Names;
    ULONG64 Highest = 0;
    AxKey Data;
    LONG Status;

    /* Like the database behind the cache, a new row takes the id after the highest one in use */
    *Id = 0;
    Status = Data.Create(m_Cache.Get(), std::wstring(Table) + L"\\Data");
    if (Status == ERROR_SUCCESS)
        Status = Data.SubKeys(Names);
    if (Status != ERROR_SUCCESS)
        return Status;
    for (const auto &Name : Names)
    {
        ULONG64 Existing;

        if (AxParseId(Name, &Existing) && Existing > Highest)
            Highest = Existing;
    }

    *Id = Highest + 1;
    return Row.Create(Data.Get(), AxFormatId(*Id));
}

LONG
AxStore::OpenRow(
    _In_ PCWSTR Table,
    _In_ ULONG64 Id,
    _Out_ AxKey &Row,
    _In_ REGSAM Access)
{
    return Row.Open(m_Cache.Get(), std::wstring(Table) + L"\\Data\\" + AxFormatId(Id), Access);
}

LONG
AxStore::DeleteRow(
    _In_ PCWSTR Table,
    _In_ ULONG64 Id)
{
    LONG Status = RegDeleteKeyW(m_Cache.Get(), (std::wstring(Table) + L"\\Data\\" + AxFormatId(Id)).c_str());

    return (Status == ERROR_FILE_NOT_FOUND) ? ERROR_SUCCESS : Status;
}

LONG
AxStore::AddIndex(
    _In_ PCWSTR Table,
    _In_ PCWSTR Index,
    _In_ const std::wstring &Key,
    _In_ ULONG64 Id)
{
    AxKey Entry;

    return Entry.Create(m_Cache.Get(), IndexPath(Table, Index, Key) + L"\\" + AxFormatId(Id));
}

LONG
AxStore::RemoveIndex(
    _In_ PCWSTR Table,
    _In_ PCWSTR Index,
    _In_ const std::wstring &Key,
    _In_ ULONG64 Id)
{
    std::wstring Path = IndexPath(Table, Index, Key);
    std::vector<std::wstring> Left;
    AxKey Entries;
    LONG Status;

    Status = RegDeleteKeyW(m_Cache.Get(), (Path + L"\\" + AxFormatId(Id)).c_str());
    if (Status != ERROR_SUCCESS && Status != ERROR_FILE_NOT_FOUND)
        return Status;

    /* An index key without entries goes too */
    Status = Entries.Open(m_Cache.Get(), Path);
    if (Status == ERROR_FILE_NOT_FOUND)
        return ERROR_SUCCESS;
    if (Status == ERROR_SUCCESS)
        Status = Entries.SubKeys(Left);
    Entries.Close();
    if (Status == ERROR_SUCCESS && Left.empty())
        Status = RegDeleteKeyW(m_Cache.Get(), Path.c_str());
    return Status;
}

LONG
AxStore::IndexKeys(
    _In_ PCWSTR Table,
    _In_ PCWSTR Index,
    _Out_ std::vector<std::wstring> &Keys)
{
    AxKey Entries;
    LONG Status;

    Keys.clear();
    Status = Entries.Open(m_Cache.Get(), std::wstring(Table) + L"\\Index\\" + Index);
    if (Status == ERROR_FILE_NOT_FOUND)
        return ERROR_SUCCESS;
    if (Status == ERROR_SUCCESS)
        Status = Entries.SubKeys(Keys);
    return Status;
}

LONG
AxStore::MarkValid()
{
    DWORD Revision;
    AxKey Metadata;
    LONG Status;

    /* Windows tools ignore the cache until the revision is nonzero */
    Status = Metadata.Create(m_Cache.Get(), L"Metadata");
    if (Status != ERROR_SUCCESS)
        return Status;
    if (Metadata.ReadDword(L"Revision", &Revision) == ERROR_SUCCESS && Revision)
        return ERROR_SUCCESS;
    return Metadata.SetDword(L"Revision", 1);
}

LONG
AxFindUser(
    _In_ AxStore &Store,
    _In_ PSID Sid,
    _In_ bool Create,
    _Out_ PULONG64 User)
{
    std::wstring Text = AxSidString(Sid);
    AxKey Row;
    LONG Status;

    if (Text.empty())
        return ERROR_INVALID_SID;
    Status = Store.Find(L"User", L"UserSid", Text, User);
    if (Status != ERROR_SUCCESS || *User || !Create)
        return Status;

    Status = Store.NewRow(L"User", User, Row);
    if (Status == ERROR_SUCCESS)
        Status = Row.SetString(L"UserSid", Text);
    if (Status == ERROR_SUCCESS)
        Status = Store.AddIndex(L"User", L"UserSid", Text, *User);
    return Status;
}

bool
AxIsRegistered(
    _In_ AxStore &Store,
    _In_ ULONG64 User,
    _In_ ULONG64 Package)
{
    ULONG64 Id;

    return Store.Find(L"PackageUser", L"UserAndPackage", AxJoinIds(User, Package), &Id) == ERROR_SUCCESS && Id;
}

LONG
AxReadPackage(
    _In_ AxStore &Store,
    _In_ ULONG64 Id,
    _Out_ AxPackageRow &Package)
{
    AxKey Row;
    LONG Status;

    Package = AxPackageRow();
    Package.Id = Id;
    Status = Store.OpenRow(L"Package", Id, Row);
    if (Status == ERROR_SUCCESS)
        Status = Row.ReadString(L"PackageFullName", Package.FullName);
    if (Status == ERROR_SUCCESS)
        Status = Row.ReadDword(L"PackageFamily", &Package.Family);
    if (Status == ERROR_SUCCESS)
        Status = Row.ReadDword(L"PackageType", &Package.Type);
    if (Status == ERROR_SUCCESS && Row.ReadDword(L"Flags2", &Package.Flags2) != ERROR_SUCCESS)
        Package.Flags2 = 0;
    if (Status == ERROR_SUCCESS && Row.ReadString(L"InstalledLocation", Package.InstalledLocation) != ERROR_SUCCESS)
        Package.InstalledLocation.clear();
    return Status;
}

HRESULT
AxResolveDependencies(
    _In_ AxStore &Store,
    _In_ ULONG64 User,
    _In_ const AxManifest &Manifest,
    _Out_ std::vector<AxResolved> &Suppliers,
    _Out_ std::wstring &Error)
{
    Suppliers.clear();
    for (const auto &Dependency : Manifest.Dependencies)
    {
        WCHAR Family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
        UINT32 Length = RTL_NUMBER_OF(Family);
        PACKAGE_ID Id = {};
        std::vector<ULONG64> Candidates;
        AxResolved Best;
        UINT64 BestVersion = 0;
        bool BestExact = false;
        ULONG64 FamilyId;
        LONG Status;

        Id.name = (PWSTR)Dependency.Name.c_str();
        Id.publisher = (PWSTR)Dependency.Publisher.c_str();
        Status = PackageFamilyNameFromId(&Id, &Length, Family);
        if (Status == ERROR_SUCCESS)
            Status = Store.Find(L"PackageFamily", L"PackageFamilyName", Family, &FamilyId);
        if (Status == ERROR_SUCCESS && FamilyId)
            Status = Store.Enum(L"Package", L"PackageFamily", AxFormatId(FamilyId), Candidates);
        if (Status != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Status);

        /* The highest version that fits; a framework of the same architecture wins over a neutral one */
        for (ULONG64 Candidate : Candidates)
        {
            std::vector<std::wstring> Parts;
            AxPackageRow Package;
            UINT64 Version;
            bool Exact;

            if (AxReadPackage(Store, Candidate, Package) != ERROR_SUCCESS || Package.Type != AX_TYPE_FRAMEWORK)
                continue;
            if (!(Package.Flags2 & AX_FLAGS2_MACHINE) && !AxIsRegistered(Store, User, Candidate))
                continue;
            if (!SplitFullName(Package.FullName, Parts) || !ArchitectureFits(Parts[2], Manifest.Architecture))
                continue;
            Version = ParseVersion(Parts[1]);
            if (Version < Dependency.MinVersion)
                continue;
            Exact = _wcsicmp(Parts[2].c_str(), L"neutral") != 0;
            if (Best.Package && Version <= BestVersion && !(Version == BestVersion && Exact && !BestExact))
                continue;
            Best.Package = Candidate;
            Best.FullName = Package.FullName;
            BestVersion = Version;
            BestExact = Exact;
        }

        if (!Best.Package)
        {
            Error = AxFormat(L"The framework %ls (publisher %ls) version %u.%u.%u.%u or newer is not registered for this user.",
                             Dependency.Name.c_str(), Dependency.Publisher.c_str(),
                             (UINT)(Dependency.MinVersion >> 48), (UINT)(Dependency.MinVersion >> 32) & 0xFFFF,
                             (UINT)(Dependency.MinVersion >> 16) & 0xFFFF, (UINT)Dependency.MinVersion & 0xFFFF);
            return HRESULT_FROM_WIN32(ERROR_INSTALL_RESOLVE_DEPENDENCY_FAILED);
        }
        Suppliers.push_back(Best);
    }
    return S_OK;
}

HRESULT
AxWriteStore(
    _In_ AxStore &Store,
    _In_ ULONG64 User,
    _In_ const AxManifest &Manifest,
    _In_ const std::vector<AxResolved> &Suppliers,
    _In_ DWORD Options,
    _In_opt_ PCWSTR ExternalLocation)
{
    bool Main = Manifest.Type == AX_TYPE_MAIN;
    std::vector<ULONG64> Applications;
    std::wstring Pair;
    DWORD Flags;
    DWORD Flags2;
    ULONG64 Family;
    ULONG64 Package;
    ULONG64 Id;
    AxKey Row;
    LONG Status;

    if (Options & AX_REGISTER_INSTALLED)
    {
        Flags = Main ? AX_FLAGS_INSTALLED_MAIN : AX_FLAGS_INSTALLED;
        Flags2 = Main ? AX_FLAGS2_INSTALLED_MAIN : AX_FLAGS2_INSTALLED;
    }
    else
    {
        Flags = (Options & AX_REGISTER_NO_DEVELOPMENT_MODE) ? (AX_FLAGS_LOOSE_LAYOUT & ~AX_FLAGS_DEVELOPMENT) : AX_FLAGS_LOOSE_LAYOUT;
        Flags2 = AX_FLAGS2_LOOSE_LAYOUT;
    }

    /* The family, shared by every version */
    Status = Store.Find(L"PackageFamily", L"PackageFamilyName", Manifest.FamilyName, &Family);
    if (Status == ERROR_SUCCESS && !Family)
    {
        Status = Store.NewRow(L"PackageFamily", &Family, Row);
        if (Status == ERROR_SUCCESS)
            Status = Row.SetString(L"PackageFamilyName", Manifest.FamilyName);
        if (Status == ERROR_SUCCESS)
            Status = Row.SetString(L"Publisher", Manifest.Publisher);
        if (Status == ERROR_SUCCESS)
            Status = Store.AddIndex(L"PackageFamily", L"PackageFamilyName", Manifest.FamilyName, Family);
    }
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);

    /* The package itself; registering it again refreshes its columns */
    Status = Store.Find(L"Package", L"PackageFullName", Manifest.FullName, &Package);
    if (Status == ERROR_SUCCESS && !Package)
    {
        Status = Store.NewRow(L"Package", &Package, Row);
        if (Status == ERROR_SUCCESS)
            Status = Store.AddIndex(L"Package", L"PackageFullName", Manifest.FullName, Package);
        if (Status == ERROR_SUCCESS)
            Status = Store.AddIndex(L"Package", L"PackageFamily", AxFormatId(Family), Package);
    }
    else if (Status == ERROR_SUCCESS)
    {
        Status = Store.OpenRow(L"Package", Package, Row, KEY_ALL_ACCESS);
    }
    if (Status == ERROR_SUCCESS)
        Status = Row.SetString(L"PackageFullName", Manifest.FullName);
    if (Status == ERROR_SUCCESS)
        Status = Row.SetDword(L"PackageFamily", (DWORD)Family);
    if (Status == ERROR_SUCCESS)
        Status = Row.SetDword(L"PackageType", Manifest.Type);
    if (Status == ERROR_SUCCESS)
        Status = Row.SetDword(L"Flags", Flags);
    if (Status == ERROR_SUCCESS)
        Status = Row.SetDword(L"Flags2", Flags2);

    /* Without a checked signature an installed package is no better known than a loose layout */
    if (Status == ERROR_SUCCESS)
        Status = Row.SetDword(L"PackageOrigin", PackageOrigin_DeveloperUnsigned);
    if (Status == ERROR_SUCCESS)
        Status = Row.SetString(L"InstalledLocation", Manifest.Folder);
    if (Status == ERROR_SUCCESS)
        Status = Row.SetNone(L"MutableLink");
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);

    /* Applications in manifest order, replacing the ones of an earlier registration */
    Status = RemoveRows(Store, L"Application", L"Package", AxFormatId(Package));
    for (size_t Index = 0; Status == ERROR_SUCCESS && Index < Manifest.Applications.size(); Index++)
    {
        Status = Store.NewRow(L"Application", &Id, Row);
        if (Status == ERROR_SUCCESS)
            Status = Row.SetDword(L"Package", (DWORD)Package);
        if (Status == ERROR_SUCCESS)
            Status = Row.SetDword(L"Index", (DWORD)Index);
        if (Status == ERROR_SUCCESS)
            Status = Row.SetString(L"ApplicationUserModelId", Manifest.FamilyName + L"!" + Manifest.Applications[Index].Id);
        if (Status == ERROR_SUCCESS)
            Status = Store.AddIndex(L"Application", L"Package", AxFormatId(Package), Id);
    }
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);

    /* The registration for this user */
    Pair = AxJoinIds(User, Package);
    if (!AxIsRegistered(Store, User, Package))
    {
        Status = Store.NewRow(L"PackageUser", &Id, Row);
        if (Status == ERROR_SUCCESS)
            Status = Row.SetDword(L"Package", (DWORD)Package);
        if (Status == ERROR_SUCCESS)
            Status = Row.SetDword(L"User", (DWORD)User);
        if (Status == ERROR_SUCCESS)
            Status = Store.AddIndex(L"PackageUser", L"UserAndPackage", Pair, Id);
        if (Status != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Status);
    }

    /* The framework graph, ranked in manifest order */
    for (DWORD Type = AX_DEPENDENCY_FRAMEWORK; Status == ERROR_SUCCESS && Type <= AX_DEPENDENCY_LAST; Type++)
        Status = RemoveRows(Store, L"DependencyGraph", L"UserAndDependentPackageAndDependencyType", AxFormat(L"%ls^%lx", Pair.c_str(), Type));
    for (size_t Index = 0; Status == ERROR_SUCCESS && Index < Suppliers.size(); Index++)
    {
        Status = Store.NewRow(L"DependencyGraph", &Id, Row);
        if (Status == ERROR_SUCCESS)
            Status = Row.SetDword(L"User", (DWORD)User);
        if (Status == ERROR_SUCCESS)
            Status = Row.SetDword(L"DependentPackage", (DWORD)Package);
        if (Status == ERROR_SUCCESS)
            Status = Row.SetDword(L"SupplierPackage", (DWORD)Suppliers[Index].Package);
        if (Status == ERROR_SUCCESS)
            Status = Row.SetDword(L"Index", (DWORD)Index);
        if (Status == ERROR_SUCCESS)
            Status = Row.SetDword(L"DependencyType", AX_DEPENDENCY_FRAMEWORK);
        if (Status == ERROR_SUCCESS)
            Status = Store.AddIndex(L"DependencyGraph", L"UserAndDependentPackageAndDependencyType",
                                    AxFormat(L"%ls^%lx", Pair.c_str(), (DWORD)AX_DEPENDENCY_FRAMEWORK), Id);
    }

    /* The external location of this user, if any */
    if (Status == ERROR_SUCCESS)
        Status = RemoveRows(Store, L"PackageExternalLocation", L"UserAndPackage", Pair);
    if (Status == ERROR_SUCCESS && ExternalLocation && *ExternalLocation)
    {
        Status = Store.NewRow(L"PackageExternalLocation", &Id, Row);
        if (Status == ERROR_SUCCESS)
            Status = Row.SetDword(L"User", (DWORD)User);
        if (Status == ERROR_SUCCESS)
            Status = Row.SetDword(L"Package", (DWORD)Package);
        if (Status == ERROR_SUCCESS)
            Status = Row.SetString(L"Path", ExternalLocation);
        if (Status == ERROR_SUCCESS)
            Status = Store.AddIndex(L"PackageExternalLocation", L"UserAndPackage", Pair, Id);
    }

    if (Status == ERROR_SUCCESS)
        Status = Store.MarkValid();
    return HRESULT_FROM_WIN32(Status);
}

HRESULT
AxRemoveFromStore(
    _In_ AxStore &Store,
    _In_ ULONG64 User,
    _In_ ULONG64 Package,
    _Out_ bool &PackageRemoved)
{
    std::wstring Pair = AxJoinIds(User, Package);
    std::wstring Suffix = L"^" + AxFormatId(Package);
    std::vector<std::wstring> Registrations;
    std::vector<ULONG64> Left;
    AxPackageRow Row;
    ULONG64 Family;
    LONG Status;

    PackageRemoved = false;
    Status = AxReadPackage(Store, Package, Row);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);

    /* What belongs to this user */
    Status = RemoveRows(Store, L"PackageUser", L"UserAndPackage", Pair);
    for (DWORD Type = AX_DEPENDENCY_FRAMEWORK; Status == ERROR_SUCCESS && Type <= AX_DEPENDENCY_LAST; Type++)
        Status = RemoveRows(Store, L"DependencyGraph", L"UserAndDependentPackageAndDependencyType", AxFormat(L"%ls^%lx", Pair.c_str(), Type));
    if (Status == ERROR_SUCCESS)
        Status = RemoveRows(Store, L"PackageExternalLocation", L"UserAndPackage", Pair);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);

    /* The package stays while another user or the machine still has it */
    if (Row.Flags2 & AX_FLAGS2_MACHINE)
        return S_OK;
    Status = Store.IndexKeys(L"PackageUser", L"UserAndPackage", Registrations);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);
    for (const auto &Key : Registrations)
    {
        if (Key.size() > Suffix.size() && !_wcsicmp(Key.c_str() + Key.size() - Suffix.size(), Suffix.c_str()))
            return S_OK;
    }

    Status = RemoveRows(Store, L"Application", L"Package", AxFormatId(Package));
    if (Status == ERROR_SUCCESS)
        Status = Store.RemoveIndex(L"Package", L"PackageFullName", Row.FullName, Package);
    if (Status == ERROR_SUCCESS)
        Status = Store.RemoveIndex(L"Package", L"PackageFamily", AxFormatId(Row.Family), Package);
    if (Status == ERROR_SUCCESS)
        Status = Store.DeleteRow(L"Package", Package);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);
    PackageRemoved = true;

    /* The family goes with its last package */
    Status = Store.Enum(L"Package", L"PackageFamily", AxFormatId(Row.Family), Left);
    if (Status == ERROR_SUCCESS && Left.empty())
    {
        std::wstring FamilyName;
        AxKey FamilyRow;

        Status = Store.OpenRow(L"PackageFamily", Row.Family, FamilyRow);
        if (Status == ERROR_SUCCESS)
            Status = FamilyRow.ReadString(L"PackageFamilyName", FamilyName);
        FamilyRow.Close();
        if (Status == ERROR_SUCCESS && Store.Find(L"PackageFamily", L"PackageFamilyName", FamilyName, &Family) == ERROR_SUCCESS &&
            Family == Row.Family)
            Status = Store.RemoveIndex(L"PackageFamily", L"PackageFamilyName", FamilyName, Family);
        if (Status == ERROR_SUCCESS)
            Status = Store.DeleteRow(L"PackageFamily", Row.Family);
    }
    return HRESULT_FROM_WIN32(Status);
}
