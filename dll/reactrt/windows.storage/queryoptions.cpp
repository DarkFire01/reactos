/*
 * PROJECT:     ReactOS Windows Storage
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Storage.Search.QueryOptions and its saved string form
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "search.hpp"


#include <shlwapi.h>

namespace
{
    /* Layout version SaveToString writes first */
    constexpr ULONG SavedVersion = 4;

    /* More saved property keys than this is a corrupt string */
    constexpr ULONG MostSavedKeys = 500;

    /* Thumbnail prefetch defaults: SingleItem, no size, UseCurrentScale, 100% */
    constexpr ULONG DefaultThumbnailMode = 5;
    constexpr ULONG DefaultThumbnailOptions = 4;
    constexpr ULONG DefaultScale = 100;
    constexpr ULONG LargestThumbnail = 1600;

    constexpr ULONG AllPrefetchOptions = 0x1F;

    /* _ValidateAndAssignInputString requirements */
    constexpr ULONG NeedPropertyName = 0x1;
    constexpr ULONG NeedText = 0x2;
    constexpr ULONG AllowEmpty = 0x4;

    /* A view of the FileItemAPIs folder type, the shell top view a common query starts from */
    struct TopView
    {
        GUID Id;
        ULONG Depth;
        PCWSTR Group;
        PCWSTR Sort;
        LONG DateCategory;
    };

    constexpr GUID ViewByFolder = { 0x82ba0782, 0x5b7a, 0x4569, { 0xb5, 0xd7, 0xec, 0x83, 0x08, 0x5f, 0x08, 0xcc } };
    constexpr GUID ViewByName = { 0xaea17d99, 0xb292, 0x4c4b, { 0xa2, 0x0c, 0x23, 0xe3, 0x88, 0x95, 0xad, 0x9b } };
    constexpr GUID ViewByTitle = { 0x895f88cc, 0xb59f, 0x47ed, { 0xbb, 0xc6, 0xaf, 0x00, 0xff, 0x09, 0x8f, 0xab } };
    constexpr GUID ViewBySong = { 0xd34ade43, 0x45bd, 0x44ae, { 0x84, 0xb7, 0x3b, 0xcc, 0x99, 0x88, 0x26, 0xe2 } };
    constexpr GUID ViewByRank = { 0xbdbe736f, 0x34f5, 0x4829, { 0xab, 0xe8, 0xb5, 0x50, 0xe6, 0x51, 0x46, 0xc4 } };
    constexpr GUID ViewByDate = { 0xd16923d7, 0x7e6e, 0x460b, { 0x96, 0xf0, 0xe3, 0x21, 0x21, 0x1a, 0xa4, 0x96 } };
    constexpr GUID ViewByYear = { 0x34cbc45c, 0xeb17, 0x448d, { 0xac, 0x3a, 0x83, 0x8e, 0xb3, 0xec, 0xdc, 0xd0 } };
    constexpr GUID ViewByMonth = { 0xe5e2e7f6, 0x7a4b, 0x45ce, { 0x8b, 0x40, 0x9a, 0x8e, 0x3d, 0xd8, 0xb9, 0xa7 } };
    constexpr GUID ViewByArtist = { 0x5a07ae71, 0xb138, 0x4e2b, { 0xa3, 0xd8, 0x81, 0x5b, 0x2e, 0xe7, 0x74, 0xe6 } };
    constexpr GUID ViewByAlbum = { 0x3fa62bd1, 0xb86d, 0x4b21, { 0x99, 0x31, 0x02, 0x08, 0x64, 0x72, 0xc3, 0xe6 } };
    constexpr GUID ViewByAlbumArtist = { 0x94019dd4, 0x8911, 0x4b02, { 0xb4, 0x43, 0x06, 0x74, 0xc7, 0x45, 0x3f, 0x1e } };
    constexpr GUID ViewByComposer = { 0x73218899, 0x7b6e, 0x4168, { 0xa1, 0x40, 0xd7, 0x16, 0x7a, 0x04, 0xf8, 0xf0 } };
    constexpr GUID ViewByGenre = { 0xe3c50079, 0xd524, 0x4572, { 0x83, 0xce, 0x4c, 0x81, 0x0c, 0x53, 0x40, 0x95 } };
    constexpr GUID ViewByYearPublished = { 0xc0457b47, 0x32a5, 0x4c29, { 0xa0, 0x92, 0xef, 0xf8, 0xaa, 0xb7, 0x49, 0xb7 } };
    constexpr GUID ViewByRating = { 0xe6ef56b7, 0x96a4, 0x4857, { 0xb7, 0xbc, 0xf1, 0x5c, 0x5d, 0xdf, 0x0d, 0xe4 } };
    constexpr GUID ViewByTag = { 0xe21a4a59, 0xe483, 0x436d, { 0xb9, 0xf3, 0x59, 0x22, 0x59, 0x53, 0xae, 0xf3 } };
    constexpr GUID ViewByAuthor = { 0x5b11944c, 0x125b, 0x40fd, { 0xb2, 0xbc, 0x02, 0x57, 0x36, 0xb0, 0xf7, 0x14 } };
    constexpr GUID ViewByType = { 0x401404a3, 0x12a0, 0x402f, { 0xbb, 0xa4, 0xb6, 0x2d, 0x12, 0x7b, 0x8a, 0x79 } };

    /* Depth, group property, sort columns and date categorizer each view registers */
    const TopView TopViews[] = {
        { ViewByFolder, 0, nullptr, L"System.ItemNameDisplay", -1 },
        { ViewByName, 1, nullptr, L"System.ItemNameDisplay", -1 },
        { ViewByTitle, 1, nullptr, L"System.Title", -1 },
        { ViewBySong, 1, nullptr, L"System.Music.DisplayArtist;System.Music.AlbumTitle;System.Music.TrackNumber;System.Title", -1 },
        { ViewByRank, 1, nullptr, L"-System.Search.Rank;-System.DateModified;System.ItemNameDisplay", -1 },
        { ViewByDate, 1, nullptr, L"-System.ItemDate", -1 },
        { ViewByYear, 1, L"System.ItemDate", L"-System.ItemDate", 0 },
        { ViewByMonth, 1, L"System.ItemDate", L"-System.ItemDate", 1 },
        { ViewByArtist, 1, L"System.Music.DisplayArtist", L"System.Music.DisplayArtist", -1 },
        { ViewByAlbum, 1, L"System.Music.AlbumTitle", L"System.Music.AlbumTitle;System.Music.DisplayArtist", -1 },
        { ViewByAlbumArtist, 1, L"System.Music.AlbumArtist", L"System.Music.AlbumArtist", -1 },
        { ViewByComposer, 1, L"System.Music.Composer", L"System.Music.Composer", -1 },
        { ViewByGenre, 1, L"System.Music.Genre", L"System.Music.Genre", -1 },
        { ViewByYearPublished, 1, L"System.Media.Year", L"-System.Media.Year", -1 },
        { ViewByRating, 1, L"System.Rating", L"-System.Rating", -1 },
        { ViewByTag, 1, L"System.Keywords", L"System.Keywords", -1 },
        { ViewByAuthor, 1, L"System.Author", L"System.Author", -1 },
        { ViewByType, 1, L"System.ItemTypeText", L"System.ItemTypeText", -1 },
    };

    const TopView *
    FindTopView(
        _In_ const GUID &Id)
    {
        for (const TopView &View : TopViews)
        {
            if (IsEqualGUID(View.Id, Id))
                return &View;
        }
        return nullptr;
    }

    /* The view a CommonFileQuery value stands for */
    const GUID *
    FileQueryView(
        _In_ ULONG Query)
    {
        static const GUID *const Views[] = { &ViewByFolder, &ViewByName, &ViewByTitle, &ViewBySong, &ViewByRank, &ViewByDate };
        return Query < ARRAYSIZE(Views) ? Views[Query] : nullptr;
    }

    /* The view a CommonFolderQuery value stands for; grouped queries start at 100 */
    const GUID *
    FolderQueryView(
        _In_ ULONG Query)
    {
        static const GUID *const Grouped[] = { &ViewByYear, &ViewByMonth, &ViewByArtist, &ViewByAlbum,
                                               &ViewByAlbumArtist, &ViewByComposer, &ViewByGenre, &ViewByYearPublished,
                                               &ViewByRating, &ViewByTag, &ViewByAuthor, &ViewByType };
        if (Query == 0)
            return &ViewByFolder;
        if (Query >= 100 && Query - 100 < ARRAYSIZE(Grouped))
            return Grouped[Query - 100];
        return nullptr;
    }

    /* The saved form packs bits low first into 6 bit digits of this alphabet, with no padding */
    constexpr wchar_t Digits[] = L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

    std::wstring
    EncodeText(
        _In_ const std::vector<BYTE> &Data)
    {
        std::wstring Text;
        UINT32 Pending = 0;
        UINT32 Bits = 0;

        Text.reserve(Data.size() * 4 / 3 + 2);
        for (BYTE Byte : Data)
        {
            Pending |= static_cast<UINT32>(Byte) << Bits;
            Bits += 8;
            while (Bits >= 6)
            {
                Text.push_back(Digits[Pending & 0x3F]);
                Pending >>= 6;
                Bits -= 6;
            }
        }
        if (Bits)
            Text.push_back(Digits[Pending & 0x3F]);
        return Text;
    }

    UINT32
    DigitValue(
        _In_ wchar_t Char)
    {
        if (Char >= L'A' && Char <= L'Z')
            return Char - L'A';
        if (Char >= L'a' && Char <= L'z')
            return Char - L'a' + 26;
        if (Char >= L'0' && Char <= L'9')
            return Char - L'0' + 52;
        if (Char == L'+')
            return 62;
        if (Char == L'/')
            return 63;
        return 0xFF;
    }

    std::vector<BYTE>
    DecodeText(
        _In_ std::wstring_view Text)
    {
        std::vector<BYTE> Data;
        UINT32 Pending = 0;
        UINT32 Bits = 0;

        Data.reserve(Text.size() * 3 / 4 + 1);
        for (wchar_t Char : Text)
        {
            Pending |= DigitValue(Char) << Bits;
            Bits += 6;
            while (Bits >= 8)
            {
                Data.push_back(static_cast<BYTE>(Pending & 0xFF));
                Pending >>= 8;
                Bits -= 8;
            }
        }
        return Data;
    }

    /* Builds the saved byte layout; strings carry a 16 bit length, as IStream_WriteStr writes them */
    class Packer
    {
    public:
        VOID
        Dword(
            _In_ ULONG Value)
        {
            Bytes(&Value, sizeof(Value));
        }

        VOID
        Bytes(
            _In_reads_bytes_(Size) const void *Source,
            _In_ size_t Size)
        {
            const BYTE *Start = static_cast<const BYTE *>(Source);
            Data.insert(Data.end(), Start, Start + Size);
        }

        VOID
        Text(
            _In_ std::wstring_view Value)
        {
            const size_t End = Value.find(L'\0');
            if (End != std::wstring_view::npos)
                Value = Value.substr(0, End);
            const USHORT Length = static_cast<USHORT>(Value.size());
            Bytes(&Length, sizeof(Length));
            Bytes(Value.data(), Length * sizeof(wchar_t));
        }

        std::vector<BYTE> Data;
    };

    class Unpacker
    {
    public:
        explicit Unpacker(
            std::vector<BYTE> &&Source) noexcept : m_Data(std::move(Source))
        {
        }

        HRESULT
        Bytes(
            _Out_writes_bytes_(Size) void *Out,
            _In_ size_t Size)
        {
            if (m_Data.size() - m_Offset < Size)
                return E_FAIL;
            memcpy(Out, m_Data.data() + m_Offset, Size);
            m_Offset += Size;
            return S_OK;
        }

        HRESULT
        Dword(
            _Out_ ULONG *Value)
        {
            *Value = 0;
            return Bytes(Value, sizeof(*Value));
        }

        HRESULT
        Text(
            _Out_ std::wstring *Value)
        {
            USHORT Length = 0;
            HRESULT Status = Bytes(&Length, sizeof(Length));
            if (FAILED(Status))
                return Status;
            Value->resize(Length);
            Status = Bytes(Value->data(), Length * sizeof(wchar_t));
            if (SUCCEEDED(Status))
                Value->resize(wcsnlen(Value->c_str(), Length));
            return Status;
        }

    private:
        std::vector<BYTE> m_Data;
        size_t m_Offset = 0;
    };

    bool
    HasEmbeddedNull(
        _In_opt_ HSTRING Value)
    {
        BOOL Embedded = FALSE;
        WindowsStringHasEmbeddedNull(Value, &Embedded);
        return Embedded != FALSE;
    }

    /* FileTypeFilter takes "*" or ".ext" with no further dot or wildcard */
    HRESULT
    CheckExtension(
        _In_opt_ HSTRING Value)
    {
        if (HasEmbeddedNull(Value))
            return WsReportError(E_INVALIDARG, L"fileTypeFilter");

        const std::wstring_view Text = rt::View(Value);
        if (Text == L"*")
            return S_OK;
        if (!Text.empty() && Text[0] == L'.' && Text.find_first_of(L".*?", 1) == std::wstring_view::npos)
            return S_OK;
        return WsReportError(E_INVALIDARG, L"fileTypeFilter");
    }

    /* A sort column must name a property the property system knows */
    HRESULT
    CheckSortProperty(
        _In_opt_ HSTRING Name)
    {
        PROPERTYKEY Key;

        if (HasEmbeddedNull(Name))
            return WsReportError(E_INVALIDARG, WindowsGetStringRawBuffer(Name, nullptr));
        const HRESULT Status = PSGetPropertyKeyFromName(WindowsGetStringRawBuffer(Name, nullptr), &Key);
        if (FAILED(Status))
            return WsReportError(Status, WindowsGetStringRawBuffer(Name, nullptr));
        return S_OK;
    }

    /* How a vector stores, hands out, matches and checks its elements */
    struct StringPolicy
    {
        using Element = HSTRING;
        using Slot = rt::String;

        static HRESULT Store(HSTRING Value, Slot &Out) noexcept { return Out.Duplicate(Value); }
        static HRESULT CopyOut(const Slot &In, HSTRING *Out) noexcept { return In.CopyTo(Out); }
        static PCWSTR ViewName() { return L"Windows.Foundation.Collections.IVectorView`1<String>"; }
        static PCWSTR IteratorName() { return L"Windows.Foundation.Collections.IIterator`1<String>"; }
    };

    struct ExtensionPolicy : StringPolicy
    {
        static PCWSTR VectorName() { return L"Windows.Storage.Pickers.FileExtensionVector"; }
        static HRESULT Check(HSTRING Value) noexcept { return CheckExtension(Value); }

        static bool
        Same(
            const Slot &In,
            HSTRING Value) noexcept
        {
            return CompareStringOrdinal(WindowsGetStringRawBuffer(In.Get(), nullptr), -1, WindowsGetStringRawBuffer(Value, nullptr), -1, TRUE) ==
                   CSTR_EQUAL;
        }
    };

    struct ProviderPolicy : StringPolicy
    {
        static PCWSTR VectorName() { return L"Windows.Foundation.Collections.IVector`1<String>"; }
        static HRESULT Check(HSTRING) noexcept { return S_OK; }

        static bool
        Same(
            const Slot &In,
            HSTRING Value) noexcept
        {
            return rt::Abi<HSTRING>::Compare(In.Get(), Value) == 0;
        }
    };

    struct SortSlot
    {
        rt::String Name;
        boolean Ascending = TRUE;
    };

    struct SortPolicy
    {
        using Element = wsse::SortEntry;
        using Slot = SortSlot;

        static PCWSTR VectorName() { return L"Windows.Storage.Search.SortEntryVector"; }
        static PCWSTR ViewName() { return L"Windows.Foundation.Collections.IVectorView`1<Windows.Storage.Search.SortEntry>"; }
        static PCWSTR IteratorName() { return L"Windows.Foundation.Collections.IIterator`1<Windows.Storage.Search.SortEntry>"; }
        static HRESULT Check(const wsse::SortEntry &Value) noexcept { return CheckSortProperty(Value.PropertyName); }

        static HRESULT
        Store(
            const wsse::SortEntry &Value,
            Slot &Out) noexcept
        {
            Out.Ascending = Value.AscendingOrder;
            return Out.Name.Duplicate(Value.PropertyName);
        }

        static HRESULT
        CopyOut(
            const Slot &In,
            wsse::SortEntry *Out) noexcept
        {
            Out->AscendingOrder = In.Ascending;
            return In.Name.CopyTo(&Out->PropertyName);
        }

        static bool
        Same(
            const Slot &In,
            const wsse::SortEntry &Value) noexcept
        {
            return In.Ascending == Value.AscendingOrder && rt::Abi<HSTRING>::Compare(In.Name.Get(), Value.PropertyName) == 0;
        }
    };

    template <class Policy>
    using SlotList = std::vector<typename Policy::Slot>;

    template <class Policy>
    class SnapshotIterator final : public rt::Object<SnapshotIterator<Policy>, wfc::IIterator<typename Policy::Element>>
    {
        using Element = typename Policy::Element;

    public:
        static const wchar_t *ClassName() { return Policy::IteratorName(); }

        explicit SnapshotIterator(
            std::shared_ptr<const SlotList<Policy>> List) noexcept : m_List(std::move(List))
        {
        }

        STDMETHODIMP
        get_Current(
            Element *Item) override
        {
            if (!Item)
                return E_POINTER;
            *Item = Element();
            if (m_Index >= m_List->size())
                return E_BOUNDS;
            return Policy::CopyOut((*m_List)[m_Index], Item);
        }

        STDMETHODIMP
        get_HasCurrent(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Index < m_List->size();
            return S_OK;
        }

        STDMETHODIMP
        MoveNext(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            if (m_Index < m_List->size())
                m_Index++;
            *Value = m_Index < m_List->size();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Capacity,
            Element *Out,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Out))
                return E_POINTER;
            *Actual = 0;
            while (*Actual < Capacity && m_Index < m_List->size())
            {
                const HRESULT Status = Policy::CopyOut((*m_List)[m_Index], &Out[*Actual]);
                if (FAILED(Status))
                    return Status;
                m_Index++;
                (*Actual)++;
            }
            return S_OK;
        }

    private:
        std::shared_ptr<const SlotList<Policy>> m_List;
        size_t m_Index = 0;
    };

    template <class Policy>
    class SnapshotView final
        : public rt::Object<SnapshotView<Policy>, wfc::IVectorView<typename Policy::Element>, wfc::IIterable<typename Policy::Element>>
    {
        using Element = typename Policy::Element;

    public:
        static const wchar_t *ClassName() { return Policy::ViewName(); }

        explicit SnapshotView(
            std::shared_ptr<const SlotList<Policy>> List) noexcept : m_List(std::move(List))
        {
        }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            Element *Item) override
        {
            if (!Item)
                return E_POINTER;
            *Item = Element();
            if (Index >= m_List->size())
                return E_BOUNDS;
            return Policy::CopyOut((*m_List)[Index], Item);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = static_cast<UINT32>(m_List->size());
            return S_OK;
        }

        STDMETHODIMP
        IndexOf(
            Element Value,
            UINT32 *Index,
            boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;
            for (size_t Position = 0; Position < m_List->size(); Position++)
            {
                if (Policy::Same((*m_List)[Position], Value))
                {
                    *Index = static_cast<UINT32>(Position);
                    *Found = TRUE;
                    break;
                }
            }
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Start,
            UINT32 Capacity,
            Element *Out,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Out))
                return E_POINTER;
            *Actual = 0;
            if (Start > m_List->size())
                return E_BOUNDS;
            for (size_t Position = Start; Position < m_List->size() && *Actual < Capacity; Position++)
            {
                const HRESULT Status = Policy::CopyOut((*m_List)[Position], &Out[*Actual]);
                if (FAILED(Status))
                    return Status;
                (*Actual)++;
            }
            return S_OK;
        }

        STDMETHODIMP
        First(
            wfc::IIterator<Element> **Iterator) override
        {
            return rt::MakeAs<wfc::IIterator<Element>>(new (std::nothrow) SnapshotIterator<Policy>(m_List), Iterator);
        }

    private:
        std::shared_ptr<const SlotList<Policy>> m_List;
    };

    /* A changeable vector that checks each element it takes, like the host's validating vectors */
    template <class Policy>
    class CheckedVector final
        : public rt::Object<CheckedVector<Policy>, wfc::IVector<typename Policy::Element>, wfc::IIterable<typename Policy::Element>>
    {
        using Element = typename Policy::Element;
        using Slot = typename Policy::Slot;

    public:
        static const wchar_t *ClassName() { return Policy::VectorName(); }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            Element *Item) override
        {
            if (!Item)
                return E_POINTER;
            *Item = Element();
            std::scoped_lock Lock(m_Lock);
            if (Index >= m_List.size())
                return E_BOUNDS;
            return Policy::CopyOut(m_List[Index], Item);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Size = static_cast<UINT32>(m_List.size());
            return S_OK;
        }

        STDMETHODIMP
        GetView(
            wfc::IVectorView<Element> **View) override
        {
            std::shared_ptr<const SlotList<Policy>> Copy = Snapshot();
            if (!Copy)
                return E_OUTOFMEMORY;
            return rt::MakeAs<wfc::IVectorView<Element>>(new (std::nothrow) SnapshotView<Policy>(std::move(Copy)), View);
        }

        STDMETHODIMP
        IndexOf(
            Element Value,
            UINT32 *Index,
            boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;
            std::scoped_lock Lock(m_Lock);
            for (size_t Position = 0; Position < m_List.size(); Position++)
            {
                if (Policy::Same(m_List[Position], Value))
                {
                    *Index = static_cast<UINT32>(Position);
                    *Found = TRUE;
                    break;
                }
            }
            return S_OK;
        }

        STDMETHODIMP
        SetAt(
            UINT32 Index,
            Element Value) override
        {
            Slot Item;
            HRESULT Status = Prepare(Value, &Item);
            if (FAILED(Status))
                return Status;
            std::scoped_lock Lock(m_Lock);
            if (Index >= m_List.size())
                return E_BOUNDS;
            m_List[Index] = std::move(Item);
            return S_OK;
        }

        STDMETHODIMP
        InsertAt(
            UINT32 Index,
            Element Value) override
        {
            Slot Item;
            HRESULT Status = Prepare(Value, &Item);
            if (FAILED(Status))
                return Status;
            std::scoped_lock Lock(m_Lock);
            if (Index > m_List.size())
                return E_BOUNDS;
            try
            {
                m_List.insert(m_List.begin() + Index, std::move(Item));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        STDMETHODIMP
        RemoveAt(
            UINT32 Index) override
        {
            std::scoped_lock Lock(m_Lock);
            if (Index >= m_List.size())
                return E_BOUNDS;
            m_List.erase(m_List.begin() + Index);
            return S_OK;
        }

        STDMETHODIMP
        Append(
            Element Value) override
        {
            Slot Item;
            HRESULT Status = Prepare(Value, &Item);
            if (FAILED(Status))
                return Status;
            std::scoped_lock Lock(m_Lock);
            try
            {
                m_List.push_back(std::move(Item));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        STDMETHODIMP
        RemoveAtEnd() override
        {
            std::scoped_lock Lock(m_Lock);
            if (m_List.empty())
                return E_BOUNDS;
            m_List.pop_back();
            return S_OK;
        }

        STDMETHODIMP
        Clear() override
        {
            std::scoped_lock Lock(m_Lock);
            m_List.clear();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Start,
            UINT32 Capacity,
            Element *Out,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Out))
                return E_POINTER;
            *Actual = 0;
            std::scoped_lock Lock(m_Lock);
            if (Start > m_List.size())
                return E_BOUNDS;
            for (size_t Position = Start; Position < m_List.size() && *Actual < Capacity; Position++)
            {
                const HRESULT Status = Policy::CopyOut(m_List[Position], &Out[*Actual]);
                if (FAILED(Status))
                    return Status;
                (*Actual)++;
            }
            return S_OK;
        }

        STDMETHODIMP
        ReplaceAll(
            UINT32 Count,
            Element *Values) override
        {
            SlotList<Policy> Fresh;

            if (Count && !Values)
                return E_POINTER;
            try
            {
                Fresh.resize(Count);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            for (UINT32 Index = 0; Index < Count; Index++)
            {
                const HRESULT Status = Prepare(Values[Index], &Fresh[Index]);
                if (FAILED(Status))
                    return Status;
            }
            std::scoped_lock Lock(m_Lock);
            m_List = std::move(Fresh);
            return S_OK;
        }

        STDMETHODIMP
        First(
            wfc::IIterator<Element> **Iterator) override
        {
            std::shared_ptr<const SlotList<Policy>> Copy = Snapshot();
            if (!Copy)
                return E_OUTOFMEMORY;
            return rt::MakeAs<wfc::IIterator<Element>>(new (std::nothrow) SnapshotIterator<Policy>(std::move(Copy)), Iterator);
        }

        /* A copy of the elements for SaveToString */
        std::shared_ptr<const SlotList<Policy>>
        Snapshot() noexcept
        {
            try
            {
                std::scoped_lock Lock(m_Lock);
                return std::make_shared<const SlotList<Policy>>(m_List);
            }
            catch (...)
            {
                return nullptr;
            }
        }

    private:
        static HRESULT
        Prepare(
            _In_ const Element &Value,
            _Out_ Slot *Item) noexcept
        {
            const HRESULT Status = Policy::Check(Value);
            if (FAILED(Status))
                return Status;
            return Policy::Store(Value, *Item);
        }

        std::mutex m_Lock;
        SlotList<Policy> m_List;
    };

    using ExtensionVector = CheckedVector<ExtensionPolicy>;
    using ProviderVector = CheckedVector<ProviderPolicy>;
    using SortVector = CheckedVector<SortPolicy>;

    class QueryOptions final : public rt::Object<QueryOptions, wsse::IQueryOptions, wsse::IQueryOptionsWithProviderFilter>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Search.QueryOptions"; }

        /* Fills the members from a top view the way the broker does, then round trips them like the host */
        HRESULT
        InitFromView(
            _In_ const GUID &Id,
            _In_opt_ wfc::IIterable<HSTRING> *FileTypes)
        {
            const TopView *View = FindTopView(Id);
            if (!View)
                return E_INVALIDARG;

            HRESULT Status = Seed(*View);
            if (FAILED(Status))
                return Status;

            rt::String Saved;
            Status = SaveToString(Saved.Put());
            if (SUCCEEDED(Status))
                Status = Reset(Saved.Get());
            if (FAILED(Status) || !FileTypes)
                return Status;

            rt::ComPtr<wfc::IVector<HSTRING>> Filter;
            Status = get_FileTypeFilter(Filter.Put());
            if (FAILED(Status))
                return Status;
            rt::ComPtr<wfc::IIterator<HSTRING>> Cursor;
            Status = FileTypes->First(Cursor.Put());
            boolean HasCurrent = FALSE;
            if (SUCCEEDED(Status))
                Status = Cursor->get_HasCurrent(&HasCurrent);
            while (SUCCEEDED(Status) && HasCurrent)
            {
                rt::String Type;
                Status = Cursor->get_Current(Type.Put());
                if (SUCCEEDED(Status))
                    Status = Filter->Append(Type.Get());
                if (SUCCEEDED(Status))
                    Status = Cursor->MoveNext(&HasCurrent);
            }
            return Status;
        }

        /* LoadFromString on a fresh object */
        HRESULT
        Reset(
            _In_opt_ HSTRING Saved)
        {
            return LoadFromString(Saved);
        }

        STDMETHODIMP
        get_FileTypeFilter(
            wfc::IVector<HSTRING> **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            std::scoped_lock Lock(m_Lock);
            HRESULT Status = Ensure(m_FileTypes);
            if (FAILED(Status))
                return Status;
            *Value = m_FileTypes.Get();
            (*Value)->AddRef();
            return S_OK;
        }

        STDMETHODIMP
        get_FolderDepth(
            wsse::FolderDepth *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Value = static_cast<wsse::FolderDepth>(m_Depth);
            return S_OK;
        }

        STDMETHODIMP
        put_FolderDepth(
            wsse::FolderDepth Value) override
        {
            std::scoped_lock Lock(m_Lock);
            m_Depth = static_cast<ULONG>(Value);
            return S_OK;
        }

        STDMETHODIMP
        get_ApplicationSearchFilter(
            HSTRING *Value) override
        {
            return Read(m_ApplicationFilter, Value);
        }

        /* Only an embedded null is refused here; the query parses the text */
        STDMETHODIMP
        put_ApplicationSearchFilter(
            HSTRING Value) override
        {
            std::scoped_lock Lock(m_Lock);
            if (HasEmbeddedNull(Value))
            {
                RoOriginateError(E_INVALIDARG, nullptr);
                return E_INVALIDARG;
            }
            return m_ApplicationFilter.Duplicate(Value);
        }

        STDMETHODIMP
        get_UserSearchFilter(
            HSTRING *Value) override
        {
            return Read(m_UserFilter, Value);
        }

        STDMETHODIMP
        put_UserSearchFilter(
            HSTRING Value) override
        {
            std::scoped_lock Lock(m_Lock);
            return Assign(Value, 0, m_UserFilter);
        }

        STDMETHODIMP
        get_Language(
            HSTRING *Value) override
        {
            return Read(m_Language, Value);
        }

        STDMETHODIMP
        put_Language(
            HSTRING Value) override
        {
            std::scoped_lock Lock(m_Lock);
            return Assign(Value, NeedText | AllowEmpty, m_Language);
        }

        STDMETHODIMP
        get_IndexerOption(
            wsse::IndexerOption *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Value = static_cast<wsse::IndexerOption>(m_Indexer);
            return S_OK;
        }

        STDMETHODIMP
        put_IndexerOption(
            wsse::IndexerOption Value) override
        {
            std::scoped_lock Lock(m_Lock);
            m_Indexer = static_cast<ULONG>(Value);
            return S_OK;
        }

        STDMETHODIMP
        get_SortOrder(
            wfc::IVector<wsse::SortEntry> **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            std::scoped_lock Lock(m_Lock);
            HRESULT Status = Ensure(m_Sort);
            if (FAILED(Status))
                return Status;
            *Value = m_Sort.Get();
            (*Value)->AddRef();
            return S_OK;
        }

        STDMETHODIMP
        get_GroupPropertyName(
            HSTRING *Value) override
        {
            return Read(m_Group, Value);
        }

        STDMETHODIMP
        get_DateStackOption(
            wsse::DateStackOption *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Value = static_cast<wsse::DateStackOption>(m_DateStack);
            return S_OK;
        }

        STDMETHODIMP
        SaveToString(
            HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;

            try
            {
                Packer Out;
                std::scoped_lock Lock(m_Lock);

                Out.Dword(SavedVersion);
                Out.Dword(m_Depth);
                Out.Dword(m_Indexer);
                Out.Dword(m_DateStack);
                Out.Bytes(&m_TopView, sizeof(m_TopView));
                Out.Text(rt::View(m_ApplicationFilter.Get()));
                Out.Text(rt::View(m_UserFilter.Get()));
                Out.Text(rt::View(m_Language.Get()));
                Out.Text(rt::View(m_Group.Get()));

                if (!PackStrings(Out, m_FileTypes.Get()))
                    return E_OUTOFMEMORY;

                std::shared_ptr<const SlotList<SortPolicy>> Sort;
                if (m_Sort)
                {
                    Sort = m_Sort->Snapshot();
                    if (!Sort)
                        return E_OUTOFMEMORY;
                }
                Out.Dword(Sort ? static_cast<ULONG>(Sort->size()) : 0);
                if (Sort)
                {
                    for (const SortSlot &Entry : *Sort)
                    {
                        Out.Text(rt::View(Entry.Name.Get()));
                        const BYTE Ascending = Entry.Ascending ? 1 : 0;
                        Out.Bytes(&Ascending, sizeof(Ascending));
                    }
                }

                Out.Dword(m_ThumbnailMode);
                Out.Dword(m_ThumbnailSize);
                Out.Dword(m_ThumbnailOptions);
                Out.Dword(m_Scale);
                Out.Dword(m_PrefetchOptions);
                Out.Dword(static_cast<ULONG>(m_Keys.size()));
                if (!m_Keys.empty())
                    Out.Bytes(m_Keys.data(), m_Keys.size() * sizeof(m_Keys[0]));

                if (!PackStrings(Out, m_ProviderIds.Get()))
                    return E_OUTOFMEMORY;

                return rt::MakeString(EncodeText(Out.Data), Value);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        LoadFromString(
            HSTRING Value) override
        {
            try
            {
                std::scoped_lock Lock(m_Lock);
                return WsConvertFileError(Unpack(Value));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        SetThumbnailPrefetch(
            wsfp::ThumbnailMode Mode,
            UINT32 RequestedSize,
            wsfp::ThumbnailOptions Options) override
        {
            std::scoped_lock Lock(m_Lock);
            return SetThumbnail(static_cast<ULONG>(Mode), RequestedSize, static_cast<ULONG>(Options), DefaultScale);
        }

        STDMETHODIMP
        SetPropertyPrefetch(
            wsfp::PropertyPrefetchOptions Options,
            wfc::IIterable<HSTRING> *Names) override
        {
            std::scoped_lock Lock(m_Lock);
            return SetPrefetch(static_cast<ULONG>(Options), Names);
        }

        STDMETHODIMP
        get_StorageProviderIdFilter(
            wfc::IVector<HSTRING> **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            std::scoped_lock Lock(m_Lock);
            HRESULT Status = Ensure(m_ProviderIds);
            if (FAILED(Status))
                return Status;
            *Value = m_ProviderIds.Get();
            (*Value)->AddRef();
            return S_OK;
        }

    private:
        template <class Vector>
        static HRESULT
        Ensure(
            _Inout_ rt::ComPtr<Vector> &Slot) noexcept
        {
            if (!Slot)
                Slot = rt::Make<Vector>();
            return Slot ? S_OK : E_OUTOFMEMORY;
        }

        template <class Vector>
        static bool
        PackStrings(
            _Inout_ Packer &Out,
            _In_opt_ Vector *Source)
        {
            if (!Source)
            {
                Out.Dword(0);
                return true;
            }
            auto Copy = Source->Snapshot();
            if (!Copy)
                return false;
            Out.Dword(static_cast<ULONG>(Copy->size()));
            for (const rt::String &Item : *Copy)
                Out.Text(rt::View(Item.Get()));
            return true;
        }

        HRESULT
        Read(
            _In_ const rt::String &Source,
            _Out_ HSTRING *Value)
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            return Source.CopyTo(Value);
        }

        /* Rules is a mix of NeedPropertyName, NeedText and AllowEmpty */
        static HRESULT
        Assign(
            _In_opt_ HSTRING Value,
            _In_ ULONG Rules,
            _Inout_ rt::String &Target)
        {
            if (HasEmbeddedNull(Value))
            {
                RoOriginateError(E_INVALIDARG, nullptr);
                return E_INVALIDARG;
            }

            HRESULT Status = S_OK;
            const bool Empty = WindowsGetStringLen(Value) == 0;
            if (Rules & NeedPropertyName)
            {
                if (!Empty)
                {
                    PROPERTYKEY Key;
                    if (FAILED(PSGetPropertyKeyFromName(WindowsGetStringRawBuffer(Value, nullptr), &Key)))
                        Status = E_INVALIDARG;
                }
                else if (!(Rules & AllowEmpty))
                {
                    Status = E_INVALIDARG;
                }
                if (FAILED(Status))
                    return WsReportError(Status, WindowsGetStringRawBuffer(Value, nullptr));
            }
            else if ((Rules & NeedText) && Empty && !(Rules & AllowEmpty))
            {
                return E_INVALIDARG;
            }
            return Target.Duplicate(Value);
        }

        /* GroupPropertyName and DateStackOption are set only from a saved string, and drop the top view */
        HRESULT
        SetGroup(
            _In_opt_ HSTRING Value)
        {
            m_TopView = GUID_NULL;
            return Assign(Value, NeedPropertyName | AllowEmpty, m_Group);
        }

        HRESULT
        SetThumbnail(
            _In_ ULONG Mode,
            _In_ ULONG Size,
            _In_ ULONG Options,
            _In_ ULONG Scale)
        {
            HRESULT Status = S_OK;

            if (Mode > DefaultThumbnailMode)
                Status = WsReportError(E_INVALIDARG, L"mode");
            if (Options & ~0x7UL)
                Status = WsReportError(E_INVALIDARG, L"options");
            if ((Options & 0x6) == 0x6)
                Status = WsReportError(E_INVALIDARG, L"options");
            if ((Options & 0x2) && (Size == 0 || Size > LargestThumbnail))
                Status = WsReportError(E_INVALIDARG, L"requestedSize");
            if (FAILED(Status))
                return Status;

            m_ThumbnailMode = Mode;
            m_ThumbnailSize = Size;
            m_ThumbnailOptions = Options;
            m_Scale = Scale;
            return S_OK;
        }

        HRESULT
        SetPrefetch(
            _In_ ULONG Options,
            _In_opt_ wfc::IIterable<HSTRING> *Names)
        {
            if (Options & ~AllPrefetchOptions)
            {
                RoOriginateError(E_INVALIDARG, nullptr);
                return E_INVALIDARG;
            }
            m_PrefetchOptions = Options;
            m_Keys.clear();
            if (!Names)
                return S_OK;

            rt::ComPtr<wfc::IIterator<HSTRING>> Cursor;
            HRESULT Status = Names->First(Cursor.Put());
            boolean HasCurrent = FALSE;
            if (SUCCEEDED(Status))
                Status = Cursor->get_HasCurrent(&HasCurrent);
            while (SUCCEEDED(Status) && HasCurrent)
            {
                rt::String Name;
                PROPERTYKEY Key;
                Status = Cursor->get_Current(Name.Put());
                if (SUCCEEDED(Status))
                    Status = PSGetPropertyKeyFromName(WindowsGetStringRawBuffer(Name.Get(), nullptr), &Key);
                if (SUCCEEDED(Status))
                {
                    m_Keys.push_back(Key);
                    Status = Cursor->MoveNext(&HasCurrent);
                }
            }
            return Status;
        }

        /* Applies a top view's settings to a fresh object */
        HRESULT
        Seed(
            _In_ const TopView &View)
        {
            m_TopView = View.Id;
            if (IsEqualGUID(View.Id, ViewByFolder))
                m_Indexer = wsse::IndexerOption_DoNotUseIndexer;
            else if (IsEqualGUID(View.Id, ViewByName) || IsEqualGUID(View.Id, ViewByRank))
                m_Indexer = wsse::IndexerOption_UseIndexerWhenAvailable;
            else
                m_Indexer = wsse::IndexerOption_OnlyUseIndexer;

            HRESULT Status = S_OK;
            if (View.Group)
                Status = m_Group.Set(View.Group);
            if (FAILED(Status))
                return Status;
            m_Depth = View.Depth;

            Status = Ensure(m_Sort);
            std::wstring_view Columns = View.Sort;
            while (SUCCEEDED(Status) && !Columns.empty())
            {
                const size_t End = Columns.find(L';');
                std::wstring_view Column = Columns.substr(0, End);
                Columns = End == std::wstring_view::npos ? std::wstring_view() : Columns.substr(End + 1);

                wsse::SortEntry Entry = {};
                Entry.AscendingOrder = TRUE;
                if (!Column.empty() && Column[0] == L'-')
                {
                    Entry.AscendingOrder = FALSE;
                    Column.remove_prefix(1);
                }
                rt::String Name;
                Status = Name.Set(Column);
                if (FAILED(Status))
                    break;
                Entry.PropertyName = Name.Get();
                Status = m_Sort->Append(Entry);
            }
            if (FAILED(Status))
                return Status;

            if (View.DateCategory == 0)
                m_DateStack = wsse::DateStackOption_Year;
            else if (View.DateCategory == 1)
                m_DateStack = wsse::DateStackOption_Month;
            return S_OK;
        }

        template <class Vector>
        HRESULT
        UnpackStrings(
            _Inout_ Unpacker &In,
            _Inout_ rt::ComPtr<Vector> &Target)
        {
            ULONG Count;
            HRESULT Status = In.Dword(&Count);
            if (FAILED(Status) || (!Target && !Count))
                return Status;
            Status = Ensure(Target);
            if (SUCCEEDED(Status))
                Status = Target->Clear();
            for (ULONG Index = 0; SUCCEEDED(Status) && Index < Count; Index++)
            {
                std::wstring Text;
                rt::String Item;
                Status = In.Text(&Text);
                if (SUCCEEDED(Status))
                    Status = Item.Set(Text);
                if (SUCCEEDED(Status))
                    Status = Target->Append(Item.Get());
            }
            return Status;
        }

        HRESULT
        AssignText(
            _Inout_ Unpacker &In,
            _Inout_ rt::String &Target,
            _In_ ULONG Rules)
        {
            std::wstring Text;
            rt::String Item;
            HRESULT Status = In.Text(&Text);
            if (SUCCEEDED(Status))
                Status = Item.Set(Text);
            if (SUCCEEDED(Status))
                Status = Assign(Item.Get(), Rules, Target);
            return Status;
        }

        /* Whatever happens, the top view ends up as the one the string carried, or none */
        HRESULT
        Unpack(
            _In_opt_ HSTRING Value)
        {
            Unpacker In(DecodeText(rt::View(Value)));
            GUID View = GUID_NULL;
            const HRESULT Status = UnpackFields(In, &View);
            m_TopView = View;
            return Status;
        }

        HRESULT
        UnpackFields(
            _Inout_ Unpacker &In,
            _Out_ GUID *View)
        {
            ULONG Number;

            HRESULT Status = In.Dword(&Number);
            if (SUCCEEDED(Status) && Number != SavedVersion)
                Status = E_INVALIDARG;
            if (SUCCEEDED(Status))
                Status = In.Dword(&m_Depth);
            if (SUCCEEDED(Status))
                Status = In.Dword(&m_Indexer);
            if (SUCCEEDED(Status))
                Status = In.Dword(&m_DateStack);
            if (SUCCEEDED(Status))
                Status = In.Bytes(View, sizeof(*View));
            if (FAILED(Status))
                return Status;

            {
                std::wstring Text;
                rt::String Item;
                Status = In.Text(&Text);
                if (SUCCEEDED(Status))
                    Status = Item.Set(Text);
                if (SUCCEEDED(Status))
                    Status = put_ApplicationSearchFilter(Item.Get());
            }
            if (SUCCEEDED(Status))
                Status = AssignText(In, m_UserFilter, 0);
            if (SUCCEEDED(Status))
                Status = AssignText(In, m_Language, NeedText | AllowEmpty);
            if (SUCCEEDED(Status))
            {
                std::wstring Text;
                rt::String Item;
                Status = In.Text(&Text);
                if (SUCCEEDED(Status))
                    Status = Item.Set(Text);
                if (SUCCEEDED(Status))
                    Status = SetGroup(Item.Get());
            }
            if (SUCCEEDED(Status))
                Status = UnpackStrings(In, m_FileTypes);
            if (FAILED(Status))
                return Status;

            ULONG Count;
            Status = In.Dword(&Count);
            if (SUCCEEDED(Status) && (m_Sort || Count))
            {
                Status = Ensure(m_Sort);
                if (SUCCEEDED(Status))
                    Status = m_Sort->Clear();
                for (ULONG Index = 0; SUCCEEDED(Status) && Index < Count; Index++)
                {
                    std::wstring Text;
                    rt::String Name;
                    BYTE Ascending = 0;
                    Status = In.Text(&Text);
                    if (SUCCEEDED(Status))
                        Status = In.Bytes(&Ascending, sizeof(Ascending));
                    if (SUCCEEDED(Status))
                        Status = Name.Set(Text);
                    if (SUCCEEDED(Status))
                    {
                        wsse::SortEntry Entry = { Name.Get(), Ascending };
                        Status = m_Sort->Append(Entry);
                    }
                }
            }
            if (FAILED(Status))
                return Status;

            ULONG Mode = DefaultThumbnailMode;
            ULONG Size = 0;
            ULONG Options = DefaultThumbnailOptions;
            ULONG Scale = DefaultScale;
            ULONG Prefetch = 0;
            ULONG Keys = 0;
            Status = In.Dword(&Mode);
            if (SUCCEEDED(Status))
                Status = In.Dword(&Size);
            if (SUCCEEDED(Status))
                Status = In.Dword(&Options);
            if (SUCCEEDED(Status))
                Status = In.Dword(&Scale);
            if (SUCCEEDED(Status))
                Status = In.Dword(&Prefetch);
            if (SUCCEEDED(Status))
                Status = In.Dword(&Keys);
            if (FAILED(Status))
                return Status;
            if (Keys > MostSavedKeys)
                return WsReportError(E_INVALIDARG, L"value");

            Status = SetThumbnail(Mode, Size, Options, Scale);
            if (SUCCEEDED(Status))
                Status = SetPrefetch(Prefetch, nullptr);
            if (SUCCEEDED(Status) && Keys)
            {
                m_Keys.resize(Keys);
                Status = In.Bytes(m_Keys.data(), Keys * sizeof(m_Keys[0]));
            }
            if (SUCCEEDED(Status))
                Status = UnpackStrings(In, m_ProviderIds);
            return Status;
        }

        std::recursive_mutex m_Lock;
        ULONG m_Depth = wsse::FolderDepth_Shallow;
        ULONG m_Indexer = wsse::IndexerOption_DoNotUseIndexer;
        ULONG m_DateStack = wsse::DateStackOption_None;
        GUID m_TopView = {};
        rt::String m_ApplicationFilter;
        rt::String m_UserFilter;
        rt::String m_Language;
        rt::String m_Group;
        rt::ComPtr<SortVector> m_Sort;
        rt::ComPtr<ExtensionVector> m_FileTypes;
        rt::ComPtr<ProviderVector> m_ProviderIds;
        ULONG m_ThumbnailMode = DefaultThumbnailMode;
        ULONG m_ThumbnailSize = 0;
        ULONG m_ThumbnailOptions = DefaultThumbnailOptions;
        ULONG m_Scale = DefaultScale;
        ULONG m_PrefetchOptions = 0;
        std::vector<PROPERTYKEY> m_Keys;
    };

    HRESULT
    MakeFromView(
        _In_opt_ const GUID *View,
        _In_opt_ wfc::IIterable<HSTRING> *FileTypes,
        _Outptr_ wsse::IQueryOptions **Options) noexcept
    {
        if (!Options)
            return E_POINTER;
        *Options = nullptr;
        if (!View)
            return E_INVALIDARG;

        rt::ComPtr<QueryOptions> Created = rt::Make<QueryOptions>();
        if (!Created)
            return E_OUTOFMEMORY;
        try
        {
            const HRESULT Status = Created->InitFromView(*View, FileTypes);
            if (FAILED(Status))
                return Status;
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        *Options = Created.Detach();
        return S_OK;
    }

    class QueryOptionsFactory final : public rt::ActivationFactory<QueryOptionsFactory, wsse::IQueryOptionsFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Search.QueryOptions"; }

        /* A new QueryOptions is the DefaultQuery file query */
        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;
            rt::ComPtr<wsse::IQueryOptions> Options;
            const HRESULT Status = WsCreateFileQueryOptions(wsse::CommonFileQuery_DefaultQuery, nullptr, Options.Put());
            if (FAILED(Status))
                return Status;
            *Instance = Options.Detach();
            return S_OK;
        }

        STDMETHODIMP
        CreateCommonFileQuery(
            wsse::CommonFileQuery Query,
            wfc::IIterable<HSTRING> *FileTypes,
            wsse::IQueryOptions **Value) override
        {
            return WsCreateFileQueryOptions(static_cast<ULONG>(Query), FileTypes, Value);
        }

        STDMETHODIMP
        CreateCommonFolderQuery(
            wsse::CommonFolderQuery Query,
            wsse::IQueryOptions **Value) override
        {
            return WsCreateFolderQueryOptions(static_cast<ULONG>(Query), Value);
        }
    };
}

HRESULT
WsCreateQueryOptionsFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::MakeAs<IActivationFactory>(new (std::nothrow) QueryOptionsFactory(), Factory);
}

HRESULT
WsCreateFileQueryOptions(
    _In_ ULONG Query,
    _In_opt_ wfc::IIterable<HSTRING> *FileTypes,
    _Outptr_ wsse::IQueryOptions **Options) noexcept
{
    return MakeFromView(FileQueryView(Query), FileTypes, Options);
}

HRESULT
WsCreateFolderQueryOptions(
    _In_ ULONG Query,
    _Outptr_ wsse::IQueryOptions **Options) noexcept
{
    return MakeFromView(FolderQueryView(Query), nullptr, Options);
}

HRESULT
WsLoadQueryOptions(
    _In_opt_ HSTRING Saved,
    _Outptr_ wsse::IQueryOptions **Options) noexcept
{
    if (!Options)
        return E_POINTER;
    *Options = nullptr;

    rt::ComPtr<QueryOptions> Created = rt::Make<QueryOptions>();
    if (!Created)
        return E_OUTOFMEMORY;
    const HRESULT Status = Created->Reset(Saved);
    if (FAILED(Status))
        return Status;
    *Options = Created.Detach();
    return S_OK;
}

HRESULT
WsDecodeQueryOptions(
    _In_opt_ HSTRING Saved,
    _Out_ WsQuerySpec *Spec) noexcept
{
    rt::ComPtr<wsse::IQueryOptions> Options;
    HRESULT Status = WsLoadQueryOptions(Saved, Options.Put());
    if (FAILED(Status))
        return Status;

    try
    {
        WsQuerySpec Result;
        wsse::FolderDepth Depth = wsse::FolderDepth_Shallow;
        wsse::IndexerOption Indexer = wsse::IndexerOption_DoNotUseIndexer;
        wsse::DateStackOption DateStack = wsse::DateStackOption_None;
        rt::String Text;

        Status = Options->get_FolderDepth(&Depth);
        if (SUCCEEDED(Status))
            Status = Options->get_IndexerOption(&Indexer);
        if (SUCCEEDED(Status))
            Status = Options->get_DateStackOption(&DateStack);
        if (SUCCEEDED(Status))
            Status = Options->get_ApplicationSearchFilter(Text.Put());
        if (SUCCEEDED(Status))
        {
            Result.ApplicationFilter = rt::View(Text.Get());
            Status = Options->get_UserSearchFilter(Text.Put());
        }
        if (SUCCEEDED(Status))
        {
            Result.UserFilter = rt::View(Text.Get());
            Status = Options->get_Language(Text.Put());
        }
        if (SUCCEEDED(Status))
        {
            Result.Language = rt::View(Text.Get());
            Status = Options->get_GroupPropertyName(Text.Put());
        }
        if (FAILED(Status))
            return Status;
        Result.GroupProperty = rt::View(Text.Get());
        Result.FolderDepth = static_cast<ULONG>(Depth);
        Result.IndexerOption = static_cast<ULONG>(Indexer);
        Result.DateStack = static_cast<ULONG>(DateStack);

        rt::ComPtr<wfc::IVector<HSTRING>> Strings;
        UINT32 Count = 0;
        Status = Options->get_FileTypeFilter(Strings.Put());
        if (SUCCEEDED(Status))
            Status = Strings->get_Size(&Count);
        for (UINT32 Index = 0; SUCCEEDED(Status) && Index < Count; Index++)
        {
            Status = Strings->GetAt(Index, Text.Put());
            if (SUCCEEDED(Status))
                Result.FileTypes.emplace_back(rt::View(Text.Get()));
        }

        rt::ComPtr<wfc::IVector<wsse::SortEntry>> Sort;
        if (SUCCEEDED(Status))
            Status = Options->get_SortOrder(Sort.Put());
        if (SUCCEEDED(Status))
            Status = Sort->get_Size(&Count);
        for (UINT32 Index = 0; SUCCEEDED(Status) && Index < Count; Index++)
        {
            wsse::SortEntry Entry = {};
            Status = Sort->GetAt(Index, &Entry);
            if (SUCCEEDED(Status))
            {
                Result.Sort.push_back({ std::wstring(rt::View(Entry.PropertyName)), Entry.AscendingOrder != FALSE });
                WindowsDeleteString(Entry.PropertyName);
            }
        }

        rt::ComPtr<wsse::IQueryOptionsWithProviderFilter> Providers;
        if (SUCCEEDED(Status))
            Status = Options->QueryInterface(__uuidof(wsse::IQueryOptionsWithProviderFilter), Providers.PutVoid());
        if (SUCCEEDED(Status))
            Status = Providers->get_StorageProviderIdFilter(Strings.Put());
        if (SUCCEEDED(Status))
            Status = Strings->get_Size(&Count);
        for (UINT32 Index = 0; SUCCEEDED(Status) && Index < Count; Index++)
        {
            Status = Strings->GetAt(Index, Text.Put());
            if (SUCCEEDED(Status))
                Result.ProviderIds.emplace_back(rt::View(Text.Get()));
        }
        if (FAILED(Status))
            return Status;

        *Spec = std::move(Result);
        return S_OK;
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}
