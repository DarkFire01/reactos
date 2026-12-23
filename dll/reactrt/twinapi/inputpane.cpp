/*
 * PROJECT:     ReactOS Shell Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.ViewManagement.InputPane and the framework input pane
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "twinapi.hpp"

/* Delay imported from api-ms-win-security-capability-l1-1-0 */
extern "C"
NTSTATUS
WINAPI
CapabilityCheck(
    _In_opt_ HANDLE TokenHandle,
    _In_ PCWSTR CapabilityName,
    _Out_ PBOOLEAN HasCapability);

namespace
{
    /* {4ce576fa-83dc-4f88-951c-9d0782b4e376} */
    const CLSID KeyboardHostClass = { 0x4ce576fa, 0x83dc, 0x4f88, { 0x95, 0x1c, 0x9d, 0x07, 0x82, 0xb4, 0xe3, 0x76 } };

    /* Display modes 1 and 3 dock the pane to the bottom; the others float over the window */
    bool
    IsDockedMode(
        _In_ INT32 DisplayMode) noexcept
    {
        return DisplayMode == 1 || DisplayMode == 3;
    }

    /*
     * Clips an input pane rectangle to a client rectangle. A floating pane covers no height: only its
     * horizontal span is kept, sitting on the bottom edge of the client area. Stretch first widens the
     * pane to the full client height, so a floating pane above or below the window still counts.
     */
    void
    ClipToClient(
        _In_ const RECT &Client,
        _In_ const RECT &Pane,
        _In_ INT32 DisplayMode,
        _In_ bool Stretch,
        _Out_ RECT *Result) noexcept
    {
        RECT Source = Pane;

        if (IsDockedMode(DisplayMode))
        {
            IntersectRect(Result, &Client, &Source);
            return;
        }

        if (Stretch)
        {
            Source.top = Client.top;
            Source.bottom = Client.bottom;
        }
        IntersectRect(Result, &Client, &Source);
        Result->top = Client.bottom;
        Result->bottom = Client.bottom;
    }

    bool
    IsZeroRect(
        _In_ const RECT &Rect) noexcept
    {
        return !Rect.left && !Rect.top && !Rect.right && !Rect.bottom;
    }

    HRESULT
    LastErrorResult() noexcept
    {
        const DWORD Error = GetLastError();
        return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
    }

    /* user32 here may lack this, so it is looked up when first needed */
    DWORD
    KeyboardInputThread() noexcept
    {
        using KeyboardThreadFn = DWORD(WINAPI *)();
        static const KeyboardThreadFn Function =
            reinterpret_cast<KeyboardThreadFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetKeyboardInputThreadId"));

        if (Function)
            return Function();
        HWND Foreground = GetForegroundWindow();
        return Foreground ? GetWindowThreadProcessId(Foreground, nullptr) : 0;
    }

    bool
    HasInputInjection() noexcept
    {
        BOOLEAN Present = FALSE;
        NTSTATUS Status = CapabilityCheck(nullptr, L"inputInjection", &Present);

        return NT_SUCCESS(Status) && Present;
    }

    class InputPaneArgs final : public rt::Object<InputPaneArgs, vm::IInputPaneVisibilityEventArgs>
    {
    public:
        explicit InputPaneArgs(
            _In_ const wf::Rect &Occluded) noexcept : m_Occluded(Occluded)
        {
        }

        static PCWSTR ClassName() noexcept { return L"Windows.UI.ViewManagement.InputPaneVisibilityEventArgs"; }

        STDMETHODIMP
        get_OccludedRect(
            _Out_ wf::Rect *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Occluded;
            return S_OK;
        }

        STDMETHODIMP
        put_EnsuredFocusedElementInView(
            _In_ boolean Value) override
        {
            m_Ensured = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_EnsuredFocusedElementInView(
            _Out_ boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Ensured;
            return S_OK;
        }

    private:
        wf::Rect m_Occluded;
        boolean m_Ensured = FALSE;
    };

    /* A framework handler kept in the global interface table; the cookie handed out is the table's */
    struct FrameworkEntry
    {
        DWORD Cookie;
        /* Client mode handlers keep the pointer they gave, which tells them apart when the pane shows */
        IFrameworkInputPaneHandler *ClientHandler;
    };

    /*
     * The input pane of one window. It is the window service the input host calls when the pane
     * comes and goes, and it is registered only while someone listens.
     */
    class InputPaneSource final : public rt::Object<InputPaneSource, vm::IInputPane, vm::IInputPane2, vm::IInputPaneControl,
                                                    rt::Cloaked<IInputPaneNotify>, rt::Cloaked<IFrameworkInputPane>,
                                                    rt::Cloaked<IFrameworkInputPaneEx>>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;

        explicit InputPaneSource(
            _In_ HWND Window) noexcept : m_Window(Window)
        {
        }

        ~InputPaneSource()
        {
            for (const FrameworkEntry &Entry : m_Framework)
            {
                RevokeGlobal(Entry.Cookie);
                if (Entry.ClientHandler)
                    Entry.ClientHandler->Release();
            }
        }

        static PCWSTR ClassName() noexcept { return L"Windows.UI.ViewManagement.InputPane"; }

        /* IInputPane */
        STDMETHODIMP
        add_Showing(
            _In_ vm::IInputPaneVisibilityHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return AddListener(m_Showing, Handler, Token);
        }

        STDMETHODIMP
        remove_Showing(
            _In_ EventRegistrationToken Token) override
        {
            const HRESULT Status = m_Showing.Remove(Token);
            ReleaseServiceIfIdle();
            return Status;
        }

        STDMETHODIMP
        add_Hiding(
            _In_ vm::IInputPaneVisibilityHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return AddListener(m_Hiding, Handler, Token);
        }

        STDMETHODIMP
        remove_Hiding(
            _In_ EventRegistrationToken Token) override
        {
            const HRESULT Status = m_Hiding.Remove(Token);
            ReleaseServiceIfIdle();
            return Status;
        }

        STDMETHODIMP
        get_OccludedRect(
            _Out_ wf::Rect *Value) override
        {
            if (!Value)
                return E_POINTER;
            return CurrentRects(Value, nullptr);
        }

        /* IInputPane2: the answer is whether the keyboard host took the request; the call itself always succeeds */
        STDMETHODIMP
        TryShow(
            _Out_ boolean *Result) override
        {
            return AskKeyboardHost(true, Result);
        }

        STDMETHODIMP
        TryHide(
            _Out_ boolean *Result) override
        {
            return AskKeyboardHost(false, Result);
        }

        /* IInputPaneControl: the pane is never reported visible and cannot be shown this way */
        STDMETHODIMP
        get_Visible(
            _Out_ boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = FALSE;
            return S_OK;
        }

        STDMETHODIMP
        put_Visible(
            _In_ boolean Value) override
        {
            UNREFERENCED_PARAMETER(Value);
            return S_OK;
        }

        /* IInputPaneNotify */
        STDMETHODIMP
        Showing(
            _In_ const RECT *Screen,
            _In_ const RECT *OccludedClient,
            _In_ const RECT *ClientScreen,
            _In_ const RECT *Client,
            _In_ INT32 DisplayMode) override
        {
            const bool WasShowing = m_PaneShowing;
            boolean HidingEnsured = FALSE;
            boolean ShowingEnsured = FALSE;
            wf::Rect Occluded = {};

            m_PaneShowing = true;
            if (SUCCEEDED(OccludedClientDips(Screen, OccludedClient, Client, DisplayMode, &Occluded)))
            {
                rt::ComPtr<InputPaneArgs> Args = rt::Make<InputPaneArgs>(Occluded);
                if (Args)
                {
                    /* A pane that moves while shown hides first, with an empty rectangle */
                    if (WasShowing)
                    {
                        rt::ComPtr<InputPaneArgs> Empty = rt::Make<InputPaneArgs>(wf::Rect{});
                        if (Empty)
                            m_Hiding.Invoke(static_cast<vm::IInputPane *>(this), Empty.Get());
                        Args->get_EnsuredFocusedElementInView(&HidingEnsured);
                    }
                    m_Showing.Invoke(static_cast<vm::IInputPane *>(this), Args.Get());
                    Args->get_EnsuredFocusedElementInView(&ShowingEnsured);
                }
            }

            std::vector<FrameworkEntry> Entries = SnapshotFramework();
            for (const FrameworkEntry &Entry : Entries)
            {
                rt::ComPtr<IFrameworkInputPaneHandler> Handler = HandlerFromGlobal(Entry.Cookie);
                RECT Location;

                if (!Handler)
                    continue;
                const bool ClientMode = IsClientHandler(Handler.Get());
                if (FAILED(FrameworkScreenRect(*Screen, *ClientScreen, ClientMode, DisplayMode, &Location)))
                    continue;
                if (WasShowing && ClientMode)
                    Handler->Hiding(!HidingEnsured);
                Handler->Showing(&Location, !ShowingEnsured);
            }
            return S_OK;
        }

        STDMETHODIMP
        Hiding(
            _In_ INT32 DisplayMode) override
        {
            boolean Ensured = FALSE;

            UNREFERENCED_PARAMETER(DisplayMode);
            m_PaneShowing = false;

            rt::ComPtr<InputPaneArgs> Args = rt::Make<InputPaneArgs>(wf::Rect{});
            if (Args)
            {
                m_Hiding.Invoke(static_cast<vm::IInputPane *>(this), Args.Get());
                Args->get_EnsuredFocusedElementInView(&Ensured);
            }

            std::vector<FrameworkEntry> Entries = SnapshotFramework();
            for (const FrameworkEntry &Entry : Entries)
            {
                rt::ComPtr<IFrameworkInputPaneHandler> Handler = HandlerFromGlobal(Entry.Cookie);
                if (Handler)
                    Handler->Hiding(!Ensured);
            }
            return S_OK;
        }

        /* IFrameworkInputPane */
        STDMETHODIMP
        Advise(
            _In_ IUnknown *Window,
            _In_ IFrameworkInputPaneHandler *Handler,
            _Out_ DWORD *Cookie) override
        {
            UNREFERENCED_PARAMETER(Window);
            return AddFramework(FrameworkPaneModeClient, Handler, Cookie, false);
        }

        STDMETHODIMP
        AdviseWithHWND(
            _In_ HWND Window,
            _In_ IFrameworkInputPaneHandler *Handler,
            _Out_ DWORD *Cookie) override
        {
            UNREFERENCED_PARAMETER(Window);
            return AddFramework(FrameworkPaneModeScreen, Handler, Cookie, false);
        }

        /* A cookie this window did not hand out is refused */
        STDMETHODIMP
        Unadvise(
            _In_ DWORD Cookie) override
        {
            HRESULT Status = E_INVALIDARG;
            IFrameworkInputPaneHandler *ClientHandler = nullptr;

            {
                std::scoped_lock Guard(m_Lock);
                for (auto Where = m_Framework.begin(); Where != m_Framework.end(); ++Where)
                {
                    if (Where->Cookie != Cookie)
                        continue;
                    ClientHandler = Where->ClientHandler;
                    m_Framework.erase(Where);
                    Status = S_OK;
                    break;
                }
                m_HasFramework = !m_Framework.empty();
            }
            if (SUCCEEDED(Status))
            {
                RevokeGlobal(Cookie);
                if (ClientHandler)
                    ClientHandler->Release();
            }
            ReleaseServiceIfIdle();
            return Status;
        }

        STDMETHODIMP
        Location(
            _Out_ RECT *ScreenLocation) override
        {
            UNREFERENCED_PARAMETER(ScreenLocation);
            return E_NOTIMPL;
        }

        /* IFrameworkInputPaneEx */
        STDMETHODIMP
        AdviseWithBehaviorMode(
            _In_ IUnknown *Window,
            _In_ FrameworkPaneMode Mode,
            _In_ IFrameworkInputPaneHandler *Handler,
            _Out_ DWORD *Cookie) override
        {
            UNREFERENCED_PARAMETER(Window);
            return AddFramework(Mode, Handler, Cookie, false);
        }

        STDMETHODIMP
        AdviseWithHWNDAndBehaviorMode(
            _In_ HWND Window,
            _In_ FrameworkPaneMode Mode,
            _In_ IFrameworkInputPaneHandler *Handler,
            _Out_ DWORD *Cookie) override
        {
            UNREFERENCED_PARAMETER(Window);
            return AddFramework(Mode, Handler, Cookie, false);
        }

        STDMETHODIMP
        AdviseWithInputPaneCheck(
            _In_ IUnknown *Window,
            _In_ IFrameworkInputPaneHandler *Handler,
            _Out_ DWORD *Cookie) override
        {
            UNREFERENCED_PARAMETER(Window);
            return AddFramework(FrameworkPaneModeClient, Handler, Cookie, true);
        }

        STDMETHODIMP
        AdviseWithInputPaneCheckForUIContext(
            _In_ IUnknown *Context,
            _In_ IFrameworkInputPaneHandler *Handler,
            _Out_ DWORD *Cookie) override
        {
            UNREFERENCED_PARAMETER(Context);
            return AddFramework(FrameworkPaneModeClient, Handler, Cookie, true);
        }

    private:
        static rt::ComPtr<IGlobalInterfaceTable>
        GlobalTable() noexcept
        {
            return rt::GlobalCookie::Open();
        }

        static HRESULT
        RevokeGlobal(
            _In_ DWORD Cookie) noexcept
        {
            rt::ComPtr<IGlobalInterfaceTable> Table = GlobalTable();
            return Table ? Table->RevokeInterfaceFromGlobal(Cookie) : E_NOINTERFACE;
        }

        static rt::ComPtr<IFrameworkInputPaneHandler>
        HandlerFromGlobal(
            _In_ DWORD Cookie) noexcept
        {
            rt::ComPtr<IUnknown> Registered;
            rt::ComPtr<IFrameworkInputPaneHandler> Handler;

            if (rt::ComPtr<IGlobalInterfaceTable> Table = GlobalTable())
                Table->GetInterfaceFromGlobal(Cookie, IID_IUnknown, Registered.PutVoid());
            if (Registered)
                Registered.As(Handler);
            return Handler;
        }

        std::vector<FrameworkEntry>
        SnapshotFramework()
        {
            std::scoped_lock Guard(m_Lock);
            return m_Framework;
        }

        bool
        IsClientHandler(
            _In_ IFrameworkInputPaneHandler *Handler)
        {
            std::scoped_lock Guard(m_Lock);
            for (const FrameworkEntry &Entry : m_Framework)
            {
                if (Entry.ClientHandler && Entry.ClientHandler == Handler)
                    return true;
            }
            return false;
        }

        template <class Source>
        HRESULT
        AddListener(
            _In_ Source &Event,
            _In_ vm::IInputPaneVisibilityHandler *Handler,
            _Out_ EventRegistrationToken *Token)
        {
            HRESULT Status = Event.Add(Handler, Token);
            if (FAILED(Status))
                return Status;

            Status = EnsureService();
            if (FAILED(Status))
            {
                Event.Remove(*Token);
                Token->value = 0;
            }
            return Status;
        }

        HRESULT
        EnsureService() noexcept
        {
            if (m_ServiceRegistered)
                return S_OK;

            const HRESULT Status = TwRegisterWindowService(m_Window, TwInputPaneService, Identity());
            m_ServiceRegistered = SUCCEEDED(Status);
            return Status;
        }

        /* With no listener of any kind left the window stops offering the service */
        void
        ReleaseServiceIfIdle() noexcept
        {
            if (!m_Showing.Empty() || !m_Hiding.Empty() || m_HasFramework || !m_ServiceRegistered)
                return;
            TwUnregisterWindowService(m_Window, TwInputPaneService);
            m_ServiceRegistered = false;
        }

        HRESULT
        AddFramework(
            _In_ FrameworkPaneMode Mode,
            _In_ IFrameworkInputPaneHandler *Handler,
            _Out_ DWORD *Cookie,
            _In_ bool ReportIfShown)
        {
            rt::ComPtr<IGlobalInterfaceTable> Table = GlobalTable();
            FrameworkEntry Entry = {};

            if (!Table)
                return E_NOINTERFACE;
            HRESULT Status = Table->RegisterInterfaceInGlobal(Handler, IID_IUnknown, &Entry.Cookie);
            if (FAILED(Status))
                return Status;
            *Cookie = Entry.Cookie;

            Status = EnsureService();
            if (SUCCEEDED(Status))
            {
                if (Mode == FrameworkPaneModeClient)
                    Entry.ClientHandler = Handler;
                try
                {
                    std::scoped_lock Guard(m_Lock);
                    m_Framework.push_back(Entry);
                }
                catch (...)
                {
                    Status = E_OUTOFMEMORY;
                }
            }
            if (FAILED(Status))
            {
                Table->RevokeInterfaceFromGlobal(Entry.Cookie);
                *Cookie = 0;
                return Status;
            }
            if (Entry.ClientHandler)
                Entry.ClientHandler->AddRef();
            m_HasFramework = true;

            if (!ReportIfShown)
                return S_OK;

            /* A pane already on screen is reported at once to the page and to the new handler */
            wf::Rect Occluded = {};
            RECT Location = {};
            Status = CurrentRects(&Occluded, &Location);
            if (SUCCEEDED(Status) && !IsRectEmpty(&Location))
            {
                rt::ComPtr<InputPaneArgs> Args = rt::Make<InputPaneArgs>(Occluded);
                if (Args)
                {
                    boolean Ensured = FALSE;
                    m_Showing.Invoke(static_cast<vm::IInputPane *>(this), Args.Get());
                    Args->get_EnsuredFocusedElementInView(&Ensured);
                    Handler->Showing(&Location, !Ensured);
                }
            }
            return Status;
        }

        /* Where the input host has the pane, asking a fresh broker once if the cached one fails */
        HRESULT
        PaneLocation(
            _Out_ RECT *Screen,
            _Out_ INT32 *DisplayMode) noexcept
        {
            HRESULT Status;

            *DisplayMode = 0;
            SetRectEmpty(Screen);
            if (!m_Location)
            {
                Status = NewLocation();
                if (FAILED(Status))
                    return Status;
            }
            if (SUCCEEDED(m_Location->GetLocation(Screen, DisplayMode)))
                return S_OK;

            m_Location.Reset();
            Status = NewLocation();
            if (SUCCEEDED(Status))
                Status = m_Location->GetLocation(Screen, DisplayMode);
            return Status;
        }

        HRESULT
        NewLocation() noexcept
        {
            rt::ComPtr<IShellBroker> Broker;
            HRESULT Status = TwShellBroker(Broker.Put());
            if (SUCCEEDED(Status))
                Status = Broker->GetInputHostLocation(m_Location.Put());
            return Status;
        }

        HRESULT
        CurrentRects(
            _Out_ wf::Rect *Occluded,
            _Out_opt_ RECT *FrameworkScreen) noexcept
        {
            const RECT NoClient = {};
            RECT Screen;
            INT32 DisplayMode;

            HRESULT Status = PaneLocation(&Screen, &DisplayMode);
            if (SUCCEEDED(Status))
                Status = OccludedClientDips(&Screen, &NoClient, &NoClient, DisplayMode, Occluded);
            if (FrameworkScreen && SUCCEEDED(Status))
                Status = FrameworkScreenRect(Screen, NoClient, true, DisplayMode, FrameworkScreen);
            return Status;
        }

        /* The part of the client area the pane covers, in device independent pixels */
        HRESULT
        OccludedClientDips(
            _In_ const RECT *Screen,
            _In_ const RECT *OccludedClient,
            _In_ const RECT *Client,
            _In_ INT32 DisplayMode,
            _Out_ wf::Rect *Dips) noexcept
        {
            RECT Pane = *OccludedClient;
            RECT Area = *Client;
            RECT Covered;

            if (IsZeroRect(Area) || IsZeroRect(Pane))
            {
                Pane = *Screen;
                MapWindowPoints(nullptr, m_Window, reinterpret_cast<POINT *>(&Pane), 2);
                if (!GetClientRect(m_Window, &Area))
                {
                    const HRESULT Status = LastErrorResult();
                    if (FAILED(Status))
                        return Status;
                }
            }

            ClipToClient(Area, Pane, DisplayMode, true, &Covered);
            const float Scale = 100.0f / static_cast<float>(GetScaleFactorForDevice(DEVICE_IMMERSIVE));
            Dips->X = static_cast<float>(Covered.left) * Scale;
            Dips->Y = static_cast<float>(Covered.top) * Scale;
            Dips->Width = static_cast<float>(Covered.right - Covered.left) * Scale;
            Dips->Height = static_cast<float>(Covered.bottom - Covered.top) * Scale;
            return S_OK;
        }

        /* Client mode handlers get the pane clipped to the window, the others the raw screen rectangle */
        HRESULT
        FrameworkScreenRect(
            _In_ const RECT &Screen,
            _In_ const RECT &ClientScreen,
            _In_ bool ClientMode,
            _In_ INT32 DisplayMode,
            _Out_ RECT *Result) noexcept
        {
            RECT Area = ClientScreen;

            if (!ClientMode)
            {
                *Result = Screen;
                return S_OK;
            }

            SetRectEmpty(Result);
            if (IsZeroRect(Area))
            {
                if (!GetClientRect(m_Window, &Area))
                {
                    const HRESULT Status = LastErrorResult();
                    if (FAILED(Status))
                        return Status;
                }
                MapWindowPoints(m_Window, nullptr, reinterpret_cast<POINT *>(&Area), 2);
            }
            ClipToClient(Area, Screen, DisplayMode, false, Result);
            return S_OK;
        }

        /* Only the thread with keyboard focus, or a caller allowed to inject input, may move the keyboard */
        bool
        CallerOwnsKeyboard() noexcept
        {
            return KeyboardInputThread() == GetWindowThreadProcessId(m_Window, nullptr) || HasInputInjection();
        }

        HRESULT
        AskKeyboardHost(
            _In_ bool Show,
            _Out_ boolean *Result) noexcept
        {
            rt::ComPtr<IKeyboardHost> Host;

            if (!Result)
                return E_POINTER;
            *Result = FALSE;
            if (!CallerOwnsKeyboard())
                return S_OK;

            if (SUCCEEDED(CoCreateInstance(KeyboardHostClass, nullptr, CLSCTX_ALL, __uuidof(IKeyboardHost), Host.PutVoid())))
                *Result = SUCCEEDED(Show ? Host->Show() : Host->Hide());
            return S_OK;
        }

        const HWND m_Window;
        rt::EventSource<vm::IInputPaneVisibilityHandler> m_Showing{ rt::EventWrap::Direct };
        rt::EventSource<vm::IInputPaneVisibilityHandler> m_Hiding{ rt::EventWrap::Direct };
        std::mutex m_Lock;
        std::vector<FrameworkEntry> m_Framework;
        rt::ComPtr<IInputHostLocation> m_Location;
        std::atomic<bool> m_HasFramework{ false };
        std::atomic<bool> m_ServiceRegistered{ false };
        std::atomic<bool> m_PaneShowing{ false };
    };

    class InputPaneFactory final
        : public rt::ActivationFactory<InputPaneFactory, vm::IInputPaneStatics, vm::IInputPaneStatics2, rt::Cloaked<vm::IInputPaneInterop>>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.UI.ViewManagement.InputPane"; }

        STDMETHODIMP
        GetForCurrentView(
            _Outptr_ vm::IInputPane **InputPane) override
        {
            HWND Window;

            if (!InputPane)
                return E_POINTER;
            *InputPane = nullptr;
            const HRESULT Status = TwCurrentCoreWindow(&Window);
            if (FAILED(Status))
                return Status;
            return TwInputPaneForWindow(Window, __uuidof(vm::IInputPane), reinterpret_cast<void **>(InputPane));
        }

        STDMETHODIMP
        GetForUIContext(
            _In_ ABI::Windows::UI::IUIContext *Context,
            _Outptr_ vm::IInputPane **InputPane) override
        {
            HWND Window;

            if (!InputPane)
                return E_POINTER;
            *InputPane = nullptr;
            if (!Context)
                return E_INVALIDARG;
            const HRESULT Status = TwWindowFromUIContext(Context, &Window);
            if (FAILED(Status))
                return Status;
            return TwInputPaneForWindow(Window, __uuidof(vm::IInputPane), reinterpret_cast<void **>(InputPane));
        }

        STDMETHODIMP
        GetForWindow(
            _In_ HWND Window,
            _In_ REFIID Iid,
            _Outptr_ void **InputPane) override
        {
            if (!InputPane)
                return E_POINTER;
            return TwInputPaneForWindow(Window, Iid, InputPane);
        }
    };

    /* A framework handler registration: the window, the cookie handed out and the window's own cookie */
    struct FrameworkRegistration
    {
        HWND Window;
        DWORD Cookie;
        DWORD InnerCookie;
    };

    /* The FrameworkInputPane COM class; it forwards each registration to the input pane of the window */
    class FrameworkInputPane final : public IFrameworkInputPane, public IFrameworkInputPaneEx
    {
    public:
        FrameworkInputPane() noexcept
        {
            rt::ObjectCount.fetch_add(1);
        }

        ~FrameworkInputPane()
        {
            for (const FrameworkRegistration &Entry : m_Registrations)
            {
                rt::ComPtr<IFrameworkInputPane> Pane;
                if (SUCCEEDED(TwQueryWindowService(Entry.Window, TwInputPaneService, __uuidof(IFrameworkInputPane), Pane.PutVoid())))
                    Pane->Unadvise(Entry.InnerCookie);
            }
            rt::ObjectCount.fetch_sub(1);
        }

        STDMETHODIMP
        QueryInterface(
            _In_ REFIID Iid,
            _Outptr_ void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, __uuidof(IFrameworkInputPane)))
                *Object = static_cast<IFrameworkInputPane *>(this);
            else if (IsEqualIID(Iid, __uuidof(IFrameworkInputPaneEx)))
                *Object = static_cast<IFrameworkInputPaneEx *>(this);
            else
            {
                *Object = nullptr;
                return E_NOINTERFACE;
            }
            AddRef();
            return S_OK;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return ++m_References; }

        STDMETHODIMP_(ULONG)
        Release() override
        {
            const ULONG Remaining = --m_References;
            if (Remaining == 0)
                delete this;
            return Remaining;
        }

        /* IFrameworkInputPane */
        STDMETHODIMP
        Advise(
            _In_ IUnknown *Window,
            _In_ IFrameworkInputPaneHandler *Handler,
            _Out_ DWORD *Cookie) override
        {
            return AdviseCoreWindow(Window, Handler, Cookie, false);
        }

        STDMETHODIMP
        AdviseWithHWND(
            _In_ HWND Window,
            _In_ IFrameworkInputPaneHandler *Handler,
            _Out_ DWORD *Cookie) override
        {
            return AdviseWindow(Window, nullptr, Handler, Cookie, false);
        }

        STDMETHODIMP
        Unadvise(
            _In_ DWORD Cookie) override
        {
            FrameworkRegistration Found = {};
            bool Present = false;
            rt::ComPtr<IFrameworkInputPane> Pane;

            {
                std::scoped_lock Guard(m_Lock);
                for (auto Where = m_Registrations.begin(); Where != m_Registrations.end(); ++Where)
                {
                    if (Where->Cookie == Cookie)
                    {
                        Found = *Where;
                        m_Registrations.erase(Where);
                        Present = true;
                        break;
                    }
                }
            }
            if (!Present)
                return TYPE_E_ELEMENTNOTFOUND;

            HRESULT Status = TwInputPaneForWindow(Found.Window, __uuidof(IFrameworkInputPane), Pane.PutVoid());
            if (SUCCEEDED(Status))
                Status = Pane->Unadvise(Found.InnerCookie);
            return Status;
        }

        /* A docked pane seen by a client mode user is pushed down to the bottom of its monitor */
        STDMETHODIMP
        Location(
            _Out_ RECT *ScreenLocation) override
        {
            INT32 DisplayMode = 0;

            if (!ScreenLocation)
                return E_INVALIDARG;
            SetRectEmpty(ScreenLocation);

            HRESULT Status = S_OK;
            if (!m_Location)
                Status = NewLocation();
            if (FAILED(Status))
                return Status;

            Status = m_Location->GetLocation(ScreenLocation, &DisplayMode);
            if (FAILED(Status))
            {
                m_Location.Reset();
                Status = NewLocation();
                if (SUCCEEDED(Status))
                    Status = m_Location->GetLocation(ScreenLocation, &DisplayMode);
            }

            if (SUCCEEDED(Status) && IsDockedMode(DisplayMode) && m_Mode == FrameworkPaneModeClient)
            {
                ScreenLocation->top = ScreenLocation->bottom;
                HMONITOR Monitor = MonitorFromRect(ScreenLocation, MONITOR_DEFAULTTONEAREST);
                MONITORINFO Info = { sizeof(Info) };
                if (Monitor && GetMonitorInfoW(Monitor, &Info))
                {
                    ScreenLocation->top = Info.rcMonitor.bottom;
                    ScreenLocation->bottom = Info.rcMonitor.bottom;
                }
            }
            return Status;
        }

        /* IFrameworkInputPaneEx */
        STDMETHODIMP
        AdviseWithBehaviorMode(
            _In_ IUnknown *Window,
            _In_ FrameworkPaneMode Mode,
            _In_ IFrameworkInputPaneHandler *Handler,
            _Out_ DWORD *Cookie) override
        {
            m_Mode = Mode;
            return Advise(Window, Handler, Cookie);
        }

        STDMETHODIMP
        AdviseWithHWNDAndBehaviorMode(
            _In_ HWND Window,
            _In_ FrameworkPaneMode Mode,
            _In_ IFrameworkInputPaneHandler *Handler,
            _Out_ DWORD *Cookie) override
        {
            m_Mode = Mode;
            return AdviseWithHWND(Window, Handler, Cookie);
        }

        STDMETHODIMP
        AdviseWithInputPaneCheck(
            _In_ IUnknown *Window,
            _In_ IFrameworkInputPaneHandler *Handler,
            _Out_ DWORD *Cookie) override
        {
            return AdviseCoreWindow(Window, Handler, Cookie, true);
        }

        STDMETHODIMP
        AdviseWithInputPaneCheckForUIContext(
            _In_ IUnknown *Context,
            _In_ IFrameworkInputPaneHandler *Handler,
            _Out_ DWORD *Cookie) override
        {
            HWND Window;

            if (Cookie)
                *Cookie = 0;
            if (!Context || !Handler || !Cookie)
                return E_INVALIDARG;
            if (FAILED(TwWindowFromUIContext(Context, &Window)))
                return E_INVALIDARG;
            return AdviseWindow(Window, nullptr, Handler, Cookie, true);
        }

    private:
        HRESULT
        NewLocation() noexcept
        {
            rt::ComPtr<IShellBroker> Broker;
            HRESULT Status = TwShellBroker(Broker.Put());
            if (SUCCEEDED(Status))
                Status = Broker->GetInputHostLocation(m_Location.Put());
            return Status;
        }

        HRESULT
        AdviseCoreWindow(
            _In_ IUnknown *Window,
            _In_ IFrameworkInputPaneHandler *Handler,
            _Out_ DWORD *Cookie,
            _In_ bool ReportIfShown)
        {
            rt::ComPtr<ICoreWindowInterop> Interop;
            HWND Handle = nullptr;

            if (Cookie)
                *Cookie = 0;
            if (!Window || !Handler || !Cookie)
                return E_INVALIDARG;

            HRESULT Status = Window->QueryInterface(__uuidof(ICoreWindowInterop), Interop.PutVoid());
            if (SUCCEEDED(Status))
                Status = Interop->get_WindowHandle(&Handle);
            if (SUCCEEDED(Status))
                Status = AdviseWindow(Handle, Window, Handler, Cookie, ReportIfShown);
            return Status;
        }

        /* A CoreWindow registration is client mode unless a mode was chosen; a bare window is screen mode */
        HRESULT
        AdviseWindow(
            _In_ HWND Window,
            _In_opt_ IUnknown *CoreWindow,
            _In_ IFrameworkInputPaneHandler *Handler,
            _Out_ DWORD *Cookie,
            _In_ bool ReportIfShown)
        {
            rt::ComPtr<IFrameworkInputPane> Pane;
            DWORD Inner = 0;

            if (Cookie)
                *Cookie = 0;
            if (!Window || !Handler || !Cookie)
                return E_INVALIDARG;

            HRESULT Status = TwInputPaneForWindow(Window, __uuidof(IFrameworkInputPane), Pane.PutVoid());
            if (FAILED(Status))
                return Status;

            if (CoreWindow)
            {
                if (m_Mode == FrameworkPaneModeNone)
                    m_Mode = FrameworkPaneModeClient;
                if (ReportIfShown)
                {
                    rt::ComPtr<IFrameworkInputPaneEx> Extended;
                    Status = Pane.As(Extended);
                    if (SUCCEEDED(Status))
                        Status = Extended->AdviseWithInputPaneCheck(CoreWindow, Handler, &Inner);
                }
                else
                {
                    Status = Pane->Advise(CoreWindow, Handler, &Inner);
                }
            }
            else
            {
                if (m_Mode == FrameworkPaneModeNone)
                    m_Mode = FrameworkPaneModeScreen;
                Status = Pane->AdviseWithHWND(Window, Handler, &Inner);
            }
            if (FAILED(Status))
                return Status;

            const DWORD Assigned = static_cast<DWORD>(InterlockedIncrement(&m_NextCookie));
            try
            {
                std::scoped_lock Guard(m_Lock);
                m_Registrations.push_back({ Window, Assigned, Inner });
            }
            catch (...)
            {
                Pane->Unadvise(Inner);
                return E_OUTOFMEMORY;
            }
            *Cookie = Assigned;
            return S_OK;
        }

        std::atomic<ULONG> m_References{ 1 };
        LONG m_NextCookie = 0;
        std::mutex m_Lock;
        std::vector<FrameworkRegistration> m_Registrations;
        FrameworkPaneMode m_Mode = FrameworkPaneModeNone;
        rt::ComPtr<IInputHostLocation> m_Location;
    };

    class FrameworkInputPaneClassFactory final : public IClassFactory
    {
    public:
        FrameworkInputPaneClassFactory() noexcept
        {
            rt::ObjectCount.fetch_add(1);
        }

        ~FrameworkInputPaneClassFactory()
        {
            rt::ObjectCount.fetch_sub(1);
        }

        STDMETHODIMP
        QueryInterface(
            _In_ REFIID Iid,
            _Outptr_ void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_IClassFactory))
            {
                *Object = static_cast<IClassFactory *>(this);
                AddRef();
                return S_OK;
            }
            *Object = nullptr;
            return E_NOINTERFACE;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return ++m_References; }

        STDMETHODIMP_(ULONG)
        Release() override
        {
            const ULONG Remaining = --m_References;
            if (Remaining == 0)
                delete this;
            return Remaining;
        }

        STDMETHODIMP
        CreateInstance(
            _In_opt_ IUnknown *Outer,
            _In_ REFIID Iid,
            _Outptr_ void **Object) override
        {
            if (!Object)
                return E_POINTER;
            *Object = nullptr;
            if (Outer)
                return CLASS_E_NOAGGREGATION;

            FrameworkInputPane *Created = new (std::nothrow) FrameworkInputPane();
            if (!Created)
                return E_OUTOFMEMORY;
            const HRESULT Status = Created->QueryInterface(Iid, Object);
            Created->Release();
            return Status;
        }

        STDMETHODIMP
        LockServer(
            _In_ BOOL Lock) override
        {
            if (Lock)
                rt::ObjectCount.fetch_add(1);
            else
                rt::ObjectCount.fetch_sub(1);
            return S_OK;
        }

    private:
        std::atomic<ULONG> m_References{ 1 };
    };
}

/* The window's registered input pane, or a new one that registers itself once someone listens */
HRESULT
TwInputPaneForWindow(
    _In_ HWND Window,
    _In_ REFIID Iid,
    _Outptr_ void **Object) noexcept
{
    HRESULT Status = TwQueryWindowService(Window, TwInputPaneService, Iid, Object);
    if (Status != REGDB_E_IIDNOTREG)
        return Status;

    *Object = nullptr;
    rt::ComPtr<InputPaneSource> Source = rt::Make<InputPaneSource>(Window);
    if (!Source)
        return E_OUTOFMEMORY;
    return Source->QueryInterface(Iid, Object);
}

HRESULT
TwCreateInputPaneFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<InputPaneFactory>(Factory);
}

HRESULT
TwCreateFrameworkInputPaneClassFactory(
    _In_ REFIID Iid,
    _Outptr_ void **Object) noexcept
{
    FrameworkInputPaneClassFactory *Factory = new (std::nothrow) FrameworkInputPaneClassFactory();
    if (!Factory)
        return E_OUTOFMEMORY;
    const HRESULT Status = Factory->QueryInterface(Iid, Object);
    Factory->Release();
    return Status;
}
