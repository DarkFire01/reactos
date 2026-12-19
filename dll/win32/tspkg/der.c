/*
 * PROJECT:     ReactOS TS Service Security Package
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     DER coding of the CredSSP messages (MS-CSSP 2.2.1)
 */

#include "tspkg.h"

#define DER_INTEGER         0x02
#define DER_OCTET_STRING    0x04
#define DER_SEQUENCE        0x30
#define DER_CONTEXT(n)      (0xA0 | (n))

typedef struct _TSP_DER_READER
{
    PUCHAR Data;
    ULONG Length;
    ULONG Offset;
} TSP_DER_READER, *PTSP_DER_READER;


/* READING *****************************************************************/

static
VOID
TspDerInit(
    _Out_ PTSP_DER_READER Reader,
    _In_reads_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length)
{
    Reader->Data = Data;
    Reader->Length = Length;
    Reader->Offset = 0;
}


static
BOOLEAN
TspDerAtEnd(
    _In_ PTSP_DER_READER Reader)
{
    return Reader->Offset >= Reader->Length;
}


/* Reads one tag and length; the reader then sits on the contents */
static
BOOLEAN
TspDerHeader(
    _Inout_ PTSP_DER_READER Reader,
    _Out_ PUCHAR Tag,
    _Out_ PULONG Length)
{
    ULONG Remaining = Reader->Length - Reader->Offset;
    ULONG Value;
    ULONG Count;
    UCHAR First;

    if (Reader->Offset >= Reader->Length || Remaining < 2)
        return FALSE;

    *Tag = Reader->Data[Reader->Offset++];
    First = Reader->Data[Reader->Offset++];
    Remaining -= 2;

    if (First < 0x80)
    {
        Value = First;
    }
    else
    {
        Count = First & 0x7F;
        if (Count == 0 || Count > 4 || Count > Remaining)
            return FALSE;

        Value = 0;
        while (Count-- != 0)
        {
            Value = (Value << 8) | Reader->Data[Reader->Offset++];
            Remaining--;
        }
    }

    if (Value > Remaining)
        return FALSE;

    *Length = Value;
    return TRUE;
}


/* Takes the next element, which must carry Tag, as a nested reader */
static
BOOLEAN
TspDerEnter(
    _Inout_ PTSP_DER_READER Reader,
    _In_ UCHAR Tag,
    _Out_ PTSP_DER_READER Inner)
{
    ULONG Length;
    UCHAR Found;

    if (!TspDerHeader(Reader, &Found, &Length) || Found != Tag)
        return FALSE;

    TspDerInit(Inner, Reader->Data + Reader->Offset, Length);
    Reader->Offset += Length;
    return TRUE;
}


static
BOOLEAN
TspDerPeekTag(
    _In_ PTSP_DER_READER Reader,
    _Out_ PUCHAR Tag)
{
    if (TspDerAtEnd(Reader))
        return FALSE;

    *Tag = Reader->Data[Reader->Offset];
    return TRUE;
}


static
BOOLEAN
TspDerOctets(
    _Inout_ PTSP_DER_READER Reader,
    _Out_ PTSP_BLOB Blob)
{
    TSP_DER_READER Inner;

    if (!TspDerEnter(Reader, DER_OCTET_STRING, &Inner))
        return FALSE;

    Blob->Data = Inner.Data;
    Blob->Length = Inner.Length;
    return TRUE;
}


static
BOOLEAN
TspDerInteger(
    _Inout_ PTSP_DER_READER Reader,
    _Out_ PLONG Value)
{
    TSP_DER_READER Inner;
    ULONG Index;
    LONG Result;

    if (!TspDerEnter(Reader, DER_INTEGER, &Inner) || Inner.Length == 0)
        return FALSE;

    /* A leading zero byte may pad an unsigned 32 bit value */
    if (Inner.Length > 5 || (Inner.Length == 5 && Inner.Data[0] != 0))
        return FALSE;

    Result = (Inner.Data[0] & 0x80) ? -1 : 0;
    for (Index = 0; Index < Inner.Length; Index++)
        Result = (LONG)(((ULONG)Result << 8) | Inner.Data[Index]);

    *Value = Result;
    return TRUE;
}


/* Reads [n] EXPLICIT around an OCTET STRING */
static
BOOLEAN
TspDerTaggedOctets(
    _Inout_ PTSP_DER_READER Reader,
    _In_ UCHAR Number,
    _Out_ PTSP_BLOB Blob)
{
    TSP_DER_READER Field;

    return TspDerEnter(Reader, DER_CONTEXT(Number), &Field) &&
           TspDerOctets(&Field, Blob);
}


static
BOOLEAN
TspDerTaggedInteger(
    _Inout_ PTSP_DER_READER Reader,
    _In_ UCHAR Number,
    _Out_ PLONG Value)
{
    TSP_DER_READER Field;

    return TspDerEnter(Reader, DER_CONTEXT(Number), &Field) &&
           TspDerInteger(&Field, Value);
}


/**
 * @brief Decodes a TSRequest. Blobs point into the input.
 */
BOOLEAN
TspDecodeRequest(
    _In_reads_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length,
    _Out_ PTSP_REQUEST Request)
{
    TSP_DER_READER Reader;
    TSP_DER_READER Body;
    TSP_DER_READER Field;
    TSP_DER_READER List;
    TSP_DER_READER Item;
    LONG Value;
    UCHAR Tag;

    RtlZeroMemory(Request, sizeof(*Request));

    TspDerInit(&Reader, Data, Length);
    if (!TspDerEnter(&Reader, DER_SEQUENCE, &Body))
        return FALSE;

    if (!TspDerTaggedInteger(&Body, 0, &Value) || Value < 0)
        return FALSE;
    Request->Version = (ULONG)Value;

    while (TspDerPeekTag(&Body, &Tag))
    {
        switch (Tag)
        {
            case DER_CONTEXT(1):
                if (!TspDerEnter(&Body, Tag, &Field) ||
                    !TspDerEnter(&Field, DER_SEQUENCE, &List))
                {
                    return FALSE;
                }

                while (!TspDerAtEnd(&List))
                {
                    if (Request->TokenCount >= TSP_MAX_NEGO_TOKENS ||
                        !TspDerEnter(&List, DER_SEQUENCE, &Item) ||
                        !TspDerTaggedOctets(&Item, 0, &Request->Tokens[Request->TokenCount]))
                    {
                        return FALSE;
                    }
                    Request->TokenCount++;
                }

                if (Request->TokenCount == 0)
                    return FALSE;
                Request->Present |= TSP_FIELD_NEGO_TOKENS;
                break;

            case DER_CONTEXT(2):
                if (!TspDerTaggedOctets(&Body, 2, &Request->AuthInfo))
                    return FALSE;
                Request->Present |= TSP_FIELD_AUTH_INFO;
                break;

            case DER_CONTEXT(3):
                if (!TspDerTaggedOctets(&Body, 3, &Request->PubKeyAuth))
                    return FALSE;
                Request->Present |= TSP_FIELD_PUB_KEY_AUTH;
                break;

            case DER_CONTEXT(4):
                if (!TspDerTaggedInteger(&Body, 4, &Request->ErrorCode))
                    return FALSE;
                Request->Present |= TSP_FIELD_ERROR_CODE;
                break;

            case DER_CONTEXT(5):
                if (!TspDerTaggedOctets(&Body, 5, &Request->ClientNonce))
                    return FALSE;
                Request->Present |= TSP_FIELD_CLIENT_NONCE;
                break;

            default:
                /* Fields of later protocol versions */
                if (!TspDerEnter(&Body, Tag, &Field))
                    return FALSE;
                break;
        }
    }

    return TRUE;
}


/**
 * @brief Decodes TSCredentials.
 */
BOOLEAN
TspDecodeCredentials(
    _In_reads_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length,
    _Out_ PLONG CredType,
    _Out_ PTSP_BLOB Credentials)
{
    TSP_DER_READER Reader;
    TSP_DER_READER Body;

    TspDerInit(&Reader, Data, Length);
    return TspDerEnter(&Reader, DER_SEQUENCE, &Body) &&
           TspDerTaggedInteger(&Body, 0, CredType) &&
           TspDerTaggedOctets(&Body, 1, Credentials);
}


/**
 * @brief Decodes TSPasswordCreds.
 */
BOOLEAN
TspDecodePasswordCreds(
    _In_reads_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length,
    _Out_ PTSP_PASSWORD_CREDS Creds)
{
    TSP_DER_READER Reader;
    TSP_DER_READER Body;

    RtlZeroMemory(Creds, sizeof(*Creds));

    TspDerInit(&Reader, Data, Length);
    return TspDerEnter(&Reader, DER_SEQUENCE, &Body) &&
           TspDerTaggedOctets(&Body, 0, &Creds->DomainName) &&
           TspDerTaggedOctets(&Body, 1, &Creds->UserName) &&
           TspDerTaggedOctets(&Body, 2, &Creds->Password);
}


/* WRITING *****************************************************************/

static
BOOLEAN
TspDerReserve(
    _Inout_ PTSP_DER_WRITER Writer,
    _In_ ULONG Extra)
{
    PUCHAR Data;
    ULONG Capacity;

    if (Writer->Failed)
        return FALSE;

    if (Extra > MAXULONG - Writer->Length)
    {
        Writer->Failed = TRUE;
        return FALSE;
    }

    if (Writer->Length + Extra <= Writer->Capacity)
        return TRUE;

    Capacity = max(Writer->Capacity * 2, Writer->Length + Extra + 64);
    Data = TspAlloc(Capacity);
    if (Data == NULL)
    {
        Writer->Failed = TRUE;
        return FALSE;
    }

    if (Writer->Data != NULL)
    {
        RtlCopyMemory(Data, Writer->Data, Writer->Length);
        RtlSecureZeroMemory(Writer->Data, Writer->Capacity);
        TspFree(Writer->Data);
    }

    Writer->Data = Data;
    Writer->Capacity = Capacity;
    return TRUE;
}


static
VOID
TspDerAppend(
    _Inout_ PTSP_DER_WRITER Writer,
    _In_reads_bytes_opt_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    if (!TspDerReserve(Writer, Length))
        return;

    if (Length != 0)
        RtlCopyMemory(Writer->Data + Writer->Length, Data, Length);
    Writer->Length += Length;
}


/* Writes a tag and returns where the contents start */
static
ULONG
TspDerBegin(
    _Inout_ PTSP_DER_WRITER Writer,
    _In_ UCHAR Tag)
{
    TspDerAppend(Writer, &Tag, sizeof(Tag));
    return Writer->Length;
}


/* Inserts the length of everything written since TspDerBegin */
static
VOID
TspDerEnd(
    _Inout_ PTSP_DER_WRITER Writer,
    _In_ ULONG Start)
{
    UCHAR Encoded[5];
    ULONG Content;
    ULONG Size;
    ULONG Index;

    if (Writer->Failed)
        return;

    Content = Writer->Length - Start;
    if (Content < 0x80)
    {
        Encoded[0] = (UCHAR)Content;
        Size = 1;
    }
    else
    {
        Size = (Content > 0xFFFFFF) ? 4 : (Content > 0xFFFF) ? 3 : (Content > 0xFF) ? 2 : 1;
        Encoded[0] = (UCHAR)(0x80 | Size);
        for (Index = 0; Index < Size; Index++)
            Encoded[Size - Index] = (UCHAR)(Content >> (8 * Index));
        Size++;
    }

    if (!TspDerReserve(Writer, Size))
        return;

    RtlMoveMemory(Writer->Data + Start + Size, Writer->Data + Start, Content);
    RtlCopyMemory(Writer->Data + Start, Encoded, Size);
    Writer->Length += Size;
}


static
VOID
TspDerPutOctets(
    _Inout_ PTSP_DER_WRITER Writer,
    _In_ UCHAR Number,
    _In_ PTSP_BLOB Blob)
{
    ULONG Field = TspDerBegin(Writer, DER_CONTEXT(Number));
    ULONG Octets = TspDerBegin(Writer, DER_OCTET_STRING);

    TspDerAppend(Writer, Blob->Data, Blob->Length);
    TspDerEnd(Writer, Octets);
    TspDerEnd(Writer, Field);
}


/* Shortest two's complement form */
static
VOID
TspDerPutInteger(
    _Inout_ PTSP_DER_WRITER Writer,
    _In_ UCHAR Number,
    _In_ LONG Value)
{
    ULONG Field = TspDerBegin(Writer, DER_CONTEXT(Number));
    ULONG Integer = TspDerBegin(Writer, DER_INTEGER);
    UCHAR Bytes[4];
    ULONG First = 0;

    Bytes[0] = (UCHAR)((ULONG)Value >> 24);
    Bytes[1] = (UCHAR)((ULONG)Value >> 16);
    Bytes[2] = (UCHAR)((ULONG)Value >> 8);
    Bytes[3] = (UCHAR)Value;

    while (First < 3 &&
           ((Bytes[First] == 0x00 && !(Bytes[First + 1] & 0x80)) ||
            (Bytes[First] == 0xFF && (Bytes[First + 1] & 0x80))))
    {
        First++;
    }

    TspDerAppend(Writer, &Bytes[First], sizeof(Bytes) - First);
    TspDerEnd(Writer, Integer);
    TspDerEnd(Writer, Field);
}


/**
 * @brief Encodes a TSRequest from the fields marked in Present.
 */
BOOLEAN
TspEncodeRequest(
    _In_ PTSP_REQUEST Request,
    _Out_ PTSP_DER_WRITER Writer)
{
    ULONG Body;
    ULONG Field;
    ULONG List;
    ULONG Item;
    ULONG Index;

    RtlZeroMemory(Writer, sizeof(*Writer));

    Body = TspDerBegin(Writer, DER_SEQUENCE);
    TspDerPutInteger(Writer, 0, (LONG)Request->Version);

    if (Request->Present & TSP_FIELD_NEGO_TOKENS)
    {
        Field = TspDerBegin(Writer, DER_CONTEXT(1));
        List = TspDerBegin(Writer, DER_SEQUENCE);
        for (Index = 0; Index < Request->TokenCount; Index++)
        {
            Item = TspDerBegin(Writer, DER_SEQUENCE);
            TspDerPutOctets(Writer, 0, &Request->Tokens[Index]);
            TspDerEnd(Writer, Item);
        }
        TspDerEnd(Writer, List);
        TspDerEnd(Writer, Field);
    }

    if (Request->Present & TSP_FIELD_AUTH_INFO)
        TspDerPutOctets(Writer, 2, &Request->AuthInfo);

    if (Request->Present & TSP_FIELD_PUB_KEY_AUTH)
        TspDerPutOctets(Writer, 3, &Request->PubKeyAuth);

    if (Request->Present & TSP_FIELD_ERROR_CODE)
        TspDerPutInteger(Writer, 4, Request->ErrorCode);

    if (Request->Present & TSP_FIELD_CLIENT_NONCE)
        TspDerPutOctets(Writer, 5, &Request->ClientNonce);

    TspDerEnd(Writer, Body);

    if (Writer->Failed)
    {
        TspFreeWriter(Writer);
        return FALSE;
    }

    return TRUE;
}


/**
 * @brief Encodes TSCredentials around already encoded credentials.
 */
BOOLEAN
TspEncodeCredentials(
    _In_ LONG CredType,
    _In_ PTSP_BLOB Credentials,
    _Out_ PTSP_DER_WRITER Writer)
{
    ULONG Body;

    RtlZeroMemory(Writer, sizeof(*Writer));

    Body = TspDerBegin(Writer, DER_SEQUENCE);
    TspDerPutInteger(Writer, 0, CredType);
    TspDerPutOctets(Writer, 1, Credentials);
    TspDerEnd(Writer, Body);

    if (Writer->Failed)
    {
        TspFreeWriter(Writer);
        return FALSE;
    }

    return TRUE;
}


/**
 * @brief Encodes TSPasswordCreds. Empty strings stay present.
 */
BOOLEAN
TspEncodePasswordCreds(
    _In_ PTSP_PASSWORD_CREDS Creds,
    _Out_ PTSP_DER_WRITER Writer)
{
    ULONG Body;

    RtlZeroMemory(Writer, sizeof(*Writer));

    Body = TspDerBegin(Writer, DER_SEQUENCE);
    TspDerPutOctets(Writer, 0, &Creds->DomainName);
    TspDerPutOctets(Writer, 1, &Creds->UserName);
    TspDerPutOctets(Writer, 2, &Creds->Password);
    TspDerEnd(Writer, Body);

    if (Writer->Failed)
    {
        TspFreeWriter(Writer);
        return FALSE;
    }

    return TRUE;
}


VOID
TspFreeWriter(
    _Inout_ PTSP_DER_WRITER Writer)
{
    if (Writer->Data != NULL)
    {
        RtlSecureZeroMemory(Writer->Data, Writer->Capacity);
        TspFree(Writer->Data);
    }

    RtlZeroMemory(Writer, sizeof(*Writer));
}
