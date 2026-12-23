/*
 * PROJECT:     ReactOS Windows.UI.Xaml.Phone
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Animation, navigation transition and converter interfaces used by the transitions and jump list converters
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "xamlabi.hpp"

/*
 * Kept out of the ABI namespaces so they cannot clash with declarations added to xamlabi.hpp.
 * Layouts follow the Windows SDK; IIDs identify the interfaces.
 */
namespace navabi
{
    enum EasingMode : INT32
    {
        EasingMode_EaseOut = 0,
        EasingMode_EaseIn = 1,
        EasingMode_EaseInOut = 2,
    };

    enum NavigationTrigger : INT32
    {
        NavigationTrigger_NavigatingAway = 0,
        NavigationTrigger_NavigatedTo = 1,
        NavigationTrigger_BackNavigatingAway = 2,
        NavigationTrigger_BackNavigatedTo = 3,
    };

    enum SlideNavigationTransitionEffect : INT32
    {
        SlideNavigationTransitionEffect_FromBottom = 0,
        SlideNavigationTransitionEffect_FromLeft = 1,
        SlideNavigationTransitionEffect_FromRight = 2,
    };

    struct Duration
    {
        wf::TimeSpan TimeSpan;
        INT32 Type;
    };

    constexpr INT32 DurationType_TimeSpan = 1;

    struct KeyTime
    {
        wf::TimeSpan TimeSpan;
    };

    /* IVector<T> laid out for one item interface */
    template <class Item>
    struct __declspec(novtable) VectorOf : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 Index, Item **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetView(IInspectable **View) = 0;
        virtual HRESULT STDMETHODCALLTYPE IndexOf(Item *Value, UINT32 *Index, boolean *Found) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetAt(UINT32 Index, Item *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE InsertAt(UINT32 Index, Item *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveAt(UINT32 Index) = 0;
        virtual HRESULT STDMETHODCALLTYPE Append(Item *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveAtEnd() = 0;
        virtual HRESULT STDMETHODCALLTYPE Clear() = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 Start, UINT32 Capacity, Item **Items, UINT32 *Actual) = 0;
        virtual HRESULT STDMETHODCALLTYPE ReplaceAll(UINT32 Count, Item **Items) = 0;
    };

    struct ITimeline;
    struct IStoryboard;
    struct IDoubleKeyFrame;
    struct IObjectKeyFrame;
    struct ITransition;

    struct __declspec(uuid("2005c7f9-c7d7-521b-a81c-2c9dad77a9e8")) __declspec(novtable) TimelineVector : VectorOf<ITimeline>
    {
    };

    struct __declspec(uuid("d7cbde22-86bf-572f-8473-079d15076c3e")) __declspec(novtable) DoubleKeyFrameVector : VectorOf<IDoubleKeyFrame>
    {
    };

    struct __declspec(uuid("5f733d3f-72a6-5303-9727-2b03eae7dd4c")) __declspec(novtable) ObjectKeyFrameVector : VectorOf<IObjectKeyFrame>
    {
    };

    struct __declspec(uuid("b84ae7ee-2af2-53b4-9198-3a2b02e3ed89")) __declspec(novtable) StoryboardVector : VectorOf<IStoryboard>
    {
    };

    struct __declspec(uuid("e798571f-7e3e-5e1a-aa55-cbc93b83f821")) __declspec(novtable) TransitionVector : VectorOf<ITransition>
    {
    };

    /* IReference<Point> */
    struct __declspec(uuid("84f14c22-a00a-5272-8d3d-82112e66df00")) __declspec(novtable) PointReference : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Value(wf::Point *Value) = 0;
    };

    struct __declspec(uuid("0bc465dc-be4d-4d0d-9549-2208b715f40d")) __declspec(novtable) ITimeline : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_AutoReverse(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_AutoReverse(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BeginTime(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_BeginTime(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Duration(Duration *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Duration(Duration Value) = 0;
    };

    struct __declspec(uuid("d45c1e6e-3594-460e-981a-32271bd3aa06")) __declspec(novtable) IStoryboard : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Children(TimelineVector **Value) = 0;
    };

    struct __declspec(uuid("d82f07d8-73d5-4379-bd48-7e05184a8bad")) __declspec(novtable) IStoryboardStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_TargetPropertyProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetTargetProperty(ITimeline *Element, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetTargetProperty(ITimeline *Element, HSTRING Path) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TargetNameProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetTargetName(ITimeline *Element, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetTargetName(ITimeline *Element, HSTRING Name) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetTarget(ITimeline *Timeline, wux::IDependencyObject *Target) = 0;
    };

    struct __declspec(uuid("4fee628f-bfee-4f75-83c2-a93b39488473")) __declspec(novtable) IDoubleAnimationUsingKeyFrames : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_KeyFrames(DoubleKeyFrameVector **Value) = 0;
    };

    struct __declspec(uuid("334a2d92-b74a-4c64-b9a6-58bcfa314f22")) __declspec(novtable) IObjectAnimationUsingKeyFrames : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_KeyFrames(ObjectKeyFrameVector **Value) = 0;
    };

    struct __declspec(uuid("674456fd-e81e-4f4e-b4ad-0acfed9ecd68")) __declspec(novtable) IDoubleKeyFrame : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Value(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Value(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_KeyTime(KeyTime *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_KeyTime(KeyTime Value) = 0;
    };

    struct __declspec(uuid("9852a851-8593-48ee-a6a4-d5d4720f029a")) __declspec(novtable) IObjectKeyFrame : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Value(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Value(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_KeyTime(KeyTime *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_KeyTime(KeyTime Value) = 0;
    };

    struct __declspec(uuid("c108383f-2c02-4151-8ecd-68ddaa3f0d9b")) __declspec(novtable) IEasingFunctionBase : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_EasingMode(EasingMode *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_EasingMode(EasingMode Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE Ease(DOUBLE NormalizedTime, DOUBLE *Result) = 0;
    };

    struct __declspec(uuid("965adb8d-9a54-4108-b4ff-b5a5212cb338")) __declspec(novtable) IEasingDoubleKeyFrame : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_EasingFunction(IEasingFunctionBase **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_EasingFunction(IEasingFunctionBase *Value) = 0;
    };

    struct __declspec(uuid("77a163bb-d5ca-4a32-ba0b-7dff988e58a0")) __declspec(novtable) IKeySpline : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ControlPoint1(wf::Point *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ControlPoint1(wf::Point Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ControlPoint2(wf::Point *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ControlPoint2(wf::Point Value) = 0;
    };

    struct __declspec(uuid("00d72d38-6b2b-4843-838e-c8b115eec801")) __declspec(novtable) ISplineDoubleKeyFrame : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_KeySpline(IKeySpline **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_KeySpline(IKeySpline *Value) = 0;
    };

    struct __declspec(uuid("7cb9e41d-f0bb-4bca-9da5-9ba3a11734c4")) __declspec(novtable) IExponentialEase : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Exponent(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Exponent(DOUBLE Value) = 0;
    };

    struct __declspec(uuid("69c80579-eedf-405b-8680-d9606880c937")) __declspec(novtable) IPowerEase : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Power(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Power(DOUBLE Value) = 0;
    };

    struct __declspec(uuid("30f04312-7726-4f88-b8e2-2fa54518963b")) __declspec(novtable) IPointAnimation : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_From(PointReference **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_From(PointReference *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_To(PointReference **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_To(PointReference *Value) = 0;
    };

    /* Navigation transition infos */
    struct __declspec(uuid("a9b05091-ae4a-4372-8625-21b7a8b98ca4")) __declspec(novtable) INavigationTransitionInfo : IInspectable
    {
    };

    struct __declspec(uuid("edf4f8d5-af63-4fab-9d4a-87927f82dd6b")) __declspec(novtable) INavigationTransitionInfoFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstance(IInspectable *BaseInterface, IInspectable **InnerInterface, INavigationTransitionInfo **Value) = 0;
    };

    struct __declspec(uuid("d9517e6a-a9d0-4bf7-9db0-4633a69daff2")) __declspec(novtable) INavigationTransitionInfoOverrides : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetNavigationStateCore(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetNavigationStateCore(HSTRING NavigationState) = 0;
    };

    /* What the frame asks a transition info for when a page comes or goes */
    struct __declspec(uuid("1ab93e41-46d2-4a19-b20a-e8d042fe5740")) __declspec(novtable) INavigationStoryboards : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateStoryboards(wux::IUIElement *Element, NavigationTrigger Trigger, StoryboardVector *Storyboards) = 0;
    };

    struct __declspec(uuid("50345692-a555-4624-a361-0a91c1706473")) __declspec(novtable) ICommonNavigationTransitionInfo : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsStaggeringEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsStaggeringEnabled(boolean Value) = 0;
    };

    struct __declspec(uuid("1e3efe33-50be-4443-883c-e5627201c2e5")) __declspec(novtable) ICommonNavigationTransitionInfoStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsStaggeringEnabledProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsStaggerElementProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetIsStaggerElement(wux::IUIElement *Element, boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetIsStaggerElement(wux::IUIElement *Element, boolean Value) = 0;
    };

    struct __declspec(uuid("4be1dbad-8ba6-4004-8438-8a9017978543")) __declspec(novtable) IContinuumNavigationTransitionInfo : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ExitElement(wux::IUIElement **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ExitElement(wux::IUIElement *Value) = 0;
    };

    struct __declspec(uuid("3e25dd53-b18f-4bf1-b3bc-92f516f29903")) __declspec(novtable) IContinuumNavigationTransitionInfoStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ExitElementProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsEntranceElementProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetIsEntranceElement(wux::IUIElement *Element, boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetIsEntranceElement(wux::IUIElement *Element, boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsExitElementProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetIsExitElement(wux::IUIElement *Element, boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetIsExitElement(wux::IUIElement *Element, boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ExitElementContainerProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetExitElementContainer(wuxc::IListViewBase *Element, boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetExitElementContainer(wuxc::IListViewBase *Element, boolean Value) = 0;
    };

    struct __declspec(uuid("3b86201a-45d3-463b-939e-c8595f439bcc")) __declspec(novtable) IDrillInNavigationTransitionInfo : IInspectable
    {
    };

    struct __declspec(uuid("720a256b-1c8a-41ee-82ec-8a87c0cf47da")) __declspec(novtable) IEntranceNavigationTransitionInfo : IInspectable
    {
    };

    struct __declspec(uuid("f948c27a-40c9-469f-8f33-bf45c8811f21")) __declspec(novtable) IEntranceNavigationTransitionInfoStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsTargetElementProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetIsTargetElement(wux::IUIElement *Element, boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetIsTargetElement(wux::IUIElement *Element, boolean Value) = 0;
    };

    struct __declspec(uuid("d6ac9d77-2e03-405f-80ed-e62beef3668f")) __declspec(novtable) ISlideNavigationTransitionInfo : IInspectable
    {
    };

    struct __declspec(uuid("90e2d9c0-5c81-5001-8013-4fbfea4bf139")) __declspec(novtable) ISlideNavigationTransitionInfo2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Effect(SlideNavigationTransitionEffect *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Effect(SlideNavigationTransitionEffect Value) = 0;
    };

    struct __declspec(uuid("8a861baa-981a-5ace-9f85-cb7fde648a67")) __declspec(novtable) ISlideNavigationTransitionInfoStatics2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_EffectProperty(wux::IDependencyProperty **Value) = 0;
    };

    struct __declspec(uuid("244d7b0c-b1b7-4871-9d3e-d56203a3a5b4")) __declspec(novtable) ISuppressNavigationTransitionInfo : IInspectable
    {
    };

    /* Theme transitions */
    struct __declspec(uuid("3c677c7c-01d0-4dce-b333-976f93312b08")) __declspec(novtable) ITransition : IInspectable
    {
    };

    /* Composable factory of Transition, the base of every theme transition */
    struct __declspec(uuid("09b8502c-91cd-47f7-8dcb-1cbd62795e94")) __declspec(novtable) ITransitionComposition : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstance(IInspectable *BaseInterface, IInspectable **InnerInterface, ITransition **Value) = 0;
    };

    /* What layout asks a theme transition for; Trigger 0 is a load and 2 an unload */
    struct __declspec(uuid("9aca6f05-387e-44f7-ac7c-2b1c06adc7d1")) __declspec(novtable) ITransitionStoryboards : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateStoryboard(wux::IUIElement *Element, wf::Rect Start, wf::Rect Destination, INT32 Trigger, StoryboardVector *Storyboards, INT32 *Parent) = 0;
        virtual HRESULT STDMETHODCALLTYPE ParticipatesInTransition(wux::IUIElement *Element, INT32 Trigger, boolean *Result) = 0;
    };

    struct __declspec(uuid("8833848c-4eb7-41f2-8799-9eef0a213b73")) __declspec(novtable) INavigationThemeTransition : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_DefaultNavigationTransitionInfo(INavigationTransitionInfo **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_DefaultNavigationTransitionInfo(INavigationTransitionInfo *Value) = 0;
    };

    struct __declspec(uuid("ea2f06e0-5e60-4f8e-bcaf-431487a294ab")) __declspec(novtable) INavigationThemeTransitionStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_DefaultNavigationTransitionInfoProperty(wux::IDependencyProperty **Value) = 0;
    };

    /* Controls */
    struct __declspec(uuid("c4b27075-e641-453e-824d-012fc7cf95cf")) __declspec(novtable) IPage : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Frame(IInspectable **Value) = 0;
    };

    /* Transition info the frame holds for the navigation in progress */
    struct __declspec(uuid("94774c71-0967-4b63-b9a9-99e3d2cedb64")) __declspec(novtable) IFrameTransitionInfo : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetTransitionInfo(INavigationTransitionInfo **Info, boolean *IsBackNavigation, boolean *Flag) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetTransitionInfo(INavigationTransitionInfo *Info) = 0;
    };

    /* Container a list view last moved focus or selection to */
    struct __declspec(uuid("43d320f9-544b-4012-8217-6f0990d4b379")) __declspec(novtable) IListViewLastInteraction : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetLastInteractionItem(wuxcp::ISelectorItem **Item) = 0;
    };

    /* Data */
    struct __declspec(uuid("e6f2fef0-0712-487f-b313-f300b8d79aa1")) __declspec(novtable) IValueConverter : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Convert(IInspectable *Value, wuxint::TypeName TargetType, IInspectable *Parameter, HSTRING Language, IInspectable **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE ConvertBack(IInspectable *Value, wuxint::TypeName TargetType, IInspectable *Parameter, HSTRING Language, IInspectable **Result) = 0;
    };

    struct __declspec(uuid("7e01b9d8-d7b5-48b6-b31c-5bb5bdf5f09b")) __declspec(novtable) ICollectionViewGroup : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Group(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_GroupItems(IInspectable **Value) = 0;
    };

    /* Jump list converters */
    struct __declspec(uuid("81177858-d224-410c-b16c-c5b6bb6188b2")) __declspec(novtable) IJumpListItemBackgroundConverter : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Enabled(wuxm::IBrush **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Enabled(wuxm::IBrush *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Disabled(wuxm::IBrush **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Disabled(wuxm::IBrush *Value) = 0;
    };

    struct __declspec(uuid("20e7c3dd-6f27-4808-b0be-83e0e9b5cc45")) __declspec(novtable) IJumpListItemBackgroundConverterStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_EnabledProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DisabledProperty(wux::IDependencyProperty **Value) = 0;
    };

    struct __declspec(uuid("1590ed38-c504-4796-a63a-5bfc9eefaae8")) __declspec(novtable) IJumpListItemForegroundConverter : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Enabled(wuxm::IBrush **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Enabled(wuxm::IBrush *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Disabled(wuxm::IBrush **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Disabled(wuxm::IBrush *Value) = 0;
    };

    struct __declspec(uuid("474e7352-210c-4673-ac6a-413f0e2c7750")) __declspec(novtable) IJumpListItemForegroundConverterStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_EnabledProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DisabledProperty(wux::IDependencyProperty **Value) = 0;
    };

    /* Windows.UI.Xaml.Media.IBrush */
    constexpr IID IID_Brush = { 0x8806a321, 0x1e06, 0x422c, { 0xa1, 0xcc, 0x01, 0x69, 0x65, 0x59, 0xe0, 0x21 } };
}
