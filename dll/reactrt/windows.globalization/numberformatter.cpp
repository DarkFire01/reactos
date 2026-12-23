/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Globalization.NumberFormatting formatters, rounders and CurrencyAmount
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.globalization.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <stdlib.h>

namespace
{
    const HRESULT ArithmeticOverflow = HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
    const WCHAR NoBreakSpace = 0x00A0;

    enum class FormatKind
    {
        Decimal,
        Percent,
        Permille,
        Currency
    };

    /* Rounds x to an integer with one of the RoundingAlgorithm rules */
    double
    RoundValue(
        _In_ double Value,
        _In_ wgn::RoundingAlgorithm Algorithm)
    {
        double Whole;
        double Fraction = modf(Value, &Whole);

        auto HalfUp = [&]() { return Fraction >= 0.5 ? Whole + 1 : (Fraction < -0.5 ? Whole - 1 : Whole); };
        auto HalfDown = [&]() { return Fraction > 0.5 ? Whole + 1 : (Fraction <= -0.5 ? Whole - 1 : Whole); };

        switch (Algorithm)
        {
            case wgn::RoundingAlgorithm_RoundDown:
                return floor(Value);
            case wgn::RoundingAlgorithm_RoundUp:
                return ceil(Value);
            case wgn::RoundingAlgorithm_RoundTowardsZero:
                return Value < 0 ? ceil(Value) : floor(Value);
            case wgn::RoundingAlgorithm_RoundAwayFromZero:
                return Value < 0 ? floor(Value) : ceil(Value);
            case wgn::RoundingAlgorithm_RoundHalfDown:
                return HalfDown();
            case wgn::RoundingAlgorithm_RoundHalfTowardsZero:
                return Value >= 0 ? HalfDown() : HalfUp();
            case wgn::RoundingAlgorithm_RoundHalfAwayFromZero:
                return Value < 0 ? HalfDown() : HalfUp();
            case wgn::RoundingAlgorithm_RoundHalfToEven:
            case wgn::RoundingAlgorithm_RoundHalfToOdd:
            {
                bool Even = fmod(Whole, 2.0) == 0.0;
                bool KeepWhole = (Algorithm == wgn::RoundingAlgorithm_RoundHalfToEven) ? Even : !Even;

                if (fabs(Fraction) != 0.5)
                    return HalfUp();
                if (KeepWhole)
                    return Whole;
                return Value < 0 ? Whole - 1 : Whole + 1;
            }
            default:
                return HalfUp();
        }
    }

    bool
    IsAlgorithm(
        _In_ wgn::RoundingAlgorithm Algorithm)
    {
        return Algorithm >= wgn::RoundingAlgorithm_RoundDown && Algorithm <= wgn::RoundingAlgorithm_RoundHalfToOdd;
    }

    /* Rounds an integer to a multiple of Step in the integer's own type */
    template <class T>
    HRESULT
    RoundToStep(
        _In_ T Value,
        _In_ double Step,
        _In_ wgn::RoundingAlgorithm Algorithm,
        _Out_ T &Result)
    {
        constexpr T Lowest = std::numeric_limits<T>::min();
        constexpr T Highest = std::numeric_limits<T>::max();
        T Multiple;
        T Remainder;
        T Base;
        double Direction;

        Result = 0;
        if (Step > (double)Highest)
            return RoundValue((double)Value / Step, Algorithm) != 0 ? ArithmeticOverflow : S_OK;

        Multiple = Step >= 1 ? (T)Step : 1;
        Remainder = Value % Multiple;
        Base = Value - Remainder;
        Direction = RoundValue(std::clamp((double)Remainder / (double)Multiple, -0.9, 0.9), Algorithm);
        if (Direction > 0)
        {
            if (Base > Highest - Multiple)
                return ArithmeticOverflow;
            Result = Base + Multiple;
        }
        else if (Direction < 0)
        {
            if (Base < Lowest + Multiple)
                return ArithmeticOverflow;
            Result = Base - Multiple;
        }
        else
        {
            Result = Base;
        }
        return S_OK;
    }

    /* Increments of 1e-10 and up must be whole numbers or the reciprocal of one */
    bool
    IsValidIncrement(
        _In_ double Value)
    {
        static const double Tiny[] = { 1e-11, 1e-12, 1e-13, 1e-14, 1e-15, 1e-16, 1e-17, 1e-18, 1e-19, 1e-20 };

        if (!std::isfinite(Value))
            return false;
        if (Value < 1e-10)
            return std::find(std::begin(Tiny), std::end(Tiny), Value) != std::end(Tiny);
        if (Value >= 1)
            return Value == floor(Value);
        if (Value == 1e-10)
            return true;

        double Ulp = nextafter(Value, 2.0) - Value;
        double Count = floor(1.0 / Value + 0.5);
        for (double Candidate = Count - 1; Candidate <= Count + 1; Candidate++)
        {
            if (Candidate >= 1 && Candidate <= 1e10 && fabs(1.0 / Candidate - Value) <= 6 * Ulp)
                return true;
        }
        return false;
    }

    template <class Derived, class... Extra>
    class RounderBase : public rt::Object<Derived, wgn::INumberRounder, Extra...>
    {
    public:
        STDMETHODIMP
        RoundInt32(
            _In_ INT32 Value,
            _Out_ INT32 *Result) override
        {
            return RoundWhole(Value, 11, Result);
        }

        STDMETHODIMP
        RoundUInt32(
            _In_ UINT32 Value,
            _Out_ UINT32 *Result) override
        {
            return RoundWhole(Value, 11, Result);
        }

        STDMETHODIMP
        RoundInt64(
            _In_ INT64 Value,
            _Out_ INT64 *Result) override
        {
            return RoundWhole(Value, 20, Result);
        }

        STDMETHODIMP
        RoundUInt64(
            _In_ UINT64 Value,
            _Out_ UINT64 *Result) override
        {
            return RoundWhole(Value, 21, Result);
        }

        STDMETHODIMP
        RoundSingle(
            _In_ FLOAT Value,
            _Out_ FLOAT *Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = (FLOAT)static_cast<Derived *>(this)->RoundReal(Value, 8);
            return S_OK;
        }

        STDMETHODIMP
        RoundDouble(
            _In_ DOUBLE Value,
            _Out_ DOUBLE *Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = static_cast<Derived *>(this)->RoundReal(Value, 17);
            return S_OK;
        }

        STDMETHODIMP
        get_RoundingAlgorithm(
            _Out_ wgn::RoundingAlgorithm *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Algorithm;
            return S_OK;
        }

        STDMETHODIMP
        put_RoundingAlgorithm(
            _In_ wgn::RoundingAlgorithm Value) override
        {
            if (!IsAlgorithm(Value))
                return GlOriginate(E_INVALIDARG, L"value");
            m_Algorithm = Value;
            return S_OK;
        }

    protected:
        template <class T>
        HRESULT
        RoundWhole(
            _In_ T Value,
            _In_ int Limit,
            _Out_ T *Result)
        {
            HRESULT Status;

            if (!Result)
                return E_POINTER;
            Status = static_cast<Derived *>(this)->RoundInteger(Value, Limit, *Result);
            if (FAILED(Status))
                *Result = 0;
            return Status;
        }

        wgn::RoundingAlgorithm m_Algorithm = wgn::RoundingAlgorithm_RoundHalfUp;
    };

    class IncrementRounder final : public RounderBase<IncrementRounder, wgn::IIncrementNumberRounder>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.NumberFormatting.IncrementNumberRounder"; }

        template <class T>
        HRESULT
        RoundInteger(
            _In_ T Value,
            _In_ int Limit,
            _Out_ T &Result)
        {
            UNREFERENCED_PARAMETER(Limit);
            return RoundToStep(Value, m_Increment, m_Algorithm, Result);
        }

        double
        RoundReal(
            _In_ double Value,
            _In_ int Limit)
        {
            UNREFERENCED_PARAMETER(Limit);
            return RoundValue(Value / m_Increment, m_Algorithm) * m_Increment;
        }

        STDMETHODIMP
        get_Increment(
            _Out_ DOUBLE *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Increment;
            return S_OK;
        }

        STDMETHODIMP
        put_Increment(
            _In_ DOUBLE Value) override
        {
            if (!IsValidIncrement(Value))
                return GlOriginate(E_INVALIDARG, L"value");
            m_Increment = Value;
            return S_OK;
        }

    private:
        double m_Increment = 1.0;
    };

    class SignificantRounder final : public RounderBase<SignificantRounder, wgn::ISignificantDigitsNumberRounder>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.NumberFormatting.SignificantDigitsNumberRounder"; }

        template <class T>
        HRESULT
        RoundInteger(
            _In_ T Value,
            _In_ int Limit,
            _Out_ T &Result)
        {
            int Digits = 0;

            Result = Value;
            if (Value == 0 || m_Digits > (UINT32)Limit)
                return S_OK;
            for (T Rest = Value; Rest != 0; Rest /= 10)
                Digits++;
            if ((UINT32)Digits <= m_Digits)
                return S_OK;
            return RoundToStep(Value, pow(10.0, Digits - (int)m_Digits), m_Algorithm, Result);
        }

        double
        RoundReal(
            _In_ double Value,
            _In_ int Limit)
        {
            double Exponent;
            int Shift;

            if (Value == 0 || !std::isfinite(Value) || m_Digits > (UINT32)Limit)
                return Value;
            Exponent = floor(log10(fabs(Value)));
            if (Exponent + 1 >= 0)
                Exponent += 1;
            Shift = (int)m_Digits - (int)Exponent;
            if (Shift > 308)
                return RoundValue(Value * pow(10.0, 308) * pow(10.0, Shift - 308), m_Algorithm) / pow(10.0, 308) / pow(10.0, Shift - 308);
            return RoundValue(Value * pow(10.0, Shift), m_Algorithm) / pow(10.0, Shift);
        }

        STDMETHODIMP
        get_SignificantDigits(
            _Out_ UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Digits;
            return S_OK;
        }

        STDMETHODIMP
        put_SignificantDigits(
            _In_ UINT32 Value) override
        {
            if (Value == 0)
                return GlOriginate(E_INVALIDARG, L"value");
            m_Digits = Value;
            return S_OK;
        }

    private:
        UINT32 m_Digits = 1;
    };

    struct CURRENCY_DATA
    {
        std::wstring Symbol;
        DWORD Digits = 2;
    };

    std::mutex CurrencyLock;
    std::map<std::wstring, CURRENCY_DATA> *CurrencyTable;

    BOOL
    CALLBACK
    CollectCurrency(
        _In_ LPWSTR Name,
        _In_ DWORD Flags,
        _In_ LPARAM Context)
    {
        auto *Table = reinterpret_cast<std::map<std::wstring, CURRENCY_DATA> *>(Context);
        std::wstring Code = GlLocaleString(Name, LOCALE_SINTLSYMBOL);
        DWORD Digits = 2;

        UNREFERENCED_PARAMETER(Flags);
        if (Code.size() != 3 || Table->count(Code))
            return TRUE;
        GlLocaleNumber(Name, LOCALE_ICURRDIGITS, Digits);
        (*Table)[Code] = CURRENCY_DATA{ GlLocaleString(Name, LOCALE_SCURRENCY), Digits };
        return TRUE;
    }

    /* The symbol and minor units of an ISO 4217 code, from the first locale that uses it */
    CURRENCY_DATA
    CurrencyData(
        _In_ const std::wstring &Code)
    {
        std::lock_guard Guard(CurrencyLock);

        if (!CurrencyTable)
        {
            auto *Table = new std::map<std::wstring, CURRENCY_DATA>();
            EnumSystemLocalesEx(CollectCurrency, LOCALE_SPECIFICDATA, (LPARAM)Table, nullptr);
            CurrencyTable = Table;
        }
        auto Found = CurrencyTable->find(Code);
        if (Found == CurrencyTable->end())
            return CURRENCY_DATA{ Code, 2 };
        return Found->second;
    }

    /* The symbol a locale writes a currency with */
    std::wstring
    CurrencySymbol(
        _In_ const std::wstring &Nls,
        _In_ const std::wstring &Code)
    {
        if (GlLocaleString(Nls, LOCALE_SINTLSYMBOL) == Code)
            return GlLocaleString(Nls, LOCALE_SCURRENCY);
        return CurrencyData(Code).Symbol;
    }

    bool
    IsCurrencyCode(
        _In_ std::wstring_view Code)
    {
        return Code.size() == 3 && std::all_of(Code.begin(), Code.end(), [](WCHAR Ch) { return Ch >= L'A' && Ch <= L'Z'; });
    }

    struct AFFIX
    {
        std::wstring Before;
        std::wstring After;
    };

    /* Splits a pattern such as "N#_P" around '#', expanding N, P, $, C and _ */
    AFFIX
    ExpandAffix(
        _In_ std::wstring_view Pattern,
        _In_ const std::wstring &Negative,
        _In_ const std::wstring &Sign)
    {
        AFFIX Affix;
        std::wstring *Side = &Affix.Before;

        for (WCHAR Ch : Pattern)
        {
            switch (Ch)
            {
                case L'#': Side = &Affix.After; break;
                case L'N': *Side += Negative; break;
                case L'S': *Side += Sign; break;
                case L'_': *Side += NoBreakSpace; break;
                default: *Side += Ch; break;
            }
        }
        return Affix;
    }

    PCWSTR
    PickPattern(
        _In_ const PCWSTR *Table,
        _In_ size_t Count,
        _In_ DWORD Index)
    {
        return Table[Index < Count ? Index : 0];
    }

    bool
    SameSpacing(
        _In_ std::wstring_view Left,
        _In_ std::wstring_view Right)
    {
        auto Fold = [](WCHAR Ch) { return Ch == NoBreakSpace ? L' ' : Ch; };

        if (Left.size() != Right.size())
            return false;
        for (size_t Index = 0; Index < Left.size(); Index++)
        {
            if (Fold(Left[Index]) != Fold(Right[Index]))
                return false;
        }
        return true;
    }

    /**
     * @brief
     * The state and algorithms shared by the four formatters. The numbers are built
     * here rather than by GetNumberFormatEx, as Windows does.
     */
    template <class Derived, class... Extra>
    class FormatterBase : public rt::Object<Derived, wgn::INumberFormatterOptions, wgn::INumberFormatter, wgn::INumberFormatter2,
                                           wgn::INumberParser, wgn::ISignificantDigitsOption, wgn::INumberRounderOption,
                                           wgn::ISignedZeroOption, Extra...>
    {
    public:
        HRESULT
        Initialize(
            _In_ GL_STRINGS Languages,
            _In_ std::wstring Region)
        {
            m_Languages = std::move(Languages);
            m_Region = std::move(Region);
            HRESULT Status = GlBestLocale(m_Languages, m_Locale);
            if (FAILED(Status))
                return Status;
            return LoadLocale();
        }

        /* INumberFormatterOptions */
        STDMETHODIMP
        get_Languages(
            _Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            return GlCreateStringView(m_Languages, Value);
        }

        STDMETHODIMP
        get_GeographicRegion(
            _Out_ HSTRING *Value) override
        {
            return rt::MakeString(m_Region, Value);
        }

        STDMETHODIMP
        get_IntegerDigits(
            _Out_ INT32 *Value) override
        {
            return Read(Value, m_IntegerDigits);
        }

        STDMETHODIMP
        put_IntegerDigits(
            _In_ INT32 Value) override
        {
            return WriteCount(m_IntegerDigits, Value);
        }

        STDMETHODIMP
        get_FractionDigits(
            _Out_ INT32 *Value) override
        {
            return Read(Value, m_FractionDigits);
        }

        STDMETHODIMP
        put_FractionDigits(
            _In_ INT32 Value) override
        {
            return WriteCount(m_FractionDigits, Value);
        }

        STDMETHODIMP
        get_IsGrouped(
            _Out_ boolean *Value) override
        {
            return Read(Value, (boolean)m_Grouped);
        }

        STDMETHODIMP
        put_IsGrouped(
            _In_ boolean Value) override
        {
            m_Grouped = Value != FALSE;
            return S_OK;
        }

        STDMETHODIMP
        get_IsDecimalPointAlwaysDisplayed(
            _Out_ boolean *Value) override
        {
            return Read(Value, (boolean)m_PointAlways);
        }

        STDMETHODIMP
        put_IsDecimalPointAlwaysDisplayed(
            _In_ boolean Value) override
        {
            m_PointAlways = Value != FALSE;
            return S_OK;
        }

        STDMETHODIMP
        get_NumeralSystem(
            _Out_ HSTRING *Value) override
        {
            return Produce(Value, [&] { return GlNumeralName(m_Digits); });
        }

        STDMETHODIMP
        put_NumeralSystem(
            _In_ HSTRING Value) override
        {
            try
            {
                return SetNumerals(rt::View(Value));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        get_ResolvedLanguage(
            _Out_ HSTRING *Value) override
        {
            return Produce(Value, [&] { return GlResolvedLanguage(m_Locale, (CALID)-1, GlNumeralName(m_Digits)); });
        }

        STDMETHODIMP
        get_ResolvedGeographicRegion(
            _Out_ HSTRING *Value) override
        {
            return rt::MakeString(static_cast<Derived *>(this)->Kind() == FormatKind::Currency ? std::wstring_view(m_Region) : L"ZZ", Value);
        }

        /* INumberFormatter and INumberFormatter2 */
        STDMETHODIMP
        FormatInt(
            _In_ INT64 Value,
            _Out_ HSTRING *Result) override
        {
            return Produce(Result, [&] { return FormatInteger(Value < 0, Value < 0 ? 0 - (UINT64)Value : (UINT64)Value, true); });
        }

        STDMETHODIMP
        FormatUInt(
            _In_ UINT64 Value,
            _Out_ HSTRING *Result) override
        {
            return Produce(Result, [&] { return FormatInteger(false, Value, false); });
        }

        STDMETHODIMP
        FormatDouble(
            _In_ DOUBLE Value,
            _Out_ HSTRING *Result) override
        {
            return Produce(Result, [&] { return FormatReal(Value); });
        }

        /* INumberParser */
        STDMETHODIMP
        ParseInt(
            _In_ HSTRING Text,
            _Outptr_result_maybenull_ wf::IReference<INT64> **Result) override
        {
            PARSED Parsed;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            try
            {
                if (!Parse(rt::View(Text), true, true, Parsed))
                    return S_OK;
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            if (Parsed.Negative)
            {
                if (Parsed.Whole > (UINT64)INT64_MAX + 1)
                    return S_OK;
                return BoxInt64((INT64)(0 - Parsed.Whole), Result);
            }
            if (Parsed.Whole > (UINT64)INT64_MAX)
                return S_OK;
            return BoxInt64((INT64)Parsed.Whole, Result);
        }

        STDMETHODIMP
        ParseUInt(
            _In_ HSTRING Text,
            _Outptr_result_maybenull_ wf::IReference<UINT64> **Result) override
        {
            PARSED Parsed;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            try
            {
                if (!Parse(rt::View(Text), true, false, Parsed))
                    return S_OK;
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return BoxUInt64(Parsed.Whole, Result);
        }

        STDMETHODIMP
        ParseDouble(
            _In_ HSTRING Text,
            _Outptr_result_maybenull_ wf::IReference<DOUBLE> **Result) override
        {
            std::wstring_view Input = rt::View(Text);
            PARSED Parsed;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            try
            {
                if (Input == m_NaN)
                    return BoxDouble(NAN, Result);
                if (Input == m_PositiveInfinity)
                    return BoxDouble(INFINITY, Result);
                if (Input == m_NegativeInfinity)
                    return BoxDouble(-INFINITY, Result);
                if (!Parse(Input, false, true, Parsed))
                    return S_OK;
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            if (!std::isfinite(Parsed.Real))
                return S_OK;
            return BoxDouble(Parsed.Negative ? -Parsed.Real : Parsed.Real, Result);
        }

        /* ISignificantDigitsOption */
        STDMETHODIMP
        get_SignificantDigits(
            _Out_ INT32 *Value) override
        {
            return Read(Value, m_SignificantDigits);
        }

        STDMETHODIMP
        put_SignificantDigits(
            _In_ INT32 Value) override
        {
            return WriteCount(m_SignificantDigits, Value);
        }

        /* INumberRounderOption */
        STDMETHODIMP
        get_NumberRounder(
            _Outptr_result_maybenull_ wgn::INumberRounder **Value) override
        {
            return m_Rounder.CopyTo(Value);
        }

        STDMETHODIMP
        put_NumberRounder(
            _In_opt_ wgn::INumberRounder *Value) override
        {
            m_Rounder = Value;
            return S_OK;
        }

        /* ISignedZeroOption */
        STDMETHODIMP
        get_IsZeroSigned(
            _Out_ boolean *Value) override
        {
            return Read(Value, (boolean)m_ZeroSigned);
        }

        STDMETHODIMP
        put_IsZeroSigned(
            _In_ boolean Value) override
        {
            m_ZeroSigned = Value != FALSE;
            return S_OK;
        }

    protected:
        struct PARSED
        {
            bool Negative = false;
            bool HasFraction = false;
            UINT64 Whole = 0;
            double Real = 0;
        };

        template <class T>
        static
        HRESULT
        Read(
            _Out_ T *Out,
            _In_ T Value)
        {
            if (!Out)
                return E_POINTER;
            *Out = Value;
            return S_OK;
        }

        static
        HRESULT
        WriteCount(
            _Out_ INT32 &Field,
            _In_ INT32 Value)
        {
            if (Value < 0)
                return GlOriginate(E_INVALIDARG, L"value");
            Field = Value;
            return S_OK;
        }

        template <class Producer>
        static
        HRESULT
        Produce(
            _Out_ HSTRING *Out,
            _In_ Producer Builder) noexcept
        {
            if (!Out)
                return E_POINTER;
            *Out = nullptr;
            try
            {
                return rt::MakeString(Builder(), Out);
            }
            catch (HRESULT Status)
            {
                return Status;
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        static
        HRESULT
        BoxInt64(
            _In_ INT64 Value,
            _Outptr_ wf::IReference<INT64> **Result)
        {
            rt::ComPtr<IInspectable> Boxed;
            rt::ComPtr<wf::IPropertyValueStatics> Statics;
            HRESULT Status = RoGetActivationFactory(rt::StringReference(L"Windows.Foundation.PropertyValue").Get(), __uuidof(wf::IPropertyValueStatics), Statics.PutVoid());

            if (SUCCEEDED(Status))
                Status = Statics->CreateInt64(Value, Boxed.Put());
            if (SUCCEEDED(Status))
                Status = Boxed->QueryInterface(__uuidof(wf::IReference<INT64>), (void **)Result);
            return Status;
        }

        static
        HRESULT
        BoxUInt64(
            _In_ UINT64 Value,
            _Outptr_ wf::IReference<UINT64> **Result)
        {
            rt::ComPtr<IInspectable> Boxed;
            rt::ComPtr<wf::IPropertyValueStatics> Statics;
            HRESULT Status = RoGetActivationFactory(rt::StringReference(L"Windows.Foundation.PropertyValue").Get(), __uuidof(wf::IPropertyValueStatics), Statics.PutVoid());

            if (SUCCEEDED(Status))
                Status = Statics->CreateUInt64(Value, Boxed.Put());
            if (SUCCEEDED(Status))
                Status = Boxed->QueryInterface(__uuidof(wf::IReference<UINT64>), (void **)Result);
            return Status;
        }

        static
        HRESULT
        BoxDouble(
            _In_ double Value,
            _Outptr_ wf::IReference<DOUBLE> **Result)
        {
            rt::ComPtr<IInspectable> Boxed;
            rt::ComPtr<wf::IPropertyValueStatics> Statics;
            HRESULT Status = RoGetActivationFactory(rt::StringReference(L"Windows.Foundation.PropertyValue").Get(), __uuidof(wf::IPropertyValueStatics), Statics.PutVoid());

            if (SUCCEEDED(Status))
                Status = Statics->CreateDouble(Value, Boxed.Put());
            if (SUCCEEDED(Status))
                Status = Boxed->QueryInterface(__uuidof(wf::IReference<DOUBLE>), (void **)Result);
            return Status;
        }

        /* Scale shift: percent multiplies by 100 and per mille by 1000 */
        int
        Shift() const
        {
            switch (static_cast<const Derived *>(this)->Kind())
            {
                case FormatKind::Percent: return 2;
                case FormatKind::Permille: return 3;
                default: return 0;
            }
        }

        bool IsArabic() const { return !m_Digits.empty() && (m_Digits[0] == 0x0660 || m_Digits[0] == 0x06F0); }

        HRESULT
        SetNumerals(
            _In_ std::wstring_view Name)
        {
            std::wstring Digits;

            if (GlNumeralDigits(Name, Digits))
            {
                m_Digits = std::move(Digits);
                return S_OK;
            }
            if (GlEqualNoCase(Name, L"Zzzz"))
            {
                std::wstring Native = GlLocaleString(m_Locale.Nls, LOCALE_SNATIVEDIGITS);
                if ((Native.size() == 10 || Native.size() == 20) && GlNumeralName(Native) == L"Zzzz")
                {
                    m_Digits = std::move(Native);
                    return S_OK;
                }
            }
            return GlOriginate(E_INVALIDARG, L"numeralSystem");
        }

        /* Reads separators, grouping, digit counts, affixes and numerals from the locale */
        HRESULT
        LoadLocale()
        {
            bool Money = static_cast<Derived *>(this)->Kind() == FormatKind::Currency;
            std::wstring Grouping;
            DWORD Value = 0;
            DWORD Accumulated = 0;

            m_GroupSeparator = GlLocaleString(m_Locale.Nls, Money ? LOCALE_SMONTHOUSANDSEP : LOCALE_STHOUSAND);
            m_DecimalSeparator = GlLocaleString(m_Locale.Nls, Money ? LOCALE_SMONDECIMALSEP : LOCALE_SDECIMAL);
            m_NaN = GlLocaleString(m_Locale.Nls, LOCALE_SNAN);
            m_PositiveInfinity = GlLocaleString(m_Locale.Nls, LOCALE_SPOSINFINITY);
            m_NegativeInfinity = GlLocaleString(m_Locale.Nls, LOCALE_SNEGINFINITY);
            BuildAffixes();

            Grouping = GlLocaleString(m_Locale.Nls, Money ? LOCALE_SMONGROUPING : LOCALE_SGROUPING);
            m_Groups.clear();
            for (WCHAR Ch : Grouping)
            {
                if (Ch >= L'0' && Ch <= L'9')
                {
                    Accumulated = Accumulated * 10 + (Ch - L'0');
                }
                else if (Ch == L';')
                {
                    m_Groups.push_back(Accumulated);
                    Accumulated = 0;
                }
                else
                {
                    return E_INVALIDARG;
                }
            }
            if (!Grouping.empty())
                m_Groups.push_back(Accumulated);

            m_IntegerDigits = (GlLocaleNumber(m_Locale.Nls, LOCALE_ILZERO, Value) && Value != 0) ? 1 : 0;
            if (Money)
                m_FractionDigits = (INT32)CurrencyData(m_Currency).Digits;
            else
                m_FractionDigits = GlLocaleNumber(m_Locale.Nls, LOCALE_IDIGITS, Value) ? (INT32)Value : 2;

            std::wstring Requested = GlUnicodeKeyword(m_Locale.Language, L"nu");
            if (Requested.empty() || FAILED(SetNumerals(Requested)))
            {
                DWORD Substitution = 1;
                m_Digits = L"0123456789";
                if (GlLocaleNumber(m_Locale.Nls, LOCALE_IDIGITSUBSTITUTION, Substitution) && (Substitution == 0 || Substitution == 2))
                    m_Digits = GlLocaleString(m_Locale.Nls, LOCALE_SNATIVEDIGITS);
                if (m_Digits.size() != 10 && m_Digits.size() != 20)
                    return E_UNEXPECTED;
            }
            return S_OK;
        }

        VOID
        BuildAffixes()
        {
            static const PCWSTR DecimalNegative[] = { L"(#)", L"N#", L"N_#", L"#N", L"#_N" };
            static const PCWSTR PercentPositive[] = { L"#_S", L"#S", L"S#", L"S_#" };
            static const PCWSTR PercentNegative[] = { L"N#_S", L"N#S", L"NS#", L"SN#", L"S#N", L"#NS", L"#SN", L"NS_#", L"#_SN", L"S_#N", L"S_N#", L"#N_S" };
            static const PCWSTR SymbolPositive[] = { L"S#", L"#S", L"S_#", L"#_S" };
            static const PCWSTR SymbolNegative[] = { L"(S#)", L"NS#", L"SN#", L"S#N", L"(#S)", L"N#S", L"#NS", L"#SN",
                                                     L"N#_S", L"NS_#", L"#_SN", L"S_#N", L"S_N#", L"#N_S", L"(S_#)", L"(#_S)" };
            static const PCWSTR CodeNegative[] = { L"(S_#)", L"S_N#", L"S_N#", L"S_#N", L"(#_S)", L"N#_S", L"#N_S", L"#N_S",
                                                   L"N#_S", L"S_N#", L"#N_S", L"S_#N", L"S_N#", L"#N_S", L"(S_#)", L"(#_S)" };
            std::wstring Negative = GlLocaleString(m_Locale.Nls, LOCALE_SNEGATIVESIGN);
            DWORD Positive = 0;
            DWORD Minus = 1;

            m_Positive = AFFIX();
            m_Negative = AFFIX();
            switch (static_cast<Derived *>(this)->Kind())
            {
                case FormatKind::Decimal:
                    GlLocaleNumber(m_Locale.Nls, LOCALE_INEGNUMBER, Minus);
                    if (Negative.empty() && Minus != 0)
                        m_Negative = AFFIX();
                    else
                        m_Negative = ExpandAffix(PickPattern(DecimalNegative, ARRAYSIZE(DecimalNegative), Minus), Negative, L"");
                    break;

                case FormatKind::Percent:
                case FormatKind::Permille:
                {
                    std::wstring Sign = GlLocaleString(m_Locale.Nls, static_cast<Derived *>(this)->Kind() == FormatKind::Percent ? LOCALE_SPERCENT : LOCALE_SPERMILLE);
                    GlLocaleNumber(m_Locale.Nls, LOCALE_IPOSITIVEPERCENT, Positive);
                    GlLocaleNumber(m_Locale.Nls, LOCALE_INEGATIVEPERCENT, Minus);
                    m_Positive = ExpandAffix(PickPattern(PercentPositive, ARRAYSIZE(PercentPositive), Positive), Negative, Sign);
                    m_Negative = ExpandAffix(PickPattern(PercentNegative, ARRAYSIZE(PercentNegative), Minus), Negative, Sign);
                    break;
                }

                case FormatKind::Currency:
                {
                    static const DWORD EuRemap[16] = { 15, 8, 8, 13, 4, 5, 6, 7, 8, 8, 10, 13, 8, 13, 15, 15 };
                    bool UseSymbol = false;
                    std::wstring Symbol = CurrencyText(UseSymbol);

                    GlLocaleNumber(m_Locale.Nls, LOCALE_ICURRENCY, Positive);
                    GlLocaleNumber(m_Locale.Nls, LOCALE_INEGCURR, Minus);
                    if (Minus > 15)
                        Minus = 0;
                    if (UseSymbol)
                    {
                        m_Positive = ExpandAffix(PickPattern(SymbolPositive, ARRAYSIZE(SymbolPositive), Positive), Negative, Symbol);
                        m_Negative = ExpandAffix(PickPattern(SymbolNegative, ARRAYSIZE(SymbolNegative), Minus), Negative, Symbol);
                        if (Symbol == m_DecimalSeparator)
                        {
                            m_Positive = AFFIX();
                            m_PointAlways = true;
                        }
                    }
                    else
                    {
                        if (IsEuLocale())
                        {
                            Positive = 3;
                            Minus = EuRemap[Minus];
                        }
                        m_Positive = ExpandAffix((Positive == 0 || Positive == 2) ? L"S_#" : L"#_S", Negative, Symbol);
                        m_Negative = ExpandAffix(CodeNegative[Minus], Negative, Symbol);
                    }
                    break;
                }
            }
            m_Zero = m_Positive;
        }

        bool
        IsEuLocale()
        {
            static const PCWSTR Locales[] = { L"da", L"da-DK", L"nl", L"nl-BE", L"nl-NL", L"it", L"it-IT" };

            for (PCWSTR Name : Locales)
            {
                if (GlEqualNoCase(Name, m_Locale.Nls))
                    return true;
            }
            return false;
        }

        /* Decimal formatters have no currency text */
        std::wstring
        CurrencyText(
            _Out_ bool &UseSymbol)
        {
            return static_cast<Derived *>(this)->CurrencyAffixText(UseSymbol);
        }

        std::wstring
        CurrencyAffixText(
            _Out_ bool &UseSymbol)
        {
            UseSymbol = false;
            return std::wstring();
        }

        bool
        IsGroupedAt(
            _In_ size_t Position) const
        {
            size_t Sum = 0;
            DWORD Last = 0;

            if (Position == 0)
                return false;
            for (DWORD Size : m_Groups)
            {
                if (Size == 0)
                {
                    if (Last == 0)
                        return false;
                    while (Sum < Position)
                        Sum += Last;
                    return Sum == Position;
                }
                Sum += Size;
                Last = Size;
                if (Sum == Position)
                    return true;
                if (Sum > Position)
                    return false;
            }
            return false;
        }

        std::wstring
        Separator(
            _In_ bool Decimal) const
        {
            const std::wstring &Text = Decimal ? m_DecimalSeparator : m_GroupSeparator;

            if (IsArabic() && (Text == L"," || (Decimal && Text == L".")))
                return std::wstring(1, Decimal ? (WCHAR)0x066B : (WCHAR)0x066C);
            return Text;
        }

        std::wstring
        ArabicAffix(
            _In_ const std::wstring &Text) const
        {
            std::wstring Result = Text;

            if (!IsArabic())
                return Result;
            for (WCHAR &Ch : Result)
            {
                if (Ch == L'%')
                    Ch = 0x066A;
                else if (Ch == 0x2030)
                    Ch = 0x0609;
            }
            return Result;
        }

        std::wstring
        Digit(
            _In_ WCHAR Ascii) const
        {
            size_t Width = m_Digits.size() / 10;

            return m_Digits.substr((Ascii - L'0') * Width, Width);
        }

        /* Integer digits right to left with padding and grouping, then the fraction zeros */
        std::wstring
        Assemble(
            _In_ const std::string &IntegerDigits,
            _In_ const std::string &FractionDigits,
            _In_ bool ShowPoint,
            _In_ const AFFIX &Affix) const
        {
            std::wstring Number;
            std::wstring Group = Separator(false);

            for (size_t Index = 0; Index < IntegerDigits.size(); Index++)
            {
                size_t Right = IntegerDigits.size() - Index;
                if (Index > 0 && m_Grouped && IsGroupedAt(Right))
                    Number += Group;
                Number += Digit(IntegerDigits[Index]);
            }
            if (ShowPoint)
                Number += Separator(true);
            for (char Ch : FractionDigits)
                Number += Digit(Ch);
            if (Number.size() > 0x4000)
                throw E_OUTOFMEMORY;
            return ArabicAffix(Affix.Before) + Number + ArabicAffix(Affix.After);
        }

        int
        MinimumIntegerDigits(
            _In_ bool IsZero) const
        {
            if (IsZero && m_IntegerDigits == 0 && !(m_FractionDigits > 0 && m_SignificantDigits <= m_FractionDigits))
                return 1;
            return m_IntegerDigits;
        }

        std::wstring
        FormatInteger(
            _In_ bool Negative,
            _In_ UINT64 Magnitude,
            _In_ bool Signed)
        {
            bool NegativeZero = false;
            std::string Integer;
            int Fraction;
            int Count;

            if (m_Rounder)
            {
                HRESULT Status;
                if (Signed)
                {
                    INT64 Value = Negative ? (INT64)(0 - Magnitude) : (INT64)Magnitude;
                    INT64 Rounded = 0;
                    Status = m_Rounder->RoundInt64(Value, &Rounded);
                    if (Status == ArithmeticOverflow)
                        return Negative ? m_NegativeInfinity : m_PositiveInfinity;
                    if (FAILED(Status))
                        throw Status;
                    NegativeZero = Negative && Rounded == 0;
                    Negative = Rounded < 0;
                    Magnitude = Rounded < 0 ? 0 - (UINT64)Rounded : (UINT64)Rounded;
                }
                else
                {
                    UINT64 Rounded = 0;
                    Status = m_Rounder->RoundUInt64(Magnitude, &Rounded);
                    if (Status == ArithmeticOverflow)
                        return m_PositiveInfinity;
                    if (FAILED(Status))
                        throw Status;
                    Magnitude = Rounded;
                }
            }

            if (NegativeZero && m_ZeroSigned)
                Negative = true;
            const AFFIX &Affix = Negative ? m_Negative : (Magnitude == 0 ? m_Zero : m_Positive);

            if (Magnitude != 0)
            {
                Integer = std::to_string(Magnitude);
                Integer.append(Shift(), '0');
            }
            Count = Magnitude == 0 ? 1 : (int)Integer.size();
            int Minimum = MinimumIntegerDigits(Magnitude == 0);
            if ((int)Integer.size() < Minimum)
                Integer.insert(0, Minimum - Integer.size(), '0');
            Fraction = std::max(m_FractionDigits, m_SignificantDigits - Count);
            return Assemble(Integer, std::string(Fraction, '0'), Fraction > 0 || m_PointAlways, Affix);
        }

        /* Significant decimal digits and the decimal point position of a double */
        static
        VOID
        Digits(
            _In_ double Value,
            _In_ int Precision,
            _Out_ std::string &Text,
            _Out_ int &Point,
            _Out_ bool &Negative)
        {
            char Buffer[64];
            int Sign = 0;

            Point = 0;
            if (_ecvt_s(Buffer, sizeof(Buffer), Value, Precision, &Point, &Sign) != 0)
                Buffer[0] = '\0';
            Text = Buffer;
            Negative = Sign != 0;
        }

        static
        double
        FromDigits(
            _In_ const std::string &Text,
            _In_ int Point)
        {
            std::string Number = "0." + (Text.empty() ? std::string("0") : Text) + "e" + std::to_string(Point);

            return strtod(Number.c_str(), nullptr);
        }

        std::wstring
        FormatReal(
            _In_ double Value)
        {
            bool Rounded = false;
            bool Negative;
            std::string Text;
            int Point;

            if (m_Rounder)
            {
                double Result = Value;
                HRESULT Status = m_Rounder->RoundDouble(Value, &Result);
                if (FAILED(Status))
                    throw Status;
                Value = Result;
                Rounded = true;
            }
            if (std::isnan(Value))
                return m_NaN;
            if (std::isinf(Value))
                return Value > 0 ? m_PositiveInfinity : m_NegativeInfinity;

            Digits(Value, 15, Text, Point, Negative);
            if (!Rounded && FromDigits(Text, Point) != fabs(Value))
                Digits(Value, 17, Text, Point, Negative);
            while (!Text.empty() && Text.back() == '0')
                Text.pop_back();
            if (Text.empty())
            {
                Point = 0;
                if (!m_ZeroSigned)
                    Negative = false;
            }
            if (Value != 0)
                Point += Shift();

            const AFFIX &Affix = Negative ? m_Negative : (Value == 0.0 ? m_Zero : m_Positive);
            int Minimum = MinimumIntegerDigits(Value == 0.0);
            std::string Integer;
            std::string Fraction;
            size_t Used = 0;

            if (Point > 0)
            {
                for (int Index = 0; Index < Point; Index++)
                    Integer += Used < Text.size() ? Text[Used++] : '0';
            }
            if ((int)Integer.size() < Minimum)
                Integer.insert(0, Minimum - Integer.size(), '0');

            int Wanted = std::max(m_FractionDigits, std::max(m_SignificantDigits, (int)Text.size()) - Point - (Value == 0 ? 1 : 0));
            if (Point < 0)
                Fraction.append(-Point, '0');
            while (Used < Text.size())
                Fraction += Text[Used++];
            if ((int)Fraction.size() < Wanted)
                Fraction.append(Wanted - Fraction.size(), '0');

            bool ShowPoint = Point < 0 || !Fraction.empty() || m_PointAlways || Wanted > 0;
            return Assemble(Integer, Fraction, ShowPoint, Affix);
        }

        /* The value of one digit in any known numeral system; Digits locks the system after the first */
        int
        MatchDigit(
            _In_ std::wstring_view Text,
            _In_ size_t Position,
            _Inout_ std::wstring &System,
            _Out_ size_t &Length) const
        {
            auto TryDigits = [&](const std::wstring &Candidate) -> int
            {
                size_t Width = Candidate.size() / 10;
                for (unsigned Value = 0; Value < 10; Value++)
                {
                    if (Text.compare(Position, Width, Candidate, Value * Width, Width) == 0)
                    {
                        Length = Width;
                        return (int)Value;
                    }
                }
                return -1;
            };

            Length = 0;
            if (!System.empty())
                return TryDigits(System);

            int Value = TryDigits(m_Digits);
            if (Value >= 0)
            {
                System = m_Digits;
                return Value;
            }
            static const PCWSTR Names[] = { L"Latn", L"Arab", L"ArabExt", L"Beng", L"Deva", L"FullWide", L"Gujr", L"Guru", L"HaniDec",
                                            L"Khmr", L"Knda", L"Laoo", L"Mlym", L"Mong", L"Mymr", L"Orya", L"TamlDec", L"Telu",
                                            L"Thai", L"Tibt", L"Bali", L"Cham", L"Java", L"Kali", L"Lana", L"LanaTham", L"Lepc",
                                            L"Limb", L"Mtei", L"MymrShan", L"Nkoo", L"Olck", L"Saur", L"Sund", L"Talu", L"Vaii",
                                            L"Brah", L"Osma", L"MathBold", L"MathDbl", L"MathSans", L"MathSanb", L"MathMono" };
            for (PCWSTR Name : Names)
            {
                std::wstring Candidate;
                if (GlNumeralDigits(Name, Candidate) && (Value = TryDigits(Candidate)) >= 0)
                {
                    System = Candidate;
                    return Value;
                }
            }
            return -1;
        }

        /* Digits and separators between the affixes */
        bool
        ParseBody(
            _In_ std::wstring_view Body,
            _Out_ std::string &Integer,
            _Out_ std::string &Fraction) const
        {
            std::wstring System;
            std::wstring Group = Separator(false);
            std::wstring Point = Separator(true);
            std::vector<size_t> GroupsAt;
            bool InFraction = false;
            size_t Position = 0;

            Integer.clear();
            Fraction.clear();
            while (Position < Body.size())
            {
                size_t Length = 0;
                int Value = MatchDigit(Body, Position, System, Length);

                if (Value >= 0)
                {
                    (InFraction ? Fraction : Integer) += (char)('0' + Value);
                    Position += Length;
                    continue;
                }
                if (!InFraction && !Point.empty() && Body.compare(Position, Point.size(), Point) == 0)
                {
                    InFraction = true;
                    Position += Point.size();
                    continue;
                }
                if (!InFraction && !Integer.empty() && !Group.empty() && SameSpacing(Body.substr(Position, Group.size()), Group))
                {
                    GroupsAt.push_back(Integer.size());
                    Position += Group.size();
                    continue;
                }
                return false;
            }
            if (Integer.empty() && Fraction.empty())
                return false;
            if (!GroupsAt.empty())
            {
                for (size_t Index = 1; Index < Integer.size(); Index++)
                {
                    bool Expected = IsGroupedAt(Integer.size() - Index);
                    bool Present = std::find(GroupsAt.begin(), GroupsAt.end(), Index) != GroupsAt.end();
                    if (Expected != Present)
                        return false;
                }
            }
            return true;
        }

        bool
        ParseWithAffix(
            _In_ std::wstring_view Text,
            _In_ const AFFIX &Affix,
            _In_ bool Integral,
            _Out_ PARSED &Result) const
        {
            std::wstring Before = ArabicAffix(Affix.Before);
            std::wstring After = ArabicAffix(Affix.After);
            std::string Integer;
            std::string Fraction;
            int Scale = Shift();

            if (Text.size() <= Before.size() + After.size())
                return false;
            if (!SameSpacing(Text.substr(0, Before.size()), Before) || !SameSpacing(Text.substr(Text.size() - After.size()), After))
                return false;
            if (!ParseBody(Text.substr(Before.size(), Text.size() - Before.size() - After.size()), Integer, Fraction))
                return false;

            if (Integral)
            {
                if (Fraction.find_first_not_of('0') != std::string::npos)
                    return false;
                size_t Zeros = 0;
                while (Zeros < Integer.size() && Integer[Integer.size() - 1 - Zeros] == '0')
                    Zeros++;
                UINT64 Value = 0;
                for (char Ch : Integer)
                {
                    if (Value > (UINT64_MAX - (Ch - '0')) / 10)
                        return false;
                    Value = Value * 10 + (Ch - '0');
                }
                if (Value != 0)
                {
                    if ((int)Zeros < Scale)
                        return false;
                    for (int Index = 0; Index < Scale; Index++)
                        Value /= 10;
                }
                Result.Whole = Value;
                Result.Real = (double)Value;
                return true;
            }

            std::string Significant;
            int Exponent = -Scale;
            size_t Lead = Integer.find_first_not_of('0');
            std::string Whole = Lead == std::string::npos ? std::string() : Integer.substr(Lead);

            Significant = Whole + Fraction;
            Exponent += (int)Whole.size();
            if (Whole.empty())
            {
                size_t FractionLead = Fraction.find_first_not_of('0');
                if (FractionLead == std::string::npos)
                {
                    Result.Real = 0;
                    return true;
                }
                Significant = Fraction.substr(FractionLead);
                Exponent -= (int)FractionLead;
            }
            if (Significant.size() > 17)
                Significant.resize(17);
            Result.Real = FromDigits(Significant, Exponent);
            Result.HasFraction = Fraction.find_first_not_of('0') != std::string::npos;
            return true;
        }

        /* Positive affixes, then zero, then negative */
        bool
        Parse(
            _In_ std::wstring_view Text,
            _In_ bool Integral,
            _In_ bool AllowNegative,
            _Out_ PARSED &Result) const
        {
            bool ZeroAsPositive = m_Positive.Before == m_Zero.Before && m_Positive.After == m_Zero.After;

            Result = PARSED();
            if (ParseWithAffix(Text, m_Positive, Integral, Result) && (Result.Real != 0 || ZeroAsPositive))
                return true;
            Result = PARSED();
            if (ParseWithAffix(Text, m_Zero, Integral, Result) && Result.Real == 0)
                return true;
            Result = PARSED();
            if (AllowNegative && ParseWithAffix(Text, m_Negative, Integral, Result))
            {
                Result.Negative = true;
                return true;
            }
            return false;
        }

        GL_STRINGS m_Languages;
        std::wstring m_Region;
        GL_LOCALE m_Locale;
        std::wstring m_Digits = L"0123456789";
        std::wstring m_GroupSeparator;
        std::wstring m_DecimalSeparator;
        std::wstring m_NaN;
        std::wstring m_PositiveInfinity;
        std::wstring m_NegativeInfinity;
        std::vector<DWORD> m_Groups;
        AFFIX m_Positive;
        AFFIX m_Zero;
        AFFIX m_Negative;
        INT32 m_IntegerDigits = 0;
        INT32 m_FractionDigits = 0;
        INT32 m_SignificantDigits = 0;
        bool m_Grouped = false;
        bool m_PointAlways = false;
        bool m_ZeroSigned = false;
        rt::ComPtr<wgn::INumberRounder> m_Rounder;
        std::wstring m_Currency;
        wgn::CurrencyFormatterMode m_Mode = wgn::CurrencyFormatterMode_UseSymbol;
    };

    class DecimalFormatter final : public FormatterBase<DecimalFormatter>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.NumberFormatting.DecimalFormatter"; }
        FormatKind Kind() const { return FormatKind::Decimal; }
    };

    class PercentFormatter final : public FormatterBase<PercentFormatter>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.NumberFormatting.PercentFormatter"; }
        FormatKind Kind() const { return FormatKind::Percent; }
    };

    class PermilleFormatter final : public FormatterBase<PermilleFormatter>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.NumberFormatting.PermilleFormatter"; }
        FormatKind Kind() const { return FormatKind::Permille; }
    };

    class CurrencyFormatter final : public FormatterBase<CurrencyFormatter, wgn::ICurrencyFormatter, wgn::ICurrencyFormatter2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.NumberFormatting.CurrencyFormatter"; }
        FormatKind Kind() const { return FormatKind::Currency; }

        HRESULT
        SetCurrency(
            _In_ std::wstring_view Code)
        {
            if (!IsCurrencyCode(Code))
                return GlOriginate(E_INVALIDARG, L"currencyCode");
            m_Currency = Code;
            return S_OK;
        }

        /**
         * @brief
         * The symbol, unless another currency of the region writes the same symbol;
         * then the ISO code, as Windows does to keep amounts unambiguous.
         */
        std::wstring
        CurrencyAffixText(
            _Out_ bool &UseSymbol)
        {
            UseSymbol = false;
            if (m_Mode != wgn::CurrencyFormatterMode_UseSymbol)
                return m_Currency;

            std::wstring Symbol = CurrencySymbol(m_Locale.Nls, m_Currency);
            GL_STRINGS InUse = GlCurrenciesInUse(m_Region);
            if (std::find(InUse.begin(), InUse.end(), m_Currency) == InUse.end())
            {
                for (const std::wstring &Other : InUse)
                {
                    if (CurrencySymbol(m_Locale.Nls, Other) == Symbol)
                        return m_Currency;
                }
            }
            UseSymbol = true;
            return Symbol;
        }

        STDMETHODIMP
        get_Currency(
            _Out_ HSTRING *Value) override
        {
            return rt::MakeString(m_Currency, Value);
        }

        /* Only the code changes; affixes and digits keep the old currency, as on Windows */
        STDMETHODIMP
        put_Currency(
            _In_ HSTRING Value) override
        {
            try
            {
                return SetCurrency(rt::View(Value));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        get_Mode(
            _Out_ wgn::CurrencyFormatterMode *Value) override
        {
            return Read(Value, m_Mode);
        }

        STDMETHODIMP
        put_Mode(
            _In_ wgn::CurrencyFormatterMode Value) override
        {
            if ((UINT32)Value > 1)
                return GlOriginate(E_INVALIDARG, L"value");
            m_Mode = Value;
            try
            {
                BuildAffixes();
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        STDMETHODIMP
        ApplyRoundingForCurrency(
            _In_ wgn::RoundingAlgorithm Algorithm) override
        {
            rt::ComPtr<IncrementRounder> Rounder = rt::Make<IncrementRounder>();
            HRESULT Status;

            if (!Rounder)
                return E_OUTOFMEMORY;
            Status = Rounder->put_RoundingAlgorithm(Algorithm);
            if (SUCCEEDED(Status))
                Status = Rounder->put_Increment(pow(10.0, -m_FractionDigits));
            if (SUCCEEDED(Status))
                m_Rounder = rt::ComPtr<wgn::INumberRounder>(static_cast<wgn::INumberRounder *>(Rounder.Get()));
            return Status;
        }
    };

    /* Reads and checks the languages and region arguments the Create methods share */
    HRESULT
    ReadContext(
        _In_opt_ wfc::IIterable<HSTRING> *Languages,
        _In_ HSTRING Region,
        _Out_ GL_STRINGS &List,
        _Out_ std::wstring &Code)
    {
        HRESULT Status = GlReadLanguages(Languages, List);

        if (FAILED(Status))
            return Status;
        if (rt::HasEmbeddedNull(Region) || !GlIsSupportedRegion(rt::View(Region)))
            return GlOriginate(E_INVALIDARG, L"geographicRegion");
        Code = rt::View(Region);
        return S_OK;
    }

    template <class Formatter, class Interface>
    HRESULT
    MakeFormatter(
        _In_ GL_STRINGS Languages,
        _In_ std::wstring Region,
        _Outptr_ Interface **Result)
    {
        rt::ComPtr<Formatter> Created = rt::Make<Formatter>();
        HRESULT Status;

        if (!Created)
            return E_OUTOFMEMORY;
        try
        {
            Status = Created->Initialize(std::move(Languages), std::move(Region));
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        if (FAILED(Status))
            return Status;
        *Result = static_cast<Interface *>(Created.Detach());
        return S_OK;
    }

    /* Default construction: the user's languages and home region */
    template <class Formatter>
    HRESULT
    MakeDefault(
        _Outptr_ IInspectable **Instance)
    {
        wgn::INumberFormatterOptions *Options = nullptr;
        HRESULT Status;

        if (!Instance)
            return E_POINTER;
        *Instance = nullptr;
        try
        {
            Status = MakeFormatter<Formatter>(GlUserLanguages(), GlUserRegionCode(), &Options);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        *Instance = Options;
        return Status;
    }

    class DecimalFormatterFactory final : public rt::ActivationFactory<DecimalFormatterFactory, wgn::IDecimalFormatterFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.NumberFormatting.DecimalFormatter"; }

        STDMETHODIMP
        ActivateInstance(
            _Outptr_ IInspectable **Instance) override
        {
            return MakeDefault<DecimalFormatter>(Instance);
        }

        STDMETHODIMP
        CreateDecimalFormatter(
            _In_ wfc::IIterable<HSTRING> *Languages,
            _In_ HSTRING GeographicRegion,
            _Outptr_ wgn::INumberFormatter **Result) override
        {
            GL_STRINGS List;
            std::wstring Region;
            HRESULT Status;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            Status = ReadContext(Languages, GeographicRegion, List, Region);
            if (FAILED(Status))
                return Status;
            return MakeFormatter<DecimalFormatter>(std::move(List), std::move(Region), Result);
        }
    };

    class PercentFormatterFactory final : public rt::ActivationFactory<PercentFormatterFactory, wgn::IPercentFormatterFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.NumberFormatting.PercentFormatter"; }

        STDMETHODIMP
        ActivateInstance(
            _Outptr_ IInspectable **Instance) override
        {
            return MakeDefault<PercentFormatter>(Instance);
        }

        STDMETHODIMP
        CreatePercentFormatter(
            _In_ wfc::IIterable<HSTRING> *Languages,
            _In_ HSTRING GeographicRegion,
            _Outptr_ wgn::INumberFormatter **Result) override
        {
            GL_STRINGS List;
            std::wstring Region;
            HRESULT Status;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            Status = ReadContext(Languages, GeographicRegion, List, Region);
            if (FAILED(Status))
                return Status;
            return MakeFormatter<PercentFormatter>(std::move(List), std::move(Region), Result);
        }
    };

    class PermilleFormatterFactory final : public rt::ActivationFactory<PermilleFormatterFactory, wgn::IPermilleFormatterFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.NumberFormatting.PermilleFormatter"; }

        STDMETHODIMP
        ActivateInstance(
            _Outptr_ IInspectable **Instance) override
        {
            return MakeDefault<PermilleFormatter>(Instance);
        }

        STDMETHODIMP
        CreatePermilleFormatter(
            _In_ wfc::IIterable<HSTRING> *Languages,
            _In_ HSTRING GeographicRegion,
            _Outptr_ wgn::INumberFormatter **Result) override
        {
            GL_STRINGS List;
            std::wstring Region;
            HRESULT Status;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            Status = ReadContext(Languages, GeographicRegion, List, Region);
            if (FAILED(Status))
                return Status;
            return MakeFormatter<PermilleFormatter>(std::move(List), std::move(Region), Result);
        }
    };

    class CurrencyFormatterFactory final : public rt::ActivationFactory<CurrencyFormatterFactory, wgn::ICurrencyFormatterFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.NumberFormatting.CurrencyFormatter"; }

        STDMETHODIMP
        CreateCurrencyFormatterCode(
            _In_ HSTRING CurrencyCode,
            _Outptr_ wgn::ICurrencyFormatter **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            try
            {
                return Create(CurrencyCode, GlUserLanguages(), GlUserRegionCode(), Result);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        CreateCurrencyFormatterCodeContext(
            _In_ HSTRING CurrencyCode,
            _In_ wfc::IIterable<HSTRING> *Languages,
            _In_ HSTRING GeographicRegion,
            _Outptr_ wgn::ICurrencyFormatter **Result) override
        {
            GL_STRINGS List;
            std::wstring Region;
            HRESULT Status;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            Status = ReadContext(Languages, GeographicRegion, List, Region);
            if (FAILED(Status))
                return Status;
            return Create(CurrencyCode, std::move(List), std::move(Region), Result);
        }

    private:
        static
        HRESULT
        Create(
            _In_ HSTRING Code,
            _In_ GL_STRINGS Languages,
            _In_ std::wstring Region,
            _Outptr_ wgn::ICurrencyFormatter **Result)
        {
            rt::ComPtr<CurrencyFormatter> Created = rt::Make<CurrencyFormatter>();
            HRESULT Status;

            if (!Created)
                return E_OUTOFMEMORY;
            Status = Created->SetCurrency(rt::View(Code));
            if (SUCCEEDED(Status))
                Status = Created->Initialize(std::move(Languages), std::move(Region));
            if (FAILED(Status))
                return Status;
            *Result = static_cast<wgn::ICurrencyFormatter *>(Created.Detach());
            return S_OK;
        }
    };

    class IncrementRounderFactory final : public rt::ActivationFactory<IncrementRounderFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.NumberFormatting.IncrementNumberRounder"; }

        STDMETHODIMP
        ActivateInstance(
            _Outptr_ IInspectable **Instance) override
        {
            return rt::MakeAs<IInspectable>(new (std::nothrow) IncrementRounder(), Instance);
        }
    };

    class SignificantRounderFactory final : public rt::ActivationFactory<SignificantRounderFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.NumberFormatting.SignificantDigitsNumberRounder"; }

        STDMETHODIMP
        ActivateInstance(
            _Outptr_ IInspectable **Instance) override
        {
            return rt::MakeAs<IInspectable>(new (std::nothrow) SignificantRounder(), Instance);
        }
    };

    class NumeralTranslator final : public rt::Object<NumeralTranslator, wgn::INumeralSystemTranslator>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.NumberFormatting.NumeralSystemTranslator"; }

        HRESULT
        Initialize(
            _In_ GL_STRINGS Languages)
        {
            HRESULT Status;

            m_Languages = std::move(Languages);
            Status = GlBestLocale(m_Languages, m_Locale);
            if (SUCCEEDED(Status))
                m_Digits = GlLocaleDigits(m_Locale);
            return Status;
        }

        STDMETHODIMP
        get_Languages(
            _Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            return GlCreateStringView(m_Languages, Value);
        }

        STDMETHODIMP
        get_ResolvedLanguage(
            _Out_ HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            try
            {
                return rt::MakeString(GlResolvedLanguage(m_Locale, (CALID)-1, GlNumeralName(m_Digits)), Value);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        get_NumeralSystem(
            _Out_ HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            try
            {
                return rt::MakeString(GlNumeralName(m_Digits), Value);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        put_NumeralSystem(
            _In_ HSTRING Value) override
        {
            std::wstring Digits;

            try
            {
                if (!GlNumeralDigits(rt::View(Value), Digits))
                    return GlOriginate(E_INVALIDARG, L"numeralSystem");
                m_Digits = std::move(Digits);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        STDMETHODIMP
        TranslateNumerals(
            _In_ HSTRING Value,
            _Out_ HSTRING *Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            try
            {
                return rt::MakeString(GlTranslateDigits(rt::View(Value), m_Digits), Result);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

    private:
        GL_STRINGS m_Languages;
        GL_LOCALE m_Locale;
        std::wstring m_Digits = L"0123456789";
    };

    class NumeralTranslatorFactory final : public rt::ActivationFactory<NumeralTranslatorFactory, wgn::INumeralSystemTranslatorFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.NumberFormatting.NumeralSystemTranslator"; }

        STDMETHODIMP
        ActivateInstance(
            _Outptr_ IInspectable **Instance) override
        {
            rt::ComPtr<NumeralTranslator> Created = rt::Make<NumeralTranslator>();
            HRESULT Status;

            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;
            if (!Created)
                return E_OUTOFMEMORY;
            try
            {
                Status = Created->Initialize(GlUserLanguages());
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            if (FAILED(Status))
                return Status;
            *Instance = Created->Identity();
            Created.Detach();
            return S_OK;
        }

        STDMETHODIMP
        Create(
            _In_ wfc::IIterable<HSTRING> *Languages,
            _Outptr_ wgn::INumeralSystemTranslator **Result) override
        {
            rt::ComPtr<NumeralTranslator> Created = rt::Make<NumeralTranslator>();
            GL_STRINGS List;
            HRESULT Status;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            Status = GlReadLanguages(Languages, List);
            if (FAILED(Status))
                return Status;
            if (!Created)
                return E_OUTOFMEMORY;
            try
            {
                Status = Created->Initialize(std::move(List));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            if (FAILED(Status))
                return Status;
            *Result = Created.Detach();
            return S_OK;
        }
    };

    class CurrencyAmount final : public rt::Object<CurrencyAmount, wg::ICurrencyAmount>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.CurrencyAmount"; }

        CurrencyAmount(
            _In_ HSTRING Amount,
            _In_ HSTRING Currency) noexcept
        {
            m_Amount.Duplicate(Amount);
            m_Currency.Duplicate(Currency);
        }

        STDMETHODIMP
        get_Amount(
            _Out_ HSTRING *Value) override
        {
            return m_Amount.CopyTo(Value);
        }

        STDMETHODIMP
        get_Currency(
            _Out_ HSTRING *Value) override
        {
            return m_Currency.CopyTo(Value);
        }

    private:
        rt::String m_Amount;
        rt::String m_Currency;
    };

    /* An optional minus, digits, and an optional fraction after a point */
    bool
    IsAmount(
        _In_ std::wstring_view Text)
    {
        size_t Position = 0;
        size_t Start;
        auto IsDigit = [](WCHAR Ch) { return Ch >= L'0' && Ch <= L'9'; };

        if (Position < Text.size() && Text[Position] == L'-')
            Position++;
        Start = Position;
        while (Position < Text.size() && IsDigit(Text[Position]))
            Position++;
        if (Position == Start)
            return false;
        if (Position == Text.size())
            return true;
        if (Text[Position] != L'.')
            return false;
        Start = ++Position;
        while (Position < Text.size() && IsDigit(Text[Position]))
            Position++;
        return Position != Start && Position == Text.size();
    }

    class CurrencyAmountFactory final : public rt::ActivationFactory<CurrencyAmountFactory, wg::ICurrencyAmountFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.CurrencyAmount"; }

        STDMETHODIMP
        Create(
            _In_ HSTRING Amount,
            _In_ HSTRING Currency,
            _Outptr_ wg::ICurrencyAmount **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            if (!Amount || !Currency)
                return E_POINTER;
            if (!IsAmount(rt::View(Amount)))
                return E_INVALIDARG;
            return rt::MakeAs<wg::ICurrencyAmount>(new (std::nothrow) CurrencyAmount(Amount, Currency), Result);
        }
    };
}

HRESULT
GlCreateDecimalFormatterFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<DecimalFormatterFactory>(Factory);
}

HRESULT
GlCreatePercentFormatterFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<PercentFormatterFactory>(Factory);
}

HRESULT
GlCreatePermilleFormatterFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<PermilleFormatterFactory>(Factory);
}

HRESULT
GlCreateCurrencyFormatterFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CurrencyFormatterFactory>(Factory);
}

HRESULT
GlCreateIncrementRounderFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<IncrementRounderFactory>(Factory);
}

HRESULT
GlCreateSignificantRounderFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<SignificantRounderFactory>(Factory);
}

HRESULT
GlCreateNumeralTranslatorFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<NumeralTranslatorFactory>(Factory);
}

HRESULT
GlCreateCurrencyAmountFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CurrencyAmountFactory>(Factory);
}
