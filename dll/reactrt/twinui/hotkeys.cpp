/*
 * PROJECT:     ReactOS Immersive Shell
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Hotkey notification: the shell's Windows key shortcuts and what each one starts
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "twinui.hpp"
#include <shellapi.h>
#include <shlobj.h>
#include <strsafe.h>

namespace
{
    /* IMMERSIVE_HOT_KEY_ID values the shell acts on */
    enum HotkeyId : INT
    {
        HotkeyShowDesktop = 0,
        HotkeyPeekDesktop = 1,
        HotkeySettings = 5,
        HotkeySettingsAlternate = 6,
        HotkeyAllUpView = 11,
        HotkeyConnect = 12,
        HotkeyScreenshot = 13,
        HotkeyScreenshotAlternate = 14,
        HotkeyDevices = 18,
        HotkeyProjection = 19,
        HotkeyFeedback = 28,
        HotkeyActionCenter = 67,
        HotkeyGlobalBack = 68,
        HotkeySoftLanding = 70,
        HotkeyMagnifierSettings = 77,
        HotkeyNarratorSettings = 78,
        HotkeyQuickAssist = 79,
        HotkeyLanguageCommunity = 80,
        HotkeyColorFiltering = 82,
        HotkeyOnScreenKeyboard = 85
    };

    /* ShowDesktopOptions */
    enum ShowDesktopOption
    {
        ShowDesktopToggle = 0,
        ShowDesktopUnlessDesktopForeground = 1,
        ShowDesktopRestore = 2
    };

    /* ACTIONTYPE of the devices flow */
    constexpr INT DevicesFlowConnect = 3;
    constexpr INT DevicesFlowProject = 8;

    /* IAM_APPLICATION_REALM of the desktop */
    constexpr INT DesktopRealm = 2;

    /* IMMERSIVELAUNCHERDISMISSMETHOD used when the desktop takes over */
    constexpr INT DismissForDesktop = 5;

    /* ZBID_DESKTOP */
    constexpr DWORD DesktopBand = 1;

    /* Tray commands the taskbar answers for showing and restoring the desktop */
    constexpr WPARAM TrayToggleDesktop = 407;
    constexpr WPARAM TrayShowDesktop = 419;

    constexpr UINT NoRepeat = 0x4000;

    constexpr WCHAR SettingsAumid[] = L"windows.immersivecontrolpanel_cw5n1h2txyewy!microsoft.windows.immersivecontrolpanel";
    constexpr WCHAR FeedbackHubAumid[] = L"Microsoft.WindowsFeedbackHub_8wekyb3d8bbwe!App";

    struct __declspec(uuid("67136e8b-6914-43f0-8f25-05619927d22e")) __declspec(novtable) IRealmActivationHistory : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE SetActiveApp(INT Realm) = 0;
    };

    /* What SID_AllUpView answers; the first method toggles the view */
    struct __declspec(uuid("e053969d-e07d-482d-ae3b-17d1f01bf1ad")) __declspec(novtable) IAllUpViewToggle : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Toggle(INT Monitor, INT Source) = 0;
    };

    struct __declspec(uuid("d00fe662-58ee-4068-9eb9-f5bc39972ef4")) __declspec(novtable) IGlobalBack : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE InvokeBack(INT Source) = 0;
    };

    struct __declspec(uuid("8b6ebc6f-30f2-401b-a050-9f0b7f35f35d")) __declspec(novtable) IToastCenterToggle : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Toggle(INT Source) = 0;
    };

    struct __declspec(uuid("984634c4-91f4-4a71-89ca-5baa258a1d7b")) __declspec(novtable) ISoftLandingInvoke : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke() = 0;
    };

    constexpr GUID SID_AllUpView = { 0x3826629a, 0x4771, 0x4c5e, { 0xba, 0x99, 0x28, 0x2d, 0x9a, 0x8c, 0xfb, 0x40 } };
    constexpr GUID SID_BackComponent = { 0xc0837037, 0x71ae, 0x44da, { 0x9c, 0x0a, 0x05, 0xa1, 0x76, 0x09, 0x69, 0x41 } };

    /* CImmersiveSettingsCache::s_SnapPivotModelDefault; those snap hotkeys stay off */
    bool
    SnapPivotModel()
    {
        return false;
    }

    /* ShouldRegisterCharmBar; ReactOS has no charm bar feature */
    bool
    CharmBarEnabled()
    {
        return false;
    }

    /* CheckableHotkeyRegistration */
    struct HotkeyEntry
    {
        ImmersiveHotkeyRegistration Registration;
        bool (*ShouldRegister)();
    };

    /* The hotkey table of twinui 26100, read from the host in table order */
    const HotkeyEntry ShellHotkeys[] = {
        { { 0x4, 5, MOD_WIN | NoRepeat, 'I' }, nullptr },
        { { 0x0, 6, MOD_WIN | NoRepeat, VK_F21 }, nullptr },
        { { 0x0, 13, MOD_WIN | NoRepeat, VK_SNAPSHOT }, nullptr },
        { { 0x0, 14, MOD_WIN | NoRepeat, VK_F15 }, nullptr },
        { { 0x0, 14, MOD_WIN | NoRepeat, VK_F24 }, nullptr },
        { { 0x0, 11, MOD_WIN | NoRepeat, VK_TAB }, nullptr },
        { { 0x0, 72, MOD_WIN | MOD_SHIFT | NoRepeat, VK_RETURN }, nullptr },
        { { 0xC, 15, MOD_WIN | NoRepeat, 'X' }, nullptr },
        { { 0x0, 36, MOD_WIN | MOD_CONTROL | NoRepeat, VK_LEFT }, nullptr },
        { { 0x0, 37, MOD_WIN | MOD_CONTROL | NoRepeat, VK_RIGHT }, nullptr },
        { { 0x0, 109, MOD_WIN | MOD_SHIFT | MOD_CONTROL | NoRepeat, VK_LEFT }, SnapPivotModel },
        { { 0x0, 110, MOD_WIN | MOD_SHIFT | MOD_CONTROL | NoRepeat, VK_RIGHT }, SnapPivotModel },
        { { 0x0, 38, MOD_WIN | MOD_CONTROL | NoRepeat, 'D' }, nullptr },
        { { 0x0, 39, MOD_WIN | MOD_CONTROL | NoRepeat, VK_F4 }, nullptr },
        { { 0x0, 68, MOD_WIN | NoRepeat, VK_BACK }, nullptr },
        { { 0x0, 76, MOD_WIN | MOD_CONTROL | NoRepeat, VK_BACK }, nullptr },
        { { 0xC, 70, MOD_WIN | MOD_SHIFT | NoRepeat, 'A' }, nullptr },
        { { 0x8, 7, MOD_WIN | MOD_SHIFT | NoRepeat, 'C' }, CharmBarEnabled },
        { { 0x8, 16, MOD_WIN | MOD_ALT | NoRepeat, VK_F23 }, nullptr },
        { { 0x8, 17, MOD_WIN | MOD_CONTROL | NoRepeat, VK_F23 }, nullptr },
        { { 0x8, 67, MOD_WIN | MOD_SHIFT | 0x2000 | NoRepeat, 'V' }, nullptr },
        { { 0xC, 28, MOD_WIN | NoRepeat, 'F' }, nullptr },
        { { 0x0, 34, MOD_WIN | 0x200 | 0x2000 | NoRepeat, VK_F20 }, nullptr },
        { { 0x0, 35, MOD_WIN | 0x200 | NoRepeat, VK_F19 }, nullptr },
        { { 0x0, 69, MOD_WIN | 0x200 | NoRepeat, VK_F18 }, nullptr },
        { { 0x0, 89, MOD_WIN | MOD_CONTROL | NoRepeat, VK_F19 }, nullptr },
        { { 0x0, 90, MOD_WIN | MOD_CONTROL | NoRepeat, VK_F20 }, nullptr },
        { { 0xC, 75, MOD_WIN | MOD_SHIFT | NoRepeat, 'W' }, nullptr },
        { { 0x8, 81, MOD_WIN | MOD_CONTROL | NoRepeat, 'V' }, nullptr },
        { { 0x0, 71, MOD_WIN | MOD_CONTROL | NoRepeat, 'E' }, nullptr },
        { { 0xC, 73, MOD_WIN | MOD_ALT, 'D' }, nullptr },
        { { 0xC, 77, MOD_WIN | MOD_CONTROL | NoRepeat, 'M' }, nullptr },
        { { 0xC, 78, MOD_WIN | MOD_CONTROL | NoRepeat, 'N' }, nullptr },
        { { 0xC, 79, MOD_WIN | MOD_CONTROL | NoRepeat, 'Q' }, nullptr },
        { { 0xC, 82, MOD_WIN | MOD_CONTROL | NoRepeat, 'C' }, nullptr },
        { { 0xC, 80, MOD_WIN | MOD_ALT | NoRepeat, 'F' }, nullptr },
        { { 0x4, 84, MOD_WIN | MOD_CONTROL | NoRepeat, 'S' }, nullptr },
        { { 0x4, 85, MOD_WIN | MOD_CONTROL | NoRepeat, 'O' }, nullptr },
    };

    /* The smaller table a Cloud PC booted straight into its session gets */
    const HotkeyEntry BootToCloudHotkeys[] = {
        { { 0x6, 5, MOD_WIN | NoRepeat, 'I' }, nullptr },
        { { 0xA, 12, MOD_WIN | NoRepeat, 'K' }, nullptr },
        { { 0x0, 11, MOD_WIN | NoRepeat, VK_TAB }, nullptr },
        { { 0x2, 76, MOD_WIN | MOD_CONTROL | NoRepeat, VK_BACK }, nullptr },
        { { 0xE, 77, MOD_WIN | MOD_CONTROL | NoRepeat, 'M' }, nullptr },
        { { 0xE, 78, MOD_WIN | MOD_CONTROL | NoRepeat, 'N' }, nullptr },
        { { 0xE, 79, MOD_WIN | MOD_CONTROL | NoRepeat, 'Q' }, nullptr },
        { { 0x6, 85, MOD_WIN | MOD_CONTROL | NoRepeat, 'O' }, nullptr },
    };

    static_assert(ARRAYSIZE(ShellHotkeys) == 38);
    static_assert(ARRAYSIZE(BootToCloudHotkeys) == 8);

    /* PolicyManager CloudDesktop/BootToCloudMode */
    bool
    BootToCloudMode()
    {
        DWORD Value = 0;
        DWORD Size = sizeof(Value);

        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\PolicyManager\\current\\device\\CloudDesktop",
                         L"BootToCloudMode", RRF_RT_REG_DWORD, nullptr, &Value, &Size) != ERROR_SUCCESS)
            return false;
        return Value == 1;
    }

    /* Windows the foreground cannot be mapped to a monitor from */
    bool
    IsAmbiguousForMonitor(
        _In_opt_ HWND Window)
    {
        WCHAR ClassName[260];
        RECT Bounds = {};

        if (!Window || Window == GetShellWindow() || Window == GetDesktopWindow() || !IsWindowVisible(Window))
            return true;
        if (!GetWindowRect(Window, &Bounds) || IsRectEmpty(&Bounds))
            return true;
        if (GetClassNameW(Window, ClassName, ARRAYSIZE(ClassName)) <= 0)
            return true;
        return CompareStringOrdinal(ClassName, -1, L"Shell_TrayWnd", -1, TRUE) == CSTR_EQUAL ||
               CompareStringOrdinal(ClassName, -1, L"Shell_SecondaryTrayWnd", -1, TRUE) == CSTR_EQUAL;
    }

    /* CImmersiveHotkeyNotification */
    class HotkeyNotification final : public ish::Component<HotkeyNotification, IImmersiveWindowMessageNotification>
    {
    public:
        HRESULT
        Initialize() noexcept
        {
            return S_OK;
        }

        /* The monitor manager and launcher are needed; the system mode and application manager are not in ReactOS */
        STDMETHODIMP
        SubscribeToServices(
            IServiceProvider *Shell) override
        {
            HRESULT Status;

            Status = Shell->QueryService(SID_MonitorService, __uuidof(IImmersiveMonitorManager), m_Monitors.PutVoid());
            if (FAILED(Status))
                return Status;
            return Shell->QueryService(SID_LauncherService, __uuidof(IImmersiveLauncher), m_Launcher.PutVoid());
        }

        STDMETHODIMP
        PerformDelayedInitialization() override
        {
            ImmersiveHotkeyRegistration Requested[ARRAYSIZE(ShellHotkeys)];
            rt::ComPtr<IImmersiveWindowMessageService> Messages;
            const HotkeyEntry *Table = ShellHotkeys;
            size_t Count = ARRAYSIZE(ShellHotkeys);
            UINT Used = 0;
            HRESULT Status;

            if (BootToCloudMode())
            {
                Table = BootToCloudHotkeys;
                Count = ARRAYSIZE(BootToCloudHotkeys);
            }
            for (size_t Index = 0; Index < Count; Index++)
            {
                if (!Table[Index].ShouldRegister || Table[Index].ShouldRegister())
                    Requested[Used++] = Table[Index].Registration;
            }
            if (!Used)
                return S_OK;

            Status = ish::QueryServiceOf(m_Site.Value().Get(), SID_WindowMessageService, __uuidof(IImmersiveWindowMessageService), Messages.PutVoid());
            if (FAILED(Status))
                return Status;
            Status = Messages->RequestHotkeys(Used, Requested, static_cast<IImmersiveWindowMessageNotification *>(this), &m_Cookie);
            if (FAILED(Status))
                return Status;
            return S_OK;
        }

        STDMETHODIMP
        UnsubscribeFromServices(
            IServiceProvider *Shell) override
        {
            rt::ComPtr<IImmersiveWindowMessageService> Messages;
            HRESULT Status = S_OK;

            UNREFERENCED_PARAMETER(Shell);
            if (m_Cookie)
            {
                Status = ish::QueryServiceOf(m_Site.Value().Get(), SID_WindowMessageService, __uuidof(IImmersiveWindowMessageService), Messages.PutVoid());
                if (SUCCEEDED(Status))
                {
                    Status = Messages->UnrequestHotkeys(m_Cookie);
                    m_Cookie = 0;
                }
            }
            m_Launcher.Reset();
            m_Monitors.Reset();
            m_LastMonitor.Reset();
            return Status;
        }

        /* WParam carries the hotkey id */
        STDMETHODIMP
        OnMessage(
            UINT Message,
            WPARAM WParam,
            LPARAM LParam) override
        {
            const INT Id = static_cast<INT>(WParam);

            UNREFERENCED_PARAMETER(Message);
            switch (Id)
            {
                case HotkeyShowDesktop:
                    ShowDesktop(LParam ? ShowDesktopToggle : ShowDesktopUnlessDesktopForeground);
                    return S_OK;
                case HotkeyPeekDesktop:
                    ShowDesktop(ShowDesktopRestore);
                    return S_OK;
                case HotkeySettings:
                case HotkeySettingsAlternate:
                    return LaunchApp(SettingsAumid, nullptr);
                case HotkeyAllUpView:
                    return ToggleAllUpView();
                case HotkeyConnect:
                case HotkeyDevices:
                    return InvokeDevicesFlow(DevicesFlowConnect);
                case HotkeyProjection:
                    return InvokeDevicesFlow(DevicesFlowProject);
                case HotkeyFeedback:
                    return LaunchApp(FeedbackHubAumid, nullptr);
                case HotkeyActionCenter:
                    return InvokeActionCenter();
                case HotkeyGlobalBack:
                    return InvokeGlobalBack();
                case HotkeySoftLanding:
                    return InvokeSoftLanding();
                case HotkeyMagnifierSettings:
                    return LaunchApp(SettingsAumid, L"page=SettingsPageEaseOfAccessMagnifier");
                case HotkeyNarratorSettings:
                    return LaunchApp(SettingsAumid, L"page=SettingsPageEaseOfAccessNarrator");
                case HotkeyQuickAssist:
                    ShellExecuteW(nullptr, nullptr, L"ms-quick-assist:", L"", nullptr, SW_SHOW);
                    return S_OK;
                case HotkeyLanguageCommunity:
                    return LaunchApp(FeedbackHubAumid, L"LCT:tabid=9&CID=Hotkey");
                case HotkeyColorFiltering:
                    return ToggleColorFiltering();
                case HotkeyOnScreenKeyboard:
                    return ToggleOnScreenKeyboard();
                default:
                    return S_OK;
            }
        }

    private:
        /*
         * The foreground window's monitor; when it cannot tell, the last monitor a hotkey used while it
         * is still connected, else the primary one.
         */
        HRESULT
        MonitorForHotkey(
            _Outptr_ IImmersiveMonitor **Monitor)
        {
            const HWND Foreground = GetForegroundWindow();
            BOOL Connected = FALSE;
            HRESULT Status;

            *Monitor = nullptr;
            if (!m_Monitors)
                return E_UNEXPECTED;
            if (!IsAmbiguousForMonitor(Foreground))
                Status = m_Monitors->QueryServiceFromWindow(Foreground, __uuidof(IImmersiveMonitor), __uuidof(IImmersiveMonitor), reinterpret_cast<void **>(Monitor));
            else if (m_LastMonitor && SUCCEEDED(m_LastMonitor->IsConnected(&Connected)) && Connected)
                Status = m_LastMonitor->QueryInterface(__uuidof(IImmersiveMonitor), reinterpret_cast<void **>(Monitor));
            else
                Status = m_Monitors->QueryService(nullptr, __uuidof(IImmersiveMonitor), __uuidof(IImmersiveMonitor), reinterpret_cast<void **>(Monitor));
            if (SUCCEEDED(Status))
                m_LastMonitor = *Monitor;
            return Status;
        }

        /* Starts an app from the Apps folder on the hotkey's monitor */
        HRESULT
        LaunchApp(
            _In_ PCWSTR Aumid,
            _In_opt_ PCWSTR Arguments)
        {
            rt::ComPtr<IImmersiveMonitor> Monitor;
            SHELLEXECUTEINFOW Execute = {};
            WCHAR Target[MAX_PATH];
            HMONITOR Handle = nullptr;
            HRESULT Status;

            Status = StringCchPrintfW(Target, ARRAYSIZE(Target), L"shell:AppsFolder\\%s", Aumid);
            if (FAILED(Status))
                return Status;
            Status = MonitorForHotkey(Monitor.Put());
            if (FAILED(Status))
                return Status;

            Execute.cbSize = sizeof(Execute);
            Execute.fMask = SEE_MASK_FLAG_NO_UI;
            Execute.lpFile = Target;
            Execute.lpParameters = Arguments;
            Execute.nShow = SW_SHOWNORMAL;
            if (Arguments)
                Execute.lpVerb = L"open";
            if (SUCCEEDED(Monitor->GetHandle(&Handle)) && Handle)
            {
                Execute.fMask |= SEE_MASK_HMONITOR;
                Execute.hMonitor = Handle;
            }
            if (!ShellExecuteExW(&Execute))
                return HRESULT_FROM_WIN32(GetLastError());
            return S_OK;
        }

        /*
         * Start goes away first. With no immersive application manager the taskbar does the desktop
         * part: it shows the desktop, or toggles back to the windows when the desktop already has focus.
         */
        VOID
        ShowDesktop(
            _In_ ShowDesktopOption Option)
        {
            rt::ComPtr<IRealmActivationHistory> History;
            bool Minimize = Option == ShowDesktopToggle;
            BOOL Visible = FALSE;

            if (Option == ShowDesktopUnlessDesktopForeground)
            {
                const HWND Foreground = GetForegroundWindow();
                DWORD Band = 0;

                if (!Foreground || (GetBand(Foreground, &Band) && Band != DesktopBand))
                    Minimize = true;
            }
            if (m_Launcher && SUCCEEDED(m_Launcher->IsVisible(&Visible)) && Visible)
                m_Launcher->Dismiss(DismissForDesktop);

            const HWND Tray = FindWindowW(L"Shell_TrayWnd", nullptr);
            if (!Tray)
                return;
            ::PostMessageW(Tray, WM_COMMAND, Minimize ? TrayShowDesktop : TrayToggleDesktop, 0);

            if (Minimize &&
                SUCCEEDED(ish::QueryServiceOf(m_Site.Value().Get(), __uuidof(IRealmActivationHistory), __uuidof(IRealmActivationHistory), History.PutVoid())))
            {
                History->SetActiveApp(DesktopRealm);
            }
        }

        static bool
        GetBand(
            _In_ HWND Window,
            _Out_ DWORD *Band)
        {
            using GetBandFunction = BOOL (WINAPI *)(HWND, DWORD *);
            const HMODULE User = GetModuleHandleW(L"user32.dll");
            const auto Get = User ? reinterpret_cast<GetBandFunction>(GetProcAddress(User, "GetWindowBand")) : nullptr;

            *Band = 0;
            return Get && Get(Window, Band);
        }

        HRESULT
        ToggleAllUpView()
        {
            rt::ComPtr<IAllUpViewToggle> View;
            HRESULT Status;

            Status = ish::QueryServiceOf(m_Site.Value().Get(), SID_AllUpView, __uuidof(IAllUpViewToggle), View.PutVoid());
            if (FAILED(Status))
                return Status;
            return View->Toggle(0, 4);
        }

        HRESULT
        InvokeGlobalBack()
        {
            rt::ComPtr<IGlobalBack> Back;
            HRESULT Status;

            Status = ish::QueryServiceOf(m_Site.Value().Get(), SID_BackComponent, __uuidof(IGlobalBack), Back.PutVoid());
            if (FAILED(Status))
                return Status;
            return Back->InvokeBack(1);
        }

        HRESULT
        ExperienceManager(
            _In_ PCWSTR ExperienceId,
            _In_ REFIID Iid,
            _Outptr_ void **Manager)
        {
            rt::ComPtr<IShellExperienceManagerFactory> Factory;
            rt::ComPtr<IInspectable> Created;
            HSTRING_HEADER Header;
            HSTRING Name;
            HRESULT Status;

            *Manager = nullptr;
            Status = ish::QueryServiceOf(m_Site.Value().Get(), SID_ExperienceManagerFactory, __uuidof(IShellExperienceManagerFactory), Factory.PutVoid());
            if (FAILED(Status))
                return Status;
            Status = WindowsCreateStringReference(ExperienceId, static_cast<UINT32>(wcslen(ExperienceId)), &Header, &Name);
            if (FAILED(Status))
                return Status;
            Status = Factory->GetExperienceManager(Name, Created.Put());
            if (FAILED(Status))
                return Status;
            return Created->QueryInterface(Iid, Manager);
        }

        /* A failed toggle is only logged by Windows; the hotkey still counts as handled */
        HRESULT
        InvokeActionCenter()
        {
            rt::ComPtr<IToastCenterToggle> Center;
            const HRESULT Status = ExperienceManager(L"Windows.Internal.ShellExperience.ToastCenter", __uuidof(IToastCenterToggle), Center.PutVoid());

            if (FAILED(Status))
                return Status;
            Center->Toggle(1);
            return S_OK;
        }

        HRESULT
        InvokeSoftLanding()
        {
            rt::ComPtr<ISoftLandingInvoke> Landing;
            const HRESULT Status = ExperienceManager(L"Windows.Internal.ShellExperience.SoftLanding", __uuidof(ISoftLandingInvoke), Landing.PutVoid());

            if (FAILED(Status))
                return Status;
            Landing->Invoke();
            return S_OK;
        }

        /*
         * Policy may turn device discovery off. Windows then starts the DevicesFlow broker, and the
         * action space flow when that fails; ReactOS has neither, so the request fails after the checks.
         */
        HRESULT
        InvokeDevicesFlow(
            _In_ INT Kind)
        {
            DWORD Allowed = 1;
            DWORD Active = 1;
            DWORD Size = sizeof(Allowed);

            UNREFERENCED_PARAMETER(Kind);
            if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\PolicyManager\\current\\device\\Experience",
                             L"AllowDeviceDiscovery", RRF_RT_REG_DWORD, nullptr, &Allowed, &Size) == ERROR_SUCCESS && !Allowed)
                return HRESULT_FROM_WIN32(ERROR_ACCESS_DISABLED_BY_POLICY);

            Size = sizeof(Active);
            if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\ImmersiveShell\\DevicesFlow",
                             L"IsActive", RRF_RT_REG_DWORD, nullptr, &Active, &Size) == ERROR_SUCCESS && !Active)
                return E_FAIL;
            return REGDB_E_CLASSNOTREG;
        }

        /* Only when the user turned the shortcut on; it flips the filter and lets the AT broker apply it */
        HRESULT
        ToggleColorFiltering()
        {
            static constexpr WCHAR Key[] = L"Software\\Microsoft\\ColorFiltering";
            WCHAR Parameters[64] = L"/colorfiltershortcut";
            WCHAR Broker[MAX_PATH];
            DWORD Enabled = 0;
            DWORD Active = 0;
            DWORD Size = sizeof(Enabled);
            HRESULT Status;

            if (RegGetValueW(HKEY_CURRENT_USER, Key, L"HotkeyEnabled", RRF_RT_REG_DWORD, nullptr, &Enabled, &Size) != ERROR_SUCCESS)
            {
                Enabled = 0;
                Status = SetUserValue(Key, L"HotkeyEnabled", 0);
                if (FAILED(Status))
                    return Status;
            }
            if (!Enabled)
                return S_OK;

            Size = sizeof(Active);
            if (RegGetValueW(HKEY_CURRENT_USER, Key, L"Active", RRF_RT_REG_DWORD, nullptr, &Active, &Size) == ERROR_SUCCESS)
            {
                Active = !Active;
                Status = SetUserValue(Key, L"Active", Active);
                if (FAILED(Status))
                    return Status;
                if (!Active)
                    StringCchCatW(Parameters, ARRAYSIZE(Parameters), L" /resettransferkeys");
            }
            else
            {
                Status = SetUserValue(Key, L"Active", 1);
                if (FAILED(Status))
                    return Status;
            }

            Status = SHGetFolderPathW(nullptr, CSIDL_SYSTEM, nullptr, SHGFP_TYPE_CURRENT, Broker);
            if (FAILED(Status))
                return Status;
            StringCchCatW(Broker, ARRAYSIZE(Broker), L"\\atbroker.exe");
            ShellExecuteW(nullptr, nullptr, Broker, Parameters, nullptr, SW_SHOWNORMAL);
            return S_OK;
        }

        static HRESULT
        SetUserValue(
            _In_ PCWSTR Key,
            _In_ PCWSTR Name,
            _In_ DWORD Value)
        {
            const LSTATUS Error = RegSetKeyValueW(HKEY_CURRENT_USER, Key, Name, REG_DWORD, &Value, sizeof(Value));
            return HRESULT_FROM_WIN32(Error);
        }

        static HRESULT
        ToggleOnScreenKeyboard()
        {
            WCHAR System[MAX_PATH];
            WCHAR Keyboard[MAX_PATH];
            HRESULT Status;

            Status = SHGetFolderPathW(nullptr, CSIDL_SYSTEM, nullptr, SHGFP_TYPE_CURRENT, System);
            if (FAILED(Status))
                return Status;
            Status = StringCchPrintfW(Keyboard, ARRAYSIZE(Keyboard), L"%s\\osk.exe", System);
            if (FAILED(Status))
                return Status;
            ShellExecuteW(nullptr, nullptr, Keyboard, L"/hardwarebuttonlaunch", nullptr, SW_SHOW);
            return S_OK;
        }

        rt::ComPtr<IImmersiveMonitorManager> m_Monitors;
        rt::ComPtr<IImmersiveLauncher> m_Launcher;
        rt::ComPtr<IImmersiveMonitor> m_LastMonitor;
        DWORD m_Cookie = 0;
    };
}

HRESULT
CreateHotkeyNotification(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept
{
    return ish::CreateInstanceOf<HotkeyNotification>(Iid, Result);
}
