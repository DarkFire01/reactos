/*
 * PROJECT:     ReactOS Application Activation Manager
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Activation broker manager, the service host component that serves IApplicationActivationBroker
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "activationmanager.hpp"

/* The service host interfaces this component talks to; IIDs and method order are Windows 11 26100's */
struct __declspec(uuid("0f4accb1-d8f9-4011-ba37-2557925a78cf")) __declspec(novtable) IAmBrokerProvider : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetBroker(REFGUID Service, REFIID Iid, void **Broker) = 0;
};

struct __declspec(uuid("7b1387ab-7be4-4e84-b334-6c0da1ae7476")) __declspec(novtable) IAmBrokerRegistrar : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE RegisterBrokerProvider(IAmBrokerProvider *Provider) = 0;
    virtual HRESULT STDMETHODCALLTYPE UnregisterBrokerProvider(IAmBrokerProvider *Provider) = 0;
};

struct __declspec(uuid("a4b478cf-3ccf-4df0-a436-4b3b1474998b")) __declspec(novtable) IAmHostComponent : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE PublishServices(IServiceProvider *Host, IProfferService *Proffer) = 0;
    virtual HRESULT STDMETHODCALLTYPE SubscribeToServices(IServiceProvider *Host, IAmBrokerRegistrar *Registrar) = 0;
    virtual HRESULT STDMETHODCALLTYPE PerformDelayedInitialization() = 0;
    virtual HRESULT STDMETHODCALLTYPE UnsubscribeFromServices(IServiceProvider *Host, IAmBrokerRegistrar *Registrar) = 0;
    virtual HRESULT STDMETHODCALLTYPE ShutdownServices(IProfferService *Proffer) = 0;
};

namespace
{
    /* Reference counting and the free threaded marshaler both objects share */
    class AgileUnknown
    {
    protected:
        AgileUnknown() noexcept
        {
            rt::ObjectCount.fetch_add(1);
        }

        virtual ~AgileUnknown()
        {
            if (m_Marshaler)
                m_Marshaler->Release();
            rt::ObjectCount.fetch_sub(1);
        }

        ULONG
        Reference() noexcept
        {
            return m_References.fetch_add(1) + 1;
        }

        ULONG
        Unreference() noexcept
        {
            const ULONG Remaining = m_References.fetch_sub(1) - 1;
            if (!Remaining)
                delete this;
            return Remaining;
        }

        HRESULT
        QueryMarshaler(
            _In_ IUnknown *Outer,
            _In_ REFIID Iid,
            _Outptr_ void **Object) noexcept
        {
            if (!m_Marshaler)
            {
                IUnknown *Created = nullptr;
                const HRESULT Status = CoCreateFreeThreadedMarshaler(Outer, &Created);
                if (FAILED(Status))
                {
                    *Object = nullptr;
                    return Status;
                }
                if (InterlockedCompareExchangePointer(reinterpret_cast<PVOID *>(&m_Marshaler), Created, nullptr))
                    Created->Release();
            }
            return m_Marshaler->QueryInterface(Iid, Object);
        }

    private:
        std::atomic<ULONG> m_References{ 1 };
        IUnknown *m_Marshaler = nullptr;
    };

    /*
     * ReactOS has no view activator yet, so no activation ever leaves a pending window request behind and
     * every lookup misses the way Windows misses an unknown activation id.
     */
    class ActivationBroker final : public IViewResultBroker, private AgileUnknown
    {
    public:
        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, __uuidof(IViewResultBroker)))
            {
                *Object = static_cast<IViewResultBroker *>(this);
                AddRef();
                return S_OK;
            }
            if (IsEqualIID(Iid, IID_IMarshal))
                return QueryMarshaler(static_cast<IViewResultBroker *>(this), Iid, Object);
            *Object = nullptr;
            return E_NOINTERFACE;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return Reference(); }
        STDMETHODIMP_(ULONG) Release() override { return Unreference(); }

        STDMETHODIMP
        ActivateApplication(
            UINT32 HostId,
            REFGUID ActivityId,
            INT32 Flags,
            LPCWSTR AppUserModelId,
            LPCWSTR *Arguments,
            UINT32 ArgumentCount,
            INT32 Options,
            UINT64 UserContext,
            UINT32 *ProcessId,
            ULONG_PTR *ReadyEvent) override
        {
            UNREFERENCED_PARAMETER(HostId);
            UNREFERENCED_PARAMETER(ActivityId);
            UNREFERENCED_PARAMETER(Flags);
            UNREFERENCED_PARAMETER(AppUserModelId);
            UNREFERENCED_PARAMETER(Arguments);
            UNREFERENCED_PARAMETER(ArgumentCount);
            UNREFERENCED_PARAMETER(Options);
            UNREFERENCED_PARAMETER(UserContext);

            if (ProcessId)
                *ProcessId = 0;
            if (ReadyEvent)
                *ReadyEvent = 0;
            return E_NOTIMPL;
        }

        STDMETHODIMP
        GetLaunchedTaskResult(
            UINT32 ProcessId,
            REFGUID ActivityId,
            INT32 *State,
            BYTE **Data,
            UINT32 *Length) override
        {
            UNREFERENCED_PARAMETER(ProcessId);
            UNREFERENCED_PARAMETER(ActivityId);

            if (State)
                *State = 0;
            if (Data)
                *Data = nullptr;
            if (Length)
                *Length = 0;
            return E_NOTIMPL;
        }

        STDMETHODIMP
        GetViewActivationResult(
            UINT64 ActivationId,
            ViewActivationResult *Result,
            IInspectable **WindowFactory) override
        {
            UNREFERENCED_PARAMETER(ActivationId);

            if (!Result || !WindowFactory)
                return E_POINTER;
            ZeroMemory(Result, sizeof(*Result));
            *WindowFactory = nullptr;
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        }
    };

    class BrokerManager final : public IAmHostComponent, public IAmBrokerProvider, private AgileUnknown
    {
    public:
        explicit BrokerManager(
            _In_ IViewResultBroker *Broker) noexcept
            : m_Broker(Broker)
        {
        }

        ~BrokerManager() override
        {
            m_Broker->Release();
        }

        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, __uuidof(IAmHostComponent)))
                *Object = static_cast<IAmHostComponent *>(this);
            else if (IsEqualIID(Iid, __uuidof(IAmBrokerProvider)))
                *Object = static_cast<IAmBrokerProvider *>(this);
            else if (IsEqualIID(Iid, IID_IMarshal))
                return QueryMarshaler(static_cast<IAmHostComponent *>(this), Iid, Object);
            else
            {
                *Object = nullptr;
                return E_NOINTERFACE;
            }
            AddRef();
            return S_OK;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return Reference(); }
        STDMETHODIMP_(ULONG) Release() override { return Unreference(); }

        STDMETHODIMP
        PublishServices(
            IServiceProvider *Host,
            IProfferService *Proffer) override
        {
            UNREFERENCED_PARAMETER(Host);
            UNREFERENCED_PARAMETER(Proffer);
            return S_OK;
        }

        STDMETHODIMP
        SubscribeToServices(
            IServiceProvider *Host,
            IAmBrokerRegistrar *Registrar) override
        {
            UNREFERENCED_PARAMETER(Host);

            if (!Registrar)
                return E_POINTER;
            return Registrar->RegisterBrokerProvider(static_cast<IAmBrokerProvider *>(this));
        }

        STDMETHODIMP
        PerformDelayedInitialization() override
        {
            return S_OK;
        }

        STDMETHODIMP
        UnsubscribeFromServices(
            IServiceProvider *Host,
            IAmBrokerRegistrar *Registrar) override
        {
            UNREFERENCED_PARAMETER(Host);

            if (!Registrar)
                return E_POINTER;
            return Registrar->UnregisterBrokerProvider(static_cast<IAmBrokerProvider *>(this));
        }

        STDMETHODIMP
        ShutdownServices(
            IProfferService *Proffer) override
        {
            UNREFERENCED_PARAMETER(Proffer);
            return S_OK;
        }

        STDMETHODIMP
        GetBroker(
            REFGUID Service,
            REFIID Iid,
            void **Broker) override
        {
            if (!Broker)
                return E_POINTER;
            if (IsEqualGUID(Service, __uuidof(IViewResultBroker)))
                return m_Broker->QueryInterface(Iid, Broker);
            *Broker = nullptr;
            return E_NOTIMPL;
        }

    private:
        IViewResultBroker *m_Broker;
    };

    class BrokerManagerFactory final : public IClassFactory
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
            ActivationBroker *Broker;
            BrokerManager *Created;
            HRESULT Status;

            if (!Object)
                return E_POINTER;
            *Object = nullptr;
            if (Outer)
                return CLASS_E_NOAGGREGATION;

            Broker = new (std::nothrow) ActivationBroker();
            if (!Broker)
                return E_OUTOFMEMORY;
            Created = new (std::nothrow) BrokerManager(Broker);
            if (!Created)
            {
                Broker->Release();
                return E_OUTOFMEMORY;
            }
            Status = Created->QueryInterface(Iid, Object);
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

    BrokerManagerFactory AmBrokerFactory;
}

IClassFactory *
AmBrokerManagerClassFactory() noexcept
{
    return &AmBrokerFactory;
}
