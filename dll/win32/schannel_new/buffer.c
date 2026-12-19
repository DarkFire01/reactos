/*
 * PROJECT:     ReactOS Schannel
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Byte buffer writer and bounds checked reader
 */

#include "schanp.h"

BOOLEAN
SchanBufReserve(
    _Inout_ PSCHAN_BUF Buf,
    _In_ SIZE_T Extra)
{
    SIZE_T Want;
    PBYTE Data;

    if (Buf->Length + Extra <= Buf->Capacity)
        return TRUE;

    Want = Buf->Capacity ? Buf->Capacity : 256;
    while (Want < Buf->Length + Extra)
        Want *= 2;

    if (Buf->Data)
        Data = HeapReAlloc(GetProcessHeap(), 0, Buf->Data, Want);
    else
        Data = HeapAlloc(GetProcessHeap(), 0, Want);
    if (!Data)
        return FALSE;

    Buf->Data = Data;
    Buf->Capacity = Want;
    return TRUE;
}

BOOLEAN
SchanBufAppend(
    _Inout_ PSCHAN_BUF Buf,
    _In_reads_bytes_opt_(Size) const VOID *Data,
    _In_ SIZE_T Size)
{
    if (!SchanBufReserve(Buf, Size))
        return FALSE;
    if (Size)
        CopyMemory(Buf->Data + Buf->Length, Data, Size);
    Buf->Length += Size;
    return TRUE;
}

BOOLEAN
SchanBufPut8(
    _Inout_ PSCHAN_BUF Buf,
    _In_ ULONG Value)
{
    BYTE Byte = (BYTE)Value;

    return SchanBufAppend(Buf, &Byte, 1);
}

BOOLEAN
SchanBufPut16(
    _Inout_ PSCHAN_BUF Buf,
    _In_ ULONG Value)
{
    BYTE Bytes[2];

    Bytes[0] = (BYTE)(Value >> 8);
    Bytes[1] = (BYTE)Value;
    return SchanBufAppend(Buf, Bytes, sizeof(Bytes));
}

BOOLEAN
SchanBufPut24(
    _Inout_ PSCHAN_BUF Buf,
    _In_ ULONG Value)
{
    BYTE Bytes[3];

    Bytes[0] = (BYTE)(Value >> 16);
    Bytes[1] = (BYTE)(Value >> 8);
    Bytes[2] = (BYTE)Value;
    return SchanBufAppend(Buf, Bytes, sizeof(Bytes));
}

VOID
SchanBufPatch16(
    _Inout_ PSCHAN_BUF Buf,
    _In_ SIZE_T Offset,
    _In_ ULONG Value)
{
    Buf->Data[Offset] = (BYTE)(Value >> 8);
    Buf->Data[Offset + 1] = (BYTE)Value;
}

VOID
SchanBufPatch24(
    _Inout_ PSCHAN_BUF Buf,
    _In_ SIZE_T Offset,
    _In_ ULONG Value)
{
    Buf->Data[Offset] = (BYTE)(Value >> 16);
    Buf->Data[Offset + 1] = (BYTE)(Value >> 8);
    Buf->Data[Offset + 2] = (BYTE)Value;
}

VOID
SchanBufConsume(
    _Inout_ PSCHAN_BUF Buf,
    _In_ SIZE_T Size)
{
    if (Size >= Buf->Length)
    {
        Buf->Length = 0;
        return;
    }
    MoveMemory(Buf->Data, Buf->Data + Size, Buf->Length - Size);
    Buf->Length -= Size;
}

VOID
SchanBufFree(
    _Inout_ PSCHAN_BUF Buf)
{
    if (Buf->Data)
    {
        SecureZeroMemory(Buf->Data, Buf->Capacity);
        HeapFree(GetProcessHeap(), 0, Buf->Data);
    }
    Buf->Data = NULL;
    Buf->Length = 0;
    Buf->Capacity = 0;
}

VOID
SchanReaderInit(
    _Out_ PSCHAN_READER Reader,
    _In_reads_bytes_(Size) PCBYTE Data,
    _In_ SIZE_T Size)
{
    Reader->Ptr = Data;
    Reader->Left = Size;
}

BOOLEAN
SchanRead8(
    _Inout_ PSCHAN_READER Reader,
    _Out_ PULONG Value)
{
    if (Reader->Left < 1)
        return FALSE;
    *Value = Reader->Ptr[0];
    Reader->Ptr++;
    Reader->Left -= 1;
    return TRUE;
}

BOOLEAN
SchanRead16(
    _Inout_ PSCHAN_READER Reader,
    _Out_ PULONG Value)
{
    if (Reader->Left < 2)
        return FALSE;
    *Value = ((ULONG)Reader->Ptr[0] << 8) | Reader->Ptr[1];
    Reader->Ptr += 2;
    Reader->Left -= 2;
    return TRUE;
}

BOOLEAN
SchanRead24(
    _Inout_ PSCHAN_READER Reader,
    _Out_ PULONG Value)
{
    if (Reader->Left < 3)
        return FALSE;
    *Value = ((ULONG)Reader->Ptr[0] << 16) | ((ULONG)Reader->Ptr[1] << 8) | Reader->Ptr[2];
    Reader->Ptr += 3;
    Reader->Left -= 3;
    return TRUE;
}

BOOLEAN
SchanReadBytes(
    _Inout_ PSCHAN_READER Reader,
    _In_ SIZE_T Size,
    _Out_ PCBYTE *Data)
{
    if (Reader->Left < Size)
        return FALSE;
    *Data = Reader->Ptr;
    Reader->Ptr += Size;
    Reader->Left -= Size;
    return TRUE;
}

BOOLEAN
SchanReadVector(
    _Inout_ PSCHAN_READER Reader,
    _In_ ULONG LengthBytes,
    _Out_ PSCHAN_READER Inner)
{
    ULONG Length;
    PCBYTE Data;
    BOOLEAN Ok;

    switch (LengthBytes)
    {
        case 1:
            Ok = SchanRead8(Reader, &Length);
            break;
        case 2:
            Ok = SchanRead16(Reader, &Length);
            break;
        default:
            Ok = SchanRead24(Reader, &Length);
            break;
    }

    if (!Ok || !SchanReadBytes(Reader, Length, &Data))
        return FALSE;

    SchanReaderInit(Inner, Data, Length);
    return TRUE;
}
