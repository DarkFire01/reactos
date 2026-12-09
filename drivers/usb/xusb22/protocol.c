/*
 * PROJECT:     ReactOS Game Controller Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Wired pad and wireless receiver packet formats
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "xusb22.h"

/* Every receiver OUT packet is 12 bytes, padded with zeros */
#define XUSB_RECEIVER_PACKET 12

static
VOID
NTAPI
XusbPacketBytes(
    _Out_ PXUSB_PACKET Packet,
    _In_ ULONG Length,
    _In_reads_(Count) const UCHAR *Bytes,
    _In_ ULONG Count)
{
    RtlZeroMemory(Packet, sizeof(*Packet));
    RtlCopyMemory(Packet->Data, Bytes, Count);
    Packet->Length = Length;
}

static
VOID
NTAPI
XusbPacketNone(
    _Out_ PXUSB_PACKET Packet)
{
    RtlZeroMemory(Packet, sizeof(*Packet));
}

/**
 * @brief
 * Finds the 19 byte controller state inside an input report.
 */
_Success_(return != FALSE)
BOOLEAN
NTAPI
XusbDecodeState(
    _In_ BOOLEAN Wireless,
    _In_reads_(XUSB_REPORT_MAX) const UCHAR *Report,
    _Outptr_ const UCHAR **State)
{
    if (Report[0] != 0x00)
        return FALSE;

    if (!Wireless)
    {
        *State = &Report[1];
        return TRUE;
    }

    if (Report[1] != 0x01 && Report[1] != 0x03)
        return FALSE;

    *State = &Report[5];
    return TRUE;
}

/**
 * @brief
 * Receiver report saying whether a controller is linked to this slot.
 */
_Success_(return != FALSE)
BOOLEAN
NTAPI
XusbDecodeConnection(
    _In_ BOOLEAN Wireless,
    _In_reads_(XUSB_REPORT_MAX) const UCHAR *Report,
    _Out_ PBOOLEAN Connected)
{
    if (!Wireless || Report[0] != 0x08)
        return FALSE;

    *Connected = (Report[1] & 0x80) ? TRUE : FALSE;
    return TRUE;
}

/**
 * @brief
 * Battery bits of a receiver state report.
 */
_Success_(return != FALSE)
BOOLEAN
NTAPI
XusbDecodeBattery(
    _In_ BOOLEAN Wireless,
    _In_reads_(XUSB_REPORT_MAX) const UCHAR *Report,
    _Out_ PUCHAR Level,
    _Out_ PUCHAR Type)
{
    if (!Wireless || Report[0] != 0x00 || Report[1] != 0x00 || (Report[3] & 0xF0) != 0x10)
        return FALSE;

    *Level = Report[4] >> 6;
    *Type = (Report[4] >> 1) & 0x03;
    return TRUE;
}

/**
 * @brief
 * Report a controller sends when it links to the receiver.
 */
_Success_(return != FALSE)
BOOLEAN
NTAPI
XusbDecodeLink(
    _In_ BOOLEAN Wireless,
    _In_reads_(XUSB_REPORT_MAX) const UCHAR *Report,
    _Out_ PXUSB_LINK Link)
{
    UCHAR Embedded[XUSB_REPORT_MAX] = {0};
    UCHAR Level;
    UCHAR Type;
    USHORT VendorId;

    if (!Wireless || Report[0] != 0x00 || Report[1] != 0x0F || Report[5] != 0xCC)
        return FALSE;

    /* Bytes 16 and 17 carry a state report body; it has to be well formed */
    Embedded[3] = Report[16];
    Embedded[4] = Report[17];
    if (!XusbDecodeBattery(TRUE, Embedded, &Level, &Type))
        return FALSE;

    RtlZeroMemory(Link, sizeof(*Link));
    Link->Serial = Report[10] | (Report[11] << 8) | (Report[12] << 16) | ((ULONG)Report[13] << 24);
    Link->Link = Report[14] & 0x0F;
    Link->Version = Report[15];
    Link->Subtype = Report[25];

    VendorId = (USHORT)((((Report[24] << 4) | (Report[22] & 0x0F)) & 0xFF) << 8) | Report[23];
    Link->VendorId = (VendorId == 0x0001) ? 0x045E : VendorId;
    return TRUE;
}

/**
 * @brief
 * Capability answer from a wireless controller.
 */
_Success_(return != FALSE)
BOOLEAN
NTAPI
XusbDecodeCaps(
    _In_ BOOLEAN Wireless,
    _In_reads_(XUSB_REPORT_MAX) const UCHAR *Report,
    _Out_writes_(XUSB_LINK_CAPS_SIZE) PUCHAR Caps)
{
    if (!Wireless || Report[0] != 0x00 || Report[1] != 0x05 || Report[5] != 0x12)
        return FALSE;

    RtlCopyMemory(Caps, &Report[6], XUSB_LINK_CAPS_SIZE);
    return TRUE;
}

VOID
NTAPI
XusbFormatRumble(
    _In_ BOOLEAN Wireless,
    _In_ UCHAR Left,
    _In_ UCHAR Right,
    _Out_ PXUSB_PACKET Packet)
{
    if (Wireless)
    {
        const UCHAR Bytes[] = {0x00, 0x01, 0x0F, 0xC0, 0x00, Left, Right};
        XusbPacketBytes(Packet, XUSB_RECEIVER_PACKET, Bytes, sizeof(Bytes));
    }
    else
    {
        const UCHAR Bytes[] = {0x00, 0x08, 0x00, Left, Right, 0x00, 0x00, 0x00};
        XusbPacketBytes(Packet, sizeof(Bytes), Bytes, sizeof(Bytes));
    }
}

VOID
NTAPI
XusbFormatGain(
    _In_ BOOLEAN Wireless,
    _In_ UCHAR Gain,
    _Out_ PXUSB_PACKET Packet)
{
    const UCHAR Bytes[] = {0x02, 0x08, Gain};

    /* The receiver has no gain control */
    if (Wireless)
        XusbPacketNone(Packet);
    else
        XusbPacketBytes(Packet, sizeof(Bytes), Bytes, sizeof(Bytes));
}

VOID
NTAPI
XusbFormatLed(
    _In_ BOOLEAN Wireless,
    _In_ UCHAR Pattern,
    _Out_ PXUSB_PACKET Packet)
{
    if (Wireless)
    {
        const UCHAR Bytes[] = {0x00, 0x00, 0x08, (UCHAR)(0x40 + (Pattern & 0x0F))};
        XusbPacketBytes(Packet, XUSB_RECEIVER_PACKET, Bytes, sizeof(Bytes));
    }
    else
    {
        const UCHAR Bytes[] = {0x01, 0x03, Pattern};
        XusbPacketBytes(Packet, sizeof(Bytes), Bytes, sizeof(Bytes));
    }
}

VOID
NTAPI
XusbFormatPower(
    _In_ BOOLEAN Wireless,
    _In_ UCHAR State,
    _Out_ PXUSB_PACKET Packet)
{
    const UCHAR Bytes[] = {0x00, 0x00, 0x08, (UCHAR)(0xC0 + (State & 0x0F))};

    if (Wireless)
        XusbPacketBytes(Packet, XUSB_RECEIVER_PACKET, Bytes, sizeof(Bytes));
    else
        XusbPacketNone(Packet);
}

VOID
NTAPI
XusbFormatBatteryQuery(
    _In_ BOOLEAN Wireless,
    _Out_ PXUSB_PACKET Packet)
{
    const UCHAR Bytes[] = {0x00, 0x00, 0x00, 0x40};

    if (Wireless)
        XusbPacketBytes(Packet, XUSB_RECEIVER_PACKET, Bytes, sizeof(Bytes));
    else
        XusbPacketNone(Packet);
}

VOID
NTAPI
XusbFormatConnectionQuery(
    _In_ BOOLEAN Wireless,
    _Out_ PXUSB_PACKET Packet)
{
    const UCHAR Bytes[] = {0x08, 0x00, 0x0F, 0xC0};

    if (Wireless)
        XusbPacketBytes(Packet, XUSB_RECEIVER_PACKET, Bytes, sizeof(Bytes));
    else
        XusbPacketNone(Packet);
}

VOID
NTAPI
XusbFormatCapsQuery(
    _In_ BOOLEAN Wireless,
    _Out_ PXUSB_PACKET Packet)
{
    const UCHAR Bytes[] = {0x00, 0x00, 0x02, 0x80};

    if (Wireless)
        XusbPacketBytes(Packet, XUSB_RECEIVER_PACKET, Bytes, sizeof(Bytes));
    else
        XusbPacketNone(Packet);
}

/**
 * @brief
 * Receiver connection report, read for the headset bit.
 */
_Success_(return != FALSE)
BOOLEAN
NTAPI
XusbDecodeHeadset(
    _In_ BOOLEAN Wireless,
    _In_reads_(XUSB_REPORT_MAX) const UCHAR *Report,
    _Out_ PBOOLEAN Headset)
{
    if (!Wireless || Report[0] != 0x08)
        return FALSE;

    *Headset = (Report[1] & 0x40) ? TRUE : FALSE;
    return TRUE;
}

/* Shortest wired headset status report per report type */
static const UCHAR XusbAudioStatusMinimum[6] = { 3, 3, 3, 0, 0, 3 };

/**
 * @brief
 * Turns a headset status report into the common 14 byte form: type, length, data.
 */
_Success_(return != FALSE)
BOOLEAN
NTAPI
XusbDecodeAudioStatus(
    _In_ BOOLEAN Wireless,
    _In_reads_(XUSB_REPORT_MAX) const UCHAR *Report,
    _In_ SIZE_T Length,
    _Out_writes_(XUSB_AUDIO_STATUS_SIZE) PUCHAR Status)
{
    UCHAR Selector;

    RtlZeroMemory(Status, XUSB_AUDIO_STATUS_SIZE);

    if (!Wireless)
    {
        if (Length == 0 || Report[0] >= RTL_NUMBER_OF(XusbAudioStatusMinimum))
            return FALSE;

        if (Length < XusbAudioStatusMinimum[Report[0]])
            return FALSE;

        RtlCopyMemory(Status, Report, XUSB_AUDIO_STATUS_SIZE);
        return TRUE;
    }

    if (Report[0] != 0x01)
        return FALSE;

    switch (Report[1])
    {
        case 0x00:
            Status[0] = 0;
            Status[1] = 3;
            Status[2] = 1;
            return TRUE;

        case 0x01:
            if (Report[4] != 0x01)
                return FALSE;

            Status[0] = 6;
            Status[1] = 0x0E;
            RtlCopyMemory(&Status[2], &Report[5], 5);
            Status[7] = Report[10];
            Status[9] = Report[11] | Report[12];
            Status[10] = Report[13];
            Status[11] = Report[14];
            Status[12] = Report[15];
            Status[13] = Report[16];
            return TRUE;

        case 0xFF:
            if ((Report[2] & 0x07) != 0)
                return FALSE;

            Selector = Report[3] & 0x3F;
            Status[0] = 7;
            Status[1] = 3;
            Status[2] = (Selector <= 2) ? Selector : 0xFF;
            return TRUE;

        default:
            return FALSE;
    }
}

VOID
NTAPI
XusbFormatMute(
    _In_ BOOLEAN Wireless,
    _In_ BOOLEAN Mute,
    _Out_ PXUSB_PACKET Packet)
{
    const UCHAR Bytes[] = {0x01, 0x03, 0x09, (UCHAR)(Mute ? 1 : 0)};

    if (Wireless)
        XusbPacketBytes(Packet, XUSB_RECEIVER_PACKET, Bytes, sizeof(Bytes));
    else
        XusbPacketNone(Packet);
}

VOID
NTAPI
XusbFormatMicEncoding(
    _In_ BOOLEAN Wireless,
    _In_ UCHAR Encoding,
    _Out_ PXUSB_PACKET Packet)
{
    if (Wireless)
    {
        const UCHAR Bytes[] = {0x01, 0x03, 0x08, (UCHAR)(Encoding & 0x7F)};
        XusbPacketBytes(Packet, XUSB_RECEIVER_PACKET, Bytes, sizeof(Bytes));
    }
    else
    {
        const UCHAR Bytes[] = {0x00, 0x03, Encoding};
        XusbPacketBytes(Packet, sizeof(Bytes), Bytes, sizeof(Bytes));
    }
}

VOID
NTAPI
XusbFormatStatusQuery(
    _In_ BOOLEAN Wireless,
    _Out_ PXUSB_PACKET Packet)
{
    const UCHAR Bytes[] = {0x01, 0x01, 0x0F, 0x00, 0x02, 0x00};

    if (Wireless)
        XusbPacketBytes(Packet, XUSB_RECEIVER_PACKET, Bytes, sizeof(Bytes));
    else
        XusbPacketNone(Packet);
}

/**
 * @brief
 * Tells the receiver which player the headset belongs to; Port is 1 based, 0 for none.
 */
VOID
NTAPI
XusbFormatVport(
    _In_ BOOLEAN Wireless,
    _In_ UCHAR Port,
    _Out_ PXUSB_PACKET Packet)
{
    const UCHAR Bytes[] = {0x01, 0x01, 0x0F, 0x00, 0x02, 0x01, Port};

    if (Wireless)
        XusbPacketBytes(Packet, XUSB_RECEIVER_PACKET, Bytes, sizeof(Bytes));
    else
        XusbPacketNone(Packet);
}
