/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Round trips of the RDP winstation driver PDU codec
 */

#include <apitest.h>
#include "rdpwdp.h"

/* The codec is linked in directly; these stand in for the DLL helpers */
PVOID
RdpWdAlloc(
    _In_ SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

VOID
RdpWdFree(
    _In_opt_ PVOID Block)
{
    if (Block)
        HeapFree(GetProcessHeap(), 0, Block);
}

/* Layouts termsrv and the protocol exchange */
#ifdef _WIN64
C_ASSERT(sizeof(WTS_SOCKADDR) == 32);
C_ASSERT(sizeof(WTS_CLIENT_DATA) == 3712);
C_ASSERT(FIELD_OFFSET(WTS_CLIENT_DATA, HRes) == 2612);
C_ASSERT(FIELD_OFFSET(WTS_CLIENT_DATA, KeyboardLayout) == 2680);
C_ASSERT(FIELD_OFFSET(WTS_CLIENT_DATA, ClientTimeZone) == 2788);
C_ASSERT(FIELD_OFFSET(WTS_CLIENT_DATA, ClientSockAddress) == 3076);
C_ASSERT(FIELD_OFFSET(WTS_CLIENT_DATA, fDisablePNP) == 3711);
C_ASSERT(sizeof(WTS_USER_DATA) == 1200);
C_ASSERT(sizeof(WTS_POLICY_DATA) == 16);
C_ASSERT(sizeof(WTS_PROTOCOL_STATUS) == 1824);
C_ASSERT(sizeof(WTS_PROPERTY_VALUE) == 24);
C_ASSERT(sizeof(WTS_LICENSE_CAPABILITIES) == 64);
C_ASSERT(sizeof(WTS_USER_CREDENTIAL) == 1536);
C_ASSERT(sizeof(WTS_SESSION_ID) == 20);
C_ASSERT(sizeof(WRDS_CONNECTION_SETTINGS) == 3768);
C_ASSERT(sizeof(WRDS_CONNECTION_SETTINGS_1) == 3760);
C_ASSERT(FIELD_OFFSET(WRDS_CONNECTION_SETTINGS_1, ClientSockAddress) == 3500);
C_ASSERT(FIELD_OFFSET(WRDS_CONNECTION_SETTINGS_1, WRdsListenerSettings) == 3704);
C_ASSERT(FIELD_OFFSET(WRDS_CONNECTION_SETTINGS_1, EventLogActivityId) == 3728);
C_ASSERT(FIELD_OFFSET(WRDS_CONNECTION_SETTINGS_1, ContextData) == 3752);
C_ASSERT(sizeof(WRDS_SETTINGS) == 132);
C_ASSERT(FIELD_OFFSET(WRDS_SETTINGS_1, WRdsKeepAliveIntervalValue) == 120);
C_ASSERT(sizeof(WRDS_LISTENER_SETTINGS) == 24);
#endif

static
BOOL
BytesEqual(
    _In_ const RDP_WRITER *Writer,
    _In_reads_bytes_(Size) const BYTE *Expected,
    _In_ ULONG Size)
{
    return !Writer->Error && Writer->Size == Size && !memcmp(Writer->Data, Expected, Size);
}

static
VOID
TestX224()
{
    static const BYTE Request[] =
    {
        0x03, 0x00, 0x00, 0x2A, 0x25, 0xE0, 0x00, 0x00, 0x12, 0x34, 0x00,
        'C', 'o', 'o', 'k', 'i', 'e', ':', ' ', 'm', 's', 't', 's', 'h', 'a', 's', 'h', '=', 'u', 's', 'e', 'r', '\r', '\n',
        0x01, 0x00, 0x08, 0x00, 0x0B, 0x00, 0x00, 0x00
    };
    static const BYTE Confirm[] =
    {
        0x03, 0x00, 0x00, 0x13, 0x0E, 0xD0, 0x12, 0x34, 0x12, 0x34, 0x00,
        0x02, 0x0F, 0x08, 0x00, 0x08, 0x00, 0x00, 0x00
    };
    static const BYTE Failure[] =
    {
        0x03, 0x00, 0x00, 0x13, 0x0E, 0xD0, 0x12, 0x34, 0x12, 0x34, 0x00,
        0x03, 0x00, 0x08, 0x00, 0x05, 0x00, 0x00, 0x00
    };
    BYTE Copy[sizeof(Request)];
    RDP_X224_REQUEST Parsed;
    RDP_WRITER Writer;
    ULONG FailureCode;
    ULONG Selected;

    ok(RdpParseX224Request(Request, sizeof(Request), &Parsed), "parse failed\n");
    ok(Parsed.SourceReference == 0x1234, "source reference 0x%x\n", Parsed.SourceReference);
    ok(Parsed.HaveNegotiation, "no negotiation\n");
    ok(Parsed.RequestedProtocols == 0x0B, "protocols 0x%lx\n", Parsed.RequestedProtocols);
    ok(!strcmp(Parsed.Cookie, "Cookie: mstshash=user"), "cookie '%s'\n", Parsed.Cookie);

    Selected = RdpSelectProtocol(RDP_WD_SECURITY_NEGOTIATE, &Parsed, &FailureCode);
    ok(Selected == RDP_PROTOCOL_HYBRID_EX, "selected 0x%lx\n", Selected);

    RdpWriterInit(&Writer);
    RdpBuildX224Confirm(&Writer, Parsed.SourceReference, TRUE, RDP_NEG_TYPE_RSP, RDP_NEG_RSP_FLAGS_DEFAULT, Selected);
    ok(BytesEqual(&Writer, Confirm, sizeof(Confirm)), "confirm mismatch\n");
    RdpWriterFree(&Writer);

    /* SSL only while NLA is required */
    Parsed.RequestedProtocols = RDP_PROTOCOL_SSL;
    Selected = RdpSelectProtocol(RDP_WD_SECURITY_SSL_NLA, &Parsed, &FailureCode);
    ok(Selected == RDP_PROTOCOL_NONE && FailureCode == RDP_NEG_FAIL_HYBRID_REQUIRED, "got 0x%lx %lu\n", Selected, FailureCode);
    RdpWriterInit(&Writer);
    RdpBuildX224Confirm(&Writer, Parsed.SourceReference, TRUE, RDP_NEG_TYPE_FAILURE, 0, FailureCode);
    ok(BytesEqual(&Writer, Failure, sizeof(Failure)), "failure mismatch\n");
    RdpWriterFree(&Writer);

    Selected = RdpSelectProtocol(RDP_WD_SECURITY_SSL, &Parsed, &FailureCode);
    ok(Selected == RDP_PROTOCOL_SSL, "selected 0x%lx\n", Selected);

    /* Standard security takes only clients that offer nothing better */
    Selected = RdpSelectProtocol(RDP_WD_SECURITY_RDP, &Parsed, &FailureCode);
    ok(Selected == RDP_PROTOCOL_NONE && FailureCode == RDP_NEG_FAIL_SSL_NOT_ALLOWED, "got 0x%lx %lu\n", Selected, FailureCode);
    Parsed.RequestedProtocols = RDP_PROTOCOL_RDP;
    Selected = RdpSelectProtocol(RDP_WD_SECURITY_RDP, &Parsed, &FailureCode);
    ok(Selected == RDP_PROTOCOL_RDP, "selected 0x%lx\n", Selected);
    Selected = RdpSelectProtocol(RDP_WD_SECURITY_NEGOTIATE, &Parsed, &FailureCode);
    ok(Selected == RDP_PROTOCOL_RDP, "selected 0x%lx\n", Selected);
    Parsed.RequestedProtocols = RDP_PROTOCOL_SSL | RDP_PROTOCOL_HYBRID | RDP_PROTOCOL_RDSTLS;
    Selected = RdpSelectProtocol(RDP_WD_SECURITY_SSL, &Parsed, &FailureCode);
    ok(Selected == RDP_PROTOCOL_RDSTLS, "selected 0x%lx\n", Selected);
    Parsed.HaveNegotiation = FALSE;
    Selected = RdpSelectProtocol(RDP_WD_SECURITY_NEGOTIATE, &Parsed, &FailureCode);
    ok(Selected == RDP_PROTOCOL_RDP, "selected 0x%lx\n", Selected);
    Selected = RdpSelectProtocol(RDP_WD_SECURITY_SSL, &Parsed, &FailureCode);
    ok(Selected == RDP_PROTOCOL_NONE && FailureCode == RDP_NEG_FAIL_SSL_REQUIRED, "got 0x%lx %lu\n", Selected, FailureCode);

    /* A bad length indicator is refused */
    CopyMemory(Copy, Request, sizeof(Copy));
    Copy[4]++;
    ok(!RdpParseX224Request(Copy, sizeof(Copy), &Parsed), "bad LI accepted\n");
}

static
VOID
BerInteger(
    _Inout_ PRDP_WRITER Writer,
    _In_ ULONG Value)
{
    RdpWrite8(Writer, 0x02);
    if (Value < 0x80)
    {
        RdpWrite8(Writer, 1);
        RdpWrite8(Writer, (BYTE)Value);
    }
    else if (Value < 0x8000)
    {
        RdpWrite8(Writer, 2);
        RdpWrite16BE(Writer, (USHORT)Value);
    }
    else
    {
        RdpWrite8(Writer, 3);
        RdpWrite8(Writer, (BYTE)(Value >> 16));
        RdpWrite16BE(Writer, (USHORT)Value);
    }
}

static
VOID
BerDomain(
    _Inout_ PRDP_WRITER Writer,
    _In_reads_(8) const ULONG *Values)
{
    RDP_WRITER Inner;

    RdpWriterInit(&Inner);
    for (ULONG i = 0; i < 8; i++)
        BerInteger(&Inner, Values[i]);
    RdpWrite8(Writer, 0x30);
    RdpWrite8(Writer, (BYTE)Inner.Size);
    RdpWriteBytes(Writer, Inner.Data, Inner.Size);
    RdpWriterFree(&Inner);
}

static
VOID
BuildClientGcc(
    _Inout_ PRDP_WRITER Writer)
{
    static const BYTE Header[] =
    {
        0x00, 0x05, 0x00, 0x14, 0x7C, 0x00, 0x01, 0x81, 0x2A, 0x00, 0x08, 0x00, 0x10, 0x00, 0x01,
        0xC0, 0x00, 'D', 'u', 'c', 'a'
    };
    RDP_WRITER Blocks;
    WCHAR Name[16] = L"TESTPC";

    RdpWriterInit(&Blocks);
    RdpWrite16(&Blocks, RDP_CS_CORE);
    RdpWrite16(&Blocks, 216);
    RdpWrite32(&Blocks, 0x00080004);
    RdpWrite16(&Blocks, 1025);
    RdpWrite16(&Blocks, 768);
    RdpWrite16(&Blocks, 0xCA01);
    RdpWrite16(&Blocks, 0xAA03);
    RdpWrite32(&Blocks, 0x409);
    RdpWrite32(&Blocks, 22621);
    RdpWriteBytes(&Blocks, Name, sizeof(Name));
    RdpWrite32(&Blocks, 4);
    RdpWrite32(&Blocks, 0);
    RdpWrite32(&Blocks, 12);
    RdpWriteZero(&Blocks, 64);
    RdpWrite16(&Blocks, 0xCA01);
    RdpWrite16(&Blocks, 1);
    RdpWrite32(&Blocks, 0);
    RdpWrite16(&Blocks, 32);
    RdpWrite16(&Blocks, 0x000F);
    RdpWrite16(&Blocks, RDP_CS_EARLY_SKIP_CHANNELJOIN | RDP_CS_EARLY_MONITOR_LAYOUT);
    RdpWriteZero(&Blocks, 64);
    RdpWrite8(&Blocks, 0);
    RdpWrite8(&Blocks, 0);
    RdpWrite32(&Blocks, RDP_PROTOCOL_HYBRID_EX);

    RdpWrite16(&Blocks, RDP_CS_SECURITY);
    RdpWrite16(&Blocks, 12);
    RdpWrite32(&Blocks, 0);
    RdpWrite32(&Blocks, 0);

    RdpWrite16(&Blocks, RDP_CS_NET);
    RdpWrite16(&Blocks, 8 + 2 * 12);
    RdpWrite32(&Blocks, 2);
    RdpWriteBytes(&Blocks, "rdpdr\0\0\0", 8);
    RdpWrite32(&Blocks, 0x80800000);
    RdpWriteBytes(&Blocks, "drdynvc\0", 8);
    RdpWrite32(&Blocks, 0xC0800000);

    RdpWrite16(&Blocks, RDP_CS_MCS_MSGCHANNEL);
    RdpWrite16(&Blocks, 8);
    RdpWrite32(&Blocks, 0);

    RdpWriteBytes(Writer, Header, sizeof(Header));
    RdpWrite16BE(Writer, (USHORT)(0x8000 | Blocks.Size));
    RdpWriteBytes(Writer, Blocks.Data, Blocks.Size);
    RdpWriterFree(&Blocks);
}

static
VOID
TestMcsConnect()
{
    static const ULONG TargetValues[8] = { 34, 2, 0, 1, 0, 1, 65535, 2 };
    static const ULONG MinimumValues[8] = { 1, 1, 1, 1, 0, 1, 1056, 2 };
    static const ULONG MaximumValues[8] = { 65535, 64535, 65535, 1, 0, 1, 65535, 2 };
    static const BYTE ServerHeader[] =
    {
        0x00, 0x05, 0x00, 0x14, 0x7C, 0x00, 0x01, 0x2A, 0x14, 0x76, 0x0A,
        0x01, 0x01, 0x00, 0x01, 0xC0, 0x00, 'M', 'c', 'D', 'n'
    };
    RDP_DOMAIN_PARAMETERS Target, Minimum, Maximum, Result;
    RDP_WRITER Gcc, Body, Pdu, ServerGcc, Response;
    RDP_CLIENT_GCC Client;
    RDP_SERVER_GCC Server;
    const BYTE *UserData;
    ULONG UserDataSize;

    RdpWriterInit(&Gcc);
    BuildClientGcc(&Gcc);

    RdpWriterInit(&Body);
    RdpWrite8(&Body, 0x04);
    RdpWrite8(&Body, 1);
    RdpWrite8(&Body, 1);
    RdpWrite8(&Body, 0x04);
    RdpWrite8(&Body, 1);
    RdpWrite8(&Body, 1);
    RdpWrite8(&Body, 0x01);
    RdpWrite8(&Body, 1);
    RdpWrite8(&Body, 0xFF);
    BerDomain(&Body, TargetValues);
    BerDomain(&Body, MinimumValues);
    BerDomain(&Body, MaximumValues);
    RdpWrite8(&Body, 0x04);
    RdpWrite8(&Body, 0x82);
    RdpWrite16BE(&Body, (USHORT)Gcc.Size);
    RdpWriteBytes(&Body, Gcc.Data, Gcc.Size);

    RdpWriterInit(&Pdu);
    RdpWrite8(&Pdu, 0x7F);
    RdpWrite8(&Pdu, 0x65);
    RdpWrite8(&Pdu, 0x82);
    RdpWrite16BE(&Pdu, (USHORT)Body.Size);
    RdpWriteBytes(&Pdu, Body.Data, Body.Size);

    ok(RdpParseConnectInitial(Pdu.Data, Pdu.Size, &Target, &Minimum, &Maximum, &UserData, &UserDataSize),
       "connect initial parse failed\n");
    ok(Target.MaxChannelIds == 34 && Maximum.MaxUserIds == 64535 && Minimum.MaxMcsPduSize == 1056,
       "domain parameters %lu %lu %lu\n", Target.MaxChannelIds, Maximum.MaxUserIds, Minimum.MaxMcsPduSize);
    ok(RdpNegotiateDomainParameters(&Target, &Minimum, &Maximum, &Result), "negotiation failed\n");
    ok(Result.MaxMcsPduSize == RDP_MCS_SERVER_MAX_PDU, "max PDU %lu\n", Result.MaxMcsPduSize);
    ok(Result.MaxChannelIds == 34 && Result.MaxUserIds == 3 && Result.NumPriorities == 1 && Result.ProtocolVersion == 2,
       "negotiated %lu %lu %lu %lu\n", Result.MaxChannelIds, Result.MaxUserIds, Result.NumPriorities, Result.ProtocolVersion);

    ok(RdpParseClientGcc(UserData, UserDataSize, &Client), "client GCC parse failed\n");
    ok(Client.Version == 0x00080004, "version 0x%lx\n", Client.Version);
    ok(Client.DesktopWidth == 1025 && Client.DesktopHeight == 768, "size %ux%u\n", Client.DesktopWidth, Client.DesktopHeight);
    ok(!wcscmp(Client.ClientName, L"TESTPC"), "client name %S\n", Client.ClientName);
    ok(Client.HaveSelectedProtocol && Client.ServerSelectedProtocol == RDP_PROTOCOL_HYBRID_EX, "selected protocol\n");
    ok(Client.ChannelCount == 2, "channels %lu\n", Client.ChannelCount);
    ok(!strcmp(Client.Channels[1].Name, "drdynvc"), "channel '%s'\n", Client.Channels[1].Name);
    ok(Client.HaveMessageChannel, "no message channel\n");

    ZeroMemory(&Server, sizeof(Server));
    Server.RequestedProtocols = 0x0B;
    Server.EarlyCapabilityFlags = RDP_SC_EARLY_EDGE_ACTIONS_V2 | RDP_SC_EARLY_SKIP_CHANNELJOIN;
    Server.IoChannelId = RDP_MCS_IO_CHANNEL;
    Server.ChannelCount = 2;
    Server.ChannelIds[0] = 1004;
    Server.ChannelIds[1] = 1005;
    Server.HaveMessageChannel = TRUE;
    Server.MessageChannelId = 1006;

    RdpWriterInit(&ServerGcc);
    RdpBuildServerGcc(&ServerGcc, &Server);
    ok(!ServerGcc.Error && !memcmp(ServerGcc.Data, ServerHeader, sizeof(ServerHeader)), "server GCC header\n");
    /* PER length, then SC_CORE: type, length 16, version, requested protocols, early flags */
    ok(ServerGcc.Data[sizeof(ServerHeader) + 1] == 0x01 && ServerGcc.Data[sizeof(ServerHeader) + 2] == 0x0C,
       "core block type\n");
    ok(*(ULONG *)(ServerGcc.Data + sizeof(ServerHeader) + 5) == RDP_SERVER_VERSION, "server version\n");
    ok(*(ULONG *)(ServerGcc.Data + sizeof(ServerHeader) + 9) == 0x0B, "requested protocols echo\n");

    RdpWriterInit(&Response);
    RdpBuildConnectResponse(&Response, 0, &Result, ServerGcc.Data, ServerGcc.Size);
    ok(!Response.Error && Response.Data[0] == 0x7F && Response.Data[1] == 0x66, "connect response tag\n");

    RdpWriterFree(&Gcc);
    RdpWriterFree(&Body);
    RdpWriterFree(&Pdu);
    RdpWriterFree(&ServerGcc);
    RdpWriterFree(&Response);
}

static
VOID
TestClientInfo()
{
    RDP_WRITER Writer;
    RDP_CLIENT_INFO Info;
    ULONG Flags = RDP_INFO_MOUSE | RDP_INFO_UNICODE | RDP_INFO_AUTOLOGON;

    RdpWriterInit(&Writer);
    RdpWrite32(&Writer, 0);
    RdpWrite32(&Writer, Flags);
    RdpWrite16(&Writer, 6);
    RdpWrite16(&Writer, 10);
    RdpWrite16(&Writer, 4);
    RdpWrite16(&Writer, 0);
    RdpWrite16(&Writer, 0);
    RdpWriteBytes(&Writer, L"DOM", 8);
    RdpWriteBytes(&Writer, L"alice", 12);
    RdpWriteBytes(&Writer, L"pw", 6);
    RdpWrite16(&Writer, 0);
    RdpWrite16(&Writer, 0);
    RdpWrite16(&Writer, 2);
    RdpWrite16(&Writer, 16);
    RdpWriteBytes(&Writer, L"10.0.0.2", 16);

    ok(RdpParseClientInfo(Writer.Data, Writer.Size, &Info), "client info parse failed\n");
    ok(Info.Flags == Flags, "flags 0x%lx\n", Info.Flags);
    ok(!wcscmp(Info.Domain, L"DOM"), "domain %S\n", Info.Domain);
    ok(!wcscmp(Info.UserName, L"alice"), "user %S\n", Info.UserName);
    ok(!wcscmp(Info.Password, L"pw"), "password not read\n");
    ok(Info.ClientAddressFamily == 2, "family %u\n", Info.ClientAddressFamily);
    ok(!wcsncmp(Info.ClientAddress, L"10.0.0.2", 8), "address %S\n", Info.ClientAddress);
    ok(Writer.Data[18 + 8 + 12] == 0 && Writer.Data[18 + 8 + 12 + 2] == 0, "password left in the PDU\n");
    RdpWriterFree(&Writer);
}

static
VOID
TestShare()
{
    RDP_DEMAND_ACTIVE Demand;
    RDP_CONFIRM_ACTIVE Confirm;
    RDP_WRITER Writer;
    RDP_WRITER Caps;
    ULONG Start;

    ZeroMemory(&Demand, sizeof(Demand));
    Demand.ShareId = 0x000103EA;
    Demand.SessionId = 2;
    Demand.Width = 1024;
    Demand.Height = 768;
    Demand.Bpp = 32;
    Demand.MultiFragmentMaxSize = 0x0009482B;

    RdpWriterInit(&Writer);
    RdpBuildDemandActive(&Writer, &Demand);
    ok(!Writer.Error, "demand active failed\n");
    ok(*(USHORT *)Writer.Data == Writer.Size, "total length %u of %lu\n", *(USHORT *)Writer.Data, Writer.Size);
    ok(*(USHORT *)(Writer.Data + 2) == 0x11 && *(USHORT *)(Writer.Data + 4) == 0x03EA, "share control header\n");
    ok(*(ULONG *)(Writer.Data + 6) == 0x000103EA, "share id\n");
    ok(!memcmp(Writer.Data + 14, "RDP", 4), "source descriptor\n");
    ok(*(ULONG *)(Writer.Data + Writer.Size - 4) == 2, "session id\n");
    RdpWriterFree(&Writer);

    /* Confirm Active with general, input and multifragment capabilities */
    RdpWriterInit(&Caps);
    RdpWrite16(&Caps, 1);
    RdpWrite16(&Caps, 24);
    RdpWriteZero(&Caps, 10);
    RdpWrite16(&Caps, 0x041D);
    RdpWriteZero(&Caps, 8);
    RdpWrite16(&Caps, 13);
    RdpWrite16(&Caps, 88);
    RdpWrite16(&Caps, 0x0035);
    RdpWriteZero(&Caps, 82);
    RdpWrite16(&Caps, 26);
    RdpWrite16(&Caps, 8);
    RdpWrite32(&Caps, 0x00200000);

    RdpWriterInit(&Writer);
    RdpWrite16(&Writer, 0);
    RdpWrite16(&Writer, 0x13);
    RdpWrite16(&Writer, 1007);
    RdpWrite32(&Writer, 0x000103EA);
    RdpWrite16(&Writer, 0x03EA);
    RdpWrite16(&Writer, 6);
    RdpWrite16(&Writer, (USHORT)(Caps.Size + 4));
    RdpWriteBytes(&Writer, "MSTSC", 6);
    RdpWrite16(&Writer, 3);
    RdpWrite16(&Writer, 0);
    RdpWriteBytes(&Writer, Caps.Data, Caps.Size);
    RdpPatch16(&Writer, 0, (USHORT)Writer.Size);

    ok(RdpParseConfirmActive(Writer.Data, Writer.Size, &Confirm), "confirm active parse failed\n");
    ok(Confirm.ShareId == 0x000103EA && Confirm.OriginatorId == 0x03EA, "share %lx origin %x\n", Confirm.ShareId, Confirm.OriginatorId);
    ok(Confirm.GeneralExtraFlags == 0x041D, "extra flags 0x%x\n", Confirm.GeneralExtraFlags);
    ok(Confirm.InputFlags == 0x0035, "input flags 0x%lx\n", Confirm.InputFlags);
    ok(Confirm.MultiFragmentMaxSize == 0x00200000, "multifragment 0x%lx\n", Confirm.MultiFragmentMaxSize);
    ok(Confirm.VcChunkSize == RDP_CHANNEL_CHUNK_LENGTH, "chunk %lu\n", Confirm.VcChunkSize);
    RdpWriterFree(&Writer);
    RdpWriterFree(&Caps);

    /* Share data header: uncompressedLength carries the whole PDU length */
    RdpWriterInit(&Writer);
    Start = RdpBeginShareData(&Writer, 0x000103EA, RDP_STREAM_LOW, RDP_PDUTYPE2_SYNCHRONIZE, 0x03EA);
    RdpWrite16(&Writer, 1);
    RdpWrite16(&Writer, 0x03EA);
    RdpEndShareData(&Writer, Start);
    ok(Writer.Size == 22 && *(USHORT *)Writer.Data == 22 && *(USHORT *)(Writer.Data + 12) == 22, "share data lengths\n");
    ok(*(USHORT *)(Writer.Data + 2) == 0x17 && Writer.Data[14] == RDP_PDUTYPE2_SYNCHRONIZE, "share data type\n");
    RdpWriterFree(&Writer);
}

/* Input */

class CTestSink : public IRdpInputSink
{
public:
    ULONG KeyCount;
    ULONG MouseCount;
    ULONG Calls;
    KEYBOARD_INPUT_DATA Keys[32];
    MOUSE_INPUT_DATA Mice[32];

    CTestSink()
        : KeyCount(0),
          MouseCount(0),
          Calls(0)
    {
        ZeroMemory(Keys, sizeof(Keys));
        ZeroMemory(Mice, sizeof(Mice));
    }

    VOID Keyboard(_In_reads_(Count) const KEYBOARD_INPUT_DATA *Data, _In_ ULONG Count) override
    {
        Calls++;
        for (ULONG i = 0; i < Count && KeyCount < 32; i++)
            Keys[KeyCount++] = Data[i];
    }

    VOID Mouse(_In_reads_(Count) const MOUSE_INPUT_DATA *Data, _In_ ULONG Count) override
    {
        Calls++;
        for (ULONG i = 0; i < Count && MouseCount < 32; i++)
            Mice[MouseCount++] = Data[i];
    }
};

static
VOID
TestFastPathInput()
{
    static const BYTE Pdu[] =
    {
        0x18, 0x13,
        0x00, 0x2A,                                  /* shift down */
        0x00, 0x1E,                                  /* A down */
        0x01, 0x1E,                                  /* A up */
        0x80, 0xE9, 0x00,                            /* unicode e acute */
        0x20, 0x00, 0x08, 0x00, 0x02, 0x80, 0x01,    /* move to 512,384 */
        0x64,                                        /* sync, caps lock on */
    };
    RDP_INPUT_STATE State;
    CTestSink Sink;

    ZeroMemory(&State, sizeof(State));
    State.Width = 1024;
    State.Height = 768;
    State.Normalize = TRUE;

    ok(RdpDecodeFastPathInput(&State, Pdu, sizeof(Pdu), &Sink), "decode failed\n");
    ok(Sink.KeyCount == 6, "keys %lu\n", Sink.KeyCount);
    ok(Sink.MouseCount == 1, "mice %lu\n", Sink.MouseCount);
    if (Sink.KeyCount == 6 && Sink.MouseCount == 1)
    {
        ok(Sink.Keys[0].MakeCode == 0x2A && Sink.Keys[0].Flags == KEY_MAKE, "key 0\n");
        ok(Sink.Keys[2].MakeCode == 0x1E && Sink.Keys[2].Flags == KEY_BREAK, "key 2\n");
        ok(Sink.Keys[3].MakeCode == 0xE9 && Sink.Keys[3].Flags == 0x20, "unicode key 0x%x 0x%x\n", Sink.Keys[3].MakeCode, Sink.Keys[3].Flags);
        ok(Sink.Mice[0].Flags == (MOUSE_MOVE_ABSOLUTE | MOUSE_VIRTUAL_DESKTOP) && Sink.Mice[0].ButtonFlags == 0,
           "mouse flags 0x%x 0x%x\n", Sink.Mice[0].Flags, Sink.Mice[0].ButtonFlags);
        ok(Sink.Mice[0].LastX == 32800 && Sink.Mice[0].LastY == 32810, "position %ld,%ld\n", Sink.Mice[0].LastX, Sink.Mice[0].LastY);
        /* Sync lets go of shift first, then sets the lights */
        ok(Sink.Keys[4].MakeCode == 0x2A && Sink.Keys[4].Flags == KEY_BREAK, "sync release 0x%x 0x%x\n", Sink.Keys[4].MakeCode, Sink.Keys[4].Flags);
        ok(Sink.Keys[5].MakeCode == 0xFF && Sink.Keys[5].Flags == 0x0008 && Sink.Keys[5].ExtraInformation == 4,
           "sync record 0x%x 0x%x %lu\n", Sink.Keys[5].MakeCode, Sink.Keys[5].Flags, Sink.Keys[5].ExtraInformation);
    }
}

static
VOID
TestSlowPathInput()
{
    RDP_INPUT_STATE State;
    RDP_WRITER Writer;
    CTestSink Sink;

    ZeroMemory(&State, sizeof(State));
    State.Width = 800;
    State.Height = 600;
    State.Normalize = TRUE;

    RdpWriterInit(&Writer);
    RdpWrite16(&Writer, 5);
    RdpWrite16(&Writer, 0);
    /* left up while not down: dropped */
    RdpWrite32(&Writer, 0);
    RdpWrite16(&Writer, 0x8001);
    RdpWrite16(&Writer, 0x1000);
    RdpWrite16(&Writer, 10);
    RdpWrite16(&Writer, 10);
    /* left down */
    RdpWrite32(&Writer, 0);
    RdpWrite16(&Writer, 0x8001);
    RdpWrite16(&Writer, 0x9000);
    RdpWrite16(&Writer, 10);
    RdpWrite16(&Writer, 10);
    /* wheel down 120 */
    RdpWrite32(&Writer, 0);
    RdpWrite16(&Writer, 0x8001);
    RdpWrite16(&Writer, 0x0388);
    RdpWrite16(&Writer, 0);
    RdpWrite16(&Writer, 0);
    /* extended button 1 down */
    RdpWrite32(&Writer, 0);
    RdpWrite16(&Writer, 0x8002);
    RdpWrite16(&Writer, 0x8001);
    RdpWrite16(&Writer, 10);
    RdpWrite16(&Writer, 10);
    /* extended scancode up: right ctrl */
    RdpWrite32(&Writer, 0);
    RdpWrite16(&Writer, 0x0004);
    RdpWrite16(&Writer, 0xC100);
    RdpWrite16(&Writer, 0x1D);
    RdpWrite16(&Writer, 0);

    ok(RdpDecodeSlowPathInput(&State, Writer.Data, Writer.Size, &Sink), "decode failed\n");
    ok(Sink.MouseCount == 3, "mice %lu\n", Sink.MouseCount);
    ok(Sink.KeyCount == 1, "keys %lu\n", Sink.KeyCount);
    if (Sink.MouseCount == 3)
    {
        ok(Sink.Mice[0].ButtonFlags == MOUSE_LEFT_BUTTON_DOWN, "left 0x%x\n", Sink.Mice[0].ButtonFlags);
        ok(Sink.Mice[1].ButtonFlags == MOUSE_WHEEL && Sink.Mice[1].ButtonData == 0xFF88,
           "wheel 0x%x 0x%x\n", Sink.Mice[1].ButtonFlags, Sink.Mice[1].ButtonData);
        ok(Sink.Mice[2].ButtonFlags == MOUSE_BUTTON_4_DOWN, "x1 0x%x\n", Sink.Mice[2].ButtonFlags);
    }
    if (Sink.KeyCount == 1)
        ok(Sink.Keys[0].MakeCode == 0x1D && Sink.Keys[0].Flags == (KEY_BREAK | KEY_E0), "ctrl 0x%x\n", Sink.Keys[0].Flags);
    RdpWriterFree(&Writer);
}

static
VOID
TestDvc()
{
    static const BYTE Caps[] = { 0x50, 0x00, 0x03, 0x00, 0x33, 0x33, 0x11, 0x11, 0x3D, 0x0A, 0xA7, 0x04 };
    static const BYTE Create[] = { 0x10, 0x03, 'e', 'c', 'h', 'o', 0x00 };
    static const BYTE Close[] = { 0x40, 0x03 };
    BYTE Payload[3000];
    RDP_WRITER Writer;
    ULONG Carried;

    RdpWriterInit(&Writer);
    RdpBuildDvcCapsRequest(&Writer);
    ok(BytesEqual(&Writer, Caps, sizeof(Caps)), "caps request\n");
    RdpWriterFree(&Writer);

    RdpWriterInit(&Writer);
    RdpBuildDvcCreateRequest(&Writer, 3, 0, "echo");
    ok(BytesEqual(&Writer, Create, sizeof(Create)), "create request\n");
    RdpWriterFree(&Writer);

    RdpWriterInit(&Writer);
    RdpBuildDvcClose(&Writer, 3);
    ok(BytesEqual(&Writer, Close, sizeof(Close)), "close request\n");
    RdpWriterFree(&Writer);

    FillMemory(Payload, sizeof(Payload), 0x5A);

    RdpWriterInit(&Writer);
    Carried = RdpBuildDvcData(&Writer, 3, Payload, 10, 0, RDP_DVC_MAX_PDU);
    ok(Carried == 10 && Writer.Size == 12 && Writer.Data[0] == 0x30 && Writer.Data[1] == 3, "small data\n");
    RdpWriterFree(&Writer);

    RdpWriterInit(&Writer);
    Carried = RdpBuildDvcData(&Writer, 3, Payload, sizeof(Payload), 0, RDP_DVC_MAX_PDU);
    ok(Writer.Data[0] == 0x24 && *(USHORT *)(Writer.Data + 2) == sizeof(Payload), "data first header 0x%x\n", Writer.Data[0]);
    ok(Writer.Size == RDP_DVC_MAX_PDU && Carried == RDP_DVC_MAX_PDU - 4, "data first %lu %lu\n", Writer.Size, Carried);
    RdpWriterFree(&Writer);

    RdpWriterInit(&Writer);
    Carried = RdpBuildDvcData(&Writer, 3, Payload, sizeof(Payload), RDP_DVC_MAX_PDU - 4, RDP_DVC_MAX_PDU);
    ok(Writer.Data[0] == 0x30 && Carried == sizeof(Payload) - (RDP_DVC_MAX_PDU - 4), "data rest %lu\n", Carried);
    RdpWriterFree(&Writer);
}

static
VOID
TestBulk()
{
    /* "abc" as literals, then distance 3 length 3 */
    static const BYTE Mppc[] = { 0x61, 0x62, 0x63, 0xF0, 0xC0 };
    /* Literal 'a', then distance 1 length 3, four bits of padding */
    static const BYTE Rdp8[] = { 0xE0, 0x24, 0x30, 0xC4, 0x20, 0x04 };
    static const BYTE Rdp8Plain[] = { 0xE0, 0x04, 'h', 'i' };
    PRDP_MPPC_CONTEXT Context;
    RDP8_CONTEXT Rdp8Context;
    const BYTE *Output;
    ULONG OutputSize;
    RDP_WRITER Writer;

    Context = (PRDP_MPPC_CONTEXT)RdpWdAlloc(sizeof(*Context));
    ok(Context != NULL, "no memory\n");
    if (!Context)
        return;
    ok(RdpMppcDecompress(Context, Mppc, sizeof(Mppc), RDP_MPPC_COMPRESSED | RDP_MPPC_FLUSHED, &Output, &OutputSize),
       "MPPC failed\n");
    ok(OutputSize == 6 && !memcmp(Output, "abcabc", 6), "MPPC output %lu\n", OutputSize);
    RdpWdFree(Context);

    ZeroMemory(&Rdp8Context, sizeof(Rdp8Context));
    RdpWriterInit(&Writer);
    ok(RdpRdp8Decompress(&Rdp8Context, Rdp8Plain, sizeof(Rdp8Plain), &Writer), "RDP8 plain failed\n");
    ok(RdpRdp8Decompress(&Rdp8Context, Rdp8, sizeof(Rdp8), &Writer), "RDP8 failed\n");
    ok(Writer.Size == 6 && !memcmp(Writer.Data, "hiaaaa", 6), "RDP8 output %lu\n", Writer.Size);
    RdpWriterFree(&Writer);
    RdpRdp8Free(&Rdp8Context);
}

START_TEST(codec)
{
    TestX224();
    TestMcsConnect();
    TestClientInfo();
    TestShare();
    TestFastPathInput();
    TestSlowPathInput();
    TestDvc();
    TestBulk();
}
