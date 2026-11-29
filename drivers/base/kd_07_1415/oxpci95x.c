/*
 * PROJECT:     ReactOS Oxford Semiconductor KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     KDNET serial transport over an OXPCIe952 UART
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <ntifs.h>
#include <arc/arc.h>
#include <kdnetshareddata.h>
#include <kdnetextensibility.h>

#define OXSEMI_VENDOR_ID        0x1415
#define OXSEMI_DEVICE_952       0x950A

/* 16550 register offsets from the port base */
#define UART_RBR_THR            0
#define UART_DLL                0
#define UART_IER                1
#define UART_DLM                1
#define UART_ASR                1
#define UART_FCR                2
#define UART_EFR                2
#define UART_LCR                3
#define UART_MCR                4
#define UART_LSR                5
#define UART_ICR                5
#define UART_MSR                6
#define UART_SPR                7

#define UART_FCR_ENABLE         0x01
#define UART_LCR_8N1            0x03
#define UART_LCR_DLAB           0x80
#define UART_LCR_650_ACCESS     0xBF
#define UART_MCR_DTR            0x01
#define UART_MCR_RTS            0x02
#define UART_MCR_PRESCALE       0x80
#define UART_LSR_DR             0x01
#define UART_LSR_OE             0x02
#define UART_LSR_ERRORS         0x0E
#define UART_LSR_THRE           0x20
#define UART_LSR_TEMT           0x40
#define UART_MSR_CTS            0x10
#define UART_ASR_FIFO_128       0x40

#define EFR_ENHANCED            0x10
#define EFR_AUTO_RTS_CTS        0xC0

/* 950 indexed control registers reached through SPR and ICR */
#define OX_ACR                  0
#define OX_CPR                  1
#define OX_TCR                  2
#define OX_RTL                  6
#define OX_TTL                  7

#define ACR_950_TRIGGERS        0x20
#define ACR_ICR_READ            0x40
#define ACR_950_ACCESS          0x80

#define OX_RX_TRIGGER           0x20
#define OX_TX_TRIGGER           0x60

#define UART_MISSING_LIMIT      25
#define UART_CLOCK_DIVIDEND     115200
#define UART_DRAIN_TRIES        2000

#define OX_QUERY_AUTOFLOW       1
#define OX_SET_AUTOFLOW         2

#define KDEXT_HIBER_FLAGS       0x10000
#define KDEXT_HIBER_TAG         'endK'

typedef struct _OX_CONTEXT
{
    PKDNET_SHARED_DATA KdNet;
    PUCHAR Port;
    BOOLEAN Ready;
    BOOLEAN Mapped650;
    BOOLEAN Mapped950;
    UCHAR Acr;
    ULONG BaudRate;
    ULONG LineErrors;
    ULONG CtsWaits;
    ULONG Overruns;
    ULONG FifoSize;
    ULONG RxTrigger;
    ULONG TxTrigger;
} OX_CONTEXT, *POX_CONTEXT;

PKDNET_EXTENSIBILITY_IMPORTS KdNetExtensibilityImports;

/* FUNCTIONS ******************************************************************/

static
UCHAR
OxRead(
    _In_ POX_CONTEXT Ox,
    _In_ ULONG Register)
{
    return READ_PORT_UCHAR(Ox->Port + Register);
}

static
VOID
OxWrite(
    _In_ POX_CONTEXT Ox,
    _In_ ULONG Register,
    _In_ UCHAR Value)
{
    WRITE_PORT_UCHAR(Ox->Port + Register, Value);
}

static
VOID
OxWriteIndexed(
    _In_ POX_CONTEXT Ox,
    _In_ UCHAR Index,
    _In_ UCHAR Value)
{
    OxWrite(Ox, UART_SPR, Index);
    OxWrite(Ox, UART_ICR, Value);
}

static
UCHAR
OxReadIndexed(
    _In_ POX_CONTEXT Ox,
    _In_ UCHAR Index)
{
    UCHAR Value;

    OxWrite(Ox, UART_SPR, OX_ACR);
    OxWrite(Ox, UART_ICR, Ox->Acr | ACR_ICR_READ);
    OxWrite(Ox, UART_SPR, Index);
    Value = OxRead(Ox, UART_ICR);
    OxWrite(Ox, UART_SPR, OX_ACR);
    OxWrite(Ox, UART_ICR, Ox->Acr);

    return Value;
}

static
VOID
OxEnter650Mode(
    _In_ POX_CONTEXT Ox)
{
    if (Ox->Mapped650)
        return;

    OxWrite(Ox, UART_LCR, UART_LCR_650_ACCESS);
    Ox->Mapped650 = TRUE;
}

static
VOID
OxLeave650Mode(
    _In_ POX_CONTEXT Ox)
{
    OxWrite(Ox, UART_LCR, OxRead(Ox, UART_LCR) & ~UART_LCR_DLAB);
    Ox->Mapped650 = FALSE;
}

static
VOID
OxEnter950Mode(
    _In_ POX_CONTEXT Ox)
{
    if (Ox->Mapped950)
        return;

    Ox->Acr |= ACR_950_ACCESS;
    OxWriteIndexed(Ox, OX_ACR, Ox->Acr);
    Ox->Mapped950 = TRUE;
}

static
BOOLEAN
OxIsSupportedDevice(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    return Device->NameSpace == KdNameSpacePCI &&
           Device->VendorID == OXSEMI_VENDOR_ID &&
           Device->DeviceID == OXSEMI_DEVICE_952;
}

static
VOID
OxSetBaud(
    _In_ POX_CONTEXT Ox,
    _In_ ULONG BaudRate)
{
    UCHAR Prescaler = 0, Fraction = 0;
    ULONG Divisor;
    UCHAR Lcr;

    OxWrite(Ox, UART_LCR, UART_LCR_8N1);

    /* The 952 runs its UART clock through a divide by ten prescaler */
    if (Ox->KdNet->Device->VendorID == OXSEMI_VENDOR_ID &&
        Ox->KdNet->Device->DeviceID == OXSEMI_DEVICE_952)
    {
        Prescaler = 10;
        Fraction = 0;
    }

    OxWriteIndexed(Ox, OX_CPR, (UCHAR)((Prescaler << 3) | Fraction));
    OxWriteIndexed(Ox, OX_TCR, 0);

    if (BaudRate == 0)
        return;

    Divisor = UART_CLOCK_DIVIDEND / BaudRate;
    Lcr = OxRead(Ox, UART_LCR);

    OxWrite(Ox, UART_LCR, Lcr | UART_LCR_DLAB);
    OxWrite(Ox, UART_DLM, (UCHAR)(Divisor >> 8));
    OxWrite(Ox, UART_DLL, (UCHAR)Divisor);
    OxWrite(Ox, UART_LCR, Lcr);
}

static
UCHAR
OxReadLineStatus(
    _In_ POX_CONTEXT Ox,
    _In_ UCHAR Wanted)
{
    UCHAR Lsr = OxRead(Ox, UART_LSR);

    if (Lsr == 0xFF)
    {
        if (++Ox->LineErrors >= UART_MISSING_LIMIT)
        {
            Ox->Ready = FALSE;
            Ox->LineErrors = 0;
        }

        return 0xFF;
    }

    if (!(Lsr & Wanted))
        OxRead(Ox, UART_MSR);

    return Lsr;
}

static
NTSTATUS
NTAPI
OxInitializeController(
    _In_ PKDNET_SHARED_DATA KdNet)
{
    struct _DEBUG_DEVICE_DESCRIPTOR *Device = KdNet->Device;
    POX_CONTEXT Ox = KdNet->Hardware;
    UCHAR Efr;

    Ox->KdNet = KdNet;
    Ox->Mapped650 = FALSE;
    Ox->Mapped950 = FALSE;

    if (!OxIsSupportedDevice(Device))
        return STATUS_NO_SUCH_DEVICE;

    if (!Device->BaseAddress[0].Valid ||
        Device->BaseAddress[0].Type != CmResourceTypePort ||
        Device->BaseAddress[0].TranslatedAddress == NULL)
    {
        return STATUS_UNSUCCESSFUL;
    }

    Ox->BaudRate = KdNet->SerialBaudRate;
    Ox->Ready = TRUE;
    Ox->Acr = 0;
    Ox->Port = Device->BaseAddress[0].TranslatedAddress;

    OxWrite(Ox, UART_IER, 0);
    OxWrite(Ox, UART_FCR, UART_FCR_ENABLE);
    OxWrite(Ox, UART_MCR, UART_MCR_DTR | UART_MCR_RTS);

    /* Enhanced mode first, then automatic RTS/CTS on top of it */
    OxEnter650Mode(Ox);
    Efr = OxRead(Ox, UART_EFR);
    OxWrite(Ox, UART_EFR, Efr | EFR_ENHANCED);
    OxWrite(Ox, UART_EFR, Efr | EFR_ENHANCED | EFR_AUTO_RTS_CTS);
    OxLeave650Mode(Ox);

    Ox->Acr = ACR_950_TRIGGERS;
    OxWriteIndexed(Ox, OX_ACR, ACR_950_TRIGGERS);

    OxEnter950Mode(Ox);
    Ox->FifoSize = (OxRead(Ox, UART_ASR) & UART_ASR_FIFO_128) ? 128 : 16;

    Ox->Acr &= ~ACR_950_ACCESS;
    OxWriteIndexed(Ox, OX_ACR, Ox->Acr);
    Ox->Mapped950 = FALSE;

    OxWriteIndexed(Ox, OX_RTL, OX_RX_TRIGGER);
    OxWriteIndexed(Ox, OX_TTL, OX_TX_TRIGGER);
    Ox->RxTrigger = OxReadIndexed(Ox, OX_RTL) & 0x7F;
    Ox->TxTrigger = OxReadIndexed(Ox, OX_TTL) & 0x7F;

    OxWrite(Ox, UART_MCR, OxRead(Ox, UART_MCR) | UART_MCR_PRESCALE);
    OxSetBaud(Ox, Ox->BaudRate);

    return STATUS_SUCCESS;
}

static
VOID
NTAPI
OxShutdownController(
    _In_ PVOID Context)
{
    POX_CONTEXT Ox = Context;
    ULONG Tries = 0;

    while (!(OxRead(Ox, UART_LSR) & UART_LSR_TEMT))
    {
        KeStallExecutionProcessor(1000);
        if (++Tries > UART_DRAIN_TRIES)
            break;
    }
}

static
NTSTATUS
NTAPI
OxReadSerialByte(
    _In_ PVOID Context,
    _Out_ PUCHAR Byte)
{
    POX_CONTEXT Ox = Context;
    UCHAR Lsr;

    if (!Ox->Ready)
    {
        if (OxReadLineStatus(Ox, UART_LSR_DR) == 0xFF)
            return STATUS_IO_TIMEOUT;

        OxSetBaud(Ox, Ox->BaudRate);
        Ox->Ready = TRUE;
    }

    Lsr = OxReadLineStatus(Ox, UART_LSR_DR);
    if (Lsr == 0xFF)
        return STATUS_IO_TIMEOUT;

    if (!(Lsr & UART_LSR_DR))
    {
        OxReadLineStatus(Ox, 0);
        return STATUS_IO_TIMEOUT;
    }

    if (Lsr & UART_LSR_ERRORS)
    {
        if (Lsr & UART_LSR_OE)
            Ox->Overruns++;
        else
            Ox->LineErrors++;
    }

    *Byte = OxRead(Ox, UART_RBR_THR);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
OxWriteSerialByte(
    _In_ PVOID Context,
    _In_ UCHAR Byte)
{
    POX_CONTEXT Ox = Context;

    if (!Ox->Ready)
        return STATUS_UNSUCCESSFUL;

    if (!(OxRead(Ox, UART_MSR) & UART_MSR_CTS))
    {
        Ox->CtsWaits++;
        return STATUS_IO_TIMEOUT;
    }

    if (!(OxReadLineStatus(Ox, UART_LSR_THRE) & UART_LSR_THRE))
        return STATUS_IO_TIMEOUT;

    OxWrite(Ox, UART_RBR_THR, Byte);
    return STATUS_SUCCESS;
}

/**
 * @brief Answers kdnet's flow control requests.
 *
 * Automatic RTS/CTS is always on, so it is reported and can only be kept on.
 */
static
NTSTATUS
NTAPI
OxDeviceControl(
    _In_ PVOID Context,
    _In_ ULONG RequestCode,
    _In_reads_bytes_(InputBufferLength) PVOID InputBuffer,
    _In_ ULONG InputBufferLength,
    _Out_writes_bytes_(OutputBufferLength) PVOID OutputBuffer,
    _In_ ULONG OutputBufferLength)
{
    UNREFERENCED_PARAMETER(Context);

    if (RequestCode == OX_QUERY_AUTOFLOW)
    {
        if (OutputBufferLength == 0)
            return STATUS_BUFFER_TOO_SMALL;

        *(PBOOLEAN)OutputBuffer = TRUE;
        return STATUS_SUCCESS;
    }

    if (RequestCode != OX_SET_AUTOFLOW)
        return STATUS_INVALID_DEVICE_REQUEST;

    if (InputBufferLength == 0)
        return STATUS_BUFFER_TOO_SMALL;

    return *(PBOOLEAN)InputBuffer ? STATUS_SUCCESS : STATUS_INVALID_DEVICE_REQUEST;
}

static
ULONG
NTAPI
OxGetHardwareContextSize(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    UNREFERENCED_PARAMETER(Device);

    return sizeof(OX_CONTEXT);
}

static
VOID
NTAPI
OxSetHibernateRange(VOID)
{
    KdSetHiberRange(NULL, KDEXT_HIBER_FLAGS, (PVOID)OxSetHibernateRange, 0, KDEXT_HIBER_TAG);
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

    Exports->KdInitializeController = OxInitializeController;
    Exports->KdShutdownController = OxShutdownController;
    Exports->KdSetHibernateRange = OxSetHibernateRange;
    Exports->KdReadSerialByte = OxReadSerialByte;
    Exports->KdWriteSerialByte = OxWriteSerialByte;
    Exports->KdGetHardwareContextSize = OxGetHardwareContextSize;
    Exports->KdDeviceControl = OxDeviceControl;

    Device->Memory.Length = sizeof(OX_CONTEXT);
    return STATUS_SUCCESS;
}
