/*
 * PROJECT:     ReactOS BCP47 Language Classes
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     BCP47 tag exports
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "bcp47core.hpp"
#include <shlwapi.h>
#include <algorithm>

#define LANG_ID_ZH_SCRIPT_ETHI 40
#define LANG_ID_TI 166

PCWSTR
LtRawString(
    _In_opt_ HSTRING Text,
    _Out_opt_ UINT32 *Length)
{
    return WindowsGetStringRawBuffer(Text, Length);
}

BOOLEAN
LtHasEmbeddedNull(
    _In_opt_ HSTRING Text)
{
    BOOL Embedded = FALSE;

    WindowsStringHasEmbeddedNull(Text, &Embedded);
    return Embedded != FALSE;
}

HRESULT
LtMakeHString(
    _In_ const std::wstring &Text,
    _Outptr_result_maybenull_ HSTRING *Out)
{
    return WindowsCreateString(Text.c_str(), (UINT32)Text.size(), Out);
}

std::vector<std::wstring>
LtSplitList(
    _In_opt_ PCWSTR List,
    _In_ WCHAR Delimiter)
{
    std::vector<std::wstring> Items;

    if (!List)
        return Items;

    if (!Delimiter)
    {
        /* Double terminated list */
        for (; *List; List += wcslen(List) + 1)
            Items.emplace_back(List);
        return Items;
    }

    for (PCWSTR Start = List;; )
    {
        PCWSTR Stop = wcschr(Start, Delimiter);

        if (!Stop)
        {
            if (*Start)
                Items.emplace_back(Start);
            break;
        }
        if (Stop != Start)
            Items.emplace_back(Start, Stop - Start);
        Start = Stop + 1;
    }
    return Items;
}

std::wstring
LtJoinList(
    _In_ const std::vector<std::wstring> &Items,
    _In_ WCHAR Delimiter)
{
    std::wstring Result;
    BOOLEAN First = TRUE;

    for (const std::wstring &Item : Items)
    {
        if (Item.empty())
            continue;
        if (!First)
            Result.push_back(Delimiter);
        Result += Item;
        First = FALSE;
    }
    if (!Delimiter && !Result.empty())
        Result.push_back(UNICODE_NULL);
    return Result;
}

INT
LtDistance(
    _In_ PCWSTR Left,
    _In_ PCWSTR Right)
{
    LangTag First(Left);
    LangTag Second(Right);
    double Score = 0.0;
    HRESULT hr = First.Compare(Second, &Score);
    INT Percent;

    if (hr == HRESULT_FROM_WIN32(ERROR_NO_MATCH))
        Percent = (Second.Normalize() == First.Normalize()) ? 100 : 0;
    else
        Percent = (INT)(Score * 100.0);
    return 100 - Percent;
}

/* Loads a CachedLanguageName value, which may be an indirect resource string */
static
std::wstring
CachedLanguageName(
    _In_ PCWSTR Tag)
{
    std::wstring Path = std::wstring(L"Control Panel\\International\\User Profile\\") + Tag;
    WCHAR Value[MAX_PATH], Loaded[MAX_PATH];
    DWORD Size = sizeof(Value);

    if (RegGetValueW(HKEY_CURRENT_USER, Path.c_str(), L"CachedLanguageName", RRF_RT_REG_SZ, nullptr, Value, &Size) != ERROR_SUCCESS ||
        !Value[0])
    {
        return std::wstring();
    }
    if (Value[0] == L'@' && SUCCEEDED(SHLoadIndirectString(Value, Loaded, ARRAYSIZE(Loaded), nullptr)))
        return Loaded;
    return Value;
}

std::wstring
LtLanguageName(
    _In_ PCWSTR Tag)
{
    std::wstring Name = CachedLanguageName(Tag);
    std::wstring Locale;
    WCHAR Buffer[LOCALE_NAME_MAX_LENGTH * 4];
    LangTag Parsed(Tag);

    if (!Name.empty() || !Parsed.IsWellFormed())
        return Name;

    Locale = Parsed.Normalize();
    if ((Parsed.Present() & LT_REGION) || !IsValidLocaleName(Locale.c_str()) ||
        !GetLocaleInfoEx(Locale.c_str(), LOCALE_SLOCALIZEDDISPLAYNAME, Buffer, ARRAYSIZE(Buffer)))
    {
        Locale = Parsed.NlsForm();
        if (!GetLocaleInfoEx(Locale.c_str(), LOCALE_SLOCALIZEDDISPLAYNAME, Buffer, ARRAYSIZE(Buffer)))
            return std::wstring();
    }
    return Buffer;
}

/* Parses an HSTRING tag and rejects embedded nulls and malformed tags */
static
HRESULT
ParseHString(
    _In_opt_ HSTRING Text,
    _In_ BOOLEAN Strict,
    _Out_ LangTag &Tag)
{
    Tag = LangTag(LtRawString(Text), Strict);
    if (LtHasEmbeddedNull(Text) || !Tag.IsWellFormed())
        return E_INVALIDARG;
    return S_OK;
}

static
HRESULT
FormatExport(
    _In_opt_ HSTRING Text,
    _In_ ULONG Fields,
    _Outptr_result_maybenull_ HSTRING *Out)
{
    LangTag Tag;
    std::wstring Result;
    HRESULT hr;

    *Out = nullptr;
    hr = ParseHString(Text, TRUE, Tag);
    if (SUCCEEDED(hr))
        hr = Tag.Format(Fields, Result);
    if (SUCCEEDED(hr))
        hr = LtMakeHString(Result, Out);
    return hr;
}

/* Prefers a user or installed language with the same script for LCIDs shared by several regions */
static
std::wstring
UserDependentName(
    _In_ const LangTag &Tag)
{
    USHORT Script = LT_SCRIPT_OF(Tag.Packed());
    USHORT Lang = (Script == LANG_ID_ZH_SCRIPT_ETHI) ? LANG_ID_TI : 0;

    auto Pick = [&](const std::vector<std::wstring> &List, std::wstring &Out) -> BOOLEAN
    {
        for (const std::wstring &Item : List)
        {
            LangTag Candidate(Item.c_str());

            if (!Candidate.IsWellFormed())
                continue;
            if ((!Lang || Lang == LT_LANG_OF(Candidate.Packed())) && LT_SCRIPT_OF(Candidate.Packed()) == Script)
            {
                Out = Candidate.Normalize();
                return TRUE;
            }
        }
        return FALSE;
    };

    std::wstring Result = Tag.Normalize();
    if (!Pick(LtReadUserLanguages(), Result))
        Pick(LtInstalledLanguages(), Result);
    return Result;
}

static
HRESULT
NameFromLcid(
    _In_ LCID Lcid,
    _Out_ std::wstring &Out)
{
    LangTag Tag(Lcid);
    ULONG Primary = Lcid & 0x3FF;

    Out.clear();
    if (!Lcid || Lcid == LOCALE_INVARIANT || Lcid == LOCALE_CUSTOM_UI_DEFAULT || !Tag.IsValid())
        return E_INVALIDARG;
    Out = (Primary == LANG_CHINESE || Primary == 115) ? UserDependentName(Tag) : Tag.Normalize();
    return S_OK;
}

extern "C"
{

HRESULT
WINAPI
Bcp47Normalize(
    _In_opt_ HSTRING Tag,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    LangTag Parsed;
    HRESULT hr;

    *Result = nullptr;
    hr = ParseHString(Tag, TRUE, Parsed);
    if (FAILED(hr))
        return hr;
    return LtMakeHString(Parsed.Normalize(), Result);
}

HRESULT
WINAPI
Bcp47IsWellFormed(
    _In_opt_ HSTRING Tag,
    _Out_ PBOOL Result)
{
    *Result = FALSE;
    if (LtHasEmbeddedNull(Tag))
        return E_INVALIDARG;
    *Result = LangTag(LtRawString(Tag)).IsWellFormed();
    return S_OK;
}

HRESULT
WINAPI
Bcp47IsValid(
    _In_opt_ HSTRING Tag,
    _Out_ PBOOL Result)
{
    LangTag Parsed;
    HRESULT hr;

    *Result = FALSE;
    hr = ParseHString(Tag, TRUE, Parsed);
    if (SUCCEEDED(hr))
        *Result = Parsed.IsValid();
    return hr;
}

HRESULT
WINAPI
Bcp47GetNeutralForm(
    _In_opt_ HSTRING Tag,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    return FormatExport(Tag, LT_LANGUAGE | LT_EXTLANG | LT_SCRIPT, Result);
}

HRESULT
WINAPI
Bcp47GetIsoLanguageCode(
    _In_opt_ HSTRING Tag,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    return FormatExport(Tag, LT_LANGUAGE, Result);
}

HRESULT
WINAPI
Bcp47GetIsoScriptCode(
    _In_opt_ HSTRING Tag,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    return FormatExport(Tag, LT_SCRIPT | LT_FORCE_SCRIPT, Result);
}

HRESULT
WINAPI
Bcp47GetUnIsoRegionCode(
    _In_opt_ HSTRING Tag,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    LangTag Parsed;
    std::wstring Region;
    HRESULT hr;

    *Result = nullptr;
    hr = ParseHString(Tag, FALSE, Parsed);
    if (SUCCEEDED(hr))
        hr = Parsed.Format(LT_REGION, Region);
    if (SUCCEEDED(hr))
        hr = LtMakeHString(Region, Result);
    return hr;
}

HRESULT
WINAPI
Bcp47GetNlsForm(
    _In_opt_ HSTRING Tag,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    LangTag Parsed;
    HRESULT hr;

    *Result = nullptr;
    hr = ParseHString(Tag, TRUE, Parsed);
    if (FAILED(hr))
        return hr;
    return LtMakeHString(Parsed.NlsForm(), Result);
}

HRESULT
WINAPI
Bcp47GetMuiForm(
    _In_opt_ HSTRING Tag,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    LangTag Parsed;
    std::wstring Mui;
    HRESULT hr;

    *Result = nullptr;
    hr = ParseHString(Tag, TRUE, Parsed);
    if (FAILED(hr))
        return hr;
    hr = Parsed.MuiForm(Mui);
    if (SUCCEEDED(hr))
        hr = LtMakeHString(Mui, Result);
    return hr;
}

HRESULT
WINAPI
Bcp47GetAbbreviation(
    _In_opt_ HSTRING Tag,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    LangTag Parsed;
    std::wstring Abbreviation;
    HRESULT hr;

    *Result = nullptr;
    hr = ParseHString(Tag, TRUE, Parsed);
    if (SUCCEEDED(hr))
        hr = Parsed.GetAbbreviation(Abbreviation);
    if (SUCCEEDED(hr))
        hr = LtMakeHString(Abbreviation, Result);
    return hr;
}

HRESULT
WINAPI
Bcp47GetDirectionality(
    _In_opt_ HSTRING Tag,
    _Out_ PINT Result)
{
    LangTag Parsed;
    BOOLEAN Known;
    HRESULT hr;

    *Result = -1;
    hr = ParseHString(Tag, TRUE, Parsed);
    if (FAILED(hr))
        return hr;
    *Result = Parsed.GetDirection(&Known);
    if (!Known)
        *Result = -1;
    return S_OK;
}

HRESULT
WINAPI
Bcp47GetDistance(
    _In_opt_ HSTRING Left,
    _In_opt_ HSTRING Right,
    _Out_ PINT Result)
{
    *Result = 0;
    if (LtHasEmbeddedNull(Left) || LtHasEmbeddedNull(Right))
        return E_INVALIDARG;
    *Result = LtDistance(LtRawString(Left), LtRawString(Right));
    return S_OK;
}

HRESULT
WINAPI
Bcp47FindClosestLanguage(
    _In_opt_ HSTRING Candidates,
    _In_opt_ HSTRING Target,
    _In_ INT Threshold,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    std::vector<std::wstring> List = LtSplitList(LtRawString(Candidates), L';');
    PCWSTR Wanted = LtRawString(Target);
    const std::wstring *Best = nullptr;
    INT BestScore = Threshold - 1;

    *Result = nullptr;
    for (const std::wstring &Item : List)
    {
        INT Score = 100 - LtDistance(Wanted, Item.c_str());

        if (Score > BestScore)
        {
            BestScore = Score;
            Best = &Item;
        }
    }
    if (!Best)
        return S_OK;
    return LtMakeHString(*Best, Result);
}

HRESULT
WINAPI
Bcp47GetExtensionSingletons(
    _In_opt_ HSTRING Tag,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    LangTag Parsed;
    std::wstring Singletons;
    HRESULT hr;

    *Result = nullptr;
    hr = ParseHString(Tag, TRUE, Parsed);
    if (SUCCEEDED(hr))
        hr = Parsed.ExtensionSingletons(Singletons);
    if (SUCCEEDED(hr))
        hr = LtMakeHString(Singletons, Result);
    return hr;
}

HRESULT
WINAPI
Bcp47GetExtensionSubstring(
    _In_opt_ HSTRING Tag,
    _In_ WCHAR Singleton,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    LangTag Parsed;
    std::wstring Text;
    HRESULT hr;

    *Result = nullptr;
    hr = ParseHString(Tag, TRUE, Parsed);
    if (SUCCEEDED(hr) && (Parsed.Present() & (LT_EXTENSION | LT_PRIVATE)))
        hr = Parsed.ExtensionText(Singleton, Text);
    if (SUCCEEDED(hr))
        hr = LtMakeHString(Text, Result);
    return hr;
}

HRESULT
WINAPI
Bcp47GetLanguageName(
    _In_opt_ HSTRING Tag,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    PCWSTR Text;
    std::wstring Name;

    *Result = nullptr;
    if (!Tag || LtHasEmbeddedNull(Tag))
        return E_INVALIDARG;
    Text = LtRawString(Tag);
    if (!*Text)
        return E_INVALIDARG;
    Name = LtLanguageName(Text);
    if (Name.empty())
        return E_INVALIDARG;
    return LtMakeHString(Name, Result);
}

HRESULT
WINAPI
Bcp47FromHkl(
    _In_ HKL Layout,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    LangTag Tag((LCID)LOWORD(HandleToUlong(Layout)));

    *Result = nullptr;
    if (!Layout || !Tag.IsValid())
        return E_INVALIDARG;
    return LtMakeHString(Tag.Normalize(), Result);
}

HRESULT
WINAPI
Bcp47FromLcid(
    _In_ LCID Lcid,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    std::wstring Name;
    HRESULT hr;

    *Result = nullptr;
    hr = NameFromLcid(Lcid, Name);
    if (SUCCEEDED(hr))
        hr = LtMakeHString(Name, Result);
    return hr;
}

HRESULT
WINAPI
Bcp47BufferFromLcid(
    _In_ LCID Lcid,
    _Out_writes_(Count) PWSTR Buffer,
    _In_ UINT Count)
{
    std::wstring Name;
    HRESULT hr;

    hr = NameFromLcid(Lcid, Name);
    if (FAILED(hr))
        return hr;
    if (!Buffer || !Count)
        return E_INVALIDARG;
    if (Name.size() >= Count)
    {
        wcsncpy_s(Buffer, Count, Name.c_str(), _TRUNCATE);
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    }
    wcscpy_s(Buffer, Count, Name.c_str());
    return S_OK;
}

HRESULT
WINAPI
LcidFromBcp47(
    _In_opt_ HSTRING Tag,
    _Out_ LCID *Result)
{
    LangTag Parsed;
    HRESULT hr;

    *Result = 0;
    hr = ParseHString(Tag, TRUE, Parsed);
    if (FAILED(hr))
        return hr;
    *Result = Parsed.Lcid();
    return *Result ? S_OK : E_INVALIDARG;
}

HRESULT
WINAPI
IsTransientLcid(
    _In_ LCID Lcid,
    _Out_ PBOOL Result)
{
    *Result = LtIsTransientLcid(Lcid);
    return S_OK;
}

HRESULT
WINAPI
CompactTagFromBcp47Internal(
    _In_opt_ HSTRING Tag,
    _Out_ PULONGLONG Result)
{
    LangTag Parsed;
    HRESULT hr;

    *Result = 0;
    hr = ParseHString(Tag, TRUE, Parsed);
    if (SUCCEEDED(hr))
        *Result = Parsed.Packed();
    return hr;
}

HRESULT
WINAPI
Bcp47FromCompactTagInternal(
    _In_ ULONGLONG Packed,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    *Result = nullptr;
    if (!Packed || LT_LANG_OF(Packed) > LT_LANGUAGE_COUNT || LT_SCRIPT_OF(Packed) > LT_SCRIPT_COUNT ||
        LT_REGION_OF(Packed) > LT_REGION_COUNT || LT_VARIANT_OF(Packed) >= LT_VARIANT_LIMIT)
    {
        return E_INVALIDARG;
    }
    return LtMakeHString(LangTag(Packed).Normalize(), Result);
}

HRESULT
WINAPI
Bcp47GetSubtagMapInternal(
    _In_opt_ HSTRING Tag,
    _Out_ PULONG Result)
{
    LangTag Parsed;
    HRESULT hr;

    *Result = 0;
    hr = ParseHString(Tag, TRUE, Parsed);
    if (SUCCEEDED(hr))
        *Result = Parsed.Present() & 0x7F;
    return hr;
}

HRESULT
WINAPI
LanguageListAsMuiForm(
    _In_ WCHAR Delimiter,
    _In_opt_ HSTRING Languages,
    _In_opt_ PVOID Reserved,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    std::vector<std::wstring> Items, Unique;

    UNREFERENCED_PARAMETER(Reserved);
    *Result = nullptr;
    if (!Languages)
        return E_POINTER;

    Items = LtSplitList(LtRawString(Languages), Delimiter);
    for (const std::wstring &Item : Items)
    {
        LangTag Tag(Item.c_str());
        std::wstring Mui;

        if (!Tag.IsWellFormed() || FAILED(Tag.MuiForm(Mui)) || Mui.empty())
            continue;
        if (std::find(Unique.begin(), Unique.end(), Mui) == Unique.end())
            Unique.push_back(Mui);
    }
    if (Unique.empty())
        return E_INVALIDARG;
    return LtMakeHString(LtJoinList(Unique, Delimiter), Result);
}

} /* extern "C" */
