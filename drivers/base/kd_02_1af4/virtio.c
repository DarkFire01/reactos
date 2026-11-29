/*
 * PROJECT:     ReactOS VirtIO KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Virtio 1.0 network device over PCI
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdvirtio.h"

/* How long a synchronous send waits for the device, in microseconds */
#define VIO_TX_TIMEOUT_US   100000
#define VIO_TX_POLL_US      10

/* FUNCTIONS ******************************************************************/

static
UCHAR
VioReadStatus(
    _In_ PVIO_ADAPTER Adapter)
{
    if (Adapter->DeviceStatus == NULL)
        return 0;

    return READ_REGISTER_UCHAR(Adapter->DeviceStatus);
}

static
VOID
VioWriteStatus(
    _In_ PVIO_ADAPTER Adapter,
    _In_ UCHAR Status)
{
    if (Adapter->DeviceStatus != NULL)
        WRITE_REGISTER_UCHAR(Adapter->DeviceStatus, Status);
}

static
VOID
VioNotify(
    _In_ PVIO_ADAPTER Adapter,
    _In_ USHORT Queue)
{
    if (Adapter->Notify[Queue] != NULL)
        WRITE_REGISTER_USHORT(Adapter->Notify[Queue], Queue);
}

/**
 * @brief Puts both rings in their initial state.
 *
 * Every receive descriptor is posted to the device at once. Transmit
 * descriptors start out chained on the free list through their Next field.
 */
static
VOID
VioResetQueues(
    _In_ PVIO_ADAPTER Adapter)
{
    PVIO_QUEUE Queue;
    PUCHAR Buffers;
    ULONG QueueIndex;
    ULONG Index;

    for (QueueIndex = 0; QueueIndex < VIO_QUEUE_COUNT; QueueIndex++)
    {
        if (QueueIndex == VIO_QUEUE_RX)
        {
            Queue = &Adapter->RxQueue;
            Buffers = &Adapter->RxBuffer[0][0];
        }
        else
        {
            Queue = &Adapter->TxQueue;
            Buffers = &Adapter->TxBuffer[0][0];
        }

        RtlZeroMemory(Queue, sizeof(*Queue));
        RtlZeroMemory(Buffers, VIO_QUEUE_SIZE * VIO_BUFFER_SIZE);

        for (Index = 0; Index < VIO_QUEUE_SIZE; Index++)
        {
            Queue->Desc[Index].Address =
                KdGetPhysicalAddress(Buffers + (Index * VIO_BUFFER_SIZE)).QuadPart;
            Queue->Desc[Index].Length = VIO_BUFFER_SIZE;
        }

        /* Completions are polled */
        Queue->AvailFlags = VIRTQ_AVAIL_F_NO_INTERRUPT;
    }

    for (Index = 0; Index < VIO_QUEUE_SIZE; Index++)
        Adapter->TxQueue.Desc[Index].Next = (USHORT)(Index + 1);

    for (Index = 0; Index < VIO_QUEUE_SIZE; Index++)
    {
        Adapter->RxQueue.Desc[Index].Flags = VIRTQ_DESC_F_WRITE;
        Adapter->RxQueue.AvailRing[Index] = (USHORT)Index;
    }

    Adapter->RxAvail = VIO_QUEUE_SIZE;
    KeMemoryBarrier();
    WRITE_REGISTER_USHORT(&Adapter->RxQueue.AvailIndex, Adapter->RxAvail);
}

/**
 * @brief Walks the capability list for the virtio structures.
 *
 * @param[in] Config
 * The function's whole configuration space.
 *
 * @param[out] Caps
 * Receives one capability for each structure type, indexed by type minus one.
 *
 * @return FALSE when the list is malformed or names a structure twice.
 */
static
BOOLEAN
VioFindCapabilities(
    _In_reads_bytes_(sizeof(PCI_COMMON_CONFIG)) PUCHAR Config,
    _Out_writes_(VIRTIO_PCI_CAP_TYPES) PVIO_PCI_CAP *Caps)
{
    PVIO_PCI_CAP Cap;
    ULONG Offset;

    RtlZeroMemory(Caps, VIRTIO_PCI_CAP_TYPES * sizeof(*Caps));

    Offset = ((PPCI_COMMON_CONFIG)Config)->u.type0.CapabilitiesPtr;
    while (Offset != 0)
    {
        if (Offset < PCI_COMMON_HDR_LENGTH || Offset > 0xFE || (Offset & 3) != 0)
            return FALSE;

        Cap = (PVIO_PCI_CAP)&Config[Offset];
        if (Cap->CapId == PCI_CAPABILITY_ID_VENDOR_SPECIFIC)
        {
            if (Offset > 0xF0)
                return FALSE;

            if (Cap->CfgType < VIRTIO_PCI_CAP_COMMON_CFG || Cap->CfgType > VIRTIO_PCI_CAP_PCI_CFG)
                return FALSE;

            if (Cap->Bar >= PCI_TYPE0_ADDRESSES)
                return FALSE;

            if (Caps[Cap->CfgType - 1] != NULL)
                return FALSE;

            Caps[Cap->CfgType - 1] = Cap;
        }

        Offset = Config[Offset + 1];
    }

    return TRUE;
}

/**
 * @brief Brings the device up through the virtio 1.0 PCI transport.
 */
static
NTSTATUS
VioStartModern(
    _In_ PKDNET_SHARED_DATA KdNet)
{
    struct _DEBUG_DEVICE_DESCRIPTOR *Device = KdNet->Device;
    PDEBUG_DEVICE_ADDRESS Bars[PCI_TYPE0_ADDRESSES];
    PVIO_PCI_CAP Caps[VIRTIO_PCI_CAP_TYPES];
    UCHAR ConfigSpace[sizeof(PCI_COMMON_CONFIG)];
    PPCI_COMMON_CONFIG Config = (PPCI_COMMON_CONFIG)ConfigSpace;
    PVIO_PCI_CAP Notify;
    PVIO_ADAPTER Adapter;
    PUCHAR CommonBar, Common, Mac;
    USHORT Command, NewCommand;
    ULONG64 Features;
    ULONG Index;
    USHORT Queue;
    PVIO_QUEUE Ring;

    RtlZeroMemory(ConfigSpace, sizeof(ConfigSpace));
    RtlZeroMemory(Caps, sizeof(Caps));

    if (Device->VendorID != VIRTIO_PCI_VENDOR_ID)
    {
        KdNetErrorString = L"Not a VirtualIO network controller.";
        return STATUS_UNSUCCESSFUL;
    }

    Adapter = KdNet->Hardware;
    RtlZeroMemory(Adapter, VIO_CONTEXT_SIZE);
    Adapter->KdNet = KdNet;

    if (Device->BaseClass != PCI_CLASS_NETWORK_CTLR)
        return STATUS_UNSUCCESSFUL;

    KdGetPciDataByOffset(Device->Bus, Device->Slot, ConfigSpace, 0, sizeof(ConfigSpace));
    if (Config->VendorID != VIRTIO_PCI_VENDOR_ID)
        return STATUS_UNSUCCESSFUL;

    /* A transitional network device, or a modern one */
    if (Config->DeviceID != VIRTIO_PCI_DEVICE_NET_MODERN &&
        (Config->DeviceID != VIRTIO_PCI_DEVICE_NET_LEGACY ||
         Config->u.type0.SubSystemID != VIRTIO_PCI_SUBSYSTEM_NET))
    {
        return STATUS_UNSUCCESSFUL;
    }

    if (!(Config->Status & PCI_STATUS_CAPABILITIES_LIST) ||
        (Config->HeaderType & ~PCI_MULTIFUNCTION) != PCI_DEVICE_TYPE)
    {
        return STATUS_UNSUCCESSFUL;
    }

    if (!VioFindCapabilities(ConfigSpace, Caps))
        return STATUS_UNSUCCESSFUL;

    /* Turn on decoding for every BAR the HAL mapped */
    Command = Config->Command;
    for (Index = 0; Index < PCI_TYPE0_ADDRESSES; Index++)
    {
        Bars[Index] = &Device->BaseAddress[Index];
        if (!Bars[Index]->Valid)
            continue;

        NewCommand = Command;
        if (Bars[Index]->Type == CmResourceTypeMemory)
            NewCommand |= PCI_ENABLE_MEMORY_SPACE;
        else if (Bars[Index]->Type == CmResourceTypePort)
            NewCommand |= PCI_ENABLE_IO_SPACE;

        if (NewCommand != Command)
        {
            KdSetPciDataByOffset(Device->Bus, Device->Slot, &NewCommand,
                                 FIELD_OFFSET(PCI_COMMON_CONFIG, Command), sizeof(NewCommand));
            Command = NewCommand;
        }
    }

    /* Every structure is required, and all but the config access window need a live BAR */
    for (Index = 0; Index < VIRTIO_PCI_CAP_TYPES; Index++)
    {
        if (Caps[Index] == NULL)
            return STATUS_UNSUCCESSFUL;

        if (Index != VIRTIO_PCI_CAP_PCI_CFG - 1 && !Bars[Caps[Index]->Bar]->Valid)
            return STATUS_UNSUCCESSFUL;
    }

    CommonBar = Bars[Caps[VIRTIO_PCI_CAP_COMMON_CFG - 1]->Bar]->TranslatedAddress;
    Common = CommonBar + Caps[VIRTIO_PCI_CAP_COMMON_CFG - 1]->Offset;
    Notify = Caps[VIRTIO_PCI_CAP_NOTIFY_CFG - 1];

    /* Windows reads the device structure through the common structure's BAR */
    Mac = CommonBar + Caps[VIRTIO_PCI_CAP_DEVICE_CFG - 1]->Offset;

    Adapter->DeviceStatus = Common + VIO_COMMON_DEVICE_STATUS;

    VioWriteStatus(Adapter, 0);
    while (VioReadStatus(Adapter) != 0)
        KeStallExecutionProcessor(1000);

    VioWriteStatus(Adapter, VIRTIO_STATUS_ACKNOWLEDGE);
    VioWriteStatus(Adapter, VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER);

    WRITE_REGISTER_ULONG((PULONG)(Common + VIO_COMMON_DEVICE_FEATURE_SELECT), 0);
    Features = READ_REGISTER_ULONG((PULONG)(Common + VIO_COMMON_DEVICE_FEATURE));
    WRITE_REGISTER_ULONG((PULONG)(Common + VIO_COMMON_DEVICE_FEATURE_SELECT), 1);
    Features |= (ULONG64)READ_REGISTER_ULONG((PULONG)(Common + VIO_COMMON_DEVICE_FEATURE)) << 32;

    if ((Features & (VIRTIO_NET_F_MAC | VIRTIO_NET_F_STATUS)) != (VIRTIO_NET_F_MAC | VIRTIO_NET_F_STATUS))
        return STATUS_UNSUCCESSFUL;

    Features &= VIRTIO_NET_F_MAC | VIRTIO_NET_F_STATUS | VIRTIO_F_VERSION_1;

    WRITE_REGISTER_ULONG((PULONG)(Common + VIO_COMMON_DRIVER_FEATURE_SELECT), 0);
    WRITE_REGISTER_ULONG((PULONG)(Common + VIO_COMMON_DRIVER_FEATURE), (ULONG)Features);
    WRITE_REGISTER_ULONG((PULONG)(Common + VIO_COMMON_DRIVER_FEATURE_SELECT), 1);
    WRITE_REGISTER_ULONG((PULONG)(Common + VIO_COMMON_DRIVER_FEATURE), (ULONG)(Features >> 32));

    VioWriteStatus(Adapter, VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_FEATURES_OK);
    if (VioReadStatus(Adapter) != (VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_FEATURES_OK))
        return STATUS_UNSUCCESSFUL;

    /* The header grows num_buffers once VERSION_1 is accepted */
    Adapter->HeaderLength = (Features & VIRTIO_F_VERSION_1) ? 12 : 10;

    KeMemoryBarrier();
    for (Index = 0; Index < MAC_ADDRESS_SIZE; Index++)
        KdNet->TargetMacAddress[Index] = READ_REGISTER_UCHAR(Mac + Index);

    KdNet->LinkSpeed = 1000;
    KdNet->LinkDuplex = 1;

    VioResetQueues(Adapter);

    for (Queue = 0; Queue < VIO_QUEUE_COUNT; Queue++)
    {
        Ring = (Queue == VIO_QUEUE_RX) ? &Adapter->RxQueue : &Adapter->TxQueue;

        WRITE_REGISTER_USHORT((PUSHORT)(Common + VIO_COMMON_QUEUE_SELECT), Queue);
        WRITE_REGISTER_USHORT((PUSHORT)(Common + VIO_COMMON_QUEUE_SIZE), VIO_QUEUE_SIZE);
        WRITE_REGISTER_ULONG64((PULONG64)(Common + VIO_COMMON_QUEUE_DESC),
                               KdGetPhysicalAddress(Ring->Desc).QuadPart);
        WRITE_REGISTER_ULONG64((PULONG64)(Common + VIO_COMMON_QUEUE_DRIVER),
                               KdGetPhysicalAddress(&Ring->AvailFlags).QuadPart);
        WRITE_REGISTER_ULONG64((PULONG64)(Common + VIO_COMMON_QUEUE_DEVICE),
                               KdGetPhysicalAddress(&Ring->UsedFlags).QuadPart);
        WRITE_REGISTER_USHORT((PUSHORT)(Common + VIO_COMMON_QUEUE_MSIX_VECTOR), VIO_NO_VECTOR);

        Adapter->Notify[Queue] = (PUSHORT)(Bars[Notify->Bar]->TranslatedAddress +
                                           Notify->Offset +
                                           Notify->NotifyOffMultiplier *
                                           READ_REGISTER_USHORT((PUSHORT)(Common + VIO_COMMON_QUEUE_NOTIFY_OFF)));

        WRITE_REGISTER_USHORT((PUSHORT)(Common + VIO_COMMON_QUEUE_ENABLE), 1);
    }

    VioWriteStatus(Adapter, VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER |
                            VIRTIO_STATUS_FEATURES_OK | VIRTIO_STATUS_DRIVER_OK);

    VioNotify(Adapter, VIO_QUEUE_RX);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
VioInitializeController(
    _In_ PKDNET_SHARED_DATA KdNet)
{
    NTSTATUS Status;

    Status = VioStartModern(KdNet);
    if (!NT_SUCCESS(Status))
        return STATUS_UNSUCCESSFUL;

    return Status;
}

VOID
NTAPI
VioShutdownController(
    _In_ PVOID Context)
{
    PVIO_ADAPTER Adapter = Context;

    /* Let every queued frame leave first */
    while (READ_REGISTER_USHORT(&Adapter->TxQueue.UsedIndex) != Adapter->TxAvail)
        KeStallExecutionProcessor(1000);

    VioWriteStatus(Adapter, 0);
    while (VioReadStatus(Adapter) != 0)
        KeStallExecutionProcessor(1000);
}

NTSTATUS
NTAPI
VioGetTxPacket(
    _In_ PVOID Context,
    _Out_ PULONG Handle)
{
    PVIO_ADAPTER Adapter = Context;
    ULONG Index;

    Index = Adapter->TxFreeHead;
    if (Index < VIO_QUEUE_SIZE)
    {
        Adapter->TxFreeHead = Adapter->TxQueue.Desc[Index].Next;
    }
    else
    {
        /* Nothing free, take back a descriptor the device is done with */
        if (Adapter->TxUsed == READ_REGISTER_USHORT(&Adapter->TxQueue.UsedIndex))
            return STATUS_IO_TIMEOUT;

        Index = Adapter->TxQueue.UsedRing[Adapter->TxUsed % VIO_QUEUE_SIZE].Id;
        Adapter->TxUsed++;
    }

    *Handle = Index | TRANSMIT_HANDLE;
    return STATUS_SUCCESS;
}

/**
 * @brief Puts one transmit descriptor back on the free list.
 */
static
VOID
VioReclaimTx(
    _In_ PVIO_ADAPTER Adapter)
{
    USHORT Index;

    Index = (USHORT)Adapter->TxQueue.UsedRing[Adapter->TxUsed % VIO_QUEUE_SIZE].Id;
    Adapter->TxQueue.Desc[Index].Next = Adapter->TxFreeHead;
    Adapter->TxFreeHead = Index;
    Adapter->TxUsed++;
}

NTSTATUS
NTAPI
VioSendTxPacket(
    _In_ PVOID Context,
    _In_ ULONG Handle,
    _In_ ULONG Length)
{
    PVIO_ADAPTER Adapter = Context;
    USHORT Index = (USHORT)Handle;
    USHORT Pending;
    ULONG Waited;

    Adapter->TxQueue.Desc[Index].Next = 0;
    Adapter->TxQueue.Desc[Index].Length = Adapter->HeaderLength + Length;
    Adapter->TxQueue.AvailRing[Adapter->TxAvail % VIO_QUEUE_SIZE] = Index;
    Adapter->TxAvail++;

    KeMemoryBarrier();
    WRITE_REGISTER_USHORT(&Adapter->TxQueue.AvailIndex, Adapter->TxAvail);
    VioNotify(Adapter, VIO_QUEUE_TX);

    if (Handle & TRANSMIT_ASYNC)
        return STATUS_SUCCESS;

    /*
     * Wait while the device still sits on the frame before this one, then take
     * back everything that was posted.
     */
    Waited = 0;
    while (Adapter->TxUsed != Adapter->TxAvail)
    {
        Pending = (USHORT)(Adapter->TxAvail - 1);
        if (READ_REGISTER_USHORT(&Adapter->TxQueue.UsedIndex) == Pending)
        {
            if (Waited > VIO_TX_TIMEOUT_US)
                return STATUS_IO_TIMEOUT;

            KeStallExecutionProcessor(VIO_TX_POLL_US);
            Waited += VIO_TX_POLL_US;
            continue;
        }

        VioReclaimTx(Adapter);
    }

    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
VioGetRxPacket(
    _In_ PVOID Context,
    _Out_ PULONG Handle,
    _Out_ PVOID *Packet,
    _Out_ PULONG Length)
{
    PVIO_ADAPTER Adapter = Context;
    PVIRTQ_USED_ELEM Used;
    USHORT Index;

    if (Adapter->RxUsed == READ_REGISTER_USHORT(&Adapter->RxQueue.UsedIndex))
        return STATUS_IO_TIMEOUT;

    Used = &Adapter->RxQueue.UsedRing[Adapter->RxUsed % VIO_QUEUE_SIZE];
    Index = (USHORT)Used->Id;

    /* The descriptor keeps the frame length until it is handed back */
    Adapter->RxQueue.Desc[Index].Length = Used->Length;
    Adapter->RxUsed++;

    *Length = Adapter->RxQueue.Desc[Index].Length - Adapter->HeaderLength;
    *Handle = Index;
    *Packet = &Adapter->RxBuffer[Index][Adapter->HeaderLength];
    return STATUS_SUCCESS;
}

VOID
NTAPI
VioReleaseRxPacket(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PVIO_ADAPTER Adapter = Context;
    USHORT Index = (USHORT)Handle;

    Adapter->RxQueue.Desc[Index].Length = VIO_BUFFER_SIZE;
    Adapter->RxQueue.AvailRing[Adapter->RxAvail % VIO_QUEUE_SIZE] = Index;
    Adapter->RxAvail++;

    KeMemoryBarrier();
    WRITE_REGISTER_USHORT(&Adapter->RxQueue.AvailIndex, Adapter->RxAvail);
    VioNotify(Adapter, VIO_QUEUE_RX);
}

PVOID
NTAPI
VioGetPacketAddress(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PVIO_ADAPTER Adapter = Context;
    USHORT Index = (USHORT)Handle;

    if (Handle & TRANSMIT_HANDLE)
        return &Adapter->TxBuffer[Index][Adapter->HeaderLength];

    return &Adapter->RxBuffer[Index][Adapter->HeaderLength];
}

ULONG
NTAPI
VioGetPacketLength(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PVIO_ADAPTER Adapter = Context;

    if (Handle & TRANSMIT_HANDLE)
        return VIO_BUFFER_SIZE - Adapter->HeaderLength;

    return Adapter->RxQueue.Desc[(USHORT)Handle].Length - Adapter->HeaderLength;
}
