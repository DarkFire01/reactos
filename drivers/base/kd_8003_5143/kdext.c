/*
 * PROJECT:     ReactOS Qualcomm KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     KDNET extensibility entry points and controller selection
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kd5143.h"

PKDNET_EXTENSIBILITY_IMPORTS KdNetExtensibilityImports;

/* Pool tag for the hibernation claim, reads "Kdne" in memory */
#define KD5143_HIBER_TAG                'enDK'

/* PoSetHiberRange flag that claims the pages holding an address */
#define KD5143_HIBER_FLAGS              0x10000

/* Whether the controller in use wants the packets bounced through cached memory */
static BOOLEAN Kd5143Bounce;
static BOOLEAN Kd5143Selected;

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
Kd5143SetHibernateRange(VOID)
{
    KdSetHiberRange(NULL, KD5143_HIBER_FLAGS, (PVOID)Kd5143SetHibernateRange, 0, KD5143_HIBER_TAG);
}

/**
 * @brief Reads which controller family the DBG2 OEM data names.
 *
 * The first USHORT of the OEM data picks the family. Without OEM data the
 * device is taken for a ChipIdea controller.
 */
static
USHORT
Kd5143ControllerType(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    USHORT Type = 0;

    if (Device->OemData == NULL || Device->OemDataLength < sizeof(Type))
        return KD5143_CONTROLLER_CHIPIDEA;

    Kd5143CopyMemory(&Type, Device->OemData, sizeof(Type));
    return Type;
}

/**
 * @brief Brings the USB device controller up and waits for the host to connect.
 *
 * @param[in] KdNet
 * The data kdnet shares with the extension, the device descriptor among it.
 */
static
NTSTATUS
NTAPI
Kd5143KdInitializeController(
    _In_ PKDNET_SHARED_DATA KdNet)
{
    struct _DEBUG_DEVICE_DESCRIPTOR *Device;
    USHORT Type;

    if (KdNet == NULL || KdNet->Device == NULL)
    {
        KdNetErrorString = (PWCHAR)L"Invalid Parameters.";
        return STATUS_INVALID_PARAMETER;
    }

    Device = KdNet->Device;
    if (Device->VendorID == KD5143_VENDOR_ABSENT)
        return STATUS_NO_SUCH_DEVICE;

    if (!Kd5143Selected)
    {
        Type = Kd5143ControllerType(Device);
        switch (Type)
        {
            case KD5143_CONTROLLER_SYNOPSYS:
                Kd5143Bounce = FALSE;
                break;

            case KD5143_CONTROLLER_SYNOPSYS_BOUNCE:
                Kd5143Bounce = TRUE;
                break;

            default:
                /* The ChipIdea controllers of older SoCs are not driven by this module */
                Kd5143Trace("kd_8003_5143: controller type %u is not supported\n", Type);
                KdNetErrorString = (PWCHAR)L"Unsupported USB device controller.";
                return STATUS_NOT_SUPPORTED;
        }

        Kd5143Selected = TRUE;
    }

    return Kd5143InitializeController(KdNet, Kd5143Bounce);
}

/**
 * @brief Publishes the extension's routines and states how much memory it needs.
 *
 * @param[in] ImportTable
 * The routines kdnet offers, with the export table to fill in.
 *
 * @param[in] LoaderOptions
 * The boot options. VIRTETH or EEM pick the USB function, SYNOPSYS_ENDPOINT_DELAY
 * the wait between endpoint command polls, DWCSOC the SoC.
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

    Exports = ImportTable->Exports;
    if (Exports == NULL || Exports->FunctionCount != KDNET_EXT_EXPORTS)
        return STATUS_INVALID_PARAMETER;

    KdNetExtensibilityImports = ImportTable;

    Exports->KdInitializeController = Kd5143KdInitializeController;
    Exports->KdShutdownController = Kd5143ShutdownController;
    Exports->KdSetHibernateRange = Kd5143SetHibernateRange;
    Exports->KdGetRxPacket = Kd5143GetRxPacket;
    Exports->KdReleaseRxPacket = Kd5143ReleaseRxPacket;
    Exports->KdGetTxPacket = Kd5143GetTxPacket;
    Exports->KdSendTxPacket = Kd5143SendTxPacket;
    Exports->KdGetPacketAddress = Kd5143GetPacketAddress;
    Exports->KdGetPacketLength = Kd5143GetPacketLength;
    Exports->KdGetHardwareContextSize = Kd5143GetHardwareContextSize;

    Status = Kd5143UdcInitializeLibrary(LoaderOptions);
    if (!NT_SUCCESS(Status))
        return Status;

    /* The memory requirements are known before the HAL is asked for the device */
    return Kd5143UsbFnInitializeLibrary(LoaderOptions, Device);
}
