/*
 * PROJECT:     ReactOS Windows.UI.Xaml.Phone
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Page navigation transitions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "nav.hpp"

namespace phone::nav
{
    namespace
    {
        constexpr IID IID_Projection = { 0xb3443557, 0x7f39, 0x4d04, { 0xa8, 0x9c, 0x84, 0x43, 0x38, 0xca, 0xc8, 0x97 } };

        constexpr PCWSTR AnimationNamespace = L"Windows.UI.Xaml.Media.Animation.";

        template <class Interface>
        HRESULT
        ActivateAnimation(
            _In_z_ PCWSTR Name,
            _Out_ rt::ComPtr<Interface> &Instance)
        {
            std::wstring ClassName;
            try
            {
                ClassName = std::wstring(AnimationNamespace) + Name;
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return Activate(ClassName.c_str(), Instance);
        }

        constexpr navabi::KeyTime
        KeyTimeOf(
            _In_ INT64 Milliseconds)
        {
            return { { Milliseconds * 10000 } };
        }

        HRESULT
        CreateDoubleKeyFrame(
            _In_ const KeyFrame &Frame,
            _Out_ rt::ComPtr<navabi::IDoubleKeyFrame> &Result)
        {
            HRESULT Status;
            switch (Frame.Kind)
            {
                case FrameKind::Discrete:
                    Status = ActivateAnimation(L"DiscreteDoubleKeyFrame", Result);
                    break;

                case FrameKind::Eased:
                {
                    rt::ComPtr<navabi::IEasingDoubleKeyFrame> Easing;
                    Status = ActivateAnimation(L"EasingDoubleKeyFrame", Easing);
                    if (SUCCEEDED(Status))
                        Status = Easing->put_EasingFunction(Frame.Ease);
                    if (SUCCEEDED(Status))
                        Status = Easing.As(Result);
                    break;
                }

                case FrameKind::Spline:
                {
                    rt::ComPtr<navabi::IKeySpline> Curve;
                    Status = ActivateAnimation(L"KeySpline", Curve);
                    if (SUCCEEDED(Status))
                        Status = Curve->put_ControlPoint1(Frame.Control1);
                    if (SUCCEEDED(Status))
                        Status = Curve->put_ControlPoint2(Frame.Control2);

                    rt::ComPtr<navabi::ISplineDoubleKeyFrame> Spline;
                    if (SUCCEEDED(Status))
                        Status = ActivateAnimation(L"SplineDoubleKeyFrame", Spline);
                    if (SUCCEEDED(Status))
                        Status = Spline->put_KeySpline(Curve.Get());
                    if (SUCCEEDED(Status))
                        Status = Spline.As(Result);
                    break;
                }

                default:
                    Status = ActivateAnimation(L"LinearDoubleKeyFrame", Result);
                    break;
            }
            if (FAILED(Status))
                return Status;

            Status = Result->put_KeyTime(KeyTimeOf(Frame.Milliseconds));
            if (FAILED(Status))
                return Status;
            return Result->put_Value(Frame.Value);
        }
    }

    HRESULT
    StoryboardBuilder::Initialize()
    {
        HRESULT Status = GetStatics(L"Windows.UI.Xaml.Media.Animation.Storyboard", m_Statics);
        if (FAILED(Status))
            return Status;
        Status = ActivateAnimation(L"Storyboard", m_Storyboard);
        if (FAILED(Status))
            return Status;
        return m_Storyboard->get_Children(m_Children.Put());
    }

    HRESULT
    StoryboardBuilder::AddTimeline(
        _In_ IInspectable *Animation,
        _In_ wux::IDependencyObject *Target,
        _In_z_ PCWSTR Path)
    {
        rt::ComPtr<navabi::ITimeline> Timeline;
        HRESULT Status = Animation->QueryInterface(__uuidof(navabi::ITimeline), Timeline.PutVoid());
        if (FAILED(Status))
            return Status;
        Status = m_Statics->SetTarget(Timeline.Get(), Target);
        if (FAILED(Status))
            return Status;
        Status = m_Statics->SetTargetProperty(Timeline.Get(), rt::StringReference(Path).Get());
        if (FAILED(Status))
            return Status;
        return m_Children->Append(Timeline.Get());
    }

    HRESULT
    StoryboardBuilder::AddAnimation(
        _In_ wux::IDependencyObject *Target,
        _In_z_ PCWSTR Path,
        _In_ const KeyFrames &Frames)
    {
        rt::ComPtr<navabi::IDoubleAnimationUsingKeyFrames> Animation;
        HRESULT Status = ActivateAnimation(L"DoubleAnimationUsingKeyFrames", Animation);
        if (FAILED(Status))
            return Status;

        rt::ComPtr<navabi::DoubleKeyFrameVector> List;
        Status = Animation->get_KeyFrames(List.Put());
        if (FAILED(Status))
            return Status;

        for (const KeyFrame &Frame : Frames)
        {
            rt::ComPtr<navabi::IDoubleKeyFrame> Created;
            Status = CreateDoubleKeyFrame(Frame, Created);
            if (FAILED(Status))
                return Status;
            Status = List->Append(Created.Get());
            if (FAILED(Status))
                return Status;
        }
        return AddTimeline(Animation.Get(), Target, Path);
    }

    HRESULT
    StoryboardBuilder::AddAnimations(
        _In_ const std::vector<Animation> &Animations)
    {
        for (const Animation &Item : Animations)
        {
            const HRESULT Status = AddAnimation(Item.Target.Get(), Item.Path, Item.Frames);
            if (FAILED(Status))
                return Status;
        }
        return S_OK;
    }

    HRESULT
    StoryboardBuilder::BlockHitTesting(
        _In_ wux::IDependencyObject *Target)
    {
        rt::ComPtr<navabi::IObjectAnimationUsingKeyFrames> Animation;
        HRESULT Status = ActivateAnimation(L"ObjectAnimationUsingKeyFrames", Animation);
        if (FAILED(Status))
            return Status;

        rt::ComPtr<navabi::IObjectKeyFrame> Frame;
        Status = ActivateAnimation(L"DiscreteObjectKeyFrame", Frame);
        if (FAILED(Status))
            return Status;

        rt::ComPtr<IInspectable> False;
        Status = BoxBoolean(false, False.Put());
        if (FAILED(Status))
            return Status;
        Status = Frame->put_KeyTime(KeyTimeOf(0));
        if (FAILED(Status))
            return Status;
        Status = Frame->put_Value(False.Get());
        if (FAILED(Status))
            return Status;

        rt::ComPtr<navabi::ObjectKeyFrameVector> List;
        Status = Animation->get_KeyFrames(List.Put());
        if (FAILED(Status))
            return Status;
        Status = List->Append(Frame.Get());
        if (FAILED(Status))
            return Status;
        return AddTimeline(Animation.Get(), Target, L"UIElement.IsHitTestVisible");
    }

    HRESULT
    StoryboardBuilder::SetTransformOrigin(
        _In_ wux::IDependencyObject *Target,
        _In_ wf::Point Origin)
    {
        rt::ComPtr<navabi::IPointAnimation> Animation;
        HRESULT Status = ActivateAnimation(L"PointAnimation", Animation);
        if (FAILED(Status))
            return Status;

        rt::ComPtr<navabi::ITimeline> Timeline;
        Status = Animation.As(Timeline);
        if (FAILED(Status))
            return Status;
        Status = m_Statics->SetTarget(Timeline.Get(), Target);
        if (FAILED(Status))
            return Status;
        Status = m_Statics->SetTargetProperty(Timeline.Get(), rt::StringReference(L"(UIElement.TransitionTarget).TransformOrigin").Get());
        if (FAILED(Status))
            return Status;

        rt::ComPtr<IInspectable> Boxed;
        Status = BoxPoint(Origin, Boxed.Put());
        if (FAILED(Status))
            return Status;
        rt::ComPtr<navabi::PointReference> To;
        Status = Boxed.As(To);
        if (FAILED(Status))
            return Status;
        Status = Animation->put_To(To.Get());
        if (FAILED(Status))
            return Status;

        /* Zero length, so the origin is in place before the first frame */
        Status = Timeline->put_Duration({ { 0 }, navabi::DurationType_TimeSpan });
        if (FAILED(Status))
            return Status;
        return m_Children->Append(Timeline.Get());
    }

    HRESULT
    StoryboardBuilder::AppendTo(
        _In_ navabi::StoryboardVector *Storyboards)
    {
        return Storyboards->Append(m_Storyboard.Get());
    }

    HRESULT
    CreateExponentialEase(
        _In_ DOUBLE Exponent,
        _In_ navabi::EasingMode Mode,
        _Out_ rt::ComPtr<navabi::IEasingFunctionBase> &Ease)
    {
        Ease.Reset();
        rt::ComPtr<navabi::IExponentialEase> Exponential;
        HRESULT Status = ActivateAnimation(L"ExponentialEase", Exponential);
        if (FAILED(Status))
            return Status;
        Status = Exponential->put_Exponent(Exponent);
        if (FAILED(Status))
            return Status;
        Status = Exponential.As(Ease);
        if (FAILED(Status))
            return Status;
        return Ease->put_EasingMode(Mode);
    }

    HRESULT
    CreatePowerEase(
        _In_ DOUBLE Power,
        _In_ navabi::EasingMode Mode,
        _Out_ rt::ComPtr<navabi::IEasingFunctionBase> &Ease)
    {
        Ease.Reset();
        rt::ComPtr<navabi::IPowerEase> PowerEase;
        HRESULT Status = ActivateAnimation(L"PowerEase", PowerEase);
        if (FAILED(Status))
            return Status;
        Status = PowerEase->put_Power(Power);
        if (FAILED(Status))
            return Status;
        Status = PowerEase.As(Ease);
        if (FAILED(Status))
            return Status;
        return Ease->put_EasingMode(Mode);
    }

    HRESULT
    CreateCircleEase(
        _In_ navabi::EasingMode Mode,
        _Out_ rt::ComPtr<navabi::IEasingFunctionBase> &Ease)
    {
        Ease.Reset();
        HRESULT Status = ActivateAnimation(L"CircleEase", Ease);
        if (FAILED(Status))
            return Status;
        return Ease->put_EasingMode(Mode);
    }

    HRESULT
    GiveProjection(
        _In_ wux::IUIElement *Element)
    {
        rt::ComPtr<IInspectable> Projection;
        HRESULT Status = RoActivateInstance(rt::StringReference(L"Windows.UI.Xaml.Media.PlaneProjection").Get(), Projection.Put());
        if (FAILED(Status))
            return Status;

        rt::ComPtr<IInspectable> AsProjection;
        Status = Projection->QueryInterface(IID_Projection, AsProjection.PutVoid());
        if (FAILED(Status))
            return Status;
        return Element->put_Projection(reinterpret_cast<wuxm::IProjection *>(AsProjection.Get()));
    }

    HRESULT
    IsAncestor(
        _In_ IInspectable *Ancestor,
        _In_ IInspectable *Element,
        _Out_ bool *Result)
    {
        *Result = false;

        rt::ComPtr<wuxm::IVisualTreeHelperStatics> Tree;
        HRESULT Status = GetStatics(L"Windows.UI.Xaml.Media.VisualTreeHelper", Tree);
        if (FAILED(Status))
            return Status;

        rt::ComPtr<wux::IFrameworkElement> Wanted;
        Status = Ancestor->QueryInterface(__uuidof(wux::IFrameworkElement), Wanted.PutVoid());
        if (FAILED(Status))
            return Status;

        rt::ComPtr<wux::IDependencyObject> Current;
        Status = Element->QueryInterface(__uuidof(wux::IDependencyObject), Current.PutVoid());
        if (FAILED(Status))
            return Status;

        for (;;)
        {
            rt::ComPtr<wux::IDependencyObject> Parent;
            Status = Tree->GetParent(Current.Get(), Parent.Put());
            if (FAILED(Status) || !Parent)
                return Status;

            rt::ComPtr<wux::IFrameworkElement> ParentElement;
            Status = Parent.As(ParentElement);
            if (FAILED(Status))
                return Status;
            if (ParentElement.Get() == Wanted.Get())
            {
                *Result = true;
                return S_OK;
            }
            Current = std::move(Parent);
        }
    }

    HRESULT
    MarkedElements::Update(
        _In_ wux::IDependencyObject *Element,
        _In_ bool Marked)
    {
        std::scoped_lock Lock(m_Lock);

        for (auto Entry = m_Items.begin(); Entry != m_Items.end(); ++Entry)
        {
            rt::ComPtr<wux::IDependencyObject> Alive;
            const HRESULT Status = ResolveWeak(Entry->Get(), Alive);
            if (FAILED(Status))
                return Status;
            if (Alive.Get() == Element)
            {
                m_Items.erase(Entry);
                break;
            }
        }

        if (!Marked)
            return S_OK;

        rt::ComPtr<IWeakReferenceSource> Source;
        HRESULT Status = Element->QueryInterface(__uuidof(IWeakReferenceSource), Source.PutVoid());
        if (FAILED(Status))
            return Status;

        rt::ComPtr<IWeakReference> Weak;
        Status = Source->GetWeakReference(Weak.Put());
        if (FAILED(Status))
            return Status;

        try
        {
            m_Items.push_back(std::move(Weak));
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }

    HRESULT
    MarkedElements::Snapshot(
        _Out_ std::vector<rt::ComPtr<IWeakReference>> &Items)
    {
        std::scoped_lock Lock(m_Lock);
        try
        {
            Items = m_Items;
        }
        catch (...)
        {
            Items.clear();
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }

    HRESULT
    MarkedElements::Prune()
    {
        std::scoped_lock Lock(m_Lock);

        auto Entry = m_Items.begin();
        while (Entry != m_Items.end())
        {
            rt::ComPtr<wux::IDependencyObject> Alive;
            const HRESULT Status = ResolveWeak(Entry->Get(), Alive);
            if (FAILED(Status))
                return Status;
            if (Alive)
                ++Entry;
            else
                Entry = m_Items.erase(Entry);
        }
        return S_OK;
    }

    HRESULT
    MakeChangedCallback(
        _In_ HRESULT (*Handler)(wux::IDependencyObject *, wux::IDependencyPropertyChangedEventArgs *),
        _Out_ rt::ComPtr<wux::IPropertyChangedCallback> &Callback)
    {
        Callback = MakeCallback<wux::IPropertyChangedCallback>(
            [Handler](wux::IDependencyObject *Object, wux::IDependencyPropertyChangedEventArgs *Args) -> HRESULT {
                return Handler(Object, Args);
            });
        return Callback ? S_OK : E_OUTOFMEMORY;
    }

    HRESULT
    ReadChange(
        _In_ wux::IDependencyPropertyChangedEventArgs *Args,
        _Out_ rt::ComPtr<wux::IDependencyProperty> &Property,
        _Out_ rt::ComPtr<IInspectable> &NewValue)
    {
        Property.Reset();
        NewValue.Reset();
        const HRESULT Status = Args->get_Property(Property.Put());
        if (FAILED(Status))
            return Status;
        return Args->get_NewValue(NewValue.Put());
    }

    HRESULT
    ReadFlag(
        _In_opt_ IInspectable *NewValue,
        _Out_ bool *Value)
    {
        *Value = false;
        if (!NewValue)
            return E_NOINTERFACE;

        rt::ComPtr<wf::IPropertyValue> Property;
        HRESULT Status = NewValue->QueryInterface(__uuidof(wf::IPropertyValue), Property.PutVoid());
        if (FAILED(Status))
            return Status;

        boolean Flag = FALSE;
        Status = Property->GetBoolean(&Flag);
        if (SUCCEEDED(Status))
            *Value = Flag != FALSE;
        return Status;
    }

    HRESULT
    GetElementFlag(
        _In_opt_ IInspectable *Element,
        _In_ wux::IDependencyProperty *Property,
        _Out_ boolean *Result)
    {
        if (!Result)
            return E_POINTER;
        *Result = FALSE;
        if (!Element)
            return E_INVALIDARG;

        rt::ComPtr<IInspectable> Boxed;
        const HRESULT Status = GetPropertyValue(Element, Property, Boxed.Put());
        if (FAILED(Status))
            return Status;
        return UnboxBoolean(Boxed.Get(), Result);
    }

    HRESULT
    SetElementFlag(
        _In_opt_ IInspectable *Element,
        _In_ wux::IDependencyProperty *Property,
        _In_ boolean Value)
    {
        if (!Element)
            return E_INVALIDARG;

        rt::ComPtr<IInspectable> Boxed;
        const HRESULT Status = BoxBoolean(Value != FALSE, Boxed.Put());
        if (FAILED(Status))
            return Status;
        return SetPropertyValue(Element, Property, Boxed.Get());
    }

    namespace
    {
        /* Suppress: the page changes without any animation */
        class SuppressNavigationTransitionInfo final
            : public TransitionInfo<SuppressNavigationTransitionInfo, navabi::ISuppressNavigationTransitionInfo>
        {
        public:
            static const wchar_t *ClassName() { return L"Windows.UI.Xaml.Media.Animation.SuppressNavigationTransitionInfo"; }

            STDMETHODIMP
            CreateStoryboards(
                _In_ wux::IUIElement *Element,
                _In_ navabi::NavigationTrigger Trigger,
                _In_ navabi::StoryboardVector *Storyboards) override
            {
                UNREFERENCED_PARAMETER(Element);
                UNREFERENCED_PARAMETER(Trigger);
                UNREFERENCED_PARAMETER(Storyboards);
                return S_OK;
            }
        };

        class SuppressNavigationTransitionInfoFactory final
            : public TransitionInfoFactory<SuppressNavigationTransitionInfoFactory,
                                           SuppressNavigationTransitionInfo,
                                           navabi::ISuppressNavigationTransitionInfo>
        {
        public:
            static const wchar_t *ClassName() { return SuppressNavigationTransitionInfo::ClassName(); }
        };

        /* Slide: a short fade with a slide from the side the effect names, or a rise from the bottom */
        std::mutex SlidePropertyLock;
        rt::ComPtr<wux::IDependencyProperty> EffectProperty;

        class SlideNavigationTransitionInfo final
            : public TransitionInfo<SlideNavigationTransitionInfo, navabi::ISlideNavigationTransitionInfo, navabi::ISlideNavigationTransitionInfo2>
        {
        public:
            static const wchar_t *ClassName() { return L"Windows.UI.Xaml.Media.Animation.SlideNavigationTransitionInfo"; }

            static HRESULT
            EnsureProperties()
            {
                std::scoped_lock Lock(SlidePropertyLock);
                if (EffectProperty)
                    return S_OK;

                rt::ComPtr<IInspectable> FromBottom;
                const HRESULT Status = BoxInt32(navabi::SlideNavigationTransitionEffect_FromBottom, FromBottom.Put());
                if (FAILED(Status))
                    return Status;
                return RegisterProperty(L"Effect",
                                        L"Windows.UI.Xaml.Media.Animation.SlideNavigationTransitionEffect",
                                        ClassName(),
                                        false,
                                        FromBottom.Get(),
                                        nullptr,
                                        EffectProperty);
            }

            STDMETHODIMP
            get_Effect(
                _Out_ navabi::SlideNavigationTransitionEffect *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = navabi::SlideNavigationTransitionEffect_FromBottom;

                rt::ComPtr<IInspectable> Boxed;
                HRESULT Status = GetPropertyValue(Outer(), EffectProperty.Get(), Boxed.Put());
                if (FAILED(Status) || !Boxed)
                    return Status;

                rt::ComPtr<wf::IPropertyValue> Property;
                Status = Boxed.As(Property);
                if (FAILED(Status))
                    return Status;

                INT32 Raw = 0;
                Status = Property->GetInt32(&Raw);
                if (SUCCEEDED(Status))
                    *Value = static_cast<navabi::SlideNavigationTransitionEffect>(Raw);
                return Status;
            }

            STDMETHODIMP
            put_Effect(
                _In_ navabi::SlideNavigationTransitionEffect Value) override
            {
                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = BoxInt32(Value, Boxed.Put());
                if (FAILED(Status))
                    return Status;
                return SetPropertyValue(Outer(), EffectProperty.Get(), Boxed.Get());
            }

            STDMETHODIMP
            CreateStoryboards(
                _In_ wux::IUIElement *Element,
                _In_ navabi::NavigationTrigger Trigger,
                _In_ navabi::StoryboardVector *Storyboards) override
            {
                StoryboardBuilder Builder;
                HRESULT Status = Builder.Initialize();
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<wux::IDependencyObject> Target;
                Status = Element->QueryInterface(__uuidof(wux::IDependencyObject), Target.PutVoid());
                if (FAILED(Status))
                    return Status;

                navabi::SlideNavigationTransitionEffect Effect;
                Status = get_Effect(&Effect);
                if (FAILED(Status))
                    return Status;

                KeyFrames Fade;
                KeyFrames Move;
                PCWSTR MovePath;
                rt::ComPtr<navabi::IEasingFunctionBase> Ease;

                if (Effect == navabi::SlideNavigationTransitionEffect_FromLeft || Effect == navabi::SlideNavigationTransitionEffect_FromRight)
                {
                    const DOUBLE Side = (Effect == navabi::SlideNavigationTransitionEffect_FromLeft) ? 1.0 : -1.0;
                    MovePath = TranslateXPath;
                    switch (Trigger)
                    {
                        case navabi::NavigationTrigger_NavigatingAway:
                            Fade = { Discrete(0, 1.0), Discrete(150, 0.0) };
                            Move = { Discrete(0, 0.0), Spline(150, Side * 150.0, 0.7f, 0.0f, 1.0f, 0.5f) };
                            break;
                        case navabi::NavigationTrigger_NavigatedTo:
                            Fade = { Discrete(0, 0.0), Discrete(150, 1.0) };
                            Move = { Discrete(150, Side * -200.0), Spline(450, 0.0, 0.1f, 0.9f, 0.2f, 1.0f) };
                            break;
                        case navabi::NavigationTrigger_BackNavigatingAway:
                            Fade = { Discrete(0, 1.0), Discrete(150, 0.0) };
                            Move = { Discrete(0, 0.0), Spline(150, Side * -200.0, 0.7f, 0.0f, 1.0f, 0.5f) };
                            break;
                        case navabi::NavigationTrigger_BackNavigatedTo:
                            Fade = { Discrete(0, 0.0), Discrete(150, 1.0) };
                            Move = { Discrete(150, Side * 150.0), Spline(450, 0.0, 0.1f, 0.9f, 0.2f, 1.0f) };
                            break;
                        default:
                            break;
                    }
                }
                else
                {
                    /* The eased frames always land at 600 ms */
                    MovePath = TranslateYPath;
                    switch (Trigger)
                    {
                        case navabi::NavigationTrigger_NavigatingAway:
                            Fade = { Discrete(0, 1.0), Discrete(240, 1.0), Discrete(250, 0.0) };
                            break;
                        case navabi::NavigationTrigger_NavigatedTo:
                            Status = CreateExponentialEase(6.0, navabi::EasingMode_EaseOut, Ease);
                            if (FAILED(Status))
                                return Status;
                            Move = { Discrete(0, 200.0), Discrete(250, 200.0), Eased(600, 0.0, Ease.Get()) };
                            Fade = { Discrete(0, 0.0), Discrete(240, 0.0), Discrete(250, 1.0) };
                            break;
                        case navabi::NavigationTrigger_BackNavigatingAway:
                            Status = CreateExponentialEase(6.0, navabi::EasingMode_EaseIn, Ease);
                            if (FAILED(Status))
                                return Status;
                            Move = { Discrete(0, 0.0), Eased(600, 200.0, Ease.Get()) };
                            Fade = { Discrete(0, 1.0), Discrete(240, 1.0), Discrete(250, 0.0) };
                            break;
                        case navabi::NavigationTrigger_BackNavigatedTo:
                            Fade = { Discrete(0, 0.0), Discrete(240, 0.0), Discrete(250, 1.0) };
                            break;
                        default:
                            break;
                    }
                }

                if (!Move.empty())
                {
                    Status = Builder.AddAnimation(Target.Get(), MovePath, Move);
                    if (FAILED(Status))
                        return Status;
                }
                if (!Fade.empty())
                {
                    Status = Builder.AddAnimation(Target.Get(), OpacityPath, Fade);
                    if (FAILED(Status))
                        return Status;
                }

                /* Windows ignores a failure here */
                Builder.BlockHitTesting(Target.Get());
                return Builder.AppendTo(Storyboards);
            }
        };

        class SlideNavigationTransitionInfoFactory final
            : public TransitionInfoFactory<SlideNavigationTransitionInfoFactory,
                                           SlideNavigationTransitionInfo,
                                           navabi::ISlideNavigationTransitionInfo,
                                           navabi::ISlideNavigationTransitionInfoStatics2>
        {
        public:
            static const wchar_t *ClassName() { return SlideNavigationTransitionInfo::ClassName(); }

            STDMETHODIMP
            get_EffectProperty(
                _Outptr_result_maybenull_ wux::IDependencyProperty **Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = nullptr;
                const HRESULT Status = SlideNavigationTransitionInfo::EnsureProperties();
                return FAILED(Status) ? Status : EffectProperty.CopyTo(Value);
            }
        };

        /* Drill in: the page grows or shrinks about its center while it fades */
        class DrillInNavigationTransitionInfo final
            : public TransitionInfo<DrillInNavigationTransitionInfo, navabi::IDrillInNavigationTransitionInfo>
        {
        public:
            static const wchar_t *ClassName() { return L"Windows.UI.Xaml.Media.Animation.DrillInNavigationTransitionInfo"; }

            STDMETHODIMP
            CreateStoryboards(
                _In_ wux::IUIElement *Element,
                _In_ navabi::NavigationTrigger Trigger,
                _In_ navabi::StoryboardVector *Storyboards) override
            {
                StoryboardBuilder Builder;
                HRESULT Status = Builder.Initialize();
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<wux::IDependencyObject> Target;
                Status = Element->QueryInterface(__uuidof(wux::IDependencyObject), Target.PutVoid());
                if (FAILED(Status))
                    return Status;

                KeyFrames Scale;
                KeyFrames Fade;
                switch (Trigger)
                {
                    case navabi::NavigationTrigger_NavigatedTo:
                        Scale = { Spline(0, 0.94, 0.1f, 0.9f, 0.2f, 1.0f), Spline(783, 1.0, 0.1f, 0.9f, 0.2f, 1.0f) };
                        Fade = { Spline(0, 0.0, 0.17f, 0.17f, 0.0f, 1.0f), Spline(333, 1.0, 0.17f, 0.17f, 0.0f, 1.0f) };
                        break;
                    case navabi::NavigationTrigger_NavigatingAway:
                        Scale = { Spline(0, 1.0, 0.1f, 0.9f, 0.2f, 1.0f), Spline(100, 1.04, 0.1f, 0.9f, 0.2f, 1.0f) };
                        Fade = { Spline(0, 1.0, 0.17f, 0.17f, 0.0f, 1.0f), Spline(100, 0.0, 0.17f, 0.17f, 0.0f, 1.0f) };
                        break;
                    case navabi::NavigationTrigger_BackNavigatedTo:
                        Scale = { Spline(0, 1.06, 0.12f, 0.0f, 0.0f, 1.0f), Spline(333, 1.0, 0.12f, 0.0f, 0.0f, 1.0f) };
                        Fade = { Spline(0, 0.0, 0.17f, 0.17f, 0.0f, 1.0f), Spline(333, 1.0, 0.17f, 0.17f, 0.0f, 1.0f) };
                        break;
                    case navabi::NavigationTrigger_BackNavigatingAway:
                        Scale = { Spline(0, 1.0, 0.1f, 0.9f, 0.2f, 1.0f), Spline(100, 0.96, 0.1f, 0.9f, 0.2f, 1.0f) };
                        Fade = { Spline(0, 1.0, 0.17f, 0.17f, 0.0f, 1.0f), Spline(100, 0.0, 0.17f, 0.17f, 0.0f, 1.0f) };
                        break;
                    default:
                        return Builder.AppendTo(Storyboards);
                }

                Status = Builder.SetTransformOrigin(Target.Get(), { 0.5f, 0.5f });
                if (FAILED(Status))
                    return Status;
                Status = Builder.AddAnimation(Target.Get(), ScaleXPath, Scale);
                if (FAILED(Status))
                    return Status;
                Status = Builder.AddAnimation(Target.Get(), ScaleYPath, Scale);
                if (FAILED(Status))
                    return Status;
                Status = Builder.AddAnimation(Target.Get(), OpacityPath, Fade);
                if (FAILED(Status))
                    return Status;
                return Builder.AppendTo(Storyboards);
            }
        };

        class DrillInNavigationTransitionInfoFactory final
            : public TransitionInfoFactory<DrillInNavigationTransitionInfoFactory,
                                           DrillInNavigationTransitionInfo,
                                           navabi::IDrillInNavigationTransitionInfo>
        {
        public:
            static const wchar_t *ClassName() { return DrillInNavigationTransitionInfo::ClassName(); }
        };

        /* Entrance: the marked target element, or else the page, rises and fades in */
        std::mutex EntrancePropertyLock;
        rt::ComPtr<wux::IDependencyProperty> IsTargetElementProperty;
        MarkedElements EntranceTargets;

        HRESULT
        OnEntrancePropertyChanged(
            _In_ wux::IDependencyObject *Object,
            _In_ wux::IDependencyPropertyChangedEventArgs *Args)
        {
            rt::ComPtr<wux::IDependencyProperty> Property;
            rt::ComPtr<IInspectable> NewValue;
            HRESULT Status = ReadChange(Args, Property, NewValue);
            if (FAILED(Status) || Property.Get() != IsTargetElementProperty.Get())
                return Status;

            bool Marked;
            Status = ReadFlag(NewValue.Get(), &Marked);
            if (FAILED(Status))
                return Status;
            return EntranceTargets.Update(Object, Marked);
        }

        class EntranceNavigationTransitionInfo final
            : public TransitionInfo<EntranceNavigationTransitionInfo, navabi::IEntranceNavigationTransitionInfo>
        {
        public:
            static const wchar_t *ClassName() { return L"Windows.UI.Xaml.Media.Animation.EntranceNavigationTransitionInfo"; }

            static HRESULT
            EnsureProperties()
            {
                std::scoped_lock Lock(EntrancePropertyLock);
                if (IsTargetElementProperty)
                    return S_OK;

                rt::ComPtr<IInspectable> False;
                HRESULT Status = BoxBoolean(false, False.Put());
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<wux::IPropertyChangedCallback> Changed;
                Status = MakeChangedCallback(OnEntrancePropertyChanged, Changed);
                if (FAILED(Status))
                    return Status;

                /* Windows registers the IsTargetElement property under this name */
                return RegisterProperty(L"IsEntranceElement",
                                        L"Windows.Foundation.Boolean",
                                        ClassName(),
                                        true,
                                        False.Get(),
                                        Changed.Get(),
                                        IsTargetElementProperty);
            }

            STDMETHODIMP
            CreateStoryboards(
                _In_ wux::IUIElement *Element,
                _In_ navabi::NavigationTrigger Trigger,
                _In_ navabi::StoryboardVector *Storyboards) override
            {
                StoryboardBuilder Builder;
                HRESULT Status = Builder.Initialize();
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<wux::IUIElement> Chosen;
                Status = FindTarget(Element, Chosen);
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<wux::IDependencyObject> Target;
                Status = (Chosen ? Chosen.Get() : Element)->QueryInterface(__uuidof(wux::IDependencyObject), Target.PutVoid());
                if (FAILED(Status))
                    return Status;

                KeyFrames Fade;
                KeyFrames Move;
                if (UseLegacyTransitions())
                {
                    switch (Trigger)
                    {
                        case navabi::NavigationTrigger_NavigatingAway:
                            Fade = { Discrete(0, 1.0), Spline(150, 0.0, 0.7f, 0.0f, 1.0f, 0.5f) };
                            break;
                        case navabi::NavigationTrigger_NavigatedTo:
                            Fade = { Discrete(0, 0.0), Discrete(150, 1.0) };
                            Move = { Discrete(0, 140.0), Discrete(150, 140.0), Spline(450, 0.0, 0.1f, 0.9f, 0.2f, 1.0f) };
                            break;
                        case navabi::NavigationTrigger_BackNavigatingAway:
                            Fade = { Discrete(0, 1.0), Discrete(150, 0.0) };
                            Move = { Discrete(0, 0.0), Spline(150, 140.0, 0.7f, 0.0f, 1.0f, 0.5f) };
                            break;
                        case navabi::NavigationTrigger_BackNavigatedTo:
                            Fade = { Discrete(0, 0.0), Discrete(150, 0.0), Spline(450, 1.0, 0.1f, 0.9f, 0.2f, 1.0f) };
                            break;
                        default:
                            break;
                    }
                }
                else
                {
                    switch (Trigger)
                    {
                        case navabi::NavigationTrigger_NavigatedTo:
                        case navabi::NavigationTrigger_BackNavigatedTo:
                            Move = { Spline(0, 28.0, 0.1f, 0.9f, 0.2f, 1.0f), Spline(667, 0.0, 0.1f, 0.9f, 0.2f, 1.0f) };
                            Fade = { Spline(0, 0.0, 0.1f, 0.9f, 0.2f, 1.0f), Spline(667, 1.0, 0.1f, 0.9f, 0.2f, 1.0f) };
                            break;
                        case navabi::NavigationTrigger_NavigatingAway:
                        case navabi::NavigationTrigger_BackNavigatingAway:
                            Fade = { Spline(0, 0.0, 0.0f, 0.0f, 0.0f, 0.0f) };
                            break;
                        default:
                            break;
                    }
                }

                if (!Move.empty())
                {
                    Status = Builder.AddAnimation(Target.Get(), TranslateYPath, Move);
                    if (FAILED(Status))
                        return Status;
                }
                if (!Fade.empty())
                {
                    Status = Builder.AddAnimation(Target.Get(), OpacityPath, Fade);
                    if (FAILED(Status))
                        return Status;
                }
                return Builder.AppendTo(Storyboards);
            }

        private:
            /*
             * First marked element inside the page. As in Windows, when none is inside, the last
             * entry looked at is used even though it lies outside the page.
             */
            static HRESULT
            FindTarget(
                _In_ wux::IUIElement *Page,
                _Out_ rt::ComPtr<wux::IUIElement> &Target)
            {
                Target.Reset();

                std::vector<rt::ComPtr<IWeakReference>> Marked;
                HRESULT Status = EntranceTargets.Snapshot(Marked);
                if (FAILED(Status))
                    return Status;

                for (const auto &Weak : Marked)
                {
                    Status = ResolveWeak(Weak.Get(), Target);
                    if (FAILED(Status))
                        return Status;
                    if (!Target)
                        continue;

                    bool Inside = false;
                    Status = IsAncestor(Page, Target.Get(), &Inside);
                    if (FAILED(Status))
                        return Status;
                    if (Inside)
                        return S_OK;
                }
                return S_OK;
            }
        };

        class EntranceNavigationTransitionInfoFactory final
            : public TransitionInfoFactory<EntranceNavigationTransitionInfoFactory,
                                           EntranceNavigationTransitionInfo,
                                           navabi::IEntranceNavigationTransitionInfo,
                                           navabi::IEntranceNavigationTransitionInfoStatics>
        {
        public:
            static const wchar_t *ClassName() { return EntranceNavigationTransitionInfo::ClassName(); }

            STDMETHODIMP
            get_IsTargetElementProperty(
                _Outptr_result_maybenull_ wux::IDependencyProperty **Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = nullptr;
                const HRESULT Status = EntranceNavigationTransitionInfo::EnsureProperties();
                return FAILED(Status) ? Status : IsTargetElementProperty.CopyTo(Value);
            }

            STDMETHODIMP
            GetIsTargetElement(
                _In_opt_ wux::IUIElement *Element,
                _Out_ boolean *Result) override
            {
                const HRESULT Status = EntranceNavigationTransitionInfo::EnsureProperties();
                if (FAILED(Status))
                    return Status;
                return GetElementFlag(Element, IsTargetElementProperty.Get(), Result);
            }

            STDMETHODIMP
            SetIsTargetElement(
                _In_opt_ wux::IUIElement *Element,
                _In_ boolean Value) override
            {
                const HRESULT Status = EntranceNavigationTransitionInfo::EnsureProperties();
                if (FAILED(Status))
                    return Status;
                return SetElementFlag(Element, IsTargetElementProperty.Get(), Value);
            }
        };

        /* NavigationThemeTransition: picks the transition info of a navigation and runs it */
        std::mutex ThemePropertyLock;
        rt::ComPtr<wux::IDependencyProperty> DefaultNavigationTransitionInfoProperty;

        HRESULT
        EnsureThemeProperties()
        {
            std::scoped_lock Lock(ThemePropertyLock);
            if (DefaultNavigationTransitionInfoProperty)
                return S_OK;
            return RegisterProperty(L"DefaultNavigationTransitionInfo",
                                    L"Windows.UI.Xaml.Media.Animation.NavigationTransitionInfo",
                                    L"Windows.UI.Xaml.Media.Animation.NavigationThemeTransition",
                                    false,
                                    nullptr,
                                    nullptr,
                                    DefaultNavigationTransitionInfoProperty);
        }

        /* Last NavigationThemeTransition of a transition collection */
        HRESULT
        FindThemeTransition(
            _In_opt_ IInspectable *Collection,
            _Out_ rt::ComPtr<navabi::INavigationThemeTransition> &Theme)
        {
            Theme.Reset();
            if (!Collection)
                return S_OK;

            rt::ComPtr<navabi::TransitionVector> List;
            HRESULT Status = Collection->QueryInterface(__uuidof(navabi::TransitionVector), List.PutVoid());
            if (FAILED(Status))
                return Status;

            UINT32 Index = 0;
            Status = List->get_Size(&Index);
            if (FAILED(Status))
                return Status;

            while (!Theme && Index > 0)
            {
                Index -= 1;
                rt::ComPtr<navabi::ITransition> Item;
                Status = List->GetAt(Index, Item.Put());
                if (FAILED(Status))
                    return Status;
                if (Item)
                    Item->QueryInterface(__uuidof(navabi::INavigationThemeTransition), Theme.PutVoid());
            }
            return S_OK;
        }

        /* Transition collections are only named here, so they travel as plain interface pointers */
        template <class Owner, class Collection>
        HRESULT
        GetTransitions(
            _In_ Owner *Object,
            _In_ HRESULT (STDMETHODCALLTYPE Owner::*Getter)(Collection **),
            _Out_ rt::ComPtr<IInspectable> &Transitions)
        {
            Transitions.Reset();
            Collection *Raw = nullptr;
            const HRESULT Status = (Object->*Getter)(&Raw);
            if (SUCCEEDED(Status) && Raw)
                Transitions.Attach(reinterpret_cast<IInspectable *>(Raw));
            return Status;
        }

        class NavigationThemeTransition final
            : public Composable<NavigationThemeTransition, navabi::INavigationThemeTransition, navabi::ITransitionStoryboards>
        {
        public:
            static const wchar_t *ClassName() { return L"Windows.UI.Xaml.Media.Animation.NavigationThemeTransition"; }

            HRESULT
            Initialize()
            {
                const HRESULT Status = EnsureThemeProperties();
                if (FAILED(Status))
                    return Status;
                return ComposeBase<navabi::ITransitionComposition, navabi::ITransition>(L"Windows.UI.Xaml.Media.Animation.Transition");
            }

            STDMETHODIMP
            get_DefaultNavigationTransitionInfo(
                _Outptr_result_maybenull_ navabi::INavigationTransitionInfo **Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = nullptr;

                rt::ComPtr<IInspectable> Stored;
                const HRESULT Status = GetPropertyValue(Outer(), DefaultNavigationTransitionInfoProperty.Get(), Stored.Put());
                if (FAILED(Status) || !Stored)
                    return Status;
                return Stored->QueryInterface(__uuidof(navabi::INavigationTransitionInfo), reinterpret_cast<void **>(Value));
            }

            STDMETHODIMP
            put_DefaultNavigationTransitionInfo(
                _In_opt_ navabi::INavigationTransitionInfo *Value) override
            {
                return SetPropertyValue(Outer(), DefaultNavigationTransitionInfoProperty.Get(), Value);
            }

            /* Only loads and unloads of a page take part */
            STDMETHODIMP
            ParticipatesInTransition(
                _In_ wux::IUIElement *Element,
                _In_ INT32 Trigger,
                _Out_ boolean *Result) override
            {
                UNREFERENCED_PARAMETER(Element);
                *Result = (Trigger == 0 || Trigger == 2);
                return S_OK;
            }

            STDMETHODIMP
            CreateStoryboard(
                _In_ wux::IUIElement *Element,
                _In_ wf::Rect Start,
                _In_ wf::Rect Destination,
                _In_ INT32 Trigger,
                _In_ navabi::StoryboardVector *Storyboards,
                _Inout_opt_ INT32 *Parent) override
            {
                UNREFERENCED_PARAMETER(Start);
                UNREFERENCED_PARAMETER(Destination);
                UNREFERENCED_PARAMETER(Parent);

                if (Trigger != 0 && Trigger != 2)
                    return S_OK;

                rt::ComPtr<navabi::IPage> Page;
                Element->QueryInterface(__uuidof(navabi::IPage), Page.PutVoid());
                if (!Page)
                    return S_OK;

                rt::ComPtr<IInspectable> Frame;
                HRESULT Status = Page->get_Frame(Frame.Put());
                if (FAILED(Status) || !Frame)
                    return Status;

                rt::ComPtr<navabi::IFrameTransitionInfo> Navigation;
                Status = Frame.As(Navigation);
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<navabi::INavigationTransitionInfo> Info;
                boolean IsBack = FALSE;
                boolean Flag = FALSE;
                Status = Navigation->GetTransitionInfo(Info.Put(), &IsBack, &Flag);
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<navabi::INavigationStoryboards> Source;
                bool Animate;
                if (Info)
                {
                    Status = Info.As(Source);
                    if (FAILED(Status))
                        return Status;
                    Animate = true;
                }
                else
                {
                    Animate = (!Flag || IsBack) && UseLegacyTransitions();
                    Status = FindDefaultInfo(Frame.Get(), Navigation.Get(), &Animate, Source);
                    if (FAILED(Status))
                        return Status;
                }

                if (Animate)
                {
                    if (!Source)
                    {
                        rt::ComPtr<IInspectable> Fallback;
                        Status = RoActivateInstance(rt::StringReference(UseLegacyTransitions()
                                                                            ? L"Windows.UI.Xaml.Media.Animation.CommonNavigationTransitionInfo"
                                                                            : L"Windows.UI.Xaml.Media.Animation.EntranceNavigationTransitionInfo")
                                                        .Get(),
                                                    Fallback.Put());
                        if (FAILED(Status))
                            return Status;
                        Status = Fallback.As(Source);
                        if (FAILED(Status))
                            return Status;
                        if (!Source)
                            return E_POINTER;
                    }

                    navabi::NavigationTrigger Navigated;
                    if (Trigger == 0)
                        Navigated = IsBack ? navabi::NavigationTrigger_BackNavigatedTo : navabi::NavigationTrigger_NavigatedTo;
                    else
                        Navigated = IsBack ? navabi::NavigationTrigger_BackNavigatingAway : navabi::NavigationTrigger_NavigatingAway;

                    Status = Source->CreateStoryboards(Element, Navigated, Storyboards);
                    if (FAILED(Status))
                        return Status;
                }

                Status = ClearStaggerElements();
                if (FAILED(Status))
                    return Status;
                Status = ClearContinuumElements();
                if (FAILED(Status))
                    return Status;
                return ClearEntranceTargets();
            }

        private:
            /*
             * Without an info from the navigation, a NavigationThemeTransition on the page and then
             * one in the content transitions of the frame supplies the default, which the frame keeps.
             */
            static HRESULT
            FindDefaultInfo(
                _In_ IInspectable *Frame,
                _In_ navabi::IFrameTransitionInfo *Navigation,
                _Inout_ bool *Animate,
                _Out_ rt::ComPtr<navabi::INavigationStoryboards> &Source)
            {
                Source.Reset();

                rt::ComPtr<wuxc::IContentControl> Host;
                HRESULT Status = Frame->QueryInterface(__uuidof(wuxc::IContentControl), Host.PutVoid());
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<IInspectable> Content;
                Status = Host->get_Content(Content.Put());
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<navabi::INavigationThemeTransition> Theme;
                if (Content)
                {
                    rt::ComPtr<wux::IUIElement> Shown;
                    Status = Content.As(Shown);
                    if (FAILED(Status))
                        return Status;

                    rt::ComPtr<IInspectable> Transitions;
                    Status = GetTransitions(Shown.Get(), &wux::IUIElement::get_Transitions, Transitions);
                    if (FAILED(Status))
                        return Status;
                    Status = FindThemeTransition(Transitions.Get(), Theme);
                    if (FAILED(Status))
                        return Status;
                }

                if (!Theme)
                {
                    rt::ComPtr<IInspectable> Transitions;
                    GetTransitions(Host.Get(), &wuxc::IContentControl::get_ContentTransitions, Transitions);
                    Status = FindThemeTransition(Transitions.Get(), Theme);
                    if (FAILED(Status) || !Theme)
                        return Status;
                }

                *Animate = true;
                rt::ComPtr<navabi::INavigationTransitionInfo> Default;
                Status = Theme->get_DefaultNavigationTransitionInfo(Default.Put());
                if (FAILED(Status) || !Default)
                    return Status;

                Status = Default.As(Source);
                if (FAILED(Status))
                    return Status;
                return Navigation->SetTransitionInfo(Default.Get());
            }
        };

        class NavigationThemeTransitionFactory final
            : public rt::ActivationFactory<NavigationThemeTransitionFactory, navabi::INavigationThemeTransitionStatics>
        {
        public:
            static const wchar_t *ClassName() { return NavigationThemeTransition::ClassName(); }

            STDMETHODIMP
            ActivateInstance(
                _COM_Outptr_ IInspectable **Instance) override
            {
                if (!Instance)
                    return E_POINTER;
                *Instance = nullptr;

                rt::ComPtr<navabi::INavigationThemeTransition> Created;
                const HRESULT Status = NavigationThemeTransition::Create(nullptr, nullptr, Created.Put());
                if (FAILED(Status))
                    return Status;
                *Instance = Created.Detach();
                return S_OK;
            }

            STDMETHODIMP
            get_DefaultNavigationTransitionInfoProperty(
                _Outptr_result_maybenull_ wux::IDependencyProperty **Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = nullptr;
                const HRESULT Status = EnsureThemeProperties();
                return FAILED(Status) ? Status : DefaultNavigationTransitionInfoProperty.CopyTo(Value);
            }
        };
    }

    HRESULT
    ClearEntranceTargets()
    {
        return EntranceTargets.Prune();
    }
}

namespace phone
{
    HRESULT
    CreateDrillInNavigationTransitionInfoFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<nav::DrillInNavigationTransitionInfoFactory>(Factory);
    }

    HRESULT
    CreateEntranceNavigationTransitionInfoFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<nav::EntranceNavigationTransitionInfoFactory>(Factory);
    }

    HRESULT
    CreateNavigationThemeTransitionFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<nav::NavigationThemeTransitionFactory>(Factory);
    }

    HRESULT
    CreateSlideNavigationTransitionInfoFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<nav::SlideNavigationTransitionInfoFactory>(Factory);
    }

    HRESULT
    CreateSuppressNavigationTransitionInfoFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<nav::SuppressNavigationTransitionInfoFactory>(Factory);
    }
}
