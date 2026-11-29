/*
 * PROJECT:     ReactOS Broadcom KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetXtreme-C/E (bnxt) family commands for the front end
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "bnxt.h"

#define BNXT_RX_FILTER_KDNET    (BNXT_RX_UNICAST | BNXT_RX_BROADCAST | \
                                 BNXT_RX_PROMISCUOUS | BNXT_RX_ALL_MCAST)

#define BNXT_ETHERTYPE_VLAN     0x0081  /* 0x8100 as it sits in memory */
#define BNXT_STATUS_TX_SLOTS    32

BNXT_ADAPTER BnxtAdapter;

/* BCM573xx, 574xx, 575xx and 576xx, physical and virtual functions */
static const USHORT BnxtDeviceIds[] =
{
    0x1041, 0x1042, 0x1043, 0x1604, 0x1605, 0x1606, 0x1607, 0x1608,
    0x1609, 0x1614, 0x16BD, 0x16C0, 0x16C1, 0x16C5, 0x16C9, 0x16CA,
    0x16CC, 0x16CD, 0x16CE, 0x16CF, 0x16D0, 0x16D1, 0x16D2, 0x16D4,
    0x16D5, 0x16D6, 0x16D7, 0x16D8, 0x16D9, 0x16DA, 0x16DB, 0x16DC,
    0x16DE, 0x16DF, 0x16E0, 0x16E2, 0x16E3, 0x16E4, 0x16E7, 0x16E8,
    0x16E9, 0x16EA, 0x16EB, 0x16EC, 0x16ED, 0x16EE, 0x16EF, 0x16F0,
    0x16F1, 0x1750, 0x1751, 0x1752, 0x1760, 0x1761, 0x1762, 0x1799,
    0x1800, 0x1801, 0x1802, 0x1803, 0x1804, 0x1805, 0x1806, 0x1807,
    0x1808, 0x1809, 0x1812, 0x1902, 0x1903, 0x1906, 0x1907, 0x190A,
    0x190B, 0xD802, 0xD804, 0xD812, 0xD814, 0xD818, 0xD82A, 0xD82B,
    0xD82C, 0xD82D, 0xD82E, 0xD82F
};

BOOLEAN
NTAPI
BnxtIsDeviceId(
    _In_ USHORT DeviceId)
{
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(BnxtDeviceIds); Index++)
    {
        if (BnxtDeviceIds[Index] == DeviceId)
            return TRUE;
    }

    return FALSE;
}

/* Tells the chip which completions were seen, as every status poll does */
static
VOID
BnxtAcknowledge(
    _In_ PBNXT_ADAPTER Adapter)
{
    if (Adapter->ChipFlags & BNXT_CHIP_P5_PLUS)
        BnxtArmNq(Adapter, Adapter->Nq.Consumer);
    else
        BnxtWindowWrite(1, BNXT_DB_OFFSET, BNXT_DB_KEY_CP | BNXT_DB_IDX_VALID | Adapter->Cmpl.Consumer);
}

/* Returns finished frames to the free list, as many as a status poll holds */
static
ULONG
BnxtCompleteTransmits(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    PBNXT_PACKET Packet;
    ULONG Count;

    for (Count = 0; Count < BNXT_STATUS_TX_SLOTS; Count++)
    {
        Packet = BnxtQueuePop(&Adapter->TxDone);
        if (Packet == NULL)
            break;

        BnxtQueuePush(&Adapter->TxFree, Packet);
    }

    return Count;
}

/* FAMILY COMMANDS ************************************************************/

static
VOID
NTAPI
BnxtResetState(VOID)
{
    RtlZeroMemory(&BnxtAdapter, sizeof(BnxtAdapter));
}

/* Claims the device by the IDs in config space, not in BAR 0 */
static
BOOLEAN
NTAPI
BnxtIsSupported(VOID)
{
    ULONG VendorDevice = BcmReadConfig32(0);

    return (VendorDevice & 0xFFFF) == BCM_PCI_VENDOR_ID &&
           BnxtIsDeviceId((USHORT)(VendorDevice >> 16));
}

static
BOOLEAN
NTAPI
BnxtProbe(VOID)
{
    BnxtAdapter.State = BNXT_STATE_STOPPED;
    BnxtGetBasicInfo(&BnxtAdapter);
    return TRUE;
}

static
BOOLEAN
NTAPI
BnxtIsStopped(VOID)
{
    return BnxtAdapter.State == BNXT_STATE_STOPPED;
}

static
BOOLEAN
NTAPI
BnxtStart(VOID)
{
    if (BnxtAdapter.State != BNXT_STATE_STOPPED)
        return FALSE;

    BnxtAdapter.State = BNXT_STATE_STARTED;
    return TRUE;
}

static
BOOLEAN
NTAPI
BnxtGetInitInfo(
    _Out_ PBCM_INIT_INFO Info)
{
    if (BnxtAdapter.State == BNXT_STATE_STOPPED)
        return FALSE;

    BnxtAdapter.MemoryLimit = BNXT_MEMORY_REQUIRED;
    Info->MemoryRequired = BNXT_MEMORY_REQUIRED;
    Info->TxBufferSize = BNXT_BUFFER_SIZE;
    Info->RxBufferSize = BNXT_BUFFER_SIZE;
    return TRUE;
}

/**
 * @brief Brings the function up through the firmware.
 *
 * Windows reports no link as a plain device failure and leaves the firmware
 * objects in place, so this does too.
 */
static
BCM_INIT_RESULT
NTAPI
BnxtInitialize(
    _In_ PBCM_INIT_PARAMS Params,
    _Out_ PULONG LinkSpeed,
    _Out_ PULONG LinkDuplex)
{
    PBNXT_ADAPTER Adapter = &BnxtAdapter;

    /* The front end never reports link speed or duplex for this family */
    *LinkSpeed = 0;
    *LinkDuplex = 0;

    if (Adapter->State == BNXT_STATE_STOPPED)
        return BcmInitFailed;

    if (Adapter->State == BNXT_STATE_INITIALIZED)
        return BcmInitAlreadyDone;

    if (Params->MemoryLength < Adapter->MemoryLimit)
        return BcmInitFailed;

    Adapter->Memory = Params->Memory;
    Adapter->MemoryLength = Params->MemoryLength;
    BnxtLayoutMemory(Adapter);

    if (!BnxtGetDeviceInfo(Adapter))
        return BcmInitFailed;

    if (!BnxtQueryLink(Adapter) || !BnxtInitResources(Adapter))
        goto Unregister;

    BnxtSetCommand(BNXT_PCI_COMMAND_INTX_OFF, 0);
    if (!BnxtAllocResources(Adapter))
        goto Unregister;

    Adapter->State = BNXT_STATE_INITIALIZED;
    if (Adapter->LinkState != BNXT_LINK_UP)
    {
        Adapter->ResourcesAllocated = FALSE;
        BnxtShutdownChip(Adapter);
        return BcmInitFailed;
    }

    return BcmInitSuccess;

Unregister:
    BnxtHwrmDriverUnregister(Adapter);
    return BcmInitFailed;
}

/* The front end asks for its interrupt mask here; Windows only rings a doorbell */
static
BOOLEAN
NTAPI
BnxtDisableInterrupts(VOID)
{
    PBNXT_ADAPTER Adapter = &BnxtAdapter;

    if (Adapter->State == BNXT_STATE_STOPPED)
        return FALSE;

    if (!(Adapter->ChipFlags & BNXT_CHIP_P5_PLUS))
        BnxtWindowWrite(1, BNXT_DB_OFFSET, BNXT_DB_KEY_CP);
    else if (Adapter->ChipFlags & BNXT_CHIP_P7)
        BnxtArmNq(Adapter, Adapter->Nq.Consumer);
    else
        BnxtWindowWrite(1, BNXT_DB_OFFSET, BNXT_DB_KEY_CP | BNXT_DB_IDX_VALID | Adapter->Nq.Consumer);

    return TRUE;
}

static
BOOLEAN
NTAPI
BnxtGetStationAddress(
    _Out_writes_(6) PUCHAR Address)
{
    if (BnxtAdapter.State != BNXT_STATE_INITIALIZED)
        return FALSE;

    RtlCopyMemory(Address, BnxtAdapter.CurrentMac, sizeof(BnxtAdapter.CurrentMac));
    return TRUE;
}

static
BOOLEAN
NTAPI
BnxtEnableReceive(VOID)
{
    PBNXT_ADAPTER Adapter = &BnxtAdapter;

    if (Adapter->State == BNXT_STATE_STOPPED)
        return FALSE;

    /* The firmware's answer is not checked, as in Windows */
    Adapter->RxMask = BNXT_RX_FILTER_KDNET;
    if (Adapter->State == BNXT_STATE_INITIALIZED)
        BnxtHwrmSetRxMask(Adapter, Adapter->RxMask);

    return TRUE;
}

/* Reports the waiting frame first and services the rings after it */
static
BOOLEAN
NTAPI
BnxtPollReceive(
    _Out_ PULONG Length)
{
    PBNXT_ADAPTER Adapter = &BnxtAdapter;
    PBNXT_PACKET Packet;

    if (Adapter->State != BNXT_STATE_INITIALIZED)
        return FALSE;

    Packet = BnxtQueuePeek(&Adapter->RxReceived);
    *Length = Packet ? Packet->Length : 0;

    BnxtServiceInterrupt(Adapter);
    BnxtAcknowledge(Adapter);
    return TRUE;
}

/**
 * @brief Copies the oldest received frame out.
 *
 * With a VLAN set up in NVM the hardware strips tags, and the tag of the
 * last tagged frame sent goes back in.
 */
static
BOOLEAN
NTAPI
BnxtReceive(
    _Out_writes_bytes_(Size) PVOID Buffer,
    _In_ ULONG Size)
{
    PBNXT_ADAPTER Adapter = &BnxtAdapter;
    PUCHAR Target = Buffer;
    PBNXT_PACKET Packet;
    ULONG Growth, Copy;

    if (Adapter->State != BNXT_STATE_INITIALIZED)
        return FALSE;

    BnxtServiceInterrupt(Adapter);
    Packet = BnxtQueuePop(&Adapter->RxReceived);
    if (Packet == NULL)
        return FALSE;

    if (Adapter->Vlan != 0)
    {
        Growth = Adapter->TxVlanTag ? BNXT_VLAN_HEADER : 0;
        Copy = min((ULONG)Packet->Length + Growth, Size);

        RtlCopyMemory(Target, Packet->Buffer, BNXT_ETH_ADDRESSES);
        if (Growth != 0)
        {
            Target[12] = 0x81;
            Target[13] = 0x00;
            Target[14] = (UCHAR)(Adapter->TxVlanTag >> 8);
            Target[15] = (UCHAR)Adapter->TxVlanTag;
        }

        if (Copy > Growth + BNXT_ETH_ADDRESSES)
        {
            RtlCopyMemory(Target + BNXT_ETH_ADDRESSES + Growth,
                          Packet->Buffer + BNXT_ETH_ADDRESSES,
                          Copy - Growth - BNXT_ETH_ADDRESSES);
        }
    }
    else
    {
        RtlCopyMemory(Target, Packet->Buffer, min((ULONG)Packet->Length, Size));
    }

    BnxtQueuePush(&Adapter->RxFree, Packet);
    BnxtPostRxBuffers(Adapter);
    return TRUE;
}

/**
 * @brief Copies the frame into a packet buffer and queues it.
 *
 * A tagged frame keeps its tag and has it remembered for receive; an
 * untagged one gets the NVM VLAN inserted when there is one.
 */
static
BOOLEAN
NTAPI
BnxtTransmit(
    _In_reads_bytes_(Length) PVOID Frame,
    _In_ ULONG Length)
{
    PBNXT_ADAPTER Adapter = &BnxtAdapter;
    PUCHAR Source = Frame;
    PBNXT_PACKET Packet;
    PUCHAR Target;
    ULONG Body;

    if (Adapter->State != BNXT_STATE_INITIALIZED)
        return FALSE;

    Packet = BnxtQueuePop(&Adapter->TxFree);
    if (Packet == NULL)
        return FALSE;

    Target = Packet->Buffer;
    Adapter->TxVlanTag = 0;
    Packet->Length = (USHORT)Length;
    Packet->HeaderGrowth = 0;

    RtlZeroMemory(Target, BNXT_BUFFER_SIZE);
    RtlCopyMemory(Target, Source, BNXT_ETH_ADDRESSES);

    if (*(PUSHORT)(Source + BNXT_ETH_ADDRESSES) == BNXT_ETHERTYPE_VLAN)
    {
        Adapter->TxVlanTag = (USHORT)((Source[14] << 8) | Source[15]);
    }
    else if (Adapter->Vlan != 0)
    {
        Target[12] = 0x81;
        Target[13] = 0x00;
        Target[14] = (UCHAR)(Adapter->Vlan >> 8);
        Target[15] = (UCHAR)Adapter->Vlan;
        Packet->HeaderGrowth = BNXT_VLAN_HEADER;
    }

    /* Clamped to the buffer; Windows trusts the front end here */
    Body = Length - BNXT_ETH_ADDRESSES;
    Body = min(Body, BNXT_BUFFER_SIZE - BNXT_ETH_ADDRESSES - Packet->HeaderGrowth);
    RtlCopyMemory(Target + BNXT_ETH_ADDRESSES + Packet->HeaderGrowth, Source + BNXT_ETH_ADDRESSES, Body);

    Packet->Length += Packet->HeaderGrowth;
    if (Packet->Length < BNXT_MIN_FRAME)
        Packet->Length = BNXT_MIN_FRAME;

    Packet->FragmentPhysical = BcmPhysical(Target);
    Packet->FragmentLength = Packet->Length;
    Packet->FragmentCount = 1;

    BnxtSendPacket(Adapter, Packet);
    return TRUE;
}

static
BOOLEAN
NTAPI
BnxtPollTransmit(
    _Out_ PBOOLEAN Done)
{
    PBNXT_ADAPTER Adapter = &BnxtAdapter;

    *Done = FALSE;
    if (Adapter->State == BNXT_STATE_STOPPED)
        return FALSE;

    if (Adapter->State == BNXT_STATE_INITIALIZED)
        BnxtServiceInterrupt(Adapter);

    *Done = BnxtCompleteTransmits(Adapter) != 0;

    if (Adapter->State == BNXT_STATE_INITIALIZED)
        BnxtAcknowledge(Adapter);

    return TRUE;
}

/* Windows runs this whenever the family was started, initialized or not */
static
VOID
NTAPI
BnxtShutdown(VOID)
{
    if (BnxtAdapter.State == BNXT_STATE_STOPPED)
        return;

    BnxtAdapter.State = BNXT_STATE_STARTED;
    BnxtShutdownChip(&BnxtAdapter);
    KeStallExecutionProcessor(BNXT_SHUTDOWN_DELAY_US);
}

static
VOID
NTAPI
BnxtStop(VOID)
{
    if (BnxtAdapter.State == BNXT_STATE_STARTED)
        BnxtAdapter.State = BNXT_STATE_STOPPED;
}

const BCM_FAMILY BnxtFamily =
{
    BnxtResetState,
    BnxtIsSupported,
    BnxtProbe,
    BnxtIsStopped,
    BnxtStart,
    BnxtGetInitInfo,
    BnxtInitialize,
    BnxtDisableInterrupts,
    BnxtGetStationAddress,
    BnxtEnableReceive,
    BnxtPollReceive,
    BnxtReceive,
    BnxtTransmit,
    BnxtPollTransmit,
    BnxtShutdown,
    BnxtStop
};
