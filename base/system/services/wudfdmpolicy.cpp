/*
 * PROJECT:     ReactOS Service Control Manager
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Host pooling and launch rules of the UMDF driver manager
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *****************************************************************/

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>

#define NTOS_MODE_USER
#include <ndk/rtltypes.h>
#include <strsafe.h>

#include "wudfdmpolicy.h"

/* FUNCTIONS ****************************************************************/

/**
 * @brief Drivers built against UMDF older than 1.11 never share a host when sharing is limited.
 */
BOOLEAN
NTAPI
DmDriverAllowsPooling(
    _In_ ULONG MajorVersion,
    _In_ ULONG MinorVersion)
{
    if (MajorVersion > WUDFDM_POOL_MIN_MAJOR)
        return TRUE;

    return (MajorVersion == WUDFDM_POOL_MIN_MAJOR && MinorVersion >= WUDFDM_POOL_MIN_MINOR);
}

/**
 * @brief Chooses the default pool of a new driver devnode.
 * @return The pool name, or NULL when the devnode gets a host of its own or keeps its group.
 */
PCWSTR
NTAPI
DmPickDefaultPool(
    _In_ ULONG SharingMode,
    _In_ BOOLEAN HasDeviceGroup,
    _In_ BOOLEAN SharingEnabled,
    _In_ ULONG HostPriority,
    _In_ BOOLEAN DriversAllowPooling,
    _Inout_ PULONG TagFlags)
{
    if (SharingMode == WUDFDM_SHARING_NONE)
        return NULL;

    if (HasDeviceGroup)
    {
        *TagFlags |= WUDFDM_TAG_DEVICE_GROUP;
        return NULL;
    }

    if (!SharingEnabled)
    {
        *TagFlags |= WUDFDM_TAG_SHARING_DISABLED;
        return NULL;
    }

    if (SharingMode == WUDFDM_SHARING_RECENT_DRIVERS && !DriversAllowPooling)
        return NULL;

    if (HostPriority == WUDFDM_PRIORITY_HIGH)
    {
        *TagFlags |= WUDFDM_TAG_HIGH_POOL;
        return WUDFDM_POOL_HIGH;
    }

    *TagFlags |= WUDFDM_TAG_DEFAULT_POOL;
    return WUDFDM_POOL_DEFAULT;
}

/**
 * @brief Packs the crash handling options into the -HostArg value.
 */
ULONGLONG
NTAPI
DmHostArgument(
    _In_ ULONG UnhandledExceptionMode,
    _In_ ULONG DumpMode)
{
    return (UnhandledExceptionMode & 0xF) | ((ULONGLONG)(DumpMode & 0xF) << 4);
}

/**
 * @brief Builds the WUDFHost.exe command line. Free the result with DmFreePolicyBuffer.
 */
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
    _In_ ULONGLONG HostArgument)
{
    WCHAR Argument[21];
    PWSTR CommandLine;
    SIZE_T Cch;

    if (DeviceGroup == NULL)
        DeviceGroup = L"";

    if (FAILED(StringCchPrintfW(Argument, RTL_NUMBER_OF(Argument), L"%I64u", HostArgument)))
        return NULL;

    /* Switch names, quotes, spaces and the terminator fit in 160 characters */
    Cch = wcslen(ImagePath) + wcslen(HostGuid) + wcslen(IoEventPort) + wcslen(SystemEventPort) +
          wcslen(IoCancelPort) + wcslen(NonStateChangingPort) + wcslen(LifetimeId) +
          wcslen(DeviceGroup) + wcslen(Argument) + 160;

    CommandLine = (PWSTR)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Cch * sizeof(WCHAR));
    if (CommandLine == NULL)
        return NULL;

    if (FAILED(StringCchPrintfW(CommandLine,
                                Cch,
                                L"\"%s\" -HostGUID:%s -IoEventPortName:%s -SystemEventPortName:%s "
                                L"-IoCancelEventPortName:%s -NonStateChangingEventPortName:%s "
                                L"-LifetimeId:%s -DeviceGroupId:%s -HostArg:%s",
                                ImagePath,
                                HostGuid,
                                IoEventPort,
                                SystemEventPort,
                                IoCancelPort,
                                NonStateChangingPort,
                                LifetimeId,
                                DeviceGroup,
                                Argument)))
    {
        HeapFree(GetProcessHeap(), 0, CommandLine);
        return NULL;
    }

    return CommandLine;
}

/**
 * @brief Fills the request the reflector gets with a new host process.
 * Free the result with DmFreePolicyBuffer.
 */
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
    _Out_ PSIZE_T Length)
{
    PWDFPROCMGMT_IOCTL_SET_PROCESS_ID Request;
    SIZE_T NameCch;
    SIZE_T Size;
    HRESULT Result;

    *Length = 0;

    if (FAILED(StringCchLengthW(PdoName, 0xFFFF, &NameCch)))
        return NULL;

    NameCch += 1;
    Size = WUDF_PROCMGMT_FIXED_SIZE + NameCch * sizeof(WCHAR);
    if (Size > 0xFFFF)
        return NULL;

    Request = (PWDFPROCMGMT_IOCTL_SET_PROCESS_ID)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
    if (Request == NULL)
        return NULL;

    Result = StringCchCopyW(Request->LifetimeId, RTL_NUMBER_OF(Request->LifetimeId), LifetimeId);
    if (SUCCEEDED(Result))
        Result = StringCchCopyW(Request->IoEventPortName, RTL_NUMBER_OF(Request->IoEventPortName), IoEventPort);
    if (SUCCEEDED(Result))
        Result = StringCchCopyW(Request->IoCancelPortName, RTL_NUMBER_OF(Request->IoCancelPortName), IoCancelPort);
    if (SUCCEEDED(Result))
        Result = StringCchCopyW(Request->SystemEventPortName, RTL_NUMBER_OF(Request->SystemEventPortName), SystemEventPort);

    /* Companion hosts have no non state changing port */
    if (SUCCEEDED(Result) && ServiceType == WudfServiceTypeDriver)
    {
        Result = StringCchCopyW(Request->NonStateChangingEventPortName,
                                RTL_NUMBER_OF(Request->NonStateChangingEventPortName),
                                NonStateChangingPort);
    }

    if (SUCCEEDED(Result))
        Result = StringCchCopyW(Request->PdoName, NameCch, PdoName);

    if (FAILED(Result))
    {
        HeapFree(GetProcessHeap(), 0, Request);
        return NULL;
    }

    Request->Header.Message = WdfProcMgmt_Message_Reserved;
    Request->ProcessHandle = ProcessHandle;
    Request->ProcessTimeout = TimeoutSeconds;
    Request->DebugModeFlags = WudfReportedDebugMode(DebugFlags);
    Request->ServiceType = ServiceType;

    *Length = Size;
    return Request;
}

VOID
NTAPI
DmFreePolicyBuffer(
    _In_opt_ PVOID Buffer)
{
    if (Buffer != NULL)
        HeapFree(GetProcessHeap(), 0, Buffer);
}
