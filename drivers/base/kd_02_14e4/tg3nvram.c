/*
 * PROJECT:     ReactOS Broadcom KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetXtreme NVRAM, OTP, APE and management firmware handshakes
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "tg3.h"

#define TG3_EEPROM_POLLS        8000
#define TG3_SWARB_POLLS         25000
#define TG3_NVRAM_CMD_POLLS     100000
#define TG3_NVRAM_CMD_POLL_US   50
#define TG3_OTP_POLLS           5000
#define TG3_APE_LOCK_POLLS      1000
#define TG3_APE_EVENT_POLLS     1000
#define TG3_ASF_POLLS           10000
#define TG3_FW_PAUSE_POLLS      100
#define TG3_NVRAM_SIZE_STEP     0x1000
#define TG3_NVRAM_SIZE_DEFAULT  0x10000
#define TG3_NVRAM_SIZE_ATMEL    0x20000

#define TG3_OTP_CMD_INIT        0x00200009
#define TG3_OTP_CMD_INIT_DONE   0x00200008
#define TG3_OTP_CMD_READ        0x00200001
#define TG3_OTP_CMD_READ_DONE   0x00200000
#define TG3_OTP_ADDR_MAGIC1     0x000000A0
#define TG3_OTP_ADDR_MAGIC2     0x00000082
#define TG3_OTP_STATUS_DONE     0x00000001

#define TG3_SHASTA_CFG2_ST      0x00050081
#define TG3_SHASTA_CFG2_SAIFUN  0x000500DB
#define TG3_SHASTA_WRITE1       0xAEFE0006

/* NVRAM **********************************************************************/

VOID
NTAPI
Tg3NvramAcquireLock(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Index;

    if (Tg3IsEarlyChip(Adapter))
        return;

    Tg3Write(Adapter, NVRAM_SWARB, NVRAM_SWARB_REQ_SET1);
    for (Index = 0; Index < TG3_SWARB_POLLS; Index++)
    {
        if (Tg3Read(Adapter, NVRAM_SWARB) & NVRAM_SWARB_GNT1)
            break;

        Tg3Delay(10);
    }
}

static
VOID
Tg3NvramReleaseLock(
    _In_ PTG3_ADAPTER Adapter)
{
    if (!Tg3IsEarlyChip(Adapter))
        Tg3Write(Adapter, NVRAM_SWARB, NVRAM_SWARB_REQ_CLR1);
}

static
VOID
Tg3NvramAccess(
    _In_ PTG3_ADAPTER Adapter,
    _In_ BOOLEAN Enable)
{
    /* The protected 5752 keeps its access register locked */
    if (TG3_ASIC(Adapter->ChipRevId) == ASIC_REV_5752 && Adapter->NvramProtected)
        return;

    if (Tg3Is575xClass(Adapter) || Tg3Is571xClass(Adapter))
        Tg3Write(Adapter, NVRAM_ACCESS, Enable ? NVRAM_ACCESS_ENABLE : 0);
}

static
VOID
Tg3NvramSetConfig(
    _In_ PTG3_ADAPTER Adapter,
    _In_ ULONG Config2,
    _In_ ULONG Write1)
{
    Tg3NvramAcquireLock(Adapter);
    Tg3NvramAccess(Adapter, TRUE);
    Tg3Write(Adapter, NVRAM_CFG2, Config2);
    Tg3Write(Adapter, NVRAM_WRITE1, Write1);
    Tg3NvramAccess(Adapter, FALSE);
    Tg3NvramReleaseLock(Adapter);
}

static
ULONG
Tg3EepromRead(
    _In_ PTG3_ADAPTER Adapter,
    _In_ ULONG Offset)
{
    ULONG Value;
    ULONG Index;

    Value = Tg3Read(Adapter, GRC_EEPROM_ADDR) & EEPROM_ADDR_KEEP_MASK;
    Tg3Write(Adapter, GRC_EEPROM_ADDR, Value | (Offset & 0xFFFC) | EEPROM_ADDR_READ_START);

    for (Index = 0; (Tg3Read(Adapter, GRC_EEPROM_ADDR) & EEPROM_ADDR_COMPLETE) == 0; )
    {
        Tg3Delay(10);
        if (++Index >= TG3_EEPROM_POLLS)
            return 0;
    }

    return RtlUlongByteSwap(Tg3Read(Adapter, GRC_EEPROM_DATA));
}

ULONG
NTAPI
Tg3NvramRead(
    _In_ PTG3_ADAPTER Adapter,
    _In_ ULONG Offset)
{
    ULONG Address = Offset;
    ULONG Index;
    ULONG Value;

    if (Tg3IsEarlyChip(Adapter))
        return Tg3EepromRead(Adapter, Offset);

    /* Atmel style flash wastes the tail of every 264 byte page */
    if (Adapter->NvramPageSize == TG3_NVRAM_PAGE_ATMEL)
        Address += (TG3_NVRAM_PAGE_ATMEL - 16) * (Offset / TG3_NVRAM_PAGE_ATMEL);

    Tg3NvramAcquireLock(Adapter);
    Tg3NvramAccess(Adapter, TRUE);
    Tg3Write(Adapter, NVRAM_ADDR, Address & NVRAM_ADDR_MASK);
    Tg3Write(Adapter, NVRAM_CMD, NVRAM_CMD_READ_DWORD);

    for (Index = 0; Index < TG3_NVRAM_CMD_POLLS; Index++)
    {
        if (Tg3Read(Adapter, NVRAM_CMD) & NVRAM_CMD_DONE)
            break;

        Tg3Delay(TG3_NVRAM_CMD_POLL_US);
    }

    Value = Tg3Read(Adapter, NVRAM_RDDATA);
    Tg3NvramAccess(Adapter, FALSE);
    Tg3NvramReleaseLock(Adapter);
    return Value;
}

static
VOID
Tg3NvramSetLayout(
    _In_ PTG3_ADAPTER Adapter,
    _In_ UCHAR Mode,
    _In_ ULONG PageSize)
{
    Adapter->NvramMode = Mode;
    Adapter->NvramPageSize = PageSize;
}

/* The 5755 A0 firmware has to be parked while the autosense status is read */
static
VOID
Tg3PauseFirmware(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Index;

    if (Adapter->ChipRevId != CHIPREV_ID_5755_A0)
        return;

    if (Tg3Read(Adapter, RX_CPU_STATE) & TX_RX_CPU_HALT)
        return;

    Tg3WriteSram(NIC_SRAM_FIRMWARE_MBOX, NIC_SRAM_FW_ASF_PAUSE);
    for (Index = 0; Index < TG3_FW_PAUSE_POLLS; Index++)
    {
        if (Tg3ReadSram(NIC_SRAM_FIRMWARE_MBOX) == NIC_SRAM_FW_ASF_PAUSED)
            break;

        Tg3Delay(100);
    }
}

static
VOID
Tg3ResumeFirmware(
    _In_ PTG3_ADAPTER Adapter)
{
    if (Adapter->ChipRevId != CHIPREV_ID_5755_A0)
        return;

    Tg3Read(Adapter, NVRAM_SOFTWARE_STRAP);
    Tg3WriteSram(NIC_SRAM_FIRMWARE_MBOX, 0);
    Tg3Delay(20);
}

/* 5750, 5780 and 5714 */
static
VOID
Tg3NvramDetectShasta(
    _In_ PTG3_ADAPTER Adapter,
    _In_ ULONG Config1)
{
    ULONG Vendor = Config1 & NVRAM_CFG1_VENDOR_MASK;

    if (Vendor == 0x02000000)
    {
        Tg3Write(Adapter, NVRAM_CFG1, 0x02000000);
        Tg3NvramSetLayout(Adapter, TG3_NVRAM_MODE_EEPROM, TG3_NVRAM_PAGE_EEPROM);
        return;
    }

    if (Vendor == 0x02000003)
    {
        Tg3NvramSetLayout(Adapter, TG3_NVRAM_MODE_FLASH, TG3_NVRAM_PAGE_ATMEL);
        return;
    }

    Tg3NvramSetLayout(Adapter, TG3_NVRAM_MODE_UNBUFFERED, TG3_NVRAM_PAGE_DEFAULT);
    if (Vendor == 0x01000003)
        Tg3NvramSetConfig(Adapter, TG3_SHASTA_CFG2_ST, TG3_SHASTA_WRITE1);
    else if (Vendor == 0x03000001)
        Tg3NvramSetConfig(Adapter, TG3_SHASTA_CFG2_SAIFUN, TG3_SHASTA_WRITE1);
}

/* 5784, 5785 and the 5787 bond options that do not autosense */
static
VOID
Tg3NvramDetectJade(
    _In_ PTG3_ADAPTER Adapter,
    _In_ ULONG Config1)
{
    ULONG Vendor = Config1 & NVRAM_CFG1_5752_VENDOR_MASK;

    if (Vendor == 0x03000002 || Vendor == 0x03000003)
    {
        Tg3Write(Adapter, NVRAM_CFG1, Vendor);
        Tg3NvramSetLayout(Adapter, TG3_NVRAM_MODE_EEPROM, TG3_NVRAM_PAGE_EEPROM);
        return;
    }

    if (Vendor == 0x02000003 || (Vendor >= 0x03400000 && Vendor <= 0x03400002))
        Tg3NvramSetLayout(Adapter, TG3_NVRAM_MODE_FLASH, TG3_NVRAM_PAGE_ATMEL);
    else
        Tg3NvramSetLayout(Adapter, TG3_NVRAM_MODE_FLASH, TG3_NVRAM_PAGE_DEFAULT);
}

/* 5755 and 5787, from the autosense status */
static
VOID
Tg3NvramDetectStanford(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Sense;

    Tg3PauseFirmware(Adapter);

    Sense = Tg3Read(Adapter, NVRAM_AUTOSENSE_STATUS);
    if (Sense & 0x00070000)
        Tg3NvramSetLayout(Adapter, TG3_NVRAM_MODE_FLASH, TG3_NVRAM_PAGE_ATMEL);
    else if (Sense & 0x0E380000)
        Tg3NvramSetLayout(Adapter, TG3_NVRAM_MODE_FLASH, TG3_NVRAM_PAGE_DEFAULT);
    else
        Tg3NvramSetLayout(Adapter, TG3_NVRAM_MODE_EEPROM, TG3_NVRAM_PAGE_EEPROM);

    Tg3ResumeFirmware(Adapter);
}

/* 57780 and 57765, from the autosense status and the size strap */
static
VOID
Tg3NvramDetectCilai(
    _In_ PTG3_ADAPTER Adapter,
    _In_ ULONG Config1)
{
    static const USHORT PageSizes[] = { 256, 512, 1024, 2048, 4096, 264 };
    ULONG Sense;
    ULONG Part;
    ULONG Size;

    Sense = Tg3Read(Adapter, NVRAM_AUTOSENSE_STATUS);
    if ((Sense & 0x20) == 0)
    {
        Tg3NvramSetLayout(Adapter, TG3_NVRAM_MODE_EEPROM, TG3_NVRAM_PAGE_EEPROM);
        return;
    }

    Part = (Sense >> 16) & 0x1F;
    if (Part <= 7 && ((0xF9 >> Part) & 1) != 0)
        Adapter->NvramMode = TG3_NVRAM_MODE_FLASH;
    else
        Adapter->NvramMode = TG3_NVRAM_MODE_UNBUFFERED;

    Size = (Config1 >> 28) & 7;
    if (Size < RTL_NUMBER_OF(PageSizes))
        Adapter->NvramPageSize = PageSizes[Size];
}

static
ULONG
Tg3NvramGetSize(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Size;

    if (Adapter->NvramMode == TG3_NVRAM_MODE_FLASH && Adapter->NvramPageSize == TG3_NVRAM_PAGE_ATMEL)
        return TG3_NVRAM_SIZE_ATMEL;

    /* The image repeats, so the magic shows up again at the size */
    Size = 0;
    if (Tg3NvramRead(Adapter, 0) == TG3_NVRAM_MAGIC)
    {
        for (Size = TG3_NVRAM_SIZE_STEP; Tg3NvramRead(Adapter, Size) != TG3_NVRAM_MAGIC; )
            Size += TG3_NVRAM_SIZE_STEP;
    }

    return Size ? Size : TG3_NVRAM_SIZE_DEFAULT;
}

VOID
NTAPI
Tg3NvramInit(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Asic = TG3_ASIC(Adapter->ChipRevId);
    ULONG Config1;

    Tg3Write(Adapter, GRC_EEPROM_ADDR, EEPROM_ADDR_DEFAULT);
    Adapter->GrcLocalCtrl |= GRC_LCLCTRL_AUTO_SEEPROM;
    Tg3SetLocalCtrl(Adapter, Adapter->GrcLocalCtrl);
    Tg3Delay(20);

    Tg3NvramSetLayout(Adapter, TG3_NVRAM_MODE_EEPROM, TG3_NVRAM_PAGE_EEPROM);
    if (Tg3IsEarlyChip(Adapter))
        goto Done;

    Config1 = Tg3Read(Adapter, NVRAM_CFG1);
    if (Config1 & NVRAM_CFG1_PROTECT_MODE)
        Adapter->NvramProtected = TRUE;

    if (Asic == 0x04 || Asic == 0x08 || Asic == 0x09)
    {
        Tg3NvramDetectShasta(Adapter, Config1);
    }
    else if (Asic == ASIC_REV_5752)
    {
        if ((Config1 & NVRAM_CFG1_5752_VENDOR_MASK) == 0)
        {
            Tg3Write(Adapter, NVRAM_CFG1, 0);
            Tg3NvramSetLayout(Adapter, TG3_NVRAM_MODE_EEPROM, TG3_NVRAM_PAGE_EEPROM);
        }
        else if ((Config1 & NVRAM_CFG1_5752_VENDOR_MASK) == 0x02000003)
        {
            Tg3NvramSetLayout(Adapter, TG3_NVRAM_MODE_FLASH, TG3_NVRAM_PAGE_ATMEL);
        }
        else
        {
            Tg3NvramSetLayout(Adapter, TG3_NVRAM_MODE_FLASH, TG3_NVRAM_PAGE_DEFAULT);
        }
    }
    else if (Asic == 0x0A || (Asic == 0x0B && (Adapter->BondId == 4 || Adapter->BondId == 6)))
    {
        Tg3NvramDetectStanford(Adapter);
    }
    else if (Asic == 0x0B || Asic == ASIC_REV_5784 || Asic == ASIC_REV_5785)
    {
        Tg3NvramDetectJade(Adapter, Config1);
    }
    else if (Asic == ASIC_REV_5761 || Tg3IsSawtooth(Adapter))
    {
        Tg3NvramSetLayout(Adapter, TG3_NVRAM_MODE_FLASH, TG3_NVRAM_PAGE_DEFAULT);
    }
    else if (Asic == ASIC_REV_57780 || Asic == ASIC_REV_57765)
    {
        Tg3NvramDetectCilai(Adapter, Config1);
    }
    else if ((Config1 & 3) == 0)
    {
        Tg3Write(Adapter, NVRAM_CFG1, Config1 & ~NVRAM_CFG1_COMPAT_BYPASS);
        Tg3NvramSetLayout(Adapter, TG3_NVRAM_MODE_EEPROM, TG3_NVRAM_PAGE_EEPROM);
    }
    else
    {
        Tg3NvramSetLayout(Adapter, TG3_NVRAM_MODE_FLASH, TG3_NVRAM_PAGE_ATMEL);
    }

Done:
    Adapter->NvramSize = Tg3NvramGetSize(Adapter);
}

/* OTP ************************************************************************/

static
BOOLEAN
Tg3OtpWait(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Index;

    for (Index = 0; Index < TG3_OTP_POLLS; Index++)
    {
        Tg3Delay(10);
        if (Tg3Read(Adapter, OTP_STATUS) & TG3_OTP_STATUS_DONE)
            return TRUE;
    }

    return FALSE;
}

/**
 * @brief Reads the PHY trim values the 5784 B0 keeps in OTP.
 *
 * The low word comes from the first location and the top eleven bits from
 * the second.
 */
VOID
NTAPI
Tg3ReadOtp(
    _In_ PTG3_ADAPTER Adapter)
{
    static const ULONG Locations[] = { TG3_OTP_ADDR_MAGIC1, TG3_OTP_ADDR_MAGIC2 };
    ULONG Index;
    ULONG Value;

    Adapter->OtpValue = 0;
    Tg3Write(Adapter, OTP_MODE, 1);
    Tg3Write(Adapter, OTP_CTRL, TG3_OTP_CMD_INIT);
    Tg3Write(Adapter, OTP_CTRL, TG3_OTP_CMD_INIT_DONE);
    if (!Tg3OtpWait(Adapter))
        return;

    for (Index = 0; Index < RTL_NUMBER_OF(Locations); Index++)
    {
        Tg3Write(Adapter, OTP_ADDRESS, Locations[Index]);
        Tg3Write(Adapter, OTP_CTRL, TG3_OTP_CMD_READ);
        Tg3Write(Adapter, OTP_CTRL, TG3_OTP_CMD_READ_DONE);
        if (!Tg3OtpWait(Adapter))
            return;

        Value = Tg3Read(Adapter, OTP_READ_DATA);
        if (Index == 0)
            Adapter->OtpValue = Value & 0xFFFF;
        else
            Adapter->OtpValue |= Value & 0xFFE00000;
    }
}

/* APE ************************************************************************/

/**
 * @brief Finds the request and grant registers for a lock.
 *
 * @return The lock's byte offset in the register arrays.
 */
static
ULONG
Tg3ApeLockRegisters(
    _In_ PTG3_ADAPTER Adapter,
    _In_ USHORT Lock,
    _Out_ PULONG Request,
    _Out_ PULONG Grant)
{
    static const UCHAR FunctionLocks[] = { 0, 2, 3, 5 };
    ULONG Asic = TG3_ASIC(Adapter->ChipRevId);

    if (Asic == ASIC_REV_5717 || Asic == ASIC_REV_5718)
    {
        *Request = 0x5000;
        *Grant = 0x5020;
    }
    else if (Asic == ASIC_REV_5720 || Asic == ASIC_REV_5762 || Asic == ASIC_REV_5719)
    {
        *Request = 0x8400;
        *Grant = 0x8420;
    }
    else
    {
        *Request = 0x002C;
        *Grant = 0x004C;
    }

    /* Each function owns its own PHY lock on the multi port parts */
    if ((Tg3IsSawtooth(Adapter) || Tg3IsLogan(Adapter)) && Lock == APE_LOCK_PHY0 &&
        Adapter->FunctionNumber < RTL_NUMBER_OF(FunctionLocks))
    {
        Lock = FunctionLocks[Adapter->FunctionNumber];
    }

    return 4 * (Lock & 0x3FFF);
}

VOID
NTAPI
Tg3ApeInitLocks(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Request, Grant;
    ULONG Index;

    Tg3ApeLockRegisters(Adapter, 0, &Request, &Grant);
    for (Index = 0; Index < 8; Index++)
        Tg3WriteIndirect(APE_MUTEX_BASE + Grant + 4 * Index, APE_LOCK_GRANT_DRIVER);
}

/**
 * @brief Requests an APE lock.
 *
 * @return TRUE when the grant never showed up; the request is revoked then.
 */
BOOLEAN
NTAPI
Tg3ApeLock(
    _In_ PTG3_ADAPTER Adapter,
    _In_ USHORT Lock)
{
    ULONG Request, Grant, Offset;
    ULONG Index;

    Offset = Tg3ApeLockRegisters(Adapter, Lock, &Request, &Grant);
    Tg3WriteIndirect(APE_MUTEX_BASE + Request + Offset, APE_LOCK_GRANT_DRIVER);

    for (Index = 0; Tg3ReadIndirect(APE_MUTEX_BASE + Grant + Offset) != APE_LOCK_GRANT_DRIVER; )
    {
        Tg3Delay(1000);
        if (++Index >= TG3_APE_LOCK_POLLS)
        {
            Tg3WriteIndirect(APE_MUTEX_BASE + Grant + Offset, APE_LOCK_GRANT_DRIVER);
            return TRUE;
        }
    }

    return FALSE;
}

VOID
NTAPI
Tg3ApeUnlock(
    _In_ PTG3_ADAPTER Adapter,
    _In_ USHORT Lock)
{
    ULONG Request, Grant, Offset;

    Offset = Tg3ApeLockRegisters(Adapter, Lock, &Request, &Grant);
    Tg3WriteIndirect(APE_MUTEX_BASE + Grant + Offset, APE_LOCK_GRANT_DRIVER);
}

BOOLEAN
NTAPI
Tg3ApeFirmwareNotReady(
    _In_ PTG3_ADAPTER Adapter)
{
    UNREFERENCED_PARAMETER(Adapter);

    if (Tg3ReadIndirect(APE_SEG_SIG) != APE_SEG_SIG_MAGIC)
        return TRUE;

    return (Tg3ReadIndirect(APE_FW_STATUS) & APE_FW_STATUS_CHECK) != APE_FW_STATUS_READY;
}

static
BOOLEAN
Tg3ApeEventPending(
    _In_ PTG3_ADAPTER Adapter,
    _Out_ PBOOLEAN Pending)
{
    ULONG Status;

    if (Tg3ApeLock(Adapter, APE_LOCK_MEM))
        return FALSE;

    Status = Tg3ReadIndirect(APE_EVENT_STATUS);
    Tg3ApeUnlock(Adapter, APE_LOCK_MEM);
    *Pending = (Status & APE_EVENT_STATUS_PENDING) != 0;
    return TRUE;
}

static
VOID
Tg3ApeSendEvent(
    _In_ PTG3_ADAPTER Adapter,
    _In_ ULONG Event)
{
    BOOLEAN Pending;
    ULONG Index;

    /* The multi port parts never get APE events from this module */
    if (Tg3IsSawtooth(Adapter) || Tg3IsLogan(Adapter))
        return;

    if (Tg3ApeFirmwareNotReady(Adapter))
        return;

    for (Index = 0; Index < TG3_APE_EVENT_POLLS; Index++)
    {
        if (!Tg3ApeEventPending(Adapter, &Pending) || !Pending)
            break;

        Tg3Delay(1000);
    }

    if (Index < TG3_APE_EVENT_POLLS && !Tg3ApeLock(Adapter, APE_LOCK_MEM))
    {
        Tg3WriteIndirect(APE_EVENT_STATUS, Event | APE_EVENT_STATUS_PENDING);
        Tg3ApeUnlock(Adapter, APE_LOCK_MEM);
    }

    Tg3WriteIndirect(APE_EVENT, APE_EVENT_1);
    for (Index = 0; Index < TG3_APE_EVENT_POLLS; Index++)
    {
        if (!Tg3ApeEventPending(Adapter, &Pending) || !Pending)
            break;

        Tg3Delay(100);
    }
}

VOID
NTAPI
Tg3ApeDriverState(
    _In_ PTG3_ADAPTER Adapter,
    _In_ ULONG State)
{
    ULONG DriverState;
    ULONG Event;

    switch (State)
    {
        case APE_DRIVER_START:
            Tg3WriteIndirect(APE_HOST_SEG_SIG, APE_HOST_SEG_SIG_MAGIC);
            Tg3WriteIndirect(APE_HOST_SEG_LEN, APE_HOST_SEG_LEN_MAGIC);
            Tg3WriteIndirect(APE_HOST_INIT_COUNT, Tg3ReadIndirect(APE_HOST_INIT_COUNT) + 1);
            Tg3WriteIndirect(APE_HOST_DRIVER_ID, APE_HOST_DRIVER_ID_VALUE);
            Tg3WriteIndirect(APE_HOST_BEHAVIOR, APE_HOST_BEHAVIOR_NO_PHYLOCK);
            Tg3WriteIndirect(APE_HOST_HEARTBEAT_INT, 0);
            DriverState = 1;
            Event = 0x00010510;
            break;

        case APE_DRIVER_UNLOAD:
            DriverState = 2;
            Event = 0x00020510;
            break;

        case APE_DRIVER_SUSPEND:
            DriverState = 4;
            Event = 0x00040510;
            break;

        default:
            return;
    }

    Tg3WriteIndirect(APE_HOST_DRVR_STATE, DriverState);
    Tg3ApeSendEvent(Adapter, Event);
}

/* Lays out the shared memory segment the APE reads, once per power cycle */
VOID
NTAPI
Tg3ApeInitSharedMemory(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Index;

    if (Tg3ReadIndirect(APE_SHMEM_BASE + 8) == APE_SHMEM_MAGIC)
        return;

    Tg3ApeInitLocks(Adapter);
    if (Tg3ApeLock(Adapter, APE_LOCK_MEM))
        return;

    for (Index = 0; Index < 7; Index++)
    {
        if (Index == 2)
            Tg3WriteIndirect(APE_SHMEM_BASE + 8, APE_SHMEM_MAGIC);
        else if (Index == 3)
            Tg3WriteIndirect(APE_SHMEM_BASE + 12, APE_SHMEM_LENGTH);
        else
            Tg3WriteIndirect(APE_SHMEM_BASE + 4 * Index, 0);
    }

    Tg3ApeUnlock(Adapter, APE_LOCK_MEM);
}

/* ASF ************************************************************************/

VOID
NTAPI
Tg3AsfSendMailbox(
    _In_ PTG3_ADAPTER Adapter,
    _In_ ULONG Command)
{
    ULONG Index;

    Tg3WriteSram(NIC_SRAM_FW_CMD_MBOX, Command);
    Tg3Write(Adapter, GRC_RX_CPU_EVENT, Tg3Read(Adapter, GRC_RX_CPU_EVENT) | GRC_RX_CPU_DRIVER_EVENT);

    for (Index = 0; Index < TG3_ASF_POLLS; Index++)
    {
        if ((Tg3Read(Adapter, GRC_RX_CPU_EVENT) & GRC_RX_CPU_DRIVER_EVENT) == 0)
            break;

        Tg3Delay(1);
    }
}
