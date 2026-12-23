/*
 * PROJECT:     ReactOS BCP47 Language Classes
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Font fallback language list and relevant locale lookup
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "bcp47core.hpp"
#include <map>

/* Languages that drive font fallback, most relevant first */
static
std::vector<std::wstring>
FallbackLanguages()
{
    std::vector<std::wstring> Result;
    std::vector<std::wstring> Part;

    if (LtCurrentAppLanguages(Part) == S_OK)
        Result = Part;

    Part = LtReadUserLanguages();
    Result.insert(Result.end(), Part.begin(), Part.end());

    Part = LtDisplayLanguages();
    Result.insert(Result.end(), Part.begin(), Part.end());

    LtNormalizeList(Result);
    LtUniqueList(Result);
    return Result;
}

extern "C"
HRESULT
WINAPI
GetFontFallbackLanguageList(
    _In_opt_ PCWSTR Tag,
    _In_ SIZE_T BufferChars,
    _Out_writes_opt_(BufferChars) PWSTR Buffer,
    _Out_ SIZE_T *RequiredChars)
{
    std::vector<std::wstring> Languages;
    std::wstring Joined;

    if ((BufferChars == 0) != (Buffer == nullptr))
        return E_INVALIDARG;
    if (!RequiredChars)
        return E_POINTER;
    *RequiredChars = 0;

    try
    {
        Languages = FallbackLanguages();
        if (Tag && *Tag)
        {
            std::wstring Lead = LtNormalizeTag(Tag);

            if (Lead.empty())
                return E_INVALIDARG;
            Languages.insert(Languages.begin(), Lead);
            LtUniqueList(Languages);
        }
        Joined = LtJoinList(Languages, L';');
    }
    catch (const std::bad_alloc &)
    {
        return E_OUTOFMEMORY;
    }

    *RequiredChars = Joined.size() + 1;
    if (*RequiredChars > BufferChars)
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);

    memcpy(Buffer, Joined.c_str(), *RequiredChars * sizeof(*Buffer));
    return S_OK;
}

typedef std::map<std::wstring, std::vector<std::wstring>> LOCALE_GROUPS;

static
BOOL
CALLBACK
CollectLocale(
    _In_ LPWSTR Name,
    _In_ DWORD Flags,
    _In_ LPARAM Context)
{
    LOCALE_GROUPS *Groups = (LOCALE_GROUPS *)Context;

    UNREFERENCED_PARAMETER(Flags);

    if (!*Name)
        return TRUE;

    LangTag Parsed(Name);
    if (!Parsed.IsWellFormed() || !Parsed.IsValid())
        return TRUE;

    auto Found = Groups->find(Parsed.NeutralForm());
    if (Found != Groups->end())
        Found->second.emplace_back(Name);
    return TRUE;
}

static
BOOLEAN
IsTagCharacter(
    _In_ WCHAR Ch)
{
    return Ch == L'-' ||
           (Ch >= L'0' && Ch <= L'9') ||
           (Ch >= L'A' && Ch <= L'Z') ||
           (Ch >= L'a' && Ch <= L'z');
}

extern "C"
HRESULT
WINAPI
GetRelevantLocalesFromLanguageTags(
    _In_ PCWSTR Tags,
    _In_ WCHAR Delimiter,
    _In_ INT Options,
    _Outptr_result_maybenull_ PWSTR *Locales)
{
    std::vector<std::wstring> Neutrals;
    std::vector<std::wstring> Matches;
    LOCALE_GROUPS Groups;
    std::wstring Result;

    /* Every locale reported by the system enumeration already passed validation */
    UNREFERENCED_PARAMETER(Options);

    if (!Locales)
        return E_POINTER;
    *Locales = nullptr;
    if (!Tags || !Delimiter || IsTagCharacter(Delimiter))
        return E_INVALIDARG;

    try
    {
        for (const std::wstring &Item : LtSplitList(Tags, Delimiter))
        {
            LangTag Parsed(Item.c_str());
            std::wstring Neutral;

            if (!Parsed.IsWellFormed() || !Parsed.IsValid())
                return E_INVALIDARG;

            Neutral = Parsed.NeutralForm();
            if (!LtListHas(Neutrals, Neutral))
                Neutrals.push_back(Neutral);
        }

        for (const std::wstring &Neutral : Neutrals)
            Groups[Neutral];

        if (!EnumSystemLocalesEx(CollectLocale, LOCALE_SPECIFICDATA, (LPARAM)&Groups, nullptr))
            return HRESULT_FROM_WIN32(GetLastError());

        for (const std::wstring &Neutral : Neutrals)
        {
            const std::vector<std::wstring> &Group = Groups[Neutral];

            Matches.insert(Matches.end(), Group.begin(), Group.end());
        }
        Result = LtJoinList(Matches, Delimiter);
    }
    catch (const std::bad_alloc &)
    {
        return E_OUTOFMEMORY;
    }

    if (Result.empty())
        return HRESULT_FROM_WIN32(ERROR_NO_MATCH);

    *Locales = (PWSTR)CoTaskMemAlloc((Result.size() + 1) * sizeof(WCHAR));
    if (!*Locales)
        return E_OUTOFMEMORY;
    memcpy(*Locales, Result.c_str(), (Result.size() + 1) * sizeof(WCHAR));
    return S_OK;
}
