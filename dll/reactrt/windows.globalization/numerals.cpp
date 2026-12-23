/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Numeral systems and digit translation
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.globalization.hpp"

namespace
{
    struct NumeralSystem
    {
        PCWSTR Name;
        UINT32 Zero;
    };

    /* Arab and ArabExt lead the table, the order Arabic script detection relies on */
    const NumeralSystem NumeralSystems[] =
    {
        { L"Arab", 0x0660 }, { L"ArabExt", 0x06F0 }, { L"Bali", 0x1B50 }, { L"Beng", 0x09E6 },
        { L"Brah", 0x11066 }, { L"Cham", 0xAA50 }, { L"Deva", 0x0966 }, { L"FullWide", 0xFF10 },
        { L"Gujr", 0x0AE6 }, { L"Guru", 0x0A66 }, { L"HaniDec", 0 }, { L"Java", 0xA9D0 },
        { L"Kali", 0xA900 }, { L"Khmr", 0x17E0 }, { L"Knda", 0x0CE6 }, { L"Lana", 0x1A80 },
        { L"LanaTham", 0x1A90 }, { L"Laoo", 0x0ED0 }, { L"Latn", 0x0030 }, { L"Lepc", 0x1C40 },
        { L"Limb", 0x1946 }, { L"MathBold", 0x1D7CE }, { L"MathDbl", 0x1D7D8 }, { L"MathSans", 0x1D7E2 },
        { L"MathSanb", 0x1D7EC }, { L"MathMono", 0x1D7F6 }, { L"Mlym", 0x0D66 }, { L"Mong", 0x1810 },
        { L"Mtei", 0xABF0 }, { L"Mymr", 0x1040 }, { L"MymrShan", 0x1090 }, { L"Nkoo", 0x07C0 },
        { L"Olck", 0x1C50 }, { L"Orya", 0x0B66 }, { L"Osma", 0x104A0 }, { L"Saur", 0xA8D0 },
        { L"Sund", 0x1BB0 }, { L"Talu", 0x19D0 }, { L"TamlDec", 0x0BE6 }, { L"Telu", 0x0C66 },
        { L"Thai", 0x0E50 }, { L"Tibt", 0x0F20 }, { L"Vaii", 0xA620 }, { L"ZmthBold", 0x1D7CE },
        { L"ZmthDbl", 0x1D7D8 }, { L"ZmthSans", 0x1D7E2 }, { L"ZmthSanb", 0x1D7EC }, { L"ZmthMono", 0x1D7F6 },
    };

    const WCHAR HanDigits[] = { 0x3007, 0x4E00, 0x4E8C, 0x4E09, 0x56DB, 0x4E94, 0x516D, 0x4E03, 0x516B, 0x4E5D, 0 };

    VOID
    AppendCodePoint(
        _Inout_ std::wstring &Text,
        _In_ UINT32 CodePoint)
    {
        if (CodePoint >= 0x10000)
        {
            CodePoint -= 0x10000;
            Text += (WCHAR)(0xD800 + (CodePoint >> 10));
            Text += (WCHAR)(0xDC00 + (CodePoint & 0x3FF));
        }
        else
        {
            Text += (WCHAR)CodePoint;
        }
    }

    std::wstring
    DigitsOf(
        _In_ const NumeralSystem &System)
    {
        std::wstring Digits;

        if (System.Zero == 0)
            return HanDigits;
        for (UINT32 Index = 0; Index < 10; Index++)
            AppendCodePoint(Digits, System.Zero + Index);
        return Digits;
    }

    /* Digit Value of a 10 or 20 unit digit string */
    std::wstring_view
    DigitAt(
        _In_ const std::wstring &Digits,
        _In_ unsigned Value)
    {
        size_t Width = Digits.size() / 10;

        return std::wstring_view(Digits).substr(Value * Width, Width);
    }

    bool
    IsArabicDigits(
        _In_ const std::wstring &Digits)
    {
        return !Digits.empty() && (Digits[0] == 0x0660 || Digits[0] == 0x06F0);
    }
}

bool
GlNumeralDigits(
    _In_ std::wstring_view Name,
    _Out_ std::wstring &Digits)
{
    Digits.clear();
    for (const NumeralSystem &System : NumeralSystems)
    {
        if (GlEqualNoCase(System.Name, Name))
        {
            Digits = DigitsOf(System);
            return true;
        }
    }
    return false;
}

/* The identifier of a digit string; Zzzz for one outside the table */
std::wstring
GlNumeralName(
    _In_ const std::wstring &Digits)
{
    for (const NumeralSystem &System : NumeralSystems)
    {
        if (DigitsOf(System) == Digits)
            return System.Name;
    }
    return L"Zzzz";
}

std::wstring
GlLocaleDigits(
    _In_ const GL_LOCALE &Locale)
{
    std::wstring Digits;
    DWORD Substitution = 1;

    if (GlNumeralDigits(GlUnicodeKeyword(Locale.Language, L"nu"), Digits))
        return Digits;
    if (GlLocaleNumber(Locale.Nls, LOCALE_IDIGITSUBSTITUTION, Substitution) && (Substitution == 0 || Substitution == 2))
    {
        Digits = GlLocaleString(Locale.Nls, LOCALE_SNATIVEDIGITS);
        if (Digits.size() == 10 || Digits.size() == 20)
            return Digits;
    }
    return L"0123456789";
}

/**
 * @brief
 * Replaces ASCII digits with Digits. Arabic digits also take the Arabic percent,
 * per mille, decimal and group signs next to digits.
 */
std::wstring
GlTranslateDigits(
    _In_ std::wstring_view Text,
    _In_ const std::wstring &Digits)
{
    std::wstring Result;
    bool Arabic = IsArabicDigits(Digits);
    auto IsAscii = [](WCHAR Ch) { return Ch >= L'0' && Ch <= L'9'; };

    if (Digits == L"0123456789" || Digits.size() < 10)
        return std::wstring(Text);
    for (size_t Index = 0; Index < Text.size(); Index++)
    {
        WCHAR Ch = Text[Index];
        bool NextDigit = Index + 1 < Text.size() && IsAscii(Text[Index + 1]);
        bool PreviousDigit = Index > 0 && IsAscii(Text[Index - 1]);

        if (IsAscii(Ch))
            Result += DigitAt(Digits, Ch - L'0');
        else if (Arabic && Ch == L'%' && (NextDigit || PreviousDigit))
            Result += (WCHAR)0x066A;
        else if (Arabic && Ch == 0x2030 && (NextDigit || PreviousDigit))
            Result += (WCHAR)0x0609;
        else if (Arabic && Ch == L',' && NextDigit)
            Result += (WCHAR)0x066C;
        else if (Arabic && Ch == L'.' && NextDigit)
            Result += (WCHAR)0x066B;
        else
            Result += Ch;
    }
    return Result;
}

std::wstring
GlFormatInteger(
    _In_ UINT64 Value,
    _In_ INT32 MinDigits,
    _In_ const std::wstring &Digits)
{
    std::wstring Ascii = std::to_wstring(Value);
    std::wstring Result;

    if (MinDigits > 0 && Ascii.size() < (size_t)MinDigits)
        Ascii.insert(0, MinDigits - Ascii.size(), L'0');
    if (Digits.size() != 10 && Digits.size() != 20)
        return Ascii;
    for (WCHAR Ch : Ascii)
        Result += DigitAt(Digits, Ch - L'0');
    return Result;
}

/**
 * @brief
 * Hebrew letter numerals: thousands are dropped, 15 and 16 are written 9+6 and 9+7,
 * a single letter takes a geresh and several take a gershayim before the last one.
 */
std::wstring
GlHebrewNumber(
    _In_ INT32 Value)
{
    static const WCHAR Hundreds[] = { 0x05E7, 0x05E8, 0x05E9, 0x05EA };
    static const WCHAR Tens[] = { 0x05D9, 0x05DB, 0x05DC, 0x05DE, 0x05E0, 0x05E1, 0x05E2, 0x05E4, 0x05E6 };
    static const WCHAR Ones[] = { 0x05D0, 0x05D1, 0x05D2, 0x05D3, 0x05D4, 0x05D5, 0x05D6, 0x05D7, 0x05D8 };
    std::wstring Letters;
    int Rest;

    if (Value <= 0)
        return std::to_wstring(Value);
    Rest = Value % 1000;
    if (Rest == 0)
        Rest = Value % 10000;
    while (Rest >= 400)
    {
        Letters += Hundreds[3];
        Rest -= 400;
    }
    if (Rest >= 100)
    {
        Letters += Hundreds[Rest / 100 - 1];
        Rest %= 100;
    }
    if (Rest == 15 || Rest == 16)
    {
        Letters += Ones[8];
        Letters += Ones[Rest - 10];
        Rest = 0;
    }
    if (Rest >= 10)
    {
        Letters += Tens[Rest / 10 - 1];
        Rest %= 10;
    }
    if (Rest > 0)
        Letters += Ones[Rest - 1];

    if (Letters.size() == 1)
        Letters += L'\'';
    else if (!Letters.empty())
        Letters.insert(Letters.size() - 1, 1, L'"');
    return Letters;
}
