/*
 * PROJECT:     ReactOS Remote Desktop Indirect Display Driver
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Private declarations
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <wingdi.h>
#include <winreg.h>
#include <objbase.h>
#undef WIN32_NO_STATUS

#include <wdmdefs.h>
#include <wdf.h>
#include <devpropdef.h>
#include <initguid.h>
#include <devpkey.h>
#include <ntddvdeo.h>
#include <IddCx.h>
#include <dxgi1_4.h>
#include <winioctl.h>
#include <rdpidd_ioctl.h>

/* wdfassert.h turns DbgPrint into a macro, debug.h needs the function */
#undef DbgPrint
#include <debug.h>

#ifndef MAXULONG
#define MAXULONG 0xFFFFFFFF
#endif

/* Version reported to the remote desktop stack */
#define RDPIDD_DRIVER_VERSION   0x1900
#define RDPIDD_DRIVER_REVISION  4

#define RDPIDD_MAX_MONITORS     16
#define RDPIDD_DEFAULT_REFRESH  32
#define RDPIDD_MIN_RESOLUTION   200
#define RDPIDD_CURSOR_SIZE      96
#define RDPIDD_LARGE_CURSOR     384

/* RDPIDD_CONFIG.Present bits, one per field type */
#define RDPIDD_HAVE_MODES       (1 << (RDPIDD_FIELD_MODE - 1))
#define RDPIDD_HAVE_PLACEMENT   (1 << (RDPIDD_FIELD_PLACEMENT - 1))
#define RDPIDD_HAVE_SCALE       (1 << (RDPIDD_FIELD_SCALE - 1))
#define RDPIDD_HAVE_PHYSICAL    (1 << (RDPIDD_FIELD_PHYSICAL_SIZE - 1))
#define RDPIDD_HAVE_COLORIMETRY (1 << (RDPIDD_FIELD_COLORIMETRY - 1))
#define RDPIDD_HAVE_SDR_WHITE   (1 << (RDPIDD_FIELD_SDR_WHITE - 1))
#define RDPIDD_HAVE_DESCRIPTION (1 << (RDPIDD_FIELD_DESCRIPTION - 1))
#define RDPIDD_HAVE_CONTAINER   (1 << (RDPIDD_FIELD_CONTAINER - 1))
#define RDPIDD_HAVE_ARRIVAL     (RDPIDD_HAVE_PLACEMENT | RDPIDD_HAVE_SCALE | RDPIDD_HAVE_PHYSICAL)

/* One monitor's layout as the remote desktop stack described it */
typedef struct _RDPIDD_CONFIG
{
    ULONG RefreshOverride;
    IDDCX_WIRE_BITS_PER_COMPONENT DescriptionBits;
    ULONG PathFlags;
    ULONG Present;
    ULONG PreferredIndex;
    UCHAR MonitorId[16];
    ULONG ModeCount;
    PRDPIDD_FIELD_MODE_DATA Modes;
    RDPIDD_FIELD_PLACEMENT_DATA Placement;
    RDPIDD_FIELD_SCALE_DATA Scale;
    RDPIDD_FIELD_PHYSICAL_SIZE_DATA Physical;
    RDPIDD_FIELD_COLORIMETRY_DATA Colorimetry;
    RDPIDD_FIELD_VALUE_DATA SdrWhite;
    RDPIDD_FIELD_CONTAINER_DATA Container;
    ULONG DescriptionType;
    ULONG DescriptionSize;
    PUCHAR Description;
} RDPIDD_CONFIG, *PRDPIDD_CONFIG;

typedef struct _RDPIDD_ADAPTER *PRDPIDD_ADAPTER;
typedef struct _RDPIDD_MONITOR *PRDPIDD_MONITOR;

/* Frame processing for one assigned swapchain */
typedef struct _RDPIDD_SWAPCHAIN
{
    PRDPIDD_MONITOR Monitor;
    IDDCX_SWAPCHAIN SwapChain;
    HANDLE SurfaceEvent;
    HANDLE StopEvent;
    HANDLE Thread;
    HMODULE DxgiModule;
    HMODULE D3D11Module;
    ID3D11Device *Device;
    ID3D11DeviceContext *Context;
    IDXGIDevice *DxgiDevice;
    BOOL SystemMemory;
    BOOLEAN FirstFrameSeen;
    ULONG DirtyCapacity;
    RECT *DirtyRects;
} RDPIDD_SWAPCHAIN, *PRDPIDD_SWAPCHAIN;

typedef struct _RDPIDD_MONITOR
{
    PRDPIDD_ADAPTER Adapter;
    IDDCX_MONITOR MonitorObject;
    CRITICAL_SECTION Lock;
    RDPIDD_CONFIG Config;
    ULONG Slot;
    ULONG ConnectorIndex;
    ULONG DisplayIndex;
    ULONG TargetModeCount;
    IDDCX_TARGET_MODE2 *TargetModes;
    LUID OsAdapterLuid;
    ULONG OsTargetId;
    BOOLEAN Arrived;
    BOOLEAN Departing;
    ULONG CursorSize;
    ULONG CursorMode;
    DISPLAYCONFIG_VIDEO_SIGNAL_INFO CommittedSignal;
    IDDCX_WIRE_FORMAT_INFO CommittedWire;
    PRDPIDD_SWAPCHAIN SwapChain;
} RDPIDD_MONITOR;

/* Encoder module and its NegotiateVersions version records */
typedef struct _RDPIDD_VERSION_INFO
{
    ULONG Size;
    ULONG Major;
    ULONG Minor;
    ULONG Reserved;
} RDPIDD_VERSION_INFO, *PRDPIDD_VERSION_INFO;

typedef HRESULT (WINAPI *PFN_RDPIDD_NEGOTIATE_VERSIONS)(
    _In_ const RDPIDD_VERSION_INFO *Driver,
    _Out_ PRDPIDD_VERSION_INFO Encoder,
    _Out_ PRDPIDD_VERSION_INFO Protocol);

typedef struct _RDPIDD_ADAPTER
{
    WDFDEVICE Device;
    IDDCX_ADAPTER AdapterObject;
    CRITICAL_SECTION Lock;

    /* Device properties set by the session manager */
    ULONG SessionId;
    LUID TerminalLuid;
    LUID RenderLuid;
    GUID ActivityId;
    BOOLEAN ConsoleMode;

    /* Registry and policy */
    ULONG RefreshRate;
    ULONG GpuPriorityMode;
    BOOLEAN HandleLostGpu;
    BOOLEAN PreciseRegions;
    BOOLEAN FrameDumpEnabled;
    BOOLEAN FrameDumpAutoStart;

    ULONG OsFeatures;
    IDDCX_ENDPOINT_VERSION HardwareVersion;
    IDDCX_ENDPOINT_VERSION FirmwareVersion;
    IDDCX_ADAPTER_CAPS Caps;

    /* Binding to the remote desktop stack */
    BOOLEAN Bound;
    ULONG SessionKind;
    ULONG BindCapabilities;
    ULONG BinderProcessId;

    /* Encoder module and processor, the frame consumer seam */
    HMODULE EncoderModule;
    BOOLEAN EncoderLoaded;
    WCHAR EncoderName[RDPIDD_ENCODER_NAME_CHARS];
    RDPIDD_VERSION_INFO EncoderVersion;
    RDPIDD_VERSION_INFO ProtocolVersion;
    BOOLEAN ProcessorStarted;
    GUID ProcessorId;
    GUID PendingProcessorId;

    struct _RDPIDD_FILE_CONTEXT *FileChannelOwner;
    GUID FileChannelId;
    ULONG FileChannelMode;

    LONG CursorMode;
    ULONG ReencodeFrameCount;

    /* Monitors by slot, plus the connector stack (next free index on top) */
    PRDPIDD_MONITOR Monitors[RDPIDD_MAX_MONITORS];
    ULONG FreeConnectors[RDPIDD_MAX_MONITORS];
    ULONG FreeConnectorCount;
    RECT Desktop;
} RDPIDD_ADAPTER;

typedef struct _RDPIDD_DEVICE_CONTEXT
{
    PRDPIDD_ADAPTER Adapter;
    SRWLOCK RundownLock;
    BOOLEAN Running;
    CRITICAL_SECTION QueueLock;
    BOOLEAN QueueLockReady;
    WDFQUEUE PendingQueue;
    BOOLEAN HasPending;
} RDPIDD_DEVICE_CONTEXT, *PRDPIDD_DEVICE_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RDPIDD_DEVICE_CONTEXT, RdpIddGetDeviceContext);

typedef struct _RDPIDD_FILE_CONTEXT
{
    ULONG ProcessId;
    BOOLEAN RailLockHeld;
    BOOLEAN Privileged;
} RDPIDD_FILE_CONTEXT, *PRDPIDD_FILE_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RDPIDD_FILE_CONTEXT, RdpIddGetFileContext);

typedef struct _RDPIDD_ADAPTER_CONTEXT
{
    PRDPIDD_ADAPTER Adapter;
} RDPIDD_ADAPTER_CONTEXT, *PRDPIDD_ADAPTER_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RDPIDD_ADAPTER_CONTEXT, RdpIddGetAdapterContext);

typedef struct _RDPIDD_MONITOR_CONTEXT
{
    PRDPIDD_MONITOR Monitor;
} RDPIDD_MONITOR_CONTEXT, *PRDPIDD_MONITOR_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RDPIDD_MONITOR_CONTEXT, RdpIddGetMonitorContext);

/* A request with its retrieved buffers */
typedef struct _RDPIDD_IO
{
    PVOID Input;
    SIZE_T InputLength;
    PVOID Output;
    SIZE_T OutputLength;
    ULONG_PTR Information;
} RDPIDD_IO, *PRDPIDD_IO;

/* driver.cpp */
NTSTATUS
RdpIddStatusFromHr(
    _In_ HRESULT Result);

EVT_IDD_CX_DEVICE_IO_CONTROL RdpIddEvtDeviceIoControl;

/* adapter.cpp */
_Must_inspect_result_
NTSTATUS
RdpIddAdapterCreate(
    _In_ WDFDEVICE Device,
    _Out_ PRDPIDD_ADAPTER *Adapter);

VOID
RdpIddAdapterDestroy(
    _In_ PRDPIDD_ADAPTER Adapter);

NTSTATUS
RdpIddAdapterStart(
    _In_ PRDPIDD_ADAPTER Adapter);

VOID
RdpIddAdapterStop(
    _In_ PRDPIDD_ADAPTER Adapter);

BOOLEAN
RdpIddAdapterIsReady(
    _In_ PRDPIDD_ADAPTER Adapter);

VOID
RdpIddAdapterFileClosed(
    _In_ PRDPIDD_ADAPTER Adapter,
    _In_ PRDPIDD_FILE_CONTEXT File);

VOID
RdpIddAdapterSetRenderAdapter(
    _In_ PRDPIDD_ADAPTER Adapter);

NTSTATUS
RdpIddAdapterCommand(
    _In_ PRDPIDD_ADAPTER Adapter,
    _In_ PRDPIDD_FILE_CONTEXT File,
    _Inout_ PRDPIDD_IO Io);

NTSTATUS
RdpIddAdapterEncoderRequest(
    _In_ PRDPIDD_ADAPTER Adapter,
    _In_ ULONG IoControlCode,
    _Inout_ PRDPIDD_IO Io);

VOID
RdpIddAdapterReportCritical(
    _In_ PRDPIDD_ADAPTER Adapter,
    _In_ ULONG Major,
    _In_ ULONG Minor);

EVT_IDD_CX_ADAPTER_INIT_FINISHED RdpIddEvtAdapterInitFinished;
EVT_IDD_CX_ADAPTER_COMMIT_MODES2 RdpIddEvtAdapterCommitModes2;
EVT_IDD_CX_ADAPTER_QUERY_TARGET_INFO RdpIddEvtAdapterQueryTargetInfo;

/* layout.cpp */
NTSTATUS
RdpIddSetMonitors(
    _In_ PRDPIDD_ADAPTER Adapter,
    _In_ PRDPIDD_IO Io);

VOID
RdpIddRemoveAllMonitors(
    _In_ PRDPIDD_ADAPTER Adapter);

VOID
RdpIddConfigFree(
    _Inout_ PRDPIDD_CONFIG Config);

/* monitor.cpp */
NTSTATUS
RdpIddMonitorCreate(
    _In_ PRDPIDD_ADAPTER Adapter,
    _Inout_ PRDPIDD_CONFIG Config,
    _Out_ PRDPIDD_MONITOR *Monitor);

VOID
RdpIddMonitorRemove(
    _In_ PRDPIDD_MONITOR Monitor);

NTSTATUS
RdpIddMonitorBuildTargetModes(
    _Inout_ PRDPIDD_MONITOR Monitor);

VOID
RdpIddMonitorSetCursorMode(
    _In_ PRDPIDD_MONITOR Monitor,
    _In_ ULONG Mode);

NTSTATUS
RdpIddEdidReadColorDepths(
    _In_reads_bytes_(Size) const UCHAR *Edid,
    _In_ ULONG Size,
    _Out_ IDDCX_WIRE_BITS_PER_COMPONENT *Bits);

EVT_IDD_CX_PARSE_MONITOR_DESCRIPTION2 RdpIddEvtParseMonitorDescription2;
EVT_IDD_CX_MONITOR_GET_DEFAULT_DESCRIPTION_MODES RdpIddEvtMonitorGetDefaultModes;
EVT_IDD_CX_MONITOR_QUERY_TARGET_MODES2 RdpIddEvtMonitorQueryTargetModes2;
EVT_IDD_CX_MONITOR_SET_GAMMA_RAMP RdpIddEvtMonitorSetGammaRamp;
EVT_IDD_CX_MONITOR_SET_DEFAULT_HDR_METADATA RdpIddEvtMonitorSetDefaultHdrMetaData;
EVT_IDD_CX_MONITOR_OPM_GET_CERTIFICATE_SIZE RdpIddEvtOpmGetCertificateSize;
EVT_IDD_CX_MONITOR_OPM_GET_CERTIFICATE RdpIddEvtOpmGetCertificate;
EVT_IDD_CX_MONITOR_OPM_CREATE_PROTECTED_OUTPUT RdpIddEvtOpmCreateProtectedOutput;
EVT_IDD_CX_MONITOR_OPM_GET_RANDOM_NUMBER RdpIddEvtOpmGetRandomNumber;
EVT_IDD_CX_MONITOR_OPM_SET_SIGNING_KEY_AND_SEQUENCE_NUMBERS RdpIddEvtOpmSetSigningKey;
EVT_IDD_CX_MONITOR_OPM_GET_INFOMATION RdpIddEvtOpmGetInformation;
EVT_IDD_CX_MONITOR_OPM_CONFIGURE_PROTECTED_OUTPUT RdpIddEvtOpmConfigureProtectedOutput;
EVT_IDD_CX_MONITOR_OPM_DESTROY_PROTECTED_OUTPUT RdpIddEvtOpmDestroyProtectedOutput;

/* swapchain.cpp */
EVT_IDD_CX_MONITOR_ASSIGN_SWAPCHAIN RdpIddEvtMonitorAssignSwapChain;
EVT_IDD_CX_MONITOR_UNASSIGN_SWAPCHAIN RdpIddEvtMonitorUnassignSwapChain;

VOID
RdpIddSwapChainDestroy(
    _In_ PRDPIDD_SWAPCHAIN SwapChain);

VOID
RdpIddSwapChainApplyReencodeCount(
    _In_ PRDPIDD_SWAPCHAIN SwapChain,
    _In_ ULONG Count);
