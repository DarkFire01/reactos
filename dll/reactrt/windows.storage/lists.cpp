/*
 * PROJECT:     ReactOS Windows Storage
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Item lists, string vectors, text operations and thread pool actions of the file API
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "storage.hpp"

namespace
{
    template <class Public>
    using AbiOf = typename wf::Internal::GetAbiType<typename wfc::IVectorView<Public>::T_complex>::type;

    template <class Public>
    using Items = std::vector<typename rt::Abi<AbiOf<Public>>::Storage>;

    template <class Public>
    class ListIterator final : public rt::Object<ListIterator<Public>, wfc::IIterator<Public>>
    {
        using Abi = AbiOf<Public>;

    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IIterator`1"; }

        explicit ListIterator(
            std::shared_ptr<const Items<Public>> List) noexcept : m_List(std::move(List))
        {
        }

        STDMETHODIMP
        get_Current(
            Abi *Item) override
        {
            if (!Item)
                return E_POINTER;
            *Item = Abi();
            if (m_Index >= m_List->size())
                return E_BOUNDS;
            return rt::Abi<Abi>::CopyOut((*m_List)[m_Index], Item);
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
            Abi *Out,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Out))
                return E_POINTER;
            *Actual = 0;
            while (*Actual < Capacity && m_Index < m_List->size())
            {
                const HRESULT Status = rt::Abi<Abi>::CopyOut((*m_List)[m_Index], &Out[*Actual]);
                if (FAILED(Status))
                    return Status;
                m_Index++;
                (*Actual)++;
            }
            return S_OK;
        }

    private:
        std::shared_ptr<const Items<Public>> m_List;
        size_t m_Index = 0;
    };

    /* A fixed list; Naming gives its runtime class name */
    template <class Public, class Naming>
    class ListView final : public rt::Object<ListView<Public, Naming>, wfc::IVectorView<Public>, wfc::IIterable<Public>>
    {
        using Abi = AbiOf<Public>;

    public:
        static const wchar_t *ClassName() { return Naming::Value; }

        explicit ListView(
            std::shared_ptr<const Items<Public>> List) noexcept : m_List(std::move(List))
        {
        }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            Abi *Item) override
        {
            if (!Item)
                return E_POINTER;
            *Item = Abi();
            if (Index >= m_List->size())
                return E_BOUNDS;
            return rt::Abi<Abi>::CopyOut((*m_List)[Index], Item);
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
            Abi Value,
            UINT32 *Index,
            boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;
            for (size_t Position = 0; Position < m_List->size(); Position++)
            {
                if (Same(rt::Abi<Abi>::Borrow((*m_List)[Position]), Value))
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
            Abi *Out,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Out))
                return E_POINTER;
            *Actual = 0;
            if (Start > m_List->size())
                return E_BOUNDS;
            for (size_t Position = Start; Position < m_List->size() && *Actual < Capacity; Position++)
            {
                const HRESULT Status = rt::Abi<Abi>::CopyOut((*m_List)[Position], &Out[*Actual]);
                if (FAILED(Status))
                    return Status;
                (*Actual)++;
            }
            return S_OK;
        }

        STDMETHODIMP
        First(
            wfc::IIterator<Public> **Iterator) override
        {
            return rt::MakeAs<wfc::IIterator<Public>>(new (std::nothrow) ListIterator<Public>(m_List), Iterator);
        }

    private:
        static bool
        Same(
            Abi Left,
            Abi Right) noexcept
        {
            if constexpr (std::is_same_v<Abi, HSTRING>)
                return rt::Abi<HSTRING>::Compare(Left, Right) == 0;
            else
                return Left == Right;
        }

        std::shared_ptr<const Items<Public>> m_List;
    };

    struct FileListName
    {
        static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IVectorView`1<Windows.Storage.StorageFile>";
    };

    struct FolderListName
    {
        static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IVectorView`1<Windows.Storage.StorageFolder>";
    };

    struct ItemListName
    {
        static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IVectorView`1<Windows.Storage.IStorageItem>";
    };

    struct StringViewName
    {
        static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IVectorView`1<String>";
    };

    /* A changeable list of strings; views and iterators work on a copy taken when they are made */
    class StringVector final : public rt::Object<StringVector, wfc::IVector<HSTRING>, wfc::IIterable<HSTRING>>
    {
        using Strings = Items<HSTRING>;

    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IVector`1<String>"; }

        explicit StringVector(
            Strings &&List) noexcept : m_List(std::move(List))
        {
        }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            HSTRING *Item) override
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
            wfc::IVectorView<HSTRING> **View) override
        {
            std::shared_ptr<const Strings> Copy = Snapshot();
            if (!Copy)
                return E_OUTOFMEMORY;
            return rt::MakeAs<wfc::IVectorView<HSTRING>>(new (std::nothrow) ListView<HSTRING, StringViewName>(std::move(Copy)), View);
        }

        STDMETHODIMP
        IndexOf(
            HSTRING Value,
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
                if (rt::Abi<HSTRING>::Compare(m_List[Position].Get(), Value) == 0)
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
            HSTRING Value) override
        {
            std::scoped_lock Lock(m_Lock);
            if (Index >= m_List.size())
                return E_BOUNDS;
            return m_List[Index].Duplicate(Value);
        }

        STDMETHODIMP
        InsertAt(
            UINT32 Index,
            HSTRING Value) override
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
            HSTRING Value) override
        {
            UINT32 Size;
            {
                std::scoped_lock Lock(m_Lock);
                Size = static_cast<UINT32>(m_List.size());
            }
            return InsertAt(Size, Value);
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
            HSTRING *Out,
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
                const HRESULT Status = m_List[Position].CopyTo(&Out[*Actual]);
                if (FAILED(Status))
                    return Status;
                (*Actual)++;
            }
            return S_OK;
        }

        STDMETHODIMP
        ReplaceAll(
            UINT32 Count,
            HSTRING *Values) override
        {
            Strings Fresh;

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
                const HRESULT Status = Fresh[Index].Duplicate(Values[Index]);
                if (FAILED(Status))
                    return Status;
            }
            std::scoped_lock Lock(m_Lock);
            m_List = std::move(Fresh);
            return S_OK;
        }

        STDMETHODIMP
        First(
            wfc::IIterator<HSTRING> **Iterator) override
        {
            std::shared_ptr<const Strings> Copy = Snapshot();
            if (!Copy)
                return E_OUTOFMEMORY;
            return rt::MakeAs<wfc::IIterator<HSTRING>>(new (std::nothrow) ListIterator<HSTRING>(std::move(Copy)), Iterator);
        }

    private:
        std::shared_ptr<const Strings>
        Snapshot() noexcept
        {
            try
            {
                std::scoped_lock Lock(m_Lock);
                return std::make_shared<const Strings>(m_List);
            }
            catch (...)
            {
                return nullptr;
            }
        }

        std::mutex m_Lock;
        Strings m_List;
    };

    template <class Public, class Naming, class Interface>
    HRESULT
    MakeList(
        _In_ const std::vector<rt::ComPtr<Interface>> &Source,
        _Outptr_ wfc::IVectorView<Public> **List) noexcept
    {
        if (!List)
            return E_POINTER;
        *List = nullptr;

        std::shared_ptr<Items<Public>> Copy;
        try
        {
            Copy = std::make_shared<Items<Public>>(Source.begin(), Source.end());
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return rt::MakeAs<wfc::IVectorView<Public>>(new (std::nothrow) ListView<Public, Naming>(std::move(Copy)), List);
    }

    /* IAsyncOperation<String>; rt::AsyncOperation keeps interface results only, so text gets its own */
    class TextOperation final : public rt::Object<TextOperation, WsTextOperation, wf::IAsyncInfo>
    {
        using Handler = wf::IAsyncOperationCompletedHandler<HSTRING>;

    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return L"Windows.Foundation.IAsyncOperation`1<String>"; }

        VOID
        Finish(
            _In_ HRESULT Status,
            _In_ std::wstring_view Text) noexcept
        {
            {
                std::scoped_lock Lock(m_Lock);
                if (m_Finished || m_Closed)
                    return;

                /* A canceled operation stays canceled whatever the producer found */
                if (m_Status == wf::AsyncStatus_Started)
                {
                    if (SUCCEEDED(Status))
                        Status = m_Result.Set(Text);
                    m_Error = Status;
                    m_Status = FAILED(Status) ? wf::AsyncStatus_Error : wf::AsyncStatus_Completed;
                }
                m_Finished = true;
            }
            Fire();
        }

        STDMETHODIMP
        put_Completed(
            Handler *Callback) override
        {
            bool Done;
            {
                std::scoped_lock Lock(m_Lock);
                if (m_Closed)
                    return E_ILLEGAL_METHOD_CALL;
                if (m_Assigned)
                    return E_ILLEGAL_DELEGATE_ASSIGNMENT;
                m_Assigned = true;
                if (!Callback)
                    return S_OK;
                const HRESULT Status = RoGetAgileReference(AGILEREFERENCE_DEFAULT, __uuidof(Handler), Callback, m_Handler.Put());
                if (FAILED(Status))
                    return Status;
                Done = m_Finished;
            }
            if (Done)
                Fire();
            return S_OK;
        }

        STDMETHODIMP
        get_Completed(
            Handler **Callback) override
        {
            if (!Callback)
                return E_POINTER;
            *Callback = nullptr;
            rt::ComPtr<IAgileReference> Reference;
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
            HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            std::scoped_lock Lock(m_Lock);
            if (m_Status == wf::AsyncStatus_Error)
                return m_Error;
            if (m_Status != wf::AsyncStatus_Completed || m_Closed)
                return E_ILLEGAL_METHOD_CALL;
            return m_Result.CopyTo(Value);
        }

        STDMETHODIMP
        get_Id(
            UINT32 *Id) override
        {
            if (!Id)
                return E_POINTER;
            *Id = 1;
            std::scoped_lock Lock(m_Lock);
            return m_Closed ? E_ILLEGAL_METHOD_CALL : S_OK;
        }

        STDMETHODIMP
        get_Status(
            wf::AsyncStatus *Status) override
        {
            if (!Status)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Status = m_Status;
            return m_Closed ? E_ILLEGAL_METHOD_CALL : S_OK;
        }

        STDMETHODIMP
        get_ErrorCode(
            HRESULT *Error) override
        {
            if (!Error)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            if (m_Closed)
            {
                *Error = E_ILLEGAL_METHOD_CALL;
                return E_ILLEGAL_METHOD_CALL;
            }
            *Error = m_Status == wf::AsyncStatus_Error ? m_Error : S_OK;
            return S_OK;
        }

        STDMETHODIMP
        Cancel() override
        {
            std::scoped_lock Lock(m_Lock);
            if (m_Status == wf::AsyncStatus_Started)
                m_Status = wf::AsyncStatus_Canceled;
            return S_OK;
        }

        STDMETHODIMP
        Close() override
        {
            std::scoped_lock Lock(m_Lock);
            if (m_Status == wf::AsyncStatus_Started)
                return E_ILLEGAL_STATE_CHANGE;
            m_Closed = true;
            return S_OK;
        }

    private:
        VOID
        Fire() noexcept
        {
            rt::ComPtr<IAgileReference> Reference;
            wf::AsyncStatus Status;
            {
                std::scoped_lock Lock(m_Lock);
                if (!m_Handler || m_Fired)
                    return;
                m_Fired = true;
                Reference = std::move(m_Handler);
                m_Handler.Reset();
                Status = m_Status;
            }

            rt::ComPtr<Handler> Callback;
            if (FAILED(Reference->Resolve(__uuidof(Handler), Callback.PutVoid())) || !Callback)
                return;
            rt::ComPtr<TextOperation> Self(this);
            Callback->Invoke(this, Status);
        }

        std::mutex m_Lock;
        wf::AsyncStatus m_Status = wf::AsyncStatus_Started;
        HRESULT m_Error = S_OK;
        rt::String m_Result;
        rt::ComPtr<IAgileReference> m_Handler;
        bool m_Assigned = false;
        bool m_Fired = false;
        bool m_Finished = false;
        bool m_Closed = false;
    };
}

HRESULT
WsCreateFileList(
    _In_ const std::vector<rt::ComPtr<ws::IStorageFile>> &Items,
    _Outptr_ WsFileList **List) noexcept
{
    return MakeList<ws::StorageFile *, FileListName>(Items, List);
}

HRESULT
WsCreateFolderList(
    _In_ const std::vector<rt::ComPtr<ws::IStorageFolder>> &Items,
    _Outptr_ WsFolderList **List) noexcept
{
    return MakeList<ws::StorageFolder *, FolderListName>(Items, List);
}

HRESULT
WsCreateItemList(
    _In_ const std::vector<rt::ComPtr<ws::IStorageItem>> &Items,
    _Outptr_ WsItemList **List) noexcept
{
    return MakeList<ws::IStorageItem *, ItemListName>(Items, List);
}

HRESULT
WsCreateStringVector(
    _In_ std::vector<std::wstring> &&Source,
    _Outptr_ wfc::IVector<HSTRING> **Vector) noexcept
{
    Items<HSTRING> List;

    if (!Vector)
        return E_POINTER;
    *Vector = nullptr;
    try
    {
        List.resize(Source.size());
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    for (size_t Index = 0; Index < Source.size(); Index++)
    {
        const HRESULT Status = List[Index].Set(Source[Index]);
        if (FAILED(Status))
            return Status;
    }
    return rt::MakeAs<wfc::IVector<HSTRING>>(new (std::nothrow) StringVector(std::move(List)), Vector);
}

HRESULT
WsCreateTextOperation(
    _Outptr_ WsTextOperation **Operation) noexcept
{
    return rt::MakeAs<WsTextOperation>(new (std::nothrow) TextOperation(), Operation);
}

VOID
WsCompleteTextOperation(
    _In_ WsTextOperation *Operation,
    _In_ HRESULT Status,
    _In_ std::wstring_view Text) noexcept
{
    static_cast<TextOperation *>(Operation)->Finish(Status, Text);
}

/**
 * @brief
 * Hands Handler, an IWorkItemHandler, to Windows.System.Threading.ThreadPool.RunAsync.
 */
HRESULT
WsRunActionWork(
    _In_ IUnknown *Handler,
    _Outptr_ wf::IAsyncAction **Action) noexcept
{
    rt::ComPtr<ABI::Windows::System::Threading::IThreadPoolStatics> Pool;
    rt::ComPtr<ABI::Windows::System::Threading::IWorkItemHandler> Work;
    rt::StringReference ClassId(L"Windows.System.Threading.ThreadPool");

    *Action = nullptr;
    HRESULT Status = Handler->QueryInterface(__uuidof(ABI::Windows::System::Threading::IWorkItemHandler), Work.PutVoid());
    if (SUCCEEDED(Status))
        Status = RoGetActivationFactory(ClassId.Get(), __uuidof(ABI::Windows::System::Threading::IThreadPoolStatics), Pool.PutVoid());
    if (FAILED(Status))
        return Status;
    return Pool->RunAsync(Work.Get(), Action);
}
