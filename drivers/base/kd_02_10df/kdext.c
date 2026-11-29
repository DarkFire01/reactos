/*
 * PROJECT:     ReactOS Emulex OneConnect KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     KDNET extensibility entry points
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdemulex.h"

/* Have the whole image kept across hibernation, early in resume */
#define KDEXT_HIBER_FLAGS   0x10000
#define KDEXT_HIBER_TAG     'endK'

PKDNET_EXTENSIBILITY_IMPORTS KdNetExtensibilityImports;

VOID
NTAPI
BeSetHibernateRange(VOID)
{
    KdSetHiberRange(NULL, KDEXT_HIBER_FLAGS, (PVOID)BeSetHibernateRange, 0, KDEXT_HIBER_TAG);
}

ULONG
NTAPI
BeGetHardwareContextSize(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    UNREFERENCED_PARAMETER(Device);

    return BE_CONTEXT_SIZE;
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

    Exports->KdInitializeController = BeInitializeController;
    Exports->KdShutdownController = BeShutdownController;
    Exports->KdSetHibernateRange = BeSetHibernateRange;
    Exports->KdGetRxPacket = BeGetRxPacket;
    Exports->KdReleaseRxPacket = BeReleaseRxPacket;
    Exports->KdGetTxPacket = BeGetTxPacket;
    Exports->KdSendTxPacket = BeSendTxPacket;
    Exports->KdGetPacketAddress = BeGetPacketAddress;
    Exports->KdGetPacketLength = BeGetPacketLength;
    Exports->KdGetHardwareContextSize = BeGetHardwareContextSize;

    if (Device == NULL)
        return STATUS_INVALID_PARAMETER;

    Device->Memory.Length = BE_CONTEXT_SIZE;
    return STATUS_SUCCESS;
}
