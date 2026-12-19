/*
 * PROJECT:     ReactOS Kerberos Security Package
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Minimal DER reader and writer for Kerberos messages
 */

#include "kerbp.h"

/* READER *******************************************************************/

VOID
KrbDerInit(
    _Out_ PKRB_DER Reader,
    _In_ const KRB_DATA *Data)
{
    Reader->Ptr = Data->Data;
    Reader->Left = Data->Data ? Data->Length : 0;
}


/* Splits off the next TLV, leaving the reader past it */
static
BOOLEAN
KrbDerNext(
    _Inout_ PKRB_DER Reader,
    _Out_ PUCHAR Tag,
    _Out_ PKRB_DER Content,
    _Out_opt_ PKRB_DATA Whole)
{
    const UCHAR *Start = Reader->Ptr;
    ULONG Header = 2;
    ULONG Length;

    if (Reader->Left < 2)
        return FALSE;

    *Tag = Start[0];
    Length = Start[1];

    /* Multi byte tags never show up in Kerberos */
    if ((*Tag & 0x1F) == 0x1F)
        return FALSE;

    if (Length & 0x80)
    {
        ULONG Count = Length & 0x7F;
        ULONG Index;

        if (Count == 0 || Count > 4 || Reader->Left < 2 + Count)
            return FALSE;

        Length = 0;
        for (Index = 0; Index < Count; Index++)
            Length = (Length << 8) | Start[2 + Index];
        Header += Count;
    }

    if (Length > Reader->Left - Header)
        return FALSE;

    Content->Ptr = Start + Header;
    Content->Left = Length;

    if (Whole != NULL)
    {
        Whole->Data = (PUCHAR)Start;
        Whole->Length = Header + Length;
    }

    Reader->Ptr += Header + Length;
    Reader->Left -= Header + Length;
    return TRUE;
}


BOOLEAN
KrbDerRead(
    _Inout_ PKRB_DER Reader,
    _In_ UCHAR Tag,
    _Out_ PKRB_DER Content,
    _Out_opt_ PKRB_DATA Whole)
{
    KRB_DER Saved = *Reader;
    UCHAR Found;

    if (!KrbDerNext(Reader, &Found, Content, Whole))
        return FALSE;

    if (Found != Tag)
    {
        *Reader = Saved;
        return FALSE;
    }

    return TRUE;
}


BOOLEAN
KrbDerPeek(
    _In_ const KRB_DER *Reader,
    _In_ UCHAR Tag)
{
    return Reader->Left != 0 && Reader->Ptr[0] == Tag;
}


BOOLEAN
KrbDerSkip(
    _Inout_ PKRB_DER Reader)
{
    KRB_DER Content;
    UCHAR Tag;

    return KrbDerNext(Reader, &Tag, &Content, NULL);
}


BOOLEAN
KrbDerField(
    _Inout_ PKRB_DER Reader,
    _In_ ULONG Number,
    _Out_ PKRB_DER Content)
{
    return KrbDerRead(Reader, DER_CONTEXT(Number), Content, NULL);
}


BOOLEAN
KrbDerInt(
    _Inout_ PKRB_DER Reader,
    _Out_ PLONGLONG Value)
{
    KRB_DER Content;
    LONGLONG Result;
    ULONG Index;

    if (!KrbDerRead(Reader, DER_INTEGER, &Content, NULL))
        return FALSE;
    if (Content.Left == 0 || Content.Left > 8)
        return FALSE;

    Result = (Content.Ptr[0] & 0x80) ? -1 : 0;
    for (Index = 0; Index < Content.Left; Index++)
        Result = (LONGLONG)(((ULONGLONG)Result << 8) | Content.Ptr[Index]);

    *Value = Result;
    return TRUE;
}


BOOLEAN
KrbDerOctets(
    _Inout_ PKRB_DER Reader,
    _Out_ PKRB_DATA Value)
{
    KRB_DER Content;

    if (!KrbDerRead(Reader, DER_OCTET_STRING, &Content, NULL))
        return FALSE;

    Value->Data = (PUCHAR)Content.Ptr;
    Value->Length = Content.Left;
    return TRUE;
}


BOOLEAN
KrbDerString(
    _Inout_ PKRB_DER Reader,
    _Out_ PKRB_DATA Value)
{
    KRB_DER Content;
    UCHAR Tag;

    if (Reader->Left == 0)
        return FALSE;

    Tag = Reader->Ptr[0];
    if (Tag != DER_GENERAL_STRING && Tag != DER_UTF8_STRING && Tag != DER_IA5_STRING &&
        Tag != DER_OCTET_STRING)
    {
        return FALSE;
    }

    if (!KrbDerRead(Reader, Tag, &Content, NULL))
        return FALSE;

    Value->Data = (PUCHAR)Content.Ptr;
    Value->Length = Content.Left;
    return TRUE;
}


static
BOOLEAN
KrbDerDigits(
    _In_reads_(Count) const UCHAR *Text,
    _In_ ULONG Count,
    _Out_ PUSHORT Value)
{
    USHORT Result = 0;
    ULONG Index;

    for (Index = 0; Index < Count; Index++)
    {
        if (Text[Index] < '0' || Text[Index] > '9')
            return FALSE;
        Result = Result * 10 + (Text[Index] - '0');
    }

    *Value = Result;
    return TRUE;
}


BOOLEAN
KrbDerTime(
    _Inout_ PKRB_DER Reader,
    _Out_ PLARGE_INTEGER Time)
{
    TIME_FIELDS Fields;
    KRB_DER Content;
    const UCHAR *Text;

    if (!KrbDerRead(Reader, DER_GENERALIZED_TIME, &Content, NULL))
        return FALSE;

    /* KerberosTime is always YYYYMMDDHHMMSSZ, fractions are tolerated */
    if (Content.Left < 15 || Content.Ptr[Content.Left - 1] != 'Z')
        return FALSE;

    Text = Content.Ptr;
    RtlZeroMemory(&Fields, sizeof(Fields));
    if (!KrbDerDigits(Text, 4, (PUSHORT)&Fields.Year) ||
        !KrbDerDigits(Text + 4, 2, (PUSHORT)&Fields.Month) ||
        !KrbDerDigits(Text + 6, 2, (PUSHORT)&Fields.Day) ||
        !KrbDerDigits(Text + 8, 2, (PUSHORT)&Fields.Hour) ||
        !KrbDerDigits(Text + 10, 2, (PUSHORT)&Fields.Minute) ||
        !KrbDerDigits(Text + 12, 2, (PUSHORT)&Fields.Second))
    {
        return FALSE;
    }

    /* Far future times do not fit a FILETIME the RTL accepts */
    if (Fields.Year >= 30000 || !RtlTimeFieldsToTime(&Fields, Time))
        Time->QuadPart = KRB_NEVER_EXPIRES;

    return TRUE;
}


BOOLEAN
KrbDerBits(
    _Inout_ PKRB_DER Reader,
    _Out_ PULONG Flags)
{
    KRB_DER Content;
    ULONG Result = 0;
    ULONG Index;

    if (!KrbDerRead(Reader, DER_BIT_STRING, &Content, NULL))
        return FALSE;
    if (Content.Left == 0)
        return FALSE;

    /* The first content byte counts unused bits, the flags follow MSB first */
    for (Index = 1; Index < 5; Index++)
    {
        Result <<= 8;
        if (Index < Content.Left)
            Result |= Content.Ptr[Index];
    }

    *Flags = Result;
    return TRUE;
}


BOOLEAN
KrbDerBool(
    _Inout_ PKRB_DER Reader,
    _Out_ PBOOLEAN Value)
{
    KRB_DER Content;

    if (!KrbDerRead(Reader, DER_BOOLEAN, &Content, NULL) || Content.Left != 1)
        return FALSE;

    *Value = Content.Ptr[0] != 0;
    return TRUE;
}


BOOLEAN
KrbDerFieldInt(
    _Inout_ PKRB_DER Reader,
    _In_ ULONG Number,
    _Out_ PLONGLONG Value)
{
    KRB_DER Field;

    return KrbDerField(Reader, Number, &Field) && KrbDerInt(&Field, Value);
}


BOOLEAN
KrbDerFieldOctets(
    _Inout_ PKRB_DER Reader,
    _In_ ULONG Number,
    _Out_ PKRB_DATA Value)
{
    KRB_DER Field;

    return KrbDerField(Reader, Number, &Field) && KrbDerOctets(&Field, Value);
}


BOOLEAN
KrbDerFieldString(
    _Inout_ PKRB_DER Reader,
    _In_ ULONG Number,
    _Out_ PKRB_DATA Value)
{
    KRB_DER Field;

    return KrbDerField(Reader, Number, &Field) && KrbDerString(&Field, Value);
}


BOOLEAN
KrbDerFieldTime(
    _Inout_ PKRB_DER Reader,
    _In_ ULONG Number,
    _Out_ PLARGE_INTEGER Time)
{
    KRB_DER Field;

    return KrbDerField(Reader, Number, &Field) && KrbDerTime(&Field, Time);
}


BOOLEAN
KrbDerFieldBits(
    _Inout_ PKRB_DER Reader,
    _In_ ULONG Number,
    _Out_ PULONG Flags)
{
    KRB_DER Field;

    return KrbDerField(Reader, Number, &Field) && KrbDerBits(&Field, Flags);
}


/* WRITER *******************************************************************/

VOID
KrbDerwInit(
    _Out_ PKRB_DERW Writer)
{
    RtlZeroMemory(Writer, sizeof(*Writer));
}


static
BOOLEAN
KrbDerwReserve(
    _Inout_ PKRB_DERW Writer,
    _In_ ULONG Extra)
{
    PUCHAR Grown;
    ULONG Capacity;

    if (Writer->Failed)
        return FALSE;

    if (Writer->Length + Extra <= Writer->Capacity)
        return TRUE;

    Capacity = max(Writer->Capacity * 2, Writer->Length + Extra + 256);
    Grown = KrbAlloc(Capacity);
    if (Grown == NULL)
    {
        Writer->Failed = TRUE;
        return FALSE;
    }

    if (Writer->Buffer != NULL)
    {
        RtlCopyMemory(Grown, Writer->Buffer, Writer->Length);
        RtlSecureZeroMemory(Writer->Buffer, Writer->Capacity);
        KrbFree(Writer->Buffer);
    }

    Writer->Buffer = Grown;
    Writer->Capacity = Capacity;
    return TRUE;
}


VOID
KrbDerwRaw(
    _Inout_ PKRB_DERW Writer,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    if (!KrbDerwReserve(Writer, Length))
        return;

    if (Length != 0)
        RtlCopyMemory(Writer->Buffer + Writer->Length, Data, Length);
    Writer->Length += Length;
}


/* Writes the tag and one length byte that KrbDerwClose fixes up */
VOID
KrbDerwOpen(
    _Inout_ PKRB_DERW Writer,
    _In_ UCHAR Tag)
{
    UCHAR Header[2];

    if (Writer->Depth >= ARRAYSIZE(Writer->Open))
    {
        Writer->Failed = TRUE;
        return;
    }

    Header[0] = Tag;
    Header[1] = 0;
    KrbDerwRaw(Writer, Header, sizeof(Header));
    if (Writer->Failed)
        return;

    Writer->Open[Writer->Depth++] = Writer->Length;
}


VOID
KrbDerwClose(
    _Inout_ PKRB_DERW Writer)
{
    ULONG Start;
    ULONG Length;
    ULONG Extra = 0;
    ULONG Index;

    if (Writer->Failed || Writer->Depth == 0)
    {
        Writer->Failed = TRUE;
        return;
    }

    Start = Writer->Open[--Writer->Depth];
    Length = Writer->Length - Start;

    if (Length < 0x80)
    {
        Writer->Buffer[Start - 1] = (UCHAR)Length;
        return;
    }

    for (Index = Length; Index != 0; Index >>= 8)
        Extra++;

    if (!KrbDerwReserve(Writer, Extra))
        return;

    RtlMoveMemory(Writer->Buffer + Start + Extra, Writer->Buffer + Start, Length);
    Writer->Buffer[Start - 1] = (UCHAR)(0x80 | Extra);
    for (Index = 0; Index < Extra; Index++)
        Writer->Buffer[Start + Index] = (UCHAR)(Length >> (8 * (Extra - 1 - Index)));
    Writer->Length += Extra;
}


VOID
KrbDerwTlv(
    _Inout_ PKRB_DERW Writer,
    _In_ UCHAR Tag,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    KrbDerwOpen(Writer, Tag);
    KrbDerwRaw(Writer, Data, Length);
    KrbDerwClose(Writer);
}


VOID
KrbDerwInt(
    _Inout_ PKRB_DERW Writer,
    _In_ LONGLONG Value)
{
    UCHAR Bytes[9];
    ULONG Count = 8;
    ULONG Index;

    for (Index = 0; Index < 8; Index++)
        Bytes[Index] = (UCHAR)((ULONGLONG)Value >> (8 * (7 - Index)));

    /* Drop leading bytes that only repeat the sign */
    Index = 0;
    while (Count > 1 &&
           ((Bytes[Index] == 0x00 && !(Bytes[Index + 1] & 0x80)) ||
            (Bytes[Index] == 0xFF && (Bytes[Index + 1] & 0x80))))
    {
        Index++;
        Count--;
    }

    KrbDerwTlv(Writer, DER_INTEGER, Bytes + Index, Count);
}


VOID
KrbDerwString(
    _Inout_ PKRB_DERW Writer,
    _In_ const KRB_DATA *Value)
{
    KrbDerwTlv(Writer, DER_GENERAL_STRING, Value->Data, Value->Length);
}


VOID
KrbDerwTime(
    _Inout_ PKRB_DERW Writer,
    _In_ const LARGE_INTEGER *Time)
{
    TIME_FIELDS Fields;
    CHAR Text[16];

    /* Endless times go out the way Windows writes them */
    if (Time->QuadPart <= 0 || Time->QuadPart >= KRB_NEVER_EXPIRES - 1)
    {
        KrbDerwTlv(Writer, DER_GENERALIZED_TIME, "20370913024805Z", 15);
        return;
    }

    RtlTimeToTimeFields((PLARGE_INTEGER)Time, &Fields);
    _snprintf(Text,
              sizeof(Text),
              "%04u%02u%02u%02u%02u%02uZ",
              Fields.Year,
              Fields.Month,
              Fields.Day,
              Fields.Hour,
              Fields.Minute,
              Fields.Second);

    KrbDerwTlv(Writer, DER_GENERALIZED_TIME, Text, 15);
}


VOID
KrbDerwBits(
    _Inout_ PKRB_DERW Writer,
    _In_ ULONG Flags)
{
    UCHAR Bytes[5];

    Bytes[0] = 0;
    Bytes[1] = (UCHAR)(Flags >> 24);
    Bytes[2] = (UCHAR)(Flags >> 16);
    Bytes[3] = (UCHAR)(Flags >> 8);
    Bytes[4] = (UCHAR)Flags;
    KrbDerwTlv(Writer, DER_BIT_STRING, Bytes, sizeof(Bytes));
}


VOID
KrbDerwFieldInt(
    _Inout_ PKRB_DERW Writer,
    _In_ ULONG Number,
    _In_ LONGLONG Value)
{
    KrbDerwOpen(Writer, DER_CONTEXT(Number));
    KrbDerwInt(Writer, Value);
    KrbDerwClose(Writer);
}


VOID
KrbDerwFieldOctets(
    _Inout_ PKRB_DERW Writer,
    _In_ ULONG Number,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    KrbDerwOpen(Writer, DER_CONTEXT(Number));
    KrbDerwTlv(Writer, DER_OCTET_STRING, Data, Length);
    KrbDerwClose(Writer);
}


VOID
KrbDerwFieldString(
    _Inout_ PKRB_DERW Writer,
    _In_ ULONG Number,
    _In_ const KRB_DATA *Value)
{
    KrbDerwOpen(Writer, DER_CONTEXT(Number));
    KrbDerwString(Writer, Value);
    KrbDerwClose(Writer);
}


VOID
KrbDerwFieldTime(
    _Inout_ PKRB_DERW Writer,
    _In_ ULONG Number,
    _In_ const LARGE_INTEGER *Time)
{
    KrbDerwOpen(Writer, DER_CONTEXT(Number));
    KrbDerwTime(Writer, Time);
    KrbDerwClose(Writer);
}


NTSTATUS
KrbDerwFinish(
    _Inout_ PKRB_DERW Writer,
    _Out_ PKRB_DATA Out)
{
    Out->Data = NULL;
    Out->Length = 0;

    if (Writer->Failed || Writer->Depth != 0)
    {
        KrbDerwFree(Writer);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Trim so KrbFreeData wipes exactly what it frees */
    Out->Data = KrbAlloc(Writer->Length);
    if (Out->Data == NULL)
    {
        KrbDerwFree(Writer);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlCopyMemory(Out->Data, Writer->Buffer, Writer->Length);
    Out->Length = Writer->Length;
    KrbDerwFree(Writer);
    return STATUS_SUCCESS;
}


VOID
KrbDerwFree(
    _Inout_ PKRB_DERW Writer)
{
    if (Writer->Buffer != NULL)
    {
        RtlSecureZeroMemory(Writer->Buffer, Writer->Capacity);
        KrbFree(Writer->Buffer);
    }

    RtlZeroMemory(Writer, sizeof(*Writer));
}
