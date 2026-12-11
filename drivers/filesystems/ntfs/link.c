/*
 * PROJECT:     ReactOS NTFS driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Hard links: renaming, removing one link, deleting a stream
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

/* INCLUDES *****************************************************************/

#include "ntfs.h"

#define NDEBUG
#include <debug.h>

/* GLOBALS ******************************************************************/

/* Lets a link lookup accept a name in any directory */
#define NTFS_ANY_DIRECTORY ((ULONGLONG)-1)

/* A link is one name, or a Win32 name together with its DOS partner */
typedef struct _NTFS_LINK
{
    PFILENAME_ATTRIBUTE Names[2];
    ULONG Lengths[2];
    ULONG Count;
    ULONGLONG ParentMft;
    BOOLEAN OthersRemain;       /* The file keeps a name once this link goes */
} NTFS_LINK, *PNTFS_LINK;

/* FUNCTIONS ****************************************************************/

/* Steps through every attribute of every record in the set. Start with both at 0. */
static
PNTFS_ATTR_RECORD
NtfsNextSetAttribute(
    _In_ PNTFS_RECORD_SET Set,
    _Inout_ PULONG SlotIndex,
    _Inout_ PULONG Offset)
{
    for (; *SlotIndex < Set->SlotCount; (*SlotIndex)++, *Offset = 0)
    {
        PFILE_RECORD_HEADER Record = Set->Slots[*SlotIndex].Record;
        PNTFS_ATTR_RECORD Attribute;
        ULONG Next;

        if (Set->Slots[*SlotIndex].Emptied)
            continue;

        if (*Offset == 0)
            Next = Record->AttributeOffset;
        else
            Next = *Offset + ((PNTFS_ATTR_RECORD)((PUCHAR)Record + *Offset))->Length;

        if (Next + sizeof(ULONG) > Record->BytesInUse)
            continue;

        Attribute = (PNTFS_ATTR_RECORD)((PUCHAR)Record + Next);
        if (Attribute->Type == AttributeEnd ||
            Attribute->Length < FIELD_OFFSET(NTFS_ATTR_RECORD, Resident.Reserved) + sizeof(UCHAR) ||
            Next + Attribute->Length > Record->BytesInUse)
        {
            continue;
        }

        *Offset = Next;
        return Attribute;
    }

    return NULL;
}

/* The $FILE_NAME value of an attribute, or NULL if it isn't a usable one */
static
PFILENAME_ATTRIBUTE
NtfsFileNameValue(
    _In_ PNTFS_ATTR_RECORD Attribute)
{
    PFILENAME_ATTRIBUTE Name;

    if (Attribute->Type != AttributeFileName || Attribute->IsNonResident)
        return NULL;

    if (Attribute->Resident.ValueLength < FIELD_OFFSET(FILENAME_ATTRIBUTE, Name) ||
        (ULONG)Attribute->Resident.ValueOffset + Attribute->Resident.ValueLength > Attribute->Length)
    {
        return NULL;
    }

    Name = (PFILENAME_ATTRIBUTE)((PUCHAR)Attribute + Attribute->Resident.ValueOffset);
    if (FIELD_OFFSET(FILENAME_ATTRIBUTE, Name) + Name->NameLength * sizeof(WCHAR) > Attribute->Resident.ValueLength)
        return NULL;

    return Name;
}

static
BOOLEAN
NtfsIsPartnerType(
    _In_ UCHAR First,
    _In_ UCHAR Second)
{
    return (First == NTFS_FILE_NAME_WIN32 && Second == NTFS_FILE_NAME_DOS) ||
           (First == NTFS_FILE_NAME_DOS && Second == NTFS_FILE_NAME_WIN32);
}

static
VOID
NtfsFreeLink(
    _Inout_ PNTFS_LINK Link)
{
    ULONG Index;

    for (Index = 0; Index < Link->Count; Index++)
        ExFreePoolWithTag(Link->Names[Index], TAG_NTFS);

    Link->Count = 0;
}

static
NTSTATUS
NtfsKeepLinkName(
    _Inout_ PNTFS_LINK Link,
    _In_ PNTFS_ATTR_RECORD Attribute)
{
    ULONG Length = Attribute->Resident.ValueLength;
    PFILENAME_ATTRIBUTE Copy;

    Copy = ExAllocatePoolWithTag(NonPagedPool, Length, TAG_NTFS);
    if (Copy == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlCopyMemory(Copy, (PUCHAR)Attribute + Attribute->Resident.ValueOffset, Length);
    Link->Names[Link->Count] = Copy;
    Link->Lengths[Link->Count] = Length;
    Link->Count++;

    return STATUS_SUCCESS;
}

/**
* @name NtfsFindLink
*
* Finds the link Name in directory ParentMft among the file's names, with its
* DOS or Win32 partner. A ParentMft of NTFS_ANY_DIRECTORY matches any directory.
*/
static
NTSTATUS
NtfsFindLink(
    _In_ PNTFS_RECORD_SET Set,
    _In_ ULONGLONG ParentMft,
    _In_ PCUNICODE_STRING Name,
    _Out_ PNTFS_LINK Link)
{
    PNTFS_ATTR_RECORD Attribute;
    PNTFS_ATTR_RECORD Best = NULL;
    BOOLEAN BestExact = FALSE;
    PFILENAME_ATTRIBUTE Primary;
    ULONG SlotIndex = 0;
    ULONG Offset = 0;
    ULONG Total = 0;
    NTSTATUS Status;

    RtlZeroMemory(Link, sizeof(*Link));

    while ((Attribute = NtfsNextSetAttribute(Set, &SlotIndex, &Offset)) != NULL)
    {
        PFILENAME_ATTRIBUTE Value = NtfsFileNameValue(Attribute);
        UNICODE_STRING Candidate;
        BOOLEAN Exact;

        if (Value == NULL)
            continue;

        Total++;

        if (ParentMft != NTFS_ANY_DIRECTORY && (Value->DirectoryFileReferenceNumber & NTFS_MFT_MASK) != ParentMft)
            continue;

        Candidate.Buffer = Value->Name;
        Candidate.Length = Value->NameLength * sizeof(WCHAR);
        Candidate.MaximumLength = Candidate.Length;

        if (!RtlEqualUnicodeString(&Candidate, Name, TRUE))
            continue;

        Exact = RtlEqualUnicodeString(&Candidate, Name, FALSE);
        if (Best == NULL || (Exact && !BestExact))
        {
            Best = Attribute;
            BestExact = Exact;
        }
    }

    if (Best == NULL)
        return STATUS_OBJECT_NAME_NOT_FOUND;

    Status = NtfsKeepLinkName(Link, Best);
    if (!NT_SUCCESS(Status))
        return Status;

    Primary = Link->Names[0];
    Link->ParentMft = Primary->DirectoryFileReferenceNumber & NTFS_MFT_MASK;

    /* Removing a Win32 or DOS name takes its partner along */
    SlotIndex = 0;
    Offset = 0;
    while ((Attribute = NtfsNextSetAttribute(Set, &SlotIndex, &Offset)) != NULL)
    {
        PFILENAME_ATTRIBUTE Value = NtfsFileNameValue(Attribute);

        if (Value == NULL || Attribute == Best)
            continue;

        if ((Value->DirectoryFileReferenceNumber & NTFS_MFT_MASK) == Link->ParentMft &&
            NtfsIsPartnerType(Primary->NameType, Value->NameType))
        {
            Status = NtfsKeepLinkName(Link, Attribute);
            if (!NT_SUCCESS(Status))
            {
                NtfsFreeLink(Link);
                return Status;
            }

            break;
        }
    }

    Link->OthersRemain = (Total > Link->Count);
    return STATUS_SUCCESS;
}

/* Takes the $FILE_NAME holding exactly Value out of the set */
static
NTSTATUS
NtfsDropNameFromSet(
    _Inout_ PNTFS_RECORD_SET Set,
    _In_reads_bytes_(Length) PFILENAME_ATTRIBUTE Value,
    _In_ ULONG Length)
{
    PNTFS_ATTR_RECORD Attribute;
    ULONG SlotIndex = 0;
    ULONG Offset = 0;

    while ((Attribute = NtfsNextSetAttribute(Set, &SlotIndex, &Offset)) != NULL)
    {
        PFILENAME_ATTRIBUTE Current = NtfsFileNameValue(Attribute);

        if (Current != NULL &&
            Attribute->Resident.ValueLength == Length &&
            RtlEqualMemory(Current, Value, Length))
        {
            NtfsRecordSetRemoveAttribute(Set, SlotIndex, Offset);
            return STATUS_SUCCESS;
        }
    }

    return STATUS_OBJECT_NAME_NOT_FOUND;
}

/* Adds an indexed $FILE_NAME holding Value to the base record */
static
NTSTATUS
NtfsAddNameToSet(
    _Inout_ PNTFS_RECORD_SET Set,
    _In_reads_bytes_(Length) PFILENAME_ATTRIBUTE Value,
    _In_ ULONG Length)
{
    ULONG HeaderLength = FIELD_OFFSET(NTFS_ATTR_RECORD, Resident.Reserved) + sizeof(UCHAR);
    ULONG AttributeLength = ALIGN_UP_BY(HeaderLength + Length, ATTR_RECORD_ALIGNMENT);
    PNTFS_ATTR_RECORD Attribute;
    NTSTATUS Status;

    Attribute = ExAllocatePoolWithTag(NonPagedPool, AttributeLength, TAG_NTFS);
    if (Attribute == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Attribute, AttributeLength);
    Attribute->Type = AttributeFileName;
    Attribute->Length = AttributeLength;
    Attribute->Resident.ValueLength = Length;
    Attribute->Resident.ValueOffset = (USHORT)HeaderLength;
    Attribute->Resident.Flags = RA_INDEXED;
    RtlCopyMemory((PUCHAR)Attribute + HeaderLength, Value, Length);

    Status = NtfsRecordSetInsertAttribute(Set, Attribute);

    ExFreePoolWithTag(Attribute, TAG_NTFS);
    return Status;
}

/* Index entries of POSIX names are told apart by case, the others aren't */
static
BOOLEAN
NtfsIndexCaseFor(
    _In_ PFILENAME_ATTRIBUTE Value)
{
    return (Value->NameType == NTFS_FILE_NAME_POSIX);
}

/* Puts back the first Count names of Link into its directory */
static
VOID
NtfsRelinkNames(
    _In_ PDEVICE_EXTENSION Vcb,
    _In_ PNTFS_LINK Link,
    _In_ ULONG Count,
    _In_ ULONGLONG FileReference)
{
    ULONG Index;

    for (Index = 0; Index < Count; Index++)
    {
        if (!NT_SUCCESS(NtfsAddFilenameToDirectory(Vcb,
                                                   Link->ParentMft,
                                                   FileReference,
                                                   Link->Names[Index],
                                                   NtfsIndexCaseFor(Link->Names[Index]))))
        {
            DPRINT1("Couldn't put '%.*S' back in directory %I64u, run chkdsk\n",
                    Link->Names[Index]->NameLength,
                    Link->Names[Index]->Name,
                    Link->ParentMft);
        }
    }
}

/* Takes Link's names out of its directory's index. Removed counts how many went. */
static
NTSTATUS
NtfsUnlinkNames(
    _In_ PDEVICE_EXTENSION Vcb,
    _In_ PNTFS_LINK Link,
    _Out_ PULONG Removed)
{
    NTSTATUS Status = STATUS_SUCCESS;

    for (*Removed = 0; *Removed < Link->Count; (*Removed)++)
    {
        PFILENAME_ATTRIBUTE Value = Link->Names[*Removed];

        Status = NtfsRemoveFilenameFromDirectory(Vcb, Link->ParentMft, Value, NtfsIndexCaseFor(Value));
        if (!NT_SUCCESS(Status))
            break;
    }

    return Status;
}

/**
* @name NtfsLinkOfFcb
*
* Works out which link the FCB was opened through: the last part of its path,
* in the directory the rest of the path names.
*/
NTSTATUS
NtfsLinkOfFcb(
    _In_ PDEVICE_EXTENSION Vcb,
    _In_ PNTFS_FCB Fcb,
    _Out_ PULONGLONG ParentMft,
    _Out_ PUNICODE_STRING LinkName)
{
    UNICODE_STRING ParentPath;
    PFILE_RECORD_HEADER ParentRecord;
    NTSTATUS Status;

    *ParentMft = 0;
    RtlZeroMemory(LinkName, sizeof(*LinkName));

    if (Fcb->ObjectName == NULL || Fcb->ObjectName[0] != L'\\' || Fcb->ObjectName[1] == UNICODE_NULL)
        return STATUS_INVALID_PARAMETER;

    RtlInitUnicodeString(LinkName, Fcb->ObjectName + 1);

    ParentPath.Buffer = Fcb->PathName;
    ParentPath.Length = (USHORT)((Fcb->ObjectName - Fcb->PathName) * sizeof(WCHAR));
    ParentPath.MaximumLength = ParentPath.Length;

    if (ParentPath.Length == 0)
    {
        *ParentMft = NTFS_FILE_ROOT;
        return STATUS_SUCCESS;
    }

    Status = NtfsLookupFile(Vcb, &ParentPath, FALSE, &ParentRecord, ParentMft);
    if (NT_SUCCESS(Status))
        ExFreeToNPagedLookasideList(&Vcb->FileRecLookasideList, ParentRecord);

    return Status;
}

/**
* @name NtfsFileHasOtherLinks
*
* TRUE in Others when the file keeps a name after the link Name in ParentMft
* goes. Its DOS or Win32 partner doesn't count as another link.
*/
NTSTATUS
NtfsFileHasOtherLinks(
    _In_ PDEVICE_EXTENSION Vcb,
    _In_ ULONGLONG FileMft,
    _In_ ULONGLONG ParentMft,
    _In_ PCUNICODE_STRING Name,
    _Out_ PBOOLEAN Others)
{
    NTFS_RECORD_SET Set;
    NTFS_LINK Link;
    NTSTATUS Status;

    *Others = FALSE;

    Status = NtfsRecordSetOpen(Vcb, FileMft, NULL, &Set);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = NtfsFindLink(&Set, ParentMft, Name, &Link);
    if (NT_SUCCESS(Status))
    {
        *Others = Link.OthersRemain;
        NtfsFreeLink(&Link);
    }

    NtfsRecordSetClose(&Set);
    return Status;
}

/**
* @name NtfsRemoveLink
*
* Removes one link of a file, as ntfs.sys does when a file with other links
* is deleted through this one: the name and its DOS or Win32 partner leave
* the directory and the record. The data stays.
*
* @param WasLast
* TRUE if this is the file's only link. Nothing is changed then; the caller
* deletes the whole file.
*/
NTSTATUS
NtfsRemoveLink(
    _In_ PDEVICE_EXTENSION Vcb,
    _In_ ULONGLONG FileMft,
    _In_ ULONGLONG ParentMft,
    _In_ PCUNICODE_STRING Name,
    _Out_ PBOOLEAN WasLast)
{
    NTFS_RECORD_SET Set;
    NTFS_LINK Link;
    ULONGLONG FileReference;
    ULONG Removed;
    ULONG Index;
    NTSTATUS Status;

    *WasLast = FALSE;

    Status = NtfsRecordSetOpen(Vcb, FileMft, NULL, &Set);
    if (!NT_SUCCESS(Status))
        return Status;

    FileReference = (FileMft & NTFS_MFT_MASK) | ((ULONGLONG)Set.Slots[0].Record->SequenceNumber << 48);

    Status = NtfsFindLink(&Set, ParentMft, Name, &Link);
    if (!NT_SUCCESS(Status))
    {
        NtfsRecordSetClose(&Set);
        return Status;
    }

    if (!Link.OthersRemain)
    {
        *WasLast = TRUE;
        goto Quit;
    }

    Status = NtfsUnlinkNames(Vcb, &Link, &Removed);
    if (!NT_SUCCESS(Status))
    {
        NtfsRelinkNames(Vcb, &Link, Removed, FileReference);
        goto Quit;
    }

    for (Index = 0; Index < Link.Count && NT_SUCCESS(Status); Index++)
        Status = NtfsDropNameFromSet(&Set, Link.Names[Index], Link.Lengths[Index]);

    if (NT_SUCCESS(Status))
        Status = NtfsRecordSetCommit(&Set);

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Record %I64u keeps link '%wZ' (Status %lx)\n", FileMft, Name, Status);
        NtfsRelinkNames(Vcb, &Link, Link.Count, FileReference);
    }

Quit:
    NtfsFreeLink(&Link);
    NtfsRecordSetClose(&Set);
    return Status;
}

/**
* @name NtfsBuildLinkName
*
* Builds the $FILE_NAME value of a new name in TargetDirMft, keeping the
* duplicated information of Template. Free it with ExFreePoolWithTag.
*
* @remarks
* No 8.3 names are generated, as on a volume with short names turned off. A
* name that is a legal 8.3 name serves as both; any other name is Win32 only.
* Case sensitive callers get a POSIX name.
*/
static
NTSTATUS
NtfsBuildLinkName(
    _In_ PDEVICE_EXTENSION Vcb,
    _In_ PFILENAME_ATTRIBUTE Template,
    _In_ ULONGLONG TargetDirMft,
    _In_ PCUNICODE_STRING NewName,
    _In_ BOOLEAN CaseSensitive,
    _Outptr_ PFILENAME_ATTRIBUTE *Value,
    _Out_ PULONG Length)
{
    PFILE_RECORD_HEADER DirRecord;
    PFILENAME_ATTRIBUTE NewValue;
    UNICODE_STRING Name = *NewName;
    NTSTATUS Status;

    *Value = NULL;
    *Length = 0;

    if (NewName->Length == 0 || NewName->Length / sizeof(WCHAR) > NTFS_MAX_NAME_LENGTH)
        return STATUS_OBJECT_NAME_INVALID;

    /* The parent reference carries the directory's sequence number */
    DirRecord = ExAllocateFromNPagedLookasideList(&Vcb->FileRecLookasideList);
    if (DirRecord == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = ReadFileRecord(Vcb, TargetDirMft, DirRecord);
    if (NT_SUCCESS(Status) && !(DirRecord->Flags & FRH_DIRECTORY))
        Status = STATUS_OBJECT_PATH_NOT_FOUND;

    if (!NT_SUCCESS(Status))
    {
        ExFreeToNPagedLookasideList(&Vcb->FileRecLookasideList, DirRecord);
        return Status;
    }

    *Length = FIELD_OFFSET(FILENAME_ATTRIBUTE, Name) + NewName->Length;
    NewValue = ExAllocatePoolWithTag(NonPagedPool, *Length, TAG_NTFS);
    if (NewValue == NULL)
    {
        ExFreeToNPagedLookasideList(&Vcb->FileRecLookasideList, DirRecord);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlCopyMemory(NewValue, Template, FIELD_OFFSET(FILENAME_ATTRIBUTE, Name));
    NewValue->DirectoryFileReferenceNumber = (TargetDirMft & NTFS_MFT_MASK) | ((ULONGLONG)DirRecord->SequenceNumber << 48);
    NewValue->NameLength = (UCHAR)(NewName->Length / sizeof(WCHAR));
    RtlCopyMemory(NewValue->Name, NewName->Buffer, NewName->Length);
    ExFreeToNPagedLookasideList(&Vcb->FileRecLookasideList, DirRecord);

    if (CaseSensitive)
        NewValue->NameType = NTFS_FILE_NAME_POSIX;
    else if (NtfsIsNameDosCompatible(&Name))
        NewValue->NameType = NTFS_FILE_NAME_WIN32_AND_DOS;
    else
        NewValue->NameType = NTFS_FILE_NAME_WIN32;

    *Value = NewValue;
    return STATUS_SUCCESS;
}

/**
* @name NtfsRenameLink
*
* Moves one link of a file to NewName in TargetDirMft, the way ntfs.sys does
* a rename: the old link and its partner go, then the new name comes in. The
* file's other links stay. The old short name is not kept.
*
* @param NewValue
* Receives the new $FILE_NAME value. Free it with ExFreePoolWithTag.
*/
NTSTATUS
NtfsRenameLink(
    _In_ PDEVICE_EXTENSION Vcb,
    _In_ ULONGLONG FileMft,
    _In_ ULONGLONG OldParentMft,
    _In_ PCUNICODE_STRING OldName,
    _In_ ULONGLONG TargetDirMft,
    _In_ PCUNICODE_STRING NewName,
    _In_ BOOLEAN CaseSensitive,
    _Outptr_ PFILENAME_ATTRIBUTE *NewValue)
{
    NTFS_RECORD_SET Set;
    NTFS_LINK Link;
    PFILENAME_ATTRIBUTE Value = NULL;
    ULONG ValueLength;
    ULONGLONG FileReference;
    BOOLEAN Indexed = FALSE;
    ULONG Removed = 0;
    ULONG Index;
    NTSTATUS Status;

    *NewValue = NULL;

    Status = NtfsRecordSetOpen(Vcb, FileMft, NULL, &Set);
    if (!NT_SUCCESS(Status))
        return Status;

    FileReference = (FileMft & NTFS_MFT_MASK) | ((ULONGLONG)Set.Slots[0].Record->SequenceNumber << 48);

    Status = NtfsFindLink(&Set, OldParentMft, OldName, &Link);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Record %I64u has no link '%wZ' in directory %I64u\n", FileMft, OldName, OldParentMft);
        NtfsRecordSetClose(&Set);
        return Status;
    }

    /* The Win32 name, not its DOS partner, carries over */
    Status = NtfsBuildLinkName(Vcb,
                               Link.Names[0],
                               TargetDirMft,
                               NewName,
                               CaseSensitive,
                               &Value,
                               &ValueLength);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* Old names leave the index first, so a change of case alone doesn't collide */
    Status = NtfsUnlinkNames(Vcb, &Link, &Removed);
    if (NT_SUCCESS(Status))
    {
        Status = NtfsAddFilenameToDirectory(Vcb, TargetDirMft, FileReference, Value, NtfsIndexCaseFor(Value));
        Indexed = NT_SUCCESS(Status);
    }

    for (Index = 0; Index < Link.Count && NT_SUCCESS(Status); Index++)
        Status = NtfsDropNameFromSet(&Set, Link.Names[Index], Link.Lengths[Index]);

    if (NT_SUCCESS(Status))
        Status = NtfsAddNameToSet(&Set, Value, ValueLength);

    if (NT_SUCCESS(Status))
        Status = NtfsRecordSetCommit(&Set);

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Rename of record %I64u to '%wZ' failed (Status %lx), putting the old name back\n", FileMft, NewName, Status);

        if (Indexed)
            NtfsRemoveFilenameFromDirectory(Vcb, TargetDirMft, Value, NtfsIndexCaseFor(Value));

        NtfsRelinkNames(Vcb, &Link, Removed, FileReference);
        goto Quit;
    }

    *NewValue = Value;
    Value = NULL;

Quit:
    if (Value != NULL)
        ExFreePoolWithTag(Value, TAG_NTFS);

    NtfsFreeLink(&Link);
    NtfsRecordSetClose(&Set);
    return Status;
}

/**
* @name NtfsDeleteStream
*
* Deletes a named stream on its own: its clusters are freed and every extent
* of the attribute leaves the file.
*/
NTSTATUS
NtfsDeleteStream(
    _In_ PDEVICE_EXTENSION Vcb,
    _In_ ULONGLONG FileMft,
    _In_z_ PCWSTR StreamName)
{
    NTFS_RECORD_SET Set;
    NTFS_ATTR_ID Id;
    UNICODE_STRING Wanted;
    PNTFS_ATTR_RECORD Attribute;
    SIZE_T NameLength = wcslen(StreamName);
    ULONG SlotIndex;
    ULONG Offset;
    BOOLEAN Found = FALSE;
    NTSTATUS Status;

    if (NameLength == 0 || NameLength > NTFS_MAX_NAME_LENGTH)
        return STATUS_INVALID_PARAMETER;

    Status = NtfsRecordSetOpen(Vcb, FileMft, NULL, &Set);
    if (!NT_SUCCESS(Status))
        return Status;

    NtfsAttrIdInit(&Id, AttributeData, StreamName, (UCHAR)NameLength);
    Wanted.Buffer = (PWCH)StreamName;
    Wanted.Length = (USHORT)(NameLength * sizeof(WCHAR));
    Wanted.MaximumLength = Wanted.Length;

    /* Shrinking to nothing queues the clusters for release at commit */
    Status = NtfsRecordSetResizeStream(&Set, &Id, 0, 0);
    if (!NT_SUCCESS(Status))
        goto Quit;

    for (;;)
    {
        BOOLEAN Removed = FALSE;

        SlotIndex = 0;
        Offset = 0;
        while ((Attribute = NtfsNextSetAttribute(&Set, &SlotIndex, &Offset)) != NULL)
        {
            UNICODE_STRING Current;

            if (Attribute->Type != AttributeData || Attribute->NameLength != Id.NameLength)
                continue;

            /* Stream names match without regard to case */
            Current.Buffer = (PWCH)((PUCHAR)Attribute + Attribute->NameOffset);
            Current.Length = Attribute->NameLength * sizeof(WCHAR);
            Current.MaximumLength = Current.Length;
            if (!RtlEqualUnicodeString(&Current, &Wanted, TRUE))
                continue;

            NtfsRecordSetRemoveAttribute(&Set, SlotIndex, Offset);
            Removed = TRUE;
            Found = TRUE;
            break;
        }

        if (!Removed)
            break;
    }

    if (!Found)
    {
        Status = STATUS_OBJECT_NAME_NOT_FOUND;
        goto Quit;
    }

    Status = NtfsRecordSetCommit(&Set);

Quit:
    if (!NT_SUCCESS(Status))
        DPRINT1("Stream '%S' of record %I64u wasn't deleted (Status %lx)\n", StreamName, FileMft, Status);

    NtfsRecordSetClose(&Set);
    return Status;
}

/* Lower ranks first: the name a lookup by record prefers */
static
ULONG
NtfsNameRank(
    _In_ UCHAR NameType)
{
    if (NameType == NTFS_FILE_NAME_POSIX)
        return 0;

    if (NameType == NTFS_FILE_NAME_DOS)
        return 2;

    return 1;
}

/**
* @name NtfsUpdateDuplicatedInformation
* @implemented
*
* Copies the sizes, times and attributes that NTFS keeps more than once out of
* $STANDARD_INFORMATION and the unnamed $DATA into every $FILE_NAME of the
* file, writes the records, and refreshes the directory entries of the main
* link and its DOS or Win32 partner.
*
* @param FileRecord
* The file's base record holding the new values. Written here, and on return
* it matches what is on disk.
*
* @param Flags
* Which groups of fields changed; see NTFS_FILENAME_UPDATE_*.
*
* @remarks
* As in ntfs.sys, entries of the file's other hard links in other directories
* keep their old copies.
*/
NTSTATUS
NtfsUpdateDuplicatedInformation(
    _In_ PDEVICE_EXTENSION Vcb,
    _Inout_ PFILE_RECORD_HEADER FileRecord,
    _In_ ULONGLONG MFTIndex,
    _In_ ULONG Flags,
    _In_ BOOLEAN CaseSensitive)
{
    NTFS_FILENAME_UPDATE Update;
    PSTANDARD_INFORMATION StdInfo;
    NTFS_RECORD_SET Set;
    NTFS_LINK Link;
    PNTFS_ATTR_RECORD Attribute;
    PFILENAME_ATTRIBUTE Main = NULL;
    UNICODE_STRING MainName;
    ULONG SlotIndex = 0;
    ULONG Offset = 0;
    ULONG DirFlag;
    ULONG Index;
    NTSTATUS Status;

    if (Flags == 0)
        return STATUS_SUCCESS;

    StdInfo = GetStandardInformationFromRecord(Vcb, FileRecord);
    if (StdInfo == NULL)
    {
        DPRINT1("Record %I64u has no $STANDARD_INFORMATION\n", MFTIndex);
        return STATUS_INVALID_PARAMETER;
    }

    /* The directory flag lives in the record header, not in $STANDARD_INFORMATION */
    DirFlag = (FileRecord->Flags & FRH_DIRECTORY) ? NTFS_FILE_TYPE_DIRECTORY : 0;

    RtlZeroMemory(&Update, sizeof(Update));
    Update.Flags = Flags;

    if (Flags & NTFS_FILENAME_UPDATE_TIMES)
    {
        Update.CreationTime = StdInfo->CreationTime;
        Update.LastWriteTime = StdInfo->LastWriteTime;
        Update.ChangeTime = StdInfo->ChangeTime;
        Update.LastAccessTime = StdInfo->LastAccessTime;
    }

    if (Flags & NTFS_FILENAME_UPDATE_ATTRS)
        Update.FileAttributes = StdInfo->FileAttribute | DirFlag;

    if (Flags & NTFS_FILENAME_UPDATE_SIZES)
        Update.DataSize = NtfsGetFileSize(Vcb, FileRecord, L"", 0, &Update.AllocatedSize);

    Status = NtfsRecordSetOpen(Vcb, MFTIndex, FileRecord, &Set);
    if (!NT_SUCCESS(Status))
        return Status;

    while ((Attribute = NtfsNextSetAttribute(&Set, &SlotIndex, &Offset)) != NULL)
    {
        PFILENAME_ATTRIBUTE Value = NtfsFileNameValue(Attribute);

        if (Value == NULL)
            continue;

        if (Flags & NTFS_FILENAME_UPDATE_TIMES)
        {
            Value->CreationTime = Update.CreationTime;
            Value->LastWriteTime = Update.LastWriteTime;
            Value->ChangeTime = Update.ChangeTime;
            Value->LastAccessTime = Update.LastAccessTime;
        }

        if (Flags & NTFS_FILENAME_UPDATE_ATTRS)
            Value->FileAttributes = Update.FileAttributes;

        if (Flags & NTFS_FILENAME_UPDATE_SIZES)
        {
            Value->DataSize = Update.DataSize;
            Value->AllocatedSize = Update.AllocatedSize;
        }

        Set.Slots[SlotIndex].Dirty = TRUE;

        if (Main == NULL || NtfsNameRank(Value->NameType) < NtfsNameRank(Main->NameType))
            Main = Value;
    }

    /* $STANDARD_INFORMATION changed in the base even when no name did */
    Set.Slots[0].Dirty = TRUE;

    RtlZeroMemory(&Link, sizeof(Link));
    if (Main != NULL)
    {
        MainName.Buffer = Main->Name;
        MainName.Length = Main->NameLength * sizeof(WCHAR);
        MainName.MaximumLength = MainName.Length;

        Status = NtfsFindLink(&Set, Main->DirectoryFileReferenceNumber & NTFS_MFT_MASK, &MainName, &Link);
    }

    if (NT_SUCCESS(Status))
        Status = NtfsRecordSetCommit(&Set);

    if (NT_SUCCESS(Status))
        RtlCopyMemory(FileRecord, Set.Slots[0].Record, Vcb->NtfsInfo.BytesPerFileRecord);
    else
        DPRINT1("Records of %I64u weren't written (Status %lx)\n", MFTIndex, Status);

    NtfsRecordSetClose(&Set);

    for (Index = 0; Index < Link.Count && NT_SUCCESS(Status); Index++)
    {
        UNICODE_STRING Name;

        Name.Buffer = Link.Names[Index]->Name;
        Name.Length = Link.Names[Index]->NameLength * sizeof(WCHAR);
        Name.MaximumLength = Name.Length;

        Status = UpdateFileNameRecord(Vcb,
                                      Link.ParentMft,
                                      &Name,
                                      FALSE,
                                      &Update,
                                      CaseSensitive || NtfsIndexCaseFor(Link.Names[Index]));
    }

    NtfsFreeLink(&Link);
    return Status;
}
