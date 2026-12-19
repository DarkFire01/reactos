struct WaveletReference
{
    SHORT Values[3][4096];
    bool Reduced;
    bool Valid;
};

struct WaveletTile
{
    WaveletReference *Reference;
    CHAR Signs[3][4096];
    BYTE Shifts[3][10];
    bool Reduced;
    bool Valid;
};

struct WaveletContext
{
    WaveletContext *Next;
    ULONG Id;
    ULONG Count;
    WaveletTile **Tiles;
};

static void
RemoveContext(
    _Inout_ Graphics &Gfx,
    _Inout_ WaveletContext **Link)
{
    WaveletContext *Context = *Link;
    *Link = Context->Next;
    for (ULONG Index = 0; Index < Context->Count; ++Index)
    {
        if (Context->Tiles[Index])
        {
            HeapFree(GetProcessHeap(), 0, Context->Tiles[Index]);
            Gfx.WaveletBytes -= sizeof(WaveletTile);
        }
    }
    Gfx.WaveletBytes -= sizeof(*Context) + Context->Count * sizeof(*Context->Tiles);
    HeapFree(GetProcessHeap(), 0, Context);
}

static ULONG
SurfaceTileCount(
    _In_ const GraphicsSurface &Surface)
{
    return ((Surface.Width + 63) / 64) * ((Surface.Height + 63) / 64);
}

static void
ReleaseContexts(
    _Inout_ Graphics &Gfx,
    _Inout_ GraphicsSurface &Surface)
{
    while (Surface.Contexts)
        RemoveContext(Gfx, &Surface.Contexts);
    if (!Surface.References)
        return;
    ULONG Count = SurfaceTileCount(Surface);
    for (ULONG Index = 0; Index < Count; ++Index)
    {
        if (Surface.References[Index])
        {
            HeapFree(GetProcessHeap(), 0, Surface.References[Index]);
            Gfx.WaveletBytes -= sizeof(WaveletReference);
        }
    }
    Gfx.WaveletBytes -= Count * sizeof(*Surface.References);
    HeapFree(GetProcessHeap(), 0, Surface.References);
    Surface.References = NULL;
}

static void *
WaveletAlloc(
    _Inout_ Graphics &Gfx,
    _In_ ULONG Bytes)
{
    if (Bytes > 256UL * 1024 * 1024 - Gfx.WaveletBytes)
        return NULL;
    void *Buffer = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Bytes);
    if (Buffer)
        Gfx.WaveletBytes += Bytes;
    return Buffer;
}

static bool
RiceValue(
    _Inout_ BitReader &Bits,
    _Inout_ ULONG &Scale,
    _Out_ ULONG &Value)
{
    ULONG Ones = 0;
    ULONG Bit;
    do
    {
        if (!Bits.Read(1, Bit) || Ones > 65535)
            return false;
        Ones += Bit;
    } while (Bit);

    ULONG Width = Scale / 8;
    if (!Bits.Read(Width, Value))
        return false;
    Value |= Ones << Width;
    if (!Ones)
        Scale = Scale > 2 ? Scale - 2 : 0;
    else if (Ones > 1)
        Scale = min(80UL, Scale + Ones);
    return true;
}

static bool
DecodeRlgr(
    _In_ Span Stream,
    _Out_writes_(4096) SHORT *Values,
    _In_ bool Paired)
{
    BitReader Bits(Stream);
    ULONG RunScale = 8;
    ULONG RiceScale = 8;
    ULONG At = 0;
    while (At < 4096)
    {
        ULONG Code;
        if (RunScale >= 8)
        {
            ULONG Bit;
            for (;;)
            {
                if (!Bits.Read(1, Bit))
                    return false;
                if (Bit)
                    break;
                ULONG Zeros = 1UL << (RunScale / 8);
                if (Zeros > 4096 - At)
                    return false;
                ZeroMemory(Values + At, Zeros * sizeof(*Values));
                At += Zeros;
                if (At == 4096)
                    return true;
                RunScale = min(80UL, RunScale + 4);
            }

            ULONG Zeros;
            if (!Bits.Read(RunScale / 8, Zeros) || Zeros > 4096 - At)
                return false;
            ZeroMemory(Values + At, Zeros * sizeof(*Values));
            At += Zeros;
            if (At == 4096)
                return true;
            if (!Bits.Read(1, Bit) || !RiceValue(Bits, RiceScale, Code) || Code > 32767)
                return false;
            LONG Value = (LONG)Code + 1;
            Values[At++] = (SHORT)(Bit ? -Value : Value);
            RunScale -= 6;
        }
        else
        {
            if (!RiceValue(Bits, RiceScale, Code))
                return false;
            ULONG First = Code;
            if (Paired)
            {
                ULONG Width = 0;
                for (ULONG Temp = Code; Temp; Temp >>= 1)
                    ++Width;
                if (Code > 131070 || !Bits.Read(Width, First) || First > Code)
                    return false;
            }
            ULONG Second = Code - First;
            if (First > 65535 || Second > 65535)
                return false;
            Values[At++] = (SHORT)((First >> 1) ^ (0UL - (First & 1)));
            if (Paired && At < 4096)
                Values[At++] = (SHORT)((Second >> 1) ^ (0UL - (Second & 1)));
            ULONG Change = Paired ? 6 : 3;
            if (!Code)
                RunScale += Change;
            else if (!Paired || (First && Second))
                RunScale = RunScale > Change ? RunScale - Change : 0;
        }
    }
    return true;
}

struct UpgradeRuns
{
    ULONG Scale;
    ULONG Zeros;
    bool Pending;

    bool
    Next(
        _Inout_ BitReader &Bits,
        _In_ ULONG Width,
        _Out_ LONG &Value)
    {
        ULONG Bit;
        if (!Zeros && !Pending)
        {
            if (!Bits.Read(1, Bit))
                return false;
            if (Bit)
            {
                if (!Bits.Read(Scale / 8, Zeros))
                    return false;
                Scale = Scale > 6 ? Scale - 6 : 0;
                Pending = true;
            }
            else
            {
                Zeros = 1UL << (Scale / 8);
                Scale = min(80UL, Scale + 4);
            }
        }
        if (Zeros)
        {
            Zeros -= 1;
            Value = 0;
            return true;
        }
        Pending = false;
        ULONG Negative;
        if (!Bits.Read(1, Negative))
            return false;
        Value = 1;
        while (Value < (1L << Width) - 1)
        {
            if (!Bits.Read(1, Bit))
                return false;
            if (Bit)
                break;
            ++Value;
        }
        if (Negative)
            Value = -Value;
        return true;
    }
};

static ULONG
QuantValue(
    _In_reads_(5) const BYTE *Table,
    _In_ ULONG Index)
{
    return (Table[Index / 2] >> (4 * (Index & 1))) & 15;
}

struct WaveletPlane
{
    Span Encoded;
    Span Raw;
    const BYTE *Quant;
    const BYTE *Quality;
    bool Upgrade;
    bool Difference;
    bool Reduced;
    bool Classic;
    bool Paired;
};

static bool
DecodePlane(
    _Inout_ WaveletTile &Tile,
    _In_ ULONG Channel,
    _In_ const WaveletPlane &Plane,
    _Out_writes_(4096) SHORT *Work)
{
    static const USHORT Counts[2][10] =
    {
        {1024, 1024, 1024, 256, 256, 256, 64, 64, 64, 64},
        {1023, 1023, 961, 272, 272, 256, 72, 72, 64, 81}
    };
    static const BYTE Order[2][10] =
    {
        {7, 8, 9, 4, 5, 6, 1, 2, 3, 0},
        {8, 7, 9, 5, 4, 6, 2, 1, 3, 0}
    };
    if (!Plane.Upgrade && !DecodeRlgr(Plane.Encoded, Work, Plane.Paired))
        return false;
    BitReader Bits(Plane.Encoded);
    BitReader Raw(Plane.Raw);
    UpgradeRuns Runs = {8, 0, false};
    ULONG At = 0;
    LONG Low = 0;
    for (ULONG Band = 0; Band < 10; ++Band)
    {
        ULONG Index = Order[Plane.Classic][Band];
        ULONG Quant = QuantValue(Plane.Quant, Index);
        ULONG Extra = Plane.Quality ? QuantValue(Plane.Quality, Index) : 0;
        if (!Quant || Quant + Extra > 31)
            return false;
        ULONG Shift = Quant + Extra - 1;
        ULONG Previous = Tile.Shifts[Channel][Band];
        if (Plane.Upgrade && (Previous < Shift || Previous - Shift > 15))
            return false;
        Tile.Shifts[Channel][Band] = (BYTE)Shift;
        ULONG End = At + Counts[Plane.Reduced][Band];
        for (; At < End; ++At)
        {
            CHAR &Sign = Tile.Signs[Channel][At];
            SHORT &Coefficient = Tile.Reference->Values[Channel][At];
            LONG Value;
            if (!Plane.Upgrade)
            {
                Value = Work[At];
                if (Band == 9)
                {
                    Low += Value;
                    Value = Low;
                }
                Sign = (CHAR)((Value > 0) - (Value < 0));
            }
            else if (Shift == Previous)
            {
                continue;
            }
            else if (Band == 9 || Sign)
            {
                ULONG Magnitude;
                if (!Raw.Read(Previous - Shift, Magnitude))
                    return false;
                Value = (LONG)Magnitude;
                if (Band != 9 && Sign < 0)
                    Value = -Value;
            }
            else
            {
                if (!Runs.Next(Bits, Previous - Shift, Value))
                    return false;
                Sign = (CHAR)((Value > 0) - (Value < 0));
            }
            ULONG Base = Plane.Upgrade || Plane.Difference ? (USHORT)Coefficient : 0;
            Coefficient = (SHORT)(Base + ((ULONG)Value << Shift));
        }
    }
    CopyMemory(Work, Tile.Reference->Values[Channel], 4096 * sizeof(*Work));
    return true;
}

static void
SynthesizeLine(
    _In_ const SHORT *Low,
    _In_ const SHORT *High,
    _In_ ULONG LowCount,
    _In_ ULONG HighCount,
    _In_ ULONG Step,
    _Out_ SHORT *Output)
{
    SHORT Even[33];
    for (ULONG Index = 0; Index < LowCount; ++Index)
    {
        LONG Left = High[(Index ? min(Index - 1, HighCount - 1) : 0) * Step];
        LONG Right = Index < HighCount ? High[Index * Step] : Left;
        if (LowCount == HighCount + 2 && Index >= HighCount)
        {
            Right = 0;
            if (Index > HighCount)
                Left = 0;
        }
        Even[Index] = (SHORT)(Low[Index * Step] - ((Left + Right) >> 1));
    }
    ULONG Length = LowCount + HighCount;
    for (ULONG Index = 0; Index < Length; ++Index)
    {
        ULONG Pair = Index / 2;
        LONG Value = Even[Pair];
        if (Index & 1)
        {
            Value = (Value + Even[min(Pair + 1, LowCount - 1)]) >> 1;
            if (Pair < HighCount)
                Value += 2 * High[Pair * Step];
        }
        Output[Index * Step] = (SHORT)Value;
    }
}

static void
InverseWavelet(
    _Inout_updates_(4096) SHORT *Plane,
    _Out_writes_(4096) SHORT *Temp,
    _In_ bool Reduced)
{
    for (ULONG Size = 16; Size <= 64; Size *= 2)
    {
        ULONG Low = Size / 2 + (Reduced ? 1 : 0);
        ULONG Width = Size + (Reduced && Size < 64 ? 1 : 0);
        ULONG High = Width - Low;
        SHORT *HL = Plane + 4096 - Width * Width;
        SHORT *LH = HL + High * Low;
        SHORT *HH = LH + High * Low;
        SHORT *LL = HH + High * High;
        for (ULONG Row = 0; Row < Low; ++Row)
            SynthesizeLine(LL + Row * Low, HL + Row * High, Low, High, 1, Temp + Row * Width);
        for (ULONG Row = 0; Row < High; ++Row)
            SynthesizeLine(LH + Row * Low, HH + Row * High, Low, High, 1, Temp + (Low + Row) * Width);
        for (ULONG X = 0; X < Width; ++X)
            SynthesizeLine(Temp + X, Temp + Low * Width + X, Low, High, Width, HL + X);
    }
}

struct WaveletWork
{
    SHORT Planes[3][4096];
    SHORT Temp[4096];
};

static void
DrawWavelet(
    _In_ const PixelBlock &Surface,
    _In_ const WaveletWork &Work,
    _In_ Span Rects,
    _In_ ULONG X,
    _In_ ULONG Y)
{
    Span Rect;
    while (Rects.Take(8, &Rect))
    {
        ULONG Left = Little16(Rect.Data);
        ULONG Top = Little16(Rect.Data + 2);
        ULONG Right = min(Left + Little16(Rect.Data + 4), min(X + 64, Surface.Width));
        ULONG Bottom = min(Top + Little16(Rect.Data + 6), min(Y + 64, Surface.Height));
        for (ULONG Row = max(Top, Y); Row < Bottom; ++Row)
        {
            for (ULONG Column = max(Left, X); Column < Right; ++Column)
            {
                ULONG At = (Row - Y) * 64 + Column - X;
                LONG Luma = (Work.Planes[0][At] + 4096 + 16) * 16384;
                LONG Cb = Work.Planes[1][At];
                LONG Cr = Work.Planes[2][At];
                ULONG Red = ClampNsColor((Luma + 22970 * Cr) >> 19);
                ULONG Green = ClampNsColor((Luma - 5638 * Cb - 11700 * Cr) >> 19);
                ULONG Blue = ClampNsColor((Luma + 29032 * Cb) >> 19);
                Surface.Pixels[Row * Surface.Stride + Column] = (Red << 16) | (Green << 8) | Blue;
            }
        }
    }
}

static bool
WaveletBlock(
    _Inout_ Span &Stream,
    _Out_ USHORT &Type,
    _Out_ Span &Body)
{
    Span Header;
    if (!Stream.Take(6, &Header))
        return false;
    Type = Little16(Header.Data);
    ULONG Length = Little32(Header.Data + 2);
    return Length >= 6 && Stream.Take(Length - 6, &Body);
}

struct WaveletRegion
{
    Span Rects;
    Span Tables;
    Span Levels;
    bool Reduced;
};

static PCWSTR
ProgressiveTile(
    _Inout_ Graphics &Gfx,
    _Inout_ GraphicsSurface &Surface,
    _Inout_ WaveletContext &Context,
    _Inout_ WaveletWork &Work,
    _In_ const WaveletRegion &Region,
    _In_ Span Data)
{
    USHORT Type = Gfx.WaveletBlock;
    if (Type < 0xccc5 || Type > 0xccc7)
        return L"unknown tile type";
    bool Upgrade = Type == 0xccc7;
    Span Header;
    if (!Data.Take(Upgrade ? 20 : Type == 0xccc5 ? 16 : 17, &Header))
        return L"tile header";
    const BYTE *Fields = Header.Data;
    ULONG X = Little16(Fields + 3);
    ULONG Y = Little16(Fields + 5);
    if (X * 64 >= Surface.Width || Y * 64 >= Surface.Height)
        return L"tile coordinates";
    ULONG Quality = Type == 0xccc5 ? 255 : Fields[Upgrade ? 7 : 8];
    if (Quality != 255 && Quality >= Region.Levels.Count / 16)
        return L"quality index";
    bool Difference = !Upgrade && (Fields[7] & 1);
    ULONG Index = Y * ((Surface.Width + 63) / 64) + X;
    WaveletTile *&Tile = Context.Tiles[Index];
    WaveletReference *&Reference = Surface.References[Index];
    if (Upgrade && (!Tile || !Tile->Valid || Tile->Reduced != Region.Reduced))
        return L"missing refinement state";
    if (Upgrade || Difference)
    {
        if (!Reference || !Reference->Valid)
            return L"missing surface coefficients";
        if (Reference->Reduced != Region.Reduced)
            return L"reference transform mismatch";
    }
    if (!Reference)
        Reference = static_cast<WaveletReference *>(WaveletAlloc(Gfx, sizeof(*Reference)));
    if (!Tile)
        Tile = static_cast<WaveletTile *>(WaveletAlloc(Gfx, sizeof(*Tile)));
    if (!Tile || !Reference)
        return L"tile memory limit";
    Tile->Reference = Reference;

    const BYTE *Lengths = Fields + (Type == 0xccc6 ? 9 : 8);
    for (ULONG Channel = 0; Channel < 3; ++Channel)
    {
        WaveletPlane Plane = {};
        if (Fields[Channel] >= Region.Tables.Count / 5)
            return L"quantization index";
        Plane.Quant = Region.Tables.Data + Fields[Channel] * 5;
        if (Quality != 255)
            Plane.Quality = Region.Levels.Data + Quality * 16 + 1 + Channel * 5;
        Plane.Difference = Difference;
        Plane.Reduced = Region.Reduced;
        Plane.Upgrade = Upgrade;
        if (!Data.Take(Little16(Lengths), &Plane.Encoded) ||
            (Upgrade && !Data.Take(Little16(Lengths + 2), &Plane.Raw)))
        {
            return L"component size";
        }
        Lengths += Upgrade ? 4 : 2;
        if (!DecodePlane(*Tile, Channel, Plane, Work.Planes[Channel]))
            return Upgrade ? L"progressive refinement" : L"RLGR coefficients";
        InverseWavelet(Work.Planes[Channel], Work.Temp, Region.Reduced);
    }
    if (Data.Count != (Upgrade ? 0 : Little16(Lengths)))
        return L"tile trailer";
    Tile->Reduced = Region.Reduced;
    Tile->Valid = true;
    Reference->Reduced = Region.Reduced;
    Reference->Valid = true;
    PixelBlock Dest = {Surface.Pixels, Surface.Width, Surface.Width, Surface.Height};
    DrawWavelet(Dest, Work, Region.Rects, X * 64, Y * 64);
    Surface.Dirty = true;
    return NULL;
}

static PCWSTR
ProgressiveRegion(
    _Inout_ Graphics &Gfx,
    _Inout_ GraphicsSurface &Surface,
    _Inout_ WaveletContext &Context,
    _In_ Span Data)
{
    WaveletRegion Region;
    Span Header;
    if (!Data.Take(12, &Header))
        return L"region header";
    const BYTE *Fields = Header.Data;
    if (Fields[0] != 64 || !Little16(Fields + 1) || Fields[3] > 7 ||
        !Data.Take(Little16(Fields + 1) * 8, &Region.Rects) ||
        !Data.Take(Fields[3] * 5, &Region.Tables) ||
        !Data.Take(Fields[4] * 16, &Region.Levels) ||
        Data.Count != Little32(Fields + 8))
    {
        return L"region layout";
    }
    Region.Reduced = (Fields[5] & 1) != 0;
    ULONG Count = Little16(Fields + 6);
    WaveletWork *Work = static_cast<WaveletWork *>(HeapAlloc(GetProcessHeap(), 0, sizeof(*Work)));
    if (!Work)
        return L"wavelet workspace";
    PCWSTR Error = NULL;
    for (ULONG Index = 0; Index < Count; ++Index)
    {
        Span Tile;
        if (!WaveletBlock(Data, Gfx.WaveletBlock, Tile))
        {
            Error = L"tile length";
            break;
        }
        Error = ProgressiveTile(Gfx, Surface, Context, *Work, Region, Tile);
        if (Error)
            break;
    }
    HeapFree(GetProcessHeap(), 0, Work);
    return !Error && Data.Count ? L"region trailer" : Error;
}

static PCWSTR
WaveletCommand(
    _Inout_ Connection *State,
    _In_ USHORT Command,
    _In_ Span Body)
{
    Graphics &Gfx = *State->Display;
    Gfx.WaveletBlock = 0;
    Gfx.WaveletId = 0;
    Span Header;
    if (!Body.Take(Command == 3 ? 6 : 13, &Header))
        return L"command header";
    const BYTE *Fields = Header.Data;
    Gfx.WaveletId = Little32(Fields + (Command == 3 ? 2 : 4));
    GraphicsSurface *Surface = FindSurface(Gfx, Little16(Fields));
    if (!Surface)
        return L"unknown surface";
    WaveletContext **Link = &Surface->Contexts;
    while (*Link && (*Link)->Id != Gfx.WaveletId)
        Link = &(*Link)->Next;
    if (Command == 3)
    {
        if (Body.Count)
            return L"context delete length";
        if (*Link)
            RemoveContext(Gfx, Link);
        return NULL;
    }
    if (Little16(Fields + 2) != 9 || (Fields[8] & 0xfe) != 0x20 ||
        Little32(Fields + 9) != Body.Count || !Body.Count)
    {
        return L"progressive bitmap header";
    }
    if (!*Link)
    {
        ULONG Count = SurfaceTileCount(*Surface);
        if (!Surface->References)
        {
            ULONG Bytes = Count * sizeof(*Surface->References);
            Surface->References = static_cast<WaveletReference **>(WaveletAlloc(Gfx, Bytes));
            if (!Surface->References)
                return L"surface reference memory limit";
        }
        ULONG Size = sizeof(WaveletContext) + Count * sizeof(WaveletTile *);
        *Link = static_cast<WaveletContext *>(WaveletAlloc(Gfx, Size));
        if (!*Link)
            return L"context memory limit";
        (*Link)->Count = Count;
        (*Link)->Id = Gfx.WaveletId;
        (*Link)->Tiles = reinterpret_cast<WaveletTile **>(*Link + 1);
    }

    while (Body.Count)
    {
        Span Block;
        if (!WaveletBlock(Body, Gfx.WaveletBlock, Block))
            return L"block length";
        switch (Gfx.WaveletBlock)
        {
            case 0xccc0:
            case 0xccc1:
                if (Block.Count != 6)
                    return L"sync or frame header";
                break;
            case 0xccc2:
                if (Block.Count)
                    return L"frame end";
                break;
            case 0xccc3:
                if (Block.Count != 4 || Little16(Block.Data + 1) != 64)
                    return L"context header";
                break;
            case 0xccc4:
            {
                PCWSTR Error = ProgressiveRegion(Gfx, *Surface, **Link, Block);
                if (Error)
                    return Error;
                break;
            }
            default:
                return L"unknown progressive block";
        }
    }
    if (PresentSurface(State, *Surface))
        ++State->Generation;
    return NULL;
}

static bool
ClassicTiles(
    _In_ const PixelBlock &Dest,
    _In_ Span Rects,
    _In_ Span Block,
    _Inout_ WaveletTile &Tile,
    _Inout_ WaveletWork &Work)
{
    Span Header, Tables;
    if (!Block.Take(16, &Header) || Little16(Header.Data + 2) != 0xcac2 ||
        Header.Data[9] != 64 || !Block.Take(Header.Data[8] * 5, &Tables) ||
        Little32(Header.Data + 12) != Block.Count)
    {
        return false;
    }
    ULONG Entropy = (Little16(Header.Data + 6) >> 10) & 15;
    if (Entropy != 1 && Entropy != 4)
        return false;
    ULONG Count = Little16(Header.Data + 10);
    for (ULONG Index = 0; Index < Count; ++Index)
    {
        USHORT Type;
        Span Data, Fields;
        if (!WaveletBlock(Block, Type, Data) || Type != 0xcac3 || !Data.Take(13, &Fields))
            return false;
        ULONG X = Little16(Fields.Data + 3) * 64;
        ULONG Y = Little16(Fields.Data + 5) * 64;
        if (X >= Dest.Width || Y >= Dest.Height)
            return false;
        for (ULONG Channel = 0; Channel < 3; ++Channel)
        {
            WaveletPlane Plane = {};
            if (Fields.Data[Channel] >= Tables.Count / 5 ||
                !Data.Take(Little16(Fields.Data + 7 + 2 * Channel), &Plane.Encoded))
            {
                return false;
            }
            Plane.Classic = true;
            Plane.Paired = Entropy == 4;
            Plane.Quant = Tables.Data + 5 * Fields.Data[Channel];
            if (!DecodePlane(Tile, Channel, Plane, Work.Planes[Channel]))
                return false;
            InverseWavelet(Work.Planes[Channel], Work.Temp, false);
        }
        if (Data.Count)
            return false;
        DrawWavelet(Dest, Work, Rects, X, Y);
    }
    return !Block.Count;
}

static bool
ClassicBitmap(
    _In_ const PixelBlock &Dest,
    _In_ Span Data)
{
    Span Rects = {};
    bool Decoded = false;
    while (Data.Count)
    {
        USHORT Type;
        Span Block, Header;
        if (!WaveletBlock(Data, Type, Block))
            return false;
        switch (Type)
        {
            case 0xccc0:
                if (Block.Count != 6 || Little32(Block.Data) != 0xcaccacca)
                    return false;
                break;
            case 0xccc1:
                if (Block.Count != 4 || Block.Data[0] != 1)
                    return false;
                break;
            case 0xccc2:
                if (!Block.Count || Block.Count != 1 + 5UL * Block.Data[0])
                    return false;
                break;
            case 0xccc3:
                if (Block.Count != 7 || Little16(Block.Data + 3) != 64)
                    return false;
                break;
            case 0xccc4:
                if (Block.Count != 8)
                    return false;
                Rects.Count = 0;
                break;
            case 0xccc5:
                if (Block.Count != 2)
                    return false;
                break;
            case 0xccc6:
                if (!Block.Take(5, &Header) ||
                    !Block.Take(8 * Little16(Header.Data + 3), &Rects) ||
                    Block.Count != 4 || Little16(Block.Data) != 0xcac1)
                {
                    return false;
                }
                break;
            case 0xccc7:
            {
                if (!Rects.Count)
                    return false;
                struct Workspace
                {
                    WaveletReference Reference;
                    WaveletTile Tile;
                    WaveletWork Work;
                };
                Workspace *Buffer = static_cast<Workspace *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                                                      sizeof(*Buffer)));
                if (!Buffer)
                    return false;
                Buffer->Tile.Reference = &Buffer->Reference;
                Decoded = ClassicTiles(Dest, Rects, Block, Buffer->Tile, Buffer->Work);
                HeapFree(GetProcessHeap(), 0, Buffer);
                if (!Decoded)
                    return false;
                break;
            }
            default:
                return false;
        }
    }
    return Decoded;
}
