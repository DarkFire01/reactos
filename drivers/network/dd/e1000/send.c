/*
 * PROJECT:     ReactOS Intel PRO/1000 Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Sending packets
 * COPYRIGHT:   Copyright 2018 Mark Jansen <mark.jansen@reactos.org>
 *              Copyright 2019 Victor Perevertkin <victor.perevertkin@reactos.org>
 */

#include "nic.h"

#include <debug.h>

/**
 * @brief Number of transmit descriptors the driver may still fill.
 */
static
ULONG
NICFreeTxDescriptors(
    _In_ PE1000_ADAPTER Adapter)
{
    if (Adapter->TxFull)
        return 0;

    /* Equal indexes without TxFull means the ring is empty */
    if (Adapter->LastTxDesc == Adapter->CurrentTxDesc)
        return NUM_TRANSMIT_DESCRIPTORS;

    return (Adapter->LastTxDesc + NUM_TRANSMIT_DESCRIPTORS - Adapter->CurrentTxDesc) % NUM_TRANSMIT_DESCRIPTORS;
}

/**
 * @brief Queues one frame, one descriptor per scatter/gather element.
 *
 * Only the last descriptor ends the packet and owns it for completion.
 */
static
VOID
NICTransmitPacket(
    _In_ PE1000_ADAPTER Adapter,
    _In_ PNDIS_PACKET Packet,
    _In_ PSCATTER_GATHER_LIST SgList)
{
    volatile PE1000_TRANSMIT_DESCRIPTOR TransmitDescriptor;
    ULONG Index;

    NDIS_DbgPrint(MAX_TRACE, ("Called.\n"));

    for (Index = 0; Index < SgList->NumberOfElements; Index++)
    {
        BOOLEAN Last = (Index + 1 == SgList->NumberOfElements);

        TransmitDescriptor = Adapter->TransmitDescriptors + Adapter->CurrentTxDesc;
        TransmitDescriptor->Address = SgList->Elements[Index].Address.QuadPart;
        TransmitDescriptor->Length = (USHORT)SgList->Elements[Index].Length;
        TransmitDescriptor->ChecksumOffset = 0;
        TransmitDescriptor->Command = E1000_TDESC_CMD_RS | E1000_TDESC_CMD_IFCS | E1000_TDESC_CMD_IDE;
        if (Last)
            TransmitDescriptor->Command |= E1000_TDESC_CMD_EOP;
        TransmitDescriptor->Status = 0;
        TransmitDescriptor->ChecksumStartField = 0;
        TransmitDescriptor->Special = 0;

        Adapter->TransmitPackets[Adapter->CurrentTxDesc] = Last ? Packet : NULL;
        Adapter->CurrentTxDesc = (Adapter->CurrentTxDesc + 1) % NUM_TRANSMIT_DESCRIPTORS;
    }

    E1000WriteUlong(Adapter, E1000_REG_TDT, Adapter->CurrentTxDesc);

    if (Adapter->CurrentTxDesc == Adapter->LastTxDesc)
    {
        NDIS_DbgPrint(MID_TRACE, ("All TX descriptors are full now\n"));
        Adapter->TxFull = TRUE;
    }
}

NDIS_STATUS
NTAPI
MiniportSend(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNDIS_PACKET Packet,
    _In_ UINT Flags)
{
    PE1000_ADAPTER Adapter = (PE1000_ADAPTER)MiniportAdapterContext;
    PSCATTER_GATHER_LIST sgList;
    ULONG TotalLength = 0;
    ULONG Index;

    sgList = NDIS_PER_PACKET_INFO_FROM_PACKET(Packet, ScatterGatherListPacketInfo);

    ASSERT(sgList != NULL);
    ASSERT(sgList->NumberOfElements != 0);

    for (Index = 0; Index < sgList->NumberOfElements; Index++)
        TotalLength += sgList->Elements[Index].Length;
    ASSERT(TotalLength <= MAXIMUM_FRAME_SIZE);

    if (sgList->NumberOfElements > NICFreeTxDescriptors(Adapter))
    {
        NDIS_DbgPrint(MIN_TRACE, ("Not enough TX descriptors for %lu elements\n", sgList->NumberOfElements));
        return NDIS_STATUS_RESOURCES;
    }

    NICTransmitPacket(Adapter, Packet, sgList);
    return NDIS_STATUS_PENDING;
}
