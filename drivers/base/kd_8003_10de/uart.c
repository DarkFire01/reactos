/*
 * PROJECT:     ReactOS MediaTek KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     16550 UART the extension can send its early debug output to
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kd10de.h"

/* 16550 registers, four bytes apart */
#define UART_STRIDE                 4
#define UART_RBR                    0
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
#define FCR_CLEAR_FIFOS             0x06
#define LCR_8N1                     0x03
#define LCR_DLAB                    0x80
#define MCR_DTR_RTS                 0x03
#define LSR_THRE                    0x20
#define LSR_ABSENT                  0xFF
#define MSR_CTS                     0x10
#define MSR_DSR                     0x20
#define MSR_RI                      0x40
#define MSR_DCD                     0x80
#define MSR_PEER_READY              (MSR_CTS | MSR_DSR | MSR_DCD)

#define UART_BAUD_RATE              115200
#define UART_CLOCK_DIVIDEND         115200

/* Port state: the firmware's rate is kept, RI was up at start, the peer drives the modem lines */
#define UART_RATE_PRESET            0x0001
#define UART_RI_AT_START            0x0002
#define UART_MODEM_CONTROL          0x0004

typedef struct _KD10DE_UART
{
    PUCHAR Base;
    ULONG BaudRate;
    USHORT Flags;
} KD10DE_UART;

static KD10DE_UART Uart;

static
UCHAR
UartRead(
    _In_ ULONG Register)
{
    return READ_REGISTER_UCHAR(Uart.Base + Register * UART_STRIDE);
}

static
VOID
UartWrite(
    _In_ ULONG Register,
    _In_ UCHAR Value)
{
    WRITE_REGISTER_UCHAR(Uart.Base + Register * UART_STRIDE, Value);
}

static
VOID
UartSetBaudRate(
    _In_ ULONG BaudRate)
{
    ULONG Divisor;

    if (Uart.Base == NULL || BaudRate == 0)
        return;

    Divisor = UART_CLOCK_DIVIDEND / BaudRate;
    UartWrite(UART_LCR, UartRead(UART_LCR) | LCR_DLAB);
    UartWrite(UART_DLM, (UCHAR)(Divisor >> 8));
    UartWrite(UART_DLL, (UCHAR)Divisor);
    UartWrite(UART_LCR, LCR_8N1);
    Uart.BaudRate = BaudRate;
}

/**
 * @brief Maps the UART at a physical address and readies it for output.
 *
 * @param[in] Device
 * Unused, the port comes from the address.
 *
 * @param[in] Address
 * Physical address of the UART registers.
 */
NTSTATUS
NTAPI
Kd10deSerialOutputInit(
    _In_opt_ struct _DEBUG_DEVICE_DESCRIPTOR *Device,
    _Out_opt_ PPHYSICAL_ADDRESS Address)
{
    UNREFERENCED_PARAMETER(Device);

    Kd5143ZeroMemory(&Uart, sizeof(Uart));
    if (Address == NULL)
        return STATUS_UNSUCCESSFUL;

    Uart.Base = KdMapPhysicalMemory64(*Address, 1, FALSE);
    if (Uart.Base == NULL)
        return STATUS_UNSUCCESSFUL;

    Uart.BaudRate = UART_BAUD_RATE;
    Uart.Flags = UART_RATE_PRESET;

    UartWrite(UART_LCR, UartRead(UART_LCR) & ~LCR_DLAB);
    UartWrite(UART_IER, 0);
    UartWrite(UART_FCR, FCR_CLEAR_FIFOS);
    if (!(Uart.Flags & UART_RATE_PRESET))
        UartSetBaudRate(Uart.BaudRate);
    UartWrite(UART_FCR, FCR_ENABLE);
    UartWrite(UART_MCR, MCR_DTR_RTS);

    if (UartRead(UART_MSR) & MSR_RI)
        Uart.Flags |= UART_RI_AT_START;

    return STATUS_SUCCESS;
}

/**
 * @brief Sends one byte, waiting for the transmitter.
 *
 * Once RI changed from its state at start the peer is taken to drive the modem
 * lines, and output waits for it to be ready.
 */
VOID
NTAPI
Kd10deSerialOutputByte(
    _In_ UCHAR Byte)
{
    UCHAR Status, Modem;
    BOOLEAN RiNow, RiAtStart;

    if (Uart.Base == NULL)
        return;

    if (Uart.Flags & UART_MODEM_CONTROL)
    {
        for (Modem = UartRead(UART_MSR); (Modem & MSR_PEER_READY) != MSR_PEER_READY; Modem = UartRead(UART_MSR))
        {
            if (Modem & MSR_DCD)
                continue;

            UartRead(UART_LSR);
            if (Uart.Flags & UART_RATE_PRESET)
                UartRead(UART_RBR);
        }
    }

    Status = UartRead(UART_LSR);
    if (Status == LSR_ABSENT)
        return;

    while (!(Status & LSR_THRE))
    {
        RiNow = (UartRead(UART_MSR) & MSR_RI) != 0;
        RiAtStart = (Uart.Flags & UART_RI_AT_START) != 0;
        if (RiNow != RiAtStart)
            Uart.Flags |= UART_MODEM_CONTROL;

        Status = UartRead(UART_LSR);
    }

    UartWrite(UART_THR, Byte);
}
