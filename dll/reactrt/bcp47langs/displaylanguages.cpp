/*
 * PROJECT:     ReactOS BCP47 Language Classes
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     User display language override and pending display language
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "bcp47core.hpp"

static const PCWSTR PendingFallbackKey = L"Control Panel\\Desktop\\LanguageConfigurationPending";
static const PCWSTR StartingLanguageKey = L"Control Panel\\Desktop\\StartingUILanguage";

/* Fallback chain and attributes the system reports for a UI language list */
static
DWORD
UiLanguageFallbacks(
    _In_ const std::vector<std::wstring> &Languages,
    _Out_ std::vector<std::wstring> &Fallbacks)
{
    std::wstring List = LtJoinList(Languages, UNICODE_NULL);
    WCHAR Buffer[260];
    DWORD Length = ARRAYSIZE(Buffer);
    DWORD Attributes = 0;

    Fallbacks.clear();
    if (GetUILanguageInfo(MUI_LANGUAGE_NAME, List.c_str(), Buffer, &Length, &Attributes))
        Fallbacks = LtSplitList(Buffer, UNICODE_NULL);
    return Attributes;
}

/* MUI form of a tag when that language is installed or licensed */
static
std::wstring
UsableMuiLanguage(
    _In_ const std::wstring &Tag)
{
    std::wstring Mui = LtMuiTag(Tag.c_str());
    std::vector<std::wstring> Fallbacks;

    if (Mui.empty())
        return Mui;
    if (UiLanguageFallbacks({ Mui }, Fallbacks) & (MUI_LANGUAGE_INSTALLED | MUI_LANGUAGE_LICENSED))
        return Mui;
    if (Mui == L"en-GB")
        return UsableMuiLanguage(L"en-US");
    return std::wstring();
}

/* Display language list built from the user languages, led by the override when set */
static
std::vector<std::wstring>
ResolveDisplayList(
    _In_ const std::vector<std::wstring> &Languages,
    _In_ const std::wstring &Override)
{
    std::vector<std::wstring> Candidates, Result, Fallbacks;
    std::wstring Lead;

    for (const std::wstring &Item : Languages)
    {
        std::wstring Mui = LtMuiTag(Item.c_str());

        if (!Mui.empty())
            Candidates.push_back(Mui);
    }
    LtUniqueList(Candidates);
    if (Candidates.empty())
        return Result;

    if (!Override.empty())
    {
        Lead = UsableMuiLanguage(Override);
    }
    else
    {
        for (const std::wstring &Item : Candidates)
        {
            Lead = UsableMuiLanguage(Item);
            if (!Lead.empty())
                break;
        }
    }
    if (Lead.empty())
        return Result;

    Result.push_back(Lead);
    if (UiLanguageFallbacks(Result, Fallbacks) & MUI_FULL_LANGUAGE)
        return Result;

    /* Partial languages pull in the next candidate their fallback chain mentions */
    for (BOOLEAN Grew = TRUE; Grew && !Fallbacks.empty();)
    {
        Grew = FALSE;
        for (const std::wstring &Item : Candidates)
        {
            if (!LtListHas(Fallbacks, Item))
                continue;
            if (LtListHas(Result, Item))
                return Result;
            Result.push_back(Item);
            UiLanguageFallbacks(Result, Fallbacks);
            Grew = TRUE;
            break;
        }
    }
    return Result;
}

static
std::wstring
StoredOverride()
{
    std::wstring Value;

    LtRegGetString(HKEY_CURRENT_USER, LtProfileKey, L"WindowsOverride", Value);
    return LtNormalizeTag(Value.c_str());
}

void
LtWriteDisplayLanguages(
    _In_ const std::vector<std::wstring> &Languages)
{
    std::vector<std::wstring> Display = ResolveDisplayList(Languages, StoredOverride());
    std::wstring Lead;

    if (Display.empty())
        return;

    Lead = LtMuiTag(Display.front().c_str());
    if (Lead.empty())
        return;
    LtRegSetMultiString(HKEY_CURRENT_USER, LtDesktopKey, L"PreferredUILanguagesPending", { Lead });

    for (size_t Index = 0; Index + 1 < Display.size(); Index++)
    {
        std::wstring From = LtMuiTag(Display[Index].c_str());
        std::wstring To = LtMuiTag(Display[Index + 1].c_str());

        if (!From.empty() && !To.empty())
            LtRegSetMultiString(HKEY_CURRENT_USER, PendingFallbackKey, From.c_str(), { To });
    }
}

extern "C"
{

HRESULT
WINAPI
GetUserDisplayLanguageOverride(
    _Outptr_result_maybenull_ HSTRING *Result)
{
    *Result = nullptr;
    return LtMakeHString(StoredOverride(), Result);
}

HRESULT
WINAPI
SetUserDisplayLanguageOverride(
    _In_opt_ PCWSTR Language)
{
    std::wstring Normal;

    if (!Language)
        return E_POINTER;
    Normal = LtNormalizeTag(Language);
    if (Normal.empty())
        return E_INVALIDARG;

    LtRegSetString(HKEY_CURRENT_USER, LtProfileKey, L"WindowsOverride", Normal);
    LtWriteDisplayLanguages(LtReadUserLanguages());
    LtUpdateUserLocale();
    return S_OK;
}

HRESULT
WINAPI
ClearUserDisplayLanguageOverride(VOID)
{
    LtRegDeleteValue(HKEY_CURRENT_USER, LtProfileKey, L"WindowsOverride");
    LtWriteDisplayLanguages(LtReadUserLanguages());
    LtUpdateUserLocale();
    return S_OK;
}

HRESULT
WINAPI
GetPendingUserDisplayLanguage(
    _Outptr_result_maybenull_ HSTRING *Result)
{
    std::vector<std::wstring> Pending;
    std::wstring Tag;

    *Result = nullptr;
    if (LtRegGetMultiString(HKEY_CURRENT_USER, LtDesktopKey, L"PreferredUILanguagesPending", Pending) && !Pending.empty())
        Tag = LtNormalizeTag(Pending.front().c_str());
    return LtMakeHString(Tag, Result);
}

HRESULT
WINAPI
GetStartingUserDisplayLanguage(
    _Outptr_result_maybenull_ HSTRING *Result)
{
    std::wstring Value;

    *Result = nullptr;
    LtRegGetString(HKEY_CURRENT_USER, StartingLanguageKey, L"StartingUILanguage", Value);
    return LtMakeHString(Value, Result);
}

HRESULT
WINAPI
SetStartingUserDisplayLanguage(
    _In_opt_ PCWSTR Language)
{
    if (!Language)
        return E_POINTER;
    LtRegSetString(HKEY_CURRENT_USER, StartingLanguageKey, L"StartingUILanguage", Language);
    return S_OK;
}

} /* extern "C" */
