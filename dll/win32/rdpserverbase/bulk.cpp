/*
 * PROJECT:     ReactOS Remote Desktop
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Bulk decompression of client data: MPPC 8K and RDP 8.0 segments
 */

#include "rdpwdp.h"

/* RDP 8.0 segment descriptors and header bits */
#define RDP8_SEGMENTED_SINGLE       0xE0
#define RDP8_SEGMENTED_MULTIPART    0xE1
#define RDP8_TYPE_MASK              0x0F
#define RDP8_TYPE_FULL              0x04
#define RDP8_TYPE_LITE              0x06
#define RDP8_COMPRESSED             0x20

#define RDP8_HISTORY_FULL           2500000
#define RDP8_OUTPUT_FULL            0x10000
#define RDP8_HISTORY_LITE           0x2000
#define RDP8_OUTPUT_LITE            0x2000

/** @brief MSB first bit reader over a byte range. */
typedef struct _RDP_BIT_READER
{
    const BYTE *Data;
    ULONG Size;
    ULONG BitPosition;
    ULONG BitLimit;
} RDP_BIT_READER;

static
VOID
RdpBitsInit(
    _Out_ RDP_BIT_READER *Bits,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size,
    _In_ ULONG BitLimit)
{
    Bits->Data = Data;
    Bits->Size = Size;
    Bits->BitPosition = 0;
    Bits->BitLimit = BitLimit;
}

static
ULONG
RdpBitsLeft(
    _In_ const RDP_BIT_READER *Bits)
{
    return Bits->BitLimit - Bits->BitPosition;
}

/* Returns FALSE when the stream runs out */
static
BOOL
RdpBitsRead(
    _Inout_ RDP_BIT_READER *Bits,
    _In_ ULONG Count,
    _Out_ PULONG Value)
{
    ULONG Result = 0;
    ULONG Position;

    *Value = 0;
    if (Count > RdpBitsLeft(Bits))
        return FALSE;

    for (ULONG i = 0; i < Count; i++)
    {
        Position = Bits->BitPosition + i;
        Result = (Result << 1) | ((Bits->Data[Position >> 3] >> (7 - (Position & 7))) & 1);
    }
    Bits->BitPosition += Count;
    *Value = Result;
    return TRUE;
}

/* MPPC 8K (RDP 4.0) */

VOID
RdpMppcReset(
    _Out_ PRDP_MPPC_CONTEXT Context)
{
    ZeroMemory(Context, sizeof(*Context));
}

/* Ones before the first zero pick the width of the length or offset field */
static
BOOL
RdpMppcReadLength(
    _Inout_ RDP_BIT_READER *Bits,
    _Out_ PULONG Length)
{
    ULONG Ones = 0;
    ULONG Bit;
    ULONG Extra;

    for (;;)
    {
        if (!RdpBitsRead(Bits, 1, &Bit))
            return FALSE;
        if (!Bit)
            break;
        if (++Ones > 11)
            return FALSE;
    }

    if (Ones == 0)
    {
        *Length = 3;
        return TRUE;
    }

    if (!RdpBitsRead(Bits, Ones + 1, &Extra))
        return FALSE;
    *Length = (1UL << (Ones + 1)) + Extra;
    return TRUE;
}

BOOL
RdpMppcDecompress(
    _Inout_ PRDP_MPPC_CONTEXT Context,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size,
    _In_ ULONG Flags,
    _Outptr_result_bytebuffer_(*OutputSize) const BYTE **Output,
    _Out_ PULONG OutputSize)
{
    RDP_BIT_READER Bits;
    ULONG Start;
    ULONG Value;
    ULONG Distance;
    ULONG Length;

    *Output = NULL;
    *OutputSize = 0;

    if (Flags & RDP_MPPC_FLUSHED)
        RdpMppcReset(Context);
    if (Flags & RDP_MPPC_AT_FRONT)
        Context->Offset = 0;

    /* Uncompressed data leaves the history alone */
    if (!(Flags & RDP_MPPC_COMPRESSED))
    {
        *Output = Data;
        *OutputSize = Size;
        return TRUE;
    }

    Start = Context->Offset;
    RdpBitsInit(&Bits, Data, Size, Size * 8);

    /* Zero padding at the end is shorter than any token */
    while (RdpBitsLeft(&Bits) >= 8)
    {
        if (!RdpBitsRead(&Bits, 1, &Value))
            return FALSE;

        if (Value == 0)
        {
            /* 0 + 7 bits: literal below 0x80 */
            RdpBitsRead(&Bits, 7, &Value);
            if (Context->Offset >= RDP_MPPC_HISTORY_8K)
                return FALSE;
            Context->History[Context->Offset++] = (BYTE)Value;
            continue;
        }

        if (!RdpBitsRead(&Bits, 1, &Value))
            return FALSE;
        if (Value == 0)
        {
            /* 10 + 7 bits: literal from 0x80 */
            if (!RdpBitsRead(&Bits, 7, &Value) || Context->Offset >= RDP_MPPC_HISTORY_8K)
                return FALSE;
            Context->History[Context->Offset++] = (BYTE)(Value | 0x80);
            continue;
        }

        /* 1111 + 6, 1110 + 8 or 110 + 13 bits of distance */
        if (!RdpBitsRead(&Bits, 1, &Value))
            return FALSE;
        if (Value == 0)
        {
            if (!RdpBitsRead(&Bits, 13, &Distance))
                return FALSE;
            Distance += 320;
        }
        else
        {
            if (!RdpBitsRead(&Bits, 1, &Value))
                return FALSE;
            if (Value)
            {
                if (!RdpBitsRead(&Bits, 6, &Distance))
                    return FALSE;
            }
            else
            {
                if (!RdpBitsRead(&Bits, 8, &Distance))
                    return FALSE;
                Distance += 64;
            }
        }

        if (!RdpMppcReadLength(&Bits, &Length))
            return FALSE;
        if (Distance == 0 || Distance > Context->Offset || Length > RDP_MPPC_HISTORY_8K - Context->Offset)
            return FALSE;

        /* Byte by byte: the source may overlap what is being written */
        for (ULONG i = 0; i < Length; i++)
        {
            Context->History[Context->Offset] = Context->History[Context->Offset - Distance];
            Context->Offset++;
        }
    }

    *Output = Context->History + Start;
    *OutputSize = Context->Offset - Start;
    return TRUE;
}

/* RDP 8.0 */

typedef struct _RDP8_TOKEN
{
    BYTE PrefixLength;
    USHORT Prefix;
    BYTE ValueBits;
    BOOLEAN Match;
    ULONG Base;
} RDP8_TOKEN;

/* Prefix codes of MS-RDPEGFX 2.2.4.1.1.1, grouped by prefix length */
static const RDP8_TOKEN Rdp8Tokens[] =
{
    { 1, 0x000, 8, FALSE, 0 },
    { 5, 0x011, 5, TRUE, 0 },
    { 5, 0x012, 7, TRUE, 32 },
    { 5, 0x013, 9, TRUE, 160 },
    { 5, 0x014, 10, TRUE, 672 },
    { 5, 0x015, 12, TRUE, 1696 },
    { 5, 0x018, 0, FALSE, 0x00 },
    { 5, 0x019, 0, FALSE, 0x01 },
    { 6, 0x02C, 14, TRUE, 5792 },
    { 6, 0x02D, 15, TRUE, 22176 },
    { 6, 0x034, 0, FALSE, 0x02 },
    { 6, 0x035, 0, FALSE, 0x03 },
    { 6, 0x036, 0, FALSE, 0xFF },
    { 7, 0x05C, 18, TRUE, 54944 },
    { 7, 0x05D, 20, TRUE, 317088 },
    { 7, 0x06E, 0, FALSE, 0x04 },
    { 7, 0x06F, 0, FALSE, 0x05 },
    { 7, 0x070, 0, FALSE, 0x06 },
    { 7, 0x071, 0, FALSE, 0x07 },
    { 7, 0x072, 0, FALSE, 0x08 },
    { 7, 0x073, 0, FALSE, 0x09 },
    { 7, 0x074, 0, FALSE, 0x0A },
    { 7, 0x075, 0, FALSE, 0x0B },
    { 7, 0x076, 0, FALSE, 0x3A },
    { 7, 0x077, 0, FALSE, 0x3B },
    { 7, 0x078, 0, FALSE, 0x3C },
    { 7, 0x079, 0, FALSE, 0x3D },
    { 7, 0x07A, 0, FALSE, 0x3E },
    { 7, 0x07B, 0, FALSE, 0x3F },
    { 7, 0x07C, 0, FALSE, 0x40 },
    { 7, 0x07D, 0, FALSE, 0x80 },
    { 8, 0x0BC, 20, TRUE, 1365664 },
    { 8, 0x0BD, 21, TRUE, 2414240 },
    { 8, 0x0FC, 0, FALSE, 0x0C },
    { 8, 0x0FD, 0, FALSE, 0x38 },
    { 8, 0x0FE, 0, FALSE, 0x39 },
    { 8, 0x0FF, 0, FALSE, 0x66 },
    { 9, 0x17C, 22, TRUE, 4511392 },
    { 9, 0x17D, 23, TRUE, 8705696 },
    { 9, 0x17E, 24, TRUE, 17094304 }
};

VOID
RdpRdp8Free(
    _Inout_ PRDP8_CONTEXT Context)
{
    RdpWdFree(Context->History);
    ZeroMemory(Context, sizeof(*Context));
}

static
BOOL
RdpRdp8Emit(
    _Inout_ PRDP8_CONTEXT Context,
    _Inout_ PRDP_WRITER Output,
    _Inout_ PULONG Produced,
    _In_ BYTE Value)
{
    if (*Produced >= Context->MaxOutput)
        return FALSE;
    (*Produced)++;
    Context->History[Context->Index] = Value;
    Context->Index = (Context->Index + 1) % Context->HistorySize;
    RdpWrite8(Output, Value);
    return !Output->Error;
}

static
BOOL
RdpRdp8Segment(
    _Inout_ PRDP8_CONTEXT Context,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size,
    _Inout_ PRDP_WRITER Output)
{
    RDP_BIT_READER Bits;
    const RDP8_TOKEN *Token;
    ULONG Produced = 0;
    ULONG Code;
    ULONG CodeLength;
    ULONG Value;
    ULONG Distance;
    ULONG Count;
    ULONG Extra;
    ULONG Bit;
    ULONG Source;
    ULONG Padding;
    BYTE Header;
    BYTE Type;

    if (Size < 1)
        return FALSE;
    Header = Data[0];
    Type = Header & RDP8_TYPE_MASK;
    Data++;
    Size--;

    /* The first segment picks the variant; it never changes after that */
    if (!Context->History)
    {
        if (Type == RDP8_TYPE_FULL)
        {
            Context->HistorySize = RDP8_HISTORY_FULL;
            Context->MaxOutput = RDP8_OUTPUT_FULL;
        }
        else if (Type == RDP8_TYPE_LITE)
        {
            Context->HistorySize = RDP8_HISTORY_LITE;
            Context->MaxOutput = RDP8_OUTPUT_LITE;
        }
        else
        {
            return FALSE;
        }
        Context->History = (PBYTE)RdpWdAlloc(Context->HistorySize);
        if (!Context->History)
            return FALSE;
        Context->Type = Type;
        Context->Index = 0;
    }
    else if (Type != Context->Type)
    {
        return FALSE;
    }

    if (!(Header & RDP8_COMPRESSED))
    {
        for (ULONG i = 0; i < Size; i++)
        {
            if (!RdpRdp8Emit(Context, Output, &Produced, Data[i]))
                return FALSE;
        }
        return TRUE;
    }

    /* The last byte counts the unused bits of the one before it */
    if (Size < 1)
        return FALSE;
    Padding = Data[Size - 1];
    if (Padding > 7 || (Size - 1) * 8 < Padding)
        return FALSE;
    RdpBitsInit(&Bits, Data, Size - 1, (Size - 1) * 8 - Padding);

    while (RdpBitsLeft(&Bits))
    {
        Token = NULL;
        Code = 0;
        CodeLength = 0;
        for (ULONG i = 0; i < _countof(Rdp8Tokens) && !Token; i++)
        {
            while (CodeLength < Rdp8Tokens[i].PrefixLength)
            {
                if (!RdpBitsRead(&Bits, 1, &Bit))
                    return FALSE;
                Code = (Code << 1) | Bit;
                CodeLength++;
            }
            if (Code == Rdp8Tokens[i].Prefix)
                Token = &Rdp8Tokens[i];
        }
        if (!Token)
            return FALSE;

        if (!RdpBitsRead(&Bits, Token->ValueBits, &Value))
            return FALSE;

        if (!Token->Match)
        {
            if (!RdpRdp8Emit(Context, Output, &Produced, (BYTE)(Token->Base + Value)))
                return FALSE;
            continue;
        }

        Distance = Token->Base + Value;
        if (Distance == 0)
        {
            /* Raw run: a 15 bit count, then whole bytes */
            if (!RdpBitsRead(&Bits, 15, &Count))
                return FALSE;
            Bits.BitPosition = (Bits.BitPosition + 7) & ~7UL;
            if (Count > RdpBitsLeft(&Bits) / 8)
                return FALSE;
            for (ULONG i = 0; i < Count; i++)
            {
                if (!RdpRdp8Emit(Context, Output, &Produced, Bits.Data[Bits.BitPosition / 8]))
                    return FALSE;
                Bits.BitPosition += 8;
            }
            continue;
        }

        if (!RdpBitsRead(&Bits, 1, &Bit))
            return FALSE;
        if (Bit == 0)
        {
            Count = 3;
        }
        else
        {
            Count = 4;
            Extra = 2;
            for (;;)
            {
                if (!RdpBitsRead(&Bits, 1, &Bit))
                    return FALSE;
                if (!Bit)
                    break;
                Count <<= 1;
                if (++Extra > 30)
                    return FALSE;
            }
            if (!RdpBitsRead(&Bits, Extra, &Value))
                return FALSE;
            Count += Value;
        }

        if (Distance > Context->HistorySize)
            return FALSE;
        Source = (Context->Index + Context->HistorySize - Distance) % Context->HistorySize;
        for (ULONG i = 0; i < Count; i++)
        {
            if (!RdpRdp8Emit(Context, Output, &Produced, Context->History[Source]))
                return FALSE;
            Source = (Source + 1) % Context->HistorySize;
        }
    }

    return TRUE;
}

BOOL
RdpRdp8Decompress(
    _Inout_ PRDP8_CONTEXT Context,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size,
    _Inout_ PRDP_WRITER Output)
{
    RDP_READER Reader;
    ULONG Start = Output->Size;
    ULONG Total;
    ULONG SegmentSize;
    USHORT Segments;

    if (Size < 1)
        return FALSE;

    if (Data[0] == RDP8_SEGMENTED_SINGLE)
        return RdpRdp8Segment(Context, Data + 1, Size - 1, Output);

    if (Data[0] != RDP8_SEGMENTED_MULTIPART)
        return FALSE;

    RdpReaderInit(&Reader, Data + 1, Size - 1);
    Segments = RdpRead16(&Reader);
    Total = RdpRead32(&Reader);
    if (Reader.Error)
        return FALSE;

    for (ULONG i = 0; i < Segments; i++)
    {
        SegmentSize = RdpRead32(&Reader);
        if (Reader.Error || SegmentSize > RdpReaderRemaining(&Reader))
            return FALSE;
        if (!RdpRdp8Segment(Context, RdpReadPointer(&Reader, SegmentSize), SegmentSize, Output))
            return FALSE;
    }

    return Output->Size - Start == Total;
}
