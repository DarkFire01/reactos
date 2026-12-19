/*
 * PROJECT:     ReactOS WDI and WiFiCx tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Exercise the driver callbacks with an in-process miniport
 */

#include "../../wificx/wificxp.h"
#include <wditypes.h>
#include <stdio.h>
#include <stdlib.h>
#define NDEBUG
#include <debug.h>

static ULONG Checks;
static ULONG Held;
static NDIS_IO_WORKITEM_ROUTINE QueuedWork;
static KIRQL TestIrql;
static ULONG RxIndicated;
static ULONG RxReturned;
static BOOLEAN RxEmpty;
static UCHAR FrameHeader[32];
static ULONG Completions;
static ULONG Returned;
static ULONG Associations;
static ULONG Links;
static ULONG Drained;
static ULONG Transfers;
static ULONG Offers;
static ULONG Cost;
static ULONG Limit;
static ULONG Budget;
static ULONG Credit;
static ULONG InOrder;
static ULONG PeerConfirms;
static ULONG Allocations;
static ULONG FailAt;
static BOOLEAN FailDescriptor;
static BOOLEAN Stall;
static WX_DEVICE Device;
static PWDI_ADAPTER TestAdapter = &Device.Ue;
static NET_BUFFER_LIST Lists[260];
static NET_BUFFER Buffers[260];
static PNET_BUFFER_LIST Taken[260];
static WDI_MAC_ADDRESS Ap = {{2, 1, 2, 3, 4, 5}};

#define CHECK(Condition) do { Checks++; if (!(Condition)) { \
    printf("Failed at line %d: %s\n", __LINE__, #Condition); exit(1); } } while (0)

static
PVOID
TestAllocate(
    _In_ SIZE_T Size)
{
    if (FailAt && Allocations + 1 == FailAt)
        return NULL;
    Allocations++;
    return calloc(1, Size);
}

static
VOID
TestFree(
    _In_ PVOID Buffer)
{
    CHECK(Allocations > 0 && Buffer != NULL);
    Allocations--;
    free(Buffer);
}

static
VOID
TestIndication(
    _In_ PNDIS_STATUS_INDICATION Indication)
{
    CHECK(!Held);
    switch (Indication->StatusCode)
    {
        case NDIS_STATUS_DOT11_ASSOCIATION_COMPLETION:
            Associations++;
            break;
        case NDIS_STATUS_DOT11_DISASSOCIATION:
            Associations--;
            break;
        case NDIS_STATUS_LINK_STATE:
            Links++;
            break;
    }
}

#undef KeAcquireSpinLock
#undef KeReleaseSpinLock
#undef KeInitializeSpinLock
#undef KeGetCurrentIrql
#undef ExAllocateFromNPagedLookasideList
#undef ExFreeToNPagedLookasideList
#undef ExAllocatePoolWithTag
#undef ExFreePoolWithTag
#undef DPRINT1
#undef PAGED_CODE
#define KeAcquireSpinLock(Lock, Irql) do { CHECK(!Held); Held++; *(Irql) = 0; } while (0)
#define KeReleaseSpinLock(Lock, Irql) do { CHECK(Held == 1); Held--; } while (0)
#define KeInitializeSpinLock(Lock) ((void)0)
#define KeGetCurrentIrql() TestIrql
#define KeInitializeEvent(Event, Type, State) ((Event)->Header.SignalState = (State))
#define KeClearEvent(Event) ((Event)->Header.SignalState = 0)
#define KeSetEvent(Event, Priority, Wait) ((Event)->Header.SignalState = 1)
#define KeWaitForSingleObject(Event, Reason, Mode, Alert, Timeout) \
    (((PKEVENT)(Event))->Header.SignalState ? STATUS_SUCCESS : STATUS_TIMEOUT)
#define ExAllocateFromNPagedLookasideList(List) TestAllocate(sizeof(WDI_FRAME))
#define ExFreeToNPagedLookasideList(List, Frame) TestFree(Frame)
#define ExAllocatePoolWithTag(Pool, Size, Tag) TestAllocate(Size)
#define ExFreePoolWithTag(Buffer, Tag) TestFree(Buffer)
#define NdisMSendNetBufferListsComplete(Handle, List, Flags) do { CHECK(!Held); Completions++; } while (0)
#define NdisMIndicateStatusEx(Handle, Status) TestIndication(Status)
#define NdisWriteErrorLogEntry(...) ((void)0)
#define NdisGetDataBuffer(Nb, Count, Storage, Alignment, Offset) ((void)(Storage), FrameHeader)
#define DPRINT1(...) ((void)0)
#define PAGED_CODE() ((void)0)

const WDFFUNC *WdfFunctions;
PWDF_DRIVER_GLOBALS WdfDriverGlobals;
BOOLEAN WdfClientVersionHigherThanFramework;
ULONG WdfStructureCount;
WDF_STRUCT_INFO WdfStructures;
NETFUNC NetFunctions[NetFunctionTableNumEntriesAll];
C_ASSERT(NetAdapterSetNative80211AttributesTableIndex < RTL_NUMBER_OF(NetFunctions));
PNET_DRIVER_GLOBALS NetDriverGlobals;

#define ExInitializeFastMutex(...) abort()
#define ExAcquireFastMutex(...) do { CHECK(!Held); Held++; } while (0)
#define ExReleaseFastMutex(...) do { CHECK(Held == 1); Held--; } while (0)
#define ExInitializeNPagedLookasideList(...) abort()
#define ExDeleteNPagedLookasideList(...) abort()
#define NdisMIndicateReceiveNetBufferLists(Handle, Chain, Port, Count, Flags) \
    do { \
        CHECK(!Held && Chain == Lists && Count == 2 && !Port); \
        CHECK((Flags & NDIS_RECEIVE_FLAGS_RESOURCES) != 0); \
        CHECK(!!(Flags & NDIS_RECEIVE_FLAGS_DISPATCH_LEVEL) == (TestIrql == DISPATCH_LEVEL)); \
        RxIndicated++; \
    } while (0)
#define NdisAllocateIoWorkItem(...) (abort(), (NDIS_HANDLE)NULL)
#define NdisQueueIoWorkItem(Item, Routine, Context) \
    do { CHECK(!Held && !QueuedWork && Context == TestAdapter); QueuedWork = Routine; } while (0)
#define NdisFreeIoWorkItem(...) abort()
#define WdiReadKnobs(...) abort()
#define WdiReadConfiguredAddress(...) (abort(), FALSE)
#define WxReportViolation(...) abort()
#define WxGetRequest(Handle) ((PWX_REQUEST)(Handle))
#define WdfObjectDelete(Handle) ((void)0)
#define WdfObjectCreate(Attributes, Handle) (*(Handle) = NULL, STATUS_UNSUCCESSFUL)
#define WdfMemoryGetBuffer(...) NULL
#define NdisConvertNtStatusToNdisStatus(Status) ((NDIS_STATUS)(Status))
#include "../../wificx/request.c"
#include "../../wificx/attrib.c"
#define WxHandlePmOid(...) (abort(), FALSE)
#define WxRemoveStaleOffloads(...) abort()
#define WxFreeOffloads(...) abort()

#include "../datapath.c"
#include "../tlv.c"
#include "../scan.c"
#include "../command.c"
#include "../control.c"
#include "../power.c"
#include "../../wificx/device.c"
#include "../../wificx/adapter.c"

static
VOID
NTAPI
InitDescriptor(
    _In_ TAL_TXRX_HANDLE Context,
    _In_ PNET_BUFFER_LIST Nbl,
    _Out_ PNDIS_STATUS Status)
{
    PWDI_FRAME_METADATA Metadata = NET_BUFFER_LIST_MINIPORT_RESERVED(Nbl)[0];

    CHECK(Metadata && Metadata->pNBL == Nbl);
    Metadata->u.txMetaData.TxCost = (USHORT)Cost;
    *Status = FailDescriptor ? NDIS_STATUS_RESOURCES : NDIS_STATUS_SUCCESS;
}

static
VOID
NTAPI
FreeDescriptor(
    _In_ TAL_TXRX_HANDLE Context,
    _In_ PNET_BUFFER_LIST Nbl)
{
    CHECK(NET_BUFFER_LIST_MINIPORT_RESERVED(Nbl)[0] != NULL);
    Drained++;
}

static
VOID
NTAPI
ReturnFrame(
    _In_ TAL_TXRX_HANDLE Context,
    _In_ PNET_BUFFER_LIST Nbl,
    _In_ WDI_TX_FRAME_STATUS Status)
{
    CHECK(!Held && !NET_BUFFER_LIST_MINIPORT_RESERVED(Nbl)[0]);
    Returned++;
}

static
VOID
NTAPI
PeerRemoved(
    _In_ TAL_TXRX_HANDLE Context,
    _In_ WDI_PORT_ID PortId,
    _In_ WDI_PEER_ID PeerId)
{
    CHECK(!Held && !PortId && PeerId == 2);
    PeerConfirms++;
}

static
VOID
NTAPI
QueueReady(
    _In_ TAL_TXRX_HANDLE Context,
    _In_ WDI_PEER_ID PeerId,
    _In_ UINT32 Mask)
{
    CHECK(!Held && PeerId == 2 && Mask);
    InOrder++;
}

static
VOID
NTAPI
Send(
    _In_ TAL_TXRX_HANDLE Context,
    _In_ WDI_PORT_ID Port,
    _In_ WDI_PEER_ID Peer,
    _In_ WDI_EXTENDED_TID Tid,
    _In_ UINT16 Count,
    _In_ UINT32 Active,
    _In_ BOOLEAN Robust)
{
    PNET_BUFFER_LIST Chain;
    USHORT Length;
    NDIS_STATUS Status;

    CHECK(!Held && !Port && Count && Active >= Count);
    if (TestAdapter->Caps.TxTargetPriorityQueueing)
        CHECK(Peer == WDI_PEER_ANY && Tid == WDI_EXT_TID_UNKNOWN);
    else
        CHECK(Peer == 2);

    WdiTxQueryRaTidState(Context, Port, Peer, Tid, &Status, &Length);
    CHECK(Status == NDIS_STATUS_SUCCESS && Count == Length);
    Offers++;
    if (Stall)
        return;

    WdiTxDequeue(Context, Budget, (UCHAR)Limit, (USHORT)Credit, &Chain);
    while (Chain)
    {
        CHECK(Transfers < RTL_NUMBER_OF(Taken));
        Taken[Transfers++] = Chain;
        Chain = NET_BUFFER_LIST_NEXT_NBL(Chain);
    }
}

static
VOID
Start(VOID)
{
    ULONG i;

    CHECK(!Allocations && !Held);
    RtlZeroMemory(&Device, sizeof(Device));
    RtlZeroMemory(Lists, sizeof(Lists));
    RtlZeroMemory(Buffers, sizeof(Buffers));
    for (i = 0; i < RTL_NUMBER_OF(Lists); i++)
    {
        NET_BUFFER_LIST_FIRST_NB(&Lists[i]) = &Buffers[i];
        NET_BUFFER_DATA_LENGTH(&Buffers[i]) = 100;
    }

    TestAdapter->FrameSize = sizeof(WDI_FRAME);
    TestAdapter->MiniportAdapterHandle = TestAdapter;
    TestAdapter->Ports[0].InUse = TRUE;
    TestAdapter->TalTxRx = TestAdapter;
    TestAdapter->DataHandlers.TxTargetDescInitHandler = InitDescriptor;
    TestAdapter->DataHandlers.TxTargetDescDeInitHandler = FreeDescriptor;
    TestAdapter->DataHandlers.TxDataSendHandler = Send;
    TestAdapter->DataHandlers.TxTalSendHandler = Send;
    TestAdapter->DataHandlers.TxTalSendCompleteHandler = ReturnFrame;
    TestAdapter->DataHandlers.TxTalQueueInOrderHandler = QueueReady;
    TestAdapter->DataHandlers.TalTxRxPeerDeleteConfirmHandler = PeerRemoved;
    PeerConfirms = 0;
    WdiInitializeCommands(TestAdapter);
    WdiInitializeSendQueue(TestAdapter);
    Completions = Returned = Drained = Transfers = Offers = InOrder = Associations = Links = 0;
    Limit = WDI_TX_MAX_FRAME_COUNT_INVALID;
    Budget = WDI_QUANTUM_INVALID;
    Credit = WDI_TX_CREDIT_INVALID;
    Cost = 2;
    Stall = FailDescriptor = FALSE;
    WdiPeerCreate(TestAdapter, 0, 2, Ap);
}

static
VOID
Submit(
    _In_ ULONG Count)
{
    ULONG i;

    for (i = 1; i < Count; i++)
        NET_BUFFER_LIST_NEXT_NBL(&Lists[i - 1]) = &Lists[i];
    WdiQueueSend(TestAdapter, Lists, 0);
}

static
VOID
Finish(
    _In_ ULONG Index)
{
    PNET_BUFFER_LIST Nbl = Taken[Index];
    PWDI_FRAME_METADATA Metadata = NET_BUFFER_LIST_MINIPORT_RESERVED(Nbl)[0];
    WDI_FRAME_ID Id = Metadata->FrameID;

    NET_BUFFER_LIST_NEXT_NBL(Nbl) = NULL;
    WdiTxTransferComplete(TestAdapter, WDI_TxFrameStatus_Ok, Nbl);
    WdiTxSendComplete(TestAdapter, WDI_TxFrameStatus_Ok, 1, &Id, NULL);
}



static
VOID
TestQueue(VOID)
{
    NDIS_STATUS Status;
    USHORT Length;
    BOOLEAN Transfer;
    BOOLEAN SendComplete;
    WDI_FRAME_ID Id;
    PNET_BUFFER_LIST Chain;
    WDI_TX_COMPLETE_DATA Data = {0};
    PWDI_FRAME_METADATA Metadata;
    ULONG i;

    Start();
    WdiTxSendPause(TestAdapter, 0, 2, 1, WDI_TX_PAUSE_REASON_CREDIT);
    WdiTxSendPause(TestAdapter, WDI_PORT_ANY, WDI_PEER_ANY, 1, WDI_TX_PAUSE_REASON_IHV_START);
    Submit(3);
    WdiTxQueryRaTidState(TestAdapter, 0, 2, 0, &Status, &Length);
    CHECK(!Status && Length == 3 && !Offers);
    WdiTxQueryRaTidState(TestAdapter, 0, 3, 0, &Status, &Length);
    CHECK(Status && !Length);
    WdiTxQueryRaTidState(TestAdapter, 0, 2, 32, &Status, &Length);
    CHECK(Status && !Length);
    WdiTxReleaseFrames(TestAdapter, 0, 2, 1, 1, 1, &Chain);
    CHECK(!Chain);
    WdiTxReleaseFrames(TestAdapter, 0, 2, 1, 1, 2, &Chain);
    CHECK(Chain == Lists && !NET_BUFFER_LIST_NEXT_NBL(Chain));
    WdiTxTransferComplete(TestAdapter, WDI_TxFrameStatus_TransferFailed, Chain);
    CHECK(Completions == 1 && NET_BUFFER_LIST_STATUS(Chain) == NDIS_STATUS_FAILURE);
    WdiTxSendRestart(TestAdapter, 0, 2, 1, WDI_TX_PAUSE_REASON_CREDIT);
    CHECK(!Offers && TestAdapter->TxQueued == 2);
    TestAdapter->MaxOutstandingTransfers = 1;
    WdiTxSendRestart(TestAdapter, 0, WDI_PEER_ANY, 1, WDI_TX_PAUSE_REASON_IHV_START);
    CHECK(Transfers == 1 && Taken[0] == &Lists[1]);
    WdiTxQuerySuspectFrameCompleteStatus(TestAdapter, 0, Taken[0], &Transfer, &SendComplete, &Status);
    CHECK(!Status && Transfer && SendComplete);
    Id = 1;
    WdiTxSendComplete(TestAdapter, WDI_TxFrameStatus_Ok, 1, &Id, NULL);
    WdiTxSendComplete(TestAdapter, WDI_TxFrameStatus_NoAck, 1, &Id, NULL);
    WdiTxQuerySuspectFrameCompleteStatus(TestAdapter, 0, Taken[0], &Transfer, &SendComplete, &Status);
    CHECK(!Status && Transfer && !SendComplete);
    WdiTxTransferComplete(TestAdapter, WDI_TxFrameStatus_Ok, Taken[0]);
    CHECK(Transfers == 2 && Completions == 2 && !NET_BUFFER_LIST_STATUS(Taken[0]));
    Finish(1);
    CHECK(Drained == 3 && Completions == 3);

    Start();
    TestAdapter->Caps.TxTargetPriorityQueueing = TRUE;
    WdiTxSendPause(TestAdapter, 0, WDI_PEER_ANY, MAXULONG, WDI_TX_PAUSE_REASON_CREDIT);
    Submit(256);
    WdiTxReleaseFrames(TestAdapter, 0, WDI_PEER_ANY, MAXULONG, 1, 2, &Chain);
    CHECK(!Chain && !Transfers);
    WdiTxSendRestart(TestAdapter, 0, WDI_PEER_ANY, MAXULONG, WDI_TX_PAUSE_REASON_CREDIT);
    CHECK(Offers == 1 && Transfers == 256);
    WdiTxTransferComplete(TestAdapter, WDI_TxFrameStatus_TransferFailed, Taken[0]);
    CHECK(Completions == 256 && Drained == 256 && !TestAdapter->TxTransfers);

    Start();
    Credit = 1;
    Submit(3);
    CHECK(Offers == 1 && !Transfers);
    Credit = 2;
    Budget = 99;
    WdiScheduleSends(TestAdapter);
    CHECK(Offers == 2 && !Transfers);
    Budget = 200;
    WdiScheduleSends(TestAdapter);
    CHECK(Transfers == 3 && Offers == 5);
    for (i = 0; i < Transfers; i++)
        Finish(i);

    Start();
    Limit = 1;
    Submit(2);
    CHECK(Transfers == 2 && Offers == 2);
    Data.SeqCtl = 123;
    for (i = 2; i > 0; i--)
    {
        Id = (USHORT)(i - 1);
        WdiTxTransferComplete(TestAdapter, WDI_TxFrameStatus_Ok, Taken[Id]);
        WdiTxSendComplete(TestAdapter, WDI_TxFrameStatus_SendPostponed, 1, &Id, &Data);
    }
    CHECK(!Completions && InOrder == 1 && TestAdapter->TxQueued == 2);
    WdiTxSendRestart(TestAdapter, 0, 2, 1, WDI_TX_PAUSE_REASON_PS);
    CHECK(Transfers == 4 && Taken[2] == Lists && Taken[3] == &Lists[1]);
    Metadata = NET_BUFFER_LIST_MINIPORT_RESERVED(Taken[2])[0];
    CHECK(Metadata->u.txMetaData.SeqCtl == 123);
    Finish(2);
    Finish(3);

    Start();
    Stall = TRUE;
    NDIS_SET_NET_BUFFER_LIST_CANCEL_ID(&Lists[0], &Lists[1]);
    Submit(2);
    CHECK(Offers == 1 && TestAdapter->TxQueued == 2);
    WdiCancelSends(TestAdapter, &Lists[1]);
    CHECK(Completions == 1 && NET_BUFFER_LIST_STATUS(Lists) == NDIS_STATUS_SEND_ABORTED);
    WdiPeerDelete(TestAdapter, 0, 2, &Status);
    CHECK(!Status && !TestAdapter->TxQueued && !Associations && Completions == 2);

    Start();
    FailDescriptor = TRUE;
    Submit(1);
    CHECK(!Drained && Completions == 1 && !TestAdapter->TxOutstanding[0]);
    FailDescriptor = FALSE;
    WdiTxInjectFrame(TestAdapter, 0, 2, 17, Lists, TRUE, TRUE, 0, WDI_EXEMPT_NO_EXEMPTION);
    Finish(0);
    CHECK(Completions == 1 && Returned == 1 && Drained == 1);
    WdiStopSends(TestAdapter);
    Submit(1);
    CHECK(Completions == 2 && !TestAdapter->TxQueued);
    Start();
    Limit = 1;
    TestAdapter->MaxOutstandingTransfers = 2;
    Submit(4);
    CHECK(Transfers == 2 && TestAdapter->TxQueued == 2);
    WdiPeerDelete(TestAdapter, 0, 2, &Status);
    CHECK(Status == NDIS_STATUS_PENDING && TestAdapter->PeerDeletePending);
    CHECK(!TestAdapter->TxQueued && Completions == 2);
    Finish(1);
    CHECK(!PeerConfirms && Completions == 3);
    Finish(0);
    CHECK(PeerConfirms == 1 && Completions == 4 && !TestAdapter->PeerDeletePending);
    WdiTxQuerySuspectFrameCompleteStatus(TestAdapter, 0, Taken[0], &Transfer, &SendComplete, &Status);
    CHECK(Status == NDIS_STATUS_INVALID_DATA && !Transfer && !SendComplete);

    Start();
    Submit(260);
    CHECK(Transfers == WDI_MAX_TX_FRAMES && Completions == 4);
    WdiStopSends(TestAdapter);
    WdiFlushSends(TestAdapter, NDIS_STATUS_MEDIA_DISCONNECTED);
    CHECK(!TestAdapter->TxTransfers && Completions == 260);
    CHECK(Drained == WDI_MAX_TX_FRAMES && !Allocations);
    Start();
    TestAdapter->DataHandlers.TxDataSendHandler = NULL;
    Submit(3);
    CHECK(Completions == 3 && !TestAdapter->TxQueued && !Allocations);
    Start();
    FrameHeader[30] = WDI_EAPOL_ETHERTYPE >> 8;
    FrameHeader[31] = WDI_EAPOL_ETHERTYPE & 0xff;
    Submit(1);
    Metadata = NET_BUFFER_LIST_MINIPORT_RESERVED(Taken[0])[0];
    CHECK(Metadata->u.txMetaData.PeerID == 2);
    CHECK(Metadata->u.txMetaData.Ethertype == WDI_EAPOL_ETHERTYPE);
    CHECK(Metadata->u.txMetaData.ExemptionAction == WDI_EXEMPT_ON_KEY_MAPPING_KEY_UNAVAILABLE);
    Finish(0);
    FrameHeader[30] = 8;
    FrameHeader[31] = 0;
    Submit(1);
    Metadata = NET_BUFFER_LIST_MINIPORT_RESERVED(Taken[1])[0];
    CHECK(Metadata->u.txMetaData.ExemptionAction == WDI_EXEMPT_NO_EXEMPTION);
    Finish(1);
    puts("WDI send queue passed");
}

static
VOID
NTAPI
Receive(
    _In_ TAL_TXRX_HANDLE Context,
    _In_ WDI_PEER_ID Peer,
    _In_ WDI_EXTENDED_TID Tid,
    _Out_ PNET_BUFFER_LIST *Chain)
{
    CHECK(Context == TestAdapter && Peer == 2 && !Tid);
    *Chain = RxEmpty ? NULL : Lists;
}

static
VOID
NTAPI
ReturnReceive(
    _In_ TAL_TXRX_HANDLE Context,
    _In_ PNET_BUFFER_LIST Chain)
{
    CHECK(Context == TestAdapter && Chain == Lists);
    CHECK(RxIndicated == RxReturned + 1);
    RxReturned++;
}

static
VOID
TestReceive(VOID)
{
    NDIS_STATUS Status;
    NDIS_RECEIVE_THROTTLE_PARAMETERS Throttle = {0};
    PNDIS_WDI_DATA_API Api = &TestAdapter->DataApi;

    Start();
    WdiSetDataApi(Api);
    TestAdapter->DataHandlers.RxGetMpdusHandler = Receive;
    TestAdapter->DataHandlers.RxReturnFramesHandler = ReturnReceive;
    NET_BUFFER_LIST_NEXT_NBL(Lists) = &Lists[1];
    Api->RxInorderDataIndication(TestAdapter, WDI_RX_INDICATION_PASSIVE, 2, 0, &Throttle, &Status);
    CHECK(!Status && RxIndicated == 1 && RxReturned == 1);
    TestIrql = DISPATCH_LEVEL;
    Api->RxInorderDataIndication(TestAdapter, WDI_RX_INDICATION_DISPATCH_GENERAL, 2, 0, &Throttle, &Status);
    TestIrql = PASSIVE_LEVEL;
    CHECK(!Status && RxIndicated == 2 && RxReturned == 2);
    RxEmpty = TRUE;
    Api->RxInorderDataIndication(TestAdapter, WDI_RX_INDICATION_PASSIVE, 2, 0, &Throttle, &Status);
    CHECK(!Status && RxIndicated == 2 && RxReturned == 2);
    puts("WDI receive callbacks passed");
}

static BOOLEAN ConfirmInline;
static BOOLEAN PauseFinished;
static ULONG RestartCount;

static
VOID
NTAPI
Abort(
    _In_ TAL_TXRX_HANDLE Context,
    _In_ WDI_PORT_ID Port,
    _In_ WDI_PEER_ID Peer,
    _Out_ PNDIS_STATUS Status)
{
    CHECK(!Held && Port == WDI_PORT_ANY && Peer == WDI_PEER_ANY);
    *Status = NDIS_STATUS_PENDING;
    if (ConfirmInline)
        WdiTxAbortConfirm(Context);
}

static
VOID
NTAPI
StopReceive(
    _In_ TAL_TXRX_HANDLE Context,
    _In_ WDI_PORT_ID Port,
    _Out_ PNDIS_STATUS Status)
{
    CHECK(!Held && Port == WDI_PORT_ANY);
    *Status = ConfirmInline ? NDIS_STATUS_SUCCESS : NDIS_STATUS_PENDING;
}

static
VOID
NTAPI
FlushReceive(
    _In_ TAL_TXRX_HANDLE Context,
    _In_ WDI_PORT_ID Port)
{
    CHECK(!Held && Port == WDI_PORT_ANY);
    if (ConfirmInline)
        WdiRxFlushConfirm(Context);
}

static
VOID
NTAPI
RestartReceive(
    _In_ TAL_TXRX_HANDLE Context,
    _In_ WDI_PORT_ID Port)
{
    CHECK(!Held && Port == WDI_PORT_ANY && PauseFinished);
    RestartCount++;
}

static
VOID
NTAPI
RunPause(
    _In_ PVOID Context,
    _In_ NDIS_HANDLE WorkItem)
{
    CHECK(!Held && Context == TestAdapter);
    QueuedWork = NULL;
    PauseFinished = WdiPauseDataPath(TestAdapter, RunPause);
}

static
VOID
TestPause(VOID)
{
    Start();
    TestAdapter->DataHandlers.TxAbortHandler = Abort;
    TestAdapter->DataHandlers.RxStopHandler = StopReceive;
    TestAdapter->DataHandlers.RxFlushHandler = FlushReceive;
    TestAdapter->DataHandlers.RxRestartHandler = RestartReceive;
    TestAdapter->MaxOutstandingTransfers = 1;
    Submit(2);
    CHECK(Transfers == 1 && TestAdapter->TxOwned == 2);
    RunPause(TestAdapter, NULL);
    CHECK(!PauseFinished && Completions == 1 && TestAdapter->TxOwned == 1);
    WdiRxFlushConfirm(TestAdapter);
    CHECK(!QueuedWork);
    WdiTxAbortConfirm(TestAdapter);
    WdiTxAbortConfirm(TestAdapter);
    CHECK(QueuedWork && !PauseFinished);
    QueuedWork(TestAdapter, NULL);
    CHECK(!QueuedWork && !PauseFinished && TestAdapter->PauseStep == WdiPauseStop);
    WdiRxStopConfirm(TestAdapter);
    CHECK(QueuedWork != NULL);
    QueuedWork(TestAdapter, NULL);
    CHECK(!QueuedWork && !PauseFinished && TestAdapter->PauseStep == WdiPauseFlush);
    WdiRxFlushConfirm(TestAdapter);
    CHECK(QueuedWork != NULL);
    QueuedWork(TestAdapter, NULL);
    CHECK(!QueuedWork && !PauseFinished && TestAdapter->PauseStep == WdiPauseDrain);
    Finish(0);
    CHECK(QueuedWork && !TestAdapter->TxOwned);
    QueuedWork(TestAdapter, NULL);
    CHECK(PauseFinished && !QueuedWork && TestAdapter->TxStopping);
    WdiRestartDataPath(TestAdapter);
    CHECK(RestartCount == 1 && !TestAdapter->TxStopping);
    Submit(1);
    Finish(1);
    ConfirmInline = TRUE;
    RunPause(TestAdapter, NULL);
    CHECK(PauseFinished && !QueuedWork && !TestAdapter->TxOwned);
    WdiRestartDataPath(TestAdapter);
    CHECK(RestartCount == 2 && !TestAdapter->TxStopping);
    puts("WDI pause and restart passed");
}


static
NTSTATUS
NTAPI
NativeAttributes(
    _In_ PNET_DRIVER_GLOBALS Globals,
    _In_ NETADAPTER Adapter,
    _In_ NDIS_MINIPORT_ADAPTER_NATIVE_802_11_ATTRIBUTES *Attributes)
{
    CHECK(Attributes->NumSupportedPhys == 1);
    CHECK(Attributes->SupportedPhyAttributes[0].PhyType == dot11_phy_type_vht);
    CHECK(Attributes->SupportedPhyAttributes[0].DataRateMappingEntries[0].usDataRateValue == 108);
    CHECK(Attributes->ExtSTAAttributes->uInfraNumSupportedUcastAlgoPairs == 1);
    CHECK(Attributes->ExtSTAAttributes->pInfraSupportedUcastAlgoPairs[0].AuthAlgoId == DOT11_AUTH_ALGO_RSNA_PSK);
    return STATUS_SUCCESS;
}

static
VOID
TestCapabilities(VOID)
{
    DOT11_AUTH_CIPHER_PAIR Pair = {DOT11_AUTH_ALGO_RSNA_PSK, DOT11_CIPHER_ALGO_CCMP};
    WIFI_STATION_CAPABILITIES Station = {0};
    WIFI_WIFIDIRECT_CAPABILITIES Direct = {0};
    WIFI_PHY_CAPABILITIES Phys = {0};
    WIFI_PHY_INFO Radio = {0};
    WX_ADAPTER Ports[3] = {0};
    WDI_CAPABILITIES Caps = {0};
    DOT11_SUPPORTED_PHY_TYPES Types;
    DOT11_AUTH_CIPHER_PAIR_LIST Pairs;
    ULONG Written;
    ULONG Needed;
    UCHAR Buffer[80];
    UCHAR Entry[40];
    ULONG Length;
    ULONG Size;
    ULONG Vht = 8;
    PVOID Prior;

    Start();
    CHECK(dot11_phy_type_any == 0 && dot11_phy_type_ht == 7 && dot11_phy_type_vht == 8);
    CHECK(sizeof(DOT11_EXTSTA_ATTRIBUTES) == 160);
    Ports[0].PortId = 0;
    Ports[1].PortId = 3;
    Ports[2].PortId = 5;
    Device.Adapters[0] = &Ports[0];
    Device.Adapters[1] = &Ports[1];
    Device.Adapters[2] = &Ports[2];
    CHECK(WxAllocatePortId(&Device, WX_PORT_STATION) == WDI_PORT_ID_ADAPTER);
    CHECK(WxAllocatePortId(&Device, WX_PORT_WIFI_DIRECT_ROLE) == 4);
    CHECK(WxAllocatePortId(&Device, WX_PORT_SECONDARY_STATION) == 2);

    Direct.Size = sizeof(Direct);
    Direct.InterfaceAddressList = &Ap;
    Direct.NumInterfaceAddresses = 1;
    CHECK(!WxSetWfdCapabilities(&Device, &Direct));
    CHECK(Device.WfdCapabilities.InterfaceAddressList != &Ap);
    CHECK(RtlEqualMemory(Device.WfdCapabilities.InterfaceAddressList, &Ap, sizeof(Ap)));
    Direct.NumInterfaceAddresses = MAXULONG;
    CHECK(WxSetWfdCapabilities(&Device, &Direct) == STATUS_INVALID_PARAMETER);
    CHECK(Device.WfdCapabilities.NumInterfaceAddresses == 1);
    TestFree(Device.WfdLists);
    Station.Size = sizeof(Station);
    Station.NumSupportedUnicastAlgorithms = 1;
    CHECK(WxSetStationCapabilities(&Device, &Station) == STATUS_INVALID_PARAMETER);
    Station.UnicastAlgorithmsList = &Pair;
    Station.NumSupportedMulticastDataAlgorithms = 1;
    Station.MulticastDataAlgorithmsList = &Pair;
    CHECK(WxSetStationCapabilities(&Device, &Station) == STATUS_SUCCESS);
    Prior = Device.StationLists;
    Pair.AuthAlgoId = DOT11_AUTH_ALGO_80211_OPEN;
    FailAt = Allocations + 1;
    CHECK(WxSetStationCapabilities(&Device, &Station) == STATUS_INSUFFICIENT_RESOURCES);
    CHECK(Device.StationLists == Prior);
    FailAt = 0;
    CHECK(WdiQueryNativeCapabilities(&Device.Ue.Caps, OID_DOT11_SUPPORTED_UNICAST_ALGORITHM_PAIR,
                                      &Pairs, sizeof(Pairs), &Written, &Needed) == NDIS_STATUS_SUCCESS);
    CHECK(Written == sizeof(Pairs) && !Needed && Pairs.uNumOfEntries == 1);
    CHECK(Pairs.AuthCipherPairs[0].AuthAlgoId == DOT11_AUTH_ALGO_RSNA_PSK);
    CHECK(WdiQueryNativeCapabilities(&Device.Ue.Caps, OID_DOT11_SUPPORTED_MULTICAST_ALGORITHM_PAIR,
                                      &Pairs, 12, &Written, &Needed) == NDIS_STATUS_BUFFER_OVERFLOW);
    CHECK(Written == 12 && Needed == sizeof(Pairs) && !Pairs.uNumOfEntries && Pairs.uTotalNumOfEntries == 1);

    Radio.PhyType = WDI_PHY_TYPE_VHT;
    Radio.NumberDataRateEntries = 1;
    Radio.DataRateList[0].DataRateValue = 108;
    Phys.Size = sizeof(Phys);
    Phys.NumPhyTypes = 1;
    Phys.PhyInfoList = &Radio;
    CHECK(WxSetPhyCapabilities(&Device, &Phys) == STATUS_SUCCESS);
    Radio.NumberDataRateEntries = WDI_MAX_DATA_RATE_ENTRIES + 1;
    CHECK(WxSetPhyCapabilities(&Device, &Phys) == STATUS_INVALID_PARAMETER);
    CHECK(Device.Ue.Caps.MaxRxRate == 54000 && Device.Ue.Caps.MaxTxRate == 54000);
    CHECK(WdiQueryNativeCapabilities(&Device.Ue.Caps, OID_DOT11_SUPPORTED_PHY_TYPES,
                                      NULL, 0, &Written, &Needed) == NDIS_STATUS_BUFFER_OVERFLOW);
    CHECK(Needed == sizeof(Types) && !Written);
    CHECK(WdiQueryNativeCapabilities(&Device.Ue.Caps, OID_DOT11_SUPPORTED_PHY_TYPES,
                                      &Types, sizeof(Types), &Written, &Needed) == NDIS_STATUS_SUCCESS);
    CHECK(Types.dot11PHYType[0] == dot11_phy_type_vht);
    NetFunctions[NetAdapterSetNative80211AttributesTableIndex] = (NETFUNC)NativeAttributes;
    CHECK(!WxSetNative80211Attributes(&Device, (NETADAPTER)&Device));
    TestFree(Device.Ue.Caps.Phys);
    TestFree(Device.StationLists);

    Size = WdiTlvPut(Entry, WDI_TLV_UNICAST_ALGORITHM_LIST, &Pair, sizeof(Pair));
    Length = WdiTlvPut(Buffer, WDI_TLV_STATION_ATTRIBUTES, Entry, (USHORT)Size);
    Size = WdiTlvPut(Entry, WDI_TLV_PHY_CAPABILITIES, &Vht, sizeof(Vht));
    Length += WdiTlvPut(Buffer + Length, WDI_TLV_PHY_INFO, Entry, (USHORT)Size);
    CHECK(WdiReadNativeCapabilities(Buffer, Length - 1, &Caps) == NDIS_STATUS_INVALID_DATA);
    CHECK(WdiReadNativeCapabilities(Buffer, Length, &Caps) == NDIS_STATUS_SUCCESS);
    CHECK(Caps.PhyCount == 1 && Caps.Phys[0].PhyType == dot11_phy_type_vht);
    CHECK(Caps.Station.uInfraNumSupportedUcastAlgoPairs == 1);
    TestFree(Caps.NativeStorage);
    puts("WDI and WiFiCx capabilities passed");
}


static
VOID
NTAPI
StationReply(
    _In_ PWDI_ADAPTER Adapter,
    _In_ PWDI_REQUEST Request)
{
    PWDI_MESSAGE_HEADER Header = (PWDI_MESSAGE_HEADER)Request->Buffer;
    UINT16 Completion = WdiTaskCompletion(Request->MessageId);
    UCHAR Entry[32];
    ULONG Size;
    ULONG Written = sizeof(*Header);

    if (Request->MessageId == WDI_SET_PRIVACY_EXEMPTION_LIST)
    {
        const UCHAR *Data;
        USHORT Length;

        CHECK(WdiTlvFind(Request->Buffer + Written, Request->BufferLength - Written,
                         WDI_TLV_PRIVACY_EXEMPTION_ENTRY, &Data, &Length));
        CHECK(Length == 10 && Data[0] == 0x88 && Data[1] == 0x8E);
    }
    else if (Request->MessageId == WDI_TASK_CONNECT)
    {
        const UCHAR *Data;
        USHORT Length;

        CHECK(WdiTlvFind(Request->Buffer + Written, Request->BufferLength - Written,
                         WDI_TLV_CONNECT_PARAMETERS, &Data, &Length));
        CHECK(WdiTlvFind(Data, Length, WDI_TLV_CONNECTION_SETTINGS, &Data, &Length));
        CHECK(Length == 14 && !Data[0] && !Data[1] && Data[2]);
        WdiSetAssociation(Adapter, &Ap, FALSE);
        WdiReceiveIndication(Adapter, Completion, Header, sizeof(*Header));
    }
    else if (Request->MessageId == WDI_SET_ADD_CIPHER_KEYS)
    {
        const UCHAR *Data;
        USHORT Length;

        CHECK(WdiTlvFind(Request->Buffer + Written, Request->BufferLength - Written,
                         WDI_TLV_SET_CIPHER_KEY_INFO, &Data, &Length));
        CHECK(WdiTlvFind(Data, Length, WDI_TLV_CIPHER_KEY_TYPE_INFO, &Data, &Length));
        CHECK(Length == 13 && Data[8] == FALSE && Data[10] == 0 && Data[11] == 0 && Data[12] == 0);
        CHECK(Data[9] == (Adapter->PairwiseKeyInstalled ? WDI_CIPHER_KEY_TYPE_GROUP_KEY :
                                                        WDI_CIPHER_KEY_TYPE_PAIRWISE_KEY));
    }
    else if (Request->MessageId == WDI_GET_BSS_ENTRY_LIST)
    {
        Size = WdiTlvPut(Entry, WDI_TLV_BSSID, &Ap, sizeof(Ap));
        Written += WdiTlvPut(Request->Buffer + Written, WDI_TLV_BSS_ENTRY, Entry, (USHORT)Size);
    }
    else
    {
        CHECK(Completion != 0);
        WdiReceiveIndication(Adapter, Completion, Header, sizeof(*Header));
    }
    WdiCompleteRequest(Request, NDIS_STATUS_SUCCESS, Written, 0);
}

static
VOID
TestStation(VOID)
{
    WDI_PENDING_SCAN Scan = {0};
    NDIS_OID_REQUEST Request = {0};
    DOT11_RESET_REQUEST Reset = {0};
    PDOT11_STATUS_INDICATION Result = (PDOT11_STATUS_INDICATION)&Reset;
    BOOLEAN On = TRUE;

    Start();
    TestAdapter->SendRequest = StationReply;
    TestAdapter->Caps.HardwareRadioOn = TRUE;
    Request.RequestType = NdisRequestSetInformation;
    Request.DATA.SET_INFORMATION.Oid = OID_DOT11_NIC_POWER_STATE;
    Request.DATA.SET_INFORMATION.InformationBuffer = &On;
    Request.DATA.SET_INFORMATION.InformationBufferLength = sizeof(On);
    CHECK(!WdiHandleOidRequest(TestAdapter, &Request) && TestAdapter->Caps.SoftwareRadioOn);
    CHECK(!WdiRunScan(TestAdapter, &Scan));
    CHECK(TestAdapter->BssCount == 1 && RtlEqualMemory(&TestAdapter->Bss[0].Bssid, &Ap, sizeof(Ap)));
    Reset.dot11ResetType = dot11_reset_type_phy_and_mac;
    Reset.bSetDefaultMIB = TRUE;
    TestAdapter->HasDesiredSsid = TRUE;
    Request.RequestType = NdisRequestMethod;
    Request.DATA.METHOD_INFORMATION.Oid = OID_DOT11_RESET_REQUEST;
    Request.DATA.METHOD_INFORMATION.InformationBuffer = &Reset;
    Request.DATA.METHOD_INFORMATION.InputBufferLength = sizeof(Reset);
    Request.DATA.METHOD_INFORMATION.OutputBufferLength = 1;
    CHECK(WdiHandleOidRequest(TestAdapter, &Request) == NDIS_STATUS_BUFFER_OVERFLOW);
    CHECK(TestAdapter->HasDesiredSsid);
    Request.DATA.METHOD_INFORMATION.OutputBufferLength = sizeof(*Result);
    CHECK(!WdiHandleOidRequest(TestAdapter, &Request) && !TestAdapter->HasDesiredSsid);
    CHECK(Result->uStatusType == DOT11_STATUS_RESET_CONFIRM && !Result->ndisStatus);
    CHECK(!TestAdapter->Connected);
    puts("WDI radio, cached scan reply and reset passed");
}

static
VOID
TestAuthorization(VOID)
{
    NDIS_OID_REQUEST Request = {0};
    DOT11_ASSOCIATION_INFO_LIST List;
    DOT11_PORT_STATE_NOTIFICATION State = {0};
    UCHAR TestData[16] = {0};

    Start();
    TestAdapter->SendRequest = StationReply;
    TestAdapter->DesiredAuth = DOT11_AUTH_ALGO_RSNA_PSK;
    WdiClearAssociation(TestAdapter, &Ap, DOT11_ASSOC_STATUS_FAILURE);
    Request.RequestType = NdisRequestQueryInformation;
    Request.DATA.QUERY_INFORMATION.Oid = OID_DOT11_ENUM_ASSOCIATION_INFO;
    Request.DATA.QUERY_INFORMATION.InformationBuffer = &List;
    Request.DATA.QUERY_INFORMATION.InformationBufferLength = sizeof(List);
    CHECK(!WdiHandleOidRequest(TestAdapter, &Request) && !List.uNumOfEntries);
    TestAdapter->PeerVersion = WDI_VERSION_1_0_1;
    TestAdapter->DesiredUnicastCipher = DOT11_CIPHER_ALGO_CCMP;
    TestAdapter->DesiredMulticastCipher = DOT11_CIPHER_ALGO_CCMP;
    TestAdapter->DesiredSsidLength = 1;
    TestAdapter->DesiredSsid[0] = 'a';
    WdiConnectWorker(TestAdapter, NULL);
    CHECK(!Links && !TestAdapter->LinkUp && Associations == 1);
    CHECK(!WdiHandleOidRequest(TestAdapter, &Request) && List.uNumOfEntries == 1);
    CHECK(RtlEqualMemory(List.dot11AssocInfo->BSSID, &Ap, sizeof(Ap)));
    CHECK(List.dot11AssocInfo->dot11AssociationState == dot11_assoc_state_auth_assoc);
    Request.DATA.QUERY_INFORMATION.InformationBufferLength = sizeof(List) - 1;
    CHECK(WdiHandleOidRequest(TestAdapter, &Request) == NDIS_STATUS_BUFFER_OVERFLOW);
    CHECK(Request.DATA.QUERY_INFORMATION.BytesNeeded == sizeof(List));

    State.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    State.Header.Revision = DOT11_PORT_STATE_NOTIFICATION_REVISION_1;
    State.Header.Size = sizeof(State);
    RtlCopyMemory(State.PeerMac, &Ap, sizeof(Ap));
    State.bOpen = TRUE;
    Request.RequestType = NdisRequestSetInformation;
    Request.DATA.SET_INFORMATION.Oid = OID_DOT11_PORT_STATE_NOTIFICATION;
    Request.DATA.SET_INFORMATION.InformationBuffer = &State;
    Request.DATA.SET_INFORMATION.InformationBufferLength = sizeof(State);
    CHECK(WdiHandleOidRequest(TestAdapter, &Request) == NDIS_STATUS_INVALID_STATE);
    CHECK(!WdiInstallCipherKey(TestAdapter, 0, WDI_CIPHER_KEY_TYPE_PAIRWISE_KEY, WDI_CIPHER_ALGO_CCMP,
                               Ap.Address, 0, TestData, sizeof(TestData)));
    CHECK(WdiHandleOidRequest(TestAdapter, &Request) == NDIS_STATUS_INVALID_STATE);
    CHECK(!WdiInstallCipherKey(TestAdapter, 0, WDI_CIPHER_KEY_TYPE_GROUP_KEY, WDI_CIPHER_ALGO_CCMP,
                               NULL, 1, TestData, sizeof(TestData)));
    State.PeerMac[5] ^= 1;
    CHECK(WdiHandleOidRequest(TestAdapter, &Request) == NDIS_STATUS_INVALID_STATE && !Links);
    State.PeerMac[5] ^= 1;
    CHECK(!WdiHandleOidRequest(TestAdapter, &Request) && Links == 1 && TestAdapter->LinkUp);
    WdiClearAssociation(TestAdapter, NULL, DOT11_ASSOC_STATUS_FAILURE);
    CHECK(!TestAdapter->LinkUp && Links == 2);
    WdiSetAssociation(TestAdapter, &Ap, FALSE);
    CHECK(WdiHandleOidRequest(TestAdapter, &Request) == NDIS_STATUS_INVALID_STATE);
    WdiClearAssociation(TestAdapter, NULL, DOT11_ASSOC_STATUS_FAILURE);
    TestAdapter->DesiredAuth = DOT11_AUTH_ALGO_80211_OPEN;
    WdiSetAssociation(TestAdapter, &Ap, FALSE);
    WdiIndicateLinkState(TestAdapter, TRUE);
    CHECK(TestAdapter->LinkUp && Links == 3);
    puts("WDI association, authorization and IP link state passed");
}

static ULONG RequestCount;
static BOOLEAN ShortReply;

static
VOID
NTAPI
Reply(
    _In_ PWDI_ADAPTER Adapter,
    _In_ PWDI_REQUEST Request)
{
    PWDI_MESSAGE_HEADER Header = (PWDI_MESSAGE_HEADER)Request->Buffer;
    WX_REQUEST Context = {0};
    WDI_MESSAGE_HEADER Indication = *Header;

    Context.Request = Request;
    Context.OutputLength = Request->BufferLength;
    Context.MessageId = Request->MessageId;
    RequestCount++;
    if (ShortReply)
    {
        WxCompleteRequest((WIFIREQUEST)&Context, STATUS_SUCCESS, 1);
        return;
    }

    if (RequestCount == 1)
    {
        Context.BytesNeeded = Request->BufferLength + 256;
        WxCompleteRequest((WIFIREQUEST)&Context, STATUS_BUFFER_OVERFLOW, 0);
        return;
    }

    CHECK(Request->BufferLength == WDI_MIN_RESPONSE_LENGTH + 256);
    WdiReceiveIndication(Adapter, WDI_INDICATION_RADIO_STATUS, &Indication, sizeof(Indication));
    CHECK(Adapter->TaskArmed);
    Indication.TransactionId++;
    WdiReceiveIndication(Adapter, WDI_INDICATION_SCAN_COMPLETE, &Indication, sizeof(Indication));
    CHECK(Adapter->TaskArmed);
    Indication.TransactionId--;
    Indication.PortId++;
    WdiReceiveIndication(Adapter, WDI_INDICATION_SCAN_COMPLETE, &Indication, sizeof(Indication));
    CHECK(Adapter->TaskArmed);
    Indication.PortId--;
    WdiReceiveIndication(Adapter, WDI_INDICATION_SCAN_COMPLETE, &Indication, sizeof(Indication));
    CHECK(!Adapter->TaskArmed);
    WxCompleteRequest((WIFIREQUEST)&Context, STATUS_SUCCESS, sizeof(*Header));
}

static
VOID
TestCommands(VOID)
{
    WDI_MESSAGE Result;
    NDIS_STATUS Status;
    UCHAR Entry[100];
    UCHAR Value[44] = {0};
    UCHAR Tlvs[120];
    UCHAR Body[] = {1, 0, 2, 0, 1, 1, 12};
    struct
    {
        NDIS_802_11_ASSOCIATION_INFORMATION Info;
        UCHAR Elements[4];
    } Association;
    ULONG Length;
    ULONG Size;
    WDI_MAC_ADDRESS Other = {{2, 7, 8, 9, 10, 11}};
    WDI_MESSAGE_HEADER Header = {0};
    NDIS_OID_REQUEST Request = {0};
    UCHAR Power = TRUE;

    Start();
    TestAdapter->SendRequest = Reply;
    Status = WdiSendCommand(TestAdapter, WDI_TASK_SCAN, 0, NULL, 0, TRUE, &Result);
    CHECK(!Status && RequestCount == 2 && !TestAdapter->HungCommands);
    CHECK(Result.MessageId == WDI_INDICATION_SCAN_COMPLETE);
    WdiFreeMessage(&Result);

    ShortReply = TRUE;
    CHECK(WdiSendCommand(TestAdapter, WDI_TASK_SCAN, 0, NULL, 0, TRUE, NULL) == NDIS_STATUS_INVALID_LENGTH);
    CHECK(!TestAdapter->TaskArmed && !TestAdapter->HungCommands);
    ShortReply = FALSE;
    Header.Status = NDIS_STATUS_FAILURE;
    WdiReceiveIndication(TestAdapter, WDI_INDICATION_CONNECT_COMPLETE, &Header, sizeof(Header));
    CHECK(!TestAdapter->LinkUp && !Links);

    WdiClearAssociation(TestAdapter, &Ap, DOT11_ASSOC_STATUS_FAILURE);
    CHECK(!Associations && !TestAdapter->Connected);
    Size = WdiTlvPut(Entry, WDI_TLV_BSSID, &Ap, sizeof(Ap));
    Value[26] = 1;
    Size += WdiTlvPut(Entry + Size, WDI_TLV_ASSOCIATION_RESULT_PARAMETERS, Value, sizeof(Value));
    Size += WdiTlvPut(Entry + Size, WDI_TLV_ASSOCIATION_REQUEST_FRAME, Body, sizeof(Body));
    Length = WdiTlvPut(Tlvs, WDI_TLV_ASSOCIATION_RESULT, Entry, (USHORT)Size);
    WdiStationIndication(TestAdapter, WDI_INDICATION_ASSOCIATION_RESULT, Tlvs, Length - 1);
    CHECK(!TestAdapter->Connected);
    WdiStationIndication(TestAdapter, WDI_INDICATION_ASSOCIATION_RESULT, Tlvs, Length);
    CHECK(Associations == 1 && TestAdapter->Connected && TestAdapter->PortAuthorized);
    Request.RequestType = NdisRequestQueryInformation;
    Request.DATA.QUERY_INFORMATION.Oid = OID_802_11_ASSOCIATION_INFORMATION;
    Request.DATA.QUERY_INFORMATION.InformationBuffer = &Association;
    Request.DATA.QUERY_INFORMATION.InformationBufferLength = sizeof(Association.Info);
    CHECK(WdiHandleOidRequest(TestAdapter, &Request) == NDIS_STATUS_BUFFER_TOO_SHORT);
    CHECK(Request.DATA.QUERY_INFORMATION.BytesNeeded == sizeof(Association.Info) + 3);
    Request.DATA.QUERY_INFORMATION.InformationBufferLength = sizeof(Association);
    CHECK(!WdiHandleOidRequest(TestAdapter, &Request));
    CHECK(Association.Info.RequestFixedIEs.ListenInterval == 2 && Association.Info.RequestIELength == 3);
    CHECK(Association.Info.OffsetRequestIEs == sizeof(Association.Info));
    CHECK(RtlEqualMemory(Association.Elements, Body + 4, 3));
    WdiIndicateLinkState(TestAdapter, TRUE);
    RtlCopyMemory(Value, &Ap, sizeof(Ap));
    WdiPutLe32(Value + 6, 72000);
    WdiPutLe32(Value + 10, 36000);
    Value[14] = 76;
    Length = WdiTlvPut(Tlvs, WDI_TLV_LINK_STATE_CHANGE_PARAMETERS, Value, 15);
    WdiStationIndication(TestAdapter, WDI_INDICATION_LINK_STATE_CHANGE, Tlvs, Length);
    CHECK(Links == 2 && TestAdapter->TxRate == 72000 && TestAdapter->RxRate == 36000);
    CHECK(TestAdapter->LinkQuality == 76);
    WdiClearAssociation(TestAdapter, &Other, DOT11_ASSOC_STATUS_FAILURE);
    CHECK(Associations == 1 && Links == 2);
    WdiClearAssociation(TestAdapter, &Ap, DOT11_ASSOC_STATUS_FAILURE);
    CHECK(!Associations && Links == 3);
    CHECK(WdiHandleOidRequest(TestAdapter, &Request) == NDIS_STATUS_INVALID_STATE);
    TestAdapter->BssCount = 5;
    Request.RequestType = NdisRequestSetInformation;
    Request.DATA.SET_INFORMATION.Oid = OID_DOT11_FLUSH_BSS_LIST;
    CHECK(!WdiHandleOidRequest(TestAdapter, &Request) && !TestAdapter->BssCount);
    Request.RequestType = NdisRequestQueryInformation;
    Request.DATA.QUERY_INFORMATION.Oid = OID_DOT11_NIC_POWER_STATE;
    Request.DATA.QUERY_INFORMATION.InformationBuffer = &Power;
    Request.DATA.QUERY_INFORMATION.InformationBufferLength = sizeof(Power);
    CHECK(!WdiHandleOidRequest(TestAdapter, &Request) && !Power);
    puts("WDI tasks, WiFiCx requests and station indications passed");
}


int
main(void)
{
    TestQueue();
    TestReceive();
    TestPause();
    TestCapabilities();
    TestCommands();
    TestStation();
    TestAuthorization();
    Start();
    Submit(1);
    Finish(0);
    CHECK(!Allocations && !Held && Completions == 1);
    printf("WiFi tests passed, %lu checks\n", Checks);
    return 0;
}
