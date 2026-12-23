/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Activation entry points of Windows.Globalization.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.globalization.hpp"

namespace
{
    const rt::ClassEntry GlClasses[] = {
        { L"Windows.Data.Text.SelectableWordsSegmenter", GlCreateSelectableWordsSegmenterFactory },
        { L"Windows.Data.Text.TextConversionGenerator", GlCreateTextConversionGeneratorFactory },
        { L"Windows.Data.Text.TextPredictionGenerator", GlCreateTextPredictionGeneratorFactory },
        { L"Windows.Data.Text.TextReverseConversionGenerator", GlCreateTextReverseConversionGeneratorFactory },
        { L"Windows.Data.Text.UnicodeCharacters", GlCreateUnicodeCharactersFactory },
        { L"Windows.Data.Text.WordsSegmenter", GlCreateWordsSegmenterFactory },
        { L"Windows.Globalization.ApplicationLanguages", GlCreateApplicationLanguagesFactory },
        { L"Windows.Globalization.ApplicationLanguagesBrokered", GlCreateApplicationLanguagesBrokeredFactory },
        { L"Windows.Globalization.Calendar", GlCreateCalendarFactory },
        { L"Windows.Globalization.CalendarIdentifiers", GlCreateCalendarIdentifiersFactory },
        { L"Windows.Globalization.ClockIdentifiers", GlCreateClockIdentifiersFactory },
        { L"Windows.Globalization.Collation.CharacterGroupings", GlCreateCharacterGroupingsFactory },
        { L"Windows.Globalization.CurrencyAmount", GlCreateCurrencyAmountFactory },
        { L"Windows.Globalization.CurrencyIdentifiers", GlCreateCurrencyIdentifiersFactory },
        { L"Windows.Globalization.DateTimeFormatting.DateTimeFormatter", GlCreateDateTimeFormatterFactory },
        { L"Windows.Globalization.GeographicRegion", GlCreateGeographicRegionFactory },
        { L"Windows.Globalization.Language", GlCreateLanguageFactory },
        { L"Windows.Globalization.NumberFormatting.CurrencyFormatter", GlCreateCurrencyFormatterFactory },
        { L"Windows.Globalization.NumberFormatting.DecimalFormatter", GlCreateDecimalFormatterFactory },
        { L"Windows.Globalization.NumberFormatting.IncrementNumberRounder", GlCreateIncrementRounderFactory },
        { L"Windows.Globalization.NumberFormatting.NumeralSystemTranslator", GlCreateNumeralTranslatorFactory },
        { L"Windows.Globalization.NumberFormatting.PercentFormatter", GlCreatePercentFormatterFactory },
        { L"Windows.Globalization.NumberFormatting.PermilleFormatter", GlCreatePermilleFormatterFactory },
        { L"Windows.Globalization.NumberFormatting.SignificantDigitsNumberRounder", GlCreateSignificantRounderFactory },
        { L"Windows.Globalization.NumeralSystemIdentifiers", GlCreateNumeralIdentifiersFactory },
        { L"Windows.System.UserProfile.GlobalizationPreferences", GlCreatePreferencesFactory },
        { L"Windows.System.UserProfile.GlobalizationPreferencesBrokered", GlCreatePreferencesBrokeredFactory },
    };
}

extern "C"
HRESULT
WINAPI
DllGetActivationFactory(
    _In_ HSTRING ClassId,
    _Outptr_ IActivationFactory **Factory)
{
    return rt::GetActivationFactory(GlClasses, ClassId, Factory);
}

extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    return rt::CanUnloadNow();
}

/* Every class is a Windows Runtime class; there is no classic COM class to hand out */
extern "C"
HRESULT
WINAPI
DllGetClassObject(
    _In_ REFCLSID Clsid,
    _In_ REFIID Iid,
    _Outptr_ LPVOID *Object)
{
    UNREFERENCED_PARAMETER(Clsid);
    UNREFERENCED_PARAMETER(Iid);
    if (!Object)
        return E_POINTER;
    *Object = nullptr;
    return CLASS_E_CLASSNOTAVAILABLE;
}
