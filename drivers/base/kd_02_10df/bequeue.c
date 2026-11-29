/*
 * PROJECT:     ReactOS Emulex OneConnect KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Event, receive and transmit queues
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdemulex.h"

#define BE_INVALID_QUEUE_ID     0xFFFF

/* EVENT QUEUE ****************************************************************/

NTSTATUS
NTAPI
BeEqInit(
    _Inout_ PBE_EQ Eq,
    _In_ PBE_ADAPTER Adapter)
{
    NTSTATUS Status;

    Eq->Adapter = Adapter;
    Eq->Id = BE_INVALID_QUEUE_ID;

    Status = BeCreateEq(Adapter, Eq->Ring, BE_EQ_RING_SIZE, &Eq->Id);
    if (!NT_SUCCESS(Status))
        RtlZeroMemory(Eq, sizeof(*Eq));

    return Status;
}

VOID
NTAPI
BeEqDestroy(
    _In_ PBE_EQ Eq)
{
    if (Eq->Adapter != NULL && Eq->Id != BE_INVALID_QUEUE_ID)
        BeDestroyQueue(Eq->Adapter, BE_SUBSYS_COMMON, BE_OP_COMMON_EQ_DESTROY, Eq->Id);
}

/* RECEIVE QUEUE **************************************************************/

/**
 * @brief Takes the next receive completion if the hardware has written one.
 *
 * @param[out] Slot
 * Buffer slot the completion belongs to.
 */
static
BOOLEAN
BeRqTakeCompletion(
    _Inout_ PBE_RQ Rq,
    _Out_ PULONG Slot,
    _Out_ PBE_CQ_ENTRY Entry)
{
    PBE_CQ_ENTRY Cqe;

    Cqe = &Rq->CqRing[Rq->Consumed % (BE_RX_CQ_RING_SIZE / sizeof(*Cqe))];
    if (!(Cqe->Dword[BE_RX_CQE_VALID_DWORD] & BE_CQE_VALID))
        return FALSE;

    Cqe->Dword[BE_RX_CQE_VALID_DWORD] &= ~BE_CQE_VALID;
    *Entry = *Cqe;

    WRITE_REGISTER_ULONG(Rq->CqDoorbell, (Rq->CqId & BE_DB_CQ_ID_MASK) | BE_DB_CQ_POPPED_ONE);
    *Slot = Rq->Consumed % Rq->Count;
    Rq->Consumed++;
    return TRUE;
}

NTSTATUS
NTAPI
BeRqPost(
    _Inout_ PBE_RQ Rq)
{
    PBE_RX_ENTRY Entry;
    PUCHAR Buffer;
    ULONG64 Address;
    ULONG Slot;

    if (Rq->Posted + 1 >= Rq->Count + Rq->Consumed)
        return STATUS_IO_TIMEOUT;

    Slot = Rq->Posted % Rq->Count;
    Entry = &Rq->Ring[Rq->Posted % (BE_RX_RING_SIZE / sizeof(*Entry))];
    Buffer = Rq->Buffers + (Slot * BE_BUFFER_SIZE);

    Rq->Lengths[Slot] = 0;
    RtlZeroMemory(Buffer, BE_BUFFER_SIZE);
    RtlZeroMemory(Entry, sizeof(*Entry));

    Address = KdGetPhysicalAddress(Buffer).QuadPart;
    Entry->AddressHigh = (ULONG)(Address >> 32);
    Entry->AddressLow = (ULONG)Address;

    WRITE_REGISTER_ULONG(Rq->RqDoorbell, (Rq->RqId & BE_DB_RQ_ID_MASK) | BE_DB_RQ_POSTED_ONE);
    Rq->Posted++;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
BeRqReceive(
    _Inout_ PBE_RQ Rq,
    _Out_ PULONG Handle,
    _Out_ PVOID *Packet,
    _Out_ PULONG Length)
{
    BE_CQ_ENTRY Entry;
    ULONG Slot;

    RtlZeroMemory(&Entry, sizeof(Entry));
    if (!BeRqTakeCompletion(Rq, &Slot, &Entry))
        return STATUS_IO_TIMEOUT;

    Rq->Lengths[Slot] = BE_RX_CQE_LENGTH(&Entry);
    *Packet = Rq->Buffers + (Slot * BE_BUFFER_SIZE);
    *Length = Rq->Lengths[Slot];

    /* Slot 0 of the shared buffer area is the transmit buffer */
    *Handle = (Slot + 1) & BE_HANDLE_INDEX_MASK;
    return STATUS_SUCCESS;
}

VOID
NTAPI
BeRqDestroy(
    _In_ PBE_RQ Rq)
{
    BE_CQ_ENTRY Entry;
    ULONG Slot;

    if (Rq->Adapter == NULL)
        return;

    if (Rq->RqId != BE_INVALID_QUEUE_ID)
    {
        BeDestroyQueue(Rq->Adapter, BE_SUBSYS_ETH, BE_OP_ETH_RX_DESTROY, Rq->RqId);

        /* Drain the flush completions the destroy produces */
        RtlZeroMemory(&Entry, sizeof(Entry));
        while (BeRqTakeCompletion(Rq, &Slot, &Entry) &&
               (Entry.Dword[1] & BE_RX_CQE_FLUSH_MASK) != 0)
        {
            NOTHING;
        }
    }

    if (Rq->CqId != BE_INVALID_QUEUE_ID)
        BeDestroyQueue(Rq->Adapter, BE_SUBSYS_COMMON, BE_OP_COMMON_CQ_DESTROY, Rq->CqId);
}

NTSTATUS
NTAPI
BeRqInit(
    _Inout_ PBE_RQ Rq,
    _In_ PBE_ADAPTER Adapter,
    _In_ USHORT InterfaceId)
{
    NTSTATUS Status;
    ULONG Index;

    Rq->Adapter = Adapter;
    Rq->CqDoorbell = (PULONG)(Adapter->Doorbells + BE_DB_CQ);
    Rq->RqDoorbell = (PULONG)(Adapter->Doorbells + BE_DB_RQ);
    Rq->CqId = BE_INVALID_QUEUE_ID;
    Rq->RqId = BE_INVALID_QUEUE_ID;

    Status = BeCreateCq(Adapter, Rq->CqRing, BE_RX_CQ_RING_SIZE, &Rq->CqId);
    if (NT_SUCCESS(Status))
        Status = BeCreateRq(Adapter, InterfaceId, Rq->CqId, Rq->Ring, BE_RX_RING_SIZE, &Rq->RqId);

    /* One slot always stays empty so a full ring can be told from an empty one */
    for (Index = 0; NT_SUCCESS(Status) && Index + 1 < Rq->Count; Index++)
        Status = BeRqPost(Rq);

    if (!NT_SUCCESS(Status))
    {
        BeRqDestroy(Rq);
        RtlZeroMemory(Rq, sizeof(*Rq));
    }

    return Status;
}

/* TRANSMIT QUEUE *************************************************************/

NTSTATUS
NTAPI
BeSqAcquire(
    _Inout_ PBE_SQ Sq,
    _Out_ PULONG Handle)
{
    /* The single transmit buffer is still in flight */
    if (Sq->Tail < Sq->Head)
        return STATUS_IO_TIMEOUT;

    Sq->Lengths[0] = 0;
    RtlZeroMemory(Sq->Buffer, BE_BUFFER_SIZE);
    *Handle = TRANSMIT_HANDLE;
    return STATUS_SUCCESS;
}

/**
 * @brief Sends the transmit buffer and polls for its completion.
 *
 * Each frame is a header WRB followed by one fragment WRB.
 */
NTSTATUS
NTAPI
BeSqTransmit(
    _Inout_ PBE_SQ Sq,
    _In_ ULONG Length,
    _In_ ULONG Timeout)
{
    PBE_CQ_ENTRY Cqe;
    UCHAR Index;

    if (Length > BE_MAX_TX_LENGTH)
        return STATUS_INVALID_PARAMETER;

    Sq->Lengths[0] = Length;
    Index = (UCHAR)Sq->Head;
    Sq->Ring[(UCHAR)(Index + 1)].Fragment.Length = (USHORT)Length;
    Sq->Ring[Index].Header.Length = (USHORT)Length;

    WRITE_REGISTER_ULONG(Sq->TxDoorbell, (Sq->SqId & BE_DB_TX_ID_MASK) | BE_DB_TX_POSTED_TWO);
    Sq->Head += 2;

    if (Timeout == MAXULONG)
        return STATUS_IO_TIMEOUT;

    Cqe = &Sq->CqRing[(UCHAR)(Sq->Tail / 2)];
    while (!(Cqe->Dword[BE_TX_CQE_VALID_DWORD] & BE_CQE_VALID))
    {
        KeStallExecutionProcessor(1);
        if (Timeout == 0)
            return STATUS_IO_TIMEOUT;
        Timeout--;
    }

    Cqe->Dword[BE_TX_CQE_VALID_DWORD] &= ~BE_CQE_VALID;
    WRITE_REGISTER_ULONG(Sq->CqDoorbell, (Sq->CqId & BE_DB_CQ_ID_MASK) | BE_DB_CQ_POPPED_ONE);
    Sq->Tail += 2;
    return STATUS_SUCCESS;
}

VOID
NTAPI
BeSqDestroy(
    _In_ PBE_SQ Sq)
{
    if (Sq->Adapter == NULL)
        return;

    if (Sq->SqId != BE_INVALID_QUEUE_ID)
        BeDestroyQueue(Sq->Adapter, BE_SUBSYS_ETH, BE_OP_ETH_TX_DESTROY, Sq->SqId);

    if (Sq->CqId != BE_INVALID_QUEUE_ID)
        BeDestroyQueue(Sq->Adapter, BE_SUBSYS_COMMON, BE_OP_COMMON_CQ_DESTROY, Sq->CqId);
}

NTSTATUS
NTAPI
BeSqInit(
    _Inout_ PBE_SQ Sq,
    _In_ PBE_ADAPTER Adapter,
    _In_ USHORT InterfaceId)
{
    PHYSICAL_ADDRESS Buffer;
    ULONG DoorbellOffset = 0;
    NTSTATUS Status;
    ULONG Index;

    Sq->Adapter = Adapter;
    Sq->CqId = BE_INVALID_QUEUE_ID;
    Sq->SqId = BE_INVALID_QUEUE_ID;

    Status = BeCreateCq(Adapter, Sq->CqRing, BE_TX_CQ_RING_SIZE, &Sq->CqId);
    if (NT_SUCCESS(Status))
    {
        Status = BeCreateSq(Adapter, InterfaceId, Sq->CqId, Sq->Ring, BE_TX_RING_SIZE,
                            &Sq->SqId, &Sq->RingId, &DoorbellOffset);
    }

    if (!NT_SUCCESS(Status))
    {
        BeSqDestroy(Sq);
        RtlZeroMemory(Sq, sizeof(*Sq));
        return Status;
    }

    Sq->CqDoorbell = (PULONG)(Adapter->Doorbells + BE_DB_CQ);
    Sq->TxDoorbell = (PULONG)(Adapter->Doorbells + DoorbellOffset);

    /* Every header and fragment pair points at the one transmit buffer */
    Buffer = KdGetPhysicalAddress(Sq->Buffer);
    for (Index = 0; Index < BE_TX_RING_SIZE / sizeof(*Sq->Ring); Index += 2)
    {
        Sq->Ring[Index + 1].Fragment.AddressHigh = (ULONG)Buffer.HighPart;
        Sq->Ring[Index + 1].Fragment.AddressLow = Buffer.LowPart;
        Sq->Ring[Index].Header.Control = (Sq->Ring[Index].Header.Control & ~BE_TXHDR_NUM_WRB_MASK) |
                                         BE_TXHDR_COMPLETE | BE_TXHDR_CRC | BE_TXHDR_NUM_WRB(2);
    }

    return Status;
}
