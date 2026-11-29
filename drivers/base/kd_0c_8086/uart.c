/*
 * PROJECT:     ReactOS Intel PCH USB KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     16550 UART on COM1 the extension can send its early debug output to
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kd0c8086.h"

/* The legacy COM1 port, whatever device the debugger runs on */
#define UART_COM1_PORT              0x3F8

/* 16550 registers in I/O space */
#define UART_THR                    0
#define UART_DLL                    0
#define UART_IER                    1
#define UART_DLM                    1
#define UART_FCR                    2
#define UART_LCR                    3
#define UART_MCR                    4
#define UART_LSR                    5
#define UART_MSR                    6

#define FCR_ENABLE                  0x01
#define LCR_8N1                     0x03
#define LCR_DLAB                    0x80
#define MCR_DTR_RTS                 0x03
#define LSR_THRE                    0x20
#define LSR_ABSENT                  0xFF

#define UART_BAUD_RATE              115200
#define UART_CLOCK_DIVIDEND         115200

static PUCHAR UartPort;

static
UCHAR
UartRead(
    _In_ ULONG Register)
{
    return READ_PORT_UCHAR(UartPort + Register);
}

static
VOID
UartWrite(
    _In_ ULONG Register,
    _In_ UCHAR Value)
{
    WRITE_PORT_UCHAR(UartPort + Register, Value);
}

/**
 * @brief Readies COM1 at 115200 baud, eight data bits, no parity, one stop bit.
 *
 * @param[in] Device
 * Unused, the output always goes to COM1.
 *
 * @param[out] Address
 * Unused, the port is in I/O space.
 */
NTSTATUS
NTAPI
Kd0c8086SerialOutputInit(
    _In_opt_ struct _DEBUG_DEVICE_DESCRIPTOR *Device,
    _Out_opt_ PPHYSICAL_ADDRESS Address)
{
    ULONG Divisor = UART_CLOCK_DIVIDEND / UART_BAUD_RATE;

    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Address);

    UartPort = (PUCHAR)(ULONG_PTR)UART_COM1_PORT;

    UartWrite(UART_IER, 0);
    UartWrite(UART_LCR, UartRead(UART_LCR) | LCR_DLAB);
    UartWrite(UART_DLM, (UCHAR)(Divisor >> 8));
    UartWrite(UART_DLL, (UCHAR)Divisor);
    UartWrite(UART_LCR, LCR_8N1);
    UartWrite(UART_FCR, FCR_ENABLE);
    UartWrite(UART_MCR, MCR_DTR_RTS);
    return STATUS_SUCCESS;
}

/**
 * @brief Sends one byte once the transmitter is empty.
 *
 * A port that reads all ones is taken to be absent and the byte is written anyway.
 */
VOID
NTAPI
Kd0c8086SerialOutputByte(
    _In_ UCHAR Byte)
{
    UCHAR Status;

    if (UartPort == NULL)
        return;

    for (;;)
    {
        Status = UartRead(UART_LSR);
        if (Status == LSR_ABSENT || (Status & LSR_THRE))
            break;

        UartRead(UART_MSR);
    }

    UartWrite(UART_THR, Byte);
}
