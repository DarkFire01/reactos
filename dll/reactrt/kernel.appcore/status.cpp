/*
 * PROJECT:     ReactOS AppModel Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Package status flags
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"
#include <wchar.h>

/*
 * Machine wide status lives in the AppX state change key as PackageList\<full name>\PackageStatus.
 * Status of one user lives in the PackageUserStatus table of the StateRepository cache.
 */
#define AC_STATE_CHANGE_KEY     L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AppModel\\StateChange"
#define AC_PACKAGE_LIST         L"PackageList\\"
#define AC_CACHE_KEY            L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AppModel\\StateRepository\\Cache"

/* Bits each half accepts; everything else is reserved */
#define AC_MACHINE_STATUS_MASK  0x2B6FC3DF
#define AC_USER_STATUS_MASK     0x24801FA0

/* PackageList\ and a full name have to fit in this many characters */
#define AC_STATUS_KEY_CHARS     140

namespace
{
    SRWLOCK MachineStatusLock = SRWLOCK_INIT;

    LONG
    MachineStatusPath(
        _In_ PCWSTR FullName,
        _Out_writes_(RTL_NUMBER_OF(AC_STATE_CHANGE_KEY) + AC_STATUS_KEY_CHARS) PWSTR Path)
    {
        SIZE_T Prefix = RTL_NUMBER_OF(AC_STATE_CHANGE_KEY) - 1;
        SIZE_T List = RTL_NUMBER_OF(AC_PACKAGE_LIST) - 1;
        SIZE_T Name = wcslen(FullName);

        if (List + Name + 1 > AC_STATUS_KEY_CHARS)
            return ERROR_MORE_DATA;

        RtlCopyMemory(Path, AC_STATE_CHANGE_KEY, Prefix * sizeof(WCHAR));
        Path[Prefix] = L'\\';
        RtlCopyMemory(Path + Prefix + 1, AC_PACKAGE_LIST, List * sizeof(WCHAR));
        RtlCopyMemory(Path + Prefix + 1 + List, FullName, (Name + 1) * sizeof(WCHAR));
        return ERROR_SUCCESS;
    }

    LONG
    ReadMachineStatus(
        _In_ PCWSTR FullName,
        _Out_ UINT32 *Status)
    {
        WCHAR Path[RTL_NUMBER_OF(AC_STATE_CHANGE_KEY) + AC_STATUS_KEY_CHARS];
        AC_FULL_NAME Parts;
        DWORD Value = 0;
        DWORD Size = sizeof(Value);
        DWORD Type = REG_NONE;
        HKEY Key;
        LONG Error;

        *Status = 0;
        Error = MachineStatusPath(FullName, Path);
        if (Error != ERROR_SUCCESS)
            return Error;

        Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_READ, &Key);
        if (Error == ERROR_FILE_NOT_FOUND)
        {
            /* No key means no status, as long as the name is one */
            if (AcParseFullName(FullName, &Parts) == ERROR_INVALID_PARAMETER)
                return ERROR_INVALID_PARAMETER;
            return ERROR_SUCCESS;
        }
        if (Error == ERROR_NOT_FOUND)
            return ERROR_SUCCESS;
        if (Error != ERROR_SUCCESS)
            return Error;

        Error = RegQueryValueExW(Key, L"PackageStatus", nullptr, &Type, (LPBYTE)&Value, &Size);
        RegCloseKey(Key);
        if (Error == ERROR_FILE_NOT_FOUND)
            return ERROR_SUCCESS;
        if (Error != ERROR_SUCCESS)
            return Error;
        if (Type != REG_DWORD)
            return APPMODEL_ERROR_PACKAGE_RUNTIME_CORRUPT;

        *Status = Value;
        return ERROR_SUCCESS;
    }

    LONG
    WriteMachineStatus(
        _In_ PCWSTR FullName,
        _In_ UINT32 StatusToClear,
        _In_ UINT32 StatusToSet)
    {
        WCHAR Path[RTL_NUMBER_OF(AC_STATE_CHANGE_KEY) + AC_STATUS_KEY_CHARS];
        UINT32 Current;
        DWORD Updated;
        HKEY Key;
        LONG Error;

        AcquireSRWLockExclusive(&MachineStatusLock);
        Error = ReadMachineStatus(FullName, &Current);
        if (Error != ERROR_SUCCESS)
            goto Done;

        Updated = (Current & ~StatusToClear) | StatusToSet;
        if (Updated == Current)
            goto Done;

        Error = MachineStatusPath(FullName, Path);
        if (Error != ERROR_SUCCESS)
            goto Done;

        /* A package without status keeps no key at all */
        if (!Updated)
        {
            Error = RegDeleteKeyExW(HKEY_LOCAL_MACHINE, Path, KEY_WOW64_64KEY, 0);
            if (Error == ERROR_FILE_NOT_FOUND)
                Error = ERROR_SUCCESS;
            goto Done;
        }

        Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, Path, 0, nullptr, 0, KEY_ALL_ACCESS | KEY_WOW64_64KEY, nullptr, &Key, nullptr);
        if (Error != ERROR_SUCCESS)
            goto Done;
        Error = RegSetValueExW(Key, L"PackageStatus", 0, REG_DWORD, (const BYTE *)&Updated, sizeof(Updated));
        RegCloseKey(Key);

    Done:
        ReleaseSRWLockExclusive(&MachineStatusLock);
        return Error;
    }

    /* Copies the user of Token, or of the effective token when Token is null */
    LONG
    TokenUserSid(
        _In_opt_ HANDLE Token,
        _Out_writes_bytes_(SECURITY_MAX_SID_SIZE) PSID Sid)
    {
        BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
        PTOKEN_USER User = (PTOKEN_USER)Buffer;
        HANDLE Opened = nullptr;
        NTSTATUS Status;
        ULONG Length;

        if (!Token)
        {
            Status = NtOpenThreadToken(NtCurrentThread(), TOKEN_QUERY, TRUE, &Opened);
            if (Status == STATUS_NO_TOKEN)
                Status = NtOpenProcessToken(NtCurrentProcess(), TOKEN_QUERY, &Opened);
            if (!NT_SUCCESS(Status))
                return (LONG)RtlNtStatusToDosError(Status);
            Token = Opened;
        }

        Status = NtQueryInformationToken(Token, TokenUser, Buffer, sizeof(Buffer), &Length);
        if (NT_SUCCESS(Status))
            Status = RtlCopySid(SECURITY_MAX_SID_SIZE, Sid, User->User.Sid);
        if (Opened)
            NtClose(Opened);
        return NT_SUCCESS(Status) ? ERROR_SUCCESS : (LONG)RtlNtStatusToDosError(Status);
    }

    /* Index key of PackageUserStatus\Index\UserAndPackageFullName, "<user id>^<full name>" */
    PWSTR
    UserStatusKey(
        _In_ ULONG64 User,
        _In_ PCWSTR FullName)
    {
        SIZE_T Length = 16 + 1 + wcslen(FullName) + 1;
        PWSTR Key = (PWSTR)AcAlloc(Length * sizeof(WCHAR));

        if (Key)
            _snwprintf(Key, Length, L"%I64x^%ls", User, FullName);
        return Key;
    }

    LONG
    ReadUserStatus(
        _In_opt_ PSID Sid,
        _In_ PCWSTR FullName,
        _Out_ UINT32 *Status)
    {
        ULONG64 User;
        ULONG64 Id;
        HKEY Store;
        HKEY Row;
        DWORD Value;
        PWSTR Key;
        LONG Error;

        *Status = 0;
        Error = AcStoreOpen(&Store);
        if (Error != ERROR_SUCCESS)
            return Error;
        if (!Store)
            return ERROR_SUCCESS;

        Error = AcStoreFindUser(Store, Sid, &User);
        if (Error != ERROR_SUCCESS || !User)
            goto Done;

        Key = UserStatusKey(User, FullName);
        if (!Key)
        {
            Error = ERROR_OUTOFMEMORY;
            goto Done;
        }
        Error = AcStoreFind(Store, L"PackageUserStatus", L"UserAndPackageFullName", Key, &Id);
        AcFree(Key);
        if (Error != ERROR_SUCCESS || !Id)
            goto Done;

        Error = AcStoreOpenRow(Store, L"PackageUserStatus", Id, &Row);
        if (Error == ERROR_FILE_NOT_FOUND)
        {
            Error = ERROR_SUCCESS;
            goto Done;
        }
        if (Error != ERROR_SUCCESS)
            goto Done;
        Error = AcStoreReadDword(Row, L"Status", &Value);
        RegCloseKey(Row);
        if (Error == ERROR_FILE_NOT_FOUND)
            Error = ERROR_SUCCESS;
        else if (Error == ERROR_SUCCESS)
            *Status = Value;

    Done:
        RegCloseKey(Store);
        return Error;
    }

    /* The next free row id of a table, one past the highest in use */
    LONG
    NextRowId(
        _In_ HKEY Data,
        _Out_ PULONG64 Id)
    {
        WCHAR Name[32];
        DWORD Length;
        ULONG64 Highest = 0;
        LONG Error;

        for (DWORD Index = 0;; Index++)
        {
            Length = RTL_NUMBER_OF(Name);
            Error = RegEnumKeyExW(Data, Index, Name, &Length, nullptr, nullptr, nullptr, nullptr);
            if (Error == ERROR_NO_MORE_ITEMS)
                break;
            if (Error == ERROR_MORE_DATA)
                continue;
            if (Error != ERROR_SUCCESS)
                return Error;

            ULONG64 Value = _wcstoui64(Name, nullptr, 16);
            if (Value > Highest)
                Highest = Value;
        }
        *Id = Highest + 1;
        return ERROR_SUCCESS;
    }

    LONG
    DeleteUserStatusRow(
        _In_ HKEY Cache,
        _In_ PCWSTR Key,
        _In_ ULONG64 Id)
    {
        WCHAR Path[MAX_PATH];
        PWSTR Index;
        SIZE_T Length;
        HKEY Entries;
        DWORD Left = 0;
        LONG Error;

        _snwprintf(Path, RTL_NUMBER_OF(Path), L"PackageUserStatus\\Data\\%I64x", Id);
        Path[RTL_NUMBER_OF(Path) - 1] = UNICODE_NULL;
        Error = RegDeleteKeyW(Cache, Path);
        if (Error != ERROR_SUCCESS && Error != ERROR_FILE_NOT_FOUND)
            return Error;

        Length = wcslen(Key) + 64;
        Index = (PWSTR)AcAlloc(Length * sizeof(WCHAR));
        if (!Index)
            return ERROR_OUTOFMEMORY;
        _snwprintf(Index, Length, L"PackageUserStatus\\Index\\UserAndPackageFullName\\%ls\\%I64x", Key, Id);
        Index[Length - 1] = UNICODE_NULL;
        Error = RegDeleteKeyW(Cache, Index);
        if (Error == ERROR_FILE_NOT_FOUND)
            Error = ERROR_SUCCESS;

        /* The index key goes with its last entry */
        *wcsrchr(Index, L'\\') = UNICODE_NULL;
        if (Error == ERROR_SUCCESS && RegOpenKeyExW(Cache, Index, 0, KEY_READ, &Entries) == ERROR_SUCCESS)
        {
            RegQueryInfoKeyW(Entries, nullptr, nullptr, nullptr, &Left, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
            RegCloseKey(Entries);
            if (!Left)
                RegDeleteKeyW(Cache, Index);
        }
        AcFree(Index);
        return Error;
    }

    LONG
    AddUserStatusRow(
        _In_ HKEY Cache,
        _In_ PCWSTR Key,
        _In_ ULONG64 User,
        _In_ PCWSTR FullName,
        _In_ DWORD Status)
    {
        WCHAR Name[32];
        DWORD UserId = (DWORD)User;
        PWSTR Index;
        SIZE_T Length;
        ULONG64 Id;
        HKEY Data;
        HKEY Row;
        HKEY Entry;
        LONG Error;

        Error = RegCreateKeyExW(Cache, L"PackageUserStatus\\Data", 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &Data, nullptr);
        if (Error != ERROR_SUCCESS)
            return Error;
        Error = NextRowId(Data, &Id);
        if (Error == ERROR_SUCCESS)
        {
            _snwprintf(Name, RTL_NUMBER_OF(Name), L"%I64x", Id);
            Name[RTL_NUMBER_OF(Name) - 1] = UNICODE_NULL;
            Error = RegCreateKeyExW(Data, Name, 0, nullptr, 0, KEY_WRITE, nullptr, &Row, nullptr);
        }
        RegCloseKey(Data);
        if (Error != ERROR_SUCCESS)
            return Error;

        Error = RegSetValueExW(Row, L"User", 0, REG_DWORD, (const BYTE *)&UserId, sizeof(UserId));
        if (Error == ERROR_SUCCESS)
            Error = RegSetValueExW(Row, L"PackageFullName", 0, REG_SZ, (const BYTE *)FullName, (DWORD)((wcslen(FullName) + 1) * sizeof(WCHAR)));
        if (Error == ERROR_SUCCESS)
            Error = RegSetValueExW(Row, L"Status", 0, REG_DWORD, (const BYTE *)&Status, sizeof(Status));
        RegCloseKey(Row);
        if (Error != ERROR_SUCCESS)
            return Error;

        Length = wcslen(Key) + 64;
        Index = (PWSTR)AcAlloc(Length * sizeof(WCHAR));
        if (!Index)
            return ERROR_OUTOFMEMORY;
        _snwprintf(Index, Length, L"PackageUserStatus\\Index\\UserAndPackageFullName\\%ls\\%I64x", Key, Id);
        Index[Length - 1] = UNICODE_NULL;
        Error = RegCreateKeyExW(Cache, Index, 0, nullptr, 0, KEY_WRITE, nullptr, &Entry, nullptr);
        AcFree(Index);
        if (Error == ERROR_SUCCESS)
            RegCloseKey(Entry);
        return Error;
    }

    LONG
    WriteUserStatus(
        _In_opt_ PSID Sid,
        _In_ PCWSTR FullName,
        _In_ UINT32 StatusToClear,
        _In_ UINT32 StatusToSet)
    {
        ULONG64 User;
        ULONG64 Id;
        HKEY Cache;
        HKEY Row;
        DWORD Current = 0;
        DWORD Updated;
        PWSTR Key = nullptr;
        LONG Error;

        Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, AC_CACHE_KEY, 0, KEY_READ | KEY_WRITE, &Cache);
        if (Error == ERROR_FILE_NOT_FOUND)
            return ERROR_NOT_FOUND;
        if (Error != ERROR_SUCCESS)
            return Error;

        Error = AcStoreFindUser(Cache, Sid, &User);
        if (Error == ERROR_SUCCESS && !User)
            Error = ERROR_NOT_FOUND;
        if (Error != ERROR_SUCCESS)
            goto Done;

        Key = UserStatusKey(User, FullName);
        if (!Key)
        {
            Error = ERROR_OUTOFMEMORY;
            goto Done;
        }
        Error = AcStoreFind(Cache, L"PackageUserStatus", L"UserAndPackageFullName", Key, &Id);
        if (Error != ERROR_SUCCESS)
            goto Done;

        if (Id && AcStoreOpenRow(Cache, L"PackageUserStatus", Id, &Row) == ERROR_SUCCESS)
        {
            if (AcStoreReadDword(Row, L"Status", &Current) != ERROR_SUCCESS)
                Current = 0;
            RegCloseKey(Row);
        }

        Updated = (Current & ~StatusToClear) | StatusToSet;
        if (Id && !Updated)
        {
            Error = DeleteUserStatusRow(Cache, Key, Id);
        }
        else if (Id && Updated != Current)
        {
            WCHAR Path[MAX_PATH];

            _snwprintf(Path, RTL_NUMBER_OF(Path), L"PackageUserStatus\\Data\\%I64x", Id);
            Path[RTL_NUMBER_OF(Path) - 1] = UNICODE_NULL;
            Error = RegOpenKeyExW(Cache, Path, 0, KEY_SET_VALUE, &Row);
            if (Error == ERROR_SUCCESS)
            {
                Error = RegSetValueExW(Row, L"Status", 0, REG_DWORD, (const BYTE *)&Updated, sizeof(Updated));
                RegCloseKey(Row);
            }
        }
        else if (!Id && Updated)
        {
            Error = AddUserStatusRow(Cache, Key, User, FullName, Updated);
        }

    Done:
        AcFree(Key);
        RegCloseKey(Cache);
        return Error;
    }

    BOOLEAN
    IsValidUpdate(
        _In_ UINT32 StatusToClear,
        _In_ UINT32 StatusToSet,
        _In_ UINT32 Allowed)
    {
        UINT32 Either = StatusToClear | StatusToSet;

        return !(Either & ~Allowed) && Either && !(StatusToClear & StatusToSet);
    }
}

extern "C"
LONG
WINAPI
GetPackageStatus(
    _In_ PCWSTR packageFullName,
    _Out_ UINT32 *status)
{
    if (!packageFullName || !*packageFullName || !status)
        return ERROR_INVALID_PARAMETER;
    return ReadMachineStatus(packageFullName, status);
}

extern "C"
LONG
WINAPI
GetPackageStatusForUserSid(
    _In_opt_ PSID userSid,
    _In_ PCWSTR packageFullName,
    _Out_ UINT32 *status)
{
    if (!packageFullName || !*packageFullName || !status)
        return ERROR_INVALID_PARAMETER;
    return ReadUserStatus(userSid, packageFullName, status);
}

extern "C"
LONG
WINAPI
GetPackageStatusForUser(
    _In_opt_ HANDLE userToken,
    _In_ PCWSTR packageFullName,
    _Out_ UINT32 *status)
{
    BYTE Sid[SECURITY_MAX_SID_SIZE];
    LONG Error;

    if (!packageFullName || !*packageFullName || !status)
        return ERROR_INVALID_PARAMETER;
    Error = TokenUserSid(userToken, (PSID)Sid);
    if (Error != ERROR_SUCCESS)
        return Error;
    return ReadUserStatus((PSID)Sid, packageFullName, status);
}

extern "C"
LONG
WINAPI
GetEffectivePackageStatusForUser(
    _In_opt_ HANDLE userToken,
    _In_ PCWSTR packageFullName,
    _Out_ UINT32 *status)
{
    UINT32 Machine;
    UINT32 User = 0;
    LONG Error;

    if (!status || !packageFullName || !*packageFullName)
        return ERROR_INVALID_PARAMETER;
    Error = ReadMachineStatus(packageFullName, &Machine);
    if (Error != ERROR_SUCCESS)
        return Error;
    Error = GetPackageStatusForUser(userToken, packageFullName, &User);
    if (Error == ERROR_SUCCESS)
        *status = Machine | User;
    return Error;
}

extern "C"
LONG
WINAPI
GetEffectivePackageStatusForUserSid(
    _In_opt_ PSID userSid,
    _In_ PCWSTR packageFullName,
    _Out_ UINT32 *status)
{
    UINT32 Machine;
    UINT32 User = 0;
    LONG Error;

    if (!status || !packageFullName || !*packageFullName)
        return ERROR_INVALID_PARAMETER;
    Error = ReadMachineStatus(packageFullName, &Machine);
    if (Error != ERROR_SUCCESS)
        return Error;
    Error = ReadUserStatus(userSid, packageFullName, &User);
    if (Error == ERROR_SUCCESS)
        *status = Machine | User;
    return Error;
}

extern "C"
LONG
WINAPI
UpdatePackageStatus(
    _In_ PCWSTR packageFullName,
    _In_ UINT32 statusToClear,
    _In_ UINT32 statusToSet)
{
    if (!packageFullName || !*packageFullName || !IsValidUpdate(statusToClear, statusToSet, AC_MACHINE_STATUS_MASK))
        return ERROR_INVALID_PARAMETER;
    return WriteMachineStatus(packageFullName, statusToClear, statusToSet);
}

extern "C"
LONG
WINAPI
UpdatePackageStatusForUserSid(
    _In_opt_ PSID userSid,
    _In_ PCWSTR packageFullName,
    _In_ UINT32 statusToClear,
    _In_ UINT32 statusToSet)
{
    if (!packageFullName || !*packageFullName || !IsValidUpdate(statusToClear, statusToSet, AC_USER_STATUS_MASK))
        return ERROR_INVALID_PARAMETER;
    return WriteUserStatus(userSid, packageFullName, statusToClear, statusToSet);
}

extern "C"
LONG
WINAPI
UpdatePackageStatusForUser(
    _In_opt_ HANDLE userToken,
    _In_ PCWSTR packageFullName,
    _In_ UINT32 statusToClear,
    _In_ UINT32 statusToSet)
{
    BYTE Sid[SECURITY_MAX_SID_SIZE];
    LONG Error;

    if (!packageFullName || !*packageFullName || !IsValidUpdate(statusToClear, statusToSet, AC_USER_STATUS_MASK))
        return ERROR_INVALID_PARAMETER;
    Error = TokenUserSid(userToken, (PSID)Sid);
    if (Error != ERROR_SUCCESS)
        return Error;
    return WriteUserStatus((PSID)Sid, packageFullName, statusToClear, statusToSet);
}

extern "C"
LONG
WINAPI
RemovePackageStatus(
    _In_ PCWSTR packageFullName)
{
    return UpdatePackageStatus(packageFullName, AC_MACHINE_STATUS_MASK, 0);
}

extern "C"
LONG
WINAPI
RemovePackageStatusForUser(
    _In_opt_ HANDLE userToken,
    _In_ PCWSTR packageFullName)
{
    return UpdatePackageStatusForUser(userToken, packageFullName, AC_USER_STATUS_MASK, 0);
}

extern "C"
LONG
WINAPI
IncrementPackageStatusVersion(VOID)
{
    DWORD Version = 0;
    DWORD Size = sizeof(Version);
    DWORD Type = REG_NONE;
    HKEY Key;
    LONG Error;

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, AC_STATE_CHANGE_KEY, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &Key);
    if (Error == ERROR_FILE_NOT_FOUND)
        return APPMODEL_ERROR_PACKAGE_RUNTIME_CORRUPT;
    if (Error != ERROR_SUCCESS)
        return Error;

    AcquireSRWLockExclusive(&MachineStatusLock);
    Error = RegQueryValueExW(Key, L"PackageVersion", nullptr, &Type, (LPBYTE)&Version, &Size);
    if (Error == ERROR_FILE_NOT_FOUND)
    {
        Version = 0;
        Error = ERROR_SUCCESS;
    }
    else if (Error == ERROR_SUCCESS && Type != REG_DWORD)
    {
        Error = APPMODEL_ERROR_PACKAGE_RUNTIME_CORRUPT;
    }

    if (Error == ERROR_SUCCESS)
    {
        Version += 1;
        Error = RegSetValueExW(Key, L"PackageVersion", 0, REG_DWORD, (const BYTE *)&Version, sizeof(Version));
    }
    RegCloseKey(Key);
    ReleaseSRWLockExclusive(&MachineStatusLock);
    return Error;
}
