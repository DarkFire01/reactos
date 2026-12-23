/*
 * PROJECT:     ReactOS Immersive Shell
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Multitasking view (Task View and Alt+Tab) interfaces and internal declarations
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "pcshell.hpp"
#include <string>

/* MULTITASKING_VIEW_TYPES */
inline constexpr UINT MtvTypeAltTab = 0x1;
inline constexpr UINT MtvTypeAllUp = 0x2;
inline constexpr UINT MtvTypeSnapAssist = 0x4;
inline constexpr UINT MtvTypeSnapAssistAlt = 0x8;
inline constexpr UINT MtvTypeSnapAssistGuided = 0x10;

/* ALT_TAB_VIEW_FLAGS */
inline constexpr UINT AltTabFlagSticky = 0x1;
inline constexpr UINT AltTabFlagReverse = 0x2;
inline constexpr UINT AltTabFlagGesture = 0x4;

/* ALL_UP_VIEW_FLAGS the invokers pass */
inline constexpr UINT AllUpFlagSwipe = 0x1;
inline constexpr UINT AllUpFlagHotkey = 0x4;

/* MultitaskingViewTaskOptions */
inline constexpr UINT MtvTaskNeedsForeground = 0x1;
inline constexpr UINT MtvTaskForceForeground = 0x2;

/* Directions the hosts navigate the selection in */
inline constexpr UINT MtvNavigateNext = 5;
inline constexpr UINT MtvNavigatePrevious = 6;
inline constexpr UINT MtvNavigateFirst = 7;
inline constexpr UINT MtvNavigateLast = 8;

/* Results the multitasking view hands back */
inline constexpr HRESULT MtvNoHost = static_cast<HRESULT>(0x8002802BL);
inline constexpr HRESULT MtvHostExists = static_cast<HRESULT>(0x8000000DL);

struct IMultitaskingViewManager;
struct IMultitaskingViewHost;

struct __declspec(uuid("0d1b8579-c52e-4207-89b3-9726ce949410")) __declspec(novtable) IMultitaskingViewTaskCallback : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Run(IMultitaskingViewManager *Manager) = 0;
};

struct __declspec(uuid("b8445672-ee65-4e59-b5ef-fd73ca6b61e2")) __declspec(novtable) IMultitaskingViewTaskScheduler : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE QueueTask(IMultitaskingViewTaskCallback *Task, UINT Options) = 0;
};

struct __declspec(uuid("90adbab9-cdb8-43dd-8daa-ba1180be5215")) __declspec(novtable) IMultitaskingViewServiceProvider : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE SetManagerReference(IMultitaskingViewManager *Manager) = 0;
    virtual HRESULT STDMETHODCALLTYPE NotifyRaiseDesktopCompleted() = 0;
};

struct __declspec(uuid("537b455d-1240-433b-82af-10929138b8be")) __declspec(novtable) IMultitaskingViewManager : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE CreateMultitaskingView(UINT Type, REFIID Iid, void **View) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateMultitaskingViewWithFilter(UINT Type, IUnknown *Filter, REFIID Iid, void **View) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMultitaskingView(UINT Type, REFIID Iid, void **View) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsMultitaskingViewVisible(UINT Type, BOOL *Visible) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetSnapAssistTabEnablement(BOOL *Enabled, BOOL *Available) = 0;
    virtual HRESULT STDMETHODCALLTYPE Destroy() = 0;
};

struct __declspec(uuid("4026878b-100e-4920-8bc7-baeed683a086")) __declspec(novtable) IMultitaskingViewManagerInternal : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetThumbnailDeviceManager(IUnknown **DeviceManager) = 0;
};

struct __declspec(uuid("4d596e92-c4dc-4ea6-8d58-0242b14c90b3")) __declspec(novtable) IMultitaskingViewDismissCallback : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE ViewDismissed(IMultitaskingViewHost *Host) = 0;
};

struct __declspec(uuid("9290b92b-b0cf-4e86-b3bc-98d456e2f29f")) __declspec(novtable) IMultitaskingViewForegroundStaging : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE MoveForegroundForPendingHostDismiss() = 0;
};

struct __declspec(uuid("49484dfc-13ca-4d28-aa1b-981c61ed37c9")) __declspec(novtable) IMultitaskingViewHost : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetViewType(UINT *Type) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsViewVisible(BOOL *Visible) = 0;
    virtual HRESULT STDMETHODCALLTYPE DismissView() = 0;
};

struct __declspec(uuid("405444d2-baa5-48ed-abfe-a673f70be863")) __declspec(novtable) IAltTabViewHost : IMultitaskingViewHost
{
    virtual HRESULT STDMETHODCALLTYPE Show(IImmersiveMonitor *Monitor, UINT Flags, IUnknown *ForegroundView) = 0;
    virtual HRESULT STDMETHODCALLTYPE Navigate(UINT Direction) = 0;
    virtual HRESULT STDMETHODCALLTYPE SwitchToSelectedItemAndDismiss() = 0;
    virtual HRESULT STDMETHODCALLTYPE MoveVirtualCursor(POINT *Point) = 0;
};

struct __declspec(uuid("23a47bb4-c26c-4ecf-a5e8-5fbeefdb55d6")) __declspec(novtable) IAltTabViewHostInternal : IUnknown
{
    virtual bool STDMETHODCALLTYPE IsSticky() = 0;
    virtual void STDMETHODCALLTYPE AltEscPressed() = 0;
};

struct __declspec(uuid("389221b7-bf28-4d25-9501-b4491d822be1")) __declspec(novtable) IAllUpViewHost : IMultitaskingViewHost
{
    virtual HRESULT STDMETHODCALLTYPE Show(IImmersiveMonitorManager *Monitors, IImmersiveMonitor *Monitor, UINT Flags) = 0;
    virtual HRESULT STDMETHODCALLTYPE ToggleAllUpView() = 0;
};

struct __declspec(uuid("f36737f7-ff9b-4661-a1c9-82f572069857")) __declspec(novtable) IAllUpViewService : IUnknown
{
    virtual void STDMETHODCALLTYPE SetMonitorManager(IImmersiveMonitorManager *Monitors) = 0;
};

struct __declspec(uuid("7e567aed-92f2-4ad4-be89-4be989ec6cef")) __declspec(novtable) IEdgeUiTouchInvocation : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE StartSwipe(UINT Edge, POINT Point) = 0;
};

struct __declspec(uuid("e053969d-e07d-482d-ae3b-17d1f01bf1ad")) __declspec(novtable) IAllUpViewInvoker : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE ToggleAllUpView(HMONITOR Monitor, UINT Flags) = 0;
};

struct __declspec(uuid("c59a7a3c-0676-4526-8192-5d0bf9b89b95")) __declspec(novtable) IMultitaskingViewVisibilityNotification : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE MultitaskingViewShown(UINT Type) = 0;
    virtual HRESULT STDMETHODCALLTYPE MultitaskingViewDismissed(UINT Type) = 0;
};

struct __declspec(uuid("ac11cda3-1601-4ad7-a40e-fe2ced187307")) __declspec(novtable) IMultitaskingViewVisibilityService : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE IsViewVisible(UINT Type, UINT *Visible) = 0;
    virtual HRESULT STDMETHODCALLTYPE Register(IMultitaskingViewVisibilityNotification *Sink, DWORD *Cookie) = 0;
    virtual HRESULT STDMETHODCALLTYPE Unregister(DWORD Cookie) = 0;
};

struct __declspec(uuid("6e7da126-f47e-4b81-b43f-e466cf325f58")) __declspec(novtable) IMultitaskingViewVisibilityServiceInternal : IUnknown
{
    virtual void STDMETHODCALLTYPE ViewShown(UINT Type) = 0;
    virtual void STDMETHODCALLTYPE ViewDismissed(UINT Type) = 0;
};

/* IMMERSIVE_WINDOW_MESSAGE_SERVICE_HOTKEY_REGISTRATION */
struct MtvHotkeyRegistration
{
    DWORD Flags;
    DWORD Id;
    UINT Modifiers;
    UINT VirtualKey;
};

struct __declspec(uuid("a993a76e-0909-48bb-b0e9-4d8236263896")) __declspec(novtable) IPrivilegedHotkeyOperations : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE RequestPrivilegedHotkeys(UINT Count, const MtvHotkeyRegistration *Hotkeys, IImmersiveWindowMessageNotification *Sink, DWORD *Cookie) = 0;
    virtual HRESULT STDMETHODCALLTYPE UnrequestPrivilegedHotkeys(DWORD Cookie) = 0;
};

/* A window the switchers hand around in place of an application view */
struct __declspec(uuid("dfdf8fb5-a458-4359-8ec6-3d08cef8b7cb")) __declspec(novtable) ISwitchTargetWindow : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetWindow(HWND *Window) = 0;
};

/* Service ids */
inline constexpr GUID SID_MultitaskingViewServiceProvider = { 0xee787676, 0xb177, 0x4f97, { 0x96, 0xd5, 0x1d, 0xb8, 0x9b, 0xb3, 0xe4, 0x1b } };
inline constexpr GUID SID_AllUpView = { 0x3826629a, 0x4771, 0x4c5e, { 0xba, 0x99, 0x28, 0x2d, 0x9a, 0x8c, 0xfb, 0x40 } };
inline constexpr GUID SID_MultitaskingViewVisibilityService = { 0x785702dd, 0xb8ef, 0x469f, { 0x8c, 0x19, 0xe9, 0x1b, 0x5f, 0x4c, 0xa5, 0x64 } };
inline constexpr GUID SID_PrivilegedHotkeyOperations = __uuidof(IPrivilegedHotkeyOperations);

namespace mtv
{
    /* Runs work on the multitasking view thread, in the order posted */
    HRESULT
    PostWork(
        _In_ HWND TaskWindow,
        _In_ std::function<void()> Work) noexcept;

    /* The classic window rules the switchers filter with */
    namespace windows
    {
        /* Top-level windows that show in the switchers, most recently active first */
        HRESULT
        CollectSwitchWindows(
            _Out_ std::vector<HWND> *Windows) noexcept;

        /* The switcher entry a window belongs to, walking up its owners, if any */
        HWND
        FindEntryFor(
            _In_ const std::vector<HWND> &Windows,
            _In_opt_ HWND Window) noexcept;

        bool
        ShowsInSwitchers(
            _In_ HWND Window) noexcept;

        HRESULT
        SwitchTo(
            _In_ HWND Window) noexcept;

        HRESULT
        Close(
            _In_ HWND Window,
            _In_ bool DisableTransitions) noexcept;

        /* Activation history fed from the shell hook */
        VOID
        NoteActivated(
            _In_ HWND Window) noexcept;

        VOID
        NoteDestroyed(
            _In_ HWND Window) noexcept;
    }

    /* What a switcher view reports back to the host that owns it */
    class ISwitcherViewSink
    {
    public:
        virtual VOID OnSelect(_In_ size_t Index) = 0;
        virtual VOID OnInvoke(_In_ size_t Index) = 0;
        virtual VOID OnClose(_In_ size_t Index) = 0;
        virtual VOID OnNavigate(_In_ UINT Direction) = 0;
        virtual VOID OnDismissRequested() = 0;
        virtual VOID OnAltReleased() = 0;
        virtual VOID OnAltEscape() = 0;
        virtual VOID OnRefresh() = 0;

    protected:
        ~ISwitcherViewSink() = default;
    };

    /* How a view lays out its items */
    enum class SwitcherLayout
    {
        Strip,
        Grid,
    };

    /* The presentation of a switcher; swapped for the XAML one once islands work */
    class ISwitcherView
    {
    public:
        virtual ~ISwitcherView() = default;

        virtual HRESULT Show(_In_ const RECT &WorkArea, _In_ const std::vector<HWND> &Items, _In_ size_t Selected) = 0;
        virtual VOID Hide() = 0;
        virtual VOID SetItems(_In_ const std::vector<HWND> &Items, _In_ size_t Selected) = 0;
        virtual VOID Select(_In_ size_t Index) = 0;
        virtual HRESULT TakeFocus() = 0;
        virtual size_t NeighborOf(_In_ size_t Index, _In_ UINT Direction) const = 0;
    };

    HRESULT
    CreateWin32SwitcherView(
        _In_ SwitcherLayout Layout,
        _In_ ISwitcherViewSink *Sink,
        _Out_ std::unique_ptr<ISwitcherView> *View) noexcept;

    /* Arrow directions a view passes to NeighborOf and OnNavigate */
    inline constexpr UINT ViewDirectionLeft = 1;
    inline constexpr UINT ViewDirectionRight = 2;
    inline constexpr UINT ViewDirectionUp = 3;
    inline constexpr UINT ViewDirectionDown = 4;

    HRESULT
    CreateAltTabHost(
        _In_ IMultitaskingViewManager *Manager,
        _In_ IMultitaskingViewVisibilityServiceInternal *Visibility,
        _In_ HWND TaskWindow,
        _Outptr_ IMultitaskingViewHost **Host) noexcept;

    HRESULT
    CreateAllUpHost(
        _In_ IMultitaskingViewManager *Manager,
        _In_ IMultitaskingViewVisibilityServiceInternal *Visibility,
        _In_ HWND TaskWindow,
        _Outptr_ IMultitaskingViewHost **Host) noexcept;

    HRESULT
    CreateSwitchTarget(
        _In_ HWND Window,
        _Outptr_ ISwitchTargetWindow **Target) noexcept;

    /* ForegroundStagingWindow: an invisible window of this process that can take the foreground */
    class ForegroundStaging
    {
    public:
        ForegroundStaging() = default;
        ForegroundStaging(const ForegroundStaging &) = delete;
        ForegroundStaging &operator=(const ForegroundStaging &) = delete;

        ~ForegroundStaging()
        {
            Destroy();
        }

        HRESULT Initialize() noexcept;
        HRESULT SetActive() noexcept;
        VOID Destroy() noexcept;

    private:
        HWND m_Window = nullptr;
    };
}
