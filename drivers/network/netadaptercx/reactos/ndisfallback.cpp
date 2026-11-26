/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NDIS routines the framework needs that ReactOS NDIS does not export yet
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <ndis_p.h>

/* Lightweight miniports back deviceless adapters, which ReactOS NDIS cannot host */

_Use_decl_annotations_
NDIS_STATUS
NdisLWMRegisterMiniportDriver(
    NDIS_HANDLE MiniportDriverContext,
    NDIS_LWM_DRIVER_CHARACTERISTICS const *Characteristics,
    NDIS_HANDLE *NdisMiniportDriverHandle)
{
    UNREFERENCED_PARAMETER(MiniportDriverContext);
    UNREFERENCED_PARAMETER(Characteristics);

    *NdisMiniportDriverHandle = nullptr;
    return NDIS_STATUS_NOT_SUPPORTED;
}

_Use_decl_annotations_
VOID
NdisLWMDeregisterMiniportDriver(
    NDIS_HANDLE NdisMiniportDriverHandle)
{
    UNREFERENCED_PARAMETER(NdisMiniportDriverHandle);
}

_Use_decl_annotations_
NDIS_STATUS
NdisLWMInitializeNetworkInterface(
    NDIS_HANDLE NdisMiniportDriverHandle,
    NDIS_HANDLE MiniportAdapterContext,
    GUID const *NetworkInterfaceGuid,
    NDIS_HANDLE *NdisMiniportAdapterHandle)
{
    UNREFERENCED_PARAMETER(NdisMiniportDriverHandle);
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(NetworkInterfaceGuid);

    *NdisMiniportAdapterHandle = nullptr;
    return NDIS_STATUS_NOT_SUPPORTED;
}

_Use_decl_annotations_
NDIS_STATUS
NdisLWMStartNetworkInterface(
    NDIS_HANDLE NdisMiniportAdapterHandle)
{
    UNREFERENCED_PARAMETER(NdisMiniportAdapterHandle);
    return NDIS_STATUS_NOT_SUPPORTED;
}

_Use_decl_annotations_
VOID
NdisLWMUninitializeNetworkInterface(
    NDIS_HANDLE NdisMiniportAdapterHandle)
{
    UNREFERENCED_PARAMETER(NdisMiniportAdapterHandle);
}

/**
 * @brief
 * Describes the processors RSS may use. Every active processor is offered,
 * which is what NDIS reports when no RSS restrictions are configured.
 */
_Use_decl_annotations_
EXTERN_C
NDIS_STATUS
NdisGetRssProcessorInformation(
    NDIS_HANDLE NdisHandle,
    PNDIS_RSS_PROCESSOR_INFO RssProcessorInfo,
    PSIZE_T Size)
{
    PNDIS_RSS_PROCESSOR processors;
    PROCESSOR_NUMBER processor;
    ULONG processorCount;
    SIZE_T requiredSize;
    ULONG index;

    UNREFERENCED_PARAMETER(NdisHandle);

    processorCount = KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS);
    requiredSize = sizeof(*RssProcessorInfo) + processorCount * sizeof(*processors);

    if (RssProcessorInfo == nullptr || *Size < requiredSize)
    {
        *Size = requiredSize;
        return NDIS_STATUS_BUFFER_TOO_SHORT;
    }

    RtlZeroMemory(RssProcessorInfo, requiredSize);
    RssProcessorInfo->Header.Type = NDIS_OBJECT_TYPE_RSS_PROCESSOR_INFO;
    RssProcessorInfo->Header.Revision = NDIS_RSS_PROCESSOR_INFO_REVISION_2;
    RssProcessorInfo->Header.Size = NDIS_SIZEOF_RSS_PROCESSOR_INFO_REVISION_2;
    RssProcessorInfo->MaxNumRssProcessors = processorCount;
    RssProcessorInfo->RssProcessorArrayOffset = sizeof(*RssProcessorInfo);
    RssProcessorInfo->RssProcessorCount = processorCount;
    RssProcessorInfo->RssProcessorEntrySize = sizeof(*processors);
    RssProcessorInfo->RssProfile = NdisRssProfileClosest;

    processors = reinterpret_cast<PNDIS_RSS_PROCESSOR>(reinterpret_cast<PUCHAR>(RssProcessorInfo) +
                                                       RssProcessorInfo->RssProcessorArrayOffset);

    for (index = 0; index < processorCount; index++)
    {
        if (!NT_SUCCESS(KeGetProcessorNumberFromIndex(index, &processor)))
            return NDIS_STATUS_FAILURE;

        processors[index].ProcNum = processor;

        if (index == 0)
            RssProcessorInfo->RssBaseProcessor = processor;

        RssProcessorInfo->RssMaxProcessor = processor;
    }

    *Size = requiredSize;
    return NDIS_STATUS_SUCCESS;
}
