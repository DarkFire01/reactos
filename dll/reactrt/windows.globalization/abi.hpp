/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Interfaces of Windows.Globalization, laid out as the Windows SDK declares them
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <windows.foundation.h>
#include <windows.foundation.collections.h>
#include <windows.system.h>

namespace wf = ABI::Windows::Foundation;
namespace wfc = ABI::Windows::Foundation::Collections;

/* IVector<String>, which no shared IDL declares */
#ifndef ____FIVector_1_HSTRING_INTERFACE_DEFINED__
#define ____FIVector_1_HSTRING_INTERFACE_DEFINED__
namespace ABI::Windows::Foundation::Collections
{
    template <>
    struct __declspec(uuid("98b9acc1-4b56-532e-ac73-03d5291cca90")) __declspec(novtable) IVector<HSTRING> : IVector_impl<HSTRING>
    {
    };
}
#endif

namespace ABI::Windows::Globalization
{
    enum DayOfWeek : INT32
    {
        DayOfWeek_Sunday = 0,
        DayOfWeek_Monday = 1,
        DayOfWeek_Tuesday = 2,
        DayOfWeek_Wednesday = 3,
        DayOfWeek_Thursday = 4,
        DayOfWeek_Friday = 5,
        DayOfWeek_Saturday = 6
    };

    enum LanguageLayoutDirection : INT32
    {
        LanguageLayoutDirection_Ltr = 0,
        LanguageLayoutDirection_Rtl = 1,
        LanguageLayoutDirection_TtbLtr = 2,
        LanguageLayoutDirection_TtbRtl = 3
    };
}

namespace ABI::Windows::Globalization::DateTimeFormatting
{
    enum YearFormat : INT32
    {
        YearFormat_None = 0,
        YearFormat_Default = 1,
        YearFormat_Abbreviated = 2,
        YearFormat_Full = 3
    };

    enum MonthFormat : INT32
    {
        MonthFormat_None = 0,
        MonthFormat_Default = 1,
        MonthFormat_Abbreviated = 2,
        MonthFormat_Full = 3,
        MonthFormat_Numeric = 4
    };

    enum DayFormat : INT32
    {
        DayFormat_None = 0,
        DayFormat_Default = 1
    };

    enum DayOfWeekFormat : INT32
    {
        DayOfWeekFormat_None = 0,
        DayOfWeekFormat_Default = 1,
        DayOfWeekFormat_Abbreviated = 2,
        DayOfWeekFormat_Full = 3
    };

    enum HourFormat : INT32
    {
        HourFormat_None = 0,
        HourFormat_Default = 1
    };

    enum MinuteFormat : INT32
    {
        MinuteFormat_None = 0,
        MinuteFormat_Default = 1
    };

    enum SecondFormat : INT32
    {
        SecondFormat_None = 0,
        SecondFormat_Default = 1
    };

}

namespace ABI::Windows::Globalization::NumberFormatting
{
    enum CurrencyFormatterMode : INT32
    {
        CurrencyFormatterMode_UseSymbol = 0,
        CurrencyFormatterMode_UseCurrencyCode = 1
    };

    enum RoundingAlgorithm : INT32
    {
        RoundingAlgorithm_None = 0,
        RoundingAlgorithm_RoundDown = 1,
        RoundingAlgorithm_RoundUp = 2,
        RoundingAlgorithm_RoundTowardsZero = 3,
        RoundingAlgorithm_RoundAwayFromZero = 4,
        RoundingAlgorithm_RoundHalfDown = 5,
        RoundingAlgorithm_RoundHalfUp = 6,
        RoundingAlgorithm_RoundHalfTowardsZero = 7,
        RoundingAlgorithm_RoundHalfAwayFromZero = 8,
        RoundingAlgorithm_RoundHalfToEven = 9,
        RoundingAlgorithm_RoundHalfToOdd = 10
    };
}

namespace ABI::Windows::System::UserProfile
{
}

namespace wg = ABI::Windows::Globalization;
namespace wgd = ABI::Windows::Globalization::DateTimeFormatting;
namespace wgn = ABI::Windows::Globalization::NumberFormatting;
namespace wsu = ABI::Windows::System::UserProfile;

namespace ABI::Windows::Globalization
{
    struct IApplicationLanguagesStatics;
    struct IApplicationLanguagesStatics2;
    struct ICalendar;
    struct ICalendarFactory;
    struct ICalendarFactory2;
    struct ICalendarIdentifiersStatics;
    struct ICalendarIdentifiersStatics2;
    struct ICalendarIdentifiersStatics3;
    struct IClockIdentifiersStatics;
    struct ICurrencyAmount;
    struct ICurrencyAmountFactory;
    struct ICurrencyIdentifiersStatics;
    struct ICurrencyIdentifiersStatics2;
    struct ICurrencyIdentifiersStatics3;
    struct IGeographicRegion;
    struct IGeographicRegionFactory;
    struct IGeographicRegionStatics;
    struct ILanguage;
    struct ILanguage2;
    struct ILanguage3;
    struct ILanguageExtensionSubtags;
    struct ILanguageFactory;
    struct ILanguageStatics;
    struct ILanguageStatics2;
    struct ILanguageStatics3;
    struct INumeralSystemIdentifiersStatics;
    struct INumeralSystemIdentifiersStatics2;
    struct ITimeZoneOnCalendar;
}

namespace ABI::Windows::System::UserProfile
{
    struct IGlobalizationPreferencesForUser;
    struct IGlobalizationPreferencesStatics;
    struct IGlobalizationPreferencesStatics2;
    struct IGlobalizationPreferencesStatics3;
}

namespace ABI::Windows::Globalization::DateTimeFormatting
{
    struct IDateTimeFormatter;
    struct IDateTimeFormatter2;
    struct IDateTimeFormatterFactory;
    struct IDateTimeFormatterStatics;
}

namespace ABI::Windows::Globalization::NumberFormatting
{
    struct ICurrencyFormatter;
    struct ICurrencyFormatter2;
    struct ICurrencyFormatterFactory;
    struct IDecimalFormatterFactory;
    struct IIncrementNumberRounder;
    struct INumberFormatter;
    struct INumberFormatter2;
    struct INumberFormatterOptions;
    struct INumberParser;
    struct INumberRounder;
    struct INumberRounderOption;
    struct INumeralSystemTranslator;
    struct INumeralSystemTranslatorFactory;
    struct IPercentFormatterFactory;
    struct IPermilleFormatterFactory;
    struct ISignedZeroOption;
    struct ISignificantDigitsNumberRounder;
    struct ISignificantDigitsOption;
}

namespace ABI::Windows::Globalization
{
    struct __declspec(uuid("75b40847-0a4c-4a92-9565-fd63c95f7aed")) __declspec(novtable) IApplicationLanguagesStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_PrimaryLanguageOverride(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_PrimaryLanguageOverride(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Languages(wfc::IVectorView<HSTRING> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ManifestLanguages(wfc::IVectorView<HSTRING> **Value) = 0;
    };

    struct __declspec(uuid("1df0de4f-072b-4d7b-8f06-cb2db40f2bb5")) __declspec(novtable) IApplicationLanguagesStatics2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetLanguagesForUser(ABI::Windows::System::IUser *User, wfc::IVectorView<HSTRING> **Value) = 0;
    };

    struct __declspec(uuid("ca30221d-86d9-40fb-a26b-d44eb7cf08ea")) __declspec(novtable) ICalendar : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Clone(wg::ICalendar **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetToMin() = 0;
        virtual HRESULT STDMETHODCALLTYPE SetToMax() = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Languages(wfc::IVectorView<HSTRING> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NumeralSystem(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_NumeralSystem(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetCalendarSystem(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE ChangeCalendarSystem(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetClock(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE ChangeClock(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetDateTime(wf::DateTime *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetDateTime(wf::DateTime Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetToNow() = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FirstEra(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LastEra(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NumberOfEras(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Era(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Era(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE AddEras(INT32 Eras) = 0;
        virtual HRESULT STDMETHODCALLTYPE EraAsFullString(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE EraAsString(INT32 IdealLength, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FirstYearInThisEra(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LastYearInThisEra(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NumberOfYearsInThisEra(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Year(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Year(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE AddYears(INT32 Years) = 0;
        virtual HRESULT STDMETHODCALLTYPE YearAsString(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE YearAsTruncatedString(INT32 RemainingDigits, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE YearAsPaddedString(INT32 MinDigits, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FirstMonthInThisYear(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LastMonthInThisYear(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NumberOfMonthsInThisYear(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Month(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Month(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE AddMonths(INT32 Months) = 0;
        virtual HRESULT STDMETHODCALLTYPE MonthAsFullString(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE MonthAsString(INT32 IdealLength, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE MonthAsFullSoloString(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE MonthAsSoloString(INT32 IdealLength, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE MonthAsNumericString(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE MonthAsPaddedNumericString(INT32 MinDigits, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE AddWeeks(INT32 Weeks) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FirstDayInThisMonth(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LastDayInThisMonth(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NumberOfDaysInThisMonth(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Day(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Day(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE AddDays(INT32 Days) = 0;
        virtual HRESULT STDMETHODCALLTYPE DayAsString(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE DayAsPaddedString(INT32 MinDigits, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DayOfWeek(wg::DayOfWeek *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE DayOfWeekAsFullString(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE DayOfWeekAsString(INT32 IdealLength, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE DayOfWeekAsFullSoloString(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE DayOfWeekAsSoloString(INT32 IdealLength, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FirstPeriodInThisDay(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LastPeriodInThisDay(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NumberOfPeriodsInThisDay(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Period(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Period(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE AddPeriods(INT32 Periods) = 0;
        virtual HRESULT STDMETHODCALLTYPE PeriodAsFullString(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE PeriodAsString(INT32 IdealLength, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FirstHourInThisPeriod(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LastHourInThisPeriod(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NumberOfHoursInThisPeriod(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Hour(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Hour(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE AddHours(INT32 Hours) = 0;
        virtual HRESULT STDMETHODCALLTYPE HourAsString(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE HourAsPaddedString(INT32 MinDigits, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Minute(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Minute(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE AddMinutes(INT32 Minutes) = 0;
        virtual HRESULT STDMETHODCALLTYPE MinuteAsString(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE MinuteAsPaddedString(INT32 MinDigits, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Second(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Second(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE AddSeconds(INT32 Seconds) = 0;
        virtual HRESULT STDMETHODCALLTYPE SecondAsString(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SecondAsPaddedString(INT32 MinDigits, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Nanosecond(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Nanosecond(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE AddNanoseconds(INT32 Nanoseconds) = 0;
        virtual HRESULT STDMETHODCALLTYPE NanosecondAsString(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE NanosecondAsPaddedString(INT32 MinDigits, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE Compare(wg::ICalendar *Other, INT32 *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE CompareDateTime(wf::DateTime Other, INT32 *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE CopyTo(wg::ICalendar *Other) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FirstMinuteInThisHour(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LastMinuteInThisHour(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NumberOfMinutesInThisHour(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FirstSecondInThisMinute(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LastSecondInThisMinute(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NumberOfSecondsInThisMinute(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ResolvedLanguage(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsDaylightSavingTime(boolean *Value) = 0;
    };

    struct __declspec(uuid("83f58412-e56b-4c75-a66e-0f63d57758a6")) __declspec(novtable) ICalendarFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateCalendarDefaultCalendarAndClock(wfc::IIterable<HSTRING> *Languages, wg::ICalendar **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateCalendar(wfc::IIterable<HSTRING> *Languages, HSTRING Calendar, HSTRING Clock, wg::ICalendar **Result) = 0;
    };

    struct __declspec(uuid("b44b378c-ca7e-4590-9e72-ea2bec1a5115")) __declspec(novtable) ICalendarFactory2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateCalendarWithTimeZone(wfc::IIterable<HSTRING> *Languages, HSTRING Calendar, HSTRING Clock, HSTRING TimeZoneId, wg::ICalendar **Result) = 0;
    };

    struct __declspec(uuid("80653f68-2cb2-4c1f-b590-f0f52bf4fd1a")) __declspec(novtable) ICalendarIdentifiersStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Gregorian(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Hebrew(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Hijri(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Japanese(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Julian(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Korean(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Taiwan(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Thai(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_UmAlQura(HSTRING *Value) = 0;
    };

    struct __declspec(uuid("7df4d488-5fd0-42a7-95b5-7d98d823075f")) __declspec(novtable) ICalendarIdentifiersStatics2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Persian(HSTRING *Value) = 0;
    };

    struct __declspec(uuid("2c225423-1fad-40c0-9334-a8eb90db04f5")) __declspec(novtable) ICalendarIdentifiersStatics3 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ChineseLunar(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_JapaneseLunar(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_KoreanLunar(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TaiwanLunar(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_VietnameseLunar(HSTRING *Value) = 0;
    };

    struct __declspec(uuid("523805bb-12ec-4f83-bc31-b1b4376b0808")) __declspec(novtable) IClockIdentifiersStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_TwelveHour(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TwentyFourHour(HSTRING *Value) = 0;
    };

    struct __declspec(uuid("74b49942-eb75-443a-95b3-7d723f56f93c")) __declspec(novtable) ICurrencyAmount : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Amount(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Currency(HSTRING *Value) = 0;
    };

    struct __declspec(uuid("48d7168f-ef3b-4aee-a6a1-4b036fe03ff0")) __declspec(novtable) ICurrencyAmountFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Create(HSTRING Amount, HSTRING Currency, wg::ICurrencyAmount **Result) = 0;
    };

    struct __declspec(uuid("9f1d091b-d586-4913-9b6a-a9bd2dc12874")) __declspec(novtable) ICurrencyIdentifiersStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_AED(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AFN(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ALL(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AMD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ANG(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AOA(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ARS(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AUD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AWG(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AZN(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BAM(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BBD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BDT(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BGN(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BHD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BIF(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BMD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BND(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BOB(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BRL(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BSD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BTN(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BWP(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BYR(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BZD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CAD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CDF(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CHF(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CLP(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CNY(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_COP(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CRC(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CUP(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CVE(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CZK(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DJF(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DKK(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DOP(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DZD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_EGP(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ERN(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ETB(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_EUR(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FJD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FKP(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_GBP(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_GEL(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_GHS(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_GIP(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_GMD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_GNF(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_GTQ(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_GYD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HKD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HNL(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HRK(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HTG(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HUF(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IDR(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ILS(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_INR(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IQD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IRR(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ISK(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_JMD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_JOD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_JPY(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_KES(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_KGS(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_KHR(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_KMF(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_KPW(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_KRW(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_KWD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_KYD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_KZT(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LAK(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LBP(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LKR(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LRD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LSL(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LTL(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LVL(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LYD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MAD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MDL(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MGA(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MKD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MMK(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MNT(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MOP(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MRO(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MUR(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MVR(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MWK(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MXN(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MYR(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MZN(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NAD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NGN(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NIO(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NOK(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NPR(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NZD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_OMR(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_PAB(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_PEN(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_PGK(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_PHP(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_PKR(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_PLN(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_PYG(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_QAR(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RON(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RSD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RUB(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RWF(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SAR(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SBD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SCR(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SDG(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SEK(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SGD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SHP(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SLL(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SOS(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SRD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_STD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SYP(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SZL(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_THB(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TJS(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TMT(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TND(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TOP(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TRY(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TTD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TWD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TZS(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_UAH(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_UGX(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_USD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_UYU(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_UZS(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_VEF(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_VND(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_VUV(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_WST(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_XAF(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_XCD(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_XOF(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_XPF(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_XXX(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_YER(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ZAR(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ZMW(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ZWL(HSTRING *Value) = 0;
    };

    struct __declspec(uuid("1814797f-c3b2-4c33-9591-980011950d37")) __declspec(novtable) ICurrencyIdentifiersStatics2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_BYN(HSTRING *Value) = 0;
    };

    struct __declspec(uuid("4fb23bfa-ed25-4f4d-857f-237f1748c21c")) __declspec(novtable) ICurrencyIdentifiersStatics3 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_MRU(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SSP(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_STN(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_VES(HSTRING *Value) = 0;
    };

    struct __declspec(uuid("01e9a621-4a64-4ed9-954f-9edeb07bd903")) __declspec(novtable) IGeographicRegion : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Code(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CodeTwoLetter(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CodeThreeLetter(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CodeThreeDigit(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DisplayName(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NativeName(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CurrenciesInUse(wfc::IVectorView<HSTRING> **Value) = 0;
    };

    struct __declspec(uuid("53425270-77b4-426b-859f-81e19d512546")) __declspec(novtable) IGeographicRegionFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateGeographicRegion(HSTRING GeographicRegionCode, wg::IGeographicRegion **Result) = 0;
    };

    struct __declspec(uuid("29e28974-7ad9-4ef4-8799-b3b44fadec08")) __declspec(novtable) IGeographicRegionStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE IsSupported(HSTRING GeographicRegionCode, boolean *Result) = 0;
    };

    struct __declspec(uuid("ea79a752-f7c2-4265-b1bd-c4dec4e4f080")) __declspec(novtable) ILanguage : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_LanguageTag(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DisplayName(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NativeName(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Script(HSTRING *Value) = 0;
    };

    struct __declspec(uuid("6a47e5b5-d94d-4886-a404-a5a5b9d5b494")) __declspec(novtable) ILanguage2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_LayoutDirection(wg::LanguageLayoutDirection *Value) = 0;
    };

    struct __declspec(uuid("c6af3d10-641a-5ba4-bb43-5e12aed75954")) __declspec(novtable) ILanguage3 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_AbbreviatedName(HSTRING *Value) = 0;
    };

    struct __declspec(uuid("7d7daf45-368d-4364-852b-dec927037b85")) __declspec(novtable) ILanguageExtensionSubtags : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetExtensionSubtags(HSTRING Singleton, wfc::IVectorView<HSTRING> **Value) = 0;
    };

    struct __declspec(uuid("9b0252ac-0c27-44f8-b792-9793fb66c63e")) __declspec(novtable) ILanguageFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateLanguage(HSTRING LanguageTag, wg::ILanguage **Result) = 0;
    };

    struct __declspec(uuid("b23cd557-0865-46d4-89b8-d59be8990f0d")) __declspec(novtable) ILanguageStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE IsWellFormed(HSTRING LanguageTag, boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CurrentInputMethodLanguageTag(HSTRING *Value) = 0;
    };

    struct __declspec(uuid("30199f6e-914b-4b2a-9d6e-e3b0e27dbe4f")) __declspec(novtable) ILanguageStatics2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE TrySetInputMethodLanguageTag(HSTRING LanguageTag, boolean *Result) = 0;
    };

    struct __declspec(uuid("d15ecb5a-71de-5752-9542-fac5b4f27261")) __declspec(novtable) ILanguageStatics3 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetMuiCompatibleLanguageListFromLanguageTags(wfc::IIterable<HSTRING> *LanguageTags, wfc::IVector<HSTRING> **Result) = 0;
    };

    struct __declspec(uuid("a5c662c3-68c9-4d3d-b765-972029e21dec")) __declspec(novtable) INumeralSystemIdentifiersStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Arab(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ArabExt(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Bali(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Beng(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Cham(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Deva(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FullWide(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Gujr(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Guru(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HaniDec(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Java(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Kali(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Khmr(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Knda(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Lana(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LanaTham(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Laoo(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Latn(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Lepc(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Limb(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Mlym(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Mong(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Mtei(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Mymr(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MymrShan(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Nkoo(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Olck(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Orya(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Saur(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Sund(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Talu(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TamlDec(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Telu(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Thai(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Tibt(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Vaii(HSTRING *Value) = 0;
    };

    struct __declspec(uuid("7f003228-9ddb-4a34-9104-0260c091a7c7")) __declspec(novtable) INumeralSystemIdentifiersStatics2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Brah(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Osma(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MathBold(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MathDbl(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MathSans(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MathSanb(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MathMono(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ZmthBold(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ZmthDbl(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ZmthSans(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ZmthSanb(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ZmthMono(HSTRING *Value) = 0;
    };

    struct __declspec(uuid("bb3c25e5-46cf-4317-a3f5-02621ad54478")) __declspec(novtable) ITimeZoneOnCalendar : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetTimeZone(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE ChangeTimeZone(HSTRING TimeZoneId) = 0;
        virtual HRESULT STDMETHODCALLTYPE TimeZoneAsFullString(HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE TimeZoneAsString(INT32 IdealLength, HSTRING *Result) = 0;
    };
}

namespace ABI::Windows::System::UserProfile
{
    struct __declspec(uuid("150f0795-4f6e-40ba-a010-e27d81bda7f5")) __declspec(novtable) IGlobalizationPreferencesForUser : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_User(ABI::Windows::System::IUser **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Calendars(wfc::IVectorView<HSTRING> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Clocks(wfc::IVectorView<HSTRING> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Currencies(wfc::IVectorView<HSTRING> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Languages(wfc::IVectorView<HSTRING> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HomeGeographicRegion(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_WeekStartsOn(wg::DayOfWeek *Value) = 0;
    };

    struct __declspec(uuid("01bf4326-ed37-4e96-b0e9-c1340d1ea158")) __declspec(novtable) IGlobalizationPreferencesStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Calendars(wfc::IVectorView<HSTRING> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Clocks(wfc::IVectorView<HSTRING> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Currencies(wfc::IVectorView<HSTRING> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Languages(wfc::IVectorView<HSTRING> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HomeGeographicRegion(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_WeekStartsOn(wg::DayOfWeek *Value) = 0;
    };

    struct __declspec(uuid("fcce85f1-4300-4cd0-9cac-1a8e7b7e18f4")) __declspec(novtable) IGlobalizationPreferencesStatics2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE TrySetHomeGeographicRegion(HSTRING Region, boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE TrySetLanguages(wfc::IIterable<HSTRING> *LanguageTags, boolean *Result) = 0;
    };

    struct __declspec(uuid("1e059733-35f5-40d8-b9e8-aef3ef856fce")) __declspec(novtable) IGlobalizationPreferencesStatics3 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetForUser(ABI::Windows::System::IUser *User, wsu::IGlobalizationPreferencesForUser **Value) = 0;
    };
}

namespace ABI::Windows::Globalization::DateTimeFormatting
{
    struct __declspec(uuid("95eeca10-73e0-4e4b-a183-3d6ad0ba35ec")) __declspec(novtable) IDateTimeFormatter : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Languages(wfc::IVectorView<HSTRING> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_GeographicRegion(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Calendar(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Clock(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NumeralSystem(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_NumeralSystem(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Patterns(wfc::IVectorView<HSTRING> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Template(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE Format(wf::DateTime Value, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IncludeYear(wgd::YearFormat *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IncludeMonth(wgd::MonthFormat *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IncludeDayOfWeek(wgd::DayOfWeekFormat *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IncludeDay(wgd::DayFormat *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IncludeHour(wgd::HourFormat *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IncludeMinute(wgd::MinuteFormat *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IncludeSecond(wgd::SecondFormat *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ResolvedLanguage(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ResolvedGeographicRegion(HSTRING *Value) = 0;
    };

    struct __declspec(uuid("27c91a86-bdaa-4fd0-9e36-671d5aa5ee03")) __declspec(novtable) IDateTimeFormatter2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE FormatUsingTimeZone(wf::DateTime Datetime, HSTRING TimeZoneId, HSTRING *Result) = 0;
    };

    struct __declspec(uuid("ec8d8a53-1a2e-412d-8815-3b745fb1a2a0")) __declspec(novtable) IDateTimeFormatterFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateDateTimeFormatter(HSTRING FormatTemplate, wgd::IDateTimeFormatter **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateDateTimeFormatterLanguages(HSTRING FormatTemplate, wfc::IIterable<HSTRING> *Languages, wgd::IDateTimeFormatter **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateDateTimeFormatterContext(HSTRING FormatTemplate, wfc::IIterable<HSTRING> *Languages, HSTRING GeographicRegion, HSTRING Calendar, HSTRING Clock, wgd::IDateTimeFormatter **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateDateTimeFormatterDate(wgd::YearFormat YearFormat, wgd::MonthFormat MonthFormat, wgd::DayFormat DayFormat, wgd::DayOfWeekFormat DayOfWeekFormat, wgd::IDateTimeFormatter **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateDateTimeFormatterTime(wgd::HourFormat HourFormat, wgd::MinuteFormat MinuteFormat, wgd::SecondFormat SecondFormat, wgd::IDateTimeFormatter **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateDateTimeFormatterDateTimeLanguages(wgd::YearFormat YearFormat, wgd::MonthFormat MonthFormat, wgd::DayFormat DayFormat, wgd::DayOfWeekFormat DayOfWeekFormat, wgd::HourFormat HourFormat, wgd::MinuteFormat MinuteFormat, wgd::SecondFormat SecondFormat, wfc::IIterable<HSTRING> *Languages, wgd::IDateTimeFormatter **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateDateTimeFormatterDateTimeContext(wgd::YearFormat YearFormat, wgd::MonthFormat MonthFormat, wgd::DayFormat DayFormat, wgd::DayOfWeekFormat DayOfWeekFormat, wgd::HourFormat HourFormat, wgd::MinuteFormat MinuteFormat, wgd::SecondFormat SecondFormat, wfc::IIterable<HSTRING> *Languages, HSTRING GeographicRegion, HSTRING Calendar, HSTRING Clock, wgd::IDateTimeFormatter **Result) = 0;
    };

    struct __declspec(uuid("bfcde7c0-df4c-4a2e-9012-f47daf3f1212")) __declspec(novtable) IDateTimeFormatterStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_LongDate(wgd::IDateTimeFormatter **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LongTime(wgd::IDateTimeFormatter **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ShortDate(wgd::IDateTimeFormatter **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ShortTime(wgd::IDateTimeFormatter **Value) = 0;
    };
}

namespace ABI::Windows::Globalization::NumberFormatting
{
    struct __declspec(uuid("11730ca5-4b00-41b2-b332-73b12a497d54")) __declspec(novtable) ICurrencyFormatter : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Currency(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Currency(HSTRING Value) = 0;
    };

    struct __declspec(uuid("072c2f1d-e7ba-4197-920e-247c92f7dea6")) __declspec(novtable) ICurrencyFormatter2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Mode(wgn::CurrencyFormatterMode *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Mode(wgn::CurrencyFormatterMode Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE ApplyRoundingForCurrency(wgn::RoundingAlgorithm RoundingAlgorithm) = 0;
    };

    struct __declspec(uuid("86c7537e-b938-4aa2-84b0-2c33dc5b1450")) __declspec(novtable) ICurrencyFormatterFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateCurrencyFormatterCode(HSTRING CurrencyCode, wgn::ICurrencyFormatter **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateCurrencyFormatterCodeContext(HSTRING CurrencyCode, wfc::IIterable<HSTRING> *Languages, HSTRING GeographicRegion, wgn::ICurrencyFormatter **Result) = 0;
    };

    struct __declspec(uuid("0d018c9a-e393-46b8-b830-7a69c8f89fbb")) __declspec(novtable) IDecimalFormatterFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateDecimalFormatter(wfc::IIterable<HSTRING> *Languages, HSTRING GeographicRegion, wgn::INumberFormatter **Result) = 0;
    };

    struct __declspec(uuid("70a64ff8-66ab-4155-9da1-739e46764543")) __declspec(novtable) IIncrementNumberRounder : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_RoundingAlgorithm(wgn::RoundingAlgorithm *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_RoundingAlgorithm(wgn::RoundingAlgorithm Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Increment(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Increment(DOUBLE Value) = 0;
    };

    struct __declspec(uuid("a5007c49-7676-4db7-8631-1b6ff265caa9")) __declspec(novtable) INumberFormatter : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE FormatInt(INT64 Value, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE FormatUInt(UINT64 Value, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE FormatDouble(DOUBLE Value, HSTRING *Result) = 0;
    };

    struct __declspec(uuid("d4a8c1f0-80d0-4b0d-a89e-882c1e8f8310")) __declspec(novtable) INumberFormatter2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE FormatInt(INT64 Value, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE FormatUInt(UINT64 Value, HSTRING *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE FormatDouble(DOUBLE Value, HSTRING *Result) = 0;
    };

    struct __declspec(uuid("80332d21-aee1-4a39-baa2-07ed8c96daf6")) __declspec(novtable) INumberFormatterOptions : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Languages(wfc::IVectorView<HSTRING> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_GeographicRegion(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IntegerDigits(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IntegerDigits(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FractionDigits(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_FractionDigits(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsGrouped(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsGrouped(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsDecimalPointAlwaysDisplayed(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsDecimalPointAlwaysDisplayed(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NumeralSystem(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_NumeralSystem(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ResolvedLanguage(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ResolvedGeographicRegion(HSTRING *Value) = 0;
    };

    struct __declspec(uuid("e6659412-4a13-4a53-83a1-392fbe4cff9f")) __declspec(novtable) INumberParser : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE ParseInt(HSTRING Text, wf::IReference<INT64> **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE ParseUInt(HSTRING Text, wf::IReference<UINT64> **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE ParseDouble(HSTRING Text, wf::IReference<DOUBLE> **Result) = 0;
    };

    struct __declspec(uuid("5473c375-38ed-4631-b80c-ef34fc48b7f5")) __declspec(novtable) INumberRounder : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE RoundInt32(INT32 Value, INT32 *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE RoundUInt32(UINT32 Value, UINT32 *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE RoundInt64(INT64 Value, INT64 *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE RoundUInt64(UINT64 Value, UINT64 *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE RoundSingle(FLOAT Value, FLOAT *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE RoundDouble(DOUBLE Value, DOUBLE *Result) = 0;
    };

    struct __declspec(uuid("3b088433-646f-4efe-8d48-66eb2e49e736")) __declspec(novtable) INumberRounderOption : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_NumberRounder(wgn::INumberRounder **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_NumberRounder(wgn::INumberRounder *Value) = 0;
    };

    struct __declspec(uuid("28f5bc2c-8c23-4234-ad2e-fa5a3a426e9b")) __declspec(novtable) INumeralSystemTranslator : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Languages(wfc::IVectorView<HSTRING> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ResolvedLanguage(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NumeralSystem(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_NumeralSystem(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE TranslateNumerals(HSTRING Value, HSTRING *Result) = 0;
    };

    struct __declspec(uuid("9630c8da-36ef-4d88-a85c-6f0d98d620a6")) __declspec(novtable) INumeralSystemTranslatorFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Create(wfc::IIterable<HSTRING> *Languages, wgn::INumeralSystemTranslator **Result) = 0;
    };

    struct __declspec(uuid("b7828aef-fed4-4018-a6e2-e09961e03765")) __declspec(novtable) IPercentFormatterFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreatePercentFormatter(wfc::IIterable<HSTRING> *Languages, HSTRING GeographicRegion, wgn::INumberFormatter **Result) = 0;
    };

    struct __declspec(uuid("2b37b4ac-e638-4ed5-a998-62f6b06a49ae")) __declspec(novtable) IPermilleFormatterFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreatePermilleFormatter(wfc::IIterable<HSTRING> *Languages, HSTRING GeographicRegion, wgn::INumberFormatter **Result) = 0;
    };

    struct __declspec(uuid("fd1cdd31-0a3c-49c4-a642-96a1564f4f30")) __declspec(novtable) ISignedZeroOption : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsZeroSigned(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsZeroSigned(boolean Value) = 0;
    };

    struct __declspec(uuid("f5941bca-6646-4913-8c76-1b191ff94dfd")) __declspec(novtable) ISignificantDigitsNumberRounder : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_RoundingAlgorithm(wgn::RoundingAlgorithm *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_RoundingAlgorithm(wgn::RoundingAlgorithm Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SignificantDigits(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SignificantDigits(UINT32 Value) = 0;
    };

    struct __declspec(uuid("1d4dfcdd-2d43-4ee8-bbf1-c1b26a711a58")) __declspec(novtable) ISignificantDigitsOption : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_SignificantDigits(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SignificantDigits(INT32 Value) = 0;
    };
}

