/*
 * PROJECT:     ReactOS Qualcomm Atheros KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Register access, PCIe and MAC bring-up
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdatl.h"

/* Used when neither the registers nor the OTP/eFuse hold a usable address */
static const UCHAR AtlDefaultAddress[6] = { 0x00, 0x13, 0x74, 0x00, 0x00, 0x00 };

/* PMCTRL bits the atl1c parts rewrite before ASPM is configured */
#define ATL1C_PMCTRL_CLEAR          0x43001008
#define ATL1C_PMCTRL_SET            0x0C000000
#define ATL1C_PMCTRL_L1_TIMER_DEF   1
#define ATL1C_PMCTRL_L1D_KEEP       0x5F0F5F0F
#define ATL1C_PMCTRL_L1D_SET        0x00F0A040
#define ATL1C_PMCTRL_OTHER_KEEP     0xFFF0EF4F
#define ATL1C_PMCTRL_OTHER_SET      0x00002000

/* PMCTRL layout the alx parts get, ASPM itself stays off */
#define ALX_PMCTRL_KEEP             0x10004707
#define ALX_PMCTRL_DEFAULT          0x0CF4A040

#define ATL_MAC_CTRL_SPEED_MASK     (ATL_MAC_CTRL_SPEED_10_100 | ATL_MAC_CTRL_SPEED_1000)

/* Every MAC_CTRL bit the link setup decides on */
#define ATL_MAC_CTRL_OPTIONS        (ATL_MAC_CTRL_SPEED_MASK | ATL_MAC_CTRL_FULLD | \
                                     ATL_MAC_CTRL_PROMISC_EN | ATL_MAC_CTRL_MULTIALL_EN | \
                                     ATL_MAC_CTRL_BRD_EN | ATL_MAC_CTRL_RX_EN | \
                                     ATL_MAC_CTRL_TXFC_EN | ATL_MAC_CTRL_RXFC_EN | \
                                     ATL_MAC_CTRL_VLANSTRIP | ATL_MAC_CTRL_LPBACK_EN | \
                                     ATL_MAC_CTRL_SINGLE_PAUSE | ATL_MAC_CTRL_CRC_PAD)

/* What the debugger link always turns on */
#define ATL_MAC_CTRL_LINK_DEFAULTS  (ATL_MAC_CTRL_BRD_EN | ATL_MAC_CTRL_MULTIALL_EN | \
                                     ATL_MAC_CTRL_RX_EN | ATL_MAC_CTRL_PROMISC_EN | \
                                     ATL_MAC_CTRL_TXFC_EN | ATL_MAC_CTRL_RXFC_EN | \
                                     ATL_MAC_CTRL_VLANSTRIP | ATL_MAC_CTRL_SINGLE_PAUSE | \
                                     ATL_MAC_CTRL_CRC_PAD)

/* Bits dropped when the speed is unknown */
#define ATL_MAC_CTRL_UNKNOWN_SPEED  (ATL_MAC_CTRL_FULLD | ATL_MAC_CTRL_BRD_EN | \
                                     ATL_MAC_CTRL_MULTIALL_EN | ATL_MAC_CTRL_RX_EN | \
                                     ATL_MAC_CTRL_PROMISC_EN)

#define ATL_LINK_SPEED_UNKNOWN      0xFFFF

typedef struct _ATL_REG_VALUE
{
    ULONG Offset;
    ULONG Value;
} ATL_REG_VALUE, *PATL_REG_VALUE;

/* SRAM split the L2C-B needs */
static const ATL_REG_VALUE AtlL2cbSramLayout[] =
{
    { ATL_REG_SRAM_RXF_LEN,   0x000002A0 },
    { ATL_REG_SRAM_TXF_LEN,   0x00000100 },
    { ATL_REG_SRAM_RXF_ADDR,  0x029F0000 },
    { ATL_REG_SRAM_RFD0_INFO, 0x02BF02A0 },
    { ATL_REG_SRAM_TXF_ADDR,  0x03BF02C0 },
    { ATL_REG_SRAM_TRD_ADDR,  0x03DF03C0 },
    { ATL_REG_TXF_WATER_MARK, 0 },
    { ATL_REG_RXD_DMA_CTRL,   0 },
};

/* FUNCTIONS ******************************************************************/

BOOLEAN
AtlIsAlx(
    _In_ PATL_ADAPTER Adapter)
{
    return Adapter->DeviceId == ATL_DEV_AR8162 || Adapter->DeviceId == ATL_DEV_AR8161;
}

static
BOOLEAN
AtlIsRevA(
    _In_ PATL_ADAPTER Adapter)
{
    UCHAR Rev = Adapter->Revision >> ATL_REV_SHIFT;

    return Rev == ATL_REV_A0 || Rev == ATL_REV_A1;
}

static
BOOLEAN
AtlIsRevAWithCr(
    _In_ PATL_ADAPTER Adapter)
{
    return AtlIsRevA(Adapter) && (Adapter->Revision & ATL_REV_WITH_CR);
}

static
BOOLEAN
AtlNeedsSecondRead(
    _In_ PATL_ADAPTER Adapter)
{
    /* The L1C can return a stale value once the link is up */
    return Adapter->KdNet->LinkSpeed != 0 && Adapter->Chip == ATL_CHIP_L1C;
}

ULONG
AtlRead32(
    _In_ PATL_ADAPTER Adapter,
    _In_ ULONG Offset)
{
    PULONG Register = (PULONG)(Adapter->Registers + Offset);
    ULONG Value;

    Value = READ_REGISTER_ULONG(Register);
    if (AtlNeedsSecondRead(Adapter))
        Value = READ_REGISTER_ULONG(Register);

    return Value;
}

USHORT
AtlRead16(
    _In_ PATL_ADAPTER Adapter,
    _In_ ULONG Offset)
{
    PUSHORT Register = (PUSHORT)(Adapter->Registers + Offset);
    USHORT Value;

    Value = READ_REGISTER_USHORT(Register);
    if (AtlNeedsSecondRead(Adapter))
        Value = READ_REGISTER_USHORT(Register);

    return Value;
}

VOID
AtlWrite32(
    _In_ PATL_ADAPTER Adapter,
    _In_ ULONG Offset,
    _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((PULONG)(Adapter->Registers + Offset), Value);
}

VOID
AtlWrite16(
    _In_ PATL_ADAPTER Adapter,
    _In_ ULONG Offset,
    _In_ USHORT Value)
{
    WRITE_REGISTER_USHORT((PUSHORT)(Adapter->Registers + Offset), Value);
}

static
VOID
AtlModify32(
    _In_ PATL_ADAPTER Adapter,
    _In_ ULONG Offset,
    _In_ ULONG Clear,
    _In_ ULONG Set)
{
    ULONG Value;

    Value = AtlRead32(Adapter, Offset);
    AtlWrite32(Adapter, Offset, (Value & ~Clear) | Set);
}

/**
 * @brief Polls a register until every bit in Mask reads back clear.
 *
 * @param[in] DelayFirst
 * Stall before each read instead of after each busy read.
 *
 * @return FALSE when the bits stayed set for all of Tries.
 */
BOOLEAN
AtlPollClear(
    _In_ PATL_ADAPTER Adapter,
    _In_ ULONG Offset,
    _In_ ULONG Mask,
    _In_ ULONG Tries,
    _In_ ULONG DelayUs,
    _In_ BOOLEAN DelayFirst,
    _Out_opt_ PULONG LastValue)
{
    BOOLEAN Cleared = FALSE;
    ULONG Value = 0;
    ULONG Try;

    for (Try = 0; Try < Tries; Try++)
    {
        if (DelayFirst)
            KeStallExecutionProcessor(DelayUs);

        Value = AtlRead32(Adapter, Offset);
        if (!(Value & Mask))
        {
            Cleared = TRUE;
            break;
        }

        if (!DelayFirst)
            KeStallExecutionProcessor(DelayUs);
    }

    if (LastValue != NULL)
        *LastValue = Value;

    return Cleared;
}

VOID
AtlReadPciConfig(
    _In_ PATL_ADAPTER Adapter,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Offset,
    _In_ ULONG Length)
{
    struct _DEBUG_DEVICE_DESCRIPTOR *Device = Adapter->KdNet->Device;

    KdGetPciDataByOffset(Device->Bus, Device->Slot, Buffer, Offset, Length);
}

VOID
AtlWritePciConfig(
    _In_ PATL_ADAPTER Adapter,
    _In_reads_bytes_(Length) PVOID Buffer,
    _In_ ULONG Offset,
    _In_ ULONG Length)
{
    struct _DEBUG_DEVICE_DESCRIPTOR *Device = Adapter->KdNet->Device;

    KdSetPciDataByOffset(Device->Bus, Device->Slot, Buffer, Offset, Length);
}

/* PCIe ***********************************************************************/

/**
 * @brief ASPM setup for the atl1c family, with L0s and L1 left off.
 *
 * Windows never hands this a link speed, so the L1 timer is always 1.
 */
static
VOID
Atl1cDisableAspm(
    _In_ PATL_ADAPTER Adapter)
{
    USHORT DeviceId = Adapter->DeviceId;
    ULONG PmCtrl;

    PmCtrl = AtlRead32(Adapter, ATL_REG_PMCTRL);
    PmCtrl = (PmCtrl & ~ATL1C_PMCTRL_CLEAR) | ATL1C_PMCTRL_SET;
    PmCtrl = (PmCtrl & ~ATL_PMCTRL_L1_TIMER_MASK) |
             (ATL1C_PMCTRL_L1_TIMER_DEF << ATL_PMCTRL_L1_TIMER_SHIFT);

    if (DeviceId == ATL_DEV_L2CB || DeviceId == ATL_DEV_L1D ||
        DeviceId == ATL_DEV_L2CB2 || DeviceId == ATL_DEV_L1D_2)
    {
        PmCtrl = (PmCtrl & ATL1C_PMCTRL_L1D_KEEP) | ATL1C_PMCTRL_L1D_SET;
        PmCtrl &= ~ATL_PMCTRL_L0S_EN;
    }
    else
    {
        PmCtrl = (PmCtrl & ATL1C_PMCTRL_OTHER_KEEP) | ATL1C_PMCTRL_OTHER_SET;
    }

    AtlWrite32(Adapter, ATL_REG_PMCTRL, PmCtrl);
}

static
VOID
AlxDisableAspm(
    _In_ PATL_ADAPTER Adapter)
{
    ULONG Defaults = ALX_PMCTRL_DEFAULT;
    ULONG PmCtrl;

    PmCtrl = AtlRead32(Adapter, ATL_REG_PMCTRL);
    if (AtlIsRevAWithCr(Adapter))
        Defaults |= ATL_PMCTRL_L1_SRDS_EN;

    AtlWrite32(Adapter, ATL_REG_PMCTRL, (PmCtrl & ALX_PMCTRL_KEEP) | Defaults);
}

static
VOID
Atl1cTunePcie(
    _In_ PATL_ADAPTER Adapter)
{
    USHORT DeviceId = Adapter->DeviceId;
    ULONG Master;

    Master = AtlRead32(Adapter, ATL_REG_MASTER);
    AtlWrite32(Adapter, ATL_REG_MASTER, Master & ~ATL_MASTER_PCLKSEL_SRDS);

    if (DeviceId == ATL_DEV_L2C || DeviceId == ATL_DEV_L1C)
        AtlModify32(Adapter, ATL_REG_PHYMISC, 0, ATL_PHYMISC_FORCE_RCV_DET);
    else if (!(Master & ATL_MASTER_WAKEN_25M))
        AtlWrite32(Adapter, ATL_REG_MASTER, (Master & ~ATL_MASTER_PCLKSEL_SRDS) | ATL_MASTER_WAKEN_25M);

    if (DeviceId == ATL_DEV_L2CB && Adapter->Revision == ATL_REV_L2CB_C0)
    {
        AtlModify32(Adapter, ATL_REG_PHYMISC2, 0, ATL_PHYMISC2_SERDES_TH);
        if (!Adapter->ExtSyncPatch)
            AtlModify32(Adapter, ATL_REG_LNK_CTRL, 0, ATL_LNK_CTRL_EXT_SYNC);
    }

    if (DeviceId == ATL_DEV_L2CB || DeviceId == ATL_DEV_L1D)
    {
        AtlModify32(Adapter, ATL_REG_PMCTRL, 0, ATL_PMCTRL_CLKREQ_EN);
        AtlModify32(Adapter, ATL_REG_DMA_DBG, ATL_DMA_DBG_VENDOR_MSG, 0);
    }

    if (Adapter->PhyMiscPatch)
        AtlModify32(Adapter, ATL_REG_PHYMISC, ATL_PHYMISC_PATCH_MASK, ATL_PHYMISC_PATCH_VALUE);
}

static
VOID
AlxTunePcie(
    _In_ PATL_ADAPTER Adapter)
{
    const ULONG Clocks = ATL_MASTER_PCLKSEL_SRDS | ATL_MASTER_WAKEN_25M;
    ULONG Master;

    Master = AtlRead32(Adapter, ATL_REG_MASTER);
    if (AtlIsRevAWithCr(Adapter))
    {
        if ((Master & Clocks) != Clocks)
            AtlWrite32(Adapter, ATL_REG_MASTER, Master | Clocks);
    }
    else if (!(Master & ATL_MASTER_WAKEN_25M) || (Master & ATL_MASTER_PCLKSEL_SRDS))
    {
        AtlWrite32(Adapter, ATL_REG_MASTER, (Master & ~ATL_MASTER_PCLKSEL_SRDS) | ATL_MASTER_WAKEN_25M);
    }
}

/**
 * @brief Puts the function in D0 with decoding on and clears PCIe error state.
 */
static
VOID
AtlResetPcie(
    _In_ PATL_ADAPTER Adapter)
{
    BOOLEAN Alx = AtlIsAlx(Adapter);
    USHORT Command = 0;
    USHORT Value;

    AtlReadPciConfig(Adapter, &Command, ATL_PCI_CFG_COMMAND, sizeof(Command));
    if (!(Command & ATL_PCI_COMMAND_DECODE) || (Command & ATL_PCI_COMMAND_INTX_OFF))
    {
        Value = (Command & ~ATL_PCI_COMMAND_INTX_OFF) | ATL_PCI_COMMAND_DECODE;
        AtlWritePciConfig(Adapter, &Value, ATL_PCI_CFG_COMMAND, sizeof(Value));
    }

    Value = 0;
    AtlWritePciConfig(Adapter, &Value, ATL_PCI_CFG_PMCSR, sizeof(Value));

    if (Alx)
        AtlModify32(Adapter, ATL_REG_PDLL_TRNS1, ATL_PDLL_TRNS1_D3PLLOFF_EN, 0);
    else
        AtlModify32(Adapter, ATL_REG_LTSSM_ID_CTRL, ATL_LTSSM_ID_WRO_EN, 0);

    AtlModify32(Adapter, ATL_REG_UE_SVRT, ATL_UE_SVRT_DLP | ATL_UE_SVRT_FCP, 0);

    Value = ATL_PCI_DEV_STATUS_ERRORS;
    AtlWritePciConfig(Adapter, &Value, ATL_PCI_CFG_DEV_STATUS, sizeof(Value));

    if (Alx)
    {
        AlxTunePcie(Adapter);
        AlxDisableAspm(Adapter);
    }
    else
    {
        Atl1cTunePcie(Adapter);
        Atl1cDisableAspm(Adapter);
    }

    KeStallExecutionProcessor(10);
}

/* MAC ************************************************************************/

static
BOOLEAN
AtlStopMac(
    _In_ PATL_ADAPTER Adapter)
{
    ULONG RxQueue, TxQueue, MacCtrl;

    RxQueue = AtlRead32(Adapter, ATL_REG_RXQ0);
    TxQueue = AtlRead32(Adapter, ATL_REG_TXQ0);
    MacCtrl = AtlRead32(Adapter, ATL_REG_MAC_CTRL);

    AtlWrite32(Adapter, ATL_REG_RXQ0, RxQueue & ~ATL_RXQ0_EN);
    AtlWrite32(Adapter, ATL_REG_TXQ0, TxQueue & ~ATL_TXQ0_EN);

    if (AtlIsAlx(Adapter))
        KeStallExecutionProcessor(40);
    else if (!AtlPollClear(Adapter, ATL_REG_MAC_STS, ATL_MAC_STS_QUEUES_BUSY, 50, 20, FALSE, NULL))
        return FALSE;

    AtlWrite32(Adapter, ATL_REG_MAC_CTRL, MacCtrl & ~(ATL_MAC_CTRL_TX_EN | ATL_MAC_CTRL_RX_EN));
    return AtlPollClear(Adapter, ATL_REG_MAC_STS, ATL_MAC_STS_IDLE_MASK, 50, 10, FALSE, NULL);
}

static
VOID
AtlStartMac(
    _In_ PATL_ADAPTER Adapter,
    _In_ ULONG Options)
{
    ULONG RxQueue, TxQueue, MacCtrl;

    RxQueue = AtlRead32(Adapter, ATL_REG_RXQ0);
    TxQueue = AtlRead32(Adapter, ATL_REG_TXQ0);
    MacCtrl = AtlRead32(Adapter, ATL_REG_MAC_CTRL);

    AtlWrite32(Adapter, ATL_REG_RXQ0, RxQueue | ATL_RXQ0_EN);
    AtlWrite32(Adapter, ATL_REG_TXQ0, TxQueue | ATL_TXQ0_EN);

    MacCtrl = (MacCtrl & ~ATL_MAC_CTRL_OPTIONS) | Options;
    AtlWrite32(Adapter, ATL_REG_MAC_CTRL, MacCtrl | ATL_MAC_CTRL_TX_EN);
}

/**
 * @brief Starts the MAC with the speed and duplex the PHY settled on.
 */
VOID
AtlApplyLinkSettings(
    _In_ PATL_ADAPTER Adapter)
{
    PKDNET_SHARED_DATA KdNet = Adapter->KdNet;
    ULONG Options = ATL_MAC_CTRL_LINK_DEFAULTS;

    if (KdNet->LinkSpeed == 1000)
        Options |= ATL_MAC_CTRL_SPEED_1000;
    else
        Options |= ATL_MAC_CTRL_SPEED_10_100;

    if (KdNet->LinkDuplex == 1)
        Options |= ATL_MAC_CTRL_FULLD;

    if (KdNet->LinkSpeed == ATL_LINK_SPEED_UNKNOWN)
        Options &= ~ATL_MAC_CTRL_UNKNOWN_SPEED;

    AtlStartMac(Adapter, Options);
}

static
BOOLEAN
Atl1cResetMac(
    _In_ PATL_ADAPTER Adapter)
{
    ULONG Master, Serdes;

    AtlWrite32(Adapter, ATL_REG_IMR, 0);
    AtlWrite32(Adapter, ATL_REG_ISR, ATL_ISR_DIS);

    if (!AtlStopMac(Adapter))
        return FALSE;

    Master = AtlRead32(Adapter, ATL_REG_MASTER);
    AtlWrite32(Adapter, ATL_REG_MASTER, Master | ATL_MASTER_DMA_MAC_RST | ATL_MASTER_OOB_DIS);
    if (!AtlPollClear(Adapter, ATL_REG_MASTER, ATL_MASTER_DMA_MAC_RST, 50, 20, FALSE, NULL))
        return FALSE;

    AtlWrite32(Adapter, ATL_REG_MASTER, (Master | ATL_MASTER_OOB_DIS) & ~ATL_MASTER_DMA_MAC_RST);
    AtlModify32(Adapter, ATL_REG_MAC_CTRL, 0, ATL_MAC_CTRL_WOLSPED_SWEN);

    Serdes = AtlRead32(Adapter, ATL_REG_SERDES);
    switch (Adapter->DeviceId)
    {
        case ATL_DEV_L1D_2:
        case ATL_DEV_L2CB2:
            AtlWrite32(Adapter, ATL_REG_SERDES,
                       Serdes | ATL_SERDES_MACCLK_SLWDWN | ATL_SERDES_PHYCLK_SLWDWN);
            break;

        case ATL_DEV_L2CB:
            AtlWrite32(Adapter, ATL_REG_SERDES, Serdes & ~ATL_SERDES_PHYCLK_SLWDWN);
            break;

        default:
            break;
    }

    return TRUE;
}

/**
 * @brief Recalibrates the internal oscillator after a MAC reset.
 */
static
VOID
AlxResetOscillator(
    _In_ PATL_ADAPTER Adapter)
{
    UCHAR Rev = Adapter->Revision >> ATL_REV_SHIFT;
    ULONG Misc, Misc2;

    AtlModify32(Adapter, ATL_REG_MISC3, ATL_MISC3_25M_NOTO_INTNL | ATL_MISC3_25M_BY_SW,
                ATL_MISC3_25M_NOTO_INTNL);

    Misc = AtlRead32(Adapter, ATL_REG_MISC) & ~ATL_MISC_INTNLOSC_OPEN;
    if (Rev == ATL_REV_B0)
    {
        /* A rising edge on the open bit latches the new value */
        AtlWrite32(Adapter, ATL_REG_MISC, Misc | ATL_MISC_PSW_OCP_DEF);
        AtlWrite32(Adapter, ATL_REG_MISC, Misc | ATL_MISC_PSW_OCP_DEF | ATL_MISC_INTNLOSC_OPEN);

        Misc2 = AtlRead32(Adapter, ATL_REG_MISC2) & ~ATL_MISC2_CALB_START;
        AtlWrite32(Adapter, ATL_REG_MISC2, Misc2);
        AtlWrite32(Adapter, ATL_REG_MISC2, Misc2 | ATL_MISC2_CALB_START);
    }
    else
    {
        if (Rev <= ATL_REV_A1)
            Misc &= ~ATL_MISC_ISO_EN;

        AtlWrite32(Adapter, ATL_REG_MISC, Misc | ATL_MISC_INTNLOSC_OPEN);
        AtlWrite32(Adapter, ATL_REG_MISC, Misc);
    }

    KeStallExecutionProcessor(20);
}

static
BOOLEAN
AlxResetMac(
    _In_ PATL_ADAPTER Adapter)
{
    const ULONG AspmBits = ATL_PMCTRL_L1_EN | ATL_PMCTRL_L0S_EN;
    BOOLEAN Fixup = AtlIsRevAWithCr(Adapter);
    ULONG PmCtrl = 0;
    ULONG Master;
    ULONG Tries;

    AtlWrite32(Adapter, ATL_REG_MSIX_MASK, 0xFFFFFFFF);
    AtlWrite32(Adapter, ATL_REG_IMR, 0);
    AtlWrite32(Adapter, ATL_REG_ISR, ATL_ISR_DIS);

    if (!AtlStopMac(Adapter))
        return FALSE;

    AtlWrite32(Adapter, ATL_REG_RFD_PIDX, 1);

    /* Rev A parts with CR must leave ASPM while the MAC resets */
    if (Fixup)
    {
        PmCtrl = AtlRead32(Adapter, ATL_REG_PMCTRL);
        if (PmCtrl & AspmBits)
            AtlWrite32(Adapter, ATL_REG_PMCTRL, PmCtrl & ~AspmBits);
    }

    Master = AtlRead32(Adapter, ATL_REG_MASTER);
    AtlWrite32(Adapter, ATL_REG_MASTER, Master | ATL_MASTER_DMA_MAC_RST | ATL_MASTER_OOB_DIS);
    KeStallExecutionProcessor(10);

    /* The RFD index and then the reset bit share one budget of 50 polls */
    for (Tries = 0; Tries < 50; Tries++)
    {
        if (AtlRead32(Adapter, ATL_REG_RFD_PIDX) == 0)
            break;

        KeStallExecutionProcessor(10);
    }

    for (; Tries < 50; Tries++)
    {
        Master = AtlRead32(Adapter, ATL_REG_MASTER);
        if (!(Master & ATL_MASTER_DMA_MAC_RST))
            break;

        KeStallExecutionProcessor(10);
    }

    if (Tries == 50)
        return FALSE;

    KeStallExecutionProcessor(10);

    if (Fixup)
    {
        AtlWrite32(Adapter, ATL_REG_MASTER, Master | ATL_MASTER_PCLKSEL_SRDS);
        if (PmCtrl & AspmBits)
            AtlWrite32(Adapter, ATL_REG_PMCTRL, PmCtrl);
    }

    AlxResetOscillator(Adapter);
    AtlModify32(Adapter, ATL_REG_MAC_CTRL, 0, ATL_MAC_CTRL_WOLSPED_SWEN);
    AtlModify32(Adapter, ATL_REG_SERDES, 0, ATL_SERDES_MACCLK_SLWDWN | ATL_SERDES_PHYCLK_SLWDWN);
    return TRUE;
}

BOOLEAN
AtlResetMac(
    _In_ PATL_ADAPTER Adapter)
{
    if (AtlIsAlx(Adapter))
        return AlxResetMac(Adapter);

    return Atl1cResetMac(Adapter);
}

/* Station address ************************************************************/

static
VOID
AtlReadStationRegisters(
    _In_ PATL_ADAPTER Adapter,
    _Out_writes_(6) PUCHAR Address)
{
    ULONG Low, High;

    Low = AtlRead32(Adapter, ATL_REG_STAD0);
    High = AtlRead32(Adapter, ATL_REG_STAD1);

    Address[0] = (UCHAR)(High >> 8);
    Address[1] = (UCHAR)High;
    Address[2] = (UCHAR)(Low >> 24);
    Address[3] = (UCHAR)(Low >> 16);
    Address[4] = (UCHAR)(Low >> 8);
    Address[5] = (UCHAR)Low;
}

static
BOOLEAN
AtlIsValidAddress(
    _In_reads_(6) PUCHAR Address)
{
    ULONG Index;

    if (Address[0] & 1)
        return FALSE;

    for (Index = 0; Index < 6; Index++)
    {
        if (Address[Index] != 0)
            return TRUE;
    }

    return FALSE;
}

static
VOID
AtlL2cbToggleOtpPhy(
    _In_ PATL_ADAPTER Adapter,
    _In_ BOOLEAN Loading)
{
    USHORT Data;

    AtlPhyDbgRead(Adapter, ATL_PHYDBG_ANACTRL, &Data);
    if (Loading)
        Data &= ~ATL_ANACTRL_GATE_80;
    else
        Data |= ATL_ANACTRL_GATE_80;
    AtlPhyDbgWrite(Adapter, ATL_PHYDBG_ANACTRL, Data);

    AtlPhyDbgRead(Adapter, ATL_PHYDBG_GREENCFG, &Data);
    if (Loading)
        Data |= ATL_GREENCFG_08;
    else
        Data &= ~ATL_GREENCFG_08;
    AtlPhyDbgWrite(Adapter, ATL_PHYDBG_GREENCFG, Data);

    KeStallExecutionProcessor(20);
}

static
BOOLEAN
Atl1cLoadAddress(
    _In_ PATL_ADAPTER Adapter,
    _Out_writes_(6) PUCHAR Address)
{
    USHORT DeviceId = Adapter->DeviceId;
    BOOLEAN OtpClock = (DeviceId == ATL_DEV_L2C || DeviceId == ATL_DEV_L1C);
    BOOLEAN L2cb = (DeviceId == ATL_DEV_L2CB || DeviceId == ATL_DEV_L2CB2);
    BOOLEAN Shadow, Loaded = TRUE;
    ULONG Twsi, OtpCtrl, Master;

    AtlReadStationRegisters(Adapter, Address);
    if (AtlIsValidAddress(Address))
        return TRUE;

    Twsi = AtlRead32(Adapter, ATL_REG_TWSI_DBG);
    OtpCtrl = AtlRead32(Adapter, ATL_REG_OTP_CTRL);
    Master = AtlRead32(Adapter, ATL_REG_MASTER);

    Shadow = (Twsi & ATL_TWSI_DBG_DEV_EXIST) || (Master & ATL_MASTER_OTP_FLG);
    if (Shadow)
    {
        /* Windows only rewrites the OTP clock when it is already on */
        if (OtpClock && (OtpCtrl & ATL_OTP_CTRL_CLK_EN))
        {
            AtlWrite32(Adapter, ATL_REG_OTP_CTRL, OtpCtrl | ATL_OTP_CTRL_CLK_EN);
            KeStallExecutionProcessor(5);
        }

        if (L2cb)
            AtlL2cbToggleOtpPhy(Adapter, TRUE);

        AtlModify32(Adapter, ATL_REG_SLD, 0, ATL_SLD_START);
        Loaded = AtlPollClear(Adapter, ATL_REG_SLD, ATL_SLD_START, 100, 1000, TRUE, NULL);
    }

    if (OtpClock)
    {
        AtlWrite32(Adapter, ATL_REG_OTP_CTRL, OtpCtrl & ~ATL_OTP_CTRL_CLK_EN);
        KeStallExecutionProcessor(5);
    }

    if (Shadow && L2cb)
        AtlL2cbToggleOtpPhy(Adapter, FALSE);

    if (Loaded)
    {
        AtlReadStationRegisters(Adapter, Address);
        if (AtlIsValidAddress(Address))
            return TRUE;
    }

    RtlCopyMemory(Address, AtlDefaultAddress, sizeof(AtlDefaultAddress));
    return FALSE;
}

/**
 * @brief Runs one autoload engine: wait idle, kick it, wait for it to finish.
 */
static
BOOLEAN
AlxRunAutoload(
    _In_ PATL_ADAPTER Adapter,
    _In_ ULONG Offset,
    _In_ ULONG BusyMask,
    _In_ ULONG StartBit)
{
    ULONG Value;

    if (!AtlPollClear(Adapter, Offset, BusyMask, 100, 1000, FALSE, &Value))
        return FALSE;

    AtlWrite32(Adapter, Offset, Value | StartBit);
    return AtlPollClear(Adapter, Offset, StartBit, 100, 1000, TRUE, NULL);
}

static
BOOLEAN
AlxLoadAddress(
    _In_ PATL_ADAPTER Adapter,
    _Out_writes_(6) PUCHAR Address)
{
    BOOLEAN TriedShadow = FALSE;
    BOOLEAN TriedEfuse = FALSE;

    for (;;)
    {
        AtlReadStationRegisters(Adapter, Address);
        if (AtlIsValidAddress(Address))
            return TRUE;

        if (!TriedShadow)
        {
            if (!AlxRunAutoload(Adapter, ATL_REG_SLD, ATL_SLD_BUSY, ATL_SLD_START))
                break;

            TriedShadow = TRUE;
            continue;
        }

        if (TriedEfuse || !(AtlRead32(Adapter, ATL_REG_EFLD) & ATL_EFLD_PRESENT))
            break;

        if (!AlxRunAutoload(Adapter, ATL_REG_EFLD, ATL_EFLD_BUSY, ATL_EFLD_START))
            break;

        TriedEfuse = TRUE;
    }

    RtlCopyMemory(Address, AtlDefaultAddress, sizeof(AtlDefaultAddress));
    return FALSE;
}

/**
 * @brief Fetches the factory address, falling back to a fixed one.
 *
 * Windows ignores whether the lookup worked, so this does too.
 */
VOID
AtlReadPermanentAddress(
    _In_ PATL_ADAPTER Adapter,
    _Out_writes_(6) PUCHAR Address)
{
    if (AtlIsAlx(Adapter))
        AlxLoadAddress(Adapter, Address);
    else
        Atl1cLoadAddress(Adapter, Address);
}

/* Rings and MAC programming **************************************************/

static
VOID
AtlSetupRings(
    _In_ PATL_ADAPTER Adapter)
{
    PHYSICAL_ADDRESS TxBuffer;
    ULONG Index;

    RtlZeroMemory(Adapter->TxRing, sizeof(Adapter->TxRing));
    RtlZeroMemory(Adapter->RxReturnRing, sizeof(Adapter->RxReturnRing));
    RtlZeroMemory(Adapter->RxFreeRing, sizeof(Adapter->RxFreeRing));
    RtlZeroMemory(Adapter->TxBuffer, sizeof(Adapter->TxBuffer));
    RtlZeroMemory(Adapter->RxBuffer, sizeof(Adapter->RxBuffer));

    Adapter->TxConsumer = 0;
    Adapter->RxConsumer = 0;
    Adapter->RxProducer = ATL_RX_RING_SIZE - 1;
    Adapter->TxProducer = 0;

    /* Only one frame is ever in flight, so every TPD shares the buffer */
    TxBuffer = KdGetPhysicalAddress(Adapter->TxBuffer);
    for (Index = 0; Index < ATL_TX_RING_SIZE; Index++)
    {
        Adapter->TxRing[Index].Address = TxBuffer.QuadPart;
        Adapter->TxRing[Index].Flags = (Adapter->TxRing[Index].Flags | ATL_TPD_EOP) & ~ATL_TPD_ETHTYPE;
    }

    for (Index = 0; Index < ATL_RX_RING_SIZE; Index++)
        Adapter->RxFreeRing[Index] = KdGetPhysicalAddress(Adapter->RxBuffer[Index]).QuadPart;
}

static
VOID
AtlProgramMac(
    _In_ PATL_ADAPTER Adapter,
    _In_ PHYSICAL_ADDRESS TxRing,
    _In_ PHYSICAL_ADDRESS RxReturnRing,
    _In_ PHYSICAL_ADDRESS RxFreeRing)
{
    PUCHAR Mac = Adapter->KdNet->TargetMacAddress;
    BOOLEAN Alx = AtlIsAlx(Adapter);
    USHORT DeviceId = Adapter->DeviceId;
    USHORT ConfigDeviceId = 0;
    ULONG Value, RxfSize, Reserve, DevCtrl, MaxReadRequest;
    ULONG Index;

    if (Alx)
        AtlReadPciConfig(Adapter, &ConfigDeviceId, ATL_PCI_CFG_DEVICE_ID, sizeof(ConfigDeviceId));

    AtlWrite32(Adapter, ATL_REG_STAD0,
               ((ULONG)Mac[2] << 24) | ((ULONG)Mac[3] << 16) | ((ULONG)Mac[4] << 8) | Mac[5]);
    AtlWrite32(Adapter, ATL_REG_STAD1, ((ULONG)Mac[0] << 8) | Mac[1]);
    AtlWrite32(Adapter, ATL_REG_HASH_TBL0, 0);
    AtlWrite32(Adapter, ATL_REG_HASH_TBL1, 0);
    AtlModify32(Adapter, ATL_REG_MAC_CTRL, 0, ATL_MAC_CTRL_HASH_ALG_HI5B);

    /* Windows reads the wake setup once before clearing it */
    (VOID)AtlRead32(Adapter, ATL_REG_WOL0);
    AtlWrite32(Adapter, ATL_REG_WOL0, 0);

    if (Alx)
    {
        AtlWrite32(Adapter, ATL_REG_CLK_GATE, ALX_CLK_GATE_ALL);
        if ((Adapter->Revision >> ATL_REV_SHIFT) == ATL_REV_B0)
            AtlWrite32(Adapter, ATL_REG_IDLE_DECISN_TIMER, ATL_IDLE_DECISN_TIMER_DEF);
    }
    else
    {
        AtlWrite32(Adapter, ATL_REG_CLK_GATE, (DeviceId == ATL_DEV_L1D) ? 0 : ATL1C_CLK_GATE_ALL);
    }

    AtlWrite32(Adapter, ATL_REG_TX_BASE_ADDR_HI, TxRing.HighPart);
    AtlWrite32(Adapter, ATL_REG_TPD_RING_SZ, ATL_TX_RING_SIZE);
    AtlWrite32(Adapter, ATL_REG_TPD_PRI0_ADDR_LO, TxRing.LowPart);
    AtlWrite32(Adapter, ATL_REG_RX_BASE_ADDR_HI, RxFreeRing.HighPart);
    AtlWrite32(Adapter, ATL_REG_RFD_ADDR_LO, RxFreeRing.LowPart);
    AtlWrite32(Adapter, ATL_REG_RRD_ADDR_LO, RxReturnRing.LowPart);
    AtlWrite32(Adapter, ATL_REG_RFD_BUF_SZ, ATL_BUFFER_SIZE);
    AtlWrite32(Adapter, ATL_REG_RRD_RING_SZ, ATL_RX_RING_SIZE);
    AtlWrite32(Adapter, ATL_REG_RFD_RING_SZ, ATL_RX_RING_SIZE);
    AtlWrite32(Adapter, ATL_REG_SMB_TIMER, 0);

    if (!Alx && DeviceId == ATL_DEV_L2CB)
    {
        for (Index = 0; Index < RTL_NUMBER_OF(AtlL2cbSramLayout); Index++)
            AtlWrite32(Adapter, AtlL2cbSramLayout[Index].Offset, AtlL2cbSramLayout[Index].Value);
    }

    AtlWrite32(Adapter, ATL_REG_SRAM_LOAD_PTR, 1);
    AtlModify32(Adapter, ATL_REG_MASTER, 0,
                ATL_MASTER_SYSALVTIMER_EN | ATL_MASTER_IRQMOD1_EN | ATL_MASTER_IRQMOD2_EN);

    /* Interrupts are never used, moderation stays off */
    AtlWrite32(Adapter, ATL_REG_IRQ_MODU_TIMER, 0);
    AtlWrite32(Adapter, ATL_REG_TINT_TPD_THRSHLD, ATL_TX_RING_SIZE / 3);
    AtlWrite32(Adapter, ATL_REG_TINT_TIMER, 0);
    AtlWrite32(Adapter, ATL_REG_INT_RETRIG, ATL_INT_RETRIG_TO);

    AtlWrite32(Adapter, ATL_REG_MTU, ATL_MTU + 8);
    if (Alx && ATL_MTU > 1514)
        AtlModify32(Adapter, ATL_REG_MAC_CTRL, ATL_MAC_CTRL_FAST_PAUSE, 0);

    if (ATL_MTU + 8 < ATL_TXQ1_JUMBO_TSO_MAX)
        Value = (ATL_MTU + 15) >> 3;
    else
        Value = ATL_TXQ1_JUMBO_TSO_MAX >> 3;
    if (Alx)
        Value |= ATL_TXQ1_ERRLGPKT_DROP_EN;
    AtlWrite32(Adapter, ATL_REG_TXQ1, Value);

    DevCtrl = AtlRead32(Adapter, ATL_REG_DEV_CTRL);
    MaxReadRequest = (DevCtrl >> ATL_DEV_CTRL_MAXRRS_SHIFT) & ATL_DEV_CTRL_MAXRRS_MASK;
    if (MaxReadRequest < ATL_DEV_CTRL_MAXRRS_MIN)
    {
        DevCtrl &= ~(ATL_DEV_CTRL_MAXRRS_MASK << ATL_DEV_CTRL_MAXRRS_SHIFT);
        AtlWrite32(Adapter, ATL_REG_DEV_CTRL,
                   DevCtrl | (ATL_DEV_CTRL_MAXRRS_MIN << ATL_DEV_CTRL_MAXRRS_SHIFT));

        /* Only the atl1c path programs DMA with the corrected value */
        if (!Alx)
            MaxReadRequest = ATL_DEV_CTRL_MAXRRS_MIN;
    }

    if (!Alx && (DeviceId == ATL_DEV_L2CB || DeviceId == ATL_DEV_L2CB2))
        AtlWrite32(Adapter, ATL_REG_TXQ0, ATL_TXQ0_L2CB);
    else
        AtlWrite32(Adapter, ATL_REG_TXQ0, ATL_TXQ0_DEFAULT);

    if (Alx)
        AtlWrite32(Adapter, ATL_REG_HQTPD, ATL_HQTPD_DEFAULT);

    RxfSize = (AtlRead32(Adapter, ATL_REG_SRAM_RXF_LEN) & ATL_SRAM_RXF_LEN_MASK) << 3;
    Reserve = (RxfSize > ATL_SRAM_RXF_LEN_8K) ? ATL_RXF_FLOW_CTRL_RSVD : ATL_MTU_STD_ALGN;
    AtlWrite32(Adapter, ATL_REG_RXQ2,
               (((RxfSize - Reserve) >> 3) & ATL_RXQ2_XON_MASK) | ATL_RXQ2_XOFF_THRESH);

    if (Alx)
    {
        Value = ALX_RXQ0_DEFAULT;
        if (ConfigDeviceId & 1)
            Value |= ALX_RXQ0_ASPM_THRESH_GIGA;
    }
    else
    {
        Value = ATL1C_RXQ0_DEFAULT;
        if ((DeviceId & 1) && DeviceId != ATL_DEV_L1D_2)
            Value |= ATL1C_RXQ0_ASPM_THRUPUT;
    }
    AtlWrite32(Adapter, ATL_REG_RXQ0, Value);

    AtlWrite32(Adapter, ATL_REG_RFD_PIDX, ATL_RX_RING_SIZE - 1);

    Value = ATL_DMA_DEFAULT | (MaxReadRequest << ATL_DMA_RREQ_BLEN_SHIFT);
    if (Alx)
    {
        (VOID)AtlRead32(Adapter, ATL_REG_DMA);
        Value |= ((ULONG)(Adapter->DmaChannels - 1) & ATL_DMA_RCHNL_SEL_MASK) << ATL_DMA_RCHNL_SEL_SHIFT;
    }
    AtlWrite32(Adapter, ATL_REG_DMA, Value);
}

/**
 * @brief Full bring-up from PCIe reset to programmed rings.
 */
BOOLEAN
AtlStartHardware(
    _In_ PATL_ADAPTER Adapter)
{
    PHYSICAL_ADDRESS TxRing, RxReturnRing, RxFreeRing;
    UCHAR Caps;

    AtlResetPcie(Adapter);

    if (!AtlResetMac(Adapter))
        return FALSE;

    AtlSetupRings(Adapter);

    if (!AtlResetPhy(Adapter))
        return FALSE;

    if (Adapter->Chip == ATL_CHIP_L1C || Adapter->Chip == ATL_CHIP_L1D ||
        Adapter->Chip == ATL_CHIP_ALX_GIGA)
    {
        Caps = ATL_CAP_GIGA;
    }
    else
    {
        Caps = ATL_CAP_FAST;
    }

    if (!AtlSetupPhyLink(Adapter, Caps))
        return FALSE;

    /* Windows samples the link status here and ignores it */
    (VOID)AtlRead32(Adapter, ATL_REG_LINK_STATUS);

    TxRing = KdGetPhysicalAddress(Adapter->TxRing);
    RxReturnRing = KdGetPhysicalAddress(Adapter->RxReturnRing);
    RxFreeRing = KdGetPhysicalAddress(Adapter->RxFreeRing);
    AtlProgramMac(Adapter, TxRing, RxReturnRing, RxFreeRing);
    return TRUE;
}
