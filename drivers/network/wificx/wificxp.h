/*
 * PROJECT:     ReactOS WiFiCx
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Private declarations
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <ntddk.h>
#include <ntstrsafe.h>
#include <wdf.h>
#include <netadaptercx.h>
#include "../netadaptercx/reactos/inc/wdfcx.h"
#include <wdfldr.h>
#include "../netadaptercx/reactos/inc/netfuncenum.h"
#include "../netadaptercx/reactos/inc/netadapterextension_p.h"
#include <wificx.h>
#include "../wdiwifi/wdiwifi.h"

#define WX_TAG                              'xCiW'

/* The newest client version served, and the table sizes that go with it */
#define WX_VERSION_MAJOR                    1
#define WX_VERSION_MINOR                    2
#define WX_FUNCTION_COUNT                   WifiFunctionTableNumEntries
#define WX_STRUCTURE_COUNT                  WIFI_STRUCTURE_TABLE_NUM_ENTRIES

/* Client versions compare as major in the high word */
#define WX_VERSION(Major, Minor)            (((ULONG)(Major) << 16) | (Minor))

/* NETADAPTERs one device can have at once */
#define WX_MAX_ADAPTERS                     9

/* Wake sources an adapter can report, one per WIFI_WAKE_SOURCE_TYPE */
#define WX_WAKE_SOURCE_COUNT                6

#ifndef BUGCODE_WIFIADAPTER_DRIVER
#define BUGCODE_WIFIADAPTER_DRIVER          0x000001DE
#endif

/* What the client sees as WIFI_DRIVER_GLOBALS, and what sits in front of it */
typedef struct _WX_CLIENT
{
    ULONG Signature;
    ULONG Version;
    WDF_CLASS_VERSION BoundVersion;
    PWDF_COMPONENT_GLOBALS ComponentGlobals;
    WIFI_DRIVER_GLOBALS Public;
} WX_CLIENT, *PWX_CLIENT;

#define WX_CLIENT_SIGNATURE                 'lCxW'

/* Client mistakes the verifier reports, the first parameter of the bugcheck */
typedef enum _WX_VIOLATION
{
    WxViolationBadGlobals = 0,
    WxViolationNotPassive = 1,
    WxViolationAboveDispatch = 2,
    WxViolationStructureSize = 3,
    WxViolationBadWakeReason = 4,
    WxViolationBadOffloadList = 5,
    WxViolationBadWakeSourceList = 6,
    WxViolationNotInitialized = 7,
    WxViolationBadDemuxType = 8,
    WxViolationBadDemuxRange = 9,
    WxViolationWakeReasonNotDisarming = 10,
    WxViolationDeprecatedField = 11,
    WxViolationActionFrameWakeCapability = 13,
    WxViolationActionFrameWakeParameters = 14
} WX_VIOLATION;

/* The device's power transition, which decides what the power lists hold */
typedef enum _WX_POWER_TRANSITION
{
    WxPowerSteady = 0,
    WxPowerEnteringD0 = 1,
    WxPowerLeavingD0 = 2
} WX_POWER_TRANSITION;

/* Port types, as the WDI port bits they are created with */
#define WX_PORT_STATION                     0x00000001
#define WX_PORT_WIFI_DIRECT_ROLE            0x00000008
#define WX_PORT_SECONDARY_STATION           0x00000010
#define WX_PORT_NAN                         0x00000040

typedef struct _WX_DEVICE *PWX_DEVICE;

/* A list of offloads or wake sources handed to the client, kept in its Reserved space */
typedef struct _WX_LIST
{
    ULONG Signature;
    struct _WX_LIST_ENTRY *First;
    SIZE_T Count;
} WX_LIST, *PWX_LIST;

typedef struct _WX_LIST_ENTRY
{
    struct _WX_LIST_ENTRY *Next;
    ULONG Type;
    NETADAPTER Adapter;
} WX_LIST_ENTRY, *PWX_LIST_ENTRY;

#define WX_OFFLOAD_LIST_SIGNATURE           'LOxW'
#define WX_WAKE_LIST_SIGNATURE              'LWxW'

C_ASSERT(sizeof(WX_LIST) <= sizeof(((WIFI_POWER_OFFLOAD_LIST *)0)->Reserved));
C_ASSERT(sizeof(WX_LIST) <= sizeof(((WIFI_WAKE_SOURCE_LIST *)0)->Reserved));

/* An RSN rekey offload the OS added; the WIFIPOWEROFFLOAD handle points here */
typedef struct _WX_REKEY_OFFLOAD
{
    WX_LIST_ENTRY Entry;
    struct _WX_REKEY_OFFLOAD *NextOwned;
    BOOLEAN Stale;
    ULONG ProtocolOffloadId;
    UINT64 ReplayCounter;
    ULONG KCKLength;
    ULONG KEKLength;
    UCHAR KCK[WIFI_RSN_MAX_CIPHER_KEY_LENGTH];
    UCHAR KEK[WIFI_RSN_MAX_CIPHER_KEY_LENGTH];
} WX_REKEY_OFFLOAD, *PWX_REKEY_OFFLOAD;

/* NETADAPTER context */
typedef struct _WX_ADAPTER
{
    NETADAPTER Adapter;
    PWX_DEVICE Device;
    NDIS_HANDLE NdisHandle;
    BOOLEAN Initialized;
    WIFI_ADAPTER_TYPE Type;
    ULONG PortType;
    WDI_PORT_ID PortId;

    /* Power management the client allowed and the OS asked for */
    WIFI_ADAPTER_POWER_OFFLOAD_RSN_REKEY_CAPABILITIES RekeyCapabilities;
    WIFI_ADAPTER_WAKE_CAPABILITIES WakeCapabilities;
    ULONG EnabledWakeEvents;
    ULONG EnabledProtocolOffloads;
    WX_LIST_ENTRY WakeSources[WX_WAKE_SOURCE_COUNT];

    /* Newest first, the way the OS added them */
    KSPIN_LOCK OffloadLock;
    PWX_REKEY_OFFLOAD RekeyOffloads;
} WX_ADAPTER, *PWX_ADAPTER;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(WX_ADAPTER, WxGetAdapter);

/* NETADAPTER_INIT context, the kind of adapter the client is asked to create */
typedef struct _WX_ADAPTER_INIT
{
    WIFI_ADAPTER_TYPE Type;
} WX_ADAPTER_INIT, *PWX_ADAPTER_INIT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(WX_ADAPTER_INIT, WxGetAdapterInit);

/* WIFIREQUEST context */
typedef struct _WX_REQUEST
{
    PWX_DEVICE Device;
    PWDI_REQUEST Request;
    UINT16 MessageId;
    PVOID Buffer;
    ULONG InputLength;
    ULONG OutputLength;
    ULONG BytesNeeded;
} WX_REQUEST, *PWX_REQUEST;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(WX_REQUEST, WxGetRequest);

/* WIFIDIRECTDEVICE context */
typedef struct _WX_WFD_DEVICE
{
    PWX_DEVICE Device;
    BOOLEAN Initialized;
    WDI_PORT_ID PortId;
} WX_WFD_DEVICE, *PWX_WFD_DEVICE;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(WX_WFD_DEVICE, WxGetWfdDevice);

/* The init block a WIFIDIRECT_DEVICE_INIT points at */
struct _WIFIDIRECT_DEVICE_INIT
{
    ULONG Signature;
    PWX_DEVICE Device;
    WDI_PORT_ID PortId;
    WIFIDIRECTDEVICE Created;
};

#define WX_WFD_INIT_SIGNATURE               'IWxW'

/* WDFDEVICE context */
typedef struct _WX_DEVICE
{
    WDFDEVICE Device;
    PWX_CLIENT Client;
    WIFI_DEVICE_CONFIG Config;

    /* The upper edge; its NDIS handle is the station adapter's */
    WDI_ADAPTER Ue;
    BOOLEAN UeReady;

    /* Capabilities the client reported, with the lists they point at copied */
    BOOLEAN HaveDeviceCapabilities;
    WIFI_DEVICE_CAPABILITIES DeviceCapabilities;
    BOOLEAN HaveStationCapabilities;
    WIFI_STATION_CAPABILITIES StationCapabilities;
    PDOT11_AUTH_CIPHER_PAIR UnicastPairs;
    PDOT11_AUTH_CIPHER_PAIR MulticastPairs;
    PDOT11_AUTH_CIPHER_PAIR MulticastMgmtPairs;
    WIFI_STA_BANDS_COMBINATION *SecondaryStaBands;
    WDI_MAC_ADDRESS *MloAddresses;
    RSNA_AKM_SUITE *Akms;
    WDI_CIPHER_ALGORITHM *FipsCiphers;
    BOOLEAN HaveWfdCapabilities;
    WIFI_WIFIDIRECT_CAPABILITIES WfdCapabilities;
    ULONG BandCount;
    WDI_BAND_ID *BandIds;
    ULONG PhyCount;
    WDI_PHY_TYPE *PhyTypes;
    ULONG MaxDataRate;

    /* Adapters by creation, the station one first */
    FAST_MUTEX AdapterLock;
    PWX_ADAPTER Adapters[WX_MAX_ADAPTERS];
    NETADAPTER StationAdapter;

    LONG SurpriseRemoved;
    BOOLEAN ArmedForWake;

    /* Wake reasons may only be reported between pre and post disarm */
    BOOLEAN Disarming;

    /* Cleared while the device leaves or enters D0; removed offloads wait for it */
    BOOLEAN Working;
    LONG PowerTransition;
} WX_DEVICE;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(WX_DEVICE, WxGetDevice);

/* NetAdapterCx calls past the public 2.4 wrappers */

#define WX_NETCX(Type, Name) ((Type)NetFunctions[Name##TableIndex])

typedef NTSTATUS (NTAPI *PFN_WX_NET_DRIVER_EXTENSION_INITIALIZE)(PNET_DRIVER_GLOBALS, WDFDRIVER, const NET_DRIVER_EXTENSION_CONFIG *);
typedef NETADAPTER (NTAPI *PFN_WX_NET_ADAPTER_INIT_GET_CREATED_ADAPTER)(PNET_DRIVER_GLOBALS, NETADAPTER_INIT *);
typedef NETADAPTEREXT_INIT *(NTAPI *PFN_WX_NET_ADAPTER_EXTENSION_INIT_ALLOCATE)(PNET_DRIVER_GLOBALS, NETADAPTER_INIT *);
typedef VOID (NTAPI *PFN_WX_NET_ADAPTER_EXTENSION_INIT_SET_OID_PREPROCESS)(PNET_DRIVER_GLOBALS, NETADAPTEREXT_INIT *, PFN_NET_ADAPTER_PRE_PROCESS_OID_REQUEST);
typedef VOID (NTAPI *PFN_WX_NET_ADAPTER_DISPATCH_PREPROCESSED_OID)(PNET_DRIVER_GLOBALS, NETADAPTER, NDIS_OID_REQUEST *, WDFCONTEXT);
typedef VOID (NTAPI *PFN_WX_NETEX_ADAPTER_INIT_SET_DIRECT_OID_PREPROCESS)(PNET_DRIVER_GLOBALS, NETADAPTEREXT_INIT *, PFN_NETEX_ADAPTER_PREPROCESS_DIRECT_OID);
typedef NTSTATUS (NTAPI *PFN_WX_NETEX_ADAPTER_DISPATCH_PREPROCESSED_DIRECT_OID)(PNET_DRIVER_GLOBALS, NETADAPTER, NDIS_OID_REQUEST *, WDFCONTEXT);
typedef WDFOBJECT (NTAPI *PFN_WX_NET_ADAPTER_GET_PARENT)(PNET_DRIVER_GLOBALS, NETADAPTER);
typedef VOID (NTAPI *PFN_WX_NET_ADAPTER_EXTENSION_SET_PM_CAPABILITIES)(PNET_DRIVER_GLOBALS, NETADAPTER, const NET_ADAPTER_NDIS_PM_CAPABILITIES *);
typedef NTSTATUS (NTAPI *PFN_WX_NET_ADAPTER_INIT_ALLOCATE_CONTEXT)(PNET_DRIVER_GLOBALS, NETADAPTER_INIT *, PWDF_OBJECT_ATTRIBUTES, PVOID *);
typedef PVOID (NTAPI *PFN_WX_NET_ADAPTER_INIT_GET_TYPED_CONTEXT)(PNET_DRIVER_GLOBALS, NETADAPTER_INIT *, PCWDF_OBJECT_CONTEXT_TYPE_INFO);
typedef VOID (NTAPI *PFN_WX_NET_ADAPTER_EXTENSION_INIT_SET_POWER_POLICY)(PNET_DRIVER_GLOBALS, NETADAPTEREXT_INIT *, const NET_ADAPTER_EXTENSION_POWER_POLICY_CALLBACKS *);
typedef VOID (NTAPI *PFN_WX_NET_ADAPTER_COMPLETE_OID)(PNET_DRIVER_GLOBALS, NETADAPTER, NDIS_OID_REQUEST *, NDIS_STATUS);
typedef NTSTATUS (NTAPI *PFN_WX_NET_ADAPTER_SET_NATIVE_80211_ATTRIBUTES)(PNET_DRIVER_GLOBALS, NETADAPTER, NDIS_MINIPORT_ADAPTER_NATIVE_802_11_ATTRIBUTES *);
typedef VOID (NTAPI *PFN_WX_NET_ADAPTER_INDICATE_MINIPORT_STATUS)(PNET_DRIVER_GLOBALS, NETADAPTER, NDIS_STATUS_INDICATION *);
typedef VOID (NTAPI *PFN_WX_NET_ADAPTER_WIFI_PEER)(PNET_DRIVER_GLOBALS, NETADAPTER, const NET_EUI48_ADDRESS *);
typedef VOID (NTAPI *PFN_WX_NET_ADAPTER_INIT_ADD_TX_DEMUX)(PNET_DRIVER_GLOBALS, NETADAPTER_INIT *, const NET_ADAPTER_TX_DEMUX *);
typedef UINT8 (NTAPI *PFN_WX_NET_TX_QUEUE_GET_DEMUX_WMM_INFO)(PNET_DRIVER_GLOBALS, NETPACKETQUEUE);
typedef NDIS_HANDLE (NTAPI *PFN_WX_NET_ADAPTER_WDM_GET_NDIS_HANDLE)(PNET_DRIVER_GLOBALS, NETADAPTER);
typedef VOID (NTAPI *PFN_WX_NET_TX_QUEUE_GET_DEMUX_PEER_ADDRESS)(PNET_DRIVER_GLOBALS, NETPACKETQUEUE, NET_EUI48_ADDRESS *);

/* driver.c */

extern WDFDRIVER WxDriver;

/* api.c */

VOID
NTAPI
WxBuildExportTable(
    _Out_writes_(WX_FUNCTION_COUNT) WIFIFUNC *Table);

extern const size_t WxStructureSizes[WX_STRUCTURE_COUNT];

VOID
NTAPI
WxReportViolation(
    _In_opt_ PWX_CLIENT Client,
    _In_ BOOLEAN Fatal,
    _In_ WX_VIOLATION Violation,
    _In_ ULONG_PTR Parameter1,
    _In_ ULONG_PTR Parameter2);

/* device.c */

NTSTATUS
NTAPI
WxDeviceInitConfig(
    _In_ PWX_CLIENT Client,
    _Inout_ PWDFDEVICE_INIT DeviceInit);

NTSTATUS
NTAPI
WxDeviceInitialize(
    _In_ PWX_CLIENT Client,
    _In_ WDFDEVICE Device,
    _In_ const WIFI_DEVICE_CONFIG *Config);

NTSTATUS
NTAPI
WxSetDeviceCapabilities(
    _In_ PWX_DEVICE WxDevice,
    _In_ const WIFI_DEVICE_CAPABILITIES *Capabilities);

NTSTATUS
NTAPI
WxSetStationCapabilities(
    _In_ PWX_DEVICE WxDevice,
    _In_ const WIFI_STATION_CAPABILITIES *Capabilities);

NTSTATUS
NTAPI
WxSetWfdCapabilities(
    _In_ PWX_DEVICE WxDevice,
    _In_ const WIFI_WIFIDIRECT_CAPABILITIES *Capabilities);

NTSTATUS
NTAPI
WxSetBandCapabilities(
    _In_ PWX_DEVICE WxDevice,
    _In_ const WIFI_BAND_CAPABILITIES *Capabilities);

NTSTATUS
NTAPI
WxSetPhyCapabilities(
    _In_ PWX_DEVICE WxDevice,
    _In_ const WIFI_PHY_CAPABILITIES *Capabilities);

NTSTATUS
NTAPI
WxCreateAdapter(
    _In_ PWX_DEVICE WxDevice,
    _In_ WIFI_ADAPTER_TYPE Type,
    _Out_ NETADAPTER *Adapter);

/* request.c */

WDI_SEND_REQUEST WxSendRequest;

VOID
NTAPI
WxCompleteRequest(
    _In_ WIFIREQUEST Request,
    _In_ NTSTATUS Status,
    _In_ ULONG BytesWritten);

VOID
NTAPI
WxReceiveIndication(
    _In_ PWX_DEVICE WxDevice,
    _In_ UINT16 MessageId,
    _In_ WDFMEMORY Data);

/* adapter.c */

NTSTATUS
NTAPI
WxAdapterInitialize(
    _In_ NETADAPTER Adapter);

VOID
NTAPI
WxConfigureAdapterExtension(
    _In_ NETADAPTEREXT_INIT *ExtensionInit);

ULONG
NTAPI
WxWakeEventsFromCapabilities(
    _In_ const WIFI_ADAPTER_WAKE_CAPABILITIES *Capabilities);

VOID
NTAPI
WxUpdatePmCapabilities(
    _In_ PWX_ADAPTER WxAdapter);

VOID
NTAPI
WxReportWakeReason(
    _In_ PWX_ADAPTER WxAdapter,
    _In_ WIFI_WAKE_REASON_TYPE Reason);

/* attrib.c */

NTSTATUS
NTAPI
WxSetNative80211Attributes(
    _In_ PWX_DEVICE WxDevice,
    _In_ NETADAPTER Adapter);

/* power.c */

VOID
NTAPI
WxGetPowerOffloadList(
    _In_ PWX_DEVICE WxDevice,
    _Inout_ WIFI_POWER_OFFLOAD_LIST *List);

VOID
NTAPI
WxGetWakeSourceList(
    _In_ PWX_DEVICE WxDevice,
    _Inout_ WIFI_WAKE_SOURCE_LIST *List);

PWX_LIST_ENTRY
NTAPI
WxListGetElement(
    _In_ const VOID *Reserved,
    _In_ ULONG Signature,
    _In_ SIZE_T Index);

SIZE_T
NTAPI
WxListGetCount(
    _In_ const VOID *Reserved,
    _In_ ULONG Signature);

BOOLEAN
NTAPI
WxHandlePmOid(
    _In_ PWX_ADAPTER WxAdapter,
    _In_ PNDIS_OID_REQUEST OidRequest);

VOID
NTAPI
WxRemoveStaleOffloads(
    _In_ PWX_DEVICE WxDevice);

VOID
NTAPI
WxFreeOffloads(
    _In_ PWX_ADAPTER WxAdapter);
