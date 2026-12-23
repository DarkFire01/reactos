/*
 * PROJECT:     ReactOS Windows.Networking.Connectivity
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ConnectionProfile and the objects it hands out
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "connectivity.hpp"
#include "views.hpp"

namespace
{
    /* Bits of a network cost word */
    constexpr DWORD CostUnrestricted = 0x1;
    constexpr DWORD CostFixed = 0x2;
    constexpr DWORD CostVariable = 0x4;
    constexpr DWORD CostOverDataLimit = 0x10000;
    constexpr DWORD CostRoaming = 0x40000;
    constexpr DWORD CostApproachingDataLimit = 0x80000;

    /* The cost word configured for a medium, zero when none is */
    DWORD
    ReadMediaCost(
        _In_ NC_MEDIA Media)
    {
        PCWSTR Name;
        DWORD Value = 0;
        DWORD Size = sizeof(Value);

        switch (Media)
        {
            case NcMediaEthernet:
                Name = L"Ethernet";
                break;
            case NcMediaWlan:
                Name = L"WiFi";
                break;
            case NcMediaMobile:
                Name = L"3G";
                break;
            default:
                return 0;
        }

        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows NT\\CurrentVersion\\NetworkList\\DefaultMediaCost",
                         Name, RRF_RT_REG_DWORD, nullptr, &Value, &Size) != ERROR_SUCCESS)
        {
            return 0;
        }
        return Value;
    }

    wnc::NetworkCostType
    CostTypeOf(
        _In_ DWORD Cost)
    {
        if (Cost & CostVariable)
            return wnc::NetworkCostType_Variable;
        if (Cost & CostFixed)
            return wnc::NetworkCostType_Fixed;
        if (Cost & CostUnrestricted)
            return wnc::NetworkCostType_Unrestricted;
        return wnc::NetworkCostType_Unknown;
    }

    class NcConnectionCost final : public rt::Object<NcConnectionCost, wnc::IConnectionCost, wnc::IConnectionCost2>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return L"Windows.Networking.Connectivity.ConnectionCost"; }

        explicit NcConnectionCost(
            _In_ DWORD Cost) noexcept : m_Cost(Cost)
        {
        }

        STDMETHODIMP
        get_NetworkCostType(
            _Out_ wnc::NetworkCostType *Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_INVALIDARG);
            *Value = CostTypeOf(m_Cost);
            return S_OK;
        }

        STDMETHODIMP
        get_Roaming(
            _Out_ boolean *Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_INVALIDARG);
            *Value = (m_Cost & CostRoaming) != 0;
            return S_OK;
        }

        STDMETHODIMP
        get_OverDataLimit(
            _Out_ boolean *Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_INVALIDARG);
            *Value = (m_Cost & CostOverDataLimit) != 0;
            return S_OK;
        }

        STDMETHODIMP
        get_ApproachingDataLimit(
            _Out_ boolean *Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_INVALIDARG);
            *Value = (m_Cost & CostApproachingDataLimit) != 0;
            return S_OK;
        }

        /* Background restrictions come from the data usage service, which this system lacks */
        STDMETHODIMP
        get_BackgroundDataUsageRestricted(
            _Out_ boolean *Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_INVALIDARG);
            *Value = FALSE;
            return S_OK;
        }

    private:
        const DWORD m_Cost;
    };

    /* Ethernet and WLAN have no data plan, so every value is absent */
    class NcDataPlanStatus final : public rt::Object<NcDataPlanStatus, wnc::IDataPlanStatus>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Networking.Connectivity.DataPlanStatus"; }

        STDMETHODIMP
        get_DataPlanUsage(
            _COM_Outptr_result_maybenull_ wnc::IDataPlanUsage **Value) override
        {
            return Absent(Value);
        }

        STDMETHODIMP
        get_DataLimitInMegabytes(
            _COM_Outptr_result_maybenull_ wf::IReference<UINT32> **Value) override
        {
            return Absent(Value);
        }

        STDMETHODIMP
        get_InboundBitsPerSecond(
            _COM_Outptr_result_maybenull_ wf::IReference<UINT64> **Value) override
        {
            return Absent(Value);
        }

        STDMETHODIMP
        get_OutboundBitsPerSecond(
            _COM_Outptr_result_maybenull_ wf::IReference<UINT64> **Value) override
        {
            return Absent(Value);
        }

        STDMETHODIMP
        get_NextBillingCycle(
            _COM_Outptr_result_maybenull_ wf::IReference<wf::DateTime> **Value) override
        {
            return Absent(Value);
        }

        STDMETHODIMP
        get_MaxTransferSizeInMegabytes(
            _COM_Outptr_result_maybenull_ wf::IReference<UINT32> **Value) override
        {
            return Absent(Value);
        }

    private:
        template <class T>
        static HRESULT
        Absent(
            _COM_Outptr_result_maybenull_ T **Value) noexcept
        {
            if (!Value)
                return NcReportNull(L"value", E_INVALIDARG);
            *Value = nullptr;
            return S_OK;
        }
    };

    class NcSecuritySettings final : public rt::Object<NcSecuritySettings, wnc::INetworkSecuritySettings>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Networking.Connectivity.NetworkSecuritySettings"; }

        NcSecuritySettings(
            _In_ wnc::NetworkAuthenticationType Authentication,
            _In_ wnc::NetworkEncryptionType Encryption) noexcept : m_Authentication(Authentication), m_Encryption(Encryption)
        {
        }

        STDMETHODIMP
        get_NetworkAuthenticationType(
            _Out_ wnc::NetworkAuthenticationType *Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            *Value = m_Authentication;
            return S_OK;
        }

        STDMETHODIMP
        get_NetworkEncryptionType(
            _Out_ wnc::NetworkEncryptionType *Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            *Value = m_Encryption;
            return S_OK;
        }

    private:
        const wnc::NetworkAuthenticationType m_Authentication;
        const wnc::NetworkEncryptionType m_Encryption;
    };

    class NcDataUsage final : public rt::Object<NcDataUsage, wnc::IDataUsage>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Networking.Connectivity.DataUsage"; }

        STDMETHODIMP
        get_BytesSent(
            _Out_ UINT64 *Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_INVALIDARG);
            *Value = m_Sent;
            return S_OK;
        }

        STDMETHODIMP
        get_BytesReceived(
            _Out_ UINT64 *Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_INVALIDARG);
            *Value = m_Received;
            return S_OK;
        }

    private:
        UINT64 m_Sent = 0;
        UINT64 m_Received = 0;
    };

    /* Without a WLAN service the connected SSID cannot be read and comes back empty */
    class NcWlanDetails final : public rt::Object<NcWlanDetails, wnc::IWlanConnectionProfileDetails>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Networking.Connectivity.WlanConnectionProfileDetails"; }

        STDMETHODIMP
        GetConnectedSsid(
            _Out_ HSTRING *Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_POINTER);
            *Value = nullptr;
            return S_OK;
        }
    };

    bool
    IsValidTriState(
        _In_ wnc::TriStates State)
    {
        return State == wnc::TriStates_DoNotCare || State == wnc::TriStates_No || State == wnc::TriStates_Yes;
    }

    HRESULT
    CheckUsageStates(
        _In_ const wnc::NetworkUsageStates &States)
    {
        if (!IsValidTriState(States.Roaming) || !IsValidTriState(States.Shared))
            return E_INVALIDARG;
        return S_OK;
    }

    class NcProfile final : public rt::Object<NcProfile,
                                              wnc::IConnectionProfile,
                                              wnc::IConnectionProfile2,
                                              wnc::IConnectionProfile3,
                                              wnc::IConnectionProfile4,
                                              wnc::IConnectionProfile5,
                                              wnc::IConnectionProfile6>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return L"Windows.Networking.Connectivity.ConnectionProfile"; }

        explicit NcProfile(
            _In_ NcLink Link) noexcept : m_Link(std::move(Link))
        {
        }

        /* IConnectionProfile */

        STDMETHODIMP
        get_ProfileName(
            _Out_ HSTRING *Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_POINTER);
            return rt::MakeString(m_Link.ProfileName, Value);
        }

        /* Read when asked, since a gateway can come or go while the profile is held */
        STDMETHODIMP
        GetNetworkConnectivityLevel(
            _Out_ wnc::NetworkConnectivityLevel *Value) override
        {
            NcLink Current;

            if (!Value)
                return NcReportNull(L"value", E_POINTER);
            *Value = wnc::NetworkConnectivityLevel_None;
            if (FAILED(NcFindLinkByGuid(m_Link.InterfaceGuid, Current)))
                return S_OK;
            *Value = Current.HasGateway ? wnc::NetworkConnectivityLevel_InternetAccess : wnc::NetworkConnectivityLevel_LocalAccess;
            return S_OK;
        }

        STDMETHODIMP
        GetNetworkNames(
            _COM_Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            NcItems<HSTRING> Names;
            HRESULT Status;

            if (!Value)
                return NcReportNull(L"value", E_POINTER);
            *Value = nullptr;
            if (m_Link.Media != NcMediaEthernet && m_Link.Media != NcMediaWlan && m_Link.Media != NcMediaMobile)
                return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

            try
            {
                Names.emplace_back();
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            Status = Names.back().Set(m_Link.ProfileName);
            if (FAILED(Status))
                return Status;
            return NcMakeView<HSTRING>(std::move(Names), Value);
        }

        STDMETHODIMP
        GetConnectionCost(
            _COM_Outptr_ wnc::IConnectionCost **Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_POINTER);
            return rt::MakeAs<wnc::IConnectionCost>(new (std::nothrow) NcConnectionCost(ReadMediaCost(m_Link.Media)), Value);
        }

        STDMETHODIMP
        GetDataPlanStatus(
            _COM_Outptr_ wnc::IDataPlanStatus **Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_POINTER);
            return rt::MakeAs<wnc::IDataPlanStatus>(new (std::nothrow) NcDataPlanStatus(), Value);
        }

        STDMETHODIMP
        get_NetworkAdapter(
            _COM_Outptr_ wnc::INetworkAdapter **Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_POINTER);
            return NcCreateAdapter(m_Link.Index, Value);
        }

        STDMETHODIMP
        GetLocalUsage(
            _In_ wf::DateTime StartTime,
            _In_ wf::DateTime EndTime,
            _COM_Outptr_ wnc::IDataUsage **Value) override
        {
            return GetLocalUsagePerRoamingStates(StartTime, EndTime,
                                                 static_cast<wnc::RoamingStates>(wnc::RoamingStates_NotRoaming | wnc::RoamingStates_Roaming),
                                                 Value);
        }

        /* No usage history is recorded here, so the usage is zero and S_FALSE says nothing was found */
        STDMETHODIMP
        GetLocalUsagePerRoamingStates(
            _In_ wf::DateTime StartTime,
            _In_ wf::DateTime EndTime,
            _In_ wnc::RoamingStates States,
            _COM_Outptr_ wnc::IDataUsage **Value) override
        {
            HRESULT Status;

            UNREFERENCED_PARAMETER(StartTime);
            UNREFERENCED_PARAMETER(EndTime);
            UNREFERENCED_PARAMETER(States);

            if (!Value)
                return NcReportNull(L"value", E_POINTER);
            Status = rt::MakeAs<wnc::IDataUsage>(new (std::nothrow) NcDataUsage(), Value);
            if (FAILED(Status))
                return Status;
            return S_FALSE;
        }

        STDMETHODIMP
        get_NetworkSecuritySettings(
            _COM_Outptr_ wnc::INetworkSecuritySettings **Value) override
        {
            const bool Wired = m_Link.Media == NcMediaEthernet;

            if (!Value)
                return NcReportNull(L"value", E_POINTER);
            return rt::MakeAs<wnc::INetworkSecuritySettings>(
                new (std::nothrow) NcSecuritySettings(Wired ? wnc::NetworkAuthenticationType_None : wnc::NetworkAuthenticationType_Unknown,
                                                      Wired ? wnc::NetworkEncryptionType_None : wnc::NetworkEncryptionType_Unknown),
                Value);
        }

        /* IConnectionProfile2 */

        STDMETHODIMP
        get_IsWwanConnectionProfile(
            _Out_ boolean *Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_POINTER);
            *Value = m_Link.Media == NcMediaMobile;
            return S_OK;
        }

        STDMETHODIMP
        get_IsWlanConnectionProfile(
            _Out_ boolean *Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_POINTER);
            *Value = m_Link.Media == NcMediaWlan;
            return S_OK;
        }

        /* Mobile broadband details need the WWAN service, which this system lacks */
        STDMETHODIMP
        get_WwanConnectionProfileDetails(
            _COM_Outptr_result_maybenull_ wnc::IWwanConnectionProfileDetails **Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_POINTER);
            *Value = nullptr;
            return S_OK;
        }

        STDMETHODIMP
        get_WlanConnectionProfileDetails(
            _COM_Outptr_result_maybenull_ wnc::IWlanConnectionProfileDetails **Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_POINTER);
            *Value = nullptr;
            if (m_Link.Media != NcMediaWlan)
                return S_OK;
            return rt::MakeAs<wnc::IWlanConnectionProfileDetails>(new (std::nothrow) NcWlanDetails(), Value);
        }

        STDMETHODIMP
        get_ServiceProviderGuid(
            _COM_Outptr_result_maybenull_ wf::IReference<GUID> **Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_POINTER);
            *Value = nullptr;
            return S_OK;
        }

        STDMETHODIMP
        GetSignalBars(
            _COM_Outptr_result_maybenull_ wf::IReference<BYTE> **Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_POINTER);
            *Value = nullptr;
            return S_OK;
        }

        STDMETHODIMP
        GetDomainConnectivityLevel(
            _Out_ wnc::DomainConnectivityLevel *Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_POINTER);
            *Value = wnc::DomainConnectivityLevel_None;
            return S_OK;
        }

        STDMETHODIMP
        GetNetworkUsageAsync(
            _In_ wf::DateTime StartTime,
            _In_ wf::DateTime EndTime,
            _In_ wnc::DataUsageGranularity Granularity,
            _In_ wnc::NetworkUsageStates States,
            _COM_Outptr_ wf::IAsyncOperation<wfc::IVectorView<wnc::NetworkUsage *> *> **Value) override
        {
            HRESULT Status;

            UNREFERENCED_PARAMETER(StartTime);
            UNREFERENCED_PARAMETER(EndTime);
            UNREFERENCED_PARAMETER(Granularity);

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            Status = CheckUsageStates(States);
            if (FAILED(Status))
                return Status;
            return NcCompletedEmptyList<wnc::NetworkUsage *>(Value);
        }

        STDMETHODIMP
        GetConnectivityIntervalsAsync(
            _In_ wf::DateTime StartTime,
            _In_ wf::DateTime EndTime,
            _In_ wnc::NetworkUsageStates States,
            _COM_Outptr_ wf::IAsyncOperation<wfc::IVectorView<wnc::ConnectivityInterval *> *> **Value) override
        {
            HRESULT Status;

            UNREFERENCED_PARAMETER(StartTime);
            UNREFERENCED_PARAMETER(EndTime);

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            Status = CheckUsageStates(States);
            if (FAILED(Status))
                return Status;
            return NcCompletedEmptyList<wnc::ConnectivityInterval *>(Value);
        }

        /* IConnectionProfile3 */

        STDMETHODIMP
        GetAttributedNetworkUsageAsync(
            _In_ wf::DateTime StartTime,
            _In_ wf::DateTime EndTime,
            _In_ wnc::NetworkUsageStates States,
            _COM_Outptr_ wf::IAsyncOperation<wfc::IVectorView<wnc::AttributedNetworkUsage *> *> **Value) override
        {
            HRESULT Status;

            UNREFERENCED_PARAMETER(StartTime);
            UNREFERENCED_PARAMETER(EndTime);

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            Status = CheckUsageStates(States);
            if (FAILED(Status))
                return Status;
            return NcCompletedEmptyList<wnc::AttributedNetworkUsage *>(Value);
        }

        /* IConnectionProfile4 */

        STDMETHODIMP
        GetProviderNetworkUsageAsync(
            _In_ wf::DateTime StartTime,
            _In_ wf::DateTime EndTime,
            _In_ wnc::NetworkUsageStates States,
            _COM_Outptr_ wf::IAsyncOperation<wfc::IVectorView<wnc::ProviderNetworkUsage *> *> **Value) override
        {
            HRESULT Status;

            UNREFERENCED_PARAMETER(StartTime);
            UNREFERENCED_PARAMETER(EndTime);

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            Status = CheckUsageStates(States);
            if (FAILED(Status))
                return Status;
            return NcCompletedEmptyList<wnc::ProviderNetworkUsage *>(Value);
        }

        /* IConnectionProfile5 */

        /* Only user WLAN profiles can be deleted, and there is no WLAN service to hold any */
        STDMETHODIMP
        get_CanDelete(
            _Out_ boolean *Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_POINTER);
            *Value = FALSE;
            return S_OK;
        }

        STDMETHODIMP
        TryDeleteAsync(
            _COM_Outptr_ wf::IAsyncOperation<wnc::ConnectionProfileDeleteStatus> **Operation) override
        {
            if (!Operation)
                return NcReportNull(L"value", E_POINTER);
            return NcCompletedOperation(wnc::ConnectionProfileDeleteStatus_DeniedBySystem, Operation);
        }

        /* IConnectionProfile6 */

        /* No domain authenticated this network, so only the "none" kind holds */
        STDMETHODIMP
        IsDomainAuthenticatedBy(
            _In_ wnc::DomainAuthenticationKind Kind,
            _Out_ boolean *Result) override
        {
            if (!Result)
                return NcReportNull(L"result", E_POINTER);
            *Result = Kind == wnc::DomainAuthenticationKind_None;
            return S_OK;
        }

    private:
        const NcLink m_Link;
    };

    /* The interface that carries the default route with the lowest metric */
    const NcLink *
    PickInternetLink(
        _In_ const std::vector<NcLink> &Links)
    {
        const NcLink *Best = nullptr;

        for (const NcLink &Link : Links)
        {
            if (!Link.HasGateway)
                continue;
            if (!Best || Link.Metric < Best->Metric)
                Best = &Link;
        }
        return Best;
    }
}

HRESULT
NcCreateProfile(
    _In_ const NcLink &Link,
    _COM_Outptr_ wnc::IConnectionProfile **Profile) noexcept
{
    try
    {
        return rt::MakeAs<wnc::IConnectionProfile>(new (std::nothrow) NcProfile(Link), Profile);
    }
    catch (...)
    {
        if (Profile)
            *Profile = nullptr;
        return E_OUTOFMEMORY;
    }
}

HRESULT
NcCreateProfiles(
    _Out_ std::vector<rt::ComPtr<wnc::IConnectionProfile>> &Profiles) noexcept
{
    std::vector<NcLink> Links;
    HRESULT Status;

    Profiles.clear();
    Status = NcQueryLinks(Links);
    if (FAILED(Status))
        return Status;

    try
    {
        for (const NcLink &Link : Links)
        {
            rt::ComPtr<wnc::IConnectionProfile> Profile;

            Status = NcCreateProfile(Link, Profile.Put());
            if (FAILED(Status))
                return Status;
            Profiles.push_back(std::move(Profile));
        }
    }
    catch (...)
    {
        Profiles.clear();
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

/* Null when no interface reaches past its own network */
HRESULT
NcCreateInternetProfile(
    _COM_Outptr_result_maybenull_ wnc::IConnectionProfile **Profile) noexcept
{
    std::vector<NcLink> Links;
    const NcLink *Internet;
    HRESULT Status;

    *Profile = nullptr;
    Status = NcQueryLinks(Links);
    if (FAILED(Status))
        return Status;
    Internet = PickInternetLink(Links);
    if (!Internet)
        return S_OK;
    return NcCreateProfile(*Internet, Profile);
}

/* Completes with the profile of a connected adapter, or with null when it is not connected */
HRESULT
NcConnectedProfileAsync(
    _In_ REFGUID AdapterId,
    _COM_Outptr_ wf::IAsyncOperation<wnc::ConnectionProfile *> **Operation) noexcept
{
    rt::ComPtr<wnc::IConnectionProfile> Profile;
    NcLink Link;
    HRESULT Status;

    if (!Operation)
        return E_POINTER;
    *Operation = nullptr;

    Status = NcFindLinkByGuid(AdapterId, Link);
    if (SUCCEEDED(Status))
        Status = NcCreateProfile(Link, Profile.Put());
    else if (Status == HRESULT_FROM_WIN32(ERROR_NOT_CONNECTED))
        Status = S_OK;

    if (FAILED(Status))
        return NcFailedOperation(Status, Operation);
    return NcCompletedOperation(Profile.Get(), Operation);
}
