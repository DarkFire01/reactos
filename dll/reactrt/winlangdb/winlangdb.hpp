/*
 * PROJECT:     ReactOS Languages Database
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of winlangdb.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <winnls.h>
#include <winreg.h>
#include <objbase.h>
#include <winstring.h>
#include <strsafe.h>

#include <string>
#include <vector>

/* Compact tag layout: language (14 bits), script (8), region (9), variant (7) */
#define WLD_TAG_MASK            0x3FFFFFFFFFULL
#define WLD_LANG_SCRIPT_MASK    0x3FFFFF0000ULL
#define WLD_REGION_MASK         0xFF80ULL
#define WLD_VARIANT_MASK        0x7FULL

#define WLD_TAG_LANGUAGE(Tag)   ((ULONG)(((Tag) >> 24) & 0x3FFF))
#define WLD_TAG_SCRIPT(Tag)     ((ULONG)(((Tag) >> 16) & 0xFF))

/* Private use languages qaa..qtz occupy this language id range */
#define WLD_PRIVATE_LANGUAGE_FIRST  5689
#define WLD_PRIVATE_LANGUAGE_COUNT  520

#define WLD_FLAG_HAS_CHILDREN   0x01
#define WLD_FLAG_VISIBLE        0x02
#define WLD_FLAG_NATIVE_NAME    0x04
#define WLD_FLAG_ALIAS_NAMES    0x08
#define WLD_FLAG_LOCALIZED_NAME 0x10

#define WLD_SCRIPT_COUNT        238
#define WLD_SCRIPT_COMMON       236
#define WLD_SCRIPT_ARABIC       5
#define WLD_SCRIPT_JAPANESE     68
#define WLD_SCRIPT_LATIN        85
#define WLD_SCRIPT_NONE         0xFE

#define WLD_LANGUAGE_COUNT      911

/* Subtag map bits reported by Bcp47GetSubtagMapInternal */
#define WLD_SUBTAG_LANGUAGE     0x01
#define WLD_SUBTAG_EXTLANG      0x02
#define WLD_SUBTAG_SCRIPT       0x04
#define WLD_SUBTAG_REGION       0x08
#define WLD_SUBTAG_VARIANT      0x10

/* Sort orders accepted by the list exports */
#define WLD_SORT_DISPLAY_NAME           2
#define WLD_SORT_SCRIPT_DISPLAY_NAME    4

/* GetLocaleFromLanguageAndRegion flags */
#define WLD_PAIR_RESOLVE        0x01
#define WLD_PAIR_USE_LCID       0x02
#define WLD_PAIR_REQUIRE_VALID  0x04
#define WLD_PAIR_REQUIRE_CONTENT 0x08

#define WLD_E_NO_MATCH          HRESULT_FROM_WIN32(ERROR_NO_MATCH)
#define WLD_LOCALE_BUFFER       85
#define WLD_NAME_BUFFER         256

typedef struct _WLD_SCRIPT
{
    PCWSTR Code;
    PCWSTR Name;
} WLD_SCRIPT;

typedef struct _WLD_LANGUAGE
{
    ULONGLONG Tag;
    ULONGLONG Parent;
    UCHAR Flags;
    UCHAR Script;
} WLD_LANGUAGE;

extern const WLD_SCRIPT WldScripts[WLD_SCRIPT_COUNT];
extern const WLD_LANGUAGE WldLanguages[WLD_LANGUAGE_COUNT];
extern const ULONG WldRestrictedLanguageIds[2];

/* Thrown internally and turned back into an HRESULT at every export */
struct WldError
{
    HRESULT Hr;
};

/* Fast-pass HSTRING over a caller owned buffer */
class WldStringRef
{
public:
    explicit
    WldStringRef(
        _In_ PCWSTR Value)
    {
        if (FAILED(WindowsCreateStringReference(Value, (UINT32)wcslen(Value), &m_Header, &m_String)))
            m_String = NULL;
    }

    HSTRING
    Get() const
    {
        return m_String;
    }

private:
    HSTRING_HEADER m_Header;
    HSTRING m_String;
};

/* Owned HSTRING released on scope exit */
class WldHString
{
public:
    WldHString() = default;
    WldHString(const WldHString&) = delete;
    WldHString& operator=(const WldHString&) = delete;

    ~WldHString()
    {
        WindowsDeleteString(m_String);
    }

    HSTRING*
    Put()
    {
        WindowsDeleteString(m_String);
        m_String = NULL;
        return &m_String;
    }

    HSTRING
    Get() const
    {
        return m_String;
    }

    PCWSTR
    Buffer() const
    {
        return WindowsGetStringRawBuffer(m_String, NULL);
    }

private:
    HSTRING m_String = NULL;
};

/* Registry key closed on scope exit */
class WldRegKey
{
public:
    WldRegKey() = default;
    WldRegKey(const WldRegKey&) = delete;
    WldRegKey& operator=(const WldRegKey&) = delete;

    ~WldRegKey()
    {
        if (m_Key)
            RegCloseKey(m_Key);
    }

    HKEY*
    Put()
    {
        return &m_Key;
    }

    HKEY
    Get() const
    {
        return m_Key;
    }

private:
    HKEY m_Key = NULL;
};

/* CoTaskMem string released on scope exit */
class WldTaskString
{
public:
    WldTaskString() = default;
    WldTaskString(const WldTaskString&) = delete;
    WldTaskString& operator=(const WldTaskString&) = delete;

    ~WldTaskString()
    {
        CoTaskMemFree(m_String);
    }

    PWSTR*
    Put()
    {
        return &m_String;
    }

    PWSTR
    Get() const
    {
        return m_String;
    }

    PWSTR
    Detach()
    {
        PWSTR String = m_String;
        m_String = NULL;
        return String;
    }

private:
    PWSTR m_String = NULL;
};

[[noreturn]]
VOID
WldThrow(
    _In_ HRESULT Hr);

HRESULT
WldResultFromLastError(VOID);

HRESULT
WldCaughtResult(VOID);

PWSTR
WldTaskStringFromString(
    _In_ PCWSTR Value);

/* bcp47langs.dll, delay loaded */
extern "C"
{
HRESULT
WINAPI
Bcp47FromCompactTagInternal(
    _In_ ULONGLONG CompactTag,
    _Outptr_result_maybenull_ HSTRING *Tag);

HRESULT
WINAPI
Bcp47FromLcid(
    _In_ LCID Lcid,
    _Outptr_result_maybenull_ HSTRING *Tag);

HRESULT
WINAPI
Bcp47GetMuiForm(
    _In_ HSTRING Tag,
    _Outptr_result_maybenull_ HSTRING *MuiForm);

HRESULT
WINAPI
Bcp47GetNlsForm(
    _In_ HSTRING Tag,
    _Outptr_result_maybenull_ HSTRING *NlsForm);

HRESULT
WINAPI
Bcp47GetSubtagMapInternal(
    _In_ HSTRING Tag,
    _Out_ ULONG *SubtagMap);

HRESULT
WINAPI
Bcp47IsWellFormed(
    _In_ HSTRING Tag,
    _Out_ BOOL *WellFormed);

HRESULT
WINAPI
Bcp47Normalize(
    _In_ HSTRING Tag,
    _Outptr_result_maybenull_ HSTRING *Normalized);

HRESULT
WINAPI
CompactTagFromBcp47Internal(
    _In_ HSTRING Tag,
    _Out_ ULONGLONG *CompactTag);

HRESULT
WINAPI
AppendUserLanguages(
    _In_ WCHAR Delimiter,
    _In_ PCWSTR Languages);

HRESULT
WINAPI
AppendUserLanguageInputMethods(
    _In_ PCWSTR Language,
    _In_ WCHAR Delimiter,
    _In_ PCWSTR InputMethods);

HRESULT
WINAPI
GetUserLanguageInputMethods(
    _In_ PCWSTR Language,
    _In_ WCHAR Delimiter,
    _Outptr_result_maybenull_ HSTRING *InputMethods);

HRESULT
WINAPI
GetRelevantLocalesFromLanguageTags(
    _In_ PCWSTR Tags,
    _In_ WCHAR Delimiter,
    _In_ ULONG Flags,
    _Outptr_result_maybenull_ PWSTR *Locales);

HRESULT
WINAPI
GetSerializedUserLanguageProfile(
    _Outptr_result_maybenull_ HSTRING *Profile);

HRESULT
WINAPI
SetUserLanguagesInternal(
    _In_ WCHAR Delimiter,
    _In_ PCWSTR Languages);

HRESULT
WINAPI
SetUserLanguagesInternalCore(
    _In_ WCHAR Delimiter,
    _In_ PCWSTR Languages,
    _In_ BOOL SkipSpeller);

HRESULT
WINAPI
SetUserLocaleFromLanguageProfileOptOut(VOID);

HRESULT
WINAPI
ClearUserLocaleFromLanguageProfileOptOut(VOID);
}

/* Exports used internally */
extern "C"
HRESULT
WINAPI
LanguagesDatabaseHasLocalizedContent(
    _In_opt_ PCWSTR Tag,
    _Out_ DWORD *HasContent);

extern "C"
HRESULT
WINAPI
GetLocaleFromLanguageAndRegion(
    _In_opt_ PCWSTR Language,
    _In_opt_ PCWSTR Region,
    _In_ ULONG Flags,
    _Outptr_result_maybenull_ PWSTR *Locale);

/* bcp47.cpp */
BOOLEAN
WldIsWellFormed(
    _In_ PCWSTR Tag);

BOOLEAN
WldIsValid(
    _In_ PCWSTR Tag);

BOOLEAN
WldIsPseudoLanguage(
    _In_ PCWSTR Tag);

ULONG
WldGetSubtagMap(
    _In_ PCWSTR Tag);

ULONGLONG
WldCompactTagFromTag(
    _In_ PCWSTR Tag);

std::wstring
WldTagFromCompactTag(
    _In_ ULONGLONG CompactTag);

std::wstring
WldNormalizeTag(
    _In_ PCWSTR Tag);

BOOLEAN
WldAreEquivalent(
    _In_ PCWSTR Tag1,
    _In_ PCWSTR Tag2);

std::wstring
WldValidNlsTag(
    _In_ PCWSTR Tag);

std::wstring
WldMuiForm(
    _In_ const std::wstring &Tag);

std::wstring
WldStringFromHString(
    _In_opt_ HSTRING String);

HRESULT
WldHStringFromString(
    _In_ const std::wstring &Value,
    _Outptr_result_maybenull_ HSTRING *Result);

HRESULT
WldGetStringBuffer(
    _In_opt_ HSTRING String,
    _Outptr_ PCWSTR *Buffer);

std::vector<std::wstring>
WldSplitList(
    _In_ PCWSTR List,
    _In_ WCHAR Delimiter);

std::wstring
WldJoinList(
    _In_ const std::vector<std::wstring> &Items,
    _In_ WCHAR Delimiter);

VOID
WldNormalizeList(
    _Inout_ std::vector<std::wstring> &Items);

VOID
WldRemoveDuplicates(
    _Inout_ std::vector<std::wstring> &Items);

/* names.cpp */
std::wstring
WldLocaleName(
    _In_ PCWSTR Tag,
    _In_ LCTYPE Type);

std::wstring
WldInvariantLanguageName(
    _In_ ULONGLONG CompactTag);

PCWSTR
WldScriptName(
    _In_ ULONG ScriptIndex);

INT
WldCompareUserLocale(
    _In_ const std::wstring &String1,
    _In_ const std::wstring &String2);

/* langdb.cpp */
struct WldLanguageInfo
{
    std::wstring Native;
    std::wstring Localized;
    std::wstring English;
    std::wstring Script;
    std::wstring Cached;    /* CachedLanguageName registry value */
};

WldLanguageInfo
WldLookup(
    _In_opt_ PCWSTR Tag);

INT
WldFind(
    _In_ PCWSTR Tag);

std::vector<std::wstring>
WldGetChildLanguages(
    _In_opt_ PCWSTR Tag,
    _In_ INT SortOrder,
    _In_opt_ PCWSTR Query);

std::vector<std::wstring>
WldGetLeafLanguages(
    _In_ INT SortOrder,
    _In_opt_ PCWSTR Query);

std::wstring
WldIsoScriptName(
    _In_opt_ PCWSTR Code);

/* apiset.cpp */
BOOLEAN
WldIsImeScript(
    _In_ ULONG Script);

BOOLEAN
WldUpdateGlobalSpellerKey(
    _In_ WCHAR Delimiter,
    _In_ PCWSTR Languages);

BOOLEAN
WldIsInputSettingPresent(VOID);

std::wstring
WldGetEnabledKeyboards(VOID);

VOID
WldAddDefaultInputMethod(
    _In_ const std::wstring &Language);

VOID
WldNotifyUILanguageChange(VOID);
