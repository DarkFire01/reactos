/*
 * PROJECT:     ReactOS Windows.Networking.Connectivity
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NetworkInformation statics and the network status event
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "connectivity.hpp"
#include "views.hpp"

/* From ntdll; the SDK headers here only declare it in the NDK */
extern "C"
NTSYSAPI
BOOLEAN
NTAPI
RtlDllShutdownInProgress(VOID);

namespace
{
    /*
     * One watch serves the whole process, as on Windows. It listens to interface and address changes
     * while anyone is registered and calls the handlers on the thread pool in the multithreaded apartment.
     */
    class StatusWatch
    {
    public:
        HRESULT
        Add(
            _In_ wnc::INetworkStatusChangedEventHandler *Handler,
            _Out_ EventRegistrationToken *Token)
        {
            HRESULT Status;

            Token->value = 0;
            std::scoped_lock Lock(m_Lock);
            if (!m_Active)
            {
                Status = Start();
                if (FAILED(Status))
                    return Status;
            }

            Status = m_Handlers.Add(Handler, Token);
            if (FAILED(Status))
                StopWhenEmpty();
            return Status;
        }

        /* Without a running watch there is nothing to remove from */
        HRESULT
        Remove(
            _In_ EventRegistrationToken Token)
        {
            std::scoped_lock Lock(m_Lock);
            if (!m_Active)
                return E_FAIL;
            m_Handlers.Remove(Token);
            StopWhenEmpty();
            return S_OK;
        }

        bool
        Busy()
        {
            std::scoped_lock Lock(m_Lock);
            return m_Active || m_Stopping;
        }

    private:
        /* Called with the lock held */
        HRESULT
        Start()
        {
            m_InvokeWork = CreateThreadpoolWork(InvokeHandlers, this, nullptr);
            if (!m_InvokeWork)
                return HRESULT_FROM_WIN32(GetLastError());
            m_StopWork = CreateThreadpoolWork(StopIfEmpty, this, nullptr);
            if (!m_StopWork)
            {
                const HRESULT Status = HRESULT_FROM_WIN32(GetLastError());
                CloseThreadpoolWork(m_InvokeWork);
                m_InvokeWork = nullptr;
                return Status;
            }

            /* A stack without change notifications still accepts handlers; they just never fire */
            if (NotifyIpInterfaceChange(AF_UNSPEC, OnInterfaceChange, this, FALSE, &m_InterfaceNotify) != NO_ERROR)
                m_InterfaceNotify = nullptr;
            if (NotifyUnicastIpAddressChange(AF_UNSPEC, OnAddressChange, this, FALSE, &m_AddressNotify) != NO_ERROR)
                m_AddressNotify = nullptr;

            m_Active = true;
            return S_OK;
        }

        /* Called with the lock held; the teardown itself runs on the thread pool */
        void
        StopWhenEmpty()
        {
            if (m_Active && m_StopWork && m_Handlers.Empty() && !RtlDllShutdownInProgress())
                SubmitThreadpoolWork(m_StopWork);
        }

        void
        Changed()
        {
            std::scoped_lock Lock(m_Lock);
            if (m_Active && m_InvokeWork)
                SubmitThreadpoolWork(m_InvokeWork);
        }

        static VOID
        WINAPI
        OnInterfaceChange(
            _In_ PVOID Context,
            _In_opt_ PMIB_IPINTERFACE_ROW Row,
            _In_ MIB_NOTIFICATION_TYPE Type)
        {
            UNREFERENCED_PARAMETER(Row);
            UNREFERENCED_PARAMETER(Type);
            static_cast<StatusWatch *>(Context)->Changed();
        }

        static VOID
        WINAPI
        OnAddressChange(
            _In_ PVOID Context,
            _In_opt_ PMIB_UNICASTIPADDRESS_ROW Row,
            _In_ MIB_NOTIFICATION_TYPE Type)
        {
            UNREFERENCED_PARAMETER(Row);
            UNREFERENCED_PARAMETER(Type);
            static_cast<StatusWatch *>(Context)->Changed();
        }

        static VOID
        CALLBACK
        InvokeHandlers(
            _Inout_ PTP_CALLBACK_INSTANCE Instance,
            _Inout_opt_ PVOID Context,
            _Inout_ PTP_WORK Work)
        {
            StatusWatch *Self = static_cast<StatusWatch *>(Context);
            HRESULT Status;

            UNREFERENCED_PARAMETER(Work);

            CallbackMayRunLong(Instance);
            Status = RoInitialize(RO_INIT_MULTITHREADED);
            Self->m_Handlers.Invoke(static_cast<IInspectable *>(nullptr));
            {
                std::scoped_lock Lock(Self->m_Lock);
                Self->StopWhenEmpty();
            }
            if (SUCCEEDED(Status))
                RoUninitialize();
        }

        /* Handlers may have come back since the stop was queued, in which case the watch stays */
        static VOID
        CALLBACK
        StopIfEmpty(
            _Inout_ PTP_CALLBACK_INSTANCE Instance,
            _Inout_opt_ PVOID Context,
            _Inout_ PTP_WORK Work)
        {
            StatusWatch *Self = static_cast<StatusWatch *>(Context);
            HANDLE InterfaceNotify;
            HANDLE AddressNotify;
            PTP_WORK InvokeWork;

            UNREFERENCED_PARAMETER(Instance);

            {
                std::scoped_lock Lock(Self->m_Lock);
                if (!Self->m_Active || Self->m_StopWork != Work || !Self->m_Handlers.Empty())
                    return;
                InterfaceNotify = std::exchange(Self->m_InterfaceNotify, nullptr);
                AddressNotify = std::exchange(Self->m_AddressNotify, nullptr);
                InvokeWork = std::exchange(Self->m_InvokeWork, nullptr);
                Self->m_StopWork = nullptr;
                Self->m_Active = false;
                Self->m_Stopping = true;
            }

            if (InterfaceNotify)
                CancelMibChangeNotify2(InterfaceNotify);
            if (AddressNotify)
                CancelMibChangeNotify2(AddressNotify);
            WaitForThreadpoolWorkCallbacks(InvokeWork, TRUE);
            CloseThreadpoolWork(InvokeWork);
            CloseThreadpoolWork(Work);

            std::scoped_lock Lock(Self->m_Lock);
            Self->m_Stopping = false;
        }

        std::mutex m_Lock;
        rt::EventSource<wnc::INetworkStatusChangedEventHandler> m_Handlers{ rt::EventWrap::Auto };
        bool m_Active = false;
        bool m_Stopping = false;
        PTP_WORK m_InvokeWork = nullptr;
        PTP_WORK m_StopWork = nullptr;
        HANDLE m_InterfaceNotify = nullptr;
        HANDLE m_AddressNotify = nullptr;
    };

    StatusWatch Watch;

    /* No proxy is configured on this system, so every address is reached directly */
    class NcProxyConfiguration final : public rt::Object<NcProxyConfiguration, wnc::IProxyConfiguration>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Networking.Connectivity.ProxyConfiguration"; }

        STDMETHODIMP
        get_ProxyUris(
            _COM_Outptr_ wfc::IVectorView<wf::Uri *> **Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_INVALIDARG);
            return NcMakeView<wf::Uri *>({}, Value);
        }

        STDMETHODIMP
        get_CanConnectDirectly(
            _Out_ boolean *Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_INVALIDARG);
            *Value = TRUE;
            return S_OK;
        }
    };

    class NcNetworkInformation final : public rt::ActivationFactory<NcNetworkInformation,
                                                                    wnc::INetworkInformationStatics,
                                                                    wnc::INetworkInformationStatics2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Networking.Connectivity.NetworkInformation"; }

        /* INetworkInformationStatics */

        STDMETHODIMP
        GetConnectionProfiles(
            _COM_Outptr_ wfc::IVectorView<wnc::ConnectionProfile *> **Value) override
        {
            std::vector<rt::ComPtr<wnc::IConnectionProfile>> Profiles;
            HRESULT Status;

            if (!Value)
                return NcReportNull(L"value", E_POINTER);
            *Value = nullptr;
            Status = NcCreateProfiles(Profiles);
            if (FAILED(Status))
                return Status;
            return NcMakeView<wnc::ConnectionProfile *>(std::move(Profiles), Value);
        }

        /* A failure to read the interfaces reads as having no internet connection */
        STDMETHODIMP
        GetInternetConnectionProfile(
            _COM_Outptr_result_maybenull_ wnc::IConnectionProfile **Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_POINTER);
            *Value = nullptr;
            if (FAILED(NcCreateInternetProfile(Value)))
                *Value = nullptr;
            return S_OK;
        }

        /* LAN identifiers come from LLDP neighbors, which this system does not track */
        STDMETHODIMP
        GetLanIdentifiers(
            _COM_Outptr_ wfc::IVectorView<wnc::LanIdentifier *> **Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_POINTER);
            return NcMakeView<wnc::LanIdentifier *>({}, Value);
        }

        STDMETHODIMP
        GetHostNames(
            _COM_Outptr_ wfc::IVectorView<wn::HostName *> **Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_POINTER);
            return NcCollectHostNames(Value);
        }

        STDMETHODIMP
        GetProxyConfigurationAsync(
            _In_ wf::IUriRuntimeClass *Uri,
            _COM_Outptr_ wf::IAsyncOperation<wnc::ProxyConfiguration *> **Value) override
        {
            rt::ComPtr<wnc::IProxyConfiguration> Configuration;
            HRESULT Status;

            if (!Value)
                return NcReportNull(L"value", E_POINTER);
            *Value = nullptr;
            if (!Uri)
                return NcReportNull(L"uri", E_POINTER);

            Status = rt::MakeAs<wnc::IProxyConfiguration>(new (std::nothrow) NcProxyConfiguration(), Configuration.Put());
            if (FAILED(Status))
                return Status;
            return NcCompletedOperation(Configuration.Get(), Value);
        }

        /* The pairs come back in the order given, since there is no address preference table to sort by */
        STDMETHODIMP
        GetSortedEndpointPairs(
            _In_ wfc::IIterable<wn::EndpointPair *> *DestinationList,
            _In_ wn::HostNameSortOptions SortOptions,
            _COM_Outptr_ wfc::IVectorView<wn::EndpointPair *> **Value) override
        {
            rt::ComPtr<wfc::IIterator<wn::EndpointPair *>> Iterator;
            NcItems<wn::EndpointPair *> Pairs;
            boolean HasCurrent = FALSE;
            HRESULT Status;

            UNREFERENCED_PARAMETER(SortOptions);

            if (!Value)
                return NcReportNull(L"value", E_POINTER);
            *Value = nullptr;
            if (!DestinationList)
                return NcReportNull(L"destinationList", E_POINTER);

            Status = DestinationList->First(Iterator.Put());
            if (FAILED(Status))
                return Status;
            Status = Iterator->get_HasCurrent(&HasCurrent);
            while (SUCCEEDED(Status) && HasCurrent)
            {
                rt::ComPtr<wn::IEndpointPair> Pair;

                Status = Iterator->get_Current(Pair.Put());
                if (FAILED(Status))
                    return Status;
                try
                {
                    Pairs.push_back(std::move(Pair));
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
                Status = Iterator->MoveNext(&HasCurrent);
            }
            if (FAILED(Status))
                return Status;
            return NcMakeView<wn::EndpointPair *>(std::move(Pairs), Value);
        }

        STDMETHODIMP
        add_NetworkStatusChanged(
            _In_ wnc::INetworkStatusChangedEventHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            if (!Handler)
                return NcReportNull(L"networkStatusHandler", E_POINTER);
            if (!Token)
                return NcReportNull(L"pEventCookie", E_POINTER);
            return Watch.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_NetworkStatusChanged(
            _In_ EventRegistrationToken Token) override
        {
            return Watch.Remove(Token);
        }

        /* INetworkInformationStatics2 */

        STDMETHODIMP
        FindConnectionProfilesAsync(
            _In_ wnc::IConnectionProfileFilter *Filter,
            _COM_Outptr_ wf::IAsyncOperation<wfc::IVectorView<wnc::ConnectionProfile *> *> **Value) override
        {
            std::vector<rt::ComPtr<wnc::IConnectionProfile>> Profiles;
            rt::ComPtr<wfc::IVectorView<wnc::ConnectionProfile *>> Found;
            HRESULT Status;

            if (!Value)
                return NcReportNull(L"value", E_POINTER);
            *Value = nullptr;
            if (!Filter)
                return NcReportNull(L"profileFilter", E_INVALIDARG);

            Status = NcCreateProfiles(Profiles);
            if (SUCCEEDED(Status))
                Status = NcMatchFilter(Filter, Profiles);
            if (SUCCEEDED(Status))
                Status = NcMakeView<wnc::ConnectionProfile *>(std::move(Profiles), Found.Put());
            if (FAILED(Status))
                return NcFailedOperation(Status, Value);
            return NcCompletedOperation(Found.Get(), Value);
        }
    };
}

HRESULT
NcCreateInformationFactory(
    _COM_Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<NcNetworkInformation>(Factory);
}

/* True while the status watch or its teardown still has thread pool work in this module */
bool
NcStatusWatchActive(VOID) noexcept
{
    return Watch.Busy();
}
