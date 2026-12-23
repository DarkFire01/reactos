/*
 * PROJECT:     ReactOS Windows Runtime Types
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Locating Windows Runtime types and namespaces in .winmd files
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wintypes.hpp"

#include <appmodel.h>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <vector>

namespace
{
    /* TypeDef flag bits from ECMA-335 II.23.1.15 */
    constexpr DWORD WtVisibilityMask = 0x00000007;
    constexpr DWORD WtVisibilityPublic = 0x00000001;
    constexpr DWORD WtWindowsRuntimeType = 0x00004000;

    constexpr mdTypeDef WtNilTypeDef = 0x02000000;
    constexpr size_t WtMaxTypeName = 512;

    constexpr CLSID WtDispenserClsid = { 0xe5cb7a31, 0x7512, 0x11d2, { 0x89, 0xce, 0x00, 0x80, 0xc7, 0x92, 0xe5, 0xd8 } };

    enum WtLookup : ULONG
    {
        WtLookupType = 1,
        WtLookupNamespace = 2,
    };

    typedef LONG (WINAPI *PFN_GET_CURRENT_PACKAGE_INFO)(UINT32, UINT32 *, BYTE *, UINT32 *);
    typedef LONG (WINAPI *PFN_GET_PACKAGE_PATH_BY_FULL_NAME2)(PCWSTR, PackagePathType, UINT32 *, PWSTR);

    bool
    IsFile(
        _In_ const std::wstring &Path)
    {
        const DWORD Attributes = GetFileAttributesW(Path.c_str());
        return Attributes != INVALID_FILE_ATTRIBUTES && !(Attributes & FILE_ATTRIBUTE_DIRECTORY);
    }

    std::wstring
    WithSlash(
        _In_ std::wstring_view Directory)
    {
        std::wstring Result(Directory);
        if (Result.empty() || Result.back() != L'\\')
            Result += L'\\';
        return Result;
    }

    bool
    IsWindowsName(
        _In_ std::wstring_view Name)
    {
        return Name.starts_with(L"Windows.") || Name == L"Windows";
    }

    HRESULT
    CreateDispenser(
        _Outptr_ IMetaDataDispenserEx **Dispenser)
    {
        static std::atomic<PFN_METADATA_GET_DISPENSER> Entry;
        static std::atomic<bool> Loaded;

        *Dispenser = nullptr;
        if (!Loaded.load(std::memory_order_acquire))
        {
            /* Losing this race only loads the module twice */
            HMODULE Module = LoadLibraryW(L"rometadata.dll");
            if (Module)
                Entry.store(reinterpret_cast<PFN_METADATA_GET_DISPENSER>(GetProcAddress(Module, "MetaDataGetDispenser")));
            Loaded.store(true, std::memory_order_release);
        }

        PFN_METADATA_GET_DISPENSER Create = Entry.load();
        if (!Create)
            return HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);

        HRESULT hr = Create(WtDispenserClsid, __uuidof(IMetaDataDispenserEx), reinterpret_cast<void **>(Dispenser));
        if (SUCCEEDED(hr) && !*Dispenser)
            hr = HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);
        return hr;
    }

    /* Opened scopes are reused, most recently used first */
    class ScopeCache
    {
    public:
        HRESULT
        Open(
            _In_ IMetaDataDispenserEx *Dispenser,
            _In_ const std::wstring &Path,
            _Outptr_ IMetaDataImport2 **Import)
        {
            std::lock_guard Guard(m_Lock);

            for (size_t Index = 0; Index < m_Entries.size(); Index++)
            {
                if (m_Entries[Index].Path != Path)
                    continue;

                std::rotate(m_Entries.begin(), m_Entries.begin() + Index, m_Entries.begin() + Index + 1);
                return m_Entries.front().Import.CopyTo(Import);
            }

            rt::ComPtr<IMetaDataImport2> Scope;
            HRESULT hr = Dispenser->OpenScope(Path.c_str(), ofReadOnly, __uuidof(IMetaDataImport2),
                                              reinterpret_cast<IUnknown **>(Scope.Put()));
            if (FAILED(hr))
                return hr;

            if (m_Entries.size() == Capacity)
                m_Entries.pop_back();
            m_Entries.insert(m_Entries.begin(), Entry{ Path, Scope });
            *Import = Scope.Detach();
            return S_OK;
        }

    private:
        static constexpr size_t Capacity = 8;

        struct Entry
        {
            std::wstring Path;
            rt::ComPtr<IMetaDataImport2> Import;
        };

        std::mutex m_Lock;
        std::vector<Entry> m_Entries;
    };

    ScopeCache Scopes;

    /* Looks for the type itself, then for any Windows Runtime type below it as a namespace */
    HRESULT
    FindTypeInFile(
        _In_ IMetaDataDispenserEx *Dispenser,
        _In_ PCWSTR Name,
        _In_ const std::wstring &Path,
        _In_ ULONG Lookup,
        _Outptr_opt_ IMetaDataImport2 **Import,
        _Out_opt_ mdTypeDef *TypeDef)
    {
        rt::ComPtr<IMetaDataImport2> Scope;
        HRESULT hr = Scopes.Open(Dispenser, Path, Scope.Put());
        if (FAILED(hr))
            return hr;

        if (Lookup & WtLookupType)
        {
            mdTypeDef Found = WtNilTypeDef;
            hr = Scope->FindTypeDefByName(Name, 0, &Found);
            if (SUCCEEDED(hr))
            {
                DWORD Flags = 0;
                hr = Scope->GetTypeDefProps(Found, nullptr, 0, nullptr, &Flags, nullptr);
                if (FAILED(hr))
                    return RO_E_INVALID_METADATA_FILE;

                if (Flags & WtWindowsRuntimeType)
                {
                    if (TypeDef)
                        *TypeDef = Found;
                    if (Import)
                        *Import = Scope.Detach();
                    return S_OK;
                }

                /* A public type that is not a Windows Runtime type does not belong in a .winmd */
                if ((Flags & WtVisibilityMask) == WtVisibilityPublic)
                    return RO_E_INVALID_METADATA_FILE;
            }
            else if (hr != CLDB_E_RECORD_NOTFOUND)
            {
                return hr;
            }
        }

        if (!(Lookup & WtLookupNamespace))
            return RO_E_METADATA_NAME_NOT_FOUND;

        const std::wstring_view Prefix(Name);
        HCORENUM Enum = nullptr;
        mdTypeDef Tokens[32];
        ULONG Count = 0;
        WCHAR TypeName[WtMaxTypeName];

        hr = RO_E_METADATA_NAME_NOT_FOUND;
        while (hr == RO_E_METADATA_NAME_NOT_FOUND)
        {
            HRESULT Status = Scope->EnumTypeDefs(&Enum, Tokens, _countof(Tokens), &Count);
            if (Status != S_OK)
            {
                if (FAILED(Status))
                    hr = Status;
                break;
            }

            for (ULONG Index = 0; Index < Count; Index++)
            {
                DWORD Flags = 0;
                Status = Scope->GetTypeDefProps(Tokens[Index], TypeName, _countof(TypeName), nullptr, &Flags, nullptr);
                if (FAILED(Status))
                {
                    hr = Status;
                    break;
                }

                const std::wstring_view Candidate(TypeName);
                if ((Flags & WtWindowsRuntimeType) && Candidate.size() > Prefix.size() &&
                    Candidate.starts_with(Prefix) && Candidate[Prefix.size()] == L'.')
                {
                    hr = RO_E_METADATA_NAME_IS_NAMESPACE;
                    break;
                }
            }
        }

        if (Enum)
            Scope->CloseEnum(Enum);
        return hr;
    }

    /* Directory ends in a backslash */
    HRESULT
    FindTypeInDirectory(
        _In_ IMetaDataDispenserEx *Dispenser,
        _In_ PCWSTR Name,
        _In_ const std::wstring &Directory,
        _Out_opt_ HSTRING *FilePath,
        _Outptr_opt_ IMetaDataImport2 **Import,
        _Out_opt_ mdTypeDef *TypeDef)
    {
        /* The best file is named after the type or its closest enclosing namespace */
        std::wstring Candidate(Name);
        for (;;)
        {
            const std::wstring Path = Directory + Candidate + L".winmd";
            if (IsFile(Path))
            {
                HRESULT hr = FindTypeInFile(Dispenser, Name, Path, WtLookupType | WtLookupNamespace, Import, TypeDef);
                if (SUCCEEDED(hr) && FilePath)
                    hr = rt::MakeString(Path, FilePath);
                if (hr != RO_E_METADATA_NAME_NOT_FOUND)
                    return hr;
                break;
            }

            const size_t Dot = Candidate.rfind(L'.');
            if (Dot == std::wstring::npos)
                break;
            Candidate.resize(Dot);
        }

        /* Files named below the name can only prove it is a namespace */
        WIN32_FIND_DATAW Data;
        HANDLE Find = FindFirstFileW((Directory + Name + L"*.winmd").c_str(), &Data);
        if (Find == INVALID_HANDLE_VALUE)
            return RO_E_METADATA_NAME_NOT_FOUND;

        HRESULT hr = RO_E_METADATA_NAME_NOT_FOUND;
        do
        {
            if (Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                continue;

            hr = FindTypeInFile(Dispenser, Name, Directory + Data.cFileName, WtLookupNamespace, nullptr, nullptr);
            if (hr == RO_E_METADATA_NAME_IS_NAMESPACE)
                break;
        } while (FindNextFileW(Find, &Data));

        FindClose(Find);
        return hr;
    }

    std::wstring
    GetWindowsMetaDataDirectory()
    {
        WCHAR System[MAX_PATH];
        const UINT Length = GetSystemDirectoryW(System, _countof(System));
        if (!Length || Length >= _countof(System))
            return {};
        return std::wstring(System, Length) + L"\\WinMetadata\\";
    }

    std::wstring
    GetExeDirectory()
    {
        std::wstring Path(MAX_PATH, L'\0');
        for (;;)
        {
            const DWORD Length = GetModuleFileNameW(nullptr, Path.data(), static_cast<DWORD>(Path.size()));
            if (!Length)
                return {};
            if (Length < Path.size())
            {
                Path.resize(Length);
                break;
            }
            Path.resize(Path.size() * 2);
        }

        Path.resize(Path.rfind(L'\\') + 1);
        return Path;
    }

    FARPROC
    FindAppModelExport(
        _In_ PCSTR Name)
    {
        for (PCWSTR ModuleName : { L"kernel32.dll", L"kernelbase.dll" })
        {
            HMODULE Module = GetModuleHandleW(ModuleName);
            if (!Module)
                continue;
            if (FARPROC Export = GetProcAddress(Module, Name))
                return Export;
        }
        return nullptr;
    }

    /* Returns S_FALSE for a process without package identity */
    HRESULT
    GetPackageDirectories(
        _Out_ std::vector<std::wstring> &Directories)
    {
        static const auto GetInfo =
            reinterpret_cast<PFN_GET_CURRENT_PACKAGE_INFO>(FindAppModelExport("GetCurrentPackageInfo"));
        static const auto GetPath =
            reinterpret_cast<PFN_GET_PACKAGE_PATH_BY_FULL_NAME2>(FindAppModelExport("GetPackagePathByFullName2"));

        Directories.clear();
        if (!GetInfo)
            return S_FALSE;

        constexpr UINT32 Filter = PACKAGE_FILTER_HEAD | PACKAGE_FILTER_DIRECT | PACKAGE_FILTER_IS_IN_RELATED_SET |
                                  PACKAGE_FILTER_STATIC | PACKAGE_FILTER_DYNAMIC | PACKAGE_FILTER_HOSTRUNTIME;
        UINT32 Size = 0;
        UINT32 Count = 0;
        LONG Error = GetInfo(Filter, &Size, nullptr, &Count);

        std::vector<BYTE> Buffer;
        if (Error == ERROR_INSUFFICIENT_BUFFER && Count)
        {
            Buffer.resize(Size);
            Error = GetInfo(Filter, &Size, Buffer.data(), &Count);
        }
        if (Error == APPMODEL_ERROR_NO_PACKAGE)
            return S_FALSE;
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);
        if (Buffer.empty())
            Count = 0;

        const PACKAGE_INFO *Packages = reinterpret_cast<const PACKAGE_INFO *>(Buffer.data());
        for (UINT32 Index = 0; Index < Count; Index++)
        {
            Directories.emplace_back(Packages[Index].path ? Packages[Index].path : L"");
            if (!GetPath)
                continue;

            /* Packages with a separate mutable location are searched there too */
            UINT32 Length = 0;
            if (GetPath(Packages[Index].packageFullName, PackagePathType_Effective, &Length, nullptr) !=
                ERROR_INSUFFICIENT_BUFFER)
            {
                continue;
            }

            std::wstring Effective(Length, L'\0');
            if (GetPath(Packages[Index].packageFullName, PackagePathType_Effective, &Length, Effective.data()) ==
                ERROR_SUCCESS)
            {
                Effective.resize(wcslen(Effective.c_str()));
                Directories.push_back(std::move(Effective));
            }
        }
        return S_OK;
    }

    HRESULT
    ResolvePackagedType(
        _In_ IMetaDataDispenserEx *Dispenser,
        _In_ PCWSTR Name,
        _Out_opt_ HSTRING *FilePath,
        _Outptr_opt_ IMetaDataImport2 **Import,
        _Out_opt_ mdTypeDef *TypeDef)
    {
        std::vector<std::wstring> Directories;
        HRESULT hr = GetPackageDirectories(Directories);
        if (FAILED(hr))
            return hr;

        if (hr == S_FALSE)
        {
            /* Unpackaged processes keep their metadata next to the executable */
            const std::wstring Directory = GetExeDirectory();
            if (Directory.empty())
                return HRESULT_FROM_WIN32(GetLastError());

            hr = FindTypeInDirectory(Dispenser, Name, Directory, FilePath, Import, TypeDef);
            return hr == RO_E_METADATA_NAME_NOT_FOUND ? HRESULT_FROM_WIN32(APPMODEL_ERROR_NO_PACKAGE) : hr;
        }

        hr = RO_E_METADATA_NAME_NOT_FOUND;
        for (const std::wstring &Directory : Directories)
        {
            hr = FindTypeInDirectory(Dispenser, Name, WithSlash(Directory), FilePath, Import, TypeDef);
            if (SUCCEEDED(hr) || hr == RO_E_METADATA_NAME_IS_NAMESPACE)
                break;
        }
        return hr;
    }

    /* Rejects names with an empty first or last dotted segment */
    HRESULT
    ValidateTypeName(
        _In_ HSTRING Name)
    {
        if (WindowsIsStringEmpty(Name) || rt::HasEmbeddedNull(Name))
            return E_INVALIDARG;

        const std::wstring_view Text = rt::View(Name);
        const size_t Dot = Text.rfind(L'.');
        if (Dot == std::wstring_view::npos)
            return S_OK;
        if (Dot == 0 || Dot + 1 == Text.size() || Text.size() > WtMaxTypeName)
            return RO_E_METADATA_INVALID_TYPE_FORMAT;
        return S_OK;
    }

    /* Directories searched for a namespace, as RoResolveNamespace takes them */
    HRESULT
    GetNamespaceDirectories(
        _In_ std::wstring_view Name,
        _In_opt_ HSTRING WindowsDirectory,
        _In_ DWORD PackageDirectoryCount,
        _In_reads_opt_(PackageDirectoryCount) const HSTRING *PackageDirectories,
        _Out_ std::vector<std::wstring> &Directories)
    {
        Directories.clear();
        if (IsWindowsName(Name))
        {
            if (WindowsDirectory)
                Directories.emplace_back(rt::View(WindowsDirectory));
            else
                Directories.push_back(GetWindowsMetaDataDirectory());
            return S_OK;
        }

        if (PackageDirectoryCount)
        {
            for (DWORD Index = 0; Index < PackageDirectoryCount; Index++)
                Directories.emplace_back(rt::View(PackageDirectories[Index]));
            return S_OK;
        }

        HRESULT hr = GetPackageDirectories(Directories);
        if (FAILED(hr))
            return hr;
        if (Directories.empty())
            Directories.push_back(GetExeDirectory());
        return S_OK;
    }

    /* First public Windows Runtime type in a file, as the exact case source for a namespace segment */
    HRESULT
    GetSegmentFromFile(
        _In_ const std::wstring &Directory,
        _In_ std::wstring_view FileName,
        _In_ std::wstring_view Parent,
        _In_ std::wstring_view Expected,
        _Out_ std::wstring &Segment)
    {
        rt::ComPtr<IMetaDataDispenserEx> Dispenser;
        HRESULT hr = CreateDispenser(Dispenser.Put());
        if (FAILED(hr))
            return hr;

        rt::ComPtr<IMetaDataImport2> Scope;
        hr = Scopes.Open(Dispenser.Get(), Directory + std::wstring(FileName), Scope.Put());
        if (FAILED(hr))
            return hr;

        HCORENUM Enum = nullptr;
        mdTypeDef Tokens[64];
        ULONG Count = 0;
        WCHAR TypeName[WtMaxTypeName];
        bool Found = false;

        while (!Found)
        {
            hr = Scope->EnumTypeDefs(&Enum, Tokens, _countof(Tokens), &Count);
            if (hr != S_OK)
                break;

            for (ULONG Index = 0; Index < Count && !Found; Index++)
            {
                DWORD Flags = 0;
                hr = Scope->GetTypeDefProps(Tokens[Index], nullptr, 0, nullptr, &Flags, nullptr);
                if (FAILED(hr))
                    break;
                if ((Flags & WtVisibilityMask) != WtVisibilityPublic || !(Flags & WtWindowsRuntimeType))
                    continue;

                hr = Scope->GetTypeDefProps(Tokens[Index], TypeName, _countof(TypeName), nullptr, nullptr, nullptr);
                Found = SUCCEEDED(hr);
            }
            if (FAILED(hr))
                break;
        }
        if (Enum)
            Scope->CloseEnum(Enum);

        if (FAILED(hr))
            return hr;
        if (!Found)
            return HRESULT_FROM_WIN32(ERROR_EMPTY);

        const std::wstring_view Type(TypeName);
        if (!Parent.empty())
        {
            if (Type.size() <= Parent.size() || Type[Parent.size()] != L'.')
                return RO_E_INVALID_METADATA_FILE;
            if (!Type.starts_with(Parent))
            {
                return _wcsnicmp(Type.data(), Parent.data(), Parent.size()) ? RO_E_INVALID_METADATA_FILE
                                                                             : RO_E_METADATA_NAME_NOT_FOUND;
            }
        }

        /* The file must be named after a namespace that holds the type */
        const std::wstring_view Base = FileName.substr(0, FileName.size() - 6);
        if (Type.size() <= Base.size() || Type[Base.size()] != L'.' || _wcsnicmp(Type.data(), Base.data(), Base.size()))
            return RO_E_INVALID_METADATA_FILE;

        const size_t Start = Parent.empty() ? 0 : Parent.size() + 1;
        const std::wstring_view Rest = Type.substr(Start);
        Segment.assign(Rest.substr(0, Rest.find(L'.')));
        if (Segment.size() != Expected.size() || _wcsnicmp(Segment.c_str(), Expected.data(), Expected.size()))
            return RO_E_INVALID_METADATA_FILE;
        return S_OK;
    }

    /* Collects segments seen in file names, keeping the first spelling of each */
    class SegmentSet
    {
    public:
        bool
        Contains(
            _In_ std::wstring_view Upper) const
        {
            for (const std::wstring &Key : m_Keys)
            {
                if (Key == Upper)
                    return true;
            }
            return false;
        }

        void
        Add(
            _In_ std::wstring Upper,
            _In_ std::wstring Segment)
        {
            m_Keys.push_back(std::move(Upper));
            m_Segments.push_back(std::move(Segment));
        }

        std::vector<std::wstring> &Segments() { return m_Segments; }

    private:
        std::vector<std::wstring> m_Keys;
        std::vector<std::wstring> m_Segments;
    };

    std::wstring
    UpperSegment(
        _In_ std::wstring_view Text)
    {
        std::wstring Result;
        for (WCHAR Char : Text)
        {
            Char = towupper(Char);
            if (Char == L'.')
                break;
            Result += Char;
        }
        return Result;
    }

    /* Adds the segments of the files in one directory named "<Parent>.<Segment>...winmd" */
    HRESULT
    AddSegmentsInDirectory(
        _In_ const std::wstring &Directory,
        _In_ std::wstring_view Parent,
        _Inout_ SegmentSet &Set)
    {
        std::wstring Pattern = Directory;
        if (Parent.empty())
            Pattern += L"*.winmd";
        else
            Pattern.append(Parent).append(L".*.winmd");

        WIN32_FIND_DATAW Data;
        HANDLE Find = FindFirstFileW(Pattern.c_str(), &Data);
        if (Find == INVALID_HANDLE_VALUE)
            return RO_E_METADATA_NAME_NOT_FOUND;

        HRESULT hr = S_OK;
        do
        {
            if (Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                continue;

            const std::wstring_view FileName(Data.cFileName);
            if (FileName.size() >= WtMaxTypeName)
            {
                hr = E_INVALIDARG;
                break;
            }

            std::wstring Upper = UpperSegment(FileName.substr(Parent.empty() ? 0 : Parent.size() + 1));
            if (Set.Contains(Upper))
                continue;

            std::wstring Segment;
            hr = GetSegmentFromFile(Directory, FileName, Parent, Upper, Segment);
            if (hr == HRESULT_FROM_WIN32(ERROR_EMPTY))
            {
                hr = S_OK;
                continue;
            }
            if (FAILED(hr))
                break;

            Set.Add(std::move(Upper), std::move(Segment));
        } while (FindNextFileW(Find, &Data));

        FindClose(Find);
        return hr;
    }

    HRESULT
    GetTopLevelNamespaces(
        _In_ const std::vector<std::wstring> &Directories,
        _Out_ DWORD *Count,
        _Outptr_result_buffer_(*Count) HSTRING **Namespaces)
    {
        SegmentSet Set;
        Set.Add(L"WINDOWS", L"Windows");

        for (const std::wstring &Directory : Directories)
        {
            HRESULT hr = AddSegmentsInDirectory(WithSlash(Directory), {}, Set);
            if (FAILED(hr) && hr != RO_E_METADATA_NAME_NOT_FOUND)
                return hr;
        }
        return WtCopyStrings(Set.Segments(), Count, Namespaces);
    }

    HRESULT
    GetSubNamespaces(
        _In_ std::wstring_view Name,
        _In_ const std::vector<std::wstring> &Directories,
        _Out_ DWORD *Count,
        _Outptr_result_buffer_(*Count) HSTRING **Namespaces)
    {
        SegmentSet Set;
        HRESULT hr = RO_E_METADATA_NAME_NOT_FOUND;

        for (const std::wstring &Directory : Directories)
        {
            hr = AddSegmentsInDirectory(WithSlash(Directory), Name, Set);
            if (FAILED(hr) && hr != RO_E_METADATA_NAME_NOT_FOUND)
                return hr;
        }

        if (hr == RO_E_METADATA_NAME_NOT_FOUND && Set.Segments().empty())
            return hr;
        return WtCopyStrings(Set.Segments(), Count, Namespaces);
    }

    /* One file per directory, named after the namespace or the closest one enclosing it */
    HRESULT
    GetNamespaceFiles(
        _In_ std::wstring_view Name,
        _In_ const std::vector<std::wstring> &Directories,
        _Out_ DWORD *Count,
        _Outptr_result_buffer_(*Count) HSTRING **Files)
    {
        std::vector<std::wstring> Found;
        for (const std::wstring &Directory : Directories)
        {
            const std::wstring Base = WithSlash(Directory);
            std::wstring Candidate(Name);
            for (;;)
            {
                std::wstring Path = Base + Candidate + L".winmd";
                if (IsFile(Path))
                {
                    Found.push_back(std::move(Path));
                    break;
                }

                const size_t Dot = Candidate.rfind(L'.');
                if (Dot == std::wstring::npos)
                    break;
                Candidate.resize(Dot);
            }
        }

        if (Found.empty())
            return RO_E_METADATA_NAME_NOT_FOUND;
        return WtCopyStrings(Found, Count, Files);
    }
}

HRESULT
WtCopyStrings(
    _In_ const std::vector<std::wstring> &Strings,
    _Out_ DWORD *Count,
    _Outptr_result_buffer_(*Count) HSTRING **Out)
{
    HSTRING *Array = static_cast<HSTRING *>(CoTaskMemAlloc(Strings.size() * sizeof(*Array)));
    if (!Array && !Strings.empty())
        return E_OUTOFMEMORY;

    for (size_t Index = 0; Index < Strings.size(); Index++)
    {
        HRESULT hr = rt::MakeString(Strings[Index], &Array[Index]);
        if (FAILED(hr))
        {
            while (Index--)
                WindowsDeleteString(Array[Index]);
            CoTaskMemFree(Array);
            return hr;
        }
    }

    *Count = static_cast<DWORD>(Strings.size());
    *Out = Array;
    return S_OK;
}

HRESULT
WINAPI
RoGetMetaDataFile(
    _In_ const HSTRING name,
    _In_opt_ IMetaDataDispenserEx *metaDataDispenser,
    _Out_opt_ HSTRING *metaDataFilePath,
    _Outptr_opt_ IMetaDataImport2 **metaDataImport,
    _Out_opt_ mdTypeDef *typeDefToken)
{
    HRESULT hr = E_INVALIDARG;
    if (WindowsGetStringLen(name) && !metaDataImport == !typeDefToken)
        hr = ValidateTypeName(name);

    if (metaDataFilePath)
        *metaDataFilePath = nullptr;
    if (metaDataImport)
        *metaDataImport = nullptr;
    if (typeDefToken)
        *typeDefToken = WtNilTypeDef;
    if (FAILED(hr))
        return hr;

    try
    {
        rt::ComPtr<IMetaDataDispenserEx> Dispenser(metaDataDispenser);
        if (!Dispenser)
        {
            hr = CreateDispenser(Dispenser.Put());
            if (FAILED(hr))
                return hr;
        }

        PCWSTR Name = WindowsGetStringRawBuffer(name, nullptr);
        if (IsWindowsName(Name))
        {
            const std::wstring Directory = GetWindowsMetaDataDirectory();
            if (Directory.empty())
                return HRESULT_FROM_WIN32(GetLastError());
            return FindTypeInDirectory(Dispenser.Get(), Name, Directory, metaDataFilePath, metaDataImport, typeDefToken);
        }
        return ResolvePackagedType(Dispenser.Get(), Name, metaDataFilePath, metaDataImport, typeDefToken);
    }
    catch (const std::bad_alloc &)
    {
        return E_OUTOFMEMORY;
    }
}

HRESULT
WINAPI
RoResolveNamespace(
    _In_opt_ const HSTRING name,
    _In_opt_ const HSTRING windowsMetaDataDir,
    _In_ const DWORD packageGraphDirsCount,
    _In_reads_opt_(packageGraphDirsCount) const HSTRING *packageGraphDirs,
    _Out_opt_ DWORD *metaDataFilePathsCount,
    _Outptr_opt_result_buffer_(*metaDataFilePathsCount) HSTRING **metaDataFilePaths,
    _Out_opt_ DWORD *subNamespacesCount,
    _Outptr_opt_result_buffer_(*subNamespacesCount) HSTRING **subNamespaces)
{
    if (metaDataFilePathsCount)
        *metaDataFilePathsCount = 0;
    if (metaDataFilePaths)
        *metaDataFilePaths = nullptr;
    if (subNamespacesCount)
        *subNamespacesCount = 0;
    if (subNamespaces)
        *subNamespaces = nullptr;

    const bool WantFiles = metaDataFilePaths && metaDataFilePathsCount;
    const bool WantNamespaces = subNamespaces && subNamespacesCount;
    const bool TopLevel = WindowsIsStringEmpty(name) != FALSE;

    if (rt::HasEmbeddedNull(name) || (!WantFiles && !WantNamespaces))
        return E_INVALIDARG;

    /* Only namespaces can be listed at the top level */
    if (TopLevel && (!WantNamespaces || metaDataFilePaths || metaDataFilePathsCount))
        return E_INVALIDARG;

    try
    {
        const std::wstring_view Name = rt::View(name);
        std::vector<std::wstring> Directories;
        HRESULT hr = GetNamespaceDirectories(Name, windowsMetaDataDir, packageGraphDirsCount, packageGraphDirs, Directories);
        if (FAILED(hr))
            return hr;
        if (Directories.empty())
            return RO_E_METADATA_NAME_NOT_FOUND;

        if (TopLevel)
            return GetTopLevelNamespaces(Directories, subNamespacesCount, subNamespaces);

        bool FoundFiles = false;
        bool FoundNamespaces = false;
        hr = S_OK;

        if (WantFiles)
        {
            hr = GetNamespaceFiles(Name, Directories, metaDataFilePathsCount, metaDataFilePaths);
            FoundFiles = *metaDataFilePathsCount != 0;
            if (FAILED(hr) && hr != RO_E_METADATA_NAME_NOT_FOUND)
                return hr;
        }

        if (WantNamespaces)
        {
            hr = GetSubNamespaces(Name, Directories, subNamespacesCount, subNamespaces);
            FoundNamespaces = *subNamespacesCount != 0;
        }

        if (hr == RO_E_METADATA_NAME_NOT_FOUND && (FoundFiles || FoundNamespaces))
            hr = S_OK;

        if (FAILED(hr) && FoundFiles)
        {
            for (DWORD Index = 0; Index < *metaDataFilePathsCount; Index++)
                WindowsDeleteString((*metaDataFilePaths)[Index]);
            CoTaskMemFree(*metaDataFilePaths);
            *metaDataFilePaths = nullptr;
            *metaDataFilePathsCount = 0;
        }
        return hr;
    }
    catch (const std::bad_alloc &)
    {
        return E_OUTOFMEMORY;
    }
}
