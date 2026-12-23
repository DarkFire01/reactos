/*
 * PROJECT:     ReactOS Immersive Shell
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Immersive launcher: shows and dismisses Start and Search through their experience managers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "pcshell.hpp"
#include "search.hpp"

namespace
{
    /* IMMERSIVELAUNCHERSHOWMETHOD for the Windows key */
    constexpr INT ShowByHotkey = 1;

    /* Dismiss reason for a dismissal without a transition */
    constexpr UINT DismissImmediately = 7;

    /* Sets a named event someone else created, if it exists */
    VOID
    SignalExistingEvent(
        _In_ PCWSTR Name)
    {
        HANDLE Event = OpenEventW(EVENT_MODIFY_STATE, FALSE, Name);

        if (Event)
        {
            SetEvent(Event);
            CloseHandle(Event);
        }
    }

    class Launcher final : public ish::Component<Launcher, IImmersiveLauncher, IImmersiveShellHookNotification, IImmersiveLauncherCortana>
    {
    public:
        HRESULT
        Initialize() noexcept
        {
            return m_Services.Add(SID_LauncherService);
        }

        STDMETHODIMP
        SubscribeToServices(
            IServiceProvider *Shell) override
        {
            rt::ComPtr<IImmersiveShellHookService> Hooks;
            HRESULT Status;

            Status = Shell->QueryService(SID_ShellHookService, __uuidof(IImmersiveShellHookService), Hooks.PutVoid());
            if (FAILED(Status))
                return Status;
            const UINT_PTR Code = HSHELL_TASKMAN;
            return Hooks->Register(&Code, 1, static_cast<IImmersiveShellHookNotification *>(this), &m_HookCookie);
        }

        /* Start's and Search's managers come from the shell experience manager factory once every service is up */
        STDMETHODIMP
        PerformDelayedInitialization() override
        {
            rt::ComPtr<IShellExperienceManagerFactory> Factory;
            rt::ComPtr<IInspectable> Manager;
            HSTRING_HEADER Header;
            HSTRING Name;
            HRESULT Status;

            CreateSearchLauncherState(static_cast<IServiceProvider *>(this), m_Search.Put());
            Status = QueryService(SID_ExperienceManagerFactory, __uuidof(IShellExperienceManagerFactory), Factory.PutVoid());
            if (FAILED(Status))
                return Status;

            static constexpr WCHAR StartMenu[] = L"Windows.Internal.ShellExperience.StartMenu";
            Status = WindowsCreateStringReference(StartMenu, ARRAYSIZE(StartMenu) - 1, &Header, &Name);
            if (FAILED(Status))
                return Status;
            Status = Factory->GetExperienceManager(Name, Manager.Put());
            if (FAILED(Status))
                return Status;
            Status = Manager->QueryInterface(__uuidof(IStartExperienceManager), m_Start.PutVoid());
            if (FAILED(Status))
                return Status;
            IUnknown_SetSite(m_Start.Get(), m_Site.Value().Get());
            return S_OK;
        }

        STDMETHODIMP
        UnsubscribeFromServices(
            IServiceProvider *Shell) override
        {
            rt::ComPtr<IImmersiveShellHookService> Hooks;

            if (m_HookCookie && SUCCEEDED(Shell->QueryService(SID_ShellHookService, __uuidof(IImmersiveShellHookService), Hooks.PutVoid())))
                Hooks->Unregister(m_HookCookie);
            m_HookCookie = 0;
            if (m_Start)
            {
                IUnknown_SetSite(m_Start.Get(), nullptr);
                m_Start.Reset();
            }
            if (m_Search)
            {
                CloseSearchLauncherState(m_Search.Get());
                m_Search.Reset();
            }
            m_Monitor.Reset();
            return S_OK;
        }

        STDMETHODIMP
        ShowStartView(
            INT ShowMethod,
            INT ShowFlags) override
        {
            HRESULT Status;

            if (!m_Start)
                return IshNotFound;
            Status = m_Start->Show(TRUE, TRUE, static_cast<UINT>(ShowMethod));
            if (FAILED(Status))
                return Status;
            UNREFERENCED_PARAMETER(ShowFlags);
            m_Visible = true;
            return S_OK;
        }

        STDMETHODIMP
        Dismiss(
            INT DismissMethod) override
        {
            if (!m_Start)
                return IshNotFound;
            m_Start->Hide(static_cast<UINT>(DismissMethod));
            m_Visible = false;
            return S_OK;
        }

        /* The same as Dismiss on Windows 11 */
        STDMETHODIMP
        DismissToLastDesktopApplication(
            INT DismissMethod) override
        {
            return Dismiss(DismissMethod);
        }

        STDMETHODIMP
        DismissSynchronouslyWithoutTransition() override
        {
            if (!m_Start)
                return IshNotFound;
            if (m_Visible)
            {
                m_Start->Hide(DismissImmediately);
                m_Visible = false;
            }
            return S_OK;
        }

        STDMETHODIMP
        IsVisible(
            BOOL *Visible) override
        {
            if (!m_Start)
                return IshNotFound;
            *Visible = m_Visible;
            return S_OK;
        }

        STDMETHODIMP
        OnStartButtonPressed(
            INT ShowMethod,
            INT DismissMethod) override
        {
            if (!m_Start)
                return IshNotFound;
            if (m_Visible)
            {
                Dismiss(DismissMethod);
                return S_OK;
            }
            return ShowStartView(ShowMethod, 0);
        }

        STDMETHODIMP
        SetForeground() override
        {
            if (!m_Start)
                return IshNotFound;
            m_Start->BringToForeground();
            return S_OK;
        }

        STDMETHODIMP
        ConnectToMonitor(
            IImmersiveMonitor *Monitor) override
        {
            if (!m_Start)
                return IshNotFound;
            m_Monitor = Monitor;
            return S_OK;
        }

        STDMETHODIMP
        GetMonitor(
            IImmersiveMonitor **Monitor) override
        {
            *Monitor = nullptr;
            if (!m_Start || !m_Monitor)
                return IshNotFound;
            *Monitor = rt::ComPtr<IImmersiveMonitor>(m_Monitor).Detach();
            return S_OK;
        }

        STDMETHODIMP
        OnFirstSignAnimationFinished() override
        {
            return S_OK;
        }

        /* Readies Start ahead of first use; the ready events let waiters go on when it cannot be */
        STDMETHODIMP
        Prelaunch() override
        {
            if (!m_Start || FAILED(m_Start->Prelaunch(TRUE)))
                SignalExistingEvent(L"ShellStartReadyEvent");
            SignalExistingEvent(L"ShellSearchReadyEvent");
            return S_OK;
        }

        /* HSHELL_TASKMAN is the Windows key; the first one after creation only marks the shell as up */
        STDMETHODIMP
        OnShellHookMessage(
            WPARAM Code,
            LPARAM Param) override
        {
            UNREFERENCED_PARAMETER(Code);
            UNREFERENCED_PARAMETER(Param);

            if (!m_Start)
                return IshNotFound;
            if (m_Visible)
                return Dismiss(0);
            if (m_FirstTaskMan)
            {
                m_FirstTaskMan = false;
                return S_OK;
            }
            return ShowStartView(ShowByHotkey, 0);
        }

        STDMETHODIMP
        SetPositioningAnchorRect(
            RECT Anchor,
            RECT Secondary) override
        {
            if (!m_Search)
                return IshNotFound;
            return m_Search->SetPositioningAnchorRect(Anchor, Secondary);
        }

        STDMETHODIMP
        Show(
            HSTRING Arguments) override
        {
            if (!m_Search)
                return IshNotFound;
            return m_Search->Show(Arguments);
        }

        STDMETHODIMP
        Hide() override
        {
            if (!m_Search)
                return IshNotFound;
            return m_Search->Hide();
        }

        STDMETHODIMP
        Toggle(
            HSTRING Arguments) override
        {
            if (!m_Search)
                return IshNotFound;
            return m_Search->Toggle(Arguments);
        }

        STDMETHODIMP
        IsCortanaShowing(
            BOOL *Showing) override
        {
            if (!m_Search)
                return IshNotFound;
            return m_Search->IsCortanaShowing(Showing);
        }

        STDMETHODIMP
        GetCortanaVisibleMonitor(
            HMONITOR *Monitor) override
        {
            if (!m_Search)
                return IshNotFound;
            return m_Search->GetCortanaVisibleMonitor(Monitor);
        }

        STDMETHODIMP
        ResetCortanaRelaunchCount() override
        {
            if (!m_Search)
                return IshNotFound;
            return m_Search->ResetCortanaRelaunchCount();
        }

    private:
        rt::ComPtr<IStartExperienceManager> m_Start;
        rt::ComPtr<IImmersiveLauncherCortana> m_Search;
        rt::ComPtr<IImmersiveMonitor> m_Monitor;
        DWORD m_HookCookie = 0;
        bool m_Visible = false;
        bool m_FirstTaskMan = true;
    };

    const ish::ComponentClass PCShellClasses[] = {
        { &CLSID_Launcher, CreateLauncher },
        { &CLSID_MultitaskingView, CreateMultitaskingViewServiceProvider },
    };

    /* PCShell ImmersiveShellComponentCreator: makes the PC shell's components for the creation behavior */
    class ComponentCreator final : public ish::Object<ComponentCreator, IImmersiveComponentCreator>
    {
    public:
        HRESULT
        Initialize() noexcept
        {
            return S_OK;
        }

        STDMETHODIMP
        CreateComponent(
            REFCLSID ClassId,
            REFIID Iid,
            void **Component) override
        {
            return ish::CreateFromClasses(PCShellClasses, ARRAYSIZE(PCShellClasses), ClassId, Iid, Component);
        }
    };
}

HRESULT
CreateLauncher(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept
{
    return ish::CreateInstanceOf<Launcher>(Iid, Result);
}

HRESULT
CreatePCShellComponentCreator(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept
{
    return ish::CreateInstanceOf<ComponentCreator>(Iid, Result);
}
