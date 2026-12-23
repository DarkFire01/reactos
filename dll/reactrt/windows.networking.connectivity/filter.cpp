/*
 * PROJECT:     ReactOS Windows.Networking.Connectivity
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ConnectionProfileFilter and the profile search that reads it
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "connectivity.hpp"
#include <optional>

namespace
{
    /* What a getter of a filter value returns while the value was never set */
    const HRESULT ValueNotSet = HRESULT_FROM_WIN32(ERROR_INVALID_STATE);

    /* Every condition a filter can hold; an empty one places no condition */
    struct FilterValues
    {
        std::optional<bool> Connected;
        std::optional<bool> Wwan;
        std::optional<bool> Wlan;
        std::optional<wnc::NetworkCostType> Cost;
        std::optional<GUID> ServiceProvider;
        std::optional<bool> Roaming;
        std::optional<bool> OverDataLimit;
        std::optional<bool> BackgroundRestricted;
        std::optional<GUID> Purpose;
    };

    HRESULT
    ReadOptionalBoolean(
        _In_opt_ IInspectable *Value,
        _Out_ std::optional<bool> &Slot)
    {
        rt::ComPtr<wf::IReference<bool>> Reference;
        boolean Unboxed = FALSE;
        HRESULT Status;

        Slot.reset();
        if (!Value)
            return S_OK;
        Status = Value->QueryInterface(__uuidof(wf::IReference<bool>), Reference.PutVoid());
        if (FAILED(Status))
            return Status;
        Status = Reference->get_Value(&Unboxed);
        if (FAILED(Status))
            return Status;
        Slot = Unboxed != FALSE;
        return S_OK;
    }

    HRESULT
    BoxOptionalBoolean(
        _In_ const std::optional<bool> &Slot,
        _COM_Outptr_result_maybenull_ IInspectable **Value)
    {
        rt::ComPtr<wf::IReference<bool>> Box;
        HRESULT Status;

        if (!Value)
            return E_POINTER;
        *Value = nullptr;
        if (!Slot)
            return S_OK;
        Status = NcBoxBoolean(*Slot, Box.Put());
        if (FAILED(Status))
            return Status;
        *Value = Box.Detach();
        return S_OK;
    }

    HRESULT
    BoxOptionalGuid(
        _In_ const std::optional<GUID> &Slot,
        _COM_Outptr_result_maybenull_ wf::IReference<GUID> **Value)
    {
        if (!Value)
            return E_POINTER;
        *Value = nullptr;
        if (!Slot)
            return S_OK;
        return NcBoxGuid(*Slot, Value);
    }

    class NcFilter final : public rt::Object<NcFilter,
                                             wnc::IConnectionProfileFilter,
                                             wnc::IConnectionProfileFilter2,
                                             wnc::IConnectionProfileFilter3>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return L"Windows.Networking.Connectivity.ConnectionProfileFilter"; }

        /* IConnectionProfileFilter */

        STDMETHODIMP
        put_IsConnected(
            _In_ boolean Value) override
        {
            std::scoped_lock Lock(m_Lock);
            m_Values.Connected = Value != FALSE;
            return S_OK;
        }

        STDMETHODIMP
        get_IsConnected(
            _Out_ boolean *Value) override
        {
            return ReadBoolean(m_Values.Connected, Value);
        }

        STDMETHODIMP
        put_IsWwanConnectionProfile(
            _In_ boolean Value) override
        {
            std::scoped_lock Lock(m_Lock);
            m_Values.Wwan = Value != FALSE;
            return S_OK;
        }

        STDMETHODIMP
        get_IsWwanConnectionProfile(
            _Out_ boolean *Value) override
        {
            return ReadBoolean(m_Values.Wwan, Value);
        }

        STDMETHODIMP
        put_IsWlanConnectionProfile(
            _In_ boolean Value) override
        {
            std::scoped_lock Lock(m_Lock);
            m_Values.Wlan = Value != FALSE;
            return S_OK;
        }

        STDMETHODIMP
        get_IsWlanConnectionProfile(
            _Out_ boolean *Value) override
        {
            return ReadBoolean(m_Values.Wlan, Value);
        }

        STDMETHODIMP
        put_NetworkCostType(
            _In_ wnc::NetworkCostType Value) override
        {
            if (static_cast<UINT32>(Value) > wnc::NetworkCostType_Variable)
                return E_INVALIDARG;
            std::scoped_lock Lock(m_Lock);
            m_Values.Cost = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_NetworkCostType(
            _Out_ wnc::NetworkCostType *Value) override
        {
            std::scoped_lock Lock(m_Lock);
            if (!Value)
                return E_POINTER;
            *Value = wnc::NetworkCostType_Unknown;
            if (!m_Values.Cost)
                return ValueNotSet;
            *Value = *m_Values.Cost;
            return S_OK;
        }

        /* Null clears the condition */
        STDMETHODIMP
        put_ServiceProviderGuid(
            _In_opt_ wf::IReference<GUID> *Value) override
        {
            GUID Unboxed = GUID_NULL;

            std::scoped_lock Lock(m_Lock);
            if (!Value)
            {
                m_Values.ServiceProvider.reset();
                return S_OK;
            }
            const HRESULT Status = Value->get_Value(&Unboxed);
            if (FAILED(Status))
                return Status;
            m_Values.ServiceProvider = Unboxed;
            return S_OK;
        }

        STDMETHODIMP
        get_ServiceProviderGuid(
            _COM_Outptr_result_maybenull_ wf::IReference<GUID> **Value) override
        {
            std::scoped_lock Lock(m_Lock);
            return BoxOptionalGuid(m_Values.ServiceProvider, Value);
        }

        /* IConnectionProfileFilter2 */

        STDMETHODIMP
        put_IsRoaming(
            _In_opt_ IInspectable *Value) override
        {
            std::scoped_lock Lock(m_Lock);
            return ReadOptionalBoolean(Value, m_Values.Roaming);
        }

        STDMETHODIMP
        get_IsRoaming(
            _COM_Outptr_result_maybenull_ IInspectable **Value) override
        {
            std::scoped_lock Lock(m_Lock);
            return BoxOptionalBoolean(m_Values.Roaming, Value);
        }

        STDMETHODIMP
        put_IsOverDataLimit(
            _In_opt_ IInspectable *Value) override
        {
            std::scoped_lock Lock(m_Lock);
            return ReadOptionalBoolean(Value, m_Values.OverDataLimit);
        }

        STDMETHODIMP
        get_IsOverDataLimit(
            _COM_Outptr_result_maybenull_ IInspectable **Value) override
        {
            std::scoped_lock Lock(m_Lock);
            return BoxOptionalBoolean(m_Values.OverDataLimit, Value);
        }

        STDMETHODIMP
        put_IsBackgroundDataUsageRestricted(
            _In_opt_ IInspectable *Value) override
        {
            std::scoped_lock Lock(m_Lock);
            return ReadOptionalBoolean(Value, m_Values.BackgroundRestricted);
        }

        STDMETHODIMP
        get_IsBackgroundDataUsageRestricted(
            _COM_Outptr_result_maybenull_ IInspectable **Value) override
        {
            std::scoped_lock Lock(m_Lock);
            return BoxOptionalBoolean(m_Values.BackgroundRestricted, Value);
        }

        /* The raw form is the connection manager's own filter block, which this system has no use for */
        STDMETHODIMP
        get_RawData(
            _COM_Outptr_ wss::IBuffer **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return E_NOTIMPL;
        }

        /* IConnectionProfileFilter3 */

        /* The condition is dropped before the new value is read, so a bad value leaves none */
        STDMETHODIMP
        put_PurposeGuid(
            _In_ wf::IReference<GUID> *Value) override
        {
            GUID Unboxed = GUID_NULL;

            std::scoped_lock Lock(m_Lock);
            m_Values.Purpose.reset();
            if (!Value)
                return E_POINTER;
            const HRESULT Status = Value->get_Value(&Unboxed);
            if (FAILED(Status))
                return Status;
            m_Values.Purpose = Unboxed;
            return S_OK;
        }

        STDMETHODIMP
        get_PurposeGuid(
            _COM_Outptr_result_maybenull_ wf::IReference<GUID> **Value) override
        {
            std::scoped_lock Lock(m_Lock);
            return BoxOptionalGuid(m_Values.Purpose, Value);
        }

    private:
        HRESULT
        ReadBoolean(
            _In_ const std::optional<bool> &Slot,
            _Out_ boolean *Value)
        {
            std::scoped_lock Lock(m_Lock);
            if (!Value)
                return E_POINTER;
            *Value = FALSE;
            if (!Slot)
                return ValueNotSet;
            *Value = *Slot;
            return S_OK;
        }

        std::mutex m_Lock;
        FilterValues m_Values;
    };

    class NcFilterFactory final : public rt::ActivationFactory<NcFilterFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Networking.Connectivity.ConnectionProfileFilter"; }

        STDMETHODIMP
        ActivateInstance(
            _COM_Outptr_ IInspectable **Instance) override
        {
            return rt::MakeAs<IInspectable>(new (std::nothrow) NcFilter(), Instance);
        }
    };

    /* A getter reporting "not set" leaves the condition empty; any other failure ends the read */
    template <class T, class Getter>
    HRESULT
    ReadCondition(
        _In_ Getter &&Read,
        _Out_ std::optional<T> &Slot)
    {
        T Value{};
        const HRESULT Status = Read(&Value);

        Slot.reset();
        if (Status == ValueNotSet)
            return S_OK;
        if (FAILED(Status))
            return Status;
        Slot = Value;
        return S_OK;
    }

    HRESULT
    ReadBooleanCondition(
        _In_ wnc::IConnectionProfileFilter *Filter,
        _In_ HRESULT (STDMETHODCALLTYPE wnc::IConnectionProfileFilter::*Getter)(boolean *),
        _Out_ std::optional<bool> &Slot)
    {
        std::optional<boolean> Raw;
        const HRESULT Status = ReadCondition<boolean>([&](boolean *Value) { return (Filter->*Getter)(Value); }, Raw);

        Slot.reset();
        if (SUCCEEDED(Status) && Raw)
            Slot = *Raw != FALSE;
        return Status;
    }

    HRESULT
    ReadGuidCondition(
        _In_opt_ wf::IReference<GUID> *Box,
        _Out_ std::optional<GUID> &Slot)
    {
        GUID Value = GUID_NULL;
        HRESULT Status;

        Slot.reset();
        if (!Box)
            return S_OK;
        Status = Box->get_Value(&Value);
        if (FAILED(Status))
            return Status;
        Slot = Value;
        return S_OK;
    }

    /* Reads the conditions through the public interfaces, so a filter from anywhere works */
    HRESULT
    ReadFilter(
        _In_ wnc::IConnectionProfileFilter *Filter,
        _Out_ FilterValues &Values)
    {
        rt::ComPtr<wf::IReference<GUID>> Guid;
        rt::ComPtr<wnc::IConnectionProfileFilter2> Second;
        rt::ComPtr<wnc::IConnectionProfileFilter3> Third;
        HRESULT Status;

        Values = FilterValues();
        Status = ReadBooleanCondition(Filter, &wnc::IConnectionProfileFilter::get_IsConnected, Values.Connected);
        if (FAILED(Status))
            return Status;
        Status = ReadBooleanCondition(Filter, &wnc::IConnectionProfileFilter::get_IsWwanConnectionProfile, Values.Wwan);
        if (FAILED(Status))
            return Status;
        Status = ReadBooleanCondition(Filter, &wnc::IConnectionProfileFilter::get_IsWlanConnectionProfile, Values.Wlan);
        if (FAILED(Status))
            return Status;
        Status = ReadCondition<wnc::NetworkCostType>([&](wnc::NetworkCostType *Value) { return Filter->get_NetworkCostType(Value); },
                                                     Values.Cost);
        if (FAILED(Status))
            return Status;

        Status = Filter->get_ServiceProviderGuid(Guid.Put());
        if (Status != ValueNotSet)
        {
            if (FAILED(Status))
                return Status;
            Status = ReadGuidCondition(Guid.Get(), Values.ServiceProvider);
            if (FAILED(Status))
                return Status;
        }

        if (SUCCEEDED(Filter->QueryInterface(__uuidof(wnc::IConnectionProfileFilter2), Second.PutVoid())))
        {
            rt::ComPtr<IInspectable> Box;

            Status = Second->get_IsRoaming(Box.Put());
            if (SUCCEEDED(Status))
                Status = ReadOptionalBoolean(Box.Get(), Values.Roaming);
            if (FAILED(Status))
                return Status;
            Status = Second->get_IsOverDataLimit(Box.Put());
            if (SUCCEEDED(Status))
                Status = ReadOptionalBoolean(Box.Get(), Values.OverDataLimit);
            if (FAILED(Status))
                return Status;
            Status = Second->get_IsBackgroundDataUsageRestricted(Box.Put());
            if (SUCCEEDED(Status))
                Status = ReadOptionalBoolean(Box.Get(), Values.BackgroundRestricted);
            if (FAILED(Status))
                return Status;
        }

        if (SUCCEEDED(Filter->QueryInterface(__uuidof(wnc::IConnectionProfileFilter3), Third.PutVoid())))
        {
            Status = Third->get_PurposeGuid(Guid.Put());
            if (SUCCEEDED(Status))
                Status = ReadGuidCondition(Guid.Get(), Values.Purpose);
            if (FAILED(Status))
                return Status;
        }
        return S_OK;
    }

    /* Every profile here is connected and has no provider or purpose, so those conditions decide early */
    HRESULT
    ProfileMatches(
        _In_ const FilterValues &Values,
        _In_ wnc::IConnectionProfile *Profile,
        _Out_ bool *Matches)
    {
        rt::ComPtr<wnc::IConnectionProfile2> Second;
        rt::ComPtr<wnc::IConnectionCost> Cost;
        rt::ComPtr<wnc::IConnectionCost2> Cost2;
        HRESULT Status;

        *Matches = false;
        if ((Values.Connected && !*Values.Connected) || Values.ServiceProvider || Values.Purpose)
            return S_OK;

        Status = Profile->QueryInterface(__uuidof(wnc::IConnectionProfile2), Second.PutVoid());
        if (FAILED(Status))
            return Status;
        if (Values.Wwan)
        {
            boolean Wwan = FALSE;
            Status = Second->get_IsWwanConnectionProfile(&Wwan);
            if (FAILED(Status))
                return Status;
            if ((Wwan != FALSE) != *Values.Wwan)
                return S_OK;
        }
        if (Values.Wlan)
        {
            boolean Wlan = FALSE;
            Status = Second->get_IsWlanConnectionProfile(&Wlan);
            if (FAILED(Status))
                return Status;
            if ((Wlan != FALSE) != *Values.Wlan)
                return S_OK;
        }

        Status = Profile->GetConnectionCost(Cost.Put());
        if (FAILED(Status))
            return Status;
        if (Values.Cost)
        {
            wnc::NetworkCostType Type = wnc::NetworkCostType_Unknown;
            Status = Cost->get_NetworkCostType(&Type);
            if (FAILED(Status))
                return Status;
            if (Type != *Values.Cost)
                return S_OK;
        }
        if (Values.Roaming)
        {
            boolean Roaming = FALSE;
            Status = Cost->get_Roaming(&Roaming);
            if (FAILED(Status))
                return Status;
            if ((Roaming != FALSE) != *Values.Roaming)
                return S_OK;
        }
        if (Values.OverDataLimit)
        {
            boolean Over = FALSE;
            Status = Cost->get_OverDataLimit(&Over);
            if (FAILED(Status))
                return Status;
            if ((Over != FALSE) != *Values.OverDataLimit)
                return S_OK;
        }
        if (Values.BackgroundRestricted)
        {
            boolean Restricted = FALSE;
            Status = Cost->QueryInterface(__uuidof(wnc::IConnectionCost2), Cost2.PutVoid());
            if (SUCCEEDED(Status))
                Status = Cost2->get_BackgroundDataUsageRestricted(&Restricted);
            if (FAILED(Status))
                return Status;
            if ((Restricted != FALSE) != *Values.BackgroundRestricted)
                return S_OK;
        }

        *Matches = true;
        return S_OK;
    }
}

HRESULT
NcCreateFilterFactory(
    _COM_Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<NcFilterFactory>(Factory);
}

/* Keeps the profiles that meet every condition the filter holds */
HRESULT
NcMatchFilter(
    _In_ wnc::IConnectionProfileFilter *Filter,
    _Inout_ std::vector<rt::ComPtr<wnc::IConnectionProfile>> &Profiles) noexcept
{
    std::vector<rt::ComPtr<wnc::IConnectionProfile>> Kept;
    FilterValues Values;
    HRESULT Status;

    Status = ReadFilter(Filter, Values);
    if (FAILED(Status))
        return Status;

    try
    {
        for (rt::ComPtr<wnc::IConnectionProfile> &Profile : Profiles)
        {
            bool Matches;

            Status = ProfileMatches(Values, Profile.Get(), &Matches);
            if (FAILED(Status))
                return Status;
            if (Matches)
                Kept.push_back(std::move(Profile));
        }
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    Profiles = std::move(Kept);
    return S_OK;
}
