/*
 * PROJECT:     ReactOS Application Model Core
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     CoreApplicationView, its title bar, and the thread each view runs on
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"

/* Wait flags of CoWaitForMultipleHandles the ReactOS SDK does not name yet: serve calls and window messages */
static constexpr DWORD AcWaitDispatchCalls = 0x8;
static constexpr DWORD AcWaitDispatchMessages = 0x10;

/* What a window factory returns when the view gets no window, as in design mode */
static constexpr HRESULT AcNoWindow = static_cast<HRESULT>(0xCDE00000);

/*
 * A view interface Windows lists in GetIids without documenting it. It is answered so QueryInterface
 * agrees with GetIids; every slot reports E_NOTIMPL.
 */
struct __declspec(uuid("ff022ffc-f4f6-4a09-b3ae-69728520d2dd")) __declspec(novtable) IViewUnsupported : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE Reserved6() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved7() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved8() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved9() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved10() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved11() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved12() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved13() = 0;
};

/* The shell's side of activating a window: the navigation client a CoreWindow hands out */
struct __declspec(uuid("0764019b-52c1-41f9-b6f2-9cc205973692")) __declspec(novtable) IWindowNavigationHost : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_NavigationClient(IInspectable **Client) = 0;
};

struct __declspec(novtable) IWindowNavigationClient : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE Reserved6() = 0;
    virtual HRESULT STDMETHODCALLTYPE Activate(waa::ISplashScreen *Splash) = 0;
};

struct __declspec(uuid("075be329-825a-4f2a-a8af-cd2f9a8102ec")) __declspec(novtable) IActivationPreparer : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE PrepareToActivateAsync(UINT64 ActivationId, wf::IAsyncAction **Action) = 0;
};

/* The same handshake through the application activation adapter of ICoreWindowAdapterInterop */
struct __declspec(uuid("9bb149d2-e124-47c1-9f56-847d21262d6d")) __declspec(novtable) IAppActivationAdapter : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE PrepareToActivate(UINT64 ActivationId, wf::IAsyncAction **Action) = 0;
    virtual HRESULT STDMETHODCALLTYPE Activate(waa::ISplashScreen *Splash) = 0;
};

/* Presentation events of the shell's view client adapter, from ICoreWindowAdapterInterop */
struct __declspec(uuid("c7e65ce2-fad5-5e3b-9c58-186ca8c1dd57")) __declspec(novtable) IObjectEventHandler : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable *Sender, IInspectable *Args) = 0;
};

struct __declspec(uuid("c86d297c-6302-41aa-9d05-724129611e32")) __declspec(novtable) IViewPresentationSource : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE add_PresentationLoading(IObjectEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_PresentationLoading(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_PresentationUnloaded(IObjectEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_PresentationUnloaded(EventRegistrationToken Token) = 0;
};

struct __declspec(uuid("7e43874c-353e-455f-977a-9cd7501c80d8")) __declspec(novtable) IPresentationEventArgs : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE GetDeferral(wf::IDeferral **Deferral) = 0;
};

class CoreApplicationView;

/* Everything about one view; the view thread owns the framework view and the window */
class ViewHost
{
public:
    bool Main = false;

    /* Lives on its creator's thread around a window the creator owns, with no view thread of its own */
    bool NonImmersive = false;
    rt::ComPtr<wac::IFrameworkViewSource> Source;
    rt::String RuntimeType;
    DWORD ThreadId = 0;
    HANDLE Thread = nullptr;
    std::atomic<ViewState> State{ ViewState::Created };
    std::atomic<bool> Closing{ false };
    HANDLE InitDone = nullptr;
    HANDLE Ready = nullptr;
    HANDLE WorkPosted = nullptr;
    HRESULT InitStatus = S_OK;

    /* Work handed to the view thread before its window has a dispatcher */
    std::mutex WorkLock;
    std::vector<std::function<void()>> Work;

    /* Read from any thread, written on the view thread */
    std::mutex Lock;
    rt::ComPtr<CoreApplicationView> View;
    rt::ComPtr<wuc::ICoreWindow> Window;
    rt::ComPtr<wuc::ICoreDispatcher> Dispatcher;

    /* View thread only */
    rt::ComPtr<wac::IFrameworkView> Provider;
    bool Visible = false;

    /* Visibility changes that arrive before the framework view runs; its event loop handles them */
    std::vector<rt::ComPtr<wuc::IDispatchedHandler>> Deferred;

    ~ViewHost()
    {
        for (HANDLE Handle : { InitDone, Ready, WorkPosted, Thread })
        {
            if (Handle)
                CloseHandle(Handle);
        }
    }

    void
    SetState(
        _In_ ViewState Next) noexcept
    {
        ViewState Current = State.load();
        while (Current < Next && !State.compare_exchange_weak(Current, Next))
        {
        }
    }

    rt::ComPtr<wuc::ICoreDispatcher>
    GetDispatcher()
    {
        std::scoped_lock Guard(Lock);
        return Dispatcher;
    }
};

namespace
{
    using TitleBarHandler = wf::ITypedEventHandler<wac::CoreApplicationViewTitleBar *, IInspectable *>;

    class CoreApplicationViewTitleBar final : public rt::Object<CoreApplicationViewTitleBar, wac::ICoreApplicationViewTitleBar>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.Core.CoreApplicationViewTitleBar"; }

        explicit CoreApplicationViewTitleBar(
            std::weak_ptr<ViewHost> Host) noexcept : m_Host(std::move(Host))
        {
        }

        STDMETHODIMP
        put_ExtendViewIntoTitleBar(
            boolean Value) override
        {
            m_Extend.store(Value != FALSE);
            return S_OK;
        }

        STDMETHODIMP
        get_ExtendViewIntoTitleBar(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Extend.load();
            return S_OK;
        }

        /* The system draws no caption controls into the view, so nothing overlaps it */
        STDMETHODIMP
        get_SystemOverlayLeftInset(
            DOUBLE *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = 0;
            return S_OK;
        }

        STDMETHODIMP
        get_SystemOverlayRightInset(
            DOUBLE *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = 0;
            return S_OK;
        }

        STDMETHODIMP
        get_Height(
            DOUBLE *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = 0;
            return S_OK;
        }

        STDMETHODIMP
        add_LayoutMetricsChanged(
            TitleBarHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_LayoutMetricsChanged.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_LayoutMetricsChanged(
            EventRegistrationToken Token) override
        {
            return m_LayoutMetricsChanged.Remove(Token);
        }

        /* The title bar shows while the window of the view does */
        STDMETHODIMP
        get_IsVisible(
            boolean *Value) override
        {
            rt::ComPtr<ICoreWindowInterop> Interop;
            HWND Window = nullptr;

            if (!Value)
                return E_POINTER;
            *Value = FALSE;
            if (auto Host = m_Host.lock())
            {
                rt::ComPtr<wuc::ICoreWindow> CoreWindow;
                {
                    std::scoped_lock Guard(Host->Lock);
                    CoreWindow = Host->Window;
                }
                if (CoreWindow && SUCCEEDED(CoreWindow.As(Interop)) && SUCCEEDED(Interop->get_WindowHandle(&Window)))
                    *Value = IsWindowVisible(Window) != FALSE;
            }
            return S_OK;
        }

        STDMETHODIMP
        add_IsVisibleChanged(
            TitleBarHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_IsVisibleChanged.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_IsVisibleChanged(
            EventRegistrationToken Token) override
        {
            return m_IsVisibleChanged.Remove(Token);
        }

    private:
        std::weak_ptr<ViewHost> m_Host;
        std::atomic<bool> m_Extend{ false };
        rt::EventSource<TitleBarHandler> m_LayoutMetricsChanged;
        rt::EventSource<TitleBarHandler> m_IsVisibleChanged;
    };
}

using ActivatedHandler = wf::ITypedEventHandler<wac::CoreApplicationView *, waa::IActivatedEventArgs *>;
using HostedViewClosingHandler = wf::ITypedEventHandler<wac::CoreApplicationView *, wac::HostedViewClosingEventArgs *>;

class CoreApplicationView final
    : public rt::Object<CoreApplicationView, wac::ICoreApplicationView, wac::ICoreApplicationView2, wac::ICoreApplicationView3, IViewUnsupported,
                        wac::ICoreApplicationView5, wac::ICoreApplicationView6, rt::Cloaked<IViewWindowHostClose>>
{
public:
    static constexpr ULONG WeakReferenceSlot = 5;
    static const wchar_t *ClassName() { return L"Windows.ApplicationModel.Core.CoreApplicationView"; }

    CoreApplicationView(
        _In_ const std::shared_ptr<ViewHost> &Host,
        _In_ wfc::IPropertySet *Properties) noexcept
        : m_Host(Host), m_Main(Host->Main), m_NonImmersive(Host->NonImmersive), m_Properties(Properties)
    {
    }

    void
    RaiseActivated(
        _In_ waa::IActivatedEventArgs *Args)
    {
        m_Activated.Invoke(static_cast<wac::ICoreApplicationView *>(this), Args);
    }

    /* ICoreApplicationView */
    STDMETHODIMP
    get_CoreWindow(
        wuc::ICoreWindow **Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = nullptr;
        auto Host = m_Host.lock();
        if (!Host)
            return S_OK;
        std::scoped_lock Guard(Host->Lock);
        return Host->Window.CopyTo(Value);
    }

    STDMETHODIMP
    add_Activated(
        ActivatedHandler *Handler,
        EventRegistrationToken *Token) override
    {
        return m_Activated.Add(Handler, Token);
    }

    STDMETHODIMP
    remove_Activated(
        EventRegistrationToken Token) override
    {
        return m_Activated.Remove(Token);
    }

    STDMETHODIMP
    get_IsMain(
        boolean *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = m_Main;
        return S_OK;
    }

    STDMETHODIMP
    get_IsHosted(
        boolean *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = FALSE;
        return S_OK;
    }

    /* ICoreApplicationView2 */
    STDMETHODIMP
    get_Dispatcher(
        wuc::ICoreDispatcher **Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = nullptr;
        auto Host = m_Host.lock();
        rt::ComPtr<wuc::ICoreDispatcher> Dispatcher = Host ? Host->GetDispatcher() : nullptr;
        if (!Dispatcher)
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        *Value = Dispatcher.Detach();
        return S_OK;
    }

    /* ICoreApplicationView3 */
    STDMETHODIMP
    get_IsComponent(
        boolean *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = FALSE;
        return S_OK;
    }

    STDMETHODIMP
    get_TitleBar(
        wac::ICoreApplicationViewTitleBar **Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = nullptr;
        std::scoped_lock Guard(m_TitleBarLock);
        if (!m_TitleBar)
        {
            m_TitleBar = rt::Make<CoreApplicationViewTitleBar>(m_Host);
            if (!m_TitleBar)
                return E_OUTOFMEMORY;
        }
        return rt::ComPtr<wac::ICoreApplicationViewTitleBar>(m_TitleBar.Get()).CopyTo(Value);
    }

    STDMETHODIMP
    add_HostedViewClosing(
        HostedViewClosingHandler *Handler,
        EventRegistrationToken *Token) override
    {
        return m_HostedViewClosing.Add(Handler, Token);
    }

    STDMETHODIMP
    remove_HostedViewClosing(
        EventRegistrationToken Token) override
    {
        return m_HostedViewClosing.Remove(Token);
    }

    /* IViewUnsupported */
    STDMETHODIMP Reserved6() override { return E_NOTIMPL; }
    STDMETHODIMP Reserved7() override { return E_NOTIMPL; }
    STDMETHODIMP Reserved8() override { return E_NOTIMPL; }
    STDMETHODIMP Reserved9() override { return E_NOTIMPL; }
    STDMETHODIMP Reserved10() override { return E_NOTIMPL; }
    STDMETHODIMP Reserved11() override { return E_NOTIMPL; }
    STDMETHODIMP Reserved12() override { return E_NOTIMPL; }
    STDMETHODIMP Reserved13() override { return E_NOTIMPL; }

    /* ICoreApplicationView5 */
    STDMETHODIMP
    get_Properties(
        wfc::IPropertySet **Value) override
    {
        if (!Value)
            return E_POINTER;
        return m_Properties.CopyTo(Value);
    }

    /*
     * ICoreApplicationView6: the queue of the calling thread, which is the view thread for its own callers.
     * A thread without one gets S_OK and null, as on Windows; so does a system without DispatcherQueue,
     * where Windows would fail fast.
     */
    STDMETHODIMP
    get_DispatcherQueue(
        ws::IDispatcherQueue **Value) override
    {
        rt::ComPtr<ws::IDispatcherQueueStatics> Statics;
        const rt::StringReference Name(L"Windows.System.DispatcherQueue");

        if (!Value)
            return E_POINTER;
        *Value = nullptr;
        if (FAILED(RoGetActivationFactory(Name.Get(), __uuidof(ws::IDispatcherQueueStatics), Statics.PutVoid())))
            return S_OK;
        return Statics->GetForCurrentThread(Value);
    }

    /* IViewWindowHostClose: the view leaves the application; the window stays with its owner */
    STDMETHODIMP
    CloseNonImmersiveView() override
    {
        APTTYPE Type;
        APTTYPEQUALIFIER Qualifier;

        if (!m_NonImmersive)
            return E_UNEXPECTED;
        if (FAILED(CoGetApartmentType(&Type, &Qualifier)) || (Type != APTTYPE_STA && Type != APTTYPE_MAINSTA))
            return E_ILLEGAL_METHOD_CALL;

        auto Host = m_Host.lock();
        if (!Host)
            return S_OK;
        Host->Closing.store(true);
        Host->State.store(ViewState::Closed);
        {
            std::scoped_lock Guard(Host->Lock);
            Host->Window.Reset();
            Host->Dispatcher.Reset();
        }
        AcRemoveView(Host.get());
        return S_OK;
    }

private:
    std::weak_ptr<ViewHost> m_Host;
    bool m_Main;
    bool m_NonImmersive;
    rt::ComPtr<wfc::IPropertySet> m_Properties;
    rt::EventSource<ActivatedHandler> m_Activated;
    rt::EventSource<HostedViewClosingHandler> m_HostedViewClosing;
    std::mutex m_TitleBarLock;
    rt::ComPtr<CoreApplicationViewTitleBar> m_TitleBar;
};

namespace
{
    /* The dispatcher of the thread, made before the thread has a window as Windows does */
    void
    CreateThreadDispatcher(
        _In_ ViewHost *Host)
    {
        rt::ComPtr<IThreadDispatcherStatics> Statics;
        rt::ComPtr<wuc::ICoreDispatcher> Dispatcher;
        const rt::StringReference Name(L"Windows.UI.Core.CoreDispatcher");

        if (FAILED(RoGetActivationFactory(Name.Get(), __uuidof(IThreadDispatcherStatics), Statics.PutVoid())))
            return;
        if (SUCCEEDED(Statics->CreateForCurrentThread(Dispatcher.Put())))
        {
            std::scoped_lock Guard(Host->Lock);
            Host->Dispatcher = Dispatcher;
        }
    }

    HRESULT
    InitializeOnThread(
        _In_ const std::shared_ptr<ViewHost> &Host)
    {
        rt::ComPtr<wfc::IPropertySet> Properties;
        HRESULT Status;

        Host->ThreadId = GetCurrentThreadId();
        Status = AcCreatePropertySet(Properties.Put());
        if (FAILED(Status))
            return Status;
        rt::ComPtr<CoreApplicationView> View = rt::Make<CoreApplicationView>(Host, Properties.Get());
        if (!View)
            return E_OUTOFMEMORY;
        {
            std::scoped_lock Guard(Host->Lock);
            Host->View = View;
        }
        CreateThreadDispatcher(Host.get());
        AcAddView(Host);

        if (!Host->Source && Host->RuntimeType.Empty())
        {
            Host->SetState(ViewState::Ready);
            return S_OK;
        }

        /* A runtime type names a class that is its own framework view; otherwise the source makes one */
        if (!Host->RuntimeType.Empty())
        {
            rt::ComPtr<IInspectable> Instance;
            Status = RoActivateInstance(Host->RuntimeType.Get(), Instance.Put());
            if (SUCCEEDED(Status))
                Status = Instance.As(Host->Provider);
        }
        else
        {
            Status = Host->Source->CreateView(Host->Provider.Put());
        }
        if (FAILED(Status))
            return Status;
        if (!Host->Provider)
            return E_POINTER;

        Host->SetState(ViewState::Initialized);
        Status = Host->Provider->Initialize(View.Get());
        if (FAILED(Status))
            return Status;
        Host->SetState(ViewState::Ready);
        return S_OK;
    }

    void
    RunPostedWork(
        _In_ ViewHost *Host)
    {
        std::vector<std::function<void()>> Work;
        {
            std::scoped_lock Guard(Host->WorkLock);
            Work.swap(Host->Work);
        }
        for (auto &Item : Work)
            Item();
    }

    /* Waits for the first activation, running what activating threads post meanwhile */
    void
    WaitUntilReady(
        _In_ ViewHost *Host)
    {
        HANDLE Handles[] = { Host->Ready, Host->WorkPosted };
        DWORD Flags = AcWaitDispatchCalls | AcWaitDispatchMessages;

        for (;;)
        {
            DWORD Index = 0;
            HRESULT Status = CoWaitForMultipleHandles(Flags, INFINITE, ARRAYSIZE(Handles), Handles, &Index);
            if (Status == E_INVALIDARG && Flags)
            {
                Flags = 0;
                continue;
            }
            RunPostedWork(Host);
            if (FAILED(Status) || Index == 0)
                return;
        }
    }

    void
    UninitializeOnThread(
        _In_ const std::shared_ptr<ViewHost> &Host)
    {
        /* Only a framework view that got as far as Initialize is uninitialized */
        const bool Initialized = Host->State.exchange(ViewState::Closed) != ViewState::Created;
        if (Initialized && Host->Provider)
            Host->Provider->Uninitialize();
        Host->Provider.Reset();
        Host->Deferred.clear();
        {
            std::scoped_lock Guard(Host->Lock);
            Host->Window.Reset();
            Host->Dispatcher.Reset();
        }
        AcRemoveView(Host.get());

        /* The application ends with its main view */
        if (Host->Main)
            AcRequestExit();
    }

    DWORD
    WINAPI
    ViewThread(
        _In_ LPVOID Parameter)
    {
        std::shared_ptr<ViewHost> Host = std::move(*static_cast<std::shared_ptr<ViewHost> *>(Parameter));
        delete static_cast<std::shared_ptr<ViewHost> *>(Parameter);

        SetThreadDescription(GetCurrentThread(), L"ApplicationView ASTA");
        HRESULT Status = RoInitialize(RO_INIT_SINGLETHREADED);
        const bool Initialized = SUCCEEDED(Status);
        if (Initialized)
            Status = InitializeOnThread(Host);
        Host->InitStatus = Status;
        SetEvent(Host->InitDone);

        if (SUCCEEDED(Status))
        {
            WaitUntilReady(Host.get());
            if (Host->State.load() == ViewState::Loaded && !Host->Closing.load())
            {
                Host->SetState(ViewState::Running);
                if (rt::ComPtr<wuc::ICoreDispatcher> Dispatcher = Host->GetDispatcher())
                {
                    for (auto &Handler : Host->Deferred)
                    {
                        rt::ComPtr<wf::IAsyncAction> Action;
                        if (FAILED(Dispatcher->RunAsync(wuc::CoreDispatcherPriority_Normal, Handler.Get(), Action.Put())))
                            Handler->Invoke();
                    }
                }
                Host->Deferred.clear();
                Host->Provider->Run();
                AcServerRelease();
            }
        }
        UninitializeOnThread(Host);
        if (Initialized)
            RoUninitialize();
        return 0;
    }

    /*
     * Raises the background event of a visibility change on the view thread, from the framework view's own
     * event loop; changes before it runs wait for it. Finished runs once the event completed.
     */
    void
    PostVisibility(
        _In_ const std::weak_ptr<ViewHost> &Weak,
        _In_ bool Visible,
        _In_ std::function<void()> Finished)
    {
        auto Owner = Weak.lock();
        rt::ComPtr<wuc::ICoreDispatcher> Dispatcher = Owner ? Owner->GetDispatcher() : nullptr;
        rt::ComPtr<wf::IAsyncAction> Action;

        auto Change = [Weak, Visible, Finished]() {
            auto Target = Weak.lock();
            if (Target && Target->Visible != Visible)
            {
                Target->Visible = Visible;
                AcViewVisibilityChanged(Visible, Finished);
            }
            else if (Finished)
            {
                Finished();
            }
            return S_OK;
        };
        auto Handler = Dispatcher ? rt::MakeDelegate<wuc::IDispatchedHandler>(Change) : nullptr;
        if (Handler && Owner->State.load() < ViewState::Running && AcHostOnCurrentThread(Owner))
        {
            try
            {
                Owner->Deferred.push_back(Handler);
                return;
            }
            catch (...)
            {
            }
        }
        if (!Handler || FAILED(Dispatcher->RunAsync(wuc::CoreDispatcherPriority_Normal, Handler.Get(), Action.Put())))
            Change();
    }

    /*
     * The shell tells a window when its presentation loads and unloads, with a deferral it waits on before
     * showing it; windows without that report their visibility instead. Either one drives the background events.
     */
    void
    WatchPresentation(
        _In_ const std::shared_ptr<ViewHost> &Host,
        _In_ wuc::ICoreWindow *Window)
    {
        rt::ComPtr<ICoreWindowAdapterInterop> Adapters;
        rt::ComPtr<IUnknown> Adapter;
        rt::ComPtr<IViewPresentationSource> Presentation;
        std::weak_ptr<ViewHost> Weak = Host;
        EventRegistrationToken Token;

        if (SUCCEEDED(Window->QueryInterface(__uuidof(ICoreWindowAdapterInterop), Adapters.PutVoid())) &&
            SUCCEEDED(Adapters->get_CoreApplicationViewClientAdapter(Adapter.Put())) && Adapter)
        {
            Adapter->QueryInterface(__uuidof(IViewPresentationSource), Presentation.PutVoid());
        }

        if (Presentation)
        {
            auto Presented = [Weak](bool Visible) {
                return AcMakeHandler<IObjectEventHandler>([Weak, Visible](IInspectable *, IInspectable *Args) -> HRESULT {
                    rt::ComPtr<IPresentationEventArgs> Event;
                    rt::ComPtr<wf::IDeferral> Deferral;
                    if (Args && SUCCEEDED(Args->QueryInterface(__uuidof(IPresentationEventArgs), Event.PutVoid())))
                        Event->GetDeferral(Deferral.Put());
                    PostVisibility(Weak, Visible, [Deferral]() {
                        if (Deferral)
                            Deferral->Complete();
                    });
                    return S_OK;
                });
            };
            auto Loading = Presented(true);
            auto Unloaded = Presented(false);
            if (Loading && Unloaded)
            {
                Presentation->add_PresentationLoading(Loading.Get(), &Token);
                Presentation->add_PresentationUnloaded(Unloaded.Get(), &Token);
                return;
            }
        }

        /* Registered before the framework view sees the window, so background events precede its own handlers */
        auto Handler = AcMakeHandler<wf::ITypedEventHandler<wuc::CoreWindow *, wuc::VisibilityChangedEventArgs *>>(
            [Weak](wuc::ICoreWindow *, wuc::IVisibilityChangedEventArgs *Args) -> HRESULT {
                boolean Visible = FALSE;
                auto Owner = Weak.lock();
                if (!Owner || !Args || FAILED(Args->get_Visible(&Visible)) || (Visible != FALSE) == Owner->Visible)
                    return S_OK;
                Owner->Visible = Visible != FALSE;
                AcViewVisibilityChanged(Owner->Visible);
                return S_OK;
            });
        if (Handler)
            Window->add_VisibilityChanged(Handler.Get(), &Token);
    }

    /* The shell's activation handshake with a window, through whichever client the window offers */
    rt::ComPtr<IUnknown>
    ActivationClient(
        _In_ wuc::ICoreWindow *Window,
        _Out_ bool &Navigation)
    {
        rt::ComPtr<IWindowNavigationHost> Host;
        rt::ComPtr<ICoreWindowAdapterInterop> Adapters;
        rt::ComPtr<IUnknown> Client;

        Navigation = false;
        if (SUCCEEDED(Window->QueryInterface(__uuidof(IWindowNavigationHost), Host.PutVoid())))
        {
            rt::ComPtr<IInspectable> Found;
            if (SUCCEEDED(Host->get_NavigationClient(Found.Put())) && Found)
            {
                Navigation = true;
                return rt::ComPtr<IUnknown>(Found.Get());
            }
        }
        if (SUCCEEDED(Window->QueryInterface(__uuidof(ICoreWindowAdapterInterop), Adapters.PutVoid())))
        {
            rt::ComPtr<IUnknown> Adapter;
            if (SUCCEEDED(Adapters->get_AppActivationClientAdapter(Adapter.Put())) && Adapter)
                Adapter->QueryInterface(__uuidof(IAppActivationAdapter), Client.PutVoid());
        }
        return Client;
    }

    /* Starts the shell's preparation for an activation; Done is set when it finished, or right away */
    HRESULT
    PrepareActivation(
        _In_ wuc::ICoreWindow *Window,
        _In_ UINT64 ActivationId,
        _In_ HANDLE Done)
    {
        bool Navigation;
        rt::ComPtr<IUnknown> Client = ActivationClient(Window, Navigation);
        rt::ComPtr<wf::IAsyncAction> Action;
        HRESULT Status = S_OK;

        if (Client && Navigation)
        {
            rt::ComPtr<IActivationPreparer> Preparer;
            if (SUCCEEDED(Client->QueryInterface(__uuidof(IActivationPreparer), Preparer.PutVoid())))
                Status = Preparer->PrepareToActivateAsync(ActivationId, Action.Put());
        }
        else if (Client)
        {
            Status = static_cast<IAppActivationAdapter *>(Client.Get())->PrepareToActivate(ActivationId, Action.Put());
        }
        if (FAILED(Status) || !Action)
        {
            SetEvent(Done);
            return Status;
        }

        auto Completed = rt::MakeDelegate<wf::IAsyncActionCompletedHandler>([Done](wf::IAsyncAction *, wf::AsyncStatus) {
            SetEvent(Done);
            return S_OK;
        });
        Status = Completed ? Action->put_Completed(Completed.Get()) : E_OUTOFMEMORY;
        if (FAILED(Status))
            SetEvent(Done);
        return Status;
    }

    /* Tells the shell the view is activating, which takes down the splash screen and shows the window */
    HRESULT
    ShowActivation(
        _In_ wuc::ICoreWindow *Window,
        _In_ waa::IActivatedEventArgs *Args)
    {
        bool Navigation;
        rt::ComPtr<IUnknown> Client = ActivationClient(Window, Navigation);
        rt::ComPtr<waa::ISplashScreen> Splash;

        if (!Client)
            return S_OK;
        HRESULT Status = Args->get_SplashScreen(Splash.Put());
        if (FAILED(Status))
            return Status;
        if (Navigation)
            return reinterpret_cast<IWindowNavigationClient *>(Client.Get())->Activate(Splash.Get());
        return static_cast<IAppActivationAdapter *>(Client.Get())->Activate(Splash.Get());
    }

    /* The window shows the application's background color wherever its content does not cover it */
    void
    SetViewBackground(
        _In_ wuc::ICoreWindow *CoreWindow)
    {
        rt::ComPtr<wuc::ICoreWindow> Keep(CoreWindow);
        rt::ComPtr<ICoreWindowInterop> Interop;
        HWND Window = nullptr;

        if (FAILED(Keep.As(Interop)) || FAILED(Interop->get_WindowHandle(&Window)) || !Window)
            return;

        HBRUSH Brush = CreateSolidBrush(AcBackgroundColor());
        HBRUSH Previous = reinterpret_cast<HBRUSH>(SetClassLongPtrW(Window, GCLP_HBRBACKGROUND, reinterpret_cast<LONG_PTR>(Brush)));
        if (Previous)
            DeleteObject(Previous);
        InvalidateRect(Window, nullptr, TRUE);
    }

    /* The window of a view that has none yet, on the view thread */
    HRESULT
    CreateViewWindow(
        _In_ const std::shared_ptr<ViewHost> &Host,
        _In_ wuc::ICoreWindowFactory *Factory)
    {
        rt::ComPtr<wuc::ICoreWindow> Window;
        rt::ComPtr<wuc::ICoreDispatcher> Dispatcher;

        HRESULT Status = Factory->CreateCoreWindow(AcDisplayName(), Window.Put());
        if (Status == AcNoWindow)
            return S_OK;
        if (FAILED(Status))
            return Status;

        Status = Window->get_Dispatcher(Dispatcher.Put());
        if (FAILED(Status))
            return Status;

        WatchPresentation(Host, Window.Get());
        SetViewBackground(Window.Get());

        std::scoped_lock Guard(Host->Lock);
        Host->Window = Window;
        Host->Dispatcher = Dispatcher;
        return S_OK;
    }

    /* First half of an activation on the view thread: the window of a new view, then the shell's preparation */
    HRESULT
    BeginActivation(
        _In_ const std::shared_ptr<ViewHost> &Host,
        _In_ wuc::ICoreWindowFactory *Factory,
        _In_ UINT64 ActivationId,
        _In_ HANDLE Prepared,
        _Out_ bool &First)
    {
        HRESULT Status;

        First = false;
        if (Host->State.load() == ViewState::Closed || Host->Closing.load())
            return E_APPLICATION_VIEW_EXITING;

        if (Host->State.load() == ViewState::Ready)
        {
            Status = CreateViewWindow(Host, Factory);
            if (FAILED(Status))
                return Status;
            First = true;
        }

        rt::ComPtr<wuc::ICoreWindow> Window;
        {
            std::scoped_lock Guard(Host->Lock);
            Window = Host->Window;
        }
        if (!Window)
        {
            SetEvent(Prepared);
            return S_OK;
        }
        return PrepareActivation(Window.Get(), ActivationId, Prepared);
    }

    /* Second half: the framework view gets its window and entry point, then the Activated event */
    HRESULT
    FinishActivation(
        _In_ const std::shared_ptr<ViewHost> &Host,
        _In_ waa::IActivatedEventArgs *Args,
        _In_opt_ HSTRING EntryPoint,
        _In_ bool First)
    {
        rt::ComPtr<wuc::ICoreWindow> Window;
        rt::ComPtr<CoreApplicationView> View;
        HRESULT Status;

        if (Host->State.load() == ViewState::Closed || Host->Closing.load())
            return E_APPLICATION_VIEW_EXITING;
        {
            std::scoped_lock Guard(Host->Lock);
            Window = Host->Window;
            View = Host->View;
        }

        if (First)
        {
            if (Host->Provider)
            {
                Status = Host->Provider->SetWindow(Window.Get());
                if (FAILED(Status))
                    return Status;
            }
            Host->SetState(ViewState::WindowSet);
            AcMarkMainViewActivated(Host);
        }

        /* The framework view loads its entry point on every activation */
        if (Host->Provider)
        {
            Status = Host->Provider->Load(EntryPoint);
            if (FAILED(Status))
                return Status;
        }
        if (Host->State.load() == ViewState::WindowSet)
            Host->SetState(ViewState::Loaded);

        if (Window)
        {
            Status = ShowActivation(Window.Get(), Args);
            if (FAILED(Status))
                return Status;
        }
        if (View)
            View->RaiseActivated(Args);
        return S_OK;
    }

    /* Runs Body on the view thread and waits for it; the dispatcher carries it once the view runs */
    HRESULT
    RunOnViewThread(
        _In_ const std::shared_ptr<ViewHost> &Host,
        _In_ std::function<void()> Body)
    {
        HANDLE Done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HRESULT Status = S_OK;

        if (!Done)
            return HRESULT_FROM_WIN32(GetLastError());
        auto Signaled = [Body = std::move(Body), Done]() {
            Body();
            SetEvent(Done);
        };

        rt::ComPtr<wuc::ICoreDispatcher> Dispatcher = Host->GetDispatcher();
        if (Host->State.load() >= ViewState::Running && Dispatcher)
        {
            rt::ComPtr<wf::IAsyncAction> Action;
            auto Handler = rt::MakeDelegate<wuc::IDispatchedHandler>([Signaled]() mutable {
                Signaled();
                return S_OK;
            });
            Status = Handler ? Dispatcher->RunAsync(wuc::CoreDispatcherPriority_Normal, Handler.Get(), Action.Put()) : E_OUTOFMEMORY;
        }
        else
        {
            try
            {
                std::scoped_lock Guard(Host->WorkLock);
                Host->Work.push_back(Signaled);
            }
            catch (...)
            {
                Status = E_OUTOFMEMORY;
            }
            if (SUCCEEDED(Status))
                SetEvent(Host->WorkPosted);
        }

        if (SUCCEEDED(Status))
        {
            DWORD Index;
            HANDLE Waits[] = { Done, Host->Thread };
            CoWaitForMultipleHandles(0, INFINITE, ARRAYSIZE(Waits), Waits, &Index);
            if (Index != 0)
                Status = E_APPLICATION_VIEW_EXITING;
        }
        CloseHandle(Done);
        return Status;
    }
}

HRESULT
AcCreateView(
    _In_ bool Main,
    _In_opt_ wac::IFrameworkViewSource *Source,
    _In_opt_ HSTRING RuntimeType,
    _Out_ std::shared_ptr<ViewHost> &Host) noexcept
{
    std::shared_ptr<ViewHost> Created;
    DWORD Index;

    Host.reset();
    try
    {
        Created = std::make_shared<ViewHost>();
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    Created->Main = Main;
    Created->Source = Source;
    if (RuntimeType)
        Created->RuntimeType.Duplicate(RuntimeType);
    Created->InitDone = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    Created->Ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    Created->WorkPosted = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!Created->InitDone || !Created->Ready || !Created->WorkPosted)
        return HRESULT_FROM_WIN32(GetLastError());

    auto *Parameter = new (std::nothrow) std::shared_ptr<ViewHost>(Created);
    if (!Parameter)
        return E_OUTOFMEMORY;
    Created->Thread = CreateThread(nullptr, 0, ViewThread, Parameter, 0, nullptr);
    if (!Created->Thread)
    {
        delete Parameter;
        return HRESULT_FROM_WIN32(GetLastError());
    }

    /* The creating thread keeps serving COM while the view makes and initializes its framework view */
    CoWaitForMultipleHandles(0, INFINITE, 1, &Created->InitDone, &Index);
    if (FAILED(Created->InitStatus))
    {
        WaitForSingleObject(Created->Thread, INFINITE);
        return Created->InitStatus;
    }
    Host = std::move(Created);
    return S_OK;
}

HRESULT
AcCreateNonImmersiveView(
    _Outptr_ wac::ICoreApplicationView **View) noexcept
{
    std::shared_ptr<ViewHost> Host;
    rt::ComPtr<wfc::IPropertySet> Properties;
    rt::ComPtr<wuc::ICoreWindowStatic> Statics;
    rt::ComPtr<wuc::ICoreWindow> Window;
    rt::ComPtr<wuc::ICoreDispatcher> Dispatcher;
    const rt::StringReference Name(L"Windows.UI.Core.CoreWindow");

    *View = nullptr;
    try
    {
        Host = std::make_shared<ViewHost>();
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    Host->NonImmersive = true;
    Host->ThreadId = GetCurrentThreadId();

    HRESULT Status = AcCreatePropertySet(Properties.Put());
    if (FAILED(Status))
        return Status;
    rt::ComPtr<CoreApplicationView> Created = rt::Make<CoreApplicationView>(Host, Properties.Get());
    if (!Created)
        return E_OUTOFMEMORY;

    /* The window the host made on this thread becomes the view's; a thread without one is allowed */
    Status = RoGetActivationFactory(Name.Get(), __uuidof(wuc::ICoreWindowStatic), Statics.PutVoid());
    if (FAILED(Status))
        return Status;
    Status = Statics->GetForCurrentThread(Window.Put());
    if (FAILED(Status))
        return Status;
    if (Window && FAILED(Window->get_Dispatcher(Dispatcher.Put())))
        Dispatcher.Reset();

    {
        std::scoped_lock Guard(Host->Lock);
        Host->View = Created;
        Host->Window = Window;
        Host->Dispatcher = Dispatcher;
    }

    /* The host drives the window itself, so the view counts as running from the start */
    Host->SetState(ViewState::Running);
    AcAddView(Host);
    *View = static_cast<wac::ICoreApplicationView *>(Created.Detach());
    return S_OK;
}

HRESULT
AcActivateView(
    _In_ const std::shared_ptr<ViewHost> &Host,
    _In_ waa::IActivatedEventArgs *Args,
    _In_ wuc::ICoreWindowFactory *Factory,
    _In_opt_ HSTRING EntryPoint,
    _In_opt_ HSTRING ContractId,
    _In_ UINT64 ActivationId) noexcept
{
    HRESULT Result = E_UNEXPECTED;
    bool First = false;
    DWORD Index;

    UNREFERENCED_PARAMETER(ContractId);
    HANDLE Prepared = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!Prepared)
        return HRESULT_FROM_WIN32(GetLastError());

    /* The shell prepares the window while the view thread stays free; this thread waits for it */
    HRESULT Status = RunOnViewThread(Host, [&]() { Result = BeginActivation(Host, Factory, ActivationId, Prepared, First); });
    if (SUCCEEDED(Status) && SUCCEEDED(Result))
    {
        HANDLE Waits[] = { Prepared, Host->Thread };
        CoWaitForMultipleHandles(0, INFINITE, ARRAYSIZE(Waits), Waits, &Index);
        Status = RunOnViewThread(Host, [&]() { Result = FinishActivation(Host, Args, EntryPoint, First); });
    }
    CloseHandle(Prepared);
    if (FAILED(Status))
        return Status;

    /* The process stays while the view runs; then the view thread may start the framework view */
    if (SUCCEEDED(Result) && First)
    {
        AcServerAddRef();
        SetEvent(Host->Ready);
    }
    return Result;
}

/*
 * A view made by CreateNewView runs before anything activates it, as on Windows: its window is made
 * and handed to the framework view now, so work queued on its dispatcher sees Window.Current.
 */
HRESULT
AcStartNewView(
    _In_ const std::shared_ptr<ViewHost> &Host) noexcept
{
    rt::ComPtr<wuc::ICoreWindowFactory> Factory;
    HRESULT Result = E_UNEXPECTED;

    HRESULT Status = AcCreateLocalWindowFactory(Factory.Put());
    if (FAILED(Status))
        return Status;

    Status = RunOnViewThread(Host, [&]() {
        if (Host->State.load() != ViewState::Ready || Host->Closing.load())
        {
            Result = E_APPLICATION_VIEW_EXITING;
            return;
        }
        Result = CreateViewWindow(Host, Factory.Get());
        if (FAILED(Result))
            return;

        rt::ComPtr<wuc::ICoreWindow> Window;
        {
            std::scoped_lock Guard(Host->Lock);
            Window = Host->Window;
        }
        if (Host->Provider)
        {
            Result = Host->Provider->SetWindow(Window.Get());
            if (SUCCEEDED(Result))
                Result = Host->Provider->Load(nullptr);
            if (FAILED(Result))
                return;
        }
        Host->SetState(ViewState::Loaded);
        Result = S_OK;
    });
    if (FAILED(Status))
        return Status;
    if (FAILED(Result))
        return Result;

    AcServerAddRef();
    SetEvent(Host->Ready);
    return S_OK;
}

HRESULT
AcGetHostView(
    _In_ const std::shared_ptr<ViewHost> &Host,
    _Outptr_ wac::ICoreApplicationView **View) noexcept
{
    *View = nullptr;
    std::scoped_lock Guard(Host->Lock);
    if (!Host->View)
        return E_ILLEGAL_METHOD_CALL;
    *View = static_cast<wac::ICoreApplicationView *>(Host->View.Get());
    (*View)->AddRef();
    return S_OK;
}

ViewState
AcHostState(
    _In_ const std::shared_ptr<ViewHost> &Host) noexcept
{
    return Host->State.load();
}

DWORD
AcHostThreadId(
    _In_ const std::shared_ptr<ViewHost> &Host) noexcept
{
    return Host->ThreadId;
}

HRESULT
AcGetHostWindow(
    _In_ const std::shared_ptr<ViewHost> &Host,
    _Outptr_result_maybenull_ wuc::ICoreWindow **Window) noexcept
{
    std::scoped_lock Guard(Host->Lock);
    return Host->Window.CopyTo(Window);
}

HRESULT
AcGetHostDispatcher(
    _In_ const std::shared_ptr<ViewHost> &Host,
    _Outptr_result_maybenull_ wuc::ICoreDispatcher **Dispatcher) noexcept
{
    std::scoped_lock Guard(Host->Lock);
    return Host->Dispatcher.CopyTo(Dispatcher);
}

/* The window handle of a view's CoreWindow, or null before it has one */
HWND
AcHostWindowHandle(
    _In_ const std::shared_ptr<ViewHost> &Host) noexcept
{
    rt::ComPtr<wuc::ICoreWindow> Window;
    rt::ComPtr<ICoreWindowInterop> Interop;
    HWND Handle = nullptr;

    if (FAILED(AcGetHostWindow(Host, Window.Put())) || !Window)
        return nullptr;
    if (FAILED(Window.As(Interop)) || FAILED(Interop->get_WindowHandle(&Handle)))
        return nullptr;
    return Handle;
}

bool
AcHostOnCurrentThread(
    _In_ const std::shared_ptr<ViewHost> &Host) noexcept
{
    return Host->ThreadId == GetCurrentThreadId();
}

void
AcCloseView(
    _In_ const std::shared_ptr<ViewHost> &Host) noexcept
{
    Host->Closing.store(true);

    /* A non immersive view has no thread to wait for, and its window belongs to its host */
    if (AcHostOnCurrentThread(Host) || Host->NonImmersive)
        return;

    rt::ComPtr<wuc::ICoreDispatcher> Dispatcher = Host->GetDispatcher();
    if (Host->State.load() >= ViewState::Running && Dispatcher)
    {
        /* Closing the window ends the framework view's event loop */
        rt::ComPtr<wf::IAsyncAction> Action;
        std::weak_ptr<ViewHost> Weak = Host;
        auto Handler = rt::MakeDelegate<wuc::IDispatchedHandler>([Weak]() {
            if (auto Owner = Weak.lock())
            {
                rt::ComPtr<wuc::ICoreWindow> Window;
                {
                    std::scoped_lock Guard(Owner->Lock);
                    Window = Owner->Window;
                }
                if (Window)
                    Window->Close();
            }
            return S_OK;
        });
        if (Handler)
            Dispatcher->RunAsync(wuc::CoreDispatcherPriority_Normal, Handler.Get(), Action.Put());
    }
    else
    {
        SetEvent(Host->Ready);
    }
    WaitForSingleObject(Host->Thread, 5000);
}
