/*
 * PROJECT:     ReactOS Broadcom KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetXtreme-C/E bring up, rings, completions and recovery
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "bnxt.h"

/* Virtual functions, which take their address and VLAN from the PF */
static const USHORT BnxtVfDeviceIds[] =
{
    0x1606, 0x1607, 0x1608, 0x1609, 0x16BD, 0x16C1, 0x16C5, 0x16DC,
    0x1806, 0x1807, 0x1808, 0x1809, 0x1902, 0x1903, 0x1906, 0x1907,
    0x190A, 0x190B, 0xD82A, 0xD82B, 0xD82C, 0xD82D, 0xD82E, 0xD82F
};

/* NVM link speed field to the speed setting code, zero leaves it alone */
static const UCHAR BnxtSpeedCodes[16] =
{
    0, BNXT_SPEED_1G, BNXT_SPEED_10G, BNXT_SPEED_25G, BNXT_SPEED_40G,
    BNXT_SPEED_50G, BNXT_SPEED_100G, 12, 13, 14, 15, 16, 32, 48, 0, 0
};

/* DEVICE INFORMATION *********************************************************/

static
BOOLEAN
BnxtChipInFamily(
    _In_ ULONG ChipNum,
    _In_ ULONG First,
    _In_ ULONG Last)
{
    return ChipNum != Last && ((ChipNum - First) & BNXT_CHIP_FAMILY_MASK) == 0;
}

VOID
NTAPI
BnxtGetBasicInfo(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    static const ULONG ConfigReads[] =
    {
        BNXT_PCI_SUBSYSTEM, BNXT_PCI_INTERRUPT, BNXT_PCI_CACHE_LINE, BNXT_PCI_REVISION,
        BNXT_PCI_BAR0, BNXT_PCI_BAR1, BNXT_PCI_DEVICE_CAPS
    };
    ULONG ChipNum;
    ULONG Index;

    Adapter->DeviceId = (USHORT)(BcmReadConfig32(0) >> 16);

    /* Windows records these but nothing it does with bnxt reads them back */
    for (Index = 0; Index < RTL_NUMBER_OF(ConfigReads); Index++)
        BcmReadConfig32(ConfigReads[Index]);

    Adapter->ChipId |= BnxtGrcRead(BNXT_CHIP_NUM_REG) << 16;
    Adapter->ChipId |= BnxtGrcRead(BNXT_CHIP_REV_REG) << 12;
    Adapter->ChipId |= BnxtGrcRead(BNXT_CHIP_METAL_REG) << 4;

    ChipNum = Adapter->ChipId & BNXT_CHIP_NUM_MASK;
    if (BnxtChipInFamily(ChipNum, BNXT_CHIP_57508, BNXT_CHIP_57508_LAST))
        Adapter->ChipFlags |= BNXT_CHIP_NQ_COMPLETIONS | BNXT_CHIP_P5_PLUS;
    if (BnxtChipInFamily(ChipNum, BNXT_CHIP_57608, BNXT_CHIP_57608_LAST))
        Adapter->ChipFlags |= BNXT_CHIP_P7 | BNXT_CHIP_P5_PLUS;

    BnxtSetCommand(BNXT_PCI_COMMAND_MASTER, 0);

    for (Index = 0; Index < RTL_NUMBER_OF(BnxtVfDeviceIds); Index++)
    {
        if (BnxtVfDeviceIds[Index] == Adapter->DeviceId)
            Adapter->FuncFlags |= BNXT_FUNC_VF;
    }
}

/* Applies the NVM speed and VLAN settings */
static
VOID
BnxtApplyUserConfig(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    UCHAR Code = BnxtSpeedCodes[(Adapter->LinkConfig >> 7) & 0xF];

    if (Code != 0)
        Adapter->SpeedSetting = Code;

    if (Adapter->VlanConfig & 0x10000)
        Adapter->Vlan = (USHORT)Adapter->VlanConfig;

    Adapter->RxBufferCount = BNXT_RX_RING_SIZE;
    Adapter->TxBufferCount = BNXT_TX_RING_SIZE;
}

/**
 * @brief Talks the firmware through the function setup Windows does.
 *
 * Failures after the driver registered unregister it again.
 */
BOOLEAN
NTAPI
BnxtGetDeviceInfo(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    PHWRM_FUNC_QCAPS_OUTPUT Qcaps;
    PHWRM_QUEUE_QPORTCFG_OUTPUT Queue;
    PHWRM_PORT_PHY_QCAPS_OUTPUT PhyCaps;

    BnxtGetBasicInfo(Adapter);
    if (!BnxtHwrmGetVersion(Adapter) || BnxtHwrmFuncReset(Adapter) == NULL)
        return FALSE;

    Qcaps = BnxtHwrmCommand(Adapter, HWRM_FUNC_QCAPS, HWRM_NA_SIGNATURE);
    if (Qcaps == NULL)
        return FALSE;

    Adapter->Fid = Qcaps->Fid;
    Adapter->PortId = Qcaps->PortId;
    Adapter->FuncCapFlags = Qcaps->Flags;
    if (Qcaps->FlagsExt & FUNC_QCAPS_FLAGS_EXT_RESTRICTED)
        Adapter->Restricted = TRUE;
    RtlCopyMemory(Adapter->PermanentMac, Qcaps->MacAddress, sizeof(Adapter->PermanentMac));

    if (!BnxtHwrmFuncQcfg(Adapter) || !BnxtHwrmDriverRegister(Adapter))
        return FALSE;

    if ((Adapter->FuncCapFlags & FUNC_QCAPS_FLAGS_ERROR_RECOVERY_CAPABLE) &&
        !BnxtHwrmErrorRecoveryQcfg(Adapter))
    {
        return FALSE;
    }

    Queue = BnxtHwrmQueuePortConfig(Adapter);
    if (Queue == NULL)
        goto Unregister;

    Adapter->QueueId = Queue->QueueId0;

    if ((Adapter->ChipFlags & BNXT_CHIP_P5_PLUS) && !(Adapter->FuncFlags & BNXT_FUNC_VF) &&
        !BnxtHwrmBackingStore(Adapter))
    {
        goto Unregister;
    }

    BnxtHwrmResourceQcaps(Adapter);
    if (!BnxtHwrmFuncConfig(Adapter))
        goto Unregister;

    PhyCaps = BnxtHwrmCommand(Adapter, HWRM_PORT_PHY_QCAPS, HWRM_NA_SIGNATURE);
    if (PhyCaps == NULL)
        goto Unregister;

    Adapter->PhyFlags = PhyCaps->Flags;
    if (!BnxtHwrmManufacturingInfo(Adapter))
        goto Unregister;

    /* 57508 class parts only run with the preboot legacy rings */
    if ((Adapter->ChipFlags & BNXT_CHIP_NQ_COMPLETIONS) && !(Adapter->FuncFlags & BNXT_FUNC_LEGACY_RINGS))
        goto Unregister;

    Adapter->Vlan = 0;
    RtlCopyMemory(Adapter->CurrentMac, Adapter->PermanentMac, sizeof(Adapter->CurrentMac));
    BnxtApplyUserConfig(Adapter);
    Adapter->Mtu = BNXT_BUFFER_SIZE;
    return TRUE;

Unregister:
    BnxtHwrmDriverUnregister(Adapter);
    return FALSE;
}

/* The first two pages go to the HWRM response and scratch DMA areas */
VOID
NTAPI
BnxtLayoutMemory(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    Adapter->MemoryUsed = 0;
    Adapter->Base = (PUCHAR)(((ULONG_PTR)Adapter->Memory + BNXT_MEMORY_ALIGN) & ~(ULONG_PTR)BNXT_MEMORY_ALIGN);
    Adapter->MemoryPhysical = BcmPhysical(Adapter->Memory);
    Adapter->BasePhysical = (Adapter->MemoryPhysical.QuadPart + BNXT_MEMORY_ALIGN) & ~(ULONG64)BNXT_MEMORY_ALIGN;

    Adapter->Response.Virtual = Adapter->Base;
    Adapter->Response.Physical.QuadPart = Adapter->BasePhysical;
    Adapter->Scratch.Virtual = Adapter->Base + BNXT_HWRM_PAGE_SIZE;
    Adapter->Scratch.Physical.QuadPart = Adapter->BasePhysical + BNXT_HWRM_PAGE_SIZE;
    Adapter->MemoryUsed = BNXT_HWRM_PAGES_SIZE;
}

/* LINK ***********************************************************************/

/* Checks the link, configuring the PHY once when it is down */
BOOLEAN
NTAPI
BnxtQueryLink(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    if (!BnxtHwrmPortPhyQcfg(Adapter))
        return FALSE;

    if (Adapter->LinkState == BNXT_LINK_UP)
        return TRUE;

    BnxtHwrmPortPhyConfig(Adapter);
    return BnxtHwrmPortPhyQcfg(Adapter);
}

static
VOID
BnxtWaitForLink(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    ULONG Poll;

    for (Poll = 0; Poll < BNXT_LINK_POLLS; Poll++)
    {
        if (!BnxtHwrmPortPhyQcfg(Adapter) || Adapter->LinkState == BNXT_LINK_UP)
            return;

        KeStallExecutionProcessor(BNXT_LINK_POLL_US);
    }
}

/* RINGS **********************************************************************/

static
BOOLEAN
BnxtInitRing(
    _Inout_ PBNXT_ADAPTER Adapter,
    _Out_ PBNXT_RING Ring,
    _In_ USHORT Size)
{
    ULONG Align = (Adapter->ChipFlags & BNXT_CHIP_P5_PLUS) ? BNXT_P5_RING_ALIGN : BNXT_MEMORY_ALIGN;

    if (!BnxtAllocate(Adapter, &Ring->Ring, Size * sizeof(BNXT_BD), Align) ||
        !BnxtAllocate(Adapter, &Ring->Packets, Size * BNXT_PACKET_SLOT, Align))
    {
        return FALSE;
    }

    Ring->Producer = 0;
    Ring->Epoch = 0;
    Ring->Size = Size;
    Ring->Cursor = Ring->Ring.Virtual;
    return TRUE;
}

static
BOOLEAN
BnxtInitCmplRing(
    _Inout_ PBNXT_ADAPTER Adapter,
    _Out_ PBNXT_CMPL_RING Ring)
{
    if (!BnxtAllocate(Adapter, &Ring->Ring, BNXT_CMPL_RING_BYTES, BNXT_MEMORY_ALIGN))
        return FALSE;

    Ring->Consumer = 0;
    Ring->Size = BNXT_CMPL_RING_SIZE;
    Ring->RingId = 0;
    Ring->Valid = 1;
    Ring->Epoch = 0;
    return TRUE;
}

/* Puts every packet slot on its free queue; the one that does not fit is left out */
static
VOID
BnxtInitPackets(
    _In_ PBNXT_RING Ring,
    _Inout_ PBNXT_QUEUE FreeQueue,
    _In_ ULONG Count)
{
    ULONG Index;

    for (Index = 0; Index < Count; Index++)
        BnxtQueuePush(FreeQueue, (PUCHAR)Ring->Packets.Virtual + Index * BNXT_PACKET_SLOT);
}

static
BOOLEAN
BnxtGiveBuffers(
    _Inout_ PBNXT_ADAPTER Adapter,
    _Inout_ PBNXT_QUEUE FreeQueue,
    _In_ ULONG Count)
{
    PBNXT_PACKET Packet;
    BNXT_DMA Buffer;
    ULONG Index;

    /* Windows cycles through the queue, so its one spare slot goes round twice */
    for (Index = 0; Index < Count; Index++)
    {
        Packet = BnxtQueuePop(FreeQueue);
        if (!BnxtAllocate(Adapter, &Buffer, BNXT_BUFFER_SIZE, BNXT_MEMORY_ALIGN))
            return FALSE;

        Packet->Buffer = Buffer.Virtual;
        Packet->BufferPhysical = Buffer.Physical;
        BnxtQueuePush(FreeQueue, Packet);
    }

    return TRUE;
}

/**
 * @brief Lays out the rings, packet slots and frame buffers in driver memory.
 *
 * The notification ring is carved out on every chip, as Windows does.
 */
BOOLEAN
NTAPI
BnxtInitResources(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    BnxtQueueInit(&Adapter->TxFree, Adapter->TxSlots[0], BNXT_TX_RING_SIZE);
    BnxtQueueInit(&Adapter->TxPosted, Adapter->TxSlots[1], BNXT_TX_RING_SIZE);
    BnxtQueueInit(&Adapter->TxDone, Adapter->TxSlots[2], BNXT_TX_RING_SIZE);
    if (!BnxtInitRing(Adapter, &Adapter->Tx, BNXT_TX_RING_SIZE))
        return FALSE;

    BnxtQueueInit(&Adapter->RxFree, Adapter->RxSlots[0], BNXT_RX_RING_SIZE);
    BnxtQueueInit(&Adapter->RxPosted, Adapter->RxSlots[1], BNXT_RX_RING_SIZE);
    BnxtQueueInit(&Adapter->RxReceived, Adapter->RxSlots[2], BNXT_RX_RING_SIZE);
    if (!BnxtInitRing(Adapter, &Adapter->Rx, BNXT_RX_RING_SIZE))
        return FALSE;

    if (!(Adapter->ChipFlags & BNXT_CHIP_NQ_COMPLETIONS) && !BnxtInitCmplRing(Adapter, &Adapter->Cmpl))
        return FALSE;

    if (!BnxtInitCmplRing(Adapter, &Adapter->Nq))
        return FALSE;

    Adapter->NqToggle = 0;

    BnxtInitPackets(&Adapter->Tx, &Adapter->TxFree, Adapter->TxBufferCount);
    BnxtInitPackets(&Adapter->Rx, &Adapter->RxFree, Adapter->RxBufferCount);

    return BnxtGiveBuffers(Adapter, &Adapter->RxFree, Adapter->RxBufferCount) &&
           BnxtGiveBuffers(Adapter, &Adapter->TxFree, Adapter->TxBufferCount);
}

/**
 * @brief Creates the firmware rings, VNIC and filter, then waits for link.
 *
 * Each failure frees what was created before it, in Windows' order.
 */
BOOLEAN
NTAPI
BnxtAllocResources(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    BOOLEAN P5 = (Adapter->ChipFlags & BNXT_CHIP_P5_PLUS) != 0;
    BOOLEAN NqCompletions = (Adapter->ChipFlags & BNXT_CHIP_NQ_COMPLETIONS) != 0;
    PHWRM_ID_OUTPUT Response;

    if (P5 && !BnxtHwrmRingAlloc(Adapter, RING_ALLOC_TYPE_NQ))
        return FALSE;

    if (!NqCompletions && !BnxtHwrmRingAlloc(Adapter, RING_ALLOC_TYPE_L2_CMPL))
        goto FreeNq;

    Response = BnxtHwrmStatCtxAlloc(Adapter);
    if (Response == NULL)
        goto FreeCmpl;

    Adapter->StatCtxId = Response->Id32;
    if (!BnxtHwrmRingAlloc(Adapter, RING_ALLOC_TYPE_TX))
        goto FreeStat;

    if (!BnxtHwrmRingAlloc(Adapter, RING_ALLOC_TYPE_RX))
        goto FreeTx;

    if (!P5)
    {
        Response = BnxtHwrmRingGroupAlloc(Adapter);
        if (Response == NULL)
        {
            BnxtHwrmRingFree(Adapter, RING_ALLOC_TYPE_RX, Adapter->Rx.RingId);
            goto FreeTx;
        }

        Adapter->RingGroupId = Response->Id32;
    }

    if ((Adapter->FuncFlags & BNXT_FUNC_VF) && BnxtHwrmFuncVfConfig(Adapter) == NULL)
        goto FreeRings;

    Response = BnxtHwrmCommand(Adapter, HWRM_VNIC_ALLOC, VNIC_ALLOC_FLAGS_DEFAULT);
    if (Response == NULL)
        goto FreeRings;

    Adapter->VnicId = Response->Id16;
    if (!BnxtHwrmSetAsyncEventCr(Adapter))
        goto FreeVnic;

    BnxtPostRxBuffers(Adapter);
    if (!BnxtHwrmVnicConfig(Adapter) || !BnxtHwrmL2FilterAlloc(Adapter))
        goto FreeVnic;

    BnxtWaitForLink(Adapter);
    Adapter->ResourcesAllocated = TRUE;
    return TRUE;

FreeVnic:
    BnxtHwrmCommand(Adapter, HWRM_VNIC_FREE, Adapter->VnicId);
FreeRings:
    BnxtHwrmFreeRings(Adapter);
    return FALSE;

FreeTx:
    BnxtHwrmRingFree(Adapter, RING_ALLOC_TYPE_TX, Adapter->Tx.RingId);
FreeStat:
    BnxtHwrmCommand(Adapter, HWRM_STAT_CTX_FREE, Adapter->StatCtxId);
FreeCmpl:
    if (!NqCompletions)
        BnxtHwrmRingFree(Adapter, RING_ALLOC_TYPE_L2_CMPL, Adapter->Cmpl.RingId);
FreeNq:
    if (P5)
        BnxtHwrmRingFree(Adapter, RING_ALLOC_TYPE_NQ, Adapter->Nq.RingId);
    return FALSE;
}

/* Hands every free receive buffer to the chip */
ULONG
NTAPI
BnxtPostRxBuffers(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    PBNXT_RING Ring = &Adapter->Rx;
    PBNXT_PACKET Packet;
    ULONG Posted = 0;
    ULONG P7Value;

    while ((Packet = BnxtQueuePop(&Adapter->RxFree)) != NULL)
    {
        Ring->Cursor->FlagsType = RX_BD_TYPE_RX_PROD_PKT;
        Ring->Cursor->Length = BNXT_BUFFER_SIZE;
        Ring->Cursor->Opaque = Ring->Producer;
        Ring->Cursor->Address = Packet->BufferPhysical.QuadPart;
        Ring->Cursor++;
        BnxtQueuePush(&Adapter->RxPosted, Packet);
        Posted++;

        if (++Ring->Producer == BNXT_RX_RING_SIZE)
        {
            Ring->Producer = 0;
            Ring->Cursor = Ring->Ring.Virtual;
            Ring->Epoch ^= 1;
        }
    }

    if (Posted != 0)
    {
        P7Value = BNXT_DB_P7_RX | Ring->Producer;
        if (Ring->Epoch)
            P7Value |= BNXT_DB_P7_EPOCH;

        BnxtRingDoorbell(Adapter, BNXT_DB_KEY_RX | Ring->Producer, P7Value);
    }

    return Posted;
}

static
USHORT
BnxtLengthHint(
    _In_ USHORT Length)
{
    if (Length < 512)
        return 0;
    if (Length < 1024)
        return TX_BD_LHINT_512_TO_1023;
    if (Length < 2048)
        return TX_BD_LHINT_1024_TO_2047;

    return TX_BD_LHINT_2048_AND_ABOVE;
}

/* Queues one single fragment frame and rings the TX doorbell */
VOID
NTAPI
BnxtSendPacket(
    _Inout_ PBNXT_ADAPTER Adapter,
    _Inout_ PBNXT_PACKET Packet)
{
    PBNXT_RING Ring = &Adapter->Tx;
    PBNXT_BD Bd = Ring->Cursor;
    ULONG P7Value;

    Bd->FlagsType = BnxtLengthHint(Packet->Length);
    Bd->Length = (USHORT)Packet->FragmentLength;
    Bd->Opaque = Ring->Producer;
    Bd->Address = Packet->FragmentPhysical.QuadPart;
    Ring->Cursor++;

    if (++Ring->Producer == BNXT_TX_RING_SIZE)
    {
        Ring->Producer = 0;
        Ring->Cursor = Ring->Ring.Virtual;
        Ring->Epoch ^= 1;
    }

    Bd->FlagsType |= (USHORT)(Packet->FragmentCount << TX_BD_BD_COUNT_SHIFT);
    Bd->FlagsType |= TX_BD_FLAGS_COAL_NOW | TX_BD_FLAGS_PACKET_END;

    BnxtQueuePush(&Adapter->TxPosted, Packet);

    P7Value = BNXT_DB_P7_TX | Ring->Producer;
    if (Ring->Epoch)
        P7Value |= BNXT_DB_P7_EPOCH;

    BnxtRingDoorbell(Adapter, BNXT_DB_KEY_TX | Ring->Producer, P7Value);
}

/* COMPLETIONS ****************************************************************/

static
VOID
BnxtAdvance(
    _Inout_ PBNXT_CMPL_RING Ring,
    _In_ USHORT Count)
{
    ULONG Next = Ring->Consumer + Count;

    if (Next >= Ring->Size)
    {
        Next -= Ring->Size;
        Ring->Valid ^= 1;
        Ring->Epoch ^= 1;
    }

    Ring->Consumer = (USHORT)Next;
}

/* Frames with errors and our own frames echoed back go straight back */
static
VOID
BnxtReceiveCompletion(
    _Inout_ PBNXT_ADAPTER Adapter,
    _In_ PBNXT_CMPL First,
    _In_ PBNXT_CMPL Second)
{
    PBNXT_PACKET Packet;
    USHORT Errors;

    Packet = BnxtQueuePop(&Adapter->RxPosted);
    if (Packet == NULL)
        return;

    Packet->Length = First->Info;
    Errors = Second->ErrorsValid;
    if (Errors >= RX_ERRORS_FIRST_ERROR && Errors != RX_ERRORS_TOLERATED_A && Errors != RX_ERRORS_TOLERATED_B)
    {
        BnxtQueuePush(&Adapter->RxFree, Packet);
        return;
    }

    if (RtlEqualMemory(Packet->Buffer + 6, Adapter->CurrentMac, sizeof(Adapter->CurrentMac)))
        BnxtQueuePush(&Adapter->RxFree, Packet);
    else
        BnxtQueuePush(&Adapter->RxReceived, Packet);
}

static VOID BnxtRecover(_Inout_ PBNXT_ADAPTER Adapter);

/**
 * @brief Handles one firmware event.
 *
 * @return TRUE when a fatal reset was recovered from and the rings were
 * rebuilt, so the caller must stop walking the old ones.
 */
static
BOOLEAN
BnxtAsyncEvent(
    _Inout_ PBNXT_ADAPTER Adapter,
    _In_ PBNXT_CMPL Event)
{
    switch (Event->Info)
    {
        case ASYNC_EVENT_LINK_STATUS_CHANGE:
            Adapter->LinkState = (Event->Data1 & ASYNC_LINK_STATUS_UP) ? BNXT_LINK_UP : BNXT_LINK_DOWN;
            break;

        case ASYNC_EVENT_RESET_NOTIFY:
            if ((Event->Data1 & ASYNC_RESET_REASON_MASK) != ASYNC_RESET_REASON_FATAL)
                break;

            Adapter->ResetWaitMin = Event->WaitMin ? Event->WaitMin : BNXT_FW_DEFAULT_MIN_DSECS;
            if (Adapter->RecoveryEnabled)
            {
                BnxtRecover(Adapter);
                return TRUE;
            }
            break;

        case ASYNC_EVENT_ERROR_RECOVERY:
            Adapter->RecoveryEnabled = TRUE;
            break;
    }

    return FALSE;
}

/**
 * @brief Walks a completion ring until it finds an entry not yet written.
 *
 * @return FALSE when a recovery replaced the rings mid walk.
 */
static
BOOLEAN
BnxtWalkCompletions(
    _Inout_ PBNXT_ADAPTER Adapter,
    _Inout_ PBNXT_CMPL_RING Ring,
    _Out_ PUSHORT LastIndex)
{
    PBNXT_CMPL Base = Ring->Ring.Virtual;
    PBNXT_CMPL Entry, Next;
    PBNXT_PACKET Packet;
    UCHAR NextValid;
    USHORT Type;

    for (;;)
    {
        *LastIndex = Ring->Consumer;
        Entry = &Base[Ring->Consumer];
        if ((((volatile BNXT_CMPL *)Entry)->Valid & CMPL_VALID) != Ring->Valid)
            return TRUE;

        Type = Entry->Type & CMPL_TYPE_MASK;
        if (Type == CMPL_TYPE_RX_L2 || Type == CMPL_TYPE_RX_L2_V3)
        {
            /* Receive completions take two entries; wait for the second */
            if (Ring->Consumer == Ring->Size - 1)
            {
                Next = Base;
                NextValid = Ring->Valid ^ 1;
            }
            else
            {
                Next = Entry + 1;
                NextValid = Ring->Valid;
            }

            if ((((volatile BNXT_CMPL *)Next)->ErrorsValid & CMPL_VALID) != NextValid)
                return TRUE;

            BnxtReceiveCompletion(Adapter, Entry, Next);
            BnxtAdvance(Ring, 2);
            continue;
        }

        switch (Type)
        {
            case CMPL_TYPE_TX_L2:
                Packet = BnxtQueuePop(&Adapter->TxPosted);
                if (Packet != NULL)
                    BnxtQueuePush(&Adapter->TxDone, Packet);
                BnxtAdvance(Ring, 1);
                break;

            case CMPL_TYPE_SKIP_TWO:
                BnxtAdvance(Ring, 2);
                break;

            case CMPL_TYPE_SKIP_ONE:
                BnxtAdvance(Ring, 1);
                break;

            case CMPL_TYPE_HWRM_ASYNC_EVENT:
                if (BnxtAsyncEvent(Adapter, Entry))
                    return FALSE;
                BnxtAdvance(Ring, 1);
                break;

            default:
                BnxtAdvance(Ring, 1);
                return TRUE;
        }
    }
}

/* The separate completion ring of non 57508 parts */
static
VOID
BnxtServiceCmplRing(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    PBNXT_CMPL_RING Ring = &Adapter->Cmpl;
    USHORT Start = Ring->Consumer;
    USHORT Last;
    ULONG P7Value;

    if (!BnxtWalkCompletions(Adapter, Ring, &Last) || Ring->Consumer == Start)
        return;

    /* Windows acknowledges up to the entry it looked at last */
    P7Value = BNXT_DB_P7_CQ | Last | (Adapter->NqToggle << BNXT_DB_P7_TOGGLE_SHIFT);
    if (Ring->Epoch)
        P7Value |= BNXT_DB_P7_EPOCH;

    BnxtRingDoorbell(Adapter, BNXT_DB_KEY_CP | BNXT_DB_IDX_VALID | Last, P7Value);
}

/* 57508 class parts post their completions straight to the notification ring */
static
VOID
BnxtServiceNqCompletions(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    PBNXT_CMPL_RING Ring = &Adapter->Nq;
    USHORT Start = Ring->Consumer;
    USHORT Last;

    if (!BnxtWalkCompletions(Adapter, Ring, &Last) || Ring->Consumer == Start)
        return;

    BnxtWindowWrite(1, BNXT_DB_OFFSET, BNXT_DB_KEY_CP | BNXT_DB_IDX_VALID | Last);
}

static
VOID
BnxtServiceNotifications(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    PBNXT_CMPL_RING Ring = &Adapter->Nq;
    PBNXT_CMPL Base = Ring->Ring.Virtual;
    USHORT Start = Ring->Consumer;
    volatile BNXT_CMPL *Entry;

    for (;;)
    {
        Entry = &Base[Ring->Consumer];
        if ((Entry->Valid & CMPL_VALID) != Ring->Valid)
            break;

        Adapter->NqToggle = (Entry->Type & 0xFF) >> CMPL_TOGGLE_SHIFT;
        if ((Entry->Type & CMPL_TYPE_MASK) != CMPL_TYPE_NQ_NOTIFICATION)
            break;

        BnxtAdvance(Ring, 1);
    }

    if (Ring->Consumer != Start && (Adapter->ChipFlags & BNXT_CHIP_P5_PLUS))
        BnxtArmNq(Adapter, Ring->Consumer);

    if (Adapter->ChipFlags & BNXT_CHIP_NQ_COMPLETIONS)
        BnxtServiceNqCompletions(Adapter);
    else
        BnxtServiceCmplRing(Adapter);
}

VOID
NTAPI
BnxtServiceRings(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    if (Adapter->ChipFlags & BNXT_CHIP_P5_PLUS)
        BnxtServiceNotifications(Adapter);
    else
        BnxtServiceCmplRing(Adapter);
}

VOID
NTAPI
BnxtServiceInterrupt(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    BnxtServiceRings(Adapter);
    if (!BnxtQueueEmpty(&Adapter->RxFree))
        BnxtPostRxBuffers(Adapter);
}

/* SHUTDOWN AND RECOVERY ******************************************************/

/**
 * @brief Tears down the filter, VNIC and rings and unregisters the driver.
 *
 * Received frames are drained until the ring has been quiet for a while.
 */
VOID
NTAPI
BnxtShutdownChip(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    ULONG Poll, Idle;

    if (!Adapter->ResourcesAllocated)
        return;

    BnxtHwrmL2FilterFree(Adapter);
    BnxtHwrmSetRxMask(Adapter, 0);
    BnxtHwrmVnicConfig(Adapter);

    for (Poll = 0, Idle = 0; Poll < BNXT_DRAIN_POLLS; Poll++)
    {
        BnxtPostRxBuffers(Adapter);
        BnxtServiceRings(Adapter);

        if (BnxtQueueEmpty(&Adapter->RxReceived))
        {
            if (Idle == BNXT_DRAIN_IDLE_POLLS)
                break;
            Idle++;
        }
        else
        {
            BnxtQueuePush(&Adapter->RxFree, BnxtQueuePop(&Adapter->RxReceived));
            Idle = 0;
        }

        KeStallExecutionProcessor(BNXT_DRAIN_POLL_US);
    }

    BnxtHwrmCommand(Adapter, HWRM_VNIC_FREE, Adapter->VnicId);
    BnxtHwrmFreeRings(Adapter);
    BnxtHwrmDriverUnregister(Adapter);
    Adapter->ResourcesAllocated = FALSE;
}

/* Firmware health registers name their space in the low two bits */
static
ULONG
BnxtReadHealthRegister(
    _In_ PBNXT_ADAPTER Adapter,
    _In_ ULONG Register)
{
    ULONG Offset = Register & ~3UL;
    ULONG Value;

    switch (Register & 3)
    {
        case 0:
            Value = BcmReadConfig32(Offset);
            break;
        case 1:
            Value = BnxtGrcRead(Offset);
            break;
        case 2:
            Value = BnxtBarRead(0, Offset);
            break;
        default:
            Value = BnxtBarRead(1, Offset);
            break;
    }

    if (Register == Adapter->ResetInProgressReg)
        Value &= Adapter->ResetInProgressMask;

    return Value;
}

/* Rebuilds everything from the memory layout up once the firmware is back */
static
VOID
BnxtReload(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    BnxtLayoutMemory(Adapter);
    if (!BnxtGetDeviceInfo(Adapter) || !BnxtInitResources(Adapter) || !BnxtAllocResources(Adapter))
        return;

    BnxtHwrmSetRxMask(Adapter, Adapter->RxMask);
    Adapter->State = BNXT_STATE_INITIALIZED;
}

/**
 * @brief Rides out a fatal firmware reset the way Windows does.
 *
 * Bus mastering goes off for the reset wait, then the health register is
 * polled once a second before the function is set up again.
 */
static
VOID
BnxtRecover(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    ULONG Polls, Poll, Wait;

    if (!Adapter->RecoveryEnabled || Adapter->RecoveryActive)
        return;

    Polls = Adapter->MaxBailoutTime / 10;
    Adapter->RecoveryActive = TRUE;

    BnxtSetCommand(0, BNXT_PCI_COMMAND_MASTER);
    Adapter->State = BNXT_STATE_STOPPED;
    Adapter->ResourcesAllocated = FALSE;

    Wait = Adapter->ResetWaitMin * BNXT_FW_WAIT_UNIT_US;
    KeStallExecutionProcessor(max(Wait, BNXT_FW_MIN_WAIT_US));
    BnxtSetCommand(BNXT_PCI_COMMAND_MASTER, 0);

    for (Poll = 0; Poll < Polls; Poll++)
    {
        if ((BnxtReadHealthRegister(Adapter, Adapter->FwHealthReg) & 0xFFFF) == BNXT_FW_HEALTHY)
        {
            BnxtReload(Adapter);
            break;
        }

        KeStallExecutionProcessor(BNXT_FW_POLL_US);
    }

    Adapter->RecoveryActive = FALSE;
}
