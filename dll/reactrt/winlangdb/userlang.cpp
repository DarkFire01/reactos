/*
 * PROJECT:     ReactOS Languages Database
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     User language profile creation and updates
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "winlangdb.hpp"

#include <stdio.h>

#define WLD_SET_LANGUAGES           0
#define WLD_SET_LANGUAGES_NO_SPELLER 1
#define WLD_SET_LANGUAGES_CORE      2

static const WCHAR WldUserProfileKey[] = L"Control Panel\\International\\User Profile";

static
std::wstring
WldGetUserLocale(VOID)
{
    WCHAR LocaleName[WLD_LOCALE_BUFFER] = { 0 };

    if (!GetUserDefaultLocaleName(LocaleName, ARRAYSIZE(LocaleName)))
    {
        HRESULT hr = WldResultFromLastError();

        WldThrow(SUCCEEDED(hr) ? E_FAIL : hr);
    }
    return std::wstring(LocaleName);
}

static
std::wstring
WldGetUILanguage(VOID)
{
    std::vector<WCHAR> Buffer;
    ULONG Count = 0;
    ULONG Length = 0;
    HRESULT hr;

    if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &Count, NULL, &Length))
    {
        Buffer.resize(Length ? Length : 1);
        if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &Count, Buffer.data(), &Length))
            return std::wstring(Buffer.data());
    }

    hr = WldResultFromLastError();
    WldThrow(SUCCEEDED(hr) ? E_FAIL : hr);
}

static
VOID
WldWriteCachedLanguageName(
    _In_ HKEY UserKey,
    _In_ const std::wstring &Tag,
    _In_ const std::wstring &Name)
{
    WldRegKey ProfileKey;
    WldRegKey LanguageKey;

    if (RegCreateKeyExW(UserKey, WldUserProfileKey, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL,
                        ProfileKey.Put(), NULL) != ERROR_SUCCESS)
    {
        return;
    }
    if (RegCreateKeyExW(ProfileKey.Get(), Tag.c_str(), 0, NULL, 0, KEY_WRITE, NULL,
                        LanguageKey.Put(), NULL) != ERROR_SUCCESS)
    {
        return;
    }

    RegSetValueExW(LanguageKey.Get(), L"CachedLanguageName", 0, REG_SZ, (const BYTE *)Name.c_str(),
                   (DWORD)((Name.size() + 1) * sizeof(WCHAR)));
}

/*
 * Windows stores an indirect string into its own resources here. ReactOS has
 * no such resources, so the resolved display name is stored directly.
 */
static
VOID
WldCacheLanguageNames(
    _In_ const std::vector<std::wstring> &Tags)
{
    WldRegKey UserKey;

    if (RegOpenCurrentUser(KEY_READ, UserKey.Put()) != ERROR_SUCCESS)
        return;

    for (const std::wstring &Tag : Tags)
    {
        WldLanguageInfo Info = WldLookup(Tag.c_str());

        WldWriteCachedLanguageName(UserKey.Get(), Tag, Info.Cached);
    }
}

static
HRESULT
WldSetUserLanguages(
    _In_ WCHAR Delimiter,
    _In_opt_ HSTRING Languages,
    _In_ ULONG Option)
{
    PCWSTR List = WindowsGetStringRawBuffer(Languages, NULL);

    try
    {
        std::vector<std::wstring> Tags = WldSplitList(List, Delimiter);

        WldNormalizeList(Tags);
        WldCacheLanguageNames(Tags);
    }
    catch (...)
    {
        return WldCaughtResult();
    }

    switch (Option)
    {
        case WLD_SET_LANGUAGES:
            WldUpdateGlobalSpellerKey(Delimiter, List);
            return SetUserLanguagesInternal(Delimiter, List);

        case WLD_SET_LANGUAGES_NO_SPELLER:
            return SetUserLanguagesInternalCore(Delimiter, List, TRUE);

        case WLD_SET_LANGUAGES_CORE:
            return SetUserLanguagesInternalCore(Delimiter, List, FALSE);
    }
    return S_OK;
}

static
VOID
WldAddKeyboardLanguages(
    _In_ const std::wstring &UserLocale)
{
    std::wstring Keyboards = WldGetEnabledKeyboards();
    std::vector<std::wstring> Profiles = WldSplitList(Keyboards.c_str(), L';');

    for (const std::wstring &Profile : Profiles)
    {
        USHORT LangId = 0;
        WldHString Tag;
        PCWSTR Language;

        if (swscanf(Profile.c_str(), L"%04hX", &LangId) != 1)
            LangId = 0;

        if (FAILED(Bcp47FromLcid(LangId, Tag.Put())))
            continue;
        if (FAILED(WldGetStringBuffer(Tag.Get(), &Language)))
            continue;

        if (SUCCEEDED(AppendUserLanguages(L';', Language)))
            AppendUserLanguageInputMethods(Language, L';', Profile.c_str());
    }

    WldAddDefaultInputMethod(UserLocale);
}

extern "C"
HRESULT
WINAPI
EnsureLanguageProfileExists(VOID)
{
    WldRegKey UserKey;
    LSTATUS Status;
    HRESULT hr;

    Status = RegOpenCurrentUser(KEY_READ, UserKey.Put());
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);

    if (RegGetValueW(UserKey.Get(), WldUserProfileKey, L"Languages", RRF_RT_REG_MULTI_SZ,
                     NULL, NULL, NULL) == ERROR_SUCCESS)
    {
        return S_OK;
    }

    try
    {
        std::wstring UserLocale = WldGetUserLocale();
        std::wstring UILanguage = WldGetUILanguage();
        std::wstring MuiLocale = WldMuiForm(UserLocale);
        std::wstring Languages;

        hr = SetUserLocaleFromLanguageProfileOptOut();
        if (FAILED(hr))
            return hr;

        /* The opt out is cleared again however this block exits */
        struct WldOptOutGuard
        {
            ~WldOptOutGuard()
            {
                ClearUserLocaleFromLanguageProfileOptOut();
            }
        } OptOutGuard;

        /* Seed the profile with the user locale and, if different, the UI language */
        Languages = UserLocale;
        if (CompareStringOrdinal(MuiLocale.c_str(), -1, UILanguage.c_str(), -1, TRUE) != CSTR_EQUAL)
        {
            Languages.push_back(L';');
            Languages.append(UILanguage);
        }
        AppendUserLanguages(L';', Languages.c_str());

        if (WldIsInputSettingPresent())
            WldAddKeyboardLanguages(UserLocale);

        WldNotifyUILanguageChange();
    }
    catch (...)
    {
        return WldCaughtResult();
    }
    return S_OK;
}

extern "C"
HRESULT
WINAPI
SetUserLanguages(
    _In_ WCHAR Delimiter,
    _In_opt_ HSTRING Languages)
{
    return WldSetUserLanguages(Delimiter, Languages, WLD_SET_LANGUAGES);
}

extern "C"
HRESULT
WINAPI
SetUserLanguagesCore(
    _In_ WCHAR Delimiter,
    _In_opt_ HSTRING Languages)
{
    return WldSetUserLanguages(Delimiter, Languages, WLD_SET_LANGUAGES_CORE);
}

extern "C"
HRESULT
WINAPI
SetUserLanguagesNoSpeller(
    _In_ WCHAR Delimiter,
    _In_opt_ HSTRING Languages)
{
    return WldSetUserLanguages(Delimiter, Languages, WLD_SET_LANGUAGES_NO_SPELLER);
}

extern "C"
HRESULT
WINAPI
Bcp47GetSerializedUserLanguageProfile(
    _Outptr_result_maybenull_ HSTRING *Profile)
{
    return GetSerializedUserLanguageProfile(Profile);
}
