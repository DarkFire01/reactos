/*
 * PROJECT:     ReactOS Indirect Display Driver Class Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Private messages between IddCx, dxgkrnl and the indirect display miniport
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* D3DKMT_ESCAPE.Type for every IddCx escape */
#define IDD_ESCAPE_TYPE 30

/* Kernel to user requests arrive on this IOCTL: CTL_CODE(FILE_DEVICE_VIDEO, 0x300, METHOD_BUFFERED, FILE_ANY_ACCESS) */
#define IOCTL_IDD_KERNEL_MESSAGE 0x00230C00

/* At most this many out of order kernel requests are parked */
#define IDD_KERNEL_MAX_PENDING 9

typedef enum _DXGK_IDD_ESCAPE_CODE
{
    IddEscapeStartAdapter = 0,
    IddEscapeUserMessage = 1,
    IddEscapeDisplayConfig = 2,
    IddEscapeSetRenderAdapter = 3,
    IddEscapeSessionDiagnostics = 4,
    IddEscapeGetRenderAdapter = 5,
    IddEscapeSetOsIddFlags = 6,
    IddEscapeQueryOsIddFlags = 7
} DXGK_IDD_ESCAPE_CODE;

/* D3DKMT_ESCAPE private data, 48 bytes on x64 */
typedef struct _IDD_ESCAPE_DATA
{
    ULONG hAdapter;
    ULONG EscapeCode;
    ULONG Reserved0;
    ULONG InputSize;
    PVOID InputBuffer;
    ULONG OutputSize;
    ULONG Reserved1;
    PVOID OutputBuffer;
    ULONG BytesReturned;
} IDD_ESCAPE_DATA, *PIDD_ESCAPE_DATA;

/* Bits of the OS IDD flags escape code 7 returns */
#define IDD_OS_FLAG_D3D12 0x1
#define IDD_OS_FLAG_DISPLAY_ID_ONLY 0x2
#define IDD_OS_FLAG_UPDATE_REENCODE_COUNT 0x4

/* Escape code 0 input, 600 bytes */
typedef struct _IDD_START_ADAPTER_DATA
{
    WCHAR DeviceInstanceId[260];
    ULONG IsMiracast;
    ULONG IsVirtualMonitorDevice;
    ULONG OpmEnabled;
    ULONG UseSmallestMode;
    ULONG PreferPrecisePresentRegions;
    ULONG AllTargetModesMonitorCompatible;
    ULONG MiracastOrRemote;
    ULONG GammaSupported;
    ULONG I2CSupported;
    ULONG RemoteSessionDriver;
    ULONG RemoteAllCursorPosition;
    ULONG Reserved;
    ULONG PreferPhysicallyContiguous;
    ULONG AdapterFlag8000000;
    ULONG CanProcessFp16;
    ULONG AtomicI2CSupported;
    ULONG MaxMonitorsSupported;
    ULONG Padding;
    ULONG64 MaxDisplayPipelineRate;
} IDD_START_ADAPTER_DATA, *PIDD_START_ADAPTER_DATA;

/* User to kernel message types sent with escape code 1 */
typedef enum _IDD_USER_MESSAGE_TYPE
{
    IddUserMonitorConnect = 0,
    IddUserMonitorDisconnect = 1,
    IddUserSetupMouseCursor = 2,
    IddUserQueryMouseCursor = 3,
    IddUserTargetValue = 4,
    IddUserMonitorUpdate = 5,
    IddUserMaxPipelineRate = 6,
    IddUserSetSrmList = 7,
    IddUserGetSrmListVersion = 8,
    IddUserTargetInfo = 9,
    IddUserWppDump = 100,
    IddUserVirtualMonitorConnect = 200,
    IddUserVirtualMonitorDisconnect = 201
} IDD_USER_MESSAGE_TYPE;

/* One collated monitor or target mode, 72 bytes */
typedef struct _IDD_USER_MODE
{
    BOOLEAN FromMonitor;
    BOOLEAN FromTarget;
    DISPLAYCONFIG_2DREGION TotalSize;
    DISPLAYCONFIG_2DREGION ActiveSize;
    DISPLAYCONFIG_RATIONAL VSyncFreq;
    DISPLAYCONFIG_RATIONAL HSyncFreq;
    ULONG64 PixelRate;
    ULONG VSyncFreqDivider;
    BOOLEAN Preferred;
    ULONG64 RequiredBandwidth;
    ULONG PackedBitsPerComponent;
} IDD_USER_MODE, *PIDD_USER_MODE;

/* Type 0, 88 bytes */
typedef struct _IDD_USER_MONITOR_CONNECT
{
    ULONG Type;
    ULONG TargetIndex;
    ULONG MonitorType;
    ULONG Connected;
    GUID ContainerId;
    ULONG EdidSize;
    PVOID Edid;
    ULONG DisplayIdSize;
    PVOID DisplayId;
    ULONG PhysicalWidth;
    ULONG PhysicalHeight;
    ULONG ModeCount;
    PIDD_USER_MODE Modes;
} IDD_USER_MONITOR_CONNECT, *PIDD_USER_MONITOR_CONNECT;

/* Type 1, 12 bytes */
typedef struct _IDD_USER_MONITOR_DISCONNECT
{
    ULONG Type;
    ULONG TargetIndex;
    ULONG Reserved;
} IDD_USER_MONITOR_DISCONNECT, *PIDD_USER_MONITOR_DISCONNECT;

/* Type 9, 20 bytes */
typedef struct _IDD_USER_TARGET_INFO
{
    ULONG Type;
    ULONG TargetIndex;
    ULONG WideColorSpace;
    ULONG HighColorSpace;
    ULONG PackedDitheringSupport;
} IDD_USER_TARGET_INFO, *PIDD_USER_TARGET_INFO;

/* Kernel to user message types on IOCTL_IDD_KERNEL_MESSAGE */
typedef enum _IDD_KERNEL_MESSAGE_TYPE
{
    IddKernelSetPowerState = 0,
    IddKernelSetSourceVisibility = 1,
    IddKernelSetSwapChain = 3,
    IddKernelStartAdapterComplete = 4,
    IddKernelTerminateOutput = 5,
    IddKernelSetGammaRamp = 6,
    IddKernelOpmGetCertificateSize = 7,
    IddKernelOpmGetCertificate = 8,
    IddKernelOpmCreateProtectedOutput = 9,
    IddKernelOpmGetRandomNumber = 10,
    IddKernelOpmSetSigningKeyAndSequenceNumbers = 11,
    IddKernelOpmGetInformation = 12,
    IddKernelOpmConfigureProtectedOutput = 13,
    IddKernelOpmDestroyProtectedOutput = 14,
    IddKernelI2CTransmit = 15,
    IddKernelI2CReceive = 16,
    IddKernelTriggerWppDiagDump = 17,
    IddKernelSetTimings = 18,
    IddKernelI2CTransmitAndReceive = 19
} IDD_KERNEL_MESSAGE_TYPE;

typedef struct _IDD_KERNEL_HEADER
{
    ULONG Type;
    ULONG Sequence;
} IDD_KERNEL_HEADER, *PIDD_KERNEL_HEADER;

/* Type 1, 16 bytes */
typedef struct _IDD_KERNEL_SET_SOURCE_VISIBILITY
{
    IDD_KERNEL_HEADER Header;
    ULONG SourceId;
    ULONG Visible;
} IDD_KERNEL_SET_SOURCE_VISIBILITY, *PIDD_KERNEL_SET_SOURCE_VISIBILITY;

/* Type 3, 32 bytes */
typedef struct _IDD_KERNEL_SET_SWAPCHAIN
{
    IDD_KERNEL_HEADER Header;
    ULONG TargetId;
    ULONG Reserved;
    HANDLE SwapChain;
    LUID RenderAdapterLuid;
} IDD_KERNEL_SET_SWAPCHAIN, *PIDD_KERNEL_SET_SWAPCHAIN;

/* Type 4, 48 bytes */
#include <pshpack4.h>
typedef struct _IDD_KERNEL_START_ADAPTER_COMPLETE
{
    IDD_KERNEL_HEADER Header;
    NTSTATUS Status;
    LUID AdapterLuid;
    /* Kept by IddCx for diagnostics only */
    LUID AuxiliaryLuid;
    UCHAR AuxiliaryData[16];
    ULONG AuxiliaryValue;
} IDD_KERNEL_START_ADAPTER_COMPLETE, *PIDD_KERNEL_START_ADAPTER_COMPLETE;
#include <poppack.h>

/* Type 4 output, 16 bytes */
typedef struct _IDD_KERNEL_START_ADAPTER_COMPLETE_OUT
{
    ULONG HostProcessId;
    ULONG Reserved;
    HANDLE InitFinishedEvent;
} IDD_KERNEL_START_ADAPTER_COMPLETE_OUT, *PIDD_KERNEL_START_ADAPTER_COMPLETE_OUT;

/* Type 5, 12 bytes */
typedef struct _IDD_KERNEL_TERMINATE_OUTPUT
{
    IDD_KERNEL_HEADER Header;
    ULONG SourceId;
} IDD_KERNEL_TERMINATE_OUTPUT, *PIDD_KERNEL_TERMINATE_OUTPUT;

/* DEVPKEY_IndirectDisplay value IddCx writes on the device, 28 bytes */
typedef struct _IDD_DEVICE_PROPERTY
{
    LUID AdapterLuid;
    ULONG AdapterKind;
    ULONG MaxMonitorsSupported;
    ULONG Reserved;
    ULONG ClientMajorVersion;
    ULONG ClientMinorVersion;
} IDD_DEVICE_PROPERTY, *PIDD_DEVICE_PROPERTY;

#ifdef __cplusplus
}
#endif
