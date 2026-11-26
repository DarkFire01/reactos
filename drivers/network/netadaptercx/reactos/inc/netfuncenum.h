/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Function and structure tables of the 2.6 kernel framework
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * The framework serves 2.6, a superset of the published 2.4 tables. The 2.4
 * order is kept and the later functions and structures follow it.
 */

#pragma once

#include "../../../../../sdk/include/ddk/netcx/kmdf/adapter/2.4/netfuncenum.h"

#undef NET_FIRST_VERSION_SUPPORTING_CLIENT_VERSION_HIGHER_THAN_FRAMEWORK
#define NET_FIRST_VERSION_SUPPORTING_CLIENT_VERSION_HIGHER_THAN_FRAMEWORK 6

typedef enum _NETFUNCENUM_2_6
{
    NetOffloadIsUdpRscEnabledTableIndex = NetFunctionTableNumEntries,
    NetAdapterCompleteOidRequestTableIndex,
    NetAdapterSetNative80211AttributesTableIndex,
    NetAdapterIndicateMiniportStatusTableIndex,
    NetAdapterWifiAddPeerTableIndex,
    NetAdapterWifiRemovePeerTableIndex,
    NetTxQueueGetDemuxPeerAddressV2TableIndex,
    NetDeviceGetSupportedDeviceResetTypesTableIndex,
    NetMemoryCollectionCreateTableIndex,
    NetMemoryCreateTableIndex,
    NetMemoryDestroyTableIndex,
    NetFunctionTableNumEntriesAll
} NETFUNCENUM_2_6;

typedef enum _NETSTRUCTENUM_2_6
{
    INDEX_NET_MEMORY_COLLECTION_CONFIG = NET_STRUCTURE_TABLE_NUM_ENTRIES,
    INDEX_NET_MEMORY_CONFIG,
    NET_STRUCTURE_TABLE_NUM_ENTRIES_ALL
} NETSTRUCTENUM_2_6;

C_ASSERT(NetFunctionTableNumEntriesAll == 142);
C_ASSERT(NET_STRUCTURE_TABLE_NUM_ENTRIES_ALL == 48);
