/*
 * PROJECT:     ReactOS Languages Database
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Optional input method and UI language API sets
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "winlangdb.hpp"

#include <subauth.h>

#define WLD_APISET_UNKNOWN  0
#define WLD_APISET_PRESENT  1
#define WLD_APISET_ABSENT   2

#define WLD_PROFILE_DISABLED    0x00000002
#define WLD_UI_LANGUAGE_CHANGE  0x00000020

/* Public LAYOUTORTIPPROFILE layout used by EnumEnabledLayoutOrTip */
typedef struct _WLD_LAYOUT_PROFILE
{
    DWORD ProfileType;
    LANGID LangId;
    CLSID Clsid;
    GUID Profile;
    GUID Category;
    DWORD SubstituteLayout;
    DWORD Flags;
    WCHAR Id[MAX_PATH];
} WLD_LAYOUT_PROFILE, *PWLD_LAYOUT_PROFILE;

typedef LONG (NTAPI *PWLD_APISET_PRESENCE)(const UNICODE_STRING *Namespace, PBOOLEAN Present);
typedef BOOL (WINAPI *PWLD_NOTIFY_UI_LANGUAGE_CHANGE)(DWORD Flags, PCWSTR NewLanguage, PCWSTR PreviousLanguage, DWORD Reserved, PDWORD StatusRebootRequired);
typedef BOOL (WINAPI *PWLD_IS_IME_SCRIPT)(UCHAR Script);
typedef HRESULT (WINAPI *PWLD_UPDATE_SPELLER_KEY)(WCHAR Delimiter, PCWSTR Languages);
typedef HRESULT (WINAPI *PWLD_DEFAULT_INPUT_METHOD)(HSTRING Language, HSTRING *InputMethod);
typedef BOOL (WINAPI *PWLD_INSTALL_LAYOUT)(PCWSTR Profile, DWORD Flags);
typedef UINT (WINAPI *PWLD_ENUM_LAYOUTS)(PWLD_LAYOUT_PROFILE Profiles, UINT Count);

/* {34745C63-B2F0-4784-8B67-5E12C8701A31} */
static const GUID WldKeyboardTipCategory =
    { 0x34745C63, 0xB2F0, 0x4784, { 0x8B, 0x67, 0x5E, 0x12, 0xC8, 0x70, 0x1A, 0x31 } };

static const WCHAR WldKernelLocalizationSet[] = L"ext-ms-win-kernel32-localization-l1-1-0";
static const WCHAR WldGlobalizationInputSet[] = L"ext-ms-win-globalization-input-l1-1-0";
static const WCHAR WldInputSettingSet[] = L"ext-ms-win-tsf-inputsetting-l1-1-0";

static LONG WldKernelLocalizationState;
static LONG WldGlobalizationInputState;
static LONG WldInputSettingState;

static
BOOLEAN
WldIsApiSetPresent(
    _In_ PCWSTR Name,
    _Inout_ LONG *State)
{
    static PWLD_APISET_PRESENCE QueryPresence;
    static BOOLEAN QueryResolved;
    UNICODE_STRING Namespace;
    BOOLEAN Present = FALSE;
    LONG Cached = *State;

    if (Cached != WLD_APISET_UNKNOWN)
        return Cached == WLD_APISET_PRESENT;

    if (!QueryResolved)
    {
        QueryPresence = (PWLD_APISET_PRESENCE)GetProcAddress(GetModuleHandleW(L"ntdll.dll"),
                                                             "ApiSetQueryApiSetPresence");
        QueryResolved = TRUE;
    }
    if (!QueryPresence)
        return FALSE;

    Namespace.Buffer = (PWSTR)Name;
    Namespace.Length = (USHORT)(wcslen(Name) * sizeof(WCHAR));
    Namespace.MaximumLength = Namespace.Length;
    if (QueryPresence(&Namespace, &Present) < 0)
        return FALSE;

    InterlockedExchange(State, Present ? WLD_APISET_PRESENT : WLD_APISET_ABSENT);
    return Present;
}

static
FARPROC
WldApiSetProc(
    _In_ PCWSTR Name,
    _In_ PCSTR Procedure)
{
    WCHAR Module[64];
    HMODULE Handle;

    if (FAILED(StringCchPrintfW(Module, ARRAYSIZE(Module), L"%s.dll", Name)))
        return NULL;

    Handle = LoadLibraryExW(Module, NULL, 0);
    if (!Handle)
        return NULL;
    return GetProcAddress(Handle, Procedure);
}

BOOLEAN
WldIsImeScript(
    _In_ ULONG Script)
{
    PWLD_IS_IME_SCRIPT IsImeScript;

    IsImeScript = (PWLD_IS_IME_SCRIPT)WldApiSetProc(WldGlobalizationInputSet, "WGIIsImeScript");
    if (!IsImeScript)
        return FALSE;
    return IsImeScript((UCHAR)Script) != FALSE;
}

BOOLEAN
WldUpdateGlobalSpellerKey(
    _In_ WCHAR Delimiter,
    _In_ PCWSTR Languages)
{
    PWLD_UPDATE_SPELLER_KEY UpdateSpellerKey;

    if (!WldIsApiSetPresent(WldGlobalizationInputSet, &WldGlobalizationInputState))
        return FALSE;

    UpdateSpellerKey = (PWLD_UPDATE_SPELLER_KEY)WldApiSetProc(WldGlobalizationInputSet, "WGIUpdateGlobalSpellerKey");
    if (!UpdateSpellerKey)
        return FALSE;
    UpdateSpellerKey(Delimiter, Languages);
    return TRUE;
}

BOOLEAN
WldIsInputSettingPresent(VOID)
{
    return WldIsApiSetPresent(WldInputSettingSet, &WldInputSettingState);
}

std::wstring
WldGetEnabledKeyboards(VOID)
{
    std::wstring Keyboards;
    std::vector<WLD_LAYOUT_PROFILE> Profiles;
    PWLD_ENUM_LAYOUTS EnumLayouts;
    UINT Count;

    if (!WldIsInputSettingPresent())
        return Keyboards;

    EnumLayouts = (PWLD_ENUM_LAYOUTS)WldApiSetProc(WldInputSettingSet, "EnumEnabledLayoutOrTipPrivate");
    if (!EnumLayouts)
        return Keyboards;

    Count = EnumLayouts(NULL, 0);
    if (!Count)
        return Keyboards;

    Profiles.resize(Count);
    ZeroMemory(Profiles.data(), Count * sizeof(Profiles[0]));
    if (EnumLayouts(Profiles.data(), Count) != Count)
        WldThrow(E_UNEXPECTED);

    for (const WLD_LAYOUT_PROFILE &Profile : Profiles)
    {
        if (Profile.Flags & WLD_PROFILE_DISABLED)
            continue;
        if (!IsEqualGUID(Profile.Category, WldKeyboardTipCategory))
            continue;

        if (!Keyboards.empty())
            Keyboards.push_back(L';');
        Keyboards.append(Profile.Id);
    }
    return Keyboards;
}

VOID
WldAddDefaultInputMethod(
    _In_ const std::wstring &Language)
{
    PWLD_DEFAULT_INPUT_METHOD DefaultInputMethod;
    PWLD_INSTALL_LAYOUT InstallLayout;
    WldHString InputMethods;
    WldHString InputMethod;
    PCWSTR Profile;
    HRESULT hr;

    if (Language.empty() || !WldIsInputSettingPresent())
        return;

    hr = GetUserLanguageInputMethods(Language.c_str(), L';', InputMethods.Put());
    if (FAILED(hr))
        WldThrow(hr);
    if (WindowsGetStringLen(InputMethods.Get()))
        return;

    DefaultInputMethod = (PWLD_DEFAULT_INPUT_METHOD)WldApiSetProc(WldGlobalizationInputSet,
                                                                  "WGIGetDefaultInputMethodForLanguage");
    InstallLayout = (PWLD_INSTALL_LAYOUT)WldApiSetProc(WldInputSettingSet, "InstallLayoutOrTip");
    if (!DefaultInputMethod || !InstallLayout)
        return;

    WldStringRef Ref(Language.c_str());
    hr = DefaultInputMethod(Ref.Get(), InputMethod.Put());
    if (FAILED(hr))
        WldThrow(hr);

    hr = WldGetStringBuffer(InputMethod.Get(), &Profile);
    if (FAILED(hr))
        WldThrow(hr);
    InstallLayout(Profile, 0);
}

static
BOOLEAN
WldIsLocalSystem(VOID)
{
    BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    PTOKEN_USER User = (PTOKEN_USER)Buffer;
    HANDLE Token;
    DWORD Length;
    BOOL Result;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return FALSE;
    Result = GetTokenInformation(Token, TokenUser, User, sizeof(Buffer), &Length);
    CloseHandle(Token);
    if (!Result)
        return FALSE;
    return IsWellKnownSid(User->User.Sid, WinLocalSystemSid) != FALSE;
}

VOID
WldNotifyUILanguageChange(VOID)
{
    PWLD_NOTIFY_UI_LANGUAGE_CHANGE NotifyChange;

    if (!WldIsApiSetPresent(WldKernelLocalizationSet, &WldKernelLocalizationState))
        return;
    if (WldIsLocalSystem())
        return;

    NotifyChange = (PWLD_NOTIFY_UI_LANGUAGE_CHANGE)WldApiSetProc(WldKernelLocalizationSet, "NotifyUILanguageChange");
    if (NotifyChange)
        NotifyChange(WLD_UI_LANGUAGE_CHANGE, NULL, NULL, 0, NULL);
}
