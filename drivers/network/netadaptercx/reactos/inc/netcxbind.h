/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Hands the client function table to a binding client driver
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <wdfcx.h>



/* Structure sizes in NETSTRUCTENUM order, used by clients newer than this framework */
static const size_t NxStructureTable[NET_STRUCTURE_TABLE_NUM_ENTRIES_ALL] =
{
    sizeof(NET_ADAPTER_DATAPATH_CALLBACKS),
    sizeof(NET_ADAPTER_DMA_CAPABILITIES),
    sizeof(NET_ADAPTER_EXTENSION_POWER_POLICY_CALLBACKS),
    sizeof(NET_ADAPTER_LINK_LAYER_ADDRESS),
    sizeof(NET_ADAPTER_LINK_LAYER_CAPABILITIES),
    sizeof(NET_ADAPTER_LINK_STATE),
    sizeof(NET_ADAPTER_NDIS_PM_CAPABILITIES),
    sizeof(NET_ADAPTER_OFFLOAD_CHECKSUM_CAPABILITIES),
    sizeof(NET_ADAPTER_OFFLOAD_GSO_CAPABILITIES),
    sizeof(NET_ADAPTER_OFFLOAD_IEEE8021Q_TAG_CAPABILITIES),
    sizeof(NET_ADAPTER_OFFLOAD_RSC_CAPABILITIES),
    sizeof(NET_ADAPTER_OFFLOAD_RX_CHECKSUM_CAPABILITIES),
    sizeof(NET_ADAPTER_OFFLOAD_TX_CHECKSUM_CAPABILITIES),
    sizeof(NET_ADAPTER_POWER_OFFLOAD_ARP_CAPABILITIES),
    sizeof(NET_ADAPTER_POWER_OFFLOAD_NS_CAPABILITIES),
    sizeof(NET_ADAPTER_RECEIVE_FILTER_CAPABILITIES),
    sizeof(NET_ADAPTER_RECEIVE_SCALING_CAPABILITIES),
    sizeof(NET_ADAPTER_RECEIVE_SCALING_HASH_SECRET_KEY),
    sizeof(NET_ADAPTER_RECEIVE_SCALING_INDIRECTION_ENTRIES),
    sizeof(NET_ADAPTER_RECEIVE_SCALING_INDIRECTION_ENTRY),
    sizeof(NET_ADAPTER_RX_CAPABILITIES),
    sizeof(NET_ADAPTER_TX_CAPABILITIES),
    sizeof(NET_ADAPTER_TX_DEMUX),
    sizeof(NET_ADAPTER_WAKE_BITMAP_CAPABILITIES),
    sizeof(NET_ADAPTER_WAKE_EAPOL_PACKET_CAPABILITIES),
    sizeof(NET_ADAPTER_WAKE_MAGIC_PACKET_CAPABILITIES),
    sizeof(NET_ADAPTER_WAKE_MEDIA_CHANGE_CAPABILITIES),
    sizeof(NET_ADAPTER_WAKE_PACKET_FILTER_CAPABILITIES),
    sizeof(NET_ADAPTER_WAKE_REASON_PACKET),
    sizeof(NET_BUFFER_QUEUE_CONFIG),
    sizeof(NET_DEVICE_POWER_POLICY_EVENT_CALLBACKS),
    sizeof(NET_DEVICE_RESET_CAPABILITIES),
    sizeof(NET_DEVICE_RESET_CONFIG),
    sizeof(NET_DRIVER_EXTENSION_CONFIG),
    sizeof(NET_DRIVER_GLOBALS),
    sizeof(NET_EXECUTION_CONTEXT_CONFIG),
    sizeof(NET_EXECUTION_CONTEXT_TASK_CONFIG),
    sizeof(NET_EXTENSION_QUERY),
    sizeof(NET_PACKET_QUEUE_CONFIG),
    sizeof(NET_POWER_OFFLOAD_ARP_PARAMETERS),
    sizeof(NET_POWER_OFFLOAD_LIST),
    sizeof(NET_POWER_OFFLOAD_NS_PARAMETERS),
    sizeof(NET_RXQUEUE_BUFFER_LAYOUT_HINT),
    sizeof(NET_WAKE_SOURCE_BITMAP_PARAMETERS),
    sizeof(NET_WAKE_SOURCE_LIST),
    sizeof(NET_WAKE_SOURCE_MEDIA_CHANGE_PARAMETERS),
    sizeof(NET_MEMORY_COLLECTION_CONFIG),
    sizeof(NET_MEMORY_CONFIG),
};

#ifdef _WIN64
/* Sizes the 2.6 framework reports on x64 */
C_ASSERT(sizeof(NET_ADAPTER_EXTENSION_POWER_POLICY_CALLBACKS) == 0x10);
C_ASSERT(sizeof(NET_ADAPTER_NDIS_PM_CAPABILITIES) == 0x0c);
C_ASSERT(sizeof(NET_BUFFER_QUEUE_CONFIG) == 0x38);
C_ASSERT(sizeof(NET_DRIVER_EXTENSION_CONFIG) == 0x08);
C_ASSERT(sizeof(NET_DRIVER_GLOBALS) == 0x04);
C_ASSERT(sizeof(NET_MEMORY_COLLECTION_CONFIG) == 0x10);
C_ASSERT(sizeof(NET_MEMORY_CONFIG) == 0x18);
C_ASSERT(sizeof(NET_ADAPTER_TX_CAPABILITIES) == 0x38);
C_ASSERT(sizeof(NET_ADAPTER_RX_CAPABILITIES) == 0x38);
C_ASSERT(sizeof(NET_PACKET_QUEUE_CONFIG) == 0x38);
C_ASSERT(sizeof(NET_ADAPTER_RECEIVE_SCALING_CAPABILITIES) == 0x58);
#endif

/**
 * @brief
 * Checks the version a client was built for and copies the function table it can use.
 *
 * @param[in,out] ClassInfo
 * Bind info of the client, the original layout or the one carrying version globals.
 *
 * @param[in] FxMajorVersion
 * Major version of this framework.
 *
 * @param[in] FxMinorVersion
 * Minor version of this framework.
 *
 * @return
 * STATUS_SUCCESS, or STATUS_INVALID_PARAMETER when the client cannot bind.
 */
static
NTSTATUS
NetBindClientHelper(
    _Inout_ WDF_CLASS_BIND_INFO *ClassInfo,
    _In_ ULONG FxMajorVersion,
    _In_ ULONG FxMinorVersion)
{
    WDF_CLASS_BIND_INFO2 *bindInfo2;
    ULONG clientMinor;
    ULONG minimumMinor;
    ULONG copyCount;
    ULONG index;

    if (ClassInfo->Version.Major != FxMajorVersion)
        return STATUS_INVALID_PARAMETER;

    clientMinor = ClassInfo->Version.Minor;

    if (ClassInfo->Size == sizeof(*ClassInfo))
    {
        /* The original layout has no version globals, the client must not be newer */
        if (clientMinor > FxMinorVersion)
            return STATUS_INVALID_PARAMETER;
    }
    else if (ClassInfo->Size == sizeof(*bindInfo2))
    {
        bindInfo2 = CONTAINING_RECORD(ClassInfo, WDF_CLASS_BIND_INFO2, V1);
        minimumMinor = *bindInfo2->MinimumVersionRequired;

        if (minimumMinor > clientMinor || minimumMinor > FxMinorVersion)
            return STATUS_INVALID_PARAMETER;

        *bindInfo2->ClientVersionHigherThanFramework = (clientMinor > FxMinorVersion);

        if (clientMinor > FxMinorVersion)
        {
            /* A newer client learns how much of its tables this framework fills */
            if (*bindInfo2->StructCountPtr < NET_STRUCTURE_TABLE_NUM_ENTRIES_ALL ||
                ClassInfo->FunctionTableCount < NetFunctionTableNumEntriesAll)
            {
                return STATUS_INVALID_PARAMETER;
            }

            RtlZeroMemory(ClassInfo->FunctionTable,
                          ClassInfo->FunctionTableCount * sizeof(*ClassInfo->FunctionTable));

            ClassInfo->FunctionTableCount = NetFunctionTableNumEntriesAll;
            *bindInfo2->FuncCountPtr = NetFunctionTableNumEntriesAll;
            *bindInfo2->StructTable = const_cast<size_t *>(NxStructureTable);
            *bindInfo2->StructCountPtr = NET_STRUCTURE_TABLE_NUM_ENTRIES_ALL;
        }
        else if (*bindInfo2->StructCountPtr > NET_STRUCTURE_TABLE_NUM_ENTRIES_ALL)
        {
            return STATUS_INVALID_PARAMETER;
        }
    }
    else
    {
        return STATUS_INVALID_PARAMETER;
    }

    copyCount = ClassInfo->FunctionTableCount;
    if (copyCount > NetFunctionTableNumEntriesAll)
        return STATUS_INVALID_PARAMETER;

    for (index = 0; index < copyCount; index++)
        ClassInfo->FunctionTable[index] = NxFunctionTable[index];

    return STATUS_SUCCESS;
}
