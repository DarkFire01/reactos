/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Ring and pool sizing of the NBL translator
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * Sizes scale with installed memory and link speed. Bigger machines get
 * deeper rings, and a client hint may grow a ring up to four times.
 */

#include <ndis.h>
#include <NxPerfTuner.hpp>

#define NX_PERF_SYSTEM_PHYSICAL_MEMORY_INFORMATION 184

/* Leading fields of the physical memory information class */
typedef struct _NX_PERF_PHYSICAL_MEMORY
{
    ULONG64 TotalPhysicalBytes;
    ULONG64 LowestPhysicalAddress;
    ULONG64 HighestPhysicalAddress;
} NX_PERF_PHYSICAL_MEMORY;

EXTERN_C
NTSYSAPI
NTSTATUS
NTAPI
ZwQuerySystemInformation(
    _In_ ULONG SystemInformationClass,
    _Out_writes_bytes_opt_(SystemInformationLength) PVOID SystemInformation,
    _In_ ULONG SystemInformationLength,
    _Out_opt_ PULONG ReturnLength);

#define NX_PERF_1GB 0x40000000ULL
#define NX_PERF_2GB 0x80000000ULL
#define NX_PERF_64GB 0x1000000000ULL

/* Links at or above this speed count as fast */
#define NX_PERF_FAST_LINK_SPEED 0x240000000ULL

static ULONG64 NxTotalPhysicalBytes;

_Use_decl_annotations_
NTSTATUS
NxPerfTunerInitialize(VOID)
{
    NX_PERF_PHYSICAL_MEMORY memory;
    NTSTATUS status;

    RtlZeroMemory(&memory, sizeof(memory));
    status = ZwQuerySystemInformation(NX_PERF_SYSTEM_PHYSICAL_MEMORY_INFORMATION,
                                      &memory,
                                      sizeof(memory),
                                      nullptr);
    if (!NT_SUCCESS(status))
        return status;

    NxTotalPhysicalBytes = memory.TotalPhysicalBytes;
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
VOID
NxPerfTunerCleanup(VOID)
{
    NxTotalPhysicalBytes = 0;
}

/* An unknown speed reads as all ones and wraps around to a slow link */
static
bool
NxPerfIsSlowLink(
    _In_ ULONG64 NominalLinkSpeed)
{
    return (NominalLinkSpeed + 1) <= NX_PERF_FAST_LINK_SPEED;
}

static
bool
NxPerfIsMidrangeSystem(
    _In_ ULONG64 NominalLinkSpeed)
{
    return (NxTotalPhysicalBytes < NX_PERF_2GB || NxPerfIsSlowLink(NominalLinkSpeed)) &&
           NxTotalPhysicalBytes <= NX_PERF_64GB;
}

/* Verifier runs get double rings, otherwise a larger hint is honored up to four times */
static
ULONG
NxPerfApplyHint(
    _In_ ULONG Elements,
    _In_ ULONG Hint,
    _In_ bool IsDriverVerifierEnabled)
{
    if (IsDriverVerifierEnabled)
        return Elements * 2;

    if (Hint >= Elements)
        return (Hint > Elements * 4) ? Elements * 4 : Hint;

    return Elements;
}

_Use_decl_annotations_
VOID
NxPerfTunerCalculateTxParameters(
    NX_PERF_TX_NIC_CHARACTERISTICS const *Characteristics,
    NX_PERF_TX_TUNING_PARAMETERS *Parameters)
{
    ULONG packets;
    ULONG fragmentsPerPacket;
    ULONG fragments;

    if (NxTotalPhysicalBytes <= NX_PERF_1GB)
    {
        packets = 32;
        fragmentsPerPacket = 4;
    }
    else if (NxPerfIsMidrangeSystem(Characteristics->NominalLinkSpeed))
    {
        /* Fast native 802.11 links on bigger systems trade fragments for packets */
        if (NxTotalPhysicalBytes >= NX_PERF_2GB &&
            Characteristics->Nic.MediaType == NdisMediumNative802_11 &&
            Characteristics->NominalLinkSpeed >= NX_PERF_2GB)
        {
            packets = 1024;
            fragmentsPerPacket = 2;
        }
        else
        {
            packets = 256;
            fragmentsPerPacket = 4;
        }
    }
    else
    {
        packets = 4096;
        fragmentsPerPacket = 16;
    }

    if (Characteristics->MaxFragmentsPerPacket != 0 &&
        Characteristics->MaxFragmentsPerPacket < fragmentsPerPacket)
    {
        fragmentsPerPacket = 1;
        while (fragmentsPerPacket < Characteristics->MaxFragmentsPerPacket)
            fragmentsPerPacket *= 2;
    }

    /* Without GSO a packet fits a standard frame */
    if (Characteristics->MaxPacketSizeWithGso <= 1550 && fragmentsPerPacket > 4)
        fragmentsPerPacket = 4;

    fragments = NxPerfApplyHint(packets * fragmentsPerPacket,
                                Characteristics->FragmentRingNumberOfElementsHint,
                                Characteristics->Nic.IsDriverVerifierEnabled);

    Parameters->FragmentRingElementCount = fragments;
    Parameters->PacketRingElementCount = fragments / fragmentsPerPacket;
    Parameters->NumberOfBounceBuffers = (Characteristics->MaximumFragmentBufferSize <= 0x800)
                                        ? fragments / fragmentsPerPacket
                                        : 256;

    NT_ASSERT(RTL_IS_POWER_OF_TWO(Parameters->PacketRingElementCount));
    NT_ASSERT(RTL_IS_POWER_OF_TWO(Parameters->FragmentRingElementCount));
}

_Use_decl_annotations_
VOID
NxPerfTunerCalculateRxParameters(
    NX_PERF_RX_NIC_CHARACTERISTICS const *Characteristics,
    NX_PERF_RX_TUNING_PARAMETERS *Parameters)
{
    ULONG fragments;
    ULONG buffersPerFragment;

    if (NxTotalPhysicalBytes <= NX_PERF_1GB)
    {
        fragments = 32;
        buffersPerFragment = 1;
    }
    else if (NxPerfIsMidrangeSystem(Characteristics->NominalLinkSpeed))
    {
        fragments = 256;
        buffersPerFragment = 2;
    }
    else
    {
        fragments = 4096;
        buffersPerFragment = 4;
    }

    fragments = NxPerfApplyHint(fragments,
                                Characteristics->FragmentRingNumberOfElementsHint,
                                Characteristics->Nic.IsDriverVerifierEnabled);

    Parameters->FragmentRingElementCount = fragments;
    Parameters->PacketRingElementCount = fragments;
    Parameters->NumberOfNbls = buffersPerFragment * fragments;
    Parameters->NumberOfBuffers = buffersPerFragment * fragments;

    NT_ASSERT(RTL_IS_POWER_OF_TWO(Parameters->PacketRingElementCount));
}
