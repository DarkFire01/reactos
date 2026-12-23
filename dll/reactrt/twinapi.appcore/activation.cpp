/*
 * PROJECT:     ReactOS Application Model Core
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The object the activation manager activates, and the application side of an activation
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"

static const CLSID CLSID_AcSplashScreenEvents = { 0x4cbe39a3, 0xbd8a, 0x4d51, { 0x9b, 0xd3, 0xb7, 0x85, 0x37, 0x37, 0xfd, 0x93 } };
static const CLSID CLSID_AcUapSplashScreenEvents = { 0x3ec569dc, 0x6fb5, 0x45d1, { 0x8b, 0x46, 0xe1, 0x22, 0xd2, 0x79, 0x62, 0xe9 } };

/* Windows.UI.dll exports the CoreWindow constructor by this ordinal only */
static constexpr WORD AcCreateCoreWindowOrdinal = 1500;

/* Window types of the CoreWindow constructor: the body of an immersive application, and a desktop window */
static constexpr INT32 AcImmersiveCoreWindow = 0;
static constexpr INT32 AcDesktopCoreWindow = 6;

namespace
{
    using CreateCoreWindowFunction = HRESULT(WINAPI *)(INT32 Type, PCWSTR Title, INT32 X, INT32 Y, UINT32 Width, UINT32 Height, DWORD Attributes,
                                                       HWND Owner, REFIID Iid, void **Window);
    using TerminateReasonFunction = HRESULT(WINAPI *)(DWORD *Reason);

    /* The state the first activation of this process reports; later ones report Running */
    std::atomic<INT32> NextPreviousState{ waa::ApplicationExecutionState_NotRunning };
    std::mutex ActivationLock;

    bool
    IsBackgroundContract(
        _In_opt_ HSTRING ContractId)
    {
        static const wchar_t *const Contracts[] = {
            L"Windows.BackgroundTasks", L"Windows.PreInstalledConfigTask", L"Windows.UpdateTask", L"Windows.AppService",
            L"Windows.AppointmentDataProvider", L"Windows.ContactDataProvider", L"Windows.EmailDataProvider",
            L"Windows.UserDataTaskDataProvider", L"Windows.PrintWorkflowBackgroundTask", L"Windows.BarcodeScannerProvider",
            L"Windows.PosPaymentConnector", L"Windows.PrintSupportExtension", L"Windows.PrintSupportWorkflow",
            L"Windows.PrintSupportVirtualPrinterWorkflow"
        };
        const wchar_t *Name = WindowsGetStringRawBuffer(ContractId, nullptr);

        for (const wchar_t *Contract : Contracts)
        {
            if (!_wcsicmp(Name, Contract))
                return true;
        }
        return false;
    }

    /* Why the last instance ended, from the host activity manager where there is one */
    INT32
    StateAfterLastInstance()
    {
        HMODULE Module = LoadLibraryExW(L"rmclient.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        DWORD Reason = 0;
        INT32 State = waa::ApplicationExecutionState_NotRunning;

        if (!Module)
            return State;
        auto Query = reinterpret_cast<TerminateReasonFunction>(GetProcAddress(Module, "HamQueryCallerTerminateReason"));
        if (Query && SUCCEEDED(Query(&Reason)))
        {
            const DWORD Kind = Reason & 0xFFFFFF00;
            if (Kind == 0x100)
                State = waa::ApplicationExecutionState_ClosedByUser;
            else if (Kind != 0 && Kind != 0x1400 && Kind != 0x1B00)
                State = waa::ApplicationExecutionState_Terminated;
        }
        FreeLibrary(Module);
        return State;
    }

    class LocalSplashScreen final : public rt::Object<LocalSplashScreen, waa::ISplashScreen>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.Activation.SplashScreen"; }

        STDMETHODIMP
        get_ImageLocation(
            wf::Rect *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = wf::Rect{};
            return S_OK;
        }

        STDMETHODIMP
        add_Dismissed(
            wf::ITypedEventHandler<waa::SplashScreen *, IInspectable *> *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Dismissed.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_Dismissed(
            EventRegistrationToken Token) override
        {
            return m_Dismissed.Remove(Token);
        }

    private:
        rt::EventSource<wf::ITypedEventHandler<waa::SplashScreen *, IInspectable *>> m_Dismissed;
    };

    /* Makes the CoreWindow in this process through Windows.UI, or none in design mode */
    class LocalWindowFactory final : public rt::Object<LocalWindowFactory, wuc::ICoreWindowFactory>
    {
    public:
        static constexpr bool WeakReferences = false;
        static const wchar_t *ClassName() { return L"Windows.UI.Core.CoreWindowFactory"; }

        explicit LocalWindowFactory(
            bool Design) noexcept : m_Design(Design)
        {
        }

        STDMETHODIMP
        CreateCoreWindow(
            HSTRING Title,
            wuc::ICoreWindow **Window) override
        {
            if (!Window)
                return E_POINTER;
            *Window = nullptr;
            if (m_Design)
                return static_cast<HRESULT>(0xCDE00000);

            HMODULE Module = LoadLibraryExW(L"Windows.UI.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!Module)
                return HRESULT_FROM_WIN32(GetLastError());
            auto Create = reinterpret_cast<CreateCoreWindowFunction>(GetProcAddress(Module, MAKEINTRESOURCEA(AcCreateCoreWindowOrdinal)));
            if (!Create)
                return HRESULT_FROM_WIN32(GetLastError());
            /* An immersive window needs package identity; without one the window is a desktop window */
            const PCWSTR Text = WindowsGetStringRawBuffer(Title, nullptr);
            HRESULT Status = Create(AcImmersiveCoreWindow, Text, 0, 0, 1200, 900, 0, nullptr, __uuidof(wuc::ICoreWindow), reinterpret_cast<void **>(Window));
            if (Status == E_INVALIDARG)
                Status = Create(AcDesktopCoreWindow, Text, 0, 0, 1200, 900, 0, nullptr, __uuidof(wuc::ICoreWindow), reinterpret_cast<void **>(Window));
            return Status;
        }

        STDMETHODIMP
        get_WindowReuseAllowed(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = TRUE;
            return S_OK;
        }

    private:
        bool m_Design;
    };

    /* Applies what the broker decided about the view to the args, as their view dependent part */
    HRESULT
    ApplyViewActivationResult(
        _In_ const ViewActivationResult &Result,
        _In_ waa::IActivatedEventArgs *Args,
        _In_ UINT64 Options,
        _In_ wuc::ICoreWindowFactory *Factory,
        _In_ UINT64 ActivationId)
    {
        rt::ComPtr<waa::ISplashScreen> Splash;
        rt::ComPtr<IActivatedArgsInitializer> Initializer;
        const INT32 ShownViewId = Result.Value1 ? ~Result.Value1 : 0;
        HRESULT Status;

        if (!(Options & AcOptionNoSplash))
        {
            rt::ComPtr<IWindowFactorySplash> SplashFactory;
            rt::ComPtr<IInspectable> Source;
            if (SUCCEEDED(Factory->QueryInterface(__uuidof(IWindowFactorySplash), SplashFactory.PutVoid())))
                SplashFactory->CreateSplashScreen(static_cast<UINT32>((Options >> 19) & 0x20), Source.Put());
            if (Source)
                static_cast<ISplashScreenSource *>(Source.Get())->CreateSplashScreenEvents(__uuidof(waa::ISplashScreen), Splash.PutVoid());
        }
        if (!Splash)
        {
            const CLSID &Events = (Result.Value2 & VarFlagLegacySplash) ? CLSID_AcSplashScreenEvents : CLSID_AcUapSplashScreenEvents;
            CoCreateInstance(Events, nullptr, CLSCTX_INPROC_SERVER, __uuidof(waa::ISplashScreen), Splash.PutVoid());
        }
        if (!Splash)
            AcCreateLocalSplashScreen(Splash.Put());

        Status = Args->QueryInterface(__uuidof(IActivatedArgsInitializer), Initializer.PutVoid());
        if (FAILED(Status))
            return Status;

        INT32 Previous = NextPreviousState.exchange(waa::ApplicationExecutionState_Running);
        if (Previous == waa::ApplicationExecutionState_NotRunning)
            Previous = StateAfterLastInstance();
        Status = Initializer->InitializeViewDependent(Previous, ShownViewId, Splash.Get(), Result.Value4 != 0);
        if (FAILED(Status))
            return Status;

        if (Result.Value2 & VarFlagMultiview)
        {
            rt::ComPtr<IActivatedArgsMultiview> Multiview;
            if (SUCCEEDED(Args->QueryInterface(__uuidof(IActivatedArgsMultiview), Multiview.PutVoid())))
            {
                const MultiviewProperties Properties = { ActivationId, static_cast<boolean>(Result.Value5 != 0) };
                Status = Multiview->put_Properties(&Properties);
            }
        }
        return Status;
    }

    /* Reports a failed launch step to the debugger */
    HRESULT
    LogStep(
        _In_ PCWSTR Step,
        _In_ HRESULT Status)
    {
        WCHAR Text[128];

        if (FAILED(Status))
        {
            swprintf_s(Text, ARRAYSIZE(Text), L"twinapi.appcore: %s failed, 0x%08lx\n", Step, Status);
            OutputDebugStringW(Text);
        }
        return Status;
    }

    HRESULT
    GetLocalWindowFactory(
        _In_ waa::IActivatedEventArgs *Args,
        _In_ UINT64 ActivationId,
        _In_ UINT64 Options,
        _Outptr_ wuc::ICoreWindowFactory **Factory)
    {
        const ViewActivationResult Result = {};
        HRESULT Status;

        Status = LogStep(L"local window factory", AcCreateLocalWindowFactory(Factory));
        if (SUCCEEDED(Status))
            Status = LogStep(L"view activation result", ApplyViewActivationResult(Result, Args, Options, *Factory, ActivationId));
        return Status;
    }

    /*
     * The window factory of an activation comes from the activation manager host's broker. Until ReactOS
     * has a view activator behind that broker, the window is made here when the broker class is not
     * registered, no service host component serves the broker, or the broker has no request for the id.
     */
    HRESULT
    GetWindowFactory(
        _In_ waa::IActivatedEventArgs *Args,
        _In_ UINT64 ActivationId,
        _In_ UINT64 Options,
        _Outptr_ wuc::ICoreWindowFactory **Factory)
    {
        rt::ComPtr<IServiceBrokerLocator> Locator;
        rt::ComPtr<IViewResultBroker> Broker;
        rt::ComPtr<IInspectable> Found;
        ViewActivationResult Result = {};
        HRESULT Status;

        *Factory = nullptr;
        Status = CoCreateInstance(CLSID_AcServiceBrokerLocator, nullptr, CLSCTX_LOCAL_SERVER | CLSCTX_NO_CODE_DOWNLOAD, __uuidof(IServiceBrokerLocator),
                                  Locator.PutVoid());
        if (Status == REGDB_E_CLASSNOTREG)
            return GetLocalWindowFactory(Args, ActivationId, Options, Factory);
        if (FAILED(Status))
            return LogStep(L"broker locator", Status);

        Status = Locator->QueryService(__uuidof(IViewResultBroker), __uuidof(IViewResultBroker), Broker.PutVoid());
        if (Status == E_NOTIMPL)
            return GetLocalWindowFactory(Args, ActivationId, Options, Factory);
        if (FAILED(Status))
            return Status;
        Status = Broker->GetViewActivationResult(ActivationId, &Result, Found.Put());
        if (Status == HRESULT_FROM_WIN32(ERROR_NOT_FOUND))
            return GetLocalWindowFactory(Args, ActivationId, Options, Factory);
        if (FAILED(Status))
            return Status;
        Status = Found->QueryInterface(__uuidof(wuc::ICoreWindowFactory), reinterpret_cast<void **>(Factory));
        if (FAILED(Status))
            return Status;
        return ApplyViewActivationResult(Result, Args, Options, *Factory, ActivationId);
    }

    /* What RoRegisterActivationFactories hands out for the application's classes */
    class LaunchTarget final
        : public rt::Object<LaunchTarget, IActivationFactory, IAppLaunchTarget, rt::Cloaked<IServiceProvider>, rt::Cloaked<IObjectWithSite>>
    {
    public:
        static constexpr bool WeakReferences = false;
        static const wchar_t *ClassName() { return L""; }

        LaunchTarget() noexcept
        {
            AcServerAddRef();
        }

        ~LaunchTarget()
        {
            AcServerRelease();
        }

        STDMETHODIMP
        GetRuntimeClassName(
            HSTRING *Name) override
        {
            if (!Name)
                return E_POINTER;
            *Name = nullptr;
            return E_ILLEGAL_METHOD_CALL;
        }

        /* The activation manager gets this object back and talks to it directly */
        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            return QueryInterface(__uuidof(IInspectable), reinterpret_cast<void **>(Instance));
        }

        STDMETHODIMP
        Activate(
            HSTRING EntryPoint,
            HSTRING ActivatableClassId,
            HSTRING ContractId,
            HSTRING RuntimeType,
            waa::IActivatedEventArgs *Args,
            UINT64 ActivationId,
            UINT64 Options) override
        {
            WCHAR Text[96];
            HRESULT Status;

            UNREFERENCED_PARAMETER(ActivatableClassId);
            OutputDebugStringW(L"twinapi.appcore: launch Activate\n");
            if (!Args)
                return E_INVALIDARG;
            Status = AcActivateApplication(Args, EntryPoint, ContractId, RuntimeType, ActivationId, Options);
            if (FAILED(Status))
            {
                swprintf_s(Text, ARRAYSIZE(Text), L"twinapi.appcore: launch Activate failed, 0x%08lx\n", Status);
                OutputDebugStringW(Text);
            }
            return Status;
        }

        /* IServiceProvider forwards to the site the activation manager set */
        STDMETHODIMP
        QueryService(
            REFGUID Service,
            REFIID Iid,
            void **Object) override
        {
            rt::ComPtr<IServiceProvider> Provider;

            if (!Object)
                return E_POINTER;
            *Object = nullptr;
            HRESULT Status = AcGetSite(__uuidof(IServiceProvider), Provider.PutVoid());
            if (FAILED(Status))
                return Status;
            return Provider->QueryService(Service, Iid, Object);
        }

        STDMETHODIMP
        SetSite(
            IUnknown *Site) override
        {
            return AcSetSite(Site);
        }

        STDMETHODIMP
        GetSite(
            REFIID Iid,
            void **Site) override
        {
            if (!Site)
                return E_POINTER;
            return AcGetSite(Iid, Site);
        }
    };
}

HRESULT
AcCreateLocalWindowFactory(
    _Outptr_ wuc::ICoreWindowFactory **Factory) noexcept
{
    return rt::MakeAs<wuc::ICoreWindowFactory>(new (std::nothrow) LocalWindowFactory(false), Factory);
}

HRESULT
AcCreateLocalSplashScreen(
    _Outptr_ waa::ISplashScreen **Splash) noexcept
{
    return rt::MakeAs<waa::ISplashScreen>(new (std::nothrow) LocalSplashScreen(), Splash);
}

HRESULT
AcActivateApplication(
    _In_ waa::IActivatedEventArgs *Args,
    _In_opt_ HSTRING EntryPoint,
    _In_opt_ HSTRING ContractId,
    _In_opt_ HSTRING RuntimeType,
    _In_ UINT64 ActivationId,
    _In_ UINT64 Options) noexcept
{
    rt::ComPtr<wuc::ICoreWindowFactory> Factory;
    boolean Reuse = FALSE;
    HRESULT Status;

    /* Background contracts run as in-process background tasks, which this version does not host */
    if (IsBackgroundContract(ContractId))
        return E_NOTIMPL;

    /* There is no process state manager to wait for; the main view is made by Run */
    AcWaitForMainView();

    std::scoped_lock Lock(ActivationLock);
    if (Options & AcOptionDesignMode)
    {
        Status = rt::MakeAs<wuc::ICoreWindowFactory>(new (std::nothrow) LocalWindowFactory(true), Factory.Put());
    }
    else
    {
        Status = GetWindowFactory(Args, ActivationId, Options, Factory.Put());
    }
    if (FAILED(Status))
        return LogStep(L"window factory", Status);

    std::shared_ptr<ViewHost> Main = AcMainHost();
    if (!Main)
    {
        RoOriginateError(E_ILLEGAL_METHOD_CALL, nullptr);
        return E_ILLEGAL_METHOD_CALL;
    }

    Status = Factory->get_WindowReuseAllowed(&Reuse);
    if (FAILED(Status))
        return Status;

    /* The main view takes the activation unless it asks for another runtime type or a new window */
    if (Reuse && WindowsIsStringEmpty(RuntimeType))
        return LogStep(L"main view activation", AcActivateView(Main, Args, Factory.Get(), EntryPoint, ContractId, ActivationId));

    std::shared_ptr<ViewHost> Host;
    Status = AcCreateView(false, nullptr, RuntimeType, Host);
    if (FAILED(Status))
        return LogStep(L"new view", Status);
    return LogStep(L"view activation", AcActivateView(Host, Args, Factory.Get(), EntryPoint, ContractId, ActivationId));
}

HRESULT
WINAPI
AcGetServerFactory(
    _In_ HSTRING ClassId,
    _Outptr_ IActivationFactory **Factory)
{
    using GetRegistrationFunction = HRESULT(WINAPI *)(HSTRING, IClassRegistration **);
    rt::ComPtr<IClassRegistration> Registration;
    rt::ComPtr<wfc::IMapView<HSTRING, IInspectable *>> Attributes;
    rt::ComPtr<IInspectable> Value;
    UINT32 Aliased = 1;
    HRESULT Status;

    if (!Factory)
        return E_POINTER;
    *Factory = nullptr;

    /* AppObject.Aliased says the class stands for the application itself rather than a class of its own */
    auto GetRegistration = reinterpret_cast<GetRegistrationFunction>(GetProcAddress(GetModuleHandleW(L"combase.dll"), "RoGetActivatableClassRegistration"));
    if (GetRegistration)
    {
        const rt::StringReference Key(L"AppObject.Aliased");

        Status = GetRegistration(ClassId, Registration.Put());
        if (FAILED(Status))
            return Status;
        Status = Registration->get_Attributes(Attributes.Put());
        if (FAILED(Status))
            return Status;

        Aliased = 0;
        Status = Attributes->Lookup(Key.Get(), Value.Put());
        if (SUCCEEDED(Status))
        {
            rt::ComPtr<wf::IPropertyValue> Property;
            wf::PropertyType Type;
            if (FAILED(Value.As(Property)) || FAILED(Property->get_Type(&Type)) || Type != wf::PropertyType_UInt32)
                return TYPE_E_TYPEMISMATCH;
            Status = Property->GetUInt32(&Aliased);
            if (FAILED(Status))
                return Status;
        }
        else if (Status != E_BOUNDS)
        {
            return Status;
        }
    }

    if (!Aliased)
        return AcCustomFactory(ClassId, Factory);
    return rt::MakeAs<IActivationFactory>(new (std::nothrow) LaunchTarget(), Factory);
}
