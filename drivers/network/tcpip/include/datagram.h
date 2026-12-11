/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS TCP/IP protocol driver
 * FILE:        include/datagram.h
 * PURPOSE:     Datagram types and constants
 */

#pragma once

#include <titypes.h>
#include <drivers/tcpip/dgraminfo.h>

NTSTATUS DGReceiveDatagram(
    PADDRESS_FILE AddrFile,
    PTDI_CONNECTION_INFORMATION ConnInfo,
    PCHAR Buffer,
    ULONG ReceiveLength,
    ULONG ReceiveFlags,
    PTDI_CONNECTION_INFORMATION ReturnInfo,
    PULONG BytesReceived,
    PDATAGRAM_COMPLETION_ROUTINE Complete,
    PVOID Context,
    PIRP Irp);

BOOLEAN DGRemoveIRP(
    PADDRESS_FILE AddrFile,
    PIRP Irp);

VOID DGDeliverData(
  PADDRESS_FILE AddrFile,
  PIP_INTERFACE Interface,
  PIP_ADDRESS SrcAddress,
  PIP_ADDRESS DstAddress,
  USHORT SrcPort,
  USHORT DstPort,
  PIP_PACKET IPPacket,
  UINT DataSize);

PTCPIP_DGRAM_SEND_INFO
DGGetSendInfo(
    _In_ PTDI_CONNECTION_INFORMATION ConnInfo);

NTSTATUS
DGSelectSendRoute(
    _In_ PADDRESS_FILE AddrFile,
    _In_opt_ PTCPIP_DGRAM_SEND_INFO SendInfo,
    _In_ PIP_ADDRESS RemoteAddress,
    _Out_ PIP_ADDRESS LocalAddress,
    _Out_ struct NEIGHBOR_CACHE_ENTRY **Neighbor);

VOID
DGApplySendInfo(
    _In_opt_ PTCPIP_DGRAM_SEND_INFO SendInfo,
    _Inout_ PIP_PACKET Packet);

/* EOF */
