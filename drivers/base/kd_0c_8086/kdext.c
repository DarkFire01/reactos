/*
 * PROJECT:     ReactOS Intel PCH USB KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     KDNET extensibility entry points and device validation
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kd0c8086.h"

PKDNET_EXTENSIBILITY_IMPORTS KdNetExtensibilityImports;

/* Pool tag for the hibernation claim, reads "Kdne" in memory */
#define KD0C8086_HIBER_TAG              'enDK'

/* PoSetHiberRange flag that claims the pages holding an address */
#define KD0C8086_HIBER_FLAGS            0x10000

/* What a supported device looks like on PCI and in the DBG2 table */
#define KD0C8086_PCI_CLASS_SERIAL_BUS   0x0C
#define KD0C8086_INTEL_VENDOR_ID        0x8086
#define KD0C8086_DBG2_TYPE_NET          0x8003
#define KD0C8086_DBG2_SUBTYPE_INTEL     0x8086

/* Set once the device was found to be one of ours */
static BOOLEAN Kd0c8086DeviceChecked;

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
Kd0c8086SetHibernateRange(VOID)
{
    KdSetHiberRange(NULL, KD0C8086_HIBER_FLAGS, (PVOID)Kd0c8086SetHibernateRange, 0, KD0C8086_HIBER_TAG);
}

/**
 * @brief Checks that the debug device is an Intel USB device controller.
 *
 * A PCI device must be a serial bus controller from Intel, a DBG2 device must
 * be a network port of Intel's subtype.
 */
static
BOOLEAN
Kd0c8086IsSupportedDevice(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    switch (Device->NameSpace)
    {
        case KdNameSpacePCI:
            if (Device->BaseClass != KD0C8086_PCI_CLASS_SERIAL_BUS || Device->VendorID != KD0C8086_INTEL_VENDOR_ID)
            {
                KdNetErrorString = (PWCHAR)L"Not a supported Intel USB PCI device controller.";
                return FALSE;
            }

            Kd5143Trace(KD5143_MODULE ": PCI device, class %02x vendor %04x\n", Device->BaseClass, Device->VendorID);
            return TRUE;

        case KdNameSpaceACPI:
            if (Device->PortType != KD0C8086_DBG2_TYPE_NET || Device->PortSubtype != KD0C8086_DBG2_SUBTYPE_INTEL)
            {
                KdNetErrorString = (PWCHAR)L"Not a supported Intel USB DBG2 table device controller.";
                return FALSE;
            }

            Kd5143Trace(KD5143_MODULE ": DBG2 device, type %04x subtype %04x\n", Device->PortType, Device->PortSubtype);
            return TRUE;

        default:
            KdNetErrorString = (PWCHAR)L"Unknown device namespace for the Intel USB device controller.";
            return FALSE;
    }
}

/**
 * @brief Brings the USB device controller up and waits for the host to connect.
 *
 * The device is checked on the first call only.
 *
 * @param[in] KdNet
 * The data kdnet shares with the extension, the device descriptor among it.
 */
static
NTSTATUS
NTAPI
Kd0c8086InitializeController(
    _In_ PKDNET_SHARED_DATA KdNet)
{
    if (!Kd0c8086DeviceChecked)
    {
        if (!Kd0c8086IsSupportedDevice(KdNet->Device))
            return STATUS_NO_SUCH_DEVICE;

        Kd0c8086DeviceChecked = TRUE;
    }

    return Kd5143InitializeController(KdNet, FALSE);
}

/**
 * @brief Publishes the extension's routines and states how much memory it needs.
 *
 * @param[in] ImportTable
 * The routines kdnet offers, with the export table to fill in.
 *
 * @param[in] LoaderOptions
 * The boot options. VIRTETH or EEM pick the USB function, SYNOPSYS_ENDPOINT_DELAY
 * the wait between endpoint command polls.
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
    NTSTATUS Status;

    if (ImportTable == NULL || ImportTable->FunctionCount != KDNET_EXT_IMPORTS)
        return STATUS_INVALID_PARAMETER;

    KdNetExtensibilityImports = ImportTable;
    Exports = ImportTable->Exports;
    if (Exports == NULL || Exports->FunctionCount != KDNET_EXT_EXPORTS)
        return STATUS_INVALID_PARAMETER;

    Exports->KdInitializeController = Kd0c8086InitializeController;
    Exports->KdShutdownController = Kd5143ShutdownController;
    Exports->KdSetHibernateRange = Kd0c8086SetHibernateRange;
    Exports->KdGetRxPacket = Kd5143GetRxPacket;
    Exports->KdReleaseRxPacket = Kd5143ReleaseRxPacket;
    Exports->KdGetTxPacket = Kd5143GetTxPacket;
    Exports->KdSendTxPacket = Kd5143SendTxPacket;
    Exports->KdGetPacketAddress = Kd5143GetPacketAddress;
    Exports->KdGetPacketLength = Kd5143GetPacketLength;
    Exports->KdGetHardwareContextSize = Kd5143GetHardwareContextSize;
    Exports->DebugSerialOutputInit = Kd0c8086SerialOutputInit;
    Exports->DebugSerialOutputByte = Kd0c8086SerialOutputByte;

    /* Nothing is asked for until the class layer states its needs */
    Device->Memory.Length = 0;
    Device->Memory.Cached = TRUE;
    Device->Memory.Aligned = FALSE;

    Status = Kd5143UdcInitializeLibrary(LoaderOptions);
    if (NT_SUCCESS(Status))
        Status = Kd5143UsbFnInitializeLibrary(LoaderOptions, Device);

    if (!NT_SUCCESS(Status))
    {
        Device->Memory.Length = 0;
        Device->Memory.Cached = TRUE;
        Device->Memory.Aligned = FALSE;
    }

    return STATUS_SUCCESS;
}
