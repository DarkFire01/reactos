/*
 * PROJECT:     ReactOS Windows.ApplicationModel.DataTransfer
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     String lists, storage item lists, the resource map and text operations
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "datatransfer.hpp"

namespace
{
    using DtPair = wfc::IKeyValuePair<HSTRING, wss::RandomAccessStreamReference *>;
    using DtPairIterable = wfc::IIterable<DtPair *>;
    using DtPairIterator = wfc::IIterator<DtPair *>;

    struct DtResource
    {
        rt::String Key;
        rt::ComPtr<wss::IRandomAccessStreamReference> Value;
    };

    using DtResources = std::vector<DtResource>;

    /* Holds one list element: an HSTRING or an interface pointer */
    template <class T>
    struct DtSlot;

    template <>
    struct DtSlot<HSTRING>
    {
        using Storage = rt::String;

        static HRESULT CopyOut(const Storage &Item, HSTRING *Out) { return Item.CopyTo(Out); }
        static bool Same(const Storage &Item, HSTRING Value) { return rt::View(Item.Get()) == rt::View(Value); }
    };

    template <class I>
    struct DtSlot<I *>
    {
        using Storage = rt::ComPtr<I>;

        static HRESULT CopyOut(const Storage &Item, I **Out) { return Item.CopyTo(Out); }
        static bool Same(const Storage &Item, I *Value) { return Item.Get() == Value; }
    };

    template <class T>
    using DtList = std::vector<typename DtSlot<T>::Storage>;

    template <class T>
    class DtListIterator final : public rt::Object<DtListIterator<T>, wfc::IIterator<T>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IIterator`1"; }

        explicit DtListIterator(
            _In_ std::shared_ptr<const DtList<T>> List) : m_List(std::move(List))
        {
        }

        STDMETHODIMP
        get_Current(
            _Out_ T *Item) override
        {
            if (!Item)
                return E_POINTER;
            *Item = nullptr;
            if (m_Position >= m_List->size())
                return E_BOUNDS;
            return DtSlot<T>::CopyOut((*m_List)[m_Position], Item);
        }

        STDMETHODIMP
        get_HasCurrent(
            _Out_ boolean *Present) override
        {
            if (!Present)
                return E_POINTER;
            *Present = m_Position < m_List->size();
            return S_OK;
        }

        STDMETHODIMP
        MoveNext(
            _Out_ boolean *Present) override
        {
            if (!Present)
                return E_POINTER;
            if (m_Position < m_List->size())
                m_Position++;
            *Present = m_Position < m_List->size();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            _In_ UINT32 Capacity,
            _Out_writes_to_(Capacity, *Count) T *Items,
            _Out_ UINT32 *Count) override
        {
            if (!Count || (Capacity && !Items))
                return E_POINTER;
            *Count = 0;
            while (*Count < Capacity && m_Position < m_List->size())
            {
                const HRESULT Status = DtSlot<T>::CopyOut((*m_List)[m_Position], &Items[*Count]);
                if (FAILED(Status))
                    return Status;
                m_Position++;
                (*Count)++;
            }
            return S_OK;
        }

    private:
        std::shared_ptr<const DtList<T>> m_List;
        size_t m_Position = 0;
    };

    struct DtStringViewName
    {
        static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IVectorView`1<String>";
    };

    struct DtItemViewName
    {
        static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IVectorView`1<Windows.Storage.IStorageItem>";
    };

    /* A list that never changes after it is made */
    template <class T, class Naming>
    class DtListView final : public rt::Object<DtListView<T, Naming>, wfc::IVectorView<T>, wfc::IIterable<T>>
    {
    public:
        static const wchar_t *ClassName() { return Naming::Value; }

        explicit DtListView(
            _In_ std::shared_ptr<const DtList<T>> List) : m_List(std::move(List))
        {
        }

        STDMETHODIMP
        GetAt(
            _In_ UINT32 Index,
            _Out_ T *Item) override
        {
            if (!Item)
                return E_POINTER;
            *Item = nullptr;
            if (Index >= m_List->size())
                return E_BOUNDS;
            return DtSlot<T>::CopyOut((*m_List)[Index], Item);
        }

        STDMETHODIMP
        get_Size(
            _Out_ UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = static_cast<UINT32>(m_List->size());
            return S_OK;
        }

        STDMETHODIMP
        IndexOf(
            _In_opt_ T Value,
            _Out_ UINT32 *Index,
            _Out_ boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;
            for (size_t Position = 0; Position < m_List->size(); Position++)
            {
                if (DtSlot<T>::Same((*m_List)[Position], Value))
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
            _In_ UINT32 Start,
            _In_ UINT32 Capacity,
            _Out_writes_to_(Capacity, *Count) T *Items,
            _Out_ UINT32 *Count) override
        {
            if (!Count || (Capacity && !Items))
                return E_POINTER;
            *Count = 0;
            if (Start > m_List->size())
                return E_BOUNDS;
            for (size_t Position = Start; Position < m_List->size() && *Count < Capacity; Position++)
            {
                const HRESULT Status = DtSlot<T>::CopyOut((*m_List)[Position], &Items[*Count]);
                if (FAILED(Status))
                    return Status;
                (*Count)++;
            }
            return S_OK;
        }

        STDMETHODIMP
        First(
            _COM_Outptr_ wfc::IIterator<T> **Iterator) override
        {
            try
            {
                return rt::MakeAs<wfc::IIterator<T>>(new (std::nothrow) DtListIterator<T>(m_List), Iterator);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

    private:
        std::shared_ptr<const DtList<T>> m_List;
    };

    /* A changeable string list; views and iterators see a copy taken when they are made */
    class DtStringVector final : public rt::Object<DtStringVector, wfc::IVector<HSTRING>, wfc::IIterable<HSTRING>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IVector`1<String>"; }

        explicit DtStringVector(
            _In_ DtList<HSTRING> &&List) : m_List(std::move(List))
        {
        }

        STDMETHODIMP
        GetAt(
            _In_ UINT32 Index,
            _Out_ HSTRING *Item) override
        {
            if (!Item)
                return E_POINTER;
            *Item = nullptr;
            std::scoped_lock Lock(m_Lock);
            if (Index >= m_List.size())
                return E_BOUNDS;
            return m_List[Index].CopyTo(Item);
        }

        STDMETHODIMP
        get_Size(
            _Out_ UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Size = static_cast<UINT32>(m_List.size());
            return S_OK;
        }

        STDMETHODIMP
        GetView(
            _COM_Outptr_ wfc::IVectorView<HSTRING> **View) override
        {
            std::shared_ptr<const DtList<HSTRING>> Copy = Snapshot();

            if (!Copy)
                return E_OUTOFMEMORY;
            return rt::MakeAs<wfc::IVectorView<HSTRING>>(new (std::nothrow) DtListView<HSTRING, DtStringViewName>(std::move(Copy)), View);
        }

        STDMETHODIMP
        IndexOf(
            _In_opt_ HSTRING Value,
            _Out_ UINT32 *Index,
            _Out_ boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;
            std::scoped_lock Lock(m_Lock);
            for (size_t Position = 0; Position < m_List.size(); Position++)
            {
                if (DtSlot<HSTRING>::Same(m_List[Position], Value))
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
            _In_ UINT32 Index,
            _In_opt_ HSTRING Value) override
        {
            std::scoped_lock Lock(m_Lock);
            if (Index >= m_List.size())
                return E_BOUNDS;
            return m_List[Index].Duplicate(Value);
        }

        STDMETHODIMP
        InsertAt(
            _In_ UINT32 Index,
            _In_opt_ HSTRING Value) override
        {
            rt::String Item;
            const HRESULT Status = Item.Duplicate(Value);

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
            _In_ UINT32 Index) override
        {
            std::scoped_lock Lock(m_Lock);
            if (Index >= m_List.size())
                return E_BOUNDS;
            m_List.erase(m_List.begin() + Index);
            return S_OK;
        }

        STDMETHODIMP
        Append(
            _In_opt_ HSTRING Value) override
        {
            rt::String Item;
            const HRESULT Status = Item.Duplicate(Value);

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
            _In_ UINT32 Start,
            _In_ UINT32 Capacity,
            _Out_writes_to_(Capacity, *Count) HSTRING *Items,
            _Out_ UINT32 *Count) override
        {
            if (!Count || (Capacity && !Items))
                return E_POINTER;
            *Count = 0;
            std::scoped_lock Lock(m_Lock);
            if (Start > m_List.size())
                return E_BOUNDS;
            for (size_t Position = Start; Position < m_List.size() && *Count < Capacity; Position++)
            {
                const HRESULT Status = m_List[Position].CopyTo(&Items[*Count]);
                if (FAILED(Status))
                    return Status;
                (*Count)++;
            }
            return S_OK;
        }

        STDMETHODIMP
        ReplaceAll(
            _In_ UINT32 Count,
            _In_reads_(Count) HSTRING *Items) override
        {
            DtList<HSTRING> Fresh;

            if (Count && !Items)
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
                const HRESULT Status = Fresh[Index].Duplicate(Items[Index]);
                if (FAILED(Status))
                    return Status;
            }
            std::scoped_lock Lock(m_Lock);
            m_List = std::move(Fresh);
            return S_OK;
        }

        STDMETHODIMP
        First(
            _COM_Outptr_ wfc::IIterator<HSTRING> **Iterator) override
        {
            std::shared_ptr<const DtList<HSTRING>> Copy = Snapshot();

            if (!Copy)
                return E_OUTOFMEMORY;
            return rt::MakeAs<wfc::IIterator<HSTRING>>(new (std::nothrow) DtListIterator<HSTRING>(std::move(Copy)), Iterator);
        }

    private:
        std::shared_ptr<const DtList<HSTRING>>
        Snapshot()
        {
            try
            {
                std::scoped_lock Lock(m_Lock);
                auto Copy = std::make_shared<DtList<HSTRING>>();
                Copy->resize(m_List.size());
                for (size_t Index = 0; Index < m_List.size(); Index++)
                {
                    if (FAILED((*Copy)[Index].Duplicate(m_List[Index].Get())))
                        return nullptr;
                }
                return Copy;
            }
            catch (...)
            {
                return nullptr;
            }
        }

        std::mutex m_Lock;
        DtList<HSTRING> m_List;
    };

    class DtResourcePair final : public rt::Object<DtResourcePair, DtPair>
    {
    public:
        static const wchar_t *ClassName()
        {
            return L"Windows.Foundation.Collections.IKeyValuePair`2<String, Windows.Storage.Streams.RandomAccessStreamReference>";
        }

        STDMETHODIMP
        get_Key(
            _Out_ HSTRING *Key) override
        {
            return m_Key.CopyTo(Key);
        }

        STDMETHODIMP
        get_Value(
            _COM_Outptr_result_maybenull_ wss::IRandomAccessStreamReference **Value) override
        {
            return m_Value.CopyTo(Value);
        }

        rt::String m_Key;
        rt::ComPtr<wss::IRandomAccessStreamReference> m_Value;
    };

    HRESULT
    DtMakePair(
        _In_ const DtResource &Item,
        _COM_Outptr_ DtPair **Pair)
    {
        rt::ComPtr<DtResourcePair> Made = rt::Make<DtResourcePair>();
        HRESULT Status;

        *Pair = nullptr;
        if (!Made)
            return E_OUTOFMEMORY;
        Status = Made->m_Key.Duplicate(Item.Key.Get());
        if (FAILED(Status))
            return Status;
        Made->m_Value = Item.Value;
        *Pair = Made.Detach();
        return S_OK;
    }

    class DtResourceIterator final : public rt::Object<DtResourceIterator, DtPairIterator>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IIterator`1"; }

        explicit DtResourceIterator(
            _In_ std::shared_ptr<const DtResources> List) : m_List(std::move(List))
        {
        }

        STDMETHODIMP
        get_Current(
            _COM_Outptr_ DtPair **Item) override
        {
            if (!Item)
                return E_POINTER;
            *Item = nullptr;
            if (m_Position >= m_List->size())
                return E_BOUNDS;
            return DtMakePair((*m_List)[m_Position], Item);
        }

        STDMETHODIMP
        get_HasCurrent(
            _Out_ boolean *Present) override
        {
            if (!Present)
                return E_POINTER;
            *Present = m_Position < m_List->size();
            return S_OK;
        }

        STDMETHODIMP
        MoveNext(
            _Out_ boolean *Present) override
        {
            if (!Present)
                return E_POINTER;
            if (m_Position < m_List->size())
                m_Position++;
            *Present = m_Position < m_List->size();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            _In_ UINT32 Capacity,
            _Out_writes_to_(Capacity, *Count) DtPair **Items,
            _Out_ UINT32 *Count) override
        {
            if (!Count || (Capacity && !Items))
                return E_POINTER;
            *Count = 0;
            while (*Count < Capacity && m_Position < m_List->size())
            {
                const HRESULT Status = DtMakePair((*m_List)[m_Position], &Items[*Count]);
                if (FAILED(Status))
                    return Status;
                m_Position++;
                (*Count)++;
            }
            return S_OK;
        }

    private:
        std::shared_ptr<const DtResources> m_List;
        size_t m_Position = 0;
    };

    const DtResource *
    DtFindResource(
        _In_ const DtResources &List,
        _In_opt_ HSTRING Key)
    {
        for (const DtResource &Item : List)
        {
            if (rt::View(Item.Key.Get()) == rt::View(Key))
                return &Item;
        }
        return nullptr;
    }

    HRESULT
    DtCopyResources(
        _In_ const DtResources &List,
        _Out_ std::shared_ptr<const DtResources> &Copy)
    {
        try
        {
            auto Fresh = std::make_shared<DtResources>();
            Fresh->resize(List.size());
            for (size_t Index = 0; Index < List.size(); Index++)
            {
                const HRESULT Status = (*Fresh)[Index].Key.Duplicate(List[Index].Key.Get());
                if (FAILED(Status))
                    return Status;
                (*Fresh)[Index].Value = List[Index].Value;
            }
            Copy = std::move(Fresh);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }

    class DtResourceMapView final : public rt::Object<DtResourceMapView, ::DtResourceMapView, DtPairIterable>
    {
    public:
        static const wchar_t *ClassName()
        {
            return L"Windows.Foundation.Collections.IMapView`2<String, Windows.Storage.Streams.RandomAccessStreamReference>";
        }

        explicit DtResourceMapView(
            _In_ std::shared_ptr<const DtResources> List) : m_List(std::move(List))
        {
        }

        STDMETHODIMP
        Lookup(
            _In_opt_ HSTRING Key,
            _COM_Outptr_result_maybenull_ wss::IRandomAccessStreamReference **Value) override
        {
            const DtResource *Found;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            Found = DtFindResource(*m_List, Key);
            if (!Found)
                return E_BOUNDS;
            return Found->Value.CopyTo(Value);
        }

        STDMETHODIMP
        get_Size(
            _Out_ UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = static_cast<UINT32>(m_List->size());
            return S_OK;
        }

        STDMETHODIMP
        HasKey(
            _In_opt_ HSTRING Key,
            _Out_ boolean *Found) override
        {
            if (!Found)
                return E_POINTER;
            *Found = DtFindResource(*m_List, Key) != nullptr;
            return S_OK;
        }

        STDMETHODIMP
        Split(
            _Outptr_result_maybenull_ ::DtResourceMapView **First,
            _Outptr_result_maybenull_ ::DtResourceMapView **Second) override
        {
            if (!First || !Second)
                return E_POINTER;
            *First = nullptr;
            *Second = nullptr;
            return S_OK;
        }

        STDMETHODIMP
        First(
            _COM_Outptr_ DtPairIterator **Iterator) override
        {
            return rt::MakeAs<DtPairIterator>(new (std::nothrow) DtResourceIterator(m_List), Iterator);
        }

    private:
        std::shared_ptr<const DtResources> m_List;
    };

    class DtResourceMapObject final : public rt::Object<DtResourceMapObject, DtResourceMap, DtPairIterable>
    {
    public:
        static const wchar_t *ClassName()
        {
            return L"Windows.Foundation.Collections.IMap`2<String, Windows.Storage.Streams.RandomAccessStreamReference>";
        }

        STDMETHODIMP
        Lookup(
            _In_opt_ HSTRING Key,
            _COM_Outptr_result_maybenull_ wss::IRandomAccessStreamReference **Value) override
        {
            const DtResource *Found;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            std::scoped_lock Lock(m_Lock);
            Found = DtFindResource(m_List, Key);
            if (!Found)
                return E_BOUNDS;
            return Found->Value.CopyTo(Value);
        }

        STDMETHODIMP
        get_Size(
            _Out_ UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Size = static_cast<UINT32>(m_List.size());
            return S_OK;
        }

        STDMETHODIMP
        HasKey(
            _In_opt_ HSTRING Key,
            _Out_ boolean *Found) override
        {
            if (!Found)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Found = DtFindResource(m_List, Key) != nullptr;
            return S_OK;
        }

        STDMETHODIMP
        GetView(
            _COM_Outptr_ ::DtResourceMapView **View) override
        {
            std::shared_ptr<const DtResources> Copy;
            HRESULT Status;

            if (!View)
                return E_POINTER;
            *View = nullptr;
            {
                std::scoped_lock Lock(m_Lock);
                Status = DtCopyResources(m_List, Copy);
            }
            if (FAILED(Status))
                return Status;
            return rt::MakeAs<::DtResourceMapView>(new (std::nothrow) DtResourceMapView(std::move(Copy)), View);
        }

        STDMETHODIMP
        Insert(
            _In_opt_ HSTRING Key,
            _In_opt_ wss::IRandomAccessStreamReference *Value,
            _Out_ boolean *Replaced) override
        {
            DtResource Item;
            HRESULT Status;

            if (!Replaced)
                return E_POINTER;
            *Replaced = FALSE;
            Status = Item.Key.Duplicate(Key);
            if (FAILED(Status))
                return Status;
            Item.Value = Value;
            std::scoped_lock Lock(m_Lock);
            for (DtResource &Existing : m_List)
            {
                if (rt::View(Existing.Key.Get()) == rt::View(Key))
                {
                    Existing.Value = std::move(Item.Value);
                    *Replaced = TRUE;
                    return S_OK;
                }
            }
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
        Remove(
            _In_opt_ HSTRING Key) override
        {
            std::scoped_lock Lock(m_Lock);
            for (auto Item = m_List.begin(); Item != m_List.end(); ++Item)
            {
                if (rt::View(Item->Key.Get()) == rt::View(Key))
                {
                    m_List.erase(Item);
                    return S_OK;
                }
            }
            return E_BOUNDS;
        }

        STDMETHODIMP
        Clear() override
        {
            std::scoped_lock Lock(m_Lock);
            m_List.clear();
            return S_OK;
        }

        STDMETHODIMP
        First(
            _COM_Outptr_ DtPairIterator **Iterator) override
        {
            std::shared_ptr<const DtResources> Copy;
            HRESULT Status;

            if (!Iterator)
                return E_POINTER;
            *Iterator = nullptr;
            {
                std::scoped_lock Lock(m_Lock);
                Status = DtCopyResources(m_List, Copy);
            }
            if (FAILED(Status))
                return Status;
            return rt::MakeAs<DtPairIterator>(new (std::nothrow) DtResourceIterator(std::move(Copy)), Iterator);
        }

    private:
        std::mutex m_Lock;
        DtResources m_List;
    };

    /* IAsyncOperation<String>; rt::AsyncOperation holds interface results only */
    class DtTextOperation final : public rt::Object<DtTextOperation, wf::IAsyncOperation<HSTRING>, wf::IAsyncInfo>
    {
        using Handler = wf::IAsyncOperationCompletedHandler<HSTRING>;

    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return L"Windows.Foundation.IAsyncOperation`1<String>"; }

        VOID
        Finish(
            _In_ HRESULT Status,
            _In_opt_ HSTRING Text)
        {
            {
                std::scoped_lock Lock(m_Lock);
                if (m_Done || m_Closed)
                    return;
                if (m_State == wf::AsyncStatus_Started)
                {
                    if (SUCCEEDED(Status))
                        Status = m_Text.Duplicate(Text);
                    m_Error = Status;
                    m_State = FAILED(Status) ? wf::AsyncStatus_Error : wf::AsyncStatus_Completed;
                }
                m_Done = true;
            }
            Notify();
        }

        STDMETHODIMP
        put_Completed(
            _In_opt_ Handler *Callback) override
        {
            bool Done;
            HRESULT Status;
            {
                std::scoped_lock Lock(m_Lock);
                if (m_Closed)
                    return E_ILLEGAL_METHOD_CALL;
                if (m_HandlerSet)
                    return E_ILLEGAL_DELEGATE_ASSIGNMENT;
                m_HandlerSet = true;
                if (!Callback)
                    return S_OK;
                Status = RoGetAgileReference(AGILEREFERENCE_DEFAULT, __uuidof(Handler), Callback, m_Handler.Put());
                if (FAILED(Status))
                    return Status;
                Done = m_Done;
            }
            if (Done)
                Notify();
            return S_OK;
        }

        STDMETHODIMP
        get_Completed(
            _COM_Outptr_result_maybenull_ Handler **Callback) override
        {
            rt::ComPtr<IAgileReference> Reference;

            if (!Callback)
                return E_POINTER;
            *Callback = nullptr;
            {
                std::scoped_lock Lock(m_Lock);
                if (m_Closed)
                    return E_ILLEGAL_METHOD_CALL;
                Reference = m_Handler;
            }
            if (!Reference)
                return S_OK;
            return Reference->Resolve(__uuidof(Handler), reinterpret_cast<void **>(Callback));
        }

        STDMETHODIMP
        GetResults(
            _Out_ HSTRING *Text) override
        {
            if (!Text)
                return E_POINTER;
            *Text = nullptr;
            std::scoped_lock Lock(m_Lock);
            if (m_State == wf::AsyncStatus_Error)
                return m_Error;
            if (m_State != wf::AsyncStatus_Completed || m_Closed)
                return E_ILLEGAL_METHOD_CALL;
            return m_Text.CopyTo(Text);
        }

        STDMETHODIMP
        get_Id(
            _Out_ UINT32 *Id) override
        {
            if (!Id)
                return E_POINTER;
            *Id = 1;
            std::scoped_lock Lock(m_Lock);
            return m_Closed ? E_ILLEGAL_METHOD_CALL : S_OK;
        }

        STDMETHODIMP
        get_Status(
            _Out_ wf::AsyncStatus *State) override
        {
            if (!State)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *State = m_State;
            return m_Closed ? E_ILLEGAL_METHOD_CALL : S_OK;
        }

        STDMETHODIMP
        get_ErrorCode(
            _Out_ HRESULT *Error) override
        {
            if (!Error)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            if (m_Closed)
            {
                *Error = E_ILLEGAL_METHOD_CALL;
                return E_ILLEGAL_METHOD_CALL;
            }
            *Error = m_State == wf::AsyncStatus_Error ? m_Error : S_OK;
            return S_OK;
        }

        STDMETHODIMP
        Cancel() override
        {
            std::scoped_lock Lock(m_Lock);
            if (m_State == wf::AsyncStatus_Started)
                m_State = wf::AsyncStatus_Canceled;
            return S_OK;
        }

        STDMETHODIMP
        Close() override
        {
            std::scoped_lock Lock(m_Lock);
            if (m_State == wf::AsyncStatus_Started)
                return E_ILLEGAL_STATE_CHANGE;
            m_Closed = true;
            return S_OK;
        }

    private:
        VOID
        Notify()
        {
            rt::ComPtr<IAgileReference> Reference;
            rt::ComPtr<Handler> Callback;
            wf::AsyncStatus State;
            {
                std::scoped_lock Lock(m_Lock);
                if (!m_Handler || m_Notified)
                    return;
                m_Notified = true;
                Reference = std::move(m_Handler);
                State = m_State;
            }
            if (FAILED(Reference->Resolve(__uuidof(Handler), Callback.PutVoid())) || !Callback)
                return;
            rt::ComPtr<DtTextOperation> Self(this);
            Callback->Invoke(this, State);
        }

        std::mutex m_Lock;
        wf::AsyncStatus m_State = wf::AsyncStatus_Started;
        HRESULT m_Error = S_OK;
        rt::String m_Text;
        rt::ComPtr<IAgileReference> m_Handler;
        bool m_HandlerSet = false;
        bool m_Notified = false;
        bool m_Done = false;
        bool m_Closed = false;
    };
}

HRESULT
DtCreateStringVector(
    _In_ std::vector<std::wstring> Items,
    _COM_Outptr_ wfc::IVector<HSTRING> **Vector)
{
    DtList<HSTRING> List;

    *Vector = nullptr;
    try
    {
        List.resize(Items.size());
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    for (size_t Index = 0; Index < Items.size(); Index++)
    {
        const HRESULT Status = List[Index].Set(Items[Index]);
        if (FAILED(Status))
            return Status;
    }
    return rt::MakeAs<wfc::IVector<HSTRING>>(new (std::nothrow) DtStringVector(std::move(List)), Vector);
}

HRESULT
DtCreateStorageItemView(
    _In_ std::vector<rt::ComPtr<ws::IStorageItem>> Items,
    _COM_Outptr_ DtStorageItems **View)
{
    std::shared_ptr<const DtList<ws::IStorageItem *>> List;

    *View = nullptr;
    try
    {
        List = std::make_shared<const DtList<ws::IStorageItem *>>(std::move(Items));
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    return rt::MakeAs<DtStorageItems>(new (std::nothrow) DtListView<ws::IStorageItem *, DtItemViewName>(std::move(List)), View);
}

HRESULT
DtCreateResourceMap(
    _COM_Outptr_ DtResourceMap **Map)
{
    return rt::MakeAs<DtResourceMap>(new (std::nothrow) DtResourceMapObject(), Map);
}

HRESULT
DtCreateTextOperation(
    _COM_Outptr_ wf::IAsyncOperation<HSTRING> **Operation)
{
    return rt::MakeAs<wf::IAsyncOperation<HSTRING>>(new (std::nothrow) DtTextOperation(), Operation);
}

VOID
DtFinishTextOperation(
    _In_ wf::IAsyncOperation<HSTRING> *Operation,
    _In_ HRESULT Status,
    _In_opt_ HSTRING Text)
{
    static_cast<DtTextOperation *>(Operation)->Finish(Status, Text);
}
