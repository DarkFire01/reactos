/*
 * PROJECT:     ReactOS Text Input Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Text input producer site that CoreWindowSite connects its consumer site to
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "textinput.hpp"

namespace
{
    /* What CoreWindowSite answers for its text input */
    struct __declspec(uuid("d8f989fb-d861-4b69-909b-fdf6e04f36c8")) __declspec(novtable) ICtiTextInputConsumerSite : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE InvokeComponentWindowActivatedEventHandlers(boolean Activated) = 0;
        virtual HRESULT STDMETHODCALLTYPE InvokeNavigationFocusEventHandlers(IInspectable *Args) = 0;
        virtual HRESULT STDMETHODCALLTYPE InvokeFocusDepartingEventHandlers(IInspectable *Args) = 0;
    };

    struct __declspec(uuid("5c03956e-8555-4f3f-8534-e921e1fb3f73")) __declspec(novtable) ICtiTextInputProducerSite : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Connect(ICtiTextInputConsumerSite *Site, UINT32 ViewId) = 0;
        virtual HRESULT STDMETHODCALLTYPE Disconnect() = 0;
    };

    /* Calls the text input host site makes into its owner; the structures are opaque here */
    struct __declspec(uuid("e390bfb7-aceb-417a-916e-cc64d0155cf4")) __declspec(novtable) ICtiTextInputHostSiteOwner : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE OnFocusDeparting(const void *Info) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnComponentWindowActivated(boolean Activated) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnNavigateFocusComplete(const void *Info) = 0;
    };

    struct __declspec(uuid("45d6ab70-88fd-493d-9f8f-4630a444d64f")) __declspec(novtable) ICtiTextInputProducerSiteInternal : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE NavigateFocus(IInspectable *Args) = 0;
        virtual HRESULT STDMETHODCALLTYPE EnableWindow(boolean Enable) = 0;
        virtual HRESULT STDMETHODCALLTYPE DelegateInput(UINT32 ProcessId, UINT32 ViewId, boolean Delegate) = 0;
        virtual HRESULT STDMETHODCALLTYPE ConfigureComponentRightsForHost(INT32 Granted, INT32 Revoked) = 0;
        virtual HRESULT STDMETHODCALLTYPE DepartFocusComplete(GUID Correlation, boolean Moved) = 0;
    };

    /* Navigation focus args hand their raw description to the text input stack through this */
    struct __declspec(uuid("a506a3df-9b2c-4d4b-97d5-cde7c37b1304")) __declspec(novtable) ICtiNavigationFocusData : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetData(UINT32 Size, void *Data) = 0;
    };

    /*
     * The text input host site lives in the text input framework, which this system does not have.
     * Connect stands in for it with a flag, so the connection rules and the calls that need a host
     * site behave as they do once one exists.
     */
    class CtiTextInputProducerSite final : public rt::Object<CtiTextInputProducerSite,
                                                             ICtiTextInputProducerSite,
                                                             ICtiTextInputHostSiteOwner,
                                                             ICtiTextInputProducerSiteInternal>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Core.TextInputProducer"; }

        static std::span<const IID>
        IidList()
        {
            static const IID List[] = {
                __uuidof(ICtiTextInputProducerSite),
                __uuidof(IWeakReferenceSource),
                __uuidof(ICtiTextInputHostSiteOwner),
                __uuidof(ICtiTextInputProducerSiteInternal),
            };
            return List;
        }

        explicit CtiTextInputProducerSite(
            _In_ BOOLEAN ForComponent) noexcept
            : m_ForComponent(ForComponent)
        {
        }

        /* ITextInputProducerSite; one connection at a time, and a failed weak reference keeps the host site */
        STDMETHODIMP
        Connect(
            _In_ ICtiTextInputConsumerSite *Site,
            _In_ UINT32 ViewId) override
        {
            rt::ComPtr<IWeakReferenceSource> Source;

            std::scoped_lock Lock(m_Lock);
            if (m_HostSite || m_ViewId || m_ConsumerSite)
                return E_UNEXPECTED;

            m_HostSite = TRUE;
            m_ViewId = ViewId;
            if (!Site)
                return E_INVALIDARG;

            HRESULT Status = Site->QueryInterface(__uuidof(IWeakReferenceSource), Source.PutVoid());
            if (SUCCEEDED(Status))
                Status = Source->GetWeakReference(m_ConsumerSite.Put());
            return Status;
        }

        STDMETHODIMP
        Disconnect() override
        {
            std::scoped_lock Lock(m_Lock);
            if (!m_HostSite || !m_ViewId || !m_ConsumerSite)
                return E_UNEXPECTED;

            m_HostSite = FALSE;
            m_ViewId = 0;
            m_ConsumerSite.Reset();
            return S_OK;
        }

        /* ITextInputHostSiteOwner */
        STDMETHODIMP
        OnFocusDeparting(
            _In_ const void *Info) override
        {
            rt::ComPtr<ICtiTextInputConsumerSite> Site;

            UNREFERENCED_PARAMETER(Info);
            return ResolveSite(Site);
        }

        STDMETHODIMP
        OnComponentWindowActivated(
            _In_ boolean Activated) override
        {
            rt::ComPtr<ICtiTextInputConsumerSite> Site;

            HRESULT Status = ResolveSite(Site);
            if (FAILED(Status))
                return Status;
            Status = Site->InvokeComponentWindowActivatedEventHandlers(Activated);
            return FAILED(Status) ? Status : S_OK;
        }

        STDMETHODIMP
        OnNavigateFocusComplete(
            _In_ const void *Info) override
        {
            rt::ComPtr<ICtiTextInputConsumerSite> Site;

            UNREFERENCED_PARAMETER(Info);
            return ResolveSite(Site);
        }

        /* ITextInputProducerSiteInternal; without a host site there is nothing to forward to */
        STDMETHODIMP
        NavigateFocus(
            _In_ IInspectable *Args) override
        {
            rt::ComPtr<ICtiNavigationFocusData> Data;
            BYTE Description[56] = {};

            if (!HasHostSite())
                return S_OK;
            HRESULT Status = Args->QueryInterface(__uuidof(ICtiNavigationFocusData), Data.PutVoid());
            if (FAILED(Status))
                return Status;
            return Data->GetData(sizeof(Description), Description);
        }

        STDMETHODIMP
        EnableWindow(
            _In_ boolean Enable) override
        {
            UNREFERENCED_PARAMETER(Enable);
            return S_OK;
        }

        STDMETHODIMP
        DelegateInput(
            _In_ UINT32 ProcessId,
            _In_ UINT32 ViewId,
            _In_ boolean Delegate) override
        {
            UNREFERENCED_PARAMETER(ProcessId);
            UNREFERENCED_PARAMETER(ViewId);
            UNREFERENCED_PARAMETER(Delegate);
            return HasHostSite() ? S_OK : E_FAIL;
        }

        STDMETHODIMP
        ConfigureComponentRightsForHost(
            _In_ INT32 Granted,
            _In_ INT32 Revoked) override
        {
            UNREFERENCED_PARAMETER(Granted);
            UNREFERENCED_PARAMETER(Revoked);
            return S_OK;
        }

        STDMETHODIMP
        DepartFocusComplete(
            _In_ GUID Correlation,
            _In_ boolean Moved) override
        {
            UNREFERENCED_PARAMETER(Correlation);
            UNREFERENCED_PARAMETER(Moved);
            return S_OK;
        }

    private:
        BOOLEAN
        HasHostSite()
        {
            std::scoped_lock Lock(m_Lock);
            return m_HostSite;
        }

        HRESULT
        ResolveSite(
            _Out_ rt::ComPtr<ICtiTextInputConsumerSite> &Site)
        {
            rt::ComPtr<IWeakReference> Reference;

            {
                std::scoped_lock Lock(m_Lock);
                Reference = m_ConsumerSite;
            }
            if (!Reference)
                return E_FAIL;

            const HRESULT Status = Reference->Resolve(__uuidof(ICtiTextInputConsumerSite), reinterpret_cast<IInspectable **>(Site.PutVoid()));
            if (FAILED(Status))
                return Status;
            return Site ? S_OK : E_FAIL;
        }

        std::mutex m_Lock;
        BOOLEAN m_ForComponent;
        BOOLEAN m_HostSite = FALSE;
        UINT32 m_ViewId = 0;
        rt::ComPtr<IWeakReference> m_ConsumerSite;
    };
}

HRESULT
CtiCreateTextInputProducerSite(
    _In_ BOOLEAN ForComponent,
    _Outptr_ IUnknown **Site)
{
    *Site = nullptr;

    rt::ComPtr<CtiTextInputProducerSite> Created = rt::Make<CtiTextInputProducerSite>(ForComponent);
    if (!Created)
        return E_OUTOFMEMORY;
    *Site = static_cast<ICtiTextInputProducerSite *>(Created.Detach());
    return S_OK;
}
