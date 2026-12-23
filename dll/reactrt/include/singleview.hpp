/*
 * PROJECT:     ReactOS Immersive Shell
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Single-view shell experience core shared by twinui and twinui.pcshell
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <immersiveshell.hpp>
#include <windows.foundation.h>
#include <dwmapi.h>
#include <appmodel.h>

/*
 * A shell experience is one app view the shell launches, keeps cloaked while hidden, and positions and
 * bands itself. The dispatcher finds the experience's window and reports what happens to it; the
 * experience runs the show and hide state machine and calls back its owner at each step.
 */

/* What happened to a view, as the dispatcher reports it */
enum class ViewChange : UINT
{
    Created = 0,
    PropertiesChanged = 1,
    EventQueued = 2,
    Destroyed = 3,
    VisibilityRevoked = 4
};

/* The window behind a shell experience; ReactOS-internal, standing in for IViewWrapper */
struct __declspec(uuid("be531568-0035-4840-814e-7625d5ff15a0")) __declspec(novtable) IShellExperienceView : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetWindow(HWND *Window) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessId(DWORD *ProcessId) = 0;
};

/* Receives view changes for one registration; ReactOS-internal, standing in for the typed event handler */
struct __declspec(uuid("ec9c4301-a4a8-49a8-8506-2644f9c92060")) __declspec(novtable) IShellExperienceViewHandler : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE OnViewChange(IShellExperienceView *View, ViewChange Change) = 0;
};

/* Windows.Internal.Shell.Experience.IShellExperienceDispatcher */
struct __declspec(uuid("69bb2711-c5f2-41da-8d6d-448a336a24c5")) __declspec(novtable) IShellExperienceDispatcher : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE RegisterForShellExperienceViewEvents(HSTRING Aumid, HSTRING HostId, HSTRING ExperienceId, UINT Flags,
                                                                            IShellExperienceViewHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE UnregisterForShellExperienceViewEvents(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsRegisteredApp(HSTRING Aumid, boolean *Registered) = 0;
};

/*
 * The shell-only window operations: cloak by the shell and window bands both need immersive app
 * manager access, which one key per desktop grants. ReactOS-internal, served with the dispatcher.
 */
struct __declspec(uuid("9f3bf7e7-f362-49df-82e2-6a983aba7a24")) __declspec(novtable) IShellPresentationOperations : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE SetShellCloak(HWND Window, BOOL Cloak) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetWindowBand(HWND Window, DWORD Band) = 0;
};

/* ShellExperienceRegistrationFlags */
inline constexpr UINT ExperienceRegisterFullTrust = 0x1;

/* The default host id a registration without one gets */
inline constexpr WCHAR DefaultExperienceHostId[] = L"Windows.Internal.ShellExperience.TopLevelApplication";

namespace ish
{
    class SingleViewExperience;

    /* ShowOptions */
    inline constexpr DWORD ShowNoForeground = 0x1;
    inline constexpr DWORD ShowStayCloaked = 0x2;
    inline constexpr DWORD ShowReportForegroundFailure = 0x4;

    /* HideOptions */
    inline constexpr DWORD HideKeepAlive = 0x1;
    inline constexpr DWORD HideNoCloak = 0x2;

    /* Experience options */
    inline constexpr DWORD ExperiencePrelaunch = 0x8;

    /*
     * What an experience's owner hears, in the order of SingleViewShellExperienceEventHandler. The owner
     * outlives the experience or closes it first.
     */
    class SingleViewOwner
    {
    public:
        virtual HRESULT OnViewCreated(_In_ SingleViewExperience *Experience) { UNREFERENCED_PARAMETER(Experience); return S_OK; }
        virtual HRESULT OnViewDestroyed(_In_ SingleViewExperience *Experience) { UNREFERENCED_PARAMETER(Experience); return S_OK; }
        virtual HRESULT OnViewPropertiesChanging(_In_ SingleViewExperience *Experience) { UNREFERENCED_PARAMETER(Experience); return S_OK; }
        virtual HRESULT OnViewShowing(_In_ SingleViewExperience *Experience) { UNREFERENCED_PARAMETER(Experience); return S_OK; }
        virtual HRESULT OnViewUncloaking(_In_ SingleViewExperience *Experience) { UNREFERENCED_PARAMETER(Experience); return S_OK; }
        virtual HRESULT OnViewUncloaked(_In_ SingleViewExperience *Experience) { UNREFERENCED_PARAMETER(Experience); return S_OK; }
        virtual HRESULT OnViewCloaking(_In_ SingleViewExperience *Experience) { UNREFERENCED_PARAMETER(Experience); return S_OK; }
        virtual HRESULT OnViewShown(_In_ SingleViewExperience *Experience) { UNREFERENCED_PARAMETER(Experience); return S_OK; }
        virtual HRESULT OnVisibilityRevokedChanged(_In_ SingleViewExperience *Experience) { UNREFERENCED_PARAMETER(Experience); return S_OK; }
        virtual HRESULT OnSetForegroundFailed(_In_ SingleViewExperience *Experience) { UNREFERENCED_PARAMETER(Experience); return S_OK; }
        virtual HRESULT OnViewHidden(_In_ SingleViewExperience *Experience) { UNREFERENCED_PARAMETER(Experience); return S_OK; }

        virtual HRESULT
        OnApplicationActivated(
            _In_ SingleViewExperience *Experience,
            _In_ HRESULT Result)
        {
            UNREFERENCED_PARAMETER(Experience);
            UNREFERENCED_PARAMETER(Result);
            return S_OK;
        }

        virtual HRESULT OnViewDestroying(_In_ SingleViewExperience *Experience) { UNREFERENCED_PARAMETER(Experience); return S_OK; }

    protected:
        ~SingleViewOwner() = default;
    };

    /* Process AUMID of a window's process, empty when it has none */
    inline bool
    AumidOfWindow(
        _In_ HWND Window,
        _Out_writes_(Capacity) PWSTR Aumid,
        _In_ UINT32 Capacity)
    {
        DWORD ProcessId = 0;
        HANDLE Process;
        bool Found;

        Aumid[0] = UNICODE_NULL;
        if (!GetWindowThreadProcessId(Window, &ProcessId) || !ProcessId)
            return false;
        Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, ProcessId);
        if (!Process)
            return false;
        UINT32 Length = Capacity;
        Found = GetApplicationUserModelId(Process, &Length, Aumid) == ERROR_SUCCESS;
        CloseHandle(Process);
        if (!Found)
            Aumid[0] = UNICODE_NULL;
        return Found;
    }

    /*
     * CSingleViewShellExperience. The state is none until the view exists, hidden while it is cloaked,
     * and shown once uncloaked. A show asked before the view exists waits as the pending show.
     */
    class SingleViewExperience final : public Object<SingleViewExperience, IShellExperienceViewHandler>
    {
    public:
        enum class State
        {
            None,
            Hidden,
            Shown
        };

        SingleViewExperience(
            _In_ SingleViewOwner *Owner,
            _In_opt_ IUnknown *OwnerIdentity) noexcept : m_Owner(Owner)
        {
            rt::ComPtr<IWeakReferenceSource> Source;
            if (OwnerIdentity && SUCCEEDED(OwnerIdentity->QueryInterface(__uuidof(IWeakReferenceSource), Source.PutVoid())))
                Source->GetWeakReference(m_OwnerReference.Put());
        }

        ~SingleViewExperience()
        {
            m_Queue.Drain();
            WindowsDeleteString(m_Aumid);
            WindowsDeleteString(m_ExperienceId);
        }

        /* Registers the experience's AUMID with the dispatcher, which then reports its view */
        HRESULT
        Initialize(
            _In_ IServiceProvider *Shell,
            _In_ PCWSTR Aumid,
            _In_ PCWSTR ExperienceId,
            _In_ DWORD Options) noexcept
        {
            HRESULT Status;

            m_Options = Options;
            Status = WindowsCreateString(Aumid, static_cast<UINT32>(wcslen(Aumid)), &m_Aumid);
            if (SUCCEEDED(Status))
                Status = WindowsCreateString(ExperienceId, static_cast<UINT32>(wcslen(ExperienceId)), &m_ExperienceId);
            if (FAILED(Status))
                return Status;

            Shell->QueryService(CLSID_ShellExperienceDispatcher, __uuidof(IShellPresentationOperations), m_Presentation.PutVoid());
            Status = Shell->QueryService(CLSID_ShellExperienceDispatcher, __uuidof(IShellExperienceDispatcher), m_Dispatcher.PutVoid());
            if (FAILED(Status))
                return Status;
            return m_Dispatcher->RegisterForShellExperienceViewEvents(m_Aumid, nullptr, m_ExperienceId, 0,
                                                                     static_cast<IShellExperienceViewHandler *>(this), &m_Token);
        }

        /* Drops the registration; the owner calls this before it goes away */
        VOID
        Close() noexcept
        {
            rt::ComPtr<IShellExperienceDispatcher> Dispatcher;
            {
                std::lock_guard Lock(m_Lock);
                m_Owner = nullptr;
                Dispatcher = std::move(m_Dispatcher);
                m_View.Reset();
                m_State = State::None;
                m_PendingShow = false;
            }
            if (Dispatcher)
                Dispatcher->UnregisterForShellExperienceViewEvents(m_Token);
            m_Queue.Drain();
        }

        State
        CurrentState() noexcept
        {
            std::lock_guard Lock(m_Lock);
            return m_State;
        }

        HWND
        Window() noexcept
        {
            std::lock_guard Lock(m_Lock);
            return WindowLocked();
        }

        bool
        HasView() noexcept
        {
            std::lock_guard Lock(m_Lock);
            return m_View != nullptr;
        }

        HRESULT
        Show(
            _In_ DWORD Options) noexcept
        {
            std::lock_guard Lock(m_Lock);
            switch (m_State)
            {
                case State::Shown:
                    return S_OK;
                case State::Hidden:
                {
                    const HRESULT Status = Call(&SingleViewOwner::OnViewShowing);
                    if (FAILED(Status))
                        return Status;
                    StashPendingShow(Options);
                    return ShowView(Options);
                }
                default:
                    StashPendingShow(Options);
                    if (!m_View)
                        return LaunchLocked();
                    return S_OK;
            }
        }

        HRESULT
        Hide(
            _In_ DWORD Options) noexcept
        {
            std::lock_guard Lock(m_Lock);
            if (m_State == State::None)
                return S_OK;
            if (m_State == State::Hidden)
            {
                m_PendingShow = false;
                m_PendingOptions = 0;
                return S_OK;
            }

            const HRESULT Status = Call(&SingleViewOwner::OnViewCloaking);
            if (FAILED(Status))
                return Status;
            if (!m_View || m_State != State::Shown)
                return S_OK;
            m_State = State::Hidden;
            if (!(Options & HideNoCloak))
                CloakWindow(TRUE);
            Call(&SingleViewOwner::OnViewHidden);
            return S_OK;
        }

        /* Cloaks a hidden view again, for one that uncloaked itself */
        HRESULT
        Cloak() noexcept
        {
            std::lock_guard Lock(m_Lock);
            if (m_State != State::Hidden)
                return E_INVALIDARG;
            return CloakWindow(TRUE);
        }

        HRESULT
        Uncloak() noexcept
        {
            std::lock_guard Lock(m_Lock);
            HRESULT Status;

            if (m_State != State::Shown)
                return E_INVALIDARG;
            Status = Call(&SingleViewOwner::OnViewUncloaking);
            if (FAILED(Status))
                return Status;
            Status = CloakWindow(FALSE);
            if (FAILED(Status))
                return Status;
            Call(&SingleViewOwner::OnViewUncloaked);
            return S_OK;
        }

        /* Moves the view without activating it or changing its z-order; the move is asynchronous */
        HRESULT
        SetPosition(
            _In_ const RECT *Bounds) noexcept
        {
            std::lock_guard Lock(m_Lock);
            const HWND Target = WindowLocked();

            if (!Target)
                return E_POINTER;
            if (!SetWindowPos(Target, nullptr, Bounds->left, Bounds->top, Bounds->right - Bounds->left, Bounds->bottom - Bounds->top,
                              SWP_ASYNCWINDOWPOS | SWP_NOSENDCHANGING | SWP_NOACTIVATE | SWP_NOZORDER))
                return HRESULT_FROM_WIN32(GetLastError());
            return S_OK;
        }

        /* Remembers the band so a view made later gets it too */
        HRESULT
        SetWindowBand(
            _In_ DWORD Band) noexcept
        {
            std::lock_guard Lock(m_Lock);
            m_Band = Band;
            if (!m_View)
                return S_OK;
            return ApplyBand();
        }

        HRESULT
        BringToForeground() noexcept
        {
            std::lock_guard Lock(m_Lock);
            return ForegroundLocked();
        }

        /* DWMWA_CLOAKED reads zero while nothing cloaks the window */
        HRESULT
        IsViewVisible(
            _Out_ bool *Visible) noexcept
        {
            DWORD Cloaked = 0;
            HWND Target;

            *Visible = false;
            Target = Window();
            if (!Target)
                return E_POINTER;
            const HRESULT Status = DwmGetWindowAttribute(Target, DWMWA_CLOAKED, &Cloaked, sizeof(Cloaked));
            if (FAILED(Status))
                return Status;
            *Visible = Cloaked == 0;
            return S_OK;
        }

        /* Starts the app without showing it; its view arrives cloaked unless a show waits for it */
        HRESULT
        Launch() noexcept
        {
            std::lock_guard Lock(m_Lock);
            if (m_View)
                return S_OK;
            return LaunchLocked();
        }

        STDMETHODIMP
        OnViewChange(
            IShellExperienceView *View,
            ViewChange Change) override
        {
            std::lock_guard Lock(m_Lock);

            if (!m_Owner || !View)
                return S_OK;
            if (Change == ViewChange::Created)
                return OnViewCreatedBase(View);
            if (!IsCurrentView(View))
                return S_OK;
            switch (Change)
            {
                case ViewChange::PropertiesChanged:
                    return Call(&SingleViewOwner::OnViewPropertiesChanging);
                case ViewChange::VisibilityRevoked:
                    return Call(&SingleViewOwner::OnVisibilityRevokedChanged);
                case ViewChange::Destroyed:
                    return OnViewDestroyedBase();
                default:
                    return S_OK;
            }
        }

    private:
        /* Activation can block for a long time, so it runs on a pool task as on Windows */
        HRESULT
        LaunchLocked() noexcept
        {
            rt::ComPtr<SingleViewExperience> Self(this);
            const DWORD Activate = (m_Options & ExperiencePrelaunch) ? 0x2000000 : 0;

            if (m_Launching)
                return S_OK;
            m_Launching = true;
            return m_Queue.Post([Self, Activate]()
            {
                rt::ComPtr<IApplicationActivationManager> Activation;
                DWORD ProcessId = 0;
                HRESULT Status;

                Status = CoCreateInstance(CLSID_ApplicationActivationManager, nullptr, CLSCTX_INPROC_SERVER, IID_IApplicationActivationManager,
                                          Activation.PutVoid());
                if (SUCCEEDED(Status))
                {
                    /* The experience id is the launch argument; the host dispatches on it */
                    Status = Activation->ActivateApplication(WindowsGetStringRawBuffer(Self->m_Aumid, nullptr),
                                                             WindowsGetStringRawBuffer(Self->m_ExperienceId, nullptr),
                                                             static_cast<ACTIVATEOPTIONS>(Activate | AO_NOERRORUI), &ProcessId);
                }
                Self->LaunchFinished(Status);
            });
        }

        HRESULT
        Call(
            _In_ HRESULT (SingleViewOwner::*Callback)(SingleViewExperience *)) noexcept
        {
            if (!m_Owner)
                return S_OK;
            return (m_Owner->*Callback)(this);
        }

        HWND
        WindowLocked() noexcept
        {
            HWND Target = nullptr;
            if (m_View)
                m_View->GetWindow(&Target);
            return Target;
        }

        bool
        IsCurrentView(
            _In_ IShellExperienceView *View) noexcept
        {
            HWND Theirs = nullptr;
            if (!m_View)
                return false;
            View->GetWindow(&Theirs);
            return Theirs == WindowLocked();
        }

        VOID
        StashPendingShow(
            _In_ DWORD Options) noexcept
        {
            m_PendingShow = true;
            m_PendingOptions = Options;
        }

        HRESULT
        CloakWindow(
            _In_ BOOL Cloak) noexcept
        {
            const HWND Target = WindowLocked();

            if (!Target)
                return E_POINTER;
            if (m_Presentation)
                return m_Presentation->SetShellCloak(Target, Cloak);
            return DwmSetWindowAttribute(Target, DWMWA_CLOAK, &Cloak, sizeof(Cloak));
        }

        HRESULT
        ApplyBand() noexcept
        {
            const HWND Target = WindowLocked();

            if (!Target)
                return E_POINTER;
            if (!m_Presentation)
                return E_ACCESSDENIED;
            return m_Presentation->SetWindowBand(Target, m_Band);
        }

        /* A window that is gone reports ERROR_INVALID_WINDOW_HANDLE; one that refused, E_FAIL */
        HRESULT
        ForegroundLocked() noexcept
        {
            const HWND Target = WindowLocked();

            if (!Target)
                return E_POINTER;
            if (SetForegroundWindow(Target))
                return S_OK;
            return IsWindow(Target) ? E_FAIL : HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
        }

        /* Positions unless asked to stay cloaked, then shows, uncloaks and reports in that order */
        HRESULT
        ShowView(
            _In_ DWORD Options) noexcept
        {
            HRESULT Status;

            if (!(Options & ShowStayCloaked))
            {
                Status = Call(&SingleViewOwner::OnViewUncloaking);
                if (FAILED(Status))
                    return Status;
            }
            m_State = State::Shown;
            m_PendingShow = false;
            m_PendingOptions = 0;

            if (!(Options & ShowNoForeground) && FAILED(ForegroundLocked()) && (Options & ShowReportForegroundFailure))
            {
                Call(&SingleViewOwner::OnSetForegroundFailed);
                return S_OK;
            }
            if (!(Options & ShowStayCloaked))
            {
                Status = CloakWindow(FALSE);
                if (FAILED(Status))
                    return Status;
                Call(&SingleViewOwner::OnViewUncloaked);
            }
            Call(&SingleViewOwner::OnViewShown);
            return S_OK;
        }

        /* A new view replaces the old one, gets the band, and starts hidden unless a show waits for it */
        HRESULT
        OnViewCreatedBase(
            _In_ IShellExperienceView *View) noexcept
        {
            HRESULT Status;

            m_View = View;
            m_State = State::Hidden;
            if (m_Band)
            {
                Status = ApplyBand();
                if (FAILED(Status))
                {
                    ResetView();
                    return Status;
                }
            }
            Status = Call(&SingleViewOwner::OnViewCreated);
            if (FAILED(Status))
            {
                ResetView();
                return Status;
            }
            if (!m_PendingShow)
                return CloakWindow(TRUE);
            Status = Call(&SingleViewOwner::OnViewShowing);
            if (FAILED(Status))
                return Status;
            return ShowView(m_PendingOptions);
        }

        HRESULT
        OnViewDestroyedBase() noexcept
        {
            Call(&SingleViewOwner::OnViewDestroying);
            m_State = State::None;
            m_PendingShow = false;
            m_PendingOptions = 0;
            Call(&SingleViewOwner::OnViewDestroyed);
            ResetView();
            return S_OK;
        }

        VOID
        ResetView() noexcept
        {
            m_View.Reset();
            m_State = State::None;
            m_PendingShow = false;
            m_PendingOptions = 0;
        }

        VOID
        LaunchFinished(
            _In_ HRESULT Result) noexcept
        {
            rt::ComPtr<IInspectable> Owner;

            if (m_OwnerReference && FAILED(m_OwnerReference->Resolve(__uuidof(IInspectable), Owner.Put())))
                return;
            std::lock_guard Lock(m_Lock);
            m_Launching = false;
            if (FAILED(Result) && !m_View)
            {
                m_PendingShow = false;
                m_PendingOptions = 0;
            }
            if (m_Owner)
                m_Owner->OnApplicationActivated(this, Result);
        }

        std::recursive_mutex m_Lock;
        SingleViewOwner *m_Owner;
        rt::ComPtr<IWeakReference> m_OwnerReference;
        rt::ComPtr<IShellExperienceDispatcher> m_Dispatcher;
        rt::ComPtr<IShellPresentationOperations> m_Presentation;
        rt::ComPtr<IShellExperienceView> m_View;
        HSTRING m_Aumid = nullptr;
        HSTRING m_ExperienceId = nullptr;
        EventRegistrationToken m_Token = {};
        State m_State = State::None;
        DWORD m_Options = 0;
        DWORD m_PendingOptions = 0;
        DWORD m_Band = 0;
        bool m_PendingShow = false;
        bool m_Launching = false;
        TaskQueue m_Queue;
    };

    /* Makes an experience for an owner and registers it */
    inline HRESULT
    CreateSingleViewExperience(
        _In_ SingleViewOwner *Owner,
        _In_opt_ IUnknown *OwnerIdentity,
        _In_ IServiceProvider *Shell,
        _In_ PCWSTR Aumid,
        _In_ PCWSTR ExperienceId,
        _In_ DWORD Options,
        _Outptr_ SingleViewExperience **Experience) noexcept
    {
        rt::ComPtr<SingleViewExperience> Created = rt::Adopt(new (std::nothrow) SingleViewExperience(Owner, OwnerIdentity));
        HRESULT Status;

        *Experience = nullptr;
        if (!Created)
            return E_OUTOFMEMORY;
        Status = Created->Initialize(Shell, Aumid, ExperienceId, Options);
        if (FAILED(Status))
        {
            Created->Close();
            return Status;
        }
        *Experience = Created.Detach();
        return S_OK;
    }
}
