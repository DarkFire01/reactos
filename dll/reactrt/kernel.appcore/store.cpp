/*
 * PROJECT:     ReactOS AppModel Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Reading the package store, the StateRepository cache in the registry
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"
#include <stdarg.h>
#include <wchar.h>

/*
 * Every table lives under the cache root as <Table>\Data\<id> with one value per column, and
 * <Table>\Index\<Index>\<key>\<id> as empty keys. Ids are lowercase hexadecimal without leading
 * zeros; keys made of several ids join them with '^'.
 */
#define AC_STORE_ROOT L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AppModel\\StateRepository\\Cache"

/* Longest id: sixteen hex digits and the terminator */
#define AC_ID_CHARS 17

PVOID
AcAlloc(
    _In_ SIZE_T Size)
{
    return RtlAllocateHeap(RtlGetProcessHeap(), 0, Size);
}

VOID
AcFree(
    _In_opt_ PVOID Block)
{
    if (Block)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Block);
}

PWSTR
AcDuplicateString(
    _In_reads_(Length) PCWCH Text,
    _In_ SIZE_T Length)
{
    PWSTR Copy = (PWSTR)AcAlloc((Length + 1) * sizeof(WCHAR));

    if (!Copy)
        return nullptr;
    RtlCopyMemory(Copy, Text, Length * sizeof(WCHAR));
    Copy[Length] = UNICODE_NULL;
    return Copy;
}

namespace
{
    ULONG
    FormatId(
        _In_ ULONG64 Id,
        _Out_writes_(AC_ID_CHARS) PWSTR Text)
    {
        static const WCHAR Digits[] = L"0123456789abcdef";
        WCHAR Reversed[AC_ID_CHARS];
        ULONG Count = 0;

        do
        {
            Reversed[Count++] = Digits[Id & 0xF];
            Id >>= 4;
        } while (Id);

        for (ULONG Index = 0; Index < Count; Index++)
            Text[Index] = Reversed[Count - 1 - Index];
        Text[Count] = UNICODE_NULL;
        return Count;
    }

    BOOLEAN
    ParseId(
        _In_ PCWSTR Text,
        _Out_ PULONG64 Id)
    {
        ULONG64 Value = 0;
        ULONG Count;

        for (Count = 0; Text[Count]; Count++)
        {
            WCHAR Char = Text[Count];
            ULONG Digit;

            if (Char >= L'0' && Char <= L'9')
                Digit = Char - L'0';
            else if (Char >= L'a' && Char <= L'f')
                Digit = Char - L'a' + 10;
            else if (Char >= L'A' && Char <= L'F')
                Digit = Char - L'A' + 10;
            else
                return FALSE;
            Value = (Value << 4) | Digit;
        }
        *Id = Value;
        return Count != 0;
    }

    /* Joins the pieces of a key path; a null piece ends the list */
    PWSTR
    JoinPath(
        _In_ PCWSTR First,
        ...)
    {
        SIZE_T Length = 0;
        PCWSTR Piece;
        va_list Pieces;
        PWSTR Path;
        PWSTR Out;

        va_start(Pieces, First);
        for (Piece = First; Piece; Piece = va_arg(Pieces, PCWSTR))
            Length += wcslen(Piece) + 1;
        va_end(Pieces);

        Path = (PWSTR)AcAlloc(Length * sizeof(WCHAR));
        if (!Path)
            return nullptr;

        Out = Path;
        va_start(Pieces, First);
        for (Piece = First; Piece; Piece = va_arg(Pieces, PCWSTR))
        {
            SIZE_T PieceLength = wcslen(Piece);

            if (Out != Path)
                *Out++ = L'\\';
            RtlCopyMemory(Out, Piece, PieceLength * sizeof(WCHAR));
            Out += PieceLength;
        }
        va_end(Pieces);
        *Out = UNICODE_NULL;
        return Path;
    }

    LONG
    OpenIndex(
        _In_opt_ HKEY Store,
        _In_ PCWSTR Table,
        _In_ PCWSTR Index,
        _In_ PCWSTR Key,
        _Out_ PHKEY Entries)
    {
        PWSTR Path;
        LONG Status;

        *Entries = nullptr;
        if (!Store)
            return ERROR_SUCCESS;

        Path = JoinPath(Table, L"Index", Index, Key, nullptr);
        if (!Path)
            return ERROR_OUTOFMEMORY;
        Status = RegOpenKeyExW(Store, Path, 0, KEY_READ, Entries);
        AcFree(Path);
        if (Status == ERROR_FILE_NOT_FOUND)
        {
            *Entries = nullptr;
            return ERROR_SUCCESS;
        }
        return Status;
    }

    /* The id of the Position-th entry of an index key, ERROR_NO_MORE_ITEMS past the end */
    LONG
    IndexEntry(
        _In_opt_ HKEY Entries,
        _In_ DWORD Position,
        _Out_ PULONG64 Id)
    {
        WCHAR Name[AC_ID_CHARS];
        DWORD Length = RTL_NUMBER_OF(Name);
        LONG Status;

        *Id = 0;
        if (!Entries)
            return ERROR_NO_MORE_ITEMS;
        Status = RegEnumKeyExW(Entries, Position, Name, &Length, nullptr, nullptr, nullptr, nullptr);
        if (Status != ERROR_SUCCESS)
            return Status;
        return ParseId(Name, Id) ? ERROR_SUCCESS : ERROR_INVALID_DATA;
    }

    /* The user of the effective token, as the thread or process sees itself */
    LONG
    CurrentUserSid(
        _Outptr_ PSID *Sid)
    {
        BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
        PTOKEN_USER User = (PTOKEN_USER)Buffer;
        HANDLE Token;
        NTSTATUS Status;
        ULONG Length;

        Status = NtOpenThreadToken(NtCurrentThread(), TOKEN_QUERY, TRUE, &Token);
        if (Status == STATUS_NO_TOKEN)
            Status = NtOpenProcessToken(NtCurrentProcess(), TOKEN_QUERY, &Token);
        if (!NT_SUCCESS(Status))
            return (LONG)RtlNtStatusToDosError(Status);

        Status = NtQueryInformationToken(Token, TokenUser, Buffer, sizeof(Buffer), &Length);
        NtClose(Token);
        if (!NT_SUCCESS(Status))
            return (LONG)RtlNtStatusToDosError(Status);

        Length = RtlLengthSid(User->User.Sid);
        *Sid = AcAlloc(Length);
        if (!*Sid)
            return ERROR_OUTOFMEMORY;
        RtlCopySid(Length, *Sid, User->User.Sid);
        return ERROR_SUCCESS;
    }
}

LONG
AcStoreOpen(
    _Out_ PHKEY Store)
{
    LONG Status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, AC_STORE_ROOT, 0, KEY_READ, Store);

    /* No cache yet means nothing was ever deployed: every lookup comes back empty */
    if (Status == ERROR_FILE_NOT_FOUND)
    {
        *Store = nullptr;
        return ERROR_SUCCESS;
    }
    return Status;
}

LONG
AcStoreFind(
    _In_ HKEY Store,
    _In_ PCWSTR Table,
    _In_ PCWSTR Index,
    _In_ PCWSTR Key,
    _Out_ PULONG64 Id)
{
    HKEY Entries;
    LONG Status;

    *Id = 0;
    Status = OpenIndex(Store, Table, Index, Key, &Entries);
    if (Status != ERROR_SUCCESS)
        return Status;

    Status = IndexEntry(Entries, 0, Id);
    if (Entries)
        RegCloseKey(Entries);
    return (Status == ERROR_NO_MORE_ITEMS) ? ERROR_SUCCESS : Status;
}

LONG
AcStoreEnum(
    _In_ HKEY Store,
    _In_ PCWSTR Table,
    _In_ PCWSTR Index,
    _In_ PCWSTR Key,
    _In_ DWORD Position,
    _Out_ PULONG64 Id)
{
    HKEY Entries;
    LONG Status;

    *Id = 0;
    Status = OpenIndex(Store, Table, Index, Key, &Entries);
    if (Status != ERROR_SUCCESS)
        return Status;

    Status = IndexEntry(Entries, Position, Id);
    if (Entries)
        RegCloseKey(Entries);
    return Status;
}

LONG
AcStoreOpenRow(
    _In_ HKEY Store,
    _In_ PCWSTR Table,
    _In_ ULONG64 Id,
    _Out_ PHKEY Row)
{
    WCHAR Name[AC_ID_CHARS];
    PWSTR Path;
    LONG Status;

    *Row = nullptr;
    if (!Store)
        return ERROR_FILE_NOT_FOUND;

    FormatId(Id, Name);
    Path = JoinPath(Table, L"Data", Name, nullptr);
    if (!Path)
        return ERROR_OUTOFMEMORY;
    Status = RegOpenKeyExW(Store, Path, 0, KEY_READ, Row);
    AcFree(Path);
    return Status;
}

LONG
AcStoreReadString(
    _In_ HKEY Row,
    _In_ PCWSTR Name,
    _Outptr_result_maybenull_ PWSTR *Text)
{
    DWORD Type;
    DWORD Size;
    PWSTR Value;
    LONG Status;

    *Text = nullptr;
    Status = RegQueryValueExW(Row, Name, nullptr, &Type, nullptr, &Size);
    if (Status == ERROR_FILE_NOT_FOUND)
        return ERROR_SUCCESS;
    if (Status != ERROR_SUCCESS)
        return Status;

    /* REG_NONE stands for a null column */
    if (Type != REG_SZ && Type != REG_EXPAND_SZ)
        return ERROR_SUCCESS;

    Value = (PWSTR)AcAlloc(Size + sizeof(WCHAR));
    if (!Value)
        return ERROR_OUTOFMEMORY;
    Status = RegQueryValueExW(Row, Name, nullptr, &Type, (LPBYTE)Value, &Size);
    if (Status != ERROR_SUCCESS)
    {
        AcFree(Value);
        return Status;
    }
    Value[Size / sizeof(WCHAR)] = UNICODE_NULL;
    *Text = Value;
    return ERROR_SUCCESS;
}

LONG
AcStoreReadDword(
    _In_ HKEY Row,
    _In_ PCWSTR Name,
    _Out_ PDWORD Data)
{
    DWORD Size = sizeof(*Data);
    DWORD Type;
    LONG Status;

    *Data = 0;
    Status = RegQueryValueExW(Row, Name, nullptr, &Type, (LPBYTE)Data, &Size);
    if (Status == ERROR_SUCCESS && Type != REG_DWORD)
    {
        *Data = 0;
        return ERROR_INVALID_DATA;
    }
    return Status;
}

LONG
AcStoreReadPackage(
    _In_ HKEY Store,
    _In_ ULONG64 Id,
    _Out_ PAC_PACKAGE_ROW Package)
{
    HKEY Row;
    LONG Status;

    RtlZeroMemory(Package, sizeof(*Package));
    Status = AcStoreOpenRow(Store, L"Package", Id, &Row);
    if (Status != ERROR_SUCCESS)
        return Status;

    Package->Id = Id;
    Status = AcStoreReadString(Row, L"PackageFullName", &Package->FullName);
    if (Status == ERROR_SUCCESS)
        Status = AcStoreReadDword(Row, L"PackageFamily", &Package->Family);
    if (Status == ERROR_SUCCESS)
        Status = AcStoreReadDword(Row, L"PackageType", &Package->Type);
    if (Status == ERROR_SUCCESS)
        Status = AcStoreReadDword(Row, L"Flags", &Package->Flags);
    if (Status == ERROR_SUCCESS)
        Status = AcStoreReadDword(Row, L"Flags2", &Package->Flags2);
    if (Status == ERROR_SUCCESS)
        Status = AcStoreReadDword(Row, L"PackageOrigin", &Package->Origin);
    if (Status == ERROR_SUCCESS)
        Status = AcStoreReadString(Row, L"InstalledLocation", &Package->InstalledLocation);
    if (Status == ERROR_SUCCESS)
        Status = AcStoreReadString(Row, L"MutableLink", &Package->MutableLink);
    RegCloseKey(Row);

    if (Status != ERROR_SUCCESS)
        AcStoreFreePackage(Package);
    return Status;
}

VOID
AcStoreFreePackage(
    _Inout_ PAC_PACKAGE_ROW Package)
{
    AcFree(Package->FullName);
    AcFree(Package->InstalledLocation);
    AcFree(Package->MutableLink);
    RtlZeroMemory(Package, sizeof(*Package));
}

LONG
AcStoreFindUser(
    _In_ HKEY Store,
    _In_opt_ PSID Sid,
    _Out_ PULONG64 User)
{
    UNICODE_STRING Text;
    PSID Current = nullptr;
    NTSTATUS Status;
    LONG Error;

    *User = 0;
    if (!Sid)
    {
        Error = CurrentUserSid(&Current);
        if (Error != ERROR_SUCCESS)
            return Error;
        Sid = Current;
    }

    Status = RtlConvertSidToUnicodeString(&Text, Sid, TRUE);
    AcFree(Current);
    if (!NT_SUCCESS(Status))
        return (LONG)RtlNtStatusToDosError(Status);

    Error = AcStoreFind(Store, L"User", L"UserSid", Text.Buffer, User);
    RtlFreeUnicodeString(&Text);
    return Error;
}

LONG
AcStoreIsRegistered(
    _In_ HKEY Store,
    _In_ ULONG64 User,
    _In_ ULONG64 Package,
    _Out_ PBOOLEAN Registered)
{
    WCHAR Key[2 * AC_ID_CHARS];
    ULONG Used;
    ULONG64 Id;
    LONG Status;

    Used = FormatId(User, Key);
    Key[Used++] = L'^';
    FormatId(Package, Key + Used);

    Status = AcStoreFind(Store, L"PackageUser", L"UserAndPackage", Key, &Id);
    *Registered = (Status == ERROR_SUCCESS && Id != 0);
    return Status;
}

LONG
AcStoreReadPublisher(
    _In_ HKEY Store,
    _In_ DWORD Family,
    _Outptr_result_maybenull_ PWSTR *Publisher)
{
    HKEY Row;
    LONG Status;

    *Publisher = nullptr;
    Status = AcStoreOpenRow(Store, L"PackageFamily", Family, &Row);
    if (Status != ERROR_SUCCESS)
        return Status;
    Status = AcStoreReadString(Row, L"Publisher", Publisher);
    RegCloseKey(Row);
    return Status;
}

VOID
AcStoreFormatId(
    _In_ ULONG64 Id,
    _Out_writes_(AC_ID_CHARS) PWSTR Text)
{
    FormatId(Id, Text);
}

LONG
AcStoreReadQword(
    _In_ HKEY Row,
    _In_ PCWSTR Name,
    _Out_ PULONG64 Data)
{
    DWORD Size = sizeof(*Data);
    DWORD Type;
    LONG Status;

    *Data = 0;
    Status = RegQueryValueExW(Row, Name, nullptr, &Type, (LPBYTE)Data, &Size);
    if (Status == ERROR_SUCCESS && Type != REG_QWORD)
    {
        *Data = 0;
        return ERROR_INVALID_DATA;
    }
    return Status;
}

LONG
AcStoreOpenForWrite(
    _Out_ PHKEY Store)
{
    return RegCreateKeyExW(HKEY_LOCAL_MACHINE, AC_STORE_ROOT, 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, Store, nullptr);
}

LONG
AcStoreNewRow(
    _In_ HKEY Store,
    _In_ PCWSTR Table,
    _Out_ PULONG64 Id,
    _Out_ PHKEY Row)
{
    WCHAR Name[AC_ID_CHARS];
    ULONG64 Highest = 0;
    HKEY Data;
    PWSTR Path;
    LONG Status;

    *Id = 0;
    *Row = nullptr;
    Path = JoinPath(Table, L"Data", nullptr);
    if (!Path)
        return ERROR_OUTOFMEMORY;
    Status = RegCreateKeyExW(Store, Path, 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &Data, nullptr);
    AcFree(Path);
    if (Status != ERROR_SUCCESS)
        return Status;

    /* A new row takes the id after the highest one in use, as appxdeploy and the database do */
    for (DWORD Position = 0;; Position++)
    {
        DWORD Length = RTL_NUMBER_OF(Name);
        ULONG64 Existing;

        Status = RegEnumKeyExW(Data, Position, Name, &Length, nullptr, nullptr, nullptr, nullptr);
        if (Status == ERROR_NO_MORE_ITEMS)
            break;
        if (Status == ERROR_MORE_DATA)
            continue;
        if (Status != ERROR_SUCCESS)
        {
            RegCloseKey(Data);
            return Status;
        }
        if (ParseId(Name, &Existing) && Existing > Highest)
            Highest = Existing;
    }

    FormatId(Highest + 1, Name);
    Status = RegCreateKeyExW(Data, Name, 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, Row, nullptr);
    RegCloseKey(Data);
    if (Status == ERROR_SUCCESS)
        *Id = Highest + 1;
    return Status;
}

LONG
AcStoreDeleteRow(
    _In_ HKEY Store,
    _In_ PCWSTR Table,
    _In_ ULONG64 Id)
{
    WCHAR Name[AC_ID_CHARS];
    PWSTR Path;
    LONG Status;

    FormatId(Id, Name);
    Path = JoinPath(Table, L"Data", Name, nullptr);
    if (!Path)
        return ERROR_OUTOFMEMORY;
    Status = RegDeleteTreeW(Store, Path);
    AcFree(Path);
    return (Status == ERROR_FILE_NOT_FOUND) ? ERROR_SUCCESS : Status;
}

LONG
AcStoreAddIndex(
    _In_ HKEY Store,
    _In_ PCWSTR Table,
    _In_ PCWSTR Index,
    _In_ PCWSTR Key,
    _In_ ULONG64 Id)
{
    WCHAR Name[AC_ID_CHARS];
    HKEY Entry;
    PWSTR Path;
    LONG Status;

    FormatId(Id, Name);
    Path = JoinPath(Table, L"Index", Index, Key, Name, nullptr);
    if (!Path)
        return ERROR_OUTOFMEMORY;
    Status = RegCreateKeyExW(Store, Path, 0, nullptr, 0, KEY_READ, nullptr, &Entry, nullptr);
    AcFree(Path);
    if (Status == ERROR_SUCCESS)
        RegCloseKey(Entry);
    return Status;
}

LONG
AcStoreRemoveIndex(
    _In_ HKEY Store,
    _In_ PCWSTR Table,
    _In_ PCWSTR Index,
    _In_ PCWSTR Key,
    _In_ ULONG64 Id)
{
    WCHAR Name[AC_ID_CHARS];
    DWORD SubKeys = 0;
    HKEY Entries;
    PWSTR Path;
    LONG Status;

    Path = JoinPath(Table, L"Index", Index, Key, nullptr);
    if (!Path)
        return ERROR_OUTOFMEMORY;
    Status = RegOpenKeyExW(Store, Path, 0, KEY_READ | KEY_WRITE, &Entries);
    if (Status != ERROR_SUCCESS)
    {
        AcFree(Path);
        return (Status == ERROR_FILE_NOT_FOUND) ? ERROR_SUCCESS : Status;
    }

    FormatId(Id, Name);
    Status = RegDeleteKeyW(Entries, Name);
    if (Status == ERROR_FILE_NOT_FOUND)
        Status = ERROR_SUCCESS;
    if (Status == ERROR_SUCCESS)
        Status = RegQueryInfoKeyW(Entries, nullptr, nullptr, nullptr, &SubKeys, nullptr, nullptr, nullptr,
                                  nullptr, nullptr, nullptr, nullptr);
    RegCloseKey(Entries);

    /* An index key without entries goes too */
    if (Status == ERROR_SUCCESS && !SubKeys)
        Status = RegDeleteKeyW(Store, Path);
    AcFree(Path);
    return Status;
}

LONG
AcStoreAddUser(
    _In_ HKEY Store,
    _In_opt_ PSID Sid,
    _Out_ PULONG64 User)
{
    UNICODE_STRING Text;
    PSID Current = nullptr;
    NTSTATUS Status;
    HKEY Row;
    LONG Error;

    Error = AcStoreFindUser(Store, Sid, User);
    if (Error != ERROR_SUCCESS || *User)
        return Error;

    if (!Sid)
    {
        Error = CurrentUserSid(&Current);
        if (Error != ERROR_SUCCESS)
            return Error;
        Sid = Current;
    }
    Status = RtlConvertSidToUnicodeString(&Text, Sid, TRUE);
    AcFree(Current);
    if (!NT_SUCCESS(Status))
        return (LONG)RtlNtStatusToDosError(Status);

    Error = AcStoreNewRow(Store, L"User", User, &Row);
    if (Error == ERROR_SUCCESS)
    {
        Error = RegSetValueExW(Row, L"UserSid", 0, REG_SZ, (const BYTE *)Text.Buffer, Text.Length + sizeof(WCHAR));
        RegCloseKey(Row);
    }
    if (Error == ERROR_SUCCESS)
        Error = AcStoreAddIndex(Store, L"User", L"UserSid", Text.Buffer, *User);
    RtlFreeUnicodeString(&Text);
    return Error;
}
