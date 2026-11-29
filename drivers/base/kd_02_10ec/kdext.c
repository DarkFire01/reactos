/*
 * PROJECT:     ReactOS Realtek KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     KDNET extensibility entry points
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdrtl.h"

/* Have the whole image kept across hibernation, early in resume */
#define KDEXT_HIBER_FLAGS   0x10000
#define KDEXT_HIBER_TAG     'endK'

PKDNET_EXTENSIBILITY_IMPORTS KdNetExtensibilityImports;

VOID
NTAPI
KdRtlSetHibernateRange(VOID)
{
    KdSetHiberRange(NULL, KDEXT_HIBER_FLAGS, (PVOID)KdRtlSetHibernateRange, 0, KDEXT_HIBER_TAG);
}

ULONG
NTAPI
KdRtlGetHardwareContextSize(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    UNREFERENCED_PARAMETER(Device);

    return RTL_CONTEXT_SIZE;
}

NTSTATUS
NTAPI
KdInitializeLibrary(
    _In_ PKDNET_EXTENSIBILITY_IMPORTS ImportTable,
    _In_opt_ PCHAR LoaderOptions,
    _Inout_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    PKDNET_EXTENSIBILITY_EXPORTS Exports;

    UNREFERENCED_PARAMETER(LoaderOptions);

    KdNetExtensibilityImports = ImportTable;
    if (ImportTable == NULL || ImportTable->FunctionCount != KDNET_EXT_IMPORTS)
        return STATUS_INVALID_PARAMETER;

    Exports = ImportTable->Exports;
    if (Exports == NULL || Exports->FunctionCount != KDNET_EXT_EXPORTS)
        return STATUS_INVALID_PARAMETER;

    Exports->KdInitializeController = RtlInitializeController;
    Exports->KdShutdownController = RtlShutdownController;
    Exports->KdSetHibernateRange = KdRtlSetHibernateRange;
    Exports->KdGetRxPacket = RtlGetRxPacket;
    Exports->KdReleaseRxPacket = RtlReleaseRxPacket;
    Exports->KdGetTxPacket = RtlGetTxPacket;
    Exports->KdSendTxPacket = RtlSendTxPacket;
    Exports->KdGetPacketAddress = RtlGetPacketAddress;
    Exports->KdGetPacketLength = RtlGetPacketLength;
    Exports->KdGetHardwareContextSize = KdRtlGetHardwareContextSize;

    Device->Memory.Length = RTL_CONTEXT_SIZE;
    return STATUS_SUCCESS;
}
