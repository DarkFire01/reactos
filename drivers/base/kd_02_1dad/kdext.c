/*
 * PROJECT:     ReactOS Fungible KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     KDNET extensibility entry points
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdfun.h"

/* Have the whole image kept across hibernation, early in resume */
#define KDEXT_HIBER_FLAGS   0x10000
#define KDEXT_HIBER_TAG     'endK'

PKDNET_EXTENSIBILITY_IMPORTS KdNetExtensibilityImports;

VOID
NTAPI
KdFunSetHibernateRange(VOID)
{
    KdSetHiberRange(NULL, KDEXT_HIBER_FLAGS, (PVOID)KdFunSetHibernateRange, 0, KDEXT_HIBER_TAG);
}

ULONG
NTAPI
KdFunGetHardwareContextSize(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    UNREFERENCED_PARAMETER(Device);

    return FUN_CONTEXT_SIZE;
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

    Exports->KdInitializeController = KdFunInitializeController;
    Exports->KdShutdownController = KdFunShutdownController;
    Exports->KdSetHibernateRange = KdFunSetHibernateRange;
    Exports->KdGetRxPacket = KdFunGetRxPacket;
    Exports->KdReleaseRxPacket = KdFunReleaseRxPacket;
    Exports->KdGetTxPacket = KdFunGetTxPacket;
    Exports->KdSendTxPacket = KdFunSendTxPacket;
    Exports->KdGetPacketAddress = KdFunGetPacketAddress;
    Exports->KdGetPacketLength = KdFunGetPacketLength;
    Exports->KdGetHardwareContextSize = KdFunGetHardwareContextSize;

    Device->Memory.Length = FUN_CONTEXT_SIZE;

    /* Any network subclass will do */
    Device->SubClass = 0xFF;
    return STATUS_SUCCESS;
}
