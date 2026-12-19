/*
 * PROJECT:     ReactOS Remote Desktop
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     X.224, MCS, GCC, client info and share PDU codec
 */

#include "rdpwdp.h"

/* Reader */

VOID
RdpReaderInit(
    _Out_ PRDP_READER Reader,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    Reader->Data = Data;
    Reader->Size = Size;
    Reader->Position = 0;
    Reader->Error = FALSE;
}

ULONG
RdpReaderRemaining(
    _In_ const RDP_READER *Reader)
{
    return Reader->Error ? 0 : Reader->Size - Reader->Position;
}

BOOL
RdpReaderCheck(
    _Inout_ PRDP_READER Reader,
    _In_ ULONG Count)
{
    if (Reader->Error || Count > Reader->Size - Reader->Position)
    {
        Reader->Error = TRUE;
        return FALSE;
    }
    return TRUE;
}

BYTE
RdpRead8(
    _Inout_ PRDP_READER Reader)
{
    if (!RdpReaderCheck(Reader, 1))
        return 0;
    return Reader->Data[Reader->Position++];
}

USHORT
RdpRead16(
    _Inout_ PRDP_READER Reader)
{
    USHORT Value;

    if (!RdpReaderCheck(Reader, 2))
        return 0;
    Value = Reader->Data[Reader->Position] | (Reader->Data[Reader->Position + 1] << 8);
    Reader->Position += 2;
    return Value;
}

USHORT
RdpRead16BE(
    _Inout_ PRDP_READER Reader)
{
    USHORT Value;

    if (!RdpReaderCheck(Reader, 2))
        return 0;
    Value = (Reader->Data[Reader->Position] << 8) | Reader->Data[Reader->Position + 1];
    Reader->Position += 2;
    return Value;
}

ULONG
RdpRead32(
    _Inout_ PRDP_READER Reader)
{
    ULONG Value;

    if (!RdpReaderCheck(Reader, 4))
        return 0;
    Value = Reader->Data[Reader->Position] |
            (Reader->Data[Reader->Position + 1] << 8) |
            (Reader->Data[Reader->Position + 2] << 16) |
            ((ULONG)Reader->Data[Reader->Position + 3] << 24);
    Reader->Position += 4;
    return Value;
}

VOID
RdpReadBytes(
    _Inout_ PRDP_READER Reader,
    _Out_writes_bytes_(Count) PVOID Buffer,
    _In_ ULONG Count)
{
    if (!RdpReaderCheck(Reader, Count))
    {
        ZeroMemory(Buffer, Count);
        return;
    }
    CopyMemory(Buffer, Reader->Data + Reader->Position, Count);
    Reader->Position += Count;
}

const BYTE *
RdpReadPointer(
    _Inout_ PRDP_READER Reader,
    _In_ ULONG Count)
{
    const BYTE *Pointer;

    if (!RdpReaderCheck(Reader, Count))
        return NULL;
    Pointer = Reader->Data + Reader->Position;
    Reader->Position += Count;
    return Pointer;
}

VOID
RdpSkip(
    _Inout_ PRDP_READER Reader,
    _In_ ULONG Count)
{
    if (RdpReaderCheck(Reader, Count))
        Reader->Position += Count;
}

/* Writer */

VOID
RdpWriterInit(
    _Out_ PRDP_WRITER Writer)
{
    ZeroMemory(Writer, sizeof(*Writer));
}

VOID
RdpWriterFree(
    _Inout_ PRDP_WRITER Writer)
{
    if (Writer->Data)
        HeapFree(GetProcessHeap(), 0, Writer->Data);
    ZeroMemory(Writer, sizeof(*Writer));
}

BOOL
RdpWriterReserve(
    _Inout_ PRDP_WRITER Writer,
    _In_ ULONG Count)
{
    PBYTE NewData;
    ULONG NewCapacity;

    if (Writer->Error)
        return FALSE;
    if (Writer->Size + Count <= Writer->Capacity)
        return TRUE;

    NewCapacity = max(Writer->Capacity * 2, 256UL);
    while (NewCapacity < Writer->Size + Count)
        NewCapacity *= 2;

    if (Writer->Data)
        NewData = (PBYTE)HeapReAlloc(GetProcessHeap(), 0, Writer->Data, NewCapacity);
    else
        NewData = (PBYTE)HeapAlloc(GetProcessHeap(), 0, NewCapacity);
    if (!NewData)
    {
        Writer->Error = TRUE;
        return FALSE;
    }
    Writer->Data = NewData;
    Writer->Capacity = NewCapacity;
    return TRUE;
}

VOID
RdpWrite8(
    _Inout_ PRDP_WRITER Writer,
    _In_ BYTE Value)
{
    if (RdpWriterReserve(Writer, 1))
        Writer->Data[Writer->Size++] = Value;
}

VOID
RdpWrite16(
    _Inout_ PRDP_WRITER Writer,
    _In_ USHORT Value)
{
    RdpWrite8(Writer, (BYTE)Value);
    RdpWrite8(Writer, (BYTE)(Value >> 8));
}

VOID
RdpWrite16BE(
    _Inout_ PRDP_WRITER Writer,
    _In_ USHORT Value)
{
    RdpWrite8(Writer, (BYTE)(Value >> 8));
    RdpWrite8(Writer, (BYTE)Value);
}

VOID
RdpWrite32(
    _Inout_ PRDP_WRITER Writer,
    _In_ ULONG Value)
{
    RdpWrite16(Writer, (USHORT)Value);
    RdpWrite16(Writer, (USHORT)(Value >> 16));
}

VOID
RdpWriteBytes(
    _Inout_ PRDP_WRITER Writer,
    _In_reads_bytes_(Count) const VOID *Buffer,
    _In_ ULONG Count)
{
    if (Count && RdpWriterReserve(Writer, Count))
    {
        CopyMemory(Writer->Data + Writer->Size, Buffer, Count);
        Writer->Size += Count;
    }
}

VOID
RdpWriteZero(
    _Inout_ PRDP_WRITER Writer,
    _In_ ULONG Count)
{
    if (Count && RdpWriterReserve(Writer, Count))
    {
        ZeroMemory(Writer->Data + Writer->Size, Count);
        Writer->Size += Count;
    }
}

VOID
RdpPatch16(
    _Inout_ PRDP_WRITER Writer,
    _In_ ULONG Offset,
    _In_ USHORT Value)
{
    if (!Writer->Error && Offset + 2 <= Writer->Size)
    {
        Writer->Data[Offset] = (BYTE)Value;
        Writer->Data[Offset + 1] = (BYTE)(Value >> 8);
    }
}

VOID
RdpPatch16BE(
    _Inout_ PRDP_WRITER Writer,
    _In_ ULONG Offset,
    _In_ USHORT Value)
{
    if (!Writer->Error && Offset + 2 <= Writer->Size)
    {
        Writer->Data[Offset] = (BYTE)(Value >> 8);
        Writer->Data[Offset + 1] = (BYTE)Value;
    }
}

VOID
RdpPatch32(
    _Inout_ PRDP_WRITER Writer,
    _In_ ULONG Offset,
    _In_ ULONG Value)
{
    RdpPatch16(Writer, Offset, (USHORT)Value);
    RdpPatch16(Writer, Offset + 2, (USHORT)(Value >> 16));
}

/* X.224 */

BOOL
RdpParseX224Request(
    _In_reads_bytes_(Size) const BYTE *Pdu,
    _In_ ULONG Size,
    _Out_ PRDP_X224_REQUEST Request)
{
    ULONG Position;
    ULONG CookieLength = 0;
    RDP_READER Reader;

    ZeroMemory(Request, sizeof(*Request));

    /* TPKT, LI, CR code, DST-REF, SRC-REF, class */
    if (Size < 11 || Pdu[4] != Size - 5 || (Pdu[5] & 0xF0) != RDP_X224_CONNECTION_REQUEST)
        return FALSE;
    if (Pdu[10] != 0)
        return FALSE;
    Request->SourceReference = (USHORT)((Pdu[8] << 8) | Pdu[9]);
    if (Pdu[4] == 6)
        return TRUE;

    /* A cookie or routing token runs up to CR LF; control bytes end the scan */
    Position = 11;
    for (ULONG i = 11; i + 1 < Size; i++)
    {
        if (Pdu[i] == '\r')
        {
            if (Pdu[i + 1] == '\n')
            {
                if (CookieLength >= 1 && CookieLength <= 128)
                    CopyMemory(Request->Cookie, Pdu + 11, CookieLength);
                Position = i + 2;
            }
            break;
        }
        if (Pdu[i] < 0x20)
            break;
        CookieLength++;
    }

    RdpReaderInit(&Reader, Pdu + Position, Size - Position);
    if (RdpReaderRemaining(&Reader) < 8)
        return TRUE;

    if (Reader.Data[0] != RDP_NEG_TYPE_REQ)
        return TRUE;

    Request->HaveNegotiation = TRUE;
    RdpSkip(&Reader, 1);
    Request->NegotiationFlags = RdpRead8(&Reader);
    if (RdpRead16(&Reader) != 8)
        return FALSE;
    Request->RequestedProtocols = RdpRead32(&Reader);

    if ((Request->NegotiationFlags & RDP_NEG_REQ_CORRELATION) && RdpReaderRemaining(&Reader) >= 36)
    {
        if (RdpRead8(&Reader) == RDP_NEG_TYPE_CORRELATION)
        {
            RdpSkip(&Reader, 1);
            if (RdpRead16(&Reader) == 36)
            {
                RdpReadBytes(&Reader, &Request->CorrelationId, sizeof(Request->CorrelationId));
                Request->HaveCorrelation = TRUE;
            }
        }
    }

    return TRUE;
}

/* Enhanced protocols the server may pick, most preferred first */
static const ULONG RdpEnhancedOrder[] =
{
    RDP_PROTOCOL_RDSTLS,
    RDP_PROTOCOL_HYBRID_EX,
    RDP_PROTOCOL_HYBRID,
    RDP_PROTOCOL_SSL
};

/*
 * Protocol choice of the X.224 confirm. RDP_PROTOCOL_RDP means standard security,
 * RDP_PROTOCOL_NONE a failure with *FailureCode. RDSAAD is never picked.
 */
ULONG
RdpSelectProtocol(
    _In_ ULONG SecurityLevel,
    _In_ const RDP_X224_REQUEST *Request,
    _Out_ PULONG FailureCode)
{
    ULONG Requested = Request->HaveNegotiation ? Request->RequestedProtocols : 0;
    ULONG Allowed;

    *FailureCode = 0;

    switch (SecurityLevel)
    {
        case RDP_WD_SECURITY_RDP:
            if (Requested & (RDP_PROTOCOL_SSL | RDP_PROTOCOL_HYBRID | RDP_PROTOCOL_RDSTLS |
                             RDP_PROTOCOL_HYBRID_EX | RDP_PROTOCOL_RDSAAD))
            {
                *FailureCode = RDP_NEG_FAIL_SSL_NOT_ALLOWED;
                return RDP_PROTOCOL_NONE;
            }
            return RDP_PROTOCOL_RDP;

        case RDP_WD_SECURITY_NEGOTIATE:
        case RDP_WD_SECURITY_SSL:
            Allowed = RDP_PROTOCOL_RDSTLS | RDP_PROTOCOL_HYBRID_EX | RDP_PROTOCOL_HYBRID | RDP_PROTOCOL_SSL;
            break;

        default:
            Allowed = RDP_PROTOCOL_RDSTLS | RDP_PROTOCOL_HYBRID_EX | RDP_PROTOCOL_HYBRID;
            break;
    }

    for (ULONG i = 0; i < _countof(RdpEnhancedOrder); i++)
    {
        if (Requested & Allowed & RdpEnhancedOrder[i])
            return RdpEnhancedOrder[i];
    }

    if (SecurityLevel == RDP_WD_SECURITY_NEGOTIATE)
        return RDP_PROTOCOL_RDP;

    *FailureCode = (SecurityLevel == RDP_WD_SECURITY_SSL) ? RDP_NEG_FAIL_SSL_REQUIRED : RDP_NEG_FAIL_HYBRID_REQUIRED;
    return RDP_PROTOCOL_NONE;
}

VOID
RdpBuildX224Confirm(
    _Inout_ PRDP_WRITER Writer,
    _In_ USHORT DestinationReference,
    _In_ BOOL Negotiated,
    _In_ BYTE Type,
    _In_ BYTE Flags,
    _In_ ULONG Value)
{
    ULONG Length = Negotiated ? 19 : 11;

    RdpWrite8(Writer, RDP_TPKT_VERSION);
    RdpWrite8(Writer, 0);
    RdpWrite16BE(Writer, (USHORT)Length);
    RdpWrite8(Writer, (BYTE)(Length - 5));
    RdpWrite8(Writer, RDP_X224_CONNECTION_CONFIRM);
    RdpWrite16BE(Writer, DestinationReference);
    RdpWrite16BE(Writer, 0x1234);
    RdpWrite8(Writer, 0);
    if (Negotiated)
    {
        RdpWrite8(Writer, Type);
        RdpWrite8(Writer, Flags);
        RdpWrite16(Writer, 8);
        RdpWrite32(Writer, Value);
    }
}

/* BER pieces of the MCS connect PDUs */

static
ULONG
RdpBerReadLength(
    _Inout_ PRDP_READER Reader)
{
    BYTE First = RdpRead8(Reader);
    ULONG Length = 0;

    if (!(First & 0x80))
        return First;

    First &= 0x7F;
    if (First == 0 || First > 4)
    {
        Reader->Error = TRUE;
        return 0;
    }
    while (First--)
        Length = (Length << 8) | RdpRead8(Reader);
    return Length;
}

static
BOOL
RdpBerReadTag(
    _Inout_ PRDP_READER Reader,
    _In_ BYTE Tag,
    _Out_ PULONG Length)
{
    if (RdpRead8(Reader) != Tag)
        return FALSE;
    *Length = RdpBerReadLength(Reader);
    return !Reader->Error && *Length <= RdpReaderRemaining(Reader);
}

static
BOOL
RdpBerReadInteger(
    _Inout_ PRDP_READER Reader,
    _Out_ PULONG Value)
{
    ULONG Length;

    *Value = 0;
    if (!RdpBerReadTag(Reader, 0x02, &Length) || Length == 0 || Length > 4)
        return FALSE;
    while (Length--)
        *Value = (*Value << 8) | RdpRead8(Reader);
    return !Reader->Error;
}

static
BOOL
RdpBerReadDomainParameters(
    _Inout_ PRDP_READER Reader,
    _Out_ PRDP_DOMAIN_PARAMETERS Parameters)
{
    ULONG Length;
    ULONG End;

    if (!RdpBerReadTag(Reader, 0x30, &Length))
        return FALSE;
    End = Reader->Position + Length;

    if (!RdpBerReadInteger(Reader, &Parameters->MaxChannelIds) ||
        !RdpBerReadInteger(Reader, &Parameters->MaxUserIds) ||
        !RdpBerReadInteger(Reader, &Parameters->MaxTokenIds) ||
        !RdpBerReadInteger(Reader, &Parameters->NumPriorities) ||
        !RdpBerReadInteger(Reader, &Parameters->MinThroughput) ||
        !RdpBerReadInteger(Reader, &Parameters->MaxHeight) ||
        !RdpBerReadInteger(Reader, &Parameters->MaxMcsPduSize) ||
        !RdpBerReadInteger(Reader, &Parameters->ProtocolVersion))
    {
        return FALSE;
    }

    Reader->Position = End;
    return TRUE;
}

BOOL
RdpParseConnectInitial(
    _In_reads_bytes_(Size) const BYTE *Pdu,
    _In_ ULONG Size,
    _Out_ PRDP_DOMAIN_PARAMETERS Target,
    _Out_ PRDP_DOMAIN_PARAMETERS Minimum,
    _Out_ PRDP_DOMAIN_PARAMETERS Maximum,
    _Out_ const BYTE **UserData,
    _Out_ PULONG UserDataSize)
{
    RDP_READER Reader;
    ULONG Length;

    *UserData = NULL;
    *UserDataSize = 0;
    RdpReaderInit(&Reader, Pdu, Size);

    if (RdpRead8(&Reader) != 0x7F || RdpRead8(&Reader) != 0x65)
        return FALSE;
    Length = RdpBerReadLength(&Reader);
    if (Reader.Error || Length > RdpReaderRemaining(&Reader))
        return FALSE;

    /* callingDomainSelector, calledDomainSelector, upwardFlag */
    if (!RdpBerReadTag(&Reader, 0x04, &Length))
        return FALSE;
    RdpSkip(&Reader, Length);
    if (!RdpBerReadTag(&Reader, 0x04, &Length))
        return FALSE;
    RdpSkip(&Reader, Length);
    if (!RdpBerReadTag(&Reader, 0x01, &Length))
        return FALSE;
    RdpSkip(&Reader, Length);

    if (!RdpBerReadDomainParameters(&Reader, Target) ||
        !RdpBerReadDomainParameters(&Reader, Minimum) ||
        !RdpBerReadDomainParameters(&Reader, Maximum))
    {
        return FALSE;
    }

    if (!RdpBerReadTag(&Reader, 0x04, &Length))
        return FALSE;
    *UserData = RdpReadPointer(&Reader, Length);
    *UserDataSize = Length;
    return *UserData != NULL;
}

BOOL
RdpNegotiateDomainParameters(
    _In_ const RDP_DOMAIN_PARAMETERS *Target,
    _In_ const RDP_DOMAIN_PARAMETERS *Minimum,
    _In_ const RDP_DOMAIN_PARAMETERS *Maximum,
    _Out_ PRDP_DOMAIN_PARAMETERS Result)
{
    *Result = *Target;

    if (Maximum->MaxChannelIds < 4 || Minimum->NumPriorities > 1)
        return FALSE;

    if (Result->MaxChannelIds < 4)
        Result->MaxChannelIds = 4;
    if (Result->MaxUserIds < 3)
        Result->MaxUserIds = 3;
    Result->NumPriorities = 1;
    Result->MaxHeight = 1;
    if (Result->MaxMcsPduSize < 124)
        Result->MaxMcsPduSize = Maximum->MaxMcsPduSize;
    if (Result->MaxMcsPduSize > RDP_MCS_SERVER_MAX_PDU)
        Result->MaxMcsPduSize = RDP_MCS_SERVER_MAX_PDU;
    Result->ProtocolVersion = 2;
    return TRUE;
}

static
VOID
RdpBerWriteLength(
    _Inout_ PRDP_WRITER Writer,
    _In_ ULONG Length)
{
    if (Length < 0x80)
    {
        RdpWrite8(Writer, (BYTE)Length);
    }
    else if (Length < 0x100)
    {
        RdpWrite8(Writer, 0x81);
        RdpWrite8(Writer, (BYTE)Length);
    }
    else
    {
        RdpWrite8(Writer, 0x82);
        RdpWrite16BE(Writer, (USHORT)Length);
    }
}

static
VOID
RdpBerWriteInteger(
    _Inout_ PRDP_WRITER Writer,
    _In_ ULONG Value)
{
    ULONG Bytes = 1;

    /* Minimal two's complement length for a non negative value */
    while (Bytes < 4 && Value >= (1UL << (Bytes * 8 - 1)))
        Bytes++;
    if (Bytes == 4 && (Value & 0x80000000))
        Bytes = 5;

    RdpWrite8(Writer, 0x02);
    RdpWrite8(Writer, (BYTE)Bytes);
    while (Bytes--)
        RdpWrite8(Writer, Bytes >= 4 ? 0 : (BYTE)(Value >> (Bytes * 8)));
}

VOID
RdpBuildConnectResponse(
    _Inout_ PRDP_WRITER Writer,
    _In_ BYTE Result,
    _In_ const RDP_DOMAIN_PARAMETERS *Parameters,
    _In_reads_bytes_(UserDataSize) const BYTE *UserData,
    _In_ ULONG UserDataSize)
{
    RDP_WRITER Domain;
    RDP_WRITER Body;

    RdpWriterInit(&Domain);
    RdpBerWriteInteger(&Domain, Parameters->MaxChannelIds);
    RdpBerWriteInteger(&Domain, Parameters->MaxUserIds);
    RdpBerWriteInteger(&Domain, Parameters->MaxTokenIds);
    RdpBerWriteInteger(&Domain, Parameters->NumPriorities);
    RdpBerWriteInteger(&Domain, Parameters->MinThroughput);
    RdpBerWriteInteger(&Domain, Parameters->MaxHeight);
    RdpBerWriteInteger(&Domain, Parameters->MaxMcsPduSize);
    RdpBerWriteInteger(&Domain, Parameters->ProtocolVersion);

    RdpWriterInit(&Body);
    RdpWrite8(&Body, 0x0A);
    RdpWrite8(&Body, 1);
    RdpWrite8(&Body, Result);
    RdpBerWriteInteger(&Body, 0);
    RdpWrite8(&Body, 0x30);
    RdpBerWriteLength(&Body, Domain.Size);
    RdpWriteBytes(&Body, Domain.Data, Domain.Size);
    RdpWrite8(&Body, 0x04);
    RdpBerWriteLength(&Body, UserDataSize);
    RdpWriteBytes(&Body, UserData, UserDataSize);

    RdpWrite8(Writer, 0x7F);
    RdpWrite8(Writer, 0x66);
    RdpBerWriteLength(Writer, Body.Size);
    RdpWriteBytes(Writer, Body.Data, Body.Size);
    if (Domain.Error || Body.Error)
        Writer->Error = TRUE;

    RdpWriterFree(&Domain);
    RdpWriterFree(&Body);
}

/* GCC */

static
ULONG
RdpPerReadLength(
    _Inout_ PRDP_READER Reader)
{
    BYTE First = RdpRead8(Reader);

    if (First & 0x80)
        return ((First & 0x7F) << 8) | RdpRead8(Reader);
    return First;
}

static
VOID
RdpPerWriteLength(
    _Inout_ PRDP_WRITER Writer,
    _In_ ULONG Length)
{
    if (Length >= 0x80)
        RdpWrite16BE(Writer, (USHORT)(Length | 0x8000));
    else
        RdpWrite8(Writer, (BYTE)Length);
}

static
VOID
RdpParseCoreBlock(
    _Inout_ PRDP_READER Block,
    _Inout_ PRDP_CLIENT_GCC Gcc)
{
    Gcc->Version = RdpRead32(Block);
    Gcc->DesktopWidth = RdpRead16(Block);
    Gcc->DesktopHeight = RdpRead16(Block);
    Gcc->ColorDepth = RdpRead16(Block);
    Gcc->SasSequence = RdpRead16(Block);
    Gcc->KeyboardLayout = RdpRead32(Block);
    Gcc->ClientBuild = RdpRead32(Block);
    RdpReadBytes(Block, Gcc->ClientName, 32);
    Gcc->ClientName[15] = UNICODE_NULL;
    Gcc->KeyboardType = RdpRead32(Block);
    Gcc->KeyboardSubType = RdpRead32(Block);
    Gcc->KeyboardFunctionKey = RdpRead32(Block);
    RdpReadBytes(Block, Gcc->ImeFileName, 64);
    Gcc->ImeFileName[31] = UNICODE_NULL;

    /* The rest is optional and grows by version */
    if (RdpReaderRemaining(Block) >= 2)
        Gcc->PostBeta2ColorDepth = RdpRead16(Block);
    if (RdpReaderRemaining(Block) >= 2)
        Gcc->ClientProductId = RdpRead16(Block);
    if (RdpReaderRemaining(Block) >= 4)
        Gcc->SerialNumber = RdpRead32(Block);
    if (RdpReaderRemaining(Block) >= 2)
        Gcc->HighColorDepth = RdpRead16(Block);
    if (RdpReaderRemaining(Block) >= 2)
        Gcc->SupportedColorDepths = RdpRead16(Block);
    if (RdpReaderRemaining(Block) >= 2)
        Gcc->EarlyCapabilityFlags = RdpRead16(Block);
    if (RdpReaderRemaining(Block) >= 64)
    {
        RdpReadBytes(Block, Gcc->ClientDigProductId, 64);
        Gcc->ClientDigProductId[31] = UNICODE_NULL;
    }
    if (RdpReaderRemaining(Block) >= 2)
    {
        Gcc->ConnectionType = RdpRead8(Block);
        RdpSkip(Block, 1);
    }
    if (RdpReaderRemaining(Block) >= 4)
    {
        Gcc->HaveSelectedProtocol = TRUE;
        Gcc->ServerSelectedProtocol = RdpRead32(Block);
    }
}

BOOL
RdpParseClientGcc(
    _In_reads_bytes_(Size) const BYTE *UserData,
    _In_ ULONG Size,
    _Out_ PRDP_CLIENT_GCC Gcc)
{
    RDP_READER Reader;
    ULONG Start = 0;
    ULONG Length;
    BOOL HaveCore = FALSE;

    ZeroMemory(Gcc, sizeof(*Gcc));

    /* The Conference Create Request ends its fixed part with the "Duca" key */
    for (ULONG i = 0; i + 4 <= Size && i < 32; i++)
    {
        if (UserData[i] == 'D' && UserData[i + 1] == 'u' && UserData[i + 2] == 'c' && UserData[i + 3] == 'a')
        {
            Start = i + 4;
            break;
        }
    }
    if (Start == 0)
        return FALSE;

    RdpReaderInit(&Reader, UserData + Start, Size - Start);
    Length = RdpPerReadLength(&Reader);
    if (Reader.Error || Length > RdpReaderRemaining(&Reader))
        return FALSE;
    Reader.Size = Reader.Position + Length;

    while (RdpReaderRemaining(&Reader) >= 4)
    {
        USHORT Type = RdpRead16(&Reader);
        USHORT BlockLength = RdpRead16(&Reader);
        RDP_READER Block;

        if (BlockLength < 4 || BlockLength - 4U > RdpReaderRemaining(&Reader))
            return FALSE;
        RdpReaderInit(&Block, Reader.Data + Reader.Position, BlockLength - 4);
        RdpSkip(&Reader, BlockLength - 4);

        switch (Type)
        {
            case RDP_CS_CORE:
                RdpParseCoreBlock(&Block, Gcc);
                if (Block.Error)
                    return FALSE;
                HaveCore = TRUE;
                break;

            case RDP_CS_SECURITY:
                Gcc->EncryptionMethods = RdpRead32(&Block);
                if (RdpReaderRemaining(&Block) >= 4)
                {
                    Gcc->ExtEncryptionMethods = RdpRead32(&Block);
                    Gcc->HaveExtEncryptionMethods = TRUE;
                }
                break;

            case RDP_CS_NET:
            {
                ULONG Count = RdpRead32(&Block);

                if (Count > RDP_MAX_STATIC_CHANNELS)
                    return FALSE;
                for (ULONG i = 0; i < Count; i++)
                {
                    RdpReadBytes(&Block, Gcc->Channels[i].Name, 8);
                    Gcc->Channels[i].Name[8] = 0;
                    Gcc->Channels[i].Options = RdpRead32(&Block);
                }
                if (Block.Error)
                    return FALSE;
                Gcc->ChannelCount = Count;
                break;
            }

            case RDP_CS_CLUSTER:
                Gcc->ClusterFlags = RdpRead32(&Block);
                break;

            case RDP_CS_MONITOR:
            {
                ULONG Count;

                RdpSkip(&Block, 4);
                Count = RdpRead32(&Block);
                if (Count > RDP_MAX_MONITORS)
                    return FALSE;
                for (ULONG i = 0; i < Count; i++)
                {
                    Gcc->Monitors[i].Left = (LONG)RdpRead32(&Block);
                    Gcc->Monitors[i].Top = (LONG)RdpRead32(&Block);
                    Gcc->Monitors[i].Right = (LONG)RdpRead32(&Block);
                    Gcc->Monitors[i].Bottom = (LONG)RdpRead32(&Block);
                    Gcc->Monitors[i].Flags = RdpRead32(&Block);
                }
                if (!Block.Error)
                    Gcc->MonitorCount = Count;
                break;
            }

            case RDP_CS_MCS_MSGCHANNEL:
                Gcc->HaveMessageChannel = TRUE;
                Gcc->MessageChannelFlags = RdpRead32(&Block);
                break;

            case RDP_CS_MULTITRANSPORT:
                Gcc->HaveMultiTransport = TRUE;
                Gcc->MultiTransportFlags = RdpRead32(&Block);
                break;

            default:
                break;
        }
    }

    return HaveCore && (Gcc->Version & 0xFFFF0000) == 0x00080000;
}

VOID
RdpBuildServerGcc(
    _Inout_ PRDP_WRITER Writer,
    _In_ const RDP_SERVER_GCC *Gcc)
{
    static const BYTE Header[] =
    {
        0x00, 0x05, 0x00, 0x14, 0x7C, 0x00, 0x01, 0x2A, 0x14, 0x76, 0x0A,
        0x01, 0x01, 0x00, 0x01, 0xC0, 0x00, 'M', 'c', 'D', 'n'
    };
    RDP_WRITER Blocks;
    ULONG NetLength;

    RdpWriterInit(&Blocks);

    RdpWrite16(&Blocks, RDP_SC_CORE);
    RdpWrite16(&Blocks, 16);
    RdpWrite32(&Blocks, RDP_SERVER_VERSION);
    RdpWrite32(&Blocks, Gcc->RequestedProtocols);
    RdpWrite32(&Blocks, Gcc->EarlyCapabilityFlags);

    NetLength = (8 + 2 * Gcc->ChannelCount + 3) & ~3UL;
    RdpWrite16(&Blocks, RDP_SC_NET);
    RdpWrite16(&Blocks, (USHORT)NetLength);
    RdpWrite16(&Blocks, Gcc->IoChannelId);
    RdpWrite16(&Blocks, (USHORT)Gcc->ChannelCount);
    for (ULONG i = 0; i < Gcc->ChannelCount; i++)
        RdpWrite16(&Blocks, Gcc->ChannelIds[i]);
    RdpWriteZero(&Blocks, NetLength - 8 - 2 * Gcc->ChannelCount);

    /* Enhanced security has no method, level, random or certificate */
    RdpWrite16(&Blocks, RDP_SC_SECURITY);
    if (Gcc->SecurityData && Gcc->SecuritySize >= 8)
    {
        RdpWrite16(&Blocks, (USHORT)(4 + Gcc->SecuritySize));
        RdpWriteBytes(&Blocks, Gcc->SecurityData, Gcc->SecuritySize);
    }
    else
    {
        RdpWrite16(&Blocks, 12);
        RdpWrite32(&Blocks, 0);
        RdpWrite32(&Blocks, 0);
    }

    if (Gcc->HaveMessageChannel)
    {
        RdpWrite16(&Blocks, RDP_SC_MCS_MSGCHANNEL);
        RdpWrite16(&Blocks, 6);
        RdpWrite16(&Blocks, Gcc->MessageChannelId);
    }

    RdpWriteBytes(Writer, Header, sizeof(Header));
    RdpPerWriteLength(Writer, Blocks.Size);
    RdpWriteBytes(Writer, Blocks.Data, Blocks.Size);
    if (Blocks.Error)
        Writer->Error = TRUE;
    RdpWriterFree(&Blocks);
}

/* Client info */

static
VOID
RdpReadInfoString(
    _Inout_ PRDP_READER Reader,
    _In_ ULONG ByteCount,
    _In_ BOOL Unicode,
    _Out_writes_(Capacity) PWCHAR Buffer,
    _In_ ULONG Capacity)
{
    const BYTE *Source;

    Buffer[0] = UNICODE_NULL;
    if (Unicode)
        ByteCount += 2;
    Source = RdpReadPointer(Reader, ByteCount);
    if (!Source || !Unicode)
        return;

    ULONG Chars = min(ByteCount / sizeof(WCHAR), Capacity - 1);
    CopyMemory(Buffer, Source, Chars * sizeof(WCHAR));
    Buffer[Chars] = UNICODE_NULL;
}

static
VOID
RdpReadTimeZone(
    _Inout_ PRDP_READER Reader,
    _Out_ WTS_TIME_ZONE_INFORMATION *TimeZone)
{
    TimeZone->Bias = (LONG)RdpRead32(Reader);
    RdpReadBytes(Reader, TimeZone->StandardName, 64);
    TimeZone->StandardName[31] = UNICODE_NULL;
    RdpReadBytes(Reader, &TimeZone->StandardDate, 16);
    TimeZone->StandardBias = (LONG)RdpRead32(Reader);
    RdpReadBytes(Reader, TimeZone->DaylightName, 64);
    TimeZone->DaylightName[31] = UNICODE_NULL;
    RdpReadBytes(Reader, &TimeZone->DaylightDate, 16);
    TimeZone->DaylightBias = (LONG)RdpRead32(Reader);
}

BOOL
RdpParseClientInfo(
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size,
    _Out_ PRDP_CLIENT_INFO Info)
{
    RDP_READER Reader;
    USHORT cbDomain, cbUserName, cbPassword, cbShell, cbDir;
    BOOL Unicode;

    ZeroMemory(Info, sizeof(*Info));
    RdpReaderInit(&Reader, Data, Size);
    if (Size < 18)
        return FALSE;

    Info->CodePage = RdpRead32(&Reader);
    Info->Flags = RdpRead32(&Reader);
    cbDomain = RdpRead16(&Reader);
    cbUserName = RdpRead16(&Reader);
    cbPassword = RdpRead16(&Reader);
    cbShell = RdpRead16(&Reader);
    cbDir = RdpRead16(&Reader);
    if (cbDomain > 0x1FE || cbUserName > 0x1FE || cbPassword > 0x1FE || cbShell > 0x1FE || cbDir > 0x1FE)
        return FALSE;

    Unicode = (Info->Flags & RDP_INFO_UNICODE) != 0;
    RdpReadInfoString(&Reader, cbDomain, Unicode, Info->Domain, _countof(Info->Domain));
    RdpReadInfoString(&Reader, cbUserName, Unicode, Info->UserName, _countof(Info->UserName));
    RdpReadInfoString(&Reader, cbPassword, Unicode, Info->Password, _countof(Info->Password));
    RdpReadInfoString(&Reader, cbShell, Unicode, Info->AlternateShell, _countof(Info->AlternateShell));
    RdpReadInfoString(&Reader, cbDir, Unicode, Info->WorkingDir, _countof(Info->WorkingDir));
    if (Reader.Error)
        return FALSE;

    /* Clear the password from the PDU copy */
    if (cbPassword)
        SecureZeroMemory((PVOID)(Data + 18 + cbDomain + cbUserName + (Unicode ? 4 : 0)), cbPassword);

    /* Extended info, each field optional */
    if (RdpReaderRemaining(&Reader) < 4)
        return TRUE;
    Info->ClientAddressFamily = RdpRead16(&Reader);
    USHORT cbAddress = RdpRead16(&Reader);
    if (cbAddress > 0x50)
        return FALSE;
    {
        const BYTE *Address = RdpReadPointer(&Reader, cbAddress);
        if (Address)
        {
            ULONG Chars = min(cbAddress / 2U, (ULONG)_countof(Info->ClientAddress) - 1);
            CopyMemory(Info->ClientAddress, Address, Chars * sizeof(WCHAR));
            Info->ClientAddress[Chars] = UNICODE_NULL;
        }
    }

    if (RdpReaderRemaining(&Reader) < 2)
        return !Reader.Error;
    USHORT cbClientDir = RdpRead16(&Reader);
    if (cbClientDir > 0x200)
        return FALSE;
    {
        const BYTE *Dir = RdpReadPointer(&Reader, cbClientDir);
        if (Dir)
        {
            ULONG Chars = min(cbClientDir / 2U, (ULONG)_countof(Info->ClientDir) - 1);
            CopyMemory(Info->ClientDir, Dir, Chars * sizeof(WCHAR));
            Info->ClientDir[Chars] = UNICODE_NULL;
        }
    }

    if (RdpReaderRemaining(&Reader) < 172)
        return !Reader.Error;
    RdpReadTimeZone(&Reader, &Info->TimeZone);
    Info->HaveTimeZone = TRUE;

    if (RdpReaderRemaining(&Reader) < 4)
        return !Reader.Error;
    Info->ClientSessionId = RdpRead32(&Reader);
    if (RdpReaderRemaining(&Reader) < 4)
        return !Reader.Error;
    Info->PerformanceFlags = RdpRead32(&Reader);

    if (RdpReaderRemaining(&Reader) < 2)
        return !Reader.Error;
    Info->AutoReconnectCookieSize = RdpRead16(&Reader);
    if (Info->AutoReconnectCookieSize > sizeof(Info->AutoReconnectCookie))
        return FALSE;
    RdpReadBytes(&Reader, Info->AutoReconnectCookie, Info->AutoReconnectCookieSize);

    if (RdpReaderRemaining(&Reader) < 4)
        return !Reader.Error;
    RdpSkip(&Reader, 4);

    if (RdpReaderRemaining(&Reader) < 2)
        return !Reader.Error;
    USHORT cbKeyName = RdpRead16(&Reader);
    if (cbKeyName > 0xFE)
        return FALSE;
    {
        const BYTE *KeyName = RdpReadPointer(&Reader, cbKeyName);
        if (KeyName)
        {
            ULONG Chars = min(cbKeyName / 2U, (ULONG)_countof(Info->DynamicDstTimeZoneKeyName) - 1);
            CopyMemory(Info->DynamicDstTimeZoneKeyName, KeyName, Chars * sizeof(WCHAR));
            Info->DynamicDstTimeZoneKeyName[Chars] = UNICODE_NULL;
        }
    }
    if (RdpReaderRemaining(&Reader) >= 2)
        Info->DynamicDaylightTimeDisabled = RdpRead16(&Reader);

    return !Reader.Error;
}

/* Share layer */

static
VOID
RdpWriteCapHeader(
    _Inout_ PRDP_WRITER Writer,
    _In_ USHORT Type,
    _In_ USHORT Length)
{
    RdpWrite16(Writer, Type);
    RdpWrite16(Writer, Length);
}

VOID
RdpBuildDemandActive(
    _Inout_ PRDP_WRITER Writer,
    _In_ const RDP_DEMAND_ACTIVE *Demand)
{
    static const BYTE OrderSupport[32] =
    {
        1, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1, 0, 0, 0, 1,
        1, 1, 1, 1, 1, 1, 1, 0, 1, 1, 1, 1, 0, 0, 0, 0
    };
    RDP_WRITER Caps;
    ULONG Start = Writer->Size;
    USHORT InputFlags;
    USHORT Count = 0;

    RdpWriterInit(&Caps);

    /* Share */
    RdpWriteCapHeader(&Caps, 9, 8);
    RdpWrite16(&Caps, RDP_MCS_SERVER_USER);
    RdpWrite16(&Caps, 0);
    Count++;

    /* General: fast path output, long credentials, auto reconnect, salted MAC, no bitmap header */
    RdpWriteCapHeader(&Caps, 1, 24);
    RdpWrite16(&Caps, 1);
    RdpWrite16(&Caps, 3);
    RdpWrite16(&Caps, 0x0200);
    RdpWrite16(&Caps, 0);
    RdpWrite16(&Caps, 0);
    RdpWrite16(&Caps, 0x041D);
    RdpWrite16(&Caps, 0);
    RdpWrite16(&Caps, 0);
    RdpWrite16(&Caps, 0);
    RdpWrite8(&Caps, 1);
    RdpWrite8(&Caps, 1);
    Count++;

    /* Virtual channel: client to server compression allowed, 1600 byte chunks */
    RdpWriteCapHeader(&Caps, 20, 12);
    RdpWrite32(&Caps, 0x00000002);
    RdpWrite32(&Caps, RDP_CHANNEL_CHUNK_LENGTH);
    Count++;

    /* Color cache */
    RdpWriteCapHeader(&Caps, 10, 8);
    RdpWrite16(&Caps, 6);
    RdpWrite16(&Caps, 0);
    Count++;

    /* Pointer */
    RdpWriteCapHeader(&Caps, 8, 10);
    RdpWrite16(&Caps, 1);
    RdpWrite16(&Caps, 25);
    RdpWrite16(&Caps, 25);
    Count++;

    /* Large pointer, 96x96 and 384x384 */
    RdpWriteCapHeader(&Caps, 27, 6);
    RdpWrite16(&Caps, 0x0003);
    Count++;

    /* Font */
    RdpWriteCapHeader(&Caps, 14, 8);
    RdpWrite16(&Caps, 0x0001);
    RdpWrite16(&Caps, 0);
    Count++;

    /* Bitmap */
    RdpWriteCapHeader(&Caps, 2, 28);
    RdpWrite16(&Caps, Demand->Bpp);
    RdpWrite16(&Caps, 1);
    RdpWrite16(&Caps, 1);
    RdpWrite16(&Caps, 1);
    RdpWrite16(&Caps, Demand->Width);
    RdpWrite16(&Caps, Demand->Height);
    RdpWrite16(&Caps, 0);
    RdpWrite16(&Caps, 1);
    RdpWrite16(&Caps, 1);
    RdpWrite8(&Caps, 0);
    RdpWrite8(&Caps, 0x1E);
    RdpWrite16(&Caps, 1);
    RdpWrite16(&Caps, 0);
    Count++;

    /* Order */
    RdpWriteCapHeader(&Caps, 3, 88);
    RdpWriteZero(&Caps, 16);
    RdpWrite32(&Caps, 0x000F4240);
    RdpWrite16(&Caps, 1);
    RdpWrite16(&Caps, 20);
    RdpWrite16(&Caps, 0);
    RdpWrite16(&Caps, 1);
    RdpWrite16(&Caps, 0);
    RdpWrite16(&Caps, 0x00AA);
    RdpWriteBytes(&Caps, OrderSupport, sizeof(OrderSupport));
    RdpWrite16(&Caps, 0x06A1);
    RdpWrite16(&Caps, 0x0002);
    RdpWrite32(&Caps, 0x000F4240);
    RdpWrite32(&Caps, 0x000F4240);
    RdpWrite16(&Caps, 1);
    RdpWrite16(&Caps, 0);
    RdpWrite16(&Caps, 0);
    RdpWrite16(&Caps, 0);
    Count++;

    /* Bitmap cache host support, revision 2 */
    RdpWriteCapHeader(&Caps, 18, 8);
    RdpWrite8(&Caps, 1);
    RdpWrite8(&Caps, 0);
    RdpWrite16(&Caps, 0);
    Count++;

    /* Input: scancodes, extended mouse, unicode, fast path, QoE timestamps */
    InputFlags = 0x0275;
    if (Demand->HorizontalWheel)
        InputFlags |= 0x0100;
    if (Demand->RelativeMouse)
        InputFlags |= 0x0080;
    RdpWriteCapHeader(&Caps, 13, 88);
    RdpWrite16(&Caps, InputFlags);
    RdpWrite16(&Caps, 0);
    RdpWriteZero(&Caps, 16);
    RdpWriteZero(&Caps, 64);
    Count++;

    /* Multifragment update */
    RdpWriteCapHeader(&Caps, 26, 8);
    RdpWrite32(&Caps, Demand->MultiFragmentMaxSize);
    Count++;

    /* Surface commands: set surface bits, frame marker, stream surface bits */
    RdpWriteCapHeader(&Caps, 28, 12);
    RdpWrite32(&Caps, 0x52);
    RdpWrite32(&Caps, 0);
    Count++;

    /* Frame acknowledge */
    RdpWriteCapHeader(&Caps, 30, 8);
    RdpWrite32(&Caps, 0);
    Count++;

    /* Share control header */
    RdpWrite16(Writer, 0);
    RdpWrite16(Writer, RDP_PDUTYPE_DEMANDACTIVE | RDP_PROTOCOL_VERSION_FLAG);
    RdpWrite16(Writer, RDP_MCS_SERVER_USER);

    RdpWrite32(Writer, Demand->ShareId);
    RdpWrite16(Writer, 4);
    RdpWrite16(Writer, (USHORT)(Caps.Size + 4));
    RdpWriteBytes(Writer, "RDP", 4);
    RdpWrite16(Writer, Count);
    RdpWrite16(Writer, 0);
    RdpWriteBytes(Writer, Caps.Data, Caps.Size);
    RdpWrite32(Writer, Demand->SessionId);

    RdpPatch16(Writer, Start, (USHORT)(Writer->Size - Start));
    if (Caps.Error)
        Writer->Error = TRUE;
    RdpWriterFree(&Caps);
}

BOOL
RdpParseConfirmActive(
    _In_reads_bytes_(Size) const BYTE *Pdu,
    _In_ ULONG Size,
    _Out_ PRDP_CONFIRM_ACTIVE Confirm)
{
    RDP_READER Reader;
    USHORT SourceLength;
    USHORT CapsLength;
    USHORT Count;

    ZeroMemory(Confirm, sizeof(*Confirm));
    Confirm->VcChunkSize = RDP_CHANNEL_CHUNK_LENGTH;
    if (Size < 16)
        return FALSE;

    RdpReaderInit(&Reader, Pdu, Size);
    RdpSkip(&Reader, 6);
    Confirm->ShareId = RdpRead32(&Reader);
    Confirm->OriginatorId = RdpRead16(&Reader);
    SourceLength = RdpRead16(&Reader);
    CapsLength = RdpRead16(&Reader);
    if (16UL + SourceLength + CapsLength > Size)
        return FALSE;

    RdpSkip(&Reader, SourceLength);
    Count = RdpRead16(&Reader);
    RdpSkip(&Reader, 2);

    while (Count-- && RdpReaderRemaining(&Reader) >= 4)
    {
        USHORT Type = RdpRead16(&Reader);
        USHORT Length = RdpRead16(&Reader);
        RDP_READER Cap;

        if (Length < 4 || Length - 4U > RdpReaderRemaining(&Reader))
            return FALSE;
        RdpReaderInit(&Cap, Reader.Data + Reader.Position, Length - 4);
        RdpSkip(&Reader, Length - 4);

        switch (Type)
        {
            case 1:
                RdpSkip(&Cap, 10);
                Confirm->GeneralExtraFlags = RdpRead16(&Cap);
                break;
            case 13:
                Confirm->InputFlags = RdpRead16(&Cap);
                break;
            case 20:
                RdpSkip(&Cap, 4);
                if (RdpReaderRemaining(&Cap) >= 4)
                    Confirm->VcChunkSize = RdpRead32(&Cap);
                break;
            case 26:
                Confirm->MultiFragmentMaxSize = RdpRead32(&Cap);
                break;
            default:
                break;
        }
    }

    return !Reader.Error;
}

ULONG
RdpBeginShareData(
    _Inout_ PRDP_WRITER Writer,
    _In_ ULONG ShareId,
    _In_ BYTE StreamId,
    _In_ BYTE PduType2,
    _In_ USHORT PduSource)
{
    ULONG Start = Writer->Size;

    RdpWrite16(Writer, 0);
    RdpWrite16(Writer, RDP_PDUTYPE_DATA | RDP_PROTOCOL_VERSION_FLAG);
    RdpWrite16(Writer, PduSource);
    RdpWrite32(Writer, ShareId);
    RdpWrite8(Writer, 0);
    RdpWrite8(Writer, StreamId);
    RdpWrite16(Writer, 0);
    RdpWrite8(Writer, PduType2);
    RdpWrite8(Writer, 0);
    RdpWrite16(Writer, 0);
    return Start;
}

VOID
RdpEndShareData(
    _Inout_ PRDP_WRITER Writer,
    _In_ ULONG Start)
{
    USHORT Length = (USHORT)(Writer->Size - Start);

    /* 26100 puts the whole PDU length in uncompressedLength as well */
    RdpPatch16(Writer, Start, Length);
    RdpPatch16(Writer, Start + 12, Length);
}

/* Dynamic virtual channels */

static
BYTE
RdpDvcIdSize(
    _In_ ULONG Value)
{
    if (Value <= 0xFF)
        return 0;
    if (Value <= 0xFFFF)
        return 1;
    return 2;
}

static
VOID
RdpDvcWriteValue(
    _Inout_ PRDP_WRITER Writer,
    _In_ BYTE SizeCode,
    _In_ ULONG Value)
{
    if (SizeCode == 0)
        RdpWrite8(Writer, (BYTE)Value);
    else if (SizeCode == 1)
        RdpWrite16(Writer, (USHORT)Value);
    else
        RdpWrite32(Writer, Value);
}

VOID
RdpBuildDvcCapsRequest(
    _Inout_ PRDP_WRITER Writer)
{
    /* Version 3 with the default priority charges */
    RdpWrite8(Writer, RDP_DVC_CMD_CAPS << 4);
    RdpWrite8(Writer, 0);
    RdpWrite16(Writer, 3);
    RdpWrite16(Writer, 0x3333);
    RdpWrite16(Writer, 0x1111);
    RdpWrite16(Writer, 0x0A3D);
    RdpWrite16(Writer, 0x04A7);
}

VOID
RdpBuildDvcCreateRequest(
    _Inout_ PRDP_WRITER Writer,
    _In_ ULONG ChannelId,
    _In_ ULONG Priority,
    _In_z_ PCSTR Name)
{
    BYTE IdSize = RdpDvcIdSize(ChannelId);

    RdpWrite8(Writer, (BYTE)((RDP_DVC_CMD_CREATE << 4) | ((Priority & 3) << 2) | IdSize));
    RdpDvcWriteValue(Writer, IdSize, ChannelId);
    RdpWriteBytes(Writer, Name, (ULONG)strlen(Name) + 1);
}

ULONG
RdpBuildDvcData(
    _Inout_ PRDP_WRITER Writer,
    _In_ ULONG ChannelId,
    _In_reads_bytes_(TotalSize) const BYTE *Data,
    _In_ ULONG TotalSize,
    _In_ ULONG Offset,
    _In_ ULONG MaxPdu)
{
    BYTE IdSize = RdpDvcIdSize(ChannelId);
    ULONG IdBytes = (IdSize == 0) ? 1 : (IdSize == 1) ? 2 : 4;
    ULONG Chunk;

    if (Offset == 0 && TotalSize > MaxPdu - 1 - IdBytes)
    {
        BYTE LenSize = RdpDvcIdSize(TotalSize);
        ULONG LenBytes = (LenSize == 0) ? 1 : (LenSize == 1) ? 2 : 4;

        Chunk = min(TotalSize, MaxPdu - 1 - IdBytes - LenBytes);
        RdpWrite8(Writer, (BYTE)((RDP_DVC_CMD_DATA_FIRST << 4) | (LenSize << 2) | IdSize));
        RdpDvcWriteValue(Writer, IdSize, ChannelId);
        RdpDvcWriteValue(Writer, LenSize, TotalSize);
    }
    else
    {
        Chunk = min(TotalSize - Offset, MaxPdu - 1 - IdBytes);
        RdpWrite8(Writer, (BYTE)((RDP_DVC_CMD_DATA << 4) | IdSize));
        RdpDvcWriteValue(Writer, IdSize, ChannelId);
    }

    RdpWriteBytes(Writer, Data + Offset, Chunk);
    return Chunk;
}

VOID
RdpBuildDvcClose(
    _Inout_ PRDP_WRITER Writer,
    _In_ ULONG ChannelId)
{
    BYTE IdSize = RdpDvcIdSize(ChannelId);

    RdpWrite8(Writer, (BYTE)((RDP_DVC_CMD_CLOSE << 4) | IdSize));
    RdpDvcWriteValue(Writer, IdSize, ChannelId);
}
