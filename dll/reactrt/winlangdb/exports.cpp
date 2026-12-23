/*
 * PROJECT:     ReactOS Languages Database
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Language name and database query exports
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "winlangdb.hpp"

static
HRESULT
WldGetLanguageName(
    _In_opt_ HSTRING Tag,
    _In_ std::wstring WldLanguageInfo::*Field,
    _Outptr_result_maybenull_ HSTRING *Name)
{
    PCWSTR Buffer;
    HRESULT hr;

    *Name = NULL;
    hr = WldGetStringBuffer(Tag, &Buffer);
    if (FAILED(hr))
        return hr;

    try
    {
        WldLanguageInfo Info = WldLookup(Buffer);

        return WldHStringFromString(Info.*Field, Name);
    }
    catch (...)
    {
        return WldCaughtResult();
    }
}

extern "C"
HRESULT
WINAPI
Bcp47GetEnglishName(
    _In_opt_ HSTRING Tag,
    _Outptr_result_maybenull_ HSTRING *Name)
{
    return WldGetLanguageName(Tag, &WldLanguageInfo::English, Name);
}

extern "C"
HRESULT
WINAPI
Bcp47GetLocalizedName(
    _In_opt_ HSTRING Tag,
    _Outptr_result_maybenull_ HSTRING *Name)
{
    return WldGetLanguageName(Tag, &WldLanguageInfo::Localized, Name);
}

extern "C"
HRESULT
WINAPI
Bcp47GetLocalizedScript(
    _In_opt_ HSTRING Tag,
    _Outptr_result_maybenull_ HSTRING *Name)
{
    return WldGetLanguageName(Tag, &WldLanguageInfo::Script, Name);
}

extern "C"
HRESULT
WINAPI
Bcp47GetNativeName(
    _In_opt_ HSTRING Tag,
    _Outptr_result_maybenull_ HSTRING *Name)
{
    return WldGetLanguageName(Tag, &WldLanguageInfo::Native, Name);
}

extern "C"
HRESULT
WINAPI
IsoScriptGetLocalizedName(
    _In_opt_ HSTRING Script,
    _Outptr_result_maybenull_ HSTRING *Name)
{
    PCWSTR Buffer;
    HRESULT hr;

    *Name = NULL;
    hr = WldGetStringBuffer(Script, &Buffer);
    if (FAILED(hr))
        return hr;

    try
    {
        return WldHStringFromString(WldIsoScriptName(Buffer), Name);
    }
    catch (...)
    {
        return WldCaughtResult();
    }
}

extern "C"
HRESULT
WINAPI
LanguagesDatabaseGetChildLanguages(
    _In_opt_ HSTRING Tag,
    _In_ INT SortOrder,
    _In_opt_ HSTRING Query,
    _In_ WCHAR Delimiter,
    _Outptr_result_maybenull_ HSTRING *Languages)
{
    PCWSTR TagBuffer;
    PCWSTR QueryBuffer;
    HRESULT hr;

    *Languages = NULL;
    hr = WldGetStringBuffer(Tag, &TagBuffer);
    if (FAILED(hr))
        return hr;
    hr = WldGetStringBuffer(Query, &QueryBuffer);
    if (FAILED(hr))
        return hr;

    try
    {
        std::vector<std::wstring> Children = WldGetChildLanguages(TagBuffer, SortOrder, QueryBuffer);

        return WldHStringFromString(WldJoinList(Children, Delimiter), Languages);
    }
    catch (...)
    {
        return WldCaughtResult();
    }
}

extern "C"
HRESULT
WINAPI
LanguagesDatabaseGetLeafLanguages(
    _In_ INT SortOrder,
    _In_opt_ HSTRING Query,
    _In_ WCHAR Delimiter,
    _Outptr_result_maybenull_ HSTRING *Languages)
{
    PCWSTR QueryBuffer;
    HRESULT hr;

    *Languages = NULL;
    hr = WldGetStringBuffer(Query, &QueryBuffer);
    if (FAILED(hr))
        return hr;

    try
    {
        std::vector<std::wstring> Leaves = WldGetLeafLanguages(SortOrder, QueryBuffer);

        return WldHStringFromString(WldJoinList(Leaves, Delimiter), Languages);
    }
    catch (...)
    {
        return WldCaughtResult();
    }
}

extern "C"
HRESULT
WINAPI
LanguagesDatabaseHasChildren(
    _In_opt_ HSTRING Tag,
    _Out_ DWORD *HasChildren)
{
    PCWSTR Buffer;
    HRESULT hr;
    INT Index;

    *HasChildren = 0;
    hr = WldGetStringBuffer(Tag, &Buffer);
    if (FAILED(hr))
        return hr;

    try
    {
        if (!Buffer)
            WldThrow(E_POINTER);

        /* The empty tag is the root of the whole database */
        if (!*Buffer)
        {
            *HasChildren = 1;
            return S_OK;
        }

        Index = WldFind(Buffer);
        if (Index != -1)
            *HasChildren = (WldLanguages[Index].Flags & WLD_FLAG_HAS_CHILDREN) ? 1 : 0;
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
LanguagesDatabaseHasLocalizedContent(
    _In_opt_ PCWSTR Tag,
    _Out_ DWORD *HasContent)
{
    *HasContent = 0;
    if (!Tag)
        return E_POINTER;

    try
    {
        if (!WldIsValid(Tag))
            return E_INVALIDARG;
        *HasContent = (WldFind(Tag) != -1) ? 1 : 0;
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
GetLanguageNames(
    _In_opt_ PCWSTR Tag,
    _Out_writes_(WLD_NAME_BUFFER) PWSTR NativeName,
    _Out_writes_(WLD_NAME_BUFFER) PWSTR EnglishName,
    _Out_writes_(WLD_NAME_BUFFER) PWSTR LocalizedName,
    _Out_writes_(WLD_NAME_BUFFER) PWSTR ScriptName)
{
    WldHString Children;
    PCWSTR Buffer;
    HRESULT hr;

    *NativeName = UNICODE_NULL;
    *EnglishName = UNICODE_NULL;
    *LocalizedName = UNICODE_NULL;
    *ScriptName = UNICODE_NULL;
    if (!Tag)
        return E_POINTER;

    try
    {
        if (!WldIsValid(Tag))
            return E_INVALIDARG;

        /* Only leaf languages have names of their own */
        WldStringRef Ref(Tag);
        hr = LanguagesDatabaseGetChildLanguages(Ref.Get(), WLD_SORT_DISPLAY_NAME, NULL, L';', Children.Put());
        if (FAILED(hr))
            return hr;
        hr = WldGetStringBuffer(Children.Get(), &Buffer);
        if (FAILED(hr))
            return hr;
        if (*Buffer)
            return E_INVALIDARG;

        WldLanguageInfo Info = WldLookup(Tag);
        StringCchCopyW(NativeName, WLD_NAME_BUFFER, Info.Native.c_str());
        StringCchCopyW(LocalizedName, WLD_NAME_BUFFER, Info.Localized.c_str());
        StringCchCopyW(EnglishName, WLD_NAME_BUFFER, Info.English.c_str());
        StringCchCopyW(ScriptName, WLD_NAME_BUFFER, Info.Script.c_str());
    }
    catch (...)
    {
        return WldCaughtResult();
    }
    return S_OK;
}
