/*
 * PROJECT:     ReactOS Realtek KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Chip identification, MAC setup and DASH firmware handshake
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdrtl.h"

/* TxConfig hardware version bits */
#define TXCFG_XID_FAMILY            0x7C800000
#define TXCFG_XID_REVISION          0x00700000
#define TXCFG_REVISION_SHIFT        20

/* Subsystem IDs that need board specific tuning */
#define SSID_ASUS_13F7              0x13F71043
#define SSID_SAMSUNG_C098           0xC098144D
#define SSID_SAMSUNG_C0A6           0xC0A6144D
#define SSID_SAMSUNG_C0B1           0xC0B1144D
#define SSID_SAMSUNG_C0B8           0xC0B8144D
#define SSID_GIGABYTE_E000          0xE0001458

#define PCI_DEVICE_8136             0x8136
#define PCI_DEVICE_8137             0x8137
#define PCI_DEVICE_8162             0x8162

typedef struct _RTL_FAMILY
{
    ULONG Xid;
    UCHAR Chip;
    UCHAR Revision[8];
    UCHAR LateRevisions;
} RTL_FAMILY;

/*
 * Chip version by XID family. A zero revision entry keeps the family default,
 * LateRevisions marks revisions that run the late silicon steps.
 */
static const RTL_FAMILY RtlFamilies[] =
{
    { 0x00800000,  3 },
    { 0x04000000,  4 },
    { 0x10000000,  5 },
    { 0x18000000,  6 },
    { 0x30000000,  8 },
    { 0x30800000, 11 },
    { 0x38000000, 10, {  9 } },
    { 0x38800000, 12 },
    { 0x34000000, 14, { 13 } },
    { 0x3C000000, 18, {  0, 15, 16, 17 } },
    { 0x3C800000, 72, { 69, 70, 71 } },
    { 0x34800000, 25, { 19, 21, 22, 23, 23, 24 }, 0x70 },
    { 0x24800000, 25, { 20, 21, 22, 23, 23, 24 }, 0x70 },
    { 0x40800000, 31, { 27, 28, 29, 30 } },
    { 0x44800000, 33, { 32 } },
    { 0x28000000, 37, { 35, 36 } },
    { 0x24000000, 26 },
    { 0x28800000, 76, { 73, 74, 75 } },
    { 0x2C000000, 40, { 38, 39 } },
    { 0x2C800000, 42, { 41 } },
    { 0x48000000, 44, { 43 } },
    { 0x4C000000, 46, { 45 } },
    { 0x50800000, 48, { 47 } },
    { 0x54000000, 50, { 49 } },
    { 0x6C000000, 50 },
    { 0x60800000, 55, { 54 } },
    { 0x64000000, 57, { 56 } },
    { 0x68000000, 59, { 58 } },
    { 0x70800000, 60 },
    { 0x68800000, 62, { 61, 0, 0, 63 } },
    { 0x7C800000, 63 },
    { 0x64800000, 66, { 64, 65 } },
    { 0x6C800000, 68, { 67 } },
    { 0x48800000, 85 },
    { 0x5C800000, 86 },
    { 0x44000000, 87 },
    { 0x50000000, 79, { 77, 78 } },
    { 0x54800000, 84, { 80, 81, 82, 83 } },
};

/* Families whose revision bits are ignored */
#define RTL_FAMILY_FIXED_COUNT      6

static const UCHAR RtlEriDcChips[] = { 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 77, 78, 79, 80, 81, 82, 83, 84, 85, 86, 0 };
static const UCHAR RtlConfig4Bit2Chips[] = { 15, 16, 17, 18, 69, 70, 71, 72, 35, 36, 37, 73, 74, 75, 76, 0 };
static const UCHAR RtlOobMutexHighChips[] = { 54, 55, 77, 78, 79, 80, 81, 82, 83, 84, 0 };
static const UCHAR RtlCsi870CChips[] = { 0, 1, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 0xFF };
static const UCHAR RtlMacMirrorChips[] = { 43, 44, 85, 0 };
static const UCHAR RtlGigaWakeChips[] = { 3, 4, 8, 9, 10, 0 };

/**
 * @brief Tells whether the chip version is in a zero terminated list.
 */
BOOLEAN
RtlChipInList(
    _In_ PRTL_ADAPTER Adapter,
    _In_ const UCHAR *List)
{
    for (; *List; List++)
    {
        if (*List == Adapter->Chip)
            return TRUE;
    }

    return FALSE;
}

/* FUNCTIONS ******************************************************************/

/**
 * @brief Maps the TxConfig hardware version to a chip version.
 *
 * @return STATUS_NO_SUCH_DEVICE for chips this module does not drive.
 */
NTSTATUS
RtlIdentifyChip(
    _In_ PRTL_ADAPTER Adapter)
{
    const RTL_FAMILY *Family = NULL;
    ULONG TxCfg;
    ULONG Revision;
    ULONG Index;
    USHORT Mcu;

    TxCfg = RtlRead32(Adapter, TxConfig);
    if (TxCfg == 0xFFFFFFFF)
    {
        KdNetErrorString = L"Invalid TCR value.";
        return STATUS_UNSUCCESSFUL;
    }

    KdNetHardwareID = TxCfg;
    Adapter->Chip = 0;
    Adapter->UnknownChip = FALSE;

    for (Index = 0; Index < RTL_ARRAY_COUNT(RtlFamilies); Index++)
    {
        if (RtlFamilies[Index].Xid == (TxCfg & TXCFG_XID_FAMILY))
        {
            Family = &RtlFamilies[Index];
            break;
        }
    }

    if (Family && Family->Xid != 0)
    {
        Revision = (TxCfg & TXCFG_XID_REVISION) >> TXCFG_REVISION_SHIFT;
        Adapter->Chip = Family->Chip;

        if (Index < RTL_FAMILY_FIXED_COUNT)
        {
            /* The 8169SC tells its two revisions apart by bit 31 */
            if (Family->Chip == 6)
                Adapter->Chip |= RtlRead32(Adapter, TxConfig) >> 31;
        }
        else
        {
            if (Family->Revision[Revision])
                Adapter->Chip = Family->Revision[Revision];
            if (Family->LateRevisions & (1 << Revision))
                Adapter->LateRevision = TRUE;

            /* The 8168H revisions past the first differ only in the MCU */
            if (Family->Xid == 0x54000000 && Revision != 0)
            {
                Mcu = RtlMcuRead(Adapter, 0xD006) & 0xFF00;
                if (Mcu == 0x100)
                    Adapter->Chip = 51;
                else if (Mcu == 0x300)
                    Adapter->Chip = 52;
            }
        }
    }

    if (Adapter->Chip == 0 || Adapter->Chip == 1)
    {
        KdNetErrorString = L"Unsupported Realtek chip.";
        return STATUS_NO_SUCH_DEVICE;
    }

    Adapter->Profile = &RtlChipProfiles[Adapter->Chip];
    return STATUS_SUCCESS;
}

/* Detection of the management firmware the chip runs, if any */
static
VOID
RtlDetectDash(
    _In_ PRTL_ADAPTER Adapter)
{
    const RTL_CHIP_PROFILE *Profile = Adapter->Profile;
    USHORT Mcu;
    USHORT Reg;
    ULONG Value;

    /* MCU firmware version */
    switch (Profile->McuVersionSource)
    {
        case 1:
            Adapter->McuVersion = (UCHAR)RtlEriRead(Adapter, 1, 0, 0xE6, 0);
            break;
        case 2:
            Mcu = RtlMcuRead(Adapter, 0xD006);
            Adapter->McuRevision = Mcu & 0xF0;
            Adapter->McuVersion = Mcu & 0xF;
            break;
        case 3:
            Mcu = RtlMcuRead(Adapter, 0xD006);
            Adapter->McuRevision = Mcu & 0xFF00;
            Adapter->McuVersion = (UCHAR)Mcu;
            break;
    }

    if (RTL_CHIP_IN(Adapter, 81, 84))
        Adapter->McuSubRevision = (RtlMcuRead(Adapter, 0xDC00) >> 3) & 0xF;
    else if (RTL_CHIP_IN(Adapter, 54, 55))
        Adapter->McuSubRevision = (RtlMcuRead(Adapter, 0xDC00) >> 3) & 7;

    Adapter->DashOcpMode = Profile->DashOcpMode;
    if (RTL_CHIP_IN(Adapter, 82, 84))
    {
        if (Adapter->McuVersion == 2 && Adapter->McuSubRevision == 6)
            Adapter->DashVersion = 11;
        else if (Adapter->McuVersion == 0 && Adapter->McuSubRevision == 6)
            Adapter->DashVersion = 12;
        else if (Adapter->McuVersion == 0 && Adapter->McuSubRevision == 15)
            Adapter->DashVersion = 13;
    }
    else if (RTL_CHIP_IN(Adapter, 54, 55))
    {
        if (Adapter->McuVersion == 1)
            Adapter->DashVersion = 15;
        else if (Adapter->McuVersion == 2 || Adapter->McuVersion == 4)
            Adapter->DashVersion = 16;
        if (Adapter->McuVersion == 3)
            Adapter->DashVersion = 17;
        if (Adapter->DashVersion == 16)
            Adapter->DashOcpMode = 2;
    }
    else if (Adapter->Chip == 68)
    {
        if (Adapter->McuVersion == 7)
            Adapter->DashVersion = 22;
        if (Adapter->DashVersion == 22)
            Adapter->SdsMode = 1;
    }

    /* Access to the firmware OCP space */
    Adapter->DashOcpAllowed = FALSE;
    if (Adapter->DashOcpMode)
    {
        Adapter->DashOcpAllowed = TRUE;
        if (Adapter->DashVersion == 16)
        {
            Mcu = RtlMcuRead(Adapter, 0xD460);
            if (Mcu == 0xFFFF || !(Mcu & 1))
                Adapter->DashOcpAllowed = FALSE;
        }
    }

    Adapter->OcpSlowAccess = Profile->OcpSlowAccess;
    Adapter->DashType = Profile->DashType;
    if (RTL_CHIP_IN(Adapter, 54, 55) && Adapter->DashVersion == 16)
        Adapter->DashType = 2;
    else if (Adapter->Chip == 68 && Adapter->DashVersion == 21)
        Adapter->DashType = 4;

    /* Only the oldest firmware type reports itself as running */
    Adapter->DashEnabled = FALSE;
    if (Adapter->DashType && Adapter->DashOcpAllowed)
    {
        if (Adapter->DashType > 1)
        {
            RtlDashRead(Adapter, 1, 0x128);
        }
        else
        {
            Reg = RTL_CHIP_IN(Adapter, 73, 75) ? 0x10 : 0xB8;
            Value = RtlDashRead(Adapter, 2, Reg);
            if (Value & 0x8000)
                Adapter->DashEnabled = TRUE;
        }
    }

    if (RTL_CHIP_IN(Adapter, 77, 84) && Adapter->DashEnabled)
        Adapter->PatchAroundOob = TRUE;
}

/**
 * @brief Collects the board and firmware dependent parameters.
 *
 * The chip profile already holds everything that only depends on the chip
 * version, this fills in what has to be read back from the hardware.
 */
VOID
RtlLoadChipParameters(
    _In_ PRTL_ADAPTER Adapter)
{
    const RTL_CHIP_PROFILE *Profile = Adapter->Profile;
    USHORT DeviceId = Adapter->KdNet->Device->DeviceID;
    ULONG Ssid = 0;
    USHORT Raw;
    USHORT Fuse;
    ULONG High, Mid, Low, Top;

    if (RtlReadPci(Adapter, &Ssid, PCI_COMMON_HDR_LENGTH - 0x14, sizeof(Ssid)) != sizeof(Ssid))
        Ssid = 0;
    Adapter->Subsystem = Ssid;

    if (Ssid == SSID_SAMSUNG_C098 || Ssid == SSID_SAMSUNG_C0B1 || Ssid == SSID_SAMSUNG_C0B8)
        Adapter->BoardQuirkB = TRUE;
    if (Ssid == SSID_ASUS_13F7 && RTL_CHIP_IN(Adapter, 41, 42))
        Adapter->BoardQuirkA = TRUE;
    if (Adapter->Chip == 42 && Ssid == SSID_SAMSUNG_C0A6)
        Adapter->BoardQuirkC = TRUE;
    if (Ssid == SSID_GIGABYTE_E000)
        Adapter->GigabyteBoard = TRUE;

    if (RTL_CHIP_IN(Adapter, 56, 57) && DeviceId == PCI_DEVICE_8162)
        Adapter->AdvertiseFix = TRUE;

    Adapter->MaxLinkSpeed = Profile->MaxLinkSpeed;
    if (RTL_CHIP_IN(Adapter, 54, 63) && DeviceId == PCI_DEVICE_8162)
        Adapter->MaxLinkSpeed = 1000;
    if (DeviceId == PCI_DEVICE_8136 || DeviceId == PCI_DEVICE_8137)
        Adapter->MaxLinkSpeed = 100;

    RtlDetectDash(Adapter);

    /* Factory tuning word of the second 8168H revision */
    if (Adapter->Chip == 50)
    {
        RtlMcuWrite(Adapter, 0xDD02, 0x807D);
        Raw = RtlMcuRead(Adapter, 0xDD02);
        Fuse = RtlMcuRead(Adapter, 0xDD00);
        Top = (8 * ((Raw >> 7) & 1)) | (Fuse >> 13);
        High = (Fuse >> 9) & 0xF;
        Mid = (Fuse >> 5) & 0xF;
        Low = (8 * ((Fuse >> 4) & 1)) | (Fuse & 7);
        if (Top == 15 && High == 15 && Mid == 15 && Low == 15)
        {
            Adapter->EfuseTune = FALSE;
        }
        else
        {
            Adapter->EfuseTune = TRUE;
            Adapter->EfuseTuneValue = (USHORT)(((Top & 0xF) << 12) | (High << 8) | (Mid << 4) | (Low & 0xF));
        }
    }

    if (Adapter->Chip == 55)
    {
        if (RtlMcuRead(Adapter, 0xE0F4) & 1)
            Adapter->TuneA = TRUE;
        if ((RtlMcuRead(Adapter, 0xD442) & 0x20) && (RtlPhyOcpRead(Adapter, 0xD068) & 2))
            Adapter->TuneB = TRUE;
    }

    if (RTL_CHIP_IN(Adapter, 82, 84))
    {
        if (Adapter->DashVersion == 11)
            Adapter->SgmiiMode = 1;
        else if (Adapter->DashVersion == 12)
            Adapter->SgmiiMode = 2;
    }

    /* Serdes boards have no copper PHY to program */
    if (Adapter->SgmiiMode)
        Adapter->PhyWriteMask |= 0x1001;

    if (Profile->HasPhyPatch)
    {
        Adapter->PhyPatchVersion = Profile->PhyPatchVersion;
        Adapter->PhyPatchLoaded = FALSE;
        if (RtlCheckPhyPatchVersion(Adapter))
            Adapter->PhyPatchLoaded = TRUE;
    }

    /* Condition bits the step tables test */
    Adapter->StepFlags = 0;
    if (Adapter->BoardQuirkA)
        Adapter->StepFlags |= RTL_STEP_FLAG_BOARD_A;
    if (Adapter->BoardQuirkB)
        Adapter->StepFlags |= RTL_STEP_FLAG_BOARD_B;
    if (Adapter->BoardQuirkC)
        Adapter->StepFlags |= RTL_STEP_FLAG_BOARD_C;
    if (Adapter->LateRevision)
        Adapter->StepFlags |= RTL_STEP_FLAG_LATE_REV;
    if (Adapter->GigabyteBoard)
        Adapter->StepFlags |= RTL_STEP_FLAG_BOARD_D;
    if (Adapter->EfuseTune)
        Adapter->StepFlags |= RTL_STEP_FLAG_EFUSE_TUNE;
    if (Adapter->TuneA)
        Adapter->StepFlags |= RTL_STEP_FLAG_TUNE_A;
    if (Adapter->TuneB)
        Adapter->StepFlags |= RTL_STEP_FLAG_TUNE_B;
    if (Adapter->DashVersion == 13)
        Adapter->StepFlags |= RTL_STEP_FLAG_DASH_13;
}

/* DASH firmware handshake ****************************************************/

VOID
RtlAcquireOobMutex(
    _In_ PRTL_ADAPTER Adapter)
{
    USHORT Flag, Ack, Turn;
    ULONG Tries = 0;
    ULONG Spins;

    if (RtlChipInList(Adapter, RtlOobMutexHighChips))
    {
        Flag = 0x110;
        Ack = 0x114;
        Turn = 0x11C;
    }
    else
    {
        Flag = RTL_CHIP_IN(Adapter, 73, 75) ? 0x16 : 0x06;
        Ack = Flag + 1;
        Turn = 0x9C;
    }

    RtlDashWrite(Adapter, 1, Ack, 1);
    if (!(UCHAR)RtlDashRead(Adapter, 1, Flag))
        return;

    /* Peterson style lock shared with the firmware */
    do
    {
        if ((UCHAR)RtlDashRead(Adapter, 1, Turn))
        {
            RtlDashWrite(Adapter, 1, Ack, 0);
            Spins = 0;
            if ((UCHAR)RtlDashRead(Adapter, 1, Turn))
            {
                do
                {
                    Spins++;
                } while ((UCHAR)RtlDashRead(Adapter, 1, Turn) && Spins <= 2000);
            }

            if (Adapter->DashOcpAllowed)
                RtlDashWrite(Adapter, 1, Ack, 1);
        }

        Tries++;
    } while ((UCHAR)RtlDashRead(Adapter, 1, Flag) && Tries <= 2000);
}

VOID
RtlReleaseOobMutex(
    _In_ PRTL_ADAPTER Adapter)
{
    USHORT Ack, Turn;

    if (RtlChipInList(Adapter, RtlOobMutexHighChips))
    {
        Ack = 0x114;
        Turn = 0x11C;
    }
    else
    {
        Ack = RTL_CHIP_IN(Adapter, 73, 75) ? 0x17 : 0x07;
        Turn = 0x9C;
    }

    RtlDashWrite(Adapter, 1, Turn, 1);
    RtlDashWrite(Adapter, 1, Ack, 0);
}

static
VOID
RtlWaitDashFirmware(
    _In_ PRTL_ADAPTER Adapter)
{
    ULONG Try;
    ULONG Delay;
    USHORT Reg;

    if (!Adapter->DashEnabled)
        return;

    Reg = RTL_CHIP_IN(Adapter, 73, 75) ? 0x10 : 0xB8;
    for (Try = 0; Try < 10; Try++)
    {
        if (Adapter->DashType <= 1)
        {
            if (RtlDashRead(Adapter, 2, Reg) & 0x800)
                break;
        }
        else
        {
            if (RtlDashRead(Adapter, 1, 0x124) & 1)
                break;
        }

        for (Delay = 0; Delay < 200; Delay++)
            KeStallExecutionProcessor(50);
    }
}

static
VOID
RtlDashNotifyCmac(
    _In_ PRTL_ADAPTER Adapter,
    _In_ ULONG Command)
{
    ULONG Value;

    if (Adapter->DashType != 2 && Adapter->DashType != 3)
        return;

    RtlDashWrite(Adapter, 4, 0x180, Command);
    Value = RtlDashRead(Adapter, 4, 0x30);
    RtlDashWrite(Adapter, 4, 0x30, Value | 1);
}

static
VOID
RtlDashNotifyIpc(
    _In_ PRTL_ADAPTER Adapter,
    _In_ ULONG Command)
{
    if (Adapter->DashType != 4)
        return;

    RtlDashWrite(Adapter, 4, 0x14, Command);
    RtlDashWrite(Adapter, 4, 0x18, 0);
    RtlDashWrite(Adapter, 4, 0x10, 1);
}

static
VOID
RtlDashStopTx(
    _In_ PRTL_ADAPTER Adapter)
{
    ULONG Try;

    if (!Adapter->DashEnabled || Adapter->DashType != 2)
        return;

    RtlWrite8(Adapter, DASH_TX_CTRL, RtlRead8(Adapter, DASH_TX_CTRL) & ~0x01);
    for (Try = 0; Try < 2000; Try++)
    {
        if (RtlRead8(Adapter, DASH_IB_CTRL) & 0x20)
            break;
        KeStallExecutionProcessor(50);
    }
    RtlWrite8(Adapter, DASH_IB_CTRL, RtlRead8(Adapter, DASH_IB_CTRL) | 0x20);
}

static
VOID
RtlDashStopRx(
    _In_ PRTL_ADAPTER Adapter)
{
    if (Adapter->DashEnabled && Adapter->DashType == 2)
        RtlWrite8(Adapter, DASH_RX_CTRL, RtlRead8(Adapter, DASH_RX_CTRL) & ~0x01);
}

/**
 * @brief Tells the management firmware the driver owns, or gave back, the NIC.
 */
VOID
RtlTakeOverFromDash(
    _In_ PRTL_ADAPTER Adapter,
    _In_ BOOLEAN Driver)
{
    UCHAR Type = Adapter->DashType;

    if (!Adapter->DashOcpAllowed)
        return;

    if (Type == 2 || Type == 3)
    {
        if (!Driver)
        {
            RtlDashStopTx(Adapter);
            RtlDashStopRx(Adapter);
        }
        RtlDashNotifyCmac(Adapter, Driver ? 5 : 6);
        RtlWaitDashFirmware(Adapter);
        return;
    }

    if (Type == 4)
    {
        RtlDashNotifyIpc(Adapter, Driver ? 5 : 6);
        RtlWaitDashFirmware(Adapter);
        return;
    }

    if (Driver)
    {
        if (Adapter->Chip == 76)
            RtlWrite8(Adapter, CONFIG_D2, RtlRead8(Adapter, CONFIG_D2) | 0x80);

        RtlEriWrite(Adapter, 1, 0, 0xE8, 5, 0);
        RtlDashWrite(Adapter, 1, 0x30, 1);
        RtlWaitDashFirmware(Adapter);
        return;
    }

    RtlEriWrite(Adapter, 1, 0, 0xE8, 6, 0);
    RtlDashWrite(Adapter, 1, 0x30, 1);
    RtlWaitDashFirmware(Adapter);
    if (Adapter->Chip == 76)
        RtlWrite8(Adapter, CONFIG_D2, RtlRead8(Adapter, CONFIG_D2) & ~0x80);
}

static
VOID
RtlDashPcieBridge(
    _In_ PRTL_ADAPTER Adapter,
    _In_ BOOLEAN Enable)
{
    USHORT Reg;
    ULONG Value;

    if (!Adapter->DashEnabled)
        return;

    if (RTL_CHIP_IN(Adapter, 74, 75))
        Reg = 0x10;
    else if (Adapter->Chip == 76)
        Reg = 0xB8;
    else
        return;

    Value = RtlDashRead(Adapter, 2, Reg);
    Value = Enable ? (Value | 0x100) : (Value & 0xFEFF);
    RtlDashWrite(Adapter, 2, Reg, Value);
}

static
VOID
RtlDashResetOob(
    _In_ PRTL_ADAPTER Adapter)
{
    USHORT Reg = RTL_CHIP_IN(Adapter, 73, 75) ? 0x10 : 0xB8;
    ULONG Value;
    ULONG Try = 0;

    RtlAcquireOobMutex(Adapter);
    Value = RtlDashRead(Adapter, 2, Reg);
    RtlDashWrite(Adapter, 2, Reg, Value & 0xBFFF);
    RtlReleaseOobMutex(Adapter);
    RtlDashWrite(Adapter, 1, 0x30, 1);

    do
    {
        RtlAcquireOobMutex(Adapter);
        Value = RtlDashRead(Adapter, 2, Reg);
        RtlReleaseOobMutex(Adapter);
        if (Value & 0x4000)
            break;
        KeStallExecutionProcessor(50);
        KeStallExecutionProcessor(50);
        Try++;
    } while (Try < 2000);
}

/* MAC preparation ************************************************************/

static const RTL_STEP RtlEeeOffLegacyA[] =
{
    PW(0x1F, 0x0004), PW(0x10, 0x401F), PW(0x19, 0x7030), PW(0x1F, 0x0000), PW(0x1F, 0x0000),
    PW(0x0D, 0x0007), PW(0x0E, 0x003C), PW(0x0D, 0x4007), PW(0x0E, 0x0000), PW(0x0D, 0x0000),
    PW(0x1F, 0x0000), PW(0x0D, 0x0003), PW(0x0E, 0x0015), PW(0x0D, 0x4003), PW(0x0E, 0x0000),
    PW(0x0D, 0x0000), PW(0x1F, 0x0000), END
};

/* Shared tail of the clause 45 EEE advertisement clear */
#define RTL_EEE_MMD_CLEAR \
    PW(0x1F, 0x0000), PW(0x0D, 0x0007), PW(0x0E, 0x003C), PW(0x0D, 0x4007), PW(0x0E, 0x0000), \
    PW(0x0D, 0x0000), PW(0x1F, 0x0000)

static const RTL_STEP RtlEeeOffLegacyB[] =
{
    PW(0x1F, 0x0004), PW(0x10, 0x401F), PW(0x19, 0x7030), PW(0x1F, 0x0000), RTL_EEE_MMD_CLEAR, END
};

static const RTL_STEP RtlEeeOffLegacyC[] =
{
    PW(0x1F, 0x0004), PW(0x10, 0xC07F), PW(0x19, 0x7030), PW(0x1F, 0x0000), RTL_EEE_MMD_CLEAR, END
};

static const RTL_STEP RtlEeeOffPage7[] =
{
    PW(0x1F, 0x0005), PU(0x01, 0xEFFF, 0), PW(0x1F, 0x0007), PW(0x1E, 0x0028), PW(0x16, 0xF600),
    PW(0x1F, 0x0000), PW(0x1F, 0x0000), END
};

static const RTL_STEP RtlEeeOffPage5A[] =
{
    PW(0x1F, 0x0005), PW(0x05, 0x8B85), PU(0x06, 0xDFFF, 0), PW(0x1F, 0x0007), PW(0x1E, 0x0020),
    PU(0x15, 0xFEFF, 0), PW(0x1F, 0x0006), PW(0x00, 0x5A00), RTL_EEE_MMD_CLEAR, END
};

static const RTL_STEP RtlEeeOffPage5B[] =
{
    PW(0x1F, 0x0005), PW(0x05, 0x8B85), PU(0x06, 0xDFFF, 0), PW(0x1F, 0x0004), PW(0x1F, 0x0007),
    PW(0x1E, 0x0020), PU(0x15, 0xFEFF, 0), PW(0x1F, 0x0002), RTL_EEE_MMD_CLEAR, END
};

static const RTL_STEP RtlEeeOffPage5C[] =
{
    PW(0x1F, 0x0005), PW(0x05, 0x8B85), PU(0x06, 0xDFFF, 0), PW(0x1F, 0x0007), PW(0x1E, 0x0020),
    PU(0x15, 0xFEFF, 0), RTL_EEE_MMD_CLEAR, END
};

static const RTL_STEP RtlEeeOffPagedA43[] =
{
    PW(0x1F, 0x0A43), PU(0x11, 0xFFEF, 0), PW(0x1F, 0x0A5D), PW(0x10, 0x0000), END
};

static const RTL_STEP RtlEeeOffPagedA42[] =
{
    PW(0x1F, 0x0A42), PU(0x14, 0xFF7F, 0), PW(0x1F, 0x0A4A), PU(0x11, 0xFDFF, 0), END
};

static const RTL_STEP RtlPhyBcdTune[] =
{
    PW(0x1F, 0x0BCD), PW(0x14, 0x5065), PW(0x14, 0xD065), PW(0x1F, 0x0BC8), PW(0x12, 0x00ED),
    PW(0x1F, 0x0BCD), PW(0x14, 0x1065), PW(0x14, 0x9065), PW(0x14, 0x1065), PW(0x1F, 0x0000), END
};

static
VOID
RtlEriUpdate(
    _In_ PRTL_ADAPTER Adapter,
    _In_ ULONG Size,
    _In_ USHORT Addr,
    _In_ ULONG Keep,
    _In_ ULONG Set)
{
    ULONG Value = RtlEriRead(Adapter, Size, 0, Addr, 0);

    RtlEriWrite(Adapter, Size, 0, Addr, (Value & Keep) | Set, 0);
}

/* Turns off Energy Efficient Ethernet in the PHY and the MAC */
static
VOID
RtlDisableEee(
    _In_ PRTL_ADAPTER Adapter)
{
    switch (Adapter->Profile->EeeDisableMode)
    {
        case 0:
            return;
        case 1:
            RtlEriUpdate(Adapter, 4, 0x1B0, 0xFFFF0000, 0);
            RtlRunSteps(Adapter, RtlEeeOffLegacyA);
            return;
        case 2:
            RtlEriUpdate(Adapter, 4, 0x1B0, 0xFFFF0000, 0);
            RtlRunSteps(Adapter, RtlEeeOffLegacyB);
            return;
        case 3:
            RtlEriUpdate(Adapter, 4, 0x1B0, 0xFFFF0000, 0);
            RtlRunSteps(Adapter, RtlEeeOffLegacyC);
            return;
        case 4:
            RtlRunSteps(Adapter, RtlEeeOffPage7);
            return;
        case 5:
            RtlRunSteps(Adapter, RtlEeeOffPage5A);
            return;
        case 6:
            RtlEriUpdate(Adapter, 4, 0x1B0, 0xFFFFFFFC, 0);
            RtlRunSteps(Adapter, RtlEeeOffPage5B);
            return;
        case 7:
            RtlEriUpdate(Adapter, 4, 0x1B0, 0xFFFFFFFC, 0);
            RtlRunSteps(Adapter, RtlEeeOffPage5C);
            return;
        case 8:
            RtlEriUpdate(Adapter, 4, 0x1B0, 0xFFFFFFFC, 0);
            RtlRunSteps(Adapter, RtlEeeOffPagedA43);
            if (Adapter->Profile->PhyA42Mode)
                RtlRunSteps(Adapter, RtlEeeOffPagedA42);
            RtlPhyWrite(Adapter, MII_PAGE, 0);
            break;
        case 9:
            RtlMcuUpdate(Adapter, 0xE040, 3, 0);
            RtlMcuUpdate(Adapter, 0xE080, 2, 0);
            RtlMcuUpdate(Adapter, 0xEB62, 6, 0);
            RtlPhyOcpUpdate(Adapter, 0xA432, 0x10, 0);
            RtlPhyOcpUpdate(Adapter, 0xA5D0, 6, 0);
            RtlPhyOcpUpdate(Adapter, 0xA6D4, 1, 0);
            RtlPhyOcpUpdate(Adapter, 0xA6D8, 0x10, 0);
            RtlPhyOcpUpdate(Adapter, 0xA428, 0x80, 0);
            RtlPhyOcpUpdate(Adapter, 0xA432, 0x10, 0);
            RtlPhyOcpUpdate(Adapter, 0xA4A2, 0x200, 0);
            break;
        case 10:
            RtlMcuUpdate(Adapter, 0xE040, 3, 0);
            RtlMcuUpdate(Adapter, 0xE080, 2, 0);
            RtlPhyOcpUpdate(Adapter, 0xA5D0, 6, 0);
            RtlPhyOcpUpdate(Adapter, 0xA6D4, 3, 0);
            RtlPhyOcpUpdate(Adapter, 0xA6D8, 0x10, 0);
            RtlPhyOcpUpdate(Adapter, 0xA428, 0x80, 0);
            RtlPhyOcpUpdate(Adapter, 0xA4A2, 0x200, 0);
            if (Adapter->MaxLinkSpeed >= 10000)
                RtlPhyOcpUpdate(Adapter, 0xA5D0, 8, 0);
            if (Adapter->MaxLinkSpeed >= 5000)
            {
                RtlPhyOcpUpdate(Adapter, 0xA6D4, 2, 0);
                RtlPhyOcpUpdate(Adapter, 0xA6D8, 0x20, 0);
            }
            break;
        case 11:
            RtlMcuUpdate(Adapter, 0xE040, 3, 0);
            RtlPhyOcpUpdate(Adapter, 0xA5D0, 6, 0);
            RtlPhyOcpUpdate(Adapter, 0xA6D4, 3, 0);
            RtlPhyOcpUpdate(Adapter, 0xA428, 0x80, 0);
            RtlPhyOcpUpdate(Adapter, 0xA4A2, 0x200, 0);
            if (Adapter->MaxLinkSpeed >= 10000)
                RtlPhyOcpUpdate(Adapter, 0xA5D0, 8, 0);
            break;
        default:
            return;
    }

    RtlPhyWrite(Adapter, MII_PAGE, 0);
}

/* Turns off the PHY power saving the out of band firmware may have left on */
static
VOID
RtlDisablePowerSave(
    _In_ PRTL_ADAPTER Adapter)
{
    const RTL_CHIP_PROFILE *Profile = Adapter->Profile;
    UCHAR Mode = Profile->PowerSaveMode;
    BOOLEAN Active;

    if (!Mode)
        return;

    if (Mode == 1)
        Active = (RtlEriRead(Adapter, 4, 0, 0x1E8, 0) & 0xFF0000) != 0;
    else
        Active = (RtlMcuRead(Adapter, 0xE052) & 1) != 0;

    if (!Active)
        return;

    if (Adapter->PatchAroundOob)
        RtlAcquireOobMutex(Adapter);
    if (Profile->PatchAroundPowerSave)
        RtlPhyPatchRequest(Adapter);

    if (Mode == 1)
        RtlEriUpdate(Adapter, 4, 0x1E8, 0xFF00FFFF, 0);
    else
        RtlMcuWrite(Adapter, 0xE052, RtlMcuRead(Adapter, 0xE052) & 0xFFFE);

    if (Mode == 4)
    {
        RtlPhyWrite(Adapter, MII_PAGE, 0xA43);
        RtlPhyUpdate(Adapter, 0x10, 0x8000, 0);
        RtlPhyWrite(Adapter, MII_PAGE, 0);
        RtlPhyWrite(Adapter, MII_PAGE, 0xA44);
        RtlPhyUpdate(Adapter, 0x11, 0x7000, 0);
        RtlPhyWrite(Adapter, MII_PAGE, 0);
    }
    else if (Mode == 5)
    {
        RtlPhyOcpUpdate(Adapter, 0xA442, 0x3000, 0);
        RtlPhyOcpUpdate(Adapter, OCP_PHY_ALDPS, 0x8000, 0);
    }
    else if (Mode != 3)
    {
        RtlPhyWrite(Adapter, MII_PAGE, 0xA42);
        RtlPhyUpdate(Adapter, 0x16, 2, 0);
        RtlPhyWrite(Adapter, MII_PAGE, 0);
    }

    if (Profile->PatchAroundPowerSave)
        RtlPhyPatchRelease(Adapter);
    if (Adapter->PatchAroundOob)
        RtlReleaseOobMutex(Adapter);
}

static
VOID
RtlWaitOobFlag(
    _In_ PRTL_ADAPTER Adapter,
    _In_ USHORT Bit,
    _In_ BOOLEAN WaitSet)
{
    ULONG Try;

    for (Try = 0; Try < 200; Try++)
    {
        KeStallExecutionProcessor(50);
        if (((RtlEriRead(Adapter, 2, 0, 0x1AE, 0) & Bit) != 0) == WaitSet)
            break;
    }
}

/**
 * @brief Takes the NIC from the firmware and turns off what a polled
 * debugger link cannot use: wake events, ASPM, EEE and PHY power saving.
 */
VOID
RtlPrepareHardware(
    _In_ PRTL_ADAPTER Adapter)
{
    const RTL_CHIP_PROFILE *Profile = Adapter->Profile;
    USHORT Reg;
    UCHAR Byte = 0;
    UCHAR Value;

    RtlTakeOverFromDash(Adapter, TRUE);
    if (Adapter->DashEnabled)
    {
        RtlDashPcieBridge(Adapter, TRUE);
        if (RTL_CHIP_IN(Adapter, 73, 74))
            RtlDashResetOob(Adapter);
    }

    if (Adapter->DashType == 2 || Adapter->DashType == 3)
    {
        RtlDashStopTx(Adapter);
        RtlDashStopRx(Adapter);
    }

    switch (Profile->LedRuntimeMode)
    {
        case 0:
            break;
        case 3:
            RtlMcuUpdate(Adapter, 0xEA1C, 4, 0);
            break;
        case 4:
            RtlMcuUpdate(Adapter, 0xEA1C, 0x304, 0);
            break;
        default:
            RtlEriUpdate(Adapter, 4, 0x2FC, 0xFFFFFFFB, 0);
            break;
    }

    if (Profile->IsPciExpress && RtlReadPci(Adapter, &Byte, 0x80, sizeof(Byte)) == sizeof(Byte))
    {
        Byte &= 0xF8;
        RtlWritePci(Adapter, &Byte, 0x80, sizeof(Byte));
    }

    if (Profile->WakeCleanup)
    {
        RtlClearConfigBits(Adapter, 5, 1);
        if (Profile->WakeCleanupMode == 2)
            RtlWrite8(Adapter, 0x34, RtlRead8(Adapter, 0x34) & 0xF7);
        else
            RtlClearConfigBits(Adapter, 2, 0x80);
        RtlWrite8(Adapter, CONFIG_F1, RtlRead8(Adapter, CONFIG_F1) & 0x7F);
    }

    if (Profile->ClearD3Bit7)
        RtlWrite8(Adapter, CONFIG_D3, RtlRead8(Adapter, CONFIG_D3) & 0x7F);

    if (Adapter->SgmiiMode == 1)
    {
        RtlMcuWrite(Adapter, 0xEB00, 2);
        RtlMcuUpdate(Adapter, 0xEB16, 0, 2);
    }

    /* Interrupt mapping of the 2.5G and faster parts back to the default */
    if (Profile->InterruptMode >= 2)
    {
        Value = RtlRead8(Adapter, 0x34);
        if (Profile->InterruptMode >= 4 && Profile->InterruptMode <= 6)
            Value &= 0xDE;
        else if (Profile->InterruptMode <= 3)
            Value &= 0xFE;
        RtlWrite8(Adapter, 0x34, Value);
    }

    if (Profile->F4F2Mode == 1)
        RtlWrite8(Adapter, CONFIG_F4, RtlRead8(Adapter, CONFIG_F4) & 0xFC);
    else if (Profile->F4F2Mode == 2)
        RtlWrite8(Adapter, CONFIG_F2, RtlRead8(Adapter, CONFIG_F2) & 0xF8);

    if (Profile->ClearMiscF2Bit3)
        RtlWrite8(Adapter, CONFIG_F2, RtlRead8(Adapter, CONFIG_F2) & 0xF7);

    /* Clock request */
    if (Profile->ClockRequestMode)
    {
        if (Profile->ClockRequestMode == 7)
        {
            RtlMcuWrite(Adapter, 0xE032, RtlMcuRead(Adapter, 0xE032) & 0xFFFC);
        }
        else
        {
            Reg = RTL_CHIP_IN(Adapter, 32, 33) ? 0xC0 : 0x3F2;
            RtlEriUpdate(Adapter, 2, Reg, 0xFFFC, 0);
        }

        Value = RtlReadConfigByte(Adapter, 0x99) & 0x9B;
        RtlWriteConfigByte(Adapter, 0x99, Value);
    }

    /* ASPM */
    if (Profile->AspmMode)
    {
        if (Profile->AspmMode == 3 || Profile->AspmMode == 4)
            RtlMcuWrite(Adapter, 0xE092, RtlMcuRead(Adapter, 0xE092) & 0xFF00);
        else if (Profile->AspmMode <= 2)
            RtlEriUpdate(Adapter, 1, 0x1E2, 0xFB, 0);

        if (Profile->AspmConfigOffset)
        {
            Value = RtlReadConfigByte(Adapter, Profile->AspmConfigOffset) & 0xFC;
            RtlWriteConfigByte(Adapter, Profile->AspmConfigOffset, Value);
        }
    }

    if (Profile->ClearConfig3Bit1)
        RtlClearConfigBits(Adapter, 3, 2);

    if (Profile->PhyC41Fix == 1)
    {
        if (RtlPhyMappedRead(Adapter, 0xC41, 0x13) != 0x500)
        {
            RtlPhyPatchRequest(Adapter);
            RtlPhyMappedWrite(Adapter, 0xC41, 0x13, 0);
            RtlPhyMappedWrite(Adapter, 0xC41, 0x13, 0x500);
            RtlPhyWrite(Adapter, MII_PAGE, 0);
            RtlPhyPatchRelease(Adapter);
        }
    }
    else if (Profile->PhyC41Fix == 2)
    {
        if (RtlPhyOcpRead(Adapter, 0xC416) != 0x500)
        {
            RtlPhyPatchRequest(Adapter);
            RtlPhyOcpWrite(Adapter, 0xC416, 0);
            RtlPhyOcpWrite(Adapter, 0xC416, 0x500);
            RtlPhyPatchRelease(Adapter);
        }
    }

    if (Adapter->MaxLinkSpeed >= 2500)
    {
        RtlPhyWrite(Adapter, MII_PAGE, 0xA5B);
        RtlPhyUpdate(Adapter, 0x12, 0x8000, 0);
        RtlPhyWrite(Adapter, MII_PAGE, 0);
    }

    if (Profile->PhyA42Mode == 2)
    {
        RtlPhyOcpUpdate(Adapter, 0xA428, 0x200, 0);
        RtlPhyOcpUpdate(Adapter, 0xA5EA, 1, 0);
        if (Adapter->MaxLinkSpeed >= 5000)
            RtlPhyOcpUpdate(Adapter, 0xA5EA, 2, 0);
    }
    else if (Profile->PhyA42Mode)
    {
        RtlPhyWrite(Adapter, MII_PAGE, 0xA42);
        RtlPhyUpdate(Adapter, 0x14, 0x200, 0);
        RtlPhyWrite(Adapter, MII_PAGE, 0);
    }

    if (Profile->PhyStateMode == 1)
        RtlMcuWrite(Adapter, 0xD400, RtlMcuRead(Adapter, 0xD400) & 0xFFFE);
    else if (Profile->PhyStateMode == 2 || Profile->PhyStateMode == 3)
        RtlMcuWrite(Adapter, 0xD40A, RtlMcuRead(Adapter, 0xD40A) & 0xFFEF);

    if (Profile->McuE63EReset)
    {
        Reg = RtlMcuRead(Adapter, 0xE63E);
        RtlMcuWrite(Adapter, 0xE63E, Reg & 0xFFF1);
        RtlMcuWrite(Adapter, 0xE63E, (Reg & 0xFFF1) | 1);
        RtlMcuWrite(Adapter, 0xE63E, Reg & 0xFFF0);
        RtlMcuWrite(Adapter, 0xC094, 0);
        RtlMcuWrite(Adapter, 0xC09E, 0);
    }

    if (Profile->Eri1D0Mode == 1)
        RtlEriUpdate(Adapter, 4, 0x1D0, 0xFFFF0000, 0);
    else if (Profile->Eri1D0Mode == 2)
        RtlEriUpdate(Adapter, 4, 0x1D0, 0xFFFFFFFD, 0);
    else if (Profile->Eri1D0Mode == 3)
        RtlMcuUpdate(Adapter, 0xE080, 2, 0);

    RtlDisableEee(Adapter);
    RtlDisablePowerSave(Adapter);

    if (Profile->LtrMode == 2)
        RtlEriWrite(Adapter, 2, 0, 0xC0, 0, 0);
    else if (Profile->LtrMode > 2)
        RtlWrite16(Adapter, PCI_CTRL_8125, RtlRead16(Adapter, PCI_CTRL_8125) & 0xFFE3);

    if (Profile->Eri0B8Mode)
    {
        if (Profile->Eri0B8Mode <= 2)
            RtlEriWrite(Adapter, 4, 0, 0xB8, 0, 0);
        else
            RtlWrite32(Adapter, LTR_CTRL_8125, 0);
    }

    if (Profile->EriBeBit0)
        RtlEriUpdate(Adapter, 2, 0xBE, 0xFFFE, 0);

    if (Profile->ClearD0Bit7)
        RtlWrite8(Adapter, MISC_1, RtlRead8(Adapter, MISC_1) & 0x7F);

    if (Profile->D0F2Bit6Mode == 1 || Profile->D0F2Bit6Mode == 2)
        RtlWrite8(Adapter, MISC_1, RtlRead8(Adapter, MISC_1) & 0xBF);
    if (Profile->D0F2Bit6Mode == 2 || Profile->D0F2Bit6Mode == 3)
        RtlWrite8(Adapter, CONFIG_F2, RtlRead8(Adapter, CONFIG_F2) & 0xBF);

    if (Profile->PhyBcdMode == 1)
    {
        RtlRunSteps(Adapter, RtlPhyBcdTune);
    }
    else if (Profile->PhyBcdMode == 2)
    {
        RtlPhyWrite(Adapter, MII_PAGE, 0xA44);
        RtlPhyUpdate(Adapter, 0x11, 0x80, 0);
        RtlPhyWrite(Adapter, MII_PAGE, 0);
    }

    RtlDisableAldps(Adapter);

    if (Profile->OobHandshake == 1)
    {
        RtlEriWrite(Adapter, 2, 0, 0x1AE, 0x100, 0);
        RtlWaitOobFlag(Adapter, 0x40, TRUE);
        RtlEriWrite(Adapter, 2, 0, 0x1AE, 0x300, 0);
        RtlWaitOobFlag(Adapter, 0x80, TRUE);
        RtlEriWrite(Adapter, 2, 0, 0x1AE, 0x304, 0);
        RtlWaitOobFlag(Adapter, 0x2000, FALSE);
    }

    /* The 8169SC needs its PCI timing set by bus mode */
    if (Adapter->Chip == 6)
    {
        Value = RtlRead8(Adapter, Config2) & 7;
        RtlWrite32(Adapter, OCP_SLOW_KICK, (Value == 1) ? 0xFFFFF : 0xFFF00);
    }
    else if (Adapter->Chip == 7)
    {
        Value = RtlRead8(Adapter, Config2) & 7;
        RtlWrite32(Adapter, OCP_SLOW_KICK, (Value == 1) ? 0x3FFFFF : 0x3FFF00);
    }

    if (RTL_CHIP_IN(Adapter, 45, 52) || RTL_CHIP_IN(Adapter, 77, 84))
    {
        Value = (UCHAR)RtlEriRead(Adapter, 1, 0, 0x1AB, 0);
        RtlEriWrite(Adapter, 1, 0, 0x1AB, Value | 0xFC, 0);
    }
}

VOID
RtlSetupPciConfig(
    _In_ PRTL_ADAPTER Adapter)
{
    UCHAR CsiType = Adapter->Profile->CsiFunction;
    UCHAR Latency = 0;
    UCHAR Value;
    UCHAR CacheLine = 0;
    ULONG Reg;
    ULONG Index;
    BOOLEAN Csi870C = FALSE;

    if (!Adapter->Profile->IsPciExpress && RtlReadPci(Adapter, &Latency, 0x0D, 1) == 1)
    {
        Value = 0x40;
        RtlWritePci(Adapter, &Value, 0x0D, 1);
    }

    if (RTL_CHIP_IN(Adapter, 3, 7) && RtlReadPci(Adapter, &CacheLine, 0x0C, 1) == 1 && !(CacheLine & 0xFB))
    {
        CacheLine = 8;
        RtlWritePci(Adapter, &CacheLine, 0x0C, 1);
    }

    if (Adapter->Chip >= 35)
        Csi870C = TRUE;
    for (Index = 0; RtlCsi870CChips[Index] != 0xFF; Index++)
    {
        if (RtlCsi870CChips[Index] == Adapter->Chip)
            Csi870C = TRUE;
    }

    if (Csi870C)
    {
        Reg = RtlCsiRead(Adapter, (CsiType == 1) ? 2 : (CsiType == 3), 0x870C);
        RtlCsiWriteOwn(Adapter, 0x870C, Reg | 0x3F000000);
    }
    else if (Adapter->Chip == 8 || Adapter->Chip == 9 || Adapter->Chip == 11 || Adapter->Chip == 12)
    {
        RtlCsiWriteOwn(Adapter, 0xF088, 0x21C01);
        RtlCsiWriteOwn(Adapter, 0xF0B0, 0x4000);
    }
}

VOID
RtlClearPme(
    _In_ PRTL_ADAPTER Adapter)
{
    USHORT Status = 0;
    UCHAR Byte = 0;
    ULONG Offset;
    ULONG Pass;

    if (Adapter->Chip == 8 || Adapter->Chip == 9 || RTL_CHIP_IN(Adapter, 11, 13))
    {
        Pass = RtlReadPci(Adapter, &Status, 0x44, 2);
        KeStallExecutionProcessor(1);
        if (Pass == 2)
            RtlWritePci(Adapter, &Status, 0x44, 2);
        return;
    }

    Offset = Adapter->Profile->IsPciExpress ? 0x45 : 0xE1;
    for (Pass = 0; Pass < 2; Pass++)
    {
        if (RtlReadPci(Adapter, &Byte, Offset, 1) == 1)
        {
            KeStallExecutionProcessor(1);
            RtlWritePci(Adapter, &Byte, Offset, 1);
        }
        else
        {
            KeStallExecutionProcessor(1);
        }
        KeStallExecutionProcessor(1);
    }
}

/* Writes the MAC address into the ERI copy the firmware keeps */
static
VOID
RtlMirrorMacToEri(
    _In_ PRTL_ADAPTER Adapter)
{
    UCHAR Mac[6];

    RtlUnlockConfig(Adapter);
    Mac[1] = RtlRead8(Adapter, MAC0 + 1);
    Mac[0] = RtlRead8(Adapter, MAC0 + 0);
    RtlEriWrite(Adapter, 4, 0, 0xF0, ((ULONG)Mac[1] << 24) | ((ULONG)Mac[0] << 16), 0);
    Mac[5] = RtlRead8(Adapter, MAC0 + 5);
    Mac[4] = RtlRead8(Adapter, MAC0 + 4);
    Mac[3] = RtlRead8(Adapter, MAC0 + 3);
    Mac[2] = RtlRead8(Adapter, MAC0 + 2);
    RtlEriWrite(Adapter, 4, 0, 0xF4,
                Mac[2] | ((ULONG)Mac[3] << 8) | ((ULONG)Mac[4] << 16) | ((ULONG)Mac[5] << 24), 0);
    RtlLockConfig(Adapter);
}

static
VOID
RtlPatchFifoThresholds(
    _In_ PRTL_ADAPTER Adapter,
    _In_ UCHAR Low,
    _In_ UCHAR High)
{
    RtlEriWrite(Adapter, 4, 0, 0xC8, 0x80002, 0);
    RtlEriWrite(Adapter, 1, 0, 0xCC, Low, 0);
    RtlEriWrite(Adapter, 1, 0, 0xD0, High, 0);
    RtlEriWrite(Adapter, 4, 0, 0xE8, 0x100006, 0);
}

/* MAC setup of the 2.5G and faster parts */
static
VOID
RtlPatchMcuMac(
    _In_ PRTL_ADAPTER Adapter)
{
    USHORT Value;

    RtlMcuWrite(Adapter, 0xC0AA, 0x7D0);
    RtlMcuWrite(Adapter, 0xC0A6, 0x1B5);
    RtlMcuWrite(Adapter, 0xC01E, 0x5555);
    RtlClearConfigBits(Adapter, 1, 0x10);

    Value = RtlMcuRead(Adapter, 0xEB58);
    RtlMcuWrite(Adapter, 0xEB58, RTL_CHIP_IN(Adapter, 65, 68) ? (Value & 0xFFFC) : (Value & 0xFFFE));

    RtlMcuUpdate(Adapter, 0xE614, 0x700, RTL_CHIP_IN(Adapter, 67, 68) ? 0x200 : 0x100);
    RtlMcuUpdate(Adapter, 0xE63E, 0xC00, 0);
    RtlMcuUpdate(Adapter, 0xE63E, 0x30, (RTL_CHIP_IN(Adapter, 54, 55) || RTL_CHIP_IN(Adapter, 65, 68)) ? 0x20 : 0);

    RtlMcuWrite(Adapter, 0xC0B4, RtlMcuRead(Adapter, 0xC0B4) | 0xC);
    RtlMcuWrite(Adapter, 0xEB6A, (RtlMcuRead(Adapter, 0xEB6A) & 0xFF00) | 0x33);
    RtlMcuWrite(Adapter, 0xEB50, (RtlMcuRead(Adapter, 0xEB50) & 0xFC1F) | 0x40);
    RtlMcuWrite(Adapter, 0xE056, RtlMcuRead(Adapter, 0xE056) & 0xFF0F);
    RtlMcuWrite(Adapter, 0xE040, RtlMcuRead(Adapter, 0xE040) & 0xEFFF);
    RtlMcuWrite(Adapter, 0xE0C0, 0x4000);
    RtlMcuUpdate(Adapter, 0xE052, 8, 0);
    RtlMcuUpdate(Adapter, 0xE052, 0, 0x60);
    RtlMcuUpdate(Adapter, 0xE052, 0x80, 0);
    RtlMcuUpdate(Adapter, 0xC0AC, 0, 0x1F80);
    RtlMcuWrite(Adapter, 0xD430, (RtlMcuRead(Adapter, 0xD430) & 0xF000) | 0x45F);

    if (RTL_CHIP_IN(Adapter, 54, 55))
        RtlWrite8(Adapter, CONFIG_D3, RtlRead8(Adapter, CONFIG_D3) | 1);
}

static
VOID
RtlPatchEriMac(
    _In_ PRTL_ADAPTER Adapter)
{
    RtlEriWrite(Adapter, 4, 0, 0xC8, 0x100002, 0);
    RtlEriWrite(Adapter, 4, 0, 0xE8, 0x100006, 0);
    RtlEriUpdate(Adapter, 4, 0xD4, 0xFFFFFFFF, 0xC00);
    RtlEriUpdate(Adapter, 4, 0x1B0, 0xFFFFEFFF, 0);
}

/* MAC setup of the 8168G, 8168H and 8411B */
static
VOID
RtlPatchPagedMac(
    _In_ PRTL_ADAPTER Adapter)
{
    USHORT Value;

    RtlPatchFifoThresholds(Adapter, 56, 72);
    if (Adapter->Chip != 46)
    {
        if (RTL_CHIP_IN(Adapter, 49, 52))
        {
            RtlEriUpdate(Adapter, 4, 0xDC, 0xFFFFFFFF, 0x10);
            RtlEriUpdate(Adapter, 4, 0xD4, 0xFFFFFFFF, 0x1F00);
        }
        else
        {
            RtlEriUpdate(Adapter, 4, 0xD4, 0xFFFFFFFF, 0x1F80);
        }
    }

    RtlEriUpdate(Adapter, 4, 0x5F0, 0xFFFF0000, 0x4080);
    RtlEriUpdate(Adapter, 4, 0x1B0, 0xFFFFEFFF, 0);

    if (Adapter->Chip == 86)
    {
        RtlMcuWrite(Adapter, 0xD3C0, (RtlMcuRead(Adapter, 0xD3C0) & 0xF000) | 0x3A9);
        RtlMcuWrite(Adapter, 0xD3C2, RtlMcuRead(Adapter, 0xD3C2) & 0xFF00);
        Value = RtlMcuRead(Adapter, 0xD3C4) | 1;
        RtlMcuWrite(Adapter, 0xD3C4, Value);
    }
    else if (RTL_CHIP_IN(Adapter, 49, 52))
    {
        RtlMcuWrite(Adapter, 0xE056, RtlMcuRead(Adapter, 0xE056) & 0xFF0F);
        Value = (RtlMcuRead(Adapter, 0xE0D6) & 0xFE00) | 0x17F;
        RtlMcuWrite(Adapter, 0xE0D6, Value);
    }
}

static
VOID
RtlPatchMacSpecific(
    _In_ PRTL_ADAPTER Adapter)
{
    UCHAR Value;

    if (RTL_CHIP_IN(Adapter, 54, 68) || Adapter->Chip == 1)
    {
        RtlPatchMcuMac(Adapter);
        return;
    }

    if (RTL_CHIP_IN(Adapter, 45, 52) || Adapter->Chip == 86)
    {
        RtlPatchPagedMac(Adapter);
        return;
    }

    if (RTL_CHIP_IN(Adapter, 27, 33))
    {
        RtlWrite8(Adapter, CONFIG_F1, RtlRead8(Adapter, CONFIG_F1) | 0x28);
    }
    else if (RTL_CHIP_IN(Adapter, 80, 84))
    {
        RtlPatchFifoThresholds(Adapter, 47, 95);
        RtlEriUpdate(Adapter, 4, 0xD4, 0xFFFFFFFF, RTL_CHIP_IN(Adapter, 82, 84) ? 0x1F90 : 0x1F80);
        RtlEriWrite(Adapter, 2, 0, 0x5F0, 0x4080, 0);
        RtlEriUpdate(Adapter, 4, 0x1B0, 0xFFFFEFFF, 0);
        RtlEriUpdate(Adapter, 4, 0x2FC, 0xFFFFFFFD, 1);
        RtlMcuWrite(Adapter, 0xE056, (RtlMcuRead(Adapter, 0xE056) & 0xFF0F) | 0x70);
        RtlMcuWrite(Adapter, 0xEA80, 3);
        RtlMcuWrite(Adapter, 0xD420, (RtlMcuRead(Adapter, 0xD420) & 0xF000) | 0x47F);
        if (Adapter->PatchAroundOob)
            RtlAcquireOobMutex(Adapter);
        RtlMcuWrite(Adapter, 0xE052, RtlMcuRead(Adapter, 0xE052) & 0xFFF7);
        if (Adapter->PatchAroundOob)
            RtlReleaseOobMutex(Adapter);
    }
    else if (RtlChipInList(Adapter, RtlMacMirrorChips))
    {
        RtlPatchEriMac(Adapter);
    }
    else if (RTL_CHIP_IN(Adapter, 77, 79))
    {
        RtlPatchFifoThresholds(Adapter, 47, 95);
        RtlEriUpdate(Adapter, 4, 0xD4, 0xFFFFFFFF, 0x1F80);
        if (Adapter->PatchAroundOob)
            RtlAcquireOobMutex(Adapter);
        RtlEriUpdate(Adapter, 4, 0x5F0, 0xFFFF0000, 0x4080);
        if (Adapter->PatchAroundOob)
            RtlReleaseOobMutex(Adapter);
    }
    else if (RTL_CHIP_IN(Adapter, 39, 40))
    {
        Value = RtlRead8(Adapter, CONFIG_F3);
        RtlWrite8(Adapter, CONFIG_F3, Value | 0x20);
        RtlWrite8(Adapter, CONFIG_F3, Value & 0xDF);
        RtlClearConfigBits(Adapter, 5, 8);
    }
    else if (Adapter->Chip == 15 || Adapter->Chip == 69)
    {
        RtlWrite8(Adapter, DBG_REG, 0xF8);
    }
    else if (Adapter->Chip == 38)
    {
        Value = RtlRead8(Adapter, CONFIG_F3);
        RtlWrite8(Adapter, CONFIG_F3, Value | 0x20);
        RtlWrite8(Adapter, CONFIG_F3, Value & 0xDF);
    }
    else if (RTL_CHIP_IN(Adapter, 41, 42))
    {
        RtlMirrorMacToEri(Adapter);
        RtlPatchEriMac(Adapter);
    }
    else if (Adapter->Chip == 87)
    {
        RtlEriWrite(Adapter, 4, 0, 0xC8, 2, 0);
        RtlEriWrite(Adapter, 4, 0, 0xE8, 6, 0);
        RtlEriUpdate(Adapter, 4, 0xD4, 0xFFFFFFFF, 0xC00);
    }
}

/**
 * @brief Chip specific MAC fixups run after every reset.
 */
NTSTATUS
RtlPatchHardware(
    _In_ PRTL_ADAPTER Adapter)
{
    const RTL_CHIP_PROFILE *Profile = Adapter->Profile;
    USHORT Mcu;
    ULONG Eri;
    ULONG Low;
    USHORT High;

    if (RTL_CHIP_IN(Adapter, 37, 40))
        RtlWrite8(Adapter, CONFIG_F3, RtlRead8(Adapter, CONFIG_F3) | 4);

    /* Pulse the MAC power management enable */
    if (RTL_CHIP_IN(Adapter, 54, 68) || Adapter->Chip == 1)
    {
        Mcu = RtlMcuRead(Adapter, 0xC0B4) & 0xFFFE;
        RtlMcuWrite(Adapter, 0xC0B4, Mcu);
        RtlMcuWrite(Adapter, 0xC0B4, Mcu | 1);
    }
    else if (RtlChipInList(Adapter, RtlEriDcChips))
    {
        Eri = RtlEriRead(Adapter, 4, 0, 0xDC, 0) & 0xFFFFFFFE;
        RtlEriWrite(Adapter, 4, 0, 0xDC, Eri, 0);
        RtlEriWrite(Adapter, 4, 0, 0xDC, Eri | 1, 0);
    }

    if (RTL_CHIP_IN(Adapter, 23, 31))
        RtlWrite8(Adapter, DBG_REG, RtlRead8(Adapter, DBG_REG) | 2);
    else if (RTL_CHIP_IN(Adapter, 35, 37))
        RtlWrite8(Adapter, DBG_REG, RtlRead8(Adapter, DBG_REG) | 0x82);

    if (RTL_CHIP_IN(Adapter, 25, 26))
        RtlWrite8(Adapter, CONFIG_F4, RtlRead8(Adapter, CONFIG_F4) | 8);
    if (Adapter->Chip == 25)
        RtlWrite8(Adapter, CONFIG_F5, RtlRead8(Adapter, CONFIG_F5) | 4);
    if (RTL_CHIP_IN(Adapter, 75, 76))
        RtlWrite8(Adapter, CONFIG_D2, RtlRead8(Adapter, CONFIG_D2) | 2);

    if (RtlChipInList(Adapter, RtlConfig4Bit2Chips))
    {
        RtlClearConfigBits(Adapter, 3, 4);
        RtlClearConfigBits(Adapter, 4, 2);
    }
    else if (RTL_CHIP_IN(Adapter, 38, 40))
    {
        RtlClearConfigBits(Adapter, 3, 4);
        RtlClearConfigBits(Adapter, 4, 1);
    }
    else if (Adapter->Chip == 9 || Adapter->Chip == 12)
    {
        RtlClearConfigBits(Adapter, 4, 1);
    }
    else if (Adapter->Chip == 10)
    {
        RtlClearConfigBits(Adapter, 4, 1);
        RtlClearConfigBits(Adapter, 4, 4);
    }

    RtlPatchMacSpecific(Adapter);

    if (Profile->MirrorMacAddress)
    {
        Low = RtlRead8(Adapter, MAC0 + 3) << 8;
        Low = (Low | RtlRead8(Adapter, MAC0 + 2)) << 8;
        Low = (Low | RtlRead8(Adapter, MAC0 + 1)) << 8;
        Low |= RtlRead8(Adapter, MAC0 + 0);
        RtlWrite32(Adapter, OCPAR, Low);
        High = RtlRead8(Adapter, MAC0 + 5) << 8;
        High |= RtlRead8(Adapter, MAC0 + 4);
        RtlWrite16(Adapter, GPHY_OCP, High);
    }

    if (RtlChipInList(Adapter, RtlGigaWakeChips) && Adapter->KdNet->LinkSpeed == 1000)
    {
        RtlPhyWrite(Adapter, MII_PAGE, 1);
        RtlPhyWrite(Adapter, 0x10, 0xF01B);
        RtlPhyWrite(Adapter, MII_PAGE, 0);
    }

    return STATUS_SUCCESS;
}
