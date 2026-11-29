/*
 * PROJECT:     ReactOS Networking Debugging Module
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     KDNET over a serial extensibility module
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/**
 * @file
 * @brief
 * Packet interface on top of an extension that only moves bytes.
 *
 * kdnet_uart16550 and kd_07_1415 export KdReadSerialByte and KdWriteSerialByte
 * instead of the packet routines. kdnet then frames each packet with SLIP and
 * keeps its own frame buffers in an area placed right before the extension's
 * context, so both share the hardware pointer handed to every export.
 */

#include "kdnet.h"
#include "kdnet_serial.h"

#define SLIP_END                0xC0
#define SLIP_ESC                0xDB
#define SLIP_ESC_END            0xDC
#define SLIP_ESC_ESC            0xDD

#define SERIAL_FRAME_SIZE       2048
#define SERIAL_TX_FRAMES        4
#define SERIAL_RX_FRAMES        16

/* Device control requests the serial extensions answer */
#define SERIAL_QUERY_AUTOFLOW   1
#define SERIAL_SET_AUTOFLOW     2
#define SERIAL_SET_RTS          3

typedef struct _KDNET_SERIAL_FRAME
{
    UCHAR Data[SERIAL_FRAME_SIZE];
    ULONG Length;
    BOOLEAN Reserved;
    BOOLEAN Filled;
} KDNET_SERIAL_FRAME, *PKDNET_SERIAL_FRAME;

typedef struct _KDNET_SERIAL_AREA
{
    PKDNET_SHARED_DATA KdNet;
    PVOID Hardware;
    KD_INITIALIZE_CONTROLLER Initialize;
    KD_SHUTDOWN_CONTROLLER Shutdown;
    KDNET_SERIAL_FRAME Tx[SERIAL_TX_FRAMES];
    KDNET_SERIAL_FRAME Rx[SERIAL_RX_FRAMES];
    ULONG ByteTime;
    ULONG PacketTimeout;
    ULONG FirstByteTimeout;
    ULONG NextTx;
    ULONG NextRx;
    USHORT VendorId;
    BOOLEAN AutoFlow;
    ULONG ReadTimeouts;
    ULONG WriteTimeouts;
} KDNET_SERIAL_AREA, *PKDNET_SERIAL_AREA;

C_ASSERT(sizeof(KDNET_SERIAL_AREA) <= KDNET_SERIAL_AREA_SIZE);

BOOLEAN KdNetSerialMode = FALSE;

/* The extension's own routines, the exports table carries the wrappers */
static KD_INITIALIZE_CONTROLLER KdNetSerialInitialize;
static KD_SHUTDOWN_CONTROLLER KdNetSerialShutdown;
static KD_GET_HARDWARE_CONTEXT_SIZE KdNetSerialContextSize;
static PKDNET_EXTENSIBILITY_EXPORTS KdNetSerialExports;

static
PKDNET_SERIAL_AREA
KdNetSerialArea(
    _In_ PVOID Hardware)
{
    return (PKDNET_SERIAL_AREA)((PUCHAR)Hardware - KDNET_SERIAL_AREA_SIZE);
}

static
NTSTATUS
KdNetSerialDeviceControl(
    _In_ PKDNET_SERIAL_AREA Area,
    _In_ ULONG Request,
    _In_reads_bytes_opt_(InputLength) PVOID Input,
    _In_ ULONG InputLength,
    _Out_writes_bytes_opt_(OutputLength) PVOID Output,
    _In_ ULONG OutputLength)
{
    if (KdNetSerialExports->KdDeviceControl == NULL)
        return STATUS_NOT_SUPPORTED;

    return KdNetSerialExports->KdDeviceControl(Area->Hardware, Request,
                                               Input, InputLength,
                                               Output, OutputLength);
}

static
VOID
KdNetSerialSetRts(
    _In_ PKDNET_SERIAL_AREA Area,
    _In_ BOOLEAN Assert)
{
    KdNetSerialDeviceControl(Area, SERIAL_SET_RTS, &Assert, sizeof(Assert), NULL, 0);
}

/**
 * @brief Reads one byte, polling until it comes or the budget runs out.
 *
 * @param[in,out] Elapsed
 * Time spent waiting so far in this packet, in microseconds.
 */
static
NTSTATUS
KdNetSerialReadByte(
    _In_ PKDNET_SERIAL_AREA Area,
    _Out_ PUCHAR Byte,
    _Inout_ PULONG Elapsed,
    _In_ ULONG Limit)
{
    NTSTATUS Status;

    for (;;)
    {
        Status = KdNetSerialExports->KdReadSerialByte(Area->Hardware, Byte);
        if (Status != STATUS_IO_TIMEOUT)
            return Status;

        KdNetStall(Area->ByteTime);
        *Elapsed += Area->ByteTime;
        if (*Elapsed > Limit)
        {
            Area->ReadTimeouts++;
            return Status;
        }
    }
}

static
NTSTATUS
KdNetSerialWriteByte(
    _In_ PKDNET_SERIAL_AREA Area,
    _In_ UCHAR Byte,
    _Inout_ PULONG Elapsed,
    _In_ ULONG Limit)
{
    NTSTATUS Status;

    for (;;)
    {
        Status = KdNetSerialExports->KdWriteSerialByte(Area->Hardware, Byte);
        if (Status != STATUS_IO_TIMEOUT)
            return Status;

        KdNetStall(Area->ByteTime);
        *Elapsed += Area->ByteTime;
        if (*Elapsed > Limit)
        {
            Area->WriteTimeouts++;
            return Status;
        }
    }
}

/**
 * @brief Claims the next free frame, searching from where the last claim ended.
 */
static
PKDNET_SERIAL_FRAME
KdNetSerialReserveFrame(
    _In_ PKDNET_SERIAL_AREA Area,
    _In_ BOOLEAN Transmit)
{
    PKDNET_SERIAL_FRAME Frames;
    PULONG Next;
    ULONG Count, Index, Tried;

    if (Transmit)
    {
        Frames = Area->Tx;
        Count = SERIAL_TX_FRAMES;
        Next = &Area->NextTx;
    }
    else
    {
        Frames = Area->Rx;
        Count = SERIAL_RX_FRAMES;
        Next = &Area->NextRx;
    }

    Index = *Next;
    for (Tried = 0; Tried < Count; Tried++)
    {
        if (!Frames[Index].Reserved)
        {
            Frames[Index].Reserved = TRUE;
            *Next = Index;
            return &Frames[Index];
        }

        Index = (Index + 1) % Count;
    }

    return NULL;
}

static
PKDNET_SERIAL_FRAME
KdNetSerialFrameFromHandle(
    _In_ PKDNET_SERIAL_AREA Area,
    _In_ ULONG Handle)
{
    PKDNET_SERIAL_FRAME Frame;
    ULONG Index = Handle & ~HANDLE_FLAGS;

    if (Handle & TRANSMIT_HANDLE)
    {
        if (Index >= SERIAL_TX_FRAMES)
            return NULL;

        Frame = &Area->Tx[Index];
    }
    else
    {
        if (Index >= SERIAL_RX_FRAMES)
            return NULL;

        Frame = &Area->Rx[Index];
    }

    return Frame->Reserved ? Frame : NULL;
}

/* PACKET INTERFACE ***********************************************************/

static
NTSTATUS
NTAPI
KdNetSerialInitializeController(
    _In_ PKDNET_SHARED_DATA KdNet)
{
    PKDNET_SERIAL_AREA Area;
    BOOLEAN AutoFlow = FALSE;
    ULONG BytesPerSecond;
    ULONG Index;
    NTSTATUS Status;

    Status = KdNetSerialInitialize(KdNet);
    if (!NT_SUCCESS(Status))
        return Status;

    Area = KdNetSerialArea(KdNet->Hardware);
    Area->KdNet = KdNet;
    Area->NextTx = 0;
    Area->NextRx = 0;
    Area->Hardware = KdNet->Hardware;

    /* Hardware flow control, when the UART can do it, replaces driving RTS by hand */
    if (!NT_SUCCESS(KdNetSerialDeviceControl(Area, SERIAL_QUERY_AUTOFLOW, NULL, 0,
                                             &AutoFlow, sizeof(AutoFlow))))
    {
        AutoFlow = FALSE;
    }

    Area->AutoFlow = AutoFlow;
    if (AutoFlow &&
        !NT_SUCCESS(KdNetSerialDeviceControl(Area, SERIAL_SET_AUTOFLOW, &AutoFlow,
                                             sizeof(AutoFlow), NULL, 0)))
    {
        Area->AutoFlow = FALSE;
    }

    /* Ten bits on the wire per byte, timers tick in thirds of a byte */
    BytesPerSecond = KdNet->SerialBaudRate / 10;
    if (BytesPerSecond == 0)
        return STATUS_INVALID_PARAMETER;

    Area->ByteTime = 1000000 / BytesPerSecond / 3;
    Area->PacketTimeout = 24576 * Area->ByteTime;
    Area->FirstByteTimeout = 27 * Area->ByteTime;

    for (Index = 0; Index < SERIAL_TX_FRAMES; Index++)
    {
        Area->Tx[Index].Reserved = FALSE;
        Area->Tx[Index].Filled = FALSE;
        Area->Tx[Index].Length = 0;
    }

    for (Index = 0; Index < SERIAL_RX_FRAMES; Index++)
    {
        Area->Rx[Index].Reserved = FALSE;
        Area->Rx[Index].Filled = FALSE;
        Area->Rx[Index].Length = 0;
    }

    return STATUS_SUCCESS;
}

static
VOID
NTAPI
KdNetSerialShutdownController(
    _In_ PVOID Hardware)
{
    PKDNET_SERIAL_AREA Area = KdNetSerialArea(Hardware);

    KdNetSerialShutdown(Area->Hardware);
    Area->KdNet->Hardware = Area->Hardware;
}

static
ULONG
NTAPI
KdNetSerialGetHardwareContextSize(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    return ROUND_TO_PAGES(KdNetSerialContextSize(Device)) + KDNET_SERIAL_AREA_SIZE;
}

static
NTSTATUS
NTAPI
KdNetSerialGetRxPacket(
    _In_ PVOID Hardware,
    _Out_ PULONG Handle,
    _Out_ PVOID *Packet,
    _Out_ PULONG Length)
{
    PKDNET_SERIAL_AREA Area = KdNetSerialArea(Hardware);
    PKDNET_SERIAL_FRAME Frame;
    BOOLEAN Escaped = FALSE;
    ULONG Elapsed = 0;
    ULONG Count = 0;
    NTSTATUS Status;
    UCHAR Byte = 0;

    /* A frame a timed out read left behind is filled again from the start */
    Frame = &Area->Rx[Area->NextRx];
    if (!Frame->Reserved || Frame->Filled)
        Frame = KdNetSerialReserveFrame(Area, FALSE);

    if (Frame == NULL)
    {
        Status = STATUS_IO_TIMEOUT;
        goto Done;
    }

    if (Area->AutoFlow)
    {
        Status = KdNetSerialExports->KdReadSerialByte(Area->Hardware, &Byte);
    }
    else
    {
        KdNetSerialSetRts(Area, TRUE);
        Status = KdNetSerialReadByte(Area, &Byte, &Elapsed, Area->FirstByteTimeout);
    }

    if (!NT_SUCCESS(Status))
        goto Done;

    while (Byte != SLIP_END && Count < SERIAL_FRAME_SIZE)
    {
        if (Byte == SLIP_ESC)
        {
            Escaped = TRUE;
        }
        else
        {
            if (Escaped)
            {
                if (Byte == SLIP_ESC_END)
                    Byte = SLIP_END;
                else if (Byte == SLIP_ESC_ESC)
                    Byte = SLIP_ESC;

                Escaped = FALSE;
            }

            Frame->Data[Count++] = Byte;
        }

        Status = KdNetSerialReadByte(Area, &Byte, &Elapsed, Area->PacketTimeout);
        if (!NT_SUCCESS(Status))
            goto Done;
    }

    Frame->Length = Count;
    Frame->Filled = TRUE;
    *Packet = Frame->Data;
    *Length = Frame->Length;
    *Handle = Area->NextRx;

Done:
    if (!Area->AutoFlow)
        KdNetSerialSetRts(Area, FALSE);

    return Status;
}

static
VOID
NTAPI
KdNetSerialReleaseRxPacket(
    _In_ PVOID Hardware,
    _In_ ULONG Handle)
{
    PKDNET_SERIAL_FRAME Frame;

    Frame = KdNetSerialFrameFromHandle(KdNetSerialArea(Hardware), Handle);
    if (Frame == NULL)
        return;

    Frame->Reserved = FALSE;
    Frame->Length = 0;
    Frame->Filled = FALSE;
}

static
NTSTATUS
NTAPI
KdNetSerialGetTxPacket(
    _In_ PVOID Hardware,
    _Out_ PULONG Handle)
{
    PKDNET_SERIAL_AREA Area = KdNetSerialArea(Hardware);
    PKDNET_SERIAL_FRAME Frame;

    Frame = KdNetSerialReserveFrame(Area, TRUE);
    if (Frame == NULL)
        return STATUS_IO_TIMEOUT;

    Frame->Length = SERIAL_FRAME_SIZE;
    Frame->Filled = TRUE;
    *Handle = (ULONG)(Frame - Area->Tx) | TRANSMIT_HANDLE;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
KdNetSerialSendTxPacket(
    _In_ PVOID Hardware,
    _In_ ULONG Handle,
    _In_ ULONG Length)
{
    PKDNET_SERIAL_AREA Area = KdNetSerialArea(Hardware);
    PKDNET_SERIAL_FRAME Frame;
    ULONG Elapsed = 0;
    ULONG Index;
    NTSTATUS Status = STATUS_SUCCESS;
    UCHAR Byte;

    Frame = KdNetSerialFrameFromHandle(Area, Handle);
    if (Frame == NULL)
        return STATUS_INVALID_PARAMETER;

    for (Index = 0; Index < Length; Index++)
    {
        Byte = Frame->Data[Index];
        if (Byte == SLIP_END || Byte == SLIP_ESC)
        {
            Status = KdNetSerialWriteByte(Area, SLIP_ESC, &Elapsed, Area->PacketTimeout);
            if (!NT_SUCCESS(Status))
                goto Done;

            Byte = (Byte == SLIP_END) ? SLIP_ESC_END : SLIP_ESC_ESC;
        }

        Status = KdNetSerialWriteByte(Area, Byte, &Elapsed, Area->PacketTimeout);
        if (!NT_SUCCESS(Status))
            goto Done;
    }

    Status = KdNetSerialWriteByte(Area, SLIP_END, &Elapsed, Area->PacketTimeout);

Done:
    Frame->Reserved = FALSE;
    Frame->Filled = FALSE;
    return Status;
}

static
PVOID
NTAPI
KdNetSerialGetPacketAddress(
    _In_ PVOID Hardware,
    _In_ ULONG Handle)
{
    PKDNET_SERIAL_FRAME Frame;

    Frame = KdNetSerialFrameFromHandle(KdNetSerialArea(Hardware), Handle);
    return Frame ? Frame->Data : NULL;
}

static
ULONG
NTAPI
KdNetSerialGetPacketLength(
    _In_ PVOID Hardware,
    _In_ ULONG Handle)
{
    PKDNET_SERIAL_FRAME Frame;

    Frame = KdNetSerialFrameFromHandle(KdNetSerialArea(Hardware), Handle);
    return Frame ? Frame->Length : 0;
}

/* SETUP **********************************************************************/

NTSTATUS
KdNetSerialAttach(
    _Inout_ PKDNET_EXTENSIBILITY_EXPORTS Exports)
{
    if (Exports->KdWriteSerialByte == NULL ||
        Exports->KdGetRxPacket != NULL ||
        Exports->KdReleaseRxPacket != NULL ||
        Exports->KdGetTxPacket != NULL ||
        Exports->KdSendTxPacket != NULL ||
        Exports->KdGetPacketAddress != NULL ||
        Exports->KdGetPacketLength != NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    KdNetSerialExports = Exports;
    KdNetSerialInitialize = Exports->KdInitializeController;
    KdNetSerialShutdown = Exports->KdShutdownController;
    KdNetSerialContextSize = Exports->KdGetHardwareContextSize;

    Exports->KdInitializeController = KdNetSerialInitializeController;
    Exports->KdShutdownController = KdNetSerialShutdownController;
    Exports->KdGetRxPacket = KdNetSerialGetRxPacket;
    Exports->KdReleaseRxPacket = KdNetSerialReleaseRxPacket;
    Exports->KdGetTxPacket = KdNetSerialGetTxPacket;
    Exports->KdSendTxPacket = KdNetSerialSendTxPacket;
    Exports->KdGetPacketAddress = KdNetSerialGetPacketAddress;
    Exports->KdGetPacketLength = KdNetSerialGetPacketLength;
    Exports->KdGetHardwareContextSize = KdNetSerialGetHardwareContextSize;

    KdNetSerialMode = TRUE;
    return STATUS_SUCCESS;
}

PVOID
KdNetSerialPrepareContext(
    _In_ PVOID Context,
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    PKDNET_SERIAL_AREA Area = Context;

    RtlZeroMemory(Area, sizeof(*Area));
    Area->VendorId = Device->VendorID;
    Area->Initialize = KdNetSerialInitialize;
    Area->Shutdown = KdNetSerialShutdown;

    return (PUCHAR)Context + KDNET_SERIAL_AREA_SIZE;
}
