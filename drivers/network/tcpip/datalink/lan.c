/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS TCP/IP protocol driver
 * FILE:        datalink/lan.c
 * PURPOSE:     Local Area Network media routines
 * PROGRAMMERS: Casper S. Hornstrup (chorns@users.sourceforge.net)
 * REVISIONS:
 *   CSH 01/08-2000 Created
 */

#include "precomp.h"

#include <ntifs.h>
#include <receive.h>
#include <wait.h>

#define CCS_ROOT L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet"
#define TCPIP_GUID L"{4D36E972-E325-11CE-BFC1-08002BE10318}"

/* Ethernet types the binding receives, in host order */
#define LAN_FRAME_TYPE_IPV4 0x0800
#define LAN_FRAME_TYPE_ARP  0x0806
#define LAN_FRAME_TYPE_IPV6 0x86DD

typedef struct _LAN_WQ_ITEM {
    LIST_ENTRY ListEntry;
    PNDIS_PACKET Packet;
    PLAN_ADAPTER Adapter;
} LAN_WQ_ITEM, *PLAN_WQ_ITEM;

typedef struct _RECONFIGURE_CONTEXT {
    ULONG State;
    PLAN_ADAPTER Adapter;
} RECONFIGURE_CONTEXT, *PRECONFIGURE_CONTEXT;

/* An OID request NDISCall waits on */
typedef struct _LAN_OID_REQUEST
{
    NDIS_OID_REQUEST Request;
    KEVENT Event;
    NDIS_STATUS Status;
} LAN_OID_REQUEST, *PLAN_OID_REQUEST;

/* What a sent NET_BUFFER_LIST carries back to its completion */
#define LAN_NBL_PACKET(_Nbl) ((_Nbl)->ProtocolReserved[0])

NDIS_HANDLE NdisProtocolHandle = (NDIS_HANDLE)NULL;
BOOLEAN ProtocolRegistered     = FALSE;
LIST_ENTRY AdapterListHead;
KSPIN_LOCK AdapterListLock;

VOID
LanIndicateStatus(
    _In_ PLAN_ADAPTER Adapter,
    _In_ NDIS_STATUS GeneralStatus);

NDIS_STATUS
LANRegisterAdapter(
    _In_ NDIS_HANDLE BindContext,
    _In_ PNDIS_BIND_PARAMETERS BindParameters);

/**
 * @brief
 * Sends an OID request down the binding and waits for it.
 *
 * @param[in] Adapter
 * The adapter.
 *
 * @param[in] Type
 * Query or set.
 *
 * @param[in] OID
 * What to query or set.
 *
 * @param[in,out] Buffer
 * The data.
 *
 * @param[in] Length
 * Size of Buffer.
 *
 * @return
 * The request's status.
 */
NDIS_STATUS
NDISCall(
    _In_ PLAN_ADAPTER Adapter,
    _In_ NDIS_REQUEST_TYPE Type,
    _In_ NDIS_OID OID,
    _Inout_updates_bytes_(Length) PVOID Buffer,
    _In_ UINT Length)
{
    LAN_OID_REQUEST Request;
    NDIS_STATUS NdisStatus;

    if (Adapter->State == LAN_STATE_RESETTING)
        return NDIS_STATUS_NOT_ACCEPTED;

    /* The binding handle is not valid once the close starts */
    if (Adapter->Closing)
        return NDIS_STATUS_CLOSING;

    RtlZeroMemory(&Request, sizeof(Request));
    KeInitializeEvent(&Request.Event, NotificationEvent, FALSE);

    Request.Request.Header.Type = NDIS_OBJECT_TYPE_OID_REQUEST;
    Request.Request.Header.Revision = NDIS_OID_REQUEST_REVISION_1;
    Request.Request.Header.Size = NDIS_SIZEOF_OID_REQUEST_REVISION_1;
    Request.Request.RequestType = Type;
    Request.Request.PortNumber = NDIS_DEFAULT_PORT_NUMBER;

    if (Type == NdisRequestSetInformation)
    {
        Request.Request.DATA.SET_INFORMATION.Oid = OID;
        Request.Request.DATA.SET_INFORMATION.InformationBuffer = Buffer;
        Request.Request.DATA.SET_INFORMATION.InformationBufferLength = Length;
    }
    else
    {
        Request.Request.DATA.QUERY_INFORMATION.Oid = OID;
        Request.Request.DATA.QUERY_INFORMATION.InformationBuffer = Buffer;
        Request.Request.DATA.QUERY_INFORMATION.InformationBufferLength = Length;
    }

    NdisStatus = NdisOidRequest(Adapter->NdisHandle, &Request.Request);

    /* Wait for NDIS to complete the request */
    if (NdisStatus == NDIS_STATUS_PENDING)
    {
        KeWaitForSingleObject(&Request.Event, UserRequest, KernelMode, FALSE, NULL);
        NdisStatus = Request.Status;
    }

    return NdisStatus;
}

/* Used by legacy ProtocolReceive for packet type */
NDIS_STATUS
GetPacketTypeFromHeaderBuffer(PLAN_ADAPTER Adapter,
                              PVOID HeaderBuffer,
                              ULONG HeaderBufferSize,
                              PULONG PacketType)
{
    PETH_HEADER EthHeader = HeaderBuffer;

    if (HeaderBufferSize < Adapter->HeaderSize)
    {
        TI_DbgPrint(DEBUG_DATALINK, ("Runt frame (size %d).\n", HeaderBufferSize));
        return NDIS_STATUS_NOT_ACCEPTED;
    }

    switch (Adapter->Media)
    {
        case NdisMedium802_3:
            /* Ethernet and IEEE 802.3 frames can be distinguished by
               looking at the IEEE 802.3 length field. This field is
               less than or equal to 1500 for a valid IEEE 802.3 frame
               and larger than 1500 is it's a valid EtherType value.
               See RFC 1122, section 2.3.3 for more information */

            *PacketType = EthHeader->EType;
            break;

        default:
            TI_DbgPrint(MIN_TRACE, ("Unsupported media.\n"));

            /* FIXME: Support other medias */
            return NDIS_STATUS_NOT_ACCEPTED;
    }

    TI_DbgPrint(DEBUG_DATALINK, ("EtherType (0x%X).\n", *PacketType));

    return NDIS_STATUS_SUCCESS;
}

/* Used by ProtocolReceivePacket for packet type */
NDIS_STATUS
GetPacketTypeFromNdisPacket(PLAN_ADAPTER Adapter,
                            PNDIS_PACKET NdisPacket,
                            PULONG PacketType)
{
    PVOID HeaderBuffer;
    ULONG BytesCopied;
    NDIS_STATUS Status;

    HeaderBuffer = ExAllocatePoolWithTag(NonPagedPool,
                                         Adapter->HeaderSize,
                                         HEADER_TAG);
    if (!HeaderBuffer)
        return NDIS_STATUS_RESOURCES;

    /* Copy the media header */
    BytesCopied = CopyPacketToBuffer(HeaderBuffer,
                                     NdisPacket,
                                     0,
                                     Adapter->HeaderSize);
    if (BytesCopied != Adapter->HeaderSize)
    {
        /* Runt frame */
        ExFreePoolWithTag(HeaderBuffer, HEADER_TAG);
        TI_DbgPrint(DEBUG_DATALINK, ("Runt frame (size %d).\n", BytesCopied));
        return NDIS_STATUS_NOT_ACCEPTED;
    }

    Status = GetPacketTypeFromHeaderBuffer(Adapter,
                                           HeaderBuffer,
                                           BytesCopied,
                                           PacketType);

    ExFreePoolWithTag(HeaderBuffer, HEADER_TAG);

    return Status;
}


VOID FreeAdapter(
    PLAN_ADAPTER Adapter)
/*
 * FUNCTION: Frees memory for a LAN_ADAPTER structure
 * ARGUMENTS:
 *     Adapter = Pointer to LAN_ADAPTER structure to free
 */
{
    ExFreePoolWithTag(Adapter, LAN_ADAPTER_TAG);
}


NTSTATUS TcpipLanGetDwordOid
( PIP_INTERFACE Interface,
  NDIS_OID Oid,
  PULONG Result ) {
    /* Get maximum frame size */
    if( Interface->Context ) {
        return NDISCall((PLAN_ADAPTER)Interface->Context,
                        NdisRequestQueryInformation,
                        Oid,
                        Result,
                        sizeof(ULONG));
    } else switch( Oid ) { /* Loopback Case */
    case OID_GEN_HARDWARE_STATUS:
        *Result = NdisHardwareStatusReady;
        return STATUS_SUCCESS;
    case OID_GEN_MEDIA_CONNECT_STATUS:
        *Result = NdisMediaStateConnected;
        return STATUS_SUCCESS;
    default:
        return STATUS_INVALID_PARAMETER;
    }
}

/**
 * @brief
 * NDIS finished opening the adapter.
 *
 * @param[in] ProtocolBindingContext
 * The adapter.
 *
 * @param[in] Status
 * How the open went.
 */
VOID
NTAPI
ProtocolOpenAdapterCompleteEx(
    _In_ NDIS_HANDLE ProtocolBindingContext,
    _In_ NDIS_STATUS Status)
{
    PLAN_ADAPTER Adapter = (PLAN_ADAPTER)ProtocolBindingContext;

    TI_DbgPrint(DEBUG_DATALINK, ("Called.\n"));

    Adapter->NdisStatus = Status;
    KeSetEvent(&Adapter->Event, 0, FALSE);
}

/**
 * @brief
 * NDIS finished closing the adapter.
 *
 * @param[in] ProtocolBindingContext
 * The adapter.
 */
VOID
NTAPI
ProtocolCloseAdapterCompleteEx(
    _In_ NDIS_HANDLE ProtocolBindingContext)
{
    PLAN_ADAPTER Adapter = (PLAN_ADAPTER)ProtocolBindingContext;

    TI_DbgPrint(DEBUG_DATALINK, ("Called.\n"));

    Adapter->NdisStatus = NDIS_STATUS_SUCCESS;
    KeSetEvent(&Adapter->Event, 0, FALSE);
}

/**
 * @brief
 * NDIS finished an OID request NDISCall made.
 *
 * @param[in] ProtocolBindingContext
 * The adapter.
 *
 * @param[in] OidRequest
 * The request.
 *
 * @param[in] Status
 * How it went.
 */
VOID
NTAPI
ProtocolOidRequestComplete(
    _In_ NDIS_HANDLE ProtocolBindingContext,
    _In_ PNDIS_OID_REQUEST OidRequest,
    _In_ NDIS_STATUS Status)
{
    PLAN_OID_REQUEST Request = CONTAINING_RECORD(OidRequest, LAN_OID_REQUEST, Request);

    UNREFERENCED_PARAMETER(ProtocolBindingContext);

    TI_DbgPrint(DEBUG_DATALINK, ("Called.\n"));

    Request->Status = Status;
    KeSetEvent(&Request->Event, 0, FALSE);
}

static
VOID
LanSendDone(
    _In_ PLAN_ADAPTER Adapter)
{
    /* A pause waits for the last send to come back */
    if (InterlockedDecrement(&Adapter->OutstandingSends) == 0 && Adapter->Paused)
        KeSetEvent(&Adapter->SendsDone, 0, FALSE);
}

static
VOID
LanFreeSendNetBufferList(
    _In_ PNET_BUFFER_LIST NetBufferList)
{
    /* The header MDL belongs to the pool, the rest of the chain to the IP layer */
    NET_BUFFER_FIRST_MDL(NET_BUFFER_LIST_FIRST_NB(NetBufferList))->Next = NULL;
    NdisFreeNetBufferList(NetBufferList);
}

/**
 * @brief
 * NDIS finished sending NET_BUFFER_LISTs LANTransmit built, and the IP layer
 * gets its packets back.
 *
 * @param[in] ProtocolBindingContext
 * The adapter.
 *
 * @param[in] NetBufferList
 * The completed chain.
 *
 * @param[in] SendCompleteFlags
 * NDIS_SEND_COMPLETE_FLAGS_*.
 */
VOID
NTAPI
ProtocolSendNetBufferListsComplete(
    _In_ NDIS_HANDLE ProtocolBindingContext,
    _In_ PNET_BUFFER_LIST NetBufferList,
    _In_ ULONG SendCompleteFlags)
{
    PLAN_ADAPTER Adapter = (PLAN_ADAPTER)ProtocolBindingContext;
    PNET_BUFFER_LIST Next;
    PNDIS_PACKET Packet;
    NDIS_STATUS Status;

    UNREFERENCED_PARAMETER(SendCompleteFlags);

    for (; NetBufferList != NULL; NetBufferList = Next)
    {
        Next = NET_BUFFER_LIST_NEXT_NBL(NetBufferList);
        NET_BUFFER_LIST_NEXT_NBL(NetBufferList) = NULL;

        Packet = LAN_NBL_PACKET(NetBufferList);
        Status = NET_BUFFER_LIST_STATUS(NetBufferList);

        LanFreeSendNetBufferList(NetBufferList);

        (*PC(Packet)->DLComplete)(PC(Packet)->Context, Packet, Status);

        LanSendDone(Adapter);
    }
}

VOID LanReceiveWorker( PVOID Context ) {
    ULONG PacketType;
    PLAN_WQ_ITEM WorkItem = (PLAN_WQ_ITEM)Context;
    PNDIS_PACKET Packet;
    PLAN_ADAPTER Adapter;
    IP_PACKET IPPacket;
    PIP_INTERFACE Interface;

    TI_DbgPrint(DEBUG_DATALINK, ("Called.\n"));

    Packet = WorkItem->Packet;
    Adapter = WorkItem->Adapter;

    ExFreePoolWithTag(WorkItem, WQ_CONTEXT_TAG);

    Interface = Adapter->Context;

    IPInitializePacket(&IPPacket, 0);

    IPPacket.NdisPacket = Packet;

    /* Determine packet type from media header */
    if (GetPacketTypeFromNdisPacket(Adapter,
                                    IPPacket.NdisPacket,
                                    &PacketType) != NDIS_STATUS_SUCCESS)
    {
        /* Bad packet */
        IPPacket.Free(&IPPacket);
        goto Done;
    }

    /* Data is at the end of the media header */
    IPPacket.Position = Adapter->HeaderSize;

    /* Calculate packet size (excluding media header) */
    NdisQueryPacketLength(IPPacket.NdisPacket, &IPPacket.TotalSize);

    TI_DbgPrint
	(DEBUG_DATALINK,
	 ("Ether Type = %x Total = %d\n",
	  PacketType, IPPacket.TotalSize));

    /* Update interface stats */
    Interface->Stats.InBytes += IPPacket.TotalSize + Adapter->HeaderSize;

    /* NDIS packet is freed in all of these cases */
    switch (PacketType) {
        case ETYPE_IPv4:
        case ETYPE_IPv6:
            TI_DbgPrint(MID_TRACE,("Received IP Packet\n"));
            IPReceive(Adapter->Context, &IPPacket);
            break;
        case ETYPE_ARP:
            TI_DbgPrint(MID_TRACE,("Received ARP Packet\n"));
            ARPReceive(Adapter->Context, &IPPacket);
            break;
        default:
            IPPacket.Free(&IPPacket);
            break;
    }

Done:
    /* An unbind waits for queued frames to be handled */
    if (InterlockedDecrement(&Adapter->OutstandingReceives) == 0 && Adapter->Closing)
        KeSetEvent(&Adapter->ReceivesDone, 0, FALSE);
}

VOID LanSubmitReceiveWork(
    PLAN_ADAPTER Adapter,
    PNDIS_PACKET Packet) {
    PLAN_WQ_ITEM WQItem = ExAllocatePoolWithTag(NonPagedPool, sizeof(LAN_WQ_ITEM),
                                                WQ_CONTEXT_TAG);

    TI_DbgPrint(DEBUG_DATALINK,("called\n"));

    if (!WQItem) {
        FreeNdisPacket(Packet);
        return;
    }

    WQItem->Packet = Packet;
    WQItem->Adapter = Adapter;

    InterlockedIncrement(&Adapter->OutstandingReceives);

    if (!ChewCreate( LanReceiveWorker, WQItem )) {
        InterlockedDecrement(&Adapter->OutstandingReceives);
        ExFreePoolWithTag(WQItem, WQ_CONTEXT_TAG);
        FreeNdisPacket(Packet);
    }
}

/* Copies one received frame into a packet of our own and queues it for the IP layer */
static
VOID
LanReceiveFrame(
    _In_ PLAN_ADAPTER Adapter,
    _In_ PNET_BUFFER NetBuffer)
{
    ULONG Length = NET_BUFFER_DATA_LENGTH(NetBuffer);
    PNDIS_PACKET Packet;
    NDIS_STATUS NdisStatus;
    PCHAR Data;
    PVOID Frame;
    UINT Size;

    if (Length < Adapter->HeaderSize)
    {
        TI_DbgPrint(DEBUG_DATALINK, ("Runt frame received.\n"));
        return;
    }

    NdisStatus = AllocatePacketWithBuffer(&Packet, NULL, Length);
    if (NdisStatus != NDIS_STATUS_SUCCESS)
        return;

    GetDataPtr(Packet, 0, &Data, &Size);

    /* Contiguous data comes back in place, anything else is gathered into Data */
    Frame = NdisGetDataBuffer(NetBuffer, Length, Data, 1, 0);
    if (Frame == NULL)
    {
        FreeNdisPacket(Packet);
        return;
    }

    if (Frame != Data)
        RtlCopyMemory(Data, Frame, Length);

    LanSubmitReceiveWork(Adapter, Packet);
}

/**
 * @brief
 * Frames received on the binding. Each is copied, so the lists go back to
 * NDIS right away unless NDIS kept them under NDIS_RECEIVE_FLAGS_RESOURCES.
 *
 * @param[in] ProtocolBindingContext
 * The adapter.
 *
 * @param[in] NetBufferLists
 * The received chain.
 *
 * @param[in] PortNumber
 * The NDIS port.
 *
 * @param[in] NumberOfNetBufferLists
 * How many lists the chain holds.
 *
 * @param[in] ReceiveFlags
 * NDIS_RECEIVE_FLAGS_*.
 */
VOID
NTAPI
ProtocolReceiveNetBufferLists(
    _In_ NDIS_HANDLE ProtocolBindingContext,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ NDIS_PORT_NUMBER PortNumber,
    _In_ ULONG NumberOfNetBufferLists,
    _In_ ULONG ReceiveFlags)
{
    PLAN_ADAPTER Adapter = (PLAN_ADAPTER)ProtocolBindingContext;
    PNET_BUFFER_LIST NetBufferList;
    PNET_BUFFER NetBuffer;

    UNREFERENCED_PARAMETER(PortNumber);
    UNREFERENCED_PARAMETER(NumberOfNetBufferLists);

    TI_DbgPrint(DEBUG_DATALINK, ("Called.\n"));

    if (Adapter->State == LAN_STATE_STARTED && !Adapter->Paused && !Adapter->Closing)
    {
        for (NetBufferList = NetBufferLists;
             NetBufferList != NULL;
             NetBufferList = NET_BUFFER_LIST_NEXT_NBL(NetBufferList))
        {
            for (NetBuffer = NET_BUFFER_LIST_FIRST_NB(NetBufferList);
                 NetBuffer != NULL;
                 NetBuffer = NET_BUFFER_NEXT_NB(NetBuffer))
            {
                LanReceiveFrame(Adapter, NetBuffer);
            }
        }
    }
    else
    {
        TI_DbgPrint(DEBUG_DATALINK, ("Adapter is stopped.\n"));
    }

    if (!(ReceiveFlags & NDIS_RECEIVE_FLAGS_RESOURCES))
    {
        NdisReturnNetBufferLists(Adapter->NdisHandle,
                                 NetBufferLists,
                                 (ReceiveFlags & NDIS_RECEIVE_FLAGS_DISPATCH_LEVEL) ?
                                 NDIS_RETURN_FLAGS_DISPATCH_LEVEL : 0);
    }
}

BOOLEAN ReadIpConfiguration(PIP_INTERFACE Interface)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE ParameterHandle;
    PKEY_VALUE_PARTIAL_INFORMATION KeyValueInfo;
    ULONG KeyValueInfoLength;
    WCHAR Buffer[150];
    UNICODE_STRING IPAddress = RTL_CONSTANT_STRING(L"IPAddress");
    UNICODE_STRING Netmask = RTL_CONSTANT_STRING(L"SubnetMask");
    UNICODE_STRING Gateway = RTL_CONSTANT_STRING(L"DefaultGateway");
    UNICODE_STRING EnableDhcp = RTL_CONSTANT_STRING(L"EnableDHCP");
    UNICODE_STRING InterfaceMetric = RTL_CONSTANT_STRING(L"InterfaceMetric");
    UNICODE_STRING Prefix = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters\\Interfaces\\");
    UNICODE_STRING TcpipRegistryPath;
    UNICODE_STRING RegistryDataU;
    ANSI_STRING RegistryDataA;
    ULONG Unused;
    NTSTATUS Status;
    IP_ADDRESS DefaultMask, Router;

    AddrInitIPv4(&DefaultMask, 0);

    TcpipRegistryPath.MaximumLength = sizeof(WCHAR) * 150;
    TcpipRegistryPath.Length = 0;
    TcpipRegistryPath.Buffer = Buffer;

    /* Build the registry path */
    RtlAppendUnicodeStringToString(&TcpipRegistryPath, &Prefix);
    RtlAppendUnicodeStringToString(&TcpipRegistryPath, &Interface->Name);

    InitializeObjectAttributes(&ObjectAttributes,
                               &TcpipRegistryPath,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               0,
                               NULL);

    /* Open a handle to the adapter parameters */
    Status = ZwOpenKey(&ParameterHandle, KEY_READ, &ObjectAttributes);

    if (!NT_SUCCESS(Status))
    {
        return FALSE;
    }
    else
    {
        KeyValueInfoLength = FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + 16 * sizeof(WCHAR);
        KeyValueInfo = ExAllocatePoolWithTag(PagedPool,
                                             KeyValueInfoLength,
                                             KEY_VALUE_TAG);
        if (!KeyValueInfo)
        {
            ZwClose(ParameterHandle);
            return FALSE;
        }

        /* Read the InterfaceMetric value */
        Interface->Metric = 0;
        Status = ZwQueryValueKey(ParameterHandle,
                                 &InterfaceMetric,
                                 KeyValuePartialInformation,
                                 KeyValueInfo,
                                 KeyValueInfoLength,
                                 &Unused);
        if (NT_SUCCESS(Status) && KeyValueInfo->DataLength == sizeof(ULONG))
        {
            Interface->Metric = (UINT)*(PULONG)KeyValueInfo->Data;
            if (Interface->Metric > 9999)
                Interface->Metric = 9999;
        }

        /* Read the EnableDHCP entry */
        Status = ZwQueryValueKey(ParameterHandle,
                                 &EnableDhcp,
                                 KeyValuePartialInformation,
                                 KeyValueInfo,
                                 KeyValueInfoLength,
                                 &Unused);
        if (NT_SUCCESS(Status) && KeyValueInfo->DataLength == sizeof(ULONG) && (*(PULONG)KeyValueInfo->Data) == 0)
        {
            RegistryDataU.MaximumLength = KeyValueInfoLength - FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data);
            RegistryDataU.Buffer = (PWCHAR)KeyValueInfo->Data;

            /* Read the IP address */
            Status = ZwQueryValueKey(ParameterHandle,
                                     &IPAddress,
                                     KeyValuePartialInformation,
                                     KeyValueInfo,
                                     KeyValueInfoLength,
                                     &Unused);
            if (NT_SUCCESS(Status))
            {
                RegistryDataU.Length = KeyValueInfo->DataLength;

                Status = RtlUnicodeStringToAnsiString(&RegistryDataA,
                                                      &RegistryDataU,
                                                      TRUE);
                if (NT_SUCCESS(Status))
                {
                    AddrInitIPv4(&Interface->Unicast,
                                 inet_addr(RegistryDataA.Buffer));
                    RtlFreeAnsiString(&RegistryDataA);
                }
            }

            Status = ZwQueryValueKey(ParameterHandle,
                                     &Netmask,
                                     KeyValuePartialInformation,
                                     KeyValueInfo,
                                     KeyValueInfoLength,
                                     &Unused);
            if (NT_SUCCESS(Status))
            {
                RegistryDataU.Length = KeyValueInfo->DataLength;

                Status = RtlUnicodeStringToAnsiString(&RegistryDataA,
                                                      &RegistryDataU,
                                                      TRUE);
                if (NT_SUCCESS(Status))
                {
                    AddrInitIPv4(&Interface->Netmask,
                                 inet_addr(RegistryDataA.Buffer));
                    RtlFreeAnsiString(&RegistryDataA);
                }
            }

            /* We have to wait until both IP address and subnet mask
             * are read to add the interface route, but we must do it
             * before we add the default gateway */
            if (!AddrIsUnspecified(&Interface->Unicast) &&
                !AddrIsUnspecified(&Interface->Netmask))
                IPAddInterfaceRoute(Interface);

            /* Read default gateway info */
            Status = ZwQueryValueKey(ParameterHandle,
                                     &Gateway,
                                     KeyValuePartialInformation,
                                     KeyValueInfo,
                                     KeyValueInfoLength,
                                     &Unused);
            if (NT_SUCCESS(Status))
            {
                RegistryDataU.Length = KeyValueInfo->DataLength;

                Status = RtlUnicodeStringToAnsiString(&RegistryDataA,
                                                      &RegistryDataU,
                                                      TRUE);
                if (NT_SUCCESS(Status))
                {
                    AddrInitIPv4(&Router, inet_addr(RegistryDataA.Buffer));

                    if (!AddrIsUnspecified(&Router))
                        RouterCreateRoute(&DefaultMask, &DefaultMask, &Router, Interface);

                    RtlFreeAnsiString(&RegistryDataA);
                }
            }
        }

        ExFreePoolWithTag(KeyValueInfo, KEY_VALUE_TAG);
        ZwClose(ParameterHandle);
    }

    return TRUE;
}

BOOLEAN ReconfigureAdapter(PRECONFIGURE_CONTEXT Context)
{
    PLAN_ADAPTER Adapter = Context->Adapter;
    PIP_INTERFACE Interface = Adapter->Context;
    NDIS_STATUS NdisStatus;
    IP_ADDRESS DefaultMask;

    /* Initialize the default unspecified address (0.0.0.0) */
    AddrInitIPv4(&DefaultMask, 0);
    if (Context->State == LAN_STATE_STARTED &&
        !Context->Adapter->CompletingReset)
    {
        /* Read the IP configuration */
        ReadIpConfiguration(Interface);

        /* Compute the broadcast address */
        Interface->Broadcast.Type = IP_ADDRESS_V4;
        Interface->Broadcast.Address.IPv4Address = Interface->Unicast.Address.IPv4Address |
                                                  ~Interface->Netmask.Address.IPv4Address;
    }
    else if (!Context->Adapter->CompletingReset)
    {
        /* Clear IP configuration */
        Interface->Unicast = DefaultMask;
        Interface->Netmask = DefaultMask;
        Interface->Broadcast = DefaultMask;

        /* Remove all interface routes */
        RouterRemoveRoutesForInterface(Interface);

        /* Destroy all cached neighbors */
        NBDestroyNeighborsForInterface(Interface);
    }

    Context->Adapter->CompletingReset = FALSE;

    if (Context->State == LAN_STATE_STARTED)
    {
        /* Get maximum link speed */
        NdisStatus = NDISCall(Adapter,
                              NdisRequestQueryInformation,
                              OID_GEN_LINK_SPEED,
                              &Interface->Speed,
                              sizeof(Interface->Speed));

        if (!NT_SUCCESS(NdisStatus))
            Interface->Speed = IP_DEFAULT_LINK_SPEED;

        Adapter->Speed = Interface->Speed * 100L;

        /* Get maximum frame size */
        NdisStatus = NDISCall(Adapter,
                              NdisRequestQueryInformation,
                              OID_GEN_MAXIMUM_FRAME_SIZE,
                              &Adapter->MTU,
                              sizeof(Adapter->MTU));
        if (NdisStatus != NDIS_STATUS_SUCCESS)
            return FALSE;

        Interface->MTU = Adapter->MTU;

        /* Get maximum packet size */
        NdisStatus = NDISCall(Adapter,
                              NdisRequestQueryInformation,
                              OID_GEN_MAXIMUM_TOTAL_SIZE,
                              &Adapter->MaxPacketSize,
                              sizeof(Adapter->MaxPacketSize));
        if (NdisStatus != NDIS_STATUS_SUCCESS)
            return FALSE;
    }

    Adapter->State = Context->State;

    /* Update the IP and link status information cached in TCP */
    TCPUpdateInterfaceIPInformation(Interface);
    TCPUpdateInterfaceLinkStatus(Interface);

    return TRUE;
}

VOID ReconfigureAdapterWorker(PVOID Context)
{
    PRECONFIGURE_CONTEXT ReconfigureContext = Context;

    /* Complete the reconfiguration asynchronously */
    ReconfigureAdapter(ReconfigureContext);

    /* Free the context */
    ExFreePool(ReconfigureContext);
}

VOID
LanIndicateStatus(
    _In_ PLAN_ADAPTER Adapter,
    _In_ NDIS_STATUS GeneralStatus)
/*
 * FUNCTION: Reconfigures the IP layer when the underlying driver has changed state
 * ARGUMENTS:
 *     Adapter          = Pointer to a device context (LAN_ADAPTER)
 *     GeneralStatus    = A general status code
 */
{
    PRECONFIGURE_CONTEXT Context;

    TI_DbgPrint(DEBUG_DATALINK, ("Called.\n"));

    /* Ignore the status indication if we have no context yet. We'll get another later */
    if (!Adapter->Context)
        return;

    Context = ExAllocatePoolWithTag(NonPagedPool, sizeof(RECONFIGURE_CONTEXT), CONTEXT_TAG);
    if (!Context)
        return;

    Context->Adapter = Adapter;

    switch(GeneralStatus)
    {
        case NDIS_STATUS_MEDIA_CONNECT:
            DbgPrint("NDIS_STATUS_MEDIA_CONNECT\n");

            if (Adapter->State == LAN_STATE_STARTED)
            {
                ExFreePoolWithTag(Context, CONTEXT_TAG);
                return;
            }

            Context->State = LAN_STATE_STARTED;
            break;

        case NDIS_STATUS_MEDIA_DISCONNECT:
            DbgPrint("NDIS_STATUS_MEDIA_DISCONNECT\n");

            if (Adapter->State == LAN_STATE_STOPPED)
            {
                ExFreePoolWithTag(Context, CONTEXT_TAG);
                return;
            }

            Context->State = LAN_STATE_STOPPED;
            break;

        case NDIS_STATUS_RESET_START:
            Adapter->OldState = Adapter->State;
            Adapter->State = LAN_STATE_RESETTING;
            /* Nothing else to do here */
            ExFreePoolWithTag(Context, CONTEXT_TAG);
            return;

        case NDIS_STATUS_RESET_END:
            Adapter->CompletingReset = TRUE;
            Context->State = Adapter->OldState;
            break;

        default:
            DbgPrint("Unhandled status: %x", GeneralStatus);
            ExFreePoolWithTag(Context, CONTEXT_TAG);
            return;
    }

    /* Queue the work item */
    if (!ChewCreate(ReconfigureAdapterWorker, Context))
        ExFreePoolWithTag(Context, CONTEXT_TAG);
}

/**
 * @brief
 * A status indication on the binding. The link state becomes the media
 * connect and disconnect the IP layer reconfigures on.
 *
 * @param[in] ProtocolBindingContext
 * The adapter.
 *
 * @param[in] StatusIndication
 * The status.
 */
VOID
NTAPI
ProtocolStatusEx(
    _In_ NDIS_HANDLE ProtocolBindingContext,
    _In_ PNDIS_STATUS_INDICATION StatusIndication)
{
    PLAN_ADAPTER Adapter = (PLAN_ADAPTER)ProtocolBindingContext;
    PNDIS_LINK_STATE LinkState;
    BOOLEAN Connected;

    switch (StatusIndication->StatusCode)
    {
        case NDIS_STATUS_LINK_STATE:
            if (StatusIndication->StatusBuffer == NULL ||
                StatusIndication->StatusBufferSize < NDIS_SIZEOF_LINK_STATE_REVISION_1)
            {
                return;
            }

            LinkState = (PNDIS_LINK_STATE)StatusIndication->StatusBuffer;
            if (LinkState->MediaConnectState == MediaConnectStateUnknown)
                return;

            /* Only a change reaches the IP layer */
            Connected = (LinkState->MediaConnectState == MediaConnectStateConnected);
            if (Connected == Adapter->LinkConnected)
                return;

            Adapter->LinkConnected = Connected;
            LanIndicateStatus(Adapter, Connected ? NDIS_STATUS_MEDIA_CONNECT : NDIS_STATUS_MEDIA_DISCONNECT);
            break;

        case NDIS_STATUS_RESET_START:
        case NDIS_STATUS_RESET_END:
            LanIndicateStatus(Adapter, StatusIndication->StatusCode);
            break;

        default:
            TI_DbgPrint(DEBUG_DATALINK, ("Unhandled status: %x\n", StatusIndication->StatusCode));
            break;
    }
}

/* Stops new sends and waits for the ones already out */
static
VOID
LanPause(
    _In_ PLAN_ADAPTER Adapter)
{
    KeClearEvent(&Adapter->SendsDone);
    InterlockedExchange(&Adapter->Paused, TRUE);

    if (InterlockedCompareExchange(&Adapter->OutstandingSends, 0, 0) != 0)
        KeWaitForSingleObject(&Adapter->SendsDone, Executive, KernelMode, FALSE, NULL);
}

/**
 * @brief
 * A PnP or power event, for the binding or, without a context, for all of
 * them. The binding pauses and restarts here.
 *
 * @param[in] ProtocolBindingContext
 * The adapter, or NULL.
 *
 * @param[in] NetPnPEventNotification
 * The event.
 *
 * @return
 * NDIS_STATUS_SUCCESS.
 */
NDIS_STATUS
NTAPI
ProtocolNetPnPEvent(
    _In_ NDIS_HANDLE ProtocolBindingContext,
    _In_ PNET_PNP_EVENT_NOTIFICATION NetPnPEventNotification)
{
    PLAN_ADAPTER Adapter = (PLAN_ADAPTER)ProtocolBindingContext;
    PNET_PNP_EVENT PnPEvent = &NetPnPEventNotification->NetPnPEvent;

    switch(PnPEvent->NetEvent)
    {
      case NetEventPause:
         if (Adapter)
             LanPause(Adapter);
         return NDIS_STATUS_SUCCESS;

      case NetEventRestart:
         if (Adapter)
             InterlockedExchange(&Adapter->Paused, FALSE);
         return NDIS_STATUS_SUCCESS;

      case NetEventBindsComplete:
         return NDIS_STATUS_SUCCESS;

      case NetEventSetPower:
         DbgPrint("Device transitioned to power state %ld\n", PnPEvent->Buffer);
         return NDIS_STATUS_SUCCESS;

      case NetEventQueryPower:
         DbgPrint("Device wants to go into power state %ld\n", PnPEvent->Buffer);
         return NDIS_STATUS_SUCCESS;

      case NetEventQueryRemoveDevice:
         DbgPrint("Device is about to be removed\n");
         return NDIS_STATUS_SUCCESS;

      case NetEventCancelRemoveDevice:
         DbgPrint("Device removal cancelled\n");
         return NDIS_STATUS_SUCCESS;

      default:
         DbgPrint("Unhandled event type: %ld\n", PnPEvent->NetEvent);
         return NDIS_STATUS_SUCCESS;
    }
}

/**
 * @brief
 * NDIS offers an adapter to bind to, during NdisRegisterProtocolDriver and
 * whenever a new adapter comes online.
 *
 * @param[in] ProtocolDriverContext
 * Unused.
 *
 * @param[in] BindContext
 * For NdisOpenAdapterEx.
 *
 * @param[in] BindParameters
 * The adapter.
 *
 * @return
 * Status of the bind.
 */
NDIS_STATUS
NTAPI
ProtocolBindAdapterEx(
    _In_ NDIS_HANDLE ProtocolDriverContext,
    _In_ NDIS_HANDLE BindContext,
    _In_ PNDIS_BIND_PARAMETERS BindParameters)
{
    UNREFERENCED_PARAMETER(ProtocolDriverContext);

    TI_DbgPrint(DEBUG_DATALINK, ("Called for %wZ\n", BindParameters->AdapterName));
    return LANRegisterAdapter(BindContext, BindParameters);
}

/**
 * @brief
 * Transmits a packet from the IP layer. The packet's own buffers go out
 * behind a media header, and the packet completes back to the IP layer once
 * NDIS is done with it.
 *
 * @param[in] Context
 * The adapter.
 *
 * @param[in] NdisPacket
 * The packet to send.
 *
 * @param[in] Offset
 * Offset in the packet where the data starts.
 *
 * @param[in] LinkAddress
 * The destination link address, or NULL for broadcast.
 *
 * @param[in] Type
 * LAN_PROTO_*.
 */
VOID
LANTransmit(
    _In_ PVOID Context,
    _In_ PNDIS_PACKET NdisPacket,
    _In_ UINT Offset,
    _In_opt_ PVOID LinkAddress,
    _In_ USHORT Type)
{
    PLAN_ADAPTER Adapter = (PLAN_ADAPTER)Context;
    PIP_INTERFACE Interface = Adapter->Context;
    PNET_BUFFER_LIST NetBufferList;
    PNET_BUFFER NetBuffer;
    PNDIS_BUFFER FirstBuffer;
    PETH_HEADER EHeader;
    PMDL HeaderMdl;
    UINT PacketLength;
    USHORT EType;

    UNREFERENCED_PARAMETER(Offset);

    TI_DbgPrint(DEBUG_DATALINK,
		("Called( NdisPacket %x, Offset %d, Adapter %x )\n",
		 NdisPacket, Offset, Adapter));

    if (Adapter->State != LAN_STATE_STARTED || Adapter->Closing)
    {
        (*PC(NdisPacket)->DLComplete)(PC(NdisPacket)->Context, NdisPacket, NDIS_STATUS_NOT_ACCEPTED);
        return;
    }

    switch (Type)
    {
        case LAN_PROTO_IPv4:
            EType = ETYPE_IPv4;
            break;
        case LAN_PROTO_ARP:
            EType = ETYPE_ARP;
            break;
        case LAN_PROTO_IPv6:
            EType = ETYPE_IPv6;
            break;
        default:
            ASSERT(FALSE);
            (*PC(NdisPacket)->DLComplete)(PC(NdisPacket)->Context, NdisPacket, NDIS_STATUS_INVALID_PACKET);
            return;
    }

    NdisQueryPacket(NdisPacket, NULL, NULL, &FirstBuffer, &PacketLength);

    /* The pool hands each list out with room for the media header */
    NetBufferList = NdisAllocateNetBufferList(Adapter->NblPool, 0, 0);
    if (NetBufferList == NULL)
    {
        (*PC(NdisPacket)->DLComplete)(PC(NdisPacket)->Context, NdisPacket, NDIS_STATUS_RESOURCES);
        return;
    }

    NetBuffer = NET_BUFFER_LIST_FIRST_NB(NetBufferList);
    HeaderMdl = NET_BUFFER_FIRST_MDL(NetBuffer);
    EHeader = MmGetSystemAddressForMdlSafe(HeaderMdl, NormalPagePriority);

    if (LinkAddress) {
        /* Unicast address */
        RtlCopyMemory(EHeader->DstAddr, LinkAddress, IEEE_802_ADDR_LENGTH);
    } else {
        /* Broadcast address */
        RtlFillMemory(EHeader->DstAddr, IEEE_802_ADDR_LENGTH, 0xFF);
    }

    RtlCopyMemory(EHeader->SrcAddr, Adapter->HWAddress, IEEE_802_ADDR_LENGTH);
    EHeader->EType = EType;

    TI_DbgPrint(MID_TRACE, ("LinkAddress: %x\n", LinkAddress));

    /* The IP layer's buffers follow the header */
    HeaderMdl->Next = FirstBuffer;
    NET_BUFFER_DATA_LENGTH(NetBuffer) = Adapter->HeaderSize + PacketLength;
    LAN_NBL_PACKET(NetBufferList) = NdisPacket;

    /* A pause in progress waits on this send, or it never starts */
    InterlockedIncrement(&Adapter->OutstandingSends);
    if (Adapter->Paused)
    {
        LanFreeSendNetBufferList(NetBufferList);
        LanSendDone(Adapter);
        (*PC(NdisPacket)->DLComplete)(PC(NdisPacket)->Context, NdisPacket, NDIS_STATUS_PAUSED);
        return;
    }

    /* Update interface stats */
    Interface->Stats.OutBytes += Adapter->HeaderSize + PacketLength;

    NdisSendNetBufferLists(Adapter->NdisHandle,
                           NetBufferList,
                           NDIS_DEFAULT_PORT_NUMBER,
                           (KeGetCurrentIrql() == DISPATCH_LEVEL) ? NDIS_SEND_FLAGS_DISPATCH_LEVEL : 0);
}

static NTSTATUS
OpenRegistryKey( PNDIS_STRING RegistryPath, PHANDLE RegHandle ) {
    OBJECT_ATTRIBUTES Attributes;
    NTSTATUS Status;

    InitializeObjectAttributes(&Attributes, RegistryPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, 0, 0);
    Status = ZwOpenKey(RegHandle, KEY_ALL_ACCESS, &Attributes);
    return Status;
}

static NTSTATUS ReadStringFromRegistry( HANDLE RegHandle,
					PWCHAR RegistryValue,
					PUNICODE_STRING String ) {
    UNICODE_STRING ValueName;
    UNICODE_STRING UnicodeString;
    NTSTATUS Status;
    ULONG ResultLength;
    UCHAR buf[1024];
    PKEY_VALUE_PARTIAL_INFORMATION Information = (PKEY_VALUE_PARTIAL_INFORMATION)buf;

    RtlInitUnicodeString(&ValueName, RegistryValue);
    Status =
	ZwQueryValueKey(RegHandle,
			&ValueName,
			KeyValuePartialInformation,
			Information,
			sizeof(buf),
			&ResultLength);

    if (!NT_SUCCESS(Status))
	return Status;
    /* IP address is stored as a REG_MULTI_SZ - we only pay attention to the first one though */
    TI_DbgPrint(MIN_TRACE, ("Information DataLength: 0x%x\n", Information->DataLength));

    UnicodeString.Buffer = (PWCHAR)&Information->Data;
    UnicodeString.Length = Information->DataLength - sizeof(WCHAR);
    UnicodeString.MaximumLength = Information->DataLength;

    String->Buffer =
	(PWCHAR)ExAllocatePoolWithTag( NonPagedPool,
				UnicodeString.MaximumLength + sizeof(WCHAR), REG_STR_TAG );

    if( !String->Buffer ) return STATUS_NO_MEMORY;

    String->MaximumLength = UnicodeString.MaximumLength;
    RtlCopyUnicodeString( String, &UnicodeString );

    return STATUS_SUCCESS;
}

/*
 * Utility to copy and append two unicode strings.
 *
 * IN OUT PUNICODE_STRING ResultFirst -> First string and result
 * IN     PUNICODE_STRING Second      -> Second string to append
 * IN     BOOL            Deallocate  -> TRUE: Deallocate First string before
 *                                       overwriting.
 *
 * Returns NTSTATUS.
 */

NTSTATUS NTAPI AppendUnicodeString(PUNICODE_STRING ResultFirst,
				   PUNICODE_STRING Second,
				   BOOLEAN Deallocate) {
    NTSTATUS Status;
    UNICODE_STRING Ustr = *ResultFirst;
    PWSTR new_string = ExAllocatePoolWithTag
        (PagedPool,
         (ResultFirst->Length + Second->Length + sizeof(WCHAR)), TEMP_STRING_TAG);
    if( !new_string ) {
	return STATUS_NO_MEMORY;
    }
    memcpy( new_string, ResultFirst->Buffer, ResultFirst->Length );
    memcpy( new_string + ResultFirst->Length / sizeof(WCHAR),
	    Second->Buffer, Second->Length );
    if( Deallocate ) RtlFreeUnicodeString(ResultFirst);
    ResultFirst->Length = Ustr.Length + Second->Length;
    ResultFirst->MaximumLength = ResultFirst->Length;
    new_string[ResultFirst->Length / sizeof(WCHAR)] = 0;
    Status = RtlCreateUnicodeString(ResultFirst,new_string) ?
	STATUS_SUCCESS : STATUS_NO_MEMORY;
    ExFreePoolWithTag(new_string, TEMP_STRING_TAG);
    return Status;
}

static NTSTATUS CheckForDeviceDesc( PUNICODE_STRING EnumKeyName,
                                    PUNICODE_STRING TargetKeyName,
                                    PUNICODE_STRING Name,
                                    PUNICODE_STRING DeviceDesc ) {
    UNICODE_STRING RootDevice = { 0, 0, NULL }, LinkageKeyName = { 0, 0, NULL };
    UNICODE_STRING DescKeyName = { 0, 0, NULL }, Linkage = { 0, 0, NULL };
    UNICODE_STRING BackSlash = { 0, 0, NULL };
    HANDLE DescKey = NULL, LinkageKey = NULL;
    NTSTATUS Status;

    TI_DbgPrint(DEBUG_DATALINK,("EnumKeyName %wZ\n", EnumKeyName));

    RtlInitUnicodeString(&BackSlash, L"\\");
    RtlInitUnicodeString(&Linkage, L"\\Linkage");

    RtlInitUnicodeString(&DescKeyName, L"");
    AppendUnicodeString( &DescKeyName, EnumKeyName, FALSE );
    AppendUnicodeString( &DescKeyName, &BackSlash, TRUE );
    AppendUnicodeString( &DescKeyName, TargetKeyName, TRUE );

    RtlInitUnicodeString(&LinkageKeyName, L"");
    AppendUnicodeString( &LinkageKeyName, &DescKeyName, FALSE );
    AppendUnicodeString( &LinkageKeyName, &Linkage, TRUE );

    Status = OpenRegistryKey( &LinkageKeyName, &LinkageKey );
    if( !NT_SUCCESS(Status) ) goto cleanup;

    Status = ReadStringFromRegistry( LinkageKey, L"RootDevice", &RootDevice );
    if( !NT_SUCCESS(Status) ) goto cleanup;

    if( RtlCompareUnicodeString( &RootDevice, Name, TRUE ) == 0 ) {
        Status = OpenRegistryKey( &DescKeyName, &DescKey );
        if( !NT_SUCCESS(Status) ) goto cleanup;

        Status = ReadStringFromRegistry( DescKey, L"DriverDesc", DeviceDesc );
        if( !NT_SUCCESS(Status) ) goto cleanup;

        TI_DbgPrint(DEBUG_DATALINK,("ADAPTER DESC: %wZ\n", DeviceDesc));
    } else Status = STATUS_UNSUCCESSFUL;

cleanup:
    RtlFreeUnicodeString( &RootDevice );
    RtlFreeUnicodeString( &LinkageKeyName );
    RtlFreeUnicodeString( &DescKeyName );
    if( LinkageKey ) ZwClose( LinkageKey );
    if( DescKey ) ZwClose( DescKey );

    TI_DbgPrint(DEBUG_DATALINK,("Returning %x\n", Status));

    return Status;
}

static NTSTATUS FindDeviceDescForAdapter( PUNICODE_STRING Name,
                                          PUNICODE_STRING DeviceDesc ) {
    UNICODE_STRING EnumKeyName, TargetKeyName;
    HANDLE EnumKey;
    NTSTATUS Status;
    ULONG i;
    KEY_BASIC_INFORMATION *Kbio =
        ExAllocatePoolWithTag(NonPagedPool, sizeof(KEY_BASIC_INFORMATION), KBIO_TAG);
    ULONG KbioLength = sizeof(KEY_BASIC_INFORMATION), ResultLength;

    RtlInitUnicodeString( DeviceDesc, NULL );

    if( !Kbio ) return STATUS_INSUFFICIENT_RESOURCES;

    RtlInitUnicodeString
        (&EnumKeyName, CCS_ROOT L"\\Control\\Class\\" TCPIP_GUID);

    Status = OpenRegistryKey( &EnumKeyName, &EnumKey );

    if( !NT_SUCCESS(Status) ) {
        TI_DbgPrint(DEBUG_DATALINK,("Couldn't open Enum key %wZ: %x\n",
                                    &EnumKeyName, Status));
        ExFreePoolWithTag( Kbio, KBIO_TAG );
        return Status;
    }

    for( i = 0; NT_SUCCESS(Status); i++ ) {
        Status = ZwEnumerateKey( EnumKey, i, KeyBasicInformation,
                                 Kbio, KbioLength, &ResultLength );

        if( Status == STATUS_BUFFER_TOO_SMALL || Status == STATUS_BUFFER_OVERFLOW ) {
            ExFreePoolWithTag( Kbio, KBIO_TAG );
            KbioLength = ResultLength;
            Kbio = ExAllocatePoolWithTag( NonPagedPool, KbioLength, KBIO_TAG );
            if( !Kbio ) {
                TI_DbgPrint(DEBUG_DATALINK,("Failed to allocate memory\n"));
                ZwClose( EnumKey );
                return STATUS_NO_MEMORY;
            }

            Status = ZwEnumerateKey( EnumKey, i, KeyBasicInformation,
                                     Kbio, KbioLength, &ResultLength );

            if( !NT_SUCCESS(Status) ) {
                TI_DbgPrint(DEBUG_DATALINK,("Couldn't enum key child %d\n", i));
                ZwClose( EnumKey );
                ExFreePoolWithTag( Kbio, KBIO_TAG );
                return Status;
            }
        }

        if( NT_SUCCESS(Status) ) {
            TargetKeyName.Length = TargetKeyName.MaximumLength =
                Kbio->NameLength;
            TargetKeyName.Buffer = Kbio->Name;

            Status = CheckForDeviceDesc
                ( &EnumKeyName, &TargetKeyName, Name, DeviceDesc );
            if( NT_SUCCESS(Status) ) {
                ZwClose( EnumKey );
                ExFreePoolWithTag( Kbio, KBIO_TAG );
                return Status;
            } else Status = STATUS_SUCCESS;
        }
    }

    ZwClose( EnumKey );
    ExFreePoolWithTag( Kbio, KBIO_TAG );
    return STATUS_UNSUCCESSFUL;
}

/**
 * @brief
 * The interface name is the adapter's name without its \Device\ prefix.
 *
 * @param[in] AdapterName
 * The name the binding was offered under.
 *
 * @param[out] OutName
 * A new string holding the interface name.
 */
VOID
GetName(
    _In_ PUNICODE_STRING AdapterName,
    _Out_ PUNICODE_STRING OutName)
{
    UNICODE_STRING Prefix = RTL_CONSTANT_STRING(L"\\Device\\");
    UNICODE_STRING Name = *AdapterName;

    if (RtlPrefixUnicodeString(&Prefix, &Name, TRUE))
    {
        Name.Buffer += Prefix.Length / sizeof(WCHAR);
        Name.Length -= Prefix.Length;
        Name.MaximumLength -= Prefix.Length;
    }

    RtlInitUnicodeString( OutName, L"" );
    AppendUnicodeString( OutName, &Name, FALSE );
}

BOOLEAN BindAdapter(
    PLAN_ADAPTER Adapter,
    PNDIS_STRING AdapterName)
/*
 * FUNCTION: Binds a LAN adapter to IP layer
 * ARGUMENTS:
 *     Adapter = Pointer to LAN_ADAPTER structure
 * NOTES:
 *    We set the lookahead buffer size, set the packet filter and
 *    bind the adapter to IP layer
 */
{
    PIP_INTERFACE IF;
    NDIS_STATUS NdisStatus;
    LLIP_BIND_INFO BindInfo;
    ULONG Lookahead = LOOKAHEAD_SIZE;
    NTSTATUS Status;
    NDIS_MEDIA_STATE MediaState;

    TI_DbgPrint(DEBUG_DATALINK, ("Called.\n"));

    Adapter->State = LAN_STATE_OPENING;

    NdisStatus = NDISCall(Adapter,
                          NdisRequestSetInformation,
                          OID_GEN_CURRENT_LOOKAHEAD,
                          &Lookahead,
                          sizeof(ULONG));
    if (NdisStatus != NDIS_STATUS_SUCCESS) {
        TI_DbgPrint(DEBUG_DATALINK, ("Could not set lookahead buffer size (0x%X).\n", NdisStatus));
        return FALSE;
    }

    /* Bind the adapter to IP layer */
    BindInfo.Context       = Adapter;
    BindInfo.HeaderSize    = Adapter->HeaderSize;
    BindInfo.MinFrameSize  = Adapter->MinFrameSize;
    BindInfo.Address       = (PUCHAR)&Adapter->HWAddress;
    BindInfo.AddressLength = Adapter->HWAddressLength;
    BindInfo.Transmit      = LANTransmit;

    IF = IPCreateInterface(&BindInfo);

    if (!IF) {
        TI_DbgPrint(MIN_TRACE, ("Insufficient resources.\n"));
        return FALSE;
    }

    /*
     * Query per-adapter configuration from the registry
     * In case anyone is curious:  there *is* an Ndis configuration api
     * for this sort of thing, but it doesn't really support things like
     * REG_MULTI_SZ very well, and there is a note in the DDK that says that
     * protocol drivers developed for win2k and above just use the native
     * services (ZwOpenKey, etc).
     */

    GetName( AdapterName, &IF->Name );

    Status = FindDeviceDescForAdapter( &IF->Name, &IF->Description );
    if (!NT_SUCCESS(Status)) {
        TI_DbgPrint(MIN_TRACE, ("Failed to get device description.\n"));
        IPDestroyInterface(IF);
        return FALSE;
    }

    TI_DbgPrint(DEBUG_DATALINK,("Adapter Description: %wZ\n",
                &IF->Description));

    /* Register interface with IP layer */
    IPRegisterInterface(IF);

    /* Store adapter context */
    Adapter->Context = IF;

    /* Get the media state */
    NdisStatus = NDISCall(Adapter,
                          NdisRequestQueryInformation,
                          OID_GEN_MEDIA_CONNECT_STATUS,
                          &MediaState,
                          sizeof(MediaState));
    if (NdisStatus != NDIS_STATUS_SUCCESS) {
        TI_DbgPrint(DEBUG_DATALINK, ("Could not query media status (0x%X).\n", NdisStatus));
        IPUnregisterInterface(IF);
        IPDestroyInterface(IF);
        return FALSE;
    }

    /* Indicate the current media state */
    Adapter->LinkConnected = (MediaState == NdisMediaStateConnected);
    LanIndicateStatus(Adapter,
                      Adapter->LinkConnected ? NDIS_STATUS_MEDIA_CONNECT : NDIS_STATUS_MEDIA_DISCONNECT);

    /* Set packet filter so we can send and receive packets */
    NdisStatus = NDISCall(Adapter,
                          NdisRequestSetInformation,
                          OID_GEN_CURRENT_PACKET_FILTER,
                          &Adapter->PacketFilter,
                          sizeof(UINT));

    if (NdisStatus != NDIS_STATUS_SUCCESS) {
        TI_DbgPrint(DEBUG_DATALINK, ("Could not set packet filter (0x%X).\n", NdisStatus));
        IPUnregisterInterface(IF);
        IPDestroyInterface(IF);
        return FALSE;
    }

    return TRUE;
}


VOID UnbindAdapter(
    PLAN_ADAPTER Adapter)
/*
 * FUNCTION: Unbinds a LAN adapter from IP layer
 * ARGUMENTS:
 *     Adapter = Pointer to LAN_ADAPTER structure
 */
{
    TI_DbgPrint(DEBUG_DATALINK, ("Called.\n"));

    if (Adapter->State == LAN_STATE_STARTED) {
        PIP_INTERFACE IF = Adapter->Context;

        IPUnregisterInterface(IF);

        IPDestroyInterface(IF);
    }
}

/* Closes the binding and waits for NDIS to finish with it */
static
NDIS_STATUS
LanCloseBinding(
    _In_ PLAN_ADAPTER Adapter)
{
    NDIS_STATUS NdisStatus;

    NdisStatus = NdisCloseAdapterEx(Adapter->NdisHandle);
    if (NdisStatus == NDIS_STATUS_PENDING)
    {
        TcpipWaitForSingleObject(&Adapter->Event,
                                 UserRequest,
                                 KernelMode,
                                 FALSE,
                                 NULL);
        NdisStatus = Adapter->NdisStatus;
    }

    return NdisStatus;
}

static
VOID
LanFreeBinding(
    _In_ PLAN_ADAPTER Adapter)
{
    if (Adapter->NblPool != NULL)
        NdisFreeNetBufferListPool(Adapter->NblPool);

    FreeAdapter(Adapter);
}

/**
 * @brief
 * Opens an adapter NDIS offered and registers it with the IP layer.
 *
 * @param[in] BindContext
 * The context ProtocolBindAdapterEx was given.
 *
 * @param[in] BindParameters
 * The adapter.
 *
 * @return
 * Status of operation.
 */
NDIS_STATUS
LANRegisterAdapter(
    _In_ NDIS_HANDLE BindContext,
    _In_ PNDIS_BIND_PARAMETERS BindParameters)
{
    PLAN_ADAPTER IF;
    NDIS_STATUS NdisStatus;
    UINT MediaIndex;
    NDIS_MEDIUM MediaArray[MAX_MEDIA];
    NET_FRAME_TYPE FrameTypes[3];
    NDIS_OPEN_PARAMETERS OpenParameters;
    NET_BUFFER_LIST_POOL_PARAMETERS PoolParameters;
    UINT AddressOID;

    TI_DbgPrint(DEBUG_DATALINK, ("Called.\n"));

    IF = ExAllocatePoolWithTag(NonPagedPool, sizeof(LAN_ADAPTER), LAN_ADAPTER_TAG);
    if (!IF) {
        TI_DbgPrint(MIN_TRACE, ("Insufficient resources.\n"));
        return NDIS_STATUS_RESOURCES;
    }

    RtlZeroMemory(IF, sizeof(LAN_ADAPTER));

    /* Put adapter in stopped state, the binding starts out paused */
    IF->State = LAN_STATE_STOPPED;
    IF->Paused = TRUE;

    /* Initialize protecting spin lock */
    KeInitializeSpinLock(&IF->Lock);

    KeInitializeEvent(&IF->Event, SynchronizationEvent, FALSE);
    KeInitializeEvent(&IF->SendsDone, NotificationEvent, TRUE);
    KeInitializeEvent(&IF->ReceivesDone, NotificationEvent, FALSE);

    /* Initialize array with media IDs we support */
    MediaArray[MEDIA_ETH] = NdisMedium802_3;

    FrameTypes[0] = LAN_FRAME_TYPE_IPV4;
    FrameTypes[1] = LAN_FRAME_TYPE_ARP;
    FrameTypes[2] = LAN_FRAME_TYPE_IPV6;

    RtlZeroMemory(&OpenParameters, sizeof(OpenParameters));
    OpenParameters.Header.Type = NDIS_OBJECT_TYPE_OPEN_PARAMETERS;
    OpenParameters.Header.Revision = NDIS_OPEN_PARAMETERS_REVISION_1;
    OpenParameters.Header.Size = NDIS_SIZEOF_OPEN_PARAMETERS_REVISION_1;
    OpenParameters.AdapterName = BindParameters->AdapterName;
    OpenParameters.MediumArray = MediaArray;
    OpenParameters.MediumArraySize = MAX_MEDIA;
    OpenParameters.SelectedMediumIndex = &MediaIndex;
    OpenParameters.FrameTypeArray = FrameTypes;
    OpenParameters.FrameTypeArraySize = RTL_NUMBER_OF(FrameTypes);

    TI_DbgPrint(DEBUG_DATALINK,("opening adapter %wZ\n", BindParameters->AdapterName));
    /* Open the adapter. */
    NdisStatus = NdisOpenAdapterEx(NdisProtocolHandle,
                                   IF,
                                   &OpenParameters,
                                   BindContext,
                                   &IF->NdisHandle);

    /* Wait until the adapter is opened */
    if (NdisStatus == NDIS_STATUS_PENDING) {
        KeWaitForSingleObject(&IF->Event, UserRequest, KernelMode, FALSE, NULL);
        NdisStatus = IF->NdisStatus;
    }

    if (NdisStatus != NDIS_STATUS_SUCCESS) {
	TI_DbgPrint(DEBUG_DATALINK,("denying adapter %wZ\n", BindParameters->AdapterName));
	ExFreePoolWithTag(IF, LAN_ADAPTER_TAG);
        return NdisStatus;
    }

    IF->Media = MediaArray[MediaIndex];

    /* Fill LAN_ADAPTER structure with some adapter specific information */
    switch (IF->Media) {
    case NdisMedium802_3:
        IF->HWAddressLength = IEEE_802_ADDR_LENGTH;
        IF->BCastMask       = BCAST_ETH_MASK;
        IF->BCastCheck      = BCAST_ETH_CHECK;
        IF->BCastOffset     = BCAST_ETH_OFFSET;
        IF->HeaderSize      = sizeof(ETH_HEADER);
        IF->MinFrameSize    = 60;
        AddressOID          = OID_802_3_CURRENT_ADDRESS;
        IF->PacketFilter    =
            NDIS_PACKET_TYPE_BROADCAST |
            NDIS_PACKET_TYPE_DIRECTED  |
            NDIS_PACKET_TYPE_MULTICAST;
        break;

    default:
        /* Unsupported media */
        TI_DbgPrint(MIN_TRACE, ("Unsupported media.\n"));
        LanCloseBinding(IF);
        LanFreeBinding(IF);
        return NDIS_STATUS_NOT_SUPPORTED;
    }

    /* Each send gets a list carrying the media header, the IP layer's buffers chain behind it */
    RtlZeroMemory(&PoolParameters, sizeof(PoolParameters));
    PoolParameters.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    PoolParameters.Header.Revision = NET_BUFFER_LIST_POOL_PARAMETERS_REVISION_1;
    PoolParameters.Header.Size = NDIS_SIZEOF_NET_BUFFER_LIST_POOL_PARAMETERS_REVISION_1;
    PoolParameters.ProtocolId = NDIS_PROTOCOL_ID_TCP_IP;
    PoolParameters.fAllocateNetBuffer = TRUE;
    PoolParameters.PoolTag = LAN_NBL_POOL_TAG;
    PoolParameters.DataSize = IF->HeaderSize;

    IF->NblPool = NdisAllocateNetBufferListPool(NdisProtocolHandle, &PoolParameters);
    if (IF->NblPool == NULL) {
        TI_DbgPrint(MIN_TRACE, ("Insufficient resources.\n"));
        LanCloseBinding(IF);
        LanFreeBinding(IF);
        return NDIS_STATUS_RESOURCES;
    }

    /* Get maximum number of packets we can pass to NdisSend(Packets) at one time */
    NdisStatus = NDISCall(IF,
                          NdisRequestQueryInformation,
                          OID_GEN_MAXIMUM_SEND_PACKETS,
                          &IF->MaxSendPackets,
                          sizeof(UINT));
    if (NdisStatus != NDIS_STATUS_SUCCESS)
        /* Legacy NIC drivers may not support this query, if it fails we
           assume it can send at least one packet per call to NdisSend(Packets) */
        IF->MaxSendPackets = 1;

    /* Get current hardware address */
    NdisStatus = NDISCall(IF,
                          NdisRequestQueryInformation,
                          AddressOID,
                          &IF->HWAddress,
                          IF->HWAddressLength);
    if (NdisStatus != NDIS_STATUS_SUCCESS) {
        TI_DbgPrint(MIN_TRACE, ("Query for current hardware address failed.\n"));
        LanCloseBinding(IF);
        LanFreeBinding(IF);
        return NdisStatus;
    }

    /* Bind adapter to IP layer */
    if( !BindAdapter(IF, BindParameters->AdapterName) ) {
	TI_DbgPrint(DEBUG_DATALINK,("denying adapter %wZ (BindAdapter)\n", BindParameters->AdapterName));
        LanCloseBinding(IF);
        LanFreeBinding(IF);
	return NDIS_STATUS_NOT_ACCEPTED;
    }

    /* Add adapter to the adapter list */
    ExInterlockedInsertTailList(&AdapterListHead,
                                &IF->ListEntry,
                                &AdapterListLock);

    TI_DbgPrint(DEBUG_DATALINK, ("Leaving.\n"));

    return NDIS_STATUS_SUCCESS;
}


/**
 * @brief
 * Closes the binding to an adapter and takes it out of the IP layer.
 *
 * @param[in] Adapter
 * The adapter.
 *
 * @return
 * Status of operation.
 */
NDIS_STATUS
LANUnregisterAdapter(
    _In_ PLAN_ADAPTER Adapter)
{
    NDIS_STATUS NdisStatus;
    KIRQL OldIrql;

    TI_DbgPrint(DEBUG_DATALINK, ("Called.\n"));

    /* Unlink the adapter from the list */
    TcpipAcquireSpinLock(&AdapterListLock, &OldIrql);
    RemoveEntryList(&Adapter->ListEntry);
    TcpipReleaseSpinLock(&AdapterListLock, OldIrql);

    /* Nothing new goes out or comes in */
    Adapter->Closing = TRUE;
    NdisStatus = LanCloseBinding(Adapter);

    /* Frames already queued still reach the interface */
    if (InterlockedCompareExchange(&Adapter->OutstandingReceives, 0, 0) != 0)
        KeWaitForSingleObject(&Adapter->ReceivesDone, Executive, KernelMode, FALSE, NULL);

    /* Unbind adapter from IP layer */
    UnbindAdapter(Adapter);

    LanFreeBinding(Adapter);

    return NdisStatus;
}

VOID
NTAPI
LANUnregisterProtocol(VOID)
/*
 * FUNCTION: Unregisters this protocol driver with NDIS
 * NOTES: Does not care wether we are already registered
 */
{
    TI_DbgPrint(DEBUG_DATALINK, ("Called.\n"));

    /* NDIS unbinds every adapter through ProtocolUnbindAdapterEx first */
    if (ProtocolRegistered) {
        NdisDeregisterProtocolDriver(NdisProtocolHandle);
        ProtocolRegistered = FALSE;
    }
}

/**
 * @brief
 * NDIS takes an adapter away. The binding is paused by now.
 *
 * @param[in] UnbindContext
 * For NdisCompleteUnbindAdapterEx, never needed since this does not pend.
 *
 * @param[in] ProtocolBindingContext
 * The adapter.
 *
 * @return
 * Status of the unbind.
 */
NDIS_STATUS
NTAPI
ProtocolUnbindAdapterEx(
    _In_ NDIS_HANDLE UnbindContext,
    _In_ NDIS_HANDLE ProtocolBindingContext)
{
    UNREFERENCED_PARAMETER(UnbindContext);

    return LANUnregisterAdapter((PLAN_ADAPTER)ProtocolBindingContext);
}

/**
 * @brief
 * Registers this protocol driver with NDIS, which binds it to its adapters.
 *
 * @param[in] Name
 * Name of this protocol driver.
 *
 * @return
 * Status of operation.
 */
NTSTATUS
LANRegisterProtocol(
    _In_ PNDIS_STRING Name)
{
    NDIS_STATUS NdisStatus;
    NDIS_PROTOCOL_DRIVER_CHARACTERISTICS ProtChars;

    TI_DbgPrint(DEBUG_DATALINK, ("Called.\n"));

    InitializeListHead(&AdapterListHead);
    KeInitializeSpinLock(&AdapterListLock);

    /* Set up protocol characteristics */
    RtlZeroMemory(&ProtChars, sizeof(ProtChars));
    ProtChars.Header.Type                       = NDIS_OBJECT_TYPE_PROTOCOL_DRIVER_CHARACTERISTICS;
    ProtChars.Header.Revision                   = NDIS_PROTOCOL_DRIVER_CHARACTERISTICS_REVISION_1;
    ProtChars.Header.Size                       = NDIS_SIZEOF_PROTOCOL_DRIVER_CHARACTERISTICS_REVISION_1;
    ProtChars.MajorNdisVersion                  = NDIS_PROTOCOL_MAJOR_VERSION;
    ProtChars.MinorNdisVersion                  = NDIS_PROTOCOL_MINOR_VERSION;
    ProtChars.Name                              = *Name;
    ProtChars.BindAdapterHandlerEx              = ProtocolBindAdapterEx;
    ProtChars.UnbindAdapterHandlerEx            = ProtocolUnbindAdapterEx;
    ProtChars.OpenAdapterCompleteHandlerEx      = ProtocolOpenAdapterCompleteEx;
    ProtChars.CloseAdapterCompleteHandlerEx     = ProtocolCloseAdapterCompleteEx;
    ProtChars.NetPnPEventHandler                = ProtocolNetPnPEvent;
    ProtChars.OidRequestCompleteHandler         = ProtocolOidRequestComplete;
    ProtChars.StatusHandlerEx                   = ProtocolStatusEx;
    ProtChars.ReceiveNetBufferListsHandler      = ProtocolReceiveNetBufferLists;
    ProtChars.SendNetBufferListsCompleteHandler = ProtocolSendNetBufferListsComplete;

    /* Try to register protocol */
    NdisStatus = NdisRegisterProtocolDriver(NULL, &ProtChars, &NdisProtocolHandle);
    if (NdisStatus != NDIS_STATUS_SUCCESS)
    {
        TI_DbgPrint(DEBUG_DATALINK, ("NdisRegisterProtocolDriver failed, status 0x%x\n", NdisStatus));
        return (NTSTATUS)NdisStatus;
    }

    ProtocolRegistered = TRUE;

    return STATUS_SUCCESS;
}

/* EOF */
