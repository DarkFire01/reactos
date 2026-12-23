/*
 * PROJECT:     ReactOS Immersive Shell
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Experience managers twinui makes itself, each over one single-view experience
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "twinui.hpp"
#include <singleview.hpp>
#include <string>

/* A WNF state name is passed the same way as a 64-bit value on both x86 and x64 */
typedef LONG (NTAPI *WnfChangeRoutine)(ULONGLONG StateName, ULONG ChangeStamp, PVOID TypeId, PVOID Context, const VOID *Buffer, ULONG Length);

extern "C"
NTSYSAPI
LONG
NTAPI
RtlSubscribeWnfStateChangeNotification(
    _Outptr_ PVOID *Subscription,
    _In_ ULONGLONG StateName,
    _In_ ULONG ChangeStamp,
    _In_ WnfChangeRoutine Callback,
    _In_opt_ PVOID Context,
    _In_opt_ const VOID *TypeId,
    _In_opt_ ULONG SerializationGroup);

extern "C"
NTSYSAPI
LONG
NTAPI
RtlUnsubscribeWnfNotificationWaitForCompletion(
    _In_ PVOID Subscription);

namespace
{
    namespace wf = ABI::Windows::Foundation;

    constexpr WCHAR ShellExperienceHostAumid[] = L"Microsoft.Windows.ShellExperienceHost_cw5n1h2txyewy!App";

    /* ZBID_IMMERSIVE_BACKGROUND, where the host experience lives */
    constexpr DWORD ImmersiveBackgroundBand = 12;

    /* Windows.Internal.Shell.Experience.IHostExperienceManager */
    struct __declspec(uuid("2410129c-64a0-4b85-9e61-12caec38d6ef")) __declspec(novtable) IHostExperienceManager : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE AllowSuspension(boolean Allow) = 0;
    };

    /* Windows.Internal.Shell.Experience.IExperienceManagerPriorityManipulator */
    struct __declspec(uuid("fdae1e57-9570-4461-bab5-532c0f899149")) __declspec(novtable) IExperienceManagerPriorityManipulator : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE BoostPriority() = 0;
        virtual HRESULT STDMETHODCALLTYPE UnboostPriority() = 0;
    };

    /* Windows.Internal.Shell.Experience.ITestExperienceManager */
    struct __declspec(uuid("cc0fb627-2cf4-4040-a314-335ca155b411")) __declspec(novtable) ITestExperienceManager : IInspectable
    {
    };

    /* Windows.Internal.Shell.Experience.ITrayClockFlyoutExperienceManager */
    struct __declspec(uuid("b1604325-6b59-427b-bf1b-80a2db02d3d8")) __declspec(novtable) ITrayClockFlyoutExperienceManager : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE ShowFlyout(wf::Rect Anchor) = 0;
        virtual HRESULT STDMETHODCALLTYPE HideFlyout() = 0;
        virtual HRESULT STDMETHODCALLTYPE IsVisible(boolean *Visible) = 0;
    };

    /* Windows.Internal.Shell.Experience.ITrayMtcUvcFlyoutExperienceManager */
    struct __declspec(uuid("7154c95d-c519-49bd-a97e-645bbfabe111")) __declspec(novtable) ITrayMtcUvcFlyoutExperienceManager : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE ShowFlyout(wf::Rect Anchor) = 0;
    };

    /* Windows.Internal.Shell.Experience.IDeviceDiscoveryExperienceManager */
    struct __declspec(uuid("4f8c32e2-f707-4d00-ad96-edffd27b6b73")) __declspec(novtable) IDeviceDiscoveryExperienceManager : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE ShowFlyout() = 0;
        virtual HRESULT STDMETHODCALLTYPE HideFlyout() = 0;
        virtual HRESULT STDMETHODCALLTYPE SetFlyoutTitle(HSTRING Title) = 0;
    };

    /* What every typed event handler looks like at the ABI */
    struct __declspec(novtable) ITypedHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable *Sender, IInspectable *Args) = 0;
    };

    /* Windows.Internal.Shell.Experience.IDevicePickerExperienceManager */
    struct __declspec(uuid("af056671-a2c2-431f-9e6e-feced34ce6a9")) __declspec(novtable) IDevicePickerExperienceManager : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Initialize(GUID Session, DWORD Flags, UINT64 Owner) = 0;
        virtual HRESULT STDMETHODCALLTYPE ShowFlyout() = 0;
        virtual HRESULT STDMETHODCALLTYPE HideFlyout() = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Dismissed(ITypedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Dismissed(EventRegistrationToken Token) = 0;
    };

    /* Windows.Internal.Shell.Experience.ITrayBatteryFlyoutExperienceManager */
    struct __declspec(uuid("0a73aedc-1c68-410d-8d53-63af80951e8f")) __declspec(novtable) ITrayBatteryFlyoutExperienceManager : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE ShowFlyout(wf::Rect Anchor) = 0;
        virtual HRESULT STDMETHODCALLTYPE HideFlyout() = 0;
    };

    /* Windows.Internal.Shell.Experience.ISoftLandingExperienceManager */
    struct __declspec(uuid("984634c4-91f4-4a71-89ca-5baa258a1d7b")) __declspec(novtable) ISoftLandingExperienceManager : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE FocusHotkeyInvoked() = 0;
    };

    /* Windows.Internal.Shell.Experience.PenWorkspaceVerb */
    enum class PenWorkspaceVerb : INT32
    {
        Home = 0,
        Remember = 1,
        Create = 2,
        Capture = 3
    };

    /* Windows.Internal.Shell.Experience.IPenWorkspaceExperienceManager */
    struct __declspec(uuid("6a9391e9-c8c9-4a1b-b31f-1f6f529ca573")) __declspec(novtable) IPenWorkspaceExperienceManager : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE LaunchOrTogglePenWorkspace(PenWorkspaceVerb Verb) = 0;
        virtual HRESULT STDMETHODCALLTYPE LaunchOrTogglePenWorkspaceHome(boolean Home) = 0;
        virtual HRESULT STDMETHODCALLTYPE LaunchOrTogglePenWorkspaceFromPoint(PenWorkspaceVerb Verb, wf::Point Origin) = 0;
        virtual HRESULT STDMETHODCALLTYPE BringToForeground() = 0;
        virtual HRESULT STDMETHODCALLTYPE ClosePenWorkspace() = 0;
    };

    /*
     * Windows.Internal.Shell.Experience.ISharePickerExperienceManager. The sharing operation and the
     * callbacks are taken as plain inspectables, ReactOS has neither interface.
     */
    struct __declspec(uuid("0a57aff4-7ba4-49bf-88f0-b60d42d40a78")) __declspec(novtable) ISharePickerExperienceManager : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Show(IInspectable *Operation, IInspectable *Callbacks, HSTRING Context) = 0;
        virtual HRESULT STDMETHODCALLTYPE ShowErrorMessage(UINT64 Window) = 0;
        virtual HRESULT STDMETHODCALLTYPE Hide() = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HostAppPackageFamilyName(HSTRING *Name) = 0;
    };

    /*
     * Windows.Internal.Shell.Experience.IInputDialExperienceManager. Handlers, icons and the default
     * item list are parameterized types at the ABI and are taken as plain pointers here.
     */
    struct __declspec(uuid("599db028-e1d3-433d-9f90-32468634d59e")) __declspec(novtable) IInputDialExperienceManager : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE StartDeviceListener() = 0;
        virtual HRESULT STDMETHODCALLTYPE Register(UINT64 Window, UINT64 Controller, IUnknown *Handler, UINT *Section, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE Unregister(UINT64 Window, UINT Section, EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE AddCustomMenuItemWithKnownIcon(UINT64 Window, UINT Section, UINT Item, HSTRING Name, UINT Icon, UINT Flags) = 0;
        virtual HRESULT STDMETHODCALLTYPE AddCustomMenuItemWithIcon(UINT64 Window, UINT Section, UINT Item, HSTRING Name, UINT Flags, IInspectable *Icon) = 0;
        virtual HRESULT STDMETHODCALLTYPE AddCustomMenuItemWithGlyph(UINT64 Window, UINT Section, UINT Item, HSTRING Name, HSTRING Glyph, HSTRING Font,
                                                                     HSTRING FontUri, UINT Flags) = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveCustomMenuItem(UINT64 Window, UINT Section, UINT Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE ClearCustomItems(UINT64 Window, UINT Section) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetDefaultMenuItems(UINT64 Window, IInspectable *Kinds) = 0;
        virtual HRESULT STDMETHODCALLTYPE SelectDefaultMenuItem(UINT64 Window, INT32 Kind, boolean *Selected) = 0;
        virtual HRESULT STDMETHODCALLTYPE SelectPreviouslyActiveMenuItem(UINT64 Window, boolean *Selected) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetSelectedMenuItem(UINT64 Window, UINT Section, UINT Item, boolean *Selected) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetSelectedMenuItem(UINT64 Window, UINT *Section, UINT *Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE InvokeDispatched(UINT64 Window) = 0;
        virtual HRESULT STDMETHODCALLTYPE ResetDefaultMenuItems(UINT64 Window) = 0;
        virtual HRESULT STDMETHODCALLTYPE SuppressMenu(UINT64 Window, boolean Suppress, UINT64 Reserved) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetApplicationController(UINT64 Window, boolean Enable, UINT64 Controller, boolean Exclusive) = 0;
    };

    /* WNF_SHEL_LOGON_COMPLETE */
    constexpr ULONGLONG ShellLogonCompleteState = 0x0D83063EA3BC1875ULL;

    /* WNF_SHEL_SOFTLANDING_PUBLISHED */
    constexpr ULONGLONG SoftLandingPublishedState = 0x0D83063EA3BD0835ULL;

    /*
     * Base of the managers: owns the experience, answers IClosable, and closes the experience when the
     * last reference goes so the dispatcher stops reporting to it.
     */
    template <class Derived, class... Interfaces>
    class InternalExperience : public rt::Object<Derived, Interfaces..., wf::IClosable>, public ish::SingleViewOwner
    {
    public:
        STDMETHODIMP
        Close() override
        {
            rt::ComPtr<ish::SingleViewExperience> Experience;
            {
                std::lock_guard Lock(m_Lock);
                Experience = std::move(m_Experience);
            }
            if (Experience)
                Experience->Close();
            return S_OK;
        }

        VOID
        FinalRelease() noexcept
        {
            Close();
        }

    protected:
        HRESULT
        StartExperience(
            _In_ IServiceProvider *Shell,
            _In_ PCWSTR Aumid,
            _In_ PCWSTR ExperienceId,
            _In_ DWORD Band = 0) noexcept
        {
            rt::ComPtr<ish::SingleViewExperience> Created;
            HRESULT Status;

            Status = ish::CreateSingleViewExperience(this, static_cast<Derived *>(this)->Identity(), Shell, Aumid, ExperienceId, 0, Created.Put());
            if (FAILED(Status))
                return Status;
            if (Band)
                Created->SetWindowBand(Band);
            std::lock_guard Lock(m_Lock);
            m_Experience = std::move(Created);
            return S_OK;
        }

        rt::ComPtr<ish::SingleViewExperience>
        Experience() noexcept
        {
            std::lock_guard Lock(m_Lock);
            return m_Experience;
        }

        HRESULT
        ShowExperience(
            _In_ DWORD Options = 0) noexcept
        {
            rt::ComPtr<ish::SingleViewExperience> Current = Experience();
            if (!Current)
                return RO_E_CLOSED;
            return Current->Show(Options);
        }

        HRESULT
        HideExperience(
            _In_ DWORD Options = 0) noexcept
        {
            rt::ComPtr<ish::SingleViewExperience> Current = Experience();
            if (!Current)
                return RO_E_CLOSED;
            return Current->Hide(Options);
        }

    private:
        std::mutex m_Lock;
        rt::ComPtr<ish::SingleViewExperience> m_Experience;
    };

    /* CHostExperienceManager: the ShellExperienceHost process, kept in the immersive background band */
    class HostExperienceManager final
        : public InternalExperience<HostExperienceManager, IHostExperienceManager, IExperienceManagerPriorityManipulator, IImmersiveWindowMessageNotification>
    {
    public:
        static constexpr std::wstring_view
        ClassName() noexcept
        {
            return L"Windows.Internal.Shell.Experience.HostExperienceManager";
        }

        HRESULT
        Initialize(
            _In_ IServiceProvider *Shell) noexcept
        {
            HRESULT Status;

            Status = StartExperience(Shell, ShellExperienceHostAumid, L"Windows.Internal.ShellExperience.Host", ImmersiveBackgroundBand);
            if (FAILED(Status))
                return Status;
            Status = Shell->QueryService(SID_WindowMessageService, __uuidof(IImmersiveWindowMessageService), m_Messages.PutVoid());
            if (FAILED(Status))
                return Status;

            m_StartReady = RegisterWindowMessageW(L"HostExperienceManager.StartReadyMessage");
            if (!m_StartReady)
                return HRESULT_FROM_WIN32(GetLastError());
            Status = m_Messages->Register(m_StartReady, static_cast<IImmersiveWindowMessageNotification *>(this), &m_StartReadyCookie);
            if (FAILED(Status))
                return Status;

            m_ResetTimeout = RegisterWindowMessageW(L"HostExperienceManager.ResetActivationTimeoutPolicyMessage");
            if (!m_ResetTimeout)
                return HRESULT_FROM_WIN32(GetLastError());
            return m_Messages->Register(m_ResetTimeout, static_cast<IImmersiveWindowMessageNotification *>(this), &m_ResetTimeoutCookie);
        }

        STDMETHODIMP
        Close() override
        {
            if (m_Messages)
            {
                if (m_StartReadyCookie)
                    m_Messages->Unregister(m_StartReadyCookie);
                if (m_ResetTimeoutCookie)
                    m_Messages->Unregister(m_ResetTimeoutCookie);
                m_StartReadyCookie = 0;
                m_ResetTimeoutCookie = 0;
                m_Messages.Reset();
            }
            return InternalExperience::Close();
        }

        STDMETHODIMP
        AllowSuspension(
            boolean Allow) override
        {
            m_AllowSuspension = Allow != FALSE;
            return S_OK;
        }

        /* ReactOS has no process lifetime manager to raise or lower the host's priority with */
        STDMETHODIMP BoostPriority() override { return S_OK; }
        STDMETHODIMP UnboostPriority() override { return S_OK; }

        STDMETHODIMP
        OnMessage(
            UINT Message,
            WPARAM WParam,
            LPARAM LParam) override
        {
            UNREFERENCED_PARAMETER(Message);
            UNREFERENCED_PARAMETER(WParam);
            UNREFERENCED_PARAMETER(LParam);
            return S_OK;
        }

    private:
        rt::ComPtr<IImmersiveWindowMessageService> m_Messages;
        UINT m_StartReady = 0;
        UINT m_ResetTimeout = 0;
        DWORD m_StartReadyCookie = 0;
        DWORD m_ResetTimeoutCookie = 0;
        bool m_AllowSuspension = true;
    };

    /* CTestExperienceManager: an experience with nothing on top, for tests of the core */
    class TestExperienceManager final : public InternalExperience<TestExperienceManager, ITestExperienceManager>
    {
    public:
        static constexpr std::wstring_view
        ClassName() noexcept
        {
            return L"Windows.Internal.Shell.Experience.TestExperienceManager";
        }

        HRESULT
        Initialize(
            _In_ IServiceProvider *Shell) noexcept
        {
            return StartExperience(Shell, ShellExperienceHostAumid, L"Windows.Internal.ShellExperience.Test");
        }
    };

    /*
     * CBaseTrayFlyoutExperienceManager: a flyout anchored to a tray button. It opens above the anchor,
     * right aligned to it, and is kept inside the work area of the anchor's monitor.
     */
    template <class Derived, class... Interfaces>
    class TrayFlyoutExperience : public InternalExperience<Derived, Interfaces...>
    {
    public:
        HRESULT
        OnViewUncloaking(
            _In_ ish::SingleViewExperience *Experience) override
        {
            RECT Window = {};
            RECT Work;
            MONITORINFO Info = {};
            wf::Rect Anchor;

            {
                std::lock_guard Lock(m_AnchorLock);
                Anchor = m_Anchor;
            }
            const HWND Target = Experience->Window();
            if (!Target || !GetWindowRect(Target, &Window))
                return S_OK;

            const POINT Corner = { static_cast<LONG>(Anchor.X + Anchor.Width), static_cast<LONG>(Anchor.Y) };
            Info.cbSize = sizeof(Info);
            if (!GetMonitorInfoW(MonitorFromPoint(Corner, MONITOR_DEFAULTTOPRIMARY), &Info))
                return S_OK;
            Work = Info.rcWork;

            const LONG Width = Window.right - Window.left;
            const LONG Height = Window.bottom - Window.top;
            const LONG Left = std::clamp(Corner.x - Width, Work.left, std::max(Work.left, Work.right - Width));
            const LONG Top = std::clamp(Corner.y - Height, Work.top, std::max(Work.top, Work.bottom - Height));
            const RECT Bounds = { Left, Top, Left + Width, Top + Height };
            {
                std::lock_guard Lock(m_AnchorLock);
                m_Placed = Bounds;
            }
            return Experience->SetPosition(&Bounds);
        }

    protected:
        /* Where the flyout was last placed, empty before the first show */
        RECT
        Placed() noexcept
        {
            std::lock_guard Lock(m_AnchorLock);
            return m_Placed;
        }

        HRESULT
        ShowAt(
            _In_ const wf::Rect &Anchor) noexcept
        {
            {
                std::lock_guard Lock(m_AnchorLock);
                m_Anchor = Anchor;
            }
            return this->ShowExperience();
        }

        bool
        Visible() noexcept
        {
            rt::ComPtr<ish::SingleViewExperience> Current = this->Experience();
            return Current && Current->CurrentState() == ish::SingleViewExperience::State::Shown;
        }

    private:
        std::mutex m_AnchorLock;
        wf::Rect m_Anchor = {};
        RECT m_Placed = {};
    };

    class TrayClockFlyoutExperienceManager final
        : public TrayFlyoutExperience<TrayClockFlyoutExperienceManager, ITrayClockFlyoutExperienceManager>
    {
    public:
        static constexpr std::wstring_view
        ClassName() noexcept
        {
            return L"Windows.Internal.Shell.Experience.TrayClockFlyoutExperienceManager";
        }

        HRESULT
        Initialize(
            _In_ IServiceProvider *Shell) noexcept
        {
            return StartExperience(Shell, ShellExperienceHostAumid, L"Windows.Internal.ShellExperience.TrayClockFlyout");
        }

        STDMETHODIMP
        ShowFlyout(
            wf::Rect Anchor) override
        {
            return ShowAt(Anchor);
        }

        STDMETHODIMP
        HideFlyout() override
        {
            return HideExperience();
        }

        STDMETHODIMP
        IsVisible(
            boolean *Shown) override
        {
            if (!Shown)
                return E_POINTER;
            *Shown = Visible();
            return S_OK;
        }
    };

    class TrayMtcUvcFlyoutExperienceManager final
        : public TrayFlyoutExperience<TrayMtcUvcFlyoutExperienceManager, ITrayMtcUvcFlyoutExperienceManager>
    {
    public:
        static constexpr std::wstring_view
        ClassName() noexcept
        {
            return L"Windows.Internal.Shell.Experience.TrayMtcUvcFlyoutExperienceManager";
        }

        HRESULT
        Initialize(
            _In_ IServiceProvider *Shell) noexcept
        {
            return StartExperience(Shell, ShellExperienceHostAumid, L"Windows.Internal.ShellExperience.MtcUvc");
        }

        STDMETHODIMP
        ShowFlyout(
            wf::Rect Anchor) override
        {
            return ShowAt(Anchor);
        }
    };

    /* CDevicesFlowExperienceManager: the device discovery and display topology flyouts */
    class DevicesFlowExperienceManager final
        : public InternalExperience<DevicesFlowExperienceManager, IDeviceDiscoveryExperienceManager, IImmersiveMonitorNotification>
    {
    public:
        static constexpr std::wstring_view
        ClassName() noexcept
        {
            return L"Windows.Internal.Shell.Experience.DevicesFlowExperienceManager";
        }

        ~DevicesFlowExperienceManager()
        {
            WindowsDeleteString(m_Title);
        }

        HRESULT
        Initialize(
            _In_ IServiceProvider *Shell,
            _In_ PCWSTR ExperienceId) noexcept
        {
            HRESULT Status;

            Status = Shell->QueryService(SID_MonitorService, __uuidof(IImmersiveMonitorNotificationService), m_Monitors.PutVoid());
            if (SUCCEEDED(Status))
                Status = m_Monitors->Register(static_cast<IImmersiveMonitorNotification *>(this), &m_MonitorCookie);
            if (FAILED(Status))
                return Status;
            return StartExperience(Shell, ShellExperienceHostAumid, ExperienceId);
        }

        STDMETHODIMP
        Close() override
        {
            if (m_Monitors && m_MonitorCookie)
                m_Monitors->Unregister(m_MonitorCookie);
            m_MonitorCookie = 0;
            m_Monitors.Reset();
            return InternalExperience::Close();
        }

        STDMETHODIMP ShowFlyout() override { return ShowExperience(); }
        STDMETHODIMP HideFlyout() override { return HideExperience(); }

        STDMETHODIMP
        SetFlyoutTitle(
            HSTRING Title) override
        {
            HSTRING Copy = nullptr;
            const HRESULT Status = WindowsDuplicateString(Title, &Copy);
            if (FAILED(Status))
                return Status;
            std::lock_guard Lock(m_TitleLock);
            WindowsDeleteString(m_Title);
            m_Title = Copy;
            return S_OK;
        }

        STDMETHODIMP
        MonitorAdded(
            IImmersiveMonitor *Monitor) override
        {
            UNREFERENCED_PARAMETER(Monitor);
            return S_OK;
        }

        /* A display change takes the flyout down, as the topology it shows is stale */
        STDMETHODIMP
        DisplaySettingsChange(
            IImmersiveMonitor *Monitor,
            DWORD Flags) override
        {
            UNREFERENCED_PARAMETER(Monitor);
            if (Flags & (MonitorChangeRect | MonitorChangeConnection))
                HideExperience();
            return S_OK;
        }

    private:
        rt::ComPtr<IImmersiveMonitorNotificationService> m_Monitors;
        DWORD m_MonitorCookie = 0;
        std::mutex m_TitleLock;
        HSTRING m_Title = nullptr;
    };

    /* CDevicePickerExperienceManager: dismissal is reported to the handlers when the view hides */
    class DevicePickerExperienceManager final : public InternalExperience<DevicePickerExperienceManager, IDevicePickerExperienceManager>
    {
    public:
        static constexpr std::wstring_view
        ClassName() noexcept
        {
            return L"Windows.Internal.Shell.Experience.DevicePickerExperienceManager";
        }

        HRESULT
        Initialize(
            _In_ IServiceProvider *Shell) noexcept
        {
            return StartExperience(Shell, ShellExperienceHostAumid, L"Windows.Internal.ShellExperience.DevicePicker");
        }

        STDMETHODIMP
        Initialize(
            GUID Session,
            DWORD Flags,
            UINT64 Owner) override
        {
            std::lock_guard Lock(m_Lock);
            m_Session = Session;
            m_Flags = Flags;
            m_OwnerWindow = Owner;
            return S_OK;
        }

        STDMETHODIMP ShowFlyout() override { return ShowExperience(); }
        STDMETHODIMP HideFlyout() override { return HideExperience(); }

        STDMETHODIMP
        add_Dismissed(
            ITypedHandler *Handler,
            EventRegistrationToken *Token) override
        {
            if (!Handler || !Token)
                return E_POINTER;
            std::lock_guard Lock(m_Lock);
            try
            {
                m_Handlers.push_back({ ++m_LastToken, Handler });
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            Token->value = m_LastToken;
            return S_OK;
        }

        STDMETHODIMP
        remove_Dismissed(
            EventRegistrationToken Token) override
        {
            std::lock_guard Lock(m_Lock);
            auto Item = std::find_if(m_Handlers.begin(), m_Handlers.end(), [&Token](const Handler &Each) { return Each.Token == Token.value; });
            if (Item != m_Handlers.end())
                m_Handlers.erase(Item);
            return S_OK;
        }

        HRESULT
        OnViewHidden(
            _In_ ish::SingleViewExperience *Experience) override
        {
            std::vector<Handler> Snapshot;

            UNREFERENCED_PARAMETER(Experience);
            {
                std::lock_guard Lock(m_Lock);
                Snapshot = m_Handlers;
            }
            for (const Handler &Item : Snapshot)
                Item.Target->Invoke(Identity(), nullptr);
            return S_OK;
        }

    private:
        struct Handler
        {
            INT64 Token;
            rt::ComPtr<ITypedHandler> Target;
        };

        std::mutex m_Lock;
        std::vector<Handler> m_Handlers;
        INT64 m_LastToken = 0;
        GUID m_Session = {};
        DWORD m_Flags = 0;
        UINT64 m_OwnerWindow = 0;
    };

    /*
     * CTrayBatteryFlyoutExperienceManager. When the view changes size it grows from the corner it was
     * placed at, so the flyout stays against the taskbar.
     */
    class TrayBatteryFlyoutExperienceManager final
        : public TrayFlyoutExperience<TrayBatteryFlyoutExperienceManager, ITrayBatteryFlyoutExperienceManager>
    {
    public:
        static constexpr std::wstring_view
        ClassName() noexcept
        {
            return L"Windows.Internal.Shell.Experience.TrayBatteryFlyoutExperienceManager";
        }

        /* Windows also keeps this flyout above the docked touch keyboard; ReactOS has no such keyboard */
        HRESULT
        Initialize(
            _In_ IServiceProvider *Shell) noexcept
        {
            return StartExperience(Shell, ShellExperienceHostAumid, L"Windows.Internal.ShellExperience.TrayBatteryFlyout");
        }

        STDMETHODIMP
        ShowFlyout(
            wf::Rect Anchor) override
        {
            return ShowAt(Anchor);
        }

        STDMETHODIMP
        HideFlyout() override
        {
            return HideExperience();
        }

        HRESULT
        OnViewPropertiesChanging(
            _In_ ish::SingleViewExperience *Experience) override
        {
            RECT Window;

            const HWND Target = Experience->Window();
            if (!Target || !GetWindowRect(Target, &Window))
                return HRESULT_FROM_WIN32(GetLastError());

            RECT Corner = Placed();
            if (IsRectEmpty(&Corner))
                Corner = Window;
            const RECT Bounds = { Corner.right - (Window.right - Window.left), Corner.bottom - (Window.bottom - Window.top), Corner.right, Corner.bottom };
            if (EqualRect(&Bounds, &Window))
                return S_OK;
            return Experience->SetPosition(&Bounds);
        }
    };

    /*
     * CSoftLandingExperienceManager. Nothing shows until the shell reports logon complete; after that
     * each published soft landing notification shows the view, cloaked, for the app to reveal. WNF
     * callbacks arrive on a pool thread and are moved to the shell thread as targeted messages.
     */
    class SoftLandingExperienceManager final
        : public InternalExperience<SoftLandingExperienceManager, ISoftLandingExperienceManager, IImmersiveWindowMessageNotification>
    {
    public:
        static constexpr std::wstring_view
        ClassName() noexcept
        {
            return L"Windows.Internal.Shell.Experience.SoftLandingExperienceManager";
        }

        HRESULT
        Initialize(
            _In_ IServiceProvider *Shell) noexcept
        {
            HRESULT Status;

            Status = StartExperience(Shell, ShellExperienceHostAumid, L"Windows.Internal.ShellExperience.SoftLanding");
            if (FAILED(Status))
                return Status;
            Status = Shell->QueryService(SID_WindowMessageService, __uuidof(IImmersiveWindowMessageService), m_Messages.PutVoid());
            if (FAILED(Status))
                return Status;
            Status = m_Messages->Register(WM_NULL, static_cast<IImmersiveWindowMessageNotification *>(this), &m_MessageCookie);
            if (FAILED(Status))
                return Status;
            return Subscribe(ShellLogonCompleteState, OnShellReadyChanged, &m_ShellReadySubscription);
        }

        STDMETHODIMP
        Close() override
        {
            {
                std::lock_guard Lock(m_WnfLock);
                Unsubscribe(&m_ShellReadySubscription);
                Unsubscribe(&m_PublishedSubscription);
            }
            if (m_Messages && m_MessageCookie)
                m_Messages->Unregister(m_MessageCookie);
            m_MessageCookie = 0;
            return InternalExperience::Close();
        }

        /* The hotkey moves focus into the view, then back to what it was opened over, and so on */
        STDMETHODIMP
        FocusHotkeyInvoked() override
        {
            rt::ComPtr<ish::SingleViewExperience> Current = Experience();

            if (!Current || Current->CurrentState() != ish::SingleViewExperience::State::Shown)
                return S_OK;
            if (m_FocusState == FocusInView)
            {
                m_FocusState = FocusOnAnchor;
                FocusAnchor();
                return S_OK;
            }
            m_FocusState = FocusInView;
            Current->BringToForeground();
            return S_OK;
        }

        STDMETHODIMP
        OnMessage(
            UINT Message,
            WPARAM WParam,
            LPARAM LParam) override
        {
            if (Message != WM_NULL || WParam != reinterpret_cast<WPARAM>(this))
                return S_OK;
            switch (static_cast<TargetedMessage>(LParam))
            {
                case TargetedMessage::ShellReady:
                    OnShellReady();
                    break;
                case TargetedMessage::NewNotification:
                    ShowNotification();
                    break;
                default:
                    break;
            }
            return S_OK;
        }

        HRESULT
        OnViewUncloaking(
            _In_ ish::SingleViewExperience *Experience) override
        {
            return Experience->SetWindowBand(SoftLandingBand);
        }

        HRESULT
        OnViewCloaking(
            _In_ ish::SingleViewExperience *Experience) override
        {
            return Experience->SetWindowBand(SoftLandingBand);
        }

    private:
        enum class TargetedMessage : LPARAM
        {
            ShellReady = 0,
            NewNotification = 1
        };

        enum FocusState
        {
            FocusNone,
            FocusInView,
            FocusOnAnchor
        };

        /* ZBID_IMMERSIVE_IHM */
        static constexpr DWORD SoftLandingBand = 4;

        HRESULT
        Subscribe(
            _In_ ULONGLONG StateName,
            _In_ WnfChangeRoutine Callback,
            _Out_ PVOID *Subscription) noexcept
        {
            *Subscription = nullptr;
            const LONG Status = RtlSubscribeWnfStateChangeNotification(Subscription, StateName, 0, Callback, this, nullptr, 0);
            if (Status < 0)
                return HRESULT_FROM_NT(Status);
            return S_OK;
        }

        static VOID
        Unsubscribe(
            _Inout_ PVOID *Subscription) noexcept
        {
            if (!*Subscription)
                return;
            RtlUnsubscribeWnfNotificationWaitForCompletion(*Subscription);
            *Subscription = nullptr;
        }

        static LONG NTAPI
        OnShellReadyChanged(
            _In_ ULONGLONG StateName,
            _In_ ULONG ChangeStamp,
            _In_opt_ PVOID TypeId,
            _In_opt_ PVOID Context,
            _In_reads_bytes_opt_(Length) const VOID *Buffer,
            _In_ ULONG Length)
        {
            UNREFERENCED_PARAMETER(StateName);
            UNREFERENCED_PARAMETER(ChangeStamp);
            UNREFERENCED_PARAMETER(TypeId);
            UNREFERENCED_PARAMETER(Buffer);
            UNREFERENCED_PARAMETER(Length);
            static_cast<SoftLandingExperienceManager *>(Context)->PostTargeted(TargetedMessage::ShellReady);
            return 0;
        }

        static LONG NTAPI
        OnPublishedChanged(
            _In_ ULONGLONG StateName,
            _In_ ULONG ChangeStamp,
            _In_opt_ PVOID TypeId,
            _In_opt_ PVOID Context,
            _In_reads_bytes_opt_(Length) const VOID *Buffer,
            _In_ ULONG Length)
        {
            UNREFERENCED_PARAMETER(StateName);
            UNREFERENCED_PARAMETER(ChangeStamp);
            UNREFERENCED_PARAMETER(TypeId);
            UNREFERENCED_PARAMETER(Buffer);
            UNREFERENCED_PARAMETER(Length);
            static_cast<SoftLandingExperienceManager *>(Context)->PostTargeted(TargetedMessage::NewNotification);
            return 0;
        }

        VOID
        PostTargeted(
            _In_ TargetedMessage Kind) noexcept
        {
            m_Messages->PostMessageW(WM_NULL, reinterpret_cast<WPARAM>(this), static_cast<LPARAM>(Kind));
        }

        /* Windows also subscribes to published tip content and a tips push channel, which ReactOS lacks */
        VOID
        OnShellReady() noexcept
        {
            std::lock_guard Lock(m_WnfLock);

            if (m_ShellReady)
                return;
            m_ShellReady = true;
            Unsubscribe(&m_ShellReadySubscription);
            Subscribe(SoftLandingPublishedState, OnPublishedChanged, &m_PublishedSubscription);
        }

        VOID
        ShowNotification() noexcept
        {
            {
                std::lock_guard Lock(m_WnfLock);
                if (!m_ShellReady)
                    return;
            }
            m_Anchor = GetForegroundWindow();
            m_FocusState = FocusNone;
            ShowExperience(ish::ShowNoForeground | ish::ShowStayCloaked);
        }

        /* Windows focuses the anchor element through UI Automation; ReactOS gives the anchor window focus */
        VOID
        FocusAnchor() noexcept
        {
            if (!IsWindow(m_Anchor))
                return;
            SetForegroundWindow(GetAncestor(m_Anchor, GA_ROOT));
        }

        rt::ComPtr<IImmersiveWindowMessageService> m_Messages;
        DWORD m_MessageCookie = 0;
        std::mutex m_WnfLock;
        PVOID m_ShellReadySubscription = nullptr;
        PVOID m_PublishedSubscription = nullptr;
        bool m_ShellReady = false;
        HWND m_Anchor = nullptr;
        FocusState m_FocusState = FocusNone;
    };

    /*
     * CPenWorkspaceExperienceManager. Windows hands the launch mode to the app as activation arguments;
     * the single-view core here cannot pass arguments yet, so each verb shows the view or brings it
     * forward and the mode is kept for when it can.
     */
    class PenWorkspaceExperienceManager final : public InternalExperience<PenWorkspaceExperienceManager, IPenWorkspaceExperienceManager>
    {
    public:
        static constexpr std::wstring_view
        ClassName() noexcept
        {
            return L"Windows.Internal.Shell.Experience.PenWorkspaceExperienceManager";
        }

        HRESULT
        Initialize(
            _In_ IServiceProvider *Shell) noexcept
        {
            return StartExperience(Shell, ShellExperienceHostAumid, L"Windows.Internal.ShellExperience.PenWorkspace");
        }

        STDMETHODIMP
        LaunchOrTogglePenWorkspace(
            PenWorkspaceVerb Verb) override
        {
            m_HomeRequested = false;
            return Launch(Verb, {});
        }

        /* Windows skips a home request while PowerPoint presents; ReactOS has no presentation state */
        STDMETHODIMP
        LaunchOrTogglePenWorkspaceHome(
            boolean Home) override
        {
            m_HomeRequested = Home != FALSE;
            return Launch(PenWorkspaceVerb::Home, {});
        }

        STDMETHODIMP
        LaunchOrTogglePenWorkspaceFromPoint(
            PenWorkspaceVerb Verb,
            wf::Point Origin) override
        {
            m_HomeRequested = false;
            return Launch(Verb, Origin);
        }

        STDMETHODIMP
        BringToForeground() override
        {
            rt::ComPtr<ish::SingleViewExperience> Current = Experience();

            if (!Current || Current->CurrentState() != ish::SingleViewExperience::State::Shown)
                return S_OK;
            return Current->BringToForeground();
        }

        STDMETHODIMP
        ClosePenWorkspace() override
        {
            if (!Shown())
                return S_OK;
            m_LaunchState = LaunchDismissing;
            return HideExperience();
        }

        HRESULT
        OnViewCreated(
            _In_ ish::SingleViewExperience *Experience) override
        {
            const HWND Target = Experience->Window();

            if (!Target)
                return S_OK;
            if (!SetPropW(Target, L"UIA_WindowPatternEnabled", reinterpret_cast<HANDLE>(1)) ||
                !SetPropW(Target, L"NoAnimationOffscreenMovement", reinterpret_cast<HANDLE>(1)))
                return E_FAIL;
            SetPropW(Target, L"ConsiderByRealmActivationHistory", reinterpret_cast<HANDLE>(1));
            return S_OK;
        }

        /* Above the lock screen Windows uses ZBID_LOCK; ReactOS has no lock app to sit over */
        HRESULT
        OnViewUncloaking(
            _In_ ish::SingleViewExperience *Experience) override
        {
            Experience->SetWindowBand(m_OverIhm ? PenOverIhmBand : PenBand);
            return S_OK;
        }

        HRESULT
        OnViewShown(
            _In_ ish::SingleViewExperience *Experience) override
        {
            UNREFERENCED_PARAMETER(Experience);
            m_LaunchState = LaunchIdle;
            return S_OK;
        }

        HRESULT
        OnViewHidden(
            _In_ ish::SingleViewExperience *Experience) override
        {
            UNREFERENCED_PARAMETER(Experience);
            m_LaunchState = LaunchIdle;
            return S_OK;
        }

    private:
        enum LaunchState
        {
            LaunchIdle,
            LaunchStarted,
            LaunchDismissing
        };

        /* ZBID_IMMERSIVE_INACTIVEDOCK and ZBID_IMMERSIVE_IHM */
        static constexpr DWORD PenBand = 13;
        static constexpr DWORD PenOverIhmBand = 4;

        /* A second launch this soon after the first is the same request */
        static constexpr ULONGLONG LaunchDebounceMs = 2000;

        bool
        Shown() noexcept
        {
            rt::ComPtr<ish::SingleViewExperience> Current = Experience();
            return Current && Current->CurrentState() == ish::SingleViewExperience::State::Shown;
        }

        /* Windows can hand the create verb to a user chosen sketch app; ReactOS always uses the workspace */
        HRESULT
        Launch(
            _In_ PenWorkspaceVerb Verb,
            _In_ wf::Point Origin) noexcept
        {
            m_Verb = Verb;
            m_Origin = Origin;
            switch (Verb)
            {
                case PenWorkspaceVerb::Home:
                case PenWorkspaceVerb::Remember:
                case PenWorkspaceVerb::Create:
                    return ShowOrReactivate();
                case PenWorkspaceVerb::Capture:
                    if (Shown())
                        return Reactivate();
                    return Show();
                default:
                    return S_OK;
            }
        }

        HRESULT
        ShowOrReactivate() noexcept
        {
            if (m_LaunchState == LaunchStarted && GetTickCount64() - m_LaunchTick < LaunchDebounceMs)
                return S_OK;
            if (Shown())
                return Reactivate();
            return Show();
        }

        HRESULT
        Show() noexcept
        {
            m_LaunchState = LaunchStarted;
            m_LaunchTick = GetTickCount64();
            ShowExperience();
            return S_OK;
        }

        HRESULT
        Reactivate() noexcept
        {
            rt::ComPtr<ish::SingleViewExperience> Current;

            if (m_LaunchState == LaunchDismissing)
                return E_ILLEGAL_STATE_CHANGE;
            Current = Experience();
            if (!Current)
                return RO_E_CLOSED;
            return Current->BringToForeground();
        }

        PenWorkspaceVerb m_Verb = PenWorkspaceVerb::Home;
        wf::Point m_Origin = {};
        bool m_HomeRequested = false;
        bool m_OverIhm = false;
        LaunchState m_LaunchState = LaunchIdle;
        ULONGLONG m_LaunchTick = 0;
    };

    /*
     * CSharePickerExperienceManager. Show launches the picker without taking the foreground and the
     * view takes it once shown; hiding hands the foreground back to the window that shared.
     */
    class SharePickerExperienceManager final
        : public InternalExperience<SharePickerExperienceManager, ISharePickerExperienceManager, IImmersiveWindowMessageNotification>
    {
    public:
        static constexpr std::wstring_view
        ClassName() noexcept
        {
            return L"Windows.Internal.Shell.Experience.SharePickerExperienceManager";
        }

        HRESULT
        Initialize(
            _In_ IServiceProvider *Shell) noexcept
        {
            HRESULT Status;

            Status = StartExperience(Shell, ShellExperienceHostAumid, L"Windows.Internal.ShellExperience.SharePicker");
            if (FAILED(Status))
                return Status;
            Status = Shell->QueryService(SID_WindowMessageService, __uuidof(IImmersiveWindowMessageService), m_Messages.PutVoid());
            if (FAILED(Status))
                return Status;
            return m_Messages->Register(LaunchFailedMessage, static_cast<IImmersiveWindowMessageNotification *>(this), &m_MessageCookie);
        }

        STDMETHODIMP
        Close() override
        {
            if (m_Messages && m_MessageCookie)
                m_Messages->Unregister(m_MessageCookie);
            m_MessageCookie = 0;
            {
                std::lock_guard Lock(m_Lock);
                m_Callbacks.Reset();
            }
            return InternalExperience::Close();
        }

        /* Windows asks the sharing operation for its window; ReactOS takes the window in the foreground */
        STDMETHODIMP
        Show(
            IInspectable *Operation,
            IInspectable *Callbacks,
            HSTRING Context) override
        {
            UNREFERENCED_PARAMETER(Context);
            if (!Operation)
                return E_INVALIDARG;
            {
                std::lock_guard Lock(m_Lock);
                if (m_State == ShareLaunching)
                    return RPC_E_SERVERCALL_RETRYLATER;
                if (m_State != ShareShown)
                {
                    m_State = ShareLaunching;
                    m_Owner = GetForegroundWindow();
                    m_Callbacks = Callbacks;
                }
                else
                {
                    m_State = ShareShown;
                }
            }
            if (CurrentState() == ShareShown)
                return TryDismiss();
            return LaunchPicker();
        }

        STDMETHODIMP
        ShowErrorMessage(
            UINT64 Window) override
        {
            HRESULT Status;

            Status = TryDismiss();
            if (FAILED(Status))
                return Status;
            {
                std::lock_guard Lock(m_Lock);
                m_Owner = reinterpret_cast<HWND>(static_cast<ULONG_PTR>(Window));
                m_State = ShareLaunching;
            }
            return LaunchPicker();
        }

        STDMETHODIMP
        Hide() override
        {
            rt::ComPtr<ish::SingleViewExperience> Current = Experience();
            HWND Owner;

            {
                std::lock_guard Lock(m_Lock);
                if (m_State == ShareHiding)
                    return S_OK;
                if (!Current || !Current->HasView())
                {
                    m_State = ShareDestroyed;
                    return S_OK;
                }
                m_State = ShareHiding;
                Owner = m_Owner;
            }

            const HWND View = Current->Window();
            Current->Hide(0);
            if (GetForegroundWindow() == View && !SetForegroundWindow(Owner))
                SetForegroundWindow(GetLastActivePopup(Owner));

            std::lock_guard Lock(m_Lock);
            m_State = ShareDestroyed;
            m_Callbacks.Reset();
            return S_OK;
        }

        STDMETHODIMP
        get_HostAppPackageFamilyName(
            HSTRING *Name) override
        {
            static constexpr WCHAR HostFamily[] = L"Microsoft.Windows.ShellExperienceHost_cw5n1h2txyewy";

            if (!Name)
                return E_POINTER;
            return WindowsCreateString(HostFamily, ARRAYSIZE(HostFamily) - 1, Name);
        }

        /* A failed launch is posted here so the dismissal runs on the shell thread */
        STDMETHODIMP
        OnMessage(
            UINT Message,
            WPARAM WParam,
            LPARAM LParam) override
        {
            if (Message == LaunchFailedMessage && WParam == reinterpret_cast<WPARAM>(this) && static_cast<HRESULT>(LParam) < 0)
                TryDismiss();
            return S_OK;
        }

        HRESULT
        OnApplicationActivated(
            _In_ ish::SingleViewExperience *Experience,
            _In_ HRESULT Result) override
        {
            UNREFERENCED_PARAMETER(Experience);
            if (FAILED(Result) && m_Messages)
                m_Messages->PostMessageW(LaunchFailedMessage, reinterpret_cast<WPARAM>(this), static_cast<LPARAM>(Result));
            return S_OK;
        }

        HRESULT
        OnViewCreated(
            _In_ ish::SingleViewExperience *Experience) override
        {
            const HWND Target = Experience->Window();

            if (Target)
                SetPropW(Target, L"UIA_WindowPatternEnabled", reinterpret_cast<HANDLE>(1));
            return S_OK;
        }

        HRESULT
        OnViewUncloaking(
            _In_ ish::SingleViewExperience *Experience) override
        {
            Experience->SetWindowBand(ShareBand);
            return S_OK;
        }

        HRESULT
        OnViewShown(
            _In_ ish::SingleViewExperience *Experience) override
        {
            const HWND Target = Experience->Window();

            if (Target)
            {
                SetPropW(Target, L"Microsoft.Windows.ShellManagedWindowAsCharm", reinterpret_cast<HANDLE>(1));
                SetForegroundWindow(Target);
            }
            std::lock_guard Lock(m_Lock);
            if (m_State == ShareLaunching)
                m_State = ShareShown;
            return S_OK;
        }

        HRESULT
        OnSetForegroundFailed(
            _In_ ish::SingleViewExperience *Experience) override
        {
            UNREFERENCED_PARAMETER(Experience);
            return TryDismiss();
        }

        HRESULT
        OnViewDestroyed(
            _In_ ish::SingleViewExperience *Experience) override
        {
            UNREFERENCED_PARAMETER(Experience);
            std::lock_guard Lock(m_Lock);
            m_State = ShareDestroyed;
            m_Callbacks.Reset();
            return S_OK;
        }

    private:
        enum ShareState
        {
            ShareIdle,
            ShareLaunching,
            ShareShown,
            ShareHiding,
            ShareDestroyed
        };

        /* WM_USER + 1, filtered by the manager pointer in wParam */
        static constexpr UINT LaunchFailedMessage = WM_USER + 1;

        /* ZBID_IMMERSIVE_INACTIVEDOCK */
        static constexpr DWORD ShareBand = 13;

        ShareState
        CurrentState() noexcept
        {
            std::lock_guard Lock(m_Lock);
            return m_State;
        }

        /* Windows shows the picker in an application frame sized to the owner; ReactOS shows the view as is */
        HRESULT
        LaunchPicker() noexcept
        {
            const HRESULT Status = ShowExperience(ish::ShowNoForeground);
            if (FAILED(Status))
            {
                std::lock_guard Lock(m_Lock);
                m_State = ShareDestroyed;
            }
            return Status;
        }

        HRESULT
        TryDismiss() noexcept
        {
            if (CurrentState() == ShareHiding)
                return S_OK;
            return Hide();
        }

        rt::ComPtr<IImmersiveWindowMessageService> m_Messages;
        DWORD m_MessageCookie = 0;
        std::mutex m_Lock;
        ShareState m_State = ShareIdle;
        HWND m_Owner = nullptr;
        rt::ComPtr<IInspectable> m_Callbacks;
    };

    /*
     * CInputDialExperienceManager. Keeps the per-window menu model apps build through
     * RadialController: their custom sections and items, the default items, and what is selected.
     * ReactOS has no dial devices, so the menu view never needs to show.
     */
    class InputDialExperienceManager final : public InternalExperience<InputDialExperienceManager, IInputDialExperienceManager>
    {
    public:
        static constexpr std::wstring_view
        ClassName() noexcept
        {
            return L"Windows.Internal.Shell.Experience.InputDialExperienceManager";
        }

        HRESULT
        Initialize(
            _In_ IServiceProvider *Shell) noexcept
        {
            return StartExperience(Shell, ShellExperienceHostAumid, L"Windows.Internal.ShellExperience.InputDial");
        }

        STDMETHODIMP
        Close() override
        {
            {
                std::lock_guard Lock(m_Lock);
                m_Sections.clear();
                m_Windows.clear();
            }
            return InternalExperience::Close();
        }

        STDMETHODIMP
        StartDeviceListener() override
        {
            m_Listening = true;
            return S_OK;
        }

        STDMETHODIMP
        Register(
            UINT64 Window,
            UINT64 Controller,
            IUnknown *Handler,
            UINT *Section,
            EventRegistrationToken *Token) override
        {
            UNREFERENCED_PARAMETER(Controller);
            if (!Section || !Token)
                return E_POINTER;
            std::lock_guard Lock(m_Lock);
            try
            {
                m_Sections.push_back({ Window, ++m_LastSection, ++m_LastToken, Handler, {} });
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            *Section = m_LastSection;
            Token->value = m_LastToken;
            return S_OK;
        }

        STDMETHODIMP
        Unregister(
            UINT64 Window,
            UINT Section,
            EventRegistrationToken Token) override
        {
            std::lock_guard Lock(m_Lock);
            auto Item = std::find_if(m_Sections.begin(), m_Sections.end(), [&](const MenuSection &Each)
            {
                return Each.Window == Window && Each.Id == Section && Each.Token == Token.value;
            });
            if (Item == m_Sections.end())
                return E_INVALIDARG;
            m_Sections.erase(Item);
            WindowState *State = FindWindowState(Window);
            if (State && State->Active.Section == Section)
                State->Active = {};
            return S_OK;
        }

        STDMETHODIMP
        AddCustomMenuItemWithKnownIcon(
            UINT64 Window,
            UINT Section,
            UINT Item,
            HSTRING Name,
            UINT Icon,
            UINT Flags) override
        {
            UNREFERENCED_PARAMETER(Icon);
            UNREFERENCED_PARAMETER(Flags);
            return AddItem(Window, Section, Item, Name);
        }

        STDMETHODIMP
        AddCustomMenuItemWithIcon(
            UINT64 Window,
            UINT Section,
            UINT Item,
            HSTRING Name,
            UINT Flags,
            IInspectable *Icon) override
        {
            UNREFERENCED_PARAMETER(Flags);
            UNREFERENCED_PARAMETER(Icon);
            return AddItem(Window, Section, Item, Name);
        }

        STDMETHODIMP
        AddCustomMenuItemWithGlyph(
            UINT64 Window,
            UINT Section,
            UINT Item,
            HSTRING Name,
            HSTRING Glyph,
            HSTRING Font,
            HSTRING FontUri,
            UINT Flags) override
        {
            UNREFERENCED_PARAMETER(Glyph);
            UNREFERENCED_PARAMETER(Font);
            UNREFERENCED_PARAMETER(FontUri);
            UNREFERENCED_PARAMETER(Flags);
            return AddItem(Window, Section, Item, Name);
        }

        STDMETHODIMP
        RemoveCustomMenuItem(
            UINT64 Window,
            UINT Section,
            UINT Item) override
        {
            std::lock_guard Lock(m_Lock);
            MenuSection *Target = FindSection(Window, Section);
            if (!Target)
                return E_INVALIDARG;
            auto Found = std::find_if(Target->Items.begin(), Target->Items.end(), [Item](const MenuItem &Each) { return Each.Id == Item; });
            if (Found == Target->Items.end())
                return E_INVALIDARG;
            Target->Items.erase(Found);
            ForgetSelection(Window, Section, Item);
            return S_OK;
        }

        STDMETHODIMP
        ClearCustomItems(
            UINT64 Window,
            UINT Section) override
        {
            std::lock_guard Lock(m_Lock);
            MenuSection *Target = FindSection(Window, Section);
            if (!Target)
                return E_INVALIDARG;
            Target->Items.clear();
            WindowState *State = FindWindowState(Window);
            if (State && State->Active.Section == Section)
                State->Active = {};
            return S_OK;
        }

        /* The item list is an IIterable of a parameterized type ReactOS cannot name yet; only its presence is kept */
        STDMETHODIMP
        SetDefaultMenuItems(
            UINT64 Window,
            IInspectable *Kinds) override
        {
            std::lock_guard Lock(m_Lock);
            WindowState *State = WindowStateFor(Window);
            if (!State)
                return E_OUTOFMEMORY;
            State->CustomDefaults = Kinds != nullptr;
            return S_OK;
        }

        STDMETHODIMP
        SelectDefaultMenuItem(
            UINT64 Window,
            INT32 Kind,
            boolean *Selected) override
        {
            if (!Selected)
                return E_POINTER;
            std::lock_guard Lock(m_Lock);
            WindowState *State = WindowStateFor(Window);
            *Selected = FALSE;
            if (!State)
                return E_OUTOFMEMORY;
            Select(State, { DefaultSection, static_cast<UINT>(Kind), true });
            *Selected = TRUE;
            return S_OK;
        }

        STDMETHODIMP
        SelectPreviouslyActiveMenuItem(
            UINT64 Window,
            boolean *Selected) override
        {
            if (!Selected)
                return E_POINTER;
            std::lock_guard Lock(m_Lock);
            WindowState *State = FindWindowState(Window);
            *Selected = FALSE;
            if (!State || !State->Previous.Valid)
                return S_OK;
            Select(State, State->Previous);
            *Selected = TRUE;
            return S_OK;
        }

        STDMETHODIMP
        SetSelectedMenuItem(
            UINT64 Window,
            UINT Section,
            UINT Item,
            boolean *Selected) override
        {
            if (!Selected)
                return E_POINTER;
            std::lock_guard Lock(m_Lock);
            *Selected = FALSE;
            MenuSection *Target = FindSection(Window, Section);
            if (!Target)
                return E_INVALIDARG;
            if (std::none_of(Target->Items.begin(), Target->Items.end(), [Item](const MenuItem &Each) { return Each.Id == Item; }))
                return S_OK;
            WindowState *State = WindowStateFor(Window);
            if (!State)
                return E_OUTOFMEMORY;
            Select(State, { Section, Item, true });
            *Selected = TRUE;
            return S_OK;
        }

        STDMETHODIMP
        GetSelectedMenuItem(
            UINT64 Window,
            UINT *Section,
            UINT *Item) override
        {
            if (!Section || !Item)
                return E_POINTER;
            std::lock_guard Lock(m_Lock);
            WindowState *State = FindWindowState(Window);
            *Section = 0;
            *Item = 0;
            if (!State || !State->Active.Valid)
                return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            *Section = State->Active.Section;
            *Item = State->Active.Item;
            return S_OK;
        }

        /* Windows moves the dial's input focus to the window; with no dial there is no focus to move */
        STDMETHODIMP
        InvokeDispatched(
            UINT64 Window) override
        {
            UNREFERENCED_PARAMETER(Window);
            return S_OK;
        }

        STDMETHODIMP
        ResetDefaultMenuItems(
            UINT64 Window) override
        {
            std::lock_guard Lock(m_Lock);
            WindowState *State = FindWindowState(Window);
            if (State)
                State->CustomDefaults = false;
            return S_OK;
        }

        STDMETHODIMP
        SuppressMenu(
            UINT64 Window,
            boolean Suppress,
            UINT64 Reserved) override
        {
            UNREFERENCED_PARAMETER(Reserved);
            std::lock_guard Lock(m_Lock);
            WindowState *State = WindowStateFor(Window);
            if (!State)
                return E_OUTOFMEMORY;
            State->Suppressed = Suppress != FALSE;
            return S_OK;
        }

        STDMETHODIMP
        SetApplicationController(
            UINT64 Window,
            boolean Enable,
            UINT64 Controller,
            boolean Exclusive) override
        {
            UNREFERENCED_PARAMETER(Controller);
            std::lock_guard Lock(m_Lock);
            WindowState *State = WindowStateFor(Window);
            if (!State)
                return E_OUTOFMEMORY;
            State->AppController = Enable != FALSE;
            State->ExclusiveController = Exclusive != FALSE;
            return S_OK;
        }

    private:
        /* Selections of a default item carry this section and the RadialControllerSystemMenuItemKind as the item */
        static constexpr UINT DefaultSection = 0;

        struct MenuItem
        {
            UINT Id;
            std::wstring Name;
        };

        struct MenuSection
        {
            UINT64 Window;
            UINT Id;
            INT64 Token;
            rt::ComPtr<IUnknown> Handler;
            std::vector<MenuItem> Items;
        };

        struct Selection
        {
            UINT Section = 0;
            UINT Item = 0;
            bool Valid = false;
        };

        struct WindowState
        {
            UINT64 Window = 0;
            Selection Active;
            Selection Previous;
            bool CustomDefaults = false;
            bool Suppressed = false;
            bool AppController = false;
            bool ExclusiveController = false;
        };

        HRESULT
        AddItem(
            _In_ UINT64 Window,
            _In_ UINT Section,
            _In_ UINT Item,
            _In_opt_ HSTRING Name) noexcept
        {
            UINT32 Length = 0;
            PCWSTR Text = WindowsGetStringRawBuffer(Name, &Length);

            std::lock_guard Lock(m_Lock);
            MenuSection *Target = FindSection(Window, Section);
            if (!Target)
                return E_INVALIDARG;
            try
            {
                auto Found = std::find_if(Target->Items.begin(), Target->Items.end(), [Item](const MenuItem &Each) { return Each.Id == Item; });
                if (Found != Target->Items.end())
                    Found->Name.assign(Text, Length);
                else
                    Target->Items.push_back({ Item, std::wstring(Text, Length) });
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        MenuSection *
        FindSection(
            _In_ UINT64 Window,
            _In_ UINT Section) noexcept
        {
            for (MenuSection &Each : m_Sections)
            {
                if (Each.Window == Window && Each.Id == Section)
                    return &Each;
            }
            return nullptr;
        }

        WindowState *
        FindWindowState(
            _In_ UINT64 Window) noexcept
        {
            for (WindowState &Each : m_Windows)
            {
                if (Each.Window == Window)
                    return &Each;
            }
            return nullptr;
        }

        WindowState *
        WindowStateFor(
            _In_ UINT64 Window) noexcept
        {
            WindowState *Found = FindWindowState(Window);
            if (Found)
                return Found;
            try
            {
                m_Windows.push_back({});
            }
            catch (...)
            {
                return nullptr;
            }
            m_Windows.back().Window = Window;
            return &m_Windows.back();
        }

        static VOID
        Select(
            _Inout_ WindowState *State,
            _In_ const Selection &Next) noexcept
        {
            if (State->Active.Valid && (State->Active.Section != Next.Section || State->Active.Item != Next.Item))
                State->Previous = State->Active;
            State->Active = Next;
        }

        VOID
        ForgetSelection(
            _In_ UINT64 Window,
            _In_ UINT Section,
            _In_ UINT Item) noexcept
        {
            WindowState *State = FindWindowState(Window);
            if (!State)
                return;
            if (State->Active.Valid && State->Active.Section == Section && State->Active.Item == Item)
                State->Active = {};
            if (State->Previous.Valid && State->Previous.Section == Section && State->Previous.Item == Item)
                State->Previous = {};
        }

        std::mutex m_Lock;
        std::vector<MenuSection> m_Sections;
        std::vector<WindowState> m_Windows;
        UINT m_LastSection = 0;
        INT64 m_LastToken = 0;
        bool m_Listening = false;
    };

    template <class T, class... Args>
    HRESULT
    MakeManager(
        _Outptr_ IInspectable **Manager,
        _In_ Args... Arguments) noexcept
    {
        rt::ComPtr<T> Created = rt::Make<T>();
        HRESULT Status;

        *Manager = nullptr;
        if (!Created)
            return E_OUTOFMEMORY;
        Status = Created->Initialize(Arguments...);
        if (FAILED(Status))
        {
            Created->Close();
            return Status;
        }
        *Manager = Created->Identity();
        Created.Detach();
        return S_OK;
    }
}

HRESULT
CreateInternalExperienceManager(
    _In_ PCWSTR ExperienceId,
    _In_ IServiceProvider *Shell,
    _Outptr_ IInspectable **Manager) noexcept
{
    auto Is = [ExperienceId](PCWSTR Name) { return CompareStringOrdinal(ExperienceId, -1, Name, -1, FALSE) == CSTR_EQUAL; };

    *Manager = nullptr;
    if (Is(L"Windows.Internal.ShellExperience.Host"))
        return MakeManager<HostExperienceManager>(Manager, Shell);
    if (Is(L"Windows.Internal.ShellExperience.Test"))
        return MakeManager<TestExperienceManager>(Manager, Shell);
    if (Is(L"Windows.Internal.ShellExperience.TrayClockFlyout"))
        return MakeManager<TrayClockFlyoutExperienceManager>(Manager, Shell);
    if (Is(L"Windows.Internal.ShellExperience.MtcUvc"))
        return MakeManager<TrayMtcUvcFlyoutExperienceManager>(Manager, Shell);
    if (Is(L"Windows.Internal.ShellExperience.DeviceDiscovery") || Is(L"Windows.Internal.ShellExperience.DisplayTopology"))
        return MakeManager<DevicesFlowExperienceManager>(Manager, Shell, ExperienceId);
    if (Is(L"Windows.Internal.ShellExperience.DevicePicker"))
        return MakeManager<DevicePickerExperienceManager>(Manager, Shell);
    if (Is(L"Windows.Internal.ShellExperience.TrayBatteryFlyout"))
        return MakeManager<TrayBatteryFlyoutExperienceManager>(Manager, Shell);
    if (Is(L"Windows.Internal.ShellExperience.SoftLanding"))
        return MakeManager<SoftLandingExperienceManager>(Manager, Shell);
    if (Is(L"Windows.Internal.ShellExperience.PenWorkspace"))
        return MakeManager<PenWorkspaceExperienceManager>(Manager, Shell);
    if (Is(L"Windows.Internal.ShellExperience.SharePicker"))
        return MakeManager<SharePickerExperienceManager>(Manager, Shell);
    if (Is(L"Windows.Internal.ShellExperience.InputDial"))
        return MakeManager<InputDialExperienceManager>(Manager, Shell);
    return E_NOTIMPL;
}
