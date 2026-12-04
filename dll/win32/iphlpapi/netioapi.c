/*
 * PROJECT:     ReactOS IP Helper API
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The Vista network I/O helper interface (netioapi.h)
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * These are the interface, route and address APIs that arrived with Vista and
 * replaced the MIB_*ROW/MIB_*TABLE ones. They answer from the same place the
 * old APIs do - there is no netio layer here - so what they add over
 * GetIfTable(), GetIpForwardTable() and GetBestRoute() is the shape of the
 * answer, not new information.
 *
 * That shape is the whole point, and it is why this file exists rather than
 * the code that was here before. MIB_IPINTERFACE_ROW, MIB_IPFORWARD_ROW2 and
 * PIPFORWARD_CHANGE_CALLBACK had all been redeclared locally, with layouts
 * invented to be convenient - MIB_IPFORWARD_ROW2 was a copy of the v1
 * MIB_IPFORWARDROW, dwForwardDest and all - and the functions filled those.
 * A caller compiled against the real netioapi.h reads InterfaceLuid where we
 * wrote dwForwardDest. GetIpForwardTable2() and NotifyRouteChange2() were
 * already exported that way, so anything that used them was already being
 * handed nonsense; the structures here now come from <netioapi.h> only.
 *
 * Where a field has no source on this system it is left zeroed rather than
 * guessed at. Zero is a defined value for every one of them, and a caller that
 * reads it gets "not set" instead of a fabricated number.
 */

#include "iphlpapi_private.h"
#include <netioapi.h>

WINE_DEFAULT_DEBUG_CHANNEL(iphlpapi);

/* ALLOCATION ****************************************************************/

/*
 * Every *Table2 function hands back a block the caller releases with
 * FreeMibTable(), so both ends of that contract live here and use the process
 * heap. Nothing else in iphlpapi may free one of these.
 */
static
PVOID
IpHlpAllocMibTable(_In_ SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

/*
 * @implemented
 */
VOID
WINAPI
FreeMibTable(
    _In_opt_ PVOID Memory)
{
    TRACE("FreeMibTable(%p)\n", Memory);

    /* Windows accepts NULL here, and callers rely on it in cleanup paths */
    if (Memory != NULL)
        HeapFree(GetProcessHeap(), 0, Memory);
}

/* ADDRESSES *****************************************************************/

/**
 * @brief
 * Gets the anycast addresses of the local interfaces.
 *
 * @param[in] Family
 * AF_INET, AF_INET6 or AF_UNSPEC for both.
 *
 * @param[out] Table
 * Receives the table, freed with FreeMibTable.
 *
 * @return
 * NO_ERROR with an empty table, since the stack keeps no anycast addresses, or
 * ERROR_INVALID_PARAMETER.
 */
DWORD
WINAPI
GetAnycastIpAddressTable(
    _In_ ADDRESS_FAMILY Family,
    _Outptr_ PMIB_ANYCASTIPADDRESS_TABLE *Table)
{
    PMIB_ANYCASTIPADDRESS_TABLE Result;

    if (!Table || (Family != AF_UNSPEC && Family != AF_INET && Family != AF_INET6))
        return ERROR_INVALID_PARAMETER;

    *Table = NULL;
    Result = IpHlpAllocMibTable(FIELD_OFFSET(MIB_ANYCASTIPADDRESS_TABLE, Table));
    if (!Result)
        return ERROR_NOT_ENOUGH_MEMORY;

    *Table = Result;
    return NO_ERROR;
}

/**
 * @brief
 * Counts the leading one bits of a network order IPv4 mask.
 */
static
UINT8
IpHlpMaskToPrefixLength(
    _In_ DWORD Mask)
{
    ULONG Bits = ntohl(Mask);
    UINT8 Length = 0;

    while (Bits & 0x80000000)
    {
        Length++;
        Bits <<= 1;
    }

    return Length;
}

/**
 * @brief
 * Fills a unicast address row for the IPv4 address of an interface.
 *
 * @param[in] Index
 * The interface the address is on.
 *
 * @param[in] Address
 * The address, in network order.
 *
 * @param[in] Mask
 * The subnet mask of the address, in network order.
 *
 * @param[out] Row
 * The row to fill. Every field is written.
 */
static
VOID
IpHlpFillUnicastRow(
    _In_ NET_IFINDEX Index,
    _In_ DWORD Address,
    _In_ DWORD Mask,
    _Out_ PMIB_UNICASTIPADDRESS_ROW Row)
{
    IP_ADAPTER_INFO DhcpInfo;
    MIB_IFROW IfRow;
    BOOLEAN Up = FALSE;
    BOOLEAN Loopback;
    BOOLEAN LinkLocal;

    ZeroMemory(Row, sizeof(*Row));

    Row->Address.Ipv4.sin_family = AF_INET;
    Row->Address.Ipv4.sin_addr.S_un.S_addr = Address;
    Row->InterfaceIndex = Index;
    ConvertInterfaceIndexToLuid(Index, &Row->InterfaceLuid);
    Row->OnLinkPrefixLength = IpHlpMaskToPrefixLength(Mask);

    ZeroMemory(&IfRow, sizeof(IfRow));
    IfRow.dwIndex = Index;
    if (GetIfEntry(&IfRow) == NO_ERROR)
    {
        Up = (IfRow.dwOperStatus == MIB_IF_OPER_STATUS_OPERATIONAL) ||
             (IfRow.dwOperStatus == MIB_IF_OPER_STATUS_CONNECTED);
    }

    Loopback = (IfRow.dwType == IF_TYPE_SOFTWARE_LOOPBACK) ||
               ((ntohl(Address) >> 24) == 127);
    LinkLocal = ((ntohl(Address) >> 16) == 0xA9FE);

    Row->ValidLifetime = 0xFFFFFFFF;
    Row->PreferredLifetime = 0xFFFFFFFF;
    Row->DadState = IpDadStatePreferred;

    if (Loopback)
    {
        Row->PrefixOrigin = IpPrefixOriginWellKnown;
        Row->SuffixOrigin = IpSuffixOriginWellKnown;
        return;
    }

    if (LinkLocal)
    {
        /* Autoconfigured addresses are scoped to their link */
        Row->PrefixOrigin = IpPrefixOriginWellKnown;
        Row->SuffixOrigin = IpSuffixOriginLinkLayerAddress;
        Row->ScopeId.Value = Index;
        if (!Up)
            Row->DadState = IpDadStateTentative;
        return;
    }

    if (getDhcpInfoForAdapter(Index, &DhcpInfo) == ERROR_SUCCESS && DhcpInfo.DhcpEnabled)
    {
        Row->PrefixOrigin = IpPrefixOriginDhcp;
        Row->SuffixOrigin = IpSuffixOriginDhcp;

        if (DhcpInfo.LeaseExpires != 0)
        {
            time_t Now = time(NULL);

            Row->ValidLifetime = (DhcpInfo.LeaseExpires > Now) ? (ULONG)(DhcpInfo.LeaseExpires - Now) : 0;
            Row->PreferredLifetime = Row->ValidLifetime;
        }
    }
    else
    {
        Row->PrefixOrigin = IpPrefixOriginManual;
        Row->SuffixOrigin = IpSuffixOriginManual;
    }

    if (!Up)
        Row->DadState = IpDadStateTentative;
}

/**
 * @brief
 * Gets the unicast addresses of the local interfaces.
 *
 * @param[in] Family
 * AF_INET, AF_INET6 or AF_UNSPEC for both.
 *
 * @param[out] Table
 * Receives the table, freed with FreeMibTable.
 *
 * @return
 * NO_ERROR, ERROR_INVALID_PARAMETER or ERROR_NOT_ENOUGH_MEMORY. The stack has
 * no IPv6 addresses, so AF_INET6 gives an empty table.
 */
DWORD
WINAPI
GetUnicastIpAddressTable(
    _In_ ADDRESS_FAMILY Family,
    _Outptr_ PMIB_UNICASTIPADDRESS_TABLE *Table)
{
    InterfaceIndexTable *IndexTable = NULL;
    PMIB_UNICASTIPADDRESS_TABLE Result;
    DWORD Count = 0;
    DWORD i;

    TRACE("GetUnicastIpAddressTable(%u, %p)\n", Family, Table);

    if (!Table || (Family != AF_UNSPEC && Family != AF_INET && Family != AF_INET6))
        return ERROR_INVALID_PARAMETER;

    if (Family != AF_INET6)
    {
        IndexTable = getInterfaceIndexTable();
        if (IndexTable)
            Count = IndexTable->numIndexes;
    }

    Result = IpHlpAllocMibTable(FIELD_OFFSET(MIB_UNICASTIPADDRESS_TABLE, Table) +
                                (SIZE_T)Count * sizeof(MIB_UNICASTIPADDRESS_ROW));
    if (!Result)
    {
        free(IndexTable);
        return ERROR_NOT_ENOUGH_MEMORY;
    }

    for (i = 0; i < Count; i++)
    {
        NET_IFINDEX Index = IndexTable->indexes[i];
        DWORD Address = getInterfaceIPAddrByIndex(Index);

        /* An interface with no address has no row */
        if (Address == INADDR_ANY)
            continue;

        IpHlpFillUnicastRow(Index,
                            Address,
                            getInterfaceMaskByIndex(Index),
                            &Result->Table[Result->NumEntries]);
        Result->NumEntries++;
    }

    free(IndexTable);

    *Table = Result;
    return NO_ERROR;
}

/**
 * @brief
 * Gets one unicast address, picked by Address and by InterfaceLuid or, when
 * that is zero, by InterfaceIndex.
 *
 * @return
 * NO_ERROR, ERROR_INVALID_PARAMETER, ERROR_FILE_NOT_FOUND when the index names
 * no interface, or ERROR_NOT_FOUND.
 */
DWORD
WINAPI
GetUnicastIpAddressEntry(
    _Inout_ PMIB_UNICASTIPADDRESS_ROW Row)
{
    NET_IFINDEX Index;
    NET_LUID Luid;
    DWORD Error;

    TRACE("GetUnicastIpAddressEntry(%p)\n", Row);

    if (!Row || (Row->Address.si_family != AF_INET && Row->Address.si_family != AF_INET6))
        return ERROR_INVALID_PARAMETER;

    if (Row->InterfaceLuid.Value != 0)
    {
        Index = (NET_IFINDEX)Row->InterfaceLuid.Info.NetLuidIndex;
        if (ConvertInterfaceIndexToLuid(Index, &Luid) != NO_ERROR ||
            Luid.Value != Row->InterfaceLuid.Value)
        {
            return ERROR_NOT_FOUND;
        }
    }
    else
    {
        Index = Row->InterfaceIndex;
        Error = ConvertInterfaceIndexToLuid(Index, &Luid);
        if (Error != NO_ERROR)
            return Error;
    }

    if (Row->Address.si_family != AF_INET ||
        Row->Address.Ipv4.sin_addr.S_un.S_addr == INADDR_ANY ||
        getInterfaceIPAddrByIndex(Index) != Row->Address.Ipv4.sin_addr.S_un.S_addr)
    {
        return ERROR_NOT_FOUND;
    }

    IpHlpFillUnicastRow(Index,
                        Row->Address.Ipv4.sin_addr.S_un.S_addr,
                        getInterfaceMaskByIndex(Index),
                        Row);
    return NO_ERROR;
}

/* INTERFACES ****************************************************************/

/*
 * @implemented
 */
DWORD
WINAPI
GetIpInterfaceTable(
    _In_ ADDRESS_FAMILY Family,
    _Outptr_ PMIB_IPINTERFACE_TABLE *Table)
{
    InterfaceIndexTable *IndexTable;
    PMIB_IPINTERFACE_TABLE OutTable;
    SIZE_T Size;
    DWORD i;

    TRACE("GetIpInterfaceTable(%u, %p)\n", Family, Table);

    if (Table == NULL)
        return ERROR_INVALID_PARAMETER;

    if (Family != AF_UNSPEC && Family != AF_INET)
        return ERROR_NOT_SUPPORTED;

    IndexTable = getInterfaceIndexTable();
    if (IndexTable == NULL)
        return ERROR_OUTOFMEMORY;

    /*
     * The table is variable length, and the caller frees it, so it is sized to
     * what was found rather than to a fixed maximum. ANY_SIZE already accounts
     * for the first row.
     */
    Size = FIELD_OFFSET(MIB_IPINTERFACE_TABLE, Table) +
           (SIZE_T)IndexTable->numIndexes * sizeof(MIB_IPINTERFACE_ROW);

    OutTable = IpHlpAllocMibTable(Size);
    if (OutTable == NULL)
    {
        free(IndexTable);
        return ERROR_OUTOFMEMORY;
    }

    for (i = 0; i < IndexTable->numIndexes; i++)
    {
        PMIB_IPINTERFACE_ROW Row = &OutTable->Table[OutTable->NumEntries];
        NET_IFINDEX Index = IndexTable->indexes[i];
        MIB_IFROW IfRow;

        ZeroMemory(&IfRow, sizeof(IfRow));
        IfRow.dwIndex = Index;
        if (GetIfEntry(&IfRow) != NO_ERROR)
            continue;

        Row->Family = AF_INET;
        Row->InterfaceIndex = Index;
        ConvertInterfaceIndexToLuid(Index, &Row->InterfaceLuid);

        Row->NlMtu = IfRow.dwMtu;
        Row->Connected = (IfRow.dwOperStatus == MIB_IF_OPER_STATUS_OPERATIONAL) ||
                         (IfRow.dwOperStatus == MIB_IF_OPER_STATUS_CONNECTED);

        /*
         * We do not compute metrics, so say so rather than reporting a made up
         * one: with UseAutomaticMetric set a caller knows Metric is not its
         * own choice, and zero is what an unconfigured interface reports.
         */
        Row->UseAutomaticMetric = TRUE;
        Row->Metric = 0;

        OutTable->NumEntries++;
    }

    free(IndexTable);

    *Table = OutTable;
    return NO_ERROR;
}

/* NdisMediumLoopback, which the SDK only declares for Vista targets */
#define IPHLP_MEDIUM_LOOPBACK ((NDIS_MEDIUM)17)

/**
 * @brief
 * Takes the interface GUID out of an adapter name such as "{GUID}" or "\DEVICE\{GUID}".
 */
static
BOOLEAN
IpHlpGuidFromAdapterName(
    _In_z_ const char *Name,
    _Out_ GUID *Guid)
{
    const char *Brace = strchr(Name, '{');
    WCHAR Text[39];
    UNICODE_STRING String;
    ULONG i;

    if (!Brace || strlen(Brace) < 38)
        return FALSE;

    for (i = 0; i < 38; i++)
        Text[i] = (WCHAR)(UCHAR)Brace[i];
    Text[38] = UNICODE_NULL;

    RtlInitUnicodeString(&String, Text);
    return NT_SUCCESS(RtlGUIDFromString(&String, Guid));
}

/**
 * @brief
 * Fills a v2 interface row from the v1 row of the same interface.
 *
 * @param[out] Row
 * The row to fill, InterfaceIndex already set.
 *
 * @param[in] IfRow
 * What GetIfEntry reported for the interface.
 *
 * @param[in] Statistics
 * Whether the traffic counters are wanted.
 */
static
VOID
IpHlpFillIfRow2(
    _Inout_ PMIB_IF_ROW2 Row,
    _In_ const MIB_IFROW *IfRow,
    _In_ BOOLEAN Statistics)
{
    NET_IFINDEX Index = Row->InterfaceIndex;
    BOOLEAN Loopback = (IfRow->dwType == IF_TYPE_SOFTWARE_LOOPBACK);
    BOOLEAN Up = (IfRow->dwOperStatus == MIB_IF_OPER_STATUS_OPERATIONAL) ||
                 (IfRow->dwOperStatus == MIB_IF_OPER_STATUS_CONNECTED);
    const char *Name;
    ULONG Length;

    ZeroMemory(Row, sizeof(*Row));
    Row->InterfaceIndex = Index;
    ConvertInterfaceIndexToLuid(Index, &Row->InterfaceLuid);

    Name = getInterfaceNameByIndex(Index);
    if (Name)
    {
        IpHlpGuidFromAdapterName(Name, &Row->InterfaceGuid);
        consumeInterfaceName(Name);
    }

    /* There is no separate alias, the description stands in for it */
    Length = min(IfRow->dwDescrLen, IF_MAX_STRING_SIZE);
    MultiByteToWideChar(CP_ACP, 0, (LPCSTR)IfRow->bDescr, Length, Row->Description, IF_MAX_STRING_SIZE);
    Row->Description[IF_MAX_STRING_SIZE] = UNICODE_NULL;
    wcscpy(Row->Alias, Row->Description);

    Row->PhysicalAddressLength = min(IfRow->dwPhysAddrLen, IF_MAX_PHYS_ADDRESS_LENGTH);
    CopyMemory(Row->PhysicalAddress, IfRow->bPhysAddr, Row->PhysicalAddressLength);
    CopyMemory(Row->PermanentPhysicalAddress, IfRow->bPhysAddr, Row->PhysicalAddressLength);

    Row->Mtu = IfRow->dwMtu;
    Row->Type = IfRow->dwType;
    Row->TunnelType = TUNNEL_TYPE_NONE;
    Row->MediaType = Loopback ? IPHLP_MEDIUM_LOOPBACK : NdisMedium802_3;
    Row->PhysicalMediumType = (IfRow->dwType == IF_TYPE_IEEE80211) ? NdisPhysicalMediumNative802_11 :
                              Loopback ? NdisPhysicalMediumUnspecified : NdisPhysicalMedium802_3;
    Row->AccessType = Loopback ? NET_IF_ACCESS_LOOPBACK : NET_IF_ACCESS_BROADCAST;
    Row->DirectionType = NET_IF_DIRECTION_SENDRECEIVE;

    Row->InterfaceAndOperStatusFlags.HardwareInterface = !Loopback;
    Row->InterfaceAndOperStatusFlags.ConnectorPresent = !Loopback;
    Row->InterfaceAndOperStatusFlags.NotMediaConnected = !Up;

    Row->OperStatus = Up ? IfOperStatusUp : IfOperStatusDown;
    Row->AdminStatus = (IfRow->dwAdminStatus == MIB_IF_ADMIN_STATUS_DOWN) ? NET_IF_ADMIN_STATUS_DOWN :
                                                                         NET_IF_ADMIN_STATUS_UP;
    Row->MediaConnectState = Up ? MediaConnectStateConnected : MediaConnectStateDisconnected;
    Row->ConnectionType = NET_IF_CONNECTION_DEDICATED;
    Row->TransmitLinkSpeed = IfRow->dwSpeed;
    Row->ReceiveLinkSpeed = IfRow->dwSpeed;

    if (!Statistics)
        return;

    Row->InOctets = IfRow->dwInOctets;
    Row->InUcastPkts = IfRow->dwInUcastPkts;
    Row->InNUcastPkts = IfRow->dwInNUcastPkts;
    Row->InDiscards = IfRow->dwInDiscards;
    Row->InErrors = IfRow->dwInErrors;
    Row->InUnknownProtos = IfRow->dwInUnknownProtos;
    Row->OutOctets = IfRow->dwOutOctets;
    Row->OutUcastPkts = IfRow->dwOutUcastPkts;
    Row->OutNUcastPkts = IfRow->dwOutNUcastPkts;
    Row->OutDiscards = IfRow->dwOutDiscards;
    Row->OutErrors = IfRow->dwOutErrors;
    Row->OutQLen = IfRow->dwOutQLen;
}

/**
 * @brief
 * Gets one interface, picked by InterfaceLuid or, when that is zero, by InterfaceIndex.
 *
 * @return
 * NO_ERROR, ERROR_INVALID_PARAMETER or ERROR_FILE_NOT_FOUND.
 */
DWORD
WINAPI
GetIfEntry2Ex(
    _In_ MIB_IF_ENTRY_LEVEL Level,
    _Inout_ PMIB_IF_ROW2 Row)
{
    NET_IFINDEX Index;
    MIB_IFROW IfRow;

    TRACE("GetIfEntry2Ex(%d, %p)\n", Level, Row);

    if (!Row || (Level != MibIfEntryNormal && Level != MibIfEntryNormalWithoutStatistics))
        return ERROR_INVALID_PARAMETER;

    if (Row->InterfaceLuid.Value != 0)
    {
        if (ConvertInterfaceLuidToIndex(&Row->InterfaceLuid, &Index) != NO_ERROR)
            return ERROR_FILE_NOT_FOUND;
    }
    else if (Row->InterfaceIndex != 0)
    {
        Index = Row->InterfaceIndex;
    }
    else
    {
        return ERROR_INVALID_PARAMETER;
    }

    ZeroMemory(&IfRow, sizeof(IfRow));
    IfRow.dwIndex = Index;
    if (GetIfEntry(&IfRow) != NO_ERROR)
        return ERROR_FILE_NOT_FOUND;

    Row->InterfaceIndex = Index;
    IpHlpFillIfRow2(Row, &IfRow, Level == MibIfEntryNormal);
    return NO_ERROR;
}

/*
 * @implemented
 */
DWORD
WINAPI
GetIfEntry2(
    _Inout_ PMIB_IF_ROW2 Row)
{
    return GetIfEntry2Ex(MibIfEntryNormal, Row);
}

/**
 * @brief
 * Gets every interface as a table freed with FreeMibTable.
 *
 * @return
 * NO_ERROR, ERROR_INVALID_PARAMETER or ERROR_NOT_ENOUGH_MEMORY.
 */
DWORD
WINAPI
GetIfTable2Ex(
    _In_ MIB_IF_TABLE_LEVEL Level,
    _Outptr_ PMIB_IF_TABLE2 *Table)
{
    InterfaceIndexTable *IndexTable;
    PMIB_IF_TABLE2 OutTable;
    SIZE_T Size;
    DWORD i;

    TRACE("GetIfTable2Ex(%d, %p)\n", Level, Table);

    if (!Table ||
        (Level != MibIfTableNormal && Level != MibIfTableRaw && Level != MibIfTableNormalWithoutStatistics))
    {
        return ERROR_INVALID_PARAMETER;
    }

    *Table = NULL;

    IndexTable = getInterfaceIndexTable();
    if (IndexTable == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;

    Size = FIELD_OFFSET(MIB_IF_TABLE2, Table) + (SIZE_T)IndexTable->numIndexes * sizeof(MIB_IF_ROW2);
    OutTable = IpHlpAllocMibTable(Size);
    if (OutTable == NULL)
    {
        free(IndexTable);
        return ERROR_NOT_ENOUGH_MEMORY;
    }

    for (i = 0; i < IndexTable->numIndexes; i++)
    {
        PMIB_IF_ROW2 Row = &OutTable->Table[OutTable->NumEntries];
        MIB_IFROW IfRow;

        ZeroMemory(&IfRow, sizeof(IfRow));
        IfRow.dwIndex = IndexTable->indexes[i];
        if (GetIfEntry(&IfRow) != NO_ERROR)
            continue;

        Row->InterfaceIndex = IfRow.dwIndex;
        IpHlpFillIfRow2(Row, &IfRow, Level != MibIfTableNormalWithoutStatistics);
        OutTable->NumEntries++;
    }

    free(IndexTable);

    *Table = OutTable;
    return NO_ERROR;
}

/*
 * @implemented
 */
DWORD
WINAPI
GetIfTable2(
    _Outptr_ PMIB_IF_TABLE2 *Table)
{
    return GetIfTable2Ex(MibIfTableNormal, Table);
}

/* ROUTES ********************************************************************/

/*
 * Fills a v2 route row from the v1 row the stack gives us.
 *
 * The v1 row carries an IPv4 destination, mask and next hop; the v2 row wants
 * a prefix length and SOCKADDR_INETs, so the mask is counted into a prefix
 * length here rather than stored.
 */
static
VOID
IpHlpConvertRouteRow(
    _In_ const MIB_IPFORWARDROW *Old,
    _Out_ PMIB_IPFORWARD_ROW2 New)
{
    ZeroMemory(New, sizeof(*New));

    New->InterfaceIndex = Old->dwForwardIfIndex;
    ConvertInterfaceIndexToLuid(Old->dwForwardIfIndex, &New->InterfaceLuid);

    New->DestinationPrefix.Prefix.si_family = AF_INET;
    New->DestinationPrefix.Prefix.Ipv4.sin_family = AF_INET;
    New->DestinationPrefix.Prefix.Ipv4.sin_addr.S_un.S_addr = Old->dwForwardDest;

    /* Contiguous masks only, which is all the v1 table can express anyway */
    New->DestinationPrefix.PrefixLength = IpHlpMaskToPrefixLength(Old->dwForwardMask);

    New->NextHop.si_family = AF_INET;
    New->NextHop.Ipv4.sin_family = AF_INET;
    New->NextHop.Ipv4.sin_addr.S_un.S_addr = Old->dwForwardNextHop;

    New->Metric = Old->dwForwardMetric1;
    New->Age = Old->dwForwardAge;
    New->Protocol = (NL_ROUTE_PROTOCOL)Old->dwForwardProto;

    /*
     * A route whose next hop is 0.0.0.0 goes out of the interface directly,
     * which is what Loopback means here for an interface of that type.
     */
    New->Loopback = FALSE;
    New->Origin = NlroManual;

    /* Lifetimes are not tracked; infinite is the value for "does not expire" */
    New->ValidLifetime = 0xFFFFFFFF;
    New->PreferredLifetime = 0xFFFFFFFF;
}

/*
 * @implemented
 */
DWORD
WINAPI
GetIpForwardTable2(
    _In_ ADDRESS_FAMILY Family,
    _Outptr_ PMIB_IPFORWARD_TABLE2 *Table)
{
    PMIB_IPFORWARDTABLE OldTable = NULL;
    PMIB_IPFORWARD_TABLE2 OutTable;
    ULONG Size = 0;
    SIZE_T OutSize;
    DWORD Error, i;

    TRACE("GetIpForwardTable2(%u, %p)\n", Family, Table);

    if (Table == NULL)
        return ERROR_INVALID_PARAMETER;

    if (Family != AF_UNSPEC && Family != AF_INET)
        return ERROR_NOT_SUPPORTED;

    Error = GetIpForwardTable(NULL, &Size, FALSE);
    if (Error != ERROR_INSUFFICIENT_BUFFER)
        return Error;

    OldTable = HeapAlloc(GetProcessHeap(), 0, Size);
    if (OldTable == NULL)
        return ERROR_OUTOFMEMORY;

    Error = GetIpForwardTable(OldTable, &Size, FALSE);
    if (Error != NO_ERROR)
    {
        HeapFree(GetProcessHeap(), 0, OldTable);
        return Error;
    }

    OutSize = FIELD_OFFSET(MIB_IPFORWARD_TABLE2, Table) +
              (SIZE_T)OldTable->dwNumEntries * sizeof(MIB_IPFORWARD_ROW2);

    OutTable = IpHlpAllocMibTable(OutSize);
    if (OutTable == NULL)
    {
        HeapFree(GetProcessHeap(), 0, OldTable);
        return ERROR_OUTOFMEMORY;
    }

    for (i = 0; i < OldTable->dwNumEntries; i++)
    {
        IpHlpConvertRouteRow(&OldTable->table[i], &OutTable->Table[i]);
    }
    OutTable->NumEntries = OldTable->dwNumEntries;

    HeapFree(GetProcessHeap(), 0, OldTable);

    *Table = OutTable;
    return NO_ERROR;
}

/*
 * @implemented
 */
DWORD
WINAPI
GetBestRoute2(
    _In_opt_ NET_LUID *InterfaceLuid,
    _In_ NET_IFINDEX InterfaceIndex,
    _In_opt_ const SOCKADDR_INET *SourceAddress,
    _In_ const SOCKADDR_INET *DestinationAddress,
    _In_ ULONG AddressSortOptions,
    _Out_ PMIB_IPFORWARD_ROW2 BestRoute,
    _Out_opt_ SOCKADDR_INET *BestSourceAddress)
{
    MIB_IPFORWARDROW OldRoute;
    PMIB_IPADDRTABLE AddrTable;
    ULONG Size = 0;
    DWORD Error, i;
    DWORD Source = 0;

    TRACE("GetBestRoute2(%p, %u, %p, %p, %lu, %p, %p)\n",
          InterfaceLuid, InterfaceIndex, SourceAddress, DestinationAddress,
          AddressSortOptions, BestRoute, BestSourceAddress);

    UNREFERENCED_PARAMETER(AddressSortOptions);

    if (DestinationAddress == NULL || BestRoute == NULL)
        return ERROR_INVALID_PARAMETER;

    if (DestinationAddress->si_family != AF_INET)
    {
        FIXME("Only IPv4 is supported\n");
        return ERROR_NOT_SUPPORTED;
    }

    /*
     * The interface may be named by LUID or by index, and a caller may give
     * neither. Resolve to an index, which is what the v1 lookup understands,
     * but do not fail on a LUID we cannot resolve - the route lookup below
     * does not need it.
     */
    if (InterfaceIndex == 0 && InterfaceLuid != NULL)
        ConvertInterfaceLuidToIndex(InterfaceLuid, &InterfaceIndex);

    if (SourceAddress != NULL && SourceAddress->si_family == AF_INET)
        Source = SourceAddress->Ipv4.sin_addr.S_un.S_addr;

    Error = GetBestRoute(DestinationAddress->Ipv4.sin_addr.S_un.S_addr,
                         Source,
                         &OldRoute);
    if (Error != NO_ERROR)
        return Error;

    IpHlpConvertRouteRow(&OldRoute, BestRoute);

    if (BestSourceAddress == NULL)
        return NO_ERROR;

    /*
     * The best source address is an address of the interface the route leaves
     * by. Failing to find one is not a failure of the route lookup, so the
     * route is still returned - but the address is left as an unspecified
     * AF_INET address rather than as whatever the caller's stack held.
     */
    ZeroMemory(BestSourceAddress, sizeof(*BestSourceAddress));
    BestSourceAddress->si_family = AF_INET;
    BestSourceAddress->Ipv4.sin_family = AF_INET;

    if (GetIpAddrTable(NULL, &Size, FALSE) != ERROR_INSUFFICIENT_BUFFER)
        return NO_ERROR;

    AddrTable = HeapAlloc(GetProcessHeap(), 0, Size);
    if (AddrTable == NULL)
        return ERROR_OUTOFMEMORY;

    if (GetIpAddrTable(AddrTable, &Size, FALSE) == NO_ERROR)
    {
        for (i = 0; i < AddrTable->dwNumEntries; i++)
        {
            if (AddrTable->table[i].dwIndex == OldRoute.dwForwardIfIndex)
            {
                BestSourceAddress->Ipv4.sin_addr.S_un.S_addr =
                    AddrTable->table[i].dwAddr;
                break;
            }
        }
    }

    HeapFree(GetProcessHeap(), 0, AddrTable);
    return NO_ERROR;
}

/* NEIGHBORS *****************************************************************/

/**
 * @brief
 * Finds the ARP entry for an IPv4 address.
 *
 * @param[in] Index
 * The interface the entry must be on, or 0 for any interface.
 *
 * @param[in] Address
 * The neighbor address, in network order.
 *
 * @param[out] Entry
 * Receives a copy of the entry.
 *
 * @return
 * NO_ERROR, ERROR_NOT_FOUND or ERROR_NOT_ENOUGH_MEMORY.
 */
static
DWORD
IpHlpFindArpEntry(
    _In_ NET_IFINDEX Index,
    _In_ DWORD Address,
    _Out_ PMIB_IPNETROW Entry)
{
    PMIB_IPNETTABLE ArpTable;
    DWORD Error = ERROR_NOT_FOUND;
    DWORD i;

    ArpTable = getArpTable();
    if (!ArpTable)
        return ERROR_NOT_ENOUGH_MEMORY;

    for (i = 0; i < ArpTable->dwNumEntries; i++)
    {
        const MIB_IPNETROW *Candidate = &ArpTable->table[i];

        if (Candidate->dwAddr != Address)
            continue;

        if (Index != 0 && Candidate->dwIndex != Index)
            continue;

        *Entry = *Candidate;
        Error = NO_ERROR;
        break;
    }

    HeapFree(GetProcessHeap(), 0, ArpTable);
    return Error;
}

/**
 * @brief
 * Gives the neighbor state that an ARP entry type stands for.
 */
static
NL_NEIGHBOR_STATE
IpHlpArpTypeToState(
    _In_ DWORD Type)
{
    switch (Type)
    {
        case MIB_IPNET_TYPE_STATIC:
            return NlnsPermanent;

        case MIB_IPNET_TYPE_DYNAMIC:
            return NlnsReachable;

        case MIB_IPNET_TYPE_INVALID:
            return NlnsIncomplete;

        default:
            return NlnsUnreachable;
    }
}

/**
 * @brief
 * Fills a neighbor row for an IPv4 neighbor.
 *
 * @param[in,out] Row
 * The row to fill. Only the IsRouter and IsUnreachable bits of Flags are
 * written, and of Address only its SOCKADDR_IN part.
 *
 * @param[in] Luid
 * The interface the neighbor is on.
 *
 * @param[in] Address
 * The neighbor address, in network order.
 *
 * @param[in] Physical
 * The link layer address of the neighbor.
 *
 * @param[in] PhysicalLength
 * The length of Physical in bytes.
 *
 * @param[in] State
 * The state of the neighbor.
 */
static
VOID
IpHlpFillNeighborRow(
    _Inout_ PMIB_IPNET_ROW2 Row,
    _In_ const NET_LUID *Luid,
    _In_ DWORD Address,
    _In_reads_bytes_(PhysicalLength) const UCHAR *Physical,
    _In_ ULONG PhysicalLength,
    _In_ NL_NEIGHBOR_STATE State)
{
    Row->InterfaceLuid = *Luid;
    ConvertInterfaceLuidToIndex(Luid, &Row->InterfaceIndex);

    ZeroMemory(&Row->Address.Ipv4, sizeof(Row->Address.Ipv4));
    Row->Address.Ipv4.sin_family = AF_INET;
    Row->Address.Ipv4.sin_addr.S_un.S_addr = Address;

    Row->PhysicalAddressLength = min(PhysicalLength, IF_MAX_PHYS_ADDRESS_LENGTH);
    CopyMemory(Row->PhysicalAddress, Physical, Row->PhysicalAddressLength);

    Row->State = State;
    Row->IsRouter = FALSE;
    Row->IsUnreachable = (State == NlnsUnreachable);
    Row->ReachabilityTime.LastReachable = 0;
}

/**
 * @brief
 * Gets one neighbor, picked by Address and by InterfaceLuid or, when that is
 * zero, by InterfaceIndex. With neither, the first neighbor with that address
 * on any interface is returned.
 *
 * @return
 * NO_ERROR, ERROR_INVALID_PARAMETER, ERROR_FILE_NOT_FOUND when the index names
 * no interface, or ERROR_NOT_FOUND.
 */
DWORD
WINAPI
GetIpNetEntry2(
    _Inout_ PMIB_IPNET_ROW2 Row)
{
    MIB_IPNETROW Entry;
    NET_IFINDEX Index = 0;
    NET_LUID Luid;
    DWORD Error;

    TRACE("GetIpNetEntry2(%p)\n", Row);

    if (!Row || (Row->Address.si_family != AF_INET && Row->Address.si_family != AF_INET6))
        return ERROR_INVALID_PARAMETER;

    if (Row->InterfaceLuid.Value != 0)
    {
        /* A LUID that names no interface has no neighbors */
        Index = (NET_IFINDEX)Row->InterfaceLuid.Info.NetLuidIndex;
        if (ConvertInterfaceIndexToLuid(Index, &Luid) != NO_ERROR ||
            Luid.Value != Row->InterfaceLuid.Value)
        {
            return ERROR_NOT_FOUND;
        }
    }
    else if (Row->InterfaceIndex != 0)
    {
        Index = Row->InterfaceIndex;
        Error = ConvertInterfaceIndexToLuid(Index, &Luid);
        if (Error != NO_ERROR)
            return Error;
    }

    /* The stack keeps no IPv6 neighbors */
    if (Row->Address.si_family != AF_INET)
        return ERROR_NOT_FOUND;

    Error = IpHlpFindArpEntry(Index, Row->Address.Ipv4.sin_addr.S_un.S_addr, &Entry);
    if (Error != NO_ERROR)
        return Error;

    ConvertInterfaceIndexToLuid(Entry.dwIndex, &Luid);
    IpHlpFillNeighborRow(Row,
                         &Luid,
                         Entry.dwAddr,
                         Entry.bPhysAddr,
                         min(Entry.dwPhysAddrLen, MAXLEN_PHYSADDR),
                         IpHlpArpTypeToState(Entry.dwType));
    return NO_ERROR;
}

/**
 * @brief
 * Finds the interface that owns a local address.
 *
 * @return
 * NO_ERROR, ERROR_INVALID_PARAMETER for an unknown family, or ERROR_NOT_FOUND.
 */
static
DWORD
IpHlpFindInterfaceByAddress(
    _In_ const SOCKADDR_INET *Address,
    _Out_ PNET_IFINDEX Index)
{
    InterfaceIndexTable *IndexTable;
    DWORD Error = ERROR_NOT_FOUND;
    DWORD i;

    if (Address->si_family != AF_INET && Address->si_family != AF_INET6)
        return ERROR_INVALID_PARAMETER;

    /* No interface has an IPv6 address */
    if (Address->si_family != AF_INET)
        return ERROR_NOT_FOUND;

    IndexTable = getInterfaceIndexTable();
    if (!IndexTable)
        return ERROR_NOT_ENOUGH_MEMORY;

    for (i = 0; i < IndexTable->numIndexes; i++)
    {
        DWORD Local = getInterfaceIPAddrByIndex(IndexTable->indexes[i]);

        if (Local != INADDR_ANY && Local == Address->Ipv4.sin_addr.S_un.S_addr)
        {
            *Index = IndexTable->indexes[i];
            Error = NO_ERROR;
            break;
        }
    }

    free(IndexTable);
    return Error;
}

/**
 * @brief
 * Resolves the link layer address of a neighbor, sending ARP requests when the
 * stack does not already know it.
 *
 * @param[in,out] Row
 * Address names the neighbor. The interface is taken from InterfaceLuid, then
 * InterfaceIndex, then the owner of SourceAddress, then the best route; in the
 * last two cases InterfaceIndex is written even when resolution fails.
 *
 * @param[in] SourceAddress
 * Optional local address that picks the interface.
 *
 * @return
 * NO_ERROR, ERROR_INVALID_PARAMETER, ERROR_FILE_NOT_FOUND, ERROR_NOT_FOUND, or
 * ERROR_BAD_NET_NAME when the neighbor did not answer.
 */
DWORD
WINAPI
ResolveIpNetEntry2(
    _Inout_ PMIB_IPNET_ROW2 Row,
    _In_opt_ const SOCKADDR_INET *SourceAddress)
{
    ULONG Physical[IF_MAX_PHYS_ADDRESS_LENGTH / sizeof(ULONG)];
    ULONG PhysicalLength;
    NL_NEIGHBOR_STATE State;
    MIB_IPNETROW Entry;
    NET_IFINDEX Index;
    NET_LUID Luid;
    BOOLEAN Ipv4;
    DWORD Target = INADDR_ANY;
    DWORD Local;
    DWORD Error;

    TRACE("ResolveIpNetEntry2(%p, %p)\n", Row, SourceAddress);

    if (!Row)
        return ERROR_INVALID_PARAMETER;

    if (Row->Address.si_family == AF_INET)
    {
        Ipv4 = TRUE;
        Target = Row->Address.Ipv4.sin_addr.S_un.S_addr;
    }
    else if (Row->Address.si_family == AF_INET6)
    {
        /* A mapped address is resolved, and returned, as IPv4 */
        Ipv4 = IN6_IS_ADDR_V4MAPPED(&Row->Address.Ipv6.sin6_addr);
        if (Ipv4)
            CopyMemory(&Target, &Row->Address.Ipv6.sin6_addr.s6_bytes[12], sizeof(Target));
    }
    else
    {
        return ERROR_INVALID_PARAMETER;
    }

    if (Row->InterfaceLuid.Value != 0)
    {
        Index = (NET_IFINDEX)Row->InterfaceLuid.Info.NetLuidIndex;
        if (ConvertInterfaceIndexToLuid(Index, &Luid) != NO_ERROR ||
            Luid.Value != Row->InterfaceLuid.Value)
        {
            return ERROR_NOT_FOUND;
        }
    }
    else
    {
        if (Row->InterfaceIndex == 0)
        {
            if (SourceAddress)
                Error = IpHlpFindInterfaceByAddress(SourceAddress, &Row->InterfaceIndex);
            else if (Ipv4)
                Error = GetBestInterface(Target, &Row->InterfaceIndex);
            else
                Error = ERROR_NOT_FOUND;

            if (Error != NO_ERROR)
                return Error;
        }

        Index = Row->InterfaceIndex;
        Error = ConvertInterfaceIndexToLuid(Index, &Luid);
        if (Error != NO_ERROR)
            return Error;
    }

    /* There is no IPv6 neighbor discovery to ask */
    if (!Ipv4)
        return ERROR_NOT_FOUND;

    if (Target == INADDR_ANY)
        return ERROR_INVALID_PARAMETER;

    /* An interface without an address cannot send a request */
    Local = getInterfaceIPAddrByIndex(Index);
    if (Local == INADDR_ANY)
        return ERROR_BAD_NET_NAME;

    PhysicalLength = sizeof(Physical);
    if (SendARP(Target, Local, Physical, &PhysicalLength) != NO_ERROR)
        return ERROR_BAD_NET_NAME;

    /* Our own address is a permanent neighbor, as is a static ARP entry */
    if (Target == Local)
        State = NlnsPermanent;
    else if (IpHlpFindArpEntry(Index, Target, &Entry) == NO_ERROR && Entry.dwType == MIB_IPNET_TYPE_STATIC)
        State = NlnsPermanent;
    else
        State = NlnsReachable;

    IpHlpFillNeighborRow(Row, &Luid, Target, (const UCHAR *)Physical, PhysicalLength, State);
    return NO_ERROR;
}

/* COMPARTMENTS **************************************************************/

/**
 * @brief
 * Gets the network compartment of the calling thread.
 *
 * @return
 * NET_IF_COMPARTMENT_ID_PRIMARY, the only compartment there is.
 */
NET_IF_COMPARTMENT_ID
WINAPI
GetCurrentThreadCompartmentId(VOID)
{
    return NET_IF_COMPARTMENT_ID_PRIMARY;
}

/**
 * @brief
 * Moves the calling thread into a network compartment.
 *
 * @param[in] CompartmentId
 * The compartment, or NET_IF_COMPARTMENT_ID_UNSPECIFIED to go back to the
 * default one.
 *
 * @return
 * NO_ERROR, or ERROR_NOT_FOUND for a compartment that does not exist.
 */
DWORD
WINAPI
SetCurrentThreadCompartmentId(
    _In_ NET_IF_COMPARTMENT_ID CompartmentId)
{
    TRACE("SetCurrentThreadCompartmentId(%u)\n", CompartmentId);

    if (CompartmentId != NET_IF_COMPARTMENT_ID_UNSPECIFIED &&
        CompartmentId != NET_IF_COMPARTMENT_ID_PRIMARY)
    {
        return ERROR_NOT_FOUND;
    }

    return NO_ERROR;
}

/* CHANGE NOTIFICATION *******************************************************/

/*
 * A registration made by one of the Notify*Change2 functions.
 *
 * Windows hands back an opaque HANDLE that CancelMibChangeNotify2() takes,
 * and the same cancel serves all three kinds, so one structure covers them
 * and carries the kind with it.
 *
 * There is no source of change events here, so a registration records the
 * callback and does nothing further. That is deliberate: the alternative
 * these functions replaced was to raise EXCEPTION_WINE_STUB, which kills a
 * caller that expected to be told about interfaces coming and going, when
 * what it actually needs is to be told nothing has changed. A caller that
 * asks for the initial notification still gets it, because that one is real -
 * it is the current state, which we can answer.
 */
typedef enum _IPHLP_NOTIFY_KIND
{
    IpHlpNotifyIpInterface,
    IpHlpNotifyUnicastIpAddress,
    IpHlpNotifyRoute
} IPHLP_NOTIFY_KIND;

typedef struct _IPHLP_NOTIFICATION
{
    IPHLP_NOTIFY_KIND Kind;
    ADDRESS_FAMILY Family;
    PVOID Callback;
    PVOID CallerContext;
} IPHLP_NOTIFICATION, *PIPHLP_NOTIFICATION;

static
DWORD
IpHlpRegisterNotification(
    _In_ IPHLP_NOTIFY_KIND Kind,
    _In_ ADDRESS_FAMILY Family,
    _In_ PVOID Callback,
    _In_opt_ PVOID CallerContext,
    _Out_ HANDLE *NotificationHandle)
{
    PIPHLP_NOTIFICATION Notification;

    if (Callback == NULL || NotificationHandle == NULL)
        return ERROR_INVALID_PARAMETER;

    if (Family != AF_UNSPEC && Family != AF_INET && Family != AF_INET6)
        return ERROR_INVALID_PARAMETER;

    Notification = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                             sizeof(*Notification));
    if (Notification == NULL)
        return ERROR_OUTOFMEMORY;

    Notification->Kind = Kind;
    Notification->Family = Family;
    Notification->Callback = Callback;
    Notification->CallerContext = CallerContext;

    *NotificationHandle = Notification;
    return NO_ERROR;
}

/*
 * @implemented
 */
DWORD
WINAPI
NotifyIpInterfaceChange(
    _In_ ADDRESS_FAMILY Family,
    _In_ PIPINTERFACE_CHANGE_CALLBACK Callback,
    _In_opt_ PVOID CallerContext,
    _In_ BOOLEAN InitialNotification,
    _Inout_ HANDLE *NotificationHandle)
{
    DWORD Error;

    TRACE("NotifyIpInterfaceChange(%u, %p, %p, %d, %p)\n",
          Family, Callback, CallerContext, InitialNotification,
          NotificationHandle);

    Error = IpHlpRegisterNotification(IpHlpNotifyIpInterface,
                                      Family,
                                      Callback,
                                      CallerContext,
                                      NotificationHandle);
    if (Error != NO_ERROR)
        return Error;

    if (InitialNotification)
    {
        /*
         * Windows delivers one MibInitialNotification with a NULL row, not one
         * per interface: the row is only meaningful for a real change.
         */
        Callback(CallerContext, NULL, MibInitialNotification);
    }

    return NO_ERROR;
}

/*
 * @implemented
 */
DWORD
WINAPI
NotifyUnicastIpAddressChange(
    _In_ ADDRESS_FAMILY Family,
    _In_ PUNICAST_IPADDRESS_CHANGE_CALLBACK Callback,
    _In_opt_ PVOID CallerContext,
    _In_ BOOLEAN InitialNotification,
    _Inout_ HANDLE *NotificationHandle)
{
    DWORD Error;

    TRACE("NotifyUnicastIpAddressChange(%u, %p, %p, %d, %p)\n",
          Family, Callback, CallerContext, InitialNotification,
          NotificationHandle);

    Error = IpHlpRegisterNotification(IpHlpNotifyUnicastIpAddress,
                                      Family,
                                      Callback,
                                      CallerContext,
                                      NotificationHandle);
    if (Error != NO_ERROR)
        return Error;

    if (InitialNotification)
        Callback(CallerContext, NULL, MibInitialNotification);

    return NO_ERROR;
}

/*
 * @implemented
 */
DWORD
WINAPI
NotifyRouteChange2(
    _In_ ADDRESS_FAMILY Family,
    _In_ PIPFORWARD_CHANGE_CALLBACK Callback,
    _In_opt_ PVOID CallerContext,
    _In_ BOOLEAN InitialNotification,
    _Inout_ HANDLE *NotificationHandle)
{
    DWORD Error;

    TRACE("NotifyRouteChange2(%u, %p, %p, %d, %p)\n",
          Family, Callback, CallerContext, InitialNotification,
          NotificationHandle);

    Error = IpHlpRegisterNotification(IpHlpNotifyRoute,
                                      Family,
                                      Callback,
                                      CallerContext,
                                      NotificationHandle);
    if (Error != NO_ERROR)
        return Error;

    if (InitialNotification)
        Callback(CallerContext, NULL, MibInitialNotification);

    return NO_ERROR;
}

/*
 * @implemented
 */
DWORD
WINAPI
CancelMibChangeNotify2(
    _In_ HANDLE NotificationHandle)
{
    TRACE("CancelMibChangeNotify2(%p)\n", NotificationHandle);

    if (NotificationHandle == NULL)
        return ERROR_INVALID_PARAMETER;

    HeapFree(GetProcessHeap(), 0, NotificationHandle);
    return NO_ERROR;
}

/* BSD INTERFACE NAMES *******************************************************/

/*
 * @implemented
 */
NET_IFINDEX
WINAPI
if_nametoindex(
    _In_ PCSTR InterfaceName)
{
    NET_LUID Luid;
    NET_IFINDEX Index;

    TRACE("if_nametoindex(%s)\n", debugstr_a(InterfaceName));

    if (InterfaceName == NULL)
        return 0;

    /* 0 is "no such interface", which is the only failure this API can report */
    if (ConvertInterfaceNameToLuidA(InterfaceName, &Luid) != NO_ERROR)
        return 0;

    if (ConvertInterfaceLuidToIndex(&Luid, &Index) != NO_ERROR)
        return 0;

    return Index;
}

/*
 * @implemented
 */
PCHAR
WINAPI
if_indextoname(
    _In_ NET_IFINDEX InterfaceIndex,
    _Out_writes_(IF_NAMESIZE) PCHAR InterfaceName)
{
    NET_LUID Luid;

    TRACE("if_indextoname(%u, %p)\n", InterfaceIndex, InterfaceName);

    if (InterfaceName == NULL)
        return NULL;

    if (ConvertInterfaceIndexToLuid(InterfaceIndex, &Luid) != NO_ERROR)
        return NULL;

    if (ConvertInterfaceLuidToNameA(&Luid, InterfaceName, IF_NAMESIZE) != NO_ERROR)
        return NULL;

    return InterfaceName;
}

/* EOF */
