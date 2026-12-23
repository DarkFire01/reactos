/*
 * PROJECT:     ReactOS Windows.UI.Xaml.Phone
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Override interfaces that run the XAML base behavior unless a class replaces a handler
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

namespace phone
{
    /*
     * IControlOverrides for a composed control. Every handler calls the base control; a class
     * replaces the ones it needs and may still call BaseControl() for the default.
     */
    template <class Derived>
    class ControlOverrides : public wuxc::IControlOverrides
    {
    public:
        using RtInterface = wuxc::IControlOverrides;

        STDMETHODIMP
        OnPointerEntered(
            _In_ wuxi::IPointerRoutedEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnPointerEntered, E);
        }

        STDMETHODIMP
        OnPointerPressed(
            _In_ wuxi::IPointerRoutedEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnPointerPressed, E);
        }

        STDMETHODIMP
        OnPointerMoved(
            _In_ wuxi::IPointerRoutedEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnPointerMoved, E);
        }

        STDMETHODIMP
        OnPointerReleased(
            _In_ wuxi::IPointerRoutedEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnPointerReleased, E);
        }

        STDMETHODIMP
        OnPointerExited(
            _In_ wuxi::IPointerRoutedEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnPointerExited, E);
        }

        STDMETHODIMP
        OnPointerCaptureLost(
            _In_ wuxi::IPointerRoutedEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnPointerCaptureLost, E);
        }

        STDMETHODIMP
        OnPointerCanceled(
            _In_ wuxi::IPointerRoutedEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnPointerCanceled, E);
        }

        STDMETHODIMP
        OnPointerWheelChanged(
            _In_ wuxi::IPointerRoutedEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnPointerWheelChanged, E);
        }

        STDMETHODIMP
        OnTapped(
            _In_ wuxi::ITappedRoutedEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnTapped, E);
        }

        STDMETHODIMP
        OnDoubleTapped(
            _In_ wuxi::IDoubleTappedRoutedEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnDoubleTapped, E);
        }

        STDMETHODIMP
        OnHolding(
            _In_ wuxi::IHoldingRoutedEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnHolding, E);
        }

        STDMETHODIMP
        OnRightTapped(
            _In_ wuxi::IRightTappedRoutedEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnRightTapped, E);
        }

        STDMETHODIMP
        OnManipulationStarting(
            _In_ wuxi::IManipulationStartingRoutedEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnManipulationStarting, E);
        }

        STDMETHODIMP
        OnManipulationInertiaStarting(
            _In_ wuxi::IManipulationInertiaStartingRoutedEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnManipulationInertiaStarting, E);
        }

        STDMETHODIMP
        OnManipulationStarted(
            _In_ wuxi::IManipulationStartedRoutedEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnManipulationStarted, E);
        }

        STDMETHODIMP
        OnManipulationDelta(
            _In_ wuxi::IManipulationDeltaRoutedEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnManipulationDelta, E);
        }

        STDMETHODIMP
        OnManipulationCompleted(
            _In_ wuxi::IManipulationCompletedRoutedEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnManipulationCompleted, E);
        }

        STDMETHODIMP
        OnKeyUp(
            _In_ wuxi::IKeyRoutedEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnKeyUp, E);
        }

        STDMETHODIMP
        OnKeyDown(
            _In_ wuxi::IKeyRoutedEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnKeyDown, E);
        }

        STDMETHODIMP
        OnGotFocus(
            _In_ wux::IRoutedEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnGotFocus, E);
        }

        STDMETHODIMP
        OnLostFocus(
            _In_ wux::IRoutedEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnLostFocus, E);
        }

        STDMETHODIMP
        OnDragEnter(
            _In_ wux::IDragEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnDragEnter, E);
        }

        STDMETHODIMP
        OnDragLeave(
            _In_ wux::IDragEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnDragLeave, E);
        }

        STDMETHODIMP
        OnDragOver(
            _In_ wux::IDragEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnDragOver, E);
        }

        STDMETHODIMP
        OnDrop(
            _In_ wux::IDragEventArgs *E) override
        {
            return Forward(&wuxc::IControlOverrides::OnDrop, E);
        }

    protected:
        rt::ComPtr<wuxc::IControlOverrides>
        BaseControl() noexcept
        {
            return static_cast<Derived *>(this)->template Base<wuxc::IControlOverrides>();
        }

    private:
        template <class Method, class Argument>
        HRESULT
        Forward(
            _In_ Method Call,
            _In_ Argument *Arguments)
        {
            auto Default = BaseControl();
            return Default ? (Default.Get()->*Call)(Arguments) : S_OK;
        }
    };

    /* IFrameworkElementOverrides for a composed element; layout runs the base unless replaced */
    template <class Derived>
    class FrameworkElementOverrides : public wux::IFrameworkElementOverrides
    {
    public:
        using RtInterface = wux::IFrameworkElementOverrides;

        STDMETHODIMP
        MeasureOverride(
            _In_ wf::Size AvailableSize,
            _Out_ wf::Size *Result) override
        {
            auto Default = BaseElement();
            if (!Default)
                return E_NOINTERFACE;
            return Default->MeasureOverride(AvailableSize, Result);
        }

        STDMETHODIMP
        ArrangeOverride(
            _In_ wf::Size FinalSize,
            _Out_ wf::Size *Result) override
        {
            auto Default = BaseElement();
            if (!Default)
                return E_NOINTERFACE;
            return Default->ArrangeOverride(FinalSize, Result);
        }

        STDMETHODIMP
        OnApplyTemplate() override
        {
            auto Default = BaseElement();
            return Default ? Default->OnApplyTemplate() : S_OK;
        }

    protected:
        rt::ComPtr<wux::IFrameworkElementOverrides>
        BaseElement() noexcept
        {
            return static_cast<Derived *>(this)->template Base<wux::IFrameworkElementOverrides>();
        }
    };

    /* IUIElementOverrides for a composed element; a class with its own peer replaces OnCreateAutomationPeer */
    template <class Derived>
    class UIElementOverrides : public wux::IUIElementOverrides
    {
    public:
        using RtInterface = wux::IUIElementOverrides;

        STDMETHODIMP
        OnCreateAutomationPeer(
            _COM_Outptr_result_maybenull_ wuxap::IAutomationPeer **Result) override
        {
            auto Default = BaseUIElement();
            if (!Default)
                return E_NOINTERFACE;
            return Default->OnCreateAutomationPeer(Result);
        }

        STDMETHODIMP
        OnDisconnectVisualChildren() override
        {
            auto Default = BaseUIElement();
            return Default ? Default->OnDisconnectVisualChildren() : S_OK;
        }

        STDMETHODIMP
        FindSubElementsForTouchTargeting(
            _In_ wf::Point Point,
            _In_ wf::Rect BoundingRect,
            _COM_Outptr_result_maybenull_ wfc::IIterable<wfc::IIterable<wf::Point> *> **Result) override
        {
            auto Default = BaseUIElement();
            if (!Default)
                return E_NOINTERFACE;
            return Default->FindSubElementsForTouchTargeting(Point, BoundingRect, Result);
        }

    protected:
        rt::ComPtr<wux::IUIElementOverrides>
        BaseUIElement() noexcept
        {
            return static_cast<Derived *>(this)->template Base<wux::IUIElementOverrides>();
        }
    };

    /*
     * IAutomationPeerOverrides for a composed peer. Every core method runs the base peer; a class
     * replaces the ones it answers itself.
     */
    template <class Derived>
    class AutomationPeerOverrides : public wuxap::IAutomationPeerOverrides
    {
        using Overrides = wuxap::IAutomationPeerOverrides;

    public:
        using RtInterface = Overrides;

        STDMETHODIMP
        GetPatternCore(
            _In_ wuxap::PatternInterface Pattern,
            _COM_Outptr_result_maybenull_ IInspectable **Result) override
        {
            auto Default = BasePeer();
            if (!Default)
                return E_NOINTERFACE;
            return Default->GetPatternCore(Pattern, Result);
        }

        STDMETHODIMP GetAcceleratorKeyCore(_Out_ HSTRING *Result) override { return Forward(&Overrides::GetAcceleratorKeyCore, Result); }
        STDMETHODIMP GetAccessKeyCore(_Out_ HSTRING *Result) override { return Forward(&Overrides::GetAccessKeyCore, Result); }
        STDMETHODIMP GetAutomationControlTypeCore(_Out_ wuxap::AutomationControlType *Result) override { return Forward(&Overrides::GetAutomationControlTypeCore, Result); }
        STDMETHODIMP GetAutomationIdCore(_Out_ HSTRING *Result) override { return Forward(&Overrides::GetAutomationIdCore, Result); }
        STDMETHODIMP GetBoundingRectangleCore(_Out_ wf::Rect *Result) override { return Forward(&Overrides::GetBoundingRectangleCore, Result); }
        STDMETHODIMP GetChildrenCore(_COM_Outptr_result_maybenull_ wuxap::PeerList **Result) override { return Forward(&Overrides::GetChildrenCore, Result); }
        STDMETHODIMP GetClassNameCore(_Out_ HSTRING *Result) override { return Forward(&Overrides::GetClassNameCore, Result); }
        STDMETHODIMP GetClickablePointCore(_Out_ wf::Point *Result) override { return Forward(&Overrides::GetClickablePointCore, Result); }
        STDMETHODIMP GetHelpTextCore(_Out_ HSTRING *Result) override { return Forward(&Overrides::GetHelpTextCore, Result); }
        STDMETHODIMP GetItemStatusCore(_Out_ HSTRING *Result) override { return Forward(&Overrides::GetItemStatusCore, Result); }
        STDMETHODIMP GetItemTypeCore(_Out_ HSTRING *Result) override { return Forward(&Overrides::GetItemTypeCore, Result); }
        STDMETHODIMP GetLabeledByCore(_COM_Outptr_result_maybenull_ wuxap::IAutomationPeer **Result) override { return Forward(&Overrides::GetLabeledByCore, Result); }
        STDMETHODIMP GetLocalizedControlTypeCore(_Out_ HSTRING *Result) override { return Forward(&Overrides::GetLocalizedControlTypeCore, Result); }
        STDMETHODIMP GetNameCore(_Out_ HSTRING *Result) override { return Forward(&Overrides::GetNameCore, Result); }
        STDMETHODIMP GetOrientationCore(_Out_ wuxap::AutomationOrientation *Result) override { return Forward(&Overrides::GetOrientationCore, Result); }
        STDMETHODIMP HasKeyboardFocusCore(_Out_ boolean *Result) override { return Forward(&Overrides::HasKeyboardFocusCore, Result); }
        STDMETHODIMP IsContentElementCore(_Out_ boolean *Result) override { return Forward(&Overrides::IsContentElementCore, Result); }
        STDMETHODIMP IsControlElementCore(_Out_ boolean *Result) override { return Forward(&Overrides::IsControlElementCore, Result); }
        STDMETHODIMP IsEnabledCore(_Out_ boolean *Result) override { return Forward(&Overrides::IsEnabledCore, Result); }
        STDMETHODIMP IsKeyboardFocusableCore(_Out_ boolean *Result) override { return Forward(&Overrides::IsKeyboardFocusableCore, Result); }
        STDMETHODIMP IsOffscreenCore(_Out_ boolean *Result) override { return Forward(&Overrides::IsOffscreenCore, Result); }
        STDMETHODIMP IsPasswordCore(_Out_ boolean *Result) override { return Forward(&Overrides::IsPasswordCore, Result); }
        STDMETHODIMP IsRequiredForFormCore(_Out_ boolean *Result) override { return Forward(&Overrides::IsRequiredForFormCore, Result); }
        STDMETHODIMP GetLiveSettingCore(_Out_ wuxap::AutomationLiveSetting *Result) override { return Forward(&Overrides::GetLiveSettingCore, Result); }

        STDMETHODIMP
        SetFocusCore() override
        {
            auto Default = BasePeer();
            return Default ? Default->SetFocusCore() : E_NOINTERFACE;
        }

        STDMETHODIMP
        GetPeerFromPointCore(
            _In_ wf::Point Point,
            _COM_Outptr_result_maybenull_ wuxap::IAutomationPeer **Result) override
        {
            auto Default = BasePeer();
            if (!Default)
                return E_NOINTERFACE;
            return Default->GetPeerFromPointCore(Point, Result);
        }

    protected:
        rt::ComPtr<Overrides>
        BasePeer() noexcept
        {
            return static_cast<Derived *>(this)->template Base<Overrides>();
        }

    private:
        template <class Value>
        HRESULT
        Forward(
            _In_ HRESULT (STDMETHODCALLTYPE Overrides::*Call)(Value *),
            _Out_ Value *Result)
        {
            auto Default = BasePeer();
            if (!Default)
                return E_NOINTERFACE;
            return (Default.Get()->*Call)(Result);
        }
    };
}
