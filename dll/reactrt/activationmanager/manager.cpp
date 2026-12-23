/*
 * PROJECT:     ReactOS Application Activation Manager
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     IApplicationActivationManager, launching packaged applications
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "activationmanager.hpp"

namespace
{
    /* Ids that tie an application's window request to its activation; never 0 */
    std::atomic<UINT64> AmActivationCount{ 0 };

    UINT64
    NextActivationId()
    {
        UINT64 Id = AmActivationCount.fetch_add(1) + 1;
        if (!Id)
            Id = AmActivationCount.fetch_add(1) + 1;
        return Id;
    }

    typedef HRESULT (WINAPI *PFN_QUERY_USER_CONTEXT)(HANDLE Token, UINT64 *Context);

    /* The session user's context where the system has a user manager; activations run as the caller */
    UINT64
    CallerUserContext()
    {
        HMODULE Module = LoadLibraryExW(L"usermgrcli.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        PFN_QUERY_USER_CONTEXT Query;
        UINT64 Context = 0;
        HANDLE Token;

        if (!Module)
            return 0;
        Query = reinterpret_cast<PFN_QUERY_USER_CONTEXT>(GetProcAddress(Module, "UMgrQueryUserContext"));
        if (Query && OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        {
            if (FAILED(Query(Token, &Context)))
                Context = 0;
            CloseHandle(Token);
        }
        FreeLibrary(Module);
        return Context;
    }

    /* The pid of the process a proxy talks to, 0 when the object is not a proxy */
    DWORD
    ServerProcessId(
        _In_ IUnknown *Object)
    {
        rt::ComPtr<IServerProcessQuery> Identity;
        DWORD ProcessId = 0;

        if (FAILED(Object->QueryInterface(__uuidof(IServerProcessQuery), Identity.PutVoid())))
            return 0;
        if (FAILED(Identity->GetServerProcessId(&ProcessId)))
            return 0;
        return ProcessId;
    }

    class Manager final : public IApplicationActivationManager
    {
    public:
        Manager() noexcept
        {
            rt::ObjectCount.fetch_add(1);
        }

        ~Manager()
        {
            rt::ObjectCount.fetch_sub(1);
        }

        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_IApplicationActivationManager))
            {
                *Object = static_cast<IApplicationActivationManager *>(this);
                AddRef();
                return S_OK;
            }
            *Object = nullptr;
            return E_NOINTERFACE;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return m_References.fetch_add(1) + 1; }

        STDMETHODIMP_(ULONG)
        Release() override
        {
            const ULONG Remaining = m_References.fetch_sub(1) - 1;
            if (!Remaining)
                delete this;
            return Remaining;
        }

        STDMETHODIMP
        ActivateApplication(
            LPCWSTR AppUserModelId,
            LPCWSTR Arguments,
            ACTIVATEOPTIONS Options,
            DWORD *ProcessId) override
        {
            rt::ComPtr<IActivatedArgsInitializer> Args;
            AmApplication Application;
            const DWORD Requested = static_cast<DWORD>(Options);
            DWORD Effective;
            HRESULT Status;

            if (!ProcessId)
                return E_INVALIDARG;
            *ProcessId = 0;
            if ((Requested & ~AmOptionsAccepted) != 0)
                return E_INVALIDARG;
            if ((Requested & AmOptionsDeveloperOnly) && !AmIsDeveloperModeEnabled())
                return E_ACCESSDENIED;
            if (!AppUserModelId)
                return E_INVALIDARG;

            /* A prelaunch request is delivered as a prelaunch activation */
            Effective = Requested;
            if (Requested & AmOptionPrelaunch)
                Effective |= AmOptionPrelaunchActivation;

            const std::wstring TileId = AmTileIdFromAumid(AppUserModelId);
            const rt::StringReference ArgumentText(Arguments ? Arguments : L"");
            const rt::StringReference TileText(TileId);
            Status = AmCreateLaunchArgs(ArgumentText.Get(), TileText.Get(), Args.Put());
            if (FAILED(Status))
                return Status;

            Status = AmFindApplication(AppUserModelId, AmLookup::Launch, Application);
            if (FAILED(Status))
                return Status;
            return Launch(Application, Args.Get(), Effective, ProcessId);
        }

        /* Neither the File nor the Protocol contract can be delivered yet; apps are told apart as Windows does */
        STDMETHODIMP
        ActivateForFile(
            LPCWSTR AppUserModelId,
            IShellItemArray *Items,
            LPCWSTR Verb,
            DWORD *ProcessId) override
        {
            AmApplication Application;
            HRESULT Status;

            UNREFERENCED_PARAMETER(Verb);
            if (!ProcessId)
                return E_INVALIDARG;
            *ProcessId = 0;
            if (!Items || !AppUserModelId)
                return E_INVALIDARG;

            Status = AmFindApplication(AppUserModelId, AmLookup::File, Application);
            return FAILED(Status) ? Status : AM_E_NO_CONTRACT_REGISTRATION;
        }

        STDMETHODIMP
        ActivateForProtocol(
            LPCWSTR AppUserModelId,
            IShellItemArray *Items,
            DWORD *ProcessId) override
        {
            AmApplication Application;
            HRESULT Status;

            if (!ProcessId)
                return E_INVALIDARG;
            *ProcessId = 0;
            if (!Items || !AppUserModelId)
                return E_INVALIDARG;

            Status = AmFindApplication(AppUserModelId, AmLookup::Protocol, Application);
            return FAILED(Status) ? Status : AM_E_NO_CONTRACT_REGISTRATION;
        }

    private:
        /*
         * Starts the application's server through its Windows.Launch extension and hands it the Launch args.
         * Its activation factory is the object that receives them; Activate returns once the app has handled
         * Activated.
         */
        HRESULT
        Launch(
            _In_ const AmApplication &Application,
            _In_ IActivatedArgsInitializer *Initializer,
            _In_ DWORD Options,
            _Out_ DWORD *ProcessId)
        {
            rt::ComPtr<IExtensionEntry> Extension;
            rt::ComPtr<waa::IActivatedEventArgs> Args;
            rt::ComPtr<IInspectable> Instance;
            rt::ComPtr<IAppLaunchTarget> Target;
            rt::String ClassId;
            rt::String EntryPoint;
            rt::String RuntimeType;
            const bool Background = (Options & AmOptionsBackground) != 0;
            const bool Prelaunch = Background && (Options & AmOptionPrelaunch);
            const UINT64 ActivationId = NextActivationId();
            const UINT64 UserContext = CallerUserContext();
            const rt::StringReference Contract(L"Windows.Launch");
            const rt::StringReference Verb(Prelaunch ? L"Windows.Launch+Prelaunch" : L"Windows.Launch");
            GUID ActivityId = GUID_NULL;
            DWORD Server;
            HRESULT Status;

            Status = FindExtension(Application, Contract.Get(), Extension);
            if (FAILED(Status))
                return Status;
            Status = Extension->get_ActivatableClassId(ClassId.Put());
            if (SUCCEEDED(Status))
                Status = ReadClassAttributes(Extension.Get(), EntryPoint, RuntimeType);
            if (FAILED(Status))
                return Status;

            /* Design mode activations carry no activity */
            if (!(Options & AO_DESIGNMODE))
                CoCreateGuid(&ActivityId);
            Status = Initializer->Initialize(UserContext, Contract.Get(), waa::ApplicationExecutionState_NotRunning, Prelaunch, !Background,
                                             ActivationId, &ActivityId);
            if (FAILED(Status))
                return Status;
            Status = Initializer->QueryInterface(__uuidof(waa::IActivatedEventArgs), Args.PutVoid());
            if (FAILED(Status))
                return Status;

            Status = SetLaunchContext(Extension.Get(), Application, Options, ActivationId, UserContext);
            if (FAILED(Status))
                return Status;
            Status = Extension->Activate(Instance.Put());
            if (FAILED(Status))
                return Status;
            Status = Instance.As(Target);
            if (FAILED(Status))
                return Status;
            Server = ServerProcessId(Target.Get());

            if (!Background)
                CoAllowSetForegroundWindow(Target.Get(), nullptr);
            Status = Target->Activate(EntryPoint.Get(), ClassId.Get(), Verb.Get(), RuntimeType.Get(), Args.Get(), ActivationId, Options);
            if (FAILED(Status))
                return Status;
            *ProcessId = Server;
            return S_OK;
        }

        /* The app's registration for Contract; combase finds it by package and class, as Windows' does */
        static HRESULT
        FindExtension(
            _In_ const AmApplication &Application,
            _In_ HSTRING Contract,
            _Out_ rt::ComPtr<IExtensionEntry> &Extension)
        {
            /* Windows' combase exports this by ordinal only */
            auto GetRegistration = reinterpret_cast<PFN_GET_EXTENSION_REGISTRATION>(
                GetProcAddress(GetModuleHandleW(L"combase.dll"), MAKEINTRESOURCEA(AM_GET_EXTENSION_REGISTRATION_ORDINAL)));
            const rt::StringReference Package(Application.PackageFullName);
            const rt::StringReference Praid(Application.Praid);
            HRESULT Status;

            if (!GetRegistration)
                return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
            Status = GetRegistration(Contract, Package.Get(), Praid.Get(), Extension.Put());
            if (Status == REGDB_E_CLASSNOTREG)
                return AM_E_NO_CONTRACT_REGISTRATION;
            return Status;
        }

        /* The entry point and runtime type CoreApplication gets, from the class's custom attributes */
        static HRESULT
        ReadClassAttributes(
            _In_ IExtensionEntry *Extension,
            _Out_ rt::String &EntryPoint,
            _Out_ rt::String &RuntimeType)
        {
            rt::ComPtr<IClassRegistration> Registration;
            rt::ComPtr<wfc::IMapView<HSTRING, IInspectable *>> Attributes;
            HRESULT Status;

            Status = Extension->get_ActivatableClassRegistration(Registration.Put());
            if (SUCCEEDED(Status))
                Status = Registration->get_Attributes(Attributes.Put());
            if (FAILED(Status))
                return Status;
            ReadString(Attributes.Get(), L"AppObject.EntryPoint", EntryPoint);
            ReadString(Attributes.Get(), L"AppObject.RuntimeType", RuntimeType);
            return S_OK;
        }

        /* A missing or non string attribute leaves Value empty */
        static void
        ReadString(
            _In_ wfc::IMapView<HSTRING, IInspectable *> *Attributes,
            _In_ PCWSTR Key,
            _Out_ rt::String &Value)
        {
            rt::ComPtr<IInspectable> Found;
            rt::ComPtr<wf::IPropertyValue> Property;
            const rt::StringReference Name(Key);

            Value.Put();
            if (FAILED(Attributes->Lookup(Name.Get(), Found.Put())) || !Found)
                return;
            if (SUCCEEDED(Found.As(Property)) && FAILED(Property->GetString(Value.Put())))
                Value.Put();
        }

        /* What the server launcher needs: the activation id, the app's host when the system keeps one, the user */
        static HRESULT
        SetLaunchContext(
            _In_ IExtensionEntry *Extension,
            _In_ const AmApplication &Application,
            _In_ DWORD Options,
            _In_ UINT64 ActivationId,
            _In_ UINT64 UserContext)
        {
            rt::ComPtr<IExtensionLaunchContext> Context;
            UINT64 HostId;
            HRESULT Status;

            Status = Extension->QueryInterface(__uuidof(IExtensionLaunchContext), Context.PutVoid());
            if (FAILED(Status))
                return Status;
            Status = Context->put_ActivationId((Options & AmOptionsNoActivationId) ? 0 : ActivationId);
            if (SUCCEEDED(Status) && AmApplicationHostId(Application, &HostId))
                Status = Context->put_HostId(HostId);
            if (SUCCEEDED(Status))
                Status = Context->put_UserContext(UserContext);
            return Status;
        }

        std::atomic<ULONG> m_References{ 1 };
    };

    class ManagerFactory final : public IClassFactory
    {
    public:
        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Object) override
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

        /* One static instance; it does not keep the module loaded */
        STDMETHODIMP_(ULONG) AddRef() override { return 2; }
        STDMETHODIMP_(ULONG) Release() override { return 1; }

        STDMETHODIMP
        CreateInstance(
            IUnknown *Outer,
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            *Object = nullptr;
            if (Outer)
                return CLASS_E_NOAGGREGATION;

            Manager *Created = new (std::nothrow) Manager();
            if (!Created)
                return E_OUTOFMEMORY;
            const HRESULT Status = Created->QueryInterface(Iid, Object);
            Created->Release();
            return Status;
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
    };

    ManagerFactory AmFactory;
}

IClassFactory *
AmManagerClassFactory() noexcept
{
    return &AmFactory;
}
