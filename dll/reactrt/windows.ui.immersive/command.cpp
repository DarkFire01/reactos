/*
 * PROJECT:     ReactOS Windows.UI.Popups
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     UICommand, UICommandSeparator and the bounded command lists
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "popups.hpp"

namespace
{
    constexpr std::wstring_view SeparatorClass = L"Windows.UI.Popups.UICommandSeparator";

    /* A command; the separator is the same object under its own class name */
    template <bool IsSeparator>
    class CommandObject final : public rt::Object<CommandObject<IsSeparator>, wup::IUICommand>
    {
    public:
        static const wchar_t *
        ClassName()
        {
            return IsSeparator ? SeparatorClass.data() : L"Windows.UI.Popups.UICommand";
        }

        STDMETHODIMP
        get_Label(
            _Out_ HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            return m_Label.CopyTo(Value);
        }

        STDMETHODIMP
        put_Label(
            _In_opt_ HSTRING Value) override
        {
            rt::String Copy;
            const HRESULT Status = Copy.Duplicate(Value);
            if (FAILED(Status))
                return Status;
            std::scoped_lock Lock(m_Lock);
            m_Label = std::move(Copy);
            return S_OK;
        }

        /* Handlers live in the global interface table, so any apartment gets one it can call */
        STDMETHODIMP
        get_Invoked(
            _Outptr_result_maybenull_ wup::IUICommandInvokedHandler **Value) override
        {
            if (!Value)
                return E_POINTER;
            rt::GlobalPtr<wup::IUICommandInvokedHandler> Handler;
            {
                std::scoped_lock Lock(m_Lock);
                Handler = m_Invoked;
            }
            *Value = Handler.Get().Detach();
            return S_OK;
        }

        STDMETHODIMP
        put_Invoked(
            _In_opt_ wup::IUICommandInvokedHandler *Value) override
        {
            rt::GlobalPtr<wup::IUICommandInvokedHandler> Handler;
            const HRESULT Status = Handler.Register(Value);
            if (FAILED(Status))
                return Status;
            std::scoped_lock Lock(m_Lock);
            m_Invoked = std::move(Handler);
            return S_OK;
        }

        STDMETHODIMP
        get_Id(
            _Outptr_result_maybenull_ IInspectable **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            rt::ComPtr<IAgileReference> Reference;
            {
                std::scoped_lock Lock(m_Lock);
                Reference = m_Id;
            }
            if (!Reference)
                return S_OK;
            return Reference->Resolve(__uuidof(IInspectable), reinterpret_cast<void **>(Value));
        }

        STDMETHODIMP
        put_Id(
            _In_opt_ IInspectable *Value) override
        {
            rt::ComPtr<IAgileReference> Reference;
            if (Value)
            {
                const HRESULT Status = RoGetAgileReference(AGILEREFERENCE_DEFAULT, __uuidof(IInspectable), Value, Reference.Put());
                if (FAILED(Status))
                    return Status;
            }
            std::scoped_lock Lock(m_Lock);
            m_Id = std::move(Reference);
            return S_OK;
        }

    private:
        std::mutex m_Lock;
        rt::String m_Label;
        rt::GlobalPtr<wup::IUICommandInvokedHandler> m_Invoked;
        rt::ComPtr<IAgileReference> m_Id;
    };

    class CommandFactory final : public rt::ActivationFactory<CommandFactory, wup::IUICommandFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Popups.UICommand"; }

        STDMETHODIMP
        ActivateInstance(
            _COM_Outptr_ IInspectable **Instance) override
        {
            return rt::MakeAs<IInspectable>(new (std::nothrow) CommandObject<false>(), Instance);
        }

        STDMETHODIMP
        Create(
            _In_opt_ HSTRING Label,
            _COM_Outptr_ wup::IUICommand **Instance) override
        {
            return CreateWithHandlerAndId(Label, nullptr, nullptr, Instance);
        }

        STDMETHODIMP
        CreateWithHandler(
            _In_opt_ HSTRING Label,
            _In_opt_ wup::IUICommandInvokedHandler *Action,
            _COM_Outptr_ wup::IUICommand **Instance) override
        {
            return CreateWithHandlerAndId(Label, Action, nullptr, Instance);
        }

        STDMETHODIMP
        CreateWithHandlerAndId(
            _In_opt_ HSTRING Label,
            _In_opt_ wup::IUICommandInvokedHandler *Action,
            _In_opt_ IInspectable *Id,
            _COM_Outptr_ wup::IUICommand **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;

            rt::ComPtr<wup::IUICommand> Created = rt::Adopt<wup::IUICommand>(new (std::nothrow) CommandObject<false>());
            if (!Created)
                return E_OUTOFMEMORY;
            HRESULT Status = Created->put_Label(Label);
            if (SUCCEEDED(Status))
                Status = Created->put_Invoked(Action);
            if (SUCCEEDED(Status))
                Status = Created->put_Id(Id);
            if (SUCCEEDED(Status))
                *Instance = Created.Detach();
            return Status;
        }
    };

    class SeparatorFactory final : public rt::ActivationFactory<SeparatorFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Popups.UICommandSeparator"; }

        STDMETHODIMP
        ActivateInstance(
            _COM_Outptr_ IInspectable **Instance) override
        {
            return rt::MakeAs<IInspectable>(new (std::nothrow) CommandObject<true>(), Instance);
        }
    };

    using SharedList = std::shared_ptr<const PopCommandList>;

    class CommandIterator final : public rt::Object<CommandIterator, wfc::IIterator<wup::IUICommand *>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IIterator`1<Windows.UI.Popups.IUICommand>"; }

        explicit CommandIterator(
            _In_ SharedList Items) noexcept : m_Items(std::move(Items))
        {
        }

        STDMETHODIMP
        get_Current(
            _Outptr_result_maybenull_ wup::IUICommand **Current) override
        {
            if (!Current)
                return E_POINTER;
            *Current = nullptr;
            if (m_Position >= m_Items->size())
                return E_BOUNDS;
            return (*m_Items)[m_Position].CopyTo(Current);
        }

        STDMETHODIMP
        get_HasCurrent(
            _Out_ boolean *HasCurrent) override
        {
            if (!HasCurrent)
                return E_POINTER;
            *HasCurrent = m_Position < m_Items->size();
            return S_OK;
        }

        STDMETHODIMP
        MoveNext(
            _Out_ boolean *HasCurrent) override
        {
            if (!HasCurrent)
                return E_POINTER;
            if (m_Position < m_Items->size())
                m_Position++;
            *HasCurrent = m_Position < m_Items->size();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            _In_ UINT32 Capacity,
            _Out_writes_to_(Capacity, *Actual) wup::IUICommand **Items,
            _Out_ UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;
            while (m_Position < m_Items->size() && *Actual < Capacity)
                (*m_Items)[m_Position++].CopyTo(&Items[(*Actual)++]);
            return S_OK;
        }

    private:
        SharedList m_Items;
        size_t m_Position = 0;
    };

    class CommandView final : public rt::Object<CommandView, wfc::IVectorView<wup::IUICommand *>, wfc::IIterable<wup::IUICommand *>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IVectorView`1<Windows.UI.Popups.IUICommand>"; }

        explicit CommandView(
            _In_ SharedList Items) noexcept : m_Items(std::move(Items))
        {
        }

        STDMETHODIMP
        GetAt(
            _In_ UINT32 Index,
            _Outptr_result_maybenull_ wup::IUICommand **Item) override
        {
            if (!Item)
                return E_POINTER;
            *Item = nullptr;
            if (Index >= m_Items->size())
                return E_BOUNDS;
            return (*m_Items)[Index].CopyTo(Item);
        }

        STDMETHODIMP
        get_Size(
            _Out_ UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = (UINT32)m_Items->size();
            return S_OK;
        }

        STDMETHODIMP
        IndexOf(
            _In_opt_ wup::IUICommand *Value,
            _Out_ UINT32 *Index,
            _Out_ boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;
            for (size_t Position = 0; Position < m_Items->size(); Position++)
            {
                if ((*m_Items)[Position].Get() == Value)
                {
                    *Index = (UINT32)Position;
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
            _Out_writes_to_(Capacity, *Actual) wup::IUICommand **Items,
            _Out_ UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;
            if (Start > m_Items->size())
                return E_BOUNDS;
            for (size_t Position = Start; Position < m_Items->size() && *Actual < Capacity; Position++)
                (*m_Items)[Position].CopyTo(&Items[(*Actual)++]);
            return S_OK;
        }

        STDMETHODIMP
        First(
            _COM_Outptr_ wfc::IIterator<wup::IUICommand *> **Iterator) override
        {
            return rt::MakeAs<wfc::IIterator<wup::IUICommand *>>(new (std::nothrow) CommandIterator(m_Items), Iterator);
        }

    private:
        SharedList m_Items;
    };

    /* The Commands of a dialog or menu; Append and InsertAt refuse to grow it past its limit */
    class CommandVector final : public rt::Object<CommandVector, wfc::IVector<wup::IUICommand *>, wfc::IIterable<wup::IUICommand *>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IVector`1<Windows.UI.Popups.IUICommand>"; }

        CommandVector(
            _In_ UINT32 Limit,
            _In_ UINT MessageId) noexcept : m_Limit(Limit), m_MessageId(MessageId)
        {
        }

        STDMETHODIMP
        GetAt(
            _In_ UINT32 Index,
            _Outptr_result_maybenull_ wup::IUICommand **Item) override
        {
            if (!Item)
                return E_POINTER;
            *Item = nullptr;
            std::scoped_lock Lock(m_Lock);
            if (Index >= m_Items.size())
                return E_BOUNDS;
            return m_Items[Index].CopyTo(Item);
        }

        STDMETHODIMP
        get_Size(
            _Out_ UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Size = (UINT32)m_Items.size();
            return S_OK;
        }

        STDMETHODIMP
        GetView(
            _COM_Outptr_ wfc::IVectorView<wup::IUICommand *> **View) override
        {
            SharedList Items;
            const HRESULT Status = Snapshot(Items);
            if (FAILED(Status))
            {
                if (View)
                    *View = nullptr;
                return Status;
            }
            return rt::MakeAs<wfc::IVectorView<wup::IUICommand *>>(new (std::nothrow) CommandView(std::move(Items)), View);
        }

        STDMETHODIMP
        IndexOf(
            _In_opt_ wup::IUICommand *Value,
            _Out_ UINT32 *Index,
            _Out_ boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;
            std::scoped_lock Lock(m_Lock);
            for (size_t Position = 0; Position < m_Items.size(); Position++)
            {
                if (m_Items[Position].Get() == Value)
                {
                    *Index = (UINT32)Position;
                    *Found = TRUE;
                    break;
                }
            }
            return S_OK;
        }

        STDMETHODIMP
        SetAt(
            _In_ UINT32 Index,
            _In_opt_ wup::IUICommand *Item) override
        {
            std::scoped_lock Lock(m_Lock);
            if (Index >= m_Items.size())
                return E_BOUNDS;
            m_Items[Index] = Item;
            return S_OK;
        }

        STDMETHODIMP
        InsertAt(
            _In_ UINT32 Index,
            _In_opt_ wup::IUICommand *Item) override
        {
            std::scoped_lock Lock(m_Lock);
            HRESULT Status = CheckRoom(m_Items.size() + 1);
            if (FAILED(Status))
                return Status;
            if (Index > m_Items.size())
                return E_BOUNDS;
            try
            {
                m_Items.insert(m_Items.begin() + Index, rt::ComPtr<wup::IUICommand>(Item));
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
            if (Index >= m_Items.size())
                return E_BOUNDS;
            m_Items.erase(m_Items.begin() + Index);
            return S_OK;
        }

        STDMETHODIMP
        Append(
            _In_opt_ wup::IUICommand *Item) override
        {
            std::scoped_lock Lock(m_Lock);
            const HRESULT Status = CheckRoom(m_Items.size() + 1);
            if (FAILED(Status))
                return Status;
            try
            {
                m_Items.emplace_back(Item);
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
            if (m_Items.empty())
                return E_BOUNDS;
            m_Items.pop_back();
            return S_OK;
        }

        STDMETHODIMP
        Clear() override
        {
            std::scoped_lock Lock(m_Lock);
            m_Items.clear();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            _In_ UINT32 Start,
            _In_ UINT32 Capacity,
            _Out_writes_to_(Capacity, *Actual) wup::IUICommand **Items,
            _Out_ UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;
            std::scoped_lock Lock(m_Lock);
            if (Start > m_Items.size())
                return E_BOUNDS;
            for (size_t Position = Start; Position < m_Items.size() && *Actual < Capacity; Position++)
                m_Items[Position].CopyTo(&Items[(*Actual)++]);
            return S_OK;
        }

        STDMETHODIMP
        ReplaceAll(
            _In_ UINT32 Count,
            _In_reads_(Count) wup::IUICommand **Items) override
        {
            if (Count && !Items)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            const HRESULT Status = CheckRoom(Count);
            if (FAILED(Status))
                return Status;
            try
            {
                PopCommandList Replacement(Items, Items + Count);
                m_Items = std::move(Replacement);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        STDMETHODIMP
        First(
            _COM_Outptr_ wfc::IIterator<wup::IUICommand *> **Iterator) override
        {
            SharedList Items;
            const HRESULT Status = Snapshot(Items);
            if (FAILED(Status))
            {
                if (Iterator)
                    *Iterator = nullptr;
                return Status;
            }
            return rt::MakeAs<wfc::IIterator<wup::IUICommand *>>(new (std::nothrow) CommandIterator(std::move(Items)), Iterator);
        }

        HRESULT
        Snapshot(
            _Out_ SharedList &Items)
        {
            try
            {
                std::scoped_lock Lock(m_Lock);
                Items = std::make_shared<const PopCommandList>(m_Items);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

    private:
        HRESULT
        CheckRoom(
            _In_ size_t Wanted)
        {
            if (Wanted <= m_Limit)
                return S_OK;
            if (m_MessageId)
                return PopOriginate(E_BOUNDS, m_MessageId);
            return E_BOUNDS;
        }

        const UINT32 m_Limit;
        const UINT m_MessageId;
        std::mutex m_Lock;
        PopCommandList m_Items;
    };
}

HRESULT
PopCreateCommand(
    _In_opt_ HSTRING Label,
    _COM_Outptr_ wup::IUICommand **Command)
{
    if (!Command)
        return E_POINTER;
    *Command = nullptr;

    rt::ComPtr<wup::IUICommand> Created = rt::Adopt<wup::IUICommand>(new (std::nothrow) CommandObject<false>());
    if (!Created)
        return E_OUTOFMEMORY;
    if (Label)
    {
        const HRESULT Status = Created->put_Label(Label);
        if (FAILED(Status))
            return Status;
    }
    *Command = Created.Detach();
    return S_OK;
}

/* Any implementation counts as a separator when it carries the separator class name */
bool
PopIsSeparator(
    _In_ wup::IUICommand *Command)
{
    rt::String Name;

    if (!Command || FAILED(Command->GetRuntimeClassName(Name.Put())))
        return false;
    return Name.View() == SeparatorClass;
}

HRESULT
PopCreateCommandVector(
    _In_ UINT32 Limit,
    _In_ UINT MessageId,
    _COM_Outptr_ wfc::IVector<wup::IUICommand *> **Vector)
{
    return rt::MakeAs<wfc::IVector<wup::IUICommand *>>(new (std::nothrow) CommandVector(Limit, MessageId), Vector);
}

HRESULT
PopSnapshotCommands(
    _In_ wfc::IVector<wup::IUICommand *> *Vector,
    _Out_ PopCommandList &List)
{
    UINT32 Count = 0;

    List.clear();
    HRESULT Status = Vector->get_Size(&Count);
    if (FAILED(Status))
        return Status;
    try
    {
        for (UINT32 Index = 0; Index < Count; Index++)
        {
            rt::ComPtr<wup::IUICommand> Item;
            Status = Vector->GetAt(Index, Item.Put());
            if (FAILED(Status))
                return Status;
            List.push_back(std::move(Item));
        }
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

/* Calls the command's Invoked handler with the command, when it has one */
HRESULT
PopInvokeCommand(
    _In_ wup::IUICommand *Command)
{
    rt::ComPtr<wup::IUICommandInvokedHandler> Handler;

    if (!Command)
        return S_OK;
    HRESULT Status = Command->get_Invoked(Handler.Put());
    if (SUCCEEDED(Status) && Handler)
        Status = Handler->Invoke(Command);
    return Status;
}

HRESULT
PopCreateCommandFactory(
    _COM_Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<CommandFactory>(Factory);
}

HRESULT
PopCreateSeparatorFactory(
    _COM_Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<SeparatorFactory>(Factory);
}
