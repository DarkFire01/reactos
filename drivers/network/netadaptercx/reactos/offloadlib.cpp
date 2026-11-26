/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Software offload helpers used when the NIC cannot do the work itself
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * Windows links these from internal static libraries. The transmit
 * checksum is done in software here. Segmentation is refused, so a packet
 * that needed software LSO or USO is dropped. Receive coalescing passes
 * every packet through unchanged.
 */

#include <ndis_p.h>
#include <SegLib.h>
#include <rsclib.h>

#define NETCX_BATCHING_SIGNATURE 'bLxN'

/* Batching */

_Use_decl_annotations_
VOID
BLInitialize(
    BATCHING_LIB_CONTEXT *Context)
{
    RtlZeroMemory(Context, sizeof(*Context));
    Context->Signature = NETCX_BATCHING_SIGNATURE;
}

_Use_decl_annotations_
VOID
BLUninitialize(
    BATCHING_LIB_CONTEXT *Context)
{
    NT_ASSERT(Context->Signature == NETCX_BATCHING_SIGNATURE);
    Context->Signature = 0;
}

_Use_decl_annotations_
VOID
BLInitializeBatchOpContext(
    BATCHING_LIB_CONTEXT *Context,
    BATCHING_BUFFER_CONTEXT *BatchContext,
    BOOLEAN DispatchLevel,
    BOOLEAN Reserved,
    PVOID ClientContext)
{
    BatchContext->Library = Context;
    BatchContext->DispatchLevel = DispatchLevel;
    BatchContext->Reserved = Reserved;
    BatchContext->Context = ClientContext;
}

_Use_decl_annotations_
VOID
BLFlushBatchOpContext(
    BATCHING_BUFFER_CONTEXT *BatchContext)
{
    UNREFERENCED_PARAMETER(BatchContext);
}

/* Segmentation */

_Use_decl_annotations_
VOID
SegLibInitialize(
    BATCHING_LIB_CONTEXT *BatchingLibContext,
    SEGLIB_CONTEXT *Context)
{
    RtlZeroMemory(Context, sizeof(*Context));
    Context->BatchingLibContext = BatchingLibContext;
}

_Use_decl_annotations_
VOID
SegLibUninitialize(
    SEGLIB_CONTEXT *Context)
{
    Context->BatchingLibContext = nullptr;
}

static
NTSTATUS
NxSegmentationNotSupported(
    _Out_ NET_BUFFER_LIST **OutputNbl,
    _Out_ ULONG *DataOffset,
    _Out_ ULONG *OffloadsPerformed)
{
    *OutputNbl = nullptr;
    *DataOffset = 0;
    *OffloadsPerformed = SEGLIB_OFFLOAD_PERFORM_NONE;
    return STATUS_NOT_SUPPORTED;
}

_Use_decl_annotations_
NTSTATUS
SegLibCreateMultiNbNblClone(
    SEGLIB_CONTEXT *Context,
    NET_BUFFER_LIST *SourceNbl,
    BOOLEAN CloneContext,
    UINT8 IpHeaderOffset,
    SEGLIB_OFFLOAD_OVERRIDE_INFO *OverrideInfo,
    PVOID PoolHandle,
    PVOID AllocationContext,
    ULONG ContextSize,
    ULONG BackfillSize,
    NET_BUFFER_LIST **OutputNbl,
    ULONG *DataOffset,
    ULONG *OffloadsPerformed)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(SourceNbl);
    UNREFERENCED_PARAMETER(CloneContext);
    UNREFERENCED_PARAMETER(IpHeaderOffset);
    UNREFERENCED_PARAMETER(OverrideInfo);
    UNREFERENCED_PARAMETER(PoolHandle);
    UNREFERENCED_PARAMETER(AllocationContext);
    UNREFERENCED_PARAMETER(ContextSize);
    UNREFERENCED_PARAMETER(BackfillSize);

    return NxSegmentationNotSupported(OutputNbl, DataOffset, OffloadsPerformed);
}

_Use_decl_annotations_
NTSTATUS
SegLibCreateMultiNbNblUsoClone(
    SEGLIB_CONTEXT *Context,
    NET_BUFFER_LIST *SourceNbl,
    BOOLEAN CloneContext,
    UINT8 IpHeaderOffset,
    SEGLIB_OFFLOAD_OVERRIDE_INFO *OverrideInfo,
    PVOID PoolHandle,
    PVOID AllocationContext,
    ULONG ContextSize,
    ULONG BackfillSize,
    NET_BUFFER_LIST **OutputNbl,
    ULONG *DataOffset,
    ULONG *OffloadsPerformed)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(SourceNbl);
    UNREFERENCED_PARAMETER(CloneContext);
    UNREFERENCED_PARAMETER(IpHeaderOffset);
    UNREFERENCED_PARAMETER(OverrideInfo);
    UNREFERENCED_PARAMETER(PoolHandle);
    UNREFERENCED_PARAMETER(AllocationContext);
    UNREFERENCED_PARAMETER(ContextSize);
    UNREFERENCED_PARAMETER(BackfillSize);

    return NxSegmentationNotSupported(OutputNbl, DataOffset, OffloadsPerformed);
}

_Use_decl_annotations_
VOID
SegLibFreeMultiNbNblClone(
    NET_BUFFER_LIST *NetBufferList,
    ULONG DataOffset)
{
    /* No clone is ever handed out */
    UNREFERENCED_PARAMETER(NetBufferList);
    UNREFERENCED_PARAMETER(DataOffset);
    NT_ASSERT(FALSE);
}

/* Checksum */

/* Cursor over the data of a NET_BUFFER, following its MDL chain */
typedef struct _NX_NB_CURSOR
{
    PMDL Mdl;
    ULONG MdlOffset;
    ULONG Remaining;
} NX_NB_CURSOR;

static
BOOLEAN
NxCursorSeek(
    _In_ NET_BUFFER *NetBuffer,
    _In_ ULONG Offset,
    _Out_ NX_NB_CURSOR *Cursor)
{
    if (Offset > NET_BUFFER_DATA_LENGTH(NetBuffer))
        return FALSE;

    Cursor->Mdl = NET_BUFFER_CURRENT_MDL(NetBuffer);
    Cursor->MdlOffset = NET_BUFFER_CURRENT_MDL_OFFSET(NetBuffer) + Offset;
    Cursor->Remaining = NET_BUFFER_DATA_LENGTH(NetBuffer) - Offset;

    while (Cursor->Mdl != nullptr && Cursor->MdlOffset >= MmGetMdlByteCount(Cursor->Mdl))
    {
        Cursor->MdlOffset -= MmGetMdlByteCount(Cursor->Mdl);
        Cursor->Mdl = Cursor->Mdl->Next;
    }

    return (Cursor->Mdl != nullptr || Cursor->Remaining == 0);
}

/* Visits up to Length bytes; Visitor returns FALSE to stop */
template<typename TVisitor>
static
BOOLEAN
NxCursorWalk(
    _Inout_ NX_NB_CURSOR *Cursor,
    _In_ ULONG Length,
    _In_ TVisitor &&Visitor)
{
    PUCHAR base;
    ULONG chunk;

    if (Length > Cursor->Remaining)
        return FALSE;

    while (Length != 0)
    {
        if (Cursor->Mdl == nullptr)
            return FALSE;

        base = static_cast<PUCHAR>(MmGetSystemAddressForMdlSafe(Cursor->Mdl, LowPagePriority | MdlMappingNoExecute));
        if (base == nullptr)
            return FALSE;

        chunk = MmGetMdlByteCount(Cursor->Mdl) - Cursor->MdlOffset;
        if (chunk > Length)
            chunk = Length;

        Visitor(base + Cursor->MdlOffset, chunk);

        Length -= chunk;
        Cursor->Remaining -= chunk;
        Cursor->MdlOffset += chunk;

        if (Cursor->MdlOffset == MmGetMdlByteCount(Cursor->Mdl))
        {
            Cursor->Mdl = Cursor->Mdl->Next;
            Cursor->MdlOffset = 0;
        }
    }

    return TRUE;
}

static
BOOLEAN
NxPacketCopy(
    _In_ NET_BUFFER *NetBuffer,
    _In_ ULONG Offset,
    _Inout_updates_bytes_(Length) PUCHAR Buffer,
    _In_ ULONG Length,
    _In_ BOOLEAN Write)
{
    NX_NB_CURSOR cursor;
    ULONG done = 0;

    if (!NxCursorSeek(NetBuffer, Offset, &cursor))
        return FALSE;

    return NxCursorWalk(&cursor, Length, [&](PUCHAR Data, ULONG Size)
    {
        if (Write)
            RtlCopyMemory(Data, Buffer + done, Size);
        else
            RtlCopyMemory(Buffer + done, Data, Size);

        done += Size;
    });
}

/* One's complement sum in network order, Odd tracks the byte position */
static
VOID
NxChecksumAdd(
    _Inout_ ULONG64 *Sum,
    _Inout_ BOOLEAN *Odd,
    _In_reads_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length)
{
    ULONG index;

    for (index = 0; index < Length; index++)
    {
        if (*Odd)
            *Sum += Data[index];
        else
            *Sum += static_cast<ULONG64>(Data[index]) << 8;

        *Odd = !*Odd;
    }
}

static
USHORT
NxChecksumFold(
    _In_ ULONG64 Sum)
{
    while (Sum >> 16)
        Sum = (Sum & 0xffff) + (Sum >> 16);

    return static_cast<USHORT>(~Sum & 0xffff);
}

static
BOOLEAN
NxChecksumRange(
    _In_ NET_BUFFER *NetBuffer,
    _In_ ULONG Offset,
    _In_ ULONG Length,
    _Inout_ ULONG64 *Sum)
{
    NX_NB_CURSOR cursor;
    BOOLEAN odd = FALSE;

    if (!NxCursorSeek(NetBuffer, Offset, &cursor))
        return FALSE;

    return NxCursorWalk(&cursor, Length, [&](PUCHAR Data, ULONG Size)
    {
        NxChecksumAdd(Sum, &odd, Data, Size);
    });
}

static
BOOLEAN
NxWriteChecksum(
    _In_ NET_BUFFER *NetBuffer,
    _In_ ULONG Offset,
    _In_ USHORT Checksum)
{
    UCHAR bytes[2];

    bytes[0] = static_cast<UCHAR>(Checksum >> 8);
    bytes[1] = static_cast<UCHAR>(Checksum & 0xff);
    return NxPacketCopy(NetBuffer, Offset, bytes, sizeof(bytes), TRUE);
}

_Use_decl_annotations_
NTSTATUS
SegLibDeferredChecksumPacket(
    BATCHING_BUFFER_CONTEXT *BatchContext,
    NET_BUFFER *NetBuffer,
    NDIS_TCP_IP_CHECKSUM_NET_BUFFER_LIST_INFO const &ChecksumInfo,
    ULONG IpHeaderOffset,
    ULONG TransportHeaderOffset,
    BOOLEAN IsIPv6)
{
    UCHAR ipHeader[40];
    UCHAR zero[2] = { 0, 0 };
    ULONG transportLength;
    ULONG checksumOffset;
    ULONG64 sum;
    BOOLEAN odd;
    USHORT checksum;
    UCHAR protocol;

    UNREFERENCED_PARAMETER(BatchContext);

    if (TransportHeaderOffset > NET_BUFFER_DATA_LENGTH(NetBuffer) || TransportHeaderOffset < IpHeaderOffset)
        return STATUS_INVALID_PARAMETER;

    if (!IsIPv6 && ChecksumInfo.Transmit.IpHeaderChecksum)
    {
        if (!NxPacketCopy(NetBuffer, IpHeaderOffset + 10, zero, sizeof(zero), TRUE))
            return STATUS_INVALID_PARAMETER;

        sum = 0;
        if (!NxChecksumRange(NetBuffer, IpHeaderOffset, TransportHeaderOffset - IpHeaderOffset, &sum))
            return STATUS_INVALID_PARAMETER;

        if (!NxWriteChecksum(NetBuffer, IpHeaderOffset + 10, NxChecksumFold(sum)))
            return STATUS_INVALID_PARAMETER;
    }

    if (ChecksumInfo.Transmit.TcpChecksum)
    {
        protocol = 6;
        checksumOffset = TransportHeaderOffset + 16;
    }
    else if (ChecksumInfo.Transmit.UdpChecksum)
    {
        protocol = 17;
        checksumOffset = TransportHeaderOffset + 6;
    }
    else
    {
        return STATUS_SUCCESS;
    }

    transportLength = NET_BUFFER_DATA_LENGTH(NetBuffer) - TransportHeaderOffset;

    if (!NxPacketCopy(NetBuffer, checksumOffset, zero, sizeof(zero), TRUE))
        return STATUS_INVALID_PARAMETER;

    /* Pseudo header: addresses, protocol and transport length */
    sum = 0;
    odd = FALSE;

    if (IsIPv6)
    {
        UCHAR lengthAndProtocol[8];

        if (!NxPacketCopy(NetBuffer, IpHeaderOffset, ipHeader, 40, FALSE))
            return STATUS_INVALID_PARAMETER;

        NxChecksumAdd(&sum, &odd, ipHeader + 8, 32);

        lengthAndProtocol[0] = static_cast<UCHAR>(transportLength >> 24);
        lengthAndProtocol[1] = static_cast<UCHAR>(transportLength >> 16);
        lengthAndProtocol[2] = static_cast<UCHAR>(transportLength >> 8);
        lengthAndProtocol[3] = static_cast<UCHAR>(transportLength);
        lengthAndProtocol[4] = 0;
        lengthAndProtocol[5] = 0;
        lengthAndProtocol[6] = 0;
        lengthAndProtocol[7] = protocol;
        NxChecksumAdd(&sum, &odd, lengthAndProtocol, sizeof(lengthAndProtocol));
    }
    else
    {
        UCHAR protocolAndLength[4];

        if (!NxPacketCopy(NetBuffer, IpHeaderOffset, ipHeader, 20, FALSE))
            return STATUS_INVALID_PARAMETER;

        NxChecksumAdd(&sum, &odd, ipHeader + 12, 8);

        protocolAndLength[0] = 0;
        protocolAndLength[1] = protocol;
        protocolAndLength[2] = static_cast<UCHAR>(transportLength >> 8);
        protocolAndLength[3] = static_cast<UCHAR>(transportLength);
        NxChecksumAdd(&sum, &odd, protocolAndLength, sizeof(protocolAndLength));
    }

    if (!NxChecksumRange(NetBuffer, TransportHeaderOffset, transportLength, &sum))
        return STATUS_INVALID_PARAMETER;

    checksum = NxChecksumFold(sum);

    /* A zero UDP checksum means none was computed */
    if (protocol == 17 && checksum == 0)
        checksum = 0xffff;

    if (!NxWriteChecksum(NetBuffer, checksumOffset, checksum))
        return STATUS_INVALID_PARAMETER;

    return STATUS_SUCCESS;
}

/* Receive coalescing, packets are passed on one by one */

_Use_decl_annotations_
VOID
RSCLIBInitializeContext(
    void const *Cookie,
    RSCLIB_SERIAL_COALESCING_CONTEXT *Context)
{
    RtlZeroMemory(Context, sizeof(*Context));
    Context->Cookie = Cookie;
}

_Use_decl_annotations_
VOID
RSCLIBCoalesceNBL(
    RSCLIB_SERIAL_COALESCING_CONTEXT *Context,
    UCHAR IpHeaderOffset,
    ULONG Flags,
    ULONG Reserved,
    NET_BUFFER_LIST *NetBufferList,
    NET_BUFFER_LIST ***TailOfNblChain,
    ULONG *NumberOfNbls)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(IpHeaderOffset);
    UNREFERENCED_PARAMETER(Flags);
    UNREFERENCED_PARAMETER(Reserved);

    **TailOfNblChain = NetBufferList;
    *TailOfNblChain = &NET_BUFFER_LIST_NEXT_NBL(NetBufferList);
    NET_BUFFER_LIST_NEXT_NBL(NetBufferList) = nullptr;
    (*NumberOfNbls)++;
}

_Use_decl_annotations_
VOID
RSCLIBFlushContext(
    RSCLIB_SERIAL_COALESCING_CONTEXT *Context,
    NET_BUFFER_LIST ***TailOfNblChain,
    ULONG *NumberOfNbls)
{
    /* Nothing is ever held back */
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(TailOfNblChain);
    UNREFERENCED_PARAMETER(NumberOfNbls);
}

_Use_decl_annotations_
VOID
RSCLIBReadAndResetStats(
    RSCLIB_SERIAL_COALESCING_CONTEXT *Context,
    RSCLIB_STATS *Stats)
{
    *Stats = Context->Stats;
    RtlZeroMemory(&Context->Stats, sizeof(Context->Stats));
}

_Use_decl_annotations_
BOOLEAN
RscLibExUtilMatchCoalescedNBLCookie(
    NET_BUFFER_LIST const *NetBufferList,
    void const *Cookie)
{
    /* Nothing here ever coalesced a packet */
    UNREFERENCED_PARAMETER(NetBufferList);
    UNREFERENCED_PARAMETER(Cookie);
    return FALSE;
}

_Use_decl_annotations_
VOID
RscLibExUncoalesceNBL(
    NET_BUFFER_LIST *NetBufferList,
    void const *Cookie,
    NET_BUFFER_LIST **OutputNblChainTail,
    ULONG *NumberOfNbls)
{
    UNREFERENCED_PARAMETER(NetBufferList);
    UNREFERENCED_PARAMETER(Cookie);
    UNREFERENCED_PARAMETER(OutputNblChainTail);

    *NumberOfNbls = 0;
    NT_ASSERT(FALSE);
}
