/*
 * PROJECT:     ReactOS Qualcomm Atheros KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Controller entry points and packet handling
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdatl.h"

/* Link wait at startup, in milliseconds */
#define ATL_LINK_TIMEOUT_MS         5000

/* Transmit completion wait: 50000 polls, 4 microseconds apart */
#define ATL_TX_POLL_TRIES           50000
#define ATL_TX_POLL_US              4

#define ATL_DMA_CHANNELS            2

/* FUNCTIONS ******************************************************************/

/**
 * @brief Sorts the device into a chip class and reads its PCI identity.
 */
static
NTSTATUS
AtlIdentifyChip(
    _In_ PATL_ADAPTER Adapter)
{
    USHORT DeviceId = Adapter->DeviceId;
    USHORT Variant = DeviceId & 0xF;

    KdNetHardwareID = DeviceId;

    if (Variant == 0 && DeviceId >= 0x1090 && DeviceId <= 0x10F0)
    {
        Adapter->Chip = ATL_CHIP_ALX_FAST;
    }
    else if (Variant == 1 &&
             ((DeviceId >= 0x1091 && DeviceId <= 0x10F1) ||
              (DeviceId >= 0xE091 && DeviceId <= 0xE0F1)))
    {
        Adapter->Chip = ATL_CHIP_ALX_GIGA;
    }
    else
    {
        switch (DeviceId)
        {
            case ATL_DEV_L2C:
                Adapter->Chip = ATL_CHIP_L2C;
                break;

            case ATL_DEV_L1C:
                Adapter->Chip = ATL_CHIP_L1C;
                break;

            case ATL_DEV_L1D:
            case ATL_DEV_L1D_2:
                Adapter->Chip = ATL_CHIP_L1D;
                break;

            case ATL_DEV_L2CB:
            case ATL_DEV_L2CB2:
                Adapter->Chip = ATL_CHIP_L2CB;
                break;

            default:
                Adapter->Chip = ATL_CHIP_UNSUPPORTED;
                KdNetErrorString = (PWCHAR)L"Unsupported QCA chip.";
                return STATUS_NO_SUCH_DEVICE;
        }
    }

    AtlWrite32(Adapter, ATL_REG_CHIP_PROBE, ATL_CHIP_PROBE_PATTERN);

    AtlReadPciConfig(Adapter, &Adapter->Revision, ATL_PCI_CFG_REVISION, sizeof(Adapter->Revision));
    AtlReadPciConfig(Adapter, &Adapter->SubVendorId, ATL_PCI_CFG_SUBVENDOR_ID, sizeof(Adapter->SubVendorId));
    AtlReadPciConfig(Adapter, &Adapter->SubSystemId, ATL_PCI_CFG_SUBSYSTEM_ID, sizeof(Adapter->SubSystemId));
    return STATUS_SUCCESS;
}

/**
 * @brief Board specific tweaks; Windows turns every one of them off.
 */
static
VOID
AtlApplyBoardQuirks(
    _In_ PATL_ADAPTER Adapter)
{
    Adapter->CableDetectPatch = FALSE;
    Adapter->PhyMiscPatch = FALSE;
    Adapter->ExtSyncPatch = FALSE;
    Adapter->LinkPatch = FALSE;
    Adapter->DmaChannels = ATL_DMA_CHANNELS;
}

static
BOOLEAN
AtlWaitForTransmit(
    _In_ PATL_ADAPTER Adapter)
{
    USHORT Consumer;
    ULONG Try;

    for (Try = 0; Try < ATL_TX_POLL_TRIES; Try++)
    {
        Consumer = AtlRead16(Adapter, ATL_REG_TPD_PRI0_CIDX);
        if (Consumer == Adapter->TxProducer)
        {
            Adapter->TxConsumer = Consumer;
            return TRUE;
        }

        KeStallExecutionProcessor(ATL_TX_POLL_US);
    }

    return FALSE;
}

NTSTATUS
NTAPI
AtlInitializeController(
    _In_ PKDNET_SHARED_DATA KdNet)
{
    PATL_ADAPTER Adapter = KdNet->Hardware;
    struct _DEBUG_DEVICE_DESCRIPTOR *Device = KdNet->Device;
    PDEBUG_DEVICE_ADDRESS Bar = NULL;
    UCHAR Address[6];
    NTSTATUS Status;
    ULONG Index;

    Adapter->KdNet = KdNet;

    if (Device->BaseClass != PCI_CLASS_NETWORK_CTLR || Device->VendorID != ATL_PCI_VENDOR_ID)
    {
        KdNetErrorString = (PWCHAR)L"Not a Qualcomm Atheros network controller.";
        return STATUS_NO_SUCH_DEVICE;
    }

    for (Index = 0; Index < MAXIMUM_DEBUG_BARS; Index++)
    {
        if (Device->BaseAddress[Index].Valid &&
            Device->BaseAddress[Index].Type == CmResourceTypeMemory &&
            Device->BaseAddress[Index].TranslatedAddress != NULL)
        {
            Bar = &Device->BaseAddress[Index];
            break;
        }
    }

    if (Bar == NULL)
    {
        KdNetErrorString = (PWCHAR)L"No valid device register BaseAddress found.";
        return STATUS_UNSUCCESSFUL;
    }

    Adapter->Registers = Bar->TranslatedAddress;
    Adapter->DeviceId = Device->DeviceID;

    Status = AtlIdentifyChip(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;

    AtlApplyBoardQuirks(Adapter);

    AtlReadPermanentAddress(Adapter, Address);
    RtlCopyMemory(KdNet->TargetMacAddress, Address, sizeof(Address));

    if (!AtlStartHardware(Adapter))
    {
        KdNetErrorString = (PWCHAR)L"Failed to initialize Qualcomm Atheros NIC hardware.";
        return STATUS_UNSUCCESSFUL;
    }

    if (!AtlWaitForLink(Adapter, ATL_LINK_TIMEOUT_MS))
    {
        KdNetErrorString = (PWCHAR)L"Qualcomm Atheros NIC failed to link up.  Is it plugged in?";
        return STATUS_UNSUCCESSFUL;
    }

    AtlApplyLinkSettings(Adapter);
    return STATUS_SUCCESS;
}

VOID
NTAPI
AtlShutdownController(
    _In_ PVOID Context)
{
    PATL_ADAPTER Adapter = Context;

    AtlWaitForTransmit(Adapter);
    AtlResetMac(Adapter);
}

/**
 * @brief Hands out the next transmit descriptor.
 *
 * Only one frame may be outstanding; until the last one completes there is
 * nothing to give.
 */
NTSTATUS
NTAPI
AtlGetTxPacket(
    _In_ PVOID Context,
    _Out_ PULONG Handle)
{
    PATL_ADAPTER Adapter = Context;
    PATL_TPD Tpd;
    USHORT Index;
    USHORT Next;

    if (Adapter == NULL || Handle == NULL)
        return STATUS_INVALID_PARAMETER;

    Index = Adapter->TxProducer;
    if (Index != Adapter->TxConsumer)
        return STATUS_IO_TIMEOUT;

    *Handle = Index | TRANSMIT_HANDLE;

    Tpd = &Adapter->TxRing[Index];
    Tpd->Length = 0;
    Tpd->Flags &= ~(ATL_TPD_EOP | ATL_TPD_ETHTYPE);

    Next = Index + 1;
    if (Next >= ATL_TX_RING_SIZE)
        Next = 0;

    Adapter->TxProducer = Next;
    Adapter->TxConsumer = Next;
    return STATUS_SUCCESS;
}

/**
 * @brief Queues the frame and waits for the chip to take it, even for async sends.
 */
NTSTATUS
NTAPI
AtlSendTxPacket(
    _In_ PVOID Context,
    _In_ ULONG Handle,
    _In_ ULONG Length)
{
    PATL_ADAPTER Adapter = Context;
    ULONG Index = Handle & ATL_HANDLE_INDEX_MASK;
    PATL_TPD Tpd;

    if (Adapter == NULL || !(Handle & TRANSMIT_HANDLE))
        return STATUS_INVALID_PARAMETER;

    if (Index >= ATL_TX_RING_SIZE || Length > ATL_MAX_FRAME_LENGTH)
        return STATUS_INVALID_PARAMETER;

    Tpd = &Adapter->TxRing[Index];
    Tpd->Length = (USHORT)Length;
    Tpd->Flags |= ATL_TPD_EOP;

    AtlWrite16(Adapter, ATL_REG_TPD_PRI0_PIDX, Adapter->TxProducer);

    if (!AtlWaitForTransmit(Adapter))
        return STATUS_IO_TIMEOUT;

    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
AtlGetRxPacket(
    _In_ PVOID Context,
    _Out_ PULONG Handle,
    _Out_ PVOID *Packet,
    _Out_ PULONG Length)
{
    PATL_ADAPTER Adapter = Context;
    ULONG Index = Adapter->RxConsumer;
    PATL_RRD Rrd = &Adapter->RxReturnRing[Index];

    if (!(Rrd->Status & ATL_RRD_UPDATED))
        return STATUS_IO_TIMEOUT;

    *Packet = Adapter->RxBuffer[Index];
    *Length = (Rrd->Status & ATL_RRD_PKTLEN_MASK) - ATL_FCS_LENGTH;
    *Handle = Index;

    Index++;
    if (Index >= ATL_RX_RING_SIZE)
        Index = 0;

    Adapter->RxConsumer = Index;
    return STATUS_SUCCESS;
}

VOID
NTAPI
AtlReleaseRxPacket(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PATL_ADAPTER Adapter = Context;
    USHORT Index = (USHORT)Handle;
    USHORT Producer;

    RtlZeroMemory(Adapter->RxBuffer[Index], sizeof(Adapter->RxBuffer[Index]));
    RtlZeroMemory(&Adapter->RxReturnRing[Index], sizeof(Adapter->RxReturnRing[Index]));

    Producer = Adapter->RxProducer + 1;
    if (Producer >= ATL_RX_RING_SIZE)
        Producer = 0;

    Adapter->RxProducer = Producer;
    AtlWrite32(Adapter, ATL_REG_RFD_PIDX, Producer);
}

PVOID
NTAPI
AtlGetPacketAddress(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PATL_ADAPTER Adapter = Context;

    if (Handle & TRANSMIT_HANDLE)
        return Adapter->TxBuffer;

    return Adapter->RxBuffer[Handle];
}

ULONG
NTAPI
AtlGetPacketLength(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PATL_ADAPTER Adapter = Context;

    if (Handle & TRANSMIT_HANDLE)
        return Adapter->TxRing[Handle & ATL_HANDLE_INDEX_MASK].Length;

    return (Adapter->RxReturnRing[Handle].Status & ATL_RRD_PKTLEN_MASK) - ATL_FCS_LENGTH;
}
