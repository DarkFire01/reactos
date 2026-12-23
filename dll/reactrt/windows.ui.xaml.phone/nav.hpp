/*
 * PROJECT:     ReactOS Windows.UI.Xaml.Phone
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Storyboard building and shared state of the navigation transitions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "phone.hpp"
#include "navabi.hpp"

namespace phone::nav
{
    constexpr PCWSTR OpacityPath = L"(UIElement.TransitionTarget).Opacity";
    constexpr PCWSTR TranslateXPath = L"(UIElement.TransitionTarget).(TransitionTarget.CompositeTransform).TranslateX";
    constexpr PCWSTR TranslateYPath = L"(UIElement.TransitionTarget).(TransitionTarget.CompositeTransform).TranslateY";
    constexpr PCWSTR ScaleXPath = L"(UIElement.TransitionTarget).(TransitionTarget.CompositeTransform).ScaleX";
    constexpr PCWSTR ScaleYPath = L"(UIElement.TransitionTarget).(TransitionTarget.CompositeTransform).ScaleY";
    constexpr PCWSTR RotationXPath = L"(UIElement.Projection).(PlaneProjection.RotationX)";
    constexpr PCWSTR RotationYPath = L"(UIElement.Projection).(PlaneProjection.RotationY)";
    constexpr PCWSTR CenterXPath = L"(UIElement.Projection).(PlaneProjection.CenterOfRotationX)";
    constexpr PCWSTR CenterYPath = L"(UIElement.Projection).(PlaneProjection.CenterOfRotationY)";
    constexpr PCWSTR CenterZPath = L"(UIElement.Projection).(PlaneProjection.CenterOfRotationZ)";

    /* How a double key frame moves to its value */
    enum class FrameKind
    {
        Linear,
        Discrete,
        Spline,
        Eased,
    };

    struct KeyFrame
    {
        FrameKind Kind;
        INT64 Milliseconds;
        DOUBLE Value;
        navabi::IEasingFunctionBase *Ease;
        wf::Point Control1;
        wf::Point Control2;
    };

    inline KeyFrame
    Linear(
        _In_ INT64 Milliseconds,
        _In_ DOUBLE Value)
    {
        return { FrameKind::Linear, Milliseconds, Value, nullptr, {}, {} };
    }

    inline KeyFrame
    Discrete(
        _In_ INT64 Milliseconds,
        _In_ DOUBLE Value)
    {
        return { FrameKind::Discrete, Milliseconds, Value, nullptr, {}, {} };
    }

    /* A null ease gives a linear frame */
    inline KeyFrame
    Eased(
        _In_ INT64 Milliseconds,
        _In_ DOUBLE Value,
        _In_opt_ navabi::IEasingFunctionBase *Ease)
    {
        return { Ease ? FrameKind::Eased : FrameKind::Linear, Milliseconds, Value, Ease, {}, {} };
    }

    inline KeyFrame
    Spline(
        _In_ INT64 Milliseconds,
        _In_ DOUBLE Value,
        _In_ FLOAT X1,
        _In_ FLOAT Y1,
        _In_ FLOAT X2,
        _In_ FLOAT Y2)
    {
        return { FrameKind::Spline, Milliseconds, Value, nullptr, { X1, Y1 }, { X2, Y2 } };
    }

    using KeyFrames = std::vector<KeyFrame>;

    /* One animated property of one element */
    struct Animation
    {
        rt::ComPtr<wux::IDependencyObject> Target;
        PCWSTR Path;
        KeyFrames Frames;
    };

    /* A storyboard under construction */
    class StoryboardBuilder
    {
    public:
        HRESULT Initialize();

        HRESULT
        AddAnimation(
            _In_ wux::IDependencyObject *Target,
            _In_z_ PCWSTR Path,
            _In_ const KeyFrames &Frames);

        HRESULT AddAnimations(_In_ const std::vector<Animation> &Animations);

        /* Keeps the element from taking input while the storyboard runs */
        HRESULT BlockHitTesting(_In_ wux::IDependencyObject *Target);

        /* Moves the transform origin of the element at once */
        HRESULT
        SetTransformOrigin(
            _In_ wux::IDependencyObject *Target,
            _In_ wf::Point Origin);

        HRESULT AppendTo(_In_ navabi::StoryboardVector *Storyboards);

    private:
        HRESULT
        AddTimeline(
            _In_ IInspectable *Animation,
            _In_ wux::IDependencyObject *Target,
            _In_z_ PCWSTR Path);

        rt::ComPtr<navabi::IStoryboardStatics> m_Statics;
        rt::ComPtr<navabi::IStoryboard> m_Storyboard;
        rt::ComPtr<navabi::TimelineVector> m_Children;
    };

    HRESULT
    CreateExponentialEase(
        _In_ DOUBLE Exponent,
        _In_ navabi::EasingMode Mode,
        _Out_ rt::ComPtr<navabi::IEasingFunctionBase> &Ease);

    HRESULT
    CreatePowerEase(
        _In_ DOUBLE Power,
        _In_ navabi::EasingMode Mode,
        _Out_ rt::ComPtr<navabi::IEasingFunctionBase> &Ease);

    HRESULT
    CreateCircleEase(
        _In_ navabi::EasingMode Mode,
        _Out_ rt::ComPtr<navabi::IEasingFunctionBase> &Ease);

    /* Gives the element a new PlaneProjection to animate */
    HRESULT GiveProjection(_In_ wux::IUIElement *Element);

    /* True when Ancestor is above Element in the visual tree; an element is not its own ancestor */
    HRESULT
    IsAncestor(
        _In_ IInspectable *Ancestor,
        _In_ IInspectable *Element,
        _Out_ bool *Result);

    /* Elements an attached boolean property marks, held weakly in the order they were marked */
    class MarkedElements
    {
    public:
        HRESULT
        Update(
            _In_ wux::IDependencyObject *Element,
            _In_ bool Marked);

        HRESULT Snapshot(_Out_ std::vector<rt::ComPtr<IWeakReference>> &Items);

        /* Drops the entries whose element is gone */
        HRESULT Prune();

    private:
        std::mutex m_Lock;
        std::vector<rt::ComPtr<IWeakReference>> m_Items;
    };

    template <class Interface>
    HRESULT
    ResolveWeak(
        _In_ IWeakReference *Weak,
        _Out_ rt::ComPtr<Interface> &Strong)
    {
        Strong.Reset();
        return Weak->Resolve(__uuidof(Interface), reinterpret_cast<IInspectable **>(Strong.Put()));
    }

    /* Callback that reports changes of the attached properties to a static handler */
    HRESULT
    MakeChangedCallback(
        _In_ HRESULT (*Handler)(wux::IDependencyObject *, wux::IDependencyPropertyChangedEventArgs *),
        _Out_ rt::ComPtr<wux::IPropertyChangedCallback> &Callback);

    /* Changed property and its new value */
    HRESULT
    ReadChange(
        _In_ wux::IDependencyPropertyChangedEventArgs *Args,
        _Out_ rt::ComPtr<wux::IDependencyProperty> &Property,
        _Out_ rt::ComPtr<IInspectable> &NewValue);

    /* New boolean value of a change; anything but a boolean fails */
    HRESULT
    ReadFlag(
        _In_opt_ IInspectable *NewValue,
        _Out_ bool *Value);

    HRESULT
    GetElementFlag(
        _In_opt_ IInspectable *Element,
        _In_ wux::IDependencyProperty *Property,
        _Out_ boolean *Result);

    HRESULT
    SetElementFlag(
        _In_opt_ IInspectable *Element,
        _In_ wux::IDependencyProperty *Property,
        _In_ boolean Value);

    /*
     * Phone 8.1 apps got the default navigation transition and the turnstile; every
     * app this module serves is a modern one.
     */
    inline bool UseLegacyTransitions() { return IsLegacyApp(); }

    /* Elements marked by the attached properties, dropped once a navigation started */
    HRESULT ClearStaggerElements();
    HRESULT ClearContinuumElements();
    HRESULT ClearEntranceTargets();

    /* Composable NavigationTransitionInfo with the overrides every info shares */
    template <class Derived, class... ClassInterfaces>
    class TransitionInfo
        : public Composable<Derived, ClassInterfaces..., navabi::INavigationStoryboards, navabi::INavigationTransitionInfoOverrides>
    {
    public:
        HRESULT
        Initialize()
        {
            if constexpr (requires { Derived::EnsureProperties(); })
            {
                const HRESULT Status = Derived::EnsureProperties();
                if (FAILED(Status))
                    return Status;
            }
            return this->template ComposeBase<navabi::INavigationTransitionInfoFactory, navabi::INavigationTransitionInfo>(
                L"Windows.UI.Xaml.Media.Animation.NavigationTransitionInfo");
        }

        /* Only the common transition keeps any state */
        STDMETHODIMP
        GetNavigationStateCore(
            _Out_ HSTRING *Result) override
        {
            if (!Result)
                return E_POINTER;
            return rt::MakeString(L"0", Result);
        }

        STDMETHODIMP
        SetNavigationStateCore(
            _In_opt_ HSTRING NavigationState) override
        {
            UNREFERENCED_PARAMETER(NavigationState);
            return S_OK;
        }
    };

    /* Activation factory of a transition info, with its statics */
    template <class Derived, class Info, class ClassInterface, class... Statics>
    class TransitionInfoFactory : public rt::ActivationFactory<Derived, Statics...>
    {
    public:
        STDMETHODIMP
        ActivateInstance(
            _COM_Outptr_ IInspectable **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;

            rt::ComPtr<ClassInterface> Created;
            const HRESULT Status = Info::Create(nullptr, nullptr, Created.Put());
            if (FAILED(Status))
                return Status;
            *Instance = Created.Detach();
            return S_OK;
        }
    };
}
