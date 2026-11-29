/*
 * PROJECT:     ReactOS VirtIO KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     KDNET extensibility entry points
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdvirtio.h"

/* Have the whole image kept across hibernation, early in resume */
#define KDEXT_HIBER_FLAGS   0x10000
#define KDEXT_HIBER_TAG     'endK'

PKDNET_EXTENSIBILITY_IMPORTS KdNetExtensibilityImports;

VOID
NTAPI
KdVirtioSetHibernateRange(VOID)
{
    KdSetHiberRange(NULL, KDEXT_HIBER_FLAGS, (PVOID)KdVirtioSetHibernateRange, 0, KDEXT_HIBER_TAG);
}

ULONG
NTAPI
KdVirtioGetHardwareContextSize(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    UNREFERENCED_PARAMETER(Device);

    return VIO_CONTEXT_SIZE;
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

    Exports->KdInitializeController = VioInitializeController;
    Exports->KdShutdownController = VioShutdownController;
    Exports->KdSetHibernateRange = KdVirtioSetHibernateRange;
    Exports->KdGetRxPacket = VioGetRxPacket;
    Exports->KdReleaseRxPacket = VioReleaseRxPacket;
    Exports->KdGetTxPacket = VioGetTxPacket;
    Exports->KdSendTxPacket = VioSendTxPacket;
    Exports->KdGetPacketAddress = VioGetPacketAddress;
    Exports->KdGetPacketLength = VioGetPacketLength;
    Exports->KdGetHardwareContextSize = KdVirtioGetHardwareContextSize;

    Device->Memory.Length = VIO_CONTEXT_SIZE;

    /* Any network subclass will do */
    Device->SubClass = 0xFF;
    return STATUS_SUCCESS;
}
