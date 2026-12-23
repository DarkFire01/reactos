/*
 * PROJECT:     ReactOS Windows.UI.Xaml.Phone
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Common (turnstile) and continuum navigation transitions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "nav.hpp"

namespace phone::nav
{
    namespace
    {
        /* Common: the page turns about its left edge, marked elements one after another */
        std::mutex CommonPropertyLock;
        rt::ComPtr<wux::IDependencyProperty> IsStaggeringEnabledProperty;
        rt::ComPtr<wux::IDependencyProperty> IsStaggerElementProperty;
        MarkedElements StaggerElements;

        /* Delay between two staggered elements */
        constexpr DOUBLE StaggerStepMs = 33.0;

        HRESULT
        OnCommonPropertyChanged(
            _In_ wux::IDependencyObject *Object,
            _In_ wux::IDependencyPropertyChangedEventArgs *Args)
        {
            rt::ComPtr<wux::IDependencyProperty> Property;
            rt::ComPtr<IInspectable> NewValue;
            HRESULT Status = ReadChange(Args, Property, NewValue);
            if (FAILED(Status) || Property.Get() != IsStaggerElementProperty.Get())
                return Status;

            bool Marked;
            Status = ReadFlag(NewValue.Get(), &Marked);
            if (FAILED(Status))
                return Status;
            return StaggerElements.Update(Object, Marked);
        }

        HRESULT
        EnsureCommonProperties()
        {
            std::scoped_lock Lock(CommonPropertyLock);
            if (IsStaggeringEnabledProperty && IsStaggerElementProperty)
                return S_OK;

            rt::ComPtr<wux::IPropertyChangedCallback> Changed;
            HRESULT Status = MakeChangedCallback(OnCommonPropertyChanged, Changed);
            if (FAILED(Status))
                return Status;

            if (!IsStaggeringEnabledProperty)
            {
                rt::ComPtr<IInspectable> False;
                Status = BoxBoolean(false, False.Put());
                if (FAILED(Status))
                    return Status;
                Status = RegisterProperty(L"IsStaggeringEnabled",
                                          L"Windows.Foundation.Boolean",
                                          L"Windows.UI.Xaml.Media.Animation.CommonNavigationTransitionInfo",
                                          false,
                                          False.Get(),
                                          Changed.Get(),
                                          IsStaggeringEnabledProperty);
                if (FAILED(Status))
                    return Status;
            }

            if (!IsStaggerElementProperty)
            {
                rt::ComPtr<IInspectable> False;
                Status = BoxBoolean(false, False.Put());
                if (FAILED(Status))
                    return Status;
                Status = RegisterProperty(L"IsStaggerElement",
                                          L"Windows.Foundation.Boolean",
                                          L"Windows.UI.Xaml.Media.Animation.CommonNavigationTransitionInfo",
                                          true,
                                          False.Get(),
                                          Changed.Get(),
                                          IsStaggerElementProperty);
                if (FAILED(Status))
                    return Status;
            }
            return S_OK;
        }

        /* Marked elements inside the page with bounds that reach into it, in marking order */
        HRESULT
        CollectStaggerElements(
            _In_ wux::IUIElement *Page,
            _Out_ std::vector<rt::ComPtr<wux::IUIElement>> &Elements)
        {
            Elements.clear();

            rt::ComPtr<wux::IFrameworkElement> PageElement;
            HRESULT Status = Page->QueryInterface(__uuidof(wux::IFrameworkElement), PageElement.PutVoid());
            if (FAILED(Status))
                return Status;

            DOUBLE PageWidth = 0.0;
            DOUBLE PageHeight = 0.0;
            Status = PageElement->get_ActualWidth(&PageWidth);
            if (FAILED(Status))
                return Status;
            Status = PageElement->get_ActualHeight(&PageHeight);
            if (FAILED(Status))
                return Status;

            std::vector<rt::ComPtr<IWeakReference>> Marked;
            Status = StaggerElements.Snapshot(Marked);
            if (FAILED(Status))
                return Status;

            for (const auto &Weak : Marked)
            {
                rt::ComPtr<wux::IUIElement> Element;
                Status = ResolveWeak(Weak.Get(), Element);
                if (FAILED(Status))
                    return Status;
                if (!Element)
                    continue;

                rt::ComPtr<wux::IFrameworkElement> Framework;
                Status = Element.As(Framework);
                if (FAILED(Status))
                    return Status;

                DOUBLE Width = 0.0;
                DOUBLE Height = 0.0;
                Status = Framework->get_ActualWidth(&Width);
                if (FAILED(Status))
                    return Status;
                Status = Framework->get_ActualHeight(&Height);
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<wuxm::IGeneralTransform> ToPage;
                Status = Element->TransformToVisual(Page, ToPage.Put());
                if (FAILED(Status))
                    return Status;

                wf::Rect Bounds = {};
                Status = ToPage->TransformBounds({ 0.0f, 0.0f, static_cast<FLOAT>(Width), static_cast<FLOAT>(Height) }, &Bounds);
                if (FAILED(Status))
                    return Status;

                const bool Overlaps = !(PageWidth < 0.0 || Bounds.Width < 0.0f || PageWidth < Bounds.X || Bounds.X + Bounds.Width < 0.0f ||
                                        PageHeight < Bounds.Y || Bounds.Y + Bounds.Height < 0.0f);

                bool Inside = false;
                Status = IsAncestor(Page, Element.Get(), &Inside);
                if (FAILED(Status))
                    return Status;

                if (Overlaps && Inside)
                {
                    try
                    {
                        Elements.push_back(std::move(Element));
                    }
                    catch (...)
                    {
                        return E_OUTOFMEMORY;
                    }
                }
            }
            return S_OK;
        }

        class CommonNavigationTransitionInfo final
            : public TransitionInfo<CommonNavigationTransitionInfo, navabi::ICommonNavigationTransitionInfo>
        {
        public:
            static const wchar_t *ClassName() { return L"Windows.UI.Xaml.Media.Animation.CommonNavigationTransitionInfo"; }

            static HRESULT EnsureProperties() { return EnsureCommonProperties(); }

            STDMETHODIMP
            get_IsStaggeringEnabled(
                _Out_ boolean *Value) override
            {
                return GetElementFlag(Outer(), IsStaggeringEnabledProperty.Get(), Value);
            }

            STDMETHODIMP
            put_IsStaggeringEnabled(
                _In_ boolean Value) override
            {
                return SetElementFlag(Outer(), IsStaggeringEnabledProperty.Get(), Value);
            }

            /* The state is the staggering flag as "1" or "0" */
            STDMETHODIMP
            GetNavigationStateCore(
                _Out_ HSTRING *Result) override
            {
                if (!Result)
                    return E_POINTER;
                *Result = nullptr;

                boolean Staggering = FALSE;
                const HRESULT Status = get_IsStaggeringEnabled(&Staggering);
                if (FAILED(Status))
                    return Status;
                return rt::MakeString(Staggering ? L"1" : L"0", Result);
            }

            STDMETHODIMP
            SetNavigationStateCore(
                _In_opt_ HSTRING NavigationState) override
            {
                INT32 Order = 1;
                const HRESULT Status = WindowsCompareStringOrdinal(NavigationState, rt::StringReference(L"1").Get(), &Order);
                if (FAILED(Status))
                    return Status;
                return put_IsStaggeringEnabled(Order == 0);
            }

            STDMETHODIMP
            CreateStoryboards(
                _In_ wux::IUIElement *Element,
                _In_ navabi::NavigationTrigger Trigger,
                _In_ navabi::StoryboardVector *Storyboards) override
            {
                rt::ComPtr<wux::IDependencyObject> Page;
                HRESULT Status = Element->QueryInterface(__uuidof(wux::IDependencyObject), Page.PutVoid());
                if (FAILED(Status))
                    return Status;

                boolean Staggering = FALSE;
                Status = get_IsStaggeringEnabled(&Staggering);
                if (FAILED(Status))
                    return Status;

                std::vector<rt::ComPtr<wux::IUIElement>> Staggered;
                if (Staggering)
                {
                    Status = CollectStaggerElements(Element, Staggered);
                    if (FAILED(Status))
                        return Status;
                }

                std::vector<Animation> Animations;
                std::vector<rt::ComPtr<navabi::IEasingFunctionBase>> Eases;
                if (Trigger >= navabi::NavigationTrigger_NavigatingAway && Trigger <= navabi::NavigationTrigger_BackNavigatedTo)
                {
                    try
                    {
                        Status = Staggered.empty() ? TurnPage(Page.Get(), Trigger, Animations, Eases)
                                                   : TurnElements(Page.Get(), Staggered, Trigger, Animations, Eases);
                    }
                    catch (...)
                    {
                        Status = E_OUTOFMEMORY;
                    }
                    if (FAILED(Status))
                        return Status;
                }

                StoryboardBuilder Builder;
                Status = Builder.Initialize();
                if (FAILED(Status))
                    return Status;
                Status = Builder.AddAnimations(Animations);
                if (FAILED(Status))
                    return Status;
                Status = Builder.BlockHitTesting(Page.Get());
                if (FAILED(Status))
                    return Status;
                return Builder.AppendTo(Storyboards);
            }

        private:
            static bool
            IsArriving(
                _In_ navabi::NavigationTrigger Trigger)
            {
                return Trigger == navabi::NavigationTrigger_NavigatedTo || Trigger == navabi::NavigationTrigger_BackNavigatedTo;
            }

            /* Angle the page turns from when it arrives, or to when it leaves */
            static DOUBLE
            TurnAngle(
                _In_ navabi::NavigationTrigger Trigger)
            {
                return (Trigger == navabi::NavigationTrigger_NavigatedTo || Trigger == navabi::NavigationTrigger_BackNavigatingAway) ? -80.0 : 50.0;
            }

            static KeyFrames
            PageFade(
                _In_ bool Arriving)
            {
                if (Arriving)
                    return { Linear(0, 0.0), Linear(128, 0.0), Linear(129, 1.0) };
                return { Linear(0, 1.0), Linear(128, 1.0), Linear(129, 0.0) };
            }

            static HRESULT
            TurnPage(
                _In_ wux::IDependencyObject *Page,
                _In_ navabi::NavigationTrigger Trigger,
                _Inout_ std::vector<Animation> &Animations,
                _Inout_ std::vector<rt::ComPtr<navabi::IEasingFunctionBase>> &Eases)
            {
                const bool Arriving = IsArriving(Trigger);
                const DOUBLE Angle = TurnAngle(Trigger);

                rt::ComPtr<navabi::IEasingFunctionBase> Ease;
                const HRESULT Status = CreateExponentialEase(6.0, Arriving ? navabi::EasingMode_EaseOut : navabi::EasingMode_EaseIn, Ease);
                if (FAILED(Status))
                    return Status;

                KeyFrames Turn;
                if (Arriving)
                    Turn = { Linear(0, Angle), Linear(128, Angle), Eased(556, 0.0, Ease.Get()) };
                else
                    Turn = { Linear(0, 0.0), Eased(128, Angle, Ease.Get()) };

                Animations.push_back({ Page, RotationYPath, std::move(Turn) });
                Animations.push_back({ Page, CenterXPath, { Linear(0, -0.1) } });
                Animations.push_back({ Page, CenterZPath, { Linear(0, -100.0) } });
                Animations.push_back({ Page, OpacityPath, PageFade(Arriving) });
                Eases.push_back(std::move(Ease));
                return S_OK;
            }

            static HRESULT
            TurnElements(
                _In_ wux::IDependencyObject *Page,
                _In_ const std::vector<rt::ComPtr<wux::IUIElement>> &Elements,
                _In_ navabi::NavigationTrigger Trigger,
                _Inout_ std::vector<Animation> &Animations,
                _Inout_ std::vector<rt::ComPtr<navabi::IEasingFunctionBase>> &Eases)
            {
                const bool Arriving = IsArriving(Trigger);
                const DOUBLE Angle = TurnAngle(Trigger);

                Animations.push_back({ Page, OpacityPath, PageFade(Arriving) });

                for (size_t Index = 0; Index < Elements.size(); ++Index)
                {
                    const INT64 Delay = static_cast<INT32>(static_cast<DOUBLE>(Index) * StaggerStepMs);

                    rt::ComPtr<navabi::IEasingFunctionBase> Ease;
                    HRESULT Status = CreateExponentialEase(6.0, Arriving ? navabi::EasingMode_EaseOut : navabi::EasingMode_EaseIn, Ease);
                    if (FAILED(Status))
                        return Status;

                    KeyFrames Turn;
                    KeyFrames Fade;
                    if (Arriving)
                    {
                        Turn = { Linear(0, Angle), Linear(Delay + 64, Angle), Eased(Delay + 278, 0.0, Ease.Get()) };
                        Fade = { Linear(0, 0.0), Linear(Delay + 64, 0.0), Linear(Delay + 65, 1.0) };
                    }
                    else
                    {
                        Turn = { Linear(Delay, 0.0), Eased(Delay + 64, Angle, Ease.Get()) };
                        Fade = { Linear(Delay, 1.0), Linear(Delay + 64, 1.0), Linear(Delay + 65, 0.0) };
                    }

                    Status = GiveProjection(Elements[Index].Get());
                    if (FAILED(Status))
                        return Status;

                    rt::ComPtr<wux::IDependencyObject> Target;
                    Status = Elements[Index].As(Target);
                    if (FAILED(Status))
                        return Status;

                    Animations.push_back({ Target, RotationYPath, std::move(Turn) });
                    Animations.push_back({ Target, CenterXPath, { Linear(0, -0.1) } });
                    Animations.push_back({ Target, CenterZPath, { Linear(0, -100.0) } });
                    Animations.push_back({ Target, OpacityPath, std::move(Fade) });
                    Eases.push_back(std::move(Ease));
                }
                return S_OK;
            }
        };

        class CommonNavigationTransitionInfoFactory final
            : public TransitionInfoFactory<CommonNavigationTransitionInfoFactory,
                                           CommonNavigationTransitionInfo,
                                           navabi::ICommonNavigationTransitionInfo,
                                           navabi::ICommonNavigationTransitionInfoStatics>
        {
        public:
            static const wchar_t *ClassName() { return CommonNavigationTransitionInfo::ClassName(); }

            STDMETHODIMP
            get_IsStaggeringEnabledProperty(
                _Outptr_result_maybenull_ wux::IDependencyProperty **Value) override
            {
                return CopyProperty(IsStaggeringEnabledProperty, Value);
            }

            STDMETHODIMP
            get_IsStaggerElementProperty(
                _Outptr_result_maybenull_ wux::IDependencyProperty **Value) override
            {
                return CopyProperty(IsStaggerElementProperty, Value);
            }

            STDMETHODIMP
            GetIsStaggerElement(
                _In_opt_ wux::IUIElement *Element,
                _Out_ boolean *Result) override
            {
                const HRESULT Status = EnsureCommonProperties();
                return FAILED(Status) ? Status : GetElementFlag(Element, IsStaggerElementProperty.Get(), Result);
            }

            STDMETHODIMP
            SetIsStaggerElement(
                _In_opt_ wux::IUIElement *Element,
                _In_ boolean Value) override
            {
                const HRESULT Status = EnsureCommonProperties();
                return FAILED(Status) ? Status : SetElementFlag(Element, IsStaggerElementProperty.Get(), Value);
            }

        private:
            static HRESULT
            CopyProperty(
                _In_ const rt::ComPtr<wux::IDependencyProperty> &Property,
                _Outptr_result_maybenull_ wux::IDependencyProperty **Value)
            {
                if (!Value)
                    return E_POINTER;
                *Value = nullptr;
                const HRESULT Status = EnsureCommonProperties();
                return FAILED(Status) ? Status : Property.CopyTo(Value);
            }
        };

        /* Continuum: the tapped item flies out of the old page and the marked element lands on the new one */
        std::mutex ContinuumPropertyLock;
        rt::ComPtr<wux::IDependencyProperty> ExitElementProperty;
        rt::ComPtr<wux::IDependencyProperty> IsEntranceElementProperty;
        rt::ComPtr<wux::IDependencyProperty> IsExitElementProperty;
        rt::ComPtr<wux::IDependencyProperty> ExitElementContainerProperty;
        MarkedElements EntranceElements;
        MarkedElements ExitElements;
        MarkedElements ExitContainers;

        HRESULT
        OnContinuumPropertyChanged(
            _In_ wux::IDependencyObject *Object,
            _In_ wux::IDependencyPropertyChangedEventArgs *Args)
        {
            rt::ComPtr<wux::IDependencyProperty> Property;
            rt::ComPtr<IInspectable> NewValue;
            HRESULT Status = ReadChange(Args, Property, NewValue);
            if (FAILED(Status))
                return Status;

            MarkedElements *List;
            if (Property.Get() == IsEntranceElementProperty.Get())
                List = &EntranceElements;
            else if (Property.Get() == IsExitElementProperty.Get())
                List = &ExitElements;
            else if (Property.Get() == ExitElementContainerProperty.Get())
                List = &ExitContainers;
            else
                return S_OK;

            bool Marked;
            Status = ReadFlag(NewValue.Get(), &Marked);
            if (FAILED(Status))
                return Status;
            return List->Update(Object, Marked);
        }

        HRESULT
        EnsureContinuumProperties()
        {
            std::scoped_lock Lock(ContinuumPropertyLock);
            if (ExitElementProperty && IsEntranceElementProperty && IsExitElementProperty && ExitElementContainerProperty)
                return S_OK;

            constexpr PCWSTR Owner = L"Windows.UI.Xaml.Media.Animation.ContinuumNavigationTransitionInfo";

            rt::ComPtr<wux::IPropertyChangedCallback> Changed;
            HRESULT Status = MakeChangedCallback(OnContinuumPropertyChanged, Changed);
            if (FAILED(Status))
                return Status;

            if (!ExitElementProperty)
            {
                Status = RegisterProperty(L"ExitElement", L"Windows.UI.Xaml.UIElement", Owner, false, nullptr, Changed.Get(), ExitElementProperty);
                if (FAILED(Status))
                    return Status;
            }

            struct
            {
                PCWSTR Name;
                rt::ComPtr<wux::IDependencyProperty> *Property;
            } const Flags[] = {
                { L"IsEntranceElement", &IsEntranceElementProperty },
                { L"IsExitElement", &IsExitElementProperty },
                { L"ExitElementContainer", &ExitElementContainerProperty },
            };

            for (const auto &Flag : Flags)
            {
                if (*Flag.Property)
                    continue;

                rt::ComPtr<IInspectable> False;
                Status = BoxBoolean(false, False.Put());
                if (FAILED(Status))
                    return Status;
                Status = RegisterProperty(Flag.Name, L"Windows.Foundation.Boolean", Owner, true, False.Get(), Changed.Get(), *Flag.Property);
                if (FAILED(Status))
                    return Status;
            }
            return S_OK;
        }

        /* Depth first search below Parent for an element whose flag property is set */
        HRESULT
        FindFlaggedChild(
            _In_ wuxm::IVisualTreeHelperStatics *Tree,
            _In_ wux::IDependencyObject *Parent,
            _In_ wux::IDependencyProperty *Property,
            _Out_ rt::ComPtr<wux::IDependencyObject> &Found)
        {
            Found.Reset();

            INT32 Count = 0;
            HRESULT Status = Tree->GetChildrenCount(Parent, &Count);
            if (FAILED(Status))
                return Status;

            for (INT32 Index = 0; Index < Count; ++Index)
            {
                rt::ComPtr<wux::IDependencyObject> Child;
                Status = Tree->GetChild(Parent, Index, Child.Put());
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<IInspectable> Boxed;
                Status = Child->GetValue(Property, Boxed.Put());
                if (FAILED(Status))
                    return Status;

                boolean Flag = FALSE;
                Status = UnboxBoolean(Boxed.Get(), &Flag);
                if (FAILED(Status))
                    return Status;
                if (Flag)
                {
                    Found = std::move(Child);
                    return S_OK;
                }

                Status = FindFlaggedChild(Tree, Child.Get(), Property, Found);
                if (FAILED(Status) || Found)
                    return Status;
            }
            return S_OK;
        }

        class ContinuumNavigationTransitionInfo final
            : public TransitionInfo<ContinuumNavigationTransitionInfo, navabi::IContinuumNavigationTransitionInfo>
        {
        public:
            static const wchar_t *ClassName() { return L"Windows.UI.Xaml.Media.Animation.ContinuumNavigationTransitionInfo"; }

            static HRESULT EnsureProperties() { return EnsureContinuumProperties(); }

            STDMETHODIMP
            get_ExitElement(
                _Outptr_result_maybenull_ wux::IUIElement **Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = nullptr;

                rt::ComPtr<IInspectable> Stored;
                const HRESULT Status = GetPropertyValue(Outer(), ExitElementProperty.Get(), Stored.Put());
                if (FAILED(Status) || !Stored)
                    return Status;
                return Stored->QueryInterface(__uuidof(wux::IUIElement), reinterpret_cast<void **>(Value));
            }

            STDMETHODIMP
            put_ExitElement(
                _In_opt_ wux::IUIElement *Value) override
            {
                return SetPropertyValue(Outer(), ExitElementProperty.Get(), Value);
            }

            STDMETHODIMP
            CreateStoryboards(
                _In_ wux::IUIElement *Element,
                _In_ navabi::NavigationTrigger Trigger,
                _In_ navabi::StoryboardVector *Storyboards) override
            {
                rt::ComPtr<wux::IDependencyObject> Page;
                HRESULT Status = Element->QueryInterface(__uuidof(wux::IDependencyObject), Page.PutVoid());
                if (FAILED(Status))
                    return Status;

                Curves Ease;
                Status = Ease.Create();
                if (FAILED(Status))
                    return Status;

                std::vector<Animation> Animations;
                rt::ComPtr<wux::IUIElement> Flyer;
                try
                {
                    Status = Describe(Element, Page.Get(), Trigger, Ease, Animations, Flyer);
                }
                catch (...)
                {
                    Status = E_OUTOFMEMORY;
                }
                if (FAILED(Status))
                    return Status;

                StoryboardBuilder Builder;
                Status = Builder.Initialize();
                if (FAILED(Status))
                    return Status;
                Status = Builder.AddAnimations(Animations);
                if (FAILED(Status))
                    return Status;

                if (Trigger == navabi::NavigationTrigger_NavigatedTo)
                {
                    Status = Builder.SetTransformOrigin(Page.Get(), { 0.5f, 0.5f });
                    if (FAILED(Status))
                        return Status;
                }
                else if (Trigger == navabi::NavigationTrigger_NavigatingAway && Flyer)
                {
                    rt::ComPtr<wux::IDependencyObject> Origin;
                    Status = Flyer.As(Origin);
                    if (FAILED(Status))
                        return Status;
                    Status = Builder.SetTransformOrigin(Origin.Get(), { 0.0f, 1.0f });
                    if (FAILED(Status))
                        return Status;
                }

                Status = Builder.BlockHitTesting(Page.Get());
                if (FAILED(Status))
                    return Status;
                return Builder.AppendTo(Storyboards);
            }

        private:
            /* The easing curves the continuum frames use */
            struct Curves
            {
                rt::ComPtr<navabi::IEasingFunctionBase> Power;
                rt::ComPtr<navabi::IEasingFunctionBase> Circle;
                rt::ComPtr<navabi::IEasingFunctionBase> In2;
                rt::ComPtr<navabi::IEasingFunctionBase> In6;
                rt::ComPtr<navabi::IEasingFunctionBase> Out4;
                rt::ComPtr<navabi::IEasingFunctionBase> Out6;
                rt::ComPtr<navabi::IEasingFunctionBase> Out8;
                rt::ComPtr<navabi::IEasingFunctionBase> InOut;

                HRESULT
                Create()
                {
                    HRESULT Status = CreatePowerEase(2.0, navabi::EasingMode_EaseOut, Power);
                    if (SUCCEEDED(Status))
                        Status = CreateCircleEase(navabi::EasingMode_EaseOut, Circle);
                    if (SUCCEEDED(Status))
                        Status = CreateExponentialEase(2.0, navabi::EasingMode_EaseIn, In2);
                    if (SUCCEEDED(Status))
                        Status = CreateExponentialEase(6.0, navabi::EasingMode_EaseIn, In6);
                    if (SUCCEEDED(Status))
                        Status = CreateExponentialEase(4.0, navabi::EasingMode_EaseOut, Out4);
                    if (SUCCEEDED(Status))
                        Status = CreateExponentialEase(6.0, navabi::EasingMode_EaseOut, Out6);
                    if (SUCCEEDED(Status))
                        Status = CreateExponentialEase(8.0, navabi::EasingMode_EaseOut, Out8);
                    if (SUCCEEDED(Status))
                        Status = CreateExponentialEase(0.75, navabi::EasingMode_EaseInOut, InOut);
                    return Status;
                }
            };

            /* Gives the flying element a projection and returns it as an animation target */
            static HRESULT
            PrepareFlyer(
                _In_ wux::IUIElement *Flyer,
                _Out_ rt::ComPtr<wux::IDependencyObject> &Target)
            {
                HRESULT Status = GiveProjection(Flyer);
                if (FAILED(Status))
                    return Status;
                return Flyer->QueryInterface(__uuidof(wux::IDependencyObject), Target.PutVoid());
            }

            HRESULT
            Describe(
                _In_ wux::IUIElement *Element,
                _In_ wux::IDependencyObject *Page,
                _In_ navabi::NavigationTrigger Trigger,
                _In_ const Curves &Ease,
                _Inout_ std::vector<Animation> &Animations,
                _Out_ rt::ComPtr<wux::IUIElement> &Flyer)
            {
                Flyer.Reset();
                rt::ComPtr<wux::IDependencyObject> Target;
                HRESULT Status;

                switch (Trigger)
                {
                    case navabi::NavigationTrigger_NavigatedTo:
                    {
                        const KeyFrames Grow = { Eased(267, 0.9, Ease.Circle.Get()), Eased(617, 1.0, Ease.Circle.Get()) };
                        Animations.push_back({ Page, ScaleXPath, Grow });
                        Animations.push_back({ Page, ScaleYPath, Grow });
                        Animations.push_back({ Page, OpacityPath, { Linear(0, 0.0), Linear(266, 0.0), Linear(267, 1.0) } });

                        Status = FindEntranceElement(Element, Flyer);
                        if (FAILED(Status) || !Flyer)
                            return Status;
                        Status = PrepareFlyer(Flyer.Get(), Target);
                        if (FAILED(Status))
                            return Status;

                        const KeyFrames Land = { Linear(267, 1.5), Eased(617, 1.0, Ease.Power.Get()) };
                        Animations.push_back({ Target, CenterXPath, { Linear(267, 0.0) } });
                        Animations.push_back({ Target, CenterYPath, { Linear(267, 1.0) } });
                        Animations.push_back({ Target, CenterZPath, { Linear(267, 0.0) } });
                        Animations.push_back({ Target, RotationXPath, { Linear(267, -50.0), Eased(617, 0.0, Ease.Power.Get()) } });
                        Animations.push_back(
                            { Target, TranslateYPath, { Linear(267, 200.0), Eased(367, -40.0, Ease.Out8.Get()), Eased(617, 0.0, Ease.InOut.Get()) } });
                        Animations.push_back({ Target, ScaleXPath, Land });
                        Animations.push_back({ Target, ScaleYPath, Land });
                        Animations.push_back({ Target, OpacityPath, { Linear(0, 0.0), Linear(267, 0.0), Eased(434, 1.0, Ease.Out6.Get()) } });
                        return S_OK;
                    }

                    case navabi::NavigationTrigger_NavigatingAway:
                    {
                        Animations.push_back(
                            { Page, OpacityPath, { Linear(0, 1.0), Linear(0, 1.0), Linear(120, 1.0), Eased(250, 0.0, Ease.Circle.Get()) } });

                        Status = FindExitElement(Element, Flyer);
                        if (FAILED(Status) || !Flyer)
                            return Status;
                        Status = PrepareFlyer(Flyer.Get(), Target);
                        if (FAILED(Status))
                            return Status;

                        const KeyFrames Swell = { Linear(0, 1.0), Eased(120, 1.5, Ease.In6.Get()) };
                        Animations.push_back({ Target, CenterXPath, { Linear(0, 0.0) } });
                        Animations.push_back({ Target, CenterYPath, { Linear(0, 1.0) } });
                        Animations.push_back({ Target, CenterZPath, { Linear(0, 0.0) } });
                        Animations.push_back({ Target, RotationXPath, { Linear(0, 0.0), Eased(120, 80.0, Ease.In2.Get()) } });
                        Animations.push_back({ Target, TranslateYPath, { Linear(0, 0.0), Eased(120, 200.0, Ease.In6.Get()) } });
                        Animations.push_back({ Target, ScaleXPath, Swell });
                        Animations.push_back({ Target, ScaleYPath, Swell });
                        Animations.push_back({ Target, OpacityPath, { Linear(0, 1.0), Linear(0, 1.0), Linear(100, 1.0), Linear(120, 0.0) } });
                        return S_OK;
                    }

                    case navabi::NavigationTrigger_BackNavigatedTo:
                    {
                        Animations.push_back(
                            { Page, OpacityPath, { Linear(0, 0.0), Eased(267, 0.0, Ease.Circle.Get()), Eased(617, 1.0, Ease.Circle.Get()) } });

                        Status = FindExitElement(Element, Flyer);
                        if (FAILED(Status) || !Flyer)
                            return Status;
                        Status = PrepareFlyer(Flyer.Get(), Target);
                        if (FAILED(Status))
                            return Status;

                        Animations.push_back({ Target, CenterXPath, { Linear(267, 0.0) } });
                        Animations.push_back({ Target, CenterYPath, { Linear(267, 0.0) } });
                        Animations.push_back({ Target, CenterZPath, { Linear(267, 0.0) } });
                        Animations.push_back({ Target, RotationXPath, { Linear(267, -90.0), Eased(467, 0.0, Ease.Out4.Get()) } });
                        Animations.push_back({ Target, TranslateYPath, { Linear(267, -20.0), Eased(467, 0.0, Ease.Out4.Get()) } });
                        Animations.push_back({ Target, OpacityPath, { Linear(0, 0.0), Linear(266, 0.0), Linear(267, 1.0) } });
                        return S_OK;
                    }

                    case navabi::NavigationTrigger_BackNavigatingAway:
                        Animations.push_back({ Page, TranslateYPath, { Linear(0, 0.0), Eased(250, 200.0, Ease.In6.Get()) } });
                        Animations.push_back({ Page, OpacityPath, { Linear(0, 1.0), Linear(0, 1.0), Linear(240, 1.0), Linear(250, 0.0) } });
                        return S_OK;

                    default:
                        return S_OK;
                }
            }

            /* First live entrance element inside the page */
            static HRESULT
            FindEntranceElement(
                _In_ wux::IUIElement *Page,
                _Out_ rt::ComPtr<wux::IUIElement> &Found)
            {
                Found.Reset();

                std::vector<rt::ComPtr<IWeakReference>> Marked;
                HRESULT Status = EntranceElements.Snapshot(Marked);
                if (FAILED(Status))
                    return Status;

                for (const auto &Weak : Marked)
                {
                    rt::ComPtr<wux::IUIElement> Element;
                    Status = ResolveWeak(Weak.Get(), Element);
                    if (FAILED(Status))
                        return Status;
                    if (!Element)
                        continue;

                    bool Inside = false;
                    Status = IsAncestor(Page, Element.Get(), &Inside);
                    if (FAILED(Status))
                        return Status;
                    if (Inside)
                    {
                        Found = std::move(Element);
                        return S_OK;
                    }
                }
                return S_OK;
            }

            /*
             * The ExitElement property wins. Otherwise the newest exit container inside the page gives
             * the flagged element within the item it last interacted with.
             */
            HRESULT
            FindExitElement(
                _In_ wux::IUIElement *Page,
                _Out_ rt::ComPtr<wux::IUIElement> &Found)
            {
                HRESULT Status = get_ExitElement(Found.Put());
                if (FAILED(Status) || Found)
                    return Status;

                rt::ComPtr<wuxm::IVisualTreeHelperStatics> Tree;
                Status = GetStatics(L"Windows.UI.Xaml.Media.VisualTreeHelper", Tree);
                if (FAILED(Status))
                    return Status;

                std::vector<rt::ComPtr<IWeakReference>> Containers;
                Status = ExitContainers.Snapshot(Containers);
                if (FAILED(Status))
                    return Status;

                for (auto Weak = Containers.rbegin(); Weak != Containers.rend(); ++Weak)
                {
                    rt::ComPtr<wuxc::IListViewBase> List;
                    Status = ResolveWeak(Weak->Get(), List);
                    if (FAILED(Status))
                        return Status;
                    if (!List)
                        continue;

                    bool Inside = false;
                    Status = IsAncestor(Page, List.Get(), &Inside);
                    if (FAILED(Status))
                        return Status;
                    if (!Inside)
                        continue;

                    rt::ComPtr<navabi::IListViewLastInteraction> Interaction;
                    Status = List.As(Interaction);
                    if (FAILED(Status))
                        return Status;

                    rt::ComPtr<wuxcp::ISelectorItem> Item;
                    Status = Interaction->GetLastInteractionItem(Item.Put());
                    if (FAILED(Status))
                        return Status;
                    if (!Item)
                        continue;

                    rt::ComPtr<wux::IDependencyObject> ItemObject;
                    Status = Item.As(ItemObject);
                    if (FAILED(Status))
                        return Status;

                    rt::ComPtr<wux::IDependencyObject> Flagged;
                    Status = FindFlaggedChild(Tree.Get(), ItemObject.Get(), IsExitElementProperty.Get(), Flagged);
                    if (FAILED(Status))
                        return Status;
                    if (Flagged)
                        return Flagged.As(Found);
                }
                return S_OK;
            }
        };

        class ContinuumNavigationTransitionInfoFactory final
            : public TransitionInfoFactory<ContinuumNavigationTransitionInfoFactory,
                                           ContinuumNavigationTransitionInfo,
                                           navabi::IContinuumNavigationTransitionInfo,
                                           navabi::IContinuumNavigationTransitionInfoStatics>
        {
        public:
            static const wchar_t *ClassName() { return ContinuumNavigationTransitionInfo::ClassName(); }

            STDMETHODIMP
            get_ExitElementProperty(
                _Outptr_result_maybenull_ wux::IDependencyProperty **Value) override
            {
                return CopyProperty(ExitElementProperty, Value);
            }

            STDMETHODIMP
            get_IsEntranceElementProperty(
                _Outptr_result_maybenull_ wux::IDependencyProperty **Value) override
            {
                return CopyProperty(IsEntranceElementProperty, Value);
            }

            STDMETHODIMP
            GetIsEntranceElement(
                _In_opt_ wux::IUIElement *Element,
                _Out_ boolean *Result) override
            {
                const HRESULT Status = EnsureContinuumProperties();
                return FAILED(Status) ? Status : GetElementFlag(Element, IsEntranceElementProperty.Get(), Result);
            }

            STDMETHODIMP
            SetIsEntranceElement(
                _In_opt_ wux::IUIElement *Element,
                _In_ boolean Value) override
            {
                const HRESULT Status = EnsureContinuumProperties();
                return FAILED(Status) ? Status : SetElementFlag(Element, IsEntranceElementProperty.Get(), Value);
            }

            STDMETHODIMP
            get_IsExitElementProperty(
                _Outptr_result_maybenull_ wux::IDependencyProperty **Value) override
            {
                return CopyProperty(IsExitElementProperty, Value);
            }

            STDMETHODIMP
            GetIsExitElement(
                _In_opt_ wux::IUIElement *Element,
                _Out_ boolean *Result) override
            {
                const HRESULT Status = EnsureContinuumProperties();
                return FAILED(Status) ? Status : GetElementFlag(Element, IsExitElementProperty.Get(), Result);
            }

            STDMETHODIMP
            SetIsExitElement(
                _In_opt_ wux::IUIElement *Element,
                _In_ boolean Value) override
            {
                const HRESULT Status = EnsureContinuumProperties();
                return FAILED(Status) ? Status : SetElementFlag(Element, IsExitElementProperty.Get(), Value);
            }

            STDMETHODIMP
            get_ExitElementContainerProperty(
                _Outptr_result_maybenull_ wux::IDependencyProperty **Value) override
            {
                return CopyProperty(ExitElementContainerProperty, Value);
            }

            STDMETHODIMP
            GetExitElementContainer(
                _In_opt_ wuxc::IListViewBase *Element,
                _Out_ boolean *Result) override
            {
                const HRESULT Status = EnsureContinuumProperties();
                return FAILED(Status) ? Status : GetElementFlag(Element, ExitElementContainerProperty.Get(), Result);
            }

            STDMETHODIMP
            SetExitElementContainer(
                _In_opt_ wuxc::IListViewBase *Element,
                _In_ boolean Value) override
            {
                const HRESULT Status = EnsureContinuumProperties();
                return FAILED(Status) ? Status : SetElementFlag(Element, ExitElementContainerProperty.Get(), Value);
            }

        private:
            static HRESULT
            CopyProperty(
                _In_ const rt::ComPtr<wux::IDependencyProperty> &Property,
                _Outptr_result_maybenull_ wux::IDependencyProperty **Value)
            {
                if (!Value)
                    return E_POINTER;
                *Value = nullptr;
                const HRESULT Status = EnsureContinuumProperties();
                return FAILED(Status) ? Status : Property.CopyTo(Value);
            }
        };
    }

    HRESULT
    ClearStaggerElements()
    {
        return StaggerElements.Prune();
    }

    HRESULT
    ClearContinuumElements()
    {
        HRESULT Status = ExitElements.Prune();
        if (FAILED(Status))
            return Status;
        Status = EntranceElements.Prune();
        if (FAILED(Status))
            return Status;
        return ExitContainers.Prune();
    }
}

namespace phone
{
    HRESULT
    CreateCommonNavigationTransitionInfoFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<nav::CommonNavigationTransitionInfoFactory>(Factory);
    }

    HRESULT
    CreateContinuumNavigationTransitionInfoFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<nav::ContinuumNavigationTransitionInfoFactory>(Factory);
    }
}
