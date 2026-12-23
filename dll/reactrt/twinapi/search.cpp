/*
 * PROJECT:     ReactOS Shell Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.ApplicationModel.Search.Core.SearchSuggestionManager and
 *              Windows.ApplicationModel.Search.SearchQueryLinguisticDetails
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "search.hpp"

extern "C"
{
#include <ndk/psfuncs.h>
#include <ndk/sefuncs.h>

BOOL WINAPI RoTransformError(HRESULT OldError, HRESULT NewError, HSTRING Message);
}

#include <array>
#include <span>

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace
{
    /* {228826af-02e1-4226-a9e0-99a855e455a6} */
    const CLSID ImmersiveShellBrokerClass = { 0x228826af, 0x02e1, 0x4226, { 0xa9, 0xe0, 0x99, 0xa8, 0x55, 0xe4, 0x55, 0xa6 } };

    /* {529a9e6b-6587-4f23-ab9e-9c7d683e3c50} */
    const CLSID TextServicesThreadManagerClass = { 0x529a9e6b, 0x6587, 0x4f23, { 0xab, 0x9e, 0x9c, 0x7d, 0x68, 0x3e, 0x3c, 0x50 } };

    /* IPropertyValueStatics */
    const IID PropertyValueStaticsIid = { 0x629bdbc8, 0xd932, 0x4ff4, { 0x96, 0xb9, 0x8d, 0x96, 0xc5, 0xc1, 0xe8, 0x58 } };

    /* Win32 error for a caller that is neither an app container nor a supported shell process */
    constexpr DWORD NotAppContainerError = 4250;

    /* Delay before a changed query asks for suggestions, unless the user setting says otherwise */
    constexpr DWORD DefaultTypingTimeout = 150;

    /* Longest text of a suggestion entry, in characters */
    constexpr size_t SuggestionTextLimit = 512;

    /* A request takes at most this many suggestions */
    constexpr size_t MaxSuggestions = 50;

    /* Size of a locale name buffer as Windows sizes it */
    constexpr int LocaleBufferLength = 85;

    /* Settings flags for the search broker */
    constexpr UINT32 BrokerHistoryEnabled = 0x1;
    constexpr UINT32 BrokerLocalContentEnabled = 0x6;
    constexpr UINT32 BrokerLocalContentDisabled = 0x4;

    /* Type to search */
    constexpr size_t TypeToSearchCapacity = 128;
    constexpr UINT TypeToSearchNotifyOnly = 0x1;
    constexpr UINT TypeToSearchPeekInput = 0x1C070001;
    constexpr UINT TypeToSearchPeekPending = 0xD80001;
    constexpr DWORD MenuModeFlags = GUI_INMENUMODE | GUI_SYSTEMMENUMODE | GUI_POPUPMENUMODE;
    constexpr LPARAM ForwardedCharFlag = 0x2000000;
    constexpr LPARAM KeyUpFlags = 0xC0000000;

    /* Keys whose state travels with a type to search message */
    constexpr INT32 TrackedKeys[TwTrackedKeyCount] = {
        VK_SHIFT, VK_LSHIFT, VK_RSHIFT, VK_MENU, VK_LMENU, VK_RMENU, VK_CONTROL, VK_LCONTROL, VK_RCONTROL, VK_CAPITAL
    };

    /* Per virtual key: 1 starts type to search, 2 is forwarded to the search box once it runs */
    constexpr BYTE KeyStarts = 0x1;
    constexpr BYTE KeyForwards = 0x2;

    constexpr std::array<BYTE, 0xFF>
    BuildKeyTable() noexcept
    {
        std::array<BYTE, 0xFF> Table{};
        const BYTE ForwardOnly[] = { VK_BACK, VK_RETURN, VK_SHIFT, VK_CAPITAL, VK_KANA, VK_JUNJA, VK_FINAL, VK_KANJI, VK_ESCAPE,
                                     VK_CONVERT, VK_NONCONVERT, VK_ACCEPT, VK_MODECHANGE, VK_SPACE, VK_LSHIFT, VK_RSHIFT };
        const BYTE Both[] = { VK_OEM_102, VK_PROCESSKEY, VK_PACKET };

        for (BYTE Key : ForwardOnly)
            Table[Key] = KeyForwards;
        for (UINT Key = '0'; Key <= '9'; Key++)
            Table[Key] = KeyStarts | KeyForwards;
        for (UINT Key = 'A'; Key <= 'Z'; Key++)
            Table[Key] = KeyStarts | KeyForwards;
        for (UINT Key = VK_NUMPAD0; Key <= VK_DIVIDE; Key++)
            Table[Key] = KeyStarts | KeyForwards;
        for (UINT Key = VK_OEM_1; Key <= VK_OEM_3; Key++)
            Table[Key] = KeyStarts | KeyForwards;
        for (UINT Key = VK_OEM_4; Key <= VK_OEM_8; Key++)
            Table[Key] = KeyStarts | KeyForwards;
        for (BYTE Key : Both)
            Table[Key] = KeyStarts | KeyForwards;
        return Table;
    }

    constexpr std::array<BYTE, 0xFF> KeyTable = BuildKeyTable();

    HRESULT
    LastErrorResult() noexcept
    {
        const DWORD Error = GetLastError();
        return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
    }

    /* Disconnected handlers are dropped from an event */
    bool
    IsDisconnected(
        _In_ HRESULT Status) noexcept
    {
        switch (Status)
        {
        case RPC_E_DISCONNECTED:
        case HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE):
        case static_cast<HRESULT>(0x89020001):
        case RPC_E_SERVER_DIED:
        case RPC_E_SERVER_DIED_DNE:
            return true;
        default:
            return false;
        }
    }

    /* The search broker is reconnected after these */
    bool
    IsServerGone(
        _In_ HRESULT Status) noexcept
    {
        return Status == RPC_E_SERVER_DIED || Status == RPC_E_SERVER_DIED_DNE || Status == RPC_E_DISCONNECTED ||
               Status == HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE);
    }

    /* CoTaskMemAlloc copy of at most Limit characters of Text */
    HRESULT
    CopyText(
        _In_ PCWSTR Text,
        _In_ size_t Limit,
        _Outptr_ PWSTR *Copy) noexcept
    {
        size_t Length = wcslen(Text);

        *Copy = nullptr;
        if (Length > Limit)
            Length = Limit;
        PWSTR Buffer = static_cast<PWSTR>(CoTaskMemAlloc((Length + 1) * sizeof(*Buffer)));
        if (!Buffer)
            return E_OUTOFMEMORY;
        memcpy(Buffer, Text, Length * sizeof(*Buffer));
        Buffer[Length] = UNICODE_NULL;
        *Copy = Buffer;
        return S_OK;
    }

    HRESULT
    CopyText(
        _In_ PCWSTR Text,
        _Outptr_ PWSTR *Copy) noexcept
    {
        return CopyText(Text, SIZE_MAX, Copy);
    }

    /* Replaces Target with a bounded copy of Text */
    HRESULT
    AssignText(
        _Inout_ PWSTR *Target,
        _In_ PCWSTR Text,
        _In_ size_t Limit) noexcept
    {
        PWSTR Copy;
        const HRESULT Status = CopyText(Text, Limit, &Copy);

        if (FAILED(Status))
            return Status;
        CoTaskMemFree(*Target);
        *Target = Copy;
        return S_OK;
    }

    bool
    SameObject(
        _In_opt_ IUnknown *Left,
        _In_opt_ IUnknown *Right) noexcept
    {
        rt::ComPtr<IUnknown> LeftIdentity;
        rt::ComPtr<IUnknown> RightIdentity;

        if (Left == Right)
            return true;
        if (!Left || !Right)
            return false;
        Left->QueryInterface(IID_IUnknown, LeftIdentity.PutVoid());
        Right->QueryInterface(IID_IUnknown, RightIdentity.PutVoid());
        return LeftIdentity.Get() == RightIdentity.Get();
    }

    /* Classic COM object with one interface; delegates answer IAgileObject */
    template <class Derived, class Interface, bool IsAgile>
    class Classic : public Interface
    {
    public:
        Classic() noexcept
        {
            rt::ObjectCount.fetch_add(1);
        }

        virtual ~Classic()
        {
            rt::ObjectCount.fetch_sub(1);
        }

        Classic(const Classic &) = delete;
        Classic &operator=(const Classic &) = delete;

        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Result) override
        {
            bool Match = IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, __uuidof(Interface));

            if (!Result)
                return E_POINTER;
            if constexpr (IsAgile)
                Match = Match || IsEqualIID(Iid, IID_IAgileObject);
            if (!Match)
            {
                *Result = nullptr;
                return E_NOINTERFACE;
            }
            *Result = static_cast<Interface *>(this);
            AddRef();
            return S_OK;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return m_References.fetch_add(1) + 1; }

        STDMETHODIMP_(ULONG)
        Release() override
        {
            const ULONG Remaining = m_References.fetch_sub(1) - 1;
            if (Remaining == 0)
                delete static_cast<Derived *>(this);
            return Remaining;
        }

    private:
        std::atomic<ULONG> m_References{ 1 };
    };

    /*
     * Event handlers as Windows keeps them: the token is the handler pointer, raising walks a snapshot,
     * disconnected handlers are dropped and other failures do not stop the walk.
     */
    template <class Handler>
    class HandlerList
    {
    public:
        HRESULT
        Add(
            _In_opt_ Handler *Item,
            _Out_ EventRegistrationToken *Token) noexcept
        {
            if (!Item)
                return E_INVALIDARG;
            if (!Token)
                return E_POINTER;

            std::lock_guard<std::mutex> Guard(m_Lock);
            try
            {
                m_Items.emplace_back(Item);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            Token->value = reinterpret_cast<INT64>(Item);
            return S_OK;
        }

        void
        Remove(
            _In_ EventRegistrationToken Token) noexcept
        {
            rt::ComPtr<Handler> Removed;

            std::lock_guard<std::mutex> Guard(m_Lock);
            for (auto Entry = m_Items.begin(); Entry != m_Items.end(); ++Entry)
            {
                if (reinterpret_cast<INT64>(Entry->Get()) == Token.value)
                {
                    Removed = std::move(*Entry);
                    m_Items.erase(Entry);
                    break;
                }
            }
        }

        bool
        Empty() noexcept
        {
            std::lock_guard<std::mutex> Guard(m_Lock);
            return m_Items.empty();
        }

        template <class Call>
        HRESULT
        Raise(
            _In_ Call &&Invoke) noexcept
        {
            std::vector<rt::ComPtr<Handler>> Snapshot;

            {
                std::lock_guard<std::mutex> Guard(m_Lock);
                try
                {
                    Snapshot = m_Items;
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }

            for (const rt::ComPtr<Handler> &Item : Snapshot)
            {
                const HRESULT Status = Invoke(Item.Get());
                if (SUCCEEDED(Status))
                    continue;

                /* Error propagation is not enabled on ReactOS, so failures are transformed and the walk goes on */
                RoTransformError(Status, S_OK, nullptr);
                if (IsDisconnected(Status))
                {
                    EventRegistrationToken Token;
                    Token.value = reinterpret_cast<INT64>(Item.Get());
                    Remove(Token);
                }
            }
            return S_OK;
        }

    private:
        std::mutex m_Lock;
        std::vector<rt::ComPtr<Handler>> m_Items;
    };

    /*
     * Items of a vector. Views and iterators pass the version they were made at and fail with
     * E_CHANGED_STATE once the vector changed.
     */
    template <class Traits>
    class ItemStore
    {
    public:
        using Item = typename Traits::Item;
        using Slot = typename Traits::Slot;

        ULONG
        Version() noexcept
        {
            std::lock_guard<std::mutex> Guard(m_Lock);
            return m_Version;
        }

        HRESULT
        Size(
            _In_opt_ const ULONG *Version,
            _Out_ UINT32 *Count) noexcept
        {
            std::lock_guard<std::mutex> Guard(m_Lock);
            if (Version && *Version != m_Version)
                return E_CHANGED_STATE;
            *Count = static_cast<UINT32>(m_Items.size());
            return S_OK;
        }

        HRESULT
        At(
            _In_opt_ const ULONG *Version,
            _In_ UINT32 Index,
            _Out_ Item *Value) noexcept
        {
            std::lock_guard<std::mutex> Guard(m_Lock);
            if (Version && *Version != m_Version)
                return E_CHANGED_STATE;
            if (Index >= m_Items.size())
                return E_BOUNDS;
            return Traits::Load(m_Items[Index], Value);
        }

        HRESULT
        Find(
            _In_opt_ const ULONG *Version,
            _In_opt_ Item Value,
            _Out_ UINT32 *Index,
            _Out_ boolean *Found) noexcept
        {
            *Index = 0;
            *Found = FALSE;

            std::lock_guard<std::mutex> Guard(m_Lock);
            if (Version && *Version != m_Version)
                return E_CHANGED_STATE;
            for (size_t Position = 0; Position < m_Items.size(); Position++)
            {
                if (Traits::Same(m_Items[Position], Value))
                {
                    *Index = static_cast<UINT32>(Position);
                    *Found = TRUE;
                    break;
                }
            }
            return S_OK;
        }

        HRESULT
        Copy(
            _In_opt_ const ULONG *Version,
            _In_ UINT32 Start,
            _In_ UINT32 Capacity,
            _Out_writes_to_(Capacity, *Actual) Item *Items,
            _Out_ UINT32 *Actual) noexcept
        {
            UINT32 Copied = 0;

            *Actual = 0;

            std::lock_guard<std::mutex> Guard(m_Lock);
            if (Version && *Version != m_Version)
                return E_CHANGED_STATE;
            if (Start > m_Items.size())
                return E_BOUNDS;
            for (size_t Position = Start; Position < m_Items.size() && Copied < Capacity; Position++)
            {
                const HRESULT Status = Traits::Load(m_Items[Position], &Items[Copied]);
                if (FAILED(Status))
                {
                    for (UINT32 Index = 0; Index < Copied; Index++)
                        Traits::Drop(Items[Index]);
                    return Status;
                }
                Copied++;
            }
            *Actual = Copied;
            return S_OK;
        }

        HRESULT
        Set(
            _In_ UINT32 Index,
            _In_opt_ Item Value) noexcept
        {
            Slot Entry;
            const HRESULT Status = Traits::Store(Value, Entry);

            if (FAILED(Status))
                return Status;

            std::lock_guard<std::mutex> Guard(m_Lock);
            if (Index >= m_Items.size())
                return E_BOUNDS;
            m_Items[Index] = std::move(Entry);
            m_Version++;
            return S_OK;
        }

        HRESULT
        Insert(
            _In_ UINT32 Index,
            _In_opt_ Item Value) noexcept
        {
            Slot Entry;
            const HRESULT Status = Traits::Store(Value, Entry);

            if (FAILED(Status))
                return Status;

            std::lock_guard<std::mutex> Guard(m_Lock);
            if (Index > m_Items.size())
                return E_BOUNDS;
            try
            {
                m_Items.insert(m_Items.begin() + Index, std::move(Entry));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            m_Version++;
            return S_OK;
        }

        HRESULT
        Erase(
            _In_ UINT32 Index) noexcept
        {
            std::lock_guard<std::mutex> Guard(m_Lock);
            if (Index >= m_Items.size())
                return E_BOUNDS;
            m_Items.erase(m_Items.begin() + Index);
            m_Version++;
            return S_OK;
        }

        HRESULT
        Push(
            _In_opt_ Item Value,
            _Out_ UINT32 *Index) noexcept
        {
            Slot Entry;
            const HRESULT Status = Traits::Store(Value, Entry);

            if (FAILED(Status))
                return Status;

            std::lock_guard<std::mutex> Guard(m_Lock);
            try
            {
                m_Items.push_back(std::move(Entry));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            *Index = static_cast<UINT32>(m_Items.size() - 1);
            m_Version++;
            return S_OK;
        }

        HRESULT
        Pop(
            _Out_ UINT32 *Index) noexcept
        {
            std::lock_guard<std::mutex> Guard(m_Lock);
            if (m_Items.empty())
                return E_BOUNDS;
            m_Items.pop_back();
            *Index = static_cast<UINT32>(m_Items.size());
            m_Version++;
            return S_OK;
        }

        void
        Reset() noexcept
        {
            std::lock_guard<std::mutex> Guard(m_Lock);
            m_Items.clear();
            m_Version++;
        }

        HRESULT
        Replace(
            _In_ UINT32 Count,
            _In_reads_opt_(Count) Item *Items) noexcept
        {
            std::vector<Slot> Replacement;

            if (Count && !Items)
                return E_POINTER;
            try
            {
                Replacement.resize(Count);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            for (UINT32 Position = 0; Position < Count; Position++)
            {
                const HRESULT Status = Traits::Store(Items[Position], Replacement[Position]);
                if (FAILED(Status))
                    return Status;
            }

            std::lock_guard<std::mutex> Guard(m_Lock);
            m_Items.swap(Replacement);
            m_Version++;
            return S_OK;
        }

    private:
        std::mutex m_Lock;
        std::vector<Slot> m_Items;
        ULONG m_Version = 0;
    };

    struct StringTraits
    {
        using Item = HSTRING;
        using Slot = rt::String;
        using View = srch::IStringVectorView;
        using Iterable = srch::IStringIterable;
        using Iterator = srch::IStringIterator;

        static PCWSTR ViewName() noexcept { return L"Windows.Foundation.Collections.IVectorView`1<String>"; }
        static PCWSTR IteratorName() noexcept { return L"Windows.Foundation.Collections.IIterator`1<String>"; }

        static HRESULT
        Store(
            _In_opt_ HSTRING Value,
            _Inout_ rt::String &Target) noexcept
        {
            return Target.Duplicate(Value);
        }

        static HRESULT
        Load(
            _In_ const rt::String &Source,
            _Out_ HSTRING *Value) noexcept
        {
            return WindowsDuplicateString(Source.Get(), Value);
        }

        static void
        Drop(
            _In_opt_ HSTRING Value) noexcept
        {
            WindowsDeleteString(Value);
        }

        static bool
        Same(
            _In_ const rt::String &Source,
            _In_opt_ HSTRING Value) noexcept
        {
            INT32 Order = -1;
            return SUCCEEDED(WindowsCompareStringOrdinal(Source.Get(), Value, &Order)) && Order == 0;
        }
    };

    struct SuggestionTraits
    {
        using Item = srch::ISearchSuggestion *;
        using Slot = rt::ComPtr<srch::ISearchSuggestion>;
        using View = srch::ISuggestionVectorView;
        using Iterable = srch::ISuggestionIterable;
        using Iterator = srch::ISuggestionIterator;

        static PCWSTR ViewName() noexcept { return L"Windows.Foundation.Collections.IVectorView`1<Windows.ApplicationModel.Search.Core.SearchSuggestion>"; }
        static PCWSTR IteratorName() noexcept { return L"Windows.Foundation.Collections.IIterator`1<Windows.ApplicationModel.Search.Core.SearchSuggestion>"; }

        static HRESULT
        Store(
            _In_opt_ srch::ISearchSuggestion *Value,
            _Inout_ rt::ComPtr<srch::ISearchSuggestion> &Target) noexcept
        {
            Target = Value;
            return S_OK;
        }

        static HRESULT
        Load(
            _In_ const rt::ComPtr<srch::ISearchSuggestion> &Source,
            _Out_ srch::ISearchSuggestion **Value) noexcept
        {
            return Source.CopyTo(Value);
        }

        static void
        Drop(
            _In_opt_ srch::ISearchSuggestion *Value) noexcept
        {
            if (Value)
                Value->Release();
        }

        static bool
        Same(
            _In_ const rt::ComPtr<srch::ISearchSuggestion> &Source,
            _In_opt_ srch::ISearchSuggestion *Value) noexcept
        {
            return SameObject(Source.Get(), Value);
        }
    };

    template <class Traits>
    class ListIterator final : public rt::Object<ListIterator<Traits>, typename Traits::Iterator>
    {
    public:
        using Item = typename Traits::Item;

        static PCWSTR ClassName() noexcept { return Traits::IteratorName(); }

        ListIterator(
            _In_ IUnknown *Owner,
            _In_ ItemStore<Traits> *Store,
            _In_ ULONG Version) noexcept : m_Owner(Owner), m_Store(Store), m_Version(Version)
        {
        }

        STDMETHODIMP
        get_Current(
            Item *Current) override
        {
            if (!Current)
                return E_POINTER;
            *Current = nullptr;
            return m_Store->At(&m_Version, m_Position, Current);
        }

        STDMETHODIMP
        get_HasCurrent(
            boolean *HasCurrent) override
        {
            UINT32 Size = 0;

            if (!HasCurrent)
                return E_POINTER;
            *HasCurrent = FALSE;
            const HRESULT Status = m_Store->Size(&m_Version, &Size);
            if (SUCCEEDED(Status))
                *HasCurrent = m_Position < Size;
            return Status;
        }

        STDMETHODIMP
        MoveNext(
            boolean *HasCurrent) override
        {
            UINT32 Size = 0;

            if (!HasCurrent)
                return E_POINTER;
            *HasCurrent = FALSE;
            const HRESULT Status = m_Store->Size(&m_Version, &Size);
            if (FAILED(Status))
                return Status;
            if (m_Position < Size)
                m_Position++;
            *HasCurrent = m_Position < Size;
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Capacity,
            Item *Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            const HRESULT Status = m_Store->Copy(&m_Version, m_Position, Capacity, Items, Actual);
            if (SUCCEEDED(Status))
                m_Position += *Actual;
            return Status;
        }

    private:
        rt::ComPtr<IUnknown> m_Owner;
        ItemStore<Traits> *m_Store;
        ULONG m_Version;
        UINT32 m_Position = 0;
    };

    template <class Traits>
    class ListView final : public rt::Object<ListView<Traits>, typename Traits::View, typename Traits::Iterable>
    {
    public:
        using Item = typename Traits::Item;

        static PCWSTR ClassName() noexcept { return Traits::ViewName(); }

        ListView(
            _In_ IUnknown *Owner,
            _In_ ItemStore<Traits> *Store,
            _In_ ULONG Version) noexcept : m_Owner(Owner), m_Store(Store), m_Version(Version)
        {
        }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            Item *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return m_Store->At(&m_Version, Index, Value);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = 0;
            return m_Store->Size(&m_Version, Size);
        }

        STDMETHODIMP
        IndexOf(
            Item Value,
            UINT32 *Index,
            boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            return m_Store->Find(&m_Version, Value, Index, Found);
        }

        STDMETHODIMP
        GetMany(
            UINT32 Start,
            UINT32 Capacity,
            Item *Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            return m_Store->Copy(&m_Version, Start, Capacity, Items, Actual);
        }

        STDMETHODIMP
        First(
            typename Traits::Iterator **Iterator) override
        {
            return rt::MakeAs<typename Traits::Iterator>(new (std::nothrow) ListIterator<Traits>(m_Owner.Get(), m_Store, m_Version), Iterator);
        }

    private:
        rt::ComPtr<IUnknown> m_Owner;
        ItemStore<Traits> *m_Store;
        ULONG m_Version;
    };

    /* IVector<String>, standing in for the collection Windows makes through Windows.Foundation.Collections.Detail.Vector */
    class StringVector final : public rt::Object<StringVector, srch::IStringVector, srch::IStringIterable>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.Foundation.Collections.IVector`1<String>"; }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            HSTRING *Item) override
        {
            if (!Item)
                return E_POINTER;
            *Item = nullptr;
            return m_Store.At(nullptr, Index, Item);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            return m_Store.Size(nullptr, Size);
        }

        STDMETHODIMP
        GetView(
            srch::IStringVectorView **View) override
        {
            return rt::MakeAs<srch::IStringVectorView>(new (std::nothrow) ListView<StringTraits>(Identity(), &m_Store, m_Store.Version()), View);
        }

        STDMETHODIMP
        IndexOf(
            HSTRING Item,
            UINT32 *Index,
            boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            return m_Store.Find(nullptr, Item, Index, Found);
        }

        STDMETHODIMP
        SetAt(
            UINT32 Index,
            HSTRING Item) override
        {
            return m_Store.Set(Index, Item);
        }

        STDMETHODIMP
        InsertAt(
            UINT32 Index,
            HSTRING Item) override
        {
            return m_Store.Insert(Index, Item);
        }

        STDMETHODIMP
        RemoveAt(
            UINT32 Index) override
        {
            return m_Store.Erase(Index);
        }

        STDMETHODIMP
        Append(
            HSTRING Item) override
        {
            UINT32 Index;
            return m_Store.Push(Item, &Index);
        }

        STDMETHODIMP
        RemoveAtEnd() override
        {
            UINT32 Index;
            return m_Store.Pop(&Index);
        }

        STDMETHODIMP
        Clear() override
        {
            m_Store.Reset();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Start,
            UINT32 Capacity,
            HSTRING *Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            return m_Store.Copy(nullptr, Start, Capacity, Items, Actual);
        }

        STDMETHODIMP
        ReplaceAll(
            UINT32 Count,
            HSTRING *Items) override
        {
            return m_Store.Replace(Count, Items);
        }

        STDMETHODIMP
        First(
            srch::IStringIterator **Iterator) override
        {
            return rt::MakeAs<srch::IStringIterator>(new (std::nothrow) ListIterator<StringTraits>(Identity(), &m_Store, m_Store.Version()), Iterator);
        }

    private:
        ItemStore<StringTraits> m_Store;
    };

    class VectorChangedArgs final : public rt::Object<VectorChangedArgs, srch::IVectorChangedEventArgs>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.Foundation.Collections.IVectorChangedEventArgs"; }

        VectorChangedArgs(
            _In_ srch::CollectionChange Change,
            _In_ UINT32 Index) noexcept : m_Change(Change), m_Index(Index)
        {
        }

        STDMETHODIMP
        get_CollectionChange(
            srch::CollectionChange *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Change;
            return S_OK;
        }

        STDMETHODIMP
        get_Index(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Index;
            return S_OK;
        }

    private:
        srch::CollectionChange m_Change;
        UINT32 m_Index;
    };

    /* The observable vector of suggestions behind the manager's Suggestions */
    class SuggestionList final
        : public rt::Object<SuggestionList, srch::ISuggestionVector, srch::ISuggestionIterable, srch::ISuggestionObservableVector>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.Foundation.Collections.IObservableVector`1<Windows.ApplicationModel.Search.Core.SearchSuggestion>"; }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            srch::ISearchSuggestion **Item) override
        {
            if (!Item)
                return E_POINTER;
            *Item = nullptr;
            return m_Store.At(nullptr, Index, Item);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            return m_Store.Size(nullptr, Size);
        }

        STDMETHODIMP
        GetView(
            srch::ISuggestionVectorView **View) override
        {
            return rt::MakeAs<srch::ISuggestionVectorView>(new (std::nothrow) ListView<SuggestionTraits>(Identity(), &m_Store, m_Store.Version()), View);
        }

        STDMETHODIMP
        IndexOf(
            srch::ISearchSuggestion *Item,
            UINT32 *Index,
            boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            return m_Store.Find(nullptr, Item, Index, Found);
        }

        STDMETHODIMP
        SetAt(
            UINT32 Index,
            srch::ISearchSuggestion *Item) override
        {
            const HRESULT Status = m_Store.Set(Index, Item);
            if (SUCCEEDED(Status))
                Notify(srch::CollectionChangeItemChanged, Index);
            return Status;
        }

        STDMETHODIMP
        InsertAt(
            UINT32 Index,
            srch::ISearchSuggestion *Item) override
        {
            const HRESULT Status = m_Store.Insert(Index, Item);
            if (SUCCEEDED(Status))
                Notify(srch::CollectionChangeItemInserted, Index);
            return Status;
        }

        STDMETHODIMP
        RemoveAt(
            UINT32 Index) override
        {
            const HRESULT Status = m_Store.Erase(Index);
            if (SUCCEEDED(Status))
                Notify(srch::CollectionChangeItemRemoved, Index);
            return Status;
        }

        STDMETHODIMP
        Append(
            srch::ISearchSuggestion *Item) override
        {
            UINT32 Index;
            const HRESULT Status = m_Store.Push(Item, &Index);
            if (SUCCEEDED(Status))
                Notify(srch::CollectionChangeItemInserted, Index);
            return Status;
        }

        STDMETHODIMP
        RemoveAtEnd() override
        {
            UINT32 Index;
            const HRESULT Status = m_Store.Pop(&Index);
            if (SUCCEEDED(Status))
                Notify(srch::CollectionChangeItemRemoved, Index);
            return Status;
        }

        STDMETHODIMP
        Clear() override
        {
            m_Store.Reset();
            Notify(srch::CollectionChangeReset, 0);
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Start,
            UINT32 Capacity,
            srch::ISearchSuggestion **Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            return m_Store.Copy(nullptr, Start, Capacity, Items, Actual);
        }

        STDMETHODIMP
        ReplaceAll(
            UINT32 Count,
            srch::ISearchSuggestion **Items) override
        {
            const HRESULT Status = m_Store.Replace(Count, Items);
            if (SUCCEEDED(Status))
                Notify(srch::CollectionChangeReset, 0);
            return Status;
        }

        STDMETHODIMP
        First(
            srch::ISuggestionIterator **Iterator) override
        {
            return rt::MakeAs<srch::ISuggestionIterator>(new (std::nothrow) ListIterator<SuggestionTraits>(Identity(), &m_Store, m_Store.Version()), Iterator);
        }

        STDMETHODIMP
        add_VectorChanged(
            srch::ISuggestionVectorChangedHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Changed.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_VectorChanged(
            EventRegistrationToken Token) override
        {
            m_Changed.Remove(Token);
            return S_OK;
        }

    private:
        void
        Notify(
            _In_ srch::CollectionChange Change,
            _In_ UINT32 Index) noexcept
        {
            if (m_Changed.Empty())
                return;

            rt::ComPtr<VectorChangedArgs> Args = rt::Make<VectorChangedArgs>(Change, Index);
            if (!Args)
                return;
            m_Changed.Raise([&](srch::ISuggestionVectorChangedHandler *Handler) {
                return Handler->Invoke(static_cast<srch::ISuggestionObservableVector *>(this), Args.Get());
            });
        }

        ItemStore<SuggestionTraits> m_Store;
        HandlerList<srch::ISuggestionVectorChangedHandler> m_Changed;
    };

    /* Raises a bindable or IInspectable flavored change handler for a change of the inner vector */
    template <class Outer, class Handler>
    class ChangeForwarder final : public Classic<ChangeForwarder<Outer, Handler>, srch::ISuggestionVectorChangedHandler, true>
    {
    public:
        ChangeForwarder(
            _In_ IWeakReference *Owner,
            _In_ Handler *Target) noexcept : m_Owner(Owner), m_Target(Target)
        {
        }

        STDMETHODIMP
        Invoke(
            srch::ISuggestionObservableVector *Sender,
            srch::IVectorChangedEventArgs *Args) override
        {
            rt::ComPtr<IInspectable> Strong;

            UNREFERENCED_PARAMETER(Sender);

            m_Owner->Resolve(__uuidof(Outer), Strong.Put());
            if (!Strong)
                return S_OK;
            return m_Target->Invoke(reinterpret_cast<Outer *>(Strong.Get()), Args);
        }

    private:
        rt::ComPtr<IWeakReference> m_Owner;
        rt::ComPtr<Handler> m_Target;
    };

    /* IIterator<Object> over an IIterator<SearchSuggestion> */
    class ObjectIterator final : public rt::Object<ObjectIterator, srch::IObjectIterator>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.Foundation.Collections.IIterator`1<Object>"; }

        explicit ObjectIterator(
            _In_ srch::ISuggestionIterator *Inner) noexcept : m_Inner(Inner)
        {
        }

        STDMETHODIMP
        get_Current(
            IInspectable **Current) override
        {
            rt::ComPtr<srch::ISearchSuggestion> Item;

            if (!Current)
                return E_POINTER;
            *Current = nullptr;
            const HRESULT Status = m_Inner->get_Current(Item.Put());
            if (FAILED(Status) || !Item)
                return Status;
            return Item->QueryInterface(__uuidof(IInspectable), reinterpret_cast<void **>(Current));
        }

        STDMETHODIMP
        get_HasCurrent(
            boolean *HasCurrent) override
        {
            return m_Inner->get_HasCurrent(HasCurrent);
        }

        STDMETHODIMP
        MoveNext(
            boolean *HasCurrent) override
        {
            return m_Inner->MoveNext(HasCurrent);
        }

        STDMETHODIMP
        GetMany(
            UINT32 Capacity,
            IInspectable **Items,
            UINT32 *Actual) override
        {
            boolean HasCurrent = FALSE;
            UINT32 Copied = 0;

            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;

            HRESULT Status = m_Inner->get_HasCurrent(&HasCurrent);
            while (SUCCEEDED(Status) && HasCurrent && Copied < Capacity)
            {
                Status = get_Current(&Items[Copied]);
                if (FAILED(Status))
                    break;
                Copied++;
                Status = m_Inner->MoveNext(&HasCurrent);
            }
            if (FAILED(Status))
            {
                for (UINT32 Index = 0; Index < Copied; Index++)
                {
                    if (Items[Index])
                        Items[Index]->Release();
                    Items[Index] = nullptr;
                }
                return Status;
            }
            *Actual = Copied;
            return S_OK;
        }

    private:
        rt::ComPtr<srch::ISuggestionIterator> m_Inner;
    };

    /*
     * The manager's Suggestions: the inner observable vector seen as IObservableVector<SearchSuggestion>,
     * bindable and IInspectable vectors. Typed change handlers go straight to the inner vector.
     */
    class SuggestionVector final
        : public rt::Object<SuggestionVector, srch::ISuggestionObservableVector, srch::ISuggestionVector, srch::ISuggestionIterable,
                            rt::Cloaked<srch::IBindableObservableVector>, rt::Cloaked<srch::IObjectIterable>, rt::Cloaked<srch::IObjectVector>,
                            rt::Cloaked<srch::IObjectObservableVector>>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows::Foundation::Collections::IObservableVector"; }

        static std::span<const IID>
        IidList() noexcept
        {
            static constexpr IID List[] = { __uuidof(srch::ISuggestionObservableVector), __uuidof(IWeakReferenceSource),
                                            __uuidof(srch::ISuggestionVector), __uuidof(srch::ISuggestionIterable), __uuidof(IInspectable) };
            return List;
        }

        bool Agile() noexcept { return false; }

        HRESULT
        Initialize() noexcept
        {
            m_Inner = rt::Make<SuggestionList>();
            return m_Inner ? S_OK : E_OUTOFMEMORY;
        }

        /* IVector<SearchSuggestion> */
        STDMETHODIMP
        GetAt(
            UINT32 Index,
            srch::ISearchSuggestion **Item) override
        {
            return m_Inner->GetAt(Index, Item);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            return m_Inner->get_Size(Size);
        }

        STDMETHODIMP
        GetView(
            srch::ISuggestionVectorView **View) override
        {
            return m_Inner->GetView(View);
        }

        STDMETHODIMP
        IndexOf(
            srch::ISearchSuggestion *Item,
            UINT32 *Index,
            boolean *Found) override
        {
            return m_Inner->IndexOf(Item, Index, Found);
        }

        STDMETHODIMP
        SetAt(
            UINT32 Index,
            srch::ISearchSuggestion *Item) override
        {
            return m_Inner->SetAt(Index, Item);
        }

        STDMETHODIMP
        InsertAt(
            UINT32 Index,
            srch::ISearchSuggestion *Item) override
        {
            return m_Inner->InsertAt(Index, Item);
        }

        STDMETHODIMP
        RemoveAt(
            UINT32 Index) override
        {
            return m_Inner->RemoveAt(Index);
        }

        STDMETHODIMP
        Append(
            srch::ISearchSuggestion *Item) override
        {
            return m_Inner->Append(Item);
        }

        STDMETHODIMP
        RemoveAtEnd() override
        {
            return m_Inner->RemoveAtEnd();
        }

        STDMETHODIMP
        Clear() override
        {
            return m_Inner->Clear();
        }

        STDMETHODIMP
        GetMany(
            UINT32 Start,
            UINT32 Capacity,
            srch::ISearchSuggestion **Items,
            UINT32 *Actual) override
        {
            return m_Inner->GetMany(Start, Capacity, Items, Actual);
        }

        STDMETHODIMP
        ReplaceAll(
            UINT32 Count,
            srch::ISearchSuggestion **Items) override
        {
            return m_Inner->ReplaceAll(Count, Items);
        }

        /* IIterable<SearchSuggestion> */
        STDMETHODIMP
        First(
            srch::ISuggestionIterator **Iterator) override
        {
            return m_Inner->First(Iterator);
        }

        /* IObservableVector<SearchSuggestion> */
        STDMETHODIMP
        add_VectorChanged(
            srch::ISuggestionVectorChangedHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Inner->add_VectorChanged(Handler, Token);
        }

        /* Every flavor of handler is registered on the inner vector */
        STDMETHODIMP
        remove_VectorChanged(
            EventRegistrationToken Token) override
        {
            return m_Inner->remove_VectorChanged(Token);
        }

        /* IBindableObservableVector */
        STDMETHODIMP
        add_VectorChanged(
            srch::IBindableVectorChangedHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return ForwardChanges<srch::IBindableObservableVector>(Handler, Token);
        }

        /* IObservableVector<Object> */
        STDMETHODIMP
        add_VectorChanged(
            srch::IObjectVectorChangedHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return ForwardChanges<srch::IObjectObservableVector>(Handler, Token);
        }

        /* IIterable<Object> */
        STDMETHODIMP
        First(
            srch::IObjectIterator **Iterator) override
        {
            rt::ComPtr<srch::ISuggestionIterator> Inner;

            if (!Iterator)
                return E_POINTER;
            *Iterator = nullptr;
            const HRESULT Status = m_Inner->First(Inner.Put());
            if (FAILED(Status))
                return Status;
            return rt::MakeAs<srch::IObjectIterator>(new (std::nothrow) ObjectIterator(Inner.Get()), Iterator);
        }

        /* IVector<Object>: reads go to the inner vector, writes are not supported */
        STDMETHODIMP
        GetAt(
            UINT32 Index,
            IInspectable **Item) override
        {
            rt::ComPtr<srch::ISearchSuggestion> Suggestion;

            if (!Item)
                return E_POINTER;
            *Item = nullptr;
            const HRESULT Status = m_Inner->GetAt(Index, Suggestion.Put());
            if (FAILED(Status) || !Suggestion)
                return Status;
            return Suggestion->QueryInterface(__uuidof(IInspectable), reinterpret_cast<void **>(Item));
        }

        STDMETHODIMP
        GetView(
            srch::IObjectVectorView **View) override
        {
            if (!View)
                return E_POINTER;
            *View = nullptr;
            return E_NOTIMPL;
        }

        STDMETHODIMP
        IndexOf(
            IInspectable *Item,
            UINT32 *Index,
            boolean *Found) override
        {
            rt::ComPtr<srch::ISearchSuggestion> Suggestion;

            if (!Index || !Found)
                return E_POINTER;
            if (!Item || FAILED(Item->QueryInterface(__uuidof(srch::ISearchSuggestion), Suggestion.PutVoid())))
            {
                *Index = 0;
                *Found = FALSE;
                return S_OK;
            }
            return m_Inner->IndexOf(Suggestion.Get(), Index, Found);
        }

        STDMETHODIMP
        SetAt(
            UINT32 Index,
            IInspectable *Item) override
        {
            UNREFERENCED_PARAMETER(Index);
            UNREFERENCED_PARAMETER(Item);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        InsertAt(
            UINT32 Index,
            IInspectable *Item) override
        {
            UNREFERENCED_PARAMETER(Index);
            UNREFERENCED_PARAMETER(Item);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        Append(
            IInspectable *Item) override
        {
            UNREFERENCED_PARAMETER(Item);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Start,
            UINT32 Capacity,
            IInspectable **Items,
            UINT32 *Actual) override
        {
            UNREFERENCED_PARAMETER(Start);
            UNREFERENCED_PARAMETER(Capacity);
            UNREFERENCED_PARAMETER(Items);
            if (Actual)
                *Actual = 0;
            return E_NOTIMPL;
        }

        STDMETHODIMP
        ReplaceAll(
            UINT32 Count,
            IInspectable **Items) override
        {
            UNREFERENCED_PARAMETER(Count);
            UNREFERENCED_PARAMETER(Items);
            return E_NOTIMPL;
        }

    private:
        template <class Outer, class Handler>
        HRESULT
        ForwardChanges(
            _In_opt_ Handler *Target,
            _Out_ EventRegistrationToken *Token) noexcept
        {
            rt::ComPtr<IWeakReference> Owner;

            if (!Target)
                return E_INVALIDARG;
            HRESULT Status = GetWeakReference(Owner.Put());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<ChangeForwarder<Outer, Handler>> Forwarder = rt::Adopt(new (std::nothrow) ChangeForwarder<Outer, Handler>(Owner.Get(), Target));
            if (!Forwarder)
                return E_OUTOFMEMORY;
            return m_Inner->add_VectorChanged(Forwarder.Get(), Token);
        }

        rt::ComPtr<SuggestionList> m_Inner;
    };

    class PaneLinguisticDetails;

    /* Windows.ApplicationModel.Search.SearchQueryLinguisticDetails */
    class LinguisticDetails final
        : public rt::Object<LinguisticDetails, srch::ISearchQueryLinguisticDetails, rt::Cloaked<IQueryAlternatives>, rt::Cloaked<IQueryDetailsSetup>>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.ApplicationModel.Search.SearchQueryLinguisticDetails"; }

        static std::span<const IID>
        IidList() noexcept
        {
            static constexpr IID List[] = { __uuidof(IInspectable), __uuidof(IWeakReferenceSource), __uuidof(srch::ISearchQueryLinguisticDetails) };
            return List;
        }

        ~LinguisticDetails()
        {
            CoTaskMemFree(m_Query);
        }

        HRESULT
        Initialize(
            _In_opt_ srch::IStringIterable *Alternatives,
            _In_ UINT32 Start,
            _In_ UINT32 Length) noexcept
        {
            rt::ComPtr<srch::IStringIterator> Iterator;
            boolean HasCurrent = FALSE;

            m_Alternatives = rt::Make<StringVector>();
            if (!m_Alternatives)
                return E_OUTOFMEMORY;

            if (Alternatives)
            {
                HRESULT Status = Alternatives->First(Iterator.Put());
                if (SUCCEEDED(Status))
                    Status = Iterator->get_HasCurrent(&HasCurrent);
                while (SUCCEEDED(Status) && HasCurrent)
                {
                    rt::String Item;
                    Status = Iterator->get_Current(Item.Put());
                    if (SUCCEEDED(Status))
                        Status = m_Alternatives->Append(Item.Get());
                    if (SUCCEEDED(Status))
                        Status = Iterator->MoveNext(&HasCurrent);
                }
                if (FAILED(Status))
                    return Status;
            }

            m_Start = Start;
            m_Length = Length;
            return S_OK;
        }

        /* ISearchQueryLinguisticDetails */
        STDMETHODIMP
        get_QueryTextAlternatives(
            srch::IStringVectorView **Value) override
        {
            return m_Alternatives->GetView(Value);
        }

        STDMETHODIMP
        get_QueryTextCompositionStart(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Start;
            return S_OK;
        }

        STDMETHODIMP
        get_QueryTextCompositionLength(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Length;
            return S_OK;
        }

        /* IQueryAlternatives */
        STDMETHODIMP
        GetQuery(
            PWSTR *Query) override
        {
            return CopyText(m_Query ? m_Query : L"", Query);
        }

        STDMETHODIMP
        GetCompositionStart(
            UINT32 *Start) override
        {
            *Start = m_Start;
            return S_OK;
        }

        STDMETHODIMP
        GetCompositionLength(
            UINT32 *Length) override
        {
            *Length = m_Length;
            return S_OK;
        }

        STDMETHODIMP
        GetAlternativeCount(
            UINT32 *Count) override
        {
            return m_Alternatives->get_Size(Count);
        }

        STDMETHODIMP
        GetAlternative(
            UINT32 Index,
            PWSTR *Alternative) override
        {
            rt::String Item;

            *Alternative = nullptr;
            const HRESULT Status = m_Alternatives->GetAt(Index, Item.Put());
            if (FAILED(Status))
                return Status;
            return CopyText(WindowsGetStringRawBuffer(Item.Get(), nullptr), Alternative);
        }

        STDMETHODIMP
        JoinAlternatives(
            UINT32 Flags,
            PWSTR *Query) override
        {
            UNREFERENCED_PARAMETER(Flags);
            *Query = nullptr;
            return E_NOTIMPL;
        }

        /* IQueryDetailsSetup */
        STDMETHODIMP
        SetQuery(
            HSTRING Query) override
        {
            return AssignText(&m_Query, WindowsGetStringRawBuffer(Query, nullptr), SIZE_MAX);
        }

        STDMETHODIMP
        SetCompositionStart(
            UINT32 Start) override
        {
            m_Start = Start;
            return S_OK;
        }

        STDMETHODIMP
        SetCompositionLength(
            UINT32 Length) override
        {
            m_Length = Length;
            return S_OK;
        }

        STDMETHODIMP
        AddAlternative(
            HSTRING Alternative) override
        {
            return m_Alternatives->Append(Alternative);
        }

        STDMETHODIMP
        CopyAlternatives(
            PWSTR **Alternatives,
            ULONG *Count) override
        {
            UINT32 Size = 0;
            HRESULT Status;

            *Alternatives = nullptr;
            *Count = 0;
            Status = m_Alternatives->get_Size(&Size);
            if (FAILED(Status) || Size == 0)
                return Status;

            PWSTR *Array = static_cast<PWSTR *>(CoTaskMemAlloc(Size * sizeof(*Array)));
            if (!Array)
                return E_OUTOFMEMORY;
            ZeroMemory(Array, Size * sizeof(*Array));

            for (UINT32 Index = 0; Index < Size && SUCCEEDED(Status); Index++)
            {
                rt::String Item;
                Status = m_Alternatives->GetAt(Index, Item.Put());
                if (SUCCEEDED(Status))
                    Status = CopyText(WindowsGetStringRawBuffer(Item.Get(), nullptr), &Array[Index]);
            }
            if (FAILED(Status))
            {
                for (UINT32 Index = 0; Index < Size; Index++)
                    CoTaskMemFree(Array[Index]);
                CoTaskMemFree(Array);
                return Status;
            }
            *Alternatives = Array;
            *Count = Size;
            return S_OK;
        }

        STDMETHODIMP
        MakePaneDetails(
            IInspectable **Details) override;

    private:
        rt::ComPtr<StringVector> m_Alternatives;
        UINT32 m_Start = 0;
        UINT32 m_Length = 0;
        PWSTR m_Query = nullptr;
    };

    /* Windows.ApplicationModel.Search.SearchPaneQueryLinguisticDetails, made from a query with alternatives */
    class PaneLinguisticDetails final
        : public rt::Object<PaneLinguisticDetails, srch::ISearchPaneQueryLinguisticDetails, rt::Cloaked<ITextAlternatives>>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.ApplicationModel.Search.SearchPaneQueryLinguisticDetails"; }

        static constexpr ULONG WeakReferenceSlot = 1;

        HRESULT
        Initialize(
            _In_opt_ IQueryAlternatives *Source) noexcept
        {
            HRESULT Status;

            InitOnceInitialize(&m_Populated);
            if (!Source)
                return S_OK;

            m_Source = Source;
            Status = Source->GetCompositionStart(&m_Start);
            if (SUCCEEDED(Status))
                Status = Source->GetCompositionLength(&m_Length);
            if (SUCCEEDED(Status))
                Status = Source->GetAlternativeCount(&m_Count);
            return Status;
        }

        /* ISearchPaneQueryLinguisticDetails */
        STDMETHODIMP
        get_QueryTextAlternatives(
            srch::IStringVectorView **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (!InitOnceExecuteOnce(&m_Populated, PopulateOnce, this, nullptr))
                return LastErrorResult();
            return m_Alternatives->GetView(Value);
        }

        STDMETHODIMP
        get_QueryTextCompositionStart(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Start;
            return S_OK;
        }

        STDMETHODIMP
        get_QueryTextCompositionLength(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Length;
            return S_OK;
        }

        /* ITextAlternatives */
        STDMETHODIMP
        GetText(
            PWSTR *Text) override
        {
            *Text = nullptr;
            if (!m_Source)
                return E_UNEXPECTED;
            return m_Source->GetQuery(Text);
        }

        STDMETHODIMP_(UINT32) GetCompositionStart() override { return m_Start; }
        STDMETHODIMP_(UINT32) GetCompositionLength() override { return m_Length; }
        STDMETHODIMP_(UINT32) GetAlternativeCount() override { return m_Count; }

        STDMETHODIMP
        GetAlternative(
            UINT32 Index,
            PWSTR *Alternative) override
        {
            *Alternative = nullptr;
            if (!m_Source)
                return E_UNEXPECTED;
            return m_Source->GetAlternative(Index, Alternative);
        }

    private:
        static BOOL CALLBACK
        PopulateOnce(
            _Inout_ PINIT_ONCE Once,
            _Inout_opt_ PVOID Parameter,
            _Outptr_opt_ PVOID *Context)
        {
            UNREFERENCED_PARAMETER(Once);
            UNREFERENCED_PARAMETER(Context);

            if (!Parameter)
                return FALSE;
            return SUCCEEDED(static_cast<PaneLinguisticDetails *>(Parameter)->Populate());
        }

        /* Copies the alternatives into a vector the first time they are asked for */
        HRESULT
        Populate() noexcept
        {
            UINT32 Count = 0;
            HRESULT Status = S_OK;

            rt::ComPtr<StringVector> Alternatives = rt::Make<StringVector>();
            if (!Alternatives)
                return E_OUTOFMEMORY;

            if (m_Source)
            {
                Status = m_Source->GetAlternativeCount(&Count);
                for (UINT32 Index = 0; SUCCEEDED(Status) && Index < Count; Index++)
                {
                    PWSTR Text = nullptr;
                    Status = m_Source->GetAlternative(Index, &Text);
                    if (SUCCEEDED(Status) && !Text)
                        Status = E_POINTER;
                    if (SUCCEEDED(Status))
                    {
                        rt::String Item;
                        Status = Item.Set(Text);
                        if (SUCCEEDED(Status))
                            Status = Alternatives->Append(Item.Get());
                    }
                    CoTaskMemFree(Text);
                }
                if (FAILED(Status))
                    return Status;
            }

            m_Alternatives = Alternatives;
            return S_OK;
        }

        rt::ComPtr<IQueryAlternatives> m_Source;
        rt::ComPtr<StringVector> m_Alternatives;
        INIT_ONCE m_Populated = INIT_ONCE_STATIC_INIT;
        UINT32 m_Start = 0;
        UINT32 m_Length = 0;
        UINT32 m_Count = 0;
    };

    STDMETHODIMP
    LinguisticDetails::MakePaneDetails(
        IInspectable **Details)
    {
        *Details = nullptr;

        rt::ComPtr<PaneLinguisticDetails> Pane = rt::Make<PaneLinguisticDetails>();
        if (!Pane)
            return E_OUTOFMEMORY;
        const HRESULT Status = Pane->Initialize(static_cast<IQueryAlternatives *>(this));
        if (FAILED(Status))
            return Status;
        return Pane->QueryInterface(__uuidof(IInspectable), reinterpret_cast<void **>(Details));
    }

    HRESULT
    MakeLinguisticDetails(
        _In_opt_ srch::IStringIterable *Alternatives,
        _In_ UINT32 Start,
        _In_ UINT32 Length,
        _Outptr_ srch::ISearchQueryLinguisticDetails **Details) noexcept
    {
        *Details = nullptr;

        rt::ComPtr<LinguisticDetails> Created = rt::Make<LinguisticDetails>();
        if (!Created)
            return E_OUTOFMEMORY;
        const HRESULT Status = Created->Initialize(Alternatives, Start, Length);
        if (FAILED(Status))
            return Status;
        *Details = Created.Detach();
        return S_OK;
    }

    class LinguisticDetailsFactory final : public rt::ActivationFactory<LinguisticDetailsFactory, srch::ISearchQueryLinguisticDetailsFactory>
    {
    public:
        static PCWSTR ClassName() noexcept { return L""; }

        STDMETHODIMP
        CreateInstance(
            srch::IStringIterable *QueryTextAlternatives,
            UINT32 QueryTextCompositionStart,
            UINT32 QueryTextCompositionLength,
            srch::ISearchQueryLinguisticDetails **Value) override
        {
            if (!Value)
                return E_POINTER;
            return MakeLinguisticDetails(QueryTextAlternatives, QueryTextCompositionStart, QueryTextCompositionLength, Value);
        }
    };

    /* One entry of a SearchSuggestionCollection */
    class TypeAheadEntry final : public Classic<TypeAheadEntry, ITypeAheadSuggestion, false>
    {
    public:
        ~TypeAheadEntry()
        {
            CoTaskMemFree(m_Text);
            CoTaskMemFree(m_DetailText);
            CoTaskMemFree(m_ImageAlternateText);
            CoTaskMemFree(m_Tag);
        }

        /* A query suggestion, or a separator with an optional label */
        HRESULT
        InitializeText(
            _In_opt_ HSTRING Text,
            _In_ BOOL Separator) noexcept
        {
            m_Separator = Separator;
            if (WindowsIsStringEmpty(Text))
                return AssignText(&m_Text, L"", SIZE_MAX);
            return AssignText(&m_Text, WindowsGetStringRawBuffer(Text, nullptr), SuggestionTextLimit);
        }

        HRESULT
        InitializeResult(
            _In_opt_ HSTRING Text,
            _In_opt_ HSTRING DetailText,
            _In_opt_ HSTRING Tag,
            _In_ IUnknown *Image,
            _In_opt_ HSTRING ImageAlternateText) noexcept
        {
            HRESULT Status;

            m_Result = TRUE;
            if (WindowsIsStringEmpty(Text))
                return E_INVALIDARG;

            Status = AssignText(&m_Text, WindowsGetStringRawBuffer(Text, nullptr), SuggestionTextLimit);
            if (SUCCEEDED(Status))
                Status = AssignText(&m_DetailText, WindowsGetStringRawBuffer(DetailText, nullptr), SuggestionTextLimit);
            if (SUCCEEDED(Status))
                Status = AssignText(&m_ImageAlternateText, WindowsGetStringRawBuffer(ImageAlternateText, nullptr), SuggestionTextLimit);
            if (SUCCEEDED(Status))
                Status = AssignText(&m_Tag, WindowsGetStringRawBuffer(Tag, nullptr), SIZE_MAX);
            if (SUCCEEDED(Status))
                m_Image = Image;
            return Status;
        }

        STDMETHODIMP
        GetText(
            PWSTR *Text) override
        {
            return Hand(m_Text, Text);
        }

        STDMETHODIMP
        GetTag(
            PWSTR *Tag) override
        {
            return Hand(m_Tag, Tag);
        }

        STDMETHODIMP
        GetDetailText(
            PWSTR *Text) override
        {
            return Hand(m_DetailText, Text);
        }

        STDMETHODIMP
        GetImageSource(
            REFIID Iid,
            void **Image) override
        {
            *Image = nullptr;
            if (!m_Image)
                return E_FAIL;
            return m_Image->QueryInterface(Iid, Image);
        }

        STDMETHODIMP
        GetImageAlternateText(
            PWSTR *Text) override
        {
            return Hand(m_ImageAlternateText, Text);
        }

        STDMETHODIMP
        IsSeparator(
            BOOL *Separator) override
        {
            *Separator = m_Separator;
            return S_OK;
        }

        STDMETHODIMP
        IsResultItem(
            BOOL *Result) override
        {
            *Result = m_Result;
            return S_OK;
        }

        /* Entries made by apps never carry a shell item or a query string */
        STDMETHODIMP
        GetShellItem(
            REFIID Iid,
            void **Item) override
        {
            UNREFERENCED_PARAMETER(Iid);
            *Item = nullptr;
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        }

        STDMETHODIMP
        GetQueryString(
            PWSTR *Query) override
        {
            *Query = nullptr;
            return E_FAIL;
        }

    private:
        static HRESULT
        Hand(
            _In_opt_ PCWSTR Source,
            _Outptr_result_maybenull_ PWSTR *Copy) noexcept
        {
            *Copy = nullptr;
            if (!Source)
                return E_FAIL;
            return CopyText(Source, Copy);
        }

        PWSTR m_Text = nullptr;
        PWSTR m_DetailText = nullptr;
        PWSTR m_ImageAlternateText = nullptr;
        PWSTR m_Tag = nullptr;
        rt::ComPtr<IUnknown> m_Image;
        BOOL m_Separator = FALSE;
        BOOL m_Result = FALSE;
    };

    /* Windows.ApplicationModel.Search.SearchSuggestionCollection */
    class SuggestionCollection final
        : public rt::Object<SuggestionCollection, srch::ISearchSuggestionCollection, rt::Cloaked<ISuggestionCollectionSetup>>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.ApplicationModel.Search.SearchSuggestionCollection"; }

        explicit SuggestionCollection(
            _In_ bool AllowEmptySeparator) noexcept : m_AllowEmptySeparator(AllowEmptySeparator)
        {
            InitializeSRWLock(&m_Lock);
        }

        ~SuggestionCollection()
        {
            for (ITypeAheadSuggestion *Entry : m_Entries)
                Entry->Release();
        }

        void
        MakeImmutable() noexcept
        {
            AcquireSRWLockExclusive(&m_Lock);
            m_Mutable = false;
            ReleaseSRWLockExclusive(&m_Lock);
        }

        /* The entries stay owned by the collection, which no longer changes */
        void
        Entries(
            _Out_ UINT32 *Count,
            _Outptr_result_maybenull_ ITypeAheadSuggestion ***Items) noexcept
        {
            *Count = static_cast<UINT32>(m_Entries.size());
            *Items = m_Entries.empty() ? nullptr : m_Entries.data();
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            AcquireSRWLockShared(&m_Lock);
            *Value = static_cast<UINT32>(m_Entries.size());
            ReleaseSRWLockShared(&m_Lock);
            return S_OK;
        }

        STDMETHODIMP
        AppendQuerySuggestion(
            HSTRING Text) override
        {
            HRESULT Status = S_OK;

            AcquireSRWLockExclusive(&m_Lock);
            if (!m_Mutable)
            {
                Status = Immutable();
            }
            else if (m_Entries.size() < MaxSuggestions)
            {
                rt::ComPtr<TypeAheadEntry> Entry = rt::Adopt(new (std::nothrow) TypeAheadEntry());
                if (!Entry)
                    Status = E_OUTOFMEMORY;
                else if (SUCCEEDED(Entry->InitializeText(Text, FALSE)))
                    Status = Keep(Entry.Get());
            }
            ReleaseSRWLockExclusive(&m_Lock);
            return Status;
        }

        STDMETHODIMP
        AppendQuerySuggestions(
            srch::IStringIterable *Suggestions) override
        {
            rt::ComPtr<srch::IStringIterator> Iterator;
            boolean HasCurrent = FALSE;

            if (!Suggestions)
            {
                RoOriginateErrorW(E_POINTER, 11, L"suggestions");
                return E_POINTER;
            }
            if (!m_Mutable)
                return Immutable();

            HRESULT Status = Suggestions->First(Iterator.Put());
            if (SUCCEEDED(Status))
                Status = Iterator->get_HasCurrent(&HasCurrent);
            while (SUCCEEDED(Status) && HasCurrent)
            {
                rt::String Text;
                Status = Iterator->get_Current(Text.Put());
                if (SUCCEEDED(Status))
                    Status = AppendQuerySuggestion(Text.Get());
                if (SUCCEEDED(Status))
                    Status = Iterator->MoveNext(&HasCurrent);
            }
            return Status;
        }

        STDMETHODIMP
        AppendResultSuggestion(
            HSTRING Text,
            HSTRING DetailText,
            HSTRING Tag,
            IUnknown *Image,
            HSTRING ImageAlternateText) override
        {
            HRESULT Status = S_OK;

            if (!Image)
            {
                RoOriginateErrorW(E_POINTER, 5, L"image");
                return E_POINTER;
            }

            AcquireSRWLockExclusive(&m_Lock);
            if (!m_Mutable)
            {
                Status = Immutable();
            }
            else if (m_Entries.size() < MaxSuggestions)
            {
                rt::ComPtr<TypeAheadEntry> Entry = rt::Adopt(new (std::nothrow) TypeAheadEntry());
                if (!Entry)
                    Status = E_OUTOFMEMORY;
                else if (SUCCEEDED(Entry->InitializeResult(Text, DetailText, Tag, Image, ImageAlternateText)))
                    Status = Keep(Entry.Get());
            }
            ReleaseSRWLockExclusive(&m_Lock);
            return Status;
        }

        STDMETHODIMP
        AppendSearchSeparator(
            HSTRING Label) override
        {
            HRESULT Status = S_OK;

            AcquireSRWLockExclusive(&m_Lock);
            if (!m_Mutable)
            {
                Status = Immutable();
            }
            else if (m_Entries.size() < MaxSuggestions)
            {
                if (!m_AllowEmptySeparator && WindowsIsStringEmpty(Label))
                {
                    Status = E_INVALIDARG;
                }
                else
                {
                    rt::ComPtr<TypeAheadEntry> Entry = rt::Adopt(new (std::nothrow) TypeAheadEntry());
                    if (!Entry)
                        Status = E_OUTOFMEMORY;
                    else
                        Status = Entry->InitializeText(Label, TRUE);
                    if (SUCCEEDED(Status))
                        Status = Keep(Entry.Get());
                }
            }
            ReleaseSRWLockExclusive(&m_Lock);
            return Status;
        }

        /* Returns the new reference count of the entry on success, as Windows does */
        STDMETHODIMP
        AppendSuggestion(
            ITypeAheadSuggestion *Suggestion) override
        {
            HRESULT Status = S_OK;

            if (!Suggestion)
            {
                RoOriginateErrorW(E_POINTER, 11, L"pSuggestion");
                return E_POINTER;
            }

            AcquireSRWLockExclusive(&m_Lock);
            if (!m_Mutable)
            {
                Status = Immutable();
            }
            else if (m_Entries.size() < MaxSuggestions)
            {
                try
                {
                    m_Entries.push_back(Suggestion);
                    Status = static_cast<HRESULT>(Suggestion->AddRef());
                }
                catch (...)
                {
                    Status = E_OUTOFMEMORY;
                }
            }
            ReleaseSRWLockExclusive(&m_Lock);
            return Status;
        }

    private:
        static HRESULT
        Immutable() noexcept
        {
            RoOriginateError(E_ILLEGAL_METHOD_CALL, nullptr);
            return E_ILLEGAL_METHOD_CALL;
        }

        HRESULT
        Keep(
            _In_ ITypeAheadSuggestion *Entry) noexcept
        {
            try
            {
                m_Entries.push_back(Entry);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            Entry->AddRef();
            return S_OK;
        }

        SRWLOCK m_Lock;
        std::vector<ITypeAheadSuggestion *> m_Entries;
        bool m_Mutable = true;
        bool m_AllowEmptySeparator;
    };

    /*
     * Where a request hands its suggestions. The manager is not agile: the same context uses it
     * directly, others go through the global interface table when it could be registered there.
     */
    class SinkHolder
    {
    public:
        void
        Hold(
            _In_opt_ ISuggestionSink *Sink) noexcept
        {
            std::lock_guard<std::mutex> Guard(m_Lock);
            m_Direct = Sink;
            m_Context = 0;
            m_Global.Reset();
            if (!Sink)
                return;
            CoGetContextToken(&m_Context);
            m_Global.Register(Sink);
        }

        rt::ComPtr<ISuggestionSink>
        Get() noexcept
        {
            ULONG_PTR Context = 0;

            std::lock_guard<std::mutex> Guard(m_Lock);
            if (!m_Direct)
                return nullptr;
            if (SUCCEEDED(CoGetContextToken(&Context)) && Context == m_Context)
                return m_Direct;
            return m_Global.Get();
        }

        void
        Reset() noexcept
        {
            std::lock_guard<std::mutex> Guard(m_Lock);
            m_Direct.Reset();
            m_Global.Reset();
        }

    private:
        std::mutex m_Lock;
        rt::ComPtr<ISuggestionSink> m_Direct;
        ULONG_PTR m_Context = 0;
        rt::GlobalPtr<ISuggestionSink> m_Global;
    };

    class SuggestionsRequest;

    /* Windows.ApplicationModel.Search.SearchSuggestionsRequestDeferral */
    class SuggestionsDeferral final : public rt::Object<SuggestionsDeferral, srch::ISearchSuggestionsRequestDeferral>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.ApplicationModel.Search.SearchSuggestionsRequestDeferral"; }

        explicit SuggestionsDeferral(
            _In_ IWeakReference *Request) noexcept : m_Request(Request)
        {
        }

        STDMETHODIMP
        Complete() override
        {
            rt::ComPtr<ISuggestionsRequestCompletion> Request;

            m_Request->Resolve(__uuidof(ISuggestionsRequestCompletion), reinterpret_cast<IInspectable **>(Request.Put()));
            if (!Request)
                return S_OK;
            return Request->Complete();
        }

    private:
        rt::ComPtr<IWeakReference> m_Request;
    };

    /* Windows.ApplicationModel.Search.SearchSuggestionsRequest */
    class SuggestionsRequest final
        : public rt::Object<SuggestionsRequest, srch::ISearchSuggestionsRequest, rt::Cloaked<ISuggestionsRequestCompletion>>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.ApplicationModel.Search.SearchSuggestionsRequest"; }

        ~SuggestionsRequest()
        {
            CoTaskMemFree(m_Query);
        }

        HRESULT
        Initialize(
            _In_ PCWSTR Query,
            _In_opt_ ISuggestionSink *Sink,
            _In_ bool AllowEmptySeparator) noexcept
        {
            m_Done = false;
            HRESULT Status = AssignText(&m_Query, Query, SIZE_MAX);
            if (FAILED(Status))
                return Status;

            m_Collection = rt::Make<SuggestionCollection>(AllowEmptySeparator);
            if (!m_Collection)
                return E_OUTOFMEMORY;
            m_Sink.Hold(Sink);
            return S_OK;
        }

        bool IsDone() noexcept { return m_Done.load(); }

        bool
        IsDeferred() noexcept
        {
            std::lock_guard<std::mutex> Guard(m_Lock);
            return m_Deferral != nullptr;
        }

        void
        Cancel() noexcept
        {
            m_Done = true;
            m_Sink.Reset();
        }

        STDMETHODIMP
        get_IsCanceled(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Done.load();
            return S_OK;
        }

        STDMETHODIMP
        get_SearchSuggestionCollection(
            srch::ISearchSuggestionCollection **Collection) override
        {
            if (!Collection)
                return E_POINTER;
            *Collection = m_Collection.Get();
            m_Collection->AddRef();
            return S_OK;
        }

        STDMETHODIMP
        GetDeferral(
            srch::ISearchSuggestionsRequestDeferral **Deferral) override
        {
            rt::ComPtr<IWeakReference> Self;

            if (!Deferral)
                return E_POINTER;
            *Deferral = nullptr;

            std::lock_guard<std::mutex> Guard(m_Lock);
            if (!m_Deferral)
            {
                HRESULT Status = GetWeakReference(Self.Put());
                if (FAILED(Status))
                    return Status;
                m_Deferral = rt::Make<SuggestionsDeferral>(Self.Get());
                if (!m_Deferral)
                    return E_OUTOFMEMORY;
            }
            return m_Deferral.CopyTo(Deferral);
        }

        /* Freezes the collection and hands it to the manager once */
        STDMETHODIMP
        Complete() override
        {
            ITypeAheadSuggestion **Items;
            UINT32 Count;

            if (m_Done.exchange(true))
                return S_OK;

            m_Collection->MakeImmutable();
            m_Collection->Entries(&Count, &Items);
            if (rt::ComPtr<ISuggestionSink> Sink = m_Sink.Get())
                Sink->SetSuggestionsForQuery(m_Query, Items, Count);
            m_Sink.Reset();
            return S_OK;
        }

    private:
        std::atomic<bool> m_Done{ false };
        PWSTR m_Query = nullptr;
        rt::ComPtr<SuggestionCollection> m_Collection;
        SinkHolder m_Sink;
        std::mutex m_Lock;
        rt::ComPtr<srch::ISearchSuggestionsRequestDeferral> m_Deferral;
    };

    /* Windows.ApplicationModel.Search.Core.SearchSuggestionsRequestedEventArgs */
    class SuggestionsRequestedArgs final : public rt::Object<SuggestionsRequestedArgs, ISuggestionsRequestedControl>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.ApplicationModel.Search.Core.SearchSuggestionsRequestedEventArgs"; }

        static std::span<const IID>
        IidList() noexcept
        {
            static constexpr IID List[] = { __uuidof(srch::ISearchSuggestionsRequestedEventArgs), __uuidof(IWeakReferenceSource),
                                            __uuidof(ISuggestionsRequestedControl) };
            return List;
        }

        HRESULT
        QueryExtra(
            _In_ REFIID Iid,
            _Outptr_ void **Result) noexcept
        {
            if (!IsEqualIID(Iid, __uuidof(srch::ISearchSuggestionsRequestedEventArgs)))
                return E_NOINTERFACE;
            *Result = static_cast<srch::ISearchSuggestionsRequestedEventArgs *>(this);
            AddRef();
            return S_OK;
        }

        HRESULT
        Initialize(
            _In_ IQueryAlternatives *Alternatives,
            _In_ PCWSTR Language,
            _In_opt_ ISuggestionSink *Sink) noexcept
        {
            PWSTR Query = nullptr;

            HRESULT Status = Alternatives->GetQuery(&Query);
            if (SUCCEEDED(Status))
                Status = m_Query.Set(Query);
            if (SUCCEEDED(Status))
                Status = m_Language.Set(Language);
            if (SUCCEEDED(Status))
            {
                m_Request = rt::Make<SuggestionsRequest>();
                if (!m_Request)
                    Status = E_OUTOFMEMORY;
                else
                    Status = m_Request->Initialize(Query, Sink, true);
            }
            if (SUCCEEDED(Status))
                m_Alternatives = Alternatives;
            CoTaskMemFree(Query);
            return Status;
        }

        STDMETHODIMP
        get_QueryText(
            HSTRING *Value) override
        {
            return m_Query.CopyTo(Value);
        }

        STDMETHODIMP
        get_Language(
            HSTRING *Value) override
        {
            return m_Language.CopyTo(Value);
        }

        STDMETHODIMP
        get_LinguisticDetails(
            srch::ISearchQueryLinguisticDetails **Value) override
        {
            return m_Alternatives->QueryInterface(__uuidof(srch::ISearchQueryLinguisticDetails), reinterpret_cast<void **>(Value));
        }

        STDMETHODIMP
        get_Request(
            srch::ISearchSuggestionsRequest **Value) override
        {
            return m_Request->QueryInterface(__uuidof(srch::ISearchSuggestionsRequest), reinterpret_cast<void **>(Value));
        }

        STDMETHODIMP
        CompleteIfNotDeferred() override
        {
            if (!m_Request->IsDeferred())
                m_Request->Complete();
            return S_OK;
        }

        STDMETHODIMP_(BOOL) IsComplete() override { return m_Request->IsDone(); }

        STDMETHODIMP
        Cancel() override
        {
            m_Request->Cancel();
            return S_OK;
        }

    private:
        rt::String m_Query;
        rt::String m_Language;
        rt::ComPtr<IQueryAlternatives> m_Alternatives;
        rt::ComPtr<SuggestionsRequest> m_Request;
    };

    /* Windows.ApplicationModel.Search.Core.RequestingFocusOnKeyboardInputEventArgs */
    class FocusRequestedArgs final : public rt::Object<FocusRequestedArgs, srch::IRequestingFocusOnKeyboardInputEventArgs>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.ApplicationModel.Search.Core.RequestingFocusOnKeyboardInputEventArgs"; }
    };

    /*
     * Type to search: a message hook of the calling thread that takes typing meant for a search box
     * out of the queue and hands it to the target.
     */
    struct TypeToSearchState
    {
        HHOOK Hook = nullptr;
        rt::ComPtr<ITypeToSearchTarget> Target;
        TW_TYPE_TO_SEARCH_MESSAGE *Buffer = nullptr;
        TW_TYPE_TO_SEARCH_MESSAGE *Next = nullptr;
        bool InCallback = false;
        bool TeardownPending = false;
        UINT PasteMessage = 0;
        UINT PacketMessage = 0;
        UINT Options = 0;
    };

    INIT_ONCE TypeToSearchSlotOnce = INIT_ONCE_STATIC_INIT;
    DWORD TypeToSearchSlotIndex = TLS_OUT_OF_INDEXES;

    BOOL CALLBACK
    AllocateTypeToSearchSlot(
        _Inout_ PINIT_ONCE Once,
        _Inout_opt_ PVOID Parameter,
        _Outptr_opt_ PVOID *Context)
    {
        UNREFERENCED_PARAMETER(Once);
        UNREFERENCED_PARAMETER(Parameter);
        UNREFERENCED_PARAMETER(Context);

        TypeToSearchSlotIndex = TlsAlloc();
        return TRUE;
    }

    TypeToSearchState *
    CurrentTypeToSearch(
        _In_ bool Create) noexcept
    {
        InitOnceExecuteOnce(&TypeToSearchSlotOnce, AllocateTypeToSearchSlot, nullptr, nullptr);
        if (TypeToSearchSlotIndex == TLS_OUT_OF_INDEXES)
            return nullptr;

        TypeToSearchState *State = static_cast<TypeToSearchState *>(TlsGetValue(TypeToSearchSlotIndex));
        if (State || !Create)
            return State;

        State = new (std::nothrow) TypeToSearchState();
        if (State && !TlsSetValue(TypeToSearchSlotIndex, State))
        {
            delete State;
            State = nullptr;
        }
        return State;
    }

    void
    ClearTypeToSearch(
        _Inout_ TypeToSearchState *State) noexcept
    {
        delete[] State->Buffer;
        State->Buffer = nullptr;
        State->Next = nullptr;
        State->Target.Reset();
        if (State->Hook)
        {
            UnhookWindowsHookEx(State->Hook);
            State->Hook = nullptr;
        }
    }

    /* Stops type to search on this thread, or once the running hook call returns */
    void
    StopTypeToSearch() noexcept
    {
        TypeToSearchState *State = CurrentTypeToSearch(false);

        if (!State)
            return;
        if (State->InCallback)
        {
            State->TeardownPending = true;
            return;
        }
        ClearTypeToSearch(State);
        TlsSetValue(TypeToSearchSlotIndex, nullptr);
        delete State;
    }

    bool
    StartsTypeToSearch(
        _In_ const MSG *Message) noexcept
    {
        if (GetKeyState(VK_RWIN) < 0 || GetKeyState(VK_LWIN) < 0)
            return false;
        if (GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) >= 0)
            return false;
        if (Message->message != WM_KEYDOWN && (Message->message != WM_SYSKEYDOWN || GetKeyState(VK_MENU) < 0))
            return false;
        if (static_cast<UINT>(Message->wParam) >= KeyTable.size())
            return false;
        return (KeyTable[static_cast<UINT>(Message->wParam)] & KeyStarts) != 0;
    }

    bool
    ForwardsKey(
        _In_ UINT VirtualKey) noexcept
    {
        return VirtualKey < KeyTable.size() && (KeyTable[VirtualKey] & KeyForwards) != 0;
    }

    bool
    IsPasteMessage(
        _In_ const MSG *Message) noexcept
    {
        const bool Control = GetKeyState(VK_CONTROL) < 0;
        const bool Shift = GetKeyState(VK_SHIFT) < 0;

        if (Message->message == WM_CHAR && Message->wParam == 0x16)
            return true;
        if (Message->message != WM_KEYDOWN)
            return false;
        if (Message->wParam == 'V' && Control && !Shift)
            return true;
        return Message->wParam == VK_INSERT && Shift && !Control;
    }

    /* Turns a VK_PACKET key down into the private character message, or drops it */
    void
    TranslatePacket(
        _In_ const TypeToSearchState *State,
        _Inout_ MSG *Message) noexcept
    {
        BYTE Keys[256];
        WCHAR Character = UNICODE_NULL;

        if (GetKeyboardState(Keys) &&
            ToUnicodeEx(static_cast<UINT>(Message->wParam), 0, Keys, &Character, 1, 0, GetKeyboardLayout(GetCurrentThreadId())) == 1)
        {
            Message->message = State->PacketMessage;
            Message->wParam = Character;
            return;
        }
        Message->message = WM_NULL;
        Message->wParam = 0;
        Message->lParam = 0;
    }

    void
    CaptureKeys(
        _Inout_ TW_TYPE_TO_SEARCH_MESSAGE *Entry) noexcept
    {
        Entry->ThreadId = GetCurrentThreadId();
        Entry->KeyCount = TwTrackedKeyCount;
        for (UINT Index = 0; Index < TwTrackedKeyCount; Index++)
        {
            Entry->Keys[Index].VirtualKey = TrackedKeys[Index];
            Entry->Keys[Index].State = GetKeyState(TrackedKeys[Index]);
        }
    }

    LRESULT CALLBACK
    TypeToSearchHook(
        _In_ int Code,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        TypeToSearchState *State = CurrentTypeToSearch(false);
        MSG *Message = reinterpret_cast<MSG *>(LParam);
        bool Starts = false;
        bool Paste = false;

        if (!State || !State->Target)
            return CallNextHookEx(nullptr, Code, WParam, LParam);

        if (Code >= 0 && WParam == PM_REMOVE)
        {
            Starts = StartsTypeToSearch(Message);
            Paste = State->Target->AcceptsPaste() && IsPasteMessage(Message);
        }
        const bool Packet = Message->message == WM_KEYDOWN && Message->wParam == VK_PACKET;

        bool Take = Starts || Paste;
        if (Take)
        {
            GUITHREADINFO Info = {};
            Info.cbSize = sizeof(Info);
            GetGUIThreadInfo(GetCurrentThreadId(), &Info);
            if ((Info.flags & MenuModeFlags) || static_cast<size_t>(State->Next - State->Buffer) >= TypeToSearchCapacity)
                Take = false;
        }

        if (!Take)
        {
            if (!State->Target->SwallowsSpace())
                return CallNextHookEx(State->Hook, Code, WParam, LParam);
            if (Message->message == WM_KEYDOWN)
            {
                if (Message->wParam != VK_SPACE)
                    return CallNextHookEx(State->Hook, Code, WParam, LParam);
            }
            else if (Message->message != WM_CHAR || (GetKeyState(VK_RWIN) >= 0 && GetKeyState(VK_LWIN) >= 0))
            {
                return CallNextHookEx(State->Hook, Code, WParam, LParam);
            }
            Message->message = WM_NULL;
            return 0;
        }

        if (State->Options & TypeToSearchNotifyOnly)
        {
            State->Target->BeginTypeToSearch(Message->hwnd);
            return CallNextHookEx(State->Hook, Code, WParam, LParam);
        }

        const bool Outermost = State->Next == State->Buffer;
        const HWND Window = Message->hwnd;
        if (Outermost)
            State->InCallback = true;

        TW_TYPE_TO_SEARCH_MESSAGE *Entry = State->Next;
        if (Paste)
        {
            Entry->Message.hwnd = Window;
            Entry->Message.message = State->PasteMessage;
            Entry->Message.wParam = 0;
            Entry->Message.lParam = 0;
        }
        else
        {
            Entry->Message = *Message;
            if (Packet)
                TranslatePacket(State, &Entry->Message);
        }
        CaptureKeys(Entry);
        State->Next++;

        if (Outermost)
            State->Target->BeginTypeToSearch(Window);

        for (;;)
        {
            bool Forwarded = false;

            /* Keys typed meanwhile follow; anything else in the keyboard range is dropped */
            while (static_cast<size_t>(State->Next - State->Buffer) < TypeToSearchCapacity &&
                   PeekMessageW(&State->Next->Message, nullptr, WM_KEYDOWN, WM_KEYLAST, TypeToSearchPeekInput))
            {
                MSG *Peeked = &State->Next->Message;
                if (Peeked->message != WM_KEYDOWN && Peeked->message != WM_SYSKEYDOWN)
                    continue;
                if (!ForwardsKey(static_cast<UINT>(Peeked->wParam)))
                    continue;
                if (Peeked->message == WM_KEYDOWN && Peeked->wParam == VK_PACKET)
                    TranslatePacket(State, Peeked);
                Forwarded = true;
                CaptureKeys(State->Next);
                State->Next++;
            }

            /* A nested call only queues; the outermost one delivers */
            if (!Outermost)
                break;

            TW_TYPE_TO_SEARCH_MESSAGE *Start = State->Buffer;
            TW_TYPE_TO_SEARCH_MESSAGE *End;
            do
            {
                End = State->Next;
                State->Target->HandleTypeToSearchMessages(Start, static_cast<UINT32>(End - Start));
                Start = End;
            } while (End != State->Next);
            State->Next = State->Buffer;

            if (Forwarded && GetForegroundWindow() == Window)
                continue;

            State->Target->EndTypeToSearch(State->Buffer);
            State->InCallback = false;
            if (State->TeardownPending)
            {
                State->TeardownPending = false;
                StopTypeToSearch();
            }
            break;
        }

        Message->message = WM_NULL;
        return 0;
    }

    HRESULT
    StartTypeToSearch(
        _In_ UINT Options,
        _In_ ITypeToSearchTarget *Target) noexcept
    {
        TypeToSearchState *State = CurrentTypeToSearch(true);
        HRESULT Status;

        if (!State)
            return E_OUTOFMEMORY;

        /* Started again from inside the hook: just keep it */
        if (State->InCallback)
        {
            State->TeardownPending = false;
            return S_OK;
        }
        if (State->Target)
            ClearTypeToSearch(State);

        State->Options = Options;
        State->PasteMessage = RegisterWindowMessageW(L"PasteToSearchMessage");
        Status = State->PasteMessage ? S_OK : LastErrorResult();
        if (SUCCEEDED(Status))
        {
            State->PacketMessage = RegisterWindowMessageW(L"UnicodePacketSearchMessage");
            Status = State->PacketMessage ? S_OK : LastErrorResult();
        }
        if (SUCCEEDED(Status))
        {
            State->Buffer = new (std::nothrow) TW_TYPE_TO_SEARCH_MESSAGE[TypeToSearchCapacity]();
            Status = State->Buffer ? S_OK : E_OUTOFMEMORY;
        }
        if (SUCCEEDED(Status))
        {
            State->Next = State->Buffer;
            State->Hook = SetWindowsHookExW(WH_GETMESSAGE, TypeToSearchHook, reinterpret_cast<HINSTANCE>(&__ImageBase), GetCurrentThreadId());
            Status = State->Hook ? S_OK : LastErrorResult();
        }
        if (SUCCEEDED(Status))
        {
            State->Target = Target;
            return S_OK;
        }
        StopTypeToSearch();
        return Status;
    }

    /* Replays a type to search key on the search box window with the modifier state it was typed with */
    void
    ForwardKey(
        _In_ srch::IKeystrokeManager *Keystrokes,
        _In_ HWND Window,
        _In_ const TW_TYPE_TO_SEARCH_MESSAGE *Entry) noexcept
    {
        const MSG &Message = Entry->Message;
        BYTE Keys[256];
        BYTE Saved[256];
        BOOL Eaten = FALSE;

        if (!GetKeyboardState(Keys))
            return;
        memcpy(Saved, Keys, sizeof(Saved));
        for (UINT32 Index = 0; Index < Entry->KeyCount; Index++)
        {
            const INT32 Key = Entry->Keys[Index].VirtualKey;
            if (Key >= 0 && Key < static_cast<INT32>(sizeof(Keys)))
                Keys[Key] = static_cast<BYTE>(Entry->Keys[Index].State);
        }
        SetKeyboardState(Keys);

        if (Keystrokes->TestKeyDown(Message.wParam, Message.lParam, &Eaten) == S_OK && Eaten)
            Keystrokes->KeyDown(Message.wParam, Message.lParam, &Eaten);

        if (!Eaten)
        {
            WCHAR Characters[10] = {};
            const int Produced = ToUnicodeEx(static_cast<BYTE>(Message.wParam), static_cast<BYTE>(Message.lParam >> 16), Keys, Characters,
                                             ARRAYSIZE(Characters), 0, GetKeyboardLayout(Entry->ThreadId));
            if (Produced != 0)
            {
                const bool System = Message.message == WM_SYSKEYDOWN;
                const UINT Id = Produced < 0 ? (System ? WM_SYSDEADCHAR : WM_DEADCHAR) : (System ? WM_SYSCHAR : WM_CHAR);
                const int Count = Produced < 0 ? -Produced : Produced;
                for (int Index = 0; Index < Count; Index++)
                    PostMessageW(Window, Id, Characters[Index], Message.lParam | (Index == 0 ? ForwardedCharFlag : 0));
            }
        }

        /* The key up was taken with the key down; post one unless it is still queued */
        MSG Pending = {};
        if (Message.message != WM_KEYDOWN || !PeekMessageW(&Pending, Window, WM_KEYUP, WM_KEYUP, PM_NOREMOVE))
        {
            if (Message.message != WM_SYSKEYDOWN || !PeekMessageW(&Pending, Window, WM_SYSKEYUP, WM_SYSKEYUP, PM_NOREMOVE))
                PostMessageW(Window, Message.message == WM_KEYDOWN ? WM_KEYUP : WM_SYSKEYUP, Message.wParam, Message.lParam | KeyUpFlags);
        }

        SetKeyboardState(Saved);
    }

    /* HKCU TypingTimeout of the search suggestions, read as a DWORD */
    bool
    ReadTypingTimeout(
        _Out_ DWORD *Timeout) noexcept
    {
        UNICODE_STRING Path;
        UNICODE_STRING Name;
        OBJECT_ATTRIBUTES Attributes;
        HANDLE User;
        HANDLE Key;
        ULONG Length;
        union
        {
            KEY_VALUE_PARTIAL_INFORMATION Info;
            UCHAR Raw[FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + sizeof(DWORD)];
        } Value;

        *Timeout = 0;
        RtlInitUnicodeString(&Path, L"Software\\Microsoft\\Windows\\CurrentVersion\\ImmersiveShell\\Search\\Suggestions");
        RtlInitUnicodeString(&Name, L"TypingTimeout");
        if (!NT_SUCCESS(RtlOpenCurrentUser(KEY_READ, &User)))
            return false;
        InitializeObjectAttributes(&Attributes, &Path, OBJ_CASE_INSENSITIVE, User, nullptr);
        NTSTATUS Status = NtOpenKey(&Key, KEY_QUERY_VALUE, &Attributes);
        NtClose(User);
        if (!NT_SUCCESS(Status))
            return false;

        Status = NtQueryValueKey(Key, &Name, KeyValuePartialInformation, &Value, sizeof(Value), &Length);
        NtClose(Key);
        if (!NT_SUCCESS(Status) || Value.Info.Type != REG_DWORD || Value.Info.DataLength != sizeof(DWORD))
            return false;
        memcpy(Timeout, Value.Info.Data, sizeof(*Timeout));
        return true;
    }

    HRESULT
    IsAppContainerProcess(
        _Out_ bool *AppContainer) noexcept
    {
        HANDLE Token;
        ULONG Value = 0;
        ULONG Length;

        *AppContainer = false;
        NTSTATUS Status = NtOpenProcessToken(NtCurrentProcess(), TOKEN_QUERY, &Token);
        if (!NT_SUCCESS(Status))
            return HRESULT_FROM_WIN32(RtlNtStatusToDosError(Status));
        Status = NtQueryInformationToken(Token, TokenIsAppContainer, &Value, sizeof(Value), &Length);
        NtClose(Token);
        if (!NT_SUCCESS(Status))
            return HRESULT_FROM_WIN32(RtlNtStatusToDosError(Status));
        *AppContainer = Value != 0;
        return S_OK;
    }

    /* Desktop processes other than these may not use the manager */
    bool
    IsSupportedShellProcess() noexcept
    {
        WCHAR Path[MAX_PATH];
        PCWSTR Name = Path;

        if (!GetModuleFileNameW(nullptr, Path, ARRAYSIZE(Path)))
            return false;
        for (PCWSTR Scan = Path; *Scan; Scan++)
        {
            if (*Scan == L'\\' || *Scan == L'/' || *Scan == L':')
                Name = Scan + 1;
        }
        return CompareStringOrdinal(Name, -1, L"explorer.exe", -1, TRUE) == CSTR_EQUAL ||
               CompareStringOrdinal(Name, -1, L"SystemSettings.exe", -1, TRUE) == CSTR_EQUAL;
    }

    /* BCP-47 tag of the keyboard layout of this thread */
    HRESULT
    InputLanguageTag(
        _Outptr_ PWSTR *Tag) noexcept
    {
        WCHAR Name[LOCALE_NAME_MAX_LENGTH];
        const LANGID Language = LOWORD(reinterpret_cast<ULONG_PTR>(GetKeyboardLayout(0)));

        *Tag = nullptr;
        if (!LCIDToLocaleName(MAKELCID(Language, SORT_DEFAULT), Name, ARRAYSIZE(Name), 0))
            return LastErrorResult();
        return CopyText(Name, Tag);
    }

    HRESULT
    LanguageFromParameter(
        _In_opt_ HSTRING Language,
        _Outptr_ PWSTR *Name) noexcept
    {
        *Name = nullptr;
        if (!Language)
            return InputLanguageTag(Name);
        return CopyText(WindowsGetStringRawBuffer(Language, nullptr), Name);
    }

    HRESULT
    LocaleFromParameter(
        _In_opt_ HSTRING Language,
        _Outptr_ PWSTR *Locale) noexcept
    {
        WCHAR Resolved[LocaleBufferLength] = {};
        PWSTR Name;

        *Locale = nullptr;
        HRESULT Status = LanguageFromParameter(Language, &Name);
        if (FAILED(Status))
            return Status;
        ResolveLocaleName(Name, Resolved, ARRAYSIZE(Resolved));
        CoTaskMemFree(Name);
        return CopyText(Resolved, Locale);
    }

    void
    FreeLocalSettings(
        _Inout_ TW_LOCAL_SUGGESTION_SETTINGS *Settings) noexcept
    {
        CoTaskMemFree(Settings->AqsFilter);
        for (UINT32 Index = 0; Index < Settings->PropertyCount; Index++)
            CoTaskMemFree(Settings->Properties[Index]);
        CoTaskMemFree(Settings->Properties);
        for (UINT32 Index = 0; Index < Settings->LocationCount; Index++)
        {
            if (IUnknown *Location = std::exchange(Settings->Locations[Index], nullptr))
                Location->Release();
        }
        CoTaskMemFree(Settings->Locations);
        ZeroMemory(Settings, sizeof(*Settings));
    }

    /* Windows.ApplicationModel.Search.Core.SearchSuggestionManager */
    class SuggestionManager final
        : public rt::Object<SuggestionManager, srch::ISearchSuggestionManager, IObjectWithSite, srch::IClosable, rt::Cloaked<IServiceProvider>,
                            rt::Cloaked<ISearchBrokerClient>, rt::Cloaked<ISuggestionSink>, rt::Cloaked<ITypeToSearchTarget>,
                            rt::Cloaked<IImageDownloadSink>, rt::Cloaked<srch::ITimerElapsedHandler>>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.ApplicationModel.Search.Core.SearchSuggestionManager"; }

        static std::span<const IID>
        IidList() noexcept
        {
            static constexpr IID List[] = { __uuidof(IInspectable), __uuidof(IObjectWithSite), __uuidof(IWeakReferenceSource),
                                            __uuidof(srch::ISearchSuggestionManager), __uuidof(srch::IClosable) };
            return List;
        }

        bool Agile() noexcept { return false; }

        ~SuggestionManager()
        {
            FreeLocalSettings(&m_LocalSettings);
        }

        HRESULT
        Initialize() noexcept
        {
            bool AppContainer;

            if (!ReadTypingTimeout(&m_TypingTimeout))
                m_TypingTimeout = DefaultTypingTimeout;

            HRESULT Status = IsAppContainerProcess(&AppContainer);
            if (FAILED(Status))
                return Status;
            if (!AppContainer)
            {
                if (!IsSupportedShellProcess())
                {
                    RoOriginateError(HRESULT_FROM_WIN32(NotAppContainerError), nullptr);
                    return HRESULT_FROM_WIN32(NotAppContainerError);
                }
                m_BrokerDisabled = true;
            }

            /* Windows registers a show/hide service on immersive windows here; ReactOS processes are all desktop ones */

            rt::ComPtr<SuggestionVector> Suggestions = rt::Make<SuggestionVector>();
            if (!Suggestions)
                return E_OUTOFMEMORY;
            Status = Suggestions->Initialize();
            if (FAILED(Status))
                return Status;
            m_Suggestions = Suggestions;

            rt::StringReference PropertyValue(L"Windows.Foundation.PropertyValue");
            return RoGetActivationFactory(PropertyValue.Get(), PropertyValueStaticsIid, m_PropertyValues.PutVoid());
        }

        /* ISearchSuggestionManager */
        STDMETHODIMP
        get_SearchHistoryEnabled(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_HistoryEnabled;
            return S_OK;
        }

        STDMETHODIMP
        put_SearchHistoryEnabled(
            boolean Value) override
        {
            m_HistoryEnabled = Value != FALSE;
            m_SettingsDirty = true;
            return S_OK;
        }

        STDMETHODIMP
        get_SearchHistoryContext(
            HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (m_HistoryContext.Empty())
                return S_OK;
            return m_HistoryContext.CopyTo(Value);
        }

        STDMETHODIMP
        put_SearchHistoryContext(
            HSTRING Value) override
        {
            m_SettingsDirty = true;
            return m_HistoryContext.Duplicate(Value);
        }

        STDMETHODIMP
        SetLocalContentSuggestionSettings(
            srch::ILocalContentSuggestionSettings *Settings) override
        {
            boolean Enabled = FALSE;
            HRESULT Status = S_OK;

            if (Settings)
            {
                Status = Settings->get_Enabled(&Enabled);
                if (FAILED(Status))
                    return Status;
            }

            if (!Enabled)
            {
                m_LocalEnabled = false;
                m_SettingsDirty = true;
                FreeLocalSettings(&m_LocalSettings);
                return Status;
            }

            rt::ComPtr<ILocalSettingsSource> Source;
            Status = Settings->QueryInterface(__uuidof(ILocalSettingsSource), Source.PutVoid());
            if (FAILED(Status))
                return Status;

            TW_LOCAL_SUGGESTION_SETTINGS Fresh = {};
            Status = Source->GetSettings(0, &Fresh);
            if (FAILED(Status))
                return Status;
            FreeLocalSettings(&m_LocalSettings);
            m_LocalSettings = Fresh;
            m_LocalEnabled = true;
            m_SettingsDirty = true;
            return S_OK;
        }

        STDMETHODIMP
        SetQuery(
            HSTRING QueryText) override
        {
            return SetQueryWithSearchQueryLinguisticDetails(QueryText, nullptr, nullptr);
        }

        STDMETHODIMP
        SetQueryWithLanguage(
            HSTRING QueryText,
            HSTRING Language) override
        {
            return SetQueryWithSearchQueryLinguisticDetails(QueryText, Language, nullptr);
        }

        /* Restarts the typing timer; suggestions are asked for when it fires */
        STDMETHODIMP
        SetQueryWithSearchQueryLinguisticDetails(
            HSTRING QueryText,
            HSTRING Language,
            srch::ISearchQueryLinguisticDetails *Details) override
        {
            rt::String Query;
            rt::String Tag;

            if (!m_Suggestions)
                return S_OK;

            CancelTimer();
            HRESULT Status = Query.Duplicate(QueryText);
            if (SUCCEEDED(Status))
                Status = Tag.Duplicate(Language);
            if (SUCCEEDED(Status))
            {
                m_PendingQuery = std::move(Query);
                m_PendingLanguage = std::move(Tag);
                m_PendingDetails = Details;
                Status = StartTimer();
            }
            if (FAILED(Status))
                m_Suggestions->Clear();
            return Status;
        }

        STDMETHODIMP
        get_Suggestions(
            srch::ISuggestionObservableVector **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (!m_Suggestions)
                return E_FAIL;
            return m_Suggestions->QueryInterface(__uuidof(srch::ISuggestionObservableVector), reinterpret_cast<void **>(Value));
        }

        STDMETHODIMP
        AddToHistory(
            HSTRING QueryText) override
        {
            return AddToHistoryWithLanguage(QueryText, nullptr);
        }

        STDMETHODIMP
        AddToHistoryWithLanguage(
            HSTRING QueryText,
            HSTRING Language) override
        {
            PWSTR Locale;

            HRESULT Status = LocaleFromParameter(Language, &Locale);
            if (FAILED(Status))
                return Status;
            Status = CallBrokerWithRetry([&](ISearchBroker *Broker) {
                return Broker->AddToHistory(WindowsGetStringRawBuffer(QueryText, nullptr), Locale);
            });
            CoTaskMemFree(Locale);
            return Status;
        }

        STDMETHODIMP
        ClearHistory() override
        {
            return CallBrokerWithRetry([](ISearchBroker *Broker) {
                return Broker->ClearHistory();
            });
        }

        STDMETHODIMP
        add_SuggestionsRequested(
            srch::ISuggestionsRequestedHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_SuggestionsRequested.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_SuggestionsRequested(
            EventRegistrationToken Token) override
        {
            m_SuggestionsRequested.Remove(Token);
            return S_OK;
        }

        /* The first handler starts type to search on this thread */
        STDMETHODIMP
        add_RequestingFocusOnKeyboardInput(
            srch::IFocusRequestedHandler *Handler,
            EventRegistrationToken *Token) override
        {
            EventRegistrationToken Added;

            if (!Token)
                return E_POINTER;
            Token->value = 0;
            if (!Handler)
                return E_INVALIDARG;

            HRESULT Status = m_FocusRequested.Add(Handler, &Added);
            if (FAILED(Status))
                return Status;
            if (!m_TypeToSearch)
            {
                Status = StartTypeToSearch(0, static_cast<ITypeToSearchTarget *>(this));
                if (SUCCEEDED(Status))
                    m_TypeToSearch = true;
            }
            if (FAILED(Status))
            {
                m_FocusRequested.Remove(Added);
                return Status;
            }
            *Token = Added;
            return S_OK;
        }

        STDMETHODIMP
        remove_RequestingFocusOnKeyboardInput(
            EventRegistrationToken Token) override
        {
            m_FocusRequested.Remove(Token);
            if (m_FocusRequested.Empty() && m_TypeToSearch)
            {
                StopTypeToSearch();
                m_TypeToSearch = false;
            }
            return S_OK;
        }

        /* IObjectWithSite */
        STDMETHODIMP
        SetSite(
            IUnknown *Site) override
        {
            m_Site = Site;
            return S_OK;
        }

        STDMETHODIMP
        GetSite(
            REFIID Iid,
            void **Site) override
        {
            if (!Site)
                return E_POINTER;
            *Site = nullptr;
            if (!m_Site)
                return E_FAIL;
            return m_Site->QueryInterface(Iid, Site);
        }

        /* IClosable */
        STDMETHODIMP
        Close() override
        {
            CancelTimer();
            m_Suggestions.Reset();
            if (m_OpenRequest)
            {
                m_OpenRequest->Cancel();
                m_OpenRequest.Reset();
            }
            m_Site.Reset();
            return S_OK;
        }

        /* IServiceProvider */
        STDMETHODIMP
        QueryService(
            REFGUID Service,
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            *Object = nullptr;
            if (!IsEqualGUID(Service, __uuidof(ISearchBrokerClient)))
                return E_NOINTERFACE;
            return QueryInterface(Iid, Object);
        }

        /* ISearchBrokerClient: only the search broker calls these, and it is not part of ReactOS */
        STDMETHODIMP
        SetSuggestions(
            const TW_TYPEAHEAD_ITEM *Items,
            UINT32 Count) override
        {
            UNREFERENCED_PARAMETER(Items);
            UNREFERENCED_PARAMETER(Count);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        AppendSuggestions(
            const TW_TYPEAHEAD_ITEM *Items,
            UINT32 Count) override
        {
            UNREFERENCED_PARAMETER(Items);
            UNREFERENCED_PARAMETER(Count);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        ImageDownloadComplete(
            UINT64 Id,
            HBITMAP Bitmap) override
        {
            if (!m_Suggestions)
                return S_OK;
            return UpdateThumbnailInVector(static_cast<srch::ISuggestionVector *>(m_Suggestions.Get()), Id, Bitmap);
        }

        STDMETHODIMP
        AppendSuggestionsToVector(
            IUnknown *Vector,
            IQueryAlternatives *Query,
            PCWSTR Language,
            const TW_TYPEAHEAD_ITEM *Items,
            UINT32 Count) override
        {
            UNREFERENCED_PARAMETER(Vector);
            UNREFERENCED_PARAMETER(Query);
            UNREFERENCED_PARAMETER(Language);
            UNREFERENCED_PARAMETER(Items);
            UNREFERENCED_PARAMETER(Count);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        UpdateThumbnailInVector(
            IUnknown *Vector,
            UINT64 Id,
            HBITMAP Bitmap) override
        {
            UNREFERENCED_PARAMETER(Vector);
            UNREFERENCED_PARAMETER(Id);
            UNREFERENCED_PARAMETER(Bitmap);
            return E_NOTIMPL;
        }

        /* ISuggestionSink */
        STDMETHODIMP Reserved3() override { return S_OK; }
        STDMETHODIMP Reserved4() override { return S_OK; }

        /* A completed request; only a connected search broker can take the suggestions */
        STDMETHODIMP
        SetSuggestionsForQuery(
            PCWSTR Query,
            ITypeAheadSuggestion **Suggestions,
            UINT32 Count) override
        {
            UNREFERENCED_PARAMETER(Query);
            UNREFERENCED_PARAMETER(Suggestions);
            UNREFERENCED_PARAMETER(Count);

            return CallBroker([](ISearchBroker *Broker) {
                UNREFERENCED_PARAMETER(Broker);
                return E_NOTIMPL;
            });
        }

        /* ITypeToSearchTarget */
        STDMETHODIMP
        BeginTypeToSearch(
            HWND Window) override
        {
            UNREFERENCED_PARAMETER(Window);

            rt::ComPtr<FocusRequestedArgs> Args = rt::Make<FocusRequestedArgs>();
            if (!Args)
                return E_OUTOFMEMORY;
            return m_FocusRequested.Raise([&](srch::IFocusRequestedHandler *Handler) {
                return Handler->Invoke(static_cast<srch::ISearchSuggestionManager *>(this), Args.Get());
            });
        }

        STDMETHODIMP
        HandleTypeToSearchMessages(
            const TW_TYPE_TO_SEARCH_MESSAGE *Messages,
            UINT32 Count) override
        {
            MSG Pending = {};

            if (!m_Keystrokes)
            {
                HRESULT Status = CoCreateInstance(TextServicesThreadManagerClass, nullptr, CLSCTX_INPROC_SERVER, __uuidof(srch::IKeystrokeManager),
                                                  m_Keystrokes.PutVoid());
                if (FAILED(Status))
                    return Status;
            }

            while (PeekMessageW(&Pending, nullptr, 0, 0, TypeToSearchPeekPending))
                DispatchMessageW(&Pending);

            for (UINT32 Index = 0; Index < Count; Index++)
            {
                if (ForwardsKey(static_cast<UINT>(Messages[Index].Message.wParam)))
                    ForwardKey(m_Keystrokes.Get(), Messages[Index].Message.hwnd, &Messages[Index]);
            }
            return S_OK;
        }

        STDMETHODIMP
        EndTypeToSearch(
            const TW_TYPE_TO_SEARCH_MESSAGE *Messages) override
        {
            UNREFERENCED_PARAMETER(Messages);
            return S_OK;
        }

        STDMETHODIMP_(bool) AcceptsPaste() override { return false; }
        STDMETHODIMP_(bool) SwallowsSpace() override { return false; }

        /* ITimerElapsedHandler */
        STDMETHODIMP
        Invoke(
            srch::IThreadPoolTimer *Timer) override
        {
            UNREFERENCED_PARAMETER(Timer);

            m_Timer.Reset();
            rt::String Query = m_PendingQuery;
            rt::String Language = m_PendingLanguage;
            rt::ComPtr<srch::ISearchQueryLinguisticDetails> Details = m_PendingDetails;
            return RequestSuggestions(Query.Get(), Language.Get(), Details.Get());
        }

    private:
        void
        CancelTimer() noexcept
        {
            if (!m_Timer)
                return;
            m_Timer->Cancel();
            m_Timer.Reset();
        }

        HRESULT
        StartTimer() noexcept
        {
            wf::TimeSpan Delay;

            if (!m_TimerStatics)
            {
                rt::StringReference TimerClass(L"Windows.System.Threading.ThreadPoolTimer");
                HRESULT Status = RoGetActivationFactory(TimerClass.Get(), __uuidof(srch::IThreadPoolTimerStatics), m_TimerStatics.PutVoid());
                if (FAILED(Status))
                    return Status;
            }

            /* Windows computes the delay in 32 bits */
            Delay.Duration = static_cast<UINT32>(10000 * m_TypingTimeout);
            return m_TimerStatics->CreateTimer(static_cast<srch::ITimerElapsedHandler *>(this), Delay, m_Timer.Put());
        }

        /* The query as a SearchQueryLinguisticDetails of ours, made when the caller gave none */
        static HRESULT
        QueryAlternativesFor(
            _In_opt_ HSTRING Query,
            _In_opt_ srch::ISearchQueryLinguisticDetails *Details,
            _Outptr_ IQueryAlternatives **Alternatives) noexcept
        {
            rt::ComPtr<srch::ISearchQueryLinguisticDetails> Source = Details;
            rt::ComPtr<IQueryDetailsSetup> Setup;

            *Alternatives = nullptr;
            if (!Source)
            {
                HRESULT Status = MakeLinguisticDetails(nullptr, 0, 0, Source.Put());
                if (FAILED(Status))
                    return Status;
            }

            HRESULT Status = Source->QueryInterface(__uuidof(IQueryDetailsSetup), Setup.PutVoid());
            if (SUCCEEDED(Status))
                Status = Setup->SetQuery(Query);
            if (SUCCEEDED(Status))
                Status = Setup->QueryInterface(__uuidof(IQueryAlternatives), reinterpret_cast<void **>(Alternatives));
            return Status;
        }

        /* The typing timer fired: tell the broker and the app about the query */
        HRESULT
        RequestSuggestions(
            _In_opt_ HSTRING Query,
            _In_opt_ HSTRING Language,
            _In_opt_ srch::ISearchQueryLinguisticDetails *Details) noexcept
        {
            rt::ComPtr<IQueryAlternatives> Alternatives;
            rt::ComPtr<IQueryDetailsSetup> Setup;
            PWSTR *AlternativeList = nullptr;
            ULONG AlternativeCount = 0;
            UINT32 Start = 0;
            UINT32 Length = 0;
            PWSTR Tag;

            if (!m_Suggestions)
                return S_OK;

            HRESULT Status = LanguageFromParameter(Language, &Tag);
            if (FAILED(Status))
            {
                m_Suggestions->Clear();
                return Status;
            }

            Status = QueryAlternativesFor(Query, Details, Alternatives.Put());
            if (SUCCEEDED(Status))
                Status = Alternatives->GetCompositionStart(&Start);
            if (SUCCEEDED(Status))
                Status = Alternatives->GetCompositionLength(&Length);
            if (SUCCEEDED(Status))
                Status = Alternatives->QueryInterface(__uuidof(IQueryDetailsSetup), Setup.PutVoid());
            if (SUCCEEDED(Status))
                Status = Setup->CopyAlternatives(&AlternativeList, &AlternativeCount);

            if (SUCCEEDED(Status))
            {
                rt::ComPtr<SuggestionsRequestedArgs> Args;

                if (m_OpenRequest)
                {
                    m_OpenRequest->Cancel();
                    m_OpenRequest.Reset();
                }

                Args = rt::Make<SuggestionsRequestedArgs>();
                if (!Args)
                    Status = E_OUTOFMEMORY;
                else
                    Status = Args->Initialize(Alternatives.Get(), WindowsGetStringRawBuffer(Language, nullptr), static_cast<ISuggestionSink *>(this));

                if (SUCCEEDED(Status))
                {
                    Status = CallBrokerWithRetry([&](ISearchBroker *Broker) {
                        return Broker->SetQuery(WindowsGetStringRawBuffer(Query, nullptr), Tag, Start, Length, AlternativeList, AlternativeCount);
                    });
                }
                if (SUCCEEDED(Status))
                {
                    Status = m_SuggestionsRequested.Raise([&](srch::ISuggestionsRequestedHandler *Handler) {
                        return Handler->Invoke(static_cast<srch::ISearchSuggestionManager *>(this), Args.Get());
                    });
                }
                if (SUCCEEDED(Status))
                {
                    Args->CompleteIfNotDeferred();
                    if (!Args->IsComplete())
                        m_OpenRequest = Args;
                }

                for (ULONG Index = 0; Index < AlternativeCount; Index++)
                    CoTaskMemFree(AlternativeList[Index]);
                CoTaskMemFree(AlternativeList);
            }

            if (FAILED(Status) && m_Suggestions)
                m_Suggestions->Clear();
            CoTaskMemFree(Tag);
            return Status;
        }

        /* Connects to the search broker of the shell and binds this manager as its client */
        HRESULT
        ConnectBroker(
            _Outptr_ ISearchBroker **Broker) noexcept
        {
            rt::ComPtr<ISearchShellBroker> Shell;
            rt::ComPtr<ISearchBrokerHost> Host;

            *Broker = nullptr;
            m_SettingsDirty = true;
            HRESULT Status = CoCreateInstance(ImmersiveShellBrokerClass, nullptr, CLSCTX_INPROC_SERVER | CLSCTX_LOCAL_SERVER,
                                              __uuidof(ISearchShellBroker), Shell.PutVoid());
            if (SUCCEEDED(Status))
                Status = Shell->GetSearchHost(Host.Put());
            if (SUCCEEDED(Status))
                Status = Host->Connect(static_cast<ISearchBrokerClient *>(this));
            if (SUCCEEDED(Status))
                Status = Host->QueryInterface(__uuidof(ISearchBroker), reinterpret_cast<void **>(Broker));
            return Status;
        }

        /* Sends the history and local content settings when they changed */
        HRESULT
        PrepareBroker() noexcept
        {
            if (!m_SettingsDirty)
                return S_OK;

            const UINT32 Flags = (m_HistoryEnabled ? BrokerHistoryEnabled : 0) | (m_LocalEnabled ? BrokerLocalContentEnabled : BrokerLocalContentDisabled);
            const HRESULT Status = m_Broker->SetSettings(Flags, &m_LocalSettings, WindowsGetStringRawBuffer(m_HistoryContext.Get(), nullptr));
            if (SUCCEEDED(Status))
                m_SettingsDirty = false;
            return Status;
        }

        HRESULT
        EnsureBroker() noexcept
        {
            if (m_Broker)
                return S_OK;
            m_BrokerFresh = false;
            m_BrokerStatus = ConnectBroker(m_Broker.Put());
            return m_BrokerStatus;
        }

        /* One broker call; a dead broker is dropped so the next call reconnects */
        template <class Call>
        HRESULT
        CallBroker(
            _In_ Call &&Operation) noexcept
        {
            if (m_BrokerDisabled)
                return S_OK;

            HRESULT Status = EnsureBroker();
            if (FAILED(Status))
                return Status;
            Status = PrepareBroker();
            if (SUCCEEDED(Status))
                Status = Operation(m_Broker.Get());
            if (IsServerGone(Status))
                m_Broker.Reset();
            return Status;
        }

        /*
         * A broker call retried once on a fresh connection when the broker died. Like Windows, the
         * result of a call that failed for any other reason is not returned.
         */
        template <class Call>
        HRESULT
        CallBrokerWithRetry(
            _In_ Call &&Operation) noexcept
        {
            if (m_BrokerDisabled)
                return S_OK;

            HRESULT Status = EnsureBroker();
            if (FAILED(Status))
                return Status;

            HRESULT CallStatus = PrepareBroker();
            if (SUCCEEDED(CallStatus))
                CallStatus = Operation(m_Broker.Get());
            if (!IsServerGone(CallStatus))
                return Status;

            Status = ConnectBroker(m_Broker.Put());
            if (FAILED(Status))
                return Status;
            Status = PrepareBroker();
            if (SUCCEEDED(Status))
                Status = Operation(m_Broker.Get());
            return Status;
        }

        /* Search broker */
        bool m_BrokerDisabled = false;
        bool m_BrokerFresh = true;
        HRESULT m_BrokerStatus = S_OK;
        rt::ComPtr<ISearchBroker> m_Broker;

        /* Settings the broker gets */
        bool m_SettingsDirty = true;
        bool m_HistoryEnabled = true;
        bool m_LocalEnabled = false;
        rt::String m_HistoryContext;
        TW_LOCAL_SUGGESTION_SETTINGS m_LocalSettings = {};

        rt::ComPtr<SuggestionVector> m_Suggestions;
        rt::ComPtr<IUnknown> m_PropertyValues;
        rt::ComPtr<IUnknown> m_Site;
        rt::ComPtr<srch::IKeystrokeManager> m_Keystrokes;
        bool m_TypeToSearch = false;

        /* Typing timer and the query it was started for */
        DWORD m_TypingTimeout = DefaultTypingTimeout;
        rt::ComPtr<srch::IThreadPoolTimerStatics> m_TimerStatics;
        rt::ComPtr<srch::IThreadPoolTimer> m_Timer;
        rt::String m_PendingQuery;
        rt::String m_PendingLanguage;
        rt::ComPtr<srch::ISearchQueryLinguisticDetails> m_PendingDetails;

        /* Arguments of the last SuggestionsRequested whose request is still open */
        rt::ComPtr<SuggestionsRequestedArgs> m_OpenRequest;

        HandlerList<srch::ISuggestionsRequestedHandler> m_SuggestionsRequested;
        HandlerList<srch::IFocusRequestedHandler> m_FocusRequested;
    };

    class SuggestionManagerFactory final : public rt::ActivationFactory<SuggestionManagerFactory>
    {
    public:
        static PCWSTR ClassName() noexcept { return L""; }

        bool Agile() noexcept { return false; }

        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;

            rt::ComPtr<SuggestionManager> Manager = rt::Make<SuggestionManager>();
            if (!Manager)
                return E_OUTOFMEMORY;
            const HRESULT Status = Manager->Initialize();
            if (FAILED(Status))
                return Status;
            *Instance = Manager->Identity();
            Manager.Detach();
            return S_OK;
        }
    };
}

HRESULT
TwCreateSearchSuggestionManagerFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<SuggestionManagerFactory>(Factory);
}

HRESULT
TwCreateSearchQueryLinguisticDetailsFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<LinguisticDetailsFactory>(Factory);
}
