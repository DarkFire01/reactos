#include "avc.h"
#include "license.h"
#include <stdio.h>

using namespace Rdp;

#define CHECK(Test) do { if (!(Test)) return __LINE__; } while (0)

extern "C" __declspec(dllexport) int MediaTests()
{
    ULONG Pixels[6] = {};
    Connection State = {};
    State.Width = 3;
    State.Height = 2;
    State.Pixels = Pixels;
    BYTE Rect[] = {1, 0, 0, 0, 3, 0, 2, 0};
    FrameMask Mask = {Rect, 1, 0};
    BYTE Image[24] = {0, 96, 128, 0, 0, 240, 128, 0};
    Image[16] = Image[17] = Image[18] = 128;
    Image[19] = 255;
    CHECK(FAILED(CopyNv12(State, Mask, Image, 23, 4, 4)));
    CHECK(FAILED(CopyNv12(State, Mask, Image, sizeof(Image), 3, 4)));
    CHECK(CopyNv12(State, Mask, Image, sizeof(Image), 4, 4) == S_OK);
    CHECK(!Pixels[0] && Pixels[1] == 0x606060 && Pixels[2] == 0xff4580);
    CHECK(!Pixels[3] && Pixels[4] == 0xf0f0f0 && Pixels[5] == 0xff4580);
    Rect[4] = 4;
    CHECK(FAILED(CopyNv12(State, Mask, Image, sizeof(Image), 4, 4)));

    const BYTE Salt[] = {0xf0, 0xf8, 0x02, 0xb3, 0x40, 0x5d, 0xf4, 0x77, 0x17, 0xf9, 0xb2, 0x08, 0xb6, 0x84, 0x52, 0x4d};
    const BYTE Encryption[] = {0x7a, 0x26, 0x6e, 0x6a, 0xca, 0x52, 0xfc, 0x5c, 0x5f, 0x85, 0x2b, 0x8a, 0x60, 0xb3, 0x5b, 0x77};
    const BYTE Mac[] = {0x64, 0xd9, 0x73, 0x78, 0xdd, 0x4b, 0xce, 0x9f, 0x80, 0xb9, 0xcb, 0xd5, 0x95, 0x45, 0x53, 0x2e};
    BYTE Input[64], Signature[16];
    for (ULONG Index = 0; Index < sizeof(Input); ++Index)
        Input[Index] = (BYTE)Index;
    LicenseKeys Keys;
    CHECK(Keys.Derive(Input, Input, Input + 32));
    CHECK(!memcmp(Keys.Salt, Salt, sizeof(Salt)));
    CHECK(!memcmp(Keys.Encryption, Encryption, sizeof(Encryption)));
    CHECK(Keys.Sign(Input + 32, 32, Signature));
    CHECK(!memcmp(Signature, Mac, sizeof(Mac)));
    return 0;
}

static int CheckCipher()
{
    const BYTE Expected[] =
    {
        0x9a, 0xc7, 0xcc, 0x9a, 0x60, 0x9d, 0x1e, 0xf7,
        0xb2, 0x93, 0x28, 0x99, 0xcd, 0xe4, 0x1b, 0x97
    };
    LicenseKeys Keys = {};
    for (ULONG Index = 0; Index < sizeof(Keys.Encryption); ++Index)
        Keys.Encryption[Index] = (BYTE)(Index + 1);
    BYTE Data[16] = {};
    CHECK(Keys.Transform(Data, sizeof(Data)));
    CHECK(!memcmp(Data, Expected, sizeof(Data)));
    return 0;
}

static int
CheckFrame(
    _In_ bool Software)
{
    // One baseline IDR picture with a single gray I_PCM macroblock.
    BYTE Frame[14 + 27 + 384 + 1] =
    {
        1, 0, 0, 0, 1, 0, 1, 0, 12, 0, 12, 0, 26, 100,
        0, 0, 0, 1, 0x67, 0x42, 0xc0, 10, 0xda, 0x79,
        0, 0, 0, 1, 0x68, 0xce, 0x3c, 0x80,
        0, 0, 0, 1, 0x65, 0xb8, 0x4a, 0x0d, 0
    };
    FillMemory(Frame + 41, 256, 96);
    FillMemory(Frame + 297, 128, 128);
    Frame[sizeof(Frame) - 1] = 0x80;
    ULONG Pixels[15 * 14] = {};
    Connection State = {};
    State.Width = 15;
    State.Height = 14;
    State.Pixels = Pixels;
    MediaDecoder Video(Software);
    HRESULT Status = Video.Open(State.Width, State.Height);
    for (ULONG Index = 0; Index < 8 && SUCCEEDED(Status); ++Index)
    {
        Status = Video.Decode(State, Frame, sizeof(Frame));
        if (Status == S_OK)
            break;
    }
    printf("AVC420 0x%08lx, software request %s\n", Status,
           Video.SoftwareRequested() ? "accepted" : Software ? "unavailable" : "off");
    CHECK(Status == S_OK);
    for (ULONG Y = 0; Y < State.Height; ++Y)
    {
        for (ULONG X = 0; X < State.Width; ++X)
        {
            ULONG Expected = X && Y && X < 12 && Y < 12 ? 0x606060 : 0;
            ULONG Actual = Pixels[Y * State.Width + X];
            if (Actual != Expected)
            {
                printf("Pixel (%lu,%lu) expected %08lx, got %08lx\n", X, Y, Expected, Actual);
                return __LINE__;
            }
        }
    }
    return 0;
}

extern "C" __declspec(dllexport) int DecodeFrame()
{
    return CheckFrame(true);
}

int
wmain(
    _In_ int Count,
    _In_reads_(Count) WCHAR **Arguments)
{
    int Line = MediaTests();
    if (!Line)
        Line = CheckCipher();
    if (!Line)
        Line = Count == 2 && !wcscmp(Arguments[1], L"/auto") ? CheckFrame(false) : DecodeFrame();
    printf("mstscax_media line %d\n", Line);
    return Line;
}
