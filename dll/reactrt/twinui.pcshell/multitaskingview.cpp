/*
 * PROJECT:     ReactOS Immersive Shell
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Multitasking view service provider: the view thread, its manager, and the Alt+Tab and Task View entry points
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "multitaskingview.hpp"
#include <shlobj.h>
#include <reactos/shlwapi_undoc.h>

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace
{
    /* Messages the view thread's task window handles */
    constexpr UINT MtvWorkMessage = WM_APP + 1;
    constexpr UINT MtvDestroyMessage = WM_APP + 2;

    /* IMMERSIVE_HOT_KEY_ID values of the Alt+Tab family */
    constexpr DWORD HotkeyAltTab = 40;
    constexpr DWORD HotkeyAltShiftTab = 41;
    constexpr DWORD HotkeyAltWinTab = 42;
    constexpr DWORD HotkeyAltWinShiftTab = 43;
    constexpr DWORD HotkeyCtrlAltTab = 44;
    constexpr DWORD HotkeyCtrlAltShiftTab = 45;
    constexpr DWORD HotkeyReverseOnly = 46;

    /* WS_EX_NOREDIRECTIONBITMAP, which the SDK headers here lack */
    constexpr DWORD ExStyleNoRedirectionBitmap = 0x00200000;

    /* The shell's hotkey modifier that marks a registration as privileged */
    constexpr UINT PrivilegedModifier = 0x40;

    /* AltTabSettings: 0 follows the default, 1 keeps the classic switcher, 2 always uses this one */
    constexpr DWORD AltTabDefault = 0;
    constexpr DWORD AltTabAlways = 2;

    /* IMMERSIVELAUNCHERDISMISSMETHOD used when another view takes over */
    constexpr INT LauncherDismissForView = 5;

    /* CMultitaskingViewHotKeyHandler::_RegisterHotKeys */
    const MtvHotkeyRegistration AltTabHotkeys[] = {
        { 0, HotkeyAltTab, PrivilegedModifier | MOD_ALT, VK_TAB },
        { 0, HotkeyAltShiftTab, PrivilegedModifier | MOD_ALT | MOD_SHIFT, VK_TAB },
        { 0, HotkeyAltWinTab, PrivilegedModifier | MOD_ALT | MOD_WIN, VK_TAB },
        { 0, HotkeyAltWinShiftTab, PrivilegedModifier | MOD_ALT | MOD_WIN | MOD_SHIFT, VK_TAB },
        { 0, HotkeyCtrlAltTab, PrivilegedModifier | MOD_ALT | MOD_CONTROL, VK_TAB },
        { 0, HotkeyCtrlAltShiftTab, PrivilegedModifier | MOD_ALT | MOD_CONTROL | MOD_SHIFT, VK_TAB },
    };

    /* MakeMultitaskingViewTaskCallback */
    template <class Work>
    class TaskCallback final : public ish::Object<TaskCallback<Work>, IMultitaskingViewTaskCallback>
    {
    public:
        explicit TaskCallback(
            _In_ Work &&Body) noexcept : m_Body(std::move(Body))
        {
        }

        STDMETHODIMP
        Run(
            IMultitaskingViewManager *Manager) override
        {
            return m_Body(Manager);
        }

    private:
        Work m_Body;
    };

    template <class Work>
    HRESULT
    MakeTask(
        _In_ Work &&Body,
        _Out_ rt::ComPtr<IMultitaskingViewTaskCallback> *Task) noexcept
    {
        auto *Created = new (std::nothrow) TaskCallback<std::decay_t<Work>>(std::forward<Work>(Body));

        if (!Created)
            return E_OUTOFMEMORY;
        Task->Attach(Created);
        return S_OK;
    }

    /* The holographic shell never runs here, so input always belongs to the desktop */
    bool
    IsDesktopInputContext()
    {
        return true;
    }

    /* CMultitaskingViewServiceProvider::_DismissContextMenuIfPresent */
    VOID
    DismissContextMenu()
    {
        GUITHREADINFO Info = {};

        Info.cbSize = sizeof(Info);
        if (GetGUIThreadInfo(0, &Info) && (Info.flags & GUI_INMENUMODE))
            SendNotifyMessageW(Info.hwndMenuOwner, WM_CANCELMODE, 0, 0);
    }

    /* ForegroundStagingWindow::v_WndProc: the staging window ignores WM_CLOSE */
    LRESULT
    CALLBACK
    StagingWindowProc(
        _In_ HWND Window,
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        if (Message == WM_CLOSE)
            return 0;
        return DefWindowProcW(Window, Message, WParam, LParam);
    }

    bool
    ForegroundIsOurs()
    {
        const HWND Foreground = GetForegroundWindow();
        DWORD Process = 0;

        if (!Foreground || !GetWindowThreadProcessId(Foreground, &Process))
            return false;
        return Process == GetCurrentProcessId();
    }

    /* MultitaskingViewVisibilityService: which views are up, with sinks told on the thread pool */
    class VisibilityService final
        : public ish::Object<VisibilityService, IMultitaskingViewVisibilityService, IMultitaskingViewVisibilityServiceInternal>
    {
    public:
        STDMETHODIMP
        IsViewVisible(
            UINT Type,
            UINT *Visible) override
        {
            std::shared_lock Lock(m_StateLock);
            *Visible = Type & m_State;
            return S_OK;
        }

        STDMETHODIMP
        Register(
            IMultitaskingViewVisibilityNotification *Sink,
            DWORD *Cookie) override
        {
            if (!Cookie)
                return E_POINTER;
            *Cookie = 0;
            if (!Sink)
                return E_INVALIDARG;

            std::lock_guard Lock(m_SinkLock);
            try
            {
                m_Sinks.push_back({ ++m_LastCookie, Sink });
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            *Cookie = m_LastCookie;
            return S_OK;
        }

        STDMETHODIMP
        Unregister(
            DWORD Cookie) override
        {
            std::lock_guard Lock(m_SinkLock);
            auto Found = std::find_if(m_Sinks.begin(), m_Sinks.end(), [Cookie](const Entry &Item) { return Item.Cookie == Cookie; });
            if (Found == m_Sinks.end())
                return E_INVALIDARG;
            m_Sinks.erase(Found);
            return S_OK;
        }

        void STDMETHODCALLTYPE
        ViewShown(
            UINT Type) override
        {
            UpdateVisibility(Type, Type);
        }

        void STDMETHODCALLTYPE
        ViewDismissed(
            UINT Type) override
        {
            UpdateVisibility(~Type, Type);
        }

        VOID
        Shutdown()
        {
            m_Notify.Drain();
            std::lock_guard Lock(m_SinkLock);
            m_Sinks.clear();
        }

    private:
        struct Entry
        {
            DWORD Cookie;
            rt::ComPtr<IMultitaskingViewVisibilityNotification> Sink;
        };

        /* The bits under Mask take Value; every sink then hears whether any of them is up */
        VOID
        UpdateVisibility(
            _In_ UINT Value,
            _In_ UINT Mask)
        {
            std::unique_lock Lock(m_StateLock);
            m_State = (Value & Mask) | (m_State & ~Mask);

            std::vector<rt::ComPtr<IMultitaskingViewVisibilityNotification>> Sinks;
            {
                std::lock_guard SinkLock(m_SinkLock);
                try
                {
                    for (const Entry &Item : m_Sinks)
                        Sinks.push_back(Item.Sink);
                }
                catch (...)
                {
                    return;
                }
            }
            const bool Shown = (m_State & Mask) != 0;
            m_Notify.Post([Sinks = std::move(Sinks), Mask, Shown] {
                for (const rt::ComPtr<IMultitaskingViewVisibilityNotification> &Sink : Sinks)
                {
                    if (Shown)
                        Sink->MultitaskingViewShown(Mask);
                    else
                        Sink->MultitaskingViewDismissed(Mask);
                }
            });
        }

        std::shared_mutex m_StateLock;
        UINT m_State = 0;
        std::mutex m_SinkLock;
        std::vector<Entry> m_Sinks;
        DWORD m_LastCookie = 0;
        ish::TaskQueue m_Notify;
    };

    /* CAllUpViewService: Win+Tab and the edge swipe land here and become a toggle on the view thread */
    class AllUpViewService final : public ish::Object<AllUpViewService, IAllUpViewService, IEdgeUiTouchInvocation, IAllUpViewInvoker>
    {
    public:
        VOID
        Connect(
            _In_opt_ IUnknown *Shell,
            _In_opt_ IMultitaskingViewTaskScheduler *Scheduler)
        {
            std::lock_guard Lock(m_Lock);
            m_Shell = Shell;
            m_Scheduler = Scheduler;
        }

        void STDMETHODCALLTYPE
        SetMonitorManager(
            IImmersiveMonitorManager *Monitors) override
        {
            std::lock_guard Lock(m_Lock);
            m_Monitors = Monitors;
        }

        STDMETHODIMP
        StartSwipe(
            UINT Edge,
            POINT Point) override
        {
            UNREFERENCED_PARAMETER(Edge);
            UNREFERENCED_PARAMETER(Point);
            return ToggleAllUpView(nullptr, AllUpFlagSwipe);
        }

        STDMETHODIMP
        ToggleAllUpView(
            HMONITOR Handle,
            UINT Flags) override
        {
            rt::ComPtr<IUnknown> Shell;
            rt::ComPtr<IImmersiveMonitorManager> Monitors;
            rt::ComPtr<IMultitaskingViewTaskScheduler> Scheduler;
            {
                std::lock_guard Lock(m_Lock);
                Shell = m_Shell;
                Monitors = m_Monitors;
                Scheduler = m_Scheduler;
            }
            if (!Monitors || !Scheduler)
                return IshNotReady;

            /* Start gives way first; a failure there does not stop the view */
            rt::ComPtr<IImmersiveLauncher> Launcher;
            if (Shell && SUCCEEDED(ish::QueryServiceOf(Shell.Get(), SID_LauncherService, __uuidof(IImmersiveLauncher), Launcher.PutVoid())))
                Launcher->Dismiss(LauncherDismissForView);

            rt::ComPtr<IImmersiveMonitor> Monitor;
            HRESULT Status = Monitors->QueryService(Handle, __uuidof(IImmersiveMonitor), __uuidof(IImmersiveMonitor), Monitor.PutVoid());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<IMultitaskingViewTaskCallback> Task;
            Status = MakeTask(
                [Monitors, Monitor, Flags](IMultitaskingViewManager *Manager) -> HRESULT {
                    rt::ComPtr<IMultitaskingViewHost> Switcher;
                    if (SUCCEEDED(Manager->GetMultitaskingView(MtvTypeAltTab | MtvTypeSnapAssist, __uuidof(IMultitaskingViewHost), Switcher.PutVoid())))
                    {
                        rt::ComPtr<IMultitaskingViewForegroundStaging> Staging;
                        if (SUCCEEDED(Manager->QueryInterface(__uuidof(IMultitaskingViewForegroundStaging), Staging.PutVoid())))
                            Staging->MoveForegroundForPendingHostDismiss();
                        Switcher->DismissView();
                    }

                    rt::ComPtr<IAllUpViewHost> Host;
                    if (SUCCEEDED(Manager->GetMultitaskingView(MtvTypeAllUp, __uuidof(IAllUpViewHost), Host.PutVoid())))
                    {
                        Host->ToggleAllUpView();
                        return S_OK;
                    }
                    HRESULT Result = Manager->CreateMultitaskingView(MtvTypeAllUp, __uuidof(IAllUpViewHost), Host.PutVoid());
                    if (FAILED(Result))
                        return Result;
                    Result = Host->Show(Monitors.Get(), Monitor.Get(), Flags);
                    return FAILED(Result) ? Result : S_OK;
                },
                &Task);
            if (FAILED(Status))
                return Status;
            return Scheduler->QueueTask(Task.Get(), MtvTaskNeedsForeground);
        }

    private:
        std::mutex m_Lock;
        rt::ComPtr<IUnknown> m_Shell;
        rt::ComPtr<IImmersiveMonitorManager> m_Monitors;
        rt::ComPtr<IMultitaskingViewTaskScheduler> m_Scheduler;
    };

    /*
     * CMultitaskingViewHotKeyHandler: the Alt+Tab family. The privileged hotkey service registers them
     * when the shell offers it; otherwise a worker window of this thread holds plain registrations.
     */
    class HotKeyHandler final : public ish::Object<HotKeyHandler, IImmersiveWindowMessageNotification>
    {
    public:
        HotKeyHandler() noexcept
        {
            HKEY Key;
            DWORD Value = 0;
            DWORD Size = sizeof(Value);
            DWORD Type = 0;

            if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer", 0, KEY_QUERY_VALUE, &Key) == ERROR_SUCCESS)
            {
                if (RegQueryValueExW(Key, L"AltTabSettings", nullptr, &Type, reinterpret_cast<LPBYTE>(&Value), &Size) == ERROR_SUCCESS &&
                    Type == REG_DWORD && Value <= AltTabAlways)
                {
                    m_Setting = Value;
                }
                RegCloseKey(Key);
            }
        }

        HRESULT
        Initialize(
            _In_ IImmersiveMonitorManager *Monitors,
            _In_ IMultitaskingViewTaskScheduler *Scheduler,
            _In_opt_ IPrivilegedHotkeyOperations *Hotkeys) noexcept
        {
            m_Monitors = Monitors;
            m_Scheduler = Scheduler;
            m_Hotkeys = Hotkeys;
            return RegisterHotKeys();
        }

        VOID
        Shutdown()
        {
            UnregisterHotKeys();
            if (m_Window)
            {
                SetWindowLongPtrW(m_Window, 0, 0);
                DestroyWindow(m_Window);
                m_Window = nullptr;
            }
            m_Scheduler.Reset();
            m_Monitors.Reset();
            m_Hotkeys.Reset();
        }

        STDMETHODIMP
        OnMessage(
            UINT Message,
            WPARAM WParam,
            LPARAM LParam) override
        {
            UNREFERENCED_PARAMETER(Message);
            UNREFERENCED_PARAMETER(LParam);

            const DWORD Id = static_cast<DWORD>(WParam);
            if (Id >= HotkeyAltTab && Id <= HotkeyCtrlAltShiftTab && IsDesktopInputContext())
                OnAltTab(Id);
            return S_OK;
        }

    private:
        bool
        ShouldShowAltTab() const
        {
            if (m_Setting == AltTabAlways)
                return true;
            return m_Setting == AltTabDefault && !IsDebuggerPresent();
        }

        HRESULT
        RegisterHotKeys()
        {
            if (!ShouldShowAltTab())
                return S_OK;
            if (m_Hotkeys)
            {
                HRESULT Status = m_Hotkeys->RequestPrivilegedHotkeys(ARRAYSIZE(AltTabHotkeys), AltTabHotkeys, this, &m_Cookie);
                if (FAILED(Status))
                    return Status;
                m_Registered = true;
                return S_OK;
            }

            if (!m_Window)
            {
                m_Window = SHCreateWorkerWindowW(WindowProc, nullptr, 0, 0, nullptr, reinterpret_cast<LONG_PTR>(this));
                if (!m_Window)
                {
                    const DWORD Error = GetLastError();
                    return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
                }
            }
            for (const MtvHotkeyRegistration &Hotkey : AltTabHotkeys)
                RegisterHotKey(m_Window, Hotkey.Id, Hotkey.Modifiers & ~PrivilegedModifier, Hotkey.VirtualKey);
            m_Registered = true;
            return S_OK;
        }

        VOID
        UnregisterHotKeys()
        {
            if (!m_Registered)
                return;
            if (m_Hotkeys)
            {
                m_Hotkeys->UnrequestPrivilegedHotkeys(m_Cookie);
                m_Cookie = 0;
            }
            else if (m_Window)
            {
                for (const MtvHotkeyRegistration &Hotkey : AltTabHotkeys)
                    UnregisterHotKey(m_Window, Hotkey.Id);
            }
            m_Registered = false;
        }

        /* CMultitaskingViewHotKeyHandler::_OnAltTab */
        HRESULT
        OnAltTab(
            _In_ DWORD Id)
        {
            if (!ShouldShowAltTab())
            {
                UnregisterHotKeys();
                return S_OK;
            }

            rt::ComPtr<ISwitchTargetWindow> Focused;
            if (const HWND Foreground = GetForegroundWindow())
                mtv::CreateSwitchTarget(Foreground, Focused.Put());

            rt::ComPtr<IImmersiveMonitor> Monitor;
            HRESULT Status = m_Monitors->QueryService(nullptr, __uuidof(IImmersiveMonitor), __uuidof(IImmersiveMonitor), Monitor.PutVoid());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<IMultitaskingViewTaskCallback> Task;
            Status = MakeTask(
                [Id, Monitor, Focused](IMultitaskingViewManager *Manager) -> HRESULT {
                    const bool Forward = ((Id - HotkeyAltTab) & ~6u) == 0 && Id != HotkeyReverseOnly;
                    const UINT Direction = Forward ? MtvNavigateNext : MtvNavigatePrevious;
                    rt::ComPtr<IAltTabViewHost> Host;

                    if (SUCCEEDED(Manager->GetMultitaskingView(MtvTypeAltTab, __uuidof(IAltTabViewHost), Host.PutVoid())))
                        return Host->Navigate(Direction);

                    HRESULT Result = Manager->CreateMultitaskingView(MtvTypeAltTab, __uuidof(IAltTabViewHost), Host.PutVoid());
                    if (FAILED(Result))
                        return Result;
                    UINT Flags = (Id == HotkeyCtrlAltTab || Id == HotkeyCtrlAltShiftTab) ? AltTabFlagSticky : 0;
                    if (!Forward)
                        Flags |= AltTabFlagReverse;
                    Result = Host->Show(Monitor.Get(), Flags, Focused.Get());
                    return FAILED(Result) ? Result : S_OK;
                },
                &Task);
            if (FAILED(Status))
                return Status;
            return m_Scheduler->QueueTask(Task.Get(), MtvTaskNeedsForeground);
        }

        static LRESULT
        CALLBACK
        WindowProc(
            _In_ HWND Window,
            _In_ UINT Message,
            _In_ WPARAM WParam,
            _In_ LPARAM LParam)
        {
            auto *Self = reinterpret_cast<HotKeyHandler *>(GetWindowLongPtrW(Window, 0));

            if (Self && Message == WM_HOTKEY)
            {
                Self->OnMessage(Message, WParam, LParam);
                return 0;
            }
            return DefWindowProcW(Window, Message, WParam, LParam);
        }

        DWORD m_Setting = AltTabDefault;
        rt::ComPtr<IImmersiveMonitorManager> m_Monitors;
        rt::ComPtr<IMultitaskingViewTaskScheduler> m_Scheduler;
        rt::ComPtr<IPrivilegedHotkeyOperations> m_Hotkeys;
        DWORD m_Cookie = 0;
        HWND m_Window = nullptr;
        bool m_Registered = false;
    };

    /* CMultitaskingViewManager: the hosts of the view thread, one per kind */
    class MultitaskingViewManager final
        : public ish::Object<MultitaskingViewManager, IMultitaskingViewManager, IMultitaskingViewManagerInternal,
                             IMultitaskingViewDismissCallback, IMultitaskingViewForegroundStaging>
    {
    public:
        HRESULT
        Initialize(
            _In_ IMultitaskingViewVisibilityServiceInternal *Visibility,
            _In_ HWND TaskWindow) noexcept
        {
            m_Visibility = Visibility;
            m_TaskWindow = TaskWindow;
            return m_Staging.Initialize();
        }

        STDMETHODIMP
        CreateMultitaskingView(
            UINT Type,
            REFIID Iid,
            void **View) override
        {
            return CreateHost(Type, nullptr, Iid, View);
        }

        STDMETHODIMP
        CreateMultitaskingViewWithFilter(
            UINT Type,
            IUnknown *Filter,
            REFIID Iid,
            void **View) override
        {
            return CreateHost(Type, Filter, Iid, View);
        }

        /* The first visible host of a matching kind */
        STDMETHODIMP
        GetMultitaskingView(
            UINT Type,
            REFIID Iid,
            void **View) override
        {
            *View = nullptr;
            const size_t Index = FindHost(Type, true);
            if (Index == NoHost)
                return MtvNoHost;
            return m_Hosts[Index]->QueryInterface(Iid, View);
        }

        STDMETHODIMP
        IsMultitaskingViewVisible(
            UINT Type,
            BOOL *Visible) override
        {
            *Visible = FindHost(Type, true) != NoHost;
            return S_OK;
        }

        STDMETHODIMP
        GetSnapAssistTabEnablement(
            BOOL *Enabled,
            BOOL *Available) override
        {
            if (Enabled)
                *Enabled = FALSE;
            if (Available)
                *Available = FALSE;
            return S_OK;
        }

        STDMETHODIMP
        Destroy() override
        {
            while (!m_Hosts.empty())
                m_Hosts.pop_back();
            m_Staging.Destroy();
            return S_OK;
        }

        /* The thumbnail device manager is DComp's, which the Win32 view does without */
        STDMETHODIMP
        GetThumbnailDeviceManager(
            IUnknown **DeviceManager) override
        {
            *DeviceManager = nullptr;
            return IshNotFound;
        }

        STDMETHODIMP
        ViewDismissed(
            IMultitaskingViewHost *Host) override
        {
            UINT Type = 0;
            size_t Index = NoHost;

            Host->GetViewType(&Type);
            if (Type == MtvTypeSnapAssist)
            {
                for (size_t Candidate = 0; Candidate < m_Hosts.size() && Index == NoHost; Candidate++)
                {
                    if ((HostType(m_Hosts[Candidate].Get()) & MtvTypeSnapAssist) && SHIsSameObject(m_Hosts[Candidate].Get(), Host))
                        Index = Candidate;
                }
            }
            else
            {
                Index = FindHost(Type, false);
            }
            if (Index == NoHost)
                return MtvNoHost;
            if (SHIsSameObject(m_Hosts[Index].Get(), Host))
                m_Hosts.erase(m_Hosts.begin() + Index);
            return S_OK;
        }

        STDMETHODIMP
        MoveForegroundForPendingHostDismiss() override
        {
            return m_Staging.SetActive();
        }

    private:
        static constexpr size_t NoHost = static_cast<size_t>(-1);

        static UINT
        HostType(
            _In_ IMultitaskingViewHost *Host)
        {
            UINT Type = 0;
            Host->GetViewType(&Type);
            return Type;
        }

        static bool
        HostVisible(
            _In_ IMultitaskingViewHost *Host)
        {
            BOOL Visible = FALSE;
            Host->IsViewVisible(&Visible);
            return Visible != FALSE;
        }

        size_t
        FindHost(
            _In_ UINT Type,
            _In_ bool VisibleOnly) const
        {
            for (size_t Index = 0; Index < m_Hosts.size(); Index++)
            {
                IMultitaskingViewHost *Host = m_Hosts[Index].Get();
                if (!(HostType(Host) & Type))
                    continue;
                if (!VisibleOnly || HostVisible(Host))
                    return Index;
            }
            return NoHost;
        }

        /* CMultitaskingViewManager::_CreateMTVHost */
        HRESULT
        CreateHost(
            _In_ UINT Type,
            _In_opt_ IUnknown *Filter,
            _In_ REFIID Iid,
            _Outptr_ void **View)
        {
            rt::ComPtr<IMultitaskingViewHost> Host;
            HRESULT Status;

            UNREFERENCED_PARAMETER(Filter);
            *View = nullptr;
            switch (Type)
            {
                case MtvTypeAltTab:
                case MtvTypeAllUp:
                    if (FindHost(Type, false) != NoHost)
                        return MtvHostExists;
                    break;
                case MtvTypeSnapAssist:
                    if (FindHost(Type, true) != NoHost)
                        return MtvHostExists;
                    return E_NOTIMPL;
                case MtvTypeSnapAssistAlt:
                case MtvTypeSnapAssistGuided:
                    return E_NOTIMPL;
                default:
                    return E_INVALIDARG;
            }

            if (Type == MtvTypeAltTab)
                Status = mtv::CreateAltTabHost(this, m_Visibility.Get(), m_TaskWindow, Host.Put());
            else
                Status = mtv::CreateAllUpHost(this, m_Visibility.Get(), m_TaskWindow, Host.Put());
            if (FAILED(Status))
                return Status;
            try
            {
                m_Hosts.push_back(Host);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return Host->QueryInterface(Iid, View);
        }

        rt::ComPtr<IMultitaskingViewVisibilityServiceInternal> m_Visibility;
        HWND m_TaskWindow = nullptr;
        std::vector<rt::ComPtr<IMultitaskingViewHost>> m_Hosts;
        mtv::ForegroundStaging m_Staging;
    };

    class MultitaskingViewProvider;

    struct ThreadStart
    {
        rt::ComPtr<IMultitaskingViewServiceProvider> Provider;
        MultitaskingViewProvider *Owner;
        HANDLE Stop;
        HANDLE Thread;
    };

    /* CMultitaskingViewServiceProvider */
    class MultitaskingViewProvider final
        : public ish::Component<MultitaskingViewProvider, IMultitaskingViewServiceProvider, IMultitaskingViewTaskScheduler,
                                IImmersiveShellHookNotification>
    {
    public:
        HRESULT
        Initialize() noexcept
        {
            HRESULT Status;

            Status = m_Services.Add(SID_MultitaskingViewServiceProvider);
            if (SUCCEEDED(Status))
                Status = m_Services.Add(SID_AllUpView);
            if (SUCCEEDED(Status))
                Status = m_Services.Add(SID_MultitaskingViewVisibilityService);
            if (FAILED(Status))
                return Status;

            m_Visibility.Attach(new (std::nothrow) VisibilityService());
            m_AllUp.Attach(new (std::nothrow) AllUpViewService());
            if (!m_Visibility || !m_AllUp)
                return E_OUTOFMEMORY;
            return m_Staging.Initialize();
        }

        STDMETHODIMP
        SubscribeToServices(
            IServiceProvider *Shell) override
        {
            rt::ComPtr<IImmersiveShellHookService> Hooks;

            if (SUCCEEDED(Shell->QueryService(SID_MonitorService, __uuidof(IImmersiveMonitorManager), m_Monitors.PutVoid())))
                m_AllUp->SetMonitorManager(m_Monitors.Get());
            m_AllUp->Connect(Shell, this);

            if (SUCCEEDED(Shell->QueryService(SID_ShellHookService, __uuidof(IImmersiveShellHookService), Hooks.PutVoid())))
            {
                static const UINT_PTR Codes[] = { HSHELL_WINDOWACTIVATED, HSHELL_RUDEAPPACTIVATED, HSHELL_WINDOWDESTROYED };
                Hooks->Register(Codes, ARRAYSIZE(Codes), this, &m_HookCookie);
            }
            mtv::windows::NoteActivated(GetForegroundWindow());
            return S_OK;
        }

        STDMETHODIMP
        PerformDelayedInitialization() override
        {
            HRESULT Status = StartThread();
            if (FAILED(Status))
                return Status;
            return CreateHotKeyHandler();
        }

        STDMETHODIMP
        UnsubscribeFromServices(
            IServiceProvider *Shell) override
        {
            rt::ComPtr<IImmersiveShellHookService> Hooks;

            if (m_HookCookie && SUCCEEDED(Shell->QueryService(SID_ShellHookService, __uuidof(IImmersiveShellHookService), Hooks.PutVoid())))
                Hooks->Unregister(m_HookCookie);
            m_HookCookie = 0;

            ShutdownChildServices();
            StopThread();
            m_Monitors.Reset();
            return S_OK;
        }

        STDMETHODIMP
        SetManagerReference(
            IMultitaskingViewManager *Manager) override
        {
            std::lock_guard Lock(m_Lock);
            m_Manager = Manager;
            return S_OK;
        }

        STDMETHODIMP
        NotifyRaiseDesktopCompleted() override
        {
            return S_OK;
        }

        /* Hands a task to the view thread, taking the foreground for this process first when asked */
        STDMETHODIMP
        QueueTask(
            IMultitaskingViewTaskCallback *Task,
            UINT Options) override
        {
            std::lock_guard Lock(m_Lock);

            if (!m_Manager)
                return IshNotReady;
            if (Options & (MtvTaskNeedsForeground | MtvTaskForceForeground))
            {
                HRESULT Status = EnsureForegroundRight((Options & MtvTaskForceForeground) != 0);
                if (FAILED(Status))
                    return Status;
            }

            rt::ComPtr<IMultitaskingViewTaskCallback> Work(Task);
            rt::ComPtr<IMultitaskingViewManager> Manager = m_Manager;
            return mtv::PostWork(m_TaskWindow, [Work, Manager] {
                Work->Run(Manager.Get());
            });
        }

        STDMETHODIMP
        OnShellHookMessage(
            WPARAM Code,
            LPARAM Param) override
        {
            const HWND Window = reinterpret_cast<HWND>(Param);

            if (Code == HSHELL_WINDOWDESTROYED)
                mtv::windows::NoteDestroyed(Window);
            else
                mtv::windows::NoteActivated(Window);
            return S_OK;
        }

    protected:
        HRESULT
        OnQueryService(
            _In_ REFGUID Service,
            _In_ REFIID Iid,
            _Outptr_ void **Result) noexcept override
        {
            if (IsEqualGUID(Service, SID_AllUpView))
                return m_AllUp ? m_AllUp->QueryInterface(Iid, Result) : E_NOINTERFACE;
            if (IsEqualGUID(Service, SID_MultitaskingViewVisibilityService))
                return m_Visibility ? m_Visibility->QueryInterface(Iid, Result) : E_NOINTERFACE;
            return S_FALSE;
        }

        HRESULT
        OnShutdown(
            _In_ IProfferService *Proffer) noexcept override
        {
            UNREFERENCED_PARAMETER(Proffer);
            m_Staging.Destroy();
            return S_OK;
        }

    private:
        /* _EnsureForegroundRight */
        HRESULT
        EnsureForegroundRight(
            _In_ bool Force)
        {
            if (Force || !ForegroundIsOurs())
            {
                HRESULT Status = m_Staging.SetActive();
                if (FAILED(Status))
                    return Status;
            }
            DismissContextMenu();
            return S_OK;
        }

        /* _CreateHotKeyHandler: needs the monitors; the privileged hotkey service is optional here */
        HRESULT
        CreateHotKeyHandler()
        {
            rt::ComPtr<IPrivilegedHotkeyOperations> Hotkeys;
            HRESULT Status;

            if (!m_Monitors)
                return IshNotFound;
            QueryService(SID_PrivilegedHotkeyOperations, __uuidof(IPrivilegedHotkeyOperations), Hotkeys.PutVoid());

            m_HotKeys.Attach(new (std::nothrow) HotKeyHandler());
            if (!m_HotKeys)
                return E_OUTOFMEMORY;
            Status = m_HotKeys->Initialize(m_Monitors.Get(), this, Hotkeys.Get());
            if (FAILED(Status))
                m_HotKeys.Reset();
            return Status;
        }

        VOID
        ShutdownChildServices()
        {
            if (m_HotKeys)
            {
                m_HotKeys->Shutdown();
                m_HotKeys.Reset();
            }
            if (m_AllUp)
            {
                m_AllUp->SetMonitorManager(nullptr);
                m_AllUp->Connect(nullptr, nullptr);
            }
            if (m_Visibility)
                m_Visibility->Shutdown();
        }

        /* _StartMTVThread */
        HRESULT
        StartThread()
        {
            m_Stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!m_Stop)
                return HRESULT_FROM_WIN32(GetLastError());

            auto *Start = new (std::nothrow) ThreadStart{ this, this, m_Stop, nullptr };
            if (!Start)
                return E_OUTOFMEMORY;
            if (!SHCreateThread(RunThread, Start, CTF_COINIT_STA, InitThread))
            {
                const DWORD Error = GetLastError();
                delete Start;
                return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
            }
            return S_OK;
        }

        /* _StopMTVThread: the manager is torn down on its own thread, then the loop is told to end */
        VOID
        StopThread()
        {
            HWND TaskWindow;
            HANDLE Thread;
            {
                std::lock_guard Lock(m_Lock);
                TaskWindow = m_TaskWindow;
                Thread = std::exchange(m_Thread, nullptr);
                m_Manager.Reset();
            }
            if (TaskWindow)
                SendMessageW(TaskWindow, MtvDestroyMessage, 0, 0);
            if (m_Stop)
                SetEvent(m_Stop);
            if (Thread)
            {
                WaitForSingleObject(Thread, 5000);
                CloseHandle(Thread);
            }
            if (m_Stop)
            {
                CloseHandle(m_Stop);
                m_Stop = nullptr;
            }
        }

        /* s_InitMTVThread */
        static DWORD
        WINAPI
        InitThread(
            _In_ PVOID Parameter)
        {
            auto *Start = static_cast<ThreadStart *>(Parameter);
            using SetDescription = HRESULT(WINAPI *)(HANDLE, PCWSTR);
            static SetDescription Describe = reinterpret_cast<SetDescription>(
                GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription"));

            if (Describe)
                Describe(GetCurrentThread(), L"MultitaskingView");
            Start->Thread = OpenThread(SYNCHRONIZE, FALSE, GetCurrentThreadId());
            return 0;
        }

        /* s_RunMTVThread: makes the manager, then pumps until told to stop */
        static DWORD
        WINAPI
        RunThread(
            _In_ PVOID Parameter)
        {
            std::unique_ptr<ThreadStart> Start(static_cast<ThreadStart *>(Parameter));
            MultitaskingViewProvider *Owner = Start->Owner;
            const HANDLE Stop = Start->Stop;

            const HWND TaskWindow = SHCreateWorkerWindowW(TaskWindowProc, nullptr, 0, 0, nullptr, 0);
            if (!TaskWindow)
            {
                if (Start->Thread)
                    CloseHandle(Start->Thread);
                return 0;
            }

            rt::ComPtr<IMultitaskingViewVisibilityServiceInternal> Visibility(Owner->m_Visibility.Get());
            auto *Manager = new (std::nothrow) MultitaskingViewManager();
            if (!Manager || FAILED(Manager->Initialize(Visibility.Get(), TaskWindow)))
            {
                if (Manager)
                    Manager->Release();
                DestroyWindow(TaskWindow);
                if (Start->Thread)
                    CloseHandle(Start->Thread);
                return 0;
            }
            SetWindowLongPtrW(TaskWindow, 0, reinterpret_cast<LONG_PTR>(Manager));
            {
                std::lock_guard Lock(Owner->m_Lock);
                Owner->m_TaskWindow = TaskWindow;
                Owner->m_Thread = Start->Thread;
                Start->Thread = nullptr;
            }
            Start->Provider->SetManagerReference(Manager);

            RunMessageLoop(Stop);

            {
                std::lock_guard Lock(Owner->m_Lock);
                Owner->m_TaskWindow = nullptr;
                Owner->m_Manager.Reset();
            }
            SetWindowLongPtrW(TaskWindow, 0, 0);
            DestroyWindow(TaskWindow);
            Manager->Release();
            return 0;
        }

        /* s_RunMessageLoop */
        static VOID
        RunMessageLoop(
            _In_ HANDLE Stop)
        {
            for (;;)
            {
                const DWORD Wait = MsgWaitForMultipleObjectsEx(1, &Stop, INFINITE, QS_ALLINPUT, MWMO_ALERTABLE | MWMO_INPUTAVAILABLE);
                if (Wait == WAIT_OBJECT_0)
                    break;
                if (Wait == WAIT_OBJECT_0 + 1)
                {
                    MSG Message;
                    while (PeekMessageW(&Message, nullptr, 0, 0, PM_REMOVE))
                    {
                        TranslateMessage(&Message);
                        DispatchMessageW(&Message);
                    }
                }
                else if (Wait != WAIT_IO_COMPLETION)
                {
                    break;
                }
            }
        }

        static LRESULT
        CALLBACK
        TaskWindowProc(
            _In_ HWND Window,
            _In_ UINT Message,
            _In_ WPARAM WParam,
            _In_ LPARAM LParam)
        {
            if (Message == MtvWorkMessage)
            {
                std::unique_ptr<std::function<void()>> Work(reinterpret_cast<std::function<void()> *>(LParam));
                if (Work && *Work)
                    (*Work)();
                return 0;
            }
            if (Message == MtvDestroyMessage)
            {
                auto *Manager = reinterpret_cast<MultitaskingViewManager *>(GetWindowLongPtrW(Window, 0));
                if (Manager)
                    Manager->Destroy();
                return 0;
            }
            return DefWindowProcW(Window, Message, WParam, LParam);
        }

        std::mutex m_Lock;
        rt::ComPtr<IMultitaskingViewManager> m_Manager;
        HWND m_TaskWindow = nullptr;
        HANDLE m_Thread = nullptr;
        HANDLE m_Stop = nullptr;
        rt::ComPtr<VisibilityService> m_Visibility;
        rt::ComPtr<AllUpViewService> m_AllUp;
        rt::ComPtr<HotKeyHandler> m_HotKeys;
        rt::ComPtr<IImmersiveMonitorManager> m_Monitors;
        mtv::ForegroundStaging m_Staging;
        DWORD m_HookCookie = 0;
    };
}

HRESULT
mtv::PostWork(
    _In_ HWND TaskWindow,
    _In_ std::function<void()> Work) noexcept
{
    if (!TaskWindow)
        return IshNotReady;

    auto *Item = new (std::nothrow) std::function<void()>(std::move(Work));
    if (!Item)
        return E_OUTOFMEMORY;
    if (!PostMessageW(TaskWindow, MtvWorkMessage, 0, reinterpret_cast<LPARAM>(Item)))
    {
        const DWORD Error = GetLastError();
        delete Item;
        return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
    }
    return S_OK;
}

/* ForegroundStagingWindow::RuntimeClassInitialize */
HRESULT
mtv::ForegroundStaging::Initialize() noexcept
{
    static std::once_flag Registered;

    if (m_Window)
        return S_OK;
    std::call_once(Registered, [] {
        WNDCLASSEXW Class = {};
        Class.cbSize = sizeof(Class);
        Class.lpfnWndProc = StagingWindowProc;
        Class.hInstance = reinterpret_cast<HINSTANCE>(&__ImageBase);
        Class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        Class.cbWndExtra = sizeof(LONG_PTR);
        Class.lpszClassName = L"ForegroundStaging";
        RegisterClassExW(&Class);
    });

    m_Window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | ExStyleNoRedirectionBitmap,
                               L"ForegroundStaging", nullptr, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                               reinterpret_cast<HINSTANCE>(&__ImageBase), nullptr);
    if (!m_Window)
    {
        const DWORD Error = GetLastError();
        return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
    }
    return S_OK;
}

HRESULT
mtv::ForegroundStaging::SetActive() noexcept
{
    if (!m_Window)
        return IshNotReady;
    if (!SetForegroundWindow(m_Window))
        return E_ACCESSDENIED;
    return S_OK;
}

VOID
mtv::ForegroundStaging::Destroy() noexcept
{
    if (m_Window)
    {
        DestroyWindow(m_Window);
        m_Window = nullptr;
    }
}

HRESULT
CreateMultitaskingViewServiceProvider(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept
{
    return ish::CreateInstanceOf<MultitaskingViewProvider>(Iid, Result);
}
