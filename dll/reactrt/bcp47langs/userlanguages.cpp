/*
 * PROJECT:     ReactOS BCP47 Language Classes
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     User language profile
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "bcp47core.hpp"
#include <algorithm>
#include <cmath>

extern "C"
LONG
NTAPI
NtSetDefaultLocale(
    _In_ BOOLEAN UserProfile,
    _In_ LCID DefaultLocaleId);

extern "C"
BOOLEAN
NTAPI
RtlIsMultiSessionSku(VOID);

const PCWSTR LtProfileKey = L"Control Panel\\International\\User Profile";
const PCWSTR LtDesktopKey = L"Control Panel\\Desktop";

static const PCWSTR AcceptLanguageKey = L"Software\\Microsoft\\Internet Explorer\\International";
static const PCWSTR InternationalKey = L"Control Panel\\International";

/* NotifyUILanguageChange flag for a user language list change */
static const DWORD UiLanguageChanged = 0x20;

/* Transient LCIDs handed out to languages that have no NLS locale */
static const LCID TransientLcids[] =
{
    0x2000, 0x2400, 0x2800, 0x2C00, 0x3000, 0x3400,
    0x3800, 0x3C00, 0x4000, 0x4400, 0x4800, 0x4C00
};

/* Script groups that may only appear once in the user language list */
static const struct
{
    USHORT Script;
    USHORT Language;
} ExclusiveScripts[] =
{
    { 55, 0 },
    { 56, 0 },
    { 40, 166 }
};

BOOLEAN
LtRegGetString(
    _In_ HKEY Root,
    _In_opt_ PCWSTR Path,
    _In_ PCWSTR Name,
    _Out_ std::wstring &Out)
{
    std::vector<WCHAR> Buffer;
    DWORD Size = 0;

    Out.clear();
    if (RegGetValueW(Root, Path, Name, RRF_RT_REG_SZ, nullptr, nullptr, &Size) != ERROR_SUCCESS)
        return FALSE;
    Buffer.resize(Size / sizeof(WCHAR) + 1);
    Size = (DWORD)(Buffer.size() * sizeof(WCHAR));
    if (RegGetValueW(Root, Path, Name, RRF_RT_REG_SZ, nullptr, Buffer.data(), &Size) != ERROR_SUCCESS)
        return FALSE;
    Out = Buffer.data();
    return TRUE;
}

BOOLEAN
LtRegGetMultiString(
    _In_ HKEY Root,
    _In_opt_ PCWSTR Path,
    _In_ PCWSTR Name,
    _Out_ std::vector<std::wstring> &Out)
{
    std::vector<WCHAR> Buffer;
    DWORD Size = 0;

    Out.clear();
    if (RegGetValueW(Root, Path, Name, RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &Size) != ERROR_SUCCESS)
        return FALSE;
    Buffer.assign(Size / sizeof(WCHAR) + 2, UNICODE_NULL);
    Size = (DWORD)((Buffer.size() - 2) * sizeof(WCHAR));
    if (RegGetValueW(Root, Path, Name, RRF_RT_REG_MULTI_SZ, nullptr, Buffer.data(), &Size) != ERROR_SUCCESS)
        return FALSE;
    Out = LtSplitList(Buffer.data(), UNICODE_NULL);
    return TRUE;
}

BOOLEAN
LtRegGetDword(
    _In_ HKEY Root,
    _In_opt_ PCWSTR Path,
    _In_ PCWSTR Name,
    _Out_ PDWORD Value)
{
    DWORD Size = sizeof(*Value);

    *Value = 0;
    return RegGetValueW(Root, Path, Name, RRF_RT_REG_DWORD, nullptr, Value, &Size) == ERROR_SUCCESS;
}

static
LONG
WriteValue(
    _In_ HKEY Root,
    _In_opt_ PCWSTR Path,
    _In_ PCWSTR Name,
    _In_ DWORD Type,
    _In_reads_bytes_(Size) const void *Data,
    _In_ DWORD Size)
{
    HKEY Key;
    LONG Error;

    Error = RegCreateKeyExW(Root, Path ? Path : L"", 0, nullptr, 0, KEY_SET_VALUE, nullptr, &Key, nullptr);
    if (Error != ERROR_SUCCESS)
        return Error;
    Error = RegSetValueExW(Key, Name, 0, Type, (const BYTE *)Data, Size);
    RegCloseKey(Key);
    return Error;
}

LONG
LtRegSetString(
    _In_ HKEY Root,
    _In_opt_ PCWSTR Path,
    _In_ PCWSTR Name,
    _In_ const std::wstring &Value)
{
    return WriteValue(Root, Path, Name, REG_SZ, Value.c_str(), (DWORD)((Value.size() + 1) * sizeof(WCHAR)));
}

LONG
LtRegSetMultiString(
    _In_ HKEY Root,
    _In_opt_ PCWSTR Path,
    _In_ PCWSTR Name,
    _In_ const std::vector<std::wstring> &Items)
{
    std::wstring Data = LtJoinList(Items, UNICODE_NULL);

    return WriteValue(Root, Path, Name, REG_MULTI_SZ, Data.c_str(), (DWORD)((Data.size() + 1) * sizeof(WCHAR)));
}

LONG
LtRegSetDword(
    _In_ HKEY Root,
    _In_opt_ PCWSTR Path,
    _In_ PCWSTR Name,
    _In_ DWORD Value)
{
    return WriteValue(Root, Path, Name, REG_DWORD, &Value, sizeof(Value));
}

LONG
LtRegDeleteValue(
    _In_ HKEY Root,
    _In_opt_ PCWSTR Path,
    _In_ PCWSTR Name)
{
    HKEY Key;
    LONG Error;

    Error = RegOpenKeyExW(Root, Path, 0, KEY_SET_VALUE, &Key);
    if (Error != ERROR_SUCCESS)
        return Error;
    Error = RegDeleteValueW(Key, Name);
    RegCloseKey(Key);
    return Error;
}

std::wstring
LtNormalizeTag(
    _In_opt_ PCWSTR Tag)
{
    if (!Tag || !*Tag)
        return std::wstring();

    LangTag Parsed(Tag);
    if (!Parsed.IsWellFormed())
        return std::wstring();
    return Parsed.Normalize();
}

std::wstring
LtMuiTag(
    _In_opt_ PCWSTR Tag)
{
    std::wstring Mui;

    if (!Tag || !*Tag)
        return Mui;

    LangTag Parsed(Tag);
    if (!Parsed.IsWellFormed() || FAILED(Parsed.MuiForm(Mui)))
        Mui.clear();
    return Mui;
}

void
LtNormalizeList(
    _Inout_ std::vector<std::wstring> &Items)
{
    std::vector<std::wstring> Kept;

    Kept.reserve(Items.size());
    for (const std::wstring &Item : Items)
    {
        std::wstring Normal = LtNormalizeTag(Item.c_str());

        if (!Normal.empty())
            Kept.push_back(std::move(Normal));
    }
    Items.swap(Kept);
}

BOOLEAN
LtListHas(
    _In_ const std::vector<std::wstring> &Items,
    _In_ const std::wstring &Item)
{
    return std::find(Items.begin(), Items.end(), Item) != Items.end();
}

void
LtUniqueList(
    _Inout_ std::vector<std::wstring> &Items)
{
    std::vector<std::wstring> Kept;

    Kept.reserve(Items.size());
    for (std::wstring &Item : Items)
    {
        if (!LtListHas(Kept, Item))
            Kept.push_back(std::move(Item));
    }
    Items.swap(Kept);
}

static
BOOLEAN
InScriptGroup(
    _In_ const std::wstring &Tag,
    _In_ USHORT Script,
    _In_ USHORT Language)
{
    ULONGLONG Packed = LangTag(Tag.c_str()).Packed();

    if (Language && LT_LANG_OF(Packed) != Language)
        return FALSE;
    return LT_SCRIPT_OF(Packed) == Script;
}

void
LtCleanUserLanguages(
    _Inout_ std::vector<std::wstring> &Items,
    _In_ BOOLEAN PreferLast)
{
    LtNormalizeList(Items);

    for (const auto &Group : ExclusiveScripts)
    {
        size_t Keep = 0;

        while (Keep < Items.size() && !InScriptGroup(Items[Keep], Group.Script, Group.Language))
            Keep++;
        if (Keep + 1 >= Items.size())
            continue;

        if (PreferLast && InScriptGroup(Items.back(), Group.Script, Group.Language))
            Items[Keep] = Items.back();
        for (size_t Index = Keep + 1; Index < Items.size(); Index++)
        {
            if (InScriptGroup(Items[Index], Group.Script, Group.Language))
                Items[Index] = Items[Keep];
        }
    }
    LtUniqueList(Items);
}

/* A neutral right after a specific tag of the same language and script adds nothing */
static
void
DropShadowedNeutrals(
    _Inout_ std::vector<std::wstring> &Items)
{
    size_t Index = 1;

    while (Index < Items.size())
    {
        LangTag Before(Items[Index - 1].c_str());
        LangTag After(Items[Index].c_str());

        if ((Before.Present() & LT_REGION) && !(After.Present() & LT_REGION) &&
            LtDistance(Items[Index - 1].c_str(), Items[Index].c_str()) <= 25)
        {
            Items.erase(Items.begin() + Index);
            continue;
        }
        Index++;
    }
}

/* Preferred UI language of the session, led by a pending display language */
static
std::vector<std::wstring>
SessionDisplayLanguages()
{
    std::vector<std::wstring> Result, Pending;
    ULONG Count = 0, Length = 0;

    if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &Count, nullptr, &Length) && Length)
    {
        std::vector<WCHAR> Buffer(Length + 1, UNICODE_NULL);

        if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &Count, Buffer.data(), &Length) && Buffer[0])
            Result.emplace_back(Buffer.data());
    }

    if (LtRegGetMultiString(HKEY_CURRENT_USER, LtDesktopKey, L"PreferredUILanguagesPending", Pending) && !Pending.empty())
    {
        std::wstring Tag = LtNormalizeTag(Pending.front().c_str());

        if (!Tag.empty())
            Result.insert(Result.begin(), Tag);
    }
    return Result;
}

std::vector<std::wstring>
LtDisplayLanguages()
{
    std::vector<std::wstring> Result = SessionDisplayLanguages();

    LtNormalizeList(Result);
    DropShadowedNeutrals(Result);
    LtUniqueList(Result);
    return Result;
}

static
BOOL
CALLBACK
CollectUiLanguage(
    _In_ LPWSTR Name,
    _In_ LONG_PTR Context)
{
    reinterpret_cast<std::vector<std::wstring> *>(Context)->emplace_back(Name);
    return TRUE;
}

std::vector<std::wstring>
LtInstalledLanguages()
{
    std::vector<std::wstring> Result = LtDisplayLanguages();

    EnumUILanguagesW(CollectUiLanguage, MUI_LANGUAGE_NAME | MUI_LANGUAGE_INSTALLED, (LONG_PTR)&Result);
    LtNormalizeList(Result);
    LtUniqueList(Result);
    return Result;
}

std::vector<std::wstring>
LtProfileLanguages(
    _In_ HKEY Root,
    _In_ PCWSTR Path)
{
    std::vector<std::wstring> Result;

    LtRegGetMultiString(Root, Path, L"Languages", Result);
    return Result;
}

std::vector<std::wstring>
LtUserLanguagesFromRaw(
    _In_ std::vector<std::wstring> Raw)
{
    LtCleanUserLanguages(Raw, FALSE);
    if (Raw.empty())
        Raw = LtDisplayLanguages();
    return Raw;
}

std::vector<std::wstring>
LtReadUserLanguages()
{
    return LtUserLanguagesFromRaw(LtProfileLanguages(HKEY_CURRENT_USER, LtProfileKey));
}

std::wstring
LtAppropriateLocale(
    _In_ const std::vector<std::wstring> &Languages,
    _In_ const std::wstring &DisplayLanguage)
{
    for (const std::wstring &Item : Languages)
    {
        std::wstring Nls = LangTag(Item.c_str()).NlsForm();

        if (LtDistance(Nls.c_str(), DisplayLanguage.c_str()) <= 25 && IsValidLocaleName(Nls.c_str()))
            return Nls;
    }
    return LangTag(DisplayLanguage.c_str()).NlsForm();
}

static
std::wstring
FirstDisplayLanguage()
{
    std::vector<std::wstring> Display = LtDisplayLanguages();

    return Display.empty() ? std::wstring() : Display.front();
}

BOOLEAN
LtCurrentUserIsSystem()
{
    HANDLE Token = nullptr;
    BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD Length = sizeof(Buffer);
    BOOLEAN Result = FALSE;

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token) &&
        !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
    {
        return FALSE;
    }
    if (GetTokenInformation(Token, TokenUser, Buffer, Length, &Length))
        Result = IsWellKnownSid(((PTOKEN_USER)Buffer)->User.Sid, WinLocalSystemSid) != FALSE;
    CloseHandle(Token);
    return Result;
}

void
LtNotifyLanguageChange()
{
    typedef BOOL (WINAPI *PFN_NOTIFY)(DWORD Flags, PCWSTR Previous, PCWSTR Current, ULONG Reserved, PULONG Status);
    HMODULE Kernel = GetModuleHandleW(L"kernel32.dll");
    PFN_NOTIFY Notify = Kernel ? (PFN_NOTIFY)GetProcAddress(Kernel, "NotifyUILanguageChange") : nullptr;

    if (Notify && !LtCurrentUserIsSystem())
        Notify(UiLanguageChanged, nullptr, nullptr, 0, nullptr);
}

/* NlsUpdateLocale is not available, so the locale is written the way intl.cpl does it */
static
void
StoreUserLocale(
    _In_ const std::wstring &Locale)
{
    LCID Lcid = LocaleNameToLCID(Locale.c_str(), 0);
    WCHAR Text[16];

    if (!Lcid)
        return;
    swprintf(Text, ARRAYSIZE(Text), L"%08lx", (ULONG)Lcid);
    LtRegSetString(HKEY_CURRENT_USER, InternationalKey, L"Locale", Text);
    LtRegSetString(HKEY_CURRENT_USER, InternationalKey, L"LocaleName", Locale);
    NtSetDefaultLocale(TRUE, Lcid);
    SendNotifyMessageW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"intl");
}

static
BOOLEAN
LocaleFollowsProfile()
{
    DWORD OptOut;

    LtRegGetDword(HKEY_CURRENT_USER, LtProfileKey, L"UserLocaleFromLanguageProfileOptOut", &OptOut);
    return OptOut == 0;
}

/* Moves the user locale along with the language profile unless the user opted out */
static
void
FollowUserLocale(
    _In_ const std::vector<std::wstring> &Languages,
    _In_ const std::wstring &PreviousDisplay)
{
    WCHAR Current[LOCALE_NAME_MAX_LENGTH] = { 0 };
    std::wstring Display, Wanted, Have;

    if (!LocaleFollowsProfile())
        return;

    Display = FirstDisplayLanguage();
    Wanted = LtAppropriateLocale(Languages, Display);
    GetUserDefaultLocaleName(Current, ARRAYSIZE(Current));
    Have = Current;
    Have = Have.substr(0, Have.find(L'_'));

    if (Wanted == Have)
        return;
    if (PreviousDisplay != Display || LtDistance(Have.c_str(), Wanted.c_str()) <= 25)
        StoreUserLocale(Wanted);
}

void
LtUpdateUserLocale()
{
    FollowUserLocale(LtReadUserLanguages(), std::wstring());
}

static
std::vector<LCID>
TransientLcidsInUse()
{
    std::vector<LCID> Used;
    WCHAR Name[LT_MAX_TAG + 1];
    HKEY Profile;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, LtProfileKey, 0, KEY_READ, &Profile) != ERROR_SUCCESS)
        return Used;
    for (DWORD Index = 0;; Index++)
    {
        DWORD Length = ARRAYSIZE(Name);
        DWORD Value;

        if (RegEnumKeyExW(Profile, Index, Name, &Length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
            break;
        if (LtRegGetDword(Profile, Name, L"TransientLangId", &Value))
            Used.push_back(Value);
    }
    RegCloseKey(Profile);
    return Used;
}

static
LCID
NextTransientLcid()
{
    std::vector<LCID> Used = TransientLcidsInUse();

    for (LCID Candidate : TransientLcids)
    {
        if (std::find(Used.begin(), Used.end(), Candidate) == Used.end())
            return Candidate;
    }
    return 0;
}

/* Creates the per language key and assigns a transient LCID when NLS has none */
static
HRESULT
EnsureLanguageKey(
    _In_ const std::wstring &Tag)
{
    std::wstring Path = std::wstring(LtProfileKey) + L"\\" + Tag;
    HKEY Key;
    LCID Lcid;
    LONG Error;

    Error = RegCreateKeyExW(HKEY_CURRENT_USER, Path.c_str(), 0, nullptr, 0, KEY_READ | KEY_SET_VALUE, nullptr, &Key, nullptr);
    if (Error != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Error);

    Lcid = LtLcidFromTag(Tag.c_str(), Key);
    if (!Lcid)
    {
        Lcid = NextTransientLcid();
        if (!Lcid)
        {
            RegCloseKey(Key);
            return E_INVALIDARG;
        }
        RegSetValueExW(Key, L"TransientLangId", 0, REG_DWORD, (const BYTE *)&Lcid, sizeof(Lcid));
    }
    RegCloseKey(Key);
    return S_OK;
}

/* Deletes language keys that are no longer in the list */
static
void
PruneLanguageKeys(
    _In_ const std::vector<std::wstring> &Languages)
{
    std::vector<std::wstring> Stale;
    WCHAR Name[256];
    HKEY Profile;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, LtProfileKey, 0, KEY_READ | DELETE | KEY_SET_VALUE, &Profile) != ERROR_SUCCESS)
        return;
    for (DWORD Index = 0;; Index++)
    {
        DWORD Length = ARRAYSIZE(Name);

        if (RegEnumKeyExW(Profile, Index, Name, &Length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
            break;
        if (!LtListHas(Languages, Name))
            Stale.emplace_back(Name);
    }
    for (const std::wstring &Name : Stale)
        RegDeleteTreeW(Profile, Name.c_str());
    RegCloseKey(Profile);
}

/* Touch keyboard hints derived from the scripts and languages in the profile */
static
void
WriteTypingKeys(
    _In_ const std::vector<std::wstring> &Languages,
    _In_ BOOLEAN WithPrediction)
{
    static const PCWSTR CasedScripts[] = { L"Latn", L"Grek", L"Cyrl", L"Armn" };
    BOOLEAN Casing = FALSE, ShiftLock = FALSE, Prediction = FALSE;

    for (const std::wstring &Item : Languages)
    {
        LangTag Tag(Item.c_str());

        if (!Casing || !ShiftLock)
        {
            std::wstring Script;

            Tag.Format(LT_SCRIPT | LT_FORCE_SCRIPT, Script);
            if (std::find_if(std::begin(CasedScripts), std::end(CasedScripts),
                             [&](PCWSTR Code) { return Script == Code; }) != std::end(CasedScripts))
            {
                Casing = ShiftLock = TRUE;
            }
            else if (Script == L"Copt")
            {
                Casing = TRUE;
            }
            else if (Script == L"Hebr")
            {
                ShiftLock = TRUE;
            }
        }

        if (!Prediction)
        {
            std::wstring Language;

            Tag.Format(LT_LANGUAGE, Language);
            if (Language != L"zh" && Language != L"ja" && Language != L"ko")
                Prediction = TRUE;
        }
    }

    if (WithPrediction)
    {
        LtRegSetDword(HKEY_CURRENT_USER, LtProfileKey, L"ShowAutoCorrection", Prediction);
        LtRegSetDword(HKEY_CURRENT_USER, LtProfileKey, L"ShowTextPrediction", Prediction);
    }
    LtRegSetDword(HKEY_CURRENT_USER, LtProfileKey, L"ShowCasing", Casing);
    LtRegSetDword(HKEY_CURRENT_USER, LtProfileKey, L"ShowShiftLock", ShiftLock);
}

/* Builds an Accept-Language header with descending quality values */
static
HRESULT
AcceptHeader(
    _In_ const std::vector<std::wstring> &Languages,
    _Out_ std::wstring &Header)
{
    std::vector<std::wstring> Items = Languages, Expanded;
    size_t Count;
    int Digits;

    Header.clear();
    LtNormalizeList(Items);
    LtUniqueList(Items);
    if (Items.empty())
        return E_INVALIDARG;

    for (const std::wstring &Item : Items)
    {
        std::wstring Neutral;

        Expanded.push_back(Item);
        LangTag Tag(Item.c_str());
        if (Tag.IsWellFormed() && SUCCEEDED(Tag.Format(LT_LANGUAGE | LT_EXTLANG | LT_SCRIPT, Neutral)))
            Expanded.push_back(Neutral);
    }

    /* A tag repeated later wins over its earlier copies */
    Items.clear();
    for (size_t Index = Expanded.size(); Index-- > 0;)
    {
        if (!LtListHas(Items, Expanded[Index]))
            Items.insert(Items.begin(), Expanded[Index]);
    }

    Count = Items.size();
    Digits = (int)ceilf(log10f((float)Count));
    for (size_t Index = 0; Index < Count; Index++)
    {
        WCHAR Quality[10];

        if (!Index)
        {
            Header = Items[0];
            continue;
        }
        swprintf(Quality, ARRAYSIZE(Quality), L"%#.*g", Digits, (double)(int)(Count - Index) / (double)(int)Count);
        Header += L",";
        Header += Items[Index];
        Header += L";q=";
        Header += Quality;
    }
    return S_OK;
}

static
void
WriteAcceptLanguages(
    _In_ const std::vector<std::wstring> &Languages)
{
    std::wstring Header;
    DWORD OptOut;

    LtRegGetDword(HKEY_CURRENT_USER, LtProfileKey, L"HttpAcceptLanguageOptOut", &OptOut);
    if (OptOut)
        return;
    if (SUCCEEDED(AcceptHeader(Languages, Header)))
        LtRegSetString(HKEY_CURRENT_USER, AcceptLanguageKey, L"AcceptLanguage", Header);
}

static
BOOLEAN
DisplayLanguageLockedByPolicy()
{
    static const PCWSTR MachinePolicy = L"SOFTWARE\\Policies\\Microsoft\\MUI\\Settings";
    std::wstring Value;
    DWORD Lock;

    if (LtRegGetDword(HKEY_LOCAL_MACHINE, MachinePolicy, L"MachineUILock", &Lock) && Lock == 1)
        return TRUE;
    if (LtRegGetString(HKEY_LOCAL_MACHINE, MachinePolicy, L"PreferredUILanguages", Value) && !Value.empty())
        return TRUE;
    return LtRegGetString(HKEY_CURRENT_USER, L"SOFTWARE\\Policies\\Microsoft\\Control Panel\\Desktop",
                          L"PreferredUILanguages", Value) && !Value.empty();
}

static
void
StorePreviousDisplayLanguages()
{
    std::vector<std::wstring> Mui;

    for (const std::wstring &Item : LtDisplayLanguages())
    {
        std::wstring Form = LtMuiTag(Item.c_str());

        if (!Form.empty())
            Mui.push_back(Form);
    }
    if (!Mui.empty())
        LtRegSetMultiString(HKEY_CURRENT_USER, LtDesktopKey, L"PreviousPreferredUILanguages", Mui);
}

HRESULT
LtApplyUserLanguages(
    _In_ std::vector<std::wstring> Languages,
    _In_ BOOLEAN TypingPrediction,
    _In_ BOOLEAN Notify,
    _In_ ULONG Mode)
{
    HRESULT hr;

    PruneLanguageKeys(Languages);
    for (const std::wstring &Item : Languages)
    {
        hr = EnsureLanguageKey(Item);
        if (FAILED(hr))
            return hr;
    }

    Languages.erase(std::remove_if(Languages.begin(), Languages.end(),
                                   [](const std::wstring &Item) { return Item.empty(); }),
                    Languages.end());
    LtRegSetMultiString(HKEY_CURRENT_USER, LtProfileKey, L"Languages", Languages);
    WriteTypingKeys(Languages, TypingPrediction);

    if (Mode == LT_APPLY_PROFILE_ONLY)
        return S_OK;

    BOOLEAN System = LtCurrentUserIsSystem();
    if (System && RtlIsMultiSessionSku())
        return S_OK;

    WriteAcceptLanguages(Languages);
    std::wstring PreviousDisplay = FirstDisplayLanguage();

    if (Mode != LT_APPLY_FULL)
    {
        LtUpdateUserLocale();
    }
    else if (!DisplayLanguageLockedByPolicy())
    {
        StorePreviousDisplayLanguages();
        LtWriteDisplayLanguages(Languages);
        FollowUserLocale(Languages, PreviousDisplay);
    }

    if (Notify && !System)
        LtNotifyLanguageChange();
    return S_OK;
}

static
HRESULT
StoreLanguageList(
    _In_ WCHAR Delimiter,
    _In_opt_ PCWSTR List,
    _In_ ULONG Mode)
{
    std::vector<std::wstring> Languages;

    if (!List)
        return E_POINTER;
    Languages = LtSplitList(List, Delimiter);
    LtCleanUserLanguages(Languages, FALSE);
    if (Languages.empty())
        return E_INVALIDARG;
    return LtApplyUserLanguages(Languages, FALSE, TRUE, Mode);
}

/* Appends to the stored list; the list is rewritten when it grew or when forced */
static
HRESULT
AppendLanguages(
    _In_ std::vector<std::wstring> Added,
    _In_ BOOLEAN Force)
{
    std::vector<std::wstring> Current;
    size_t Before;

    LtCleanUserLanguages(Added, FALSE);
    if (Added.empty())
        return E_INVALIDARG;

    Current = LtProfileLanguages(HKEY_CURRENT_USER, LtProfileKey);
    LtCleanUserLanguages(Current, FALSE);
    Before = Current.size();
    Current.insert(Current.end(), Added.begin(), Added.end());
    LtCleanUserLanguages(Current, Force);
    if (!Force && Current.size() <= Before)
        return S_OK;
    return LtApplyUserLanguages(Current, TRUE, FALSE, LT_APPLY_FULL);
}

static
HRESULT
OptOutValue(
    _In_ PCWSTR Name,
    _Out_ bool *Result)
{
    DWORD Value;

    if (!Result)
        return E_POINTER;
    LtRegGetDword(HKEY_CURRENT_USER, LtProfileKey, Name, &Value);
    *Result = Value != 0;
    return S_OK;
}

extern "C"
{

HRESULT
WINAPI
GetUserLanguages(
    _In_ WCHAR Delimiter,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    *Result = nullptr;
    return LtMakeHString(LtJoinList(LtReadUserLanguages(), Delimiter), Result);
}

HRESULT
WINAPI
GetAppropriateUserLocaleForUserLanguages(
    _Outptr_result_maybenull_ HSTRING *Result)
{
    *Result = nullptr;
    return LtMakeHString(LtAppropriateLocale(LtReadUserLanguages(), FirstDisplayLanguage()), Result);
}

HRESULT
WINAPI
GetClosestMatchingUserLanguage(
    _In_ PCWSTR Language,
    _In_ INT Threshold,
    _Out_writes_(LT_MAX_TAG + 1) PWSTR Result)
{
    std::vector<std::wstring> Languages = LtReadUserLanguages();
    const std::wstring *Best = nullptr;
    INT BestScore = Threshold - 1;

    *Result = UNICODE_NULL;
    for (const std::wstring &Item : Languages)
    {
        INT Score = 100 - LtDistance(Language, Item.c_str());

        if (Score > BestScore)
        {
            BestScore = Score;
            Best = &Item;
        }
    }
    if (Best)
        wcsncpy_s(Result, LT_MAX_TAG + 1, Best->c_str(), _TRUNCATE);
    return S_OK;
}

HRESULT
WINAPI
SetUserLanguagesInternal(
    _In_ WCHAR Delimiter,
    _In_opt_ PCWSTR Languages)
{
    return StoreLanguageList(Delimiter, Languages, LT_APPLY_FULL);
}

HRESULT
WINAPI
SetUserLanguagesInternalCore(
    _In_ WCHAR Delimiter,
    _In_opt_ PCWSTR Languages,
    _In_ DWORD Flags)
{
    return StoreLanguageList(Delimiter, Languages, (Flags & 1) + 1);
}

HRESULT
WINAPI
AppendUserLanguages(
    _In_ WCHAR Delimiter,
    _In_opt_ PCWSTR Languages)
{
    if (!Languages)
        return E_POINTER;
    return AppendLanguages(LtSplitList(Languages, Delimiter), FALSE);
}

HRESULT
WINAPI
AppendUserLanguageInternal(
    _In_ LCID Lcid)
{
    return AppendLanguages(LtSplitList(LangTag(Lcid).Normalize().c_str(), L';'), TRUE);
}

HRESULT
WINAPI
GetHttpAcceptLanguageOptOut(
    _Out_ bool *Result)
{
    return OptOutValue(L"HttpAcceptLanguageOptOut", Result);
}

HRESULT
WINAPI
SetHttpAcceptLanguageOptOut(VOID)
{
    LtRegSetDword(HKEY_CURRENT_USER, LtProfileKey, L"HttpAcceptLanguageOptOut", 1);
    LtRegDeleteValue(HKEY_CURRENT_USER, AcceptLanguageKey, L"AcceptLanguage");
    return S_OK;
}

HRESULT
WINAPI
ClearHttpAcceptLanguageOptOut(VOID)
{
    LtRegDeleteValue(HKEY_CURRENT_USER, LtProfileKey, L"HttpAcceptLanguageOptOut");
    WriteAcceptLanguages(LtReadUserLanguages());
    return S_OK;
}

HRESULT
WINAPI
GetUserLocaleFromLanguageProfileOptOut(
    _Out_ bool *Result)
{
    return OptOutValue(L"UserLocaleFromLanguageProfileOptOut", Result);
}

HRESULT
WINAPI
SetUserLocaleFromLanguageProfileOptOut(VOID)
{
    LtRegSetDword(HKEY_CURRENT_USER, LtProfileKey, L"UserLocaleFromLanguageProfileOptOut", 1);
    return S_OK;
}

HRESULT
WINAPI
ClearUserLocaleFromLanguageProfileOptOut(VOID)
{
    LtRegDeleteValue(HKEY_CURRENT_USER, LtProfileKey, L"UserLocaleFromLanguageProfileOptOut");
    return S_OK;
}

HRESULT
WINAPI
SetPreviousUserDisplayLanguages(VOID)
{
    StorePreviousDisplayLanguages();
    return S_OK;
}

} /* extern "C" */
