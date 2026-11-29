/*
 * PROJECT:     ReactOS Microsoft Azure Network Adapter KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     KDNET extensibility entry points
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdmana.h"

/* Have the whole image kept across hibernation, early in resume */
#define KDEXT_HIBER_FLAGS   0x10000
#define KDEXT_HIBER_TAG     'endK'

PKDNET_EXTENSIBILITY_IMPORTS KdNetExtensibilityImports;

VOID
NTAPI
KdManaSetHibernateRange(VOID)
{
    KdSetHiberRange(NULL, KDEXT_HIBER_FLAGS, (PVOID)KdManaSetHibernateRange, 0, KDEXT_HIBER_TAG);
}

ULONG
NTAPI
KdManaGetHardwareContextSize(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    if (!ManaIsSupported(Device))
        return 0;

    return MANA_CONTEXT_SIZE;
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

    Exports->KdInitializeController = ManaInitializeController;
    Exports->KdShutdownController = ManaShutdownController;
    Exports->KdSetHibernateRange = KdManaSetHibernateRange;
    Exports->KdGetRxPacket = ManaGetRxPacket;
    Exports->KdReleaseRxPacket = ManaReleaseRxPacket;
    Exports->KdGetTxPacket = ManaGetTxPacket;
    Exports->KdSendTxPacket = ManaSendTxPacket;
    Exports->KdGetPacketAddress = ManaGetPacketAddress;
    Exports->KdGetPacketLength = ManaGetPacketLength;
    Exports->KdGetHardwareContextSize = KdManaGetHardwareContextSize;

    Device->Memory.Length = KdManaGetHardwareContextSize(Device);

    /* Any network subclass will do */
    Device->SubClass = 0xFF;
    return STATUS_SUCCESS;
}
