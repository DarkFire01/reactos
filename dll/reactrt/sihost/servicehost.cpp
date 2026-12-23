/*
 * PROJECT:     ReactOS Shell Infrastructure Host
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The service host controller, the host object it registers and the broker component
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "sihost.hpp"

#include <string>

/*
 * Windows ships this part as Windows.Shell.ServiceHostBuilder.dll (CLSID 5fafd868). sihost is its only
 * user, so ReactOS keeps it inside the process.
 */

namespace
{
    constexpr WCHAR StartupKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\ServiceHost\\Startup";
    constexpr WCHAR FailureSource[] = L"sihost\\servicehost.cpp";
    constexpr DWORD CriticalFailureCode = 0x80270234;

    /* Source lines recorded with a startup failure, so a second identical failure is recognized */
    constexpr UINT LineComponentCount = 0x91;
    constexpr UINT LineShouldCreate = 0x9B;
    constexpr UINT LineCreate = 0xA2;
    constexpr UINT LinePublish = 0xA8;
    constexpr UINT LineKeep = 0xB0;
    constexpr UINT LineSubscribe = 0xC3;
    constexpr UINT LineSetSite = 0xCB;
    constexpr UINT LineDelayedInit = 0xDF;

    /* What each startup step reports as the second failure argument */
    constexpr ULONGLONG StepShouldCreate = 1;
    constexpr ULONGLONG StepCreate = 2;
    constexpr ULONGLONG StepPublish = 3;
    constexpr ULONGLONG StepKeep = 4;
    constexpr ULONGLONG StepSubscribe = 5;
    constexpr ULONGLONG StepSetSite = 6;
    constexpr ULONGLONG StepDelayedInit = 7;

    std::atomic<bool> FakeFailureChecked{ false };

    typedef VOID (WINAPI *PFN_RAISE_FAIL_FAST)(PEXCEPTION_RECORD Record, PCONTEXT Context, DWORD Flags);

    bool
    ReadStartupValue(
        _In_ HKEY Root,
        _In_ PCWSTR Name,
        _Out_ DWORD *Value)
    {
        DWORD Size = sizeof(*Value);

        *Value = 0;
        return RegGetValueW(Root, StartupKey, Name, RRF_RT_REG_DWORD, nullptr, Value, &Size) == ERROR_SUCCESS;
    }

    /* A failure injected for testing through HKLM\...\ServiceHost\Startup FakeFailure */
    VOID
    WINAPI
    ApplyFakeFailure(
        _Inout_ HRESULT *Status)
    {
        DWORD Kind;

        if (!ReadStartupValue(HKEY_LOCAL_MACHINE, L"FakeFailure", &Kind))
            return;
        switch (Kind)
        {
            case 2:
                *Status = static_cast<HRESULT>(0x87650021L);
                break;
            case 3:
                *Status = static_cast<HRESULT>(0x87650022L);
                break;
            case 4:
                *Status = static_cast<HRESULT>(0x80010012L);
                break;
            case 5:
                *Status = static_cast<HRESULT>(0x80070776L);
                break;
        }
    }

    bool
    WINAPI
    MatchesPreviousFailure(
        _In_ HRESULT Status,
        _In_ UINT Line,
        _In_ ULONGLONG Arg1,
        _In_ ULONGLONG Arg2)
    {
        WCHAR Source[MAX_PATH] = {};
        DWORD Size = sizeof(Source);
        DWORD Value;
        HKEY Key;
        bool Match = false;

        if (RegOpenKeyExW(HKEY_CURRENT_USER, StartupKey, 0, KEY_READ, &Key) != ERROR_SUCCESS)
            return false;

        do
        {
            Size = sizeof(Value);
            if (RegGetValueW(Key, nullptr, L"PreviousFailure_Result", RRF_RT_REG_DWORD, nullptr, &Value, &Size) != ERROR_SUCCESS ||
                Value != static_cast<DWORD>(Status))
                break;
            Size = sizeof(Value);
            if (RegGetValueW(Key, nullptr, L"PreviousFailure_SourceLine", RRF_RT_REG_DWORD, nullptr, &Value, &Size) != ERROR_SUCCESS ||
                Value != Line)
                break;
            Size = sizeof(Source);
            if (RegGetValueW(Key, nullptr, L"PreviousFailure_SourceFile", RRF_RT_REG_SZ, nullptr, Source, &Size) != ERROR_SUCCESS ||
                lstrcmpiW(Source, FailureSource))
                break;
            Size = sizeof(Value);
            if (RegGetValueW(Key, nullptr, L"PreviousFailure_Arg1", RRF_RT_REG_DWORD, nullptr, &Value, &Size) != ERROR_SUCCESS ||
                Value != static_cast<DWORD>(Arg1))
                break;
            Size = sizeof(Value);
            if (RegGetValueW(Key, nullptr, L"PreviousFailure_Arg2", RRF_RT_REG_DWORD, nullptr, &Value, &Size) != ERROR_SUCCESS ||
                Value != static_cast<DWORD>(Arg2))
                break;
            Match = true;
        } while (false);

        RegCloseKey(Key);
        return Match;
    }

    VOID
    WINAPI
    RecordFailure(
        _In_ HRESULT Status,
        _In_ UINT Line,
        _In_ ULONGLONG Arg1,
        _In_ ULONGLONG Arg2)
    {
        const DWORD Values[] = { static_cast<DWORD>(Line), static_cast<DWORD>(Status), static_cast<DWORD>(Arg1), static_cast<DWORD>(Arg2) };
        const PCWSTR Names[] = { L"PreviousFailure_SourceLine", L"PreviousFailure_Result", L"PreviousFailure_Arg1", L"PreviousFailure_Arg2" };
        HKEY Key;

        if (RegCreateKeyExW(HKEY_CURRENT_USER, StartupKey, 0, nullptr, REG_OPTION_VOLATILE, KEY_WRITE, nullptr, &Key, nullptr) != ERROR_SUCCESS)
            return;
        RegSetValueExW(Key, L"PreviousFailure_SourceFile", 0, REG_SZ, reinterpret_cast<const BYTE *>(FailureSource), sizeof(FailureSource));
        for (size_t Index = 0; Index < ARRAYSIZE(Names); Index++)
            RegSetValueExW(Key, Names[Index], 0, REG_DWORD, reinterpret_cast<const BYTE *>(&Values[Index]), sizeof(Values[Index]));
        RegCloseKey(Key);
    }

    VOID
    ClearPreviousFailure()
    {
        HKEY Key;

        if (RegOpenKeyExW(HKEY_CURRENT_USER, StartupKey, 0, KEY_SET_VALUE, &Key) != ERROR_SUCCESS)
            return;
        RegDeleteValueW(Key, L"PreviousFailure_SourceFile");
        RegDeleteValueW(Key, L"PreviousFailure_SourceLine");
        RegDeleteValueW(Key, L"PreviousFailure_Result");
        RegDeleteValueW(Key, L"PreviousFailure_Arg1");
        RegDeleteValueW(Key, L"PreviousFailure_Arg2");
        RegCloseKey(Key);
    }

    [[noreturn]]
    VOID
    WINAPI
    FailFast(
        _In_ HRESULT Status,
        _In_ ULONGLONG Arg1,
        _In_ ULONGLONG Arg2)
    {
        EXCEPTION_RECORD Record = {};
        HMODULE Kernel = GetModuleHandleW(L"kernel32.dll");
        PFN_RAISE_FAIL_FAST Raise = nullptr;

        Record.ExceptionCode = CriticalFailureCode;
        Record.ExceptionFlags = EXCEPTION_NONCONTINUABLE;
        Record.NumberParameters = 3;
        Record.ExceptionInformation[0] = static_cast<ULONG_PTR>(static_cast<LONG>(Status));
        Record.ExceptionInformation[1] = static_cast<ULONG_PTR>(Arg1);
        Record.ExceptionInformation[2] = static_cast<ULONG_PTR>(Arg2);

        if (Kernel)
            Raise = reinterpret_cast<PFN_RAISE_FAIL_FAST>(GetProcAddress(Kernel, "RaiseFailFastException"));
        if (Raise)
            Raise(&Record, nullptr, 1);
        RaiseException(Record.ExceptionCode, Record.ExceptionFlags, Record.NumberParameters, Record.ExceptionInformation);
        TerminateProcess(GetCurrentProcess(), static_cast<UINT>(Status));
        for (;;)
            Sleep(INFINITE);
    }

    /*
     * The host's answer to a component failing at startup: the first time, the failure is recorded in HKCU
     * and the process ends so the User Manager restarts it. The same failure again stops startup instead.
     */
    HRESULT
    WINAPI
    CheckStartupStep(
        _In_ HRESULT Status,
        _In_ UINT Line,
        _In_ ULONGLONG Arg1,
        _In_ ULONGLONG Arg2,
        _In_ bool OutOfMemoryIsFatal = false)
    {
        if (!FakeFailureChecked.exchange(true))
            ApplyFakeFailure(&Status);
        if (SUCCEEDED(Status) || Status == SihStartupStopped)
            return Status;
        if (Status == E_OUTOFMEMORY && !OutOfMemoryIsFatal)
            return Status;

        if (!MatchesPreviousFailure(Status, Line, Arg1, Arg2) || IsDebuggerPresent())
        {
            RecordFailure(Status, Line, Arg1, Arg2);
            FailFast(Status, Arg1, Arg2);
        }
        return SihStartupStopped;
    }

    ULONGLONG
    WINAPI
    HashName(
        _In_ PCWSTR Name)
    {
        const BYTE *Bytes = reinterpret_cast<const BYTE *>(Name);
        const size_t Length = wcslen(Name) * sizeof(WCHAR);
        ULONGLONG Hash = 0xCBF29CE484222325ULL;

        for (size_t Index = 0; Index < Length; Index++)
            Hash = (Hash ^ Bytes[Index]) * 0x100000001B3ULL;
        return Hash;
    }

    struct MtaWork
    {
        const std::function<HRESULT()> *Work;
        HRESULT Status;
    };

    DWORD
    WINAPI
    MtaWorkThread(
        _In_ LPVOID Parameter)
    {
        MtaWork *Item = static_cast<MtaWork *>(Parameter);

        Item->Status = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (SUCCEEDED(Item->Status))
        {
            Item->Status = (*Item->Work)();
            CoUninitialize();
        }
        return 0;
    }

    /* The host object: proffered services, broker providers and what the broker component needs */
    class ServiceHost final
        : public ish::Object<ServiceHost, IServiceProvider, IProfferService, IGetServiceIds, IServiceHostBrokerRegistrar, IServiceHostBrokerProvider,
                             IServiceHostLPACBrokerProvider, IServiceHostPrivate>
    {
    public:
        ServiceHost(
            _In_opt_ IServiceHostCreationBehavior *Behavior,
            _In_ REFCLSID BrokerClass,
            _In_ REFCLSID LpacBrokerClass,
            _In_ DWORD Context) noexcept
            : m_Behavior(Behavior), m_BrokerClass(BrokerClass), m_LpacBrokerClass(LpacBrokerClass), m_Context(Context)
        {
        }

        STDMETHODIMP
        QueryService(
            REFGUID Service,
            REFIID Iid,
            void **Result) override
        {
            rt::ComPtr<IAgileReference> Reference;
            rt::ComPtr<IServiceProvider> Provider;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;

            if (IsEqualGUID(Service, IID_IProfferService))
                return QueryInterface(Iid, Result);
            if (IsEqualGUID(Service, __uuidof(IServiceHostCreationBehavior)) && m_Behavior)
                return m_Behavior->QueryInterface(Iid, Result);

            {
                std::shared_lock Lock(m_Lock);
                auto Found = std::find_if(m_Offers.begin(), m_Offers.end(), [&](const Offer &Item) { return IsEqualGUID(Item.Service, Service); });
                if (Found == m_Offers.end())
                    return E_NOTIMPL;
                Reference = Found->Provider;
            }

            HRESULT Status = Reference->Resolve(IID_IServiceProvider, Provider.PutVoid());
            if (FAILED(Status))
                return Status;
            return Provider->QueryService(Service, Iid, Result);
        }

        STDMETHODIMP
        ProfferService(
            REFGUID Service,
            IServiceProvider *Provider,
            DWORD *Cookie) override
        {
            rt::ComPtr<IAgileReference> Reference;

            if (!Cookie)
                return E_POINTER;
            *Cookie = 0;
            if (!Provider)
                return E_INVALIDARG;

            HRESULT Status = RoGetAgileReference(AGILEREFERENCE_DEFAULT, IID_IServiceProvider, Provider, Reference.Put());
            if (FAILED(Status))
                return Status;

            std::unique_lock Lock(m_Lock);
            try
            {
                m_Offers.push_back({ Service, m_NextCookie, std::move(Reference) });
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            *Cookie = m_NextCookie++;
            return S_OK;
        }

        STDMETHODIMP
        RevokeService(
            DWORD Cookie) override
        {
            rt::ComPtr<IAgileReference> Removed;

            std::unique_lock Lock(m_Lock);
            auto Found = std::find_if(m_Offers.begin(), m_Offers.end(), [&](const Offer &Item) { return Item.Cookie == Cookie; });
            if (Found == m_Offers.end())
                return E_INVALIDARG;
            Removed = std::move(Found->Provider);
            m_Offers.erase(Found);
            return S_OK;
        }

        STDMETHODIMP
        GetServiceIds(
            ULONG *Count,
            GUID **Services) override
        {
            if (!Count || !Services)
                return E_POINTER;
            *Count = 0;
            *Services = nullptr;

            std::shared_lock Lock(m_Lock);
            if (m_Offers.empty())
                return S_OK;
            GUID *List = static_cast<GUID *>(CoTaskMemAlloc(m_Offers.size() * sizeof(*List)));
            if (!List)
                return E_OUTOFMEMORY;
            for (size_t Index = 0; Index < m_Offers.size(); Index++)
                List[Index] = m_Offers[Index].Service;
            *Count = static_cast<ULONG>(m_Offers.size());
            *Services = List;
            return S_OK;
        }

        STDMETHODIMP
        RegisterBrokerProvider(
            IServiceHostBrokerProvider *Provider) override
        {
            if (!Provider)
                return E_INVALIDARG;

            std::unique_lock Lock(m_Lock);
            for (const auto &Item : m_Brokers)
            {
                if (Item.Get() == Provider)
                    return S_FALSE;
            }
            try
            {
                m_Brokers.emplace_back(Provider);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        STDMETHODIMP
        UnregisterBrokerProvider(
            IServiceHostBrokerProvider *Provider) override
        {
            rt::ComPtr<IServiceHostBrokerProvider> Removed;

            std::unique_lock Lock(m_Lock);
            for (auto Item = m_Brokers.begin(); Item != m_Brokers.end(); ++Item)
            {
                if (Item->Get() != Provider)
                    continue;
                Removed = std::move(*Item);
                m_Brokers.erase(Item);
                return S_OK;
            }
            return S_FALSE;
        }

        /* The first provider that answers with an object wins */
        STDMETHODIMP
        GetBroker(
            REFGUID Service,
            REFIID Iid,
            void **Broker) override
        {
            if (!Broker)
                return E_POINTER;
            *Broker = nullptr;

            for (const auto &Provider : SnapshotBrokers())
            {
                if (Provider->GetBroker(Service, Iid, Broker) == S_OK && *Broker)
                    return S_OK;
            }
            return E_NOTIMPL;
        }

        STDMETHODIMP
        GetLPACBroker(
            REFGUID Service,
            REFIID Iid,
            void **Broker) override
        {
            if (!Broker)
                return E_POINTER;
            *Broker = nullptr;

            for (const auto &Provider : SnapshotBrokers())
            {
                rt::ComPtr<IServiceHostLPACBrokerProvider> Lpac;
                if (FAILED(Provider.As(Lpac)))
                    continue;
                if (Lpac->GetLPACBroker(Service, Iid, Broker) == S_OK && *Broker)
                    return S_OK;
            }
            return E_NOTIMPL;
        }

        GUID STDMETHODCALLTYPE GetServiceHostBrokerClsId() override { return m_BrokerClass; }
        GUID STDMETHODCALLTYPE GetServiceHostLPACBrokerClsId() override { return m_LpacBrokerClass; }
        DWORD STDMETHODCALLTYPE GetDesiredCLSCTXForServiceHostBrokerComponent() override { return m_Context; }

    private:
        struct Offer
        {
            GUID Service;
            DWORD Cookie;
            rt::ComPtr<IAgileReference> Provider;
        };

        std::vector<rt::ComPtr<IServiceHostBrokerProvider>>
        SnapshotBrokers()
        {
            std::shared_lock Lock(m_Lock);
            try
            {
                return m_Brokers;
            }
            catch (...)
            {
                return {};
            }
        }

        std::shared_mutex m_Lock;
        std::vector<Offer> m_Offers;
        std::vector<rt::ComPtr<IServiceHostBrokerProvider>> m_Brokers;
        DWORD m_NextCookie = 1;
        rt::ComPtr<IServiceHostCreationBehavior> m_Behavior;
        GUID m_BrokerClass;
        GUID m_LpacBrokerClass;
        DWORD m_Context;
    };

    /* The class object registered for the host class; every client gets the one host */
    class ServiceHostClassFactory final : public ish::Object<ServiceHostClassFactory, IClassFactory>
    {
    public:
        explicit ServiceHostClassFactory(
            _In_ ServiceHost *Host) noexcept
            : m_Host(Host)
        {
        }

        STDMETHODIMP
        CreateInstance(
            IUnknown *Outer,
            REFIID Iid,
            void **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            if (Outer)
                return CLASS_E_NOAGGREGATION;
            return m_Host->QueryInterface(Iid, Result);
        }

        STDMETHODIMP
        LockServer(
            BOOL Lock) override
        {
            if (Lock)
                rt::ObjectCount.fetch_add(1);
            else
                rt::ObjectCount.fetch_sub(1);
            return S_OK;
        }

    private:
        rt::ComPtr<ServiceHost> m_Host;
    };

    class ServiceHostController final : public ish::Object<ServiceHostController, IServiceHostController>
    {
    public:
        ~ServiceHostController()
        {
            Stop();
        }

        HRESULT
        Initialize() noexcept
        {
            return S_OK;
        }

        STDMETHODIMP
        Start(
            REFCLSID HostClass,
            REFCLSID BrokerClass,
            REFCLSID LpacBrokerClass) override
        {
            rt::ComPtr<IClassFactory> Existing;

            m_HostClass = HostClass;
            m_BrokerClass = BrokerClass;
            m_LpacBrokerClass = LpacBrokerClass;

            /* Another host already serving the class means there is nothing to start */
            if (SUCCEEDED(CoGetClassObject(m_HostClass, RegistrationContext(), nullptr, IID_IClassFactory, Existing.PutVoid())))
                return S_OK;

            const HRESULT Status = StartServer();
            if (FAILED(Status))
                CleanupComponents();
            return Status;
        }

        STDMETHODIMP
        Stop() override
        {
            CleanupComponents();
            m_Proffer.Reset();
            m_Registrar.Reset();
            m_HostServices.Reset();

            if (m_Registration)
            {
                const DWORD Registration = std::exchange(m_Registration, 0);
                si::RunInMta([Registration]() { return CoRevokeClassObject(Registration); });
            }
            m_Host.Reset();
            if (m_MtaUsage)
                CoDecrementMTAUsage(std::exchange(m_MtaUsage, nullptr));

            m_HostClass = GUID_NULL;
            m_BrokerClass = GUID_NULL;
            m_LpacBrokerClass = GUID_NULL;
            return S_OK;
        }

        STDMETHODIMP
        SetCreationBehavior(
            IServiceHostCreationBehavior *Behavior) override
        {
            m_Behavior = Behavior;
            return S_OK;
        }

        STDMETHODIMP
        SetCOMServerRegistrationType(
            UINT Type) override
        {
            m_RegistrationType = Type;
            return S_OK;
        }

    private:
        struct RunningComponent
        {
            rt::ComPtr<IUnknown> Object;
            rt::ComPtr<IServiceHostComponent> Component;
            std::wstring Name;
            ULONGLONG Hash;
        };

        DWORD
        RegistrationContext() const noexcept
        {
            return m_RegistrationType == SihRegisterInProcServer ? CLSCTX_INPROC_SERVER : CLSCTX_LOCAL_SERVER;
        }

        /* Registers the host class in the MTA and brings the components up */
        HRESULT
        StartServer()
        {
            const DWORD Context = RegistrationContext();
            HRESULT Status = CoIncrementMTAUsage(&m_MtaUsage);
            if (FAILED(Status))
                return Status;

            Status = si::RunInMta([&]() -> HRESULT {
                rt::ComPtr<ServiceHost> Host = rt::Adopt(new (std::nothrow) ServiceHost(m_Behavior.Get(), m_BrokerClass, m_LpacBrokerClass, Context));
                if (!Host)
                    return E_OUTOFMEMORY;
                rt::ComPtr<ServiceHostClassFactory> Factory = rt::Adopt(new (std::nothrow) ServiceHostClassFactory(Host.Get()));
                if (!Factory)
                    return E_OUTOFMEMORY;
                const HRESULT Registered = CoRegisterClassObject(m_HostClass, Factory->Identity(), Context, REGCLS_MULTIPLEUSE | SihRegisterAgile, &m_Registration);
                if (FAILED(Registered))
                    return Registered;
                m_Host = std::move(Host);
                return S_OK;
            });
            if (FAILED(Status))
                return Status;

            Status = m_Host->QueryInterface(IID_IProfferService, m_Proffer.PutVoid());
            if (SUCCEEDED(Status))
                Status = m_Host->QueryInterface(__uuidof(IServiceHostBrokerRegistrar), m_Registrar.PutVoid());
            if (SUCCEEDED(Status))
                Status = m_Host->QueryInterface(IID_IServiceProvider, m_HostServices.PutVoid());
            if (FAILED(Status))
                return Status;
            return CreateComponents();
        }

        /* Makes and publishes each component, then subscribes and sites them, then the delayed work */
        HRESULT
        CreateComponents()
        {
            UINT Count = 0;
            HRESULT Status;

            if (!m_Behavior)
                return E_UNEXPECTED;

            Status = CheckStartupStep(m_Behavior->GetMaximumServiceComponentCount(&Count), LineComponentCount, 0, 0);
            for (UINT Index = 0; SUCCEEDED(Status) && Index < Count; Index++)
                Status = CreateComponent(Index);

            for (size_t Index = 0; SUCCEEDED(Status) && Index < m_Components.size(); Index++)
            {
                RunningComponent &Item = m_Components[Index];
                rt::ComPtr<IObjectWithSite> Sited;

                if (Item.Component)
                {
                    Status = Item.Component->SubscribeToServices(m_HostServices.Get(), m_Registrar.Get());
                    if (FAILED(Status) && Status != SihStartupStopped)
                        Status = CheckStartupStep(Status, LineSubscribe, Item.Hash, StepSubscribe, true);
                }
                if (SUCCEEDED(Status) && SUCCEEDED(Item.Object.As(Sited)))
                    Status = CheckStartupStep(Sited->SetSite(m_HostServices.Get()), LineSetSite, Item.Hash, StepSetSite);
            }

            for (size_t Index = 0; SUCCEEDED(Status) && Index < m_Components.size(); Index++)
            {
                RunningComponent &Item = m_Components[Index];
                if (Item.Component)
                    Status = CheckStartupStep(Item.Component->PerformDelayedInitialization(), LineDelayedInit, Item.Hash, StepDelayedInit);
            }

            if (SUCCEEDED(Status))
                ClearPreviousFailure();
            return Status;
        }

        HRESULT
        CreateComponent(
            _In_ UINT Index)
        {
            PWSTR Name = nullptr;
            BOOL Create = FALSE;
            RunningComponent Item;

            HRESULT Status = m_Behavior->GetComponentName(Index, &Name);
            if (FAILED(Status))
                return Status;
            try
            {
                Item.Name = Name;
            }
            catch (...)
            {
                CoTaskMemFree(Name);
                return E_OUTOFMEMORY;
            }
            CoTaskMemFree(Name);

            Status = CheckStartupStep(m_Behavior->ShouldCreateServiceComponent(Index, &Create), LineShouldCreate, Index, StepShouldCreate);
            if (FAILED(Status) || !Create)
                return Status;

            Status = CheckStartupStep(m_Behavior->CreateServiceComponent(Index, IID_IUnknown, Item.Object.PutVoid()), LineCreate, Index, StepCreate);
            if (FAILED(Status))
                return Status;

            if (SUCCEEDED(Item.Object.As(Item.Component)))
            {
                Status = CheckStartupStep(Item.Component->PublishServices(m_HostServices.Get(), m_Proffer.Get()), LinePublish, Index, StepPublish);
                if (FAILED(Status))
                    return Status;
            }

            Item.Hash = HashName(Item.Name.c_str());
            try
            {
                m_Components.push_back(std::move(Item));
            }
            catch (...)
            {
                Status = CheckStartupStep(E_OUTOFMEMORY, LineKeep, Index, StepKeep);
            }
            return Status;
        }

        VOID
        CleanupComponents() noexcept
        {
            if (m_HostServices)
            {
                for (RunningComponent &Item : m_Components)
                {
                    if (Item.Component)
                        Item.Component->UnsubscribeFromServices(m_HostServices.Get(), m_Registrar.Get());
                }
            }
            if (m_Proffer)
            {
                for (RunningComponent &Item : m_Components)
                {
                    rt::ComPtr<IObjectWithSite> Sited;

                    if (Item.Component)
                        Item.Component->ShutdownServices(m_Proffer.Get());
                    if (SUCCEEDED(Item.Object.As(Sited)))
                        Sited->SetSite(nullptr);
                }
            }
            m_Components.clear();
        }

        rt::ComPtr<IServiceHostCreationBehavior> m_Behavior;
        rt::ComPtr<ServiceHost> m_Host;
        rt::ComPtr<IProfferService> m_Proffer;
        rt::ComPtr<IServiceHostBrokerRegistrar> m_Registrar;
        rt::ComPtr<IServiceProvider> m_HostServices;
        std::vector<RunningComponent> m_Components;
        GUID m_HostClass = GUID_NULL;
        GUID m_BrokerClass = GUID_NULL;
        GUID m_LpacBrokerClass = GUID_NULL;
        UINT m_RegistrationType = SihRegisterLocalServer;
        DWORD m_Registration = 0;
        CO_MTA_USAGE_COOKIE m_MtaUsage = nullptr;
    };

    /* What a client of the broker class gets: the host's providers behind one agile object */
    class BrokerProviderWrapper final : public ish::Object<BrokerProviderWrapper, IServiceHostBrokerProvider>
    {
    public:
        BrokerProviderWrapper(
            _In_ IServiceHostBrokerProvider *Provider,
            _In_ bool Lpac) noexcept
            : m_Provider(Provider), m_Lpac(Lpac)
        {
        }

        STDMETHODIMP
        GetBroker(
            REFGUID Service,
            REFIID Iid,
            void **Broker) override
        {
            rt::ComPtr<IServiceHostLPACBrokerProvider> Lpac;

            if (!Broker)
                return E_POINTER;
            *Broker = nullptr;
            if (!m_Lpac)
                return m_Provider->GetBroker(Service, Iid, Broker);

            const HRESULT Status = m_Provider.As(Lpac);
            if (FAILED(Status))
                return Status;
            return Lpac->GetLPACBroker(Service, Iid, Broker);
        }

    private:
        rt::ComPtr<IServiceHostBrokerProvider> m_Provider;
        bool m_Lpac;
    };

    class BrokerProviderClassFactory final : public ish::Object<BrokerProviderClassFactory, IClassFactory>
    {
    public:
        BrokerProviderClassFactory(
            _In_ IServiceHostBrokerProvider *Provider,
            _In_ bool Lpac) noexcept
            : m_Provider(Provider), m_Lpac(Lpac)
        {
        }

        STDMETHODIMP
        CreateInstance(
            IUnknown *Outer,
            REFIID Iid,
            void **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            if (Outer)
                return CLASS_E_NOAGGREGATION;

            rt::ComPtr<BrokerProviderWrapper> Wrapper = rt::Adopt(new (std::nothrow) BrokerProviderWrapper(m_Provider.Get(), m_Lpac));
            if (!Wrapper)
                return E_OUTOFMEMORY;
            return Wrapper->QueryInterface(Iid, Result);
        }

        STDMETHODIMP
        LockServer(
            BOOL Lock) override
        {
            if (Lock)
                rt::ObjectCount.fetch_add(1);
            else
                rt::ObjectCount.fetch_sub(1);
            return S_OK;
        }

    private:
        rt::ComPtr<IServiceHostBrokerProvider> m_Provider;
        bool m_Lpac;
    };

    /* Component aed5b1aa: serves the broker class ids the host was started with */
    class BrokerComponent final : public ish::Object<BrokerComponent, IServiceHostComponent>
    {
    public:
        HRESULT
        Initialize() noexcept
        {
            return S_OK;
        }

        STDMETHODIMP
        PublishServices(
            IServiceProvider *Host,
            IProfferService *Proffer) override
        {
            rt::ComPtr<IServiceHostBrokerProvider> Provider;
            rt::ComPtr<IServiceHostPrivate> Private;
            rt::ComPtr<BrokerProviderClassFactory> Factory;

            UNREFERENCED_PARAMETER(Proffer);
            if (!Host)
                return E_INVALIDARG;

            HRESULT Status = Host->QueryInterface(__uuidof(IServiceHostBrokerProvider), Provider.PutVoid());
            if (SUCCEEDED(Status))
                Status = Host->QueryInterface(__uuidof(IServiceHostPrivate), Private.PutVoid());
            if (FAILED(Status))
                return Status;

            const GUID BrokerClass = Private->GetServiceHostBrokerClsId();
            const GUID LpacBrokerClass = Private->GetServiceHostLPACBrokerClsId();
            const DWORD Context = Private->GetDesiredCLSCTXForServiceHostBrokerComponent();

            Factory = rt::Adopt(new (std::nothrow) BrokerProviderClassFactory(Provider.Get(), false));
            if (!Factory)
                return E_OUTOFMEMORY;
            Status = CoRegisterClassObject(BrokerClass, Factory->Identity(), Context, REGCLS_MULTIPLEUSE, &m_BrokerRegistration);
            if (FAILED(Status) || IsEqualGUID(LpacBrokerClass, GUID_NULL))
                return Status;

            Factory = rt::Adopt(new (std::nothrow) BrokerProviderClassFactory(Provider.Get(), true));
            if (!Factory)
                return E_OUTOFMEMORY;
            return CoRegisterClassObject(LpacBrokerClass, Factory->Identity(), Context, REGCLS_MULTIPLEUSE, &m_LpacRegistration);
        }

        STDMETHODIMP
        SubscribeToServices(
            IServiceProvider *Host,
            IServiceHostBrokerRegistrar *Registrar) override
        {
            UNREFERENCED_PARAMETER(Host);
            UNREFERENCED_PARAMETER(Registrar);
            return S_OK;
        }

        STDMETHODIMP PerformDelayedInitialization() override { return S_OK; }

        STDMETHODIMP
        UnsubscribeFromServices(
            IServiceProvider *Host,
            IServiceHostBrokerRegistrar *Registrar) override
        {
            UNREFERENCED_PARAMETER(Host);
            UNREFERENCED_PARAMETER(Registrar);
            return S_OK;
        }

        STDMETHODIMP
        ShutdownServices(
            IProfferService *Proffer) override
        {
            UNREFERENCED_PARAMETER(Proffer);
            if (m_BrokerRegistration)
                CoRevokeClassObject(std::exchange(m_BrokerRegistration, 0));
            if (m_LpacRegistration)
                CoRevokeClassObject(std::exchange(m_LpacRegistration, 0));
            return S_OK;
        }

    private:
        DWORD m_BrokerRegistration = 0;
        DWORD m_LpacRegistration = 0;
    };
}

HRESULT
WINAPI
si::RunInMta(
    _In_ const std::function<HRESULT()> &Work)
{
    APTTYPE Type;
    APTTYPEQUALIFIER Qualifier;
    MtaWork Item = { &Work, E_FAIL };
    DWORD Index;

    if (SUCCEEDED(CoGetApartmentType(&Type, &Qualifier)) && Type == APTTYPE_MTA)
        return Work();

    HANDLE Thread = CreateThread(nullptr, 0, MtaWorkThread, &Item, 0, nullptr);
    if (!Thread)
        return HRESULT_FROM_WIN32(GetLastError());
    CoWaitForMultipleHandles(0, INFINITE, 1, &Thread, &Index);
    CloseHandle(Thread);
    return Item.Status;
}

HRESULT
WINAPI
si::CreateServiceHostController(
    _In_ REFIID Iid,
    _Outptr_ void **Controller)
{
    return ish::CreateInstanceOf<ServiceHostController>(Iid, Controller);
}

HRESULT
WINAPI
si::CreateBrokerComponent(
    _In_ REFIID Iid,
    _Outptr_ void **Component)
{
    return ish::CreateInstanceOf<BrokerComponent>(Iid, Component);
}
