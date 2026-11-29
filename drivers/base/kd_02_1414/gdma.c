/*
 * PROJECT:     ReactOS Microsoft Azure Network Adapter KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     GDMA registers, doorbells and queue rings
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdmana.h"

/* Bits of the second WQE header dword */
#define GDMA_WQE_SGE_COUNT_MASK     0xFF
#define GDMA_WQE_OOB_DIV4_SHIFT     8
#define GDMA_WQE_OOB_DIV4_MASK      7
#define GDMA_WQE_HEADER_SIZE        8
#define GDMA_WQE_SGE_SIZE           sizeof(GDMA_SGE)
#define GDMA_WQE_SMALL_OOB          8
#define GDMA_WQE_LARGE_OOB          24

/* FUNCTIONS ******************************************************************/

static
ULONG64
ManaRead64(
    _In_ PUCHAR Base,
    _In_ ULONG Offset)
{
    return READ_REGISTER_ULONG64((PULONG64)(Base + Offset));
}

static
ULONG
ManaRead32(
    _In_ PUCHAR Base,
    _In_ ULONG Offset)
{
    return READ_REGISTER_ULONG((PULONG)(Base + Offset));
}

static
ULONG
ManaReadLimit(
    _In_ PMANA_GDMA Gdma,
    _In_ ULONG Offset)
{
    return ManaRead32(Gdma->Capabilities, Offset) & MANA_CAP_LIMIT_MASK;
}

/**
 * @brief Locates every register zone the GDMA register file describes.
 */
NTSTATUS
ManaInitializeRegisters(
    _Inout_ PMANA_GDMA Gdma)
{
    PUCHAR Base = Gdma->Registers;
    ULONG Version;

    Version = ManaRead32(Base, MANA_REG_VERSION);
    Gdma->VersionMicro = (USHORT)Version;
    Version = ManaRead32(Base, MANA_REG_VERSION);
    Gdma->VersionMinor = (UCHAR)(Version >> 16);
    Version = ManaRead32(Base, MANA_REG_VERSION);
    Gdma->VersionMajor = Version >> 24;

    Gdma->Capabilities = Base + ManaRead64(Base, MANA_REG_CAP_OFFSET);
    Gdma->CapabilitiesSize = (USHORT)ManaRead32(Base, MANA_REG_CAP_SIZE);
    Gdma->StatusRegs = Base + ManaRead64(Base, MANA_REG_STATUS_OFFSET);
    Gdma->ControlRegs = Base + ManaRead64(Base, MANA_REG_CONTROL_OFFSET);

    Gdma->MaxSq = ManaReadLimit(Gdma, MANA_CAP_MAX_SQ);
    Gdma->MaxRq = ManaReadLimit(Gdma, MANA_CAP_MAX_RQ);
    Gdma->MaxCq = ManaReadLimit(Gdma, MANA_CAP_MAX_CQ);
    Gdma->MaxEq = ManaReadLimit(Gdma, MANA_CAP_MAX_EQ);
    Gdma->MaxCqMod = ManaReadLimit(Gdma, MANA_CAP_MAX_CQ_MOD);
    Gdma->NumVfs = ManaReadLimit(Gdma, MANA_CAP_NUM_VFS);
    Gdma->MaxDbPages = ManaReadLimit(Gdma, MANA_CAP_MAX_DB_PAGES);
    Gdma->MaxModCq = ManaReadLimit(Gdma, MANA_CAP_MAX_MOD_CQ);
    Gdma->NumPfs = (UCHAR)ManaRead32(Gdma->Capabilities, MANA_CAP_NUM_PFS);
    Gdma->MaxMsix = (USHORT)ManaRead32(Gdma->Capabilities, MANA_CAP_MAX_MSIX);

    /* The sizes read here only feed the register dump */
    ManaRead32(Base, MANA_REG_SQ_CTX_SIZE);
    Gdma->SqContexts = Base + ManaRead64(Base, MANA_REG_SQ_CTX_OFFSET);
    ManaRead32(Base, MANA_REG_RQ_CTX_SIZE);
    Gdma->RqContexts = Base + ManaRead64(Base, MANA_REG_RQ_CTX_OFFSET);
    ManaRead32(Base, MANA_REG_CQ_CTX_SIZE);
    Gdma->CqContexts = Base + ManaRead64(Base, MANA_REG_CQ_CTX_OFFSET);
    ManaRead32(Base, MANA_REG_EQ_CTX_SIZE);
    Gdma->EqContexts = Base + ManaRead64(Base, MANA_REG_EQ_CTX_OFFSET);
    Gdma->DoorbellPageSize = (USHORT)ManaRead32(Base, GDMA_PF_REG_DB_PAGE_SIZE);
    Gdma->Doorbells = Base + ManaRead64(Base, GDMA_PF_REG_DB_PAGE_OFF);
    ManaRead32(Base, MANA_REG_CQ_MOD_SIZE);
    Gdma->CqModContexts = Base + ManaRead64(Base, MANA_REG_CQ_MOD_OFFSET);
    ManaRead32(Base, MANA_REG_SCHED_SIZE);
    Gdma->Scheduler = Base + ManaRead64(Base, MANA_REG_SCHED_OFFSET);
    ManaRead32(Base, MANA_REG_DEBUG_SIZE);
    Gdma->Debug = Base + ManaRead64(Base, MANA_REG_DEBUG_OFFSET);
    ManaRead32(Base, MANA_REG_SRIOV_SIZE);
    Gdma->Sriov = Base + ManaRead64(Base, GDMA_SRIOV_REG_CFG_BASE_OFF);

    Gdma->ShmemSize = ManaRead32(Gdma->Sriov, MANA_SRIOV_SHM_SIZE);
    Gdma->Shmem = Gdma->Sriov + ManaRead64(Gdma->Sriov, GDMA_PF_REG_SHM_OFF);
    Gdma->MacZone = Base + ManaRead64(Base, MANA_REG_MAC_OFFSET);

    MANA_TRACE("GDMA %u.%u.%u doorbells %p shmem %p\r\n",
               Gdma->VersionMajor, Gdma->VersionMinor, Gdma->VersionMicro,
               Gdma->Doorbells, Gdma->Shmem);
    return STATUS_SUCCESS;
}

/**
 * @brief Tells the device how far software got on one queue.
 *
 * @param[in] Extra
 * Number of new receive WQEs for a receive queue, the arm bit for an event
 * or completion queue, unused for a send queue.
 */
VOID
ManaRingDoorbell(
    _In_ PMANA_QUEUE Queue,
    _In_ ULONG Tail,
    _In_ UCHAR Extra)
{
    PMANA_GDMA Gdma = Queue->Gdma;
    ULONG64 Value;
    ULONG Offset;

    Value = (ULONG64)Queue->Id | ((ULONG64)Tail << 32);
    switch (Queue->Type)
    {
        case GDMA_SQ:
            Offset = DOORBELL_OFFSET_SQ;
            break;

        case GDMA_RQ:
            Offset = DOORBELL_OFFSET_RQ;
            Value = (Value & ~0xFF000000ULL) | ((ULONG64)Extra << 24);
            break;

        case GDMA_CQ:
            Offset = DOORBELL_OFFSET_CQ;
            Value = (Value & ~(1ULL << 63)) | ((ULONG64)Extra << 63);
            break;

        case GDMA_EQ:
            Offset = DOORBELL_OFFSET_EQ;
            Value = (Value & ~(1ULL << 63)) | ((ULONG64)Extra << 63);
            break;

        default:
            MANA_TRACE("Doorbell for queue type %u\r\n", Queue->Type);
            return;
    }

    KeMemoryBarrier();
    WRITE_REGISTER_ULONG64((PULONG64)(Gdma->Doorbells +
                                      (ULONG)(Gdma->DoorbellPageSize * Queue->DoorbellId) +
                                      Offset),
                           Value);
}

/**
 * @brief Takes one entry off a completion queue.
 *
 * @return 1 when an entry was copied, 0 when the queue is empty and -1 when
 * the owner bits make no sense.
 */
LONG
ManaReadCqe(
    _Inout_ PMANA_QUEUE Cq,
    _Out_ PMANA_COMPLETION Completion)
{
    volatile GDMA_CQE *Cqe;
    ULONG Entries;
    ULONG Lap;
    ULONG Info;
    ULONG Owner;

    Entries = Cq->RingSize / GDMA_CQE_SIZE;
    Lap = Cq->Head / Entries;
    Cqe = (volatile GDMA_CQE *)(Cq->Ring + (Cq->Head % Entries) * GDMA_CQE_SIZE);

    Info = Cqe->Info;
    Owner = Info >> 29;

    /* Still the value from the last lap, nothing new */
    if (Owner == ((Lap - 1) & GDMA_CQE_OWNER_MASK))
        return 0;

    if (Owner != (Lap & GDMA_CQE_OWNER_MASK))
    {
        MANA_TRACE("CQ %u entry %u has owner %u, expected %u\r\n",
                   Cq->Id, Cq->Head, Owner, Lap & GDMA_CQE_OWNER_MASK);
        return -1;
    }

    Completion->WqNumber = Info & 0xFFFFFF;
    Completion->IsSq = (Info >> 24) & 1;
    RtlCopyMemory(Completion->Data, (PVOID)Cqe->Data, sizeof(Completion->Data));

    Cq->Head++;
    KeMemoryBarrier();
    ManaRingDoorbell(Cq, Cq->Head % (Entries << GDMA_CQE_OWNER_BITS), 0);
    return 1;
}

/**
 * @brief Waits for completions on a completion queue.
 *
 * @param[in] StopWhenEmpty
 * Return as soon as the queue reads empty instead of waiting.
 *
 * @return Number of completions read, or -1 when the queue is not a CQ.
 */
LONG
ManaPollCq(
    _In_ PMANA_QUEUE Cq,
    _Out_writes_(Count) PMANA_COMPLETION Completions,
    _In_ LONG Count,
    _In_ BOOLEAN StopWhenEmpty)
{
    ULONG Waited = 0;
    LONG Found = 0;
    LONG Read;

    if (Cq->Type != GDMA_CQ)
    {
        MANA_TRACE("Queue type %u is no CQ\r\n", Cq->Type);
        return -1;
    }

    while (Found < Count)
    {
        Read = ManaReadCqe(Cq, &Completions[Found]);
        if (Read < 0)
        {
            MANA_TRACE("CQ %u is broken\r\n", Cq->Id);
            break;
        }

        if (StopWhenEmpty && Read == 0)
            break;

        Found += Read;
        if (Waited > MANA_CQ_TIMEOUT_US)
        {
            MANA_TRACE("CQ %u timed out\r\n", Cq->Id);
            break;
        }

        KeStallExecutionProcessor(MANA_CQ_POLL_US);
        Waited += MANA_CQ_POLL_US;
    }

    return Found;
}

/**
 * @brief Copies a byte range into a ring, wrapping at its end.
 */
static
VOID
ManaCopyToRing(
    _In_ PMANA_QUEUE Wq,
    _In_ PUCHAR Destination,
    _In_reads_bytes_(Length) const UCHAR *Source,
    _In_ ULONG Length)
{
    ULONG Room;

    Room = (ULONG)(Wq->Ring + Wq->RingSize - Destination);
    if (Room < Length)
    {
        RtlCopyMemory(Destination, Source, Room);
        Source += Room;
        Length -= Room;
        Destination = Wq->Ring;
    }

    RtlCopyMemory(Destination, Source, Length);
}

/**
 * @brief Writes one WQE at the head of a send or receive queue.
 */
static
NTSTATUS
ManaWriteWqe(
    _Inout_ PMANA_QUEUE Wq,
    _Inout_ PMANA_WORK_REQUEST Request)
{
    GDMA_SGE Placeholder;
    PGDMA_SGE Sgl;
    ULONG SgeCount;
    ULONG OobSize;
    ULONG WqeSize;
    ULONG MaxSize;
    ULONG Header[2];
    PUCHAR Wqe;
    PUCHAR SglStart;

    if (Wq->Type != GDMA_SQ && Wq->Type != GDMA_RQ)
    {
        MANA_TRACE("Queue type %u takes no WQEs\r\n", Wq->Type);
        return STATUS_INVALID_PARAMETER;
    }

    MaxSize = (Wq->Type == GDMA_RQ) ? GDMA_MAX_RQE_SIZE : GDMA_MAX_SQE_SIZE;
    OobSize = (Request->InlineOobSize > GDMA_WQE_SMALL_OOB) ? GDMA_WQE_LARGE_OOB : GDMA_WQE_SMALL_OOB;

    /* A WQE needs at least one SGE, the hardware gets a placeholder */
    SgeCount = Request->SgeCount;
    Sgl = Request->Sgl;
    if (SgeCount == 0)
    {
        Placeholder.Address = 1;
        Placeholder.MemKey = 0;
        Placeholder.Size = 0;
        Sgl = &Placeholder;
        SgeCount = 1;
    }

    WqeSize = (ULONG)ALIGN_UP_BY(GDMA_WQE_HEADER_SIZE + OobSize + GDMA_WQE_SGE_SIZE * SgeCount,
                                 GDMA_WQE_BU_SIZE);
    if (WqeSize > MaxSize ||
        WqeSize > Wq->RingSize + GDMA_WQE_BU_SIZE * (Wq->Tail - Wq->Head))
    {
        MANA_TRACE("WQE of %u bytes does not fit in queue %u\r\n", WqeSize, Wq->Id);
        return STATUS_INVALID_PARAMETER;
    }

    Wqe = Wq->Ring + (GDMA_WQE_BU_SIZE * Wq->Head) % Wq->RingSize;

    Header[0] = 0;
    Header[1] = (SgeCount & GDMA_WQE_SGE_COUNT_MASK) |
                (((OobSize >> 2) & GDMA_WQE_OOB_DIV4_MASK) << GDMA_WQE_OOB_DIV4_SHIFT);
    RtlCopyMemory(Wqe, Header, sizeof(Header));
    KeMemoryBarrier();

    RtlZeroMemory(Wqe + GDMA_WQE_HEADER_SIZE, OobSize);
    if (Request->InlineOob != NULL && Request->InlineOobSize != 0)
        RtlCopyMemory(Wqe + GDMA_WQE_HEADER_SIZE, Request->InlineOob, Request->InlineOobSize);

    KeMemoryBarrier();
    SglStart = Wqe + GDMA_WQE_HEADER_SIZE + OobSize;
    if (SglStart >= Wq->Ring + Wq->RingSize)
        SglStart -= Wq->RingSize;

    ManaCopyToRing(Wq, SglStart, (const UCHAR *)Sgl, GDMA_WQE_SGE_SIZE * SgeCount);

    Wq->Head += WqeSize / GDMA_WQE_BU_SIZE;
    Request->WqeUnits = WqeSize / GDMA_WQE_BU_SIZE;
    return STATUS_SUCCESS;
}

NTSTATUS
ManaPostWork(
    _Inout_ PMANA_QUEUE Wq,
    _Inout_ PMANA_WORK_REQUEST Request)
{
    NTSTATUS Status;

    Status = ManaWriteWqe(Wq, Request);
    if (!NT_SUCCESS(Status))
    {
        MANA_TRACE("Posting to queue %u failed 0x%X\r\n", Wq->Id, Status);
        return Status;
    }

    ManaRingDoorbell(Wq, GDMA_WQE_BU_SIZE * Wq->Head, 1);
    return STATUS_SUCCESS;
}
