/*
 * PROJECT:     ReactOS Windows.UI.Xaml.Phone
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ListPickerFlyout, its presenter, ItemsPickedEventArgs and the combo box selection operation
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "phone.hpp"

namespace phone
{
    namespace
    {
        constexpr PCWSTR FlyoutClassName = L"Windows.UI.Xaml.Controls.ListPickerFlyout";
        constexpr PCWSTR PresenterClassName = L"Windows.UI.Xaml.Controls.ListPickerFlyoutPresenter";
        constexpr PCWSTR ItemsPickedClassName = L"Windows.UI.Xaml.Controls.ItemsPickedEventArgs";

        using ItemsOperation = wf::IAsyncOperation<wfc::IVectorView<IInspectable *> *>;
        using IndexOperation = wf::IAsyncOperation<INT32>;
        using IndexOperationObject = rt::AsyncOperation<IndexOperation>;
        using ItemsPickedHandler = wf::ITypedEventHandler<wuxc::ListPickerFlyout *, wuxc::ItemsPickedEventArgs *>;
        using ObjectList = wfc::IVector<IInspectable *>;

        std::mutex PropertyLock;
        rt::ComPtr<wux::IDependencyProperty> ItemsSourceProperty;
        rt::ComPtr<wux::IDependencyProperty> ItemTemplateProperty;
        rt::ComPtr<wux::IDependencyProperty> DisplayMemberPathProperty;
        rt::ComPtr<wux::IDependencyProperty> SelectionModeProperty;
        rt::ComPtr<wux::IDependencyProperty> SelectedIndexProperty;
        rt::ComPtr<wux::IDependencyProperty> SelectedItemProperty;
        rt::ComPtr<wux::IDependencyProperty> SelectedValueProperty;
        rt::ComPtr<wux::IDependencyProperty> SelectedValuePathProperty;
        rt::ComPtr<wux::IDependencyProperty> SelectedItemsProperty;
        rt::ComPtr<wux::IDependencyProperty> ItemsHostProperty;

        HRESULT
        EnsurePresenterProperties()
        {
            std::scoped_lock Lock(PropertyLock);
            if (ItemsHostProperty)
                return S_OK;
            return RegisterProperty(L"ItemsHost", L"Windows.UI.Xaml.Controls.ListViewBase", PresenterClassName, false, nullptr, nullptr, ItemsHostProperty);
        }

        HRESULT
        OnFlyoutPropertyChanged(
            _In_ wux::IDependencyObject *Object,
            _In_ wux::IDependencyPropertyChangedEventArgs *Args);

        HRESULT
        EnsureListProperties()
        {
            std::scoped_lock Lock(PropertyLock);
            if (SelectedItemsProperty)
                return S_OK;

            HRESULT Status = EnsurePickerFlyoutBaseProperties();
            if (FAILED(Status))
                return Status;

            auto Changed = MakeCallback<wux::IPropertyChangedCallback>([](wux::IDependencyObject *Object, wux::IDependencyPropertyChangedEventArgs *Args) -> HRESULT {
                return OnFlyoutPropertyChanged(Object, Args);
            });
            rt::ComPtr<IInspectable> SingleMode;
            if (!Changed)
                return E_OUTOFMEMORY;
            Status = BoxSelectionMode(wuxc::ListPickerFlyoutSelectionMode_Single, SingleMode.Put());
            if (FAILED(Status))
                return Status;

            struct Registration
            {
                PCWSTR Name;
                PCWSTR Type;
                IInspectable *Default;
                rt::ComPtr<wux::IDependencyProperty> *Property;
            };
            const Registration Properties[] = {
                { L"ItemsSource", L"Windows.Foundation.Object", nullptr, &ItemsSourceProperty },
                { L"ItemTemplate", L"Windows.UI.Xaml.DataTemplate", nullptr, &ItemTemplateProperty },
                { L"DisplayMemberPath", L"Windows.Foundation.String", nullptr, &DisplayMemberPathProperty },
                { L"SelectionMode", L"Windows.UI.Xaml.Controls.ListPickerFlyoutSelectionMode", SingleMode.Get(), &SelectionModeProperty },
                { L"SelectedIndex", L"Windows.Foundation.Int32", nullptr, &SelectedIndexProperty },
                { L"SelectedItem", L"Windows.Foundation.Object", nullptr, &SelectedItemProperty },
                { L"SelectedValue", L"Windows.Foundation.Object", nullptr, &SelectedValueProperty },
                { L"SelectedValuePath", L"Windows.Foundation.String", nullptr, &SelectedValuePathProperty },
                { L"SelectedItems", L"Windows.UI.Xaml.Controls.ItemCollection", nullptr, &SelectedItemsProperty },
            };

            rt::ComPtr<wux::IDependencyProperty> Registered[ARRAYSIZE(Properties)];
            for (size_t Index = 0; Index < ARRAYSIZE(Properties); Index++)
            {
                Status = RegisterProperty(Properties[Index].Name, Properties[Index].Type, FlyoutClassName, false, Properties[Index].Default, Changed.Get(), Registered[Index]);
                if (FAILED(Status))
                    return Status;
            }

            /* SelectedItems goes last, it marks the set as complete */
            for (size_t Index = 0; Index < ARRAYSIZE(Properties); Index++)
                *Properties[Index].Property = Registered[Index];
            return S_OK;
        }

        HRESULT
        GetStringProperty(
            _In_ IInspectable *Object,
            _In_ wux::IDependencyProperty *Property,
            _Out_ HSTRING *Value)
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;

            rt::ComPtr<IInspectable> Boxed;
            const HRESULT Status = GetPropertyValue(Object, Property, Boxed.Put());
            return FAILED(Status) ? Status : UnboxString(Boxed.Get(), Value);
        }

        HRESULT
        SetStringProperty(
            _In_ IInspectable *Object,
            _In_ wux::IDependencyProperty *Property,
            _In_opt_ HSTRING Value)
        {
            rt::ComPtr<IInspectable> Boxed;
            const HRESULT Status = BoxString(Value, Boxed.Put());
            return FAILED(Status) ? Status : SetPropertyValue(Object, Property, Boxed.Get());
        }

        HRESULT
        GetObjectProperty(
            _In_ IInspectable *Object,
            _In_ wux::IDependencyProperty *Property,
            _COM_Outptr_result_maybenull_ IInspectable **Value)
        {
            if (!Value)
                return E_POINTER;
            return GetPropertyValue(Object, Property, Value);
        }

        /* Copies every item of Source to the end of Target */
        HRESULT
        AppendAll(
            _In_ wfc::IIterable<IInspectable *> *Source,
            _In_ ObjectList *Target)
        {
            rt::ComPtr<wfc::IIterator<IInspectable *>> Cursor;
            boolean HasItem = FALSE;
            HRESULT Status = Source->First(Cursor.Put());
            if (SUCCEEDED(Status))
                Status = Cursor->get_HasCurrent(&HasItem);

            while (SUCCEEDED(Status) && HasItem)
            {
                rt::ComPtr<IInspectable> Item;
                Status = Cursor->get_Current(Item.Put());
                if (SUCCEEDED(Status))
                    Status = Target->Append(Item.Get());
                if (SUCCEEDED(Status))
                    Status = Cursor->MoveNext(&HasItem);
            }
            return Status;
        }

        HRESULT
        AppendAll(
            _In_ ObjectList *Source,
            _In_ ObjectList *Target)
        {
            rt::ComPtr<wfc::IIterable<IInspectable *>> Items;
            const HRESULT Status = rt::ComPtr<ObjectList>(Source).As(Items);
            return FAILED(Status) ? Status : AppendAll(Items.Get(), Target);
        }

        HRESULT
        CreateObjectList(
            _Out_ rt::ComPtr<ObjectList> &List)
        {
            auto Created = rt::Make<ObjectVector>();
            if (!Created)
                return E_OUTOFMEMORY;
            List = static_cast<ObjectList *>(Created.Get());
            return S_OK;
        }

        /*
         * Splits two selections into the items only Before has and the items only After has. Each
         * item of Before cancels at most one equal item of After.
         */
        HRESULT
        CompareSelections(
            _In_ ObjectList *Before,
            _In_ ObjectList *After,
            _Out_ rt::ComPtr<ObjectList> &Removed,
            _Out_ rt::ComPtr<ObjectList> &Added)
        {
            rt::ComPtr<ObjectList> Gone;
            rt::ComPtr<ObjectList> New;
            HRESULT Status = CreateObjectList(Gone);
            if (SUCCEEDED(Status))
                Status = CreateObjectList(New);
            if (SUCCEEDED(Status))
                Status = AppendAll(After, New.Get());
            if (FAILED(Status))
                return Status;

            UINT32 Count = 0;
            Status = Before->get_Size(&Count);
            for (UINT32 Index = 0; SUCCEEDED(Status) && Index < Count; Index++)
            {
                rt::ComPtr<IInspectable> Item;
                Status = Before->GetAt(Index, Item.Put());
                if (FAILED(Status))
                    break;

                UINT32 Remaining = 0;
                bool Matched = false;
                Status = New->get_Size(&Remaining);
                for (UINT32 Probe = 0; SUCCEEDED(Status) && Probe < Remaining; Probe++)
                {
                    rt::ComPtr<IInspectable> Candidate;
                    Status = New->GetAt(Probe, Candidate.Put());
                    if (SUCCEEDED(Status) && Candidate.Get() == Item.Get())
                    {
                        Status = New->RemoveAt(Probe);
                        Matched = true;
                        break;
                    }
                }
                if (SUCCEEDED(Status) && !Matched)
                    Status = Gone->Append(Item.Get());
            }
            if (FAILED(Status))
                return Status;

            Removed = std::move(Gone);
            Added = std::move(New);
            return S_OK;
        }

        class ItemsPickedEventArgs final : public Plain<ItemsPickedEventArgs, wuxc::IItemsPickedEventArgs>
        {
        public:
            static const wchar_t *ClassName() { return ItemsPickedClassName; }

            HRESULT
            Initialize()
            {
                HRESULT Status = CreateObjectList(m_AddedItems);
                if (SUCCEEDED(Status))
                    Status = CreateObjectList(m_RemovedItems);
                return Status;
            }

            void
            SetItems(
                _In_ ObjectList *Added,
                _In_ ObjectList *Removed)
            {
                m_AddedItems = Added;
                m_RemovedItems = Removed;
            }

            STDMETHODIMP
            get_AddedItems(
                _COM_Outptr_result_maybenull_ ObjectList **Value) override
            {
                if (!Value)
                    return E_POINTER;
                return m_AddedItems.CopyTo(Value);
            }

            STDMETHODIMP
            get_RemovedItems(
                _COM_Outptr_result_maybenull_ ObjectList **Value) override
            {
                if (!Value)
                    return E_POINTER;
                return m_RemovedItems.CopyTo(Value);
            }

        private:
            rt::ComPtr<ObjectList> m_AddedItems;
            rt::ComPtr<ObjectList> m_RemovedItems;
        };

        HRESULT
        CreateItemsPickedEventArgs(
            _Out_ rt::ComPtr<ItemsPickedEventArgs> &Args)
        {
            Args = rt::Make<ItemsPickedEventArgs>();
            if (!Args)
                return E_OUTOFMEMORY;
            const HRESULT Status = Args->Initialize();
            if (FAILED(Status))
                Args.Reset();
            return Status;
        }

        /* Title over a list view the presenter loads from the platform resources */
        class ListPickerFlyoutPresenter final
            : public Composable<ListPickerFlyoutPresenter,
                                wuxc::IListPickerFlyoutPresenter,
                                FrameworkElementOverrides<ListPickerFlyoutPresenter>,
                                UIElementOverrides<ListPickerFlyoutPresenter>>
        {
        public:
            static const wchar_t *ClassName() { return PresenterClassName; }

            STDMETHODIMP
            OnCreateAutomationPeer(
                _COM_Outptr_result_maybenull_ wuxap::IAutomationPeer **Result) override
            {
                return CreatePresenterAutomationPeer(PresenterPeerKind::ListPicker, Outer(), Result);
            }

            HRESULT
            Initialize()
            {
                HRESULT Status = EnsurePresenterProperties();
                if (FAILED(Status))
                    return Status;

                Status = ComposeBase<wuxc::IControlFactory, wuxc::IControl>(L"Windows.UI.Xaml.Controls.Control");
                if (FAILED(Status))
                    return Status;

                auto Protected = Base<wuxc::IControlProtected>();
                if (!Protected)
                    return E_NOINTERFACE;
                Status = SetDefaultStyleKey(Protected.Get(), PresenterClassName);
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<IInspectable> Resource;
                rt::ComPtr<wux::IDataTemplate> Template;
                rt::ComPtr<wux::IDependencyObject> Content;
                Status = LookupApplicationResource(L"ListPickerFlyoutPresenterContentTemplate", Resource.Put());
                if (SUCCEEDED(Status))
                    Status = Resource.As(Template);
                if (SUCCEEDED(Status))
                    Status = Template->LoadContent(Content.Put());
                if (SUCCEEDED(Status))
                    Status = Content.As(m_ItemsHost);
                if (SUCCEEDED(Status))
                    Status = SetPropertyValue(Outer(), ItemsHostProperty.Get(), m_ItemsHost.Get());
                return Status;
            }

            /* Keeps the background padded out of any area the flyout reports as covered */
            HRESULT
            SetOwnerFlyout(
                _In_ IInspectable *Flyout)
            {
                rt::ComPtr<IInspectable> Self(Identity());
                return WatchOccludedContentArea(Flyout, [Self, this]() -> rt::ComPtr<wuxc::IBorder> {
                    return m_Background;
                });
            }

            STDMETHODIMP
            OnApplyTemplate() override
            {
                m_Background.Reset();
                m_TitlePresenter.Reset();
                if (m_ItemsHostPanel)
                {
                    rt::ComPtr<wfc::IVector<wux::UIElement *>> Children;
                    HRESULT Status = m_ItemsHostPanel->get_Children(Children.Put());
                    if (SUCCEEDED(Status))
                        Status = Children->Clear();
                    if (FAILED(Status))
                        return Status;
                    m_ItemsHostPanel.Reset();
                }

                HRESULT Status = FrameworkElementOverrides<ListPickerFlyoutPresenter>::OnApplyTemplate();
                if (FAILED(Status))
                    return Status;

                auto Protected = Base<wuxc::IControlProtected>();
                if (!Protected)
                    return E_NOINTERFACE;

                Status = GetTemplatePart(Protected.Get(), L"Background", m_Background);
                if (SUCCEEDED(Status))
                    Status = GetTemplatePart(Protected.Get(), L"TitlePresenter", m_TitlePresenter);
                if (SUCCEEDED(Status) && m_TitlePresenter)
                    Status = ShowTitle();
                if (SUCCEEDED(Status))
                    Status = GetTemplatePart(Protected.Get(), L"ItemsHostPanel", m_ItemsHostPanel);
                if (FAILED(Status) || !m_ItemsHostPanel || !m_ItemsHost)
                    return Status;

                rt::ComPtr<wux::IUIElement> HostElement;
                rt::ComPtr<wfc::IVector<wux::UIElement *>> Children;
                Status = m_ItemsHost.As(HostElement);
                if (SUCCEEDED(Status))
                    Status = m_ItemsHostPanel->get_Children(Children.Put());
                if (SUCCEEDED(Status))
                    Status = Children->Append(HostElement.Get());
                return Status;
            }

            const rt::ComPtr<wuxc::IListViewBase> &ItemsHost() const noexcept { return m_ItemsHost; }

            HRESULT
            SetTitle(
                _In_opt_ HSTRING Title)
            {
                HRESULT Status = m_Title.Duplicate(Title);
                if (SUCCEEDED(Status) && m_TitlePresenter)
                    Status = ShowTitle();
                return Status;
            }

        private:
            HRESULT
            ShowTitle()
            {
                rt::ComPtr<wux::IUIElement> TitleElement;
                HRESULT Status = m_TitlePresenter.As(TitleElement);
                if (SUCCEEDED(Status))
                    Status = TitleElement->put_Visibility(m_Title.Empty() ? wux::Visibility_Collapsed : wux::Visibility_Visible);
                if (SUCCEEDED(Status))
                    Status = m_TitlePresenter->put_Text(m_Title.Get());
                return Status;
            }

            rt::ComPtr<wuxc::IListViewBase> m_ItemsHost;
            rt::ComPtr<wuxc::IBorder> m_Background;
            rt::ComPtr<wuxc::ITextBlock> m_TitlePresenter;
            rt::ComPtr<wuxc::IPanel> m_ItemsHostPanel;
            rt::String m_Title;
        };

        wfc::IVectorView<IInspectable *> *
        NoItems()
        {
            return nullptr;
        }

        class ListPickerFlyout final
            : public Composable<ListPickerFlyout,
                                wuxc::IListPickerFlyout,
                                wuxcp::IPickerFlyoutBase,
                                wuxcp::IPickerFlyoutBaseOverrides,
                                wuxcp::IFlyoutBaseOverrides>
        {
        public:
            static const wchar_t *ClassName() { return FlyoutClassName; }

            ListPickerFlyout() noexcept : m_ItemsPicked(rt::EventWrap::Direct)
            {
            }

            ~ListPickerFlyout()
            {
                m_Operation.Detach();
                if (m_HostSelector)
                    m_HostSelector->remove_SelectionChanged(m_SelectionToken);
                if (m_ItemsHost)
                {
                    m_ItemsHost->remove_ItemClick(m_ClickToken);
                    if (m_WatchingContainers)
                    {
                        if (auto Host2 = m_ItemsHost.TryAs<wuxc::IListViewBase2>())
                            Host2->remove_ContainerContentChanging(m_ContainerToken);
                    }
                }
            }

            HRESULT
            Initialize()
            {
                HRESULT Status = EnsureListProperties();
                if (FAILED(Status))
                    return Status;

                Status = ComposeBase<wuxcp::IFlyoutBaseFactory, wuxcp::IFlyoutBase>(L"Windows.UI.Xaml.Controls.Primitives.FlyoutBase");
                if (FAILED(Status))
                    return Status;

                auto Flyout = Base<wuxcp::IFlyoutBase>();
                if (!Flyout)
                    return E_NOINTERFACE;
                Status = InitializePickerFlyoutBase(Flyout.Get());
                if (FAILED(Status))
                    return Status;

                auto Closed = MakeCallback<wf::IEventHandler<IInspectable *>>([this](IInspectable *, IInspectable *) -> HRESULT {
                    return OnClosed();
                });
                auto Opening = MakeCallback<wf::IEventHandler<IInspectable *>>([this](IInspectable *, IInspectable *) -> HRESULT {
                    return OnOpening();
                });
                if (!Closed || !Opening)
                    return E_OUTOFMEMORY;

                EventRegistrationToken Token;
                Status = Flyout->add_Closed(Closed.Get(), &Token);
                if (SUCCEEDED(Status))
                    Status = Flyout->add_Opening(Opening.Get(), &Token);
                if (SUCCEEDED(Status))
                    Status = CreateObjectList(m_SavedSelection);
                if (SUCCEEDED(Status))
                    Status = ListPickerFlyoutPresenter::Create(nullptr, nullptr, m_PresenterReference.Put());
                if (FAILED(Status))
                    return Status;

                m_Presenter = static_cast<ListPickerFlyoutPresenter *>(m_PresenterReference.Get());
                if (m_Presenter->ItemsHost())
                {
                    Status = AttachItemsHost(m_Presenter->ItemsHost().Get());
                    if (FAILED(Status))
                        return Status;
                }

                rt::String Title;
                rt::ComPtr<IInspectable> BoxedTitle;
                Status = LoadPhoneString(IDS_PHONE_CHOOSE_ITEM, Title.Put());
                if (SUCCEEDED(Status))
                    Status = BoxString(Title.Get(), BoxedTitle.Put());
                if (SUCCEEDED(Status))
                    Status = SetPropertyValue(Outer(), PickerTitleProperty.Get(), BoxedTitle.Get());
                if (SUCCEEDED(Status))
                    Status = put_SelectedIndex(-1);
                if (SUCCEEDED(Status))
                    Status = m_Operation.Initialize(Flyout.Get(), NoItems);
                return Status;
            }

            STDMETHODIMP
            get_ItemsSource(
                _COM_Outptr_result_maybenull_ IInspectable **Value) override
            {
                return GetObjectProperty(Outer(), ItemsSourceProperty.Get(), Value);
            }

            STDMETHODIMP
            put_ItemsSource(
                _In_opt_ IInspectable *Value) override
            {
                return SetPropertyValue(Outer(), ItemsSourceProperty.Get(), Value);
            }

            STDMETHODIMP
            get_ItemTemplate(
                _COM_Outptr_result_maybenull_ wux::IDataTemplate **Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = nullptr;

                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = GetPropertyValue(Outer(), ItemTemplateProperty.Get(), Boxed.Put());
                if (FAILED(Status) || !Boxed)
                    return Status;
                return Boxed->QueryInterface(__uuidof(wux::IDataTemplate), reinterpret_cast<void **>(Value));
            }

            STDMETHODIMP
            put_ItemTemplate(
                _In_opt_ wux::IDataTemplate *Value) override
            {
                return SetPropertyValue(Outer(), ItemTemplateProperty.Get(), Value);
            }

            STDMETHODIMP
            get_DisplayMemberPath(
                _Out_ HSTRING *Value) override
            {
                return GetStringProperty(Outer(), DisplayMemberPathProperty.Get(), Value);
            }

            STDMETHODIMP
            put_DisplayMemberPath(
                _In_opt_ HSTRING Value) override
            {
                return SetStringProperty(Outer(), DisplayMemberPathProperty.Get(), Value);
            }

            STDMETHODIMP
            get_SelectionMode(
                _Out_ wuxc::ListPickerFlyoutSelectionMode *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = wuxc::ListPickerFlyoutSelectionMode_Single;

                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = GetPropertyValue(Outer(), SelectionModeProperty.Get(), Boxed.Put());
                return FAILED(Status) ? Status : UnboxSelectionMode(Boxed.Get(), Value);
            }

            STDMETHODIMP
            put_SelectionMode(
                _In_ wuxc::ListPickerFlyoutSelectionMode Value) override
            {
                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = BoxSelectionMode(Value, Boxed.Put());
                return FAILED(Status) ? Status : SetPropertyValue(Outer(), SelectionModeProperty.Get(), Boxed.Get());
            }

            STDMETHODIMP
            get_SelectedIndex(
                _Out_ INT32 *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = 0;

                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = GetPropertyValue(Outer(), SelectedIndexProperty.Get(), Boxed.Put());
                return FAILED(Status) ? Status : UnboxInt32(Boxed.Get(), Value);
            }

            STDMETHODIMP
            put_SelectedIndex(
                _In_ INT32 Value) override
            {
                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = BoxInt32(Value, Boxed.Put());
                return FAILED(Status) ? Status : SetPropertyValue(Outer(), SelectedIndexProperty.Get(), Boxed.Get());
            }

            STDMETHODIMP
            get_SelectedItem(
                _COM_Outptr_result_maybenull_ IInspectable **Value) override
            {
                return GetObjectProperty(Outer(), SelectedItemProperty.Get(), Value);
            }

            STDMETHODIMP
            put_SelectedItem(
                _In_opt_ IInspectable *Value) override
            {
                return SetPropertyValue(Outer(), SelectedItemProperty.Get(), Value);
            }

            STDMETHODIMP
            get_SelectedValue(
                _COM_Outptr_result_maybenull_ IInspectable **Value) override
            {
                return GetObjectProperty(Outer(), SelectedValueProperty.Get(), Value);
            }

            STDMETHODIMP
            put_SelectedValue(
                _In_opt_ IInspectable *Value) override
            {
                return SetPropertyValue(Outer(), SelectedValueProperty.Get(), Value);
            }

            STDMETHODIMP
            get_SelectedValuePath(
                _Out_ HSTRING *Value) override
            {
                return GetStringProperty(Outer(), SelectedValuePathProperty.Get(), Value);
            }

            STDMETHODIMP
            put_SelectedValuePath(
                _In_opt_ HSTRING Value) override
            {
                return SetStringProperty(Outer(), SelectedValuePathProperty.Get(), Value);
            }

            STDMETHODIMP
            get_SelectedItems(
                _COM_Outptr_result_maybenull_ ObjectList **Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = nullptr;

                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = GetPropertyValue(Outer(), SelectedItemsProperty.Get(), Boxed.Put());
                if (FAILED(Status) || !Boxed)
                    return Status;
                return Boxed->QueryInterface(__uuidof(ObjectList), reinterpret_cast<void **>(Value));
            }

            STDMETHODIMP
            add_ItemsPicked(
                _In_ ItemsPickedHandler *Handler,
                _Out_ EventRegistrationToken *Token) override
            {
                return m_ItemsPicked.Add(Handler, Token);
            }

            STDMETHODIMP
            remove_ItemsPicked(
                _In_ EventRegistrationToken Token) override
            {
                return m_ItemsPicked.Remove(Token);
            }

            STDMETHODIMP
            ShowAtAsync(
                _In_opt_ wux::IFrameworkElement *Target,
                _COM_Outptr_ ItemsOperation **Operation) override
            {
                if (!Operation)
                    return E_POINTER;
                *Operation = nullptr;
                if (!Target)
                {
                    RoOriginateError(E_INVALIDARG, rt::StringReference(L"target").Get());
                    return E_INVALIDARG;
                }
                return m_Operation.Start(Target, Operation);
            }

            /* Completes ShowAtAsync with the selection, reports what changed since opening and closes */
            STDMETHODIMP
            OnConfirmed() override
            {
                m_Confirmed = true;

                rt::ComPtr<ObjectList> Selected;
                HRESULT Status = get_SelectedItems(Selected.Put());
                if (FAILED(Status))
                    return Status;
                if (!Selected)
                    return E_POINTER;

                rt::ComPtr<wfc::IVectorView<IInspectable *>> Snapshot;
                Status = Selected->GetView(Snapshot.Put());
                if (FAILED(Status))
                    return Status;
                m_Operation.Complete(Snapshot.Get());

                rt::ComPtr<ItemsPickedEventArgs> Args;
                rt::ComPtr<ObjectList> Removed;
                rt::ComPtr<ObjectList> Added;
                Status = CreateItemsPickedEventArgs(Args);
                if (SUCCEEDED(Status))
                    Status = CompareSelections(m_SavedSelection.Get(), Selected.Get(), Removed, Added);
                if (FAILED(Status))
                    return Status;

                Args->SetItems(Added.Get(), Removed.Get());
                m_ItemsPicked.Invoke(static_cast<wuxc::IListPickerFlyout *>(this), static_cast<wuxc::IItemsPickedEventArgs *>(Args.Get()));

                auto Flyout = Base<wuxcp::IFlyoutBase>();
                return Flyout ? Flyout->Hide() : E_NOINTERFACE;
            }

            /* Picking several items needs an explicit confirmation */
            STDMETHODIMP
            ShouldShowConfirmationButtons(
                _Out_ boolean *Result) override
            {
                if (!Result)
                    return E_POINTER;
                *Result = FALSE;

                wuxc::ListPickerFlyoutSelectionMode Mode = wuxc::ListPickerFlyoutSelectionMode_Single;
                const HRESULT Status = get_SelectionMode(&Mode);
                if (SUCCEEDED(Status))
                    *Result = Mode == wuxc::ListPickerFlyoutSelectionMode_Multiple;
                return Status;
            }

            STDMETHODIMP
            CreatePresenter(
                _COM_Outptr_ wuxc::IControl **Result) override
            {
                if (!Result)
                    return E_POINTER;
                *Result = nullptr;
                if (!m_Presenter)
                    return E_POINTER;
                const HRESULT Status = m_Presenter->SetOwnerFlyout(Outer());
                if (FAILED(Status))
                    return Status;
                return m_PresenterReference->QueryInterface(__uuidof(wuxc::IControl), reinterpret_cast<void **>(Result));
            }

            /* The control whose items are shown; their containers take over its items' state */
            HRESULT
            SetItemsOwner(
                _In_ wuxc::IItemsControl *Owner)
            {
                m_ItemsOwner = Owner;
                if (!m_ItemsHost || m_WatchingContainers)
                    return S_OK;

                rt::ComPtr<wuxc::IListViewBase2> Host2;
                HRESULT Status = m_ItemsHost.As(Host2);
                if (FAILED(Status))
                    return Status;

                auto Changing = MakeCallback<wuxc::ContainerContentChangingHandler>(
                    [this](wuxc::IListViewBase *Sender, wuxc::IContainerContentChangingEventArgs *Args) -> HRESULT {
                        return OnContainerContentChanging(Sender, Args);
                    });
                if (!Changing)
                    return E_OUTOFMEMORY;

                Status = Host2->add_ContainerContentChanging(Changing.Get(), &m_ContainerToken);
                if (SUCCEEDED(Status))
                    m_WatchingContainers = true;
                return Status;
            }

            /* Mirrors a property of the flyout onto the list view, unless the list view itself set it */
            HRESULT
            OnPropertyChanged(
                _In_ wux::IDependencyPropertyChangedEventArgs *Args)
            {
                if (!m_ItemsHost || m_Syncing)
                    return S_OK;

                rt::ComPtr<wux::IDependencyProperty> Property;
                rt::ComPtr<IInspectable> NewValue;
                HRESULT Status = Args->get_Property(Property.Put());
                if (SUCCEEDED(Status))
                    Status = Args->get_NewValue(NewValue.Put());
                if (FAILED(Status))
                    return Status;

                wux::IDependencyProperty *Changed = Property.Get();
                if (Changed == ItemsSourceProperty.Get())
                    return m_HostItems->put_ItemsSource(NewValue.Get());

                if (Changed == SelectionModeProperty.Get())
                {
                    wuxc::ListPickerFlyoutSelectionMode Mode = wuxc::ListPickerFlyoutSelectionMode_Single;
                    Status = UnboxSelectionMode(NewValue.Get(), &Mode);
                    if (FAILED(Status))
                        return Status;

                    const bool Multiple = Mode == wuxc::ListPickerFlyoutSelectionMode_Multiple;
                    Status = m_ItemsHost->put_IsItemClickEnabled(Multiple ? FALSE : TRUE);
                    if (SUCCEEDED(Status))
                        Status = m_ItemsHost->put_SelectionMode(Multiple ? wuxc::ListViewSelectionMode_Multiple : wuxc::ListViewSelectionMode_None);
                    return Status;
                }

                if (Changed == DisplayMemberPathProperty.Get())
                {
                    rt::String Path;
                    Status = UnboxString(NewValue.Get(), Path.Put());
                    return FAILED(Status) ? Status : m_HostItems->put_DisplayMemberPath(Path.Get());
                }

                if (Changed == ItemTemplateProperty.Get())
                {
                    rt::ComPtr<wux::IDataTemplate> Template;
                    if (NewValue)
                    {
                        Status = NewValue.As(Template);
                        if (FAILED(Status))
                            return Status;
                    }
                    return m_HostItems->put_ItemTemplate(Template.Get());
                }

                if (Changed == SelectedValuePathProperty.Get())
                {
                    rt::String Path;
                    Status = UnboxString(NewValue.Get(), Path.Put());
                    return FAILED(Status) ? Status : m_HostSelector->put_SelectedValuePath(Path.Get());
                }

                if (Changed == SelectedValueProperty.Get())
                    return m_HostSelector->put_SelectedValue(NewValue.Get());

                if (Changed == SelectedIndexProperty.Get())
                {
                    INT32 Index = -1;
                    Status = UnboxInt32(NewValue.Get(), &Index);
                    return FAILED(Status) ? Status : m_HostSelector->put_SelectedIndex(Index);
                }

                if (Changed == SelectedItemProperty.Get())
                {
                    /* The list view may refuse an item it does not hold; read back what it took */
                    rt::ComPtr<IInspectable> Taken;
                    Status = m_HostSelector->put_SelectedItem(NewValue.Get());
                    if (SUCCEEDED(Status))
                        Status = m_HostSelector->get_SelectedItem(Taken.Put());
                    if (FAILED(Status))
                        return Status;

                    m_Syncing = true;
                    Status = put_SelectedItem(Taken.Get());
                    m_Syncing = false;
                    return Status;
                }
                return S_OK;
            }

        private:
            HRESULT
            AttachItemsHost(
                _In_ wuxc::IListViewBase *Host)
            {
                m_ItemsHost = Host;

                rt::ComPtr<ObjectList> Selected;
                HRESULT Status = m_ItemsHost.As(m_HostItems);
                if (SUCCEEDED(Status))
                    Status = m_ItemsHost.As(m_HostSelector);
                if (SUCCEEDED(Status))
                    Status = m_ItemsHost->get_SelectedItems(Selected.Put());
                if (SUCCEEDED(Status))
                    Status = SetPropertyValue(Outer(), SelectedItemsProperty.Get(), Selected.Get());
                if (FAILED(Status))
                    return Status;

                auto SelectionChanged = MakeCallback<wuxc::ISelectionChangedEventHandler>([this](IInspectable *, wuxc::ISelectionChangedEventArgs *) -> HRESULT {
                    return OnItemsHostSelectionChanged();
                });
                auto ItemClick = MakeCallback<wuxc::IItemClickEventHandler>([this](IInspectable *, wuxc::IItemClickEventArgs *Args) -> HRESULT {
                    return OnItemsHostItemClick(Args);
                });
                if (!SelectionChanged || !ItemClick)
                    return E_OUTOFMEMORY;

                Status = m_HostSelector->add_SelectionChanged(SelectionChanged.Get(), &m_SelectionToken);
                if (SUCCEEDED(Status))
                    Status = m_ItemsHost->put_IsItemClickEnabled(TRUE);
                if (SUCCEEDED(Status))
                    Status = m_ItemsHost->add_ItemClick(ItemClick.Get(), &m_ClickToken);
                return Status;
            }

            /* Remembers the selection so a dismissed multiple selection can be put back */
            HRESULT
            OnOpening()
            {
                rt::ComPtr<ObjectList> Selected;
                HRESULT Status = get_SelectedItems(Selected.Put());
                if (FAILED(Status))
                    return Status;
                if (Selected)
                {
                    Status = AppendAll(Selected.Get(), m_SavedSelection.Get());
                    if (FAILED(Status))
                        return Status;
                }

                rt::String Title;
                Status = GetStringProperty(Outer(), PickerTitleProperty.Get(), Title.Put());
                if (SUCCEEDED(Status) && m_Presenter)
                    Status = m_Presenter->SetTitle(Title.Get());
                return Status;
            }

            HRESULT
            OnClosed()
            {
                HRESULT Status = S_OK;
                if (!m_Confirmed)
                {
                    wuxc::ListPickerFlyoutSelectionMode Mode = wuxc::ListPickerFlyoutSelectionMode_Single;
                    Status = get_SelectionMode(&Mode);
                    if (FAILED(Status))
                        return Status;

                    if (Mode == wuxc::ListPickerFlyoutSelectionMode_Multiple)
                    {
                        rt::ComPtr<ObjectList> Selected;
                        Status = get_SelectedItems(Selected.Put());
                        if (SUCCEEDED(Status) && !Selected)
                            Status = E_POINTER;
                        if (SUCCEEDED(Status))
                            Status = Selected->Clear();
                        if (SUCCEEDED(Status))
                            Status = AppendAll(m_SavedSelection.Get(), Selected.Get());
                        if (FAILED(Status))
                            return Status;
                    }
                }

                Status = m_SavedSelection->Clear();
                if (SUCCEEDED(Status))
                    m_Confirmed = false;
                return Status;
            }

            HRESULT
            OnItemsHostItemClick(
                _In_ wuxc::IItemClickEventArgs *Args)
            {
                rt::ComPtr<IInspectable> Clicked;
                rt::ComPtr<wuxc::IItemContainerMapping> Mapping;
                rt::ComPtr<wux::IDependencyObject> Container;
                INT32 Index = -1;
                HRESULT Status = Args->get_ClickedItem(Clicked.Put());
                if (SUCCEEDED(Status))
                    Status = m_ItemsHost.As(Mapping);
                if (SUCCEEDED(Status))
                    Status = Mapping->ContainerFromItem(Clicked.Get(), Container.Put());
                if (SUCCEEDED(Status))
                    Status = Mapping->IndexFromContainer(Container.Get(), &Index);
                if (SUCCEEDED(Status))
                    Status = put_SelectedIndex(Index);
                if (FAILED(Status))
                    return Status;

                auto Overrides = Self<wuxcp::IPickerFlyoutBaseOverrides>();
                return Overrides ? Overrides->OnConfirmed() : E_NOINTERFACE;
            }

            /* Copies the list view selection back to the flyout and moves the highlight with it */
            HRESULT
            OnItemsHostSelectionChanged()
            {
                INT32 Index = -1;
                rt::ComPtr<IInspectable> Item;
                rt::ComPtr<IInspectable> Value;
                HRESULT Status = m_HostSelector->get_SelectedIndex(&Index);
                if (SUCCEEDED(Status))
                    Status = m_HostSelector->get_SelectedItem(Item.Put());
                if (SUCCEEDED(Status))
                    Status = m_HostSelector->get_SelectedValue(Value.Put());
                if (FAILED(Status))
                    return Status;

                m_Syncing = true;
                Status = put_SelectedIndex(Index);
                if (SUCCEEDED(Status))
                    Status = put_SelectedItem(Item.Get());
                if (SUCCEEDED(Status))
                    Status = put_SelectedValue(Value.Get());
                if (FAILED(Status))
                    return Status;
                m_Syncing = false;

                wuxc::ListPickerFlyoutSelectionMode Mode = wuxc::ListPickerFlyoutSelectionMode_Single;
                Status = get_SelectionMode(&Mode);
                if (FAILED(Status) || Mode != wuxc::ListPickerFlyoutSelectionMode_Single)
                    return Status;
                if (Index == -1)
                    return UpdateHighlightedItem(nullptr);

                rt::ComPtr<wuxc::IItemContainerMapping> Mapping;
                rt::ComPtr<wux::IDependencyObject> Container;
                Status = m_ItemsHost.As(Mapping);
                if (SUCCEEDED(Status))
                    Status = Mapping->ContainerFromItem(Item.Get(), Container.Put());
                if (FAILED(Status) || !Container)
                    return Status;

                rt::ComPtr<wuxc::IListViewItem> ListItem;
                Status = Container.As(ListItem);
                return FAILED(Status) ? Status : UpdateHighlightedItem(ListItem.Get());
            }

            /*
             * A container shown for an item of the owner takes over a disabled state and the
             * automation properties of the combo box item it stands for, and gets the highlight
             * when it shows the selected item.
             */
            HRESULT
            OnContainerContentChanging(
                _In_opt_ wuxc::IListViewBase *Sender,
                _In_ wuxc::IContainerContentChangingEventArgs *Args)
            {
                UNREFERENCED_PARAMETER(Sender);

                rt::ComPtr<wuxcp::ISelectorItem> Container;
                rt::ComPtr<wfc::IObservableVector<IInspectable *>> OwnerItems;
                rt::ComPtr<wfc::IVectorView<IInspectable *>> Items;
                rt::ComPtr<IInspectable> Item;
                INT32 ItemIndex = -1;
                HRESULT Status = Args->get_ItemContainer(Container.Put());
                if (SUCCEEDED(Status))
                    Status = Args->get_ItemIndex(&ItemIndex);
                if (SUCCEEDED(Status) && !m_ItemsOwner)
                    Status = E_POINTER;
                if (SUCCEEDED(Status))
                    Status = m_ItemsOwner->get_Items(OwnerItems.Put());
                if (SUCCEEDED(Status))
                    Status = OwnerItems.As(Items);
                if (SUCCEEDED(Status))
                    Status = Items->GetAt(static_cast<UINT32>(ItemIndex), Item.Put());
                if (FAILED(Status))
                    return Status;

                if (auto ComboItem = Item.TryAs<wuxc::IComboBoxItem>())
                {
                    rt::ComPtr<wuxc::IControl> ItemControl;
                    boolean Enabled = TRUE;
                    Status = ComboItem.As(ItemControl);
                    if (SUCCEEDED(Status))
                        Status = ItemControl->get_IsEnabled(&Enabled);
                    if (FAILED(Status))
                        return Status;

                    rt::ComPtr<wuxcp::ISelectorItem> Shown;
                    Status = Args->get_ItemContainer(Shown.Put());
                    if (SUCCEEDED(Status) && !Enabled)
                    {
                        rt::ComPtr<wuxc::IControl> ShownControl;
                        Status = Shown.As(ShownControl);
                        if (SUCCEEDED(Status))
                            Status = ShownControl->put_IsEnabled(FALSE);
                    }

                    rt::ComPtr<wux::IDependencyObject> From;
                    rt::ComPtr<wux::IDependencyObject> To;
                    if (SUCCEEDED(Status))
                        Status = ComboItem.As(From);
                    if (SUCCEEDED(Status))
                        Status = Shown.As(To);
                    if (SUCCEEDED(Status))
                        Status = CopyAutomationProperties(From.Get(), To.Get());
                    if (FAILED(Status))
                        return Status;
                }

                INT32 Selected = -1;
                wuxc::ListPickerFlyoutSelectionMode Mode = wuxc::ListPickerFlyoutSelectionMode_Single;
                Status = get_SelectedIndex(&Selected);
                if (SUCCEEDED(Status))
                    Status = get_SelectionMode(&Mode);
                if (FAILED(Status) || Mode != wuxc::ListPickerFlyoutSelectionMode_Single || Selected != ItemIndex)
                    return Status;

                rt::ComPtr<wuxc::IListViewItem> ListItem;
                Status = Container.As(ListItem);
                return FAILED(Status) ? Status : UpdateHighlightedItem(ListItem.Get());
            }

            /* Moves the Highlighted visual state from the last highlighted container to Item */
            HRESULT
            UpdateHighlightedItem(
                _In_opt_ wuxc::IListViewItem *Item)
            {
                rt::ComPtr<wux::IVisualStateManagerStatics> States;
                HRESULT Status = GetStatics(L"Windows.UI.Xaml.VisualStateManager", States);
                if (FAILED(Status))
                    return Status;

                boolean Moved = FALSE;
                if (m_Highlighted)
                {
                    Status = States->GoToState(m_Highlighted.Get(), rt::StringReference(L"NoHighlight").Get(), TRUE, &Moved);
                    if (FAILED(Status))
                        return Status;
                    m_Highlighted.Reset();
                }
                if (!Item)
                    return S_OK;

                rt::ComPtr<wuxc::IControl> ItemControl;
                Status = rt::ComPtr<wuxc::IListViewItem>(Item).As(ItemControl);
                if (SUCCEEDED(Status))
                    Status = States->GoToState(ItemControl.Get(), rt::StringReference(L"Highlighted").Get(), TRUE, &Moved);
                if (SUCCEEDED(Status))
                    m_Highlighted = ItemControl;
                return Status;
            }

            FlyoutOperation<ItemsOperation> m_Operation;
            rt::EventSource<ItemsPickedHandler> m_ItemsPicked;
            rt::ComPtr<wuxc::IListPickerFlyoutPresenter> m_PresenterReference;
            ListPickerFlyoutPresenter *m_Presenter = nullptr;
            rt::ComPtr<wuxc::IListViewBase> m_ItemsHost;
            rt::ComPtr<wuxc::IItemsControl> m_HostItems;
            rt::ComPtr<wuxcp::ISelector> m_HostSelector;
            rt::ComPtr<wuxc::IItemsControl> m_ItemsOwner;
            rt::ComPtr<ObjectList> m_SavedSelection;
            rt::ComPtr<wuxc::IControl> m_Highlighted;
            EventRegistrationToken m_SelectionToken{};
            EventRegistrationToken m_ClickToken{};
            EventRegistrationToken m_ContainerToken{};
            bool m_WatchingContainers = false;
            bool m_Confirmed = false;
            bool m_Syncing = false;
        };

        HRESULT
        OnFlyoutPropertyChanged(
            _In_ wux::IDependencyObject *Object,
            _In_ wux::IDependencyPropertyChangedEventArgs *Args)
        {
            rt::ComPtr<wuxc::IListPickerFlyout> Flyout;
            const HRESULT Status = Object->QueryInterface(__uuidof(wuxc::IListPickerFlyout), Flyout.PutVoid());
            if (FAILED(Status))
                return Status;

            /* Only this module implements the interface */
            return static_cast<ListPickerFlyout *>(Flyout.Get())->OnPropertyChanged(Args);
        }

        /*
         * The IAsyncOperation<Int32> a combo box waits on. It ends with the flyout's selected index
         * once ShowAtAsync finishes, or only after the flyout closed when the picked item is an
         * element that has to leave the flyout first. The callbacks keep this state alive and reach
         * the operation through a weak reference.
         */
        class ListSelection final : public std::enable_shared_from_this<ListSelection>
        {
        public:
            HRESULT
            Start(
                _In_ wuxc::IListPickerFlyout *Flyout,
                _In_ ItemsOperation *Show,
                _In_ IndexOperationObject *Operation)
            {
                rt::ComPtr<IWeakReferenceSource> Source;
                HRESULT Status = Operation->QueryInterface(__uuidof(IWeakReferenceSource), Source.PutVoid());
                if (SUCCEEDED(Status))
                    Status = Source->GetWeakReference(m_Operation.Put());
                if (SUCCEEDED(Status))
                    Status = Flyout->QueryInterface(__uuidof(wuxcp::IFlyoutBase), m_Flyout.PutVoid());
                if (FAILED(Status))
                    return Status;

                m_ListFlyout = Flyout;
                Operation->SetInner(Show);

                std::shared_ptr<ListSelection> Self = shared_from_this();
                auto Completed = MakeCallback<wf::IAsyncOperationCompletedHandler<wfc::IVectorView<IInspectable *> *>>(
                    [Self](ItemsOperation *Finished, wf::AsyncStatus Result) -> HRESULT {
                        return Self->OnShowCompleted(Finished, Result);
                    });
                auto Closed = MakeCallback<wf::IEventHandler<IInspectable *>>([Self](IInspectable *, IInspectable *) -> HRESULT {
                    return Self->Finish();
                });
                if (!Completed || !Closed)
                    return E_OUTOFMEMORY;

                Status = Show->put_Completed(Completed.Get());
                if (SUCCEEDED(Status))
                    Status = m_Flyout->add_Closed(Closed.Get(), &m_ClosedToken);
                return Status;
            }

        private:
            HRESULT
            OnShowCompleted(
                _In_ ItemsOperation *Show,
                _In_ wf::AsyncStatus Result)
            {
                if (Result != wf::AsyncStatus_Completed)
                {
                    m_Index = -1;
                    return Finish();
                }

                rt::ComPtr<wfc::IVectorView<IInspectable *>> Picked;
                HRESULT Status = Show->GetResults(Picked.Put());
                if (FAILED(Status))
                    return Status;

                bool WaitForClose = false;
                if (Picked)
                {
                    rt::ComPtr<IInspectable> First;
                    Status = Picked->GetAt(0, First.Put());
                    if (FAILED(Status))
                        return Status;
                    WaitForClose = static_cast<bool>(First.TryAs<wux::IUIElement>());
                }

                Status = m_ListFlyout->get_SelectedIndex(&m_Index);
                if (FAILED(Status) || WaitForClose)
                    return Status;
                return Finish();
            }

            HRESULT
            Finish()
            {
                if (m_Done)
                    return S_OK;

                const HRESULT Status = m_Flyout->remove_Closed(m_ClosedToken);
                if (FAILED(Status))
                    return Status;
                m_Done = true;

                rt::ComPtr<IndexOperation> Operation;
                if (FAILED(m_Operation->Resolve(__uuidof(IndexOperation), reinterpret_cast<IInspectable **>(Operation.Put()))) || !Operation)
                    return S_OK;

                auto *Object = static_cast<IndexOperationObject *>(static_cast<rt::AsyncInterface<IndexOperation> *>(Operation.Get()));
                wf::AsyncStatus Current = wf::AsyncStatus_Started;
                if (SUCCEEDED(Object->get_Status(&Current)) && Current == wf::AsyncStatus_Canceled)
                    Object->ReportCanceled();
                else
                    Object->Complete(m_Index);
                return S_OK;
            }

            rt::ComPtr<IWeakReference> m_Operation;
            rt::ComPtr<wuxcp::IFlyoutBase> m_Flyout;
            rt::ComPtr<wuxc::IListPickerFlyout> m_ListFlyout;
            EventRegistrationToken m_ClosedToken{};
            INT32 m_Index = -1;
            bool m_Done = false;
        };

        /*
         * Fills the flyout from the combo box: its items, with each ComboBoxItem replaced by its
         * content, its templates and paths, its selected index and its picker title if it has one.
         */
        HRESULT
        CopyComboBoxProperties(
            _In_ IInspectable *ComboBox,
            _In_ wuxc::IListPickerFlyout *Flyout)
        {
            rt::ComPtr<IInspectable> Combo(ComboBox);
            rt::ComPtr<wux::IDependencyObject> ComboObject;
            rt::ComPtr<wuxcp::ISelector> Selector;
            rt::ComPtr<wuxc::IItemsControl> ItemsControl;
            rt::ComPtr<ObjectList> Items;
            rt::ComPtr<wfc::IObservableVector<IInspectable *>> Source;
            rt::ComPtr<wfc::IVectorView<IInspectable *>> SourceView;
            HRESULT Status = Combo.As(ComboObject);
            if (SUCCEEDED(Status))
                Status = Combo.As(Selector);
            if (SUCCEEDED(Status))
                Status = Combo.As(ItemsControl);
            if (SUCCEEDED(Status))
                Status = CreateObjectList(Items);
            if (SUCCEEDED(Status))
                Status = ItemsControl->get_Items(Source.Put());
            if (SUCCEEDED(Status))
                Status = Source.As(SourceView);
            if (FAILED(Status))
                return Status;

            UINT32 Count = 0;
            Status = SourceView->get_Size(&Count);
            for (UINT32 Index = 0; SUCCEEDED(Status) && Index < Count; Index++)
            {
                rt::ComPtr<IInspectable> Item;
                Status = SourceView->GetAt(Index, Item.Put());
                if (FAILED(Status))
                    break;

                if (Item.TryAs<wuxc::IComboBoxItem>())
                {
                    rt::ComPtr<wuxc::IContentControl> Holder;
                    rt::ComPtr<IInspectable> Content;
                    Status = Item.As(Holder);
                    if (SUCCEEDED(Status))
                        Status = Holder->get_Content(Content.Put());
                    if (SUCCEEDED(Status))
                        Status = Items->Append(Content.Get());
                }
                else
                {
                    Status = Items->Append(Item.Get());
                }
            }
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wux::IDataTemplate> Template;
            rt::String DisplayPath;
            rt::String ValuePath;
            INT32 SelectedIndex = -1;
            Status = static_cast<ListPickerFlyout *>(Flyout)->SetItemsOwner(ItemsControl.Get());
            if (SUCCEEDED(Status))
                Status = Flyout->put_ItemsSource(Items.Get());
            if (SUCCEEDED(Status))
                Status = ItemsControl->get_ItemTemplate(Template.Put());
            if (SUCCEEDED(Status))
                Status = Flyout->put_ItemTemplate(Template.Get());
            if (SUCCEEDED(Status))
                Status = ItemsControl->get_DisplayMemberPath(DisplayPath.Put());
            if (SUCCEEDED(Status))
                Status = Flyout->put_DisplayMemberPath(DisplayPath.Get());
            if (SUCCEEDED(Status))
                Status = Selector->get_SelectedValuePath(ValuePath.Put());
            if (SUCCEEDED(Status))
                Status = Flyout->put_SelectedValuePath(ValuePath.Get());
            if (SUCCEEDED(Status))
                Status = Flyout->put_SelectionMode(wuxc::ListPickerFlyoutSelectionMode_Single);
            if (SUCCEEDED(Status))
                Status = Selector->get_SelectedIndex(&SelectedIndex);
            if (SUCCEEDED(Status))
                Status = Flyout->put_SelectedIndex(SelectedIndex);
            if (FAILED(Status))
                return Status;

            rt::String Title;
            Status = GetStringProperty(ComboObject.Get(), PickerTitleProperty.Get(), Title.Put());
            if (FAILED(Status) || Title.Empty())
                return Status;

            rt::ComPtr<IInspectable> BoxedTitle;
            Status = BoxString(Title.Get(), BoxedTitle.Put());
            return FAILED(Status) ? Status : SetPropertyValue(Flyout, PickerTitleProperty.Get(), BoxedTitle.Get());
        }

        HRESULT
        CopyListProperty(
            _In_ const rt::ComPtr<wux::IDependencyProperty> &Property,
            _COM_Outptr_ wux::IDependencyProperty **Value)
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            const HRESULT Status = EnsureListProperties();
            return FAILED(Status) ? Status : Property.CopyTo(Value);
        }

        class ListPickerFlyoutFactory final
            : public rt::ActivationFactory<ListPickerFlyoutFactory, wuxc::IListPickerFlyoutStatics>
        {
        public:
            static const wchar_t *ClassName() { return FlyoutClassName; }

            STDMETHODIMP
            ActivateInstance(
                _COM_Outptr_ IInspectable **Instance) override
            {
                if (!Instance)
                    return E_POINTER;
                *Instance = nullptr;

                wuxc::IListPickerFlyout *Created = nullptr;
                const HRESULT Status = ListPickerFlyout::Create(nullptr, nullptr, &Created);
                if (SUCCEEDED(Status))
                    *Instance = Created;
                return Status;
            }

            STDMETHODIMP
            get_ItemsSourceProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                return CopyListProperty(ItemsSourceProperty, Value);
            }

            STDMETHODIMP
            get_ItemTemplateProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                return CopyListProperty(ItemTemplateProperty, Value);
            }

            STDMETHODIMP
            get_DisplayMemberPathProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                return CopyListProperty(DisplayMemberPathProperty, Value);
            }

            STDMETHODIMP
            get_SelectionModeProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                return CopyListProperty(SelectionModeProperty, Value);
            }

            STDMETHODIMP
            get_SelectedIndexProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                return CopyListProperty(SelectedIndexProperty, Value);
            }

            STDMETHODIMP
            get_SelectedItemProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                return CopyListProperty(SelectedItemProperty, Value);
            }

            STDMETHODIMP
            get_SelectedValueProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                return CopyListProperty(SelectedValueProperty, Value);
            }

            STDMETHODIMP
            get_SelectedValuePathProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                return CopyListProperty(SelectedValuePathProperty, Value);
            }
        };

        class ListPickerFlyoutPresenterFactory final : public rt::ActivationFactory<ListPickerFlyoutPresenterFactory>
        {
        public:
            static const wchar_t *ClassName() { return PresenterClassName; }

            STDMETHODIMP
            ActivateInstance(
                _COM_Outptr_ IInspectable **Instance) override
            {
                if (!Instance)
                    return E_POINTER;
                *Instance = nullptr;

                rt::ComPtr<wuxc::IListPickerFlyoutPresenter> Presenter;
                const HRESULT Status = ListPickerFlyoutPresenter::Create(nullptr, nullptr, Presenter.Put());
                return FAILED(Status) ? Status : Presenter->QueryInterface(__uuidof(IInspectable), reinterpret_cast<void **>(Instance));
            }
        };

        class ItemsPickedEventArgsFactory final : public rt::ActivationFactory<ItemsPickedEventArgsFactory>
        {
        public:
            static const wchar_t *ClassName() { return ItemsPickedClassName; }

            STDMETHODIMP
            ActivateInstance(
                _COM_Outptr_ IInspectable **Instance) override
            {
                if (!Instance)
                    return E_POINTER;
                *Instance = nullptr;

                rt::ComPtr<ItemsPickedEventArgs> Args;
                const HRESULT Status = CreateItemsPickedEventArgs(Args);
                if (FAILED(Status))
                    return Status;
                *Instance = static_cast<wuxc::IItemsPickedEventArgs *>(Args.Detach());
                return S_OK;
            }
        };
    }

    HRESULT
    CreateListPickerFlyoutPresenterFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<ListPickerFlyoutPresenterFactory>(Factory);
    }

    HRESULT
    CreateListPickerFlyout(
        _COM_Outptr_ wuxc::IListPickerFlyout **Flyout)
    {
        return ListPickerFlyout::Create(nullptr, nullptr, Flyout);
    }

    HRESULT
    CreateListPickerFlyoutFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<ListPickerFlyoutFactory>(Factory);
    }

    HRESULT
    CreateItemsPickedEventArgsFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<ItemsPickedEventArgsFactory>(Factory);
    }

    /* Shows Flyout at the combo box Target and hands back the IAsyncOperation<Int32> of the pick */
    HRESULT
    StartListPickerSelection(
        _In_ wuxc::IListPickerFlyout *Flyout,
        _In_ wux::IFrameworkElement *Target,
        _COM_Outptr_ IInspectable **Operation)
    {
        if (!Operation)
            return E_POINTER;
        *Operation = nullptr;

        HRESULT Status = CopyComboBoxProperties(Target, Flyout);
        if (FAILED(Status))
            return Status;

        auto Created = rt::Make<IndexOperationObject>();
        if (!Created)
            return E_OUTOFMEMORY;

        rt::ComPtr<ItemsOperation> Show;
        Status = Flyout->ShowAtAsync(Target, Show.Put());
        if (FAILED(Status))
            return Status;

        std::shared_ptr<ListSelection> Selection;
        try
        {
            Selection = std::make_shared<ListSelection>();
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }

        Status = Selection->Start(Flyout, Show.Get(), Created.Get());
        if (FAILED(Status))
            return Status;

        *Operation = static_cast<IndexOperation *>(Created.Detach());
        return S_OK;
    }
}
