/*
 * PROJECT:     ReactOS Windows.UI.Xaml.Phone
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     LoopingSelector, the scrolling column of the date and time pickers, with its items and panel
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <map>
#include "phone.hpp"
#include <cmath>
#include <limits>

namespace wdi = ABI::Windows::Devices::Input;

namespace phone
{
    namespace
    {
        constexpr PCWSTR SelectorClassName = L"Windows.UI.Xaml.Controls.Primitives.LoopingSelector";
        constexpr PCWSTR ItemClassName = L"Windows.UI.Xaml.Controls.Primitives.LoopingSelectorItem";
        constexpr PCWSTR PanelClassName = L"Windows.UI.Xaml.Controls.Primitives.LoopingSelectorPanel";

        /* Canvas column where recycled items wait out of view */
        constexpr DOUBLE RecycledLeft = -10000.0;

        /* Panel height until the first layout pass sizes it */
        constexpr DOUBLE InitialPanelHeight = 1000000.0;

        /* Rows of a looping panel; the start sits in the middle */
        constexpr DOUBLE LoopingRows = 1001.0;

        /* A viewport taller than this is treated as unbounded and left alone */
        constexpr DOUBLE MaximumExtent = 100000.0;

        /* How far a looping column may drift from its center offset before it is moved back */
        constexpr DOUBLE RecenterDistance = 50.0;

        /* UIA_E_INVALIDOPERATION */
        constexpr HRESULT UiaInvalidOperation = static_cast<HRESULT>(0x80131509L);

        const wux::ElementSoundKind FocusSound = static_cast<wux::ElementSoundKind>(0);

        /* Visual states of one item */
        enum class ItemVisual : INT32
        {
            Normal,
            Expanded,
            Selected,
            PointerOver,
            Pressed
        };

        /* What the column shows: every row while scrolling, the selection when idle */
        enum class ColumnMode : INT32
        {
            Scrolling,
            Idle,
            Collapsed,
            Pending
        };

        enum class ColumnEnd
        {
            Top,
            Bottom
        };

        /* Desktop apps lay out in logical pixels, so rows are never scaled */
        constexpr DOUBLE
        ScalingFactor() noexcept
        {
            return 1.0;
        }

        INT32
        WrapIndex(
            _In_ INT32 Visual,
            _In_ INT32 Count) noexcept
        {
            return (Count + Visual % Count) % Count;
        }

        std::mutex PropertyLock;
        rt::ComPtr<wux::IDependencyProperty> ShouldLoopProperty;
        rt::ComPtr<wux::IDependencyProperty> ItemsProperty;
        rt::ComPtr<wux::IDependencyProperty> SelectedIndexProperty;
        rt::ComPtr<wux::IDependencyProperty> SelectedItemProperty;
        rt::ComPtr<wux::IDependencyProperty> ItemWidthProperty;
        rt::ComPtr<wux::IDependencyProperty> ItemHeightProperty;
        rt::ComPtr<wux::IDependencyProperty> ItemTemplateProperty;

        HRESULT
        OnSelectorPropertyChanged(
            _In_ wux::IDependencyObject *Object,
            _In_ wux::IDependencyPropertyChangedEventArgs *Args);

        HRESULT
        EnsureSelectorProperties()
        {
            std::scoped_lock Lock(PropertyLock);
            if (ItemTemplateProperty)
                return S_OK;

            auto Changed = MakeCallback<wux::IPropertyChangedCallback>([](wux::IDependencyObject *Object, wux::IDependencyPropertyChangedEventArgs *Args) -> HRESULT {
                return OnSelectorPropertyChanged(Object, Args);
            });
            if (!Changed)
                return E_OUTOFMEMORY;

            struct Registration
            {
                PCWSTR Name;
                PCWSTR Type;
                bool Watched;
                rt::ComPtr<wux::IDependencyProperty> *Property;
            };
            const Registration Properties[] = {
                { L"ShouldLoop", L"Windows.Foundation.Boolean", true, &ShouldLoopProperty },
                { L"Items", L"Windows.UI.Xaml.Controls.ItemCollection", true, &ItemsProperty },
                { L"SelectedIndex", L"Windows.Foundation.Int32", true, &SelectedIndexProperty },
                { L"SelectedItem", L"Windows.Foundation.Object", false, &SelectedItemProperty },
                { L"ItemWidth", L"Windows.Foundation.Int32", false, &ItemWidthProperty },
                { L"ItemHeight", L"Windows.Foundation.Int32", true, &ItemHeightProperty },
                { L"ItemTemplate", L"Windows.UI.Xaml.DataTemplate", false, &ItemTemplateProperty },
            };

            rt::ComPtr<wux::IDependencyProperty> Registered[ARRAYSIZE(Properties)];
            for (size_t Index = 0; Index < ARRAYSIZE(Properties); Index++)
            {
                const HRESULT Status = RegisterProperty(Properties[Index].Name,
                                                        Properties[Index].Type,
                                                        SelectorClassName,
                                                        false,
                                                        nullptr,
                                                        Properties[Index].Watched ? Changed.Get() : nullptr,
                                                        Registered[Index]);
                if (FAILED(Status))
                    return Status;
            }

            /* ItemTemplate goes last, it marks the set as complete */
            for (size_t Index = 0; Index < ARRAYSIZE(Properties); Index++)
                *Properties[Index].Property = Registered[Index];
            return S_OK;
        }

        HRESULT
        GetPointerDeviceType(
            _In_ wuxi::IPointerRoutedEventArgs *Args,
            _Out_ wdi::PointerDeviceType *Type)
        {
            *Type = wdi::PointerDeviceType_Touch;

            rt::ComPtr<wu::Input::IPointerPoint> Point;
            HRESULT Status = Args->GetCurrentPoint(nullptr, Point.Put());
            if (FAILED(Status))
                return Status;
            if (!Point)
                return E_POINTER;

            rt::ComPtr<wdi::IPointerDevice> Device;
            Status = Point->get_PointerDevice(Device.Put());
            if (FAILED(Status))
                return Status;
            if (!Device)
                return E_POINTER;
            return Device->get_PointerDeviceType(Type);
        }

        HRESULT
        GoToVisualState(
            _In_ wuxc::IControl *Control,
            _In_z_ PCWSTR State,
            _In_ bool UseTransitions)
        {
            rt::ComPtr<wux::IVisualStateManagerStatics> Manager;
            HRESULT Status = GetStatics(L"Windows.UI.Xaml.VisualStateManager", Manager);
            if (FAILED(Status))
                return Status;

            boolean Changed = FALSE;
            return Manager->GoToState(Control, rt::StringReference(State).Get(), UseTransitions, &Changed);
        }

        /* Canvas of the rows; its regular snap points keep a row centered when scrolling stops */
        class LoopingSelectorPanel final
            : public Composable<LoopingSelectorPanel, wuxcp::ILoopingSelectorPanel, wuxcp::IScrollSnapPointsInfo>
        {
        public:
            static const wchar_t *ClassName() { return PanelClassName; }

            HRESULT
            Initialize()
            {
                return ComposeBase<wuxc::ICanvasFactory, wuxc::ICanvas>(L"Windows.UI.Xaml.Controls.Canvas");
            }

            STDMETHODIMP
            get_AreHorizontalSnapPointsRegular(
                _Out_ boolean *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = FALSE;
                return S_OK;
            }

            STDMETHODIMP
            get_AreVerticalSnapPointsRegular(
                _Out_ boolean *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = TRUE;
                return S_OK;
            }

            STDMETHODIMP
            add_HorizontalSnapPointsChanged(
                _In_ wf::IEventHandler<IInspectable *> *Handler,
                _Out_ EventRegistrationToken *Token) override
            {
                return m_HorizontalChanged.Add(Handler, Token);
            }

            STDMETHODIMP
            remove_HorizontalSnapPointsChanged(
                _In_ EventRegistrationToken Token) override
            {
                return m_HorizontalChanged.Remove(Token);
            }

            STDMETHODIMP
            add_VerticalSnapPointsChanged(
                _In_ wf::IEventHandler<IInspectable *> *Handler,
                _Out_ EventRegistrationToken *Token) override
            {
                return m_VerticalChanged.Add(Handler, Token);
            }

            STDMETHODIMP
            remove_VerticalSnapPointsChanged(
                _In_ EventRegistrationToken Token) override
            {
                return m_VerticalChanged.Remove(Token);
            }

            STDMETHODIMP
            GetIrregularSnapPoints(
                _In_ wuxc::Orientation Orientation,
                _In_ wuxcp::SnapPointsAlignment Alignment,
                _COM_Outptr_ wfc::IVectorView<float> **Result) override
            {
                UNREFERENCED_PARAMETER(Orientation);
                UNREFERENCED_PARAMETER(Alignment);
                if (Result)
                    *Result = nullptr;
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetRegularSnapPoints(
                _In_ wuxc::Orientation Orientation,
                _In_ wuxcp::SnapPointsAlignment Alignment,
                _Out_ FLOAT *Offset,
                _Out_ FLOAT *Spacing) override
            {
                UNREFERENCED_PARAMETER(Orientation);
                UNREFERENCED_PARAMETER(Alignment);
                if (!Offset || !Spacing)
                    return E_POINTER;
                *Offset = m_SnapOffset;
                *Spacing = m_SnapSpacing;
                return S_OK;
            }

            /* Each value that changes tells the scroll viewer on its own */
            void
            SetSnapPoints(
                _In_ DOUBLE Offset,
                _In_ DOUBLE Spacing)
            {
                const FLOAT NewOffset = static_cast<FLOAT>(Offset);
                const FLOAT NewSpacing = static_cast<FLOAT>(Spacing);

                if (m_SnapOffset != NewOffset)
                {
                    m_SnapOffset = NewOffset;
                    m_VerticalChanged.Invoke(Outer(), Outer());
                }
                if (m_SnapSpacing != NewSpacing)
                {
                    m_SnapSpacing = NewSpacing;
                    m_VerticalChanged.Invoke(Outer(), Outer());
                }
            }

        private:
            FLOAT m_SnapOffset = 0.0f;
            FLOAT m_SnapSpacing = 0.0f;
            rt::EventSource<wf::IEventHandler<IInspectable *>> m_HorizontalChanged{ rt::EventWrap::Direct };
            rt::EventSource<wf::IEventHandler<IInspectable *>> m_VerticalChanged{ rt::EventWrap::Direct };
        };

        /* One row of the column */
        class LoopingSelectorItem final
            : public Composable<LoopingSelectorItem,
                                wuxcp::ILoopingSelectorItem,
                                FrameworkElementOverrides<LoopingSelectorItem>,
                                ControlOverrides<LoopingSelectorItem>,
                                UIElementOverrides<LoopingSelectorItem>>,
              public LoopingSelectorItemAutomation
        {
        public:
            static const wchar_t *ClassName() { return ItemClassName; }

            HRESULT
            Initialize()
            {
                HRESULT Status = ComposeBase<wuxc::IContentControlFactory, wuxc::IContentControl>(L"Windows.UI.Xaml.Controls.ContentControl");
                if (FAILED(Status))
                    return Status;

                auto Protected = Base<wuxc::IControlProtected>();
                return Protected ? SetDefaultStyleKey(Protected.Get(), ItemClassName) : E_NOINTERFACE;
            }

            STDMETHODIMP
            OnApplyTemplate() override
            {
                m_ScaleTransform.Reset();

                auto Default = BaseElement();
                HRESULT Status = Default ? Default->OnApplyTemplate() : S_OK;
                if (FAILED(Status))
                    return Status;

                auto Protected = Base<wuxc::IControlProtected>();
                if (!Protected)
                    return E_NOINTERFACE;
                Status = GetTemplatePart(Protected.Get(), L"ContentScaleTransform", m_ScaleTransform);
                return FAILED(Status) ? Status : SetScalingFactor(m_Scale);
            }

            STDMETHODIMP
            OnPointerEntered(
                _In_ wuxi::IPointerRoutedEventArgs *Args) override
            {
                wdi::PointerDeviceType Type = wdi::PointerDeviceType_Touch;
                const HRESULT Status = GetPointerDeviceType(Args, &Type);
                if (FAILED(Status))
                    return Status;
                if (Type != wdi::PointerDeviceType_Mouse || m_Visual == ItemVisual::Selected)
                    return S_OK;
                return SetState(ItemVisual::PointerOver, false);
            }

            STDMETHODIMP
            OnPointerPressed(
                _In_ wuxi::IPointerRoutedEventArgs *Args) override
            {
                UNREFERENCED_PARAMETER(Args);
                return m_Visual == ItemVisual::Selected ? S_OK : SetState(ItemVisual::Pressed, false);
            }

            STDMETHODIMP
            OnPointerExited(
                _In_ wuxi::IPointerRoutedEventArgs *Args) override
            {
                UNREFERENCED_PARAMETER(Args);
                return m_Visual == ItemVisual::Selected ? S_OK : SetState(ItemVisual::Normal, false);
            }

            HRESULT
            SetScalingFactor(
                _In_ DOUBLE Scale)
            {
                if (m_ScaleTransform)
                {
                    HRESULT Status = m_ScaleTransform->put_ScaleX(Scale);
                    if (SUCCEEDED(Status))
                        Status = m_ScaleTransform->put_ScaleY(Scale);
                    if (FAILED(Status))
                        return Status;
                }
                m_Scale = Scale;
                return S_OK;
            }

            HRESULT
            SetState(
                _In_ ItemVisual Visual,
                _In_ bool UseTransitions)
            {
                if (Visual == m_Visual)
                    return S_OK;

                static constexpr PCWSTR StateNames[] = { L"Normal", L"Expanded", L"Selected", L"PointerOver", L"Pressed" };
                auto Control = Self<wuxc::IControl>();
                if (!Control)
                    return E_NOINTERFACE;

                const HRESULT Status = GoToVisualState(Control.Get(), StateNames[static_cast<INT32>(Visual)], UseTransitions);
                if (SUCCEEDED(Status))
                    m_Visual = Visual;
                return Status;
            }

            INT32 VisualIndex() const noexcept { return m_VisualIndex; }

            void
            SetVisualIndex(
                _In_ INT32 Index) noexcept
            {
                m_VisualIndex = Index;
            }

            EventRegistrationToken &TapToken() noexcept { return m_TapToken; }

            void
            SetParent(
                _In_ wuxcp::ILoopingSelector *Parent) noexcept
            {
                m_Parent = Parent;
            }

            STDMETHODIMP
            OnCreateAutomationPeer(
                _COM_Outptr_result_maybenull_ wuxap::IAutomationPeer **Result) override
            {
                *Result = nullptr;
                rt::ComPtr<wuxap::IAutomationPeer> Peer;
                const HRESULT Status = CreateLoopingSelectorItemAutomationPeer(this, Peer.Put());
                if (FAILED(Status))
                    return Status;
                m_PeerCreated = true;
                *Result = Peer.Detach();
                return S_OK;
            }

            /* Once a peer exists, a row realized for another item takes that item's data peer */
            HRESULT
            AutomationUpdatePeerIfExists(
                _In_ INT32 Index)
            {
                if (!m_PeerCreated)
                    return S_OK;

                auto Element = Self<wux::IUIElement>();
                if (!Element)
                    return E_NOINTERFACE;

                rt::ComPtr<wuxap::IAutomationPeer> Peer;
                rt::ComPtr<wuxap::ILoopingSelectorItemAutomationPeer> RowPeer;
                HRESULT Status = CreatePeerForElement(Element.Get(), Peer.Put());
                if (SUCCEEDED(Status))
                    Status = Peer.As(RowPeer);
                return FAILED(Status) ? Status : RefreshLoopingSelectorItemPeer(RowPeer.Get(), Index);
            }

            /* LoopingSelectorItemAutomation */
            wuxcp::ILoopingSelector *AutomationParent() const override { return m_Parent; }
            INT32 AutomationVisualIndex() const override { return m_VisualIndex; }
            HRESULT AutomationGetIsSelected(_Out_ boolean *Selected) override;

        private:
            ItemVisual m_Visual = ItemVisual::Normal;
            INT32 m_VisualIndex = 0;
            DOUBLE m_Scale = 0.0;
            rt::ComPtr<wuxm::IScaleTransform> m_ScaleTransform;
            EventRegistrationToken m_TapToken{};
            wuxcp::ILoopingSelector *m_Parent = nullptr;
            bool m_PeerCreated = false;
        };

        LoopingSelectorItem *
        ItemFrom(
            _In_ wuxcp::ILoopingSelectorItem *Item) noexcept
        {
            return static_cast<LoopingSelectorItem *>(Item);
        }

        using ItemList = std::vector<rt::ComPtr<wuxcp::ILoopingSelectorItem>>;

        /*
         * Column of rows on a canvas inside a scroll viewer. Only rows near the viewport exist; rows that
         * scroll away are recycled. A looping column has a tall panel and is moved back to its center
         * whenever it rests a whole number of rows away from it, so it can scroll without end.
         */
        class LoopingSelector final
            : public Composable<LoopingSelector,
                                wuxcp::ILoopingSelector,
                                FrameworkElementOverrides<LoopingSelector>,
                                ControlOverrides<LoopingSelector>,
                                UIElementOverrides<LoopingSelector>>,
              public LoopingSelectorAutomation
        {
        public:
            static const wchar_t *ClassName() { return SelectorClassName; }

            ~LoopingSelector();

            HRESULT Initialize();

            STDMETHODIMP
            get_ShouldLoop(
                _Out_ boolean *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = FALSE;

                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = GetPropertyValue(Outer(), ShouldLoopProperty.Get(), Boxed.Put());
                return FAILED(Status) ? Status : UnboxBoolean(Boxed.Get(), Value);
            }

            STDMETHODIMP
            put_ShouldLoop(
                _In_ boolean Value) override
            {
                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = BoxBoolean(Value != FALSE, Boxed.Put());
                return FAILED(Status) ? Status : SetPropertyValue(Outer(), ShouldLoopProperty.Get(), Boxed.Get());
            }

            STDMETHODIMP
            get_Items(
                _COM_Outptr_result_maybenull_ wfc::IVector<IInspectable *> **Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = nullptr;

                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = GetPropertyValue(Outer(), ItemsProperty.Get(), Boxed.Put());
                if (FAILED(Status) || !Boxed)
                    return Status;
                return Boxed->QueryInterface(__uuidof(wfc::IVector<IInspectable *>), reinterpret_cast<void **>(Value));
            }

            STDMETHODIMP
            put_Items(
                _In_opt_ wfc::IVector<IInspectable *> *Value) override
            {
                return SetPropertyValue(Outer(), ItemsProperty.Get(), Value);
            }

            STDMETHODIMP
            get_SelectedIndex(
                _Out_ INT32 *Value) override
            {
                return GetInt32(SelectedIndexProperty.Get(), Value);
            }

            STDMETHODIMP
            put_SelectedIndex(
                _In_ INT32 Value) override
            {
                return SetInt32(SelectedIndexProperty.Get(), Value);
            }

            STDMETHODIMP
            get_SelectedItem(
                _COM_Outptr_result_maybenull_ IInspectable **Value) override
            {
                if (!Value)
                    return E_POINTER;
                return GetPropertyValue(Outer(), SelectedItemProperty.Get(), Value);
            }

            STDMETHODIMP
            put_SelectedItem(
                _In_opt_ IInspectable *Value) override
            {
                return SetPropertyValue(Outer(), SelectedItemProperty.Get(), Value);
            }

            STDMETHODIMP
            get_ItemWidth(
                _Out_ INT32 *Value) override
            {
                return GetInt32(ItemWidthProperty.Get(), Value);
            }

            STDMETHODIMP
            put_ItemWidth(
                _In_ INT32 Value) override
            {
                return SetInt32(ItemWidthProperty.Get(), Value);
            }

            STDMETHODIMP
            get_ItemHeight(
                _Out_ INT32 *Value) override
            {
                return GetInt32(ItemHeightProperty.Get(), Value);
            }

            STDMETHODIMP
            put_ItemHeight(
                _In_ INT32 Value) override
            {
                return SetInt32(ItemHeightProperty.Get(), Value);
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
            add_SelectionChanged(
                _In_ wuxc::ISelectionChangedEventHandler *Handler,
                _Out_ EventRegistrationToken *Token) override
            {
                return m_SelectionChanged.Add(Handler, Token);
            }

            STDMETHODIMP
            remove_SelectionChanged(
                _In_ EventRegistrationToken Token) override
            {
                return m_SelectionChanged.Remove(Token);
            }

            STDMETHODIMP MeasureOverride(_In_ wf::Size Available, _Out_ wf::Size *Result) override;
            STDMETHODIMP ArrangeOverride(_In_ wf::Size FinalSize, _Out_ wf::Size *Result) override;
            STDMETHODIMP OnApplyTemplate() override;
            STDMETHODIMP OnKeyDown(_In_ wuxi::IKeyRoutedEventArgs *Args) override;
            STDMETHODIMP OnCreateAutomationPeer(_COM_Outptr_result_maybenull_ wuxap::IAutomationPeer **Result) override;

            HRESULT OnPropertyChanged(_In_ wux::IDependencyPropertyChangedEventArgs *Args);

            /* LoopingSelectorAutomation */
            HRESULT AutomationGetContainerPeer(_In_opt_ IInspectable *Item, _COM_Outptr_result_maybenull_ wuxap::ILoopingSelectorItemAutomationPeer **Peer) override;
            HRESULT AutomationGetScrollPercent(_Out_ DOUBLE *Percent) override;
            HRESULT AutomationGetScrollViewSize(_Out_ DOUBLE *Size) override;
            HRESULT AutomationScroll(_In_ wuxa::ScrollAmount Amount) override;
            HRESULT AutomationSetScrollPercent(_In_ DOUBLE Percent) override;
            HRESULT AutomationScrollToVisualIndex(_In_ INT32 Visual, _In_ bool ForceSelection) override;
            HRESULT AutomationToggleExpanded() override;
            HRESULT AutomationTryGetSelectionPeer(_COM_Outptr_result_maybenull_ wuxap::IAutomationPeer **Peer) override;
            HRESULT AutomationTryScrollItemIntoView(_In_opt_ IInspectable *Item) override;
            HRESULT AutomationRealizeItem(_In_ UINT32 Index) override;
            bool AutomationIsCollapsed() const override { return m_Mode == ColumnMode::Collapsed; }
            INT32 AutomationItemCount() const override { return m_ItemCount; }
            HRESULT AutomationItemIndex(_In_ INT32 Visual, _Out_ UINT32 *Index);

        private:
            HRESULT IsSetupForAutomation(_Out_ bool *Ready);
            HRESULT AutomationGetSelectedItem(_Out_ LoopingSelectorItem **Item);
            HRESULT AutomationRaiseExpandCollapse();
            HRESULT AutomationRaiseSelectionChanged();
            HRESULT AutomationRaiseStructureChanged();
            HRESULT AutomationScrollBy(_In_ INT32 Rows);
            HRESULT TakeAutomationItem(_In_ UINT32 Index, _Out_ rt::ComPtr<wuxcp::ILoopingSelectorItem> &Item);

            HRESULT GetInt32(_In_ wux::IDependencyProperty *Property, _Out_ INT32 *Value);
            HRESULT SetInt32(_In_ wux::IDependencyProperty *Property, _In_ INT32 Value);

            void DetachTemplateParts();
            HRESULT ArrangeColumn(_In_ wf::Size FinalSize, _Out_ wf::Size *Result);

            HRESULT IsTemplateAndItemsAttached(_Out_ bool *Attached);
            HRESULT MeasureExtent();
            HRESULT GetAddLimits(_Out_ INT32 *Lowest, _Out_ INT32 *Highest);
            HRESULT Balance(_In_ bool Snap);
            HRESULT EnsureSetup();
            HRESULT Normalize();
            HRESULT SizePanel();
            HRESULT ClearAllItems();
            HRESULT VisualIndexToItemIndex(_In_ INT32 Visual, _Out_ UINT32 *Index);
            HRESULT GetPanelChildren(_Out_ rt::ComPtr<wfc::IVector<wux::UIElement *>> &Children);
            HRESULT CreateItem(_Out_ rt::ComPtr<wuxcp::ILoopingSelectorItem> &Item);
            HRESULT RealizeItem(_In_ INT32 Visual, _Out_ rt::ComPtr<wuxcp::ILoopingSelectorItem> &Result);
            HRESULT RecycleItem(_In_ const rt::ComPtr<wuxcp::ILoopingSelectorItem> &Item);
            HRESULT SetPosition(_In_ wuxcp::ILoopingSelectorItem *Item, _In_ DOUBLE Top);
            HRESULT ShiftChildren(_In_ DOUBLE Shift);
            HRESULT Add(_In_ ColumnEnd End);
            HRESULT Trim(_In_ ColumnEnd End);
            HRESULT SetScrollPosition(_In_ DOUBLE Offset, _In_ bool Animate);
            HRESULT SetSelectedIndex(_In_ INT32 Previous, _In_ INT32 Current);
            HRESULT UpdateSelectedItem(_In_ bool ForceSelection);
            HRESULT UpdateVisualSelectedItem(_In_ INT32 Previous, _In_ INT32 Current);
            HRESULT TransitionItemsState(_In_ ColumnMode Mode);
            HRESULT GoToCollapsedStateIfSupported();
            HRESULT RaiseSelectionChanged(_In_opt_ IInspectable *Removed, _In_opt_ IInspectable *Added);
            HRESULT HasFocus(_Out_ bool *Focused);
            HRESULT IsAscendantOfTarget(_In_ wux::IDependencyObject *Target, _Out_ bool *Found);
            HRESULT FocusIfUnfocused();
            HRESULT RequestSound();
            HRESULT SelectNextItem();
            HRESULT SelectPreviousItem();
            HRESULT ScrollHalfPage(_In_ DOUBLE Direction);
            HRESULT ScrollToVisualRow(_In_ INT32 Rows);

            HRESULT OnPressed(_In_ wuxi::IPointerRoutedEventArgs *Args);
            HRESULT OnGotFocus();
            HRESULT OnLostFocus();
            HRESULT OnSelfPointerEntered(_In_ wuxi::IPointerRoutedEventArgs *Args);
            HRESULT OnSelfPointerExited();
            HRESULT OnItemTapped(_In_ IInspectable *Sender);
            HRESULT OnViewChanged(_In_ wuxc::IScrollViewerViewChangedEventArgs *Args);
            HRESULT OnViewChanging();

            LoopingSelectorItem *
            ItemAt(
                _In_ INT32 Visual) const noexcept
            {
                const INT64 Offset = static_cast<INT64>(Visual) - m_FirstIndex;
                if (Offset < 0 || Offset >= static_cast<INT64>(m_Realized.size()))
                    return nullptr;
                return ItemFrom(m_Realized[static_cast<size_t>(Offset)].Get());
            }

            /* Template parts */
            rt::ComPtr<wuxcp::ILoopingSelectorPanel> m_Panel;
            rt::ComPtr<wuxc::IScrollViewer> m_Viewer;
            rt::ComPtr<wuxc::IScrollViewer2> m_Viewer2;
            rt::ComPtr<wuxcp::IButtonBase> m_UpButton;
            rt::ComPtr<wuxcp::IButtonBase> m_DownButton;
            rt::ComPtr<wuxc::ICanvasStatics> m_Canvas;
            rt::ComPtr<wuxc::IScrollViewerPrivate> m_ViewerPrivate;

            /* Rows on the panel, topmost first, and rows waiting for reuse */
            ItemList m_Realized;
            std::vector<rt::ComPtr<wuxcp::ILoopingSelectorItem>> m_Recycled;

            /* Rows realized off the panel for automation clients, by item index */
            std::map<UINT32, rt::ComPtr<wuxcp::ILoopingSelectorItem>> m_AutomationItems;
            rt::ComPtr<IWeakReference> m_Peer;
            rt::ComPtr<IInspectable> m_LastScrollPercent;

            /* Viewport and realized range in panel coordinates */
            DOUBLE m_ViewTop = 0.0;
            DOUBLE m_ViewBottom = 0.0;
            DOUBLE m_RealizedTop = 0.0;
            DOUBLE m_RealizedBottom = 0.0;

            /* Row metrics and the panel */
            DOUBLE m_RowSpacing = 0.0;
            DOUBLE m_RowHeight = 0.0;
            DOUBLE m_RowWidth = 0.0;
            DOUBLE m_ArrangeWidth = 0.0;
            DOUBLE m_PanelHeight = 0.0;
            DOUBLE m_CenterOffset = 0.0;
            DOUBLE m_PendingScroll = -1.0;
            FLOAT m_LastArrangeHeight = 0.0f;

            /* Visual indexes count rows on the panel and wrap onto items when the column loops */
            INT32 m_FirstIndex = -1;
            INT32 m_LastIndex = -1;
            INT32 m_SelectedVisual = -1;
            INT32 m_ItemCount = 0;
            ColumnMode m_Mode = ColumnMode::Collapsed;

            bool m_HasFocus = false;
            bool m_MetricsReady = false;
            bool m_NeedsCentering = true;
            bool m_Arranged = false;
            bool m_SkipBalance = false;
            bool m_BalanceDeferred = false;
            bool m_ScrollingInternally = false;
            bool m_Arranging = false;
            bool m_UpdatingSelection = false;

            /* Set by an automation scroll into view; the selection waits for the final view change */
            bool m_DeferSelection = false;

            rt::EventSource<wuxc::ISelectionChangedEventHandler> m_SelectionChanged{ rt::EventWrap::Direct };

            EventRegistrationToken m_PressedToken{};
            EventRegistrationToken m_LostFocusToken{};
            EventRegistrationToken m_GotFocusToken{};
            EventRegistrationToken m_EnteredToken{};
            EventRegistrationToken m_ExitedToken{};
            EventRegistrationToken m_ViewChangedToken{};
            EventRegistrationToken m_ViewChangingToken{};
            EventRegistrationToken m_UpToken{};
            EventRegistrationToken m_DownToken{};
        };

        LoopingSelector::~LoopingSelector()
        {
            DetachTemplateParts();

            if (auto Element = Base<wux::IUIElement>())
            {
                Element->remove_PointerPressed(m_PressedToken);
                Element->remove_LostFocus(m_LostFocusToken);
                Element->remove_GotFocus(m_GotFocusToken);
                Element->remove_PointerEntered(m_EnteredToken);
                Element->remove_PointerExited(m_ExitedToken);
            }

            /* Rows may outlive the column inside the visual tree; their tap handlers point back here */
            auto Unhook = [](const rt::ComPtr<wuxcp::ILoopingSelectorItem> &Item) {
                if (auto Element = Item.TryAs<wux::IUIElement>())
                    Element->remove_Tapped(ItemFrom(Item.Get())->TapToken());
            };
            for (const auto &Item : m_Realized)
                Unhook(Item);
            for (const auto &Item : m_Recycled)
                Unhook(Item);
        }

        HRESULT
        LoopingSelector::Initialize()
        {
            HRESULT Status = EnsureSelectorProperties();
            if (FAILED(Status))
                return Status;

            Status = ComposeBase<wuxc::IControlFactory, wuxc::IControl>(L"Windows.UI.Xaml.Controls.Control");
            if (FAILED(Status))
                return Status;

            auto Protected = Base<wuxc::IControlProtected>();
            auto Element = Base<wux::IUIElement>();
            if (!Protected || !Element)
                return E_NOINTERFACE;
            Status = SetDefaultStyleKey(Protected.Get(), SelectorClassName);
            if (FAILED(Status))
                return Status;

            auto Pressed = MakeCallback<wuxi::IPointerEventHandler>([this](IInspectable *, wuxi::IPointerRoutedEventArgs *Args) -> HRESULT {
                return OnPressed(Args);
            });
            auto LostFocus = MakeCallback<wux::IRoutedEventHandler>([this](IInspectable *, wux::IRoutedEventArgs *) -> HRESULT {
                return OnLostFocus();
            });
            auto GotFocus = MakeCallback<wux::IRoutedEventHandler>([this](IInspectable *, wux::IRoutedEventArgs *) -> HRESULT {
                return OnGotFocus();
            });
            auto Entered = MakeCallback<wuxi::IPointerEventHandler>([this](IInspectable *, wuxi::IPointerRoutedEventArgs *Args) -> HRESULT {
                return OnSelfPointerEntered(Args);
            });
            auto Exited = MakeCallback<wuxi::IPointerEventHandler>([this](IInspectable *, wuxi::IPointerRoutedEventArgs *) -> HRESULT {
                return OnSelfPointerExited();
            });
            if (!Pressed || !LostFocus || !GotFocus || !Entered || !Exited)
                return E_OUTOFMEMORY;

            Status = Element->add_PointerPressed(Pressed.Get(), &m_PressedToken);
            if (SUCCEEDED(Status))
                Status = Element->add_LostFocus(LostFocus.Get(), &m_LostFocusToken);
            if (SUCCEEDED(Status))
                Status = Element->add_GotFocus(GotFocus.Get(), &m_GotFocusToken);
            if (SUCCEEDED(Status))
                Status = Element->add_PointerEntered(Entered.Get(), &m_EnteredToken);
            if (SUCCEEDED(Status))
                Status = Element->add_PointerExited(Exited.Get(), &m_ExitedToken);
            if (SUCCEEDED(Status))
                Status = GetStatics(L"Windows.UI.Xaml.Controls.Canvas", m_Canvas);
            if (FAILED(Status))
                return Status;

            m_Mode = ColumnMode::Idle;
            return S_OK;
        }

        HRESULT
        LoopingSelector::GetInt32(
            _In_ wux::IDependencyProperty *Property,
            _Out_ INT32 *Value)
        {
            if (!Value)
                return E_POINTER;
            *Value = 0;

            rt::ComPtr<IInspectable> Boxed;
            const HRESULT Status = GetPropertyValue(Outer(), Property, Boxed.Put());
            return FAILED(Status) ? Status : UnboxInt32(Boxed.Get(), Value);
        }

        HRESULT
        LoopingSelector::SetInt32(
            _In_ wux::IDependencyProperty *Property,
            _In_ INT32 Value)
        {
            rt::ComPtr<IInspectable> Boxed;
            const HRESULT Status = BoxInt32(Value, Boxed.Put());
            return FAILED(Status) ? Status : SetPropertyValue(Outer(), Property, Boxed.Get());
        }

        void
        LoopingSelector::DetachTemplateParts()
        {
            if (m_Viewer)
                m_Viewer->remove_ViewChanged(m_ViewChangedToken);
            if (m_UpButton)
                m_UpButton->remove_Click(m_UpToken);
            if (m_DownButton)
                m_DownButton->remove_Click(m_DownToken);
            if (m_Viewer2)
                m_Viewer2->remove_ViewChanging(m_ViewChangingToken);

            m_Viewer.Reset();
            m_Viewer2.Reset();
            m_ViewerPrivate.Reset();
            m_Panel.Reset();
            m_UpButton.Reset();
            m_DownButton.Reset();
        }

        STDMETHODIMP
        LoopingSelector::OnApplyTemplate()
        {
            DetachTemplateParts();

            auto Default = BaseElement();
            HRESULT Status = Default ? Default->OnApplyTemplate() : S_OK;
            if (FAILED(Status))
                return Status;

            auto Protected = Base<wuxc::IControlProtected>();
            if (!Protected)
                return E_NOINTERFACE;

            Status = GetTemplatePart(Protected.Get(), L"UpButton", m_UpButton);
            if (SUCCEEDED(Status))
                Status = GetTemplatePart(Protected.Get(), L"DownButton", m_DownButton);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wux::IDependencyObject> ViewerPart;
            Status = GetTemplatePart(Protected.Get(), L"ScrollViewer", ViewerPart);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wuxc::IContentControl> ViewerContent;
            if (ViewerPart)
            {
                m_Viewer = ViewerPart.TryAs<wuxc::IScrollViewer>();
                m_Viewer2 = ViewerPart.TryAs<wuxc::IScrollViewer2>();
                m_ViewerPrivate = ViewerPart.TryAs<wuxc::IScrollViewerPrivate>();
                ViewerContent = ViewerPart.TryAs<wuxc::IContentControl>();
            }

            if (ViewerContent)
            {
                rt::ComPtr<wuxcp::ILoopingSelectorPanel> Panel;
                Status = LoopingSelectorPanel::Create(nullptr, nullptr, Panel.Put());
                if (SUCCEEDED(Status))
                    Status = ViewerContent->put_Content(Panel.Get());
                if (FAILED(Status))
                    return Status;
                m_Panel = Panel;
            }

            if (m_Panel)
            {
                rt::ComPtr<wux::IFrameworkElement> PanelElement;
                Status = m_Panel.As(PanelElement);
                if (SUCCEEDED(Status))
                    Status = PanelElement->put_Height(InitialPanelHeight);
                if (FAILED(Status))
                    return Status;
            }

            if (m_UpButton)
            {
                auto Clicked = MakeCallback<wux::IRoutedEventHandler>([this](IInspectable *, wux::IRoutedEventArgs *) -> HRESULT {
                    return SelectPreviousItem();
                });
                if (!Clicked)
                    return E_OUTOFMEMORY;
                Status = m_UpButton->add_Click(Clicked.Get(), &m_UpToken);
                if (FAILED(Status))
                    return Status;
            }

            if (m_DownButton)
            {
                auto Clicked = MakeCallback<wux::IRoutedEventHandler>([this](IInspectable *, wux::IRoutedEventArgs *) -> HRESULT {
                    return SelectNextItem();
                });
                if (!Clicked)
                    return E_OUTOFMEMORY;
                Status = m_DownButton->add_Click(Clicked.Get(), &m_DownToken);
                if (FAILED(Status))
                    return Status;
            }

            if (m_Viewer)
            {
                auto Changed = MakeCallback<wf::IEventHandler<wuxc::ScrollViewerViewChangedEventArgs *>>(
                    [this](IInspectable *, wuxc::IScrollViewerViewChangedEventArgs *Args) -> HRESULT {
                        return OnViewChanged(Args);
                    });
                if (!Changed)
                    return E_OUTOFMEMORY;
                Status = m_Viewer->add_ViewChanged(Changed.Get(), &m_ViewChangedToken);
                if (FAILED(Status))
                    return Status;
            }

            if (m_Viewer2)
            {
                auto Changing = MakeCallback<wf::IEventHandler<wuxc::ScrollViewerViewChangingEventArgs *>>(
                    [this](IInspectable *, wuxc::IScrollViewerViewChangingEventArgs *) -> HRESULT {
                        return OnViewChanging();
                    });
                if (!Changing)
                    return E_OUTOFMEMORY;
                Status = m_Viewer2->add_ViewChanging(Changing.Get(), &m_ViewChangingToken);
            }
            return Status;
        }

        STDMETHODIMP
        LoopingSelector::MeasureOverride(
            _In_ wf::Size Available,
            _Out_ wf::Size *Result)
        {
            auto Default = BaseElement();
            if (!Default)
                return E_NOINTERFACE;
            HRESULT Status = Default->MeasureOverride(Available, Result);
            if (FAILED(Status))
                return Status;

            INT32 Width = 0;
            Status = get_ItemWidth(&Width);
            if (FAILED(Status))
                return Status;

            if (Width != 0 || Available.Width == std::numeric_limits<FLOAT>::infinity())
                Result->Width = static_cast<FLOAT>(Width * ScalingFactor());
            else
                Result->Width = Available.Width;
            return S_OK;
        }

        STDMETHODIMP
        LoopingSelector::ArrangeOverride(
            _In_ wf::Size FinalSize,
            _Out_ wf::Size *Result)
        {
            m_Arranging = true;
            const HRESULT Status = ArrangeColumn(FinalSize, Result);
            m_LastArrangeHeight = FinalSize.Height;
            m_Arranging = false;
            return Status;
        }

        HRESULT
        LoopingSelector::ArrangeColumn(
            _In_ wf::Size FinalSize,
            _Out_ wf::Size *Result)
        {
            INT32 Width = 0;
            HRESULT Status = get_ItemWidth(&Width);
            if (FAILED(Status))
                return Status;

            const DOUBLE Scale = ScalingFactor();
            FLOAT ColumnWidth = FinalSize.Width;
            if (Width != 0)
            {
                ColumnWidth = static_cast<FLOAT>(Width * Scale);
            }
            else
            {
                const DOUBLE Logical = FinalSize.Width / Scale;
                if (m_ArrangeWidth != Logical)
                {
                    m_ArrangeWidth = Logical;
                    m_MetricsReady = false;
                }
            }

            /* A scroll the viewer refused earlier is retried once layout has run */
            bool Scrolled = false;
            if (m_PendingScroll != -1.0)
            {
                Status = SetScrollPosition(m_PendingScroll, false);
                if (FAILED(Status))
                    return Status;
                m_SkipBalance = false;
                m_PendingScroll = -1.0;
                Scrolled = true;
            }

            DOUBLE OffsetBefore = 0.0;
            if (m_Arranged && !m_NeedsCentering)
            {
                Status = m_Viewer->get_VerticalOffset(&OffsetBefore);
                if (FAILED(Status))
                    return Status;
            }

            auto Default = BaseElement();
            if (!Default)
                return E_NOINTERFACE;
            Status = Default->ArrangeOverride(FinalSize, Result);
            if (FAILED(Status))
                return Status;

            /* A new height resizes the panel around its middle, so the rows move with it */
            if (FinalSize.Height != m_LastArrangeHeight && m_Arranged && !m_NeedsCentering)
            {
                const DOUBLE PreviousPanelHeight = m_PanelHeight;
                DOUBLE OffsetAfter = 0.0;
                Status = m_Viewer->get_VerticalOffset(&OffsetAfter);
                if (SUCCEEDED(Status))
                    Status = SizePanel();
                if (FAILED(Status))
                    return Status;

                const DOUBLE Shift = (m_PanelHeight - PreviousPanelHeight) * 0.5;
                m_RealizedTop += Shift;
                m_RealizedBottom += Shift;
                Status = ShiftChildren(Shift);
                if (FAILED(Status))
                    return Status;

                if (OffsetAfter != OffsetBefore && !Scrolled)
                {
                    m_PendingScroll = OffsetBefore;
                    m_BalanceDeferred = true;
                }
            }

            if (m_BalanceDeferred && m_Arranged)
            {
                m_BalanceDeferred = false;
            }
            else
            {
                m_Arranged = true;
                Status = Balance(false);
                if (FAILED(Status))
                    return Status;
            }

            if (Result)
                Result->Width = ColumnWidth;
            return S_OK;
        }

        HRESULT
        LoopingSelector::IsTemplateAndItemsAttached(
            _Out_ bool *Attached)
        {
            *Attached = false;
            if (!m_Viewer2 || !m_Viewer || !m_Panel)
                return S_OK;

            rt::ComPtr<wfc::IVector<IInspectable *>> Items;
            HRESULT Status = get_Items(Items.Put());
            if (FAILED(Status) || !Items)
                return Status;

            UINT32 Count = 0;
            Status = Items->get_Size(&Count);
            if (FAILED(Status))
                return Status;

            m_ItemCount = static_cast<INT32>(Count);
            *Attached = Count != 0;
            return S_OK;
        }

        HRESULT
        LoopingSelector::MeasureExtent()
        {
            DOUBLE Viewport = 0.0;
            DOUBLE Offset = 0.0;
            HRESULT Status = m_Viewer->get_ViewportHeight(&Viewport);
            if (SUCCEEDED(Status))
                Status = m_Viewer->get_VerticalOffset(&Offset);
            if (FAILED(Status))
                return Status;

            m_ViewTop = Offset;
            m_ViewBottom = Offset + Viewport;
            return S_OK;
        }

        HRESULT
        LoopingSelector::GetAddLimits(
            _Out_ INT32 *Lowest,
            _Out_ INT32 *Highest)
        {
            *Lowest = 0;
            *Highest = 0;

            boolean Loop = FALSE;
            const HRESULT Status = get_ShouldLoop(&Loop);
            if (FAILED(Status))
                return Status;

            if (Loop)
            {
                *Lowest = INT32_MIN;
                *Highest = INT32_MAX;
            }
            else
            {
                *Highest = m_ItemCount - 1;
            }
            return S_OK;
        }

        /* Realizes rows over the viewport and half a viewport on either side, and recycles the rest */
        HRESULT
        LoopingSelector::Balance(
            _In_ bool Snap)
        {
            bool Attached = false;
            HRESULT Status = IsTemplateAndItemsAttached(&Attached);
            if (FAILED(Status) || !Attached)
                return Status;

            if (m_SkipBalance)
            {
                m_SkipBalance = false;
                return S_OK;
            }

            Status = MeasureExtent();
            if (FAILED(Status))
                return Status;
            if (m_ViewBottom - m_ViewTop > MaximumExtent)
            {
                m_BalanceDeferred = false;
                return S_OK;
            }

            Status = EnsureSetup();
            if (FAILED(Status))
                return Status;
            if (!m_MetricsReady || m_NeedsCentering)
                return S_OK;

            INT32 Lowest = 0;
            INT32 Highest = 0;
            Status = GetAddLimits(&Lowest, &Highest);
            if (SUCCEEDED(Status) && Snap)
                Status = Normalize();
            if (FAILED(Status))
                return Status;

            const DOUBLE Margin = (m_ViewBottom - m_ViewTop) * 0.5;
            const DOUBLE Upper = m_ViewTop - Margin;
            const DOUBLE Lower = m_ViewBottom + Margin;

            /* Rows trimmed off the top are not counted as a structure change; the others are */
            bool Changed = false;
            while (!m_Realized.empty() && m_RealizedTop < Upper + 1.0 - m_RowSpacing)
            {
                Status = Trim(ColumnEnd::Top);
                if (FAILED(Status))
                    return Status;
            }
            while (!m_Realized.empty() && m_RealizedBottom > Lower - 1.0 + m_RowSpacing)
            {
                Status = Trim(ColumnEnd::Bottom);
                if (FAILED(Status))
                    return Status;
                Changed = true;
            }
            while (m_RealizedTop > Upper && m_FirstIndex > Lowest)
            {
                Status = Add(ColumnEnd::Top);
                if (FAILED(Status))
                    return Status;
                Changed = true;
            }
            while (Lower > m_RealizedBottom && m_LastIndex < Highest)
            {
                Status = Add(ColumnEnd::Bottom);
                if (FAILED(Status))
                    return Status;
                Changed = true;
            }

            if (Changed)
            {
                Status = AutomationRaiseStructureChanged();
                if (FAILED(Status))
                    return Status;
            }

            if (Snap || m_Mode == ColumnMode::Idle || m_Mode == ColumnMode::Collapsed)
                return UpdateSelectedItem(false);
            return S_OK;
        }

        /* Takes the row metrics, then places the selected row in the middle of the viewport */
        HRESULT
        LoopingSelector::EnsureSetup()
        {
            INT32 Selected = 0;
            HRESULT Status = get_SelectedIndex(&Selected);
            if (FAILED(Status))
                return Status;

            if (!m_MetricsReady)
            {
                INT32 Height = 0;
                INT32 Width = 0;
                Status = get_ItemHeight(&Height);
                if (FAILED(Status))
                    return Status;
                m_RowHeight = Height;
                m_RowSpacing = Height * ScalingFactor();

                Status = get_ItemWidth(&Width);
                if (FAILED(Status))
                    return Status;
                m_RowWidth = Width ? static_cast<DOUBLE>(Width) : m_ArrangeWidth;

                Status = ClearAllItems();
                if (SUCCEEDED(Status))
                    Status = SizePanel();
                if (FAILED(Status))
                    return Status;
                m_MetricsReady = true;
            }

            if (!m_Arranged || !m_NeedsCentering)
                return S_OK;

            boolean Loop = FALSE;
            DOUBLE Viewport = 0.0;
            DOUBLE Offset = 0.0;
            Status = get_ShouldLoop(&Loop);
            if (SUCCEEDED(Status))
                Status = m_Viewer->get_ViewportHeight(&Viewport);
            if (SUCCEEDED(Status))
                Status = m_Viewer->get_VerticalOffset(&Offset);
            if (FAILED(Status))
                return Status;

            static_cast<LoopingSelectorPanel *>(m_Panel.Get())->SetSnapPoints(0.0, m_RowSpacing);

            const DOUBLE HalfRow = m_RowSpacing * 0.5;
            DOUBLE Start = 0.0;
            DOUBLE Target = 0.0;
            if (Loop)
            {
                Start = m_PanelHeight * 0.5;
                m_CenterOffset = Start - Viewport * 0.5 + HalfRow;
                Target = m_CenterOffset;
            }
            else
            {
                const DOUBLE ListTop = (m_PanelHeight - static_cast<UINT32>(m_ItemCount) * m_RowSpacing) * 0.5;
                const DOUBLE SelectedOffset = Selected * m_RowSpacing;
                m_CenterOffset = ListTop - Viewport * 0.5 + HalfRow;
                Start = SelectedOffset + ListTop;
                Target = SelectedOffset + m_CenterOffset;
            }

            m_RealizedTop = Start;
            m_RealizedBottom = Start;
            m_FirstIndex = Selected;
            m_LastIndex = Selected - 1;

            if (std::fabs(Offset - Target) > 1.0)
            {
                Status = SetScrollPosition(Target, false);
                if (FAILED(Status))
                    return Status;
                m_SkipBalance = true;
                m_ViewTop += Target - Offset;
                m_ViewBottom += Target - Offset;
            }
            m_NeedsCentering = false;
            return S_OK;
        }

        /* Moves a looping column back to its center when it rests a whole number of rows away */
        HRESULT
        LoopingSelector::Normalize()
        {
            boolean Loop = FALSE;
            HRESULT Status = get_ShouldLoop(&Loop);
            if (FAILED(Status) || !Loop)
                return Status;
            if (std::fabs(m_ViewTop - m_CenterOffset) <= RecenterDistance)
                return S_OK;

            const DOUBLE Shift = m_CenterOffset - m_ViewTop;
            const DOUBLE Rows = Shift / m_RowSpacing;
            if (std::fabs(Rows - std::floor(Rows)) >= 0.001)
                return S_OK;

            m_RealizedTop += Shift;
            m_RealizedBottom += Shift;
            m_ViewTop += Shift;
            m_ViewBottom += Shift;

            Status = ShiftChildren(Shift);
            if (SUCCEEDED(Status))
                Status = SetScrollPosition(m_CenterOffset, false);
            if (SUCCEEDED(Status))
                m_SkipBalance = true;
            return Status;
        }

        HRESULT
        LoopingSelector::SizePanel()
        {
            boolean Loop = FALSE;
            HRESULT Status = get_ShouldLoop(&Loop);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wux::IFrameworkElement> PanelElement;
            Status = m_Panel.As(PanelElement);
            if (FAILED(Status))
                return Status;

            DOUBLE Viewport = 0.0;
            Status = m_Viewer->get_ViewportHeight(&Viewport);
            if (FAILED(Status))
                return Status;

            if (Loop)
                m_PanelHeight = m_RowSpacing * LoopingRows + Viewport;
            else
                m_PanelHeight = static_cast<UINT32>(m_ItemCount - 1) * m_RowSpacing + Viewport + 1.0;
            return PanelElement->put_Height(m_PanelHeight);
        }

        HRESULT
        LoopingSelector::ClearAllItems()
        {
            HRESULT Status = S_OK;

            /* Bottom row first, so the top row is the next one reused */
            while (!m_Realized.empty())
            {
                Status = RecycleItem(m_Realized.back());
                if (FAILED(Status))
                    return Status;
                m_Realized.pop_back();
                m_RealizedBottom -= m_RowSpacing;
                m_LastIndex--;
            }
            m_AutomationItems.clear();

            rt::ComPtr<wfc::IVector<IInspectable *>> Items;
            Status = get_Items(Items.Put());
            if (FAILED(Status) || !Items)
                return Status;

            UINT32 Count = 0;
            Status = Items->get_Size(&Count);
            if (FAILED(Status))
                return Status;

            m_ItemCount = static_cast<INT32>(Count);
            if (m_ItemCount == 0)
                return S_OK;

            const INT32 Wrapped = WrapIndex(m_SelectedVisual, m_ItemCount);
            const INT32 Shift = m_SelectedVisual - Wrapped;
            m_SelectedVisual = Wrapped;
            m_FirstIndex -= Shift;
            m_LastIndex -= Shift;
            return S_OK;
        }

        HRESULT
        LoopingSelector::VisualIndexToItemIndex(
            _In_ INT32 Visual,
            _Out_ UINT32 *Index)
        {
            *Index = 0;

            rt::ComPtr<wfc::IVector<IInspectable *>> Items;
            HRESULT Status = get_Items(Items.Put());
            if (FAILED(Status))
                return Status;
            if (!Items)
                return E_UNEXPECTED;

            UINT32 Count = 0;
            Status = Items->get_Size(&Count);
            if (FAILED(Status))
                return Status;
            if (Count == 0)
                return E_UNEXPECTED;

            *Index = static_cast<UINT32>(WrapIndex(Visual, static_cast<INT32>(Count)));
            return S_OK;
        }

        HRESULT
        LoopingSelector::GetPanelChildren(
            _Out_ rt::ComPtr<wfc::IVector<wux::UIElement *>> &Children)
        {
            Children.Reset();

            rt::ComPtr<wuxc::IPanel> Panel;
            const HRESULT Status = m_Panel.As(Panel);
            return FAILED(Status) ? Status : Panel->get_Children(Children.Put());
        }

        HRESULT
        LoopingSelector::CreateItem(
            _Out_ rt::ComPtr<wuxcp::ILoopingSelectorItem> &Item)
        {
            Item.Reset();

            auto Control = Self<wuxc::IControl>();
            if (!Control)
                return E_NOINTERFACE;

            rt::ComPtr<wfc::IVector<wux::UIElement *>> Children;
            HRESULT Status = GetPanelChildren(Children);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wuxcp::ILoopingSelectorItem> Created;
            Status = LoopingSelectorItem::Create(nullptr, nullptr, Created.Put());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wux::IUIElement> Element;
            rt::ComPtr<wuxc::IControl> ItemControl;
            rt::ComPtr<wuxc::IContentControl> Content;
            rt::ComPtr<wux::IFrameworkElement> Framework;
            Status = Created.As(Element);
            if (SUCCEEDED(Status))
                Status = Created.As(ItemControl);
            if (SUCCEEDED(Status))
                Status = Created.As(Content);
            if (SUCCEEDED(Status))
                Status = Created.As(Framework);
            if (FAILED(Status))
                return Status;

            LoopingSelectorItem *Container = ItemFrom(Created.Get());
            Container->SetParent(this);
            Status = Container->SetScalingFactor(ScalingFactor());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wux::IDataTemplate> Template;
            Status = get_ItemTemplate(Template.Put());
            if (SUCCEEDED(Status))
                Status = Content->put_ContentTemplate(Template.Get());
            if (SUCCEEDED(Status))
                Status = Framework->put_Width(m_RowWidth);
            if (SUCCEEDED(Status))
                Status = Framework->put_Height(m_RowHeight);
            if (SUCCEEDED(Status))
                Status = Children->Append(Element.Get());
            if (FAILED(Status))
                return Status;

            /* Rows line up with the column's own content alignment and padding */
            wux::HorizontalAlignment Alignment = wux::HorizontalAlignment_Left;
            wux::Thickness Padding{};
            Status = Control->get_HorizontalContentAlignment(&Alignment);
            if (SUCCEEDED(Status))
                Status = ItemControl->put_HorizontalContentAlignment(Alignment);
            if (SUCCEEDED(Status))
                Status = Control->get_Padding(&Padding);
            if (SUCCEEDED(Status))
                Status = ItemControl->put_Padding(Padding);
            if (FAILED(Status))
                return Status;

            auto Tapped = MakeCallback<wuxi::ITappedEventHandler>([this](IInspectable *Sender, wuxi::ITappedRoutedEventArgs *) -> HRESULT {
                return OnItemTapped(Sender);
            });
            if (!Tapped)
                return E_OUTOFMEMORY;
            Status = Element->add_Tapped(Tapped.Get(), &Container->TapToken());
            if (FAILED(Status))
                return Status;

            boolean Applied = FALSE;
            Status = ItemControl->ApplyTemplate(&Applied);
            if (FAILED(Status))
                return Status;

            Item = std::move(Created);
            return S_OK;
        }

        HRESULT
        LoopingSelector::RealizeItem(
            _In_ INT32 Visual,
            _Out_ rt::ComPtr<wuxcp::ILoopingSelectorItem> &Result)
        {
            Result.Reset();

            UINT32 Index = 0;
            HRESULT Status = VisualIndexToItemIndex(Visual, &Index);
            if (FAILED(Status))
                return Status;

            /* A row realized for an automation client is used first, then a recycled one */
            rt::ComPtr<wuxcp::ILoopingSelectorItem> Item;
            Status = TakeAutomationItem(Index, Item);
            if (FAILED(Status))
                return Status;
            if (!Item && !m_Recycled.empty())
            {
                Item = std::move(m_Recycled.back());
                m_Recycled.pop_back();
            }

            if (Item)
            {
                rt::ComPtr<wux::IFrameworkElement> Framework;
                Status = Item.As(Framework);
                if (SUCCEEDED(Status))
                    Status = Framework->put_Width(m_RowWidth);
            }
            else
            {
                Status = CreateItem(Item);
            }
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wfc::IVector<IInspectable *>> Items;
            Status = get_Items(Items.Put());
            if (FAILED(Status))
                return Status;
            if (!Items)
                return E_UNEXPECTED;

            rt::ComPtr<IInspectable> Data;
            rt::ComPtr<wuxc::IContentControl> Content;
            Status = Items->GetAt(Index, Data.Put());
            if (SUCCEEDED(Status))
                Status = Item.As(Content);
            if (SUCCEEDED(Status))
                Status = Content->put_Content(Data.Get());
            if (FAILED(Status))
                return Status;

            /* Narrators read the row as its place in the whole list */
            rt::ComPtr<wuxa::IAutomationPropertiesStatics3> Automation;
            rt::ComPtr<wux::IDependencyObject> Dependency;
            UINT32 Count = 0;
            Status = GetStatics(L"Windows.UI.Xaml.Automation.AutomationProperties", Automation);
            if (SUCCEEDED(Status))
                Status = Items->get_Size(&Count);
            if (SUCCEEDED(Status))
                Status = Item.As(Dependency);
            if (SUCCEEDED(Status))
                Status = Automation->SetPositionInSet(Dependency.Get(), static_cast<INT32>(Index + 1));
            if (SUCCEEDED(Status))
                Status = Automation->SetSizeOfSet(Dependency.Get(), static_cast<INT32>(Count));
            if (FAILED(Status))
                return Status;

            LoopingSelectorItem *Container = ItemFrom(Item.Get());
            Container->SetVisualIndex(Visual);
            Status = Container->SetState(m_Mode == ColumnMode::Collapsed ? ItemVisual::Normal : ItemVisual::Expanded, false);
            if (SUCCEEDED(Status))
                Status = Container->AutomationUpdatePeerIfExists(static_cast<INT32>(Index));
            if (FAILED(Status))
                return Status;

            Result = std::move(Item);
            return S_OK;
        }

        HRESULT
        LoopingSelector::RecycleItem(
            _In_ const rt::ComPtr<wuxcp::ILoopingSelectorItem> &Item)
        {
            rt::ComPtr<wux::IUIElement> Element;
            HRESULT Status = Item.As(Element);
            if (FAILED(Status))
                return Status;

            try
            {
                m_Recycled.push_back(Item);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return m_Canvas->SetLeft(Element.Get(), RecycledLeft);
        }

        HRESULT
        LoopingSelector::SetPosition(
            _In_ wuxcp::ILoopingSelectorItem *Item,
            _In_ DOUBLE Top)
        {
            rt::ComPtr<wux::IUIElement> Element;
            HRESULT Status = rt::ComPtr<wuxcp::ILoopingSelectorItem>(Item).As(Element);
            if (SUCCEEDED(Status))
                Status = m_Canvas->SetTop(Element.Get(), Top);
            if (SUCCEEDED(Status))
                Status = m_Canvas->SetLeft(Element.Get(), 0.0);
            return Status;
        }

        HRESULT
        LoopingSelector::ShiftChildren(
            _In_ DOUBLE Shift)
        {
            for (const auto &Item : m_Realized)
            {
                rt::ComPtr<wux::IUIElement> Element;
                DOUBLE Top = 0.0;
                HRESULT Status = Item.As(Element);
                if (SUCCEEDED(Status))
                    Status = m_Canvas->GetTop(Element.Get(), &Top);
                if (SUCCEEDED(Status))
                    Status = m_Canvas->SetTop(Element.Get(), Top + Shift);
                if (FAILED(Status))
                    return Status;
            }
            return S_OK;
        }

        HRESULT
        LoopingSelector::Add(
            _In_ ColumnEnd End)
        {
            rt::ComPtr<wuxcp::ILoopingSelectorItem> Item;
            const bool AtBottom = End == ColumnEnd::Bottom;
            HRESULT Status = RealizeItem(AtBottom ? m_LastIndex + 1 : m_FirstIndex - 1, Item);
            if (FAILED(Status))
                return Status;

            try
            {
                if (AtBottom)
                    m_Realized.push_back(Item);
                else
                    m_Realized.insert(m_Realized.begin(), Item);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }

            if (AtBottom)
            {
                Status = SetPosition(Item.Get(), m_RealizedBottom);
                if (FAILED(Status))
                    return Status;
                m_RealizedBottom += m_RowSpacing;
                m_LastIndex++;
            }
            else
            {
                Status = SetPosition(Item.Get(), m_RealizedTop - m_RowSpacing);
                if (FAILED(Status))
                    return Status;
                m_RealizedTop -= m_RowSpacing;
                m_FirstIndex--;
            }
            return S_OK;
        }

        HRESULT
        LoopingSelector::Trim(
            _In_ ColumnEnd End)
        {
            if (m_Realized.empty())
                return S_OK;

            rt::ComPtr<wuxcp::ILoopingSelectorItem> Item;
            if (End == ColumnEnd::Bottom)
            {
                Item = std::move(m_Realized.back());
                m_Realized.pop_back();
                m_LastIndex--;
                m_RealizedBottom -= m_RowSpacing;
            }
            else
            {
                Item = std::move(m_Realized.front());
                m_Realized.erase(m_Realized.begin());
                m_FirstIndex++;
                m_RealizedTop += m_RowSpacing;
            }
            return RecycleItem(Item);
        }

        /*
         * Scrolls the viewer so Offset is at the top. An animated scroll waits for the dispatcher;
         * a direct one the viewer cannot take yet is retried on the next arrange.
         */
        HRESULT
        LoopingSelector::SetScrollPosition(
            _In_ DOUBLE Offset,
            _In_ bool Animate)
        {
            rt::ComPtr<IInspectable> Boxed;
            rt::ComPtr<wf::IReference<DOUBLE>> Target;
            HRESULT Status = BoxDouble(Offset, Boxed.Put());
            if (SUCCEEDED(Status))
                Status = Boxed.As(Target);
            if (FAILED(Status))
                return Status;

            m_SkipBalance = true;

            if (!Animate)
            {
                boolean Moved = FALSE;
                m_ScrollingInternally = true;
                Status = m_Viewer2->ChangeViewWithOptionalAnimation(nullptr, Target.Get(), nullptr, TRUE, &Moved);
                if (FAILED(Status))
                    return Status;
                if (!Moved)
                    m_PendingScroll = Offset;
                m_ScrollingInternally = false;
                return S_OK;
            }

            rt::ComPtr<IWeakReferenceSource> WeakSource;
            rt::ComPtr<IWeakReference> Weak;
            Status = Outer()->QueryInterface(__uuidof(IWeakReferenceSource), WeakSource.PutVoid());
            if (SUCCEEDED(Status))
                Status = WeakSource->GetWeakReference(Weak.Put());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<ws::IDispatcherQueueStatics> Queues;
            rt::ComPtr<ws::IDispatcherQueue> Queue;
            Status = GetStatics(L"Windows.System.DispatcherQueue", Queues);
            if (SUCCEEDED(Status))
                Status = Queues->GetForCurrentThread(Queue.Put());
            if (FAILED(Status))
                return Status;
            if (!Queue)
                return E_UNEXPECTED;

            auto Work = MakeCallback<ws::IDispatcherQueueHandler>([Weak, Target]() -> HRESULT {
                rt::ComPtr<wuxcp::ILoopingSelector> Alive;
                const HRESULT Resolved = Weak->Resolve(__uuidof(wuxcp::ILoopingSelector), reinterpret_cast<IInspectable **>(Alive.Put()));
                if (FAILED(Resolved) || !Alive)
                    return Resolved;

                auto *Column = static_cast<LoopingSelector *>(Alive.Get());
                if (!Column->m_Viewer2)
                    return S_OK;

                boolean Moved = FALSE;
                return Column->m_Viewer2->ChangeViewWithOptionalAnimation(nullptr, Target.Get(), nullptr, FALSE, &Moved);
            });
            if (!Work)
                return E_OUTOFMEMORY;

            boolean Queued = FALSE;
            Status = Queue->TryEnqueue(Work.Get(), &Queued);
            if (FAILED(Status))
                return Status;
            return Queued ? S_OK : E_UNEXPECTED;
        }

        HRESULT
        LoopingSelector::SetSelectedIndex(
            _In_ INT32 Previous,
            _In_ INT32 Current)
        {
            bool Attached = false;
            const HRESULT Status = IsTemplateAndItemsAttached(&Attached);
            if (FAILED(Status))
                return Status;

            if (Previous == -1 || !Attached || (m_Mode != ColumnMode::Idle && m_Mode != ColumnMode::Collapsed))
                return S_OK;
            return SetScrollPosition((Current - Previous) * m_RowSpacing + m_ViewTop, false);
        }

        /* The row in the middle of the viewport is the selection */
        HRESULT
        LoopingSelector::UpdateSelectedItem(
            _In_ bool ForceSelection)
        {
            const DOUBLE Middle = (m_ViewTop + m_ViewBottom) * 0.5;
            const UINT32 Rows = static_cast<UINT32>(static_cast<INT32>(Middle - m_RealizedTop)) / static_cast<UINT32>(static_cast<INT32>(m_RowSpacing));
            const INT32 Visual = m_FirstIndex + static_cast<INT32>(Rows);

            rt::ComPtr<wfc::IVector<IInspectable *>> Items;
            UINT32 Count = 0;
            HRESULT Status = get_Items(Items.Put());
            if (FAILED(Status))
                return Status;
            if (!Items)
                return E_UNEXPECTED;
            Status = Items->get_Size(&Count);
            if (SUCCEEDED(Status))
                Status = UpdateVisualSelectedItem(m_SelectedVisual, Visual);
            if (FAILED(Status))
                return Status;

            m_SelectedVisual = Visual;
            if (m_DeferSelection && !ForceSelection)
                return S_OK;
            if (Count == 0)
                return E_UNEXPECTED;

            const INT32 Index = WrapIndex(Visual, static_cast<INT32>(Count));
            rt::ComPtr<IInspectable> Added;
            Status = Items->GetAt(static_cast<UINT32>(Index), Added.Put());
            if (FAILED(Status))
                return Status;

            m_UpdatingSelection = true;
            INT32 PreviousIndex = 0;
            rt::ComPtr<IInspectable> Removed;
            Status = get_SelectedIndex(&PreviousIndex);
            if (SUCCEEDED(Status))
                Status = put_SelectedIndex(Index);
            if (SUCCEEDED(Status))
                Status = get_SelectedItem(Removed.Put());
            if (SUCCEEDED(Status))
                Status = put_SelectedItem(Added.Get());
            if (SUCCEEDED(Status) && PreviousIndex != Index)
            {
                Status = RaiseSelectionChanged(Removed.Get(), Added.Get());
                if (SUCCEEDED(Status))
                    Status = AutomationRaiseSelectionChanged();
            }
            m_UpdatingSelection = false;
            return Status;
        }

        HRESULT
        LoopingSelector::UpdateVisualSelectedItem(
            _In_ INT32 Previous,
            _In_ INT32 Current)
        {
            if (m_Realized.empty())
                return S_OK;

            if (LoopingSelectorItem *Old = ItemAt(Previous))
            {
                const HRESULT Status = Old->SetState(m_Mode == ColumnMode::Idle ? ItemVisual::Expanded : ItemVisual::Normal, true);
                if (FAILED(Status))
                    return Status;
            }

            if (LoopingSelectorItem *New = ItemAt(Current))
                return New->SetState(ItemVisual::Selected, true);
            return S_OK;
        }

        HRESULT
        LoopingSelector::TransitionItemsState(
            _In_ ColumnMode Mode)
        {
            INT32 Visual = m_FirstIndex;
            for (const auto &Item : m_Realized)
            {
                ItemVisual Target = ItemVisual::Expanded;
                if (Mode != ColumnMode::Scrolling)
                {
                    if (Visual == m_SelectedVisual)
                        Target = ItemVisual::Selected;
                    else if (Mode != ColumnMode::Idle)
                        Target = ItemVisual::Normal;
                }

                const HRESULT Status = ItemFrom(Item.Get())->SetState(Target, true);
                if (FAILED(Status))
                    return Status;
                Visual++;
            }
            return S_OK;
        }

        /* Desktop columns never collapse to the selection alone; they return to the idle look */
        HRESULT
        LoopingSelector::GoToCollapsedStateIfSupported()
        {
            if (m_Mode == ColumnMode::Idle)
                return S_OK;

            const HRESULT Status = TransitionItemsState(ColumnMode::Idle);
            if (SUCCEEDED(Status))
                m_Mode = ColumnMode::Idle;
            return Status;
        }

        HRESULT
        LoopingSelector::RaiseSelectionChanged(
            _In_opt_ IInspectable *Removed,
            _In_opt_ IInspectable *Added)
        {
            auto RemovedList = rt::Make<ObjectVector>();
            auto AddedList = rt::Make<ObjectVector>();
            if (!RemovedList || !AddedList)
                return E_OUTOFMEMORY;

            HRESULT Status = AddedList->Append(Added);
            if (SUCCEEDED(Status))
                Status = RemovedList->Append(Removed);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wuxc::ISelectionChangedEventArgsFactory> Factory;
            Status = GetStatics(L"Windows.UI.Xaml.Controls.SelectionChangedEventArgs", Factory);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<IInspectable> Inner;
            rt::ComPtr<wuxc::ISelectionChangedEventArgs> Args;
            Status = Factory->CreateInstanceWithRemovedItemsAndAddedItems(static_cast<wfc::IVector<IInspectable *> *>(RemovedList.Get()),
                                                                         static_cast<wfc::IVector<IInspectable *> *>(AddedList.Get()),
                                                                         nullptr,
                                                                         Inner.Put(),
                                                                         Args.Put());
            if (FAILED(Status))
                return Status;

            m_SelectionChanged.Invoke(Outer(), Args.Get());
            return S_OK;
        }

        HRESULT
        LoopingSelector::HasFocus(
            _Out_ bool *Focused)
        {
            *Focused = false;

            auto Element = Self<wux::IUIElement10>();
            if (!Element)
                return E_NOINTERFACE;

            rt::ComPtr<wux::IXamlRoot> Root;
            HRESULT Status = Element->get_XamlRoot(Root.Put());
            if (FAILED(Status) || !Root)
                return Status;

            rt::ComPtr<wuxi::IFocusManagerStatics7> Focus;
            rt::ComPtr<IInspectable> FocusedObject;
            Status = GetStatics(L"Windows.UI.Xaml.Input.FocusManager", Focus);
            if (SUCCEEDED(Status))
                Status = Focus->GetFocusedElement(Root.Get(), FocusedObject.Put());
            if (FAILED(Status) || !FocusedObject)
                return Status;

            rt::ComPtr<wux::IDependencyObject> Target;
            Status = FocusedObject.As(Target);
            return FAILED(Status) ? Status : IsAscendantOfTarget(Target.Get(), Focused);
        }

        HRESULT
        LoopingSelector::IsAscendantOfTarget(
            _In_ wux::IDependencyObject *Target,
            _Out_ bool *Found)
        {
            *Found = false;

            rt::ComPtr<wuxm::IVisualTreeHelperStatics> Tree;
            HRESULT Status = GetStatics(L"Windows.UI.Xaml.Media.VisualTreeHelper", Tree);
            if (FAILED(Status))
                return Status;

            auto Column = Self<wux::IDependencyObject>();
            if (!Column)
                return E_NOINTERFACE;

            rt::ComPtr<wux::IDependencyObject> Current(Target);
            while (Current && !*Found)
            {
                if (Current.Get() == Column.Get())
                {
                    *Found = true;
                    break;
                }

                rt::ComPtr<wux::IDependencyObject> Parent;
                Status = Tree->GetParent(Current.Get(), Parent.Put());
                if (FAILED(Status))
                    return Status;
                Current = std::move(Parent);
            }
            return S_OK;
        }

        HRESULT
        LoopingSelector::FocusIfUnfocused()
        {
            auto Control = Self<wuxc::IControl>();
            if (!Control)
                return E_NOINTERFACE;

            wux::FocusState State = wux::FocusState_Unfocused;
            HRESULT Status = Control->get_FocusState(&State);
            if (FAILED(Status) || State != wux::FocusState_Unfocused)
                return Status;

            boolean Moved = FALSE;
            return Control->Focus(wux::FocusState_Programmatic, &Moved);
        }

        HRESULT
        LoopingSelector::RequestSound()
        {
            auto Dependency = Self<wux::IDependencyObject>();
            return Dependency ? RequestInteractionSound(FocusSound, Dependency.Get()) : E_NOINTERFACE;
        }

        HRESULT
        LoopingSelector::SelectNextItem()
        {
            boolean Loop = FALSE;
            INT32 Selected = 0;
            HRESULT Status = get_ShouldLoop(&Loop);
            if (SUCCEEDED(Status))
                Status = get_SelectedIndex(&Selected);
            if (FAILED(Status))
                return Status;

            if (Selected >= m_ItemCount - 1 && !Loop)
                return S_OK;
            Status = SetScrollPosition(m_ViewTop + m_RowSpacing, true);
            return FAILED(Status) ? Status : RequestSound();
        }

        HRESULT
        LoopingSelector::SelectPreviousItem()
        {
            boolean Loop = FALSE;
            INT32 Selected = 0;
            HRESULT Status = get_ShouldLoop(&Loop);
            if (SUCCEEDED(Status))
                Status = get_SelectedIndex(&Selected);
            if (FAILED(Status))
                return Status;

            if (Selected <= 0 && !Loop)
                return S_OK;
            Status = SetScrollPosition(m_ViewTop - m_RowSpacing, true);
            return FAILED(Status) ? Status : RequestSound();
        }

        HRESULT
        LoopingSelector::ScrollHalfPage(
            _In_ DOUBLE Direction)
        {
            const HRESULT Status = SetScrollPosition(m_ViewTop + (m_ViewBottom - m_ViewTop) * Direction * 0.5, true);
            return FAILED(Status) ? Status : RequestSound();
        }

        /* Home and End jump straight to a row, Rows away from the selected one */
        HRESULT
        LoopingSelector::ScrollToVisualRow(
            _In_ INT32 Rows)
        {
            HRESULT Status = SetScrollPosition(Rows * m_RowSpacing + m_ViewTop, false);
            if (SUCCEEDED(Status))
                Status = Balance(true);
            return FAILED(Status) ? Status : RequestSound();
        }

        STDMETHODIMP
        LoopingSelector::OnKeyDown(
            _In_ wuxi::IKeyRoutedEventArgs *Args)
        {
            if (!Args)
                return E_POINTER;

            boolean Handled = FALSE;
            HRESULT Status = Args->get_Handled(&Handled);
            if (FAILED(Status) || Handled)
                return Status;

            ws::VirtualKey Key = ws::VirtualKey_None;
            UINT32 Modifiers = 0;
            Status = Args->get_Key(&Key);
            if (SUCCEEDED(Status))
                Status = GetKeyboardModifiers(&Modifiers);
            if (FAILED(Status) || (Modifiers & ws::VirtualKeyModifiers_Menu))
                return Status;

            bool Consumed = true;
            switch (Key)
            {
                case ws::VirtualKey_PageUp:
                case ws::VirtualKey_GamepadLeftTrigger:
                    Status = ScrollHalfPage(-1.0);
                    break;
                case ws::VirtualKey_PageDown:
                case ws::VirtualKey_GamepadRightTrigger:
                    Status = ScrollHalfPage(1.0);
                    break;
                case ws::VirtualKey_End:
                    Status = ScrollToVisualRow(m_ItemCount - m_SelectedVisual - 1);
                    break;
                case ws::VirtualKey_Home:
                    Status = ScrollToVisualRow(-m_SelectedVisual);
                    break;
                case ws::VirtualKey_Up:
                    Status = SelectPreviousItem();
                    break;
                case ws::VirtualKey_Down:
                    Status = SelectNextItem();
                    break;
                default:
                    Consumed = false;
                    break;
            }
            if (FAILED(Status))
                return Status;
            return Args->put_Handled(Consumed);
        }

        HRESULT
        LoopingSelector::OnPropertyChanged(
            _In_ wux::IDependencyPropertyChangedEventArgs *Args)
        {
            rt::ComPtr<wux::IDependencyProperty> Property;
            HRESULT Status = Args->get_Property(Property.Put());
            if (FAILED(Status))
                return Status;

            if (Property.Get() == ItemsProperty.Get())
            {
                Status = ClearAllItems();
                if (SUCCEEDED(Status))
                    Status = Balance(false);
                if (FAILED(Status))
                    return Status;

                /* Data peers of the old items go with them */
                if (m_Peer)
                {
                    rt::ComPtr<wuxap::ILoopingSelectorAutomationPeer> Peer;
                    Status = m_Peer->Resolve(__uuidof(wuxap::ILoopingSelectorAutomationPeer), reinterpret_cast<IInspectable **>(Peer.Put()));
                    if (SUCCEEDED(Status) && Peer)
                        Status = ClearLoopingSelectorPeerMap(Peer.Get());
                    if (FAILED(Status))
                        return Status;
                }
                return AutomationRaiseSelectionChanged();
            }

            if (Property.Get() == ShouldLoopProperty.Get())
            {
                Status = ClearAllItems();
                if (FAILED(Status))
                    return Status;
                m_MetricsReady = false;
                m_NeedsCentering = true;
                return Balance(false);
            }

            if (Property.Get() == SelectedIndexProperty.Get() && !m_UpdatingSelection)
            {
                rt::ComPtr<IInspectable> NewBoxed;
                rt::ComPtr<IInspectable> OldBoxed;
                INT32 Current = 0;
                INT32 Previous = 0;
                Status = Args->get_NewValue(NewBoxed.Put());
                if (SUCCEEDED(Status))
                    Status = UnboxInt32(NewBoxed.Get(), &Current);
                if (SUCCEEDED(Status))
                    Status = Args->get_OldValue(OldBoxed.Put());
                if (SUCCEEDED(Status))
                    Status = UnboxInt32(OldBoxed.Get(), &Previous);
                if (SUCCEEDED(Status))
                    Status = SetSelectedIndex(Previous, Current);
                return FAILED(Status) ? Status : Balance(false);
            }
            return S_OK;
        }

        HRESULT
        LoopingSelector::OnPressed(
            _In_ wuxi::IPointerRoutedEventArgs *Args)
        {
            if (m_Mode == ColumnMode::Pending)
                m_Mode = ColumnMode::Scrolling;
            return Args->put_Handled(TRUE);
        }

        HRESULT
        LoopingSelector::OnGotFocus()
        {
            bool Focused = false;
            const HRESULT Status = HasFocus(&Focused);
            if (SUCCEEDED(Status) && Focused)
                m_HasFocus = true;
            return Status;
        }

        HRESULT
        LoopingSelector::OnLostFocus()
        {
            bool Focused = false;
            const HRESULT Status = HasFocus(&Focused);
            if (FAILED(Status) || Focused || !m_HasFocus)
                return Status;

            m_HasFocus = false;
            if (m_Mode == ColumnMode::Scrolling)
            {
                m_Mode = ColumnMode::Pending;
                return S_OK;
            }
            return GoToCollapsedStateIfSupported();
        }

        HRESULT
        LoopingSelector::OnSelfPointerEntered(
            _In_ wuxi::IPointerRoutedEventArgs *Args)
        {
            wdi::PointerDeviceType Type = wdi::PointerDeviceType_Touch;
            const HRESULT Status = GetPointerDeviceType(Args, &Type);
            if (FAILED(Status) || Type == wdi::PointerDeviceType_Touch)
                return Status;

            auto Control = Self<wuxc::IControl>();
            return Control ? GoToVisualState(Control.Get(), L"PointerOver", false) : E_NOINTERFACE;
        }

        HRESULT
        LoopingSelector::OnSelfPointerExited()
        {
            auto Control = Self<wuxc::IControl>();
            if (!Control)
                return E_NOINTERFACE;

            const HRESULT Status = GoToVisualState(Control.Get(), L"Normal", false);
            return FAILED(Status) ? Status : TransitionItemsState(m_Mode);
        }

        /*
         * A tap on a collapsed column only expands it. On an expanded column, tapping the selected
         * row settles it and any other row scrolls into the middle.
         */
        HRESULT
        LoopingSelector::OnItemTapped(
            _In_ IInspectable *Sender)
        {
            HRESULT Status = S_OK;
            if (m_Mode != ColumnMode::Idle)
            {
                if (m_Mode != ColumnMode::Collapsed)
                    return S_OK;

                Status = FocusIfUnfocused();
                if (SUCCEEDED(Status))
                    Status = TransitionItemsState(ColumnMode::Idle);
                if (FAILED(Status))
                    return Status;
                m_Mode = ColumnMode::Idle;
                return AutomationRaiseExpandCollapse();
            }

            rt::ComPtr<wuxcp::ILoopingSelectorItem> Tapped;
            Status = Sender->QueryInterface(__uuidof(wuxcp::ILoopingSelectorItem), Tapped.PutVoid());
            if (FAILED(Status))
                return Status;

            const INT32 Visual = ItemFrom(Tapped.Get())->VisualIndex();
            UINT32 Index = 0;
            INT32 Selected = 0;
            Status = VisualIndexToItemIndex(Visual, &Index);
            if (SUCCEEDED(Status))
                Status = get_SelectedIndex(&Selected);
            if (FAILED(Status))
                return Status;

            if (Index == static_cast<UINT32>(Selected))
                return GoToCollapsedStateIfSupported();
            return SetScrollPosition((Visual - m_SelectedVisual) * m_RowSpacing + m_ViewTop, true);
        }

        HRESULT
        LoopingSelector::OnViewChanged(
            _In_ wuxc::IScrollViewerViewChangedEventArgs *Args)
        {
            boolean Intermediate = FALSE;
            Args->get_IsIntermediate(&Intermediate);
            if (Intermediate || m_ScrollingInternally || m_Arranging)
                return S_OK;

            HRESULT Status = Balance(true);
            if (FAILED(Status))
                return Status;

            /* A scroll ends idle; one the column lost focus during collapses if it can */
            if (m_Mode == ColumnMode::Scrolling)
            {
                Status = TransitionItemsState(ColumnMode::Idle);
                if (FAILED(Status))
                    return Status;
                m_Mode = ColumnMode::Idle;
            }
            else if (m_Mode == ColumnMode::Pending)
            {
                Status = GoToCollapsedStateIfSupported();
                if (FAILED(Status))
                    return Status;
            }
            m_DeferSelection = false;
            return S_OK;
        }

        HRESULT
        LoopingSelector::OnViewChanging()
        {
            if (m_ScrollingInternally || m_Arranging)
                return S_OK;

            HRESULT Status = Balance(false);
            if (SUCCEEDED(Status) && m_Mode != ColumnMode::Pending && !m_HasFocus)
                Status = FocusIfUnfocused();
            if (FAILED(Status))
                return Status;

            if (m_Mode == ColumnMode::Idle || m_Mode == ColumnMode::Collapsed)
            {
                Status = TransitionItemsState(ColumnMode::Scrolling);
                if (FAILED(Status))
                    return Status;
                m_Mode = ColumnMode::Scrolling;
                Status = AutomationRaiseExpandCollapse();
            }
            return Status;
        }

        HRESULT
        LoopingSelectorItem::AutomationGetIsSelected(
            _Out_ boolean *Selected)
        {
            *Selected = FALSE;
            if (!m_Parent)
                return E_UNEXPECTED;

            LoopingSelector *Parent = static_cast<LoopingSelector *>(m_Parent);
            INT32 SelectedIndex = 0;
            UINT32 Index = 0;
            HRESULT Status = Parent->get_SelectedIndex(&SelectedIndex);
            if (SUCCEEDED(Status))
                Status = Parent->AutomationItemIndex(m_VisualIndex, &Index);
            if (FAILED(Status))
                return Status;

            *Selected = static_cast<UINT32>(SelectedIndex) == Index;
            return S_OK;
        }

        STDMETHODIMP
        LoopingSelector::OnCreateAutomationPeer(
            _COM_Outptr_result_maybenull_ wuxap::IAutomationPeer **Result)
        {
            *Result = nullptr;

            rt::ComPtr<wuxap::IAutomationPeer> Peer;
            rt::ComPtr<IWeakReferenceSource> Source;
            rt::ComPtr<IWeakReference> Weak;
            HRESULT Status = CreateLoopingSelectorAutomationPeer(this, Peer.Put());
            if (SUCCEEDED(Status))
                Status = Peer->QueryInterface(__uuidof(IWeakReferenceSource), Source.PutVoid());
            if (SUCCEEDED(Status))
                Status = Source->GetWeakReference(Weak.Put());
            if (FAILED(Status))
                return Status;

            m_Peer = std::move(Weak);
            *Result = Peer.Detach();
            return S_OK;
        }

        HRESULT
        LoopingSelector::AutomationItemIndex(
            _In_ INT32 Visual,
            _Out_ UINT32 *Index)
        {
            return VisualIndexToItemIndex(Visual, Index);
        }

        HRESULT
        LoopingSelector::IsSetupForAutomation(
            _Out_ bool *Ready)
        {
            *Ready = false;

            bool Attached = false;
            const HRESULT Status = IsTemplateAndItemsAttached(&Attached);
            if (FAILED(Status))
                return Status;

            *Ready = Attached && m_MetricsReady && !m_NeedsCentering;
            return S_OK;
        }

        /* The realized row showing the selected item, if any */
        HRESULT
        LoopingSelector::AutomationGetSelectedItem(
            _Out_ LoopingSelectorItem **Item)
        {
            *Item = nullptr;

            INT32 SelectedIndex = 0;
            HRESULT Status = get_SelectedIndex(&SelectedIndex);
            if (FAILED(Status))
                return Status;

            for (const auto &Row : m_Realized)
            {
                LoopingSelectorItem *Candidate = ItemFrom(Row.Get());
                UINT32 Index = 0;
                Status = VisualIndexToItemIndex(Candidate->VisualIndex(), &Index);
                if (FAILED(Status))
                    return Status;
                if (Index == static_cast<UINT32>(SelectedIndex))
                {
                    *Item = Candidate;
                    break;
                }
            }
            return S_OK;
        }

        HRESULT
        LoopingSelector::AutomationRaiseExpandCollapse()
        {
            auto Element = Self<wux::IUIElement>();
            if (!Element)
                return E_NOINTERFACE;

            rt::ComPtr<wuxa::IExpandCollapsePatternIdentifiersStatics> Statics;
            rt::ComPtr<wuxa::IAutomationProperty> Property;
            HRESULT Status = GetStatics(L"Windows.UI.Xaml.Automation.ExpandCollapsePatternIdentifiers", Statics);
            if (SUCCEEDED(Status))
                Status = Statics->get_ExpandCollapseStateProperty(Property.Put());
            if (FAILED(Status))
                return Status;

            const bool Collapsed = m_Mode == ColumnMode::Collapsed;
            const wuxa::ExpandCollapseState Before = Collapsed ? wuxa::ExpandCollapseState_Expanded : wuxa::ExpandCollapseState_Collapsed;
            const wuxa::ExpandCollapseState After = Collapsed ? wuxa::ExpandCollapseState_Collapsed : wuxa::ExpandCollapseState_Expanded;

            rt::ComPtr<IInspectable> OldValue;
            rt::ComPtr<IInspectable> NewValue;
            Status = BoxInt32(Before, OldValue.Put());
            if (SUCCEEDED(Status))
                Status = BoxInt32(After, NewValue.Put());
            if (FAILED(Status))
                return Status;

            return RaiseAutomationPropertyChanged(Element.Get(), Property.Get(), OldValue.Get(), NewValue.Get(), true);
        }

        HRESULT
        LoopingSelector::AutomationRaiseSelectionChanged()
        {
            auto Element = Self<wux::IUIElement>();
            if (!Element)
                return E_NOINTERFACE;

            rt::ComPtr<wuxa::IScrollPatternIdentifiersStatics> Statics;
            rt::ComPtr<wuxa::IAutomationProperty> Property;
            DOUBLE Percent = 0.0;
            HRESULT Status = GetStatics(L"Windows.UI.Xaml.Automation.ScrollPatternIdentifiers", Statics);
            if (SUCCEEDED(Status))
                Status = Statics->get_VerticalScrollPercentProperty(Property.Put());
            if (SUCCEEDED(Status))
                Status = AutomationGetScrollPercent(&Percent);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<IInspectable> NewValue;
            LoopingSelectorItem *Selected = nullptr;
            Status = BoxDouble(Percent, NewValue.Put());
            if (SUCCEEDED(Status))
                Status = AutomationGetSelectedItem(&Selected);
            if (FAILED(Status))
                return Status;

            if (Selected)
            {
                auto Row = Selected->Self<wux::IUIElement>();
                if (!Row)
                    return E_NOINTERFACE;

                Status = RaiseAutomationEventIfListener(Row.Get(), wuxap::AutomationEvents_SelectionItemPatternOnElementSelected);
                if (SUCCEEDED(Status))
                    Status = SetAutomationFocusIfListener(Row.Get());
                if (FAILED(Status))
                    return Status;
            }

            Status = RaiseAutomationPropertyChanged(Element.Get(), Property.Get(), m_LastScrollPercent.Get(), NewValue.Get(), true);
            if (FAILED(Status))
                return Status;

            m_LastScrollPercent = std::move(NewValue);
            return S_OK;
        }

        HRESULT
        LoopingSelector::AutomationRaiseStructureChanged()
        {
            auto Element = Self<wux::IUIElement>();
            if (!Element)
                return E_NOINTERFACE;
            return RaiseAutomationEventIfListener(Element.Get(), wuxap::AutomationEvents_StructureChanged);
        }

        /* Rows realized for automation are kept by item index until the column scrolls them in */
        HRESULT
        LoopingSelector::AutomationRealizeItem(
            _In_ UINT32 Index)
        {
            rt::ComPtr<wuxcp::ILoopingSelectorItem> Item;
            const HRESULT Status = RealizeItem(static_cast<INT32>(Index), Item);
            if (FAILED(Status))
                return Status;

            m_AutomationItems[Index] = std::move(Item);
            return S_OK;
        }

        HRESULT
        LoopingSelector::TakeAutomationItem(
            _In_ UINT32 Index,
            _Out_ rt::ComPtr<wuxcp::ILoopingSelectorItem> &Item)
        {
            Item.Reset();

            const auto Found = m_AutomationItems.find(Index);
            if (Found == m_AutomationItems.end())
                return S_OK;

            Item = std::move(Found->second);
            m_AutomationItems.erase(Found);
            return S_OK;
        }

        HRESULT
        LoopingSelector::AutomationGetContainerPeer(
            _In_opt_ IInspectable *Item,
            _COM_Outptr_result_maybenull_ wuxap::ILoopingSelectorItemAutomationPeer **Peer)
        {
            *Peer = nullptr;

            /* Rows on the panel are searched before the ones realized for automation */
            rt::ComPtr<wuxcp::ILoopingSelectorItem> Match;
            auto Holds = [Item](wuxcp::ILoopingSelectorItem *Row, bool *Found) -> HRESULT
            {
                rt::ComPtr<wuxc::IContentControl> Content;
                rt::ComPtr<IInspectable> Shown;
                *Found = false;
                HRESULT Status = Row->QueryInterface(__uuidof(wuxc::IContentControl), Content.PutVoid());
                if (SUCCEEDED(Status))
                    Status = Content->get_Content(Shown.Put());
                if (SUCCEEDED(Status))
                    *Found = Shown.Get() == Item;
                return Status;
            };

            HRESULT Status = S_OK;
            bool Found = false;
            for (const auto &Row : m_Realized)
            {
                Status = Holds(Row.Get(), &Found);
                if (FAILED(Status))
                    return Status;
                if (Found)
                {
                    Match = Row;
                    break;
                }
            }
            if (!Match)
            {
                for (const auto &Entry : m_AutomationItems)
                {
                    Status = Holds(Entry.second.Get(), &Found);
                    if (FAILED(Status))
                        return Status;
                    if (Found)
                    {
                        Match = Entry.second;
                        break;
                    }
                }
            }
            if (!Match)
                return S_OK;

            rt::ComPtr<wux::IUIElement> Element;
            rt::ComPtr<wuxap::IAutomationPeer> Generic;
            Status = Match.As(Element);
            if (SUCCEEDED(Status))
                Status = CreatePeerForElement(Element.Get(), Generic.Put());
            if (FAILED(Status) || !Generic)
                return Status;
            return Generic->QueryInterface(__uuidof(wuxap::ILoopingSelectorItemAutomationPeer), reinterpret_cast<void **>(Peer));
        }

        HRESULT
        LoopingSelector::AutomationGetScrollPercent(
            _Out_ DOUBLE *Percent)
        {
            *Percent = 0.0;

            INT32 SelectedIndex = 0;
            const HRESULT Status = get_SelectedIndex(&SelectedIndex);
            if (FAILED(Status))
                return Status;

            if (m_ItemCount != 0)
                *Percent = static_cast<DOUBLE>((std::max)(SelectedIndex, 0)) / m_ItemCount * 100.0;
            return S_OK;
        }

        HRESULT
        LoopingSelector::AutomationGetScrollViewSize(
            _Out_ DOUBLE *Size)
        {
            *Size = 100.0;

            bool Ready = false;
            const HRESULT Status = IsSetupForAutomation(&Ready);
            if (FAILED(Status))
                return Status;

            const DOUBLE Visible = m_ViewBottom - m_ViewTop;
            if (Ready && Visible > 0.0)
                *Size = Visible / (m_ItemCount * m_RowSpacing) * 100.0;
            return S_OK;
        }

        /* Scrolls by whole rows without animation, then rebalances so the view settles */
        HRESULT
        LoopingSelector::AutomationScrollBy(
            _In_ INT32 Rows)
        {
            const HRESULT Status = SetScrollPosition(Rows * m_RowSpacing + m_ViewTop, false);
            return FAILED(Status) ? Status : Balance(true);
        }

        HRESULT
        LoopingSelector::AutomationScroll(
            _In_ wuxa::ScrollAmount Amount)
        {
            bool Ready = false;
            const HRESULT Status = IsSetupForAutomation(&Ready);
            if (FAILED(Status) || !Ready || m_ItemCount == 0)
                return Status;
            if (m_Mode != ColumnMode::Idle && m_Mode != ColumnMode::Collapsed)
                return S_OK;

            INT32 Rows = 0;
            switch (Amount)
            {
                case wuxa::ScrollAmount_LargeDecrement:
                    Rows = -5;
                    break;
                case wuxa::ScrollAmount_SmallDecrement:
                    Rows = -1;
                    break;
                case wuxa::ScrollAmount_LargeIncrement:
                    Rows = 5;
                    break;
                case wuxa::ScrollAmount_SmallIncrement:
                    Rows = 1;
                    break;
                default:
                    break;
            }

            /* Automation never wraps; it stops at either end of the list */
            const INT32 Current = WrapIndex(m_SelectedVisual, m_ItemCount);
            if (Current + Rows > m_ItemCount - 1)
                Rows = m_ItemCount - 1 - Current;
            else if (Current + Rows < 0)
                Rows = -Current;
            return AutomationScrollBy(Rows);
        }

        HRESULT
        LoopingSelector::AutomationSetScrollPercent(
            _In_ DOUBLE Percent)
        {
            if (Percent < 0.0 || Percent > 100.0)
                return UiaInvalidOperation;

            bool Ready = false;
            const HRESULT Status = IsSetupForAutomation(&Ready);
            if (FAILED(Status) || !Ready || m_ItemCount == 0)
                return Status;
            if (m_Mode != ColumnMode::Idle && m_Mode != ColumnMode::Collapsed)
                return S_OK;

            const INT32 Target = static_cast<INT32>((m_ItemCount - 1) * Percent / 100.0);
            return AutomationScrollBy(Target - WrapIndex(m_SelectedVisual, m_ItemCount));
        }

        HRESULT
        LoopingSelector::AutomationScrollToVisualIndex(
            _In_ INT32 Visual,
            _In_ bool ForceSelection)
        {
            bool Ready = false;
            HRESULT Status = IsSetupForAutomation(&Ready);
            if (FAILED(Status) || !Ready)
                return Status;
            if (m_Mode != ColumnMode::Idle && m_Mode != ColumnMode::Collapsed)
                return S_OK;

            const INT32 Rows = Visual - m_SelectedVisual;
            Status = AutomationScrollBy(Rows);
            if (FAILED(Status))
                return Status;

            /* No view change follows when the row is already centered, so select it here */
            if (Rows * m_RowSpacing == 0.0)
                Status = UpdateSelectedItem(ForceSelection);
            return Status;
        }

        HRESULT
        LoopingSelector::AutomationToggleExpanded()
        {
            bool Ready = false;
            HRESULT Status = IsSetupForAutomation(&Ready);
            if (FAILED(Status) || !Ready)
                return Status;

            switch (m_Mode)
            {
                case ColumnMode::Collapsed:
                    Status = TransitionItemsState(ColumnMode::Idle);
                    if (FAILED(Status))
                        return Status;
                    m_Mode = ColumnMode::Idle;
                    return AutomationRaiseExpandCollapse();

                case ColumnMode::Scrolling:
                    m_Mode = ColumnMode::Pending;
                    return S_OK;

                case ColumnMode::Pending:
                    m_Mode = ColumnMode::Scrolling;
                    return S_OK;

                case ColumnMode::Idle:
                    return GoToCollapsedStateIfSupported();
            }
            return S_OK;
        }

        HRESULT
        LoopingSelector::AutomationTryGetSelectionPeer(
            _COM_Outptr_result_maybenull_ wuxap::IAutomationPeer **Peer)
        {
            *Peer = nullptr;

            LoopingSelectorItem *Selected = nullptr;
            const HRESULT Status = AutomationGetSelectedItem(&Selected);
            if (FAILED(Status) || !Selected)
                return Status;

            auto Row = Selected->Self<wux::IUIElement>();
            if (!Row)
                return E_NOINTERFACE;
            return CreatePeerForElement(Row.Get(), Peer);
        }

        HRESULT
        LoopingSelector::AutomationTryScrollItemIntoView(
            _In_opt_ IInspectable *Item)
        {
            rt::ComPtr<wfc::IVector<IInspectable *>> Items;
            HRESULT Status = get_Items(Items.Put());
            if (FAILED(Status))
                return Status;
            if (!Items)
                return E_POINTER;

            UINT32 Index = 0;
            boolean Found = FALSE;
            Status = Items->IndexOf(Item, &Index, &Found);
            if (FAILED(Status) || !Found || m_ItemCount == 0)
                return Status;

            /* The selection follows once the scroll has fully settled */
            m_DeferSelection = true;
            const INT32 Base = m_SelectedVisual - WrapIndex(m_SelectedVisual, m_ItemCount);
            return AutomationScrollToVisualIndex(static_cast<INT32>(Index) + Base, false);
        }

        HRESULT
        OnSelectorPropertyChanged(
            _In_ wux::IDependencyObject *Object,
            _In_ wux::IDependencyPropertyChangedEventArgs *Args)
        {
            rt::ComPtr<wuxcp::ILoopingSelector> Selector;
            const HRESULT Status = Object->QueryInterface(__uuidof(wuxcp::ILoopingSelector), Selector.PutVoid());
            if (FAILED(Status))
                return Status;
            return static_cast<LoopingSelector *>(Selector.Get())->OnPropertyChanged(Args);
        }

        HRESULT
        CopySelectorProperty(
            _In_ const rt::ComPtr<wux::IDependencyProperty> &Property,
            _COM_Outptr_result_maybenull_ wux::IDependencyProperty **Value)
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return Property.CopyTo(Value);
        }

        class LoopingSelectorFactory final
            : public rt::ActivationFactory<LoopingSelectorFactory, wuxcp::ILoopingSelectorStatics>
        {
        public:
            static const wchar_t *ClassName() { return SelectorClassName; }

            STDMETHODIMP
            get_ShouldLoopProperty(
                _COM_Outptr_result_maybenull_ wux::IDependencyProperty **Value) override
            {
                return CopySelectorProperty(ShouldLoopProperty, Value);
            }

            STDMETHODIMP
            get_ItemsProperty(
                _COM_Outptr_result_maybenull_ wux::IDependencyProperty **Value) override
            {
                return CopySelectorProperty(ItemsProperty, Value);
            }

            STDMETHODIMP
            get_SelectedIndexProperty(
                _COM_Outptr_result_maybenull_ wux::IDependencyProperty **Value) override
            {
                return CopySelectorProperty(SelectedIndexProperty, Value);
            }

            STDMETHODIMP
            get_SelectedItemProperty(
                _COM_Outptr_result_maybenull_ wux::IDependencyProperty **Value) override
            {
                return CopySelectorProperty(SelectedItemProperty, Value);
            }

            STDMETHODIMP
            get_ItemWidthProperty(
                _COM_Outptr_result_maybenull_ wux::IDependencyProperty **Value) override
            {
                return CopySelectorProperty(ItemWidthProperty, Value);
            }

            STDMETHODIMP
            get_ItemHeightProperty(
                _COM_Outptr_result_maybenull_ wux::IDependencyProperty **Value) override
            {
                return CopySelectorProperty(ItemHeightProperty, Value);
            }

            STDMETHODIMP
            get_ItemTemplateProperty(
                _COM_Outptr_result_maybenull_ wux::IDependencyProperty **Value) override
            {
                return CopySelectorProperty(ItemTemplateProperty, Value);
            }
        };
    }

    LoopingSelectorAutomation *
    SelectorAutomationFrom(
        _In_ wuxcp::ILoopingSelector *Selector)
    {
        return static_cast<LoopingSelector *>(Selector);
    }

    LoopingSelectorItemAutomation *
    ItemAutomationFrom(
        _In_ wuxcp::ILoopingSelectorItem *Item)
    {
        return ItemFrom(Item);
    }

    HRESULT
    CreateLoopingSelector(
        _COM_Outptr_ wuxcp::ILoopingSelector **Selector)
    {
        return LoopingSelector::Create(nullptr, nullptr, Selector);
    }

    /* The factory registers the properties up front, so its getters never hand out null */
    HRESULT
    CreateLoopingSelectorFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        *Factory = nullptr;
        const HRESULT Status = EnsureSelectorProperties();
        return FAILED(Status) ? Status : rt::CreateFactory<LoopingSelectorFactory>(Factory);
    }
}
