struct PixelBlock
{
    ULONG *Pixels;
    ULONG Stride;
    ULONG Width;
    ULONG Height;

    ULONG &
    At(
        _In_ ULONG Index) const
    {
        return Pixels[(Index / Width) * Stride + Index % Width];
    }
};

static ULONG
ReadBgr(
    _In_reads_(3) const BYTE *Data)
{
    return Little16(Data) | ((ULONG)Data[2] << 16);
}

static bool
ReadRun(
    _Inout_ Span &Stream,
    _Out_ ULONG *Count)
{
    Span Part;
    if (!Stream.Take(1, &Part))
        return false;
    *Count = Part.Data[0];
    if (*Count != 255)
        return true;
    if (!Stream.Take(2, &Part))
        return false;
    *Count = Little16(Part.Data);
    if (*Count != 65535)
        return true;
    if (!Stream.Take(4, &Part))
        return false;
    *Count = Little32(Part.Data);
    return true;
}

static bool
AlphaBitmap(
    _In_ const PixelBlock &Block,
    _In_ Span Stream)
{
    Span Part;
    if (!Stream.Take(4, &Part) || Little16(Part.Data) != 0x414c)
        return false;
    bool Compressed = Little16(Part.Data + 2) != 0;
    ULONG Area = Block.Width * Block.Height;
    ULONG At = 0;
    while (Stream.Count)
    {
        ULONG Count = 1;
        if (!Stream.Take(1, &Part) || (Compressed && !ReadRun(Stream, &Count)) ||
            !Count || Count > Area - At)
        {
            return false;
        }
        ULONG Alpha = (ULONG)Part.Data[0] << 24;
        for (ULONG Index = 0; Index < Count; ++Index)
        {
            ULONG &Pixel = Block.At(At++);
            Pixel = (Pixel & 0xffffff) | Alpha;
        }
    }
    return At == Area;
}

struct ClearBar
{
    ULONG Pixels[52];
    ULONG Count;
    bool Valid;
};

struct ClearBands
{
    ClearBar Full[32768];
    ClearBar Short[16384];
    ULONG NextFull;
    ULONG NextShort;
};

struct ClearCache
{
    ClearBands *Bands;
    ULONG *Glyphs[4000];
    USHORT Sizes[4000];
    BYTE Sequence;
};

static void
FreeClearCache(
    _Inout_ Graphics &Gfx)
{
    ClearCache *Cache = Gfx.Clear;
    if (!Cache)
        return;
    for (ULONG Index = 0; Index < ARRAYSIZE(Cache->Glyphs); ++Index)
    {
        if (Cache->Glyphs[Index])
            HeapFree(GetProcessHeap(), 0, Cache->Glyphs[Index]);
    }
    if (Cache->Bands)
        HeapFree(GetProcessHeap(), 0, Cache->Bands);
    HeapFree(GetProcessHeap(), 0, Cache);
    Gfx.Clear = NULL;
}

static bool
DecodeBands(
    _Inout_ ClearBands &Cache,
    _In_ const PixelBlock &Block,
    _In_ Span Stream)
{
    Span Part;
    while (Stream.Count)
    {
        if (!Stream.Take(11, &Part))
            return false;
        ULONG Left = Little16(Part.Data);
        ULONG Right = Little16(Part.Data + 2);
        ULONG Top = Little16(Part.Data + 4);
        ULONG Bottom = Little16(Part.Data + 6);
        ULONG Background = ReadBgr(Part.Data + 8);
        if (Left > Right || Right >= Block.Width || Top > Bottom ||
            Bottom >= Block.Height || Bottom - Top >= 52)
        {
            return false;
        }

        ULONG Height = Bottom - Top + 1;
        for (ULONG X = Left; X <= Right; ++X)
        {
            if (!Stream.Take(2, &Part))
                return false;
            USHORT Code = Little16(Part.Data);
            ClearBar *Bar;
            if (Code & 0x8000)
            {
                Bar = &Cache.Full[Code & 0x7fff];
                if (!Bar->Valid || Bar->Count != Height)
                    return false;
            }
            else
            {
                ClearBar *Short;
                ULONG Start;
                if (Code & 0x4000)
                {
                    if (!Stream.Take(1, &Part))
                        return false;
                    Start = Part.Data[0];
                    Short = &Cache.Short[Code & 0x3fff];
                    if (!Short->Valid || Start + Short->Count > Height)
                        return false;
                }
                else
                {
                    Start = Code & 255;
                    ULONG End = Code >> 8;
                    if (Start > End || End > Height || !Stream.Take((End - Start) * 3, &Part))
                        return false;
                    Short = &Cache.Short[Cache.NextShort];
                    Cache.NextShort = (Cache.NextShort + 1) % ARRAYSIZE(Cache.Short);
                    Short->Count = End - Start;
                    Short->Valid = true;
                    for (ULONG Y = 0; Y < Short->Count; ++Y)
                        Short->Pixels[Y] = ReadBgr(Part.Data + Y * 3);
                }
                Bar = &Cache.Full[Cache.NextFull];
                Cache.NextFull = (Cache.NextFull + 1) % ARRAYSIZE(Cache.Full);
                Bar->Count = Height;
                Bar->Valid = true;
                for (ULONG Y = 0; Y < Height; ++Y)
                    Bar->Pixels[Y] = Y - Start < Short->Count ? Short->Pixels[Y - Start] : Background;
            }
            for (ULONG Y = 0; Y < Height; ++Y)
                Block.Pixels[(Top + Y) * Block.Stride + X] = Bar->Pixels[Y];
        }
    }
    return true;
}

static bool
DecodePaletteRuns(
    _In_ const PixelBlock &Block,
    _In_ Span Stream)
{
    Span Palette, Part;
    if (!Stream.Take(1, &Part))
        return false;
    ULONG Colors = Part.Data[0];
    if (!Colors || Colors > 127 || !Stream.Take(Colors * 3, &Palette))
        return false;
    ULONG Bits = 0;
    while ((1UL << Bits) < Colors)
        ++Bits;
    ULONG Area = Block.Width * Block.Height;
    ULONG At = 0;
    while (Stream.Count)
    {
        ULONG Run;
        if (!Stream.Take(1, &Part) || !ReadRun(Stream, &Run))
            return false;
        ULONG Stop = Part.Data[0] & ((1UL << Bits) - 1);
        ULONG Depth = Part.Data[0] >> Bits;
        if (Stop >= Colors || Depth > Stop || Run > Area - At || Depth >= Area - At - Run)
            return false;
        ULONG Start = Stop - Depth;
        ULONG Color = ReadBgr(Palette.Data + Start * 3);
        for (ULONG Index = 0; Index < Run; ++Index)
            Block.At(At++) = Color;
        for (ULONG Index = Start; Index <= Stop; ++Index)
            Block.At(At++) = ReadBgr(Palette.Data + Index * 3);
    }
    return At == Area;
}

static bool
ExpandNsPlane(
    _In_ Span Input,
    _Out_writes_bytes_(Size) BYTE *Output,
    _In_ ULONG Size)
{
    if (Input.Count < 4 || Input.Count >= Size)
        return false;

    // The last four samples are literals even when adjacent values match.
    ULONG Remaining = Size - 4;
    Input.Count -= 4;
    while (Input.Count)
    {
        Span Part;
        if (!Input.Take(1, &Part))
            return false;
        BYTE Value = Part.Data[0];
        ULONG Run = 1;
        if (Input.Count && Input.Data[0] == Value)
        {
            if (!Input.Take(2, &Part))
                return false;
            Run = Part.Data[1] + 2;
            if (Part.Data[1] == 255)
            {
                if (!Input.Take(4, &Part))
                    return false;
                Run = Little32(Part.Data);
            }
        }
        if (!Run || Run > Remaining)
            return false;
        FillMemory(Output, Run, Value);
        Output += Run;
        Remaining -= Run;
    }
    if (Remaining)
        return false;
    CopyMemory(Output, Input.Data, 4);
    return true;
}

static ULONG
ClampNsColor(
    _In_ LONG Value)
{
    return Value < 0 ? 0 : Value > 255 ? 255 : (ULONG)Value;
}

static bool
DecodeNsTile(
    _In_ const PixelBlock &Tile,
    _In_ Span Stream)
{
    Span Header;
    if (!Stream.Take(20, &Header))
        return false;
    ULONG Loss = Header.Data[16];
    if (Loss < 1 || Loss > 7 || Header.Data[17] > 1)
        return false;

    bool Subsampled = Header.Data[17] != 0;
    ULONG Pitch = Subsampled ? (Tile.Width + 7) & ~7UL : Tile.Width;
    ULONG Luma = Pitch * Tile.Height;
    ULONG Chroma = Subsampled ? (Pitch / 2) * ((Tile.Height + 1) / 2) : Luma;
    ULONG Sizes[] = {Luma, Chroma, Chroma, Tile.Width * Tile.Height};
    Span Planes[4];
    ULONG ScratchSize = 0;
    for (ULONG Index = 0; Index < ARRAYSIZE(Planes); ++Index)
    {
        ULONG Bytes = Little32(Header.Data + Index * 4);
        if (Index == 3 && !Bytes)
            Sizes[Index] = 0;
        if (Bytes > Sizes[Index] || !Stream.Take(Bytes, &Planes[Index]))
            return false;
        if (Bytes < Sizes[Index])
            ScratchSize += Sizes[Index];
    }
    if (Stream.Count)
        return false;

    BYTE *Scratch = NULL;
    if (ScratchSize)
    {
        Scratch = static_cast<BYTE *>(HeapAlloc(GetProcessHeap(), 0, ScratchSize));
        if (!Scratch)
            return false;
        BYTE *Next = Scratch;
        for (ULONG Index = 0; Index < ARRAYSIZE(Planes); ++Index)
        {
            if (Planes[Index].Count == Sizes[Index])
                continue;
            if (!ExpandNsPlane(Planes[Index], Next, Sizes[Index]))
            {
                HeapFree(GetProcessHeap(), 0, Scratch);
                return false;
            }
            Planes[Index].Data = Next;
            Next += Sizes[Index];
        }
    }

    LONG Scale[256];
    ULONG Sign = 256UL >> Loss;
    ULONG Mask = Sign - 1;
    for (ULONG Index = 0; Index < ARRAYSIZE(Scale); ++Index)
    {
        bool Negative = (Index & Sign) != 0;
        ULONG Value = (Negative ? ~Index : Index) & Mask;
        LONG Magnitude = (LONG)((255 * Value + Mask / 2) / Mask);
        Scale[Index] = Negative ? -Magnitude : Magnitude;
    }

    for (ULONG Y = 0; Y < Tile.Height; ++Y)
    {
        ULONG *Output = Tile.Pixels + Y * Tile.Stride;
        for (ULONG X = 0; X < Tile.Width; ++X)
        {
            ULONG Sample = Subsampled ? (Y / 2) * (Pitch / 2) + X / 2 : Y * Pitch + X;
            LONG Co = Scale[Planes[1].Data[Sample]];
            LONG Cg = Scale[Planes[2].Data[Sample]];
            LONG Base = Planes[0].Data[Y * Pitch + X] - (Cg >> 1);
            LONG Blue = Base - (Co >> 1);
            ULONG Alpha = Sizes[3] ? Planes[3].Data[Y * Tile.Width + X] : 255;
            Output[X] = (Alpha << 24) | (ClampNsColor(Blue + Co) << 16) |
                        (ClampNsColor(Base + Cg) << 8) | ClampNsColor(Blue);
        }
    }
    if (Scratch)
        HeapFree(GetProcessHeap(), 0, Scratch);
    return true;
}

static bool
DecodeSubcodecs(
    _Inout_ Graphics &Gfx,
    _In_ const PixelBlock &Block,
    _In_ Span Stream)
{
    Span Header, Data;
    while (Stream.Count)
    {
        Gfx.ClearStage = L"subcodec header";
        if (!Stream.Take(13, &Header))
            return false;
        ULONG X = Little16(Header.Data);
        ULONG Y = Little16(Header.Data + 2);
        ULONG Width = Little16(Header.Data + 4);
        ULONG Height = Little16(Header.Data + 6);
        if (!Width || !Height || X + Width > Block.Width || Y + Height > Block.Height ||
            !Stream.Take(Little32(Header.Data + 8), &Data))
        {
            return false;
        }
        PixelBlock Tile = {Block.Pixels + Y * Block.Stride + X, Block.Stride, Width, Height};
        if (Header.Data[12] == 1)
        {
            Gfx.ClearStage = L"NSCodec tile";
            if (!DecodeNsTile(Tile, Data))
                return false;
        }
        else if (Header.Data[12] == 2)
        {
            Gfx.ClearStage = L"palette runs";
            if (!DecodePaletteRuns(Tile, Data))
                return false;
        }
        else if (!Header.Data[12] && Data.Count == Width * Height * 3)
        {
            for (ULONG Index = 0; Index < Width * Height; ++Index)
                Tile.At(Index) = ReadBgr(Data.Data + Index * 3);
        }
        else
        {
            return false;
        }
    }
    return true;
}

static bool
ClearBitmap(
    _Inout_ Graphics &Gfx,
    _In_ const PixelBlock &Block,
    _In_ Span Stream)
{
    Gfx.ClearStage = L"header";
    Span Part;
    if (!Stream.Take(2, &Part))
        return false;
    BYTE Flags = Part.Data[0];
    if ((Flags & 0xf8) || (Flags & 3) == 2)
        return false;
    if (!Gfx.Clear)
    {
        Gfx.Clear = static_cast<ClearCache *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                                       sizeof(*Gfx.Clear)));
        if (!Gfx.Clear)
            return false;
    }

    ClearCache &Cache = *Gfx.Clear;
    Gfx.ClearStage = L"sequence number";
    if (Part.Data[1] != Cache.Sequence)
        return false;
    if ((Flags & 4) && Cache.Bands)
        Cache.Bands->NextFull = Cache.Bands->NextShort = 0;
    ULONG Area = Block.Width * Block.Height;
    ULONG Id = 0;
    if (Flags & 1)
    {
        Gfx.ClearStage = L"glyph cache";
        if (Area > 1024 || !Stream.Take(2, &Part))
            return false;
        Id = Little16(Part.Data);
        if (Id >= ARRAYSIZE(Cache.Glyphs))
            return false;
        if (Flags & 2)
        {
            if (Stream.Count || Cache.Sizes[Id] != Area)
                return false;
            for (ULONG Index = 0; Index < Area; ++Index)
                Block.At(Index) = Cache.Glyphs[Id][Index];
            ++Cache.Sequence;
            return true;
        }
    }

    Gfx.ClearStage = L"layer lengths";
    Span Runs, Bands, Tiles;
    if (!Stream.Take(12, &Part) || !Stream.Take(Little32(Part.Data), &Runs) ||
        !Stream.Take(Little32(Part.Data + 4), &Bands) ||
        !Stream.Take(Little32(Part.Data + 8), &Tiles) || Stream.Count)
    {
        return false;
    }

    Gfx.ClearStage = L"residual runs";
    ULONG At = 0;
    while (Runs.Count)
    {
        ULONG Count;
        if (!Runs.Take(3, &Part) || !ReadRun(Runs, &Count) || !Count || Count > Area - At)
            return false;
        ULONG Color = ReadBgr(Part.Data);
        for (ULONG Index = 0; Index < Count; ++Index)
            Block.At(At++) = Color;
    }

    if (Bands.Count)
    {
        Gfx.ClearStage = L"vertical bars";
        if (!Cache.Bands)
        {
            Cache.Bands = static_cast<ClearBands *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                                              sizeof(*Cache.Bands)));
        }
        if (!Cache.Bands || !DecodeBands(*Cache.Bands, Block, Bands))
            return false;
    }
    if (!DecodeSubcodecs(Gfx, Block, Tiles))
        return false;
    if (Flags & 1)
    {
        Gfx.ClearStage = L"glyph storage";
        if (!Cache.Glyphs[Id])
            Cache.Glyphs[Id] = static_cast<ULONG *>(HeapAlloc(GetProcessHeap(), 0, 1024 * sizeof(ULONG)));
        if (!Cache.Glyphs[Id])
            return false;
        Cache.Sizes[Id] = (USHORT)Area;
        for (ULONG Index = 0; Index < Area; ++Index)
            Cache.Glyphs[Id][Index] = Block.At(Index);
    }
    ++Cache.Sequence;
    return true;
}
