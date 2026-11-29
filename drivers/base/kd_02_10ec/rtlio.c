/*
 * PROJECT:     ReactOS Realtek KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Register, PHY, OCP, ERI and configuration space access
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdrtl.h"

#define RTL_BUSY                    0x80000000
#define RTL_WRITE_FLAG              0x80000000
#define RTL_ERI_EXT_MODE3           0xBAF70000
#define RTL_DASH_ERI_TYPE           2

/* FUNCTIONS ******************************************************************/

UCHAR
RtlRead8(
    _In_ PRTL_ADAPTER Adapter,
    _In_ ULONG Reg)
{
    return READ_REGISTER_UCHAR(Adapter->Mmio + Reg);
}

USHORT
RtlRead16(
    _In_ PRTL_ADAPTER Adapter,
    _In_ ULONG Reg)
{
    return READ_REGISTER_USHORT((PUSHORT)(Adapter->Mmio + Reg));
}

ULONG
RtlRead32(
    _In_ PRTL_ADAPTER Adapter,
    _In_ ULONG Reg)
{
    return READ_REGISTER_ULONG((PULONG)(Adapter->Mmio + Reg));
}

VOID
RtlWrite8(
    _In_ PRTL_ADAPTER Adapter,
    _In_ ULONG Reg,
    _In_ UCHAR Value)
{
    WRITE_REGISTER_UCHAR(Adapter->Mmio + Reg, Value);
}

VOID
RtlWrite16(
    _In_ PRTL_ADAPTER Adapter,
    _In_ ULONG Reg,
    _In_ USHORT Value)
{
    WRITE_REGISTER_USHORT((PUSHORT)(Adapter->Mmio + Reg), Value);
}

VOID
RtlWrite32(
    _In_ PRTL_ADAPTER Adapter,
    _In_ ULONG Reg,
    _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((PULONG)(Adapter->Mmio + Reg), Value);
}

/**
 * @brief Polls a command register until the hardware flips its busy bit.
 *
 * @param[in] Reg
 * Address/command register to poll.
 *
 * @param[in] WaitSet
 * TRUE when the operation completes by setting bit 31 (reads), FALSE when it
 * completes by clearing it (writes).
 *
 * @param[out] Last
 * Receives the last value read from the register.
 *
 * @return TRUE when the operation completed before the budget ran out.
 */
static
BOOLEAN
RtlPollCommand(
    _In_ PRTL_ADAPTER Adapter,
    _In_ ULONG Reg,
    _In_ ULONG Budget,
    _In_ BOOLEAN WaitSet,
    _Out_opt_ PULONG Last)
{
    ULONG Count = 0;
    ULONG Value;

    for (;;)
    {
        KeStallExecutionProcessor(1);
        Value = RtlRead32(Adapter, Reg);
        Count++;
        if (((Value & RTL_BUSY) != 0) == WaitSet)
            break;
        if (Count >= Budget)
            break;
    }

    if (Last)
        *Last = Value;

    return Count != Budget || ((Value & RTL_BUSY) != 0) == WaitSet;
}

VOID
RtlUnlockConfig(
    _In_ PRTL_ADAPTER Adapter)
{
    RtlWrite8(Adapter, Cfg9346, RtlRead8(Adapter, Cfg9346) | Cfg9346_Unlock);
}

VOID
RtlLockConfig(
    _In_ PRTL_ADAPTER Adapter)
{
    RtlWrite8(Adapter, Cfg9346, RtlRead8(Adapter, Cfg9346) & ~Cfg9346_Unlock);
}

/**
 * @brief Clears bits in ConfigN with the configuration registers unlocked.
 *
 * The Windows module touches these registers through a plain pointer, so this
 * does too.
 */
VOID
RtlClearConfigBits(
    _In_ PRTL_ADAPTER Adapter,
    _In_ ULONG Index,
    _In_ UCHAR Bits)
{
    volatile UCHAR *Reg;

    RtlUnlockConfig(Adapter);
    Reg = Adapter->Mmio + Config0 + Index;
    *Reg &= ~Bits;
    RtlLockConfig(Adapter);
}

ULONG
RtlReadPci(
    _In_ PRTL_ADAPTER Adapter,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Offset,
    _In_ ULONG Length)
{
    struct _DEBUG_DEVICE_DESCRIPTOR *Device = Adapter->KdNet->Device;

    return KdGetPciDataByOffset(Device->Bus, Device->Slot, Buffer, Offset, Length);
}

ULONG
RtlWritePci(
    _In_ PRTL_ADAPTER Adapter,
    _In_reads_bytes_(Length) PVOID Buffer,
    _In_ ULONG Offset,
    _In_ ULONG Length)
{
    struct _DEBUG_DEVICE_DESCRIPTOR *Device = Adapter->KdNet->Device;

    return KdSetPciDataByOffset(Device->Bus, Device->Slot, Buffer, Offset, Length);
}

/* Configuration space of another function, through the CSI window */
ULONG
RtlCsiRead(
    _In_ PRTL_ADAPTER Adapter,
    _In_ UCHAR Function,
    _In_ USHORT Addr)
{
    ULONG Fn = Adapter->Profile->CsiFunction ? Function : 0;
    ULONG Value = 0xFFFFFFFF;

    if (Fn > 7)
        return 0xFFFFFFFF;

    KeStallExecutionProcessor(10);
    RtlWrite32(Adapter, CSIAR, Addr | (Fn << 16));
    if (RtlPollCommand(Adapter, CSIAR, RTL_CMD_POLLS, TRUE, NULL))
        Value = RtlRead32(Adapter, CSIDR);
    KeStallExecutionProcessor(20);
    return Value;
}

VOID
RtlCsiWrite(
    _In_ PRTL_ADAPTER Adapter,
    _In_ UCHAR Function,
    _In_ USHORT Addr,
    _In_ ULONG Value)
{
    ULONG Fn = Adapter->Profile->CsiFunction ? Function : 0;

    if (Fn > 7)
        return;

    KeStallExecutionProcessor(10);
    RtlWrite32(Adapter, CSIDR, Value);
    RtlWrite32(Adapter, CSIAR, Addr | ((Fn | 0x8000) << 16));
    RtlPollCommand(Adapter, CSIAR, RTL_CMD_POLLS, FALSE, NULL);
    KeStallExecutionProcessor(20);
}

/* Writes the configuration space of the function the NIC itself lives in */
VOID
RtlCsiWriteOwn(
    _In_ PRTL_ADAPTER Adapter,
    _In_ USHORT Addr,
    _In_ ULONG Value)
{
    UCHAR Type = Adapter->Profile->CsiFunction;

    RtlCsiWrite(Adapter, (Type == 1) ? 2 : (Type == 3), Addr, Value);
}

UCHAR
RtlReadConfigByte(
    _In_ PRTL_ADAPTER Adapter,
    _In_ USHORT Offset)
{
    UCHAR Value = 0;

    if (Adapter->Profile->CsiConfigSpace)
        return (UCHAR)(RtlCsiRead(Adapter, 0, (Offset & 0xFFC) | 0xF000) >> (8 * (Offset & 3)));

    if (RtlReadPci(Adapter, &Value, Offset, sizeof(Value)) != sizeof(Value))
        return 0;
    return Value;
}

VOID
RtlWriteConfigByte(
    _In_ PRTL_ADAPTER Adapter,
    _In_ USHORT Offset,
    _In_ UCHAR Value)
{
    USHORT Addr;
    ULONG Shift;
    ULONG Old;

    if (!Adapter->Profile->CsiConfigSpace)
    {
        RtlWritePci(Adapter, &Value, Offset, sizeof(Value));
        return;
    }

    Addr = (Offset & 0xFFFC) | 0xF000;
    Shift = 8 * (Offset & 3);
    Old = RtlCsiRead(Adapter, 0, Addr);
    RtlCsiWrite(Adapter, 0, Addr, ((ULONG)Value << Shift) | (Old & ~(0xFFu << Shift)));
}

/* Lane enables of a byte or word access, index by address bits 1:0 */
static const USHORT RtlByteLanes[4] = { 0x1000, 0x2000, 0x4000, 0x8000 };
static const USHORT RtlWordLanes[4] = { 0x3000, 0x6000, 0xC000, 0x8000 };

static
ULONG
RtlEriCommand(
    _In_ ULONG Size,
    _In_ UCHAR Type,
    _In_ USHORT Addr,
    _In_ ULONG Ext)
{
    ULONG Base = (Ext & 0xFFF) | (((Ext & 0xFFF000) | ((ULONG)Type << 10)) << 6);

    if (Size == 4)
    {
        Base |= 0x3C0 << 6;
        if (Addr & 0xF000)
            return Base | Addr | ((ULONG)(Addr >> 12) << 20);
        return Base | Addr;
    }

    if (Addr & 0xF000)
        Base |= (Addr & 0xFFC) | (((Addr >> 12) & 0xF) << 20);
    else
        Base |= Addr & 0xFFFC;

    return Base | ((Size == 1) ? RtlByteLanes[Addr & 3] : RtlWordLanes[Addr & 3]);
}

/* Picks the requested lane out of a dword read through a data register */
static
ULONG
RtlExtractLane(
    _In_ ULONG Size,
    _In_ ULONG Lane,
    _In_ ULONG Data)
{
    if (Lane == 3)
        return Data >> 24;
    if (Lane == 2)
        return (Size == 1) ? ((Data >> 16) & 0xFF) : (Data >> 16);
    if (Lane == 1)
        return (Size == 1) ? ((Data >> 8) & 0xFF) : ((Data >> 8) & 0xFFFF);
    return (Size == 1) ? (Data & 0xFF) : (Data & 0xFFFF);
}

/* Places a byte or word into its lane, returning the data and write enables */
static
ULONG
RtlPlaceLane(
    _In_ ULONG Size,
    _In_ ULONG Lane,
    _In_ ULONG Value,
    _Out_ PULONG Enable)
{
    *Enable = RTL_WRITE_FLAG | ((Size == 1) ? RtlByteLanes[Lane] : RtlWordLanes[Lane]);

    if (Lane == 3)
        return Value << 24;
    if (Size == 1)
        return (Value & 0xFF) << (8 * Lane);
    if (Lane == 2)
        return Value << 16;
    return (Value & 0xFFFF) << (8 * Lane);
}

static
ULONG
RtlDefaultValue(
    _In_ ULONG Size)
{
    return (Size == 1) ? 0xFF : (Size == 2) ? 0xFFFF : 0xFFFFFFFF;
}

ULONG
RtlEriRead(
    _In_ PRTL_ADAPTER Adapter,
    _In_ ULONG Size,
    _In_ UCHAR Type,
    _In_ USHORT Addr,
    _In_ ULONG Mask)
{
    ULONG Value = RtlDefaultValue(Size);

    RtlWrite32(Adapter, ERIAR, RtlEriCommand(Size, Type, Addr, Mask));
    if (RtlPollCommand(Adapter, ERIAR, RTL_CMD_POLLS, TRUE, NULL))
    {
        Value = RtlRead32(Adapter, ERIDR);
        if (Size != 4)
            Value = RtlExtractLane(Size, Addr & 3, Value);
    }

    KeStallExecutionProcessor(20);
    return Value;
}

VOID
RtlEriWrite(
    _In_ PRTL_ADAPTER Adapter,
    _In_ ULONG Size,
    _In_ UCHAR Type,
    _In_ USHORT Addr,
    _In_ ULONG Value,
    _In_ ULONG Mask)
{
    ULONG Enable = RTL_WRITE_FLAG;
    ULONG Data = Value;

    if (Size != 4)
        Data = RtlPlaceLane(Size, Addr & 3, Value, &Enable);

    if (Adapter->Profile->EriNeedsUnlock)
        RtlUnlockConfig(Adapter);

    RtlWrite32(Adapter, ERIDR, Data);
    RtlWrite32(Adapter, ERIAR, RtlEriCommand(Size, Type, Addr, Mask) | Enable);
    RtlPollCommand(Adapter, ERIAR, RTL_CMD_POLLS, FALSE, NULL);

    if (Adapter->Profile->EriNeedsUnlock)
        RtlLockConfig(Adapter);

    KeStallExecutionProcessor(20);
}

/* Some parts need the OCP bus kicked before every access completes */
static
VOID
RtlOcpKick(
    _In_ PRTL_ADAPTER Adapter)
{
    if (Adapter->OcpSlowAccess)
    {
        RtlWrite32(Adapter, OCP_SLOW_KICK, 0);
        KeStallExecutionProcessor(2000);
    }
}

/* Direct OCP access through OCPAR and OCPDR */
ULONG
RtlOcpRead(
    _In_ PRTL_ADAPTER Adapter,
    _In_ ULONG Size,
    _In_ USHORT Addr)
{
    ULONG Lane = Addr & 3;
    ULONG Value;
    BOOLEAN Done;

    if (Size == 4)
        RtlWrite32(Adapter, OCPAR, Addr | 0xF000);
    else
        RtlWrite32(Adapter, OCPAR, (Addr & 0xFFFC) | ((Size == 1) ? RtlByteLanes[Lane] : RtlWordLanes[Lane]));

    RtlOcpKick(Adapter);
    Done = RtlPollCommand(Adapter, OCPAR, RTL_CMD_POLLS, TRUE, NULL);

    Value = RtlDefaultValue(Size);
    if (Done)
    {
        Value = RtlRead32(Adapter, OCPDR);
        if (Size != 4)
            Value = RtlExtractLane(Size, Lane, Value);
    }

    /* A word on the top lane takes its high byte from the next dword */
    if (Size == 2 && Lane == 3)
        Value = ((RtlDashRead(Adapter, 1, Addr + 1) & 0xFF) << 8) | (Value & 0xFF);

    KeStallExecutionProcessor(20);
    return Value;
}

static
VOID
RtlOcpWriteDirect(
    _In_ PRTL_ADAPTER Adapter,
    _In_ ULONG Data,
    _In_ ULONG Command)
{
    RtlWrite32(Adapter, OCPDR, Data);
    RtlWrite32(Adapter, OCPAR, Command);
    RtlOcpKick(Adapter);
    RtlPollCommand(Adapter, OCPAR, RTL_CMD_POLLS, FALSE, NULL);
    KeStallExecutionProcessor(20);
}

VOID
RtlOcpWrite(
    _In_ PRTL_ADAPTER Adapter,
    _In_ ULONG Size,
    _In_ USHORT Addr,
    _In_ ULONG Value)
{
    ULONG Lane = Addr & 3;
    ULONG Enable;
    ULONG Data;
    ULONG Shift;
    ULONG Keep;

    if (Size == 4)
    {
        RtlOcpWriteDirect(Adapter, Value, Addr | 0x8000F000);
        return;
    }

    /* Low registers, and words on odd lanes, take a direct lane write */
    if (Addr < 0x70 || (Size == 2 && (Lane & 1)))
    {
        Data = RtlPlaceLane(Size, Lane, Value, &Enable);
        RtlOcpWriteDirect(Adapter, Data, Enable | (Addr & 0xFFFC));
        return;
    }

    /* Everything else is merged into the containing dword */
    Data = RtlDashRead(Adapter, 4, Addr & 0xFFFC);
    if (!Adapter->DashOcpAllowed)
        return;

    Shift = 8 * Lane;
    Keep = (Size == 1) ? ~(0xFFu << Shift) : ~(0xFFFFu << Shift);
    Data = (Data & Keep) | (Value << Shift);
    RtlDashWrite(Adapter, 4, Addr & 0xFFFC, Data);
}

/* OCP access to the management firmware, routed the way the chip wants it */
ULONG
RtlDashRead(
    _In_ PRTL_ADAPTER Adapter,
    _In_ ULONG Size,
    _In_ USHORT Addr)
{
    if (!Adapter->DashOcpAllowed)
        return RtlDefaultValue(Size);

    switch (Adapter->DashOcpMode)
    {
        case 1:
            return RtlOcpRead(Adapter, Size, Addr);
        case 2:
            return RtlEriRead(Adapter, Size, RTL_DASH_ERI_TYPE, Addr, 0);
        case 3:
            return RtlEriRead(Adapter, Size, RTL_DASH_ERI_TYPE, Addr, RTL_ERI_EXT_MODE3);
    }

    return RtlDefaultValue(Size);
}

VOID
RtlDashWrite(
    _In_ PRTL_ADAPTER Adapter,
    _In_ ULONG Size,
    _In_ USHORT Addr,
    _In_ ULONG Value)
{
    if (!Adapter->DashOcpAllowed)
        return;

    switch (Adapter->DashOcpMode)
    {
        case 1:
            RtlOcpWrite(Adapter, Size, Addr, Value);
            break;
        case 2:
            RtlEriWrite(Adapter, Size, RTL_DASH_ERI_TYPE, Addr, Value, 0);
            break;
        case 3:
            RtlEriWrite(Adapter, Size, RTL_DASH_ERI_TYPE, Addr, Value, RTL_ERI_EXT_MODE3);
            break;
    }
}

/* MAC OCP (MCU) space, one word per access through OCPDR */
static
ULONG
RtlMcuReadRaw(
    _In_ PRTL_ADAPTER Adapter,
    _In_ USHORT Addr)
{
    RtlWrite32(Adapter, OCPDR, (ULONG)(USHORT)(Addr >> 1) << 16);
    return RtlRead32(Adapter, OCPDR);
}

static
VOID
RtlMcuWriteRaw(
    _In_ PRTL_ADAPTER Adapter,
    _In_ USHORT Addr,
    _In_ USHORT Value)
{
    RtlWrite32(Adapter, OCPDR, Value | ((ULONG)(Addr >> 1) << 16) | RTL_WRITE_FLAG);
}

USHORT
RtlMcuRead(
    _In_ PRTL_ADAPTER Adapter,
    _In_ USHORT Addr)
{
    ULONG Value = RtlMcuReadRaw(Adapter, Addr);

    if (Addr & 1)
        Value = ((RtlMcuReadRaw(Adapter, Addr + 1) & 0xFF) << 8) | ((Value >> 8) & 0xFF);

    return (USHORT)Value;
}

VOID
RtlMcuWrite(
    _In_ PRTL_ADAPTER Adapter,
    _In_ USHORT Addr,
    _In_ USHORT Value)
{
    ULONG Old;

    if (Addr & 1)
    {
        Old = RtlMcuReadRaw(Adapter, Addr);
        RtlMcuWriteRaw(Adapter, Addr, (USHORT)(Old | (Value << 8)));
        Addr++;
        Value = (USHORT)((RtlMcuReadRaw(Adapter, Addr) & 0xFF00) | (Value >> 8));
    }

    RtlMcuWriteRaw(Adapter, Addr, Value);
}

VOID
RtlMcuUpdate(
    _In_ PRTL_ADAPTER Adapter,
    _In_ USHORT Addr,
    _In_ USHORT Clear,
    _In_ USHORT Set)
{
    RtlMcuWrite(Adapter, Addr, (RtlMcuRead(Adapter, Addr) & ~Clear) | Set);
}

/* PHY registers through the GPHY OCP window */
USHORT
RtlPhyOcpRead(
    _In_ PRTL_ADAPTER Adapter,
    _In_ USHORT Addr)
{
    ULONG Value;

    RtlWrite32(Adapter, GPHY_OCP, (ULONG)(USHORT)(Addr >> 1) << 16);
    if (!RtlPollCommand(Adapter, GPHY_OCP, RTL_PHY_OCP_POLLS, TRUE, &Value))
        return 0xFFFF;

    return (USHORT)Value;
}

VOID
RtlPhyOcpWrite(
    _In_ PRTL_ADAPTER Adapter,
    _In_ USHORT Addr,
    _In_ USHORT Value)
{
    if (Adapter->PhyWriteMask & 0x1000)
        return;

    RtlWrite32(Adapter, GPHY_OCP, Value | ((ULONG)(Addr >> 1) << 16) | RTL_WRITE_FLAG);
    RtlPollCommand(Adapter, GPHY_OCP, RTL_PHY_OCP_POLLS, FALSE, NULL);
}

VOID
RtlPhyOcpUpdate(
    _In_ PRTL_ADAPTER Adapter,
    _In_ USHORT Addr,
    _In_ USHORT Clear,
    _In_ USHORT Set)
{
    RtlPhyOcpWrite(Adapter, Addr, (RtlPhyOcpRead(Adapter, Addr) & ~Clear) | Set);
}

/* Converts a page and MII register to a GPHY OCP address */
static
USHORT
RtlPhyOcpAddress(
    _In_ USHORT Page,
    _In_ UCHAR Reg)
{
    if (Page == 0)
    {
        Page = (Reg >> 3) | 0xA40;
        Reg = (Reg & 7) | 0x10;
    }

    if (Reg < 0x10)
        return 0;

    return (USHORT)(16 * (Page & 0xFFF) + (UCHAR)(2 * (Reg - 0x10)));
}

USHORT
RtlPhyMappedRead(
    _In_ PRTL_ADAPTER Adapter,
    _In_ USHORT Page,
    _In_ UCHAR Reg)
{
    USHORT Addr = RtlPhyOcpAddress(Page, Reg);
    USHORT Value = RtlPhyOcpRead(Adapter, Addr);

    if (Addr & 1)
        Value = (USHORT)(((RtlPhyOcpRead(Adapter, Addr + 1) & 0xFF) << 8) | (Value >> 8));

    return Value;
}

VOID
RtlPhyMappedWrite(
    _In_ PRTL_ADAPTER Adapter,
    _In_ USHORT Page,
    _In_ UCHAR Reg,
    _In_ USHORT Value)
{
    USHORT Addr = RtlPhyOcpAddress(Page, Reg);
    USHORT Old;

    if (Addr & 1)
    {
        Old = RtlPhyOcpRead(Adapter, Addr);
        RtlPhyOcpWrite(Adapter, Addr, (USHORT)(Old | (Value << 8)));
        Addr++;
        Value = (USHORT)((RtlPhyOcpRead(Adapter, Addr) & 0xFF00) | (Value >> 8));
    }

    RtlPhyOcpWrite(Adapter, Addr, Value);
}

/* The 8168DP family reaches PHYAR through the management OCP bus */
static
BOOLEAN
RtlPhyThroughDash(
    _In_ PRTL_ADAPTER Adapter)
{
    return Adapter->Chip == 73 && !Adapter->DashEnabled;
}

static
BOOLEAN
RtlPhyBracketBegin(
    _In_ PRTL_ADAPTER Adapter)
{
    if (!RTL_CHIP_IN(Adapter, 75, 76))
        return FALSE;

    RtlWrite8(Adapter, CONFIG_D2, RtlRead8(Adapter, CONFIG_D2) & ~0x02);
    return TRUE;
}

static
VOID
RtlPhyBracketEnd(
    _In_ PRTL_ADAPTER Adapter)
{
    RtlWrite8(Adapter, CONFIG_D2, RtlRead8(Adapter, CONFIG_D2) | 0x02);
}

static
ULONG
RtlPhyPoll(
    _In_ PRTL_ADAPTER Adapter,
    _In_ BOOLEAN Dash,
    _In_ BOOLEAN WaitSet,
    _Out_ PULONG Count)
{
    ULONG Value;

    *Count = 0;
    for (;;)
    {
        KeStallExecutionProcessor(1);
        Value = Dash ? RtlDashRead(Adapter, 4, PHYAR) : RtlRead32(Adapter, PHYAR);
        (*Count)++;
        if (((Value & RTL_BUSY) != 0) == WaitSet || *Count >= RTL_CMD_POLLS)
            break;
    }

    return Value;
}

USHORT
RtlPhyRead(
    _In_ PRTL_ADAPTER Adapter,
    _In_ UCHAR Reg)
{
    BOOLEAN Bracket = RtlPhyBracketBegin(Adapter);
    BOOLEAN Dash = RtlPhyThroughDash(Adapter);
    ULONG Count;
    ULONG Value;

    if (Adapter->Profile->PhyOverOcp)
    {
        Value = RtlPhyMappedRead(Adapter, Adapter->PhyPage, Reg);
    }
    else
    {
        if (!Dash)
            RtlWrite32(Adapter, PHYAR, (ULONG)Reg << 16);
        else
            RtlDashWrite(Adapter, 4, PHYAR, (ULONG)Reg << 16);

        Value = RtlPhyPoll(Adapter, Dash, TRUE, &Count);
        if (Count == RTL_CMD_POLLS && !(Value & RTL_BUSY))
        {
            Value = 0xFFFF;
        }
        else
        {
            if (RTL_CHIP_IN(Adapter, 6, 7))
                KeStallExecutionProcessor(1);
            Value = Dash ? RtlDashRead(Adapter, 4, PHYAR) : RtlRead32(Adapter, PHYAR);
        }
    }

    if (Bracket)
        RtlPhyBracketEnd(Adapter);
    if (!Adapter->Profile->PhyOverOcp)
        KeStallExecutionProcessor(20);

    return (USHORT)Value;
}

VOID
RtlPhyWrite(
    _In_ PRTL_ADAPTER Adapter,
    _In_ UCHAR Reg,
    _In_ USHORT Value)
{
    BOOLEAN Bracket;
    BOOLEAN Dash;
    ULONG Command;
    ULONG Count;

    if (Adapter->PhyWriteMask & 1)
        return;

    /* The page register only selects the OCP window on newer parts */
    if (Reg == MII_PAGE)
    {
        Adapter->PhyPage = Value;
        if (Adapter->Profile->PhyOverOcp)
            return;
    }

    Bracket = RtlPhyBracketBegin(Adapter);
    Dash = RtlPhyThroughDash(Adapter);

    if (!Adapter->Profile->PhyOverOcp)
    {
        Command = Value | (((ULONG)Reg | 0x8000) << 16);
        if (!Dash)
            RtlWrite32(Adapter, PHYAR, Command);
        else
            RtlDashWrite(Adapter, 4, PHYAR, Command);

        RtlPhyPoll(Adapter, Dash, FALSE, &Count);
    }
    else
    {
        RtlPhyMappedWrite(Adapter, Adapter->PhyPage, Reg, Value);
    }

    if (Bracket)
        RtlPhyBracketEnd(Adapter);
    if (!Adapter->Profile->PhyOverOcp)
        KeStallExecutionProcessor(20);
}

VOID
RtlPhyUpdate(
    _In_ PRTL_ADAPTER Adapter,
    _In_ UCHAR Reg,
    _In_ USHORT Clear,
    _In_ USHORT Set)
{
    RtlPhyWrite(Adapter, Reg, (RtlPhyRead(Adapter, Reg) & ~Clear) | Set);
}

VOID
RtlPhyIoWrite(
    _In_ PRTL_ADAPTER Adapter,
    _In_ UCHAR Reg,
    _In_ USHORT Value)
{
    RtlWrite32(Adapter, PHY_IO_AR, Value | (((ULONG)Reg | 0x8000) << 16));
    RtlPollCommand(Adapter, PHY_IO_AR, RTL_CMD_POLLS, FALSE, NULL);
    KeStallExecutionProcessor(20);
}

/* PCI Express PHY */
USHORT
RtlEphyRead(
    _In_ PRTL_ADAPTER Adapter,
    _In_ UCHAR Reg)
{
    ULONG Count = 0;

    RtlWrite32(Adapter, EPHYAR, (ULONG)Reg << 16);
    for (;;)
    {
        KeStallExecutionProcessor(1);
        if (RtlRead32(Adapter, EPHYAR) & RTL_BUSY)
            break;
        if (++Count >= RTL_CMD_POLLS)
            return 0xFFFF;
    }

    return (USHORT)RtlRead32(Adapter, EPHYAR);
}

NTSTATUS
RtlEphyWrite(
    _In_ PRTL_ADAPTER Adapter,
    _In_ UCHAR Reg,
    _In_ USHORT Value)
{
    ULONG Count = 0;

    RtlWrite32(Adapter, EPHYAR, Value | (((ULONG)Reg | 0x8000) << 16));
    for (;;)
    {
        KeStallExecutionProcessor(1);
        if (!(RtlRead32(Adapter, EPHYAR) & RTL_BUSY))
            return STATUS_SUCCESS;
        if (++Count >= RTL_CMD_POLLS)
            return STATUS_IO_TIMEOUT;
    }
}

/* Undoes the bit rotation of the 16+1 bit eFuse read format */
static
ULONG
RtlEfuseDecode(
    _In_ PRTL_ADAPTER Adapter,
    _In_ ULONG Raw)
{
    ULONG Rotate;
    ULONG Data;
    ULONG Width;

    if (Adapter->Profile->EfuseType < 3)
    {
        Rotate = (Raw >> 17) - 32 * (Raw >> 22);
        Data = Raw;
    }
    else
    {
        Rotate = (Raw >> 16) - 32 * (Raw >> 21);
        Data = (Raw & 0xFFFF) | (((Raw & 0x800000) != 0) << 16);
    }

    Width = Rotate % 16;
    if (Rotate / 16)
        Width = 16 - Width;
    Width &= 0xFF;

    if (Width == 0)
        return Data >> 1;

    return (Data >> (Width + 1) << Width) | ((Data << (32 - Width)) >> (32 - Width));
}

UCHAR
RtlEfuseRead(
    _In_ PRTL_ADAPTER Adapter,
    _In_ ULONG Addr)
{
    UCHAR Type = Adapter->Profile->EfuseType;
    ULONG Count = 0;
    ULONG Value;
    ULONG Word;

    if (Type == 1)
    {
        RtlWrite32(Adapter, EFUSEAR, (Addr & 0x3FF) << 8);
        for (;;)
        {
            KeStallExecutionProcessor(1);
            if (RtlRead32(Adapter, EFUSEAR) & RTL_BUSY)
                break;
            if (++Count >= RTL_CMD_POLLS)
            {
                KeStallExecutionProcessor(20);
                return 0;
            }
        }

        Value = RtlRead32(Adapter, EFUSEAR);
        KeStallExecutionProcessor(20);
        return (UCHAR)Value;
    }

    if (Type != 2 && Type != 3)
        return 0;

    if (Type == 2)
        RtlWrite32(Adapter, EFUSEAR, ((Addr >> 1) & 0x3FF) << 17);
    else
        RtlWrite32(Adapter, EFUSEAR, ((Addr >> 1) & 0x3FF | 0xFFFF8000) << 16);

    /* Type 2 completes by setting the busy bit, type 3 by clearing it */
    for (;;)
    {
        KeStallExecutionProcessor(1);
        if (((RtlRead32(Adapter, EFUSEAR) & RTL_BUSY) != 0) == (Type == 2))
            break;
        if (++Count >= RTL_CMD_POLLS)
        {
            KeStallExecutionProcessor(20);
            return 0;
        }
    }

    Word = RtlEfuseDecode(Adapter, RtlRead32(Adapter, EFUSEAR));
    KeStallExecutionProcessor(20);
    return (Addr & 1) ? (UCHAR)(Word >> 8) : (UCHAR)Word;
}

ULONG
RtlGetPhyStatus(
    _In_ PRTL_ADAPTER Adapter)
{
    if (Adapter->Profile->WidePhyStatus == 1)
        return RtlRead32(Adapter, PHYstatus);

    return RtlRead8(Adapter, PHYstatus);
}

static
BOOLEAN
RtlWideInterrupts(
    _In_ PRTL_ADAPTER Adapter)
{
    UCHAR Mode = Adapter->Profile->InterruptMode;

    return Mode >= 1 && Mode <= 6;
}

ULONG
RtlGetInterruptStatus(
    _In_ PRTL_ADAPTER Adapter)
{
    if (RtlWideInterrupts(Adapter))
        return RtlRead32(Adapter, IntrStatus_8125);

    return RtlRead16(Adapter, IntrStatus);
}

VOID
RtlAckInterrupts(
    _In_ PRTL_ADAPTER Adapter,
    _In_ ULONG Value)
{
    if (RtlWideInterrupts(Adapter))
        RtlWrite32(Adapter, IntrStatus_8125, Value);
    else
        RtlWrite16(Adapter, IntrStatus, (USHORT)Value);
}

VOID
RtlDisableInterrupts(
    _In_ PRTL_ADAPTER Adapter)
{
    if (RtlWideInterrupts(Adapter))
        RtlWrite32(Adapter, IntrMask_8125, 0);
    else
        RtlWrite16(Adapter, IntrMask, 0);
}
