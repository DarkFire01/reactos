/*
 * PROJECT:     ReactOS Indirect Display Kernel-Mode Driver
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Message layouts shared with the IddCx user-mode framework
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define IKMD_PRESTART_DATA_SIZE         600
#define IKMD_MAX_OUTPUTS                16
#define IKMD_MAX_MODES                  200
#define IKMD_MAX_EDID_SIZE              0x7F00
#define IKMD_VMON_NAME_BYTES            34
#define IKMD_GAMMA_DATA_SIZE            0xC034
#define IKMD_GAMMA_RGB256_SIZE          0x600

/* Messages the driver sends to user mode */
typedef enum _IKMD_KMSG_TYPE
{
    IkmdKMsgSetPowerState = 0,
    IkmdKMsgSetSourceVisibility = 1,
    IkmdKMsgSetSwapChain = 3,
    IkmdKMsgStartComplete = 4,
    IkmdKMsgTerminateOutput = 5,
    IkmdKMsgSetGammaRamp = 6,
    IkmdKMsgOpmGetCertificateSize = 7,
    IkmdKMsgOpmGetCertificate = 8,
    IkmdKMsgOpmCreateProtectedOutput = 9,
    IkmdKMsgOpmGetRandomNumber = 10,
    IkmdKMsgOpmSetSigningKey = 11,
    IkmdKMsgOpmGetInformation = 12,
    IkmdKMsgOpmConfigure = 13,
    IkmdKMsgOpmDestroyProtectedOutput = 14,
    IkmdKMsgI2cTransmit = 15,
    IkmdKMsgI2cReceive = 16,
    IkmdKMsgDiagDump = 17,
    IkmdKMsgCommitModes = 18,
    IkmdKMsgI2cTransmitReceive = 19
} IKMD_KMSG_TYPE;

/* Requests user mode sends to the driver */
typedef enum _IKMD_UREQ_TYPE
{
    IkmdUReqMonitorConnect = 0,
    IkmdUReqMonitorDisconnect = 1,
    IkmdUReqSetupCursor = 2,
    IkmdUReqQueryCursor = 3,
    IkmdUReqSetOpmContext = 4,
    IkmdUReqMonitorUpdate = 5,
    IkmdUReqSetMaxBandwidth = 6,
    IkmdUReqSetSrmList = 7,
    IkmdUReqGetSrmListVersion = 8,
    IkmdUReqSetLinkInfo = 9,
    IkmdUReqDiagDump = 100,
    IkmdUReqVirtualMonitorConnect = 200,
    IkmdUReqVirtualMonitorDisconnect = 201
} IKMD_UREQ_TYPE;

typedef struct _IKMD_MSG_HEADER
{
    ULONG Type;
    ULONG Sequence;
} IKMD_MSG_HEADER, *PIKMD_MSG_HEADER;

/* One monitor or target mode as IddCx describes it, 72 bytes */
typedef struct _IKMD_MODE
{
    BOOLEAN MonitorMode;
    BOOLEAN TargetMode;
    UCHAR Reserved0[2];
    D3DKMDT_2DREGION TotalSize;
    D3DKMDT_2DREGION ActiveSize;
    D3DDDI_RATIONAL VSyncFreq;
    D3DDDI_RATIONAL HSyncFreq;
    ULONG Reserved1;
    ULONGLONG PixelRate;
    ULONG VSyncFreqDivider;
    BOOLEAN MonitorPreferred;
    BOOLEAN TargetPreferred;
    UCHAR Reserved2[2];
    ULONGLONG Bandwidth;
    ULONG WireFormatAndPreference;
    ULONG Reserved3;
} IKMD_MODE, *PIKMD_MODE;

/* Pre-start private data handed over by IddCx through dxgkrnl */
typedef struct _IKMD_PRESTART_DATA
{
    UCHAR Reserved[520];
    ULONG MiracastAdapter;
    ULONG VirtualMonitorAdapter;
    ULONG CapsMode;
    ULONG DisplayCaps1;
    ULONG DisplayCaps0;
    ULONG DisplayCaps2;
    ULONG DisplayCaps3;
    ULONG GammaSupport;
    ULONG I2cSupport;
    ULONG RemoteSession;
    ULONG ExtraPointerUpdates;
    ULONG DisplayCaps4;
    ULONG DisplayCaps5;
    ULONG HidePointerOnToggle;
    ULONG HdrSupport;
    ULONG AtomicI2cSupport;
    ULONG NumOutputs;
    ULONG Reserved1;
    ULONGLONG MaxBandwidth;
} IKMD_PRESTART_DATA, *PIKMD_PRESTART_DATA;

/* Driver to user mode */

typedef struct _IKMD_KMSG_POWER
{
    IKMD_MSG_HEADER Header;
    ULONG Uid;
    DEVICE_POWER_STATE DevicePowerState;
    POWER_ACTION ActionType;
} IKMD_KMSG_POWER;

typedef struct _IKMD_KMSG_VISIBILITY
{
    IKMD_MSG_HEADER Header;
    ULONG SourceIndex;
    ULONG Visible;
} IKMD_KMSG_VISIBILITY;

typedef struct _IKMD_KMSG_SWAPCHAIN
{
    IKMD_MSG_HEADER Header;
    ULONG SourceIndex;
    ULONG Reserved;
    HANDLE SwapChain;
    LUID RenderAdapter;
} IKMD_KMSG_SWAPCHAIN;

typedef struct _IKMD_KMSG_START_COMPLETE
{
    IKMD_MSG_HEADER Header;
    NTSTATUS Status;
    LUID AdapterLuid;
    LUID TerminalLuid;
    GUID ActivityId;
    ULONG SessionId;
} IKMD_KMSG_START_COMPLETE;

typedef struct _IKMD_KMSG_START_COMPLETE_OUT
{
    ULONG ProcessId;
    ULONG Reserved;
    HANDLE ReadyEvent;
} IKMD_KMSG_START_COMPLETE_OUT, *PIKMD_KMSG_START_COMPLETE_OUT;

typedef struct _IKMD_KMSG_TERMINATE
{
    IKMD_MSG_HEADER Header;
    ULONG SourceIndex;
} IKMD_KMSG_TERMINATE;

typedef struct _IKMD_KMSG_GAMMA
{
    IKMD_MSG_HEADER Header;
    ULONG TargetIndex;
    ULONG RampType;
    UCHAR Data[IKMD_GAMMA_DATA_SIZE];
} IKMD_KMSG_GAMMA, *PIKMD_KMSG_GAMMA;

typedef struct _IKMD_KMSG_OPM_CERT_SIZE
{
    IKMD_MSG_HEADER Header;
    ULONG CertificateType;
} IKMD_KMSG_OPM_CERT_SIZE;

typedef struct _IKMD_KMSG_OPM_CERT
{
    IKMD_MSG_HEADER Header;
    ULONG CertificateType;
    ULONG CertificateSize;
} IKMD_KMSG_OPM_CERT;

typedef struct _IKMD_KMSG_OPM_CREATE
{
    IKMD_MSG_HEADER Header;
    ULONG TargetIndex;
    ULONG Semantics;
} IKMD_KMSG_OPM_CREATE;

typedef struct _IKMD_KMSG_OPM_HANDLE
{
    IKMD_MSG_HEADER Header;
    PVOID ProtectedOutput;
} IKMD_KMSG_OPM_HANDLE;

typedef struct _IKMD_KMSG_OPM_SIGNING_KEY
{
    IKMD_MSG_HEADER Header;
    PVOID ProtectedOutput;
    DXGKMDT_OPM_ENCRYPTED_PARAMETERS Parameters;
} IKMD_KMSG_OPM_SIGNING_KEY;

typedef struct _IKMD_KMSG_OPM_GET_INFO
{
    IKMD_MSG_HEADER Header;
    PVOID ProtectedOutput;
    DXGKMDT_OPM_GET_INFO_PARAMETERS Parameters;
} IKMD_KMSG_OPM_GET_INFO, *PIKMD_KMSG_OPM_GET_INFO;

typedef struct _IKMD_KMSG_OPM_CONFIGURE
{
    IKMD_MSG_HEADER Header;
    PVOID ProtectedOutput;
    DXGKMDT_OPM_CONFIGURE_PARAMETERS Parameters;
    ULONG AdditionalParametersSize;
    UCHAR AdditionalParameters[ANYSIZE_ARRAY];
} IKMD_KMSG_OPM_CONFIGURE, *PIKMD_KMSG_OPM_CONFIGURE;

typedef struct _IKMD_KMSG_I2C_TRANSMIT
{
    IKMD_MSG_HEADER Header;
    ULONG TargetIndex;
    ULONG Address;
    ULONG DataLength;
    UCHAR Data[ANYSIZE_ARRAY];
} IKMD_KMSG_I2C_TRANSMIT, *PIKMD_KMSG_I2C_TRANSMIT;

typedef struct _IKMD_KMSG_I2C_RECEIVE
{
    IKMD_MSG_HEADER Header;
    ULONG TargetIndex;
    ULONG Address;
    ULONG Flags;
    ULONG DataLength;
} IKMD_KMSG_I2C_RECEIVE;

typedef struct _IKMD_KMSG_I2C_TRANSMIT_RECEIVE
{
    IKMD_MSG_HEADER Header;
    ULONG TargetIndex;
    ULONG ReceiveAddress;
    ULONG ReceiveFlags;
    ULONG TransmitAddress;
    ULONG TransmitLength;
    UCHAR Data[ANYSIZE_ARRAY];
} IKMD_KMSG_I2C_TRANSMIT_RECEIVE, *PIKMD_KMSG_I2C_TRANSMIT_RECEIVE;

typedef struct _IKMD_DIAG_ENTRY
{
    ULONG SourceId;
    ULONG Connected;
    ULONGLONG MinBandwidth;
    ULONG ChildUid;
    ULONG Reserved;
    HANDLE SwapChain;
} IKMD_DIAG_ENTRY;

typedef struct _IKMD_KMSG_DIAG
{
    IKMD_MSG_HEADER Header;
    ULONG Mode;
    ULONG Reserved0;
    ULONGLONG MaxBandwidth;
    ULONG Count;
    ULONG Reserved1;
    IKMD_DIAG_ENTRY Entries[ANYSIZE_ARRAY];
} IKMD_KMSG_DIAG, *PIKMD_KMSG_DIAG;

typedef struct _IKMD_COMMIT_ENTRY
{
    ULONG TargetIndex;
    ULONG Changed;
    ULONG SourceId;
    ULONG Reserved;
    D3DKMDT_VIDEO_SIGNAL_INFO SignalInfo;
    ULONG OutputColorSpace;
    ULONG WireFormat;
} IKMD_COMMIT_ENTRY, *PIKMD_COMMIT_ENTRY;

typedef struct _IKMD_KMSG_COMMIT
{
    IKMD_MSG_HEADER Header;
    ULONG PathCount;
    ULONG Reserved;
    IKMD_COMMIT_ENTRY Entries[ANYSIZE_ARRAY];
} IKMD_KMSG_COMMIT, *PIKMD_KMSG_COMMIT;

/* User mode to driver */

typedef struct _IKMD_UREQ_HEADER
{
    ULONG Type;
    ULONG Index;
} IKMD_UREQ_HEADER;

typedef struct _IKMD_UREQ_MONITOR_CONNECT
{
    ULONG Type;
    ULONG TargetIndex;
    ULONG OutputTechnology;
    ULONG HasContainerId;
    GUID ContainerId;
    ULONG EdidSize;
    PVOID Edid;
    ULONG DisplayIdSize;
    PVOID DisplayId;
    ULONG PhysicalWidth;
    ULONG PhysicalHeight;
    ULONG ModeCount;
    PIKMD_MODE Modes;
} IKMD_UREQ_MONITOR_CONNECT, *PIKMD_UREQ_MONITOR_CONNECT;

typedef struct _IKMD_UREQ_VIRTUAL_MONITOR
{
    HANDLE ModeChangeEvent;
    ULONG Value;
    ULONG Kind;
    PWSTR Name;
} IKMD_UREQ_VIRTUAL_MONITOR, *PIKMD_UREQ_VIRTUAL_MONITOR;

typedef struct _IKMD_UREQ_VIRTUAL_CONNECT
{
    IKMD_UREQ_MONITOR_CONNECT Connect;
    IKMD_UREQ_VIRTUAL_MONITOR Virtual;
} IKMD_UREQ_VIRTUAL_CONNECT;

typedef struct _IKMD_UREQ_MONITOR_DISCONNECT
{
    ULONG Type;
    ULONG TargetIndex;
    ULONG Reserved;
} IKMD_UREQ_MONITOR_DISCONNECT, *PIKMD_UREQ_MONITOR_DISCONNECT;

typedef struct _IKMD_UREQ_SETUP_CURSOR
{
    ULONG Type;
    ULONG SourceIndex;
    ULONG Enabled;
    ULONG ColorSupported;
    ULONG MaskedColorSupported;
    ULONG MonochromeSupported;
    ULONG NotifyArgument;
    ULONG MaxWidth;
    ULONG MaxHeight;
    HANDLE CursorEvent;
} IKMD_UREQ_SETUP_CURSOR, *PIKMD_UREQ_SETUP_CURSOR;

typedef struct _IKMD_UREQ_QUERY_CURSOR
{
    ULONG Type;
    ULONG TargetIndex;
    PVOID ShapeBuffer;
    ULONG ShapeBufferSize;
    ULONG LastShapeId;
} IKMD_UREQ_QUERY_CURSOR, *PIKMD_UREQ_QUERY_CURSOR;

typedef struct _IKMD_UREQ_QUERY_CURSOR_OUT
{
    LONG X;
    LONG Y;
    ULONG PositionFlags;
    ULONG PositionId;
    ULONG Visible;
    ULONG ShapeFlags;
    ULONG ShapeWidth;
    ULONG ShapeHeight;
    ULONG ShapePitch;
    ULONG ShapeId;
    ULONG XHot;
    ULONG YHot;
    ULONG SdrWhiteLevel;
} IKMD_UREQ_QUERY_CURSOR_OUT, *PIKMD_UREQ_QUERY_CURSOR_OUT;

typedef struct _IKMD_UREQ_SET_OPM_CONTEXT
{
    ULONG Type;
    ULONG TargetIndex;
    ULONGLONG Context;
} IKMD_UREQ_SET_OPM_CONTEXT, *PIKMD_UREQ_SET_OPM_CONTEXT;

typedef struct _IKMD_UREQ_MONITOR_UPDATE
{
    ULONG Type;
    ULONG TargetIndex;
    ULONG ModeCount;
    PIKMD_MODE Modes;
} IKMD_UREQ_MONITOR_UPDATE, *PIKMD_UREQ_MONITOR_UPDATE;

typedef struct _IKMD_UREQ_SET_MAX_BANDWIDTH
{
    ULONG Type;
    ULONG Reserved;
    ULONGLONG MaxBandwidth;
} IKMD_UREQ_SET_MAX_BANDWIDTH, *PIKMD_UREQ_SET_MAX_BANDWIDTH;

typedef struct _IKMD_UREQ_SRM
{
    ULONG Type;
    ULONG Reserved;
    PVOID Buffer;
    ULONG BufferSize;
} IKMD_UREQ_SRM, *PIKMD_UREQ_SRM;

typedef struct _IKMD_UREQ_LINK_INFO
{
    ULONG Type;
    ULONG TargetIndex;
    ULONG WideColorSpace;
    ULONG HighColorSpace;
    ULONG DitheringSupport;
} IKMD_UREQ_LINK_INFO, *PIKMD_UREQ_LINK_INFO;

C_ASSERT(sizeof(IKMD_MODE) == 72);
C_ASSERT(sizeof(IKMD_PRESTART_DATA) == IKMD_PRESTART_DATA_SIZE);
C_ASSERT(FIELD_OFFSET(IKMD_PRESTART_DATA, NumOutputs) == 584);
C_ASSERT(sizeof(IKMD_KMSG_POWER) == 0x14);
C_ASSERT(sizeof(IKMD_KMSG_VISIBILITY) == 0x10);
C_ASSERT(sizeof(IKMD_KMSG_TERMINATE) == 0xC);
C_ASSERT(sizeof(IKMD_KMSG_GAMMA) == 0xC044);
C_ASSERT(sizeof(IKMD_KMSG_I2C_RECEIVE) == 0x18);
C_ASSERT(FIELD_OFFSET(IKMD_KMSG_I2C_TRANSMIT, Data) == 20);
C_ASSERT(FIELD_OFFSET(IKMD_KMSG_I2C_TRANSMIT_RECEIVE, Data) == 28);
C_ASSERT(sizeof(IKMD_KMSG_OPM_CERT_SIZE) == 0xC);
C_ASSERT(sizeof(IKMD_KMSG_OPM_CERT) == 0x10);
C_ASSERT(sizeof(IKMD_KMSG_OPM_CREATE) == 0x10);
C_ASSERT(sizeof(IKMD_UREQ_SETUP_CURSOR) == 0x30);
C_ASSERT(sizeof(IKMD_UREQ_QUERY_CURSOR) == 0x18);
C_ASSERT(sizeof(IKMD_UREQ_QUERY_CURSOR_OUT) == 0x34);
C_ASSERT(sizeof(IKMD_UREQ_MONITOR_UPDATE) == 0x18);
C_ASSERT(sizeof(IKMD_UREQ_SRM) == 0x18);
#ifdef _WIN64
C_ASSERT(sizeof(IKMD_KMSG_SWAPCHAIN) == 0x20);
C_ASSERT(sizeof(IKMD_KMSG_START_COMPLETE) == 0x30);
C_ASSERT(sizeof(IKMD_KMSG_START_COMPLETE_OUT) == 0x10);
C_ASSERT(sizeof(IKMD_KMSG_OPM_SIGNING_KEY) == 0x110);
C_ASSERT(sizeof(IKMD_KMSG_OPM_GET_INFO) == 0x1020);
C_ASSERT(FIELD_OFFSET(IKMD_KMSG_OPM_CONFIGURE, AdditionalParametersSize) == 4112);
C_ASSERT(FIELD_OFFSET(IKMD_KMSG_DIAG, Entries) == 32);
C_ASSERT(sizeof(IKMD_DIAG_ENTRY) == 32);
C_ASSERT(sizeof(IKMD_COMMIT_ENTRY) == 80);
C_ASSERT(FIELD_OFFSET(IKMD_COMMIT_ENTRY, SignalInfo) == 16);
C_ASSERT(FIELD_OFFSET(IKMD_KMSG_COMMIT, Entries) == 16);
C_ASSERT(sizeof(IKMD_UREQ_MONITOR_CONNECT) == 0x58);
C_ASSERT(sizeof(IKMD_UREQ_VIRTUAL_CONNECT) == 0x70);
#endif
