/*
 * PROJECT:     ReactOS Emulex OneConnect KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Controller bring-up and the KDNET packet interface
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdemulex.h"

#define BE_CSR_BAR_FIRST    0
#define BE_DB_BAR_FIRST     4
#define BE_BAR_SEARCH_COUNT 3

/* DEVICE IDENTIFICATION ******************************************************/

/**
 * @brief Works out the chip generation from the SLI interface register.
 *
 * @return Generation in bits 15:8 and PCI revision in bits 7:0, or zero
 * when this is not a supported OneConnect function.
 */
static
ULONG
BeIdentifyChip(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    UCHAR Revision = 0;
    ULONG SliIntf = 0;
    ULONG Chip;

    if (Device->BaseClass != PCI_CLASS_NETWORK_CTLR)
        return 0;

    if (KdGetPciDataByOffset(Device->Bus, Device->Slot, &Revision,
                             BE_PCI_CFG_REVISION, sizeof(Revision)) != sizeof(Revision) ||
        Revision == 0xFF)
    {
        return 0;
    }

    if (KdGetPciDataByOffset(Device->Bus, Device->Slot, &SliIntf,
                             BE_PCI_CFG_SLI_INTF, sizeof(SliIntf)) != sizeof(SliIntf) ||
        SliIntf == 0xFFFFFFFF ||
        (SliIntf & BE_SLI_INTF_VALID_MASK) != BE_SLI_INTF_VALID)
    {
        return 0;
    }

    switch (BE_SLI_INTF_FAMILY(SliIntf))
    {
        case BE_FAMILY_BE2:
            Chip = BE_CHIP_BE2;
            break;
        case BE_FAMILY_BE3:
            Chip = BE_CHIP_BE3;
            break;
        case BE_FAMILY_SKYHAWK:
        case BE_FAMILY_SKYHAWK_B:
            Chip = BE_CHIP_SKYHAWK;
            break;
        case BE_FAMILY_LANCER_A0:
        case BE_FAMILY_LANCER_B0:
            Chip = BE_CHIP_LANCER;
            break;
        default:
            return 0;
    }

    return Chip | Revision;
}

/**
 * @brief Finds the first mapped memory BAR in a range of descriptor slots.
 */
static
PUCHAR
BeFindMemoryBar(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device,
    _In_ ULONG First)
{
    PDEBUG_DEVICE_ADDRESS Bar;
    ULONG Index;

    for (Index = First;
         Index < First + BE_BAR_SEARCH_COUNT && Index < MAXIMUM_DEBUG_BARS;
         Index++)
    {
        Bar = &Device->BaseAddress[Index];
        if (Bar->Valid && Bar->Type == CmResourceTypeMemory)
            return Bar->TranslatedAddress;
    }

    return NULL;
}

/* BUFFER LAYOUT **************************************************************/

static
PVOID
BeCarve(
    _Inout_ PULONG_PTR Cursor,
    _In_ ULONG_PTR Limit,
    _In_ SIZE_T Size,
    _In_ ULONG_PTR Alignment)
{
    ULONG_PTR Start;

    Start = (*Cursor - Size) & ~(Alignment - 1);
    if (Start < Limit)
        return NULL;

    *Cursor = Start;
    return (PVOID)Start;
}

/**
 * @brief Lays out rings and buffers from the top of the hardware context down.
 *
 * Buffer slot 0 is the transmit buffer and the rest belong to the receive
 * queue. One length per slot sits below the mailbox WRB.
 */
static
NTSTATUS
BeLayoutContext(
    _Inout_ PBE_ADAPTER Adapter,
    _In_ SIZE_T ContextSize)
{
    ULONG_PTR Base = (ULONG_PTR)Adapter;
    ULONG_PTR Limit = (ULONG_PTR)(Adapter + 1);
    ULONG_PTR Cursor = Base + ContextSize;
    ULONG Slots;

    Adapter->Eq.Ring = BeCarve(&Cursor, Limit, BE_EQ_RING_SIZE, PAGE_SIZE);
    if (Adapter->Eq.Ring == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Adapter->Sq.CqRing = BeCarve(&Cursor, Limit, BE_TX_CQ_RING_SIZE, PAGE_SIZE);
    if (Adapter->Sq.CqRing == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Adapter->Sq.Ring = BeCarve(&Cursor, Limit, BE_TX_RING_SIZE, PAGE_SIZE);
    if (Adapter->Sq.Ring == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Adapter->Rq.CqRing = BeCarve(&Cursor, Limit, BE_RX_CQ_RING_SIZE, PAGE_SIZE);
    if (Adapter->Rq.CqRing == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Adapter->Rq.Ring = BeCarve(&Cursor, Limit, BE_RX_RING_SIZE, PAGE_SIZE);
    if (Adapter->Rq.Ring == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Slots = (ULONG)((Cursor - Base - BE_BUFFER_SIZE) / (BE_BUFFER_SIZE + sizeof(ULONG)));
    if (Slots > BE_BUFFER_SLOTS_MAX)
        Slots = BE_BUFFER_SLOTS_MAX;

    Adapter->Sq.Buffer = BeCarve(&Cursor, Limit, (SIZE_T)Slots * BE_BUFFER_SIZE, BE_BUFFER_SIZE);
    if (Adapter->Sq.Buffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    Adapter->Rq.Buffers = Adapter->Sq.Buffer + BE_BUFFER_SIZE;

    Adapter->Mailbox.Wrb = BeCarve(&Cursor, Limit, sizeof(BE_WRB), sizeof(BE_WRB));
    if (Adapter->Mailbox.Wrb == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Adapter->Sq.Lengths = BeCarve(&Cursor, Limit, (SIZE_T)Slots * sizeof(ULONG), sizeof(ULONG));
    if (Adapter->Sq.Lengths == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    Adapter->Rq.Lengths = Adapter->Sq.Lengths + 1;

    Adapter->Rq.Count = Slots - 1;
    return STATUS_SUCCESS;
}

/* CONTROLLER *****************************************************************/

static
VOID
BeDisableInterrupts(
    _In_ PBE_ADAPTER Adapter)
{
    ULONG Control;

    Control = BeReadCsr(Adapter, BE_CSR_INT_CTRL);
    Control &= ~(BE_INT_CTRL_HOSTINTR | BE_INT_CTRL_BIT1);
    BeWriteCsr(Adapter, BE_CSR_INT_CTRL, Control);
}

static
ULONG
BeReadPciFunction(
    _In_ PBE_ADAPTER Adapter)
{
    if (Adapter->Chip < BE_CHIP_SKYHAWK)
        return BE_INT_CTRL_PFUNC(BeReadCsr(Adapter, BE_CSR_INT_CTRL));

    return BeReadCsr(Adapter, BE_CSR_FUNC_NUM_SH) & 0xFF;
}

VOID
NTAPI
BeShutdownController(
    _In_ PVOID Context)
{
    PBE_ADAPTER Adapter = Context;

    if (Adapter == NULL)
        return;

    if ((Adapter->SliIntf & BE_SLI_INTF_VALID_MASK) == BE_SLI_INTF_VALID)
    {
        BeSqDestroy(&Adapter->Sq);
        BeRqDestroy(&Adapter->Rq);
        BeEqDestroy(&Adapter->Eq);

        if (Adapter->InterfaceId != MAXULONG)
            BeDestroyInterface(Adapter, Adapter->InterfaceId);

        BeFunctionCleanup(Adapter);
    }

    RtlZeroMemory(Adapter, sizeof(*Adapter));
}

/**
 * @brief Brings the function up and builds one receive and one transmit ring.
 */
NTSTATUS
NTAPI
BeInitializeController(
    _In_ PKDNET_SHARED_DATA KdNet)
{
    struct _DEBUG_DEVICE_DESCRIPTOR *Device = KdNet->Device;
    PBE_ADAPTER Adapter;
    BE_RSP_FW_CONFIG Config;
    BE_RSP_MAC_QUERY Mac;
    PCWSTR Error = NULL;
    NTSTATUS Status;
    ULONG Flags;

    if (Device->VendorID != BE_VENDOR_EMULEX && Device->VendorID != BE_VENDOR_SERVERENGINES)
    {
        KdNetErrorString = (PWCHAR)L"Not an Emulex network controller";
        return STATUS_NO_SUCH_DEVICE;
    }

    Adapter = KdNet->Hardware;
    RtlZeroMemory(Adapter, BE_CONTEXT_SIZE);
    Adapter->KdNet = KdNet;
    Adapter->InterfaceId = MAXULONG;

    Adapter->Chip = BeIdentifyChip(Device);
    if (Adapter->Chip == 0)
    {
        Status = STATUS_NO_SUCH_DEVICE;
        Error = L"Not an Emulex network controller";
        goto Fail;
    }

    if (KdGetPciDataByOffset(Device->Bus, Device->Slot, &Adapter->SliIntf,
                             BE_PCI_CFG_SLI_INTF, sizeof(Adapter->SliIntf)) != sizeof(Adapter->SliIntf))
    {
        Status = STATUS_ACCESS_VIOLATION;
        Error = L"Could not read PCI CFG space";
        goto Fail;
    }

    if (Adapter->SliIntf & BE_SLI_INTF_FT_VF)
    {
        Status = STATUS_INVALID_DEVICE_STATE;
        Error = L"KDNET is not supported on Virtual Function";
        goto Fail;
    }

    Adapter->Csr = BeFindMemoryBar(Device, BE_CSR_BAR_FIRST);
    if (Adapter->Csr == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        Error = L"No Register Set 0";
        goto Fail;
    }

    /* if_type 2 functions keep the doorbells in the same BAR */
    if (BE_SLI_INTF_IF_TYPE(Adapter->SliIntf) == BE_SLI_IF_TYPE_2)
        Adapter->Doorbells = Adapter->Csr;
    else
        Adapter->Doorbells = BeFindMemoryBar(Device, BE_DB_BAR_FIRST);

    if (Adapter->Doorbells == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        Error = L"No Register Set 2";
        goto Fail;
    }

    Status = BeLayoutContext(Adapter, BE_CONTEXT_SIZE);
    if (!NT_SUCCESS(Status))
    {
        Error = L"Buffer preallocations failed";
        goto Fail;
    }

    BeDisableInterrupts(Adapter);
    Adapter->PciFunction = BeReadPciFunction(Adapter);

    Status = BeWaitForFirmware(Adapter);
    if (!NT_SUCCESS(Status))
    {
        Error = L"POST failed";
        goto Fail;
    }

    BeMailboxInit(&Adapter->Mailbox, Adapter);

    Status = BeFunctionInit(Adapter);
    if (!NT_SUCCESS(Status))
    {
        Error = L"Function initialization failed";
        goto Fail;
    }

    RtlZeroMemory(&Config, sizeof(Config));
    Status = BeQueryFirmwareConfig(Adapter, &Config);
    if (!NT_SUCCESS(Status))
    {
        Error = L"Query firmware failed";
        goto Fail;
    }

    /* Windows reports this but still hands the controller back as usable */
    if (!(Config.FunctionMode & BE_FW_MODE_NIC))
    {
        KdNetErrorString = (PWCHAR)L"This Emulex hardware is not in NIC mode.";
        return Status;
    }

    Adapter->Port = (UCHAR)Config.PhysicalPort;

    Status = BeSetDriverCaps(Adapter, BE_DRIVER_CAPS);
    if (!NT_SUCCESS(Status))
    {
        Error = L"Driver function capabilities setup failed";
        goto Fail;
    }

    Status = BeSetupPhy(Adapter);
    if (!NT_SUCCESS(Status))
    {
        Error = L"PHY setup failed";
        goto Fail;
    }

    RtlZeroMemory(&Mac, sizeof(Mac));
    Status = BeQueryMacAddress(Adapter, &Mac);
    if (!NT_SUCCESS(Status))
    {
        Error = L"Query MAC failed";
        goto Fail;
    }
    RtlCopyMemory(KdNet->TargetMacAddress, Mac.MacAddress, sizeof(Mac.MacAddress));

    Status = BeGetLinkState(Adapter, &KdNet->LinkSpeed, &KdNet->LinkDuplex);
    if (!NT_SUCCESS(Status))
    {
        Error = L"Query link status failed";
        goto Fail;
    }

    Flags = BE_IF_FLAGS_UNTAGGED | BE_IF_FLAGS_BROADCAST | BE_IF_FLAGS_MCAST_PROMISCUOUS;
    if (Config.FunctionCaps & BE_FW_CAPS_PROMISCUOUS)
        Flags |= BE_IF_FLAGS_PROMISCUOUS;

    Status = BeCreateInterface(Adapter, Flags, &Adapter->InterfaceId);
    if (!NT_SUCCESS(Status))
    {
        Error = L"RXF init failed";
        goto Fail;
    }

    Status = BeEqInit(&Adapter->Eq, Adapter);
    if (!NT_SUCCESS(Status))
    {
        Error = L"EQ init failed";
        goto Fail;
    }

    Status = BeRqInit(&Adapter->Rq, Adapter, (USHORT)Adapter->InterfaceId);
    if (!NT_SUCCESS(Status))
    {
        Error = L"RQ init failed";
        goto Fail;
    }

    Status = BeSqInit(&Adapter->Sq, Adapter, (USHORT)Adapter->InterfaceId);
    if (!NT_SUCCESS(Status))
    {
        Error = L"SQ init failed";
        goto Fail;
    }

    return Status;

Fail:
    KdNetErrorString = (PWCHAR)Error;
    BeShutdownController(Adapter);
    return Status;
}

/* PACKET INTERFACE ***********************************************************/

NTSTATUS
NTAPI
BeGetTxPacket(
    _In_ PVOID Adapter,
    _Out_ PULONG Handle)
{
    return BeSqAcquire(&((PBE_ADAPTER)Adapter)->Sq, Handle);
}

NTSTATUS
NTAPI
BeSendTxPacket(
    _In_ PVOID Adapter,
    _In_ ULONG Handle,
    _In_ ULONG Length)
{
    UNREFERENCED_PARAMETER(Handle);

    return BeSqTransmit(&((PBE_ADAPTER)Adapter)->Sq, Length, BE_TX_TIMEOUT);
}

NTSTATUS
NTAPI
BeGetRxPacket(
    _In_ PVOID Adapter,
    _Out_ PULONG Handle,
    _Out_ PVOID *Packet,
    _Out_ PULONG Length)
{
    return BeRqReceive(&((PBE_ADAPTER)Adapter)->Rq, Handle, Packet, Length);
}

VOID
NTAPI
BeReleaseRxPacket(
    _In_ PVOID Adapter,
    _In_ ULONG Handle)
{
    UNREFERENCED_PARAMETER(Handle);

    BeRqPost(&((PBE_ADAPTER)Adapter)->Rq);
}

PVOID
NTAPI
BeGetPacketAddress(
    _In_ PVOID Adapter,
    _In_ ULONG Handle)
{
    PBE_ADAPTER Context = Adapter;

    return Context->Sq.Buffer + ((ULONG_PTR)(Handle & BE_HANDLE_INDEX_MASK) * BE_BUFFER_SIZE);
}

ULONG
NTAPI
BeGetPacketLength(
    _In_ PVOID Adapter,
    _In_ ULONG Handle)
{
    PBE_ADAPTER Context = Adapter;

    return Context->Sq.Lengths[Handle & BE_HANDLE_INDEX_MASK];
}
