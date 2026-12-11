/*
 * PROJECT:     ReactOS TCP/IP protocol driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Per datagram details passed between tcpip and AFD
 */

#pragma once

/* Marks an options block as one of the structures below */
#define TCPIP_DGRAM_INFO_SIGNATURE 0x49444754

/**
 * @brief Details of one received datagram.
 *
 * AFD points ReturnDatagramInformation->Options at this block, tcpip fills it in.
 */
typedef struct _TCPIP_DGRAM_RECEIVE_INFO
{
    ULONG Signature;
    ULONG Flags;
    ULONG InterfaceIndex;
    USHORT AddressType;
    UCHAR Ttl;
    UCHAR Tos;
    UCHAR LocalAddress[16];
} TCPIP_DGRAM_RECEIVE_INFO, *PTCPIP_DGRAM_RECEIVE_INFO;

#define TCPIP_DGRAM_RECEIVE_VALID       0x0001
#define TCPIP_DGRAM_RECEIVE_BROADCAST   0x0002
#define TCPIP_DGRAM_RECEIVE_MULTICAST   0x0004

/**
 * @brief Per send overrides taken from WSASendMsg control data.
 *
 * AFD points SendDatagramInformation->Options at this block.
 */
typedef struct _TCPIP_DGRAM_SEND_INFO
{
    ULONG Signature;
    ULONG Fields;
    ULONG InterfaceIndex;
    ULONG SegmentSize;
    USHORT AddressType;
    UCHAR Ttl;
    UCHAR Tos;
    UCHAR Ecn;
    UCHAR Reserved[3];
    UCHAR SourceAddress[16];
} TCPIP_DGRAM_SEND_INFO, *PTCPIP_DGRAM_SEND_INFO;

#define TCPIP_DGRAM_SEND_SOURCE     0x0001
#define TCPIP_DGRAM_SEND_TTL        0x0002
#define TCPIP_DGRAM_SEND_TOS        0x0004
#define TCPIP_DGRAM_SEND_ECN        0x0008
#define TCPIP_DGRAM_SEND_SEGMENT    0x0010
