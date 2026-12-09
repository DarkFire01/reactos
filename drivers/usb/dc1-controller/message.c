/*
 * PROJECT:     ReactOS Game Controller Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Xbox peripherals USB transport: messages passed up the stack
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "dc1ctrl.h"

#define NDEBUG
#include <debug.h>

#define GIP_FLAG_CHUNKED  0x80

/* Length fields are little endian base 128 numbers of at most four bytes */
#define GIP_MAX_VARINT  4

ULONGLONG
NTAPI
DccMicroseconds(VOID)
{
    LARGE_INTEGER Frequency;
    LARGE_INTEGER Counter;
    ULONGLONG Seconds;
    ULONGLONG Rest;

    Counter = KeQueryPerformanceCounter(&Frequency);
    if (Frequency.QuadPart == 0)
        return 0;

    Seconds = (ULONGLONG)Counter.QuadPart / (ULONGLONG)Frequency.QuadPart;
    Rest = (ULONGLONG)Counter.QuadPart % (ULONGLONG)Frequency.QuadPart;

    return Seconds * 1000000ULL + (Rest * 1000000ULL) / (ULONGLONG)Frequency.QuadPart;
}

/**
 * @brief
 * Reads one length field. Returns the number of bytes it used, or zero if it runs
 * past the buffer.
 */
static
ULONG
NTAPI
DccReadVarint(
    _In_reads_bytes_(Available) const UCHAR *Data,
    _In_ SIZE_T Available,
    _Out_ PULONG Value)
{
    ULONG Used;

    *Value = 0;

    for (Used = 0; Used < GIP_MAX_VARINT && Used < Available; Used++)
    {
        *Value |= (ULONG)(Data[Used] & 0x7F) << (7 * Used);
        if ((Data[Used] & 0x80) == 0)
            return Used + 1;
    }

    return 0;
}

/**
 * @brief
 * Returns the size of the message at the start of the buffer, header included, or
 * zero if the header is malformed or the payload does not fit.
 */
ULONG
NTAPI
DccMessageLength(
    _In_reads_bytes_(Available) const UCHAR *Message,
    _In_ SIZE_T Available)
{
    ULONG Header = 3;
    ULONG Payload;
    ULONG Extra;
    ULONG Used;

    if (Available < 4)
        return 0;

    Used = DccReadVarint(Message + Header, Available - Header, &Payload);
    if (Used == 0)
        return 0;
    Header += Used;

    if (Message[1] & GIP_FLAG_CHUNKED)
    {
        Used = DccReadVarint(Message + Header, Available - Header, &Extra);
        if (Used == 0)
            return 0;
        Header += Used;
    }

    if (Payload > Available - Header)
        return 0;

    return Header + Payload;
}

/**
 * @brief
 * Hands one message to the oldest receive request of the protocol driver. Without a
 * waiting request the message is dropped, the same as a full radio queue.
 */
static
VOID
NTAPI
DccCompleteReceive(
    _In_ PDCC_DEVICE Context,
    _In_reads_bytes_(Length) const UCHAR *Message,
    _In_ SIZE_T Length,
    _In_ ULONGLONG Timestamp)
{
    WDFREQUEST Request;
    PUCHAR Buffer;
    ULONG Index;
    NTSTATUS Status;

    Status = WdfIoQueueRetrieveNextRequest(Context->ReceiveQueue, &Request);
    if (!NT_SUCCESS(Status))
        return;

    Status = WdfRequestRetrieveOutputBuffer(Request, DCC_LINK_HEADER + Length, (PVOID *)&Buffer, NULL);
    if (!NT_SUCCESS(Status))
    {
        WdfRequestComplete(Request, Status);
        return;
    }

    RtlZeroMemory(Buffer, DCC_LINK_HEADER);

    /* Source address in network order, the low six bytes of the device id */
    for (Index = 0; Index < 6; Index++)
        Buffer[DCC_LINK_SOURCE + Index] = (UCHAR)(Context->DeviceId >> (8 * (5 - Index)));

    Buffer[DCC_LINK_TYPE] = DCC_LINK_TYPE_LOW;
    Buffer[DCC_LINK_TYPE + 1] = DCC_LINK_TYPE_HIGH;
    RtlCopyMemory(Buffer + DCC_LINK_TIME, &Timestamp, sizeof(Timestamp));
    RtlCopyMemory(Buffer + DCC_LINK_HEADER, Message, Length);

    WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, DCC_LINK_HEADER + Length);
}

/**
 * @brief
 * Grows a device arrival message so the protocol driver learns which USB device it
 * came from and how often the data pipe is polled.
 */
static
VOID
NTAPI
DccExtendHello(
    _In_ PDCC_DEVICE Context,
    _In_reads_bytes_(Length) const UCHAR *Message,
    _In_ SIZE_T Length,
    _Out_writes_bytes_(DCC_HELLO_EX_SIZE) PUCHAR Extended)
{
    PDEVICE_OBJECT Pdo = WdfDeviceWdmGetPhysicalDevice(Context->Device);
    ULONG Interval;

    RtlZeroMemory(Extended, DCC_HELLO_EX_SIZE);
    RtlCopyMemory(Extended, Message, min(Length, DCC_HELLO_EX_SIZE));

    if (Context->IntervalMode == DCC_INTERVAL_FAST)
        Interval = Context->Layout.FastInterval;
    else
        Interval = Context->Layout.SlowInterval;

    Extended[3] = DCC_HELLO_EX_PAYLOAD;
    RtlZeroMemory(Extended + DCC_HELLO_OWNER, sizeof(ULONGLONG));
    RtlCopyMemory(Extended + DCC_HELLO_OWNER, &Pdo, sizeof(Pdo));
    RtlCopyMemory(Extended + DCC_HELLO_INTERVAL, &Interval, sizeof(Interval));
    Extended[DCC_HELLO_TRANSPORT] = 1;
}

/**
 * @brief
 * Checks an extended arrival message. Returns FALSE when it belongs to another
 * USB device and must not be passed on.
 */
static
BOOLEAN
NTAPI
DccAcceptHello(
    _In_ PDCC_DEVICE Context,
    _Inout_updates_bytes_(DCC_HELLO_EX_SIZE) PUCHAR Hello)
{
    PDEVICE_OBJECT Owner;
    ULONGLONG DeviceId;

    RtlCopyMemory(&Owner, Hello + DCC_HELLO_OWNER, sizeof(Owner));
    if (Owner != WdfDeviceWdmGetPhysicalDevice(Context->Device))
        return FALSE;

    RtlCopyMemory(&DeviceId, Hello + 4, sizeof(DeviceId));
    if (DeviceId == 0)
    {
        DeviceId = Context->DeviceId;
        RtlCopyMemory(Hello + 4, &DeviceId, sizeof(DeviceId));
    }

    RtlCopyMemory(Context->Hello, Hello + 4, DCC_HELLO_PAYLOAD);
    Context->DeviceId = DeviceId;
    DccListDevice(Context);
    return TRUE;
}

VOID
NTAPI
DccDeliverMessage(
    _In_ PDCC_DEVICE Context,
    _In_reads_bytes_(Length) PUCHAR Message,
    _In_ SIZE_T Length,
    _In_ ULONGLONG Timestamp)
{
    UCHAR Extended[DCC_HELLO_EX_SIZE];
    ULONGLONG DeviceId;

    if (Length == 0)
        return;

    if (Message[0] == DCC_HELLO_COMMAND &&
        (Message[1] & DCC_SYSTEM_FLAG) &&
        Length >= DCC_HELLO_MIN_MESSAGE)
    {
        RtlCopyMemory(&DeviceId, Message + 4, sizeof(DeviceId));
        if (DeviceId != 0 && DccIsIdClaimedElsewhere(Context, DeviceId))
        {
            DPRINT1("Device id %I64x already present on another port\n", DeviceId);
            Context->Duplicate = TRUE;
            return;
        }

        if (Message[3] == DCC_HELLO_PAYLOAD)
        {
            DccExtendHello(Context, Message, Length, Extended);
            Message = Extended;
            Length = DCC_HELLO_EX_SIZE;
        }

        if (Message[3] == DCC_HELLO_EX_PAYLOAD && Length >= DCC_HELLO_EX_SIZE)
        {
            if (!DccAcceptHello(Context, Message))
                return;

            Length = DCC_HELLO_EX_SIZE;
        }
    }

    if (Context->Duplicate)
        return;

    DccCompleteReceive(Context, Message, Length, Timestamp);
}

/**
 * @brief
 * Tells the protocol driver the device is going away by passing up a status
 * message that reports it powered off.
 */
VOID
NTAPI
DccSendBye(
    _In_ PDCC_DEVICE Context)
{
    UCHAR Bye[DCC_BYE_SIZE] = { DCC_STATUS_COMMAND, DCC_SYSTEM_FLAG, 0, 4, 0, 0, 0, 0 };

    DccDeliverMessage(Context, Bye, sizeof(Bye), DccMicroseconds());
}

VOID
NTAPI
DccEvtReadComplete(
    _In_ WDFUSBPIPE Pipe,
    _In_ WDFMEMORY Buffer,
    _In_ size_t NumBytesTransferred,
    _In_ WDFCONTEXT Owner)
{
    PDCC_DEVICE Context = Owner;
    PUCHAR Data;

    UNREFERENCED_PARAMETER(Pipe);

    if (NumBytesTransferred == 0)
        return;

    Data = WdfMemoryGetBuffer(Buffer, NULL);
    DccDeliverMessage(Context, Data, NumBytesTransferred, DccMicroseconds());
}
