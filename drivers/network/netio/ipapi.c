/*
 * PROJECT:     ReactOS Network Programming Interface
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Kernel IP Helper: unicast addresses, interface rows and their change notification
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <ntifs.h>
#include <ndis.h>
#include <ws2def.h>
#include <ws2ipdef.h>
#include <netioapi.h>
#include <tdiinfo.h>
#include <tcpioctl.h>

#define NDEBUG
#include <reactos/debug.h>

#define TAG_NETIO_MIB       'BMIN'
#define NETIO_ADDRESS_LIMIT 64
#define NETIO_POLL_MS       2000
#define NETIO_IFTYPE_LOOPBACK   24
#define NETIO_IFTYPE_WIFI       71
#define NETIO_IF_DESCR_MAX      256

/* IFEntry.if_operstatus from the stack, connected and operational count as up */
#define NETIO_OPER_CONNECTED    4

typedef struct _NETIO_IF_SNAPSHOT
{
    IFEntry Entry;
    UCHAR Description[NETIO_IF_DESCR_MAX];
} NETIO_IF_SNAPSHOT, *PNETIO_IF_SNAPSHOT;

typedef enum _NETIO_NOTIFY_KIND
{
    NetioNotifyAddress,
    NetioNotifyInterface
} NETIO_NOTIFY_KIND;

typedef struct _NETIO_ADDRESS_NOTIFY
{
    NETIO_NOTIFY_KIND Kind;
    ADDRESS_FAMILY Family;
    union
    {
        PUNICAST_IPADDRESS_CHANGE_CALLBACK Callback;
        PIPINTERFACE_CHANGE_CALLBACK InterfaceCallback;
    };
    PVOID CallerContext;
    KTIMER Timer;
    KDPC Dpc;
    WORK_QUEUE_ITEM WorkItem;
    KEVENT Idle;
    volatile LONG Queued;
    BOOLEAN Cancelled;
    BOOLEAN InitialPending;
    ULONG KnownCount;
    union
    {
        IPAddrEntry *Known;
        PNETIO_IF_SNAPSHOT KnownInterfaces;
    };
} NETIO_ADDRESS_NOTIFY, *PNETIO_ADDRESS_NOTIFY;

/* The route row the stack reads and writes, RFC 1213 order */
typedef struct _NETIO_ROUTE_ENTRY
{
    ULONG Dest;
    ULONG Index;
    ULONG Metric1;
    ULONG Metric2;
    ULONG Metric3;
    ULONG Metric4;
    ULONG Gateway;
    ULONG Type;
    ULONG Proto;
    ULONG Age;
    ULONG Mask;
    ULONG Metric5;
    ULONG Info;
} NETIO_ROUTE_ENTRY, *PNETIO_ROUTE_ENTRY;

#define NETIO_ROUTE_LIMIT       128
#define NETIO_ROUTE_DELETE      2
#define NETIO_ROUTE_ADD         3

/* What IOCTL_SET_IP_ADDRESS takes */
typedef struct _NETIO_SET_ADDRESS
{
    ULONG Index;
    ULONG Address;
    ULONG Mask;
} NETIO_SET_ADDRESS, *PNETIO_SET_ADDRESS;

static
NTSTATUS
NetiopOpenTcp(
    _Out_ PHANDLE Handle)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\Tcp");
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;

    InitializeObjectAttributes(&Attributes, &Name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    return ZwCreateFile(Handle,
                        GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE,
                        &Attributes,
                        &IoStatus,
                        NULL,
                        FILE_ATTRIBUTE_NORMAL,
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        FILE_OPEN_IF,
                        FILE_SYNCHRONOUS_IO_NONALERT,
                        NULL,
                        0);
}

static
NTSTATUS
NetiopQueryTcp(
    _In_ HANDLE Tcp,
    _In_ ULONG Class,
    _In_ ULONG Id,
    _In_ ULONG Entity,
    _In_ ULONG Instance,
    _Out_writes_bytes_(Size) PVOID Buffer,
    _In_ ULONG Size,
    _Out_ PULONG Returned)
{
    TCP_REQUEST_QUERY_INFORMATION_EX Request;
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS Status;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.ID.toi_class = Class;
    Request.ID.toi_type = INFO_TYPE_PROVIDER;
    Request.ID.toi_id = Id;
    Request.ID.toi_entity.tei_entity = Entity;
    Request.ID.toi_entity.tei_instance = Instance;

    Status = ZwDeviceIoControlFile(Tcp,
                                   NULL,
                                   NULL,
                                   NULL,
                                   &IoStatus,
                                   IOCTL_TCP_QUERY_INFORMATION_EX,
                                   &Request,
                                   sizeof(Request),
                                   Buffer,
                                   Size);
    *Returned = NT_SUCCESS(Status) ? (ULONG)IoStatus.Information : 0;
    return Status;
}

/**
 * @brief Collects the IPv4 addresses and the interfaces the stack reports.
 * Either output may be NULL when the caller does not want it.
 */
static
NTSTATUS
NetiopSnapshot(
    _Outptr_opt_result_maybenull_ IPAddrEntry **Addresses,
    _Out_opt_ PULONG AddressCount,
    _Outptr_opt_result_maybenull_ PNETIO_IF_SNAPSHOT *Interfaces,
    _Out_opt_ PULONG InterfaceCount)
{
    IPAddrEntry *AddressList = NULL;
    PNETIO_IF_SNAPSHOT InterfaceList = NULL;
    TDIEntityID *Entities;
    ULONG Entity, Count, Returned;
    ULONG Addressed = 0, Interfaced = 0;
    HANDLE Tcp;
    NTSTATUS Status;

    if (Addresses)
        *Addresses = NULL;
    if (Interfaces)
        *Interfaces = NULL;

    Status = NetiopOpenTcp(&Tcp);
    if (!NT_SUCCESS(Status))
        return Status;

    Entities = ExAllocatePoolWithTag(PagedPool, MAX_TDI_ENTITIES * sizeof(*Entities), TAG_NETIO_MIB);
    if (Addresses)
        AddressList = ExAllocatePoolZero(PagedPool, NETIO_ADDRESS_LIMIT * sizeof(*AddressList), TAG_NETIO_MIB);
    if (Interfaces)
        InterfaceList = ExAllocatePoolZero(PagedPool, NETIO_ADDRESS_LIMIT * sizeof(*InterfaceList), TAG_NETIO_MIB);

    if (!Entities || (Addresses && !AddressList) || (Interfaces && !InterfaceList))
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Done;
    }

    Status = NetiopQueryTcp(Tcp, INFO_CLASS_GENERIC, ENTITY_LIST_ID, GENERIC_ENTITY, 0,
                            Entities, MAX_TDI_ENTITIES * sizeof(*Entities), &Returned);
    if (!NT_SUCCESS(Status))
        goto Done;

    Count = Returned / sizeof(*Entities);
    for (Entity = 0; Entity < Count; Entity++)
    {
        if (AddressList && Entities[Entity].tei_entity == CL_NL_ENTITY &&
            Addressed < NETIO_ADDRESS_LIMIT)
        {
            if (NT_SUCCESS(NetiopQueryTcp(Tcp, INFO_CLASS_PROTOCOL, IP_MIB_ADDRTABLE_ENTRY_ID,
                                          CL_NL_ENTITY, Entities[Entity].tei_instance,
                                          &AddressList[Addressed],
                                          (NETIO_ADDRESS_LIMIT - Addressed) * sizeof(*AddressList),
                                          &Returned)))
            {
                Addressed += Returned / sizeof(*AddressList);
            }
        }
        else if (InterfaceList && Entities[Entity].tei_entity == IF_ENTITY &&
                 Interfaced < NETIO_ADDRESS_LIMIT)
        {
            if (NT_SUCCESS(NetiopQueryTcp(Tcp, INFO_CLASS_PROTOCOL, IF_MIB_STATS_ID,
                                          IF_ENTITY, Entities[Entity].tei_instance,
                                          &InterfaceList[Interfaced],
                                          sizeof(*InterfaceList),
                                          &Returned)) &&
                Returned >= FIELD_OFFSET(IFEntry, if_descr))
            {
                Interfaced++;
            }
        }
    }

    Status = STATUS_SUCCESS;

Done:
    ZwClose(Tcp);
    if (Entities)
        ExFreePoolWithTag(Entities, TAG_NETIO_MIB);

    if (!NT_SUCCESS(Status))
    {
        if (AddressList)
            ExFreePoolWithTag(AddressList, TAG_NETIO_MIB);
        if (InterfaceList)
            ExFreePoolWithTag(InterfaceList, TAG_NETIO_MIB);
        return Status;
    }

    if (Addresses)
    {
        *Addresses = AddressList;
        *AddressCount = Addressed;
    }
    if (Interfaces)
    {
        *Interfaces = InterfaceList;
        *InterfaceCount = Interfaced;
    }
    return STATUS_SUCCESS;
}

static
NET_LUID
NetiopLuid(
    _In_ ULONG Index,
    _In_ ULONG Type)
{
    NET_LUID Luid;

    Luid.Value = 0;
    Luid.Info.NetLuidIndex = Index;
    Luid.Info.IfType = (USHORT)Type;
    return Luid;
}

static
ULONG
NetiopInterfaceType(
    _In_reads_(Count) PNETIO_IF_SNAPSHOT Interfaces,
    _In_ ULONG Count,
    _In_ ULONG Index)
{
    ULONG Interface;

    for (Interface = 0; Interface < Count; Interface++)
    {
        if (Interfaces[Interface].Entry.if_index == Index)
            return Interfaces[Interface].Entry.if_type;
    }

    return 0;
}

static
UINT8
NetiopPrefixLength(
    _In_ ULONG Mask)
{
    UINT8 Length = 0;

    while (Mask)
    {
        Length += (UINT8)(Mask & 1);
        Mask >>= 1;
    }

    return Length;
}

static
VOID
NetiopFillAddressRow(
    _Out_ PMIB_UNICASTIPADDRESS_ROW Row,
    _In_ IPAddrEntry *Address,
    _In_ ULONG Type)
{
    BOOLEAN Loopback = ((Address->iae_addr & 0xFF) == 127);

    RtlZeroMemory(Row, sizeof(*Row));
    Row->Address.si_family = AF_INET;
    Row->Address.Ipv4.sin_family = AF_INET;
    Row->Address.Ipv4.sin_addr.s_addr = Address->iae_addr;
    Row->InterfaceIndex = Address->iae_index;
    Row->InterfaceLuid = NetiopLuid(Address->iae_index, Type);
    Row->PrefixOrigin = Loopback ? IpPrefixOriginWellKnown : IpPrefixOriginOther;
    Row->SuffixOrigin = Loopback ? IpSuffixOriginWellKnown : IpSuffixOriginOther;
    Row->ValidLifetime = MAXULONG;
    Row->PreferredLifetime = MAXULONG;
    Row->OnLinkPrefixLength = NetiopPrefixLength(Address->iae_mask);
    Row->DadState = IpDadStatePreferred;
}

static
BOOLEAN
NetiopFamilyHasIpv4(
    _In_ ADDRESS_FAMILY Family)
{
    return (Family == AF_UNSPEC) || (Family == AF_INET);
}

static
ULONG
NetiopUsableAddresses(
    _Inout_updates_(Count) IPAddrEntry *Addresses,
    _In_ ULONG Count)
{
    ULONG Index, Kept = 0;

    /* An interface still waiting for an address reports 0.0.0.0 */
    for (Index = 0; Index < Count; Index++)
    {
        if (Addresses[Index].iae_addr != 0)
            Addresses[Kept++] = Addresses[Index];
    }

    return Kept;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NETIOAPI_API
GetUnicastIpAddressTable(
    _In_ ADDRESS_FAMILY Family,
    _Outptr_ PMIB_UNICASTIPADDRESS_TABLE *Table)
{
    PMIB_UNICASTIPADDRESS_TABLE Result;
    PNETIO_IF_SNAPSHOT Interfaces = NULL;
    IPAddrEntry *Addresses = NULL;
    ULONG AddressCount = 0, InterfaceCount = 0, Index;
    NTSTATUS Status;

    if (!Table || ((Family != AF_UNSPEC) && (Family != AF_INET) && (Family != AF_INET6)))
        return STATUS_INVALID_PARAMETER;

    *Table = NULL;

    if (NetiopFamilyHasIpv4(Family))
    {
        Status = NetiopSnapshot(&Addresses, &AddressCount, &Interfaces, &InterfaceCount);
        if (!NT_SUCCESS(Status))
            return Status;

        AddressCount = NetiopUsableAddresses(Addresses, AddressCount);
    }

    Result = ExAllocatePoolZero(NonPagedPoolNx,
                                FIELD_OFFSET(MIB_UNICASTIPADDRESS_TABLE, Table) +
                                max(AddressCount, 1) * sizeof(MIB_UNICASTIPADDRESS_ROW),
                                TAG_NETIO_MIB);
    if (!Result)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Done;
    }

    for (Index = 0; Index < AddressCount; Index++)
    {
        NetiopFillAddressRow(&Result->Table[Index],
                             &Addresses[Index],
                             NetiopInterfaceType(Interfaces, InterfaceCount, Addresses[Index].iae_index));
    }

    Result->NumEntries = AddressCount;
    *Table = Result;
    Status = STATUS_SUCCESS;

Done:
    if (Addresses)
        ExFreePoolWithTag(Addresses, TAG_NETIO_MIB);
    if (Interfaces)
        ExFreePoolWithTag(Interfaces, TAG_NETIO_MIB);
    return Status;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NETIOAPI_API
GetUnicastIpAddressEntry(
    _Inout_ PMIB_UNICASTIPADDRESS_ROW Row)
{
    PMIB_UNICASTIPADDRESS_TABLE Table;
    ULONG Index;
    NTSTATUS Status;

    if (!Row)
        return STATUS_INVALID_PARAMETER;

    if ((Row->InterfaceLuid.Value == 0) && (Row->InterfaceIndex == 0))
        return STATUS_INVALID_PARAMETER;

    if (Row->Address.si_family != AF_INET)
        return (Row->Address.si_family == AF_INET6) ? STATUS_NOT_FOUND : STATUS_INVALID_PARAMETER;

    Status = GetUnicastIpAddressTable(AF_INET, &Table);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = STATUS_NOT_FOUND;
    for (Index = 0; Index < Table->NumEntries; Index++)
    {
        PMIB_UNICASTIPADDRESS_ROW Candidate = &Table->Table[Index];

        if (Candidate->Address.Ipv4.sin_addr.s_addr != Row->Address.Ipv4.sin_addr.s_addr)
            continue;

        /* The LUID names the interface when it is given, the index otherwise */
        if (Row->InterfaceLuid.Value != 0)
        {
            if (Candidate->InterfaceLuid.Info.NetLuidIndex != Row->InterfaceLuid.Info.NetLuidIndex)
                continue;
        }
        else if (Candidate->InterfaceIndex != Row->InterfaceIndex)
        {
            continue;
        }

        *Row = *Candidate;
        Status = STATUS_SUCCESS;
        break;
    }

    ExFreePoolWithTag(Table, TAG_NETIO_MIB);
    return Status;
}

VOID
NETIOAPI_API_
FreeMibTable(
    _In_ PVOID Memory)
{
    if (Memory)
        ExFreePoolWithTag(Memory, TAG_NETIO_MIB);
}

static
VOID
NetiopFillInterfaceRow(
    _Inout_ PMIB_IF_ROW2 Row,
    _In_ PNETIO_IF_SNAPSHOT Interface)
{
    IFEntry *Entry = &Interface->Entry;
    BOOLEAN Loopback = (Entry->if_type == NETIO_IFTYPE_LOOPBACK);
    BOOLEAN Up = (Entry->if_operstatus >= NETIO_OPER_CONNECTED);
    ULONG Length, Index;

    RtlZeroMemory(Row, sizeof(*Row));
    Row->InterfaceIndex = Entry->if_index;
    Row->InterfaceLuid = NetiopLuid(Entry->if_index, Entry->if_type);

    Length = min(Entry->if_descrlen, IF_MAX_STRING_SIZE);
    Length = min(Length, NETIO_IF_DESCR_MAX - 1);
    for (Index = 0; Index < Length && Entry->if_descr[Index] != ANSI_NULL; Index++)
    {
        Row->Description[Index] = Entry->if_descr[Index];
        Row->Alias[Index] = Entry->if_descr[Index];
    }

    Length = min(Entry->if_physaddrlen, MAX_PHYSADDR_SIZE);
    Row->PhysicalAddressLength = Length;
    RtlCopyMemory(Row->PhysicalAddress, Entry->if_physaddr, Length);
    RtlCopyMemory(Row->PermanentPhysicalAddress, Entry->if_physaddr, Length);

    Row->Mtu = Entry->if_mtu;
    Row->Type = Entry->if_type;
    Row->TunnelType = TUNNEL_TYPE_NONE;
    Row->MediaType = Loopback ? NdisMediumLoopback : NdisMedium802_3;
    Row->PhysicalMediumType = (Entry->if_type == NETIO_IFTYPE_WIFI) ?
                              NdisPhysicalMediumNative802_11 : NdisPhysicalMediumUnspecified;
    Row->AccessType = Loopback ? NET_IF_ACCESS_LOOPBACK : NET_IF_ACCESS_BROADCAST;
    Row->DirectionType = NET_IF_DIRECTION_SENDRECEIVE;
    Row->InterfaceAndOperStatusFlags.HardwareInterface = !Loopback;
    Row->InterfaceAndOperStatusFlags.ConnectorPresent = !Loopback;
    Row->InterfaceAndOperStatusFlags.NotMediaConnected = !Up;
    Row->OperStatus = Up ? IfOperStatusUp : IfOperStatusDown;
    Row->AdminStatus = (Entry->if_adminstatus == 1) ? NET_IF_ADMIN_STATUS_UP : NET_IF_ADMIN_STATUS_DOWN;
    Row->MediaConnectState = Up ? MediaConnectStateConnected : MediaConnectStateDisconnected;
    Row->ConnectionType = NET_IF_CONNECTION_DEDICATED;
    Row->TransmitLinkSpeed = Entry->if_speed;
    Row->ReceiveLinkSpeed = Entry->if_speed;
    Row->InOctets = Entry->if_inoctets;
    Row->InUcastPkts = Entry->if_inucastpkts;
    Row->InNUcastPkts = Entry->if_innucastpkts;
    Row->InDiscards = Entry->if_indiscards;
    Row->InErrors = Entry->if_inerrors;
    Row->InUnknownProtos = Entry->if_inunknownprotos;
    Row->OutOctets = Entry->if_outoctets;
    Row->OutUcastPkts = Entry->if_outucastpkts;
    Row->OutNUcastPkts = Entry->if_outnucastpkts;
    Row->OutDiscards = Entry->if_outdiscards;
    Row->OutErrors = Entry->if_outerrors;
    Row->OutQLen = Entry->if_outqlen;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NETIOAPI_API
GetIfEntry2(
    _Inout_ PMIB_IF_ROW2 Row)
{
    PNETIO_IF_SNAPSHOT Interfaces;
    ULONG Count, Index;
    NTSTATUS Status;

    if (!Row || ((Row->InterfaceLuid.Value == 0) && (Row->InterfaceIndex == 0)))
        return STATUS_INVALID_PARAMETER;

    Status = NetiopSnapshot(NULL, NULL, &Interfaces, &Count);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = STATUS_NOT_FOUND;
    for (Index = 0; Index < Count; Index++)
    {
        ULONG IfIndex = Interfaces[Index].Entry.if_index;

        if ((Row->InterfaceLuid.Value != 0) ?
            (Row->InterfaceLuid.Info.NetLuidIndex == IfIndex) :
            (Row->InterfaceIndex == IfIndex))
        {
            NetiopFillInterfaceRow(Row, &Interfaces[Index]);
            Status = STATUS_SUCCESS;
            break;
        }
    }

    ExFreePoolWithTag(Interfaces, TAG_NETIO_MIB);
    return Status;
}

/**
 * @brief Reads one interface's row, with or without its traffic statistics.
 *
 * @param[in] Level
 * MibIfEntryNormal for the whole row, MibIfEntryNormalWithoutStatistics to leave the counters zero.
 */
_IRQL_requires_max_(PASSIVE_LEVEL)
NETIOAPI_API
GetIfEntry2Ex(
    _In_ MIB_IF_ENTRY_LEVEL Level,
    _Inout_ PMIB_IF_ROW2 Row)
{
    NTSTATUS Status;

    if (Level != MibIfEntryNormal && Level != MibIfEntryNormalWithoutStatistics)
        return STATUS_INVALID_PARAMETER;

    Status = GetIfEntry2(Row);
    if (!NT_SUCCESS(Status) || Level == MibIfEntryNormal)
        return Status;

    Row->InOctets = Row->InUcastPkts = Row->InNUcastPkts = Row->InDiscards = 0;
    Row->InErrors = Row->InUnknownProtos = Row->InUcastOctets = Row->InMulticastOctets = 0;
    Row->InBroadcastOctets = Row->OutOctets = Row->OutUcastPkts = Row->OutNUcastPkts = 0;
    Row->OutDiscards = Row->OutErrors = Row->OutUcastOctets = Row->OutMulticastOctets = 0;
    Row->OutBroadcastOctets = Row->OutQLen = 0;
    return STATUS_SUCCESS;
}

static
BOOLEAN
NetiopAddressListed(
    _In_reads_(Count) IPAddrEntry *List,
    _In_ ULONG Count,
    _In_ IPAddrEntry *Address)
{
    ULONG Index;

    for (Index = 0; Index < Count; Index++)
    {
        if ((List[Index].iae_addr == Address->iae_addr) &&
            (List[Index].iae_index == Address->iae_index))
        {
            return TRUE;
        }
    }

    return FALSE;
}

static
VOID
NetiopReportChanges(
    _In_ PNETIO_ADDRESS_NOTIFY Notify,
    _In_reads_(FromCount) IPAddrEntry *From,
    _In_ ULONG FromCount,
    _In_reads_(ToCount) IPAddrEntry *To,
    _In_ ULONG ToCount,
    _In_ MIB_NOTIFICATION_TYPE Type)
{
    MIB_UNICASTIPADDRESS_ROW Row;
    ULONG Index;

    for (Index = 0; Index < FromCount && !Notify->Cancelled; Index++)
    {
        if (NetiopAddressListed(To, ToCount, &From[Index]))
            continue;

        NetiopFillAddressRow(&Row, &From[Index], 0);
        Notify->Callback(Notify->CallerContext, &Row, Type);
    }
}

static
PNETIO_IF_SNAPSHOT
NetiopFindInterface(
    _In_reads_(Count) PNETIO_IF_SNAPSHOT Interfaces,
    _In_ ULONG Count,
    _In_ ULONG Index)
{
    ULONG Interface;

    for (Interface = 0; Interface < Count; Interface++)
    {
        if (Interfaces[Interface].Entry.if_index == Index)
            return &Interfaces[Interface];
    }

    return NULL;
}

/**
 * @brief Finds the interface a row names, by LUID when it has one, by index otherwise.
 */
static
PNETIO_IF_SNAPSHOT
NetiopFindRowInterface(
    _In_reads_(Count) PNETIO_IF_SNAPSHOT Interfaces,
    _In_ ULONG Count,
    _In_ const NET_LUID *Luid,
    _In_ NET_IFINDEX Index)
{
    return NetiopFindInterface(Interfaces, Count, Luid->Value ? (ULONG)Luid->Info.NetLuidIndex : Index);
}

static
VOID
NetiopFillIpInterfaceRow(
    _Inout_ PMIB_IPINTERFACE_ROW Row,
    _In_ PNETIO_IF_SNAPSHOT Interface)
{
    IFEntry *Entry = &Interface->Entry;
    BOOLEAN Loopback = (Entry->if_type == NETIO_IFTYPE_LOOPBACK);

    RtlZeroMemory(Row, sizeof(*Row));
    Row->Family = AF_INET;
    Row->InterfaceIndex = Entry->if_index;
    Row->InterfaceLuid = NetiopLuid(Entry->if_index, Entry->if_type);
    Row->MaxReassemblySize = MAXUSHORT;
    Row->UseAutomaticMetric = TRUE;
    Row->UseNeighborUnreachabilityDetection = !Loopback;
    Row->RouterDiscoveryBehavior = RouterDiscoveryDhcp;
    Row->DadTransmits = Loopback ? 0 : 3;
    Row->BaseReachableTime = 30000;
    Row->RetransmitTime = 1000;
    Row->PathMtuDiscoveryTimeout = 600000;
    Row->LinkLocalAddressBehavior = LinkLocalDelayed;
    Row->LinkLocalAddressTimeout = 6000;
    Row->ZoneIndices[ScopeLevelInterface] = Entry->if_index;
    Row->ZoneIndices[ScopeLevelLink] = Entry->if_index;
    Row->NlMtu = Entry->if_mtu;
    Row->Connected = (Entry->if_operstatus >= NETIO_OPER_CONNECTED);
    Row->SupportsNeighborDiscovery = !Loopback;
    Row->ReachableTime = Row->BaseReachableTime;
}

static
VOID
NetiopReportInterfaceChanges(
    _In_ PNETIO_ADDRESS_NOTIFY Notify,
    _In_reads_(Count) PNETIO_IF_SNAPSHOT Current,
    _In_ ULONG Count)
{
    PNETIO_IF_SNAPSHOT Known, Interface;
    MIB_IPINTERFACE_ROW Row;
    ULONG Index;

    for (Index = 0; Index < Count && !Notify->Cancelled; Index++)
    {
        Interface = &Current[Index];
        Known = NetiopFindInterface(Notify->KnownInterfaces, Notify->KnownCount, Interface->Entry.if_index);

        NetiopFillIpInterfaceRow(&Row, Interface);
        if (!Known)
        {
            Notify->InterfaceCallback(Notify->CallerContext, &Row, MibAddInstance);
        }
        else if ((Known->Entry.if_mtu != Interface->Entry.if_mtu) ||
                 ((Known->Entry.if_operstatus >= NETIO_OPER_CONNECTED) !=
                  (Interface->Entry.if_operstatus >= NETIO_OPER_CONNECTED)))
        {
            Notify->InterfaceCallback(Notify->CallerContext, &Row, MibParameterNotification);
        }
    }

    for (Index = 0; Index < Notify->KnownCount && !Notify->Cancelled; Index++)
    {
        Interface = &Notify->KnownInterfaces[Index];
        if (NetiopFindInterface(Current, Count, Interface->Entry.if_index))
            continue;

        NetiopFillIpInterfaceRow(&Row, Interface);
        Notify->InterfaceCallback(Notify->CallerContext, &Row, MibDeleteInstance);
    }
}

static
VOID
NetiopAddressPass(
    _In_ PNETIO_ADDRESS_NOTIFY Notify)
{
    IPAddrEntry *Current;
    ULONG Count;

    if (!NT_SUCCESS(NetiopSnapshot(&Current, &Count, NULL, NULL)))
        return;

    Count = NetiopUsableAddresses(Current, Count);

    /* Arrivals are the current ones the last pass lacked, departures the reverse */
    NetiopReportChanges(Notify, Current, Count, Notify->Known, Notify->KnownCount, MibAddInstance);
    NetiopReportChanges(Notify, Notify->Known, Notify->KnownCount, Current, Count, MibDeleteInstance);

    if (Notify->Known)
        ExFreePoolWithTag(Notify->Known, TAG_NETIO_MIB);
    Notify->Known = Current;
    Notify->KnownCount = Count;
}

static
VOID
NetiopInterfacePass(
    _In_ PNETIO_ADDRESS_NOTIFY Notify)
{
    PNETIO_IF_SNAPSHOT Current;
    ULONG Count;

    if (!NT_SUCCESS(NetiopSnapshot(NULL, NULL, &Current, &Count)))
        return;

    NetiopReportInterfaceChanges(Notify, Current, Count);

    if (Notify->KnownInterfaces)
        ExFreePoolWithTag(Notify->KnownInterfaces, TAG_NETIO_MIB);
    Notify->KnownInterfaces = Current;
    Notify->KnownCount = Count;
}

static
VOID
NTAPI
NetiopAddressWorker(
    _In_ PVOID Context)
{
    PNETIO_ADDRESS_NOTIFY Notify = Context;

    if (Notify->InitialPending && !Notify->Cancelled)
    {
        Notify->InitialPending = FALSE;
        if (Notify->Kind == NetioNotifyInterface)
            Notify->InterfaceCallback(Notify->CallerContext, NULL, MibInitialNotification);
        else
            Notify->Callback(Notify->CallerContext, NULL, MibInitialNotification);
    }

    if (!Notify->Cancelled)
    {
        if (Notify->Kind == NetioNotifyInterface)
            NetiopInterfacePass(Notify);
        else
            NetiopAddressPass(Notify);
    }

    InterlockedExchange(&Notify->Queued, 0);
    KeSetEvent(&Notify->Idle, IO_NO_INCREMENT, FALSE);
}

static
VOID
NTAPI
NetiopAddressPoll(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID SystemArgument1,
    _In_opt_ PVOID SystemArgument2)
{
    PNETIO_ADDRESS_NOTIFY Notify = Context;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    /* One pass at a time, a slow one just skips the next tick */
    if (Notify->Cancelled || InterlockedCompareExchange(&Notify->Queued, 1, 0) != 0)
        return;

    KeClearEvent(&Notify->Idle);
    ExQueueWorkItem(&Notify->WorkItem, DelayedWorkQueue);
}

static
NTSTATUS
NetiopStartNotify(
    _In_ NETIO_NOTIFY_KIND Kind,
    _In_ ADDRESS_FAMILY Family,
    _In_ PVOID Callback,
    _In_opt_ PVOID CallerContext,
    _In_ BOOLEAN InitialNotification,
    _Inout_ HANDLE *NotificationHandle)
{
    PNETIO_ADDRESS_NOTIFY Notify;
    LARGE_INTEGER DueTime;

    if (!Callback || !NotificationHandle ||
        ((Family != AF_UNSPEC) && (Family != AF_INET) && (Family != AF_INET6)))
    {
        return STATUS_INVALID_PARAMETER;
    }

    Notify = ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Notify), TAG_NETIO_MIB);
    if (!Notify)
        return STATUS_INSUFFICIENT_RESOURCES;

    Notify->Kind = Kind;
    Notify->Family = Family;
    Notify->Callback = Callback;
    Notify->CallerContext = CallerContext;
    Notify->InitialPending = InitialNotification;
    KeInitializeEvent(&Notify->Idle, NotificationEvent, TRUE);
    KeInitializeTimerEx(&Notify->Timer, NotificationTimer);
    KeInitializeDpc(&Notify->Dpc, NetiopAddressPoll, Notify);
    ExInitializeWorkItem(&Notify->WorkItem, NetiopAddressWorker, Notify);

    /* What exists now is the baseline, only later changes are reported */
    if (NetiopFamilyHasIpv4(Family))
    {
        if (Kind == NetioNotifyInterface)
        {
            NetiopSnapshot(NULL, NULL, &Notify->KnownInterfaces, &Notify->KnownCount);
        }
        else if (NT_SUCCESS(NetiopSnapshot(&Notify->Known, &Notify->KnownCount, NULL, NULL)))
        {
            Notify->KnownCount = NetiopUsableAddresses(Notify->Known, Notify->KnownCount);
        }
    }

    *NotificationHandle = Notify;

    /* IPv6 has no addresses or interfaces here, so only the initial notification can come */
    if (InitialNotification)
    {
        InterlockedExchange(&Notify->Queued, 1);
        KeClearEvent(&Notify->Idle);
        ExQueueWorkItem(&Notify->WorkItem, DelayedWorkQueue);
    }

    if (NetiopFamilyHasIpv4(Family))
    {
        DueTime.QuadPart = -10000LL * NETIO_POLL_MS;
        KeSetTimerEx(&Notify->Timer, DueTime, NETIO_POLL_MS, &Notify->Dpc);
    }

    return STATUS_SUCCESS;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NETIOAPI_API
NotifyUnicastIpAddressChange(
    _In_ ADDRESS_FAMILY Family,
    _In_ PUNICAST_IPADDRESS_CHANGE_CALLBACK Callback,
    _In_opt_ PVOID CallerContext,
    _In_ BOOLEAN InitialNotification,
    _Inout_ HANDLE *NotificationHandle)
{
    return NetiopStartNotify(NetioNotifyAddress,
                             Family,
                             (PVOID)Callback,
                             CallerContext,
                             InitialNotification,
                             NotificationHandle);
}

/**
 * @brief Calls back when an IP interface comes, goes, or its MTU or connected state changes.
 */
_IRQL_requires_max_(PASSIVE_LEVEL)
NETIOAPI_API
NotifyIpInterfaceChange(
    _In_ ADDRESS_FAMILY Family,
    _In_ PIPINTERFACE_CHANGE_CALLBACK Callback,
    _In_opt_ PVOID CallerContext,
    _In_ BOOLEAN InitialNotification,
    _Inout_ HANDLE *NotificationHandle)
{
    return NetiopStartNotify(NetioNotifyInterface,
                             Family,
                             (PVOID)Callback,
                             CallerContext,
                             InitialNotification,
                             NotificationHandle);
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NETIOAPI_API
CancelMibChangeNotify2(
    _In_ HANDLE NotificationHandle)
{
    PNETIO_ADDRESS_NOTIFY Notify = NotificationHandle;

    if (!Notify)
        return STATUS_INVALID_PARAMETER;

    Notify->Cancelled = TRUE;
    KeCancelTimer(&Notify->Timer);
    KeFlushQueuedDpcs();

    /* A pass already running finishes before the memory goes */
    KeWaitForSingleObject(&Notify->Idle, Executive, KernelMode, FALSE, NULL);

    if (Notify->Known)
        ExFreePoolWithTag(Notify->Known, TAG_NETIO_MIB);
    ExFreePoolWithTag(Notify, TAG_NETIO_MIB);
    return STATUS_SUCCESS;
}

/* INTERFACES *****************************************************************/

_IRQL_requires_max_(PASSIVE_LEVEL)
NETIOAPI_API
GetIfTable2(
    _Outptr_ PMIB_IF_TABLE2 *Table)
{
    PNETIO_IF_SNAPSHOT Interfaces;
    PMIB_IF_TABLE2 Result;
    ULONG Count, Index;
    NTSTATUS Status;

    if (!Table)
        return STATUS_INVALID_PARAMETER;

    *Table = NULL;

    Status = NetiopSnapshot(NULL, NULL, &Interfaces, &Count);
    if (!NT_SUCCESS(Status))
        return Status;

    Result = ExAllocatePoolZero(NonPagedPoolNx,
                                FIELD_OFFSET(MIB_IF_TABLE2, Table) + max(Count, 1) * sizeof(MIB_IF_ROW2),
                                TAG_NETIO_MIB);
    if (!Result)
    {
        ExFreePoolWithTag(Interfaces, TAG_NETIO_MIB);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    for (Index = 0; Index < Count; Index++)
        NetiopFillInterfaceRow(&Result->Table[Index], &Interfaces[Index]);

    Result->NumEntries = Count;
    *Table = Result;

    ExFreePoolWithTag(Interfaces, TAG_NETIO_MIB);
    return STATUS_SUCCESS;
}

/**
 * @brief Hands out the GUID of the adapter under an interface.
 * @return STATUS_NOT_FOUND for an interface without an adapter, such as loopback.
 */
_IRQL_requires_max_(PASSIVE_LEVEL)
NETIOAPI_API
ConvertInterfaceLuidToGuid(
    _In_ const NET_LUID *InterfaceLuid,
    _Out_ GUID *InterfaceGuid)
{
    PNETIO_IF_SNAPSHOT Interfaces, Interface;
    ANSI_STRING AnsiName;
    UNICODE_STRING Name;
    ULONG Count, Length;
    NTSTATUS Status;

    if (!InterfaceLuid || !InterfaceGuid)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(InterfaceGuid, sizeof(*InterfaceGuid));

    Status = NetiopSnapshot(NULL, NULL, &Interfaces, &Count);
    if (!NT_SUCCESS(Status))
        return Status;

    Interface = NetiopFindInterface(Interfaces, Count, (ULONG)InterfaceLuid->Info.NetLuidIndex);
    if (!Interface)
    {
        Status = STATUS_NOT_FOUND;
        goto Quit;
    }

    /* The stack names an adapter interface after the GUID of its binding */
    Length = min(Interface->Entry.if_descrlen, NETIO_IF_DESCR_MAX - 1);
    ((PUCHAR)Interface->Entry.if_descr)[Length] = ANSI_NULL;
    RtlInitAnsiString(&AnsiName, (PCSZ)Interface->Entry.if_descr);

    Status = RtlAnsiStringToUnicodeString(&Name, &AnsiName, TRUE);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Status = RtlGUIDFromString(&Name, InterfaceGuid);
    RtlFreeUnicodeString(&Name);
    if (!NT_SUCCESS(Status))
    {
        RtlZeroMemory(InterfaceGuid, sizeof(*InterfaceGuid));
        Status = STATUS_NOT_FOUND;
    }

Quit:
    ExFreePoolWithTag(Interfaces, TAG_NETIO_MIB);
    return Status;
}

/**
 * @brief Prepares a row for SetIpInterfaceEntry, every field reads as "leave unchanged".
 */
VOID
NETIOAPI_API_
InitializeIpInterfaceEntry(
    _Out_ PMIB_IPINTERFACE_ROW Row)
{
    RtlFillMemory(Row, sizeof(*Row), 0xFF);
    Row->Family = AF_UNSPEC;
    Row->InterfaceLuid.Value = 0;
    Row->InterfaceIndex = 0;
    Row->BaseReachableTime = 0;
    Row->RetransmitTime = 0;
    Row->PathMtuDiscoveryTimeout = 0;
    Row->NlMtu = 0;
}

static
NTSTATUS
NetiopLookupIpInterface(
    _In_ const MIB_IPINTERFACE_ROW *Row,
    _Out_opt_ PMIB_IPINTERFACE_ROW Result)
{
    PNETIO_IF_SNAPSHOT Interfaces, Interface;
    ULONG Count;
    NTSTATUS Status;

    if (!Row || ((Row->Family != AF_INET) && (Row->Family != AF_INET6)))
        return STATUS_INVALID_PARAMETER;

    if (!Row->InterfaceLuid.Value && !Row->InterfaceIndex)
        return STATUS_INVALID_PARAMETER;

    /* There is no IPv6 stack, so no interface has an IPv6 half */
    if (Row->Family == AF_INET6)
        return STATUS_NOT_FOUND;

    Status = NetiopSnapshot(NULL, NULL, &Interfaces, &Count);
    if (!NT_SUCCESS(Status))
        return Status;

    Interface = NetiopFindRowInterface(Interfaces, Count, &Row->InterfaceLuid, Row->InterfaceIndex);
    if (!Interface)
        Status = STATUS_NOT_FOUND;
    else if (Result)
        NetiopFillIpInterfaceRow(Result, Interface);

    ExFreePoolWithTag(Interfaces, TAG_NETIO_MIB);
    return Status;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NETIOAPI_API
GetIpInterfaceEntry(
    _Inout_ PMIB_IPINTERFACE_ROW Row)
{
    MIB_IPINTERFACE_ROW Result;
    NTSTATUS Status;

    Status = NetiopLookupIpInterface(Row, &Result);
    if (NT_SUCCESS(Status))
        *Row = Result;

    return Status;
}

/**
 * @brief Changes the settable fields of an IP interface.
 * @remarks The stack keeps none of them per interface, the interface only has to exist.
 */
_IRQL_requires_max_(PASSIVE_LEVEL)
NETIOAPI_API
SetIpInterfaceEntry(
    _Inout_ PMIB_IPINTERFACE_ROW Row)
{
    return NetiopLookupIpInterface(Row, NULL);
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NETIOAPI_API
GetIpInterfaceTable(
    _In_ ADDRESS_FAMILY Family,
    _Outptr_ PMIB_IPINTERFACE_TABLE *Table)
{
    PNETIO_IF_SNAPSHOT Interfaces = NULL;
    PMIB_IPINTERFACE_TABLE Result;
    ULONG Count = 0, Index;
    NTSTATUS Status;

    if (!Table || ((Family != AF_UNSPEC) && (Family != AF_INET) && (Family != AF_INET6)))
        return STATUS_INVALID_PARAMETER;

    *Table = NULL;

    if (NetiopFamilyHasIpv4(Family))
    {
        Status = NetiopSnapshot(NULL, NULL, &Interfaces, &Count);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    Result = ExAllocatePoolZero(NonPagedPoolNx,
                                FIELD_OFFSET(MIB_IPINTERFACE_TABLE, Table) +
                                max(Count, 1) * sizeof(MIB_IPINTERFACE_ROW),
                                TAG_NETIO_MIB);
    if (!Result)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quit;
    }

    for (Index = 0; Index < Count; Index++)
        NetiopFillIpInterfaceRow(&Result->Table[Index], &Interfaces[Index]);

    Result->NumEntries = Count;
    *Table = Result;
    Status = STATUS_SUCCESS;

Quit:
    if (Interfaces)
        ExFreePoolWithTag(Interfaces, TAG_NETIO_MIB);
    return Status;
}

/* ADDRESSES ******************************************************************/

VOID
NETIOAPI_API_
InitializeUnicastIpAddressEntry(
    _Out_ PMIB_UNICASTIPADDRESS_ROW Row)
{
    RtlZeroMemory(Row, sizeof(*Row));
    Row->PrefixOrigin = IpPrefixOriginUnchanged;
    Row->SuffixOrigin = IpSuffixOriginUnchanged;
    Row->ValidLifetime = MAXULONG;
    Row->PreferredLifetime = MAXULONG;
    Row->OnLinkPrefixLength = 0xFF;
    Row->SkipAsSource = FALSE;
}

static
ULONG
NetiopMaskFromLength(
    _In_ UINT8 Length)
{
    if (Length > 32)
        Length = 32;

    if (Length == 0)
        return 0;

    return RtlUlongByteSwap(MAXULONG << (32 - Length));
}

static
NTSTATUS
NetiopAddressRowInterface(
    _In_ const MIB_UNICASTIPADDRESS_ROW *Row,
    _Out_ PULONG Index,
    _Out_opt_ PULONG CurrentAddress)
{
    PNETIO_IF_SNAPSHOT Interfaces, Interface;
    IPAddrEntry *Addresses;
    ULONG AddressCount, Count, Address;
    NTSTATUS Status;

    if (!Row || ((Row->Address.si_family != AF_INET) && (Row->Address.si_family != AF_INET6)))
        return STATUS_INVALID_PARAMETER;

    if (!Row->InterfaceLuid.Value && !Row->InterfaceIndex)
        return STATUS_INVALID_PARAMETER;

    if (Row->Address.si_family == AF_INET6)
        return STATUS_NOT_SUPPORTED;

    Status = NetiopSnapshot(&Addresses, &AddressCount, &Interfaces, &Count);
    if (!NT_SUCCESS(Status))
        return Status;

    Interface = NetiopFindRowInterface(Interfaces, Count, &Row->InterfaceLuid, Row->InterfaceIndex);
    if (!Interface)
    {
        Status = STATUS_NOT_FOUND;
        goto Quit;
    }

    *Index = Interface->Entry.if_index;

    if (CurrentAddress)
    {
        *CurrentAddress = 0;
        for (Address = 0; Address < AddressCount; Address++)
        {
            if (Addresses[Address].iae_index == *Index)
            {
                *CurrentAddress = Addresses[Address].iae_addr;
                break;
            }
        }
    }

Quit:
    ExFreePoolWithTag(Addresses, TAG_NETIO_MIB);
    ExFreePoolWithTag(Interfaces, TAG_NETIO_MIB);
    return Status;
}

static
NTSTATUS
NetiopAddressIoctl(
    _In_ ULONG Code,
    _In_reads_bytes_(Size) PVOID Input,
    _In_ ULONG Size)
{
    IO_STATUS_BLOCK IoStatus;
    HANDLE Tcp;
    NTSTATUS Status;

    Status = NetiopOpenTcp(&Tcp);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ZwDeviceIoControlFile(Tcp, NULL, NULL, NULL, &IoStatus, Code, Input, Size, Input, Size);
    ZwClose(Tcp);
    return Status;
}

/**
 * @brief Gives an interface an IPv4 address.
 * @remarks The stack keeps one address per interface, a new one replaces it.
 */
_IRQL_requires_max_(PASSIVE_LEVEL)
NETIOAPI_API
CreateUnicastIpAddressEntry(
    _In_ const MIB_UNICASTIPADDRESS_ROW *Row)
{
    NETIO_SET_ADDRESS Request;
    ULONG Index;
    NTSTATUS Status;

    Status = NetiopAddressRowInterface(Row, &Index, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Request.Index = Index;
    Request.Address = Row->Address.Ipv4.sin_addr.s_addr;
    Request.Mask = NetiopMaskFromLength(Row->OnLinkPrefixLength);

    /* The stack answers an address already in use with STATUS_DUPLICATE_OBJECTID */
    return NetiopAddressIoctl(IOCTL_SET_IP_ADDRESS, &Request, sizeof(Request));
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NETIOAPI_API
DeleteUnicastIpAddressEntry(
    _In_ const MIB_UNICASTIPADDRESS_ROW *Row)
{
    ULONG Index, Current;
    USHORT Context;
    NTSTATUS Status;

    Status = NetiopAddressRowInterface(Row, &Index, &Current);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!Current || Current != Row->Address.Ipv4.sin_addr.s_addr)
        return STATUS_NOT_FOUND;

    Context = (USHORT)Index;
    return NetiopAddressIoctl(IOCTL_DELETE_IP_ADDRESS, &Context, sizeof(Context));
}

/* ROUTES *********************************************************************/

VOID
NETIOAPI_API_
InitializeIpForwardEntry(
    _Out_ PMIB_IPFORWARD_ROW2 Row)
{
    RtlZeroMemory(Row, sizeof(*Row));
    Row->SitePrefixLength = 0xFF;
    Row->ValidLifetime = MAXULONG;
    Row->PreferredLifetime = MAXULONG;
    Row->Metric = MAXULONG;
    Row->Protocol = (NL_ROUTE_PROTOCOL)MAXULONG;
    Row->Loopback = 0xFF;
    Row->AutoconfigureAddress = 0xFF;
    Row->Publish = 0xFF;
    Row->Immortal = 0xFF;
}

/**
 * @brief Reads the routes of one IP entity. The stack keeps routes per interface.
 */
static
NTSTATUS
NetiopQueryRoutes(
    _In_ HANDLE Tcp,
    _In_ ULONG Instance,
    _Outptr_result_maybenull_ PNETIO_ROUTE_ENTRY *Routes,
    _Out_ PULONG Count)
{
    PNETIO_ROUTE_ENTRY Buffer;
    ULONG Size = NETIO_ROUTE_LIMIT * sizeof(*Buffer), Returned;
    NTSTATUS Status;

    *Routes = NULL;
    *Count = 0;

    for (;;)
    {
        Buffer = ExAllocatePoolZero(PagedPool, Size, TAG_NETIO_MIB);
        if (!Buffer)
            return STATUS_INSUFFICIENT_RESOURCES;

        Status = NetiopQueryTcp(Tcp, INFO_CLASS_PROTOCOL, IP_MIB_ARPTABLE_ENTRY_ID,
                                CL_NL_ENTITY, Instance, Buffer, Size, &Returned);
        if (!NT_SUCCESS(Status))
        {
            ExFreePoolWithTag(Buffer, TAG_NETIO_MIB);
            return Status;
        }

        /* A short buffer is not an error to the stack, it just copies nothing */
        if (Returned <= Size)
            break;

        ExFreePoolWithTag(Buffer, TAG_NETIO_MIB);
        Size = Returned;
    }

    *Routes = Buffer;
    *Count = Returned / sizeof(*Buffer);
    return STATUS_SUCCESS;
}

/**
 * @brief Lists the IP entities with the interface index each belongs to.
 * @remarks An interface gets its interface and IP entities together, under the same instance.
 */
static
NTSTATUS
NetiopIpEntities(
    _In_ HANDLE Tcp,
    _Out_writes_(NETIO_ADDRESS_LIMIT) PULONG Instances,
    _Out_writes_(NETIO_ADDRESS_LIMIT) PULONG Indexes,
    _Out_ PULONG Count)
{
    NETIO_IF_SNAPSHOT Interface;
    TDIEntityID *Entities;
    ULONG Entity, Other, Total, Returned;
    NTSTATUS Status;

    *Count = 0;

    Entities = ExAllocatePoolWithTag(PagedPool, MAX_TDI_ENTITIES * sizeof(*Entities), TAG_NETIO_MIB);
    if (!Entities)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = NetiopQueryTcp(Tcp, INFO_CLASS_GENERIC, ENTITY_LIST_ID, GENERIC_ENTITY, 0,
                            Entities, MAX_TDI_ENTITIES * sizeof(*Entities), &Returned);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Total = Returned / sizeof(*Entities);
    for (Entity = 0; Entity < Total && *Count < NETIO_ADDRESS_LIMIT; Entity++)
    {
        if (Entities[Entity].tei_entity != CL_NL_ENTITY)
            continue;

        for (Other = 0; Other < Total; Other++)
        {
            if (Entities[Other].tei_entity != IF_ENTITY ||
                Entities[Other].tei_instance != Entities[Entity].tei_instance)
            {
                continue;
            }

            if (NT_SUCCESS(NetiopQueryTcp(Tcp, INFO_CLASS_PROTOCOL, IF_MIB_STATS_ID, IF_ENTITY,
                                          Entities[Other].tei_instance, &Interface,
                                          sizeof(Interface), &Returned)) &&
                Returned >= FIELD_OFFSET(IFEntry, if_descr))
            {
                Instances[*Count] = Entities[Entity].tei_instance;
                Indexes[*Count] = Interface.Entry.if_index;
                (*Count)++;
            }
            break;
        }
    }

Quit:
    ExFreePoolWithTag(Entities, TAG_NETIO_MIB);
    return Status;
}

static
VOID
NetiopFillRouteRow(
    _Out_ PMIB_IPFORWARD_ROW2 Row,
    _In_ PNETIO_ROUTE_ENTRY Route,
    _In_ ULONG Index,
    _In_ ULONG Type)
{
    RtlZeroMemory(Row, sizeof(*Row));
    Row->InterfaceIndex = Index;
    Row->InterfaceLuid = NetiopLuid(Index, Type);
    Row->DestinationPrefix.Prefix.si_family = AF_INET;
    Row->DestinationPrefix.Prefix.Ipv4.sin_family = AF_INET;
    Row->DestinationPrefix.Prefix.Ipv4.sin_addr.s_addr = Route->Dest;
    Row->DestinationPrefix.PrefixLength = NetiopPrefixLength(Route->Mask);
    Row->NextHop.si_family = AF_INET;
    Row->NextHop.Ipv4.sin_family = AF_INET;
    Row->NextHop.Ipv4.sin_addr.s_addr = Route->Gateway;
    Row->ValidLifetime = MAXULONG;
    Row->PreferredLifetime = MAXULONG;
    Row->Metric = Route->Metric1;
    Row->Protocol = RouteProtocolNetMgmt;
    Row->Age = Route->Age;
    Row->Origin = NlroManual;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NETIOAPI_API
GetIpForwardTable2(
    _In_ ADDRESS_FAMILY Family,
    _Outptr_ PMIB_IPFORWARD_TABLE2 *Table)
{
    ULONG Instances[NETIO_ADDRESS_LIMIT], Indexes[NETIO_ADDRESS_LIMIT];
    PNETIO_ROUTE_ENTRY *Routes = NULL;
    PNETIO_IF_SNAPSHOT Interfaces = NULL;
    PULONG RouteCounts = NULL;
    PMIB_IPFORWARD_TABLE2 Result;
    ULONG EntityCount = 0, InterfaceCount = 0, Entity, Route, Total = 0;
    HANDLE Tcp = NULL;
    NTSTATUS Status;

    if (!Table || ((Family != AF_UNSPEC) && (Family != AF_INET) && (Family != AF_INET6)))
        return STATUS_INVALID_PARAMETER;

    *Table = NULL;

    if (NetiopFamilyHasIpv4(Family))
    {
        Status = NetiopOpenTcp(&Tcp);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = NetiopIpEntities(Tcp, Instances, Indexes, &EntityCount);
        if (!NT_SUCCESS(Status))
            goto Quit;

        Routes = ExAllocatePoolZero(PagedPool, max(EntityCount, 1) * sizeof(*Routes), TAG_NETIO_MIB);
        RouteCounts = ExAllocatePoolZero(PagedPool, max(EntityCount, 1) * sizeof(*RouteCounts), TAG_NETIO_MIB);
        if (!Routes || !RouteCounts)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Quit;
        }

        for (Entity = 0; Entity < EntityCount; Entity++)
        {
            if (NT_SUCCESS(NetiopQueryRoutes(Tcp, Instances[Entity], &Routes[Entity], &RouteCounts[Entity])))
                Total += RouteCounts[Entity];
        }

        NetiopSnapshot(NULL, NULL, &Interfaces, &InterfaceCount);
    }

    Result = ExAllocatePoolZero(NonPagedPoolNx,
                                FIELD_OFFSET(MIB_IPFORWARD_TABLE2, Table) +
                                max(Total, 1) * sizeof(MIB_IPFORWARD_ROW2),
                                TAG_NETIO_MIB);
    if (!Result)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quit;
    }

    for (Entity = 0; Entity < EntityCount; Entity++)
    {
        for (Route = 0; Route < RouteCounts[Entity]; Route++)
        {
            NetiopFillRouteRow(&Result->Table[Result->NumEntries++],
                               &Routes[Entity][Route],
                               Indexes[Entity],
                               Interfaces ? NetiopInterfaceType(Interfaces, InterfaceCount, Indexes[Entity]) : 0);
        }
    }

    *Table = Result;
    Status = STATUS_SUCCESS;

Quit:
    if (Routes)
    {
        for (Entity = 0; Entity < EntityCount; Entity++)
        {
            if (Routes[Entity])
                ExFreePoolWithTag(Routes[Entity], TAG_NETIO_MIB);
        }
        ExFreePoolWithTag(Routes, TAG_NETIO_MIB);
    }
    if (RouteCounts)
        ExFreePoolWithTag(RouteCounts, TAG_NETIO_MIB);
    if (Interfaces)
        ExFreePoolWithTag(Interfaces, TAG_NETIO_MIB);
    if (Tcp)
        ZwClose(Tcp);
    return Status;
}

static
NTSTATUS
NetiopChangeRoute(
    _In_ const MIB_IPFORWARD_ROW2 *Row,
    _In_ ULONG Type)
{
    ULONG Instances[NETIO_ADDRESS_LIMIT], Indexes[NETIO_ADDRESS_LIMIT];
    UCHAR Buffer[FIELD_OFFSET(TCP_REQUEST_SET_INFORMATION_EX, Buffer) + sizeof(NETIO_ROUTE_ENTRY)];
    PTCP_REQUEST_SET_INFORMATION_EX Request = (PTCP_REQUEST_SET_INFORMATION_EX)Buffer;
    PNETIO_ROUTE_ENTRY Route = (PNETIO_ROUTE_ENTRY)Request->Buffer;
    PNETIO_IF_SNAPSHOT Interfaces, Interface;
    ULONG InterfaceCount, EntityCount, Entity, Index;
    IO_STATUS_BLOCK IoStatus;
    HANDLE Tcp;
    NTSTATUS Status;

    if (!Row)
        return STATUS_INVALID_PARAMETER;

    if (Row->DestinationPrefix.Prefix.si_family != AF_INET &&
        Row->DestinationPrefix.Prefix.si_family != AF_INET6)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (!Row->InterfaceLuid.Value && !Row->InterfaceIndex)
        return STATUS_INVALID_PARAMETER;

    if (Row->DestinationPrefix.Prefix.si_family == AF_INET6)
        return STATUS_NOT_SUPPORTED;

    if (Row->DestinationPrefix.PrefixLength > 32)
        return STATUS_INVALID_PARAMETER;

    Status = NetiopSnapshot(NULL, NULL, &Interfaces, &InterfaceCount);
    if (!NT_SUCCESS(Status))
        return Status;

    Interface = NetiopFindRowInterface(Interfaces, InterfaceCount, &Row->InterfaceLuid, Row->InterfaceIndex);
    Index = Interface ? Interface->Entry.if_index : 0;
    ExFreePoolWithTag(Interfaces, TAG_NETIO_MIB);

    if (!Interface)
        return STATUS_NOT_FOUND;

    Status = NetiopOpenTcp(&Tcp);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = NetiopIpEntities(Tcp, Instances, Indexes, &EntityCount);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Status = STATUS_NOT_FOUND;
    for (Entity = 0; Entity < EntityCount; Entity++)
    {
        if (Indexes[Entity] == Index)
        {
            Status = STATUS_SUCCESS;
            break;
        }
    }

    if (!NT_SUCCESS(Status))
        goto Quit;

    RtlZeroMemory(Buffer, sizeof(Buffer));
    Request->ID.toi_class = INFO_CLASS_PROTOCOL;
    Request->ID.toi_type = INFO_TYPE_PROVIDER;
    Request->ID.toi_id = IP_MIB_ARPTABLE_ENTRY_ID;
    Request->ID.toi_entity.tei_entity = CL_NL_ENTITY;
    Request->ID.toi_entity.tei_instance = Instances[Entity];
    Request->BufferSize = sizeof(*Route);

    Route->Dest = Row->DestinationPrefix.Prefix.Ipv4.sin_addr.s_addr;
    Route->Mask = NetiopMaskFromLength(Row->DestinationPrefix.PrefixLength);
    Route->Gateway = Row->NextHop.Ipv4.sin_addr.s_addr;
    Route->Index = Index;
    Route->Type = Type;
    Route->Proto = RouteProtocolNetMgmt;

    /* An unspecified metric leaves the choice to the stack */
    Route->Metric1 = (Row->Metric == MAXULONG) ? 0 : Row->Metric;

    Status = ZwDeviceIoControlFile(Tcp, NULL, NULL, NULL, &IoStatus, IOCTL_TCP_SET_INFORMATION_EX,
                                   Buffer, sizeof(Buffer), NULL, 0);
    if (Status == STATUS_INVALID_PARAMETER && Type == NETIO_ROUTE_DELETE)
        Status = STATUS_NOT_FOUND;

Quit:
    ZwClose(Tcp);
    return Status;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NETIOAPI_API
CreateIpForwardEntry2(
    _In_ const MIB_IPFORWARD_ROW2 *Row)
{
    return NetiopChangeRoute(Row, NETIO_ROUTE_ADD);
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NETIOAPI_API
DeleteIpForwardEntry2(
    _In_ const MIB_IPFORWARD_ROW2 *Row)
{
    return NetiopChangeRoute(Row, NETIO_ROUTE_DELETE);
}

/* DNS ************************************************************************/

static
NTSTATUS
NetiopWriteDnsValue(
    _In_ HANDLE Key,
    _In_ PCWSTR Name,
    _In_ ULONG Type,
    _In_opt_ PCWSTR String,
    _In_ ULONG Number)
{
    UNICODE_STRING ValueName;
    PCWSTR Empty = L"";

    RtlInitUnicodeString(&ValueName, Name);

    if (Type == REG_DWORD)
        return ZwSetValueKey(Key, &ValueName, 0, REG_DWORD, &Number, sizeof(Number));

    if (!String)
        String = Empty;

    return ZwSetValueKey(Key, &ValueName, 0, REG_SZ, (PVOID)String,
                         (ULONG)((wcslen(String) + 1) * sizeof(WCHAR)));
}

/**
 * @brief Stores the DNS settings of an interface where the resolver reads them.
 *
 * @param[in] Interface
 * The GUID ConvertInterfaceLuidToGuid hands out for the interface.
 *
 * @return STATUS_INVALID_PARAMETER for a settings version other than 1 or 2.
 */
_IRQL_requires_max_(PASSIVE_LEVEL)
NETIOAPI_API
SetInterfaceDnsSettings(
    _In_ GUID Interface,
    _In_ const DNS_INTERFACE_SETTINGS *Settings)
{
    WCHAR Path[160];
    UNICODE_STRING GuidString, KeyName;
    OBJECT_ATTRIBUTES Attributes;
    ULONG64 Flags;
    HANDLE Key;
    NTSTATUS Status;

    if (!Settings ||
        (Settings->Version != DNS_INTERFACE_SETTINGS_VERSION1 &&
         Settings->Version != DNS_INTERFACE_SETTINGS_VERSION2))
    {
        return STATUS_INVALID_PARAMETER;
    }

    Flags = Settings->Flags;

    Status = RtlStringFromGUID(&Interface, &GuidString);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlInitEmptyUnicodeString(&KeyName, Path, sizeof(Path));
    RtlAppendUnicodeToString(&KeyName, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\");
    RtlAppendUnicodeToString(&KeyName, (Flags & DNS_SETTING_IPV6) ? L"Tcpip6" : L"Tcpip");
    RtlAppendUnicodeToString(&KeyName, L"\\Parameters\\Interfaces\\");
    Status = RtlAppendUnicodeStringToString(&KeyName, &GuidString);
    RtlFreeUnicodeString(&GuidString);
    if (!NT_SUCCESS(Status))
        return Status;

    InitializeObjectAttributes(&Attributes, &KeyName, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);

    Status = ZwCreateKey(&Key, KEY_SET_VALUE, &Attributes, 0, NULL, REG_OPTION_NON_VOLATILE, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Flags & DNS_SETTING_NAMESERVER)
        Status = NetiopWriteDnsValue(Key, L"NameServer", REG_SZ, Settings->NameServer, 0);
    if (NT_SUCCESS(Status) && (Flags & DNS_SETTING_SEARCHLIST))
        Status = NetiopWriteDnsValue(Key, L"SearchList", REG_SZ, Settings->SearchList, 0);
    if (NT_SUCCESS(Status) && (Flags & DNS_SETTING_DOMAIN))
        Status = NetiopWriteDnsValue(Key, L"Domain", REG_SZ, Settings->Domain, 0);
    if (NT_SUCCESS(Status) && (Flags & DNS_SETTING_PROFILE_NAMESERVER))
        Status = NetiopWriteDnsValue(Key, L"ProfileNameServer", REG_SZ, Settings->ProfileNameServer, 0);
    if (NT_SUCCESS(Status) && (Flags & DNS_SETTING_REGISTRATION_ENABLED))
        Status = NetiopWriteDnsValue(Key, L"RegistrationEnabled", REG_DWORD, NULL, Settings->RegistrationEnabled);
    if (NT_SUCCESS(Status) && (Flags & DNS_SETTING_REGISTER_ADAPTER_NAME))
        Status = NetiopWriteDnsValue(Key, L"RegisterAdapterName", REG_DWORD, NULL, Settings->RegisterAdapterName);
    if (NT_SUCCESS(Status) && (Flags & DNS_SETTINGS_ENABLE_LLMNR))
        Status = NetiopWriteDnsValue(Key, L"EnableMulticast", REG_DWORD, NULL, Settings->EnableLLMNR);
    if (NT_SUCCESS(Status) && (Flags & DNS_SETTINGS_QUERY_ADAPTER_NAME))
        Status = NetiopWriteDnsValue(Key, L"QueryAdapterName", REG_DWORD, NULL, Settings->QueryAdapterName);

    ZwClose(Key);
    return Status;
}
