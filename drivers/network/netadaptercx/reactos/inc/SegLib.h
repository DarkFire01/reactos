/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Software checksum and segmentation of transmit packets
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <BatchingLib.h>

#define SEGLIB_OFFLOAD_PERFORM_NONE 0x00000000
#define SEGLIB_OFFLOAD_PERFORM_CSO 0x00000001
#define SEGLIB_OFFLOAD_PERFORM_LSO 0x00000002
#define SEGLIB_OFFLOAD_PERFORM_USO 0x00000004

#define SEGLIB_OFFLOAD_OVERRIDE_INFO_CSO_SET 0x00000001

typedef struct _SEGLIB_CONTEXT
{
    BATCHING_LIB_CONTEXT *BatchingLibContext;
    PVOID Reserved[3];
} SEGLIB_CONTEXT, *PSEGLIB_CONTEXT;

#ifdef __cplusplus
enum class SEGLIB_NBL_DIRECTION
{
    TxtoTx = 0,
    RxtoRx = 1,
    RxtoTx = 2,
};
#endif

typedef struct _SEGLIB_CHKSUM_OFFLOAD_INFO
{
    BOOLEAN PerformChecksumOffload;
    NDIS_TCP_IP_CHECKSUM_NET_BUFFER_LIST_INFO ChecksumInfo;
} SEGLIB_CHKSUM_OFFLOAD_INFO;

typedef struct _SEGLIB_OFFLOAD_OVERRIDE_INFO
{
    ULONG OffloadDataSet;
    SEGLIB_CHKSUM_OFFLOAD_INFO ChecksumOffloadInfo;
#ifdef __cplusplus
    SEGLIB_NBL_DIRECTION NblDirection;
#else
    ULONG NblDirection;
#endif
} SEGLIB_OFFLOAD_OVERRIDE_INFO;

VOID
SegLibInitialize(
    _In_ BATCHING_LIB_CONTEXT *BatchingLibContext,
    _Out_ SEGLIB_CONTEXT *Context);

VOID
SegLibUninitialize(
    _Inout_ SEGLIB_CONTEXT *Context);

/* Splits an LSO packet into one NET_BUFFER per segment */
NTSTATUS
SegLibCreateMultiNbNblClone(
    _In_ SEGLIB_CONTEXT *Context,
    _In_ NET_BUFFER_LIST *SourceNbl,
    _In_ BOOLEAN CloneContext,
    _In_ UINT8 IpHeaderOffset,
    _In_opt_ SEGLIB_OFFLOAD_OVERRIDE_INFO *OverrideInfo,
    _In_opt_ PVOID PoolHandle,
    _In_opt_ PVOID AllocationContext,
    _In_ ULONG ContextSize,
    _In_ ULONG BackfillSize,
    _Out_ NET_BUFFER_LIST **OutputNbl,
    _Out_ ULONG *DataOffset,
    _Out_ ULONG *OffloadsPerformed);

/* Splits a USO packet into one NET_BUFFER per datagram */
NTSTATUS
SegLibCreateMultiNbNblUsoClone(
    _In_ SEGLIB_CONTEXT *Context,
    _In_ NET_BUFFER_LIST *SourceNbl,
    _In_ BOOLEAN CloneContext,
    _In_ UINT8 IpHeaderOffset,
    _In_opt_ SEGLIB_OFFLOAD_OVERRIDE_INFO *OverrideInfo,
    _In_opt_ PVOID PoolHandle,
    _In_opt_ PVOID AllocationContext,
    _In_ ULONG ContextSize,
    _In_ ULONG BackfillSize,
    _Out_ NET_BUFFER_LIST **OutputNbl,
    _Out_ ULONG *DataOffset,
    _Out_ ULONG *OffloadsPerformed);

VOID
SegLibFreeMultiNbNblClone(
    _In_ NET_BUFFER_LIST *NetBufferList,
    _In_ ULONG DataOffset);

/* Writes the IP, TCP and UDP checksums the stack asked the NIC for */
NTSTATUS
SegLibDeferredChecksumPacket(
    _In_ BATCHING_BUFFER_CONTEXT *BatchContext,
    _Inout_ NET_BUFFER *NetBuffer,
    _In_ NDIS_TCP_IP_CHECKSUM_NET_BUFFER_LIST_INFO const &ChecksumInfo,
    _In_ ULONG IpHeaderOffset,
    _In_ ULONG TransportHeaderOffset,
    _In_ BOOLEAN IsIPv6);
