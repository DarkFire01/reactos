/*
 * PROJECT:     ReactOS Broadcom KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetXtreme copper PHY bring up and link handling
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "tg3.h"

#define TG3_MI_POLLS            5000
#define TG3_MI_POLL_US          10
#define TG3_AUTOPOLL_SETTLE_US  40
#define TG3_TAP_POLLS           100
#define TG3_DSP_RETRIES         10
#define TG3_DSP_CHANNELS        4
#define TG3_DSP_PATTERN_WORDS   6
#define TG3_CABLE_POLLS         5
#define TG3_LINK_WAIT_POLLS     800
#define TG3_LINK_WAIT_US        10000
#define TG3_DETECT_POLLS        400
#define TG3_DETECT_POLL_US      10000

typedef struct _TG3_PHY_WRITE
{
    UCHAR Register;
    USHORT Value;
} TG3_PHY_WRITE, *PTG3_PHY_WRITE;

/* BCM5401 DSP fixups, also used after a reset of the B0 stepping */
static const TG3_PHY_WRITE Tg3Bcm5401Dsp[] =
{
    { MII_TG3_AUX_CTRL, AUXCTL_TX_6DB },
    { MII_TG3_DSP_ADDRESS, 0x0012 }, { MII_TG3_DSP_RW_PORT, 0x1804 },
    { MII_TG3_DSP_ADDRESS, 0x0013 }, { MII_TG3_DSP_RW_PORT, 0x1204 },
    { MII_TG3_DSP_ADDRESS, 0x8006 }, { MII_TG3_DSP_RW_PORT, 0x0132 },
    { MII_TG3_DSP_ADDRESS, 0x8006 }, { MII_TG3_DSP_RW_PORT, 0x0232 },
    { MII_TG3_DSP_ADDRESS, 0x201F }, { MII_TG3_DSP_RW_PORT, 0x0A20 }
};

/* ADC and gamma trim for the 5703 and 5704 A steppings */
static const TG3_PHY_WRITE Tg3AdcGamma[] =
{
    { MII_TG3_AUX_CTRL, AUXCTL_SMDSP_ENABLE },
    { MII_TG3_DSP_ADDRESS, 0x201F }, { MII_TG3_DSP_RW_PORT, 0x2AAA },
    { MII_TG3_DSP_ADDRESS, 0x000A }, { MII_TG3_DSP_RW_PORT, 0x0323 },
    { MII_TG3_AUX_CTRL, AUXCTL_SMDSP_DISABLE }
};

static const TG3_PHY_WRITE Tg3Phy6GFixup[] =
{
    { MII_TG3_AUX_CTRL, AUXCTL_SMDSP_ENABLE },
    { MII_TG3_DSP_ADDRESS, 0x000A }, { MII_TG3_DSP_RW_PORT, 0x010B },
    { MII_TG3_AUX_CTRL, AUXCTL_SMDSP_DISABLE }
};

/* 5784 B0 defaults when OTP holds no trim */
static const TG3_PHY_WRITE Tg3Phy5784Defaults[] =
{
    { MII_TG3_DSP_ADDRESS, 0x0001 }, { MII_TG3_DSP_RW_PORT, 0x0027 },
    { MII_TG3_DSP_ADDRESS, 0x001F }, { MII_TG3_DSP_RW_PORT, 0x0300 },
    { MII_TG3_DSP_ADDRESS, 0x601F }, { MII_TG3_DSP_RW_PORT, 0x0002 },
    { MII_TG3_DSP_ADDRESS, 0x0F75 }, { MII_TG3_DSP_RW_PORT, 0x0028 },
    { MII_TG3_DSP_ADDRESS, 0x0F96 }, { MII_TG3_DSP_RW_PORT, 0x0010 },
    { MII_TG3_DSP_ADDRESS, 0x0F97 }, { MII_TG3_DSP_RW_PORT, 0x0C0C },
    { MII_TG3_AUX_CTRL, AUXCTL_SMDSP_DISABLE }
};

static const TG3_PHY_WRITE Tg3Phy5705Fixup[] =
{
    { MII_TG3_AUX_CTRL, AUXCTL_SMDSP_ENABLE },
    { MII_TG3_DSP_ADDRESS, 0x000A }, { MII_TG3_DSP_RW_PORT, 0x310B },
    { MII_TG3_DSP_ADDRESS, 0x201F }, { MII_TG3_DSP_RW_PORT, 0x9506 },
    { MII_TG3_DSP_ADDRESS, 0x401F }, { MII_TG3_DSP_RW_PORT, 0x14E2 },
    { MII_TG3_AUX_CTRL, AUXCTL_SMDSP_DISABLE }
};

static const TG3_PHY_WRITE Tg3EeeSetup[] =
{
    { MII_TG3_AUX_CTRL, AUXCTL_SMDSP_ENABLE },
    { MII_TG3_DSP_ADDRESS, DSP_CH34TP2 }, { MII_TG3_DSP_RW_PORT, DSP_CH34TP2_HIBW01 },
    { MII_TG3_AUX_CTRL, AUXCTL_SMDSP_DISABLE },
    { MII_MMD_CTRL, MDIO_MMD_AN }, { MII_MMD_DATA, MDIO_AN_EEE_ADV },
    { MII_MMD_CTRL, MDIO_MMD_AN_DATA }, { MII_MMD_DATA, MDIO_AN_EEE_ADV_100_1000 }
};

/* Test pattern written to and read back from each DSP channel, low then high */
static const USHORT Tg3DspPattern[TG3_DSP_CHANNELS][TG3_DSP_PATTERN_WORDS] =
{
    { 0x5555, 0x0005, 0x2AAA, 0x000A, 0x3456, 0x0003 },
    { 0x2AAA, 0x000A, 0x3333, 0x0003, 0x789A, 0x0005 },
    { 0x5A5A, 0x0005, 0x2A6A, 0x000A, 0x1BCD, 0x0003 },
    { 0x2A5A, 0x000A, 0x33C3, 0x0003, 0x2EF1, 0x0005 }
};

/* MII ACCESS *****************************************************************/

static
VOID
Tg3PausePolling(
    _In_ PTG3_ADAPTER Adapter)
{
    if (Adapter->PhyIntMode == 3)
    {
        Tg3Write(Adapter, MAC_MI_MODE, Adapter->MiMode & ~MAC_MI_MODE_AUTO_POLL);
        Tg3Delay(TG3_AUTOPOLL_SETTLE_US);
    }
}

static
VOID
Tg3ResumePolling(
    _In_ PTG3_ADAPTER Adapter)
{
    if (Adapter->PhyIntMode == 3)
    {
        Tg3Write(Adapter, MAC_MI_MODE, Adapter->MiMode);
        Tg3Delay(TG3_AUTOPOLL_SETTLE_US);
    }
}

VOID
NTAPI
Tg3ReadPhy(
    _In_ PTG3_ADAPTER Adapter,
    _In_ UCHAR Register,
    _Out_ PULONG Value)
{
    ULONG Frame = 0;
    ULONG Index;

    Tg3PausePolling(Adapter);

    Tg3Write(Adapter, MAC_MI_COM,
             ((Register & 0x1F) | ((Adapter->PhyAddress | MAC_MI_COM_CMD_READ) << 5)) << 16);

    for (Index = 0; Index < TG3_MI_POLLS; Index++)
    {
        Tg3Delay(TG3_MI_POLL_US);
        Frame = Tg3Read(Adapter, MAC_MI_COM);
        if ((Frame & MAC_MI_COM_BUSY) == 0)
            break;
    }

    *Value = (Frame & MAC_MI_COM_BUSY) ? 0 : (Frame & 0xFFFF);

    Tg3ResumePolling(Adapter);
}

VOID
NTAPI
Tg3WritePhy(
    _In_ PTG3_ADAPTER Adapter,
    _In_ UCHAR Register,
    _In_ USHORT Value)
{
    ULONG Command;
    ULONG Index;

    Tg3PausePolling(Adapter);

    Command = (USHORT)((Register & 0x1F) | ((Adapter->PhyAddress | MAC_MI_COM_CMD_WRITE) << 5));
    Tg3Write(Adapter, MAC_MI_COM, Value | (Command << 16));

    for (Index = 0; Index < TG3_MI_POLLS; Index++)
    {
        Tg3Delay(TG3_MI_POLL_US);
        if ((Tg3Read(Adapter, MAC_MI_COM) & MAC_MI_COM_BUSY) == 0)
            break;
    }

    Tg3ResumePolling(Adapter);
}

static
VOID
Tg3WritePhyList(
    _In_ PTG3_ADAPTER Adapter,
    _In_reads_(Count) const TG3_PHY_WRITE *List,
    _In_ ULONG Count)
{
    ULONG Index;

    for (Index = 0; Index < Count; Index++)
        Tg3WritePhy(Adapter, List[Index].Register, List[Index].Value);
}

/* Reads a register twice so latched bits report their current state */
static
ULONG
Tg3ReadPhyTwice(
    _In_ PTG3_ADAPTER Adapter,
    _In_ UCHAR Register)
{
    ULONG Value;

    Tg3ReadPhy(Adapter, Register, &Value);
    Tg3ReadPhy(Adapter, Register, &Value);
    return Value;
}

/* Writes one DSP register with the SMDSP clock running */
static
VOID
Tg3WriteDsp(
    _In_ PTG3_ADAPTER Adapter,
    _In_ USHORT Address,
    _In_ USHORT Value)
{
    Tg3WritePhy(Adapter, MII_TG3_AUX_CTRL, AUXCTL_SMDSP_ENABLE);
    Tg3WritePhy(Adapter, MII_TG3_DSP_ADDRESS, Address);
    Tg3WritePhy(Adapter, MII_TG3_DSP_RW_PORT, Value);
    Tg3WritePhy(Adapter, MII_TG3_AUX_CTRL, AUXCTL_SMDSP_DISABLE);
}

static
BOOLEAN
Tg3IsBcm540x(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Id = Adapter->PhyId & TG3_PHY_ID_MASK;

    return Id == TG3_PHY_ID_BCM5400 || Id == TG3_PHY_ID_BCM5401 ||
           Id == TG3_PHY_ID_BCM5411 || Id == TG3_PHY_ID_BCM5701;
}

/* WORKAROUNDS ****************************************************************/

static
VOID
Tg3PhyAdcGamma(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG ChipRev = TG3_CHIPREV(Adapter->ChipRevId);

    if (ChipRev == CHIPREV_5703_AX || ChipRev == CHIPREV_5704_AX)
        Tg3WritePhyList(Adapter, Tg3AdcGamma, RTL_NUMBER_OF(Tg3AdcGamma));
}

/* Puts one OTP field into a DSP register, keeping the other bits */
static
VOID
Tg3PhyApplyOtp(
    _In_ PTG3_ADAPTER Adapter,
    _In_ USHORT Address,
    _In_ ULONG Keep,
    _In_ ULONG Field)
{
    ULONG Value;

    Tg3WritePhy(Adapter, MII_TG3_DSP_ADDRESS, Address);
    Tg3ReadPhy(Adapter, MII_TG3_DSP_RW_PORT, &Value);
    Tg3WritePhy(Adapter, MII_TG3_DSP_RW_PORT, (USHORT)((Value & Keep) | Field));
}

VOID
NTAPI
Tg3PhyWorkarounds(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Otp = Adapter->OtpValue;
    ULONG Value;

    if (!Tg3IsPhy6G(Adapter))
    {
        if (Tg3Is5705Class(Adapter) && TG3_ASIC(Adapter->ChipRevId) != ASIC_REV_5906)
            Tg3WritePhyList(Adapter, Tg3Phy5705Fixup, RTL_NUMBER_OF(Tg3Phy5705Fixup));

        return;
    }

    Tg3WritePhyList(Adapter, Tg3Phy6GFixup, RTL_NUMBER_OF(Tg3Phy6GFixup));
    if (Adapter->ChipRevId != 0x05784100)
        return;

    Tg3WritePhy(Adapter, MII_TG3_MISC_SHDW, MISC_SHDW_57780_AUTO_MDIX);
    Tg3WritePhy(Adapter, MII_TG3_AUX_CTRL, AUXCTL_SMDSP_ENABLE);

    if ((USHORT)Otp == 0)
    {
        Tg3WritePhyList(Adapter, Tg3Phy5784Defaults, RTL_NUMBER_OF(Tg3Phy5784Defaults));
        return;
    }

    Tg3PhyApplyOtp(Adapter, 0x0001, ~0x70UL, (Otp >> 17) & 0x70);
    Tg3PhyApplyOtp(Adapter, 0x001F, ~0x380UL, (Otp >> 17) & 0x380);
    Tg3PhyApplyOtp(Adapter, 0x601F, ~0x1UL, (Otp >> 27) & 1);
    Tg3PhyApplyOtp(Adapter, DSP_EXP96, ~0xF0UL, (Otp >> 24) & 0xF0);
    Tg3PhyApplyOtp(Adapter, DSP_EXP97, ~0x1CUL, Otp & 0x1C);
    Tg3PhyApplyOtp(Adapter, DSP_EXP97, ~0x1C00UL, (Otp & 0xE0) << 5);

    Tg3WritePhy(Adapter, MII_TG3_DSP_ADDRESS, DSP_EXP75);
    Tg3ReadPhy(Adapter, MII_TG3_DSP_RW_PORT, &Value);
    Tg3WritePhy(Adapter, MII_TG3_DSP_RW_PORT, (USHORT)((Value & 0xFF00) | ((Otp >> 8) & 0xFF)));
    Tg3WritePhy(Adapter, MII_TG3_AUX_CTRL, AUXCTL_SMDSP_DISABLE);
}

/* PHY RESET ******************************************************************/

/*
 * Counts down a hundred reads of the DSP control register. A clear busy bit
 * on the very last read reports failure, a timeout reports success.
 */
static
BOOLEAN
Tg3WaitTap(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Remaining = TG3_TAP_POLLS;
    ULONG Value;

    for (;;)
    {
        Remaining--;
        Tg3ReadPhy(Adapter, MII_TG3_DSP_CONTROL, &Value);
        if ((Value & DSP_CONTROL_BUSY) == 0)
            return Remaining != 0;

        if (Remaining == 0)
            return TRUE;
    }
}

BOOLEAN
NTAPI
Tg3RestartAutoNegCheck(
    _In_ PTG3_ADAPTER Adapter)
{
    BOOLEAN Restart;
    ULONG Value;

    if ((Tg3Is571xClass(Adapter) || Tg3IsSawtooth(Adapter)) && (Adapter->Flags & TG3_FLAG_FIBER))
    {
        Tg3ReadPhy(Adapter, MII_ADVERTISE, &Value);
        if ((Value & 0x60) == 0x60)
            return FALSE;

        Tg3WritePhy(Adapter, MII_ADVERTISE, ADVERTISE_ALL_MASK);
        return TRUE;
    }

    Tg3ReadPhy(Adapter, MII_BMCR, &Value);
    Restart = (Value & BMCR_ANENABLE) == 0;

    Tg3ReadPhy(Adapter, MII_ADVERTISE, &Value);
    if ((Value & ADVERTISE_ALL_MASK) != ADVERTISE_ALL_MASK)
    {
        Tg3WritePhy(Adapter, MII_ADVERTISE, 0x05E1);
        Restart = TRUE;
    }

    Tg3ReadPhy(Adapter, MII_CTRL1000, &Value);
    if (Adapter->Gigabit)
    {
        if ((Value & ADVERTISE_1000_ALL) != ADVERTISE_1000_ALL)
        {
            Tg3WritePhy(Adapter, MII_CTRL1000, ADVERTISE_1000_ALL);
            return TRUE;
        }
    }
    else if (Value != 0)
    {
        Tg3WritePhy(Adapter, MII_CTRL1000, 0);
        return TRUE;
    }

    return Restart;
}

/**
 * @brief Writes the test pattern to every DSP channel and reads it back.
 *
 * @return FALSE when a channel did not hold the pattern, which asks for
 * another PHY reset.
 */
static
BOOLEAN
Tg3DspPatternTest(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Channel;
    ULONG Word;
    ULONG Low, High;

    for (Channel = 0; Channel < TG3_DSP_CHANNELS; Channel++)
    {
        Tg3WritePhy(Adapter, MII_TG3_DSP_ADDRESS, (USHORT)((Channel << DSP_TAP_PORT_SHIFT) | DSP_TAP1_STEP));
        Tg3WritePhy(Adapter, MII_TG3_DSP_CONTROL, DSP_CONTROL_LOAD);
        for (Word = 0; Word < TG3_DSP_PATTERN_WORDS; Word++)
            Tg3WritePhy(Adapter, MII_TG3_DSP_RW_PORT, Tg3DspPattern[Channel][Word]);

        Tg3WritePhy(Adapter, MII_TG3_DSP_CONTROL, DSP_CONTROL_START);
        if (!Tg3WaitTap(Adapter))
            return FALSE;

        Tg3WritePhy(Adapter, MII_TG3_DSP_ADDRESS, (USHORT)((Channel << DSP_TAP_PORT_SHIFT) | DSP_TAP1_STEP));
        Tg3WritePhy(Adapter, MII_TG3_DSP_CONTROL, DSP_CONTROL_READ);
        if (!Tg3WaitTap(Adapter))
            return FALSE;

        Tg3WritePhy(Adapter, MII_TG3_DSP_CONTROL, DSP_CONTROL_READ_RESULT);
        if (!Tg3WaitTap(Adapter))
            return FALSE;

        for (Word = 0; Word < TG3_DSP_PATTERN_WORDS; Word += 2)
        {
            Tg3ReadPhy(Adapter, MII_TG3_DSP_RW_PORT, &Low);
            Tg3ReadPhy(Adapter, MII_TG3_DSP_RW_PORT, &High);
            if (!Tg3WaitTap(Adapter))
                return FALSE;

            if ((Low & 0x7FFF) != Tg3DspPattern[Channel][Word] ||
                (High & 0x000F) != Tg3DspPattern[Channel][Word + 1])
            {
                Tg3WritePhy(Adapter, MII_TG3_DSP_ADDRESS, DSP_RECOVER_ADDR);
                Tg3WritePhy(Adapter, MII_TG3_DSP_RW_PORT, DSP_RECOVER_STEP1);
                Tg3WritePhy(Adapter, MII_TG3_DSP_RW_PORT, DSP_RECOVER_STEP2);
                return FALSE;
            }
        }
    }

    return TRUE;
}

/**
 * @brief Resets the PHY the way each chip class wants it.
 *
 * The 5703, 5704 and 5705 run the DSP channel test until it passes, the
 * classic parts only take a BMCR reset and the PCIe parts reset and restart
 * autonegotiation.
 */
BOOLEAN
NTAPI
Tg3ResetPhy(
    _In_ PTG3_ADAPTER Adapter,
    _In_ BOOLEAN Reset)
{
    ULONG SavedBmcr, SavedCtrl1000, ExtCtrl;
    ULONG CpmuCtrl = 0;
    ULONG Value;
    ULONG Channel, Word;
    ULONG Tries;
    BOOLEAN Passed;

    if (Adapter->PcieClass)
    {
        if (Adapter->ChipRevId == 0x05784100)
        {
            CpmuCtrl = Tg3Read(Adapter, CPMU_CTRL) & ~CPMU_CTRL_GPHY_10MB_RXONLY;
            Tg3Write(Adapter, CPMU_CTRL, CpmuCtrl);
        }

        Tg3WritePhy(Adapter, MII_BMCR, BMCR_RESET);
        Tg3Delay(60);

        if (Adapter->ChipRevId == 0x05784100)
        {
            Tg3WritePhy(Adapter, MII_TG3_DSP_ADDRESS, DSP_EXP8);
            Tg3WritePhy(Adapter, MII_TG3_DSP_RW_PORT, DSP_EXP8_REJ2MHZ);
            Tg3Write(Adapter, CPMU_CTRL, CpmuCtrl | CPMU_CTRL_GPHY_10MB_RXONLY);
        }

        Tg3PhyAdcGamma(Adapter);
        Tg3PhyWorkarounds(Adapter);

        if (Tg3Is5705Class(Adapter) && (Adapter->Flags & TG3_FLAG_CAPACITIVE))
        {
            Tg3WritePhy(Adapter, MII_TG3_AUX_CTRL, AUXCTL_MISC_READ);
            Tg3ReadPhy(Adapter, MII_TG3_AUX_CTRL, &Value);
            Tg3WritePhy(Adapter, MII_TG3_AUX_CTRL, (USHORT)(Value | 0x400));
        }
        else if (!Tg3RestartAutoNegCheck(Adapter))
        {
            return TRUE;
        }

        Tg3WritePhy(Adapter, MII_BMCR, BMCR_ANENABLE_RESTART);
        return TRUE;
    }

    if (Tg3IsEarlyChip(Adapter))
    {
        if (Reset)
        {
            Tg3WritePhy(Adapter, MII_BMCR, BMCR_RESET);
            Tg3Delay(6);
        }

        return TRUE;
    }

    Passed = FALSE;
    Tg3ReadPhy(Adapter, MII_BMCR, &SavedBmcr);
    SavedCtrl1000 = 0;

    for (Tries = TG3_DSP_RETRIES; !Passed && Tries != 0; Tries--)
    {
        if (Reset)
        {
            Tg3WritePhy(Adapter, MII_BMCR, BMCR_RESET);
            Tg3Delay(6);
            Reset = FALSE;
            Tg3PhyAdcGamma(Adapter);
            Tg3PhyWorkarounds(Adapter);
        }

        /* Force 1000 full master with the transmitter in TBI test mode */
        Tg3ReadPhy(Adapter, MII_TG3_EXT_CTRL, &ExtCtrl);
        Tg3WritePhy(Adapter, MII_TG3_EXT_CTRL, (USHORT)(ExtCtrl | EXT_CTRL_TBI));
        Tg3WritePhy(Adapter, MII_BMCR, BMCR_SPEED1000_FULL);
        Tg3ReadPhy(Adapter, MII_CTRL1000, &SavedCtrl1000);
        Tg3WritePhy(Adapter, MII_CTRL1000, CTRL1000_AS_MASTER);
        Tg3WritePhy(Adapter, MII_TG3_AUX_CTRL, AUXCTL_SMDSP_ENABLE);
        Tg3WritePhy(Adapter, MII_TG3_DSP_ADDRESS, DSP_TEST_PORT_SELECT);
        Tg3WritePhy(Adapter, MII_TG3_DSP_RW_PORT, DSP_TEST_PORT_ENABLE);

        Passed = Tg3DspPatternTest(Adapter);
        if (!Passed)
            Reset = TRUE;
    }

    /* Clear the pattern out of every channel */
    for (Channel = 0; Channel < TG3_DSP_CHANNELS; Channel++)
    {
        Tg3WritePhy(Adapter, MII_TG3_DSP_ADDRESS, (USHORT)((Channel << DSP_TAP_PORT_SHIFT) | DSP_TAP1_STEP));
        Tg3WritePhy(Adapter, MII_TG3_DSP_CONTROL, DSP_CONTROL_LOAD);
        for (Word = 0; Word < TG3_DSP_PATTERN_WORDS; Word++)
            Tg3WritePhy(Adapter, MII_TG3_DSP_RW_PORT, 0);

        Tg3WritePhy(Adapter, MII_TG3_DSP_CONTROL, DSP_CONTROL_START);
        if (!Tg3WaitTap(Adapter))
        {
            Passed = FALSE;
            break;
        }
    }

    Tg3WritePhy(Adapter, MII_TG3_DSP_ADDRESS, DSP_TEST_PORT_SELECT);
    Tg3WritePhy(Adapter, MII_TG3_DSP_RW_PORT, 0);
    Tg3WritePhy(Adapter, MII_TG3_DSP_ADDRESS, DSP_TEST_PORT_RESTORE);
    Tg3WritePhy(Adapter, MII_TG3_DSP_CONTROL, 0);
    Tg3WritePhy(Adapter, MII_TG3_AUX_CTRL, AUXCTL_SMDSP_DISABLE);
    Tg3ReadPhy(Adapter, MII_TG3_EXT_CTRL, &ExtCtrl);
    Tg3WritePhy(Adapter, MII_TG3_EXT_CTRL, (USHORT)(ExtCtrl & ~EXT_CTRL_TBI));
    Tg3WritePhy(Adapter, MII_CTRL1000, (USHORT)SavedCtrl1000);
    Tg3WritePhy(Adapter, MII_BMCR, (USHORT)SavedBmcr);
    return Passed;
}

/* LINK DETECTION *************************************************************/

BOOLEAN
NTAPI
Tg3PhyCableAttached(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Value;
    ULONG Index;

    if (Tg3IsSawtooth(Adapter) && (Adapter->Flags & TG3_FLAG_FIBER))
    {
        for (Index = 0; Index < TG3_CABLE_POLLS; Index++)
        {
            Tg3ReadPhy(Adapter, MII_TG3_PCS_STAT, &Value);
            if (Value & TG3_PCS_SIGNAL_DETECT)
                return TRUE;
        }

        return FALSE;
    }

    Tg3WritePhy(Adapter, MII_TG3_MISC_SHDW, MISC_SHDW_SCR5_READ);
    for (Index = 0; Index < TG3_CABLE_POLLS; Index++)
    {
        Tg3ReadPhy(Adapter, MII_TG3_MISC_SHDW, &Value);
        if (Value & MISC_SHDW_CABLE_ENERGY)
            return TRUE;
    }

    return FALSE;
}

/**
 * @brief Tells whether a link partner is there before bring up goes on.
 */
BOOLEAN
NTAPI
Tg3PhyLinkPresent(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Asic = TG3_ASIC(Adapter->ChipRevId);
    ULONG Value;
    ULONG Index;

    if (Tg3Is571xClass(Adapter) || Tg3Is575xClass(Adapter))
        return Tg3PhyCableAttached(Adapter);

    if (Adapter->Flags & TG3_FLAG_FIBER)
        return (Tg3Read(Adapter, MAC_STATUS) & 3) != 0;

    if (Asic <= 7 && ((0x87 >> Asic) & 1) != 0)
    {
        for (Index = 0; Index < TG3_DETECT_POLLS; Index++)
        {
            if (Tg3ReadPhyTwice(Adapter, MII_TG3_AUX_STAT) & AUX_STAT_ANY_ACTIVITY)
                return TRUE;

            Tg3Delay(TG3_DETECT_POLL_US);
        }

        return FALSE;
    }

    if (Asic != 0x03)
        return FALSE;

    for (Index = 0; Index < TG3_DETECT_POLLS; Index++)
    {
        Tg3WritePhy(Adapter, MII_TG3_MISC_SHDW, MISC_SHDW_SCR5_READ);
        Tg3ReadPhy(Adapter, MII_TG3_MISC_SHDW, &Value);
        if (Value & MISC_SHDW_LINK_ENERGY)
            return TRUE;

        Tg3Delay(TG3_DETECT_POLL_US);
    }

    return FALSE;
}

VOID
NTAPI
Tg3WaitForLink(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Value;
    ULONG Index;

    if (Adapter->Flags & TG3_FLAG_FIBER)
        return;

    for (Index = 0; Index < TG3_LINK_WAIT_POLLS; Index++)
    {
        Tg3ReadPhy(Adapter, MII_BMSR, &Value);
        if (Value & BMSR_LSTATUS)
            break;

        Tg3Delay(TG3_LINK_WAIT_US);
    }
}

/* FLOW CONTROL ***************************************************************/

ULONG
NTAPI
Tg3PauseAdvertisement(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Capability = Adapter->FlowCapability;

    if (Capability == TG3_FLOW_AUTO)
        return ADVERTISE_PAUSE_CAP;

    if (Capability & TG3_FLOW_RECEIVE)
        return (Capability & TG3_FLOW_TRANSMIT) ? ADVERTISE_PAUSE_CAP : ADVERTISE_PAUSE_MASK;

    return (Capability & TG3_FLOW_TRANSMIT) ? ADVERTISE_PAUSE_ASYM : 0;
}

/**
 * @brief Resolves pause from both advertisements and programs the MAC.
 */
VOID
NTAPI
Tg3SetFlowControl(
    _In_ PTG3_ADAPTER Adapter,
    _In_ ULONG LocalAdvertise,
    _In_ ULONG RemoteAdvertise)
{
    ULONG Capability = Adapter->FlowCapability;
    ULONG Resolved = Capability;

    if (Capability & TG3_FLOW_AUTO)
    {
        Resolved = 0;
        if (LocalAdvertise & ADVERTISE_PAUSE_CAP)
        {
            if (RemoteAdvertise & ADVERTISE_PAUSE_CAP)
                Resolved = TG3_FLOW_RECEIVE | TG3_FLOW_TRANSMIT;
            else if ((LocalAdvertise & ADVERTISE_PAUSE_ASYM) && (RemoteAdvertise & ADVERTISE_PAUSE_ASYM))
                Resolved = TG3_FLOW_RECEIVE;
        }
        else if ((LocalAdvertise & ADVERTISE_PAUSE_ASYM) &&
                 (RemoteAdvertise & ADVERTISE_PAUSE_MASK) == ADVERTISE_PAUSE_MASK)
        {
            Resolved = TG3_FLOW_TRANSMIT;
        }
    }

    Adapter->RxMode &= ~MAC_RX_MODE_FLOW_CTRL;
    if ((Resolved & TG3_FLOW_RECEIVE) && (Capability == TG3_FLOW_AUTO || (Capability & TG3_FLOW_RECEIVE)))
    {
        Adapter->RxMode |= MAC_RX_MODE_FLOW_CTRL;
        Adapter->FlowControl |= TG3_FLOW_RECEIVE;
    }

    if (Tg3IsSawtooth(Adapter) || Tg3IsLogan(Adapter))
        Adapter->RxMode |= MAC_RX_MODE_RSS_DEFAULT;

    Tg3Write(Adapter, MAC_RX_MODE, Adapter->RxMode);

    Adapter->TxMode &= ~MAC_TX_MODE_FLOW_CTRL;
    if ((Resolved & TG3_FLOW_TRANSMIT) && (Capability == TG3_FLOW_AUTO || (Capability & TG3_FLOW_TRANSMIT)))
    {
        Adapter->TxMode |= MAC_TX_MODE_FLOW_CTRL;
        Adapter->FlowControl |= TG3_FLOW_TRANSMIT;
    }

    Tg3Write(Adapter, MAC_TX_MODE, Adapter->TxMode);
}

/* COPPER SETUP ***************************************************************/

static
VOID
Tg3DecodeAuxStatus(
    _In_ ULONG AuxStatus,
    _Out_ PULONG Speed,
    _Out_ PULONG Duplex)
{
    switch (AuxStatus & AUX_STAT_SPDMASK)
    {
        case AUX_STAT_10HALF:   *Speed = TG3_SPEED_10;   *Duplex = TG3_DUPLEX_HALF; break;
        case AUX_STAT_10FULL:   *Speed = TG3_SPEED_10;   *Duplex = TG3_DUPLEX_FULL; break;
        case AUX_STAT_100HALF:  *Speed = TG3_SPEED_100;  *Duplex = TG3_DUPLEX_HALF; break;
        case AUX_STAT_100FULL:  *Speed = TG3_SPEED_100;  *Duplex = TG3_DUPLEX_FULL; break;
        case AUX_STAT_1000HALF: *Speed = TG3_SPEED_1000; *Duplex = TG3_DUPLEX_HALF; break;
        case AUX_STAT_1000FULL: *Speed = TG3_SPEED_1000; *Duplex = TG3_DUPLEX_FULL; break;
        default:                *Speed = TG3_SPEED_NONE; *Duplex = 0; break;
    }
}

/**
 * @brief Brings a BCM540x class PHY up and reads back what it negotiated.
 *
 * @return TG3_LINK_UP, TG3_LINK_DOWN, or TG3_LINK_RETRY when the result
 * does not match what was asked for.
 */
static
ULONG
Tg3InitBcm540x(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Value, Speed, Duplex;
    ULONG Status;
    ULONG Index;
    BOOLEAN Link;

    Tg3WritePhy(Adapter, MII_TG3_AUX_CTRL, AUXCTL_PHY_LOOPBACK);

    if (Adapter->LinkStatus == TG3_LINK_UP && !Tg3Is5705Class(Adapter))
    {
        if ((Tg3ReadPhyTwice(Adapter, MII_BMSR) & BMSR_LSTATUS) == 0)
            Tg3ResetPhy(Adapter, TRUE);
    }

    if ((Adapter->PhyId & TG3_PHY_ID_MASK) == TG3_PHY_ID_BCM5401)
    {
        Value = Tg3ReadPhyTwice(Adapter, MII_BMSR);
        if (!Adapter->AdapterReady)
            Value = 0;

        if ((Value & BMSR_LSTATUS) == 0)
        {
            Tg3WritePhyList(Adapter, Tg3Bcm5401Dsp, RTL_NUMBER_OF(Tg3Bcm5401Dsp));

            Link = FALSE;
            Tg3ReadPhy(Adapter, MII_BMSR, &Value);
            for (Index = 0; Index < 1000; Index++)
            {
                Tg3Delay(10);
                Tg3ReadPhy(Adapter, MII_BMSR, &Value);
                if (Value & BMSR_LSTATUS)
                {
                    Link = TRUE;
                    Tg3Delay(40);
                    break;
                }
            }

            /* The B0 stepping needs a full reset to fall back from gigabit */
            if ((Adapter->PhyId & 0xF) == 1 && !Link && Adapter->OldLineSpeed == TG3_SPEED_1000)
            {
                Tg3WritePhy(Adapter, MII_BMCR, BMCR_RESET);
                for (Index = 0; Index < 5000; Index++)
                {
                    Tg3Delay(10);
                    Tg3ReadPhy(Adapter, MII_BMCR, &Value);
                    if (Value != 0 && (Value & BMCR_RESET) == 0)
                    {
                        Tg3Delay(40);
                        break;
                    }
                }

                Tg3WritePhyList(Adapter, Tg3Bcm5401Dsp, RTL_NUMBER_OF(Tg3Bcm5401Dsp));
            }
        }
    }

    Value = Tg3ReadPhyTwice(Adapter, MII_TG3_ISTAT);
    if (Adapter->PhyIntMode == 1)
        Tg3WritePhy(Adapter, MII_TG3_IMASK, 0xFFFD);

    if (Tg3IsEarlyChip(Adapter))
        Tg3WritePhy(Adapter, MII_TG3_EXT_CTRL, Adapter->LedMode == 1 ? EXT_CTRL_LNK3_LED_MODE : 0);

    /* Without a cable the last value read stands in for the link status */
    if (Tg3PhyCableAttached(Adapter))
    {
        Tg3ReadPhy(Adapter, MII_BMSR, &Value);
        for (Index = 0; Index < 5000; Index++)
        {
            Tg3ReadPhy(Adapter, MII_BMSR, &Value);
            if (Value & BMSR_LSTATUS)
                break;

            Tg3Delay(500);
        }
    }

    if ((Value & BMSR_LSTATUS) == 0)
        return TG3_LINK_DOWN;

    Tg3ReadPhy(Adapter, MII_TG3_AUX_STAT, &Value);
    for (Index = 0; Index < 2000; Index++)
    {
        Tg3Delay(10);
        Tg3ReadPhy(Adapter, MII_TG3_AUX_STAT, &Value);
        if (Value != 0)
            break;
    }

    Tg3DecodeAuxStatus(Value, &Speed, &Duplex);

    /* Negotiated links are taken as they are, anything forced is retried */
    Status = TG3_LINK_RETRY;
    if (Tg3ReadPhyTwice(Adapter, MII_BMCR) & BMCR_ANENABLE)
    {
        Tg3ReadPhy(Adapter, MII_CTRL1000, &Value);
        Status = TG3_LINK_UP;
    }

    Adapter->LineSpeed = Speed;
    Adapter->Duplex = Duplex;
    Adapter->MediaType = 1;
    return Status;
}

/**
 * @brief Advertises everything and restarts autonegotiation.
 *
 * With Wait set the link is polled for and the negotiated speed read back.
 */
static
VOID
Tg3AutonegBcm540x(
    _In_ PTG3_ADAPTER Adapter,
    _In_ BOOLEAN Wait)
{
    ULONG Value;
    ULONG Index;

    Tg3WritePhy(Adapter, MII_ADVERTISE, (USHORT)(Tg3PauseAdvertisement(Adapter) | ADVERTISE_ALL_10_100));
    Tg3WritePhy(Adapter, MII_CTRL1000, Adapter->Gigabit ? ADVERTISE_1000_ALL : 0);
    if (!Tg3PhyCableAttached(Adapter))
        return;

    Tg3WritePhy(Adapter, MII_BMCR, BMCR_ANENABLE_RESTART);
    if (!Wait)
        return;

    for (Index = 0; Index < TG3_LINK_WAIT_POLLS; Index++)
    {
        Tg3Delay(TG3_LINK_WAIT_US);
        if (Tg3ReadPhyTwice(Adapter, MII_BMSR) & BMSR_LSTATUS)
            break;
    }

    if (Index < TG3_LINK_WAIT_POLLS)
    {
        Adapter->MediaType = 1;
        Value = Tg3ReadPhyTwice(Adapter, MII_TG3_AUX_STAT) & AUX_STAT_SPDMASK;
        if (Value != 0 && Value != AUX_STAT_100_4)
            Tg3DecodeAuxStatus(Value, &Adapter->LineSpeed, &Adapter->Duplex);
    }

    Tg3ReadPhyTwice(Adapter, MII_TG3_ISTAT);
    Adapter->StatusBlock->Status = (Adapter->StatusBlock->Status & ~3UL) | SD_STATUS_UPDATED;
    Tg3Write(Adapter, MAC_STATUS, 0x00801018);
}

static
VOID
Tg3SetupEee(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Value;

    Tg3Write(Adapter, CPMU_EEE_MODE, CPMU_EEE_MODE_SND_IDX_DET);
    Tg3Write(Adapter, CPMU_EEE_MODE, Tg3Read(Adapter, CPMU_EEE_MODE) & ~CPMU_EEE_MODE_APE_TX_DET);

    if (Adapter->DeviceId != TG3_DEV_5720)
        Tg3WriteDsp(Adapter, DSP_TAP26, 0x0007);

    Tg3WritePhyList(Adapter, Tg3EeeSetup, RTL_NUMBER_OF(Tg3EeeSetup));
    Tg3ReadPhy(Adapter, MII_MMD_DATA, &Value);

    Tg3Write(Adapter, CPMU_EEE_LNKIDL_CTRL, Tg3Read(Adapter, CPMU_EEE_LNKIDL_CTRL) | CPMU_EEE_LNKIDL_PCIE_UART);
    Tg3Write(Adapter, CPMU_EEE_CTRL, Tg3Read(Adapter, CPMU_EEE_CTRL) | CPMU_EEE_CTRL_EXIT_MASK);

    Value = Tg3Read(Adapter, CPMU_EEE_MODE);
    if (TG3_ASIC(Adapter->ChipRevId) == ASIC_REV_5785)
        Value |= CPMU_EEE_MODE_ENABLE_5785;
    else
        Value |= CPMU_EEE_MODE_ENABLE;
    Tg3Write(Adapter, CPMU_EEE_MODE, Value);

    Tg3Write(Adapter, CPMU_EEE_DBTMR1, Tg3Read(Adapter, CPMU_EEE_DBTMR1) | CPMU_EEE_DBTMR_DEFAULT);
    Tg3Write(Adapter, CPMU_EEE_DBTMR2, Tg3Read(Adapter, CPMU_EEE_DBTMR2) | CPMU_EEE_DBTMR_DEFAULT);

    if ((Adapter->Flags & TG3_FLAG_APE) == 0)
        Adapter->RenegotiatePending = TRUE;
}

/* Finishes EEE once the link is up, or turns it off for 10 Mb and half duplex */
static
VOID
Tg3EeeLinkUp(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Value;
    ULONG Index;
    BOOLEAN Plain = TG3_ASIC(Adapter->ChipRevId) == ASIC_REV_57766;

    if (!Plain)
    {
        for (Index = 0; Index < 100; Index++)
            Tg3Delay(10000);

        Tg3WriteDsp(Adapter, DSP_TAP26, 0x0003);
    }

    if (Adapter->LineSpeed == TG3_SPEED_10 || Adapter->Duplex != TG3_DUPLEX_FULL)
    {
        Tg3Write(Adapter, CPMU_EEE_MODE, Tg3Read(Adapter, CPMU_EEE_MODE) & ~CPMU_EEE_MODE_APE_TX_DET);
        if (!Plain)
            Tg3WriteDsp(Adapter, DSP_TAP26, 0x0007);

        Adapter->Flags &= ~TG3_FLAG_EEE_ACTIVE;
        return;
    }

    Value = Tg3Read(Adapter, CPMU_EEE_CTRL);
    if (Adapter->LineSpeed == TG3_SPEED_1000)
        Tg3Write(Adapter, CPMU_EEE_CTRL, Value | 0x19D);
    else if (Adapter->LineSpeed == TG3_SPEED_100)
        Tg3Write(Adapter, CPMU_EEE_CTRL, Value | 0x384);

    for (Index = 0; Index < 150; Index++)
        Tg3Delay(10000);

    Tg3WritePhy(Adapter, MII_MMD_CTRL, MDIO_MMD_AN);
    Tg3WritePhy(Adapter, MII_MMD_DATA, MDIO_AN_EEE_LPABLE);
    Tg3WritePhy(Adapter, MII_MMD_CTRL, MDIO_MMD_AN_DATA);
    Tg3ReadPhy(Adapter, MII_MMD_DATA, &Value);
    if (Value == 2 || Value == 4)
        Tg3Write(Adapter, CPMU_EEE_MODE, Tg3Read(Adapter, CPMU_EEE_MODE) | CPMU_EEE_MODE_APE_TX_DET);
}

/* Auto power down and EEE tuning on the 5785 internal PHY */
static
VOID
Tg3Phy5785LinkUp(
    _In_ PTG3_ADAPTER Adapter)
{
    Tg3WritePhy(Adapter, MII_TG3_AUX_CTRL, AUXCTL_SMDSP_ENABLE);
    Tg3WritePhy(Adapter, MII_TG3_DSP_ADDRESS, DSP_APD_5785_CTRL);
    Tg3WritePhy(Adapter, MII_TG3_DSP_RW_PORT, 0x4000);
    Tg3WritePhy(Adapter, MII_TG3_DSP_ADDRESS, DSP_APD_5785_TIMER);
    Tg3WritePhy(Adapter, MII_TG3_DSP_RW_PORT, 0x4600);
    Tg3WritePhy(Adapter, MII_TG3_AUX_CTRL, AUXCTL_SMDSP_DISABLE);
    if (Adapter->LinkStatus != TG3_LINK_UP)
        return;

    /* Windows compares the speed code against 10 and 100 here */
    Tg3WriteDsp(Adapter, DSP_APD_5785_SEL, Adapter->LineSpeed == 10 ? 0x2000 : 0);
    if (Adapter->LineSpeed != 100)
        return;

    Tg3WritePhy(Adapter, MII_MMD_CTRL, MDIO_MMD_AN);
    Tg3WritePhy(Adapter, MII_MMD_DATA, MDIO_AN_EEE_ADV);
    Tg3WritePhy(Adapter, MII_MMD_CTRL, MDIO_MMD_AN_DATA);
    Tg3WritePhy(Adapter, MII_MMD_DATA, MDIO_AN_EEE_ADV_100_1000);
    Tg3WriteDsp(Adapter, 0x0D40, 1);
}

static
VOID
Tg3SetupCopperPhy(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Status, Value, Local;
    ULONG Mode;

    Tg3Write(Adapter, MAC_EVENT, 0);
    Tg3Write(Adapter, MAC_STATUS, Tg3Is5705Class(Adapter) ? MAC_STATUS_LNKSTATE_CHANGED : 0x18);
    Adapter->MiMode = MAC_MI_MODE_DEFAULT;
    Tg3Write(Adapter, MAC_MI_MODE, Adapter->MiMode);
    Tg3Delay(40);

    /* No media type is ever requested here, so negotiation is always used */
    Adapter->OldLineSpeed = Adapter->LineSpeed;
    Adapter->MediaType = 0;
    Adapter->LineSpeed = TG3_SPEED_NONE;
    Adapter->Duplex = 0;

    Value = Tg3ReadPhyTwice(Adapter, MII_BMCR);
    Status = TG3_LINK_DOWN;
    if (Value & BMCR_LOOPBACK)
    {
        Tg3Write(Adapter, MAC_EVENT, Adapter->PhyIntMode == 1 ? MAC_EVENT_MI_INTERRUPT : MAC_EVENT_LNKSTATE_CHANGED);
    }
    else if (Tg3IsBcm540x(Adapter))
    {
        Status = Tg3InitBcm540x(Adapter);
        if (Status == TG3_LINK_RETRY)
        {
            Adapter->RenegotiatePending = TRUE;
            Status = TG3_LINK_DOWN;
        }
    }

    if (Adapter->RenegotiatePending)
    {
        Adapter->RenegotiatePending = FALSE;
        Status = TG3_LINK_DOWN;
    }

    Adapter->FlowControl = 0;
    if ((Adapter->Flags & TG3_FLAG_PHY_FAST) == 0 ||
        (Adapter->DeviceId != TG3_DEV_5719 && Adapter->DeviceId != TG3_DEV_5720))
    {
        if (Status == TG3_LINK_UP)
        {
            if (Adapter->Duplex == TG3_DUPLEX_FULL)
            {
                Tg3ReadPhy(Adapter, MII_ADVERTISE, &Local);
                Local &= ADVERTISE_PAUSE_MASK;
                Value = Tg3PauseAdvertisement(Adapter);
                if (Value == 0 || Local == Value)
                {
                    Tg3ReadPhy(Adapter, MII_LPA, &Value);
                    Tg3SetFlowControl(Adapter, Local, Value);
                }
            }
            goto Program;
        }
    }

    if (Tg3IsBcm540x(Adapter))
        Tg3AutonegBcm540x(Adapter, (Adapter->Flags & TG3_FLAG_EEE_ACTIVE) != 0);

    Status = (Tg3ReadPhyTwice(Adapter, MII_BMSR) & BMSR_LSTATUS) ? TG3_LINK_UP : TG3_LINK_DOWN;

Program:
    Mode = MAC_MODE_PORT_MODE_GMII;
    if (Status == TG3_LINK_UP && (Adapter->LineSpeed == TG3_SPEED_10 || Adapter->LineSpeed == TG3_SPEED_100))
        Mode = MAC_MODE_PORT_MODE_MII;

    Value = (Adapter->MacMode & ~MAC_MODE_PORT_MODE_MASK) | Mode;
    Value &= ~MAC_MODE_HALF_DUPLEX;
    if (Adapter->Duplex == TG3_DUPLEX_HALF)
        Value |= MAC_MODE_HALF_DUPLEX;

    Value &= ~MAC_MODE_LINK_POLARITY;
    if (TG3_ASIC(Adapter->ChipRevId) != ASIC_REV_5700 || Adapter->LedMode == 2 ||
        (Status == TG3_LINK_UP && Adapter->LineSpeed == TG3_SPEED_10))
    {
        Value |= MAC_MODE_LINK_POLARITY;
    }

    Adapter->MacMode = Value;
    Tg3Write(Adapter, MAC_MODE, Value);

    if (Adapter->PhyIntMode == 3)
    {
        Adapter->MiMode |= MAC_MI_MODE_AUTO_POLL;
        Tg3Write(Adapter, MAC_MI_MODE, Adapter->MiMode);
    }

    if (Adapter->LineSpeed == TG3_SPEED_10)
    {
        Tg3Write(Adapter, MAC_MI_STAT, Tg3Read(Adapter, MAC_MI_STAT) | MAC_MI_STAT_10MBPS_MODE);
        if (Adapter->NvramType == TG3_NVRAM_TYPE_SELFBOOT_HW && Adapter->ChipRevId == CHIPREV_ID_57765_A0)
            Tg3Write(Adapter, CPMU_LSPD_10MB_CLK, CPMU_LSPD_10MB_6_25MHZ);
    }

    if (Adapter->LineSpeed == TG3_SPEED_100)
        Tg3Write(Adapter, MAC_MI_STAT, Tg3Read(Adapter, MAC_MI_STAT) & ~MAC_MI_STAT_10MBPS_MODE);

    Tg3Write(Adapter, MAC_EVENT, Adapter->PhyIntMode == 1 ? MAC_EVENT_MI_INTERRUPT : MAC_EVENT_LNKSTATE_CHANGED);
    Adapter->LinkStatus = Status;
    if (Status != TG3_LINK_UP)
        return;

    if (Adapter->Flags & TG3_FLAG_EEE_ACTIVE)
        Tg3EeeLinkUp(Adapter);

    if (TG3_ASIC(Adapter->ChipRevId) == ASIC_REV_5785 &&
        (Adapter->PhyId & TG3_PHY_ID_MASK) == TG3_PHY_ID_BCM5785_GPHY)
    {
        Tg3Phy5785LinkUp(Adapter);
    }
}

VOID
NTAPI
Tg3SetupPhy(
    _In_ PTG3_ADAPTER Adapter)
{
    if (Adapter->Flags & TG3_FLAG_FIBER)
    {
        Tg3SetupFiberPhy(Adapter);
        return;
    }

    if (TG3_ASIC(Adapter->ChipRevId) == ASIC_REV_5785)
        Tg3SetupExternalPhy(Adapter);

    if (Adapter->Flags & TG3_FLAG_EEE_ACTIVE)
        Tg3SetupEee(Adapter);

    Tg3SetupCopperPhy(Adapter);
}
