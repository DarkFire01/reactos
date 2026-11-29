/*
 * PROJECT:     ReactOS Mellanox KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     KDNET extensibility entry points
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdmlx.h"

/* Have the whole image kept across hibernation, early in resume */
#define KDEXT_HIBER_FLAGS   0x10000
#define KDEXT_HIBER_TAG     'endK'

PKDNET_EXTENSIBILITY_IMPORTS KdNetExtensibilityImports;

VOID
NTAPI
KdMlxSetHibernateRange(VOID)
{
    KdSetHiberRange(NULL, KDEXT_HIBER_FLAGS, (PVOID)KdMlxSetHibernateRange, 0, KDEXT_HIBER_TAG);
}

ULONG
NTAPI
KdMlxGetHardwareContextSize(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    if (Mlx5IsSupported(Device))
        return MLX5_CONTEXT_SIZE;

    return MLX4_CONTEXT_SIZE;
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

    /* ConnectX-4 and later go through NODNIC, everything else is taken as ConnectX-3 */
    if (Mlx5IsSupported(Device))
    {
        Exports->KdInitializeController = Mlx5InitializeController;
        Exports->KdShutdownController = Mlx5ShutdownController;
        Exports->KdGetRxPacket = Mlx5GetRxPacket;
        Exports->KdReleaseRxPacket = Mlx5ReleaseRxPacket;
        Exports->KdGetTxPacket = Mlx5GetTxPacket;
        Exports->KdSendTxPacket = Mlx5SendTxPacket;
        Exports->KdGetPacketAddress = Mlx5GetPacketAddress;
        Exports->KdGetPacketLength = Mlx5GetPacketLength;
    }
    else
    {
        Exports->KdInitializeController = Mlx4InitializeController;
        Exports->KdShutdownController = Mlx4ShutdownController;
        Exports->KdGetRxPacket = Mlx4GetRxPacket;
        Exports->KdReleaseRxPacket = Mlx4ReleaseRxPacket;
        Exports->KdGetTxPacket = Mlx4GetTxPacket;
        Exports->KdSendTxPacket = Mlx4SendTxPacket;
        Exports->KdGetPacketAddress = Mlx4GetPacketAddress;
        Exports->KdGetPacketLength = Mlx4GetPacketLength;
    }

    Exports->KdSetHibernateRange = KdMlxSetHibernateRange;
    Exports->KdGetHardwareContextSize = KdMlxGetHardwareContextSize;

    Device->Memory.Length = KdMlxGetHardwareContextSize(Device);

    /* Any network subclass will do */
    Device->SubClass = 0xFF;
    return STATUS_SUCCESS;
}
