/*
 * PROJECT: ReactOS
 * PURPOSE: SCSI commands and virtual disk extents
 */

#include "vdisk.h"

static ULONGLONG
VdiskNumber(
    _In_reads_(Size) PUCHAR Bytes,
    _In_ ULONG Size)
{
    ULONGLONG Number = 0;
    ULONG Index;

    for (Index = 0; Index < Size; Index++)
        Number = (Number << 8) | Bytes[Index];
    return Number;
}

static VOID
VdiskStore(
    _Out_writes_(Size) PUCHAR Bytes,
    _In_ ULONG Size,
    _In_ ULONGLONG Number)
{
    ULONG Index;

    for (Index = 0; Index < Size; Index++)
    {
        Bytes[Size - Index - 1] = (UCHAR)Number;
        Number >>= 8;
    }
}

static UCHAR
VdiskError(
    _Inout_ PSCSI_REQUEST_BLOCK Srb,
    _In_ UCHAR Key,
    _In_ UCHAR Code)
{
    PSENSE_DATA Sense = Srb->SenseInfoBuffer;

    Srb->DataTransferLength = 0;
    Srb->ScsiStatus = SCSISTAT_CHECK_CONDITION;
    if (!Sense || Srb->SenseInfoBufferLength < sizeof(*Sense))
        return SRB_STATUS_ERROR;
    RtlZeroMemory(Sense, sizeof(*Sense));
    Sense->ErrorCode = 0x70;
    Sense->SenseKey = Key;
    Sense->AdditionalSenseLength = sizeof(*Sense) - 8;
    Sense->AdditionalSenseCode = Code;
    return SRB_STATUS_ERROR | SRB_STATUS_AUTOSENSE_VALID;
}

static NTSTATUS
VdiskTransfer(
    _In_ PVDISK_SLOT Slot,
    _In_ ULONGLONG Offset,
    _Inout_updates_bytes_(Length) PUCHAR Buffer,
    _In_ ULONG Length,
    _In_ BOOLEAN Write)
{
    ULONG First = 0;
    ULONG Limit = Slot->Count;
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS Status;

    while (First < Limit)
    {
        ULONG Middle = First + (Limit - First) / 2;
        PROSVDISK_EXTENT Run = &Slot->Map[Middle];
        if (Run->Start + Run->Length <= Offset)
            First = Middle + 1;
        else
            Limit = Middle;
    }

    while (Length)
    {
        ULONG Count = Length;
        LARGE_INTEGER Position;
        PROSVDISK_EXTENT Run = First < Slot->Count ? &Slot->Map[First] : NULL;

        if (!Run || Offset < Run->Start)
        {
            if (Write)
                return STATUS_MEDIA_WRITE_PROTECTED;
            if (Run && Run->Start - Offset < Count)
                Count = (ULONG)(Run->Start - Offset);
            RtlZeroMemory(Buffer, Count);
        }
        else
        {
            ULONGLONG Within = Offset - Run->Start;

            if (Run->Length - Within < Count)
                Count = (ULONG)(Run->Length - Within);
            Position.QuadPart = Run->FileOffset + Within;
            if (Write)
                Status = ZwWriteFile(
                    Slot->File, NULL, NULL, NULL, &IoStatus, Buffer, Count, &Position, NULL);
            else
                Status = ZwReadFile(
                    Slot->File, NULL, NULL, NULL, &IoStatus, Buffer, Count, &Position, NULL);
            if (!NT_SUCCESS(Status) || IoStatus.Information != Count)
                return STATUS_IO_DEVICE_ERROR;
            First++;
        }
        Offset += Count;
        Length -= Count;
        Buffer += Count;
    }
    return STATUS_SUCCESS;
}

static UCHAR
VdiskFlush(
    _In_ PVDISK_SLOT Slot,
    _Inout_ PSCSI_REQUEST_BLOCK Srb)
{
    IO_STATUS_BLOCK IoStatus;

    if (!(Slot->Info.Flags & ROSVDISK_READ_ONLY) &&
        !NT_SUCCESS(ZwFlushBuffersFile(Slot->File, &IoStatus)))
        return VdiskError(Srb, SCSI_SENSE_HARDWARE_ERROR, 0x44);
    return SRB_STATUS_SUCCESS;
}

static UCHAR
VdiskReadWrite(
    _In_ PVDISK_SLOT Slot,
    _Inout_ PSCSI_REQUEST_BLOCK Srb,
    _Inout_ PUCHAR Buffer)
{
    PUCHAR Cdb = Srb->Cdb;
    BOOLEAN Large = Cdb[0] == SCSIOP_READ16 || Cdb[0] == SCSIOP_WRITE16;
    BOOLEAN LongCount = Cdb[0] == SCSIOP_READ12 || Cdb[0] == SCSIOP_WRITE12;
    BOOLEAN Write = Cdb[0] == SCSIOP_WRITE || Cdb[0] == SCSIOP_WRITE16 || Cdb[0] == SCSIOP_WRITE12;
    ULONGLONG First = VdiskNumber(Cdb + 2, Large ? 8 : 4);
    ULONGLONG Count = Large       ? VdiskNumber(Cdb + 10, 4)
                      : LongCount ? VdiskNumber(Cdb + 6, 4)
                                  : VdiskNumber(Cdb + 7, 2);
    ULONGLONG Blocks = Slot->Info.Capacity / Slot->Info.SectorSize;
    ULONGLONG Bytes = Count * Slot->Info.SectorSize;
    NTSTATUS Status;

    if (First > Blocks || Count > Blocks - First)
        return VdiskError(Srb, SCSI_SENSE_ILLEGAL_REQUEST, 0x21);
    if (Write && (Slot->Info.Flags & ROSVDISK_READ_ONLY))
        return VdiskError(Srb, SCSI_SENSE_DATA_PROTECT, SCSI_ADSENSE_WRITE_PROTECT);
    if (Bytes > Srb->DataTransferLength || Bytes > VDISK_MAX_IO ||
        (Bytes && !(Srb->SrbFlags & (Write ? SRB_FLAGS_DATA_OUT : SRB_FLAGS_DATA_IN))))
        return VdiskError(Srb, SCSI_SENSE_ILLEGAL_REQUEST, 0x24);
    Status = VdiskTransfer(Slot, First * Slot->Info.SectorSize, Buffer, (ULONG)Bytes, Write);
    if (!NT_SUCCESS(Status))
        return VdiskError(Srb, SCSI_SENSE_MEDIUM_ERROR, Write ? 0x0c : 0x11);
    Srb->DataTransferLength = (ULONG)Bytes;
    if (Write && (Cdb[1] & 8))
        return VdiskFlush(Slot, Srb);
    return SRB_STATUS_SUCCESS;
}

UCHAR
NTAPI
VdiskExecute(
    _In_ PVDISK_ADAPTER Adapter,
    _Inout_ PSCSI_REQUEST_BLOCK Srb)
{
    PVDISK_SLOT Slot;
    PUCHAR Cdb = Srb->Cdb;
    PVOID Buffer = NULL;
    UCHAR Reply[96] = {0};
    ULONG Size = 0;
    ULONGLONG Last;
    ULONG Header;
    CHAR Serial[16];
    PMDL Mdl = NULL;

    Srb->ScsiStatus = SCSISTAT_GOOD;
    if (Srb->TargetId >= ROSVDISK_SLOTS || Srb->Lun || Srb->PathId ||
        !Adapter->Slots[Srb->TargetId].File)
    {
        Srb->DataTransferLength = 0;
        return SRB_STATUS_NO_DEVICE;
    }
    Slot = &Adapter->Slots[Srb->TargetId];
    Last = Slot->Info.Capacity / Slot->Info.SectorSize - 1;
    if (Srb->Function == SRB_FUNCTION_FLUSH || Srb->Function == SRB_FUNCTION_SHUTDOWN)
        return VdiskFlush(Slot, Srb);
    if (Srb->Function != SRB_FUNCTION_EXECUTE_SCSI)
        return SRB_STATUS_INVALID_REQUEST;
    if (Srb->DataTransferLength)
    {
        if (StorPortGetSystemAddress(Adapter, Srb, &Buffer) != STOR_STATUS_SUCCESS || !Buffer)
            return VdiskError(Srb, SCSI_SENSE_HARDWARE_ERROR, 0x44);
        if (StorPortGetOriginalMdl(Adapter, Srb, (PVOID*)&Mdl) == STOR_STATUS_SUCCESS && Mdl)
        {
            ULONG_PTR Delta = (ULONG_PTR)Srb->DataBuffer - (ULONG_PTR)MmGetMdlVirtualAddress(Mdl);
            if (Delta > MmGetMdlByteCount(Mdl))
                Delta = (ULONG_PTR)Srb->DataBuffer - (ULONG_PTR)Buffer;
            if (Delta > MmGetMdlByteCount(Mdl) ||
                Srb->DataTransferLength > MmGetMdlByteCount(Mdl) - Delta)
                return VdiskError(Srb, SCSI_SENSE_ILLEGAL_REQUEST, 0x24);
            Buffer = (PUCHAR)Buffer + Delta;
        }
    }

    switch (Cdb[0])
    {
        case SCSIOP_REPORT_LUNS:
            Reply[3] = 8;
            Size = 16;
            break;

        case SCSIOP_INQUIRY:
            RtlStringCbPrintfA(Serial, sizeof(Serial), "Image %08lX", Slot->Info.Id);
            if (!(Cdb[1] & 1))
            {
                Reply[2] = 5;
                Reply[3] = 2;
                Reply[4] = 31;
                RtlCopyMemory(Reply + 8, "ReactOS ", 8);
                RtlFillMemory(Reply + 16, 16, ' ');
                RtlCopyMemory(Reply + 16, Serial, 14);
                RtlCopyMemory(Reply + 32, "0001", 4);
                Size = 36;
            }
            else if (!Cdb[2])
            {
                Reply[3] = 2;
                Reply[5] = 0x80;
                Size = 6;
            }
            else if (Cdb[2] == 0x80)
            {
                Reply[1] = 0x80;
                Reply[3] = 14;
                RtlCopyMemory(Reply + 4, Serial, 14);
                Size = 18;
            }
            else
                return VdiskError(Srb, SCSI_SENSE_ILLEGAL_REQUEST, 0x24);
            break;

        case SCSIOP_READ_CAPACITY:
            VdiskStore(Reply, 4, min(Last, MAXULONG));
            VdiskStore(Reply + 4, 4, Slot->Info.SectorSize);
            Size = 8;
            break;

        case SCSIOP_READ_CAPACITY16:
            if ((Cdb[1] & 31) != 0x10)
                return VdiskError(Srb, SCSI_SENSE_ILLEGAL_REQUEST, 0x24);
            VdiskStore(Reply, 8, Last);
            VdiskStore(Reply + 8, 4, Slot->Info.SectorSize);
            Size = 32;
            break;

        case SCSIOP_MODE_SENSE:
        case SCSIOP_MODE_SENSE10:
            Header = Cdb[0] == SCSIOP_MODE_SENSE ? 4 : 8;
            if (Slot->Info.Flags & ROSVDISK_READ_ONLY)
                Reply[Header == 4 ? 2 : 3] = 0x80;
            Size = Header;
            if ((Cdb[2] & 0x3f) == 8 || (Cdb[2] & 0x3f) == 0x3f)
            {
                Reply[Header] = 8;
                Reply[Header + 1] = 18;
                Reply[Header + 2] = 4;
                Size += 20;
            }
            if (Header == 4)
                Reply[0] = (UCHAR)(Size - 1);
            else
                Reply[1] = (UCHAR)(Size - 2);
            break;

        case SCSIOP_READ:
        case SCSIOP_WRITE:
        case SCSIOP_READ12:
        case SCSIOP_WRITE12:
        case SCSIOP_READ16:
        case SCSIOP_WRITE16:
            return VdiskReadWrite(Slot, Srb, Buffer);

        case SCSIOP_SYNCHRONIZE_CACHE:
        case SCSIOP_SYNCHRONIZE_CACHE16:
            return VdiskFlush(Slot, Srb);

        case SCSIOP_TEST_UNIT_READY:
        case SCSIOP_MEDIUM_REMOVAL:
        case SCSIOP_START_STOP_UNIT:
        case SCSIOP_VERIFY:
        case SCSIOP_VERIFY16:
            break;

        default:
            return VdiskError(Srb, SCSI_SENSE_ILLEGAL_REQUEST, 0x20);
    }

    Size = min(Size, Srb->DataTransferLength);
    if (Size)
    {
        if (!(Srb->SrbFlags & SRB_FLAGS_DATA_IN))
            return VdiskError(Srb, SCSI_SENSE_ILLEGAL_REQUEST, 0x24);
        RtlCopyMemory(Buffer, Reply, Size);
    }
    Srb->DataTransferLength = Size;
    return SRB_STATUS_SUCCESS;
}
