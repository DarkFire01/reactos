/*
 * PROJECT:     ReactOS 16550 UART KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     KDNET serial transport over a 16550 compatible UART
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <ntifs.h>
#include <arc/arc.h>
#include <kdnetshareddata.h>
#include <kdnetextensibility.h>

/* Register offsets from the port base */
#define UART_RBR_THR        0
#define UART_DLL            0
#define UART_IER            1
#define UART_DLM            1
#define UART_FCR            2
#define UART_LCR            3
#define UART_MCR            4
#define UART_LSR            5
#define UART_MSR            6

#define UART_FCR_ENABLE     0x01
#define UART_LCR_8N1        0x03
#define UART_LCR_DLAB       0x80
#define UART_MCR_DTR        0x01
#define UART_MCR_RTS        0x02
#define UART_MCR_AFE        0x20
#define UART_LSR_DR         0x01
#define UART_LSR_OE         0x02
#define UART_LSR_ERRORS     0x0E
#define UART_LSR_THRE       0x20
#define UART_LSR_TEMT       0x40
#define UART_MSR_CTS        0x10

/* A port that reads back all ones this many times in a row is treated as gone */
#define UART_MISSING_LIMIT  25
#define UART_CLOCK_DIVIDEND 115200
#define UART_DRAIN_TRIES    2000

/* Device control requests kdnet sends */
#define UART_QUERY_AUTOFLOW 1
#define UART_SET_AUTOFLOW   2
#define UART_SET_RTS        3

/* Marks the synthetic Hyper-V debug NIC, which has no UART behind it */
#define KDNET_VENDOR_HYPERV 0xFFFD

#define KDEXT_HIBER_FLAGS   0x10000
#define KDEXT_HIBER_TAG     'endK'

typedef struct _UART_CONTEXT
{
    PKDNET_SHARED_DATA KdNet;
    PUCHAR Port;
    BOOLEAN AutoFlow;
    BOOLEAN AutoFlowOn;
    BOOLEAN Rts;
    BOOLEAN Ready;
    ULONG BaudRate;
    ULONG LineErrors;
    ULONG CtsWaits;
    ULONG Reserved[2];
    ULONG Overruns;
} UART_CONTEXT, *PUART_CONTEXT;

PKDNET_EXTENSIBILITY_IMPORTS KdNetExtensibilityImports;

/* FUNCTIONS ******************************************************************/

static
UCHAR
UartRead(
    _In_ PUART_CONTEXT Uart,
    _In_ ULONG Register)
{
    return READ_PORT_UCHAR(Uart->Port + Register);
}

static
VOID
UartWrite(
    _In_ PUART_CONTEXT Uart,
    _In_ ULONG Register,
    _In_ UCHAR Value)
{
    WRITE_PORT_UCHAR(Uart->Port + Register, Value);
}

static
VOID
UartSetBaud(
    _In_ PUART_CONTEXT Uart,
    _In_ ULONG BaudRate)
{
    ULONG Divisor;
    UCHAR Lcr;

    UartWrite(Uart, UART_LCR, UART_LCR_8N1);
    if (BaudRate == 0)
        return;

    Divisor = UART_CLOCK_DIVIDEND / BaudRate;
    Lcr = UartRead(Uart, UART_LCR);

    UartWrite(Uart, UART_LCR, Lcr | UART_LCR_DLAB);
    UartWrite(Uart, UART_DLM, (UCHAR)(Divisor >> 8));
    UartWrite(Uart, UART_DLL, (UCHAR)Divisor);
    UartWrite(Uart, UART_LCR, Lcr);
}

/**
 * @brief Turns on 16750 style automatic RTS/CTS flow control.
 *
 * The enable bit is set either way and read back, a plain 16550 drops it.
 *
 * @return TRUE when the UART kept the bit.
 */
static
BOOLEAN
UartSetAutoFlow(
    _In_ PUART_CONTEXT Uart,
    _In_ BOOLEAN Enable)
{
    UCHAR Mcr;

    UartWrite(Uart, UART_MCR, UartRead(Uart, UART_MCR) | UART_MCR_AFE);
    Mcr = UartRead(Uart, UART_MCR);

    Uart->AutoFlowOn = (Mcr & UART_MCR_AFE) ? Enable : FALSE;
    return (Mcr & UART_MCR_AFE) != 0;
}

static
VOID
UartSetRts(
    _In_ PUART_CONTEXT Uart,
    _In_ BOOLEAN Assert)
{
    UCHAR Mcr = UartRead(Uart, UART_MCR);

    if (Assert)
        Mcr |= UART_MCR_RTS;
    else
        Mcr &= ~UART_MCR_RTS;

    UartWrite(Uart, UART_MCR, Mcr);
    Uart->Rts = Assert;
}

/**
 * @brief Reads the line status, noticing a port that went away.
 *
 * @param[in] Wanted
 * Status bits the caller waits for. When none of them is set the modem status
 * is read too, which clears its change bits.
 */
static
UCHAR
UartReadLineStatus(
    _In_ PUART_CONTEXT Uart,
    _In_ UCHAR Wanted)
{
    UCHAR Lsr = UartRead(Uart, UART_LSR);

    if (Lsr == 0xFF)
    {
        if (++Uart->LineErrors >= UART_MISSING_LIMIT)
        {
            Uart->Ready = FALSE;
            Uart->LineErrors = 0;
        }

        return 0xFF;
    }

    if (!(Lsr & Wanted))
        UartRead(Uart, UART_MSR);

    return Lsr;
}

static
NTSTATUS
NTAPI
UartInitializeController(
    _In_ PKDNET_SHARED_DATA KdNet)
{
    struct _DEBUG_DEVICE_DESCRIPTOR *Device = KdNet->Device;
    PUART_CONTEXT Uart;

    if (Device->VendorID == KDNET_VENDOR_HYPERV)
        return STATUS_NO_SUCH_DEVICE;

    Uart = KdNet->Hardware;
    Uart->KdNet = KdNet;

    if (!Device->BaseAddress[0].Valid ||
        Device->BaseAddress[0].Type != CmResourceTypePort ||
        Device->BaseAddress[0].TranslatedAddress == NULL)
    {
        return STATUS_UNSUCCESSFUL;
    }

    Uart->Ready = TRUE;
    Uart->BaudRate = KdNet->SerialBaudRate;
    Uart->Rts = TRUE;
    Uart->Port = Device->BaseAddress[0].TranslatedAddress;

    UartWrite(Uart, UART_IER, 0);
    UartSetBaud(Uart, Uart->BaudRate);
    UartWrite(Uart, UART_FCR, UART_FCR_ENABLE);
    UartWrite(Uart, UART_MCR, UART_MCR_DTR | UART_MCR_RTS);
    Uart->AutoFlow = UartSetAutoFlow(Uart, TRUE);

    return STATUS_SUCCESS;
}

static
VOID
NTAPI
UartShutdownController(
    _In_ PVOID Context)
{
    PUART_CONTEXT Uart = Context;
    ULONG Tries = 0;

    /* Let the transmitter drain, for two seconds at most */
    while (!(UartRead(Uart, UART_LSR) & UART_LSR_TEMT))
    {
        KeStallExecutionProcessor(1000);
        if (++Tries > UART_DRAIN_TRIES)
            break;
    }
}

static
NTSTATUS
NTAPI
UartReadSerialByte(
    _In_ PVOID Context,
    _Out_ PUCHAR Byte)
{
    PUART_CONTEXT Uart = Context;
    UCHAR Lsr;

    /* A port that came back is programmed again before use */
    if (!Uart->Ready)
    {
        if (UartReadLineStatus(Uart, UART_LSR_DR) == 0xFF)
            return STATUS_IO_TIMEOUT;

        UartSetBaud(Uart, Uart->BaudRate);
        Uart->Ready = TRUE;
    }

    Lsr = UartReadLineStatus(Uart, UART_LSR_DR);
    if (Lsr == 0xFF)
        return STATUS_IO_TIMEOUT;

    if (!(Lsr & UART_LSR_DR))
    {
        UartReadLineStatus(Uart, 0);
        return STATUS_IO_TIMEOUT;
    }

    if (Lsr & UART_LSR_ERRORS)
    {
        if (Lsr & UART_LSR_OE)
            Uart->Overruns++;
        else
            Uart->LineErrors++;
    }

    *Byte = UartRead(Uart, UART_RBR_THR);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
UartWriteSerialByte(
    _In_ PVOID Context,
    _In_ UCHAR Byte)
{
    PUART_CONTEXT Uart = Context;

    if (!Uart->Ready)
        return STATUS_UNSUCCESSFUL;

    if (!(UartRead(Uart, UART_MSR) & UART_MSR_CTS))
    {
        Uart->CtsWaits++;
        return STATUS_IO_TIMEOUT;
    }

    if (!(UartReadLineStatus(Uart, UART_LSR_THRE) & UART_LSR_THRE))
        return STATUS_IO_TIMEOUT;

    UartWrite(Uart, UART_RBR_THR, Byte);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
UartDeviceControl(
    _In_ PVOID Context,
    _In_ ULONG RequestCode,
    _In_reads_bytes_(InputBufferLength) PVOID InputBuffer,
    _In_ ULONG InputBufferLength,
    _Out_writes_bytes_(OutputBufferLength) PVOID OutputBuffer,
    _In_ ULONG OutputBufferLength)
{
    PUART_CONTEXT Uart = Context;

    switch (RequestCode)
    {
        case UART_QUERY_AUTOFLOW:
            if (OutputBufferLength == 0)
                return STATUS_BUFFER_TOO_SMALL;

            *(PBOOLEAN)OutputBuffer = Uart->AutoFlow;
            return STATUS_SUCCESS;

        case UART_SET_AUTOFLOW:
            if (InputBufferLength == 0)
                return STATUS_BUFFER_TOO_SMALL;

            if (!UartSetAutoFlow(Uart, *(PBOOLEAN)InputBuffer))
                return STATUS_INVALID_DEVICE_REQUEST;

            return STATUS_SUCCESS;

        case UART_SET_RTS:
            if (InputBufferLength == 0)
                return STATUS_BUFFER_TOO_SMALL;

            /* Windows reports this one as unsupported even though it is done */
            UartSetRts(Uart, *(PBOOLEAN)InputBuffer);
            return STATUS_INVALID_DEVICE_REQUEST;

        default:
            return STATUS_INVALID_DEVICE_REQUEST;
    }
}

static
ULONG
NTAPI
UartGetHardwareContextSize(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    UNREFERENCED_PARAMETER(Device);

    return sizeof(UART_CONTEXT);
}

static
VOID
NTAPI
UartSetHibernateRange(VOID)
{
    KdSetHiberRange(NULL, KDEXT_HIBER_FLAGS, (PVOID)UartSetHibernateRange, 0, KDEXT_HIBER_TAG);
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

    Exports->KdInitializeController = UartInitializeController;
    Exports->KdShutdownController = UartShutdownController;
    Exports->KdSetHibernateRange = UartSetHibernateRange;
    Exports->KdReadSerialByte = UartReadSerialByte;
    Exports->KdWriteSerialByte = UartWriteSerialByte;
    Exports->KdGetHardwareContextSize = UartGetHardwareContextSize;
    Exports->KdDeviceControl = UartDeviceControl;

    Device->Memory.Length = sizeof(UART_CONTEXT);
    return STATUS_SUCCESS;
}
