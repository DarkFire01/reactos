/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Host process hand off between the driver manager and the reflector
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* Include ntstatus.h (user mode) or the kernel headers before this file */

#pragma once

#include "wudfmsgtypes.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Control code the driver manager sends to the reflector control device */
#define WUDF_PROCMGMT_SET_PROCESS_ID 0x80018400

/* Fixed part of the request; the PDO name follows it */
#define WUDF_PROCMGMT_FIXED_SIZE FIELD_OFFSET(WDFPROCMGMT_IOCTL_SET_PROCESS_ID, PdoName)

/* Debug mode bits, as the WUDF\DebugMode key and the reflector understand them */
#define WUDF_DEBUG_MODE_ENABLED 0x1
#define WUDF_DEBUG_MODE_NO_POOLING 0x2
#define WUDF_DEBUG_MODE_NO_TIMEOUTS 0x4

C_ASSERT(FIELD_OFFSET(WDFPROCMGMT_IOCTL_SET_PROCESS_ID, ProcessHandle) == 0x8);
C_ASSERT(FIELD_OFFSET(WDFPROCMGMT_IOCTL_SET_PROCESS_ID, IoEventPortName) == 0x18);
C_ASSERT(FIELD_OFFSET(WDFPROCMGMT_IOCTL_SET_PROCESS_ID, SystemEventPortName) == 0x218);
C_ASSERT(FIELD_OFFSET(WDFPROCMGMT_IOCTL_SET_PROCESS_ID, LifetimeId) == 0x418);
C_ASSERT(FIELD_OFFSET(WDFPROCMGMT_IOCTL_SET_PROCESS_ID, ServiceType) == 0x468);
C_ASSERT(WUDF_PROCMGMT_FIXED_SIZE == 0x46C);

/**
 * @brief Expands raw DebugModeFlags; the extra bits only count together with bit 0.
 */
FORCEINLINE
ULONG
WudfNormalizeDebugMode(
    _In_ ULONG Raw)
{
    ULONG Flags = Raw & WUDF_DEBUG_MODE_ENABLED;

    if ((Raw & 3) == 3)
        Flags |= WUDF_DEBUG_MODE_NO_POOLING;

    if ((Raw & 5) == 5)
        Flags |= WUDF_DEBUG_MODE_NO_TIMEOUTS;

    return Flags;
}

/**
 * @brief Debug flags as they travel in replies: nothing unless debug mode is on.
 */
FORCEINLINE
ULONG
WudfReportedDebugMode(
    _In_ ULONG Flags)
{
    if (!(Flags & WUDF_DEBUG_MODE_ENABLED))
        return 0;

    return (Flags & (WUDF_DEBUG_MODE_NO_POOLING | WUDF_DEBUG_MODE_NO_TIMEOUTS)) | WUDF_DEBUG_MODE_ENABLED;
}

/**
 * @brief TRUE when a terminated, non empty string fits in Cch characters.
 */
FORCEINLINE
BOOLEAN
WudfFieldHasString(
    _In_reads_(Cch) const WCHAR *Field,
    _In_ SIZE_T Cch)
{
    SIZE_T Index;

    for (Index = 0; Index < Cch; Index++)
    {
        if (Field[Index] == UNICODE_NULL)
            return (Index != 0);
    }

    return FALSE;
}

/**
 * @brief Validates a set process id request the way the reflector does before using it.
 */
FORCEINLINE
NTSTATUS
WudfCheckSetProcessId(
    _In_reads_bytes_(Length) const WDFPROCMGMT_IOCTL_SET_PROCESS_ID *Request,
    _In_ SIZE_T Length)
{
    SIZE_T NameCb;
    SIZE_T NameCch;
    SIZE_T Index;

    if (Length == 0)
        return STATUS_BUFFER_TOO_SMALL;

    if (Length <= WUDF_PROCMGMT_FIXED_SIZE)
        return STATUS_INVALID_PARAMETER;

    NameCb = Length - WUDF_PROCMGMT_FIXED_SIZE;
    if ((NameCb & 1) != 0 || NameCb > 0xFFFF)
        return STATUS_INVALID_PARAMETER;

    /* The PDO name ends exactly at the end of the buffer */
    NameCch = NameCb / sizeof(WCHAR);
    for (Index = 0; Index < NameCch; Index++)
    {
        if (Request->PdoName[Index] == UNICODE_NULL)
            break;
    }

    if (Index + 1 != NameCch)
        return STATUS_INVALID_PARAMETER;

    if (!WudfFieldHasString(Request->IoEventPortName, RTL_NUMBER_OF(Request->IoEventPortName)) ||
        !WudfFieldHasString(Request->IoCancelPortName, RTL_NUMBER_OF(Request->IoCancelPortName)) ||
        !WudfFieldHasString(Request->SystemEventPortName, RTL_NUMBER_OF(Request->SystemEventPortName)) ||
        !WudfFieldHasString(Request->LifetimeId, RTL_NUMBER_OF(Request->LifetimeId)))
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* Companion hosts have no non state changing port */
    if (Request->ServiceType == WudfServiceTypeDriver &&
        !WudfFieldHasString(Request->NonStateChangingEventPortName,
                            RTL_NUMBER_OF(Request->NonStateChangingEventPortName)))
    {
        return STATUS_INVALID_PARAMETER;
    }

    return STATUS_SUCCESS;
}

#ifdef __cplusplus
}
#endif
