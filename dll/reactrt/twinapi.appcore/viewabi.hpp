/*
 * PROJECT:     ReactOS Application Model Core
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.ViewManagement interfaces twinapi.appcore.dll implements
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "appcore.hpp"

/*
 * Hand-written from the Windows SDK: same IIDs, method order and parameters. Runtime class parameters
 * are passed as their default interface, and types this module never looks into as IInspectable.
 */
namespace vm
{
    enum ApplicationViewOrientation : INT32
    {
        OrientationLandscape = 0,
        OrientationPortrait = 1
    };

    enum ApplicationViewBoundsMode : INT32
    {
        BoundsUseVisible = 0,
        BoundsUseCoreWindow = 1
    };

    enum FullScreenSystemOverlayMode : INT32
    {
        OverlayStandard = 0,
        OverlayMinimal = 1
    };

    enum ApplicationViewMode : INT32
    {
        ViewModeDefault = 0,
        ViewModeCompactOverlay = 1,
        ViewModeSpanning = 2
    };

    enum ApplicationViewWindowingMode : INT32
    {
        WindowingAuto = 0,
        WindowingPreferredLaunchViewSize = 1,
        WindowingFullScreen = 2,
        WindowingCompactOverlay = 3,
        WindowingMaximized = 4
    };

    enum ViewSizePreference : INT32
    {
        SizeDefault = 0,
        SizeUseLess = 1,
        SizeUseHalf = 2,
        SizeUseMore = 3,
        SizeUseMinimum = 4,
        SizeUseNone = 5,
        SizeCustom = 6
    };

    enum UserInteractionMode : INT32
    {
        InteractionMouse = 0,
        InteractionTouch = 1
    };

    /* Windows.UI.Color */
    struct Color
    {
        BYTE A;
        BYTE R;
        BYTE G;
        BYTE B;
    };

    /* Windows.UI.WindowId */
    struct WindowId
    {
        UINT64 Value;
    };

    struct IApplicationView;
    struct IApplicationViewConsolidatedEventArgs;
    struct IUIViewSettings;

    /* Windows.Foundation.IReference<Windows.UI.Color> */
    struct __declspec(uuid("ab8e5d11-b0c1-5a21-95ae-f16bf3a37624")) __declspec(novtable) IColorReference : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Value(Color *Value) = 0;
    };

    /* Windows.Foundation.Collections over Windows.Foundation.Rect */
    struct __declspec(uuid("3487aa9d-505f-550e-874e-5b6194c618eb")) __declspec(novtable) IRectIterator : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Current(wf::Rect *Current) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HasCurrent(boolean *HasCurrent) = 0;
        virtual HRESULT STDMETHODCALLTYPE MoveNext(boolean *HasCurrent) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 Capacity, wf::Rect *Items, UINT32 *Actual) = 0;
    };

    struct __declspec(uuid("f7a49934-2bcd-50b0-a10a-750045d95578")) __declspec(novtable) IRectIterable : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE First(IRectIterator **First) = 0;
    };

    struct __declspec(uuid("0b651ad6-9755-5be5-8918-6bd61eed3795")) __declspec(novtable) IRectVectorView : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 Index, wf::Rect *Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32 *Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE IndexOf(wf::Rect Value, UINT32 *Index, boolean *Found) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 StartIndex, UINT32 Capacity, wf::Rect *Items, UINT32 *Actual) = 0;
    };

    /* TypedEventHandler<ApplicationView, Object> */
    struct __declspec(uuid("00c1f983-c836-565c-8bbf-7053055bdb4c")) __declspec(novtable) IViewObjectHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IApplicationView *Sender, IInspectable *Args) = 0;
    };

    /* TypedEventHandler<ApplicationView, ApplicationViewConsolidatedEventArgs> */
    struct __declspec(uuid("463c606a-8c82-5a29-a2bd-040781f25348")) __declspec(novtable) IViewConsolidatedHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IApplicationView *Sender, IApplicationViewConsolidatedEventArgs *Args) = 0;
    };

    /* TypedEventHandler<UIViewSettings, Object> */
    struct __declspec(uuid("bf3e2a14-6fce-5bb3-838e-de9a00e11aad")) __declspec(novtable) IViewSettingsObjectHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IUIViewSettings *Sender, IInspectable *Args) = 0;
    };

    struct __declspec(uuid("00924ac0-932b-4a6b-9c4b-dc38c82478ce")) __declspec(novtable) IApplicationViewTitleBar : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE put_ForegroundColor(IColorReference *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ForegroundColor(IColorReference **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_BackgroundColor(IColorReference *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BackgroundColor(IColorReference **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ButtonForegroundColor(IColorReference *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ButtonForegroundColor(IColorReference **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ButtonBackgroundColor(IColorReference *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ButtonBackgroundColor(IColorReference **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ButtonHoverForegroundColor(IColorReference *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ButtonHoverForegroundColor(IColorReference **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ButtonHoverBackgroundColor(IColorReference *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ButtonHoverBackgroundColor(IColorReference **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ButtonPressedForegroundColor(IColorReference *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ButtonPressedForegroundColor(IColorReference **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ButtonPressedBackgroundColor(IColorReference *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ButtonPressedBackgroundColor(IColorReference **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_InactiveForegroundColor(IColorReference *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_InactiveForegroundColor(IColorReference **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_InactiveBackgroundColor(IColorReference *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_InactiveBackgroundColor(IColorReference **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ButtonInactiveForegroundColor(IColorReference *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ButtonInactiveForegroundColor(IColorReference **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ButtonInactiveBackgroundColor(IColorReference *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ButtonInactiveBackgroundColor(IColorReference **Value) = 0;
    };

    struct __declspec(uuid("878fcd3a-0b99-42c9-84d0-d3f1d403554b")) __declspec(novtable) IViewModePreferences : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ViewSizePreference(ViewSizePreference *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ViewSizePreference(ViewSizePreference Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CustomSize(wf::Size *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_CustomSize(wf::Size Value) = 0;
    };

    struct __declspec(uuid("69b60a65-5de5-40d8-8306-3833df7a2274")) __declspec(novtable) IViewModePreferencesStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateDefault(ApplicationViewMode Mode, IViewModePreferences **Result) = 0;
    };

    struct __declspec(uuid("d222d519-4361-451e-96c4-60f4f9742db0")) __declspec(novtable) IApplicationView : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Orientation(ApplicationViewOrientation *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AdjacentToLeftDisplayEdge(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AdjacentToRightDisplayEdge(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsFullScreen(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsOnLockScreen(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsScreenCaptureEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsScreenCaptureEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Title(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Title(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Id(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Consolidated(IViewConsolidatedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Consolidated(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("e876b196-a545-40dc-b594-450cba68cc00")) __declspec(novtable) IApplicationView2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_SuppressSystemOverlays(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SuppressSystemOverlays(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_VisibleBounds(wf::Rect *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_VisibleBoundsChanged(IViewObjectHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_VisibleBoundsChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetDesiredBoundsMode(ApplicationViewBoundsMode Mode, boolean *Success) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DesiredBoundsMode(ApplicationViewBoundsMode *Value) = 0;
    };

    struct __declspec(uuid("903c9ce5-793a-4fdf-a2b2-af1ac21e3108")) __declspec(novtable) IApplicationView3 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_TitleBar(IApplicationViewTitleBar **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FullScreenSystemOverlayMode(FullScreenSystemOverlayMode *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_FullScreenSystemOverlayMode(FullScreenSystemOverlayMode Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsFullScreenMode(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE TryEnterFullScreenMode(boolean *Success) = 0;
        virtual HRESULT STDMETHODCALLTYPE ExitFullScreenMode() = 0;
        virtual HRESULT STDMETHODCALLTYPE ShowStandardSystemOverlays() = 0;
        virtual HRESULT STDMETHODCALLTYPE TryResizeView(wf::Size Value, boolean *Success) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetPreferredMinSize(wf::Size MinSize) = 0;
    };

    struct __declspec(uuid("15e5cbec-9e0f-46b5-bc3f-9bf653e74b5e")) __declspec(novtable) IApplicationView4 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ViewMode(ApplicationViewMode *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsViewModeSupported(ApplicationViewMode Mode, boolean *Supported) = 0;
        virtual HRESULT STDMETHODCALLTYPE TryEnterViewModeAsync(ApplicationViewMode Mode, wf::IAsyncOperation<bool> **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE TryEnterViewModeWithPreferencesAsync(ApplicationViewMode Mode, IViewModePreferences *Preferences,
                                                                               wf::IAsyncOperation<bool> **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE TryConsolidateAsync(wf::IAsyncOperation<bool> **Operation) = 0;
    };

    struct __declspec(uuid("a0369647-5faf-5aa6-9c38-befbb12a071e")) __declspec(novtable) IApplicationView7 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_PersistedStateId(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_PersistedStateId(HSTRING Value) = 0;
    };

    struct __declspec(uuid("9c6516f9-021a-5f01-93e5-9bdad2647574")) __declspec(novtable) IApplicationView9 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_WindowingEnvironment(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetDisplayRegions(IInspectable **Result) = 0;
    };

    /* Not in the public SDK; IID and slots from Windows.UI.Xaml.dll and twinapi.appcore.dll */
    struct __declspec(uuid("2b6565e7-f6b0-4d87-bb83-27b548a79486")) __declspec(novtable) IApplicationView10 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_WindowId(WindowId *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetSpanningRects(IRectVectorView **Result) = 0;
    };

    struct __declspec(uuid("bd55d512-9dc1-44fc-8501-666625df60dc")) __declspec(novtable) IApplicationViewWithContext : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_UIContext(IInspectable **Value) = 0;
    };

    struct __declspec(uuid("514449ec-7ea2-4de7-a6a6-7dfbaaebb6fb")) __declspec(novtable) IApplicationViewConsolidatedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsUserInitiated(boolean *Value) = 0;
    };

    struct __declspec(uuid("1c199ecc-6dc1-40f4-afee-07d9ea296430")) __declspec(novtable) IApplicationViewConsolidatedEventArgs2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsAppInitiated(boolean *Value) = 0;
    };

    struct __declspec(uuid("010a6306-c433-44e5-a9f2-bd84d4030a95")) __declspec(novtable) IApplicationViewStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Value(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE TryUnsnap(boolean *Success) = 0;
    };

    struct __declspec(uuid("af338ae5-cf64-423c-85e5-f3e72448fb23")) __declspec(novtable) IApplicationViewStatics2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetForCurrentView(IApplicationView **Current) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TerminateAppOnFinalViewClose(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_TerminateAppOnFinalViewClose(boolean Value) = 0;
    };

    struct __declspec(uuid("a28d7594-8c41-4e13-9719-5164796fe4c7")) __declspec(novtable) IApplicationViewStatics3 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_PreferredLaunchWindowingMode(ApplicationViewWindowingMode *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_PreferredLaunchWindowingMode(ApplicationViewWindowingMode Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_PreferredLaunchViewSize(wf::Size *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_PreferredLaunchViewSize(wf::Size Value) = 0;
    };

    struct __declspec(uuid("08fd8d33-2611-5336-a315-d98e6366c9db")) __declspec(novtable) IApplicationViewStatics4 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE ClearAllPersistedState() = 0;
        virtual HRESULT STDMETHODCALLTYPE ClearPersistedState(HSTRING Key) = 0;
    };

    struct __declspec(uuid("c446fb5d-4793-4896-a8e2-be57a8bb0f50")) __declspec(novtable) IApplicationViewInteropStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetApplicationViewIdForWindow(wuc::ICoreWindow *Window, INT32 *Id) = 0;
    };

    struct __declspec(uuid("bc792ebd-64fe-4b65-a0c0-901ce2b68636")) __declspec(novtable) IApplicationViewFullscreenStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE TryUnsnapToFullscreen(boolean *Success) = 0;
    };

    struct __declspec(uuid("c63657f6-8850-470d-88f8-455e16ea2c26")) __declspec(novtable) IUIViewSettings : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_UserInteractionMode(UserInteractionMode *Value) = 0;
    };

    struct __declspec(uuid("426de261-82ec-5f61-bad4-19b2d0d3cf35")) __declspec(novtable) IUIViewSettingsPreferredInteractionMode : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetPreferredInteractionMode(UINT32 Count, UserInteractionMode *Supported, UserInteractionMode *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_PreferredInteractionModeChanged(IViewSettingsObjectHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_PreferredInteractionModeChanged(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("595c97a5-f8f6-41cf-b0fb-aacdb81fd5f6")) __declspec(novtable) IUIViewSettingsStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetForCurrentView(IUIViewSettings **Current) = 0;
    };

    /* um/UIViewSettingsInterop.h */
    struct __declspec(uuid("3694dbf9-8f68-44be-8ff5-195c98ede8a6")) __declspec(novtable) IUIViewSettingsInterop : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetForWindow(HWND Window, REFIID Iid, void **Object) = 0;
    };
}

/* Window services, ordinals 6 to 10 */
extern "C"
HRESULT
WINAPI
CoreRegisterWindowService(
    _In_ HWND Window,
    _In_ REFGUID Service,
    _In_ IUnknown *Object);

extern "C"
HRESULT
WINAPI
CoreQueryWindowService(
    _In_ HWND Window,
    _In_ REFGUID Service,
    _In_ REFIID Iid,
    _Outptr_ void **Object);

extern "C"
HRESULT
WINAPI
CoreIsWindowServiceSupported(
    _In_ HWND Window,
    _In_ REFGUID Service);

extern "C"
HRESULT
WINAPI
CoreUnregisterWindowService(
    _In_ HWND Window,
    _In_ REFGUID Service);

extern "C"
HRESULT
WINAPI
CoreUnregisterAllWindowServices(
    _In_ HWND Window);

/* The window of the calling thread's CoreWindow, or HRESULT_FROM_WIN32(ERROR_NOT_FOUND) without one */
HRESULT
AcCurrentCoreWindow(
    _Out_ rt::ComPtr<wuc::ICoreWindow> &Window,
    _Out_ HWND *Handle) noexcept;

/* Whether a window sits in another application's host bridge, where views are not available */
bool
AcIsHostedWindow(
    _In_ HWND Window) noexcept;
