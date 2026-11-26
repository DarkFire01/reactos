/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Ring and pool sizing of the NBL translator
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

struct NX_PERF_NIC_GENERAL_CHARACTERISTICS
{
    ULONG MediaType;
    bool IsDriverVerifierEnabled;
};

struct NX_PERF_TX_NIC_CHARACTERISTICS
{
    NX_PERF_NIC_GENERAL_CHARACTERISTICS Nic;
    ULONG FragmentRingNumberOfElementsHint;
    SIZE_T MaximumFragmentBufferSize;
    ULONG MaxFragmentsPerPacket;
    SIZE_T MaxPacketSizeWithGso;
    ULONG64 NominalLinkSpeed;
};

struct NX_PERF_TX_TUNING_PARAMETERS
{
    ULONG PacketRingElementCount;
    ULONG FragmentRingElementCount;
    ULONG NumberOfBounceBuffers;
};

struct NX_PERF_RX_NIC_CHARACTERISTICS
{
    NX_PERF_NIC_GENERAL_CHARACTERISTICS Nic;
    ULONG FragmentRingNumberOfElementsHint;
    SIZE_T MaximumFragmentBufferSize;
    SIZE_T MaxPacketSizeWithRsc;
    ULONG64 NominalLinkSpeed;
};

struct NX_PERF_RX_TUNING_PARAMETERS
{
    ULONG PacketRingElementCount;
    ULONG FragmentRingElementCount;
    ULONG NumberOfBuffers;
    ULONG NumberOfNbls;
};

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
NxPerfTunerInitialize(VOID);

_IRQL_requires_(PASSIVE_LEVEL)
VOID
NxPerfTunerCleanup(VOID);

VOID
NxPerfTunerCalculateTxParameters(
    _In_ NX_PERF_TX_NIC_CHARACTERISTICS const *Characteristics,
    _Out_ NX_PERF_TX_TUNING_PARAMETERS *Parameters);

VOID
NxPerfTunerCalculateRxParameters(
    _In_ NX_PERF_RX_NIC_CHARACTERISTICS const *Characteristics,
    _Out_ NX_PERF_RX_TUNING_PARAMETERS *Parameters);
