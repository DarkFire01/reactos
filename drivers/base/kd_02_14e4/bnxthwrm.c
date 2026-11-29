/*
 * PROJECT:     ReactOS Broadcom KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetXtreme-C/E firmware (HWRM) commands
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "bnxt.h"

/* Kept across restarts of the debugger transport, as in Windows */
static USHORT BnxtHwrmTimeout = HWRM_DEFAULT_TIMEOUT;
static UCHAR BnxtHwrmFailures;

/* MAILBOX ********************************************************************/

static
BOOLEAN
BnxtHwrmWrite(
    _Inout_ PBNXT_ADAPTER Adapter,
    _In_reads_(Dwords) PULONG Request,
    _In_ ULONG Dwords)
{
    ULONG ShortRequest[HWRM_SHORT_REQ_DWORDS];
    HWRM_SHORT_INPUT *Short;
    ULONG Index;

    if (Dwords > HWRM_MAX_REQ_DWORDS && Dwords > Adapter->MaxReqLength)
        return FALSE;

    /* Long commands, or all of them when the firmware insists, go by DMA */
    if ((Adapter->HwrmShortFlags & BNXT_HWRM_SHORT_SUPPORTED) &&
        ((Adapter->HwrmShortFlags & BNXT_HWRM_SHORT_REQUIRED) || Dwords > HWRM_MAX_REQ_DWORDS))
    {
        RtlZeroMemory(Adapter->Scratch.Virtual, Adapter->MaxReqLength);
        RtlCopyMemory(Adapter->Scratch.Virtual, Request, Dwords * sizeof(ULONG));

        RtlZeroMemory(ShortRequest, sizeof(ShortRequest));
        Short = (HWRM_SHORT_INPUT *)ShortRequest;
        Short->ReqType = ((PHWRM_INPUT_HEADER)Request)->ReqType;
        Short->Signature = HWRM_SHORT_REQ_SIGNATURE;
        Short->Size = (USHORT)(Dwords * sizeof(ULONG));
        Short->ReqAddr = Adapter->Scratch.Physical.QuadPart;

        /* Windows sends sixteen words here, not the sixteen bytes it built */
        Request = ShortRequest;
        Dwords = RTL_NUMBER_OF(ShortRequest);
    }

    for (Index = 0; Index < Dwords; Index++)
        BnxtWindowWrite(0, BNXT_HWRM_CHANNEL + Index * sizeof(ULONG), Request[Index]);

    BnxtWindowWrite(0, BNXT_HWRM_TRIGGER, 1);
    return TRUE;
}

static
BOOLEAN
BnxtHwrmPost(
    _Inout_ PBNXT_ADAPTER Adapter,
    _Inout_updates_bytes_(Size) PVOID Request,
    _In_ ULONG Size)
{
    PHWRM_INPUT_HEADER Header = Request;

    Header->CmplRing = HWRM_NA_SIGNATURE;
    Header->TargetId = HWRM_NA_SIGNATURE;
    Header->SeqId = Adapter->SeqId++;
    Header->RespAddr = Adapter->Response.Physical.QuadPart;
    *(volatile ULONG *)Adapter->Response.Virtual = HWRM_RESP_POISON;

    return BnxtHwrmWrite(Adapter, Request, Size / sizeof(ULONG));
}

/**
 * @brief Polls for the firmware's answer to the last posted command.
 *
 * @return The response, or NULL on timeout or a firmware error code.
 */
static
PVOID
BnxtHwrmWait(
    _Inout_ PBNXT_ADAPTER Adapter,
    _In_ PHWRM_INPUT_HEADER Request)
{
    volatile HWRM_OUTPUT_HEADER *Response = Adapter->Response.Virtual;
    volatile UCHAR *Bytes = Adapter->Response.Virtual;
    ULONG Scale, Limit, Polls;

    if (BnxtHwrmFailures > HWRM_MAX_FAILURES)
        return NULL;

    if (Request->ReqType == HWRM_FUNC_BACKING_STORE_CFG || Request->ReqType == HWRM_FUNC_RESET)
        Scale = HWRM_TIMEOUT_SCALE_LONG;
    else if (Request->ReqType == HWRM_NVM_GET_VARIABLE)
        Scale = HWRM_TIMEOUT_SCALE_NVM;
    else
        Scale = HWRM_TIMEOUT_SCALE;

    Limit = Scale * BnxtHwrmTimeout;
    for (Polls = 0; Polls < Limit; )
    {
        if (Response->SeqId == Request->SeqId &&
            Response->ReqType == Request->ReqType &&
            Bytes[(LONG)Response->RespLen - 1] == HWRM_RESP_VALID)
        {
            BnxtHwrmFailures = 0;
            return Response->ErrorCode ? NULL : (PVOID)Response;
        }

        KeStallExecutionProcessor(HWRM_POLL_US);
        Polls++;
    }

    BnxtHwrmFailures++;
    return NULL;
}

PVOID
NTAPI
BnxtHwrmSend(
    _Inout_ PBNXT_ADAPTER Adapter,
    _Inout_updates_bytes_(Size) PVOID Request,
    _In_ ULONG Size)
{
    if (!BnxtHwrmPost(Adapter, Request, Size))
        return NULL;

    return BnxtHwrmWait(Adapter, Request);
}

/* Sends a command whose only argument follows the header */
PVOID
NTAPI
BnxtHwrmCommand(
    _Inout_ PBNXT_ADAPTER Adapter,
    _In_ USHORT ReqType,
    _In_ ULONG64 Argument)
{
    HWRM_SMALL_INPUT Request;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Header.ReqType = ReqType;
    Request.Id64 = Argument;
    return BnxtHwrmSend(Adapter, &Request, sizeof(Request));
}

/* FUNCTION SETUP *************************************************************/

BOOLEAN
NTAPI
BnxtHwrmGetVersion(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    HWRM_SMALL_INPUT Request;
    PHWRM_VER_GET_OUTPUT Response;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Header.ReqType = HWRM_VER_GET;
    Request.Version.Major = HWRM_INTF_MAJOR;
    Request.Version.Minor = HWRM_INTF_MINOR;
    Request.Version.Update = HWRM_INTF_UPDATE;

    Response = BnxtHwrmSend(Adapter, &Request, sizeof(Request));
    if (Response == NULL || (UCHAR)Response->IntfMajor > HWRM_INTF_MAJOR_MAX)
        return FALSE;

    BnxtHwrmTimeout = Response->DefReqTimeout;
    if (Response->DevCapsCfg & VER_GET_DEV_CAPS_SHORT_CMD_SUPPORTED)
        Adapter->HwrmShortFlags |= BNXT_HWRM_SHORT_SUPPORTED;
    if (Response->DevCapsCfg & VER_GET_DEV_CAPS_SHORT_CMD_REQUIRED)
        Adapter->HwrmShortFlags |= BNXT_HWRM_SHORT_REQUIRED;

    Adapter->MaxReqLength = Response->MaxExtReqLen;
    return TRUE;
}

PVOID
NTAPI
BnxtHwrmFuncReset(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    HWRM_SMALL_INPUT Request;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Header.ReqType = HWRM_FUNC_RESET;
    if (!(Adapter->FuncFlags & BNXT_FUNC_VF))
        Request.Reset.Level = FUNC_RESET_LEVEL_RESETME;

    return BnxtHwrmSend(Adapter, &Request, sizeof(Request));
}

BOOLEAN
NTAPI
BnxtHwrmFuncQcfg(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    PHWRM_FUNC_QCFG_OUTPUT Response;

    Response = BnxtHwrmCommand(Adapter, HWRM_FUNC_QCFG, HWRM_NA_SIGNATURE);
    if (Response == NULL)
        return FALSE;

    if (Response->Flags & FUNC_QCFG_FLAGS_MULTI_HOST)
        Adapter->FuncFlags |= BNXT_FUNC_MULTI_HOST;
    if (Response->Partition & 0x2)
        Adapter->FuncFlags |= BNXT_FUNC_PARTITION_A;
    if (Response->Partition & 0x5)
        Adapter->FuncFlags |= BNXT_FUNC_PARTITION_B;

    /* A restricted function is refused, except on device 1812 */
    if (Adapter->Restricted && Adapter->DeviceId != 0x1812 && Response->Restricted)
        return FALSE;

    Adapter->PfIndex = Response->PciId & 0xF;
    if (Adapter->FuncFlags & BNXT_FUNC_VF)
    {
        Adapter->Fid = Response->Fid;
        Adapter->PortId = Response->PortId;
        Adapter->Vlan = Response->Vlan;
        RtlCopyMemory(Adapter->PermanentMac, Response->MacAddress, sizeof(Adapter->PermanentMac));
    }

    return TRUE;
}

BOOLEAN
NTAPI
BnxtHwrmDriverRegister(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    HWRM_FUNC_DRV_RGTR_INPUT Request;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Header.ReqType = HWRM_FUNC_DRV_RGTR;
    Request.Flags = FUNC_DRV_RGTR_FLAGS_16BIT_VER_MODE;
    if (Adapter->FuncFlags & BNXT_FUNC_PARTITION_B)
        Request.Flags |= FUNC_DRV_RGTR_FLAGS_EXTRA;

    Request.Enables = FUNC_DRV_RGTR_ENABLES;
    Request.OsType = FUNC_DRV_RGTR_OS_TYPE_UEFI;
    Request.AsyncEventForward[0] = FUNC_DRV_RGTR_ASYNC_LINK_STATUS;
    Request.VerMajor = FUNC_DRV_RGTR_VER_MAJOR;
    Request.VerMinor = FUNC_DRV_RGTR_VER_MINOR;
    Request.VerUpdate = FUNC_DRV_RGTR_VER_UPDATE;

    return BnxtHwrmSend(Adapter, &Request, sizeof(Request)) != NULL;
}

BOOLEAN
NTAPI
BnxtHwrmDriverUnregister(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    return BnxtHwrmCommand(Adapter, HWRM_FUNC_DRV_UNRGTR, FUNC_DRV_UNRGTR_PREPARE_FOR_SHUTDOWN) != NULL;
}

BOOLEAN
NTAPI
BnxtHwrmErrorRecoveryQcfg(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    PHWRM_ERROR_RECOVERY_QCFG_OUTPUT Response;

    Response = BnxtHwrmCommand(Adapter, HWRM_ERROR_RECOVERY_QCFG, 0);
    if (Response == NULL)
        return FALSE;

    Adapter->MaxBailoutTime = Response->MaxBailoutTimeAfterReset;
    Adapter->FwHealthReg = Response->FwHealthStatusReg;
    Adapter->ResetInProgressReg = Response->ResetInProgressReg;
    Adapter->ResetInProgressMask = Response->ResetInProgressRegMask;
    return TRUE;
}

PVOID
NTAPI
BnxtHwrmQueuePortConfig(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    return BnxtHwrmCommand(Adapter, HWRM_QUEUE_QPORTCFG, 0);
}

BOOLEAN
NTAPI
BnxtHwrmBackingStore(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    HWRM_FUNC_BACKING_STORE_CFG_INPUT Request;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Header.ReqType = HWRM_FUNC_BACKING_STORE_CFG;
    Request.Flags = FUNC_BACKING_STORE_CFG_PREBOOT_MODE;
    return BnxtHwrmSend(Adapter, &Request, sizeof(Request)) != NULL;
}

/* Windows looks at the response page itself here, whatever the wait said */
VOID
NTAPI
BnxtHwrmResourceQcaps(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    PHWRM_FUNC_RESOURCE_QCAPS_OUTPUT Response = Adapter->Response.Virtual;
    HWRM_SMALL_INPUT Request;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Header.ReqType = HWRM_FUNC_RESOURCE_QCAPS;
    Request.Id16 = HWRM_NA_SIGNATURE;
    if (!BnxtHwrmPost(Adapter, &Request, sizeof(Request)))
        return;

    BnxtHwrmWait(Adapter, &Request.Header);
    if (Response->Header.ErrorCode != 0)
        return;

    Adapter->FuncFlags |= BNXT_FUNC_RESOURCES_KNOWN;
    Adapter->NumCmplRings = min(Response->MinCmplRings, 1);
    Adapter->NumTxRings = min(Response->MinTxRings, 1);
    Adapter->NumRxRings = min(Response->MinRxRings, 1);
    Adapter->NumHwRingGroups = min(Response->MinHwRingGroups, 1);
    Adapter->NumStatCtxs = min(Response->MinStatCtx, 1);
}

BOOLEAN
NTAPI
BnxtHwrmFuncConfig(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    HWRM_FUNC_CFG_INPUT Request;

    if (Adapter->FuncFlags & BNXT_FUNC_VF)
        return TRUE;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Header.ReqType = HWRM_FUNC_CFG;
    Request.Fid = HWRM_NA_SIGNATURE;

    if (Adapter->FuncFlags & BNXT_FUNC_RESOURCES_KNOWN)
    {
        Request.Enables = FUNC_CFG_ENABLES_RESOURCES;
        Request.NumCmplRings = Adapter->NumCmplRings;
        Request.NumTxRings = Adapter->NumTxRings;
        Request.NumRxRings = Adapter->NumRxRings;
        Request.NumStatCtxs = Adapter->NumStatCtxs;
        Request.NumHwRingGroups = Adapter->NumHwRingGroups;
    }

    if (Adapter->ChipFlags & BNXT_CHIP_P5_PLUS)
    {
        Request.NumMsix = 1;
        Request.NumVnics = 1;
        Request.Enables |= FUNC_CFG_ENABLES_P5;
        if (Adapter->ChipFlags & BNXT_CHIP_NQ_COMPLETIONS)
            Request.Flags = FUNC_CFG_FLAGS_P5_RINGS;
    }

    return BnxtHwrmSend(Adapter, &Request, sizeof(Request)) != NULL;
}

/* Reads one NVM option into the scratch page, which the caller then parses */
static
BOOLEAN
BnxtHwrmReadNvm(
    _Inout_ PBNXT_ADAPTER Adapter,
    _In_ USHORT Option,
    _In_ USHORT Bits,
    _In_ USHORT Index)
{
    HWRM_NVM_GET_VARIABLE_INPUT Request;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Header.ReqType = HWRM_NVM_GET_VARIABLE;
    Request.DestDataAddr = Adapter->Scratch.Physical.QuadPart;
    Request.DataLen = Bits;
    Request.OptionNum = Option;
    Request.Dimensions = 1;
    Request.Index[0] = Index;
    return BnxtHwrmSend(Adapter, &Request, sizeof(Request)) != NULL;
}

/**
 * @brief Collects the port speeds and the NVM link, flow control and VLAN
 * settings.
 */
BOOLEAN
NTAPI
BnxtHwrmManufacturingInfo(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    static const struct
    {
        USHORT Speeds;
        USHORT Mask;
    } SpeedMap[] =
    {
        { 0x0001, BNXT_PHY_SPEED_100M },
        { 0x0002, BNXT_PHY_SPEED_100M },
        { 0x0004, BNXT_PHY_SPEED_1G },
        { 0x0008, BNXT_PHY_SPEED_1G },
        { 0x0040, BNXT_PHY_SPEED_10G },
        { 0x0100, BNXT_PHY_SPEED_25G },
        { 0x0200, BNXT_PHY_SPEED_40G },
        { 0x0400, BNXT_PHY_SPEED_50G },
        { 0x0800, BNXT_PHY_SPEED_100G }
    };
    volatile ULONG *Data = Adapter->Scratch.Virtual;
    PHWRM_FUNC_QCFG_OUTPUT Qcfg;
    PHWRM_PORT_PHY_QCFG_OUTPUT Phy;
    ULONG Index;

    Qcfg = BnxtHwrmCommand(Adapter, HWRM_FUNC_QCFG, HWRM_NA_SIGNATURE);
    if (Qcfg == NULL)
        return FALSE;

    if (Qcfg->Flags & FUNC_QCFG_FLAGS_PREBOOT_LEGACY_L2_RINGS)
        Adapter->FuncFlags |= BNXT_FUNC_LEGACY_RINGS;

    if (Adapter->FuncFlags & BNXT_FUNC_VF)
        return TRUE;

    Phy = BnxtHwrmCommand(Adapter, HWRM_PORT_PHY_QCFG, 0);
    if (Phy == NULL)
        return FALSE;

    for (Index = 0; Index < RTL_NUMBER_OF(SpeedMap); Index++)
    {
        if (Phy->SupportSpeeds & SpeedMap[Index].Speeds)
            Adapter->SpeedMask |= SpeedMap[Index].Mask;
    }

    if (BnxtHwrmReadNvm(Adapter, NVM_OPTION_LINK_0, 4, Adapter->PortId))
        Adapter->LinkConfig = *Data & 0xF;

    *Data = 0;
    if (BnxtHwrmReadNvm(Adapter, NVM_OPTION_LINK_SPEED, 4, Adapter->PortId))
        Adapter->LinkConfig |= (*Data & 0xF) << 7;

    *Data = 0;
    if (BnxtHwrmReadNvm(Adapter, NVM_OPTION_LINK_2, 4, Adapter->PortId))
        Adapter->LinkConfig |= (*Data & 0xF) << 16;

    *Data = 0;
    if (BnxtHwrmReadNvm(Adapter, NVM_OPTION_LINK_3, 1, Adapter->PortId))
        Adapter->LinkConfig |= (*Data & 0x1) << 25;

    *Data = 0;
    if (BnxtHwrmReadNvm(Adapter, NVM_OPTION_FLOW_CONTROL, 3, Adapter->PortId))
        Adapter->LinkConfig |= (*Data & 0x7) << 4;

    *Data = 0;
    if (BnxtHwrmReadNvm(Adapter, NVM_OPTION_VLAN_ENABLE, 1, Adapter->PfIndex))
        Adapter->VlanConfig = (*Data & 0x1) << 16;

    *Data = 0;
    if (BnxtHwrmReadNvm(Adapter, NVM_OPTION_VLAN_ID, 16, Adapter->PfIndex))
        Adapter->VlanConfig |= *(volatile USHORT *)Data;

    return TRUE;
}

/* LINK ***********************************************************************/

BOOLEAN
NTAPI
BnxtHwrmPortPhyQcfg(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    PHWRM_PORT_PHY_QCFG_OUTPUT Response;

    Adapter->LinkState = BNXT_LINK_DOWN;
    Response = BnxtHwrmCommand(Adapter, HWRM_PORT_PHY_QCFG, 0);
    if (Response == NULL)
        return FALSE;

    if (Response->Link == PORT_PHY_QCFG_LINK_LINK)
        Adapter->LinkState = BNXT_LINK_UP;

    return TRUE;
}

/* Forces the NVM speed when one is set, else autonegotiates every speed */
VOID
NTAPI
BnxtHwrmPortPhyConfig(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    static const USHORT ForcedSpeeds[] = { 10, 0, 0, 100, 0, 250, 400, 500, 1000 };
    static const UCHAR PauseModes[] = { PORT_PHY_CFG_AUTO_PAUSE_DEFAULT, 1, 2, 3 };
    HWRM_PORT_PHY_CFG_INPUT Request;
    UCHAR Speed = Adapter->SpeedSetting;
    USHORT Mask = Adapter->SpeedMask;
    ULONG Pause;

    if (((Adapter->FuncFlags & (BNXT_FUNC_PARTITION_A | BNXT_FUNC_MULTI_HOST | BNXT_FUNC_PARTITION_B)) &&
         !(Adapter->PhyFlags & PORT_PHY_QCAPS_FLAGS_FORCE_ALLOWED)) ||
        (Adapter->FuncFlags & BNXT_FUNC_VF))
    {
        return;
    }

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Header.ReqType = HWRM_PORT_PHY_CFG;
    Request.PortId = Adapter->PortId;
    Request.Flags = PORT_PHY_CFG_FLAGS_RESET_PHY | PORT_PHY_CFG_FLAGS_FORCE;

    if (Speed >= BNXT_SPEED_1G && Speed <= BNXT_SPEED_100G &&
        ForcedSpeeds[Speed - BNXT_SPEED_1G] != 0)
    {
        Request.ForceLinkSpeed = ForcedSpeeds[Speed - BNXT_SPEED_1G];
    }
    else if (Speed >= BNXT_SPEED_PAM4_FIRST && Speed <= BNXT_SPEED_PAM4_LAST)
    {
        Request.Enables = PORT_PHY_CFG_ENABLES_FORCE_PAM4;
    }
    else
    {
        Request.Flags = PORT_PHY_CFG_FLAGS_RESET_PHY;
        Request.Enables = PORT_PHY_CFG_ENABLES_AUTO;
        Request.AutoMode = PORT_PHY_CFG_AUTO_MODE_SPEED_MASK;
        Request.AutoDuplex = PORT_PHY_CFG_AUTO_DUPLEX_BOTH;

        Pause = (Adapter->LinkConfig >> 4) & 0x7;
        Request.AutoPause = Pause < RTL_NUMBER_OF(PauseModes) ? PauseModes[Pause] : 0;

        /* Translate the kept speed bits back into the HWRM speed mask */
        if (Mask & BNXT_PHY_SPEED_100M)
            Request.AutoLinkSpeedMask |= 0x0002;
        if (Mask & BNXT_PHY_SPEED_1G)
            Request.AutoLinkSpeedMask |= 0x0008;
        if (Mask & BNXT_PHY_SPEED_10G)
            Request.AutoLinkSpeedMask |= 0x0040;
        if (Mask & BNXT_PHY_SPEED_25G)
            Request.AutoLinkSpeedMask |= 0x0100;
        if (Mask & BNXT_PHY_SPEED_40G)
            Request.AutoLinkSpeedMask |= 0x0200;
        if (Mask & BNXT_PHY_SPEED_50G)
            Request.AutoLinkSpeedMask |= 0x0400;
        if (Mask & BNXT_PHY_SPEED_100G)
            Request.AutoLinkSpeedMask |= 0x0800;
    }

    if (Adapter->ChipFlags & BNXT_CHIP_P5_PLUS)
        Request.Enables |= PORT_PHY_CFG_ENABLES_P5;

    BnxtHwrmSend(Adapter, &Request, sizeof(Request));
}

/* RINGS AND FILTERS **********************************************************/

BOOLEAN
NTAPI
BnxtHwrmRingAlloc(
    _Inout_ PBNXT_ADAPTER Adapter,
    _In_ UCHAR RingType)
{
    BOOLEAN P5 = (Adapter->ChipFlags & BNXT_CHIP_P5_PLUS) != 0;
    HWRM_RING_ALLOC_INPUT Request;
    PHWRM_ID_OUTPUT Response;
    PUSHORT RingId;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Header.ReqType = HWRM_RING_ALLOC;
    Request.RingType = RingType;
    Request.PageSize = RING_ALLOC_PAGE_SIZE;
    Request.InterruptMode = RING_ALLOC_INT_MODE_POLL;

    switch (RingType)
    {
        case RING_ALLOC_TYPE_NQ:
            if (P5)
                Request.Enables = RING_ALLOC_ENABLES_NQ_RING_ID_VALID;
            Request.PageTableAddr = Adapter->Nq.Ring.Physical.QuadPart;
            Request.PageSize = RING_ALLOC_NQ_PAGE_SIZE;
            Request.Length = Adapter->Nq.Size;
            Request.LogicalId = HWRM_NA_SIGNATURE;
            if (Adapter->ChipFlags & BNXT_CHIP_P7)
                Request.InterruptMode = RING_ALLOC_INT_MODE_MSIX;
            RingId = &Adapter->Nq.RingId;
            break;

        case RING_ALLOC_TYPE_L2_CMPL:
            if (P5)
            {
                Request.Enables = RING_ALLOC_ENABLES_NQ_RING_ID_VALID;
                Request.NqRingId = Adapter->Nq.RingId;
                Request.CqHandle = Adapter->Nq.RingId;
            }
            Request.PageTableAddr = Adapter->Cmpl.Ring.Physical.QuadPart;
            Request.Length = Adapter->Cmpl.Size;
            RingId = &Adapter->Cmpl.RingId;
            break;

        case RING_ALLOC_TYPE_TX:
            Request.PageTableAddr = Adapter->Tx.Ring.Physical.QuadPart;
            Request.Length = Adapter->Tx.Size;
            Request.StatCtxId = Adapter->StatCtxId;
            Request.QueueId = Adapter->QueueId;
            if (Adapter->ChipFlags & BNXT_CHIP_NQ_COMPLETIONS)
                Request.CmplRingId = Adapter->Nq.RingId;
            else
                Request.CmplRingId = Adapter->Cmpl.RingId;
            RingId = &Adapter->Tx.RingId;
            break;

        default:
            Request.PageTableAddr = Adapter->Rx.Ring.Physical.QuadPart;
            Request.Length = Adapter->Rx.Size;
            if (P5)
            {
                Request.Enables = RING_ALLOC_ENABLES_RX_BUF_SIZE_VALID;
                Request.StatCtxId = Adapter->StatCtxId;
                Request.QueueId = Adapter->QueueId;
                Request.RxBufferSize = BNXT_BUFFER_SIZE;
            }
            RingId = &Adapter->Rx.RingId;
            break;
    }

    Response = BnxtHwrmSend(Adapter, &Request, sizeof(Request));
    if (Response == NULL)
        return FALSE;

    *RingId = Response->Id16;
    return TRUE;
}

PVOID
NTAPI
BnxtHwrmRingFree(
    _Inout_ PBNXT_ADAPTER Adapter,
    _In_ UCHAR RingType,
    _In_ USHORT RingId)
{
    HWRM_RING_FREE_INPUT Request;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Header.ReqType = HWRM_RING_FREE;
    Request.RingType = RingType;
    Request.RingId = RingId;
    return BnxtHwrmSend(Adapter, &Request, sizeof(Request));
}

/* Frees every ring and the statistics context; TRUE when all of it went */
BOOLEAN
NTAPI
BnxtHwrmFreeRings(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    BOOLEAN Success = TRUE;

    if (!(Adapter->ChipFlags & BNXT_CHIP_P5_PLUS) &&
        BnxtHwrmCommand(Adapter, HWRM_RING_GRP_FREE, Adapter->RingGroupId) == NULL)
    {
        Success = FALSE;
    }

    if (BnxtHwrmRingFree(Adapter, RING_ALLOC_TYPE_RX, Adapter->Rx.RingId) == NULL)
        Success = FALSE;

    if (BnxtHwrmRingFree(Adapter, RING_ALLOC_TYPE_TX, Adapter->Tx.RingId) == NULL)
        Success = FALSE;

    if (!(Adapter->ChipFlags & BNXT_CHIP_NQ_COMPLETIONS) &&
        BnxtHwrmRingFree(Adapter, RING_ALLOC_TYPE_L2_CMPL, Adapter->Cmpl.RingId) == NULL)
    {
        Success = FALSE;
    }

    if ((Adapter->ChipFlags & BNXT_CHIP_P5_PLUS) &&
        BnxtHwrmRingFree(Adapter, RING_ALLOC_TYPE_NQ, Adapter->Nq.RingId) == NULL)
    {
        Success = FALSE;
    }

    if (BnxtHwrmCommand(Adapter, HWRM_STAT_CTX_FREE, Adapter->StatCtxId) == NULL)
        Success = FALSE;

    return Success;
}

PVOID
NTAPI
BnxtHwrmStatCtxAlloc(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    HWRM_STAT_CTX_ALLOC_INPUT Request;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Header.ReqType = HWRM_STAT_CTX_ALLOC;
    return BnxtHwrmSend(Adapter, &Request, sizeof(Request));
}

PVOID
NTAPI
BnxtHwrmRingGroupAlloc(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    HWRM_SMALL_INPUT Request;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Header.ReqType = HWRM_RING_GRP_ALLOC;
    Request.RingGroup.Cr = Adapter->Cmpl.RingId;
    Request.RingGroup.Rr = Adapter->Rx.RingId;
    Request.RingGroup.Ar = HWRM_NA_SIGNATURE;
    Request.RingGroup.Sc = (USHORT)Adapter->StatCtxId;
    return BnxtHwrmSend(Adapter, &Request, sizeof(Request));
}

/* The ring that takes async events: the notification ring on P5 parts */
static
USHORT
BnxtAsyncRing(
    _In_ PBNXT_ADAPTER Adapter)
{
    if (Adapter->ChipFlags & BNXT_CHIP_P5_PLUS)
        return Adapter->Nq.RingId;

    return Adapter->Cmpl.RingId;
}

PVOID
NTAPI
BnxtHwrmFuncVfConfig(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    HWRM_FUNC_VF_CFG_INPUT Request;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Header.ReqType = HWRM_FUNC_VF_CFG;
    Request.Enables = FUNC_VF_CFG_ENABLES_ASYNC_EVENT_CR;
    Request.Mtu = Adapter->Mtu;
    Request.GuestVlan = Adapter->Vlan;
    Request.AsyncEventCr = BnxtAsyncRing(Adapter);
    RtlCopyMemory(Request.DefaultMac, Adapter->PermanentMac, sizeof(Request.DefaultMac));
    return BnxtHwrmSend(Adapter, &Request, sizeof(Request));
}

BOOLEAN
NTAPI
BnxtHwrmSetAsyncEventCr(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    HWRM_FUNC_CFG_INPUT Request;

    if (Adapter->FuncFlags & BNXT_FUNC_VF)
        return TRUE;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Header.ReqType = HWRM_FUNC_CFG;
    Request.Fid = HWRM_NA_SIGNATURE;
    Request.Enables = FUNC_CFG_ENABLES_ASYNC_EVENT_CR;
    Request.AsyncEventCr = BnxtAsyncRing(Adapter);
    if ((Adapter->ChipFlags & BNXT_CHIP_P5_PLUS) && (Adapter->ChipFlags & BNXT_CHIP_NQ_COMPLETIONS))
        Request.Flags = FUNC_CFG_FLAGS_P5_RINGS;

    return BnxtHwrmSend(Adapter, &Request, sizeof(Request)) != NULL;
}

BOOLEAN
NTAPI
BnxtHwrmVnicConfig(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    HWRM_VNIC_CFG_INPUT Request;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Header.ReqType = HWRM_VNIC_CFG;
    Request.Flags = VNIC_CFG_FLAGS_VLAN_STRIP_MODE;
    Request.VnicId = (USHORT)Adapter->VnicId;
    Request.Mru = Adapter->Mtu;

    if (Adapter->ChipFlags & BNXT_CHIP_P5_PLUS)
    {
        Request.Enables = VNIC_CFG_ENABLES_P5;
        Request.DefaultRxRingId = Adapter->Rx.RingId;
        if (Adapter->ChipFlags & BNXT_CHIP_P7)
            Request.DefaultCmplRingId = Adapter->Cmpl.RingId;
        else
            Request.DefaultCmplRingId = Adapter->Nq.RingId;
    }
    else
    {
        Request.Enables = VNIC_CFG_ENABLES_LEGACY;
        Request.DefaultRingGroup = (USHORT)Adapter->RingGroupId;
    }

    return BnxtHwrmSend(Adapter, &Request, sizeof(Request)) != NULL;
}

BOOLEAN
NTAPI
BnxtHwrmL2FilterAlloc(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    HWRM_CFA_L2_FILTER_ALLOC_INPUT Request;
    PHWRM_ID_OUTPUT Response;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Header.ReqType = HWRM_CFA_L2_FILTER_ALLOC;
    Request.Enables = CFA_L2_FILTER_ALLOC_ENABLES;
    RtlCopyMemory(Request.L2Addr, Adapter->PermanentMac, sizeof(Request.L2Addr));
    RtlFillMemory(Request.L2AddrMask, sizeof(Request.L2AddrMask), 0xFF);
    Request.SrcId = Adapter->PortId;
    Request.DstId = (USHORT)Adapter->VnicId;

    /* A virtual function matches its outer address, a physical one its own */
    if (Adapter->FuncFlags & BNXT_FUNC_VF)
    {
        Request.Flags = CFA_L2_FILTER_ALLOC_FLAGS_VF;
    }
    else
    {
        Request.Flags = CFA_L2_FILTER_ALLOC_FLAGS_PATH_RX;
        RtlCopyMemory(Request.TunnelL2Addr, Adapter->PermanentMac, sizeof(Request.TunnelL2Addr));
        RtlFillMemory(Request.TunnelL2AddrMask, sizeof(Request.TunnelL2AddrMask), 0xFF);
    }

    Response = BnxtHwrmSend(Adapter, &Request, sizeof(Request));
    if (Response == NULL)
        return FALSE;

    Adapter->L2FilterId = Response->Id64;
    return TRUE;
}

PVOID
NTAPI
BnxtHwrmL2FilterFree(
    _Inout_ PBNXT_ADAPTER Adapter)
{
    return BnxtHwrmCommand(Adapter, HWRM_CFA_L2_FILTER_FREE, Adapter->L2FilterId);
}

BOOLEAN
NTAPI
BnxtHwrmSetRxMask(
    _Inout_ PBNXT_ADAPTER Adapter,
    _In_ ULONG RxMask)
{
    HWRM_CFA_L2_SET_RX_MASK_INPUT Request;

    Adapter->RxMask = RxMask;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Header.ReqType = HWRM_CFA_L2_SET_RX_MASK;
    Request.VnicId = Adapter->VnicId;

    if (RxMask)
    {
        if (RxMask & BNXT_RX_MCAST_LIST)
            Request.Mask |= CFA_L2_SET_RX_MASK_MCAST;
        if (RxMask & BNXT_RX_ALL_MCAST)
            Request.Mask |= CFA_L2_SET_RX_MASK_ALL_MCAST;
        if (RxMask & BNXT_RX_PROMISCUOUS)
            Request.Mask |= CFA_L2_SET_RX_MASK_PROMISCUOUS;
    }

    if (RxMask & BNXT_RX_BROADCAST)
        Request.Mask |= CFA_L2_SET_RX_MASK_BCAST;

    /* The front end never hands over a multicast list, so the table is empty */
    Request.McTableAddr = Adapter->Scratch.Physical.QuadPart;
    return BnxtHwrmSend(Adapter, &Request, sizeof(Request)) != NULL;
}
