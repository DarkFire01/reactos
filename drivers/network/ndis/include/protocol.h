/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS NDIS library
 * FILE:        ndis/protocol.h
 * PURPOSE:     Definitions for routines used by NDIS protocol drivers
 */

#pragma once

struct _PROTOCOL_BIND_CONTEXT;

typedef struct _PROTOCOL_BINDING {
    LIST_ENTRY                    ListEntry;        /* Entry on global list */
    KSPIN_LOCK                    Lock;             /* Protecting spin lock */
    NDIS_PROTOCOL_CHARACTERISTICS Chars;            /* Characteristics */
    WORK_QUEUE_ITEM               WorkItem;         /* Work item */
    LIST_ENTRY                    AdapterListHead;  /* List of adapter bindings */

    /* An NDIS 6 protocol keeps only Chars.Name of the NDIS 5 characteristics */
    BOOLEAN                       Ndis6;
    NDIS_PROTOCOL_DRIVER_CHARACTERISTICS Chars6;
    NDIS_HANDLE                   DriverContext;
    LIST_ENTRY                    OpenListHead;     /* ADAPTER_OPEN::ProtocolLink, under Lock */
    struct _PROTOCOL_BIND_CONTEXT *ActiveBind;      /* The ProtocolBindAdapterEx call in progress */
} PROTOCOL_BINDING, *PPROTOCOL_BINDING;

#define GET_PROTOCOL_BINDING(Handle)((PPROTOCOL_BINDING)Handle)


typedef struct _ADAPTER_BINDING {
    NDIS_OPEN_BLOCK NdisOpenBlock;                            /* NDIS defined fields */

    LIST_ENTRY        ListEntry;                /* Entry on global list */
    LIST_ENTRY        ProtocolListEntry;        /* Entry on protocol binding adapter list */
    LIST_ENTRY        AdapterListEntry;         /* Entry on logical adapter list */
    KSPIN_LOCK        Lock;                     /* Protecting spin lock */
    PPROTOCOL_BINDING ProtocolBinding;          /* Protocol that opened adapter */
    PLOGICAL_ADAPTER  Adapter;                  /* Adapter opened by protocol */
    CORE_OPEN_FILTER  Filter;                   /* What the protocol asked to receive */
} ADAPTER_BINDING, *PADAPTER_BINDING;

typedef struct _NDIS_REQUEST_MAC_BLOCK {
    PVOID Unknown1;
    PNDIS_OPEN_BLOCK Binding;
    PVOID Unknown3;
    PVOID Unknown4;
} NDIS_REQUEST_MAC_BLOCK, *PNDIS_REQUEST_MAC_BLOCK;

#define GET_ADAPTER_BINDING(Handle)((PADAPTER_BINDING)Handle)

/* What an unbind waits on when the protocol pends it */
typedef struct _NDIS_UNBIND_WAIT {
    KEVENT      Event;
    NDIS_STATUS Status;
} NDIS_UNBIND_WAIT, *PNDIS_UNBIND_WAIT;

VOID
NTAPI
ndisUnbindAdapterProtocols(
    _In_ PLOGICAL_ADAPTER Adapter);

/* Where an NDIS 6 binding is. Opening lasts until ProtocolBindAdapterEx is done. */
typedef enum _OPEN_STATE
{
    OpenStateOpening,
    OpenStatePaused,
    OpenStateRestarting,
    OpenStateRunning,
    OpenStatePausing,
    OpenStateClosing
} OPEN_STATE;

#define OPEN_MAX_FRAME_TYPES 4

/* An NDIS 6 protocol's binding to an adapter, the handle NdisOpenAdapterEx returns */
typedef struct _ADAPTER_OPEN
{
    LIST_ENTRY        AdapterLink;              /* MINIPORT_CORE::OpenList, under OpenLock */
    LIST_ENTRY        ProtocolLink;             /* PROTOCOL_BINDING::OpenListHead */
    LIST_ENTRY        GlobalLink;               /* Every open, so stale handles can be told apart */
    PPROTOCOL_BINDING Protocol;
    PLOGICAL_ADAPTER  Adapter;
    NDIS_HANDLE       ProtocolBindingContext;
    OPEN_STATE        State;
    BOOLEAN           Unbinding;

    /* One for the open itself, plus every send, request, held receive and call in progress */
    LONG              References;
    BOOLEAN           CloseCompletes;           /* NdisCloseAdapterEx returned NDIS_STATUS_PENDING */
    PKEVENT           ClosedEvent;              /* Set once a forced close is done */
    WORK_QUEUE_ITEM   CloseWorkItem;
    WORK_QUEUE_ITEM   UnbindWorkItem;
    LONG              UnbindQueued;

    CORE_OPEN_FILTER  Filter;

    /* Wire order. None means every frame. */
    ULONG             FrameTypeCount;
    USHORT            FrameTypes[OPEN_MAX_FRAME_TYPES];
} ADAPTER_OPEN, *PADAPTER_OPEN;

/* The BindContext of a ProtocolBindAdapterEx call */
typedef struct _PROTOCOL_BIND_CONTEXT
{
    PPROTOCOL_BINDING Protocol;
    PLOGICAL_ADAPTER  Adapter;
    PKTHREAD          Thread;
    PADAPTER_OPEN     Open;
    KEVENT            Event;
    NDIS_STATUS       Status;
} PROTOCOL_BIND_CONTEXT, *PPROTOCOL_BIND_CONTEXT;

/* Serializes NDIS 6 binds, unbinds, pauses and restarts */
extern KEVENT ProtocolBindLock;

/* protocol6.c */

VOID
NTAPI
Pro6AcquireBindLock(VOID);

VOID
NTAPI
Pro6ReleaseBindLock(VOID);

VOID
NTAPI
Pro6BindAdapter(
    _In_ PPROTOCOL_BINDING Protocol,
    _In_ PLOGICAL_ADAPTER Adapter,
    _In_ PNDIS_STRING DeviceName);

VOID
NTAPI
Pro6UnbindAdapterOpens(
    _In_ PLOGICAL_ADAPTER Adapter);

VOID
NTAPI
Pro6PauseOpens(
    _In_ PLOGICAL_ADAPTER Adapter);

VOID
NTAPI
Pro6RestartOpens(
    _In_ PLOGICAL_ADAPTER Adapter);

NDIS_STATUS
NTAPI
Pro6NotifyOpens(
    _In_ PLOGICAL_ADAPTER Adapter,
    _In_ PNET_PNP_EVENT PnPEvent);

VOID
NTAPI
Pro6ReferenceOpen(
    _In_ PADAPTER_OPEN Open,
    _In_ LONG Count);

VOID
NTAPI
Pro6DereferenceOpen(
    _In_ PADAPTER_OPEN Open,
    _In_ LONG Count);

BOOLEAN
NTAPI
Pro6ReferenceHandle(
    _In_ NDIS_HANDLE NdisBindingHandle);

/* pro6data.c */

VOID
NTAPI
Pro6SendComplete(
    _In_ PLOGICAL_ADAPTER Adapter,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ ULONG SendCompleteFlags);

VOID
NTAPI
Pro6IndicateStatus(
    _In_ PLOGICAL_ADAPTER Adapter,
    _In_ PNDIS_STATUS_INDICATION StatusIndication);

VOID
NTAPI
Pro6IndicateInitialState(
    _In_ PADAPTER_OPEN Open);

ULONG
NTAPI
Pro6ReferenceReceivers(
    _In_ PLOGICAL_ADAPTER Adapter,
    _Out_writes_to_(MaxOpens, return) PADAPTER_OPEN *Opens,
    _In_ ULONG MaxOpens);

VOID
NTAPI
Pro6DereferenceReceivers(
    _In_reads_(OpenCount) PADAPTER_OPEN *Opens,
    _In_ ULONG OpenCount);

BOOLEAN
NTAPI
Pro6WantsFrame(
    _In_ PADAPTER_OPEN Open,
    _In_ PNET_BUFFER_LIST NetBufferList);

VOID
NTAPI
Pro6IndicateCopyOnly(
    _In_ PADAPTER_OPEN Open,
    _In_ PNET_BUFFER_LIST NetBufferList,
    _In_ NDIS_PORT_NUMBER PortNumber,
    _In_ ULONG ReceiveFlags);

VOID
NTAPI
Pro6IndicateToKeep(
    _In_ PADAPTER_OPEN Open,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ NDIS_PORT_NUMBER PortNumber,
    _In_ ULONG Count,
    _In_ ULONG ReceiveFlags);


extern LIST_ENTRY ProtocolListHead;
extern KSPIN_LOCK ProtocolListLock;


/* pro5shim.c */

NDIS_STATUS
NTAPI
ProSend(
    _In_ NDIS_HANDLE MacBindingHandle,
    _In_ PNDIS_PACKET Packet);

VOID
NTAPI
ProSendPackets(
    _In_ NDIS_HANDLE NdisBindingHandle,
    _In_reads_(NumberOfPackets) PPNDIS_PACKET PacketArray,
    _In_ UINT NumberOfPackets);

NDIS_STATUS
NTAPI
ProTransferData(
    _In_ NDIS_HANDLE MacBindingHandle,
    _In_ NDIS_HANDLE MacReceiveContext,
    _In_ UINT ByteOffset,
    _In_ UINT BytesToTransfer,
    _Inout_ PNDIS_PACKET Packet,
    _Out_ PUINT BytesTransferred);

NDIS_STATUS
NTAPI
ProRequest(
    _In_ NDIS_HANDLE MacBindingHandle,
    _In_ PNDIS_REQUEST NdisRequest);

NTSTATUS
NTAPI
NdisIPnPQueryStopDevice(
    IN PDEVICE_OBJECT DeviceObject,
    PIRP Irp);

NTSTATUS
NTAPI
NdisIPnPCancelStopDevice(
    IN PDEVICE_OBJECT DeviceObject,
    PIRP Irp);

VOID
NTAPI
ndisBindMiniportsToProtocol(OUT PNDIS_STATUS Status, IN PPROTOCOL_BINDING Protocol);

/* EOF */
