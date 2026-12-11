/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     How PnP and power requests travel between the reflector and the host
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* Include wdm.h (kernel mode) or wdmdefs.h and wchar.h (user mode) before this file */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Route bits for one PnP or power minor code */
#define WUDF_ROUTE_TO_HOST              0x0001
#define WUDF_ROUTE_HOST_CANNOT_FAIL     0x0002
#define WUDF_ROUTE_SYNCHRONOUS          0x0004
#define WUDF_ROUTE_HOST_MUST_PROCESS    0x0008
#define WUDF_ROUTE_FORWARD_ON_SUCCESS   0x0010
#define WUDF_ROUTE_IGNORE_FAILURE       0x0020
#define WUDF_ROUTE_IGNORE_HOST_PROBLEM  0x0040
#define WUDF_ROUTE_STATE_CHANGING       0x0080

/* Highest minor code each table covers */
#define WUDF_ROUTE_PNP_LAST     IRP_MN_SURPRISE_REMOVAL
#define WUDF_ROUTE_POWER_LAST   IRP_MN_QUERY_POWER

/**
 * @brief Route bits of a PnP or power request; unknown codes stay in the kernel.
 */
FORCEINLINE
ULONG
WudfPnpRoute(
    _In_ UCHAR MajorFunction,
    _In_ UCHAR MinorFunction)
{
    const ULONG Host = WUDF_ROUTE_TO_HOST;
    const ULONG Kernel = WUDF_ROUTE_IGNORE_FAILURE;

    if (MajorFunction == IRP_MJ_POWER)
    {
        switch (MinorFunction)
        {
            case IRP_MN_WAIT_WAKE:
            case IRP_MN_QUERY_POWER:
                return Host;

            case IRP_MN_POWER_SEQUENCE:
                return Kernel;

            case IRP_MN_SET_POWER:
                return Host | WUDF_ROUTE_HOST_CANNOT_FAIL | WUDF_ROUTE_STATE_CHANGING;

            default:
                return Kernel;
        }
    }

    if (MajorFunction != IRP_MJ_PNP || MinorFunction > WUDF_ROUTE_PNP_LAST)
        return Kernel;

    switch (MinorFunction)
    {
        case IRP_MN_START_DEVICE:
        case IRP_MN_QUERY_STOP_DEVICE:
            return Host | WUDF_ROUTE_HOST_MUST_PROCESS | WUDF_ROUTE_FORWARD_ON_SUCCESS | WUDF_ROUTE_STATE_CHANGING;

        case IRP_MN_QUERY_REMOVE_DEVICE:
            return Host | WUDF_ROUTE_HOST_MUST_PROCESS | WUDF_ROUTE_FORWARD_ON_SUCCESS |
                   WUDF_ROUTE_IGNORE_HOST_PROBLEM | WUDF_ROUTE_STATE_CHANGING;

        case IRP_MN_REMOVE_DEVICE:
            return Host | WUDF_ROUTE_HOST_CANNOT_FAIL | WUDF_ROUTE_SYNCHRONOUS |
                   WUDF_ROUTE_HOST_MUST_PROCESS | WUDF_ROUTE_STATE_CHANGING;

        case IRP_MN_CANCEL_REMOVE_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_SURPRISE_REMOVAL:
            return Host | WUDF_ROUTE_HOST_CANNOT_FAIL | WUDF_ROUTE_HOST_MUST_PROCESS | WUDF_ROUTE_STATE_CHANGING;

        case IRP_MN_STOP_DEVICE:
            return Host | WUDF_ROUTE_HOST_MUST_PROCESS | WUDF_ROUTE_STATE_CHANGING;

        case IRP_MN_EJECT:
        case IRP_MN_QUERY_PNP_DEVICE_STATE:
            return Host | WUDF_ROUTE_STATE_CHANGING;

        /* Bus questions the host has no say in */
        case IRP_MN_QUERY_DEVICE_RELATIONS:
        case IRP_MN_QUERY_INTERFACE:
        case IRP_MN_QUERY_RESOURCES:
        case IRP_MN_QUERY_RESOURCE_REQUIREMENTS:
        case IRP_MN_QUERY_DEVICE_TEXT:
        case IRP_MN_QUERY_ID:
            return Kernel;

        case IRP_MN_FILTER_RESOURCE_REQUIREMENTS:
            return 0;

        default:
            return Host;
    }
}

/**
 * @brief How a host with no driver answers a reflected request.
 * @param ForceSuccess Receives TRUE when the function driver owns the request and succeeds it.
 * @return TRUE when the host wants the request back once the lower stack completed it.
 */
FORCEINLINE
BOOLEAN
WudfHostDefaultHandling(
    _In_ UCHAR MajorFunction,
    _In_ UCHAR MinorFunction,
    _Out_ PBOOLEAN ForceSuccess)
{
    *ForceSuccess = FALSE;

    if (MajorFunction == IRP_MJ_POWER)
    {
        *ForceSuccess = (MinorFunction == IRP_MN_SET_POWER || MinorFunction == IRP_MN_QUERY_POWER);
        return FALSE;
    }

    if (MajorFunction != IRP_MJ_PNP)
        return FALSE;

    switch (MinorFunction)
    {
        case IRP_MN_START_DEVICE:
            *ForceSuccess = TRUE;
            return TRUE;

        case IRP_MN_QUERY_CAPABILITIES:
            return TRUE;

        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_REMOVE_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
        case IRP_MN_STOP_DEVICE:
        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_SURPRISE_REMOVAL:
            *ForceSuccess = TRUE;
            return FALSE;

        default:
            return FALSE;
    }
}

/* One module record the host writes back into the ADD_DEVICE view */
typedef struct _WUDF_MODULE_RECORD
{
    ULONG RecordCb;
    ULONG MinorVersion;
    ULONG PdbAge;
    GUID PdbSignature;
    WCHAR ImageName[1];
} WUDF_MODULE_RECORD, *PWUDF_MODULE_RECORD;

#define WUDF_MODULE_RECORD_HEADER FIELD_OFFSET(WUDF_MODULE_RECORD, ImageName)

C_ASSERT(WUDF_MODULE_RECORD_HEADER == 0x1C);

/**
 * @brief Bytes a module record takes for an image name of NameCch characters, NUL excluded.
 */
FORCEINLINE
ULONG
WudfModuleRecordSize(
    _In_ ULONG NameCch)
{
    return WUDF_MODULE_RECORD_HEADER + (NameCch + 1) * sizeof(WCHAR);
}

/**
 * @brief File name part of an image path; ByteCount includes the NUL when the path has a directory.
 */
FORCEINLINE
PCWSTR
WudfImageFileName(
    _In_reads_(PathCch) PCWSTR Path,
    _In_ ULONG PathCch,
    _Out_ PULONG ByteCount)
{
    PCWSTR Name = Path;
    ULONG Index;
    ULONG Cb = 0;

    for (Index = 0; Index < PathCch && Path[Index] != UNICODE_NULL; Index++)
    {
        if (Path[Index] == L'\\')
        {
            Name = &Path[Index + 1];
            Cb = sizeof(WCHAR);
        }
        else
        {
            Cb += sizeof(WCHAR);
        }
    }

    *ByteCount = Cb;
    return Name;
}

#ifndef _WDMDDK_

/**
 * @brief Adds the ADD_DEVICE record of a module unless its file name is already listed.
 * @param Consumed Bytes of Buffer that hold records; grows by the new record.
 * @return FALSE when the record does not fit, which ends the list.
 */
FORCEINLINE
BOOLEAN
WudfAppendModuleRecord(
    _Inout_updates_bytes_(BufferCb) PUCHAR Buffer,
    _In_ SIZE_T BufferCb,
    _Inout_ PSIZE_T Consumed,
    _In_ PCWSTR ImagePath,
    _In_ ULONG MinorVersion)
{
    PWUDF_MODULE_RECORD Record;
    PCWSTR Name;
    SIZE_T Offset;
    SIZE_T NameCch;
    SIZE_T RecordCb;

    /* A path without a directory has no file name to report */
    Name = wcsrchr(ImagePath, L'\\');
    if (Name == NULL || Name[1] == UNICODE_NULL)
        return TRUE;

    Name += 1;

    for (Offset = 0; Offset < *Consumed; Offset += Record->RecordCb)
    {
        Record = (PWUDF_MODULE_RECORD)(Buffer + Offset);
        if (_wcsicmp(Record->ImageName, Name) == 0)
            return TRUE;
    }

    NameCch = wcslen(Name) + 1;
    RecordCb = WUDF_MODULE_RECORD_HEADER + NameCch * sizeof(WCHAR);
    if (*Consumed + RecordCb > BufferCb)
        return FALSE;

    Record = (PWUDF_MODULE_RECORD)(Buffer + *Consumed);
    Record->RecordCb = (ULONG)RecordCb;
    Record->MinorVersion = MinorVersion;
    Record->PdbAge = 0;
    RtlZeroMemory(&Record->PdbSignature, sizeof(Record->PdbSignature));
    RtlCopyMemory(Record->ImageName, Name, NameCch * sizeof(WCHAR));

    *Consumed += RecordCb;
    return TRUE;
}

#endif /* !_WDMDDK_ */

#ifdef __cplusplus
}
#endif
