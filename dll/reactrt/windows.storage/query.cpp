/*
 * PROJECT:     ReactOS Windows Storage
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Folder queries and the StorageFileQueryResult, StorageFolderQueryResult and StorageItemQueryResult classes
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "search.hpp"

#include <propvarutil.h>
#include <shlwapi.h>
#include <rt/collections.hpp>
#include <rt/event.hpp>

#include <algorithm>
#include <atomic>

using WsTextRangeMap = wfc::IMap<HSTRING, wfc::TextRangeList *>;
using WsTextRangePair = wfc::IKeyValuePair<HSTRING, wfc::TextRangeList *>;

template <>
struct rt::InterfaceName<wfc::IMapView<HSTRING, wfc::TextRangeList *>>
{
    static constexpr const wchar_t *Value =
        L"Windows.Foundation.Collections.IMapView`2<String, Windows.Foundation.Collections.IVectorView`1<Windows.Data.Text.TextSegment>>";
};

template <>
struct rt::InterfaceName<WsTextRangePair>
{
    static constexpr const wchar_t *Value =
        L"Windows.Foundation.Collections.IKeyValuePair`2<String, Windows.Foundation.Collections.IVectorView`1<Windows.Data.Text.TextSegment>>";
};

template <>
struct rt::InterfaceName<wfc::IIterator<WsTextRangePair *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IIterator`1<Windows.Foundation.Collections.IKeyValuePair`2<String, "
                                            L"Windows.Foundation.Collections.IVectorView`1<Windows.Data.Text.TextSegment>>>";
};

template <>
struct rt::InterfaceName<wfc::IIterable<WsTextRangePair *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IIterable`1<Windows.Foundation.Collections.IKeyValuePair`2<String, "
                                            L"Windows.Foundation.Collections.IVectorView`1<Windows.Data.Text.TextSegment>>>";
};

/* Lets a change watch reach the query result it belongs to */
struct __declspec(uuid("5c1d9f7e-3a2b-4e61-9d8c-0b7a6e4f2d13")) __declspec(novtable) IWsQueryNotify : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE ContentsChanged() = 0;
};

namespace
{
    /* FileAttributes.Directory */
    constexpr ULONG DirectoryAttribute = 0x10;

    /* What a query asks of the folder: Deep, a search filter, or a shape only an indexed folder serves */
    constexpr ULONG RequestDeep = 0x2;
    constexpr ULONG RequestFilter = 0x1;
    constexpr ULONG RequestShape = 0x4;

    /* Index FindStartIndexAsync reports when nothing matches */
    constexpr UINT32 NoIndex = UINT32_MAX;

    bool
    SameText(
        _In_ std::wstring_view Left,
        _In_ std::wstring_view Right)
    {
        return CompareStringOrdinal(Left.data(), static_cast<int>(Left.size()), Right.data(), static_cast<int>(Right.size()), TRUE) ==
               CSTR_EQUAL;
    }

    /* A PROPVARIANT that clears itself */
    class Value
    {
    public:
        Value() noexcept
        {
            PropVariantInit(&Var);
        }

        Value(
            Value &&Other) noexcept : Var(Other.Var)
        {
            PropVariantInit(&Other.Var);
        }

        Value &
        operator=(
            Value &&Other) noexcept
        {
            if (this != &Other)
            {
                PropVariantClear(&Var);
                Var = Other.Var;
                PropVariantInit(&Other.Var);
            }
            return *this;
        }

        Value(const Value &) = delete;
        Value &operator=(const Value &) = delete;

        ~Value()
        {
            PropVariantClear(&Var);
        }

        bool Empty() const noexcept { return Var.vt == VT_EMPTY || Var.vt == VT_NULL; }

        HRESULT
        SetText(
            _In_ std::wstring_view Text) noexcept
        {
            PWSTR Copy = static_cast<PWSTR>(CoTaskMemAlloc((Text.size() + 1) * sizeof(wchar_t)));
            if (!Copy)
                return E_OUTOFMEMORY;
            memcpy(Copy, Text.data(), Text.size() * sizeof(wchar_t));
            Copy[Text.size()] = L'\0';
            PropVariantClear(&Var);
            Var.vt = VT_LPWSTR;
            Var.pwszVal = Copy;
            return S_OK;
        }

        VOID
        SetTime(
            _In_ const FILETIME &Time) noexcept
        {
            PropVariantClear(&Var);
            Var.vt = VT_FILETIME;
            Var.filetime = Time;
        }

        VOID
        SetNumber(
            _In_ UINT64 Number) noexcept
        {
            PropVariantClear(&Var);
            Var.vt = VT_UI8;
            Var.uhVal.QuadPart = Number;
        }

        PROPVARIANT Var;
    };

    /* The first string of a string or string vector value, or none */
    PCWSTR
    TextOf(
        _In_ const PROPVARIANT &Var)
    {
        if (Var.vt == VT_LPWSTR)
            return Var.pwszVal ? Var.pwszVal : L"";
        if (Var.vt == VT_BSTR)
            return Var.bstrVal ? Var.bstrVal : L"";
        if (Var.vt == (VT_VECTOR | VT_LPWSTR) && Var.calpwstr.cElems && Var.calpwstr.pElems[0])
            return Var.calpwstr.pElems[0];
        return nullptr;
    }

    bool
    NumberOf(
        _In_ const PROPVARIANT &Var,
        _Out_ double *Number)
    {
        switch (Var.vt)
        {
            case VT_I1: *Number = Var.cVal; return true;
            case VT_UI1: *Number = Var.bVal; return true;
            case VT_I2: *Number = Var.iVal; return true;
            case VT_UI2: *Number = Var.uiVal; return true;
            case VT_I4: *Number = Var.lVal; return true;
            case VT_UI4: *Number = Var.ulVal; return true;
            case VT_INT: *Number = Var.lVal; return true;
            case VT_UINT: *Number = Var.ulVal; return true;
            case VT_I8: *Number = static_cast<double>(Var.hVal.QuadPart); return true;
            case VT_UI8: *Number = static_cast<double>(Var.uhVal.QuadPart); return true;
            case VT_R4: *Number = Var.fltVal; return true;
            case VT_R8: *Number = Var.dblVal; return true;
            case VT_BOOL: *Number = Var.boolVal ? 1 : 0; return true;
            default: *Number = 0; return false;
        }
    }

    /* Orders values the way a view sorts them: empty first, text by logical name order */
    int
    CompareValues(
        _In_ const PROPVARIANT &Left,
        _In_ const PROPVARIANT &Right)
    {
        const bool LeftEmpty = Left.vt == VT_EMPTY || Left.vt == VT_NULL;
        const bool RightEmpty = Right.vt == VT_EMPTY || Right.vt == VT_NULL;
        if (LeftEmpty || RightEmpty)
            return LeftEmpty == RightEmpty ? 0 : (LeftEmpty ? -1 : 1);

        PCWSTR LeftText = TextOf(Left);
        PCWSTR RightText = TextOf(Right);
        if (LeftText && RightText)
            return StrCmpLogicalW(LeftText, RightText);
        if (Left.vt == VT_FILETIME && Right.vt == VT_FILETIME)
            return CompareFileTime(&Left.filetime, &Right.filetime);

        double LeftNumber;
        double RightNumber;
        if (NumberOf(Left, &LeftNumber) && NumberOf(Right, &RightNumber))
            return LeftNumber < RightNumber ? -1 : (LeftNumber > RightNumber ? 1 : 0);
        return PropVariantCompareEx(Left, Right, PVCU_DEFAULT, PVCF_DEFAULT);
    }

    /* Reads the properties of one found item; the cheap ones come from what the enumeration saw */
    class ItemProperties
    {
    public:
        explicit ItemProperties(
            const WsItemInfo &Info) noexcept : m_Info(Info)
        {
        }

        HRESULT
        Get(
            _In_ const std::wstring &Name,
            _Out_ Value *Out)
        {
            PCWSTR Leaf = PathFindFileNameW(m_Info.Path.c_str());

            if (SameText(Name, L"System.ItemNameDisplay") || SameText(Name, L"System.FileName"))
                return Out->SetText(Leaf);
            if (SameText(Name, L"System.DateModified"))
            {
                Out->SetTime(m_Info.Modified);
                return S_OK;
            }
            if (SameText(Name, L"System.DateCreated"))
            {
                Out->SetTime(m_Info.Created);
                return S_OK;
            }
            if (SameText(Name, L"System.Size"))
            {
                if (!(m_Info.Attributes & FILE_ATTRIBUTE_DIRECTORY))
                    Out->SetNumber(m_Info.Size);
                return S_OK;
            }
            /* Without an indexer every item ranks the same */
            if (SameText(Name, L"System.Search.Rank"))
                return S_OK;

            const HRESULT Status = FromStore(Name, Out);
            if (FAILED(Status))
                return Status;
            /* An item no handler dates is dated by its last change */
            if (Out->Empty() && SameText(Name, L"System.ItemDate"))
                Out->SetTime(m_Info.Modified);
            return S_OK;
        }

        /* The value as text for search filter matching */
        std::wstring
        Text(
            _In_ const std::wstring &Name)
        {
            Value Read;
            if (FAILED(Get(Name, &Read)) || Read.Empty())
                return std::wstring();
            PWSTR Converted = nullptr;
            if (FAILED(PropVariantToStringAlloc(Read.Var, &Converted)) || !Converted)
                return std::wstring();
            std::wstring Result(Converted);
            CoTaskMemFree(Converted);
            return Result;
        }

    private:
        HRESULT
        FromStore(
            _In_ const std::wstring &Name,
            _Out_ Value *Out)
        {
            PROPERTYKEY Key;
            if (FAILED(PSGetPropertyKeyFromName(Name.c_str(), &Key)))
                return S_OK;
            if (!m_Opened)
            {
                m_Opened = true;
                SHGetPropertyStoreFromParsingName(m_Info.Path.c_str(), nullptr, GPS_DEFAULT, __uuidof(IPropertyStore), m_Store.PutVoid());
            }
            if (!m_Store)
                return S_OK;
            PropVariantClear(&Out->Var);
            if (FAILED(m_Store->GetValue(Key, &Out->Var)))
                PropVariantInit(&Out->Var);
            return S_OK;
        }

        const WsItemInfo &m_Info;
        rt::ComPtr<IPropertyStore> m_Store;
        bool m_Opened = false;
    };

    /* One term of a search filter: words match the name, prop:value matches that property */
    struct FilterTerm
    {
        std::wstring Property;
        std::wstring Text;
        bool Negated = false;
    };

    std::vector<FilterTerm>
    ParseFilter(
        _In_ std::wstring_view Filter)
    {
        std::vector<FilterTerm> Terms;
        size_t Position = 0;

        while (Position < Filter.size())
        {
            while (Position < Filter.size() && iswspace(Filter[Position]))
                Position++;
            if (Position >= Filter.size())
                break;

            FilterTerm Term;
            if (Filter[Position] == L'-')
            {
                Term.Negated = true;
                Position++;
            }

            std::wstring Token;
            bool Quoted = false;
            while (Position < Filter.size() && (Quoted || !iswspace(Filter[Position])))
            {
                if (Filter[Position] == L'"')
                    Quoted = !Quoted;
                else
                    Token.push_back(Filter[Position]);
                Position++;
            }

            if (Token == L"AND" || Token == L"OR")
                continue;
            if (Token == L"NOT")
            {
                Terms.push_back({ L"", L"", true });
                continue;
            }
            const size_t Colon = Token.find(L':');
            if (Colon != std::wstring::npos && Colon > 0)
            {
                Term.Property = Token.substr(0, Colon);
                Term.Text = Token.substr(Colon + 1);
            }
            else
            {
                Term.Text = Token;
            }

            /* A bare NOT applies to the term after it */
            if (!Terms.empty() && Terms.back().Text.empty() && Terms.back().Property.empty())
            {
                Term.Negated = !Term.Negated;
                Terms.pop_back();
            }
            if (!Term.Text.empty())
                Terms.push_back(std::move(Term));
        }
        if (!Terms.empty() && Terms.back().Text.empty())
            Terms.pop_back();
        return Terms;
    }

    bool
    MatchesFilter(
        _In_ const std::vector<FilterTerm> &Terms,
        _In_ ItemProperties &Properties,
        _In_ const WsItemInfo &Info)
    {
        for (const FilterTerm &Term : Terms)
        {
            std::wstring Subject;
            if (Term.Property.empty())
                Subject = PathFindFileNameW(Info.Path.c_str());
            else
                Subject = Properties.Text(Term.Property);
            const bool Hit = StrStrIW(Subject.c_str(), Term.Text.c_str()) != nullptr;
            if (Hit == Term.Negated)
                return false;
        }
        return true;
    }

    /* Items a query grouped by a property value; Path is empty, like a stack in a search view */
    struct Group
    {
        std::wstring Label;
        Value Key;
        bool Unspecified = false;
        std::vector<WsItemInfo> Members;
    };

    struct QueryOutput
    {
        bool Grouped = false;
        std::vector<WsItemInfo> Items;
        std::vector<Group> Groups;
    };

    /* Lists a folder, leaving out hidden and system items, as a search view of the folder does */
    HRESULT
    Walk(
        _In_ const std::wstring &Folder,
        _In_ bool Files,
        _In_ bool Folders,
        _In_ bool Deep,
        _Inout_ std::vector<WsItemInfo> *Found)
    {
        WIN32_FIND_DATAW Data;
        std::wstring Pattern = Folder;
        if (!Pattern.empty() && Pattern.back() != L'\\')
            Pattern.push_back(L'\\');
        const std::wstring Prefix = Pattern;
        Pattern.push_back(L'*');

        HANDLE Search = FindFirstFileExW(Pattern.c_str(), FindExInfoBasic, &Data, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (Search == INVALID_HANDLE_VALUE)
        {
            const DWORD Error = GetLastError();
            if (Error == ERROR_FILE_NOT_FOUND || Error == ERROR_NO_MORE_FILES)
                return S_OK;
            return HRESULT_FROM_WIN32(Error);
        }

        std::vector<std::wstring> Below;
        do
        {
            if (Data.cFileName[0] == L'.' && (!Data.cFileName[1] || (Data.cFileName[1] == L'.' && !Data.cFileName[2])))
                continue;
            if (Data.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))
                continue;

            const bool IsFolder = (Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            if (IsFolder && Deep && !(Data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                Below.push_back(Prefix + Data.cFileName);
            if (IsFolder ? !Folders : !Files)
                continue;

            WsItemInfo Info;
            Info.Path = Prefix + Data.cFileName;
            Info.Attributes = Data.dwFileAttributes;
            Info.Created = Data.ftCreationTime;
            Info.Modified = Data.ftLastWriteTime;
            Info.Size = (static_cast<UINT64>(Data.nFileSizeHigh) << 32) | Data.nFileSizeLow;
            Found->push_back(std::move(Info));
        } while (FindNextFileW(Search, &Data));
        FindClose(Search);

        for (const std::wstring &Child : Below)
        {
            const HRESULT Status = Walk(Child, Files, Folders, Deep, Found);
            if (FAILED(Status))
                return Status;
        }
        return S_OK;
    }

    bool
    TypeAllowed(
        _In_ const WsQuerySpec &Spec,
        _In_ const WsItemInfo &Info)
    {
        if (Spec.FileTypes.empty() || (Info.Attributes & FILE_ATTRIBUTE_DIRECTORY))
            return true;
        PCWSTR Extension = PathFindExtensionW(Info.Path.c_str());
        for (const std::wstring &Type : Spec.FileTypes)
        {
            if (Type == L"*" || SameText(Type, Extension))
                return true;
        }
        return false;
    }

    /* Group label and ordering key of one value; a date stack buckets dates by year or month */
    HRESULT
    LabelValues(
        _In_ const WsQuerySpec &Spec,
        _In_ const PROPVARIANT &Var,
        _Inout_ std::vector<std::pair<std::wstring, Value>> *Labels)
    {
        if (Var.vt == (VT_VECTOR | VT_LPWSTR))
        {
            for (ULONG Index = 0; Index < Var.calpwstr.cElems; Index++)
            {
                PCWSTR Text = Var.calpwstr.pElems[Index];
                if (!Text || !*Text)
                    continue;
                Value Key;
                HRESULT Status = Key.SetText(Text);
                if (FAILED(Status))
                    return Status;
                Labels->emplace_back(Text, std::move(Key));
            }
            return S_OK;
        }

        if (Var.vt == VT_FILETIME && Spec.DateStack != wsse::DateStackOption_None)
        {
            FILETIME Local;
            SYSTEMTIME Time;
            if (!FileTimeToLocalFileTime(&Var.filetime, &Local) || !FileTimeToSystemTime(&Local, &Time))
                return S_OK;

            const bool ByYear = Spec.DateStack == wsse::DateStackOption_Year;
            SYSTEMTIME Start = {};
            Start.wYear = Time.wYear;
            Start.wMonth = ByYear ? 1 : Time.wMonth;
            Start.wDay = 1;
            FILETIME StartTime;
            if (!SystemTimeToFileTime(&Start, &StartTime))
                return S_OK;

            wchar_t Text[128];
            const int Length = ByYear ? GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &Start, L"yyyy", Text, ARRAYSIZE(Text), nullptr)
                                      : GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_YEARMONTH, &Start, nullptr, Text, ARRAYSIZE(Text), nullptr);
            if (Length <= 0)
                return S_OK;
            Value Key;
            Key.SetTime(StartTime);
            Labels->emplace_back(Text, std::move(Key));
            return S_OK;
        }

        PCWSTR Plain = TextOf(Var);
        if (Plain)
        {
            if (!*Plain)
                return S_OK;
            Value Key;
            HRESULT Status = Key.SetText(Plain);
            if (FAILED(Status))
                return Status;
            Labels->emplace_back(Plain, std::move(Key));
            return S_OK;
        }

        PWSTR Shown = nullptr;
        PROPERTYKEY Property;
        if (SUCCEEDED(PSGetPropertyKeyFromName(Spec.GroupProperty.c_str(), &Property)))
            PSFormatForDisplayAlloc(Property, Var, PDFF_DEFAULT, &Shown);
        if (!Shown)
            PropVariantToStringAlloc(Var, &Shown);
        if (!Shown)
            return S_OK;
        std::wstring Text(Shown);
        CoTaskMemFree(Shown);
        if (Text.empty())
            return S_OK;

        Value Key;
        HRESULT Status = PropVariantCopy(&Key.Var, &Var);
        if (FAILED(Status))
            return Status;
        Labels->emplace_back(std::move(Text), std::move(Key));
        return S_OK;
    }

    /*
     * Runs a query over the file system. With a group property the files are bucketed into
     * groups; real folders are left out of a grouped query, as the host's view filter does.
     */
    HRESULT
    Collect(
        _In_ const std::wstring &Root,
        _In_ ULONG Types,
        _In_ const WsQuerySpec &Spec,
        _Out_ QueryOutput *Out)
    {
        Out->Grouped = !Spec.GroupProperty.empty();
        if (Out->Grouped && !(Types & WsQueryFolders))
            return E_INVALIDARG;

        /* No indexer runs here, so indexer only queries see nothing, nor do provider filters on local files */
        if (Spec.IndexerOption == wsse::IndexerOption_OnlyUseIndexer ||
            Spec.IndexerOption == wsse::IndexerOption_OnlyUseIndexerAndOptimizeForIndexedProperties || !Spec.ProviderIds.empty())
            return S_OK;

        const bool Files = (Types & WsQueryFiles) || Out->Grouped;
        const bool Folders = (Types & WsQueryFolders) && !Out->Grouped;
        std::vector<WsItemInfo> Found;
        HRESULT Status = Walk(Root, Files, Folders, Spec.FolderDepth == wsse::FolderDepth_Deep, &Found);
        if (FAILED(Status))
            return Status;

        std::vector<FilterTerm> Terms = ParseFilter(Spec.ApplicationFilter);
        std::vector<FilterTerm> UserTerms = ParseFilter(Spec.UserFilter);
        Terms.insert(Terms.end(), UserTerms.begin(), UserTerms.end());

        struct Entry
        {
            WsItemInfo Info;
            std::vector<Value> Keys;
            std::vector<std::pair<std::wstring, Value>> Labels;
        };
        std::vector<Entry> Kept;
        for (WsItemInfo &Info : Found)
        {
            if (!TypeAllowed(Spec, Info))
                continue;
            ItemProperties Properties(Info);
            if (!Terms.empty() && !MatchesFilter(Terms, Properties, Info))
                continue;

            Entry Item;
            for (const WsSortKey &Key : Spec.Sort)
            {
                Value Read;
                Status = Properties.Get(Key.Property, &Read);
                if (FAILED(Status))
                    return Status;
                Item.Keys.push_back(std::move(Read));
            }
            if (Out->Grouped)
            {
                Value Read;
                Status = Properties.Get(Spec.GroupProperty, &Read);
                if (SUCCEEDED(Status))
                    Status = LabelValues(Spec, Read.Var, &Item.Labels);
                if (FAILED(Status))
                    return Status;
            }
            Item.Info = std::move(Info);
            Kept.push_back(std::move(Item));
        }

        /* Name order first, so equal sort keys keep a stable name order; folders lead item lists */
        const bool FoldersFirst = Types == WsQueryItems && !Out->Grouped;
        std::stable_sort(Kept.begin(), Kept.end(), [](const Entry &Left, const Entry &Right) {
            return StrCmpLogicalW(PathFindFileNameW(Left.Info.Path.c_str()), PathFindFileNameW(Right.Info.Path.c_str())) < 0;
        });
        std::stable_sort(Kept.begin(), Kept.end(), [&Spec, FoldersFirst](const Entry &Left, const Entry &Right) {
            if (FoldersFirst)
            {
                const bool LeftFolder = (Left.Info.Attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                const bool RightFolder = (Right.Info.Attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                if (LeftFolder != RightFolder)
                    return LeftFolder;
            }
            for (size_t Index = 0; Index < Spec.Sort.size(); Index++)
            {
                const int Order = CompareValues(Left.Keys[Index].Var, Right.Keys[Index].Var);
                if (Order != 0)
                    return Spec.Sort[Index].Ascending ? Order < 0 : Order > 0;
            }
            return false;
        });

        if (!Out->Grouped)
        {
            for (Entry &Item : Kept)
                Out->Items.push_back(std::move(Item.Info));
            return S_OK;
        }

        /* Items without a value go to one trailing group */
        Group Unspecified;
        Unspecified.Unspecified = true;
        Unspecified.Label = L"Unspecified";
        for (Entry &Item : Kept)
        {
            if (Item.Labels.empty())
            {
                Unspecified.Members.push_back(Item.Info);
                continue;
            }
            for (auto &Label : Item.Labels)
            {
                auto Where = std::find_if(Out->Groups.begin(), Out->Groups.end(), [&Label](const Group &Existing) {
                    return SameText(Existing.Label, Label.first);
                });
                if (Where == Out->Groups.end())
                {
                    Group Fresh;
                    Fresh.Label = Label.first;
                    Fresh.Key = std::move(Label.second);
                    Out->Groups.push_back(std::move(Fresh));
                    Where = Out->Groups.end() - 1;
                }
                Where->Members.push_back(Item.Info);
            }
        }

        bool Ascending = true;
        for (const WsSortKey &Key : Spec.Sort)
        {
            if (SameText(Key.Property, Spec.GroupProperty))
            {
                Ascending = Key.Ascending;
                break;
            }
        }
        std::stable_sort(Out->Groups.begin(), Out->Groups.end(), [Ascending](const Group &Left, const Group &Right) {
            int Order = CompareValues(Left.Key.Var, Right.Key.Var);
            if (Order == 0)
                Order = StrCmpLogicalW(Left.Label.c_str(), Right.Label.c_str());
            return Ascending ? Order < 0 : Order > 0;
        });
        if (!Unspecified.Members.empty())
            Out->Groups.push_back(std::move(Unspecified));
        return S_OK;
    }

    template <class T>
    VOID
    Window(
        _Inout_ std::vector<T> *Items,
        _In_ UINT32 Start,
        _In_ UINT32 Count)
    {
        if (Start >= Items->size())
        {
            Items->clear();
            return;
        }
        Items->erase(Items->begin(), Items->begin() + Start);
        if (Count < Items->size())
            Items->resize(Count);
    }

    HRESULT
    MakeFileList(
        _In_ const std::vector<WsItemInfo> &Infos,
        _Outptr_ WsFileList **Result)
    {
        std::vector<rt::ComPtr<ws::IStorageFile>> Files;
        for (const WsItemInfo &Info : Infos)
        {
            rt::ComPtr<ws::IStorageFile> File;
            const HRESULT Status = WsCreateStorageFile(Info, File.Put());
            if (FAILED(Status))
                return Status;
            Files.push_back(std::move(File));
        }
        return WsCreateFileList(Files, Result);
    }

    HRESULT
    MakeItem(
        _In_ const WsItemInfo &Info,
        _Outptr_ ws::IStorageItem **Item)
    {
        *Item = nullptr;
        if (Info.Attributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            rt::ComPtr<ws::IStorageFolder> Folder;
            const HRESULT Status = WsCreateStorageFolder(Info, Folder.Put());
            return FAILED(Status) ? Status : Folder->QueryInterface(__uuidof(ws::IStorageItem), reinterpret_cast<void **>(Item));
        }
        rt::ComPtr<ws::IStorageFile> File;
        const HRESULT Status = WsCreateStorageFile(Info, File.Put());
        return FAILED(Status) ? Status : File->QueryInterface(__uuidof(ws::IStorageItem), reinterpret_cast<void **>(Item));
    }

    HRESULT
    MakeItemList(
        _In_ const std::vector<WsItemInfo> &Infos,
        _Outptr_ WsItemList **Result)
    {
        std::vector<rt::ComPtr<ws::IStorageItem>> Items;
        for (const WsItemInfo &Info : Infos)
        {
            rt::ComPtr<ws::IStorageItem> Item;
            const HRESULT Status = MakeItem(Info, Item.Put());
            if (FAILED(Status))
                return Status;
            Items.push_back(std::move(Item));
        }
        return WsCreateItemList(Items, Result);
    }

    HRESULT
    NotSupported(
        _Outptr_result_maybenull_ void *Operation) noexcept
    {
        if (!Operation)
            return E_POINTER;
        *static_cast<void **>(Operation) = nullptr;
        return E_NOTIMPL;
    }

    /* A group of a grouped query, handed out as a folder holding its members */
    class GroupFolder final : public rt::Object<GroupFolder, ws::IStorageFolder, ws::IStorageItem>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.StorageFolder"; }

        GroupFolder(
            std::wstring Label,
            std::vector<WsItemInfo> Members) : m_Label(std::move(Label)), m_Members(std::move(Members))
        {
        }

        STDMETHODIMP
        CreateFileAsyncOverloadDefaultOptions(
            HSTRING Name,
            WsFileOperation **Operation) override
        {
            UNREFERENCED_PARAMETER(Name);
            return NotSupported(Operation);
        }

        STDMETHODIMP
        CreateFileAsync(
            HSTRING Name,
            ws::CreationCollisionOption Option,
            WsFileOperation **Operation) override
        {
            UNREFERENCED_PARAMETER(Name);
            UNREFERENCED_PARAMETER(Option);
            return NotSupported(Operation);
        }

        STDMETHODIMP
        CreateFolderAsyncOverloadDefaultOptions(
            HSTRING Name,
            WsFolderOperation **Operation) override
        {
            UNREFERENCED_PARAMETER(Name);
            return NotSupported(Operation);
        }

        STDMETHODIMP
        CreateFolderAsync(
            HSTRING Name,
            ws::CreationCollisionOption Option,
            WsFolderOperation **Operation) override
        {
            UNREFERENCED_PARAMETER(Name);
            UNREFERENCED_PARAMETER(Option);
            return NotSupported(Operation);
        }

        STDMETHODIMP
        GetFileAsync(
            HSTRING Name,
            WsFileOperation **Operation) override
        {
            rt::ComPtr<GroupFolder> Self(this);
            std::wstring Wanted(rt::View(Name));
            return WsRunOperation<WsFileOperation>([Self, Wanted](ws::IStorageFile **Result) -> HRESULT {
                const WsItemInfo *Member = Self->Find(Wanted);
                if (!Member || (Member->Attributes & FILE_ATTRIBUTE_DIRECTORY))
                    return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
                return WsCreateStorageFile(*Member, Result);
            }, Operation);
        }

        STDMETHODIMP
        GetFolderAsync(
            HSTRING Name,
            WsFolderOperation **Operation) override
        {
            UNREFERENCED_PARAMETER(Name);
            return WsRunOperation<WsFolderOperation>([](ws::IStorageFolder **) -> HRESULT {
                return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
            }, Operation);
        }

        STDMETHODIMP
        GetItemAsync(
            HSTRING Name,
            WsItemOperation **Operation) override
        {
            rt::ComPtr<GroupFolder> Self(this);
            std::wstring Wanted(rt::View(Name));
            return WsRunOperation<WsItemOperation>([Self, Wanted](ws::IStorageItem **Result) -> HRESULT {
                const WsItemInfo *Member = Self->Find(Wanted);
                if (!Member)
                    return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
                return MakeItem(*Member, Result);
            }, Operation);
        }

        STDMETHODIMP
        GetFilesAsyncOverloadDefaultOptionsStartAndCount(
            WsFileListOperation **Operation) override
        {
            rt::ComPtr<GroupFolder> Self(this);
            return WsRunOperation<WsFileListOperation>([Self](WsFileList **Result) -> HRESULT {
                try
                {
                    return MakeFileList(Self->m_Members, Result);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }, Operation);
        }

        STDMETHODIMP
        GetFoldersAsyncOverloadDefaultOptionsStartAndCount(
            WsFolderListOperation **Operation) override
        {
            return WsRunOperation<WsFolderListOperation>([](WsFolderList **Result) -> HRESULT {
                try
                {
                    return WsCreateFolderList({}, Result);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }, Operation);
        }

        STDMETHODIMP
        GetItemsAsyncOverloadDefaultStartAndCount(
            WsItemListOperation **Operation) override
        {
            rt::ComPtr<GroupFolder> Self(this);
            return WsRunOperation<WsItemListOperation>([Self](WsItemList **Result) -> HRESULT {
                try
                {
                    return MakeItemList(Self->m_Members, Result);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }, Operation);
        }

        STDMETHODIMP
        RenameAsyncOverloadDefaultOptions(
            HSTRING Name,
            wf::IAsyncAction **Operation) override
        {
            UNREFERENCED_PARAMETER(Name);
            return NotSupported(Operation);
        }

        STDMETHODIMP
        RenameAsync(
            HSTRING Name,
            ws::NameCollisionOption Option,
            wf::IAsyncAction **Operation) override
        {
            UNREFERENCED_PARAMETER(Name);
            UNREFERENCED_PARAMETER(Option);
            return NotSupported(Operation);
        }

        STDMETHODIMP
        DeleteAsyncOverloadDefaultOptions(
            wf::IAsyncAction **Operation) override
        {
            return NotSupported(Operation);
        }

        STDMETHODIMP
        DeleteAsync(
            ws::StorageDeleteOption Option,
            wf::IAsyncAction **Operation) override
        {
            UNREFERENCED_PARAMETER(Option);
            return NotSupported(Operation);
        }

        STDMETHODIMP
        GetBasicPropertiesAsync(
            WsPropertiesOperation **Operation) override
        {
            return NotSupported(Operation);
        }

        STDMETHODIMP
        get_Name(
            HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            return rt::MakeString(m_Label, Value);
        }

        STDMETHODIMP
        get_Path(
            HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return S_OK;
        }

        STDMETHODIMP
        get_Attributes(
            ws::FileAttributes *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = static_cast<ws::FileAttributes>(DirectoryAttribute);
            return S_OK;
        }

        STDMETHODIMP
        get_DateCreated(
            wf::DateTime *Value) override
        {
            if (!Value)
                return E_POINTER;
            Value->UniversalTime = 0;
            return S_OK;
        }

        STDMETHODIMP
        IsOfType(
            ws::StorageItemTypes Type,
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = static_cast<ULONG>(Type) == WsKindFolder;
            return S_OK;
        }

    private:
        const WsItemInfo *
        Find(
            _In_ const std::wstring &Name) const
        {
            for (const WsItemInfo &Member : m_Members)
            {
                if (SameText(PathFindFileNameW(Member.Path.c_str()), Name))
                    return &Member;
            }
            return nullptr;
        }

        std::wstring m_Label;
        std::vector<WsItemInfo> m_Members;
    };

    HRESULT
    MakeGroup(
        _In_ const Group &Source,
        _Outptr_ ws::IStorageFolder **Folder)
    {
        return rt::MakeAs<ws::IStorageFolder>(new (std::nothrow) GroupFolder(Source.Label, Source.Members), Folder);
    }

    HRESULT
    MakeFolderList(
        _In_ QueryOutput &Output,
        _In_ UINT32 Start,
        _In_ UINT32 Count,
        _Outptr_ WsFolderList **Result)
    {
        std::vector<rt::ComPtr<ws::IStorageFolder>> Folders;
        HRESULT Status = S_OK;

        if (Output.Grouped)
        {
            Window(&Output.Groups, Start, Count);
            for (const Group &Source : Output.Groups)
            {
                rt::ComPtr<ws::IStorageFolder> Folder;
                Status = MakeGroup(Source, Folder.Put());
                if (FAILED(Status))
                    return Status;
                Folders.push_back(std::move(Folder));
            }
            return WsCreateFolderList(Folders, Result);
        }

        Window(&Output.Items, Start, Count);
        for (const WsItemInfo &Info : Output.Items)
        {
            rt::ComPtr<ws::IStorageFolder> Folder;
            Status = WsCreateStorageFolder(Info, Folder.Put());
            if (FAILED(Status))
                return Status;
            Folders.push_back(std::move(Folder));
        }
        return WsCreateFolderList(Folders, Result);
    }

    HRESULT
    MakeMixedList(
        _In_ QueryOutput &Output,
        _In_ UINT32 Start,
        _In_ UINT32 Count,
        _Outptr_ WsItemList **Result)
    {
        if (!Output.Grouped)
        {
            Window(&Output.Items, Start, Count);
            return MakeItemList(Output.Items, Result);
        }

        Window(&Output.Groups, Start, Count);
        std::vector<rt::ComPtr<ws::IStorageItem>> Items;
        for (const Group &Source : Output.Groups)
        {
            rt::ComPtr<ws::IStorageFolder> Folder;
            rt::ComPtr<ws::IStorageItem> Item;
            HRESULT Status = MakeGroup(Source, Folder.Put());
            if (SUCCEEDED(Status))
                Status = Folder->QueryInterface(__uuidof(ws::IStorageItem), Item.PutVoid());
            if (FAILED(Status))
                return Status;
            Items.push_back(std::move(Item));
        }
        return WsCreateItemList(Items, Result);
    }

    /* Converts a boxed value handed to FindStartIndexAsync */
    HRESULT
    UnboxValue(
        _In_ wf::IPropertyValue *Boxed,
        _Out_ Value *Out)
    {
        wf::PropertyType Type = wf::PropertyType_Empty;
        HRESULT Status = Boxed->get_Type(&Type);
        if (FAILED(Status))
            return Status;

        switch (Type)
        {
            case wf::PropertyType_String:
            {
                rt::String Text;
                Status = Boxed->GetString(Text.Put());
                return FAILED(Status) ? Status : Out->SetText(rt::View(Text.Get()));
            }
            case wf::PropertyType_UInt8:
            case wf::PropertyType_UInt16:
            case wf::PropertyType_UInt32:
            case wf::PropertyType_UInt64:
            {
                UINT64 Number = 0;
                Status = Boxed->GetUInt64(&Number);
                if (SUCCEEDED(Status))
                    Out->SetNumber(Number);
                return Status;
            }
            case wf::PropertyType_Int16:
            case wf::PropertyType_Int32:
            case wf::PropertyType_Int64:
            {
                INT64 Number = 0;
                Status = Boxed->GetInt64(&Number);
                if (SUCCEEDED(Status))
                {
                    PropVariantClear(&Out->Var);
                    Out->Var.vt = VT_I8;
                    Out->Var.hVal.QuadPart = Number;
                }
                return Status;
            }
            case wf::PropertyType_Single:
            case wf::PropertyType_Double:
            {
                DOUBLE Number = 0;
                Status = Boxed->GetDouble(&Number);
                if (SUCCEEDED(Status))
                {
                    PropVariantClear(&Out->Var);
                    Out->Var.vt = VT_R8;
                    Out->Var.dblVal = Number;
                }
                return Status;
            }
            case wf::PropertyType_Boolean:
            {
                boolean Flag = FALSE;
                Status = Boxed->GetBoolean(&Flag);
                if (SUCCEEDED(Status))
                {
                    PropVariantClear(&Out->Var);
                    Out->Var.vt = VT_BOOL;
                    Out->Var.boolVal = Flag ? VARIANT_TRUE : VARIANT_FALSE;
                }
                return Status;
            }
            case wf::PropertyType_DateTime:
            {
                wf::DateTime Time = {};
                Status = Boxed->GetDateTime(&Time);
                if (SUCCEEDED(Status))
                {
                    FILETIME File;
                    File.dwLowDateTime = static_cast<DWORD>(Time.UniversalTime);
                    File.dwHighDateTime = static_cast<DWORD>(static_cast<UINT64>(Time.UniversalTime) >> 32);
                    Out->SetTime(File);
                }
                return Status;
            }
            default:
                return E_INVALIDARG;
        }
    }

    /* Change notifications on the queried folder, armed while ContentsChanged has handlers */
    struct ChangeWatch
    {
        HANDLE Change = INVALID_HANDLE_VALUE;
        PTP_WAIT Wait = nullptr;
        rt::ComPtr<IWeakReference> Owner;
        std::atomic<bool> Stopping{ false };
    };

    VOID
    CALLBACK
    ChangeSeen(
        _Inout_ PTP_CALLBACK_INSTANCE Instance,
        _Inout_opt_ PVOID Context,
        _Inout_ PTP_WAIT Wait,
        _In_ TP_WAIT_RESULT Result)
    {
        ChangeWatch *Watch = static_cast<ChangeWatch *>(Context);

        UNREFERENCED_PARAMETER(Instance);
        UNREFERENCED_PARAMETER(Result);
        if (Watch->Stopping.load())
            return;

        rt::ComPtr<IWsQueryNotify> Owner;
        if (SUCCEEDED(Watch->Owner->Resolve(__uuidof(IWsQueryNotify), reinterpret_cast<IInspectable **>(Owner.PutVoid()))) && Owner)
            Owner->ContentsChanged();

        if (!Watch->Stopping.load() && FindNextChangeNotification(Watch->Change))
            SetThreadpoolWait(Wait, Watch->Change, nullptr);
    }

    HRESULT
    StartWatch(
        _In_ const std::wstring &Root,
        _In_ bool Deep,
        _In_ IWeakReference *Owner,
        _Outptr_ ChangeWatch **Created)
    {
        *Created = nullptr;
        std::unique_ptr<ChangeWatch> Watch(new (std::nothrow) ChangeWatch());
        if (!Watch)
            return E_OUTOFMEMORY;

        const DWORD Filter = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_ATTRIBUTES |
                             FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE;
        Watch->Change = FindFirstChangeNotificationW(Root.c_str(), Deep, Filter);
        if (Watch->Change == INVALID_HANDLE_VALUE)
            return HRESULT_FROM_WIN32(GetLastError());
        Watch->Wait = CreateThreadpoolWait(ChangeSeen, Watch.get(), nullptr);
        if (!Watch->Wait)
        {
            const HRESULT Status = HRESULT_FROM_WIN32(GetLastError());
            FindCloseChangeNotification(Watch->Change);
            return Status;
        }
        Watch->Owner = Owner;
        SetThreadpoolWait(Watch->Wait, Watch->Change, nullptr);
        *Created = Watch.release();
        return S_OK;
    }

    /* Tears a watch down on a pool thread, so a handler that removes itself does not wait on its own callback */
    VOID
    StopWatch(
        _In_opt_ ChangeWatch *Watch)
    {
        if (!Watch)
            return;
        Watch->Stopping.store(true);
        const HRESULT Status = WsQueue([Watch]() {
            for (int Round = 0; Round < 2; Round++)
            {
                SetThreadpoolWait(Watch->Wait, nullptr, nullptr);
                WaitForThreadpoolWaitCallbacks(Watch->Wait, TRUE);
            }
            CloseThreadpoolWait(Watch->Wait);
            FindCloseChangeNotification(Watch->Change);
            delete Watch;
        });
        if (FAILED(Status))
            SetThreadpoolWait(Watch->Wait, nullptr, nullptr);
    }

    /* The map GetMatchingPropertiesWithRanges hands out; nothing fills it without indexer hit data */
    class TextRangeMap final : public rt::Object<TextRangeMap, WsTextRangeMap, wfc::IIterable<WsTextRangePair *>>
    {
        using State = rt::MapState<HSTRING, wfc::TextRangeList *>;

    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IMap`2<String, Windows.Foundation.Collections.IVectorView`1<Windows.Data.Text.TextSegment>>"; }

        TextRangeMap() : m_State(std::make_shared<State>(true))
        {
        }

        STDMETHODIMP
        Lookup(
            HSTRING Key,
            wfc::TextRangeList **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            std::scoped_lock Lock(m_State->Lock);
            auto *Found = m_State->Table.Find(Key);
            return Found ? Found->Entry.Value.CopyOut(Value) : E_BOUNDS;
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            std::scoped_lock Lock(m_State->Lock);
            *Size = m_State->Table.Size();
            return S_OK;
        }

        STDMETHODIMP
        HasKey(
            HSTRING Key,
            boolean *Found) override
        {
            if (!Found)
                return E_POINTER;
            std::scoped_lock Lock(m_State->Lock);
            *Found = m_State->Table.Find(Key) != nullptr;
            return S_OK;
        }

        STDMETHODIMP
        GetView(
            wfc::IMapView<HSTRING, wfc::TextRangeList *> **View) override
        {
            try
            {
                return rt::MakeAs<wfc::IMapView<HSTRING, wfc::TextRangeList *>>(new (std::nothrow) rt::MapView<HSTRING, wfc::TextRangeList *>(m_State),
                                                                               View);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        Insert(
            HSTRING Key,
            wfc::TextRangeList *Value,
            boolean *Replaced) override
        {
            if (!Replaced)
                return E_POINTER;
            *Replaced = FALSE;
            try
            {
                std::scoped_lock Lock(m_State->Lock);
                auto *Existing = m_State->Table.Find(Key);
                if (Existing)
                {
                    HRESULT Status = Existing->Entry.Value.Store(Value, m_State->Agile);
                    if (FAILED(Status))
                        return Status;
                    *Replaced = TRUE;
                }
                else
                {
                    rt::MapEntry<HSTRING, wfc::TextRangeList *> Entry;
                    HRESULT Status = rt::Abi<HSTRING>::Store(Key, Entry.Key);
                    if (SUCCEEDED(Status))
                        Status = Entry.Value.Store(Value, m_State->Agile);
                    if (SUCCEEDED(Status))
                        Status = m_State->Table.Add(std::move(Entry));
                    if (FAILED(Status))
                        return Status;
                }
                m_State->Version++;
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        STDMETHODIMP
        Remove(
            HSTRING Key) override
        {
            std::scoped_lock Lock(m_State->Lock);
            if (!m_State->Table.Erase(Key))
                return E_BOUNDS;
            m_State->Version++;
            return S_OK;
        }

        STDMETHODIMP
        Clear() override
        {
            std::scoped_lock Lock(m_State->Lock);
            m_State->Table.Reset();
            m_State->Version++;
            return S_OK;
        }

        STDMETHODIMP
        First(
            wfc::IIterator<WsTextRangePair *> **Iterator) override
        {
            try
            {
                return rt::MakeAs<wfc::IIterator<WsTextRangePair *>>(
                    new (std::nothrow) rt::MapIterator<HSTRING, wfc::TextRangeList *>(rt::MapCursor<HSTRING, wfc::TextRangeList *>(m_State)), Iterator);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

    private:
        std::shared_ptr<State> m_State;
    };

    /*
     * State and IStorageQueryResultBase of the three query result classes. The options live as the
     * SaveToString text, and each request runs the query again over the folder.
     */
    template <class Derived, class... Interfaces>
    class QueryResult : public rt::Object<Derived, Interfaces..., wsse::IStorageQueryResultBase, rt::Cloaked<IWsQueryNotify>>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;

        HRESULT
        Initialize(
            _In_ ws::IStorageFolder *Folder,
            _In_ const std::wstring &Root,
            _In_ ULONG Types,
            _In_ HSTRING Saved)
        {
            m_Root = Root;
            m_Types = Types;
            HRESULT Status = m_Folder.Set(Folder);
            return FAILED(Status) ? Status : m_Saved.Duplicate(Saved);
        }

        ~QueryResult()
        {
            StopWatch(m_Watch);
        }

        STDMETHODIMP
        GetItemCountAsync(
            WsCountOperation **Operation) override
        {
            rt::ComPtr<Derived> Self(static_cast<Derived *>(this));
            return WsRunOperation<WsCountOperation>([Self](UINT32 *Result) -> HRESULT {
                try
                {
                    QueryOutput Output;
                    const HRESULT Status = Self->Run(&Output);
                    if (FAILED(Status))
                        return Status;
                    *Result = static_cast<UINT32>(Output.Grouped ? Output.Groups.size() : Output.Items.size());
                    return S_OK;
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }, Operation);
        }

        STDMETHODIMP
        get_Folder(
            ws::IStorageFolder **Container) override
        {
            if (!Container)
                return E_POINTER;
            *Container = nullptr;
            if (!m_Folder)
                return E_INVALIDARG;
            return m_Folder.Get(Container);
        }

        /* The first handler starts watching the folder; the last one to go stops it */
        STDMETHODIMP
        add_ContentsChanged(
            wsse::QueryChangedHandler *Handler,
            EventRegistrationToken *Token) override
        {
            std::scoped_lock Lock(m_WatchLock);
            const bool First = m_Contents.Empty();
            HRESULT Status = m_Contents.Add(Handler, Token);
            if (FAILED(Status) || !First || m_Watch)
                return Status;

            rt::ComPtr<IWeakReference> Self;
            Status = this->GetWeakReference(Self.Put());
            if (SUCCEEDED(Status))
            {
                std::wstring Root;
                ULONG Types;
                rt::String Saved;
                WsQuerySpec Spec;
                Snapshot(&Root, &Types, &Saved);
                const bool Deep = SUCCEEDED(WsDecodeQueryOptions(Saved.Get(), &Spec)) && Spec.FolderDepth == wsse::FolderDepth_Deep;
                Status = StartWatch(Root, Deep, Self.Get(), &m_Watch);
            }
            if (FAILED(Status))
                m_Contents.Remove(*Token);
            return WsConvertFileError(Status);
        }

        STDMETHODIMP
        remove_ContentsChanged(
            EventRegistrationToken Token) override
        {
            std::scoped_lock Lock(m_WatchLock);
            HRESULT Status = m_Contents.Remove(Token);
            if (SUCCEEDED(Status) && m_Contents.Empty())
            {
                StopWatch(m_Watch);
                m_Watch = nullptr;
            }
            return Status;
        }

        STDMETHODIMP
        add_OptionsChanged(
            wsse::QueryChangedHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return WsConvertFileError(m_Options.Add(Handler, Token));
        }

        STDMETHODIMP
        remove_OptionsChanged(
            EventRegistrationToken Token) override
        {
            return m_Options.Remove(Token);
        }

        /* A storage item gives its own position; a boxed value the first item at or past it in the first sort column */
        STDMETHODIMP
        FindStartIndexAsync(
            IInspectable *Wanted,
            WsCountOperation **Operation) override
        {
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (!Wanted)
                return E_INVALIDARG;

            rt::ComPtr<Derived> Self(static_cast<Derived *>(this));
            rt::ComPtr<ws::IStorageItem> Item;
            if (SUCCEEDED(Wanted->QueryInterface(__uuidof(ws::IStorageItem), Item.PutVoid())))
            {
                std::wstring Path;
                rt::String Name;
                WsGetItemPath(Item.Get(), &Path);
                Item->get_Name(Name.Put());
                std::wstring Label(rt::View(Name.Get()));
                return WsRunOperation<WsCountOperation>([Self, Path, Label](UINT32 *Result) -> HRESULT {
                    try
                    {
                        QueryOutput Output;
                        const HRESULT Status = Self->Run(&Output);
                        if (FAILED(Status))
                            return Status;
                        *Result = FindItem(Output, Path, Label);
                        return S_OK;
                    }
                    catch (...)
                    {
                        return E_OUTOFMEMORY;
                    }
                }, Operation);
            }

            rt::ComPtr<wf::IPropertyValue> Boxed;
            HRESULT Status = Wanted->QueryInterface(__uuidof(wf::IPropertyValue), Boxed.PutVoid());
            if (FAILED(Status))
                return E_INVALIDARG;
            auto Target = std::make_shared<Value>();
            Status = UnboxValue(Boxed.Get(), Target.get());
            if (FAILED(Status))
                return WsConvertFileError(Status);

            return WsRunOperation<WsCountOperation>([Self, Target](UINT32 *Result) -> HRESULT {
                try
                {
                    return Self->FindValue(Target->Var, Result);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }, Operation);
        }

        STDMETHODIMP
        GetCurrentQueryOptions(
            wsse::IQueryOptions **Options) override
        {
            if (!Options)
                return E_POINTER;
            *Options = nullptr;
            rt::String Saved;
            {
                std::scoped_lock Lock(m_Lock);
                HRESULT Status = Saved.Duplicate(m_Saved.Get());
                if (FAILED(Status))
                    return Status;
            }
            return WsConvertFileError(WsLoadQueryOptions(Saved.Get(), Options));
        }

        STDMETHODIMP
        ApplyNewQueryOptions(
            wsse::IQueryOptions *Options) override
        {
            if (!Options)
                return E_POINTER;
            rt::String Saved;
            HRESULT Status = Options->SaveToString(Saved.Put());
            if (FAILED(Status))
                return WsConvertFileError(Status);
            {
                std::scoped_lock Lock(m_Lock);
                std::swap(m_Saved, Saved);
            }
            m_Options.Invoke(static_cast<wsse::IStorageQueryResultBase *>(this), static_cast<IInspectable *>(nullptr));
            return S_OK;
        }

        STDMETHODIMP
        ContentsChanged() override
        {
            m_Contents.Invoke(static_cast<wsse::IStorageQueryResultBase *>(this), static_cast<IInspectable *>(nullptr));
            return S_OK;
        }

        /* Runs the query with the options as they are now */
        HRESULT
        Run(
            _Out_ QueryOutput *Output)
        {
            std::wstring Root;
            ULONG Types;
            rt::String Saved;
            WsQuerySpec Spec;

            Snapshot(&Root, &Types, &Saved);
            const HRESULT Status = WsDecodeQueryOptions(Saved.Get(), &Spec);
            if (FAILED(Status))
                return Status;
            return Collect(Root, Types, Spec, Output);
        }

    private:
        VOID
        Snapshot(
            _Out_ std::wstring *Root,
            _Out_ ULONG *Types,
            _Out_ rt::String *Saved)
        {
            std::scoped_lock Lock(m_Lock);
            *Root = m_Root;
            *Types = m_Types;
            Saved->Duplicate(m_Saved.Get());
        }

        static UINT32
        FindItem(
            _In_ const QueryOutput &Output,
            _In_ const std::wstring &Path,
            _In_ const std::wstring &Label)
        {
            if (Output.Grouped)
            {
                for (size_t Index = 0; Index < Output.Groups.size(); Index++)
                {
                    if (SameText(Output.Groups[Index].Label, Label))
                        return static_cast<UINT32>(Index);
                }
                return NoIndex;
            }
            for (size_t Index = 0; Index < Output.Items.size(); Index++)
            {
                if (!Path.empty() && SameText(Output.Items[Index].Path, Path))
                    return static_cast<UINT32>(Index);
            }
            return NoIndex;
        }

        HRESULT
        FindValue(
            _In_ const PROPVARIANT &Target,
            _Out_ UINT32 *Result)
        {
            std::wstring Root;
            ULONG Types;
            rt::String Saved;
            WsQuerySpec Spec;

            *Result = NoIndex;
            Snapshot(&Root, &Types, &Saved);
            HRESULT Status = WsDecodeQueryOptions(Saved.Get(), &Spec);
            if (FAILED(Status))
                return Status;

            QueryOutput Output;
            Status = Collect(Root, Types, Spec, &Output);
            if (FAILED(Status))
                return Status;

            const std::wstring Column = Spec.Sort.empty() ? L"System.ItemNameDisplay" : Spec.Sort[0].Property;
            const bool Ascending = Spec.Sort.empty() || Spec.Sort[0].Ascending;
            if (Output.Grouped)
            {
                for (size_t Index = 0; Index < Output.Groups.size(); Index++)
                {
                    const int Order = CompareValues(Output.Groups[Index].Key.Var, Target);
                    if (Ascending ? Order >= 0 : Order <= 0)
                    {
                        *Result = static_cast<UINT32>(Index);
                        break;
                    }
                }
                return S_OK;
            }

            for (size_t Index = 0; Index < Output.Items.size(); Index++)
            {
                ItemProperties Properties(Output.Items[Index]);
                Value Read;
                Status = Properties.Get(Column, &Read);
                if (FAILED(Status))
                    return Status;
                const int Order = CompareValues(Read.Var, Target);
                if (Ascending ? Order >= 0 : Order <= 0)
                {
                    *Result = static_cast<UINT32>(Index);
                    break;
                }
            }
            return S_OK;
        }

        WsAgile<ws::IStorageFolder> m_Folder;
        std::mutex m_Lock;
        std::wstring m_Root;
        ULONG m_Types = 0;
        rt::String m_Saved;
        rt::EventSource<wsse::QueryChangedHandler> m_Contents{ rt::EventWrap::GlobalTable };
        rt::EventSource<wsse::QueryChangedHandler> m_Options{ rt::EventWrap::GlobalTable };
        std::mutex m_WatchLock;
        ChangeWatch *m_Watch = nullptr;
    };

    class FileQueryResult final : public QueryResult<FileQueryResult, wsse::IStorageFileQueryResult, wsse::IStorageFileQueryResult2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Search.StorageFileQueryResult"; }

        STDMETHODIMP
        GetFilesAsync(
            UINT32 Start,
            UINT32 Count,
            WsFileListOperation **Operation) override
        {
            rt::ComPtr<FileQueryResult> Self(this);
            return WsRunOperation<WsFileListOperation>([Self, Start, Count](WsFileList **Result) -> HRESULT {
                try
                {
                    QueryOutput Output;
                    const HRESULT Status = Self->Run(&Output);
                    if (FAILED(Status))
                        return Status;
                    Window(&Output.Items, Start, Count);
                    return MakeFileList(Output.Items, Result);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }, Operation);
        }

        STDMETHODIMP
        GetFilesAsyncDefaultStartAndCount(
            WsFileListOperation **Operation) override
        {
            return GetFilesAsync(0, UINT32_MAX, Operation);
        }

        /* Hit ranges come from the indexer's query property hits; with no indexer the map is empty */
        STDMETHODIMP
        GetMatchingPropertiesWithRanges(
            ws::IStorageFile *File,
            WsTextRangeMap **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            if (!File)
                return E_INVALIDARG;
            return rt::MakeAs<WsTextRangeMap>(new (std::nothrow) TextRangeMap(), Result);
        }
    };

    class FolderQueryResult final : public QueryResult<FolderQueryResult, wsse::IStorageFolderQueryResult>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Search.StorageFolderQueryResult"; }

        STDMETHODIMP
        GetFoldersAsync(
            UINT32 Start,
            UINT32 Count,
            WsFolderListOperation **Operation) override
        {
            rt::ComPtr<FolderQueryResult> Self(this);
            return WsRunOperation<WsFolderListOperation>([Self, Start, Count](WsFolderList **Result) -> HRESULT {
                try
                {
                    QueryOutput Output;
                    const HRESULT Status = Self->Run(&Output);
                    return FAILED(Status) ? Status : MakeFolderList(Output, Start, Count, Result);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }, Operation);
        }

        STDMETHODIMP
        GetFoldersAsyncDefaultStartAndCount(
            WsFolderListOperation **Operation) override
        {
            return GetFoldersAsync(0, UINT32_MAX, Operation);
        }
    };

    class ItemQueryResult final : public QueryResult<ItemQueryResult, wsse::IStorageItemQueryResult>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Search.StorageItemQueryResult"; }

        STDMETHODIMP
        GetItemsAsync(
            UINT32 Start,
            UINT32 Count,
            WsItemListOperation **Operation) override
        {
            rt::ComPtr<ItemQueryResult> Self(this);
            return WsRunOperation<WsItemListOperation>([Self, Start, Count](WsItemList **Result) -> HRESULT {
                try
                {
                    QueryOutput Output;
                    const HRESULT Status = Self->Run(&Output);
                    return FAILED(Status) ? Status : MakeMixedList(Output, Start, Count, Result);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }, Operation);
        }

        STDMETHODIMP
        GetItemsAsyncDefaultStartAndCount(
            WsItemListOperation **Operation) override
        {
            return GetItemsAsync(0, UINT32_MAX, Operation);
        }
    };

    template <class Result, class Interface>
    HRESULT
    MakeResult(
        _In_ ws::IStorageFolder *Folder,
        _In_ const std::wstring &Path,
        _In_ ULONG Types,
        _In_ HSTRING Saved,
        _Outptr_ IInspectable **Out)
    {
        rt::ComPtr<Result> Created = rt::Make<Result>();
        if (!Created)
            return E_OUTOFMEMORY;
        HRESULT Status = Created->Initialize(Folder, Path, Types, Saved);
        if (FAILED(Status))
            return Status;
        Interface *Typed = Created.Get();
        Typed->AddRef();
        *Out = Typed;
        return S_OK;
    }

    /* Queries take the options as their saved text, so later changes to the options object do not reach them */
    HRESULT
    CreateResult(
        _In_ ws::IStorageFolder *Folder,
        _In_ const std::wstring &Path,
        _In_ ULONG Types,
        _In_ wsse::IQueryOptions *Options,
        _Outptr_ IInspectable **Out)
    {
        rt::String Saved;
        HRESULT Status = Options->SaveToString(Saved.Put());
        if (FAILED(Status))
            return Status;

        try
        {
            if (Types == WsQueryFiles)
                return MakeResult<FileQueryResult, wsse::IStorageFileQueryResult>(Folder, Path, Types, Saved.Get(), Out);
            if (Types == WsQueryFolders)
                return MakeResult<FolderQueryResult, wsse::IStorageFolderQueryResult>(Folder, Path, Types, Saved.Get(), Out);
            return MakeResult<ItemQueryResult, wsse::IStorageItemQueryResult>(Folder, Path, Types, Saved.Get(), Out);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }

    /* Bits a CommonFileQuery or CommonFolderQuery asks of the folder; E_INVALIDARG for an unknown value */
    HRESULT
    FileQueryRequest(
        _In_ ULONG Query,
        _Out_ ULONG *Request)
    {
        switch (Query)
        {
            case wsse::CommonFileQuery_DefaultQuery:
                *Request = 0;
                return S_OK;
            case wsse::CommonFileQuery_OrderByName:
            case wsse::CommonFileQuery_OrderBySearchRank:
                *Request = RequestDeep;
                return S_OK;
            case wsse::CommonFileQuery_OrderByTitle:
            case wsse::CommonFileQuery_OrderByMusicProperties:
            case wsse::CommonFileQuery_OrderByDate:
                *Request = RequestDeep | RequestShape;
                return S_OK;
            default:
                *Request = 0;
                RoOriginateError(E_INVALIDARG, nullptr);
                return E_INVALIDARG;
        }
    }

    HRESULT
    FolderQueryRequest(
        _In_ ULONG Query,
        _Out_ ULONG *Request)
    {
        *Request = 0;
        if (Query == wsse::CommonFolderQuery_DefaultQuery)
            return S_OK;
        if (Query >= wsse::CommonFolderQuery_GroupByYear && Query <= wsse::CommonFolderQuery_GroupByType)
        {
            *Request = RequestDeep | RequestShape;
            return S_OK;
        }
        RoOriginateError(E_INVALIDARG, nullptr);
        return E_INVALIDARG;
    }

    /*
     * Whether a plain file system folder serves a request. Shapes beyond name, rank, date modified
     * and size need an indexed folder, and nothing is indexed here; Deep and filters are always served.
     */
    bool
    FolderServes(
        _In_ ULONG Request)
    {
        return !(Request & RequestShape);
    }

    bool
    SameKey(
        _In_ const PROPERTYKEY &Left,
        _In_ const PROPERTYKEY &Right)
    {
        return IsEqualGUID(Left.fmtid, Right.fmtid) && Left.pid == Right.pid;
    }

    /* Grouping, or sorting on anything but name, rank, date modified and size */
    HRESULT
    IsAdvancedShape(
        _In_ wsse::IQueryOptions *Options,
        _Out_ bool *Advanced)
    {
        static const PCWSTR Plain[] = { L"System.ItemNameDisplay", L"System.Search.Rank", L"System.DateModified", L"System.Size" };
        rt::String Group;

        *Advanced = false;
        HRESULT Status = Options->get_GroupPropertyName(Group.Put());
        if (FAILED(Status))
            return Status;
        if (!Group.Empty())
        {
            *Advanced = true;
            return S_OK;
        }

        rt::ComPtr<wfc::IVector<wsse::SortEntry>> Sort;
        UINT32 Count = 0;
        if (FAILED(Options->get_SortOrder(Sort.Put())) || FAILED(Sort->get_Size(&Count)))
            return S_OK;
        for (UINT32 Index = 0; Index < Count && !*Advanced; Index++)
        {
            wsse::SortEntry Entry = {};
            PROPERTYKEY Key;
            if (FAILED(Sort->GetAt(Index, &Entry)))
                break;
            Status = PSGetPropertyKeyFromName(WindowsGetStringRawBuffer(Entry.PropertyName, nullptr), &Key);
            WindowsDeleteString(Entry.PropertyName);
            if (FAILED(Status))
                break;

            bool Known = false;
            for (PCWSTR Name : Plain)
            {
                PROPERTYKEY Allowed;
                if (SUCCEEDED(PSGetPropertyKeyFromName(Name, &Allowed)) && SameKey(Key, Allowed))
                    Known = true;
            }
            *Advanced = !Known;
        }
        return S_OK;
    }
}

HRESULT
WsCreateQueryWithOptions(
    _In_ ws::IStorageFolder *Folder,
    _In_ const std::wstring &Path,
    _In_ ULONG Types,
    _In_opt_ IInspectable *Options,
    _Outptr_ IInspectable **Result) noexcept
{
    if (!Result)
        return E_POINTER;
    *Result = nullptr;
    if (!Options)
    {
        RoOriginateError(E_POINTER, nullptr);
        return E_POINTER;
    }

    rt::ComPtr<wsse::IQueryOptions> Typed;
    HRESULT Status = Options->QueryInterface(__uuidof(wsse::IQueryOptions), Typed.PutVoid());
    if (SUCCEEDED(Status))
        Status = CreateResult(Folder, Path, Types, Typed.Get(), Result);
    return WsConvertFileError(Status);
}

HRESULT
WsCreateCommonFileQuery(
    _In_ ws::IStorageFolder *Folder,
    _In_ const std::wstring &Path,
    _In_ ULONG Types,
    _In_ ULONG Query,
    _Outptr_ IInspectable **Result) noexcept
{
    if (!Result)
        return E_POINTER;
    *Result = nullptr;

    rt::ComPtr<wsse::IQueryOptions> Options;
    HRESULT Status = WsCreateFileQueryOptions(Query, nullptr, Options.Put());
    if (SUCCEEDED(Status))
        Status = CreateResult(Folder, Path, Types, Options.Get(), Result);
    return WsConvertFileError(Status);
}

HRESULT
WsCreateCommonFolderQuery(
    _In_ ws::IStorageFolder *Folder,
    _In_ const std::wstring &Path,
    _In_ ULONG Query,
    _Outptr_ IInspectable **Result) noexcept
{
    if (!Result)
        return E_POINTER;
    *Result = nullptr;

    rt::ComPtr<wsse::IQueryOptions> Options;
    HRESULT Status = WsCreateFolderQueryOptions(Query, Options.Put());
    if (SUCCEEDED(Status))
        Status = CreateResult(Folder, Path, WsQueryFolders, Options.Get(), Result);
    return WsConvertFileError(Status);
}

HRESULT
WsGetCommonFiles(
    _In_ ws::IStorageFolder *Folder,
    _In_ const std::wstring &Path,
    _In_ ULONG Query,
    _In_ UINT32 Start,
    _In_ UINT32 Count,
    _Outptr_ WsFileListOperation **Operation) noexcept
{
    boolean Supported = FALSE;
    rt::ComPtr<IInspectable> Created;

    if (!Operation)
        return E_POINTER;
    *Operation = nullptr;
    HRESULT Status = WsCheckCommonFileQuery(Query, &Supported);
    if (FAILED(Status))
        return Status;
    if (!Supported)
        return WsReportError(E_INVALIDARG, L"query");

    Status = WsCreateCommonFileQuery(Folder, Path, WsQueryFiles, Query, Created.Put());
    if (FAILED(Status))
        return Status;
    rt::ComPtr<wsse::IStorageFileQueryResult> Files;
    Status = Created->QueryInterface(__uuidof(wsse::IStorageFileQueryResult), Files.PutVoid());
    return FAILED(Status) ? Status : Files->GetFilesAsync(Start, Count, Operation);
}

HRESULT
WsGetCommonFolders(
    _In_ ws::IStorageFolder *Folder,
    _In_ const std::wstring &Path,
    _In_ ULONG Query,
    _In_ UINT32 Start,
    _In_ UINT32 Count,
    _Outptr_ WsFolderListOperation **Operation) noexcept
{
    boolean Supported = FALSE;
    rt::ComPtr<IInspectable> Created;

    if (!Operation)
        return E_POINTER;
    *Operation = nullptr;
    HRESULT Status = WsCheckCommonFolderQuery(Query, &Supported);
    if (FAILED(Status))
        return Status;
    if (!Supported)
        return WsReportError(E_INVALIDARG, L"query");

    Status = WsCreateCommonFolderQuery(Folder, Path, Query, Created.Put());
    if (FAILED(Status))
        return Status;
    rt::ComPtr<wsse::IStorageFolderQueryResult> Folders;
    Status = Created->QueryInterface(__uuidof(wsse::IStorageFolderQueryResult), Folders.PutVoid());
    return FAILED(Status) ? Status : Folders->GetFoldersAsync(Start, Count, Operation);
}

HRESULT
WsCheckQueryOptions(
    _In_opt_ IInspectable *Options,
    _Out_ boolean *Supported) noexcept
{
    if (!Supported)
        return E_POINTER;
    *Supported = FALSE;
    if (!Options)
    {
        RoOriginateError(E_POINTER, nullptr);
        return E_POINTER;
    }

    rt::ComPtr<wsse::IQueryOptions> Typed;
    HRESULT Status = Options->QueryInterface(__uuidof(wsse::IQueryOptions), Typed.PutVoid());
    if (FAILED(Status))
        return Status;

    ULONG Request = 0;
    wsse::FolderDepth Depth = wsse::FolderDepth_Shallow;
    Status = Typed->get_FolderDepth(&Depth);
    if (FAILED(Status))
        return WsConvertFileError(Status);
    if (Depth == wsse::FolderDepth_Deep)
        Request |= RequestDeep;

    rt::String User;
    rt::String Application;
    Status = Typed->get_UserSearchFilter(User.Put());
    if (SUCCEEDED(Status))
        Status = Typed->get_ApplicationSearchFilter(Application.Put());
    if (FAILED(Status))
        return WsConvertFileError(Status);
    if (!User.Empty() || !Application.Empty())
        Request |= RequestFilter;

    bool Advanced = false;
    Status = IsAdvancedShape(Typed.Get(), &Advanced);
    if (FAILED(Status))
        return WsConvertFileError(Status);
    if (Advanced)
        Request |= RequestShape;

    *Supported = FolderServes(Request);
    return S_OK;
}

HRESULT
WsCheckCommonFileQuery(
    _In_ ULONG Query,
    _Out_ boolean *Supported) noexcept
{
    ULONG Request;

    if (!Supported)
        return E_POINTER;
    *Supported = TRUE;
    const HRESULT Status = FileQueryRequest(Query, &Request);
    if (FAILED(Status))
        return Status;
    *Supported = FolderServes(Request);
    return S_OK;
}

HRESULT
WsCheckCommonFolderQuery(
    _In_ ULONG Query,
    _Out_ boolean *Supported) noexcept
{
    ULONG Request;

    if (!Supported)
        return E_POINTER;
    *Supported = TRUE;
    const HRESULT Status = FolderQueryRequest(Query, &Request);
    if (FAILED(Status))
        return Status;
    *Supported = FolderServes(Request);
    return S_OK;
}

/* Only a fast, indexed location reads as indexed; there is no indexer here */
HRESULT
WsGetIndexedState(
    _Outptr_ IInspectable **Operation) noexcept
{
    WsIndexedStateOperation *Pending = nullptr;

    if (!Operation)
        return E_POINTER;
    *Operation = nullptr;
    const HRESULT Status = WsRunOperation<WsIndexedStateOperation>([](wsse::IndexedState *Result) -> HRESULT {
        *Result = wsse::IndexedState_NotIndexed;
        return S_OK;
    }, &Pending);
    if (FAILED(Status))
        return Status;
    *Operation = Pending;
    return S_OK;
}
