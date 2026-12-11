/*
 * PROJECT:     ReactOS NTFS driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Editing a file that spans a base record and extension records
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

/* INCLUDES *****************************************************************/

#include "ntfs.h"

#define NDEBUG
#include <debug.h>

/* GLOBALS ******************************************************************/

/* Pool tag of the extent table a stream relayout builds */
#define NTFS_EXTENT_TAG 'xEtN'

/* Bytes of zeros written per request when a converted stream is cleared */
#define NTFS_ZERO_CHUNK 0x10000

/* Header of a non-resident attribute, with and without CompressedSize */
#define NTFS_NONRESIDENT_HEADER     FIELD_OFFSET(NTFS_ATTR_RECORD, NonResident.CompressedSize)
#define NTFS_NONRESIDENT_HEADER_EX  sizeof(NTFS_ATTR_RECORD)

/* Name offset of every attribute list entry */
#define NTFS_LIST_ENTRY_NAME_OFFSET (FIELD_OFFSET(NTFS_ATTRIBUTE_LIST_ITEM, Instance) + sizeof(USHORT))

/* One extent of a stream as found in the record set */
typedef struct _NTFS_EXTENT_REF
{
    ULONG Slot;
    ULONG Offset;
    LONGLONG LowestVcn;
} NTFS_EXTENT_REF, *PNTFS_EXTENT_REF;

/* FUNCTIONS ****************************************************************/

static
BOOLEAN
NtfsMustBeResident(
    _In_ ULONG Type)
{
    switch (Type)
    {
        case AttributeStandardInformation:
        case AttributeFileName:
        case AttributeObjectId:
        case AttributeVolumeName:
        case AttributeVolumeInformation:
        case AttributeIndexRoot:
        case AttributeEAInformation:
            return TRUE;

        default:
            return FALSE;
    }
}

/* Attributes at least this long are moved out first when a record is full */
ULONG
NtfsMoveThreshold(
    _In_ PDEVICE_EXTENSION Vcb)
{
    return (5 * Vcb->NtfsInfo.BytesPerFileRecord) >> 4;
}

static
PNTFS_ATTR_RECORD
NtfsAttributeAt(
    _In_ PFILE_RECORD_HEADER Record,
    _In_ ULONG Offset)
{
    return (PNTFS_ATTR_RECORD)((PUCHAR)Record + Offset);
}

static
ULONG
NtfsRecordFreeBytes(
    _In_ PDEVICE_EXTENSION Vcb,
    _In_ PFILE_RECORD_HEADER Record)
{
    if (Record->BytesInUse >= Vcb->NtfsInfo.BytesPerFileRecord)
        return 0;

    return Vcb->NtfsInfo.BytesPerFileRecord - Record->BytesInUse;
}

/* Walks the attributes of one record. Returns FALSE at the end marker or on damage. */
static
BOOLEAN
NtfsNextAttribute(
    _In_ PDEVICE_EXTENSION Vcb,
    _In_ PFILE_RECORD_HEADER Record,
    _Inout_ PULONG Offset)
{
    PNTFS_ATTR_RECORD Attribute;
    ULONG Limit = min(Record->BytesInUse, Vcb->NtfsInfo.BytesPerFileRecord);

    if (*Offset == 0)
        *Offset = Record->AttributeOffset;
    else
        *Offset += NtfsAttributeAt(Record, *Offset)->Length;

    if (*Offset + sizeof(ULONG) > Limit)
        return FALSE;

    Attribute = NtfsAttributeAt(Record, *Offset);
    if (Attribute->Type == AttributeEnd)
        return FALSE;

    if (Attribute->Length < FIELD_OFFSET(NTFS_ATTR_RECORD, Resident) ||
        *Offset + Attribute->Length > Limit ||
        (Attribute->Length % ATTR_RECORD_ALIGNMENT) != 0)
    {
        DPRINT1("Damaged attribute at 0x%lx of record %lu\n", *Offset, Record->MFTRecordNumber);
        return FALSE;
    }

    return TRUE;
}

static
BOOLEAN
NtfsRecordIsEmpty(
    _In_ PDEVICE_EXTENSION Vcb,
    _In_ PFILE_RECORD_HEADER Record)
{
    ULONG Offset = 0;

    return !NtfsNextAttribute(Vcb, Record, &Offset);
}

static
LONGLONG
NtfsLowestVcn(
    _In_ PNTFS_ATTR_RECORD Attribute)
{
    return Attribute->IsNonResident ? (LONGLONG)Attribute->NonResident.LowestVCN : 0;
}

VOID
NtfsAttrIdFromRecord(
    _In_ PNTFS_ATTR_RECORD Attribute,
    _Out_ PNTFS_ATTR_ID Id)
{
    Id->Type = Attribute->Type;
    Id->NameLength = Attribute->NameLength;
    RtlCopyMemory(Id->Name, (PUCHAR)Attribute + Attribute->NameOffset, Attribute->NameLength * sizeof(WCHAR));
    Id->LowestVcn = NtfsLowestVcn(Attribute);
}

VOID
NtfsAttrIdInit(
    _Out_ PNTFS_ATTR_ID Id,
    _In_ ULONG Type,
    _In_reads_opt_(NameLength) PCWSTR Name,
    _In_ UCHAR NameLength)
{
    Id->Type = Type;
    Id->NameLength = NameLength;
    if (NameLength != 0)
        RtlCopyMemory(Id->Name, Name, NameLength * sizeof(WCHAR));
    Id->LowestVcn = 0;
}

static
BOOLEAN
NtfsAttributeIs(
    _In_ PNTFS_ATTR_RECORD Attribute,
    _In_ PNTFS_ATTR_ID Id,
    _In_ BOOLEAN MatchVcn)
{
    SIZE_T Bytes = Id->NameLength * sizeof(WCHAR);

    if (Attribute->Type != Id->Type || Attribute->NameLength != Id->NameLength)
        return FALSE;

    if (RtlCompareMemory((PUCHAR)Attribute + Attribute->NameOffset, Id->Name, Bytes) != Bytes)
        return FALSE;

    return !MatchVcn || NtfsLowestVcn(Attribute) == Id->LowestVcn;
}

/* Attribute order inside a record and inside the attribute list */
static
LONG
NtfsCompareAttributeOrder(
    _In_ PDEVICE_EXTENSION Vcb,
    _In_ ULONG TypeA,
    _In_reads_(LengthA) PCWCH NameA,
    _In_ ULONG LengthA,
    _In_ LONGLONG VcnA,
    _In_ ULONG TypeB,
    _In_reads_(LengthB) PCWCH NameB,
    _In_ ULONG LengthB,
    _In_ LONGLONG VcnB)
{
    ULONG Shared = min(LengthA, LengthB);
    ULONG Index;

    if (TypeA != TypeB)
        return (TypeA < TypeB) ? -1 : 1;

    for (Index = 0; Index < Shared; Index++)
    {
        WCHAR A = Vcb->UpCaseTable ? Vcb->UpCaseTable[NameA[Index]] : RtlUpcaseUnicodeChar(NameA[Index]);
        WCHAR B = Vcb->UpCaseTable ? Vcb->UpCaseTable[NameB[Index]] : RtlUpcaseUnicodeChar(NameB[Index]);

        if (A != B)
            return (A < B) ? -1 : 1;
    }

    if (LengthA != LengthB)
        return (LengthA < LengthB) ? -1 : 1;

    for (Index = 0; Index < Shared; Index++)
    {
        if (NameA[Index] != NameB[Index])
            return (NameA[Index] < NameB[Index]) ? -1 : 1;
    }

    if (VcnA != VcnB)
        return (VcnA < VcnB) ? -1 : 1;

    return 0;
}

/* Keeps the header's link count in step with the indexed names a record holds */
static
VOID
NtfsCountLink(
    _Inout_ PFILE_RECORD_HEADER Record,
    _In_ PNTFS_ATTR_RECORD Attribute,
    _In_ BOOLEAN Added)
{
    if (Attribute->IsNonResident || !(Attribute->Resident.Flags & RA_INDEXED))
        return;

    if (Added)
        Record->LinkCount++;
    else if (Record->LinkCount != 0)
        Record->LinkCount -= 1;
}

/**
* @name NtfsRecordInsertAttribute
*
* Copies Attribute into Record at its sorted position.
*
* @param KeepInstance
* TRUE to keep the attribute's instance, FALSE to give it the record's next one.
*/
NTSTATUS
NtfsRecordInsertAttribute(
    _In_ PDEVICE_EXTENSION Vcb,
    _Inout_ PFILE_RECORD_HEADER Record,
    _In_ PNTFS_ATTR_RECORD Attribute,
    _In_ BOOLEAN KeepInstance,
    _Out_opt_ PULONG InsertedAt)
{
    ULONG Offset = 0;
    ULONG Position;
    ULONG EndOffset;
    PNTFS_ATTR_RECORD Destination;

    if (Attribute->Length > NtfsRecordFreeBytes(Vcb, Record))
        return STATUS_BUFFER_TOO_SMALL;

    Position = Record->AttributeOffset;
    while (NtfsNextAttribute(Vcb, Record, &Offset))
    {
        PNTFS_ATTR_RECORD Current = NtfsAttributeAt(Record, Offset);
        LONG Order;

        Order = NtfsCompareAttributeOrder(Vcb,
                                          Attribute->Type,
                                          (PCWCH)((PUCHAR)Attribute + Attribute->NameOffset),
                                          Attribute->NameLength,
                                          NtfsLowestVcn(Attribute),
                                          Current->Type,
                                          (PCWCH)((PUCHAR)Current + Current->NameOffset),
                                          Current->NameLength,
                                          NtfsLowestVcn(Current));
        if (Order < 0)
            break;

        Position = Offset + Current->Length;
    }

    EndOffset = Record->BytesInUse;
    RtlMoveMemory((PUCHAR)Record + Position + Attribute->Length,
                  (PUCHAR)Record + Position,
                  EndOffset - Position);

    Destination = NtfsAttributeAt(Record, Position);
    RtlCopyMemory(Destination, Attribute, Attribute->Length);
    Record->BytesInUse += Attribute->Length;

    if (!KeepInstance)
    {
        Destination->Instance = Record->NextAttributeNumber;
        Record->NextAttributeNumber++;
    }

    NtfsCountLink(Record, Destination, TRUE);

    if (InsertedAt != NULL)
        *InsertedAt = Position;

    return STATUS_SUCCESS;
}

VOID
NtfsRecordRemoveAttribute(
    _In_ PDEVICE_EXTENSION Vcb,
    _Inout_ PFILE_RECORD_HEADER Record,
    _In_ ULONG Offset)
{
    PNTFS_ATTR_RECORD Attribute = NtfsAttributeAt(Record, Offset);
    ULONG Length = Attribute->Length;

    UNREFERENCED_PARAMETER(Vcb);

    NtfsCountLink(Record, Attribute, FALSE);

    RtlMoveMemory(Attribute,
                  (PUCHAR)Attribute + Length,
                  Record->BytesInUse - Offset - Length);
    Record->BytesInUse -= Length;
    RtlZeroMemory((PUCHAR)Record + Record->BytesInUse, Length);
}

/* Changes an attribute's length in place, moving what follows it */
NTSTATUS
NtfsRecordResizeAttribute(
    _In_ PDEVICE_EXTENSION Vcb,
    _Inout_ PFILE_RECORD_HEADER Record,
    _In_ ULONG Offset,
    _In_ ULONG NewLength)
{
    PNTFS_ATTR_RECORD Attribute = NtfsAttributeAt(Record, Offset);
    ULONG OldLength = Attribute->Length;
    ULONG TailStart = Offset + OldLength;
    ULONG TailLength = Record->BytesInUse - TailStart;

    ASSERT((NewLength % ATTR_RECORD_ALIGNMENT) == 0);

    if (NewLength > OldLength && NewLength - OldLength > NtfsRecordFreeBytes(Vcb, Record))
        return STATUS_BUFFER_TOO_SMALL;

    RtlMoveMemory((PUCHAR)Record + Offset + NewLength, (PUCHAR)Record + TailStart, TailLength);

    if (NewLength > OldLength)
    {
        RtlZeroMemory((PUCHAR)Attribute + OldLength, NewLength - OldLength);
        Record->BytesInUse += NewLength - OldLength;
    }
    else
    {
        Record->BytesInUse -= OldLength - NewLength;
        RtlZeroMemory((PUCHAR)Record + Record->BytesInUse, OldLength - NewLength);
    }

    Attribute->Length = NewLength;
    return STATUS_SUCCESS;
}

/* RUN BOOKKEEPING **********************************************************/

static
NTSTATUS
NtfsRunArrayAdd(
    _Inout_ PNTFS_RUN_ARRAY Array,
    _In_ ULONGLONG Lcn,
    _In_ ULONGLONG Count)
{
    if (Array->Count == Array->Capacity)
    {
        ULONG Capacity = Array->Capacity ? Array->Capacity * 2 : 8;
        PNTFS_CLUSTER_RUN Runs;

        Runs = ExAllocatePoolWithTag(NonPagedPool, Capacity * sizeof(*Runs), TAG_NTFS);
        if (Runs == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        if (Array->Runs != NULL)
        {
            RtlCopyMemory(Runs, Array->Runs, Array->Count * sizeof(*Runs));
            ExFreePoolWithTag(Array->Runs, TAG_NTFS);
        }

        Array->Runs = Runs;
        Array->Capacity = Capacity;
    }

    Array->Runs[Array->Count].Lcn = Lcn;
    Array->Runs[Array->Count].Count = Count;
    Array->Count++;

    return STATUS_SUCCESS;
}

static
VOID
NtfsRunArrayRelease(
    _In_ PDEVICE_EXTENSION Vcb,
    _Inout_ PNTFS_RUN_ARRAY Array)
{
    ULONG Index;

    for (Index = 0; Index < Array->Count; Index++)
    {
        NTSTATUS Status;

        Status = NtfsReleaseClusters(Vcb, (ULONG)Array->Runs[Index].Lcn, (ULONG)Array->Runs[Index].Count);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Clusters %I64u+%I64u stay marked in use (Status %lx)\n",
                    Array->Runs[Index].Lcn, Array->Runs[Index].Count, Status);
        }
    }

    Array->Count = 0;
}

static
VOID
NtfsRunArrayFree(
    _Inout_ PNTFS_RUN_ARRAY Array)
{
    if (Array->Runs != NULL)
        ExFreePoolWithTag(Array->Runs, TAG_NTFS);

    RtlZeroMemory(Array, sizeof(*Array));
}

/**
* @name NtfsClaimClusters
*
* Takes Count clusters from the volume for the set, appending them to Mcb at Vcn.
* They go back to the volume if the set is closed without a commit.
*/
static
NTSTATUS
NtfsClaimClusters(
    _Inout_ PNTFS_RECORD_SET Set,
    _Inout_ PLARGE_MCB Mcb,
    _In_ LONGLONG Vcn,
    _In_ ULONGLONG Count,
    _In_ ULONG Hint)
{
    PDEVICE_EXTENSION Vcb = Set->Vcb;
    NTSTATUS Status;

    while (Count != 0)
    {
        ULONG First;
        ULONG Assigned;
        ULONG Wanted = (ULONG)min(Count, (ULONGLONG)MAXULONG);

        Status = NtfsAllocateClusters(Vcb, Hint, Wanted, &First, &Assigned);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = NtfsRunArrayAdd(&Set->Claimed, First, Assigned);
        if (!NT_SUCCESS(Status))
        {
            NtfsReleaseClusters(Vcb, First, Assigned);
            return Status;
        }

        _SEH2_TRY
        {
            if (!FsRtlAddLargeMcbEntry(Mcb, Vcn, First, Assigned))
                ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;

        Vcn += Assigned;
        Count -= Assigned;
        Hint = First + Assigned;
    }

    return STATUS_SUCCESS;
}

/* Collects the clusters of Mcb from Vcn on, for release once the set is written */
static
NTSTATUS
NtfsQueueClusterRelease(
    _Inout_ PNTFS_RECORD_SET Set,
    _In_ PLARGE_MCB Mcb,
    _In_ LONGLONG Vcn,
    _Out_opt_ PULONGLONG Released)
{
    ULONG Index;
    LONGLONG RunVcn;
    LONGLONG RunLcn;
    LONGLONG RunCount;
    NTSTATUS Status;

    if (Released != NULL)
        *Released = 0;

    for (Index = 0; FsRtlGetNextLargeMcbEntry(Mcb, Index, &RunVcn, &RunLcn, &RunCount); Index++)
    {
        if (RunLcn == -1 || RunVcn + RunCount <= Vcn)
            continue;

        if (RunVcn < Vcn)
        {
            RunLcn += Vcn - RunVcn;
            RunCount -= Vcn - RunVcn;
        }

        Status = NtfsRunArrayAdd(&Set->Released, RunLcn, RunCount);
        if (!NT_SUCCESS(Status))
            return Status;

        if (Released != NULL)
            *Released += RunCount;
    }

    return STATUS_SUCCESS;
}

/* MAPPING PAIRS ************************************************************/

/**
* @name NtfsPackRuns
*
* Encodes the mapping pairs for VCNs StartVcn up to VcnCount, stopping before
* the run that would not fit in Limit bytes.
*
* @param NextVcn
* Receives the first VCN that was not encoded.
*/
static
VOID
NtfsPackRuns(
    _In_ PLARGE_MCB Mcb,
    _In_ LONGLONG StartVcn,
    _In_ LONGLONG VcnCount,
    _Out_writes_bytes_(Limit) PUCHAR Buffer,
    _In_ ULONG Limit,
    _Out_ PULONG Used,
    _Out_ PLONGLONG NextVcn)
{
    LONGLONG Vcn = StartVcn;
    LONGLONG PreviousLcn = 0;
    ULONG Offset = 0;

    ASSERT(Limit != 0);

    while (Vcn < VcnCount)
    {
        LONGLONG Lcn;
        LONGLONG Count;
        LONGLONG Delta = 0;
        UCHAR LengthBytes;
        UCHAR OffsetBytes = 0;

        if (!FsRtlLookupLargeMcbEntry(Mcb, Vcn, &Lcn, &Count, NULL, NULL, NULL))
        {
            Lcn = -1;
            Count = VcnCount - Vcn;
        }

        Count = min(Count, VcnCount - Vcn);

        LengthBytes = GetPackedByteCount(Count, TRUE);
        if (Lcn != -1)
        {
            Delta = Lcn - PreviousLcn;
            OffsetBytes = GetPackedByteCount(Delta, TRUE);
        }

        /* One more byte stays free for the terminator */
        if (Offset + 1 + LengthBytes + OffsetBytes + 1 > Limit)
            break;

        Buffer[Offset] = (UCHAR)((OffsetBytes << 4) | LengthBytes);
        Offset++;
        RtlCopyMemory(Buffer + Offset, &Count, LengthBytes);
        Offset += LengthBytes;
        RtlCopyMemory(Buffer + Offset, &Delta, OffsetBytes);
        Offset += OffsetBytes;

        if (Lcn != -1)
            PreviousLcn = Lcn;

        Vcn += Count;
    }

    Buffer[Offset] = 0;
    Offset++;

    *Used = Offset;
    *NextVcn = Vcn;
}

/* Mapping pairs budget of one extent, the room an empty record leaves it */
static
ULONG
NtfsExtentBudget(
    _In_ PDEVICE_EXTENSION Vcb,
    _In_ UCHAR NameLength,
    _In_ ULONG HeaderSize)
{
    ULONG RecordSize = Vcb->NtfsInfo.BytesPerFileRecord;

    return RecordSize
           - ALIGN_UP_BY(2 * (RecordSize >> 9), ATTR_RECORD_ALIGNMENT)
           - ALIGN_UP_BY(NameLength * sizeof(WCHAR), ATTR_RECORD_ALIGNMENT)
           - HeaderSize
           - 64;
}

/* RECORD SET ***************************************************************/

static
PFILE_RECORD_HEADER
NtfsAllocateRecordBuffer(
    _In_ PDEVICE_EXTENSION Vcb)
{
    return ExAllocateFromNPagedLookasideList(&Vcb->FileRecLookasideList);
}

static
NTSTATUS
NtfsAddSlot(
    _Inout_ PNTFS_RECORD_SET Set,
    _In_ PFILE_RECORD_HEADER Record,
    _In_ ULONGLONG MftIndex,
    _In_ BOOLEAN Created,
    _Out_opt_ PULONG SlotIndex)
{
    PNTFS_RECORD_SLOT Slot;

    if (Set->SlotCount == Set->SlotCapacity)
    {
        ULONG Capacity = Set->SlotCapacity ? Set->SlotCapacity * 2 : 4;
        PNTFS_RECORD_SLOT Slots;

        Slots = ExAllocatePoolWithTag(NonPagedPool, Capacity * sizeof(*Slots), TAG_NTFS);
        if (Slots == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        RtlZeroMemory(Slots, Capacity * sizeof(*Slots));
        if (Set->Slots != NULL)
        {
            RtlCopyMemory(Slots, Set->Slots, Set->SlotCount * sizeof(*Slots));
            ExFreePoolWithTag(Set->Slots, TAG_NTFS);
        }

        Set->Slots = Slots;
        Set->SlotCapacity = Capacity;
    }

    Slot = &Set->Slots[Set->SlotCount];
    RtlZeroMemory(Slot, sizeof(*Slot));
    Slot->Record = Record;
    Slot->MftIndex = MftIndex;
    Slot->Created = Created;
    Slot->Dirty = Created;

    if (SlotIndex != NULL)
        *SlotIndex = Set->SlotCount;

    Set->SlotCount++;
    return STATUS_SUCCESS;
}

/* Starts an extension record of the set's file, not yet given an MFT slot */
static
NTSTATUS
NtfsCreateExtensionSlot(
    _Inout_ PNTFS_RECORD_SET Set,
    _Out_ PULONG SlotIndex)
{
    PDEVICE_EXTENSION Vcb = Set->Vcb;
    PFILE_RECORD_HEADER Base = Set->Slots[0].Record;
    PFILE_RECORD_HEADER Record;
    PNTFS_ATTR_RECORD End;
    NTSTATUS Status;

    Record = NtfsAllocateRecordBuffer(Vcb);
    if (Record == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Record, Vcb->NtfsInfo.BytesPerFileRecord);
    Record->Ntfs.Type = NRH_FILE_TYPE;
    Record->Ntfs.UsaOffset = sizeof(*Record);
    Record->Ntfs.UsaCount = (USHORT)(Vcb->NtfsInfo.BytesPerFileRecord / Vcb->NtfsInfo.BytesPerSector + 1);
    Record->SequenceNumber = 1;
    Record->AttributeOffset = (USHORT)ALIGN_UP_BY(Record->Ntfs.UsaOffset + Record->Ntfs.UsaCount * sizeof(USHORT),
                                                  ATTR_RECORD_ALIGNMENT);
    Record->Flags = FRH_IN_USE | (Base->Flags & FRH_DIRECTORY);
    Record->BytesAllocated = Vcb->NtfsInfo.BytesPerFileRecord;
    Record->BaseFileRecord = Set->BaseIndex | ((ULONGLONG)Base->SequenceNumber << 48);

    /* AddFixupArray() bumps this, so the first write carries USN 1 */
    *(PUSHORT)((PUCHAR)Record + Record->Ntfs.UsaOffset) = 0;

    End = NtfsAttributeAt(Record, Record->AttributeOffset);
    SetFileRecordEnd(Record, End, FILE_RECORD_END);

    Status = NtfsAddSlot(Set, Record, 0, TRUE, SlotIndex);
    if (!NT_SUCCESS(Status))
        ExFreeToNPagedLookasideList(&Vcb->FileRecLookasideList, Record);

    return Status;
}

static
VOID
NtfsMarkDirty(
    _Inout_ PNTFS_RECORD_SET Set,
    _In_ ULONG SlotIndex)
{
    Set->Slots[SlotIndex].Dirty = TRUE;
}

/**
* @name NtfsRecordSetOpen
*
* Loads a file's base record and every extension record its attribute list names.
*
* @param BaseImage
* The caller's copy of the base record, which may hold changes not yet written.
* NULL to read it.
*/
NTSTATUS
NtfsRecordSetOpen(
    _In_ PDEVICE_EXTENSION Vcb,
    _In_ ULONGLONG BaseIndex,
    _In_opt_ PFILE_RECORD_HEADER BaseImage,
    _Out_ PNTFS_RECORD_SET Set)
{
    PFILE_RECORD_HEADER Base;
    PNTFS_ATTR_CONTEXT ListContext = NULL;
    PUCHAR List = NULL;
    ULONGLONG ListLength;
    ULONG Offset;
    NTSTATUS Status;

    RtlZeroMemory(Set, sizeof(*Set));
    Set->Vcb = Vcb;
    Set->BaseIndex = BaseIndex & NTFS_MFT_MASK;

    Base = NtfsAllocateRecordBuffer(Vcb);
    if (Base == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (BaseImage != NULL)
    {
        RtlCopyMemory(Base, BaseImage, Vcb->NtfsInfo.BytesPerFileRecord);
        Status = STATUS_SUCCESS;
    }
    else
    {
        Status = ReadFileRecord(Vcb, Set->BaseIndex, Base);
    }

    if (NT_SUCCESS(Status))
        Status = NtfsAddSlot(Set, Base, Set->BaseIndex, FALSE, NULL);

    if (!NT_SUCCESS(Status))
    {
        ExFreeToNPagedLookasideList(&Vcb->FileRecLookasideList, Base);
        return Status;
    }

    Status = FindAttribute(Vcb, Base, AttributeAttributeList, L"", 0, &ListContext, NULL);
    if (!NT_SUCCESS(Status))
        return STATUS_SUCCESS;

    ListLength = AttributeDataLength(ListContext->pRecord);
    if (ListLength > MAXUSHORT * 16)
    {
        DPRINT1("Attribute list of record %I64u is %I64u bytes\n", Set->BaseIndex, ListLength);
        ReleaseAttributeContext(ListContext);
        NtfsRecordSetClose(Set);
        return STATUS_FILE_CORRUPT_ERROR;
    }

    List = ExAllocatePoolWithTag(NonPagedPool, (ULONG)ListLength + 1, TAG_NTFS);
    if (List == NULL)
    {
        ReleaseAttributeContext(ListContext);
        NtfsRecordSetClose(Set);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (ReadAttribute(Vcb, ListContext, 0, (PCHAR)List, (ULONG)ListLength) != ListLength)
    {
        DPRINT1("Short read of the attribute list of record %I64u\n", Set->BaseIndex);
        Status = STATUS_FILE_CORRUPT_ERROR;
        goto Quit;
    }

    for (Offset = 0; Offset + sizeof(NTFS_ATTRIBUTE_LIST_ITEM) <= ListLength; )
    {
        PNTFS_ATTRIBUTE_LIST_ITEM Item = (PNTFS_ATTRIBUTE_LIST_ITEM)(List + Offset);
        ULONGLONG ItemIndex = Item->MFTIndex & NTFS_MFT_MASK;
        PFILE_RECORD_HEADER Extension;
        ULONG Known;

        if (Item->Length < sizeof(NTFS_ATTRIBUTE_LIST_ITEM) || Offset + Item->Length > ListLength)
        {
            DPRINT1("Damaged attribute list entry at 0x%lx of record %I64u\n", Offset, Set->BaseIndex);
            Status = STATUS_FILE_CORRUPT_ERROR;
            goto Quit;
        }

        Offset += Item->Length;

        for (Known = 0; Known < Set->SlotCount; Known++)
        {
            if (Set->Slots[Known].MftIndex == ItemIndex)
                break;
        }

        if (Known < Set->SlotCount)
            continue;

        Extension = NtfsAllocateRecordBuffer(Vcb);
        if (Extension == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Quit;
        }

        Status = ReadFileRecord(Vcb, ItemIndex, Extension);
        if (NT_SUCCESS(Status))
            Status = NtfsCheckFileReference(Extension, Item->MFTIndex);

        if (NT_SUCCESS(Status) &&
            (!(Extension->Flags & FRH_IN_USE) ||
             (Extension->BaseFileRecord & NTFS_MFT_MASK) != Set->BaseIndex))
        {
            DPRINT1("Record %I64u is not an extension of record %I64u\n", ItemIndex, Set->BaseIndex);
            Status = STATUS_FILE_CORRUPT_ERROR;
        }

        if (NT_SUCCESS(Status))
            Status = NtfsAddSlot(Set, Extension, ItemIndex, FALSE, NULL);

        if (!NT_SUCCESS(Status))
        {
            ExFreeToNPagedLookasideList(&Vcb->FileRecLookasideList, Extension);
            goto Quit;
        }
    }

    Set->HadList = TRUE;
    Status = STATUS_SUCCESS;

Quit:
    ExFreePoolWithTag(List, TAG_NTFS);
    ReleaseAttributeContext(ListContext);

    if (!NT_SUCCESS(Status))
        NtfsRecordSetClose(Set);

    return Status;
}

/* Drops the set. Clusters claimed by an uncommitted set go back to the volume. */
VOID
NtfsRecordSetClose(
    _Inout_ PNTFS_RECORD_SET Set)
{
    ULONG Index;

    /* A commit empties this, so only an abandoned edit gives clusters back */
    NtfsRunArrayRelease(Set->Vcb, &Set->Claimed);

    for (Index = 0; Index < Set->SlotCount; Index++)
    {
        if (Set->Slots[Index].Record != NULL)
            ExFreeToNPagedLookasideList(&Set->Vcb->FileRecLookasideList, Set->Slots[Index].Record);
    }

    if (Set->Slots != NULL)
        ExFreePoolWithTag(Set->Slots, TAG_NTFS);

    NtfsRunArrayFree(&Set->Claimed);
    NtfsRunArrayFree(&Set->Released);

    Set->Slots = NULL;
    Set->SlotCount = 0;
}

/**
* @name NtfsRecordSetLocate
*
* Finds an attribute anywhere in the set.
*
* @param MatchVcn
* TRUE to require Id->LowestVcn, FALSE to take the first extent.
*/
BOOLEAN
NtfsRecordSetLocate(
    _In_ PNTFS_RECORD_SET Set,
    _In_ PNTFS_ATTR_ID Id,
    _In_ BOOLEAN MatchVcn,
    _Out_ PULONG SlotIndex,
    _Out_ PULONG Offset)
{
    ULONG Index;

    for (Index = 0; Index < Set->SlotCount; Index++)
    {
        PFILE_RECORD_HEADER Record = Set->Slots[Index].Record;
        ULONG Current = 0;

        if (Set->Slots[Index].Emptied)
            continue;

        while (NtfsNextAttribute(Set->Vcb, Record, &Current))
        {
            PNTFS_ATTR_RECORD Attribute = NtfsAttributeAt(Record, Current);

            if (!NtfsAttributeIs(Attribute, Id, MatchVcn))
                continue;

            if (!MatchVcn && NtfsLowestVcn(Attribute) != 0)
                continue;

            *SlotIndex = Index;
            *Offset = Current;
            return TRUE;
        }
    }

    return FALSE;
}

PNTFS_ATTR_RECORD
NtfsRecordSetAttribute(
    _In_ PNTFS_RECORD_SET Set,
    _In_ ULONG SlotIndex,
    _In_ ULONG Offset)
{
    return NtfsAttributeAt(Set->Slots[SlotIndex].Record, Offset);
}

/* ATTRIBUTE LIST ***********************************************************/

static
ULONG
NtfsListEntryLength(
    _In_ UCHAR NameLength)
{
    return ALIGN_UP_BY(NTFS_LIST_ENTRY_NAME_OFFSET + NameLength * sizeof(WCHAR), ATTR_RECORD_ALIGNMENT);
}

/* Bytes the list of the set takes, and whether any extension record holds attributes */
static
ULONG
NtfsMeasureList(
    _In_ PNTFS_RECORD_SET Set,
    _Out_ PBOOLEAN Needed)
{
    ULONG Bytes = 0;
    ULONG Index;

    *Needed = FALSE;

    for (Index = 0; Index < Set->SlotCount; Index++)
    {
        PFILE_RECORD_HEADER Record = Set->Slots[Index].Record;
        ULONG Offset = 0;

        if (Set->Slots[Index].Emptied)
            continue;

        while (NtfsNextAttribute(Set->Vcb, Record, &Offset))
        {
            PNTFS_ATTR_RECORD Attribute = NtfsAttributeAt(Record, Offset);

            if (Attribute->Type == AttributeAttributeList)
                continue;

            Bytes += NtfsListEntryLength(Attribute->NameLength);
            if (Index != 0)
                *Needed = TRUE;
        }
    }

    return Bytes;
}

static
ULONGLONG
NtfsSlotReference(
    _In_ PNTFS_RECORD_SLOT Slot)
{
    return Slot->MftIndex | ((ULONGLONG)Slot->Record->SequenceNumber << 48);
}

/**
* @name NtfsBuildList
*
* Writes the attribute list of the set, sorted by type, name and starting VCN,
* into Buffer, which holds Length bytes as NtfsMeasureList() gave them.
*/
static
NTSTATUS
NtfsBuildList(
    _In_ PNTFS_RECORD_SET Set,
    _Out_writes_bytes_(Length) PUCHAR Buffer,
    _In_ ULONG Length)
{
    ULONG Written = 0;
    ULONG Index;

    RtlZeroMemory(Buffer, Length);

    for (Index = 0; Index < Set->SlotCount; Index++)
    {
        PFILE_RECORD_HEADER Record = Set->Slots[Index].Record;
        ULONG Offset = 0;

        if (Set->Slots[Index].Emptied)
            continue;

        while (NtfsNextAttribute(Set->Vcb, Record, &Offset))
        {
            PNTFS_ATTR_RECORD Attribute = NtfsAttributeAt(Record, Offset);
            PNTFS_ATTRIBUTE_LIST_ITEM Item;
            ULONG EntryLength;
            ULONG Position;

            if (Attribute->Type == AttributeAttributeList)
                continue;

            EntryLength = NtfsListEntryLength(Attribute->NameLength);
            if (Written + EntryLength > Length)
                return STATUS_BUFFER_OVERFLOW;

            /* Insertion sort; equal keys keep the order they were found in */
            for (Position = 0; Position < Written; )
            {
                PNTFS_ATTRIBUTE_LIST_ITEM Existing = (PNTFS_ATTRIBUTE_LIST_ITEM)(Buffer + Position);
                LONG Order;

                Order = NtfsCompareAttributeOrder(Set->Vcb,
                                                  Attribute->Type,
                                                  (PCWCH)((PUCHAR)Attribute + Attribute->NameOffset),
                                                  Attribute->NameLength,
                                                  NtfsLowestVcn(Attribute),
                                                  Existing->Type,
                                                  (PCWCH)((PUCHAR)Existing + Existing->NameOffset),
                                                  Existing->NameLength,
                                                  Existing->StartingVCN);
                if (Order < 0)
                    break;

                Position += Existing->Length;
            }

            RtlMoveMemory(Buffer + Position + EntryLength, Buffer + Position, Written - Position);
            RtlZeroMemory(Buffer + Position, EntryLength);

            Item = (PNTFS_ATTRIBUTE_LIST_ITEM)(Buffer + Position);
            Item->Type = Attribute->Type;
            Item->Length = (USHORT)EntryLength;
            Item->NameLength = Attribute->NameLength;
            Item->NameOffset = NTFS_LIST_ENTRY_NAME_OFFSET;
            Item->StartingVCN = NtfsLowestVcn(Attribute);
            Item->MFTIndex = NtfsSlotReference(&Set->Slots[Index]);
            Item->Instance = Attribute->Instance;
            RtlCopyMemory((PUCHAR)Item + Item->NameOffset,
                          (PUCHAR)Attribute + Attribute->NameOffset,
                          Attribute->NameLength * sizeof(WCHAR));

            Written += EntryLength;
        }
    }

    ASSERT(Written == Length);
    return STATUS_SUCCESS;
}

/* STREAM LAYOUT ************************************************************/

/* Lists the extents of a stream, sorted by starting VCN */
static
NTSTATUS
NtfsCollectExtents(
    _In_ PNTFS_RECORD_SET Set,
    _In_ PNTFS_ATTR_ID Id,
    _Outptr_result_buffer_(*Count) PNTFS_EXTENT_REF *Extents,
    _Out_ PULONG Count)
{
    PNTFS_EXTENT_REF Table;
    ULONG Capacity = 0;
    ULONG Found = 0;
    ULONG Index;

    for (Index = 0; Index < Set->SlotCount; Index++)
    {
        ULONG Offset = 0;

        if (Set->Slots[Index].Emptied)
            continue;

        while (NtfsNextAttribute(Set->Vcb, Set->Slots[Index].Record, &Offset))
            Capacity++;
    }

    Table = ExAllocatePoolWithTag(NonPagedPool, max(Capacity, 1) * sizeof(*Table), NTFS_EXTENT_TAG);
    if (Table == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    for (Index = 0; Index < Set->SlotCount; Index++)
    {
        PFILE_RECORD_HEADER Record = Set->Slots[Index].Record;
        ULONG Offset = 0;

        if (Set->Slots[Index].Emptied)
            continue;

        while (NtfsNextAttribute(Set->Vcb, Record, &Offset))
        {
            PNTFS_ATTR_RECORD Attribute = NtfsAttributeAt(Record, Offset);
            ULONG Position;

            if (!NtfsAttributeIs(Attribute, Id, FALSE))
                continue;

            for (Position = Found; Position > 0; Position -= 1)
            {
                if (Table[Position - 1].LowestVcn <= NtfsLowestVcn(Attribute))
                    break;

                Table[Position] = Table[Position - 1];
            }

            Table[Position].Slot = Index;
            Table[Position].Offset = Offset;
            Table[Position].LowestVcn = NtfsLowestVcn(Attribute);
            Found++;
        }
    }

    *Extents = Table;
    *Count = Found;
    return STATUS_SUCCESS;
}

/* Builds one map of every extent of a non-resident stream */
static
NTSTATUS
NtfsLoadStreamMap(
    _In_ PNTFS_RECORD_SET Set,
    _In_ PNTFS_ATTR_ID Id,
    _Out_ PLARGE_MCB Mcb)
{
    PNTFS_EXTENT_REF Extents;
    ULONG Count;
    ULONG Index;
    NTSTATUS Status;

    Status = NtfsCollectExtents(Set, Id, &Extents, &Count);
    if (!NT_SUCCESS(Status))
        return Status;

    FsRtlInitializeLargeMcb(Mcb, NonPagedPool);

    for (Index = 0; Index < Count; Index++)
    {
        PNTFS_ATTR_RECORD Attribute = NtfsRecordSetAttribute(Set, Extents[Index].Slot, Extents[Index].Offset);
        ULONGLONG NextVcn = Attribute->NonResident.LowestVCN;

        if (!Attribute->IsNonResident)
        {
            Status = STATUS_FILE_CORRUPT_ERROR;
            break;
        }

        Status = NtfsAddDataRunsToLargeMcb((PUCHAR)Attribute + Attribute->NonResident.MappingPairsOffset, Mcb, &NextVcn);
        if (!NT_SUCCESS(Status))
            break;
    }

    ExFreePoolWithTag(Extents, NTFS_EXTENT_TAG);

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Can't map the extents of attribute 0x%lx in record %I64u (Status %lx)\n", Id->Type, Set->BaseIndex, Status);
        FsRtlUninitializeLargeMcb(Mcb);
    }

    return Status;
}

/* Map of a non-resident stream of the set, for direct reads and writes */
NTSTATUS
NtfsRecordSetMapStream(
    _In_ PNTFS_RECORD_SET Set,
    _In_ PNTFS_ATTR_ID Id,
    _Out_ PLARGE_MCB Mcb)
{
    return NtfsLoadStreamMap(Set, Id, Mcb);
}

/**
* @name NtfsMakeRoomFor
*
* Makes sure an attribute can grow to NewLength in its record, moving it to a
* record of its own or moving others out the way ntfs.sys does.
*
* @param Id
* Identifies the attribute, LowestVcn included. On return it is found again
* with NtfsRecordSetLocate().
*/
static
NTSTATUS
NtfsMakeRoomFor(
    _Inout_ PNTFS_RECORD_SET Set,
    _In_ PNTFS_ATTR_ID Id,
    _In_ ULONG NewLength)
{
    PDEVICE_EXTENSION Vcb = Set->Vcb;
    ULONG Threshold = NtfsMoveThreshold(Vcb);
    ULONG SlotIndex;
    ULONG Offset;
    PNTFS_ATTR_RECORD Attribute;
    PFILE_RECORD_HEADER Record;
    ULONG Round;
    NTSTATUS Status;

    for (Round = 0; Round < 4; Round++)
    {
        ULONG Others = 0;
        ULONG Scan = 0;

        if (!NtfsRecordSetLocate(Set, Id, TRUE, &SlotIndex, &Offset))
            return STATUS_FILE_CORRUPT_ERROR;

        Record = Set->Slots[SlotIndex].Record;
        Attribute = NtfsAttributeAt(Record, Offset);

        if (NewLength <= Attribute->Length + NtfsRecordFreeBytes(Vcb, Record))
            return STATUS_SUCCESS;

        while (NtfsNextAttribute(Vcb, Record, &Scan))
        {
            if (Scan != Offset)
                Others++;
        }

        /* A big attribute that has company goes to a record of its own */
        if (Others != 0 &&
            Attribute->Type != AttributeAttributeList &&
            !NtfsMustBeResident(Attribute->Type) &&
            (Attribute->Length >= Threshold || (NewLength >= Threshold && Set->HadList)))
        {
            ULONG NewSlot;

            Status = NtfsRecordSetMoveToOwnRecord(Set, SlotIndex, Offset, &NewSlot, NULL);
        }
        else
        {
            Status = NtfsRecordSetMakeRoom(Set, SlotIndex, NewLength - Attribute->Length, Id);
        }

        if (!NT_SUCCESS(Status))
            return Status;
    }

    DPRINT1("No room for attribute 0x%lx of file %I64u to grow to %lu bytes\n", Id->Type, Set->BaseIndex, NewLength);
    return STATUS_FILE_SYSTEM_LIMITATION;
}

/**
* @name NtfsLayoutStream
*
* Writes the run list of a non-resident stream back into its extents, starting
* with the extent holding FirstChangedVcn. Extents get the room an empty record
* gives them; what does not fit goes into new extension records.
*/
static
NTSTATUS
NtfsLayoutStream(
    _Inout_ PNTFS_RECORD_SET Set,
    _In_ PNTFS_ATTR_ID StreamId,
    _In_ PLARGE_MCB Mcb,
    _In_ LONGLONG VcnCount,
    _In_ LONGLONG FirstChangedVcn,
    _In_ PNTFS_STREAM_SIZES Sizes)
{
    PDEVICE_EXTENSION Vcb = Set->Vcb;
    PNTFS_EXTENT_REF Extents;
    ULONG Count;
    ULONG Restart;
    ULONG Index;
    PUCHAR Pairs;
    NTFS_ATTR_ID Id;
    PNTFS_ATTR_RECORD Attribute;
    ULONG SlotIndex;
    ULONG Offset;
    ULONG HeaderLength;
    ULONG Budget;
    ULONG Used;
    LONGLONG Start;
    LONGLONG Next;
    USHORT StreamFlags;
    NTSTATUS Status;

    Status = NtfsCollectExtents(Set, StreamId, &Extents, &Count);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Count == 0 || Extents[0].LowestVcn != 0)
    {
        ExFreePoolWithTag(Extents, NTFS_EXTENT_TAG);
        return STATUS_FILE_CORRUPT_ERROR;
    }

    /* The extent that holds the first changed VCN is rewritten, later ones go */
    Restart = 0;
    for (Index = 1; Index < Count; Index++)
    {
        if (Extents[Index].LowestVcn < min(FirstChangedVcn, VcnCount))
            Restart = Index;
    }

    Id = *StreamId;
    Start = Extents[Restart].LowestVcn;
    Attribute = NtfsRecordSetAttribute(Set, Extents[0].Slot, Extents[0].Offset);
    StreamFlags = Attribute->Flags;

    /* Later extents go from the last one back, so offsets found earlier stay valid */
    for (Index = Count - 1; Index > Restart; Index -= 1)
    {
        PFILE_RECORD_HEADER Record = Set->Slots[Extents[Index].Slot].Record;

        NtfsRecordRemoveAttribute(Vcb, Record, Extents[Index].Offset);
        NtfsMarkDirty(Set, Extents[Index].Slot);
        Set->ListDirty = TRUE;
    }

    ExFreePoolWithTag(Extents, NTFS_EXTENT_TAG);

    Pairs = ExAllocatePoolWithTag(NonPagedPool, Vcb->NtfsInfo.BytesPerFileRecord, TAG_NTFS);
    if (Pairs == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* Rewrite the restart extent */
    Id.LowestVcn = Start;
    if (!NtfsRecordSetLocate(Set, &Id, TRUE, &SlotIndex, &Offset))
    {
        Status = STATUS_FILE_CORRUPT_ERROR;
        goto Quit;
    }

    Attribute = NtfsRecordSetAttribute(Set, SlotIndex, Offset);
    HeaderLength = Attribute->NonResident.MappingPairsOffset;
    Budget = NtfsExtentBudget(Vcb,
                              Attribute->NameLength,
                              (Start == 0 && (StreamFlags & (NTFS_ATTR_COMPRESSION_MASK | NTFS_ATTR_SPARSE))) ?
                                  NTFS_NONRESIDENT_HEADER_EX : NTFS_NONRESIDENT_HEADER);

    NtfsPackRuns(Mcb, Start, VcnCount, Pairs, Budget, &Used, &Next);

    Status = NtfsMakeRoomFor(Set, &Id, ALIGN_UP_BY(HeaderLength + Used, ATTR_RECORD_ALIGNMENT));
    if (!NT_SUCCESS(Status))
        goto Quit;

    if (!NtfsRecordSetLocate(Set, &Id, TRUE, &SlotIndex, &Offset))
    {
        Status = STATUS_FILE_CORRUPT_ERROR;
        goto Quit;
    }

    Status = NtfsRecordResizeAttribute(Vcb,
                                       Set->Slots[SlotIndex].Record,
                                       Offset,
                                       ALIGN_UP_BY(HeaderLength + Used, ATTR_RECORD_ALIGNMENT));
    if (!NT_SUCCESS(Status))
        goto Quit;

    Attribute = NtfsRecordSetAttribute(Set, SlotIndex, Offset);
    RtlZeroMemory((PUCHAR)Attribute + HeaderLength, Attribute->Length - HeaderLength);
    RtlCopyMemory((PUCHAR)Attribute + HeaderLength, Pairs, Used);
    Attribute->NonResident.HighestVCN = Next - 1;
    NtfsMarkDirty(Set, SlotIndex);

    /* Whatever is left goes into new extents, one record each */
    while (Next < VcnCount)
    {
        PNTFS_ATTR_RECORD Extent;
        PUCHAR Buffer;
        ULONG NameBytes = Id.NameLength * sizeof(WCHAR);
        ULONG PairsOffset = ALIGN_UP_BY(NTFS_NONRESIDENT_HEADER + NameBytes, ATTR_RECORD_ALIGNMENT);
        ULONG NewSlot;
        LONGLONG ExtentStart = Next;

        Budget = NtfsExtentBudget(Vcb, Id.NameLength, NTFS_NONRESIDENT_HEADER);
        NtfsPackRuns(Mcb, ExtentStart, VcnCount, Pairs, Budget, &Used, &Next);
        if (Next == ExtentStart)
        {
            DPRINT1("A run of attribute 0x%lx won't fit an empty record\n", Id.Type);
            Status = STATUS_FILE_CORRUPT_ERROR;
            goto Quit;
        }

        Buffer = ExAllocatePoolWithTag(NonPagedPool, PairsOffset + Used + ATTR_RECORD_ALIGNMENT, TAG_NTFS);
        if (Buffer == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Quit;
        }

        Extent = (PNTFS_ATTR_RECORD)Buffer;
        RtlZeroMemory(Extent, PairsOffset + Used + ATTR_RECORD_ALIGNMENT);
        Extent->Type = Id.Type;
        Extent->Length = ALIGN_UP_BY(PairsOffset + Used, ATTR_RECORD_ALIGNMENT);
        Extent->IsNonResident = TRUE;
        Extent->NameLength = Id.NameLength;
        Extent->NameOffset = NTFS_NONRESIDENT_HEADER;
        Extent->Flags = StreamFlags;
        Extent->NonResident.LowestVCN = ExtentStart;
        Extent->NonResident.HighestVCN = Next - 1;
        Extent->NonResident.MappingPairsOffset = (USHORT)PairsOffset;
        RtlCopyMemory(Buffer + NTFS_NONRESIDENT_HEADER, Id.Name, NameBytes);
        RtlCopyMemory(Buffer + PairsOffset, Pairs, Used);

        Status = NtfsCreateExtensionSlot(Set, &NewSlot);
        if (NT_SUCCESS(Status))
            Status = NtfsRecordInsertAttribute(Vcb, Set->Slots[NewSlot].Record, Extent, FALSE, NULL);

        ExFreePoolWithTag(Buffer, TAG_NTFS);

        if (!NT_SUCCESS(Status))
            goto Quit;

        Set->ListDirty = TRUE;
    }

    /* Only the first extent carries the sizes */
    Id.LowestVcn = 0;
    if (!NtfsRecordSetLocate(Set, &Id, TRUE, &SlotIndex, &Offset))
    {
        Status = STATUS_FILE_CORRUPT_ERROR;
        goto Quit;
    }

    Attribute = NtfsRecordSetAttribute(Set, SlotIndex, Offset);
    Attribute->NonResident.AllocatedSize = Sizes->AllocatedSize;
    Attribute->NonResident.DataSize = Sizes->DataSize;
    Attribute->NonResident.InitializedSize = Sizes->InitializedSize;
    if ((Attribute->Flags & (NTFS_ATTR_COMPRESSION_MASK | NTFS_ATTR_SPARSE)) &&
        Attribute->NonResident.MappingPairsOffset >= NTFS_NONRESIDENT_HEADER_EX &&
        (Attribute->NameLength == 0 || Attribute->NameOffset >= NTFS_NONRESIDENT_HEADER_EX))
    {
        Attribute->NonResident.CompressedSize = Sizes->CompressedSize;
    }

    NtfsMarkDirty(Set, SlotIndex);
    Status = STATUS_SUCCESS;

Quit:
    ExFreePoolWithTag(Pairs, TAG_NTFS);
    return Status;
}

/* Writes zeros and then Value over the start of a new run list */
static
NTSTATUS
NtfsFillNewClusters(
    _In_ PDEVICE_EXTENSION Vcb,
    _In_ PLARGE_MCB Mcb,
    _In_ ULONGLONG Bytes,
    _In_reads_bytes_(ValueLength) PUCHAR Value,
    _In_ ULONG ValueLength)
{
    ULONG ClusterSize = Vcb->NtfsInfo.BytesPerCluster;
    ULONGLONG Total = ROUND_UP(Bytes, ClusterSize);
    ULONGLONG Position = 0;
    PUCHAR Chunk;
    ULONG ChunkSize = max(NTFS_ZERO_CHUNK, ClusterSize);
    NTSTATUS Status = STATUS_SUCCESS;

    Chunk = ExAllocatePoolWithTag(NonPagedPool, ChunkSize, TAG_NTFS);
    if (Chunk == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    while (Position < Total)
    {
        LONGLONG Lcn;
        LONGLONG Available;
        ULONG Length;
        LONGLONG Vcn = Position / ClusterSize;

        if (!FsRtlLookupLargeMcbEntry(Mcb, Vcn, &Lcn, &Available, NULL, NULL, NULL) || Lcn == -1)
        {
            Status = STATUS_FILE_CORRUPT_ERROR;
            break;
        }

        Length = (ULONG)min((ULONGLONG)Available * ClusterSize, (ULONGLONG)ChunkSize);
        Length = (ULONG)min((ULONGLONG)Length, Total - Position);

        RtlZeroMemory(Chunk, Length);
        if (Position < ValueLength)
            RtlCopyMemory(Chunk, Value + Position, (ULONG)min((ULONGLONG)Length, ValueLength - Position));

        Status = NtfsWriteDisk(Vcb->StorageDevice,
                               Lcn * ClusterSize,
                               Length,
                               Vcb->NtfsInfo.BytesPerSector,
                               Chunk);
        if (!NT_SUCCESS(Status))
            break;

        Position += Length;
    }

    ExFreePoolWithTag(Chunk, TAG_NTFS);
    return Status;
}

/* Compression unit a new non-resident attribute with these flags gets */
static
USHORT
NtfsCompressionUnitFor(
    _In_ PDEVICE_EXTENSION Vcb,
    _In_ USHORT Flags)
{
    ULONG SparseClusters;
    USHORT Shift = 0;

    if (Flags & NTFS_ATTR_COMPRESSION_MASK)
        return 4;

    if (!(Flags & NTFS_ATTR_SPARSE))
        return 0;

    SparseClusters = max(Vcb->NtfsInfo.BytesPerCluster, 0x10000) / Vcb->NtfsInfo.BytesPerCluster;
    while (Shift < 4 && (2UL << Shift) <= SparseClusters)
        Shift++;

    return Shift;
}

/**
* @name NtfsConvertToNonResident
*
* Moves a resident attribute's value out to clusters, as ntfs.sys does when a
* value outgrows its record. Compressed values keep their flag on volumes with
* clusters up to 4 KB and get compression unit 4.
*/
static
NTSTATUS
NtfsConvertToNonResident(
    _Inout_ PNTFS_RECORD_SET Set,
    _In_ ULONG SlotIndex,
    _In_ ULONG Offset,
    _In_ ULONGLONG DataSize)
{
    PDEVICE_EXTENSION Vcb = Set->Vcb;
    ULONG ClusterSize = Vcb->NtfsInfo.BytesPerCluster;
    PNTFS_ATTR_RECORD Attribute = NtfsRecordSetAttribute(Set, SlotIndex, Offset);
    NTFS_ATTR_ID Id;
    NTFS_STREAM_SIZES Sizes;
    LARGE_MCB Mcb;
    PUCHAR Value = NULL;
    ULONG ValueLength = Attribute->Resident.ValueLength;
    USHORT Flags = Attribute->Flags;
    USHORT Instance = Attribute->Instance;
    USHORT CompressionUnit;
    ULONG HeaderSize;
    ULONG PairsOffset;
    ULONG NewLength;
    ULONGLONG AllocationBytes;
    NTSTATUS Status;

    if (NtfsMustBeResident(Attribute->Type))
        return STATUS_INVALID_PARAMETER;

    NtfsAttrIdFromRecord(Attribute, &Id);

    /* Compression only works with clusters of 4 KB or less */
    if (ClusterSize > 0x1000)
        Flags &= ~NTFS_ATTR_COMPRESSION_MASK;

    CompressionUnit = NtfsCompressionUnitFor(Vcb, Flags);
    HeaderSize = (Flags & (NTFS_ATTR_COMPRESSION_MASK | NTFS_ATTR_SPARSE)) ? NTFS_NONRESIDENT_HEADER_EX : NTFS_NONRESIDENT_HEADER;
    PairsOffset = ALIGN_UP_BY(HeaderSize + Id.NameLength * sizeof(WCHAR), ATTR_RECORD_ALIGNMENT);
    NewLength = ALIGN_UP_BY(PairsOffset + 1, ATTR_RECORD_ALIGNMENT);

    DataSize = max(DataSize, (ULONGLONG)ValueLength);
    AllocationBytes = ROUND_UP(DataSize, ClusterSize);
    if (CompressionUnit != 0)
        AllocationBytes = ROUND_UP(AllocationBytes, (ULONGLONG)ClusterSize << CompressionUnit);

    if (ValueLength != 0)
    {
        Value = ExAllocatePoolWithTag(NonPagedPool, ValueLength, TAG_NTFS);
        if (Value == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        RtlCopyMemory(Value, (PUCHAR)Attribute + Attribute->Resident.ValueOffset, ValueLength);
    }

    FsRtlInitializeLargeMcb(&Mcb, NonPagedPool);

    Status = NtfsClaimClusters(Set, &Mcb, 0, AllocationBytes / ClusterSize, 0);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* The read path takes everything up to DataSize as data, so it all starts zeroed */
    Status = NtfsFillNewClusters(Vcb, &Mcb, DataSize, Value, ValueLength);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* Swap the resident record for an empty non-resident one of the same instance */
    {
        PUCHAR Buffer;
        PNTFS_ATTR_RECORD Header;

        Buffer = ExAllocatePoolWithTag(NonPagedPool, NewLength, TAG_NTFS);
        if (Buffer == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Quit;
        }

        RtlZeroMemory(Buffer, NewLength);
        Header = (PNTFS_ATTR_RECORD)Buffer;
        Header->Type = Id.Type;
        Header->Length = NewLength;
        Header->IsNonResident = TRUE;
        Header->NameLength = Id.NameLength;
        Header->NameOffset = (USHORT)HeaderSize;
        Header->Flags = Flags;
        Header->Instance = Instance;
        Header->NonResident.LowestVCN = 0;
        Header->NonResident.HighestVCN = (ULONGLONG)-1;
        Header->NonResident.MappingPairsOffset = (USHORT)PairsOffset;
        Header->NonResident.CompressionUnit = CompressionUnit;
        RtlCopyMemory(Buffer + HeaderSize, Id.Name, Id.NameLength * sizeof(WCHAR));

        NtfsRecordRemoveAttribute(Vcb, Set->Slots[SlotIndex].Record, Offset);
        NtfsMarkDirty(Set, SlotIndex);

        /* A tiny value can take less room than the header replacing it */
        Status = NtfsRecordSetMakeRoom(Set, SlotIndex, NewLength, NULL);
        if (NT_SUCCESS(Status))
            Status = NtfsRecordInsertAttribute(Vcb, Set->Slots[SlotIndex].Record, Header, TRUE, NULL);

        ExFreePoolWithTag(Buffer, TAG_NTFS);

        if (!NT_SUCCESS(Status))
            goto Quit;
    }

    Sizes.AllocatedSize = AllocationBytes;
    Sizes.DataSize = DataSize;
    Sizes.InitializedSize = DataSize;
    Sizes.CompressedSize = AllocationBytes;

    Status = NtfsLayoutStream(Set, &Id, &Mcb, AllocationBytes / ClusterSize, 0, &Sizes);

    if (Set->HadList)
        Set->ListDirty = TRUE;

Quit:
    FsRtlUninitializeLargeMcb(&Mcb);
    if (Value != NULL)
        ExFreePoolWithTag(Value, TAG_NTFS);

    return Status;
}

/**
* @name NtfsRecordSetMoveToOwnRecord
*
* Moves one attribute into a new extension record, where it gets instance 0.
*/
NTSTATUS
NtfsRecordSetMoveToOwnRecord(
    _Inout_ PNTFS_RECORD_SET Set,
    _In_ ULONG SlotIndex,
    _In_ ULONG Offset,
    _Out_ PULONG NewSlot,
    _Out_opt_ PULONG NewOffset)
{
    PDEVICE_EXTENSION Vcb = Set->Vcb;
    PNTFS_ATTR_RECORD Attribute = NtfsRecordSetAttribute(Set, SlotIndex, Offset);
    NTSTATUS Status;

    if (Attribute->Type == AttributeStandardInformation || Attribute->Type == AttributeAttributeList)
        return STATUS_INVALID_PARAMETER;

    Status = NtfsCreateExtensionSlot(Set, NewSlot);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Creating the slot may have moved the table, not the records */
    Attribute = NtfsRecordSetAttribute(Set, SlotIndex, Offset);

    Status = NtfsRecordInsertAttribute(Vcb, Set->Slots[*NewSlot].Record, Attribute, FALSE, NewOffset);
    if (!NT_SUCCESS(Status))
        return Status;

    NtfsRecordRemoveAttribute(Vcb, Set->Slots[SlotIndex].Record, Offset);
    NtfsMarkDirty(Set, SlotIndex);
    Set->ListDirty = TRUE;

    DPRINT("Attribute 0x%lx of record %I64u moved to a record of its own\n", Attribute->Type, Set->BaseIndex);
    return STATUS_SUCCESS;
}

/**
* @name NtfsSplitRecord
*
* Moves the tail of a record into a new extension record. The split point is
* the first attribute past the attribute list whose end reaches the halfway
* mark of the record, counting the list it will need and the growth asked for.
*/
static
NTSTATUS
NtfsSplitRecord(
    _Inout_ PNTFS_RECORD_SET Set,
    _In_ ULONG SlotIndex,
    _In_ ULONG Growth,
    _In_opt_ PNTFS_ATTR_ID Growing)
{
    PDEVICE_EXTENSION Vcb = Set->Vcb;
    PFILE_RECORD_HEADER Record = Set->Slots[SlotIndex].Record;
    ULONG ListSize = 0;
    ULONG Target;
    ULONG Position;
    ULONG Offset = 0;
    ULONG SplitAt = 0;
    BOOLEAN First = TRUE;
    BOOLEAN ListCounted;
    NTFS_ATTR_ID ListId;
    ULONG ListSlot;
    ULONG ListOffset;
    ULONG NewSlot;
    NTSTATUS Status;

    NtfsAttrIdInit(&ListId, AttributeAttributeList, NULL, 0);
    if (SlotIndex == 0 && !NtfsRecordSetLocate(Set, &ListId, TRUE, &ListSlot, &ListOffset))
    {
        BOOLEAN Needed;

        ListSize = ALIGN_UP_BY(FIELD_OFFSET(NTFS_ATTR_RECORD, Resident.Reserved) + sizeof(UCHAR), ATTR_RECORD_ALIGNMENT) +
                   NtfsMeasureList(Set, &Needed);
    }

    Target = min(Record->BytesInUse + ListSize - 8, (Record->BytesInUse + ListSize + Growth + 52) / 2);

    Position = Record->AttributeOffset;
    ListCounted = (ListSize == 0);
    while (NtfsNextAttribute(Vcb, Record, &Offset))
    {
        PNTFS_ATTR_RECORD Attribute = NtfsAttributeAt(Record, Offset);
        ULONG End;

        if (!ListCounted && Attribute->Type > AttributeAttributeList)
        {
            Position += ListSize;
            ListCounted = TRUE;
        }

        End = Position + Attribute->Length;
        if (Growing != NULL && NtfsAttributeIs(Attribute, Growing, TRUE))
            End += Growth;

        if (Attribute->Type > AttributeAttributeList && !First && End >= Target)
        {
            SplitAt = Offset;
            break;
        }

        First = FALSE;
        Position = End;
    }

    if (SplitAt == 0)
    {
        DPRINT1("Record %I64u of file %I64u has nothing it can split off\n", Set->Slots[SlotIndex].MftIndex, Set->BaseIndex);
        return STATUS_FILE_SYSTEM_LIMITATION;
    }

    Status = NtfsCreateExtensionSlot(Set, &NewSlot);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Creating the slot may have reallocated the table */
    Record = Set->Slots[SlotIndex].Record;

    while (NtfsAttributeAt(Record, SplitAt)->Type != AttributeEnd)
    {
        Status = NtfsRecordInsertAttribute(Vcb, Set->Slots[NewSlot].Record, NtfsAttributeAt(Record, SplitAt), FALSE, NULL);
        if (!NT_SUCCESS(Status))
            return Status;

        NtfsRecordRemoveAttribute(Vcb, Record, SplitAt);
    }

    NtfsMarkDirty(Set, SlotIndex);
    Set->ListDirty = TRUE;

    DPRINT("Record %I64u of file %I64u split at 0x%lx\n", Set->Slots[SlotIndex].MftIndex, Set->BaseIndex, SplitAt);
    return STATUS_SUCCESS;
}

/**
* @name NtfsRecordSetMakeRoom
*
* Frees Needed bytes in one record of the set. The largest attribute at least
* NtfsMoveThreshold() long goes first: a resident one moves out to clusters, a
* non-resident one to a record of its own. With no such attribute the record
* is split.
*
* @param Keep
* Attribute that must stay where it is, or NULL.
*/
NTSTATUS
NtfsRecordSetMakeRoom(
    _Inout_ PNTFS_RECORD_SET Set,
    _In_ ULONG SlotIndex,
    _In_ ULONG Needed,
    _In_opt_ PNTFS_ATTR_ID Keep)
{
    PDEVICE_EXTENSION Vcb = Set->Vcb;
    ULONG Threshold = NtfsMoveThreshold(Vcb);
    NTSTATUS Status;

    while (NtfsRecordFreeBytes(Vcb, Set->Slots[SlotIndex].Record) < Needed)
    {
        PFILE_RECORD_HEADER Record = Set->Slots[SlotIndex].Record;
        ULONG Offset = 0;
        ULONG Largest = 0;
        ULONG LargestLength = 0;
        ULONG Attributes = 0;

        while (NtfsNextAttribute(Vcb, Record, &Offset))
        {
            PNTFS_ATTR_RECORD Attribute = NtfsAttributeAt(Record, Offset);

            Attributes++;

            if (Attribute->Type == AttributeStandardInformation ||
                Attribute->Type == AttributeAttributeList ||
                NtfsMustBeResident(Attribute->Type))
            {
                continue;
            }

            if (Keep != NULL && NtfsAttributeIs(Attribute, Keep, TRUE))
                continue;

            if (Attribute->Length >= Threshold && Attribute->Length > LargestLength)
            {
                Largest = Offset;
                LargestLength = Attribute->Length;
            }
        }

        if (LargestLength != 0 && !NtfsAttributeAt(Record, Largest)->IsNonResident)
        {
            PNTFS_ATTR_RECORD Attribute = NtfsAttributeAt(Record, Largest);

            Status = NtfsConvertToNonResident(Set, SlotIndex, Largest, Attribute->Resident.ValueLength);
        }
        else if (LargestLength != 0 && Attributes > 1)
        {
            ULONG NewSlot;

            Status = NtfsRecordSetMoveToOwnRecord(Set, SlotIndex, Largest, &NewSlot, NULL);
        }
        else
        {
            Status = NtfsSplitRecord(Set, SlotIndex, Needed, Keep);
        }

        if (!NT_SUCCESS(Status))
            return Status;
    }

    return STATUS_SUCCESS;
}

/**
* @name NtfsRecordSetInsertAttribute
*
* Adds a new attribute to the file, in the base record. Other attributes move
* out when the base record is full.
*/
NTSTATUS
NtfsRecordSetInsertAttribute(
    _Inout_ PNTFS_RECORD_SET Set,
    _In_ PNTFS_ATTR_RECORD Attribute)
{
    NTSTATUS Status;

    Status = NtfsRecordSetMakeRoom(Set, 0, Attribute->Length, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = NtfsRecordInsertAttribute(Set->Vcb, Set->Slots[0].Record, Attribute, FALSE, NULL);
    if (NT_SUCCESS(Status))
    {
        NtfsMarkDirty(Set, 0);
        if (Set->HadList || Set->SlotCount > 1)
            Set->ListDirty = TRUE;
    }

    return Status;
}

/* Removes an attribute from whichever record of the set holds it */
VOID
NtfsRecordSetRemoveAttribute(
    _Inout_ PNTFS_RECORD_SET Set,
    _In_ ULONG SlotIndex,
    _In_ ULONG Offset)
{
    NtfsRecordRemoveAttribute(Set->Vcb, Set->Slots[SlotIndex].Record, Offset);
    NtfsMarkDirty(Set, SlotIndex);
    if (Set->HadList || Set->SlotCount > 1)
        Set->ListDirty = TRUE;
}

/**
* @name NtfsRecordSetResizeValue
*
* Sets the value length of a resident attribute that must stay resident, such
* as $INDEX_ROOT, making room in its record when it grows. New bytes are zero.
*/
NTSTATUS
NtfsRecordSetResizeValue(
    _Inout_ PNTFS_RECORD_SET Set,
    _In_ PNTFS_ATTR_ID Id,
    _In_ ULONG NewValueLength)
{
    PDEVICE_EXTENSION Vcb = Set->Vcb;
    PNTFS_ATTR_RECORD Attribute;
    ULONG SlotIndex;
    ULONG Offset;
    ULONG NewLength;
    ULONG OldValueLength;
    NTSTATUS Status;

    if (!NtfsRecordSetLocate(Set, Id, TRUE, &SlotIndex, &Offset))
        return STATUS_FILE_CORRUPT_ERROR;

    Attribute = NtfsRecordSetAttribute(Set, SlotIndex, Offset);
    if (Attribute->IsNonResident)
        return STATUS_INVALID_PARAMETER;

    NewLength = ALIGN_UP_BY(Attribute->Resident.ValueOffset + NewValueLength, ATTR_RECORD_ALIGNMENT);
    if (NewLength > Attribute->Length)
    {
        Status = NtfsRecordSetMakeRoom(Set, SlotIndex, NewLength - Attribute->Length, Id);
        if (!NT_SUCCESS(Status))
            return Status;

        if (!NtfsRecordSetLocate(Set, Id, TRUE, &SlotIndex, &Offset))
            return STATUS_FILE_CORRUPT_ERROR;
    }

    Status = NtfsRecordResizeAttribute(Vcb, Set->Slots[SlotIndex].Record, Offset, NewLength);
    if (!NT_SUCCESS(Status))
        return Status;

    Attribute = NtfsRecordSetAttribute(Set, SlotIndex, Offset);
    OldValueLength = Attribute->Resident.ValueLength;
    if (NewValueLength > OldValueLength)
        RtlZeroMemory((PUCHAR)Attribute + Attribute->Resident.ValueOffset + OldValueLength, NewValueLength - OldValueLength);

    Attribute->Resident.ValueLength = NewValueLength;
    NtfsMarkDirty(Set, SlotIndex);

    return STATUS_SUCCESS;
}

/**
* @name NtfsRecordSetResizeStream
*
* Changes the size or allocation of a stream inside the set. Nothing is
* written; clusters a shrink frees go back after NtfsRecordSetCommit().
*
* @param NewDataSize
* New data size, or NTFS_KEEP_SIZE.
*
* @param NewAllocationSize
* New allocation in bytes, or NTFS_KEEP_SIZE to follow the data size.
*/
NTSTATUS
NtfsRecordSetResizeStream(
    _Inout_ PNTFS_RECORD_SET Set,
    _In_ PNTFS_ATTR_ID StreamId,
    _In_ ULONGLONG NewDataSize,
    _In_ ULONGLONG NewAllocationSize)
{
    PDEVICE_EXTENSION Vcb = Set->Vcb;
    ULONG ClusterSize = Vcb->NtfsInfo.BytesPerCluster;
    ULONG Threshold = NtfsMoveThreshold(Vcb);
    PNTFS_ATTR_RECORD Attribute;
    NTFS_ATTR_ID Id = *StreamId;
    NTFS_STREAM_SIZES Sizes;
    LARGE_MCB Mcb;
    ULONG SlotIndex;
    ULONG Offset;
    ULONGLONG OldClusters;
    ULONGLONG NewClusters;
    ULONGLONG DataSize;
    ULONGLONG Target;
    BOOLEAN Counted;
    NTSTATUS Status;

    Id.LowestVcn = 0;
    if (!NtfsRecordSetLocate(Set, &Id, TRUE, &SlotIndex, &Offset))
        return STATUS_OBJECT_NAME_NOT_FOUND;

    Attribute = NtfsRecordSetAttribute(Set, SlotIndex, Offset);

    if (!Attribute->IsNonResident)
    {
        ULONG NewLength;
        ULONG Free;

        if (NewDataSize == NTFS_KEEP_SIZE || NewDataSize == Attribute->Resident.ValueLength)
            return STATUS_SUCCESS;

        NewLength = (ULONG)min(ALIGN_UP_BY(Attribute->Resident.ValueOffset + NewDataSize, ATTR_RECORD_ALIGNMENT),
                               (ULONGLONG)MAXULONG);
        Free = NtfsRecordFreeBytes(Vcb, Set->Slots[SlotIndex].Record);

        /* Stay resident while it fits, or while it is small enough to make room for */
        if (NewDataSize <= Vcb->NtfsInfo.BytesPerFileRecord &&
            (NewLength <= Attribute->Length + Free || NewLength < Threshold || NtfsMustBeResident(Id.Type)))
        {
            return NtfsRecordSetResizeValue(Set, &Id, (ULONG)NewDataSize);
        }

        return NtfsConvertToNonResident(Set, SlotIndex, Offset, NewDataSize);
    }

    Counted = (Attribute->Flags & (NTFS_ATTR_COMPRESSION_MASK | NTFS_ATTR_SPARSE)) != 0;
    OldClusters = Attribute->NonResident.AllocatedSize / ClusterSize;
    DataSize = (NewDataSize == NTFS_KEEP_SIZE) ? (ULONGLONG)Attribute->NonResident.DataSize : NewDataSize;

    if (NewAllocationSize != NTFS_KEEP_SIZE)
        Target = max(NewAllocationSize, ROUND_UP(DataSize, ClusterSize));
    else if (DataSize > (ULONGLONG)Attribute->NonResident.AllocatedSize || DataSize < (ULONGLONG)Attribute->NonResident.DataSize)
        Target = ROUND_UP(DataSize, ClusterSize);
    else
        Target = Attribute->NonResident.AllocatedSize;

    if (Counted && Attribute->NonResident.CompressionUnit != 0)
        Target = ROUND_UP(Target, (ULONGLONG)ClusterSize << Attribute->NonResident.CompressionUnit);

    NewClusters = Target / ClusterSize;

    Sizes.AllocatedSize = Target;
    Sizes.DataSize = DataSize;
    if (NewDataSize == NTFS_KEEP_SIZE)
        Sizes.InitializedSize = min((ULONGLONG)Attribute->NonResident.InitializedSize, DataSize);
    else
        Sizes.InitializedSize = DataSize;
    Sizes.CompressedSize = Counted ? Attribute->NonResident.CompressedSize : 0;

    Status = NtfsLoadStreamMap(Set, &Id, &Mcb);
    if (!NT_SUCCESS(Status))
        return Status;

    if (NewClusters > OldClusters)
    {
        LONGLONG LastVcn;
        LONGLONG LastLcn;
        ULONG Hint = 0;

        if (FsRtlLookupLastLargeMcbEntry(&Mcb, &LastVcn, &LastLcn) && LastLcn != -1)
            Hint = (ULONG)LastLcn + 1;

        Status = NtfsClaimClusters(Set, &Mcb, OldClusters, NewClusters - OldClusters, Hint);
        if (Counted)
            Sizes.CompressedSize += (NewClusters - OldClusters) * ClusterSize;
    }
    else if (NewClusters < OldClusters)
    {
        ULONGLONG Released;

        Status = NtfsQueueClusterRelease(Set, &Mcb, NewClusters, &Released);
        if (NT_SUCCESS(Status))
        {
            FsRtlTruncateLargeMcb(&Mcb, NewClusters);
            if (Counted)
                Sizes.CompressedSize -= min(Sizes.CompressedSize, Released * ClusterSize);
        }
    }

    if (NT_SUCCESS(Status))
        Status = NtfsLayoutStream(Set, &Id, &Mcb, NewClusters, min(OldClusters, NewClusters), &Sizes);

    FsRtlUninitializeLargeMcb(&Mcb);
    return Status;
}

/* COMMIT *******************************************************************/

/**
* @name NtfsPlaceList
*
* Sizes the base record's $ATTRIBUTE_LIST for the set as it now stands. The
* contents are written later, once new records have their numbers.
*
* @param ListClusters
* Receives the clusters claimed for a non-resident list, if one is needed.
*/
static
NTSTATUS
NtfsPlaceList(
    _Inout_ PNTFS_RECORD_SET Set,
    _Out_ PULONG ListLength,
    _Out_ PBOOLEAN Resident)
{
    PDEVICE_EXTENSION Vcb = Set->Vcb;
    ULONG ResidentHeader = ALIGN_UP_BY(FIELD_OFFSET(NTFS_ATTR_RECORD, Resident.Reserved) + sizeof(UCHAR), ATTR_RECORD_ALIGNMENT);
    NTFS_ATTR_ID Id;
    ULONG SlotIndex;
    ULONG Offset;
    BOOLEAN Needed;
    ULONG Length;
    ULONG Round;
    NTSTATUS Status;

    NtfsAttrIdInit(&Id, AttributeAttributeList, NULL, 0);

    for (Round = 0; Round < 8; Round++)
    {
        ULONG ResidentLength;
        PNTFS_ATTR_RECORD Attribute;

        Length = NtfsMeasureList(Set, &Needed);
        *ListLength = Length;

        if (!Needed)
        {
            /* Everything is back in the base record */
            if (NtfsRecordSetLocate(Set, &Id, TRUE, &SlotIndex, &Offset))
            {
                Attribute = NtfsRecordSetAttribute(Set, SlotIndex, Offset);
                if (Attribute->IsNonResident)
                {
                    LARGE_MCB Mcb;
                    ULONGLONG NextVcn = 0;

                    FsRtlInitializeLargeMcb(&Mcb, NonPagedPool);
                    Status = NtfsAddDataRunsToLargeMcb((PUCHAR)Attribute + Attribute->NonResident.MappingPairsOffset, &Mcb, &NextVcn);
                    if (NT_SUCCESS(Status))
                        Status = NtfsQueueClusterRelease(Set, &Mcb, 0, NULL);
                    FsRtlUninitializeLargeMcb(&Mcb);
                    if (!NT_SUCCESS(Status))
                        return Status;
                }

                NtfsRecordRemoveAttribute(Vcb, Set->Slots[SlotIndex].Record, Offset);
                NtfsMarkDirty(Set, SlotIndex);
            }

            *Resident = TRUE;
            *ListLength = 0;
            return STATUS_SUCCESS;
        }

        ResidentLength = ResidentHeader + ALIGN_UP_BY(Length, ATTR_RECORD_ALIGNMENT);

        if (!NtfsRecordSetLocate(Set, &Id, TRUE, &SlotIndex, &Offset))
        {
            UCHAR Buffer[sizeof(NTFS_ATTR_RECORD)];
            PNTFS_ATTR_RECORD Empty = (PNTFS_ATTR_RECORD)Buffer;

            RtlZeroMemory(Buffer, sizeof(Buffer));
            Empty->Type = AttributeAttributeList;
            Empty->Length = ResidentHeader;
            Empty->Resident.ValueOffset = (USHORT)ResidentHeader;

            Status = NtfsRecordSetMakeRoom(Set, 0, Empty->Length, NULL);
            if (!NT_SUCCESS(Status))
                return Status;

            Status = NtfsRecordInsertAttribute(Vcb, Set->Slots[0].Record, Empty, FALSE, NULL);
            if (!NT_SUCCESS(Status))
                return Status;

            NtfsMarkDirty(Set, 0);
            Set->HadList = TRUE;
            continue;
        }

        Attribute = NtfsRecordSetAttribute(Set, SlotIndex, Offset);

        if (!Attribute->IsNonResident)
        {
            ULONG Free = NtfsRecordFreeBytes(Vcb, Set->Slots[0].Record);

            if (ResidentLength <= Attribute->Length + Free || ResidentLength < NtfsMoveThreshold(Vcb))
            {
                Status = NtfsRecordSetResizeValue(Set, &Id, Length);
                if (!NT_SUCCESS(Status))
                    return Status;

                /* Making room may have changed what the list holds */
                if (NtfsMeasureList(Set, &Needed) == Length)
                {
                    *Resident = TRUE;
                    return STATUS_SUCCESS;
                }

                continue;
            }
        }

        /* Too big to live in the base record */
        {
            NTFS_STREAM_SIZES Sizes;
            LARGE_MCB Mcb;
            ULONG Clusters = ROUND_UP(Length, Vcb->NtfsInfo.BytesPerCluster) / Vcb->NtfsInfo.BytesPerCluster;
            ULONG PairsOffset = ALIGN_UP_BY(NTFS_NONRESIDENT_HEADER, ATTR_RECORD_ALIGNMENT);
            UCHAR Buffer[NTFS_NONRESIDENT_HEADER + ATTR_RECORD_ALIGNMENT];
            PNTFS_ATTR_RECORD Header = (PNTFS_ATTR_RECORD)Buffer;

            FsRtlInitializeLargeMcb(&Mcb, NonPagedPool);

            /* The old clusters are released after the new list is on disk */
            if (Attribute->IsNonResident)
            {
                ULONGLONG NextVcn = 0;

                Status = NtfsAddDataRunsToLargeMcb((PUCHAR)Attribute + Attribute->NonResident.MappingPairsOffset, &Mcb, &NextVcn);
                if (NT_SUCCESS(Status))
                    Status = NtfsQueueClusterRelease(Set, &Mcb, 0, NULL);

                FsRtlUninitializeLargeMcb(&Mcb);
                FsRtlInitializeLargeMcb(&Mcb, NonPagedPool);

                if (!NT_SUCCESS(Status))
                {
                    FsRtlUninitializeLargeMcb(&Mcb);
                    return Status;
                }
            }

            RtlZeroMemory(Buffer, sizeof(Buffer));
            Header->Type = AttributeAttributeList;
            Header->Length = ALIGN_UP_BY(PairsOffset + 1, ATTR_RECORD_ALIGNMENT);
            Header->IsNonResident = TRUE;
            Header->NameOffset = NTFS_NONRESIDENT_HEADER;
            Header->Instance = Attribute->Instance;
            Header->NonResident.HighestVCN = (ULONGLONG)-1;
            Header->NonResident.MappingPairsOffset = (USHORT)PairsOffset;

            NtfsRecordRemoveAttribute(Vcb, Set->Slots[SlotIndex].Record, Offset);
            Status = NtfsRecordSetMakeRoom(Set, 0, Header->Length, NULL);
            if (NT_SUCCESS(Status))
                Status = NtfsRecordInsertAttribute(Vcb, Set->Slots[0].Record, Header, TRUE, NULL);
            if (NT_SUCCESS(Status))
                Status = NtfsClaimClusters(Set, &Mcb, 0, Clusters, 0);

            if (NT_SUCCESS(Status))
            {
                Sizes.AllocatedSize = (ULONGLONG)Clusters * Vcb->NtfsInfo.BytesPerCluster;
                Sizes.DataSize = Length;
                Sizes.InitializedSize = Length;
                Sizes.CompressedSize = 0;
                Status = NtfsLayoutStream(Set, &Id, &Mcb, Clusters, 0, &Sizes);
            }

            FsRtlUninitializeLargeMcb(&Mcb);
            NtfsMarkDirty(Set, 0);

            if (!NT_SUCCESS(Status))
                return Status;

            if (NtfsMeasureList(Set, &Needed) == Length)
            {
                *Resident = FALSE;
                return STATUS_SUCCESS;
            }
        }
    }

    DPRINT1("Attribute list of record %I64u doesn't settle\n", Set->BaseIndex);
    return STATUS_FILE_SYSTEM_LIMITATION;
}

/* Fills the list with real record references and puts it where NtfsPlaceList() made room */
static
NTSTATUS
NtfsWriteList(
    _Inout_ PNTFS_RECORD_SET Set,
    _In_ ULONG Length,
    _In_ BOOLEAN Resident)
{
    PDEVICE_EXTENSION Vcb = Set->Vcb;
    NTFS_ATTR_ID Id;
    ULONG SlotIndex;
    ULONG Offset;
    PNTFS_ATTR_RECORD Attribute;
    PUCHAR Buffer;
    NTSTATUS Status;

    NtfsAttrIdInit(&Id, AttributeAttributeList, NULL, 0);
    if (!NtfsRecordSetLocate(Set, &Id, TRUE, &SlotIndex, &Offset))
        return STATUS_FILE_CORRUPT_ERROR;

    Buffer = ExAllocatePoolWithTag(NonPagedPool, max(Length, 1), TAG_NTFS);
    if (Buffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = NtfsBuildList(Set, Buffer, Length);
    if (NT_SUCCESS(Status))
    {
        Attribute = NtfsRecordSetAttribute(Set, SlotIndex, Offset);

        if (Resident)
        {
            ASSERT(Attribute->Resident.ValueLength == Length);
            RtlCopyMemory((PUCHAR)Attribute + Attribute->Resident.ValueOffset, Buffer, Length);
        }
        else
        {
            LARGE_MCB Mcb;
            ULONGLONG NextVcn = 0;

            FsRtlInitializeLargeMcb(&Mcb, NonPagedPool);
            Status = NtfsAddDataRunsToLargeMcb((PUCHAR)Attribute + Attribute->NonResident.MappingPairsOffset, &Mcb, &NextVcn);
            if (NT_SUCCESS(Status))
                Status = NtfsFillNewClusters(Vcb, &Mcb, Length, Buffer, Length);

            FsRtlUninitializeLargeMcb(&Mcb);
        }

        NtfsMarkDirty(Set, SlotIndex);
    }

    ExFreePoolWithTag(Buffer, TAG_NTFS);
    return Status;
}

/**
* @name NtfsRecordSetCommit
*
* Writes the set: new extension records first, then the base record with its
* attribute list, then changed extension records. Records left empty are freed
* last, and clusters a shrink gave up go back to the volume after that.
*/
NTSTATUS
NtfsRecordSetCommit(
    _Inout_ PNTFS_RECORD_SET Set)
{
    PDEVICE_EXTENSION Vcb = Set->Vcb;
    ULONG ListLength = 0;
    BOOLEAN ListResident = TRUE;
    BOOLEAN ListPlaced = FALSE;
    ULONG Index;
    NTSTATUS Status;

    /* Extension records that lost everything are let go */
    for (Index = 1; Index < Set->SlotCount; Index++)
    {
        PNTFS_RECORD_SLOT Slot = &Set->Slots[Index];

        if (!Slot->Emptied && NtfsRecordIsEmpty(Vcb, Slot->Record))
        {
            Slot->Emptied = TRUE;
            Set->ListDirty = TRUE;
        }
    }

    if (Set->ListDirty)
    {
        Status = NtfsPlaceList(Set, &ListLength, &ListResident);
        if (!NT_SUCCESS(Status))
            return Status;

        ListPlaced = TRUE;
    }

    /* New records get their MFT numbers, written as they are */
    for (Index = 1; Index < Set->SlotCount; Index++)
    {
        PNTFS_RECORD_SLOT Slot = &Set->Slots[Index];
        ULONGLONG MftIndex;

        if (!Slot->Created || Slot->Emptied || Slot->MftIndex != 0)
            continue;

        Status = AddNewMftEntry(Slot->Record, Vcb, &MftIndex, TRUE);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("No MFT record for an extension of file %I64u (Status %lx)\n", Set->BaseIndex, Status);
            goto Undo;
        }

        Slot->MftIndex = MftIndex;
        Slot->Dirty = FALSE;
        Slot->Pending = TRUE;
    }

    if (ListPlaced && ListLength != 0)
    {
        Status = NtfsWriteList(Set, ListLength, ListResident);
        if (!NT_SUCCESS(Status))
            goto Undo;
    }

    if (Set->Slots[0].Dirty)
    {
        Status = UpdateFileRecord(Vcb, Set->BaseIndex, Set->Slots[0].Record);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Base record %I64u didn't reach the disk (Status %lx)\n", Set->BaseIndex, Status);
            goto Undo;
        }

        Set->Slots[0].Dirty = FALSE;
    }

    /* From here on the base names the new records and clusters, nothing is undone */
    Set->Claimed.Count = 0;
    for (Index = 1; Index < Set->SlotCount; Index++)
        Set->Slots[Index].Pending = FALSE;

    for (Index = 1; Index < Set->SlotCount; Index++)
    {
        PNTFS_RECORD_SLOT Slot = &Set->Slots[Index];

        if (!Slot->Dirty || Slot->Emptied)
            continue;

        Status = UpdateFileRecord(Vcb, Slot->MftIndex, Slot->Record);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Extension record %I64u of file %I64u didn't reach the disk (Status %lx), run chkdsk\n",
                    Slot->MftIndex, Set->BaseIndex, Status);
            return Status;
        }

        Slot->Dirty = FALSE;
    }

    for (Index = 1; Index < Set->SlotCount; Index++)
    {
        PNTFS_RECORD_SLOT Slot = &Set->Slots[Index];

        if (!Slot->Emptied || Slot->MftIndex == 0)
            continue;

        Status = FreeMftEntry(Vcb, Slot->MftIndex);
        if (!NT_SUCCESS(Status))
            DPRINT1("Empty extension record %I64u stays allocated (Status %lx)\n", Slot->MftIndex, Status);

        Slot->MftIndex = 0;
    }

    NtfsRunArrayRelease(Vcb, &Set->Released);
    Set->ListDirty = FALSE;

    return STATUS_SUCCESS;

Undo:
    for (Index = 1; Index < Set->SlotCount; Index++)
    {
        PNTFS_RECORD_SLOT Slot = &Set->Slots[Index];

        if (Slot->Pending)
        {
            FreeMftEntry(Vcb, Slot->MftIndex);
            Slot->MftIndex = 0;
            Slot->Pending = FALSE;
        }
    }

    return Status;
}

/* FILE LEVEL ***************************************************************/

/* Puts a fresh context of the same attribute into Context */
static
NTSTATUS
NtfsRefreshContext(
    _In_ PDEVICE_EXTENSION Vcb,
    _In_ PFILE_RECORD_HEADER BaseRecord,
    _In_ PNTFS_ATTR_ID Id,
    _Inout_ PNTFS_ATTR_CONTEXT Context)
{
    PNTFS_ATTR_CONTEXT Fresh;
    NTFS_ATTR_CONTEXT Swap;
    NTSTATUS Status;

    Status = FindAttribute(Vcb, BaseRecord, Id->Type, Id->Name, Id->NameLength, &Fresh, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Swap = *Context;
    *Context = *Fresh;
    *Fresh = Swap;
    ReleaseAttributeContext(Fresh);

    return STATUS_SUCCESS;
}

/**
* @name NtfsResizeStream
*
* Sets the size and allocation of a file's stream wherever its extents live,
* and writes every record that changes.
*
* @param BaseRecord
* The caller's copy of the base record. Reread from disk on return.
*
* @param Context
* The stream's context, refreshed on success.
*/
NTSTATUS
NtfsResizeStream(
    _In_ PDEVICE_EXTENSION Vcb,
    _In_ ULONGLONG BaseIndex,
    _Inout_ PFILE_RECORD_HEADER BaseRecord,
    _Inout_ PNTFS_ATTR_CONTEXT Context,
    _In_ ULONGLONG NewDataSize,
    _In_ ULONGLONG NewAllocationSize)
{
    NTFS_RECORD_SET Set;
    NTFS_ATTR_ID Id;
    NTSTATUS Status;
    NTSTATUS ReadStatus;

    NtfsAttrIdFromRecord(Context->pRecord, &Id);
    Id.LowestVcn = 0;

    Status = NtfsRecordSetOpen(Vcb, BaseIndex, BaseRecord, &Set);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = NtfsRecordSetResizeStream(&Set, &Id, NewDataSize, NewAllocationSize);
    if (NT_SUCCESS(Status))
        Status = NtfsRecordSetCommit(&Set);

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Can't resize attribute 0x%lx of record %I64u (Status %lx)\n", Id.Type, BaseIndex, Status);
    }

    NtfsRecordSetClose(&Set);

    /* Pick up whatever reached the disk, success or not */
    ReadStatus = ReadFileRecord(Vcb, BaseIndex & NTFS_MFT_MASK, BaseRecord);
    if (NT_SUCCESS(ReadStatus))
        ReadStatus = NtfsRefreshContext(Vcb, BaseRecord, &Id, Context);

    if (NT_SUCCESS(Status) && !NT_SUCCESS(ReadStatus))
        Status = ReadStatus;

    return Status;
}
