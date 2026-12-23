/*
 * PROJECT:     ReactOS BCP47 Language Classes
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Input methods attached to user languages
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "bcp47core.hpp"
#include <algorithm>

static const PCWSTR SystemBackupKey = L"Control Panel\\International\\User Profile System Backup";

/* Layouts the system adds for IME languages and keeps out of the user list */
static const PCWSTR HiddenLayouts[] =
{
    L"0404:00000404", L"0412:00000412", L"0411:00000411", L"0804:00000804",
    L"0C04:00000C04", L"1004:00001004", L"1404:00001404"
};

static
std::wstring
UpperInputMethod(
    _In_ const std::wstring &Text)
{
    std::wstring Result = Text;

    for (WCHAR &Ch : Result)
    {
        if (Ch >= L'a' && Ch <= L'z')
            Ch = (WCHAR)(Ch - L'a' + L'A');
    }
    return Result;
}

static
void
DropHiddenLayouts(
    _Inout_ std::vector<std::wstring> &Items)
{
    Items.erase(std::remove_if(Items.begin(), Items.end(), [](const std::wstring &Item)
                {
                    return std::find_if(std::begin(HiddenLayouts), std::end(HiddenLayouts),
                                        [&](PCWSTR Hidden) { return Item == Hidden; }) != std::end(HiddenLayouts);
                }),
                Items.end());
}

/* Orders numbered input method values and drops the bookkeeping values */
static
std::vector<std::wstring>
OrderInputMethods(
    _In_ std::vector<std::pair<std::wstring, DWORD>> Values)
{
    std::vector<std::wstring> Result;

    std::stable_sort(Values.begin(), Values.end(),
                     [](const std::pair<std::wstring, DWORD> &Left, const std::pair<std::wstring, DWORD> &Right)
                     {
                         return Left.second < Right.second;
                     });
    for (const auto &Value : Values)
    {
        if (Value.first == L"TransientLangId" || Value.first == L"FeaturesToInstall")
            continue;
        Result.push_back(UpperInputMethod(Value.first));
    }
    Result.erase(std::remove_if(Result.begin(), Result.end(), [](const std::wstring &Item) { return Item.empty(); }),
                 Result.end());
    LtUniqueList(Result);
    DropHiddenLayouts(Result);
    return Result;
}

static
std::vector<std::wstring>
KeyInputMethods(
    _In_ HKEY Key)
{
    std::vector<std::pair<std::wstring, DWORD>> Values;

    for (DWORD Index = 0;; Index++)
    {
        WCHAR Name[256];
        DWORD Length = ARRAYSIZE(Name);
        DWORD Type, Data, Size = sizeof(Data);

        if (RegEnumValueW(Key, Index, Name, &Length, nullptr, &Type, (BYTE *)&Data, &Size) == ERROR_NO_MORE_ITEMS)
            break;
        if (Type == REG_DWORD && Size == sizeof(Data))
            Values.emplace_back(Name, Data);
    }
    return OrderInputMethods(std::move(Values));
}

/* Opens the key of a language that is part of the user language list */
static
BOOLEAN
OpenLanguageKey(
    _In_ PCWSTR Tag,
    _In_ REGSAM Access,
    _Out_ HKEY *Key,
    _Out_opt_ std::wstring *Name)
{
    std::vector<std::wstring> Languages = LtReadUserLanguages();
    std::wstring Normal = LtNormalizeTag(Tag);
    std::wstring Path;

    *Key = nullptr;
    if (!LtListHas(Languages, Normal))
        return FALSE;
    if (Name)
        *Name = Normal;

    Path = std::wstring(LtProfileKey) + L"\\" + Normal;
    if (Access & KEY_SET_VALUE)
    {
        if (RegCreateKeyExW(HKEY_CURRENT_USER, Path.c_str(), 0, nullptr, 0, Access, nullptr, Key, nullptr) != ERROR_SUCCESS)
            *Key = nullptr;
    }
    else if (RegOpenKeyExW(HKEY_CURRENT_USER, Path.c_str(), 0, Access, Key) != ERROR_SUCCESS)
    {
        *Key = nullptr;
    }
    return TRUE;
}

static
void
StoreInputMethods(
    _In_opt_ HKEY Key,
    _In_ std::vector<std::wstring> Items)
{
    LtUniqueList(Items);
    Items.erase(std::remove_if(Items.begin(), Items.end(), [](const std::wstring &Item) { return Item.empty(); }),
                Items.end());
    DropHiddenLayouts(Items);

    if (!Key)
        return;
    for (const std::wstring &Old : KeyInputMethods(Key))
        RegDeleteValueW(Key, Old.c_str());
    for (size_t Index = 0; Index < Items.size(); Index++)
    {
        DWORD Order = (DWORD)(Index + 1);

        RegSetValueExW(Key, UpperInputMethod(Items[Index]).c_str(), 0, REG_DWORD, (const BYTE *)&Order, sizeof(Order));
    }
}

typedef enum _INPUT_EDIT
{
    InputReplace,
    InputAppend,
    InputRemove
} INPUT_EDIT;

/* Drops a language from the stored list and applies the result */
static
HRESULT
RemoveUserLanguage(
    _In_ const std::wstring &Tag)
{
    std::vector<std::wstring> Removed = LtSplitList(Tag.c_str(), L';');
    std::vector<std::wstring> Current;

    LtCleanUserLanguages(Removed, FALSE);
    if (Removed.empty())
        return E_INVALIDARG;

    Current = LtProfileLanguages(HKEY_CURRENT_USER, LtProfileKey);
    Current.erase(std::remove_if(Current.begin(), Current.end(),
                                 [&](const std::wstring &Item) { return LtListHas(Removed, Item); }),
                  Current.end());
    return LtApplyUserLanguages(Current, TRUE, TRUE, LT_APPLY_FULL);
}

static
HRESULT
EditInputMethods(
    _In_opt_ PCWSTR Tag,
    _In_ WCHAR Delimiter,
    _In_opt_ PCWSTR List,
    _In_ INPUT_EDIT Edit)
{
    std::vector<std::wstring> Items, Current;
    std::wstring Name;
    HKEY Key;
    HRESULT hr = S_OK;

    if (!Tag || !List)
        return E_POINTER;
    if (!OpenLanguageKey(Tag, KEY_READ | KEY_SET_VALUE, &Key, &Name))
        return E_INVALIDARG;

    Items = LtSplitList(List, Delimiter);
    switch (Edit)
    {
        case InputReplace:
            StoreInputMethods(Key, Items);
            break;

        case InputAppend:
            Current = Key ? KeyInputMethods(Key) : std::vector<std::wstring>();
            Current.insert(Current.end(), Items.begin(), Items.end());
            StoreInputMethods(Key, Current);
            break;

        case InputRemove:
            Current = Key ? KeyInputMethods(Key) : std::vector<std::wstring>();
            if (Current.empty())
                break;
            Current.erase(std::remove_if(Current.begin(), Current.end(), [&](const std::wstring &Have)
                          {
                              return std::find_if(Items.begin(), Items.end(), [&](const std::wstring &Drop)
                                                  {
                                                      return UpperInputMethod(Drop) == Have;
                                                  }) != Items.end();
                          }),
                          Current.end());
            if (Current.empty())
                hr = RemoveUserLanguage(Name);
            else
                StoreInputMethods(Key, Current);
            break;
    }

    if (Key)
        RegCloseKey(Key);
    return hr;
}

/* Typed value data from a serialized profile entry */
static
std::vector<std::pair<std::wstring, DWORD>>
SerializedDwords(
    _In_ const std::vector<std::pair<std::wstring, std::wstring>> &Values)
{
    std::vector<std::pair<std::wstring, DWORD>> Result;

    for (const auto &Value : Values)
    {
        if (Value.second.empty() || Value.second[0] != L'D')
            continue;
        Result.emplace_back(Value.first, (DWORD)wcstoul(Value.second.c_str() + 1, nullptr, 16));
    }
    return Result;
}

extern "C"
{

HRESULT
WINAPI
GetUserLanguageInputMethods(
    _In_opt_ PCWSTR Tag,
    _In_ WCHAR Delimiter,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    std::wstring Text;
    HKEY Key;

    if (!Tag)
        return E_POINTER;
    *Result = nullptr;
    if (OpenLanguageKey(Tag, KEY_READ, &Key, nullptr) && Key)
    {
        Text = LtJoinList(KeyInputMethods(Key), Delimiter);
        RegCloseKey(Key);
    }
    return LtMakeHString(Text, Result);
}

HRESULT
WINAPI
GetUserLanguageInputMethodsForUser(
    _In_ PSID Sid,
    _In_opt_ PCWSTR Tag,
    _In_ WCHAR Delimiter,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    std::vector<std::wstring> Items;

    if (!Tag)
        return E_POINTER;
    *Result = nullptr;
    if (!Sid || !IsValidSid(Sid))
        return E_INVALIDARG;

    if (IsWellKnownSid(Sid, WinLocalSystemSid))
    {
        std::wstring Path = std::wstring(SystemBackupKey) + L"\\" + Tag;
        HKEY Key;

        if (RegOpenKeyExW(HKEY_CURRENT_USER, Path.c_str(), 0, KEY_READ, &Key) == ERROR_SUCCESS)
        {
            Items = KeyInputMethods(Key);
            RegCloseKey(Key);
        }
    }
    else
    {
        std::wstring KeyPath = std::wstring(L"User Profile/") + Tag;

        Items = OrderInputMethods(SerializedDwords(LtSerializedProfileValues(Sid, KeyPath.c_str())));
    }
    return LtMakeHString(LtJoinList(Items, Delimiter), Result);
}

HRESULT
WINAPI
GetInputMethodOverrideForUser(
    _In_ PSID Sid,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    std::wstring Text;

    *Result = nullptr;
    if (!Sid || !IsValidSid(Sid))
        return E_INVALIDARG;
    for (const auto &Value : LtSerializedProfileValues(Sid, L"User Profile"))
    {
        if (Value.first == L"InputMethodOverride" && !Value.second.empty() && Value.second[0] == L'S')
        {
            Text = Value.second.substr(1);
            break;
        }
    }
    return LtMakeHString(Text, Result);
}

HRESULT
WINAPI
SetUserLanguageInputMethods(
    _In_opt_ PCWSTR Tag,
    _In_ WCHAR Delimiter,
    _In_opt_ PCWSTR List)
{
    return EditInputMethods(Tag, Delimiter, List, InputReplace);
}

HRESULT
WINAPI
AppendUserLanguageInputMethods(
    _In_opt_ PCWSTR Tag,
    _In_ WCHAR Delimiter,
    _In_opt_ PCWSTR List)
{
    return EditInputMethods(Tag, Delimiter, List, InputAppend);
}

HRESULT
WINAPI
RemoveUserLanguageInputMethods(
    _In_opt_ PCWSTR Tag,
    _In_ WCHAR Delimiter,
    _In_opt_ PCWSTR List)
{
    return EditInputMethods(Tag, Delimiter, List, InputRemove);
}

HRESULT
WINAPI
RemoveInputsForAllLanguagesInternal(VOID)
{
    for (const std::wstring &Language : LtReadUserLanguages())
    {
        HRESULT hr = EditInputMethods(Language.c_str(), L';', L"", InputReplace);

        if (FAILED(hr))
            return hr;
    }
    return S_OK;
}

HRESULT
WINAPI
SetInputMethodOverride(
    _In_opt_ PCWSTR InputMethod)
{
    if (InputMethod && *InputMethod)
        LtRegSetString(HKEY_CURRENT_USER, LtProfileKey, L"InputMethodOverride", InputMethod);
    else
        LtRegDeleteValue(HKEY_CURRENT_USER, LtProfileKey, L"InputMethodOverride");
    LtNotifyLanguageChange();
    return S_OK;
}

} /* extern "C" */
