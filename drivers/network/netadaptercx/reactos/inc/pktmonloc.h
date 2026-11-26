/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Packet monitor drop reasons and locations
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

typedef enum _PKTMON_DROP_REASON_NETCX
{
    PktMonDrop_NetCx_NicQueueStop = 1,
    PktMonDrop_NetCx_InvalidNetBufferLength,
    PktMonDrop_NetCx_LSOFailure,
    PktMonDrop_NetCx_USOFailure,
    PktMonDrop_NetCx_BufferBounceFailureAndPacketIgnore,
    PktMonDrop_NetCx_SoftwareChecksumFailure,
} PKTMON_DROP_REASON_NETCX;

#define PMLOC_NETCX_NIC_QUEUE_STOP 1
#define PMLOC_NETCX_INVALID_NETBUFFER_LENGTH 2
#define PMLOC_NETCX_NBL_LSO_FAILURE 3
#define PMLOC_NETCX_NBL_USO_FAILURE 4
#define PMLOC_NETCX_BUFFER_BOUNCE_FAILURE 5
#define PMLOC_NETCX_SOFTWARE_CHECKSUM_FAILURE 6
