/*
 * PROJECT:     ReactOS Windows.UI.Xaml.Phone
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.Xaml interfaces this module calls or implements, laid out as the Windows SDK declares them
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <windows.foundation.h>
#include <windows.foundation.collections.h>
#include <windows.foundation.numerics.h>
#include <windows.devices.input.h>
#include <windows.system.h>
#include <windows.ui.h>
#include <windows.ui.core.h>
#include <rt/foundation.hpp>

/* An alias needs its namespace to exist, and none of the XAML headers is included */
namespace ABI::Windows::UI::Xaml::Automation::Peers {}
namespace ABI::Windows::UI::Xaml::Controls::Primitives {}
namespace ABI::Windows::UI::Xaml::Data {}
namespace ABI::Windows::UI::Xaml::Input {}
namespace ABI::Windows::UI::Xaml::Interop {}
namespace ABI::Windows::UI::Xaml::Media::Animation {}

namespace wf = ABI::Windows::Foundation;
namespace wfc = ABI::Windows::Foundation::Collections;
namespace ws = ABI::Windows::System;
namespace wu = ABI::Windows::UI;
namespace wuc = ABI::Windows::UI::Core;
namespace wux = ABI::Windows::UI::Xaml;
namespace wuxa = ABI::Windows::UI::Xaml::Automation;
namespace wuxap = ABI::Windows::UI::Xaml::Automation::Peers;
namespace wuxc = ABI::Windows::UI::Xaml::Controls;
namespace wuxcp = ABI::Windows::UI::Xaml::Controls::Primitives;
namespace wuxd = ABI::Windows::UI::Xaml::Data;
namespace wuxi = ABI::Windows::UI::Xaml::Input;
namespace wuxint = ABI::Windows::UI::Xaml::Interop;
namespace wuxm = ABI::Windows::UI::Xaml::Media;
namespace wuxma = ABI::Windows::UI::Xaml::Media::Animation;

/* Numerics the shared IDL does not declare; only passed by pointer here */
namespace ABI::Windows::Foundation::Numerics
{
    struct Vector2;
}

/* Collections the SDK declares that the shared IDL does not */
namespace ABI::Windows::Foundation::Collections
{
    template <class T>
    struct IObservableVector;
}

/* Value types passed by value through the interfaces below */
namespace ABI::Windows::UI::Text
{
    enum FontStretch : INT32;
    enum FontStyle : INT32;

    struct FontWeight
    {
        UINT16 Weight;
    };
}

namespace ABI::Windows::UI::Xaml
{
    enum Visibility : INT32
    {
        Visibility_Visible = 0,
        Visibility_Collapsed = 1
    };

    enum ElementSoundMode : INT32
    {
        ElementSoundMode_Default = 0,
        ElementSoundMode_FocusOnly = 1,
        ElementSoundMode_Off = 2
    };

    enum FocusState : INT32
    {
        FocusState_Unfocused = 0,
        FocusState_Pointer = 1,
        FocusState_Keyboard = 2,
        FocusState_Programmatic = 3
    };

    enum FlowDirection : INT32
    {
        FlowDirection_LeftToRight = 0,
        FlowDirection_RightToLeft = 1
    };

    enum HorizontalAlignment : INT32
    {
        HorizontalAlignment_Left = 0,
        HorizontalAlignment_Center = 1,
        HorizontalAlignment_Right = 2,
        HorizontalAlignment_Stretch = 3
    };

    enum GridUnitType : INT32
    {
        GridUnitType_Auto = 0,
        GridUnitType_Pixel = 1,
        GridUnitType_Star = 2
    };

    struct Thickness
    {
        DOUBLE Left;
        DOUBLE Top;
        DOUBLE Right;
        DOUBLE Bottom;
    };

    struct CornerRadius
    {
        DOUBLE TopLeft;
        DOUBLE TopRight;
        DOUBLE BottomRight;
        DOUBLE BottomLeft;
    };

    struct GridLength
    {
        DOUBLE Value;
        GridUnitType GridUnitType;
    };
}

namespace ABI::Windows::UI::Xaml::Interop
{
    enum TypeKind : INT32
    {
        TypeKind_Primitive = 0,
        TypeKind_Metadata = 1,
        TypeKind_Custom = 2
    };

    struct TypeName
    {
        HSTRING Name;
        TypeKind Kind;
    };
}

namespace ABI::Windows::UI::Xaml::Controls
{
    enum LightDismissOverlayMode : INT32
    {
        LightDismissOverlayMode_Auto = 0,
        LightDismissOverlayMode_On = 1,
        LightDismissOverlayMode_Off = 2
    };

    enum ListPickerFlyoutSelectionMode : INT32
    {
        ListPickerFlyoutSelectionMode_Single = 0,
        ListPickerFlyoutSelectionMode_Multiple = 1
    };

    enum ListViewSelectionMode : INT32
    {
        ListViewSelectionMode_None = 0,
        ListViewSelectionMode_Single = 1,
        ListViewSelectionMode_Multiple = 2,
        ListViewSelectionMode_Extended = 3
    };

    enum ScrollMode : INT32
    {
        ScrollMode_Disabled = 0,
        ScrollMode_Enabled = 1,
        ScrollMode_Auto = 2
    };

    enum ScrollBarVisibility : INT32
    {
        ScrollBarVisibility_Disabled = 0,
        ScrollBarVisibility_Auto = 1,
        ScrollBarVisibility_Hidden = 2,
        ScrollBarVisibility_Visible = 3
    };

    enum Orientation : INT32
    {
        Orientation_Vertical = 0,
        Orientation_Horizontal = 1
    };
}

namespace ABI::Windows::UI::Xaml::Controls::Primitives
{
    enum FlyoutPlacementMode : INT32
    {
        FlyoutPlacementMode_Top = 0,
        FlyoutPlacementMode_Bottom = 1,
        FlyoutPlacementMode_Left = 2,
        FlyoutPlacementMode_Right = 3,
        FlyoutPlacementMode_Full = 4
    };

    enum SnapPointsAlignment : INT32
    {
        SnapPointsAlignment_Near = 0,
        SnapPointsAlignment_Center = 1,
        SnapPointsAlignment_Far = 2
    };
}

namespace ABI::Windows::UI::Xaml::Input
{
    enum ManipulationModes : UINT32;
}

namespace ABI::Windows::UI
{
    struct IUIContext;
}

namespace ABI::Windows::UI::Core
{
    struct ICoreDispatcher;
    struct ICoreWindow;
}

namespace ABI::Windows::UI::Xaml
{
    enum ElementSoundKind : INT32;
    enum ElementSoundMode : INT32;
    enum ElementSoundPlayerState : INT32;
    enum FlowDirection : INT32;
    enum FocusState : INT32;
    enum HorizontalAlignment : INT32;
    struct IApplication;
    struct ICreateDefaultValueCallback;
    struct IDependencyProperty;
    struct IDependencyPropertyChangedEventHandler;
    struct IDragEventArgs;
    struct IDragEventHandler;
    struct IPropertyChangedCallback;
    struct IPropertyMetadata;
    struct IResourceDictionary;
    struct IRoutedEvent;
    struct ISizeChangedEventArgs;
    struct ISizeChangedEventHandler;
    struct IStyle;
    struct IVisualStateManager;
    struct IWindow;
    struct IWindowActivatedEventHandler;
    struct IWindowClosedEventHandler;
    struct IWindowSizeChangedEventHandler;
    struct IWindowVisibilityChangedEventHandler;
    struct IXamlRoot;
    class ResourceDictionary;
    class TriggerBase;
    class UIElement;
    enum VerticalAlignment : INT32;
    enum Visibility : INT32;
    class VisualStateGroup;
}

namespace ABI::Windows::UI::Xaml::Controls
{
    enum ClickMode : INT32;
    class ColumnDefinition;
    class RowDefinition;
    class DatePickedEventArgs;
    class DatePickerFlyout;
    class DatePickerValueChangedEventArgs;
    class GroupStyle;
    struct IControl;
    struct IControlTemplate;
    struct IDataTemplateSelector;
    struct IDragItemsStartingEventHandler;
    struct IGroupStyleSelector;
    struct IItemContainerGenerator;
    struct IItemsPanelTemplate;
    struct IScrollViewerView;
    struct IStyleSelector;
    enum IncrementalLoadingTrigger : INT32;
    class ItemsPickedEventArgs;
    enum LightDismissOverlayMode : INT32;
    class ListPickerFlyout;
    enum ListPickerFlyoutSelectionMode : INT32;
    enum ListViewSelectionMode : INT32;
    enum Orientation : INT32;
    class PickerConfirmedEventArgs;
    class PickerFlyout;
    enum ScrollBarVisibility : INT32;
    enum ScrollIntoViewAlignment : INT32;
    enum ScrollMode : INT32;
    class ScrollViewerViewChangedEventArgs;
    enum SnapPointsType : INT32;
    class TimePickedEventArgs;
    class TimePickerFlyout;
    class TimePickerValueChangedEventArgs;
    enum ZoomMode : INT32;
}

namespace ABI::Windows::UI::Xaml::Data
{
    struct IBindingBase;
    struct LoadMoreItemsResult;
}

namespace ABI::Windows::UI::Xaml::Input
{
    struct ICommand;
    struct IDoubleTappedEventHandler;
    struct IDoubleTappedRoutedEventArgs;
    struct IHoldingEventHandler;
    struct IHoldingRoutedEventArgs;
    struct IKeyEventHandler;
    struct IKeyRoutedEventArgs;
    struct IManipulationCompletedEventHandler;
    struct IManipulationCompletedRoutedEventArgs;
    struct IManipulationDeltaEventHandler;
    struct IManipulationDeltaRoutedEventArgs;
    struct IManipulationInertiaStartingEventHandler;
    struct IManipulationInertiaStartingRoutedEventArgs;
    struct IManipulationStartedEventHandler;
    struct IManipulationStartedRoutedEventArgs;
    struct IManipulationStartingEventHandler;
    struct IManipulationStartingRoutedEventArgs;
    struct IPointer;
    struct IPointerEventHandler;
    struct IPointerRoutedEventArgs;
    struct IProcessKeyboardAcceleratorEventArgs;
    struct IRightTappedEventHandler;
    struct IRightTappedRoutedEventArgs;
    struct ITappedEventHandler;
    struct ITappedRoutedEventArgs;
    enum KeyboardNavigationMode : INT32;
    class Pointer;
}

namespace ABI::Windows::UI::Xaml::Media
{
    struct IBrush;
    struct ICacheMode;
    struct IFontFamily;
    struct IGeneralTransform;
    struct IProjection;
    struct IRectangleGeometry;
    struct IShadow;
    struct ITransform;
}

namespace ABI::Windows::UI::Xaml::Automation::Peers
{
    enum AutomationLiveSetting : INT32;
    struct IAutomationPeer;
}

namespace ABI::Windows::UI::Xaml::Controls::Primitives
{
    class FlyoutBase;
    class FlyoutBaseClosingEventArgs;
    enum FlyoutPlacementMode : INT32;
    enum FlyoutShowMode : INT32;
    struct IComboBoxTemplateSettings;
    struct IFlyoutShowOptions;
    enum SnapPointsAlignment : INT32;
}

namespace ABI::Windows::UI::Xaml::Media::Animation
{
    class Transition;
}

namespace ABI::Windows::UI::Xaml
{
    struct __declspec(uuid("5c526665-f60e-4912-af59-5fe0680f089d")) __declspec(novtable) IDependencyObject : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetValue(wux::IDependencyProperty *Dp, IInspectable **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetValue(wux::IDependencyProperty *Dp, IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE ClearValue(wux::IDependencyProperty *Dp) = 0;
        virtual HRESULT STDMETHODCALLTYPE ReadLocalValue(wux::IDependencyProperty *Dp, IInspectable **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetAnimationBaseValue(wux::IDependencyProperty *Dp, IInspectable **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Dispatcher(wuc::ICoreDispatcher **Value) = 0;
    };

    struct __declspec(uuid("85b13970-9bc4-4e96-acf1-30c8fd3d55c8")) __declspec(novtable) IDependencyProperty : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetMetadata(wuxint::TypeName ForType, wux::IPropertyMetadata **Result) = 0;
    };

    struct __declspec(uuid("49e5f28f-8259-4d5c-aae0-83d56dbb68d9")) __declspec(novtable) IDependencyPropertyStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_UnsetValue(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE Register(HSTRING Name, wuxint::TypeName PropertyType, wuxint::TypeName OwnerType, wux::IPropertyMetadata *TypeMetadata, wux::IDependencyProperty **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE RegisterAttached(HSTRING Name, wuxint::TypeName PropertyType, wuxint::TypeName OwnerType, wux::IPropertyMetadata *DefaultMetadata, wux::IDependencyProperty **Result) = 0;
    };

    struct __declspec(uuid("814ef30d-8d18-448a-8644-f2cb51e70380")) __declspec(novtable) IPropertyMetadata : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_DefaultValue(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CreateDefaultValueCallback(wux::ICreateDefaultValueCallback **Value) = 0;
    };

    struct __declspec(uuid("c1b81cc0-57cd-4f2f-b0a9-e1801b28f76b")) __declspec(novtable) IPropertyMetadataFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstanceWithDefaultValue(IInspectable *DefaultValue, IInspectable *BaseInterface, IInspectable **InnerInterface, wux::IPropertyMetadata **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateInstanceWithDefaultValueAndCallback(IInspectable *DefaultValue, wux::IPropertyChangedCallback *PropertyChangedCallback, IInspectable *BaseInterface, IInspectable **InnerInterface, wux::IPropertyMetadata **Value) = 0;
    };

    struct __declspec(uuid("81212c2b-24d0-4957-abc3-224470a93a4e")) __declspec(novtable) IDependencyPropertyChangedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Property(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_OldValue(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NewValue(IInspectable **Value) = 0;
    };

    struct __declspec(uuid("5a9f8a25-d142-44a4-8231-fd676724f29b")) __declspec(novtable) IPropertyChangedCallback : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(wux::IDependencyObject *D, wux::IDependencyPropertyChangedEventArgs *E) = 0;
    };

    struct __declspec(uuid("5c985ac6-d802-4b38-a223-bf070c43fedf")) __declspec(novtable) IRoutedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_OriginalSource(IInspectable **Value) = 0;
    };

    struct __declspec(uuid("a856e674-b0b6-4bc3-bba8-1ba06e40d4b5")) __declspec(novtable) IRoutedEventHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable *Sender, wux::IRoutedEventArgs *E) = 0;
    };

    struct __declspec(uuid("676d0be9-b65c-41c6-ba40-58cf87f201c1")) __declspec(novtable) IUIElement : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_DesiredSize(wf::Size *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AllowDrop(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_AllowDrop(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Opacity(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Opacity(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Clip(wuxm::IRectangleGeometry **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Clip(wuxm::IRectangleGeometry *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RenderTransform(wuxm::ITransform **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_RenderTransform(wuxm::ITransform *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Projection(wuxm::IProjection **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Projection(wuxm::IProjection *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RenderTransformOrigin(wf::Point *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_RenderTransformOrigin(wf::Point Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsHitTestVisible(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsHitTestVisible(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Visibility(wux::Visibility *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Visibility(wux::Visibility Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RenderSize(wf::Size *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_UseLayoutRounding(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_UseLayoutRounding(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Transitions(wfc::IVector<wuxma::Transition *> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Transitions(wfc::IVector<wuxma::Transition *> *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CacheMode(wuxm::ICacheMode **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_CacheMode(wuxm::ICacheMode *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsTapEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsTapEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsDoubleTapEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsDoubleTapEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsRightTapEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsRightTapEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsHoldingEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsHoldingEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ManipulationMode(wuxi::ManipulationModes *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ManipulationMode(wuxi::ManipulationModes Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_PointerCaptures(wfc::IVectorView<wuxi::Pointer *> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_KeyUp(wuxi::IKeyEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_KeyUp(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_KeyDown(wuxi::IKeyEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_KeyDown(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_GotFocus(wux::IRoutedEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_GotFocus(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_LostFocus(wux::IRoutedEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_LostFocus(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_DragEnter(wux::IDragEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_DragEnter(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_DragLeave(wux::IDragEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_DragLeave(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_DragOver(wux::IDragEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_DragOver(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Drop(wux::IDragEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Drop(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_PointerPressed(wuxi::IPointerEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_PointerPressed(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_PointerMoved(wuxi::IPointerEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_PointerMoved(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_PointerReleased(wuxi::IPointerEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_PointerReleased(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_PointerEntered(wuxi::IPointerEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_PointerEntered(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_PointerExited(wuxi::IPointerEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_PointerExited(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_PointerCaptureLost(wuxi::IPointerEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_PointerCaptureLost(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_PointerCanceled(wuxi::IPointerEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_PointerCanceled(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_PointerWheelChanged(wuxi::IPointerEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_PointerWheelChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Tapped(wuxi::ITappedEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Tapped(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_DoubleTapped(wuxi::IDoubleTappedEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_DoubleTapped(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Holding(wuxi::IHoldingEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Holding(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_RightTapped(wuxi::IRightTappedEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_RightTapped(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ManipulationStarting(wuxi::IManipulationStartingEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ManipulationStarting(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ManipulationInertiaStarting(wuxi::IManipulationInertiaStartingEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ManipulationInertiaStarting(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ManipulationStarted(wuxi::IManipulationStartedEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ManipulationStarted(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ManipulationDelta(wuxi::IManipulationDeltaEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ManipulationDelta(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ManipulationCompleted(wuxi::IManipulationCompletedEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ManipulationCompleted(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE Measure(wf::Size AvailableSize) = 0;
        virtual HRESULT STDMETHODCALLTYPE Arrange(wf::Rect FinalRect) = 0;
        virtual HRESULT STDMETHODCALLTYPE CapturePointer(wuxi::IPointer *Value, boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE ReleasePointerCapture(wuxi::IPointer *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE ReleasePointerCaptures() = 0;
        virtual HRESULT STDMETHODCALLTYPE AddHandler(wux::IRoutedEvent *RoutedEvent, IInspectable *Handler, boolean HandledEventsToo) = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveHandler(wux::IRoutedEvent *RoutedEvent, IInspectable *Handler) = 0;
        virtual HRESULT STDMETHODCALLTYPE TransformToVisual(wux::IUIElement *Visual, wuxm::IGeneralTransform **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE InvalidateMeasure() = 0;
        virtual HRESULT STDMETHODCALLTYPE InvalidateArrange() = 0;
        virtual HRESULT STDMETHODCALLTYPE UpdateLayout() = 0;
    };

    struct __declspec(uuid("608d2f1d-7858-4aeb-89e4-b54e2c7ed3d3")) __declspec(novtable) IUIElementOverrides : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE OnCreateAutomationPeer(wuxap::IAutomationPeer **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnDisconnectVisualChildren() = 0;
        virtual HRESULT STDMETHODCALLTYPE FindSubElementsForTouchTargeting(wf::Point Point, wf::Rect BoundingRect, wfc::IIterable<wfc::IIterable<wf::Point> *> **Result) = 0;
    };

    struct __declspec(uuid("d531c629-ad2c-5f6b-adcf-fb87287d18d7")) __declspec(novtable) IUIElement10 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ActualOffset(wf::Numerics::Vector3 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ActualSize(wf::Numerics::Vector2 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_XamlRoot(wux::IXamlRoot **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_XamlRoot(wux::IXamlRoot *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_UIContext(wu::IUIContext **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Shadow(wuxm::IShadow **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Shadow(wuxm::IShadow *Value) = 0;
    };

    struct __declspec(uuid("a391d09b-4a99-4b7c-9d8d-6fa5d01f6fbf")) __declspec(novtable) IFrameworkElement : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Triggers(wfc::IVector<wux::TriggerBase *> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Resources(wux::IResourceDictionary **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Resources(wux::IResourceDictionary *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Tag(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Tag(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Language(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Language(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ActualWidth(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ActualHeight(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Width(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Width(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Height(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Height(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MinWidth(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_MinWidth(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MaxWidth(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_MaxWidth(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MinHeight(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_MinHeight(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MaxHeight(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_MaxHeight(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HorizontalAlignment(wux::HorizontalAlignment *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_HorizontalAlignment(wux::HorizontalAlignment Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_VerticalAlignment(wux::VerticalAlignment *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_VerticalAlignment(wux::VerticalAlignment Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Margin(wux::Thickness *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Margin(wux::Thickness Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Name(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Name(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BaseUri(wf::IUriRuntimeClass **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DataContext(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_DataContext(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Style(wux::IStyle **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Style(wux::IStyle *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Parent(wux::IDependencyObject **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FlowDirection(wux::FlowDirection *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_FlowDirection(wux::FlowDirection Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Loaded(wux::IRoutedEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Loaded(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Unloaded(wux::IRoutedEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Unloaded(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_SizeChanged(wux::ISizeChangedEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_SizeChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_LayoutUpdated(wf::IEventHandler<IInspectable *> *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_LayoutUpdated(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE FindName(HSTRING Name, IInspectable **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetBinding(wux::IDependencyProperty *Dp, wuxd::IBindingBase *Binding) = 0;
    };

    struct __declspec(uuid("da007e54-b3c2-4b9a-aa8e-d3f071262b97")) __declspec(novtable) IFrameworkElementOverrides : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE MeasureOverride(wf::Size AvailableSize, wf::Size *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE ArrangeOverride(wf::Size FinalSize, wf::Size *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnApplyTemplate() = 0;
    };

    struct __declspec(uuid("9910aec7-8ab5-4118-9bc6-09f45a35073d")) __declspec(novtable) IDataTemplate : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE LoadContent(wux::IDependencyObject **Result) = 0;
    };

    struct __declspec(uuid("c1ea4f24-d6de-4191-8e3a-f48601f7489c")) __declspec(novtable) IResourceDictionary : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Source(wf::IUriRuntimeClass **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Source(wf::IUriRuntimeClass *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MergedDictionaries(wfc::IVector<wux::ResourceDictionary *> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ThemeDictionaries(wfc::IMap<IInspectable *, IInspectable *> **Value) = 0;
    };

    struct __declspec(uuid("01d0e9e0-d713-414e-a74e-e63ec7ac8c3d")) __declspec(novtable) IVisualStateManagerStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetVisualStateGroups(wux::IFrameworkElement *Obj, wfc::IVector<wux::VisualStateGroup *> **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CustomVisualStateManagerProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetCustomVisualStateManager(wux::IFrameworkElement *Obj, wux::IVisualStateManager **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetCustomVisualStateManager(wux::IFrameworkElement *Obj, wux::IVisualStateManager *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GoToState(wuxc::IControl *Control, HSTRING StateName, boolean UseTransitions, boolean *Result) = 0;
    };

    struct __declspec(uuid("217a9004-981d-41c9-b152-ada911a4b13a")) __declspec(novtable) IElementSoundPlayerStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Volume(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Volume(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_State(wux::ElementSoundPlayerState *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_State(wux::ElementSoundPlayerState Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE Play(wux::ElementSoundKind Sound) = 0;
    };

    struct __declspec(uuid("93328409-4ea1-4afa-83dc-0c4e73e88bb1")) __declspec(novtable) IWindowStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Current(wux::IWindow **Value) = 0;
    };

    struct __declspec(uuid("3276167d-c9f6-462d-9de2-ae4c1fd8c2e5")) __declspec(novtable) IWindow : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Bounds(wf::Rect *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Visible(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Content(wux::IUIElement **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Content(wux::IUIElement *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CoreWindow(wuc::ICoreWindow **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Dispatcher(wuc::ICoreDispatcher **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Activated(wux::IWindowActivatedEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Activated(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Closed(wux::IWindowClosedEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Closed(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_SizeChanged(wux::IWindowSizeChangedEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_SizeChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_VisibilityChanged(wux::IWindowVisibilityChangedEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_VisibilityChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE Activate() = 0;
        virtual HRESULT STDMETHODCALLTYPE Close() = 0;
    };

    struct __declspec(uuid("1115b13c-25d2-480b-89dc-eb3dcbd6b7fa")) __declspec(novtable) ISizeChangedEventHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable *Sender, wux::ISizeChangedEventArgs *E) = 0;
    };
}

namespace ABI::Windows::UI::Xaml::Controls
{
    struct __declspec(uuid("e39099f2-3aff-4792-909e-2d9941ec0357")) __declspec(novtable) ITimePicker : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Header(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Header(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HeaderTemplate(wux::IDataTemplate **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_HeaderTemplate(wux::IDataTemplate *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ClockIdentifier(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ClockIdentifier(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MinuteIncrement(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_MinuteIncrement(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Time(wf::TimeSpan *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Time(wf::TimeSpan Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_TimeChanged(wf::IEventHandler<wuxc::TimePickerValueChangedEventArgs *> *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_TimeChanged(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("0ff0798c-f922-419f-8b3d-23ee7586d48e")) __declspec(novtable) ITimePicker2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_LightDismissOverlayMode(wuxc::LightDismissOverlayMode *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_LightDismissOverlayMode(wuxc::LightDismissOverlayMode Value) = 0;
    };

    struct __declspec(uuid("06da3946-08b8-4103-8b8a-093efd6a7657")) __declspec(novtable) IDatePicker : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Header(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Header(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HeaderTemplate(wux::IDataTemplate **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_HeaderTemplate(wux::IDataTemplate *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CalendarIdentifier(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_CalendarIdentifier(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Date(wf::DateTime *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Date(wf::DateTime Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DayVisible(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_DayVisible(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MonthVisible(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_MonthVisible(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_YearVisible(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_YearVisible(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DayFormat(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_DayFormat(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MonthFormat(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_MonthFormat(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_YearFormat(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_YearFormat(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MinYear(wf::DateTime *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_MinYear(wf::DateTime Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MaxYear(wf::DateTime *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_MaxYear(wf::DateTime Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Orientation(wuxc::Orientation *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Orientation(wuxc::Orientation Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_DateChanged(wf::IEventHandler<wuxc::DatePickerValueChangedEventArgs *> *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_DateChanged(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("bb28b475-2c1f-4340-9e30-948f99c9e57a")) __declspec(novtable) IDatePicker2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_LightDismissOverlayMode(wuxc::LightDismissOverlayMode *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_LightDismissOverlayMode(wuxc::LightDismissOverlayMode Value) = 0;
    };

    struct __declspec(uuid("b9a8d05c-ac97-47f1-a5f4-3f9f4d4b116c")) __declspec(novtable) IComboBox : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsDropDownOpen(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsDropDownOpen(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsEditable(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsSelectionBoxHighlighted(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MaxDropDownHeight(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_MaxDropDownHeight(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectionBoxItem(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectionBoxItemTemplate(wux::IDataTemplate **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TemplateSettings(wuxcp::IComboBoxTemplateSettings **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_DropDownClosed(wf::IEventHandler<IInspectable *> *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_DropDownClosed(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_DropDownOpened(wf::IEventHandler<IInspectable *> *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_DropDownOpened(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("f4a91dd8-d979-4381-8652-bda0342a765e")) __declspec(novtable) IItemsControl : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ItemsSource(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ItemsSource(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Items(wfc::IObservableVector<IInspectable *> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ItemTemplate(wux::IDataTemplate **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ItemTemplate(wux::IDataTemplate *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ItemTemplateSelector(wuxc::IDataTemplateSelector **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ItemTemplateSelector(wuxc::IDataTemplateSelector *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ItemsPanel(wuxc::IItemsPanelTemplate **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ItemsPanel(wuxc::IItemsPanelTemplate *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DisplayMemberPath(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_DisplayMemberPath(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ItemContainerStyle(wux::IStyle **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ItemContainerStyle(wux::IStyle *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ItemContainerStyleSelector(wuxc::IStyleSelector **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ItemContainerStyleSelector(wuxc::IStyleSelector *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ItemContainerGenerator(wuxc::IItemContainerGenerator **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ItemContainerTransitions(wfc::IVector<wuxma::Transition *> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ItemContainerTransitions(wfc::IVector<wuxma::Transition *> *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_GroupStyle(wfc::IObservableVector<wuxc::GroupStyle *> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_GroupStyleSelector(wuxc::IGroupStyleSelector **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_GroupStyleSelector(wuxc::IGroupStyleSelector *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsGrouping(boolean *Value) = 0;
    };

    struct __declspec(uuid("a8912263-2951-4f58-a9c5-5a134eaa7f07")) __declspec(novtable) IControl : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_FontSize(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_FontSize(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FontFamily(wuxm::IFontFamily **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_FontFamily(wuxm::IFontFamily *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FontWeight(wu::Text::FontWeight *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_FontWeight(wu::Text::FontWeight Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FontStyle(wu::Text::FontStyle *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_FontStyle(wu::Text::FontStyle Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FontStretch(wu::Text::FontStretch *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_FontStretch(wu::Text::FontStretch Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CharacterSpacing(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_CharacterSpacing(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Foreground(wuxm::IBrush **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Foreground(wuxm::IBrush *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsTabStop(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsTabStop(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TabIndex(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_TabIndex(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TabNavigation(wuxi::KeyboardNavigationMode *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_TabNavigation(wuxi::KeyboardNavigationMode Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Template(wuxc::IControlTemplate **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Template(wuxc::IControlTemplate *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Padding(wux::Thickness *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Padding(wux::Thickness Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HorizontalContentAlignment(wux::HorizontalAlignment *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_HorizontalContentAlignment(wux::HorizontalAlignment Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_VerticalContentAlignment(wux::VerticalAlignment *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_VerticalContentAlignment(wux::VerticalAlignment Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Background(wuxm::IBrush **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Background(wuxm::IBrush *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BorderThickness(wux::Thickness *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_BorderThickness(wux::Thickness Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BorderBrush(wuxm::IBrush **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_BorderBrush(wuxm::IBrush *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FocusState(wux::FocusState *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_IsEnabledChanged(wux::IDependencyPropertyChangedEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_IsEnabledChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE ApplyTemplate(boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE Focus(wux::FocusState Value, boolean *Result) = 0;
    };

    struct __declspec(uuid("1791587a-2a7c-4981-a2d8-ab99fffc65b9")) __declspec(novtable) IControlProtected : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_DefaultStyleKey(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_DefaultStyleKey(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetTemplateChild(HSTRING ChildName, wux::IDependencyObject **Result) = 0;
    };

    struct __declspec(uuid("a09691df-9824-41fe-b530-b0d8990e64c1")) __declspec(novtable) IControlOverrides : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE OnPointerEntered(wuxi::IPointerRoutedEventArgs *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnPointerPressed(wuxi::IPointerRoutedEventArgs *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnPointerMoved(wuxi::IPointerRoutedEventArgs *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnPointerReleased(wuxi::IPointerRoutedEventArgs *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnPointerExited(wuxi::IPointerRoutedEventArgs *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnPointerCaptureLost(wuxi::IPointerRoutedEventArgs *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnPointerCanceled(wuxi::IPointerRoutedEventArgs *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnPointerWheelChanged(wuxi::IPointerRoutedEventArgs *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnTapped(wuxi::ITappedRoutedEventArgs *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnDoubleTapped(wuxi::IDoubleTappedRoutedEventArgs *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnHolding(wuxi::IHoldingRoutedEventArgs *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnRightTapped(wuxi::IRightTappedRoutedEventArgs *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnManipulationStarting(wuxi::IManipulationStartingRoutedEventArgs *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnManipulationInertiaStarting(wuxi::IManipulationInertiaStartingRoutedEventArgs *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnManipulationStarted(wuxi::IManipulationStartedRoutedEventArgs *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnManipulationDelta(wuxi::IManipulationDeltaRoutedEventArgs *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnManipulationCompleted(wuxi::IManipulationCompletedRoutedEventArgs *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnKeyUp(wuxi::IKeyRoutedEventArgs *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnKeyDown(wuxi::IKeyRoutedEventArgs *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnGotFocus(wux::IRoutedEventArgs *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnLostFocus(wux::IRoutedEventArgs *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnDragEnter(wux::IDragEventArgs *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnDragLeave(wux::IDragEventArgs *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnDragOver(wux::IDragEventArgs *E) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnDrop(wux::IDragEventArgs *E) = 0;
    };

    struct __declspec(uuid("b12b1d5a-6419-4e16-b212-a45336b75778")) __declspec(novtable) IControlFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstance(IInspectable *BaseInterface, IInspectable **InnerInterface, wuxc::IControl **Value) = 0;
    };

    struct __declspec(uuid("797c4539-45bd-4633-a044-bfb02ef5170f")) __declspec(novtable) IBorder : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_BorderBrush(wuxm::IBrush **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_BorderBrush(wuxm::IBrush *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BorderThickness(wux::Thickness *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_BorderThickness(wux::Thickness Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Background(wuxm::IBrush **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Background(wuxm::IBrush *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CornerRadius(wux::CornerRadius *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_CornerRadius(wux::CornerRadius Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Padding(wux::Thickness *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Padding(wux::Thickness Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Child(wux::IUIElement **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Child(wux::IUIElement *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ChildTransitions(wfc::IVector<wuxma::Transition *> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ChildTransitions(wfc::IVector<wuxma::Transition *> *Value) = 0;
    };

    struct __declspec(uuid("a50a4bbd-8361-469c-90da-e9a40c7474df")) __declspec(novtable) IPanel : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Children(wfc::IVector<wux::UIElement *> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Background(wuxm::IBrush **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Background(wuxm::IBrush *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsItemsHost(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ChildrenTransitions(wfc::IVector<wuxma::Transition *> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ChildrenTransitions(wfc::IVector<wuxma::Transition *> *Value) = 0;
    };

    struct __declspec(uuid("f7f1b229-f024-467f-970a-7e705615db7b")) __declspec(novtable) IColumnDefinition : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Width(wux::GridLength *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Width(wux::GridLength Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MaxWidth(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_MaxWidth(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MinWidth(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_MinWidth(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ActualWidth(DOUBLE *Value) = 0;
    };

    struct __declspec(uuid("fd104460-2e15-4ba3-8b8f-fa693a4161e9")) __declspec(novtable) IGrid : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_RowDefinitions(wfc::IVector<wuxc::RowDefinition *> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ColumnDefinitions(wfc::IVector<wuxc::ColumnDefinition *> **Value) = 0;
    };

    /* Leading methods only; the border properties that follow are never called */
    struct __declspec(uuid("f76efa41-380e-45db-be87-9e1326ba4b57")) __declspec(novtable) IGridStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_RowProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetRow(wux::IFrameworkElement *Element, INT32 *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetRow(wux::IFrameworkElement *Element, INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ColumnProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetColumn(wux::IFrameworkElement *Element, INT32 *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetColumn(wux::IFrameworkElement *Element, INT32 Value) = 0;
    };

    struct __declspec(uuid("a26dd1dc-cd44-435c-be94-01d6241c231c")) __declspec(novtable) IContentControl : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Content(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Content(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ContentTemplate(wux::IDataTemplate **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ContentTemplate(wux::IDataTemplate *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ContentTemplateSelector(wuxc::IDataTemplateSelector **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ContentTemplateSelector(wuxc::IDataTemplateSelector *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ContentTransitions(wfc::IVector<wuxma::Transition *> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ContentTransitions(wfc::IVector<wuxma::Transition *> *Value) = 0;
    };

    struct __declspec(uuid("40ce5c46-2962-446f-aafb-4cdc486939c9")) __declspec(novtable) ICanvasStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_LeftProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetLeft(wux::IUIElement *Element, DOUBLE *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetLeft(wux::IUIElement *Element, DOUBLE Length) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TopProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetTop(wux::IUIElement *Element, DOUBLE *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetTop(wux::IUIElement *Element, DOUBLE Length) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ZIndexProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetZIndex(wux::IUIElement *Element, INT32 *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetZIndex(wux::IUIElement *Element, INT32 Value) = 0;
    };

    struct __declspec(uuid("64e9be00-4dc1-493d-abe7-cbd3c577490d")) __declspec(novtable) IScrollViewer : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_HorizontalScrollBarVisibility(wuxc::ScrollBarVisibility *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_HorizontalScrollBarVisibility(wuxc::ScrollBarVisibility Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_VerticalScrollBarVisibility(wuxc::ScrollBarVisibility *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_VerticalScrollBarVisibility(wuxc::ScrollBarVisibility Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsHorizontalRailEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsHorizontalRailEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsVerticalRailEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsVerticalRailEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsHorizontalScrollChainingEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsHorizontalScrollChainingEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsVerticalScrollChainingEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsVerticalScrollChainingEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsZoomChainingEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsZoomChainingEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsScrollInertiaEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsScrollInertiaEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsZoomInertiaEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsZoomInertiaEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HorizontalScrollMode(wuxc::ScrollMode *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_HorizontalScrollMode(wuxc::ScrollMode Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_VerticalScrollMode(wuxc::ScrollMode *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_VerticalScrollMode(wuxc::ScrollMode Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ZoomMode(wuxc::ZoomMode *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ZoomMode(wuxc::ZoomMode Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HorizontalSnapPointsAlignment(wuxcp::SnapPointsAlignment *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_HorizontalSnapPointsAlignment(wuxcp::SnapPointsAlignment Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_VerticalSnapPointsAlignment(wuxcp::SnapPointsAlignment *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_VerticalSnapPointsAlignment(wuxcp::SnapPointsAlignment Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HorizontalSnapPointsType(wuxc::SnapPointsType *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_HorizontalSnapPointsType(wuxc::SnapPointsType Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_VerticalSnapPointsType(wuxc::SnapPointsType *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_VerticalSnapPointsType(wuxc::SnapPointsType Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ZoomSnapPointsType(wuxc::SnapPointsType *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ZoomSnapPointsType(wuxc::SnapPointsType Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HorizontalOffset(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ViewportWidth(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ScrollableWidth(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ComputedHorizontalScrollBarVisibility(wux::Visibility *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ExtentWidth(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_VerticalOffset(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ViewportHeight(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ScrollableHeight(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ComputedVerticalScrollBarVisibility(wux::Visibility *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ExtentHeight(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MinZoomFactor(FLOAT *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_MinZoomFactor(FLOAT Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MaxZoomFactor(FLOAT *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_MaxZoomFactor(FLOAT Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ZoomFactor(FLOAT *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ZoomSnapPoints(wfc::IVector<float> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ViewChanged(wf::IEventHandler<wuxc::ScrollViewerViewChangedEventArgs *> *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ViewChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE ScrollToHorizontalOffset(DOUBLE Offset) = 0;
        virtual HRESULT STDMETHODCALLTYPE ScrollToVerticalOffset(DOUBLE Offset) = 0;
        virtual HRESULT STDMETHODCALLTYPE ZoomToFactor(FLOAT Factor) = 0;
        virtual HRESULT STDMETHODCALLTYPE InvalidateScrollInfo() = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsDeferredScrollingEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsDeferredScrollingEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BringIntoViewOnFocusChange(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_BringIntoViewOnFocusChange(boolean Value) = 0;
    };

    struct __declspec(uuid("bb739d75-e836-439e-86d5-506d2d18e404")) __declspec(novtable) ITimePickerFlyout : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ClockIdentifier(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ClockIdentifier(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Time(wf::TimeSpan *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Time(wf::TimeSpan Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MinuteIncrement(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_MinuteIncrement(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_TimePicked(wf::ITypedEventHandler<wuxc::TimePickerFlyout *, wuxc::TimePickedEventArgs *> *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_TimePicked(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE ShowAtAsync(wux::IFrameworkElement *Target, wf::IAsyncOperation<wf::IReference<wf::TimeSpan> *> **Operation) = 0;
    };

    struct __declspec(uuid("3f6728ce-2169-4003-b4a8-8de7035a0ad6")) __declspec(novtable) ITimePickerFlyoutStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ClockIdentifierProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TimeProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MinuteIncrementProperty(wux::IDependencyProperty **Value) = 0;
    };

    struct __declspec(uuid("c5320638-7a18-40ed-9fd0-4c852c09b24e")) __declspec(novtable) ITimePickerFlyoutPresenter : IInspectable
    {
    };

    struct __declspec(uuid("a13b5b68-7ee9-59f7-aad6-6532a8a8c3bf")) __declspec(novtable) ITimePickerFlyoutPresenter2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsDefaultShadowEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsDefaultShadowEnabled(boolean Value) = 0;
    };

    struct __declspec(uuid("aa5f0ddc-f2bb-53f2-a54d-b34acccf51e4")) __declspec(novtable) ITimePickerFlyoutPresenterStatics2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsDefaultShadowEnabledProperty(wux::IDependencyProperty **Value) = 0;
    };

    struct __declspec(uuid("fbf33b1a-a3a4-4df8-9228-23a5ac27df4e")) __declspec(novtable) IDatePickerFlyout : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_CalendarIdentifier(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_CalendarIdentifier(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Date(wf::DateTime *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Date(wf::DateTime Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DayVisible(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_DayVisible(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MonthVisible(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_MonthVisible(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_YearVisible(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_YearVisible(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MinYear(wf::DateTime *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_MinYear(wf::DateTime Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MaxYear(wf::DateTime *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_MaxYear(wf::DateTime Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_DatePicked(wf::ITypedEventHandler<wuxc::DatePickerFlyout *, wuxc::DatePickedEventArgs *> *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_DatePicked(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE ShowAtAsync(wux::IFrameworkElement *Target, wf::IAsyncOperation<wf::IReference<wf::DateTime> *> **Operation) = 0;
    };

    struct __declspec(uuid("cfb18dbb-9931-4119-8bda-54a86fdfac84")) __declspec(novtable) IDatePickerFlyout2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_DayFormat(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_DayFormat(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MonthFormat(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_MonthFormat(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_YearFormat(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_YearFormat(HSTRING Value) = 0;
    };

    struct __declspec(uuid("cd570377-5845-4c12-8c10-592d9fcc7cd9")) __declspec(novtable) IDatePickerFlyoutStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_CalendarIdentifierProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DateProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DayVisibleProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MonthVisibleProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_YearVisibleProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MinYearProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MaxYearProperty(wux::IDependencyProperty **Value) = 0;
    };

    struct __declspec(uuid("afd3e569-81e6-4b54-84a9-68079b73e34e")) __declspec(novtable) IDatePickerFlyoutStatics2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_DayFormatProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MonthFormatProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_YearFormatProperty(wux::IDependencyProperty **Value) = 0;
    };

    struct __declspec(uuid("9d9bc289-00d2-4aac-9c85-d74f06367887")) __declspec(novtable) IDatePickerFlyoutItem : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_PrimaryText(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_PrimaryText(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SecondaryText(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SecondaryText(HSTRING Value) = 0;
    };

    struct __declspec(uuid("aa9c91da-07f6-4cdf-89b4-dda3bdb0ea6b")) __declspec(novtable) IDatePickerFlyoutItemStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_PrimaryTextProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SecondaryTextProperty(wux::IDependencyProperty **Value) = 0;
    };

    struct __declspec(uuid("7c62f70e-2ddc-4381-832f-54cbdfaa849a")) __declspec(novtable) IDatePickerFlyoutPresenter : IInspectable
    {
    };

    struct __declspec(uuid("c5b2578f-96d8-55cc-97ee-3f88fc85e479")) __declspec(novtable) IDatePickerFlyoutPresenter2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsDefaultShadowEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsDefaultShadowEnabled(boolean Value) = 0;
    };

    struct __declspec(uuid("4dc0c49e-1f8e-5966-bbdb-215750c73aba")) __declspec(novtable) IDatePickerFlyoutPresenterStatics2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsDefaultShadowEnabledProperty(wux::IDependencyProperty **Value) = 0;
    };

    struct __declspec(uuid("a1527b12-59c1-4521-b28c-b176675e7c5a")) __declspec(novtable) IDatePickedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_OldDate(wf::DateTime *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NewDate(wf::DateTime *Value) = 0;
    };

    struct __declspec(uuid("8ad3ff21-5f66-4785-b999-24fef39fb6db")) __declspec(novtable) ITimePickedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_OldTime(wf::TimeSpan *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NewTime(wf::TimeSpan *Value) = 0;
    };

    struct __declspec(uuid("0f0cb9d7-e5f3-45e6-9063-ff7bbb193c47")) __declspec(novtable) IListPickerFlyout : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ItemsSource(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ItemsSource(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ItemTemplate(wux::IDataTemplate **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ItemTemplate(wux::IDataTemplate *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DisplayMemberPath(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_DisplayMemberPath(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectionMode(wuxc::ListPickerFlyoutSelectionMode *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SelectionMode(wuxc::ListPickerFlyoutSelectionMode Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectedIndex(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SelectedIndex(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectedItem(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SelectedItem(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectedValue(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SelectedValue(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectedValuePath(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SelectedValuePath(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectedItems(wfc::IVector<IInspectable *> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ItemsPicked(wf::ITypedEventHandler<wuxc::ListPickerFlyout *, wuxc::ItemsPickedEventArgs *> *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ItemsPicked(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE ShowAtAsync(wux::IFrameworkElement *Target, wf::IAsyncOperation<wfc::IVectorView<IInspectable *> *> **Operation) = 0;
    };

    struct __declspec(uuid("fee25b97-8b96-4602-81d2-82fd8e0f7ea8")) __declspec(novtable) IListPickerFlyoutStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ItemsSourceProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ItemTemplateProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DisplayMemberPathProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectionModeProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectedIndexProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectedItemProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectedValueProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectedValuePathProperty(wux::IDependencyProperty **Value) = 0;
    };

    struct __declspec(uuid("68155fb3-883e-417a-80d0-e2fd88410084")) __declspec(novtable) IListPickerFlyoutPresenter : IInspectable
    {
    };

    struct __declspec(uuid("f95b9aac-a621-488e-9156-8ee31165be04")) __declspec(novtable) IItemsPickedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_AddedItems(wfc::IVector<IInspectable *> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RemovedItems(wfc::IVector<IInspectable *> **Value) = 0;
    };

    struct __declspec(uuid("a336ffdb-08d9-43e6-944e-f2e5c7cee630")) __declspec(novtable) IPickerFlyout : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Content(wux::IUIElement **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Content(wux::IUIElement *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ConfirmationButtonsVisible(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ConfirmationButtonsVisible(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Confirmed(wf::ITypedEventHandler<wuxc::PickerFlyout *, wuxc::PickerConfirmedEventArgs *> *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Confirmed(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE ShowAtAsync(wux::IFrameworkElement *Target, wf::IAsyncOperation<bool> **Operation) = 0;
    };

    struct __declspec(uuid("af18a436-f38a-4abd-b933-6286c115b07f")) __declspec(novtable) IPickerFlyoutStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ContentProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ConfirmationButtonsVisibleProperty(wux::IDependencyProperty **Value) = 0;
    };

    struct __declspec(uuid("5884c978-6b27-4b38-a9ae-677c2994652e")) __declspec(novtable) IPickerFlyoutPresenter : IInspectable
    {
    };

    struct __declspec(uuid("447a9b51-1e23-4779-992b-986849713941")) __declspec(novtable) IPickerConfirmedEventArgs : IInspectable
    {
    };

    struct __declspec(uuid("9c314242-f29a-494d-a3a5-d4c7b2a46852")) __declspec(novtable) IItemClickEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ClickedItem(IInspectable **Value) = 0;
    };

    struct __declspec(uuid("3df6d14e-e18a-4a75-9395-627c5f3cd489")) __declspec(novtable) IItemClickEventHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable *Sender, wuxc::IItemClickEventArgs *E) = 0;
    };

    struct __declspec(uuid("c972d2dc-b609-4758-851e-a799c21de97d")) __declspec(novtable) ISelectionChangedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_AddedItems(wfc::IVector<IInspectable *> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RemovedItems(wfc::IVector<IInspectable *> **Value) = 0;
    };

    struct __declspec(uuid("e1a05352-5aa0-42ca-9cd9-068a14db6e68")) __declspec(novtable) ISelectionChangedEventHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable *Sender, wuxc::ISelectionChangedEventArgs *E) = 0;
    };

    struct __declspec(uuid("3d0813ba-6890-4537-bfe5-796d9458edd6")) __declspec(novtable) IListViewBase : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_SelectedItems(wfc::IVector<IInspectable *> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectionMode(wuxc::ListViewSelectionMode *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SelectionMode(wuxc::ListViewSelectionMode Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsSwipeEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsSwipeEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CanDragItems(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_CanDragItems(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CanReorderItems(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_CanReorderItems(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsItemClickEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsItemClickEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DataFetchSize(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_DataFetchSize(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IncrementalLoadingThreshold(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IncrementalLoadingThreshold(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IncrementalLoadingTrigger(wuxc::IncrementalLoadingTrigger *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IncrementalLoadingTrigger(wuxc::IncrementalLoadingTrigger Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ItemClick(wuxc::IItemClickEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ItemClick(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_DragItemsStarting(wuxc::IDragItemsStartingEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_DragItemsStarting(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE ScrollIntoView(IInspectable *Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE SelectAll() = 0;
        virtual HRESULT STDMETHODCALLTYPE LoadMoreItemsAsync(wf::IAsyncOperation<wuxd::LoadMoreItemsResult> **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE ScrollIntoViewWithAlignment(IInspectable *Item, wuxc::ScrollIntoViewAlignment Alignment) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Header(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Header(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HeaderTemplate(wux::IDataTemplate **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_HeaderTemplate(wux::IDataTemplate *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HeaderTransitions(wfc::IVector<wuxma::Transition *> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_HeaderTransitions(wfc::IVector<wuxma::Transition *> *Value) = 0;
    };
}

namespace ABI::Windows::UI::Xaml::Controls::Primitives
{
    struct __declspec(uuid("723eea0b-d12e-430d-a9f0-9bb32bbf9913")) __declspec(novtable) IFlyoutBase : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Placement(wuxcp::FlyoutPlacementMode *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Placement(wuxcp::FlyoutPlacementMode Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Opened(wf::IEventHandler<IInspectable *> *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Opened(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Closed(wf::IEventHandler<IInspectable *> *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Closed(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Opening(wf::IEventHandler<IInspectable *> *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Opening(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE ShowAt(wux::IFrameworkElement *PlacementTarget) = 0;
        virtual HRESULT STDMETHODCALLTYPE Hide() = 0;
    };

    struct __declspec(uuid("f82b435e-65b3-41c6-a9e2-77b67bc4c00c")) __declspec(novtable) IFlyoutBase2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Target(wux::IFrameworkElement **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AllowFocusOnInteraction(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_AllowFocusOnInteraction(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LightDismissOverlayMode(wuxc::LightDismissOverlayMode *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_LightDismissOverlayMode(wuxc::LightDismissOverlayMode Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AllowFocusWhenDisabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_AllowFocusWhenDisabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ElementSoundMode(wux::ElementSoundMode *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ElementSoundMode(wux::ElementSoundMode Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Closing(wf::ITypedEventHandler<wuxcp::FlyoutBase *, wuxcp::FlyoutBaseClosingEventArgs *> *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Closing(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("ad3ec0c7-12bb-5a73-b78e-105192ca73d6")) __declspec(novtable) IFlyoutBase5 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ShowMode(wuxcp::FlyoutShowMode *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ShowMode(wuxcp::FlyoutShowMode Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_InputDevicePrefersPrimaryCommands(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AreOpenCloseAnimationsEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_AreOpenCloseAnimationsEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsOpen(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE ShowAt(wux::IDependencyObject *PlacementTarget, wuxcp::IFlyoutShowOptions *ShowOptions) = 0;
    };

    struct __declspec(uuid("5399de8c-06cc-5b52-b65a-ff9322d1c940")) __declspec(novtable) IFlyoutBase6 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ShouldConstrainToRootBounds(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ShouldConstrainToRootBounds(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsConstrainedToRootBounds(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_XamlRoot(wux::IXamlRoot **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_XamlRoot(wux::IXamlRoot *Value) = 0;
    };

    struct __declspec(uuid("1c3363d7-fca7-407e-920e-70e15e9f0bf1")) __declspec(novtable) IFlyoutBaseFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstance(IInspectable *BaseInterface, IInspectable **InnerInterface, wuxcp::IFlyoutBase **Value) = 0;
    };

    struct __declspec(uuid("101dec86-6f4d-45a4-9d0e-3ece6f16977e")) __declspec(novtable) IFlyoutBaseOverrides : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreatePresenter(wuxc::IControl **Result) = 0;
    };

    struct __declspec(uuid("a6bfd04d-5ff3-4418-add8-4042a88d2da5")) __declspec(novtable) IFlyoutBaseOverrides4 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE OnProcessKeyboardAccelerators(wuxi::IProcessKeyboardAcceleratorEventArgs *Args) = 0;
    };

    struct __declspec(uuid("e33574ea-1076-44d1-9383-dc24ac5cff2a")) __declspec(novtable) IPickerFlyoutBase : IInspectable
    {
    };

    struct __declspec(uuid("5bfc4f4a-4822-47b4-a958-77c20ba120d3")) __declspec(novtable) IPickerFlyoutBaseOverrides : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE OnConfirmed() = 0;
        virtual HRESULT STDMETHODCALLTYPE ShouldShowConfirmationButtons(boolean *Result) = 0;
    };

    struct __declspec(uuid("5a4d0ac5-89ae-40e5-a7f1-bb702355adf3")) __declspec(novtable) IPickerFlyoutBaseStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_TitleProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetTitle(wux::IDependencyObject *Element, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetTitle(wux::IDependencyObject *Element, HSTRING Value) = 0;
    };

    struct __declspec(uuid("7ec27a53-9502-4beb-b342-00566c8f16b0")) __declspec(novtable) IPickerFlyoutBaseFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstance(IInspectable *BaseInterface, IInspectable **InnerInterface, wuxcp::IPickerFlyoutBase **Value) = 0;
    };

    struct __declspec(uuid("4c9a3e04-4827-49d9-8806-093957b0fd21")) __declspec(novtable) ILoopingSelector : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ShouldLoop(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ShouldLoop(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Items(wfc::IVector<IInspectable *> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Items(wfc::IVector<IInspectable *> *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectedIndex(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SelectedIndex(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectedItem(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SelectedItem(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ItemWidth(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ItemWidth(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ItemHeight(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ItemHeight(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ItemTemplate(wux::IDataTemplate **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ItemTemplate(wux::IDataTemplate *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_SelectionChanged(wuxc::ISelectionChangedEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_SelectionChanged(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("03e8bafa-8c7d-4fc5-b92a-f049fb933cc5")) __declspec(novtable) ILoopingSelectorStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ShouldLoopProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ItemsProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectedIndexProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectedItemProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ItemWidthProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ItemHeightProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ItemTemplateProperty(wux::IDependencyProperty **Value) = 0;
    };

    struct __declspec(uuid("c69714b9-27c6-4433-9d7c-0dbfb2f4344f")) __declspec(novtable) ILoopingSelectorItem : IInspectable
    {
    };

    struct __declspec(uuid("40a9ba70-1011-4778-87f7-6bfd20d6377d")) __declspec(novtable) ILoopingSelectorPanel : IInspectable
    {
    };

    struct __declspec(uuid("fa002c1a-494e-46cf-91d4-e14a8d798674")) __declspec(novtable) IButtonBase : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ClickMode(wuxc::ClickMode *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ClickMode(wuxc::ClickMode Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsPointerOver(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsPressed(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Command(wuxi::ICommand **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Command(wuxi::ICommand *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CommandParameter(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_CommandParameter(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Click(wux::IRoutedEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Click(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("e30eb3a5-b36b-42dc-8527-cd25136c083c")) __declspec(novtable) ISelector : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_SelectedIndex(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SelectedIndex(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectedItem(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SelectedItem(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectedValue(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SelectedValue(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectedValuePath(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SelectedValuePath(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsSynchronizedWithCurrentItem(wf::IReference<bool> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsSynchronizedWithCurrentItem(wf::IReference<bool> *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_SelectionChanged(wuxc::ISelectionChangedEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_SelectionChanged(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("1b5d1336-e61b-4d51-be41-fd8ddc55c58c")) __declspec(novtable) IScrollSnapPointsInfo : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_AreHorizontalSnapPointsRegular(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AreVerticalSnapPointsRegular(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_HorizontalSnapPointsChanged(wf::IEventHandler<IInspectable *> *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_HorizontalSnapPointsChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_VerticalSnapPointsChanged(wf::IEventHandler<IInspectable *> *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_VerticalSnapPointsChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetIrregularSnapPoints(wuxc::Orientation Orientation, wuxcp::SnapPointsAlignment Alignment, wfc::IVectorView<float> **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetRegularSnapPoints(wuxc::Orientation Orientation, wuxcp::SnapPointsAlignment Alignment, FLOAT *Offset, FLOAT *ReturnValue) = 0;
    };
}

namespace ABI::Windows::UI::Xaml::Input
{
    struct __declspec(uuid("d4cd3dfe-4079-42e9-a39a-3095d3f049c6")) __declspec(novtable) IKeyRoutedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Key(ws::VirtualKey *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_KeyStatus(wuc::CorePhysicalKeyStatus *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Handled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Handled(boolean Value) = 0;
    };

    struct __declspec(uuid("7c63d2e5-7a0e-4e12-b96a-7715aa6ff1c8")) __declspec(novtable) IKeyEventHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable *Sender, wuxi::IKeyRoutedEventArgs *E) = 0;
    };
}

namespace ABI::Windows::UI::Xaml::Automation
{
    struct __declspec(uuid("b618fd7b-32d0-4970-9c42-7c039ac7be78")) __declspec(novtable) IAutomationPropertiesStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_AcceleratorKeyProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetAcceleratorKey(wux::IDependencyObject *Element, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetAcceleratorKey(wux::IDependencyObject *Element, HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AccessKeyProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetAccessKey(wux::IDependencyObject *Element, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetAccessKey(wux::IDependencyObject *Element, HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AutomationIdProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetAutomationId(wux::IDependencyObject *Element, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetAutomationId(wux::IDependencyObject *Element, HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HelpTextProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetHelpText(wux::IDependencyObject *Element, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetHelpText(wux::IDependencyObject *Element, HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsRequiredForFormProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetIsRequiredForForm(wux::IDependencyObject *Element, boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetIsRequiredForForm(wux::IDependencyObject *Element, boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ItemStatusProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetItemStatus(wux::IDependencyObject *Element, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetItemStatus(wux::IDependencyObject *Element, HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ItemTypeProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetItemType(wux::IDependencyObject *Element, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetItemType(wux::IDependencyObject *Element, HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LabeledByProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetLabeledBy(wux::IDependencyObject *Element, wux::IUIElement **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetLabeledBy(wux::IDependencyObject *Element, wux::IUIElement *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NameProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetName(wux::IDependencyObject *Element, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetName(wux::IDependencyObject *Element, HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LiveSettingProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetLiveSetting(wux::IDependencyObject *Element, wuxap::AutomationLiveSetting *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetLiveSetting(wux::IDependencyObject *Element, wuxap::AutomationLiveSetting Value) = 0;
    };
}

/* Generic instances used here, with the pinterface IIDs the SDK gives them */
namespace ABI::Windows::Foundation
{
#ifndef ____FIEventHandler_1_IInspectable_INTERFACE_DEFINED__
#define ____FIEventHandler_1_IInspectable_INTERFACE_DEFINED__
    template <>
    struct __declspec(uuid("c50898f6-c536-5f47-8583-8b2c2438a13b")) __declspec(novtable) IEventHandler<IInspectable *> : IEventHandler_impl<IInspectable *>
    {
    };
#endif

    template <>
    struct __declspec(uuid("24a901ad-910f-5c0f-b23c-67007577a558")) __declspec(novtable) IAsyncOperation<IReference<TimeSpan> *>
        : IAsyncOperation_impl<IReference<TimeSpan> *>
    {
    };

    template <>
    struct __declspec(uuid("e137b677-bfef-54b0-b200-95c5c2902a25")) __declspec(novtable) IAsyncOperationCompletedHandler<IReference<TimeSpan> *>
        : IAsyncOperationCompletedHandler_impl<IReference<TimeSpan> *>
    {
    };

    template <>
    struct __declspec(uuid("2025b34f-4214-56ab-abfe-2fbe6595da9d")) __declspec(novtable) IAsyncOperation<IReference<DateTime> *>
        : IAsyncOperation_impl<IReference<DateTime> *>
    {
    };

    template <>
    struct __declspec(uuid("c4225d5e-1b7c-571e-9b88-2ab2eefa8c8f")) __declspec(novtable) IAsyncOperationCompletedHandler<IReference<DateTime> *>
        : IAsyncOperationCompletedHandler_impl<IReference<DateTime> *>
    {
    };

    template <>
    struct __declspec(uuid("d671d332-22aa-5597-8dcc-2459eab49418")) __declspec(novtable) IAsyncOperation<Collections::IVectorView<IInspectable *> *>
        : IAsyncOperation_impl<Collections::IVectorView<IInspectable *> *>
    {
    };

    template <>
    struct __declspec(uuid("261a9d81-f58f-5283-9461-ca3e31c1123c")) __declspec(novtable) IAsyncOperationCompletedHandler<Collections::IVectorView<IInspectable *> *>
        : IAsyncOperationCompletedHandler_impl<Collections::IVectorView<IInspectable *> *>
    {
    };

    template <>
    struct __declspec(uuid("7d77980b-a0df-51b1-879b-c23d2de0abbe")) __declspec(novtable) ITypedEventHandler<wuxc::TimePickerFlyout *, wuxc::TimePickedEventArgs *>
        : ITypedEventHandler_impl<Internal::AggregateType<wuxc::TimePickerFlyout *, wuxc::ITimePickerFlyout *>,
                                  Internal::AggregateType<wuxc::TimePickedEventArgs *, wuxc::ITimePickedEventArgs *>>
    {
    };

    template <>
    struct __declspec(uuid("4d9c196f-cdd3-54d8-98d9-4f29abbade76")) __declspec(novtable) ITypedEventHandler<wuxc::DatePickerFlyout *, wuxc::DatePickedEventArgs *>
        : ITypedEventHandler_impl<Internal::AggregateType<wuxc::DatePickerFlyout *, wuxc::IDatePickerFlyout *>,
                                  Internal::AggregateType<wuxc::DatePickedEventArgs *, wuxc::IDatePickedEventArgs *>>
    {
    };

    template <>
    struct __declspec(uuid("46c68740-3f79-593f-a85f-4248127948c6")) __declspec(novtable) ITypedEventHandler<wuxc::ListPickerFlyout *, wuxc::ItemsPickedEventArgs *>
        : ITypedEventHandler_impl<Internal::AggregateType<wuxc::ListPickerFlyout *, wuxc::IListPickerFlyout *>,
                                  Internal::AggregateType<wuxc::ItemsPickedEventArgs *, wuxc::IItemsPickedEventArgs *>>
    {
    };

    template <>
    struct __declspec(uuid("22cde5b7-4eb7-5ee4-8d28-1f1cbcf68fb0")) __declspec(novtable) ITypedEventHandler<wuxc::PickerFlyout *, wuxc::PickerConfirmedEventArgs *>
        : ITypedEventHandler_impl<Internal::AggregateType<wuxc::PickerFlyout *, wuxc::IPickerFlyout *>,
                                  Internal::AggregateType<wuxc::PickerConfirmedEventArgs *, wuxc::IPickerConfirmedEventArgs *>>
    {
    };
}

namespace ABI::Windows::Foundation::Collections
{
#ifndef ____FIIterator_1_IInspectable_INTERFACE_DEFINED__
#define ____FIIterator_1_IInspectable_INTERFACE_DEFINED__
    template <>
    struct __declspec(uuid("44a94f2d-04f8-5091-b336-be7892dd10be")) __declspec(novtable) IIterator<IInspectable *> : IIterator_impl<IInspectable *>
    {
    };
#endif

#ifndef ____FIIterable_1_IInspectable_INTERFACE_DEFINED__
#define ____FIIterable_1_IInspectable_INTERFACE_DEFINED__
    template <>
    struct __declspec(uuid("092b849b-60b1-52be-a44a-6fe8e933cbe4")) __declspec(novtable) IIterable<IInspectable *> : IIterable_impl<IInspectable *>
    {
    };
#endif

#ifndef ____FIVectorView_1_IInspectable_INTERFACE_DEFINED__
#define ____FIVectorView_1_IInspectable_INTERFACE_DEFINED__
    template <>
    struct __declspec(uuid("a6487363-b074-5c60-ab16-866dce4ee54d")) __declspec(novtable) IVectorView<IInspectable *> : IVectorView_impl<IInspectable *>
    {
    };
#endif

#ifndef ____FIVector_1_IInspectable_INTERFACE_DEFINED__
#define ____FIVector_1_IInspectable_INTERFACE_DEFINED__
    template <>
    struct __declspec(uuid("b32bdca4-5e52-5b27-bc5d-d66a1a268c2a")) __declspec(novtable) IVector<IInspectable *> : IVector_impl<IInspectable *>
    {
    };
#endif

    template <>
    struct __declspec(uuid("b4c1e3ac-8768-5b9d-a661-f63330b8507b")) __declspec(novtable) IVector<wux::UIElement *>
        : IVector_impl<wf::Internal::AggregateType<wux::UIElement *, wux::IUIElement *>>
    {
    };

    template <>
    struct __declspec(uuid("6e137874-dd39-5b4f-a7ec-2ea69e4c2229")) __declspec(novtable) IVector<wuxc::ColumnDefinition *>
        : IVector_impl<wf::Internal::AggregateType<wuxc::ColumnDefinition *, wuxc::IColumnDefinition *>>
    {
    };

    template <class T>
    struct VectorChangedEventHandler;

    /* Requires IVector but does not extend it, so the vector methods need a QueryInterface */
    template <>
    struct __declspec(uuid("5917eb53-50b4-4a0d-b309-65862b3f1dbc")) __declspec(novtable) IObservableVector<IInspectable *> : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_VectorChanged(VectorChangedEventHandler<IInspectable *> *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_VectorChanged(EventRegistrationToken Token) = 0;
    };

#ifndef ____FIMap_2_IInspectable_IInspectable_INTERFACE_DEFINED__
#define ____FIMap_2_IInspectable_IInspectable_INTERFACE_DEFINED__
    template <>
    struct __declspec(uuid("f5f69427-55ed-5512-8429-d4f6626dfcdd")) __declspec(novtable) IMap<IInspectable *, IInspectable *> : IMap_impl<IInspectable *, IInspectable *>
    {
    };
#endif
}

/* Further interfaces used by the presenters and the looping selector */
namespace ABI::Windows::UI::Input
{
    struct IPointerPoint;
    class PointerPoint;
}

namespace ABI::Windows::UI::Xaml::Documents
{
    struct ITextPointer;
    class Inline;
}

namespace ABI::Windows::UI::Xaml
{
    enum ApplicationTheme : INT32;
    enum LineStackingStrategy : INT32;
    enum TextAlignment : INT32;
    enum TextTrimming : INT32;
    enum TextWrapping : INT32;
    struct IApplicationInitializationCallback;
    struct IDebugSettings;
    struct ISuspendingEventHandler;
    struct IUnhandledExceptionEventHandler;
}

namespace ABI::Windows::UI::Xaml::Controls
{
    struct ICanvas;
    struct IContextMenuOpeningEventHandler;
    class ScrollViewerViewChangingEventArgs;
}

namespace ABI::Windows::UI::Xaml::Controls::Primitives
{
    enum ComponentResourceLocation : INT32;
}

namespace ABI::Windows::UI::Xaml
{
    struct __declspec(uuid("06499997-f7b4-45fe-b763-7577d1d3cb4a")) __declspec(novtable) IApplicationStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Current(wux::IApplication **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE Start(wux::IApplicationInitializationCallback *Callback) = 0;
        virtual HRESULT STDMETHODCALLTYPE LoadComponent(IInspectable *Component, wf::IUriRuntimeClass *ResourceLocator) = 0;
        virtual HRESULT STDMETHODCALLTYPE LoadComponentWithResourceLocation(IInspectable *Component, wf::IUriRuntimeClass *ResourceLocator, wuxcp::ComponentResourceLocation ComponentResourceLocation) = 0;
    };

    struct __declspec(uuid("74b861a1-7487-46a9-9a6e-c78b512726c5")) __declspec(novtable) IApplication : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Resources(wux::IResourceDictionary **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Resources(wux::IResourceDictionary *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DebugSettings(wux::IDebugSettings **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RequestedTheme(wux::ApplicationTheme *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_RequestedTheme(wux::ApplicationTheme Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_UnhandledException(wux::IUnhandledExceptionEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_UnhandledException(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Suspending(wux::ISuspendingEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Suspending(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Resuming(wf::IEventHandler<IInspectable *> *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Resuming(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE Exit() = 0;
    };
}

namespace ABI::Windows::UI::Xaml::Controls
{
    struct __declspec(uuid("ae2d9271-3b4a-45fc-8468-f7949548f4d5")) __declspec(novtable) ITextBlock : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_FontSize(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_FontSize(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FontFamily(wuxm::IFontFamily **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_FontFamily(wuxm::IFontFamily *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FontWeight(wu::Text::FontWeight *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_FontWeight(wu::Text::FontWeight Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FontStyle(wu::Text::FontStyle *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_FontStyle(wu::Text::FontStyle Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FontStretch(wu::Text::FontStretch *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_FontStretch(wu::Text::FontStretch Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CharacterSpacing(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_CharacterSpacing(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Foreground(wuxm::IBrush **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Foreground(wuxm::IBrush *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TextWrapping(wux::TextWrapping *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_TextWrapping(wux::TextWrapping Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TextTrimming(wux::TextTrimming *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_TextTrimming(wux::TextTrimming Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TextAlignment(wux::TextAlignment *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_TextAlignment(wux::TextAlignment Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Text(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Text(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Inlines(wfc::IVector<wux::Documents::Inline *> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Padding(wux::Thickness *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Padding(wux::Thickness Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LineHeight(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_LineHeight(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LineStackingStrategy(wux::LineStackingStrategy *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_LineStackingStrategy(wux::LineStackingStrategy Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsTextSelectionEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsTextSelectionEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectedText(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ContentStart(wux::Documents::ITextPointer **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ContentEnd(wux::Documents::ITextPointer **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectionStart(wux::Documents::ITextPointer **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectionEnd(wux::Documents::ITextPointer **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BaselineOffset(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_SelectionChanged(wux::IRoutedEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_SelectionChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ContextMenuOpening(wuxc::IContextMenuOpeningEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ContextMenuOpening(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE SelectAll() = 0;
        virtual HRESULT STDMETHODCALLTYPE Select(wux::Documents::ITextPointer *Start, wux::Documents::ITextPointer *End) = 0;
        virtual HRESULT STDMETHODCALLTYPE Focus(wux::FocusState Value, boolean *Result) = 0;
    };

    struct __declspec(uuid("64e9be10-4dd1-494d-abf7-cbd3c577491d")) __declspec(novtable) IScrollViewer2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_TopLeftHeader(wux::IUIElement **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_TopLeftHeader(wux::IUIElement *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LeftHeader(wux::IUIElement **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_LeftHeader(wux::IUIElement *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TopHeader(wux::IUIElement **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_TopHeader(wux::IUIElement *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ViewChanging(wf::IEventHandler<wuxc::ScrollViewerViewChangingEventArgs *> *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ViewChanging(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE ChangeView(wf::IReference<double> *HorizontalOffset, wf::IReference<double> *VerticalOffset, wf::IReference<float> *ZoomFactor, boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE ChangeViewWithOptionalAnimation(wf::IReference<double> *HorizontalOffset, wf::IReference<double> *VerticalOffset, wf::IReference<float> *ZoomFactor, boolean DisableAnimation, boolean *Result) = 0;
    };

    struct __declspec(uuid("4dd04f7e-7a11-4b2e-9933-577df39252b6")) __declspec(novtable) IScrollViewerViewChangedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsIntermediate(boolean *Value) = 0;
    };

    struct __declspec(uuid("4dd04f7f-7a11-4b2e-9933-577df39252b6")) __declspec(novtable) IScrollViewerViewChangingEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_NextView(wuxc::IScrollViewerView **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FinalView(wuxc::IScrollViewerView **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsInertial(boolean *Value) = 0;
    };

    struct __declspec(uuid("64e9be01-4dc2-493e-abe8-cbd3c577490e")) __declspec(novtable) IScrollViewerView : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_HorizontalOffset(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_VerticalOffset(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ZoomFactor(FLOAT *Value) = 0;
    };

    struct __declspec(uuid("1b328bd1-b400-4a8e-943b-5ad2c45be0df")) __declspec(novtable) ICanvasFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstance(IInspectable *BaseInterface, IInspectable **InnerInterface, wuxc::ICanvas **Value) = 0;
    };

    struct __declspec(uuid("ab017b19-196e-4ed5-a27f-55c58fb1673f")) __declspec(novtable) IContentControlFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstance(IInspectable *BaseInterface, IInspectable **InnerInterface, wuxc::IContentControl **Value) = 0;
    };

    struct __declspec(uuid("11a8b6b5-2830-4517-84cd-5524c8b88b45")) __declspec(novtable) ISelectionChangedEventArgsFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstanceWithRemovedItemsAndAddedItems(wfc::IVector<IInspectable *> *RemovedItems, wfc::IVector<IInspectable *> *AddedItems, IInspectable *BaseInterface, IInspectable **InnerInterface, wuxc::ISelectionChangedEventArgs **Value) = 0;
    };
}

namespace ABI::Windows::UI::Xaml::Input
{
    struct __declspec(uuid("1eccd326-8182-4482-826a-0918e9ed9af7")) __declspec(novtable) IFocusManagerStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetFocusedElement(IInspectable **Result) = 0;
    };

    struct __declspec(uuid("e4385929-c004-4bcf-8970-359486e39f88")) __declspec(novtable) IPointerEventHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable *Sender, wuxi::IPointerRoutedEventArgs *E) = 0;
    };

    struct __declspec(uuid("da628f0a-9752-49e2-bde2-49eccab9194d")) __declspec(novtable) IPointerRoutedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Pointer(wuxi::IPointer **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_KeyModifiers(ws::VirtualKeyModifiers *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Handled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Handled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetCurrentPoint(wux::IUIElement *RelativeTo, wu::Input::IPointerPoint **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetIntermediatePoints(wux::IUIElement *RelativeTo, wfc::IVector<wu::Input::PointerPoint *> **Result) = 0;
    };

    struct __declspec(uuid("68d940cc-9ff0-49ce-b141-3f07ec477b97")) __declspec(novtable) ITappedEventHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable *Sender, wuxi::ITappedRoutedEventArgs *E) = 0;
    };

    struct __declspec(uuid("a099e6be-e624-459a-bb1d-e05c73e2cc66")) __declspec(novtable) ITappedRoutedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_PointerDeviceType(ABI::Windows::Devices::Input::PointerDeviceType *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Handled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Handled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetPosition(wux::IUIElement *RelativeTo, wf::Point *Result) = 0;
    };
}

namespace ABI::Windows::UI::Xaml::Media
{
    struct __declspec(uuid("a06798b7-a2ec-415f-ade2-eade9333f2c7")) __declspec(novtable) IGeneralTransform : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Inverse(wuxm::IGeneralTransform **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE TransformPoint(wf::Point Point, wf::Point *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE TryTransform(wf::Point InPoint, wf::Point *OutPoint, boolean *ReturnValue) = 0;
        virtual HRESULT STDMETHODCALLTYPE TransformBounds(wf::Rect Rect, wf::Rect *Result) = 0;
    };

    struct __declspec(uuid("e75758c4-d25d-4b1d-971f-596f17f12baa")) __declspec(novtable) IVisualTreeHelperStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE FindElementsInHostCoordinatesPoint(wf::Point IntersectingPoint, wux::IUIElement *Subtree, wfc::IIterable<wux::UIElement *> **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE FindElementsInHostCoordinatesRect(wf::Rect IntersectingRect, wux::IUIElement *Subtree, wfc::IIterable<wux::UIElement *> **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE FindAllElementsInHostCoordinatesPoint(wf::Point IntersectingPoint, wux::IUIElement *Subtree, boolean IncludeAllElements, wfc::IIterable<wux::UIElement *> **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE FindAllElementsInHostCoordinatesRect(wf::Rect IntersectingRect, wux::IUIElement *Subtree, boolean IncludeAllElements, wfc::IIterable<wux::UIElement *> **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetChild(wux::IDependencyObject *Reference, INT32 ChildIndex, wux::IDependencyObject **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetChildrenCount(wux::IDependencyObject *Reference, INT32 *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetParent(wux::IDependencyObject *Reference, wux::IDependencyObject **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE DisconnectChildrenRecursive(wux::IUIElement *Element) = 0;
    };

    struct __declspec(uuid("ed67f18d-936e-43ab-929a-e9cd0a511e52")) __declspec(novtable) IScaleTransform : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_CenterX(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_CenterX(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CenterY(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_CenterY(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ScaleX(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ScaleX(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ScaleY(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ScaleY(DOUBLE Value) = 0;
    };

    struct __declspec(uuid("c975905c-3c36-4229-817b-178f64c0e113")) __declspec(novtable) ITranslateTransform : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_X(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_X(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Y(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Y(DOUBLE Value) = 0;
    };
}

namespace ABI::Windows::Foundation
{
    template <>
    struct __declspec(uuid("a19f7ba8-d8cd-5df2-ab44-fefd26644484")) __declspec(novtable) IReference<wux::Thickness> : IReference_impl<wux::Thickness>
    {
    };

    template <>
    struct __declspec(uuid("354c0f34-e691-502a-a444-d5f07aee310e")) __declspec(novtable) IEventHandler<wuxc::ScrollViewerViewChangedEventArgs *>
        : IEventHandler_impl<Internal::AggregateType<wuxc::ScrollViewerViewChangedEventArgs *, wuxc::IScrollViewerViewChangedEventArgs *>>
    {
    };

    template <>
    struct __declspec(uuid("e0c06ef2-dbc9-511c-bab6-25756dd516a3")) __declspec(novtable) IEventHandler<wuxc::ScrollViewerViewChangingEventArgs *>
        : IEventHandler_impl<Internal::AggregateType<wuxc::ScrollViewerViewChangingEventArgs *, wuxc::IScrollViewerViewChangingEventArgs *>>
    {
    };
}

namespace ABI::Windows::UI::Xaml
{
    struct __declspec(uuid("9a03af92-7d8a-4937-884f-ecf34fe02acb")) __declspec(novtable) IDependencyObjectFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstance(IInspectable *BaseInterface, IInspectable **InnerInterface, wux::IDependencyObject **Value) = 0;
    };
}

namespace ABI::Windows::UI::Xaml::Data
{
    struct ICustomProperty;

    struct __declspec(uuid("7c925755-3e48-42b4-8677-76372267033f")) __declspec(novtable) ICustomPropertyProvider : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetCustomProperty(HSTRING Name, wuxd::ICustomProperty **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetIndexedProperty(HSTRING Name, wuxint::TypeName Type, wuxd::ICustomProperty **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetStringRepresentation(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Type(wuxint::TypeName *Value) = 0;
    };
}

/* Private interfaces of Windows.UI.Xaml.dll, from its vtables */
namespace ABI::Windows::UI::Xaml
{
    enum ElementSoundKind : INT32;

    struct __declspec(uuid("a4d2aee7-ff23-4817-b89a-6dac2f2d2033")) __declspec(novtable) IElementSoundPlayerStaticsPrivate : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE RequestInteractionSoundForElement(ElementSoundKind Kind, IDependencyObject *Element) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetEffectiveSoundMode(IDependencyObject *Element, ElementSoundMode *Mode) = 0;
    };
}

namespace ABI::Windows::UI::Xaml::Input
{
    /* Device that produced the last input the framework saw */
    enum LastInputDeviceType : INT32
    {
        LastInputDeviceType_None = 0,
        LastInputDeviceType_Mouse = 1,
        LastInputDeviceType_Touch = 2,
        LastInputDeviceType_Pen = 3,
        LastInputDeviceType_Keyboard = 4,
        LastInputDeviceType_GamepadOrRemote = 5
    };

    struct __declspec(uuid("ec517715-0667-471f-b989-93fc0144e239")) __declspec(novtable) IInputManagerStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetLastInputDeviceType(LastInputDeviceType *Type) = 0;
    };
}

namespace ABI::Windows::UI::Xaml::Controls::Primitives
{
    struct IFlyoutOccludedContentAreaChangedHandler;

    struct __declspec(uuid("a2dc75de-be1a-486c-bec1-8ce58cd5457a")) __declspec(novtable) IFlyoutBasePrivate : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_OccludedContentAreaChangedHandler(IFlyoutOccludedContentAreaChangedHandler **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_OccludedContentAreaChangedHandler(IFlyoutOccludedContentAreaChangedHandler *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_UsePickerFlyoutTheme(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_UsePickerFlyoutTheme(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsLightDismissOverlayEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsLightDismissOverlayEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE PlaceFlyoutForDateTimePicker(wf::Point Point) = 0;
    };

    /* Called with the flyout content area and the part of it left uncovered */
    struct __declspec(uuid("faa25f0d-49ec-461c-9f66-8b5b13f2a5c8")) __declspec(novtable) IFlyoutOccludedContentAreaChangedHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(wf::Rect ContentArea, wf::Rect VisibleArea) = 0;
    };
}

/* Elevation and theme shadow of the picker presenters */
namespace ABI::Windows::UI::Xaml::Media
{
    struct __declspec(uuid("6813a583-f3b4-5fcf-8694-2cd0aefc2fad")) __declspec(novtable) IShadow : IInspectable
    {
    };

    struct __declspec(uuid("3eccad09-7985-5f39-8b62-6c10696dca6f")) __declspec(novtable) IThemeShadow : IInspectable
    {
    };

    struct __declspec(uuid("2e71465d-0f67-590e-831b-7e5e2a32b778")) __declspec(novtable) IThemeShadowFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstance(IInspectable *BaseInterface, IInspectable **InnerInterface, IThemeShadow **Value) = 0;
    };

    struct __declspec(uuid("a5eefece-3818-5eee-b7fc-d81092934571")) __declspec(novtable) IThemeShadowStaticsPrivate : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsDropShadowMode(boolean *Value) = 0;
    };
}

namespace ABI::Windows::UI::Xaml
{
    /* Only the slots up to Translation are called */
    struct __declspec(uuid("b4a04776-4e88-50ca-8f2b-08940d6c5f94")) __declspec(novtable) IUIElement9 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_CanBeScrollAnchor(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_CanBeScrollAnchor(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_OpacityTransition(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_OpacityTransition(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Translation(wf::Numerics::Vector3 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Translation(wf::Numerics::Vector3 Value) = 0;
    };
}

/* List view pieces the list picker drives */
namespace ABI::Windows::UI::Xaml::Controls
{
    class ContainerContentChangingEventArgs;
    class ListViewBase;
    struct IContainerContentChangingEventArgs;
}

namespace ABI::Windows::UI::Xaml::Controls::Primitives
{
    struct __declspec(uuid("541c8d6c-0283-4581-b945-2a64c28a0646")) __declspec(novtable) ISelectorItem : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsSelected(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsSelected(boolean Value) = 0;
    };
}

namespace ABI::Windows::Foundation
{
    template <>
    struct __declspec(uuid("d01fb083-5e61-5c12-a18f-62947158faa8")) __declspec(novtable) ITypedEventHandler<wuxc::ListViewBase *, wuxc::ContainerContentChangingEventArgs *>
        : ITypedEventHandler_impl<Internal::AggregateType<wuxc::ListViewBase *, wuxc::IListViewBase *>,
                                  Internal::AggregateType<wuxc::ContainerContentChangingEventArgs *, wuxc::IContainerContentChangingEventArgs *>>
    {
    };
}

namespace ABI::Windows::UI::Xaml::Controls
{
    using ContainerContentChangingHandler = wf::ITypedEventHandler<ListViewBase *, ContainerContentChangingEventArgs *>;

    struct __declspec(uuid("07deeaa7-018f-4dda-b399-fd4e13a31bea")) __declspec(novtable) IContainerContentChangingEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ItemContainer(wuxcp::ISelectorItem **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_InRecycleQueue(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ItemIndex(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Item(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Phase(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Handled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Handled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE RegisterUpdateCallback(ContainerContentChangingHandler *Callback) = 0;
        virtual HRESULT STDMETHODCALLTYPE RegisterUpdateCallbackWithPhase(UINT32 CallbackPhase, ContainerContentChangingHandler *Callback) = 0;
    };

    struct __declspec(uuid("d1c2a4f7-78a3-4491-86e0-2ddebc007ac5")) __declspec(novtable) IListViewBase2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ShowsScrollingPlaceholders(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ShowsScrollingPlaceholders(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ContainerContentChanging(ContainerContentChangingHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ContainerContentChanging(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetDesiredContainerUpdateDuration(wf::TimeSpan Duration) = 0;
    };

    struct __declspec(uuid("53c9f23a-f25d-446a-99b8-c7aeb839050f")) __declspec(novtable) IItemContainerMapping : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE ItemFromContainer(wux::IDependencyObject *Container, IInspectable **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE ContainerFromItem(IInspectable *Item, wux::IDependencyObject **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE IndexFromContainer(wux::IDependencyObject *Container, INT32 *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE ContainerFromIndex(INT32 Index, wux::IDependencyObject **Result) = 0;
    };

    struct __declspec(uuid("b7bb4305-3dd9-43de-a8c0-c472f085bc11")) __declspec(novtable) IListViewItem : IInspectable
    {
    };

    struct __declspec(uuid("993fd6d2-2aae-4f3b-b44d-5648f4d06114")) __declspec(novtable) IComboBoxItem : IInspectable
    {
    };
}

/* Interfaces used by the looping selector */
namespace ABI::Windows::UI::Xaml
{
    struct __declspec(uuid("34b50756-1696-5b6d-8e9b-c71464ccad5a")) __declspec(novtable) IXamlRoot : IInspectable
    {
    };
}

namespace ABI::Windows::UI::Xaml::Controls
{
    struct __declspec(uuid("79190e19-cd38-4823-aeae-64a77132f519")) __declspec(novtable) ICanvas : IInspectable
    {
    };
}

namespace ABI::Windows::UI::Xaml::Input
{
    struct __declspec(uuid("95d6fa97-f0fc-5c32-b29d-07c04ec966b0")) __declspec(novtable) IFocusManagerStatics7 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetFocusedElement(wux::IXamlRoot *XamlRoot, IInspectable **Result) = 0;
    };
}

namespace ABI::Windows::UI::Xaml::Automation
{
    struct __declspec(uuid("7b75d735-5cb1-42ad-9b57-5faba8c1867f")) __declspec(novtable) IAutomationPropertiesStatics3 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_PositionInSetProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetPositionInSet(wux::IDependencyObject *Element, INT32 *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetPositionInSet(wux::IDependencyObject *Element, INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SizeOfSetProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetSizeOfSet(wux::IDependencyObject *Element, INT32 *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetSizeOfSet(wux::IDependencyObject *Element, INT32 Value) = 0;
    };
}

/* Interfaces used by the application bar proxy */
namespace ABI::Windows::UI::Xaml::Controls
{
    struct __declspec(uuid("98bc4280-4a3d-4cee-bd07-22ce94c5af76")) __declspec(novtable) ICommandBar : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_PrimaryCommands(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SecondaryCommands(IInspectable **Value) = 0;
    };

    struct __declspec(uuid("7b0fc253-86a5-4b43-9872-0b8a6234b74b")) __declspec(novtable) IAppBar : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsOpen(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsOpen(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsSticky(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsSticky(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Opened(wf::IEventHandler<IInspectable *> *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Opened(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Closed(wf::IEventHandler<IInspectable *> *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Closed(EventRegistrationToken Token) = 0;
    };
}

namespace ABI::Windows::Graphics::Display
{
    struct __declspec(uuid("c6a02a6c-d452-44dc-ba07-96f3c6adf9d1")) __declspec(novtable) IDisplayInformationStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetForCurrentView(IInspectable **Current) = 0;
    };

    struct __declspec(uuid("4dcd0021-fad1-4b8e-8edf-775887b8bf19")) __declspec(novtable) IDisplayInformation2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_RawPixelsPerViewPixel(DOUBLE *Value) = 0;
    };
}

/* UI Automation: peers, providers and the identifiers of the properties and patterns they raise */
namespace ABI::Windows::UI::Xaml::Automation
{
    enum ExpandCollapseState : INT32
    {
        ExpandCollapseState_Collapsed = 0,
        ExpandCollapseState_Expanded = 1,
        ExpandCollapseState_PartiallyExpanded = 2,
        ExpandCollapseState_LeafNode = 3
    };

    enum ScrollAmount : INT32
    {
        ScrollAmount_LargeDecrement = 0,
        ScrollAmount_SmallDecrement = 1,
        ScrollAmount_NoAmount = 2,
        ScrollAmount_LargeIncrement = 3,
        ScrollAmount_SmallIncrement = 4
    };

    struct __declspec(uuid("b627195b-3227-4e16-9534-ddece30ddb46")) __declspec(novtable) IAutomationProperty : IInspectable
    {
    };

    struct __declspec(uuid("4549399f-8340-4d67-b9bf-8c2ac6a0773a")) __declspec(novtable) IAutomationElementIdentifiersStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_AcceleratorKeyProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AccessKeyProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AutomationIdProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BoundingRectangleProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ClassNameProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ClickablePointProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ControlTypeProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HasKeyboardFocusProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HelpTextProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsContentElementProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsControlElementProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsEnabledProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsKeyboardFocusableProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsOffscreenProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsPasswordProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsRequiredForFormProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ItemStatusProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ItemTypeProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LabeledByProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LocalizedControlTypeProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NameProperty(IAutomationProperty **Value) = 0;
    };

    struct __declspec(uuid("a918d163-487e-4e3e-9f86-7b44acbe27ce")) __declspec(novtable) ISelectionItemPatternIdentifiersStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsSelectedProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectionContainerProperty(IAutomationProperty **Value) = 0;
    };

    struct __declspec(uuid("d7816fd4-6ee0-4f38-8e14-56ef21adacfd")) __declspec(novtable) IExpandCollapsePatternIdentifiersStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ExpandCollapseStateProperty(IAutomationProperty **Value) = 0;
    };

    struct __declspec(uuid("4bf8e0a1-fb7f-4fa4-83b3-cfaeb103a685")) __declspec(novtable) IScrollPatternIdentifiersStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_HorizontallyScrollableProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HorizontalScrollPercentProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HorizontalViewSizeProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NoScroll(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_VerticallyScrollableProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_VerticalScrollPercentProperty(IAutomationProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_VerticalViewSizeProperty(IAutomationProperty **Value) = 0;
    };
}

namespace ABI::Windows::UI::Xaml::Automation::Peers
{
    enum AccessibilityView : INT32
    {
        AccessibilityView_Raw = 0,
        AccessibilityView_Control = 1,
        AccessibilityView_Content = 2
    };

    enum AutomationControlType : INT32
    {
        AutomationControlType_ListItem = 7,
        AutomationControlType_List = 8,
        AutomationControlType_Pane = 33
    };

    enum AutomationEvents : INT32
    {
        AutomationEvents_AutomationFocusChanged = 4,
        AutomationEvents_SelectionItemPatternOnElementSelected = 8,
        AutomationEvents_PropertyChanged = 13,
        AutomationEvents_StructureChanged = 14
    };

    enum PatternInterface : INT32
    {
        PatternInterface_Selection = 1,
        PatternInterface_Scroll = 4,
        PatternInterface_ScrollItem = 5,
        PatternInterface_ExpandCollapse = 6,
        PatternInterface_SelectionItem = 11,
        PatternInterface_ItemContainer = 18,
        PatternInterface_VirtualizedItem = 19
    };

    enum AutomationLandmarkType : INT32;
    enum AutomationNavigationDirection : INT32;
    enum AutomationOrientation : INT32;
    enum AutomationStructureChangeType : INT32;
    enum AutomationTextEditChangeType : INT32;

    class AutomationPeer;
    class AutomationPeerAnnotation;
    struct IAutomationPeerAnnotation;
}

namespace ABI::Windows::UI::Xaml::Automation::Provider
{
    struct __declspec(uuid("ec752224-9b77-4720-bb21-4ac89fdb1afd")) __declspec(novtable) IIRawElementProviderSimple : IInspectable
    {
    };
}

namespace ABI::Windows::Foundation::Collections
{
    template <>
    struct __declspec(uuid("1f93cd7a-8075-5ba9-bc3e-b04a94e14bc0")) __declspec(novtable) IIterator<wuxap::AutomationPeer *>
        : IIterator_impl<wf::Internal::AggregateType<wuxap::AutomationPeer *, wuxap::IAutomationPeer *>>
    {
    };

    template <>
    struct __declspec(uuid("7f67a4e2-96e0-522b-8710-14c42d834f1e")) __declspec(novtable) IIterable<wuxap::AutomationPeer *>
        : IIterable_impl<wf::Internal::AggregateType<wuxap::AutomationPeer *, wuxap::IAutomationPeer *>>
    {
    };

    template <>
    struct __declspec(uuid("b56a6076-19e2-50c1-930f-825bfc39635c")) __declspec(novtable) IVectorView<wuxap::AutomationPeer *>
        : IVectorView_impl<wf::Internal::AggregateType<wuxap::AutomationPeer *, wuxap::IAutomationPeer *>>
    {
    };

    template <>
    struct __declspec(uuid("a8d8a409-9130-5e14-8426-0782aaf01608")) __declspec(novtable) IVector<wuxap::AutomationPeer *>
        : IVector_impl<wf::Internal::AggregateType<wuxap::AutomationPeer *, wuxap::IAutomationPeer *>>
    {
    };
}

namespace ABI::Windows::UI::Xaml::Automation::Peers
{
    using PeerList = wfc::IVector<AutomationPeer *>;
    using PeerView = wfc::IVectorView<AutomationPeer *>;
    using AnnotationList = wfc::IVector<AutomationPeerAnnotation *>;
    using RawProvider = Provider::IIRawElementProviderSimple;

    struct __declspec(uuid("35aac87a-62ee-4d3e-a24c-2bc8432d68b7")) __declspec(novtable) IAutomationPeer : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_EventsSource(IAutomationPeer **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_EventsSource(IAutomationPeer *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetPattern(PatternInterface Pattern, IInspectable **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE RaiseAutomationEvent(AutomationEvents EventId) = 0;
        virtual HRESULT STDMETHODCALLTYPE RaisePropertyChangedEvent(wuxa::IAutomationProperty *Property, IInspectable *OldValue, IInspectable *NewValue) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetAcceleratorKey(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetAccessKey(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetAutomationControlType(AutomationControlType *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetAutomationId(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetBoundingRectangle(wf::Rect *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetChildren(PeerList **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetClassName(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetClickablePoint(wf::Point *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetHelpText(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetItemStatus(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetItemType(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetLabeledBy(IAutomationPeer **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetLocalizedControlType(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetName(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetOrientation(AutomationOrientation *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE HasKeyboardFocus(boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsContentElement(boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsControlElement(boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsEnabled(boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsKeyboardFocusable(boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsOffscreen(boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsPassword(boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsRequiredForForm(boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetFocus() = 0;
        virtual HRESULT STDMETHODCALLTYPE GetParent(IAutomationPeer **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE InvalidatePeer() = 0;
        virtual HRESULT STDMETHODCALLTYPE GetPeerFromPoint(wf::Point Point, IAutomationPeer **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetLiveSetting(AutomationLiveSetting *Result) = 0;
    };

    struct __declspec(uuid("d3cfb977-0084-41d7-a221-28158d3bc32c")) __declspec(novtable) IAutomationPeer3 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Navigate(AutomationNavigationDirection Direction, IInspectable **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetElementFromPoint(wf::Point Point, IInspectable **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetFocusedElement(IInspectable **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE ShowContextMenu() = 0;
        virtual HRESULT STDMETHODCALLTYPE GetControlledPeers(PeerView **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetAnnotations(AnnotationList **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetParent(IAutomationPeer *Peer) = 0;
        virtual HRESULT STDMETHODCALLTYPE RaiseTextEditTextChangedEvent(AutomationTextEditChangeType Type, wfc::IVectorView<HSTRING> *ChangedData) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetPositionInSet(INT32 *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetSizeOfSet(INT32 *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetLevel(INT32 *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE RaiseStructureChangedEvent(AutomationStructureChangeType Type, IAutomationPeer *Child) = 0;
    };

    struct __declspec(uuid("761ce752-73c1-4f44-be75-43c49ec0d4d5")) __declspec(novtable) IAutomationPeer4 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetLandmarkType(AutomationLandmarkType *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetLocalizedLandmarkType(HSTRING *Result) = 0;
    };

    struct __declspec(uuid("bea93e67-dbee-4f7b-af0d-a79aae5333bf")) __declspec(novtable) IAutomationPeerOverrides : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetPatternCore(PatternInterface Pattern, IInspectable **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetAcceleratorKeyCore(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetAccessKeyCore(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetAutomationControlTypeCore(AutomationControlType *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetAutomationIdCore(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetBoundingRectangleCore(wf::Rect *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetChildrenCore(PeerList **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetClassNameCore(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetClickablePointCore(wf::Point *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetHelpTextCore(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetItemStatusCore(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetItemTypeCore(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetLabeledByCore(IAutomationPeer **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetLocalizedControlTypeCore(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetNameCore(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetOrientationCore(AutomationOrientation *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE HasKeyboardFocusCore(boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsContentElementCore(boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsControlElementCore(boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsEnabledCore(boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsKeyboardFocusableCore(boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsOffscreenCore(boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsPasswordCore(boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsRequiredForFormCore(boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetFocusCore() = 0;
        virtual HRESULT STDMETHODCALLTYPE GetPeerFromPointCore(wf::Point Point, IAutomationPeer **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetLiveSettingCore(AutomationLiveSetting *Result) = 0;
    };

    struct __declspec(uuid("2603682a-9da6-4023-b496-496e5ef228d2")) __declspec(novtable) IAutomationPeerOverrides2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE ShowContextMenuCore() = 0;
        virtual HRESULT STDMETHODCALLTYPE GetControlledPeersCore(PeerView **Result) = 0;
    };

    struct __declspec(uuid("b6f0c4ad-4d39-49e6-bb91-d924eefd8538")) __declspec(novtable) IAutomationPeerOverrides3 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE NavigateCore(AutomationNavigationDirection Direction, IInspectable **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetElementFromPointCore(wf::Point Point, IInspectable **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetFocusedElementCore(IInspectable **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetAnnotationsCore(AnnotationList **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetPositionInSetCore(INT32 *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetSizeOfSetCore(INT32 *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetLevelCore(INT32 *Result) = 0;
    };

    struct __declspec(uuid("b186cda2-5d46-4bcd-a811-269ad15b3aee")) __declspec(novtable) IAutomationPeerOverrides4 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetLandmarkTypeCore(AutomationLandmarkType *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetLocalizedLandmarkTypeCore(HSTRING *Result) = 0;
    };

    struct __declspec(uuid("f4b40e52-642f-4629-a54a-ea5d2349c448")) __declspec(novtable) IAutomationPeerProtected : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE PeerFromProvider(RawProvider *Provider, IAutomationPeer **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE ProviderFromPeer(IAutomationPeer *Peer, RawProvider **Result) = 0;
    };

    struct __declspec(uuid("20c27545-a88b-43c8-bc24-cea9dafd04a3")) __declspec(novtable) IAutomationPeerFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstance(IInspectable *BaseInterface, IInspectable **InnerInterface, IAutomationPeer **Result) = 0;
    };

    struct __declspec(uuid("562f7fb0-a331-4a9c-9dec-bfb7586fffff")) __declspec(novtable) IAutomationPeerStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE ListenerExists(AutomationEvents EventId, boolean *Result) = 0;
    };

    /* Private to Windows.UI.Xaml.dll, from its AutomationPeer vtable */
    struct __declspec(uuid("ac681580-4e86-4838-99fe-80229e7e9353")) __declspec(novtable) IAutomationPeerPrivate : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE SetAutomationFocus() = 0;
    };

    struct __declspec(uuid("b90ad781-bfeb-4451-bd47-9f3a63ebd24a")) __declspec(novtable) IFrameworkElementAutomationPeer : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Owner(wux::IUIElement **Value) = 0;
    };

    struct __declspec(uuid("0db9b8bc-b812-48e3-af1f-dbc57600c325")) __declspec(novtable) IFrameworkElementAutomationPeerFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstanceWithOwner(wux::IFrameworkElement *Owner, IInspectable *BaseInterface, IInspectable **InnerInterface, IFrameworkElementAutomationPeer **Result) = 0;
    };

    struct __declspec(uuid("b9c0b997-2820-44a1-a5a8-9b801edc269e")) __declspec(novtable) IFrameworkElementAutomationPeerStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE FromElement(wux::IUIElement *Element, IAutomationPeer **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreatePeerForElement(wux::IUIElement *Element, IAutomationPeer **Result) = 0;
    };

    struct __declspec(uuid("50b406ca-bae9-4816-8a3a-0cb4f96478a2")) __declspec(novtable) ILoopingSelectorAutomationPeer : IInspectable
    {
    };

    struct __declspec(uuid("d3fa68bf-04cf-4f4c-8d3e-4780a19d4788")) __declspec(novtable) ILoopingSelectorItemAutomationPeer : IInspectable
    {
    };

    struct __declspec(uuid("ef567e32-7cd2-4d32-9590-1f588d5ef38d")) __declspec(novtable) ILoopingSelectorItemDataAutomationPeer : IInspectable
    {
    };

    struct __declspec(uuid("752aed38-c2bf-4880-82b2-a6c05e90c135")) __declspec(novtable) IDatePickerFlyoutPresenterAutomationPeer : IInspectable
    {
    };

    struct __declspec(uuid("da93ee27-82f1-4701-8706-be297bf06043")) __declspec(novtable) ITimePickerFlyoutPresenterAutomationPeer : IInspectable
    {
    };

    struct __declspec(uuid("56dfdc58-2395-4060-8047-8ea463698a24")) __declspec(novtable) IListPickerFlyoutPresenterAutomationPeer : IInspectable
    {
    };

    struct __declspec(uuid("28414bf7-8382-4eae-93c1-d6f035aa8155")) __declspec(novtable) IPickerFlyoutPresenterAutomationPeer : IInspectable
    {
    };
}

namespace ABI::Windows::UI::Xaml::Automation::Provider
{
    struct __declspec(uuid("49ac8399-d626-4543-94b9-a6d9a9593af6")) __declspec(novtable) IExpandCollapseProvider : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ExpandCollapseState(wuxa::ExpandCollapseState *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE Collapse() = 0;
        virtual HRESULT STDMETHODCALLTYPE Expand() = 0;
    };

    struct __declspec(uuid("ef5cd845-e1d4-40f4-bad5-c7fad44a703e")) __declspec(novtable) IItemContainerProvider : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE FindItemByProperty(IIRawElementProviderSimple *StartAfter, wuxa::IAutomationProperty *Property, IInspectable *Value, IIRawElementProviderSimple **Result) = 0;
    };

    struct __declspec(uuid("374bf581-7716-4bbc-82eb-d997006ea999")) __declspec(novtable) IScrollProvider : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_HorizontallyScrollable(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HorizontalScrollPercent(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HorizontalViewSize(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_VerticallyScrollable(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_VerticalScrollPercent(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_VerticalViewSize(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE Scroll(wuxa::ScrollAmount Horizontal, wuxa::ScrollAmount Vertical) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetScrollPercent(DOUBLE Horizontal, DOUBLE Vertical) = 0;
    };

    struct __declspec(uuid("1f018fca-b944-4395-8de1-88f674af51d3")) __declspec(novtable) ISelectionProvider : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_CanSelectMultiple(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsSelectionRequired(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetSelection(UINT32 *Count, IIRawElementProviderSimple ***Result) = 0;
    };

    struct __declspec(uuid("9a3ec090-5d2c-4e42-9ee6-9d58db100b55")) __declspec(novtable) IScrollItemProvider : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE ScrollIntoView() = 0;
    };

    struct __declspec(uuid("6a4977c1-830d-42d2-bf62-042ebddecc19")) __declspec(novtable) ISelectionItemProvider : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsSelected(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectionContainer(IIRawElementProviderSimple **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE AddToSelection() = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveFromSelection() = 0;
        virtual HRESULT STDMETHODCALLTYPE Select() = 0;
    };

    struct __declspec(uuid("17d4a04b-d658-48e0-a574-5a516c58dfa7")) __declspec(novtable) IVirtualizedItemProvider : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Realize() = 0;
    };
}

namespace wuxapr = ABI::Windows::UI::Xaml::Automation::Provider;

namespace ABI::Windows::UI::Xaml::Automation
{
    struct __declspec(uuid("3976547f-7089-4801-8f1d-aab78090d1a0")) __declspec(novtable) IAutomationPropertiesStatics2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_AccessibilityViewProperty(wux::IDependencyProperty **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetAccessibilityView(wux::IDependencyObject *Element, wuxap::AccessibilityView *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetAccessibilityView(wux::IDependencyObject *Element, wuxap::AccessibilityView Value) = 0;
    };
}

/* Private to Windows.UI.Xaml.dll, from its ScrollViewer vtable */
namespace ABI::Windows::UI::Xaml::Controls
{
    struct __declspec(uuid("19094806-e26d-445f-9bf2-273b8e96e33e")) __declspec(novtable) IScrollViewerPrivate : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsInDirectManipulation(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ArePointerWheelEventsIgnored(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ArePointerWheelEventsIgnored(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsRequestBringIntoViewIgnored(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsRequestBringIntoViewIgnored(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsInActiveDirectManipulation(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE DisableOverpan() = 0;
        virtual HRESULT STDMETHODCALLTYPE EnableOverpan() = 0;
        virtual HRESULT STDMETHODCALLTYPE SetIsNearVerticalAlignmentForced(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE EnableLockScreenMode() = 0;
    };
}
