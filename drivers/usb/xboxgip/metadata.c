/*
 * PROJECT:     ReactOS Game Controller Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Gaming Input Protocol device metadata parser
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "xboxgip.h"

#include <initguid.h>

#define NDEBUG
#include <debug.h>

/* Outer header: header size, version, minor version ... total size */
#define GIP_META_HEADER       16
#define GIP_META_VERSION      1
#define GIP_META_MAX_MINOR    1
#define GIP_META_MIN_SIZE     0x27

/* Device block offsets */
#define GIP_META_FW_COUNT     22
#define GIP_META_FW_LIST      23

#define GIP_META_MAX_CLASS    0x50
#define GIP_META_MIN_ENTRY    15

/* Input layout: the data driven extensions sit at the end of the input message */
#define GIP_DLI_SIZE          8
#define GIP_CONSOLE_MAP_SIZE  18

DEFINE_GUID(GipConsoleFunctionMap, 0xECDDD2FE, 0xD387, 0x4294, 0xBD, 0x96, 0x1A, 0x71, 0x2E, 0x3D, 0xC7, 0x7D);
DEFINE_GUID(GipProfileModeState, 0xF758DC66, 0x022C, 0x48B8, 0xA4, 0xF6, 0x45, 0x7B, 0xA8, 0x0E, 0x2A, 0x5B);
DEFINE_GUID(GipEliteButtons, 0x37D19FF7, 0xB5C6, 0x49D1, 0xA7, 0x5E, 0x03, 0xB2, 0x4B, 0xEF, 0x8C, 0x89);
DEFINE_GUID(GipDynamicLatencyInput, 0x87F2E56B, 0xC3BB, 0x49B1, 0x82, 0x65, 0xFF, 0xFF, 0xF3, 0x77, 0x99, 0xEE);
DEFINE_GUID(GipVirtualDevice, 0xDFD26825, 0x110A, 0x4E94, 0xB9, 0x37, 0xB2, 0x7C, 0xE4, 0x7B, 0x25, 0x40);
DEFINE_GUID(GipAudioOnly, 0x92844CD1, 0xF7C8, 0x49EF, 0x97, 0x77, 0x46, 0x7D, 0xA7, 0x08, 0xAD, 0x10);
DEFINE_GUID(GipDevAuthPcOptOut, 0x7A34CE77, 0x7DE2, 0x45C6, 0x8C, 0xA4, 0x00, 0x42, 0xC0, 0x8B, 0xD9, 0x4A);

/* HID class descriptor plus the report descriptor used for gamepads without one */
static const UCHAR GipGamepadHid[261] =
{
    0x09, 0x21, 0x11, 0x01, 0x00, 0x01, 0x22, 0xFC, 0x00, 0x05, 0x01, 0x09, 0x05, 0xA1, 0x01, 0xA1,
    0x00, 0x09, 0x30, 0x09, 0x31, 0x15, 0x00, 0x27, 0xFF, 0xFF, 0x00, 0x00, 0x95, 0x02, 0x75, 0x10,
    0x81, 0x02, 0xC0, 0xA1, 0x00, 0x09, 0x33, 0x09, 0x34, 0x15, 0x00, 0x27, 0xFF, 0xFF, 0x00, 0x00,
    0x95, 0x02, 0x75, 0x10, 0x81, 0x02, 0xC0, 0x05, 0x01, 0x09, 0x32, 0x15, 0x00, 0x26, 0xFF, 0x03,
    0x95, 0x01, 0x75, 0x0A, 0x81, 0x02, 0x15, 0x00, 0x25, 0x00, 0x75, 0x06, 0x95, 0x01, 0x81, 0x03,
    0x05, 0x01, 0x09, 0x35, 0x15, 0x00, 0x26, 0xFF, 0x03, 0x95, 0x01, 0x75, 0x0A, 0x81, 0x02, 0x15,
    0x00, 0x25, 0x00, 0x75, 0x06, 0x95, 0x01, 0x81, 0x03, 0x05, 0x09, 0x19, 0x01, 0x29, 0x10, 0x95,
    0x10, 0x75, 0x01, 0x81, 0x02, 0x05, 0x01, 0x09, 0x39, 0x15, 0x01, 0x25, 0x08, 0x35, 0x00, 0x46,
    0x3B, 0x01, 0x66, 0x14, 0x00, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42, 0x75, 0x04, 0x95, 0x01, 0x15,
    0x00, 0x25, 0x00, 0x35, 0x00, 0x45, 0x00, 0x65, 0x00, 0x81, 0x03, 0xA1, 0x02, 0x05, 0x0F, 0x09,
    0x97, 0x15, 0x00, 0x25, 0x01, 0x75, 0x04, 0x95, 0x01, 0x91, 0x02, 0x15, 0x00, 0x25, 0x00, 0x91,
    0x03, 0x09, 0x70, 0x15, 0x00, 0x25, 0x64, 0x75, 0x08, 0x95, 0x04, 0x91, 0x02, 0x09, 0x50, 0x66,
    0x01, 0x10, 0x55, 0x0E, 0x26, 0xFF, 0x00, 0x95, 0x01, 0x91, 0x02, 0x09, 0xA7, 0x91, 0x02, 0x65,
    0x00, 0x55, 0x00, 0x09, 0x7C, 0x91, 0x02, 0xC0, 0x05, 0x01, 0x09, 0x80, 0xA1, 0x00, 0x09, 0x85,
    0x15, 0x00, 0x25, 0x01, 0x95, 0x01, 0x75, 0x01, 0x81, 0x02, 0x15, 0x00, 0x25, 0x00, 0x75, 0x07,
    0x95, 0x01, 0x81, 0x03, 0xC0, 0x05, 0x06, 0x09, 0x20, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08,
    0x95, 0x01, 0x81, 0x02, 0xC0
};

/* An empty application collection for anything else */
static const UCHAR GipGenericHid[16] =
{
    0x09, 0x21, 0x11, 0x01, 0x00, 0x01, 0x22, 0x07, 0x00, 0x05, 0x01, 0x09, 0x00, 0xA1, 0x01, 0xC0
};

/** Bounded walk over the metadata blob. */
typedef struct _GIP_CURSOR
{
    const UCHAR *Base;
    ULONG Size;
    ULONG Offset;
} GIP_CURSOR, *PGIP_CURSOR;

static
BOOLEAN
NTAPI
GipTakeByte(
    _Inout_ PGIP_CURSOR Cursor,
    _Out_ PUCHAR Value)
{
    if (Cursor->Offset + 1 > Cursor->Size)
        return FALSE;

    *Value = Cursor->Base[Cursor->Offset];
    Cursor->Offset += 1;
    return TRUE;
}

static
BOOLEAN
NTAPI
GipTakeWord(
    _Inout_ PGIP_CURSOR Cursor,
    _Out_ PUSHORT Value)
{
    if (Cursor->Offset + 2 > Cursor->Size)
        return FALSE;

    *Value = (USHORT)(Cursor->Base[Cursor->Offset] | (Cursor->Base[Cursor->Offset + 1] << 8));
    Cursor->Offset += 2;
    return TRUE;
}

static
BOOLEAN
NTAPI
GipSkip(
    _Inout_ PGIP_CURSOR Cursor,
    _In_ ULONG Count)
{
    if (Count > Cursor->Size - Cursor->Offset)
        return FALSE;

    Cursor->Offset += Count;
    return TRUE;
}

/**
 * @brief
 * Skips a list made of a count byte and that many entries of one size.
 */
static
BOOLEAN
NTAPI
GipSkipList(
    _Inout_ PGIP_CURSOR Cursor,
    _In_ ULONG EntrySize)
{
    UCHAR Count;

    if (!GipTakeByte(Cursor, &Count))
        return FALSE;

    return GipSkip(Cursor, Count * EntrySize);
}

/**
 * @brief
 * Keeps the firmware versions the metadata applies to. The list itself is checked
 * for size by the walk that follows.
 */
static
VOID
NTAPI
GipReadFirmware(
    _In_reads_bytes_(Size) const UCHAR *Data,
    _In_ ULONG Size,
    _Inout_ PGIP_METADATA Metadata)
{
    const UCHAR *Entry = Data + GIP_META_HEADER + GIP_META_FW_LIST;
    UCHAR Count = Data[GIP_META_HEADER + GIP_META_FW_COUNT];
    UCHAR Index;

    for (Index = 0; Index < Count && Index < GIP_MAX_FIRMWARE; Index++, Entry += 4)
    {
        if ((ULONG)(Entry + 4 - Data) > Size)
            break;

        Metadata->Firmware[Index][0] = (USHORT)(Entry[0] | (Entry[1] << 8));
        Metadata->Firmware[Index][1] = (USHORT)(Entry[2] | (Entry[3] << 8));
        Metadata->FirmwareCount = Index + 1;
    }
}

static
BOOLEAN
NTAPI
GipReadClasses(
    _Inout_ PGIP_CURSOR Cursor,
    _Inout_ PGIP_METADATA Metadata)
{
    CHAR Name[GIP_META_MAX_CLASS + 1];
    USHORT Length;
    UCHAR Count;
    UCHAR Index;

    if (!GipTakeByte(Cursor, &Count))
        return FALSE;

    for (Index = 0; Index < Count; Index++)
    {
        if (!GipTakeWord(Cursor, &Length) || Length > GIP_META_MAX_CLASS)
            return FALSE;

        if (Length > Cursor->Size - Cursor->Offset)
            return FALSE;

        RtlCopyMemory(Name, Cursor->Base + Cursor->Offset, Length);
        Name[Length] = ANSI_NULL;
        Cursor->Offset += Length;

        if (_stricmp(Name, "Windows.Xbox.Input.Gamepad") == 0)
            Metadata->Gamepad = TRUE;
    }

    return TRUE;
}

/**
 * @brief
 * Reads the interface list. Returns the number of interfaces through Count so the
 * caller can place the input extensions.
 */
static
BOOLEAN
NTAPI
GipReadInterfaces(
    _Inout_ PGIP_CURSOR Cursor,
    _Inout_ PGIP_METADATA Metadata,
    _Out_ PBOOLEAN Dli,
    _Out_ PBOOLEAN Profile)
{
    GUID Interface;
    UCHAR Count;
    UCHAR Index;

    *Dli = FALSE;
    *Profile = FALSE;

    if (!GipTakeByte(Cursor, &Count))
        return FALSE;

    if ((ULONG)Count * sizeof(GUID) > Cursor->Size - Cursor->Offset)
        return FALSE;

    for (Index = 0; Index < Count; Index++)
    {
        RtlCopyMemory(&Interface, Cursor->Base + Cursor->Offset, sizeof(Interface));
        Cursor->Offset += sizeof(Interface);

        if (IsEqualGUID(&Interface, &GipConsoleFunctionMap))
            Metadata->ConsoleMap = TRUE;
        else if (IsEqualGUID(&Interface, &GipProfileModeState))
            *Profile = TRUE;
        else if (IsEqualGUID(&Interface, &GipEliteButtons))
            Metadata->EliteButtons = TRUE;
        else if (IsEqualGUID(&Interface, &GipDynamicLatencyInput))
            *Dli = TRUE;
        else if (IsEqualGUID(&Interface, &GipVirtualDevice))
            Metadata->Virtual = TRUE;
        else if (IsEqualGUID(&Interface, &GipAudioOnly))
            Metadata->AudioOnly = TRUE;
        else if (IsEqualGUID(&Interface, &GipDevAuthPcOptOut))
            Metadata->OptOut = TRUE;
    }

    return TRUE;
}

/**
 * @brief
 * Places the console function map and the paddle byte, both counted back from the
 * end of the input message.
 */
static
VOID
NTAPI
GipPlaceExtensions(
    _Inout_ PGIP_METADATA Metadata,
    _In_ BOOLEAN Dli,
    _In_ BOOLEAN Profile)
{
    LONG Tail = Dli ? GIP_DLI_SIZE : 0;

    Metadata->ConsoleMapOffset = -1;
    Metadata->EliteOffset = -1;

    if (Metadata->ConsoleMap)
    {
        Metadata->ConsoleMapOffset = Tail;
        Tail += GIP_CONSOLE_MAP_SIZE;
    }

    if (Profile)
        Tail += 1;

    if (Metadata->EliteButtons)
        Metadata->EliteOffset = Tail;
}

/**
 * @brief
 * Walks the message list and notes whether the input message is declared.
 */
static
BOOLEAN
NTAPI
GipReadMessages(
    _Inout_ PGIP_CURSOR Cursor,
    _Inout_ PGIP_METADATA Metadata)
{
    USHORT Length;
    ULONG Start;
    UCHAR Count;
    UCHAR Index;
    USHORT Type;

    if (!GipTakeByte(Cursor, &Count))
        return FALSE;

    for (Index = 0; Index < Count; Index++)
    {
        Start = Cursor->Offset;
        if (!GipTakeWord(Cursor, &Length))
            return FALSE;

        if (Length < GIP_META_MIN_ENTRY || Length > Cursor->Size - Start)
            return FALSE;

        Type = (USHORT)(Cursor->Base[Start + 5] | (Cursor->Base[Start + 6] << 8));
        if (Type < 1 || Type > 4)
            DPRINT1("Metadata message %u has type %u\n", Index, Type);

        if (Cursor->Base[Start + 2] == GIP_CMD_INPUT)
            Metadata->InputDeclared = TRUE;

        Cursor->Offset = Start + Length;
    }

    return TRUE;
}

/**
 * @brief
 * Parses the metadata a client sends back after a metadata request. Returns FALSE
 * if the layout does not hold together.
 */
BOOLEAN
NTAPI
GipParseMetadata(
    _In_reads_bytes_(Size) const UCHAR *Data,
    _In_ ULONG Size,
    _Out_ PGIP_METADATA Metadata)
{
    GIP_CURSOR Cursor;
    USHORT MessageOffset;
    USHORT Minor;
    UCHAR HidLength;
    BOOLEAN Dli;
    BOOLEAN Profile;

    RtlZeroMemory(Metadata, sizeof(*Metadata));

    if (Size < GIP_META_MIN_SIZE || Size > GIP_MAX_METADATA)
        return FALSE;

    if ((Data[0] | (Data[1] << 8)) != GIP_META_HEADER ||
        (Data[2] | (Data[3] << 8)) != GIP_META_VERSION ||
        (Data[14] | (Data[15] << 8)) != Size)
    {
        return FALSE;
    }

    Minor = (USHORT)(Data[4] | (Data[5] << 8));
    if (Minor > GIP_META_MAX_MINOR)
        return FALSE;

    MessageOffset = (USHORT)(Data[GIP_META_HEADER] | (Data[GIP_META_HEADER + 1] << 8));
    if (Data[GIP_META_HEADER + GIP_META_FW_COUNT] == 0)
        return FALSE;

    Cursor.Base = Data;
    Cursor.Size = Size;
    Cursor.Offset = GIP_META_HEADER + GIP_META_FW_COUNT;

    GipReadFirmware(Data, Size, Metadata);

    /* Firmware versions, audio formats, outgoing and incoming commands */
    if (!GipSkipList(&Cursor, 4) || !GipSkipList(&Cursor, 2) ||
        !GipSkipList(&Cursor, 1) || !GipSkipList(&Cursor, 1))
    {
        return FALSE;
    }

    if (!GipReadClasses(&Cursor, Metadata))
        return FALSE;

    if (!GipReadInterfaces(&Cursor, Metadata, &Dli, &Profile))
        return FALSE;

    /* Version 1.1 may carry a HID descriptor before the message list */
    if (Minor >= 1 && Cursor.Offset - GIP_META_HEADER != MessageOffset)
    {
        if (!GipTakeByte(&Cursor, &HidLength) || HidLength > Size - Cursor.Offset)
            return FALSE;

        RtlCopyMemory(Metadata->Hid, Data + Cursor.Offset, HidLength);
        Metadata->HidLength = HidLength;
        Cursor.Offset += HidLength;
    }

    if (Cursor.Offset - GIP_META_HEADER != MessageOffset)
        return FALSE;

    if (!GipReadMessages(&Cursor, Metadata))
        return FALSE;

    if (Metadata->Gamepad && Metadata->AudioOnly)
        return FALSE;

    GipPlaceExtensions(Metadata, Dli, Profile);

    if (Metadata->HidLength == 0)
    {
        if (Metadata->Gamepad)
        {
            RtlCopyMemory(Metadata->Hid, GipGamepadHid, sizeof(GipGamepadHid));
            Metadata->HidLength = sizeof(GipGamepadHid);
        }
        else
        {
            RtlCopyMemory(Metadata->Hid, GipGenericHid, sizeof(GipGenericHid));
            Metadata->HidLength = sizeof(GipGenericHid);
        }
    }

    Metadata->Valid = TRUE;
    return TRUE;
}
