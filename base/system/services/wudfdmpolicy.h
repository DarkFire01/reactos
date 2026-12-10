/*
 * PROJECT:     ReactOS Service Control Manager
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Host pooling and launch rules of the UMDF driver manager
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* Plain Win32 only, so the API tests can build it on its own */

#pragma once

#include <wudfprocmgmt.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Groups every pooled devnode without its own DeviceGroupId falls into */
#define WUDFDM_POOL_DEFAULT L"WudfDefaultDevicePool"
#define WUDFDM_POOL_HIGH L"WudfDefaultDevicePoolPriorityHigh"

/* HostPriority values a device key may carry */
#define WUDFDM_PRIORITY_NORMAL 0
#define WUDFDM_PRIORITY_HIGH 2

/* Values of HostProcessSharedByDefault */
#define WUDFDM_SHARING_NONE 0
#define WUDFDM_SHARING_ALL 1
#define WUDFDM_SHARING_RECENT_DRIVERS 2

/* Why a devnode ended up where it did */
#define WUDFDM_TAG_SHARING_DISABLED 0x01
#define WUDFDM_TAG_DEVICE_GROUP 0x02
#define WUDFDM_TAG_DEFAULT_POOL 0x04
#define WUDFDM_TAG_HIGH_POOL 0x08
#define WUDFDM_TAG_LEFT_POOL 0x40

/* Exit code the driver manager kills a host with */
#define WUDFDM_HOST_KILL_CODE 0x70000003

/* First UMDF version whose drivers may share a host when sharing is limited */
#define WUDFDM_POOL_MIN_MAJOR 1
#define WUDFDM_POOL_MIN_MINOR 11

BOOLEAN
NTAPI
DmDriverAllowsPooling(
    _In_ ULONG MajorVersion,
    _In_ ULONG MinorVersion);

PCWSTR
NTAPI
DmPickDefaultPool(
    _In_ ULONG SharingMode,
    _In_ BOOLEAN HasDeviceGroup,
    _In_ BOOLEAN SharingEnabled,
    _In_ ULONG HostPriority,
    _In_ BOOLEAN DriversAllowPooling,
    _Inout_ PULONG TagFlags);

ULONGLONG
NTAPI
DmHostArgument(
    _In_ ULONG UnhandledExceptionMode,
    _In_ ULONG DumpMode);

PWSTR
NTAPI
DmFormatHostCommandLine(
    _In_ PCWSTR ImagePath,
    _In_ PCWSTR HostGuid,
    _In_ PCWSTR IoEventPort,
    _In_ PCWSTR SystemEventPort,
    _In_ PCWSTR IoCancelPort,
    _In_ PCWSTR NonStateChangingPort,
    _In_ PCWSTR LifetimeId,
    _In_opt_ PCWSTR DeviceGroup,
    _In_ ULONGLONG HostArgument);

PWDFPROCMGMT_IOCTL_SET_PROCESS_ID
NTAPI
DmBuildSetProcessId(
    _In_ HANDLE ProcessHandle,
    _In_ ULONG TimeoutSeconds,
    _In_ ULONG DebugFlags,
    _In_ WUDF_SERVICE_TYPE ServiceType,
    _In_ PCWSTR IoEventPort,
    _In_ PCWSTR IoCancelPort,
    _In_ PCWSTR SystemEventPort,
    _In_ PCWSTR NonStateChangingPort,
    _In_ PCWSTR LifetimeId,
    _In_ PCWSTR PdoName,
    _Out_ PSIZE_T Length);

VOID
NTAPI
DmFreePolicyBuffer(
    _In_opt_ PVOID Buffer);

#ifdef __cplusplus
}
#endif
