/*
 * PROJECT:     ReactOS WDI upper edge
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The data path API the WLAN miniport calls up into
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wdiwifi.h"

#define NDEBUG
#include <debug.h>

/* Frame metadata */

_Use_decl_annotations_
NDIS_STATUS
NTAPI
WdiCreateFrameLookaside(
    PWDI_ADAPTER Adapter)
{
    ULONG Size;

    Size = FIELD_OFFSET(WDI_FRAME, Metadata) + sizeof(WDI_FRAME_METADATA) + Adapter->FrameExtraSpace;
    Size = ALIGN_UP_BY(Size, 16);
    if (Adapter->FrameExtraSpace > MAXUSHORT || Size > MAXUSHORT)
    {
        DPRINT1("Frame metadata needs %lu extra bytes\n", Adapter->FrameExtraSpace);
        return STATUS_UNSUCCESSFUL;
    }

    Adapter->FrameSize = (USHORT)Size;
    ExInitializeNPagedLookasideList(&Adapter->FrameLookaside, NULL, NULL, 0, Size, WDI_TAG, 0);
    Adapter->FrameLookasideReady = TRUE;
    return NDIS_STATUS_SUCCESS;
}

_Use_decl_annotations_
VOID
NTAPI
WdiDeleteFrameLookaside(
    PWDI_ADAPTER Adapter)
{
    if (!Adapter->FrameLookasideReady)
        return;

    ExDeleteNPagedLookasideList(&Adapter->FrameLookaside);
    Adapter->FrameLookasideReady = FALSE;
}

static
PWDI_FRAME_METADATA
NTAPI
WdiAllocateFrameMetadata(
    _In_ NDIS_HANDLE NdisMiniportDataPathHandle)
{
    PWDI_ADAPTER Adapter = NdisMiniportDataPathHandle;
    PWDI_FRAME Frame;

    Frame = ExAllocateFromNPagedLookasideList(&Adapter->FrameLookaside);
    if (Frame == NULL)
    {
        DPRINT1("Out of frame metadata\n");
        return NULL;
    }

    RtlZeroMemory(Frame, Adapter->FrameSize);
    Frame->Size = Adapter->FrameSize;
    return &Frame->Metadata;
}

static
VOID
NTAPI
WdiFreeFrameMetadata(
    _In_ NDIS_HANDLE NdisMiniportDataPathHandle,
    _In_ PWDI_FRAME_METADATA WiFiFrameMetaData)
{
    PWDI_ADAPTER Adapter = NdisMiniportDataPathHandle;

    if (WiFiFrameMetaData == NULL)
        return;

    ExFreeToNPagedLookasideList(&Adapter->FrameLookaside,
                                CONTAINING_RECORD(WiFiFrameMetaData, WDI_FRAME, Metadata));
}

/* Send queue; frames wait here until the miniport pulls them with TxDequeue */

VOID
NTAPI
WdiInitializeSendQueue(
    _In_ PWDI_ADAPTER Adapter)
{
    KeInitializeSpinLock(&Adapter->TxLock);
    InitializeListHead(&Adapter->TxQueue);
    KeInitializeEvent(&Adapter->TxIdle, NotificationEvent, TRUE);
    Adapter->TxQueued = 0;
    Adapter->TxNextId = 0;
    RtlZeroMemory(Adapter->TxOutstanding, sizeof(Adapter->TxOutstanding));
}

/* The EtherType a converted frame carries sits in the SNAP right after the
   24 byte 802.11 header this edge builds */
static
UINT16
NTAPI
WdiFrameEthertype(
    _In_ PNET_BUFFER_LIST NetBufferList)
{
    PNET_BUFFER NetBuffer = NET_BUFFER_LIST_FIRST_NB(NetBufferList);
    UCHAR Storage[32];
    PUCHAR Data;

    if (NetBuffer == NULL)
        return 0;

    Data = NdisGetDataBuffer(NetBuffer, sizeof(Storage), Storage, 1, 0);
    if (Data == NULL)
        return 0;

    return (UINT16)((Data[30] << 8) | Data[31]);
}

static
VOID
NTAPI
WdiCompleteSend(
    _In_ PWDI_ADAPTER Adapter,
    _In_ PNET_BUFFER_LIST NetBufferList,
    _In_ NDIS_STATUS Status)
{
    NET_BUFFER_LIST_STATUS(NetBufferList) = Status;
    NET_BUFFER_LIST_NEXT_NBL(NetBufferList) = NULL;
    NdisMSendNetBufferListsComplete(Adapter->MiniportAdapterHandle,
                                    NetBufferList,
                                    KeGetCurrentIrql() == DISPATCH_LEVEL ?
                                    NDIS_SEND_COMPLETE_FLAGS_DISPATCH_LEVEL : 0);
}

static
VOID
NTAPI
WdiFinishPauseStep(
    _In_ PWDI_ADAPTER Adapter,
    _In_ WDI_PAUSE_STEP Step)
{
    NDIS_IO_WORKITEM_ROUTINE Resume = NULL;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Adapter->TxLock, &OldIrql);
    if (Adapter->PauseWaiting && Adapter->PauseStep == Step)
    {
        Adapter->PauseWaiting = FALSE;
        Resume = Adapter->ResumePause;
        Adapter->ResumePause = NULL;
    }
    KeReleaseSpinLock(&Adapter->TxLock, OldIrql);

    if (Resume)
        NdisQueueIoWorkItem(Adapter->StateWorkItem, Resume, Adapter);
}

static
VOID
NTAPI
WdiReleaseSend(
    _In_ PWDI_ADAPTER Adapter,
    _In_ PWDI_FRAME_METADATA Metadata,
    _In_ NDIS_STATUS Status)
{
    PNET_BUFFER_LIST Nbl = Metadata->pNBL;
    KIRQL OldIrql;
    BOOLEAN Drained;

    NET_BUFFER_LIST_NEXT_NBL(Nbl) = NULL;
    if (Adapter->DataHandlers.TxTargetDescInitHandler &&
        Adapter->DataHandlers.TxTargetDescDeInitHandler)
    {
        KeAcquireSpinLock(&Adapter->TxLock, &OldIrql);
        Adapter->DataHandlers.TxTargetDescDeInitHandler(Adapter->TalTxRx, Nbl);
        KeReleaseSpinLock(&Adapter->TxLock, OldIrql);
    }

    NET_BUFFER_LIST_MINIPORT_RESERVED(Nbl)[0] = NULL;
    NET_BUFFER_LIST_MINIPORT_RESERVED(Nbl)[1] = NULL;
    if (CONTAINING_RECORD(Metadata, WDI_FRAME, Metadata)->Injected)
    {
        WDI_TX_FRAME_STATUS Result = CONTAINING_RECORD(Metadata, WDI_FRAME, Metadata)->Result;

        WdiFreeFrameMetadata(Adapter, Metadata);
        if (Status != NDIS_STATUS_SUCCESS && Result == WDI_TxFrameStatus_Ok)
            Result = WDI_TxFrameStatus_Discard;
        Adapter->DataHandlers.TxTalSendCompleteHandler(Adapter->TalTxRx, Nbl, Result);
    }
    else
    {
        WdiFreeFrameMetadata(Adapter, Metadata);
        WdiCompleteSend(Adapter, Nbl, Status);
    }

    KeAcquireSpinLock(&Adapter->TxLock, &OldIrql);
    Adapter->TxOwned--;
    Drained = !Adapter->TxOwned && Adapter->PauseStep == WdiPauseDrain;
    KeReleaseSpinLock(&Adapter->TxLock, OldIrql);
    if (Drained)
        WdiFinishPauseStep(Adapter, WdiPauseDrain);
}

static
BOOLEAN
NTAPI
WdiTxPaused(
    _In_ PWDI_ADAPTER Adapter,
    _In_ WDI_EXTENDED_TID Tid)
{
    return (Adapter->TxPause[Tid] | Adapter->TxPeerPause[Tid]) != 0;
}

static
BOOLEAN
NTAPI
WdiTxMatches(
    _In_ PWDI_ADAPTER Adapter,
    _In_ PWDI_TX_METADATA Tx,
    _In_ WDI_PEER_ID PeerId,
    _In_ UINT32 Mask)
{
    return (PeerId == WDI_PEER_ANY || Tx->PeerID == PeerId) &&
           (Adapter->Caps.TxTargetPriorityQueueing || (Mask & (1UL << Tx->ExTID)));
}

/* TxDequeue has no queue argument. Keep a single send callback active per adapter. */
static
VOID
NTAPI
WdiScheduleSends(
    _In_ PWDI_ADAPTER Adapter)
{
    PWDI_FRAME_METADATA Metadata;
    PWDI_TX_METADATA Tx;
    PLIST_ENTRY Entry;
    WDI_PEER_ID Peer;
    WDI_EXTENDED_TID Tid;
    ULONG Progress;
    ULONG Active;
    USHORT Count;
    BOOLEAN Tal;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Adapter->TxLock, &OldIrql);
    if (Adapter->TxScheduling || Adapter->TxStopping || !Adapter->TxQueued)
    {
        KeReleaseSpinLock(&Adapter->TxLock, OldIrql);
        return;
    }

    Adapter->TxScheduling = TRUE;
    KeClearEvent(&Adapter->TxIdle);
    while (!Adapter->TxStopping && Adapter->TxQueued &&
           (!Adapter->MaxOutstandingTransfers || Adapter->TxTransfers < Adapter->MaxOutstandingTransfers))
    {
        Count = 0;
        Active = 0;
        Peer = WDI_PEER_ANY;
        Tid = WDI_EXT_TID_UNKNOWN;
        Tal = FALSE;

        for (Entry = Adapter->TxQueue.Flink; Entry != &Adapter->TxQueue; Entry = Entry->Flink)
        {
            Metadata = CONTAINING_RECORD(Entry, WDI_FRAME_METADATA, Linkage);
            Tx = &Metadata->u.txMetaData;
            if (WdiTxPaused(Adapter, Tx->ExTID))
                continue;

            if (!Active && !Adapter->Caps.TxTargetPriorityQueueing)
            {
                Peer = Tx->PeerID;
                Tid = Tx->ExTID;
                Tal = Tid >= 17 && Tid <= 24 && Adapter->DataHandlers.TxTalSendHandler;
            }
            Active++;
            if (Adapter->Caps.TxTargetPriorityQueueing || (Peer == Tx->PeerID && Tid == Tx->ExTID))
                Count++;
        }

        if (!Count)
            break;

        Adapter->TxPeer = Peer;
        Adapter->TxTid = Tid;
        Progress = Adapter->TxProgress;
        KeReleaseSpinLock(&Adapter->TxLock, OldIrql);

        if (Tal)
            Adapter->DataHandlers.TxTalSendHandler(Adapter->TalTxRx, Adapter->Ports[0].PortId,
                                                  Peer, Tid, Count, Active, FALSE);
        else
            Adapter->DataHandlers.TxDataSendHandler(Adapter->TalTxRx, Adapter->Ports[0].PortId,
                                                   Peer, Tid, Count, Active, FALSE);

        KeAcquireSpinLock(&Adapter->TxLock, &OldIrql);
        if (Progress == Adapter->TxProgress && !WdiTxPaused(Adapter, Tid))
            break;
    }

    Adapter->TxScheduling = FALSE;
    KeSetEvent(&Adapter->TxIdle, IO_NO_INCREMENT, FALSE);
    KeReleaseSpinLock(&Adapter->TxLock, OldIrql);
}

_Use_decl_annotations_
VOID
NTAPI
WdiStopSends(
    PWDI_ADAPTER Adapter)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&Adapter->TxLock, &OldIrql);
    Adapter->TxStopping = TRUE;
    KeReleaseSpinLock(&Adapter->TxLock, OldIrql);
    KeWaitForSingleObject(&Adapter->TxIdle, Executive, KernelMode, FALSE, NULL);
}

static
VOID
NTAPI
WdiSubmitFrames(
    _In_ PWDI_ADAPTER Adapter,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_opt_ PWDI_TX_METADATA Injection)
{
    PNET_BUFFER_LIST NetBufferList;
    PNET_BUFFER_LIST Next;
    PWDI_FRAME_METADATA Metadata;
    PWDI_FRAME Frame;
    KIRQL OldIrql;
    ULONG Id;
    NDIS_STATUS Status;

    for (NetBufferList = NetBufferLists; NetBufferList != NULL; NetBufferList = Next)
    {
        Next = NET_BUFFER_LIST_NEXT_NBL(NetBufferList);
        NET_BUFFER_LIST_NEXT_NBL(NetBufferList) = NULL;

        Status = NDIS_STATUS_RESOURCES;
        Metadata = WdiAllocateFrameMetadata(Adapter);
        if (!Metadata)
            goto Fail;

        Metadata->pNBL = NetBufferList;
        Frame = CONTAINING_RECORD(Metadata, WDI_FRAME, Metadata);
        Frame->Injected = Injection != NULL;
        if (Injection)
        {
            Metadata->u.txMetaData = *Injection;
        }
        else
        {
            Metadata->u.txMetaData.PortID = Adapter->Ports[0].PortId;
            Metadata->u.txMetaData.IsUnicast = TRUE;
            Metadata->u.txMetaData.Ethertype = WdiFrameEthertype(NetBufferList);
            if (Metadata->u.txMetaData.Ethertype == WDI_EAPOL_ETHERTYPE)
                Metadata->u.txMetaData.ExemptionAction = WDI_EXEMPT_ON_KEY_MAPPING_KEY_UNAVAILABLE;
        }
        Metadata->u.txMetaData.bTxCompleteRequired = TRUE;

        KeAcquireSpinLock(&Adapter->TxLock, &OldIrql);
        if (Adapter->TxStopping)
        {
            Status = NDIS_STATUS_PAUSED;
            goto Reject;
        }

        if (!Adapter->DataHandlers.TxDataSendHandler ||
            !Adapter->Ports[0].InUse || Metadata->u.txMetaData.PortID != Adapter->Ports[0].PortId ||
            Metadata->u.txMetaData.ExTID >= RTL_NUMBER_OF(Adapter->TxPause))
        {
            Status = NDIS_STATUS_INVALID_STATE;
            goto Reject;
        }

        if (Adapter->Caps.TxTargetPriorityQueueing)
        {
            Metadata->u.txMetaData.PeerID = WDI_PEER_ANY;
            Metadata->u.txMetaData.ExTID = WDI_EXT_TID_UNKNOWN;
        }
        else if (!Injection)
        {
            if (!Adapter->StationPeerValid)
            {
                Status = NDIS_STATUS_MEDIA_DISCONNECTED;
                goto Reject;
            }
            Metadata->u.txMetaData.PeerID = Adapter->StationPeerId;
        }
        else if (Injection->PeerID != WDI_PEER_ANY &&
                 (!Adapter->StationPeerValid || Injection->PeerID != Adapter->StationPeerId))
        {
            Status = NDIS_STATUS_INVALID_DATA;
            goto Reject;
        }

        for (Id = 0; Id < WDI_MAX_TX_FRAMES; Id++)
        {
            ULONG Slot = (Adapter->TxNextId + Id) % WDI_MAX_TX_FRAMES;
            if (!Adapter->TxOutstanding[Slot])
            {
                Adapter->TxOutstanding[Slot] = Metadata;
                Metadata->FrameID = (WDI_FRAME_ID)Slot;
                Adapter->TxNextId = (Slot + 1) % WDI_MAX_TX_FRAMES;
                break;
            }
        }

        if (Id == WDI_MAX_TX_FRAMES)
            goto Reject;

        NET_BUFFER_LIST_MINIPORT_RESERVED(NetBufferList)[0] = Metadata;
        NET_BUFFER_LIST_MINIPORT_RESERVED(NetBufferList)[1] = NULL;
        if (Adapter->DataHandlers.TxTargetDescInitHandler)
        {
            Status = NDIS_STATUS_FAILURE;
            Adapter->DataHandlers.TxTargetDescInitHandler(Adapter->TalTxRx, NetBufferList, &Status);
            if (Status != NDIS_STATUS_SUCCESS)
            {
                Adapter->TxOutstanding[Metadata->FrameID] = NULL;
                NET_BUFFER_LIST_MINIPORT_RESERVED(NetBufferList)[0] = NULL;
                NET_BUFFER_LIST_MINIPORT_RESERVED(NetBufferList)[1] = NULL;
                goto Reject;
            }
        }

        Adapter->TxOwned++;
        Frame->Order = Adapter->TxOrder++;
        InsertTailList(&Adapter->TxQueue, &Metadata->Linkage);
        Adapter->TxQueued++;
        KeReleaseSpinLock(&Adapter->TxLock, OldIrql);
        continue;

Reject:
        KeReleaseSpinLock(&Adapter->TxLock, OldIrql);
        WdiFreeFrameMetadata(Adapter, Metadata);
Fail:
        if (Injection)
            Adapter->DataHandlers.TxTalSendCompleteHandler(Adapter->TalTxRx, NetBufferList,
                                                          WDI_TxFrameStatus_TransferFailed);
        else
            WdiCompleteSend(Adapter, NetBufferList, Status);
    }

    WdiScheduleSends(Adapter);
}

_Use_decl_annotations_
VOID
NTAPI
WdiQueueSend(
    PWDI_ADAPTER Adapter,
    PNET_BUFFER_LIST NetBufferLists,
    ULONG SendFlags)
{
    UNREFERENCED_PARAMETER(SendFlags);

    WdiSubmitFrames(Adapter, NetBufferLists, NULL);
}

_Use_decl_annotations_
VOID
NTAPI
WdiCancelSends(
    PWDI_ADAPTER Adapter,
    PVOID CancelId)
{
    LIST_ENTRY Cancelled;
    PLIST_ENTRY Entry;
    PLIST_ENTRY Next;
    PWDI_FRAME_METADATA Metadata;
    KIRQL OldIrql;

    InitializeListHead(&Cancelled);
    KeAcquireSpinLock(&Adapter->TxLock, &OldIrql);
    for (Entry = Adapter->TxQueue.Flink; Entry != &Adapter->TxQueue; Entry = Next)
    {
        Next = Entry->Flink;
        Metadata = CONTAINING_RECORD(Entry, WDI_FRAME_METADATA, Linkage);
        if (CONTAINING_RECORD(Metadata, WDI_FRAME, Metadata)->Injected ||
            NDIS_GET_NET_BUFFER_LIST_CANCEL_ID(Metadata->pNBL) != CancelId)
        {
            continue;
        }

        RemoveEntryList(Entry);
        InsertTailList(&Cancelled, Entry);
        Adapter->TxOutstanding[Metadata->FrameID] = NULL;
        Adapter->TxQueued--;
    }
    KeReleaseSpinLock(&Adapter->TxLock, OldIrql);

    while (!IsListEmpty(&Cancelled))
    {
        Entry = RemoveHeadList(&Cancelled);
        Metadata = CONTAINING_RECORD(Entry, WDI_FRAME_METADATA, Linkage);
        WdiReleaseSend(Adapter, Metadata, NDIS_STATUS_SEND_ABORTED);
    }
}

static
VOID
NTAPI
WdiDrainQueuedSends(
    _In_ PWDI_ADAPTER Adapter,
    _In_ NDIS_STATUS Status)
{
    PWDI_FRAME_METADATA Metadata;
    PLIST_ENTRY Entry;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Adapter->TxLock, &OldIrql);
    while (!IsListEmpty(&Adapter->TxQueue))
    {
        Entry = RemoveHeadList(&Adapter->TxQueue);
        Metadata = CONTAINING_RECORD(Entry, WDI_FRAME_METADATA, Linkage);
        Adapter->TxOutstanding[Metadata->FrameID] = NULL;
        Adapter->TxQueued--;

        KeReleaseSpinLock(&Adapter->TxLock, OldIrql);
        WdiReleaseSend(Adapter, Metadata, Status);
        KeAcquireSpinLock(&Adapter->TxLock, &OldIrql);
    }

    KeReleaseSpinLock(&Adapter->TxLock, OldIrql);
}

/* The caller has stopped the TAL and owns all remaining frames. */
_Use_decl_annotations_
VOID
NTAPI
WdiFlushSends(
    PWDI_ADAPTER Adapter,
    NDIS_STATUS Status)
{
    PWDI_FRAME_METADATA Metadata;
    KIRQL OldIrql;
    ULONG Id;

    WdiDrainQueuedSends(Adapter, Status);
    KeAcquireSpinLock(&Adapter->TxLock, &OldIrql);
    for (Id = 0; Id < WDI_MAX_TX_FRAMES; Id++)
    {
        Metadata = Adapter->TxOutstanding[Id];
        if (Metadata == NULL)
            continue;

        Adapter->TxOutstanding[Id] = NULL;
        if (!CONTAINING_RECORD(Metadata, WDI_FRAME, Metadata)->Transferred)
            Adapter->TxTransfers--;
        KeReleaseSpinLock(&Adapter->TxLock, OldIrql);
        WdiReleaseSend(Adapter, Metadata, Status);
        KeAcquireSpinLock(&Adapter->TxLock, &OldIrql);
    }

    KeReleaseSpinLock(&Adapter->TxLock, OldIrql);
}

_Use_decl_annotations_
BOOLEAN
NTAPI
WdiPauseDataPath(
    PWDI_ADAPTER Adapter,
    NDIS_IO_WORKITEM_ROUTINE Resume)
{
    NDIS_STATUS Status;
    KIRQL OldIrql;

    if (Adapter->PauseStep == WdiPauseIdle)
    {
        WdiStopSends(Adapter);
        WdiDrainQueuedSends(Adapter, NDIS_STATUS_PAUSED);
    }

    KeAcquireSpinLock(&Adapter->TxLock, &OldIrql);
    while (Adapter->PauseStep != WdiPauseDrain)
    {
        Adapter->PauseStep++;
        Adapter->PauseWaiting = TRUE;
        Status = NDIS_STATUS_SUCCESS;
        if (Adapter->PauseStep == WdiPauseDrain)
        {
            if (Adapter->TxOwned)
                Status = NDIS_STATUS_PENDING;
        }
        else
        {
            KeReleaseSpinLock(&Adapter->TxLock, OldIrql);
            switch (Adapter->PauseStep)
            {
                case WdiPauseAbort:
                    if (Adapter->DataHandlers.TxAbortHandler)
                    {
                        Adapter->DataHandlers.TxAbortHandler(Adapter->TalTxRx, WDI_PORT_ANY, WDI_PEER_ANY,
                                                             &Status);
                    }
                    break;

                case WdiPauseStop:
                    if (Adapter->DataHandlers.RxStopHandler)
                    {
                        Adapter->DataHandlers.RxStopHandler(Adapter->TalTxRx, WDI_PORT_ANY, &Status);
                        Adapter->RxStopped = Status == NDIS_STATUS_SUCCESS || Status == NDIS_STATUS_PENDING;
                    }
                    break;

                case WdiPauseFlush:
                    if (Adapter->RxStopped && Adapter->DataHandlers.RxFlushHandler)
                    {
                        Status = NDIS_STATUS_PENDING;
                        Adapter->DataHandlers.RxFlushHandler(Adapter->TalTxRx, WDI_PORT_ANY);
                    }
                    break;

                default:
                    break;
            }
            KeAcquireSpinLock(&Adapter->TxLock, &OldIrql);
        }

        /* A confirmation may already have arrived from inside the callback. */
        if (Status == NDIS_STATUS_PENDING && Adapter->PauseWaiting)
        {
            Adapter->ResumePause = Resume;
            KeReleaseSpinLock(&Adapter->TxLock, OldIrql);
            return FALSE;
        }
        Adapter->PauseWaiting = FALSE;
    }

    Adapter->PauseStep = WdiPauseIdle;
    KeReleaseSpinLock(&Adapter->TxLock, OldIrql);
    return TRUE;
}

_Use_decl_annotations_
VOID
NTAPI
WdiRestartDataPath(
    PWDI_ADAPTER Adapter)
{
    KIRQL OldIrql;

    if (Adapter->RxStopped && Adapter->DataHandlers.RxRestartHandler)
        Adapter->DataHandlers.RxRestartHandler(Adapter->TalTxRx, WDI_PORT_ANY);

    Adapter->RxStopped = FALSE;
    KeAcquireSpinLock(&Adapter->TxLock, &OldIrql);
    Adapter->TxStopping = FALSE;
    KeReleaseSpinLock(&Adapter->TxLock, OldIrql);
}

/* Transmit indications from the miniport pulling and finishing frames */

static
PNET_BUFFER_LIST
NTAPI
WdiTakeFrames(
    _In_ PWDI_ADAPTER Adapter,
    _In_ WDI_PEER_ID Peer,
    _In_ UINT32 Mask,
    _In_ BOOLEAN Paused,
    _In_ UINT32 Quantum,
    _In_ UINT8 MaxNumFrames,
    _In_ UINT16 Credit)
{
    PWDI_FRAME_METADATA Metadata;
    PWDI_TX_METADATA Tx;
    PNET_BUFFER_LIST Head = NULL;
    PNET_BUFFER_LIST *Tail = &Head;
    PLIST_ENTRY Entry;
    PLIST_ENTRY Next;
    PNET_BUFFER NetBuffer;
    ULONG Taken = 0;
    ULONG Bytes;

    for (Entry = Adapter->TxQueue.Flink; Entry != &Adapter->TxQueue; Entry = Next)
    {
        if (Adapter->TxStopping ||
            (MaxNumFrames != WDI_TX_MAX_FRAME_COUNT_INVALID && Taken >= MaxNumFrames) ||
            (Adapter->MaxOutstandingTransfers && Adapter->TxTransfers >= Adapter->MaxOutstandingTransfers))
        {
            break;
        }

        Next = Entry->Flink;
        Metadata = CONTAINING_RECORD(Entry, WDI_FRAME_METADATA, Linkage);
        Tx = &Metadata->u.txMetaData;
        if (!WdiTxMatches(Adapter, Tx, Peer, Mask) || WdiTxPaused(Adapter, Tx->ExTID) != Paused)
            continue;

        if (Credit != WDI_TX_CREDIT_INVALID && Tx->TxCost > Credit)
            break;

        if (Quantum != WDI_QUANTUM_INVALID)
        {
            Bytes = 0;
            for (NetBuffer = NET_BUFFER_LIST_FIRST_NB(Metadata->pNBL);
                 NetBuffer;
                 NetBuffer = NET_BUFFER_NEXT_NB(NetBuffer))
            {
                if (NET_BUFFER_DATA_LENGTH(NetBuffer) > Quantum - Bytes)
                    return Head;

                Bytes += NET_BUFFER_DATA_LENGTH(NetBuffer);
            }
            Quantum -= Bytes;
        }
        if (Credit != WDI_TX_CREDIT_INVALID)
            Credit -= Tx->TxCost;

        RemoveEntryList(Entry);
        Adapter->TxQueued--;
        Adapter->TxTransfers++;
        Adapter->TxProgress++;
        CONTAINING_RECORD(Metadata, WDI_FRAME, Metadata)->Dequeued = TRUE;
        *Tail = Metadata->pNBL;
        Tail = &NET_BUFFER_LIST_NEXT_NBL(Metadata->pNBL);
        *Tail = NULL;
        Taken++;
    }

    return Head;
}

static
VOID
NTAPI
WdiTxDequeue(
    _In_ NDIS_HANDLE NdisMiniportDataPathHandle,
    _In_ UINT32 Quantum,
    _In_ UINT8 MaxNumFrames,
    _In_ UINT16 Credit,
    _Out_ PNET_BUFFER_LIST *NetBufferList)
{
    PWDI_ADAPTER Adapter = NdisMiniportDataPathHandle;
    KIRQL OldIrql;

    *NetBufferList = NULL;
    KeAcquireSpinLock(&Adapter->TxLock, &OldIrql);
    if (Adapter->TxScheduling)
    {
        *NetBufferList = WdiTakeFrames(Adapter, Adapter->TxPeer, 1UL << Adapter->TxTid,
                                       FALSE, Quantum, MaxNumFrames, Credit);
    }
    KeReleaseSpinLock(&Adapter->TxLock, OldIrql);
}

static
UINT32
NTAPI
WdiPendingTids(
    _In_ PWDI_ADAPTER Adapter,
    _In_ WDI_PEER_ID Peer)
{
    PWDI_FRAME_METADATA Metadata;
    ULONG Mask = 0;
    ULONG Id;

    for (Id = 0; Id < WDI_MAX_TX_FRAMES; Id++)
    {
        Metadata = Adapter->TxOutstanding[Id];
        if (Metadata && Metadata->u.txMetaData.PeerID == Peer &&
            CONTAINING_RECORD(Metadata, WDI_FRAME, Metadata)->Dequeued)
        {
            Mask |= 1UL << Metadata->u.txMetaData.ExTID;
        }
    }
    return Mask;
}

static
VOID
NTAPI
WdiRequeueFrame(
    _In_ PWDI_ADAPTER Adapter,
    _In_ PWDI_FRAME Frame)
{
    PLIST_ENTRY Entry;
    PWDI_FRAME_METADATA Other;

    Frame->Dequeued = FALSE;
    Frame->Sent = FALSE;
    Frame->Transferred = FALSE;
    Frame->Postponed = FALSE;
    Frame->Result = WDI_TxFrameStatus_Ok;

    for (Entry = Adapter->TxQueue.Flink; Entry != &Adapter->TxQueue; Entry = Entry->Flink)
    {
        Other = CONTAINING_RECORD(Entry, WDI_FRAME_METADATA, Linkage);
        if ((LONG)(CONTAINING_RECORD(Other, WDI_FRAME, Metadata)->Order - Frame->Order) > 0)
            break;
    }

    InsertTailList(Entry, &Frame->Metadata.Linkage);
    Adapter->TxQueued++;
}

static
VOID
NTAPI
WdiRecordCompletion(
    _In_ PWDI_ADAPTER Adapter,
    _In_ WDI_FRAME_ID FrameId,
    _In_opt_ PNET_BUFFER_LIST Transfer,
    _In_ WDI_TX_FRAME_STATUS Result,
    _In_opt_ PWDI_TX_COMPLETE_DATA Data)
{
    PWDI_FRAME_METADATA Metadata;
    PWDI_FRAME Frame;
    PWDI_TX_METADATA Tx;
    NDIS_STATUS Status;
    WDI_PEER_ID Peer;
    UINT32 Ready = 0;
    BOOLEAN Deleted = FALSE;
    KIRQL OldIrql;

    if (FrameId >= WDI_MAX_TX_FRAMES)
        return;

    KeAcquireSpinLock(&Adapter->TxLock, &OldIrql);
    Metadata = Adapter->TxOutstanding[FrameId];
    if (!Metadata || (Transfer && Metadata->pNBL != Transfer))
        goto Unlock;

    Frame = CONTAINING_RECORD(Metadata, WDI_FRAME, Metadata);
    if (!Frame->Dequeued || (Transfer ? Frame->Transferred : Frame->Sent))
        goto Unlock;

    Tx = &Metadata->u.txMetaData;
    Peer = Tx->PeerID;
    if (!Transfer && Result == WDI_TxFrameStatus_SendPostponed &&
        !Adapter->Caps.TxTargetPriorityQueueing && Adapter->StationPeerValid && Peer == Adapter->StationPeerId)
    {
        Frame->Postponed = TRUE;
        Adapter->TxPeerPause[Tx->ExTID] |= WDI_TX_PAUSE_REASON_PS;
        if (Data)
        {
            Tx->SeqCtl = Data->SeqCtl;
            Tx->PnLength = Data->PnLength;
            Tx->MpduPn = Data->MpduPN;
            Tx->ReplayIHVReserved0 = Data->ReplayIHVReserved0;
            Tx->ReplayIHVReserved1 = Data->ReplayIHVReserved1;
        }
    }
    else if (Result != WDI_TxFrameStatus_Ok)
    {
        Frame->SendFailed = TRUE;
        Frame->Result = Result;
    }

    if (Transfer)
    {
        Frame->Transferred = TRUE;
        Adapter->TxTransfers--;
        if (Frame->SendFailed || !Tx->bTxCompleteRequired)
            Frame->Sent = TRUE;
    }
    else
    {
        Frame->Sent = TRUE;
    }

    if (!Frame->Transferred || !Frame->Sent)
        goto Unlock;

    if (Frame->Postponed && !Frame->SendFailed && !Adapter->TxStopping &&
        Adapter->StationPeerValid && Peer == Adapter->StationPeerId)
    {
        WdiRequeueFrame(Adapter, Frame);
        Metadata = NULL;
    }
    else
    {
        Adapter->TxOutstanding[FrameId] = NULL;
    }

    if (Adapter->DataHandlers.TxTalQueueInOrderHandler && Adapter->StationPeerValid &&
        Peer == Adapter->StationPeerId &&
        ((Adapter->TxPeerPause[Tx->ExTID] | Adapter->TxPause[Tx->ExTID]) & WDI_TX_PAUSE_REASON_PS))
    {
        Ready = (1UL << Tx->ExTID) & ~WdiPendingTids(Adapter, Peer);
    }

    if (Adapter->PeerDeletePending && Peer == Adapter->DeletingPeerId && !WdiPendingTids(Adapter, Peer))
    {
        Adapter->PeerDeletePending = FALSE;
        Deleted = TRUE;
    }

    Status = Frame->SendFailed || Frame->Postponed ? NDIS_STATUS_FAILURE : NDIS_STATUS_SUCCESS;
    KeReleaseSpinLock(&Adapter->TxLock, OldIrql);

    if (Metadata)
        WdiReleaseSend(Adapter, Metadata, Status);
    if (Deleted)
        Adapter->DataHandlers.TalTxRxPeerDeleteConfirmHandler(Adapter->TalTxRx, Adapter->Ports[0].PortId, Peer);
    else if (Ready)
        Adapter->DataHandlers.TxTalQueueInOrderHandler(Adapter->TalTxRx, Peer, Ready);
    return;

Unlock:
    KeReleaseSpinLock(&Adapter->TxLock, OldIrql);
}

static
VOID
NTAPI
WdiTxTransferComplete(
    _In_ NDIS_HANDLE NdisMiniportDataPathHandle,
    _In_ WDI_TX_FRAME_STATUS WifiTxFrameStatus,
    _In_ PNET_BUFFER_LIST NetBufferList)
{
    PWDI_ADAPTER Adapter = NdisMiniportDataPathHandle;
    PNET_BUFFER_LIST Next;
    PWDI_FRAME_METADATA Metadata;

    for (; NetBufferList; NetBufferList = Next)
    {
        Next = NET_BUFFER_LIST_NEXT_NBL(NetBufferList);
        Metadata = NET_BUFFER_LIST_MINIPORT_RESERVED(NetBufferList)[0];
        if (Metadata)
            WdiRecordCompletion(Adapter, Metadata->FrameID, NetBufferList, WifiTxFrameStatus, NULL);
    }
    WdiScheduleSends(Adapter);
}

static
VOID
NTAPI
WdiTxSendComplete(
    _In_ NDIS_HANDLE NdisMiniportDataPathHandle,
    _In_ WDI_TX_FRAME_STATUS WifiTxFrameStatus,
    _In_ UINT16 NumCompletedSends,
    _In_reads_(NumCompletedSends) WDI_FRAME_ID *WifiTxFrameIdList,
    _In_reads_opt_(NumCompletedSends) WDI_TX_COMPLETE_DATA *WifiTxCompleteList)
{
    PWDI_ADAPTER Adapter = NdisMiniportDataPathHandle;
    UINT16 i;

    for (i = 0; i < NumCompletedSends; i++)
    {
        WdiRecordCompletion(Adapter, WifiTxFrameIdList[i], NULL, WifiTxFrameStatus,
                            WifiTxCompleteList ? &WifiTxCompleteList[i] : NULL);
    }
}

static
BOOLEAN
NTAPI
WdiValidQueue(
    _In_ PWDI_ADAPTER Adapter,
    _In_ WDI_PORT_ID Port,
    _In_ WDI_PEER_ID Peer)
{
    return Adapter->Ports[0].InUse &&
           (Port == WDI_PORT_ANY || Port == Adapter->Ports[0].PortId) &&
           (Peer == WDI_PEER_ANY || (!Adapter->Caps.TxTargetPriorityQueueing &&
            Adapter->StationPeerValid && Peer == Adapter->StationPeerId));
}

static
VOID
NTAPI
WdiTxQueryRaTidState(
    _In_ NDIS_HANDLE NdisMiniportDataPathHandle,
    _In_ WDI_PORT_ID PortId,
    _In_ WDI_PEER_ID PeerId,
    _In_ WDI_EXTENDED_TID ExTid,
    _Out_ NDIS_STATUS *WifiStatus,
    _Out_ PUINT16 QueueLength)
{
    PWDI_ADAPTER Adapter = NdisMiniportDataPathHandle;
    PWDI_FRAME_METADATA Metadata;
    PLIST_ENTRY Entry;
    KIRQL OldIrql;

    *WifiStatus = NDIS_STATUS_INVALID_DATA;
    *QueueLength = 0;
    KeAcquireSpinLock(&Adapter->TxLock, &OldIrql);
    if (WdiValidQueue(Adapter, PortId, PeerId) && ExTid < RTL_NUMBER_OF(Adapter->TxPause))
    {
        *WifiStatus = NDIS_STATUS_SUCCESS;
        for (Entry = Adapter->TxQueue.Flink; Entry != &Adapter->TxQueue; Entry = Entry->Flink)
        {
            Metadata = CONTAINING_RECORD(Entry, WDI_FRAME_METADATA, Linkage);
            if (WdiTxMatches(Adapter, &Metadata->u.txMetaData, PeerId, 1UL << ExTid))
                (*QueueLength)++;
        }
    }
    KeReleaseSpinLock(&Adapter->TxLock, OldIrql);
}

static
VOID
NTAPI
WdiSetTxPause(
    _In_ PWDI_ADAPTER Adapter,
    _In_ WDI_PORT_ID PortId,
    _In_ WDI_PEER_ID PeerId,
    _In_ UINT32 Mask,
    _In_ WDI_TX_PAUSE_REASON Reason,
    _In_ BOOLEAN Pause)
{
    ULONG Tid;
    PULONG Reasons;
    UINT32 Ready = 0;
    ULONG Old;
    BOOLEAN Restart = FALSE;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Adapter->TxLock, &OldIrql);
    if (WdiValidQueue(Adapter, PortId, PeerId))
    {
        if (Adapter->Caps.TxTargetPriorityQueueing)
            Mask = 1UL << WDI_EXT_TID_UNKNOWN;

        Reasons = PeerId == WDI_PEER_ANY ? Adapter->TxPause : Adapter->TxPeerPause;
        for (Tid = 0; Tid < RTL_NUMBER_OF(Adapter->TxPause); Tid++)
        {
            if (!(Mask & (1UL << Tid)))
                continue;

            Old = Reasons[Tid];
            Reasons[Tid] = Pause ? Old | Reason : Old & ~Reason;
            if (Old == Reasons[Tid])
                continue;

            if (!WdiTxPaused(Adapter, (WDI_EXTENDED_TID)Tid))
                Restart = TRUE;
            if (!(Old & WDI_TX_PAUSE_REASON_PS) && (Reasons[Tid] & WDI_TX_PAUSE_REASON_PS))
                Ready |= 1UL << Tid;
        }

        if (Ready)
        {
            if (PeerId == WDI_PEER_ANY)
                PeerId = Adapter->StationPeerId;
            Ready &= ~WdiPendingTids(Adapter, PeerId);
        }
    }
    KeReleaseSpinLock(&Adapter->TxLock, OldIrql);

    if (Ready && Adapter->DataHandlers.TxTalQueueInOrderHandler)
        Adapter->DataHandlers.TxTalQueueInOrderHandler(Adapter->TalTxRx, PeerId, Ready);
    if (Restart)
        WdiScheduleSends(Adapter);
}

static
VOID
NTAPI
WdiTxSendPause(
    _In_ NDIS_HANDLE NdisMiniportDataPathHandle,
    _In_ WDI_PORT_ID PortId,
    _In_ WDI_PEER_ID PeerId,
    _In_ UINT32 ExTidBitmask,
    _In_ WDI_TX_PAUSE_REASON TxPauseReason)
{
    WdiSetTxPause(NdisMiniportDataPathHandle, PortId, PeerId, ExTidBitmask, TxPauseReason, TRUE);
}

static
VOID
NTAPI
WdiTxSendRestart(
    _In_ NDIS_HANDLE NdisMiniportDataPathHandle,
    _In_ WDI_PORT_ID PortId,
    _In_ WDI_PEER_ID PeerId,
    _In_ UINT32 ExTidBitmask,
    _In_ WDI_TX_PAUSE_REASON TxRestartReason)
{
    WdiSetTxPause(NdisMiniportDataPathHandle, PortId, PeerId, ExTidBitmask, TxRestartReason, FALSE);
}

static
VOID
NTAPI
WdiTxReleaseFrames(
    _In_ NDIS_HANDLE NdisMiniportDataPathHandle,
    _In_ WDI_PORT_ID PortId,
    _In_ WDI_PEER_ID PeerId,
    _In_ UINT32 ExTidBitmask,
    _In_ UINT8 MaxNumFrames,
    _In_ UINT16 Credit,
    _Out_ PNET_BUFFER_LIST *NetBufferList)
{
    PWDI_ADAPTER Adapter = NdisMiniportDataPathHandle;
    KIRQL OldIrql;

    *NetBufferList = NULL;
    KeAcquireSpinLock(&Adapter->TxLock, &OldIrql);
    if (!Adapter->Caps.TxTargetPriorityQueueing && WdiValidQueue(Adapter, PortId, PeerId))
    {
        *NetBufferList = WdiTakeFrames(Adapter, PeerId, ExTidBitmask, TRUE, WDI_QUANTUM_INVALID,
                                       MaxNumFrames, Credit);
    }
    KeReleaseSpinLock(&Adapter->TxLock, OldIrql);
}

static
VOID
NTAPI
WdiTxInjectFrame(
    _In_ NDIS_HANDLE NdisMiniportDataPathHandle,
    _In_ WDI_PORT_ID PortId,
    _In_ WDI_PEER_ID PeerId,
    _In_ WDI_EXTENDED_TID ExTid,
    _In_ PNET_BUFFER_LIST NetBufferList,
    _In_ BOOLEAN bIsUnicast,
    _In_ BOOLEAN bUseLegacyRates,
    _In_ UINT16 Ethertype,
    _In_ WDI_EXEMPTION_ACTION_TYPE ExemptionAction)
{
    PWDI_ADAPTER Adapter = NdisMiniportDataPathHandle;
    WDI_TX_METADATA Tx = {0};

    if (!Adapter->DataHandlers.TxTalSendCompleteHandler)
        return;

    Tx.PortID = PortId;
    Tx.PeerID = PeerId;
    Tx.ExTID = ExTid;
    Tx.IsUnicast = bIsUnicast;
    Tx.bAllowLegacyRates = bUseLegacyRates;
    Tx.Ethertype = Ethertype;
    Tx.ExemptionAction = ExemptionAction;
    WdiSubmitFrames(Adapter, NetBufferList, &Tx);
}

static
VOID
NTAPI
WdiTxAbortConfirm(
    _In_ NDIS_HANDLE NdisMiniportDataPathHandle)
{
    WdiFinishPauseStep(NdisMiniportDataPathHandle, WdiPauseAbort);
}

static
VOID
NTAPI
WdiTxQuerySuspectFrameCompleteStatus(
    _In_ NDIS_HANDLE NdisMiniportDataPathHandle,
    _In_ UINT64 SuspectFrameContext,
    _In_ PNET_BUFFER_LIST NetBufferList,
    _Out_ BOOLEAN *IsTransferCompleteNeeded,
    _Out_ BOOLEAN *IsSendCompleteNeeded,
    _Out_ NDIS_STATUS *WifiStatus)
{
    PWDI_ADAPTER Adapter = NdisMiniportDataPathHandle;
    PWDI_FRAME_METADATA Metadata;
    PWDI_FRAME Frame;
    KIRQL OldIrql;
    ULONG Id;

    UNREFERENCED_PARAMETER(SuspectFrameContext);

    *IsTransferCompleteNeeded = FALSE;
    *IsSendCompleteNeeded = FALSE;
    *WifiStatus = NDIS_STATUS_INVALID_DATA;

    KeAcquireSpinLock(&Adapter->TxLock, &OldIrql);
    for (Id = 0; Id < WDI_MAX_TX_FRAMES; Id++)
    {
        Metadata = Adapter->TxOutstanding[Id];
        if (!Metadata || Metadata->pNBL != NetBufferList)
            continue;

        Frame = CONTAINING_RECORD(Metadata, WDI_FRAME, Metadata);
        *IsTransferCompleteNeeded = Frame->Dequeued && !Frame->Transferred;
        *IsSendCompleteNeeded = Frame->Dequeued && !Frame->Sent && Metadata->u.txMetaData.bTxCompleteRequired;
        *WifiStatus = NDIS_STATUS_SUCCESS;
        break;
    }
    KeReleaseSpinLock(&Adapter->TxLock, OldIrql);
}

/* Receive */

static
VOID
NTAPI
WdiRxInorderData(
    _In_ NDIS_HANDLE NdisMiniportDataPathHandle,
    _In_ WDI_RX_INDICATION_LEVEL IndicationLevel,
    _In_ WDI_PEER_ID PeerId,
    _In_ WDI_EXTENDED_TID ExTid,
    _In_ PNDIS_RECEIVE_THROTTLE_PARAMETERS RxThrottleParams,
    _Out_ NDIS_STATUS *WifiStatus)
{
    PWDI_ADAPTER Adapter = NdisMiniportDataPathHandle;
    PNET_BUFFER_LIST Frames = NULL;
    PNET_BUFFER_LIST Frame;
    ULONG Count;
    ULONG ReceiveFlags = NDIS_RECEIVE_FLAGS_RESOURCES;

    UNREFERENCED_PARAMETER(IndicationLevel);
    UNREFERENCED_PARAMETER(RxThrottleParams);

    *WifiStatus = NDIS_STATUS_SUCCESS;

    if (Adapter->DataHandlers.RxGetMpdusHandler == NULL ||
        Adapter->DataHandlers.RxReturnFramesHandler == NULL)
    {
        return;
    }

    InterlockedIncrement(&Adapter->RxIndications);
    Adapter->DataHandlers.RxGetMpdusHandler(Adapter->TalTxRx, PeerId, ExTid, &Frames);
    if (Frames == NULL)
        return;

    Count = 0;
    for (Frame = Frames; Frame != NULL; Frame = NET_BUFFER_LIST_NEXT_NBL(Frame))
        Count++;
    InterlockedExchangeAdd(&Adapter->RxFrameCount, Count);

    /* The miniport may deliver frames from a worker thread or a DPC. */
    if (KeGetCurrentIrql() == DISPATCH_LEVEL)
        ReceiveFlags |= NDIS_RECEIVE_FLAGS_DISPATCH_LEVEL;

    NdisMIndicateReceiveNetBufferLists(Adapter->MiniportAdapterHandle,
                                       Frames,
                                       NDIS_DEFAULT_PORT_NUMBER,
                                       Count,
                                       ReceiveFlags);

    Adapter->DataHandlers.RxReturnFramesHandler(Adapter->TalTxRx, Frames);
}

static
VOID
NTAPI
WdiRxStopConfirm(
    _In_ NDIS_HANDLE NdisMiniportDataPathHandle)
{
    WdiFinishPauseStep(NdisMiniportDataPathHandle, WdiPauseStop);
}

static
VOID
NTAPI
WdiRxFlushConfirm(
    _In_ NDIS_HANDLE NdisMiniportDataPathHandle)
{
    WdiFinishPauseStep(NdisMiniportDataPathHandle, WdiPauseFlush);
}

/* Peers */

static
VOID
NTAPI
WdiPeerCreate(
    _In_ NDIS_HANDLE NdisMiniportDataPathHandle,
    _In_ WDI_PORT_ID PortId,
    _In_ WDI_PEER_ID PeerId,
    _In_ WDI_MAC_ADDRESS PeerAddr)
{
    PWDI_ADAPTER Adapter = NdisMiniportDataPathHandle;

    DPRINT1("Peer %u on port %u is %02x:%02x:%02x:%02x:%02x:%02x\n",
            PeerId, PortId,
            PeerAddr.Address[0], PeerAddr.Address[1], PeerAddr.Address[2],
            PeerAddr.Address[3], PeerAddr.Address[4], PeerAddr.Address[5]);

    if (Adapter->Ports[0].InUse && Adapter->Ports[0].PortId == PortId &&
        PeerId != WDI_PEER_ANY && !(PeerAddr.Address[0] & 1))
    {
        KIRQL OldIrql;

        KeAcquireSpinLock(&Adapter->TxLock, &OldIrql);
        Adapter->StationPeerAddress = PeerAddr;
        Adapter->StationPeerId = PeerId;
        Adapter->StationPeerValid = TRUE;
        KeReleaseSpinLock(&Adapter->TxLock, OldIrql);

        if (!Adapter->Connected)
            WdiSetAssociation(Adapter, &PeerAddr, Adapter->DesiredAuth == DOT11_AUTH_ALGO_80211_OPEN);
    }
}

static
VOID
NTAPI
WdiPeerDelete(
    _In_ NDIS_HANDLE NdisMiniportDataPathHandle,
    _In_ WDI_PORT_ID PortId,
    _In_ WDI_PEER_ID PeerId,
    _Out_ NDIS_STATUS *WifiStatus)
{
    PWDI_ADAPTER Adapter = NdisMiniportDataPathHandle;

    WDI_MAC_ADDRESS Address;
    LIST_ENTRY Cancelled;
    PLIST_ENTRY Entry;
    PLIST_ENTRY Next;
    PWDI_FRAME_METADATA Metadata;
    KIRQL OldIrql;

    *WifiStatus = NDIS_STATUS_SUCCESS;
    InitializeListHead(&Cancelled);
    KeAcquireSpinLock(&Adapter->TxLock, &OldIrql);
    if (PortId != Adapter->Ports[0].PortId || !Adapter->StationPeerValid || PeerId != Adapter->StationPeerId)
    {
        KeReleaseSpinLock(&Adapter->TxLock, OldIrql);
        return;
    }

    Address = Adapter->StationPeerAddress;
    Adapter->StationPeerValid = FALSE;
    RtlZeroMemory(Adapter->TxPeerPause, sizeof(Adapter->TxPeerPause));
    for (Entry = Adapter->TxQueue.Flink; Entry != &Adapter->TxQueue; Entry = Next)
    {
        Next = Entry->Flink;
        Metadata = CONTAINING_RECORD(Entry, WDI_FRAME_METADATA, Linkage);
        if (Metadata->u.txMetaData.PeerID != PeerId && !Adapter->Caps.TxTargetPriorityQueueing)
            continue;

        RemoveEntryList(Entry);
        InsertTailList(&Cancelled, Entry);
        Adapter->TxOutstanding[Metadata->FrameID] = NULL;
        Adapter->TxQueued--;
    }

    if (Adapter->DataHandlers.TalTxRxPeerDeleteConfirmHandler && WdiPendingTids(Adapter, PeerId))
    {
        Adapter->DeletingPeerId = PeerId;
        Adapter->PeerDeletePending = TRUE;
        *WifiStatus = NDIS_STATUS_PENDING;
    }
    KeReleaseSpinLock(&Adapter->TxLock, OldIrql);

    while (!IsListEmpty(&Cancelled))
    {
        Entry = RemoveHeadList(&Cancelled);
        Metadata = CONTAINING_RECORD(Entry, WDI_FRAME_METADATA, Linkage);
        WdiReleaseSend(Adapter, Metadata, NDIS_STATUS_MEDIA_DISCONNECTED);
    }

    WdiClearAssociation(Adapter, &Address, DOT11_ASSOC_STATUS_DISASSOCIATED_BY_OS);
}

/**
 * @brief
 * Fills in the data path API handed to the miniport's TalTxRxInitialize.
 */
_Use_decl_annotations_
VOID
NTAPI
WdiSetDataApi(
    PNDIS_WDI_DATA_API DataApi)
{
    RtlZeroMemory(DataApi, sizeof(*DataApi));
    DataApi->Header.Type = NDIS_OBJECT_TYPE_WDI_DATA_API;
    DataApi->Header.Revision = NDIS_OBJECT_TYPE_WDI_DATA_API_REVISION_2;
    DataApi->Header.Size = NDIS_SIZEOF_WDI_DATA_API_REVISION_2;

    DataApi->TxDequeueIndication = WdiTxDequeue;
    DataApi->TxTransferCompleteIndication = WdiTxTransferComplete;
    DataApi->TxSendCompleteIndication = WdiTxSendComplete;
    DataApi->TxQueryRATIDState = WdiTxQueryRaTidState;
    DataApi->TxSendPauseIndication = WdiTxSendPause;
    DataApi->TxSendRestartIndication = WdiTxSendRestart;
    DataApi->TxReleaseFrameIndication = WdiTxReleaseFrames;
    DataApi->TxInjectFrameIndication = WdiTxInjectFrame;
    DataApi->TxAbortConfirm = WdiTxAbortConfirm;
    DataApi->RxInorderDataIndication = WdiRxInorderData;
    DataApi->RxStopConfirm = WdiRxStopConfirm;
    DataApi->RxFlushConfirm = WdiRxFlushConfirm;
    DataApi->PeerCreateIndication = WdiPeerCreate;
    DataApi->PeerDeleteIndication = WdiPeerDelete;
    DataApi->AllocateWiFiFrameMetaData = WdiAllocateFrameMetadata;
    DataApi->FreeWiFiFrameMetaData = WdiFreeFrameMetadata;
    DataApi->TxQuerySuspectFrameCompleteStatus = WdiTxQuerySuspectFrameCompleteStatus;
}
