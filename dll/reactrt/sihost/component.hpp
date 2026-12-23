/*
 * PROJECT:     ReactOS Shell Infrastructure Host
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Base for the service host components built into sihost
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "sihost.hpp"

namespace si
{
    /*
     * A site held directly when it can be called from any apartment, and through the global interface
     * table otherwise.
     */
    class GitSite
    {
    public:
        ~GitSite()
        {
            Set(nullptr, nullptr);
        }

        HRESULT
        Set(
            _In_opt_ IUnknown *Owner,
            _In_opt_ IUnknown *Value) noexcept
        {
            rt::ComPtr<IUnknown> Old;
            DWORD OldCookie;

            if (Value && IsAgile(Owner) && !IsAgile(Value))
            {
                rt::ComPtr<IGlobalInterfaceTable> Table;
                DWORD Cookie = 0;

                HRESULT Status = CoCreateInstance(CLSID_StdGlobalInterfaceTable, nullptr, CLSCTX_INPROC_SERVER, IID_IGlobalInterfaceTable, Table.PutVoid());
                if (SUCCEEDED(Status))
                    Status = Table->RegisterInterfaceInGlobal(Value, IID_IUnknown, &Cookie);
                if (FAILED(Status))
                    return Status;
                {
                    std::unique_lock Lock(m_Lock);
                    OldCookie = std::exchange(m_Cookie, Cookie);
                }
                if (OldCookie)
                    Table->RevokeInterfaceFromGlobal(OldCookie);
                return S_OK;
            }

            {
                std::unique_lock Lock(m_Lock);
                Old = std::exchange(m_Site, rt::ComPtr<IUnknown>(Value));
                OldCookie = Value ? 0 : std::exchange(m_Cookie, 0);
            }
            if (OldCookie)
                RevokeCookie(OldCookie);
            return S_OK;
        }

        HRESULT
        Get(
            _In_ REFIID Iid,
            _Outptr_ void **Result) noexcept
        {
            DWORD Cookie;

            *Result = nullptr;
            {
                std::shared_lock Lock(m_Lock);
                if (m_Site)
                    return m_Site->QueryInterface(Iid, Result);
                Cookie = m_Cookie;
            }
            if (!Cookie)
                return E_FAIL;

            rt::ComPtr<IGlobalInterfaceTable> Table;
            HRESULT Status = CoCreateInstance(CLSID_StdGlobalInterfaceTable, nullptr, CLSCTX_INPROC_SERVER, IID_IGlobalInterfaceTable, Table.PutVoid());
            if (FAILED(Status))
                return Status;
            return Table->GetInterfaceFromGlobal(Cookie, Iid, Result);
        }

    private:
        static bool
        IsAgile(
            _In_opt_ IUnknown *Object) noexcept
        {
            rt::ComPtr<IUnknown> Agile;

            if (!Object)
                return true;
            return SUCCEEDED(Object->QueryInterface(IID_IAgileObject, Agile.PutVoid()));
        }

        static VOID
        RevokeCookie(
            _In_ DWORD Cookie) noexcept
        {
            rt::ComPtr<IGlobalInterfaceTable> Table;

            if (SUCCEEDED(CoCreateInstance(CLSID_StdGlobalInterfaceTable, nullptr, CLSCTX_INPROC_SERVER, IID_IGlobalInterfaceTable, Table.PutVoid())))
                Table->RevokeInterfaceFromGlobal(Cookie);
        }

        std::shared_mutex m_Lock;
        rt::ComPtr<IUnknown> m_Site;
        DWORD m_Cookie = 0;
    };

    /*
     * The service host component lifetime. Derived registers its services in Initialize; they are proffered
     * after OnPublish, answered by OnQueryService first, and revoked newest first before OnShutdown.
     */
    template <class Derived, class... Interfaces>
    class Component : public ish::Object<Derived, IServiceHostComponent, IObjectWithSite, IServiceProvider, Interfaces...>
    {
    public:
        STDMETHODIMP
        PublishServices(
            IServiceProvider *Host,
            IProfferService *Proffer) override
        {
            HRESULT Status = OnPublish(Host, Proffer);
            if (FAILED(Status))
                return Status;

            for (Service &Item : m_Services)
            {
                rt::ComPtr<IServiceProvider> Provider;

                if (Item.Provider)
                    Item.Provider.As(Provider);
                if (!Provider)
                    Provider = static_cast<IServiceProvider *>(this);
                Status = Proffer->ProfferService(Item.Id, Provider.Get(), &Item.Cookie);
                if (FAILED(Status))
                    return Status;
            }
            return S_OK;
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
            while (!m_Services.empty())
            {
                const DWORD Cookie = m_Services.back().Cookie;
                m_Services.back().Provider.Reset();
                Proffer->RevokeService(Cookie);
                m_Services.pop_back();
            }
            return OnShutdown(Proffer);
        }

        STDMETHODIMP
        SetSite(
            IUnknown *Value) override
        {
            return m_Site.Set(this->Identity(), Value);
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

        /* The component's own answer, then its registered services, then the host through the site */
        STDMETHODIMP
        QueryService(
            REFGUID Id,
            REFIID Iid,
            void **Result) override
        {
            rt::ComPtr<IServiceProvider> Host;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;

            HRESULT Status = OnQueryService(Id, Iid, Result);
            if (SUCCEEDED(Status))
                return Status;

            for (const Service &Item : m_Services)
            {
                if (!IsEqualGUID(Item.Id, Id))
                    continue;
                if (Item.Provider)
                    return Item.Provider->QueryInterface(Iid, Result);
                return this->QueryInterface(Iid, Result);
            }

            Status = m_Site.Get(IID_IServiceProvider, Host.PutVoid());
            if (FAILED(Status))
                return E_NOTIMPL;
            return Host->QueryService(Id, Iid, Result);
        }

    protected:
        HRESULT
        AddService(
            _In_ REFGUID Id,
            _In_opt_ IUnknown *Provider = nullptr) noexcept
        {
            try
            {
                m_Services.push_back({ Id, rt::ComPtr<IUnknown>(Provider), 0 });
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        virtual HRESULT
        OnPublish(
            _In_ IServiceProvider *Host,
            _In_ IProfferService *Proffer) noexcept
        {
            UNREFERENCED_PARAMETER(Host);
            UNREFERENCED_PARAMETER(Proffer);
            return S_OK;
        }

        virtual HRESULT
        OnShutdown(
            _In_ IProfferService *Proffer) noexcept
        {
            UNREFERENCED_PARAMETER(Proffer);
            return S_OK;
        }

        virtual HRESULT
        OnQueryService(
            _In_ REFGUID Id,
            _In_ REFIID Iid,
            _Outptr_ void **Result) noexcept
        {
            UNREFERENCED_PARAMETER(Id);
            UNREFERENCED_PARAMETER(Iid);
            *Result = nullptr;
            return E_NOINTERFACE;
        }

    private:
        struct Service
        {
            GUID Id;
            rt::ComPtr<IUnknown> Provider;
            DWORD Cookie;
        };

        std::vector<Service> m_Services;
        GitSite m_Site;
    };
}
