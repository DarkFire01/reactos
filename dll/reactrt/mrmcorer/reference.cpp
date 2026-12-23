/*
 * PROJECT:     ReactOS Modern Resource Technology
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ms-resource references, PRI file lookup and the indirect string exports
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "mrmcorer.hpp"

#include <appmodel.h>

namespace
{
    /* Windows takes nothing shorter for a reference, nor longer parts */
    constexpr size_t ShortestReference = 25;
    constexpr size_t LongestReferencePart = 275;

    constexpr WCHAR MergedConfigKey[] = L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppContainer\\Storage\\";

    std::mutex QueueLock;
    UINT QueueDepth = 0;
    UINT QueueFlags = 0;

    struct CACHED_PRI
    {
        std::wstring Path;
        FILETIME Written;
        std::shared_ptr<PriFile> File;
    };

    std::mutex CacheLock;
    std::vector<CACHED_PRI> Cache;
    constexpr size_t CacheSize = 4;

    bool
    IsSpace(
        _In_ WCHAR Char)
    {
        return Char == L' ' || Char == L'\t' || Char == L'\r' || Char == L'\n';
    }

    int
    HexDigit(
        _In_ WCHAR Char)
    {
        if (Char >= L'0' && Char <= L'9')
            return Char - L'0';
        if (Char >= L'a' && Char <= L'f')
            return Char - L'a' + 10;
        if (Char >= L'A' && Char <= L'F')
            return Char - L'A' + 10;
        return -1;
    }

    /* Undoes percent escapes; the escaped bytes are UTF-8 */
    std::wstring
    Unescape(
        _In_ std::wstring_view Text)
    {
        std::wstring Result;
        std::string Bytes;

        auto Flush = [&]()
        {
            if (Bytes.empty())
                return;
            const int Chars = MultiByteToWideChar(CP_UTF8, 0, Bytes.data(), static_cast<int>(Bytes.size()), nullptr, 0);
            if (Chars > 0)
            {
                const size_t Start = Result.size();
                Result.resize(Start + Chars);
                MultiByteToWideChar(CP_UTF8, 0, Bytes.data(), static_cast<int>(Bytes.size()), Result.data() + Start, Chars);
            }
            Bytes.clear();
        };

        for (size_t Index = 0; Index < Text.size(); Index++)
        {
            if (Text[Index] == L'%' && Index + 2 < Text.size() && HexDigit(Text[Index + 1]) >= 0 && HexDigit(Text[Index + 2]) >= 0)
            {
                Bytes.push_back(static_cast<char>(HexDigit(Text[Index + 1]) * 16 + HexDigit(Text[Index + 2])));
                Index += 2;
                continue;
            }
            Flush();
            Result.push_back(Text[Index]);
        }
        Flush();
        return Result;
    }

    /* The parts of "@{<source>?<ms-resource uri>}" */
    struct QUALIFIED_REFERENCE
    {
        std::wstring Source;
        MRM_URI Uri;
    };

    bool
    ParseQualifiedReference(
        _In_ std::wstring_view Text,
        _Out_ QUALIFIED_REFERENCE &Reference)
    {
        Reference = QUALIFIED_REFERENCE();
        if (Text.size() < ShortestReference || Text.substr(0, 2) != L"@{" || Text.back() != L'}')
            return false;

        const std::wstring_view Inner = Text.substr(2, Text.size() - 3);
        const size_t Split = Inner.find(L'?');
        if (Split == std::wstring_view::npos)
            return false;
        const std::wstring_view Source = Inner.substr(0, Split);
        const std::wstring_view Uri = Inner.substr(Split + 1);
        if (Source.size() > LongestReferencePart || Uri.size() > LongestReferencePart)
            return false;
        if (!MrmParseUri(Uri, Reference.Uri))
            return false;
        Reference.Source = Source;
        return true;
    }

    typedef LONG (WINAPI *PFN_PATH_BY_NAME)(PCWSTR, UINT32 *, PWSTR);
    typedef LONG (WINAPI *PFN_PATH_BY_NAME2)(PCWSTR, PackagePathType, UINT32 *, PWSTR);
    typedef LONG (WINAPI *PFN_FAMILY_FROM_FULL)(PCWSTR, UINT32 *, PWSTR);
    typedef LONG (WINAPI *PFN_ID_FROM_FULL)(PCWSTR, UINT32, UINT32 *, BYTE *);
    typedef LONG (WINAPI *PFN_CURRENT_NAME)(UINT32 *, PWSTR);

    template <class T>
    T
    Kernel32(
        _In_ const char *Name)
    {
        return reinterpret_cast<T>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), Name));
    }

    bool
    FileExists(
        _In_ const std::wstring &Path)
    {
        const DWORD Attributes = GetFileAttributesW(Path.c_str());
        return Attributes != INVALID_FILE_ATTRIBUTES && !(Attributes & FILE_ATTRIBUTE_DIRECTORY);
    }

    HRESULT
    PackageRoot(
        _In_ const std::wstring &FullName,
        _Out_ std::wstring &Root)
    {
        Root.clear();

        const auto IdFromFullName = Kernel32<PFN_ID_FROM_FULL>("PackageIdFromFullName");
        UINT32 IdSize = 0;
        if (!IdFromFullName || IdFromFullName(FullName.c_str(), PACKAGE_INFORMATION_BASIC, &IdSize, nullptr) != ERROR_INSUFFICIENT_BUFFER)
            return E_INVALIDARG;

        const auto PathByName2 = Kernel32<PFN_PATH_BY_NAME2>("GetPackagePathByFullName2");
        const auto PathByName = Kernel32<PFN_PATH_BY_NAME>("GetPackagePathByFullName");
        UINT32 Length = 0;
        LONG Error;
        if (PathByName2)
            Error = PathByName2(FullName.c_str(), PackagePathType_Effective, &Length, nullptr);
        else if (PathByName)
            Error = PathByName(FullName.c_str(), &Length, nullptr);
        else
            return MrmError(ERROR_NOT_FOUND);
        if (Error != ERROR_INSUFFICIENT_BUFFER)
            return MrmError(Error == ERROR_SUCCESS ? ERROR_NOT_FOUND : Error);

        std::wstring Path(Length, L'\0');
        Error = PathByName2 ? PathByName2(FullName.c_str(), PackagePathType_Effective, &Length, Path.data()) : PathByName(FullName.c_str(), &Length, Path.data());
        if (Error != ERROR_SUCCESS)
            return MrmError(Error);
        Path.resize(wcslen(Path.c_str()));
        Root = std::move(Path);
        return S_OK;
    }

    /* Deployment can merge a package's resource packs into one file named in its app container settings */
    bool
    MergedPri(
        _In_ const std::wstring &FullName,
        _In_ const std::wstring &Root,
        _Out_ std::wstring &Path)
    {
        const auto FamilyFromFullName = Kernel32<PFN_FAMILY_FROM_FULL>("PackageFamilyNameFromFullName");
        WCHAR Family[128];
        UINT32 Length = ARRAYSIZE(Family);
        Path.clear();
        if (!FamilyFromFullName || FamilyFromFullName(FullName.c_str(), &Length, Family) != ERROR_SUCCESS)
            return false;

        std::wstring Key = MergedConfigKey;
        Key += Family;
        Key += L"\\ResourcesConfig";
        WCHAR Name[MAX_PATH];
        DWORD Size = sizeof(Name);
        if (RegGetValueW(HKEY_CURRENT_USER, Key.c_str(), L"CachedMergedResourcesPriFileName", RRF_RT_REG_SZ, nullptr, Name, &Size) != ERROR_SUCCESS)
            return false;

        Path = Root + L"\\Microsoft.System.Package.Metadata\\" + Name;
        return FileExists(Path);
    }

    HRESULT
    SystemComponentPri(
        _In_ const std::wstring &Map,
        _Out_ std::wstring &Path)
    {
        WCHAR Windows[MAX_PATH];
        Path.clear();
        if (Map.empty())
            return MrmError(ERROR_FILE_NOT_FOUND);
        if (!GetWindowsDirectoryW(Windows, ARRAYSIZE(Windows)))
            return MrmError(GetLastError());
        Path = std::wstring(Windows) + L"\\SystemResources\\" + Map + L"\\" + Map + L".pri";
        return S_OK;
    }

    bool
    IsAbsolutePath(
        _In_ std::wstring_view Path)
    {
        if (Path.size() >= 3 && Path[1] == L':' && Path[2] == L'\\')
            return true;
        return Path.size() >= 2 && Path[0] == L'\\' && Path[1] == L'\\';
    }

    HRESULT
    ResolveQualified(
        _In_ const QUALIFIED_REFERENCE &Reference,
        _In_ const MRM_CONTEXT &Context,
        _Out_ MRM_VALUE &Value)
    {
        std::wstring Path;
        HRESULT Status;

        /* A source with a backslash is a PRI path, "Windows" is a system component, the rest a package */
        if (Reference.Source.find(L'\\') != std::wstring::npos)
        {
            if (!IsAbsolutePath(Reference.Source))
                return E_INVALIDARG;
            Path = Reference.Source;
        }
        else if (MrmEqual(Reference.Source, L"Windows"))
        {
            Status = SystemComponentPri(Reference.Uri.Map, Path);
            if (FAILED(Status))
                return Status;
        }
        else
        {
            Status = MrmFindPackagePri(Reference.Source, Path);
            if (FAILED(Status))
                return Status;
        }

        std::shared_ptr<PriFile> File;
        Status = MrmOpenPri(Path, File);
        if (FAILED(Status))
            return Status;

        if (Reference.Uri.Segments.empty())
            return E_INVALIDARG;

        UINT Map;
        Status = File->FindMap(Reference.Uri.Map, &Map);
        if (FAILED(Status))
            return Status;
        if (!File->AutoMerge())
            return MrmResolve(*File, Map, Reference.Uri.Segments, Context, Value);

        /* Files marked for automatic merging take the packs named after them in pris, which share their names */
        std::vector<std::shared_ptr<PriFile>> Files{ File };
        const std::wstring Packs = File->Folder() + L"\\pris\\";
        std::wstring Base = File->Path().substr(File->Folder().size() + 1);
        Base = Base.substr(0, Base.find_last_of(L'.'));
        WIN32_FIND_DATAW Found;
        HANDLE Search = FindFirstFileW((Packs + Base + L"*.pri").c_str(), &Found);
        if (Search != INVALID_HANDLE_VALUE)
        {
            do
            {
                std::shared_ptr<PriFile> Pack;
                if (!(Found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && SUCCEEDED(MrmOpenPri(Packs + Found.cFileName, Pack)))
                    Files.push_back(std::move(Pack));
            } while (FindNextFileW(Search, &Found));
            FindClose(Search);
        }
        return MrmResolveAcross(Files, File->MapName(Map), Reference.Uri.Segments, Context, Value);
    }

    HRESULT
    CopyOut(
        _In_ std::wstring_view Text,
        _Out_writes_(Capacity) PWSTR Buffer,
        _In_ SIZE_T Capacity,
        _Inout_opt_ SIZE_T *Needed)
    {
        const SIZE_T Required = Text.size() + 1;
        if (Needed)
            *Needed = Required;
        if (Capacity < Required)
            return MrmError(ERROR_INSUFFICIENT_BUFFER);
        memcpy(Buffer, Text.data(), Text.size() * sizeof(WCHAR));
        Buffer[Text.size()] = L'\0';
        return S_OK;
    }

    HRESULT
    GetIndirectString(
        _In_ PCWSTR Reference,
        _In_opt_ PCWSTR QualifierName,
        _In_opt_ PCWSTR QualifierValue,
        _Out_writes_(Capacity) PWSTR Buffer,
        _In_ SIZE_T Capacity,
        _Inout_opt_ SIZE_T *Needed)
    {
        if (!Reference || !Buffer)
            return E_INVALIDARG;
        if (Needed)
            *Needed = 0;

        QUALIFIED_REFERENCE Parsed;
        try
        {
            /* Anything that is not a full reference comes back unchanged */
            if (!ParseQualifiedReference(Reference, Parsed))
            {
                const HRESULT Status = CopyOut(Reference, Buffer, Capacity, Needed);
                return FAILED(Status) ? Status : S_FALSE;
            }

            MRM_CONTEXT Context;
            MrmGetDefaultContext(Context);
            if (QualifierName && QualifierValue && *QualifierValue)
            {
                const HRESULT Status = MrmSetContextValue(Context, QualifierName, QualifierValue);
                if (FAILED(Status))
                    return Status;
            }

            MRM_VALUE Value;
            const HRESULT Status = ResolveQualified(Parsed, Context, Value);
            if (FAILED(Status))
                return Status;
            if (Value.Kind == MrmValueEmbedded)
                return MrmError(ERROR_NOT_FOUND);

            SIZE_T Required = 0;
            const HRESULT CopyStatus = CopyOut(Value.Text, Buffer, Capacity, &Required);
            if (Needed)
                *Needed = Required;
            return CopyStatus;
        }
        catch (const std::bad_alloc &)
        {
            return E_OUTOFMEMORY;
        }
    }
}

bool
MrmParseUri(
    _In_ std::wstring_view Text,
    _Out_ MRM_URI &Uri)
{
    static constexpr std::wstring_view Scheme = L"ms-resource:";

    Uri = MRM_URI();
    while (!Text.empty() && IsSpace(Text.front()))
        Text.remove_prefix(1);
    while (!Text.empty() && IsSpace(Text.back()))
        Text.remove_suffix(1);
    if (Text.size() < Scheme.size() || !MrmEqual(Text.substr(0, Scheme.size()), Scheme))
        return false;
    Text.remove_prefix(Scheme.size());

    bool Authority = false;
    if (Text.substr(0, 2) == L"//")
    {
        Text.remove_prefix(2);
        const size_t End = Text.find_first_of(L"/?#");
        Uri.Map = Unescape(Text.substr(0, End));
        Text = End == std::wstring_view::npos ? std::wstring_view() : Text.substr(End);
        Authority = true;
    }
    /* A query or fragment is not part of the resource name */
    Text = Text.substr(0, Text.find_first_of(L"?#"));
    if (Text.empty() && !Authority)
        return false;

    Uri.Rooted = Authority || (!Text.empty() && Text.front() == L'/');
    if (!Text.empty() && Text.front() == L'/')
        Text.remove_prefix(1);
    if (Text.empty())
        return true;

    /* Dot segments collapse; an empty segment stays and never names anything */
    while (true)
    {
        const size_t End = Text.find(L'/');
        const std::wstring Segment = Unescape(Text.substr(0, End));
        if (Segment == L"..")
        {
            if (!Uri.Segments.empty())
                Uri.Segments.pop_back();
        }
        else if (Segment != L".")
        {
            Uri.Segments.push_back(Segment);
        }
        if (End == std::wstring_view::npos)
            break;
        Text.remove_prefix(End + 1);
    }
    return true;
}

HRESULT
MrmFindPackagePri(
    _In_ std::wstring_view PackageFullName,
    _Out_ std::wstring &Path)
{
    const std::wstring FullName(PackageFullName);
    std::wstring Root;

    Path.clear();
    HRESULT Status = PackageRoot(FullName, Root);
    if (FAILED(Status))
        return Status;

    if (MergedPri(FullName, Root, Path))
        return S_OK;
    Path = Root + L"\\resources.pri";
    if (FileExists(Path))
        return S_OK;
    Path.clear();
    return MrmError(ERROR_MRM_PACKAGE_NOT_FOUND);
}

HRESULT
MrmFindProcessPri(
    _Out_ std::wstring &Path)
{
    Path.clear();

    const auto CurrentName = Kernel32<PFN_CURRENT_NAME>("GetCurrentPackageFullName");
    UINT32 Length = 0;
    if (CurrentName && CurrentName(&Length, nullptr) == ERROR_INSUFFICIENT_BUFFER)
    {
        std::wstring FullName(Length, L'\0');
        if (CurrentName(&Length, FullName.data()) == ERROR_SUCCESS)
        {
            FullName.resize(wcslen(FullName.c_str()));
            return MrmFindPackagePri(FullName, Path);
        }
    }

    /* Without a package the file must sit beside the executable */
    std::wstring Module(MAX_PATH, L'\0');
    DWORD Copied;
    while ((Copied = GetModuleFileNameW(nullptr, Module.data(), static_cast<DWORD>(Module.size()))) >= Module.size())
        Module.resize(Module.size() * 2);
    if (!Copied)
        return MrmError(GetLastError());
    Module.resize(Copied);
    Path = Module.substr(0, Module.find_last_of(L'\\') + 1) + L"resources.pri";
    if (FileExists(Path))
        return S_OK;
    Path.clear();
    return MrmError(ERROR_FILE_NOT_FOUND);
}

HRESULT
MrmOpenPri(
    _In_ const std::wstring &Path,
    _Out_ std::shared_ptr<PriFile> &File)
{
    WIN32_FILE_ATTRIBUTE_DATA Attributes = {};
    File.reset();

    /* A changed file is read again */
    if (GetFileAttributesExW(Path.c_str(), GetFileExInfoStandard, &Attributes) && !(Attributes.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
    {
        std::scoped_lock Lock(CacheLock);
        for (const CACHED_PRI &Entry : Cache)
        {
            if (Entry.Path == Path && CompareFileTime(&Entry.Written, &Attributes.ftLastWriteTime) == 0)
            {
                File = Entry.File;
                return S_OK;
            }
        }
    }

    const HRESULT Status = PriFile::Open(Path, File);
    if (FAILED(Status))
        return Status;

    std::scoped_lock Lock(CacheLock);
    for (auto Entry = Cache.begin(); Entry != Cache.end(); ++Entry)
    {
        if (Entry->Path == Path)
        {
            Cache.erase(Entry);
            break;
        }
    }
    if (Cache.size() >= CacheSize)
        Cache.erase(Cache.begin());
    Cache.push_back({ Path, Attributes.ftLastWriteTime, File });
    return S_OK;
}

HRESULT
MrmResolve(
    _In_ const PriFile &File,
    _In_ UINT Map,
    _In_ std::span<const std::wstring> Segments,
    _In_ const MRM_CONTEXT &Context,
    _Out_ MRM_VALUE &Value)
{
    UINT Item;
    HRESULT Status = File.FindResource(Map, Segments, &Item);
    if (FAILED(Status))
        return Status;

    std::vector<PRI_CANDIDATE> Candidates;
    Status = File.GetCandidates(Map, Item, Candidates);
    if (FAILED(Status))
        return Status;

    size_t Best;
    Status = MrmChooseCandidate(Context, Candidates, &Best);
    if (FAILED(Status))
        return Status;
    return File.ReadValue(Map, Candidates[Best], Value);
}

HRESULT
MrmResolveAcross(
    _In_ std::span<const std::shared_ptr<PriFile>> Files,
    _In_ std::wstring_view MapName,
    _In_ std::span<const std::wstring> Segments,
    _In_ const MRM_CONTEXT &Context,
    _Out_ MRM_VALUE &Value)
{
    std::vector<PRI_CANDIDATE> Candidates;
    std::vector<UINT> Maps;
    HRESULT Missing = MrmError(ERROR_MRM_NAMED_RESOURCE_NOT_FOUND);
    bool Named = false;

    for (UINT Source = 0; Source < Files.size(); Source++)
    {
        UINT Map;
        UINT Item;
        std::vector<PRI_CANDIDATE> Found;
        HRESULT Status = Files[Source]->FindMap(MapName, &Map);
        if (SUCCEEDED(Status))
            Status = Files[Source]->FindResource(Map, Segments, &Item);
        if (SUCCEEDED(Status))
            Status = Files[Source]->GetCandidates(Map, Item, Found);
        if (FAILED(Status))
        {
            if (Source == 0 && Status != MrmError(ERROR_MRM_NAMED_RESOURCE_NOT_FOUND))
                Missing = Status;
            continue;
        }
        Named = true;
        Maps.resize(Source + 1);
        Maps[Source] = Map;
        for (PRI_CANDIDATE &Candidate : Found)
        {
            Candidate.Source = Source;
            Candidates.push_back(std::move(Candidate));
        }
    }
    if (Candidates.empty())
        return Named ? MrmError(ERROR_MRM_NO_MATCH_OR_DEFAULT_CANDIDATE) : Missing;

    size_t Best;
    const HRESULT Status = MrmChooseCandidate(Context, Candidates, &Best);
    if (FAILED(Status))
        return Status;
    const PRI_CANDIDATE &Winner = Candidates[Best];
    return Files[Winner.Source]->ReadValue(Maps[Winner.Source], Winner, Value);
}

extern "C"
HRESULT
WINAPI
ResourceManagerQueueIsResourceReference(
    _In_ PCWSTR Reference)
{
    if (!Reference)
        return E_INVALIDARG;
    try
    {
        if (Reference[0] == L'@')
        {
            QUALIFIED_REFERENCE Parsed;
            return ParseQualifiedReference(Reference, Parsed) ? S_OK : MrmError(ERROR_MRM_INVALID_RESOURCE_IDENTIFIER);
        }
        MRM_URI Uri;
        return MrmParseUri(Reference, Uri) && (Uri.Rooted || !Uri.Segments.empty()) ? S_OK : E_FAIL;
    }
    catch (const std::bad_alloc &)
    {
        return E_OUTOFMEMORY;
    }
}

extern "C"
HRESULT
WINAPI
ResourceManagerQueueGetString(
    _In_ PCWSTR Reference,
    _In_opt_ PCWSTR QualifierName,
    _In_opt_ PCWSTR QualifierValue,
    _Out_writes_(Capacity) PWSTR Buffer,
    _In_ SIZE_T Capacity,
    _Inout_opt_ SIZE_T *Needed)
{
    return GetIndirectString(Reference, QualifierName, QualifierValue, Buffer, Capacity, Needed);
}

extern "C"
HRESULT
WINAPI
ResourceManagerQueueGetStringDirect(
    _In_ PCWSTR Reference,
    _In_opt_ PCWSTR QualifierName,
    _In_opt_ PCWSTR QualifierValue,
    _Out_writes_(Capacity) PWSTR Buffer,
    _In_ SIZE_T Capacity,
    _Inout_opt_ SIZE_T *Needed)
{
    return GetIndirectString(Reference, QualifierName, QualifierValue, Buffer, Capacity, Needed);
}

extern "C"
HRESULT
WINAPI
ResourceManagerQueueReset(
    _In_ UINT Depth)
{
    std::scoped_lock Lock(QueueLock);
    QueueDepth = Depth > 2 ? 2 : Depth;
    return S_OK;
}

extern "C"
HRESULT
WINAPI
ResourceManagerQueueGetCurrentDepth(
    _Out_ UINT *Depth)
{
    if (!Depth)
        return E_INVALIDARG;
    std::scoped_lock Lock(QueueLock);
    *Depth = QueueDepth;
    return S_OK;
}

extern "C"
HRESULT
WINAPI
ResourceManagerQueueSetGlobalFlags(
    _In_ UINT Flags)
{
    if (Flags & ~1u)
        return E_INVALIDARG;
    std::scoped_lock Lock(QueueLock);
    QueueFlags = Flags;
    return S_OK;
}

extern "C"
HRESULT
WINAPI
ResourceManagerQueueGetGlobalFlags(
    _Out_ UINT *Flags)
{
    if (!Flags)
        return E_INVALIDARG;
    std::scoped_lock Lock(QueueLock);
    *Flags = QueueFlags;
    return S_OK;
}
