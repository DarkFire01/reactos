/*
 * PROJECT:     ReactOS Broadcom KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetXtreme-C/E register access, doorbells, queues and memory
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "bnxt.h"

/* REGISTER ACCESS ************************************************************/

/**
 * @brief Writes a BAR register through the config space window.
 *
 * Windows reaches both the HWRM channel and the doorbells this way.
 */
VOID
NTAPI
BnxtWindowWrite(
    _In_ ULONG Bar,
    _In_ ULONG Offset,
    _In_ ULONG Value)
{
    ULONG Slot = Bar ? sizeof(ULONG) : 0;

    BcmWriteConfig32(BNXT_PCI_WINDOW_ADDRESS + Slot, Offset);
    BcmWriteConfig32(BNXT_PCI_WINDOW_DATA + Slot, Value);
}

static
VOID
BnxtSetGrcWindow(
    _In_ ULONG Register)
{
    BcmWriteBar32(BNXT_GRC_WINDOW_BASE, Register & BNXT_GRC_PAGE_MASK);
}

ULONG
NTAPI
BnxtGrcRead(
    _In_ ULONG Register)
{
    BnxtSetGrcWindow(Register);
    return BcmReadBar32(BNXT_GRC_WINDOW | (Register & BNXT_GRC_OFFSET_MASK));
}

/* Reads a BAR at the full offset after pointing the GRC window at its page */
ULONG
NTAPI
BnxtBarRead(
    _In_ ULONG Bar,
    _In_ ULONG Register)
{
    PUCHAR Base;

    BnxtSetGrcWindow(Register);
    Base = BcmKdNet->Device->BaseAddress[Bar].TranslatedAddress;
    return READ_REGISTER_ULONG((PULONG)(Base + Register));
}

VOID
NTAPI
BnxtSetCommand(
    _In_ ULONG Set,
    _In_ ULONG Clear)
{
    ULONG Command = BcmReadConfig32(BNXT_PCI_COMMAND);

    Command = (Command | Set) & ~Clear;
    BcmWriteConfig32(BNXT_PCI_COMMAND, Command);
}

/* DOORBELLS ******************************************************************/

/* Rings a doorbell, picking the P7 form when the chip wants it */
VOID
NTAPI
BnxtRingDoorbell(
    _In_ PBNXT_ADAPTER Adapter,
    _In_ ULONG Value,
    _In_ ULONG P7Value)
{
    if (Adapter->ChipFlags & BNXT_CHIP_P7)
        BnxtWindowWrite(1, BNXT_DB_P7_OFFSET, P7Value);
    else
        BnxtWindowWrite(1, BNXT_DB_OFFSET, Value);
}

VOID
NTAPI
BnxtArmNq(
    _In_ PBNXT_ADAPTER Adapter,
    _In_ USHORT Index)
{
    ULONG P7Value = BNXT_DB_P7_NQ_ARM | Index;

    if (Adapter->Nq.Epoch)
        P7Value |= BNXT_DB_P7_EPOCH;

    BnxtRingDoorbell(Adapter, BNXT_DB_NQ_ARM | Index, P7Value);
}

/* QUEUES *********************************************************************/

/*
 * Both ends walk down through the slots and wrap to the top, so a queue
 * holds one entry less than it has slots. Windows behaves the same way,
 * which leaves the last packet of each ring out of the free list.
 */

VOID
NTAPI
BnxtQueueInit(
    _Out_ PBNXT_QUEUE Queue,
    _In_ PVOID *Slots,
    _In_ ULONG Size)
{
    Queue->Head = 0;
    Queue->Tail = 0;
    Queue->Size = Size;
    Queue->Slots = Slots;
}

BOOLEAN
NTAPI
BnxtQueueEmpty(
    _In_ PBNXT_QUEUE Queue)
{
    return Queue->Head == Queue->Tail;
}

static
ULONG
BnxtQueueStep(
    _In_ PBNXT_QUEUE Queue,
    _In_ ULONG Position)
{
    if (Position == 0)
        Position = Queue->Size;

    return Position - 1;
}

PVOID
NTAPI
BnxtQueuePeek(
    _In_ PBNXT_QUEUE Queue)
{
    if (BnxtQueueEmpty(Queue))
        return NULL;

    return Queue->Slots[BnxtQueueStep(Queue, Queue->Head)];
}

PVOID
NTAPI
BnxtQueuePop(
    _Inout_ PBNXT_QUEUE Queue)
{
    if (BnxtQueueEmpty(Queue))
        return NULL;

    Queue->Head = BnxtQueueStep(Queue, Queue->Head);
    return Queue->Slots[Queue->Head];
}

BOOLEAN
NTAPI
BnxtQueuePush(
    _Inout_ PBNXT_QUEUE Queue,
    _In_ PVOID Item)
{
    ULONG Next = BnxtQueueStep(Queue, Queue->Tail);

    if (Next == Queue->Head)
        return FALSE;

    Queue->Slots[Next] = Item;
    Queue->Tail = Next;
    return TRUE;
}

/* MEMORY *********************************************************************/

/**
 * @brief Carves zeroed, aligned memory out of what the front end handed over.
 *
 * The limit is the amount the family asked for, not what it was given.
 */
BOOLEAN
NTAPI
BnxtAllocate(
    _Inout_ PBNXT_ADAPTER Adapter,
    _Out_ PBNXT_DMA Dma,
    _In_ ULONG Size,
    _In_ ULONG AlignMask)
{
    ULONG Offset;

    if ((ULONG64)Adapter->MemoryUsed + AlignMask > Adapter->MemoryLimit)
        return FALSE;

    Offset = (Adapter->MemoryUsed + AlignMask) & ~AlignMask;
    Adapter->MemoryUsed = Offset;
    if ((ULONG64)Offset + Size > Adapter->MemoryLimit)
        return FALSE;

    Dma->Virtual = Adapter->Base + Offset;
    Dma->Physical.QuadPart = Adapter->BasePhysical + Offset;
    Adapter->MemoryUsed += Size;

    RtlZeroMemory(Dma->Virtual, Size);
    return TRUE;
}
