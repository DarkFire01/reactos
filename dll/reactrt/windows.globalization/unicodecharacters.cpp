/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Data.Text.UnicodeCharacters statics
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "datatext.hpp"

#define DT_MAX_CODEPOINT 0x10FFFF

bool
DtInRanges(
    _In_reads_(Count) const DT_RANGE *Ranges,
    _In_ ULONG Count,
    _In_ UINT32 Codepoint)
{
    ULONG Low = 0;
    ULONG High = Count;

    while (Low < High)
    {
        ULONG Middle = Low + (High - Low) / 2;

        if (Codepoint < Ranges[Middle].First)
            High = Middle;
        else if (Codepoint > Ranges[Middle].Last)
            Low = Middle + 1;
        else
            return true;
    }
    return false;
}

UINT32
DtRangeValue(
    _In_reads_(Count) const DT_VALUE_RANGE *Ranges,
    _In_ ULONG Count,
    _In_ UINT32 Codepoint,
    _In_ UINT32 Default)
{
    ULONG Low = 0;
    ULONG High = Count;

    while (Low < High)
    {
        ULONG Middle = Low + (High - Low) / 2;

        if (Codepoint < Ranges[Middle].First)
            High = Middle;
        else if (Codepoint > Ranges[Middle].Last)
            Low = Middle + 1;
        else
            return Ranges[Middle].Value;
    }
    return Default;
}

bool
DtIsAlphabetic(
    _In_ UINT32 Codepoint)
{
    return DtInRanges(DtAlphabeticRanges, DtAlphabeticRangesCount, Codepoint);
}

bool
DtIsWhiteSpace(
    _In_ UINT32 Codepoint)
{
    return DtInRanges(DtWhiteSpaceRanges, DtWhiteSpaceRangesCount, Codepoint);
}

DT_BREAK_CLASS
DtBreakClassOf(
    _In_ UINT32 Codepoint)
{
    return static_cast<DT_BREAK_CLASS>(DtRangeValue(DtBreakRanges, DtBreakRangesCount, Codepoint, DtBreakOther));
}

namespace
{
    /* Every query clears its output first, and a value past U+10FFFF is rejected */
    HRESULT
    DtCheckCodepoint(
        _In_ UINT32 Codepoint)
    {
        if (Codepoint > DT_MAX_CODEPOINT)
            return GlOriginate(E_INVALIDARG, L"codepoint");
        return S_OK;
    }

    HRESULT
    DtAnswer(
        _In_ UINT32 Codepoint,
        _Out_ boolean *Value,
        _In_ bool (*Test)(UINT32))
    {
        if (!Value)
            return E_POINTER;
        *Value = FALSE;
        HRESULT Status = DtCheckCodepoint(Codepoint);
        if (FAILED(Status))
            return Status;
        *Value = Test(Codepoint) ? TRUE : FALSE;
        return S_OK;
    }

    class UnicodeCharacters final : public rt::ActivationFactory<UnicodeCharacters, wdt::IUnicodeCharactersStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Data.Text.UnicodeCharacters"; }

        STDMETHODIMP
        GetCodepointFromSurrogatePair(
            _In_ UINT32 HighSurrogate,
            _In_ UINT32 LowSurrogate,
            _Out_ UINT32 *Codepoint) override
        {
            if (!Codepoint)
                return E_POINTER;
            *Codepoint = 0;
            if (HighSurrogate < 0xD800 || HighSurrogate > 0xDBFF)
                return GlOriginate(E_INVALIDARG, L"highSurrogate");
            if (LowSurrogate < 0xDC00 || LowSurrogate > 0xDFFF)
                return GlOriginate(E_INVALIDARG, L"lowSurrogate");
            *Codepoint = 0x10000 + ((HighSurrogate - 0xD800) << 10) + (LowSurrogate - 0xDC00);
            return S_OK;
        }

        STDMETHODIMP
        GetSurrogatePairFromCodepoint(
            _In_ UINT32 Codepoint,
            _Out_ WCHAR *HighSurrogate,
            _Out_ WCHAR *LowSurrogate) override
        {
            if (!HighSurrogate || !LowSurrogate)
                return E_POINTER;
            *HighSurrogate = 0;
            *LowSurrogate = 0;
            if (Codepoint < 0x10000 || Codepoint > DT_MAX_CODEPOINT)
                return GlOriginate(E_INVALIDARG, L"codepoint");
            UINT32 Offset = Codepoint - 0x10000;
            *HighSurrogate = static_cast<WCHAR>(0xD800 + (Offset >> 10));
            *LowSurrogate = static_cast<WCHAR>(0xDC00 + (Offset & 0x3FF));
            return S_OK;
        }

        STDMETHODIMP
        IsHighSurrogate(
            _In_ UINT32 Codepoint,
            _Out_ boolean *Value) override
        {
            return DtAnswer(Codepoint, Value, [](UINT32 Code) { return Code >= 0xD800 && Code <= 0xDBFF; });
        }

        STDMETHODIMP
        IsLowSurrogate(
            _In_ UINT32 Codepoint,
            _Out_ boolean *Value) override
        {
            return DtAnswer(Codepoint, Value, [](UINT32 Code) { return Code >= 0xDC00 && Code <= 0xDFFF; });
        }

        STDMETHODIMP
        IsSupplementary(
            _In_ UINT32 Codepoint,
            _Out_ boolean *Value) override
        {
            return DtAnswer(Codepoint, Value, [](UINT32 Code) { return Code >= 0x10000; });
        }

        /* U+FDD0..U+FDEF and the last two code points of every plane */
        STDMETHODIMP
        IsNoncharacter(
            _In_ UINT32 Codepoint,
            _Out_ boolean *Value) override
        {
            return DtAnswer(Codepoint, Value, [](UINT32 Code) { return (Code >= 0xFDD0 && Code <= 0xFDEF) || (Code & 0xFFFE) == 0xFFFE; });
        }

        STDMETHODIMP
        IsWhitespace(
            _In_ UINT32 Codepoint,
            _Out_ boolean *Value) override
        {
            return DtAnswer(Codepoint, Value, DtIsWhiteSpace);
        }

        STDMETHODIMP
        IsAlphabetic(
            _In_ UINT32 Codepoint,
            _Out_ boolean *Value) override
        {
            return DtAnswer(Codepoint, Value, DtIsAlphabetic);
        }

        STDMETHODIMP
        IsCased(
            _In_ UINT32 Codepoint,
            _Out_ boolean *Value) override
        {
            return DtAnswer(Codepoint, Value, [](UINT32 Code) { return DtInRanges(DtCasedRanges, DtCasedRangesCount, Code); });
        }

        STDMETHODIMP
        IsUppercase(
            _In_ UINT32 Codepoint,
            _Out_ boolean *Value) override
        {
            return DtAnswer(Codepoint, Value, [](UINT32 Code) { return DtInRanges(DtUppercaseRanges, DtUppercaseRangesCount, Code); });
        }

        STDMETHODIMP
        IsLowercase(
            _In_ UINT32 Codepoint,
            _Out_ boolean *Value) override
        {
            return DtAnswer(Codepoint, Value, [](UINT32 Code) { return DtInRanges(DtLowercaseRanges, DtLowercaseRangesCount, Code); });
        }

        STDMETHODIMP
        IsIdStart(
            _In_ UINT32 Codepoint,
            _Out_ boolean *Value) override
        {
            return DtAnswer(Codepoint, Value, [](UINT32 Code) { return DtInRanges(DtIdStartRanges, DtIdStartRangesCount, Code); });
        }

        STDMETHODIMP
        IsIdContinue(
            _In_ UINT32 Codepoint,
            _Out_ boolean *Value) override
        {
            return DtAnswer(Codepoint, Value, [](UINT32 Code) { return DtInRanges(DtIdContinueRanges, DtIdContinueRangesCount, Code); });
        }

        STDMETHODIMP
        IsGraphemeBase(
            _In_ UINT32 Codepoint,
            _Out_ boolean *Value) override
        {
            return DtAnswer(Codepoint, Value, [](UINT32 Code) { return DtInRanges(DtGraphemeBaseRanges, DtGraphemeBaseRangesCount, Code); });
        }

        STDMETHODIMP
        IsGraphemeExtend(
            _In_ UINT32 Codepoint,
            _Out_ boolean *Value) override
        {
            return DtAnswer(Codepoint, Value, [](UINT32 Code) { return DtInRanges(DtGraphemeExtendRanges, DtGraphemeExtendRangesCount, Code); });
        }

        STDMETHODIMP
        GetNumericType(
            _In_ UINT32 Codepoint,
            _Out_ wdt::UnicodeNumericType *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = wdt::UnicodeNumericType_None;
            HRESULT Status = DtCheckCodepoint(Codepoint);
            if (FAILED(Status))
                return Status;
            *Value = static_cast<wdt::UnicodeNumericType>(DtRangeValue(DtNumericRanges, DtNumericRangesCount, Codepoint, wdt::UnicodeNumericType_None));
            return S_OK;
        }

        STDMETHODIMP
        GetGeneralCategory(
            _In_ UINT32 Codepoint,
            _Out_ wdt::UnicodeGeneralCategory *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = wdt::UnicodeGeneralCategory_UppercaseLetter;
            HRESULT Status = DtCheckCodepoint(Codepoint);
            if (FAILED(Status))
                return Status;
            *Value = static_cast<wdt::UnicodeGeneralCategory>(
                DtRangeValue(DtCategoryRanges, DtCategoryRangesCount, Codepoint, wdt::UnicodeGeneralCategory_NotAssigned));
            return S_OK;
        }
    };
}

HRESULT
GlCreateUnicodeCharactersFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<UnicodeCharacters>(Factory);
}
