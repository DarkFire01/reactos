#pragma once

#include <windows.h>

namespace Rdp
{
enum Protocol
{
    Tls = 1,
    Hybrid = 2,
    HybridEx = 8,
    Offered = Tls | Hybrid | HybridEx
};

enum Step
{
    Request,
    Security,
    Authorization,
    ConnectInitial,
    ErectDomain,
    AttachUser,
    JoinUser,
    JoinGlobal,
    JoinDynamic,
    ClientInfo,
    License,
    DemandActive,
    ConfirmActive,
    Synchronize,
    Cooperate,
    RequestControl,
    FontList,
    ServerSync,
    ServerCooperate,
    GrantedControl,
    FontMap,
    Active,
    Failed
};

struct Packet
{
    BYTE Data[1024];
    ULONG Size;
};

struct Connection;

struct VideoDecoder
{
    virtual HRESULT
    Open(
        _In_ ULONG Width,
        _In_ ULONG Height) = 0;

    virtual HRESULT
    Decode(
        _Inout_ Connection &State,
        _In_reads_bytes_(Size) const BYTE *Data,
        _In_ ULONG Size) = 0;

    virtual void Reset() = 0;
};

struct PointerShape
{
    ULONG X, Y, Width, Height;
    BYTE Mask[12 * 96];
    ULONG Pixels[96 * 96];
};

struct WaveletContext;
struct WaveletReference;

struct GraphicsSurface
{
    WaveletContext *Contexts;
    WaveletReference **References;
    ULONG TargetWidth;
    ULONG TargetHeight;
    ULONG *Pixels;
    ULONG X;
    ULONG Y;
    USHORT Id;
    USHORT Width;
    USHORT Height;
    bool Mapped;
    bool Dirty;
};

struct ClearCache;
struct CachedBitmap;

struct Graphics
{
    ClearCache *Clear;
    PCWSTR ClearStage;
    ULONG WaveletBytes;
    PCWSTR WaveletError;
    ULONG WaveletId;
    USHORT WaveletBlock;
    CachedBitmap *Bitmaps;
    ULONG BitmapSlots;
    ULONG BitmapBytes;
    PointerShape *Shapes[20];
    LONG Pointer;
    ULONG PointerSerial;
    ULONG PointerX;
    ULONG PointerY;
    BYTE *FastBuffer;
    ULONG FastLength;
    BYTE FastKind;
    bool SurfaceFrame;
    ULONG SurfaceFrameId;
    ULONG Palette[256];
    ULONG InputChannel;
    BYTE *ChannelBuffer;
    ULONG ChannelSize;
    ULONG ChannelUsed;
    ULONG TouchVersion;
    ULONG TouchEpoch;
    bool InputOpen;
    bool GraphicsOpen;
    bool Suspended;
    BYTE *History;
    BYTE *Expanded;
    ULONG Cursor;
    ULONG Recorded;
    ULONG ExpandedSize;
    ULONG ExpandedCapacity;

    void Release();

    bool
    Expand(
        _In_reads_bytes_(Size) const BYTE *Data,
        _In_ ULONG Size);

    BYTE Fragment[65537];
    BYTE *Large;
    ULONG Capacity;
    VideoDecoder *Video;
    bool OfferedAvc;
    bool Avc;
    ULONG Expected;
    ULONG Received;
    ULONG Channel;
    ULONG ReplyId;
    ULONG Frame;
    ULONG Decoded;
    ULONG Acknowledgments[64];
    ULONG PendingFrames;
    ULONG NextFrame;
    GraphicsSurface Surfaces[64];
    GraphicsSurface *VideoSurface;
    ULONG SurfacePixels;
    BYTE Reply;
    bool Confirmed;
    bool Started;
};

struct Contact
{
    USHORT X;
    USHORT Y;
    BYTE Id;
    BYTE Flags;
};

struct Input
{
    USHORT Type;
    USHORT Flags;
    USHORT A;
    USHORT B;
    ULONG Epoch;
    ULONG FrameDelay;
    Contact Contacts[10];
};

struct Connection
{
    Step Next;
    bool Awaiting;
    ULONG Selected;
    ULONG Failure;
    ULONG ErrorInfo;
    BYTE DataType;
    PCWSTR UpdateStage;
    ULONG UpdateCode;
    PCWSTR SurfaceError;
    PCWSTR CacheError;
    USHORT CacheSlot;
    USHORT SurfaceId;
    USHORT SurfaceWidth;
    USHORT SurfaceHeight;
    BYTE SurfaceFormat;
    USHORT WriteCodec;
    USHORT WriteRect[4];
    ULONG WriteSize;
    HRESULT WriteStatus;
    const BYTE *LicenseData;
    ULONG LicenseSize;
    ULONG Share;
    USHORT Source;
    USHORT User;
    USHORT Global;
    USHORT Dynamic;
    Graphics *Display;
    USHORT Width;
    USHORT Height;
    USHORT Depth;
    USHORT InputFlags;
    bool MultiFragment;
    bool Admin;
    ULONG SurfaceCommands;
    ULONG *Pixels;
    bool OwnsPixels;
    ULONG Generation;
    bool LoggedOn;

    bool
    Write(
        _Out_ Packet *Output);

    bool
    Read(
        _In_reads_bytes_(Size) const BYTE *Data,
        _In_ ULONG Size);

    bool SecurityComplete();

    bool
    WriteInput(
        _In_ const Input &Event,
        _Out_ Packet *Output) const;

    bool
    WriteReply(
        _Out_ Packet *Output);
};

ULONG
FrameSize(
    _In_reads_bytes_(Available) const BYTE *Data,
    _In_ ULONG Available);
}
