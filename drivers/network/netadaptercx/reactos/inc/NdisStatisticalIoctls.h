/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Histogram output of the execution context statistics IOCTL
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * Only a diagnostics tool reads these. The layout is this driver's own, no
 * other binary depends on it.
 */

#pragma once

#define NDIS_HISTOGRAM_NAME_CCH 128

#ifdef __cplusplus
enum class NDIS_HISTOGRAM_AUXILIARY_DATATYPE : ULONG
{
    None = 0,
};
#else
typedef ULONG NDIS_HISTOGRAM_AUXILIARY_DATATYPE;
#endif

typedef struct _NDIS_SINGLE_HISTOGRAM_ENTRY
{
    WCHAR Name[NDIS_HISTOGRAM_NAME_CCH];
    ULONG64 TimestampUs;
    NDIS_HISTOGRAM_AUXILIARY_DATATYPE AuxiliaryDataType;
    USHORT Buckets[ANYSIZE_ARRAY];
} NDIS_SINGLE_HISTOGRAM_ENTRY;

typedef struct _NDIS_COLLECT_HISTOGRAM_OUT
{
    WCHAR Name[NDIS_HISTOGRAM_NAME_CCH];
    ULONG NumHistograms;
    ULONG HistogramEntryStride;
    ULONG64 BucketWidth;
    ULONG NumBucketsPerHistogram;
    ULONG64 SmallestBucketValue;
    NDIS_SINGLE_HISTOGRAM_ENTRY Histograms[ANYSIZE_ARRAY];
} NDIS_COLLECT_HISTOGRAM_OUT;
