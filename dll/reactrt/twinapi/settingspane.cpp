/*
 * PROJECT:     ReactOS Shell Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.ApplicationSettings.SettingsPane
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "twinapi.hpp"

namespace
{
    /* SettingsCommand.AccountsCommand, which the shell shows apart from the app commands */
    const GUID AccountsCommandId = { 0x03eedd2c, 0x8e23, 0x46ca, { 0xa2, 0x94, 0x52, 0x0e, 0x14, 0xed, 0x0f, 0x94 } };

    /* The Settings pane lists at most this many app commands */
    constexpr UINT32 MaxSettingsCommands = 8;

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

    /*
     * IVector<SettingsCommand> holding at most MaxSettingsCommands commands. Views and iterators
     * fail with E_CHANGED_STATE once the vector changes under them.
     */
    class CommandVector final : public rt::Object<CommandVector, as::ICommandVector, as::ICommandIterable>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.Foundation.Collections.IVector`1<Windows.UI.ApplicationSettings.SettingsCommand>"; }

        static constexpr ULONG WeakReferenceSlot = 1;

        HRESULT
        Snapshot(
            _In_ ULONG Version,
            _Out_ UINT32 *Size) noexcept
        {
            std::lock_guard<std::mutex> Guard(m_Lock);
            if (Version != m_Version)
                return E_CHANGED_STATE;
            *Size = static_cast<UINT32>(m_Items.size());
            return S_OK;
        }

        HRESULT
        ItemAt(
            _In_ ULONG Version,
            _In_ UINT32 Index,
            _Outptr_ pu::IUICommand **Item) noexcept
        {
            std::lock_guard<std::mutex> Guard(m_Lock);
            if (Version != m_Version)
                return E_CHANGED_STATE;
            if (Index >= m_Items.size())
                return E_BOUNDS;
            return m_Items[Index].CopyTo(Item);
        }

        ULONG
        Version() noexcept
        {
            std::lock_guard<std::mutex> Guard(m_Lock);
            return m_Version;
        }

        HRESULT
        Find(
            _In_opt_ ULONG *Version,
            _In_opt_ pu::IUICommand *Item,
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
                if (SameObject(m_Items[Position].Get(), Item))
                {
                    *Index = static_cast<UINT32>(Position);
                    *Found = TRUE;
                    break;
                }
            }
            return S_OK;
        }

        HRESULT
        CopyRange(
            _In_opt_ ULONG *Version,
            _In_ UINT32 Start,
            _In_ UINT32 Capacity,
            _Out_writes_to_(Capacity, *Actual) pu::IUICommand **Items,
            _Out_ UINT32 *Actual) noexcept
        {
            *Actual = 0;

            std::lock_guard<std::mutex> Guard(m_Lock);
            if (Version && *Version != m_Version)
                return E_CHANGED_STATE;
            if (Start > m_Items.size())
                return E_BOUNDS;
            UINT32 Copied = 0;
            for (size_t Position = Start; Position < m_Items.size() && Copied < Capacity; Position++)
                m_Items[Position].CopyTo(&Items[Copied++]);
            *Actual = Copied;
            return S_OK;
        }

        /* IVector */
        STDMETHODIMP
        GetAt(
            UINT32 Index,
            pu::IUICommand **Item) override
        {
            if (!Item)
                return E_POINTER;
            *Item = nullptr;
            return ItemAt(Version(), Index, Item);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            return Snapshot(Version(), Size);
        }

        STDMETHODIMP
        GetView(
            as::ICommandVectorView **View) override;

        STDMETHODIMP
        IndexOf(
            pu::IUICommand *Item,
            UINT32 *Index,
            boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            return Find(nullptr, Item, Index, Found);
        }

        STDMETHODIMP
        SetAt(
            UINT32 Index,
            pu::IUICommand *Item) override
        {
            std::lock_guard<std::mutex> Guard(m_Lock);
            if (Index >= m_Items.size())
                return E_BOUNDS;
            m_Items[Index] = Item;
            m_Version++;
            return S_OK;
        }

        STDMETHODIMP
        InsertAt(
            UINT32 Index,
            pu::IUICommand *Item) override
        {
            std::lock_guard<std::mutex> Guard(m_Lock);
            if (m_Items.size() >= MaxSettingsCommands)
                return TwOriginateError(E_BOUNDS, TwMsgTooManyCommands);
            if (Index > m_Items.size())
                return E_BOUNDS;
            try
            {
                m_Items.insert(m_Items.begin() + Index, rt::ComPtr<pu::IUICommand>(Item));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            m_Version++;
            return S_OK;
        }

        STDMETHODIMP
        RemoveAt(
            UINT32 Index) override
        {
            std::lock_guard<std::mutex> Guard(m_Lock);
            if (Index >= m_Items.size())
                return E_BOUNDS;
            m_Items.erase(m_Items.begin() + Index);
            m_Version++;
            return S_OK;
        }

        STDMETHODIMP
        Append(
            pu::IUICommand *Item) override
        {
            std::lock_guard<std::mutex> Guard(m_Lock);
            if (m_Items.size() >= MaxSettingsCommands)
                return TwOriginateError(E_BOUNDS, TwMsgTooManyCommands);
            try
            {
                m_Items.emplace_back(Item);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            m_Version++;
            return S_OK;
        }

        STDMETHODIMP
        RemoveAtEnd() override
        {
            std::lock_guard<std::mutex> Guard(m_Lock);
            if (m_Items.empty())
                return E_BOUNDS;
            m_Items.pop_back();
            m_Version++;
            return S_OK;
        }

        STDMETHODIMP
        Clear() override
        {
            std::lock_guard<std::mutex> Guard(m_Lock);
            m_Items.clear();
            m_Version++;
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Start,
            UINT32 Capacity,
            pu::IUICommand **Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            return CopyRange(nullptr, Start, Capacity, Items, Actual);
        }

        /* Replacing is not limited, like Windows; the shell fills the pane's copy this way */
        STDMETHODIMP
        ReplaceAll(
            UINT32 Count,
            pu::IUICommand **Items) override
        {
            std::vector<rt::ComPtr<pu::IUICommand>> Replacement;

            if (Count && !Items)
                return E_POINTER;
            try
            {
                Replacement.assign(Items, Items + Count);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }

            std::lock_guard<std::mutex> Guard(m_Lock);
            m_Items.swap(Replacement);
            m_Version++;
            return S_OK;
        }

        /* IIterable */
        STDMETHODIMP
        First(
            as::ICommandIterator **Iterator) override;

    private:
        std::mutex m_Lock;
        std::vector<rt::ComPtr<pu::IUICommand>> m_Items;
        ULONG m_Version = 0;
    };

    class CommandVectorView final : public rt::Object<CommandVectorView, as::ICommandVectorView, as::ICommandIterable>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.Foundation.Collections.IVectorView`1<Windows.UI.ApplicationSettings.SettingsCommand>"; }

        CommandVectorView(
            _In_ CommandVector *Owner,
            _In_ ULONG Version) noexcept : m_Owner(Owner), m_Version(Version)
        {
        }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            pu::IUICommand **Item) override
        {
            if (!Item)
                return E_POINTER;
            *Item = nullptr;
            return m_Owner->ItemAt(m_Version, Index, Item);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = 0;
            return m_Owner->Snapshot(m_Version, Size);
        }

        STDMETHODIMP
        IndexOf(
            pu::IUICommand *Item,
            UINT32 *Index,
            boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            return m_Owner->Find(&m_Version, Item, Index, Found);
        }

        STDMETHODIMP
        GetMany(
            UINT32 Start,
            UINT32 Capacity,
            pu::IUICommand **Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            return m_Owner->CopyRange(&m_Version, Start, Capacity, Items, Actual);
        }

        STDMETHODIMP
        First(
            as::ICommandIterator **Iterator) override;

    private:
        rt::ComPtr<CommandVector> m_Owner;
        ULONG m_Version;
    };

    class CommandIterator final : public rt::Object<CommandIterator, as::ICommandIterator>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.Foundation.Collections.IIterator`1<Windows.UI.ApplicationSettings.SettingsCommand>"; }

        CommandIterator(
            _In_ CommandVector *Owner,
            _In_ ULONG Version) noexcept : m_Owner(Owner), m_Version(Version)
        {
        }

        STDMETHODIMP
        get_Current(
            pu::IUICommand **Current) override
        {
            if (!Current)
                return E_POINTER;
            *Current = nullptr;
            return m_Owner->ItemAt(m_Version, m_Position, Current);
        }

        STDMETHODIMP
        get_HasCurrent(
            boolean *HasCurrent) override
        {
            UINT32 Size = 0;

            if (!HasCurrent)
                return E_POINTER;
            *HasCurrent = FALSE;
            HRESULT Status = m_Owner->Snapshot(m_Version, &Size);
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
            HRESULT Status = m_Owner->Snapshot(m_Version, &Size);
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
            pu::IUICommand **Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            HRESULT Status = m_Owner->CopyRange(&m_Version, m_Position, Capacity, Items, Actual);
            if (SUCCEEDED(Status))
                m_Position += *Actual;
            return Status;
        }

    private:
        rt::ComPtr<CommandVector> m_Owner;
        ULONG m_Version;
        UINT32 m_Position = 0;
    };

    STDMETHODIMP
    CommandVector::GetView(
        as::ICommandVectorView **View)
    {
        if (!View)
            return E_POINTER;
        return rt::MakeAs<as::ICommandVectorView>(new (std::nothrow) CommandVectorView(this, Version()), View);
    }

    STDMETHODIMP
    CommandVector::First(
        as::ICommandIterator **Iterator)
    {
        if (!Iterator)
            return E_POINTER;
        return rt::MakeAs<as::ICommandIterator>(new (std::nothrow) CommandIterator(this, Version()), Iterator);
    }

    STDMETHODIMP
    CommandVectorView::First(
        as::ICommandIterator **Iterator)
    {
        if (!Iterator)
            return E_POINTER;
        return rt::MakeAs<as::ICommandIterator>(new (std::nothrow) CommandIterator(m_Owner.Get(), m_Version), Iterator);
    }

    /* Request objects live only for one CommandsRequested event and are never marshaled */
    class CommandsRequest final : public rt::Object<CommandsRequest, as::ISettingsPaneCommandsRequest, rt::Cloaked<INoMarshal>>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.UI.ApplicationSettings.SettingsPaneCommandsRequest"; }
        static bool Agile() noexcept { return false; }

        bool
        Ready() const noexcept
        {
            return static_cast<bool>(m_Commands);
        }

        STDMETHODIMP
        get_ApplicationCommands(
            as::ICommandVector **Commands) override
        {
            if (!Commands)
                return E_POINTER;
            *Commands = nullptr;
            return m_Commands.CopyTo(Commands);
        }

    private:
        rt::ComPtr<as::ICommandVector> m_Commands = rt::Make<CommandVector>();
    };

    class CommandsRequestedArgs final
        : public rt::Object<CommandsRequestedArgs, as::ISettingsPaneCommandsRequestedEventArgs, rt::Cloaked<INoMarshal>>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.UI.ApplicationSettings.SettingsPaneCommandsRequestedEventArgs"; }
        static bool Agile() noexcept { return false; }

        explicit CommandsRequestedArgs(
            _In_ CommandsRequest *Request) noexcept : m_Request(Request)
        {
        }

        STDMETHODIMP
        get_Request(
            as::ISettingsPaneCommandsRequest **Request) override
        {
            if (!Request)
                return E_POINTER;
            return m_Request->QueryInterface(__uuidof(as::ISettingsPaneCommandsRequest), reinterpret_cast<void **>(Request));
        }

    private:
        rt::ComPtr<CommandsRequest> m_Request;
    };

    /* The settings pane of one window, kept as a window service of it */
    class SettingsPane final : public rt::Object<SettingsPane, as::ISettingsPane, rt::Cloaked<IImmersiveSettings>>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.UI.ApplicationSettings.SettingsPane"; }

        bool
        Ready() const noexcept
        {
            return static_cast<bool>(m_Commands);
        }

        STDMETHODIMP
        add_CommandsRequested(
            _In_ as::ICommandsRequestedHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            if (!Handler)
                return E_INVALIDARG;
            return m_CommandsRequested.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_CommandsRequested(
            _In_ EventRegistrationToken Token) override
        {
            return m_CommandsRequested.Remove(Token);
        }

        /* Asks the app for its commands and keeps a copy for the shell */
        STDMETHODIMP
        RequestCommands() override
        {
            rt::ComPtr<CommandsRequest> Request = rt::Make<CommandsRequest>();
            rt::ComPtr<as::ICommandVector> Requested;
            UINT32 Count = 0;

            if (!Request || !Request->Ready())
                return E_OUTOFMEMORY;
            rt::ComPtr<CommandsRequestedArgs> Args = rt::Make<CommandsRequestedArgs>(Request.Get());
            if (!Args)
                return E_OUTOFMEMORY;

            m_CommandsRequested.Invoke(static_cast<as::ISettingsPane *>(this),
                                       static_cast<as::ISettingsPaneCommandsRequestedEventArgs *>(Args.Get()));

            HRESULT Status = Request->get_ApplicationCommands(Requested.Put());
            if (SUCCEEDED(Status))
                Status = Requested->get_Size(&Count);
            if (FAILED(Status))
                return Status;
            if (Count == 0)
                return m_Commands->Clear();

            pu::IUICommand **Items = static_cast<pu::IUICommand **>(CoTaskMemAlloc(static_cast<SIZE_T>(Count) * sizeof(*Items)));
            if (!Items)
                return E_OUTOFMEMORY;
            ZeroMemory(Items, static_cast<SIZE_T>(Count) * sizeof(*Items));

            Status = Requested->GetMany(0, Count, Items, &Count);
            if (SUCCEEDED(Status))
            {
                Status = m_Commands->ReplaceAll(Count, Items);
                for (UINT32 Index = 0; Index < Count; Index++)
                {
                    if (Items[Index])
                        Items[Index]->Release();
                }
            }
            CoTaskMemFree(Items);
            return Status;
        }

        /*
         * The labels of the cached commands for the flyout. The accounts command is only flagged. A
         * command that cannot be read ends the list early without failing the call.
         */
        STDMETHODIMP
        QueryCachedSettingsCommands(
            TW_SETTINGS_COMMAND **Commands,
            ULONG *Count,
            BOOL *HasAccounts) override
        {
            UINT32 Total = 0;
            UINT32 Kept = 0;

            *Commands = nullptr;
            *Count = 0;
            *HasAccounts = FALSE;

            HRESULT Status = m_Commands->get_Size(&Total);
            if (FAILED(Status) || Total == 0)
                return Status;

            TW_SETTINGS_COMMAND *List = static_cast<TW_SETTINGS_COMMAND *>(CoTaskMemAlloc(static_cast<SIZE_T>(Total) * sizeof(*List)));
            if (!List)
                return E_OUTOFMEMORY;

            for (UINT32 Index = 0; Index < Total; Index++)
            {
                rt::ComPtr<pu::IUICommand> Command;
                rt::ComPtr<IInspectable> Id;

                HRESULT Step = m_Commands->GetAt(Index, Command.Put());
                if (SUCCEEDED(Step))
                    Step = Command->get_Id(Id.Put());
                if (SUCCEEDED(Step) && IsAccountsCommand(Id.Get()))
                {
                    *HasAccounts = TRUE;
                    continue;
                }
                if (SUCCEEDED(Step))
                    Step = CopyLabel(Command.Get(), &List[Kept].Label);
                if (FAILED(Step))
                {
                    if (Kept == 0)
                    {
                        CoTaskMemFree(List);
                        List = nullptr;
                    }
                    else
                    {
                        TW_SETTINGS_COMMAND *Shrunk = static_cast<TW_SETTINGS_COMMAND *>(CoTaskMemRealloc(List, static_cast<SIZE_T>(Kept) * sizeof(*List)));
                        if (!Shrunk)
                        {
                            for (UINT32 Done = 0; Done < Kept; Done++)
                                CoTaskMemFree(List[Done].Label);
                            CoTaskMemFree(List);
                            return E_OUTOFMEMORY;
                        }
                        List = Shrunk;
                    }
                    break;
                }
                List[Kept].Index = Index;
                Kept++;
            }

            *Count = Kept;
            *Commands = List;
            return S_OK;
        }

        /* Runs the Invoked handler of a cached command */
        STDMETHODIMP
        DispatchCommand(
            UINT32 Index) override
        {
            rt::ComPtr<pu::IUICommand> Command;
            rt::ComPtr<pu::IUICommandInvokedHandler> Handler;

            HRESULT Status = m_Commands->GetAt(Index, Command.Put());
            if (SUCCEEDED(Status))
                Status = Command->get_Invoked(Handler.Put());
            if (SUCCEEDED(Status))
                Status = Handler->Invoke(Command.Get());
            return Status;
        }

    private:
        static bool
        IsAccountsCommand(
            _In_opt_ IInspectable *Id) noexcept
        {
            rt::ComPtr<wf::IPropertyValue> Value;
            wf::PropertyType Type = wf::PropertyType_Empty;
            GUID Guid = {};

            if (!Id || FAILED(Id->QueryInterface(__uuidof(wf::IPropertyValue), Value.PutVoid())))
                return false;
            if (FAILED(Value->get_Type(&Type)) || Type != wf::PropertyType_Guid)
                return false;
            return SUCCEEDED(Value->GetGuid(&Guid)) && IsEqualGUID(Guid, AccountsCommandId);
        }

        static HRESULT
        CopyLabel(
            _In_ pu::IUICommand *Command,
            _Outptr_ PWSTR *Label) noexcept
        {
            HSTRING Text = nullptr;

            *Label = nullptr;
            HRESULT Status = Command->get_Label(&Text);
            if (FAILED(Status))
                return Status;

            UINT32 Length = 0;
            PCWSTR Raw = WindowsGetStringRawBuffer(Text, &Length);
            PWSTR Copy = static_cast<PWSTR>(CoTaskMemAlloc((static_cast<SIZE_T>(Length) + 1) * sizeof(*Copy)));
            if (Copy)
            {
                CopyMemory(Copy, Raw, static_cast<SIZE_T>(Length) * sizeof(*Copy));
                Copy[Length] = UNICODE_NULL;
                *Label = Copy;
            }
            WindowsDeleteString(Text);
            return Copy ? S_OK : E_OUTOFMEMORY;
        }

        rt::EventSource<as::ICommandsRequestedHandler> m_CommandsRequested{ rt::EventWrap::Direct };
        rt::ComPtr<as::ICommandVector> m_Commands = rt::Make<CommandVector>();
    };

    /* The pane registered on the window, or a new one registered there now */
    HRESULT
    PaneForWindow(
        _In_opt_ HWND Window,
        _Outptr_ as::ISettingsPane **Pane) noexcept
    {
        *Pane = nullptr;
        if (!Window)
        {
            const HRESULT Status = TwCurrentCoreWindow(&Window);
            if (FAILED(Status))
                return Status;
        }

        HRESULT Status = TwQueryWindowService(Window, TwSettingsService, __uuidof(as::ISettingsPane), reinterpret_cast<void **>(Pane));
        if (SUCCEEDED(Status))
            return Status;

        rt::ComPtr<SettingsPane> Created = rt::Make<SettingsPane>();
        if (!Created || !Created->Ready())
            return E_OUTOFMEMORY;
        Status = TwRegisterWindowService(Window, TwSettingsService, static_cast<as::ISettingsPane *>(Created.Get()));
        if (FAILED(Status))
            return Status;
        *Pane = Created.Detach();
        return S_OK;
    }

    /* Whether the user interface language reads right to left, worked out once */
    bool
    IsRightToLeftUI() noexcept
    {
        static std::atomic<LONG> Cached{ -1 };
        LONG Value = Cached.load();

        if (Value == -1)
        {
            DWORD Layout = 0;
            const LANGID Language = GetUserDefaultUILanguage();

            Value = 0;
            if (Language && GetLocaleInfoW(Language, LOCALE_IREADINGLAYOUT | LOCALE_RETURN_NUMBER, reinterpret_cast<LPWSTR>(&Layout),
                                           sizeof(Layout) / sizeof(WCHAR)) > 0)
            {
                Value = (Layout == 1);
            }
            Cached.store(Value);
        }
        return Value == 1;
    }

    class SettingsPaneFactory final
        : public rt::ActivationFactory<SettingsPaneFactory, as::ISettingsPaneStatics, rt::Cloaked<IInitializeWithWindow>>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.UI.ApplicationSettings.SettingsPane"; }

        STDMETHODIMP
        GetForCurrentView(
            _Outptr_ as::ISettingsPane **Current) override
        {
            if (!Current)
                return E_POINTER;
            return PaneForWindow(nullptr, Current);
        }

        /* The shell shows the flyout; it may refuse a caller that is not in front */
        STDMETHODIMP
        Show() override
        {
            rt::ComPtr<IShellBroker> Broker;
            rt::ComPtr<ISettingsFlyoutHost> Host;
            INT32 Allowed = 0;

            HRESULT Status = TwShellBroker(Broker.Put());
            if (SUCCEEDED(Status))
                Status = Broker->GetSettingsFlyoutHost(Host.Put());
            if (SUCCEEDED(Status))
                Status = Host->IsAllowed(&Allowed);
            if (FAILED(Status))
                return Status;

            if (!Allowed)
                return TwOriginateError(E_ACCESSDENIED, TwMsgNotForeground);
            CoAllowSetForegroundWindow(Host.Get(), nullptr);
            return Host->Show(0);
        }

        STDMETHODIMP
        get_Edge(
            _Out_ as::SettingsEdgeLocation *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = IsRightToLeftUI() ? as::EdgeLeft : as::EdgeRight;
            return S_OK;
        }

        /* Makes sure the given window has its pane */
        STDMETHODIMP
        Initialize(
            _In_ HWND Window) override
        {
            rt::ComPtr<as::ISettingsPane> Pane;
            return PaneForWindow(Window, Pane.Put());
        }
    };
}

HRESULT
TwCreateSettingsPaneFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<SettingsPaneFactory>(Factory);
}
