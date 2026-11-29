/*
 * PROJECT:     ReactOS Qualcomm Atheros KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     MDIO access and PHY bring-up
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdatl.h"

/* How long the PHY gets to report a link, in milliseconds per step */
#define ATL_LINK_POLL_MS            50

typedef struct _ATL_PHY_VALUE
{
    USHORT Register;
    USHORT Value;
} ATL_PHY_VALUE, *PATL_PHY_VALUE;

/* Power saving defaults written at the end of a PHY reset */
static const ATL_PHY_VALUE Atl1cPhyDefaults[] =
{
    { ATL_PHYDBG_ANACTRL,     ATL_ANACTRL_DEF },
    { ATL_PHYDBG_SRDSYSMOD,   ATL_SRDSYSMOD_DEF },
    { ATL_PHYDBG_TST10BTCFG,  ATL_TST10BTCFG_DEF },
    { ATL_PHYDBG_TST100BTCFG, ATL1C_TST100BTCFG_DEF },
};

static const ATL_PHY_VALUE AlxPhyDefaults[] =
{
    { ATL_PHYDBG_TST10BTCFG,  ATL_TST10BTCFG_DEF },
    { ATL_PHYDBG_SRDSYSMOD,   ATL_SRDSYSMOD_DEF },
    { ATL_PHYDBG_TST100BTCFG, ALX_TST100BTCFG_DEF },
    { ATL_PHYDBG_ANACTRL,     ATL_ANACTRL_DEF },
};

typedef struct _ATL_SPEED_CAP
{
    UCHAR Cap;
    USHORT Advertise;
    USHORT Advertise1000;
    ULONG DrvBits;
} ATL_SPEED_CAP, *PATL_SPEED_CAP;

static const ATL_SPEED_CAP AtlSpeedCaps[] =
{
    { ATL_CAP_10_HALF,   ATL_ADVERTISE_10HALF, 0,
      ATL_DRV_PHY_10 },
    { ATL_CAP_10_FULL,   ATL_ADVERTISE_10HALF | ATL_ADVERTISE_10FULL, 0,
      ATL_DRV_PHY_10 | ATL_DRV_PHY_DUPLEX },
    { ATL_CAP_100_HALF,  ATL_ADVERTISE_100HALF, 0,
      ATL_DRV_PHY_100 },
    { ATL_CAP_100_FULL,  ATL_ADVERTISE_100HALF | ATL_ADVERTISE_100FULL, 0,
      ATL_DRV_PHY_100 | ATL_DRV_PHY_DUPLEX },
    { ATL_CAP_1000_FULL, 0, ATL_ADVERTISE_1000FULL,
      ATL_DRV_PHY_1000 | ATL_DRV_PHY_DUPLEX },
};

/* FUNCTIONS ******************************************************************/

static
BOOLEAN
AtlMdioExecute(
    _In_ PATL_ADAPTER Adapter,
    _In_ ULONG Flags,
    _In_ UCHAR Device,
    _In_ USHORT Register,
    _In_ ULONG Command,
    _Out_opt_ PULONG Result)
{
    if (!(Flags & ATL_MDIO_FAST))
        Command |= ATL_MDIO_CLK_25MD128;

    if (Flags & ATL_MDIO_EXTENDED)
    {
        AtlWrite32(Adapter, ATL_REG_MDIO_EXTN,
                   Register | ((ULONG)(Device & ATL_MDIO_EXTN_DEVAD_MASK) << ATL_MDIO_EXTN_DEVAD_SHIFT));
        Command |= ATL_MDIO_MODE_EXT;
    }
    else
    {
        Command |= (ULONG)(Register & ATL_MDIO_REG_MASK) << ATL_MDIO_REG_SHIFT;
    }

    AtlWrite32(Adapter, ATL_REG_MDIO, Command | ATL_MDIO_START | ATL_MDIO_SPRES_PRMBL);
    return AtlPollClear(Adapter, ATL_REG_MDIO, ATL_MDIO_BUSY, 120, 10, FALSE, Result);
}

BOOLEAN
AtlPhyRead(
    _In_ PATL_ADAPTER Adapter,
    _In_ ULONG Flags,
    _In_ UCHAR Device,
    _In_ USHORT Register,
    _Out_ PUSHORT Data)
{
    ULONG Result;

    *Data = 0;
    if (!AtlMdioExecute(Adapter, Flags, Device, Register, ATL_MDIO_OP_READ, &Result))
        return FALSE;

    *Data = (USHORT)Result;
    return TRUE;
}

BOOLEAN
AtlPhyWrite(
    _In_ PATL_ADAPTER Adapter,
    _In_ ULONG Flags,
    _In_ UCHAR Device,
    _In_ USHORT Register,
    _In_ USHORT Data)
{
    return AtlMdioExecute(Adapter, Flags, Device, Register, Data, NULL);
}

VOID
AtlPhyDbgRead(
    _In_ PATL_ADAPTER Adapter,
    _In_ USHORT Register,
    _Out_ PUSHORT Data)
{
    AtlPhyWrite(Adapter, ATL_MDIO_FAST, 0, ATL_MII_DBG_ADDR, Register);
    AtlPhyRead(Adapter, ATL_MDIO_FAST, 0, ATL_MII_DBG_DATA, Data);
}

VOID
AtlPhyDbgWrite(
    _In_ PATL_ADAPTER Adapter,
    _In_ USHORT Register,
    _In_ USHORT Data)
{
    AtlPhyWrite(Adapter, ATL_MDIO_FAST, 0, ATL_MII_DBG_ADDR, Register);
    AtlPhyWrite(Adapter, ATL_MDIO_FAST, 0, ATL_MII_DBG_DATA, Data);
}

static
VOID
AtlPhyDbgModify(
    _In_ PATL_ADAPTER Adapter,
    _In_ USHORT Register,
    _In_ USHORT Clear,
    _In_ USHORT Set)
{
    USHORT Data;

    AtlPhyDbgRead(Adapter, Register, &Data);
    AtlPhyDbgWrite(Adapter, Register, (Data & ~Clear) | Set);
}

static
VOID
AtlPhyExtModify(
    _In_ PATL_ADAPTER Adapter,
    _In_ UCHAR Device,
    _In_ USHORT Register,
    _In_ USHORT Set)
{
    const ULONG Flags = ATL_MDIO_EXTENDED | ATL_MDIO_FAST;
    USHORT Data;

    AtlPhyRead(Adapter, Flags, Device, Register, &Data);
    AtlPhyWrite(Adapter, Flags, Device, Register, Data | Set);
}

static
VOID
AtlPhyWriteDefaults(
    _In_ PATL_ADAPTER Adapter,
    _In_reads_(Count) const ATL_PHY_VALUE *Values,
    _In_ ULONG Count)
{
    ULONG Index;

    for (Index = 0; Index < Count; Index++)
        AtlPhyDbgWrite(Adapter, Values[Index].Register, Values[Index].Value);
}

/**
 * @brief Pulses the PHY core reset with hibernation left off.
 */
static
VOID
AtlPulsePhyReset(
    _In_ PATL_ADAPTER Adapter)
{
    ULONG Control;
    ULONG Index;

    Control = AtlRead32(Adapter, ATL_REG_PHY_CTRL);
    Control = ((Control & ATL_PHY_CTRL_KEEP_MASK) | ATL_PHY_CTRL_RST_ANALOG) & ~ATL_PHY_CTRL_HIB_EN;

    AtlWrite32(Adapter, ATL_REG_PHY_CTRL, Control);
    KeStallExecutionProcessor(10);
    AtlWrite32(Adapter, ATL_REG_PHY_CTRL, Control | ATL_PHY_CTRL_DSPRST_OUT);

    for (Index = 0; Index < 80; Index++)
        KeStallExecutionProcessor(10);
}

static
VOID
AtlDisableEee(
    _In_ PATL_ADAPTER Adapter)
{
    ULONG Lpi;

    Lpi = AtlRead32(Adapter, ATL_REG_LPI_CTRL);
    AtlWrite32(Adapter, ATL_REG_LPI_CTRL, Lpi & ~ATL_LPI_CTRL_EN);
    AtlPhyWrite(Adapter, ATL_MDIO_EXTENDED | ATL_MDIO_FAST, ATL_MIIEXT_ANEG, ATL_MIIEXT_LOCAL_EEEADV, 0);
}

static
VOID
Atl1cResetPhy(
    _In_ PATL_ADAPTER Adapter)
{
    USHORT DeviceId = Adapter->DeviceId;

    AtlPulsePhyReset(Adapter);

    if (DeviceId == ATL_DEV_L2CB)
        AtlPhyDbgModify(Adapter, ATL_PHYDBG_0A, ATL_PHYDBG_0A_BIT13, 0);

    if (DeviceId == ATL_DEV_L2CB || DeviceId == ATL_DEV_L2CB2)
        AtlPhyDbgModify(Adapter, ATL_PHYDBG_3E, 0, ATL_PHYDBG_3E_BIT15);

    /* No hibernation for the debugger link */
    AtlPhyDbgModify(Adapter, ATL_PHYDBG_LEGCYPS, ATL_LEGCYPS_EN, 0);
    AtlPhyDbgModify(Adapter, ATL_PHYDBG_HIBNEG, ATL_HIBNEG_PSHIB_EN, 0);

    if (DeviceId == ATL_DEV_L1D || DeviceId == ATL_DEV_L1D_2 || DeviceId == ATL_DEV_L2CB2)
    {
        AtlDisableEee(Adapter);
        AtlPhyWrite(Adapter, ATL_MDIO_EXTENDED | ATL_MDIO_FAST, ATL_MIIEXT_PCS,
                    ATL_MIIEXT_CLDCTRL3, ATL_CLDCTRL3_DEF);
    }

    AtlPhyWriteDefaults(Adapter, Atl1cPhyDefaults, RTL_NUMBER_OF(Atl1cPhyDefaults));
}

static
VOID
AlxResetPhy(
    _In_ PATL_ADAPTER Adapter)
{
    AtlPulsePhyReset(Adapter);

    AtlPhyDbgWrite(Adapter, ATL_PHYDBG_LEGCYPS, ATL_LEGCYPS_DEF);
    AtlPhyDbgWrite(Adapter, ATL_PHYDBG_HIBNEG, ALX_HIBNEG_NOHIB);
    AtlPhyDbgWrite(Adapter, ATL_PHYDBG_GREENCFG, ALX_GREENCFG_DEF);

    AtlDisableEee(Adapter);

    AtlPhyWriteDefaults(Adapter, AlxPhyDefaults, RTL_NUMBER_OF(AlxPhyDefaults));
    AtlPhyDbgModify(Adapter, ATL_PHYDBG_GREENCFG2, ATL_GREENCFG2_GATE_DFSE_EN, 0);
    AtlPhyWrite(Adapter, ATL_MDIO_EXTENDED | ATL_MDIO_FAST, ATL_MIIEXT_ANEG,
                ATL_MIIEXT_NLP78, ATL_NLP78_120M_DEF);

    if (Adapter->LinkPatch)
    {
        AtlPhyExtModify(Adapter, ATL_MIIEXT_PCS, ATL_MIIEXT_CLDCTRL3, ATL_CLDCTRL3_BP_CABLE1TH);
        AtlPhyDbgModify(Adapter, ATL_PHYDBG_GREENCFG2, 0, ATL_GREENCFG2_BP_GREEN);
        AtlPhyExtModify(Adapter, ATL_MIIEXT_PCS, ATL_MIIEXT_CLDCTRL5, ATL_CLDCTRL5_BP_VD_HLFBIAS);
    }
}

/**
 * @brief Resets the PHY and leaves link change interrupts unmasked.
 */
BOOLEAN
AtlResetPhy(
    _In_ PATL_ADAPTER Adapter)
{
    if (AtlIsAlx(Adapter))
        AlxResetPhy(Adapter);
    else
        Atl1cResetPhy(Adapter);

    AtlPhyWrite(Adapter, ATL_MDIO_FAST, 0, ATL_MII_IER, ATL_IER_LINK_CHANGE);
    return TRUE;
}

/**
 * @brief Advertises the given speeds with pause and restarts autonegotiation.
 */
BOOLEAN
AtlSetupPhyLink(
    _In_ PATL_ADAPTER Adapter,
    _In_ UCHAR Caps)
{
    USHORT Advertise = ATL_ADVERTISE_PAUSE;
    USHORT Advertise1000 = 0;
    ULONG Drv;
    ULONG Index;
    BOOLEAN Success;

    AtlPhyWrite(Adapter, 0, 0, ATL_MII_DBG_ADDR, 0);

    Drv = AtlRead32(Adapter, ATL_REG_DRV) & ~ATL_DRV_PHY_MASK;
    Drv |= ATL_DRV_PHY_AUTO | ATL_DRV_PHY_PAUSE;

    if (AtlIsAlx(Adapter))
        Advertise |= ATL_ADVERTISE_RESERVED;

    for (Index = 0; Index < RTL_NUMBER_OF(AtlSpeedCaps); Index++)
    {
        if (!(Caps & AtlSpeedCaps[Index].Cap))
            continue;

        Advertise |= AtlSpeedCaps[Index].Advertise;
        Advertise1000 |= AtlSpeedCaps[Index].Advertise1000;
        Drv |= AtlSpeedCaps[Index].DrvBits;
    }

    AtlPhyWrite(Adapter, 0, 0, ATL_MII_ADVERTISE, Advertise);
    AtlPhyWrite(Adapter, 0, 0, ATL_MII_CTRL1000, Advertise1000);

    Success = AtlPhyWrite(Adapter, 0, 0, ATL_MII_BMCR,
                          ATL_BMCR_RESET | ATL_BMCR_ANENABLE | ATL_BMCR_ANRESTART);
    if (Success)
        AtlPhyWrite(Adapter, 0, 0, ATL_MII_DBG_ADDR, ATL_MII_DBG_ADDR_DONE);

    AtlWrite32(Adapter, ATL_REG_DRV, Drv);
    return Success;
}

static
BOOLEAN
AtlGetLinkSpeed(
    _In_ PATL_ADAPTER Adapter,
    _Out_ PULONG Speed,
    _Out_ PULONG Duplex)
{
    USHORT Status;

    if (!AtlPhyRead(Adapter, 0, 0, ATL_MII_GIGA_PSSR, &Status))
        return FALSE;

    if (!(Status & ATL_GIGA_PSSR_SPD_DPLX_RES))
        return FALSE;

    switch (Status & ATL_GIGA_PSSR_SPEED_MASK)
    {
        case ATL_GIGA_PSSR_10:
            *Speed = 10;
            break;

        case ATL_GIGA_PSSR_100:
            *Speed = 100;
            break;

        case ATL_GIGA_PSSR_1000:
            *Speed = 1000;
            break;

        default:
            return FALSE;
    }

    *Duplex = (Status & ATL_GIGA_PSSR_DPLX) ? 1 : 0;
    return TRUE;
}

/**
 * @brief Waits for link and publishes speed and duplex to kdnet.
 *
 * When the link is up but the speed is not resolved yet, the wait starts over.
 */
BOOLEAN
AtlWaitForLink(
    _In_ PATL_ADAPTER Adapter,
    _In_ ULONG TimeoutMs)
{
    ULONG Elapsed = 0;
    ULONG Speed, Duplex;
    USHORT Status;

    while (Elapsed <= TimeoutMs)
    {
        /* The link bit latches low, so the second read is the current state */
        if (!AtlPhyRead(Adapter, 0, 0, ATL_MII_BMSR, &Status) ||
            !AtlPhyRead(Adapter, 0, 0, ATL_MII_BMSR, &Status))
        {
            return FALSE;
        }

        if (Status & ATL_BMSR_LSTATUS)
        {
            if (AtlGetLinkSpeed(Adapter, &Speed, &Duplex))
            {
                Adapter->KdNet->LinkSpeed = Speed;
                Adapter->KdNet->LinkDuplex = Duplex;
                return TRUE;
            }

            Elapsed = 0;
            continue;
        }

        if (TimeoutMs != 0)
            KeStallExecutionProcessor(ATL_LINK_POLL_MS * 1000);

        Elapsed += ATL_LINK_POLL_MS;
    }

    return FALSE;
}
