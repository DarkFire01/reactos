/*
 * PROJECT:     ReactOS AppModel Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     App state: the per package state folders and keys
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "state.hpp"
#include <wchar.h>

/*
 * A state space names one package family for one user. Everything it hands out is a path under
 * %LOCALAPPDATA%\Packages\<family>, under %PROGRAMDATA%\Packages\<family>\<sid> for the secure
 * part, or a key under HKEY_USERS\<sid>\...\AppModel\SystemAppData\<family>. Paths are worked out
 * on first use and kept until the space is closed.
 */

#define AC_PACKAGES_DIR     L"\\Packages\\"
#define AC_PUBLISHERS_DIR   L"\\Publishers\\"
#define AC_CHILD_DIR        L"\\AC\\#!"
#define AC_SETTINGS_DIR     L"\\Settings"
#define AC_APPDATA_DIR      L"\\AppData"
#define AC_SYSAPPDATA_DIR   L"\\SystemAppData"
#define AC_HIVE_FILE        L"\\Settings\\settings.dat"
#define AC_SHARED_DIR       L"\\SharedLocal"
#define AC_ROAMING_SUBKEY   L"\\PSR"
#define AC_USER_FOLDERS     L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\User Shell Folders"
#define AC_PROFILE_LIST     L"Software\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\"
#define AC_SYSAPPDATA_KEY   L"\\Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\SystemAppData\\"
#define AC_APPX_KEY         L"Software\\Microsoft\\Windows\\CurrentVersion\\Appx"
#define AC_VOLUMES_KEY      L"Software\\Microsoft\\Windows\\CurrentVersion\\Appx\\PackageVolumes\\"
#define AC_POLICY_KEY       L"SOFTWARE\\Policies\\Microsoft\\Windows\\CurrentVersion\\AppModel\\StateManager"
#define AC_SEPARATED_PREFIX L"OSDATA\\"

#define AC_CCH(Text)        (RTL_NUMBER_OF(Text) - 1)

/* What the roaming subkey grants the package itself */
#define AC_ROAMING_GRANT    KEY_QUERY_VALUE

/* Room the roaming subkey DACL needs for the package ACE */
#define AC_ACE_SLACK        0x50

namespace
{
    typedef struct _BUCKET
    {
        PCWSTR Folder;
        ULONG FolderLength;
        PCWSTR Locality;
    } BUCKET;

    const BUCKET Buckets[] =
    {
        { L"\\LocalState", 11, L"LocalState" },
        { L"\\RoamingState", 13, L"RoamingState" },
        { L"\\TempState", 10, L"TempState" },
        { L"\\LocalCache", 11, L"LocalCache" },
    };

    HRESULT
    FromStatus(
        _In_ NTSTATUS Status)
    {
        return HRESULT_FROM_WIN32(RtlNtStatusToDosError(Status));
    }

    HRESULT
    FromLastError(VOID)
    {
        DWORD Error = GetLastError();

        return HRESULT_FROM_WIN32(Error ? Error : ERROR_ASSERTION_FAILURE);
    }

    BOOL
    Finish(
        _In_ HRESULT Result)
    {
        SetLastError(LOWORD(Result));
        return SUCCEEDED(Result);
    }

    BOOLEAN
    IsBucket(
        _In_ DWORD Bucket)
    {
        return Bucket >= AC_BUCKET_LOCAL && Bucket <= AC_BUCKET_CACHE;
    }

    /* The usual length and buffer contract of the folder getters */
    HRESULT
    CheckBuffer(
        _In_opt_ PWSTR Path,
        _In_opt_ UINT32 *Length)
    {
        if (!Length)
            return E_INVALIDARG;
        if (*Length && !Path)
            return E_INVALIDARG;
        if (Path && !*Length)
            return E_INVALIDARG;
        return S_OK;
    }

    /* Appends Text to Path while it stays within Capacity characters, like a bounded cat */
    HRESULT
    Append(
        _Inout_updates_(Capacity + 1) PWSTR Path,
        _In_ SIZE_T Capacity,
        _Inout_ SIZE_T *Used,
        _In_ PCWSTR Text)
    {
        SIZE_T Length = wcslen(Text);

        if (*Used + Length > Capacity)
        {
            Length = Capacity - *Used;
            RtlCopyMemory(Path + *Used, Text, Length * sizeof(WCHAR));
            *Used = Capacity;
            Path[Capacity] = UNICODE_NULL;
            return HRESULT_FROM_WIN32(ERROR_MORE_DATA);
        }
        RtlCopyMemory(Path + *Used, Text, Length * sizeof(WCHAR));
        *Used += Length;
        Path[*Used] = UNICODE_NULL;
        return S_OK;
    }

    PWSTR
    Concat(
        _In_ PCWSTR First,
        _In_ PCWSTR Second)
    {
        SIZE_T FirstLength = wcslen(First);
        SIZE_T SecondLength = wcslen(Second);
        PWSTR Text = (PWSTR)AcAlloc((FirstLength + SecondLength + 1) * sizeof(WCHAR));

        if (!Text)
            return nullptr;
        RtlCopyMemory(Text, First, FirstLength * sizeof(WCHAR));
        RtlCopyMemory(Text + FirstLength, Second, (SecondLength + 1) * sizeof(WCHAR));
        return Text;
    }

    /* Stores a freshly built path unless another thread got there first */
    VOID
    Publish(
        _In_ PAC_STATE_SPACE State,
        _Inout_ PAC_STATE_PATH Slot,
        _In_ PWSTR Buffer,
        _In_ ULONG Length)
    {
        AcquireSRWLockExclusive(&State->Lock);
        if (!Slot->Buffer)
        {
            Slot->Buffer = Buffer;
            Slot->Length = Length;
            Buffer = nullptr;
        }
        ReleaseSRWLockExclusive(&State->Lock);
        AcFree(Buffer);
    }

    BOOLEAN
    Separated(VOID)
    {
        typedef BOOLEAN (NTAPI *PFN_SEPARATED)(VOID);
        PFN_SEPARATED Query;
        HMODULE Ntdll = GetModuleHandleW(L"ntdll.dll");

        if (!Ntdll)
            return FALSE;
        Query = (PFN_SEPARATED)GetProcAddress(Ntdll, "RtlIsStateSeparationEnabled");
        return Query ? Query() : FALSE;
    }

    /* HKLM paths move under OSDATA on a state separated system */
    PWSTR
    MachinePath(
        _In_ PCWSTR Path)
    {
        return Concat(Separated() ? AC_SEPARATED_PREFIX : L"", Path);
    }

    /* Reads a string value as stored, always terminated */
    LONG
    ReadString(
        _In_ HKEY Key,
        _In_ PCWSTR Name,
        _Outptr_ PWSTR *Text,
        _Out_ PULONG Length,
        _Out_opt_ PDWORD Type)
    {
        DWORD Size = 0;
        DWORD Kind;
        PWSTR Buffer = nullptr;
        LONG Error;

        *Text = nullptr;
        *Length = 0;
        for (;;)
        {
            Error = RegQueryValueExW(Key, Name, nullptr, &Kind, (LPBYTE)Buffer, &Size);
            if (Error != ERROR_MORE_DATA && (Error != ERROR_SUCCESS || Buffer))
                break;
            AcFree(Buffer);
            Buffer = (PWSTR)AcAlloc(Size + sizeof(WCHAR) * 2);
            if (!Buffer)
                return ERROR_OUTOFMEMORY;
        }
        if (Error != ERROR_SUCCESS)
        {
            AcFree(Buffer);
            return Error;
        }
        if (Size & 1)
        {
            AcFree(Buffer);
            return ERROR_INVALID_DATA;
        }

        Buffer[Size / sizeof(WCHAR)] = UNICODE_NULL;
        *Length = (ULONG)wcslen(Buffer);
        *Text = Buffer;
        if (Type)
            *Type = Kind;
        return ERROR_SUCCESS;
    }

    LONG
    Expand(
        _In_ PCWSTR Source,
        _Outptr_ PWSTR *Text,
        _Out_ PULONG Length)
    {
        DWORD Needed = ExpandEnvironmentStringsW(Source, nullptr, 0);
        PWSTR Buffer;

        *Text = nullptr;
        *Length = 0;
        if (!Needed)
            return GetLastError();
        Buffer = (PWSTR)AcAlloc(Needed * sizeof(WCHAR));
        if (!Buffer)
            return ERROR_OUTOFMEMORY;
        if (!ExpandEnvironmentStringsW(Source, Buffer, Needed))
        {
            AcFree(Buffer);
            return GetLastError();
        }
        *Text = Buffer;
        *Length = (ULONG)wcslen(Buffer);
        return ERROR_SUCCESS;
    }

    /* ProfileImagePath of the user, expanded */
    HRESULT
    ProfileFolder(
        _In_ PCWSTR Sid,
        _Outptr_ PWSTR *Path,
        _Out_ PULONG Length)
    {
        PWSTR KeyPath = Concat(AC_PROFILE_LIST, Sid);
        PWSTR Raw;
        ULONG RawLength;
        HKEY Key;
        LONG Error;

        *Path = nullptr;
        *Length = 0;
        if (!KeyPath)
            return E_OUTOFMEMORY;
        Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, KeyPath, 0, KEY_READ, &Key);
        AcFree(KeyPath);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);

        Error = ReadString(Key, L"ProfileImagePath", &Raw, &RawLength, nullptr);
        RegCloseKey(Key);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);
        Error = Expand(Raw, Path, Length);
        AcFree(Raw);
        return HRESULT_FROM_WIN32(Error);
    }

    /* The user's Local AppData folder, from User Shell Folders with %USERPROFILE% resolved */
    HRESULT
    LocalAppData(
        _In_ PCWSTR Sid,
        _Outptr_ PWSTR *Path,
        _Out_ PULONG Length)
    {
        PWSTR Value = nullptr;
        PWSTR Profile = nullptr;
        PWSTR Rest;
        PWSTR Joined;
        ULONG ValueLength;
        ULONG ProfileLength;
        ULONG RestLength;
        ULONG Total;
        DWORD Type;
        HKEY UserKey;
        HKEY Folders;
        HRESULT Result;
        LONG Error;

        *Path = nullptr;
        *Length = 0;
        Error = RegOpenKeyExW(HKEY_USERS, Sid, 0, KEY_READ, &UserKey);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);
        Error = RegOpenKeyExW(UserKey, AC_USER_FOLDERS, 0, KEY_READ, &Folders);
        RegCloseKey(UserKey);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);
        Error = ReadString(Folders, L"Local AppData", &Value, &ValueLength, &Type);
        RegCloseKey(Folders);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);

        if ((Type != REG_SZ && Type != REG_EXPAND_SZ) || !ValueLength)
        {
            AcFree(Value);
            return HRESULT_FROM_WIN32(ERROR_BAD_ENVIRONMENT);
        }

        /* An absolute folder is taken as it stands */
        Type = RtlDetermineDosPathNameType_U(Value);
        if (Type == RtlPathTypeUncAbsolute || Type == RtlPathTypeDriveAbsolute)
        {
            *Path = Value;
            *Length = ValueLength;
            return S_OK;
        }

        Result = ProfileFolder(Sid, &Profile, &ProfileLength);
        if (FAILED(Result) || !ProfileLength)
        {
            AcFree(Value);
            AcFree(Profile);
            return FAILED(Result) ? Result : HRESULT_FROM_WIN32(ERROR_BAD_ENVIRONMENT);
        }
        if (ValueLength < 13 || _wcsnicmp(Value, L"%USERPROFILE%", 13) != 0)
        {
            AcFree(Value);
            AcFree(Profile);
            return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
        }

        Rest = Value + 13;
        RestLength = ValueLength - 13;
        if (RestLength)
        {
            if (*Rest != L'\\')
            {
                AcFree(Value);
                AcFree(Profile);
                return HRESULT_FROM_WIN32(ERROR_BAD_ENVIRONMENT);
            }
            Rest += 1;
            RestLength -= 1;
        }

        /* Join the two halves with exactly one separator */
        if (ProfileLength && Profile[ProfileLength - 1] == L'\\')
            ProfileLength -= 1;
        Total = ProfileLength + (RestLength ? 1 + RestLength : 0);
        Joined = (PWSTR)AcAlloc((Total + 1) * sizeof(WCHAR));
        if (!Joined)
        {
            AcFree(Value);
            AcFree(Profile);
            return E_OUTOFMEMORY;
        }
        RtlCopyMemory(Joined, Profile, ProfileLength * sizeof(WCHAR));
        if (RestLength)
        {
            Joined[ProfileLength] = L'\\';
            RtlCopyMemory(Joined + ProfileLength + 1, Rest, RestLength * sizeof(WCHAR));
        }
        Joined[Total] = UNICODE_NULL;
        AcFree(Value);
        AcFree(Profile);
        *Path = Joined;
        *Length = Total;
        return S_OK;
    }

    /* Appends \AC\#!<moniker> for a child AppContainer */
    HRESULT
    AppendChild(
        _In_ PAC_STATE_SPACE State,
        _Inout_updates_(Capacity + 1) PWSTR Path,
        _In_ SIZE_T Capacity,
        _Inout_ SIZE_T *Used)
    {
        HRESULT Result;

        if (!State->ChildContainer)
            return S_OK;
        Result = Append(Path, Capacity, Used, AC_CHILD_DIR);
        if (SUCCEEDED(Result))
            Result = Append(Path, Capacity, Used, State->Moniker);
        return Result;
    }

    /* <Local AppData>\Packages\<family>, with the child part when WithChild is set */
    HRESULT
    BuildRoot(
        _In_ PAC_STATE_SPACE State,
        _In_ BOOLEAN WithChild,
        _Inout_ PAC_STATE_PATH Slot)
    {
        PWSTR Local;
        PWSTR Path;
        ULONG LocalLength;
        SIZE_T Capacity;
        SIZE_T Used = 0;
        HRESULT Result;

        Result = LocalAppData(State->UserSid, &Local, &LocalLength);
        if (FAILED(Result))
            return Result;

        Capacity = State->FamilyLength + LocalLength + AC_CCH(AC_PACKAGES_DIR);
        if (WithChild && State->ChildContainer)
            Capacity += 12;
        Path = (PWSTR)AcAlloc((Capacity + 1) * sizeof(WCHAR));
        if (!Path)
        {
            AcFree(Local);
            return E_OUTOFMEMORY;
        }
        Path[0] = UNICODE_NULL;

        Result = Append(Path, Capacity, &Used, Local);
        AcFree(Local);
        if (SUCCEEDED(Result))
            Result = Append(Path, Capacity, &Used, AC_PACKAGES_DIR);
        if (SUCCEEDED(Result))
            Result = Append(Path, Capacity, &Used, State->Family);
        if (SUCCEEDED(Result) && WithChild)
            Result = AppendChild(State, Path, Capacity, &Used);
        if (FAILED(Result))
        {
            AcFree(Path);
            return Result;
        }
        Publish(State, Slot, Path, (ULONG)Capacity);
        return S_OK;
    }

    HRESULT
    PackageRoot(
        _In_ PAC_STATE_SPACE State,
        _Outptr_ PAC_STATE_PATH *Path)
    {
        HRESULT Result = S_OK;

        if (!State->Root.Buffer)
            Result = BuildRoot(State, TRUE, &State->Root);
        *Path = &State->Root;
        return Result;
    }

    HRESULT
    RootBase(
        _In_ PAC_STATE_SPACE State,
        _Outptr_ PAC_STATE_PATH *Path)
    {
        HRESULT Result = S_OK;

        if (!State->RootBase.Buffer)
            Result = BuildRoot(State, FALSE, &State->RootBase);
        *Path = &State->RootBase;
        return Result;
    }

    /* %PROGRAMDATA%\Packages\<family>\<sid>, with the child part */
    HRESULT
    SecureRoot(
        _In_ PAC_STATE_SPACE State,
        _Outptr_ PAC_STATE_PATH *Slot)
    {
        PWSTR Data;
        PWSTR Path;
        ULONG DataLength;
        SIZE_T Capacity;
        SIZE_T Used = 0;
        HRESULT Result;

        *Slot = &State->SecureRoot;
        if (State->SecureRoot.Buffer)
            return S_OK;

        Result = HRESULT_FROM_WIN32(Expand(L"%PROGRAMDATA%", &Data, &DataLength));
        if (FAILED(Result))
            return Result;

        Capacity = DataLength + State->FamilyLength + State->UserSidLength + (State->ChildContainer ? 23 : 11);
        Path = (PWSTR)AcAlloc((Capacity + 1) * sizeof(WCHAR));
        if (!Path)
        {
            AcFree(Data);
            return E_OUTOFMEMORY;
        }
        Path[0] = UNICODE_NULL;

        Result = Append(Path, Capacity, &Used, Data);
        AcFree(Data);
        if (SUCCEEDED(Result))
            Result = Append(Path, Capacity, &Used, AC_PACKAGES_DIR);
        if (SUCCEEDED(Result))
            Result = Append(Path, Capacity, &Used, State->Family);
        if (SUCCEEDED(Result))
            Result = Append(Path, Capacity, &Used, L"\\");
        if (SUCCEEDED(Result))
            Result = Append(Path, Capacity, &Used, State->UserSid);
        if (SUCCEEDED(Result))
            Result = AppendChild(State, Path, Capacity, &Used);
        if (FAILED(Result))
        {
            AcFree(Path);
            return Result;
        }
        Publish(State, &State->SecureRoot, Path, (ULONG)Capacity);
        return S_OK;
    }

    /* <Local AppData>\Publishers\<publisher id> */
    HRESULT
    PublisherRoot(
        _In_ PAC_STATE_SPACE State,
        _Outptr_ PAC_STATE_PATH *Slot)
    {
        PWSTR Local;
        PWSTR Path;
        ULONG LocalLength;
        SIZE_T Capacity;
        SIZE_T Used = 0;
        HRESULT Result;

        *Slot = &State->PublisherRoot;
        if (State->PublisherRoot.Buffer)
            return S_OK;

        Result = LocalAppData(State->UserSid, &Local, &LocalLength);
        if (FAILED(Result))
            return Result;

        Capacity = State->PublisherIdLength + LocalLength + AC_CCH(AC_PUBLISHERS_DIR);
        Path = (PWSTR)AcAlloc((Capacity + 1) * sizeof(WCHAR));
        if (!Path)
        {
            AcFree(Local);
            return E_OUTOFMEMORY;
        }
        Path[0] = UNICODE_NULL;

        Result = Append(Path, Capacity, &Used, Local);
        AcFree(Local);
        if (SUCCEEDED(Result))
            Result = Append(Path, Capacity, &Used, AC_PUBLISHERS_DIR);
        if (SUCCEEDED(Result))
            Result = Append(Path, Capacity, &Used, State->PublisherId);
        if (FAILED(Result))
        {
            AcFree(Path);
            return Result;
        }
        Publish(State, &State->PublisherRoot, Path, (ULONG)Capacity);
        return S_OK;
    }

    /* <sid>\Software\Classes\...\SystemAppData\<family>, relative to HKEY_USERS */
    HRESULT
    SystemAppDataKey(
        _In_ PAC_STATE_SPACE State,
        _Outptr_ PAC_STATE_PATH *Slot)
    {
        PWSTR Path;
        SIZE_T Capacity;
        SIZE_T Used = 0;
        HRESULT Result;

        *Slot = &State->SystemAppDataKey;
        if (State->SystemAppDataKey.Buffer)
            return S_OK;

        Capacity = State->FamilyLength + State->UserSidLength + AC_CCH(AC_SYSAPPDATA_KEY);
        Path = (PWSTR)AcAlloc((Capacity + 1) * sizeof(WCHAR));
        if (!Path)
            return E_OUTOFMEMORY;
        Path[0] = UNICODE_NULL;

        Result = Append(Path, Capacity, &Used, State->UserSid);
        if (SUCCEEDED(Result))
            Result = Append(Path, Capacity, &Used, AC_SYSAPPDATA_KEY);
        if (SUCCEEDED(Result))
            Result = Append(Path, Capacity, &Used, State->Family);
        if (FAILED(Result))
        {
            AcFree(Path);
            return Result;
        }
        Publish(State, &State->SystemAppDataKey, Path, (ULONG)Capacity);
        return S_OK;
    }

    /* Root plus a fixed tail, sized and copied the way every subfolder getter does it */
    HRESULT
    CopySubfolder(
        _In_ PAC_STATE_PATH Base,
        _In_ PCWSTR Tail,
        _In_ ULONG TailLength,
        _Out_writes_opt_(*Length) PWSTR Path,
        _Inout_ UINT32 *Length)
    {
        UINT32 Needed = Base->Length + TailLength + 1;
        SIZE_T Used = 0;

        if (*Length < Needed)
        {
            *Length = Needed;
            return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        }
        *Length = 0;
        Path[0] = UNICODE_NULL;
        Append(Path, Needed - 1, &Used, Base->Buffer);
        if (FAILED(Append(Path, Needed - 1, &Used, Tail)))
            return HRESULT_FROM_WIN32(ERROR_MORE_DATA);
        *Length = Needed;
        return S_OK;
    }

    /* The bare path of a root, with the length check the root getters share */
    HRESULT
    CopyRoot(
        _In_ PAC_STATE_PATH Base,
        _Out_writes_opt_(*Length) PWSTR Path,
        _Inout_ UINT32 *Length)
    {
        UINT32 Needed = Base->Length + 1;
        SIZE_T Used = 0;

        if (!Path || *Length < Needed)
        {
            *Length = Needed;
            return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        }
        Path[0] = UNICODE_NULL;
        if (FAILED(Append(Path, *Length - 1, &Used, Base->Buffer)))
            return HRESULT_FROM_WIN32(ERROR_MORE_DATA);
        *Length = Needed;
        return S_OK;
    }

    HRESULT
    RootSubfolder(
        _In_ PAC_STATE_SPACE State,
        _In_ PCWSTR Tail,
        _In_ ULONG TailLength,
        _Out_writes_opt_(*Length) PWSTR Path,
        _Inout_ UINT32 *Length)
    {
        PAC_STATE_PATH Base;
        HRESULT Result = PackageRoot(State, &Base);

        if (FAILED(Result))
            return Result;
        return CopySubfolder(Base, Tail, TailLength, Path, Length);
    }

    HRESULT
    StateFolder(
        _In_ PAC_STATE_SPACE State,
        _In_ DWORD Bucket,
        _Out_writes_opt_(*Length) PWSTR Path,
        _Inout_ UINT32 *Length)
    {
        PAC_STATE_PATH Base;
        HRESULT Result = PackageRoot(State, &Base);

        if (FAILED(Result))
            return Result;
        if (!IsBucket(Bucket))
            return ERROR_INTERNAL_ERROR;
        return CopySubfolder(Base, Buckets[Bucket - 1].Folder, Buckets[Bucket - 1].FolderLength, Path, Length);
    }

    HRESULT
    HivePath(
        _In_ PAC_STATE_SPACE State,
        _Out_writes_opt_(*Length) PWSTR Path,
        _Inout_ UINT32 *Length)
    {
        return RootSubfolder(State, AC_HIVE_FILE, AC_CCH(AC_HIVE_FILE), Path, Length);
    }

    /* Loads settings.dat as an application hive; both localities load it on their own */
    HRESULT
    LoadHive(
        _In_ PAC_STATE_SPACE State,
        _Out_ PHKEY Hive)
    {
        UINT32 Length = 0;
        PWSTR Path;
        HRESULT Result;
        LONG Error;

        *Hive = nullptr;
        Result = HivePath(State, nullptr, &Length);
        if (SUCCEEDED(Result))
            return HRESULT_FROM_WIN32(ERROR_INTERNAL_ERROR);
        if (Result != HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER))
            return Result;

        Path = (PWSTR)AcAlloc(Length * sizeof(WCHAR));
        if (!Path)
            return E_OUTOFMEMORY;
        Result = HivePath(State, Path, &Length);
        if (SUCCEEDED(Result))
        {
            Error = RegLoadAppKeyW(Path, Hive, KEY_ALL_ACCESS, 0, 0);
            Result = AcStateError(HRESULT_FROM_WIN32(Error), HRESULT_FROM_WIN32(ERROR_STATE_LOAD_STORE_FAILED));
        }
        AcFree(Path);
        return Result;
    }

    /* PackageRepositoryRoot of the AppX deployment */
    HRESULT
    RepositoryRoot(
        _Outptr_ PWSTR *Root,
        _Out_ PULONG Length)
    {
        PWSTR KeyPath = MachinePath(AC_APPX_KEY);
        HKEY Key;
        LONG Error;

        *Root = nullptr;
        *Length = 0;
        if (!KeyPath)
            return E_OUTOFMEMORY;
        Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, KeyPath, 0, KEY_READ | KEY_WOW64_64KEY, &Key);
        AcFree(KeyPath);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);
        Error = ReadString(Key, L"PackageRepositoryRoot", Root, Length, nullptr);
        RegCloseKey(Key);
        return HRESULT_FROM_WIN32(Error);
    }

    /* <repository>\Families\<family>, kept with the length the lookup reported */
    HRESULT
    MetadataFolder(
        _In_ PAC_STATE_SPACE State,
        _Outptr_ PAC_STATE_PATH *Slot);

    /* Clears the read-only bit when that is what stops the delete */
    DWORD
    RemoveEntry(
        _In_ PCWSTR Path,
        _In_ const WIN32_FIND_DATAW *Data)
    {
        DWORD Attributes = Data->dwFileAttributes;
        DWORD Error = ERROR_SUCCESS;

        if (Attributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            if (!RemoveDirectoryW(Path))
            {
                Error = GetLastError();
                if (Error == ERROR_ACCESS_DENIED && (Attributes & FILE_ATTRIBUTE_READONLY))
                {
                    if (SetFileAttributesW(Path, Attributes & ~FILE_ATTRIBUTE_READONLY) && RemoveDirectoryW(Path))
                        Error = ERROR_SUCCESS;
                    else
                        Error = GetLastError();
                }
            }
            return Error;
        }

        if ((Attributes & FILE_ATTRIBUTE_READONLY) &&
            !SetFileAttributesW(Path, Attributes & ~FILE_ATTRIBUTE_READONLY))
        {
            return GetLastError();
        }
        return DeleteFileW(Path) ? ERROR_SUCCESS : GetLastError();
    }

    /* Deletes everything below Folder, deepest first; the folder itself stays */
    DWORD
    RemoveContents(
        _In_ PCWSTR Folder)
    {
        WIN32_FIND_DATAW Data;
        PWSTR Pattern;
        PWSTR Prefix;
        PWSTR Child;
        HANDLE Find;
        DWORD First = ERROR_SUCCESS;
        DWORD Error;

        Prefix = Concat(Folder, L"\\");
        if (!Prefix)
            return ERROR_OUTOFMEMORY;
        Pattern = Concat(Prefix, L"*");
        if (!Pattern)
        {
            AcFree(Prefix);
            return ERROR_OUTOFMEMORY;
        }

        Find = FindFirstFileExW(Pattern, FindExInfoStandard, &Data, FindExSearchNameMatch, nullptr, 0);
        AcFree(Pattern);
        if (Find == INVALID_HANDLE_VALUE)
        {
            Error = GetLastError();
            AcFree(Prefix);
            if (Error == ERROR_FILE_NOT_FOUND || Error == ERROR_PATH_NOT_FOUND || Error == ERROR_NO_MORE_FILES)
                return ERROR_SUCCESS;
            return Error;
        }

        do
        {
            if (Data.cFileName[0] == L'.' &&
                (!Data.cFileName[1] || (Data.cFileName[1] == L'.' && !Data.cFileName[2])))
            {
                continue;
            }

            Child = Concat(Prefix, Data.cFileName);
            if (!Child)
            {
                if (First == ERROR_SUCCESS)
                    First = ERROR_OUTOFMEMORY;
                continue;
            }

            /* A link to a directory goes as a link, the tree behind it is left alone */
            if ((Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                !(Data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            {
                Error = RemoveContents(Child);
                if (Error != ERROR_SUCCESS && First == ERROR_SUCCESS)
                    First = Error;
            }
            Error = RemoveEntry(Child, &Data);
            if (Error != ERROR_SUCCESS && First == ERROR_SUCCESS)
                First = Error;
            AcFree(Child);
        } while (FindNextFileW(Find, &Data));

        FindClose(Find);
        AcFree(Prefix);
        return First;
    }

    /* The user of a token, as a string; pseudo handles name the caller's own tokens */
    HRESULT
    TokenUserString(
        _In_ HANDLE Token,
        _Outptr_ PWSTR *Sid)
    {
        UNICODE_STRING Text;
        PTOKEN_USER User;
        HANDLE Real = Token;
        BOOLEAN Close = FALSE;
        DWORD Size = 0;
        NTSTATUS Status;
        HRESULT Result;

        *Sid = nullptr;
        if (!Token)
            return E_INVALIDARG;

        if (Token == GetCurrentProcessToken())
        {
            Status = NtOpenProcessToken(NtCurrentProcess(), TOKEN_QUERY, &Real);
            if (!NT_SUCCESS(Status))
                return FromStatus(Status);
            Close = TRUE;
        }
        else if (Token == GetCurrentThreadToken() || Token == GetCurrentThreadEffectiveToken())
        {
            Status = NtOpenThreadToken(NtCurrentThread(), TOKEN_QUERY, TRUE, &Real);
            if (Status == STATUS_NO_TOKEN && Token == GetCurrentThreadEffectiveToken())
                Status = NtOpenProcessToken(NtCurrentProcess(), TOKEN_QUERY, &Real);
            if (!NT_SUCCESS(Status))
                return FromStatus(Status);
            Close = TRUE;
        }

        if (GetTokenInformation(Real, TokenUser, nullptr, 0, &Size))
        {
            Result = E_UNEXPECTED;
            goto Done;
        }
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        {
            Result = FromLastError();
            goto Done;
        }

        User = (PTOKEN_USER)AcAlloc(Size);
        if (!User)
        {
            Result = E_OUTOFMEMORY;
            goto Done;
        }
        if (!GetTokenInformation(Real, TokenUser, User, Size, &Size))
        {
            Result = FromLastError();
            AcFree(User);
            goto Done;
        }

        Status = RtlConvertSidToUnicodeString(&Text, User->User.Sid, TRUE);
        AcFree(User);
        if (!NT_SUCCESS(Status))
        {
            Result = FromStatus(Status);
            goto Done;
        }
        *Sid = AcDuplicateString(Text.Buffer, Text.Length / sizeof(WCHAR));
        RtlFreeUnicodeString(&Text);
        Result = *Sid ? S_OK : E_OUTOFMEMORY;

    Done:
        if (Close)
            NtClose(Real);
        return Result;
    }

    /* The thread token while impersonating, the process token otherwise */
    HRESULT
    EffectiveToken(
        _Out_ PHANDLE Token)
    {
        NTSTATUS Status = NtOpenThreadToken(NtCurrentThread(), TOKEN_QUERY, TRUE, Token);

        if (Status == STATUS_NO_TOKEN)
            Status = NtOpenProcessToken(NtCurrentProcess(), TOKEN_QUERY, Token);
        return NT_SUCCESS(Status) ? S_OK : FromStatus(Status);
    }

    /* Whether the token runs in an AppContainer, and which kind */
    HRESULT
    ContainerSid(
        _In_ HANDLE Token,
        _Out_ PBOOLEAN Child,
        _Out_writes_bytes_(SECURITY_MAX_SID_SIZE) PSID Sid)
    {
        typedef NTSTATUS (NTAPI *PFN_SID_TYPE)(PSID, PULONG);
        BYTE Buffer[sizeof(TOKEN_APPCONTAINER_INFORMATION) + SECURITY_MAX_SID_SIZE];
        PTOKEN_APPCONTAINER_INFORMATION Information = (PTOKEN_APPCONTAINER_INFORMATION)Buffer;
        PFN_SID_TYPE SidType;
        ULONG IsContainer = 0;
        ULONG Kind = 0;
        ULONG Length;
        NTSTATUS Status;

        *Child = FALSE;
        Status = NtQueryInformationToken(Token, TokenIsAppContainer, &IsContainer, sizeof(IsContainer), &Length);
        if (!NT_SUCCESS(Status))
            return FromStatus(Status);
        if (!IsContainer)
            return S_OK;

        Status = NtQueryInformationToken(Token, TokenAppContainerSid, Buffer, sizeof(Buffer), &Length);
        if (!NT_SUCCESS(Status))
            return FromStatus(Status);

        SidType = (PFN_SID_TYPE)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetAppContainerSidType");
        if (!SidType)
            return FromStatus(STATUS_NOT_IMPLEMENTED);
        Status = SidType(Information->TokenAppContainer, &Kind);
        if (!NT_SUCCESS(Status))
            return FromStatus(Status);

        Status = RtlCopySid(SECURITY_MAX_SID_SIZE, Sid, Information->TokenAppContainer);
        if (!NT_SUCCESS(Status))
            return FromStatus(Status);

        /* ChildAppContainerSidType */
        *Child = (Kind == 1);
        return S_OK;
    }

    VOID
    DestroyState(
        _In_ PAC_STATE_SPACE State)
    {
        AcFree(State->Moniker);
        AcFree(State->SystemAppDataKey.Buffer);
        AcFree(State->Root.Buffer);
        AcFree(State->SecureRoot.Buffer);
        AcFree(State->RootBase.Buffer);
        AcFree(State->PublisherRoot.Buffer);
        AcFree(State->Metadata.Buffer);
        AcFree(State->UserSid);
        AcFree(State->Family);
        AcFree(State->PublisherId);
        if (State->LocalHive)
            RegCloseKey(State->LocalHive);
        if (State->RoamingHive)
            RegCloseKey(State->RoamingHive);
        AcFree(State);
    }

    /* Builds the space of one user and family; the publisher id comes from the family name */
    HRESULT
    CreateState(
        _In_ PCWSTR UserSid,
        _In_ PCWSTR Family,
        _Outptr_ PAC_STATE_SPACE *Created)
    {
        WCHAR Name[PACKAGE_NAME_MAX_LENGTH + 1];
        BYTE SidBuffer[SECURITY_MAX_SID_SIZE];
        PAC_STATE_SPACE State;
        UINT32 NameLength = 0;
        UINT32 PublisherLength = 0;
        SIZE_T FamilyLength = wcsnlen(Family, PACKAGE_FAMILY_NAME_MAX_LENGTH + 1);
        BOOLEAN Child;
        HANDLE Token;
        HRESULT Result;
        LONG Error;

        *Created = nullptr;
        if (FamilyLength > PACKAGE_FAMILY_NAME_MAX_LENGTH)
            return E_INVALIDARG;

        State = (PAC_STATE_SPACE)AcAlloc(sizeof(*State));
        if (!State)
            return E_OUTOFMEMORY;
        RtlZeroMemory(State, sizeof(*State));
        InitializeSRWLock(&State->Lock);

        State->UserSid = AcDuplicateString(UserSid, wcslen(UserSid));
        if (!State->UserSid)
        {
            DestroyState(State);
            return E_OUTOFMEMORY;
        }
        State->UserSidLength = (ULONG)wcslen(UserSid);

        State->Family = AcDuplicateString(Family, FamilyLength);
        if (!State->Family)
        {
            DestroyState(State);
            return E_OUTOFMEMORY;
        }
        State->FamilyLength = (ULONG)FamilyLength;

        Error = PackageNameAndPublisherIdFromFamilyName(State->Family, &NameLength, nullptr, &PublisherLength, nullptr);
        if (Error != ERROR_INSUFFICIENT_BUFFER)
        {
            DestroyState(State);
            return Error ? HRESULT_FROM_WIN32(Error) : E_UNEXPECTED;
        }
        if (NameLength > RTL_NUMBER_OF(Name))
        {
            DestroyState(State);
            return E_UNEXPECTED;
        }

        State->PublisherId = (PWSTR)AcAlloc(PublisherLength * sizeof(WCHAR));
        if (!State->PublisherId)
        {
            DestroyState(State);
            return E_OUTOFMEMORY;
        }
        Error = PackageNameAndPublisherIdFromFamilyName(State->Family, &NameLength, Name, &PublisherLength, State->PublisherId);
        if (Error != ERROR_SUCCESS)
        {
            DestroyState(State);
            return HRESULT_FROM_WIN32(Error);
        }
        State->PublisherIdLength = PublisherLength - 1;

        Result = EffectiveToken(&Token);
        if (FAILED(Result))
        {
            DestroyState(State);
            return Result;
        }
        Result = ContainerSid(Token, &Child, (PSID)SidBuffer);
        if (SUCCEEDED(Result) && Child)
        {
            State->ChildContainer = TRUE;
            Result = AppContainerLookupMoniker((PSID)SidBuffer, &State->Moniker);
        }
        NtClose(Token);
        if (FAILED(Result))
        {
            DestroyState(State);
            return Result;
        }

        *Created = State;
        return S_OK;
    }

    HRESULT
    CreateStateForToken(
        _In_ HANDLE Token,
        _In_ PCWSTR Family,
        _Outptr_ PAC_STATE_SPACE *Created)
    {
        PWSTR Sid;
        HRESULT Result;

        Result = TokenUserString(Token, &Sid);
        if (FAILED(Result))
            return Result;
        Result = CreateState(Sid, Family, Created);
        AcFree(Sid);
        return Result;
    }

    HRESULT
    ResetLocality(
        _In_ PAC_STATE_SPACE State,
        _In_ ULONG Persist)
    {
        HKEY Locality;
        HRESULT Result;

        Result = AcStateGetHive(State, Persist, &Locality);
        if (FAILED(Result))
            return Result;
        Result = HRESULT_FROM_WIN32(RegDeleteTreeW(Locality, nullptr));
        RegCloseKey(Locality);
        return AcStateError(Result, HRESULT_FROM_WIN32(ERROR_STATE_STRUCTURED_RESET_FAILED));
    }

    HRESULT
    ResetBucket(
        _In_ PAC_STATE_SPACE State,
        _In_ DWORD Bucket)
    {
        UINT32 Length = 0;
        PWSTR Path;
        HRESULT Result;
        DWORD Error;

        Result = StateFolder(State, Bucket, nullptr, &Length);
        if (Result != HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER))
            return Result;
        Path = (PWSTR)AcAlloc(Length * sizeof(WCHAR));
        if (!Path)
            return E_OUTOFMEMORY;
        Result = StateFolder(State, Bucket, Path, &Length);
        if (SUCCEEDED(Result))
        {
            Error = RemoveContents(Path);
            Result = HRESULT_FROM_WIN32(Error);
        }
        AcFree(Path);
        return Result;
    }

    /* Puts the package's own read ACE in front of a fresh roaming subkey's DACL */
    HRESULT
    GrantPackage(
        _In_ PAC_STATE_SPACE State,
        _In_ HKEY Key)
    {
        ACL_SIZE_INFORMATION Sizes;
        SECURITY_DESCRIPTOR_CONTROL Control = 0;
        PSECURITY_DESCRIPTOR Current = nullptr;
        PSECURITY_DESCRIPTOR Updated = nullptr;
        PACL Dacl = nullptr;
        PACL NewDacl = nullptr;
        PSID PackageSid = nullptr;
        BOOLEAN Present = FALSE;
        BOOLEAN Defaulted = FALSE;
        ULONG Revision = 0;
        ULONG NewSize;
        DWORD Size = 0;
        PVOID Ace;
        ULONG Index;
        NTSTATUS Status;
        HRESULT Result;
        LONG Error;

        Error = RegGetKeySecurity(Key, DACL_SECURITY_INFORMATION, nullptr, &Size);
        if (Error == ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(ERROR_INTERNAL_ERROR);
        if (Error != ERROR_INSUFFICIENT_BUFFER)
            return HRESULT_FROM_WIN32(Error);

        Current = AcAlloc(Size);
        if (!Current)
            return E_OUTOFMEMORY;
        Error = RegGetKeySecurity(Key, DACL_SECURITY_INFORMATION, Current, &Size);
        if (Error != ERROR_SUCCESS)
        {
            Result = HRESULT_FROM_WIN32(Error);
            goto Done;
        }

        Status = RtlGetDaclSecurityDescriptor(Current, &Present, &Dacl, &Defaulted);
        if (!NT_SUCCESS(Status))
        {
            Result = FromStatus(Status);
            goto Done;
        }
        if (!Dacl)
        {
            Result = HRESULT_FROM_WIN32(ERROR_INTERNAL_ERROR);
            goto Done;
        }

        RtlZeroMemory(&Sizes, sizeof(Sizes));
        Sizes.AclBytesInUse = sizeof(ACL);
        Status = RtlQueryInformationAcl(Dacl, &Sizes, sizeof(Sizes), AclSizeInformation);
        if (!NT_SUCCESS(Status))
        {
            Result = FromStatus(Status);
            goto Done;
        }

        NewSize = Sizes.AclBytesInUse + AC_ACE_SLACK;
        NewDacl = (PACL)AcAlloc(NewSize);
        if (!NewDacl)
        {
            Result = E_OUTOFMEMORY;
            goto Done;
        }
        Status = RtlCreateAcl(NewDacl, NewSize, ACL_REVISION);
        if (!NT_SUCCESS(Status))
        {
            Result = FromStatus(Status);
            goto Done;
        }

        Result = AppContainerDeriveSidFromMoniker(State->Family, &PackageSid);
        if (FAILED(Result))
            goto Done;
        Status = RtlAddAccessAllowedAceEx(NewDacl, ACL_REVISION, 0, AC_ROAMING_GRANT, PackageSid);
        if (!NT_SUCCESS(Status))
        {
            Result = FromStatus(Status);
            goto Done;
        }

        for (Index = 0; Index < Sizes.AceCount; Index++)
        {
            Status = RtlGetAce(Dacl, Index, &Ace);
            if (NT_SUCCESS(Status))
                Status = RtlAddAce(NewDacl, ACL_REVISION, MAXULONG, Ace, ((PACE_HEADER)Ace)->AceSize);
            if (!NT_SUCCESS(Status))
            {
                Result = FromStatus(Status);
                goto Done;
            }
        }

        Updated = AcAlloc(sizeof(SECURITY_DESCRIPTOR));
        if (!Updated)
        {
            Result = E_OUTOFMEMORY;
            goto Done;
        }
        Status = RtlCreateSecurityDescriptor(Updated, SECURITY_DESCRIPTOR_REVISION);
        if (NT_SUCCESS(Status))
            Status = RtlSetDaclSecurityDescriptor(Updated, TRUE, NewDacl, FALSE);
        if (NT_SUCCESS(Status))
            Status = RtlGetControlSecurityDescriptor(Current, &Control, &Revision);
        if (NT_SUCCESS(Status))
        {
            Control &= (SE_DACL_AUTO_INHERITED | SE_DACL_AUTO_INHERIT_REQ);
            Status = RtlSetControlSecurityDescriptor(Updated, Control, Control);
        }
        if (!NT_SUCCESS(Status))
        {
            Result = FromStatus(Status);
            goto Done;
        }
        Result = HRESULT_FROM_WIN32(RegSetKeySecurity(Key, DACL_SECURITY_INFORMATION, Updated));

    Done:
        if (PackageSid)
            RtlFreeSid(PackageSid);
        AcFree(Updated);
        AcFree(NewDacl);
        AcFree(Current);
        return Result;
    }

    HRESULT
    RoamingKeyPath(
        _In_ PAC_STATE_SPACE State,
        _Outptr_ PWSTR *Path)
    {
        PAC_STATE_PATH Base;
        HRESULT Result;

        *Path = nullptr;
        Result = SystemAppDataKey(State, &Base);
        if (FAILED(Result))
            return Result;
        *Path = Concat(Base->Buffer, AC_ROAMING_SUBKEY);
        return *Path ? S_OK : E_OUTOFMEMORY;
    }
}

PWSTR
AcStateMachinePath(
    _In_ PCWSTR Path)
{
    return MachinePath(Path);
}

HRESULT
AcStateError(
    _In_ HRESULT Result,
    _In_ HRESULT Fallback)
{
    if (Result == S_OK)
        return S_OK;
    if (Result == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
        return HRESULT_FROM_WIN32(ERROR_OBJECT_NOT_FOUND);
    if (Result == HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION))
        return Result;
    return Fallback;
}

/* Hands out a fresh handle to the LocalState or RoamingState key of settings.dat */
HRESULT
AcStateGetHive(
    _In_ PAC_STATE_SPACE State,
    _In_ ULONG Persist,
    _Out_ PHKEY Locality)
{
    PHKEY Slot;
    HKEY Hive;
    HRESULT Result;
    LONG Error;

    *Locality = nullptr;
    if (Persist == AC_BUCKET_LOCAL)
        Slot = &State->LocalHive;
    else if (Persist == AC_BUCKET_ROAMING)
        Slot = &State->RoamingHive;
    else
        return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);

    if (!*Slot)
    {
        AcquireSRWLockExclusive(&State->Lock);
        if (!*Slot)
        {
            Result = LoadHive(State, &Hive);
            if (FAILED(Result))
            {
                ReleaseSRWLockExclusive(&State->Lock);
                return Result;
            }
            *Slot = Hive;
        }
        ReleaseSRWLockExclusive(&State->Lock);
    }

    Error = RegCreateKeyExW(*Slot, Buckets[Persist - 1].Locality, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, Locality, nullptr);
    return AcStateError(HRESULT_FROM_WIN32(Error), HRESULT_FROM_WIN32(ERROR_STATE_LOAD_STORE_FAILED));
}

HRESULT
AcStateSettingsFolder(
    _In_ PAC_STATE_SPACE State,
    _Out_writes_opt_(*Length) PWSTR Path,
    _Inout_ UINT32 *Length)
{
    return RootSubfolder(State, AC_SETTINGS_DIR, AC_CCH(AC_SETTINGS_DIR), Path, Length);
}

HRESULT
AcStateOpenRoamingKey(
    _In_ PAC_STATE_SPACE State,
    _In_ REGSAM Access,
    _Out_ PHKEY Key)
{
    PWSTR Path;
    HRESULT Result;
    LONG Error;

    *Key = nullptr;
    Result = RoamingKeyPath(State, &Path);
    if (FAILED(Result))
        return Result;
    Error = RegOpenKeyExW(HKEY_USERS, Path, 0, Access, Key);
    AcFree(Path);
    return HRESULT_FROM_WIN32(Error);
}

/* Creates the PSR subkey; a new one also lets the package read it */
HRESULT
AcStateCreateRoamingKey(
    _In_ PAC_STATE_SPACE State,
    _Out_ PHKEY Key)
{
    DWORD Disposition = 0;
    PWSTR Path;
    HKEY Created;
    HRESULT Result;
    LONG Error;

    *Key = nullptr;
    Result = RoamingKeyPath(State, &Path);
    if (FAILED(Result))
        return Result;
    Error = RegCreateKeyExW(HKEY_USERS, Path, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &Created, &Disposition);
    AcFree(Path);
    if (Error != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Error);

    if (Disposition == REG_CREATED_NEW_KEY)
    {
        Result = GrantPackage(State, Created);
        if (FAILED(Result))
        {
            RegCloseKey(Created);
            return Result;
        }
    }
    *Key = Created;
    return S_OK;
}

extern "C"
PAC_STATE_SPACE
WINAPI
OpenState(VOID)
{
    PAC_STATE_SPACE State = nullptr;
    UINT32 Length = 0;
    PWSTR Family;
    HRESULT Result;
    LONG Error;

    Error = GetCurrentPackageFamilyName(&Length, nullptr);
    if (Error == ERROR_INSUFFICIENT_BUFFER)
    {
        Family = (PWSTR)AcAlloc((Length + 1) * sizeof(WCHAR));
        if (!Family)
        {
            Result = E_OUTOFMEMORY;
        }
        else
        {
            Error = GetCurrentPackageFamilyName(&Length, Family);
            if (Error != ERROR_SUCCESS)
                Result = HRESULT_FROM_WIN32(Error);
            else
                Result = CreateStateForToken(GetCurrentProcessToken(), Family, &State);
            AcFree(Family);
        }
    }
    else
    {
        /* No package identity comes back as APPMODEL_ERROR_NO_PACKAGE without a log entry */
        Result = HRESULT_FROM_WIN32(Error);
    }

    SetLastError(LOWORD(Result));
    return SUCCEEDED(Result) ? State : nullptr;
}

extern "C"
PAC_STATE_SPACE
WINAPI
OpenStateExplicit(
    _In_opt_ HANDLE Token,
    _In_ PCWSTR PackageFamilyName)
{
    PAC_STATE_SPACE State = nullptr;
    HRESULT Result;

    if (Token == INVALID_HANDLE_VALUE)
        Result = E_HANDLE;
    else if (!PackageFamilyName)
        Result = E_INVALIDARG;
    else
        Result = CreateStateForToken(Token, PackageFamilyName, &State);

    SetLastError(LOWORD(Result));
    return State;
}

extern "C"
PAC_STATE_SPACE
WINAPI
OpenStateExplicitForUserSid(
    _In_ PSID UserSid,
    _In_ PCWSTR PackageFamilyName)
{
    PAC_STATE_SPACE State = nullptr;
    UNICODE_STRING Text;
    PWSTR Sid;
    NTSTATUS Status;
    HRESULT Result;

    if (!UserSid || !PackageFamilyName)
    {
        Result = E_INVALIDARG;
    }
    else
    {
        Status = RtlConvertSidToUnicodeString(&Text, UserSid, TRUE);
        if (!NT_SUCCESS(Status))
        {
            Result = FromStatus(Status);
        }
        else
        {
            Sid = AcDuplicateString(Text.Buffer, Text.Length / sizeof(WCHAR));
            RtlFreeUnicodeString(&Text);
            if (!Sid)
                Result = E_OUTOFMEMORY;
            else if (!*Sid)
                Result = E_INVALIDARG;
            else
                Result = CreateState(Sid, PackageFamilyName, &State);
            AcFree(Sid);
        }
    }

    SetLastError(LOWORD(Result));
    return State;
}

extern "C"
PAC_STATE_SPACE
WINAPI
OpenStateExplicitForUserSidString(
    _In_ PCWSTR UserSid,
    _In_ PCWSTR PackageFamilyName)
{
    PAC_STATE_SPACE State = nullptr;
    HRESULT Result;

    if (!UserSid || !PackageFamilyName)
        Result = E_INVALIDARG;
    else
        Result = CreateState(UserSid, PackageFamilyName, &State);

    SetLastError(LOWORD(Result));
    return State;
}

extern "C"
BOOL
WINAPI
CloseState(
    _In_opt_ PAC_STATE_SPACE State)
{
    if (!State)
        return Finish(E_HANDLE);
    DestroyState(State);
    return Finish(S_OK);
}

extern "C"
BOOL
WINAPI
ResetState(
    _In_opt_ PAC_STATE_SPACE State)
{
    HRESULT First = S_OK;
    HRESULT Result;
    HKEY Locality;
    DWORD Bucket;

    if (!State)
        return Finish(E_HANDLE);

    for (Bucket = AC_BUCKET_LOCAL; Bucket <= AC_BUCKET_CACHE; Bucket++)
    {
        Result = ResetBucket(State, Bucket);
        if (FAILED(Result) && SUCCEEDED(First))
            First = Result;
    }

    Result = ResetLocality(State, AC_BUCKET_LOCAL);
    if (FAILED(Result) && SUCCEEDED(First))
        First = Result;
    Result = ResetLocality(State, AC_BUCKET_ROAMING);
    if (FAILED(Result) && SUCCEEDED(First))
        First = Result;

    /* The version sits on the root of the roaming load of the hive */
    if (!State->RoamingHive)
    {
        Result = AcStateGetHive(State, AC_BUCKET_ROAMING, &Locality);
        if (FAILED(Result) && SUCCEEDED(First))
            First = Result;
        if (Locality)
            RegCloseKey(Locality);
    }
    if (State->RoamingHive)
    {
        Result = HRESULT_FROM_WIN32(RegDeleteValueW(State->RoamingHive, L"Version"));
        if (FAILED(Result) && Result != HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) && SUCCEEDED(First))
            First = Result;
    }
    return Finish(First);
}

extern "C"
BOOL
WINAPI
GetStateFolder(
    _In_ PAC_STATE_SPACE State,
    _In_ DWORD Bucket,
    _Out_writes_opt_(*Length) PWSTR Path,
    _Inout_ UINT32 *Length)
{
    HRESULT Result;

    if (!State)
        return Finish(E_HANDLE);
    if (!IsBucket(Bucket))
        return Finish(E_INVALIDARG);
    Result = CheckBuffer(Path, Length);
    if (SUCCEEDED(Result))
        Result = StateFolder(State, Bucket, Path, Length);
    return Finish(Result);
}

extern "C"
BOOL
WINAPI
GetStateRootFolder(
    _In_ PAC_STATE_SPACE State,
    _Out_writes_opt_(*Length) PWSTR Path,
    _Inout_ UINT32 *Length)
{
    PAC_STATE_PATH Base;
    HRESULT Result;

    if (!State)
        return Finish(E_HANDLE);
    Result = CheckBuffer(Path, Length);
    if (SUCCEEDED(Result))
        Result = PackageRoot(State, &Base);
    if (SUCCEEDED(Result))
        Result = CopyRoot(Base, Path, Length);
    return Finish(Result);
}

extern "C"
BOOL
WINAPI
GetStateRootFolderBase(
    _In_ PAC_STATE_SPACE State,
    _Out_writes_opt_(*Length) PWSTR Path,
    _Inout_ UINT32 *Length)
{
    PAC_STATE_PATH Base;
    HRESULT Result;

    if (!State)
        return Finish(E_HANDLE);
    Result = CheckBuffer(Path, Length);
    if (SUCCEEDED(Result))
        Result = State->ChildContainer ? RootBase(State, &Base) : PackageRoot(State, &Base);
    if (SUCCEEDED(Result))
        Result = CopyRoot(Base, Path, Length);
    return Finish(Result);
}

extern "C"
BOOL
WINAPI
GetStateSettingsFolder(
    _In_ PAC_STATE_SPACE State,
    _Out_writes_opt_(*Length) PWSTR Path,
    _Inout_ UINT32 *Length)
{
    HRESULT Result;

    if (!State)
        return Finish(E_HANDLE);
    Result = CheckBuffer(Path, Length);
    if (SUCCEEDED(Result))
        Result = AcStateSettingsFolder(State, Path, Length);
    return Finish(Result);
}

extern "C"
BOOL
WINAPI
GetAppDataFolder(
    _In_ PAC_STATE_SPACE State,
    _Out_writes_opt_(*Length) PWSTR Path,
    _Inout_ UINT32 *Length)
{
    HRESULT Result;

    if (!State)
        return Finish(E_HANDLE);
    Result = CheckBuffer(Path, Length);
    if (SUCCEEDED(Result))
        Result = RootSubfolder(State, AC_APPDATA_DIR, AC_CCH(AC_APPDATA_DIR), Path, Length);
    return Finish(Result);
}

extern "C"
BOOL
WINAPI
GetSystemAppDataFolder(
    _In_ PAC_STATE_SPACE State,
    _Out_writes_opt_(*Length) PWSTR Path,
    _Inout_ UINT32 *Length)
{
    HRESULT Result;

    if (!State)
        return Finish(E_HANDLE);
    Result = CheckBuffer(Path, Length);
    if (SUCCEEDED(Result))
        Result = RootSubfolder(State, AC_SYSAPPDATA_DIR, AC_CCH(AC_SYSAPPDATA_DIR), Path, Length);
    return Finish(Result);
}

extern "C"
BOOL
WINAPI
GetSecureSystemAppDataFolder(
    _In_ PAC_STATE_SPACE State,
    _Out_writes_opt_(*Length) PWSTR Path,
    _Inout_ UINT32 *Length)
{
    PAC_STATE_PATH Base;
    HRESULT Result;

    if (!State)
        return Finish(E_HANDLE);
    Result = CheckBuffer(Path, Length);
    if (SUCCEEDED(Result))
        Result = SecureRoot(State, &Base);
    if (SUCCEEDED(Result))
        Result = CopySubfolder(Base, AC_SYSAPPDATA_DIR, AC_CCH(AC_SYSAPPDATA_DIR), Path, Length);
    return Finish(Result);
}

extern "C"
BOOL
WINAPI
GetHivePath(
    _In_ PAC_STATE_SPACE State,
    _In_ DWORD Persist,
    _Out_writes_opt_(*Length) PWSTR Path,
    _Inout_ UINT32 *Length)
{
    HRESULT Result;

    if (!State)
        return Finish(E_HANDLE);
    if (!IsBucket(Persist))
        return Finish(E_INVALIDARG);
    Result = CheckBuffer(Path, Length);
    if (SUCCEEDED(Result))
        Result = HivePath(State, Path, Length);
    return Finish(Result);
}

extern "C"
BOOL
WINAPI
GetSystemAppDataKey(
    _In_ PAC_STATE_SPACE State,
    _Out_opt_ PHKEY Root,
    _Out_writes_opt_(*Length) PWSTR Path,
    _Inout_ UINT32 *Length)
{
    PAC_STATE_PATH Base;
    HRESULT Result;
    UINT32 Needed;

    if (!State)
        return Finish(E_HANDLE);
    if (!Length || (*Length && !Path))
        return Finish(E_INVALIDARG);

    Result = SystemAppDataKey(State, &Base);
    if (FAILED(Result))
        return Finish(Result);

    Needed = Base->Length + 1;
    if (!Path || *Length < Needed)
    {
        *Length = Needed;
        return Finish(HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER));
    }
    RtlCopyMemory(Path, Base->Buffer, Needed * sizeof(WCHAR));
    *Length = Needed;
    if (Root)
        *Root = HKEY_USERS;
    return Finish(S_OK);
}

extern "C"
BOOL
WINAPI
GetSharedLocalFolder(
    _In_ PAC_STATE_SPACE State,
    _Out_writes_opt_(*Length) PWSTR Path,
    _Inout_ UINT32 *Length)
{
    PAC_STATE_PATH Base;
    HRESULT Result;
    UINT32 Needed;
    SIZE_T Used = 0;

    if (!State)
        return Finish(E_HANDLE);
    Result = CheckBuffer(Path, Length);
    if (SUCCEEDED(Result))
        Result = MetadataFolder(State, &Base);
    if (FAILED(Result))
        return Finish(Result);

    /* The kept length already counts a terminator, so this asks for one character more than it writes */
    Needed = Base->Length + AC_CCH(AC_SHARED_DIR) + 1;
    if (*Length < Needed)
    {
        *Length = Needed;
        return Finish(HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER));
    }
    Path[0] = UNICODE_NULL;
    Append(Path, Needed - 1, &Used, Base->Buffer);
    Result = Append(Path, Needed - 1, &Used, AC_SHARED_DIR);
    *Length = Needed;
    return Finish(Result);
}

extern "C"
BOOL
WINAPI
GetPublisherRootFolder(
    _In_ PAC_STATE_SPACE State,
    _Out_writes_opt_(*Length) PWSTR Path,
    _Inout_ UINT32 *Length)
{
    PAC_STATE_PATH Base;
    HRESULT Result;

    if (!State)
        return Finish(E_HANDLE);
    Result = CheckBuffer(Path, Length);
    if (SUCCEEDED(Result))
        Result = PublisherRoot(State, &Base);
    if (SUCCEEDED(Result))
        Result = CopyRoot(Base, Path, Length);
    return Finish(Result);
}

extern "C"
BOOL
WINAPI
GetPublisherCacheFolder(
    _In_ PAC_STATE_SPACE State,
    _In_ PCWSTR FolderName,
    _Out_writes_opt_(*Length) PWSTR Path,
    _Inout_ UINT32 *Length)
{
    PAC_STATE_PATH Base;
    HRESULT Result;
    UINT32 Needed;
    SIZE_T Used = 0;

    if (!State)
        return Finish(E_HANDLE);
    if (!FolderName || !*FolderName)
        return Finish(E_INVALIDARG);
    Result = CheckBuffer(Path, Length);
    if (SUCCEEDED(Result))
        Result = PublisherRoot(State, &Base);
    if (FAILED(Result))
        return Finish(Result);

    Needed = (UINT32)wcslen(FolderName) + Base->Length + 2;
    if (*Length < Needed)
    {
        *Length = Needed;
        return Finish(HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER));
    }
    *Length = 0;
    Path[0] = UNICODE_NULL;
    Append(Path, Needed - 1, &Used, Base->Buffer);
    Append(Path, Needed - 1, &Used, L"\\");
    Result = Append(Path, Needed - 1, &Used, FolderName);
    if (SUCCEEDED(Result))
        *Length = Needed;
    return Finish(Result);
}

extern "C"
BOOL
WINAPI
GetStateVersion(
    _In_ PAC_STATE_SPACE State,
    _Out_ PDWORD Version,
    _Out_opt_ PBOOL Exists)
{
    HKEY Locality;
    DWORD Data = 0;
    DWORD Size = sizeof(Data);
    HRESULT Result;
    LONG Error;

    if (!State)
        return Finish(E_HANDLE);
    if (!Version)
        return Finish(E_INVALIDARG);

    if (!State->RoamingHive)
    {
        Result = AcStateGetHive(State, AC_BUCKET_ROAMING, &Locality);
        if (Locality)
            RegCloseKey(Locality);
        if (FAILED(Result))
            return Finish(Result);
    }

    Error = RegGetValueW(State->RoamingHive, nullptr, L"Version", RRF_RT_REG_DWORD, nullptr, &Data, &Size);
    if (Error == ERROR_SUCCESS)
    {
        *Version = Data;
        if (Exists)
            *Exists = TRUE;
        return Finish(S_OK);
    }
    if (Error == ERROR_FILE_NOT_FOUND)
    {
        *Version = 0;
        if (Exists)
            *Exists = FALSE;
        return Finish(S_OK);
    }
    return Finish(HRESULT_FROM_WIN32(ERROR_STATE_GET_VERSION_FAILED));
}

extern "C"
BOOL
WINAPI
SetStateVersion(
    _In_ PAC_STATE_SPACE State,
    _In_ DWORD Version)
{
    HKEY Locality;
    HRESULT Result;
    LONG Error;

    if (!State)
        return Finish(E_HANDLE);

    if (!State->RoamingHive)
    {
        Result = AcStateGetHive(State, AC_BUCKET_ROAMING, &Locality);
        if (Locality)
            RegCloseKey(Locality);
        if (FAILED(Result))
            return Finish(Result);
    }

    Error = RegSetValueExW(State->RoamingHive, L"Version", 0, REG_DWORD, (const BYTE *)&Version, sizeof(Version));
    if (Error != ERROR_SUCCESS)
        return Finish(HRESULT_FROM_WIN32(ERROR_STATE_SET_VERSION_FAILED));
    return Finish(S_OK);
}

extern "C"
BOOL
WINAPI
SharedLocalIsEnabled(
    _Out_ PBOOL Enabled)
{
    DWORD Data = 0;
    DWORD Size = sizeof(Data);
    LONG Error;

    if (!Enabled)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    Error = RegGetValueW(HKEY_LOCAL_MACHINE,
                         Separated() ? AC_SEPARATED_PREFIX AC_POLICY_KEY : AC_POLICY_KEY,
                         L"AllowSharedLocalAppData",
                         RRF_RT_REG_DWORD,
                         nullptr,
                         &Data,
                         &Size);
    if (Error == ERROR_SUCCESS)
    {
        *Enabled = (Data != 0);
    }
    else if (Error == ERROR_FILE_NOT_FOUND || Error == ERROR_PATH_NOT_FOUND)
    {
        *Enabled = FALSE;
        Error = ERROR_SUCCESS;
    }
    SetLastError(Error);
    return Error == ERROR_SUCCESS;
}

extern "C"
LONG
WINAPI
GetSystemMetadataPath(
    _Inout_ UINT32 *Length,
    _Out_writes_opt_(*Length) PWSTR Path)
{
    PWSTR Root;
    ULONG RootLength;
    UINT32 Needed;
    HRESULT Result;

    if (!Length || (*Length && !Path))
        return ERROR_INVALID_PARAMETER;

    Result = RepositoryRoot(&Root, &RootLength);
    if (FAILED(Result))
        return Result;

    Needed = RootLength + 1;
    if (Path && Needed <= *Length)
    {
        RtlCopyMemory(Path, Root, Needed * sizeof(WCHAR));
        *Length = Needed;
        AcFree(Root);
        return ERROR_SUCCESS;
    }
    *Length = Needed;
    AcFree(Root);
    return ERROR_INSUFFICIENT_BUFFER;
}

namespace
{
    /* Shared tail of the two repository lookups: <root><Folder><name>, Folder being ten characters */
    LONG
    MetadataPathFor(
        _In_ PCWSTR Name,
        _In_ SIZE_T NameLength,
        _In_ PCWSTR Folder,
        _Inout_ UINT32 *Length,
        _Out_writes_opt_(*Length) PWSTR Path)
    {
        UINT32 RootNeeded = *Length;
        UINT32 Needed;
        LONG Error;

        Error = GetSystemMetadataPath(&RootNeeded, Path);
        if (Error != ERROR_SUCCESS)
        {
            if (Error == ERROR_INSUFFICIENT_BUFFER)
                *Length = (UINT32)NameLength + RootNeeded + 10;
            return Error;
        }

        Needed = RootNeeded + (UINT32)NameLength + 10;
        if (*Length < Needed)
        {
            *Length = Needed;
            return ERROR_INSUFFICIENT_BUFFER;
        }
        RtlCopyMemory(Path + RootNeeded - 1, Folder, 10 * sizeof(WCHAR));
        RtlCopyMemory(Path + RootNeeded + 9, Name, (NameLength + 1) * sizeof(WCHAR));
        *Length = Needed;
        return ERROR_SUCCESS;
    }
}

extern "C"
LONG
WINAPI
GetSystemMetadataPathForPackageFamily(
    _In_ PCWSTR PackageFamilyName,
    _Inout_ UINT32 *Length,
    _Out_writes_opt_(*Length) PWSTR Path)
{
    UINT32 NameLength = 0;
    UINT32 PublisherLength = 0;
    SIZE_T FamilyLength;
    LONG Error;

    if (!PackageFamilyName)
        return ERROR_INVALID_PARAMETER;
    Error = PackageNameAndPublisherIdFromFamilyName(PackageFamilyName, &NameLength, nullptr, &PublisherLength, nullptr);
    if (Error != ERROR_SUCCESS && Error != ERROR_INSUFFICIENT_BUFFER)
        return ERROR_INVALID_PARAMETER;
    if (!Length || (*Length && !Path))
        return ERROR_INVALID_PARAMETER;

    FamilyLength = wcsnlen(PackageFamilyName, PACKAGE_FAMILY_NAME_MAX_LENGTH + 1);
    if (FamilyLength > PACKAGE_FAMILY_NAME_MAX_LENGTH)
        return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);
    return MetadataPathFor(PackageFamilyName, FamilyLength, L"\\Families\\", Length, Path);
}

extern "C"
LONG
WINAPI
GetSystemMetadataPathForPackage(
    _In_ PCWSTR PackageFullName,
    _Inout_ UINT32 *Length,
    _Out_writes_opt_(*Length) PWSTR Path)
{
    AC_FULL_NAME Parts;
    SIZE_T NameLength;

    if (!PackageFullName)
        return ERROR_INVALID_PARAMETER;
    if (AcParseFullName(PackageFullName, &Parts) != ERROR_SUCCESS || !Length || (*Length && !Path))
        return ERROR_INVALID_PARAMETER;

    NameLength = wcsnlen(PackageFullName, PACKAGE_FULL_NAME_MAX_LENGTH + 1);
    if (NameLength > PACKAGE_FULL_NAME_MAX_LENGTH)
        return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);
    return MetadataPathFor(PackageFullName, NameLength, L"\\Packages\\", Length, Path);
}

namespace
{
    HRESULT
    MetadataFolder(
        _In_ PAC_STATE_SPACE State,
        _Outptr_ PAC_STATE_PATH *Slot)
    {
        UINT32 Length = 0;
        PWSTR Path;
        LONG Error;

        *Slot = &State->Metadata;
        if (State->Metadata.Buffer)
            return S_OK;

        Error = GetSystemMetadataPathForPackageFamily(State->Family, &Length, nullptr);
        if (Error == ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(ERROR_INTERNAL_ERROR);
        if (Error != ERROR_INSUFFICIENT_BUFFER)
            return HRESULT_FROM_WIN32(Error);

        Path = (PWSTR)AcAlloc(Length * sizeof(WCHAR));
        if (!Path)
            return E_OUTOFMEMORY;
        Error = GetSystemMetadataPathForPackageFamily(State->Family, &Length, Path);
        if (Error != ERROR_SUCCESS)
        {
            AcFree(Path);
            return HRESULT_FROM_WIN32(Error);
        }
        Publish(State, &State->Metadata, Path, Length);
        return S_OK;
    }
}

extern "C"
LONG
WINAPI
GetPackageVolumeSisPath(
    _In_ UINT32 VolumeIndex,
    _Inout_ UINT32 *Length,
    _Out_writes_opt_(*Length) PWSTR Path)
{
    WCHAR Index[12];
    PWSTR Relative;
    PWSTR KeyPath;
    DWORD Type = 0;
    DWORD Size;
    HKEY Key;
    LONG Error;

    if (!Length || (*Length && !Path))
        return ERROR_INVALID_PARAMETER;

    _ultow(VolumeIndex, Index, 10);
    Relative = Concat(AC_VOLUMES_KEY, Index);
    if (!Relative)
        return ERROR_OUTOFMEMORY;
    KeyPath = MachinePath(Relative);
    AcFree(Relative);
    if (!KeyPath)
        return ERROR_OUTOFMEMORY;

    /* The system volume must always be there, any other one may simply be unknown */
    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, KeyPath, 0, KEY_READ, &Key);
    AcFree(KeyPath);
    if (Error == ERROR_FILE_NOT_FOUND)
        return (VolumeIndex == 1) ? ERROR_INTERNAL_DB_CORRUPTION : ERROR_NOT_FOUND;
    if (Error != ERROR_SUCCESS)
        return Error;

    Size = *Length * sizeof(WCHAR);
    Error = RegQueryValueExW(Key, L"SisPath", nullptr, &Type, (LPBYTE)Path, &Size);
    RegCloseKey(Key);
    if (Error == ERROR_MORE_DATA || (Error == ERROR_SUCCESS && !Path))
    {
        *Length = Size / sizeof(WCHAR);
        return ERROR_INSUFFICIENT_BUFFER;
    }
    if (Error == ERROR_SUCCESS && Type == REG_SZ && Size && !(Size & 1))
    {
        Path[Size / sizeof(WCHAR) - 1] = UNICODE_NULL;
        *Length = Size / sizeof(WCHAR);
        return ERROR_SUCCESS;
    }
    if (Error == ERROR_SUCCESS || Error == ERROR_FILE_NOT_FOUND)
        return ERROR_INTERNAL_DB_CORRUPTION;
    return Error;
}

extern "C"
LONG
WINAPI
GetPackagePathOnVolume(
    _In_ UINT32 VolumeIndex,
    _In_ PCWSTR PackageFullName,
    _Inout_ UINT32 *Length,
    _Out_writes_opt_(*Length) PWSTR Path)
{
    AC_FULL_NAME Parts;
    UINT32 VolumeNeeded;
    UINT32 Needed;
    SIZE_T NameLength;
    LONG Error;

    if (!PackageFullName)
        return ERROR_INVALID_PARAMETER;
    if (AcParseFullName(PackageFullName, &Parts) != ERROR_SUCCESS || !Length || (*Length && !Path))
        return ERROR_INVALID_PARAMETER;

    NameLength = wcsnlen(PackageFullName, PACKAGE_FULL_NAME_MAX_LENGTH + 1);
    if (NameLength > PACKAGE_FULL_NAME_MAX_LENGTH)
        return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);

    VolumeNeeded = *Length;
    Error = GetPackageVolumeSisPath(VolumeIndex, &VolumeNeeded, Path);
    if (Error != ERROR_SUCCESS)
    {
        if (Error == ERROR_INSUFFICIENT_BUFFER)
            *Length = VolumeNeeded + (UINT32)NameLength + 1;
        return Error;
    }

    Needed = (UINT32)NameLength + VolumeNeeded + 1;
    if (*Length < Needed)
    {
        *Length = Needed;
        return ERROR_INSUFFICIENT_BUFFER;
    }
    Path[VolumeNeeded - 1] = L'\\';
    RtlCopyMemory(Path + VolumeNeeded, PackageFullName, (NameLength + 1) * sizeof(WCHAR));
    *Length = Needed;
    return ERROR_SUCCESS;
}

/* Windows ships these four as one stub that only reports E_NOTIMPL */
extern "C"
BOOL
WINAPI
SaveStateRootFolderPath(
    _In_opt_ PVOID Reserved1,
    _In_opt_ PVOID Reserved2)
{
    UNREFERENCED_PARAMETER(Reserved1);
    UNREFERENCED_PARAMETER(Reserved2);
    SetLastError((DWORD)E_NOTIMPL);
    return FALSE;
}

extern "C"
BOOL
WINAPI
GetAlternatePackageRoots(
    _In_opt_ PVOID Reserved1,
    _In_opt_ PVOID Reserved2)
{
    UNREFERENCED_PARAMETER(Reserved1);
    UNREFERENCED_PARAMETER(Reserved2);
    SetLastError((DWORD)E_NOTIMPL);
    return FALSE;
}

extern "C"
BOOL
WINAPI
SaveAlternatePackageRootPath(
    _In_opt_ PVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);
    SetLastError((DWORD)E_NOTIMPL);
    return FALSE;
}

extern "C"
BOOL
WINAPI
GetSystemStateRootFolder(
    _In_opt_ PVOID Reserved1,
    _In_opt_ PVOID Reserved2,
    _In_opt_ PVOID Reserved3)
{
    UNREFERENCED_PARAMETER(Reserved1);
    UNREFERENCED_PARAMETER(Reserved2);
    UNREFERENCED_PARAMETER(Reserved3);
    SetLastError((DWORD)E_NOTIMPL);
    return FALSE;
}
