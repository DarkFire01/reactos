/*
 * PROJECT:     ReactOS Broadcom KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetXtreme register access, chip classes and packet queues
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "tg3.h"

#define TG3_MIN_DELAY_US    10

/* Every vendor and device pair the tg3 family takes, vendor in the low word */
static const ULONG Tg3SupportedIds[] =
{
    0x164414E4, 0x164514E4, 0x164614E4, 0x16A614E4, 0x16C614E4, 0x164714E4,
    0x16A714E4, 0x16C714E4, 0x164D14E4, 0x164814E4, 0x16A814E4, 0x165314E4,
    0x166E14E4, 0x165414E4, 0x165D14E4, 0x165E14E4, 0x166D14E4, 0x170D14E4,
    0x170E14E4, 0x169614E4, 0x167614E4, 0x167714E4, 0x165914E4, 0x167C14E4,
    0x167D14E4, 0x169D14E4, 0x16F714E4, 0x16FD14E4, 0x16FE14E4, 0x16DD14E4,
    0x166814E4, 0x166914E4, 0x167814E4, 0x167914E4, 0x160014E4, 0x160114E4,
    0x166A14E4, 0x166B14E4, 0x16FF14E4, 0x170F14E4, 0x169B14E4, 0x169314E4,
    0x167F14E4, 0x169A14E4, 0x169814E4, 0x169214E4, 0x169414E4, 0x169014E4,
    0x169114E4, 0x169914E4, 0x16A014E4, 0x167B14E4, 0x167314E4, 0x165A14E4,
    0x167414E4, 0x168114E4, 0x168014E4, 0x168814E4, 0x167A14E4, 0x167214E4,
    0x168414E4, 0x165B14E4, 0x16B114E4, 0x16B514E4, 0x16B014E4, 0x16B414E4,
    0x16B214E4, 0x16B614E4, 0x168214E4, 0x168614E4, 0x16B314E4, 0x16B714E4,
    0x165514E4, 0x166514E4, 0x165614E4, 0x165714E4, 0x165F14E4, 0x165C14E4,
    0x168314E4, 0x164114E4, 0x164214E4, 0x164314E4, 0x168714E4
};

static const USHORT Tg3SawtoothIds[] = { 0x1655, 0x1656, 0x1657, 0x165C, 0x165F, 0x1665 };
static const USHORT Tg3AspenIds[] = { 0x1682, 0x1686, 0x16B0, 0x16B1, 0x16B2, 0x16B3, 0x16B4, 0x16B5, 0x16B6, 0x16B7 };
static const USHORT Tg3LoganIds[] = { 0x1641, 0x1642, 0x1643, 0x1683, 0x1687 };

/* REGISTER ACCESS ************************************************************/

ULONG
NTAPI
Tg3Read(
    _In_ PTG3_ADAPTER Adapter,
    _In_ ULONG Register)
{
    UNREFERENCED_PARAMETER(Adapter);

    return BcmReadBar32(Register);
}

/**
 * @brief Writes a register, through the config window when the chip needs
 * posted writes avoided.
 *
 * Only the mailbox range is always written directly.
 */
VOID
NTAPI
Tg3Write(
    _In_ PTG3_ADAPTER Adapter,
    _In_ ULONG Register,
    _In_ ULONG Value)
{
    if ((Register < 0x200 || Register >= 0x400) && Adapter->IndirectWrites)
        Tg3WriteIndirect(Register, Value);
    else
        BcmWriteBar32(Register, Value);
}

ULONG
NTAPI
Tg3ReadIndirect(
    _In_ ULONG Register)
{
    BcmWriteConfig32(TG3PCI_REG_BASE_ADDR, Register);
    return BcmReadConfig32(TG3PCI_REG_DATA);
}

VOID
NTAPI
Tg3WriteIndirect(
    _In_ ULONG Register,
    _In_ ULONG Value)
{
    BcmWriteConfig32(TG3PCI_REG_BASE_ADDR, Register);
    BcmWriteConfig32(TG3PCI_REG_DATA, Value);
}

ULONG
NTAPI
Tg3ReadSram(
    _In_ ULONG Offset)
{
    BcmWriteConfig32(TG3PCI_MEM_WIN_BASE_ADDR, Offset);
    return BcmReadConfig32(TG3PCI_MEM_WIN_DATA);
}

VOID
NTAPI
Tg3WriteSram(
    _In_ ULONG Offset,
    _In_ ULONG Value)
{
    BcmWriteConfig32(TG3PCI_MEM_WIN_BASE_ADDR, Offset);
    BcmWriteConfig32(TG3PCI_MEM_WIN_DATA, Value);
}

VOID
NTAPI
Tg3Delay(
    _In_ ULONG Microseconds)
{
    KeStallExecutionProcessor(max(Microseconds, TG3_MIN_DELAY_US));
}

VOID
NTAPI
Tg3SetLocalCtrl(
    _In_ PTG3_ADAPTER Adapter,
    _In_ ULONG Value)
{
    ULONG Keep;
    ULONG Asic = TG3_ASIC(Adapter->ChipRevId);

    Keep = Tg3Read(Adapter, GRC_LOCAL_CTRL) & GRC_LCLCTRL_KEEP_MASK;
    if (Asic == ASIC_REV_57780 || Asic == ASIC_REV_57766 || Asic == ASIC_REV_5762 ||
        Adapter->ChipRevId == CHIPREV_ID_57765_A0 || Adapter->ChipRevId == CHIPREV_ID_57765_B0)
    {
        Keep |= GRC_LCLCTRL_GPIO_UART_SEL;
    }

    Tg3Write(Adapter, GRC_LOCAL_CTRL, Keep | Value);
}

/* CHIP CLASSES ***************************************************************/

static
BOOLEAN
Tg3IdInList(
    _In_ USHORT DeviceId,
    _In_reads_(Count) const USHORT *List,
    _In_ ULONG Count)
{
    ULONG Index;

    for (Index = 0; Index < Count; Index++)
    {
        if (List[Index] == DeviceId)
            return TRUE;
    }

    return FALSE;
}

BOOLEAN
NTAPI
Tg3IsSupportedId(
    _In_ ULONG VendorDevice)
{
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(Tg3SupportedIds); Index++)
    {
        if (Tg3SupportedIds[Index] == VendorDevice)
            return TRUE;
    }

    return FALSE;
}

BOOLEAN
NTAPI
Tg3IsSawtooth(
    _In_ PTG3_ADAPTER Adapter)
{
    return Tg3IdInList(Adapter->DeviceId, Tg3SawtoothIds, RTL_NUMBER_OF(Tg3SawtoothIds));
}

BOOLEAN
NTAPI
Tg3IsAspen(
    _In_ PTG3_ADAPTER Adapter)
{
    return Tg3IdInList(Adapter->DeviceId, Tg3AspenIds, RTL_NUMBER_OF(Tg3AspenIds));
}

BOOLEAN
NTAPI
Tg3IsLogan(
    _In_ PTG3_ADAPTER Adapter)
{
    return Tg3IdInList(Adapter->DeviceId, Tg3LoganIds, RTL_NUMBER_OF(Tg3LoganIds));
}

/* Parts from the 5761 on that every newer class test includes */
static
BOOLEAN
Tg3IsNewerChip(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Asic = TG3_ASIC(Adapter->ChipRevId);

    if (Asic == ASIC_REV_5761 || Asic == ASIC_REV_5784 ||
        Asic == ASIC_REV_5785 || Asic == ASIC_REV_57780)
    {
        return TRUE;
    }

    return Tg3IsSawtooth(Adapter) || Tg3IsAspen(Adapter) || Tg3IsLogan(Adapter);
}

static
BOOLEAN
Tg3AsicInMask(
    _In_ PTG3_ADAPTER Adapter,
    _In_ ULONG Mask)
{
    ULONG Asic = TG3_ASIC(Adapter->ChipRevId);

    return Asic <= 0x0B && ((Mask >> Asic) & 1) != 0;
}

/* 5705, 5750, 5752, 5780, 5714, 5755, 5787 and everything newer */
BOOLEAN
NTAPI
Tg3Is5705Class(
    _In_ PTG3_ADAPTER Adapter)
{
    return Tg3AsicInMask(Adapter, 0xF78) || Tg3IsNewerChip(Adapter);
}

BOOLEAN
NTAPI
Tg3Is575xClass(
    _In_ PTG3_ADAPTER Adapter)
{
    return Tg3AsicInMask(Adapter, 0xC50) || Tg3IsNewerChip(Adapter);
}

BOOLEAN
NTAPI
Tg3IsPhy6G(
    _In_ PTG3_ADAPTER Adapter)
{
    return Tg3AsicInMask(Adapter, 0xC00) || Tg3IsNewerChip(Adapter);
}

BOOLEAN
NTAPI
Tg3Is571xClass(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Asic = TG3_ASIC(Adapter->ChipRevId);

    return Asic == 0x05 || Asic == 0x08 || Asic == 0x09;
}

/* The 5700 and 5701 drive the EEPROM and PHY the original way */
BOOLEAN
NTAPI
Tg3IsEarlyChip(
    _In_ PTG3_ADAPTER Adapter)
{
    return Adapter->ChipRevId < 0x1000 || TG3_ASIC(Adapter->ChipRevId) == ASIC_REV_5700;
}

/* PACKET QUEUES **************************************************************/

VOID
NTAPI
Tg3QueueInit(
    _Out_ PTG3_QUEUE Queue,
    _In_ ULONG Slots)
{
    Queue->Head = 0;
    Queue->Count = 0;
    Queue->Slots = Slots;
}

/* One slot is always left empty, as the Windows queues do */
BOOLEAN
NTAPI
Tg3QueuePush(
    _Inout_ PTG3_QUEUE Queue,
    _In_ PTG3_PACKET Packet)
{
    if (Queue->Count + 1 >= Queue->Slots)
        return FALSE;

    Queue->Entry[(Queue->Head + Queue->Count) % Queue->Slots] = Packet;
    Queue->Count++;
    return TRUE;
}

PTG3_PACKET
NTAPI
Tg3QueuePop(
    _Inout_ PTG3_QUEUE Queue)
{
    PTG3_PACKET Packet;

    if (Queue->Count == 0)
        return NULL;

    Packet = Queue->Entry[Queue->Head];
    Queue->Head = (Queue->Head + 1) % Queue->Slots;
    Queue->Count--;
    return Packet;
}

PTG3_PACKET
NTAPI
Tg3QueuePeek(
    _In_ PTG3_QUEUE Queue)
{
    if (Queue->Count == 0)
        return NULL;

    return Queue->Entry[Queue->Head];
}
