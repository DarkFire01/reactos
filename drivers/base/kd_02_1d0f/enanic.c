/*
 * PROJECT:     ReactOS Amazon ENA KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Controller bring up and the KDNET packet interface
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdena.h"

#define ENA_HANDLE_INDEX(Handle)    ((Handle) & ~HANDLE_FLAGS)

static
VOID
EnaTrackMax(
    _In_ ULONG Value,
    _Inout_ PULONG Max)
{
    if (Value > *Max)
        *Max = Value;
}

static
VOID
EnaReturnTxSlot(
    _Inout_ PENA_ADAPTER Adapter,
    _In_ USHORT ReqId)
{
    Adapter->TxSlot[ReqId].Free = TRUE;
    Adapter->TxFreeTop++;
    Adapter->TxFree[Adapter->TxFreeTop] = ReqId;
    Adapter->Stats.TxCompleted++;
    Adapter->Stats.TxInFlight--;
}

/* Gives back every slot the device reports as sent */
static
VOID
EnaCompleteTx(
    _Inout_ PENA_ADAPTER Adapter)
{
    PENA_IO_CQ Cq = &Adapter->Cq[ENA_TX_QID];
    PENA_IO_SQ Sq = &Adapter->Sq[ENA_TX_QID];
    volatile ENA_TX_CDESC *Cdesc;
    USHORT ReqId;
    UCHAR Flags;

    for (;;)
    {
        Cdesc = (PENA_TX_CDESC)(Cq->Ring + (Cq->Head & (Cq->Depth - 1)) * Cq->EntrySize);
        Flags = Cdesc->Flags;
        if ((Flags & ENA_ETH_IO_TX_CDESC_PHASE_MASK) != Cq->Phase)
            break;

        if ((Flags & ENA_ETH_IO_TX_CDESC_MBZ_MASK) &&
            (Adapter->Capabilities & (1UL << ENA_ADMIN_CDESC_MBZ)))
        {
            break;
        }

        KeMemoryBarrier();
        ReqId = Cdesc->ReqId;

        Cq->Head++;
        if ((Cq->Head & (Cq->Depth - 1)) == 0)
            Cq->Phase ^= 1;

        Sq->NextToComp++;
        EnaReturnTxSlot(Adapter, ReqId);
    }
}

static
NTSTATUS
EnaWaitTx(
    _Inout_ PENA_ADAPTER Adapter,
    _In_ ULONG Index)
{
    ULONG Waited = 0;

    EnaCompleteTx(Adapter);
    while (!Adapter->TxSlot[Index].Free && Waited < ENA_TX_TIMEOUT_US)
    {
        KeStallExecutionProcessor(ENA_TX_POLL_US);
        Waited += ENA_TX_POLL_US;
        EnaCompleteTx(Adapter);
    }

    Adapter->Stats.TxWaitTotalUs += Waited;
    EnaTrackMax(Waited, &Adapter->Stats.TxWaitMaxUs);

    if (Adapter->TxSlot[Index].Free)
        return STATUS_SUCCESS;

    ENA_LOG("Timed out waiting for packet: %X\r\n", Index);
    EnaReturnTxSlot(Adapter, (USHORT)Index);
    Adapter->Stats.Errors++;
    return STATUS_IO_TIMEOUT;
}

static
NTSTATUS
EnaConfigureHost(
    _Inout_ PENA_ADAPTER Adapter)
{
    NTSTATUS Status;

    Adapter->DebugArea = Adapter->DebugAreaData;
    Adapter->DebugAreaSize = ENA_DEBUG_AREA_SIZE;
    Adapter->DebugAreaPhys = KdGetPhysicalAddress(Adapter->DebugArea);
    Adapter->HostInfoPhys = KdGetPhysicalAddress(&Adapter->HostInfo);

    Adapter->HostInfo.OsType = ENA_ADMIN_OS_WINDOWS;
    Adapter->HostInfo.NumCpus = 1;
    Adapter->HostInfo.DriverVersion = ENA_DRIVER_VERSION;
    Adapter->HostInfo.SpecVersion = ENA_SPEC_VERSION;

    Status = EnaSetHostAttributes(Adapter);
    if (!NT_SUCCESS(Status))
        ENA_LOG("Setting host attributes failed: %X\r\n", Status);

    return Status;
}

/* Asks for inline headers and the large LLQ line only when the device recommends it */
static
NTSTATUS
EnaChoosePlacement(
    _Inout_ PENA_ADAPTER Adapter,
    _In_ const ENA_LLQ_FEATURE *Llq)
{
    ENA_LLQ_DEFAULTS Defaults;
    NTSTATUS Status;

    RtlZeroMemory(&Defaults, sizeof(Defaults));
    Defaults.HeaderLocation = ENA_ADMIN_INLINE_HEADER;
    Defaults.Stride = ENA_ADMIN_MULTIPLE_DESCS_PER_ENTRY;
    Defaults.DescsBeforeHeader = ENA_ADMIN_LLQ_NUM_DESCS_BEFORE_HEADER_2;

    if (!(Llq->EntrySizeSupported & ENA_ADMIN_LIST_ENTRY_SIZE_256B))
    {
        Defaults.EntrySizeCtrl = ENA_ADMIN_LIST_ENTRY_SIZE_128B;
        Defaults.EntrySize = 128;
    }
    else if (Llq->EntrySizeRecommended == ENA_ADMIN_LIST_ENTRY_SIZE_256B)
    {
        Defaults.EntrySizeCtrl = ENA_ADMIN_LIST_ENTRY_SIZE_256B;
        Defaults.EntrySize = 256;
    }

    Status = EnaConfigurePlacement(Adapter, Llq, &Defaults);
    if (!NT_SUCCESS(Status))
        ENA_LOG("Configuring the placement policy failed: %X\r\n", Status);

    return Status;
}

static
NTSTATUS
EnaSetupTxQueue(
    _Inout_ PENA_ADAPTER Adapter)
{
    ENA_QUEUE_PARAMS Params;
    NTSTATUS Status;
    USHORT Index;
    USHORT Slots;

    Params.Placement = Adapter->TxPlacement;
    Params.Direction = ENA_QUEUE_DIRECTION_TX;
    Params.MsixVector = ENA_NO_MSIX_VECTOR;
    Params.Depth = Adapter->QueueDepth;
    Params.Qid = ENA_TX_QID;

    Status = EnaCreateQueue(Adapter, &Params);
    if (!NT_SUCCESS(Status))
    {
        ENA_LOG("Creating the TX queue failed: %X\r\n", Status);
        return Status;
    }

    /* Half the ring is handed out as packet slots */
    Slots = Adapter->QueueDepth / 2;
    for (Index = 0; Index < Slots; Index++)
    {
        Adapter->TxSlot[Index].ReqId = Index;
        Adapter->TxSlot[Index].Free = TRUE;
        Adapter->TxFree[Index] = Index;
    }

    Adapter->TxFreeTop = (LONG)Slots - 1;
    return STATUS_SUCCESS;
}

static
NTSTATUS
EnaSetupRxQueue(
    _Inout_ PENA_ADAPTER Adapter)
{
    PENA_IO_SQ Sq = &Adapter->Sq[ENA_RX_QID];
    ENA_QUEUE_PARAMS Params;
    NTSTATUS Status;
    LONG Index;

    Params.Placement = ENA_ADMIN_PLACEMENT_POLICY_HOST;
    Params.Direction = ENA_QUEUE_DIRECTION_RX;
    Params.MsixVector = ENA_NO_MSIX_VECTOR;
    Params.Depth = Adapter->QueueDepth;
    Params.Qid = ENA_RX_QID;

    Status = EnaCreateQueue(Adapter, &Params);
    if (!NT_SUCCESS(Status))
    {
        ENA_LOG("Creating the RX queue failed: %X\r\n", Status);
        return Status;
    }

    for (Index = 0; Index < (LONG)Adapter->QueueDepth - 1; Index++)
    {
        Adapter->RxPackets[Index].Phys = KdGetPhysicalAddress(Adapter->RxPackets[Index].Data);
        Status = EnaAddRxBuffer(Sq, Adapter->RxPackets[Index].Phys, ENA_PACKET_SIZE, (USHORT)Index);
        if (!NT_SUCCESS(Status))
        {
            ENA_LOG("Posting RX buffer %d failed: %X\r\n", Index, Status);
            return Status;
        }
    }

    EnaRingDoorbell(Sq);
    return STATUS_SUCCESS;
}

/* Smallest of the four I/O ring depths, capped to what the context holds */
static
USHORT
EnaPickQueueDepth(
    _In_ const ENA_MAX_QUEUES_EXT *Limits)
{
    ULONG Depth;

    Depth = min(Limits->MaxTxCqDepth, Limits->MaxRxCqDepth);
    Depth = min(Depth, min(Limits->MaxTxSqDepth, Limits->MaxRxSqDepth));
    return (USHORT)min(Depth, ENA_MAX_QUEUE_DEPTH);
}

static
NTSTATUS
EnaFail(
    _In_ PCWSTR Message,
    _In_ NTSTATUS Status)
{
    KdNetErrorString = (PWCHAR)Message;
    return Status;
}

NTSTATUS
NTAPI
EnaNicInitialize(
    _In_ PKDNET_SHARED_DATA KdNet)
{
    PENA_ADAPTER Adapter = KdNet->Hardware;
    PDEBUG_DEVICE_DESCRIPTOR Device = KdNet->Device;
    ENA_DEVICE_FEATURES Features;
    NTSTATUS Status;

    ENA_LOG("Initializing the controller\r\n");

    Adapter->KdNet = KdNet;
    if (Device->BaseClass != ENA_PCI_CLASS_NETWORK || Device->VendorID != ENA_PCI_VENDOR_ID)
    {
        ENA_LOG("Debug device is not an ENA network adapter\r\n");
        ENA_LOG(" - Class: %X, VendorId: %X\r\n", Device->BaseClass, Device->VendorID);
        return EnaFail(L"Not an ENA network card.", STATUS_NO_SUCH_DEVICE);
    }

    if (Device->BaseAddress[0].Length == 0)
    {
        Status = EnaAssignBars(Adapter);
        if (!NT_SUCCESS(Status))
            return EnaFail(L"Failed to manually map PCI BARs.", Status);
    }

    RtlZeroMemory(Adapter, sizeof(*Adapter));
    Adapter->KdNet = KdNet;
    Adapter->RegBar = Device->BaseAddress[0].TranslatedAddress;
    Adapter->MemBar = Device->BaseAddress[2].TranslatedAddress;

    Status = EnaReadLessInit(Adapter);
    if (!NT_SUCCESS(Status))
    {
        ENA_LOG("Readless register setup failed: %X\r\n", Status);
        return EnaFail(L"Mmio read initialization failed", STATUS_IO_TIMEOUT);
    }

    /* Windows reports success here, the error string is the only trace */
    Status = EnaCheckVersion(Adapter);
    if (!NT_SUCCESS(Status))
    {
        ENA_LOG("Version check failed: %X\r\n", Status);
        return EnaFail(L"Validate version failed", STATUS_SUCCESS);
    }

    Adapter->DmaBits = EnaReadDmaWidth(Adapter);

    Status = EnaAdminInit(Adapter);
    if (!NT_SUCCESS(Status))
    {
        ENA_LOG("Admin queue setup failed: %X\r\n", Status);
        return EnaFail(L"Admin init failed", STATUS_IO_TIMEOUT);
    }

    Status = EnaConfigureHost(Adapter);
    if (!NT_SUCCESS(Status))
    {
        ENA_LOG("Host info setup failed: %X\r\n", Status);
        return EnaFail(L"Could not configure host info", STATUS_IO_TIMEOUT);
    }

    RtlZeroMemory(&Features, sizeof(Features));
    Status = EnaGetDeviceFeatures(Adapter, &Features);
    if (!NT_SUCCESS(Status))
    {
        ENA_LOG("Reading device features failed: %X\r\n", Status);
        return EnaFail(L"Getting ena device features failed", STATUS_IO_TIMEOUT);
    }

    Adapter->QueueDepth = EnaPickQueueDepth(&Features.MaxQueuesExt);

    Status = EnaSetMtu(Adapter, min(Features.DevAttr.MaxMtu, ENA_MAX_MTU));
    if (!NT_SUCCESS(Status))
    {
        ENA_LOG("Setting the MTU failed: %X\r\n", Status);
        return EnaFail(L"setting MTU failed", STATUS_IO_TIMEOUT);
    }

    Status = EnaChoosePlacement(Adapter, &Features.Llq);
    if (!NT_SUCCESS(Status))
        return EnaFail(L"Encountered error negotiating memory policy", STATUS_IO_TIMEOUT);

    Status = EnaSetupTxQueue(Adapter);
    if (!NT_SUCCESS(Status))
        return EnaFail(L"Create TX queue failed", STATUS_IO_TIMEOUT);

    Status = EnaSetupRxQueue(Adapter);
    if (!NT_SUCCESS(Status))
        return EnaFail(L"Create RX queue failed", STATUS_IO_TIMEOUT);

    RtlCopyMemory(KdNet->TargetMacAddress, Features.DevAttr.MacAddress, MAC_ADDRESS_SIZE);
    RtlZeroMemory(&Adapter->Stats, sizeof(Adapter->Stats));
    KdNet->LinkDuplex = ENA_LINK_FULL_DUPLEX;
    KdNet->LinkSpeed = ENA_LINK_SPEED_MBPS;
    return STATUS_SUCCESS;
}

VOID
NTAPI
EnaNicShutdown(
    _In_ PVOID Context)
{
    PENA_ADAPTER Adapter = Context;

    ENA_LOG("Shutting down the controller\r\n");

    EnaDestroyQueue(Adapter, ENA_TX_QID);
    EnaDestroyQueue(Adapter, ENA_RX_QID);
    EnaDeviceReset(Adapter, ENA_REGS_RESET_OS_TRIGGER);
    EnaAdminDestroy(Adapter);
}

NTSTATUS
NTAPI
EnaNicGetRx(
    _In_ PVOID Context,
    _Out_ PULONG Handle,
    _Out_ PVOID *Packet,
    _Out_ PULONG Length)
{
    PENA_ADAPTER Adapter = Context;
    NTSTATUS Status;
    USHORT Count;
    USHORT FrameLength;
    USHORT ReqId;

    Status = EnaReceive(Adapter, &Count, &FrameLength, &ReqId);
    if (!NT_SUCCESS(Status))
    {
        ENA_LOG("Receive failed %X\r\n", Status);
        KdNetErrorString = L"Error getting rx packet";
        Adapter->Stats.Errors++;
        Adapter->Stats.RxPacketErrors++;
        Adapter->Stats.RxErrorRun++;
        return STATUS_IO_TIMEOUT;
    }

    if (Count > 1)
    {
        ENA_LOG("Unexpected descriptor count: %d\r\n", Count);
        Adapter->Stats.Errors++;
        Adapter->Stats.RxBadDescCount++;
        Adapter->Stats.RxErrorRun++;
        EnaTrackMax(Count, &Adapter->Stats.RxMaxDescCount);
        return STATUS_IO_TIMEOUT;
    }

    if (Count == 0)
    {
        Adapter->Stats.RxEmpty++;
        return STATUS_IO_TIMEOUT;
    }

    *Packet = Adapter->RxPackets[ReqId].Data;
    *Length = FrameLength;
    *Handle = ReqId;

    Adapter->Stats.RxOutstanding++;
    EnaTrackMax(Adapter->Stats.RxOutstanding, &Adapter->Stats.RxOutstandingMax);
    Adapter->Stats.RxPackets++;
    Adapter->Stats.RxErrorRun = 0;
    return STATUS_SUCCESS;
}

VOID
NTAPI
EnaNicReleaseRx(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PENA_ADAPTER Adapter = Context;
    PENA_IO_SQ Sq = &Adapter->Sq[ENA_RX_QID];
    NTSTATUS Status;

    Adapter->Stats.RxOutstanding--;

    Status = EnaAddRxBuffer(Sq, Adapter->RxPackets[ENA_HANDLE_INDEX(Handle)].Phys,
                            ENA_PACKET_SIZE, (USHORT)Handle);
    if (!NT_SUCCESS(Status))
    {
        ENA_LOG("Reposting the RX buffer failed %X\r\n", Status);
        KdNetErrorString = L"Add single Rx desc failed";
        Adapter->Stats.RxRefillErrors++;
        Adapter->Stats.Errors++;
    }

    EnaRingDoorbell(Sq);
}

NTSTATUS
NTAPI
EnaNicGetTx(
    _In_ PVOID Context,
    _Out_ PULONG Handle)
{
    PENA_ADAPTER Adapter = Context;
    ENA_TX_SLOT *Slot;
    LONG Top = Adapter->TxFreeTop;

    if (Top == -1 || !Adapter->TxSlot[Adapter->TxFree[Top]].Free)
    {
        KdNetErrorString = L"Failed to find a free Tx packet.";
        EnaCompleteTx(Adapter);
        Adapter->Stats.Errors++;
        Adapter->Stats.TxNoSlot++;
        return STATUS_IO_TIMEOUT;
    }

    Slot = &Adapter->TxSlot[Adapter->TxFree[Top]];
    *Handle = Slot->ReqId | TRANSMIT_HANDLE;
    Slot->Free = FALSE;
    Adapter->TxFreeTop--;

    Adapter->Stats.TxOutstanding++;
    EnaTrackMax(Adapter->Stats.TxOutstanding, &Adapter->Stats.TxOutstandingMax);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
EnaNicSendTx(
    _In_ PVOID Context,
    _In_ ULONG Handle,
    _In_ ULONG Length)
{
    PENA_ADAPTER Adapter = Context;
    PENA_IO_SQ Sq = &Adapter->Sq[ENA_TX_QID];
    PHYSICAL_ADDRESS Physical;
    PUCHAR Frame;
    PVOID Header = NULL;
    USHORT HeaderLength = 0;
    USHORT ReqId = (USHORT)Handle;
    NTSTATUS Status;

    if (!(Handle & TRANSMIT_HANDLE))
    {
        ENA_LOG("Received an invalid TX packet handle: %X\r\n", Handle);
        KdNetErrorString = L"Received an invalid TX packet handle.";
        Adapter->Stats.Errors++;
        return STATUS_INVALID_PARAMETER;
    }

    Adapter->Stats.TxOutstanding--;
    Frame = EnaNicPacketAddress(Adapter, Handle);

    /* LLQ pushes the start of the frame inline with the descriptors */
    if (Sq->Placement == ENA_ADMIN_PLACEMENT_POLICY_DEV)
    {
        Header = Frame;
        HeaderLength = (USHORT)min(Length, Adapter->TxMaxHeaderSize);
        Frame += HeaderLength;
    }

    Physical = KdGetPhysicalAddress(Frame);
    Status = EnaPrepareTx(Sq, Header, HeaderLength, Physical, (USHORT)(Length - HeaderLength), ReqId);
    if (!NT_SUCCESS(Status))
    {
        ENA_LOG("Preparing the frame failed: %X\r\n", Status);
        KdNetErrorString = L"Failed to prepare tx";

        if (Status == STATUS_NO_MEMORY)
        {
            Adapter->Stats.TxQueueFull++;
            KeStallExecutionProcessor(ENA_TX_POLL_US);
            EnaCompleteTx(Adapter);
            Status = EnaPrepareTx(Sq, Header, HeaderLength, Physical, (USHORT)(Length - HeaderLength), ReqId);
        }

        if (!NT_SUCCESS(Status))
        {
            Adapter->Stats.TxPrepareErrors++;
            Adapter->Stats.TxLastError = Status;
            EnaReturnTxSlot(Adapter, ReqId);
            Adapter->Stats.Errors++;
            return STATUS_IO_TIMEOUT;
        }
    }

    EnaRingDoorbell(Sq);
    Adapter->Stats.TxInFlight++;

    if (!(Handle & TRANSMIT_ASYNC))
        return EnaWaitTx(Adapter, ENA_HANDLE_INDEX(Handle));

    Adapter->Stats.TxAsync++;
    return STATUS_SUCCESS;
}

PVOID
NTAPI
EnaNicPacketAddress(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PENA_ADAPTER Adapter = Context;

    if (Handle & TRANSMIT_HANDLE)
        return Adapter->TxPackets[ENA_HANDLE_INDEX(Handle)].Data;

    return Adapter->RxPackets[ENA_HANDLE_INDEX(Handle)].Data;
}

ULONG
NTAPI
EnaNicPacketLength(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Handle);

    return ENA_PACKET_SIZE;
}
