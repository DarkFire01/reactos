/*
 * PROJECT:     ReactOS Immersive Shell
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Search experience manager: activates, positions, bands and cloaks the SearchHost view
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "search.hpp"
#include <singleview.hpp>
#include <windows.applicationmodel.activation.h>
#include <span>
#include <string>

namespace
{
    namespace wf = ABI::Windows::Foundation;
    namespace wam = ABI::Windows::ApplicationModel::Activation;

    constexpr WCHAR SearchExperienceId[] = L"Windows.Internal.ShellExperience.SearchApp";

    /* SearchAppIdentity::GetSearchAUMID, used when no app extension names the Search app */
    constexpr WCHAR SearchHostAumid[] = L"Microsoft.Windows.Search_cw5n1h2txyewy!CortanaUI";

    /* ZBID_IMMERSIVE_MOGO and ZBID_IMMERSIVE_SEARCH */
    constexpr DWORD MoGoBand = 6;
    constexpr DWORD SearchBand = 13;

    /* Due times of the manager's timers, in milliseconds */
    constexpr LONGLONG HideRequestedMs = 750;
    constexpr LONGLONG VisibilityChangedMs = 500;
    constexpr LONGLONG UnboostMs = 30000;
    constexpr LONGLONG ActivationTimeoutMs = 120000;
    constexpr LONGLONG PrelaunchDeferralMs = 300000;

    /* The messages the manager posts to its own thread; the first carries one of the work codes below */
    constexpr UINT WorkMessage = WM_USER + 1;
    constexpr UINT LaunchResultMessage = WM_USER + 2;

    enum WorkCode : LPARAM
    {
        WorkAppTransition = 0,
        WorkDeferralComplete = 1,
        WorkDeferredSuspension = 2,
        WorkResetActivationTimeout = 3,
        WorkUnboost = 4,
        WorkHideRequested = 6,
        WorkStartBoxShown = 8,
        WorkVisibilityChanged = 9,
        WorkPrelaunchDeferral = 14,
        WorkHideFromApp = 15,
        WorkViewCreated = 0x100,
        WorkViewDestroyed = 0x101
    };

    /* SearchAppState */
    enum class SearchState : UINT
    {
        Initial = 0,
        Prelaunching = 1,
        Activating = 2,
        Shown = 3,
        Uncloaked = 5,
        Hidden = 6,
        PrelaunchedHidden = 7,
        StartBoxActivating = 8,
        Hiding = 9,
        HiddenAwaitingSuspension = 10,
        HideRequested = 11,
        ViewDestroyed = 12
    };

    /* SearchAppActivationMode */
    constexpr INT ActivationNormal = 0;
    constexpr INT ActivationWithStart = 1;

    /* The view navigation levels of IViewWrapper::Navigate */
    enum class ViewLevel : UINT
    {
        Suspended = 1,
        Background = 3,
        Visible = 4
    };

    /* EDGEUI_TRAYSTUCKPLACE */
    enum TrayEdge : DWORD
    {
        EdgeLeft = 0,
        EdgeTop = 1,
        EdgeRight = 2,
        EdgeBottom = 3
    };

    /* TaskbarSearchMode */
    constexpr DWORD SearchModeHidden = 0;
    constexpr DWORD SearchModeBox = 2;

    /* TaskbarAlignment */
    constexpr DWORD AlignCenter = 1;

    FILETIME
    DueIn(
        _In_ LONGLONG Milliseconds)
    {
        ULARGE_INTEGER Due;
        FILETIME Time;

        Due.QuadPart = static_cast<ULONGLONG>(-(Milliseconds * 10000));
        Time.dwLowDateTime = Due.LowPart;
        Time.dwHighDateTime = Due.HighPart;
        return Time;
    }

    RECT
    RectFromFloat(
        _In_ const wf::Rect &Value)
    {
        RECT Result;

        Result.left = static_cast<LONG>(Value.X);
        Result.top = static_cast<LONG>(Value.Y);
        Result.right = static_cast<LONG>(Value.X + Value.Width);
        Result.bottom = static_cast<LONG>(Value.Y + Value.Height);
        return Result;
    }

    wf::Rect
    FloatFromRect(
        _In_ const RECT &Value)
    {
        wf::Rect Result;

        Result.X = static_cast<FLOAT>(Value.left);
        Result.Y = static_cast<FLOAT>(Value.top);
        Result.Width = static_cast<FLOAT>(Value.right - Value.left);
        Result.Height = static_cast<FLOAT>(Value.bottom - Value.top);
        return Result;
    }

    std::wstring
    TextOf(
        _In_opt_ HSTRING Value)
    {
        UINT32 Length = 0;
        PCWSTR Buffer = WindowsGetStringRawBuffer(Value, &Length);

        if (!Buffer)
            return {};
        return std::wstring(Buffer, Length);
    }

    HRESULT
    MakeHString(
        _In_ const std::wstring &Value,
        _Outptr_result_maybenull_ HSTRING *Result)
    {
        *Result = nullptr;
        return WindowsCreateString(Value.c_str(), static_cast<UINT32>(Value.size()), Result);
    }

    /* Sets a named event someone else created, if it exists */
    VOID
    SetExistingEvent(
        _In_ PCWSTR Name)
    {
        HANDLE Event = OpenEventW(EVENT_MODIFY_STATE, FALSE, Name);

        if (Event)
        {
            SetEvent(Event);
            CloseHandle(Event);
        }
    }

    DWORD
    ReadUserDword(
        _In_ PCWSTR Key,
        _In_ PCWSTR Value,
        _In_ DWORD Default)
    {
        DWORD Data = 0;
        DWORD Size = sizeof(Data);

        if (RegGetValueW(HKEY_CURRENT_USER, Key, Value, RRF_RT_REG_DWORD, nullptr, &Data, &Size) != ERROR_SUCCESS)
            return Default;
        return Data;
    }

    /* Handlers for one event of the manager; a snapshot is taken so a handler may unsubscribe itself */
    template <class Handler>
    class SearchEvent
    {
    public:
        HRESULT
        Add(
            _In_ Handler *Target,
            _Out_ EventRegistrationToken *Token)
        {
            if (!Target || !Token)
                return E_INVALIDARG;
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
            _In_ ICortanaExperienceManager *Sender,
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

    /*
     * The WindowsUdk.UI.Shell contract SearchHost reads from its activation. On Windows the event
     * arguments travel to the app through the activation property set.
     */
    struct ISearchAppHost;
    struct ISearchAppActivatedEventArgs;

    /* TypedEventHandler<SearchAppHost, SearchAppActivatedEventArgs> */
    struct __declspec(uuid("614e6e4a-9699-541c-bc5a-0fd4340d816a")) __declspec(novtable) ISearchReactivatedHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(ISearchAppHost *Sender, ISearchAppActivatedEventArgs *Args) = 0;
    };

    /* TypedEventHandler<SearchAppHost, IInspectable> */
    struct __declspec(uuid("379a87da-9e4a-5f6d-95c2-78a657169231")) __declspec(novtable) ISearchHostEventHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(ISearchAppHost *Sender, IInspectable *Args) = 0;
    };

    struct __declspec(uuid("1398c818-98a9-5574-b4c9-102050318c07")) __declspec(novtable) ISearchAppHost : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_Reactivated(ISearchReactivatedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Reactivated(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("59c4753f-91f1-5e51-8fa4-17f5a37418e4")) __declspec(novtable) ISearchAppHost2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE ReportReactivationComplete() = 0;
    };

    struct __declspec(uuid("f515031f-9ec4-5a03-bcec-a922ae2aa5f0")) __declspec(novtable) ISearchAppHost3 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_SearchBoxPlacementMargin(DOUBLE *Margin) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_SearchBoxPlacementMarginChanged(ISearchHostEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_SearchBoxPlacementMarginChanged(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("df0bf3cd-5369-50bf-95da-7c9e016e234a")) __declspec(novtable) ISearchAppHost4 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE ReportReactivationCompleteWithSessionId(HSTRING SessionId) = 0;
    };

    struct __declspec(uuid("afdb661f-bfb4-59cd-9bc1-4bd3a5d7de9d")) __declspec(novtable) ISearchAppHost5 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE RequestResizeView(wf::Size Size) = 0;
    };

    struct __declspec(uuid("836317fb-958d-5cb5-915f-3ce89aceeca9")) __declspec(novtable) ISearchAppActivatedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_LaunchSourceTelemetryId(HSTRING *Source) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ActivationMode(INT *Mode) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SearchBoxPlacement(wf::IReference<wf::Rect> **Placement) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetDeferral(wf::IDeferral **Deferral) = 0;
    };

    struct __declspec(uuid("ec0e7797-feee-5ff2-b6c4-694c0180fc4c")) __declspec(novtable) ISearchAppActivatedEventArgs2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Host(ISearchAppHost **Host) = 0;
    };

    /* Windows.Foundation.IReference<Rect> holding one placement */
    class BoxedRect final : public rt::Object<BoxedRect, wf::IReference<wf::Rect>>
    {
    public:
        explicit BoxedRect(
            _In_ const wf::Rect &Value) noexcept : m_Value(Value)
        {
        }

        static constexpr std::wstring_view
        ClassName() noexcept
        {
            return L"Windows.Foundation.IReference`1<Windows.Foundation.Rect>";
        }

        STDMETHODIMP
        get_Value(
            wf::Rect *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Value;
            return S_OK;
        }

    private:
        wf::Rect m_Value;
    };

    /* Windows.Foundation.Deferral; completing it tells the manager through IDeferralMessage */
    class SearchDeferral final : public rt::Object<SearchDeferral, wf::IDeferral, wf::IClosable>
    {
    public:
        explicit SearchDeferral(
            _In_opt_ IWeakReference *Owner) noexcept : m_Owner(Owner)
        {
        }

        static constexpr std::wstring_view
        ClassName() noexcept
        {
            return L"Windows.Foundation.Deferral";
        }

        STDMETHODIMP
        Complete() override
        {
            rt::ComPtr<IWeakReference> Owner;
            rt::ComPtr<IDeferralMessage> Target;
            {
                std::lock_guard Lock(m_Lock);
                Owner = std::move(m_Owner);
            }
            if (!Owner)
                return S_OK;
            if (SUCCEEDED(Owner->Resolve(__uuidof(IDeferralMessage), reinterpret_cast<IInspectable **>(Target.Put()))) && Target)
                Target->PostDeferralMessage();
            return S_OK;
        }

        STDMETHODIMP
        Close() override
        {
            return Complete();
        }

    private:
        std::mutex m_Lock;
        rt::ComPtr<IWeakReference> m_Owner;
    };

    class SearchAppHost;

    /* WindowsUdk.UI.Shell.SearchAppActivatedEventArgs */
    class SearchActivatedArgs final
        : public rt::Object<SearchActivatedArgs, ISearchAppActivatedEventArgs, ISearchAppActivatedEventArgs2, wam::IActivatedEventArgs,
                            wam::ILaunchActivatedEventArgs, wam::IPrelaunchActivatedEventArgs>
    {
    public:
        SearchActivatedArgs(
            _In_ std::wstring LaunchSource,
            _In_ INT Mode,
            _In_opt_ const wf::Rect *Placement,
            _In_opt_ IWeakReference *DeferralOwner,
            _In_ bool Prelaunch,
            _In_ std::wstring Arguments,
            _In_opt_ ISearchAppHost *Host) noexcept
            : m_LaunchSource(std::move(LaunchSource)),
              m_Mode(Mode),
              m_DeferralOwner(DeferralOwner),
              m_Prelaunch(Prelaunch),
              m_Arguments(std::move(Arguments)),
              m_Host(Host)
        {
            if (Placement)
                m_Placement = rt::Adopt(new (std::nothrow) BoxedRect(*Placement));
        }

        static constexpr std::wstring_view
        ClassName() noexcept
        {
            return L"WindowsUdk.UI.Shell.SearchAppActivatedEventArgs";
        }

        const std::wstring &
        Arguments() const noexcept
        {
            return m_Arguments;
        }

        STDMETHODIMP
        get_LaunchSourceTelemetryId(
            HSTRING *Source) override
        {
            if (!Source)
                return E_POINTER;
            return MakeHString(m_LaunchSource, Source);
        }

        STDMETHODIMP
        get_ActivationMode(
            INT *Mode) override
        {
            if (!Mode)
                return E_POINTER;
            *Mode = m_Mode;
            return S_OK;
        }

        STDMETHODIMP
        get_SearchBoxPlacement(
            wf::IReference<wf::Rect> **Placement) override
        {
            if (!Placement)
                return E_POINTER;
            *Placement = rt::ComPtr<wf::IReference<wf::Rect>>(m_Placement.Get()).Detach();
            return S_OK;
        }

        /* Only a prelaunch activation carries a deferral owner; the others hand out a deferral that does nothing */
        STDMETHODIMP
        GetDeferral(
            wf::IDeferral **Deferral) override
        {
            if (!Deferral)
                return E_POINTER;
            *Deferral = static_cast<wf::IDeferral *>(new (std::nothrow) SearchDeferral(m_DeferralOwner.Get()));
            return *Deferral ? S_OK : E_OUTOFMEMORY;
        }

        STDMETHODIMP
        get_Host(
            ISearchAppHost **Host) override
        {
            if (!Host)
                return E_POINTER;
            *Host = rt::ComPtr<ISearchAppHost>(m_Host.Get()).Detach();
            return S_OK;
        }

        STDMETHODIMP
        get_Kind(
            wam::ActivationKind *Kind) override
        {
            if (!Kind)
                return E_POINTER;
            *Kind = wam::ActivationKind_Launch;
            return S_OK;
        }

        STDMETHODIMP
        get_PreviousExecutionState(
            wam::ApplicationExecutionState *State) override
        {
            if (!State)
                return E_POINTER;
            *State = wam::ApplicationExecutionState_NotRunning;
            return S_OK;
        }

        STDMETHODIMP
        get_SplashScreen(
            wam::ISplashScreen **Screen) override
        {
            if (!Screen)
                return E_POINTER;
            *Screen = nullptr;
            return S_OK;
        }

        STDMETHODIMP
        get_Arguments(
            HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            return MakeHString(m_Arguments, Value);
        }

        /* The host has no tile id and hands back an empty string */
        STDMETHODIMP
        get_TileId(
            HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return S_OK;
        }

        STDMETHODIMP
        get_PrelaunchActivated(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Prelaunch;
            return S_OK;
        }

    private:
        std::wstring m_LaunchSource;
        INT m_Mode;
        rt::ComPtr<wf::IReference<wf::Rect>> m_Placement;
        rt::ComPtr<IWeakReference> m_DeferralOwner;
        bool m_Prelaunch;
        std::wstring m_Arguments;
        rt::ComPtr<ISearchAppHost> m_Host;
    };

    /*
     * WindowsUdk.UI.Shell.SearchAppHost: the channel SearchHost reports back on. The reactivation
     * reports reach the manager through the callbacks it sets.
     */
    class SearchAppHost final
        : public rt::Object<SearchAppHost, ISearchAppHost, ISearchAppHost2, ISearchAppHost3, ISearchAppHost4, ISearchAppHost5>
    {
    public:
        static constexpr std::wstring_view
        ClassName() noexcept
        {
            return L"WindowsUdk.UI.Shell.SearchAppHost";
        }

        VOID
        SetReportCallbacks(
            _In_ std::function<void()> Completed,
            _In_ std::function<void(const std::wstring &)> CompletedWithSession) noexcept
        {
            std::lock_guard Lock(m_Lock);
            m_Completed = std::move(Completed);
            m_CompletedWithSession = std::move(CompletedWithSession);
        }

        /* Raises Reactivated; false when nobody listens, so the caller activates the app instead */
        bool
        RaiseReactivated(
            _In_ ISearchAppActivatedEventArgs *Args) noexcept
        {
            std::vector<rt::ComPtr<ISearchReactivatedHandler>> Snapshot;
            {
                std::lock_guard Lock(m_Lock);
                try
                {
                    for (auto &Item : m_Reactivated)
                        Snapshot.push_back(Item.second);
                }
                catch (...)
                {
                    return false;
                }
            }
            for (auto &Handler : Snapshot)
                Handler->Invoke(static_cast<ISearchAppHost *>(this), Args);
            return !Snapshot.empty();
        }

        VOID
        SetPlacementMargin(
            _In_ DOUBLE Margin) noexcept
        {
            std::vector<rt::ComPtr<ISearchHostEventHandler>> Snapshot;
            {
                std::lock_guard Lock(m_Lock);
                m_Margin = Margin;
                try
                {
                    for (auto &Item : m_MarginChanged)
                        Snapshot.push_back(Item.second);
                }
                catch (...)
                {
                    return;
                }
            }
            for (auto &Handler : Snapshot)
                Handler->Invoke(static_cast<ISearchAppHost *>(this), nullptr);
        }

        STDMETHODIMP
        add_Reactivated(
            ISearchReactivatedHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return AddTo(m_Reactivated, Handler, Token);
        }

        STDMETHODIMP
        remove_Reactivated(
            EventRegistrationToken Token) override
        {
            return RemoveFrom(m_Reactivated, Token);
        }

        STDMETHODIMP
        ReportReactivationComplete() override
        {
            std::function<void()> Callback;
            {
                std::lock_guard Lock(m_Lock);
                Callback = m_Completed;
            }
            if (Callback)
                Callback();
            return S_OK;
        }

        STDMETHODIMP
        get_SearchBoxPlacementMargin(
            DOUBLE *Margin) override
        {
            if (!Margin)
                return E_POINTER;
            std::lock_guard Lock(m_Lock);
            *Margin = m_Margin;
            return S_OK;
        }

        STDMETHODIMP
        add_SearchBoxPlacementMarginChanged(
            ISearchHostEventHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return AddTo(m_MarginChanged, Handler, Token);
        }

        STDMETHODIMP
        remove_SearchBoxPlacementMarginChanged(
            EventRegistrationToken Token) override
        {
            return RemoveFrom(m_MarginChanged, Token);
        }

        STDMETHODIMP
        ReportReactivationCompleteWithSessionId(
            HSTRING SessionId) override
        {
            std::function<void(const std::wstring &)> Callback;
            {
                std::lock_guard Lock(m_Lock);
                Callback = m_CompletedWithSession;
            }
            if (Callback)
                Callback(TextOf(SessionId));
            return S_OK;
        }

        /* The host ignores resize requests */
        STDMETHODIMP
        RequestResizeView(
            wf::Size Size) override
        {
            UNREFERENCED_PARAMETER(Size);
            return S_OK;
        }

    private:
        template <class Handler>
        HRESULT
        AddTo(
            _Inout_ std::vector<std::pair<INT64, rt::ComPtr<Handler>>> &List,
            _In_ Handler *Target,
            _Out_ EventRegistrationToken *Token)
        {
            if (!Target || !Token)
                return E_INVALIDARG;
            std::lock_guard Lock(m_Lock);
            try
            {
                List.emplace_back(++m_LastToken, Target);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            Token->value = m_LastToken;
            return S_OK;
        }

        template <class Handler>
        HRESULT
        RemoveFrom(
            _Inout_ std::vector<std::pair<INT64, rt::ComPtr<Handler>>> &List,
            _In_ EventRegistrationToken Token)
        {
            std::lock_guard Lock(m_Lock);
            auto Item = std::find_if(List.begin(), List.end(), [&Token](const auto &Each) { return Each.first == Token.value; });
            if (Item != List.end())
                List.erase(Item);
            return S_OK;
        }

        std::mutex m_Lock;
        std::vector<std::pair<INT64, rt::ComPtr<ISearchReactivatedHandler>>> m_Reactivated;
        std::vector<std::pair<INT64, rt::ComPtr<ISearchHostEventHandler>>> m_MarginChanged;
        std::function<void()> m_Completed;
        std::function<void(const std::wstring &)> m_CompletedWithSession;
        DOUBLE m_Margin = 0.0;
        INT64 m_LastToken = 0;
    };

    /* Windows.Internal.Shell.Experience.CortanaShownEventArgs */
    class ShownEventArgs final : public rt::Object<ShownEventArgs, ICortanaShownEventArgs>
    {
    public:
        ShownEventArgs(
            _In_ const wf::Rect &Rect,
            _In_ bool PostVisibility) noexcept : m_Rect(Rect), m_PostVisibility(PostVisibility)
        {
        }

        static constexpr std::wstring_view
        ClassName() noexcept
        {
            return L"Windows.Internal.Shell.Experience.CortanaShownEventArgs";
        }

        STDMETHODIMP
        get_RectInCortanaVisibleMonitor(
            wf::Rect *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Rect;
            return S_OK;
        }

        STDMETHODIMP
        get_ShouldPostSearchVisibility(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_PostVisibility;
            return S_OK;
        }

    private:
        wf::Rect m_Rect;
        bool m_PostVisibility;
    };

    /*
     * MonitorInfo of SearchAppPositionerHelpers. TaskbarLayout is not there yet, so the search mode and
     * alignment come from the user's taskbar settings and the search button bounds from the anchor.
     */
    struct MonitorLayout
    {
        RECT Monitor;
        RECT Work;
        DWORD Edge;
        INT Dpi;
        RECT Button;
        DWORD Alignment;
        DWORD SearchMode;
    };

    /* StartSearchSharedUtils::GetSharedStartSearchWindowHeight, in DIPs */
    INT
    SharedSearchWindowHeight(
        _In_ INT WorkHeight)
    {
        if (WorkHeight <= 0)
            return 558;

        const INT Usable = WorkHeight - 24;
        static constexpr INT Steps[] = { 726, 670, 614, 558 };
        for (INT Step : Steps)
        {
            if (Usable >= Step)
                return Step;
        }
        return (Usable < 312) ? 312 : Usable;
    }

    INT
    Scale(
        _In_ INT Value,
        _In_ INT Dpi)
    {
        return MulDiv(Value, Dpi, 96);
    }

    /* SearchBoxOnTaskbarSearchAppPositioner */
    class SearchPositioner
    {
    public:
        MonitorLayout
        Extract(
            _In_ const RECT &Anchor) const
        {
            MonitorLayout Layout = {};
            MONITORINFO Info = {};
            HMONITOR Handle = MonitorFromRect(&Anchor, MONITOR_DEFAULTTONEAREST);
            HWND Tray;
            HDC Screen;

            Info.cbSize = sizeof(Info);
            GetMonitorInfoW(Handle, &Info);
            Layout.Monitor = Info.rcMonitor;
            Layout.Work = Info.rcWork;
            Layout.Edge = EdgeBottom;

            Tray = FindWindowW(L"Shell_TrayWnd", nullptr);
            if (Tray)
                Layout.Edge = EdgeOfTray(Tray, Layout.Monitor);
            if (Tray && GetPropW(Tray, L"IsAutoHideEnabled"))
                Layout.Work = AutoHideWork(Tray, Layout.Monitor, Layout.Edge);

            Screen = GetDC(nullptr);
            Layout.Dpi = Screen ? GetDeviceCaps(Screen, LOGPIXELSY) : 96;
            if (Screen)
                ReleaseDC(nullptr, Screen);
            if (Layout.Dpi <= 0)
                Layout.Dpi = 96;

            Layout.Button = Anchor;
            Layout.Alignment = ReadUserDword(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced", L"TaskbarAl", AlignCenter);
            Layout.SearchMode = ReadUserDword(L"Software\\Microsoft\\Windows\\CurrentVersion\\Search", L"SearchboxTaskbarMode", 1);
            return Layout;
        }

        bool
        IsSearchBoxOnTaskbarMode(
            _In_ const RECT &Anchor) const
        {
            return Extract(Anchor).SearchMode == SearchModeBox;
        }

        /* CalculateTaskbarSearchBoxRect stands on TaskbarLayout; the search button bounds take its place */
        wf::Rect
        GetTaskbarSearchBoxRect(
            _In_ const RECT &Anchor) const
        {
            return FloatFromRect(Extract(Anchor).Button);
        }

        /* GetAppRectAndClippingRegion without the clipping region */
        RECT
        GetAppRect(
            _In_ const RECT &Anchor,
            _In_ INT Mode,
            _In_ bool FindInStart) const
        {
            const MonitorLayout Layout = Extract(Anchor);
            const bool RightToLeft = (GetWindowLongW(GetDesktopWindow(), GWL_EXSTYLE) & WS_EX_LAYOUTRTL) != 0 || GetSystemMetrics(SM_MIDEASTENABLED);

            if (!FindInStart && Mode == ActivationNormal && Layout.Edge == EdgeBottom && Layout.SearchMode != SearchModeHidden)
                return SearchBoxRect(Layout, RightToLeft);
            return PopupRect(Layout, Anchor, RightToLeft);
        }

    private:
        static DWORD
        EdgeOfTray(
            _In_ HWND Tray,
            _In_ const RECT &Monitor)
        {
            RECT Window;
            RECT Common;

            if (!GetWindowRect(Tray, &Window) || !IntersectRect(&Common, &Window, &Monitor))
                return EdgeBottom;
            if (Window.right - Window.left >= Window.bottom - Window.top)
                return (Window.top + Window.bottom < Monitor.top + Monitor.bottom) ? EdgeTop : EdgeBottom;
            return (Window.left + Window.right < Monitor.left + Monitor.right) ? EdgeLeft : EdgeRight;
        }

        static RECT
        AutoHideWork(
            _In_ HWND Tray,
            _In_ const RECT &Monitor,
            _In_ DWORD Edge)
        {
            RECT Window = {};
            RECT Work = Monitor;

            GetWindowRect(Tray, &Window);
            switch (Edge)
            {
                case EdgeLeft:
                    Work.left += Window.right - Window.left;
                    break;
                case EdgeTop:
                    Work.top += Window.bottom - Window.top;
                    break;
                case EdgeRight:
                    Work.right -= Window.right - Window.left;
                    break;
                default:
                    Work.bottom -= Window.bottom - Window.top;
                    break;
            }
            return Work;
        }

        static bool
        CrossesSide(
            _In_ const RECT &App,
            _In_ const RECT &Screen)
        {
            return App.left < Screen.left || App.right > Screen.right;
        }

        /* GetCenterModeSearchRect; the search box layout runs down to the monitor's edge */
        static RECT
        CenterRect(
            _In_ const MonitorLayout &Layout,
            _In_ INT Width,
            _In_ INT Height,
            _In_ bool BoxMode)
        {
            const LONG Bottom = BoxMode ? Layout.Monitor.bottom : Layout.Work.bottom;
            RECT Result;

            Result.left = Layout.Monitor.left + (Layout.Monitor.right - Layout.Monitor.left - Width) / 2;
            Result.right = Result.left + Width;
            Result.top = Bottom - Height;
            Result.bottom = Bottom;
            return Result;
        }

        /* GetSearchBoxOnTaskbarAppRectAndClippingRegion */
        static RECT
        SearchBoxRect(
            _In_ const MonitorLayout &Layout,
            _In_ bool RightToLeft)
        {
            const bool BoxMode = Layout.SearchMode == SearchModeBox;
            const INT WorkHeight = MulDiv(Layout.Work.bottom - Layout.Work.top, 96, Layout.Dpi);
            const INT Width = Scale(800, Layout.Dpi);
            INT Height = Scale(SharedSearchWindowHeight(WorkHeight) + 24, Layout.Dpi);
            RECT Screen;
            RECT App;
            RECT Result;

            if (BoxMode)
                Height += Layout.Button.bottom - Layout.Button.top;

            if (Layout.Alignment == AlignCenter)
            {
                App = CenterRect(Layout, Width, Height, BoxMode);
            }
            else
            {
                App.left = RightToLeft ? Layout.Monitor.right - Width : Layout.Monitor.left;
                App.right = App.left + Width;
                App.top = Layout.Work.bottom - Height;
                App.bottom = Layout.Work.bottom;
            }

            if (BoxMode)
            {
                Screen = Layout.Monitor;
                if (CrossesSide(App, Screen))
                {
                    App = CenterRect(Layout, Width, Height, true);
                    if (CrossesSide(App, Screen))
                        App = CenterRect(Layout, Screen.right - Screen.left, Height, true);
                }
            }
            else
            {
                SetRect(&Screen, Layout.Monitor.left, Layout.Work.top, Layout.Monitor.right, Layout.Work.bottom);
            }

            if (!IntersectRect(&Result, &Screen, &App))
                SetRectEmpty(&Result);
            return Result;
        }

        /* The Start attached popup: a fixed size panel above the search button */
        static RECT
        PopupRect(
            _In_ const MonitorLayout &Layout,
            _In_ const RECT &Anchor,
            _In_ bool RightToLeft)
        {
            const bool Horizontal = Layout.Edge == EdgeTop || Layout.Edge == EdgeBottom;
            const INT MonitorWidth = MulDiv(Layout.Monitor.right - Layout.Monitor.left, 96, Layout.Dpi);
            INT WidthDip = (MonitorWidth >= 1024) ? 776 : 642;
            INT HeightDip = 648 + 12;
            RECT App;
            RECT Bounds;
            RECT Common;
            RECT Result;

            WidthDip += 24;
            if (!Horizontal)
                WidthDip += 12;
            if (Horizontal)
                HeightDip += 12;

            const INT Width = Scale(WidthDip, Layout.Dpi);
            const INT Height = (std::max)(Scale(HeightDip, Layout.Dpi), Scale(480, Layout.Dpi));
            const INT Gap = Scale(12, Layout.Dpi);

            App.left = RightToLeft ? Layout.Button.right + Gap - Width : Layout.Button.left - Gap;
            App.top = Layout.Work.bottom - Height;
            if (Layout.Alignment == AlignCenter)
                App.left = Layout.Monitor.left + (Layout.Monitor.right - Layout.Monitor.left - Width) / 2;
            App.right = App.left + Width;
            App.bottom = App.top + Height;

            /* An anchor the panel would cover pushes it up above the anchor */
            const LONG Reach = Layout.Button.bottom + Scale(40, Layout.Dpi) - Layout.Button.top;
            if (!IsRectEmpty(&Anchor) && IntersectRect(&Common, &Anchor, &App) && Layout.Monitor.bottom - Anchor.bottom <= Reach)
                OffsetRect(&App, 0, Anchor.top - App.bottom);

            SetRect(&Bounds, Layout.Monitor.left, Layout.Work.top, Layout.Monitor.right, Layout.Work.bottom);
            if (!IntersectRect(&Result, &Bounds, &App))
                SetRectEmpty(&Result);
            return Result;
        }
    };

    /* UndockedSearchAppExperienceManager */
    class SearchExperienceManager final
        : public rt::Object<SearchExperienceManager, ICortanaExperienceManager, IInitializeTrustedComponentForegroundControl, IDeferralMessage,
                            rt::Cloaked<IImmersiveWindowMessageNotification>, rt::Cloaked<IShellExperienceViewHandler>, rt::Cloaked<wf::IClosable>>
    {
    public:

        static constexpr std::wstring_view
        ClassName() noexcept
        {
            return L"Windows.Internal.Shell.Experience.CortanaExperienceManager";
        }

        static std::span<const IID>
        IidList() noexcept
        {
            static const IID List[] = { __uuidof(ICortanaExperienceManager), __uuidof(IWeakReferenceSource),
                                        __uuidof(IInitializeTrustedComponentForegroundControl), __uuidof(IDeferralMessage) };
            return List;
        }

        /* The manager stays on the thread that made it, as the host's does */
        bool
        Agile() noexcept
        {
            return false;
        }

        ~SearchExperienceManager()
        {
            for (PTP_TIMER &Timer : m_Timers)
            {
                if (Timer)
                    CloseThreadpoolTimer(Timer);
            }
        }

        /*
         * RuntimeClassInitialize: registers for the view and the shell thread messages, and reads whether
         * Search may only be dismissed explicitly.
         */
        HRESULT
        Initialize(
            _In_ IServiceProvider *Shell) noexcept
        {
            HSTRING_HEADER AumidHeader;
            HSTRING_HEADER ExperienceHeader;
            HSTRING Aumid;
            HSTRING Experience;
            HRESULT Status;

            for (size_t Index = 0; Index < ARRAYSIZE(m_Timers); Index++)
            {
                m_TimerContexts[Index] = { this, static_cast<TimerId>(Index) };
                m_Timers[Index] = CreateThreadpoolTimer(TimerCallback, &m_TimerContexts[Index], nullptr);
                if (!m_Timers[Index])
                    return HRESULT_FROM_WIN32(GetLastError());
            }

            m_Shell = Shell;
            Status = Shell->QueryService(SID_WindowMessageService, __uuidof(IImmersiveWindowMessageService), m_Messages.PutVoid());
            if (FAILED(Status))
                return Status;

            m_ResetTimeoutMessage = RegisterWindowMessageW(L"SearchAppExperienceManager.ResetActivationTimeoutPolicyMessage");
            m_DeferredSuspensionMessage = RegisterWindowMessageW(L"SearchAppExperienceManager.DeferredSuspensionMessage");
            const UINT Messages[] = { WorkMessage, LaunchResultMessage, m_ResetTimeoutMessage, m_DeferredSuspensionMessage };
            for (size_t Index = 0; Index < ARRAYSIZE(Messages); Index++)
            {
                if (!Messages[Index])
                    continue;
                Status = m_Messages->Register(Messages[Index], static_cast<IImmersiveWindowMessageNotification *>(this), &m_MessageCookies[Index]);
                if (FAILED(Status))
                    return Status;
            }

            m_ExplicitDismiss = ReadUserDword(L"Software\\Microsoft\\Windows\\CurrentVersion\\Search", L"ExplicitDismissEnabled", 0) != 0;

            Shell->QueryService(CLSID_ShellExperienceDispatcher, __uuidof(IShellPresentationOperations), m_Presentation.PutVoid());
            Status = Shell->QueryService(CLSID_ShellExperienceDispatcher, __uuidof(IShellExperienceDispatcher), m_Dispatcher.PutVoid());
            if (FAILED(Status))
                return Status;
            Status = WindowsCreateStringReference(SearchHostAumid, ARRAYSIZE(SearchHostAumid) - 1, &AumidHeader, &Aumid);
            if (SUCCEEDED(Status))
                Status = WindowsCreateStringReference(SearchExperienceId, ARRAYSIZE(SearchExperienceId) - 1, &ExperienceHeader, &Experience);
            if (FAILED(Status))
                return Status;
            return m_Dispatcher->RegisterForShellExperienceViewEvents(Aumid, nullptr, Experience, ExperienceRegisterFullTrust,
                                                                     static_cast<IShellExperienceViewHandler *>(this), &m_ViewToken);
        }

        /* Drops every registration; the dispatcher and the message service hold the manager until then */
        STDMETHODIMP
        Close() override
        {
            rt::ComPtr<IShellExperienceDispatcher> Dispatcher;
            rt::ComPtr<IImmersiveWindowMessageService> Messages;
            {
                std::lock_guard Lock(m_Lock);
                Dispatcher = std::move(m_Dispatcher);
                Messages = std::move(m_Messages);
                m_PendingView.Reset();
                m_Closed = true;
            }
            if (Dispatcher)
                Dispatcher->UnregisterForShellExperienceViewEvents(m_ViewToken);
            for (DWORD &Cookie : m_MessageCookies)
            {
                if (Cookie && Messages)
                    Messages->Unregister(Cookie);
                Cookie = 0;
            }
            for (PTP_TIMER Timer : m_Timers)
            {
                if (!Timer)
                    continue;
                SetThreadpoolTimer(Timer, nullptr, 0, 0);
                WaitForThreadpoolTimerCallbacks(Timer, TRUE);
            }
            m_Queue.Drain();
            m_View.Reset();
            m_Host.Reset();
            m_Foreground.Reset();
            m_Shell.Reset();
            m_Shown.Clear();
            m_Hidden.Clear();
            m_Destroyed.Clear();
            m_SuggestionsShown.Clear();
            m_SuggestionsHidden.Clear();
            m_ForegroundFailed.Clear();
            m_FocusNavigate.Clear();
            m_StartAndSearchDismiss.Clear();
            m_AppDismiss.Clear();
            m_AppTransition.Clear();
            m_TransitionCompleted.Clear();
            m_LaunchResult.Clear();
            m_DeviceLocked.Clear();
            m_DeviceUnlocked.Clear();
            m_NotifyRelaunch.Clear();
            m_WindowChanged.Clear();
            m_ActivationCompleted.Clear();
            return S_OK;
        }

        VOID
        FinalRelease() noexcept
        {
            Close();
        }

        /* Starts SearchHost hidden; a view that is already up only has the ready event set */
        STDMETHODIMP
        Prelaunch(
            boolean Enable) override
        {
            UNREFERENCED_PARAMETER(Enable);

            if (m_State == SearchState::Initial || m_State == SearchState::ViewDestroyed)
            {
                NewSession();
                ActivateAppAsync(true, SearchFocusNone, L"Hidden", ActivationNormal, std::wstring());
                return S_OK;
            }
            SetExistingEvent(L"ShellSearchReadyEvent");
            return S_OK;
        }

        /*
         * A protocol launch only uncloaks a view coming from Find in Start, a Start transition reports the
         * view as shown at once, and anything else activates Search with the query source as its launch source.
         */
        STDMETHODIMP
        Show(
            HSTRING Arguments,
            UINT Transition) override
        {
            const std::wstring Text = TextOf(Arguments);
            const std::wstring Source = ArgumentValue(Text, L"QuerySource", L"Unknown");

            if (Text.find(L"ProtocolLaunch") != std::wstring::npos)
            {
                m_FindInStart = false;
                if (Transition == CortanaTransitionFromFindInStart)
                    Uncloak();
                return S_OK;
            }
            if (Text.find(L"StartMode=AppTransition") != std::wstring::npos)
            {
                m_FindInStart = true;
                m_Mode = ActivationNormal;
                RaiseShown(false);
                return S_OK;
            }

            NewSession();
            ActivateAppAsync(false, SearchFocusTake, Source, ActivationNormal, ArgumentValue(Text, L"Arguments", L""));
            if (Transition == CortanaTransitionFromFindInStart)
                Uncloak();
            return S_OK;
        }

        /* Only the first rect is the anchor; a visible view moves at once */
        STDMETHODIMP
        SetPositioningAnchorRect(
            wf::Rect Anchor,
            wf::Rect Secondary) override
        {
            UNREFERENCED_PARAMETER(Secondary);

            m_Anchor = Anchor;
            if (!IsViewVisible())
                return S_OK;
            return PositionSearchAppWindow();
        }

        STDMETHODIMP
        ShowWithStart(
            boolean TakeFocus) override
        {
            return ShowWithStartWithFocusOption(TakeFocus ? SearchFocusStart : SearchFocusTake);
        }

        /* Search opened from Start's search box anchors to the launcher's monitor */
        STDMETHODIMP
        ShowWithStartWithFocusOption(
            UINT FocusOptions) override
        {
            NewSession();
            m_Anchor = LauncherMonitorRect();
            ActivateAppAsync(false, FocusOptions, L"StartButton", ActivationWithStart, std::wstring());
            return S_OK;
        }

        /* Moves a visible view, then tells SearchHost where the taskbar search box now sits */
        STDMETHODIMP
        WorkAreaMayHaveChanged() override
        {
            HRESULT Status;

            if (!IsViewVisible())
                return S_OK;
            Status = PositionSearchAppWindow();
            if (FAILED(Status))
                return Status;

            const RECT Anchor = RectFromFloat(m_Anchor);
            if (m_Positioner.IsSearchBoxOnTaskbarMode(Anchor) && m_Host)
                m_Host->SetPlacementMargin(m_Positioner.GetTaskbarSearchBoxRect(Anchor).X);
            return S_OK;
        }

        /*
         * A view already in the background only reports itself hidden. A visible one is hidden at once when
         * it came with Start or animations are off; otherwise SearchHost gets a moment to animate out.
         */
        STDMETHODIMP
        Hide() override
        {
            CancelTimer(TimerHideRequested);
            CancelTimer(TimerVisibilityChanged);
            if (!m_View)
                return IshNotReady;

            if (m_Level == ViewLevel::Background)
            {
                m_State = SearchState::Hidden;
                m_Hidden.Invoke(Self(), static_cast<IInspectable *>(nullptr));
                m_Anchor = {};
            }
            else if (!IsHideInProgress())
            {
                if (m_Mode == ActivationWithStart || !AreAnimationsEnabled())
                {
                    m_State = SearchState::Hiding;
                    HideView();
                }
                else
                {
                    /* RequestSearchAppToHide goes through the view coordinator, which is not there yet */
                    m_State = SearchState::HideRequested;
                    StartTimer(TimerHideRequested, HideRequestedMs);
                }
            }
            UnboostPriority();
            return S_OK;
        }

        /* SearchHost dismissing itself; the dismissal goes to Start too when Search came with it */
        STDMETHODIMP
        HideWithArgs(
            HSTRING Arguments) override
        {
            const std::wstring Text = TextOf(Arguments);
            HRESULT Status;

            if (!Arguments || Text.find(L"Source=SearchApp") == std::wstring::npos)
                return E_UNEXPECTED;

            CancelTimer(TimerHideRequested);
            CancelTimer(TimerVisibilityChanged);
            m_State = SearchState::Hiding;
            if (m_Mode == ActivationWithStart)
                m_StartAndSearchDismiss.Invoke(Self(), static_cast<IInspectable *>(nullptr));
            else
                m_AppDismiss.Invoke(Self(), static_cast<IInspectable *>(nullptr));
            Status = HideView();
            UnboostPriority();
            return Status;
        }

        STDMETHODIMP
        MinimizeToBoxMode() override
        {
            return S_OK;
        }

        STDMETHODIMP
        TakeKeyboardFocus() override
        {
            return BringToForeground();
        }

        STDMETHODIMP
        PrepareForAppTransition(
            UINT Transition) override
        {
            UNREFERENCED_PARAMETER(Transition);
            return S_OK;
        }

        STDMETHODIMP
        CanTransitionFromStart(
            boolean *Allowed) override
        {
            if (!Allowed)
                return E_POINTER;
            *Allowed = FALSE;
            return S_OK;
        }

        STDMETHODIMP
        ReservedSlot() override
        {
            return S_OK;
        }

        STDMETHODIMP
        PearlRectMayHaveChanged() override
        {
            return S_OK;
        }

        /* Places the view, lifts the shell's cloak, and reports a show that came from activation */
        STDMETHODIMP
        Uncloak() override
        {
            HRESULT Status;

            PositionSearchAppWindow();
            if (!m_View)
                return IshNotReady;
            Status = SetShellCloak(FALSE);
            if (FAILED(Status))
                return Status;
            if (m_State == SearchState::Shown)
                m_ActivationCompleted.Invoke(Self(), static_cast<IInspectable *>(nullptr));
            m_State = SearchState::Uncloaked;
            return S_OK;
        }

        STDMETHODIMP
        get_SuggestionsShowing(
            boolean *Showing) override
        {
            if (!Showing)
                return E_POINTER;
            *Showing = m_SuggestionsShowing;
            return S_OK;
        }

        STDMETHODIMP
        get_IsExplicitDismissEnabled(
            boolean *Enabled) override
        {
            if (!Enabled)
                return E_POINTER;
            *Enabled = m_ExplicitDismiss;
            return S_OK;
        }

        STDMETHODIMP add_Shown(ICortanaShownHandler *Handler, EventRegistrationToken *Token) override { return m_Shown.Add(Handler, Token); }
        STDMETHODIMP remove_Shown(EventRegistrationToken Token) override { return m_Shown.Remove(Token); }
        STDMETHODIMP add_Hidden(ICortanaEventHandler *Handler, EventRegistrationToken *Token) override { return m_Hidden.Add(Handler, Token); }
        STDMETHODIMP remove_Hidden(EventRegistrationToken Token) override { return m_Hidden.Remove(Token); }
        STDMETHODIMP add_Destroyed(ICortanaEventHandler *Handler, EventRegistrationToken *Token) override { return m_Destroyed.Add(Handler, Token); }
        STDMETHODIMP remove_Destroyed(EventRegistrationToken Token) override { return m_Destroyed.Remove(Token); }

        STDMETHODIMP
        add_SuggestionsShown(
            ICortanaEventHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_SuggestionsShown.Add(Handler, Token);
        }

        STDMETHODIMP remove_SuggestionsShown(EventRegistrationToken Token) override { return m_SuggestionsShown.Remove(Token); }

        STDMETHODIMP
        add_SuggestionsHidden(
            ICortanaEventHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_SuggestionsHidden.Add(Handler, Token);
        }

        STDMETHODIMP remove_SuggestionsHidden(EventRegistrationToken Token) override { return m_SuggestionsHidden.Remove(Token); }

        STDMETHODIMP
        add_SetForegroundFailed(
            ICortanaEventHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_ForegroundFailed.Add(Handler, Token);
        }

        STDMETHODIMP remove_SetForegroundFailed(EventRegistrationToken Token) override { return m_ForegroundFailed.Remove(Token); }

        STDMETHODIMP
        add_FocusNavigate(
            ICortanaEventHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_FocusNavigate.Add(Handler, Token);
        }

        STDMETHODIMP remove_FocusNavigate(EventRegistrationToken Token) override { return m_FocusNavigate.Remove(Token); }

        STDMETHODIMP
        add_StartAndCortanaDismissRequested(
            ICortanaEventHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_StartAndSearchDismiss.Add(Handler, Token);
        }

        STDMETHODIMP remove_StartAndCortanaDismissRequested(EventRegistrationToken Token) override { return m_StartAndSearchDismiss.Remove(Token); }

        STDMETHODIMP
        add_AppRequestedDismiss(
            ICortanaEventHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_AppDismiss.Add(Handler, Token);
        }

        STDMETHODIMP remove_AppRequestedDismiss(EventRegistrationToken Token) override { return m_AppDismiss.Remove(Token); }

        STDMETHODIMP
        add_AppRequestedTransition(
            ICortanaEventHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_AppTransition.Add(Handler, Token);
        }

        STDMETHODIMP remove_AppRequestedTransition(EventRegistrationToken Token) override { return m_AppTransition.Remove(Token); }

        STDMETHODIMP
        add_AppTransitionCompleted(
            ICortanaEventHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_TransitionCompleted.Add(Handler, Token);
        }

        STDMETHODIMP remove_AppTransitionCompleted(EventRegistrationToken Token) override { return m_TransitionCompleted.Remove(Token); }

        STDMETHODIMP
        add_LaunchResult(
            ICortanaResultHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_LaunchResult.Add(Handler, Token);
        }

        STDMETHODIMP remove_LaunchResult(EventRegistrationToken Token) override { return m_LaunchResult.Remove(Token); }

        STDMETHODIMP
        add_DeviceLocked(
            ICortanaEventHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_DeviceLocked.Add(Handler, Token);
        }

        STDMETHODIMP remove_DeviceLocked(EventRegistrationToken Token) override { return m_DeviceLocked.Remove(Token); }

        STDMETHODIMP
        add_DeviceUnlocked(
            ICortanaEventHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_DeviceUnlocked.Add(Handler, Token);
        }

        STDMETHODIMP remove_DeviceUnlocked(EventRegistrationToken Token) override { return m_DeviceUnlocked.Remove(Token); }

        STDMETHODIMP
        add_NotifyRelaunch(
            ICortanaRectHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_NotifyRelaunch.Add(Handler, Token);
        }

        STDMETHODIMP remove_NotifyRelaunch(EventRegistrationToken Token) override { return m_NotifyRelaunch.Remove(Token); }

        STDMETHODIMP
        add_WindowChanged(
            ICortanaWindowHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_WindowChanged.Add(Handler, Token);
        }

        STDMETHODIMP remove_WindowChanged(EventRegistrationToken Token) override { return m_WindowChanged.Remove(Token); }

        STDMETHODIMP
        add_ActivationCompleted(
            ICortanaEventHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_ActivationCompleted.Add(Handler, Token);
        }

        STDMETHODIMP remove_ActivationCompleted(EventRegistrationToken Token) override { return m_ActivationCompleted.Remove(Token); }

        /* ERROR_NOT_FOUND without a view, the shell's not ready result without its window */
        STDMETHODIMP
        GetWindowHandle(
            UINT64 *Window) override
        {
            if (!Window)
                return E_POINTER;
            *Window = 0;
            if (!m_View)
                return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            *Window = reinterpret_cast<UINT_PTR>(ViewWindow());
            return *Window ? S_OK : IshNotReady;
        }

        STDMETHODIMP
        get_LockCurtainShowing(
            boolean *Showing) override
        {
            if (!Showing)
                return E_POINTER;
            *Showing = FALSE;
            return S_OK;
        }

        STDMETHODIMP
        NotifyUIATreesUnlinked() override
        {
            return S_OK;
        }

        STDMETHODIMP
        get_IsFindInStartView(
            boolean *FindInStart) override
        {
            if (!FindInStart)
                return E_POINTER;
            *FindInStart = m_FindInStart;
            return S_OK;
        }

        /* The host always reports an empty launch source */
        STDMETHODIMP
        get_LaunchSource(
            HSTRING *Source) override
        {
            if (!Source)
                return E_POINTER;
            *Source = nullptr;
            return S_OK;
        }

        STDMETHODIMP
        InitializeTrustedComponentForegroundControl(
            IUnknown *Control) override
        {
            m_Foreground = Control;
            return S_OK;
        }

        STDMETHODIMP
        ShutdownTrustedComponentForegroundControl() override
        {
            m_Foreground.Reset();
            return S_OK;
        }

        STDMETHODIMP
        PostDeferralMessage() override
        {
            return PostWork(WorkDeferralComplete);
        }

        /* OnMessageHandler: everything the manager does runs here, on the thread it was made on */
        STDMETHODIMP
        OnMessage(
            UINT Message,
            WPARAM WParam,
            LPARAM LParam) override
        {
            if (Message == m_ResetTimeoutMessage)
                return ResetActivationTimeoutPolicy();
            if (Message == m_DeferredSuspensionMessage)
                return OnDeferredSuspension();
            if (WParam != reinterpret_cast<WPARAM>(Identity()))
                return S_OK;
            if (Message == LaunchResultMessage)
                return OnLaunchResult(static_cast<USHORT>(LParam));
            if (Message != WorkMessage)
                return S_OK;

            switch (LParam)
            {
                case WorkAppTransition:
                    if (m_Mode == ActivationWithStart)
                        m_AppTransition.Invoke(Self(), static_cast<IInspectable *>(nullptr));
                    break;
                case WorkDeferralComplete:
                    CancelTimer(TimerPrelaunchDeferral);
                    ActivationDeferralComplete();
                    break;
                case WorkDeferredSuspension:
                    OnDeferredSuspension();
                    break;
                case WorkResetActivationTimeout:
                    ResetActivationTimeoutPolicy();
                    break;
                case WorkUnboost:
                    UnboostPriority();
                    break;
                case WorkHideRequested:
                    if (m_State == SearchState::HideRequested)
                        HideView();
                    break;
                case WorkStartBoxShown:
                case WorkVisibilityChanged:
                    if (m_State == SearchState::StartBoxActivating)
                        RaiseShown(false);
                    break;
                case WorkPrelaunchDeferral:
                    ActivationDeferralComplete();
                    break;
                case WorkHideFromApp:
                    HideWithAppSource();
                    break;
                case WorkViewCreated:
                    OnViewCreated();
                    break;
                case WorkViewDestroyed:
                    OnViewDestroyed();
                    break;
            }
            return S_OK;
        }

        /* View changes arrive on the dispatcher's thread and are handed to the manager's own */
        STDMETHODIMP
        OnViewChange(
            IShellExperienceView *View,
            ViewChange Change) override
        {
            if (!View)
                return S_OK;
            if (Change == ViewChange::Created)
            {
                {
                    std::lock_guard Lock(m_Lock);
                    if (m_Closed)
                        return S_OK;
                    m_PendingView = View;
                }
                return PostWork(WorkViewCreated);
            }
            if (Change == ViewChange::Destroyed)
            {
                {
                    std::lock_guard Lock(m_Lock);
                    m_DestroyedView = View;
                }
                return PostWork(WorkViewDestroyed);
            }
            if (Change == ViewChange::VisibilityRevoked)
                m_VisibilityRevoked = true;
            return S_OK;
        }

    private:
        enum TimerId : UINT
        {
            TimerHideRequested,
            TimerVisibilityChanged,
            TimerUnboost,
            TimerActivationTimeout,
            TimerPrelaunchDeferral,
            TimerCount
        };

        struct TimerContext
        {
            SearchExperienceManager *Owner;
            TimerId Id;
        };

        ICortanaExperienceManager *
        Self() noexcept
        {
            return static_cast<ICortanaExperienceManager *>(this);
        }

        HRESULT
        PostWork(
            _In_ LPARAM Code) noexcept
        {
            rt::ComPtr<IImmersiveWindowMessageService> Messages;
            {
                std::lock_guard Lock(m_Lock);
                Messages = m_Messages;
            }
            if (!Messages)
                return RO_E_CLOSED;
            return Messages->PostMessageW(WorkMessage, reinterpret_cast<WPARAM>(Identity()), Code);
        }

        VOID
        StartTimer(
            _In_ TimerId Id,
            _In_ LONGLONG Milliseconds) noexcept
        {
            FILETIME Due = DueIn(Milliseconds);

            if (m_Timers[Id])
                SetThreadpoolTimer(m_Timers[Id], &Due, 0, 0);
        }

        VOID
        CancelTimer(
            _In_ TimerId Id) noexcept
        {
            if (m_Timers[Id])
                SetThreadpoolTimer(m_Timers[Id], nullptr, 0, 0);
        }

        /* Each timer only hands its work to the manager's thread */
        static VOID
        CALLBACK
        TimerCallback(
            _Inout_ PTP_CALLBACK_INSTANCE Instance,
            _Inout_opt_ PVOID Context,
            _Inout_ PTP_TIMER Timer)
        {
            static constexpr LPARAM Codes[] = { WorkHideRequested, WorkVisibilityChanged, WorkUnboost, WorkResetActivationTimeout, WorkPrelaunchDeferral };
            auto *Entry = static_cast<TimerContext *>(Context);

            UNREFERENCED_PARAMETER(Instance);
            UNREFERENCED_PARAMETER(Timer);
            Entry->Owner->PostWork(Codes[Entry->Id]);
        }

        bool
        IsHideInProgress() const noexcept
        {
            return m_State == SearchState::Hiding || m_State == SearchState::HiddenAwaitingSuspension || m_State == SearchState::HideRequested;
        }

        HWND
        ViewWindow() noexcept
        {
            HWND Window = nullptr;

            if (m_View)
                m_View->GetWindow(&Window);
            return Window;
        }

        /* CUndockedSearchAppExperienceManagerConfig::IsViewVisible: a view the shell has not cloaked */
        bool
        IsViewVisible() noexcept
        {
            const HWND Window = ViewWindow();
            DWORD Cloaked = 0;

            if (!Window || !IsWindowVisible(Window))
                return false;
            if (FAILED(DwmGetWindowAttribute(Window, DWMWA_CLOAKED, &Cloaked, sizeof(Cloaked))))
                return true;
            return Cloaked == 0;
        }

        static bool
        AreAnimationsEnabled() noexcept
        {
            BOOL Enabled = TRUE;

            if (!SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &Enabled, 0))
                return true;
            return Enabled != FALSE;
        }

        HRESULT
        SetShellCloak(
            _In_ BOOL Cloak) noexcept
        {
            const HWND Window = ViewWindow();

            if (!Window)
                return IshNotReady;
            if (m_Presentation)
                return m_Presentation->SetShellCloak(Window, Cloak);
            return DwmSetWindowAttribute(Window, DWMWA_CLOAK, &Cloak, sizeof(Cloak));
        }

        /*
         * IViewWrapper::Navigate. Without the view manager a background view is kept cloaked and a visible
         * one uncloaked; suspension is left to the app's lifetime manager.
         */
        HRESULT
        Navigate(
            _In_ ViewLevel Level) noexcept
        {
            m_Level = Level;
            if (Level == ViewLevel::Visible)
                return SetShellCloak(FALSE);
            if (Level == ViewLevel::Background)
                return SetShellCloak(TRUE);
            return S_OK;
        }

        /* A new session id goes with each activation; SearchHost reports it back when it is done */
        VOID
        NewSession() noexcept
        {
            GUID Id;
            WCHAR Text[40];

            m_SessionId.clear();
            if (FAILED(CoCreateGuid(&Id)) || !StringFromGUID2(Id, Text, ARRAYSIZE(Text)))
                return;
            try
            {
                m_SessionId = Text;
            }
            catch (...)
            {
            }
        }

        /* WwwFormUrlDecoder lookup of one key; the decoded value, or the fallback */
        static std::wstring
        ArgumentValue(
            _In_ const std::wstring &Text,
            _In_ PCWSTR Key,
            _In_ PCWSTR Fallback)
        {
            const size_t KeyLength = wcslen(Key);
            size_t Start = 0;

            while (Start <= Text.size())
            {
                size_t End = Text.find(L'&', Start);
                if (End == std::wstring::npos)
                    End = Text.size();
                const std::wstring_view Pair(Text.data() + Start, End - Start);
                if (Pair.size() > KeyLength && Pair[KeyLength] == L'=' && Pair.compare(0, KeyLength, Key) == 0)
                    return Decode(Pair.substr(KeyLength + 1));
                Start = End + 1;
            }
            return Fallback;
        }

        static std::wstring
        Decode(
            _In_ std::wstring_view Value)
        {
            std::wstring Result(Value);

            std::replace(Result.begin(), Result.end(), L'+', L' ');
            if (!Result.empty() && SUCCEEDED(UrlUnescapeW(Result.data(), nullptr, nullptr, URL_UNESCAPE_INPLACE)))
                Result.resize(wcslen(Result.c_str()));
            return Result;
        }

        /* The launcher monitor's work area, where Search opened from Start sits */
        wf::Rect
        LauncherMonitorRect() noexcept
        {
            rt::ComPtr<IImmersiveLauncher> Launcher;
            rt::ComPtr<IImmersiveMonitor> Monitor;
            RECT Work = {};

            if (m_Shell && SUCCEEDED(m_Shell->QueryService(SID_LauncherService, __uuidof(IImmersiveLauncher), Launcher.PutVoid())) &&
                SUCCEEDED(Launcher->GetMonitor(Monitor.Put())) && SUCCEEDED(Monitor->GetWorkArea(&Work)))
            {
                return FloatFromRect(Work);
            }
            SystemParametersInfoW(SPI_GETWORKAREA, 0, &Work, 0);
            return FloatFromRect(Work);
        }

        VOID
        RaiseShown(
            _In_ bool PostVisibility) noexcept
        {
            rt::ComPtr<ShownEventArgs> Args = rt::Adopt(new (std::nothrow) ShownEventArgs(m_Anchor, PostVisibility));

            if (Args)
                m_Shown.Invoke(Self(), static_cast<ICortanaShownEventArgs *>(Args.Get()));
        }

        /*
         * ActivateAppAsync: records why Search is coming up, then either brings an existing view forward
         * and reports it shown, or activates SearchHost.
         */
        VOID
        ActivateAppAsync(
            _In_ bool Prelaunch,
            _In_ UINT FocusOptions,
            _In_ const std::wstring &LaunchSource,
            _In_ INT Mode,
            _In_ const std::wstring &Arguments) noexcept
        {
            const bool StartBox = LaunchSource == L"StartSearchBox";
            const bool WasFindInStart = m_FindInStart;
            rt::ComPtr<IWeakReference> DeferralOwner;
            rt::ComPtr<SearchActivatedArgs> Args;
            std::wstring Launch;
            wf::Rect Placement = {};
            bool HasPlacement = false;
            bool ViewExisted = false;

            m_FocusOptions = FocusOptions;
            try
            {
                Launch = Arguments;
                if (!m_SessionId.empty())
                    Launch += (Launch.empty() ? L"SessionId=" : L"&SessionId=") + m_SessionId;
            }
            catch (...)
            {
                return;
            }

            CancelTimer(TimerHideRequested);
            CancelTimer(TimerVisibilityChanged);
            CancelTimer(TimerPrelaunchDeferral);
            if (StartBox)
                m_State = SearchState::StartBoxActivating;
            else
                m_State = Prelaunch ? SearchState::Prelaunching : SearchState::Activating;
            m_Mode = Mode;
            m_FindInStart = StartBox || Mode == ActivationWithStart;

            m_DeferralPending = Prelaunch;
            if (Prelaunch)
                GetWeakReference(DeferralOwner.Put());

            const RECT Anchor = RectFromFloat(m_Anchor);
            if (m_Positioner.IsSearchBoxOnTaskbarMode(Anchor))
            {
                Placement = m_Positioner.GetTaskbarSearchBoxRect(Anchor);
                HasPlacement = true;
            }

            if (!m_Host)
            {
                m_Host = rt::Adopt(new (std::nothrow) SearchAppHost());
                if (m_Host)
                    ConnectHost();
            }
            Args = rt::Adopt(new (std::nothrow) SearchActivatedArgs(LaunchSource, Mode, HasPlacement ? &Placement : nullptr, DeferralOwner.Get(),
                                                                     Prelaunch, Launch, m_Host.Get()));
            if (!Args)
                return;

            if (m_View && IsWindow(ViewWindow()))
            {
                ViewExisted = true;
                Navigate(ViewLevel::Visible);
                PositionSearchAppWindow();
                if (FocusOptions != SearchFocusNone)
                    BringToForeground();
                if (!StartBox)
                    RaiseShown(m_FindInStart && WasFindInStart != m_FindInStart);
            }

            BoostPriority();
            ActivateSearch(Args.Get(), ViewExisted);
            if (StartBox)
                StartTimer(TimerVisibilityChanged, VisibilityChangedMs);
            DisableActivationTimeoutPolicy();
        }

        /* A running SearchHost that listens on its host gets the new arguments there instead of a new activation */
        VOID
        ActivateSearch(
            _In_ SearchActivatedArgs *Args,
            _In_ bool ViewExisted) noexcept
        {
            if (ViewExisted && m_Host && m_Host->RaiseReactivated(static_cast<ISearchAppActivatedEventArgs *>(Args)))
                return;
            Activate(Args);
        }

        /*
         * The activation runs on a pool task. The host activates with the arguments object in the
         * activation property set; ReactOS hands SearchHost the argument string through the activation manager.
         */
        VOID
        Activate(
            _In_ SearchActivatedArgs *Args) noexcept
        {
            rt::ComPtr<SearchExperienceManager> Owner(this);
            rt::ComPtr<SearchActivatedArgs> Held(Args);
            const USHORT Count = ++m_ActivationCount;
            const bool Prelaunch = m_State == SearchState::Prelaunching;

            m_Queue.Post([Owner, Held, Count, Prelaunch]()
            {
                rt::ComPtr<IApplicationActivationManager> Activation;
                DWORD ProcessId = 0;
                HRESULT Status;

                Status = CoCreateInstance(__uuidof(ApplicationActivationManager), nullptr, CLSCTX_INPROC_SERVER,
                                          __uuidof(IApplicationActivationManager), Activation.PutVoid());
                if (SUCCEEDED(Status))
                {
                    const DWORD Options = AO_NOERRORUI | (Prelaunch ? 0x2000000 : 0);
                    Status = Activation->ActivateApplication(SearchHostAumid, Held->Arguments().c_str(), static_cast<ACTIVATEOPTIONS>(Options),
                                                             &ProcessId);
                }
                Owner->PostLaunchResult(Count, Status);
            });
        }

        VOID
        PostLaunchResult(
            _In_ USHORT Count,
            _In_ HRESULT Result) noexcept
        {
            rt::ComPtr<IImmersiveWindowMessageService> Messages;
            {
                std::lock_guard Lock(m_Lock);
                m_LastLaunchResult = Result;
                Messages = m_Messages;
            }
            if (Messages)
                Messages->PostMessageW(LaunchResultMessage, reinterpret_cast<WPARAM>(Identity()), Count);
        }

        /* A result from an activation that was replaced by a newer one is dropped */
        HRESULT
        OnLaunchResult(
            _In_ USHORT Count) noexcept
        {
            HRESULT Result;

            if (Count != m_ActivationCount)
                return S_OK;
            {
                std::lock_guard Lock(m_Lock);
                Result = m_LastLaunchResult;
            }
            m_LaunchResult.Invoke(Self(), static_cast<INT>(Result));
            return S_OK;
        }

        /* The reactivation reports land on the manager's thread; the session report must match this session */
        VOID
        ConnectHost() noexcept
        {
            rt::ComPtr<IWeakReference> Weak;

            if (FAILED(GetWeakReference(Weak.Put())))
                return;
            auto Resolve = [Weak]() -> rt::ComPtr<IDeferralMessage>
            {
                rt::ComPtr<IDeferralMessage> Target;
                Weak->Resolve(__uuidof(IDeferralMessage), reinterpret_cast<IInspectable **>(Target.Put()));
                return Target;
            };
            m_Host->SetReportCallbacks(
                [Resolve]()
                {
                    rt::ComPtr<IDeferralMessage> Target = Resolve();
                    if (Target)
                        static_cast<SearchExperienceManager *>(Target.Get())->ReactivationComplete(nullptr);
                },
                [Resolve](const std::wstring &Session)
                {
                    rt::ComPtr<IDeferralMessage> Target = Resolve();
                    if (Target)
                        static_cast<SearchExperienceManager *>(Target.Get())->ReactivationComplete(&Session);
                });
        }

        VOID
        ReactivationComplete(
            _In_opt_ const std::wstring *Session) noexcept
        {
            if (Session && *Session != m_SessionId)
                return;
            m_ActivationCompleted.Invoke(Self(), static_cast<IInspectable *>(nullptr));
        }

        /* OnViewCreated: the view gets its band and placement, and a pending activation goes on */
        VOID
        OnViewCreated() noexcept
        {
            rt::ComPtr<IShellExperienceView> View;
            {
                std::lock_guard Lock(m_Lock);
                View = std::move(m_PendingView);
            }
            if (!View)
                return;

            m_View = std::move(View);
            m_WindowChanged.Invoke(Self(), static_cast<UINT64>(reinterpret_cast<UINT_PTR>(ViewWindow())));
            SetZBand();
            BoostPriority();
            DisableActivationTimeoutPolicy();

            /* The view manager would now deliver the view's navigate request; the state says which one it is */
            switch (m_State)
            {
                case SearchState::Prelaunching:
                    OnViewRequestNavigate(true, false);
                    break;
                case SearchState::Activating:
                case SearchState::StartBoxActivating:
                    OnViewRequestNavigate(false, true);
                    break;
                default:
                    break;
            }
        }

        /*
         * OnViewRequestNavigate: a prelaunch parks the view in the background, an activation by this manager
         * brings it up, and a launch from anywhere else (a search protocol) goes through the launcher.
         */
        VOID
        OnViewRequestNavigate(
            _In_ bool FirstPrelaunch,
            _In_ bool FromManager) noexcept
        {
            if (!m_View)
                return;

            if (FirstPrelaunch)
            {
                SetExistingEvent(L"ShellSearchReadyEvent");
                Navigate(ViewLevel::Background);
                m_State = SearchState::PrelaunchedHidden;
                StartTimer(TimerPrelaunchDeferral, PrelaunchDeferralMs);
                return;
            }
            if (FromManager)
            {
                Navigate(ViewLevel::Visible);
                PositionSearchAppWindow();
                if (m_FocusOptions != SearchFocusNone)
                    BringToForeground();
                if (m_State != SearchState::StartBoxActivating)
                {
                    m_State = SearchState::Shown;
                    RaiseShown(false);
                }
                return;
            }

            rt::ComPtr<IImmersiveLauncherCortana> Launcher;
            HSTRING_HEADER Header;
            HSTRING Arguments;

            m_State = SearchState::Shown;
            m_Mode = ActivationNormal;
            Navigate(ViewLevel::Visible);
            if (m_Shell && SUCCEEDED(m_Shell->QueryService(SID_ImmersiveLauncherCortana, __uuidof(IImmersiveLauncherCortana), Launcher.PutVoid())) &&
                SUCCEEDED(WindowsCreateStringReference(L"ProtocolLaunch", 14, &Header, &Arguments)))
            {
                Launcher->Show(Arguments);
            }
        }

        /* OnViewDestroyed: everything the view held is let go and the launcher hears it is gone */
        VOID
        OnViewDestroyed() noexcept
        {
            rt::ComPtr<IShellExperienceView> Gone;
            HWND Theirs = nullptr;
            {
                std::lock_guard Lock(m_Lock);
                Gone = std::move(m_DestroyedView);
            }
            if (!Gone || !m_View)
                return;
            Gone->GetWindow(&Theirs);
            if (Theirs != ViewWindow())
                return;

            UnboostPriority();
            CancelTimer(TimerHideRequested);
            CancelTimer(TimerVisibilityChanged);
            m_View.Reset();
            m_Level = ViewLevel::Suspended;
            m_WindowChanged.Invoke(Self(), static_cast<UINT64>(0));
            m_Destroyed.Invoke(Self(), static_cast<IInspectable *>(nullptr));
            m_State = SearchState::ViewDestroyed;
        }

        /*
         * HideView with SearchHost on WebView2: the launcher hears of the hide first, then the view is
         * cloaked and sent to the background.
         */
        HRESULT
        HideView() noexcept
        {
            if (m_View)
            {
                m_Hidden.Invoke(Self(), static_cast<IInspectable *>(nullptr));
                m_Anchor = {};
                SetShellCloak(TRUE);
                ResetAppRectClip();
                Navigate(ViewLevel::Background);
            }
            m_State = SearchState::Hidden;
            CancelTimer(TimerHideRequested);
            CancelTimer(TimerVisibilityChanged);
            return S_OK;
        }

        VOID
        HideWithAppSource() noexcept
        {
            HSTRING_HEADER Header;
            HSTRING Arguments;

            if (SUCCEEDED(WindowsCreateStringReference(L"Source=SearchApp", 16, &Header, &Arguments)))
                HideWithArgs(Arguments);
        }

        VOID
        ResetAppRectClip() noexcept
        {
            const HWND Window = ViewWindow();

            if (Window)
                SetPropW(Window, L"UIA_WindowVisibilityOverridden", reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(2)));
        }

        /* Search sits in its own band over the taskbar search box, in the MoGo band otherwise; peek leaves it alone */
        HRESULT
        SetZBand() noexcept
        {
            const HWND Window = ViewWindow();
            const RECT Anchor = RectFromFloat(m_Anchor);
            const DWORD Band = (m_Positioner.IsSearchBoxOnTaskbarMode(Anchor) && !m_FindInStart) ? SearchBand : MoGoBand;
            BOOL Exclude = TRUE;
            HRESULT Status;

            if (!Window)
                return S_OK;
            if (!m_Presentation)
                return E_ACCESSDENIED;
            Status = m_Presentation->SetWindowBand(Window, Band);
            if (FAILED(Status))
                return Status;
            return DwmSetWindowAttribute(Window, DWMWA_EXCLUDED_FROM_PEEK, &Exclude, sizeof(Exclude));
        }

        /* PositionSearchAppWindow; the clipping region of the search box layout is not applied yet */
        HRESULT
        PositionSearchAppWindow() noexcept
        {
            const HWND Window = ViewWindow();
            const RECT Anchor = RectFromFloat(m_Anchor);
            RECT App;

            if (!Window)
                return IshNotReady;
            App = m_Positioner.GetAppRect(Anchor, m_Mode, m_FindInStart);
            SetPropW(Window, L"UIA_WindowVisibilityOverridden", reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(IsRectEmpty(&App) ? 2 : 0)));
            if (!IsRectEmpty(&App) &&
                !SetWindowPos(Window, nullptr, App.left, App.top, App.right - App.left, App.bottom - App.top,
                              SWP_ASYNCWINDOWPOS | SWP_NOACTIVATE | SWP_NOZORDER))
            {
                return HRESULT_FROM_WIN32(GetLastError());
            }
            return SetZBand();
        }

        /* A failed foreground is reported with its result boxed */
        HRESULT
        BringToForeground() noexcept
        {
            const HWND Window = ViewWindow();
            rt::ComPtr<wf::IPropertyValueStatics> Values;
            rt::ComPtr<IInspectable> Boxed;
            HSTRING_HEADER Header;
            HSTRING Name;
            HRESULT Status;

            if (!m_View)
                return IshNotReady;
            if (Window && SetForegroundWindow(Window))
                return S_OK;
            Status = (Window && IsWindow(Window)) ? E_FAIL : HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);

            if (SUCCEEDED(WindowsCreateStringReference(L"Windows.Foundation.PropertyValue", 32, &Header, &Name)) &&
                SUCCEEDED(RoGetActivationFactory(Name, __uuidof(wf::IPropertyValueStatics), Values.PutVoid())))
            {
                Values->CreateUInt32(static_cast<UINT32>(Status), Boxed.Put());
            }
            m_ForegroundFailed.Invoke(Self(), Boxed.Get());
            return Status;
        }

        /* The boost and timeout policies belong to the view manager; only their bookkeeping and timers run */
        VOID
        BoostPriority() noexcept
        {
            if (m_Boosted || !m_View)
                return;
            m_Boosted = true;
            StartTimer(TimerUnboost, UnboostMs);
        }

        VOID
        UnboostPriority() noexcept
        {
            CancelTimer(TimerUnboost);
            m_Boosted = false;
        }

        VOID
        DisableActivationTimeoutPolicy() noexcept
        {
            m_TimeoutDisabled = true;
            StartTimer(TimerActivationTimeout, ActivationTimeoutMs);
        }

        HRESULT
        ResetActivationTimeoutPolicy() noexcept
        {
            CancelTimer(TimerActivationTimeout);
            m_TimeoutDisabled = false;
            return S_OK;
        }

        /* With SearchHost on WebView2 a finished prelaunch only gives back its boost */
        VOID
        ActivationDeferralComplete() noexcept
        {
            if (!m_DeferralPending)
                return;
            m_DeferralPending = false;
            UnboostPriority();
        }

        /* A view still hidden when the suspension is due is moved down to suspended */
        HRESULT
        OnDeferredSuspension() noexcept
        {
            ResetActivationTimeoutPolicy();
            if (m_View && !IsViewVisible())
                Navigate(ViewLevel::Suspended);
            return S_OK;
        }

        std::mutex m_Lock;
        rt::ComPtr<IServiceProvider> m_Shell;
        rt::ComPtr<IImmersiveWindowMessageService> m_Messages;
        rt::ComPtr<IShellExperienceDispatcher> m_Dispatcher;
        rt::ComPtr<IShellPresentationOperations> m_Presentation;
        rt::ComPtr<IShellExperienceView> m_View;
        rt::ComPtr<IShellExperienceView> m_PendingView;
        rt::ComPtr<IShellExperienceView> m_DestroyedView;
        rt::ComPtr<IUnknown> m_Foreground;
        rt::ComPtr<SearchAppHost> m_Host;
        EventRegistrationToken m_ViewToken = {};
        DWORD m_MessageCookies[4] = {};
        UINT m_ResetTimeoutMessage = 0;
        UINT m_DeferredSuspensionMessage = 0;
        PTP_TIMER m_Timers[TimerCount] = {};
        TimerContext m_TimerContexts[TimerCount] = {};
        ish::TaskQueue m_Queue;
        SearchPositioner m_Positioner;
        wf::Rect m_Anchor = {};
        INT m_Mode = ActivationNormal;
        SearchState m_State = SearchState::Initial;
        ViewLevel m_Level = ViewLevel::Suspended;
        UINT m_FocusOptions = SearchFocusTake;
        USHORT m_ActivationCount = 0;
        HRESULT m_LastLaunchResult = S_OK;
        std::wstring m_SessionId;
        bool m_FindInStart = false;
        bool m_ExplicitDismiss = false;
        bool m_SuggestionsShowing = false;
        bool m_VisibilityRevoked = false;
        bool m_Boosted = false;
        bool m_TimeoutDisabled = false;
        bool m_DeferralPending = false;
        bool m_Closed = false;
        SearchEvent<ICortanaShownHandler> m_Shown;
        SearchEvent<ICortanaEventHandler> m_Hidden;
        SearchEvent<ICortanaEventHandler> m_Destroyed;
        SearchEvent<ICortanaEventHandler> m_SuggestionsShown;
        SearchEvent<ICortanaEventHandler> m_SuggestionsHidden;
        SearchEvent<ICortanaEventHandler> m_ForegroundFailed;
        SearchEvent<ICortanaEventHandler> m_FocusNavigate;
        SearchEvent<ICortanaEventHandler> m_StartAndSearchDismiss;
        SearchEvent<ICortanaEventHandler> m_AppDismiss;
        SearchEvent<ICortanaEventHandler> m_AppTransition;
        SearchEvent<ICortanaEventHandler> m_TransitionCompleted;
        SearchEvent<ICortanaResultHandler> m_LaunchResult;
        SearchEvent<ICortanaEventHandler> m_DeviceLocked;
        SearchEvent<ICortanaEventHandler> m_DeviceUnlocked;
        SearchEvent<ICortanaRectHandler> m_NotifyRelaunch;
        SearchEvent<ICortanaWindowHandler> m_WindowChanged;
        SearchEvent<ICortanaEventHandler> m_ActivationCompleted;
    };

    /* UndockedSearchAppExperienceManagerFactory */
    class SearchExperienceFactory final : public ish::Object<SearchExperienceFactory, IIndividualExperienceManagerFactory>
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
            rt::ComPtr<SearchExperienceManager> Created;
            HRESULT Status;

            if (!Manager)
                return E_POINTER;
            *Manager = nullptr;
            if (!Shell)
                return E_INVALIDARG;
            Created.Attach(new (std::nothrow) SearchExperienceManager());
            if (!Created)
                return E_OUTOFMEMORY;
            Status = Created->Initialize(Shell);
            if (FAILED(Status))
            {
                Created->Close();
                return Status;
            }
            *Manager = static_cast<ICortanaExperienceManager *>(Created.Detach());
            return S_OK;
        }
    };

    /* A typed handler that calls back a member of the launcher state */
    template <class Interface, class Argument>
    class StateHandler final : public ish::Object<StateHandler<Interface, Argument>, Interface>
    {
    public:
        explicit StateHandler(
            _In_ std::function<void(Argument)> Callback) noexcept : m_Callback(std::move(Callback))
        {
        }

        STDMETHODIMP
        Invoke(
            ICortanaExperienceManager *Sender,
            Argument Value) override
        {
            UNREFERENCED_PARAMETER(Sender);
            if (m_Callback)
                m_Callback(Value);
            return S_OK;
        }

    private:
        std::function<void(Argument)> m_Callback;
    };

    /* XamlLauncherState's launcher states that concern Search */
    enum class LauncherState : UINT
    {
        Idle = 0,
        StartShown = 5,
        SearchShowing = 6,
        SearchShown = 7,
        SearchHiding = 8
    };

    /* The Search half of XamlLauncherState */
    class SearchLauncherState final : public ish::Object<SearchLauncherState, IImmersiveLauncherCortana>
    {
    public:
        HRESULT
        Initialize() noexcept
        {
            return S_OK;
        }

        /* The manager comes from the shell's factory under the Search experience id */
        HRESULT
        Connect(
            _In_ IServiceProvider *Shell) noexcept
        {
            rt::ComPtr<IShellExperienceManagerFactory> Factory;
            rt::ComPtr<IInspectable> Created;
            HSTRING_HEADER Header;
            HSTRING Name;
            HRESULT Status;

            Status = Shell->QueryService(SID_ExperienceManagerFactory, __uuidof(IShellExperienceManagerFactory), Factory.PutVoid());
            if (SUCCEEDED(Status))
                Status = WindowsCreateStringReference(SearchExperienceId, ARRAYSIZE(SearchExperienceId) - 1, &Header, &Name);
            if (SUCCEEDED(Status))
                Status = Factory->GetExperienceManager(Name, Created.Put());
            if (SUCCEEDED(Status))
                Status = Created->QueryInterface(__uuidof(ICortanaExperienceManager), m_Manager.PutVoid());
            if (FAILED(Status))
                return Status;
            return Subscribe();
        }

        VOID
        Close() noexcept
        {
            rt::ComPtr<ICortanaExperienceManager> Manager = std::move(m_Manager);

            if (!Manager)
                return;
            Manager->remove_Shown(m_ShownToken);
            Manager->remove_Hidden(m_HiddenToken);
            Manager->remove_StartAndCortanaDismissRequested(m_DismissToken);
            Manager->remove_AppRequestedDismiss(m_AppDismissToken);
            Manager->remove_LaunchResult(m_ResultToken);
            Manager->remove_Destroyed(m_DestroyedToken);
        }

        STDMETHODIMP
        SetPositioningAnchorRect(
            RECT Anchor,
            RECT Secondary) override
        {
            if (!m_Manager)
                return IshNotFound;
            return m_Manager->SetPositioningAnchorRect(FloatFromRect(Anchor), FloatFromRect(Secondary));
        }

        /* XamlLauncherState::Show */
        STDMETHODIMP
        Show(
            HSTRING Arguments) override
        {
            UINT Transition = CortanaTransitionNone;
            boolean FindInStart = FALSE;
            HRESULT Status;

            if (!m_Manager)
                return IshNotFound;
            switch (m_State)
            {
                case LauncherState::Idle:
                    m_State = LauncherState::SearchShowing;
                    Status = m_Manager->Show(Arguments, CortanaTransitionNone);
                    if (FAILED(Status))
                        m_State = LauncherState::Idle;
                    return Status;
                case LauncherState::SearchShowing:
                case LauncherState::SearchShown:
                    if (m_State == LauncherState::SearchShown && SUCCEEDED(m_Manager->get_IsFindInStartView(&FindInStart)) && FindInStart)
                        Transition = CortanaTransitionFromFindInStart;
                    return m_Manager->Show(Arguments, Transition);
                default:
                    return S_OK;
            }
        }

        STDMETHODIMP
        Hide() override
        {
            if (!m_Manager)
                return IshNotFound;
            if (m_State != LauncherState::SearchShown)
                return S_OK;
            m_State = LauncherState::SearchHiding;
            return m_Manager->Hide();
        }

        /* XamlLauncherState::Toggle */
        STDMETHODIMP
        Toggle(
            HSTRING Arguments) override
        {
            if (!m_Manager)
                return IshNotFound;
            if (m_State == LauncherState::Idle)
                return Show(Arguments);
            if (m_State == LauncherState::SearchShown)
            {
                m_State = LauncherState::SearchHiding;
                return m_Manager->Hide();
            }
            return S_OK;
        }

        STDMETHODIMP
        IsCortanaShowing(
            BOOL *Showing) override
        {
            if (!Showing)
                return E_POINTER;
            *Showing = m_State == LauncherState::SearchShowing || m_State == LauncherState::SearchShown;
            return S_OK;
        }

        STDMETHODIMP
        GetCortanaVisibleMonitor(
            HMONITOR *Monitor) override
        {
            if (!Monitor)
                return E_POINTER;
            *Monitor = m_VisibleMonitor;
            return S_OK;
        }

        STDMETHODIMP
        ResetCortanaRelaunchCount() override
        {
            return S_OK;
        }

    private:
        template <class Interface, class Argument>
        static rt::ComPtr<Interface>
        MakeHandler(
            _In_ std::function<void(Argument)> Callback) noexcept
        {
            return rt::Adopt(static_cast<Interface *>(new (std::nothrow) StateHandler<Interface, Argument>(std::move(Callback))));
        }

        HRESULT
        Subscribe() noexcept
        {
            auto Shown = MakeHandler<ICortanaShownHandler, ICortanaShownEventArgs *>([this](ICortanaShownEventArgs *Args) { OnShown(Args); });
            auto Hidden = MakeHandler<ICortanaEventHandler, IInspectable *>([this](IInspectable *) { OnHidden(); });
            auto Dismiss = MakeHandler<ICortanaEventHandler, IInspectable *>([this](IInspectable *) { OnDismissRequested(); });
            auto Destroyed = MakeHandler<ICortanaEventHandler, IInspectable *>([this](IInspectable *) { OnHidden(); });
            auto Result = MakeHandler<ICortanaResultHandler, INT>([this](INT Status) { OnLaunchResult(Status); });
            HRESULT Status;

            if (!Shown || !Hidden || !Dismiss || !Destroyed || !Result)
                return E_OUTOFMEMORY;
            Status = m_Manager->add_Shown(Shown.Get(), &m_ShownToken);
            if (SUCCEEDED(Status))
                Status = m_Manager->add_Hidden(Hidden.Get(), &m_HiddenToken);
            if (SUCCEEDED(Status))
                Status = m_Manager->add_StartAndCortanaDismissRequested(Dismiss.Get(), &m_DismissToken);
            if (SUCCEEDED(Status))
                Status = m_Manager->add_AppRequestedDismiss(Dismiss.Get(), &m_AppDismissToken);
            if (SUCCEEDED(Status))
                Status = m_Manager->add_LaunchResult(Result.Get(), &m_ResultToken);
            if (SUCCEEDED(Status))
                Status = m_Manager->add_Destroyed(Destroyed.Get(), &m_DestroyedToken);
            return Status;
        }

        /* XamlLauncherState::OnCortanaShown: a pending show completes and the visible monitor is kept */
        VOID
        OnShown(
            _In_opt_ ICortanaShownEventArgs *Args) noexcept
        {
            wf::Rect Rect = {};

            if (Args && SUCCEEDED(Args->get_RectInCortanaVisibleMonitor(&Rect)))
            {
                const RECT Bounds = RectFromFloat(Rect);
                m_VisibleMonitor = MonitorFromRect(&Bounds, MONITOR_DEFAULTTONEAREST);
            }
            if (m_State == LauncherState::SearchShowing)
                m_State = LauncherState::SearchShown;
        }

        /* XamlLauncherState::OnCortanaHidden */
        VOID
        OnHidden() noexcept
        {
            m_VisibleMonitor = nullptr;
            if (m_State == LauncherState::SearchHiding || m_State == LauncherState::SearchShown || m_State == LauncherState::SearchShowing)
                m_State = LauncherState::Idle;
        }

        /* XamlLauncherState::OnCortanaDismissRequested */
        VOID
        OnDismissRequested() noexcept
        {
            if (m_State == LauncherState::SearchShown)
                m_State = LauncherState::SearchHiding;
        }

        /* XamlLauncherState::OnCortanaLaunchResult: a failed launch frees whoever waits for Search */
        VOID
        OnLaunchResult(
            _In_ INT Status) noexcept
        {
            if (Status >= 0)
                return;
            SetExistingEvent(L"ShellSearchReadyEvent");
            if (m_State == LauncherState::SearchShowing)
                m_State = LauncherState::Idle;
        }

        rt::ComPtr<ICortanaExperienceManager> m_Manager;
        LauncherState m_State = LauncherState::Idle;
        HMONITOR m_VisibleMonitor = nullptr;
        EventRegistrationToken m_ShownToken = {};
        EventRegistrationToken m_HiddenToken = {};
        EventRegistrationToken m_DismissToken = {};
        EventRegistrationToken m_AppDismissToken = {};
        EventRegistrationToken m_ResultToken = {};
        EventRegistrationToken m_DestroyedToken = {};
    };
}

HRESULT
CreateSearchExperienceFactory(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept
{
    return ish::CreateInstanceOf<SearchExperienceFactory>(Iid, Result);
}

HRESULT
CreateSearchLauncherState(
    _In_ IServiceProvider *Shell,
    _Outptr_ IImmersiveLauncherCortana **State) noexcept
{
    rt::ComPtr<SearchLauncherState> Created;
    HRESULT Status;

    *State = nullptr;
    Created.Attach(new (std::nothrow) SearchLauncherState());
    if (!Created)
        return E_OUTOFMEMORY;
    Status = Created->Connect(Shell);
    if (FAILED(Status))
    {
        Created->Close();
        return Status;
    }
    *State = static_cast<IImmersiveLauncherCortana *>(Created.Detach());
    return S_OK;
}

VOID
CloseSearchLauncherState(
    _In_ IImmersiveLauncherCortana *State) noexcept
{
    static_cast<SearchLauncherState *>(State)->Close();
}
