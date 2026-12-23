/*
 * PROJECT:     ReactOS BCP47 Language Classes
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Language profiles of other users and the serialized profile
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "bcp47core.hpp"
#include <sddl.h>
#include <algorithm>

extern "C"
BOOLEAN
NTAPI
RtlIsMultiSessionSku(VOID);

static const PCWSTR ProtectedUserData = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\SystemProtectedUserData";
static const PCWSTR SystemBackupKey = L"Control Panel\\International\\User Profile System Backup";
static const PCWSTR InternationalSettings = L"SYSTEM\\CurrentControlSet\\Control\\International";

/* The default account the shell uses before anyone signs in */
static const WELL_KNOWN_SID_TYPE DefaultAccountSid = (WELL_KNOWN_SID_TYPE)110;

static const HRESULT NoLanguageData = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

/* Value text as the registry returns it, without the final terminator */
static
HRESULT
ValueText(
    _In_ HKEY Key,
    _In_ PCWSTR Name,
    _In_ DWORD Flags,
    _Out_ std::wstring &Out)
{
    std::vector<WCHAR> Buffer;
    DWORD Size = 0;
    LONG Error;

    Out.clear();
    Error = RegGetValueW(Key, nullptr, Name, Flags, nullptr, nullptr, &Size);
    if (Error == ERROR_FILE_NOT_FOUND)
        return S_OK;
    if (Error != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Error);

    Buffer.resize(Size / sizeof(WCHAR) + 1);
    Error = RegGetValueW(Key, nullptr, Name, Flags, nullptr, Buffer.data(), &Size);
    if (Error != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Error);
    if (Size >= sizeof(WCHAR))
        Out.assign(Buffer.data(), Size / sizeof(WCHAR) - 1);
    return S_OK;
}

/* One value as name+type letter and data */
static
HRESULT
SerializeValue(
    _In_ HKEY Key,
    _In_ PCWSTR Name,
    _In_ DWORD Type,
    _Inout_ std::wstring &Out)
{
    std::wstring Data;
    DWORD Flags;
    WCHAR Letter;
    HRESULT hr;

    Out += Name;
    Out += L'+';
    switch (Type)
    {
        case REG_SZ:
            Letter = L'S';
            Flags = RRF_RT_REG_SZ;
            break;

        case REG_DWORD:
            Letter = L'D';
            Flags = RRF_RT_REG_DWORD;
            break;

        case REG_MULTI_SZ:
            Letter = L'M';
            Flags = RRF_RT_REG_MULTI_SZ;
            break;

        default:
            Letter = L'U';
            Flags = RRF_RT_ANY;
            break;
    }
    Out += Letter;

    if (Type == REG_DWORD)
    {
        WCHAR Hex[10];
        DWORD Number;

        LtRegGetDword(Key, nullptr, Name, &Number);
        swprintf(Hex, ARRAYSIZE(Hex), L"%x", Number);
        Out += Hex;
        return S_OK;
    }

    hr = ValueText(Key, Name, Flags, Data);
    if (FAILED(hr))
        return hr;
    if (Type == REG_MULTI_SZ)
        std::replace(Data.begin(), Data.end(), UNICODE_NULL, L'@');
    Out += Data;
    return S_OK;
}

/* Key path, values and subkeys, nested keys introduced by a percent sign */
static
HRESULT
SerializeKey(
    _In_opt_ HKEY Key,
    _In_ const std::wstring &Parent,
    _In_ const std::wstring &Name,
    _Inout_ std::wstring &Out)
{
    std::wstring Path;
    DWORD Values = 0, Index;
    HRESULT hr;

    if (!Parent.empty())
    {
        Path = Parent + L"/";
        Out += L'%';
    }
    Path += Name;
    Out += Path;
    Out += L'#';

    if (!Key)
        return S_OK;

    RegQueryInfoKeyW(Key, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &Values, nullptr, nullptr, nullptr, nullptr);
    for (Index = 0; Index < Values; Index++)
    {
        WCHAR ValueName[82];
        DWORD Length = ARRAYSIZE(ValueName);
        DWORD Type = REG_NONE;
        LONG Error;

        Error = RegEnumValueW(Key, Index, ValueName, &Length, nullptr, &Type, nullptr, nullptr);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);
        if (Index)
            Out += L'&';
        hr = SerializeValue(Key, ValueName, Type, Out);
        if (FAILED(hr))
            return hr;
    }

    for (Index = 0;; Index++)
    {
        WCHAR SubName[256];
        DWORD Length = ARRAYSIZE(SubName);
        HKEY Sub;

        if (RegEnumKeyExW(Key, Index, SubName, &Length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
            break;
        if (RegOpenKeyExW(Key, SubName, 0, KEY_READ, &Sub) != ERROR_SUCCESS)
            Sub = nullptr;
        hr = SerializeKey(Sub, Path, SubName, Out);
        if (Sub)
            RegCloseKey(Sub);
        if (FAILED(hr))
            return hr;
    }
    return S_OK;
}

/* Name and typed data of each value under a key path of a serialized profile */
static
std::vector<std::pair<std::wstring, std::wstring>>
ParseSerializedKey(
    _In_ const std::wstring &Profile,
    _In_ const std::wstring &KeyPath)
{
    std::vector<std::pair<std::wstring, std::wstring>> Values;
    size_t Start = Profile.find(KeyPath);
    size_t Finish, Hash;
    std::wstring Body;

    if (Start == std::wstring::npos)
        return Values;
    Finish = Profile.find(L'%', Start);
    if (Finish == std::wstring::npos)
        Finish = Profile.size();
    Hash = Profile.find(L'#', Start);
    if (Hash == std::wstring::npos || Hash >= Finish)
        return Values;

    Body = Profile.substr(Hash + 1, Finish - Hash - 1);
    for (const std::wstring &Entry : LtSplitList(Body.c_str(), L'&'))
    {
        size_t Plus = Entry.find(L'+');

        if (Plus != std::wstring::npos)
            Values.emplace_back(Entry.substr(0, Plus), Entry.substr(Plus + 1));
    }
    return Values;
}

static
std::wstring
SidText(
    _In_ PSID Sid)
{
    std::wstring Result;
    LPWSTR Text = nullptr;

    if (ConvertSidToStringSidW(Sid, &Text))
    {
        Result = Text;
        LocalFree(Text);
    }
    return Result;
}

std::vector<std::pair<std::wstring, std::wstring>>
LtSerializedProfileValues(
    _In_ PSID Sid,
    _In_ PCWSTR KeyPath)
{
    std::wstring Text = SidText(Sid), Profile;

    if (Text.empty())
        return {};
    std::wstring Path = std::wstring(ProtectedUserData) + L"\\" + Text + L"\\AnyoneRead\\LanguageProfile";
    if (!LtRegGetString(HKEY_LOCAL_MACHINE, Path.c_str(), L"Profile", Profile))
        return {};
    return ParseSerializedKey(Profile, KeyPath);
}

static
std::vector<std::wstring>
SerializedLanguages(
    _In_ PSID Sid)
{
    for (const auto &Value : LtSerializedProfileValues(Sid, L"User Profile"))
    {
        if (Value.first != L"Languages" || Value.second.empty() || Value.second[0] != L'M')
            continue;
        return LtSplitList(Value.second.c_str() + 1, L'@');
    }
    return {};
}

static
std::vector<std::wstring>
UserHiveLanguages(
    _In_ PSID Sid)
{
    std::wstring Text = SidText(Sid);

    if (Text.empty())
        return {};
    return LtProfileLanguages(HKEY_USERS, (Text + L"\\" + LtProfileKey).c_str());
}

static
HRESULT
LanguagesForUser(
    _In_ PSID Sid,
    _Out_ std::vector<std::wstring> &Out)
{
    std::vector<std::wstring> Raw;

    Out.clear();
    if (!Sid || !IsValidSid(Sid))
        return E_INVALIDARG;

    if (IsWellKnownSid(Sid, WinLocalSystemSid))
        Raw = LtProfileLanguages(HKEY_CURRENT_USER, SystemBackupKey);
    else
    {
        Raw = SerializedLanguages(Sid);
        if (Raw.empty())
            Raw = UserHiveLanguages(Sid);
    }
    if (Raw.empty())
        return NoLanguageData;
    Out = LtUserLanguagesFromRaw(Raw);
    return S_OK;
}

/* User languages of every SID named by a subkey */
static
HRESULT
LanguagesFromSidKeys(
    _In_ PCWSTR Path,
    _Inout_ std::vector<std::wstring> &Out)
{
    WCHAR Name[260];
    HKEY Key;
    HRESULT hr = S_OK;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_QUERY_VALUE | KEY_ENUMERATE_SUB_KEYS | KEY_WOW64_64KEY, &Key) != ERROR_SUCCESS)
        return S_OK;
    for (DWORD Index = 0; SUCCEEDED(hr); Index++)
    {
        DWORD Length = ARRAYSIZE(Name);
        std::vector<std::wstring> Languages;
        PSID Sid = nullptr;

        if (RegEnumKeyExW(Key, Index, Name, &Length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
            break;
        if (!ConvertStringSidToSidW(Name, &Sid))
            continue;
        hr = LanguagesForUser(Sid, Languages);
        LocalFree(Sid);
        if (hr == NoLanguageData)
        {
            hr = S_OK;
            continue;
        }
        Out.insert(Out.end(), Languages.begin(), Languages.end());
    }
    RegCloseKey(Key);
    return hr;
}

static
HRESULT
ReturnList(
    _In_ const std::vector<std::wstring> &Items,
    _In_ WCHAR Delimiter,
    _Outptr_result_maybenull_ HSTRING *Result,
    _Out_opt_ SIZE_T *Count)
{
    HRESULT hr = LtMakeHString(LtJoinList(Items, Delimiter), Result);

    if (SUCCEEDED(hr) && Count)
        *Count = Items.size();
    return hr;
}

static
BOOLEAN
IsCurrentUser(
    _In_ PSID Sid)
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
        Result = EqualSid(((PTOKEN_USER)Buffer)->User.Sid, Sid) != FALSE;
    CloseHandle(Token);
    return Result;
}

extern "C"
{

HRESULT
WINAPI
GetSerializedUserLanguageProfile(
    _Outptr_result_maybenull_ HSTRING *Result)
{
    std::wstring Text;
    HKEY Key = nullptr;
    HRESULT hr;

    *Result = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, LtProfileKey, 0, KEY_READ, &Key) != ERROR_SUCCESS)
        Key = nullptr;
    hr = SerializeKey(Key, std::wstring(), L"User Profile", Text);
    if (Key)
        RegCloseKey(Key);
    if (FAILED(hr))
        return hr;
    return LtMakeHString(Text, Result);
}

HRESULT
WINAPI
GetUserLanguagesForUser(
    _In_ PSID Sid,
    _In_ WCHAR Delimiter,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    std::vector<std::wstring> Languages;
    HRESULT hr;

    *Result = nullptr;
    hr = LanguagesForUser(Sid, Languages);
    if (FAILED(hr))
        return hr;
    return ReturnList(Languages, Delimiter, Result, nullptr);
}

HRESULT
WINAPI
GetSerializedUserLanguagesForUser(
    _In_ PSID Sid,
    _In_ WCHAR Delimiter,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    std::vector<std::wstring> Raw;

    *Result = nullptr;
    if (!Sid || !IsValidSid(Sid))
        return E_INVALIDARG;
    Raw = SerializedLanguages(Sid);
    if (Raw.empty())
        return NoLanguageData;
    return ReturnList(LtUserLanguagesFromRaw(Raw), Delimiter, Result, nullptr);
}

HRESULT
WINAPI
GetUserLanguagesForAllUsers(
    _In_ WCHAR Delimiter,
    _Outptr_result_maybenull_ HSTRING *Result,
    _Out_opt_ SIZE_T *Count,
    _In_ bool IncludeInstalled)
{
    std::vector<std::wstring> Languages;
    HRESULT hr;

    *Result = nullptr;
    if (Count)
        *Count = 0;

    hr = LanguagesFromSidKeys(ProtectedUserData, Languages);
    if (SUCCEEDED(hr) && Languages.empty())
    {
        hr = LanguagesFromSidKeys(InternationalSettings, Languages);
        std::vector<std::wstring> Own = LtReadUserLanguages();
        Languages.insert(Languages.end(), Own.begin(), Own.end());
    }
    if (FAILED(hr))
        return hr;

    if (IncludeInstalled)
    {
        std::vector<std::wstring> Installed = LtInstalledLanguages();
        Languages.insert(Languages.end(), Installed.begin(), Installed.end());
    }
    std::sort(Languages.begin(), Languages.end());
    Languages.erase(std::unique(Languages.begin(), Languages.end()), Languages.end());
    return ReturnList(Languages, Delimiter, Result, Count);
}

HRESULT
WINAPI
GetDisplayLanguagesForAllUsers(
    _In_ WCHAR Delimiter,
    _Outptr_result_maybenull_ HSTRING *Result,
    _Out_opt_ SIZE_T *Count)
{
    std::vector<std::wstring> Languages, Display;
    WCHAR Name[260];
    WCHAR SystemUi[LOCALE_NAME_MAX_LENGTH];
    std::wstring Mui;
    HKEY Key;

    *Result = nullptr;
    if (Count)
        *Count = 0;
    if (RtlIsMultiSessionSku())
        return E_NOTIMPL;
    if (!LtCurrentUserIsSystem())
        return E_ACCESSDENIED;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, InternationalSettings, 0, KEY_QUERY_VALUE | KEY_ENUMERATE_SUB_KEYS | KEY_WOW64_64KEY, &Key) == ERROR_SUCCESS)
    {
        for (DWORD Index = 0;; Index++)
        {
            DWORD Length = ARRAYSIZE(Name);
            std::vector<std::wstring> Found;

            if (RegEnumKeyExW(Key, Index, Name, &Length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
                break;
            std::wstring Desktop = std::wstring(Name) + L"\\" + LtDesktopKey;
            if (LtRegGetMultiString(Key, Desktop.c_str(), L"PreferredUILanguages", Found))
                Languages.insert(Languages.end(), Found.begin(), Found.end());
            if (LtRegGetMultiString(Key, Desktop.c_str(), L"PreferredUILanguagesPending", Found))
                Languages.insert(Languages.end(), Found.begin(), Found.end());
        }
        RegCloseKey(Key);
    }

    Display = LtDisplayLanguages();
    Languages.insert(Languages.end(), Display.begin(), Display.end());

    if (!LCIDToLocaleName(GetSystemDefaultUILanguage(), SystemUi, ARRAYSIZE(SystemUi), 0))
        return HRESULT_FROM_WIN32(GetLastError());
    Mui = LtMuiTag(SystemUi);
    if (Mui.empty())
        return E_INVALIDARG;
    Languages.push_back(Mui);

    LtNormalizeList(Languages);
    LtUniqueList(Languages);
    return ReturnList(Languages, Delimiter, Result, Count);
}

HRESULT
WINAPI
GetAppropriateUserPreferredAndDisplayLanguagesForUser(
    _In_ PSID Sid,
    _In_ WCHAR Delimiter,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    std::vector<std::wstring> Languages, Display;
    BOOLEAN System, Current;

    *Result = nullptr;
    if (!Sid || !IsValidSid(Sid))
        return E_INVALIDARG;

    if (IsWellKnownSid(Sid, DefaultAccountSid))
    {
        HRESULT hr = GetUserLanguagesForAllUsers(Delimiter, Result, nullptr, true);

        if (hr != E_ACCESSDENIED)
            return hr;
    }

    Languages = SerializedLanguages(Sid);
    if (Languages.empty())
        Languages = LtUserLanguagesFromRaw(UserHiveLanguages(Sid));

    System = IsWellKnownSid(Sid, WinLocalSystemSid) != FALSE;
    Current = IsCurrentUser(Sid);
    if (Current && !System)
        Display = LtDisplayLanguages();
    if (System || (Current && Display.empty()))
        Display = LtInstalledLanguages();
    Languages.insert(Languages.end(), Display.begin(), Display.end());

    LtNormalizeList(Languages);
    LtUniqueList(Languages);
    if (Languages.empty())
        return NoLanguageData;
    return ReturnList(Languages, Delimiter, Result, nullptr);
}

} /* extern "C" */
