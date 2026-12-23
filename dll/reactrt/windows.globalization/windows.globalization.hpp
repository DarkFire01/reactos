/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of Windows.Globalization.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <winnls.h>
#include <winreg.h>
#include <winuser.h>
#include <wctype.h>
#include <objbase.h>
#include <roapi.h>
#include <winstring.h>
#include <restrictederrorinfo.h>
/* roerrorapi.h has no C linkage block of its own */
extern "C" {
#include <roerrorapi.h>
}

#include "abi.hpp"

#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>

using GL_STRINGS = std::vector<std::wstring>;

/* NLS values older headers lack */
#ifndef LOCALE_ICONSTRUCTEDLOCALE
#define LOCALE_ICONSTRUCTEDLOCALE 0x0000007D
#endif

/* 100ns units between 0001-01-01 and 1601-01-01, the DateTime epoch */
#define GL_TICKS_TO_1601        504911232000000000LL
#define GL_TICKS_PER_DAY        864000000000LL
#define GL_TICKS_PER_SECOND     10000000LL

/* Activation factories, one per class */
HRESULT GlCreateLanguageFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreateApplicationLanguagesFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreateApplicationLanguagesBrokeredFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreatePreferencesFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreatePreferencesBrokeredFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreateCalendarIdentifiersFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreateClockIdentifiersFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreateNumeralIdentifiersFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreateCurrencyIdentifiersFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreateGeographicRegionFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreateCurrencyAmountFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreateCalendarFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreateDateTimeFormatterFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreateDecimalFormatterFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreatePercentFormatterFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreatePermilleFormatterFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreateCurrencyFormatterFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreateIncrementRounderFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreateSignificantRounderFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreateNumeralTranslatorFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreateWordsSegmenterFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreateSelectableWordsSegmenterFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreateUnicodeCharactersFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreateTextConversionGeneratorFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreateTextPredictionGeneratorFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreateTextReverseConversionGeneratorFactory(IActivationFactory **Factory) noexcept;
HRESULT GlCreateCharacterGroupingsFactory(IActivationFactory **Factory) noexcept;

/* Records Name with the error, as the RoOriginateError calls of Windows do */
HRESULT
GlOriginate(
    _In_ HRESULT Status,
    _In_ PCWSTR Name) noexcept;

/* String lists handed out as IVectorView<String> or IVector<String> */
HRESULT
GlCreateStringView(
    _In_ const GL_STRINGS &Items,
    _Outptr_ wfc::IVectorView<HSTRING> **View) noexcept;

HRESULT
GlCreateStringVector(
    _In_ const GL_STRINGS &Items,
    _Outptr_ wfc::IVector<HSTRING> **Vector) noexcept;

HRESULT
GlReadStrings(
    _In_ wfc::IIterable<HSTRING> *Source,
    _Out_ GL_STRINGS &Items) noexcept;

/* Reads a language list argument: null is E_POINTER, an empty or malformed one E_INVALIDARG */
HRESULT
GlReadLanguages(
    _In_opt_ wfc::IIterable<HSTRING> *Source,
    _Out_ GL_STRINGS &Items) noexcept;

bool
GlEqualNoCase(
    _In_ std::wstring_view Left,
    _In_ std::wstring_view Right) noexcept;

/* BCP 47 tags, bcp47.cpp */
struct GL_TAG
{
    std::wstring Language;
    std::wstring Script;
    std::wstring Region;
    GL_STRINGS Variants;
    std::vector<std::pair<WCHAR, std::wstring>> Extensions;
    std::wstring PrivateUse;
    bool Grandfathered = false;
};

bool
GlParseTag(
    _In_ std::wstring_view Text,
    _Out_ GL_TAG &Tag);

bool
GlIsWellFormedTag(
    _In_ std::wstring_view Text);

/* The canonical form of a tag, empty when it is not well formed */
std::wstring
GlNormalizeTag(
    _In_ std::wstring_view Text);

/* The types of one -u- key, empty when absent */
std::wstring
GlUnicodeKeyword(
    _In_ std::wstring_view Text,
    _In_ std::wstring_view Key);

std::wstring
GlRemoveUnicodeExtension(
    _In_ std::wstring_view Text);

/* Rebuilds the -u- extension of a tag keeping only the keywords given */
std::wstring
GlReplaceUnicodeExtension(
    _In_ std::wstring_view Text,
    _In_ const std::vector<std::pair<std::wstring, std::wstring>> &Keywords);

std::wstring
GlNeutralForm(
    _In_ std::wstring_view Text);

std::wstring
GlMuiForm(
    _In_ std::wstring_view Text);

std::wstring
GlScriptOf(
    _In_ std::wstring_view Text);

/* The user language profile, normalized and without duplicates */
GL_STRINGS
GlUserLanguages(VOID);

/* Locale selection and NLS data, locale.cpp */
struct GL_LOCALE
{
    std::wstring Language;
    std::wstring Nls;
};

HRESULT
GlBestLocale(
    _In_ const GL_STRINGS &Languages,
    _Out_ GL_LOCALE &Locale);

HRESULT
GlBestCalendarLocale(
    _In_ const GL_STRINGS &Languages,
    _In_ CALID Calendar,
    _Out_ GL_LOCALE &Locale);

std::wstring
GlLocaleString(
    _In_ const std::wstring &Nls,
    _In_ LCTYPE Type);

bool
GlLocaleNumber(
    _In_ const std::wstring &Nls,
    _In_ LCTYPE Type,
    _Out_ DWORD &Value);

/* All values of one CALTYPE, the user override first for the user's own locale and calendar */
GL_STRINGS
GlCalendarValues(
    _In_ const std::wstring &Nls,
    _In_ CALID Calendar,
    _In_ CALTYPE Type);

bool
GlLocaleSupportsCalendar(
    _In_ const std::wstring &Nls,
    _In_ CALID Calendar);

CALID
GlDefaultCalendar(
    _In_ const GL_LOCALE &Locale);

/* Calendar identifier strings; -1 for an unknown one */
CALID
GlCalendarFromName(
    _In_ std::wstring_view Name);

PCWSTR
GlCalendarName(
    _In_ CALID Calendar);

bool
GlIs24HourPicture(
    _In_ std::wstring_view Picture);

/* ResolvedLanguage of a formatter: -u-ca and -u-nu survive only when they are in effect */
std::wstring
GlResolvedLanguage(
    _In_ const GL_LOCALE &Locale,
    _In_ CALID Calendar,
    _In_ std::wstring_view Numerals);

/* CALID of a CLDR calendar type such as gregory or islamicc; -1 when unknown */
CALID
GlCalendarFromCldr(
    _In_ std::wstring_view Type);

/* Regions, region.cpp */
bool
GlIsSupportedRegion(
    _In_ std::wstring_view Code);

std::wstring
GlUserRegionCode(VOID);

GL_STRINGS
GlCurrenciesInUse(
    _In_ std::wstring_view Code);

/* Numeral systems, numerals.cpp */
bool
GlNumeralDigits(
    _In_ std::wstring_view Name,
    _Out_ std::wstring &Digits);

std::wstring
GlNumeralName(
    _In_ const std::wstring &Digits);

/* The digits a locale formats with: its -u-nu- system, else what digit substitution picks */
std::wstring
GlLocaleDigits(
    _In_ const GL_LOCALE &Locale);

std::wstring
GlTranslateDigits(
    _In_ std::wstring_view Text,
    _In_ const std::wstring &Digits);

/* Writes Value in Digits, padded with zeros to MinDigits */
std::wstring
GlFormatInteger(
    _In_ UINT64 Value,
    _In_ INT32 MinDigits,
    _In_ const std::wstring &Digits);

/* Hebrew letter numerals as the Hebrew calendar writes them */
std::wstring
GlHebrewNumber(
    _In_ INT32 Value);

/* Time zones, timezone.cpp */
struct GL_ZONE
{
    DYNAMIC_TIME_ZONE_INFORMATION Info;
    std::wstring Id;
    INT32 FirstYear = 0;
    std::vector<TIME_ZONE_INFORMATION> Years;
};

/* Gregorian dates as fixed days, day 0 being 0001-01-01 */
INT64
GlFixedFromGregorian(
    _In_ INT32 Year,
    _In_ INT32 Month,
    _In_ INT32 Day);

VOID
GlGregorianFromFixed(
    _In_ INT64 Fixed,
    _Out_ INT32 &Year,
    _Out_ INT32 &Month,
    _Out_ INT32 &Day);

bool
GlIsGregorianLeap(
    _In_ INT32 Year);

INT32
GlGregorianMonthDays(
    _In_ INT32 Year,
    _In_ INT32 Month);

HRESULT
GlDefaultZone(
    _Out_ GL_ZONE &Zone);

HRESULT
GlFindZone(
    _In_ std::wstring_view Id,
    _Out_ GL_ZONE &Zone);

/* Local ticks since 0001-01-01 for UTC ticks since 0001-01-01 */
INT64
GlLocalFromUtc(
    _In_ const GL_ZONE &Zone,
    _In_ INT64 Utc,
    _Out_opt_ bool *Daylight);

/* UTC for local ticks; a skipped time moves Forward or back, an ambiguous one takes the Second occurrence on request */
INT64
GlUtcFromLocal(
    _In_ const GL_ZONE &Zone,
    _In_ INT64 Local,
    _In_ bool Forward,
    _In_ bool Second);

/* Calendar objects the formatters build, calendar.cpp */
HRESULT
GlCreateCalendar(
    _In_ const GL_STRINGS &Languages,
    _In_opt_ PCWSTR Calendar,
    _In_opt_ PCWSTR Clock,
    _Outptr_ wg::ICalendar **Result) noexcept;
