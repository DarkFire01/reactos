/*
 * PROJECT:     ReactOS Windows.UI.Xaml.Phone
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Interfaces used only by the Pivot family
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "phone.hpp"

namespace ABI::Windows::UI::Xaml
{
    enum DurationType : INT32
    {
        DurationType_Automatic = 0,
        DurationType_TimeSpan = 1,
        DurationType_Forever = 2
    };

    struct Duration
    {
        wf::TimeSpan TimeSpan;
        DurationType Type;
    };

    struct __declspec(uuid("300e5d8a-1ff3-4d2c-95ec-27f81debacb8")) __declspec(novtable) IPropertyPath : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Path(HSTRING *Value) = 0;
    };
    struct IStyle;

    struct __declspec(uuid("4e4cdf99-9826-4e56-847c-ca055f162905")) __declspec(novtable) IPropertyPathFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstance(HSTRING Path, wux::IPropertyPath **Value) = 0;
    };
}

namespace ABI::Windows::UI::Xaml::Data
{
    enum BindingMode : INT32
    {
        BindingMode_OneWay = 1,
        BindingMode_OneTime = 2,
        BindingMode_TwoWay = 3
    };

    struct IRelativeSource;
    struct IValueConverter;

    struct __declspec(uuid("3f7a0c6b-d00f-4730-8c1d-48e16c46f9ca")) __declspec(novtable) IBinding : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Path(wux::IPropertyPath **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Path(wux::IPropertyPath *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Mode(BindingMode *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Mode(BindingMode Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Source(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Source(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RelativeSource(IRelativeSource **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_RelativeSource(IRelativeSource *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ElementName(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ElementName(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Converter(IValueConverter **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Converter(IValueConverter *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ConverterParameter(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ConverterParameter(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ConverterLanguage(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ConverterLanguage(HSTRING Value) = 0;
    };

    struct __declspec(uuid("ff42bb08-c39e-4f7e-8434-a1569083883c")) __declspec(novtable) IBindingFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstance(IInspectable *BaseInterface, IInspectable **InnerInterface, IBinding **Value) = 0;
    };
}

namespace ABI::Windows::UI::Xaml::Media
{
    struct __declspec(uuid("c8a4385b-f24a-4701-a265-a78846f142b9")) __declspec(novtable) ICompositeTransform : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_CenterX(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_CenterX(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CenterY(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_CenterY(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ScaleX(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ScaleX(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ScaleY(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ScaleY(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SkewX(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SkewX(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SkewY(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SkewY(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Rotation(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Rotation(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TranslateX(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_TranslateX(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TranslateY(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_TranslateY(DOUBLE Value) = 0;
    };
}

namespace ABI::Windows::UI::Xaml::Media::Animation
{
    enum FillBehavior : INT32
    {
        FillBehavior_HoldEnd = 0,
        FillBehavior_Stop = 1
    };

    enum ClockState : INT32
    {
        ClockState_Active = 0,
        ClockState_Filling = 1,
        ClockState_Stopped = 2
    };

    enum RepeatBehaviorType : INT32
    {
        RepeatBehaviorType_Count = 0,
        RepeatBehaviorType_Duration = 1,
        RepeatBehaviorType_Forever = 2
    };

    struct RepeatBehavior
    {
        DOUBLE Count;
        wf::TimeSpan Duration;
        RepeatBehaviorType Type;
    };

    struct KeyTime
    {
        wf::TimeSpan TimeSpan;
    };

    class Timeline;
    class DoubleKeyFrame;

    struct __declspec(uuid("0bc465dc-be4d-4d0d-9549-2208b715f40d")) __declspec(novtable) ITimeline : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_AutoReverse(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_AutoReverse(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BeginTime(wf::IReference<wf::TimeSpan> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_BeginTime(wf::IReference<wf::TimeSpan> *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Duration(wux::Duration *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Duration(wux::Duration Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SpeedRatio(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SpeedRatio(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FillBehavior(FillBehavior *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_FillBehavior(FillBehavior Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RepeatBehavior(RepeatBehavior *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_RepeatBehavior(RepeatBehavior Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Completed(wf::IEventHandler<IInspectable *> *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Completed(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("674456fd-e81e-4f4e-b4ad-0acfed9ecd68")) __declspec(novtable) IDoubleKeyFrame : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Value(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Value(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_KeyTime(KeyTime *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_KeyTime(KeyTime Value) = 0;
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
}

namespace ABI::Windows::Foundation::Collections
{
    template <>
    struct __declspec(uuid("2005c7f9-c7d7-521b-a81c-2c9dad77a9e8")) __declspec(novtable) IVector<wuxma::Timeline *>
        : IVector_impl<wf::Internal::AggregateType<wuxma::Timeline *, wuxma::ITimeline *>>
    {
    };

    template <>
    struct __declspec(uuid("d7cbde22-86bf-572f-8473-079d15076c3e")) __declspec(novtable) IVector<wuxma::DoubleKeyFrame *>
        : IVector_impl<wf::Internal::AggregateType<wuxma::DoubleKeyFrame *, wuxma::IDoubleKeyFrame *>>
    {
    };
}

namespace ABI::Windows::Foundation::Collections
{
    struct __declspec(uuid("575933df-34fe-4480-af15-07691f3d5d9b")) __declspec(novtable) IVectorChangedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_CollectionChange(CollectionChange *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Index(UINT32 *Value) = 0;
    };
}

namespace ABI::Windows::UI::Xaml::Media::Animation
{
    struct __declspec(uuid("d45c1e6e-3594-460e-981a-32271bd3aa06")) __declspec(novtable) IStoryboard : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Children(wfc::IVector<Timeline *> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE Seek(wf::TimeSpan Offset) = 0;
        virtual HRESULT STDMETHODCALLTYPE Stop() = 0;
        virtual HRESULT STDMETHODCALLTYPE Begin() = 0;
        virtual HRESULT STDMETHODCALLTYPE Pause() = 0;
        virtual HRESULT STDMETHODCALLTYPE Resume() = 0;
        virtual HRESULT STDMETHODCALLTYPE GetCurrentState(ClockState *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetCurrentTime(wf::TimeSpan *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SeekAlignedToLastTick(wf::TimeSpan Offset) = 0;
        virtual HRESULT STDMETHODCALLTYPE SkipToFill() = 0;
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
        virtual HRESULT STDMETHODCALLTYPE get_KeyFrames(wfc::IVector<DoubleKeyFrame *> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_EnableDependentAnimation(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_EnableDependentAnimation(boolean Value) = 0;
    };
}

/* Only the leading members that the Pivot reads */
namespace ABI::Windows::UI::ViewManagement
{
    struct __declspec(uuid("85361600-1c63-4627-bcb1-3a89e0bc9c55")) __declspec(novtable) IUISettings : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_HandPreference(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CursorSize(wf::Size *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ScrollBarSize(wf::Size *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ScrollBarArrowSize(wf::Size *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ScrollBarThumbBoxSize(wf::Size *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MessageDuration(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AnimationsEnabled(boolean *Value) = 0;
    };
}

namespace ABI::Windows::Graphics::Display
{
    struct __declspec(uuid("bed112ae-adc3-4dc9-ae65-851f4d7d4799")) __declspec(novtable) IDisplayInformation : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_CurrentOrientation(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NativeOrientation(UINT32 *Value) = 0;
    };
}

namespace ABI::Windows::UI::Xaml::Controls
{
    enum PivotHeaderFocusVisualPlacement : INT32
    {
        PivotHeaderFocusVisualPlacement_ItemHeaders = 0,
        PivotHeaderFocusVisualPlacement_SelectedItemHeader = 1
    };

    enum PivotSlideInAnimationGroup : INT32
    {
        PivotSlideInAnimationGroup_Default = 0,
        PivotSlideInAnimationGroup_GroupOne = 1,
        PivotSlideInAnimationGroup_GroupTwo = 2,
        PivotSlideInAnimationGroup_GroupThree = 3
    };

    class Pivot;
    class PivotItemEventArgs;
    struct IPivot;
    struct IPivotItem;
    struct IPivotItemEventArgs;
    struct IStyleSelector;
    struct IDataTemplateSelector;
    struct IGroupStyleSelector;
}

namespace ABI::Windows::Foundation
{
    template <>
    struct __declspec(uuid("6b0c4ca2-7feb-5e4e-bf5c-de9f3ac4221c")) __declspec(novtable) ITypedEventHandler<wuxc::Pivot *, wuxc::PivotItemEventArgs *>
        : ITypedEventHandler_impl<Internal::AggregateType<wuxc::Pivot *, wuxc::IPivot *>,
                                  Internal::AggregateType<wuxc::PivotItemEventArgs *, wuxc::IPivotItemEventArgs *>>
    {
    };

    template <>
    struct __declspec(uuid("7e1ef5eb-283a-5454-9153-500a3064cd8d")) __declspec(novtable) IReference<wuxc::PivotHeaderFocusVisualPlacement>
        : IReference_impl<wuxc::PivotHeaderFocusVisualPlacement>
    {
    };

    template <>
    struct __declspec(uuid("69670dc2-9959-52e1-87a0-842c2bd8d7cc")) __declspec(novtable) IReference<wuxc::PivotSlideInAnimationGroup>
        : IReference_impl<wuxc::PivotSlideInAnimationGroup>
    {
    };
}

namespace ABI::Windows::UI::Xaml::Controls
{
    using PivotItemEventHandler = wf::ITypedEventHandler<Pivot *, PivotItemEventArgs *>;

    struct __declspec(uuid("103e9b13-3400-4a16-90b9-6912bf06974e")) __declspec(novtable) IPivot : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Title(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Title(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TitleTemplate(wux::IDataTemplate **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_TitleTemplate(wux::IDataTemplate *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HeaderTemplate(wux::IDataTemplate **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_HeaderTemplate(wux::IDataTemplate *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectedIndex(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SelectedIndex(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectedItem(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SelectedItem(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsLocked(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsLocked(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_SelectionChanged(ISelectionChangedEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_SelectionChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_PivotItemLoading(PivotItemEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_PivotItemLoading(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_PivotItemLoaded(PivotItemEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_PivotItemLoaded(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_PivotItemUnloading(PivotItemEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_PivotItemUnloading(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_PivotItemUnloaded(PivotItemEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_PivotItemUnloaded(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("8b8a8660-1a55-411c-a82d-18991c3f0d6f")) __declspec(novtable) IPivot2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_LeftHeader(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_LeftHeader(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LeftHeaderTemplate(wux::IDataTemplate **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_LeftHeaderTemplate(wux::IDataTemplate *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RightHeader(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_RightHeader(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RightHeaderTemplate(wux::IDataTemplate **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_RightHeaderTemplate(wux::IDataTemplate *Value) = 0;
    };

    struct __declspec(uuid("95bcbf96-f0da-4089-8c65-e8b81354c766")) __declspec(novtable) IPivot3 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_HeaderFocusVisualPlacement(PivotHeaderFocusVisualPlacement *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_HeaderFocusVisualPlacement(PivotHeaderFocusVisualPlacement Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsHeaderItemsCarouselEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsHeaderItemsCarouselEnabled(boolean Value) = 0;
    };

    struct __declspec(uuid("1b0a818e-2529-4762-ba44-9abc68c3ceca")) __declspec(novtable) IPivotFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstance(IInspectable *BaseInterface, IInspectable **InnerInterface, IPivot **Value) = 0;
    };

    struct __declspec(uuid("ee22c7f4-c15d-4ff3-8a94-f50dfdfbe899")) __declspec(novtable) IPivotStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_TitleProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TitleTemplateProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HeaderTemplateProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectedIndexProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectedItemProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsLockedProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SlideInAnimationGroupProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetSlideInAnimationGroup(wux::IFrameworkElement *Element, PivotSlideInAnimationGroup *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetSlideInAnimationGroup(wux::IFrameworkElement *Element, PivotSlideInAnimationGroup Value) = 0;
    };

    struct __declspec(uuid("d7518add-be75-4023-8deb-c6513c3192a3")) __declspec(novtable) IPivotStatics2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_LeftHeaderProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LeftHeaderTemplateProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RightHeaderProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RightHeaderTemplateProperty(wux::IDependencyProperty **Value) = 0;
    };

    struct __declspec(uuid("78b6274e-6616-4600-a039-922a5d09330b")) __declspec(novtable) IPivotStatics3 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_HeaderFocusVisualPlacementProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsHeaderItemsCarouselEnabledProperty(wux::IDependencyProperty **Value) = 0;
    };

    struct __declspec(uuid("a4764371-a502-47a3-915e-4aa096daf87f")) __declspec(novtable) IPivotItem : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Header(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Header(IInspectable *Value) = 0;
    };

    struct __declspec(uuid("0dced981-636e-4a34-8a3f-8ee018639285")) __declspec(novtable) IPivotItemFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstance(IInspectable *BaseInterface, IInspectable **InnerInterface, IPivotItem **Value) = 0;
    };

    struct __declspec(uuid("e147ad0c-488b-4a6e-becd-a5dbd9941754")) __declspec(novtable) IPivotItemStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_HeaderProperty(wux::IDependencyProperty **Value) = 0;
    };

    struct __declspec(uuid("1a6f7254-1ed5-4bc5-a060-655530bca6ba")) __declspec(novtable) IPivotItemEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Item(IPivotItem **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Item(IPivotItem *Value) = 0;
    };

    struct __declspec(uuid("c79bb41b-a084-4301-a496-72971f364ed1")) __declspec(novtable) IItemsControlOverrides : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE IsItemItsOwnContainerOverride(IInspectable *Item, boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetContainerForItemOverride(wux::IDependencyObject **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE ClearContainerForItemOverride(wux::IDependencyObject *Element, IInspectable *Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE PrepareContainerForItemOverride(wux::IDependencyObject *Element, IInspectable *Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnItemsChanged(IInspectable *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnItemContainerStyleChanged(wux::IStyle *OldStyle, wux::IStyle *NewStyle) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnItemContainerStyleSelectorChanged(IStyleSelector *OldSelector, IStyleSelector *NewSelector) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnItemTemplateChanged(wux::IDataTemplate *OldTemplate, wux::IDataTemplate *NewTemplate) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnItemTemplateSelectorChanged(IDataTemplateSelector *OldSelector, IDataTemplateSelector *NewSelector) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnGroupStyleSelectorChanged(IGroupStyleSelector *OldSelector, IGroupStyleSelector *NewSelector) = 0;
    };

    struct __declspec(uuid("f7bbc359-f8fd-471c-bcb2-2c74be8ebf8c")) __declspec(novtable) IItemsControlFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstance(IInspectable *BaseInterface, IInspectable **InnerInterface, IItemsControl **Value) = 0;
    };

    struct __declspec(uuid("eee68111-c7cc-433f-95cd-d630c34302dd")) __declspec(novtable) IPanelFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstance(IInspectable *BaseInterface, IInspectable **InnerInterface, IPanel **Value) = 0;
    };

    struct __declspec(uuid("116982a4-5cf5-4c05-a53f-15e4876c85ec")) __declspec(novtable) IContentControlStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ContentProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ContentTemplateProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ContentTemplateSelectorProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ContentTransitionsProperty(wux::IDependencyProperty **Value) = 0;
    };
}

namespace ABI::Windows::UI::Xaml::Controls::Primitives
{
    struct __declspec(uuid("594572c2-82aa-410b-9e55-fd8e2c98862d")) __declspec(novtable) IPivotHeaderItem : IInspectable
    {
    };

    struct __declspec(uuid("14308b37-185b-4117-bc77-dda2eb261b99")) __declspec(novtable) IPivotHeaderItemFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstance(IInspectable *BaseInterface, IInspectable **InnerInterface, IPivotHeaderItem **Value) = 0;
    };

    struct __declspec(uuid("21484ebc-9241-4203-bd37-6c08fb096612")) __declspec(novtable) IPivotHeaderPanel : IInspectable
    {
    };

    struct __declspec(uuid("ad4ebe80-22a9-4ca3-9212-2773b6359ff3")) __declspec(novtable) IPivotPanel : IInspectable
    {
    };
}

namespace ABI::Windows::UI::Xaml::Automation::Peers
{
    struct __declspec(uuid("96e76bf1-37f7-4088-925d-65268e83e34d")) __declspec(novtable) IItemsControlAutomationPeer : IInspectable
    {
    };

    struct __declspec(uuid("4038a259-2e1a-49ca-a533-c64f181577e6")) __declspec(novtable) IItemsControlAutomationPeerFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstanceWithOwner(wuxc::IItemsControl *Owner, IInspectable *BaseInterface, IInspectable **InnerInterface, IItemsControlAutomationPeer **Value) = 0;
    };

    struct __declspec(uuid("953c34f6-3b31-47a7-b3bf-25d3ae99c317")) __declspec(novtable) IItemAutomationPeer : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Item(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ItemsControlAutomationPeer(IItemsControlAutomationPeer **Value) = 0;
    };

    struct __declspec(uuid("29065073-de3d-4d3f-97b4-4d6f9d53444d")) __declspec(novtable) IItemAutomationPeerFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstanceWithParentAndItem(IInspectable *Item, IItemsControlAutomationPeer *Parent, IInspectable *BaseInterface, IInspectable **InnerInterface, IItemAutomationPeer **Value) = 0;
    };

    struct __declspec(uuid("361dc0e8-b56f-45e9-80fe-10a0fb0fe177")) __declspec(novtable) IItemsControlAutomationPeerOverrides2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE OnCreateItemAutomationPeer(IInspectable *Item, IItemAutomationPeer **Result) = 0;
    };

    struct __declspec(uuid("e715a8f8-3b9d-402c-81e2-6e912ef58981")) __declspec(novtable) IPivotAutomationPeer : IInspectable
    {
    };

    struct __declspec(uuid("3efe0f94-0c91-4341-b9ac-1b56b4e6b84f")) __declspec(novtable) IPivotAutomationPeerFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstanceWithOwner(wuxc::IPivot *Owner, IPivotAutomationPeer **Value) = 0;
    };

    struct __declspec(uuid("1a4241ad-5d55-4d27-b40f-2d37506fbe78")) __declspec(novtable) IPivotItemAutomationPeer : IInspectable
    {
    };

    struct __declspec(uuid("f2810471-183f-416b-b41a-1e5a958a91f4")) __declspec(novtable) IPivotItemAutomationPeerFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstanceWithOwner(wuxc::IPivotItem *Owner, IPivotItemAutomationPeer **Value) = 0;
    };

    struct __declspec(uuid("a2a3b788-ea1d-48b7-88ee-f08b6aa07fee")) __declspec(novtable) IPivotItemDataAutomationPeer : IInspectable
    {
    };

    struct __declspec(uuid("517a2480-d3b6-412e-82b6-94a0a84c13b0")) __declspec(novtable) IPivotItemDataAutomationPeerFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstanceWithParentAndItem(IInspectable *Item, IPivotAutomationPeer *Parent, IPivotItemDataAutomationPeer **Value) = 0;
    };
}
