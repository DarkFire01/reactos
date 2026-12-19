/*
 * PROJECT:     ReactOS Indirect Display Driver Class Extension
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
#include <objbase.h>
#undef WIN32_NO_STATUS

#include <wdmdefs.h>
#include <wdf.h>
#include <wudfbind.h>
#include <devpropdef.h>
#include <initguid.h>
#include <devpkey.h>
#include <ntddvdeo.h>
#include <d3dkmthk.h>

#define IDD_STUB
#include <IddCx.h>
#include <iddcx_kmd.h>

#ifndef MAXULONG
#define MAXULONG 0xFFFFFFFF
#endif

#define IDD_TRACE(...) DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_TRACE_LEVEL, __VA_ARGS__)
#define IDD_ERROR(...) DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_ERROR_LEVEL, __VA_ARGS__)
#define IDD_UNIMPLEMENTED(Name) IDD_ERROR("IddCx: %s is not implemented\n", Name)

/* Version this class extension serves */
#define IDD_CX_MAJOR 1
#define IDD_CX_MINOR 11
#define IDD_CX_FUNCTION_COUNT 39
#define IDD_CX_STRUCTURE_COUNT 107

#define IDD_CLIENT_SIGNATURE 0x43446449

#define IDD_MAX_MONITORS 16
#define IDD_MAX_COLLATED_MODES 200
#define IDD_MAX_DESCRIPTION_SIZE 0x7F00
#define IDD_MAX_REENCODE_FRAMES 100
#define IDD_OS_TARGET_BASE 256
#define IDD_INIT_FINISHED_TIMEOUT_MS 10000

/* Per client record handed out by IddCxLibraryBindClient; the client sees Globals */
typedef struct _IDD_CLIENT
{
    ULONG Signature;
    ULONG Major;
    ULONG Minor;
    ULONG Build;
    IDD_CX_CLIENT_CONFIG Config;
    ULONG OpmMode;
    IDD_DRIVER_GLOBALS Globals;
} IDD_CLIENT, *PIDD_CLIENT;

typedef enum _IDD_ADAPTER_STATE
{
    IddAdapterFailed = 0,
    IddAdapterStarting = 1,
    IddAdapterStarted = 2,
    IddAdapterStopped = 3
} IDD_ADAPTER_STATE;

typedef struct _IDD_ADAPTER *PIDD_ADAPTER;
typedef struct _IDD_MONITOR *PIDD_MONITOR;

typedef struct _IDD_DEVICE
{
    WDFDEVICE Device;
    PIDD_CLIENT Client;
    ULONG ClientMajor;
    ULONG ClientMinor;
    IDD_CX_CLIENT_CONFIG Config;
    ULONG OpmMode;
    PIDD_ADAPTER Adapter;
    WDFQUEUE IoctlQueue;
    WDFQUEUE PendingQueue;
    ULONG ExpectedSequence;
} IDD_DEVICE, *PIDD_DEVICE;

typedef struct _IDD_ADAPTER
{
    IDDCX_ADAPTER Object;
    PIDD_DEVICE Device;
    IDD_ADAPTER_STATE State;
    IDDCX_ADAPTER_FLAGS Flags;
    ULONG MaxMonitors;
    UINT64 MaxDisplayPipelineRate;
    IDDCX_TRANSMISSION_TYPE TransmissionType;
    IDDCX_FEATURE_IMPLEMENTATION GammaSupport;
    ULONG StaticDesktopReencodeFrameCount;
    BOOLEAN ModesV2;
    LUID IddLuid;
    LUID AdapterLuid;
    D3DKMT_HANDLE KmtAdapter;
    LUID AuxiliaryLuid;
    UCHAR AuxiliaryData[16];
    ULONG AuxiliaryValue;
    ULONG TargetInfoQueried;
    SRWLOCK MonitorLock;
    PIDD_MONITOR Monitors[IDD_MAX_MONITORS];
} IDD_ADAPTER;

typedef struct _IDD_MONITOR
{
    IDDCX_MONITOR Object;
    PIDD_ADAPTER Adapter;
    ULONG ConnectorIndex;
    DISPLAYCONFIG_VIDEO_OUTPUT_TECHNOLOGY MonitorType;
    GUID ContainerId;
    IDDCX_MONITOR_DESCRIPTION_TYPE DescriptionType;
    ULONG DescriptionSize;
    PUCHAR Description;
    IDDCX_MONITOR_MODE2 *MonitorModes;
    ULONG MonitorModeCount;
    ULONG PreferredMonitorMode;
    IDDCX_TARGET_MODE2 *TargetModes;
    ULONG TargetModeCount;
    ULONG PhysicalWidth;
    ULONG PhysicalHeight;
} IDD_MONITOR;

/* Parked kernel request */
typedef struct _IDD_REQUEST_SEQUENCE
{
    ULONG Sequence;
} IDD_REQUEST_SEQUENCE, *PIDD_REQUEST_SEQUENCE;

/* Work item that reports adapter init completion to the client */
typedef struct _IDD_INIT_FINISHED_WORK
{
    PIDD_ADAPTER Adapter;
    NTSTATUS Status;
    HANDLE Event;
} IDD_INIT_FINISHED_WORK, *PIDD_INIT_FINISHED_WORK;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(IDD_DEVICE, IddGetDevice);
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(IDD_ADAPTER, IddGetAdapter);
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(IDD_MONITOR, IddGetMonitor);
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(IDD_REQUEST_SEQUENCE, IddGetRequestSequence);
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(IDD_INIT_FINISHED_WORK, IddGetInitFinishedWork);

/* Class extension slots the public header leaves out */
typedef
NTSTATUS
(NTAPI *PFN_IDDCXDEVICEINITOPMMODE)(
    _In_ PIDD_DRIVER_GLOBALS DriverGlobals,
    _Inout_ PWDFDEVICE_INIT DeviceInit,
    _In_ const ULONG *OpmMode);

/* WDFCX_PNPPOWER_EVENT_CALLBACKS as of WDF 2.25, 200 bytes */
typedef
NTSTATUS
NTAPI
IDD_EVT_CX_RELEASE_HARDWARE(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesTranslated);

typedef struct _IDD_CX_PNPPOWER_CALLBACKS
{
    ULONG Size;
    PVOID EvtCxDevicePrePrepareHardware;
    PVOID EvtCxDevicePrePrepareHardwareFailedCleanup;
    PVOID EvtCxDevicePostPrepareHardware;
    IDD_EVT_CX_RELEASE_HARDWARE *EvtCxDevicePreReleaseHardware;
    IDD_EVT_CX_RELEASE_HARDWARE *EvtCxDevicePostReleaseHardware;
    PVOID Reserved[19];
} IDD_CX_PNPPOWER_CALLBACKS, *PIDD_CX_PNPPOWER_CALLBACKS;

typedef
PWDFCXDEVICE_INIT
(NTAPI *PFN_IDD_WDFCXDEVICEINITALLOCATE)(
    _In_ PWDF_DRIVER_GLOBALS DriverGlobals,
    _In_ PWDFDEVICE_INIT DeviceInit);

typedef
VOID
(NTAPI *PFN_IDD_WDFCXDEVICEINITSETPNPPOWEREVENTCALLBACKS)(
    _In_ PWDF_DRIVER_GLOBALS DriverGlobals,
    _In_ PWDFCXDEVICE_INIT CxDeviceInit,
    _In_ PIDD_CX_PNPPOWER_CALLBACKS Callbacks);

/* gdi32 export the public d3dkmthk.h does not declare */
typedef struct _IDD_KMT_ABANDON_SWAPCHAIN
{
    HANDLE hSwapChain;
} IDD_KMT_ABANDON_SWAPCHAIN;

EXTERN_C
NTSTATUS
APIENTRY
D3DKMTAbandonSwapChain(
    _In_ const IDD_KMT_ABANDON_SWAPCHAIN *Args);

/* driver.cpp */
extern ULONG IddOsFeatureFlags;
extern BOOLEAN IddCheckOsFeatureSupportCalled;
extern const size_t IddStructureSizes[IDD_CX_STRUCTURE_COUNT];

PIDD_CLIENT
IddClientFromGlobals(
    _In_ PIDD_DRIVER_GLOBALS DriverGlobals);

/* device.cpp */
NTSTATUS
NTAPI
IddCxDeviceInitConfigImpl(
    _In_ PIDD_DRIVER_GLOBALS DriverGlobals,
    _Inout_ PWDFDEVICE_INIT DeviceInit,
    _In_ const IDD_CX_CLIENT_CONFIG *Config);

NTSTATUS
NTAPI
IddCxDeviceInitOpmModeImpl(
    _In_ PIDD_DRIVER_GLOBALS DriverGlobals,
    _Inout_ PWDFDEVICE_INIT DeviceInit,
    _In_ const ULONG *OpmMode);

NTSTATUS
NTAPI
IddCxDeviceInitializeImpl(
    _In_ PIDD_DRIVER_GLOBALS DriverGlobals,
    _In_ WDFDEVICE Device);

/* adapter.cpp */
NTSTATUS
NTAPI
IddCxAdapterInitAsyncImpl(
    _In_ PIDD_DRIVER_GLOBALS DriverGlobals,
    _In_ const IDARG_IN_ADAPTER_INIT *pInArgs,
    _Out_ IDARG_OUT_ADAPTER_INIT *pOutArgs);

NTSTATUS
IddAdapterSendUserMessage(
    _In_ PIDD_ADAPTER Adapter,
    _In_ ULONG InputSize,
    _In_reads_bytes_opt_(InputSize) PVOID Input,
    _In_ ULONG OutputSize,
    _Out_writes_bytes_opt_(OutputSize) PVOID Output,
    _In_ ULONG EscapeCode,
    _Out_opt_ PULONG BytesReturned);

NTSTATUS
IddAdapterHandleKernelMessage(
    _In_ PIDD_ADAPTER Adapter,
    _In_ ULONG InputSize,
    _In_reads_bytes_(InputSize) PVOID Input,
    _In_ ULONG OutputSize,
    _Out_writes_bytes_opt_(OutputSize) PVOID Output,
    _Out_ PULONG BytesWritten);

VOID
IddAdapterStop(
    _In_ PIDD_ADAPTER Adapter);

NTSTATUS
IddAdapterValidateState(
    _In_ PIDD_ADAPTER Adapter,
    _In_ BOOLEAN AllowStarting);

/* monitor.cpp */
NTSTATUS
NTAPI
IddCxMonitorCreateImpl(
    _In_ PIDD_DRIVER_GLOBALS DriverGlobals,
    _In_ IDDCX_ADAPTER AdapterObject,
    _In_ const IDARG_IN_MONITORCREATE *pInArgs,
    _Out_ IDARG_OUT_MONITORCREATE *pOutArgs);

NTSTATUS
NTAPI
IddCxMonitorArrivalImpl(
    _In_ PIDD_DRIVER_GLOBALS DriverGlobals,
    _In_ IDDCX_MONITOR MonitorObject,
    _Out_ IDARG_OUT_MONITORARRIVAL *pOutArgs);

NTSTATUS
NTAPI
IddCxMonitorDepartureImpl(
    _In_ PIDD_DRIVER_GLOBALS DriverGlobals,
    _In_ IDDCX_MONITOR MonitorObject);

PIDD_MONITOR
IddAdapterFindMonitor(
    _In_ PIDD_ADAPTER Adapter,
    _In_ ULONG ConnectorIndex);
