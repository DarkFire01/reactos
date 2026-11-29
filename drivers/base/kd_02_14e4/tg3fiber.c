/*
 * PROJECT:     ReactOS Broadcom KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetXtreme TBI and serdes links, with 802.3z autonegotiation
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "tg3.h"

#define MAC_TX_AUTO_NEG             0x0444
#define MAC_RX_AUTO_NEG             0x0448
#define MAC_SERDES_CFG              0x0590
#define MAC_PHYCFG1                 0x05A0
#define SG_DIG_CTRL                 0x05B0
#define SG_DIG_STATUS               0x05B4
#define GRC_TIMER                   0x680C

#define MAC_MODE_SEND_CONFIGS       0x00020000
#define MAC_MODE_PORT_MODE_TBI      0x0000000C
#define MAC_STATUS_PCS_SYNCED       0x00000001
#define MAC_STATUS_SIGNAL_DET       0x00000002
#define MAC_STATUS_RCVD_CFG         0x00000004
#define MAC_STATUS_SYNC_CFG_CHANGED 0x00000018
#define MAC_PHYCFG1_RGMII_INT       0x00000001

#define SG_DIG_SOFT_RESET           0x40000000
#define SG_DIG_USING_HW_AUTONEG     0x80000000
#define SG_DIG_COMMON_SETUP         0x01388400
#define SG_DIG_HW_AUTONEG           0x81388400
#define SG_DIG_PAUSE_CAP            0x00000800
#define SG_DIG_ASYM_PAUSE           0x00001000
#define SG_DIG_AUTONEG_COMPLETE     0x00000002
#define SG_DIG_PARTNER_PAUSE        0x00080000
#define SG_DIG_PARTNER_ASYM         0x00100000
#define SERDES_CFG_KEEP_PREEMPH     0x00F06FFF
#define SERDES_CFG_KEEP_DEFAULT     0x00F00000
#define SERDES_CFG_DEFAULT_LOW      0x00000880
#define SERDES_CFG_HW_AUTONEG       0x0C011000
#define SERDES_CFG_PORT0            0x0C010000
#define SERDES_CFG_PORT1            0x04010000

/* 802.3z configuration word bits as the MAC sends them */
#define ANEG_CFG_PS2                0x0001
#define ANEG_CFG_RF1                0x0010
#define ANEG_CFG_RF2                0x0020
#define ANEG_CFG_ACK                0x0040
#define ANEG_CFG_NP                 0x0080
#define ANEG_CFG_FD                 0x2000
#define ANEG_CFG_HD                 0x4000
#define ANEG_CFG_PS1                0x8000
#define ANEG_CFG_INVALID            0x1F0E

/* Abilities as the state machine keeps them */
#define ANEG_ABILITY_FD             0x0020
#define ANEG_ABILITY_HD             0x0040
#define ANEG_ABILITY_PAUSE          0x0080
#define ANEG_ABILITY_ASYM           0x0100
#define ANEG_ABILITY_RF1            0x1000
#define ANEG_ABILITY_RF2            0x2000
#define ANEG_ABILITY_NP             0x8000
#define ANEG_ABILITY_DEFAULT        0x01A0

#define ANEG_CONTROL_ENABLE         0x0001
#define ANEG_CONTROL_RESTART_MASK   0x0009
#define ANEG_STATUS_LINK_OK         0x0003
#define ANEG_FLAG_TOGGLE            0x0001
#define ANEG_FLAG_PARTNER_PAGE      0x0002
#define ANEG_FLAG_PARTNER_NP        0x0004
#define ANEG_FLAG_COMPLETE          0x0008
#define ANEG_FLAG_PAGE_SENT         0x0010

#define ANEG_TIMER_SETTLE           9000
#define ANEG_POLLS                  75000

#define ANEG_RESULT_OK              0
#define ANEG_RESULT_DONE            1
#define ANEG_RESULT_TIMER           2
#define ANEG_RESULT_FAILED          0x0FFFFFFF

enum
{
    AnegUnknown,
    AnegEnable,
    AnegRestartInit,
    AnegRestart,
    AnegDisableLinkOk,
    AnegAbilityDetectInit,
    AnegAbilityDetect,
    AnegAckDetectInit,
    AnegAckDetect,
    AnegCompleteAckInit,
    AnegCompleteAck,
    AnegIdleDetectInit,
    AnegIdleDetect,
    AnegLinkOk,
    AnegNextPageWaitInit,
    AnegNextPageWait,
    AnegNextPageDone
};

typedef struct _TG3_AUTONEG
{
    ULONG State;
    ULONG LinkTime;
    ULONG CurrentTime;
    USHORT AbilityMatchConfig;
    ULONG AbilityMatchCount;
    BOOLEAN AbilityMatch;
    BOOLEAN IdleMatch;
    BOOLEAN AckMatch;
    ULONG TxConfig;
    USHORT RxConfig;
    ULONG Control;
    ULONG Status;
    ULONG LocalAbility;
    ULONG PartnerAbility;
    ULONG Flags;
} TG3_AUTONEG, *PTG3_AUTONEG;

static TG3_AUTONEG Tg3Autoneg;

/* Maps the bits two 802.3z encodings share, one table per direction */
typedef struct _TG3_BIT_MAP
{
    USHORT Ability;
    USHORT Config;
} TG3_BIT_MAP;

static const TG3_BIT_MAP Tg3AnegBits[] =
{
    { ANEG_ABILITY_FD, ANEG_CFG_FD },
    { ANEG_ABILITY_HD, ANEG_CFG_HD },
    { ANEG_ABILITY_PAUSE, ANEG_CFG_PS1 },
    { ANEG_ABILITY_ASYM, ANEG_CFG_PS2 },
    { ANEG_ABILITY_RF1, ANEG_CFG_RF1 },
    { ANEG_ABILITY_RF2, ANEG_CFG_RF2 },
    { ANEG_ABILITY_NP, ANEG_CFG_NP }
};

/* SOFTWARE AUTONEGOTIATION ***************************************************/

static
VOID
Tg3AnegSendConfig(
    _In_ PTG3_ADAPTER Adapter,
    _In_ PTG3_AUTONEG Aneg)
{
    Tg3Write(Adapter, MAC_TX_AUTO_NEG, (USHORT)Aneg->TxConfig);
    Adapter->MacMode |= MAC_MODE_SEND_CONFIGS;
    Tg3Write(Adapter, MAC_MODE, Adapter->MacMode);
}

static
VOID
Tg3AnegSendIdle(
    _In_ PTG3_ADAPTER Adapter)
{
    Adapter->MacMode &= ~MAC_MODE_SEND_CONFIGS;
    Tg3Write(Adapter, MAC_MODE, Adapter->MacMode);
}

static
VOID
Tg3AnegClearMatches(
    _In_ PTG3_AUTONEG Aneg)
{
    Aneg->AbilityMatchConfig = 0;
    Aneg->AbilityMatchCount = 0;
    Aneg->AbilityMatch = FALSE;
    Aneg->IdleMatch = FALSE;
    Aneg->AckMatch = FALSE;
}

/* Samples the received configuration word and updates the match flags */
static
VOID
Tg3AnegSample(
    _In_ PTG3_ADAPTER Adapter,
    _In_ PTG3_AUTONEG Aneg)
{
    USHORT Config = 0;

    if (Tg3Read(Adapter, MAC_STATUS) & MAC_STATUS_RCVD_CFG)
    {
        Config = (USHORT)Tg3Read(Adapter, MAC_RX_AUTO_NEG);
        if (Config == Aneg->AbilityMatchConfig)
        {
            if (++Aneg->AbilityMatchCount > 1)
                Aneg->AbilityMatch = TRUE;
        }
        else
        {
            Aneg->AbilityMatch = FALSE;
            Aneg->AbilityMatchCount = 0;
        }

        Aneg->AbilityMatchConfig = Config;
        Aneg->AckMatch = (Config & ANEG_CFG_ACK) != 0;
        Aneg->IdleMatch = FALSE;
    }
    else
    {
        Aneg->AbilityMatchConfig = 0;
        Aneg->AbilityMatchCount = 0;
        Aneg->IdleMatch = TRUE;
        Aneg->AbilityMatch = FALSE;
        Aneg->AckMatch = FALSE;
    }

    Aneg->RxConfig = Config;
}

static
BOOLEAN
Tg3AnegTimerRunning(
    _In_ PTG3_AUTONEG Aneg)
{
    return Aneg->CurrentTime - Aneg->LinkTime <= ANEG_TIMER_SETTLE;
}

/* A partner that went back to sending idles restarts negotiation */
static
BOOLEAN
Tg3AnegPartnerRestarted(
    _In_ PTG3_AUTONEG Aneg)
{
    return Aneg->AbilityMatch && Aneg->RxConfig == 0;
}

/**
 * @brief Runs one step of the 802.3z clause 37 state machine.
 *
 * @return ANEG_RESULT_DONE when negotiation finished, ANEG_RESULT_FAILED when
 * the partner sent something this side cannot take, otherwise a value that
 * keeps the caller polling.
 */
static
ULONG
Tg3AnegStep(
    _In_ PTG3_ADAPTER Adapter,
    _In_ PTG3_AUTONEG Aneg)
{
    ULONG Result = ANEG_RESULT_OK;
    ULONG Index;

    if (Aneg->State == AnegUnknown)
    {
        Aneg->RxConfig = 0;
        Aneg->LinkTime = 0;
        Aneg->CurrentTime = 0;
        Tg3AnegClearMatches(Aneg);
    }

    Tg3AnegSample(Adapter, Aneg);

    switch (Aneg->State)
    {
        case AnegUnknown:
            if (Aneg->Control & ANEG_CONTROL_RESTART_MASK)
                Aneg->CurrentTime = 0;
            /* Fall through */

        case AnegEnable:
            Aneg->Status &= ~1UL;
            Aneg->Flags &= ~ANEG_FLAG_COMPLETE;
            if (Aneg->Control & ANEG_CONTROL_ENABLE)
            {
                Aneg->LinkTime = 0;
                Tg3AnegClearMatches(Aneg);
                Aneg->State = AnegRestartInit;
            }
            else
            {
                Aneg->State = AnegDisableLinkOk;
            }
            break;

        case AnegRestartInit:
            Aneg->LinkTime = Aneg->CurrentTime;
            Aneg->TxConfig = 0;
            Aneg->Flags &= ~ANEG_FLAG_PAGE_SENT;
            Tg3AnegSendConfig(Adapter, Aneg);
            Aneg->State = AnegRestart;
            Result = ANEG_RESULT_TIMER;
            /* Fall through */

        case AnegRestart:
            if (Tg3AnegTimerRunning(Aneg))
                return ANEG_RESULT_TIMER;

            Aneg->State = AnegAbilityDetectInit;
            break;

        case AnegDisableLinkOk:
            return ANEG_RESULT_DONE;

        case AnegAbilityDetectInit:
            Aneg->Flags &= ~ANEG_FLAG_TOGGLE;
            Aneg->TxConfig = 0;
            for (Index = 0; Index < RTL_NUMBER_OF(Tg3AnegBits); Index++)
            {
                if (Aneg->LocalAbility & Tg3AnegBits[Index].Ability)
                    Aneg->TxConfig |= Tg3AnegBits[Index].Config;
            }

            Tg3AnegSendConfig(Adapter, Aneg);
            Aneg->State = AnegAbilityDetect;
            break;

        case AnegAbilityDetect:
            if (Aneg->AbilityMatch && Aneg->RxConfig != 0)
                Aneg->State = AnegAckDetectInit;
            break;

        case AnegAckDetectInit:
            Aneg->TxConfig |= ANEG_CFG_ACK;
            Tg3AnegSendConfig(Adapter, Aneg);
            Aneg->State = AnegAckDetect;
            /* Fall through */

        case AnegAckDetect:
            if (Aneg->AckMatch)
            {
                if ((Aneg->RxConfig & ~ANEG_CFG_ACK) == (Aneg->AbilityMatchConfig & ~ANEG_CFG_ACK))
                    Aneg->State = AnegCompleteAckInit;
                else
                    Aneg->State = AnegEnable;
            }
            else if (Tg3AnegPartnerRestarted(Aneg))
            {
                Aneg->State = AnegEnable;
            }
            break;

        case AnegCompleteAckInit:
            if (Aneg->RxConfig & ANEG_CFG_INVALID)
                return ANEG_RESULT_FAILED;

            for (Index = 0; Index < RTL_NUMBER_OF(Tg3AnegBits); Index++)
            {
                if (Aneg->RxConfig & Tg3AnegBits[Index].Config)
                    Aneg->PartnerAbility |= Tg3AnegBits[Index].Ability;
                else
                    Aneg->PartnerAbility &= ~(ULONG)Tg3AnegBits[Index].Ability;
            }

            Aneg->Flags &= ~(ANEG_FLAG_PARTNER_PAGE | ANEG_FLAG_PARTNER_NP);
            if (Aneg->RxConfig & 0x0008)
                Aneg->Flags |= ANEG_FLAG_PARTNER_PAGE;
            if (Aneg->RxConfig & ANEG_CFG_NP)
                Aneg->Flags |= ANEG_FLAG_PARTNER_NP;
            Aneg->Flags = (Aneg->Flags ^ ANEG_FLAG_TOGGLE) | ANEG_FLAG_COMPLETE;

            Aneg->State = AnegCompleteAck;
            Aneg->LinkTime = Aneg->CurrentTime;
            return ANEG_RESULT_TIMER;

        case AnegCompleteAck:
            if (Tg3AnegPartnerRestarted(Aneg))
            {
                Aneg->State = AnegEnable;
                break;
            }

            if (Tg3AnegTimerRunning(Aneg))
                break;

            /* Next pages are never exchanged */
            if ((Aneg->LocalAbility & ANEG_ABILITY_NP) && (Aneg->PartnerAbility & ANEG_ABILITY_NP) &&
                ((Aneg->TxConfig & ANEG_CFG_NP) || (Aneg->Flags & ANEG_FLAG_PARTNER_NP)))
            {
                return ANEG_RESULT_FAILED;
            }

            Aneg->State = AnegIdleDetectInit;
            break;

        case AnegIdleDetectInit:
            Aneg->LinkTime = Aneg->CurrentTime;
            Tg3AnegSendIdle(Adapter);
            Aneg->State = AnegIdleDetect;
            return ANEG_RESULT_TIMER;

        case AnegIdleDetect:
            if (Tg3AnegPartnerRestarted(Aneg))
            {
                Aneg->State = AnegEnable;
                break;
            }

            if (Tg3AnegTimerRunning(Aneg))
                break;

            Aneg->State = AnegLinkOk;
            break;

        case AnegLinkOk:
            Aneg->Status |= ANEG_STATUS_LINK_OK;
            return ANEG_RESULT_DONE;

        case AnegNextPageWaitInit:
        case AnegNextPageDone:
            break;

        default:
            return ANEG_RESULT_FAILED;
    }

    return Result;
}

/* Turns abilities into the advertisement bits the flow control code reads */
static
ULONG
Tg3AnegPauseBits(
    _In_ ULONG Ability)
{
    if (Ability & ANEG_ABILITY_ASYM)
        return (Ability & ANEG_ABILITY_PAUSE) ? ADVERTISE_PAUSE_MASK : ADVERTISE_PAUSE_ASYM;

    return (Ability & ANEG_ABILITY_PAUSE) ? ADVERTISE_PAUSE_CAP : 0;
}

static
ULONG
Tg3FiberSoftwareAutoneg(
    _In_ PTG3_ADAPTER Adapter)
{
    PTG3_AUTONEG Aneg = &Tg3Autoneg;
    ULONG Pause, Result = ANEG_RESULT_OK;
    ULONG LinkStatus = TG3_LINK_DOWN;
    ULONG Index;

    RtlZeroMemory(Aneg, sizeof(*Aneg));
    Aneg->LocalAbility = ANEG_ABILITY_DEFAULT;
    Aneg->Control = ANEG_CONTROL_ENABLE;

    Pause = Tg3PauseAdvertisement(Adapter);
    Aneg->LocalAbility &= ~(ULONG)(ANEG_ABILITY_PAUSE | ANEG_ABILITY_ASYM);
    if (Pause & ADVERTISE_PAUSE_CAP)
        Aneg->LocalAbility |= ANEG_ABILITY_PAUSE;
    if (Pause & ADVERTISE_PAUSE_ASYM)
        Aneg->LocalAbility |= ANEG_ABILITY_ASYM;

    Tg3Write(Adapter, MAC_TX_AUTO_NEG, 0);
    Tg3Write(Adapter, GRC_TIMER, 0);
    Aneg->State = AnegUnknown;

    for (Index = 0; Index < ANEG_POLLS; Index++)
    {
        Result = Tg3AnegStep(Adapter, Aneg);
        if (Result == ANEG_RESULT_FAILED || Result == ANEG_RESULT_DONE)
            break;

        Tg3Delay(1);
        Aneg->CurrentTime = Tg3Read(Adapter, GRC_TIMER);
    }

    Tg3AnegSendIdle(Adapter);
    if (Result != ANEG_RESULT_DONE)
        return LinkStatus;

    if ((Aneg->Status & ANEG_STATUS_LINK_OK) == ANEG_STATUS_LINK_OK && (Aneg->PartnerAbility & ANEG_ABILITY_FD))
    {
        Tg3SetFlowControl(Adapter, Tg3AnegPauseBits(Aneg->LocalAbility), Tg3AnegPauseBits(Aneg->PartnerAbility));
        LinkStatus = TG3_LINK_UP;
    }

    for (Index = 0; Index < 400; Index++)
    {
        Tg3Delay(40);
        Tg3Delay(40);
        Tg3Delay(40);
        if ((Tg3Read(Adapter, MAC_STATUS) & MAC_STATUS_RCVD_CFG) == 0)
            break;
    }

    return LinkStatus;
}

/* HARDWARE AUTONEGOTIATION ***************************************************/

/**
 * @brief Lets the 5704 serdes block negotiate and reads back the result.
 *
 * @return TG3_LINK_UP or TG3_LINK_DOWN, or (ULONG)-1 when the block had to be
 * reprogrammed and the caller should stop here.
 */
static
ULONG
Tg3Fiber5704Autoneg(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG SerdesCfg = 0, Expected, Control, Status, Pause;
    ULONG Remote;
    BOOLEAN Workaround = FALSE, Port0 = TRUE;

    if (Adapter->ChipRevId != CHIPREV_ID_5704_A0 && Adapter->ChipRevId != CHIPREV_ID_5704_A1)
    {
        Workaround = TRUE;
        Port0 = (Tg3Read(Adapter, TG3PCI_DUAL_MAC_CTRL) & DUAL_MAC_CTRL_ID) == 0;
        if (Adapter->SerdesPreemphasis)
            SerdesCfg = Tg3Read(Adapter, MAC_SERDES_CFG) & SERDES_CFG_KEEP_PREEMPH;
        else
            SerdesCfg = (Tg3Read(Adapter, MAC_SERDES_CFG) & SERDES_CFG_KEEP_DEFAULT) | SERDES_CFG_DEFAULT_LOW;
    }

    Control = Tg3Read(Adapter, SG_DIG_CTRL);
    Tg3Read(Adapter, SG_DIG_STATUS);

    Pause = Tg3PauseAdvertisement(Adapter);
    Expected = SG_DIG_HW_AUTONEG;
    if (Pause & ADVERTISE_PAUSE_CAP)
        Expected |= SG_DIG_PAUSE_CAP;
    if (Pause & ADVERTISE_PAUSE_ASYM)
        Expected |= SG_DIG_ASYM_PAUSE;

    if (Control != Expected)
    {
        if (Workaround)
            Tg3Write(Adapter, MAC_SERDES_CFG, SerdesCfg | SERDES_CFG_HW_AUTONEG);

        Tg3Write(Adapter, SG_DIG_CTRL, Expected | SG_DIG_SOFT_RESET);
        Tg3Delay(100);
        Tg3Write(Adapter, SG_DIG_CTRL, Expected);
        return (ULONG)-1;
    }

    Status = Tg3Read(Adapter, MAC_STATUS);
    if ((Status & (MAC_STATUS_PCS_SYNCED | MAC_STATUS_SIGNAL_DET)) == 0)
        return TG3_LINK_DOWN;

    Remote = Tg3Read(Adapter, SG_DIG_STATUS);
    if (Remote & SG_DIG_AUTONEG_COMPLETE)
    {
        if ((Status & MAC_STATUS_PCS_SYNCED) == 0)
            return TG3_LINK_DOWN;

        if (Remote & SG_DIG_PARTNER_ASYM)
            Remote = (Remote & SG_DIG_PARTNER_PAUSE) ? ADVERTISE_PAUSE_MASK : ADVERTISE_PAUSE_ASYM;
        else
            Remote = (Remote & SG_DIG_PARTNER_PAUSE) ? ADVERTISE_PAUSE_CAP : 0;

        Tg3SetFlowControl(Adapter, Pause, Remote);
        return TG3_LINK_UP;
    }

    /* No negotiation: see if the partner is forced, then fall back to that */
    Control = Tg3Read(Adapter, SG_DIG_CTRL);
    Tg3Write(Adapter, SG_DIG_CTRL, Control & ~SG_DIG_USING_HW_AUTONEG);
    Tg3Delay(100);
    Tg3Read(Adapter, MAC_STATUS);
    Status = Tg3Read(Adapter, MAC_STATUS);
    Tg3Write(Adapter, SG_DIG_CTRL, Control);
    if (Status & MAC_STATUS_RCVD_CFG)
        return TG3_LINK_DOWN;

    if (Workaround)
        Tg3Write(Adapter, MAC_SERDES_CFG, SerdesCfg | (Port0 ? SERDES_CFG_PORT0 : SERDES_CFG_PORT1));

    Tg3Write(Adapter, SG_DIG_CTRL, SG_DIG_COMMON_SETUP);
    Tg3Delay(100);
    Status = Tg3Read(Adapter, MAC_STATUS);
    if ((Status & MAC_STATUS_PCS_SYNCED) == 0 || (Status & MAC_STATUS_RCVD_CFG))
        return TG3_LINK_DOWN;

    Tg3SetFlowControl(Adapter, 0, 0);
    return TG3_LINK_UP;
}

/* BCM8002 serdes PHY bring up, only before the adapter is first ready */
static
VOID
Tg3InitBcm8002(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Index;

    if (Adapter->AdapterReady)
        return;

    Tg3WritePhy(Adapter, MII_TG3_PCS_STAT, 0x8007);
    Tg3WritePhy(Adapter, MII_BMCR, BMCR_RESET);
    for (Index = 0; Index < 500; Index++)
        Tg3Delay(10);

    Tg3WritePhy(Adapter, MII_TG3_EXT_CTRL, 0x8411);
    Tg3WritePhy(Adapter, 0x11, 0x0A10);
    Tg3WritePhy(Adapter, MII_TG3_AUX_CTRL, 0x00A0);
    Tg3WritePhy(Adapter, MII_TG3_PCS_STAT, 0x41FF);
    Tg3WritePhy(Adapter, 0x13, 0x0400);
    Tg3Delay(40);
    Tg3WritePhy(Adapter, 0x13, 0);
    Tg3WritePhy(Adapter, 0x11, 0x0A50);
    Tg3Delay(40);
    Tg3WritePhy(Adapter, 0x11, 0x0A10);
    for (Index = 0; Index < 15000; Index++)
        Tg3Delay(10);

    Tg3WritePhy(Adapter, MII_TG3_EXT_CTRL, 0x8011);
}

/* LINK SETUP *****************************************************************/

static
VOID
Tg3SetupSerdes571x(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Value, Expansion;
    ULONG Local, Remote;
    ULONG Index;

    Adapter->MacMode |= MAC_MODE_PORT_MODE_GMII;
    Tg3Write(Adapter, MAC_MODE, Adapter->MacMode);
    if (Tg3RestartAutoNegCheck(Adapter))
        Tg3WritePhy(Adapter, MII_BMCR, BMCR_ANENABLE_RESTART);

    Adapter->LinkStatus = TG3_LINK_DOWN;
    if (Tg3PhyCableAttached(Adapter))
    {
        for (Index = 0; Index < 500; Index++)
        {
            Tg3ReadPhy(Adapter, MII_BMSR, &Value);
            if (Value & BMSR_LSTATUS)
                break;

            Tg3Delay(1000);
        }

        if (Index < 500)
        {
            Adapter->LinkStatus = TG3_LINK_UP;
        }
        else
        {
            /* Fall back to a forced link when the partner does not negotiate */
            Tg3WritePhy(Adapter, MII_TG3_DSP_ADDRESS, 0x0F01);
            Tg3ReadPhy(Adapter, MII_TG3_DSP_RW_PORT, &Value);
            Tg3ReadPhy(Adapter, MII_TG3_DSP_RW_PORT, &Value);
            if ((Value & 0x20) == 0)
            {
                Tg3WritePhy(Adapter, MII_BMCR, BMCR_SPEED1000_FULL);
                Tg3WritePhy(Adapter, MII_TG3_DSP_ADDRESS, 0x0F02);
                Tg3ReadPhy(Adapter, MII_TG3_DSP_RW_PORT, &Expansion);
                Tg3WritePhy(Adapter, MII_TG3_DSP_RW_PORT, (USHORT)(Expansion & ~0x20UL));
                if ((Expansion & 0x800) == 0 || (Expansion & 0x400))
                    Adapter->LinkStatus = TG3_LINK_UP;
            }
        }
    }

    if (Adapter->LinkStatus == TG3_LINK_UP)
    {
        Tg3ReadPhy(Adapter, MII_ADVERTISE, &Value);
        Local = Tg3AnegPauseBits(Value);
        Tg3ReadPhy(Adapter, MII_LPA, &Value);
        Remote = Tg3AnegPauseBits(Value);
        Tg3SetFlowControl(Adapter, Local, Remote);
    }

    Tg3Write(Adapter, MAC_EVENT, MAC_EVENT_MI_INTERRUPT | MAC_EVENT_LNKSTATE_CHANGED);
    Tg3Write(Adapter, MAC_STATUS, MAC_STATUS_LNKSTATE_CHANGED);
}

/**
 * @brief Brings up a TBI or serdes link and records its state.
 */
VOID
NTAPI
Tg3SetupFiberPhy(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Status = TG3_LINK_DOWN;
    ULONG MacStatus;

    if (Tg3Is571xClass(Adapter) || Tg3IsSawtooth(Adapter))
    {
        Tg3SetupSerdes571x(Adapter);
        return;
    }

    Adapter->MacMode = (Adapter->MacMode | MAC_MODE_PORT_MODE_TBI) & ~MAC_MODE_HALF_DUPLEX;
    Tg3Write(Adapter, MAC_MODE, Adapter->MacMode);
    Tg3Delay(40);

    if ((Adapter->PhyId & TG3_PHY_ID_MASK) == TG3_PHY_ID_BCM8002)
        Tg3InitBcm8002(Adapter);

    Tg3Write(Adapter, MAC_EVENT, MAC_EVENT_LNKSTATE_CHANGED);
    MacStatus = Tg3Read(Adapter, MAC_STATUS);

    if (TG3_ASIC(Adapter->ChipRevId) == ASIC_REV_5704)
    {
        Status = Tg3Fiber5704Autoneg(Adapter);
        if (Status == (ULONG)-1)
            return;
    }
    else if (MacStatus & MAC_STATUS_PCS_SYNCED)
    {
        Status = Tg3FiberSoftwareAutoneg(Adapter);
    }

    Tg3Write(Adapter, MAC_STATUS, MAC_STATUS_SYNC_CFG_CHANGED);
    if (TG3_ASIC(Adapter->ChipRevId) != ASIC_REV_5704)
    {
        /* Without configuration words still arriving the link is taken as up */
        if (Status == TG3_LINK_DOWN && (Tg3Read(Adapter, MAC_STATUS) & MAC_STATUS_RCVD_CFG) == 0)
            Status = TG3_LINK_UP;
    }

    Adapter->MacMode &= ~MAC_MODE_LINK_POLARITY;
    Tg3Write(Adapter, MAC_MODE, Adapter->MacMode);
    if (Adapter->ChipRevId == 0x0102 && (Tg3Read(Adapter, MAC_STATUS) & MAC_STATUS_PCS_SYNCED) == 0)
    {
        Tg3Write(Adapter, MAC_MODE, Adapter->MacMode | MAC_MODE_LINK_POLARITY);
        Tg3Delay(5);
        Tg3Write(Adapter, MAC_MODE, Adapter->MacMode);
        Tg3Delay(10);
    }

    Tg3Delay(40);
    Tg3Delay(40);
    Tg3Delay(40);
    Tg3Write(Adapter, MAC_MODE, Adapter->MacMode);
    Tg3Delay(40);
    Tg3Delay(40);
    Tg3Delay(40);
    Tg3Write(Adapter, MAC_MODE, Adapter->MacMode);
    Tg3Delay(40);
    Tg3Write(Adapter, MAC_STATUS, MAC_STATUS_SYNC_CFG_CHANGED);

    Adapter->StatusBlock->Status = (Adapter->StatusBlock->Status & ~3UL) | SD_STATUS_UPDATED;
    if ((Tg3Read(Adapter, MAC_STATUS) & MAC_STATUS_PCS_SYNCED) == 0)
        Status = TG3_LINK_DOWN;

    Adapter->LineSpeed = (Status == TG3_LINK_UP) ? TG3_SPEED_1000 : TG3_SPEED_NONE;
    Adapter->Duplex = (Status == TG3_LINK_UP) ? TG3_DUPLEX_FULL : 0;
    Adapter->LinkStatus = Status;
}

/*
 * The 5785 picks RGMII in-band status from the board config. Its PHY setup
 * switch never matches, since unknown PHYs are already driven as a BCM5701.
 */
VOID
NTAPI
Tg3SetupExternalPhy(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Config, Value;

    Config = Tg3ReadSram(0x0D60);
    Value = Tg3Read(Adapter, MAC_PHYCFG1);
    if (Config & 1)
        Value &= ~MAC_PHYCFG1_RGMII_INT;
    else
        Value |= MAC_PHYCFG1_RGMII_INT;
    Tg3Write(Adapter, MAC_PHYCFG1, Value);
}
