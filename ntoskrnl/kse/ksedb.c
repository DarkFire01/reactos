/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Kernel Shim Engine driver database (drvmain.sdb)
 * COPYRIGHT:   Copyright 2026 Mark Jansen <mark.jansen@reactos.org>
 */

#include <ntoskrnl.h>

/* Win32 types used by the apphelp shim database reader */
typedef int BOOL;
#ifndef WINAPI
#define WINAPI NTAPI
#endif

/* Pool tag from internal/tag.h, which has the same name as a database tag */
#undef TAG_SHIM

#include <appcompat/sdbtypes.h>
#include <appcompat/sdbtagid.h>

#define NDEBUG
#include <debug.h>

// https://www.geoffchappell.com/studies/windows/km/ntoskrnl/api/kshim/drvmain.htm

/* The database is read with the apphelp shim database reader (sdbread.c) */
TAG WINAPI SdbGetTagFromTagID(PDB pdb, TAGID tagid);
TAGID WINAPI SdbGetFirstChild(PDB pdb, TAGID parent);
TAGID WINAPI SdbGetNextChild(PDB pdb, TAGID parent, TAGID prev_child);
TAGID WINAPI SdbFindFirstTag(PDB pdb, TAGID parent, TAG tag);
TAGID WINAPI SdbFindNextTag(PDB pdb, TAGID parent, TAGID prev_child);
DWORD WINAPI SdbReadDWORDTag(PDB pdb, TAGID tagid, DWORD ret);
QWORD WINAPI SdbReadQWORDTag(PDB pdb, TAGID tagid, QWORD ret);
DWORD WINAPI SdbGetTagDataSize(PDB pdb, TAGID tagid);
PVOID WINAPI SdbGetBinaryTagData(PDB pdb, TAGID tagid);
LPWSTR WINAPI SdbGetStringTagPtr(PDB pdb, TAGID tagid);

#define SDB_HEADER_SIZE     12
#define SDB_HEADER_MAGIC    'fbds'

static DB KseDriverDatabase;
static TAGID KseDatabaseRoot;


/* Helpers that sdbread.c expects from the rest of apphelp */

ULONG g_ShimDebugLevel = 1;

BOOL
__cdecl
ShimDbgPrint(
    _In_ ULONG Level,
    _In_ PCSTR FunctionName,
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    va_list ap;

    UNREFERENCED_PARAMETER(Level);

    DbgPrint("KSE: [%s] ", FunctionName);
    va_start(ap, Format);
    vDbgPrintEx(DPFLTR_DEFAULT_ID, DPFLTR_ERROR_LEVEL, Format, ap);
    va_end(ap);
    return TRUE;
}

BOOL
WINAPI
SdbpCheckTagIDType(
    _In_ PDB pdb,
    _In_ TAGID tagid,
    _In_ WORD type)
{
    TAG tag = SdbGetTagFromTagID(pdb, tagid);
    if (tag == TAG_NULL)
        return FALSE;
    return (tag & TAG_TYPE_MASK) == type;
}

BOOL
WINAPI
SdbIsNullGUID(
    _In_ CONST GUID *Guid)
{
    static const GUID NullGuid = { 0 };
    return IsEqualGUID(Guid, &NullGuid);
}


CODE_SEG("INIT")
NTSTATUS
NTAPI
KseDbInitialize(
    _In_ PVOID DatabaseImage,
    _In_ ULONG DatabaseSize)
{
    PULONG Header = DatabaseImage;
    PUCHAR Data;

    if (!DatabaseImage || DatabaseSize <= SDB_HEADER_SIZE || Header[2] != SDB_HEADER_MAGIC)
        return STATUS_INVALID_IMAGE_FORMAT;

    /* The loader block is freed after boot, so keep a copy */
    Data = ExAllocatePoolWithTag(PagedPool, DatabaseSize, TAG_KSE_DATABASE);
    if (!Data)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyMemory(Data, DatabaseImage, DatabaseSize);

    RtlZeroMemory(&KseDriverDatabase, sizeof(KseDriverDatabase));
    KseDriverDatabase.data = Data;
    KseDriverDatabase.size = DatabaseSize;
    KseDriverDatabase.major = Header[0];
    KseDriverDatabase.minor = Header[1];
    KseDriverDatabase.stringtable = SdbFindFirstTag(&KseDriverDatabase, TAGID_ROOT, TAG_STRINGTABLE);

    KseDatabaseRoot = SdbFindFirstTag(&KseDriverDatabase, TAGID_ROOT, TAG_DATABASE);
    if (KseDatabaseRoot == TAGID_NULL)
    {
        ExFreePoolWithTag(Data, TAG_KSE_DATABASE);
        RtlZeroMemory(&KseDriverDatabase, sizeof(KseDriverDatabase));
        return STATUS_INVALID_IMAGE_FORMAT;
    }

    DPRINT1("KSE: Loaded driver database version %lu.%lu (%lu bytes)\n",
            KseDriverDatabase.major, KseDriverDatabase.minor, DatabaseSize);
    return STATUS_SUCCESS;
}

static BOOLEAN
KsepDbStringEquals(
    _In_ TAGID Parent,
    _In_ TAG Tag,
    _In_ PCUNICODE_STRING String)
{
    UNICODE_STRING Value;
    PWSTR Ptr;

    Ptr = SdbGetStringTagPtr(&KseDriverDatabase, SdbFindFirstTag(&KseDriverDatabase, Parent, Tag));
    if (!Ptr)
        return FALSE;

    RtlInitUnicodeString(&Value, Ptr);
    return RtlEqualUnicodeString(&Value, String, TRUE);
}

/* All attributes of a MATCHING_FILE must match the driver */
static BOOLEAN
KsepDbMatchingFileMatches(
    _In_ TAGID MatchingFile,
    _In_ PLDR_DATA_TABLE_ENTRY LdrEntry)
{
    static const UNICODE_STRING Self = RTL_CONSTANT_STRING(L"*");
    PIMAGE_NT_HEADERS NtHeaders;
    TAGID Attribute;
    TAG Tag;

    /* Only the driver itself can be checked here */
    if (!KsepDbStringEquals(MatchingFile, TAG_NAME, &Self) &&
        !KsepDbStringEquals(MatchingFile, TAG_NAME, &LdrEntry->BaseDllName))
    {
        return FALSE;
    }

    NtHeaders = RtlImageNtHeader(LdrEntry->DllBase);
    if (!NtHeaders)
        return FALSE;

    for (Attribute = SdbGetFirstChild(&KseDriverDatabase, MatchingFile);
         Attribute != TAGID_NULL;
         Attribute = SdbGetNextChild(&KseDriverDatabase, MatchingFile, Attribute))
    {
        Tag = SdbGetTagFromTagID(&KseDriverDatabase, Attribute);
        switch (Tag)
        {
            case TAG_NAME:
                break;

            case TAG_LINK_DATE:
                if (SdbReadDWORDTag(&KseDriverDatabase, Attribute, 0) != NtHeaders->FileHeader.TimeDateStamp)
                    return FALSE;
                break;

            case TAG_CHECKSUM:
                if (SdbReadDWORDTag(&KseDriverDatabase, Attribute, 0) != NtHeaders->OptionalHeader.CheckSum)
                    return FALSE;
                break;

            default:
                /* Do not shim a driver based on attributes that were not checked */
                DPRINT1("KSE: Unsupported matching attribute 0x%x for %wZ\n", Tag, &LdrEntry->BaseDllName);
                return FALSE;
        }
    }

    return TRUE;
}

VOID
NTAPI
KseDbGetShimsForDriver(
    _In_ PLDR_DATA_TABLE_ENTRY LdrEntry,
    _Inout_ PKSE_SHIM* Shims,
    _Inout_ PULONG NumberOfShims)
{
    TAGID Driver, MatchingFile, ShimRef;
    UNICODE_STRING ShimName;
    PWSTR Name;
    BOOLEAN Match;

    if (KseDatabaseRoot == TAGID_NULL)
        return;

    for (Driver = SdbFindFirstTag(&KseDriverDatabase, KseDatabaseRoot, TAG_KDRIVER);
         Driver != TAGID_NULL;
         Driver = SdbFindNextTag(&KseDriverDatabase, KseDatabaseRoot, Driver))
    {
        if (!KsepDbStringEquals(Driver, TAG_NAME, &LdrEntry->BaseDllName))
            continue;

        Match = TRUE;
        for (MatchingFile = SdbFindFirstTag(&KseDriverDatabase, Driver, TAG_MATCHING_FILE);
             MatchingFile != TAGID_NULL && Match;
             MatchingFile = SdbFindNextTag(&KseDriverDatabase, Driver, MatchingFile))
        {
            Match = KsepDbMatchingFileMatches(MatchingFile, LdrEntry);
        }

        if (!Match)
        {
            DPRINT1("KSE: %wZ is in the driver database, but does not match\n", &LdrEntry->BaseDllName);
            continue;
        }

        for (ShimRef = SdbFindFirstTag(&KseDriverDatabase, Driver, TAG_KSHIM_REF);
             ShimRef != TAGID_NULL;
             ShimRef = SdbFindNextTag(&KseDriverDatabase, Driver, ShimRef))
        {
            Name = SdbGetStringTagPtr(&KseDriverDatabase, SdbFindFirstTag(&KseDriverDatabase, ShimRef, TAG_NAME));
            if (!Name)
                continue;

            RtlInitUnicodeString(&ShimName, Name);
            KsepAddShimByName(&ShimName, Shims, NumberOfShims);
        }
    }
}

typedef struct _KSE_DB_DEVICE_DATA
{
    PWSTR Name;
    ULONG Type;
    ULONG Length;
    PVOID Buffer;       /* NULL when the value is in Inline */
    ULONG64 Inline;
} KSE_DB_DEVICE_DATA, *PKSE_DB_DEVICE_DATA;

/*
 * '*' matches any run of characters and '?' exactly one, ignoring case.
 * The character after a '*' is always taken literally, as Windows does.
 */
static BOOLEAN
KsepDbPatternMatches(
    _In_ PCWSTR Pattern,
    _In_ PCWSTR String)
{
    for (;;)
    {
        if (*Pattern == L'*')
        {
            while (Pattern[1] == L'*')
                Pattern++;

            if (Pattern[1] == UNICODE_NULL)
                return TRUE;

            for (; *String; String++)
            {
                if (RtlUpcaseUnicodeChar(Pattern[1]) == RtlUpcaseUnicodeChar(*String) &&
                    KsepDbPatternMatches(Pattern + 1, String))
                {
                    return TRUE;
                }
            }
            return FALSE;
        }

        if (*Pattern == UNICODE_NULL)
            return (*String == UNICODE_NULL);

        if (*String == UNICODE_NULL)
            return FALSE;

        if (*Pattern != L'?' && RtlUpcaseUnicodeChar(*Pattern) != RtlUpcaseUnicodeChar(*String))
            return FALSE;

        Pattern++;
        String++;
    }
}

/* Entries tied to a driver file cannot be checked here, so they never match */
static BOOLEAN
KsepDbDeviceUsable(
    _In_ TAGID Device)
{
    return (SdbFindFirstTag(&KseDriverDatabase, Device, TAG_MATCHING_FILE) == TAGID_NULL);
}

static TAGID
KsepDbFindDevice(
    _In_ PCWSTR DeviceId)
{
    UNICODE_STRING DeviceIdString;
    TAGID Device;
    PWSTR Pattern;

    RtlInitUnicodeString(&DeviceIdString, DeviceId);

    /* An exact name wins over any wildcard entry */
    for (Device = SdbFindFirstTag(&KseDriverDatabase, KseDatabaseRoot, TAG_KDEVICE);
         Device != TAGID_NULL;
         Device = SdbFindNextTag(&KseDriverDatabase, KseDatabaseRoot, Device))
    {
        if (KsepDbStringEquals(Device, TAG_NAME, &DeviceIdString) && KsepDbDeviceUsable(Device))
            return Device;
    }

    for (Device = SdbFindFirstTag(&KseDriverDatabase, KseDatabaseRoot, TAG_KDEVICE);
         Device != TAGID_NULL;
         Device = SdbFindNextTag(&KseDriverDatabase, KseDatabaseRoot, Device))
    {
        Pattern = SdbGetStringTagPtr(&KseDriverDatabase,
                                     SdbFindFirstTag(&KseDriverDatabase, Device, TAG_WILDCARD_NAME));
        if (Pattern && KsepDbPatternMatches(Pattern, DeviceId) && KsepDbDeviceUsable(Device))
            return Device;
    }

    return TAGID_NULL;
}

/* A KFLAG entry is a 64-bit kernel flag mask */
static NTSTATUS
KsepDbReadFlagEntry(
    _In_ TAGID Entry,
    _Out_ PKSE_DB_DEVICE_DATA Data)
{
    TAGID Mask;

    Data->Name = SdbGetStringTagPtr(&KseDriverDatabase, SdbFindFirstTag(&KseDriverDatabase, Entry, TAG_NAME));
    Mask = SdbFindFirstTag(&KseDriverDatabase, Entry, TAG_FLAG_MASK_KERNEL);
    if (!Data->Name || Mask == TAGID_NULL)
        return STATUS_UNSUCCESSFUL;

    Data->Type = REG_QWORD;
    Data->Inline = SdbReadQWORDTag(&KseDriverDatabase, Mask, 0);
    Data->Buffer = NULL;
    Data->Length = sizeof(ULONG64);
    return STATUS_SUCCESS;
}

/* A KDATA entry carries a typed registry style value */
static NTSTATUS
KsepDbReadDataEntry(
    _In_ TAGID Entry,
    _Out_ PKSE_DB_DEVICE_DATA Data)
{
    TAGID ValueType, Value;
    PWSTR String;

    Data->Name = SdbGetStringTagPtr(&KseDriverDatabase, SdbFindFirstTag(&KseDriverDatabase, Entry, TAG_NAME));
    ValueType = SdbFindFirstTag(&KseDriverDatabase, Entry, TAG_DATA_VALUETYPE);
    if (!Data->Name || ValueType == TAGID_NULL)
        return STATUS_UNSUCCESSFUL;

    Data->Type = SdbReadDWORDTag(&KseDriverDatabase, ValueType, 0);
    switch (Data->Type)
    {
        case REG_SZ:
            String = SdbGetStringTagPtr(&KseDriverDatabase,
                                        SdbFindFirstTag(&KseDriverDatabase, Entry, TAG_DATA_STRING));
            if (!String)
                return STATUS_UNSUCCESSFUL;

            Data->Buffer = String;
            Data->Length = (ULONG)(wcslen(String) + 1) * sizeof(WCHAR);
            break;

        case REG_DWORD:
            Value = SdbFindFirstTag(&KseDriverDatabase, Entry, TAG_DATA_DWORD);
            Data->Inline = SdbReadDWORDTag(&KseDriverDatabase, Value, 0);
            Data->Buffer = NULL;
            Data->Length = sizeof(ULONG);
            break;

        case REG_QWORD:
            Value = SdbFindFirstTag(&KseDriverDatabase, Entry, TAG_DATA_QWORD);
            Data->Inline = SdbReadQWORDTag(&KseDriverDatabase, Value, 0);
            Data->Buffer = NULL;
            Data->Length = sizeof(ULONG64);
            break;

        case REG_BINARY:
            Value = SdbFindFirstTag(&KseDriverDatabase, Entry, TAG_DATA_BITS);
            Data->Buffer = SdbGetBinaryTagData(&KseDriverDatabase, Value);
            if (!Data->Buffer)
                return STATUS_UNSUCCESSFUL;

            Data->Length = SdbGetTagDataSize(&KseDriverDatabase, Value);
            break;

        default:
            return STATUS_INVALID_PARAMETER;
    }

    return STATUS_SUCCESS;
}

/* Every entry of the device must be valid; the first one named DataName is returned */
static NTSTATUS
KsepDbFindDeviceData(
    _In_ TAGID Device,
    _In_ TAG EntryTag,
    _In_ PCUNICODE_STRING DataName,
    _Inout_ PKSE_DB_DEVICE_DATA Found)
{
    KSE_DB_DEVICE_DATA Data;
    UNICODE_STRING Name;
    TAGID Entry;
    NTSTATUS Status;

    for (Entry = SdbFindFirstTag(&KseDriverDatabase, Device, EntryTag);
         Entry != TAGID_NULL;
         Entry = SdbFindNextTag(&KseDriverDatabase, Device, Entry))
    {
        if (EntryTag == TAG_FLAG)
            Status = KsepDbReadFlagEntry(Entry, &Data);
        else
            Status = KsepDbReadDataEntry(Entry, &Data);
        if (!NT_SUCCESS(Status))
            return Status;

        if (Found->Name)
            continue;

        RtlInitUnicodeString(&Name, Data.Name);
        if (RtlEqualUnicodeString(&Name, DataName, TRUE))
            *Found = Data;
    }

    return STATUS_SUCCESS;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
NTAPI
KseDbQueryDeviceData(
    _In_ PCWSTR DeviceId,
    _In_ PCWSTR DataName,
    _Out_ PULONG DataType,
    _Inout_ PULONG DataBufferLength,
    _Out_writes_bytes_opt_(*DataBufferLength) PVOID DataBuffer)
{
    KSE_DB_DEVICE_DATA Found;
    UNICODE_STRING Name;
    TAGID Device;
    NTSTATUS Status;

    PAGED_CODE();

    if (KseDatabaseRoot == TAGID_NULL)
        return STATUS_NOT_FOUND;

    Device = KsepDbFindDevice(DeviceId);
    if (Device == TAGID_NULL)
        return STATUS_NOT_FOUND;

    /* Flags come before data entries of the same name */
    RtlZeroMemory(&Found, sizeof(Found));
    RtlInitUnicodeString(&Name, DataName);
    Status = KsepDbFindDeviceData(Device, TAG_FLAG, &Name, &Found);
    if (NT_SUCCESS(Status))
        Status = KsepDbFindDeviceData(Device, TAG_KDATA, &Name, &Found);
    if (!NT_SUCCESS(Status))
        return Status;

    /* A device without the value reports an empty result */
    if (!Found.Name)
    {
        *DataBufferLength = 0;
        return STATUS_SUCCESS;
    }

    *DataType = Found.Type;
    if (*DataBufferLength < Found.Length)
    {
        *DataBufferLength = Found.Length;
        return STATUS_BUFFER_TOO_SMALL;
    }

    /* DWORD and QWORD values are kept in the entry, little endian */
    RtlCopyMemory(DataBuffer, Found.Buffer ? Found.Buffer : (PVOID)&Found.Inline, Found.Length);
    *DataBufferLength = Found.Length;
    return STATUS_SUCCESS;
}
