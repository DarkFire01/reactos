/*
 * PROJECT:     ReactOS Broadcom KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetXtreme (tg3 class) family commands for the front end
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "tg3.h"

#define TG3_RX_FILTER_MASK  (TG3_RX_MASK_UNICAST | TG3_RX_MASK_BROADCAST | \
                             TG3_RX_MASK_ALL_MULTICAST | TG3_RX_MASK_PROMISCUOUS)

TG3_ADAPTER Tg3Adapter;

/* Services the chip with its interrupt line held off, twice if it was busy */
static
VOID
Tg3Poll(
    _In_ PTG3_ADAPTER Adapter)
{
    Tg3Write(Adapter, MAILBOX_INTERRUPT_0, 1);
    Tg3ServiceInterrupts(Adapter);
    Tg3Write(Adapter, MAILBOX_INTERRUPT_0, 0);
    Tg3Read(Adapter, MAILBOX_INTERRUPT_0);

    if (Adapter->StatusBlock->Status & SD_STATUS_UPDATED)
        Tg3ServiceInterrupts(Adapter);
}

static
VOID
NTAPI
Tg3ResetState(VOID)
{
    RtlZeroMemory(&Tg3Adapter, sizeof(Tg3Adapter));
}

/**
 * @brief Claims the device by the ID the chip shows at the start of BAR 0.
 *
 * The config mirror reads after the ID match change nothing; they are kept
 * so the chip sees the same accesses.
 */
static
BOOLEAN
NTAPI
Tg3IsSupported(VOID)
{
    ULONG VendorDevice, Value, Rev, Asic;

    VendorDevice = BcmReadBar32(0);
    if (!Tg3IsSupportedId(VendorDevice))
        return FALSE;

    BcmReadBar32(TG3PCI_SUBSYSVENID);
    Value = BcmReadBar32(TG3PCI_MISC_HOST_CTRL);
    Rev = Value >> 16;
    if ((Value >> 28) == ASIC_REV_USE_PROD_ID_REG)
        Rev = BcmReadBar32(TG3PCI_PRODID_ASICREV);

    Asic = Rev >> 12;
    if ((Asic > 0x0C || ((0x1F70 >> Asic) & 1) == 0) &&
        Asic != ASIC_REV_5761 && Asic != ASIC_REV_5784 &&
        Asic != ASIC_REV_5785 && Asic != ASIC_REV_57780)
    {
        BcmReadBar32(TG3PCI_PCISTATE);
    }

    return TRUE;
}

static
BOOLEAN
NTAPI
Tg3Probe(VOID)
{
    Tg3GetAdapterInfo(&Tg3Adapter, TRUE);
    return TRUE;
}

static
BOOLEAN
NTAPI
Tg3IsStopped(VOID)
{
    return Tg3Adapter.State == TG3_STATE_STOPPED;
}

static
BOOLEAN
NTAPI
Tg3Start(VOID)
{
    if (Tg3Adapter.State != TG3_STATE_STOPPED)
        return FALSE;

    Tg3Adapter.TxQueued = 0;
    Tg3Adapter.TxCompleted = 0;
    Tg3Adapter.State = TG3_STATE_STARTED;
    return TRUE;
}

static
BOOLEAN
NTAPI
Tg3GetInitInfo(
    _Out_ PBCM_INIT_INFO Info)
{
    PTG3_ADAPTER Adapter = &Tg3Adapter;

    if (Adapter->State == TG3_STATE_STOPPED)
        return FALSE;

    Tg3DefaultConfig(Adapter);
    Adapter->MemoryRequired = Tg3MemoryRequired(Adapter);

    Info->MemoryRequired = Adapter->MemoryRequired;
    Info->TxBufferSize = TG3_MTU;
    Info->RxBufferSize = TG3_MTU;
    return TRUE;
}

static
BCM_INIT_RESULT
NTAPI
Tg3Initialize(
    _In_ PBCM_INIT_PARAMS Params,
    _Out_ PULONG LinkSpeed,
    _Out_ PULONG LinkDuplex)
{
    PTG3_ADAPTER Adapter = &Tg3Adapter;
    PHYSICAL_ADDRESS Physical;

    /* The front end never reports link speed or duplex for this family */
    *LinkSpeed = 0;
    *LinkDuplex = 0;

    if (Adapter->State == TG3_STATE_STOPPED)
        return BcmInitFailed;

    if (Adapter->State == TG3_STATE_INITIALIZED)
        return BcmInitAlreadyDone;

    if (Params->MemoryLength < Adapter->MemoryRequired)
        return BcmInitFailed;

    Adapter->CableDetect = TRUE;

    Physical = BcmPhysical(Params->Memory);
    Adapter->Memory = (PUCHAR)(((ULONG_PTR)Params->Memory + TG3_ALLOC_ALIGN - 1) & ~(ULONG_PTR)(TG3_ALLOC_ALIGN - 1));
    Adapter->MemoryPhysical.QuadPart = (Physical.QuadPart + TG3_ALLOC_ALIGN - 1) & ~(LONGLONG)(TG3_ALLOC_ALIGN - 1);
    Adapter->MemoryLength = Params->MemoryLength;
    Adapter->MemoryUsed = 0;

    if (!Tg3GetAdapterInfo(Adapter, FALSE))
        return BcmInitFailed;

    /* Serdes parts and the 5785 external PHY are not brought up here */
    if ((Adapter->Flags & TG3_FLAG_FIBER) || TG3_ASIC(Adapter->ChipRevId) == ASIC_REV_5785)
        return BcmInitFailed;

    if (Adapter->CableDetect && !Tg3PhyLinkPresent(Adapter))
        return BcmInitNoMedia;

    Adapter->InterruptsMasked = TRUE;
    if (!Tg3InitializeAdapter(Adapter))
        return BcmInitFailed;

    Tg3EnableInterrupts(Adapter);
    if (Adapter->CableDetect)
        Tg3WaitForLink(Adapter);

    Adapter->State = TG3_STATE_INITIALIZED;
    return BcmInitSuccess;
}

static
BOOLEAN
NTAPI
Tg3DisableInterrupts(VOID)
{
    if (Tg3Adapter.State != TG3_STATE_INITIALIZED)
        return FALSE;

    Tg3Adapter.InterruptsMasked = TRUE;
    Tg3EnableInterrupts(&Tg3Adapter);
    return TRUE;
}

static
BOOLEAN
NTAPI
Tg3GetStationAddress(
    _Out_writes_(6) PUCHAR Address)
{
    if (Tg3Adapter.State != TG3_STATE_INITIALIZED)
        return FALSE;

    RtlCopyMemory(Address, Tg3Adapter.StationAddress, sizeof(Tg3Adapter.StationAddress));
    return TRUE;
}

/* Unicast, broadcast, every multicast and promiscuous on top of the defaults */
static
BOOLEAN
NTAPI
Tg3EnableReceive(VOID)
{
    PTG3_ADAPTER Adapter = &Tg3Adapter;

    if (Adapter->State != TG3_STATE_INITIALIZED)
        return FALSE;

    Adapter->ReceiveMask |= TG3_RX_FILTER_MASK;
    Tg3SetReceiveMask(Adapter, Adapter->ReceiveMask);
    return TRUE;
}

static
BOOLEAN
NTAPI
Tg3PollReceive(
    _Out_ PULONG Length)
{
    PTG3_ADAPTER Adapter = &Tg3Adapter;
    PTG3_PACKET Packet;

    if (Adapter->State != TG3_STATE_INITIALIZED)
        return FALSE;

    Tg3Poll(Adapter);

    Packet = Tg3QueuePeek(&Adapter->RxReceived);
    *Length = Packet ? Packet->Length : 0;
    return TRUE;
}

static
BOOLEAN
NTAPI
Tg3Receive(
    _Out_writes_bytes_(Size) PVOID Buffer,
    _In_ ULONG Size)
{
    PTG3_ADAPTER Adapter = &Tg3Adapter;
    PTG3_PACKET Packet;
    ULONG Length;

    if (Adapter->State != TG3_STATE_INITIALIZED)
        return FALSE;

    Tg3Poll(Adapter);

    Packet = Tg3QueuePop(&Adapter->RxReceived);
    if (Packet == NULL)
        return FALSE;

    Length = min(Packet->Length, Size);
    RtlCopyMemory(Buffer, Packet->Buffer, (USHORT)Length);

    Tg3QueuePush(&Adapter->RxFree, Packet);
    Tg3PostRxBuffers(Adapter);
    return TRUE;
}

static
BOOLEAN
NTAPI
Tg3Transmit(
    _In_reads_bytes_(Length) PVOID Frame,
    _In_ ULONG Length)
{
    PTG3_ADAPTER Adapter = &Tg3Adapter;
    PTG3_PACKET Packet;

    if (Adapter->State != TG3_STATE_INITIALIZED)
        return FALSE;

    Packet = Tg3QueuePop(&Adapter->TxFree);
    if (Packet == NULL)
        return FALSE;

    Packet->FramePhysical = BcmPhysical(Frame);
    Packet->Frame = Frame;
    Packet->Length = Length;
    Packet->FragmentLength = Length;
    Packet->FragmentCount = 1;
    Packet->Flags = 0;

    Tg3QueueSend(Adapter, Packet);
    Adapter->TxQueued++;
    return TRUE;
}

static
BOOLEAN
NTAPI
Tg3PollTransmit(
    _Out_ PBOOLEAN Done)
{
    PTG3_ADAPTER Adapter = &Tg3Adapter;
    PTG3_PACKET Packet;
    ULONG Reported;

    *Done = FALSE;
    if (Adapter->State != TG3_STATE_INITIALIZED)
        return FALSE;

    /* Older chips can starve the buffer manager; recycle one frame when they do */
    if (!Tg3Is5705Class(Adapter) && Adapter->TxQueued > Adapter->TxCompleted)
    {
        if ((Tg3Read(Adapter, BUFMGR_RX_MB_FREE) & 0xFFFF) < Tg3Read(Adapter, BUFMGR_MB_HIGH_WATER) &&
            Adapter->RxReceived.Count != 0)
        {
            Packet = Tg3QueuePop(&Adapter->RxReceived);
            Tg3QueuePush(&Adapter->RxFree, Packet);
            Tg3PostRxBuffers(Adapter);
        }
    }

    Tg3Poll(Adapter);

    for (Reported = 0; Reported < 32; Reported++)
    {
        Packet = Tg3QueuePop(&Adapter->TxDone);
        if (Packet == NULL)
            break;

        Adapter->TxCompleted++;
        Tg3QueuePush(&Adapter->TxFree, Packet);
        *Done = TRUE;
    }

    return TRUE;
}

static
VOID
NTAPI
Tg3Shutdown(VOID)
{
    if (Tg3Adapter.State != TG3_STATE_INITIALIZED)
        return;

    Tg3Halt(&Tg3Adapter);
    Tg3Adapter.AdapterReady = FALSE;
    Tg3Adapter.State = TG3_STATE_STARTED;
}

static
VOID
NTAPI
Tg3Stop(VOID)
{
    if (Tg3Adapter.State == TG3_STATE_STARTED)
        Tg3Adapter.State = TG3_STATE_STOPPED;
}

const BCM_FAMILY Tg3Family =
{
    Tg3ResetState,
    Tg3IsSupported,
    Tg3Probe,
    Tg3IsStopped,
    Tg3Start,
    Tg3GetInitInfo,
    Tg3Initialize,
    Tg3DisableInterrupts,
    Tg3GetStationAddress,
    Tg3EnableReceive,
    Tg3PollReceive,
    Tg3Receive,
    Tg3Transmit,
    Tg3PollTransmit,
    Tg3Shutdown,
    Tg3Stop
};
