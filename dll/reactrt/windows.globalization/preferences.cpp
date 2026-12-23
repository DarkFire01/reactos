/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.System.UserProfile.GlobalizationPreferences
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.globalization.hpp"

namespace
{
    std::wstring
    UserLocaleName(VOID)
    {
        WCHAR Name[LOCALE_NAME_MAX_LENGTH];

        if (GetUserDefaultLocaleName(Name, ARRAYSIZE(Name)) > 1)
            return Name;
        return L"en-US";
    }

    /* The user's calendar as a one item list */
    HRESULT
    UserCalendars(
        _Outptr_ wfc::IVectorView<HSTRING> **Value)
    {
        DWORD Calendar = CAL_GREGORIAN;

        if (!GlLocaleNumber(UserLocaleName(), LOCALE_ICALENDARTYPE, Calendar) || Calendar == 0)
            Calendar = CAL_GREGORIAN;
        return GlCreateStringView({ GlCalendarName(Calendar) }, Value);
    }

    HRESULT
    UserClocks(
        _Outptr_ wfc::IVectorView<HSTRING> **Value)
    {
        bool Hours24 = GlIs24HourPicture(GlLocaleString(UserLocaleName(), LOCALE_STIMEFORMAT));

        return GlCreateStringView({ Hours24 ? L"24HourClock" : L"12HourClock" }, Value);
    }

    HRESULT
    UserCurrencies(
        _Outptr_ wfc::IVectorView<HSTRING> **Value)
    {
        std::wstring Currency = GlLocaleString(UserLocaleName(), LOCALE_SINTLSYMBOL);
        GL_STRINGS Items;

        if (!Currency.empty())
            Items.push_back(std::move(Currency));
        return GlCreateStringView(Items, Value);
    }

    /* LOCALE_IFIRSTDAYOFWEEK counts from Monday, DayOfWeek from Sunday */
    HRESULT
    UserWeekStart(
        _Out_ wg::DayOfWeek *Value)
    {
        DWORD First = 0;

        if (!Value)
            return E_POINTER;
        *Value = wg::DayOfWeek_Monday;
        if (!GlLocaleNumber(UserLocaleName(), LOCALE_IFIRSTDAYOFWEEK, First))
            return HRESULT_FROM_WIN32(GetLastError());
        if (First > 6)
            return E_UNEXPECTED;
        *Value = (wg::DayOfWeek)((First + 1) % 7);
        return S_OK;
    }

    HRESULT
    UserRegion(
        _Out_ HSTRING *Value)
    {
        if (!Value)
            return E_POINTER;
        *Value = nullptr;
        return rt::MakeString(GlUserRegionCode(), Value);
    }

    HRESULT
    UserLanguageView(
        _Outptr_ wfc::IVectorView<HSTRING> **Value)
    {
        return GlCreateStringView(GlUserLanguages(), Value);
    }

    /* Runs Body, turning allocation failures into E_OUTOFMEMORY */
    template <class Body>
    HRESULT
    Guard(
        _In_ void *Out,
        _In_ Body Work) noexcept
    {
        if (!Out)
            return E_POINTER;
        try
        {
            return Work();
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }

    class PreferencesForUser final : public rt::Object<PreferencesForUser, wsu::IGlobalizationPreferencesForUser>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.System.UserProfile.GlobalizationPreferencesForUser"; }

        explicit PreferencesForUser(
            _In_ ABI::Windows::System::IUser *User) noexcept : m_User(User)
        {
        }

        STDMETHODIMP
        get_User(
            _Outptr_ ABI::Windows::System::IUser **Value) override
        {
            return m_User.CopyTo(Value);
        }

        STDMETHODIMP
        get_Calendars(
            _Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            return Guard(Value, [&] { return UserCalendars(Value); });
        }

        STDMETHODIMP
        get_Clocks(
            _Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            return Guard(Value, [&] { return UserClocks(Value); });
        }

        STDMETHODIMP
        get_Currencies(
            _Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            return Guard(Value, [&] { return UserCurrencies(Value); });
        }

        STDMETHODIMP
        get_Languages(
            _Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            return Guard(Value, [&] { return UserLanguageView(Value); });
        }

        STDMETHODIMP
        get_HomeGeographicRegion(
            _Out_ HSTRING *Value) override
        {
            return Guard(Value, [&] { return UserRegion(Value); });
        }

        STDMETHODIMP
        get_WeekStartsOn(
            _Out_ wg::DayOfWeek *Value) override
        {
            return UserWeekStart(Value);
        }

    private:
        rt::ComPtr<ABI::Windows::System::IUser> m_User;
    };

    class PreferencesFactory final
        : public rt::ActivationFactory<PreferencesFactory, wsu::IGlobalizationPreferencesStatics, wsu::IGlobalizationPreferencesStatics2,
                                       wsu::IGlobalizationPreferencesStatics3>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.System.UserProfile.GlobalizationPreferences"; }

        STDMETHODIMP
        get_Calendars(
            _Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            return Guard(Value, [&] { return UserCalendars(Value); });
        }

        STDMETHODIMP
        get_Clocks(
            _Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            return Guard(Value, [&] { return UserClocks(Value); });
        }

        STDMETHODIMP
        get_Currencies(
            _Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            return Guard(Value, [&] { return UserCurrencies(Value); });
        }

        STDMETHODIMP
        get_Languages(
            _Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            return Guard(Value, [&] { return UserLanguageView(Value); });
        }

        STDMETHODIMP
        get_HomeGeographicRegion(
            _Out_ HSTRING *Value) override
        {
            return Guard(Value, [&] { return UserRegion(Value); });
        }

        STDMETHODIMP
        get_WeekStartsOn(
            _Out_ wg::DayOfWeek *Value) override
        {
            return UserWeekStart(Value);
        }

        /* Changing user settings needs the systemManagement capability, which no caller here holds */
        STDMETHODIMP
        TrySetHomeGeographicRegion(
            _In_ HSTRING Region,
            _Out_ boolean *Result) override
        {
            UNREFERENCED_PARAMETER(Region);
            if (!Result)
                return E_POINTER;
            *Result = FALSE;
            return E_ACCESSDENIED;
        }

        STDMETHODIMP
        TrySetLanguages(
            _In_ wfc::IIterable<HSTRING> *LanguageTags,
            _Out_ boolean *Result) override
        {
            UNREFERENCED_PARAMETER(LanguageTags);
            if (!Result)
                return E_POINTER;
            *Result = FALSE;
            return E_ACCESSDENIED;
        }

        STDMETHODIMP
        GetForUser(
            _In_ ABI::Windows::System::IUser *User,
            _Outptr_ wsu::IGlobalizationPreferencesForUser **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (!User)
                return E_INVALIDARG;
            return rt::MakeAs<wsu::IGlobalizationPreferencesForUser>(new (std::nothrow) PreferencesForUser(User), Value);
        }
    };

    /* Partial trust view for app containers: reads only, setters and GetForUser are E_NOTIMPL */
    class PreferencesBrokeredFactory final
        : public rt::ActivationFactory<PreferencesBrokeredFactory, wsu::IGlobalizationPreferencesStatics, wsu::IGlobalizationPreferencesStatics2,
                                       wsu::IGlobalizationPreferencesStatics3>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.System.UserProfile.GlobalizationPreferencesBrokered"; }

        STDMETHODIMP
        GetTrustLevel(
            _Out_ TrustLevel *Level) override
        {
            *Level = PartialTrust;
            return S_OK;
        }

        STDMETHODIMP
        get_Calendars(
            _Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            return Guard(Value, [&] { return UserCalendars(Value); });
        }

        STDMETHODIMP
        get_Clocks(
            _Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            return Guard(Value, [&] { return UserClocks(Value); });
        }

        STDMETHODIMP
        get_Currencies(
            _Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            return Guard(Value, [&] { return UserCurrencies(Value); });
        }

        STDMETHODIMP
        get_Languages(
            _Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            return Guard(Value, [&] { return UserLanguageView(Value); });
        }

        STDMETHODIMP
        get_HomeGeographicRegion(
            _Out_ HSTRING *Value) override
        {
            return Guard(Value, [&] { return UserRegion(Value); });
        }

        STDMETHODIMP
        get_WeekStartsOn(
            _Out_ wg::DayOfWeek *Value) override
        {
            return UserWeekStart(Value);
        }

        STDMETHODIMP
        TrySetHomeGeographicRegion(
            _In_ HSTRING Region,
            _Out_ boolean *Result) override
        {
            UNREFERENCED_PARAMETER(Region);
            UNREFERENCED_PARAMETER(Result);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        TrySetLanguages(
            _In_ wfc::IIterable<HSTRING> *LanguageTags,
            _Out_ boolean *Result) override
        {
            UNREFERENCED_PARAMETER(LanguageTags);
            UNREFERENCED_PARAMETER(Result);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        GetForUser(
            _In_ ABI::Windows::System::IUser *User,
            _Outptr_ wsu::IGlobalizationPreferencesForUser **Value) override
        {
            UNREFERENCED_PARAMETER(User);
            UNREFERENCED_PARAMETER(Value);
            return E_NOTIMPL;
        }
    };
}

HRESULT
GlCreatePreferencesFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<PreferencesFactory>(Factory);
}

HRESULT
GlCreatePreferencesBrokeredFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<PreferencesBrokeredFactory>(Factory);
}
