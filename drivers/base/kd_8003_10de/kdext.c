/*
 * PROJECT:     ReactOS MediaTek KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     KDNET extensibility entry points
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kd10de.h"

PKDNET_EXTENSIBILITY_IMPORTS KdNetExtensibilityImports;

/* Pool tag for the hibernation claim, reads "Kdne" in memory */
#define KD10DE_HIBER_TAG                'enDK'

/* PoSetHiberRange flag that claims the pages holding an address */
#define KD10DE_HIBER_FLAGS              0x10000

VOID
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(DriverObject);
    UNREFERENCED_PARAMETER(RegistryPath);
}

/**
 * @brief Keeps this module across hibernation, the way the Windows module claims itself.
 */
static
VOID
NTAPI
Kd10deSetHibernateRange(VOID)
{
    KdSetHiberRange(NULL, KD10DE_HIBER_FLAGS, (PVOID)Kd10deSetHibernateRange, 0, KD10DE_HIBER_TAG);
}

/**
 * @brief Brings the USB device controller up and waits for the host to connect.
 *
 * The packets always go through the cached bounce rings, whatever the OEM data says.
 *
 * @param[in] KdNet
 * The data kdnet shares with the extension, the device descriptor among it.
 */
static
NTSTATUS
NTAPI
Kd10deInitializeController(
    _In_ PKDNET_SHARED_DATA KdNet)
{
    struct _DEBUG_DEVICE_DESCRIPTOR *Device;
    USHORT PortType = 0;
    NTSTATUS Status;

    if (KdNet == NULL || KdNet->Device == NULL)
    {
        KdNetErrorString = (PWCHAR)L"Invalid Parameters.";
        return STATUS_INVALID_PARAMETER;
    }

    Device = KdNet->Device;
    if (Device->VendorID == KD5143_VENDOR_ABSENT)
    {
        Kd5143Trace(KD5143_MODULE ": no device behind the descriptor\n");
        return STATUS_NO_SUCH_DEVICE;
    }

    if (Device->OemData != NULL && Device->OemDataLength >= sizeof(PortType))
        Kd5143CopyMemory(&PortType, Device->OemData, sizeof(PortType));
    Kd5143Trace(KD5143_MODULE ": OEM port type %u\n", PortType);

    Status = Kd5143InitializeController(KdNet, TRUE);
    Kd5143Trace(KD5143_MODULE ": controller initialization 0x%lx\n", Status);
    return Status;
}

/**
 * @brief Publishes the extension's routines and states how much memory it needs.
 *
 * @param[in] ImportTable
 * The routines kdnet offers, with the export table to fill in.
 *
 * @param[in] LoaderOptions
 * The boot options, VIRTETH or EEM pick the USB function.
 *
 * @param[in,out] Device
 * The debug device; its memory requirements are set here.
 */
NTSTATUS
NTAPI
KdInitializeLibrary(
    _In_ PKDNET_EXTENSIBILITY_IMPORTS ImportTable,
    _In_opt_ PCHAR LoaderOptions,
    _Inout_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    PKDNET_EXTENSIBILITY_EXPORTS Exports;

    if (ImportTable == NULL || ImportTable->FunctionCount != KDNET_EXT_IMPORTS)
        return STATUS_INVALID_PARAMETER;

    KdNetExtensibilityImports = ImportTable;
    Exports = ImportTable->Exports;
    if (Exports == NULL || Exports->FunctionCount != KDNET_EXT_EXPORTS)
        return STATUS_INVALID_PARAMETER;

    Exports->KdInitializeController = Kd10deInitializeController;
    Exports->KdShutdownController = Kd5143ShutdownController;
    Exports->KdSetHibernateRange = Kd10deSetHibernateRange;
    Exports->KdGetRxPacket = Kd5143GetRxPacket;
    Exports->KdReleaseRxPacket = Kd5143ReleaseRxPacket;
    Exports->KdGetTxPacket = Kd5143GetTxPacket;
    Exports->KdSendTxPacket = Kd5143SendTxPacket;
    Exports->KdGetPacketAddress = Kd5143GetPacketAddress;
    Exports->KdGetPacketLength = Kd5143GetPacketLength;
    Exports->KdGetHardwareContextSize = Kd5143GetHardwareContextSize;
    Exports->DebugSerialOutputInit = Kd10deSerialOutputInit;
    Exports->DebugSerialOutputByte = Kd10deSerialOutputByte;

    /* Nothing is asked for until the class layer states its needs */
    Device->Memory.Length = 0;
    Device->Memory.Cached = TRUE;
    Device->Memory.Aligned = FALSE;

    if (!NT_SUCCESS(Kd5143UsbFnInitializeLibrary(LoaderOptions, Device)))
    {
        Device->Memory.Length = 0;
        Device->Memory.Cached = TRUE;
        Device->Memory.Aligned = FALSE;
    }

    Kd5143Trace(KD5143_MODULE ": memory 0x%lx, cached %u, aligned %u\n",
                Device->Memory.Length, Device->Memory.Cached, Device->Memory.Aligned);
    return STATUS_SUCCESS;
}
