/*
 * PROJECT:     ReactOS Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Generic map, view, iterator and pair objects for Windows.Foundation.Collections
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>
#include <roapi.h>
#include <windows.foundation.collections.h>
#include <rt/abi.hpp>
#include <rt/event.hpp>
#include <rt/object.hpp>

namespace rt
{
    namespace wfc = ABI::Windows::Foundation::Collections;

    /* How a map keeps a value; plain values are copied */
    template <class V>
    struct ValueSlot
    {
        typename Abi<V>::Storage Stored;

        HRESULT
        Store(
            V Value,
            bool Agile) noexcept
        {
            UNREFERENCED_PARAMETER(Agile);
            return Abi<V>::Store(Value, Stored);
        }

        HRESULT CopyOut(V *Out) const noexcept { return Abi<V>::CopyOut(Stored, Out); }
    };

    /*
     * An agile map keeps objects that are bound to an apartment through an agile reference, so every
     * other apartment gets a proxy back instead of the raw pointer.
     */
    template <class I>
        requires std::is_base_of_v<IUnknown, I>
    struct ValueSlot<I *>
    {
        ComPtr<I> Direct;
        ComPtr<IAgileReference> Reference;

        HRESULT
        Store(
            I *Value,
            bool Agile) noexcept
        {
            Direct.Reset();
            Reference.Reset();
            ComPtr<IAgileObject> Unbound;
            if (!Value || !Agile || SUCCEEDED(Value->QueryInterface(IID_IAgileObject, Unbound.PutVoid())))
            {
                Direct = Value;
                return S_OK;
            }
            return RoGetAgileReference(AGILEREFERENCE_DEFAULT, __uuidof(I), Value, Reference.Put());
        }

        HRESULT
        CopyOut(
            I **Out) const noexcept
        {
            if (Reference)
                return Reference->Resolve(__uuidof(I), reinterpret_cast<void **>(Out));
            return Direct.CopyTo(Out);
        }
    };

    template <class K, class V>
    struct MapEntry
    {
        typename Abi<K>::Storage Key;
        ValueSlot<V> Value;
    };

    /* Hash of a key; FNV-1a over the UTF-16 code units for strings, which fixes the order maps iterate in */
    template <class K>
    std::uint32_t HashKey(K Key) noexcept;

    template <>
    inline std::uint32_t
    HashKey<HSTRING>(
        HSTRING Key) noexcept
    {
        std::uint32_t Hash = 0x811c9dc5;
        for (const wchar_t Unit : View(Key))
        {
            Hash = (Hash ^ (Unit & 0xff)) * 0x01000193;
            Hash = (Hash ^ ((Unit >> 8) & 0xff)) * 0x01000193;
        }
        return Hash;
    }

    /*
     * Chained hash table with the growth policy of the Windows collections: bucket counts come from a
     * fixed list of primes chosen for a 0.75 load, the table grows past 2.25 entries per bucket and
     * shrinks below 0.25. New entries go to the front of their chain, so iteration order follows.
     */
    template <class K, class V>
    class HashTable
    {
    public:
        struct Node
        {
            MapEntry<K, V> Entry;
            std::uint32_t Hash;
            Node *Next;
        };

        HashTable() = default;
        HashTable(const HashTable &) = delete;
        HashTable &operator=(const HashTable &) = delete;

        ~HashTable()
        {
            Release();
        }

        std::uint32_t Size() const noexcept { return m_Count; }

        Node *
        Find(
            K Key) const noexcept
        {
            if (m_Bins.empty())
                return nullptr;
            const std::uint32_t Hash = HashKey(Key);
            for (Node *Item = m_Bins[Hash % m_BinCount]; Item; Item = Item->Next)
            {
                if (Item->Hash == Hash && Abi<K>::Compare(Abi<K>::Borrow(Item->Entry.Key), Key) == 0)
                    return Item;
            }
            return nullptr;
        }

        /* Adds an entry for a key that is not present */
        HRESULT
        Add(
            MapEntry<K, V> &&Entry)
        {
            if (m_Count >= 0x7fffffff)
                return E_OUTOFMEMORY;
            if (m_Bins.empty())
                m_Bins.assign(m_BinCount, nullptr);

            Node *Item = new (std::nothrow) Node{ std::move(Entry), 0, nullptr };
            if (!Item)
                return E_OUTOFMEMORY;
            Item->Hash = HashKey(Abi<K>::Borrow(Item->Entry.Key));
            Node *&Head = m_Bins[Item->Hash % m_BinCount];
            Item->Next = Head;
            Head = Item;
            if (++m_Count > m_GrowAt)
                Resize(BinsFor(m_Count));
            return S_OK;
        }

        /* Unlinks and frees the entry of a key; false when there is none */
        bool
        Erase(
            K Key)
        {
            if (m_Bins.empty())
                return false;
            const std::uint32_t Hash = HashKey(Key);
            for (Node **Link = &m_Bins[Hash % m_BinCount]; *Link; Link = &(*Link)->Next)
            {
                Node *Item = *Link;
                if (Item->Hash != Hash || Abi<K>::Compare(Abi<K>::Borrow(Item->Entry.Key), Key) != 0)
                    continue;
                *Link = Item->Next;
                delete Item;
                if (--m_Count < m_ShrinkAt)
                    Resize(BinsFor(m_Count));
                return true;
            }
            return false;
        }

        /* Back to the state of a new table */
        void
        Reset() noexcept
        {
            Release();
            m_Bins.clear();
            m_BinCount = FirstBinCount;
            m_Count = 0;
            SetLimits();
        }

        Node *
        Head() const noexcept
        {
            return FirstFrom(0);
        }

        Node *
        After(
            const Node *Item) const noexcept
        {
            if (Item->Next)
                return Item->Next;
            return FirstFrom(Item->Hash % m_BinCount + 1);
        }

    private:
        static constexpr std::uint32_t FirstBinCount = 17;

        Node *
        FirstFrom(
            std::uint32_t Bin) const noexcept
        {
            for (; Bin < m_Bins.size(); Bin++)
            {
                if (m_Bins[Bin])
                    return m_Bins[Bin];
            }
            return nullptr;
        }

        /* Smallest listed prime that keeps Count entries at a 0.75 load */
        static std::uint32_t
        BinsFor(
            std::uint32_t Count) noexcept
        {
            static constexpr std::uint32_t Primes[] = {
                23, 29, 37, 41, 53, 67, 83, 103, 131, 163, 211, 257, 331, 409, 521, 647, 821, 1031, 1291, 1627, 2053, 2591,
                3251, 4099, 5167, 6521, 8209, 10331, 13007, 16411, 20663, 26017, 32771, 41299, 52021, 65537, 82571, 104033,
                131101, 165161, 208067, 262147, 330287, 416147, 524309, 660563, 832291, 1048583, 1321139, 1664543, 2097169,
                2642257, 3329023, 4194319, 5284493, 6658049, 8388617, 10568993, 13316089 };
            const float Wanted = static_cast<float>(Count) / 0.75f;
            const std::uint32_t Target = Wanted >= 4294967295.0f ? 0xffffffffu : static_cast<std::uint32_t>(Wanted);

            if (Target <= FirstBinCount)
                return FirstBinCount;
            for (const std::uint32_t Prime : Primes)
            {
                if (Prime >= Target)
                    return Prime;
            }
            return Target;
        }

        void
        SetLimits() noexcept
        {
            const float Bins = static_cast<float>(m_BinCount);
            m_GrowAt = static_cast<std::uint32_t>(Bins * 2.25f);
            m_ShrinkAt = static_cast<std::uint32_t>(Bins * 0.25f);
            if (m_ShrinkAt < FirstBinCount)
                m_ShrinkAt = 0;
        }

        /* Relinks every entry into a table of BinCount chains, walking the old chains in order */
        void
        Resize(
            std::uint32_t BinCount)
        {
            if (BinCount == m_BinCount)
                return;

            std::vector<Node *> Bins;
            try
            {
                Bins.assign(BinCount, nullptr);
            }
            catch (...)
            {
                return;
            }
            for (Node *Chain : m_Bins)
            {
                while (Chain)
                {
                    Node *Next = Chain->Next;
                    Node *&Head = Bins[Chain->Hash % BinCount];
                    Chain->Next = Head;
                    Head = Chain;
                    Chain = Next;
                }
            }
            m_Bins.swap(Bins);
            m_BinCount = BinCount;
            SetLimits();
        }

        void
        Release() noexcept
        {
            for (Node *Chain : m_Bins)
            {
                while (Chain)
                {
                    Node *Next = Chain->Next;
                    delete Chain;
                    Chain = Next;
                }
            }
        }

        std::vector<Node *> m_Bins;
        std::uint32_t m_BinCount = FirstBinCount;
        std::uint32_t m_Count = 0;
        std::uint32_t m_GrowAt = 38;
        std::uint32_t m_ShrinkAt = 0;
    };

    /*
     * What a map shares with its views and iterators. Every change bumps the version, and a view or
     * iterator that saw an older version reports E_CHANGED_STATE instead of touching freed entries.
     */
    template <class K, class V>
    struct MapState
    {
        explicit MapState(
            bool IsAgile) noexcept : Agile(IsAgile)
        {
        }

        std::mutex Lock;
        HashTable<K, V> Table;
        unsigned long long Version = 0;
        const bool Agile;
    };

    template <class K, class V>
    class KeyValuePair final : public Object<KeyValuePair<K, V>, wfc::IKeyValuePair<K, V>>
    {
    public:
        static const wchar_t *ClassName() { return InterfaceName<wfc::IKeyValuePair<K, V>>::Value; }

        KeyValuePair(
            const MapEntry<K, V> &Entry,
            bool IsAgile) : m_Entry(Entry), m_Agile(IsAgile)
        {
        }

        bool Agile() const noexcept { return m_Agile; }

        STDMETHODIMP
        get_Key(
            K *Key) override
        {
            if (!Key)
                return E_POINTER;
            return Abi<K>::CopyOut(m_Entry.Key, Key);
        }

        STDMETHODIMP
        get_Value(
            V *Value) override
        {
            if (!Value)
                return E_POINTER;
            return m_Entry.Value.CopyOut(Value);
        }

    private:
        MapEntry<K, V> m_Entry;
        bool m_Agile;
    };

    template <class K, class V>
    HRESULT
    MakePair(
        const MapEntry<K, V> &Entry,
        bool IsAgile,
        wfc::IKeyValuePair<K, V> **Out) noexcept
    {
        try
        {
            return MakeAs<wfc::IKeyValuePair<K, V>>(new (std::nothrow) KeyValuePair<K, V>(Entry, IsAgile), Out);
        }
        catch (...)
        {
            *Out = nullptr;
            return E_OUTOFMEMORY;
        }
    }

    /* A position in a live map that goes stale when the map changes */
    template <class K, class V>
    class MapCursor
    {
        using Node = typename HashTable<K, V>::Node;

    public:
        explicit MapCursor(
            std::shared_ptr<MapState<K, V>> State) : m_State(std::move(State))
        {
            std::scoped_lock Lock(m_State->Lock);
            m_Version = m_State->Version;
            m_Current = m_State->Table.Head();
        }

        bool HasCurrent() const noexcept { return m_Current != nullptr; }
        bool Agile() const noexcept { return m_State->Agile; }

        /* Copies the current entry */
        HRESULT
        Current(
            MapEntry<K, V> &Entry)
        {
            std::scoped_lock Lock(m_State->Lock);
            if (m_State->Version != m_Version)
                return E_CHANGED_STATE;
            if (!m_Current)
                return E_BOUNDS;
            Entry = m_Current->Entry;
            return S_OK;
        }

        HRESULT
        Advance() noexcept
        {
            std::scoped_lock Lock(m_State->Lock);
            if (m_State->Version != m_Version)
                return E_CHANGED_STATE;
            if (!m_Current)
                return E_BOUNDS;
            m_Current = m_State->Table.After(m_Current);
            return S_OK;
        }

        /* Takes the current entry and moves on; S_FALSE at the end */
        HRESULT
        Take(
            MapEntry<K, V> &Entry)
        {
            std::scoped_lock Lock(m_State->Lock);
            if (m_State->Version != m_Version)
                return E_CHANGED_STATE;
            if (!m_Current)
                return S_FALSE;
            Entry = m_Current->Entry;
            m_Current = m_State->Table.After(m_Current);
            return S_OK;
        }

    private:
        std::shared_ptr<MapState<K, V>> m_State;
        unsigned long long m_Version;
        Node *m_Current;
    };

    template <class K, class V>
    class MapIterator final : public Object<MapIterator<K, V>, wfc::IIterator<wfc::IKeyValuePair<K, V> *>>
    {
        using Pair = wfc::IKeyValuePair<K, V>;

    public:
        static const wchar_t *ClassName() { return InterfaceName<wfc::IIterator<Pair *>>::Value; }

        explicit MapIterator(
            MapCursor<K, V> Cursor) : m_Cursor(std::move(Cursor))
        {
        }

        bool Agile() const noexcept { return m_Cursor.Agile(); }

        STDMETHODIMP
        get_Current(
            Pair **Current) override
        {
            if (!Current)
                return E_POINTER;
            *Current = nullptr;
            try
            {
                MapEntry<K, V> Entry;
                const HRESULT Status = m_Cursor.Current(Entry);
                if (FAILED(Status))
                    return Status;
                return MakePair<K, V>(Entry, Agile(), Current);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        /* Answers from the last position even when the map has changed since */
        STDMETHODIMP
        get_HasCurrent(
            boolean *HasCurrent) override
        {
            if (!HasCurrent)
                return E_POINTER;
            *HasCurrent = m_Cursor.HasCurrent();
            return S_OK;
        }

        STDMETHODIMP
        MoveNext(
            boolean *HasCurrent) override
        {
            if (!HasCurrent)
                return E_POINTER;
            *HasCurrent = FALSE;
            const HRESULT Status = m_Cursor.Advance();
            if (FAILED(Status))
                return Status;
            *HasCurrent = m_Cursor.HasCurrent();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Capacity,
            Pair **Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;
            try
            {
                while (*Actual < Capacity)
                {
                    MapEntry<K, V> Entry;
                    HRESULT Status = m_Cursor.Take(Entry);
                    if (Status == S_FALSE)
                        break;
                    if (SUCCEEDED(Status))
                        Status = MakePair<K, V>(Entry, Agile(), &Items[*Actual]);
                    if (FAILED(Status))
                    {
                        while (*Actual)
                            Items[--*Actual]->Release();
                        return Status;
                    }
                    ++*Actual;
                }
            }
            catch (...)
            {
                while (*Actual)
                    Items[--*Actual]->Release();
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

    private:
        MapCursor<K, V> m_Cursor;
    };

    /* Walks a fixed list of entries */
    template <class K, class V>
    class ListIterator final : public Object<ListIterator<K, V>, wfc::IIterator<wfc::IKeyValuePair<K, V> *>>
    {
        using Pair = wfc::IKeyValuePair<K, V>;

    public:
        static const wchar_t *ClassName() { return InterfaceName<wfc::IIterator<Pair *>>::Value; }

        ListIterator(
            std::shared_ptr<const std::vector<MapEntry<K, V>>> Entries,
            bool IsAgile) : m_Entries(std::move(Entries)), m_Agile(IsAgile)
        {
        }

        bool Agile() const noexcept { return m_Agile; }

        STDMETHODIMP
        get_Current(
            Pair **Current) override
        {
            if (!Current)
                return E_POINTER;
            *Current = nullptr;
            if (m_Index >= m_Entries->size())
                return E_BOUNDS;
            return MakePair<K, V>((*m_Entries)[m_Index], m_Agile, Current);
        }

        STDMETHODIMP
        get_HasCurrent(
            boolean *HasCurrent) override
        {
            if (!HasCurrent)
                return E_POINTER;
            *HasCurrent = m_Index < m_Entries->size();
            return S_OK;
        }

        STDMETHODIMP
        MoveNext(
            boolean *HasCurrent) override
        {
            if (!HasCurrent)
                return E_POINTER;
            *HasCurrent = FALSE;
            if (m_Index >= m_Entries->size())
                return E_BOUNDS;
            *HasCurrent = ++m_Index < m_Entries->size();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Capacity,
            Pair **Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;
            while (*Actual < Capacity && m_Index < m_Entries->size())
            {
                const HRESULT Status = MakePair<K, V>((*m_Entries)[m_Index], m_Agile, &Items[*Actual]);
                if (FAILED(Status))
                {
                    while (*Actual)
                        Items[--*Actual]->Release();
                    return Status;
                }
                ++*Actual;
                ++m_Index;
            }
            return S_OK;
        }

    private:
        std::shared_ptr<const std::vector<MapEntry<K, V>>> m_Entries;
        size_t m_Index = 0;
        bool m_Agile;
    };

    /* Views made by Split hand out their first sixteen entries as a fixed chunk and defer the rest */
    inline constexpr size_t SplitChunk = 16;

    template <class K, class V>
    HRESULT
    FindInList(
        const std::vector<MapEntry<K, V>> &Entries,
        K Key,
        V *Value,
        boolean *Found)
    {
        for (const MapEntry<K, V> &Entry : Entries)
        {
            if (Abi<K>::Compare(Abi<K>::Borrow(Entry.Key), Key) != 0)
                continue;
            if (Found)
                *Found = TRUE;
            return Value ? Entry.Value.CopyOut(Value) : S_OK;
        }
        if (Found)
            *Found = FALSE;
        if (Value)
        {
            *Value = V();
            return E_BOUNDS;
        }
        return S_OK;
    }

    template <class K, class V>
    class ChunkView final
        : public Object<ChunkView<K, V>, wfc::IMapView<K, V>, wfc::IIterable<wfc::IKeyValuePair<K, V> *>>
    {
        using Pair = wfc::IKeyValuePair<K, V>;

    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return InterfaceName<wfc::IIterable<Pair *>>::Value; }

        ChunkView(
            std::vector<MapEntry<K, V>> Entries,
            bool IsAgile) : m_Entries(std::make_shared<std::vector<MapEntry<K, V>>>(std::move(Entries))), m_Agile(IsAgile)
        {
        }

        bool Agile() const noexcept { return m_Agile; }

        STDMETHODIMP
        Lookup(
            K Key,
            V *Value) override
        {
            if (!Value)
                return E_POINTER;
            return FindInList<K, V>(*m_Entries, Key, Value, nullptr);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = static_cast<UINT32>(m_Entries->size());
            return S_OK;
        }

        STDMETHODIMP
        HasKey(
            K Key,
            boolean *Found) override
        {
            if (!Found)
                return E_POINTER;
            return FindInList<K, V>(*m_Entries, Key, nullptr, Found);
        }

        STDMETHODIMP
        Split(
            wfc::IMapView<K, V> **First,
            wfc::IMapView<K, V> **Second) override
        {
            if (!First || !Second)
                return E_POINTER;
            *First = *Second = nullptr;
            return S_OK;
        }

        STDMETHODIMP
        First(
            wfc::IIterator<Pair *> **Iterator) override
        {
            return MakeAs<wfc::IIterator<Pair *>>(new (std::nothrow) ListIterator<K, V>(m_Entries, m_Agile), Iterator);
        }

    private:
        std::shared_ptr<std::vector<MapEntry<K, V>>> m_Entries;
        bool m_Agile;
    };

    /*
     * The part of a split that has not been read yet. It keeps a cursor into the map and only pulls the
     * entries when it is looked into, so its Size stays what it was at the split.
     */
    template <class K, class V>
    class DeferredView final
        : public Object<DeferredView<K, V>, wfc::IMapView<K, V>, wfc::IIterable<wfc::IKeyValuePair<K, V> *>>
    {
        using Pair = wfc::IKeyValuePair<K, V>;

    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return InterfaceName<wfc::IMapView<K, V>>::Value; }

        DeferredView(
            std::shared_ptr<MapCursor<K, V>> Cursor,
            std::vector<MapEntry<K, V>> Pulled,
            UINT32 Size) : m_Cursor(std::move(Cursor)), m_Pulled(std::move(Pulled)), m_Size(Size)
        {
        }

        bool Agile() const noexcept { return m_Cursor->Agile(); }

        /* Splits Size entries read from Cursor (after Pulled) into a chunk and a deferred rest */
        static HRESULT
        SplitFrom(
            const std::shared_ptr<MapCursor<K, V>> &Cursor,
            std::vector<MapEntry<K, V>> &Pulled,
            UINT32 Size,
            wfc::IMapView<K, V> **First,
            wfc::IMapView<K, V> **Second)
        {
            *First = *Second = nullptr;
            try
            {
                while (Pulled.size() < SplitChunk + 1)
                {
                    MapEntry<K, V> Entry;
                    const HRESULT Status = Cursor->Take(Entry);
                    if (FAILED(Status))
                        return Status;
                    if (Status == S_FALSE)
                        break;
                    Pulled.push_back(std::move(Entry));
                }
                if (Pulled.size() <= SplitChunk || Size <= SplitChunk)
                    return S_OK;

                std::vector<MapEntry<K, V>> Chunk(Pulled.begin(), Pulled.begin() + SplitChunk);
                std::vector<MapEntry<K, V>> Rest(Pulled.begin() + SplitChunk, Pulled.end());
                HRESULT Status = MakeAs<wfc::IMapView<K, V>>(new (std::nothrow) ChunkView<K, V>(std::move(Chunk), Cursor->Agile()), First);
                if (SUCCEEDED(Status))
                    Status = MakeAs<wfc::IMapView<K, V>>(new (std::nothrow) DeferredView(Cursor, std::move(Rest), Size - SplitChunk), Second);
                if (FAILED(Status) && *First)
                {
                    (*First)->Release();
                    *First = nullptr;
                }
                return Status;
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        Lookup(
            K Key,
            V *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = V();
            std::scoped_lock Lock(m_Lock);
            const HRESULT Status = PullAll();
            if (FAILED(Status))
                return Status;
            return FindInList<K, V>(m_Pulled, Key, Value, nullptr);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = m_Size;
            return S_OK;
        }

        STDMETHODIMP
        HasKey(
            K Key,
            boolean *Found) override
        {
            if (!Found)
                return E_POINTER;
            *Found = FALSE;
            std::scoped_lock Lock(m_Lock);
            const HRESULT Status = PullAll();
            if (FAILED(Status))
                return Status;
            return FindInList<K, V>(m_Pulled, Key, nullptr, Found);
        }

        STDMETHODIMP
        Split(
            wfc::IMapView<K, V> **First,
            wfc::IMapView<K, V> **Second) override
        {
            if (!First || !Second)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            return SplitFrom(m_Cursor, m_Pulled, m_Size, First, Second);
        }

        STDMETHODIMP
        First(
            wfc::IIterator<Pair *> **Iterator) override
        {
            if (!Iterator)
                return E_POINTER;
            *Iterator = nullptr;
            std::scoped_lock Lock(m_Lock);
            HRESULT Status = PullAll();
            if (FAILED(Status))
                return Status;
            try
            {
                auto Entries = std::make_shared<const std::vector<MapEntry<K, V>>>(m_Pulled);
                return MakeAs<wfc::IIterator<Pair *>>(new (std::nothrow) ListIterator<K, V>(std::move(Entries), Agile()), Iterator);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

    private:
        HRESULT
        PullAll()
        {
            try
            {
                for (;;)
                {
                    MapEntry<K, V> Entry;
                    const HRESULT Status = m_Cursor->Take(Entry);
                    if (Status != S_OK)
                        return FAILED(Status) ? Status : S_OK;
                    m_Pulled.push_back(std::move(Entry));
                }
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        std::mutex m_Lock;
        std::shared_ptr<MapCursor<K, V>> m_Cursor;
        std::vector<MapEntry<K, V>> m_Pulled;
        UINT32 m_Size;
    };

    /* A live view: every call fails with E_CHANGED_STATE once the map changes */
    template <class K, class V>
    class MapView final : public Object<MapView<K, V>, wfc::IMapView<K, V>, wfc::IIterable<wfc::IKeyValuePair<K, V> *>>
    {
        using Pair = wfc::IKeyValuePair<K, V>;

    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return InterfaceName<wfc::IMapView<K, V>>::Value; }

        explicit MapView(
            std::shared_ptr<MapState<K, V>> State) : m_State(std::move(State))
        {
            std::scoped_lock Lock(m_State->Lock);
            m_Version = m_State->Version;
        }

        bool Agile() const noexcept { return m_State->Agile; }

        STDMETHODIMP
        Lookup(
            K Key,
            V *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = V();
            std::scoped_lock Lock(m_State->Lock);
            if (m_State->Version != m_Version)
                return E_CHANGED_STATE;
            auto *Found = m_State->Table.Find(Key);
            if (!Found)
                return E_BOUNDS;
            return Found->Entry.Value.CopyOut(Value);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            std::scoped_lock Lock(m_State->Lock);
            if (m_State->Version != m_Version)
                return E_CHANGED_STATE;
            *Size = m_State->Table.Size();
            return S_OK;
        }

        STDMETHODIMP
        HasKey(
            K Key,
            boolean *Found) override
        {
            if (!Found)
                return E_POINTER;
            std::scoped_lock Lock(m_State->Lock);
            if (m_State->Version != m_Version)
                return E_CHANGED_STATE;
            *Found = m_State->Table.Find(Key) != nullptr;
            return S_OK;
        }

        STDMETHODIMP
        Split(
            wfc::IMapView<K, V> **First,
            wfc::IMapView<K, V> **Second) override
        {
            if (!First || !Second)
                return E_POINTER;
            *First = *Second = nullptr;
            UINT32 Size;
            {
                std::scoped_lock Lock(m_State->Lock);
                if (m_State->Version != m_Version)
                    return E_CHANGED_STATE;
                Size = m_State->Table.Size();
            }
            try
            {
                auto Cursor = std::make_shared<MapCursor<K, V>>(m_State);
                std::vector<MapEntry<K, V>> Pulled;
                return DeferredView<K, V>::SplitFrom(Cursor, Pulled, Size, First, Second);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        First(
            wfc::IIterator<Pair *> **Iterator) override
        {
            if (!Iterator)
                return E_POINTER;
            *Iterator = nullptr;
            {
                std::scoped_lock Lock(m_State->Lock);
                if (m_State->Version != m_Version)
                    return E_CHANGED_STATE;
            }
            try
            {
                return MakeAs<wfc::IIterator<Pair *>>(new (std::nothrow) MapIterator<K, V>(MapCursor<K, V>(m_State)), Iterator);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

    private:
        std::shared_ptr<MapState<K, V>> m_State;
        unsigned long long m_Version;
    };

    template <class K>
    class MapChangedEventArgs final : public Object<MapChangedEventArgs<K>, wfc::IMapChangedEventArgs<K>>
    {
    public:
        static const wchar_t *ClassName() { return InterfaceName<wfc::IMapChangedEventArgs<K>>::Value; }

        MapChangedEventArgs(
            wfc::CollectionChange Change,
            const typename Abi<K>::Storage &Key,
            bool IsAgile) : m_Change(Change), m_Key(Key), m_Agile(IsAgile)
        {
        }

        bool Agile() const noexcept { return m_Agile; }

        STDMETHODIMP
        get_CollectionChange(
            wfc::CollectionChange *Change) override
        {
            if (!Change)
                return E_POINTER;
            *Change = m_Change;
            return S_OK;
        }

        STDMETHODIMP
        get_Key(
            K *Key) override
        {
            if (!Key)
                return E_POINTER;
            return Abi<K>::CopyOut(m_Key, Key);
        }

    private:
        wfc::CollectionChange m_Change;
        typename Abi<K>::Storage m_Key;
        bool m_Agile;
    };

    /*
     * State and behavior of an observable map. A runtime class that is a map (PropertySet, ValueSet,
     * StringMap) holds one and forwards its IMap and IObservableMap methods to it. Changing the map from
     * inside its own MapChanged handler is refused with RO_E_CHANGE_NOTIFICATION_IN_PROGRESS.
     */
    template <class K, class V>
    class ObservableMap
    {
        using Pair = wfc::IKeyValuePair<K, V>;
        using Handler = wfc::IMapChangedEventHandler<K, V>;

    public:
        /* An agile map calls its handlers in the apartment that registered them */
        explicit ObservableMap(
            bool IsAgile = true,
            EventWrap Wrap = EventWrap::GlobalTable) : m_State(std::make_shared<MapState<K, V>>(IsAgile)), m_Changed(IsAgile ? Wrap : EventWrap::Direct)
        {
        }

        bool Agile() const noexcept { return m_State->Agile; }

        HRESULT
        Lookup(
            K Key,
            V *Value)
        {
            if (!Value)
                return E_POINTER;
            *Value = V();
            std::scoped_lock Lock(m_State->Lock);
            auto *Found = m_State->Table.Find(Key);
            if (!Found)
                return E_BOUNDS;
            return Found->Entry.Value.CopyOut(Value);
        }

        HRESULT
        Size(
            UINT32 *Count)
        {
            if (!Count)
                return E_POINTER;
            std::scoped_lock Lock(m_State->Lock);
            *Count = m_State->Table.Size();
            return S_OK;
        }

        HRESULT
        HasKey(
            K Key,
            boolean *Found)
        {
            if (!Found)
                return E_POINTER;
            std::scoped_lock Lock(m_State->Lock);
            *Found = m_State->Table.Find(Key) != nullptr;
            return S_OK;
        }

        HRESULT
        GetView(
            wfc::IMapView<K, V> **View)
        {
            try
            {
                return MakeAs<wfc::IMapView<K, V>>(new (std::nothrow) MapView<K, V>(m_State), View);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        HRESULT
        First(
            wfc::IIterator<Pair *> **Iterator)
        {
            try
            {
                return MakeAs<wfc::IIterator<Pair *>>(new (std::nothrow) MapIterator<K, V>(MapCursor<K, V>(m_State)), Iterator);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        HRESULT
        Insert(
            wfc::IObservableMap<K, V> *Sender,
            K Key,
            V Value,
            boolean *Replaced)
        {
            if (!Replaced)
                return E_POINTER;
            *Replaced = FALSE;
            if (m_Notifying.load())
                return RO_E_CHANGE_NOTIFICATION_IN_PROGRESS;

            const bool Listened = !m_Changed.Empty();
            bool Found;
            typename Abi<K>::Storage StoredKey;
            try
            {
                std::scoped_lock Lock(m_State->Lock);
                auto *Existing = m_State->Table.Find(Key);
                Found = Existing != nullptr;
                if (Found)
                {
                    ValueSlot<V> Stored;
                    const HRESULT Status = Stored.Store(Value, m_State->Agile);
                    if (FAILED(Status))
                        return Status;
                    Existing->Entry.Value = std::move(Stored);
                    StoredKey = Existing->Entry.Key;
                }
                else
                {
                    MapEntry<K, V> Entry;
                    HRESULT Status = Abi<K>::Store(Key, Entry.Key);
                    if (SUCCEEDED(Status))
                        Status = Entry.Value.Store(Value, m_State->Agile);
                    if (FAILED(Status))
                        return Status;
                    StoredKey = Entry.Key;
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
            *Replaced = Found;
            if (Listened)
                Raise(Sender, Found ? wfc::CollectionChange_ItemChanged : wfc::CollectionChange_ItemInserted, StoredKey);
            return S_OK;
        }

        HRESULT
        Remove(
            wfc::IObservableMap<K, V> *Sender,
            K Key)
        {
            if (m_Notifying.load())
                return RO_E_CHANGE_NOTIFICATION_IN_PROGRESS;

            const bool Listened = !m_Changed.Empty();
            typename Abi<K>::Storage StoredKey;
            try
            {
                std::scoped_lock Lock(m_State->Lock);
                auto *Existing = m_State->Table.Find(Key);
                if (!Existing)
                    return E_BOUNDS;
                StoredKey = Existing->Entry.Key;
                m_State->Table.Erase(Key);
                m_State->Version++;
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            if (Listened)
                Raise(Sender, wfc::CollectionChange_ItemRemoved, StoredKey);
            return S_OK;
        }

        /* A Reset event only goes out when there was something to clear */
        HRESULT
        Clear(
            wfc::IObservableMap<K, V> *Sender)
        {
            if (m_Notifying.load())
                return RO_E_CHANGE_NOTIFICATION_IN_PROGRESS;

            const bool Listened = !m_Changed.Empty();
            bool HadEntries;
            {
                std::scoped_lock Lock(m_State->Lock);
                HadEntries = m_State->Table.Size() != 0;
                m_State->Table.Reset();
                m_State->Version++;
            }
            if (Listened && HadEntries)
                Raise(Sender, wfc::CollectionChange_Reset, typename Abi<K>::Storage());
            return S_OK;
        }

        HRESULT
        AddChanged(
            Handler *Callback,
            EventRegistrationToken *Token)
        {
            return m_Changed.Add(Callback, Token);
        }

        HRESULT
        RemoveChanged(
            EventRegistrationToken Token)
        {
            return m_Changed.Remove(Token);
        }

    private:
        void
        Raise(
            wfc::IObservableMap<K, V> *Sender,
            wfc::CollectionChange Change,
            const typename Abi<K>::Storage &Key)
        {
            ComPtr<wfc::IMapChangedEventArgs<K>> Args =
                Adopt<wfc::IMapChangedEventArgs<K>>(new (std::nothrow) MapChangedEventArgs<K>(Change, Key, Agile()));
            if (!Args)
                return;
            m_Notifying.fetch_add(1);
            m_Changed.Invoke(Sender, Args.Get());
            m_Notifying.fetch_sub(1);
        }

        std::shared_ptr<MapState<K, V>> m_State;
        std::atomic<int> m_Notifying{ 0 };
        EventSource<Handler> m_Changed;
    };
}
