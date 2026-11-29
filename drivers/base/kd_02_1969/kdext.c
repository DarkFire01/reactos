/*
 * PROJECT:     ReactOS Qualcomm Atheros KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     KDNET extensibility entry points
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdatl.h"

/* Have the whole image kept across hibernation, early in resume */
#define KDEXT_HIBER_FLAGS   0x10000
#define KDEXT_HIBER_TAG     'endK'

PKDNET_EXTENSIBILITY_IMPORTS KdNetExtensibilityImports;

VOID
NTAPI
KdAtlSetHibernateRange(VOID)
{
    KdSetHiberRange(NULL, KDEXT_HIBER_FLAGS, (PVOID)KdAtlSetHibernateRange, 0, KDEXT_HIBER_TAG);
}

ULONG
NTAPI
KdAtlGetHardwareContextSize(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    UNREFERENCED_PARAMETER(Device);

    return ATL_CONTEXT_SIZE;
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

    Exports->KdInitializeController = AtlInitializeController;
    Exports->KdShutdownController = AtlShutdownController;
    Exports->KdSetHibernateRange = KdAtlSetHibernateRange;
    Exports->KdGetRxPacket = AtlGetRxPacket;
    Exports->KdReleaseRxPacket = AtlReleaseRxPacket;
    Exports->KdGetTxPacket = AtlGetTxPacket;
    Exports->KdSendTxPacket = AtlSendTxPacket;
    Exports->KdGetPacketAddress = AtlGetPacketAddress;
    Exports->KdGetPacketLength = AtlGetPacketLength;
    Exports->KdGetHardwareContextSize = KdAtlGetHardwareContextSize;

    Device->Memory.Length = ATL_CONTEXT_SIZE;
    return STATUS_SUCCESS;
}
