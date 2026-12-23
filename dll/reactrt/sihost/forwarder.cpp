/*
 * PROJECT:     ReactOS Shell Infrastructure Host
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Forwarding of the immersive shell class ids to the shell service host
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "component.hpp"

/*
 * On shells without explorer's immersive shell, this component answers CLSID_ImmersiveShell and the shell
 * broker class ids by passing each call on to the service host. sihost registers it in-process at startup;
 * the desktop component list does not create it.
 */

namespace
{
    /* The slot of the immersive shell broker the forwarder serves */
    struct __declspec(uuid("9767060c-9476-42e2-8f7b-2f10fd13765c")) __declspec(novtable) IImmersiveShellBroker : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetBroker(REFGUID Service, REFIID Iid, void **Broker) = 0;
    };

    class ImmersiveShellForwarder final : public ish::Object<ImmersiveShellForwarder, IServiceProvider>
    {
    public:
        HRESULT
        Initialize() noexcept
        {
            return S_OK;
        }

        STDMETHODIMP
        QueryService(
            REFGUID Service,
            REFIID Iid,
            void **Result) override
        {
            rt::ComPtr<IServiceProvider> Host;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;

            const HRESULT Status = CoCreateInstance(CLSID_ShellServiceHost, nullptr, CLSCTX_LOCAL_SERVER, IID_IServiceProvider, Host.PutVoid());
            if (FAILED(Status))
                return Status;
            return Host->QueryService(Service, Iid, Result);
        }
    };

    class ImmersiveShellBrokerForwarder final : public ish::Object<ImmersiveShellBrokerForwarder, IImmersiveShellBroker>
    {
    public:
        HRESULT
        Initialize() noexcept
        {
            return S_OK;
        }

        STDMETHODIMP
        GetBroker(
            REFGUID Service,
            REFIID Iid,
            void **Broker) override
        {
            rt::ComPtr<IServiceHostBrokerProvider> Provider;

            if (!Broker)
                return E_POINTER;
            *Broker = nullptr;

            const HRESULT Status = CoCreateInstance(CLSID_ShellServiceHostBrokerProvider, nullptr, CLSCTX_LOCAL_SERVER, __uuidof(IServiceHostBrokerProvider),
                                                    Provider.PutVoid());
            if (FAILED(Status))
                return Status;
            return Provider->GetBroker(Service, Iid, Broker);
        }
    };

    ish::ClassFactory ShellForwarderFactory([](REFIID Iid, void **Result) { return ish::CreateInstanceOf<ImmersiveShellForwarder>(Iid, Result); });
    ish::ClassFactory BrokerForwarderFactory([](REFIID Iid, void **Result) { return ish::CreateInstanceOf<ImmersiveShellBrokerForwarder>(Iid, Result); });
    ish::ClassFactory ApiForwarderFactory([](REFIID Iid, void **Result) { return si::CreateApiForwarder(Iid, Result); });

    class ApiForwarder final : public si::Component<ApiForwarder>
    {
    public:
        HRESULT
        Initialize() noexcept
        {
            return S_OK;
        }

    protected:
        HRESULT
        OnPublish(
            _In_ IServiceProvider *Host,
            _In_ IProfferService *Proffer) noexcept override
        {
            UNREFERENCED_PARAMETER(Host);
            UNREFERENCED_PARAMETER(Proffer);

            Revoke();
            HRESULT Status = CoRegisterClassObject(CLSID_ImmersiveShellObject, &ShellForwarderFactory, CLSCTX_LOCAL_SERVER, REGCLS_MULTIPLEUSE, &m_ShellRegistration);
            if (SUCCEEDED(Status))
                Status = CoRegisterClassObject(CLSID_ImmersiveShellBroker, &BrokerForwarderFactory, CLSCTX_LOCAL_SERVER, REGCLS_MULTIPLEUSE, &m_BrokerRegistration);
            if (SUCCEEDED(Status))
                Status = CoRegisterClassObject(CLSID_AgileImmersiveShellBroker, &BrokerForwarderFactory, CLSCTX_LOCAL_SERVER, REGCLS_MULTIPLEUSE, &m_AgileBrokerRegistration);
            return Status;
        }

        HRESULT
        OnShutdown(
            _In_ IProfferService *Proffer) noexcept override
        {
            UNREFERENCED_PARAMETER(Proffer);
            Revoke();
            return S_OK;
        }

    private:
        VOID
        Revoke() noexcept
        {
            for (DWORD *Registration : { &m_ShellRegistration, &m_BrokerRegistration, &m_AgileBrokerRegistration })
            {
                if (*Registration)
                    CoRevokeClassObject(std::exchange(*Registration, 0));
            }
        }

        DWORD m_ShellRegistration = 0;
        DWORD m_BrokerRegistration = 0;
        DWORD m_AgileBrokerRegistration = 0;
    };
}

HRESULT
WINAPI
si::CreateApiForwarder(
    _In_ REFIID Iid,
    _Outptr_ void **Component)
{
    return ish::CreateInstanceOf<ApiForwarder>(Iid, Component);
}

HRESULT
WINAPI
si::RegisterApiForwarder(
    _Out_ DWORD *Cookie)
{
    *Cookie = 0;
    return CoRegisterClassObject(CLSID_ImmersiveShellApiForwarder, &ApiForwarderFactory, CLSCTX_INPROC_SERVER, REGCLS_MULTIPLEUSE, Cookie);
}
