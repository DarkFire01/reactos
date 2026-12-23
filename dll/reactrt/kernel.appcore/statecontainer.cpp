/*
 * PROJECT:     ReactOS AppModel Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     App state: containers, atoms, locks and change notifications
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "state.hpp"
#include <wchar.h>

/*
 * A container is a key under LocalState or RoamingState of the package settings.dat hive. Every
 * setting value carries a registry type of AC_REG_TYPE_BASE plus a remapped state type and ends
 * with the FILETIME of its last write. An atom is one composite value that is edited in memory and
 * written back as a whole by CommitStateAtom.
 */

#define AC_MAX_SETTING_PATH     8704
#define AC_SPARE_NAME           256
#define AC_LOCK_FILE            L"\\roaming.lock"
#define AC_LOCK_RETRY_MS        500
#define AC_WNF_VALUE            L"WnfStateName"
#define AC_LAST_CHANGE_VALUE    L"LastChange"
#define AC_APPX_KEY             L"Software\\Microsoft\\Windows\\CurrentVersion\\Appx"
#define AC_PACKAGE_STATE_KEY    L"PackageState\\"

#define AC_CCH(Text)            (RTL_NUMBER_OF(Text) - 1)

/* AcquireStateLock flags */
#define AC_LOCK_DELETE_ON_CLOSE 0x00000001
#define AC_LOCK_MUST_EXIST      0x00000002
#define AC_LOCK_QUIET_TIMEOUT   0x00000004

/* Atom nodes start on 8 byte boundaries */
#define AC_NODE_ALIGN(Size)     (((Size) + 7) & ~7UL)

/* FVE locked volume, AcquireStateLock reports it as an internal error */
#define AC_VOLUME_LOCKED        ((HRESULT)0x80310000L)

typedef struct _AC_STATE_ATOM
{
    ULONG Capacity;
    ULONG Used;
    ULONG Allocated;
    PUCHAR Buffer;
    SRWLOCK Lock;
} AC_STATE_ATOM, *PAC_STATE_ATOM;

typedef struct _AC_ATOM_NODE
{
    ULONG TotalSize;
    DWORD Type;
    ULONG NameLength;
    WCHAR Name[ANYSIZE_ARRAY];
} AC_ATOM_NODE, *PAC_ATOM_NODE;

#define AC_NODE_HEADER          FIELD_OFFSET(AC_ATOM_NODE, Name)
#define AC_NODE_MINIMUM         (AC_NODE_HEADER + sizeof(WCHAR))

typedef struct _AC_STATE_LOCK
{
    PWSTR FileName;
    HANDLE File;
} AC_STATE_LOCK, *PAC_STATE_LOCK;

typedef VOID (WINAPI *AC_STATE_CALLBACK)(_In_opt_ PVOID Context);

typedef struct _AC_STATE_NOTIFICATION
{
    AC_STATE_CALLBACK Callback;
    PVOID Context;
    WNF_STATE_NAME StateName;
    PVOID Subscription;
} AC_STATE_NOTIFICATION, *PAC_STATE_NOTIFICATION;

extern "C"
PAC_STATE_CONTAINER
WINAPI
CreateStateSubcontainer(
    _In_ PAC_STATE_CONTAINER Parent,
    _In_ PCWSTR Name,
    _In_ DWORD Disposition);

extern "C"
PAC_STATE_CONTAINER
WINAPI
DuplicateStateContainerHandle(
    _In_ PAC_STATE_CONTAINER Container);

extern "C"
BOOL
WINAPI
CloseStateContainer(
    _In_ PAC_STATE_CONTAINER Container);

extern "C"
BOOL
WINAPI
EnumerateStateContainerItems(
    _In_ PAC_STATE_CONTAINER Container,
    _In_ DWORD ItemType,
    _Out_writes_bytes_opt_(*Length) PAC_STATE_ITEM Items,
    _Inout_ UINT32 *Length);

namespace
{
    enum
    {
        RuleNone,
        RuleFixed,
        RuleArray,
        RuleText,
        RuleComposite
    };

    typedef struct _VALUE_RULE
    {
        UCHAR Kind;
        UCHAR Unit;
    } VALUE_RULE;

    /* Size rule of each state value type, indexed by type minus one */
    const VALUE_RULE ValueRules[AC_TYPE_LAST] =
    {
        { RuleFixed, 1 },  { RuleFixed, 2 },  { RuleFixed, 2 },  { RuleFixed, 4 },
        { RuleFixed, 4 },  { RuleFixed, 8 },  { RuleFixed, 8 },  { RuleFixed, 4 },
        { RuleFixed, 8 },  { RuleFixed, 2 },  { RuleFixed, 1 },  { RuleText, 2 },
        { RuleComposite, 1 }, { RuleFixed, 8 }, { RuleFixed, 8 }, { RuleFixed, 16 },
        { RuleFixed, 8 },  { RuleFixed, 8 },  { RuleFixed, 16 }, { RuleArray, 1 },
        { RuleArray, 2 },  { RuleArray, 2 },  { RuleArray, 4 },  { RuleArray, 4 },
        { RuleArray, 8 },  { RuleArray, 8 },  { RuleArray, 4 },  { RuleArray, 8 },
        { RuleArray, 2 },  { RuleArray, 1 },  { RuleText, 2 },   { RuleNone, 0 },
        { RuleArray, 8 },  { RuleArray, 8 },  { RuleArray, 16 }, { RuleArray, 8 },
        { RuleArray, 8 },  { RuleArray, 16 },
    };

    BOOL
    Finish(
        _In_ HRESULT Result)
    {
        SetLastError(LOWORD(Result));
        return SUCCEEDED(Result);
    }

    HRESULT
    FromLastError(VOID)
    {
        DWORD Error = GetLastError();

        return HRESULT_FROM_WIN32(Error ? Error : ERROR_ASSERTION_FAILURE);
    }

    HRESULT
    FromStatus(
        _In_ NTSTATUS Status)
    {
        return HRESULT_FROM_WIN32(RtlNtStatusToDosError(Status));
    }

    /* Checks a value length against the rule of its state type */
    HRESULT
    CheckValue(
        _In_ DWORD Type,
        _In_ ULONG Size)
    {
        const VALUE_RULE *Rule;

        if (Type < AC_TYPE_FIRST || Type > AC_TYPE_LAST)
            return HRESULT_FROM_WIN32(ERROR_UNSUPPORTED_TYPE);

        Rule = &ValueRules[Type - 1];
        switch (Rule->Kind)
        {
            case RuleFixed:
                return (Size == Rule->Unit) ? S_OK : HRESULT_FROM_WIN32(ERROR_INCORRECT_SIZE);

            case RuleArray:
            case RuleText:
                if (!Size || (Size % Rule->Unit))
                    return HRESULT_FROM_WIN32(ERROR_INCORRECT_SIZE);
                if (Size > AC_MAX_VALUE)
                    return HRESULT_FROM_WIN32(ERROR_STATE_SETTING_VALUE_SIZE_LIMIT_EXCEEDED);
                return S_OK;

            case RuleComposite:
                if (Size > AC_MAX_COMPOSITE)
                    return HRESULT_FROM_WIN32(ERROR_STATE_COMPOSITE_SETTING_VALUE_SIZE_LIMIT_EXCEEDED);
                return S_OK;

            default:
                return HRESULT_FROM_WIN32(ERROR_UNSUPPORTED_TYPE);
        }
    }

    /* State types skip the hole at AC_TYPE_HOLE when stored in the registry */
    DWORD
    RegistryType(
        _In_ DWORD Type)
    {
        if (Type < AC_TYPE_FIRST || Type > AC_TYPE_LAST)
            return AC_REG_TYPE_BASE;
        return AC_REG_TYPE_BASE + ((Type > AC_TYPE_HOLE) ? Type - 1 : Type);
    }

    DWORD
    StateType(
        _In_ DWORD RegType)
    {
        DWORD Slot;

        if (RegType <= AC_REG_TYPE_BASE || RegType >= AC_REG_TYPE_BASE + AC_TYPE_LAST)
            return AC_TYPE_INVALID;
        Slot = RegType - AC_REG_TYPE_BASE;
        return (Slot < AC_TYPE_HOLE) ? Slot : Slot + 1;
    }

    BOOLEAN
    IsStateType(
        _In_ DWORD Type)
    {
        return Type >= AC_TYPE_FIRST && Type <= AC_TYPE_LAST;
    }

    /* Counts the levels of a relative container path and checks every name in it */
    HRESULT
    PathDepth(
        _In_opt_ PCWSTR Path,
        _Out_ PULONG Depth)
    {
        SIZE_T Index;
        SIZE_T Start = 0;
        ULONG Levels = 1;

        *Depth = 0;
        if (!Path || !*Path)
            return S_OK;
        if (Path[0] == L'\\')
            return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);

        for (Index = 0; Path[Index]; Index++)
        {
            if (Path[Index] != L'\\')
                continue;
            if (Index == Start)
                return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
            if (Index - Start > AC_MAX_NAME)
                return HRESULT_FROM_WIN32(ERROR_STATE_CONTAINER_NAME_SIZE_LIMIT_EXCEEDED);
            Start = Index + 1;
            if (Path[Index + 1])
                Levels += 1;
        }

        if (Path[Index - 1] != L'\\' && Index - Start > AC_MAX_NAME)
            return HRESULT_FROM_WIN32(ERROR_STATE_CONTAINER_NAME_SIZE_LIMIT_EXCEEDED);

        *Depth = Levels;
        return S_OK;
    }

    HRESULT
    NestedDepth(
        _In_ ULONG ParentDepth,
        _In_opt_ PCWSTR Path,
        _Out_ PULONG Depth)
    {
        ULONG Levels;
        HRESULT Result;

        *Depth = 0;
        Result = PathDepth(Path, &Levels);
        if (FAILED(Result))
            return Result;
        if (ParentDepth + Levels > AC_MAX_DEPTH)
            return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
        *Depth = ParentDepth + Levels;
        return S_OK;
    }

    /* A setting path split into the key below the container and the value name */
    typedef struct _SETTING_PATH
    {
        PWSTR SubKey;
        PWSTR Value;
    } SETTING_PATH;

    VOID
    FreeSettingPath(
        _Inout_ SETTING_PATH *Path)
    {
        AcFree(Path->SubKey);
        AcFree(Path->Value);
        Path->SubKey = nullptr;
        Path->Value = nullptr;
    }

    HRESULT
    SplitSetting(
        _In_opt_ PCWSTR Name,
        _In_ ULONG ParentDepth,
        _Out_ SETTING_PATH *Path)
    {
        SIZE_T Length = 0;
        SIZE_T Split;
        ULONG Depth;
        PWSTR Prefix;
        HRESULT Result;

        Path->SubKey = nullptr;
        Path->Value = nullptr;
        if (!Name)
            return E_INVALIDARG;
        if (!*Name)
            return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);

        while (Length < AC_MAX_SETTING_PATH && Name[Length])
            Length += 1;
        if (Length == AC_MAX_SETTING_PATH)
            return E_INVALIDARG;

        Split = Length;
        while (Split && Name[Split - 1] != L'\\')
            Split -= 1;
        if (Split == Length)
            return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
        if (Length - Split >= AC_MAX_NAME)
            return HRESULT_FROM_WIN32(ERROR_STATE_SETTING_NAME_SIZE_LIMIT_EXCEEDED);

        Path->Value = AcDuplicateString(Name + Split, Length - Split);
        if (!Path->Value)
            return E_OUTOFMEMORY;
        if (!Split)
            return S_OK;

        /* The depth check sees the separator, the registry calls do not */
        Prefix = AcDuplicateString(Name, Split);
        if (!Prefix)
        {
            FreeSettingPath(Path);
            return E_OUTOFMEMORY;
        }
        Result = NestedDepth(ParentDepth, Prefix, &Depth);
        if (FAILED(Result))
        {
            AcFree(Prefix);
            FreeSettingPath(Path);
            return Result;
        }
        Prefix[Split - 1] = UNICODE_NULL;
        Path->SubKey = Prefix;
        return S_OK;
    }

    BOOLEAN
    HasSubKey(
        _In_ const SETTING_PATH *Path)
    {
        return Path->SubKey && *Path->SubKey;
    }

    /* RegGetValueW of this tree rejects the state types even with RRF_RT_ANY */
    LONG
    QueryValue(
        _In_ HKEY Key,
        _In_opt_ PCWSTR SubKey,
        _In_ PCWSTR Name,
        _Out_opt_ PDWORD Type,
        _Out_writes_bytes_opt_(*Size) PVOID Data,
        _Inout_ PDWORD Size)
    {
        HKEY Target = Key;
        LONG Error;

        if (SubKey && *SubKey)
        {
            Error = RegOpenKeyExW(Key, SubKey, 0, KEY_QUERY_VALUE, &Target);
            if (Error != ERROR_SUCCESS)
                return Error;
        }
        Error = RegQueryValueExW(Target, Name, nullptr, Type, (LPBYTE)Data, Size);
        if (Target != Key)
            RegCloseKey(Target);
        return Error;
    }

    /* Key the value of a setting lives in; Opened is set when the caller must close it */
    HRESULT
    CreateSettingKey(
        _In_ HKEY Key,
        _In_ const SETTING_PATH *Path,
        _Out_ PHKEY Target,
        _Out_ PBOOLEAN Opened)
    {
        LONG Error;

        *Target = Key;
        *Opened = FALSE;
        if (!HasSubKey(Path))
            return S_OK;

        Error = RegCreateKeyExW(Key, Path->SubKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, Target, nullptr);
        if (Error != ERROR_SUCCESS)
        {
            *Target = nullptr;
            return AcStateError(HRESULT_FROM_WIN32(Error), HRESULT_FROM_WIN32(ERROR_STATE_CREATE_CONTAINER_FAILED));
        }
        *Opened = TRUE;
        return S_OK;
    }

    /* Opens or creates the key of a container below Parent; an empty path shares Parent */
    HRESULT
    OpenContainerKey(
        _Inout_ PAC_STATE_CONTAINER Container,
        _In_ HKEY Parent,
        _In_opt_ PCWSTR Path,
        _In_ ULONG ParentDepth,
        _In_ DWORD Disposition)
    {
        ULONG Depth;
        HKEY Key;
        HRESULT Result;
        LONG Error;

        Result = NestedDepth(ParentDepth, Path, &Depth);
        if (FAILED(Result))
            return Result;

        if (!Path || !*Path)
        {
            Container->Key = Parent;
            Container->Depth = ParentDepth;
            return S_OK;
        }

        Error = RegOpenKeyExW(Parent, Path, 0, KEY_ALL_ACCESS, &Key);
        if (Error != ERROR_SUCCESS)
        {
            if (Disposition == AC_DISPOSITION_OPEN)
                return AcStateError(HRESULT_FROM_WIN32(Error), HRESULT_FROM_WIN32(ERROR_STATE_OPEN_CONTAINER_FAILED));

            Error = RegCreateKeyExW(Parent, Path, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &Key, nullptr);
            if (Error != ERROR_SUCCESS)
                return AcStateError(HRESULT_FROM_WIN32(Error), HRESULT_FROM_WIN32(ERROR_STATE_CREATE_CONTAINER_FAILED));
            Container->CreatedNew = TRUE;
        }

        Container->Key = Key;
        Container->Depth = Depth;
        return S_OK;
    }

    PAC_STATE_CONTAINER
    NewContainer(VOID)
    {
        PAC_STATE_CONTAINER Container = (PAC_STATE_CONTAINER)AcAlloc(sizeof(*Container));

        if (Container)
            RtlZeroMemory(Container, sizeof(*Container));
        return Container;
    }

    VOID
    FreeContainer(
        _In_ PAC_STATE_CONTAINER Container)
    {
        if (Container->Key)
            RegCloseKey(Container->Key);
        AcFree(Container);
    }

    HRESULT
    ReadSetting(
        _In_ PAC_STATE_CONTAINER Container,
        _In_opt_ PCWSTR Name,
        _Out_ PDWORD Type,
        _Out_writes_bytes_opt_(*Length) PUCHAR Buffer,
        _Inout_ UINT32 *Length)
    {
        SETTING_PATH Path;
        DWORD Capacity = *Length;
        DWORD Size = Capacity;
        DWORD RegType = 0;
        DWORD Floor;
        DWORD ValueType;
        PUCHAR Spare;
        HRESULT Result;
        LONG Error;

        Result = SplitSetting(Name, Container->Depth, &Path);
        if (FAILED(Result))
            return Result;

        Error = QueryValue(Container->Key, Path.SubKey, Path.Value, &RegType, Buffer, &Size);
        if (Error != ERROR_SUCCESS && Error != ERROR_MORE_DATA)
        {
            *Length = 0;
            FreeSettingPath(&Path);
            return AcStateError(HRESULT_FROM_WIN32(Error), HRESULT_FROM_WIN32(ERROR_STATE_READ_SETTING_FAILED));
        }

        Floor = (RegType == REG_SZ) ? AC_STAMP_SIZE + sizeof(WCHAR) : AC_STAMP_SIZE;
        ValueType = StateType(RegType);
        if (Size < Floor || !IsStateType(ValueType))
        {
            FreeSettingPath(&Path);
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        }

        *Type = ValueType;
        *Length = Size - Floor;
        if (Error == ERROR_SUCCESS)
        {
            FreeSettingPath(&Path);
            return (Buffer || Size == Floor) ? S_OK : HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        }

        /* Only the stamp did not fit, read through a scratch copy */
        if (Size - Capacity > Floor)
        {
            FreeSettingPath(&Path);
            return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        }

        Spare = (PUCHAR)AcAlloc(Size);
        if (!Spare)
        {
            FreeSettingPath(&Path);
            return E_OUTOFMEMORY;
        }
        Error = QueryValue(Container->Key, Path.SubKey, Path.Value, &RegType, Spare, &Size);
        FreeSettingPath(&Path);
        if (Error != ERROR_SUCCESS)
        {
            *Length = 0;
            AcFree(Spare);
            return AcStateError(HRESULT_FROM_WIN32(Error), HRESULT_FROM_WIN32(ERROR_STATE_READ_SETTING_FAILED));
        }
        if (Size < Floor || Size - Floor > Capacity)
        {
            *Length = (Size >= Floor) ? Size - Floor : 0;
            AcFree(Spare);
            return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        }

        *Length = Size - Floor;
        RtlCopyMemory(Buffer, Spare, Size - Floor);
        AcFree(Spare);
        return S_OK;
    }

    HRESULT
    WriteSetting(
        _In_ PAC_STATE_CONTAINER Container,
        _In_opt_ PCWSTR Name,
        _In_ DWORD Type,
        _In_reads_bytes_opt_(Length) const VOID *Data,
        _In_ ULONG Length,
        _In_opt_ const FILETIME *Stamp)
    {
        SETTING_PATH Path;
        FILETIME Now;
        PUCHAR Blob;
        HKEY Target;
        BOOLEAN Opened;
        HRESULT Result;
        LONG Error;

        Result = SplitSetting(Name, Container->Depth, &Path);
        if (FAILED(Result))
            return Result;

        Blob = (PUCHAR)AcAlloc(Length + AC_STAMP_SIZE);
        if (!Blob)
        {
            FreeSettingPath(&Path);
            return E_OUTOFMEMORY;
        }
        if (Length)
            RtlCopyMemory(Blob, Data, Length);
        if (!Stamp)
        {
            GetSystemTimeAsFileTime(&Now);
            Stamp = &Now;
        }
        RtlCopyMemory(Blob + Length, Stamp, AC_STAMP_SIZE);

        Result = CreateSettingKey(Container->Key, &Path, &Target, &Opened);
        if (SUCCEEDED(Result))
        {
            Error = RegSetValueExW(Target, Path.Value, 0, RegistryType(Type), Blob, Length + AC_STAMP_SIZE);
            Result = AcStateError(HRESULT_FROM_WIN32(Error), HRESULT_FROM_WIN32(ERROR_STATE_WRITE_SETTING_FAILED));
            if (Opened)
                RegCloseKey(Target);
        }

        AcFree(Blob);
        FreeSettingPath(&Path);
        return Result;
    }

    HRESULT
    DeleteSetting(
        _In_ PAC_STATE_CONTAINER Container,
        _In_opt_ PCWSTR Name)
    {
        SETTING_PATH Path;
        HKEY Target;
        HRESULT Result;
        LONG Error;

        Result = SplitSetting(Name, Container->Depth, &Path);
        if (FAILED(Result))
            return Result;

        Error = RegOpenKeyExW(Container->Key, Path.SubKey, 0, KEY_SET_VALUE, &Target);
        if (Error != ERROR_SUCCESS)
        {
            FreeSettingPath(&Path);
            return AcStateError(HRESULT_FROM_WIN32(Error), HRESULT_FROM_WIN32(ERROR_STATE_OPEN_CONTAINER_FAILED));
        }

        Error = RegDeleteValueW(Target, Path.Value);
        RegCloseKey(Target);
        FreeSettingPath(&Path);
        return AcStateError(HRESULT_FROM_WIN32(Error), HRESULT_FROM_WIN32(ERROR_STATE_DELETE_SETTING_FAILED));
    }

    HRESULT
    QueryItemInfo(
        _In_ PAC_STATE_CONTAINER Container,
        _In_opt_ PCWSTR Name,
        _Out_ PAC_STATE_ITEM_INFO Info)
    {
        SETTING_PATH Path;
        DWORD RegType = 0;
        DWORD Size = 0;
        DWORD ValueType;
        PUCHAR Data;
        HRESULT Result;
        LONG Error;

        Result = SplitSetting(Name, Container->Depth, &Path);
        if (FAILED(Result))
            return Result;

        Error = QueryValue(Container->Key, Path.SubKey, Path.Value, &RegType, nullptr, &Size);
        if (Error != ERROR_SUCCESS)
        {
            FreeSettingPath(&Path);
            return AcStateError(HRESULT_FROM_WIN32(Error), HRESULT_FROM_WIN32(ERROR_STATE_QUERY_SETTING_FAILED));
        }
        if (Size < AC_STAMP_SIZE)
        {
            FreeSettingPath(&Path);
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        }

        for (;;)
        {
            Data = (PUCHAR)AcAlloc(Size);
            if (!Data)
            {
                FreeSettingPath(&Path);
                return E_OUTOFMEMORY;
            }
            Error = QueryValue(Container->Key, Path.SubKey, Path.Value, &RegType, Data, &Size);
            if (Error != ERROR_MORE_DATA)
                break;
            AcFree(Data);
        }
        FreeSettingPath(&Path);

        if (Error != ERROR_SUCCESS)
        {
            AcFree(Data);
            return AcStateError(HRESULT_FROM_WIN32(Error), HRESULT_FROM_WIN32(ERROR_STATE_QUERY_SETTING_FAILED));
        }

        ValueType = StateType(RegType);
        if (ValueType == AC_TYPE_INVALID || Size < AC_STAMP_SIZE)
        {
            AcFree(Data);
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATATYPE);
        }

        Info->ItemType = (ValueType == AC_TYPE_COMPOSITE) ? AC_ITEM_COMPOSITE : AC_ITEM_SETTING;
        Info->ValueType = ValueType;
        RtlCopyMemory(&Info->LastModified, Data + Size - AC_STAMP_SIZE, AC_STAMP_SIZE);
        AcFree(Data);
        return S_OK;
    }

    /*
     * Enumerators lay items out back to back in the caller buffer, each followed by its name. Once
     * an item does not fit it is only counted, so the caller learns the size to retry with.
     */
    typedef struct _ITEM_SINK
    {
        PUCHAR Cursor;
        PAC_STATE_ITEM Last;
        ULONG Capacity;
        ULONG Needed;
        BOOLEAN Overflow;
        WCHAR Spare[AC_SPARE_NAME];
    } ITEM_SINK;

    VOID
    SinkInit(
        _Out_ ITEM_SINK *Sink,
        _In_opt_ PAC_STATE_ITEM Items,
        _In_ ULONG Capacity)
    {
        Sink->Cursor = (PUCHAR)Items;
        Sink->Last = nullptr;
        Sink->Capacity = Capacity;
        Sink->Needed = 0;
        Sink->Overflow = FALSE;
    }

    /* Hands out where the next name goes and how many characters it may take */
    PWSTR
    SinkName(
        _Inout_ ITEM_SINK *Sink,
        _Out_ PULONG Count,
        _Out_ PBOOLEAN Inline)
    {
        ULONG Room = (Sink->Capacity >= Sink->Needed) ? Sink->Capacity - Sink->Needed : 0;

        if (Sink->Cursor && Room >= sizeof(AC_STATE_ITEM) + sizeof(DWORD))
        {
            *Inline = TRUE;
            *Count = (Room - sizeof(AC_STATE_ITEM)) / sizeof(WCHAR);
            return (PWSTR)(Sink->Cursor + sizeof(AC_STATE_ITEM));
        }
        *Inline = FALSE;
        *Count = AC_SPARE_NAME;
        return Sink->Spare;
    }

    PWSTR
    SinkSpare(
        _Inout_ ITEM_SINK *Sink,
        _Out_ PULONG Count,
        _Out_ PBOOLEAN Inline)
    {
        *Inline = FALSE;
        *Count = AC_SPARE_NAME;
        return Sink->Spare;
    }

    VOID
    SinkCommit(
        _Inout_ ITEM_SINK *Sink,
        _In_ BOOLEAN Inline,
        _In_ DWORD ItemType,
        _In_ PWSTR Name,
        _In_ ULONG Count)
    {
        ULONG Size = sizeof(AC_STATE_ITEM) + (Count + 1) * sizeof(WCHAR);
        PAC_STATE_ITEM Item;

        Sink->Needed += Size;
        if (!Inline)
        {
            Sink->Overflow = TRUE;
            return;
        }

        Item = (PAC_STATE_ITEM)Sink->Cursor;
        if (Sink->Last)
            Sink->Last->Next = Item;
        Item->ItemType = ItemType;
        Item->Name = Name;
        Item->Next = nullptr;
        Sink->Last = Item;
        Sink->Cursor += Size;
    }

    HRESULT
    SinkFinish(
        _In_ const ITEM_SINK *Sink,
        _Out_ UINT32 *Length)
    {
        *Length = Sink->Needed;
        if (!Sink->Needed)
            return HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS);
        if (Sink->Overflow)
            return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        return S_OK;
    }

    HRESULT
    EnumerateKeys(
        _In_ HKEY Key,
        _Inout_ ITEM_SINK *Sink)
    {
        DWORD Index = 0;
        BOOLEAN Inline;
        ULONG Count;
        PWSTR Name;
        LONG Error;

        for (;;)
        {
            Name = SinkName(Sink, &Count, &Inline);
            Error = RegEnumKeyExW(Key, Index, Name, &Count, nullptr, nullptr, nullptr, nullptr);
            if (Error == ERROR_MORE_DATA && Inline)
            {
                Name = SinkSpare(Sink, &Count, &Inline);
                Error = RegEnumKeyExW(Key, Index, Name, &Count, nullptr, nullptr, nullptr, nullptr);
            }
            if (Error == ERROR_NO_MORE_ITEMS)
                return S_OK;
            if (Error == ERROR_MORE_DATA)
                return HRESULT_FROM_WIN32(ERROR_INTERNAL_ERROR);
            if (Error != ERROR_SUCCESS)
                return AcStateError(HRESULT_FROM_WIN32(Error), HRESULT_FROM_WIN32(ERROR_STATE_ENUMERATE_CONTAINER_FAILED));

            Index += 1;
            SinkCommit(Sink, Inline, AC_ITEM_CONTAINER, Name, Count);
        }
    }

    HRESULT
    EnumerateValues(
        _In_ HKEY Key,
        _Inout_ ITEM_SINK *Sink)
    {
        DWORD Index = 0;
        DWORD RegType;
        DWORD ValueType;
        DWORD ItemType;
        BOOLEAN Inline;
        ULONG Count;
        PWSTR Name;
        LONG Error;

        for (;;)
        {
            Name = SinkName(Sink, &Count, &Inline);
            RegType = 0;
            Error = RegEnumValueW(Key, Index, Name, &Count, nullptr, &RegType, nullptr, nullptr);
            if (Error == ERROR_MORE_DATA && Inline)
            {
                Name = SinkSpare(Sink, &Count, &Inline);
                RegType = 0;
                Error = RegEnumValueW(Key, Index, Name, &Count, nullptr, &RegType, nullptr, nullptr);
            }
            if (Error == ERROR_NO_MORE_ITEMS)
                return S_OK;
            if (Error == ERROR_MORE_DATA)
                return HRESULT_FROM_WIN32(ERROR_INTERNAL_ERROR);
            if (Error != ERROR_SUCCESS)
                return AcStateError(HRESULT_FROM_WIN32(Error), HRESULT_FROM_WIN32(ERROR_STATE_ENUMERATE_SETTINGS_FAILED));

            ValueType = StateType(RegType);
            if (ValueType == AC_TYPE_COMPOSITE)
                ItemType = AC_ITEM_COMPOSITE;
            else if (ValueType != AC_TYPE_INVALID)
                ItemType = AC_ITEM_SETTING;
            else
                ItemType = AC_ITEM_UNKNOWN;

            Index += 1;
            SinkCommit(Sink, Inline, ItemType, Name, Count);
        }
    }

    /* Atoms */

    ULONG
    NodeSize(
        _In_ ULONG NameLength,
        _In_ ULONG DataLength)
    {
        return AC_NODE_HEADER + (NameLength + 1) * sizeof(WCHAR) + DataLength;
    }

    PUCHAR
    NodeData(
        _In_ PAC_ATOM_NODE Node)
    {
        return (PUCHAR)&Node->Name[Node->NameLength + 1];
    }

    ULONG
    NodeDataLength(
        _In_ PAC_ATOM_NODE Node)
    {
        return Node->TotalSize - NodeSize(Node->NameLength, 0);
    }

    /* The node lies inside the used part of the atom and its name ends inside the node */
    BOOLEAN
    NodeFits(
        _In_ PAC_STATE_ATOM Atom,
        _In_ PAC_ATOM_NODE Node)
    {
        ULONG_PTR Room = (ULONG_PTR)(Atom->Buffer + Atom->Used) - (ULONG_PTR)Node;

        if (Room < AC_NODE_MINIMUM)
            return FALSE;
        if (Node->TotalSize > Room)
            return FALSE;
        return (ULONGLONG)NodeSize(0, 0) + (ULONGLONG)Node->NameLength * sizeof(WCHAR) <= Node->TotalSize;
    }

    HRESULT
    CheckNode(
        _In_ PAC_STATE_ATOM Atom,
        _In_ PAC_ATOM_NODE Node)
    {
        ULONG DataLength;

        if (!NodeFits(Atom, Node))
            return HRESULT_FROM_WIN32(ERROR_INVALID_BLOCK);
        if (Node->NameLength < 1 || Node->NameLength > AC_MAX_NAME)
            return HRESULT_FROM_WIN32(ERROR_INVALID_BLOCK);
        if (Node->Name[Node->NameLength] != UNICODE_NULL)
            return HRESULT_FROM_WIN32(ERROR_INVALID_BLOCK);

        DataLength = NodeDataLength(Node);
        if (DataLength > AC_MAX_VALUE)
            return HRESULT_FROM_WIN32(ERROR_INVALID_BLOCK);
        return CheckValue(Node->Type, DataLength);
    }

    /* Logged only on Windows, the atom is handed out either way */
    HRESULT
    CheckNodes(
        _In_ PAC_STATE_ATOM Atom)
    {
        ULONG Offset = 0;
        PAC_ATOM_NODE Node;
        HRESULT Result;

        if (Atom->Used > AC_MAX_COMPOSITE)
            return HRESULT_FROM_WIN32(ERROR_INVALID_BLOCK);
        while (Offset < Atom->Used)
        {
            Node = (PAC_ATOM_NODE)(Atom->Buffer + Offset);
            Result = CheckNode(Atom, Node);
            if (FAILED(Result))
                return Result;
            Offset += AC_NODE_ALIGN(Node->TotalSize);
        }
        return S_OK;
    }

    PAC_ATOM_NODE
    FindNode(
        _In_ PAC_STATE_ATOM Atom,
        _In_ PCWSTR Name)
    {
        SIZE_T Length = wcslen(Name);
        ULONG Offset = 0;
        PAC_ATOM_NODE Node;

        while (Offset < Atom->Used)
        {
            Node = (PAC_ATOM_NODE)(Atom->Buffer + Offset);
            if (!NodeFits(Atom, Node))
                break;
            if (Node->NameLength == Length && !wcsncmp(Node->Name, Name, Length))
                return Node;
            Offset += AC_NODE_ALIGN(Node->TotalSize);
        }
        return nullptr;
    }

    HRESULT
    CheckAtomName(
        _In_opt_ PCWSTR Name)
    {
        if (!Name)
            return E_INVALIDARG;
        if (!*Name)
            return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
        if (wcslen(Name) > AC_MAX_NAME)
            return HRESULT_FROM_WIN32(ERROR_STATE_SETTING_NAME_SIZE_LIMIT_EXCEEDED);
        if (wcschr(Name, L'\\'))
            return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
        return S_OK;
    }

    /* Makes room for Extra more bytes of nodes, always keeping the commit stamp slot behind them */
    HRESULT
    ReserveAtom(
        _Inout_ PAC_STATE_ATOM Atom,
        _In_ ULONG Extra)
    {
        ULONG Capacity;
        ULONG Size;
        PUCHAR Buffer;

        if (Extra <= Atom->Capacity - Atom->Used)
            return S_OK;

        Capacity = Atom->Used + Extra;
        Size = Capacity + AC_STAMP_SIZE;
        if (Size > AC_MAX_COMPOSITE)
            return HRESULT_FROM_WIN32(ERROR_STATE_COMPOSITE_SETTING_VALUE_SIZE_LIMIT_EXCEEDED);

        Buffer = (PUCHAR)AcAlloc(Size);
        if (!Buffer)
            return E_OUTOFMEMORY;
        if (Atom->Buffer)
            RtlCopyMemory(Buffer, Atom->Buffer, Atom->Used);
        AcFree(Atom->Buffer);
        Atom->Buffer = Buffer;
        Atom->Allocated = Size;
        Atom->Capacity = Capacity;
        return S_OK;
    }

    VOID
    AppendNode(
        _Inout_ PAC_STATE_ATOM Atom,
        _In_ PCWSTR Name,
        _In_ ULONG NameLength,
        _In_ DWORD Type,
        _In_reads_bytes_(DataLength) const VOID *Data,
        _In_ ULONG DataLength)
    {
        PAC_ATOM_NODE Node = (PAC_ATOM_NODE)(Atom->Buffer + Atom->Used);
        ULONG Size = NodeSize(NameLength, DataLength);

        Node->TotalSize = Size;
        Node->Type = Type;
        Node->NameLength = NameLength;
        RtlCopyMemory(Node->Name, Name, NameLength * sizeof(WCHAR));
        Node->Name[NameLength] = UNICODE_NULL;
        RtlCopyMemory(NodeData(Node), Data, DataLength);
        RtlZeroMemory((PUCHAR)Node + Size, AC_NODE_ALIGN(Size) - Size);
        Atom->Used += AC_NODE_ALIGN(Size);
    }

    HRESULT
    RemoveNode(
        _Inout_ PAC_STATE_ATOM Atom,
        _In_ PAC_ATOM_NODE Node)
    {
        ULONG Span = AC_NODE_ALIGN(Node->TotalSize);
        PUCHAR End = Atom->Buffer + Atom->Used;
        PUCHAR Next = (PUCHAR)Node + Span;

        if (Next > End)
            return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
        RtlMoveMemory(Node, Next, End - Next);
        Atom->Used -= Span;
        return S_OK;
    }

    HRESULT
    WriteAtomValue(
        _Inout_ PAC_STATE_ATOM Atom,
        _In_opt_ PCWSTR Name,
        _In_ DWORD Type,
        _In_ ULONG DataLength,
        _In_reads_bytes_(DataLength) const VOID *Data)
    {
        PAC_ATOM_NODE Node;
        ULONG NameLength;
        ULONG Size;
        ULONG OldSpan;
        HRESULT Result;

        Result = CheckAtomName(Name);
        if (FAILED(Result))
            return Result;
        if (DataLength > AC_MAX_VALUE)
            return HRESULT_FROM_WIN32(ERROR_STATE_SETTING_VALUE_SIZE_LIMIT_EXCEEDED);
        if (FAILED(CheckValue(Type, DataLength)))
            return E_INVALIDARG;

        NameLength = (ULONG)wcslen(Name);
        Size = NodeSize(NameLength, DataLength);

        AcquireSRWLockExclusive(&Atom->Lock);
        Node = FindNode(Atom, Name);
        if (Node && Node->TotalSize == Size)
        {
            /* Same footprint, rewrite in place */
            Node->Type = Type;
            RtlCopyMemory(NodeData(Node), Data, DataLength);
            ReleaseSRWLockExclusive(&Atom->Lock);
            return S_OK;
        }

        if (Node)
        {
            OldSpan = AC_NODE_ALIGN(Node->TotalSize);
            if (AC_NODE_ALIGN(Size) > Atom->Capacity + OldSpan - Atom->Used)
            {
                Result = ReserveAtom(Atom, AC_NODE_ALIGN(Size) - OldSpan);
                if (FAILED(Result))
                {
                    ReleaseSRWLockExclusive(&Atom->Lock);
                    return Result;
                }
                Node = FindNode(Atom, Name);
            }
            if (Node)
            {
                Result = RemoveNode(Atom, Node);
                if (FAILED(Result))
                {
                    ReleaseSRWLockExclusive(&Atom->Lock);
                    return Result;
                }
            }
        }
        else
        {
            Result = ReserveAtom(Atom, AC_NODE_ALIGN(Size));
            if (FAILED(Result))
            {
                ReleaseSRWLockExclusive(&Atom->Lock);
                return Result;
            }
        }

        AppendNode(Atom, Name, NameLength, Type, Data, DataLength);
        ReleaseSRWLockExclusive(&Atom->Lock);
        return S_OK;
    }

    HRESULT
    ReadAtomValue(
        _In_ PAC_STATE_ATOM Atom,
        _In_opt_ PCWSTR Name,
        _Out_ PDWORD Type,
        _Out_writes_bytes_opt_(*Length) PUCHAR Buffer,
        _Inout_ UINT32 *Length)
    {
        PAC_ATOM_NODE Node;
        ULONG Size;
        HRESULT Result;

        AcquireSRWLockShared(&Atom->Lock);
        Result = CheckAtomName(Name);
        if (FAILED(Result))
        {
            ReleaseSRWLockShared(&Atom->Lock);
            return Result;
        }

        Node = FindNode(Atom, Name);
        if (!Node)
        {
            ReleaseSRWLockShared(&Atom->Lock);
            return HRESULT_FROM_WIN32(ERROR_OBJECT_NOT_FOUND);
        }

        *Type = Node->Type;
        Size = NodeDataLength(Node);
        if (Buffer && *Length >= Size)
        {
            RtlCopyMemory(Buffer, NodeData(Node), Size);
            Result = S_OK;
        }
        else
        {
            Result = HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        }
        *Length = Size;
        ReleaseSRWLockShared(&Atom->Lock);
        return Result;
    }

    HRESULT
    DeleteAtomValue(
        _Inout_ PAC_STATE_ATOM Atom,
        _In_opt_ PCWSTR Name)
    {
        PAC_ATOM_NODE Node;
        HRESULT Result;

        Result = CheckAtomName(Name);
        if (FAILED(Result))
            return Result;

        AcquireSRWLockExclusive(&Atom->Lock);
        Node = FindNode(Atom, Name);
        Result = Node ? RemoveNode(Atom, Node) : HRESULT_FROM_WIN32(ERROR_OBJECT_NOT_FOUND);
        ReleaseSRWLockExclusive(&Atom->Lock);
        return Result;
    }

    HRESULT
    QueryAtomValue(
        _In_ PAC_STATE_ATOM Atom,
        _In_opt_ PCWSTR Name,
        _Out_ PDWORD Type)
    {
        PAC_ATOM_NODE Node;
        HRESULT Result;

        Result = CheckAtomName(Name);
        if (FAILED(Result))
            return Result;

        AcquireSRWLockShared(&Atom->Lock);
        Node = FindNode(Atom, Name);
        if (Node)
            *Type = Node->Type;
        ReleaseSRWLockShared(&Atom->Lock);
        return Node ? S_OK : HRESULT_FROM_WIN32(ERROR_OBJECT_NOT_FOUND);
    }

    HRESULT
    EnumerateAtom(
        _In_ PAC_STATE_ATOM Atom,
        _Out_writes_bytes_opt_(*Length) PAC_STATE_ITEM Items,
        _Inout_ UINT32 *Length)
    {
        ITEM_SINK *Sink;
        PAC_ATOM_NODE Node;
        ULONG Offset = 0;
        BOOLEAN Inline;
        ULONG Count;
        PWSTR Name;
        HRESULT Result;

        Sink = (ITEM_SINK *)AcAlloc(sizeof(*Sink));
        if (!Sink)
            return E_OUTOFMEMORY;
        SinkInit(Sink, Items, *Length);

        AcquireSRWLockShared(&Atom->Lock);
        while (Offset < Atom->Used)
        {
            Node = (PAC_ATOM_NODE)(Atom->Buffer + Offset);
            if (!NodeFits(Atom, Node))
                break;

            Name = SinkName(Sink, &Count, &Inline);
            if (Node->NameLength > Count - 1)
                Name = SinkSpare(Sink, &Count, &Inline);
            if (Node->NameLength > Count - 1)
            {
                ReleaseSRWLockShared(&Atom->Lock);
                AcFree(Sink);
                return HRESULT_FROM_WIN32(ERROR_INTERNAL_ERROR);
            }

            RtlCopyMemory(Name, Node->Name, Node->NameLength * sizeof(WCHAR));
            Name[Node->NameLength] = UNICODE_NULL;
            SinkCommit(Sink, Inline, AC_ITEM_SETTING, Name, Node->NameLength);
            Offset += AC_NODE_ALIGN(Node->TotalSize);
        }
        ReleaseSRWLockShared(&Atom->Lock);

        Result = SinkFinish(Sink, Length);
        AcFree(Sink);
        return Result;
    }

    VOID
    FreeAtom(
        _In_ PAC_STATE_ATOM Atom)
    {
        AcFree(Atom->Buffer);
        AcFree(Atom);
    }

    PAC_STATE_ATOM
    NewAtom(VOID)
    {
        PAC_STATE_ATOM Atom = (PAC_STATE_ATOM)AcAlloc(sizeof(*Atom));

        if (!Atom)
            return nullptr;
        RtlZeroMemory(Atom, sizeof(*Atom));
        InitializeSRWLock(&Atom->Lock);
        return Atom;
    }

    HRESULT
    LoadAtom(
        _In_ PAC_STATE_CONTAINER Container,
        _In_opt_ PCWSTR Name,
        _Out_ PAC_STATE_ATOM *Loaded)
    {
        SETTING_PATH Path;
        PAC_STATE_ATOM Atom;
        DWORD RegType = 0;
        DWORD Size = 0;
        HRESULT Result;
        LONG Error;

        *Loaded = nullptr;
        Result = SplitSetting(Name, Container->Depth, &Path);
        if (FAILED(Result))
            return Result;

        Error = QueryValue(Container->Key, Path.SubKey, Path.Value, &RegType, nullptr, &Size);
        if (Error != ERROR_SUCCESS)
        {
            FreeSettingPath(&Path);
            return AcStateError(HRESULT_FROM_WIN32(Error), HRESULT_FROM_WIN32(ERROR_STATE_READ_COMPOSITE_SETTING_FAILED));
        }
        if (!IsStateType(StateType(RegType)))
        {
            FreeSettingPath(&Path);
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        }
        if (RegType != RegistryType(AC_TYPE_COMPOSITE))
        {
            FreeSettingPath(&Path);
            return HRESULT_FROM_WIN32(ERROR_DATATYPE_MISMATCH);
        }

        Atom = NewAtom();
        if (!Atom)
        {
            FreeSettingPath(&Path);
            return E_OUTOFMEMORY;
        }
        Atom->Buffer = (PUCHAR)AcAlloc((Size > AC_STAMP_SIZE) ? Size : AC_STAMP_SIZE);
        if (!Atom->Buffer)
        {
            FreeAtom(Atom);
            FreeSettingPath(&Path);
            return E_OUTOFMEMORY;
        }

        Error = QueryValue(Container->Key, Path.SubKey, Path.Value, &RegType, Atom->Buffer, &Size);
        FreeSettingPath(&Path);
        if (Error != ERROR_SUCCESS)
        {
            FreeAtom(Atom);
            return AcStateError(HRESULT_FROM_WIN32(Error), HRESULT_FROM_WIN32(ERROR_STATE_READ_COMPOSITE_SETTING_FAILED));
        }

        Atom->Used = (Size >= AC_STAMP_SIZE) ? Size - AC_STAMP_SIZE : 0;
        Atom->Capacity = Atom->Used;
        Atom->Allocated = Atom->Used + AC_STAMP_SIZE;
        (VOID)CheckNodes(Atom);

        *Loaded = Atom;
        return S_OK;
    }

    HRESULT
    CommitAtom(
        _Inout_ PAC_STATE_ATOM Atom,
        _In_ PAC_STATE_CONTAINER Container,
        _In_opt_ PCWSTR Name)
    {
        SETTING_PATH Path;
        FILETIME Now;
        HKEY Target;
        BOOLEAN Opened;
        HRESULT Result;
        LONG Error;

        AcquireSRWLockExclusive(&Atom->Lock);
        Result = SplitSetting(Name, Container->Depth, &Path);
        if (FAILED(Result))
        {
            ReleaseSRWLockExclusive(&Atom->Lock);
            return Result;
        }

        if (!Atom->Allocated)
        {
            Atom->Buffer = (PUCHAR)AcAlloc(AC_STAMP_SIZE);
            if (!Atom->Buffer)
            {
                ReleaseSRWLockExclusive(&Atom->Lock);
                FreeSettingPath(&Path);
                return E_OUTOFMEMORY;
            }
            Atom->Allocated = AC_STAMP_SIZE;
        }

        GetSystemTimeAsFileTime(&Now);
        RtlCopyMemory(Atom->Buffer + Atom->Used, &Now, AC_STAMP_SIZE);

        Result = CreateSettingKey(Container->Key, &Path, &Target, &Opened);
        if (SUCCEEDED(Result))
        {
            Error = RegSetValueExW(Target,
                                   Path.Value,
                                   0,
                                   RegistryType(AC_TYPE_COMPOSITE),
                                   Atom->Buffer,
                                   Atom->Used + AC_STAMP_SIZE);
            Result = AcStateError(HRESULT_FROM_WIN32(Error), HRESULT_FROM_WIN32(ERROR_STATE_WRITE_COMPOSITE_SETTING_FAILED));
            if (Opened)
                RegCloseKey(Target);
        }

        ReleaseSRWLockExclusive(&Atom->Lock);
        FreeSettingPath(&Path);
        return Result;
    }

    /* Locks */

    BOOLEAN
    IsOpenHandle(
        _In_opt_ HANDLE File)
    {
        return File && File != INVALID_HANDLE_VALUE;
    }

    HRESULT
    LockFileName(
        _In_ PAC_STATE_SPACE State,
        _Out_ PWSTR *FileName)
    {
        UINT32 Length = 0;
        UINT32 Capacity;
        PWSTR Name;
        HRESULT Result;

        *FileName = nullptr;
        Result = AcStateSettingsFolder(State, nullptr, &Length);
        if (Result != HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER))
            return FAILED(Result) ? Result : HRESULT_FROM_WIN32(ERROR_INTERNAL_ERROR);

        Capacity = Length + AC_CCH(AC_LOCK_FILE);
        Name = (PWSTR)AcAlloc(Capacity * sizeof(WCHAR));
        if (!Name)
            return E_OUTOFMEMORY;

        Length = Capacity;
        Result = AcStateSettingsFolder(State, Name, &Length);
        if (FAILED(Result))
        {
            AcFree(Name);
            return Result;
        }
        if (wcslen(Name) + AC_CCH(AC_LOCK_FILE) >= Capacity)
        {
            AcFree(Name);
            return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        }
        wcscat(Name, AC_LOCK_FILE);
        *FileName = Name;
        return S_OK;
    }

    VOID
    ReleaseLock(
        _Inout_ PAC_STATE_LOCK Lock)
    {
        if (IsOpenHandle(Lock->File))
            CloseHandle(Lock->File);
        Lock->File = nullptr;
    }

    VOID
    FreeLock(
        _In_ PAC_STATE_LOCK Lock)
    {
        ReleaseLock(Lock);
        AcFree(Lock->FileName);
        AcFree(Lock);
    }

    HRESULT
    NewLock(
        _In_ PAC_STATE_SPACE State,
        _Out_ PAC_STATE_LOCK *Created)
    {
        PAC_STATE_LOCK Lock;
        PWSTR FileName;
        HRESULT Result;

        *Created = nullptr;
        Result = LockFileName(State, &FileName);
        if (FAILED(Result))
            return Result;

        Lock = (PAC_STATE_LOCK)AcAlloc(sizeof(*Lock));
        if (!Lock)
        {
            AcFree(FileName);
            return E_OUTOFMEMORY;
        }
        Lock->FileName = FileName;
        Lock->File = nullptr;
        *Created = Lock;
        return S_OK;
    }

    /* Holding the lock means holding roaming.lock open without sharing */
    HRESULT
    AcquireLock(
        _Inout_ PAC_STATE_LOCK Lock,
        _In_ DWORD Flags,
        _In_ DWORD Timeout)
    {
        DWORD Attributes = (Flags & AC_LOCK_DELETE_ON_CLOSE) ? FILE_FLAG_DELETE_ON_CLOSE : 0;
        DWORD Started = GetTickCount();
        DWORD Delay = 0;
        HANDLE File;
        DWORD Error;

        if (IsOpenHandle(Lock->File))
            return HRESULT_FROM_WIN32(ERROR_LOCKED);

        do
        {
            if (Delay)
                Sleep(Delay);
            else
                Delay = AC_LOCK_RETRY_MS;

            File = CreateFileW(Lock->FileName, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, Attributes, nullptr);
            if (File != INVALID_HANDLE_VALUE)
            {
                Lock->File = File;
                return S_OK;
            }

            Error = GetLastError();
            if (Error == ERROR_FILE_NOT_FOUND || Error == ERROR_PATH_NOT_FOUND)
            {
                if (Flags & AC_LOCK_MUST_EXIST)
                    return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
            }
            else if (Error != ERROR_SHARING_VIOLATION)
            {
                return HRESULT_FROM_WIN32(Error);
            }
        } while (GetTickCount() - Started < Timeout);

        return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
    }

    /* Change notifications, WNF through whatever ntdll provides */

    typedef NTSTATUS (NTAPI *PFN_CREATE_NAME)(PWNF_STATE_NAME, WNF_STATE_NAME_LIFETIME, WNF_DATA_SCOPE, BOOLEAN, PCWNF_TYPE_ID, ULONG, PSECURITY_DESCRIPTOR);
    typedef NTSTATUS (NTAPI *PFN_DELETE_NAME)(PCWNF_STATE_NAME);
    typedef NTSTATUS (NTAPI *PFN_QUERY_DATA)(PCWNF_STATE_NAME, PCWNF_TYPE_ID, const VOID *, PWNF_CHANGE_STAMP, PVOID, PULONG);
    typedef NTSTATUS (NTAPI *PFN_UPDATE_DATA)(PCWNF_STATE_NAME, const VOID *, ULONG, PCWNF_TYPE_ID, const VOID *, WNF_CHANGE_STAMP, LOGICAL);
    typedef NTSTATUS (NTAPI *PFN_PUBLISH)(WNF_STATE_NAME, PCWNF_TYPE_ID, const VOID *, ULONG, const VOID *);
    typedef NTSTATUS (NTAPI *PFN_SUBSCRIBE)(PVOID *, WNF_STATE_NAME, WNF_CHANGE_STAMP, PWNF_USER_CALLBACK, PVOID, PCWNF_TYPE_ID, ULONG);
    typedef NTSTATUS (NTAPI *PFN_UNSUBSCRIBE)(PVOID);

    FARPROC
    NtdllRoutine(
        _In_ PCSTR Name)
    {
        HMODULE Ntdll = GetModuleHandleW(L"ntdll.dll");

        return Ntdll ? GetProcAddress(Ntdll, Name) : nullptr;
    }

    NTSTATUS
    WnfCreateName(
        _Out_ PWNF_STATE_NAME StateName,
        _In_ PSECURITY_DESCRIPTOR Descriptor)
    {
        PFN_CREATE_NAME Routine = (PFN_CREATE_NAME)NtdllRoutine("NtCreateWnfStateName");

        if (!Routine)
            return STATUS_NOT_IMPLEMENTED;
        return Routine(StateName, WnfPermanentStateName, WnfDataScopeUser, FALSE, nullptr, 0, Descriptor);
    }

    NTSTATUS
    WnfDeleteName(
        _In_ PCWNF_STATE_NAME StateName)
    {
        PFN_DELETE_NAME Routine = (PFN_DELETE_NAME)NtdllRoutine("NtDeleteWnfStateName");

        return Routine ? Routine(StateName) : STATUS_NOT_IMPLEMENTED;
    }

    /* Probes the name with an empty buffer, which is how Windows tells whether it still exists */
    NTSTATUS
    WnfProbeName(
        _In_ PCWNF_STATE_NAME StateName)
    {
        PFN_QUERY_DATA Routine = (PFN_QUERY_DATA)NtdllRoutine("NtQueryWnfStateData");
        WNF_CHANGE_STAMP Stamp = 0;
        ULONG Size = 0;

        if (!Routine)
            return STATUS_NOT_IMPLEMENTED;
        return Routine(StateName, nullptr, nullptr, &Stamp, nullptr, &Size);
    }

    NTSTATUS
    WnfPublish(
        _In_ PCWNF_STATE_NAME StateName)
    {
        PFN_PUBLISH Publish = (PFN_PUBLISH)NtdllRoutine("RtlPublishWnfStateData");
        PFN_UPDATE_DATA Update;

        if (Publish)
            return Publish(*StateName, nullptr, nullptr, 0, nullptr);
        Update = (PFN_UPDATE_DATA)NtdllRoutine("NtUpdateWnfStateData");
        if (!Update)
            return STATUS_NOT_IMPLEMENTED;
        return Update(StateName, nullptr, 0, nullptr, nullptr, 0, FALSE);
    }

    NTSTATUS
    NTAPI
    StateChanged(
        _In_ WNF_STATE_NAME StateName,
        _In_ WNF_CHANGE_STAMP ChangeStamp,
        _In_opt_ PWNF_TYPE_ID TypeId,
        _In_opt_ PVOID CallbackContext,
        _In_reads_bytes_opt_(Length) const VOID *Buffer,
        _In_ ULONG Length)
    {
        PAC_STATE_NOTIFICATION Notification = (PAC_STATE_NOTIFICATION)CallbackContext;
        BOOLEAN Same;

        UNREFERENCED_PARAMETER(Buffer);

        if (!Notification)
            return STATUS_DATA_ERROR;
        Same = RtlEqualMemory(&StateName, &Notification->StateName, sizeof(StateName));
        if ((!Same && ChangeStamp) || TypeId || Length)
            return STATUS_DATA_ERROR;

        Notification->Callback(Notification->Context);
        return STATUS_SUCCESS;
    }

    NTSTATUS
    WnfSubscribe(
        _Inout_ PAC_STATE_NOTIFICATION Notification)
    {
        PFN_SUBSCRIBE Routine = (PFN_SUBSCRIBE)NtdllRoutine("RtlSubscribeWnfStateChangeNotification");

        if (!Routine)
            return STATUS_NOT_IMPLEMENTED;
        return Routine(&Notification->Subscription, Notification->StateName, 0, StateChanged, Notification, nullptr, 0);
    }

    NTSTATUS
    WnfUnsubscribe(
        _In_ PVOID Subscription)
    {
        PFN_UNSUBSCRIBE Routine = (PFN_UNSUBSCRIBE)NtdllRoutine("RtlUnsubscribeWnfNotificationWaitForCompletion");

        if (!Routine)
            Routine = (PFN_UNSUBSCRIBE)NtdllRoutine("RtlUnsubscribeWnfStateChangeNotification");
        return Routine ? Routine(Subscription) : STATUS_NOT_IMPLEMENTED;
    }

    /* Every failure reads as a missing name, like Windows */
    HRESULT
    ReadStateName(
        _In_ PAC_STATE_SPACE State,
        _Out_ PWNF_STATE_NAME StateName)
    {
        DWORD Size = sizeof(*StateName);
        HKEY Key;
        LONG Error;

        if (FAILED(AcStateOpenRoamingKey(State, KEY_QUERY_VALUE, &Key)))
            return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        Error = RegGetValueW(Key, nullptr, AC_WNF_VALUE, RRF_RT_REG_BINARY, nullptr, StateName, &Size);
        RegCloseKey(Key);
        return (Error == ERROR_SUCCESS) ? S_OK : HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    }

    HRESULT
    WriteStateName(
        _In_ PAC_STATE_SPACE State,
        _In_ const WNF_STATE_NAME *StateName)
    {
        HKEY Key;
        HRESULT Result;
        LONG Error;

        Result = AcStateCreateRoamingKey(State, &Key);
        if (FAILED(Result))
            return Result;
        Error = RegSetValueExW(Key, AC_WNF_VALUE, 0, REG_BINARY, (const BYTE *)StateName, sizeof(*StateName));
        RegCloseKey(Key);
        return HRESULT_FROM_WIN32(Error);
    }

    HRESULT
    DeleteStateName(
        _In_ PAC_STATE_SPACE State)
    {
        HKEY Key;
        HRESULT Result;
        LONG Error;

        Result = AcStateOpenRoamingKey(State, KEY_ALL_ACCESS, &Key);
        if (FAILED(Result))
            return Result;
        Error = RegDeleteValueW(Key, AC_WNF_VALUE);
        RegCloseKey(Key);
        return HRESULT_FROM_WIN32(Error);
    }

    /* HKLM\...\Appx\PackageState\<sid>, the machine wide list of registered names */
    HRESULT
    PackageStateKey(
        _In_ PAC_STATE_SPACE State,
        _In_ BOOLEAN Create,
        _Out_ PHKEY Key)
    {
        SIZE_T PrefixLength = AC_CCH(AC_PACKAGE_STATE_KEY);
        SIZE_T SidLength;
        PWSTR AppxPath;
        PWSTR SubPath;
        HKEY Appx;
        LONG Error;

        *Key = nullptr;
        if (!State->UserSid || !*State->UserSid)
            return E_INVALIDARG;

        AppxPath = AcStateMachinePath(AC_APPX_KEY);
        if (!AppxPath)
            return E_OUTOFMEMORY;
        Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, AppxPath, 0, KEY_ALL_ACCESS, &Appx);
        AcFree(AppxPath);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);

        SidLength = wcslen(State->UserSid);
        SubPath = (PWSTR)AcAlloc((PrefixLength + SidLength + 1) * sizeof(WCHAR));
        if (!SubPath)
        {
            RegCloseKey(Appx);
            return E_OUTOFMEMORY;
        }
        RtlCopyMemory(SubPath, AC_PACKAGE_STATE_KEY, PrefixLength * sizeof(WCHAR));
        RtlCopyMemory(SubPath + PrefixLength, State->UserSid, (SidLength + 1) * sizeof(WCHAR));

        if (Create)
            Error = RegCreateKeyExW(Appx, SubPath, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, Key, nullptr);
        else
            Error = RegOpenKeyExW(Appx, SubPath, 0, KEY_ALL_ACCESS, Key);
        AcFree(SubPath);
        RegCloseKey(Appx);
        return HRESULT_FROM_WIN32(Error);
    }

    HRESULT
    AddStateNameToList(
        _In_ const WNF_STATE_NAME *StateName,
        _In_ PAC_STATE_SPACE State)
    {
        HKEY UserKey;
        HKEY FamilyKey;
        HRESULT Result;
        LONG Error;

        Result = PackageStateKey(State, TRUE, &UserKey);
        if (FAILED(Result))
            return Result;
        Error = RegCreateKeyExW(UserKey, State->Family, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &FamilyKey, nullptr);
        RegCloseKey(UserKey);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);
        Error = RegSetValueExW(FamilyKey, AC_WNF_VALUE, 0, REG_BINARY, (const BYTE *)StateName, sizeof(*StateName));
        RegCloseKey(FamilyKey);
        return HRESULT_FROM_WIN32(Error);
    }

    HRESULT
    RemoveStateNameFromList(
        _In_ PAC_STATE_SPACE State)
    {
        HKEY UserKey;
        HRESULT Result;
        LONG Error;

        Result = PackageStateKey(State, FALSE, &UserKey);
        if (FAILED(Result))
            return Result;
        Error = RegDeleteTreeW(UserKey, State->Family);
        RegCloseKey(UserKey);
        return HRESULT_FROM_WIN32(Error);
    }

    HRESULT
    UnregisterName(
        _In_ PAC_STATE_SPACE State)
    {
        WNF_STATE_NAME StateName;
        HANDLE Token = nullptr;
        NTSTATUS Status;
        HRESULT Result;

        Result = ReadStateName(State, &StateName);
        if (Result == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || Result == HRESULT_FROM_WIN32(ERROR_NOT_FOUND))
            return S_OK;
        if (FAILED(Result))
            return Result;

        Status = WnfDeleteName(&StateName);
        if (!NT_SUCCESS(Status))
        {
            Result = FromStatus(Status);
            if (Result == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
            {
                /* Already gone is fine, anything else still holding the name is not */
                if (WnfProbeName(&StateName) != STATUS_OBJECT_NAME_NOT_FOUND)
                    return Result;
            }
            else if (FAILED(Result))
            {
                return Result;
            }
        }

        (VOID)DeleteStateName(State);

        /* The machine list is written as the process, not as an impersonated caller */
        if (OpenThreadToken(GetCurrentThread(), TOKEN_IMPERSONATE, TRUE, &Token))
        {
            if (!SetThreadToken(nullptr, nullptr))
            {
                CloseHandle(Token);
                Token = nullptr;
            }
        }
        else
        {
            Token = nullptr;
        }

        (VOID)RemoveStateNameFromList(State);

        if (Token)
        {
            SetThreadToken(nullptr, Token);
            CloseHandle(Token);
        }
        return S_OK;
    }

    HRESULT
    RegisterName(
        _In_ PAC_STATE_SPACE State,
        _In_ PSECURITY_DESCRIPTOR Descriptor)
    {
        WNF_STATE_NAME StateName;
        HRESULT Result;

        RtlZeroMemory(&StateName, sizeof(StateName));
        Result = FromStatus(WnfCreateName(&StateName, Descriptor));
        if (FAILED(Result))
            return Result;

        Result = WriteStateName(State, &StateName);
        if (FAILED(Result))
        {
            (VOID)UnregisterName(State);
            return Result;
        }

        /* Only logged on Windows */
        (VOID)AddStateNameToList(&StateName, State);
        return S_OK;
    }

    HRESULT
    Unsubscribe(
        _Inout_ PAC_STATE_NOTIFICATION Notification)
    {
        NTSTATUS Status;

        if (!Notification->Subscription)
            return S_OK;
        Status = WnfUnsubscribe(Notification->Subscription);
        if (!NT_SUCCESS(Status))
            return FromStatus(Status);

        Notification->Callback = nullptr;
        Notification->Context = nullptr;
        Notification->Subscription = nullptr;
        return S_OK;
    }

    /* Roaming time stamps */

    const ULONGLONG ReservedBegin = 0;
    const ULONGLONG ReservedEnd = ~0ULL;

    ULONGLONG
    TimeValue(
        _In_ const FILETIME *Time)
    {
        return ((ULONGLONG)Time->dwHighDateTime << 32) | Time->dwLowDateTime;
    }

    BOOLEAN
    IsValidOverride(
        _In_ const FILETIME *Time)
    {
        ULONGLONG Value = TimeValue(Time);

        return Value != ReservedBegin && Value != ReservedEnd;
    }

    BOOLEAN
    IsValidRange(
        _In_ const FILETIME *Begin,
        _In_ const FILETIME *End)
    {
        return TimeValue(Begin) != ReservedBegin &&
               TimeValue(End) != ReservedEnd &&
               TimeValue(Begin) <= TimeValue(End);
    }

    BOOLEAN
    IsInRange(
        _In_ const FILETIME *Begin,
        _In_ const FILETIME *End,
        _In_ const FILETIME *Time)
    {
        return TimeValue(Begin) <= TimeValue(Time) && TimeValue(Time) <= TimeValue(End);
    }

    typedef struct _TIME_RANGE
    {
        FILETIME Begin;
        FILETIME End;
        FILETIME Override;
    } TIME_RANGE;

    /* Enumerates one item type into a heap buffer, growing it until everything fits */
    HRESULT
    CollectItems(
        _In_ PAC_STATE_CONTAINER Container,
        _In_ DWORD ItemType,
        _Out_ PAC_STATE_ITEM *Items)
    {
        PAC_STATE_ITEM Buffer = nullptr;
        UINT32 Length = 0;
        DWORD Error;

        *Items = nullptr;
        while (!EnumerateStateContainerItems(Container, ItemType, Buffer, &Length))
        {
            Error = GetLastError();
            if (Error == ERROR_NO_MORE_ITEMS)
            {
                AcFree(Buffer);
                return S_OK;
            }
            if (Error != ERROR_INSUFFICIENT_BUFFER)
            {
                AcFree(Buffer);
                return HRESULT_FROM_WIN32(Error);
            }
            AcFree(Buffer);
            Buffer = (PAC_STATE_ITEM)AcAlloc(Length);
            if (!Buffer)
                return E_OUTOFMEMORY;
        }

        if (!Length)
        {
            AcFree(Buffer);
            return S_OK;
        }
        *Items = Buffer;
        return S_OK;
    }

    HRESULT
    RestampSetting(
        _In_ PAC_STATE_CONTAINER Container,
        _In_ PCWSTR Name,
        _In_ const TIME_RANGE *Range)
    {
        DWORD RegType = 0;
        DWORD Size = 0;
        FILETIME Stamp;
        PUCHAR Data;
        LONG Error;

        Error = QueryValue(Container->Key, nullptr, Name, nullptr, nullptr, &Size);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);

        Data = (PUCHAR)AcAlloc(Size ? Size : 1);
        if (!Data)
            return E_OUTOFMEMORY;
        Error = QueryValue(Container->Key, nullptr, Name, &RegType, Data, &Size);
        if (Error != ERROR_SUCCESS)
        {
            AcFree(Data);
            return HRESULT_FROM_WIN32(Error);
        }
        if (Size < AC_STAMP_SIZE || StateType(RegType) == AC_TYPE_INVALID)
        {
            AcFree(Data);
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        }

        RtlCopyMemory(&Stamp, Data + Size - AC_STAMP_SIZE, AC_STAMP_SIZE);
        if (IsInRange(&Range->Begin, &Range->End, &Stamp))
        {
            RtlCopyMemory(Data + Size - AC_STAMP_SIZE, &Range->Override, AC_STAMP_SIZE);
            Error = RegSetValueExW(Container->Key, Name, 0, RegType, Data, Size);
        }
        AcFree(Data);
        return HRESULT_FROM_WIN32(Error);
    }

    HRESULT
    RestampSettings(
        _In_ PAC_STATE_CONTAINER Container,
        _In_ const TIME_RANGE *Range)
    {
        PAC_STATE_ITEM Items;
        PAC_STATE_ITEM Item;
        HRESULT First = S_OK;
        HRESULT Result;

        Result = CollectItems(Container, AC_ITEM_SETTING, &Items);
        if (FAILED(Result) || !Items)
            return Result;

        for (Item = Items; Item; Item = Item->Next)
        {
            Result = RestampSetting(Container, Item->Name, Range);
            if (SUCCEEDED(First))
                First = Result;
        }
        AcFree(Items);
        return First;
    }

    /* One open container on the walk stack with the children still to visit */
    typedef struct _WALK_FRAME
    {
        PAC_STATE_CONTAINER Container;
        PAC_STATE_ITEM Items;
        PAC_STATE_ITEM Pending;
        struct _WALK_FRAME *Below;
    } WALK_FRAME;

    VOID
    PopFrame(
        _Inout_ WALK_FRAME **Top)
    {
        WALK_FRAME *Frame = *Top;

        *Top = Frame->Below;
        CloseStateContainer(Frame->Container);
        AcFree(Frame->Items);
        AcFree(Frame);
    }

    HRESULT
    PushChildren(
        _Inout_ WALK_FRAME **Top,
        _In_ PAC_STATE_CONTAINER Container)
    {
        PAC_STATE_ITEM Items;
        WALK_FRAME *Frame;
        HRESULT Result;

        Result = CollectItems(Container, AC_ITEM_CONTAINER, &Items);
        if (FAILED(Result) || !Items)
            return Result;

        Frame = (WALK_FRAME *)AcAlloc(sizeof(*Frame));
        if (!Frame)
        {
            AcFree(Items);
            return E_OUTOFMEMORY;
        }
        Frame->Container = DuplicateStateContainerHandle(Container);
        if (!Frame->Container)
        {
            AcFree(Frame);
            AcFree(Items);
            return E_OUTOFMEMORY;
        }
        Frame->Items = Items;
        Frame->Pending = Items;
        Frame->Below = *Top;
        *Top = Frame;
        return S_OK;
    }

    HRESULT
    NextContainer(
        _Inout_ WALK_FRAME **Top,
        _Out_ PAC_STATE_CONTAINER *Next)
    {
        WALK_FRAME *Frame;

        *Next = nullptr;
        while ((Frame = *Top) != nullptr)
        {
            if (Frame->Pending)
            {
                *Next = CreateStateSubcontainer(Frame->Container, Frame->Pending->Name, AC_DISPOSITION_OPEN);
                if (!*Next)
                    return FromLastError();
                Frame->Pending = Frame->Pending->Next;
                return S_OK;
            }
            PopFrame(Top);
        }
        return S_OK;
    }

    /* Depth first over every container of the roaming locality */
    HRESULT
    RestampStructured(
        _In_ PAC_STATE_SPACE State,
        _In_ const TIME_RANGE *Range)
    {
        PAC_STATE_CONTAINER Current;
        PAC_STATE_CONTAINER Next;
        WALK_FRAME *Top = nullptr;
        HRESULT First = S_OK;
        HRESULT Result;

        Current = CreateStateContainer(State, AC_BUCKET_ROAMING, nullptr, AC_DISPOSITION_CREATE);
        if (!Current)
            return FromLastError();

        while (Current)
        {
            Result = RestampSettings(Current, Range);
            if (SUCCEEDED(First))
                First = Result;
            Result = PushChildren(&Top, Current);
            if (SUCCEEDED(First))
                First = Result;
            CloseStateContainer(Current);

            Result = NextContainer(&Top, &Next);
            if (SUCCEEDED(First))
                First = Result;
            Current = Next;
        }

        while (Top)
            PopFrame(&Top);
        return First;
    }

    HRESULT
    RestampFile(
        _In_ PCWSTR Path,
        _In_ const WIN32_FIND_DATAW *Found,
        _In_ const TIME_RANGE *Range)
    {
        HANDLE File;
        BOOL Done;

        if (Found->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            return S_OK;
        if (!IsInRange(&Range->Begin, &Range->End, &Found->ftLastWriteTime))
            return S_OK;

        File = CreateFileW(Path,
                           FILE_WRITE_ATTRIBUTES,
                           FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr,
                           OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL,
                           nullptr);
        if (File == INVALID_HANDLE_VALUE)
            return FromLastError();
        Done = SetFileTime(File, nullptr, nullptr, &Range->Override);
        if (!Done)
        {
            HRESULT Result = FromLastError();

            CloseHandle(File);
            return Result;
        }
        CloseHandle(File);
        return S_OK;
    }

    HRESULT
    RestampTree(
        _In_ PCWSTR Folder,
        _In_ const TIME_RANGE *Range)
    {
        SIZE_T FolderLength = wcslen(Folder);
        WIN32_FIND_DATAW Found;
        HANDLE Search;
        PWSTR Pattern;
        PWSTR Child;
        SIZE_T NameLength;
        HRESULT Result = S_OK;

        Pattern = (PWSTR)AcAlloc((FolderLength + 3) * sizeof(WCHAR));
        if (!Pattern)
            return E_OUTOFMEMORY;
        RtlCopyMemory(Pattern, Folder, FolderLength * sizeof(WCHAR));
        RtlCopyMemory(Pattern + FolderLength, L"\\*", 3 * sizeof(WCHAR));

        Search = FindFirstFileW(Pattern, &Found);
        AcFree(Pattern);
        if (Search == INVALID_HANDLE_VALUE)
        {
            DWORD Error = GetLastError();

            if (Error == ERROR_FILE_NOT_FOUND || Error == ERROR_NO_MORE_FILES)
                return S_OK;
            return HRESULT_FROM_WIN32(Error);
        }

        do
        {
            if (!wcscmp(Found.cFileName, L".") || !wcscmp(Found.cFileName, L".."))
                continue;

            NameLength = wcslen(Found.cFileName);
            Child = (PWSTR)AcAlloc((FolderLength + NameLength + 2) * sizeof(WCHAR));
            if (!Child)
            {
                Result = E_OUTOFMEMORY;
                break;
            }
            RtlCopyMemory(Child, Folder, FolderLength * sizeof(WCHAR));
            Child[FolderLength] = L'\\';
            RtlCopyMemory(Child + FolderLength + 1, Found.cFileName, (NameLength + 1) * sizeof(WCHAR));

            if (Found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            {
                if (!(Found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                    Result = RestampTree(Child, Range);
            }
            else
            {
                Result = RestampFile(Child, &Found, Range);
            }
            AcFree(Child);
        } while (SUCCEEDED(Result) && FindNextFileW(Search, &Found));

        FindClose(Search);
        return Result;
    }

    HRESULT
    RestampUnstructured(
        _In_ PAC_STATE_SPACE State,
        _In_ const TIME_RANGE *Range)
    {
        UINT32 Length = 0;
        PWSTR Folder;
        HRESULT Result;

        GetStateFolder(State, AC_BUCKET_ROAMING, nullptr, &Length);
        Folder = (PWSTR)AcAlloc(Length * sizeof(WCHAR));
        if (!Folder)
            return E_OUTOFMEMORY;
        if (!GetStateFolder(State, AC_BUCKET_ROAMING, Folder, &Length))
        {
            Result = FromLastError();
            AcFree(Folder);
            return Result;
        }
        Result = RestampTree(Folder, Range);
        AcFree(Folder);
        return Result;
    }
}

/* Containers */

extern "C"
PAC_STATE_CONTAINER
WINAPI
CreateStateContainer(
    _In_ PAC_STATE_SPACE State,
    _In_ DWORD Persist,
    _In_opt_ PCWSTR Name,
    _In_ DWORD Disposition)
{
    PAC_STATE_CONTAINER Container = nullptr;
    HKEY Locality = nullptr;
    HRESULT Result;

    if (!State)
        Result = E_HANDLE;
    else if (Persist < AC_BUCKET_LOCAL || Persist > AC_BUCKET_CACHE)
        Result = E_INVALIDARG;
    else if (Disposition != AC_DISPOSITION_CREATE && Disposition != AC_DISPOSITION_OPEN)
        Result = E_INVALIDARG;
    else if (!(Container = NewContainer()))
        Result = E_OUTOFMEMORY;
    else
        Result = AcStateGetHive(State, Persist, &Locality);

    /* Without a path the container keeps the locality key itself */
    if (SUCCEEDED(Result))
    {
        Result = OpenContainerKey(Container, Locality, Name, 0, Disposition);
        if (FAILED(Result) || (Name && *Name))
            RegCloseKey(Locality);
    }

    if (FAILED(Result) && Container)
    {
        FreeContainer(Container);
        Container = nullptr;
    }

    SetLastError(LOWORD(Result));
    return Container;
}

extern "C"
PAC_STATE_CONTAINER
WINAPI
CreateStateSubcontainer(
    _In_ PAC_STATE_CONTAINER Parent,
    _In_ PCWSTR Name,
    _In_ DWORD Disposition)
{
    PAC_STATE_CONTAINER Container = nullptr;
    HRESULT Result;

    if (!Parent)
        Result = E_HANDLE;
    else if (!Name)
        Result = E_INVALIDARG;
    else if (!*Name)
        Result = HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
    else if (Disposition != AC_DISPOSITION_CREATE && Disposition != AC_DISPOSITION_OPEN)
        Result = E_INVALIDARG;
    else if (!(Container = NewContainer()))
        Result = E_OUTOFMEMORY;
    else
        Result = OpenContainerKey(Container, Parent->Key, Name, Parent->Depth, Disposition);

    if (FAILED(Result) && Container)
    {
        FreeContainer(Container);
        Container = nullptr;
    }

    SetLastError(LOWORD(Result));
    return Container;
}

extern "C"
BOOL
WINAPI
CloseStateContainer(
    _In_ PAC_STATE_CONTAINER Container)
{
    if (!Container)
        return Finish(E_HANDLE);
    FreeContainer(Container);
    return Finish(S_OK);
}

extern "C"
BOOL
WINAPI
DeleteStateContainer(
    _In_ PAC_STATE_CONTAINER Container,
    _In_ PCWSTR Name)
{
    ULONG Depth;
    HRESULT Result;
    LONG Error;

    if (!Container)
        return Finish(E_HANDLE);
    if (!Name)
        return Finish(E_INVALIDARG);
    if (!*Name)
        return Finish(HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME));

    Result = NestedDepth(Container->Depth, Name, &Depth);
    if (FAILED(Result))
        return Finish(Result);

    Error = RegDeleteTreeW(Container->Key, Name);
    return Finish(AcStateError(HRESULT_FROM_WIN32(Error), HRESULT_FROM_WIN32(ERROR_STATE_DELETE_CONTAINER_FAILED)));
}

extern "C"
PAC_STATE_CONTAINER
WINAPI
DuplicateStateContainerHandle(
    _In_ PAC_STATE_CONTAINER Container)
{
    PAC_STATE_CONTAINER Copy = nullptr;
    HANDLE Key;
    HRESULT Result;

    if (!Container)
    {
        Result = E_HANDLE;
    }
    else if (!(Copy = NewContainer()))
    {
        Result = E_OUTOFMEMORY;
    }
    else if (!DuplicateHandle(GetCurrentProcess(),
                              Container->Key,
                              GetCurrentProcess(),
                              &Key,
                              KEY_ALL_ACCESS,
                              FALSE,
                              DUPLICATE_SAME_ACCESS))
    {
        Result = FromLastError();
        AcFree(Copy);
        Copy = nullptr;
    }
    else
    {
        Copy->Key = (HKEY)Key;
        Copy->Depth = Container->Depth;
        Result = S_OK;
    }

    SetLastError(LOWORD(Result));
    return Copy;
}

extern "C"
BOOL
WINAPI
GetStateContainerDepth(
    _In_ PAC_STATE_CONTAINER Container,
    _Out_ PULONG Depth)
{
    if (!Container)
        return Finish(E_HANDLE);
    if (!Depth)
        return Finish(E_INVALIDARG);
    *Depth = Container->Depth;
    return Finish(S_OK);
}

extern "C"
BOOL
WINAPI
QueryStateContainerCreatedNew(
    _In_ PAC_STATE_CONTAINER Container,
    _Out_ PBOOL CreatedNew)
{
    if (!Container)
        return Finish(E_HANDLE);
    if (!CreatedNew)
        return Finish(E_INVALIDARG);
    *CreatedNew = Container->CreatedNew;
    return Finish(S_OK);
}

extern "C"
BOOL
WINAPI
ReadStateContainerValue(
    _In_ PAC_STATE_CONTAINER Container,
    _In_ PCWSTR Name,
    _Out_ PDWORD Type,
    _Out_writes_bytes_opt_(*Length) PVOID Buffer,
    _Inout_ UINT32 *Length)
{
    if (!Container)
        return Finish(E_HANDLE);
    if (!Type || !Length)
        return Finish(E_INVALIDARG);
    if ((*Length && !Buffer) || (Buffer && !*Length))
        return Finish(E_INVALIDARG);
    return Finish(ReadSetting(Container, Name, Type, (PUCHAR)Buffer, Length));
}

extern "C"
BOOL
WINAPI
WriteStateContainerValue(
    _In_ PAC_STATE_CONTAINER Container,
    _In_ PCWSTR Name,
    _In_ DWORD Type,
    _In_reads_bytes_opt_(Length) const VOID *Data,
    _In_ UINT32 Length,
    _In_opt_ const FILETIME *LastModified)
{
    HRESULT Result;

    if (!Container)
        return Finish(E_HANDLE);
    if (!IsStateType(Type))
        return Finish(E_INVALIDARG);
    if (!Data && (Type != AC_TYPE_COMPOSITE || Length))
        return Finish(E_INVALIDARG);

    Result = CheckValue(Type, Length);
    if (FAILED(Result))
        return Finish(Result);
    return Finish(WriteSetting(Container, Name, Type, Data, Length, LastModified));
}

extern "C"
BOOL
WINAPI
DeleteStateContainerValue(
    _In_ PAC_STATE_CONTAINER Container,
    _In_ PCWSTR Name)
{
    if (!Container)
        return Finish(E_HANDLE);
    return Finish(DeleteSetting(Container, Name));
}

extern "C"
BOOL
WINAPI
QueryStateContainerItemInfo(
    _In_ PAC_STATE_CONTAINER Container,
    _In_ PCWSTR Name,
    _Out_ PAC_STATE_ITEM_INFO Info)
{
    if (!Container)
        return Finish(E_HANDLE);
    if (!Info)
        return Finish(E_INVALIDARG);
    return Finish(QueryItemInfo(Container, Name, Info));
}

extern "C"
BOOL
WINAPI
EnumerateStateContainerItems(
    _In_ PAC_STATE_CONTAINER Container,
    _In_ DWORD ItemType,
    _Out_writes_bytes_opt_(*Length) PAC_STATE_ITEM Items,
    _Inout_ UINT32 *Length)
{
    ITEM_SINK *Sink;
    HRESULT Result;

    if (!Container)
        return Finish(E_HANDLE);
    if (ItemType > AC_ITEM_COMPOSITE || !Length)
        return Finish(E_INVALIDARG);
    if ((*Length && !Items) || (Items && !*Length))
        return Finish(E_INVALIDARG);

    Sink = (ITEM_SINK *)AcAlloc(sizeof(*Sink));
    if (!Sink)
        return Finish(E_OUTOFMEMORY);
    SinkInit(Sink, Items, *Length);

    /* Every type other than containers lists the values */
    if (ItemType == AC_ITEM_CONTAINER)
        Result = EnumerateKeys(Container->Key, Sink);
    else
        Result = EnumerateValues(Container->Key, Sink);
    if (SUCCEEDED(Result))
        Result = SinkFinish(Sink, Length);

    AcFree(Sink);
    return Finish(Result);
}

/* Atoms */

extern "C"
PAC_STATE_ATOM
WINAPI
CreateStateAtom(VOID)
{
    PAC_STATE_ATOM Atom = NewAtom();

    SetLastError(Atom ? ERROR_SUCCESS : ERROR_OUTOFMEMORY);
    return Atom;
}

extern "C"
PAC_STATE_ATOM
WINAPI
OpenStateAtom(
    _In_ PAC_STATE_CONTAINER Container,
    _In_ PCWSTR Name)
{
    PAC_STATE_ATOM Atom = nullptr;
    HRESULT Result;

    if (!Container)
        Result = E_HANDLE;
    else
        Result = LoadAtom(Container, Name, &Atom);

    SetLastError(LOWORD(Result));
    return SUCCEEDED(Result) ? Atom : nullptr;
}

extern "C"
BOOL
WINAPI
CloseStateAtom(
    _In_ PAC_STATE_ATOM Atom)
{
    if (!Atom)
        return Finish(E_HANDLE);
    FreeAtom(Atom);
    return Finish(S_OK);
}

extern "C"
BOOL
WINAPI
CommitStateAtom(
    _In_ PAC_STATE_CONTAINER Container,
    _In_ PCWSTR Name,
    _In_ PAC_STATE_ATOM Atom)
{
    if (!Atom || !Container)
        return Finish(E_HANDLE);
    return Finish(CommitAtom(Atom, Container, Name));
}

extern "C"
BOOL
WINAPI
ReadStateAtomValue(
    _In_ PAC_STATE_ATOM Atom,
    _In_ PCWSTR Name,
    _Out_ PDWORD Type,
    _Out_writes_bytes_opt_(*Length) PVOID Buffer,
    _Inout_ UINT32 *Length)
{
    if (!Atom)
        return Finish(E_HANDLE);
    if (!Type || !Length)
        return Finish(E_INVALIDARG);
    if ((*Length && !Buffer) || (Buffer && !*Length))
        return Finish(E_INVALIDARG);
    return Finish(ReadAtomValue(Atom, Name, Type, (PUCHAR)Buffer, Length));
}

extern "C"
BOOL
WINAPI
WriteStateAtomValue(
    _In_ PAC_STATE_ATOM Atom,
    _In_ PCWSTR Name,
    _In_ DWORD Type,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ UINT32 Length)
{
    HRESULT Result;

    if (!Atom)
        return Finish(E_HANDLE);
    if (!IsStateType(Type) || !Data)
        return Finish(E_INVALIDARG);

    Result = CheckValue(Type, Length);
    if (FAILED(Result))
        return Finish(Result);
    return Finish(WriteAtomValue(Atom, Name, Type, Length, Data));
}

extern "C"
BOOL
WINAPI
DeleteStateAtomValue(
    _In_ PAC_STATE_ATOM Atom,
    _In_ PCWSTR Name)
{
    if (!Atom)
        return Finish(E_HANDLE);
    return Finish(DeleteAtomValue(Atom, Name));
}

extern "C"
BOOL
WINAPI
EnumerateStateAtomValues(
    _In_ PAC_STATE_ATOM Atom,
    _Out_writes_bytes_opt_(*Length) PAC_STATE_ITEM Items,
    _Inout_ UINT32 *Length)
{
    if (!Atom)
        return Finish(E_HANDLE);
    if (!Length)
        return Finish(E_INVALIDARG);
    if ((*Length && !Items) || (Items && !*Length))
        return Finish(E_INVALIDARG);
    return Finish(EnumerateAtom(Atom, Items, Length));
}

extern "C"
BOOL
WINAPI
QueryStateAtomValueInfo(
    _In_ PAC_STATE_ATOM Atom,
    _In_ PCWSTR Name,
    _Out_ PDWORD Type)
{
    if (!Atom)
        return Finish(E_HANDLE);
    if (!Type)
        return Finish(E_INVALIDARG);
    return Finish(QueryAtomValue(Atom, Name, Type));
}

extern "C"
BOOL
WINAPI
GetSerializedAtomBytes(
    _In_ PAC_STATE_ATOM Atom,
    _Out_writes_bytes_opt_(*Length) PVOID Buffer,
    _Inout_ UINT32 *Length)
{
    HRESULT Result;

    if (!Atom)
        return Finish(E_HANDLE);
    if (!Length)
        return Finish(E_INVALIDARG);
    if ((*Length && !Buffer) || (Buffer && !*Length))
        return Finish(E_INVALIDARG);

    AcquireSRWLockShared(&Atom->Lock);
    if (*Length >= Atom->Used)
    {
        if (Atom->Used)
            RtlCopyMemory(Buffer, Atom->Buffer, Atom->Used);
        Result = S_OK;
    }
    else
    {
        Result = HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    }
    *Length = Atom->Used;
    ReleaseSRWLockShared(&Atom->Lock);
    return Finish(Result);
}

/* Locks */

extern "C"
PAC_STATE_LOCK
WINAPI
CreateStateLock(
    _In_ PAC_STATE_SPACE State)
{
    PAC_STATE_LOCK Lock = nullptr;
    HRESULT Result;

    if (!State)
        Result = E_HANDLE;
    else
        Result = NewLock(State, &Lock);

    SetLastError(LOWORD(Result));
    return SUCCEEDED(Result) ? Lock : nullptr;
}

extern "C"
BOOL
WINAPI
CloseStateLock(
    _In_ PAC_STATE_LOCK Lock)
{
    if (!Lock)
        return Finish(E_HANDLE);
    FreeLock(Lock);
    return Finish(S_OK);
}

extern "C"
BOOL
WINAPI
AcquireStateLock(
    _In_ PAC_STATE_LOCK Lock,
    _In_ DWORD Flags,
    _In_ DWORD Timeout)
{
    HRESULT Result;

    if (!Lock)
        return Finish(E_HANDLE);

    Result = AcquireLock(Lock, Flags, Timeout);
    if (Result == AC_VOLUME_LOCKED)
        Result = HRESULT_FROM_WIN32(ERROR_INTERNAL_ERROR);
    return Finish(Result);
}

extern "C"
BOOL
WINAPI
ReleaseStateLock(
    _In_ PAC_STATE_LOCK Lock)
{
    if (!Lock)
        return Finish(E_HANDLE);
    ReleaseLock(Lock);
    return Finish(S_OK);
}

extern "C"
BOOL
WINAPI
RegisterStateLock(
    _In_ PAC_STATE_SPACE State)
{
    PWSTR FileName;
    HANDLE File;
    HRESULT Result;

    if (!State)
        return Finish(E_HANDLE);

    Result = LockFileName(State, &FileName);
    if (FAILED(Result))
        return Finish(Result);

    File = CreateFileW(FileName, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (File == INVALID_HANDLE_VALUE)
    {
        Result = FromLastError();
    }
    else
    {
        CloseHandle(File);
        Result = S_OK;
    }
    AcFree(FileName);
    return Finish(Result);
}

extern "C"
BOOL
WINAPI
UnregisterStateLock(
    _In_ PAC_STATE_SPACE State,
    _In_ DWORD Timeout)
{
    PAC_STATE_LOCK Lock;
    HRESULT Result;

    if (!State)
        return Finish(E_HANDLE);

    Result = NewLock(State, &Lock);
    if (FAILED(Result))
        return Finish(Result);

    /* Taking it with delete on close removes the file once nobody holds it */
    Result = AcquireLock(Lock, AC_LOCK_DELETE_ON_CLOSE | AC_LOCK_MUST_EXIST, Timeout);
    if (Result == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
        Result = S_OK;
    else if (SUCCEEDED(Result))
        ReleaseLock(Lock);

    FreeLock(Lock);
    return Finish(Result);
}

/* Change notifications */

extern "C"
PAC_STATE_NOTIFICATION
WINAPI
CreateStateChangeNotification(
    _In_ PAC_STATE_SPACE State)
{
    PAC_STATE_NOTIFICATION Notification = nullptr;
    HRESULT Result;

    if (!State)
    {
        Result = E_HANDLE;
    }
    else
    {
        Notification = (PAC_STATE_NOTIFICATION)AcAlloc(sizeof(*Notification));
        if (!Notification)
        {
            Result = E_OUTOFMEMORY;
        }
        else
        {
            RtlZeroMemory(Notification, sizeof(*Notification));
            Result = ReadStateName(State, &Notification->StateName);
            if (FAILED(Result))
            {
                AcFree(Notification);
                Notification = nullptr;
            }
        }
    }

    SetLastError(LOWORD(Result));
    return Notification;
}

extern "C"
BOOL
WINAPI
CloseStateChangeNotification(
    _In_ PAC_STATE_NOTIFICATION Notification)
{
    if (!Notification)
        return Finish(E_HANDLE);
    (VOID)Unsubscribe(Notification);
    AcFree(Notification);
    return Finish(S_OK);
}

extern "C"
BOOL
WINAPI
CheckIfStateChangeNotificationExists(
    _In_ PAC_STATE_SPACE State,
    _Out_ PBOOL Exists)
{
    WNF_STATE_NAME StateName;
    NTSTATUS Status;
    HRESULT Result;

    if (!State)
        return Finish(E_HANDLE);
    if (!Exists)
        return Finish(E_INVALIDARG);

    Result = ReadStateName(State, &StateName);
    if (Result == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
    {
        *Exists = FALSE;
        return Finish(S_OK);
    }
    if (FAILED(Result))
        return Finish(Result);

    Status = WnfProbeName(&StateName);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
    {
        *Exists = FALSE;
        return Finish(S_OK);
    }
    if (!NT_SUCCESS(Status))
        return Finish(FromStatus(Status));

    *Exists = TRUE;
    return Finish(S_OK);
}

extern "C"
BOOL
WINAPI
RegisterStateChangeNotification(
    _In_ PAC_STATE_SPACE State,
    _In_ PSECURITY_DESCRIPTOR Descriptor)
{
    if (!State)
        return Finish(E_HANDLE);
    if (!Descriptor)
        return Finish(E_INVALIDARG);
    return Finish(RegisterName(State, Descriptor));
}

extern "C"
BOOL
WINAPI
UnregisterStateChangeNotification(
    _In_ PAC_STATE_SPACE State)
{
    if (!State)
        return Finish(E_HANDLE);
    return Finish(UnregisterName(State));
}

extern "C"
BOOL
WINAPI
SubscribeStateChangeNotification(
    _In_ PAC_STATE_NOTIFICATION Notification,
    _In_ AC_STATE_CALLBACK Callback,
    _In_opt_ PVOID Context)
{
    if (!Notification)
        return Finish(E_HANDLE);
    if (!Callback)
        return Finish(E_INVALIDARG);
    if (Notification->Subscription)
        return Finish(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));

    Notification->Callback = Callback;
    Notification->Context = Context;
    return Finish(FromStatus(WnfSubscribe(Notification)));
}

extern "C"
BOOL
WINAPI
UnsubscribeStateChangeNotification(
    _In_ PAC_STATE_NOTIFICATION Notification)
{
    if (!Notification)
        return Finish(E_HANDLE);
    return Finish(Unsubscribe(Notification));
}

extern "C"
BOOL
WINAPI
PublishStateChangeNotification(
    _In_ PAC_STATE_NOTIFICATION Notification)
{
    if (!Notification)
        return Finish(E_HANDLE);
    return Finish(FromStatus(WnfPublish(&Notification->StateName)));
}

/* Roaming time stamps */

extern "C"
BOOL
WINAPI
GetRoamingLastObservedChangeTime(
    _In_ PAC_STATE_SPACE State,
    _Out_ PFILETIME LastChange)
{
    DWORD Size = sizeof(*LastChange);
    BOOLEAN Missing = FALSE;
    HRESULT Result;
    HKEY Key;
    LONG Error;

    if (!State)
        return Finish(E_HANDLE);
    if (!LastChange)
        return Finish(E_INVALIDARG);

    Result = AcStateOpenRoamingKey(State, KEY_QUERY_VALUE, &Key);
    if (Result == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
    {
        Missing = TRUE;
        Result = S_OK;
    }
    else if (SUCCEEDED(Result))
    {
        Error = RegGetValueW(Key, nullptr, AC_LAST_CHANGE_VALUE, RRF_RT_REG_BINARY, nullptr, LastChange, &Size);
        RegCloseKey(Key);
        if (Error == ERROR_FILE_NOT_FOUND || !IsValidOverride(LastChange))
            Missing = TRUE;
        else
            Result = HRESULT_FROM_WIN32(Error);
    }

    /* Nothing observed yet reads as the first time stamp past the reserved one */
    if (Missing)
    {
        LastChange->dwLowDateTime = 0;
        LastChange->dwHighDateTime = 1;
    }
    return Finish(Result);
}

extern "C"
BOOL
WINAPI
SetRoamingLastObservedChangeTime(
    _In_ PAC_STATE_SPACE State,
    _In_ const FILETIME *LastChange)
{
    HRESULT Result;
    HKEY Key;
    LONG Error;

    if (!State)
        return Finish(E_HANDLE);
    if (!LastChange)
        return Finish(E_INVALIDARG);
    if (!IsValidOverride(LastChange))
        return Finish(HRESULT_FROM_WIN32(ERROR_INVALID_TIME));

    Result = AcStateCreateRoamingKey(State, &Key);
    if (FAILED(Result))
        return Finish(Result);
    Error = RegSetValueExW(Key, AC_LAST_CHANGE_VALUE, 0, REG_BINARY, (const BYTE *)LastChange, sizeof(*LastChange));
    RegCloseKey(Key);
    return Finish(HRESULT_FROM_WIN32(Error));
}

extern "C"
BOOL
WINAPI
OverrideRoamingDataModificationTimesInRange(
    _In_ PAC_STATE_SPACE State,
    _In_ const FILETIME *RangeBegin,
    _In_ const FILETIME *RangeEnd,
    _In_ const FILETIME *Override)
{
    TIME_RANGE Range;
    HRESULT Structured = S_OK;
    HRESULT Unstructured = S_OK;
    ULONG Attempt;

    if (!State)
        return Finish(E_HANDLE);
    if (!RangeBegin || !RangeEnd || !Override)
        return Finish(E_INVALIDARG);
    if (!IsValidRange(RangeBegin, RangeEnd))
        return Finish(HRESULT_FROM_WIN32(ERROR_INVALID_TIME));

    Range.Begin = *RangeBegin;
    Range.End = *RangeEnd;
    Range.Override = *Override;

    /* A second pass picks up what changed underneath the first one */
    for (Attempt = 0; Attempt < 2; Attempt++)
    {
        Structured = RestampStructured(State, &Range);
        Unstructured = RestampUnstructured(State, &Range);
        if (SUCCEEDED(Structured) && SUCCEEDED(Unstructured))
            break;
    }

    if (FAILED(Structured))
        return Finish(Structured);
    return Finish(Unstructured);
}
