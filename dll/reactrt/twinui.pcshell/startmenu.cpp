/*
 * PROJECT:     ReactOS Immersive Shell
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Start experience manager: shows, positions and cloaks the StartMenuExperienceHost view
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "pcshell.hpp"
#include <singleview.hpp>

/* The state name goes in a register on x64 and on the stack on x86, the same as a 64-bit value */
extern "C"
NTSYSAPI
LONG
NTAPI
RtlPublishWnfStateData(
    _In_ ULONGLONG StateName,
    _In_opt_ const VOID *TypeId,
    _In_reads_bytes_opt_(Length) const VOID *Buffer,
    _In_opt_ ULONG Length,
    _In_opt_ const VOID *ExplicitScope);

namespace
{
    namespace wf = ABI::Windows::Foundation;

    /* 1607 hosts Start in ShellExperienceHost; StartMenuExperienceHost only exists from 1903 */
    constexpr WCHAR StartHostAumid[] = L"Microsoft.Windows.ShellExperienceHost_cw5n1h2txyewy!App";
    constexpr WCHAR StartExperienceId[] = L"Windows.Internal.ShellExperience.StartMenu";

    /* ZBID_IMMERSIVE_MOGO */
    constexpr DWORD StartBand = 6;

    /* WNF_SHEL_START_VISIBILITY_CHANGED */
    constexpr ULONGLONG StartVisibilityState = 0x0D83063EA3BCB035ULL;

    /* How long a hide waits for Start's own exit animation before the view is cloaked */
    constexpr LONGLONG DelayedCloakMs = 2000;

    /* How long the host gets before its activation timeout policy goes back to normal */
    constexpr LONGLONG ActivationTimeoutResetMs = 120000;

    /* Messages the manager takes on the shell thread through the window message service */
    constexpr UINT ThemeSettingMessage = WM_SETTINGCHANGE;
    constexpr UINT ColorizationMessage = WM_DWMCOLORIZATIONCOLORCHANGED;
    constexpr UINT LaunchResultMessage = WM_USER + 1;
    constexpr UINT DismissRequestMessage = WM_USER + 2;
    constexpr UINT PendingCloakMessage = WM_USER + 3;

    /* StartThemeUpdateType */
    enum ThemeUpdate : UINT
    {
        ThemeColorSet = 0,
        ThemeColorization = 1
    };

    /* Turns a due time in milliseconds into the relative FILETIME the thread pool takes */
    FILETIME
    RelativeDueTime(
        _In_ LONGLONG Milliseconds)
    {
        ULARGE_INTEGER Due;
        FILETIME Time;

        Due.QuadPart = static_cast<ULONGLONG>(-(Milliseconds * 10000));
        Time.dwLowDateTime = Due.LowPart;
        Time.dwHighDateTime = Due.HighPart;
        return Time;
    }

    /* EDGEUI_TRAYSTUCKPLACE */
    enum TrayPlace : USHORT
    {
        TrayLeft = 0,
        TrayTop = 1,
        TrayRight = 2,
        TrayBottom = 3
    };

    /* What the visibility state data says happened */
    enum VisibilityKind : USHORT
    {
        VisibilityShowing = 0,
        VisibilityHiding = 1,
        VisibilityMoved = 4
    };

    /* PositionMenuFlags */
    constexpr DWORD PositionPublish = 0x1;

    struct StartVisibilityData
    {
        USHORT Kind;
        USHORT Reason;
        USHORT Tray;
        USHORT Reserved;
        BYTE Extra[24];
    };
    static_assert(sizeof(StartVisibilityData) == 32);

    HRESULT
    PublishStartVisibility(
        _In_ VisibilityKind Kind,
        _In_ UINT Reason,
        _In_ TrayPlace Tray,
        _In_reads_bytes_opt_(sizeof(StartVisibilityData::Extra)) const VOID *Extra = nullptr)
    {
        StartVisibilityData Data = {};

        Data.Kind = Kind;
        Data.Reason = static_cast<USHORT>(Reason);
        Data.Tray = Tray;
        if (Extra)
            CopyMemory(Data.Extra, Extra, sizeof(Data.Extra));
        return HRESULT_FROM_NT(RtlPublishWnfStateData(StartVisibilityState, nullptr, &Data, sizeof(Data), nullptr));
    }

    /* The edge the taskbar takes from the work area, bottom when it takes none */
    TrayPlace
    TrayPlaceOf(
        _In_ const RECT *Monitor,
        _In_ const RECT *Work)
    {
        if (Work->top > Monitor->top)
            return TrayTop;
        if (Work->left > Monitor->left)
            return TrayLeft;
        if (Work->right < Monitor->right)
            return TrayRight;
        return TrayBottom;
    }

    /*
     * The edge and thickness of the taskbar on a monitor, read from its window. An auto-hidden taskbar
     * keeps a sliver on its edge, so it still meets the monitor.
     */
    bool
    TrayOnMonitor(
        _In_ HWND Tray,
        _In_ const RECT *Monitor,
        _Out_ TrayPlace *Place,
        _Out_ LONG *Thickness)
    {
        RECT Window;
        RECT Common;

        *Place = TrayBottom;
        *Thickness = 0;
        if (!GetWindowRect(Tray, &Window) || !IntersectRect(&Common, &Window, Monitor))
            return false;

        const LONG Width = Window.right - Window.left;
        const LONG Height = Window.bottom - Window.top;
        if (Width >= Height)
        {
            *Place = (Window.top + Window.bottom < Monitor->top + Monitor->bottom) ? TrayTop : TrayBottom;
            *Thickness = Height;
        }
        else
        {
            *Place = (Window.left + Window.right < Monitor->left + Monitor->right) ? TrayLeft : TrayRight;
            *Thickness = Width;
        }
        return true;
    }

    /* The work area an auto-hidden taskbar would leave if it stayed up */
    RECT
    AutoHideWorkArea(
        _In_ const RECT *Monitor,
        _In_ TrayPlace Place,
        _In_ LONG Thickness)
    {
        RECT Work = *Monitor;

        switch (Place)
        {
            case TrayLeft:
                Work.left += Thickness;
                break;
            case TrayTop:
                Work.top += Thickness;
                break;
            case TrayRight:
                Work.right -= Thickness;
                break;
            default:
                Work.bottom -= Thickness;
                break;
        }
        return Work;
    }

    /*
     * PriorityBoostHelper: holds the Start host's boost count and its activation timeout policy, which
     * stays raised until Start reports it is ready or two minutes pass. The policies themselves belong
     * to the view manager, which ReactOS does not have yet, so only the bookkeeping runs.
     */
    class PriorityBoostHelper final : public ish::Object<PriorityBoostHelper, IImmersiveWindowMessageNotification>
    {
    public:
        ~PriorityBoostHelper()
        {
            StopReadyWait();
            StopTimeoutTimer();
            if (m_ReadyEvent)
                CloseHandle(m_ReadyEvent);
        }

        HRESULT
        RegisterForStartReady(
            _In_ IServiceProvider *Shell)
        {
            HRESULT Status;

            Status = Shell->QueryService(SID_WindowMessageService, __uuidof(IImmersiveWindowMessageService), m_Messages.PutVoid());
            if (FAILED(Status))
                return Status;

            m_StartReady = RegisterWindowMessageW(L"HostExperienceManager.StartReadyMessage");
            if (!m_StartReady)
                return HRESULT_FROM_WIN32(GetLastError());
            Status = m_Messages->Register(m_StartReady, this, &m_StartReadyCookie);
            if (FAILED(Status))
                return Status;

            m_ResetTimeout = RegisterWindowMessageW(L"HostExperienceManager.ResetActivationTimeoutPolicyMessage");
            if (!m_ResetTimeout)
                return HRESULT_FROM_WIN32(GetLastError());
            return m_Messages->Register(m_ResetTimeout, this, &m_ResetTimeoutCookie);
        }

        /* A new view gets the boost it is owed and waits for Start to be ready */
        HRESULT
        OnViewCreated()
        {
            FILETIME Due;

            if (m_BoostCount)
                ApplyBoost();

            if (m_ReadyEvent)
                CloseHandle(m_ReadyEvent);
            m_ReadyEvent = CreateEventW(nullptr, TRUE, FALSE, L"ShellStartReadyEvent");
            if (!m_ReadyEvent)
                return HRESULT_FROM_WIN32(GetLastError());

            StopReadyWait();
            m_ReadyWait = CreateThreadpoolWait(ReadyCallback, this, nullptr);
            if (!m_ReadyWait)
                return HRESULT_FROM_WIN32(GetLastError());
            SetThreadpoolWait(m_ReadyWait, m_ReadyEvent, nullptr);

            StopTimeoutTimer();
            m_TimeoutTimer = CreateThreadpoolTimer(TimeoutCallback, this, nullptr);
            if (!m_TimeoutTimer)
                return HRESULT_FROM_WIN32(GetLastError());
            Due = RelativeDueTime(ActivationTimeoutResetMs);
            SetThreadpoolTimer(m_TimeoutTimer, &Due, 0, 0);

            SetActivationTimeoutPolicy(true);
            return S_OK;
        }

        /* IExperienceManagerPriorityManipulator::BoostPriority */
        HRESULT
        BoostPriority()
        {
            m_BoostCount += 1;
            return ApplyBoost();
        }

        /* IExperienceManagerPriorityManipulator::UnboostPriority; the last unboost drops the view's boost */
        HRESULT
        UnboostPriority()
        {
            if (!m_BoostCount)
                return S_OK;
            m_BoostCount -= 1;
            return S_OK;
        }

        /* IHostExperienceManager::AllowSuspension, which does nothing for Start */
        HRESULT
        AllowSuspension(
            _In_ bool Allow)
        {
            UNREFERENCED_PARAMETER(Allow);
            return S_OK;
        }

        VOID
        Close()
        {
            StopReadyWait();
            StopTimeoutTimer();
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
        }

        STDMETHODIMP
        OnMessage(
            UINT Message,
            WPARAM WParam,
            LPARAM LParam) override
        {
            UNREFERENCED_PARAMETER(WParam);
            UNREFERENCED_PARAMETER(LParam);

            if (Message == m_StartReady)
            {
                ResetActivationTimeoutPolicy();
                StopReadyWait();
                if (m_ReadyEvent)
                {
                    CloseHandle(m_ReadyEvent);
                    m_ReadyEvent = nullptr;
                }
            }
            else if (Message == m_ResetTimeout)
            {
                ResetActivationTimeoutPolicy();
            }
            return S_OK;
        }

    private:
        /* ERROR_NOT_READY while nothing asked for a boost */
        HRESULT
        ApplyBoost()
        {
            if (!m_BoostCount)
                return HRESULT_FROM_WIN32(ERROR_NOT_READY);
            return S_OK;
        }

        VOID
        SetActivationTimeoutPolicy(
            _In_ bool Extended)
        {
            m_TimeoutExtended = Extended;
        }

        VOID
        ResetActivationTimeoutPolicy()
        {
            StopTimeoutTimer();
            SetActivationTimeoutPolicy(false);
        }

        VOID
        StopReadyWait()
        {
            if (!m_ReadyWait)
                return;
            SetThreadpoolWait(m_ReadyWait, nullptr, nullptr);
            WaitForThreadpoolWaitCallbacks(m_ReadyWait, TRUE);
            CloseThreadpoolWait(m_ReadyWait);
            m_ReadyWait = nullptr;
        }

        VOID
        StopTimeoutTimer()
        {
            if (!m_TimeoutTimer)
                return;
            SetThreadpoolTimer(m_TimeoutTimer, nullptr, 0, 0);
            WaitForThreadpoolTimerCallbacks(m_TimeoutTimer, TRUE);
            CloseThreadpoolTimer(m_TimeoutTimer);
            m_TimeoutTimer = nullptr;
        }

        /* Both callbacks only hand their message to the shell thread */
        VOID
        PostToShellThread(
            _In_ UINT Message)
        {
            if (m_Messages)
                m_Messages->PostMessageW(Message, 0, 0);
        }

        static VOID
        CALLBACK
        ReadyCallback(
            _Inout_ PTP_CALLBACK_INSTANCE Instance,
            _Inout_opt_ PVOID Context,
            _Inout_ PTP_WAIT Wait,
            _In_ TP_WAIT_RESULT Result)
        {
            auto *Self = static_cast<PriorityBoostHelper *>(Context);

            UNREFERENCED_PARAMETER(Instance);
            UNREFERENCED_PARAMETER(Wait);
            UNREFERENCED_PARAMETER(Result);
            Self->PostToShellThread(Self->m_StartReady);
        }

        static VOID
        CALLBACK
        TimeoutCallback(
            _Inout_ PTP_CALLBACK_INSTANCE Instance,
            _Inout_opt_ PVOID Context,
            _Inout_ PTP_TIMER Timer)
        {
            auto *Self = static_cast<PriorityBoostHelper *>(Context);

            UNREFERENCED_PARAMETER(Instance);
            UNREFERENCED_PARAMETER(Timer);
            Self->PostToShellThread(Self->m_ResetTimeout);
        }

        rt::ComPtr<IImmersiveWindowMessageService> m_Messages;
        UINT m_StartReady = 0;
        UINT m_ResetTimeout = 0;
        DWORD m_StartReadyCookie = 0;
        DWORD m_ResetTimeoutCookie = 0;
        HANDLE m_ReadyEvent = nullptr;
        PTP_WAIT m_ReadyWait = nullptr;
        PTP_TIMER m_TimeoutTimer = nullptr;
        UINT m_BoostCount = 0;
        bool m_TimeoutExtended = false;
    };

    /* Handlers for one event of the manager; they are called with the manager as the sender */
    template <class Handler>
    class StartEvent
    {
    public:
        HRESULT
        Add(
            _In_ Handler *Target,
            _Out_ EventRegistrationToken *Token)
        {
            if (!Target || !Token)
                return E_POINTER;
            std::lock_guard Lock(m_Lock);
            try
            {
                m_Entries.push_back({ ++m_LastToken, Target });
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            Token->value = m_LastToken;
            return S_OK;
        }

        HRESULT
        Remove(
            _In_ EventRegistrationToken Token)
        {
            std::lock_guard Lock(m_Lock);
            auto Item = std::find_if(m_Entries.begin(), m_Entries.end(), [&Token](const Entry &Each) { return Each.Token == Token.value; });
            if (Item != m_Entries.end())
                m_Entries.erase(Item);
            return S_OK;
        }

        template <class Argument>
        VOID
        Invoke(
            _In_ IInspectable *Sender,
            _In_ Argument Value)
        {
            std::vector<Entry> Snapshot;
            {
                std::lock_guard Lock(m_Lock);
                try
                {
                    Snapshot = m_Entries;
                }
                catch (...)
                {
                    return;
                }
            }
            for (Entry &Item : Snapshot)
                Item.Target->Invoke(Sender, Value);
        }

        VOID
        Clear()
        {
            std::lock_guard Lock(m_Lock);
            m_Entries.clear();
        }

    private:
        struct Entry
        {
            INT64 Token;
            rt::ComPtr<Handler> Target;
        };

        std::mutex m_Lock;
        std::vector<Entry> m_Entries;
        INT64 m_LastToken = 0;
    };

    /* CStartExperienceManager: Start is one single-view experience kept in the MoGo band */
    class StartExperienceManager final
        : public rt::Object<StartExperienceManager, IStartExperienceManager, wf::IClosable, IObjectWithSite, IImmersiveWindowMessageNotification>,
          public ish::SingleViewOwner
    {
    public:
        static constexpr bool WeakReferences = true;

        static constexpr std::wstring_view
        ClassName() noexcept
        {
            return L"Windows.Internal.Shell.Experience.StartExperienceManager";
        }

        static std::span<const IID>
        IidList() noexcept
        {
            static const IID List[] = { __uuidof(IStartExperienceManager), __uuidof(wf::IClosable), IID_IObjectWithSite };
            return List;
        }

        ~StartExperienceManager()
        {
            if (m_CloakTimer)
                CloseThreadpoolTimer(m_CloakTimer);
        }

        /*
         * Registers for the theme, launch result, dismiss and pending cloak messages on the shell thread,
         * then readies the boost helper.
         */
        HRESULT
        Initialize(
            _In_ IServiceProvider *Shell) noexcept
        {
            static constexpr UINT Messages[] = { ThemeSettingMessage, LaunchResultMessage, ColorizationMessage, PendingCloakMessage, DismissRequestMessage };
            rt::ComPtr<ish::SingleViewExperience> Created;
            rt::ComPtr<IImmersiveWindowMessageService> Service;
            rt::ComPtr<PriorityBoostHelper> Boost;
            HRESULT Status;

            m_CloakTimer = CreateThreadpoolTimer(CloakTimerCallback, this, nullptr);
            if (!m_CloakTimer)
                return HRESULT_FROM_WIN32(GetLastError());
            Status = ish::CreateSingleViewExperience(this, Identity(), Shell, StartHostAumid, StartExperienceId, 0, Created.Put());
            if (FAILED(Status))
                return Status;
            Created->SetWindowBand(StartBand);
            {
                std::lock_guard Lock(m_Lock);
                m_Shell = Shell;
                m_Experience = std::move(Created);
            }

            Status = Shell->QueryService(SID_WindowMessageService, __uuidof(IImmersiveWindowMessageService), Service.PutVoid());
            if (FAILED(Status))
                return Status;
            {
                std::lock_guard Lock(m_Lock);
                m_Messages = Service;
            }
            for (size_t Index = 0; Index < ARRAYSIZE(Messages); Index++)
            {
                Status = Service->Register(Messages[Index], static_cast<IImmersiveWindowMessageNotification *>(this), &m_MessageCookies[Index]);
                if (FAILED(Status))
                    return Status;
            }

            Boost = rt::Adopt(new (std::nothrow) PriorityBoostHelper());
            if (!Boost)
                return E_OUTOFMEMORY;
            Status = Boost->RegisterForStartReady(Shell);
            if (FAILED(Status))
            {
                Boost->Close();
                return Status;
            }
            std::lock_guard Lock(m_Lock);
            m_Boost = std::move(Boost);
            return S_OK;
        }

        VOID
        FinalRelease() noexcept
        {
            Close();
        }

        /* Starts the host early so the first show only has to uncloak it; the host stays unsuspended meanwhile */
        STDMETHODIMP
        Prelaunch(
            boolean Enable) override
        {
            rt::ComPtr<ish::SingleViewExperience> Current;
            rt::ComPtr<PriorityBoostHelper> Boost;

            UNREFERENCED_PARAMETER(Enable);
            {
                std::lock_guard Lock(m_Lock);
                Current = m_Experience;
                Boost = m_Boost;
                m_SuspensionHeld = true;
            }
            if (Boost)
                Boost->AllowSuspension(false);
            if (!Current)
                return RO_E_CLOSED;
            return Current->Launch();
        }

        /* Start uncloaks itself once it has drawn, unless the caller asked for focus without animation */
        STDMETHODIMP
        Show(
            boolean Animate,
            boolean TakeFocus,
            UINT Reason) override
        {
            rt::ComPtr<ish::SingleViewExperience> Current;
            DWORD Options = ish::ShowStayCloaked;

            {
                std::lock_guard Lock(m_Lock);
                m_DelayedCloak = false;
                m_ShowReason = Reason;
                Current = m_Experience;
            }
            if (!Current)
                return RO_E_CLOSED;
            if (!TakeFocus)
                Options = ish::ShowStayCloaked | ish::ShowNoForeground;
            else if (!Animate)
                Options = ish::ShowStayCloaked | ish::ShowReportForegroundFailure;
            return Current->Show(Options);
        }

        /*
         * A hide with a reason tells Start through the visibility state, which lets it animate out; the
         * view is then cloaked later instead of at once.
         */
        STDMETHODIMP
        Hide(
            UINT Reason) override
        {
            rt::ComPtr<ish::SingleViewExperience> Current = Experience();
            DWORD Options = ish::HideKeepAlive;
            bool Delayed = false;
            HRESULT Status;

            if (!Current)
                return RO_E_CLOSED;
            if (Reason)
            {
                RECT Bounds;
                TrayPlace Tray;

                GetMonitorInformation(&Bounds, &Tray);
                Delayed = SUCCEEDED(PublishStartVisibility(VisibilityHiding, Reason, Tray));
            }
            if (Delayed)
            {
                Options = ish::HideKeepAlive | ish::HideNoCloak;
                std::lock_guard Lock(m_Lock);
                m_DelayedCloak = true;
            }

            Status = Current->Hide(Options);
            if (FAILED(Status))
                return Status;
            if (Delayed)
            {
                FILETIME Due = RelativeDueTime(DelayedCloakMs);
                SetThreadpoolTimer(m_CloakTimer, &Due, 0, 0);
            }
            return S_OK;
        }

        STDMETHODIMP
        DimStart() override
        {
            return ReactivateHelper(L"OnDimmedStateChanged", 1);
        }

        STDMETHODIMP
        UnDimStart() override
        {
            return ReactivateHelper(L"OnDimmedStateChanged", 0);
        }

        STDMETHODIMP
        TakeKeyboardFocus(
            INT Direction) override
        {
            rt::ComPtr<ish::SingleViewExperience> Current = Experience();
            HRESULT Status;

            if (!Current)
                return RO_E_CLOSED;
            Status = Current->BringToForeground();
            if (FAILED(Status))
                return Status;
            return ReactivateHelper(L"OnReceivingKeyboardFocus", static_cast<UINT>(Direction));
        }

        /* The size Start last reported for itself; none until the view manager carries it */
        STDMETHODIMP
        GetStartSize(
            SIZE *Size) override
        {
            if (!Size)
                return E_POINTER;
            std::lock_guard Lock(m_Lock);
            *Size = m_StartSize;
            return S_OK;
        }

        STDMETHODIMP
        WorkAreaMayHaveChanged() override
        {
            rt::ComPtr<ish::SingleViewExperience> Current = Experience();

            if (!Current)
                return RO_E_CLOSED;
            return PositionMenu(Current.Get(), PositionPublish);
        }

        STDMETHODIMP PlayTransitionToCortana() override { return S_OK; }
        STDMETHODIMP PlayTransitionToFindInStart() override { return S_OK; }
        STDMETHODIMP PlayTransitionFromFindInStart() override { return S_OK; }

        STDMETHODIMP
        GetIsFullScreen(
            boolean *FullScreen) override
        {
            if (!FullScreen)
                return E_POINTER;
            *FullScreen = FALSE;
            return S_OK;
        }

        /* Only a view that exists and is not torn down is brought forward */
        STDMETHODIMP
        BringToForeground() override
        {
            rt::ComPtr<ish::SingleViewExperience> Current = Experience();
            HRESULT Status;

            if (!Current || !Current->HasView() || Current->CurrentState() == ish::SingleViewExperience::State::None)
                return S_OK;
            Status = Current->BringToForeground();
            return FAILED(Status) ? Status : S_OK;
        }

        /* Kept for the visibility state Start reads when it comes up */
        STDMETHODIMP
        SetAnimationData(
            UINT64 First,
            UINT64 Second,
            UINT64 Third) override
        {
            std::lock_guard Lock(m_Lock);
            m_AnimationData[0] = First;
            m_AnimationData[1] = Second;
            m_AnimationData[2] = Third;
            return S_OK;
        }

        STDMETHODIMP
        ReactivateForDrag(
            UINT64 First,
            UINT64 Second,
            UINT64 Third) override
        {
            UNREFERENCED_PARAMETER(First);
            UNREFERENCED_PARAMETER(Second);
            UNREFERENCED_PARAMETER(Third);
            return S_OK;
        }

        /* The bounds of the region Start set on its window */
        STDMETHODIMP
        GetStartBox(
            StartExperienceBox *Box) override
        {
            UINT64 Handle = 0;
            RECT Region = {};
            HRESULT Status;

            if (!Box)
                return E_POINTER;
            Status = GetWindowHandle(&Handle);
            if (FAILED(Status))
                return Status;
            if (GetWindowRgnBox(reinterpret_cast<HWND>(static_cast<UINT_PTR>(Handle)), &Region) == ERROR)
                return E_UNEXPECTED;
            Box->X = static_cast<FLOAT>(Region.left);
            Box->Y = static_cast<FLOAT>(Region.top);
            Box->Width = static_cast<FLOAT>(Region.right - Region.left);
            Box->Height = static_cast<FLOAT>(Region.bottom - Region.top);
            return S_OK;
        }

        /* Shown and not cloaked by anyone */
        STDMETHODIMP
        IsWindowFullyVisible(
            boolean *Visible) override
        {
            rt::ComPtr<ish::SingleViewExperience> Current = Experience();
            bool Uncloaked = false;

            if (!Visible)
                return E_POINTER;
            *Visible = FALSE;
            if (!Current || Current->CurrentState() != ish::SingleViewExperience::State::Shown)
                return S_OK;
            if (SUCCEEDED(Current->IsViewVisible(&Uncloaked)) && Uncloaked)
                *Visible = TRUE;
            return S_OK;
        }

        STDMETHODIMP
        Uncloak() override
        {
            rt::ComPtr<ish::SingleViewExperience> Current = Experience();

            if (!Current)
                return RO_E_CLOSED;
            return Current->Uncloak();
        }

        STDMETHODIMP
        add_Shown(
            IStartExperienceEventHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Shown.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_Shown(
            EventRegistrationToken Token) override
        {
            return m_Shown.Remove(Token);
        }

        STDMETHODIMP
        add_Hidden(
            IStartExperienceEventHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Hidden.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_Hidden(
            EventRegistrationToken Token) override
        {
            return m_Hidden.Remove(Token);
        }

        STDMETHODIMP
        add_Destroyed(
            IStartExperienceEventHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Destroyed.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_Destroyed(
            EventRegistrationToken Token) override
        {
            return m_Destroyed.Remove(Token);
        }

        STDMETHODIMP
        add_NotifyFocus(
            IStartExperienceEventHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_NotifyFocus.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_NotifyFocus(
            EventRegistrationToken Token) override
        {
            return m_NotifyFocus.Remove(Token);
        }

        STDMETHODIMP
        add_DismissRequested(
            IStartExperienceEventHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_DismissRequested.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_DismissRequested(
            EventRegistrationToken Token) override
        {
            return m_DismissRequested.Remove(Token);
        }

        STDMETHODIMP
        add_ExitTransitionToCortanaCompleted(
            IStartExperienceEventHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_CortanaTransition.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ExitTransitionToCortanaCompleted(
            EventRegistrationToken Token) override
        {
            return m_CortanaTransition.Remove(Token);
        }

        STDMETHODIMP
        add_SetForegroundFailed(
            IStartExperienceEventHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_ForegroundFailed.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_SetForegroundFailed(
            EventRegistrationToken Token) override
        {
            return m_ForegroundFailed.Remove(Token);
        }

        STDMETHODIMP
        add_LaunchResult(
            IStartExperienceResultHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_LaunchResult.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_LaunchResult(
            EventRegistrationToken Token) override
        {
            return m_LaunchResult.Remove(Token);
        }

        /* ERROR_INVALID_STATE until the view exists */
        STDMETHODIMP
        GetWindowHandle(
            UINT64 *Window) override
        {
            rt::ComPtr<ish::SingleViewExperience> Current = Experience();

            if (!Window)
                return E_POINTER;
            if (!Current || !Current->HasView())
                return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
            *Window = reinterpret_cast<UINT_PTR>(Current->Window());
            return S_OK;
        }

        STDMETHODIMP
        SetDockedStartController(
            IInspectable *Controller) override
        {
            UNREFERENCED_PARAMETER(Controller);
            return S_OK;
        }

        /* Drops the message registrations first, so nothing posted to the shell thread reaches a closed manager */
        STDMETHODIMP
        Close() override
        {
            rt::ComPtr<ish::SingleViewExperience> Current;
            rt::ComPtr<IImmersiveWindowMessageService> Service;
            rt::ComPtr<PriorityBoostHelper> Boost;
            {
                std::lock_guard Lock(m_Lock);
                Current = std::move(m_Experience);
                Service = std::move(m_Messages);
                Boost = std::move(m_Boost);
                m_Shell.Reset();
                m_DelayedCloak = false;
            }
            for (DWORD &Cookie : m_MessageCookies)
            {
                if (Cookie && Service)
                    Service->Unregister(Cookie);
                Cookie = 0;
            }
            if (Boost)
                Boost->Close();
            if (m_CloakTimer)
            {
                SetThreadpoolTimer(m_CloakTimer, nullptr, 0, 0);
                WaitForThreadpoolTimerCallbacks(m_CloakTimer, TRUE);
            }
            if (Current)
                Current->Close();
            m_Shown.Clear();
            m_Hidden.Clear();
            m_Destroyed.Clear();
            m_NotifyFocus.Clear();
            m_DismissRequested.Clear();
            m_CortanaTransition.Clear();
            m_ForegroundFailed.Clear();
            m_LaunchResult.Clear();
            return S_OK;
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

        /* IImmersiveWindowMessageNotification: everything here runs on the shell thread */
        STDMETHODIMP
        OnMessage(
            UINT Message,
            WPARAM WParam,
            LPARAM LParam) override
        {
            const bool Mine = (WParam == reinterpret_cast<WPARAM>(Identity()));
            rt::ComPtr<ish::SingleViewExperience> Current;

            switch (Message)
            {
                case ThemeSettingMessage:
                    if (LParam && CompareStringOrdinal(reinterpret_cast<PCWSTR>(LParam), -1, L"ImmersiveColorSet", -1, FALSE) == CSTR_EQUAL)
                        StartThemeChanged(ThemeColorSet);
                    break;

                case ColorizationMessage:
                    StartThemeChanged(ThemeColorization);
                    break;

                case LaunchResultMessage:
                    if (Mine)
                        m_LaunchResult.Invoke(Identity(), static_cast<INT>(LParam));
                    break;

                case DismissRequestMessage:
                    if (Mine)
                        m_DismissRequested.Invoke(Identity(), static_cast<IInspectable *>(nullptr));
                    break;

                case PendingCloakMessage:
                    if (!Mine)
                        break;
                    {
                        std::lock_guard Lock(m_Lock);
                        if (!m_DelayedCloak)
                            break;
                        m_DelayedCloak = false;
                        Current = m_Experience;
                    }
                    if (Current)
                        Current->Cloak();
                    break;
            }
            return S_OK;
        }

        /*
         * Marks the window the way Start's host expects and starts the ready wait. Placement belongs to
         * OnViewPropertiesChanging; the dispatcher does not report property changes yet, so the first
         * placement still happens here.
         */
        HRESULT
        OnViewCreated(
            _In_ ish::SingleViewExperience *Current) override
        {
            static constexpr PCWSTR Properties[] = { L"UIA_WindowPatternEnabled", L"AttachToDesktop", L"WindowShouldReportLayoutCompletedTelemetryProp" };
            rt::ComPtr<PriorityBoostHelper> Boost;
            const HWND Window = Current->Window();

            {
                std::lock_guard Lock(m_Lock);
                Boost = m_Boost;
            }
            if (Boost)
                Boost->OnViewCreated();

            /* The host keeps Start alive here through a navigation level override, which needs the view manager */
            if (!Window)
                return S_OK;
            for (PCWSTR Property : Properties)
            {
                if (!SetPropW(Window, Property, reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(1))))
                    return E_FAIL;
            }

            PositionMenu(Current, 0);
            return S_OK;
        }

        /* A prelaunched host that went away gives back its hold on suspension */
        HRESULT
        OnViewDestroyed(
            _In_ ish::SingleViewExperience *Current) override
        {
            rt::ComPtr<PriorityBoostHelper> Boost;
            bool Held;

            UNREFERENCED_PARAMETER(Current);
            {
                std::lock_guard Lock(m_Lock);
                Held = m_SuspensionHeld;
                m_SuspensionHeld = false;
                Boost = m_Boost;
            }
            if (Held && Boost)
                Boost->AllowSuspension(true);
            m_Destroyed.Invoke(Identity(), static_cast<IInspectable *>(nullptr));
            return S_OK;
        }

        HRESULT
        OnViewPropertiesChanging(
            _In_ ish::SingleViewExperience *Current) override
        {
            return PositionMenu(Current, 0);
        }

        /* Start learns it is coming up, and why, before it is uncloaked */
        HRESULT
        OnViewUncloaking(
            _In_ ish::SingleViewExperience *Current) override
        {
            UINT64 Animation[ARRAYSIZE(m_AnimationData)];
            UINT Reason;

            UNREFERENCED_PARAMETER(Current);
            {
                std::lock_guard Lock(m_Lock);
                Reason = m_ShowReason;
                CopyMemory(Animation, m_AnimationData, sizeof(Animation));
            }
            PublishStartVisibility(VisibilityShowing, Reason, TrayBottom, Animation);
            return S_OK;
        }

        HRESULT
        OnViewShown(
            _In_ ish::SingleViewExperience *Current) override
        {
            UNREFERENCED_PARAMETER(Current);
            m_Shown.Invoke(Identity(), static_cast<IInspectable *>(nullptr));
            return S_OK;
        }

        HRESULT
        OnSetForegroundFailed(
            _In_ ish::SingleViewExperience *Current) override
        {
            UNREFERENCED_PARAMETER(Current);
            m_ForegroundFailed.Invoke(Identity(), static_cast<IInspectable *>(nullptr));
            return S_OK;
        }

        HRESULT
        OnViewHidden(
            _In_ ish::SingleViewExperience *Current) override
        {
            UNREFERENCED_PARAMETER(Current);
            m_Hidden.Invoke(Identity(), static_cast<IInspectable *>(nullptr));
            return S_OK;
        }

        /* The launch result reaches its handlers on the shell thread, whatever thread the activation finished on */
        HRESULT
        OnApplicationActivated(
            _In_ ish::SingleViewExperience *Current,
            _In_ HRESULT Result) override
        {
            UNREFERENCED_PARAMETER(Current);
            return PostToShellThread(LaunchResultMessage, static_cast<LPARAM>(Result));
        }

    private:
        rt::ComPtr<ish::SingleViewExperience>
        Experience() noexcept
        {
            std::lock_guard Lock(m_Lock);
            return m_Experience;
        }

        /* Messages tagged with this manager, so other Start managers on the same thread ignore them */
        HRESULT
        PostToShellThread(
            _In_ UINT Message,
            _In_ LPARAM Value) noexcept
        {
            rt::ComPtr<IImmersiveWindowMessageService> Service;
            {
                std::lock_guard Lock(m_Lock);
                Service = m_Messages;
            }
            if (!Service)
                return RO_E_CLOSED;
            return Service->PostMessageW(Message, reinterpret_cast<WPARAM>(Identity()), Value);
        }

        HRESULT
        StartThemeChanged(
            _In_ ThemeUpdate Type) noexcept
        {
            return ReactivateHelper(L"OnStartThemeChanged", Type);
        }

        /*
         * Hands Start a named reactivation with one value. The view has no reactivation channel yet, so
         * this only checks that there is a view to tell.
         */
        HRESULT
        ReactivateHelper(
            _In_ PCWSTR Name,
            _In_ UINT Value) noexcept
        {
            UNREFERENCED_PARAMETER(Name);
            UNREFERENCED_PARAMETER(Value);
            if (!Experience())
                return RO_E_CLOSED;
            return S_OK;
        }

        /*
         * Start's window spans the launcher monitor's full width and the work area's height; the host
         * draws the menu inside it. With the taskbar set to auto-hide, the height is what the taskbar
         * would leave if it were up, so Start does not slide under it.
         */
        HRESULT
        GetMonitorInformation(
            _Out_ RECT *Bounds,
            _Out_ TrayPlace *Tray) noexcept
        {
            rt::ComPtr<IServiceProvider> Shell;
            rt::ComPtr<IImmersiveLauncher> Launcher;
            rt::ComPtr<IImmersiveMonitor> Monitor;
            HMONITOR Handle = nullptr;
            MONITORINFO Info;
            HWND TrayWindow;
            TrayPlace Place;
            LONG Thickness;
            bool Found = false;
            RECT Area;

            *Bounds = {};
            *Tray = TrayBottom;
            {
                std::lock_guard Lock(m_Lock);
                Shell = m_Shell;
            }
            if (!Shell)
                return RO_E_CLOSED;
            if (SUCCEEDED(Shell->QueryService(SID_LauncherService, __uuidof(IImmersiveLauncher), Launcher.PutVoid())) &&
                SUCCEEDED(Launcher->GetMonitor(Monitor.Put())))
            {
                Monitor->GetHandle(&Handle);
            }

            /* The launcher has no monitor until someone connects it to one; Start then opens on the primary */
            if (!Handle)
                Handle = MonitorFromWindow(nullptr, MONITOR_DEFAULTTOPRIMARY);

            Info.cbSize = sizeof(Info);
            if (!GetMonitorInfoW(Handle, &Info))
                return E_UNEXPECTED;
            if (Monitor)
                Monitor->GetWorkArea(&Info.rcWork);

            /* The taskbar window stands in for the edge UI service, which has not been written yet */
            TrayWindow = FindWindowW(L"Shell_TrayWnd", nullptr);
            if (TrayWindow)
                Found = TrayOnMonitor(TrayWindow, &Info.rcMonitor, &Place, &Thickness);
            if (!Found)
                Place = TrayPlaceOf(&Info.rcMonitor, &Info.rcWork);

            if (TrayWindow && GetPropW(TrayWindow, L"IsAutoHideEnabled"))
                Area = Found ? AutoHideWorkArea(&Info.rcMonitor, Place, Thickness) : Info.rcMonitor;
            else
                Area = Info.rcWork;

            Bounds->left = Info.rcMonitor.left;
            Bounds->right = Info.rcMonitor.right;
            Bounds->top = Area.top;
            Bounds->bottom = Area.bottom;
            *Tray = Place;
            return S_OK;
        }

        HRESULT
        PositionMenu(
            _In_ ish::SingleViewExperience *Current,
            _In_ DWORD Flags) noexcept
        {
            RECT Bounds;
            TrayPlace Tray;
            HRESULT Status;

            Status = GetMonitorInformation(&Bounds, &Tray);
            if (FAILED(Status))
                return Status;
            if (Current->HasView())
            {
                Status = Current->SetPosition(&Bounds);
                if (FAILED(Status))
                    return Status;
            }
            if (Flags & PositionPublish)
                PublishStartVisibility(VisibilityMoved, 0, Tray);
            return S_OK;
        }

        /* The delayed half of a hide; the cloak itself happens on the shell thread, unless a show came first */
        static VOID
        CALLBACK
        CloakTimerCallback(
            _Inout_ PTP_CALLBACK_INSTANCE Instance,
            _Inout_opt_ PVOID Context,
            _Inout_ PTP_TIMER Timer)
        {
            auto *Self = static_cast<StartExperienceManager *>(Context);

            UNREFERENCED_PARAMETER(Instance);
            UNREFERENCED_PARAMETER(Timer);
            {
                std::lock_guard Lock(Self->m_Lock);
                if (!Self->m_DelayedCloak)
                    return;
            }
            Self->PostToShellThread(PendingCloakMessage, 0);
        }

        std::mutex m_Lock;
        rt::ComPtr<IServiceProvider> m_Shell;
        rt::ComPtr<ish::SingleViewExperience> m_Experience;
        rt::ComPtr<IImmersiveWindowMessageService> m_Messages;
        rt::ComPtr<PriorityBoostHelper> m_Boost;
        DWORD m_MessageCookies[5] = {};
        ish::Site m_Site;
        PTP_TIMER m_CloakTimer = nullptr;
        UINT m_ShowReason = 0;
        bool m_DelayedCloak = false;
        bool m_SuspensionHeld = false;
        UINT64 m_AnimationData[3] = {};
        SIZE m_StartSize = {};
        StartEvent<IStartExperienceEventHandler> m_Shown;
        StartEvent<IStartExperienceEventHandler> m_Hidden;
        StartEvent<IStartExperienceEventHandler> m_Destroyed;
        StartEvent<IStartExperienceEventHandler> m_NotifyFocus;
        StartEvent<IStartExperienceEventHandler> m_DismissRequested;
        StartEvent<IStartExperienceEventHandler> m_CortanaTransition;
        StartEvent<IStartExperienceEventHandler> m_ForegroundFailed;
        StartEvent<IStartExperienceResultHandler> m_LaunchResult;
    };

    /* StartExperienceManagerFactory: what the shell experience manager factory asks for Start */
    class StartExperienceFactory final : public ish::Object<StartExperienceFactory, IIndividualExperienceManagerFactory>
    {
    public:
        HRESULT
        Initialize() noexcept
        {
            return S_OK;
        }

        STDMETHODIMP
        GetExperienceManager(
            IServiceProvider *Shell,
            IInspectable **Manager) override
        {
            rt::ComPtr<StartExperienceManager> Created;
            HRESULT Status;

            if (!Manager)
                return E_POINTER;
            *Manager = nullptr;
            if (!Shell)
                return E_INVALIDARG;
            Created.Attach(new (std::nothrow) StartExperienceManager());
            if (!Created)
                return E_OUTOFMEMORY;
            Status = Created->Initialize(Shell);
            if (FAILED(Status))
            {
                Created->Close();
                return Status;
            }
            *Manager = static_cast<IStartExperienceManager *>(Created.Detach());
            return S_OK;
        }
    };
}

HRESULT
CreateStartExperienceFactory(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept
{
    return ish::CreateInstanceOf<StartExperienceFactory>(Iid, Result);
}
