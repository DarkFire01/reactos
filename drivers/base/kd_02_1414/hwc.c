/*
 * PROJECT:     ReactOS Microsoft Azure Network Adapter KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Hardware channel to the host and its shared memory bootstrap
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdmana.h"

#define SMC_PAGE_FRAME_BYTES    6
#define SMC_PAGE_FRAME_MASK     0xFFFFFFFFFFFFULL
#define SMC_FRAME_HIGH_SHIFT    60
#define SMC_FRAME_HIGH_BITS     4

#define MANA_HWC_EQ_LOG_ENTRIES 8
#define MANA_HWC_CQ_LOG_ENTRIES 6

/* FUNCTIONS ******************************************************************/

static
PULONG
ManaSmcHeader(
    _In_ PMANA_GDMA Gdma)
{
    return (PULONG)(Gdma->Shmem + SMC_LAST_DWORD * sizeof(ULONG));
}

static
BOOLEAN
ManaSmcIsResponse(
    _In_ ULONG Header,
    _In_ ULONG Type)
{
    return SMC_HDR_TYPE(Header) == Type &&
           SMC_HDR_VERSION(Header) == 0 &&
           SMC_HDR_IS_RESPONSE(Header) == 1;
}

/**
 * @brief Waits until the PF hands the shared memory window back.
 *
 * @param[in] AllowReset
 * Also stop when the window reads as all ones, which a VF reset leaves.
 *
 * @param[out] Header
 * Receives the last dword of the window.
 */
static
NTSTATUS
ManaSmcWait(
    _In_ PMANA_GDMA Gdma,
    _In_ BOOLEAN AllowReset,
    _Out_opt_ PULONG Header)
{
    LONG Budget = SMC_TIMEOUT_US;
    ULONG Value;

    Value = READ_REGISTER_ULONG(ManaSmcHeader(Gdma));
    while (Value & (1UL << SMC_OWNER_BIT))
    {
        if (AllowReset && Value == SHMEM_VF_RESET_STATE)
        {
            MANA_TRACE("Shared memory reads as reset\r\n");
            break;
        }

        if (Budget <= 0)
        {
            MANA_TRACE("Timed out waiting for the shared memory window\r\n");
            return STATUS_IO_TIMEOUT;
        }

        KeStallExecutionProcessor(SMC_POLL_US);
        Budget -= SMC_POLL_US;
        Value = READ_REGISTER_ULONG(ManaSmcHeader(Gdma));
    }

    if (Header != NULL)
        *Header = Value;

    return STATUS_SUCCESS;
}

static
VOID
ManaSetupHwcQueue(
    _In_ PMANA_GDMA Gdma,
    _Out_ PMANA_QUEUE Queue,
    _In_ ULONG Type,
    _In_ PUCHAR Ring)
{
    RtlZeroMemory(Queue, sizeof(*Queue));
    RtlZeroMemory(Ring, MANA_HWC_QUEUE_SIZE);

    Queue->Type = Type;
    Queue->Ring = Ring;
    Queue->RingPa = KdGetPhysicalAddress(Ring).QuadPart;
    Queue->RingSize = MANA_HWC_QUEUE_SIZE;
    Queue->Gdma = Gdma;

    if (Type == GDMA_EQ)
        Queue->LogEntries = MANA_HWC_EQ_LOG_ENTRIES;
    else if (Type == GDMA_CQ)
        Queue->LogEntries = MANA_HWC_CQ_LOG_ENTRIES;

    /* Event and completion queues start one lap in so the owner bits line up */
    if (Type == GDMA_EQ || Type == GDMA_CQ)
        Queue->Head = 1UL << Queue->LogEntries;
}

/**
 * @brief Packs the ring addresses into the establish message.
 *
 * Each ring gives the low 48 bits of its page frame, the top four bits of
 * every address are gathered in one word after them.
 */
static
VOID
ManaBuildEstablish(
    _In_ PMANA_HWC Hwc,
    _Out_ SMC_ESTABLISH_MSG *Message)
{
    ULONG64 Rings[4];
    ULONG64 Frame;
    ULONG Index;

    Rings[0] = Hwc->Eq.RingPa;
    Rings[1] = Hwc->Cq.RingPa;
    Rings[2] = Hwc->Rq.RingPa;
    Rings[3] = Hwc->Sq.RingPa;

    RtlZeroMemory(Message, sizeof(*Message));
    for (Index = 0; Index < RTL_NUMBER_OF(Rings); Index++)
    {
        Frame = (Rings[Index] >> PAGE_SHIFT) & SMC_PAGE_FRAME_MASK;
        RtlCopyMemory(&Message->Frames[Index * SMC_PAGE_FRAME_BYTES], &Frame, SMC_PAGE_FRAME_BYTES);
        Message->FramesHigh |= (USHORT)((Rings[Index] >> SMC_FRAME_HIGH_SHIFT) <<
                                        (Index * SMC_FRAME_HIGH_BITS));
    }

    Message->EqMsixIndex = 0;
    Message->Header = SMC_MSG_TYPE_ESTABLISH_HWC;
}

static
NTSTATUS
ManaWaitEqe(
    _In_ volatile GDMA_EQE *Eqe,
    _In_ UCHAR Type)
{
    ULONG Waited;

    for (Waited = 0; Waited <= GDMA_EQE_TIMEOUT_US; Waited += GDMA_EQE_POLL_US)
    {
        if ((UCHAR)Eqe->Info == Type)
            return STATUS_SUCCESS;

        KeStallExecutionProcessor(GDMA_EQE_POLL_US);
    }

    MANA_TRACE("EQE type %u while waiting for %u\r\n", (UCHAR)Eqe->Info, Type);
    return STATUS_IO_TIMEOUT;
}

/**
 * @brief Collects the queue ids and keys the host posts once the channel is up.
 */
static
NTSTATUS
ManaReadHwcInitData(
    _Inout_ PMANA_HWC Hwc)
{
    PMANA_QUEUE Queues[4] = { &Hwc->Eq, &Hwc->Cq, &Hwc->Rq, &Hwc->Sq };
    volatile GDMA_EQE *Ring = (volatile GDMA_EQE *)Hwc->Eq.Ring;
    NTSTATUS Status;
    ULONG Entries;
    ULONG Index;
    ULONG Count;
    ULONG Queue;
    ULONG Value;
    ULONG Data;

    Entries = Hwc->Eq.RingSize / GDMA_EQE_SIZE;
    Index = Hwc->Eq.Head;
    if (Index >= Entries)
        Index -= Entries;

    Status = ManaWaitEqe(&Ring[Index], GDMA_EQE_HWC_INIT_EQ_ID_DB);
    if (!NT_SUCCESS(Status))
        return Status;

    Data = Ring[Index].Details[0];
    Hwc->Eq.Id = (USHORT)Data;
    for (Queue = 0; Queue < RTL_NUMBER_OF(Queues); Queue++)
        Queues[Queue]->DoorbellId = Data >> 16;

    for (Count = 0; Count < HWC_INIT_DATA_COUNT; Count++)
    {
        Index++;
        if (Index >= Entries)
            Index -= Entries;

        Status = ManaWaitEqe(&Ring[Index], GDMA_EQE_HWC_INIT_DATA);
        if (!NT_SUCCESS(Status))
            return Status;

        Data = Ring[Index].Details[0];
        Value = Data & 0xFFFFFF;
        switch (Data >> 24)
        {
            case HWC_INIT_DATA_CQID:
                Hwc->Cq.Id = Value;
                break;

            case HWC_INIT_DATA_RQID:
                Hwc->Rq.Id = Value;
                break;

            case HWC_INIT_DATA_SQID:
                Hwc->Sq.Id = Value;
                break;

            case HWC_INIT_DATA_QUEUE_DEPTH:
            case HWC_INIT_DATA_MAX_REQUEST:
            case HWC_INIT_DATA_MAX_RESPONSE:
            case HWC_INIT_DATA_MAX_NUM_CQS:
                MANA_TRACE("HWC init data %u = %u\r\n", Data >> 24, Value);
                break;

            case HWC_INIT_DATA_PDID:
                for (Queue = 0; Queue < RTL_NUMBER_OF(Queues); Queue++)
                    Queues[Queue]->Pdid = Value;
                break;

            case HWC_INIT_DATA_GPA_MKEY:
                for (Queue = 0; Queue < RTL_NUMBER_OF(Queues); Queue++)
                    Queues[Queue]->MemKey = Value;
                break;

            case HWC_INIT_DATA_PF_DEST_RQ_ID:
                Hwc->DestRqId = Value;
                break;

            case HWC_INIT_DATA_PF_DEST_CQ_ID:
                Hwc->DestCqId = Value;
                break;

            default:
                MANA_TRACE("Unknown HWC init data type %u\r\n", Data >> 24);
                return STATUS_UNSUCCESSFUL;
        }
    }

    Index++;
    if (Index >= Entries)
        Index -= Entries;

    Status = ManaWaitEqe(&Ring[Index], GDMA_EQE_HWC_INIT_DONE);
    if (!NT_SUCCESS(Status))
        return Status;

    Index++;
    if (Index >= Entries)
        Index -= Entries;

    Hwc->Eq.Head = Index;
    ManaRingDoorbell(&Hwc->Eq, Index % (Entries << GDMA_CQE_OWNER_BITS), 0);
    return STATUS_SUCCESS;
}

/**
 * @brief Gives the host one empty response buffer.
 */
static
NTSTATUS
ManaHwcPostReceive(
    _Inout_ PMANA_HWC Hwc)
{
    MANA_WORK_REQUEST Request;
    GDMA_SGE Sge;
    ULONG Offset;
    NTSTATUS Status;

    Offset = Hwc->Rq.Producer * Hwc->ResponseSize;
    RtlZeroMemory(Hwc->Response + Offset, Hwc->ResponseSize);

    Sge.Address = Hwc->ResponsePa + Offset;
    Sge.MemKey = Hwc->Rq.MemKey;
    Sge.Size = Hwc->ResponseSize;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Sgl = &Sge;
    Request.SgeCount = 1;

    Status = ManaPostWork(&Hwc->Rq, &Request);
    Hwc->Rq.Producer = (Hwc->Rq.Producer + 1) % Hwc->Rq.Count;
    return Status;
}

/**
 * @brief Waits for the PF to finish the establish message.
 */
static
NTSTATUS
ManaWaitEstablished(
    _In_ PMANA_GDMA Gdma)
{
    LONG Budget = SMC_TIMEOUT_US;
    NTSTATUS Status;
    ULONG Header;

    Status = ManaSmcWait(Gdma, FALSE, &Header);
    if (!NT_SUCCESS(Status))
        return Status;

    if (SMC_HDR_STATUS(Header) != 0)
    {
        MANA_TRACE("Establish response status 0x%X\r\n", SMC_HDR_STATUS(Header));
        return STATUS_UNSUCCESSFUL;
    }

    while (!ManaSmcIsResponse(Header, SMC_MSG_TYPE_ESTABLISH_HWC))
    {
        if (Budget <= 0)
        {
            MANA_TRACE("Bad establish response 0x%X\r\n", Header);
            return STATUS_IO_TIMEOUT;
        }

        KeStallExecutionProcessor(SMC_POLL_US);
        Budget -= SMC_POLL_US;
        Header = READ_REGISTER_ULONG(ManaSmcHeader(Gdma));
    }

    return STATUS_SUCCESS;
}

/**
 * @brief Brings the hardware channel up through the shared memory window.
 */
static
NTSTATUS
ManaEstablishHwc(
    _Inout_ PMANA_GDMA Gdma,
    _In_ PMANA_DMA_MEMORY Memory)
{
    PMANA_HWC Hwc = &Gdma->Hwc;
    SMC_ESTABLISH_MSG Message;
    PULONG Words;
    NTSTATUS Status;
    ULONG Header;
    ULONG Retries;
    ULONG Index;

    Status = ManaSmcWait(Gdma, FALSE, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Ask whether the host side is there at all */
    WRITE_REGISTER_ULONG(ManaSmcHeader(Gdma), SMC_MSG_TYPE_QUERY_HWC);
    Status = ManaSmcWait(Gdma, FALSE, &Header);
    if (!NT_SUCCESS(Status))
        return Status;

    Retries = SMC_QUERY_RETRIES;
    while (!ManaSmcIsResponse(Header, SMC_MSG_TYPE_QUERY_HWC))
    {
        MANA_TRACE("Unexpected query response 0x%X, retrying\r\n", Header);
        KeStallExecutionProcessor(SMC_QUERY_RETRY_US);
        if (--Retries == 0)
        {
            MANA_TRACE("Host never answered the query\r\n");
            return STATUS_IO_TIMEOUT;
        }

        WRITE_REGISTER_ULONG(ManaSmcHeader(Gdma), SMC_MSG_TYPE_QUERY_HWC);
        Status = ManaSmcWait(Gdma, FALSE, &Header);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    RtlZeroMemory(Hwc, sizeof(*Hwc));
    ManaSetupHwcQueue(Gdma, &Hwc->Eq, GDMA_EQ, Memory->HwcEqRing);
    ManaSetupHwcQueue(Gdma, &Hwc->Cq, GDMA_CQ, Memory->HwcCqRing);
    ManaSetupHwcQueue(Gdma, &Hwc->Sq, GDMA_SQ, Memory->HwcSqRing);
    ManaSetupHwcQueue(Gdma, &Hwc->Rq, GDMA_RQ, Memory->HwcRqRing);

    /* The final dword hands the window to the PF */
    ManaBuildEstablish(Hwc, &Message);
    Words = (PULONG)&Message;
    for (Index = 0; Index < SMC_APERTURE_DWORDS; Index++)
        WRITE_REGISTER_ULONG((PULONG)(Gdma->Shmem + Index * sizeof(ULONG)), Words[Index]);

    Status = ManaWaitEstablished(Gdma);
    if (!NT_SUCCESS(Status))
    {
        MANA_TRACE("Hardware channel did not come up\r\n");
        return Status;
    }

    Hwc->Ready = TRUE;
    Status = ManaReadHwcInitData(Hwc);
    if (!NT_SUCCESS(Status))
        return Status;

    Hwc->Request = Memory->HwcRequest;
    Hwc->RequestPa = KdGetPhysicalAddress(Hwc->Request).QuadPart;
    Hwc->RequestSize = PAGE_SIZE;
    Hwc->Response = &Memory->HwcResponse[0][0];
    Hwc->ResponsePa = KdGetPhysicalAddress(Hwc->Response).QuadPart;
    Hwc->ResponseSize = PAGE_SIZE;
    Hwc->ResponseTotal = sizeof(Memory->HwcResponse);
    Hwc->Rq.Count = MANA_HWC_RESPONSES;

    for (Index = 0; Index < MANA_HWC_RESPONSES; Index++)
    {
        Status = ManaHwcPostReceive(Hwc);
        if (!NT_SUCCESS(Status))
        {
            MANA_TRACE("Posting HWC receive buffers failed 0x%X\r\n", Status);
            return Status;
        }
    }

    return STATUS_SUCCESS;
}

VOID
ManaInitRequest(
    _Out_ PGDMA_REQ_HDR Hdr,
    _In_ ULONG Type,
    _In_ ULONG RequestSize,
    _In_ ULONG ResponseSize,
    _In_ ULONG DevId)
{
    Hdr->Req.HdrType = 0;
    Hdr->Req.MsgType = Type;
    Hdr->Req.MsgVersion = 1;
    Hdr->Req.HwcMsgId = 0;
    Hdr->Req.MsgSize = RequestSize;
    Hdr->Resp.HdrType = 0;
    Hdr->Resp.MsgType = Type;
    Hdr->Resp.MsgVersion = 1;
    Hdr->Resp.HwcMsgId = 0;
    Hdr->Resp.MsgSize = ResponseSize;
    Hdr->DevId = DevId;
    Hdr->ActivityId = MANA_ACTIVITY_ID;
}

/**
 * @brief Sends one management message and waits for the send completion.
 */
static
NTSTATUS
ManaHwcSend(
    _Inout_ PMANA_HWC Hwc,
    _In_ ULONG RequestSize)
{
    MANA_WORK_REQUEST Request;
    MANA_COMPLETION Completion;
    PHWC_RX_OOB Oob = (PHWC_RX_OOB)Completion.Data;
    HWC_TX_OOB TxOob;
    GDMA_SGE Sge;
    NTSTATUS Status;

    RtlZeroMemory(&TxOob, sizeof(TxOob));
    TxOob.VrqId = Hwc->DestRqId & 0xFFFFFF;
    TxOob.VrcqId = Hwc->DestCqId & 0xFFFFFF;
    TxOob.VscqId = Hwc->Cq.Id & 0xFFFFFF;
    TxOob.VsqId = Hwc->Sq.Id & 0xFFFFFF;

    Sge.Address = Hwc->RequestPa;
    Sge.MemKey = Hwc->Sq.MemKey;
    Sge.Size = RequestSize;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Sgl = &Sge;
    Request.SgeCount = 1;
    Request.InlineOobSize = sizeof(TxOob);
    Request.InlineOob = &TxOob;

    Status = ManaPostWork(&Hwc->Sq, &Request);
    if (!NT_SUCCESS(Status))
    {
        MANA_TRACE("HWC send failed 0x%X\r\n", Status);
        return Status;
    }

    RtlZeroMemory(&Completion, sizeof(Completion));
    if (ManaPollCq(&Hwc->Cq, &Completion, 1, FALSE) != 1)
    {
        MANA_TRACE("No completion for the HWC request\r\n");
        return STATUS_UNSUCCESSFUL;
    }

    Hwc->Cq.Tail++;
    if (Oob->TxOobDataSize != RequestSize || !Completion.IsSq)
    {
        MANA_TRACE("HWC request completion is wrong, size %u\r\n", Oob->TxOobDataSize);
        return STATUS_UNSUCCESSFUL;
    }

    Hwc->Sq.Tail = Hwc->Sq.Head;
    return STATUS_SUCCESS;
}

/**
 * @brief Waits for the response to a management message and copies it out.
 */
static
NTSTATUS
ManaHwcReceive(
    _Inout_ PMANA_HWC Hwc,
    _In_ ULONG Type,
    _In_ ULONG ResponseSize,
    _Out_writes_bytes_(ResponseSize) PVOID Response)
{
    MANA_COMPLETION Completion;
    PHWC_RX_OOB Oob = (PHWC_RX_OOB)Completion.Data;
    PGDMA_MSG_HDR Message;
    ULONG Attempt;
    NTSTATUS Status;

    RtlZeroMemory(&Completion, sizeof(Completion));
    for (Attempt = 0; ; Attempt++)
    {
        if (ManaPollCq(&Hwc->Cq, &Completion, 1, FALSE) == 1)
            break;

        if (Attempt + 1 >= MANA_HWC_RESPONSE_RETRIES)
        {
            MANA_TRACE("No completion for the HWC response\r\n");
            return STATUS_UNSUCCESSFUL;
        }
    }

    Hwc->Cq.Tail++;
    if (Oob->TxOobDataSize != ResponseSize || Completion.IsSq)
    {
        MANA_TRACE("HWC response completion is wrong, size %u\r\n", Oob->TxOobDataSize);
        return STATUS_UNSUCCESSFUL;
    }

    Message = (PGDMA_MSG_HDR)(Hwc->Response + Hwc->ResponseSize * Hwc->Rq.Consumer);
    Hwc->Rq.Consumer = (Hwc->Rq.Consumer + 1) % Hwc->Rq.Count;
    Hwc->Rq.Tail++;

    if (Message->MsgType != Type || Message->MsgSize != ResponseSize)
    {
        MANA_TRACE("HWC response type %u size %u, expected %u %u\r\n",
                   Message->MsgType, Message->MsgSize, Type, ResponseSize);
        return STATUS_UNSUCCESSFUL;
    }

    RtlCopyMemory(Response, Message, ResponseSize);

    Status = ManaHwcPostReceive(Hwc);
    if (!NT_SUCCESS(Status))
        MANA_TRACE("Reposting the HWC receive buffer failed\r\n");

    return Status;
}

NTSTATUS
ManaHwcRequest(
    _Inout_ PMANA_GDMA Gdma,
    _In_ ULONG Type,
    _In_reads_bytes_(RequestSize) const VOID *Request,
    _In_ ULONG RequestSize,
    _In_ ULONG ResponseSize,
    _Out_writes_bytes_(ResponseSize) PVOID Response)
{
    PMANA_HWC Hwc = &Gdma->Hwc;
    NTSTATUS Status;

    RtlCopyMemory(Hwc->Request, Request, RequestSize);

    Status = ManaHwcSend(Hwc, RequestSize);
    if (NT_SUCCESS(Status))
        Status = ManaHwcReceive(Hwc, Type, ResponseSize, Response);

    if (!NT_SUCCESS(Status))
        MANA_TRACE("Message 0x%X failed 0x%X\r\n", Type, Status);

    return Status;
}

NTSTATUS
ManaStartHwc(
    _Inout_ PMANA_GDMA Gdma,
    _In_ PMANA_DMA_MEMORY Memory)
{
    GDMA_VERIFY_VER_REQ Request;
    GDMA_VERIFY_VER_RESP Response;
    NTSTATUS Status;

    Status = ManaEstablishHwc(Gdma, Memory);
    if (!NT_SUCCESS(Status) || !Gdma->Hwc.Ready)
    {
        MANA_TRACE("Hardware channel failed 0x%X\r\n", Status);
        return Status;
    }

    RtlZeroMemory(&Request, sizeof(Request));
    RtlZeroMemory(&Response, sizeof(Response));
    ManaInitRequest(&Request.Hdr, GDMA_VERIFY_VF_DRIVER_VERSION,
                    sizeof(Request), sizeof(Response), GDMA_DEVICE_HWC);
    Request.ProtocolVerMin = MANA_PROTOCOL_VERSION;
    Request.ProtocolVerMax = MANA_PROTOCOL_VERSION;
    Request.DrvVer = MANA_DRIVER_VERSION;
    Request.OsType = MANA_OS_TYPE;

    Status = ManaHwcRequest(Gdma, GDMA_VERIFY_VF_DRIVER_VERSION, &Request, sizeof(Request),
                            sizeof(Response), &Response);
    if (!NT_SUCCESS(Status))
        return Status;

    if ((LONG)Response.Hdr.Status < 0)
    {
        MANA_TRACE("Version check refused 0x%X\r\n", Response.Hdr.Status);
        return STATUS_UNSUCCESSFUL;
    }

    return STATUS_SUCCESS;
}

NTSTATUS
ManaStopHwc(
    _Inout_ PMANA_GDMA Gdma)
{
    NTSTATUS Status;
    ULONG Header;

    if (!Gdma->Hwc.Ready)
    {
        MANA_TRACE("Hardware channel was never started\r\n");
        return STATUS_UNSUCCESSFUL;
    }

    Status = ManaSmcWait(Gdma, FALSE, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    WRITE_REGISTER_ULONG(ManaSmcHeader(Gdma), SMC_MSG_TYPE_DESTROY_HWC);
    Status = ManaSmcWait(Gdma, TRUE, &Header);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!ManaSmcIsResponse(Header, SMC_MSG_TYPE_DESTROY_HWC))
    {
        MANA_TRACE("Bad destroy response 0x%X\r\n", Header);
        return STATUS_UNSUCCESSFUL;
    }

    Gdma->Hwc.Ready = FALSE;
    return STATUS_SUCCESS;
}
