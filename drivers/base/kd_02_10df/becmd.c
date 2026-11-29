/*
 * PROJECT:     ReactOS Emulex OneConnect KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Firmware bootstrap and mailbox commands
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdemulex.h"

/* Endianness markers the firmware expects around a driver session */
static const UCHAR BeInitSignature[8] = { 0xFF, 0x12, 0x34, 0xFF, 0xFF, 0x56, 0x78, 0xFF };
static const UCHAR BeCleanSignature[8] = { 0xFF, 0xAA, 0xBB, 0xFF, 0xFF, 0xCC, 0xDD, 0xFF };

/* Link speed codes from the link status query, in Mbps */
static const ULONG BeLinkSpeeds[] = { 0, 10, 100, 1000, 10000, 20000, 25000, 40000, 100000 };

/* FIRMWARE STATE *************************************************************/

BOOLEAN
NTAPI
BeUeDetected(
    _In_ PBE_ADAPTER Adapter)
{
    ULONG Low;
    ULONG High;
    ULONG LowMask;
    ULONG HighMask;

    Low = BeReadCsr(Adapter, BE_CSR_UE_STATUS_LOW);
    High = BeReadCsr(Adapter, BE_CSR_UE_STATUS_HIGH);
    LowMask = BeReadCsr(Adapter, BE_CSR_UE_MASK_LOW);
    HighMask = BeReadCsr(Adapter, BE_CSR_UE_MASK_HIGH);

    return (Low & ~LowMask) != 0 || (High & ~HighMask) != 0;
}

static
BOOLEAN
BeUsesSliPort(
    _In_ PBE_ADAPTER Adapter)
{
    return BE_SLI_INTF_REV(Adapter->SliIntf) == BE_SLI_REV_4 &&
           BE_SLI_INTF_HINT1(Adapter->SliIntf) == BE_SLI_HINT1_SLIPORT;
}

/**
 * @brief Polls the SLI port status register of an if_type 2 function.
 *
 * @return STATUS_MORE_PROCESSING_REQUIRED when the port reports an error
 * that a reset can clear.
 */
static
NTSTATUS
BeWaitSliPortReady(
    _In_ PBE_ADAPTER Adapter,
    _In_ ULONG Budget)
{
    ULONG Status;

    if (BE_SLI_INTF_IF_TYPE(Adapter->SliIntf) != BE_SLI_IF_TYPE_2)
        return STATUS_IO_TIMEOUT;

    for (;;)
    {
        Status = BeReadCsr(Adapter, BE_CSR_SLIPORT_STATUS);
        if (Status & BE_SLIPORT_STATUS_RDY)
            return STATUS_SUCCESS;

        if ((Status & BE_SLIPORT_STATUS_ERR) && (Status & BE_SLIPORT_STATUS_RN))
            return STATUS_MORE_PROCESSING_REQUIRED;

        if (Budget != 0)
            KeStallExecutionProcessor(50);

        if ((Status & BE_SLIPORT_STATUS_ERR) || Budget == 0)
            return STATUS_IO_TIMEOUT;

        Budget--;
    }
}

static
NTSTATUS
BeWaitPostStage(
    _In_ PBE_ADAPTER Adapter,
    _In_ ULONG Offset)
{
    ULONG Budget;
    ULONG Stage;

    for (Budget = BE_POST_TIMEOUT; ; Budget--)
    {
        Stage = BeReadCsr(Adapter, Offset);
        if ((Stage & BE_POST_STAGE_MASK) == BE_POST_STAGE_ARMFW_READY)
            return STATUS_SUCCESS;

        if (Budget != 0)
            KeStallExecutionProcessor(50);

        if ((Stage & BE_POST_ERROR) || Budget == 0)
            return STATUS_IO_TIMEOUT;
    }
}

NTSTATUS
NTAPI
BeWaitForFirmware(
    _In_ PBE_ADAPTER Adapter)
{
    NTSTATUS Status;

    if (BeUsesSliPort(Adapter))
    {
        Status = BeWaitSliPortReady(Adapter, BE_POST_TIMEOUT);
        if (Status == STATUS_MORE_PROCESSING_REQUIRED)
            return STATUS_SUCCESS;
        return Status;
    }

    return BeWaitPostStage(Adapter,
                           Adapter->Chip >= BE_CHIP_SKYHAWK ? BE_CSR_SEMAPHORE_SH
                                                            : BE_CSR_SEMAPHORE_BE);
}

/* MAILBOX ********************************************************************/

VOID
NTAPI
BeMailboxInit(
    _Out_ PBE_MAILBOX Mailbox,
    _In_ PBE_ADAPTER Adapter)
{
    Mailbox->Adapter = Adapter;
    Mailbox->Doorbell = (PULONG)(Adapter->Doorbells + BE_DB_MBOX);
}

static
NTSTATUS
BeMailboxAcquire(
    _In_ PBE_ADAPTER Adapter,
    _Out_ PBE_WRB *Wrb)
{
    PBE_MAILBOX Mailbox = &Adapter->Mailbox;

    if (Mailbox->Wrb == NULL || Mailbox->Doorbell == NULL)
        return STATUS_UNSUCCESSFUL;

    RtlZeroMemory(Mailbox->Wrb, sizeof(*Mailbox->Wrb));
    *Wrb = Mailbox->Wrb;
    return STATUS_SUCCESS;
}

/**
 * @brief Waits for the mailbox doorbell ready bit.
 *
 * The budget is shared by all three waits of one mailbox post.
 */
static
NTSTATUS
BeMailboxWait(
    _In_ PBE_MAILBOX Mailbox,
    _Inout_ PULONG Budget)
{
    ULONG Value;

    while (!BeUeDetected(Mailbox->Adapter))
    {
        Value = READ_REGISTER_ULONG(Mailbox->Doorbell);
        if (Value != 0xFFFFFFFF)
        {
            if (Value & BE_MBOX_DB_READY)
                return STATUS_SUCCESS;

            if (*Budget != 0)
                KeStallExecutionProcessor(1);
        }

        if (*Budget == 0)
            return STATUS_IO_TIMEOUT;

        (*Budget)--;
    }

    return STATUS_ACCESS_VIOLATION;
}

static
NTSTATUS
BeMailboxPost(
    _In_ PBE_MAILBOX Mailbox,
    _In_ ULONG Timeout)
{
    ULONG64 Address;
    NTSTATUS Status;

    Address = KdGetPhysicalAddress(Mailbox->Wrb).QuadPart;

    Status = BeMailboxWait(Mailbox, &Timeout);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Address bits 63:34 first, then bits 33:4 */
    WRITE_REGISTER_ULONG(Mailbox->Doorbell, ((ULONG)(Address >> 34) << 2) | BE_MBOX_DB_HI);
    Status = BeMailboxWait(Mailbox, &Timeout);
    if (!NT_SUCCESS(Status))
        return Status;

    WRITE_REGISTER_ULONG(Mailbox->Doorbell, (ULONG)(Address >> 4) << 2);
    return BeMailboxWait(Mailbox, &Timeout);
}

/**
 * @brief Fills in an embedded command header.
 *
 * A zero request length leaves the WRB payload length at zero too.
 */
static
VOID
BeBuildCommand(
    _In_ PBE_ADAPTER Adapter,
    _Inout_ PBE_WRB Wrb,
    _In_ UCHAR Subsystem,
    _In_ UCHAR Opcode,
    _In_ UCHAR Version,
    _In_ ULONG RequestLength)
{
    Wrb->Flags |= BE_WRB_EMBEDDED;
    if (RequestLength != 0)
        Wrb->PayloadLength = RequestLength + sizeof(Wrb->Header);

    Wrb->Header.Timeout = 0;
    Wrb->Header.Domain = 0;
    Wrb->Header.Port = Adapter->Port;
    Wrb->Header.RequestLength = RequestLength;
    Wrb->Header.Opcode = Opcode;
    Wrb->Header.Subsystem = Subsystem;
    Wrb->Header.Version = Version;
}

static
NTSTATUS
BeIssueCommand(
    _In_ PBE_ADAPTER Adapter,
    _In_ PBE_WRB Wrb,
    _In_ ULONG Timeout)
{
    NTSTATUS Status;

    Status = BeMailboxPost(&Adapter->Mailbox, Timeout);
    if (NT_SUCCESS(Status) && Wrb->Header.Status != 0)
        Status = STATUS_UNSUCCESSFUL;

    return Status;
}

/**
 * @brief Runs a command that has no request body and copies out its reply.
 */
static
NTSTATUS
BeQuery(
    _In_ PBE_ADAPTER Adapter,
    _In_ UCHAR Opcode,
    _In_ UCHAR Version,
    _In_ ULONG Length,
    _Out_writes_bytes_(Length) PVOID Response)
{
    PBE_WRB Wrb;
    NTSTATUS Status;

    Status = BeMailboxAcquire(Adapter, &Wrb);
    if (!NT_SUCCESS(Status))
        return Status;

    BeBuildCommand(Adapter, Wrb, BE_SUBSYS_COMMON, Opcode, Version, Length);
    Status = BeIssueCommand(Adapter, Wrb, BE_MBOX_TIMEOUT);
    if (NT_SUCCESS(Status))
        RtlCopyMemory(Response, Wrb->Payload, Length);

    return Status;
}

static
NTSTATUS
BePostSignature(
    _In_ PBE_ADAPTER Adapter,
    _In_reads_(8) const UCHAR *Signature)
{
    PBE_WRB Wrb;
    NTSTATUS Status;

    Status = BeMailboxAcquire(Adapter, &Wrb);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlCopyMemory(Wrb, Signature, sizeof(BeInitSignature));
    return BeMailboxPost(&Adapter->Mailbox, BE_MBOX_TIMEOUT);
}

/* FUNCTION RESET *************************************************************/

static
NTSTATUS
BeResetFunction(
    _In_ PBE_ADAPTER Adapter)
{
    PBE_WRB Wrb;
    NTSTATUS Status;

    Status = BeMailboxAcquire(Adapter, &Wrb);
    if (!NT_SUCCESS(Status))
        return Status;

    BeBuildCommand(Adapter, Wrb, BE_SUBSYS_COMMON, BE_OP_COMMON_FUNCTION_RESET, 0, 0);
    return BeIssueCommand(Adapter, Wrb, BE_RESET_TIMEOUT);
}

static
NTSTATUS
BeResetSliPort(
    _In_ PBE_ADAPTER Adapter)
{
    NTSTATUS Status;

    Status = BeWaitSliPortReady(Adapter, BE_SLIPORT_RESET_TIMEOUT);
    if (Status != STATUS_SUCCESS && Status != STATUS_MORE_PROCESSING_REQUIRED)
        return Status;

    BeWriteCsr(Adapter, BE_CSR_SLIPORT_CONTROL, BE_SLIPORT_CONTROL_RESET);

    Status = BeWaitSliPortReady(Adapter, BE_POST_TIMEOUT);
    if (Status == STATUS_MORE_PROCESSING_REQUIRED)
        return STATUS_IO_TIMEOUT;
    return Status;
}

NTSTATUS
NTAPI
BeFunctionInit(
    _In_ PBE_ADAPTER Adapter)
{
    NTSTATUS Status;

    if (BeUsesSliPort(Adapter))
        return BeResetSliPort(Adapter);

    Status = BePostSignature(Adapter, BeInitSignature);
    if (!NT_SUCCESS(Status))
        return Status;

    return BeResetFunction(Adapter);
}

NTSTATUS
NTAPI
BeFunctionCleanup(
    _In_ PBE_ADAPTER Adapter)
{
    NTSTATUS Status;

    if (BeUsesSliPort(Adapter))
        return BeResetSliPort(Adapter);

    Status = BeResetFunction(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;

    return BePostSignature(Adapter, BeCleanSignature);
}

/* CONFIGURATION **************************************************************/

NTSTATUS
NTAPI
BeQueryFirmwareConfig(
    _In_ PBE_ADAPTER Adapter,
    _Out_ PBE_RSP_FW_CONFIG Config)
{
    return BeQuery(Adapter, BE_OP_COMMON_QUERY_FW_CONFIG, 0, sizeof(*Config), Config);
}

NTSTATUS
NTAPI
BeSetDriverCaps(
    _In_ PBE_ADAPTER Adapter,
    _In_ ULONG Caps)
{
    PBE_REQ_DRIVER_CAPS Request;
    PBE_WRB Wrb;
    NTSTATUS Status;

    Status = BeMailboxAcquire(Adapter, &Wrb);
    if (!NT_SUCCESS(Status))
        return Status;

    BeBuildCommand(Adapter, Wrb, BE_SUBSYS_COMMON, BE_OP_COMMON_SET_DRIVER_CAPS, 0, 220);
    Request = (PBE_REQ_DRIVER_CAPS)Wrb->Payload;
    Request->ValidCaps = Caps;
    Request->Caps = Caps;

    Status = BeMailboxPost(&Adapter->Mailbox, BE_MBOX_TIMEOUT);
    if (NT_SUCCESS(Status) && (Wrb->Header.Status & ~BE_STATUS_DRIVER_CAPS_PARTIAL) != 0)
        Status = STATUS_UNSUCCESSFUL;

    return Status;
}

NTSTATUS
NTAPI
BeQueryMacAddress(
    _In_ PBE_ADAPTER Adapter,
    _Out_ PBE_RSP_MAC_QUERY Mac)
{
    PBE_REQ_MAC_QUERY Request;
    PBE_WRB Wrb;
    NTSTATUS Status;

    Status = BeMailboxAcquire(Adapter, &Wrb);
    if (!NT_SUCCESS(Status))
        return Status;

    BeBuildCommand(Adapter, Wrb, BE_SUBSYS_COMMON, BE_OP_COMMON_MAC_QUERY, 0, 72);
    Request = (PBE_REQ_MAC_QUERY)Wrb->Payload;
    Request->Type = 1;
    Request->Permanent = 1;

    Status = BeIssueCommand(Adapter, Wrb, BE_MBOX_TIMEOUT);
    if (NT_SUCCESS(Status))
        RtlCopyMemory(Mac, Wrb->Payload, sizeof(*Mac));

    return Status;
}

/* LINK ***********************************************************************/

static
NTSTATUS
BeSetLinkSpeed(
    _In_ PBE_ADAPTER Adapter,
    _In_ UCHAR Version)
{
    PBE_REQ_LINK_SPEED_V0 Legacy;
    PBE_REQ_LINK_SPEED_V1 Request;
    PBE_WRB Wrb;
    NTSTATUS Status;

    Status = BeMailboxAcquire(Adapter, &Wrb);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Version == 0)
    {
        BeBuildCommand(Adapter, Wrb, BE_SUBSYS_COMMON, BE_OP_COMMON_SET_LINK_SPEED, 0, sizeof(*Legacy));
        Legacy = (PBE_REQ_LINK_SPEED_V0)Wrb->Payload;
        Legacy->Port = Adapter->Port;
        Legacy->Speed = BE_LINK_SPEED_AUTO_V0;
    }
    else
    {
        BeBuildCommand(Adapter, Wrb, BE_SUBSYS_COMMON, BE_OP_COMMON_SET_LINK_SPEED, 1, sizeof(*Request));
        Request = (PBE_REQ_LINK_SPEED_V1)Wrb->Payload;
        Request->Port = Adapter->Port;
        Request->Speed = BE_LINK_SPEED_AUTO_V1;
    }

    return BeIssueCommand(Adapter, Wrb, BE_MBOX_TIMEOUT);
}

/**
 * @brief Moves a 10GBASE-T port that came up above 1G back to autonegotiation.
 *
 * Tries the version 1 commands first and falls back to version 0.
 */
NTSTATUS
NTAPI
BeSetupPhy(
    _In_ PBE_ADAPTER Adapter)
{
    BE_RSP_PHY_DETAILS Phy;
    BE_RSP_LINK_STATUS Link;
    NTSTATUS Status;

    RtlZeroMemory(&Phy, sizeof(Phy));
    Status = BeQuery(Adapter, BE_OP_COMMON_GET_PHY_DETAILS, 1, sizeof(Phy), &Phy);
    if (NT_SUCCESS(Status))
    {
        if (Phy.InterfaceType != BE_PHY_INTERFACE_BASET_10G)
            return Status;

        RtlZeroMemory(&Link, sizeof(Link));
        Status = BeQuery(Adapter, BE_OP_COMMON_LINK_STATUS, 1, sizeof(Link), &Link);
        if (NT_SUCCESS(Status))
        {
            if (Link.MacSpeed <= BE_LINK_SPEED_1G)
                return Status;

            Status = BeSetLinkSpeed(Adapter, 1);
            if (NT_SUCCESS(Status))
                return Status;
        }
    }

    RtlZeroMemory(&Phy, sizeof(Phy));
    Status = BeQuery(Adapter, BE_OP_COMMON_GET_PHY_DETAILS, 0, sizeof(Phy), &Phy);
    if (!NT_SUCCESS(Status) || Phy.InterfaceType != BE_PHY_INTERFACE_BASET_10G)
        return Status;

    RtlZeroMemory(&Link, sizeof(Link));
    Status = BeQuery(Adapter, BE_OP_COMMON_LINK_STATUS, 0, sizeof(Link), &Link);
    if (NT_SUCCESS(Status) && Link.MacSpeed > BE_LINK_SPEED_1G)
        Status = BeSetLinkSpeed(Adapter, 0);

    return Status;
}

NTSTATUS
NTAPI
BeGetLinkState(
    _In_ PBE_ADAPTER Adapter,
    _Out_ PULONG Speed,
    _Out_ PULONG FullDuplex)
{
    BE_RSP_LINK_STATUS Link;
    NTSTATUS Status;
    LONG Version;

    for (Version = 1; Version >= 0; Version--)
    {
        RtlZeroMemory(&Link, sizeof(Link));
        Status = BeQuery(Adapter, BE_OP_COMMON_LINK_STATUS, (UCHAR)Version, sizeof(Link), &Link);
        if (!NT_SUCCESS(Status))
            continue;

        *FullDuplex = (Link.MacDuplex == BE_DUPLEX_FULL);
        if (Link.MacSpeed < RTL_NUMBER_OF(BeLinkSpeeds))
        {
            *Speed = BeLinkSpeeds[Link.MacSpeed];
            return Status;
        }

        Status = STATUS_INVALID_PARAMETER;
    }

    return Status;
}

/* INTERFACE AND QUEUES *******************************************************/

NTSTATUS
NTAPI
BeCreateInterface(
    _In_ PBE_ADAPTER Adapter,
    _In_ ULONG Flags,
    _Out_ PULONG InterfaceId)
{
    PBE_REQ_IF_CREATE Request;
    PBE_WRB Wrb;
    NTSTATUS Status;

    Status = BeMailboxAcquire(Adapter, &Wrb);
    if (!NT_SUCCESS(Status))
        return Status;

    BeBuildCommand(Adapter, Wrb, BE_SUBSYS_COMMON, BE_OP_COMMON_IF_CREATE, 0, sizeof(*Request));
    Request = (PBE_REQ_IF_CREATE)Wrb->Payload;
    Request->CapabilityFlags = Flags;
    Request->EnableFlags = Flags;
    RtlCopyMemory(Request->MacAddress, Adapter->KdNet->TargetMacAddress, sizeof(Request->MacAddress));

    Status = BeIssueCommand(Adapter, Wrb, BE_MBOX_TIMEOUT);
    if (NT_SUCCESS(Status))
        *InterfaceId = *(PULONG)Wrb->Payload;

    return Status;
}

VOID
NTAPI
BeDestroyInterface(
    _In_ PBE_ADAPTER Adapter,
    _In_ ULONG InterfaceId)
{
    PBE_WRB Wrb;

    if (!NT_SUCCESS(BeMailboxAcquire(Adapter, &Wrb)))
        return;

    BeBuildCommand(Adapter, Wrb, BE_SUBSYS_COMMON, BE_OP_COMMON_IF_DESTROY, 0, sizeof(ULONG));
    *(PULONG)Wrb->Payload = InterfaceId;
    BeMailboxPost(&Adapter->Mailbox, BE_MBOX_TIMEOUT);
}

VOID
NTAPI
BeDestroyQueue(
    _In_ PBE_ADAPTER Adapter,
    _In_ UCHAR Subsystem,
    _In_ UCHAR Opcode,
    _In_ USHORT Id)
{
    PBE_WRB Wrb;

    if (!NT_SUCCESS(BeMailboxAcquire(Adapter, &Wrb)))
        return;

    BeBuildCommand(Adapter, Wrb, Subsystem, Opcode, 0, sizeof(ULONG));
    *(PUSHORT)Wrb->Payload = Id;
    BeMailboxPost(&Adapter->Mailbox, BE_MBOX_TIMEOUT);
}

/**
 * @brief Lists the physical pages backing a ring.
 *
 * The first entry is the address of the ring itself, the rest are the
 * following page starts.
 */
static
UCHAR
BeFillPageList(
    _In_ PVOID Ring,
    _In_ SIZE_T Size,
    _Out_writes_(MaxPages) ULONG64 UNALIGNED *Pages,
    _In_ ULONG MaxPages)
{
    ULONG_PTR Page;
    SIZE_T Count;
    ULONG Index;

    Count = BYTE_OFFSET(Ring) + Size;
    Count = (Count + PAGE_SIZE - 1) >> PAGE_SHIFT;
    if (Count > MaxPages)
        Count = MaxPages;

    Pages[0] = KdGetPhysicalAddress(Ring).QuadPart;
    Page = (ULONG_PTR)PAGE_ALIGN(Ring);
    for (Index = 1; Index < Count; Index++)
    {
        Page += PAGE_SIZE;
        Pages[Index] = KdGetPhysicalAddress((PVOID)Page).QuadPart;
    }

    return (UCHAR)Count;
}

static
NTSTATUS
BeFinishCreate(
    _In_ PBE_ADAPTER Adapter,
    _In_ PBE_WRB Wrb,
    _Out_ PUSHORT Id)
{
    NTSTATUS Status;

    Status = BeIssueCommand(Adapter, Wrb, BE_MBOX_TIMEOUT);
    if (NT_SUCCESS(Status))
        *Id = *(PUSHORT)Wrb->Payload;

    return Status;
}

NTSTATUS
NTAPI
BeCreateEq(
    _In_ PBE_ADAPTER Adapter,
    _In_ PVOID Ring,
    _In_ SIZE_T Size,
    _Out_ PUSHORT Id)
{
    PBE_REQ_QUEUE_CREATE Request;
    PBE_WRB Wrb;
    NTSTATUS Status;

    if ((Size / sizeof(ULONG)) != 1024)
        return STATUS_INVALID_PARAMETER;

    Status = BeMailboxAcquire(Adapter, &Wrb);
    if (!NT_SUCCESS(Status))
        return Status;

    BeBuildCommand(Adapter, Wrb, BE_SUBSYS_COMMON, BE_OP_COMMON_EQ_CREATE, 0, 84);
    Request = (PBE_REQ_QUEUE_CREATE)Wrb->Payload;
    Request->NumPages = BeFillPageList(Ring, Size, Request->Pages, 8);
    Request->Context[0] = BE_EQ_CTX_VALID;
    Request->Context[1] = BE_EQ_CTX_COUNT_1024;
    Request->Context[2] = ((Adapter->PciFunction & 0xFF) << BE_EQ_CTX_FUNC_SHIFT) | BE_EQ_CTX_DELAY_MAX;

    return BeFinishCreate(Adapter, Wrb, Id);
}

/**
 * @brief Creates a completion queue of 256, 512 or 1024 entries.
 *
 * Skyhawk and later take version 2 of the command, older chips version 0.
 */
NTSTATUS
NTAPI
BeCreateCq(
    _In_ PBE_ADAPTER Adapter,
    _In_ PVOID Ring,
    _In_ SIZE_T Size,
    _Out_ PUSHORT Id)
{
    PBE_REQ_QUEUE_CREATE Request;
    PBE_WRB Wrb;
    NTSTATUS Status;
    ULONG Count;

    switch (Size / sizeof(BE_CQ_ENTRY))
    {
        case 256:
            Count = 0;
            break;
        case 512:
            Count = 1;
            break;
        case 1024:
            Count = 2;
            break;
        default:
            return STATUS_INVALID_PARAMETER;
    }

    Status = BeMailboxAcquire(Adapter, &Wrb);
    if (!NT_SUCCESS(Status))
        return Status;

    Request = (PBE_REQ_QUEUE_CREATE)Wrb->Payload;
    if (Adapter->Chip >= BE_CHIP_SKYHAWK)
    {
        BeBuildCommand(Adapter, Wrb, BE_SUBSYS_COMMON, BE_OP_COMMON_CQ_CREATE, 2, 84);
        Request->NumPages = BeFillPageList(Ring, Size, Request->Pages, 8);
        Request->PageSize = BE_CQ_PAGE_SIZE_4K;
        Request->Context[0] = (Count << BE_CQ_COUNT_SHIFT) | BE_CQ_CTX_VALID;
        Request->Context[1] = Adapter->Eq.Id;
    }
    else
    {
        BeBuildCommand(Adapter, Wrb, BE_SUBSYS_COMMON, BE_OP_COMMON_CQ_CREATE, 0, 52);
        Request->NumPages = BeFillPageList(Ring, Size, Request->Pages, 4);
        Request->Context[0] = (Count << BE_CQ_COUNT_SHIFT) | BE_CQ_CTX_VALID | BE_CQ_CTX_SOLEVENT;
        Request->Context[1] = (ULONG)(UCHAR)Adapter->Eq.Id << BE_CQ_CTX_V0_EQID_SHIFT;
        Request->Context[2] = (Adapter->PciFunction & 0xFF) << BE_CQ_CTX_V0_FUNC_SHIFT;
    }

    return BeFinishCreate(Adapter, Wrb, Id);
}

NTSTATUS
NTAPI
BeCreateRq(
    _In_ PBE_ADAPTER Adapter,
    _In_ USHORT InterfaceId,
    _In_ USHORT CqId,
    _In_ PVOID Ring,
    _In_ SIZE_T Size,
    _Out_ PUSHORT Id)
{
    PBE_REQ_RX_CREATE Request;
    PBE_WRB Wrb;
    NTSTATUS Status;

    if ((Size / sizeof(BE_RX_ENTRY)) != 1024)
        return STATUS_INVALID_PARAMETER;

    Status = BeMailboxAcquire(Adapter, &Wrb);
    if (!NT_SUCCESS(Status))
        return Status;

    BeBuildCommand(Adapter, Wrb, BE_SUBSYS_ETH, BE_OP_ETH_RX_CREATE, 0, sizeof(*Request));
    Request = (PBE_REQ_RX_CREATE)Wrb->Payload;
    Request->NumPages = BeFillPageList(Ring, Size, Request->Pages, 2);
    Request->InterfaceId = InterfaceId;
    Request->FragSize = BE_RX_FRAG_SIZE_2K;
    Request->MaxFrameSize = BE_RX_MAX_FRAME;
    Request->CqId = CqId;

    return BeFinishCreate(Adapter, Wrb, Id);
}

static
NTSTATUS
BeCreateSqVersion(
    _In_ PBE_ADAPTER Adapter,
    _In_ UCHAR Version,
    _In_ USHORT InterfaceId,
    _In_ USHORT CqId,
    _In_ PVOID Ring,
    _In_ SIZE_T Size,
    _Out_ PUSHORT SqId,
    _Out_ PUSHORT RingId,
    _Out_ PULONG DoorbellOffset)
{
    PBE_REQ_TX_CREATE Request;
    PBE_RSP_TX_CREATE Response;
    PBE_WRB Wrb;
    NTSTATUS Status;

    if ((Size / sizeof(BE_TX_ENTRY)) != 256)
        return STATUS_INVALID_PARAMETER;

    Status = BeMailboxAcquire(Adapter, &Wrb);
    if (!NT_SUCCESS(Status))
        return Status;

    BeBuildCommand(Adapter, Wrb, BE_SUBSYS_ETH, BE_OP_ETH_TX_CREATE, Version, sizeof(*Request));
    Request = (PBE_REQ_TX_CREATE)Wrb->Payload;
    Request->NumPages = BeFillPageList(Ring, Size, Request->Pages, 8);
    Request->Type = BE_TX_RING_TYPE_STANDARD;

    if (Version == 0)
    {
        Request->UlpNum = BE_TX_ULP_NUM;
        Request->BoundPort = Adapter->Port;
        Request->Context[0] = BE_TX_QUEUE_SIZE_256 << BE_TX_CTX_V0_SIZE_SHIFT;
        Request->Context[1] = BE_TX_CTX_V0_VALID |
                              ((Adapter->PciFunction & 0xFF) << BE_TX_CTX_V0_FUNC_SHIFT);
        Request->Context[2] = CqId | BE_TX_CTX_V0_CQ_VALID;
        Request->ContextV0Extra = BE_TX_CTX_V0_EXTRA;
    }
    else
    {
        Request->QueueSize = BE_TX_QUEUE_SIZE_256;
        Request->InterfaceId = InterfaceId;
        Request->CqId = CqId;
    }

    Status = BeIssueCommand(Adapter, Wrb, BE_MBOX_TIMEOUT);
    if (!NT_SUCCESS(Status))
        return Status;

    Response = (PBE_RSP_TX_CREATE)Wrb->Payload;
    *SqId = Response->Cid;
    *RingId = Response->Rid;
    *DoorbellOffset = (Version == 2) ? Response->DoorbellOffset : BE_DB_TXULP_DEFAULT;
    return Status;
}

/**
 * @brief Creates the transmit ring, newest command version first.
 *
 * Version 2 is only tried on Skyhawk class chips.
 */
NTSTATUS
NTAPI
BeCreateSq(
    _In_ PBE_ADAPTER Adapter,
    _In_ USHORT InterfaceId,
    _In_ USHORT CqId,
    _In_ PVOID Ring,
    _In_ SIZE_T Size,
    _Out_ PUSHORT SqId,
    _Out_ PUSHORT RingId,
    _Out_ PULONG DoorbellOffset)
{
    NTSTATUS Status;
    LONG Version;

    Version = (Adapter->Chip >= BE_CHIP_SKYHAWK && Adapter->Chip < BE_CHIP_LANCER) ? 2 : 1;
    for (; Version >= 0; Version--)
    {
        Status = BeCreateSqVersion(Adapter, (UCHAR)Version, InterfaceId, CqId, Ring, Size,
                                   SqId, RingId, DoorbellOffset);
        if (NT_SUCCESS(Status))
            break;
    }

    return Status;
}
