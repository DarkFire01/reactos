/*
 * PROJECT:     ReactOS Immersive Shell
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Interfaces and helpers shared by the immersive shell modules
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winreg.h>
#include <winerror.h>
#include <objbase.h>
#include <ocidl.h>
#include <servprov.h>
#include <shobjidl.h>
#include <roapi.h>
#include <winstring.h>
#include <inspectable.h>
#include <eventtoken.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <new>
#include <mutex>
#include <shared_mutex>
#include <vector>

#include <rt/comptr.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>

/*
 * The shell's own interfaces. Names, IIDs, method order and parameters follow Windows 11 26100, which
 * explorer, Taskbar and the experience hosts call through.
 */

struct __declspec(uuid("ac46f07f-3544-48d9-b2d3-f57b388ae361")) __declspec(novtable) IImmersiveShellCreationBehavior : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE OnImmersiveShellThreadStart() = 0;
    virtual HRESULT STDMETHODCALLTYPE OnImmersiveShellThreadStop() = 0;
    virtual HRESULT STDMETHODCALLTYPE OnImmersiveShellCreated(IUnknown *Shell) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMaximumComponentCount(UINT *Count) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateComponent(UINT Index, REFIID Iid, void **Component) = 0;
    virtual HRESULT STDMETHODCALLTYPE ShouldCreateComponent(UINT Index, BOOL *Create, GUID *ClassId) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPerMonitorComponentCount(BOOL Connected, UINT *Count) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreatePerMonitorComponent(BOOL Connected, UINT Index, REFIID Iid, void **Component) = 0;
    virtual HRESULT STDMETHODCALLTYPE ShouldCreatePerMonitorComponent(BOOL Connected, UINT Index, BOOL *Create) = 0;
};

struct __declspec(uuid("d6948331-eaf5-4365-86ac-d8d1d03b4600")) __declspec(novtable) IImmersiveShellController : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Start() = 0;
    virtual HRESULT STDMETHODCALLTYPE Stop() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetCreationBehavior(IImmersiveShellCreationBehavior *Behavior) = 0;
};

struct __declspec(uuid("1c56b3e4-e6ea-4ced-8a74-73b72c6bd435")) __declspec(novtable) IImmersiveShellBuilder : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE CreateImmersiveShellController(IImmersiveShellController **Controller) = 0;
};

struct __declspec(uuid("2eb59b15-1487-40ce-916e-ef65330dd224")) __declspec(novtable) IImmersiveShellBuilder2 : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE SetShellScenario(INT Scenario) = 0;
};

struct __declspec(uuid("e67ad469-a445-4371-82a5-7a5cefa85fc4")) __declspec(novtable) IImmersiveShellComponent : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE PublishServices(IServiceProvider *Shell, IProfferService *Proffer) = 0;
    virtual HRESULT STDMETHODCALLTYPE SubscribeToServices(IServiceProvider *Shell) = 0;
    virtual HRESULT STDMETHODCALLTYPE PerformDelayedInitialization() = 0;
    virtual HRESULT STDMETHODCALLTYPE UnsubscribeFromServices(IServiceProvider *Shell) = 0;
    virtual HRESULT STDMETHODCALLTYPE ShutdownServices(IProfferService *Proffer) = 0;
};

struct __declspec(uuid("329e4902-ae76-4a2c-a557-e9c4aa2ab9d8")) __declspec(novtable) IImmersiveComponentCreator : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE CreateComponent(REFCLSID ClassId, REFIID Iid, void **Component) = 0;
};

struct __declspec(uuid("4a073526-6103-4e21-b7bc-f519d1524e5d")) __declspec(novtable) IGetServiceIds : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetServiceIds(ULONG *Count, GUID **Services) = 0;
};

struct __declspec(uuid("cf9ade30-f74a-4d0e-b7c9-5c616887e757")) __declspec(novtable) IImmersiveShellDispatcherQueue : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetDispatcherQueue(IUnknown **Queue) = 0;
};

struct __declspec(uuid("880b26f8-9197-43d0-8045-8702d0d72000")) __declspec(novtable) IImmersiveMonitor : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetIdentity(DWORD *Identity) = 0;
    virtual HRESULT STDMETHODCALLTYPE ConnectObject(IUnknown *Object) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetHandle(HMONITOR *Monitor) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsConnected(BOOL *Connected) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsPrimary(BOOL *Primary) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetReservedValue(DWORD *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDisplayRect(RECT *Rect) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetOrientation(DWORD *Orientation) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetWorkArea(RECT *Rect) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsEqual(IImmersiveMonitor *Other, BOOL *Equal) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetReservedValue2(DWORD *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetEffectiveDpi(UINT *DpiX, UINT *DpiY) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFilterFlags(DWORD *Flags) = 0;
};

struct __declspec(uuid("4d4c1e64-e410-4faa-bafa-59ca069bfec2")) __declspec(novtable) IImmersiveMonitorManager : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetCount(UINT *Count) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetConnectedCount(UINT *Count) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAt(UINT Index, IImmersiveMonitor **Monitor) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFromHandle(HMONITOR Handle, IImmersiveMonitor **Monitor) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFromIdentity(DWORD Identity, IImmersiveMonitor **Monitor) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetImmersiveProxyMonitor(IImmersiveMonitor **Monitor) = 0;
    virtual HRESULT STDMETHODCALLTYPE QueryService(HMONITOR Handle, REFGUID Service, REFIID Iid, void **Object) = 0;
    virtual HRESULT STDMETHODCALLTYPE QueryServiceByIdentity(DWORD Identity, REFGUID Service, REFIID Iid, void **Object) = 0;
    virtual HRESULT STDMETHODCALLTYPE QueryServiceFromWindow(HWND Window, REFGUID Service, REFIID Iid, void **Object) = 0;
    virtual HRESULT STDMETHODCALLTYPE QueryServiceFromPoint(const POINT *Point, REFGUID Service, REFIID Iid, void **Object) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetNextImmersiveMonitor(INT Direction, IImmersiveMonitor *From, IImmersiveMonitor **Next) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMonitorArray(IObjectArray **Monitors) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetFilter(IUnknown *Filter) = 0;
};

struct __declspec(uuid("4b25b8ee-6129-45e4-b527-f376f89c9c8c")) __declspec(novtable) IImmersiveShellHookNotification : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE OnShellHookMessage(WPARAM Code, LPARAM Param) = 0;
};

struct __declspec(uuid("914d9b3a-5e53-4e14-bbba-46062acb35a4")) __declspec(novtable) IImmersiveShellHookService : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Register(const UINT_PTR *Codes, UINT Count, IImmersiveShellHookNotification *Sink, DWORD *Cookie) = 0;
    virtual HRESULT STDMETHODCALLTYPE Unregister(DWORD Cookie) = 0;
    virtual HRESULT STDMETHODCALLTYPE PostShellHookMessage(WPARAM Code, LPARAM Param) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetTargetWindowForSerialization(HWND Window) = 0;
    virtual HRESULT STDMETHODCALLTYPE PostShellHookMessageWithSerialization(WPARAM Code, LPARAM Param) = 0;
    virtual HRESULT STDMETHODCALLTYPE UpdateWindowApplicationId(HWND Window, PCWSTR ApplicationId) = 0;
    virtual HRESULT STDMETHODCALLTYPE HandleWindowReplacement(HWND Old, HWND New) = 0;
    virtual BOOL STDMETHODCALLTYPE IsExecutionOnSerializedThread() = 0;
    virtual HRESULT STDMETHODCALLTYPE InvokeShellHookMessage(WPARAM Code, LPARAM Param) = 0;
};

struct __declspec(uuid("f4b0e171-08a9-413c-b179-71d7602d8ef0")) __declspec(novtable) IImmersiveWindowMessageNotification : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE OnMessage(UINT Message, WPARAM WParam, LPARAM LParam) = 0;
};

/* IMMERSIVE_WINDOW_MESSAGE_SERVICE_HOTKEY_REGISTRATION */
struct ImmersiveHotkeyRegistration
{
    /* Policies under which the hotkey is withheld, see the hotkey filter */
    DWORD BlockFlags;
    INT Id;
    UINT Modifiers;
    UINT VirtualKey;
};

struct __declspec(uuid("fc62ce95-8396-401a-b74f-88df0d75e112")) __declspec(novtable) IImmersiveWindowMessageService : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Register(UINT Message, IImmersiveWindowMessageNotification *Sink, DWORD *Cookie) = 0;
    virtual HRESULT STDMETHODCALLTYPE Unregister(DWORD Cookie) = 0;
    virtual HRESULT STDMETHODCALLTYPE SendMessageW(UINT Message, WPARAM WParam, LPARAM LParam) = 0;
    virtual HRESULT STDMETHODCALLTYPE PostMessageW(UINT Message, WPARAM WParam, LPARAM LParam) = 0;
    virtual HRESULT STDMETHODCALLTYPE RequestHotkeys(UINT Count, const ImmersiveHotkeyRegistration *Hotkeys, IImmersiveWindowMessageNotification *Sink, DWORD *Cookie) = 0;
    virtual HRESULT STDMETHODCALLTYPE UnrequestHotkeys(DWORD Cookie) = 0;
    virtual HRESULT STDMETHODCALLTYPE RequestWTSSessionNotification(IImmersiveWindowMessageNotification *Sink, DWORD *Cookie) = 0;
    virtual HRESULT STDMETHODCALLTYPE UnrequestWTSSessionNotification(DWORD Cookie) = 0;
    virtual HRESULT STDMETHODCALLTYPE RequestPowerSettingNotification(const GUID *Setting, IImmersiveWindowMessageNotification *Sink, DWORD *Cookie) = 0;
    virtual HRESULT STDMETHODCALLTYPE UnrequestPowerSettingNotification(DWORD Cookie) = 0;
    virtual HRESULT STDMETHODCALLTYPE RequestPointerDeviceNotification(IImmersiveWindowMessageNotification *Sink, INT Type, DWORD *Cookie) = 0;
    virtual HRESULT STDMETHODCALLTYPE UnrequestPointerDeviceNotification(DWORD Cookie) = 0;
    virtual HRESULT STDMETHODCALLTYPE RegisterDwmIconicThumbnailWindow() = 0;
    virtual HRESULT STDMETHODCALLTYPE RegisterDevicePosture() = 0;
    virtual HRESULT STDMETHODCALLTYPE UnregisterDevicePosture() = 0;
};

struct __declspec(uuid("d8d60399-a0f1-f987-5551-321fd1b49864")) __declspec(novtable) IImmersiveLauncher : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE ShowStartView(INT ShowMethod, INT ShowFlags) = 0;
    virtual HRESULT STDMETHODCALLTYPE Dismiss(INT DismissMethod) = 0;
    virtual HRESULT STDMETHODCALLTYPE DismissToLastDesktopApplication(INT DismissMethod) = 0;
    virtual HRESULT STDMETHODCALLTYPE DismissSynchronouslyWithoutTransition() = 0;
    virtual HRESULT STDMETHODCALLTYPE IsVisible(BOOL *Visible) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnStartButtonPressed(INT ShowMethod, INT DismissMethod) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetForeground() = 0;
    virtual HRESULT STDMETHODCALLTYPE ConnectToMonitor(IImmersiveMonitor *Monitor) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMonitor(IImmersiveMonitor **Monitor) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnFirstSignAnimationFinished() = 0;
    virtual HRESULT STDMETHODCALLTYPE Prelaunch() = 0;
};

/* Windows.Internal.Shell.Experience.IShellExperienceManagerFactory */
struct __declspec(uuid("2e8fcb18-a0ee-41ad-8ef8-77fb3a370ca5")) __declspec(novtable) IShellExperienceManagerFactory : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE GetExperienceManager(HSTRING ExperienceId, IInspectable **Manager) = 0;
};

struct __declspec(uuid("18368aef-0ed2-4f7a-94a5-20e6988c5224")) __declspec(novtable) IIndividualExperienceManagerFactory : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetExperienceManager(IServiceProvider *Shell, IInspectable **Manager) = 0;
};

/* ITypedEventHandler<StartExperienceManager, IInspectable> at the ABI */
struct __declspec(novtable) IStartExperienceEventHandler : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable *Sender, IInspectable *Args) = 0;
};

/* ITypedEventHandler<StartExperienceManager, Int32> at the ABI */
struct __declspec(novtable) IStartExperienceResultHandler : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable *Sender, INT Result) = 0;
};

/* Windows.Foundation.Rect */
struct StartExperienceBox
{
    FLOAT X;
    FLOAT Y;
    FLOAT Width;
    FLOAT Height;
};

/* Windows.Internal.Shell.Experience.IStartExperienceManager */
struct __declspec(uuid("94bd88e6-2b15-469b-8b49-352bb7d48d4e")) __declspec(novtable) IStartExperienceManager : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE Prelaunch(boolean Enable) = 0;
    virtual HRESULT STDMETHODCALLTYPE Show(boolean Animate, boolean TakeFocus, UINT Reason) = 0;
    virtual HRESULT STDMETHODCALLTYPE Hide(UINT Reason) = 0;
    virtual HRESULT STDMETHODCALLTYPE DimStart() = 0;
    virtual HRESULT STDMETHODCALLTYPE UnDimStart() = 0;
    virtual HRESULT STDMETHODCALLTYPE TakeKeyboardFocus(INT Direction) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetStartSize(SIZE *Size) = 0;
    virtual HRESULT STDMETHODCALLTYPE WorkAreaMayHaveChanged() = 0;
    virtual HRESULT STDMETHODCALLTYPE PlayTransitionToCortana() = 0;
    virtual HRESULT STDMETHODCALLTYPE PlayTransitionToFindInStart() = 0;
    virtual HRESULT STDMETHODCALLTYPE PlayTransitionFromFindInStart() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetIsFullScreen(boolean *FullScreen) = 0;
    virtual HRESULT STDMETHODCALLTYPE BringToForeground() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetAnimationData(UINT64 First, UINT64 Second, UINT64 Third) = 0;
    virtual HRESULT STDMETHODCALLTYPE ReactivateForDrag(UINT64 First, UINT64 Second, UINT64 Third) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetStartBox(StartExperienceBox *Box) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsWindowFullyVisible(boolean *Visible) = 0;
    virtual HRESULT STDMETHODCALLTYPE Uncloak() = 0;
    virtual HRESULT STDMETHODCALLTYPE add_Shown(IStartExperienceEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_Shown(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_Hidden(IStartExperienceEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_Hidden(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_Destroyed(IStartExperienceEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_Destroyed(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_NotifyFocus(IStartExperienceEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_NotifyFocus(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_DismissRequested(IStartExperienceEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_DismissRequested(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ExitTransitionToCortanaCompleted(IStartExperienceEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ExitTransitionToCortanaCompleted(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_SetForegroundFailed(IStartExperienceEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_SetForegroundFailed(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_LaunchResult(IStartExperienceResultHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_LaunchResult(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetWindowHandle(UINT64 *Window) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDockedStartController(IInspectable *Controller) = 0;
};

struct __declspec(uuid("940c223d-5bdc-49db-968c-e4f3ef9b9270")) __declspec(novtable) IImmersiveMonitorNotification : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE MonitorAdded(IImmersiveMonitor *Monitor) = 0;
    virtual HRESULT STDMETHODCALLTYPE DisplaySettingsChange(IImmersiveMonitor *Monitor, DWORD Flags) = 0;
};

struct __declspec(uuid("7c7a3e75-4362-4d12-860d-68ee72909f83")) __declspec(novtable) IImmersiveMonitorNotificationService : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Register(IImmersiveMonitorNotification *Sink, DWORD *Cookie) = 0;
    virtual HRESULT STDMETHODCALLTYPE Unregister(DWORD Cookie) = 0;
};

/* IMMERSIVE_MONITOR_DISPLAY_CHANGE_FLAGS */
inline constexpr DWORD MonitorChangeRect = 0x01;
inline constexpr DWORD MonitorChangePrimary = 0x02;
inline constexpr DWORD MonitorChangeOrientation = 0x04;
inline constexpr DWORD MonitorChangeHandle = 0x08;
inline constexpr DWORD MonitorChangeWorkArea = 0x10;
inline constexpr DWORD MonitorChangeConnection = 0x20;
inline constexpr DWORD MonitorChangeProxyHost = 0x40;

/* IImmersiveMonitorNotificationSync, which connected objects may answer */
inline constexpr GUID IID_MonitorNotificationSync = { 0x0189de9d, 0xb5f4, 0x403e, { 0x9b, 0xed, 0x7e, 0x85, 0xef, 0xbc, 0x75, 0x33 } };

/* Class ids */
inline constexpr GUID CLSID_ImmersiveShellObject = { 0xc2f03a33, 0x21f5, 0x47fa, { 0xb4, 0xbb, 0x15, 0x63, 0x62, 0xa2, 0xf2, 0x39 } };
inline constexpr GUID CLSID_ImmersiveShellControllerObject = { 0x23650f94, 0x13b8, 0x4f39, { 0xb2, 0xc3, 0x81, 0x7e, 0x65, 0x64, 0xa7, 0x56 } };
inline constexpr GUID CLSID_ImmersiveShellBuilderObject = { 0xc71c41f1, 0xddad, 0x42dc, { 0xa8, 0xfc, 0xf5, 0xbf, 0xc6, 0x1d, 0xf9, 0x57 } };
inline constexpr GUID CLSID_ShellComponentCreator = { 0xd2d94e72, 0xdcdd, 0x420a, { 0xb7, 0x79, 0x19, 0x7e, 0xf7, 0x96, 0xcc, 0x85 } };
inline constexpr GUID CLSID_PCShellComponentCreator = { 0x1e35b0d0, 0x49f2, 0x4acb, { 0xa9, 0xa5, 0x4d, 0x2d, 0xa8, 0x33, 0x1b, 0x02 } };
inline constexpr GUID CLSID_AppCoreComponentCreator = { 0x65a04334, 0x9dd4, 0x4fa2, { 0x94, 0xdb, 0xa6, 0x29, 0x22, 0xb8, 0xba, 0x24 } };
inline constexpr GUID CLSID_WindowMessageService = { 0x0363215c, 0x3b87, 0x4c3d, { 0x83, 0x00, 0xff, 0x3f, 0xd3, 0xe0, 0x2b, 0x91 } };
inline constexpr GUID CLSID_ShellHookService = { 0xf94cdf40, 0x02d6, 0x4e79, { 0x89, 0xf7, 0xb5, 0x35, 0x7f, 0x3b, 0x1a, 0x39 } };
inline constexpr GUID CLSID_MonitorManager = { 0x205447d9, 0x4af1, 0x4f97, { 0xa7, 0x73, 0xe1, 0x0f, 0xf2, 0xe4, 0x4e, 0xad } };
inline constexpr GUID CLSID_Launcher = { 0x44a50f5f, 0x78e2, 0x4d17, { 0x93, 0x0c, 0x68, 0xbb, 0x9f, 0x69, 0xec, 0x9e } };
inline constexpr GUID CLSID_ExperienceManagerFactory = { 0x2e8fcb18, 0xa0ee, 0x41ad, { 0x8e, 0xf8, 0x77, 0xfb, 0x3a, 0x37, 0x0c, 0xa5 } };
inline constexpr GUID CLSID_StartExperienceFactory = { 0xd565943c, 0xf4e8, 0x4053, { 0x83, 0x19, 0x06, 0x4e, 0x8a, 0x7a, 0x4f, 0x26 } };
inline constexpr GUID CLSID_StartExperienceOverride = { 0x858943e4, 0x7d33, 0x4dcb, { 0x80, 0xa7, 0xc5, 0x60, 0xe1, 0x8e, 0x32, 0x47 } };
inline constexpr GUID CLSID_MonitorNotificationProxy = { 0xa894ca92, 0x2e31, 0x4af2, { 0xbc, 0x7e, 0x41, 0x07, 0x9a, 0x8e, 0x5b, 0xe9 } };
inline constexpr GUID CLSID_ShellExperienceDispatcher = { 0xbe47f3f2, 0x56c0, 0x40dd, { 0xa5, 0xad, 0xba, 0x88, 0x32, 0x5e, 0xa0, 0xce } };
inline constexpr GUID CLSID_HotkeyNotification = { 0x00722f5f, 0xcb8f, 0x44d3, { 0xac, 0x27, 0xcc, 0x37, 0xf7, 0x6c, 0xfe, 0x92 } };
inline constexpr GUID CLSID_SearchExperienceFactory = { 0xc84471ec, 0xfd16, 0x4832, { 0xaa, 0x65, 0x7d, 0xd1, 0x97, 0xda, 0x6f, 0x2f } };

/* Service ids */
inline constexpr GUID SID_ShellDispatcherQueue = __uuidof(IImmersiveShellDispatcherQueue);
inline constexpr GUID SID_WindowMessageService = __uuidof(IImmersiveWindowMessageService);
inline constexpr GUID SID_ShellHookService = { 0x4624bd39, 0x5fc3, 0x44a8, { 0xa8, 0x09, 0x16, 0x3a, 0x83, 0x6e, 0x90, 0x31 } };
inline constexpr GUID SID_MonitorService = { 0x47094e3a, 0x0cf2, 0x430f, { 0x80, 0x6f, 0xcf, 0x9e, 0x4f, 0x0f, 0x12, 0xdd } };
inline constexpr GUID SID_LauncherService = { 0x6f86e01c, 0xc649, 0x4d61, { 0xbe, 0x23, 0xf1, 0x32, 0x2d, 0xde, 0xca, 0x9d } };
inline constexpr GUID SID_ExperienceManagerFactory = __uuidof(IShellExperienceManagerFactory);
inline constexpr GUID SID_MonitorServiceProxy = { 0x5b8461bc, 0x2b08, 0x4f37, { 0xa6, 0x27, 0x74, 0x36, 0xd6, 0x6d, 0x81, 0x34 } };

/* What a failed thread check returns throughout the shell */
#define ISH_E_WRONG_THREAD RPC_E_WRONG_THREAD

/* Results the shell services hand back */
inline constexpr HRESULT IshNotReady = static_cast<HRESULT>(0x8007139FL);
inline constexpr HRESULT IshNotFound = static_cast<HRESULT>(0x80070490L);
inline constexpr HRESULT IshBadIndex = static_cast<HRESULT>(0x80070585L);
inline constexpr HRESULT IshNoMonitor = static_cast<HRESULT>(0x800705B5L);

namespace ish
{
    /*
     * Base for the shell's classic COM classes: reference counting, the module count, and agility
     * through the free-threaded marshaler. Derived may answer more interfaces in QueryExtra.
     */
    template <class Derived, class... Interfaces>
    class Object : public Interfaces...
    {
        using Primary = typename rt::FirstOf<Interfaces...>::Type;

    public:
        Object() noexcept
        {
            rt::ObjectCount.fetch_add(1);
        }

        virtual ~Object()
        {
            if (IUnknown *Marshaler = m_Marshaler.load())
                Marshaler->Release();
            rt::ObjectCount.fetch_sub(1);
        }

        Object(const Object &) = delete;
        Object &operator=(const Object &) = delete;

        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;

            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_IAgileObject))
            {
                *Result = static_cast<Primary *>(this);
            }
            else if (!((IsEqualIID(Iid, __uuidof(Interfaces)) ? (*Result = static_cast<Interfaces *>(this), true) : false) || ...))
            {
                if (IsEqualIID(Iid, IID_IMarshal))
                    return QueryMarshaler(Iid, Result);
                if constexpr (requires(Derived &Self) { Self.QueryExtra(Iid, Result); })
                {
                    const HRESULT Status = static_cast<Derived *>(this)->QueryExtra(Iid, Result);
                    if (FAILED(Status))
                        return Status;
                }
                else
                {
                    return E_NOINTERFACE;
                }
            }
            static_cast<IUnknown *>(*Result)->AddRef();
            return S_OK;
        }

        STDMETHODIMP_(ULONG)
        AddRef() override
        {
            return m_References.fetch_add(1) + 1;
        }

        STDMETHODIMP_(ULONG)
        Release() override
        {
            const ULONG Remaining = m_References.fetch_sub(1) - 1;
            if (!Remaining)
                delete static_cast<Derived *>(this);
            return Remaining;
        }

        IUnknown *
        Identity() noexcept
        {
            return static_cast<Primary *>(this);
        }

    private:
        HRESULT
        QueryMarshaler(
            REFIID Iid,
            void **Result) noexcept
        {
            IUnknown *Marshaler = m_Marshaler.load();
            if (!Marshaler)
            {
                IUnknown *Created;
                const HRESULT Status = CoCreateFreeThreadedMarshaler(Identity(), &Created);
                if (FAILED(Status))
                    return Status;
                IUnknown *Expected = nullptr;
                if (m_Marshaler.compare_exchange_strong(Expected, Created))
                {
                    Marshaler = Created;
                }
                else
                {
                    Created->Release();
                    Marshaler = Expected;
                }
            }
            return Marshaler->QueryInterface(Iid, Result);
        }

        std::atomic<ULONG> m_References{ 1 };
        std::atomic<IUnknown *> m_Marshaler{ nullptr };
    };

    /* Builds an object and hands out one interface of it */
    template <class Interface, class T>
    HRESULT
    MakeAs(
        _In_opt_ T *Created,
        _Outptr_ Interface **Out) noexcept
    {
        if (!Created)
        {
            *Out = nullptr;
            return E_OUTOFMEMORY;
        }
        *Out = static_cast<Interface *>(Created);
        return S_OK;
    }

    /* A site kept for IObjectWithSite; the shell's provider is agile so a plain reference is enough */
    class Site
    {
    public:
        HRESULT
        Set(
            _In_opt_ IUnknown *Value) noexcept
        {
            std::unique_lock Lock(m_Lock);
            m_Site = Value;
            return S_OK;
        }

        HRESULT
        Get(
            _In_ REFIID Iid,
            _Outptr_ void **Result) noexcept
        {
            std::shared_lock Lock(m_Lock);
            *Result = nullptr;
            if (!m_Site)
                return E_FAIL;
            return m_Site->QueryInterface(Iid, Result);
        }

        rt::ComPtr<IUnknown>
        Value() noexcept
        {
            std::shared_lock Lock(m_Lock);
            return m_Site;
        }

    private:
        std::shared_mutex m_Lock;
        rt::ComPtr<IUnknown> m_Site;
    };

    /*
     * Runs posted work one item at a time on the thread pool, in the order it was posted, in the
     * multithreaded apartment. The running task keeps the queue's state alive, so an item may release
     * the queue's owner.
     */
    class TaskQueue
    {
    public:
        TaskQueue() noexcept
        {
            try
            {
                m_Shared = std::make_shared<Shared>();
            }
            catch (...)
            {
            }
        }

        TaskQueue(const TaskQueue &) = delete;
        TaskQueue &operator=(const TaskQueue &) = delete;

        ~TaskQueue()
        {
            Drain();
        }

        HRESULT
        Post(
            _In_ std::function<void()> Work) noexcept
        {
            if (!m_Shared)
                return E_OUTOFMEMORY;

            std::unique_lock Lock(m_Shared->Lock);
            try
            {
                m_Shared->Items.push_back(std::move(Work));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            if (m_Shared->Running)
                return S_OK;

            std::shared_ptr<Shared> *Reference = new (std::nothrow) std::shared_ptr<Shared>(m_Shared);
            if (!Reference || !TrySubmitThreadpoolCallback(Run, Reference, nullptr))
            {
                const HRESULT Status = Reference ? HRESULT_FROM_WIN32(GetLastError()) : E_OUTOFMEMORY;
                delete Reference;
                m_Shared->Items.pop_back();
                return Status;
            }
            m_Shared->Running = true;
            return S_OK;
        }

        /* Drops what has not started and waits for the running item, unless called from it */
        VOID
        Drain() noexcept
        {
            if (!m_Shared)
                return;

            std::unique_lock Lock(m_Shared->Lock);
            m_Shared->Items.clear();
            if (m_Shared->Runner == GetCurrentThreadId())
                return;
            m_Shared->Idle.wait(Lock, [this] { return !m_Shared->Running; });
        }

    private:
        struct Shared
        {
            std::mutex Lock;
            std::condition_variable Idle;
            std::deque<std::function<void()>> Items;
            DWORD Runner = 0;
            bool Running = false;
        };

        static VOID
        CALLBACK
        Run(
            _Inout_ PTP_CALLBACK_INSTANCE Instance,
            _In_ PVOID Context)
        {
            std::unique_ptr<std::shared_ptr<Shared>> Reference(static_cast<std::shared_ptr<Shared> *>(Context));
            Shared &State = **Reference;
            const HRESULT Init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

            UNREFERENCED_PARAMETER(Instance);
            for (;;)
            {
                std::function<void()> Work;
                {
                    std::unique_lock Lock(State.Lock);
                    if (State.Items.empty())
                    {
                        State.Runner = 0;
                        State.Running = false;
                        State.Idle.notify_all();
                        break;
                    }
                    Work = std::move(State.Items.front());
                    State.Items.pop_front();
                    State.Runner = GetCurrentThreadId();
                }
                Work();
                Work = nullptr;
            }
            if (SUCCEEDED(Init))
                CoUninitialize();
        }

        std::shared_ptr<Shared> m_Shared;
    };

    /* QueryService through whatever a site or provider is, failing cleanly on a missing one */
    inline HRESULT
    QueryServiceOf(
        _In_opt_ IUnknown *Provider,
        _In_ REFGUID Service,
        _In_ REFIID Iid,
        _Outptr_ void **Result) noexcept
    {
        rt::ComPtr<IServiceProvider> Services;

        *Result = nullptr;
        if (!Provider)
            return E_FAIL;
        const HRESULT Status = Provider->QueryInterface(IID_IServiceProvider, Services.PutVoid());
        if (FAILED(Status))
            return Status;
        return Services->QueryService(Service, Iid, Result);
    }

    /*
     * The services a shell component offers. Each is proffered with the component as its provider unless
     * one was given, and revoked newest first when the shell shuts down.
     */
    class ServiceTable
    {
    public:
        HRESULT
        Add(
            _In_ REFGUID Service,
            _In_opt_ IServiceProvider *Provider = nullptr) noexcept
        {
            try
            {
                m_Entries.push_back({ Service, Provider, 0 });
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        HRESULT
        Publish(
            _In_ IServiceProvider *Component,
            _In_ IProfferService *Proffer) noexcept
        {
            for (Entry &Item : m_Entries)
            {
                IServiceProvider *Provider = Item.Provider ? Item.Provider.Get() : Component;
                const HRESULT Status = Proffer->ProfferService(Item.Service, Provider, &Item.Cookie);
                if (FAILED(Status))
                    return Status;
            }
            return S_OK;
        }

        void
        Revoke(
            _In_ IProfferService *Proffer) noexcept
        {
            while (!m_Entries.empty())
            {
                const DWORD Cookie = m_Entries.back().Cookie;
                m_Entries.back().Provider.Reset();
                Proffer->RevokeService(Cookie);
                m_Entries.pop_back();
            }
        }

        /* Answers a service of this table; S_FALSE when the service is not one of them */
        HRESULT
        Query(
            _In_ IUnknown *Component,
            _In_ REFGUID Service,
            _In_ REFIID Iid,
            _Outptr_ void **Result) noexcept
        {
            for (const Entry &Item : m_Entries)
            {
                if (!IsEqualGUID(Item.Service, Service))
                    continue;
                if (Item.Provider)
                    return Item.Provider->QueryInterface(Iid, Result);
                return Component->QueryInterface(Iid, Result);
            }
            return S_FALSE;
        }

    private:
        struct Entry
        {
            GUID Service;
            rt::ComPtr<IServiceProvider> Provider;
            DWORD Cookie;
        };

        std::vector<Entry> m_Entries;
    };

    /* What a component's QueryService does: its own services first, then the shell through its site */
    inline HRESULT
    ComponentQueryService(
        _In_ ServiceTable &Services,
        _In_ Site &Owner,
        _In_ IUnknown *Component,
        _In_ REFGUID Service,
        _In_ REFIID Iid,
        _Outptr_ void **Result) noexcept
    {
        if (!Result)
            return E_POINTER;
        *Result = nullptr;
        const HRESULT Status = Services.Query(Component, Service, Iid, Result);
        if (Status != S_FALSE)
            return Status;
        return QueryServiceOf(Owner.Value().Get(), Service, Iid, Result);
    }

    /*
     * Base for shell components: the IImmersiveShellComponent lifetime, the site and the services the
     * component offers. Derived adds its services in Initialize and overrides the steps it needs.
     */
    template <class Derived, class... Interfaces>
    class Component : public Object<Derived, IImmersiveShellComponent, IObjectWithSite, IServiceProvider, Interfaces...>
    {
    public:
        STDMETHODIMP
        PublishServices(
            IServiceProvider *Shell,
            IProfferService *Proffer) override
        {
            const HRESULT Status = OnPublish(Shell, Proffer);
            if (FAILED(Status))
                return Status;
            return m_Services.Publish(static_cast<IServiceProvider *>(this), Proffer);
        }

        STDMETHODIMP
        SubscribeToServices(
            IServiceProvider *Shell) override
        {
            UNREFERENCED_PARAMETER(Shell);
            return S_OK;
        }

        STDMETHODIMP PerformDelayedInitialization() override { return S_OK; }

        STDMETHODIMP
        UnsubscribeFromServices(
            IServiceProvider *Shell) override
        {
            UNREFERENCED_PARAMETER(Shell);
            return S_OK;
        }

        STDMETHODIMP
        ShutdownServices(
            IProfferService *Proffer) override
        {
            m_Services.Revoke(Proffer);
            return OnShutdown(Proffer);
        }

        STDMETHODIMP
        SetSite(
            IUnknown *Value) override
        {
            return m_Site.Set(Value);
        }

        STDMETHODIMP
        GetSite(
            REFIID Iid,
            void **Result) override
        {
            if (!Result)
                return E_POINTER;
            return m_Site.Get(Iid, Result);
        }

        STDMETHODIMP
        QueryService(
            REFGUID Service,
            REFIID Iid,
            void **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            const HRESULT Status = OnQueryService(Service, Iid, Result);
            if (Status != S_FALSE)
                return Status;
            return ComponentQueryService(m_Services, m_Site, this->Identity(), Service, Iid, Result);
        }

    protected:
        virtual HRESULT
        OnPublish(
            _In_ IServiceProvider *Shell,
            _In_ IProfferService *Proffer) noexcept
        {
            UNREFERENCED_PARAMETER(Shell);
            UNREFERENCED_PARAMETER(Proffer);
            return S_OK;
        }

        virtual HRESULT
        OnShutdown(
            _In_ IProfferService *Proffer) noexcept
        {
            UNREFERENCED_PARAMETER(Proffer);
            return S_OK;
        }

        /* S_FALSE passes the request on to the component's own services and then the site */
        virtual HRESULT
        OnQueryService(
            _In_ REFGUID Service,
            _In_ REFIID Iid,
            _Outptr_ void **Result) noexcept
        {
            UNREFERENCED_PARAMETER(Service);
            UNREFERENCED_PARAMETER(Iid);
            UNREFERENCED_PARAMETER(Result);
            return S_FALSE;
        }

        ServiceTable m_Services;
        Site m_Site;
    };

    /* A class a component creator can make */
    struct ComponentClass
    {
        const GUID *ClassId;
        HRESULT (*Create)(REFIID Iid, void **Component);
    };

    /* What IImmersiveComponentCreator::CreateComponent does over a module's class list */
    inline HRESULT
    CreateFromClasses(
        _In_ const ComponentClass *Classes,
        _In_ size_t Count,
        _In_ REFCLSID ClassId,
        _In_ REFIID Iid,
        _Outptr_ void **Component) noexcept
    {
        if (!Component)
            return E_POINTER;
        *Component = nullptr;
        for (size_t Index = 0; Index < Count; Index++)
        {
            if (IsEqualCLSID(*Classes[Index].ClassId, ClassId))
                return Classes[Index].Create(Iid, Component);
        }
        return CLASS_E_CLASSNOTAVAILABLE;
    }

    /* Makes T and answers Iid from it */
    template <class T>
    HRESULT
    CreateInstanceOf(
        _In_ REFIID Iid,
        _Outptr_ void **Result) noexcept
    {
        T *Created = new (std::nothrow) T();
        HRESULT Status;

        *Result = nullptr;
        if (!Created)
            return E_OUTOFMEMORY;
        Status = Created->Initialize();
        if (SUCCEEDED(Status))
            Status = Created->QueryInterface(Iid, Result);
        Created->Release();
        return Status;
    }

    /*
     * A class factory over a creation function, with the module lock COM servers keep. Made static, so
     * AddRef and Release do not count.
     */
    class ClassFactory final : public IClassFactory
    {
    public:
        constexpr explicit ClassFactory(
            HRESULT (*Create)(REFIID Iid, void **Result)) noexcept : m_Create(Create)
        {
        }

        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Result) override
        {
            if (!Result)
                return E_POINTER;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_IClassFactory))
            {
                *Result = static_cast<IClassFactory *>(this);
                return S_OK;
            }
            *Result = nullptr;
            return E_NOINTERFACE;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return 2; }
        STDMETHODIMP_(ULONG) Release() override { return 1; }

        STDMETHODIMP
        CreateInstance(
            IUnknown *Outer,
            REFIID Iid,
            void **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            if (Outer)
                return CLASS_E_NOAGGREGATION;
            return m_Create(Iid, Result);
        }

        STDMETHODIMP
        LockServer(
            BOOL Lock) override
        {
            if (Lock)
                rt::ObjectCount.fetch_add(1);
            else
                rt::ObjectCount.fetch_sub(1);
            return S_OK;
        }

    private:
        HRESULT (*m_Create)(REFIID Iid, void **Result);
    };
}
