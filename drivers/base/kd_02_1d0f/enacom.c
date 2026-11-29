/*
 * PROJECT:     ReactOS Amazon ENA KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Register access, admin queue and queue management
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdena.h"

/* REGISTERS ******************************************************************/

VOID
EnaRegWrite(
    _In_ PENA_ADAPTER Adapter,
    _In_ ULONG Offset,
    _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((PULONG)(Adapter->RegBar + Offset), Value);
}

static
VOID
EnaWriteReadRespAddress(
    _In_ PENA_ADAPTER Adapter)
{
    EnaRegWrite(Adapter, ENA_REGS_MMIO_RESP_LO_OFF, Adapter->ReadRespPhys.LowPart);
    EnaRegWrite(Adapter, ENA_REGS_MMIO_RESP_HI_OFF, Adapter->ReadRespPhys.HighPart);
}

/**
 * @brief
 * Reads a device register, through the readless response block once it is set up.
 *
 * @return
 * The register value, or ENA_MMIO_READ_TIMEOUT when the device did not answer.
 */
ULONG
EnaRegRead(
    _Inout_ PENA_ADAPTER Adapter,
    _In_ USHORT Offset)
{
    volatile ENA_MMIO_READ_RESP *Resp;
    ULONG Timeout;
    ULONG Waited;

    Timeout = Adapter->RegReadTimeout;
    if (Timeout == 0)
        Timeout = ENA_REG_READ_TIMEOUT;

    if (!Adapter->ReadLess)
        return READ_REGISTER_ULONG((PULONG)(Adapter->RegBar + Offset));

    Resp = Adapter->ReadResp;
    Adapter->ReadSeq++;
    Resp->ReqId = (USHORT)(Adapter->ReadSeq + ENA_MMIO_REQ_ID_BASE);
    KeMemoryBarrier();

    EnaRegWrite(Adapter, ENA_REGS_MMIO_REG_READ_OFF, ((ULONG)Offset << 16) | Adapter->ReadSeq);

    for (Waited = 0; Waited < Timeout; Waited++)
    {
        if (Resp->ReqId == Adapter->ReadSeq)
            break;

        KeStallExecutionProcessor(1);
    }

    if (Waited == Timeout)
        return ENA_MMIO_READ_TIMEOUT;

    KeMemoryBarrier();
    if (Resp->RegOffset != Offset)
        return ENA_MMIO_READ_TIMEOUT;

    return Resp->RegValue;
}

NTSTATUS
EnaReadLessInit(
    _Inout_ PENA_ADAPTER Adapter)
{
    Adapter->ReadResp = (PENA_MMIO_READ_RESP)Adapter->ReadRespArea;
    Adapter->ReadRespPhys = KdGetPhysicalAddress(Adapter->ReadResp);
    EnaWriteReadRespAddress(Adapter);

    Adapter->ReadResp->ReqId = 0;
    Adapter->ReadSeq = 0;
    Adapter->ReadLess = TRUE;
    return STATUS_SUCCESS;
}

NTSTATUS
EnaCheckVersion(
    _Inout_ PENA_ADAPTER Adapter)
{
    ULONG Version;
    ULONG ControllerVersion;

    Version = EnaRegRead(Adapter, ENA_REGS_VERSION_OFF);
    ControllerVersion = EnaRegRead(Adapter, ENA_REGS_CONTROLLER_VERSION_OFF);
    if (Version == ENA_MMIO_READ_TIMEOUT || ControllerVersion == ENA_MMIO_READ_TIMEOUT)
        return STATUS_IO_TIMEOUT;

    if ((ControllerVersion & ENA_CTRL_VERSION_MASK) == 0)
        return (NTSTATUS)MAXULONG;

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Reads the DMA address width from the capabilities register.
 *
 * @return
 * The width in bits, or a failure status. Callers store either one.
 */
ULONG
EnaReadDmaWidth(
    _Inout_ PENA_ADAPTER Adapter)
{
    ULONG Caps;
    ULONG Width;

    Caps = EnaRegRead(Adapter, ENA_REGS_CAPS_OFF);
    if (Caps == ENA_MMIO_READ_TIMEOUT)
        return (ULONG)STATUS_IO_TIMEOUT;

    Width = (Caps & ENA_REGS_CAPS_DMA_ADDR_WIDTH_MASK) >> ENA_REGS_CAPS_DMA_ADDR_WIDTH_SHIFT;
    if (Width < ENA_DMA_WIDTH_MIN || Width > ENA_DMA_WIDTH_MAX)
        return (ULONG)STATUS_INVALID_PARAMETER;

    Adapter->DmaBits = Width;
    return Width;
}

static
NTSTATUS
EnaSetMemAddr(
    _In_ PENA_ADAPTER Adapter,
    _Out_ PENA_MEM_ADDR Out,
    _In_ ULONG64 Address)
{
    if (Address & ~EnaDmaMask((UCHAR)Adapter->DmaBits))
        return STATUS_INVALID_PARAMETER;

    Out->Low = (ULONG)Address;
    Out->High = (USHORT)(Address >> 32);
    return STATUS_SUCCESS;
}

/* ADMIN QUEUE ****************************************************************/

NTSTATUS
EnaAdminInit(
    _Inout_ PENA_ADAPTER Adapter)
{
    PENA_ADMIN_QUEUE Aq = &Adapter->Admin;
    ULONG DevStatus;
    ULONG Caps;
    PUCHAR Base;

    DevStatus = EnaRegRead(Adapter, ENA_REGS_DEV_STS_OFF);
    if (DevStatus == ENA_MMIO_READ_TIMEOUT)
        return STATUS_IO_TIMEOUT;

    if (!(DevStatus & ENA_REGS_DEV_STS_READY_MASK))
        return STATUS_NO_SUCH_DEVICE;

    Aq->Depth = ENA_ADMIN_QUEUE_DEPTH;
    Aq->Polling = TRUE;
    Aq->NextCmdId = 0;
    Aq->Outstanding = 0;
    Aq->CompCtx = Adapter->CompCtx;

    /* Both rings share one page */
    Base = ALIGN_UP_POINTER_BY(Adapter->AdminArea, PAGE_SIZE);
    Aq->SqEntries = (PENA_AQ_ENTRY)Base;
    Aq->SqPhys = KdGetPhysicalAddress(Aq->SqEntries);
    Aq->SqHead = 0;
    Aq->SqTail = 0;
    Aq->SqPhase = 1;

    Aq->CqEntries = (PENA_ACQ_ENTRY)(Base + Aq->Depth * sizeof(ENA_AQ_ENTRY));
    Aq->CqPhys = KdGetPhysicalAddress(Aq->CqEntries);
    Aq->CqHead = 0;
    Aq->CqPhase = 1;

    Aq->SqDoorbell = (PULONG)(Adapter->RegBar + ENA_REGS_AQ_DB_OFF);

    EnaRegWrite(Adapter, ENA_REGS_AQ_BASE_LO_OFF, Aq->SqPhys.LowPart);
    EnaRegWrite(Adapter, ENA_REGS_AQ_BASE_HI_OFF, Aq->SqPhys.HighPart);
    EnaRegWrite(Adapter, ENA_REGS_ACQ_BASE_LO_OFF, Aq->CqPhys.LowPart);
    EnaRegWrite(Adapter, ENA_REGS_ACQ_BASE_HI_OFF, Aq->CqPhys.HighPart);

    Caps = Aq->Depth | (sizeof(ENA_AQ_ENTRY) << ENA_REGS_AQ_CAPS_AQ_ENTRY_SIZE_SHIFT);
    EnaRegWrite(Adapter, ENA_REGS_AQ_CAPS_OFF, Caps);
    EnaRegWrite(Adapter, ENA_REGS_ACQ_CAPS_OFF, Caps);

    Aq->CompletionTimeout = ENA_ADMIN_TIMEOUT_US;
    Aq->Running = TRUE;
    return STATUS_SUCCESS;
}

VOID
EnaAdminDestroy(
    _Inout_ PENA_ADAPTER Adapter)
{
    Adapter->Admin.CompCtx = NULL;
    Adapter->Admin.SqEntries = NULL;
    Adapter->Admin.CqEntries = NULL;
}

static
PENA_COMP_CTX
EnaGetCompCtx(
    _Inout_ PENA_ADMIN_QUEUE Aq,
    _In_ USHORT CommandId,
    _In_ BOOLEAN Claim)
{
    PENA_COMP_CTX Ctx;

    if (CommandId >= Aq->Depth || Aq->CompCtx == NULL)
        return NULL;

    Ctx = &Aq->CompCtx[CommandId];
    if (!Claim)
        return Ctx;

    if (Ctx->Occupied)
        return NULL;

    Aq->Outstanding++;
    Ctx->Occupied = TRUE;
    return Ctx;
}

static
VOID
EnaAdminProcessCompletions(
    _Inout_ PENA_ADMIN_QUEUE Aq)
{
    volatile ENA_ACQ_ENTRY *Cqe;
    PENA_COMP_CTX Ctx;
    USHORT Index;
    USHORT Count = 0;
    UCHAR Phase;

    Index = Aq->CqHead & (Aq->Depth - 1);
    Phase = Aq->CqPhase;

    for (;;)
    {
        Cqe = &Aq->CqEntries[Index];
        if ((Cqe->Common.Flags & ENA_ADMIN_PHASE_MASK) != Phase)
            break;

        KeMemoryBarrier();

        Ctx = EnaGetCompCtx(Aq, Cqe->Common.Command & ENA_ADMIN_COMMAND_ID_MASK, FALSE);
        if (Ctx == NULL)
        {
            Aq->Running = FALSE;
        }
        else if (Ctx->Occupied)
        {
            Ctx->State = EnaCmdCompleted;
            Ctx->CompStatus = Cqe->Common.Status;
            if (Ctx->Response != NULL)
                RtlCopyMemory(Ctx->Response, (PVOID)Cqe, Ctx->ResponseSize);
        }

        Index++;
        if (Index == Aq->Depth)
        {
            Index = 0;
            Phase = !Phase;
        }
        Count++;
    }

    Aq->CqHead += Count;
    Aq->CqPhase = Phase;
    Aq->SqHead += Count;
    Aq->Completed += Count;
}

static
NTSTATUS
EnaCompStatusToNt(
    _In_ UCHAR CompStatus)
{
    switch (CompStatus)
    {
        case ENA_ADMIN_SUCCESS:
            return STATUS_SUCCESS;

        case ENA_ADMIN_RESOURCE_ALLOCATION_FAILURE:
            return STATUS_NO_MEMORY;

        case ENA_ADMIN_UNSUPPORTED_OPCODE:
            return STATUS_NOT_SUPPORTED;

        case ENA_ADMIN_RESOURCE_BUSY:
            return STATUS_RETRY;

        default:
            return STATUS_INVALID_PARAMETER;
    }
}

/**
 * @brief
 * Posts an admin command and polls until it completes or times out.
 *
 * @param[in] Command
 * Command bytes, the id and phase are filled in here.
 *
 * @param[out] Response
 * Receives the first ResponseSize bytes of the completion entry.
 */
static
NTSTATUS
EnaAdminExecute(
    _Inout_ PENA_ADAPTER Adapter,
    _Inout_updates_bytes_(CommandSize) PVOID Command,
    _In_ ULONG CommandSize,
    _Out_writes_bytes_(ResponseSize) PVOID Response,
    _In_ ULONG ResponseSize)
{
    PENA_ADMIN_QUEUE Aq = &Adapter->Admin;
    PENA_AQ_COMMON Common = Command;
    PENA_COMP_CTX Ctx;
    NTSTATUS Status;
    USHORT Mask;
    USHORT CommandId;
    ULONG Waited;

    if (!Aq->Running)
        return STATUS_NO_SUCH_DEVICE;

    if ((USHORT)(Aq->SqTail - Aq->SqHead) >= Aq->Depth)
    {
        Aq->OutOfSpace++;
        Aq->Running = FALSE;
        return STATUS_BUFFER_TOO_SMALL;
    }

    Mask = Aq->Depth - 1;
    CommandId = Aq->NextCmdId;
    Common->Flags |= Aq->SqPhase & ENA_ADMIN_PHASE_MASK;
    Common->CommandId |= CommandId & ENA_ADMIN_COMMAND_ID_MASK;

    Ctx = EnaGetCompCtx(Aq, CommandId, TRUE);
    if (Ctx == NULL)
    {
        Aq->Running = FALSE;
        return STATUS_INVALID_PARAMETER;
    }

    Ctx->Response = Response;
    Ctx->ResponseSize = ResponseSize;
    Ctx->State = EnaCmdSubmitted;
    Ctx->Opcode = Common->Opcode;

    RtlCopyMemory(&Aq->SqEntries[Aq->SqTail & Mask], Command, CommandSize);

    Aq->NextCmdId = (Aq->NextCmdId + 1) & Mask;
    Aq->SqTail++;
    Aq->Submitted++;
    if ((Aq->SqTail & Mask) == 0)
        Aq->SqPhase = !Aq->SqPhase;

    WRITE_REGISTER_ULONG(Aq->SqDoorbell, Aq->SqTail);

    EnaAdminProcessCompletions(Aq);
    for (Waited = 0; Ctx->State == EnaCmdSubmitted; Waited += ENA_ADMIN_POLL_US)
    {
        if (Waited > Aq->CompletionTimeout)
        {
            Aq->NoCompletion++;
            Aq->Running = FALSE;
            Status = STATUS_IO_TIMEOUT;
            goto Release;
        }

        KeStallExecutionProcessor(ENA_ADMIN_POLL_US);
        EnaAdminProcessCompletions(Aq);
    }

    if (Ctx->State == EnaCmdAborted)
    {
        Aq->Aborted++;
        Status = STATUS_NO_SUCH_DEVICE;
    }
    else
    {
        Status = EnaCompStatusToNt(Ctx->CompStatus);
    }

Release:
    Ctx->Response = NULL;
    Ctx->Occupied = FALSE;
    Aq->Outstanding--;
    return Status;
}

/* FEATURES *******************************************************************/

static
NTSTATUS
EnaGetFeature(
    _Inout_ PENA_ADAPTER Adapter,
    _Out_ ENA_FEATURE_RESP *Resp,
    _In_ UCHAR FeatureId,
    _In_ UCHAR Version)
{
    ENA_FEATURE_CMD Cmd;
    NTSTATUS Status;

    if (FeatureId != ENA_ADMIN_DEVICE_ATTRIBUTES &&
        !(Adapter->SupportedFeatures & (1UL << FeatureId)))
    {
        return STATUS_NOT_SUPPORTED;
    }

    RtlZeroMemory(&Cmd, sizeof(Cmd));
    Cmd.Common.Opcode = ENA_ADMIN_GET_FEATURE;

    Status = EnaSetMemAddr(Adapter, &Cmd.ControlBuffer.Address, 0);
    if (!NT_SUCCESS(Status))
        return Status;

    Cmd.FeatureId = FeatureId;
    Cmd.FeatureVersion = Version;
    return EnaAdminExecute(Adapter, &Cmd, sizeof(Cmd), Resp, sizeof(*Resp));
}

static
NTSTATUS
EnaSetFeature(
    _Inout_ PENA_ADAPTER Adapter,
    _Inout_ ENA_FEATURE_CMD *Cmd,
    _In_ UCHAR FeatureId)
{
    ENA_FEATURE_RESP Resp;

    RtlZeroMemory(&Resp, sizeof(Resp));
    Cmd->Common.Opcode = ENA_ADMIN_SET_FEATURE;
    Cmd->FeatureId = FeatureId;
    return EnaAdminExecute(Adapter, Cmd, sizeof(*Cmd), &Resp, sizeof(Resp));
}

/* Optional features leave their block zeroed when the device lacks them */
static
NTSTATUS
EnaGetOptionalFeature(
    _Inout_ PENA_ADAPTER Adapter,
    _Inout_ ENA_FEATURE_RESP *Resp,
    _In_ UCHAR FeatureId,
    _In_ UCHAR Version,
    _Out_writes_bytes_(Size) PVOID Out,
    _In_ ULONG Size)
{
    NTSTATUS Status;

    Status = EnaGetFeature(Adapter, Resp, FeatureId, Version);
    if (Status == STATUS_NOT_SUPPORTED)
    {
        RtlZeroMemory(Out, Size);
        return STATUS_SUCCESS;
    }

    if (NT_SUCCESS(Status))
        RtlCopyMemory(Out, Resp->Raw, Size);

    return Status;
}

NTSTATUS
EnaGetDeviceFeatures(
    _Inout_ PENA_ADAPTER Adapter,
    _Out_ PENA_DEVICE_FEATURES Features)
{
    ENA_FEATURE_RESP Resp;
    ENA_GET_STATS_CMD StatsCmd;
    ENA_GET_STATS_RESP StatsResp;
    NTSTATUS Status;

    RtlZeroMemory(&Resp, sizeof(Resp));

    Status = EnaGetFeature(Adapter, &Resp, ENA_ADMIN_DEVICE_ATTRIBUTES, 0);
    if (!NT_SUCCESS(Status))
        return Status;

    Features->DevAttr = Resp.DevAttr;
    Adapter->SupportedFeatures = Resp.DevAttr.SupportedFeatures;
    Adapter->Capabilities = Resp.DevAttr.Capabilities;

    if (Adapter->SupportedFeatures & (1UL << ENA_ADMIN_MAX_QUEUES_EXT))
    {
        Status = EnaGetFeature(Adapter, &Resp, ENA_ADMIN_MAX_QUEUES_EXT, 1);
        if (!NT_SUCCESS(Status))
            return Status;

        if (Resp.MaxQueuesExt.Version != 1)
            return STATUS_INVALID_PARAMETER;

        Features->MaxQueuesExt = Resp.MaxQueuesExt;
        Adapter->TxMaxHeaderSize = Resp.MaxQueuesExt.MaxTxHeaderSize;
    }
    else
    {
        /* The block is taken even when the query failed */
        Status = EnaGetFeature(Adapter, &Resp, ENA_ADMIN_MAX_QUEUES_NUM, 0);
        Features->MaxQueues = Resp.MaxQueues;
        Adapter->TxMaxHeaderSize = Resp.MaxQueues.MaxHeaderSize;
        if (!NT_SUCCESS(Status))
            return Status;
    }

    Status = EnaGetFeature(Adapter, &Resp, ENA_ADMIN_AENQ_CONFIG, 0);
    if (!NT_SUCCESS(Status))
        return Status;
    Features->Aenq = Resp.Aenq;

    Status = EnaGetFeature(Adapter, &Resp, ENA_ADMIN_STATELESS_OFFLOAD_CONFIG, 0);
    if (!NT_SUCCESS(Status))
        return Status;
    Features->Offload = Resp.Offload;

    Status = EnaGetOptionalFeature(Adapter, &Resp, ENA_ADMIN_HW_HINTS, 0,
                                   &Features->HwHints, sizeof(Features->HwHints));
    if (!NT_SUCCESS(Status))
        return Status;

    Status = EnaGetOptionalFeature(Adapter, &Resp, ENA_ADMIN_LLQ, 1,
                                   &Features->Llq, sizeof(Features->Llq));
    if (!NT_SUCCESS(Status))
        return Status;

    if (!(Adapter->Capabilities & (1UL << ENA_ADMIN_CUSTOMER_METRICS)))
    {
        Adapter->CustomerMetrics = ENA_ADMIN_CUSTOMER_METRICS_MIN_SUPPORT_MASK;
        return STATUS_SUCCESS;
    }

    RtlZeroMemory(&StatsCmd, sizeof(StatsCmd));
    RtlZeroMemory(&StatsResp, sizeof(StatsResp));
    StatsCmd.Common.Opcode = ENA_ADMIN_GET_STATS;
    StatsCmd.Type = ENA_ADMIN_GET_STATS_TYPE_CUSTOMER_METRICS;
    StatsCmd.RequestedMetrics = ENA_ADMIN_CUSTOMER_METRICS_SUPPORT_MASK;

    /* A failed metrics query is not an error */
    if (NT_SUCCESS(EnaAdminExecute(Adapter, &StatsCmd, sizeof(StatsCmd), &StatsResp, sizeof(StatsResp))))
        Adapter->CustomerMetrics = StatsResp.SupportedMetrics;

    return STATUS_SUCCESS;
}

NTSTATUS
EnaSetMtu(
    _Inout_ PENA_ADAPTER Adapter,
    _In_ ULONG Mtu)
{
    ENA_FEATURE_CMD Cmd;

    if (!(Adapter->SupportedFeatures & (1UL << ENA_ADMIN_MTU)))
        return STATUS_NOT_SUPPORTED;

    RtlZeroMemory(&Cmd, sizeof(Cmd));
    Cmd.Mtu = Mtu;
    return EnaSetFeature(Adapter, &Cmd, ENA_ADMIN_MTU);
}

NTSTATUS
EnaSetHostAttributes(
    _Inout_ PENA_ADAPTER Adapter)
{
    ENA_FEATURE_CMD Cmd;
    NTSTATUS Status;

    RtlZeroMemory(&Cmd, sizeof(Cmd));

    Status = EnaSetMemAddr(Adapter, &Cmd.HostAttr.DebugArea, Adapter->DebugAreaPhys.QuadPart);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = EnaSetMemAddr(Adapter, &Cmd.HostAttr.OsInfo, Adapter->HostInfoPhys.QuadPart);
    if (!NT_SUCCESS(Status))
        return Status;

    Cmd.HostAttr.DebugAreaSize = Adapter->DebugAreaSize;
    return EnaSetFeature(Adapter, &Cmd, ENA_ADMIN_HOST_ATTR_CONFIG);
}

/* Picks the requested option when supported, else the first supported one in order */
static
BOOLEAN
EnaPickOption(
    _In_ ULONG Supported,
    _In_ ULONG Wanted,
    _In_reads_(Count) const USHORT *Fallback,
    _In_ ULONG Count,
    _Out_ PUSHORT Chosen)
{
    ULONG Index;

    if (Supported & Wanted)
    {
        *Chosen = (USHORT)Wanted;
        return TRUE;
    }

    for (Index = 0; Index < Count; Index++)
    {
        if (Supported & Fallback[Index])
        {
            *Chosen = Fallback[Index];
            return TRUE;
        }
    }

    return FALSE;
}

static
NTSTATUS
EnaConfigureLlq(
    _Inout_ PENA_ADAPTER Adapter,
    _In_ const ENA_LLQ_FEATURE *LlqFeature,
    _In_ PENA_LLQ_DEFAULTS Defaults)
{
    static const USHORT StrideOrder[] =
    {
        ENA_ADMIN_MULTIPLE_DESCS_PER_ENTRY,
        ENA_ADMIN_SINGLE_DESC_PER_ENTRY
    };
    static const USHORT EntrySizeOrder[] =
    {
        ENA_ADMIN_LIST_ENTRY_SIZE_128B,
        ENA_ADMIN_LIST_ENTRY_SIZE_192B,
        ENA_ADMIN_LIST_ENTRY_SIZE_256B
    };
    static const USHORT EntrySizeBytes[] = { 128, 192, 256 };
    static const USHORT DescsBeforeHeaderOrder[] =
    {
        ENA_ADMIN_LLQ_NUM_DESCS_BEFORE_HEADER_2,
        ENA_ADMIN_LLQ_NUM_DESCS_BEFORE_HEADER_1,
        ENA_ADMIN_LLQ_NUM_DESCS_BEFORE_HEADER_4,
        ENA_ADMIN_LLQ_NUM_DESCS_BEFORE_HEADER_8
    };
    PENA_LLQ_INFO Llq = &Adapter->Llq;
    ENA_FEATURE_CMD Cmd;
    ULONG Index;
    USHORT BurstUnit;

    RtlZeroMemory(Llq, sizeof(*Llq));

    if (!(LlqFeature->HeaderLocationSupported & Defaults->HeaderLocation))
        return STATUS_INVALID_PARAMETER;
    Llq->HeaderLocation = (USHORT)Defaults->HeaderLocation;

    if (Llq->HeaderLocation == ENA_ADMIN_INLINE_HEADER &&
        !EnaPickOption(LlqFeature->StrideSupported, Defaults->Stride,
                       StrideOrder, RTL_NUMBER_OF(StrideOrder), &Llq->Stride))
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (!EnaPickOption(LlqFeature->EntrySizeSupported, Defaults->EntrySizeCtrl,
                       EntrySizeOrder, RTL_NUMBER_OF(EntrySizeOrder), &Llq->EntrySizeCtrl))
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (Llq->EntrySizeCtrl == Defaults->EntrySizeCtrl)
    {
        Llq->EntrySize = Defaults->EntrySize;
    }
    else
    {
        for (Index = 0; Index < RTL_NUMBER_OF(EntrySizeOrder); Index++)
        {
            if (EntrySizeOrder[Index] == Llq->EntrySizeCtrl)
                Llq->EntrySize = EntrySizeBytes[Index];
        }
    }

    if (Llq->EntrySize & 7)
        return STATUS_INVALID_PARAMETER;

    if (Llq->Stride == ENA_ADMIN_MULTIPLE_DESCS_PER_ENTRY)
        Llq->DescsPerEntry = Llq->EntrySize / ENA_IO_DESC_SIZE;
    else
        Llq->DescsPerEntry = 1;

    if (!EnaPickOption(LlqFeature->DescsBeforeHeaderSupported, Defaults->DescsBeforeHeader,
                       DescsBeforeHeaderOrder, RTL_NUMBER_OF(DescsBeforeHeaderOrder),
                       &Llq->DescsBeforeHeader))
    {
        return STATUS_INVALID_PARAMETER;
    }

    Llq->DisableMetaCaching = (LlqFeature->AccelFlags & ENA_ADMIN_DISABLE_META_CACHING) != 0;

    if (LlqFeature->AccelFlags & ENA_ADMIN_LIMIT_TX_BURST)
    {
        /* Windows divides by the requested size even when it is zero and traps */
        BurstUnit = Defaults->EntrySize ? Defaults->EntrySize : Llq->EntrySize;
        Llq->MaxBurstEntries = LlqFeature->AccelMaxTxBurstSize / BurstUnit;
    }

    RtlZeroMemory(&Cmd, sizeof(Cmd));
    Cmd.Llq.HeaderLocationEnabled = Llq->HeaderLocation;
    Cmd.Llq.EntrySizeEnabled = Llq->EntrySizeCtrl;
    Cmd.Llq.DescsBeforeHeaderEnabled = Llq->DescsBeforeHeader;
    Cmd.Llq.StrideEnabled = Llq->Stride;
    Cmd.Llq.AccelFlags = ENA_ADMIN_DISABLE_META_CACHING | ENA_ADMIN_LIMIT_TX_BURST;
    return EnaSetFeature(Adapter, &Cmd, ENA_ADMIN_LLQ);
}

NTSTATUS
EnaConfigurePlacement(
    _Inout_ PENA_ADAPTER Adapter,
    _In_ const ENA_LLQ_FEATURE *LlqFeature,
    _In_ PENA_LLQ_DEFAULTS Defaults)
{
    NTSTATUS Status;
    LONG HeaderRoom;

    if (LlqFeature->MaxLlqNum == 0)
    {
        Adapter->TxPlacement = ENA_ADMIN_PLACEMENT_POLICY_HOST;
        return STATUS_SUCCESS;
    }

    Status = EnaConfigureLlq(Adapter, LlqFeature, Defaults);
    if (!NT_SUCCESS(Status))
        return Status;

    HeaderRoom = (LONG)Adapter->Llq.EntrySize - ENA_IO_DESC_SIZE * (LONG)Adapter->Llq.DescsBeforeHeader;
    Adapter->TxMaxHeaderSize = (ULONG)HeaderRoom;
    if (HeaderRoom == 0)
        return STATUS_INVALID_PARAMETER;

    Adapter->TxPlacement = ENA_ADMIN_PLACEMENT_POLICY_DEV;
    return STATUS_SUCCESS;
}

/* I/O QUEUES *****************************************************************/

static
UCHAR
EnaSqIdentity(
    _In_ ULONG Direction)
{
    UCHAR Value;

    Value = (Direction == ENA_QUEUE_DIRECTION_TX) ? ENA_ADMIN_SQ_DIRECTION_TX : ENA_ADMIN_SQ_DIRECTION_RX;
    return Value << ENA_ADMIN_SQ_DIRECTION_SHIFT;
}

static
VOID
EnaInitSq(
    _In_ PENA_ADAPTER Adapter,
    _Inout_ PENA_IO_SQ Sq)
{
    Sq->DmaBits = (UCHAR)Adapter->DmaBits;
    Sq->DescSize = ENA_IO_DESC_SIZE;

    if (Sq->Placement == ENA_ADMIN_PLACEMENT_POLICY_DEV)
    {
        /* Descriptors go through the bounce buffers, the ring pointer is never used */
        Sq->Ring = Adapter->MemBar + Sq->Depth * ENA_IO_DESC_SIZE + ENA_LLQ_DEV_OFFSET;
        Sq->RingPhys = KdGetPhysicalAddress(Sq->Ring);

        Sq->Llq = Adapter->Llq;
        Sq->BounceCount = ENA_LLQ_BOUNCE_BUFFERS;
        Sq->BounceSize = Sq->Llq.EntrySize;
        Sq->BounceNextToUse = 1;
        Sq->Bounce = Sq->BounceArea;
        RtlZeroMemory(Sq->Bounce, Sq->Llq.EntrySize);

        Sq->DescsLeftInLine = Sq->Llq.DescsBeforeHeader;
        Sq->DisableMetaCaching = Sq->Llq.DisableMetaCaching;
        Sq->BurstLeft = Sq->Llq.MaxBurstEntries;
    }
    else
    {
        Sq->Ring = ALIGN_UP_POINTER_BY(Sq->RingArea, PAGE_SIZE);
        Sq->RingPhys = KdGetPhysicalAddress(Sq->Ring);
    }

    Sq->Tail = 0;
    Sq->NextToComp = 0;
    Sq->Phase = 1;
}

static
NTSTATUS
EnaCreateCq(
    _Inout_ PENA_ADAPTER Adapter,
    _Inout_ PENA_IO_CQ Cq)
{
    ENA_CREATE_CQ_CMD Cmd;
    ENA_CREATE_CQ_RESP Resp;
    NTSTATUS Status;

    RtlZeroMemory(&Cmd, sizeof(Cmd));
    RtlZeroMemory(&Resp, sizeof(Resp));

    Cmd.Common.Opcode = ENA_ADMIN_CREATE_CQ;
    Cmd.CqCaps1 = ENA_ADMIN_CQ_INTERRUPT_MODE;
    Cmd.CqCaps2 = (Cq->EntrySize / 4) & ENA_ADMIN_CQ_ENTRY_SIZE_MASK;
    Cmd.CqDepth = Cq->Depth;
    Cmd.MsixVector = Cq->MsixVector;

    Status = EnaSetMemAddr(Adapter, &Cmd.CqBase, Cq->RingPhys.QuadPart);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = EnaAdminExecute(Adapter, &Cmd, sizeof(Cmd), &Resp, sizeof(Resp));
    if (!NT_SUCCESS(Status))
        return Status;

    Cq->HwIndex = Resp.CqIdx;
    Cq->UnmaskRegister = (PULONG)(Adapter->RegBar + Resp.CqInterruptUnmaskRegisterOffset);
    if (Resp.NumaNodeRegisterOffset != 0)
        Cq->NumaRegister = (PULONG)(Adapter->RegBar + Resp.NumaNodeRegisterOffset);

    return STATUS_SUCCESS;
}

static
NTSTATUS
EnaCreateSq(
    _Inout_ PENA_ADAPTER Adapter,
    _Inout_ PENA_IO_SQ Sq,
    _In_ USHORT CqIndex)
{
    ENA_CREATE_SQ_CMD Cmd;
    ENA_CREATE_SQ_RESP Resp;
    NTSTATUS Status;

    RtlZeroMemory(&Cmd, sizeof(Cmd));
    RtlZeroMemory(&Resp, sizeof(Resp));

    Cmd.Common.Opcode = ENA_ADMIN_CREATE_SQ;
    Cmd.SqIdentity = EnaSqIdentity(Sq->Direction);
    Cmd.SqCaps2 = Sq->Placement & 0xF;
    Cmd.SqCaps3 = ENA_ADMIN_SQ_PHYS_CONTIGUOUS;
    Cmd.CqIdx = CqIndex;
    Cmd.SqDepth = Sq->Depth;

    if (Sq->Placement == ENA_ADMIN_PLACEMENT_POLICY_HOST)
    {
        Status = EnaSetMemAddr(Adapter, &Cmd.SqBase, Sq->RingPhys.QuadPart);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    Status = EnaAdminExecute(Adapter, &Cmd, sizeof(Cmd), &Resp, sizeof(Resp));
    if (!NT_SUCCESS(Status))
        return Status;

    Sq->HwIndex = Resp.SqIdx;
    Sq->Doorbell = (PULONG)(Adapter->RegBar + Resp.SqDoorbellOffset);
    if (Sq->Placement == ENA_ADMIN_PLACEMENT_POLICY_DEV)
        Sq->LlqBase = Adapter->MemBar + Resp.LlqDescriptorsOffset;

    return STATUS_SUCCESS;
}

static
VOID
EnaDestroyCq(
    _Inout_ PENA_ADAPTER Adapter,
    _In_ PENA_IO_CQ Cq)
{
    ENA_DESTROY_CQ_CMD Cmd;
    ENA_DESTROY_RESP Resp;

    RtlZeroMemory(&Cmd, sizeof(Cmd));
    RtlZeroMemory(&Resp, sizeof(Resp));
    Cmd.Common.Opcode = ENA_ADMIN_DESTROY_CQ;
    Cmd.CqIdx = Cq->HwIndex;
    EnaAdminExecute(Adapter, &Cmd, sizeof(Cmd), &Resp, sizeof(Resp));
}

NTSTATUS
EnaCreateQueue(
    _Inout_ PENA_ADAPTER Adapter,
    _In_ PENA_QUEUE_PARAMS Params)
{
    PENA_IO_SQ Sq;
    PENA_IO_CQ Cq;
    NTSTATUS Status;

    if (Params->Qid >= ENA_MAX_IO_QUEUES)
        return STATUS_INVALID_PARAMETER;

    Sq = &Adapter->Sq[Params->Qid];
    Cq = &Adapter->Cq[Params->Qid];
    RtlZeroMemory(Sq, sizeof(*Sq));
    RtlZeroMemory(Cq, sizeof(*Cq));

    Cq->Depth = Params->Depth;
    Cq->Direction = Params->Direction;
    Cq->Qid = Params->Qid;
    Cq->MsixVector = Params->MsixVector;

    Sq->Depth = Params->Depth;
    Sq->Direction = Params->Direction;
    Sq->Qid = Params->Qid;
    Sq->Placement = Params->Placement;
    if (Params->Direction == ENA_QUEUE_DIRECTION_TX)
        Sq->MaxHeaderSize = min(Adapter->TxMaxHeaderSize, ENA_LLQ_MAX_ENTRY_SIZE);

    EnaInitSq(Adapter, Sq);

    Cq->EntrySize = (Cq->Direction == ENA_QUEUE_DIRECTION_TX) ? ENA_TX_CDESC_SIZE : ENA_RX_CDESC_SIZE;
    Cq->Ring = ALIGN_UP_POINTER_BY(Cq->RingArea, PAGE_SIZE);
    Cq->RingPhys = KdGetPhysicalAddress(Cq->Ring);
    Cq->Phase = 1;
    Cq->Head = 0;

    Status = EnaCreateCq(Adapter, Cq);
    if (NT_SUCCESS(Status))
    {
        Status = EnaCreateSq(Adapter, Sq, Cq->HwIndex);
        if (NT_SUCCESS(Status))
            return STATUS_SUCCESS;

        EnaDestroyCq(Adapter, Cq);
    }

    Cq->Ring = NULL;
    Sq->Ring = NULL;
    return Status;
}

VOID
EnaDestroyQueue(
    _Inout_ PENA_ADAPTER Adapter,
    _In_ USHORT Qid)
{
    ENA_DESTROY_SQ_CMD Cmd;
    ENA_DESTROY_RESP Resp;
    PENA_IO_SQ Sq;
    PENA_IO_CQ Cq;

    if (Qid >= ENA_MAX_IO_QUEUES)
        return;

    Sq = &Adapter->Sq[Qid];
    Cq = &Adapter->Cq[Qid];

    RtlZeroMemory(&Cmd, sizeof(Cmd));
    RtlZeroMemory(&Resp, sizeof(Resp));
    Cmd.Common.Opcode = ENA_ADMIN_DESTROY_SQ;
    Cmd.SqIdx = Sq->HwIndex;
    Cmd.SqIdentity = EnaSqIdentity(Sq->Direction);
    EnaAdminExecute(Adapter, &Cmd, sizeof(Cmd), &Resp, sizeof(Resp));

    EnaDestroyCq(Adapter, Cq);
    Cq->Ring = NULL;
    Sq->Ring = NULL;
}

/* RESET **********************************************************************/

/*
 * Elapsed time grows by MinPollDelayUs, which nothing sets, so like Windows the
 * wait only ends on the expected state or a failed register read.
 */
static
NTSTATUS
EnaWaitResetState(
    _Inout_ PENA_ADAPTER Adapter,
    _In_ ULONG Timeout,
    _In_ ULONG Expected)
{
    ULONG64 Elapsed = 0;
    ULONG Limit;
    ULONG Attempt = 0;
    ULONG Delay;
    ULONG Value;

    Limit = Timeout * ENA_RESET_UNIT_US;

    Value = EnaRegRead(Adapter, ENA_REGS_DEV_STS_OFF);
    if (Value == ENA_MMIO_READ_TIMEOUT)
        return STATUS_IO_TIMEOUT;

    while ((Value & ENA_REGS_DEV_STS_RESET_IN_PROGRESS_MASK) != Expected)
    {
        if (Elapsed > Limit)
            return STATUS_IO_TIMEOUT;

        Delay = max(Adapter->MinPollDelayUs, ENA_RESET_POLL_MIN_US) << min(Attempt, ENA_RESET_POLL_MAX_SHIFT);
        KeStallExecutionProcessor(min(Delay, ENA_RESET_POLL_MAX_US));
        Attempt++;
        Elapsed += Adapter->MinPollDelayUs;

        Value = EnaRegRead(Adapter, ENA_REGS_DEV_STS_OFF);
        if (Value == ENA_MMIO_READ_TIMEOUT)
            return STATUS_IO_TIMEOUT;
    }

    return STATUS_SUCCESS;
}

NTSTATUS
EnaDeviceReset(
    _Inout_ PENA_ADAPTER Adapter,
    _In_ ULONG Reason)
{
    ULONG DevStatus;
    ULONG Caps;
    ULONG Timeout;
    ULONG Control;
    NTSTATUS Status;

    DevStatus = EnaRegRead(Adapter, ENA_REGS_DEV_STS_OFF);
    Caps = EnaRegRead(Adapter, ENA_REGS_CAPS_OFF);
    if (DevStatus == ENA_MMIO_READ_TIMEOUT || Caps == ENA_MMIO_READ_TIMEOUT)
        return STATUS_IO_TIMEOUT;

    if (!(DevStatus & ENA_REGS_DEV_STS_READY_MASK) || !(Caps & ENA_REGS_CAPS_RESET_TIMEOUT_MASK))
        return STATUS_INVALID_PARAMETER;

    Timeout = (Caps & ENA_REGS_CAPS_RESET_TIMEOUT_MASK) >> ENA_REGS_CAPS_RESET_TIMEOUT_SHIFT;

    Control = (Reason << ENA_REGS_DEV_CTL_RESET_REASON_SHIFT) | ENA_REGS_DEV_CTL_DEV_RESET_MASK;
    if (Adapter->Capabilities & (1UL << ENA_ADMIN_EXTENDED_RESET_REASONS))
    {
        Control |= ((Reason & 0xFF) >> 4) << ENA_REGS_DEV_CTL_RESET_REASON_EXT_SHIFT;
    }
    else if (Reason & 0xF0)
    {
        Control = (ENA_REGS_RESET_GENERIC << ENA_REGS_DEV_CTL_RESET_REASON_SHIFT) |
                  ENA_REGS_DEV_CTL_DEV_RESET_MASK;
    }

    EnaRegWrite(Adapter, ENA_REGS_DEV_CTL_OFF, Control);
    EnaWriteReadRespAddress(Adapter);

    Status = EnaWaitResetState(Adapter, Timeout, ENA_REGS_DEV_STS_RESET_IN_PROGRESS_MASK);
    if (!NT_SUCCESS(Status))
        return Status;

    EnaRegWrite(Adapter, ENA_REGS_DEV_CTL_OFF, 0);
    Status = EnaWaitResetState(Adapter, Timeout, 0);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Caps & ENA_REGS_CAPS_ADMIN_CMD_TO_MASK)
    {
        Adapter->Admin.CompletionTimeout =
            ((Caps & ENA_REGS_CAPS_ADMIN_CMD_TO_MASK) >> ENA_REGS_CAPS_ADMIN_CMD_TO_SHIFT) * ENA_RESET_UNIT_US;
    }
    else
    {
        Adapter->Admin.CompletionTimeout = ENA_ADMIN_TIMEOUT_US;
    }

    return STATUS_SUCCESS;
}
