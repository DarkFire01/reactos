/*
 * PROJECT:     ReactOS Amazon ENA KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     I/O submission and completion descriptors
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdena.h"

static
BOOLEAN
EnaSqHasSpace(
    _In_ PENA_IO_SQ Sq,
    _In_ ULONG Needed)
{
    LONG Space;

    Space = (LONG)Sq->Depth - (USHORT)(Sq->Tail - Sq->NextToComp) - 1;
    if (Sq->Placement == ENA_ADMIN_PLACEMENT_POLICY_HOST)
        return Space >= (LONG)Needed;

    /* Rough on purpose, LLQ lines hold several descriptors */
    return Space > (LONG)(Needed / Sq->Llq.DescsPerEntry + 2);
}

static
VOID
EnaSqAdvance(
    _Inout_ PENA_IO_SQ Sq)
{
    Sq->Tail++;
    if ((Sq->Tail & (Sq->Depth - 1)) == 0)
        Sq->Phase ^= 1;
}

static
PUCHAR
EnaNextBounce(
    _Inout_ PENA_IO_SQ Sq)
{
    PUCHAR Buffer;

    Buffer = Sq->BounceArea + (Sq->BounceNextToUse & (Sq->BounceCount - 1)) * Sq->BounceSize;
    Sq->BounceNextToUse++;
    return Buffer;
}

/* Copies one finished LLQ line into device memory at the tail */
static
NTSTATUS
EnaFlushBounce(
    _Inout_ PENA_IO_SQ Sq,
    _In_ PUCHAR Buffer)
{
    PULONG64 Destination;
    PULONG64 Source = (PULONG64)Buffer;
    ULONG Index;

    if (Sq->Placement == ENA_ADMIN_PLACEMENT_POLICY_DEV && Sq->Llq.MaxBurstEntries != 0)
    {
        if (Sq->BurstLeft == 0)
            return STATUS_BUFFER_TOO_SMALL;

        Sq->BurstLeft--;
    }

    Destination = (PULONG64)(Sq->LlqBase + (Sq->Tail & (Sq->Depth - 1)) * Sq->Llq.EntrySize);
    KeMemoryBarrier();

    for (Index = 0; Index < Sq->Llq.EntrySize / sizeof(ULONG64); Index++)
        WRITE_REGISTER_ULONG64(&Destination[Index], Source[Index]);

    EnaSqAdvance(Sq);
    return STATUS_SUCCESS;
}

static
VOID
EnaStartBounceLine(
    _Inout_ PENA_IO_SQ Sq)
{
    Sq->Bounce = EnaNextBounce(Sq);
    RtlZeroMemory(Sq->Bounce, Sq->Llq.EntrySize);
}

static
NTSTATUS
EnaSqUpdateTail(
    _Inout_ PENA_IO_SQ Sq)
{
    NTSTATUS Status;

    if (Sq->Placement != ENA_ADMIN_PLACEMENT_POLICY_DEV)
    {
        EnaSqAdvance(Sq);
        return STATUS_SUCCESS;
    }

    if (Sq->DescsLeftInLine != 0)
        return STATUS_SUCCESS;

    Status = EnaFlushBounce(Sq, Sq->Bounce);
    if (!NT_SUCCESS(Status))
        return Status;

    EnaStartBounceLine(Sq);
    Sq->BounceIndex = 0;
    if (Sq->Llq.Stride == ENA_ADMIN_SINGLE_DESC_PER_ENTRY)
        Sq->DescsLeftInLine = 1;
    else
        Sq->DescsLeftInLine = Sq->Llq.EntrySize / Sq->DescSize;

    return STATUS_SUCCESS;
}

static
NTSTATUS
EnaCloseBounce(
    _Inout_ PENA_IO_SQ Sq)
{
    NTSTATUS Status;

    if (Sq->Placement == ENA_ADMIN_PLACEMENT_POLICY_HOST)
        return STATUS_SUCCESS;

    if (Sq->BounceIndex != 0)
    {
        Status = EnaFlushBounce(Sq, Sq->Bounce);
        if (!NT_SUCCESS(Status))
            return Status;

        EnaStartBounceLine(Sq);
    }

    Sq->BounceIndex = 0;
    Sq->DescsLeftInLine = Sq->Llq.DescsBeforeHeader;
    return STATUS_SUCCESS;
}

static
PVOID
EnaNextSqDesc(
    _Inout_ PENA_IO_SQ Sq)
{
    PUCHAR Desc;

    if (Sq->Placement != ENA_ADMIN_PLACEMENT_POLICY_DEV)
        return Sq->Ring + (Sq->Tail & (Sq->Depth - 1)) * Sq->DescSize;

    if (Sq->Bounce == NULL)
        return NULL;

    Desc = Sq->Bounce + Sq->BounceIndex * Sq->DescSize;
    Sq->BounceIndex++;
    Sq->DescsLeftInLine--;
    return Desc;
}

NTSTATUS
EnaAddRxBuffer(
    _Inout_ PENA_IO_SQ Sq,
    _In_ PHYSICAL_ADDRESS Address,
    _In_ USHORT Length,
    _In_ USHORT ReqId)
{
    PENA_RX_DESC Desc;

    if (!EnaSqHasSpace(Sq, 1))
        return STATUS_BUFFER_TOO_SMALL;

    Desc = EnaNextSqDesc(Sq);
    RtlZeroMemory(Desc, sizeof(*Desc));
    Desc->Length = Length;
    Desc->Ctrl = (Sq->Phase & ENA_ETH_IO_RX_DESC_PHASE_MASK) |
                 ENA_ETH_IO_RX_DESC_FIRST_MASK |
                 ENA_ETH_IO_RX_DESC_LAST_MASK |
                 ENA_ETH_IO_RX_DESC_COMP_REQ_MASK;
    Desc->ReqId = ReqId;
    Desc->AddressLow = Address.LowPart;
    Desc->AddressHigh = (USHORT)((Address.QuadPart & EnaDmaMask(Sq->DmaBits)) >> 32);
    return EnaSqUpdateTail(Sq);
}

/* Meta descriptor for an all zero meta block, the only one kdnet sends */
static
NTSTATUS
EnaWriteMetaDesc(
    _Inout_ PENA_IO_SQ Sq)
{
    PENA_TX_DESC Desc;

    Desc = EnaNextSqDesc(Sq);
    if (Desc == NULL)
        return STATUS_ACCESS_VIOLATION;

    RtlZeroMemory(Desc, sizeof(*Desc));
    Desc->LenCtrl = ENA_ETH_IO_TX_META_DESC_META_DESC_MASK |
                    ENA_ETH_IO_TX_META_DESC_EXT_VALID_MASK |
                    ENA_ETH_IO_TX_META_DESC_ETH_META_TYPE_MASK |
                    ENA_ETH_IO_TX_META_DESC_META_STORE_MASK |
                    ENA_ETH_IO_TX_META_DESC_FIRST_MASK |
                    ((ULONG)(Sq->Phase & 1) << ENA_ETH_IO_TX_META_DESC_PHASE_SHIFT);
    return EnaSqUpdateTail(Sq);
}

/**
 * @brief
 * Builds the descriptors for a single buffer frame.
 *
 * @param[in] Header
 * Start of the frame. On LLQ queues the first HeaderLength bytes are pushed inline.
 */
NTSTATUS
EnaPrepareTx(
    _Inout_ PENA_IO_SQ Sq,
    _In_opt_ PVOID Header,
    _In_ USHORT HeaderLength,
    _In_ PHYSICAL_ADDRESS Address,
    _In_ USHORT Length,
    _In_ USHORT ReqId)
{
    const ULONG Buffers = 1;
    PENA_TX_DESC Desc;
    BOOLEAN HaveMeta = FALSE;
    NTSTATUS Status;
    USHORT HeaderOffset;
    LONG Space;

    Space = (LONG)Sq->Depth - (USHORT)(Sq->Tail - Sq->NextToComp) - 1;
    if (!EnaSqHasSpace(Sq, Buffers + 1) || Space < (LONG)(Buffers + 1))
        return STATUS_NO_MEMORY;

    if (HeaderLength > Sq->MaxHeaderSize)
        return STATUS_INVALID_PARAMETER;

    if (Sq->Placement == ENA_ADMIN_PLACEMENT_POLICY_DEV && Header == NULL)
        return STATUS_INVALID_PARAMETER;

    if (Sq->Placement != ENA_ADMIN_PLACEMENT_POLICY_HOST)
    {
        HeaderOffset = (USHORT)(Sq->DescSize * Sq->Llq.DescsBeforeHeader);
        if (HeaderLength + HeaderOffset > Sq->Llq.EntrySize || Sq->Bounce == NULL)
            return STATUS_ACCESS_VIOLATION;

        RtlCopyMemory(Sq->Bounce + HeaderOffset, Header, HeaderLength);
    }

    /* With meta caching the zero block always matches the cached one */
    if (Sq->DisableMetaCaching)
    {
        Status = EnaWriteMetaDesc(Sq);
        if (!NT_SUCCESS(Status))
            return Status;

        HaveMeta = TRUE;
    }

    Desc = EnaNextSqDesc(Sq);
    if (Desc == NULL)
        return STATUS_ACCESS_VIOLATION;

    RtlZeroMemory(Desc, sizeof(*Desc));
    if (!HaveMeta)
        Desc->LenCtrl = ENA_ETH_IO_TX_DESC_FIRST_MASK;

    Desc->LenCtrl |= ((ULONG)(Sq->Phase & 1) << ENA_ETH_IO_TX_DESC_PHASE_SHIFT) |
                     ENA_ETH_IO_TX_DESC_COMP_REQ_MASK |
                     ((ULONG)(ReqId >> 10) << ENA_ETH_IO_TX_DESC_REQ_ID_HI_SHIFT) |
                     Length |
                     ENA_ETH_IO_TX_DESC_LAST_MASK;
    Desc->MetaCtrl = (ULONG)ReqId << ENA_ETH_IO_TX_DESC_REQ_ID_LO_SHIFT;
    Desc->AddressLow = Address.LowPart;
    Desc->AddressHighHeader = ((ULONG)HeaderLength << ENA_ETH_IO_TX_DESC_HEADER_LENGTH_SHIFT) |
                              (USHORT)((Address.QuadPart & EnaDmaMask(Sq->DmaBits)) >> 32);

    Status = EnaSqUpdateTail(Sq);
    if (!NT_SUCCESS(Status))
        return Status;

    return EnaCloseBounce(Sq);
}

VOID
EnaRingDoorbell(
    _Inout_ PENA_IO_SQ Sq)
{
    USHORT MaxBurst = Sq->Llq.MaxBurstEntries;

    WRITE_REGISTER_ULONG(Sq->Doorbell, Sq->Tail);
    if (Sq->Placement == ENA_ADMIN_PLACEMENT_POLICY_DEV && MaxBurst != 0)
        Sq->BurstLeft = MaxBurst;
}

static
PENA_RX_CDESC
EnaRxCdesc(
    _In_ PENA_IO_CQ Cq,
    _In_ USHORT Index)
{
    return (PENA_RX_CDESC)(Cq->Ring + (Index & (Cq->Depth - 1)) * Cq->EntrySize);
}

/**
 * @brief
 * Collects one received frame from the RX completion queue.
 *
 * @param[out] Count
 * Descriptors the frame used, zero when nothing complete is pending.
 */
NTSTATUS
EnaReceive(
    _Inout_ PENA_ADAPTER Adapter,
    _Out_ PUSHORT Count,
    _Out_ PUSHORT Length,
    _Out_ PUSHORT ReqId)
{
    const USHORT MaxBuffers = 1;
    PENA_IO_CQ Cq = &Adapter->Cq[ENA_RX_QID];
    PENA_IO_SQ Sq = &Adapter->Sq[ENA_RX_QID];
    volatile ENA_RX_CDESC *Cdesc;
    PENA_RX_CDESC First;
    USHORT Seen;
    USHORT Descs = 0;
    USHORT Start = 0;
    BOOLEAN Last = FALSE;
    ULONG Status;

    *Count = 0;
    *Length = 0;
    *ReqId = 0;

    Seen = Cq->RxDescCount;
    for (;;)
    {
        Cdesc = EnaRxCdesc(Cq, Cq->Head);
        Status = Cdesc->Status;
        if (((Status >> ENA_ETH_IO_RX_CDESC_PHASE_SHIFT) & 1) != Cq->Phase)
            break;

        KeMemoryBarrier();
        Status = Cdesc->Status;

        Cq->Head++;
        if ((Cq->Head & (Cq->Depth - 1)) == 0)
            Cq->Phase ^= 1;

        if ((Status & ENA_ETH_IO_RX_CDESC_FIRST_MASK) && Seen != 0)
            return STATUS_ACCESS_VIOLATION;

        if ((Status & ENA_ETH_IO_RX_CDESC_MBZ_MASK) &&
            (Adapter->Capabilities & (1UL << ENA_ADMIN_CDESC_MBZ)))
        {
            return STATUS_ACCESS_VIOLATION;
        }

        Seen++;
        if (Status & ENA_ETH_IO_RX_CDESC_LAST_MASK)
        {
            Last = TRUE;
            break;
        }
    }

    if (Last)
    {
        Descs = Seen;
        Start = Cq->RxDescStart;
        Cq->RxDescStart = Cq->Head & (Cq->Depth - 1);
        Cq->RxDescCount = 0;
    }
    else
    {
        Cq->RxDescCount = Seen;
    }

    if (Descs == 0)
        return STATUS_SUCCESS;

    if (Descs > MaxBuffers)
        return STATUS_BUFFER_TOO_SMALL;

    First = EnaRxCdesc(Cq, Start);
    *Length = First->Length;
    *ReqId = First->ReqId;
    if (*ReqId >= Cq->Depth)
        return STATUS_IO_DEVICE_ERROR;

    Sq->NextToComp += Descs;
    *Count = Descs;
    return STATUS_SUCCESS;
}
