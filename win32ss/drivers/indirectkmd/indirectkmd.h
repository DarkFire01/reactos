/*
 * PROJECT:     ReactOS Indirect Display Kernel-Mode Driver
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Private definitions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <ntifs.h>
#include <initguid.h>
#include <devpropdef.h>
#include <dispmprt.h>
#include <pseh/pseh2.h>

#include "ikmdmsg.h"

#define IKMD_TAG                        'KddI'
#define IKMD_MSG_TAG                    'AddI'
#define IKMD_SIGNATURE                  'KddI'

#define IKMD_CHILD_UID_BASE             256
#define IKMD_POWER_UID_BASE             512
#define IKMD_MIRACAST_CONTEXT           ((PVOID)(ULONG_PTR)0x900DBEEF)
#define IKMD_INIT_VERSION               0x11007
#define IKMD_WDDM_VERSION               0x3200
#define IKMD_DRIVERCAPS_MIN_SIZE        0x250
#define IKMD_DRIVERCAPS_WDDMVERSION     336
#define IKMD_DEFAULT_SDR_WHITE_LEVEL    80
#define IKMD_HIDDEN_POINTER_COORD       128000
#define IKMD_NO_BANDWIDTH               (~0ULL)
#define IKMD_NO_CONNECTION_CHANGE       ((NTSTATUS)0xFF)
#define IKMD_VOT_INDIRECT_VIRTUAL       ((D3DKMDT_VIDEO_OUTPUT_TECHNOLOGY)17)
#define IKMD_DXGK_SERVICES_IDD          ((DXGK_SERVICES)6)

/* Adapter flavors chosen by the pre-start data */
#define IKMD_MODE_MIRACAST              0
#define IKMD_MODE_WIRED                 1
#define IKMD_MODE_VIRTUAL               2

/* Timeouts in seconds for synchronous user-mode requests */
#define IKMD_TIMEOUT_DEFAULT            3
#define IKMD_TIMEOUT_I2C                8
#define IKMD_TIMEOUT_OPM                8
#define IKMD_TIMEOUT_DIAG               3

DEFINE_GUID(GUID_IKMD_INDIRECT_DISP_KMD, 0x6ba41a33, 0x0fd2, 0x4b3d, 0xbc, 0x27, 0xc4, 0x47, 0xcc, 0xac, 0x76, 0x93);
DEFINE_GUID(GUID_IKMD_DOD_EXTENDED, 0xcec9ab31, 0x31ec, 0x4f5a, 0x87, 0x68, 0xab, 0x47, 0x83, 0x76, 0xb1, 0xc9);
DEFINE_GUID(GUID_IKMD_I2C_VERSION_2, 0x15cca904, 0x0671, 0x4876, 0x94, 0x13, 0xe3, 0x02, 0xd8, 0x7d, 0x88, 0x7a);
DEFINE_GUID(GUID_IKMD_INDIRECT_DISPLAY_ARRIVAL, 0x1ca05181, 0xa699, 0x450a, 0x9a, 0x0c, 0xde, 0x4f, 0xbe, 0x3d, 0xdd, 0x89);

DEFINE_DEVPROPKEY(DEVPKEY_IKMD_TerminalLuid, 0xc50a3f10, 0xaa5c, 0x4247, 0xb8, 0x30, 0xd6, 0xa6, 0xf8, 0xea, 0xa3, 0x10, 2);
DEFINE_DEVPROPKEY(DEVPKEY_IKMD_ActivityId, 0xc50a3f10, 0xaa5c, 0x4247, 0xb8, 0x30, 0xd6, 0xa6, 0xf8, 0xea, 0xa3, 0x10, 4);
DEFINE_DEVPROPKEY(DEVPKEY_IKMD_SessionId, 0x83da6326, 0x97a6, 0x4088, 0x94, 0x53, 0xa1, 0x92, 0x3f, 0x57, 0x3b, 0x29, 6);
DEFINE_DEVPROPKEY(DEVPKEY_IKMD_VirtualMonitorDevice, 0x60b193cb, 0x5276, 0x4d0f, 0x96, 0xfc, 0xf1, 0x73, 0xab, 0xad, 0x3e, 0xc6, 4);
DEFINE_DEVPROPKEY(DEVPKEY_IKMD_VirtualMonitorLowRights, 0x60b193cb, 0x5276, 0x4d0f, 0x96, 0xfc, 0xf1, 0x73, 0xab, 0xad, 0x3e, 0xc6, 5);

/*
 * DDI argument layouts from the public WDK. The tree's d3dkmddi.h predates several of these
 * or carries older layouts, so the driver keeps its own copies.
 */

typedef struct _IKMD_POINTER_SHAPE
{
    ULONG Flags;
    UINT Width;
    UINT Height;
    UINT Pitch;
    D3DDDI_VIDEO_PRESENT_SOURCE_ID VidPnSourceId;
    CONST VOID *pPixels;
    UINT XHot;
    UINT YHot;
} IKMD_POINTER_SHAPE, *PIKMD_POINTER_SHAPE;

typedef struct _IKMD_POINTER_POSITION
{
    D3DDDI_VIDEO_PRESENT_SOURCE_ID VidPnSourceId;
    INT X;
    INT Y;
    ULONG Flags;
} IKMD_POINTER_POSITION, *PIKMD_POINTER_POSITION;

#define IKMD_POINTER_MONOCHROME         0x1
#define IKMD_POINTER_COLOR              0x2
#define IKMD_POINTER_MASKED_COLOR       0x4
#define IKMD_POSITION_VISIBLE           0x1
#define IKMD_POSITION_PROCEDURAL        0x2

/* Leading part of DXGK_DRIVERCAPS; WDDMVersion lives at IKMD_DRIVERCAPS_WDDMVERSION */
typedef struct _IKMD_DRIVERCAPS_HEAD
{
    PHYSICAL_ADDRESS HighestAcceptableAddress;
    UINT MaxAllocationListSlotId;
    SIZE_T ApertureSegmentCommitLimit;
    UINT MaxPointerWidth;
    UINT MaxPointerHeight;
    UINT PointerCaps;
    UINT InterruptMessageNumber;
    UINT NumberOfSwizzlingRanges;
    UINT MaxOverlays;
    UINT ColorTransformCaps;
    UINT PresentationCaps;
} IKMD_DRIVERCAPS_HEAD, *PIKMD_DRIVERCAPS_HEAD;

#define IKMD_CAPSEXT_VIRTUAL_MODE       0x02
#define IKMD_CAPSEXT_HDR_FP16           0x04
#define IKMD_CAPSEXT_HDR10_METADATA     0x10
#define IKMD_TRANSFORM_GAMMA_RGB256     0x01
#define IKMD_TRANSFORM_MATRIX_3X4_ALL   0x1C

typedef struct _IKMD_QUERYADAPTERINFO
{
    DXGK_QUERYADAPTERINFOTYPE Type;
    PVOID pInputData;
    UINT InputDataSize;
    PVOID pOutputData;
    UINT OutputDataSize;
} IKMD_QUERYADAPTERINFO, *PIKMD_QUERYADAPTERINFO;

typedef struct _IKMD_DISPLAYID_DESCRIPTOR
{
    ULONG Size;
    PVOID Buffer;
} IKMD_DISPLAYID_DESCRIPTOR, *PIKMD_DISPLAYID_DESCRIPTOR;

typedef struct _IKMD_PRESENT_DISPLAYONLY
{
    D3DDDI_VIDEO_PRESENT_SOURCE_ID VidPnSourceId;
    PVOID pSource;
    ULONG BytesPerPixel;
    LONG Pitch;
    ULONG Flags;
    ULONG NumMoves;
    PVOID pMoves;
    ULONG NumDirtyRects;
    PRECT pDirtyRect;
    PVOID pfnPresentDisplayOnlyProgress;
} IKMD_PRESENT_DISPLAYONLY, *PIKMD_PRESENT_DISPLAYONLY;

typedef struct _IKMD_CONNECTION_CHANGE
{
    ULONGLONG ConnectionChangeId;
    UINT TargetId : 24;
    UINT ConnectionStatus : 4;
    UINT Reserved : 4;
    UINT LinkTargetType;
    UINT Extra;
} IKMD_CONNECTION_CHANGE, *PIKMD_CONNECTION_CHANGE;

#define IKMD_MONITOR_DISCONNECTED       8
#define IKMD_MONITOR_CONNECTED          10
#define IKMD_LINK_CONFIG_SUCCEEDED      14

typedef struct _IKMD_SET_TIMING_PATH_INFO
{
    D3DDDI_VIDEO_PRESENT_TARGET_ID VidPnTargetId;
    UINT OutputColorSpace;
    UINT SelectedWireFormat;
    UINT InputFlags;
    UINT OutputFlags;
    IKMD_CONNECTION_CHANGE TargetState;
    UINT DiagnosticInfo;
} IKMD_SET_TIMING_PATH_INFO, *PIKMD_SET_TIMING_PATH_INFO;

#define IKMD_PATH_UPDATES_MASK          0x3
#define IKMD_PATH_ACTIVE                0x4

typedef struct _IKMD_SETTIMINGSFROMVIDPN
{
    D3DKMDT_HVIDPN hFunctionalVidPn;
    UINT SetFlags;
    PUINT pResultsFlags;
    UINT PathCount;
    PIKMD_SET_TIMING_PATH_INFO pSetTimingPathInfo;
} IKMD_SETTIMINGSFROMVIDPN, *PIKMD_SETTIMINGSFROMVIDPN;

typedef struct _IKMD_SETTARGETGAMMA
{
    D3DDDI_VIDEO_PRESENT_TARGET_ID TargetId;
    D3DKMDT_GAMMA_RAMP GammaRamp;
} IKMD_SETTARGETGAMMA, *PIKMD_SETTARGETGAMMA;

typedef struct _IKMD_DISPLAYDETECTCONTROL
{
    UINT TargetId : 24;
    UINT Type : 4;
    UINT NonDestructiveOnly : 1;
    UINT Reserved : 3;
} IKMD_DISPLAYDETECTCONTROL, *PIKMD_DISPLAYDETECTCONTROL;

#define IKMD_DDC_POLLONE                1
#define IKMD_DDC_POLLALL                2
#define IKMD_DDC_ENABLEHPD              3
#define IKMD_DDC_DISABLEHPD             4

typedef struct _IKMD_UPDATEMONITORLINKINFO
{
    D3DDDI_VIDEO_PRESENT_TARGET_ID VideoPresentTargetId;
    UINT UsageHints;
    UINT Capabilities;
    UINT DitheringSupport;
} IKMD_UPDATEMONITORLINKINFO, *PIKMD_UPDATEMONITORLINKINFO;

#define IKMD_LINK_WIDE_COLOR            0x2
#define IKMD_LINK_HIGH_COLOR            0x4

typedef struct _IKMD_SETTARGETADJUSTEDCOLORIMETRY2
{
    D3DDDI_VIDEO_PRESENT_TARGET_ID TargetId;
    UCHAR AdjustedColorimetry[52];
    UINT SdrWhiteLevel;
} IKMD_SETTARGETADJUSTEDCOLORIMETRY2, *PIKMD_SETTARGETADJUSTEDCOLORIMETRY2;

/* Display caps handed back to dxgkrnl through GetIdDisplayCaps */
typedef struct _IKMD_IDD_DISPLAY_CAPS
{
    BOOLEAN Caps0;
    BOOLEAN Caps1;
    BOOLEAN Caps2;
    BOOLEAN Caps3;
    ULONG CapsMode;
    LUID TerminalLuid;
    ULONG SessionId;
    BOOLEAN Caps4;
    BOOLEAN Caps5;
} IKMD_IDD_DISPLAY_CAPS, *PIKMD_IDD_DISPLAY_CAPS;

typedef struct _IKMD_IDD_VIRTUAL_MONITOR_INFO
{
    ULONG Value;
    ULONG Kind;
    UNICODE_STRING Name;
} IKMD_IDD_VIRTUAL_MONITOR_INFO, *PIKMD_IDD_VIRTUAL_MONITOR_INFO;

typedef
VOID
(NTAPI *PIKMD_SEND_COMPLETION)(
    _In_ PVOID Context,
    _In_ PIO_STATUS_BLOCK IoStatus);

/* dxgkrnl services queried with DxgkServicesIDD */
typedef struct _IKMD_IDD_SERVICES
{
    USHORT Size;
    USHORT Version;
    PVOID Context;
    PINTERFACE_REFERENCE InterfaceReference;
    PINTERFACE_DEREFERENCE InterfaceDereference;
    NTSTATUS (NTAPI *SendMessage)(PVOID, ULONG, PVOID, ULONG, PVOID, PIKMD_SEND_COMPLETION, PVOID, PLONG);
    NTSTATUS (NTAPI *ForceDisplaySwitch)(PVOID);
    NTSTATUS (NTAPI *DisableRenderD3Requests)(PVOID, BOOLEAN, LUID);
    VOID (NTAPI *NotifyCursorSupportChange)(PVOID, ULONG, BOOLEAN, BOOLEAN);
    NTSTATUS (NTAPI *OpmSetSrmList)(PVOID, ULONG, PVOID);
    NTSTATUS (NTAPI *OpmGetSrmListVersion)(PVOID, PULONG, PVOID);
} IKMD_IDD_SERVICES, *PIKMD_IDD_SERVICES;

/* Interface tables handed out through DxgkDdiQueryInterface */
typedef struct _IKMD_INTERFACE_HEAD
{
    USHORT Size;
    USHORT Version;
    PVOID Context;
    PINTERFACE_REFERENCE InterfaceReference;
    PINTERFACE_DEREFERENCE InterfaceDereference;
} IKMD_INTERFACE_HEAD, *PIKMD_INTERFACE_HEAD;

typedef struct _IKMD_IDD_INTERFACE
{
    IKMD_INTERFACE_HEAD Head;
    PVOID SetSwapChainHandle;
    PVOID GetOpmMftContext;
    PVOID SetPreStartPrivateData;
    PVOID ReceiveMessageFromUserMode;
    PVOID PostStartDevice;
    PVOID TerminateOutput;
    PVOID GetIdDisplayCaps;
    PVOID GetIdRenderAdapter;
    PVOID GetIdVirtualMonitorInfo;
    PVOID GetMonitorPhysicalSizeOverride;
} IKMD_IDD_INTERFACE;

typedef struct _IKMD_MIRACAST_INTERFACE
{
    IKMD_INTERFACE_HEAD Head;
    PVOID QueryCaps;
    PVOID CreateContext;
    PVOID IoControl;
    PVOID DestroyContext;
} IKMD_MIRACAST_INTERFACE;

typedef struct _IKMD_OPM_INTERFACE
{
    IKMD_INTERFACE_HEAD Head;
    PVOID GetCertificateSize;
    PVOID GetCertificate;
    PVOID CreateProtectedOutput;
    PVOID GetRandomNumber;
    PVOID SetSigningKeyAndSequenceNumbers;
    PVOID GetInformation;
    PVOID GetCOPPCompatibleInformation;
    PVOID ConfigureProtectedOutput;
    PVOID DestroyProtectedOutput;
} IKMD_OPM_INTERFACE;

typedef struct _IKMD_I2C_INTERFACE
{
    IKMD_INTERFACE_HEAD Head;
    PVOID Transmit;
    PVOID Receive;
} IKMD_I2C_INTERFACE;

typedef struct _IKMD_I2C2_INTERFACE
{
    IKMD_INTERFACE_HEAD Head;
    PVOID Transmit;
    PVOID Receive;
    PVOID TransmitReceive;
} IKMD_I2C2_INTERFACE;

typedef struct _IKMD_DOD_EXTENDED_INTERFACE
{
    IKMD_INTERFACE_HEAD Head;
    PVOID UpdateMonitorLinkInfo;
    PVOID SetTimingsFromVidPn;
    PVOID DisplayDetectControl;
    PVOID QueryConnectionChange;
    PVOID SetTargetAdjustedColorimetry;
    PVOID SetTargetGamma;
} IKMD_DOD_EXTENDED_INTERFACE;

/* Per source state */
typedef struct _IKMD_SOURCE
{
    ULONG Visible;
    ULONG HasMode;
    D3DKMDT_VIDPN_SOURCE_MODE Mode;
    HANDLE SwapChain;
    LUID RenderAdapter;
    ULONG PoweredOn;
    ULONG CursorEnabled;
    ULONG CursorColor;
    ULONG CursorMaskedColor;
    ULONG CursorMonochrome;
    ULONG CursorMaxWidth;
    ULONG CursorMaxHeight;
    ULONG ShapeId;
    ULONG PositionId;
    ULONG CursorVisible;
    PVOID ShapeBuffer;
    ULONG ShapeBufferSize;
    PKEVENT CursorEvent;
    FAST_MUTEX CursorLock;
    IKMD_POINTER_SHAPE Shape;
    IKMD_POINTER_POSITION Position;
} IKMD_SOURCE, *PIKMD_SOURCE;

/* Per target state */
typedef struct _IKMD_TARGET
{
    ULONG SourceId;
    D3DKMDT_VIDPN_TARGET_MODE Mode;
    ULONG Connected;
    ULONG OutputTechnology;
    ULONG HasContainerId;
    GUID ContainerId;
    PVOID Edid;
    ULONG EdidSize;
    ULONG PhysicalWidth;
    ULONG PhysicalHeight;
    PVOID DisplayId;
    ULONG DisplayIdSize;
    PIKMD_MODE Modes;
    ULONG ModeCount;
    ULONGLONG MinBandwidth;
    ULONGLONG OpmContext;
    IKMD_IDD_VIRTUAL_MONITOR_INFO VirtualMonitor;
    PKEVENT ModeChangeEvent;
    ULONGLONG ChangeId;
    ULONG SdrWhiteLevel;
    ULONG WideColorSpace;
    ULONG HighColorSpace;
    ULONG DitheringSupport;
    PIKMD_KMSG_GAMMA LastGamma;
} IKMD_TARGET, *PIKMD_TARGET;

typedef struct _IKMD_CONNECTION_EVENT
{
    LIST_ENTRY ListEntry;
    IKMD_CONNECTION_CHANGE Change;
} IKMD_CONNECTION_EVENT, *PIKMD_CONNECTION_EVENT;

typedef struct _IKMD_DEVICE
{
    ULONG Signature;
    ULONG Mode;
    BOOLEAN LowRights;
    BOOLEAN Started;
    PDEVICE_OBJECT PhysicalDeviceObject;
    DXGK_START_INFO StartInfo;
    union
    {
        DXGKRNL_INTERFACE Dxgkrnl;
        UCHAR DxgkrnlRaw[0x240];
    };
    IKMD_IDD_SERVICES Idd;
    ERESOURCE MessageLock;
    ULONG MessageSequence;
    PIKMD_TARGET Targets;
    PIKMD_SOURCE Sources;
    ULONG AllocatedOutputs;
    BOOLEAN MiracastActive;
    BOOLEAN MiracastMonitorConnected;
    DXGK_MIRACAST_DISPLAY_CALLBACKS MiracastCallbacks;
    BOOLEAN ChannelReady;
    PEPROCESS HostProcess;
    IKMD_KMSG_START_COMPLETE_OUT StartReply;
    BOOLEAN Caps0;
    BOOLEAN Caps1;
    BOOLEAN Caps2;
    BOOLEAN Caps3;
    ULONG NumOutputs;
    ULONGLONG MaxBandwidth;
    BOOLEAN GammaSupport;
    BOOLEAN I2cSupport;
    BOOLEAN Caps4;
    BOOLEAN RemoteSession;
    BOOLEAN Caps5;
    BOOLEAN HidePointerOnToggle;
    BOOLEAN ExtraPointerUpdates;
    BOOLEAN HdrSupport;
    BOOLEAN AtomicI2cSupport;
    LUID TerminalLuid;
    ULONG SessionId;
    GUID ActivityId;
    ERESOURCE Lock;
    ULONG CapsMode;
    UNICODE_STRING InterfaceName;
    BOOLEAN HpdEnabled;
    BOOLEAN LookasideReady;
    PAGED_LOOKASIDE_LIST ChangeLookaside;
    LIST_ENTRY ChangeList;
    ULONG TimeoutDefault;
    ULONG TimeoutI2c;
    ULONG TimeoutOpm;
    ULONG TimeoutDiag;
} IKMD_DEVICE, *PIKMD_DEVICE;

/* Walks the paths of a VidPN topology and the pinned modes on each */
typedef struct _IKMD_TOPOLOGY
{
    D3DKMDT_HVIDPN hVidPn;
    D3DKMDT_HVIDPNTOPOLOGY hTopology;
    CONST DXGK_VIDPN_INTERFACE *VidPn;
    CONST DXGK_VIDPNTOPOLOGY_INTERFACE *Topology;
} IKMD_TOPOLOGY, *PIKMD_TOPOLOGY;

typedef struct _IKMD_PATH_WALK
{
    NTSTATUS Status;
    D3DKMDT_HVIDPNSOURCEMODESET hSourceModeSet;
    D3DKMDT_HVIDPNTARGETMODESET hTargetModeSet;
    CONST DXGK_VIDPNSOURCEMODESET_INTERFACE *SourceModeSet;
    CONST DXGK_VIDPNTARGETMODESET_INTERFACE *TargetModeSet;
    CONST D3DKMDT_VIDPN_PRESENT_PATH *Path;
    CONST D3DKMDT_VIDPN_PRESENT_PATH *PreviousPath;
    CONST D3DKMDT_VIDPN_SOURCE_MODE *PinnedSource;
    CONST D3DKMDT_VIDPN_TARGET_MODE *PinnedTarget;
    PIKMD_TOPOLOGY Owner;
} IKMD_PATH_WALK, *PIKMD_PATH_WALK;

C_ASSERT(sizeof(IKMD_POINTER_SHAPE) == 40 || sizeof(PVOID) == 4);
C_ASSERT(sizeof(IKMD_CONNECTION_CHANGE) == 24);
C_ASSERT(sizeof(IKMD_SET_TIMING_PATH_INFO) == 56);
C_ASSERT(FIELD_OFFSET(IKMD_SET_TIMING_PATH_INFO, TargetState) == 24);
C_ASSERT(FIELD_OFFSET(IKMD_SETTARGETADJUSTEDCOLORIMETRY2, SdrWhiteLevel) == 56);
C_ASSERT(sizeof(IKMD_IDD_DISPLAY_CAPS) == 24);
C_ASSERT(sizeof(D3DKMDT_VIDPN_SOURCE_MODE) == 40);
C_ASSERT(sizeof(D3DKMDT_VIDPN_TARGET_MODE) == 80);
#ifdef _WIN64
C_ASSERT(sizeof(IKMD_IDD_VIRTUAL_MONITOR_INFO) == 24);
C_ASSERT(sizeof(IKMD_IDD_SERVICES) == 80);
C_ASSERT(sizeof(IKMD_IDD_INTERFACE) == 0x70);
C_ASSERT(sizeof(IKMD_MIRACAST_INTERFACE) == 0x40);
C_ASSERT(sizeof(IKMD_OPM_INTERFACE) == 104);
C_ASSERT(sizeof(IKMD_I2C_INTERFACE) == 48);
C_ASSERT(sizeof(IKMD_I2C2_INTERFACE) == 56);
C_ASSERT(sizeof(IKMD_DOD_EXTENDED_INTERFACE) == 0x50);
C_ASSERT(FIELD_OFFSET(DXGKRNL_INTERFACE, DxgkCbIndicateConnectorChange) == 336);
C_ASSERT(sizeof(DXGKRNL_INTERFACE) <= 0x240);
C_ASSERT(sizeof(D3DKMDT_VIDPN_PRESENT_PATH) == 360);
C_ASSERT(FIELD_OFFSET(D3DKMDT_MONITOR_SOURCE_MODE, Preference) == 88);
#endif

/* driver.c */
PIKMD_DEVICE
NTAPI
IkmdDeviceFromContext(
    _In_opt_ PVOID Context);

NTSTATUS
NTAPI
IkmdCopyFromUser(
    _Out_writes_bytes_(Length) PVOID Destination,
    _In_ ULONG Length,
    _In_ PVOID Source);

NTSTATUS
NTAPI
IkmdCopyToUser(
    _In_reads_bytes_(Length) PVOID Source,
    _In_ ULONG Length,
    _Out_ PVOID Destination);

VOID
NTAPI
IkmdSourcePowerOff(
    _In_ PIKMD_DEVICE Device,
    _Inout_ PIKMD_SOURCE Source);

VOID
NTAPI
IkmdSourcePowerOn(
    _In_ PIKMD_DEVICE Device,
    _Inout_ PIKMD_SOURCE Source);

NTSTATUS
NTAPI
IkmdQueueConnectionChange(
    _In_ PIKMD_DEVICE Device,
    _In_ ULONG ChildUid,
    _Inout_ PIKMD_TARGET Target);

NTSTATUS
NTAPI
IkmdIndicateConnectorChange(
    _In_ PIKMD_DEVICE Device);

VOID
NTAPI
IkmdCleanupTarget(
    _Inout_ PIKMD_TARGET Target);

VOID
NTAPI
IkmdUpdateMinBandwidth(
    _Inout_ PIKMD_TARGET Target);

/* channel.c */
NTSTATUS
NTAPI
IkmdSendMessage(
    _In_ PIKMD_DEVICE Device,
    _In_ ULONG InputSize,
    _Inout_updates_bytes_(InputSize) PVOID Input,
    _In_ ULONG OutputSize,
    _Out_writes_bytes_opt_(OutputSize) PVOID Output,
    _In_opt_ PIKMD_SEND_COMPLETION Completion,
    _In_opt_ PVOID CompletionContext,
    _Out_opt_ PLONG Sent);

NTSTATUS
NTAPI
IkmdSendSyncMessage(
    _In_ PIKMD_DEVICE Device,
    _In_ ULONG InputSize,
    _Inout_updates_bytes_(InputSize) PVOID Input,
    _In_ ULONG OutputSize,
    _Out_writes_bytes_opt_(OutputSize) PVOID Output,
    _In_ ULONG TimeoutSeconds);

NTSTATUS
NTAPI
IkmdIddReceiveMessage(
    _In_ PVOID Context,
    _In_ ULONG InputSize,
    _In_reads_bytes_(InputSize) PVOID Input,
    _In_ ULONG OutputSize,
    _Out_writes_bytes_opt_(OutputSize) PVOID Output,
    _Out_ PULONG OutputWritten);

NTSTATUS
NTAPI
IkmdIddSetSwapChainHandle(
    _In_ PVOID Context,
    _In_ ULONG SourceIndex,
    _In_opt_ HANDLE SwapChain,
    _In_ LUID RenderAdapter);

NTSTATUS
NTAPI
IkmdIddTerminateOutput(
    _In_ PVOID Context,
    _In_ ULONG SourceIndex);

NTSTATUS
NTAPI
IkmdIddGetDisplayCaps(
    _In_ PVOID Context,
    _Out_ PIKMD_IDD_DISPLAY_CAPS Caps);

NTSTATUS
NTAPI
IkmdIddGetRenderAdapter(
    _In_ PVOID Context,
    _In_ ULONG SourceIndex,
    _Out_ PLUID RenderAdapter);

NTSTATUS
NTAPI
IkmdIddGetVirtualMonitorInfo(
    _In_ PVOID Context,
    _In_ ULONG ChildUid,
    _Out_ PIKMD_IDD_VIRTUAL_MONITOR_INFO Info);

NTSTATUS
NTAPI
IkmdIddGetPhysicalSizeOverride(
    _In_ PVOID Context,
    _In_ ULONG ChildUid,
    _Out_ PULONG Width,
    _Out_ PULONG Height);

NTSTATUS
NTAPI
IkmdHandleMonitorDisconnect(
    _In_ PIKMD_DEVICE Device,
    _In_ ULONG TargetIndex);

/* cursor.c */
NTSTATUS
APIENTRY
IkmdDdiSetPointerPosition(
    _In_ CONST HANDLE hAdapter,
    _In_ CONST IKMD_POINTER_POSITION *Position);

NTSTATUS
APIENTRY
IkmdDdiSetPointerShape(
    _In_ CONST HANDLE hAdapter,
    _In_ CONST IKMD_POINTER_SHAPE *Shape);

NTSTATUS
NTAPI
IkmdHandleSetupCursor(
    _In_ PIKMD_DEVICE Device,
    _In_ CONST IKMD_UREQ_SETUP_CURSOR *Request);

NTSTATUS
NTAPI
IkmdHandleQueryCursor(
    _In_ PIKMD_DEVICE Device,
    _In_ CONST IKMD_UREQ_QUERY_CURSOR *Request,
    _Out_ PIKMD_UREQ_QUERY_CURSOR_OUT Reply);

/* vidpn.c */
NTSTATUS
APIENTRY
IkmdDdiIsSupportedVidPn(
    _In_ CONST HANDLE hAdapter,
    _Inout_ DXGKARG_ISSUPPORTEDVIDPN *Args);

NTSTATUS
APIENTRY
IkmdDdiRecommendFunctionalVidPn(
    _In_ CONST HANDLE hAdapter,
    _In_ CONST DXGKARG_RECOMMENDFUNCTIONALVIDPN *CONST Args);

NTSTATUS
APIENTRY
IkmdDdiEnumVidPnCofuncModality(
    _In_ CONST HANDLE hAdapter,
    _In_ CONST DXGKARG_ENUMVIDPNCOFUNCMODALITY *CONST Args);

NTSTATUS
APIENTRY
IkmdDdiSetVidPnSourceVisibility(
    _In_ CONST HANDLE hAdapter,
    _In_ CONST DXGKARG_SETVIDPNSOURCEVISIBILITY *Args);

NTSTATUS
APIENTRY
IkmdDdiUpdateActiveVidPnPresentPath(
    _In_ CONST HANDLE hAdapter,
    _In_ CONST DXGKARG_UPDATEACTIVEVIDPNPRESENTPATH *CONST Args);

NTSTATUS
APIENTRY
IkmdDdiRecommendMonitorModes(
    _In_ CONST HANDLE hAdapter,
    _In_ CONST DXGKARG_RECOMMENDMONITORMODES *CONST Args);

NTSTATUS
APIENTRY
IkmdDdiQueryVidPnHWCapability(
    _In_ CONST HANDLE hAdapter,
    _Inout_ DXGKARG_QUERYVIDPNHWCAPABILITY *Args);

NTSTATUS
NTAPI
IkmdDodUpdateMonitorLinkInfo(
    _In_ PVOID Context,
    _Inout_ PIKMD_UPDATEMONITORLINKINFO Args);

NTSTATUS
NTAPI
IkmdDodSetTimingsFromVidPn(
    _In_ PVOID Context,
    _Inout_ PIKMD_SETTIMINGSFROMVIDPN Args);

NTSTATUS
NTAPI
IkmdDodDisplayDetectControl(
    _In_ PVOID Context,
    _In_ PIKMD_DISPLAYDETECTCONTROL Args);

NTSTATUS
NTAPI
IkmdDodQueryConnectionChange(
    _In_ PVOID Context,
    _Out_ PIKMD_CONNECTION_CHANGE Change);

NTSTATUS
NTAPI
IkmdDodSetTargetAdjustedColorimetry(
    _In_ PVOID Context,
    _In_ PIKMD_SETTARGETADJUSTEDCOLORIMETRY2 Args);

NTSTATUS
NTAPI
IkmdDodSetTargetGamma(
    _In_ PVOID Context,
    _In_ CONST IKMD_SETTARGETGAMMA *Args);

/* opm.c */
NTSTATUS
NTAPI
IkmdI2cTransmit(
    _In_ PVOID Context,
    _In_ ULONG ChildUid,
    _In_ ULONG Address,
    _In_ ULONG DataLength,
    _In_reads_bytes_(DataLength) PVOID Data);

NTSTATUS
NTAPI
IkmdI2cReceive(
    _In_ PVOID Context,
    _In_ ULONG ChildUid,
    _In_ ULONG Address,
    _In_ ULONG Flags,
    _In_ ULONG DataLength,
    _Out_writes_bytes_(DataLength) PVOID Data);

NTSTATUS
NTAPI
IkmdI2cTransmitReceive(
    _In_ PVOID Context,
    _In_ ULONG ChildUid,
    _In_ ULONG TransmitAddress,
    _In_ ULONG TransmitLength,
    _In_reads_bytes_(TransmitLength) PVOID TransmitData,
    _In_ ULONG ReceiveAddress,
    _In_ ULONG ReceiveFlags,
    _In_ ULONG ReceiveLength,
    _Out_writes_bytes_(ReceiveLength) PVOID ReceiveData);

NTSTATUS
NTAPI
IkmdOpmGetCertificateSize(
    _In_ PVOID Context,
    _In_ DXGKMDT_CERTIFICATE_TYPE CertificateType,
    _Out_ PULONG CertificateSize);

NTSTATUS
NTAPI
IkmdOpmGetCertificate(
    _In_ PVOID Context,
    _In_ DXGKMDT_CERTIFICATE_TYPE CertificateType,
    _In_ ULONG CertificateSize,
    _Out_writes_bytes_(CertificateSize) PVOID Certificate);

NTSTATUS
NTAPI
IkmdOpmCreateProtectedOutput(
    _In_ PVOID Context,
    _In_ ULONG ChildUid,
    _In_ DXGKMDT_OPM_VIDEO_OUTPUT_SEMANTICS Semantics,
    _Out_ PHANDLE ProtectedOutput);

NTSTATUS
NTAPI
IkmdOpmGetRandomNumber(
    _In_ PVOID Context,
    _In_ HANDLE ProtectedOutput,
    _Out_ PDXGKMDT_OPM_RANDOM_NUMBER RandomNumber);

NTSTATUS
NTAPI
IkmdOpmSetSigningKey(
    _In_ PVOID Context,
    _In_ HANDLE ProtectedOutput,
    _In_ CONST DXGKMDT_OPM_ENCRYPTED_PARAMETERS *Parameters);

NTSTATUS
NTAPI
IkmdOpmGetInformation(
    _In_ PVOID Context,
    _In_ HANDLE ProtectedOutput,
    _In_ CONST DXGKMDT_OPM_GET_INFO_PARAMETERS *Parameters,
    _Out_ PDXGKMDT_OPM_REQUESTED_INFORMATION Information);

NTSTATUS
NTAPI
IkmdOpmGetCoppInformation(
    _In_ PVOID Context,
    _In_ HANDLE ProtectedOutput,
    _In_ PVOID Parameters,
    _Out_ PDXGKMDT_OPM_REQUESTED_INFORMATION Information);

NTSTATUS
NTAPI
IkmdOpmConfigure(
    _In_ PVOID Context,
    _In_ HANDLE ProtectedOutput,
    _In_ CONST DXGKMDT_OPM_CONFIGURE_PARAMETERS *Parameters,
    _In_ ULONG AdditionalSize,
    _In_reads_bytes_(AdditionalSize) PVOID Additional);

NTSTATUS
NTAPI
IkmdOpmDestroyProtectedOutput(
    _In_ PVOID Context,
    _In_ HANDLE ProtectedOutput);

NTSTATUS
NTAPI
IkmdIddGetOpmMftContext(
    _In_ PVOID Context,
    _In_ ULONG ChildUid,
    _Out_ PULONGLONG MftContext);

NTSTATUS
NTAPI
IkmdHandleSetSrmList(
    _In_ PIKMD_DEVICE Device,
    _In_ CONST IKMD_UREQ_SRM *Request);

NTSTATUS
NTAPI
IkmdHandleGetSrmListVersion(
    _In_ PIKMD_DEVICE Device,
    _In_ CONST IKMD_UREQ_SRM *Request,
    _Out_ PULONG Reply);

NTSTATUS
NTAPI
IkmdMiracastQueryCaps(
    _In_ PVOID Context,
    _In_ ULONG CapsSize,
    _Out_ DXGK_MIRACAST_CAPS *Caps);

NTSTATUS
NTAPI
IkmdMiracastCreateContext(
    _In_ PVOID Context,
    _In_ DXGK_MIRACAST_DISPLAY_CALLBACKS *Callbacks,
    _Out_ PVOID *MiracastContext,
    _Out_ PULONG TargetId);

NTSTATUS
NTAPI
IkmdMiracastIoControl(
    _In_ PVOID Context,
    _In_ PVOID MiracastContext,
    _In_ ULONG InputSize,
    _In_ PVOID Input,
    _In_ ULONG OutputSize,
    _Out_ PVOID Output,
    _Out_ PULONG BytesReturned);

VOID
NTAPI
IkmdMiracastDestroyContext(
    _In_ PVOID Context,
    _In_ PVOID MiracastContext);

/* displib.c */
NTSTATUS
NTAPI
IkmdInitializeDisplayOnlyDriver(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath,
    _Inout_ PKMDDOD_INITIALIZATION_DATA InitData);

/* ntoskrnl export without a public prototype */
NTKERNELAPI
NTSTATUS
NTAPI
ObDuplicateObject(
    _In_ PEPROCESS SourceProcess,
    _In_ HANDLE SourceHandle,
    _In_opt_ PEPROCESS TargetProcess,
    _Out_opt_ PHANDLE TargetHandle,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ ULONG HandleAttributes,
    _In_ ULONG Options,
    _In_ KPROCESSOR_MODE PreviousMode);

NTKERNELAPI
NTSTATUS
NTAPI
ObCloseHandle(
    _In_ HANDLE Handle,
    _In_ KPROCESSOR_MODE AccessMode);
