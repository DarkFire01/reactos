/*
 * PROJECT:     ReactOS Realtek KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     PHY bring up, PHY patch loading and link negotiation
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdrtl.h"

#define RTL_PATCH_POLLS             1000
#define RTL_PHY_RESET_POLLS         500000
#define RTL_ANEG_POLLS              400000
#define RTL_LINK_POLLS              100000
#define RTL_LINK_SETTLE_US          2000000

extern const RTL_STEP *const RtlPatchConfigSteps[RTL_CHIP_COUNT];
extern const RTL_STEP RtlPatchSteps8168E3[];
extern const RTL_STEP RtlPatchSteps8168E4[];
extern const RTL_STEP RtlPatchSteps81252[];
extern const RTL_STEP RtlPatchSteps81253[];

/* Chips whose PHY uses the paged 8168G style patch interface */
static const UCHAR RtlPagedPhyChips[] = { 45, 46, 47, 48, 49, 50, 51, 52, 77, 78, 79, 80, 81, 82, 83, 84, 86, 0 };

/* Chips keeping the patch version at PHY page 0xA43 */
static const UCHAR RtlPatchVersionA43Chips[] = { 45, 48, 49, 50, 51, 52, 77, 78, 79, 80, 81, 82, 83, 84, 86, 0 };

/* Chips keeping the patch version behind PHY page 5 register 0x8B30 */
static const UCHAR RtlPatchVersion8B30Chips[] = { 41, 42, 43, 44, 85, 0 };

static const UCHAR RtlAldpsBeforePatchChips[] = { 27, 28, 29, 30, 31, 32, 33, 87, 0 };

static const UCHAR RtlPowerUpPlainChips[] =
{
    3, 4, 5, 6, 7, 11, 12, 13, 14, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34,
    38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61,
    62, 63, 64, 65, 66, 67, 68, 77, 78, 79, 80, 81, 82, 83, 84, 85, 86, 87, 0
};

static const UCHAR RtlPowerUpPage0EChips[] = { 8, 9, 10, 15, 16, 17, 18, 35, 36, 37, 69, 70, 71, 72, 73, 74, 75, 76, 0 };

/* FUNCTIONS ******************************************************************/

/**
 * @brief Asks the PHY to stop its microcontroller so patch RAM can be written.
 *
 * @return FALSE when the PHY never acknowledged the request.
 */
BOOLEAN
RtlPhyPatchRequest(
    _In_ PRTL_ADAPTER Adapter)
{
    USHORT Count = 0;
    USHORT Value;

    if (RtlChipInList(Adapter, RtlPagedPhyChips))
    {
        RtlPhyWrite(Adapter, MII_PAGE, 0xB82);
        RtlPhyUpdate(Adapter, 0x10, 0, 0x10);
        RtlPhyWrite(Adapter, MII_PAGE, 0);
        RtlPhyWrite(Adapter, MII_PAGE, 0xB80);
        do
        {
            Value = RtlPhyRead(Adapter, 0x10);
            KeStallExecutionProcessor(100);
            Count++;
        } while (!(Value & 0x40) && Count < RTL_PATCH_POLLS);
        RtlPhyWrite(Adapter, MII_PAGE, 0);
        return (Value & 0x40) || Count != RTL_PATCH_POLLS;
    }

    if (RTL_CHIP_IN(Adapter, 54, 68))
    {
        RtlPhyOcpUpdate(Adapter, OCP_PHY_PATCH_CTRL, 0, 0x10);
        for (;;)
        {
            Value = RtlPhyOcpRead(Adapter, OCP_PHY_PATCH_STATE);
            KeStallExecutionProcessor(100);
            if (Value & 0x40)
                break;
            if (++Count >= RTL_PATCH_POLLS)
                return FALSE;
        }
    }

    return TRUE;
}

BOOLEAN
RtlPhyPatchRelease(
    _In_ PRTL_ADAPTER Adapter)
{
    USHORT Count = 0;
    USHORT Value;

    if (RtlChipInList(Adapter, RtlPagedPhyChips))
    {
        RtlPhyWrite(Adapter, MII_PAGE, 0xB82);
        RtlPhyUpdate(Adapter, 0x10, 0x10, 0);
        RtlPhyWrite(Adapter, MII_PAGE, 0xB80);
        do
        {
            Value = RtlPhyRead(Adapter, 0x10);
            KeStallExecutionProcessor(100);
            Count++;
        } while ((Value & 0x40) && Count < RTL_PATCH_POLLS);
        RtlPhyWrite(Adapter, MII_PAGE, 0);
        return !(Value & 0x40) || Count != RTL_PATCH_POLLS;
    }

    if (RTL_CHIP_IN(Adapter, 54, 68))
    {
        RtlPhyOcpUpdate(Adapter, OCP_PHY_PATCH_CTRL, 0x10, 0);
        for (;;)
        {
            Value = RtlPhyOcpRead(Adapter, OCP_PHY_PATCH_STATE);
            KeStallExecutionProcessor(100);
            if (!(Value & 0x40))
                break;
            if (++Count >= RTL_PATCH_POLLS)
                return FALSE;
        }
    }

    return TRUE;
}

static
VOID
RtlPhyPatchKey(
    _In_ PRTL_ADAPTER Adapter)
{
    static const USHORT Keys[] = { 0x8600, 0x8601, 0x3700, 0x3701 };

    if (!RTL_CHIP_IN(Adapter, 54, 57))
        return;

    RtlPhyOcpWrite(Adapter, OCP_PHY_INDEX, 0x8024);
    RtlPhyOcpWrite(Adapter, OCP_PHY_DATA, Keys[Adapter->Chip - 54]);
    RtlPhyOcpWrite(Adapter, OCP_PHY_INDEX, OCP_PHY_PATCH_KEY);
    RtlPhyOcpWrite(Adapter, OCP_PHY_DATA, 1);
}

static
VOID
RtlPhyPatchUnkey(
    _In_ PRTL_ADAPTER Adapter)
{
    if (!RTL_CHIP_IN(Adapter, 54, 57))
        return;

    RtlPhyOcpWrite(Adapter, OCP_PHY_INDEX, 0);
    RtlPhyOcpWrite(Adapter, OCP_PHY_DATA, 0);
    RtlPhyOcpUpdate(Adapter, OCP_PHY_PATCH_KEY, 1, 0);
    RtlPhyOcpWrite(Adapter, OCP_PHY_INDEX, 0x8024);
    RtlPhyOcpWrite(Adapter, OCP_PHY_DATA, 0);
}

/* Writes an address/value list into the PHY OCP space */
static
VOID
RtlLoadFirmware(
    _In_ PRTL_ADAPTER Adapter,
    _In_ const RTL_FIRMWARE *Firmware)
{
    ULONG Index;

    if (Firmware->Count & 1)
        return;

    for (Index = 0; Index < Firmware->Count; Index += 2)
    {
        if (Firmware->Words[Index] == 0xFFFF && Firmware->Words[Index + 1] == 0xFFFF)
            break;
        RtlPhyOcpWrite(Adapter, Firmware->Words[Index], Firmware->Words[Index + 1]);
    }
}

/* Calibration copies of the 8168G and 8168H, and the 8125A analog trim */
static
VOID
RtlRunHook(
    _In_ PRTL_ADAPTER Adapter,
    _In_ UCHAR Hook)
{
    USHORT First, Second, Value, Spread;
    USHORT Trim[4];
    USHORT Lane[8];
    ULONG Index;

    switch (Hook)
    {
        case 1:
            First = RtlPhyRead(Adapter, 0x10);
            RtlPhyWrite(Adapter, MII_PAGE, 0xBCC);
            RtlPhyUpdate(Adapter, 0x12, 0x8000, 0);
            RtlPhyUpdate(Adapter, 0x12, 0, ~((First & 0x1FF) << 7) & 0x8000);
            RtlPhyWrite(Adapter, MII_PAGE, 0xA46);
            Second = RtlPhyRead(Adapter, 0x13) & 0x100;
            RtlPhyWrite(Adapter, MII_PAGE, 0xC41);
            RtlPhyUpdate(Adapter, 0x15, 2, 0);
            RtlPhyUpdate(Adapter, 0x15, 0, Second ? 2 : 0);
            break;

        case 2:
            First = RtlPhyRead(Adapter, 0x13);
            Second = RtlPhyRead(Adapter, 0x12);
            Value = ~(((4 * (First & 0x3FFF)) | (Second >> 14)) ^ 0xFFF8);
            RtlPhyWrite(Adapter, MII_PAGE, 0xA43);
            for (Index = 0; Index < 4; Index++)
            {
                RtlPhyWrite(Adapter, 0x13, (USHORT)(0x827A + Index));
                RtlPhyUpdate(Adapter, 0x14, 0xF000, (Value & 0xF) << 12);
            }
            break;

        case 3:
            Value = RtlPhyRead(Adapter, 0x16) & 0xF;
            RtlPhyWrite(Adapter, MII_PAGE, 0xBCD);
            Spread = (Value > 3) ? (Value - 3) : 0;
            RtlPhyWrite(Adapter, 0x17, Spread | (Spread << 4) | (Spread << 8) | (Spread << 12));
            break;

        case 4:
            /* Reverse the four trim slots */
            for (Index = 0; Index < 4; Index++)
            {
                RtlPhyOcpUpdate(Adapter, 0xD068, 0x18, (USHORT)(Index << 3));
                Trim[Index] = RtlPhyOcpRead(Adapter, 0xD06A);
            }
            for (Index = 0; Index < 4; Index++)
            {
                RtlPhyOcpUpdate(Adapter, 0xD068, 0x18, (USHORT)(Index << 3));
                RtlPhyOcpUpdate(Adapter, 0xD06A, 0x7FF, Trim[3 - Index] & 0x7FF);
            }

            /* Each register is read twice, then the pairs are swapped */
            for (Index = 0; Index < 8; Index++)
                Lane[Index] = RtlPhyOcpRead(Adapter, (USHORT)((Index < 4 ? 0xBD5A : 0xBC18) + 2 * ((Index & 3) >> 1)));

            RtlPhyOcpUpdate(Adapter, 0xBD5A, 0x1F, (Lane[3] >> 8) & 0x1F);
            RtlPhyOcpUpdate(Adapter, 0xBD5A, 0x1F00, (Lane[2] & 0x1F) << 8);
            RtlPhyOcpUpdate(Adapter, 0xBD5C, 0x1F, (Lane[1] >> 8) & 0x1F);
            RtlPhyOcpUpdate(Adapter, 0xBD5C, 0x1F00, (Lane[0] & 0x1F) << 8);
            RtlPhyOcpUpdate(Adapter, 0xBC18, 0x1F, (Lane[7] >> 8) & 0x1F);
            RtlPhyOcpUpdate(Adapter, 0xBC18, 0x1F00, (Lane[6] & 0x1F) << 8);
            RtlPhyOcpUpdate(Adapter, 0xBC1A, 0x1F, (Lane[5] >> 8) & 0x1F);
            RtlPhyOcpUpdate(Adapter, 0xBC1A, 0x1F00, (Lane[4] & 0x1F) << 8);
            break;
    }
}

static
BOOLEAN
RtlStepTest(
    _In_ PRTL_ADAPTER Adapter,
    _In_ const RTL_STEP *Step)
{
    ULONG Source;

    if (Step->Reg == RTL_STEP_SOURCE_FLAGS)
    {
        Source = Adapter->StepFlags;
        if (Adapter->PhyPatchLoaded)
            Source |= RTL_STEP_FLAG_RAM_CODE;
    }
    else if (Step->Reg == RTL_STEP_SOURCE_SAVED_HIGH)
        Source = Adapter->StepValue >> 16;
    else
        Source = Adapter->StepValue;

    return ((Source & Step->Mask) == Step->Value) == (Step->Op == RTL_STEP_IF_EQ);
}

/**
 * @brief Walks a step table until its RTL_STEP_END entry.
 */
VOID
RtlRunSteps(
    _In_ PRTL_ADAPTER Adapter,
    _In_opt_ const RTL_STEP *Steps)
{
    const RTL_STEP *Step;
    USHORT Value;
    ULONG Count;

    if (!Steps)
        return;

    for (Step = Steps; Step->Op != RTL_STEP_END; Step++)
    {
        switch (Step->Op)
        {
            case RTL_STEP_PHY_WRITE:
                RtlPhyWrite(Adapter, Step->Reg, Step->Value);
                break;
            case RTL_STEP_PHY_UPDATE:
                RtlPhyWrite(Adapter, Step->Reg, (RtlPhyRead(Adapter, Step->Reg) & Step->Mask) | Step->Value);
                break;
            case RTL_STEP_PHY_READ:
                Adapter->StepValue = RtlPhyRead(Adapter, Step->Reg);
                break;
            case RTL_STEP_PHY_WRITE_SAVED:
                RtlPhyWrite(Adapter, Step->Reg, (USHORT)((Adapter->StepValue & Step->Mask) | Step->Value));
                break;
            case RTL_STEP_PHY_WRITE_TUNE:
                RtlPhyWrite(Adapter, Step->Reg, Adapter->EfuseTuneValue);
                break;
            case RTL_STEP_OCP_WRITE:
                RtlPhyOcpWrite(Adapter, Step->Addr, Step->Value);
                break;
            case RTL_STEP_OCP_UPDATE:
                RtlPhyOcpWrite(Adapter, Step->Addr, (RtlPhyOcpRead(Adapter, Step->Addr) & Step->Mask) | Step->Value);
                break;
            case RTL_STEP_OCP_READ:
                Adapter->StepValue = RtlPhyOcpRead(Adapter, Step->Addr);
                break;
            case RTL_STEP_EPHY_WRITE:
                RtlEphyWrite(Adapter, Step->Reg, Step->Value);
                break;
            case RTL_STEP_EPHY_UPDATE:
                Value = RtlEphyRead(Adapter, Step->Reg);
                RtlEphyWrite(Adapter, Step->Reg, (Value & Step->Mask) | Step->Value);
                break;
            case RTL_STEP_EPHY_READ:
                Adapter->StepValue = RtlEphyRead(Adapter, Step->Reg);
                break;
            case RTL_STEP_MCU_UPDATE:
                RtlMcuWrite(Adapter, Step->Addr, (RtlMcuRead(Adapter, Step->Addr) & Step->Mask) | Step->Value);
                break;
            case RTL_STEP_PHY_IO_WRITE:
                RtlPhyIoWrite(Adapter, Step->Reg, Step->Value);
                break;
            case RTL_STEP_MMIO_READ8:
                Adapter->StepValue = RtlRead8(Adapter, Step->Addr);
                break;
            case RTL_STEP_MMIO_READ32:
                Adapter->StepValue = RtlRead32(Adapter, Step->Addr);
                break;
            case RTL_STEP_MMIO_WRITE16:
                RtlWrite16(Adapter, Step->Addr, Step->Value);
                break;
            case RTL_STEP_MMIO_UPDATE8:
                RtlWrite8(Adapter, Step->Addr, (UCHAR)((RtlRead8(Adapter, Step->Addr) & Step->Mask) | Step->Value));
                break;
            case RTL_STEP_EFUSE_READ:
                Adapter->StepValue = RtlEfuseRead(Adapter, Step->Addr);
                break;
            case RTL_STEP_STALL:
                KeStallExecutionProcessor(((ULONG)Step->Mask << 16) | Step->Value);
                break;
            case RTL_STEP_STALL_PAIRS:
                for (Count = 0; Count < Step->Addr; Count++)
                {
                    KeStallExecutionProcessor(50);
                    KeStallExecutionProcessor(50);
                }
                break;
            case RTL_STEP_WAIT_PHY_EQ:
            case RTL_STEP_WAIT_PHY_NE:
                for (Count = 0; Count < Step->Addr; Count++)
                {
                    Value = RtlPhyRead(Adapter, Step->Reg);
                    KeStallExecutionProcessor(50);
                    KeStallExecutionProcessor(50);
                    if (((Value & Step->Mask) == Step->Value) == (Step->Op == RTL_STEP_WAIT_PHY_EQ))
                        break;
                }
                break;
            case RTL_STEP_PATCH_REQUEST:
                RtlPhyPatchRequest(Adapter);
                break;
            case RTL_STEP_PATCH_RELEASE:
                RtlPhyPatchRelease(Adapter);
                break;
            case RTL_STEP_PATCH_KEY:
                RtlPhyPatchKey(Adapter);
                break;
            case RTL_STEP_PATCH_UNKEY:
                RtlPhyPatchUnkey(Adapter);
                break;
            case RTL_STEP_TGPHY_ACK:
                if (Adapter->Chip == 68)
                {
                    RtlPhyOcpWrite(Adapter, 0xA4D2, 0);
                    RtlPhyOcpRead(Adapter, 0xA4D4);
                }
                break;
            case RTL_STEP_HOOK:
                RtlRunHook(Adapter, Step->Reg);
                break;
            case RTL_STEP_FIRMWARE:
                RtlLoadFirmware(Adapter, &RtlFirmwareTable[Step->Addr]);
                break;
            case RTL_STEP_IF_EQ:
            case RTL_STEP_IF_NE:
                if (!RtlStepTest(Adapter, Step))
                    Step += Step->Addr;
                break;
            case RTL_STEP_SKIP:
                Step += Step->Addr;
                break;
        }
    }
}

/* Patch version bookkeeping **************************************************/

static
VOID
RtlSelectPatchVersionReg(
    _In_ PRTL_ADAPTER Adapter,
    _Out_ PUCHAR DataReg)
{
    if (RtlChipInList(Adapter, RtlPatchVersionA43Chips))
    {
        RtlPhyWrite(Adapter, MII_PAGE, 0xA43);
        RtlPhyWrite(Adapter, 0x13, 0x801E);
        *DataReg = 0x14;
        return;
    }

    RtlPhyWrite(Adapter, MII_PAGE, 5);
    RtlPhyWrite(Adapter, 5, RtlChipInList(Adapter, RtlPatchVersion8B30Chips) ? 0x8B30 : 0x8B60);
    *DataReg = 6;
}

static
BOOLEAN
RtlHasPatchVersionReg(
    _In_ PRTL_ADAPTER Adapter)
{
    return RtlChipInList(Adapter, RtlPatchVersionA43Chips) ||
           RtlChipInList(Adapter, RtlPatchVersion8B30Chips) ||
           RTL_CHIP_IN(Adapter, 38, 40);
}

/**
 * @brief Compares the patch version the PHY reports with the one we carry.
 */
BOOLEAN
RtlCheckPhyPatchVersion(
    _In_ PRTL_ADAPTER Adapter)
{
    UCHAR DataReg;

    if (!Adapter->Profile->HasPhyPatch || Adapter->UnknownChip)
        return FALSE;

    if (RTL_CHIP_IN(Adapter, 54, 68))
    {
        RtlPhyOcpWrite(Adapter, OCP_PHY_INDEX, 0x801E);
        Adapter->LoadedPatchVersion = RtlPhyOcpRead(Adapter, OCP_PHY_DATA);
        return Adapter->LoadedPatchVersion == Adapter->PhyPatchVersion;
    }

    if (!RtlHasPatchVersionReg(Adapter))
        return FALSE;

    RtlSelectPatchVersionReg(Adapter, &DataReg);
    Adapter->LoadedPatchVersion = RtlPhyRead(Adapter, DataReg);
    RtlPhyWrite(Adapter, MII_PAGE, 0);
    return Adapter->LoadedPatchVersion == Adapter->PhyPatchVersion;
}

static
VOID
RtlWritePhyPatchVersion(
    _In_ PRTL_ADAPTER Adapter)
{
    UCHAR DataReg;

    if (RTL_CHIP_IN(Adapter, 54, 68))
    {
        RtlPhyOcpWrite(Adapter, OCP_PHY_INDEX, 0x801E);
        RtlPhyOcpWrite(Adapter, OCP_PHY_DATA, Adapter->PhyPatchVersion);
    }
    else if (RtlHasPatchVersionReg(Adapter))
    {
        RtlSelectPatchVersionReg(Adapter, &DataReg);
        RtlPhyWrite(Adapter, DataReg, Adapter->PhyPatchVersion);
        RtlPhyWrite(Adapter, MII_PAGE, 0);
    }

    Adapter->LoadedPatchVersion = Adapter->PhyPatchVersion;
    RtlPhyWrite(Adapter, MII_PAGE, 0);
}

/* Loads the PHY microcode patch the chip needs */
static
VOID
RtlLoadPhyPatch(
    _In_ PRTL_ADAPTER Adapter)
{
    const RTL_STEP *Steps;

    if (!Adapter->Profile->HasPhyPatch)
        return;

    if (RtlChipInList(Adapter, RtlAldpsBeforePatchChips))
        RtlDisableAldps(Adapter);

    RtlPhyWrite(Adapter, MII_PAGE, 0);

    switch (Adapter->Chip)
    {
        case 40:
            /* Two silicon variants share the chip version */
            RtlRunSteps(Adapter, (RtlEfuseRead(Adapter, 0x22) == 12) ? RtlPatchSteps8168E3 : RtlPatchSteps8168E4);
            break;
        case 54:
        case 55:
            RtlPhyPatchRequest(Adapter);
            RtlRunSteps(Adapter, (Adapter->Chip == 54) ? RtlPatchSteps81252 : RtlPatchSteps81253);
            RtlPhyPatchRelease(Adapter);
            break;
        case 62:
            RtlPhyPatchRequest(Adapter);
            RtlLoadFirmware(Adapter, &RtlFirmwareTable[RTL_FIRMWARE_8125D_2A]);
            RtlPhyPatchRelease(Adapter);
            RtlPhyPatchRequest(Adapter);
            RtlLoadFirmware(Adapter, &RtlFirmwareTable[RTL_FIRMWARE_8125D_2B]);
            RtlPhyPatchRelease(Adapter);
            break;
        default:
            Steps = RtlPatchConfigSteps[Adapter->Chip];
            RtlRunSteps(Adapter, Steps);
            break;
    }

    Adapter->PhyPatchLoaded = TRUE;
    RtlWritePhyPatchVersion(Adapter);
    RtlPhyWrite(Adapter, MII_PAGE, 0);
}

VOID
RtlDisableAldps(
    _In_ PRTL_ADAPTER Adapter)
{
    RtlRunSteps(Adapter, RtlAldpsOffSteps[Adapter->Chip]);
}

static
BOOLEAN
RtlIsAldpsEnabled(
    _In_ PRTL_ADAPTER Adapter)
{
    BOOLEAN Enabled = FALSE;
    ULONG Chip = Adapter->Chip;

    if (RtlChipInList(Adapter, RtlPagedPhyChips))
    {
        RtlPhyWrite(Adapter, MII_PAGE, 0xA43);
        Enabled = (RtlPhyRead(Adapter, 0x10) & 4) != 0;
        RtlPhyWrite(Adapter, MII_PAGE, 0);
    }
    else if (RTL_CHIP_IN(Adapter, 54, 68) || Chip == 1)
    {
        Enabled = (RtlPhyOcpRead(Adapter, OCP_PHY_ALDPS) & 4) != 0;
    }
    else if (RTL_CHIP_IN(Adapter, 15, 18) || RTL_CHIP_IN(Adapter, 69, 72))
    {
        RtlPhyWrite(Adapter, MII_PAGE, 0);
        Enabled = RtlPhyRead(Adapter, 0x16) & 1;
    }
    else if (RTL_CHIP_IN(Adapter, 27, 33) || Chip == 87)
    {
        RtlPhyWrite(Adapter, MII_PAGE, 0);
        Enabled = (RtlPhyRead(Adapter, 0x18) >> 15) & 1;
    }
    else if (RTL_CHIP_IN(Adapter, 19, 25))
    {
        RtlPhyWrite(Adapter, MII_PAGE, 0);
        Enabled = (RtlPhyRead(Adapter, 0x19) & 0x2000) != 0;
    }
    else if (RTL_CHIP_IN(Adapter, 35, 37) || RTL_CHIP_IN(Adapter, 75, 76))
    {
        RtlPhyWrite(Adapter, MII_PAGE, 5);
        Enabled = (RtlPhyRead(Adapter, 1) & 0x200) == 0;
        RtlPhyWrite(Adapter, MII_PAGE, 0);
    }
    else if (RTL_CHIP_IN(Adapter, 38, 44) || Chip == 85)
    {
        RtlPhyWrite(Adapter, MII_PAGE, 0);
        Enabled = (RtlPhyRead(Adapter, 0x15) & 0x1000) != 0;
    }
    else if (Chip == 26)
    {
        RtlPhyWrite(Adapter, MII_PAGE, 2);
        Enabled = (RtlPhyRead(Adapter, 0x0F) & 3) == 3;
        RtlPhyWrite(Adapter, MII_PAGE, 0);
    }

    RtlPhyWrite(Adapter, MII_PAGE, 0);
    return Enabled;
}

/* A PHY already linked with our advertisement does not need renegotiating */
static
BOOLEAN
RtlPhyNeedsSetup(
    _In_ PRTL_ADAPTER Adapter)
{
    ULONG Speed = Adapter->MaxLinkSpeed;
    USHORT Want1000, WantFast;
    USHORT Control, Advert;
    USHORT Giga = 0;
    USHORT Fast = 0;

    if (Adapter->Profile->HasPhyPatch && !Adapter->PhyPatchLoaded)
        return TRUE;

    RtlPhyWrite(Adapter, MII_PAGE, 0);
    Control = RtlPhyRead(Adapter, MII_BMCR);
    if ((Control & BMCR_PDOWN) ||
        !(RtlGetPhyStatus(Adapter) & LinkStatus) ||
        RtlIsAldpsEnabled(Adapter) ||
        !(Control & BMCR_ANENABLE))
    {
        return TRUE;
    }

    Want1000 = (Speed >= 1000) ? 0x200 : 0;
    WantFast = (Speed >= 2500) ? 0x80 : 0;
    if (Speed >= 5000)
        WantFast = (Speed >= 10000) ? 0x1180 : 0x180;

    RtlPhyWrite(Adapter, MII_PAGE, 0);
    Advert = RtlPhyRead(Adapter, MII_ADVERTISE);
    if (Adapter->MaxLinkSpeed >= 1000)
        Giga = RtlPhyRead(Adapter, MII_CTRL1000);
    if (Adapter->MaxLinkSpeed >= 2500)
        Fast = RtlPhyOcpRead(Adapter, OCP_PHY_ADV_2500);

    if ((Advert & 0x1E0) == 0x1E0 && Want1000 == (Want1000 & Giga))
        return WantFast != (WantFast & Fast);

    return TRUE;
}

static
UCHAR
RtlGetPhyState(
    _In_ PRTL_ADAPTER Adapter)
{
    UCHAR Mode = Adapter->Profile->PhyStateMode;

    if (Mode == 1)
        return RtlPhyMappedRead(Adapter, 0xA42, 0x10) & 7;
    if (Mode == 2 || Mode == 3)
        return RtlPhyOcpRead(Adapter, OCP_PHY_STATE) & 7;

    return 0xFF;
}

static
VOID
RtlPhyPowerUp(
    _In_ PRTL_ADAPTER Adapter)
{
    ULONG Count = 0;
    UCHAR State;

    if (Adapter->Profile->IsPciExpress)
    {
        RtlWrite16(Adapter, CPlusCmd, RtlRead16(Adapter, CPlusCmd) & 0xFFFB);
        RtlWrite8(Adapter, 0x6F, RtlRead8(Adapter, 0x6F) | 0xC0);
        if (RTL_CHIP_IN(Adapter, 19, 23))
            RtlWrite8(Adapter, DBG_REG, RtlRead8(Adapter, DBG_REG) & 0xF7);
    }

    RtlPhyWrite(Adapter, MII_PAGE, 0);
    if (RtlPhyRead(Adapter, MII_BMCR) & BMCR_PDOWN)
    {
        if (RtlChipInList(Adapter, RtlPowerUpPage0EChips))
        {
            RtlPhyWrite(Adapter, 0x0E, 0);
            RtlPhyWrite(Adapter, MII_BMCR, BMCR_ANENABLE);
        }
        else if (RtlChipInList(Adapter, RtlPowerUpPlainChips) || Adapter->Chip <= 1)
        {
            RtlPhyWrite(Adapter, MII_BMCR, BMCR_ANENABLE);
        }
    }

    KeStallExecutionProcessor(10000);

    if (!Adapter->Profile->PhyStateMode)
        return;

    do
    {
        State = RtlGetPhyState(Adapter);
        KeStallExecutionProcessor(1000);
        Count++;
    } while (Count < 100 && State != PHY_STATE_LAN_ON);
}

static
NTSTATUS
RtlResetPhy(
    _In_ PRTL_ADAPTER Adapter)
{
    ULONG Count = 0;

    RtlPhyWrite(Adapter, MII_PAGE, 0);
    RtlPhyWrite(Adapter, MII_BMCR, BMCR_RESET);
    while (RtlPhyRead(Adapter, MII_BMCR) & BMCR_RESET)
    {
        KeStallExecutionProcessor(10);
        if (++Count >= RTL_PHY_RESET_POLLS)
            return STATUS_UNSUCCESSFUL;
    }

    return STATUS_SUCCESS;
}

static
VOID
RtlAdvertiseAll(
    _In_ PRTL_ADAPTER Adapter)
{
    RtlPhyWrite(Adapter, MII_PAGE, 0);
    RtlPhyWrite(Adapter, MII_ADVERTISE, (RtlPhyRead(Adapter, MII_ADVERTISE) & 0xF21F) | 0x1E0);
    if (Adapter->MaxLinkSpeed >= 1000)
        RtlPhyWrite(Adapter, MII_CTRL1000, RtlPhyRead(Adapter, MII_CTRL1000) | 0x300);
    if (Adapter->MaxLinkSpeed >= 2500)
        RtlPhyOcpUpdate(Adapter, OCP_PHY_ADV_2500, 0, 0x80);
    if (Adapter->MaxLinkSpeed >= 5000)
        RtlPhyOcpUpdate(Adapter, OCP_PHY_ADV_2500, 0, 0x100);
    if (Adapter->MaxLinkSpeed >= 10000)
        RtlPhyOcpUpdate(Adapter, OCP_PHY_ADV_2500, 0, 0x1000);
    RtlPhyWrite(Adapter, MII_BMCR, BMCR_ANENABLE | BMCR_ANRESTART);
}

/* Serdes of the 8127 */
static
BOOLEAN
RtlSdsWait(
    _In_ PRTL_ADAPTER Adapter)
{
    ULONG Count = 0;

    while (RtlRead16(Adapter, SDS_CMD) & 1)
    {
        KeStallExecutionProcessor(1);
        if (++Count >= 100)
            return FALSE;
    }

    return TRUE;
}

static
VOID
RtlSdsUpdate(
    _In_ PRTL_ADAPTER Adapter,
    _In_ ULONG Index,
    _In_ ULONG Page,
    _In_ ULONG Reg,
    _In_ USHORT Clear,
    _In_ USHORT Set)
{
    USHORT Addr = (USHORT)(Reg | 32 * (Page | (Index << 6)));
    USHORT Value;

    RtlWrite16(Adapter, SDS_ADDR, Addr);
    RtlWrite16(Adapter, SDS_CMD, 1);
    Value = RtlSdsWait(Adapter) ? RtlRead16(Adapter, SDS_DATA_OUT) : 0xFFFF;
    RtlWrite16(Adapter, SDS_DATA_IN, (Value & ~Clear) | Set);
    RtlWrite16(Adapter, SDS_ADDR, Addr);
    RtlWrite16(Adapter, SDS_CMD, 3);
    RtlSdsWait(Adapter);
}

static
VOID
RtlSdsReset(
    _In_ PRTL_ADAPTER Adapter)
{
    RtlWrite8(Adapter, SDS_RESET, RtlRead8(Adapter, SDS_RESET) & ~1);
    KeStallExecutionProcessor(1);
    RtlWrite16(Adapter, SDS_LINK, 0x801F);
    RtlWrite8(Adapter, SDS_RESET, RtlRead8(Adapter, SDS_RESET) | 1);
    KeStallExecutionProcessor(10);
}

static
VOID
RtlSdsSetCaps(
    _In_ PRTL_ADAPTER Adapter)
{
    USHORT Mode;

    if (RtlGetPhyStatus(Adapter) & LinkStatus)
        return;

    RtlSdsUpdate(Adapter, 0, 1, 31, 8, 0);
    RtlSdsUpdate(Adapter, 0, 2, 0, 0x3040, 0x40);
    if (Adapter->SdsMode == 1)
        RtlSdsReset(Adapter);

    if (RtlRead16(Adapter, SDS_LINK) == 0x8004)
    {
        RtlSdsUpdate(Adapter, 0, 1, 31, 0, 8);
        RtlSdsUpdate(Adapter, 0, 2, 0, 0x3040, 0x1040);
        RtlWrite16(Adapter, SDS_LINK, 0x8004);
        Mode = 2;
    }
    else
    {
        RtlWrite16(Adapter, SDS_LINK, 0x801A);
        Mode = 0x1000;
    }

    RtlWrite16(Adapter, SDS_CTRL_A, (RtlRead16(Adapter, SDS_CTRL_A) & ~0x3003) | Mode);
}

NTSTATUS
RtlInitializePciePhy(
    _In_ PRTL_ADAPTER Adapter)
{
    RtlRunSteps(Adapter, RtlEphyConfigSteps[Adapter->Chip]);
    return STATUS_SUCCESS;
}

/**
 * @brief Brings the PHY up, patches and configures it, then waits for link.
 */
NTSTATUS
RtlInitializePhy(
    _In_ PRTL_ADAPTER Adapter)
{
    PKDNET_SHARED_DATA KdNet = Adapter->KdNet;
    NTSTATUS Status;
    ULONG Count;
    ULONG PhyStatus;
    USHORT Expansion, Bmsr;

    if (RtlPhyNeedsSetup(Adapter))
    {
        RtlPhyPowerUp(Adapter);

        if (Adapter->Profile->CableDetect && !((RtlGetPhyStatus(Adapter) >> 7) & 1))
        {
            KdNetErrorString = L"No valid link. The network cable might not be properly connected.";
            return STATUS_UNSUCCESSFUL;
        }

        Status = RtlResetPhy(Adapter);
        if (!NT_SUCCESS(Status))
            return Status;

        if (!Adapter->PhyPatchLoaded)
            RtlLoadPhyPatch(Adapter);

        if (Adapter->AdvertiseFix)
            RtlPhyOcpUpdate(Adapter, 0xA5DA, 0x1000, 0);

        RtlPhyWrite(Adapter, MII_PAGE, 0);
        RtlRunSteps(Adapter, RtlPhyConfigSteps[Adapter->Chip]);

        if (Adapter->SdsMode == 1)
            RtlSdsSetCaps(Adapter);

        RtlAdvertiseAll(Adapter);
    }

    RtlPhyWrite(Adapter, MII_PAGE, 0);
    for (Count = 0; Adapter->SdsMode != 1 && !(RtlPhyRead(Adapter, MII_BMSR) & BMSR_ANEGCOMPLETE);)
    {
        KeStallExecutionProcessor(50);
        if (++Count >= RTL_ANEG_POLLS)
        {
            KdNetErrorString = L"NIC auto-negotiation timed out.";
            return STATUS_UNSUCCESSFUL;
        }
    }

    for (Count = 0; !(RtlGetPhyStatus(Adapter) & LinkStatus);)
    {
        KeStallExecutionProcessor(50);
        if (++Count >= RTL_LINK_POLLS)
        {
            Adapter->HalfDuplex = 0;
            Adapter->FullDuplex = 0;
            KdNet->LinkSpeed = 10;
            KdNet->LinkDuplex = 0;
            KdNetErrorString = L"No valid link. The network cable might not be properly connected.";
            return STATUS_UNSUCCESSFUL;
        }
    }

    KeStallExecutionProcessor(RTL_LINK_SETTLE_US);

    RtlPhyWrite(Adapter, MII_PAGE, 0);
    Expansion = RtlPhyRead(Adapter, MII_EXPANSION);
    Bmsr = RtlPhyRead(Adapter, MII_BMSR);
    if (!(Expansion & 1))
    {
        Adapter->HalfDuplex = 0;
        Adapter->FullDuplex = 1;
    }
    else if (Bmsr & BMSR_ANEGCOMPLETE)
    {
        Adapter->HalfDuplex = 1;
        Adapter->FullDuplex = 0;
    }

    PhyStatus = RtlGetPhyStatus(Adapter);
    if (PhyStatus & _10000bpsF)
        KdNet->LinkSpeed = 10000;
    else if (PhyStatus & _5000bpsF)
        KdNet->LinkSpeed = 5000;
    else if (PhyStatus & (_2500bpsL | _2500bpsF))
        KdNet->LinkSpeed = 2500;
    else if (PhyStatus & 0x200)
        KdNet->LinkSpeed = 1000;
    else if (PhyStatus & _500bps)
        KdNet->LinkSpeed = 500;
    else if (PhyStatus & _1000bpsF)
        KdNet->LinkSpeed = 1000;
    else if (PhyStatus & _100bps)
        KdNet->LinkSpeed = 100;
    else
        KdNet->LinkSpeed = 10;

    KdNet->LinkDuplex = (PhyStatus & FullDup) ? 1 : 0;
    return STATUS_SUCCESS;
}
