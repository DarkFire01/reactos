/*
 * PROJECT:     ReactOS Languages Database
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Language tag helpers over bcp47langs and string list utilities
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "winlangdb.hpp"

#include <new>

static const PCWSTR WldPseudoLanguages[] =
{
    L"qps-ploc",
    L"qps-plocm",
    L"qps-ploca",
    L"ar-ploc-SA",
    L"ja-ploc-JP",
    L"en-locr-US",
};

VOID
WldThrow(
    _In_ HRESULT Hr)
{
    throw WldError{ Hr };
}

HRESULT
WldResultFromLastError(VOID)
{
    DWORD Error = GetLastError();

    if ((LONG)Error > 0)
        return HRESULT_FROM_WIN32(Error);
    return (HRESULT)Error;
}

HRESULT
WldCaughtResult(VOID)
{
    try
    {
        throw;
    }
    catch (const WldError &Error)
    {
        return Error.Hr;
    }
    catch (const std::bad_alloc &)
    {
        return E_OUTOFMEMORY;
    }
    catch (...)
    {
        return E_UNEXPECTED;
    }
}

PWSTR
WldTaskStringFromString(
    _In_ PCWSTR Value)
{
    SIZE_T Size = (wcslen(Value) + 1) * sizeof(*Value);
    PWSTR Copy = (PWSTR)CoTaskMemAlloc(Size);

    if (!Copy)
        WldThrow(E_OUTOFMEMORY);
    CopyMemory(Copy, Value, Size);
    return Copy;
}

BOOLEAN
WldIsWellFormed(
    _In_ PCWSTR Tag)
{
    WldStringRef Ref(Tag);
    BOOL WellFormed = FALSE;

    if (FAILED(Bcp47IsWellFormed(Ref.Get(), &WellFormed)))
        return FALSE;
    return WellFormed != FALSE;
}

BOOLEAN
WldIsPseudoLanguage(
    _In_ PCWSTR Tag)
{
    for (PCWSTR Pseudo : WldPseudoLanguages)
    {
        if (CompareStringOrdinal(Tag, -1, Pseudo, -1, TRUE) == CSTR_EQUAL)
            return TRUE;
    }
    return FALSE;
}

ULONG
WldGetSubtagMap(
    _In_ PCWSTR Tag)
{
    WldStringRef Ref(Tag);
    ULONG Map = 0;

    if (FAILED(Bcp47GetSubtagMapInternal(Ref.Get(), &Map)))
        return 0;
    return Map;
}

ULONGLONG
WldCompactTagFromTag(
    _In_ PCWSTR Tag)
{
    WldStringRef Ref(Tag);
    ULONGLONG CompactTag = 0;

    if (FAILED(CompactTagFromBcp47Internal(Ref.Get(), &CompactTag)))
        return 0;
    return CompactTag;
}

/*
 * bcp47mrm is not part of ReactOS, so validity is judged from what bcp47langs
 * reports: every subtag the parser saw has to map into the compact tag.
 */
BOOLEAN
WldIsValid(
    _In_ PCWSTR Tag)
{
    ULONG Map;
    ULONGLONG CompactTag;

    if (!WldIsWellFormed(Tag))
        return FALSE;
    if (WldIsPseudoLanguage(Tag))
        return TRUE;

    Map = WldGetSubtagMap(Tag);
    if (!(Map & WLD_SUBTAG_LANGUAGE))
        return FALSE;

    CompactTag = WldCompactTagFromTag(Tag);
    if (WLD_TAG_LANGUAGE(CompactTag) == 0)
        return FALSE;
    if ((Map & WLD_SUBTAG_SCRIPT) && WLD_TAG_SCRIPT(CompactTag) == 0)
        return FALSE;
    if ((Map & WLD_SUBTAG_REGION) && !(CompactTag & WLD_REGION_MASK))
        return FALSE;
    if ((Map & WLD_SUBTAG_VARIANT) && !(CompactTag & WLD_VARIANT_MASK))
        return FALSE;
    return TRUE;
}

std::wstring
WldTagFromCompactTag(
    _In_ ULONGLONG CompactTag)
{
    WldHString Tag;
    HRESULT hr;

    if (!CompactTag)
        return std::wstring();

    hr = Bcp47FromCompactTagInternal(CompactTag, Tag.Put());
    if (FAILED(hr))
        WldThrow(hr);
    return std::wstring(Tag.Buffer());
}

std::wstring
WldNormalizeTag(
    _In_ PCWSTR Tag)
{
    WldStringRef Ref(Tag);
    WldHString Normalized;
    HRESULT hr;

    hr = Bcp47Normalize(Ref.Get(), Normalized.Put());
    if (FAILED(hr))
        WldThrow(hr);
    return std::wstring(Normalized.Buffer());
}

BOOLEAN
WldAreEquivalent(
    _In_ PCWSTR Tag1,
    _In_ PCWSTR Tag2)
{
    std::wstring Second = WldNormalizeTag(Tag2);
    std::wstring First = WldNormalizeTag(Tag1);

    return First == Second;
}

std::wstring
WldValidNlsTag(
    _In_ PCWSTR Tag)
{
    WldStringRef Ref(Tag);
    WldHString NlsForm;
    PCWSTR Buffer;
    HRESULT hr;

    hr = Bcp47GetNlsForm(Ref.Get(), NlsForm.Put());
    if (FAILED(hr))
        WldThrow(hr);

    Buffer = NlsForm.Buffer();
    if (!IsValidLocaleName(Buffer))
        return std::wstring();
    return std::wstring(Buffer);
}

std::wstring
WldMuiForm(
    _In_ const std::wstring &Tag)
{
    WldStringRef Ref(Tag.c_str());
    WldHString MuiForm;

    if (FAILED(Bcp47GetMuiForm(Ref.Get(), MuiForm.Put())))
        return std::wstring();
    return std::wstring(MuiForm.Buffer());
}

std::wstring
WldStringFromHString(
    _In_opt_ HSTRING String)
{
    UINT32 Length = 0;
    PCWSTR Buffer = WindowsGetStringRawBuffer(String, &Length);

    return std::wstring(Buffer, Length);
}

HRESULT
WldHStringFromString(
    _In_ const std::wstring &Value,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    return WindowsCreateString(Value.c_str(), (UINT32)Value.size(), Result);
}

HRESULT
WldGetStringBuffer(
    _In_opt_ HSTRING String,
    _Outptr_ PCWSTR *Buffer)
{
    BOOL EmbeddedNull = FALSE;

    WindowsStringHasEmbeddedNull(String, &EmbeddedNull);
    if (EmbeddedNull)
    {
        *Buffer = NULL;
        return E_INVALIDARG;
    }

    *Buffer = WindowsGetStringRawBuffer(String, NULL);
    return S_OK;
}

std::vector<std::wstring>
WldSplitList(
    _In_ PCWSTR List,
    _In_ WCHAR Delimiter)
{
    std::vector<std::wstring> Items;
    PCWSTR Cursor = List;

    if (!Delimiter)
    {
        /* Double null terminated list */
        while (*Cursor)
        {
            SIZE_T Length = wcslen(Cursor);

            Items.emplace_back(Cursor, Length);
            Cursor += Length + 1;
        }
        return Items;
    }

    while (*Cursor)
    {
        PCWSTR End = wcschr(Cursor, Delimiter);

        if (!End)
            End = Cursor + wcslen(Cursor);
        if (End != Cursor)
            Items.emplace_back(Cursor, End - Cursor);
        if (!*End)
            break;
        Cursor = End + 1;
    }
    return Items;
}

std::wstring
WldJoinList(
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
        Result.append(Item);
        First = FALSE;
    }

    /* A null delimiter produces a double null terminated list */
    if (!Delimiter && !Result.empty())
        Result.push_back(UNICODE_NULL);
    return Result;
}

VOID
WldNormalizeList(
    _Inout_ std::vector<std::wstring> &Items)
{
    std::vector<std::wstring> Normalized;

    Normalized.reserve(Items.size());
    for (const std::wstring &Item : Items)
    {
        std::wstring Tag = WldNormalizeTag(Item.c_str());

        if (!Tag.empty())
            Normalized.push_back(std::move(Tag));
    }
    Items.swap(Normalized);
}

VOID
WldRemoveDuplicates(
    _Inout_ std::vector<std::wstring> &Items)
{
    std::vector<std::wstring> Unique;

    Unique.reserve(Items.size());
    for (std::wstring &Item : Items)
    {
        BOOLEAN Seen = FALSE;

        for (const std::wstring &Kept : Unique)
        {
            if (Kept == Item)
            {
                Seen = TRUE;
                break;
            }
        }
        if (!Seen)
            Unique.push_back(std::move(Item));
    }
    Items.swap(Unique);
}
