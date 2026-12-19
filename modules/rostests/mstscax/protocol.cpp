#include "wire.h"
#include <stdio.h>

using namespace Rdp;

#define CHECK(Condition) do { if (!(Condition)) return __LINE__; } while (0)

static const BYTE RequestBytes[] =
{
    0x03, 0x00, 0x00, 0x13, 0x0e, 0xe0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01,
    0x00, 0x08, 0x00, 0x0b, 0x00, 0x00, 0x00
};

static BYTE Confirm[] =
{
    0x03, 0x00, 0x00, 0x13, 0x0e, 0xd0, 0x00, 0x00, 0x12, 0x34, 0x00, 0x02,
    0x0f, 0x08, 0x00, 0x08, 0x00, 0x00, 0x00
};

static const BYTE Response[] =
{
    0x03, 0x00, 0x00, 0x68, 0x02, 0xf0, 0x80, 0x7f, 0x66, 0x5e, 0x0a, 0x01,
    0x00, 0x02, 0x01, 0x00, 0x30, 0x1a, 0x02, 0x01, 0x22, 0x02, 0x01, 0x03,
    0x02, 0x01, 0x00, 0x02, 0x01, 0x01, 0x02, 0x01, 0x00, 0x02, 0x01, 0x01,
    0x02, 0x03, 0x00, 0xff, 0xf8, 0x02, 0x01, 0x02, 0x04, 0x3a, 0x00, 0x05,
    0x00, 0x14, 0x7c, 0x00, 0x01, 0x2a, 0x14, 0x76, 0x0a, 0x01, 0x01, 0x00,
    0x01, 0xc0, 0x00, 0x4d, 0x63, 0x44, 0x6e, 0x24, 0x01, 0x0c, 0x10, 0x00,
    0x11, 0x00, 0x08, 0x00, 0x0b, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00,
    0x03, 0x0c, 0x08, 0x00, 0xeb, 0x03, 0x00, 0x00, 0x02, 0x0c, 0x0c, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

static const BYTE Attach[] =
{
    0x03, 0x00, 0x00, 0x0b, 0x02, 0xf0, 0x80, 0x2e, 0x00, 0x00, 0x03
};

static const BYTE UserJoin[] =
{
    0x03, 0x00, 0x00, 0x0f, 0x02, 0xf0, 0x80, 0x3e, 0x00, 0x00, 0x03, 0x03,
    0xec, 0x03, 0xec
};

static const BYTE GlobalJoin[] =
{
    0x03, 0x00, 0x00, 0x0f, 0x02, 0xf0, 0x80, 0x3e, 0x00, 0x00, 0x03, 0x03,
    0xeb, 0x03, 0xeb
};

static const BYTE ValidClient[] =
{
    0x03, 0x00, 0x00, 0x22, 0x02, 0xf0, 0x80, 0x68, 0x00, 0x01, 0x03, 0xeb,
    0x70, 0x14, 0x80, 0x00, 0x00, 0x00, 0xff, 0x03, 0x10, 0x00, 0x07, 0x00,
    0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00
};

static const BYTE Demand[] =
{
    0x03, 0x00, 0x00, 0x5c, 0x02, 0xf0, 0x80, 0x68, 0x00, 0x01, 0x03, 0xeb,
    0x70, 0x4e, 0x4e, 0x00, 0x11, 0x00, 0xea, 0x03, 0xea, 0x03, 0x01, 0x00,
    0x04, 0x00, 0x38, 0x00, 0x52, 0x44, 0x50, 0x00, 0x02, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x18, 0x00, 0x01, 0x00, 0x03, 0x00, 0x00, 0x02, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x02, 0x00, 0x1c, 0x00, 0x18, 0x00, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00,
    0x00, 0x05, 0xd0, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00
};

static const BYTE SyncReply[] =
{
    0x03, 0x00, 0x00, 0x24, 0x02, 0xf0, 0x80, 0x68, 0x00, 0x01, 0x03, 0xeb,
    0x70, 0x16, 0x16, 0x00, 0x17, 0x00, 0xea, 0x03, 0xea, 0x03, 0x01, 0x00,
    0x00, 0x01, 0x16, 0x00, 0x1f, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00
};

static const BYTE CooperateReply[] =
{
    0x03, 0x00, 0x00, 0x28, 0x02, 0xf0, 0x80, 0x68, 0x00, 0x01, 0x03, 0xeb,
    0x70, 0x1a, 0x1a, 0x00, 0x17, 0x00, 0xea, 0x03, 0xea, 0x03, 0x01, 0x00,
    0x00, 0x01, 0x1a, 0x00, 0x14, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00
};

static const BYTE Grant[] =
{
    0x03, 0x00, 0x00, 0x28, 0x02, 0xf0, 0x80, 0x68, 0x00, 0x01, 0x03, 0xeb,
    0x70, 0x1a, 0x1a, 0x00, 0x17, 0x00, 0xea, 0x03, 0xea, 0x03, 0x01, 0x00,
    0x00, 0x01, 0x1a, 0x00, 0x14, 0x00, 0x00, 0x00, 0x02, 0x00, 0xec, 0x03,
    0xea, 0x03, 0x00, 0x00
};

static const BYTE MapReply[] =
{
    0x03, 0x00, 0x00, 0x28, 0x02, 0xf0, 0x80, 0x68, 0x00, 0x01, 0x03, 0xeb,
    0x70, 0x1a, 0x1a, 0x00, 0x17, 0x00, 0xea, 0x03, 0xea, 0x03, 0x01, 0x00,
    0x00, 0x01, 0x1a, 0x00, 0x28, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x03, 0x00, 0x04, 0x00
};

static const BYTE Bitmap[] =
{
    0x03, 0x00, 0x00, 0x3e, 0x02, 0xf0, 0x80, 0x68, 0x00, 0x01, 0x03, 0xeb,
    0x70, 0x30, 0x30, 0x00, 0x17, 0x00, 0xea, 0x03, 0xea, 0x03, 0x01, 0x00,
    0x00, 0x01, 0x30, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x02, 0x00, 0x02, 0x00,
    0x10, 0x00, 0x00, 0x00, 0x08, 0x00, 0x1f, 0x00, 0xff, 0xff, 0x00, 0xf8,
    0xe0, 0x07
};

static const BYTE DynamicResponse[] =
{
    0x03, 0x00, 0x00, 0x6c, 0x02, 0xf0, 0x80, 0x7f, 0x66, 0x62, 0x0a, 0x01,
    0x00, 0x02, 0x01, 0x00, 0x30, 0x1a, 0x02, 0x01, 0x22, 0x02, 0x01, 0x03,
    0x02, 0x01, 0x00, 0x02, 0x01, 0x01, 0x02, 0x01, 0x00, 0x02, 0x01, 0x01,
    0x02, 0x03, 0x00, 0xff, 0xf8, 0x02, 0x01, 0x02, 0x04, 0x3e, 0x00, 0x05,
    0x00, 0x14, 0x7c, 0x00, 0x01, 0x2a, 0x14, 0x76, 0x0a, 0x01, 0x01, 0x00,
    0x01, 0xc0, 0x00, 0x4d, 0x63, 0x44, 0x6e, 0x28, 0x01, 0x0c, 0x10, 0x00,
    0x11, 0x00, 0x08, 0x00, 0x0b, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00,
    0x03, 0x0c, 0x0c, 0x00, 0xeb, 0x03, 0x01, 0x00, 0xec, 0x03, 0x00, 0x00,
    0x02, 0x0c, 0x0c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

static const BYTE DynamicCaps[] =
{
    0x03, 0x00, 0x00, 0x22, 0x02, 0xf0, 0x80, 0x68, 0x00, 0x01, 0x03, 0xec,
    0x70, 0x14, 0x0c, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x50, 0x00,
    0x03, 0x00, 0x33, 0x33, 0x11, 0x11, 0x3d, 0x0a, 0xa7, 0x04
};

static const BYTE OpenGraphics[] =
{
    0x03, 0x00, 0x00, 0x3a, 0x02, 0xf0, 0x80, 0x68, 0x00, 0x01, 0x03, 0xec,
    0x70, 0x2c, 0x24, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x10, 0x01,
    0x4d, 0x69, 0x63, 0x72, 0x6f, 0x73, 0x6f, 0x66, 0x74, 0x3a, 0x3a, 0x57,
    0x69, 0x6e, 0x64, 0x6f, 0x77, 0x73, 0x3a, 0x3a, 0x52, 0x44, 0x53, 0x3a,
    0x3a, 0x47, 0x72, 0x61, 0x70, 0x68, 0x69, 0x63, 0x73, 0x00
};

static const BYTE Version[] =
{
    0x03, 0x00, 0x00, 0x2e, 0x02, 0xf0, 0x80, 0x68, 0x00, 0x01, 0x03, 0xec,
    0x70, 0x20, 0x18, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x30, 0x01,
    0xe0, 0x04, 0x13, 0x00, 0x00, 0x00, 0x14, 0x00, 0x00, 0x00, 0x04, 0x00,
    0x08, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

static const BYTE Surface[] =
{
    0x03, 0x00, 0x00, 0x29, 0x02, 0xf0, 0x80, 0x68, 0x00, 0x01, 0x03, 0xec,
    0x70, 0x1b, 0x13, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x30, 0x01,
    0xe0, 0x04, 0x09, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00, 0x01, 0x00,
    0x02, 0x00, 0x02, 0x00, 0x20
};

static const BYTE MapSurface[] =
{
    0x03, 0x00, 0x00, 0x2e, 0x02, 0xf0, 0x80, 0x68, 0x00, 0x01, 0x03, 0xec,
    0x70, 0x20, 0x18, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x30, 0x01,
    0xe0, 0x04, 0x0f, 0x00, 0x00, 0x00, 0x14, 0x00, 0x00, 0x00, 0x01, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

static const BYTE Start[] =
{
    0x03, 0x00, 0x00, 0x2a, 0x02, 0xf0, 0x80, 0x68, 0x00, 0x01, 0x03, 0xec,
    0x70, 0x1c, 0x14, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x30, 0x01,
    0xe0, 0x04, 0x0b, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x07, 0x00, 0x00, 0x00
};

static const BYTE Solid[] =
{
    0x03, 0x00, 0x00, 0x32, 0x02, 0xf0, 0x80, 0x68, 0x00, 0x01, 0x03, 0xec,
    0x70, 0x24, 0x1c, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x30, 0x01,
    0xe0, 0x04, 0x04, 0x00, 0x00, 0x00, 0x18, 0x00, 0x00, 0x00, 0x01, 0x00,
    0x33, 0x22, 0x11, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00,
    0x02, 0x00
};

static const BYTE First[] =
{
    0x03, 0x00, 0x00, 0x26, 0x02, 0xf0, 0x80, 0x68, 0x00, 0x01, 0x03, 0xec,
    0x70, 0x18, 0x10, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x20, 0x01,
    0x2b, 0xe0, 0x04, 0x01, 0x00, 0x00, 0x00, 0x29, 0x00, 0x00, 0x00, 0x01,
    0x00, 0x00
};

static const BYTE Last[] =
{
    0x03, 0x00, 0x00, 0x36, 0x02, 0xf0, 0x80, 0x68, 0x00, 0x01, 0x03, 0xec,
    0x70, 0x28, 0x20, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x30, 0x01,
    0x00, 0x20, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x02, 0x00, 0x10, 0x00,
    0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x03, 0x00,
    0x00, 0x00, 0x04, 0x00, 0x00, 0x00
};

static const BYTE Move[] =
{
    0x03, 0x00, 0x00, 0x34, 0x02, 0xf0, 0x80, 0x68, 0x00, 0x01, 0x03, 0xec,
    0x70, 0x26, 0x1e, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x30, 0x01,
    0xe0, 0x04, 0x05, 0x00, 0x00, 0x00, 0x1a, 0x00, 0x00, 0x00, 0x01, 0x00,
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x01, 0x00, 0x01, 0x00,
    0x00, 0x00, 0x01, 0x00
};

static const BYTE End[] =
{
    0x03, 0x00, 0x00, 0x26, 0x02, 0xf0, 0x80, 0x68, 0x00, 0x01, 0x03, 0xec,
    0x70, 0x18, 0x10, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x30, 0x01,
    0xe0, 0x04, 0x0c, 0x00, 0x00, 0x00, 0x0c, 0x00, 0x00, 0x00, 0x07, 0x00,
    0x00, 0x00
};

static const BYTE PlanarRaw[] =
{
    0x03, 0x00, 0x00, 0x40, 0x02, 0xf0, 0x80, 0x68, 0x00, 0x01, 0x03, 0xec,
    0x70, 0x32, 0x2a, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x30, 0x01,
    0xe0, 0x04, 0x01, 0x00, 0x00, 0x00, 0x26, 0x00, 0x00, 0x00, 0x01, 0x00,
    0x0a, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x02, 0x00, 0x0d,
    0x00, 0x00, 0x00, 0x20, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
    0x09, 0x0a, 0x0b, 0x0c
};

static const BYTE PlanarEncoded[] =
{
    0x03, 0x00, 0x00, 0x46, 0x02, 0xf0, 0x80, 0x68, 0x00, 0x01, 0x03, 0xec,
    0x70, 0x38, 0x30, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x30, 0x01,
    0xe0, 0x04, 0x01, 0x00, 0x00, 0x00, 0x2c, 0x00, 0x00, 0x00, 0x01, 0x00,
    0x0a, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x02, 0x00, 0x13,
    0x00, 0x00, 0x00, 0x30, 0x20, 0x01, 0x02, 0x20, 0x04, 0x04, 0x20, 0x05,
    0x06, 0x20, 0x04, 0x04, 0x20, 0x09, 0x0a, 0x20, 0x04, 0x04
};

template<size_t N>
static bool
CheckReply(
    _Inout_ Connection *State,
    _In_reads_(N) const BYTE (&Data)[N])
{
    for (ULONG Length = 0; Length < N; ++Length)
    {
        Connection Copy = *State;
        if (Copy.Read(Data, Length) || Copy.Next != Failed)
            return false;
    }
    return State->Read(Data, N);
}

template<size_t N>
static bool
CheckBitmap(
    _Inout_ Connection *State,
    _In_ BYTE Codec,
    _In_reads_(N) const BYTE (&Payload)[N])
{
    BYTE Packet[51 + N];
    CopyMemory(Packet, PlanarRaw, 51);
    Packet[3] = sizeof(Packet);
    Packet[13] = sizeof(Packet) - 14;
    Packet[14] = sizeof(Packet) - 22;
    Packet[30] = sizeof(Packet) - 26;
    Packet[36] = Codec;
    Packet[38] = 0x21;
    Packet[47] = N;
    CopyMemory(Packet + 51, Payload, N);
    return CheckReply(State, Packet);
}

template<size_t N>
static bool
CheckGraphicsCommand(
    _Inout_ Connection *State,
    _In_ BYTE Command,
    _In_reads_(N) const BYTE (&Body)[N])
{
    BYTE Packet[34 + N];
    CopyMemory(Packet, Surface, 34);
    Packet[3] = sizeof(Packet);
    Packet[13] = sizeof(Packet) - 14;
    Packet[14] = sizeof(Packet) - 22;
    Packet[26] = Command;
    Packet[30] = 8 + N;
    CopyMemory(Packet + 34, Body, N);
    return CheckReply(State, Packet);
}

struct TestDecoder : VideoDecoder
{
    ULONG Calls = 0;

    HRESULT
    Open(
        _In_ ULONG Width,
        _In_ ULONG Height) override
    {
        return Width == 2 && Height == 2 ? S_OK : E_FAIL;
    }

    HRESULT
    Decode(
        _Inout_ Connection &State,
        _In_reads_bytes_(Size) const BYTE *Data,
        _In_ ULONG Size) override
    {
        ++Calls;
        return State.Pixels && Size == 13 && Data[0] == 0x20 ? S_OK : E_FAIL;
    }

    void Reset() override
    {
        Calls = 0;
    }
};

extern "C" __declspec(dllexport)
int ProtocolTests()
{
    Packet Buffer;
    for (ULONG ProtocolId = 0; ProtocolId < 16; ++ProtocolId)
    {
        Connection State = {};
        Confirm[15] = (BYTE)ProtocolId;
        CHECK(State.Write(&Buffer));
        CHECK(Buffer.Size == sizeof(RequestBytes));
        for (ULONG Index = 0; Index < Buffer.Size; ++Index)
            CHECK(Buffer.Data[Index] == RequestBytes[Index]);
        if (ProtocolId != Tls && ProtocolId != Hybrid && ProtocolId != HybridEx)
        {
            CHECK(!State.Read(Confirm, sizeof(Confirm)));
            CHECK(State.Next == Failed);
            continue;
        }
        CHECK(CheckReply(&State, Confirm));
        CHECK(State.Next == Security && State.Selected == ProtocolId);
        CHECK(!State.Write(&Buffer));
        CHECK(State.SecurityComplete());
        CHECK(!State.SecurityComplete());
        if (ProtocolId == HybridEx)
        {
            Connection Denied = State;
            static const BYTE Reject[] = {5, 0, 0, 0};
            static const BYTE Accept[] = {0, 0, 0, 0};
            CHECK(!Denied.Read(Reject, sizeof(Reject)));
            CHECK(Denied.Failure == 5);
            CHECK(CheckReply(&State, Accept));
        }
        CHECK(State.Next == ConnectInitial);
        State.Width = 1280;
        State.Height = 720;
        State.Depth = 32;
        CHECK(State.Write(&Buffer));
        CHECK(FrameSize(Buffer.Data, Buffer.Size) == Buffer.Size);
        CHECK(Buffer.Size > 248 && Buffer.Data[7] == 0x7f && Buffer.Data[8] == 0x65);
        const BYTE *Core = Buffer.Data + Buffer.Size - 248;
        CHECK(Core[0] == 1 && Core[1] == 0xc0 && Core[2] == 216);
        CHECK(Core[8] == 0 && Core[9] == 5 && Core[10] == 0xd0 && Core[11] == 2);
        CHECK(Core[212] == ProtocolId && Core[216] == 2 && Core[217] == 0xc0);
        CHECK(CheckReply(&State, Response));
        CHECK(State.Global == 1003);
        CHECK(State.Write(&Buffer) && Buffer.Size == 12 && Buffer.Data[7] == 4);
        CHECK(State.Write(&Buffer) && Buffer.Size == 8 && Buffer.Data[7] == 0x28);
        CHECK(CheckReply(&State, Attach));
        CHECK(State.Write(&Buffer) && Buffer.Size == 12 && Buffer.Data[11] == 0xec);
        Connection WrongChannel = State;
        CHECK(!WrongChannel.Read(GlobalJoin, sizeof(GlobalJoin)));
        CHECK(CheckReply(&State, UserJoin));
        CHECK(State.Write(&Buffer) && Buffer.Data[11] == 0xeb);
        CHECK(CheckReply(&State, GlobalJoin));
        CHECK(State.Write(&Buffer) && Buffer.Size == 239);
        CHECK(Buffer.Data[13] == 0x80 && Buffer.Data[14] == 224);
        CHECK(CheckReply(&State, ValidClient));
        CHECK(State.Next == DemandActive);
        BYTE Notice[sizeof(SyncReply)];
        CopyMemory(Notice, SyncReply, sizeof(Notice));
        Notice[12] = 0xf0;
        ZeroMemory(Notice + 18, 6);
        Notice[28] = 54;
        Notice[32] = 1;
        Notice[33] = 4;
        CHECK(CheckReply(&State, Notice) && State.Next == DemandActive && State.Awaiting);
        Notice[28] = 47;
        Connection Refused = State;
        CHECK(!Refused.Read(Notice, sizeof(Notice)) && Refused.ErrorInfo == 0x401);
        ZeroMemory(Notice + 32, 4);
        CHECK(CheckReply(&State, Notice) && State.Next == DemandActive && State.Awaiting);
        Notice[12] = 0x50;
        Refused = State;
        CHECK(!Refused.Read(Notice, sizeof(Notice)));
        CHECK(CheckReply(&State, Demand));
        CHECK(State.Next == ConfirmActive && State.Share == 66538 && State.Depth == 24);
        CHECK(State.Write(&Buffer));
        CHECK(Buffer.Size == 459 && Buffer.Data[17] == 0x13);
        CHECK(Buffer.Data[25] == 0xea && Buffer.Data[26] == 3);
        CHECK(Buffer.Data[27] == 6 && Buffer.Data[28] == 0);
        CHECK(Buffer.Data[29] + 256u * Buffer.Data[30] == Buffer.Size - 37);
        CHECK(Buffer.Data[37] == 16 && Buffer.Data[38] == 0);
        static const BYTE Lengths[] =
        {
            0, 24, 28, 88, 40, 12, 0, 12, 10, 8, 8, 0, 8, 88, 8, 8, 52, 12, 0, 0, 12
        };
        bool Seen[ARRAYSIZE(Lengths)] = {};
        ULONG Offset = 41;
        for (ULONG Index = 0; Index < Buffer.Data[37]; ++Index)
        {
            CHECK(Offset + 4 <= Buffer.Size);
            const BYTE *Set = Buffer.Data + Offset;
            ULONG Type = Set[0] + 256u * Set[1];
            CHECK(Type < ARRAYSIZE(Lengths) && Lengths[Type] && !Seen[Type]);
            Seen[Type] = true;
            CHECK(Set[2] + 256u * Set[3] == Lengths[Type] && Offset + Lengths[Type] <= Buffer.Size);
            if (Type == 3)
                CHECK((Set[34] & 0x0a) == 0x0a);
            if (Type == 20)
                CHECK(!Set[4] && Set[8] == 0x40 && Set[9] == 6);
            Offset += Lengths[Type];
        }
        CHECK(Offset == Buffer.Size);
        CHECK(State.Write(&Buffer) && Buffer.Data[28] == 31);
        CHECK(State.Write(&Buffer) && Buffer.Data[32] == 4);
        CHECK(State.Write(&Buffer) && Buffer.Data[32] == 1);
        CHECK(State.Write(&Buffer) && Buffer.Data[28] == 39);
        CHECK(CheckReply(&State, SyncReply));
        CHECK(CheckReply(&State, CooperateReply));
        CHECK(CheckReply(&State, Grant));
        CHECK(CheckReply(&State, MapReply));
        CHECK(State.Next == Active);
        ULONG Pixels[4] = {};
        State.Width = 2;
        State.Height = 2;
        State.Pixels = Pixels;
        CHECK(CheckReply(&State, Bitmap));
        CHECK(State.Generation == 1 && State.Next == Active);
        CHECK(Pixels[0] == 0xff0000 && Pixels[1] == 0x00ff00);
        CHECK(Pixels[2] == 0x0000ff && Pixels[3] == 0xffffff);

        BYTE Compressed[58];
        for (ULONG Index = 0; Index < sizeof(Compressed); ++Index)
            Compressed[Index] = Bitmap[Index];
        Compressed[3] = sizeof(Compressed);
        Compressed[13] = Compressed[14] = Compressed[26] = 44;
        Compressed[50] = 1;
        Compressed[51] = 4;
        Compressed[52] = 4;
        Compressed[54] = 0x62;
        Compressed[55] = 0;
        Compressed[56] = 0xf8;
        Compressed[57] = 0x22;
        CHECK(CheckReply(&State, Compressed));
        CHECK(Pixels[0] == 0x00ffff && Pixels[1] == 0x00ffff);
        CHECK(Pixels[2] == 0xff0000 && Pixels[3] == 0xff0000);
        CHECK(State.Generation == 2);
        Compressed[57] = 0x23;
        CHECK(!State.Read(Compressed, sizeof(Compressed)));
    }

    static Graphics Display;
    const BYTE BackReference[] = {0xe0, 0x24, 0x88, 0xc0, 5};
    CHECK(!Display.Expand(BackReference, sizeof(BackReference)));
    Display.Cursor = 2499998;
    const BYTE Raw[] = {0xe0, 4, 'X', 'Y', 'Z'};
    CHECK(Display.Expand(Raw, sizeof(Raw)) && Display.Cursor == 1);
    CHECK(Display.Expand(BackReference, sizeof(BackReference)));
    CHECK(Display.ExpandedSize == 3 && !memcmp(Display.Expanded, "XYZ", 3));
    const BYTE Run[] = {0xe0, 0x24, 0x88, 0, 1, 0x80, 'a', 'b', 'c', 0};
    CHECK(Display.Expand(Run, sizeof(Run)) && Display.ExpandedSize == 3);
    CHECK(!memcmp(Display.Expanded, "abc", 3));
    const BYTE Overlap[] = {0xe0, 0x24, 0x20, 0x90, 0x88, 0x71, 0x1f, 0xb2, 1};
    CHECK(Display.Expand(Overlap, sizeof(Overlap)) && Display.ExpandedSize == 60);
    for (ULONG Index = 0; Index < 60; ++Index)
        CHECK(Display.Expanded[Index] == 'A' + Index % 3);
    const BYTE Multi[] =
    {
        0xe1, 3, 0, 43, 0, 0, 0, 17, 0, 0, 0, 4, 'T', 'h', 'e', ' ',
        'q', 'u', 'i', 'c', 'k', ' ', 'b', 'r', 'o', 'w', 'n', ' ',
        14, 0, 0, 0, 4, 'f', 'o', 'x', ' ', 'j', 'u', 'm', 'p', 's', ' ', 'o', 'v', 'e',
        16, 0, 0, 0, 0x24, 0x39, 8, 0x0e, 0x91, 0xf8, 0xd8, 0x61, 0x3d, 0x1e, 0x44,
        6, 0x43, 0x79, 0x9c, 2
    };
    CHECK(Display.Expand(Multi, sizeof(Multi)) && Display.ExpandedSize == 43);
    CHECK(!memcmp(Display.Expanded, "The quick brown fox jumps over the lazy dog", 43));
    CHECK(!Display.Expand(Multi, sizeof(Multi) - 1));
    const BYTE Invalid[] = {0xe0, 0x24, 0xff, 8};
    CHECK(!Display.Expand(Invalid, sizeof(Invalid)));
    Connection Session = {};
    Session.Next = ConnectInitial;
    Session.Awaiting = true;
    CHECK(CheckReply(&Session, DynamicResponse));
    CHECK(Session.Dynamic == 1004 && Session.Global == 1003);
    Session.User = 4;
    Session.Next = JoinDynamic;
    CHECK(Session.Write(&Buffer) && Buffer.Data[11] == 0xec);
    Session.Next = Active;
    Session.Display = &Display;
    ULONG Image[4] = {};
    Session.Pixels = Image;
    Session.Width = Session.Height = 2;
    CHECK(CheckReply(&Session, DynamicCaps));
    CHECK(Session.WriteReply(&Buffer) && Buffer.Data[22] == 0x50);
    Connection VideoSession = Session;
    static Graphics Graphics81;
    TestDecoder Decoder;
    VideoSession.Display = &Graphics81;
    Graphics81.Video = &Decoder;
    CHECK(CheckReply(&VideoSession, OpenGraphics));
    CHECK(VideoSession.WriteReply(&Buffer));
    CHECK(VideoSession.WriteReply(&Buffer) && Buffer.Size == 58);
    CHECK(Buffer.Data[32] == 2 && Buffer.Data[46] == 5 && Buffer.Data[54] == 0x12);
    BYTE Confirm81[sizeof(Version)];
    CopyMemory(Confirm81, Version, sizeof(Confirm81));
    Confirm81[34] = 5;
    Confirm81[35] = 1;
    Confirm81[42] = 0x12;
    CHECK(CheckReply(&VideoSession, Confirm81) && Graphics81.Avc);
    CHECK(CheckReply(&Session, OpenGraphics));
    CHECK(Session.WriteReply(&Buffer) && Buffer.Data[22] == 0x10);
    CHECK(Session.WriteReply(&Buffer) && Buffer.Data[24] == 18);
    BYTE PackedVersion[42];
    CopyMemory(PackedVersion, Version, 26);
    PackedVersion[3] = sizeof(PackedVersion);
    PackedVersion[13] = sizeof(PackedVersion) - 14;
    PackedVersion[14] = sizeof(PackedVersion) - 22;
    PackedVersion[25] = 0x24;
    const BYTE Encoded[] = {9, 227, 24, 10, 99, 24, 221, 142, 88, 221, 140, 99, 24, 198, 0, 6};
    CopyMemory(PackedVersion + 26, Encoded, sizeof(Encoded));
    CHECK(CheckReply(&Session, PackedVersion));
    BYTE Reset[367] = {};
    Reset[0] = 3;
    Reset[2] = 1;
    Reset[3] = 111;
    Reset[4] = 2;
    Reset[5] = 0xf0;
    Reset[6] = 0x80;
    Reset[7] = 0x68;
    Reset[9] = 1;
    Reset[10] = 3;
    Reset[11] = 0xec;
    Reset[12] = 0x70;
    Reset[13] = 0x81;
    Reset[14] = 96;
    Reset[15] = 88;
    Reset[16] = 1;
    Reset[19] = 3;
    Reset[23] = 0x30;
    Reset[24] = 1;
    Reset[25] = 0xe0;
    Reset[26] = 4;
    Reset[27] = 14;
    Reset[31] = 84;
    Reset[32] = 1;
    Reset[35] = Reset[39] = 2;
    Reset[43] = 1;
    CHECK(CheckReply(&VideoSession, Reset));
    CHECK(CheckReply(&VideoSession, Surface));
    CHECK(CheckReply(&VideoSession, MapSurface));
    CHECK(Graphics81.BitmapSlots == 4096);
    BYTE Store[] = {1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 0, 16, 1, 0, 0, 0, 2, 0, 1, 0};
    CHECK(CheckGraphicsCommand(&VideoSession, 6, Store) && Graphics81.BitmapBytes == 4);
    Connection BadSlot = VideoSession;
    Store[10] = 1;
    CHECK(!CheckGraphicsCommand(&BadSlot, 6, Store) && BadSlot.CacheSlot == 4097 && BadSlot.CacheError);
    Store[10] = 0;
    Store[11] = 100;
    BYTE VideoWrite[sizeof(PlanarRaw)];
    CopyMemory(VideoWrite, PlanarRaw, sizeof(VideoWrite));
    VideoWrite[36] = 0x0b;
    ZeroMemory(VideoWrite + 39, 8);
    CHECK(CheckReply(&VideoSession, VideoWrite));
    CHECK(Decoder.Calls == 1 && VideoSession.Generation == 1);
    Graphics81.Avc = false;
    CHECK(!VideoSession.Read(VideoWrite, sizeof(VideoWrite)) && Decoder.Calls == 1);
    CHECK(CheckReply(&Session, Reset));
    CHECK(CheckReply(&Session, Surface));
    CHECK(CheckReply(&Session, MapSurface));
    ZeroMemory(Image, sizeof(Image));
    ULONG *Backing = Display.Surfaces[0].Pixels;
    CHECK(CheckReply(&Session, Start));
    CHECK(CheckReply(&Session, Solid));
    CHECK(Backing[0] == 0x112233 && Backing[3] == 0x112233);
    CHECK(CheckReply(&Session, First));
    CHECK(Display.Expected && Display.Received == 13);
    CHECK(CheckReply(&Session, Last));
    CHECK(Backing[0] == 1 && Backing[1] == 2 && Backing[2] == 3 && Backing[3] == 4);
    CHECK(Display.BitmapSlots == 25600 && CheckGraphicsCommand(&Session, 6, Store));
    CHECK(Display.BitmapBytes == 4);
    BYTE Restore[] = {0, 100, 1, 0, 2, 0, 0, 0, 1, 0, 1, 0, 1, 0};
    Restore[10] = 2;
    BadSlot = Session;
    CHECK(!CheckGraphicsCommand(&BadSlot, 7, Restore) && BadSlot.CacheError && Backing[2] == 3);
    Restore[10] = 1;
    CHECK(CheckReply(&Session, Solid));
    CHECK(CheckGraphicsCommand(&Session, 7, Restore) && Backing[2] == 2 && Backing[3] == 2);
    CHECK(!Image[2] && !Image[3]);
    Store[12] = 0;
    CHECK(CheckGraphicsCommand(&Session, 6, Store) && Display.BitmapBytes == 8);
    const BYTE Evict[] = {0, 100};
    CHECK(CheckGraphicsCommand(&Session, 8, Evict) && !Display.BitmapBytes);
    BadSlot = Session;
    CHECK(!CheckGraphicsCommand(&BadSlot, 7, Restore) && BadSlot.CacheError);
    CHECK(CheckReply(&Session, First) && CheckReply(&Session, Last));
    CHECK(CheckReply(&Session, Move));
    CHECK(!Image[0] && !Image[3]);
    CHECK(CheckReply(&Session, End));
    CHECK(Image[0] == 1 && Image[1] == 2 && Image[2] == 1 && Image[3] == 2);
    CHECK(Session.Generation == 1 && Display.Decoded == 1);
    CHECK(Session.WriteReply(&Buffer) && Buffer.Data[24] == 13 && Buffer.Data[36] == 7);

    CHECK(CheckReply(&Session, PlanarRaw));
    CHECK(Image[0] == 0x010509 && Image[3] == 0x04080c);
    Image[0] = Image[3] = 0;
    CHECK(CheckReply(&Session, PlanarEncoded));
    CHECK(Image[0] == 0x010509 && Image[3] == 0x04080c);

    BYTE Padded[sizeof(Surface)];
    CopyMemory(Padded, Surface, sizeof(Padded));
    Padded[34] = 0;
    Padded[36] = 3;
    Padded[40] = 0x21;
    CHECK(CheckReply(&Session, Padded) && Display.SurfacePixels == 10);
    Connection Duplicate = Session;
    CHECK(!Duplicate.Read(Padded, sizeof(Padded)) && Display.SurfacePixels == 10);
    CHECK(Duplicate.SurfaceError && Duplicate.SurfaceId == 0 && Duplicate.SurfaceWidth == 3);
    Connection BadFormat = Session;
    Padded[34] = 2;
    Padded[40] = 0x22;
    CHECK(!BadFormat.Read(Padded, sizeof(Padded)) && BadFormat.SurfaceFormat == 0x22);
    CHECK(BadFormat.SurfaceError && Display.SurfacePixels == 10);
    Padded[34] = 0;
    Padded[40] = 0x21;
    BYTE Fill[sizeof(Solid)];
    CopyMemory(Fill, Solid, sizeof(Fill));
    Fill[34] = 0;
    Fill[46] = 3;
    CHECK(CheckReply(&Session, Fill) && Image[3] == 0x04080c);
    BYTE OffsetMap[sizeof(MapSurface)];
    CopyMemory(OffsetMap, MapSurface, sizeof(OffsetMap));
    OffsetMap[34] = 0;
    OffsetMap[38] = 1;
    CHECK(CheckReply(&Session, OffsetMap));
    CHECK(Image[0] == 0x010509 && Image[1] == 0x112233 && Image[3] == 0x112233);
    BYTE Copy[sizeof(Move)];
    CopyMemory(Copy, Move, sizeof(Copy));
    Copy[36] = 0;
    CHECK(CheckReply(&Session, Copy) && Image[3] == 0x010509);
    Store[0] = 0;
    Store[14] = 1;
    Store[18] = 2;
    CHECK(CheckGraphicsCommand(&Session, 6, Store));
    BYTE Remove[36];
    CopyMemory(Remove, Padded, sizeof(Remove));
    Remove[3] = sizeof(Remove);
    Remove[13] = sizeof(Remove) - 14;
    Remove[14] = sizeof(Remove) - 22;
    Remove[26] = Remove[30] = 10;
    CHECK(CheckReply(&Session, Remove) && Display.SurfacePixels == 4);
    const BYTE RestoreRow[] = {0, 100, 1, 0, 1, 0, 0, 0, 1, 0};
    CHECK(CheckGraphicsCommand(&Session, 7, RestoreRow));
    CHECK(Image[2] == 0x010509 && Image[3] == 0x02060a);
    CHECK(CheckGraphicsCommand(&Session, 8, Evict));
    Store[11] = 0;
    BadSlot = Session;
    CHECK(!CheckGraphicsCommand(&BadSlot, 6, Store) && BadSlot.CacheError && !BadSlot.CacheSlot);
    CHECK(CheckReply(&Session, Padded) && Display.Surfaces[1].Pixels[0] == 0);
    CHECK(CheckReply(&Session, Remove));

    const BYTE Runs[] =
    {
        4, 0, 16, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        1, 0, 0, 1, 2, 0, 0, 1, 3, 0, 0, 1, 4, 0, 0, 1
    };
    CHECK(CheckBitmap(&Session, 8, Runs));
    CHECK(Image[0] == 1 && Image[1] == 2 && Image[2] == 3 && Image[3] == 4);
    const BYTE Alpha[] = {0x4c, 0x41, 0, 0, 0, 64, 128, 255};
    CHECK(CheckBitmap(&Session, 12, Alpha));
    CHECK(Image[0] == 1 && Image[1] == 0x40000002 && Image[3] == 0xff000004);
    const BYTE PackedAlpha[] = {0x4c, 0x41, 1, 0, 128, 255, 255, 255, 4, 0, 0, 0};
    CHECK(CheckBitmap(&Session, 12, PackedAlpha));
    CHECK(Image[0] == 0x80000001 && Image[3] == 0x80000004);
    const BYTE Excess[] = {0x4c, 0x41, 1, 0, 128, 5};
    Connection BadWrite = Session;
    CHECK(!CheckBitmap(&BadWrite, 12, Excess) && FAILED(BadWrite.WriteStatus));
    CHECK(BadWrite.WriteCodec == 12 && BadWrite.WriteSize == sizeof(Excess));
    CHECK(BadWrite.WriteRect[2] == 2 && BadWrite.SurfaceId == 1);
    const BYTE Glyph[] =
    {
        1, 1, 9, 0, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0x33, 0x22, 0x11, 4
    };
    CHECK(CheckBitmap(&Session, 8, Glyph) && Image[3] == 0x112233);
    const BYTE Bars[] =
    {
        0, 2, 0, 0, 0, 0, 18, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 1, 0, 0, 0, 1, 0, 5, 0, 0, 1, 2, 6, 0, 0, 0, 0x80
    };
    CHECK(CheckBitmap(&Session, 8, Bars));
    CHECK(Image[0] == 5 && Image[1] == 5 && Image[2] == 6 && Image[3] == 6);
    const BYTE Tiles[] =
    {
        0, 3, 0, 0, 0, 0, 0, 0, 0, 0, 22, 0, 0, 0,
        0, 0, 0, 0, 2, 0, 2, 0, 9, 0, 0, 0, 2,
        2, 7, 0, 0, 8, 0, 0, 3, 2
    };
    CHECK(CheckBitmap(&Session, 8, Tiles));
    CHECK(Image[0] == 7 && Image[2] == 7 && Image[3] == 8);
    const BYTE Hit[] = {3, 4, 9, 0};
    CHECK(CheckBitmap(&Session, 8, Hit) && Image[0] == 0x112233 && Image[3] == 0x112233);
    const BYTE Missing[] = {3, 5, 10, 0};
    BadWrite = Session;
    CHECK(!CheckBitmap(&BadWrite, 8, Missing) && BadWrite.WriteCodec == 8);
    BYTE NsTile[] =
    {
        0, 5, 0, 0, 0, 0, 0, 0, 0, 0, 49, 0, 0, 0,
        0, 0, 0, 0, 2, 0, 2, 0, 36, 0, 0, 0, 1,
        4, 0, 0, 0, 4, 0, 0, 0, 4, 0, 0, 0, 4, 0, 0, 0, 1, 0, 0, 0,
        10, 20, 30, 40, 0, 1, 254, 0, 0, 0, 0, 1, 255, 128, 64, 0
    };
    CHECK(CheckBitmap(&Session, 8, NsTile));
    CHECK(Image[0] == 0xff0a0a0a && Image[1] == 0x80151413);
    CHECK(Image[2] == 0x401d1e1f && Image[3] == 0x00272927);
    BYTE Sampled[] =
    {
        0, 6, 0, 0, 0, 0, 0, 0, 0, 0, 48, 0, 0, 0,
        0, 0, 0, 0, 2, 0, 2, 0, 35, 0, 0, 0, 1,
        7, 0, 0, 0, 4, 0, 0, 0, 4, 0, 0, 0, 0, 0, 0, 0, 3, 1, 0, 0,
        100, 100, 10, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0
    };
    Sampled[49] = 11;
    BadWrite = Session;
    CHECK(!CheckBitmap(&BadWrite, 8, Sampled) && Image[0] == 0xff0a0a0a);
    Sampled[49] = 10;
    CHECK(CheckBitmap(&Session, 8, Sampled));
    CHECK(Image[0] == 0xff686460 && Image[3] == Image[0]);
    BadWrite = Session;
    CHECK(!CheckBitmap(&BadWrite, 0x7f, Runs));
    CHECK(BadWrite.WriteStatus == HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));

    BYTE Progressive[] =
    {
        1, 0, 9, 0, 77, 0, 0, 0, 0x20, 68, 0, 0, 0,
        0xc4, 0xcc, 68, 0, 0, 0, 64, 1, 0, 1, 0, 1, 1, 0, 37, 0, 0, 0,
        0, 0, 0, 0, 2, 0, 2, 0, 0x66, 0x66, 0x66, 0x66, 0x66,
        0xc5, 0xcc, 37, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        7, 0, 4, 0, 4, 0, 0, 0,
        0, 0, 30, 205, 253, 148, 0, 0, 0, 8, 8, 0, 0, 8, 8
    };
    CHECK(CheckGraphicsCommand(&Session, 2, Progressive));
    CHECK(Image[0] == 0x909090 && Image[3] == 0x909090);
    Progressive[57] = 1;
    CHECK(CheckGraphicsCommand(&Session, 2, Progressive));
    CHECK(Image[0] == 0xa0a0a0 && Image[3] == 0xa0a0a0);
    const BYTE DeleteContext[] = {1, 0, 77, 0, 0, 0};
    CHECK(CheckGraphicsCommand(&Session, 3, DeleteContext));
    ULONG ReferenceBytes = Display.WaveletBytes;
    CHECK(ReferenceBytes && !Display.Surfaces[0].Contexts);
    BYTE FirstDifference[sizeof(Progressive) + 1];
    CopyMemory(FirstDifference, Progressive, 58);
    FirstDifference[4] = 4;
    FirstDifference[9] = FirstDifference[15] = 69;
    FirstDifference[27] = FirstDifference[46] = 38;
    FirstDifference[44] = 0xc6;
    FirstDifference[58] = 255;
    CopyMemory(FirstDifference + 59, Progressive + 58, sizeof(Progressive) - 58);
    CHECK(CheckGraphicsCommand(&Session, 2, FirstDifference));
    CHECK(Image[0] == 0xb0b0b0 && Image[3] == 0xb0b0b0);
    CHECK(CheckGraphicsCommand(&Session, 2, Progressive));
    CHECK(Image[0] == 0xc0c0c0 && Image[3] == 0xc0c0c0);
    const BYTE DeleteFour[] = {1, 0, 4, 0, 0, 0};
    CHECK(CheckGraphicsCommand(&Session, 3, DeleteFour));
    CHECK(CheckGraphicsCommand(&Session, 3, DeleteContext));
    CHECK(Display.WaveletBytes == ReferenceBytes);
    const BYTE DeletePrimary[] = {1, 0};
    CHECK(CheckGraphicsCommand(&Session, 10, DeletePrimary) && !Display.WaveletBytes);
    CHECK(CheckReply(&Session, Surface) && CheckReply(&Session, MapSurface));
    BadWrite = Session;
    CHECK(!CheckGraphicsCommand(&BadWrite, 2, FirstDifference) && Display.WaveletError);
    CHECK(CheckGraphicsCommand(&Session, 3, DeleteFour));
    const BYTE Scaled[] = {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 0, 0, 0, 4, 0, 0, 0};
    CHECK(CheckReply(&Session, PlanarRaw));
    CHECK(CheckGraphicsCommand(&Session, 23, Scaled) && Image[3] == Image[0]);
    CHECK(CheckReply(&Session, MapSurface) && Image[3] == 0x04080c);
    const BYTE EmptyImport[] = {0, 0};
    CHECK(CheckGraphicsCommand(&Session, 17, EmptyImport));
    BYTE Frames[82];
    CopyMemory(Frames, Start, 42);
    CopyMemory(Frames + 42, End + 26, 12);
    CopyMemory(Frames + 54, Frames + 26, 28);
    Frames[3] = sizeof(Frames);
    Frames[13] = sizeof(Frames) - 14;
    Frames[14] = sizeof(Frames) - 22;
    Frames[66] = Frames[78] = 8;
    CHECK(CheckReply(&Session, Frames) && Display.PendingFrames == 2);
    CHECK(Session.WriteReply(&Buffer) && Buffer.Data[36] == 7 && Buffer.Data[40] == 2);
    CHECK(Session.WriteReply(&Buffer) && Buffer.Data[36] == 8 && Buffer.Data[40] == 3);
    CHECK(!Display.PendingFrames && !Display.Reply);
    Connection Resize = Session;
    Resize.Pixels = static_cast<ULONG *>(HeapAlloc(GetProcessHeap(), 0, sizeof(Image)));
    CHECK(Resize.Pixels);
    Resize.OwnsPixels = true;
    Reset[35] = 4;
    CHECK(CheckReply(&Resize, Reset) && Resize.Width == 4 && Resize.Height == 2);
    CHECK(Resize.Pixels[7] == 0);
    HeapFree(GetProcessHeap(), 0, Resize.Pixels);

    Input Key = {4, 0x8100, 0x4d, 0};
    CHECK(Session.WriteInput(Key, &Buffer));
    CHECK(Buffer.Size == 48 && Buffer.Data[28] == 28 && Buffer.Data[40] == 4);
    CHECK(Buffer.Data[43] == 0x81 && Buffer.Data[44] == 0x4d);
    Input Mouse = {0x8001, 0x9000, 10, 25};
    CHECK(Session.WriteInput(Mouse, &Buffer));
    CHECK(Buffer.Data[41] == 0x80 && Buffer.Data[43] == 0x90);
    CHECK(Buffer.Data[44] == 10 && Buffer.Data[46] == 25);

    Session.InputFlags = 0x135;
    CHECK(Session.WriteInput(Key, &Buffer));
    CHECK(Buffer.Size == 4 && Buffer.Data[0] == 4 && Buffer.Data[2] == 3 && Buffer.Data[3] == 0x4d);
    CHECK(Session.WriteInput(Mouse, &Buffer));
    CHECK(Buffer.Size == 9 && Buffer.Data[2] == 0x20 && Buffer.Data[5] == 10 && Buffer.Data[7] == 25);
    Input Unicode = {5, 0x8000, 0x4e00, 0};
    CHECK(Session.WriteInput(Unicode, &Buffer) && Buffer.Data[2] == 0x81 && Buffer.Data[4] == 0x4e);
    Input Sync = {0, 0, 7, 0};
    CHECK(Session.WriteInput(Sync, &Buffer) && Buffer.Size == 3 && Buffer.Data[2] == 0x67);
    Input Extended = {0x8002, 0x8002, 0, 0};
    CHECK(Session.WriteInput(Extended, &Buffer) && Buffer.Data[2] == 0x40);

    BYTE Fast[38] = {0, 38, 3, 0, 0, 1, 30, 0};
    CopyMemory(Fast + 8, Bitmap + 32, 30);
    CHECK(CheckReply(&Session, Fast));
    CHECK(Image[0] == 0xff0000 && Image[1] == 0x00ff00 && Image[2] == 255);
    Session.SurfaceCommands = 0x52;
    BYTE Commands[] =
    {
        0, 51, 4, 46, 0, 4, 0, 0, 0, 23, 0, 0, 0,
        1, 0, 1, 0, 0, 0, 2, 0, 2, 0, 32, 0, 0, 0, 1, 0, 2, 0, 8, 0, 0, 0,
        0x33, 0x22, 0x11, 0, 0x66, 0x55, 0x44, 0,
        4, 0, 1, 0, 23, 0, 0, 0
    };
    ULONG Generation = Session.Generation;
    CHECK(CheckReply(&Session, Commands) && Session.Generation == Generation + 1);
    CHECK(Image[1] == 0x445566 && Image[3] == 0x112233);
    Session.MultiFragment = true;
    BYTE FirstPart[16] = {0, 0x80, 16, 0x21, 10, 0};
    BYTE FinalPart[26] = {0, 26, 0x91, 0, 20, 0};
    CopyMemory(FirstPart + 6, Bitmap + 32, 10);
    CopyMemory(FinalPart + 6, Bitmap + 42, 20);
    Image[0] = 0;
    CHECK(CheckReply(&Session, FirstPart) && !Image[0]);
    CHECK(CheckReply(&Session, FinalPart) && Image[0] == 0xff0000);
    Connection InvalidFragment = Session;
    CHECK(!InvalidFragment.Read(FinalPart, sizeof(FinalPart)));
    BYTE Pointer[] = {0, 12, 5, 0, 0, 8, 4, 0, 1, 0, 1, 0};
    CHECK(Session.Read(Pointer, 12) && Display.Pointer == -1 && Display.PointerX == 1);
    BYTE Shape[] = {0, 25, 9, 20, 0, 1, 0, 0, 0, 0, 0, 1, 0, 1, 0, 2, 0, 4, 0,
                    0x33, 0x22, 0x11, 0, 0, 0};
    CHECK(CheckReply(&Session, Shape) && Display.Shapes[1]->Pixels[0] == 0x112233);
    BYTE Cached[] = {0, 10, 6, 0, 0, 10, 2, 0, 1, 0};
    CHECK(CheckReply(&Session, Cached) && Display.Pointer == 2);
    BYTE Palette[782] = {0, 0x83, 14, 2, 8, 3, 2, 0, 0, 0, 0, 1};
    Palette[17] = 0x33;
    CHECK(CheckReply(&Session, Palette) && Display.Palette[1] == 0x330000);
    BYTE Indexed[35] = {0, 35, 1, 30, 0};
    CopyMemory(Indexed + 5, Bitmap + 32, 30);
    Indexed[21] = 8;
    Indexed[31] = 1;
    CHECK(CheckReply(&Session, Indexed) && Image[0] == 0x330000);

    BYTE OpenInput[55];
    CopyMemory(OpenInput, OpenGraphics, 24);
    OpenInput[3] = 55;
    OpenInput[13] = 41;
    OpenInput[14] = 33;
    OpenInput[23] = 2;
    CopyMemory(OpenInput + 24, "Microsoft::Windows::RDS::Input", 31);
    CHECK(CheckReply(&Session, OpenInput));
    CHECK(Session.WriteReply(&Buffer) && Buffer.Data[23] == 2 && !Display.Reply);
    BYTE Ready[34];
    CopyMemory(Ready, OpenInput, 24);
    Ready[3] = 34;
    Ready[13] = 20;
    Ready[14] = 12;
    Ready[22] = 0x30;
    BYTE ServerReady[] = {1, 0, 10, 0, 0, 0, 0, 0, 2, 0};
    CopyMemory(Ready + 24, ServerReady, sizeof(ServerReady));
    CHECK(CheckReply(&Session, Ready) && Display.TouchVersion == 0x10001);
    CHECK(Session.WriteReply(&Buffer) && Buffer.Size == 40 && Buffer.Data[24] == 2);
    CHECK(Buffer.Data[30] == 3 && Buffer.Data[34] == 1 && Buffer.Data[38] == 10);
    Session.Width = 1920;
    Session.Height = 1080;
    Input Touch = {0x9000, 0, 2, 0};
    Touch.Epoch = Display.TouchEpoch;
    Touch.Contacts[0] = {1000, 240, 0, 0x19};
    Touch.Contacts[1] = {0, 1, 1, 4};
    CHECK(Session.WriteInput(Touch, &Buffer) && Buffer.Size == 46);
    CHECK(Buffer.Data[23] == 2 && Buffer.Data[24] == 3 && Buffer.Data[26] == 22);
    CHECK(Buffer.Data[32] == 2 && Buffer.Data[36] == 0x43 && Buffer.Data[37] == 0xe8);
    CHECK(Buffer.Data[40] == 0x19 && Buffer.Data[45] == 4);
    Ready[3] = 30;
    Ready[13] = 16;
    Ready[14] = 8;
    Ready[24] = 4;
    Ready[26] = 6;
    CHECK(Session.Read(Ready, 30) && !Session.WriteInput(Touch, &Buffer));
    Ready[24] = 5;
    CHECK(Session.Read(Ready, 30) && !Session.WriteInput(Touch, &Buffer));
    Touch.Epoch = Display.TouchEpoch;
    CHECK(Session.WriteInput(Touch, &Buffer) && Display.Channel == 1);

    Display.TouchVersion = 0x10000;
    Touch.FrameDelay = 16;
    CHECK(Session.WriteInput(Touch, &Buffer) && Buffer.Size == 48);
    CHECK(Buffer.Data[33] == 0x40 && Buffer.Data[34] == 0x3e && Buffer.Data[35] == 0x80);
    Input Pause = {4, 0x200, 0x1d, 0};
    CHECK(Session.WriteInput(Pause, &Buffer) && Buffer.Data[2] == 4);
    BYTE Close[24];
    CopyMemory(Close, Ready, sizeof(Close));
    Close[3] = 24;
    Close[13] = 10;
    Close[14] = 2;
    Close[22] = 0x40;
    CHECK(CheckReply(&Session, Close) && !Display.InputOpen && Display.GraphicsOpen);
    CHECK(!Session.WriteInput(Touch, &Buffer));
    Display.Release();
    Graphics81.Release();
    CHECK(!Display.Bitmaps && !Graphics81.Bitmaps && !Graphics81.BitmapBytes);
    Connection Rejected = {};
    CHECK(Rejected.Write(&Buffer));
    Confirm[11] = 3;
    Confirm[15] = 5;
    CHECK(!Rejected.Read(Confirm, sizeof(Confirm)));
    CHECK(Rejected.Failure == 5);
    Confirm[11] = 2;
    return 0;
}

int main()
{
    int Line = ProtocolTests();
    if (Line)
        printf("Protocol check failed at line %d\n", Line);
    else
        puts("Protocol checks passed");
    return Line != 0;
}
