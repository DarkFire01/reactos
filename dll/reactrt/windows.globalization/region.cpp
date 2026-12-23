/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Globalization.GeographicRegion
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.globalization.hpp"

#include <algorithm>

namespace
{
    const GEOID NoGeo = GEOID_NOT_AVAILABLE;

    std::wstring
    GeoString(
        _In_ GEOID Geo,
        _In_ GEOTYPE Type)
    {
        int Length = GetGeoInfoW(Geo, Type, nullptr, 0, 0);
        std::wstring Value;

        if (Length <= 0)
            return Value;
        Value.resize(Length);
        Length = GetGeoInfoW(Geo, Type, Value.data(), Length, 0);
        if (Length <= 0)
            return std::wstring();
        Value.resize(wcslen(Value.c_str()));
        return Value;
    }

    struct GeoSearch
    {
        std::wstring_view Code;
        GEOTYPE Type;
        GEOID Found;
    };

    GeoSearch *ActiveSearch;
    std::mutex SearchLock;

    BOOL
    CALLBACK
    MatchGeo(
        _In_ GEOID Geo)
    {
        if (GlEqualNoCase(GeoString(Geo, ActiveSearch->Type), ActiveSearch->Code))
        {
            ActiveSearch->Found = Geo;
            return FALSE;
        }
        return TRUE;
    }

    /* The nation or region whose ISO code is Code */
    GEOID
    LookupGeo(
        _In_ std::wstring_view Code)
    {
        GeoSearch Search{ Code, GEO_ISO2, NoGeo };

        if (Code.size() == 3)
        {
            bool Digits = std::all_of(Code.begin(), Code.end(), [](WCHAR Ch) { return Ch >= L'0' && Ch <= L'9'; });
            Search.Type = Digits ? GEO_ISO_UN_NUMBER : GEO_ISO3;
        }
        else if (Code.size() != 2)
        {
            return NoGeo;
        }

        std::lock_guard Guard(SearchLock);
        ActiveSearch = &Search;
        EnumSystemGeoID(GEOCLASS_NATION, 0, MatchGeo);
        if (Search.Found == NoGeo)
            EnumSystemGeoID(GEOCLASS_REGION, 0, MatchGeo);
        ActiveSearch = nullptr;
        return Search.Found;
    }

    /* AA, QM to QZ, XA to XZ and ZZ, their three letter forms, and 9nn */
    bool
    IsPrivateUse(
        _In_ std::wstring_view Code)
    {
        auto Upper = [](WCHAR Ch) { return Ch >= L'A' && Ch <= L'Z'; };
        auto Digit = [](WCHAR Ch) { return Ch >= L'0' && Ch <= L'9'; };
        bool Prefix;

        if (Code.size() != 2 && Code.size() != 3)
            return false;
        Prefix = (Code[0] == L'A' && Code[1] == L'A') ||
                 (Code[0] == L'Q' && Code[1] >= L'M' && Code[1] <= L'Z') ||
                 (Code[0] == L'X' && Upper(Code[1])) ||
                 (Code[0] == L'Z' && Code[1] == L'Z');
        if (Prefix)
            return Code.size() == 2 || Upper(Code[2]);
        return Code.size() == 3 && Code[0] == L'9' && Digit(Code[1]) && Digit(Code[2]);
    }

    bool
    IsOtherCode(
        _In_ std::wstring_view Code)
    {
        return Code == L"OO" || Code == L"OOO" || Code == L"000";
    }

    std::wstring
    TwoLetter(
        _In_ GEOID Geo)
    {
        std::wstring Code = GeoString(Geo, GEO_ISO2);

        return (Code.size() != 2 || Code == L"XX") ? std::wstring(L"ZZ") : Code;
    }

    std::wstring
    ThreeLetter(
        _In_ GEOID Geo)
    {
        std::wstring Code = GeoString(Geo, GEO_ISO3);

        return (Code.size() != 3 || Code == L"XXX") ? std::wstring(L"ZZZ") : Code;
    }

    std::wstring
    ThreeDigit(
        _In_ GEOID Geo)
    {
        std::wstring Code = GeoString(Geo, GEO_ISO_UN_NUMBER);

        while (!Code.empty() && Code.size() < 3)
            Code.insert(Code.begin(), L'0');
        return (Code.size() != 3 || Code == L"000") ? std::wstring(L"999") : Code;
    }

    /* The two letter code, else the three letter one, else the UN number */
    std::wstring
    PreferredCode(
        _In_ GEOID Geo)
    {
        std::wstring Code = TwoLetter(Geo);

        if (Code != L"ZZ")
            return Code;
        Code = ThreeLetter(Geo);
        if (Code != L"ZZZ")
            return Code;
        Code = ThreeDigit(Geo);
        return Code == L"999" ? std::wstring(L"ZZ") : Code;
    }

    struct LocaleSearch
    {
        std::wstring Region;
        std::wstring Found;
    };

    BOOL
    CALLBACK
    MatchLocaleRegion(
        _In_ LPWSTR Name,
        _In_ DWORD Flags,
        _In_ LPARAM Context)
    {
        auto *Search = reinterpret_cast<LocaleSearch *>(Context);

        UNREFERENCED_PARAMETER(Flags);
        if (GlEqualNoCase(GlLocaleString(Name, LOCALE_SISO3166CTRYNAME), Search->Region))
        {
            Search->Found = Name;
            return FALSE;
        }
        return TRUE;
    }

    /* The locale native names come from: the RegionMapping entry, else the first locale of the region */
    std::wstring
    LocaleForRegion(
        _In_ const std::wstring &Region)
    {
        WCHAR Name[LOCALE_NAME_MAX_LENGTH];
        DWORD Size = sizeof(Name);
        LocaleSearch Search{ Region, std::wstring() };

        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"System\\CurrentControlSet\\Control\\Nls\\RegionMapping", Region.c_str(), RRF_RT_REG_SZ,
                         nullptr, Name, &Size) == ERROR_SUCCESS &&
            IsValidLocaleName(Name))
        {
            return Name;
        }
        EnumSystemLocalesEx(MatchLocaleRegion, LOCALE_SPECIFICDATA, (LPARAM)&Search, nullptr);
        return Search.Found;
    }

    struct ChildSearch
    {
        GEOID Parent;
        std::vector<GEOID> Children;
    };

    ChildSearch *ActiveChildren;

    BOOL
    CALLBACK
    CollectChild(
        _In_ GEOID Geo)
    {
        ActiveChildren->Children.push_back(Geo);
        return TRUE;
    }

    VOID
    AddCurrencies(
        _In_ GEOID Geo,
        _Inout_ GL_STRINGS &Items,
        _In_ int Depth)
    {
        std::wstring Code = GeoString(Geo, GEO_CURRENCYCODE);
        ChildSearch Search{ Geo, {} };

        if (!Code.empty() && std::find(Items.begin(), Items.end(), Code) == Items.end())
            Items.push_back(std::move(Code));
        if (Depth > 4)
            return;
        {
            std::lock_guard Guard(SearchLock);
            ActiveChildren = &Search;
            EnumSystemGeoID(GEOCLASS_NATION, Geo, CollectChild);
            EnumSystemGeoID(GEOCLASS_REGION, Geo, CollectChild);
            ActiveChildren = nullptr;
        }
        for (GEOID Child : Search.Children)
        {
            if (Child != Geo)
                AddCurrencies(Child, Items, Depth + 1);
        }
    }

    class GeographicRegion final : public rt::Object<GeographicRegion, wg::IGeographicRegion>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.GeographicRegion"; }

        GeographicRegion(
            _In_ GEOID Geo,
            _In_ std::wstring PrivateCode) noexcept : m_Geo(Geo), m_PrivateCode(std::move(PrivateCode))
        {
        }

        STDMETHODIMP
        get_Code(
            _Out_ HSTRING *Value) override
        {
            return Hand(Value, [&] { return m_Geo == NoGeo ? PrivateTwoLetter() : PreferredCode(m_Geo); });
        }

        STDMETHODIMP
        get_CodeTwoLetter(
            _Out_ HSTRING *Value) override
        {
            return Hand(Value, [&] { return m_Geo == NoGeo ? PrivateTwoLetter() : TwoLetter(m_Geo); });
        }

        STDMETHODIMP
        get_CodeThreeLetter(
            _Out_ HSTRING *Value) override
        {
            return Hand(Value, [&]
            {
                if (m_Geo != NoGeo)
                    return ThreeLetter(m_Geo);
                if (m_PrivateCode.size() == 3 && m_PrivateCode[0] >= L'A' && m_PrivateCode[0] <= L'Z')
                    return m_PrivateCode;
                return std::wstring(IsOtherCode(m_PrivateCode) ? L"OOO" : L"ZZZ");
            });
        }

        STDMETHODIMP
        get_CodeThreeDigit(
            _Out_ HSTRING *Value) override
        {
            return Hand(Value, [&]
            {
                if (m_Geo != NoGeo)
                    return ThreeDigit(m_Geo);
                if (m_PrivateCode.size() == 3 && m_PrivateCode[0] >= L'0' && m_PrivateCode[0] <= L'9')
                    return m_PrivateCode;
                return std::wstring(IsOtherCode(m_PrivateCode) ? L"000" : L"999");
            });
        }

        STDMETHODIMP
        get_DisplayName(
            _Out_ HSTRING *Value) override
        {
            return Hand(Value, [&]
            {
                if (m_Geo == NoGeo)
                    return PrivateTwoLetter();
                std::wstring Name = GeoString(m_Geo, GEO_FRIENDLYNAME);
                return Name.empty() ? PreferredCode(m_Geo) : Name;
            });
        }

        STDMETHODIMP
        get_NativeName(
            _Out_ HSTRING *Value) override
        {
            return Hand(Value, [&]
            {
                if (m_Geo == NoGeo)
                    return PrivateTwoLetter();
                std::wstring Locale = LocaleForRegion(TwoLetter(m_Geo));
                std::wstring Name = Locale.empty() ? std::wstring() : GlLocaleString(Locale, LOCALE_SNATIVECTRYNAME);
                return Name.empty() ? PreferredCode(m_Geo) : Name;
            });
        }

        STDMETHODIMP
        get_CurrenciesInUse(
            _Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            GL_STRINGS Items;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            try
            {
                if (m_Geo != NoGeo)
                    AddCurrencies(m_Geo, Items, 0);
                std::sort(Items.begin(), Items.end());
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return GlCreateStringView(Items, Value);
        }

    private:
        std::wstring
        PrivateTwoLetter() const
        {
            if (m_PrivateCode.size() == 2)
                return m_PrivateCode;
            return IsOtherCode(m_PrivateCode) ? L"OO" : L"ZZ";
        }

        template <class Producer>
        static
        HRESULT
        Hand(
            _Out_ HSTRING *Value,
            _In_ Producer Make) noexcept
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            try
            {
                return rt::MakeString(Make(), Value);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        GEOID m_Geo;
        std::wstring m_PrivateCode;
    };

    class GeographicRegionFactory final
        : public rt::ActivationFactory<GeographicRegionFactory, wg::IGeographicRegionFactory, wg::IGeographicRegionStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.GeographicRegion"; }

        /* The user's home region */
        STDMETHODIMP
        ActivateInstance(
            _Outptr_ IInspectable **Instance) override
        {
            GEOID Geo = GetUserGeoID(GEOCLASS_NATION);

            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;
            return rt::MakeAs<IInspectable>(new (std::nothrow) GeographicRegion(Geo, std::wstring()), Instance);
        }

        STDMETHODIMP
        CreateGeographicRegion(
            _In_ HSTRING GeographicRegionCode,
            _Outptr_ wg::IGeographicRegion **Result) override
        {
            std::wstring_view Code = rt::View(GeographicRegionCode);
            GEOID Geo = NoGeo;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            if (rt::HasEmbeddedNull(GeographicRegionCode))
                return GlOriginate(E_INVALIDARG, L"geographicRegionCode");
            try
            {
                if (IsPrivateUse(Code) || IsOtherCode(Code))
                    return rt::MakeAs<wg::IGeographicRegion>(new (std::nothrow) GeographicRegion(NoGeo, std::wstring(Code)), Result);
                Geo = LookupGeo(Code);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            if (Geo == NoGeo)
                return GlOriginate(E_INVALIDARG, L"geographicRegionCode");
            return rt::MakeAs<wg::IGeographicRegion>(new (std::nothrow) GeographicRegion(Geo, std::wstring()), Result);
        }

        STDMETHODIMP
        IsSupported(
            _In_ HSTRING GeographicRegionCode,
            _Out_ boolean *Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = FALSE;
            if (rt::HasEmbeddedNull(GeographicRegionCode))
                return E_INVALIDARG;
            try
            {
                *Result = GlIsSupportedRegion(rt::View(GeographicRegionCode));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }
    };
}

bool
GlIsSupportedRegion(
    _In_ std::wstring_view Code)
{
    if (IsPrivateUse(Code) || IsOtherCode(Code))
        return true;
    return LookupGeo(Code) != NoGeo;
}

/* The code of the user's home nation, ZZ when it has none */
std::wstring
GlUserRegionCode(VOID)
{
    GEOID Geo = GetUserGeoID(GEOCLASS_NATION);

    if (Geo == NoGeo)
        return L"ZZ";
    return PreferredCode(Geo);
}

GL_STRINGS
GlCurrenciesInUse(
    _In_ std::wstring_view Code)
{
    GL_STRINGS Items;
    GEOID Geo = LookupGeo(Code);

    if (Geo != NoGeo)
        AddCurrencies(Geo, Items, 0);
    std::sort(Items.begin(), Items.end());
    return Items;
}

HRESULT
GlCreateGeographicRegionFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<GeographicRegionFactory>(Factory);
}
