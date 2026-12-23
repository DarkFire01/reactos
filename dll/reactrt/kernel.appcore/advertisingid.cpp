/*
 * PROJECT:     ReactOS AppModel Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The advertising id of the user
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"
#include <wchar.h>
#include <strsafe.h>
#include <ntsecapi.h>

/* Per user key with the id, under HKCU or HKU\<sid> */
#define AC_ADVERTISING_KEY      L"Software\\Microsoft\\Windows\\CurrentVersion\\AdvertisingInfo"

/* Group policy that turns the id off for the machine */
#define AC_ADVERTISING_POLICY   L"Software\\Policies\\Microsoft\\Windows\\AdvertisingInfo"

/* The privacy settings store keeps the user's choice here and projects it to AdvertisingInfo\Enabled */
#define AC_PRIVACY_SETTING      L"Software\\Microsoft\\Windows\\CurrentVersion\\CPSS\\Store\\AdvertisingInfo"

/* The id is 32 hex digits */
#define AC_ADVERTISING_ID_CHARS 32

/* AdvertisingIdStatus and the reason it is off */
#define AC_ID_DISABLED          0
#define AC_ID_ENABLED           1
#define AC_ID_BLOCKED           2
#define AC_REASON_NONE          0
#define AC_REASON_POLICY        1

/* Base DACL of the key: full control for SYSTEM and administrators, read for packages and restricted code */
#define AC_ADVERTISING_DACL     L"D:P(A;OICI;KA;;;SY)(A;OICI;KA;;;BA)(A;OICI;KR;;;AC)(A;OICI;KR;;;RC)"
#define AC_FULL_CONTROL_ACE     L"(A;OICI;KA;;;%ls)"

/* The default system managed accounts group and the capability that reads the id */
#define AC_SYSTEM_MANAGED_GROUP L"S-1-5-32-581"
#define AC_ADVERTISING_CAP_SID  L"S-1-15-3-1024-3167453650-624722384-889205278-321484983-714554697-3592933102-807660695-1632717421"

namespace
{
    /* HKCU path for the caller, HKU\<sid>\path for someone else */
    HRESULT
    UserKeyPath(
        _In_opt_ PCWSTR Sid,
        _In_ PCWSTR SubKey,
        _Out_ HKEY *Root,
        _Outptr_ PWSTR *Path)
    {
        SIZE_T Length;
        PWSTR Out;

        *Path = nullptr;
        *Root = Sid ? HKEY_USERS : HKEY_CURRENT_USER;
        Length = (Sid ? wcslen(Sid) + 1 : 0) + wcslen(SubKey) + 1;
        Out = (PWSTR)AcAlloc(Length * sizeof(WCHAR));
        if (!Out)
            return E_OUTOFMEMORY;

        if (Sid)
            StringCchPrintfW(Out, Length, L"%ls\\%ls", Sid, SubKey);
        else
            StringCchCopyW(Out, Length, SubKey);
        *Path = Out;
        return S_OK;
    }

    /* String form of the process user, freed with LocalFree */
    HRESULT
    CurrentUserSidString(
        _Outptr_ PWSTR *Sid)
    {
        BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
        HANDLE Token;
        DWORD Length;
        HRESULT Status = S_OK;

        *Sid = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
            return HRESULT_FROM_WIN32(GetLastError());
        if (!GetTokenInformation(Token, TokenUser, Buffer, sizeof(Buffer), &Length) ||
            !ConvertSidToStringSidW(((PTOKEN_USER)Buffer)->User.Sid, Sid))
        {
            Status = HRESULT_FROM_WIN32(GetLastError());
        }
        CloseHandle(Token);
        return Status;
    }

    HRESULT
    AppendAce(
        _Inout_updates_(Length) PWSTR Dacl,
        _In_ SIZE_T Length,
        _In_ PCWSTR Sid)
    {
        WCHAR Ace[256];
        HRESULT Status;

        Status = StringCchPrintfW(Ace, RTL_NUMBER_OF(Ace), AC_FULL_CONTROL_ACE, Sid);
        if (SUCCEEDED(Status))
            Status = StringCchCatW(Dacl, Length, Ace);
        return Status;
    }

    /* Gives the user full control of the key next to the fixed entries */
    HRESULT
    SetKeyDacl(
        _In_ HKEY Key,
        _In_opt_ PCWSTR Sid)
    {
        WCHAR Dacl[620];
        PSECURITY_DESCRIPTOR Descriptor = nullptr;
        PWSTR Current = nullptr;
        HRESULT Status;
        LONG Error;

        if (!Sid)
        {
            Status = CurrentUserSidString(&Current);
            if (FAILED(Status))
                return Status;
            Sid = Current;
        }

        Status = StringCchCopyW(Dacl, RTL_NUMBER_OF(Dacl), AC_ADVERTISING_DACL);
        if (SUCCEEDED(Status))
            Status = AppendAce(Dacl, RTL_NUMBER_OF(Dacl), Sid);

        /* Not a multi session system: the system managed accounts and the capability get access too */
        if (SUCCEEDED(Status) && _wcsicmp(Sid, AC_SYSTEM_MANAGED_GROUP) != 0)
            Status = AppendAce(Dacl, RTL_NUMBER_OF(Dacl), AC_SYSTEM_MANAGED_GROUP);
        if (SUCCEEDED(Status))
            Status = AppendAce(Dacl, RTL_NUMBER_OF(Dacl), AC_ADVERTISING_CAP_SID);

        if (SUCCEEDED(Status) &&
            !ConvertStringSecurityDescriptorToSecurityDescriptorW(Dacl, SDDL_REVISION_1, &Descriptor, nullptr))
        {
            Status = HRESULT_FROM_WIN32(GetLastError());
        }
        if (SUCCEEDED(Status))
        {
            Error = RegSetKeySecurity(Key, DACL_SECURITY_INFORMATION, Descriptor);
            Status = HRESULT_FROM_WIN32(Error);
        }

        if (Descriptor)
            LocalFree(Descriptor);
        if (Current)
            LocalFree(Current);
        return Status;
    }

    /* Opens the AdvertisingInfo key of the user, creating it with its DACL the first time */
    HRESULT
    CreateRootKey(
        _In_opt_ PCWSTR Sid,
        _Out_ PHKEY Key)
    {
        DWORD Disposition = 0;
        HKEY Root;
        PWSTR Path;
        HRESULT Status;
        LONG Error;

        *Key = nullptr;
        Status = UserKeyPath(Sid, AC_ADVERTISING_KEY, &Root, &Path);
        if (FAILED(Status))
            return Status;

        Error = RegCreateKeyExW(Root, Path, 0, nullptr, 0, KEY_ALL_ACCESS | KEY_WOW64_64KEY, nullptr, Key, &Disposition);
        Status = HRESULT_FROM_WIN32(Error);
        if (SUCCEEDED(Status) && Disposition == REG_CREATED_NEW_KEY)
        {
            Status = SetKeyDacl(*Key, Sid);
            if (FAILED(Status))
            {
                RegCloseKey(*Key);
                *Key = nullptr;
                RegDeleteKeyExW(Root, Path, KEY_WOW64_64KEY, 0);
            }
        }
        if (FAILED(Status))
            *Key = nullptr;
        AcFree(Path);
        return Status;
    }

    /* A random version 4 UUID written as four 32 bit groups */
    HRESULT
    WriteNewId(
        _In_ HKEY Key)
    {
        WCHAR Id[AC_ADVERTISING_ID_CHARS + 1];
        ULONG Parts[4];
        HRESULT Status;
        LONG Error;

        if (!RtlGenRandom(Parts, sizeof(Parts)))
            return HRESULT_FROM_WIN32(GetLastError());

        /* Version nibble in the Data3 half of the second group, variant bits at the start of Data4 */
        Parts[1] = (Parts[1] & 0x0FFFFFFF) | 0x40000000;
        Parts[2] = (Parts[2] & 0xFFFFFF3F) | 0x00000080;

        Status = StringCchPrintfW(Id, RTL_NUMBER_OF(Id), L"%08x%08x%08x%08x", Parts[0], Parts[1], Parts[2], Parts[3]);
        if (FAILED(Status))
            return Status;
        Error = RegSetValueExW(Key, L"Id", 0, REG_SZ, (const BYTE *)Id, sizeof(Id));
        return HRESULT_FROM_WIN32(Error);
    }

    LONG
    ReadDword(
        _In_ HKEY Root,
        _In_ PCWSTR Path,
        _In_ PCWSTR Name,
        _Out_ PDWORD Value)
    {
        DWORD Size = sizeof(*Value);

        return RegGetValueW(Root, Path, Name, RRF_RT_REG_DWORD, nullptr, Value, &Size);
    }

    /* The user's choice: the settings store, its legacy projection, the device value, off */
    HRESULT
    ReadUserSetting(
        _In_opt_ PCWSTR Sid,
        _Out_ PDWORD Enabled)
    {
        HKEY Root;
        PWSTR Path;
        HRESULT Status;
        LONG Error;

        *Enabled = 0;
        Status = UserKeyPath(Sid, AC_PRIVACY_SETTING, &Root, &Path);
        if (FAILED(Status))
            return Status;
        Error = ReadDword(Root, Path, L"Value", Enabled);
        AcFree(Path);
        if (Error != ERROR_FILE_NOT_FOUND)
            return HRESULT_FROM_WIN32(Error);

        Status = UserKeyPath(Sid, AC_ADVERTISING_KEY, &Root, &Path);
        if (FAILED(Status))
            return Status;
        Error = ReadDword(Root, Path, L"Enabled", Enabled);
        AcFree(Path);
        if (Error != ERROR_FILE_NOT_FOUND)
            return HRESULT_FROM_WIN32(Error);

        Error = ReadDword(HKEY_LOCAL_MACHINE, AC_ADVERTISING_KEY, L"Enabled", Enabled);
        if (Error == ERROR_FILE_NOT_FOUND)
        {
            *Enabled = 0;
            Error = ERROR_SUCCESS;
        }
        return HRESULT_FROM_WIN32(Error);
    }

    LONG
    WriteDword(
        _In_ HKEY Root,
        _In_ PCWSTR Path,
        _In_ PCWSTR Name,
        _In_ DWORD Value)
    {
        HKEY Key;
        LONG Error;

        Error = RegCreateKeyExW(Root, Path, 0, nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &Key, nullptr);
        if (Error != ERROR_SUCCESS)
            return Error;
        Error = RegSetValueExW(Key, Name, 0, REG_DWORD, (const BYTE *)&Value, sizeof(Value));
        RegCloseKey(Key);
        return Error;
    }

    LONG
    WriteUserSetting(
        _In_opt_ PCWSTR Sid,
        _In_ DWORD Enabled)
    {
        HKEY Root;
        PWSTR Path;
        LONG Error;

        if (FAILED(UserKeyPath(Sid, AC_PRIVACY_SETTING, &Root, &Path)))
            return ERROR_OUTOFMEMORY;
        Error = WriteDword(Root, Path, L"Value", Enabled);
        AcFree(Path);
        if (Error != ERROR_SUCCESS)
            return Error;

        if (FAILED(UserKeyPath(Sid, AC_ADVERTISING_KEY, &Root, &Path)))
            return ERROR_OUTOFMEMORY;
        Error = WriteDword(Root, Path, L"Enabled", Enabled);
        AcFree(Path);
        return Error;
    }

    HRESULT
    IsDisabledByPolicy(
        _Out_ PBOOLEAN Disabled)
    {
        DWORD Value = 0;
        HKEY Key;
        LONG Error;

        *Disabled = FALSE;
        Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, AC_ADVERTISING_POLICY, 0, KEY_READ | KEY_WOW64_64KEY, &Key);
        if (Error == ERROR_FILE_NOT_FOUND)
            return S_OK;
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);

        Error = ReadDword(Key, nullptr, L"DisabledByGroupPolicy", &Value);
        RegCloseKey(Key);
        if (Error == ERROR_FILE_NOT_FOUND)
            return S_OK;
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);
        *Disabled = (Value == 1);
        return S_OK;
    }

    /* Child accounts are blocked too; without the family safety components no account is one */
    HRESULT
    QueryStatus(
        _In_opt_ PCWSTR Sid,
        _Out_ PDWORD Status,
        _Out_opt_ PDWORD Reason)
    {
        BOOLEAN Disabled;
        DWORD Enabled;
        HKEY Root;
        HKEY Key;
        PWSTR Path;
        HRESULT Result;

        Result = IsDisabledByPolicy(&Disabled);
        if (FAILED(Result))
            return Result;
        if (Disabled)
        {
            *Status = AC_ID_BLOCKED;
            if (Reason)
                *Reason = AC_REASON_POLICY;
            return S_OK;
        }

        Result = ReadUserSetting(Sid, &Enabled);
        if (FAILED(Result))
            return Result;

        /* Every query also puts the expected DACL back on the key */
        if (SUCCEEDED(UserKeyPath(Sid, AC_ADVERTISING_KEY, &Root, &Path)))
        {
            if (RegCreateKeyExW(Root, Path, 0, nullptr, 0, KEY_ALL_ACCESS | KEY_WOW64_64KEY, nullptr, &Key, nullptr) == ERROR_SUCCESS)
            {
                SetKeyDacl(Key, Sid);
                RegCloseKey(Key);
            }
            AcFree(Path);
        }

        *Status = Enabled ? AC_ID_ENABLED : AC_ID_DISABLED;
        if (Reason)
            *Reason = AC_REASON_NONE;
        return S_OK;
    }

    HRESULT
    EnableId(
        _In_opt_ PCWSTR Sid,
        _In_ BOOLEAN Enable)
    {
        HKEY Key;
        HRESULT Status;
        LONG Error;

        Status = CreateRootKey(Sid, &Key);
        if (FAILED(Status))
            return Status;

        Error = WriteUserSetting(Sid, Enable);
        if (Error != ERROR_SUCCESS)
        {
            RegCloseKey(Key);
            return HRESULT_FROM_WIN32(Error);
        }

        /* Turning it on hands out a fresh id, turning it off forgets the old one */
        if (Enable)
            WriteNewId(Key);
        else
            RegDeleteValueW(Key, L"Id");
        RegCloseKey(Key);
        return S_OK;
    }
}

extern "C"
HRESULT
WINAPI
CreateNewAdvertisingId(
    _In_opt_ PCWSTR userSid)
{
    HKEY Key;
    HRESULT Status;

    Status = CreateRootKey(userSid, &Key);
    if (FAILED(Status))
        return Status;
    Status = WriteNewId(Key);
    RegCloseKey(Key);
    return Status;
}

extern "C"
HRESULT
WINAPI
EnableAdvertisingId(
    _In_ BOOL enable)
{
    return EnableId(nullptr, enable != FALSE);
}

extern "C"
HRESULT
WINAPI
EnableAdvertisingIdForUser(
    _In_opt_ PCWSTR userSid,
    _In_ BOOL enable)
{
    return EnableId(userSid, enable != FALSE);
}

extern "C"
HRESULT
WINAPI
QueryAdvertisingId(
    _In_opt_ PCWSTR userSid,
    _Out_writes_(idLength) PWSTR id,
    _In_ UINT32 idLength)
{
    DWORD Size = idLength * sizeof(WCHAR);
    DWORD Type = REG_NONE;
    HKEY Root;
    HKEY Key;
    PWSTR Path;
    HRESULT Status;
    LONG Error;

    Status = UserKeyPath(userSid, AC_ADVERTISING_KEY, &Root, &Path);
    if (FAILED(Status))
        return Status;
    Error = RegOpenKeyExW(Root, Path, 0, KEY_READ | KEY_WOW64_64KEY, &Key);
    AcFree(Path);
    if (Error != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Error);

    Error = RegQueryValueExW(Key, L"Id", nullptr, &Type, (LPBYTE)id, &Size);
    RegCloseKey(Key);
    if (Error != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Error);

    /* Anything but 32 hex digits and a terminator counts as no id */
    if (!id || Type != REG_SZ || Size / sizeof(WCHAR) != AC_ADVERTISING_ID_CHARS + 1 || id[AC_ADVERTISING_ID_CHARS])
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    for (ULONG Index = 0; Index < AC_ADVERTISING_ID_CHARS; Index++)
    {
        WCHAR Digit = id[Index];

        if (!(Digit >= L'0' && Digit <= L'9') && !(Digit >= L'a' && Digit <= L'f') && !(Digit >= L'A' && Digit <= L'F'))
            return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    }
    return S_OK;
}

extern "C"
HRESULT
WINAPI
QueryAdvertisingIdStatus(
    _Out_ PDWORD status,
    _Out_opt_ PDWORD reason)
{
    if (!status)
        return E_INVALIDARG;
    return QueryStatus(nullptr, status, reason);
}

extern "C"
HRESULT
WINAPI
QueryAdvertisingIdStatusForUser(
    _In_opt_ PCWSTR userSid,
    _Out_ PDWORD status,
    _Out_opt_ PDWORD reason)
{
    if (!status)
        return E_INVALIDARG;
    return QueryStatus(userSid, status, reason);
}
