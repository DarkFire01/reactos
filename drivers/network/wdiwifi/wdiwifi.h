/*
 * PROJECT:     ReactOS WDI upper edge
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Private declarations
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <ndis.h>
#include <netioddk.h>
#include <windot11.h>
#include <dot11wdi.h>
#include <drivers/ndis/ndishook.h>

#define WDI_TAG                             'iWdW'

/* Every command gets at least this much room for its response */
#define WDI_MIN_RESPONSE_LENGTH             2046

/* A port slot per port the IHV can create */
#define WDI_MAX_PORTS                       5

/* Sends outstanding at the miniport at once, indexed by frame id */
#define WDI_MAX_TX_FRAMES                   256

/* The version this upper edge speaks, and the oldest it tells an IHV about */
#define WDI_UPPER_EDGE_VERSION              WDI_VERSION_1_1_13
#define WDI_UPPER_EDGE_FLOOR_VERSION        WDI_VERSION_1_1_12

/* WDI_ADAPTER::Progress, what bring-up got through and halt undoes */
#define WDI_PROGRESS_CONTROL_PATH           0x00000001
#define WDI_PROGRESS_ALLOCATED              0x00000002
#define WDI_PROGRESS_OPENED                 0x00000004
#define WDI_PROGRESS_DATAPATH_READY         0x00000008
#define WDI_PROGRESS_DATAPATH_STARTED       0x00000010
#define WDI_PROGRESS_OPERATING              0x00000020

/* Where bring-up stopped, for the error log */
typedef enum _WDI_INIT_STEP
{
    WdiInitNotStarted = 0,
    WdiInitAllocate,
    WdiInitOpen,
    WdiInitCapabilities,
    WdiInitConfiguration,
    WdiInitDataPath,
    WdiInitCreatePort,
    WdiInitRadioState,
    WdiInitAttributes,
    WdiInitStartOperation
} WDI_INIT_STEP;

typedef struct _WDI_GLOBALS
{
    PDRIVER_OBJECT DriverObject;
    HANDLE NmrProvider;

    /* NDIS, once it attaches as the hook client */
    KSPIN_LOCK BindingLock;
    HANDLE NmrBinding;
    PVOID ClientBindingContext;
    NDIS_HOOK_CLIENT_DISPATCH Ndis;

    KSPIN_LOCK ListLock;
    LIST_ENTRY Miniports;
    LIST_ENTRY Adapters;
} WDI_GLOBALS, *PWDI_GLOBALS;

extern WDI_GLOBALS WdiGlobals;

/* One per WLAN miniport driver */
typedef struct _WDI_MINIPORT
{
    LIST_ENTRY Link;
    PDRIVER_OBJECT DriverObject;

    /* What NDIS hands the wrappers, the IHV's or this block when it gave none */
    NDIS_HANDLE DriverContext;
    BOOLEAN OwnDriverContext;
    NDIS_HANDLE NdisDriverHandle;

    /* The IHV's handlers, OID handlers cleared since those go through NDIS */
    NDIS_MINIPORT_DRIVER_CHARACTERISTICS Ndis;
    NDIS_MINIPORT_DRIVER_WDI_CHARACTERISTICS Wdi;
    NDIS_WDI_INIT_PARAMETERS InitParameters;
} WDI_MINIPORT, *PWDI_MINIPORT;

/* The parts of WDI_GET_ADAPTER_CAPABILITIES bring-up needs */
typedef struct _WDI_CAPABILITIES
{
    UINT32 MtuSize;
    UINT32 MaxMulticastListSize;
    UINT16 BackFillSize;
    WDI_MAC_ADDRESS PermanentAddress;
    UINT32 MaxTxRate;
    UINT32 MaxRxRate;
    BOOLEAN HardwareRadioOn;
    BOOLEAN SoftwareRadioOn;
    BOOLEAN ActionFramesSupported;
    BOOLEAN NonWdiOidsSupported;

    PVOID NativeStorage;
    ULONG PhyCount;
    PDOT11_PHY_ATTRIBUTES Phys;
    DOT11_EXTSTA_ATTRIBUTES Station;

    BOOLEAN HasDataPath;
    UINT32 InterconnectType;
    UINT8 MaxNumPeers;
    UINT8 TxTargetPriorityQueueing;
    UINT16 TxMaxScatterGatherElements;
    UINT8 TxExplicitSendComplete;
    UINT16 TxMinEffectiveFrameSize;
    UINT16 TxFrameSizeGranularity;
    UINT8 RxTxForwarding;
    UINT32 RxMaxThroughput;
} WDI_CAPABILITIES, *PWDI_CAPABILITIES;

typedef struct _WDI_PORT
{
    BOOLEAN InUse;
    WDI_PORT_ID PortId;
    NDIS_PORT_NUMBER NdisPortNumber;
    UINT16 OpModeMask;
    WDI_MAC_ADDRESS Address;
} WDI_PORT, *PWDI_PORT;

/* A WDI message on its way to the device. The request outlives a waiter that gave up on it */
typedef struct _WDI_REQUEST
{
    NDIS_OID_REQUEST Oid;
    struct _WDI_ADAPTER *Adapter;
    KEVENT Done;
    LONG State;
    NDIS_STATUS Status;
    UINT16 MessageId;
    ULONG InputLength;
    ULONG BytesWritten;
    ULONG BytesNeeded;
    ULONG BufferLength;
    UCHAR Buffer[ANYSIZE_ARRAY];
} WDI_REQUEST, *PWDI_REQUEST;

/* Hands a request to the device; the transport finishes it with WdiCompleteRequest */
typedef
VOID
NTAPI
WDI_SEND_REQUEST(
    _In_ struct _WDI_ADAPTER *Adapter,
    _In_ PWDI_REQUEST Request);
typedef WDI_SEND_REQUEST *PWDI_SEND_REQUEST;

#define WDI_REQUEST_PENDING                 0
#define WDI_REQUEST_COMPLETED               1
#define WDI_REQUEST_ABANDONED               2

/* The beacon or probe response body a scan keeps for a network. A connect
   hands it back whole, so the miniport can build the association from it */
#define WDI_MAX_BEACON_LENGTH               1024

/* The miniport's own context for a scanned network, returned on connect */
#define WDI_MAX_BSS_CONTEXT_LENGTH          64

/* Timestamp, beacon interval and capability precede the IEs in a body */
#define WDI_FRAME_BODY_FIXED_LENGTH         12

/* A network seen by a scan */
typedef struct _WDI_BSS
{
    WDI_MAC_ADDRESS Bssid;
    UCHAR SsidLength;
    UCHAR Ssid[32];
    INT32 Rssi;
    UINT32 LinkQuality;
    UINT32 Channel;
    UINT32 BandId;
    UINT16 Capability;
    UINT16 BeaconLength;
    BOOLEAN FrameIsProbe;
    BOOLEAN FrameTruncated;
    UINT16 ContextLength;
    UCHAR Context[WDI_MAX_BSS_CONTEXT_LENGTH];
    UCHAR Beacon[WDI_MAX_BEACON_LENGTH];
} WDI_BSS, *PWDI_BSS;

#define WDI_MAX_BSS                         64

/* What an OID_DOT11_SCAN_REQUEST asked for, kept until its work item runs */
typedef struct _WDI_PENDING_SCAN
{
    PVOID RequestId;
    WDI_MAC_ADDRESS Bssid;
    UINT32 ScanType;
    UINT32 Trigger;
    ULONG SsidCount;
    PDOT11_SSID Ssids;
    ULONG IeLength;
    PUCHAR Ies;
    UCHAR Data[ANYSIZE_ARRAY];
} WDI_PENDING_SCAN, *PWDI_PENDING_SCAN;
typedef const WDI_PENDING_SCAN *PCWDI_PENDING_SCAN;

/* Packed lengths of the WDI wire structures a BSS entry and a connect carry.
   The connection settings grew with the WDI version, so its length is picked
   at build time and the buffer holds the largest form */
#define WDI_SIGNAL_INFO_LENGTH              8
#define WDI_CHANNEL_INFO_LENGTH             8
#define WDI_CONNECTION_SETTINGS_MAX_LENGTH  15

/* A received message, WDI header first */
typedef struct _WDI_MESSAGE
{
    UINT16 MessageId;
    ULONG Length;
    PUCHAR Buffer;
} WDI_MESSAGE, *PWDI_MESSAGE;

typedef enum _WDI_PAUSE_STEP
{
    WdiPauseIdle,
    WdiPauseAbort,
    WdiPauseStop,
    WdiPauseFlush,
    WdiPauseDrain
} WDI_PAUSE_STEP;

typedef struct _WDI_ADAPTER
{
    LIST_ENTRY Link;
    PWDI_MINIPORT Miniport;
    NDIS_HANDLE MiniportAdapterHandle;
    NDIS_HANDLE MiniportAdapterContext;
    ULONG PeerVersion;
    ULONG Progress;
    LONG ShutDown;
    BOOLEAN SurpriseRemoved;

    /* Registry knobs */
    ULONG TaskTimeout;
    ULONG CommandTimeout;
    ULONG UnreachableThreshold;
    BOOLEAN SoftwareRadioOff;

    /* OpenAdapter and CloseAdapter finish through the init parameters */
    KEVENT OpenCloseDone;
    NDIS_STATUS OpenCloseStatus;

    /* One command at a time, and one task at a time; a task holds the device
       only until its command is answered, then waits for its ending indication */
    PWDI_SEND_REQUEST SendRequest;
    KEVENT CommandLock;
    KEVENT TaskLockout;
    LONG NextTransactionId;

    /* Commands or tasks that never came back; never cleared until the device restarts */
    LONG HungCommands;
    KSPIN_LOCK TaskLock;
    BOOLEAN TaskArmed;
    UINT16 TaskCompletion;
    UINT32 TaskTransactionId;
    WDI_PORT_ID TaskPortId;
    KEVENT TaskDone;
    WDI_MESSAGE TaskResult;

    /* Data path */
    NDIS_WDI_DATA_API DataApi;
    NDIS_MINIPORT_WDI_DATA_HANDLERS DataHandlers;
    TAL_TXRX_HANDLE TalTxRx;
    UINT32 FrameExtraSpace;
    USHORT FrameSize;
    BOOLEAN FrameLookasideReady;
    NPAGED_LOOKASIDE_LIST FrameLookaside;
    UINT16 MaxOutstandingTransfers;

    /* Sends wait here to be pulled by the miniport's TxDequeue, and the ones
       handed out wait by frame id for a send complete */
    KSPIN_LOCK TxLock;
    LIST_ENTRY TxQueue;
    ULONG TxQueued;
    ULONG TxTransfers;
    ULONG TxOwned;
    ULONG TxPause[32];
    ULONG TxPeerPause[32];
    ULONG TxProgress;
    ULONG TxOrder;
    BOOLEAN TxScheduling;
    BOOLEAN TxStopping;
    WDI_PEER_ID TxPeer;
    WDI_EXTENDED_TID TxTid;
    KEVENT TxIdle;
    PWDI_FRAME_METADATA TxOutstanding[WDI_MAX_TX_FRAMES];
    ULONG TxNextId;

    WDI_CAPABILITIES Caps;
    WDI_PORT Ports[WDI_MAX_PORTS];

    /* Pause and restart finish on a work item */
    NDIS_HANDLE StateWorkItem;
    BOOLEAN Pausing;
    BOOLEAN RxStopped;
    LONG RxIndications;
    LONG RxFrameCount;
    BOOLEAN PauseWaiting;
    WDI_PAUSE_STEP PauseStep;
    NDIS_IO_WORKITEM_ROUTINE ResumePause;
    PNDIS_MINIPORT_PAUSE_PARAMETERS PauseParameters;
    PNDIS_MINIPORT_RESTART_PARAMETERS RestartParameters;

    /* Scans run on their own work item; halt waits for the one in flight.
       A request that comes while one runs waits in NextScan */
    NDIS_HANDLE ScanWorkItem;
    KEVENT ScanIdle;
    KSPIN_LOCK ScanLock;
    BOOLEAN ScanRunning;
    PWDI_PENDING_SCAN NextScan;
    KSPIN_LOCK BssLock;
    ULONG BssCount;
    WDI_BSS Bss[WDI_MAX_BSS];

    /* Native 802.11 control state, set through the dot11 OIDs */
    ULONG OperationMode;
    BOOLEAN HasDesiredSsid;
    UCHAR DesiredSsidLength;
    UCHAR DesiredSsid[32];
    WDI_MAC_ADDRESS DesiredBssid;
    BOOLEAN HasDesiredBssid;

    /* The auth and cipher a connect asks for, as dot11 values, open by default */
    ULONG DesiredAuth;
    ULONG DesiredUnicastCipher;
    ULONG DesiredMulticastCipher;

    /* Connects run on their own work item */
    NDIS_HANDLE ConnectWorkItem;
    KEVENT ConnectIdle;
    BOOLEAN Connecting;

    KSPIN_LOCK StationLock;
    BOOLEAN Connected;
    BOOLEAN LinkUp;
    BOOLEAN PortAuthorized;
    BOOLEAN PairwiseKeyInstalled;
    BOOLEAN GroupKeyInstalled;
    ULONG AssociationId;
    USHORT RequestLength;
    BOOLEAN Reassociation;
    UCHAR AssociationRequest[2304];
    BOOLEAN StationPeerValid;
    BOOLEAN PeerDeletePending;
    WDI_PEER_ID DeletingPeerId;
    WDI_MAC_ADDRESS StationPeerAddress;
    ULONG TxRate;
    ULONG RxRate;
    UCHAR LinkQuality;
    WDI_MAC_ADDRESS ConnectedBssid;
    WDI_PEER_ID StationPeerId;

    /* What the station wakes on in the next sleep, valid when the OS armed any */
    BOOLEAN PmParametersValid;
    NDIS_PM_PARAMETERS PmParameters;

    /* The station left its AP for a sleep and goes back to it on resume */
    BOOLEAN ReconnectAtResume;

    /* A WiFiCx client powers its hardware from its own WDF callbacks and gets no power command */
    BOOLEAN ClientPowersDevice;
} WDI_ADAPTER, *PWDI_ADAPTER;

#define WDI_EAPOL_ETHERTYPE 0x888E

/* Frames the IHV allocates metadata for, the metadata sits after this header */
typedef struct _WDI_FRAME
{
    ULONG Size;
    ULONG Order;
    WDI_TX_FRAME_STATUS Result;
    UCHAR Dequeued : 1;
    UCHAR Transferred : 1;
    UCHAR Sent : 1;
    UCHAR SendFailed : 1;
    UCHAR Injected : 1;
    UCHAR Postponed : 1;
    WDI_FRAME_METADATA Metadata;
} WDI_FRAME, *PWDI_FRAME;

C_ASSERT(FIELD_OFFSET(WDI_FRAME, Metadata) == 16);

/* driver.c */

PWDI_ADAPTER
NTAPI
WdiFindAdapterByHandle(
    _In_ NDIS_HANDLE MiniportAdapterHandle);

PWDI_ADAPTER
NTAPI
WdiFindAdapterByContext(
    _In_ NDIS_HANDLE MiniportAdapterContext);

/* miniport.c */

NDIS_HOOK_REGISTER_WDI_DRIVER WdiRegisterDriver;
NDIS_HOOK_DEREGISTER_WDI_DRIVER WdiDeregisterDriver;
WDI_SEND_REQUEST WdiSendOidRequest;

/* adapter.c */

NDIS_STATUS
NTAPI
WdiInitializeAdapter(
    _In_ PWDI_ADAPTER Adapter,
    _In_ PNDIS_MINIPORT_INIT_PARAMETERS InitParameters);

VOID
NTAPI
WdiHaltAdapter(
    _In_ PWDI_ADAPTER Adapter);

/* command.c */

VOID
NTAPI
WdiInitializeCommands(
    _In_ PWDI_ADAPTER Adapter);

NDIS_STATUS
NTAPI
WdiSendCommand(
    _In_ PWDI_ADAPTER Adapter,
    _In_ UINT16 MessageId,
    _In_ WDI_PORT_ID PortId,
    _In_reads_bytes_(TlvLength) const UCHAR *Tlvs,
    _In_ ULONG TlvLength,
    _In_ BOOLEAN Task,
    _Out_opt_ PWDI_MESSAGE Result);

VOID
NTAPI
WdiFreeMessage(
    _Inout_ PWDI_MESSAGE Message);

VOID
NTAPI
WdiCompleteRequest(
    _In_ PWDI_REQUEST Request,
    _In_ NDIS_STATUS Status,
    _In_ ULONG BytesWritten,
    _In_ ULONG BytesNeeded);

VOID
NTAPI
WdiOidRequestComplete(
    _In_ PWDI_ADAPTER Adapter,
    _In_ PNDIS_OID_REQUEST OidRequest,
    _In_ NDIS_STATUS Status);

VOID
NTAPI
WdiReceiveIndication(
    _In_ PWDI_ADAPTER Adapter,
    _In_ UINT16 MessageId,
    _In_reads_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length);

VOID
NTAPI
WdiIndication(
    _In_ PWDI_ADAPTER Adapter,
    _In_ PNDIS_STATUS_INDICATION StatusIndication);

/* config.c */

VOID
NTAPI
WdiReadKnobs(
    _In_ PWDI_ADAPTER Adapter);

BOOLEAN
NTAPI
WdiReadConfiguredAddress(
    _In_ PWDI_ADAPTER Adapter,
    _Out_ PWDI_MAC_ADDRESS Address);

/* tlv.c */

ULONG
NTAPI
WdiTlvPut(
    _Out_writes_bytes_opt_(4 + Length) PUCHAR Buffer,
    _In_ UINT16 Type,
    _In_reads_bytes_opt_(Length) const VOID *Value,
    _In_ UINT16 Length);

BOOLEAN
NTAPI
WdiTlvFind(
    _In_reads_bytes_(Length) const UCHAR *Tlvs,
    _In_ ULONG Length,
    _In_ UINT16 Type,
    _Outptr_result_bytebuffer_(*ValueLength) const UCHAR **Value,
    _Out_ PUSHORT ValueLength);

NDIS_STATUS
NTAPI
WdiParseCapabilities(
    _In_ ULONG PeerVersion,
    _In_reads_bytes_(Length) const UCHAR *Tlvs,
    _In_ ULONG Length,
    _Out_ PWDI_CAPABILITIES Caps);

ULONG
NTAPI
WdiBuildAdapterConfiguration(
    _In_ PWDI_ADAPTER Adapter,
    _In_opt_ PCWDI_MAC_ADDRESS ConfiguredAddress,
    _Out_writes_bytes_opt_(return) PUCHAR Buffer);

ULONG
NTAPI
WdiBuildCreatePort(
    _In_ UINT16 OpModeMask,
    _In_ NDIS_PORT_NUMBER NdisPortNumber,
    _Out_writes_bytes_opt_(return) PUCHAR Buffer);

NDIS_STATUS
NTAPI
WdiParsePortAttributes(
    _In_reads_bytes_(Length) const UCHAR *Tlvs,
    _In_ ULONG Length,
    _Out_ PWDI_MAC_ADDRESS Address,
    _Out_ WDI_PORT_ID *PortId);

BOOLEAN
NTAPI
WdiTlvNext(
    _In_reads_bytes_(Length) const UCHAR *Tlvs,
    _In_ ULONG Length,
    _Inout_ PULONG Offset,
    _Out_ PUSHORT Type,
    _Outptr_result_bytebuffer_(*ValueLength) const UCHAR **Value,
    _Out_ PUSHORT ValueLength);

ULONG
NTAPI
WdiBuildScan(
    _In_ PCWDI_PENDING_SCAN Scan,
    _Out_writes_bytes_opt_(return) PUCHAR Buffer);

VOID
NTAPI
WdiLogTlvs(
    _In_z_ PCSTR What,
    _In_ UINT16 MessageId,
    _In_reads_bytes_(Length) const UCHAR *Tlvs,
    _In_ ULONG Length);

BOOLEAN
NTAPI
WdiParseRadioStatus(
    _In_reads_bytes_(Length) const UCHAR *Tlvs,
    _In_ ULONG Length,
    _Out_ PBOOLEAN HardwareOn,
    _Out_ PBOOLEAN SoftwareOn);

BOOLEAN
NTAPI
WdiParseBssEntry(
    _In_reads_bytes_(Length) const UCHAR *Entry,
    _In_ ULONG Length,
    _Out_ PWDI_BSS Bss);

/* control.c */

NDIS_STATUS
NTAPI
WdiHandleOidRequest(
    _In_ PWDI_ADAPTER Adapter,
    _In_ PNDIS_OID_REQUEST OidRequest);

VOID
NTAPI
WdiIndicateScanConfirm(
    _In_ PWDI_ADAPTER Adapter,
    _In_opt_ PVOID RequestId,
    _In_ NDIS_STATUS ScanStatus);

VOID
NTAPI
WdiSetAssociation(
    _In_ PWDI_ADAPTER Adapter,
    _In_ PCWDI_MAC_ADDRESS Bssid,
    _In_ BOOLEAN Authorized);

VOID
NTAPI
WdiClearAssociation(
    _In_ PWDI_ADAPTER Adapter,
    _In_opt_ PCWDI_MAC_ADDRESS Bssid,
    _In_ ULONG Reason);

VOID
NTAPI
WdiIndicateLinkState(
    _In_ PWDI_ADAPTER Adapter,
    _In_ BOOLEAN Connected);

NDIS_STATUS
NTAPI
WdiDisconnectStation(
    _In_ PWDI_ADAPTER Adapter,
    _In_ PWDI_PORT Port);

VOID
NTAPI
WdiIndicateAssociation(
    _In_ PWDI_ADAPTER Adapter,
    _In_ PCWDI_MAC_ADDRESS Bssid,
    _In_ ULONG AssocStatus);

VOID
NTAPI
WdiIndicateConnectionComplete(
    _In_ PWDI_ADAPTER Adapter,
    _In_ ULONG ConnectStatus);

VOID
NTAPI
WdiIndicateDisassociation(
    _In_ PWDI_ADAPTER Adapter,
    _In_ PCWDI_MAC_ADDRESS Bssid,
    _In_ ULONG Reason);

NDIS_STATUS
NTAPI
WdiStartConnect(
    _In_ PWDI_ADAPTER Adapter);

/* power.c */

NDIS_STATUS
NTAPI
WdiSetPower(
    _In_ PWDI_ADAPTER Adapter,
    _In_ NDIS_DEVICE_POWER_STATE State,
    _In_ BOOLEAN ArmedForWake,
    _In_ BOOLEAN SelectiveSuspend);

/* scan.c */

NDIS_STATUS
NTAPI
WdiParseScanRequest(
    _In_reads_bytes_(Length) const DOT11_SCAN_REQUEST_V2 *Request,
    _In_ ULONG Length,
    _Outptr_ PWDI_PENDING_SCAN *Scan);

VOID
NTAPI
WdiStartScan(
    _In_ PWDI_ADAPTER Adapter,
    _In_ __drv_aliasesMem PWDI_PENDING_SCAN Scan);

VOID
NTAPI
WdiWaitForScan(
    _In_ PWDI_ADAPTER Adapter);

VOID
NTAPI
WdiRecordBssList(
    _In_ PWDI_ADAPTER Adapter,
    _In_reads_bytes_(Length) const UCHAR *Tlvs,
    _In_ ULONG Length);

/* datapath.c */

VOID
NTAPI
WdiSetDataApi(
    _Out_ PNDIS_WDI_DATA_API DataApi);

VOID
NTAPI
WdiInitializeSendQueue(
    _In_ PWDI_ADAPTER Adapter);

VOID
NTAPI
WdiQueueSend(
    _In_ PWDI_ADAPTER Adapter,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ ULONG SendFlags);

VOID
NTAPI
WdiCancelSends(
    _In_ PWDI_ADAPTER Adapter,
    _In_ PVOID CancelId);

BOOLEAN
NTAPI
WdiPauseDataPath(
    _In_ PWDI_ADAPTER Adapter,
    _In_ NDIS_IO_WORKITEM_ROUTINE Resume);

VOID
NTAPI
WdiRestartDataPath(
    _In_ PWDI_ADAPTER Adapter);

VOID
NTAPI
WdiStopSends(
    _In_ PWDI_ADAPTER Adapter);

VOID
NTAPI
WdiFlushSends(
    _In_ PWDI_ADAPTER Adapter,
    _In_ NDIS_STATUS Status);

NDIS_STATUS
NTAPI
WdiCreateFrameLookaside(
    _In_ PWDI_ADAPTER Adapter);

VOID
NTAPI
WdiDeleteFrameLookaside(
    _In_ PWDI_ADAPTER Adapter);
