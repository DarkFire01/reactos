/*
 * PROJECT:     FreeLoader UEFI Support
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Disk Access Functions
 * COPYRIGHT:   Copyright 2022-2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES ******************************************************************/

#include <uefildr.h>

#include <debug.h>
DBG_DEFAULT_CHANNEL(DISK);

#define TAG_HW_RESOURCE_LIST    'lRwH'
#define TAG_HW_DISK_CONTEXT     'cDwH'
#define FIRST_BIOS_DISK 0x80
#define FIRST_PARTITION 1

/* Maximum block size we support (8KB) - filters out flash devices */
#define MAX_SUPPORTED_BLOCK_SIZE 8192

/* Must hold at least one block of the largest supported size */
#define DISK_READ_BUFFER_SIZE (64 * 1024)
C_ASSERT(DISK_READ_BUFFER_SIZE >= MAX_SUPPORTED_BLOCK_SIZE);

/* The ARC disk table has 32 entries, and the boot CD-ROM uses a second one */
#define MAX_UEFI_DISKS 31

/* Translated geometry, UEFI only reports the number of blocks */
#define DISK_HEADS              255
#define DISK_SECTORS_PER_TRACK  63

#include "disk/part_gpt.h"

typedef struct tagDISKCONTEXT
{
    UCHAR DriveNumber;
    ULONG SectorSize;
    ULONGLONG SectorOffset;
    ULONGLONG SectorCount;
    ULONGLONG Position; /* Byte offset into the partition */
} DISKCONTEXT;

typedef enum _UEFI_DISK_CLASS
{
    UefiFixedDisk,
    UefiExternalDisk,
    UefiOpticalDisk
} UEFI_DISK_CLASS;

typedef struct _INTERNAL_UEFI_DISK
{
    EFI_HANDLE Handle;
    ULONG UefiHandleIndex;
    UEFI_DISK_CLASS DiskClass;
    EFI_DEVICE_PATH_PROTOCOL *DevicePath;
    ULONG IoAlign;
    CHAR DiskIdentifier[20];
} INTERNAL_UEFI_DISK, *PINTERNAL_UEFI_DISK;

/* GLOBALS *******************************************************************/

extern EFI_SYSTEM_TABLE* GlobalSystemTable;
extern EFI_HANDLE GlobalImageHandle;
extern EFI_HANDLE PublicBootHandle; /* Freeldr itself */

/* Made to match BIOS */
PVOID DiskReadBuffer;
static PVOID DiskReadBufferRaw;
static ULONG DiskReadBufferAlignment;
static BOOLEAN DiskReadBufferFromPool;
static BOOLEAN DiskReadBufferFallbackPool = FALSE;
static UCHAR PcBiosDiskCount;

UCHAR FrldrBootDrive;
ULONG FrldrBootPartition;
SIZE_T DiskReadBufferSize;

/* UEFI-specific */
static ULONG UefiBootRootIndex = 0;
static ULONG PublicBootArcDisk = 0;
static INTERNAL_UEFI_DISK* InternalUefiDisk = NULL;
static EFI_GUID BlockIoGuid = BLOCK_IO_PROTOCOL;
static EFI_HANDLE* handles = NULL;
static ULONG HandleCount = 0;

/* FUNCTIONS *****************************************************************/

/* For disk.c!DiskError() */
PCSTR
DiskGetErrorCodeString(
    _In_ ULONG ErrorCode)
{
    return NULL;
}

static
BOOLEAN
UefiIsAlignedPointer(
    IN PVOID Pointer,
    IN ULONG Alignment)
{
    ULONG_PTR Value;

    if (Alignment <= 1)
        return TRUE;

    Value = (ULONG_PTR)Pointer;
    return ((Value & (Alignment - 1)) == 0);
}

static
BOOLEAN
UefiEnsureDiskReadBufferAligned(
    IN ULONG Alignment)
{
    ULONG RequiredAlignment = (Alignment == 0) ? 1 : Alignment;
    EFI_STATUS Status;

    if (DiskReadBuffer != NULL && DiskReadBufferAlignment >= RequiredAlignment &&
        UefiIsAlignedPointer(DiskReadBuffer, RequiredAlignment))
    {
        return TRUE;
    }

    DiskReadBufferAlignment = RequiredAlignment;

    if (DiskReadBufferRaw != NULL && DiskReadBufferFromPool)
    {
        if (DiskReadBufferFallbackPool)
        {
            MmFreeMemory(DiskReadBufferRaw);
        }
        else
        {
            GlobalSystemTable->BootServices->FreePool(DiskReadBufferRaw);
        }
        
        DiskReadBufferRaw = NULL;
        DiskReadBuffer = NULL;
        DiskReadBufferFromPool = FALSE;
        DiskReadBufferFallbackPool = FALSE;
    }

    Status = GlobalSystemTable->BootServices->AllocatePool(EfiLoaderData,
                                                           DiskReadBufferSize + RequiredAlignment,
                                                           (void**)&DiskReadBufferRaw);
    if (EFI_ERROR(Status) || DiskReadBufferRaw == NULL)
    {
        /* This can sometimes happen on Mac firmware and probably happens on other EFI 1.x devices as well. */
        WARN("Failed to allocate aligned disk read buffer using AllocatePool, trying MmAllocateMemoryWithType (buffer size = 0x%X, alignment %lu)\n",
             DiskReadBufferSize, RequiredAlignment);
        DiskReadBufferRaw = MmAllocateMemoryWithType(DiskReadBufferSize + RequiredAlignment,
                                                     LoaderFirmwareTemporary);
        if (DiskReadBufferRaw == NULL)
        {
            /* That failed too */
            ERR("Failed to allocate aligned disk read buffer (buffer size = 0x%X, alignment %lu)\n",
                DiskReadBufferSize, RequiredAlignment);
            return FALSE;
        }
        
        DiskReadBufferFallbackPool = TRUE;
    }
    
    DiskReadBufferFromPool = TRUE;

    DiskReadBuffer = (PVOID)ALIGN_UP_POINTER_BY(DiskReadBufferRaw, RequiredAlignment);
    if (!UefiIsAlignedPointer(DiskReadBuffer, RequiredAlignment))
    {
        ERR("Aligned disk read buffer is not properly aligned (align %lu)\n", RequiredAlignment);
        return FALSE;
    }

    return TRUE;
}

/**
 * @brief
 * Returns the Block I/O protocol of a drive, or NULL if it has no usable media.
 */
static
EFI_BLOCK_IO*
UefiGetDriveBlockIo(
    _In_ UCHAR DriveNumber)
{
    ULONG ArcDriveIndex = DriveNumber - FIRST_BIOS_DISK;
    EFI_BLOCK_IO* BlockIo;
    EFI_STATUS Status;

    if (DriveNumber < FIRST_BIOS_DISK || ArcDriveIndex >= PcBiosDiskCount)
    {
        ERR("Invalid drive number 0x%02X\n", DriveNumber);
        return NULL;
    }

    Status = GlobalSystemTable->BootServices->HandleProtocol(
        InternalUefiDisk[ArcDriveIndex].Handle,
        &BlockIoGuid,
        (VOID**)&BlockIo);

    if (EFI_ERROR(Status) || BlockIo == NULL)
    {
        ERR("Failed to get Block I/O protocol for drive 0x%02X\n", DriveNumber);
        return NULL;
    }

    if (!BlockIo->Media->MediaPresent)
    {
        ERR("Media not present for drive 0x%02X\n", DriveNumber);
        return NULL;
    }

    return BlockIo;
}

/* GPT Support Functions *****************************************************/

// Defined in part_gpt.c
extern BOOLEAN
DiskReadGptHeader(
    _In_ UCHAR DriveNumber,
    _Out_ PGPT_TABLE_HEADER GptHeader);

static
BOOLEAN
UefiGetBootPartitionEntry(
    _In_ UCHAR DriveNumber,
    _Out_opt_ PPARTITION_INFORMATION PartitionEntry,
    _Out_ PULONG BootPartition)
{
    ULONG PartitionNum;
    ULONG ArcDriveIndex;
    EFI_BLOCK_IO* BootBlockIo;
    EFI_STATUS Status;
    ULONG BlockSize;
    ULONGLONG BootPartitionSize;
    PARTITION_INFORMATION TempPartitionEntry;

    TRACE("UefiGetBootPartitionEntry: DriveNumber: %d\n", DriveNumber - FIRST_BIOS_DISK);

    if (DriveNumber < FIRST_BIOS_DISK)
        return FALSE;

    ArcDriveIndex = DriveNumber - FIRST_BIOS_DISK;
    if (ArcDriveIndex >= PcBiosDiskCount || handles == NULL || UefiBootRootIndex >= HandleCount)
        return FALSE;

    /* Get the boot handle's Block I/O protocol to determine partition offset/size */
    Status = GlobalSystemTable->BootServices->HandleProtocol(
        handles[UefiBootRootIndex],
        &BlockIoGuid,
        (VOID**)&BootBlockIo);

    if (EFI_ERROR(Status) || BootBlockIo == NULL)
    {
        ERR("Failed to get Block I/O protocol for boot handle\n");
        return FALSE;
    }

    /* For logical partitions, UEFI Block I/O protocol starts at block 0.
     * We need to find which partition it corresponds to by comparing sizes. */
    BootPartitionSize = BootBlockIo->Media->LastBlock + 1;

    TRACE("Boot partition: Size=%llu blocks, BlockSize=%lu\n",
          BootPartitionSize, BootBlockIo->Media->BlockSize);

    /* If boot handle is the root device itself (not a logical partition) */
    if (!BootBlockIo->Media->LogicalPartition)
    {
        TRACE("Boot handle is root device, using partition 0\n");
        *BootPartition = 0;
        if (PartitionEntry)
        {
            // RtlZeroMemory(PartitionEntry, sizeof(*PartitionEntry));
            /* Represent the whole disk */
            PartitionEntry->StartingOffset.QuadPart  = 0ULL;
            PartitionEntry->PartitionLength.QuadPart = (BootPartitionSize * BootBlockIo->Media->BlockSize);
            PartitionEntry->HiddenSectors = 0;
            PartitionEntry->PartitionNumber = *BootPartition;
            PartitionEntry->PartitionType = PARTITION_GPT; /* Mark as GPT partition */
            PartitionEntry->BootIndicator = TRUE;
            PartitionEntry->RecognizedPartition = TRUE;
            PartitionEntry->RewritePartition = FALSE;
        }
        return TRUE;
    }

    /* Boot handle is a logical partition - find matching partition entry.
     * Try to detect GPT first by reading the GPT header. */
    GPT_TABLE_HEADER GptHeader;
    BOOLEAN IsGpt = DiskReadGptHeader(DriveNumber, &GptHeader);
    if (IsGpt)
    {
        /* For GPT, iterate through GPT partition entries */
        GPT_PARTITION_ENTRY GptEntry;
        EFI_BLOCK_IO* RootBlockIo;
        ULONG EntriesPerBlock;
        EFI_STATUS Status;
        EFI_GUID UnusedGuid = EFI_PART_TYPE_UNUSED_GUID;
        EFI_GUID SystemGuid = EFI_PART_TYPE_EFI_SYSTEM_PART_GUID;

        Status = GlobalSystemTable->BootServices->HandleProtocol(
            InternalUefiDisk[ArcDriveIndex].Handle,
            &BlockIoGuid,
            (VOID**)&RootBlockIo);

        if (EFI_ERROR(Status) || RootBlockIo == NULL)
            return FALSE;

        BlockSize = RootBlockIo->Media->BlockSize;
        EntriesPerBlock = BlockSize / GptHeader.SizeOfPartitionEntry;

        /* Iterate through GPT partition entries */
        for (ULONG i = 0; i < GptHeader.NumberOfPartitionEntries; i++)
        {
            ULONGLONG EntryLba = GptHeader.PartitionEntryLba + (i / EntriesPerBlock);
            ULONG EntryOffset = (i % EntriesPerBlock) * GptHeader.SizeOfPartitionEntry;

            /* Read the block containing the partition entry */
            Status = RootBlockIo->ReadBlocks(
                RootBlockIo,
                RootBlockIo->Media->MediaId,
                EntryLba,
                BlockSize,
                DiskReadBuffer);

            if (EFI_ERROR(Status))
                continue;

            /* Extract partition entry */
            RtlCopyMemory(&GptEntry, (PUCHAR)DiskReadBuffer + EntryOffset, sizeof(GptEntry));

            /* Skip unused partitions */
            if (RtlEqualMemory(&GptEntry.PartitionTypeGuid, &UnusedGuid, sizeof(UnusedGuid)))
                continue;

            /* Calculate partition size in blocks */
            ULONGLONG PartitionSizeBlocks = GptEntry.EndingLba - GptEntry.StartingLba + 1;

            TRACE("GPT Partition %lu: StartLba=%llu, EndLba=%llu, SizeBlocks=%llu\n",
                  i + 1, GptEntry.StartingLba, GptEntry.EndingLba, PartitionSizeBlocks);

            /* Match partition by size (within 1 block tolerance for rounding) */
            if (PartitionSizeBlocks == BootPartitionSize ||
                (PartitionSizeBlocks > 0 &&
                 (PartitionSizeBlocks - 1 <= BootPartitionSize && 
                  BootPartitionSize <= PartitionSizeBlocks + 1)))
            {
                TRACE("Found matching GPT partition %lu: Size matches (%llu blocks)\n",
                      i + 1, BootPartitionSize);

                *BootPartition = i + 1; /* GPT partitions are 1-indexed */

                /* Convert GPT entry to standard-style entry */
                if (PartitionEntry)
                {
                    PartitionEntry->StartingOffset.QuadPart  = (GptEntry.StartingLba * BlockSize);
                    PartitionEntry->PartitionLength.QuadPart = ((ULONGLONG)PartitionSizeBlocks * BlockSize);
                    PartitionEntry->HiddenSectors = 0;
                    PartitionEntry->PartitionNumber = *BootPartition;
                    PartitionEntry->PartitionType = PARTITION_GPT; /* Mark as GPT partition */
                    PartitionEntry->BootIndicator = RtlEqualMemory(&GptEntry.PartitionTypeGuid, &SystemGuid, sizeof(SystemGuid));
                    PartitionEntry->RecognizedPartition = TRUE;
                    PartitionEntry->RewritePartition = FALSE;
                }
                return TRUE;
            }
        }
    }
    else
    {
        /* MBR partition matching */

        BlockSize = BootBlockIo->Media->BlockSize;

        PartitionNum = FIRST_PARTITION;
        while (DiskGetPartitionEntry(DriveNumber, BlockSize, PartitionNum, &TempPartitionEntry))
        {
            /* Convert partition size to UEFI blocks */
            ULONGLONG PartitionSizeBlocks = TempPartitionEntry.PartitionLength.QuadPart / BlockSize;
            ULONGLONG StartingLba = TempPartitionEntry.StartingOffset.QuadPart / BlockSize;
            ULONGLONG EndingLba = StartingLba + PartitionSizeBlocks - 1;

            TRACE("Partition %lu: StartLba=%llu, EndLba=%llu, SizeBlocks=%llu\n",
                  PartitionNum, StartingLba, EndingLba, PartitionSizeBlocks);

            /* Match partition by size (within 1 block tolerance for rounding) */
            if (PartitionSizeBlocks == BootPartitionSize ||
                (PartitionSizeBlocks > 0 &&
                 (PartitionSizeBlocks - 1 <= BootPartitionSize && 
                  BootPartitionSize <= PartitionSizeBlocks + 1)))
            {
                TRACE("Found matching partition %lu: Size matches (%llu blocks)\n",
                      PartitionNum, BootPartitionSize);

                *BootPartition = PartitionNum;
                if (PartitionEntry)
                    RtlCopyMemory(PartitionEntry, &TempPartitionEntry, sizeof(*PartitionEntry));
                return TRUE;
            }

            PartitionNum++;
        }
    }

    /* If we couldn't find a match, check if it's a CD-ROM (special case) */
    if (BootBlockIo->Media->RemovableMedia && BootBlockIo->Media->BlockSize == 2048)
    {
        TRACE("Boot device is CD-ROM, using partition 0xFF\n");
        *BootPartition = 0xFF;
        if (PartitionEntry)
        {
            // RtlZeroMemory(PartitionEntry, sizeof(*PartitionEntry));
            /* Represent the whole disk */
            PartitionEntry->StartingOffset.QuadPart  = 0ULL;
            PartitionEntry->PartitionLength.QuadPart = (BootPartitionSize * BootBlockIo->Media->BlockSize);
            PartitionEntry->HiddenSectors = 0;
            PartitionEntry->PartitionNumber = *BootPartition;
            PartitionEntry->PartitionType = PARTITION_GPT; /* Mark as GPT partition */
            PartitionEntry->BootIndicator = TRUE;
            PartitionEntry->RecognizedPartition = TRUE;
            PartitionEntry->RewritePartition = FALSE;
        }
        return TRUE;
    }

    /* Fallback: if we can't determine, use partition 1 */
    ERR("Could not determine boot partition, using partition 1 as fallback\n");
    PartitionNum = FIRST_PARTITION;
    if (DiskGetPartitionEntry(DriveNumber, BootBlockIo->Media->BlockSize,
                              PartitionNum, &TempPartitionEntry))
    {
        *BootPartition = PartitionNum;
        if (PartitionEntry)
            RtlCopyMemory(PartitionEntry, &TempPartitionEntry, sizeof(*PartitionEntry));
        return TRUE;
    }

    return FALSE;
}

static
ARC_STATUS
UefiDiskClose(ULONG FileId)
{
    DISKCONTEXT* Context = FsGetDeviceSpecific(FileId);
    FrLdrTempFree(Context, TAG_HW_DISK_CONTEXT);
    return ESUCCESS;
}

static
ARC_STATUS
UefiDiskGetFileInformation(ULONG FileId, FILEINFORMATION *Information)
{
    DISKCONTEXT* Context = FsGetDeviceSpecific(FileId);
    RtlZeroMemory(Information, sizeof(*Information));

    /*
     * The ARC specification mentions that for partitions, StartingAddress and
     * EndingAddress are the start and end positions of the partition in terms
     * of byte offsets from the start of the disk.
     * CurrentAddress is the current offset into (i.e. relative to) the partition.
     */
    Information->StartingAddress.QuadPart = Context->SectorOffset * Context->SectorSize;
    Information->EndingAddress.QuadPart   = (Context->SectorOffset + Context->SectorCount) * Context->SectorSize;
    Information->CurrentAddress.QuadPart  = Context->Position;

    Information->Type = DiskPeripheral; /* No floppy for you for now... */

    return ESUCCESS;
}

static
ARC_STATUS
UefiDiskOpen(CHAR *Path, OPENMODE OpenMode, ULONG *FileId)
{
    DISKCONTEXT* Context;
    UCHAR DriveNumber;
    ULONG DrivePartition, SectorSize;
    ULONGLONG SectorOffset;
    ULONGLONG SectorCount;
    EFI_BLOCK_IO* BlockIo;

    TRACE("UefiDiskOpen: File ID: %p, Path: %s\n", FileId, Path);

    if (DiskReadBufferSize == 0)
    {
        ERR("DiskOpen(): DiskReadBufferSize is 0, something is wrong.\n");
        ASSERT(FALSE);
        return ENOMEM;
    }

    if (!DissectArcPath(Path, NULL, &DriveNumber, &DrivePartition))
        return EINVAL;

    TRACE("Opening disk: DriveNumber: %d, DrivePartition: %d\n", DriveNumber, DrivePartition);

    BlockIo = UefiGetDriveBlockIo(DriveNumber);
    if (!BlockIo)
        return ENXIO;

#if 0
    GEOMETRY Geometry;
    if (!MachDiskGetDriveGeometry(DriveNumber, &Geometry))
        return EIO;
#endif
    SectorSize = BlockIo->Media->BlockSize;

    if (DrivePartition != 0xff && DrivePartition != 0)
    {
        PARTITION_INFORMATION PartitionEntry;
        if (!DiskGetPartitionEntry(DriveNumber, SectorSize, DrivePartition, &PartitionEntry))
            return EIO;

        SectorOffset = PartitionEntry.StartingOffset.QuadPart / SectorSize;
        SectorCount = PartitionEntry.PartitionLength.QuadPart / SectorSize;
    }
    else
    {
        SectorOffset = 0;
        SectorCount = BlockIo->Media->LastBlock + 1; // Geometry.Sectors;
    }

    Context = FrLdrTempAlloc(sizeof(DISKCONTEXT), TAG_HW_DISK_CONTEXT);
    if (!Context)
        return ENOMEM;

    Context->DriveNumber = DriveNumber;
    Context->SectorSize = SectorSize;
    Context->SectorOffset = SectorOffset;
    Context->SectorCount = SectorCount;
    Context->Position = 0;
    FsSetDeviceSpecific(*FileId, Context);

    return ESUCCESS;
}

static
ARC_STATUS
UefiDiskRead(ULONG FileId, VOID *Buffer, ULONG N, ULONG *Count)
{
    DISKCONTEXT* Context = FsGetDeviceSpecific(FileId);
    UCHAR* Ptr = (UCHAR*)Buffer;
    ULONG Length, MaxSectors, ReadSectors, InSector;
    ULONGLONG Lba;
    BOOLEAN ret;
    EFI_BLOCK_IO* BlockIo;
    EFI_STATUS Status;

    ASSERT(DiskReadBufferSize > 0);

    MaxSectors = DiskReadBufferSize / Context->SectorSize;

    // If MaxSectors is 0, this will lead to infinite loop.
    // In release builds assertions are disabled, however we also have sanity checks in DiskOpen()
    ASSERT(MaxSectors > 0);

    if (MaxSectors == 0)
    {
        ERR("MaxSectors is 0, cannot read\n");
        *Count = 0;
        return EIO;
    }

    BlockIo = UefiGetDriveBlockIo(Context->DriveNumber);
    if (!BlockIo)
    {
        *Count = 0;
        return EIO;
    }

    if (!UefiEnsureDiskReadBufferAligned(BlockIo->Media->IoAlign))
    {
        ERR("Failed to align disk read buffer\n");
        *Count = 0;
        return EIO;
    }

    ret = TRUE;

    /* File systems may use a smaller sector than the media, so reads are byte granular */
    while (N)
    {
        Lba = Context->SectorOffset + (Context->Position / Context->SectorSize);
        InSector = (ULONG)(Context->Position % Context->SectorSize);
        ReadSectors = (ULONG)min(((ULONGLONG)InSector + N + Context->SectorSize - 1) / Context->SectorSize,
                                 MaxSectors);

        Status = BlockIo->ReadBlocks(
            BlockIo,
            BlockIo->Media->MediaId,
            Lba,
            ReadSectors * Context->SectorSize,
            DiskReadBuffer);

        if (EFI_ERROR(Status))
        {
            ERR("ReadBlocks failed: Status = 0x%lx\n", (ULONG)Status);
            ret = FALSE;
            break;
        }

        Length = min(ReadSectors * Context->SectorSize - InSector, N);
        RtlCopyMemory(Ptr, (PUCHAR)DiskReadBuffer + InSector, Length);

        Ptr += Length;
        N -= Length;
        Context->Position += Length;
    }

    *Count = (ULONG)((ULONG_PTR)Ptr - (ULONG_PTR)Buffer);

    return (ret ? ESUCCESS : EIO);
}

static
ARC_STATUS
UefiDiskSeek(ULONG FileId, LARGE_INTEGER *Position, SEEKMODE SeekMode)
{
    DISKCONTEXT* Context = FsGetDeviceSpecific(FileId);
    LARGE_INTEGER NewPosition = *Position;

    switch (SeekMode)
    {
        case SeekAbsolute:
            break;
        case SeekRelative:
            NewPosition.QuadPart += Context->Position;
            break;
        default:
            ASSERT(FALSE);
            return EINVAL;
    }

    /* HACK: CDROMs may have a SectorCount of 0 */
    if (Context->SectorCount != 0 &&
        (ULONGLONG)NewPosition.QuadPart >= Context->SectorCount * Context->SectorSize)
        return EINVAL;

    Context->Position = NewPosition.QuadPart;
    return ESUCCESS;
}

static const DEVVTBL UefiDiskVtbl =
{
    UefiDiskClose,
    UefiDiskGetFileInformation,
    UefiDiskOpen,
    UefiDiskRead,
    UefiDiskSeek,
};

static VOID
GetHarddiskInformation(
    _In_ UCHAR DriveNumber)
{
    static const CHAR Hex[] = "0123456789abcdef";

    ARC_STATUS Status;
    ULONG Checksum, Signature;
    BOOLEAN ValidPartitionTable;
    ULONG ArcDriveIndex;
    PCHAR Identifier;
    CHAR DiskName[64];

    ASSERT(InternalUefiDisk);

    ArcDriveIndex = DriveNumber - FIRST_BIOS_DISK;
    Identifier = InternalUefiDisk[ArcDriveIndex].DiskIdentifier;

    RtlStringCbPrintfA(DiskName, sizeof(DiskName),
                       "multi(0)disk(0)rdisk(%u)",
                       ArcDriveIndex);

    DiskReportError(FALSE);
    Status = DiskInitialize(DriveNumber, DiskName, DiskPeripheral, &UefiDiskVtbl,
                            &Checksum, &Signature, &ValidPartitionTable);
    DiskReportError(TRUE);

    if (Status != ESUCCESS)
    {
        /* The disk failed to be initialized, use a default identifier */
        RtlStringCbPrintfA(Identifier, 20, "BIOSDISK%u", ArcDriveIndex + 1);
        return;
    }

    /* Convert checksum and signature to identifier string */
    Identifier[0] = Hex[(Checksum >> 28) & 0x0F];
    Identifier[1] = Hex[(Checksum >> 24) & 0x0F];
    Identifier[2] = Hex[(Checksum >> 20) & 0x0F];
    Identifier[3] = Hex[(Checksum >> 16) & 0x0F];
    Identifier[4] = Hex[(Checksum >> 12) & 0x0F];
    Identifier[5] = Hex[(Checksum >> 8) & 0x0F];
    Identifier[6] = Hex[(Checksum >> 4) & 0x0F];
    Identifier[7] = Hex[Checksum & 0x0F];
    Identifier[8] = '-';
    Identifier[9] = Hex[(Signature >> 28) & 0x0F];
    Identifier[10] = Hex[(Signature >> 24) & 0x0F];
    Identifier[11] = Hex[(Signature >> 20) & 0x0F];
    Identifier[12] = Hex[(Signature >> 16) & 0x0F];
    Identifier[13] = Hex[(Signature >> 12) & 0x0F];
    Identifier[14] = Hex[(Signature >> 8) & 0x0F];
    Identifier[15] = Hex[(Signature >> 4) & 0x0F];
    Identifier[16] = Hex[Signature & 0x0F];
    Identifier[17] = '-';
    Identifier[18] = (ValidPartitionTable ? 'A' : 'X');
    Identifier[19] = ANSI_NULL;
    TRACE("Identifier: %s\n", Identifier);
}

/**
 * @brief
 * Checks that Child is a partition or an El Torito image directly below Parent.
 */
static
BOOLEAN
UefiIsPartitionOfDevice(
    _In_ EFI_DEVICE_PATH_PROTOCOL *Parent,
    _In_ EFI_DEVICE_PATH_PROTOCOL *Child)
{
    ULONG Length;

    while (!IsDevicePathEnd(Parent))
    {
        if (IsDevicePathEnd(Child))
            return FALSE;

        Length = DevicePathNodeLength(Parent);
        if (Length < sizeof(EFI_DEVICE_PATH_PROTOCOL) ||
            DevicePathNodeLength(Child) != Length ||
            !RtlEqualMemory(Parent, Child, Length))
        {
            return FALSE;
        }

        Parent = NextDevicePathNode(Parent);
        Child = NextDevicePathNode(Child);
    }

    return (DevicePathType(Child) == MEDIA_DEVICE_PATH &&
            (DevicePathSubType(Child) == MEDIA_HARDDRIVE_DP ||
             DevicePathSubType(Child) == MEDIA_CDROM_DP));
}

/**
 * @brief
 * Returns the device path of a handle, or NULL if it has none.
 */
static
EFI_DEVICE_PATH_PROTOCOL*
UefiGetDevicePath(
    _In_ EFI_HANDLE Handle)
{
    EFI_GUID DevicePathGuid = EFI_DEVICE_PATH_PROTOCOL_GUID;
    EFI_DEVICE_PATH_PROTOCOL *DevicePath;
    EFI_STATUS Status;

    Status = GlobalSystemTable->BootServices->HandleProtocol(Handle,
                                                             &DevicePathGuid,
                                                             (VOID**)&DevicePath);
    return (EFI_ERROR(Status) ? NULL : DevicePath);
}

/**
 * @brief
 * Returns the size of the integers that make up the address in a device path node.
 */
static
ULONG
UefiGetNodeFieldSize(
    _In_ EFI_DEVICE_PATH_PROTOCOL *Node)
{
    switch (DevicePathType(Node))
    {
        case ACPI_DEVICE_PATH:
            return sizeof(UINT32);

        case HARDWARE_DEVICE_PATH:
            /* Read as one integer, the device number outranks the function */
            if (DevicePathSubType(Node) == HW_PCI_DP)
                return sizeof(UINT16);
            break;

        case MESSAGING_DEVICE_PATH:
            if (DevicePathSubType(Node) == MSG_SCSI_DP ||
                DevicePathSubType(Node) == MSG_SATA_DP)
            {
                return sizeof(UINT16);
            }
            break;
    }

    return sizeof(UINT8);
}

/**
 * @brief
 * Orders two device paths by hardware location.
 *
 * @return
 * Negative if Path1 comes first, positive if Path2 does, zero if they are equal.
 */
static
LONG
UefiCompareDevicePaths(
    _In_opt_ EFI_DEVICE_PATH_PROTOCOL *Path1,
    _In_opt_ EFI_DEVICE_PATH_PROTOCOL *Path2)
{
    ULONG Length1, Length2, FieldSize, Offset, i;
    PUCHAR Node1, Node2;

    /* Disks without a path go last */
    if (!Path1 || !Path2)
        return (Path1 ? -1 : (Path2 ? 1 : 0));

    while (!IsDevicePathEnd(Path1) && !IsDevicePathEnd(Path2))
    {
        if (DevicePathType(Path1) != DevicePathType(Path2))
            return (LONG)DevicePathType(Path1) - (LONG)DevicePathType(Path2);
        if (DevicePathSubType(Path1) != DevicePathSubType(Path2))
            return (LONG)DevicePathSubType(Path1) - (LONG)DevicePathSubType(Path2);

        Length1 = (ULONG)DevicePathNodeLength(Path1);
        Length2 = (ULONG)DevicePathNodeLength(Path2);
        if (Length1 != Length2)
            return (LONG)Length1 - (LONG)Length2;
        if (Length1 < sizeof(*Path1))
            return 0; /* Malformed path */

        Node1 = (PUCHAR)Path1;
        Node2 = (PUCHAR)Path2;
        FieldSize = UefiGetNodeFieldSize(Path1);
        for (Offset = sizeof(*Path1); Offset < Length1; Offset += FieldSize)
        {
            /* The fields are little endian, start from the high byte */
            for (i = min(FieldSize, Length1 - Offset); i > 0; i--)
            {
                if (Node1[Offset + i - 1] != Node2[Offset + i - 1])
                    return (LONG)Node1[Offset + i - 1] - (LONG)Node2[Offset + i - 1];
            }
        }

        Path1 = NextDevicePathNode(Path1);
        Path2 = NextDevicePathNode(Path2);
    }

    /* A parent goes before its children */
    return (LONG)IsDevicePathEnd(Path2) - (LONG)IsDevicePathEnd(Path1);
}

/**
 * @brief
 * Tells whether Disk1 gets a lower ARC number than Disk2.
 */
static
BOOLEAN
UefiIsDiskBefore(
    _In_ PINTERNAL_UEFI_DISK Disk1,
    _In_ PINTERNAL_UEFI_DISK Disk2)
{
    if (Disk1->DiskClass != Disk2->DiskClass)
        return (Disk1->DiskClass < Disk2->DiskClass);

    return (UefiCompareDevicePaths(Disk1->DevicePath, Disk2->DevicePath) < 0);
}

/**
 * @brief
 * Finds the ARC disk we booted from, or that holds the boot partition.
 */
static
BOOLEAN
UefiFindBootDisk(
    _In_ ULONG DiskCount,
    _Out_ PULONG ArcDriveIndex)
{
    EFI_DEVICE_PATH_PROTOCOL *BootPath, *DiskPath;
    ULONG i;

    BootPath = UefiGetDevicePath(handles[UefiBootRootIndex]);

    for (i = 0; i < DiskCount; i++)
    {
        if (InternalUefiDisk[i].Handle == PublicBootHandle)
        {
            *ArcDriveIndex = i;
            return TRUE;
        }

        DiskPath = InternalUefiDisk[i].DevicePath;
        if (!BootPath || !DiskPath)
            continue;

        if (UefiIsPartitionOfDevice(DiskPath, BootPath))
        {
            *ArcDriveIndex = i;
            return TRUE;
        }
    }

    return FALSE;
}

static
ULONG
UefiGetDiskLoadFlags(
    _In_ EFI_HANDLE Handle);

/**
 * @brief
 * Tells whether a PCI device is a storage, USB or SD host controller.
 */
static
BOOLEAN
UefiIsDiskController(
    _In_ EFI_PCI_IO_PROTOCOL *PciIo)
{
    UCHAR ClassCode[3]; /* ProgIf, SubClass, BaseClass */
    EFI_STATUS Status;

    Status = PciIo->Pci.Read(PciIo,
                             EfiPciIoWidthUint8,
                             FIELD_OFFSET(PCI_COMMON_CONFIG, ProgIf),
                             sizeof(ClassCode),
                             ClassCode);
    if (EFI_ERROR(Status))
        return FALSE;

    switch (ClassCode[2])
    {
        case PCI_CLASS_MASS_STORAGE_CTLR:
            return TRUE;

        case PCI_CLASS_SERIAL_BUS_CTLR:
            return (ClassCode[1] == PCI_SUBCLASS_SB_USB);

        case PCI_CLASS_BASE_SYSTEM_DEV:
            return (ClassCode[1] == PCI_SUBCLASS_SYS_SDIO_CTRL);
    }

    return FALSE;
}

/**
 * @brief
 * Starts the firmware drivers of all the disk controllers. The firmware may have
 * only started the one it booted from, which would hide the other disks.
 */
VOID
UefiConnectDiskControllers(VOID)
{
    EFI_GUID PciIoGuid = EFI_PCI_IO_PROTOCOL_GUID;
    EFI_BOOT_SERVICES *BootServices = GlobalSystemTable->BootServices;
    EFI_PCI_IO_PROTOCOL *PciIo;
    EFI_HANDLE *PciHandles;
    UINTN Count, i;
    EFI_STATUS Status;

    Status = BootServices->LocateHandleBuffer(ByProtocol, &PciIoGuid, NULL, &Count, &PciHandles);
    if (EFI_ERROR(Status))
        return;

    for (i = 0; i < Count; i++)
    {
        Status = BootServices->HandleProtocol(PciHandles[i], &PciIoGuid, (VOID**)&PciIo);
        if (!EFI_ERROR(Status) && UefiIsDiskController(PciIo))
            BootServices->ConnectController(PciHandles[i], NULL, NULL, TRUE);
    }

    BootServices->FreePool(PciHandles);
}

static
VOID
UefiSetupBlockDevices(VOID)
{
    ULONG BlockDeviceIndex;
    ULONG SystemHandleCount;
    EFI_STATUS Status;
    ULONG i, Slot;
    ULONG IoAlign = 1;
    INTERNAL_UEFI_DISK NewDisk;
    PINTERNAL_UEFI_DISK Disk;
    UINTN HandleSize = 0;
    EFI_BLOCK_IO* BlockIo;

    PcBiosDiskCount = 0;
    UefiBootRootIndex = 0;
    PublicBootArcDisk = 0;

    /* Step 1: Get the size needed for handles buffer - no matter how it fails we're good */
    Status = GlobalSystemTable->BootServices->LocateHandle(
        ByProtocol,
        &BlockIoGuid,
        NULL,
        &HandleSize,
        NULL);

    if (HandleSize == 0)
    {
        ERR("Failed to get handle buffer size: Status = 0x%lx\n", (ULONG)Status);
        return;
    }

    SystemHandleCount = HandleSize / sizeof(EFI_HANDLE);
    if (SystemHandleCount == 0)
    {
        ERR("No block devices found\n");
        return;
    }

    /* Step 2: Allocate buffer for handles */
    handles = MmAllocateMemoryWithType(HandleSize, LoaderFirmwareTemporary);
    if (handles == NULL)
    {
        ERR("Failed to allocate memory for handles\n");
        return;
    }

    /* Step 3: Get actual handles */
    Status = GlobalSystemTable->BootServices->LocateHandle(
        ByProtocol,
        &BlockIoGuid,
        NULL,
        &HandleSize,
        handles);

    if (EFI_ERROR(Status))
    {
        ERR("Failed to locate block device handles: Status = 0x%lx\n", (ULONG)Status);
        return;
    }

    SystemHandleCount = HandleSize / sizeof(*handles);
    HandleCount = SystemHandleCount;

    /* Step 4: Allocate internal disk structure */
    InternalUefiDisk = MmAllocateMemoryWithType(
        sizeof(*InternalUefiDisk) * SystemHandleCount,
        LoaderFirmwareTemporary);

    if (InternalUefiDisk == NULL)
    {
        ERR("Failed to allocate memory for internal disk structure\n");
        return;
    }

    RtlZeroMemory(InternalUefiDisk, sizeof(*InternalUefiDisk) * SystemHandleCount);

    /* Step 5: Find boot handle and determine if it's a root device or partition */
    UefiBootRootIndex = 0;
    for (i = 0; i < SystemHandleCount; i++)
    {
        if (handles[i] == PublicBootHandle)
        {
            UefiBootRootIndex = i;
            TRACE("Found boot handle at index %lu\n", i);

            /* Check if boot handle is a root device or partition */
            Status = GlobalSystemTable->BootServices->HandleProtocol(
                handles[i],
                &BlockIoGuid,
                (VOID**)&BlockIo);

            if (!EFI_ERROR(Status) && BlockIo && BlockIo->Media)
            {
                TRACE("Boot handle: LogicalPartition=%s, RemovableMedia=%s, BlockSize=%lu\n",
                    BlockIo->Media->LogicalPartition ? "TRUE" : "FALSE",
                    BlockIo->Media->RemovableMedia ? "TRUE" : "FALSE",
                    BlockIo->Media->BlockSize);
            }
            break;
        }
    }

    /* The firmware handle order can change on each boot, so sort by class and location */
    BlockDeviceIndex = 0;
    for (i = 0; i < SystemHandleCount; i++)
    {
        Status = GlobalSystemTable->BootServices->HandleProtocol(
            handles[i],
            &BlockIoGuid,
            (VOID**)&BlockIo);

        if (EFI_ERROR(Status))
        {
            TRACE("HandleProtocol failed for handle %lu: Status = 0x%lx\n", i, (ULONG)Status);
            continue;
        }

        if (!BlockIo || !BlockIo->Media)
        {
            TRACE("BlockIo is NULL for handle %lu\n", i);
            continue;
        }

        if (!BlockIo->Media->MediaPresent)
        {
            TRACE("Media not present for handle %lu\n", i);
            continue;
        }

        if (BlockIo->Media->BlockSize == 0)
        {
            TRACE("Invalid block size (0) for handle %lu\n", i);
            continue;
        }

        /* Filter out devices with unusually large block sizes (flash devices) */
        if (BlockIo->Media->BlockSize > MAX_SUPPORTED_BLOCK_SIZE)
        {
            TRACE("Block size too large (%lu) for handle %lu, skipping\n",
                BlockIo->Media->BlockSize, i);
            continue;
        }

        /* Logical partitions are handled separately by partition scanning */
        if (BlockIo->Media->LogicalPartition)
        {
            /* If boot handle is a logical partition, we need to find its parent root device */
            /* For now, we'll handle this after enumeration by matching handles */
            TRACE("Skipping logical partition handle %lu\n", i);
            continue;
        }

        RtlZeroMemory(&NewDisk, sizeof(NewDisk));
        NewDisk.Handle = handles[i];
        NewDisk.UefiHandleIndex = i;
        NewDisk.DevicePath = UefiGetDevicePath(handles[i]);
        NewDisk.IoAlign = BlockIo->Media->IoAlign;

        /* A USB device may report fixed media. */
        if (BlockIo->Media->RemovableMedia && BlockIo->Media->BlockSize == 2048)
            NewDisk.DiskClass = UefiOpticalDisk;
        else if (BlockIo->Media->RemovableMedia ||
                 (UefiGetDiskLoadFlags(handles[i]) & CM_SERVICE_USB_DISK_BOOT_LOAD))
            NewDisk.DiskClass = UefiExternalDisk;
        else
            NewDisk.DiskClass = UefiFixedDisk;

        Slot = BlockDeviceIndex;
        while (Slot && UefiIsDiskBefore(&NewDisk, &InternalUefiDisk[Slot - 1]))
        {
            InternalUefiDisk[Slot] = InternalUefiDisk[Slot - 1];
            Slot -= 1;
        }

        InternalUefiDisk[Slot] = NewDisk;
        IoAlign = max(IoAlign, NewDisk.IoAlign);
        BlockDeviceIndex++;
    }

    if (BlockDeviceIndex > MAX_UEFI_DISKS)
    {
        ERR("Too many UEFI disks (%lu), using the first %lu\n", BlockDeviceIndex, MAX_UEFI_DISKS);

        /* Never drop the boot disk */
        if (UefiFindBootDisk(BlockDeviceIndex, &i) && i >= MAX_UEFI_DISKS)
            InternalUefiDisk[MAX_UEFI_DISKS - 1] = InternalUefiDisk[i];

        BlockDeviceIndex = MAX_UEFI_DISKS;
    }

    /* Use one buffer that suits every disk, so it never moves during a read */
    if (!UefiEnsureDiskReadBufferAligned(IoAlign))
    {
        ERR("Failed to align disk read buffer\n");
        return;
    }

    /* Register ARC paths only after each disk has its final number. */
    PcBiosDiskCount = (UCHAR)BlockDeviceIndex;
    for (i = 0; i < BlockDeviceIndex; i++)
    {
        Disk = &InternalUefiDisk[i];
        if (Disk->Handle == PublicBootHandle)
            PublicBootArcDisk = i;

        TRACE("ARC disk %lu: UEFI handle %lu, class %u\n", i, Disk->UefiHandleIndex, Disk->DiskClass);
        GetHarddiskInformation((UCHAR)(i + FIRST_BIOS_DISK));
    }

    /* Step 7: If boot handle was a logical partition, find its parent root device */
    if (UefiBootRootIndex < HandleCount)
    {
        Status = GlobalSystemTable->BootServices->HandleProtocol(
            handles[UefiBootRootIndex],
            &BlockIoGuid,
            (VOID**)&BlockIo);

        if (!EFI_ERROR(Status) && BlockIo && BlockIo->Media && BlockIo->Media->LogicalPartition)
        {
            TRACE("Boot handle is a logical partition, searching for parent root device\n");
            TRACE("Boot partition: BlockSize=%lu, RemovableMedia=%s\n",
                BlockIo->Media->BlockSize,
                BlockIo->Media->RemovableMedia ? "TRUE" : "FALSE");

            /* Find the root device that matches the boot partition's characteristics */
            /* For CD-ROMs: match BlockSize=2048 and RemovableMedia=TRUE */
            /* For hard disks: match BlockSize and find the root device before this partition */
            BOOLEAN FoundBootDevice = FALSE;

            /* Disks with several LUNs share a block size, so match the device path first */
            if (UefiFindBootDisk(BlockDeviceIndex, &i))
            {
                PublicBootArcDisk = i;
                FoundBootDevice = TRUE;
                TRACE("Boot partition is on ARC drive index %lu by device path\n", i);
            }
            else
            {
                for (i = 0; i < BlockDeviceIndex; i++)
                {
                    EFI_BLOCK_IO* RootBlockIo;
                    Disk = &InternalUefiDisk[i];
                    Status = GlobalSystemTable->BootServices->HandleProtocol(
                        Disk->Handle,
                        &BlockIoGuid,
                        (VOID**)&RootBlockIo);

                    if (EFI_ERROR(Status) || !RootBlockIo || !RootBlockIo->Media)
                        continue;

                    /* For CD-ROM: match BlockSize=2048 and RemovableMedia */
                    if (BlockIo->Media->BlockSize == 2048 && BlockIo->Media->RemovableMedia)
                    {
                        if (RootBlockIo->Media->BlockSize == 2048 && 
                            RootBlockIo->Media->RemovableMedia &&
                            !RootBlockIo->Media->LogicalPartition)
                        {
                            PublicBootArcDisk = i;
                            FoundBootDevice = TRUE;
                            TRACE("Found CD-ROM boot device at ARC drive index %lu\n", i);
                            break;
                        }
                    }
                    /* Use the closest preceding firmware handle, regardless of ARC order. */
                    else if (RootBlockIo->Media->BlockSize == BlockIo->Media->BlockSize &&
                             Disk->UefiHandleIndex < UefiBootRootIndex &&
                             (!FoundBootDevice ||
                              Disk->UefiHandleIndex > InternalUefiDisk[PublicBootArcDisk].UefiHandleIndex))
                    {
                        PublicBootArcDisk = i;
                        FoundBootDevice = TRUE;
                    }
                }
            }

            if (!FoundBootDevice && PcBiosDiskCount > 0)
            {
                PublicBootArcDisk = 0;
                TRACE("Could not determine boot device, assuming first drive\n");
            }
        }
    }

    TRACE("Found %lu root block devices\n", PcBiosDiskCount);
}

static
BOOLEAN
UefiSetBootpath(VOID)
{
    EFI_BLOCK_IO* BootBlockIo = NULL;
    EFI_STATUS Status;
    ULONG ArcDriveIndex;

    TRACE("UefiSetBootpath: Setting up boot path\n");

    if (UefiBootRootIndex >= HandleCount || handles == NULL)
    {
        ERR("Invalid boot root index\n");
        return FALSE;
    }

    ArcDriveIndex = PublicBootArcDisk;
    if (ArcDriveIndex >= PcBiosDiskCount || InternalUefiDisk == NULL)
    {
        ERR("Invalid boot arc disk index\n");
        return FALSE;
    }

    Status = GlobalSystemTable->BootServices->HandleProtocol(
        handles[UefiBootRootIndex],
        &BlockIoGuid,
        (VOID**)&BootBlockIo);

    if (EFI_ERROR(Status) || BootBlockIo == NULL)
    {
        ERR("Failed to get Block I/O protocol for boot handle\n");
        return FALSE;
    }

    FrldrBootDrive = (FIRST_BIOS_DISK + ArcDriveIndex);

    /* Check if booting from CD-ROM by checking the boot handle properties.
     * CD-ROMs have BlockSize=2048 and RemovableMedia=TRUE. */
    if (BootBlockIo->Media->RemovableMedia == TRUE && BootBlockIo->Media->BlockSize == 2048)
    {
        /* Boot Partition 0xFF is the magic value that indicates booting from CD-ROM */
        FrldrBootPartition = 0xFF;
        RtlStringCbPrintfA(FrLdrBootPath, sizeof(FrLdrBootPath),
                           "multi(0)disk(0)cdrom(%u)", ArcDriveIndex);
        TRACE("Boot path set to CD-ROM: %s\n", FrLdrBootPath);
    }
    else
    {
        ULONG BootPartition;

        /* This is a hard disk */
        /* If boot handle is a logical partition, we need to determine which partition number */
        if (BootBlockIo->Media->LogicalPartition)
        {
            EFI_GUID DevicePathGuid = EFI_DEVICE_PATH_PROTOCOL_GUID;
            EFI_DEVICE_PATH_PROTOCOL *DevicePath = NULL;
            EFI_DEVICE_PATH_PROTOCOL *Node;
            HARDDRIVE_DEVICE_PATH *HdNode;

            BootPartition = FIRST_PARTITION; /* Fallback if the walk below fails */

            Status = GlobalSystemTable->BootServices->HandleProtocol(
                handles[UefiBootRootIndex],
                &DevicePathGuid,
                (VOID**)&DevicePath);

            if (!EFI_ERROR(Status) && (DevicePath != NULL))
            {
                /* Walk the device path looking for the Hard Drive node */
                for (Node = DevicePath; !IsDevicePathEnd(Node); Node = NextDevicePathNode(Node))
                {
                    if (DevicePathNodeLength(Node) < sizeof(EFI_DEVICE_PATH_PROTOCOL))
                        break; /* Malformed path */

                    if ((DevicePathType(Node) == MEDIA_DEVICE_PATH) &&
                        (DevicePathSubType(Node) == MEDIA_HARDDRIVE_DP))
                    {
                        HdNode = (HARDDRIVE_DEVICE_PATH*)Node;
                        BootPartition = HdNode->PartitionNumber;
                        TRACE("Found partition number %lu from device path\n", BootPartition);
                        break;
                    }
                }
            }

            TRACE("Boot handle is a logical partition, using partition %lu\n", BootPartition);
        }
        else
        {
            /* Boot handle is the root device itself */
            if (!UefiGetBootPartitionEntry(FrldrBootDrive, NULL, &BootPartition))
            {
                ERR("Failed to get boot partition entry\n");
                return FALSE;
            }
        }

        FrldrBootPartition = BootPartition;
        RtlStringCbPrintfA(FrLdrBootPath, sizeof(FrLdrBootPath),
                           "multi(0)disk(0)rdisk(%u)partition(%lu)",
                           ArcDriveIndex, BootPartition);
        TRACE("Boot path set to hard disk: %s\n", FrLdrBootPath);
    }

    return TRUE;
}

/**
 * @brief
 * Returns the boot driver flags for a disk or partition's device path.
 **/
static
ULONG
UefiGetDiskLoadFlags(
    _In_ EFI_HANDLE Handle)
{
    EFI_GUID DevicePathGuid = EFI_DEVICE_PATH_PROTOCOL_GUID;
    EFI_DEVICE_PATH_PROTOCOL *Node;
    EFI_STATUS Status;

    Status = GlobalSystemTable->BootServices->HandleProtocol(Handle,
                                                             &DevicePathGuid,
                                                             (VOID**)&Node);
    if (EFI_ERROR(Status) || !Node)
        return 0;

    for (; !IsDevicePathEnd(Node); Node = NextDevicePathNode(Node))
    {
        if (DevicePathNodeLength(Node) < sizeof(*Node))
            break;

        if (DevicePathType(Node) != MESSAGING_DEVICE_PATH)
            continue;

        switch (DevicePathSubType(Node))
        {
            case MSG_USB_DP:
            case MSG_USB_CLASS_DP:
            case MSG_USB_WWID_DP:
                return (CM_SERVICE_USB_DISK_BOOT_LOAD | CM_SERVICE_USB3_DISK_BOOT_LOAD);

            case MSG_SD_DP:
                return CM_SERVICE_SD_DISK_BOOT_LOAD;
        }
    }

    return 0;
}

BOOLEAN
UefiInitializeBootDevices(VOID)
{
    EFI_BLOCK_IO* BlockIo;
    EFI_STATUS Status;
    ULONG ArcDriveIndex;

    DiskReadBufferSize = DISK_READ_BUFFER_SIZE;
    DiskReadBuffer = NULL;
    DiskReadBufferRaw = NULL;
    DiskReadBufferAlignment = 1;
    DiskReadBufferFromPool = FALSE;
    if (!UefiEnsureDiskReadBufferAligned(1))
    {
        ERR("Failed to allocate disk read buffer\n");
        return FALSE;
    }

    UefiSetupBlockDevices();

    if (PcBiosDiskCount == 0)
    {
        ERR("No block devices found\n");
        return FALSE;
    }

    if (!UefiSetBootpath())
    {
        ERR("Failed to set boot path\n");
        return FALSE;
    }

    FrLdrBootLoadFlags = UefiGetDiskLoadFlags(handles[UefiBootRootIndex]);

    /* Handle CD-ROM boot device registration */
    ArcDriveIndex = PublicBootArcDisk;
    if (ArcDriveIndex >= PcBiosDiskCount || InternalUefiDisk == NULL)
    {
        ERR("Invalid boot arc disk index\n");
        return FALSE;
    }

    Status = GlobalSystemTable->BootServices->HandleProtocol(
        InternalUefiDisk[ArcDriveIndex].Handle,
        &BlockIoGuid,
        (VOID**)&BlockIo);

    if (EFI_ERROR(Status) || BlockIo == NULL)
    {
        ERR("Failed to get Block I/O protocol\n");
        return FALSE;
    }

    if (BlockIo->Media->RemovableMedia == TRUE && BlockIo->Media->BlockSize == 2048)
    {
        ARC_STATUS Status;

        DiskReportError(FALSE);
        Status = DiskInitialize(FrldrBootDrive, FrLdrBootPath, CdromController,
                                &UefiDiskVtbl, NULL, NULL, NULL);
        DiskReportError(TRUE);

        if (Status == ESUCCESS)
            TRACE("Registered CD-ROM boot device: 0x%02X\n", FrldrBootDrive);
        else
            ERR("CD-ROM boot device 0x%02X failed\n", FrldrBootDrive);
    }

    return TRUE;
}

/**
 * @brief
 * Returns the number of hard disks. They are numbered before the optical drives.
 */
ULONG
UefiGetHarddiskCount(VOID)
{
    ULONG Count = 0;

    while (Count < PcBiosDiskCount && InternalUefiDisk[Count].DiskClass != UefiOpticalDisk)
        Count++;

    return Count;
}

PCSTR
UefiGetHarddiskIdentifier(
    _In_ UCHAR DriveNumber)
{
    ASSERT(DriveNumber >= FIRST_BIOS_DISK && DriveNumber - FIRST_BIOS_DISK < PcBiosDiskCount);
    return InternalUefiDisk[DriveNumber - FIRST_BIOS_DISK].DiskIdentifier;
}

UCHAR
UefiGetFloppyCount(VOID)
{
    /* No floppy support in UEFI */
    return 0;
}

BOOLEAN
UefiDiskReadLogicalSectors(
    IN UCHAR DriveNumber,
    IN ULONGLONG SectorNumber,
    IN ULONG SectorCount,
    OUT PVOID Buffer)
{
    EFI_BLOCK_IO* BlockIo;
    EFI_STATUS Status;
    ULONG BlockSize;
    ULONG IoAlign;

    BlockIo = UefiGetDriveBlockIo(DriveNumber);
    if (!BlockIo)
        return FALSE;

    BlockSize = BlockIo->Media->BlockSize;
    IoAlign = BlockIo->Media->IoAlign;

    if (!UefiEnsureDiskReadBufferAligned(IoAlign))
    {
        ERR("Failed to align disk read buffer for drive %d\n", DriveNumber);
        return FALSE;
    }

    if (!UefiIsAlignedPointer(Buffer, (IoAlign == 0) ? 1 : IoAlign))
    {
        ULONG TotalSectors = SectorCount;
        ULONG MaxSectors = DiskReadBufferSize / BlockSize;
        ULONGLONG CurrentSector = SectorNumber;
        PUCHAR OutPtr = (PUCHAR)Buffer;

        if (MaxSectors == 0)
        {
            ERR("DiskReadBufferSize too small for block size %lu\n", BlockSize);
            return FALSE;
        }

        while (TotalSectors)
        {
            ULONG ReadSectors = min(TotalSectors, MaxSectors);
            UINTN ReadSize = ReadSectors * BlockSize;

            Status = BlockIo->ReadBlocks(
                BlockIo,
                BlockIo->Media->MediaId,
                CurrentSector,
                ReadSize,
                DiskReadBuffer);

            if (EFI_ERROR(Status))
            {
                ERR("ReadBlocks failed: DriveNumber=%d, SectorNumber=%llu, SectorCount=%lu, Status=0x%lx\n",
                    DriveNumber, CurrentSector, ReadSectors, (ULONG)Status);
                ERR("ReadBlocks details: BlockSize=%lu, IoAlign=%lu, Buffer=%p, DiskReadBuffer=%p, MediaId=0x%lx\n",
                    BlockSize, IoAlign, Buffer, DiskReadBuffer, (ULONG)BlockIo->Media->MediaId);
                ERR("ReadBlocks media: LastBlock=%llu, LogicalPartition=%s, RemovableMedia=%s\n",
                    BlockIo->Media->LastBlock,
                    BlockIo->Media->LogicalPartition ? "TRUE" : "FALSE",
                    BlockIo->Media->RemovableMedia ? "TRUE" : "FALSE");
                return FALSE;
            }

            RtlCopyMemory(OutPtr, DiskReadBuffer, ReadSize);
            OutPtr += ReadSize;
            CurrentSector += ReadSectors;
            TotalSectors -= ReadSectors;
        }

        return TRUE;
    }

    Status = BlockIo->ReadBlocks(
        BlockIo,
        BlockIo->Media->MediaId,
        SectorNumber,
        SectorCount * BlockSize,
        Buffer);

    if (EFI_ERROR(Status))
    {
        ERR("ReadBlocks failed: DriveNumber=%d, SectorNumber=%llu, SectorCount=%lu, Status=0x%lx\n",
            DriveNumber, SectorNumber, SectorCount, (ULONG)Status);
        ERR("ReadBlocks details: BlockSize=%lu, IoAlign=%lu, Buffer=%p, DiskReadBuffer=%p, MediaId=0x%lx\n",
            BlockSize, IoAlign, Buffer, DiskReadBuffer, (ULONG)BlockIo->Media->MediaId);
        ERR("ReadBlocks media: LastBlock=%llu, LogicalPartition=%s, RemovableMedia=%s\n",
            BlockIo->Media->LastBlock,
            BlockIo->Media->LogicalPartition ? "TRUE" : "FALSE",
            BlockIo->Media->RemovableMedia ? "TRUE" : "FALSE");
        return FALSE;
    }

    return TRUE;
}

BOOLEAN
UefiDiskGetDriveGeometry(UCHAR DriveNumber, PGEOMETRY Geometry)
{
    EFI_BLOCK_IO* BlockIo;
    ULONGLONG Cylinders;

    BlockIo = UefiGetDriveBlockIo(DriveNumber);
    if (!BlockIo)
        return FALSE;

    Geometry->Sectors = BlockIo->Media->LastBlock + 1;
    Geometry->BytesPerSector = BlockIo->Media->BlockSize;
    Geometry->SectorsPerTrack = DISK_SECTORS_PER_TRACK;
    Geometry->Heads = DISK_HEADS;

    Cylinders = Geometry->Sectors / (DISK_HEADS * DISK_SECTORS_PER_TRACK);
    Geometry->Cylinders = (ULONG)min(max(Cylinders, 1), MAXULONG);

    return TRUE;
}

ULONG
UefiDiskGetCacheableBlockCount(UCHAR DriveNumber)
{
    EFI_BLOCK_IO* BlockIo;

    BlockIo = UefiGetDriveBlockIo(DriveNumber);
    if (!BlockIo)
        return 1; // Unknown count.

    /* A cache block is read through the disk read buffer */
    return min(64, (ULONG)(DiskReadBufferSize / BlockIo->Media->BlockSize));
}
