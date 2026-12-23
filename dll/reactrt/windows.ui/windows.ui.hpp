/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of Windows.UI.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <winuser.h>
#include <objbase.h>
#include <roapi.h>
#include <winstring.h>
#include <restrictederrorinfo.h>
/* roerrorapi.h has no C linkage block of its own */
extern "C" {
#include <roerrorapi.h>
}

#include <windows.foundation.h>
#include <windows.foundation.collections.h>
#include <windows.system.h>
#include <windows.devices.input.h>
#include <windows.ui.h>
#include <windows.ui.input.h>
#include <windows.ui.core.h>
#include <corewindow.h>

#include <algorithm>
#include <deque>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>
#include <rt/event.hpp>

namespace wf = ABI::Windows::Foundation;
namespace wfc = ABI::Windows::Foundation::Collections;
namespace wuc = ABI::Windows::UI::Core;
namespace wui = ABI::Windows::UI::Input;
namespace wdi = ABI::Windows::Devices::Input;
namespace ws = ABI::Windows::System;

/* Pointer messages, which older headers lack */
#ifndef WM_POINTERUPDATE
#define WM_POINTERUPDATE 0x0245
#define WM_POINTERDOWN 0x0246
#define WM_POINTERUP 0x0247
#define WM_POINTERENTER 0x0249
#define WM_POINTERLEAVE 0x024A
#define WM_POINTERCAPTURECHANGED 0x024C
#define WM_TOUCHHITTESTING 0x024D
#define WM_POINTERWHEEL 0x024E
#define WM_POINTERHWHEEL 0x024F
#endif

/* Window types of the private creation export, in the numbering twinapi uses */
enum CW_WINDOW_TYPE
{
    CwImmersiveBody = 0,
    CwImmersiveDock = 1,
    CwImmersiveHosted = 2,
    CwImmersiveTest = 3,
    CwImmersiveBodyActive = 4,
    CwImmersiveDockActive = 5,
    CwNotImmersive = 6
};

/* Windows.UI.WindowId as the ABI passes it */
typedef struct _CW_WINDOW_ID
{
    UINT64 Value;
} CW_WINDOW_ID;

/* Windows.Phone.UI.Core.ICoreWindowKeyboardInput, which CoreWindow lists among its interfaces */
struct __declspec(uuid("196b175e-1a33-4b17-9935-338ef6443477")) __declspec(novtable) ICoreWindowKeyboardInput : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_IsKeyboardInputEnabled(boolean *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_IsKeyboardInputEnabled(boolean Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_KeyboardInputBuffer(IInspectable **Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_KeyboardInputBuffer(IInspectable *Value) = 0;
};

/* The window's WindowId; Windows lists this interface among CoreWindow's without publishing it */
struct __declspec(uuid("45b196c9-386e-52a3-a742-737baf3d48c3")) __declspec(novtable) ICoreWindowIdentity : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_WindowId(CW_WINDOW_ID *Value) = 0;
};

/* Interfaces Windows lists in GetIids of its dispatcher and async objects, answered by QueryInterface only there */
extern const IID IID_CwDispatcherMessageHook;
extern const IID IID_CwCoreAsyncInfo;

class CoreDispatcher;
class CoreWindow;

/* Activation factories, one per class */
HRESULT CwCreateCoreWindowFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateCoreDispatcherFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateCoreCursorFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreatePointerPointFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreatePointerDeviceFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateUISettingsFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateHapticWaveformsFactory(IActivationFactory **Factory) noexcept;

/* The dispatcher of the calling thread, made on first use */
HRESULT
CwGetThreadDispatcher(
    _Outptr_ wuc::ICoreDispatcher **Dispatcher) noexcept;

CoreDispatcher *
CwDispatcherObject(
    _In_ wuc::ICoreDispatcher *Dispatcher) noexcept;

/* Lets go of the dispatcher of a thread that is ending */
void
CwThreadDetach(VOID) noexcept;

/* Turns key messages into AcceleratorKeyActivated; TRUE when a handler marked one handled */
BOOL
CwDispatchAccelerator(
    _In_ CoreDispatcher *Dispatcher,
    _In_ const MSG *Message);

/* The DispatcherQueue a thread's dispatcher took or made when it was created */
HRESULT
CwDispatcherQueue(
    _In_ CoreDispatcher *Dispatcher,
    _Outptr_result_maybenull_ ws::IDispatcherQueue **Queue) noexcept;

/* A CoreWindow thread's dispatcher refuses StopProcessEvents, as Windows' does */
void
CwSetWindowPolicy(
    _In_ CoreDispatcher *Dispatcher) noexcept;

/* Ends ProcessEvents for good once the window shuts down */
void
CwTerminateDispatcher(
    _In_ CoreDispatcher *Dispatcher) noexcept;

/* The CoreWindow of the calling thread, if any */
HRESULT
CwGetWindowForThread(
    _Outptr_result_maybenull_ wuc::ICoreWindow **Window) noexcept;

HRESULT
CwCreateCursor(
    _In_ wuc::CoreCursorType Type,
    _In_ UINT32 Id,
    _Outptr_ wuc::ICoreCursor **Cursor) noexcept;

/* The Win32 cursor a CoreCursor stands for */
HCURSOR
CwCursorHandle(
    _In_opt_ wuc::ICoreCursor *Cursor) noexcept;

/* Scale from physical pixels to device independent pixels for a window */
FLOAT
CwScaleForWindow(
    _In_opt_ HWND Window) noexcept;

/* Microseconds on the performance counter clock that pointer timestamps use */
UINT64
CwMicroseconds(
    _In_ LONGLONG Counter) noexcept;

/* One pointer frame as a CoreWindow saw it, everything PointerPoint and its properties report */
/* user32's pointer structures, which older headers lack */
typedef struct _CW_POINTER_INFO
{
    DWORD Type;
    UINT32 PointerId;
    UINT32 FrameId;
    DWORD Flags;
    HANDLE Device;
    HWND Target;
    POINT PixelLocation;
    POINT HimetricLocation;
    POINT PixelLocationRaw;
    POINT HimetricLocationRaw;
    DWORD Time;
    UINT32 HistoryCount;
    INT32 InputData;
    DWORD KeyStates;
    UINT64 PerformanceCount;
    DWORD ButtonChangeType;
} CW_POINTER_INFO;

#define CW_PT_TOUCH 2
#define CW_PT_PEN 3
#define CW_PT_MOUSE 4
#define CW_PT_TOUCHPAD 5

struct CW_POINTER_SAMPLE
{
    UINT32 PointerId;
    UINT32 FrameId;
    wdi::PointerDeviceType DeviceType;
    HANDLE Device;
    wf::Point Position;
    wf::Point RawPosition;
    POINT Himetric;
    FLOAT Scale;
    UINT64 Timestamp;
    BOOL InContact;
    BOOL InRange;
    BOOL Primary;
    BOOL Canceled;
    BOOL Left;
    BOOL Right;
    BOOL Middle;
    BOOL X1;
    BOOL X2;
    BOOL Barrel;
    BOOL Inverted;
    BOOL Eraser;
    BOOL HorizontalWheel;
    INT32 WheelDelta;
    FLOAT Pressure;
    FLOAT Orientation;
    FLOAT XTilt;
    FLOAT YTilt;
    FLOAT Twist;
    BOOL TouchConfidence;
    wf::Rect ContactRect;
    wf::Rect ContactRectRaw;
    wui::PointerUpdateKind UpdateKind;
};

HRESULT
CwCreatePointerPoint(
    _In_ const CW_POINTER_SAMPLE &Sample,
    _Outptr_ wui::IPointerPoint **Point) noexcept;

/* The sample a PointerPoint of this module was made from */
HRESULT
CwPointerPointSample(
    _In_ wui::IPointerPoint *Point,
    _Out_ CW_POINTER_SAMPLE *Sample) noexcept;

/* An IPointerPointTransform could not map a point */
#define CW_E_TRANSFORM_FAILED ((HRESULT)0x80400007L)

/* The transform a PointerPoint of this module was made with, or null */
HRESULT
CwPointerPointTransform(
    _In_ wui::IPointerPoint *Point,
    _Outptr_result_maybenull_ wui::IPointerPointTransform **Transform) noexcept;

/* Maps a point through a transform; Result is left alone when that fails */
HRESULT
CwTransformPoint(
    _In_ wui::IPointerPointTransform *Transform,
    _In_ wf::Point Point,
    _Inout_ wf::Point *Result) noexcept;

/* The last frame of a pointer, for PointerPoint.GetCurrentPoint */
void
CwRememberPointer(
    _In_ const CW_POINTER_SAMPLE &Sample) noexcept;

HRESULT
CwCreatePointerVector(
    _In_ std::span<wui::IPointerPoint *const> Points,
    _Outptr_ wfc::IVector<wui::PointerPoint *> **Vector) noexcept;

HRESULT
CwCreatePointerDevice(
    _In_ wdi::PointerDeviceType Type,
    _In_opt_ HANDLE Device,
    _Outptr_ wdi::IPointerDevice **Result) noexcept;

/* Event arguments the window raises */
HRESULT CwCreateCoreWindowEventArgs(wuc::ICoreWindowEventArgs **Args) noexcept;
HRESULT CwCreateWindowActivatedEventArgs(wuc::CoreWindowActivationState State, wuc::IWindowActivatedEventArgs **Args) noexcept;
HRESULT CwCreateWindowSizeChangedEventArgs(wf::Size Size, wuc::IWindowSizeChangedEventArgs **Args) noexcept;
HRESULT CwCreateVisibilityChangedEventArgs(BOOL Visible, wuc::IVisibilityChangedEventArgs **Args) noexcept;
HRESULT CwCreateInputEnabledEventArgs(BOOL Enabled, wuc::IInputEnabledEventArgs **Args) noexcept;
HRESULT CwCreateAutomationProviderRequestedEventArgs(wuc::IAutomationProviderRequestedEventArgs **Args) noexcept;
HRESULT CwCreateKeyEventArgs(UINT32 VirtualKey, LPARAM KeyData, BOOL System, wuc::IKeyEventArgs **Args) noexcept;
HRESULT CwCreateCharacterReceivedEventArgs(UINT32 KeyCode, LPARAM KeyData, wuc::ICharacterReceivedEventArgs **Args) noexcept;
HRESULT CwCreateAcceleratorKeyEventArgs(const MSG &Message, wuc::IAcceleratorKeyEventArgs **Args) noexcept;
HRESULT CwCreatePointerEventArgs(wui::IPointerPoint *Point, ws::VirtualKeyModifiers Modifiers, wuc::IPointerEventArgs **Args) noexcept;
HRESULT CwCreateTouchHitTestingEventArgs(wf::Point Point, wf::Rect BoundingBox, wuc::ITouchHitTestingEventArgs **Args) noexcept;
HRESULT CwCreateIdleDispatchedHandlerArgs(wuc::IIdleDispatchedHandlerArgs **Args) noexcept;

/* Makes idle arguments stop answering once their handler returned */
void
CwExpireIdleArgs(
    _In_ wuc::IIdleDispatchedHandlerArgs *Args) noexcept;

/* Reads Handled from any args that implement ICoreWindowEventArgs */
BOOL
CwArgsHandled(
    _In_ IUnknown *Args) noexcept;

/* The current state of the modifier keys */
ws::VirtualKeyModifiers
CwKeyModifiers(VOID) noexcept;

#include "uiabi.hpp"

/* More activation factories */
HRESULT CwCreateAccessibilitySettingsFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateApplicationViewScalingFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateKeyboardCapabilitiesFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateMouseCapabilitiesFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateTouchCapabilitiesFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateMouseDeviceFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreatePointerVisualizationSettingsFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateGestureRecognizerFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreatePhysicalGestureRecognizerFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateCoreWindowResizeManagerFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateCoordinateConversionFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateUICoreStaticsFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateComponentDisplayInformationFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateKeyboardDeliveryInterceptorFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateInputHapticsManagerFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateSimpleHapticsControllerFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateSimpleHapticsControllerFeedbackFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateDesktopWindowContentBridgeFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateRadialControllerFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateRadialControllerIndependentInputSourceFactory(IActivationFactory **Factory) noexcept;
HRESULT CwCreateInteractiveObjectDeviceManagerFactory(IActivationFactory **Factory) noexcept;

/* A GestureRecognizer of this module; HIMETRIC is what PhysicalGestureRecognizer measures in */
HRESULT
CwCreateGestureRecognizer(
    _In_ BOOL Himetric,
    _Outptr_ cwabi::IGestureRecognizer **Recognizer) noexcept;

/* Groups of settings a listener can watch */
enum CW_SETTINGS_GROUP : ULONG
{
    CwSettingsUser = 0x1,
    CwSettingsTheme = 0x2
};

/* Told on the watcher thread that settings of the given groups may have changed */
class __declspec(novtable) CwSettingsListener
{
public:
    virtual void OnSettingsChanged(ULONG Groups) noexcept = 0;
};

HRESULT
CwWatchSettings(
    _In_ IWeakReference *Owner,
    _In_ CwSettingsListener *Listener,
    _In_ ULONG Group,
    _Out_ ULONG_PTR *Cookie) noexcept;

void
CwUnwatchSettings(
    _In_ ULONG_PTR Cookie) noexcept;

/* The window a CoreWindow wraps */
HWND
CwWindowHandle(
    _In_ wuc::ICoreWindow *Window) noexcept;

/* Objects a CoreWindow keeps one of, made on first use */
enum CW_WINDOW_ATTACHMENT
{
    CwAttachPointerVisualization,
    CwAttachMouseDevice,
    CwAttachResizeManager,
    CwAttachKeyboardInterceptor,
    CwAttachCount
};

typedef HRESULT (*PFN_CW_MAKE_ATTACHMENT)(HWND Window, IInspectable **Result);

HRESULT
CwWindowAttachment(
    _In_ wuc::ICoreWindow *Window,
    _In_ CW_WINDOW_ATTACHMENT Slot,
    _In_ PFN_CW_MAKE_ATTACHMENT Make,
    _Outptr_ IInspectable **Result) noexcept;

/* Raised by a CoreWindow when the system theme or high contrast changes */
typedef wf::ITypedEventHandler<wuc::CoreWindow *, wuc::CoreWindowEventArgs *> CW_THEME_HANDLER;

HRESULT
CwAddThemeChanged(
    _In_ wuc::ICoreWindow *Window,
    _In_ CW_THEME_HANDLER *Handler,
    _Out_ EventRegistrationToken *Token) noexcept;

void
CwRemoveThemeChanged(
    _In_ wuc::ICoreWindow *Window,
    _In_ EventRegistrationToken Token) noexcept;

/* Takes relative mouse input of a window, fed from raw input */
class __declspec(novtable) CwRawMouseSink
{
public:
    virtual void OnRawMouse(HANDLE Device, const RAWMOUSE &Input) noexcept = 0;
};

/* Points a window's raw mouse input at Sink, or stops it when Sink is NULL */
HRESULT
CwSetRawMouseSink(
    _In_ HWND Window,
    _In_opt_ CwRawMouseSink *Sink) noexcept;

/* Takes a window's key messages before the CoreWindow raises them; true means they were consumed */
class __declspec(novtable) CwKeyInterceptSink
{
public:
    virtual bool OnInterceptedKey(UINT Message, WPARAM VirtualKey, LPARAM KeyData) noexcept = 0;
    /* A key the text input producer delivers, taken before the window raises it */
    virtual HRESULT OnRawKey(const wuc::CorePhysicalKeyStatus &Status, ws::VirtualKey Key) noexcept = 0;
};

/* Points a window's key messages at Sink, or gives them back to the CoreWindow when Sink is NULL */
HRESULT
CwSetKeyInterceptSink(
    _In_ HWND Window,
    _In_opt_ CwKeyInterceptSink *Sink) noexcept;

/* An input source of the given kind, as the creation exports make it */
HRESULT
CwCreateCoreInput(
    _In_ ULONG Kind,
    _In_ ULONG PointerKinds,
    _In_opt_ IUnknown *Owner,
    _In_ ULONG Options,
    _In_ REFIID Iid,
    _Outptr_ void **Source,
    _In_opt_ HWND Window) noexcept;

HRESULT
CwConfigureDesktopVisual(
    _In_opt_ IInspectable *Visual,
    _In_opt_ const LUID *Adapter) noexcept;

HRESULT
CwCreateCoreWindowSite(
    _In_ IInspectable *Host,
    _In_ REFIID Iid,
    _Outptr_ void **Site) noexcept;
