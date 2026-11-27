/*
 * PROJECT:     ReactOS NDIS library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NDIS 6 protocol drivers: registration, binding, pause and restart
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "ndissys.h"
#include <ipifcons.h>

/* Protocol flags each version may pass. NDIS keeps the top nibble for itself. */
#define PRO6_FLAGS_NDIS_OWNED       0xF0000000
#define PRO6_FLAGS_VALID_650        (PRO6_FLAGS_NDIS_OWNED | \
                                     NDIS_PROTOCOL_DRIVER_SUPPORTS_CURRENT_MAC_ADDRESS_CHANGE | \
                                     NDIS_PROTOCOL_DRIVER_SUPPORTS_L2_MTU_SIZE_CHANGE)
#define PRO6_FLAGS_VALID_689        (PRO6_FLAGS_VALID_650 | 0x00000008)

#define PRO6_DEVICE_PREFIX          L"\\Device\\"
#define PRO6_ADAPTERS_KEY           L"\\Parameters\\Adapters\\"

KEVENT ProtocolBindLock;

/* Every NDIS 6 open that has not finished closing */
static LIST_ENTRY Pro6Opens = { &Pro6Opens, &Pro6Opens };
static KSPIN_LOCK Pro6OpensLock;

/* NDIS 6 minor versions a protocol can register with */
static const UCHAR Pro6MinorVersions[] =
{
    0, 1, 20, 30, 40, 50, 51, 60, 70, 80, 81, 82, 83, 84, 85, 86, 87, 88, 89
};

static WORKER_THREAD_ROUTINE Pro6CloseWorker;
static WORKER_THREAD_ROUTINE Pro6UnbindWorker;

static
BOOLEAN
Pro6IsAtLeast(
    _In_ PPROTOCOL_BINDING Protocol,
    _In_ UCHAR Minor)
{
    return Protocol->Chars6.MajorNdisVersion > 6 ||
           (Protocol->Chars6.MajorNdisVersion == 6 && Protocol->Chars6.MinorNdisVersion >= Minor);
}

/* Locks */

/**
 * @brief
 * Takes the lock binds, unbinds, pauses and restarts of NDIS 6 bindings run
 * under. Called at PASSIVE_LEVEL.
 */
VOID
NTAPI
Pro6AcquireBindLock(VOID)
{
    KeWaitForSingleObject(&ProtocolBindLock, Executive, KernelMode, FALSE, NULL);
}

/**
 * @brief
 * Drops the lock Pro6AcquireBindLock took.
 */
VOID
NTAPI
Pro6ReleaseBindLock(VOID)
{
    KeSetEvent(&ProtocolBindLock, IO_NO_INCREMENT, FALSE);
}

/* References and closing */

static
VOID
Pro6FinishClose(
    _In_ PADAPTER_OPEN Open,
    _In_ BOOLEAN Notify)
{
    PPROTOCOL_BINDING Protocol = Open->Protocol;
    PLOGICAL_ADAPTER Adapter = Open->Adapter;
    NDIS_HANDLE BindingContext = Open->ProtocolBindingContext;
    PKEVENT ClosedEvent = Open->ClosedEvent;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Pro6OpensLock, &OldIrql);
    RemoveEntryList(&Open->GlobalLink);
    KeReleaseSpinLock(&Pro6OpensLock, OldIrql);

    KeAcquireSpinLock(&Protocol->Lock, &OldIrql);
    RemoveEntryList(&Open->ProtocolLink);
    KeReleaseSpinLock(&Protocol->Lock, OldIrql);

    ExFreePoolWithTag(Open, NDIS_TAG);

    if (Notify)
        Protocol->Chars6.CloseAdapterCompleteHandlerEx(BindingContext);

    if (ClosedEvent != NULL)
        KeSetEvent(ClosedEvent, IO_NO_INCREMENT, FALSE);

    KeAcquireSpinLock(&Adapter->Core.OpenLock, &OldIrql);
    Adapter->Core.OpenCount--;
    if (Adapter->Core.OpenCount == 0)
        KeSetEvent(&Adapter->Core.OpensGone, IO_NO_INCREMENT, FALSE);
    KeReleaseSpinLock(&Adapter->Core.OpenLock, OldIrql);
}

static
VOID
NTAPI
Pro6CloseWorker(
    _In_ PVOID Parameter)
{
    PADAPTER_OPEN Open = Parameter;

    Pro6FinishClose(Open, Open->CloseCompletes);
}

static
LONG
Pro6Release(
    _In_ PADAPTER_OPEN Open,
    _In_ LONG Count)
{
    return InterlockedExchangeAdd(&Open->References, -Count) - Count;
}

/**
 * @brief
 * Keeps an open from finishing its close.
 *
 * @param[in] Open
 * The open.
 *
 * @param[in] Count
 * How many references to take.
 */
VOID
NTAPI
Pro6ReferenceOpen(
    _In_ PADAPTER_OPEN Open,
    _In_ LONG Count)
{
    InterlockedExchangeAdd(&Open->References, Count);
}

/**
 * @brief
 * Drops references Pro6ReferenceOpen took. The last one of a closing open
 * finishes the close at PASSIVE_LEVEL.
 *
 * @param[in] Open
 * The open.
 *
 * @param[in] Count
 * How many references to drop.
 */
VOID
NTAPI
Pro6DereferenceOpen(
    _In_ PADAPTER_OPEN Open,
    _In_ LONG Count)
{
    if (Pro6Release(Open, Count) == 0)
        ExQueueWorkItem(&Open->CloseWorkItem, DelayedWorkQueue);
}

/**
 * @brief
 * References a binding handle a protocol passed in, unless it is closing or
 * already gone.
 *
 * @param[in] NdisBindingHandle
 * The handle.
 *
 * @return
 * TRUE if a reference was taken.
 */
_Use_decl_annotations_
BOOLEAN
NTAPI
Pro6ReferenceHandle(
    NDIS_HANDLE NdisBindingHandle)
{
    PADAPTER_OPEN Open;
    PLIST_ENTRY Entry;
    BOOLEAN Referenced = FALSE;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Pro6OpensLock, &OldIrql);
    for (Entry = Pro6Opens.Flink; Entry != &Pro6Opens; Entry = Entry->Flink)
    {
        Open = CONTAINING_RECORD(Entry, ADAPTER_OPEN, GlobalLink);
        if (Open != NdisBindingHandle)
            continue;

        /* A close sets the state under this lock before it drops the open's own reference */
        KeAcquireSpinLockAtDpcLevel(&Open->Adapter->Core.OpenLock);
        if (Open->State != OpenStateClosing)
        {
            Pro6ReferenceOpen(Open, 1);
            Referenced = TRUE;
        }
        KeReleaseSpinLockFromDpcLevel(&Open->Adapter->Core.OpenLock);
        break;
    }
    KeReleaseSpinLock(&Pro6OpensLock, OldIrql);

    return Referenced;
}

/*
 * Takes an open off the adapter so nothing new reaches it. Returns FALSE when
 * a close already started.
 */
static
BOOLEAN
Pro6BeginClose(
    _In_ PADAPTER_OPEN Open)
{
    PLOGICAL_ADAPTER Adapter = Open->Adapter;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Adapter->Core.OpenLock, &OldIrql);
    if (Open->State == OpenStateClosing)
    {
        KeReleaseSpinLock(&Adapter->Core.OpenLock, OldIrql);
        return FALSE;
    }

    Open->State = OpenStateClosing;
    RemoveEntryList(&Open->AdapterLink);
    KeReleaseSpinLock(&Adapter->Core.OpenLock, OldIrql);

    /* What it asked to receive no longer counts */
    EthFilterRefresh(Adapter);
    return TRUE;
}

/**
 * @brief
 * Closes a binding NdisOpenAdapterEx opened. Called from ProtocolUnbindAdapterEx
 * or when a bind fails.
 *
 * @param[in] NdisBindingHandle
 * The binding.
 *
 * @return
 * NDIS_STATUS_SUCCESS, or NDIS_STATUS_PENDING when requests or receives are
 * still outstanding and ProtocolCloseAdapterCompleteEx follows.
 */
_Use_decl_annotations_
NDIS_STATUS
NTAPI
NdisCloseAdapterEx(
    NDIS_HANDLE NdisBindingHandle)
{
    PADAPTER_OPEN Open = NdisBindingHandle;

    if (!Pro6BeginClose(Open))
        return NDIS_STATUS_CLOSING;

    Open->CloseCompletes = TRUE;
    if (Pro6Release(Open, 1) != 0)
        return NDIS_STATUS_PENDING;

    Pro6FinishClose(Open, FALSE);
    return NDIS_STATUS_SUCCESS;
}

/*
 * Closes an open its protocol left behind. The caller holds one reference,
 * which this drops, and waits for the close to finish.
 */
static
VOID
Pro6ForceClose(
    _In_ PADAPTER_OPEN Open)
{
    KEVENT Closed;

    if (!Pro6BeginClose(Open))
    {
        Pro6DereferenceOpen(Open, 1);
        return;
    }

    NDIS_DbgPrint(MIN_TRACE, ("Closing a binding its protocol kept.\n"));

    KeInitializeEvent(&Closed, NotificationEvent, FALSE);
    Open->ClosedEvent = &Closed;
    Open->CloseCompletes = FALSE;

    /* The open's own reference and the caller's */
    Pro6DereferenceOpen(Open, 2);

    KeWaitForSingleObject(&Closed, Executive, KernelMode, FALSE, NULL);
}

/* PnP events */

static
NDIS_STATUS
Pro6DeliverPnPEvent(
    _In_ PPROTOCOL_BINDING Protocol,
    _In_opt_ NDIS_HANDLE BindingContext,
    _In_ NET_PNP_EVENT_CODE NetEvent,
    _In_reads_bytes_opt_(BufferLength) PVOID Buffer,
    _In_ ULONG BufferLength)
{
    NET_PNP_EVENT_NOTIFICATION Notification;
    NDIS_STATUS Status;
    KEVENT Done;

    RtlZeroMemory(&Notification, sizeof(Notification));
    Notification.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    if (Pro6IsAtLeast(Protocol, 50))
    {
        Notification.Header.Revision = NET_PNP_EVENT_NOTIFICATION_REVISION_2;
        Notification.Header.Size = NDIS_SIZEOF_NET_PNP_EVENT_NOTIFICATION_REVISION_2;
    }
    else
    {
        Notification.Header.Revision = NET_PNP_EVENT_NOTIFICATION_REVISION_1;
        Notification.Header.Size = NDIS_SIZEOF_NET_PNP_EVENT_NOTIFICATION_REVISION_1;
    }
    Notification.PortNumber = NDIS_DEFAULT_PORT_NUMBER;
    Notification.NetPnPEvent.NetEvent = NetEvent;
    Notification.NetPnPEvent.Buffer = Buffer;
    Notification.NetPnPEvent.BufferLength = BufferLength;

    /* NdisCompleteNetPnPEvent finds the waiter here */
    KeInitializeEvent(&Done, NotificationEvent, FALSE);
    Notification.NetPnPEvent.NdisReserved[0] = (ULONG_PTR)&Done;

    Status = Protocol->Chars6.NetPnPEventHandler(BindingContext, &Notification);
    if (Status == NDIS_STATUS_PENDING)
    {
        KeWaitForSingleObject(&Done, Executive, KernelMode, FALSE, NULL);
        Status = (NDIS_STATUS)Notification.NetPnPEvent.NdisReserved[1];
    }

    return Status;
}

/**
 * @brief
 * Completes a ProtocolNetPnPEvent call that returned NDIS_STATUS_PENDING.
 *
 * @param[in] NdisBindingHandle
 * The binding, or NULL for an event about all of them.
 *
 * @param[in] NetPnPEventNotification
 * The event.
 *
 * @param[in] Status
 * How the protocol handled it.
 */
_Use_decl_annotations_
VOID
NTAPI
NdisCompleteNetPnPEvent(
    NDIS_HANDLE NdisBindingHandle,
    PNET_PNP_EVENT_NOTIFICATION NetPnPEventNotification,
    NDIS_STATUS Status)
{
    UNREFERENCED_PARAMETER(NdisBindingHandle);

    NetPnPEventNotification->NetPnPEvent.NdisReserved[1] = (ULONG_PTR)Status;
    KeSetEvent((PKEVENT)NetPnPEventNotification->NetPnPEvent.NdisReserved[0], IO_NO_INCREMENT, FALSE);
}

/* Takes a reference on the first open that matches, or returns NULL. */
static
PADAPTER_OPEN
Pro6NextOpen(
    _In_ PLOGICAL_ADAPTER Adapter,
    _In_ OPEN_STATE State,
    _In_ BOOLEAN SkipUnbinding)
{
    PADAPTER_OPEN Found = NULL;
    PADAPTER_OPEN Open;
    PLIST_ENTRY Entry;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Adapter->Core.OpenLock, &OldIrql);
    for (Entry = Adapter->Core.OpenList.Flink; Entry != &Adapter->Core.OpenList; Entry = Entry->Flink)
    {
        Open = CONTAINING_RECORD(Entry, ADAPTER_OPEN, AdapterLink);
        if (Open->State != State || (SkipUnbinding && Open->Unbinding))
            continue;

        Pro6ReferenceOpen(Open, 1);
        Found = Open;
        break;
    }
    KeReleaseSpinLock(&Adapter->Core.OpenLock, OldIrql);

    return Found;
}

/* Takes a reference when the open is still on the adapter, without touching it otherwise */
static
BOOLEAN
Pro6ReferenceIfOpen(
    _In_ PLOGICAL_ADAPTER Adapter,
    _In_ PADAPTER_OPEN Open)
{
    BOOLEAN Found = FALSE;
    PLIST_ENTRY Entry;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Adapter->Core.OpenLock, &OldIrql);
    for (Entry = Adapter->Core.OpenList.Flink; Entry != &Adapter->Core.OpenList; Entry = Entry->Flink)
    {
        if (Entry == &Open->AdapterLink)
        {
            Pro6ReferenceOpen(Open, 1);
            Found = TRUE;
            break;
        }
    }
    KeReleaseSpinLock(&Adapter->Core.OpenLock, OldIrql);

    return Found;
}

static
VOID
Pro6SetState(
    _In_ PADAPTER_OPEN Open,
    _In_ OPEN_STATE State)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&Open->Adapter->Core.OpenLock, &OldIrql);
    if (Open->State != OpenStateClosing)
        Open->State = State;
    KeReleaseSpinLock(&Open->Adapter->Core.OpenLock, OldIrql);
}

/* Pause and restart. The bind lock is held for all of these. */

static
VOID
Pro6PauseOpen(
    _In_ PADAPTER_OPEN Open)
{
    NDIS_PROTOCOL_PAUSE_PARAMETERS Parameters;

    if (Open->State != OpenStateRunning)
        return;

    Pro6SetState(Open, OpenStatePausing);

    RtlZeroMemory(&Parameters, sizeof(Parameters));
    Parameters.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Parameters.Header.Revision = NDIS_PROTOCOL_PAUSE_PARAMETERS_REVISION_1;
    Parameters.Header.Size = NDIS_SIZEOF_PROTOCOL_PAUSE_PARAMETERS_REVISION_1;
    Parameters.Flags = NDIS_PROTOCOL_PAUSE_FLAGS_NONE;
    Parameters.PauseReason = NDIS_PAUSE_NDIS_INTERNAL;

    /* The binding is paused once the protocol says so, whatever it answers */
    Pro6DeliverPnPEvent(Open->Protocol,
                        Open->ProtocolBindingContext,
                        NetEventPause,
                        &Parameters,
                        sizeof(Parameters));

    Pro6SetState(Open, OpenStatePaused);
}

static
BOOLEAN
Pro6RestartOpen(
    _In_ PADAPTER_OPEN Open)
{
    PLOGICAL_ADAPTER Adapter = Open->Adapter;
    NDIS_PROTOCOL_RESTART_PARAMETERS Parameters;
    PNDIS_RESTART_ATTRIBUTES Attributes;

    if (Open->State != OpenStatePaused || Open->Unbinding)
        return TRUE;

    Attributes = CoreAllocateRestartAttributes(Adapter);
    if (Attributes == NULL)
        return FALSE;

    Pro6SetState(Open, OpenStateRestarting);

    RtlZeroMemory(&Parameters, sizeof(Parameters));
    Parameters.Header.Type = NDIS_OBJECT_TYPE_PROTOCOL_RESTART_PARAMETERS;
    Parameters.Header.Revision = NDIS_PROTOCOL_RESTART_PARAMETERS_REVISION_1;
    Parameters.Header.Size = NDIS_SIZEOF_PROTOCOL_RESTART_PARAMETERS_REVISION_1;
    Parameters.RestartAttributes = Attributes;
    Parameters.BoundIfIndex = Adapter->Interface.IfIndex;
    Parameters.BoundIfNetluid = Adapter->Interface.NetLuid;
    Parameters.Flags = NDIS_PROTOCOL_RESTART_FLAGS_NONE;

    Pro6DeliverPnPEvent(Open->Protocol,
                        Open->ProtocolBindingContext,
                        NetEventRestart,
                        &Parameters,
                        sizeof(Parameters));

    Pro6SetState(Open, OpenStateRunning);

    ExFreePoolWithTag(Attributes, NDIS_TAG);
    return TRUE;
}

/**
 * @brief
 * Pauses every running NDIS 6 binding of an adapter, before the miniport
 * itself pauses. The caller holds the bind lock.
 *
 * @param[in] Adapter
 * The adapter.
 */
VOID
NTAPI
Pro6PauseOpens(
    _In_ PLOGICAL_ADAPTER Adapter)
{
    PADAPTER_OPEN Open;

    while ((Open = Pro6NextOpen(Adapter, OpenStateRunning, FALSE)) != NULL)
    {
        Pro6PauseOpen(Open);
        Pro6DereferenceOpen(Open, 1);
    }
}

/**
 * @brief
 * Restarts every paused NDIS 6 binding of an adapter, once its miniport runs
 * again. The caller holds the bind lock.
 *
 * @param[in] Adapter
 * The adapter.
 */
VOID
NTAPI
Pro6RestartOpens(
    _In_ PLOGICAL_ADAPTER Adapter)
{
    PADAPTER_OPEN Open;
    BOOLEAN Restarted;

    while ((Open = Pro6NextOpen(Adapter, OpenStatePaused, TRUE)) != NULL)
    {
        Restarted = Pro6RestartOpen(Open);
        Pro6DereferenceOpen(Open, 1);

        /* Out of memory: the rest stay paused rather than spin */
        if (!Restarted)
            break;
    }
}

/**
 * @brief
 * Tells every NDIS 6 binding of an adapter about a PnP or power event.
 *
 * @param[in] Adapter
 * The adapter.
 *
 * @param[in] PnPEvent
 * The event.
 *
 * @return
 * NDIS_STATUS_SUCCESS, or the first failure a protocol returned.
 */
NDIS_STATUS
NTAPI
Pro6NotifyOpens(
    _In_ PLOGICAL_ADAPTER Adapter,
    _In_ PNET_PNP_EVENT PnPEvent)
{
    PADAPTER_OPEN Opens[8];
    NDIS_STATUS Status = NDIS_STATUS_SUCCESS;
    PADAPTER_OPEN Open;
    PLIST_ENTRY Entry;
    ULONG Count = 0;
    ULONG i;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Adapter->Core.OpenLock, &OldIrql);
    for (Entry = Adapter->Core.OpenList.Flink;
         Entry != &Adapter->Core.OpenList && Count < RTL_NUMBER_OF(Opens);
         Entry = Entry->Flink)
    {
        Open = CONTAINING_RECORD(Entry, ADAPTER_OPEN, AdapterLink);
        if (Open->State == OpenStateOpening || Open->State == OpenStateClosing)
            continue;

        Pro6ReferenceOpen(Open, 1);
        Opens[Count++] = Open;
    }
    KeReleaseSpinLock(&Adapter->Core.OpenLock, OldIrql);

    for (i = 0; i < Count; i++)
    {
        if (Status == NDIS_STATUS_SUCCESS)
        {
            Status = Pro6DeliverPnPEvent(Opens[i]->Protocol,
                                         Opens[i]->ProtocolBindingContext,
                                         PnPEvent->NetEvent,
                                         PnPEvent->Buffer,
                                         PnPEvent->BufferLength);
        }

        Pro6DereferenceOpen(Opens[i], 1);
    }

    /* A protocol that does not handle an event does not veto it */
    if (Status == NDIS_STATUS_NOT_SUPPORTED)
        Status = NDIS_STATUS_SUCCESS;

    return Status;
}

/* Opening */

/**
 * @brief
 * Opens the adapter a ProtocolBindAdapterEx call offers.
 *
 * @param[in] NdisProtocolHandle
 * The protocol, from NdisRegisterProtocolDriver.
 *
 * @param[in] ProtocolBindingContext
 * The protocol's own context for the binding.
 *
 * @param[in] OpenParameters
 * The medium the protocol takes, and the frame types it wants.
 *
 * @param[in] BindContext
 * The BindContext ProtocolBindAdapterEx was given.
 *
 * @param[out] NdisBindingHandle
 * The binding.
 *
 * @return
 * NDIS_STATUS_SUCCESS, or why the adapter could not be opened.
 */
_Use_decl_annotations_
NDIS_STATUS
NTAPI
NdisOpenAdapterEx(
    NDIS_HANDLE NdisProtocolHandle,
    NDIS_HANDLE ProtocolBindingContext,
    PNDIS_OPEN_PARAMETERS OpenParameters,
    NDIS_HANDLE BindContext,
    PNDIS_HANDLE NdisBindingHandle)
{
    PPROTOCOL_BINDING Protocol = GET_PROTOCOL_BINDING(NdisProtocolHandle);
    PPROTOCOL_BIND_CONTEXT Context = BindContext;
    PLOGICAL_ADAPTER Adapter;
    PADAPTER_OPEN Other;
    PADAPTER_OPEN Open;
    PLIST_ENTRY Entry;
    BOOLEAN Shared = FALSE;
    UINT Medium;
    ULONG i;
    ULONG j;
    KIRQL OldIrql;

    *NdisBindingHandle = NULL;

    if (Protocol == NULL)
        return NDIS_STATUS_FAILURE;

    /* Only the thread running this protocol's bind can open, and only the adapter it offers */
    if (Context == NULL || Protocol->ActiveBind != Context || Context->Thread != KeGetCurrentThread())
        return NDIS_STATUS_FAILURE;

    Adapter = Context->Adapter;
    if (Adapter->NdisMiniportBlock.PnPDeviceState != NdisPnPDeviceStarted ||
        Adapter->Core.State == CoreMiniportHalted)
    {
        return NDIS_STATUS_ADAPTER_NOT_FOUND;
    }

    for (Medium = 0; Medium < OpenParameters->MediumArraySize; Medium++)
    {
        if (OpenParameters->MediumArray[Medium] == Adapter->NdisMiniportBlock.MediaType)
            break;
    }

    if (Medium == OpenParameters->MediumArraySize)
        return NDIS_STATUS_UNSUPPORTED_MEDIA;

    *OpenParameters->SelectedMediumIndex = Medium;

    if (OpenParameters->FrameTypeArraySize > OPEN_MAX_FRAME_TYPES)
        return NDIS_STATUS_RESOURCES;

    Open = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Open), NDIS_TAG);
    if (Open == NULL)
        return NDIS_STATUS_RESOURCES;

    RtlZeroMemory(Open, sizeof(*Open));
    Open->Protocol = Protocol;
    Open->Adapter = Adapter;
    Open->ProtocolBindingContext = ProtocolBindingContext;
    Open->State = OpenStateOpening;
    Open->References = 1;
    ExInitializeWorkItem(&Open->CloseWorkItem, Pro6CloseWorker, Open);
    ExInitializeWorkItem(&Open->UnbindWorkItem, Pro6UnbindWorker, Open);

    /* Frame types are compared in wire order */
    Open->FrameTypeCount = OpenParameters->FrameTypeArraySize;
    for (i = 0; i < Open->FrameTypeCount; i++)
        Open->FrameTypes[i] = RtlUshortByteSwap(OpenParameters->FrameTypeArray[i]);

    KeAcquireSpinLock(&Adapter->Core.OpenLock, &OldIrql);

    /* An open whose frame types another one already claimed gets every frame instead */
    for (Entry = Adapter->Core.OpenList.Flink; Entry != &Adapter->Core.OpenList && !Shared; Entry = Entry->Flink)
    {
        Other = CONTAINING_RECORD(Entry, ADAPTER_OPEN, AdapterLink);
        for (i = 0; i < Open->FrameTypeCount && !Shared; i++)
        {
            for (j = 0; j < Other->FrameTypeCount; j++)
            {
                if (Open->FrameTypes[i] == Other->FrameTypes[j])
                {
                    Shared = TRUE;
                    break;
                }
            }
        }
    }

    if (Shared)
        Open->FrameTypeCount = 0;

    InsertTailList(&Adapter->Core.OpenList, &Open->AdapterLink);
    if (Adapter->Core.OpenCount++ == 0)
        KeClearEvent(&Adapter->Core.OpensGone);
    KeReleaseSpinLock(&Adapter->Core.OpenLock, OldIrql);

    KeAcquireSpinLock(&Protocol->Lock, &OldIrql);
    InsertTailList(&Protocol->OpenListHead, &Open->ProtocolLink);
    KeReleaseSpinLock(&Protocol->Lock, OldIrql);

    KeAcquireSpinLock(&Pro6OpensLock, &OldIrql);
    InsertTailList(&Pro6Opens, &Open->GlobalLink);
    KeReleaseSpinLock(&Pro6OpensLock, OldIrql);

    Context->Open = Open;
    *NdisBindingHandle = Open;
    return NDIS_STATUS_SUCCESS;
}

/**
 * @brief
 * Completes a ProtocolBindAdapterEx call that returned NDIS_STATUS_PENDING.
 *
 * @param[in] BindAdapterContext
 * The BindContext the call was given.
 *
 * @param[in] Status
 * How the bind went.
 */
_Use_decl_annotations_
VOID
NTAPI
NdisCompleteBindAdapterEx(
    NDIS_HANDLE BindAdapterContext,
    NDIS_STATUS Status)
{
    PPROTOCOL_BIND_CONTEXT Context = BindAdapterContext;

    Context->Status = Status;
    KeSetEvent(&Context->Event, IO_NO_INCREMENT, FALSE);
}

/* Binding */

static
BOOLEAN
Pro6IsBound(
    _In_ PPROTOCOL_BINDING Protocol,
    _In_ PLOGICAL_ADAPTER Adapter)
{
    PADAPTER_OPEN Open;
    PLIST_ENTRY Entry;
    BOOLEAN Bound = FALSE;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Protocol->Lock, &OldIrql);
    for (Entry = Protocol->OpenListHead.Flink; Entry != &Protocol->OpenListHead; Entry = Entry->Flink)
    {
        Open = CONTAINING_RECORD(Entry, ADAPTER_OPEN, ProtocolLink);
        if (Open->Adapter == Adapter && Open->State != OpenStateClosing)
        {
            Bound = TRUE;
            break;
        }
    }
    KeReleaseSpinLock(&Protocol->Lock, OldIrql);

    return Bound;
}

/* <protocol>\Parameters\Adapters\<adapter>, as the protocol's per binding key */
static
NTSTATUS
Pro6BuildProtocolSection(
    _In_ PPROTOCOL_BINDING Protocol,
    _In_ PNDIS_STRING DeviceName,
    _Out_ PUNICODE_STRING Section)
{
    UNICODE_STRING Prefix = RTL_CONSTANT_STRING(PRO6_DEVICE_PREFIX);
    UNICODE_STRING Adapters = RTL_CONSTANT_STRING(PRO6_ADAPTERS_KEY);
    UNICODE_STRING Device = *DeviceName;

    if (RtlPrefixUnicodeString(&Prefix, &Device, TRUE))
    {
        Device.Buffer += Prefix.Length / sizeof(WCHAR);
        Device.Length -= Prefix.Length;
        Device.MaximumLength -= Prefix.Length;
    }

    Section->Length = 0;
    Section->MaximumLength = Protocol->Chars.Name.Length + Adapters.Length + Device.Length + sizeof(UNICODE_NULL);
    Section->Buffer = ExAllocatePoolWithTag(PagedPool, Section->MaximumLength, NDIS_TAG);
    if (Section->Buffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlCopyUnicodeString(Section, &Protocol->Chars.Name);
    RtlAppendUnicodeStringToString(Section, &Adapters);
    RtlAppendUnicodeStringToString(Section, &Device);
    return STATUS_SUCCESS;
}

static
VOID
Pro6FillBindParameters(
    _In_ PPROTOCOL_BINDING Protocol,
    _In_ PLOGICAL_ADAPTER Adapter,
    _In_ PNDIS_STRING DeviceName,
    _In_ PUNICODE_STRING Section,
    _Out_ PNDIS_BIND_PARAMETERS Parameters)
{
    PMINIPORT_CORE Core = &Adapter->Core;

    RtlZeroMemory(Parameters, sizeof(*Parameters));
    Parameters->Header.Type = NDIS_OBJECT_TYPE_BIND_PARAMETERS;

    /* The protocol gets the revision of the version it registered with */
    if (Pro6IsAtLeast(Protocol, 30))
    {
        Parameters->Header.Revision = NDIS_BIND_PARAMETERS_REVISION_4;
        Parameters->Header.Size = NDIS_SIZEOF_BIND_PARAMETERS_REVISION_4;
    }
    else if (Pro6IsAtLeast(Protocol, 20))
    {
        Parameters->Header.Revision = NDIS_BIND_PARAMETERS_REVISION_3;
        Parameters->Header.Size = NDIS_SIZEOF_BIND_PARAMETERS_REVISION_3;
    }
    else if (Pro6IsAtLeast(Protocol, 1))
    {
        Parameters->Header.Revision = NDIS_BIND_PARAMETERS_REVISION_2;
        Parameters->Header.Size = NDIS_SIZEOF_BIND_PARAMETERS_REVISION_2;
    }
    else
    {
        Parameters->Header.Revision = NDIS_BIND_PARAMETERS_REVISION_1;
        Parameters->Header.Size = NDIS_SIZEOF_BIND_PARAMETERS_REVISION_1;
    }

    Parameters->ProtocolSection = Section;
    Parameters->AdapterName = DeviceName;
    Parameters->BoundAdapterName = &Adapter->NdisMiniportBlock.MiniportName;
    Parameters->PhysicalDeviceObject = Adapter->NdisMiniportBlock.PhysicalDeviceObject;

    /* A native 802.11 adapter is Ethernet to every protocol */
    Parameters->MediaType = Adapter->NdisMiniportBlock.MediaType;
    Parameters->PhysicalMediumType = Core->PhysicalMediumType;

    Parameters->MtuSize = Core->MtuSize;
    Parameters->MaxXmitLinkSpeed = Core->MaxXmitLinkSpeed;
    Parameters->MaxRcvLinkSpeed = Core->MaxRcvLinkSpeed;
    Parameters->XmitLinkSpeed = Core->LinkState.XmitLinkSpeed;
    Parameters->RcvLinkSpeed = Core->LinkState.RcvLinkSpeed;
    Parameters->MediaConnectState = Core->LinkState.MediaConnectState;
    Parameters->MediaDuplexState = Core->LinkState.MediaDuplexState;
    Parameters->LookaheadSize = Core->LookaheadSize;
    Parameters->SupportedPacketFilters = Core->SupportedPacketFilters;
    Parameters->MaxMulticastListSize = Core->MaxMulticastListSize;

    Parameters->MacAddressLength = Core->MacAddressLength;
    RtlCopyMemory(Parameters->CurrentMacAddress, Core->CurrentMacAddress, Core->MacAddressLength);

    if (Core->RecvScaleCapabilities.Header.Type != 0)
        Parameters->RcvScaleCapabilities = &Core->RecvScaleCapabilities;

    Parameters->BoundIfNetluid = Adapter->Interface.NetLuid;
    Parameters->BoundIfIndex = Adapter->Interface.IfIndex;
    Parameters->LowestIfNetluid = Adapter->Interface.NetLuid;
    Parameters->LowestIfIndex = Adapter->Interface.IfIndex;

    Parameters->AccessType = Core->AccessType;
    Parameters->DirectionType = NET_IF_DIRECTION_SENDRECEIVE;
    Parameters->ConnectionType = Core->ConnectionType;
    Parameters->IfType = (Core->PhysicalMediumType == NdisPhysicalMediumNative802_11) ?
                         IF_TYPE_IEEE80211 : IF_TYPE_ETHERNET_CSMACD;
    Parameters->IfConnectorPresent = TRUE;

    Parameters->DataBackFillSize = Core->DataBackFillSize;
    Parameters->ContextBackFillSize = Core->ContextBackFillSize;
    Parameters->MacOptions = Core->MacOptions;
    Parameters->CompartmentId = NET_IF_COMPARTMENT_ID_PRIMARY;
}

/**
 * @brief
 * Offers an adapter to an NDIS 6 protocol through ProtocolBindAdapterEx. A
 * binding that came up starts paused, hears the adapter's state and is then
 * restarted if the adapter runs.
 *
 * @param[in] Protocol
 * The protocol.
 *
 * @param[in] Adapter
 * The adapter.
 *
 * @param[in] DeviceName
 * The name the protocol binds to.
 */
VOID
NTAPI
Pro6BindAdapter(
    _In_ PPROTOCOL_BINDING Protocol,
    _In_ PLOGICAL_ADAPTER Adapter,
    _In_ PNDIS_STRING DeviceName)
{
    PROTOCOL_BIND_CONTEXT Context;
    NDIS_BIND_PARAMETERS Parameters;
    UNICODE_STRING Section;
    PADAPTER_OPEN Open;
    NDIS_STATUS Status;

    Pro6AcquireBindLock();

    if (Pro6IsBound(Protocol, Adapter) ||
        Adapter->NdisMiniportBlock.PnPDeviceState != NdisPnPDeviceStarted ||
        Adapter->Core.State == CoreMiniportHalted)
    {
        goto Exit;
    }

    if (!NT_SUCCESS(Pro6BuildProtocolSection(Protocol, DeviceName, &Section)))
        goto Exit;

    Pro6FillBindParameters(Protocol, Adapter, DeviceName, &Section, &Parameters);

    RtlZeroMemory(&Context, sizeof(Context));
    Context.Protocol = Protocol;
    Context.Adapter = Adapter;
    Context.Thread = KeGetCurrentThread();
    KeInitializeEvent(&Context.Event, NotificationEvent, FALSE);
    Protocol->ActiveBind = &Context;

    Status = Protocol->Chars6.BindAdapterHandlerEx(Protocol->DriverContext, &Context, &Parameters);
    if (Status == NDIS_STATUS_PENDING)
    {
        KeWaitForSingleObject(&Context.Event, Executive, KernelMode, FALSE, NULL);
        Status = Context.Status;
    }

    Protocol->ActiveBind = NULL;
    ExFreePoolWithTag(Section.Buffer, NDIS_TAG);

    Open = Context.Open;
    if (Open == NULL)
    {
        if (Status == NDIS_STATUS_SUCCESS)
            NDIS_DbgPrint(MIN_TRACE, ("%wZ bound %wZ without opening it.\n", &Protocol->Chars.Name, DeviceName));
        goto Exit;
    }

    if (Status != NDIS_STATUS_SUCCESS)
    {
        NDIS_DbgPrint(MID_TRACE, ("%wZ did not bind %wZ (0x%x).\n", &Protocol->Chars.Name, DeviceName, Status));

        /* A failed bind should have closed what it opened */
        if (Pro6ReferenceIfOpen(Adapter, Open))
            Pro6ForceClose(Open);
        goto Exit;
    }

    Pro6SetState(Open, OpenStatePaused);
    Pro6IndicateInitialState(Open);

    if (Adapter->Core.State == CoreMiniportRunning)
        Pro6RestartOpen(Open);

Exit:
    Pro6ReleaseBindLock();
}

/* Unbinding. The bind lock is held for all of these. */

/* Unbinds an open the caller holds a reference on, and drops that reference */
static
VOID
Pro6UnbindOpen(
    _In_ PADAPTER_OPEN Open)
{
    PPROTOCOL_BINDING Protocol = Open->Protocol;
    PLOGICAL_ADAPTER Adapter = Open->Adapter;
    NDIS_HANDLE BindingContext = Open->ProtocolBindingContext;
    NDIS_UNBIND_WAIT Wait;
    NDIS_STATUS Status;

    Open->Unbinding = TRUE;

    /* A binding is paused before it is unbound */
    Pro6PauseOpen(Open);

    /* The protocol closes from its unbind and may wait for that, so no reference is held over it */
    Pro6DereferenceOpen(Open, 1);

    KeInitializeEvent(&Wait.Event, NotificationEvent, FALSE);
    Wait.Status = NDIS_STATUS_SUCCESS;

    Status = Protocol->Chars6.UnbindAdapterHandlerEx(&Wait, BindingContext);
    if (Status == NDIS_STATUS_PENDING)
    {
        KeWaitForSingleObject(&Wait.Event, Executive, KernelMode, FALSE, NULL);
        Status = Wait.Status;
    }

    if (Status != NDIS_STATUS_SUCCESS)
        NDIS_DbgPrint(MIN_TRACE, ("%wZ failed its unbind (0x%x).\n", &Protocol->Chars.Name, Status));

    /* Whatever it returned, the binding is gone once this is done */
    if (Pro6ReferenceIfOpen(Adapter, Open))
        Pro6ForceClose(Open);
}

/**
 * @brief
 * Unbinds every NDIS 6 protocol from an adapter that is stopping or going
 * away, and waits until none of their opens is left.
 *
 * @param[in] Adapter
 * The adapter.
 */
VOID
NTAPI
Pro6UnbindAdapterOpens(
    _In_ PLOGICAL_ADAPTER Adapter)
{
    PADAPTER_OPEN Open;
    PLIST_ENTRY Entry;
    KIRQL OldIrql;

    Pro6AcquireBindLock();

    for (;;)
    {
        Open = NULL;

        KeAcquireSpinLock(&Adapter->Core.OpenLock, &OldIrql);
        for (Entry = Adapter->Core.OpenList.Flink; Entry != &Adapter->Core.OpenList; Entry = Entry->Flink)
        {
            Open = CONTAINING_RECORD(Entry, ADAPTER_OPEN, AdapterLink);
            if (!Open->Unbinding)
            {
                Open->Unbinding = TRUE;
                Pro6ReferenceOpen(Open, 1);
                break;
            }
            Open = NULL;
        }
        KeReleaseSpinLock(&Adapter->Core.OpenLock, OldIrql);

        if (Open == NULL)
            break;

        Pro6UnbindOpen(Open);
    }

    Pro6ReleaseBindLock();

    /* Closes the protocols started themselves finish too */
    KeWaitForSingleObject(&Adapter->Core.OpensGone, Executive, KernelMode, FALSE, NULL);
}

static
VOID
NTAPI
Pro6UnbindWorker(
    _In_ PVOID Parameter)
{
    PADAPTER_OPEN Open = Parameter;
    BOOLEAN Unbind = FALSE;
    KIRQL OldIrql;

    Pro6AcquireBindLock();

    KeAcquireSpinLock(&Open->Adapter->Core.OpenLock, &OldIrql);
    if (!Open->Unbinding && Open->State != OpenStateClosing)
    {
        Open->Unbinding = TRUE;
        Unbind = TRUE;
    }
    KeReleaseSpinLock(&Open->Adapter->Core.OpenLock, OldIrql);

    if (Unbind)
        Pro6UnbindOpen(Open);
    else
        Pro6DereferenceOpen(Open, 1);

    Pro6ReleaseBindLock();
}

/**
 * @brief
 * A protocol asks for one of its bindings to be unbound.
 *
 * @param[in] NdisBindingHandle
 * The binding.
 *
 * @return
 * NDIS_STATUS_SUCCESS. ProtocolUnbindAdapterEx follows.
 */
_Use_decl_annotations_
NDIS_STATUS
NTAPI
NdisUnbindAdapter(
    NDIS_HANDLE NdisBindingHandle)
{
    PADAPTER_OPEN Open = NdisBindingHandle;

    /* The caller may hold the bind lock, so the unbind always runs on a worker */
    if (InterlockedExchange(&Open->UnbindQueued, 1) != 0)
        return NDIS_STATUS_SUCCESS;

    Pro6ReferenceOpen(Open, 1);
    ExQueueWorkItem(&Open->UnbindWorkItem, DelayedWorkQueue);

    return NDIS_STATUS_SUCCESS;
}

/**
 * @brief
 * Completes a ProtocolUnbindAdapterEx call that returned NDIS_STATUS_PENDING.
 *
 * @param[in] UnbindContext
 * The UnbindContext the call was given.
 */
_Use_decl_annotations_
VOID
NTAPI
NdisCompleteUnbindAdapterEx(
    NDIS_HANDLE UnbindContext)
{
    PNDIS_UNBIND_WAIT Wait = UnbindContext;

    Wait->Status = NDIS_STATUS_SUCCESS;
    KeSetEvent(&Wait->Event, IO_NO_INCREMENT, FALSE);
}

/* Registration */

static
NDIS_STATUS
Pro6ValidateCharacteristics(
    _In_ PNDIS_PROTOCOL_DRIVER_CHARACTERISTICS Characteristics)
{
    UCHAR Minor = Characteristics->MinorNdisVersion;
    ULONG i;

    if (Characteristics->MajorNdisVersion != 6)
        return NDIS_STATUS_BAD_VERSION;

    for (i = 0; i < RTL_NUMBER_OF(Pro6MinorVersions); i++)
    {
        if (Pro6MinorVersions[i] == Minor)
            break;
    }

    if (i == RTL_NUMBER_OF(Pro6MinorVersions))
        return NDIS_STATUS_BAD_VERSION;

    /* From 6.30 on the header has to say what it is, before that only its size counts */
    if (Minor >= 30)
    {
        if (Characteristics->Header.Type != NDIS_OBJECT_TYPE_PROTOCOL_DRIVER_CHARACTERISTICS ||
            Characteristics->Header.Revision < NDIS_PROTOCOL_DRIVER_CHARACTERISTICS_REVISION_2 ||
            Characteristics->Header.Size < NDIS_SIZEOF_PROTOCOL_DRIVER_CHARACTERISTICS_REVISION_2)
        {
            return NDIS_STATUS_BAD_CHARACTERISTICS;
        }
    }
    else if (Characteristics->Header.Size < NDIS_SIZEOF_PROTOCOL_DRIVER_CHARACTERISTICS_REVISION_1)
    {
        return NDIS_STATUS_BAD_CHARACTERISTICS;
    }

    if (Characteristics->BindAdapterHandlerEx == NULL ||
        Characteristics->UnbindAdapterHandlerEx == NULL ||
        Characteristics->OpenAdapterCompleteHandlerEx == NULL ||
        Characteristics->CloseAdapterCompleteHandlerEx == NULL ||
        Characteristics->NetPnPEventHandler == NULL ||
        Characteristics->SendNetBufferListsCompleteHandler == NULL ||
        Characteristics->ReceiveNetBufferListsHandler == NULL ||
        Characteristics->OidRequestCompleteHandler == NULL)
    {
        return NDIS_STATUS_BAD_CHARACTERISTICS;
    }

    if (Minor >= 89 && (Characteristics->Flags & ~PRO6_FLAGS_VALID_689))
        return STATUS_INVALID_PARAMETER;

    if (Minor >= 50 && Minor < 89 && (Characteristics->Flags & ~PRO6_FLAGS_VALID_650))
        return STATUS_INVALID_PARAMETER;

    return NDIS_STATUS_SUCCESS;
}

/**
 * @brief
 * Registers an NDIS 6 protocol driver and binds it to the adapters it is
 * configured for.
 *
 * @param[in] ProtocolDriverContext
 * Handed back to ProtocolBindAdapterEx and ProtocolSetOptions.
 *
 * @param[in] ProtocolCharacteristics
 * The protocol's version, name and entry points.
 *
 * @param[out] NdisProtocolHandle
 * The protocol's handle for NdisOpenAdapterEx and the other calls.
 *
 * @return
 * NDIS_STATUS_SUCCESS, or why the characteristics were refused.
 */
_Use_decl_annotations_
NDIS_STATUS
NTAPI
NdisRegisterProtocolDriver(
    NDIS_HANDLE ProtocolDriverContext,
    PNDIS_PROTOCOL_DRIVER_CHARACTERISTICS ProtocolCharacteristics,
    PNDIS_HANDLE NdisProtocolHandle)
{
    PPROTOCOL_BINDING Protocol;
    NDIS_STATUS Status;

    Status = Pro6ValidateCharacteristics(ProtocolCharacteristics);
    if (Status != NDIS_STATUS_SUCCESS)
    {
        NDIS_DbgPrint(MIN_TRACE, ("Refused protocol %wZ (0x%x).\n", &ProtocolCharacteristics->Name, Status));
        return Status;
    }

    Protocol = ExAllocatePoolWithTag(NonPagedPool,
                                     sizeof(*Protocol) + ProtocolCharacteristics->Name.Length,
                                     NDIS_TAG);
    if (Protocol == NULL)
        return NDIS_STATUS_RESOURCES;

    RtlZeroMemory(Protocol, sizeof(*Protocol));
    KeInitializeSpinLock(&Protocol->Lock);
    InitializeListHead(&Protocol->AdapterListHead);
    InitializeListHead(&Protocol->OpenListHead);
    Protocol->Ndis6 = TRUE;
    Protocol->DriverContext = ProtocolDriverContext;

    RtlCopyMemory(&Protocol->Chars6,
                  ProtocolCharacteristics,
                  min(ProtocolCharacteristics->Header.Size, sizeof(Protocol->Chars6)));

    /* Fields past what this version defines are not the protocol's */
    if (ProtocolCharacteristics->MinorNdisVersion == 0)
        Protocol->Chars6.DirectOidRequestCompleteHandler = NULL;
    if (ProtocolCharacteristics->MinorNdisVersion < 50)
        Protocol->Chars6.Flags &= PRO6_FLAGS_NDIS_OWNED;

    /* The bind code finds the upper case name in the NDIS 5 characteristics */
    Protocol->Chars.Name.Buffer = (PWCH)(Protocol + 1);
    Protocol->Chars.Name.MaximumLength = ProtocolCharacteristics->Name.Length;
    RtlUpcaseUnicodeString(&Protocol->Chars.Name, &ProtocolCharacteristics->Name, FALSE);
    Protocol->Chars6.Name = Protocol->Chars.Name;

    *NdisProtocolHandle = Protocol;

    if (Protocol->Chars6.SetOptionsHandler != NULL)
    {
        Status = Protocol->Chars6.SetOptionsHandler(Protocol, ProtocolDriverContext);
        if (Status != NDIS_STATUS_SUCCESS)
        {
            NDIS_DbgPrint(MIN_TRACE, ("ProtocolSetOptions failed (0x%x).\n", Status));
            *NdisProtocolHandle = NULL;
            ExFreePoolWithTag(Protocol, NDIS_TAG);
            return Status;
        }
    }

    ExInterlockedInsertTailList(&ProtocolListHead, &Protocol->ListEntry, &ProtocolListLock);

    ndisBindMiniportsToProtocol(&Status, Protocol);

    /* The protocol hears once that the first round of binds is over */
    Pro6DeliverPnPEvent(Protocol, NULL, NetEventBindsComplete, NULL, 0);

    return NDIS_STATUS_SUCCESS;
}

/**
 * @brief
 * Unbinds an NDIS 6 protocol from every adapter and forgets it.
 *
 * @param[in] NdisProtocolHandle
 * The protocol.
 */
_Use_decl_annotations_
VOID
NTAPI
NdisDeregisterProtocolDriver(
    NDIS_HANDLE NdisProtocolHandle)
{
    PPROTOCOL_BINDING Protocol = GET_PROTOCOL_BINDING(NdisProtocolHandle);
    LARGE_INTEGER Delay;
    PADAPTER_OPEN Open;
    PLIST_ENTRY Entry;
    BOOLEAN Empty;
    KIRQL OldIrql;

    /* No new binds once it is off the list */
    ExInterlockedRemoveEntryList(&Protocol->ListEntry, &ProtocolListLock);

    Pro6AcquireBindLock();

    for (;;)
    {
        Open = NULL;

        KeAcquireSpinLock(&Protocol->Lock, &OldIrql);
        for (Entry = Protocol->OpenListHead.Flink; Entry != &Protocol->OpenListHead; Entry = Entry->Flink)
        {
            Open = CONTAINING_RECORD(Entry, ADAPTER_OPEN, ProtocolLink);
            if (!Open->Unbinding && Open->State != OpenStateClosing)
            {
                Open->Unbinding = TRUE;
                Pro6ReferenceOpen(Open, 1);
                break;
            }
            Open = NULL;
        }
        KeReleaseSpinLock(&Protocol->Lock, OldIrql);

        if (Open == NULL)
            break;

        Pro6UnbindOpen(Open);
    }

    Pro6ReleaseBindLock();

    /* Opens still closing reference the protocol until they are done */
    Delay.QuadPart = -10 * 1000 * 10;
    for (;;)
    {
        KeAcquireSpinLock(&Protocol->Lock, &OldIrql);
        Empty = IsListEmpty(&Protocol->OpenListHead);
        KeReleaseSpinLock(&Protocol->Lock, OldIrql);

        if (Empty)
            break;

        KeDelayExecutionThread(KernelMode, FALSE, &Delay);
    }

    ExFreePoolWithTag(Protocol, NDIS_TAG);
}
