#include "wire.h"

namespace Rdp
{
static USHORT
Big16(
    _In_reads_(2) const BYTE *Data)
{
    return (USHORT)(Data[0] * 256 + Data[1]);
}

static USHORT
Little16(
    _In_reads_(2) const BYTE *Data)
{
    return (USHORT)(Data[0] + Data[1] * 256);
}

static ULONG
Little32(
    _In_reads_(4) const BYTE *Data)
{
    return Little16(Data) | ((ULONG)Little16(Data + 2) << 16);
}

ULONG
FrameSize(
    _In_reads_bytes_(Available) const BYTE *Data,
    _In_ ULONG Available)
{
    if (Available >= 2 && !Data[0])
    {
        if (!(Data[1] & 0x80))
            return Data[1] >= 5 ? Data[1] : 0;
        if (Available < 3)
            return 0;
        ULONG Length = Big16(Data + 1) & 0x7fff;
        return Length >= 6 ? Length : 0;
    }
    if (Available < 4 || Data[0] != 3 || Data[1])
        return 0;
    ULONG Size = Big16(Data + 2);
    return Size >= 7 ? Size : 0;
}

class Encoder
{
    Packet *Buffer;
    bool Valid;

public:
    explicit
    Encoder(
        _Out_ Packet *Output) : Buffer(Output), Valid(true)
    {
        Output->Size = 0;
        Put(3);
        Put(0);
        Network(0);
    }

    void
    Put(
        _In_ ULONG Value)
    {
        if (Buffer->Size == sizeof(Buffer->Data))
            Valid = false;
        else
            Buffer->Data[Buffer->Size++] = (BYTE)Value;
    }

    void
    Network(
        _In_ ULONG Value)
    {
        Put(Value >> 8);
        Put(Value);
    }

    void
    Word(
        _In_ ULONG Value)
    {
        Put(Value);
        Put(Value >> 8);
    }

    void
    Dword(
        _In_ ULONG Value)
    {
        Word(Value);
        Word(Value >> 16);
    }

    void
    Pad(
        _In_ ULONG Length)
    {
        for (ULONG Index = 0; Index < Length; ++Index)
            Put(0);
    }

    template<size_t N>
    void
    Bytes(
        _In_reads_(N) const BYTE (&Values)[N])
    {
        for (size_t Index = 0; Index < N; ++Index)
            Put(Values[Index]);
    }

    ULONG BeginLength()
    {
        Put(0x82);
        Network(0);
        return Buffer->Size;
    }

    void
    EndLength(
        _In_ ULONG Start)
    {
        if (!Valid)
            return;
        ULONG Count = Buffer->Size - Start;
        Buffer->Data[Start - 2] = (BYTE)(Count >> 8);
        Buffer->Data[Start - 1] = (BYTE)Count;
    }

    bool Finish()
    {
        if (Valid)
        {
            Buffer->Data[2] = (BYTE)(Buffer->Size >> 8);
            Buffer->Data[3] = (BYTE)Buffer->Size;
        }
        return Valid;
    }

    void
    Integer(
        _In_ ULONG Number)
    {
        Put(2);
        Put(Number > 0x7fff ? 3 : Number > 127 ? 2 : 1);
        if (Number > 0x7fff)
            Put(0);
        if (Number > 127)
            Put(Number >> 8);
        Put(Number);
    }

    void
    Domain(
        _In_ USHORT Channels,
        _In_ USHORT Users,
        _In_ USHORT Tokens,
        _In_ USHORT Limit)
    {
        Put(0x30);
        Put(0);
        ULONG Start = Buffer->Size;
        Integer(Channels);
        Integer(Users);
        Integer(Tokens);
        Integer(1);
        Integer(0);
        Integer(1);
        Integer(Limit);
        Integer(2);
        if (Valid)
            Buffer->Data[Start - 1] = (BYTE)(Buffer->Size - Start);
    }

    void
    Initial(
        _In_ const Connection &State)
    {
        static const BYTE Selectors[] = {4, 1, 1, 4, 1, 1, 1, 1, 0xff};
        static const BYTE ObjectId[] = {0, 5, 0, 0x14, 0x7c, 0, 1};
        static const BYTE Conference[] = {0, 8, 0, 16, 0, 1, 0xc0, 0, 'D', 'u', 'c', 'a'};
        const USHORT Core = 216;
        const USHORT SecuritySize = 12;
        const USHORT Blocks = Core + SecuritySize + 20 + (State.Admin ? 12 : 0);

        Network(0x7f65);
        ULONG Body = BeginLength();
        Bytes(Selectors);
        Domain(34, 2, 0, 65535);
        Domain(1, 1, 1, 1056);
        Domain(65535, 64535, 65535, 65535);
        Put(4);
        ULONG Gcc = BeginLength();
        Bytes(ObjectId);
        Network(0x8000 | (sizeof(Conference) + 2 + Blocks));
        Bytes(Conference);
        Network(0x8000 | Blocks);

        Word(0xc001);
        Word(Core);
        Dword(0x00080004);
        Word(State.Width);
        Word(State.Height);
        Word(0xca01);
        Word(0xaa03);
        Dword(0x409);
        Dword(26100);
        static const WCHAR Name[16] = L"ReactOS";
        for (ULONG Index = 0; Index < ARRAYSIZE(Name); ++Index)
            Word(Name[Index]);
        Dword(4);
        Dword(0);
        Dword(12);
        Pad(64);
        Word(0xca01);
        Word(1);
        Dword(0);
        Word(State.Depth == 32 ? 24 : State.Depth);
        Word(0x000f);
        Word(State.Depth == 32 ? 0x103 : 0x101);
        Pad(66);
        Dword(State.Selected);
        Word(0xc002);
        Word(SecuritySize);
        Pad(8);
        Word(0xc003);
        Word(20);
        Dword(1);
        static const BYTE Dynamic[] = {'d', 'r', 'd', 'y', 'n', 'v', 'c', 0};
        Bytes(Dynamic);
        Dword(0x80800000);
        if (State.Admin)
        {
            Word(0xc004);
            Word(12);
            Dword(2);
            Dword(0);
        }
        EndLength(Gcc);
        EndLength(Body);
    }

    void
    Patch(
        _In_ ULONG Offset,
        _In_ ULONG Value)
    {
        if (!Valid || Offset + 2 > Buffer->Size)
        {
            Valid = false;
            return;
        }
        Buffer->Data[Offset] = (BYTE)Value;
        Buffer->Data[Offset + 1] = (BYTE)(Value >> 8);
    }

    void
    Capabilities(
        _In_ const Connection &State)
    {
        static const BYTE Descriptor[] = {'M', 'S', 'T', 'S', 'C', 0};
        Word(1002);
        Word(sizeof(Descriptor));
        ULONG CombinedLength = Buffer->Size;
        Word(0);
        Bytes(Descriptor);
        ULONG Start = Buffer->Size;
        Word(16 + State.MultiFragment + (State.SurfaceCommands != 0));
        Word(0);

        // General
        Word(1);
        Word(24);
        Word(1);
        Word(3);
        Word(0x200);
        Pad(4);
        Word(0x405);
        Pad(8);

        // Bitmap
        Word(2);
        Word(28);
        Word(State.Depth == 32 ? 24 : State.Depth);
        Word(1);
        Word(1);
        Word(1);
        Word(State.Width);
        Word(State.Height);
        Word(0);
        Word(1);
        Word(1);
        Word(0);
        Word(1);
        Word(0);

        // Drawing orders
        Word(3);
        Word(88);
        Pad(20);
        Word(1);
        Word(20);
        Word(0);
        Word(1);
        Word(0);
        Word(0x2a);
        Pad(52);

        // Bitmap cache
        Word(4);
        Word(40);
        Pad(36);

        // Color table cache
        Word(10);
        Word(8);
        Word(6);
        Word(0);

        // Window activation
        Word(7);
        Word(12);
        Pad(8);

        // Control
        Word(5);
        Word(12);
        Dword(0);
        Word(2);
        Word(2);

        // Pointer
        Word(8);
        Word(10);
        Word(1);
        Word(20);
        Word(20);

        // Input
        Word(13);
        Word(88);
        Word(0x115 | (State.InputFlags & 0x28));
        Word(0);
        Dword(0x409);
        Dword(4);
        Dword(0);
        Dword(12);
        Pad(64);

        // Sound
        Word(12);
        Word(8);
        Dword(0);

        // Share
        Word(9);
        Word(8);
        Dword(0);

        // Font
        Word(14);
        Word(8);
        Dword(1);

        // Glyph cache
        Word(16);
        Word(52);
        Pad(48);

        // Brush
        Word(15);
        Word(8);
        Dword(0);

        // Offscreen bitmap cache
        Word(17);
        Word(12);
        Pad(8);

        // Virtual channels
        Word(20);
        Word(12);
        Dword(0);
        Dword(1600);

        if (State.MultiFragment)
        {
            Word(26);
            Word(8);
            Dword(1024 * 1024);
        }
        if (State.SurfaceCommands)
        {
            Word(28);
            Word(12);
            Dword(State.SurfaceCommands);
            Dword(0);
        }
        Patch(CombinedLength, Buffer->Size - Start);
    }

    void
    Activation(
        _In_ const Connection &State)
    {
        Put(0x64);
        Network(State.User);
        Network(State.Global);
        Put(0x70);
        if (State.Next == ConfirmActive)
            Network(0);
        else
            Put(State.Next == Synchronize ? 22 : 26);
        ULONG Start = Buffer->Size;
        Word(0);
        Word(State.Next == ConfirmActive ? 0x13 : 0x17);
        Word(State.User + 1001);
        Dword(State.Share);
        if (State.Next == ConfirmActive)
        {
            Capabilities(State);
            EndLength(Start);
            if (Valid)
                Buffer->Data[Start - 2] |= 0x80;
        }
        else
        {
            Put(0);
            Put(1);
            Word(0);
            Put(State.Next == Synchronize ? 31 : State.Next == FontList ? 39 : 20);
            Pad(3);
            if (State.Next == Synchronize)
            {
                Word(1);
                Word(State.Source);
            }
            else if (State.Next == FontList)
            {
                Dword(0);
                Word(3);
                Word(50);
            }
            else
            {
                Word(State.Next == Cooperate ? 4 : 1);
                Pad(6);
            }
            Patch(Start + 12, Buffer->Size - Start);
        }
        Patch(Start, Buffer->Size - Start);
    }

    void
    Info(
        _In_ const Connection &State)
    {
        Put(0x64);
        Network(State.User);
        Network(State.Global);
        Put(0x70);
        Network(0);
        ULONG Start = Buffer->Size;
        Dword(0x40);
        Dword(0);
        Dword(0x173);
        Pad(20);
        Word(2);
        Word(2);
        Word(0);
        Word(2);
        Word(0);
        Pad(172);
        Dword(0);
        Dword(0);
        Word(0);
        EndLength(Start);
        if (Valid)
            Buffer->Data[Start - 2] |= 0x80;
    }
};

bool
Connection::Write(
    _Out_ Packet *Output)
{
    Encoder Writer(Output);
    if (Awaiting)
        return false;
    if (Next != Request)
    {
        Writer.Put(2);
        Writer.Network(0xf080);
    }

    switch (Next)
    {
        case Request:
            Writer.Put(14);
            Writer.Put(0xe0);
            Writer.Pad(5);
            Writer.Put(1);
            Writer.Put(0);
            Writer.Word(8);
            Writer.Dword(Offered);
            break;

        case ConnectInitial:
            Writer.Initial(*this);
            break;

        case ErectDomain:
            Writer.Put(4);
            Writer.Network(0x0100);
            Writer.Network(0x0100);
            Next = AttachUser;
            return Writer.Finish();

        case AttachUser:
            Writer.Put(0x28);
            break;

        case JoinUser:
        case JoinGlobal:
        case JoinDynamic:
            Writer.Put(0x38);
            Writer.Network(User);
            Writer.Network(Next == JoinUser ? User + 1001 : Next == JoinGlobal ? Global : Dynamic);
            break;

        case ConfirmActive:
        case Synchronize:
        case Cooperate:
        case RequestControl:
        case FontList:
            Writer.Activation(*this);
            Next = (Step)(Next + 1);
            Awaiting = Next == ServerSync;
            return Writer.Finish();

        case ClientInfo:
            Writer.Info(*this);
            Next = License;
            break;

        default:
            return false;
    }
    Awaiting = Writer.Finish();
    return Awaiting;
}

struct Span
{
    const BYTE *Data;
    ULONG Count;

    bool
    Take(
        _In_ ULONG Size,
        _Out_ Span *Part)
    {
        if (Size > Count)
            return false;
        Part->Data = Data;
        Part->Count = Size;
        Data += Size;
        Count -= Size;
        return true;
    }

    bool
    Element(
        _In_ BYTE Tag,
        _Out_ Span *Part)
    {
        if (Count < 2 || Data[0] != Tag)
            return false;
        ULONG Size = Data[1];
        Data += 2;
        Count -= 2;
        if (Size & 0x80)
        {
            ULONG Bytes = Size & 127;
            if (!Bytes || Bytes > 2 || Count < Bytes)
                return false;
            Size = Bytes == 2 ? Big16(Data) : Data[0];
            Count -= Bytes;
            Data += Bytes;
        }
        return Take(Size, Part);
    }

    bool Length()
    {
        if (!Count)
            return false;
        ULONG Bytes = Data[0] & 0x80 ? 2 : 1;
        if (Count < Bytes)
            return false;
        ULONG Size = Bytes == 2 ? Big16(Data) & 0x7fff : Data[0];
        Data += Bytes;
        Count -= Bytes;
        return Count == Size;
    }
};

static bool
WriteTouch(
    _In_ const Connection &State,
    _In_ const Input &Event,
    _Out_ Packet *Output)
{
    const Graphics &Gfx = *State.Display;
    if (!Gfx.InputOpen || !Gfx.TouchVersion || Gfx.Suspended || Gfx.TouchEpoch != Event.Epoch ||
        !Event.A || Event.A > ARRAYSIZE(Event.Contacts))
    {
        return false;
    }
    ULONG Id = Gfx.InputChannel;
    BYTE Format = Id < 256 ? 0 : Id < 65536 ? 1 : 2;
    ULONGLONG Delay = Gfx.TouchVersion == 0x10000 ? Event.FrameDelay * 1000ULL : 0;
    ULONG Extra = 0;
    while ((Delay >> (Extra * 8)) > 31)
        ++Extra;
    ULONG Length = 10 + Extra;
    for (ULONG Index = 0; Index < Event.A; ++Index)
    {
        const Contact &Point = Event.Contacts[Index];
        if (Point.X >= State.Width || Point.Y >= State.Height || Point.Id >= 10)
            return false;
        Length += 5 + (Point.X >= 32) + (Point.Y >= 32);
    }
    ULONG Payload = Length + 1 + (1UL << Format);
    Encoder Writer(Output);
    Writer.Put(2);
    Writer.Network(0xf080);
    Writer.Put(0x64);
    Writer.Network(State.User);
    Writer.Network(State.Dynamic);
    Writer.Put(0x70);
    Writer.Put(Payload + 8);
    Writer.Dword(Payload);
    Writer.Dword(3);
    Writer.Put(0x30 | Format);
    for (ULONG Index = 0; Index < (1UL << Format); ++Index)
        Writer.Put(Id >> (8 * Index));
    Writer.Word(3);
    Writer.Dword(Length);
    Writer.Put(0);
    Writer.Put(1);
    Writer.Put(Event.A);
    Writer.Put((Extra << 5) | (ULONG)(Delay >> (Extra * 8)));
    while (Extra)
    {
        Extra -= 1;
        Writer.Put((ULONG)(Delay >> (Extra * 8)));
    }
    for (ULONG Index = 0; Index < Event.A; ++Index)
    {
        const Contact &Point = Event.Contacts[Index];
        Writer.Put(Point.Id);
        Writer.Put(0);
        if (Point.X >= 32)
            Writer.Put(0x40 | (Point.X >> 8));
        Writer.Put(Point.X);
        if (Point.Y >= 32)
            Writer.Put(0x40 | (Point.Y >> 8));
        Writer.Put(Point.Y);
        Writer.Put(Point.Flags);
    }
    return Writer.Finish();
}

static bool
FastInput(
    _In_ const Input &Event,
    _Out_ Packet *Output)
{
    BYTE *Data = Output->Data;
    Data[0] = 4;
    switch (Event.Type)
    {
        case 0:
            Data[1] = 3;
            Data[2] = 0x60 | (Event.A & 31);
            break;
        case 4:
        case 5:
            Data[1] = Event.Type == 4 ? 4 : 5;
            Data[2] = Event.Type == 4 ? (BYTE)((Event.Flags >> 7) & 6) : 0x80;
            if (Event.Flags & 0x8000)
                Data[2] |= 1;
            Data[3] = LOBYTE(Event.A);
            Data[4] = HIBYTE(Event.A);
            break;
        case 0x8001:
        case 0x8002:
            Data[1] = 9;
            Data[2] = Event.Type == 0x8001 ? 0x20 : 0x40;
            Data[3] = LOBYTE(Event.Flags);
            Data[4] = HIBYTE(Event.Flags);
            Data[5] = LOBYTE(Event.A);
            Data[6] = HIBYTE(Event.A);
            Data[7] = LOBYTE(Event.B);
            Data[8] = HIBYTE(Event.B);
            break;
        default:
            return false;
    }
    Output->Size = Data[1];
    return true;
}

bool
Connection::WriteInput(
    _In_ const Input &Event,
    _Out_ Packet *Output) const
{
    if (Next != Active)
        return false;
    if (Event.Type == 0x9000)
        return Display && WriteTouch(*this, Event, Output);
    if (InputFlags & 0x28)
        return FastInput(Event, Output);
    Encoder Writer(Output);
    Writer.Put(2);
    Writer.Network(0xf080);
    Writer.Put(0x64);
    Writer.Network(User);
    Writer.Network(Global);
    Writer.Put(0x70);
    Writer.Put(34);
    Writer.Word(34);
    Writer.Word(0x17);
    Writer.Word(User + 1001);
    Writer.Dword(Share);
    Writer.Put(0);
    Writer.Put(1);
    Writer.Word(34);
    Writer.Put(28);
    Writer.Pad(3);
    Writer.Dword(1);
    Writer.Dword(0);
    Writer.Word(Event.Type);
    Writer.Word(Event.Flags);
    Writer.Word(Event.A);
    Writer.Word(Event.B);
    return Writer.Finish();
}

bool
Connection::WriteReply(
    _Out_ Packet *Output)
{
    Graphics &Gfx = *Display;
    if (!Gfx.Reply)
        return false;
    Encoder Writer(Output);
    Writer.Put(2);
    Writer.Network(0xf080);
    Writer.Put(0x64);
    Writer.Network(User);
    Writer.Network(Dynamic);
    Writer.Put(0x70);
    ULONG Id = Gfx.ReplyId;
    BYTE WidthCode = Id < 256 ? 0 : Id < 65536 ? 1 : 2;
    ULONG Bytes = 1UL << WidthCode;
    bool Create = Gfx.Reply == 1 || Gfx.Reply == 2 || Gfx.Reply == 3;
    ULONG Advertise = Gfx.OfferedAvc ? 34 : 22;
    ULONG Payload = Gfx.Reply == 5 ? 4 : 1 + Bytes + (Create ? 4 : Gfx.Reply == 18 ? Advertise : Gfx.Reply == 4 ? 16 : 20);
    Writer.Put(Payload + 8);
    Writer.Dword(Payload);
    Writer.Dword(3);
    if (Gfx.Reply == 5)
    {
        Writer.Word(0x50);
        Writer.Word(1);
        Gfx.Reply = 0;
    }
    else
    {
        Writer.Put((Create ? 0x10 : 0x30) | WidthCode);
        for (ULONG Index = 0; Index < Bytes; ++Index)
            Writer.Put(Id >> (Index * 8));
        if (Create)
        {
            Writer.Dword(Gfx.Reply == 2 ? E_NOTIMPL : 0);
            Gfx.Reply = Gfx.Reply == 1 ? 18 : 0;
        }
        else if (Gfx.Reply == 4)
        {
            Writer.Word(2);
            Writer.Dword(16);
            Writer.Dword(Gfx.TouchVersion == 0x10000 ? 1 : 3);
            Writer.Dword(Gfx.TouchVersion);
            Writer.Word(10);
            Gfx.Reply = 0;
        }
        else
        {
            Writer.Word(Gfx.Reply);
            Writer.Word(0);
            if (Gfx.Reply == 18)
            {
                Writer.Dword(Advertise);
                Writer.Word(Gfx.OfferedAvc ? 2 : 1);
                Writer.Dword(0x80004);
                Writer.Dword(4);
                Writer.Dword(0);
                if (Gfx.OfferedAvc)
                {
                    Writer.Dword(0x80105);
                    Writer.Dword(4);
                    Writer.Dword(0x12);
                }
            }
            else
            {
                Writer.Dword(20);
                Writer.Dword(0);
                if (Gfx.NextFrame >= Gfx.PendingFrames)
                    return false;
                Writer.Dword(Gfx.Acknowledgments[Gfx.NextFrame++]);
                Writer.Dword(Gfx.Decoded - Gfx.PendingFrames + Gfx.NextFrame);
                if (Gfx.NextFrame < Gfx.PendingFrames)
                    return Writer.Finish();
                Gfx.NextFrame = Gfx.PendingFrames = 0;
            }
            Gfx.Reply = 0;
        }
    }
    return Writer.Finish();
}

static bool
Planar(
    _Inout_ Connection *State,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size,
    _In_ ULONG X,
    _In_ ULONG Y,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ bool BottomUp)
{
    if (!Size || (Data[0] & 0xcf))
        return false;

    bool Compressed = (Data[0] & 16) != 0;
    ULONG Planes = Data[0] & 32 ? 3 : 4;
    ULONG At = 1;
    for (ULONG Plane = 0; Plane < Planes; ++Plane)
    {
        ULONG Shift = 8 * (Planes - Plane - 1);
        for (ULONG Row = 0; Row < Height; ++Row)
        {
            ULONG Line = Y + (BottomUp ? Height - 1 - Row : Row);
            ULONG *Pixels = State->Pixels + Line * State->Width + X;
            LONG Delta = 0;
            ULONG Column = 0;
            while (Column < Width)
            {
                ULONG Raw = Width;
                ULONG Repeat = 0;
                if (Compressed)
                {
                    if (At == Size)
                        return false;
                    BYTE Control = Data[At++];
                    Raw = Control >> 4;
                    Repeat = Control & 15;
                    if (Repeat == 1 || Repeat == 2)
                    {
                        Repeat = Repeat * 16 + Raw;
                        Raw = 0;
                    }
                }
                if (!(Raw + Repeat) || Raw + Repeat > Width - Column || Raw > Size - At)
                    return false;

                for (ULONG Index = 0; Index < Raw + Repeat; ++Index, ++Column)
                {
                    if (Index < Raw)
                    {
                        Delta = Data[At++];
                        if (Compressed && Row)
                            Delta = (Delta & 1) ? -((Delta + 1) >> 1) : Delta >> 1;
                    }
                    LONG Value = Delta;
                    if (Compressed && Row)
                    {
                        LONG Previous = (LONG)Column + (BottomUp ? State->Width : -(LONG)State->Width);
                        Value += (Pixels[Previous] >> Shift) & 255;
                    }
                    ULONG Mask = 255UL << Shift;
                    Pixels[Column] = (Pixels[Column] & ~Mask) | ((ULONG)(BYTE)Value << Shift);
                }
            }
        }
    }
    return At == Size || (!Compressed && At + 1 == Size);
}

static GraphicsSurface *
FindSurface(
    _Inout_ Graphics &Gfx,
    _In_ USHORT Id)
{
    for (ULONG Index = 0; Index < ARRAYSIZE(Gfx.Surfaces); ++Index)
    {
        GraphicsSurface &Surface = Gfx.Surfaces[Index];
        if (Surface.Pixels && Surface.Id == Id)
            return &Surface;
    }
    return NULL;
}

static void
ReleaseContexts(
    _Inout_ Graphics &Gfx,
    _Inout_ GraphicsSurface &Surface);

static void
FreeSurface(
    _Inout_ Graphics &Gfx,
    _Inout_ GraphicsSurface &Surface)
{
    if (!Surface.Pixels)
        return;
    if (Gfx.VideoSurface == &Surface)
        Gfx.VideoSurface = NULL;
    ReleaseContexts(Gfx, Surface);
    Gfx.SurfacePixels -= Surface.Width * Surface.Height;
    HeapFree(GetProcessHeap(), 0, Surface.Pixels);
    ZeroMemory(&Surface, sizeof(Surface));
}

static void
ClearSurfaces(
    _Inout_ Graphics &Gfx)
{
    for (ULONG Index = 0; Index < ARRAYSIZE(Gfx.Surfaces); ++Index)
        FreeSurface(Gfx, Gfx.Surfaces[Index]);
}

static PCWSTR
CreateSurface(
    _Inout_ Graphics &Gfx,
    _In_ USHORT Id,
    _In_ USHORT Width,
    _In_ USHORT Height,
    _In_ BYTE Format)
{
    if (!Gfx.Confirmed)
        return L"Graphics capabilities have not been confirmed.";
    if (Format != 0x20 && Format != 0x21)
        return L"Unsupported pixel format.";
    if (!Width || !Height || Width > 8192 || Height > 8192)
        return L"Unsupported surface dimensions.";
    if (FindSurface(Gfx, Id))
        return L"The surface ID is already in use.";

    ULONG Count = Width * Height;
    if (Count > 8192UL * 8192 - Gfx.SurfacePixels)
        return L"The surface memory limit was reached.";

    for (ULONG Index = 0; Index < ARRAYSIZE(Gfx.Surfaces); ++Index)
    {
        GraphicsSurface &Surface = Gfx.Surfaces[Index];
        if (Surface.Pixels)
            continue;

        Surface.Pixels = static_cast<ULONG *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                                       Count * sizeof(*Surface.Pixels)));
        if (!Surface.Pixels)
            return L"Could not allocate the surface buffer.";
        Surface.Id = Id;
        Surface.Width = Width;
        Surface.Height = Height;
        Gfx.SurfacePixels += Count;
        return NULL;
    }
    return L"The surface count limit was reached.";
}

static bool
PresentSurface(
    _Inout_ Connection *State,
    _Inout_ GraphicsSurface &Surface)
{
    if (!Surface.Dirty || !Surface.Mapped || State->Display->Started ||
        !State->Pixels || Surface.X >= State->Width || Surface.Y >= State->Height)
    {
        return false;
    }

    ULONG Width = min(Surface.TargetWidth, State->Width - Surface.X);
    ULONG Height = min(Surface.TargetHeight, State->Height - Surface.Y);
    for (ULONG Row = 0; Row < Height; ++Row)
    {
        ULONG *Dest = State->Pixels + (Surface.Y + Row) * State->Width + Surface.X;
        ULONG SourceY = Row * Surface.Height / Surface.TargetHeight;
        ULONG *Source = Surface.Pixels + SourceY * Surface.Width;
        if (Surface.Width == Surface.TargetWidth)
            CopyMemory(Dest, Source, Width * sizeof(*Dest));
        else
        {
            for (ULONG X = 0; X < Width; ++X)
                Dest[X] = Source[X * Surface.Width / Surface.TargetWidth];
        }
    }
    Surface.Dirty = false;
    return true;
}

struct CachedBitmap
{
    BYTE Key[8];
    ULONG *Pixels;
    USHORT Width;
    USHORT Height;
};

static void
EvictBitmap(
    _Inout_ Graphics &Gfx,
    _Inout_ CachedBitmap &Entry)
{
    if (!Entry.Pixels)
        return;
    Gfx.BitmapBytes -= Entry.Width * Entry.Height * sizeof(*Entry.Pixels);
    HeapFree(GetProcessHeap(), 0, Entry.Pixels);
    ZeroMemory(&Entry, sizeof(Entry));
}

static void
ReleaseBitmaps(
    _Inout_ Graphics &Gfx)
{
    if (Gfx.Bitmaps)
    {
        for (ULONG Index = 0; Index < Gfx.BitmapSlots; ++Index)
            EvictBitmap(Gfx, Gfx.Bitmaps[Index]);
        HeapFree(GetProcessHeap(), 0, Gfx.Bitmaps);
        Gfx.Bitmaps = NULL;
    }
    Gfx.BitmapSlots = 0;
}

static PCWSTR
StoreBitmap(
    _Inout_ Graphics &Gfx,
    _Inout_ CachedBitmap &Entry,
    _In_reads_(20) const BYTE *Data)
{
    GraphicsSurface *Source = FindSurface(Gfx, Little16(Data));
    if (!Source)
        return L"The source surface does not exist.";

    ULONG X = Little16(Data + 12);
    ULONG Y = Little16(Data + 14);
    ULONG Right = Little16(Data + 16);
    ULONG Bottom = Little16(Data + 18);
    if (X >= Right || Y >= Bottom || Right > Source->Width || Bottom > Source->Height)
        return L"The source rectangle is outside the surface.";

    USHORT Width = (USHORT)(Right - X);
    USHORT Height = (USHORT)(Bottom - Y);
    ULONG Size = Width * Height * sizeof(*Entry.Pixels);
    ULONG Previous = Entry.Width * Entry.Height * sizeof(*Entry.Pixels);
    ULONG Limit = Gfx.BitmapSlots == 4096 ? 16 * 1024 * 1024 : 100 * 1024 * 1024;
    if (Size > Limit - (Gfx.BitmapBytes - Previous))
        return L"The bitmap exceeds the negotiated cache capacity.";

    if (Size != Previous)
    {
        ULONG *Pixels = static_cast<ULONG *>(HeapAlloc(GetProcessHeap(), 0, Size));
        if (!Pixels)
            return L"Could not allocate the bitmap.";
        EvictBitmap(Gfx, Entry);
        Entry.Pixels = Pixels;
        Gfx.BitmapBytes += Size;
    }
    Entry.Width = Width;
    Entry.Height = Height;
    CopyMemory(Entry.Key, Data + 2, sizeof(Entry.Key));
    for (ULONG Row = 0; Row < Height; ++Row)
    {
        const ULONG *Input = Source->Pixels + (Y + Row) * Source->Width + X;
        CopyMemory(Entry.Pixels + Row * Width, Input, Width * sizeof(*Input));
    }
    return NULL;
}

static PCWSTR
BitmapCommand(
    _Inout_ Connection *State,
    _In_ USHORT Command,
    _In_ Span Body)
{
    Graphics &Gfx = *State->Display;
    const BYTE *Data = Body.Data;
    State->CacheSlot = 0;
    if ((Command == 6 && Body.Count != 20) ||
        (Command == 7 && Body.Count < 10) ||
        (Command == 8 && Body.Count != 2))
    {
        return L"Invalid bitmap cache command length.";
    }

    USHORT Slot = Little16(Data + (Command == 6 ? 10 : 0));
    State->CacheSlot = Slot;
    if (!Slot || Slot > Gfx.BitmapSlots)
        return L"The slot is outside the negotiated cache.";

    if (!Gfx.Bitmaps)
    {
        if (Command != 6)
            return L"The bitmap cache is empty.";
        Gfx.Bitmaps = static_cast<CachedBitmap *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                                          Gfx.BitmapSlots * sizeof(*Gfx.Bitmaps)));
        if (!Gfx.Bitmaps)
            return L"Could not allocate the bitmap cache.";
    }

    CachedBitmap &Entry = Gfx.Bitmaps[Slot - 1];
    if (Command == 6)
        return StoreBitmap(Gfx, Entry, Data);
    if (!Entry.Pixels)
        return L"The slot contains no bitmap.";
    if (Command == 8)
    {
        EvictBitmap(Gfx, Entry);
        return NULL;
    }

    GraphicsSurface *Dest = FindSurface(Gfx, Little16(Data + 2));
    if (!Dest)
        return L"The destination surface does not exist.";
    ULONG Count = Little16(Data + 4);
    if (Body.Count != 6 + Count * 4)
        return L"Invalid destination point count.";

    for (ULONG Index = 0; Index < Count; ++Index)
    {
        const BYTE *Point = Data + 6 + Index * 4;
        if (Little16(Point) + Entry.Width > Dest->Width ||
            Little16(Point + 2) + Entry.Height > Dest->Height)
        {
            return L"The cached bitmap would extend beyond the surface.";
        }
    }
    for (ULONG Index = 0; Index < Count; ++Index)
    {
        const BYTE *Point = Data + 6 + Index * 4;
        ULONG X = Little16(Point);
        ULONG Y = Little16(Point + 2);
        for (ULONG Row = 0; Row < Entry.Height; ++Row)
        {
            ULONG *Output = Dest->Pixels + (Y + Row) * Dest->Width + X;
            CopyMemory(Output, Entry.Pixels + Row * Entry.Width, Entry.Width * sizeof(*Output));
        }
    }
    Dest->Dirty = true;
    if (PresentSurface(State, *Dest))
        ++State->Generation;
    return NULL;
}

#include "bitmap.inl"

static bool
ClassicBitmap(
    _In_ const PixelBlock &Dest,
    _In_ Span Data);

static HRESULT
WriteBitmap(
    _Inout_ Connection *State,
    _In_ Span Body)
{
    Graphics &Gfx = *State->Display;
    Gfx.ClearStage = NULL;
    const BYTE *Data = Body.Data;
    if (Body.Count < 17)
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

    State->SurfaceId = Little16(Data);
    State->WriteCodec = Little16(Data + 2);
    State->SurfaceFormat = Data[4];
    State->WriteSize = Body.Count - 17;
    for (ULONG Index = 0; Index < ARRAYSIZE(State->WriteRect); ++Index)
        State->WriteRect[Index] = Little16(Data + 5 + Index * 2);

    GraphicsSurface *Dest = FindSurface(Gfx, State->SurfaceId);
    if (!Dest)
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    if (Little32(Data + 13) != State->WriteSize)
        return HRESULT_FROM_WIN32(ERROR_BAD_LENGTH);
    if (Data[4] != 0x20 && Data[4] != 0x21)
        return HRESULT_FROM_WIN32(ERROR_INVALID_PIXEL_FORMAT);

    ULONG X = State->WriteRect[0];
    ULONG Y = State->WriteRect[1];
    ULONG Right = State->WriteRect[2];
    ULONG Bottom = State->WriteRect[3];
    if (Right < X || Bottom < Y || Right > Dest->Width || Bottom > Dest->Height)
        return E_INVALIDARG;

    ULONG Width = Right - X;
    ULONG Height = Bottom - Y;
    Connection Target = *State;
    Target.Width = Dest->Width;
    Target.Height = Dest->Height;
    Target.Pixels = Dest->Pixels;
    Span Payload = {Data + 17, State->WriteSize};
    if (State->WriteCodec == 0x0b)
    {
        if (!Gfx.Video || !Gfx.Avc)
            return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        if (Gfx.VideoSurface != Dest)
        {
            Gfx.VideoSurface = NULL;
            HRESULT Status = Gfx.Video->Open(Target.Width, Target.Height);
            if (Status != S_OK)
                return FAILED(Status) ? Status : E_FAIL;
            Gfx.VideoSurface = Dest;
        }
        HRESULT Status = Gfx.Video->Decode(Target, Payload.Data, Payload.Count);
        if (Status != S_OK)
            return Status;
    }
    else
    {
        if (!Width || !Height)
            return E_INVALIDARG;
        PixelBlock Block = {Dest->Pixels + Y * Dest->Width + X, Dest->Width, Width, Height};
        switch (State->WriteCodec)
        {
            case 0:
                if (Width * Height * 4 != Payload.Count)
                    return HRESULT_FROM_WIN32(ERROR_BAD_LENGTH);
                for (ULONG Row = 0; Row < Height; ++Row)
                {
                    ULONG *Output = Block.Pixels + Row * Block.Stride;
                    for (ULONG Column = 0; Column < Width; ++Column)
                        Output[Column] = Little32(Payload.Data + (Row * Width + Column) * 4) & 0xffffff;
                }
                break;
            case 3:
                if (!ClassicBitmap(Block, Payload))
                    return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
                break;
            case 8:
                if (!ClearBitmap(Gfx, Block, Payload))
                    return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
                break;
            case 10:
                if (!Planar(&Target, Payload.Data, Payload.Count, X, Y, Width, Height, false))
                    return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
                break;
            case 12:
                if (!AlphaBitmap(Block, Payload))
                    return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
                break;
            default:
                return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        }
    }

    Dest->Dirty = true;
    if (PresentSurface(State, *Dest))
        ++State->Generation;
    return S_OK;
}

static bool
GraphicsRect(
    _Inout_ Connection *State,
    _In_ USHORT Command,
    _In_ Span Body)
{
    Graphics &Gfx = *State->Display;
    const BYTE *Data = Body.Data;
    if (Body.Count < 16)
        return false;
    GraphicsSurface *Source = FindSurface(Gfx, Little16(Data));
    GraphicsSurface *Dest = Command == 5 ? FindSurface(Gfx, Little16(Data + 2)) : Source;
    if (!Source || !Dest)
        return false;

    ULONG Count = Command == 4 ? Little16(Data + 6) : Little16(Data + 12);
    if (!Count || Body.Count != (Command == 4 ? 8 + Count * 8 : 14 + Count * 4))
        return false;

    for (ULONG Index = 0; Index < Count; ++Index)
    {
        const BYTE *Rect = Data + (Command == 4 ? 8 + Index * 8 : 4);
        ULONG X = Little16(Rect);
        ULONG Y = Little16(Rect + 2);
        ULONG Right = Little16(Rect + 4);
        ULONG Bottom = Little16(Rect + 6);
        if (Right <= X || Bottom <= Y || Right > Source->Width || Bottom > Source->Height)
            return false;

        ULONG Width = Right - X;
        ULONG Height = Bottom - Y;
        ULONG DestX = Command == 5 ? Little16(Data + 14 + Index * 4) : X;
        ULONG DestY = Command == 5 ? Little16(Data + 16 + Index * 4) : Y;
        if (DestX + Width > Dest->Width || DestY + Height > Dest->Height)
            return false;
        for (ULONG Line = 0; Line < Height; ++Line)
        {
            ULONG Row = DestY > Y ? Height - Line - 1 : Line;
            ULONG *Output = Dest->Pixels + (DestY + Row) * Dest->Width + DestX;
            if (Command == 5)
            {
                ULONG *Input = Source->Pixels + (Y + Row) * Source->Width + X;
                MoveMemory(Output, Input, Width * sizeof(*Output));
                continue;
            }
            for (ULONG Column = 0; Column < Width; ++Column)
            {
                ULONG Color = Little32(Data + 2);
                Output[Column] = Color & 0xffffff;
            }
        }
    }
    Dest->Dirty = true;
    if (PresentSurface(State, *Dest))
        ++State->Generation;
    return true;
}

class BitReader
{
    const BYTE *Data;
    ULONG Position;
    ULONG Limit;

public:
    explicit
    BitReader(
        _In_ Span Stream) : Data(Stream.Data), Position(0), Limit(Stream.Count * 8)
    {
    }

    BitReader(
        _In_reads_bytes_(Length) const BYTE *Bytes,
        _In_ ULONG Length) : Data(Bytes), Position(0), Limit((Length - 1) * 8 - Bytes[Length - 1])
    {
    }

    bool Done() const
    {
        return Position == Limit;
    }

    bool
    Read(
        _In_ ULONG Count,
        _Out_ ULONG &Value)
    {
        if (Position > Limit || Count > Limit - Position)
            return false;
        Value = 0;
        while (Count)
        {
            ULONG Shift = Position & 7;
            ULONG Take = min(Count, 8 - Shift);
            Value = (Value << Take) | ((Data[Position / 8] >> (8 - Shift - Take)) & ((1UL << Take) - 1));
            Position += Take;
            Count -= Take;
        }
        return true;
    }

    void Align()
    {
        Position = (Position + 7) & ~7UL;
    }
};

#include "wavelet.inl"

static const ULONG HistorySize = 2500000;

class SegmentDecoder
{
    Graphics &Channel;
    ULONG Limit;

    bool
    Append(
        _In_ ULONG Value)
    {
        if (Channel.ExpandedSize == Limit)
            return false;
        Channel.Expanded[Channel.ExpandedSize++] = (BYTE)Value;
        Channel.History[Channel.Cursor++] = (BYTE)Value;
        if (Channel.Cursor == HistorySize)
            Channel.Cursor = 0;
        if (Channel.Recorded < HistorySize)
            ++Channel.Recorded;
        return true;
    }

    bool
    Match(
        _Inout_ BitReader &Bits,
        _In_ ULONG Code)
    {
        static const ULONG Base[] = {0, 32, 160, 672, 1696, 5792, 22176, 54944, 317088, 1365664, 2414240};
        static const BYTE Width[] = {5, 7, 9, 10, 12, 14, 15, 18, 20, 20, 21};
        ULONG Index, Value;
        if (Code >= 17 && Code <= 21)
        {
            Index = Code - 17;
        }
        else if (Code == 22 && Bits.Read(1, Value))
        {
            Index = 5 + Value;
        }
        else if (Code == 23 && Bits.Read(2, Value) && Value <= 2)
        {
            Index = 7 + Value;
            if (Value == 2)
            {
                if (!Bits.Read(1, Value))
                    return false;
                Index += Value;
            }
        }
        else
        {
            return false;
        }
        if (!Bits.Read(Width[Index], Value))
            return false;
        ULONG Distance = Base[Index] + Value;
        if (!Distance)
        {
            ULONG Run;
            if (!Bits.Read(15, Run) || Run > Limit - Channel.ExpandedSize)
                return false;
            Bits.Align();
            for (ULONG Byte = 0; Byte < Run; ++Byte)
            {
                if (!Bits.Read(8, Value) || !Append(Value))
                    return false;
            }
            return true;
        }
        if (Distance > Channel.Recorded)
            return false;
        ULONG Extra = 1;
        do
        {
            if (!Bits.Read(1, Value))
                return false;
            Extra += Value;
        } while (Value && Extra <= 15);
        ULONG Count = 3;
        if (Extra > 1)
        {
            if (Extra > 15 || !Bits.Read(Extra, Value))
                return false;
            Count = (1UL << Extra) + Value;
        }
        if (Count > Limit - Channel.ExpandedSize)
            return false;
        ULONG Source = (Channel.Cursor + HistorySize - Distance) % HistorySize;
        for (ULONG Byte = 0; Byte < Count; ++Byte)
        {
            Append(Channel.History[Source++]);
            if (Source == HistorySize)
                Source = 0;
        }
        return true;
    }

    bool
    Token(
        _Inout_ BitReader &Bits)
    {
        ULONG Code, Value;
        if (!Bits.Read(5, Code))
            return false;
        if (Code < 16)
        {
            if (!Bits.Read(4, Value))
                return false;
            Value |= Code << 4;
            if (Value <= 12 || (Value >= 0x38 && Value <= 0x40) ||
                Value == 0x66 || Value == 0x80 || Value == 255)
            {
                return false;
            }
            return Append(Value);
        }
        if (Code < 24)
            return Match(Bits, Code);
        if (Code < 26)
            return Append(Code - 24);
        if (!Bits.Read(1, Value))
            return false;
        Code = Code * 2 + Value;
        if (Code < 55)
            return Append(Code == 54 ? 255 : Code - 50);
        if (!Bits.Read(1, Value))
            return false;
        Code = Code * 2 + Value;
        if (Code < 118)
            return Append(Code - 106);
        if (Code < 126)
            return Append(Code == 125 ? 128 : Code - 60);
        static const BYTE Last[] = {12, 0x38, 0x39, 0x66};
        return Bits.Read(1, Value) && Append(Last[(Code - 126) * 2 + Value]);
    }

public:
    explicit
    SegmentDecoder(
        _Inout_ Graphics &Gfx) : Channel(Gfx), Limit(0)
    {
    }

    bool
    Decode(
        _In_ Span Block,
        _In_ ULONG Total)
    {
        if (Block.Count < 2 || Block.Count > 66536 || (Block.Data[0] & 15) != 4)
            return false;
        Limit = min(Total, Channel.ExpandedSize + 65535);
        if (!(Block.Data[0] & 0x20))
        {
            ULONG Size = Block.Count - 1;
            if (Size > Limit - Channel.ExpandedSize)
                return false;
            CopyMemory(Channel.Expanded + Channel.ExpandedSize, Block.Data + 1, Size);
            Channel.ExpandedSize += Size;
            ULONG First = min(Size, HistorySize - Channel.Cursor);
            CopyMemory(Channel.History + Channel.Cursor, Block.Data + 1, First);
            if (First != Size)
                CopyMemory(Channel.History, Block.Data + 1 + First, Size - First);
            Channel.Cursor = (Channel.Cursor + Size) % HistorySize;
            Channel.Recorded = min(Channel.Recorded + Size, HistorySize);
            return true;
        }
        if (Block.Count < 3 || Block.Data[Block.Count - 1] > 7)
            return false;
        BitReader Bits(Block.Data + 1, Block.Count - 1);
        while (!Bits.Done())
        {
            if (!Token(Bits))
                return false;
        }
        return true;
    }
};

void Graphics::Release()
{
    ClearSurfaces(*this);
    FreeClearCache(*this);
    ReleaseBitmaps(*this);
    for (ULONG Index = 0; Index < ARRAYSIZE(Shapes); ++Index)
    {
        if (Shapes[Index])
            HeapFree(GetProcessHeap(), 0, Shapes[Index]);
        Shapes[Index] = NULL;
    }
    if (FastBuffer)
        HeapFree(GetProcessHeap(), 0, FastBuffer);
    FastBuffer = NULL;
    FastLength = 0;
    if (ChannelBuffer)
        HeapFree(GetProcessHeap(), 0, ChannelBuffer);
    ChannelBuffer = NULL;
    ChannelSize = ChannelUsed = 0;
    if (History)
        HeapFree(GetProcessHeap(), 0, History);
    if (Expanded)
        HeapFree(GetProcessHeap(), 0, Expanded);
    if (Large)
        HeapFree(GetProcessHeap(), 0, Large);
    History = Expanded = Large = NULL;
    Recorded = Cursor = ExpandedSize = ExpandedCapacity = Capacity = 0;
}

bool
Graphics::Expand(
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    Span Stream = {Data, Size};
    Span Header;
    if (!Stream.Take(1, &Header))
        return false;
    bool Multi = Header.Data[0] == 0xe1;
    ULONG Count = 1;
    ULONG Total = 65535;
    if (Multi)
    {
        if (!Stream.Take(6, &Header))
            return false;
        Count = Little16(Header.Data);
        Total = Little32(Header.Data + 2);
        if (!Count || !Total || Total > 16 * 1024 * 1024 || Total > Count * 65535UL)
            return false;
    }
    else if (Header.Data[0] != 0xe0)
    {
        return false;
    }
    if (!History)
        History = (BYTE *)HeapAlloc(GetProcessHeap(), 0, HistorySize);
    if (!History)
        return false;
    if (ExpandedCapacity < Total)
    {
        BYTE *Memory = (BYTE *)HeapAlloc(GetProcessHeap(), 0, Total);
        if (!Memory)
            return false;
        if (Expanded)
            HeapFree(GetProcessHeap(), 0, Expanded);
        Expanded = Memory;
        ExpandedCapacity = Total;
    }
    ExpandedSize = 0;
    SegmentDecoder Decoder(*this);
    for (ULONG Index = 0; Index < Count; ++Index)
    {
        Span Block;
        if (Multi && !Stream.Take(4, &Header))
            return false;
        if (!Stream.Take(Multi ? Little32(Header.Data) : Stream.Count, &Block) ||
            !Decoder.Decode(Block, Total))
        {
            return false;
        }
    }
    return !Stream.Count && ExpandedSize && (!Multi || ExpandedSize == Total);
}

static bool
ResetOutput(
    _Inout_ Connection *State,
    _In_ Span Body)
{
    Graphics &Gfx = *State->Display;
    if (!Gfx.Confirmed || Body.Count != 332 || Little32(Body.Data + 8) > 16)
        return false;
    ULONG Width = Little32(Body.Data);
    ULONG Height = Little32(Body.Data + 4);
    if (!Width || Width > 8192 || !Height || Height > 8192)
        return false;
    if (Width != State->Width || Height != State->Height)
    {
        if (!State->OwnsPixels)
            return false;
        ULONG *Pixels = static_cast<ULONG *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                                      Width * Height * sizeof(*Pixels)));
        if (!Pixels)
            return false;
        HeapFree(GetProcessHeap(), 0, State->Pixels);
        State->Pixels = Pixels;
        State->Width = (USHORT)Width;
        State->Height = (USHORT)Height;
        ++State->Generation;
    }
    if (Gfx.Avc)
        Gfx.Video->Reset();
    Gfx.Started = false;
    return true;
}

static bool
GraphicsStream(
    _Inout_ Connection *State,
    _In_ Span Stream)
{
    Graphics &Gfx = *State->Display;
    Span Header;
    State->UpdateStage = L"ZGFX";
    State->UpdateCode = Stream.Count ? Stream.Data[0] : 0;
    if (!Gfx.Expand(Stream.Data, Stream.Count))
        return false;
    Stream.Data = Gfx.Expanded;
    Stream.Count = Gfx.ExpandedSize;
    while (Stream.Count)
    {
        if (!Stream.Take(8, &Header) || Little16(Header.Data + 2))
            return false;
        USHORT Command = Little16(Header.Data);
        State->UpdateStage = L"RDPGFX";
        State->UpdateCode = Command;
        ULONG Length = Little32(Header.Data + 4);
        Span Body;
        if (Length < 8 || !Stream.Take(Length - 8, &Body))
            return false;
        const BYTE *Data = Body.Data;
        switch (Command)
        {
            case 19:
                if (Gfx.Confirmed || Body.Count != 12 || Little32(Data + 4) != 4)
                    return false;
                if (Little32(Data) != 0x80004 && (!Gfx.OfferedAvc || Little32(Data) != 0x80105))
                    return false;
                Gfx.Avc = Little32(Data) == 0x80105 && (Little32(Data + 8) & 0x10);
                Gfx.BitmapSlots = (Little32(Data + 8) & 3) ? 4096 : 25600;
                Gfx.Confirmed = true;
                break;
            case 14:
                if (!ResetOutput(State, Body))
                    return false;
                break;
            case 17:
                // This client has no persistent cache entries to offer.
                if (Body.Count != 2 || Little16(Data))
                    return false;
                break;
            case 6:
            case 7:
            case 8:
                State->CacheError = BitmapCommand(State, Command, Body);
                if (State->CacheError)
                    return false;
                break;
            case 9:
                if (Body.Count != 7)
                    return false;
                State->SurfaceId = Little16(Data);
                State->SurfaceWidth = Little16(Data + 2);
                State->SurfaceHeight = Little16(Data + 4);
                State->SurfaceFormat = Data[6];
                State->SurfaceError = CreateSurface(Gfx, State->SurfaceId, State->SurfaceWidth,
                                                    State->SurfaceHeight, State->SurfaceFormat);
                if (State->SurfaceError)
                    return false;
                break;
            case 10:
            {
                if (Body.Count != 2)
                    return false;
                GraphicsSurface *Surface = FindSurface(Gfx, Little16(Data));
                if (!Surface)
                    return false;
                FreeSurface(Gfx, *Surface);
                break;
            }
            case 15:
            case 23:
            {
                if (Body.Count != (Command == 15 ? 12 : 20))
                    return false;
                GraphicsSurface *Surface = FindSurface(Gfx, Little16(Data));
                if (!Surface)
                    return false;
                Surface->TargetWidth = Command == 15 ? Surface->Width : Little32(Data + 12);
                Surface->TargetHeight = Command == 15 ? Surface->Height : Little32(Data + 16);
                if (!Surface->TargetWidth || !Surface->TargetHeight)
                    return false;
                Surface->X = Little32(Data + 4);
                Surface->Y = Little32(Data + 8);
                Surface->Dirty = Surface->Dirty || Surface->Mapped;
                Surface->Mapped = true;
                if (PresentSurface(State, *Surface))
                    ++State->Generation;
                break;
            }
            case 11:
                if (Gfx.Started || Body.Count != 8)
                    return false;
                Gfx.Frame = Little32(Data + 4);
                Gfx.Started = true;
                break;
            case 12:
                if (!Gfx.Started || Body.Count != 4 || Little32(Data) != Gfx.Frame ||
                    Gfx.PendingFrames >= ARRAYSIZE(Gfx.Acknowledgments))
                {
                    return false;
                }
                Gfx.Acknowledgments[Gfx.PendingFrames++] = Gfx.Frame;
                Gfx.Started = false;
                for (ULONG Index = 0; Index < ARRAYSIZE(Gfx.Surfaces); ++Index)
                    PresentSurface(State, Gfx.Surfaces[Index]);
                ++State->Generation;
                ++Gfx.Decoded;
                Gfx.Reply = 13;
                Gfx.ReplyId = Gfx.Channel;
                break;
            case 2:
            case 3:
                Gfx.WaveletError = WaveletCommand(State, Command, Body);
                if (Gfx.WaveletError)
                    return false;
                break;
            case 1:
                if (Body.Count < 17)
                    return false;
                State->WriteStatus = WriteBitmap(State, Body);
                if (FAILED(State->WriteStatus))
                    return false;
                break;
            case 4:
            case 5:
                if (!GraphicsRect(State, Command, Body))
                    return false;
                break;
            default:
                return false;
        }
    }
    return true;
}

static bool
ChannelValue(
    _Inout_ Span *Stream,
    _In_ ULONG Format,
    _Out_ ULONG *Value)
{
    Span Bytes;
    if (Format > 2 || !Stream->Take(1UL << Format, &Bytes))
        return false;
    *Value = Format == 0 ? Bytes.Data[0] :
             Format == 1 ? Little16(Bytes.Data) : Little32(Bytes.Data);
    return true;
}

static bool
DynamicMessage(
    _Inout_ Connection *State,
    _In_ Span Message)
{
    Graphics &Gfx = *State->Display;
    Span Header;
    State->UpdateStage = L"Virtual channel";
    if (Gfx.Reply || !Message.Take(8, &Header))
        return false;
    ULONG Total = Little32(Header.Data);
    ULONG Flags = Little32(Header.Data + 4);
    State->UpdateCode = Flags;
    if (!Total || !Message.Count || Message.Count > Total || (Flags & 0x00200000))
        return false;

    // A static channel chunk can contain only part of a drdynvc message.
    ULONG Boundary = Flags & 3;
    if (Boundary == 1)
    {
        if (Gfx.ChannelUsed || Total > 16 * 1024 * 1024 || Message.Count == Total)
            return false;
        BYTE *Buffer = (BYTE *)HeapAlloc(GetProcessHeap(), 0, Total);
        if (!Buffer)
            return false;
        if (Gfx.ChannelBuffer)
            HeapFree(GetProcessHeap(), 0, Gfx.ChannelBuffer);
        Gfx.ChannelBuffer = Buffer;
        Gfx.ChannelSize = Total;
    }
    if (Gfx.ChannelSize)
    {
        if (Boundary == 3 || Total != Gfx.ChannelSize || Message.Count > Total - Gfx.ChannelUsed)
            return false;
        CopyMemory(Gfx.ChannelBuffer + Gfx.ChannelUsed, Message.Data, Message.Count);
        Gfx.ChannelUsed += Message.Count;
        if (Boundary != 2)
            return Gfx.ChannelUsed < Total;
        if (Gfx.ChannelUsed != Total)
            return false;
        Message.Data = Gfx.ChannelBuffer;
        Message.Count = Total;
        Gfx.ChannelSize = Gfx.ChannelUsed = 0;
    }
    else if (Boundary == 2 || Total != Message.Count)
    {
        return false;
    }
    if (!Message.Take(1, &Header))
        return false;
    BYTE First = Header.Data[0];
    ULONG Command = First >> 4;
    State->UpdateStage = L"drdynvc";
    State->UpdateCode = Command;
    if (Command == 5)
    {
        if (Message.Count < 3 || !Little16(Message.Data + 1))
            return false;
        Gfx.Reply = 5;
        return true;
    }
    ULONG Id;
    if (!ChannelValue(&Message, First & 3, &Id))
        return false;
    if (Command == 1)
    {
        static const char Name[] = "Microsoft::Windows::RDS::Graphics";
        static const char InputName[] = "Microsoft::Windows::RDS::Input";
        if ((Gfx.GraphicsOpen && Id == Gfx.Channel) || (Gfx.InputOpen && Id == Gfx.InputChannel))
            return false;
        if (!Gfx.InputOpen && Message.Count == sizeof(InputName) &&
            !memcmp(Message.Data, InputName, sizeof(InputName)))
        {
            Gfx.InputOpen = true;
            Gfx.InputChannel = Gfx.ReplyId = Id;
            Gfx.Reply = 3;
            return true;
        }
        bool Match = !Gfx.GraphicsOpen && Message.Count == sizeof(Name);
        for (ULONG Index = 0; Match && Index < sizeof(Name); ++Index)
            Match = Message.Data[Index] == Name[Index];
        if (Match)
        {
            Gfx.Cursor = Gfx.Recorded = 0;
            Gfx.GraphicsOpen = true;
            Gfx.Channel = Id;
            Gfx.OfferedAvc = Gfx.Video && Gfx.Video->Open(State->Width, State->Height) == S_OK;
        }
        Gfx.ReplyId = Id;
        Gfx.Reply = Match ? 1 : 2;
        return true;
    }
    if (Gfx.InputOpen && Gfx.InputChannel == Id)
    {
        if (Command == 4)
        {
            Gfx.InputOpen = Gfx.Suspended = false;
            Gfx.TouchVersion = 0;
            ++Gfx.TouchEpoch;
            return !Message.Count;
        }
        if (Command != 3 || Message.Count < 6 || Little32(Message.Data + 2) != Message.Count)
            return false;
        USHORT Type = Little16(Message.Data);
        if (Type == 1)
        {
            if (Gfx.TouchVersion || (Message.Count != 10 && Message.Count != 14))
                return false;
            ULONG Version = Little32(Message.Data + 6);
            if (Version < 0x10000)
                return false;
            Gfx.TouchVersion = min(Version, 0x10001UL);
            ++Gfx.TouchEpoch;
            Gfx.ReplyId = Id;
            Gfx.Reply = 4;
            return true;
        }
        if (!Gfx.TouchVersion || Message.Count != 6 || (Type != 4 && Type != 5))
            return false;
        if (Gfx.Suspended != (Type == 4))
        {
            Gfx.Suspended = Type == 4;
            ++Gfx.TouchEpoch;
        }
        return true;
    }
    if (!Gfx.GraphicsOpen || Gfx.Channel != Id)
        return false;
    if (Command == 4)
    {
        if (Gfx.OfferedAvc)
            Gfx.Video->Reset();
        Gfx.GraphicsOpen = false;
        Gfx.Avc = Gfx.OfferedAvc = false;
        Gfx.Channel = Gfx.Expected = Gfx.Received = 0;
        ClearSurfaces(Gfx);
        FreeClearCache(Gfx);
        ReleaseBitmaps(Gfx);
        Gfx.Confirmed = Gfx.Started = false;
        return true;
    }
    if (Command == 2)
    {
        if (Gfx.Expected || !ChannelValue(&Message, (First >> 2) & 3, &Gfx.Expected) ||
            !Gfx.Expected || Gfx.Expected > 16 * 1024 * 1024)
        {
            return false;
        }
    }
    else if (Command != 3)
    {
        return false;
    }
    if (!Gfx.Expected)
        return GraphicsStream(State, Message);
    if (Message.Count > Gfx.Expected - Gfx.Received)
        return false;
    BYTE *Buffer = Gfx.Fragment;
    if (Gfx.Expected > sizeof(Gfx.Fragment))
    {
        if (Gfx.Capacity < Gfx.Expected)
        {
            BYTE *Memory = (BYTE *)HeapAlloc(GetProcessHeap(), 0, Gfx.Expected);
            if (!Memory)
                return false;
            if (Gfx.Large)
                HeapFree(GetProcessHeap(), 0, Gfx.Large);
            Gfx.Large = Memory;
            Gfx.Capacity = Gfx.Expected;
        }
        Buffer = Gfx.Large;
    }
    CopyMemory(Buffer + Gfx.Received, Message.Data, Message.Count);
    Gfx.Received += Message.Count;
    if (Gfx.Received != Gfx.Expected)
        return true;
    Span Complete = {Buffer, Gfx.Received};
    Gfx.Received = Gfx.Expected = 0;
    return GraphicsStream(State, Complete);
}

static bool
ParseConference(
    _In_ Span Gcc,
    _Inout_ Connection *State)
{
    static const BYTE Prefix[] = {0, 5, 0, 0x14, 0x7c, 0, 1};
    Span Header;
    if (!Gcc.Take(21, &Header))
        return false;
    for (ULONG Index = 0; Index < sizeof(Prefix); ++Index)
    {
        if (Header.Data[Index] != Prefix[Index])
            return false;
    }
    if (Header.Data[8] != 0x14 || Header.Data[13] != 0 ||
        Little32(Header.Data + 17) != 0x6e44634d || !Gcc.Length())
    {
        return false;
    }

    bool Core = false;
    bool Net = false;
    bool Secure = false;
    while (Gcc.Count)
    {
        Span Block;
        if (!Gcc.Take(4, &Header))
            return false;
        ULONG Size = Little16(Header.Data + 2);
        if (Size < 4 || !Gcc.Take(Size - 4, &Block))
            return false;
        const BYTE *Field = Block.Data;
        switch (Little16(Header.Data))
        {
            case 0x0c01:
                if (Core || Block.Count < 4 || (Block.Count & 3) ||
                    (Block.Count >= 8 && Little32(Field + 4) != Offered))
                {
                    return false;
                }
                Core = true;
                break;

            case 0x0c02:
                if (Secure || Block.Count != 8 || Little32(Field) || Little32(Field + 4))
                    return false;
                Secure = true;
                break;

            case 0x0c03:
                if (Net || Block.Count < 4 || Little16(Field) < 1001)
                    return false;
                State->Global = Little16(Field);
                if (Little16(Field + 2) == 1 && Block.Count == 8)
                {
                    State->Dynamic = Little16(Field + 4);
                    if (State->Dynamic < 1001 || State->Dynamic == State->Global)
                        return false;
                }
                else if (Little16(Field + 2) || Block.Count != 4)
                {
                    return false;
                }
                Net = true;
                break;
        }
    }
    return Core && Secure && Net;
}

static bool
ParseResponse(
    _In_reads_bytes_(Size) const BYTE *Input,
    _In_ ULONG Size,
    _Inout_ Connection *State)
{
    if (Size < 3 || Input[0] != 0x7f)
        return false;
    Span Frame = {Input + 1, Size - 1};
    Span Body, Item, Parameters;
    if (!Frame.Element(0x66, &Body) || Frame.Count ||
        !Body.Element(10, &Item) || Item.Count != 1 || Item.Data[0] ||
        !Body.Element(2, &Item) || !Item.Count || Item.Count > 4 ||
        !Body.Element(0x30, &Parameters))
    {
        return false;
    }

    for (ULONG Index = 0; Index < 8; ++Index)
    {
        if (!Parameters.Element(2, &Item) || !Item.Count || Item.Count > 4)
            return false;
    }
    return !Parameters.Count && Body.Element(4, &Item) && !Body.Count &&
           ParseConference(Item, State);
}

static bool
ParseDemand(
    _In_ Span Pdu,
    _Inout_ Connection *State)
{
    if (Pdu.Count < 18 || Little16(Pdu.Data + 2) != 0x11)
        return false;
    State->Source = Little16(Pdu.Data + 4);
    State->Share = Little32(Pdu.Data + 6);
    ULONG Description = Little16(Pdu.Data + 10);
    ULONG Size = Little16(Pdu.Data + 12);
    if (Size < 4 || Description + Size + 18 != Pdu.Count)
        return false;

    const BYTE *Start = Pdu.Data + 14 + Description;
    ULONG Count = Little16(Start);
    Span Caps = {Start + 4, Size - 4};
    bool General = false;
    bool Bitmap = false;
    for (ULONG Index = 0; Index < Count; ++Index)
    {
        Span Header, Block;
        if (!Caps.Take(4, &Header))
            return false;
        ULONG Length = Little16(Header.Data + 2);
        if (Length < 4 || !Caps.Take(Length - 4, &Block))
            return false;
        switch (Little16(Header.Data))
        {
            case 1:
                if (General || Length < 24)
                    return false;
                General = true;
                break;
            case 2:
                if (Bitmap || Length < 28)
                    return false;
                State->Depth = Little16(Block.Data);
                State->Width = Little16(Block.Data + 8);
                State->Height = Little16(Block.Data + 10);
                if (!State->Width || !State->Height || State->Width > 8192 ||
                    State->Height > 8192 || (State->Depth != 8 && State->Depth != 15 &&
                    State->Depth != 16 && State->Depth != 24 && State->Depth != 32))
                {
                    return false;
                }
                Bitmap = true;
                break;
            case 13:
                if (Length < 88)
                    return false;
                State->InputFlags = Little16(Block.Data);
                break;
            case 26:
                if (Length != 8)
                    return false;
                State->MultiFragment = true;
                break;
            case 28:
                if (Length != 12)
                    return false;
                State->SurfaceCommands = Little32(Block.Data) & 0x52;
                break;
        }
    }
    return General && Bitmap && !Caps.Count;
}

static ULONG
Expand(
    _In_ ULONG Color,
    _In_ USHORT Bits)
{
    if (Bits == 8)
        return Color;
    if (Bits >= 24)
        return Color & 0x00ffffff;
    ULONG Red = (Color >> (Bits - 5)) & 31;
    ULONG Green = (Color >> 5) & (Bits == 16 ? 63 : 31);
    ULONG Blue = Color & 31;
    Red = (Red << 3) | (Red >> 2);
    Blue = (Blue << 3) | (Blue >> 2);
    Green = Bits == 16 ? (Green << 2) | (Green >> 4) : (Green << 3) | (Green >> 2);
    return (Red << 16) | (Green << 8) | Blue;
}

static bool
ReadColor(
    _Inout_ Span *Stream,
    _In_ ULONG Bytes,
    _Out_ ULONG *Value)
{
    Span Pixel;
    if (!Stream->Take(Bytes, &Pixel))
        return false;
    *Value = Bytes == 1 ? Pixel.Data[0] : Little16(Pixel.Data);
    if (Bytes == 3)
        *Value |= (ULONG)Pixel.Data[2] << 16;
    return true;
}

static bool
Interleaved(
    _In_ Span Stream,
    _Inout_ Connection *State,
    _In_ ULONG Left,
    _In_ ULONG Bottom,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG Visible,
    _In_ USHORT Bits)
{
    if (Bits == 32 || Width > 8192)
        return false;
    ULONG Bytes = (Bits + 7) / 8;
    ULONG White = (1UL << Bits) - 1;
    ULONG Foreground = White;
    ULONG Position = 0;
    bool PreviousBackground = false;
    BYTE Previous[8192];
    while (Stream.Count)
    {
        Span Part;
        if (!Stream.Take(1, &Part))
            return false;
        ULONG Code = Part.Data[0];
        ULONG Run;
        ULONG Mask = 0;
        if (Code >= 0xf9)
        {
            if (Code == 0xf9 || Code == 0xfa)
            {
                Mask = Code == 0xf9 ? 3 : 5;
                Run = 8;
            }
            else if (Code == 0xfd || Code == 0xfe)
            {
                Run = 1;
            }
            else
            {
                return false;
            }
        }
        else if (Code >= 0xf0)
        {
            if (!Stream.Take(2, &Part))
                return false;
            Run = Little16(Part.Data);
            Code &= 15;
        }
        else
        {
            bool Short = Code >= 0xc0;
            Run = Code & (Short ? 15 : 31);
            Code = Short ? (Code >> 4) - 6 : Code >> 5;
            bool Image = Code == 2 || Code == 7;
            if (!Run)
            {
                if (!Stream.Take(1, &Part))
                    return false;
                Run = Part.Data[0] + (Image ? 1 : Short ? 16 : 32);
            }
            else if (Image)
            {
                Run *= 8;
            }
        }
        if (Code == 8)
            Run *= 2;
        if (!Run || Run > Width * Height - Position || Code == 5)
            return false;

        ULONG First = 0;
        ULONG Second = 0;
        if ((Code == 6 || Code == 7) && !ReadColor(&Stream, Bytes, &Foreground))
            return false;
        if ((Code == 3 || Code == 8) && !ReadColor(&Stream, Bytes, &First))
            return false;
        if (Code == 8 && !ReadColor(&Stream, Bytes, &Second))
            return false;

        for (ULONG Index = 0; Index < Run; ++Index, ++Position)
        {
            ULONG X = Position % Width;
            ULONG Row = Position / Width;
            ULONG Offset = (Bottom - Row) * State->Width + Left + X;
            ULONG Prior = Row && X < Visible ? State->Pixels[Offset + State->Width] : 0;
            if (Bits == 8 && Row)
                Prior = Previous[X];
            ULONG Color;
            switch (Code)
            {
                case 0:
                    Color = Prior;
                    if (!Index && PreviousBackground && Position != Width)
                        Color ^= Expand(Foreground, Bits);
                    break;
                case 1:
                case 6:
                    Color = Prior ^ Expand(Foreground, Bits);
                    break;
                case 2:
                case 7:
                case 0xf9:
                case 0xfa:
                    if (Code < 8 && !(Index & 7))
                    {
                        if (!Stream.Take(1, &Part))
                            return false;
                        Mask = Part.Data[0];
                    }
                    Color = Prior ^ ((Mask & 1) ? Expand(Foreground, Bits) : 0);
                    Mask >>= 1;
                    break;
                case 3:
                case 8:
                    Color = Expand(Code == 8 && (Index & 1) ? Second : First, Bits);
                    break;
                case 4:
                    if (!ReadColor(&Stream, Bytes, &First))
                        return false;
                    Color = Expand(First, Bits);
                    break;
                case 0xfd:
                    Color = 0xffffff;
                    break;
                case 0xfe:
                    Color = 0;
                    break;
                default:
                    return false;
            }
            if (Bits == 8)
            {
                Previous[X] = (BYTE)Color;
                Color = State->Display->Palette[(BYTE)Color];
            }
            if (X < Visible)
                State->Pixels[Offset] = Color;
        }
        PreviousBackground = Code == 0;
    }
    return Position == Width * Height;
}

static bool
DecodeRectangles(
    _In_ Span Update,
    _Inout_ Connection *State)
{
    Span Part;
    if (!State->Pixels || !Update.Take(2, &Part))
        return false;
    ULONG Count = Little16(Part.Data);
    for (ULONG Index = 0; Index < Count; ++Index)
    {
        if (!Update.Take(18, &Part))
            return false;
        const BYTE *Header = Part.Data;
        ULONG Left = Little16(Header);
        ULONG Top = Little16(Header + 2);
        ULONG Right = Little16(Header + 4);
        ULONG Bottom = Little16(Header + 6);
        ULONG Width = Little16(Header + 8);
        ULONG Height = Little16(Header + 10);
        USHORT Bits = Little16(Header + 12);
        ULONG Flags = Little16(Header + 14);
        ULONG Size = Little16(Header + 16);
        if (!Update.Take(Size, &Part) || Left > Right || Top > Bottom ||
            Right >= State->Width || Bottom >= State->Height ||
            Width < Right - Left + 1 || Height != Bottom - Top + 1)
        {
            return false;
        }
        if ((Bits != 8 || !State->Display) && Bits != 15 && Bits != 16 && Bits != 24 && Bits != 32)
            return false;
        if (Flags & 1)
        {
            if (!(Flags & 0x400))
            {
                Span Compression;
                if (!Part.Take(8, &Compression) || Little16(Compression.Data + 2) != Part.Count)
                    return false;
            }
            if (Bits == 32)
            {
                if (Width != Right - Left + 1 ||
                    !Planar(State, Part.Data, Part.Count, Left, Top, Width, Height, true))
                {
                    return false;
                }
            }
            else if (!Interleaved(Part, State, Left, Bottom, Width, Height, Right - Left + 1, Bits))
            {
                return false;
            }
            continue;
        }
        if (Flags)
            return false;
        ULONG Bytes = (Bits + 7) / 8;
        ULONG Pitch = (Width * Bytes + 3) & ~3UL;
        if (Pitch * Height != Size)
            return false;

        for (ULONG Row = 0; Row < Height; ++Row)
        {
            const BYTE *Pixel = Part.Data + Row * Pitch;
            ULONG *Line = State->Pixels + (Bottom - Row) * State->Width;
            for (ULONG X = Left; X <= Right; ++X)
            {
                ULONG Color = Bits == 8 ? State->Display->Palette[*Pixel] : Little16(Pixel);
                if (Bytes >= 3)
                    Color |= (ULONG)Pixel[2] << 16;
                Line[X] = Bits == 8 ? Color : Expand(Color, Bits);
                Pixel += Bytes;
            }
        }
    }
    if (Update.Count)
        return false;
    ++State->Generation;
    return true;
}

static bool
PointerUpdate(
    _Inout_ Graphics &Gfx,
    _In_ BYTE Kind,
    _In_ Span Body)
{
    if (Kind == 8)
    {
        if (Body.Count != 4)
            return false;
        Gfx.PointerX = Little16(Body.Data);
        Gfx.PointerY = Little16(Body.Data + 2);
        return true;
    }
    if (Kind == 5 || Kind == 6)
    {
        if (Body.Count)
            return false;
        Gfx.Pointer = Kind == 5 ? -1 : 0;
    }
    else
    {
        Span Part;
        ULONG Depth = 24;
        if (Kind == 11)
        {
            if (!Body.Take(2, &Part))
                return false;
            Depth = Little16(Part.Data);
        }
        if (!Body.Take(2, &Part))
            return false;
        ULONG Slot = Little16(Part.Data);
        if (Slot >= ARRAYSIZE(Gfx.Shapes))
            return false;
        if (Kind == 10)
        {
            if (Body.Count || !Gfx.Shapes[Slot])
                return false;
        }
        else
        {
            if ((Kind != 9 && Kind != 11) || !Body.Take(12, &Part))
                return false;
            ULONG X = Little16(Part.Data);
            ULONG Y = Little16(Part.Data + 2);
            ULONG Width = Little16(Part.Data + 4);
            ULONG Height = Little16(Part.Data + 6);
            ULONG MaskBytes = Little16(Part.Data + 8);
            ULONG ColorBytes = Little16(Part.Data + 10);
            if (Width > 96 || Height > 96 || X >= Width || Y >= Height ||
                (Depth != 1 && Depth != 8 && Depth != 15 && Depth != 16 && Depth != 24 && Depth != 32))
            {
                return false;
            }
            ULONG Pitch = ((Width * (Depth == 15 ? 16 : Depth) + 15) / 16) * 2;
            ULONG MaskPitch = ((Width + 15) / 16) * 2;
            Span Color, Mask;
            if (ColorBytes != Height * Pitch || MaskBytes != Height * MaskPitch ||
                !Body.Take(ColorBytes, &Color) || !Body.Take(MaskBytes, &Mask) || Body.Count > 1)
            {
                return false;
            }
            if (!Gfx.Shapes[Slot])
                Gfx.Shapes[Slot] = (PointerShape *)HeapAlloc(GetProcessHeap(), 0, sizeof(PointerShape));
            PointerShape *Shape = Gfx.Shapes[Slot];
            if (!Shape)
                return false;
            Shape->X = X;
            Shape->Y = Y;
            Shape->Width = Width;
            Shape->Height = Height;
            for (ULONG Row = 0; Row < Height; ++Row)
            {
                ULONG Source = Height - 1 - Row;
                CopyMemory(Shape->Mask + Row * MaskPitch, Mask.Data + Source * MaskPitch, MaskPitch);
                const BYTE *Line = Color.Data + Source * Pitch;
                for (ULONG Column = 0; Column < Width; ++Column)
                {
                    const BYTE *Pixel = Line + Column * ((Depth + 7) / 8);
                    ULONG Value;
                    if (Depth == 1)
                        Value = (Line[Column / 8] & (128 >> (Column & 7))) ? 0xffffff : 0;
                    else if (Depth == 8)
                        Value = Gfx.Palette[*Pixel];
                    else if (Depth == 32)
                        Value = Little32(Pixel);
                    else if (Depth == 24)
                        Value = Little16(Pixel) | (Pixel[2] << 16);
                    else
                        Value = Expand(Little16(Pixel), (USHORT)Depth);
                    Shape->Pixels[Row * Width + Column] = Value;
                }
            }
        }
        Gfx.Pointer = Slot + 1;
    }
    ++Gfx.PointerSerial;
    return true;
}

static bool
ReadUpdate(
    _In_ BYTE Type,
    _In_ Span Body,
    _Inout_ Connection *State)
{
    switch (Type)
    {
        case 2:
        {
            Span Kind;
            if (!Body.Take(2, &Kind))
                return false;
            if (Little16(Kind.Data) == 1)
                return DecodeRectangles(Body, State);
            if (Little16(Kind.Data) == 2 && State->Display)
            {
                if (Body.Count != 774 || Little32(Body.Data + 2) != 256)
                    return false;
                const BYTE *Rgb = Body.Data + 6;
                for (ULONG Index = 0; Index < 256; ++Index, Rgb += 3)
                    State->Display->Palette[Index] = (Rgb[0] << 16) | (Rgb[1] << 8) | Rgb[2];
                return true;
            }
            return Little16(Kind.Data) == 3;
        }

        case 27:
        {
            Span Header;
            if (!State->Display || !Body.Take(4, &Header))
                return false;
            USHORT Message = Little16(Header.Data);
            if (Message == 1)
            {
                if (Body.Count != 4)
                    return false;
                ULONG TypeId = Little32(Body.Data);
                if (TypeId && TypeId != 0x7f00)
                    return false;
                Body.Count = 0;
                return PointerUpdate(*State->Display, TypeId ? 6 : 5, Body);
            }
            BYTE Kind = Message == 3 ? 8 : Message == 6 ? 9 : Message == 7 ? 10 : Message == 8 ? 11 : 0;
            return Kind && PointerUpdate(*State->Display, Kind, Body);
        }

        case 38:
            if (Body.Count < 4)
                return false;
            if (Little32(Body.Data) <= 2)
                State->LoggedOn = true;
            break;

        case 47:
            if (Body.Count < 4)
                return false;
            State->Failure = Little32(Body.Data);
            return !State->Failure;
    }
    return true;
}

static bool
SurfaceUpdates(
    _Inout_ Connection *State,
    _In_ Span Commands)
{
    Graphics &Gfx = *State->Display;
    if (!Commands.Count || !State->Pixels)
        return false;
    while (Commands.Count)
    {
        Span Part;
        if (!Commands.Take(2, &Part))
            return false;
        USHORT Type = Little16(Part.Data);
        if (Type == 4)
        {
            if (!(State->SurfaceCommands & 0x10) || !Commands.Take(6, &Part))
                return false;
            ULONG Action = Little16(Part.Data);
            ULONG FrameId = Little32(Part.Data + 2);
            if (!Action && !Gfx.SurfaceFrame)
            {
                Gfx.SurfaceFrame = true;
                Gfx.SurfaceFrameId = FrameId;
            }
            else if (Action == 1 && Gfx.SurfaceFrame && Gfx.SurfaceFrameId == FrameId)
            {
                Gfx.SurfaceFrame = false;
                ++State->Generation;
            }
            else
            {
                return false;
            }
            continue;
        }
        if ((Type != 1 && Type != 6) || !(State->SurfaceCommands & (1UL << Type)) ||
            !Commands.Take(20, &Part))
        {
            return false;
        }
        ULONG Left = Little16(Part.Data);
        ULONG Top = Little16(Part.Data + 2);
        USHORT Bits = Part.Data[8];
        ULONG Width = Little16(Part.Data + 12);
        ULONG Height = Little16(Part.Data + 14);
        ULONG Length = Little32(Part.Data + 16);
        if (!Width || !Height || Left + Width > State->Width || Top + Height > State->Height ||
            Part.Data[11] || (Bits != 8 && Bits != 15 && Bits != 16 && Bits != 24 && Bits != 32))
        {
            return false;
        }
        Span Pixels;
        if ((Part.Data[9] & 1) && !Commands.Take(24, &Pixels))
            return false;
        ULONG Bytes = (Bits + 7) / 8;
        ULONG Pitch = Width * Bytes;
        if (Pitch * Height != Length)
            Pitch = (Pitch + 3) & ~3UL;
        if (Pitch * Height != Length || !Commands.Take(Length, &Pixels))
            return false;
        for (ULONG Row = 0; Row < Height; ++Row)
        {
            const BYTE *Source = Pixels.Data + (Height - Row - 1) * Pitch;
            ULONG *Line = State->Pixels + (Top + Row) * State->Width + Left;
            for (ULONG X = 0; X < Width; ++X, Source += Bytes)
            {
                if (Bits == 8)
                    Line[X] = Gfx.Palette[*Source];
                else if (Bits >= 24)
                    Line[X] = Little16(Source) | (Source[2] << 16);
                else
                    Line[X] = Expand(Little16(Source), Bits);
            }
        }
        if (!Gfx.SurfaceFrame)
            ++State->Generation;
    }
    return true;
}

static bool
ReadFast(
    _Inout_ Connection *State,
    _In_ Span Frame)
{
    Graphics &Gfx = *State->Display;
    while (Frame.Count)
    {
        Span Header, Body;
        if (!Frame.Take(1, &Header))
            return false;
        BYTE Flags = Header.Data[0];
        BYTE Kind = Flags & 15;
        State->UpdateStage = L"Fast path";
        State->UpdateCode = Kind;
        ULONG Fragment = (Flags >> 4) & 3;
        if (Flags & 0xc0)
        {
            if ((Flags >> 6) != 2 || !Frame.Take(1, &Header) || (Header.Data[0] & 0x20))
                return false;
        }
        if (!Frame.Take(2, &Header) || !Frame.Take(Little16(Header.Data), &Body))
            return false;
        if (Fragment)
        {
            if (!State->MultiFragment || !Body.Count || Body.Count > 1024 * 1024 - Gfx.FastLength)
                return false;
            if (Fragment == 2)
            {
                if (Gfx.FastLength)
                    return false;
                if (!Gfx.FastBuffer)
                    Gfx.FastBuffer = (BYTE *)HeapAlloc(GetProcessHeap(), 0, 1024 * 1024);
                if (!Gfx.FastBuffer)
                    return false;
                Gfx.FastKind = Kind;
            }
            else if (!Gfx.FastLength || Gfx.FastKind != Kind)
            {
                return false;
            }
            CopyMemory(Gfx.FastBuffer + Gfx.FastLength, Body.Data, Body.Count);
            Gfx.FastLength += Body.Count;
            if (Fragment != 1)
                continue;
            Body.Data = Gfx.FastBuffer;
            Body.Count = Gfx.FastLength;
            Gfx.FastLength = 0;
        }
        else if (Gfx.FastLength)
        {
            return false;
        }
        if (Kind == 1 || Kind == 2)
        {
            if (Body.Count < 2 || Little16(Body.Data) != Kind || !ReadUpdate(2, Body, State))
                return false;
        }
        else if (Kind == 3)
        {
            if (Body.Count && Body.Count != 2)
                return false;
        }
        else if (Kind == 0)
        {
            if (Body.Count != 2 || Little16(Body.Data))
                return false;
        }
        else if (Kind == 4)
        {
            if (!SurfaceUpdates(State, Body))
                return false;
        }
        else if (!PointerUpdate(Gfx, Kind, Body))
        {
            return false;
        }
    }
    return true;
}

static bool
ReadShare(
    _In_ Span Message,
    _In_ Step Expected,
    _Inout_ Connection *State)
{
    if (Message.Count < 6 || Little16(Message.Data) != Message.Count)
        return false;
    if (Expected == DemandActive)
        return ParseDemand(Message, State);

    if (Message.Count < 18 || Little16(Message.Data + 2) != 0x17 ||
        Little32(Message.Data + 6) != State->Share || Message.Data[15])
    {
        return false;
    }
    BYTE Type = Message.Data[14];
    const BYTE *Body = Message.Data + 18;
    switch (Expected)
    {
        case Active:
        {
            Span Payload = {Body, Message.Count - 18};
            return ReadUpdate(Type, Payload, State);
        }
        case ServerSync:
            return Type == 31 && Message.Count == 22 && Little16(Body) == 1;
        case ServerCooperate:
            return Type == 20 && Message.Count == 26 && Little16(Body) == 4;
        case GrantedControl:
            return Type == 20 && Message.Count == 26 && Little16(Body) == 2;
        case FontMap:
            return Type == 40 && Message.Count >= 26;
        default:
            return false;
    }
}

bool Connection::SecurityComplete()
{
    if (Next != Security || Awaiting)
        return false;
    Awaiting = Selected == HybridEx;
    Next = Awaiting ? Authorization : ConnectInitial;
    return true;
}

bool
Connection::Read(
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    Step Expected = Next;
    DataType = 0;
    UpdateStage = NULL;
    SurfaceError = NULL;
    CacheError = NULL;
    WriteStatus = S_OK;
    if (Display)
        Display->WaveletError = NULL;
    UpdateCode = 0;
    Next = Failed;
    if (!Awaiting)
        return false;
    Awaiting = false;
    if (Expected == Authorization)
    {
        if (Size != 4)
            return false;
        Failure = Little32(Data);
        if (Failure)
            return false;
        Next = ConnectInitial;
        return true;
    }

    if (Expected == Active && Display && Size >= 5 && !Data[0])
    {
        ULONG Offset = Data[1] & 128 ? 3 : 2;
        Span Frame = {Data + Offset, Size - Offset};
        if (FrameSize(Data, Size) != Size || !ReadFast(this, Frame))
            return false;
        Next = Active;
        Awaiting = true;
        return true;
    }
    if (Size < 7 || FrameSize(Data, Size) != Size)
        return false;
    if (Expected == Request)
    {
        if (Size != 19 || Data[4] != 14 || Data[5] != 0xd0 ||
            Big16(Data + 6) || Data[10] || Little16(Data + 13) != 8)
        {
            return false;
        }
        ULONG Value = Little32(Data + 15);
        if (Data[11] == 3)
        {
            Failure = Value;
            return false;
        }
        if (Data[11] != 2 || (Value != Tls && Value != Hybrid && Value != HybridEx))
            return false;
        Selected = Value;
        Next = Security;
        return true;
    }

    if (Data[4] != 2 || Big16(Data + 5) != 0xf080)
        return false;
    Data += 7;
    Size -= 7;
    switch (Expected)
    {
        case ConnectInitial:
            if (!ParseResponse(Data, Size, this))
                return false;
            Next = ErectDomain;
            break;

        case AttachUser:
            if (Size != 4 || Big16(Data) != 0x2e00)
                return false;
            User = Big16(Data + 2);
            if (User > 64534 || User + 1001 == Global || User + 1001 == Dynamic)
                return false;
            Next = JoinUser;
            break;

        case JoinUser:
        case JoinGlobal:
        case JoinDynamic:
        {
            USHORT Channel = Expected == JoinUser ? (USHORT)(User + 1001) :
                             Expected == JoinGlobal ? Global : Dynamic;
            if (Size != 8 || Big16(Data) != 0x3e00 || Big16(Data + 2) != User ||
                Big16(Data + 4) != Channel || Big16(Data + 6) != Channel)
            {
                return false;
            }
            Next = Expected == JoinUser ? JoinGlobal :
                   Expected == JoinGlobal && Dynamic ? JoinDynamic : ClientInfo;
            break;
        }

        case DemandActive:
        case ServerSync:
        case ServerCooperate:
        case GrantedControl:
        case FontMap:
        case Active:
        case License:
        {
            if (Size < 7 || Data[0] != 0x68 || (Data[5] & 0x3f) != 0x30)
                return false;
            Span Message = {Data + 6, Size - 6};
            if (!Message.Length())
                return false;
            if (Big16(Data + 3) != Global)
            {
                if (Expected != Active || !Dynamic || Big16(Data + 3) != Dynamic ||
                    !Display || !DynamicMessage(this, Message))
                {
                    return false;
                }
                Next = Active;
                Awaiting = true;
                return true;
            }
            if (Message.Count >= 18 && Little16(Message.Data + 2) == 0x17)
            {
                DataType = Message.Data[14];
                if (DataType == 47 || DataType == 54)
                {
                    if (Message.Count != 22 || Little16(Message.Data) != 22 ||
                        Little16(Message.Data + 4) || Message.Data[15])
                    {
                        return false;
                    }
                    if (DataType == 47)
                    {
                        ErrorInfo = Little32(Message.Data + 18);
                        if (ErrorInfo)
                            return false;
                    }
                    Next = Expected;
                    Awaiting = true;
                    return true;
                }
            }
            if (Expected != License)
            {
                if (!ReadShare(Message, Expected, this))
                    return false;
                Next = Expected == Active ? Active : (Step)(Expected + 1);
                Awaiting = Next != ConfirmActive;
                return true;
            }
            if (Message.Count < 8 || !(Little16(Message.Data) & 0x80) ||
                Little16(Message.Data + 6) != Message.Count - 4)
            {
                return false;
            }
            const BYTE *Body = Message.Data + 4;
            BYTE Version = Body[1] & 15;
            if (Version != 2 && Version != 3)
                return false;

            if (Body[0] == 0xff)
            {
                if (Message.Count < 20 || Little16(Body + 14) != Message.Count - 20)
                    return false;
                Failure = Little32(Body + 4);
                ULONG Transition = Little32(Body + 8);
                if (Failure == 7 && Transition == 2)
                {
                    Failure = 0;
                    Next = DemandActive;
                    Awaiting = true;
                    break;
                }
                if (Transition != 3 && Transition != 4)
                    return false;
            }
            LicenseData = Body;
            LicenseSize = Message.Count - 4;
            Next = License;
            Awaiting = true;
            break;
        }

        default:
            return false;
    }
    return true;
}
}
