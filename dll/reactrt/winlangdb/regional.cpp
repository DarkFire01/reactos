/*
 * PROJECT:     ReactOS Languages Database
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Locale pairing and regional format list
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "winlangdb.hpp"

#include <unordered_set>

static
BOOLEAN
WldIsProperLocaleName(
    _In_ PCWSTR Name,
    _In_ BOOLEAN UseLcid)
{
    WCHAR Resolved[WLD_LOCALE_BUFFER] = { 0 };

    if (UseLcid)
    {
        LANGID Primary = (LANGID)(LocaleNameToLCID(Name, 0) & 0x3FF);

        return Primary != 0 && Primary != LANG_INVARIANT;
    }

    return ResolveLocaleName(Name, Resolved, ARRAYSIZE(Resolved)) > 0 &&
           CompareStringOrdinal(Name, -1, Resolved, -1, TRUE) == CSTR_EQUAL;
}

/* Builds language-region, walking up the language parents until NLS knows the pair */
static
HRESULT
WldPairLanguageAndRegion(
    _In_opt_ PCWSTR Language,
    _In_opt_ PCWSTR Region,
    _In_ BOOLEAN UseLcid,
    _Out_writes_(WLD_LOCALE_BUFFER) PWSTR Locale)
{
    WCHAR Name[WLD_LOCALE_BUFFER] = { 0 };
    WCHAR Parent[WLD_LOCALE_BUFFER] = { 0 };
    DWORD SavedError;
    HRESULT hr;

    if (!Language || !*Language)
        return E_INVALIDARG;

    if (wcsnlen(Language, 4) == 4 && CompareStringOrdinal(L"qps-", 4, Language, 4, TRUE) == CSTR_EQUAL)
        hr = StringCchCopyW(Name, ARRAYSIZE(Name), Language);
    else
        hr = StringCchPrintfW(Name, ARRAYSIZE(Name), L"%s-%s", Language, Region);
    if (FAILED(hr))
        return hr;

    if (WldIsProperLocaleName(Name, UseLcid))
    {
        hr = StringCchCopyW(Locale, WLD_LOCALE_BUFFER, Name);
        return FAILED(hr) ? hr : S_OK;
    }

    SavedError = GetLastError();
    if (!GetLocaleInfoEx(Language, LOCALE_SPARENT, Parent, ARRAYSIZE(Parent)) || !Parent[0])
    {
        if (SavedError != GetLastError())
            SetLastError(SavedError);
        return WLD_E_NO_MATCH;
    }

    hr = WldPairLanguageAndRegion(Parent, Region, UseLcid, Locale);
    return FAILED(hr) ? hr : S_OK;
}

static
HRESULT
WldRequireFlag(
    _In_ ULONG Flag,
    _In_ BOOLEAN Satisfied,
    _In_ BOOLEAN Resolve)
{
    if (!Flag || Satisfied)
        return S_OK;
    return Resolve ? S_FALSE : WLD_E_NO_MATCH;
}

static
HRESULT
WldResolveInto(
    _In_ PCWSTR Language,
    _Out_writes_(WLD_LOCALE_BUFFER) PWSTR Locale,
    _Outptr_ PWSTR *Result)
{
    if (!ResolveLocaleName(Language, Locale, WLD_LOCALE_BUFFER))
        return WldResultFromLastError();

    *Result = WldTaskStringFromString(Locale);
    return S_FALSE;
}

extern "C"
HRESULT
WINAPI
GetLocaleFromLanguageAndRegion(
    _In_opt_ PCWSTR Language,
    _In_opt_ PCWSTR Region,
    _In_ ULONG Flags,
    _Outptr_result_maybenull_ PWSTR *Locale)
{
    WCHAR Name[WLD_LOCALE_BUFFER] = { 0 };
    BOOLEAN Resolve = (Flags & WLD_PAIR_RESOLVE) != 0;
    HRESULT ValidHr;
    HRESULT ContentHr;
    DWORD HasContent = 0;
    BOOLEAN Valid;
    HRESULT hr;

    *Locale = NULL;
    if (!Language || !Region)
        return E_INVALIDARG;

    try
    {
        hr = WldPairLanguageAndRegion(Language, Region, (Flags & WLD_PAIR_USE_LCID) != 0, Name);
        if (hr == WLD_E_NO_MATCH && Resolve)
        {
            /* No pairing exists, so fall back to what NLS resolves the language to */
            if (ResolveLocaleName(Language, Name, ARRAYSIZE(Name)))
            {
                hr = Name[0] ? S_FALSE : WLD_E_NO_MATCH;
            }
            else
            {
                hr = WldResultFromLastError();
                if (FAILED(hr))
                    return hr;
            }
        }

        if (hr == S_FALSE)
        {
            if (!Resolve)
                return S_OK;
            *Locale = WldTaskStringFromString(Name);
            return S_FALSE;
        }
        if (FAILED(hr))
            return hr;
        if (hr != S_OK)
            return S_OK;

        Valid = WldIsValid(Name);
        if (FAILED(LanguagesDatabaseHasLocalizedContent(Name, &HasContent)))
            HasContent = 0;

        ValidHr = WldRequireFlag(Flags & WLD_PAIR_REQUIRE_VALID, Valid, Resolve);
        ContentHr = WldRequireFlag(Flags & WLD_PAIR_REQUIRE_CONTENT, HasContent != 0, Resolve);
        if (FAILED(ValidHr) || FAILED(ContentHr))
            return WLD_E_NO_MATCH;

        if (ValidHr == S_FALSE || ContentHr == S_FALSE)
            return WldResolveInto(Language, Name, Locale);

        *Locale = WldTaskStringFromString(Name);
        return S_OK;
    }
    catch (...)
    {
        return WldCaughtResult();
    }
}

static
std::vector<std::wstring>
WldGetCustomLocales(VOID)
{
    std::vector<std::wstring> Locales;

    auto Collect = [](LPWSTR Name, DWORD Flags, LPARAM Context) -> BOOL
    {
        UNREFERENCED_PARAMETER(Flags);
        ((std::vector<std::wstring> *)Context)->push_back(Name);
        return TRUE;
    };

    if (!EnumSystemLocalesEx(Collect, LOCALE_SUPPLEMENTAL, (LPARAM)&Locales, NULL))
    {
        HRESULT hr = WldResultFromLastError();

        WldThrow(SUCCEEDED(hr) ? E_FAIL : hr);
    }
    return Locales;
}

/* User locale first, then the paired locale, custom locales and the relevant locales */
static
std::wstring
WldBuildRegionalFormatList(
    _In_ const std::wstring &PairedLocale,
    _In_ const std::wstring &RelevantLocales,
    _In_ const std::vector<std::wstring> &CustomLocales,
    _In_ const std::wstring &UserLocale,
    _In_ WCHAR Delimiter)
{
    std::unordered_set<std::wstring> Seen;
    std::vector<std::wstring> Items;

    Items.push_back(UserLocale);
    Seen.insert(UserLocale);

    if (Seen.insert(PairedLocale).second)
        Items.push_back(PairedLocale);

    for (const std::wstring &Custom : CustomLocales)
    {
        if (Seen.insert(Custom).second)
            Items.push_back(Custom);
    }

    for (const std::wstring &Relevant : WldSplitList(RelevantLocales.c_str(), Delimiter))
    {
        if (Seen.find(Relevant) == Seen.end())
            Items.push_back(Relevant);
    }
    return WldJoinList(Items, Delimiter);
}

extern "C"
HRESULT
WINAPI
GetRegionalFormatList(
    _In_opt_ PCWSTR Language,
    _In_opt_ PCWSTR Region,
    _In_opt_ PCWSTR LanguageTags,
    _In_ WCHAR Delimiter,
    _In_ ULONG Flags,
    _In_ ULONG RelevantFlags,
    _Outptr_result_maybenull_ PWSTR *Formats)
{
    WCHAR UserLocale[WLD_LOCALE_BUFFER] = { 0 };
    WldTaskString Paired;
    WldTaskString Relevant;
    std::wstring PairedLocale;
    std::wstring RelevantLocales;
    HRESULT hr;

    *Formats = NULL;
    if (Delimiter == L'-' || !Delimiter ||
        (Delimiter >= L'0' && Delimiter <= L'9') ||
        (Delimiter >= L'A' && Delimiter <= L'Z') ||
        (Delimiter >= L'a' && Delimiter <= L'z'))
    {
        return E_INVALIDARG;
    }

    try
    {
        hr = GetLocaleFromLanguageAndRegion(Language, Region, Flags & 0xFE, Paired.Put());
        if (FAILED(hr))
        {
            if (hr != WLD_E_NO_MATCH)
                return hr;
        }
        else if (Paired.Get())
        {
            PairedLocale = Paired.Get();
        }

        hr = GetRelevantLocalesFromLanguageTags(LanguageTags, Delimiter, RelevantFlags, Relevant.Put());
        if (FAILED(hr))
        {
            if (hr != WLD_E_NO_MATCH)
                return hr;
        }
        else if (Relevant.Get())
        {
            RelevantLocales = Relevant.Get();
        }

        std::vector<std::wstring> CustomLocales = WldGetCustomLocales();

        if (!GetUserDefaultLocaleName(UserLocale, ARRAYSIZE(UserLocale)))
            return WldResultFromLastError();

        std::wstring List = WldBuildRegionalFormatList(PairedLocale, RelevantLocales, CustomLocales,
                                                       UserLocale, Delimiter);
        *Formats = WldTaskStringFromString(List.c_str());
    }
    catch (...)
    {
        return WldCaughtResult();
    }
    return S_OK;
}
