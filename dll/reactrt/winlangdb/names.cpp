/*
 * PROJECT:     ReactOS Languages Database
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Display names from NLS and user locale string ordering
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "winlangdb.hpp"

#define WLD_TIBETAN_ZANG    0x85CF
#define WLD_ZANG_SORT_KEY   0x81D3

static const WCHAR WldPrivateUseName[] = L"Private Use";

std::wstring
WldLocaleName(
    _In_ PCWSTR Tag,
    _In_ LCTYPE Type)
{
    std::wstring Name;
    INT Length;

    if (!*Tag)
        return Name;

    Length = GetLocaleInfoEx(Tag, Type, NULL, 0);
    if (Length <= 1)
        return Name;

    Name.resize(Length);
    Length = GetLocaleInfoEx(Tag, Type, &Name[0], Length);
    if (Length <= 1)
        return std::wstring();

    Name.resize(Length - 1);
    return Name;
}

std::wstring
WldInvariantLanguageName(
    _In_ ULONGLONG CompactTag)
{
    ULONG Language = WLD_TAG_LANGUAGE(CompactTag);
    std::wstring LanguageTag;
    std::wstring Name;

    if (Language - WLD_PRIVATE_LANGUAGE_FIRST < WLD_PRIVATE_LANGUAGE_COUNT)
        return std::wstring(WldPrivateUseName);

    /* The invariant name depends only on the language subtag */
    LanguageTag = WldTagFromCompactTag(CompactTag & (0x3FFFULL << 24));
    Name = WldLocaleName(LanguageTag.c_str(), LOCALE_SENGLISHLANGUAGENAME);
    if (Name.empty())
        return LanguageTag;
    return Name;
}

PCWSTR
WldScriptName(
    _In_ ULONG ScriptIndex)
{
    if (ScriptIndex - 1 >= WLD_SCRIPT_COUNT - 1)
        ScriptIndex = WLD_SCRIPT_COMMON;
    return WldScripts[ScriptIndex].Name;
}

static
BOOLEAN
WldIsKana(
    _In_ WCHAR Char)
{
    return (WCHAR)(Char - 0x3040) <= 0xBF;
}

INT
WldCompareUserLocale(
    _In_ const std::wstring &String1,
    _In_ const std::wstring &String2)
{
    PCWSTR First = String1.c_str();
    PCWSTR Second = String2.c_str();
    INT FirstLength = (INT)String1.size();
    INT SecondLength = (INT)String2.size();
    static const WCHAR ZangKey[] = { WLD_ZANG_SORT_KEY, UNICODE_NULL };
    INT Result;

    if (*First != WLD_TIBETAN_ZANG && *Second != WLD_TIBETAN_ZANG)
    {
        /* Japanese UI lists kana names after everything else */
        if ((WldIsKana(*First) || WldIsKana(*Second)) &&
            (LocaleNameToLCID(NULL, 0) & 0x3FF) == LANG_JAPANESE)
        {
            if (!WldIsKana(*Second))
                return 1;
            if (!WldIsKana(*First))
                return -1;
        }
    }
    else
    {
        LCID UserLcid = LocaleNameToLCID(NULL, 0);

        /* Chinese (PRC and Singapore) sorts the Tibetan name by its pinyin key */
        if (((LANGID)UserLcid == 0x0804 || (LANGID)UserLcid == 0x1004))
        {
            if (*First == WLD_TIBETAN_ZANG)
            {
                if (*Second == WLD_ZANG_SORT_KEY)
                    return -1;
                if (*Second != WLD_TIBETAN_ZANG)
                {
                    First = ZangKey;
                    FirstLength = 1;
                }
            }
            else
            {
                if (*First == WLD_ZANG_SORT_KEY)
                    return 1;
                Second = ZangKey;
                SecondLength = 1;
            }
        }
    }

    Result = CompareStringEx(NULL, 0, First, FirstLength, Second, SecondLength, NULL, NULL, 0);
    if (!Result)
    {
        HRESULT hr = WldResultFromLastError();

        WldThrow(SUCCEEDED(hr) ? E_FAIL : hr);
    }
    return Result - CSTR_EQUAL;
}
