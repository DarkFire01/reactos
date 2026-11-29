/*
 * PROJECT:     ReactOS Amazon ENA KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     KDNET extensibility entry points and debug serial output
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdena.h"

/* Have the whole image kept across hibernation, early in resume */
#define KDEXT_HIBER_FLAGS   0x10000
#define KDEXT_HIBER_TAG     'endK'

/* Everything up to the error string slot, the hardware id is not used */
#define ENA_REQUIRED_IMPORTS    (KDNET_EXT_IMPORTS - 1)

PKDNET_EXTENSIBILITY_IMPORTS KdNetExtensibilityImports;
BOOLEAN EnaLogMarkers;

static PUCHAR EnaSerialBase;
static ULONG EnaSerialKind;

VOID
NTAPI
KdEnaSetHibernateRange(VOID)
{
    KdSetHiberRange(NULL, KDEXT_HIBER_FLAGS, (PVOID)KdEnaSetHibernateRange, 0, KDEXT_HIBER_TAG);
}

ULONG
NTAPI
KdEnaGetHardwareContextSize(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    UNREFERENCED_PARAMETER(Device);

    return ENA_CONTEXT_SIZE;
}

VOID
NTAPI
KdEnaShutdownController(
    _In_ PVOID Adapter)
{
    EnaNicShutdown(Adapter);
    ENA_LOG("Logger tear-down\r\n");
}

/**
 * @brief
 * Sets up the 16550 style port used for early debug output.
 *
 * @param[in,out] Address
 * Port or physical address, zero picks the default MMIO UART and is written back.
 */
NTSTATUS
NTAPI
KdEnaSerialOutputInit(
    _In_opt_ struct _DEBUG_DEVICE_DESCRIPTOR *Device,
    _Inout_opt_ PPHYSICAL_ADDRESS Address)
{
    UNREFERENCED_PARAMETER(Device);

    if (Address == NULL)
        return STATUS_UNSUCCESSFUL;

    if (Address->QuadPart == 0)
        Address->QuadPart = ENA_SERIAL_DEFAULT_BASE;

    if (Address->QuadPart >= ENA_SERIAL_PORT_LIMIT)
    {
        EnaSerialBase = KdMapPhysicalMemory64(*Address, 1, TRUE);
        EnaSerialKind = ENA_SERIAL_MMIO;
    }
    else
    {
        EnaSerialBase = (PUCHAR)(ULONG_PTR)Address->LowPart;
        EnaSerialKind = ENA_SERIAL_PORT;
    }

    return (EnaSerialBase != NULL) ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

VOID
NTAPI
KdEnaSerialOutputByte(
    _In_ UCHAR Byte)
{
    if (EnaSerialKind == ENA_SERIAL_NONE || EnaSerialBase == NULL)
        return;

    if (EnaSerialKind == ENA_SERIAL_PORT)
    {
        while (!(READ_PORT_UCHAR(EnaSerialBase + ENA_SERIAL_LSR) & ENA_SERIAL_LSR_THRE))
            KeStallExecutionProcessor(ENA_SERIAL_POLL_US);

        WRITE_PORT_UCHAR(EnaSerialBase, Byte);
    }
    else
    {
        while (!(READ_REGISTER_UCHAR(EnaSerialBase + ENA_SERIAL_LSR) & ENA_SERIAL_LSR_THRE))
            KeStallExecutionProcessor(ENA_SERIAL_POLL_US);

        WRITE_REGISTER_UCHAR(EnaSerialBase, Byte);
    }
}

NTSTATUS
NTAPI
KdInitializeLibrary(
    _In_ PKDNET_EXTENSIBILITY_IMPORTS ImportTable,
    _In_opt_ PCHAR LoaderOptions,
    _Inout_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    PKDNET_EXTENSIBILITY_EXPORTS Exports;

    KdNetExtensibilityImports = ImportTable;

    /* Frame every log line with marker bytes for a serial log splitter */
    if (LoaderOptions != NULL && strstr(LoaderOptions, "SERDBGLOG") != NULL)
        EnaLogMarkers = TRUE;

    if (ImportTable == NULL || ImportTable->FunctionCount < ENA_REQUIRED_IMPORTS)
        return STATUS_INVALID_PARAMETER;

    Exports = ImportTable->Exports;
    if (Exports == NULL || Exports->FunctionCount < KDNET_EXT_EXPORTS)
        return STATUS_INVALID_PARAMETER;

    Exports->KdInitializeController = EnaNicInitialize;
    Exports->KdShutdownController = KdEnaShutdownController;
    Exports->KdSetHibernateRange = KdEnaSetHibernateRange;
    Exports->KdGetRxPacket = EnaNicGetRx;
    Exports->KdReleaseRxPacket = EnaNicReleaseRx;
    Exports->KdGetTxPacket = EnaNicGetTx;
    Exports->KdSendTxPacket = EnaNicSendTx;
    Exports->KdGetPacketAddress = EnaNicPacketAddress;
    Exports->KdGetPacketLength = EnaNicPacketLength;
    Exports->KdGetHardwareContextSize = KdEnaGetHardwareContextSize;
    Exports->DebugSerialOutputInit = KdEnaSerialOutputInit;
    Exports->DebugSerialOutputByte = KdEnaSerialOutputByte;

    Device->Memory.Length = ENA_CONTEXT_SIZE;
    return STATUS_SUCCESS;
}
