/*
 * PROJECT:     ReactOS AppModel Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Package extensions, ProgIds and protocols
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"
#include <wchar.h>
#include <strsafe.h>

/*
 * The package repository under the machine classes:
 *   Packages\<full name>\<AUMID>\<category>\<extension name>   values ACID, DisplayName, ...
 *   Extensions\<category>\<extension name>\<ProgId>            one empty value per owning full name
 *   Extensions\ProgIDs\<ProgId>                                one empty value per owning full name
 */
#define AC_REPOSITORY_KEY   L"SOFTWARE\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\PackageRepository"
#define AC_READ_ACCESS      (KEY_READ | KEY_WOW64_64KEY)
#define AC_WRITE_ACCESS     (KEY_WRITE | KEY_WOW64_64KEY)

/* Registry key names are at most 255 characters */
#define AC_KEY_NAME_CHARS   256

namespace
{
    /* Serializes the ProgId bookkeeping of AddExtensionProgId and RemoveExtensionProgIds */
    SRWLOCK ProgIdLock = SRWLOCK_INIT;

    const WCHAR ProtocolCategory[] = L"windows.protocol";
    const WCHAR FileTypeCategory[] = L"windows.fileTypeAssociation";

    BOOLEAN
    SameText(
        _In_ PCWSTR First,
        _In_ PCWSTR Second)
    {
        UNICODE_STRING Left;
        UNICODE_STRING Right;

        RtlInitUnicodeString(&Left, First);
        RtlInitUnicodeString(&Right, Second);
        return RtlEqualUnicodeString(&Left, &Right, TRUE);
    }

    /* "windows.file" is short for the file type association category */
    PCWSTR
    NormalizeCategory(
        _In_opt_ PCWSTR Category)
    {
        if (!Category)
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            return nullptr;
        }
        return SameText(Category, L"windows.file") ? FileTypeCategory : Category;
    }

    BOOLEAN
    IsSupportedCategory(
        _In_opt_ PCWSTR Category)
    {
        return Category && (SameText(Category, ProtocolCategory) || SameText(Category, FileTypeCategory));
    }

    BOOLEAN
    IsFullName(
        _In_opt_ PCWSTR FullName)
    {
        AC_FULL_NAME Parts;

        return FullName && AcParseFullName(FullName, &Parts) == ERROR_SUCCESS;
    }

    BOOLEAN
    IsAumid(
        _In_opt_ PCWSTR Aumid)
    {
        UINT32 Family = 0;
        UINT32 Application = 0;
        LONG Error;

        if (!Aumid)
            return FALSE;
        Error = ParseApplicationUserModelId(Aumid, &Family, nullptr, &Application, nullptr);
        return Error == ERROR_SUCCESS || Error == ERROR_INSUFFICIENT_BUFFER;
    }

    /* The repository root joined with Pieces, up to the first null piece */
    HRESULT
    RepositoryPath(
        _In_reads_(Count) const PCWSTR *Pieces,
        _In_ ULONG Count,
        _Outptr_ PWSTR *Path)
    {
        SIZE_T Length = RTL_NUMBER_OF(AC_REPOSITORY_KEY);
        ULONG Used;
        PWSTR Out;

        *Path = nullptr;
        for (Used = 0; Used < Count && Pieces[Used]; Used++)
            Length += wcslen(Pieces[Used]) + 1;

        Out = (PWSTR)AcAlloc(Length * sizeof(WCHAR));
        if (!Out)
            return E_OUTOFMEMORY;
        StringCchCopyW(Out, Length, AC_REPOSITORY_KEY);
        for (ULONG Index = 0; Index < Used; Index++)
        {
            StringCchCatW(Out, Length, L"\\");
            StringCchCatW(Out, Length, Pieces[Index]);
        }
        *Path = Out;
        return S_OK;
    }

    HRESULT
    PackagePath(
        _In_ PCWSTR FullName,
        _In_opt_ PCWSTR Aumid,
        _In_opt_ PCWSTR Category,
        _In_opt_ PCWSTR Name,
        _Outptr_ PWSTR *Path)
    {
        const PCWSTR Pieces[] = { L"Packages", FullName, Aumid, Category, Name };

        return RepositoryPath(Pieces, RTL_NUMBER_OF(Pieces), Path);
    }

    HRESULT
    OpenKey(
        _In_ HKEY Parent,
        _In_ PCWSTR Path,
        _In_ REGSAM Access,
        _Out_ PHKEY Key)
    {
        LONG Error = RegOpenKeyExW(Parent, Path, 0, Access, Key);

        if (Error != ERROR_SUCCESS)
            *Key = nullptr;
        return HRESULT_FROM_WIN32(Error);
    }

    HRESULT
    CreateKey(
        _In_ HKEY Parent,
        _In_ PCWSTR Path,
        _In_ REGSAM Access,
        _Out_ PHKEY Key)
    {
        LONG Error = RegCreateKeyExW(Parent, Path, 0, nullptr, 0, Access, nullptr, Key, nullptr);

        if (Error != ERROR_SUCCESS)
            *Key = nullptr;
        return HRESULT_FROM_WIN32(Error);
    }

    VOID
    CloseKey(
        _In_opt_ HKEY Key)
    {
        if (Key)
            RegCloseKey(Key);
    }

    HRESULT
    EnumKey(
        _In_ HKEY Key,
        _In_ DWORD Index,
        _Out_writes_(AC_KEY_NAME_CHARS) PWSTR Name)
    {
        DWORD Length = AC_KEY_NAME_CHARS;

        return HRESULT_FROM_WIN32(RegEnumKeyExW(Key, Index, Name, &Length, nullptr, nullptr, nullptr, nullptr));
    }

    /* Reads a string into a caller buffer of Length characters, terminating it if it fits */
    HRESULT
    ReadString(
        _In_ HKEY Key,
        _In_ PCWSTR Name,
        _In_ UINT32 Length,
        _Out_writes_(Length) PWSTR Buffer)
    {
        DWORD Size = Length * sizeof(WCHAR);
        DWORD Chars;
        LONG Error;

        Error = RegQueryValueExW(Key, Name, nullptr, nullptr, (LPBYTE)Buffer, &Size);
        if (Error != ERROR_SUCCESS && Error != ERROR_MORE_DATA)
            return HRESULT_FROM_WIN32(Error);
        if (Size & 1)
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

        Chars = Size / sizeof(WCHAR);
        if (Chars && Error == ERROR_SUCCESS && Buffer[Chars - 1])
        {
            if (Chars + 1 > Length)
                Error = ERROR_MORE_DATA;
            else
                Buffer[Chars] = UNICODE_NULL;
        }
        return HRESULT_FROM_WIN32(Error);
    }

    /* Reads a whole string value into a new buffer */
    HRESULT
    ReadStringAlloc(
        _In_ HKEY Key,
        _In_ PCWSTR Name,
        _Outptr_ PWSTR *Text)
    {
        DWORD Type;
        DWORD Size = 0;
        PWSTR Value;
        LONG Error;

        *Text = nullptr;
        Error = RegQueryValueExW(Key, Name, nullptr, &Type, nullptr, &Size);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);
        if (Type != REG_NONE && Type != REG_SZ && Type != REG_EXPAND_SZ && Type != REG_MULTI_SZ)
            return HRESULT_FROM_WIN32(ERROR_DATATYPE_MISMATCH);
        if (Size & 1)
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

        Value = (PWSTR)AcAlloc(Size + sizeof(WCHAR));
        if (!Value)
            return E_OUTOFMEMORY;
        Error = RegQueryValueExW(Key, Name, nullptr, &Type, (LPBYTE)Value, &Size);
        if (Error != ERROR_SUCCESS)
        {
            AcFree(Value);
            return HRESULT_FROM_WIN32(Error);
        }
        Value[Size / sizeof(WCHAR)] = UNICODE_NULL;
        *Text = Value;
        return S_OK;
    }

    /* Keeps the first failure, like an accumulating HRESULT */
    VOID
    KeepResult(
        _Inout_ HRESULT *Result,
        _In_ HRESULT Status)
    {
        if (SUCCEEDED(*Result))
            *Result = Status;
    }

    /* Key paths below Extensions that RemoveExtensionProgIds deletes once the sweep is done */
    typedef struct _AC_PATH_LIST
    {
        PWSTR *Items;
        ULONG Count;
        ULONG Capacity;
    } AC_PATH_LIST, *PAC_PATH_LIST;

    HRESULT
    AddPath(
        _Inout_ PAC_PATH_LIST List,
        _In_ PCWSTR First,
        _In_ PCWSTR Second,
        _In_opt_ PCWSTR Third)
    {
        SIZE_T Length = wcslen(First) + 1 + wcslen(Second) + 1 + (Third ? wcslen(Third) + 1 : 0);
        PWSTR Path;

        if (List->Count == List->Capacity)
        {
            ULONG Capacity = List->Capacity ? List->Capacity * 2 : 16;
            PWSTR *Items = (PWSTR *)AcAlloc(Capacity * sizeof(*Items));

            if (!Items)
                return E_OUTOFMEMORY;
            if (List->Count)
                RtlCopyMemory(Items, List->Items, List->Count * sizeof(*Items));
            AcFree(List->Items);
            List->Items = Items;
            List->Capacity = Capacity;
        }

        Path = (PWSTR)AcAlloc(Length * sizeof(WCHAR));
        if (!Path)
            return E_OUTOFMEMORY;
        StringCchCopyW(Path, Length, First);
        StringCchCatW(Path, Length, L"\\");
        StringCchCatW(Path, Length, Second);
        if (Third)
        {
            StringCchCatW(Path, Length, L"\\");
            StringCchCatW(Path, Length, Third);
        }
        List->Items[List->Count] = Path;
        List->Count += 1;
        return S_OK;
    }

    VOID
    TruncatePaths(
        _Inout_ PAC_PATH_LIST List,
        _In_ ULONG Count)
    {
        while (List->Count > Count)
        {
            List->Count -= 1;
            AcFree(List->Items[List->Count]);
        }
    }

    /* Drops FullName from the owners of Parent\SubKey and tells whether nothing is left in it */
    HRESULT
    DropOwner(
        _In_ HKEY Parent,
        _In_ PCWSTR SubKey,
        _In_ PCWSTR FullName,
        _Out_ PBOOLEAN Empty)
    {
        DWORD SubKeys = 0;
        DWORD Values = 0;
        HKEY Key;
        HRESULT Status;
        LONG Error;

        *Empty = FALSE;
        Status = OpenKey(Parent, SubKey, KEY_READ | KEY_SET_VALUE | KEY_CREATE_SUB_KEY | KEY_WOW64_64KEY, &Key);
        if (FAILED(Status))
            return Status;

        Error = RegDeleteValueW(Key, FullName);
        if (Error != ERROR_SUCCESS && Error != ERROR_FILE_NOT_FOUND && Error != ERROR_PATH_NOT_FOUND)
        {
            RegCloseKey(Key);
            return HRESULT_FROM_WIN32(Error);
        }

        Error = RegQueryInfoKeyW(Key, nullptr, nullptr, nullptr, &SubKeys, nullptr, nullptr, &Values, nullptr, nullptr, nullptr, nullptr);
        RegCloseKey(Key);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);
        *Empty = (SubKeys + Values == 0);
        return S_OK;
    }

    /* Extensions\ProgIDs\<ProgId> */
    VOID
    SweepProgIds(
        _In_ HKEY Extensions,
        _In_ PCWSTR FullName,
        _Inout_ PAC_PATH_LIST List,
        _Inout_ HRESULT *Result)
    {
        WCHAR ProgId[AC_KEY_NAME_CHARS];
        BOOLEAN Empty;
        HKEY Key;
        HRESULT Status;

        Status = OpenKey(Extensions, L"ProgIDs", AC_READ_ACCESS, &Key);
        if (FAILED(Status))
        {
            KeepResult(Result, Status);
            return;
        }

        for (DWORD Index = 0;; Index++)
        {
            Status = EnumKey(Key, Index, ProgId);
            if (FAILED(Status))
                break;
            Status = DropOwner(Key, ProgId, FullName, &Empty);
            if (SUCCEEDED(Status) && Empty)
                Status = AddPath(List, L"ProgIDs", ProgId, nullptr);
            KeepResult(Result, Status);
        }
        if (Status != HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS))
            KeepResult(Result, Status);
        RegCloseKey(Key);
    }

    /* Extensions\<category>\<name>\<ProgId>; a name whose every ProgId goes is deleted whole */
    HRESULT
    SweepName(
        _In_ HKEY CategoryKey,
        _In_ PCWSTR Category,
        _In_ PCWSTR Name,
        _In_ PCWSTR FullName,
        _Inout_ PAC_PATH_LIST List,
        _Inout_ HRESULT *Result)
    {
        WCHAR ProgId[AC_KEY_NAME_CHARS];
        ULONG Dropped = 0;
        DWORD SubKeys = 0;
        BOOLEAN Empty;
        HKEY Key;
        HRESULT Status;
        LONG Error;

        Status = OpenKey(CategoryKey, Name, AC_READ_ACCESS, &Key);
        if (FAILED(Status))
            return Status;

        for (DWORD Index = 0;; Index++)
        {
            Status = EnumKey(Key, Index, ProgId);
            if (FAILED(Status))
                break;
            Status = DropOwner(Key, ProgId, FullName, &Empty);
            if (SUCCEEDED(Status) && Empty)
            {
                Status = AddPath(List, Category, Name, ProgId);
                if (SUCCEEDED(Status))
                    Dropped += 1;
            }
            KeepResult(Result, Status);
        }
        if (Status != HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS))
            KeepResult(Result, Status);

        Error = RegQueryInfoKeyW(Key, nullptr, nullptr, nullptr, &SubKeys, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
        RegCloseKey(Key);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);
        if (SubKeys && SubKeys != Dropped)
            return S_OK;

        TruncatePaths(List, List->Count - Dropped);
        return AddPath(List, Category, Name, nullptr);
    }

    VOID
    SweepCategory(
        _In_ HKEY Extensions,
        _In_ PCWSTR Category,
        _In_ PCWSTR FullName,
        _Inout_ PAC_PATH_LIST List,
        _Inout_ HRESULT *Result)
    {
        WCHAR Name[AC_KEY_NAME_CHARS];
        HKEY Key;
        HRESULT Status;

        Status = OpenKey(Extensions, Category, AC_READ_ACCESS, &Key);
        if (FAILED(Status))
        {
            KeepResult(Result, Status);
            return;
        }

        for (DWORD Index = 0;; Index++)
        {
            Status = EnumKey(Key, Index, Name);
            if (FAILED(Status))
                break;
            KeepResult(Result, SweepName(Key, Category, Name, FullName, List, Result));
        }
        if (Status != HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS))
            KeepResult(Result, Status);
        RegCloseKey(Key);
    }
}

extern "C"
HRESULT
WINAPI
AddExtensionProgId(
    _In_ PCWSTR packageFullName,
    _In_ PCWSTR category,
    _In_ PCWSTR name,
    _In_ PCWSTR progId)
{
    const PCWSTR Pieces[] = { L"Extensions" };
    HKEY Extensions = nullptr;
    HKEY CategoryKey = nullptr;
    HKEY NameKey = nullptr;
    HKEY Entry = nullptr;
    HKEY ProgIds = nullptr;
    HKEY Owners = nullptr;
    BOOLEAN Added = FALSE;
    PWSTR Path;
    HRESULT Status;
    LONG Error;

    if (!IsFullName(packageFullName) || !category || !*category || !name || !*name || !progId || !*progId)
        return E_INVALIDARG;

    Status = RepositoryPath(Pieces, RTL_NUMBER_OF(Pieces), &Path);
    if (FAILED(Status))
        return Status;
    Status = CreateKey(HKEY_LOCAL_MACHINE, Path, AC_WRITE_ACCESS, &Extensions);
    AcFree(Path);
    if (FAILED(Status))
        return Status;
    Status = CreateKey(Extensions, category, AC_WRITE_ACCESS, &CategoryKey);
    if (FAILED(Status))
    {
        RegCloseKey(Extensions);
        return Status;
    }

    AcquireSRWLockExclusive(&ProgIdLock);
    Status = CreateKey(CategoryKey, name, AC_WRITE_ACCESS, &NameKey);
    if (SUCCEEDED(Status))
        Status = CreateKey(NameKey, progId, KEY_READ | AC_WRITE_ACCESS, &Entry);
    if (SUCCEEDED(Status))
        Status = CreateKey(Extensions, L"ProgIDs", AC_WRITE_ACCESS, &ProgIds);
    if (SUCCEEDED(Status))
        Status = CreateKey(ProgIds, progId, KEY_READ | AC_WRITE_ACCESS, &Owners);
    if (FAILED(Status))
        goto Done;

    /* The package owns the ProgId under its extension name... */
    Error = RegQueryValueExW(Entry, packageFullName, nullptr, nullptr, nullptr, nullptr);
    if (Error == ERROR_FILE_NOT_FOUND || Error == ERROR_PATH_NOT_FOUND)
    {
        Error = RegSetValueExW(Entry, packageFullName, 0, REG_SZ, nullptr, 0);
        Added = (Error == ERROR_SUCCESS);
    }
    else if (Error == ERROR_MORE_DATA)
    {
        Error = ERROR_SUCCESS;
    }
    Status = HRESULT_FROM_WIN32(Error);
    if (FAILED(Status))
        goto Done;

    /* ...and in the list of all ProgIds */
    Error = RegQueryValueExW(Owners, packageFullName, nullptr, nullptr, nullptr, nullptr);
    if (Error == ERROR_FILE_NOT_FOUND || Error == ERROR_PATH_NOT_FOUND)
        Error = RegSetValueExW(Owners, packageFullName, 0, REG_SZ, nullptr, 0);
    else if (Error == ERROR_MORE_DATA)
        Error = ERROR_SUCCESS;
    Status = HRESULT_FROM_WIN32(Error);

    /* Half a registration is undone */
    if (FAILED(Status) && Added)
        RegDeleteValueW(Entry, packageFullName);

Done:
    CloseKey(Owners);
    CloseKey(ProgIds);
    CloseKey(Entry);
    CloseKey(NameKey);
    ReleaseSRWLockExclusive(&ProgIdLock);
    CloseKey(CategoryKey);
    CloseKey(Extensions);
    return Status;
}

extern "C"
HRESULT
WINAPI
RemoveExtensionProgIds(
    _In_ PCWSTR packageFullName)
{
    const PCWSTR Pieces[] = { L"Extensions" };
    WCHAR Name[AC_KEY_NAME_CHARS];
    AC_PATH_LIST List = { nullptr, 0, 0 };
    HRESULT Result = S_OK;
    HKEY Extensions;
    PWSTR Path;
    HRESULT Status;

    if (!IsFullName(packageFullName))
        return E_INVALIDARG;

    Status = RepositoryPath(Pieces, RTL_NUMBER_OF(Pieces), &Path);
    if (FAILED(Status))
        return Status;
    Status = OpenKey(HKEY_LOCAL_MACHINE, Path, AC_READ_ACCESS, &Extensions);
    AcFree(Path);
    if (Status == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || Status == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND))
        return S_OK;
    if (FAILED(Status))
        return Status;

    AcquireSRWLockExclusive(&ProgIdLock);
    for (DWORD Index = 0;; Index++)
    {
        Status = EnumKey(Extensions, Index, Name);
        if (FAILED(Status))
            break;
        if (SameText(Name, L"ProgIDs"))
            SweepProgIds(Extensions, packageFullName, &List, &Result);
        else
            SweepCategory(Extensions, Name, packageFullName, &List, &Result);
    }
    if (Status != HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS))
        KeepResult(&Result, Status);

    /* Keys left without owners go only after the walk, so it never sees them vanish */
    for (ULONG Index = 0; Index < List.Count; Index++)
        KeepResult(&Result, HRESULT_FROM_WIN32(RegDeleteTreeW(Extensions, List.Items[Index])));

    TruncatePaths(&List, 0);
    AcFree(List.Items);
    ReleaseSRWLockExclusive(&ProgIdLock);
    RegCloseKey(Extensions);
    return Result;
}

extern "C"
HRESULT
WINAPI
EnumerateExtensionNames(
    _In_ UINT32 index,
    _In_ PCWSTR packageFullName,
    _In_opt_ PCWSTR applicationUserModelId,
    _In_ PCWSTR category,
    _In_ UINT32 nameLength,
    _Out_writes_(nameLength) PWSTR name)
{
    WCHAR Found[AC_KEY_NAME_CHARS];
    PCWSTR Category = NormalizeCategory(category);
    PWSTR Path;
    HKEY Key;
    HRESULT Status;

    if (!IsFullName(packageFullName) || !IsSupportedCategory(Category) || !nameLength)
        return E_INVALIDARG;
    if (!name)
        return E_POINTER;

    Status = PackagePath(packageFullName, applicationUserModelId, Category, nullptr, &Path);
    if (FAILED(Status))
        return Status;
    Status = OpenKey(HKEY_LOCAL_MACHINE, Path, AC_READ_ACCESS, &Key);
    AcFree(Path);
    if (FAILED(Status))
        return Status;

    Status = EnumKey(Key, index, Found);
    if (SUCCEEDED(Status))
        Status = StringCchCopyW(name, nameLength, Found);
    RegCloseKey(Key);
    return Status;
}

extern "C"
HRESULT
WINAPI
IsOnDemandRegistrationSupportedForExtensionCategory(
    _In_ PCWSTR category,
    _Out_ BOOL *supported)
{
    if (!supported)
        return E_INVALIDARG;
    *supported = IsSupportedCategory(NormalizeCategory(category));
    return S_OK;
}

extern "C"
HRESULT
WINAPI
GetExtensionApplicationUserModelId(
    _In_ PCWSTR packageFullName,
    _In_ PCWSTR category,
    _In_ PCWSTR acid,
    _In_ UINT32 applicationUserModelIdLength,
    _Out_writes_(applicationUserModelIdLength) PWSTR applicationUserModelId)
{
    WCHAR Application[AC_KEY_NAME_CHARS];
    WCHAR Name[AC_KEY_NAME_CHARS];
    PCWSTR Category = NormalizeCategory(category);
    HKEY Package;
    PWSTR Path;
    HRESULT Status;

    if (!IsFullName(packageFullName) || !IsSupportedCategory(Category))
        return E_INVALIDARG;
    if (!acid)
        return E_POINTER;
    if (!*acid || !applicationUserModelIdLength)
        return E_INVALIDARG;
    if (!applicationUserModelId)
        return E_POINTER;

    Status = PackagePath(packageFullName, nullptr, nullptr, nullptr, &Path);
    if (FAILED(Status))
        return Status;
    Status = OpenKey(HKEY_LOCAL_MACHINE, Path, AC_READ_ACCESS, &Package);
    AcFree(Path);
    if (FAILED(Status))
        return Status;

    /* Every application's extension of the category, until one has the content id asked for */
    for (DWORD AppIndex = 0;; AppIndex++)
    {
        HKEY AppKey;
        HKEY CategoryKey;

        Status = EnumKey(Package, AppIndex, Application);
        if (FAILED(Status))
            break;
        Status = OpenKey(Package, Application, AC_READ_ACCESS, &AppKey);
        if (FAILED(Status))
            goto Done;
        Status = OpenKey(AppKey, Category, AC_READ_ACCESS, &CategoryKey);
        RegCloseKey(AppKey);
        if (FAILED(Status))
            goto Done;

        for (DWORD NameIndex = 0;; NameIndex++)
        {
            HKEY Extension;
            PWSTR Value;
            BOOLEAN Match;

            Status = EnumKey(CategoryKey, NameIndex, Name);
            if (FAILED(Status))
                break;
            Status = OpenKey(CategoryKey, Name, AC_READ_ACCESS, &Extension);
            if (FAILED(Status))
                break;
            Status = ReadStringAlloc(Extension, L"ACID", &Value);
            RegCloseKey(Extension);
            if (FAILED(Status))
                break;
            Match = SameText(Value, acid);
            AcFree(Value);
            if (Match)
            {
                RegCloseKey(CategoryKey);
                Status = StringCchCopyW(applicationUserModelId, applicationUserModelIdLength, Application);
                goto Done;
            }
        }
        RegCloseKey(CategoryKey);
        if (Status != HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS))
            goto Done;
    }

    if (Status == HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS))
        Status = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

Done:
    RegCloseKey(Package);
    return Status;
}

extern "C"
HRESULT
WINAPI
GetExtensionProperty(
    _In_ PCWSTR packageFullName,
    _In_ PCWSTR applicationUserModelId,
    _In_ PCWSTR category,
    _In_ PCWSTR extensionName,
    _In_ PCWSTR propertyName,
    _In_ UINT32 valueLength,
    _Out_writes_(valueLength) PWSTR value)
{
    PCWSTR Category = NormalizeCategory(category);
    PWSTR Path;
    HKEY Key;
    HRESULT Status;

    if (!IsFullName(packageFullName) || !IsAumid(applicationUserModelId))
        return E_INVALIDARG;

    /* App URI handlers have no properties here; this one answers with a plain error code */
    if (Category && SameText(Category, L"windows.appUriHandler") && !IsSupportedCategory(Category))
        return ERROR_INVALID_PARAMETER;
    if (!IsSupportedCategory(Category))
        return E_INVALIDARG;

    if (!extensionName)
        return E_POINTER;
    if (!*extensionName)
        return E_INVALIDARG;
    if (!propertyName)
        return E_POINTER;
    if (!*propertyName || !valueLength)
        return E_INVALIDARG;
    if (!value)
        return E_POINTER;

    Status = PackagePath(packageFullName, applicationUserModelId, Category, extensionName, &Path);
    if (FAILED(Status))
        return Status;
    Status = OpenKey(HKEY_LOCAL_MACHINE, Path, AC_READ_ACCESS, &Key);
    AcFree(Path);
    if (FAILED(Status))
        return Status;
    Status = ReadString(Key, propertyName, valueLength, value);
    RegCloseKey(Key);
    return Status;
}

extern "C"
HRESULT
WINAPI
GetExtensionProperty2(
    _In_ PCWSTR packageFullName,
    _In_ PCWSTR applicationUserModelId,
    _In_ PCWSTR category,
    _In_ PCWSTR extensionName,
    _In_ PCWSTR propertyName,
    _In_ UINT32 valueLength,
    _Out_writes_opt_(valueLength) PWSTR value,
    _Out_opt_ UINT32 *neededLength)
{
    PCWSTR Category = NormalizeCategory(category);
    DWORD Size;
    PWSTR Path;
    HRESULT Status;
    LONG Error;

    if (!IsFullName(packageFullName) || !IsAumid(applicationUserModelId) || !IsSupportedCategory(Category))
        return E_INVALIDARG;
    if (!extensionName)
        return E_POINTER;
    if (!*extensionName)
        return E_INVALIDARG;
    if (!propertyName)
        return E_POINTER;
    if (!*propertyName || !value != !valueLength)
        return E_INVALIDARG;

    Status = PackagePath(packageFullName, applicationUserModelId, Category, extensionName, &Path);
    if (FAILED(Status))
        return Status;

    /* The needed length counts the terminator, also when the buffer is too small */
    Size = valueLength * sizeof(WCHAR);
    Error = RegGetValueW(HKEY_LOCAL_MACHINE, Path, propertyName, RRF_RT_REG_SZ, nullptr, value, &Size);
    AcFree(Path);
    if (Error != ERROR_SUCCESS && Error != ERROR_MORE_DATA)
        return HRESULT_FROM_WIN32(Error);
    if (neededLength)
        *neededLength = Size / sizeof(WCHAR);
    return HRESULT_FROM_WIN32(Error);
}

extern "C"
HRESULT
WINAPI
SetExtensionProperty(
    _In_ PCWSTR packageFullName,
    _In_ PCWSTR applicationUserModelId,
    _In_ PCWSTR category,
    _In_ PCWSTR extensionName,
    _In_ PCWSTR propertyName,
    _In_ PCWSTR value)
{
    PCWSTR Category = NormalizeCategory(category);
    PWSTR Path;
    HKEY Key;
    HRESULT Status;
    LONG Error;

    if (!IsFullName(packageFullName) || !IsAumid(applicationUserModelId) || !IsSupportedCategory(Category))
        return E_INVALIDARG;
    if (!extensionName)
        return E_POINTER;
    if (!*extensionName)
        return E_INVALIDARG;
    if (!propertyName)
        return E_POINTER;
    if (!*propertyName)
        return E_INVALIDARG;
    if (!value)
        return E_POINTER;

    Status = PackagePath(packageFullName, applicationUserModelId, Category, extensionName, &Path);
    if (FAILED(Status))
        return Status;
    Status = CreateKey(HKEY_LOCAL_MACHINE, Path, AC_WRITE_ACCESS, &Key);
    AcFree(Path);
    if (FAILED(Status))
        return Status;
    Error = RegSetValueExW(Key, propertyName, 0, REG_SZ, (const BYTE *)value, (DWORD)((wcslen(value) + 1) * sizeof(WCHAR)));
    RegCloseKey(Key);
    return HRESULT_FROM_WIN32(Error);
}

extern "C"
HRESULT
WINAPI
GetProtocolAumid(
    _In_ PCWSTR packageFullName,
    _In_ PCWSTR acid,
    _In_ UINT32 applicationUserModelIdLength,
    _Out_writes_(applicationUserModelIdLength) PWSTR applicationUserModelId)
{
    return GetExtensionApplicationUserModelId(packageFullName, ProtocolCategory, acid, applicationUserModelIdLength, applicationUserModelId);
}

extern "C"
HRESULT
WINAPI
GetProtocolProperty(
    _In_ PCWSTR packageFullName,
    _In_ PCWSTR applicationUserModelId,
    _In_ PCWSTR protocolName,
    _In_ PCWSTR propertyName,
    _In_ UINT32 valueLength,
    _Out_writes_(valueLength) PWSTR value)
{
    return GetExtensionProperty(packageFullName, applicationUserModelId, ProtocolCategory, protocolName, propertyName, valueLength, value);
}

extern "C"
HRESULT
WINAPI
SetProtocolProperty(
    _In_ PCWSTR packageFullName,
    _In_ PCWSTR applicationUserModelId,
    _In_ PCWSTR protocolName,
    _In_ PCWSTR propertyName,
    _In_ PCWSTR value)
{
    return SetExtensionProperty(packageFullName, applicationUserModelId, ProtocolCategory, protocolName, propertyName, value);
}

/* Windows 11 keeps these three as exports that are not implemented */
extern "C"
HRESULT
WINAPI
ExtensionProgIdExists(
    _In_ PCWSTR packageFullName,
    _In_ PCWSTR category,
    _In_ PCWSTR progId,
    _Out_ BOOL *exists)
{
    UNREFERENCED_PARAMETER(packageFullName);
    UNREFERENCED_PARAMETER(category);
    UNREFERENCED_PARAMETER(progId);
    UNREFERENCED_PARAMETER(exists);
    return E_NOTIMPL;
}

extern "C"
HRESULT
WINAPI
GetExtensionProgIds(
    _In_ PCWSTR packageFullName,
    _In_ PCWSTR category,
    _In_ PCWSTR name,
    _Inout_ UINT32 *bufferLength,
    _Out_writes_opt_(*bufferLength) PWSTR buffer,
    _Out_opt_ UINT32 *count)
{
    UNREFERENCED_PARAMETER(packageFullName);
    UNREFERENCED_PARAMETER(category);
    UNREFERENCED_PARAMETER(name);
    UNREFERENCED_PARAMETER(bufferLength);
    UNREFERENCED_PARAMETER(buffer);
    UNREFERENCED_PARAMETER(count);
    return E_NOTIMPL;
}

extern "C"
HRESULT
WINAPI
GetPackageFamilyNameFromProgId(
    _In_ PCWSTR progId,
    _Inout_ UINT32 *packageFamilyNameLength,
    _Out_writes_opt_(*packageFamilyNameLength) PWSTR packageFamilyName)
{
    UNREFERENCED_PARAMETER(progId);
    UNREFERENCED_PARAMETER(packageFamilyNameLength);
    UNREFERENCED_PARAMETER(packageFamilyName);
    return E_NOTIMPL;
}
