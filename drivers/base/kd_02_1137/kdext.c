/*
 * PROJECT:     ReactOS Cisco VIC KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     KDNET extensibility entry points
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdvic.h"

/* Have the whole image kept across hibernation, early in resume */
#define KDEXT_HIBER_FLAGS   0x10000
#define KDEXT_HIBER_TAG     'endK'

PKDNET_EXTENSIBILITY_IMPORTS KdNetExtensibilityImports;

VOID
NTAPI
KdVicSetHibernateRange(VOID)
{
    KdSetHiberRange(NULL, KDEXT_HIBER_FLAGS, (PVOID)KdVicSetHibernateRange, 0, KDEXT_HIBER_TAG);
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

    Exports->KdInitializeController = VicStartController;
    Exports->KdShutdownController = VicStopController;
    Exports->KdSetHibernateRange = KdVicSetHibernateRange;
    Exports->KdGetRxPacket = VicGetRxPacket;
    Exports->KdReleaseRxPacket = VicReleaseRxPacket;
    Exports->KdGetTxPacket = VicGetTxPacket;
    Exports->KdSendTxPacket = VicSendTxPacket;
    Exports->KdGetPacketAddress = VicGetPacketAddress;
    Exports->KdGetPacketLength = VicGetPacketLength;
    Exports->KdGetHardwareContextSize = VicQueryContextSize;

    /* Sizing talks to the firmware, so the result depends on its ring setup */
    Device->Memory.Length = VicQueryContextSize(Device);
    return STATUS_SUCCESS;
}
