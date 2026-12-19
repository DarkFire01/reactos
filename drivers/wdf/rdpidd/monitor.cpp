/*
 * PROJECT:     ReactOS Remote Desktop Indirect Display Driver
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Virtual monitors, their modes and the IddCx monitor callbacks
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "rdpiddp.h"

#define RDPIDD_EDID_BLOCK       128
#define RDPIDD_EDID_DTD_SIZE    18
#define RDPIDD_EDID_CEA_TAG     0x02
#define RDPIDD_CEA_VENDOR_TAG   3

/* Vendor specific data block identifiers, as stored in the block */
#define RDPIDD_OUI_HDMI_LLC     0x000C03
#define RDPIDD_OUI_HDMI_FORUM   0xC45DD8

/* Video standard and progressive scan for modes the driver builds */
#define RDPIDD_SIGNAL_STANDARD  0x00010001
#define RDPIDD_SIGNAL_DIVIDER   0x003F0000

static EVT_WDF_OBJECT_CONTEXT_CLEANUP RdpIddEvtMonitorCleanup;

/* A timing found in an EDID */
typedef struct _RDPIDD_EDID_MODE
{
    ULONG PixelRate;
    DISPLAYCONFIG_RATIONAL HSync;
    DISPLAYCONFIG_RATIONAL VSync;
    USHORT Width;
    USHORT Height;
} RDPIDD_EDID_MODE, *PRDPIDD_EDID_MODE;

/* Detailed, established and standard timings together stay well below this */
typedef struct _RDPIDD_EDID_LIST
{
    ULONG Count;
    RDPIDD_EDID_MODE Modes[48];
} RDPIDD_EDID_LIST, *PRDPIDD_EDID_LIST;

/* VESA timings behind the EDID established timing bits */
typedef struct _RDPIDD_ESTABLISHED_TIMING
{
    UCHAR Byte;
    UCHAR Mask;
    USHORT Width;
    USHORT Height;
    USHORT TotalWidth;
    USHORT TotalHeight;
    ULONG PixelClock;
} RDPIDD_ESTABLISHED_TIMING;

static const RDPIDD_ESTABLISHED_TIMING RdpIddEstablishedTimings[] =
{
    { 35, 0x80,  720,  400,  900,  449,  28322000 },
    { 35, 0x40,  720,  400,  900,  446,  35500000 },
    { 35, 0x20,  640,  480,  800,  525,  25175000 },
    { 35, 0x10,  640,  480,  864,  525,  30240000 },
    { 35, 0x08,  640,  480,  832,  520,  31500000 },
    { 35, 0x04,  640,  480,  840,  500,  31500000 },
    { 35, 0x02,  800,  600, 1024,  625,  36000000 },
    { 35, 0x01,  800,  600, 1056,  628,  40000000 },
    { 36, 0x80,  800,  600, 1040,  666,  50000000 },
    { 36, 0x40,  800,  600, 1056,  625,  49500000 },
    { 36, 0x20,  832,  624, 1152,  667,  57284000 },
    { 36, 0x08, 1024,  768, 1344,  806,  65000000 },
    { 36, 0x04, 1024,  768, 1328,  806,  75000000 },
    { 36, 0x02, 1024,  768, 1312,  800,  78750000 },
    { 36, 0x01, 1280, 1024, 1688, 1066, 135000000 },
    { 37, 0x80, 1152,  870, 1456,  915, 100000000 },
};

static
IDDCX_BITS_PER_COMPONENT
RdpIddBits(
    _In_ ULONG Bits)
{
    return (IDDCX_BITS_PER_COMPONENT)(Bits & 0x3F);
}

static
BOOLEAN
RdpIddEdidValid(
    _In_reads_bytes_(Size) const UCHAR *Edid,
    _In_ ULONG Size)
{
    static const UCHAR Header[8] = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };

    return (Edid != NULL && Size >= RDPIDD_EDID_BLOCK && RtlEqualMemory(Edid, Header, sizeof(Header)));
}

/* Returns the CEA extension block, or NULL */
static
const UCHAR *
RdpIddEdidCeaBlock(
    _In_reads_bytes_(Size) const UCHAR *Edid,
    _In_ ULONG Size)
{
    ULONG Count = Edid[126];
    ULONG Index;
    const UCHAR *Block;

    for (Index = 1; Index <= Count && (Index + 1) * RDPIDD_EDID_BLOCK <= Size; Index++)
    {
        Block = Edid + Index * RDPIDD_EDID_BLOCK;
        if (Block[0] == RDPIDD_EDID_CEA_TAG)
            return Block;
    }

    return NULL;
}

/* Finds a vendor specific data block and copies the bytes after its header */
static
BOOLEAN
RdpIddEdidVendorBlock(
    _In_reads_bytes_(Size) const UCHAR *Edid,
    _In_ ULONG Size,
    _In_ ULONG Oui,
    _Out_writes_bytes_(8) UCHAR *Data)
{
    const UCHAR *Cea = RdpIddEdidCeaBlock(Edid, Size);
    ULONG Offset;
    ULONG End;
    ULONG Length;

    RtlZeroMemory(Data, 8);
    if (Cea == NULL)
        return FALSE;

    End = min((ULONG)Cea[2], (ULONG)RDPIDD_EDID_BLOCK);
    for (Offset = 4; Offset < End; Offset += Length + 1)
    {
        Length = Cea[Offset] & 0x1F;
        if (Offset + Length >= End)
            break;

        if ((Cea[Offset] >> 5) != RDPIDD_CEA_VENDOR_TAG || Length < 3)
            continue;

        if ((ULONG)(Cea[Offset + 1] | (Cea[Offset + 2] << 8) | (Cea[Offset + 3] << 16)) != Oui)
            continue;

        RtlCopyMemory(Data, &Cea[Offset + 1], min(Length, 8UL));
        return TRUE;
    }

    return FALSE;
}

/**
 * @brief
 * Reads the bit depths per color encoding an EDID advertises.
 */
NTSTATUS
RdpIddEdidReadColorDepths(
    _In_reads_bytes_(Size) const UCHAR *Edid,
    _In_ ULONG Size,
    _Out_ IDDCX_WIRE_BITS_PER_COMPONENT *Bits)
{
    UCHAR Vendor[8];
    ULONG Depth;
    ULONG Input;
    USHORT Chroma[8];
    ULONG Index;

    if (Edid == NULL || Size == 0 || Bits == NULL)
        return STATUS_INVALID_PARAMETER;

    if (!RdpIddEdidValid(Edid, Size))
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(Bits, sizeof(*Bits));

    /* HDMI sinks list deep color support in their vendor blocks */
    if (RdpIddEdidVendorBlock(Edid, Size, RDPIDD_OUI_HDMI_LLC, Vendor))
    {
        Depth = IDDCX_BITS_PER_COMPONENT_8;
        if (Vendor[5] & 0x10)
            Depth |= IDDCX_BITS_PER_COMPONENT_10;
        if (Vendor[5] & 0x20)
            Depth |= IDDCX_BITS_PER_COMPONENT_12;
        if (Vendor[5] & 0x40)
            Depth |= IDDCX_BITS_PER_COMPONENT_16;

        Bits->Rgb = (IDDCX_BITS_PER_COMPONENT)Depth;
        if (Vendor[5] & 0x08)
        {
            Bits->YCbCr444 = (IDDCX_BITS_PER_COMPONENT)Depth;
            if (Edid[24] & 0x10)
                Bits->YCbCr422 = (IDDCX_BITS_PER_COMPONENT)Depth;
        }

        if (RdpIddEdidVendorBlock(Edid, Size, RDPIDD_OUI_HDMI_FORUM, Vendor))
        {
            Depth = Bits->YCbCr420;
            if (Vendor[6] & 0x01)
                Depth |= IDDCX_BITS_PER_COMPONENT_10;
            if (Vendor[6] & 0x02)
                Depth |= IDDCX_BITS_PER_COMPONENT_12;
            if (Vendor[6] & 0x04)
                Depth |= IDDCX_BITS_PER_COMPONENT_16;
            Bits->YCbCr420 = (IDDCX_BITS_PER_COMPONENT)Depth;
        }

        return STATUS_SUCCESS;
    }

    Input = Edid[20];
    if (!(Input & 0x80))
        return STATUS_NOT_FOUND;

    switch ((Input >> 4) & 7)
    {
        case 1:
            Depth = IDDCX_BITS_PER_COMPONENT_6;
            break;
        case 3:
            Depth = IDDCX_BITS_PER_COMPONENT_8 | IDDCX_BITS_PER_COMPONENT_10;
            break;
        case 4:
            Depth = IDDCX_BITS_PER_COMPONENT_8 | IDDCX_BITS_PER_COMPONENT_10 | IDDCX_BITS_PER_COMPONENT_12;
            break;
        case 5:
            Depth = IDDCX_BITS_PER_COMPONENT_8 | IDDCX_BITS_PER_COMPONENT_10 | IDDCX_BITS_PER_COMPONENT_12 |
                    IDDCX_BITS_PER_COMPONENT_14;
            break;
        case 6:
            Depth = IDDCX_BITS_PER_COMPONENT_8 | IDDCX_BITS_PER_COMPONENT_10 | IDDCX_BITS_PER_COMPONENT_12 |
                    IDDCX_BITS_PER_COMPONENT_14 | IDDCX_BITS_PER_COMPONENT_16;
            break;
        case 7:
            return STATUS_INVALID_PARAMETER;
        default:
            Depth = IDDCX_BITS_PER_COMPONENT_8;
            break;
    }

    Bits->Rgb = (IDDCX_BITS_PER_COMPONENT)Depth;

    switch ((Edid[24] >> 3) & 3)
    {
        case 0:
            /* Red, green and blue at zero with a white point marks a sink without RGB */
            Chroma[0] = (Edid[25] >> 6) | (Edid[27] << 2);
            Chroma[1] = ((Edid[25] >> 4) & 3) | (Edid[28] << 2);
            Chroma[2] = ((Edid[25] >> 2) & 3) | (Edid[29] << 2);
            Chroma[3] = (Edid[25] & 3) | (Edid[30] << 2);
            Chroma[4] = (Edid[26] >> 6) | (Edid[31] << 2);
            Chroma[5] = ((Edid[26] >> 4) & 3) | (Edid[32] << 2);
            Chroma[6] = ((Edid[26] >> 2) & 3) | (Edid[33] << 2);
            Chroma[7] = (Edid[26] & 3) | (Edid[34] << 2);

            for (Index = 0; Index < 6 && Chroma[Index] == 0; Index++);
            if (Index == 6 && Chroma[6] != 0 && Chroma[7] != 0)
                Bits->Rgb = IDDCX_BITS_PER_COMPONENT_NONE;
            break;

        case 1:
            Bits->YCbCr444 = (IDDCX_BITS_PER_COMPONENT)Depth;
            break;

        case 2:
            Bits->YCbCr422 = (IDDCX_BITS_PER_COMPONENT)Depth;
            break;

        default:
            Bits->YCbCr444 = (IDDCX_BITS_PER_COMPONENT)Depth;
            Bits->YCbCr422 = (IDDCX_BITS_PER_COMPONENT)Depth;
            break;
    }

    return STATUS_SUCCESS;
}

static
VOID
RdpIddEdidAddMode(
    _Inout_ PRDPIDD_EDID_LIST List,
    _In_ const RDPIDD_EDID_MODE *Mode)
{
    ULONG Index;

    if (Mode->Width == 0 || Mode->Height == 0 || Mode->VSync.Denominator == 0)
        return;

    for (Index = 0; Index < List->Count; Index++)
    {
        if (List->Modes[Index].Width == Mode->Width && List->Modes[Index].Height == Mode->Height &&
            (ULONGLONG)List->Modes[Index].VSync.Numerator * Mode->VSync.Denominator ==
            (ULONGLONG)Mode->VSync.Numerator * List->Modes[Index].VSync.Denominator)
        {
            return;
        }
    }

    if (List->Count < RTL_NUMBER_OF(List->Modes))
        List->Modes[List->Count++] = *Mode;
}

static
VOID
RdpIddEdidReadDtd(
    _In_reads_bytes_(RDPIDD_EDID_DTD_SIZE) const UCHAR *Dtd,
    _Inout_ PRDPIDD_EDID_LIST List)
{
    RDPIDD_EDID_MODE Mode;
    ULONG Clock = (Dtd[0] | (Dtd[1] << 8)) * 10000;
    ULONG TotalWidth;
    ULONG TotalHeight;

    /* Interlaced timings are not offered */
    if (Clock == 0 || (Dtd[17] & 0x80))
        return;

    Mode.Width = (USHORT)(Dtd[2] | ((Dtd[4] & 0xF0) << 4));
    Mode.Height = (USHORT)(Dtd[5] | ((Dtd[7] & 0xF0) << 4));
    TotalWidth = Mode.Width + (Dtd[3] | ((Dtd[4] & 0x0F) << 8));
    TotalHeight = Mode.Height + (Dtd[6] | ((Dtd[7] & 0x0F) << 8));
    if (TotalWidth == 0 || TotalHeight == 0)
        return;

    Mode.PixelRate = Clock;
    Mode.HSync.Numerator = Clock;
    Mode.HSync.Denominator = TotalWidth;
    Mode.VSync.Numerator = Clock;
    Mode.VSync.Denominator = TotalWidth * TotalHeight;
    RdpIddEdidAddMode(List, &Mode);
}

/**
 * @brief
 * Lists the timings in an EDID, detailed timings first. Without a buffer only the count is returned.
 */
static
NTSTATUS
RdpIddEdidReadModes(
    _In_reads_bytes_(Size) const UCHAR *Edid,
    _In_ ULONG Size,
    _Out_writes_opt_(Capacity) PRDPIDD_EDID_MODE Modes,
    _In_ ULONG Capacity,
    _Out_ PULONG Count,
    _Out_ PULONG Preferred)
{
    const RDPIDD_ESTABLISHED_TIMING *Timing;
    PRDPIDD_EDID_LIST List;
    RDPIDD_EDID_MODE Mode;
    const UCHAR *Cea;
    ULONG Offset;
    ULONG Index;
    ULONG Refresh;
    UCHAR Code;

    *Count = 0;
    *Preferred = NO_PREFERRED_MODE;

    if (!RdpIddEdidValid(Edid, Size))
        return STATUS_INVALID_PARAMETER;

    List = (PRDPIDD_EDID_LIST)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*List));
    if (List == NULL)
        return STATUS_NO_MEMORY;

    for (Offset = 54; Offset + RDPIDD_EDID_DTD_SIZE <= 126; Offset += RDPIDD_EDID_DTD_SIZE)
        RdpIddEdidReadDtd(&Edid[Offset], List);

    Cea = RdpIddEdidCeaBlock(Edid, Size);
    if (Cea != NULL && Cea[2] >= 4)
    {
        for (Offset = Cea[2]; Offset + RDPIDD_EDID_DTD_SIZE <= 127; Offset += RDPIDD_EDID_DTD_SIZE)
            RdpIddEdidReadDtd(&Cea[Offset], List);
    }

    /* The first detailed timing is the native mode */
    if (List->Count != 0)
        *Preferred = 0;

    for (Index = 0; Index < RTL_NUMBER_OF(RdpIddEstablishedTimings); Index++)
    {
        Timing = &RdpIddEstablishedTimings[Index];
        if (!(Edid[Timing->Byte] & Timing->Mask))
            continue;

        Mode.Width = Timing->Width;
        Mode.Height = Timing->Height;
        Mode.PixelRate = Timing->PixelClock;
        Mode.HSync.Numerator = Timing->PixelClock;
        Mode.HSync.Denominator = Timing->TotalWidth;
        Mode.VSync.Numerator = Timing->PixelClock;
        Mode.VSync.Denominator = (ULONG)Timing->TotalWidth * Timing->TotalHeight;
        RdpIddEdidAddMode(List, &Mode);
    }

    /* Standard timings carry no blanking, so the active area stands in for the total */
    for (Offset = 38; Offset < 54; Offset += 2)
    {
        if (Edid[Offset] <= 1)
            continue;

        Mode.Width = (USHORT)((Edid[Offset] + 31) * 8);
        Code = Edid[Offset + 1] >> 6;
        if (Code == 0)
            Mode.Height = (USHORT)(Mode.Width * 10 / 16);
        else if (Code == 1)
            Mode.Height = (USHORT)(Mode.Width * 3 / 4);
        else if (Code == 2)
            Mode.Height = (USHORT)(Mode.Width * 4 / 5);
        else
            Mode.Height = (USHORT)(Mode.Width * 9 / 16);

        Refresh = (Edid[Offset + 1] & 0x3F) + 60;
        Mode.PixelRate = Refresh * Mode.Width * Mode.Height;
        Mode.HSync.Numerator = Refresh * Mode.Height;
        Mode.HSync.Denominator = 1;
        Mode.VSync.Numerator = Refresh;
        Mode.VSync.Denominator = 1;
        RdpIddEdidAddMode(List, &Mode);
    }

    *Count = List->Count;
    if (Modes != NULL)
        RtlCopyMemory(Modes, List->Modes, min(List->Count, Capacity) * sizeof(*Modes));

    HeapFree(GetProcessHeap(), 0, List);
    return (Modes == NULL) ? STATUS_BUFFER_TOO_SMALL : STATUS_SUCCESS;
}

/* Fills one target mode from a resolution and refresh rate */
static
VOID
RdpIddFillTargetMode(
    _Out_ IDDCX_TARGET_MODE2 *Target,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG Numerator,
    _In_ ULONG Denominator,
    _In_ const IDDCX_WIRE_BITS_PER_COMPONENT *Bits)
{
    DISPLAYCONFIG_VIDEO_SIGNAL_INFO *Signal = &Target->TargetVideoSignalInfo.targetVideoSignalInfo;
    ULONGLONG Line;
    ULONG Rate;

    RtlZeroMemory(Target, sizeof(*Target));
    Target->Size = sizeof(*Target);

    Rate = (Denominator != 0) ? Numerator / Denominator : 0;

    Signal->activeSize.cx = Width;
    Signal->activeSize.cy = Height;
    Signal->totalSize = Signal->activeSize;
    Signal->vSyncFreq.Numerator = Numerator;
    Signal->vSyncFreq.Denominator = Denominator;

    Line = (ULONGLONG)Numerator * Height;
    if (Line > MAXULONG)
    {
        Signal->hSyncFreq.Numerator = Rate * Height;
        Signal->hSyncFreq.Denominator = 1;
    }
    else
    {
        Signal->hSyncFreq.Numerator = (UINT32)Line;
        Signal->hSyncFreq.Denominator = Denominator;
    }

    Signal->pixelRate = (UINT64)Rate * Width * Height;
    Signal->videoStandard = RDPIDD_SIGNAL_STANDARD;
    Signal->scanLineOrdering = DISPLAYCONFIG_SCANLINE_ORDERING_PROGRESSIVE;

    Target->RequiredBandwidth = Signal->pixelRate;
    Target->BitsPerComponent = *Bits;
}

/**
 * @brief
 * Rebuilds the monitor's target modes from its mode list or its placement.
 */
NTSTATUS
RdpIddMonitorBuildTargetModes(
    _Inout_ PRDPIDD_MONITOR Monitor)
{
    PRDPIDD_CONFIG Config = &Monitor->Config;
    const RDPIDD_FIELD_MODE_DATA *Mode;
    const RDPIDD_FIELD_COLORIMETRY_DATA *Color;
    IDDCX_WIRE_BITS_PER_COMPONENT Bits;
    IDDCX_TARGET_MODE2 *Targets;
    ULONG Count;
    ULONG Index;

    Count = (Config->Present & RDPIDD_HAVE_MODES) ? Config->ModeCount : 1;
    Targets = (IDDCX_TARGET_MODE2 *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Count * sizeof(*Targets));
    if (Targets == NULL)
        return STATUS_NO_MEMORY;

    if (Config->Present & RDPIDD_HAVE_MODES)
    {
        for (Index = 0; Index < Count; Index++)
        {
            Mode = &Config->Modes[Index];
            Bits.Rgb = RdpIddBits(Mode->BitsRgb);
            Bits.YCbCr444 = RdpIddBits(Mode->BitsYCbCr444);
            Bits.YCbCr422 = RdpIddBits(Mode->BitsYCbCr422);
            Bits.YCbCr420 = RdpIddBits(Mode->BitsYCbCr420);
            RdpIddFillTargetMode(&Targets[Index], Mode->Width, Mode->Height,
                                 Mode->RefreshNumerator, Mode->RefreshDenominator, &Bits);
        }
    }
    else
    {
        RtlZeroMemory(&Bits, sizeof(Bits));
        if (Config->Present & RDPIDD_HAVE_COLORIMETRY)
        {
            Color = &Config->Colorimetry;
            Bits.Rgb = RdpIddBits(Color->BitsRgb);
            Bits.YCbCr444 = RdpIddBits(Color->BitsYCbCr444);
            Bits.YCbCr422 = RdpIddBits(Color->BitsYCbCr422);
            Bits.YCbCr420 = RdpIddBits(Color->BitsYCbCr420);
        }
        else if (Config->Present & RDPIDD_HAVE_DESCRIPTION)
        {
            Bits = Config->DescriptionBits;
        }
        else
        {
            Bits.Rgb = IDDCX_BITS_PER_COMPONENT_8;
        }

        RdpIddFillTargetMode(&Targets[0], Config->Placement.Width, Config->Placement.Height,
                             Config->Placement.RefreshNumerator, Config->Placement.RefreshDenominator, &Bits);
    }

    EnterCriticalSection(&Monitor->Lock);
    if (Monitor->TargetModes != NULL)
        HeapFree(GetProcessHeap(), 0, Monitor->TargetModes);
    Monitor->TargetModes = Targets;
    Monitor->TargetModeCount = Count;
    LeaveCriticalSection(&Monitor->Lock);

    return STATUS_SUCCESS;
}

/* Takes the monitor out of the adapter and gives back its connector */
static
VOID
RdpIddMonitorDetach(
    _Inout_ PRDPIDD_MONITOR Monitor)
{
    PRDPIDD_ADAPTER Adapter = Monitor->Adapter;

    if (Adapter == NULL)
        return;

    EnterCriticalSection(&Adapter->Lock);
    if (Adapter->Monitors[Monitor->Slot] == Monitor)
    {
        Adapter->Monitors[Monitor->Slot] = NULL;
        if (Adapter->FreeConnectorCount < RDPIDD_MAX_MONITORS)
            Adapter->FreeConnectors[Adapter->FreeConnectorCount++] = Monitor->ConnectorIndex;
    }
    LeaveCriticalSection(&Adapter->Lock);

    Monitor->Adapter = NULL;
}

static
VOID
RdpIddMonitorFree(
    _In_ PRDPIDD_MONITOR Monitor)
{
    if (Monitor->SwapChain != NULL)
    {
        RdpIddSwapChainDestroy(Monitor->SwapChain);
        Monitor->SwapChain = NULL;
    }

    RdpIddMonitorDetach(Monitor);
    RdpIddConfigFree(&Monitor->Config);

    if (Monitor->TargetModes != NULL)
        HeapFree(GetProcessHeap(), 0, Monitor->TargetModes);

    DeleteCriticalSection(&Monitor->Lock);
    HeapFree(GetProcessHeap(), 0, Monitor);
}

static
VOID
NTAPI
RdpIddEvtMonitorCleanup(
    _In_ WDFOBJECT Object)
{
    PRDPIDD_MONITOR_CONTEXT Context = RdpIddGetMonitorContext(Object);
    PRDPIDD_MONITOR Monitor = Context->Monitor;

    Context->Monitor = NULL;
    if (Monitor != NULL)
        RdpIddMonitorFree(Monitor);
}

/**
 * @brief
 * Creates an IddCx monitor for a new layout entry and reports its arrival.
 * The config's mode list and description move to the monitor.
 */
NTSTATUS
RdpIddMonitorCreate(
    _In_ PRDPIDD_ADAPTER Adapter,
    _Inout_ PRDPIDD_CONFIG Config,
    _Out_ PRDPIDD_MONITOR *Monitor)
{
    IDDCX_MONITOR_INFO Info;
    IDARG_IN_MONITORCREATE In;
    IDARG_OUT_MONITORCREATE Out;
    IDARG_OUT_MONITORARRIVAL Arrival;
    WDF_OBJECT_ATTRIBUTES Attributes;
    PRDPIDD_MONITOR NewMonitor;
    ULONG Slot;
    NTSTATUS Status;

    *Monitor = NULL;

    if ((Config->Present & RDPIDD_HAVE_ARRIVAL) != RDPIDD_HAVE_ARRIVAL)
        return STATUS_INVALID_PARAMETER;

    if (Adapter->FreeConnectorCount == 0)
        return RdpIddStatusFromHr(E_UNEXPECTED);

    for (Slot = 0; Slot < RDPIDD_MAX_MONITORS; Slot++)
    {
        if (Adapter->Monitors[Slot] == NULL)
            break;
    }
    if (Slot == RDPIDD_MAX_MONITORS)
        return RdpIddStatusFromHr(E_UNEXPECTED);

    NewMonitor = (PRDPIDD_MONITOR)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*NewMonitor));
    if (NewMonitor == NULL)
        return STATUS_NO_MEMORY;

    InitializeCriticalSection(&NewMonitor->Lock);
    NewMonitor->Adapter = Adapter;
    NewMonitor->Config = *Config;
    Config->Modes = NULL;
    Config->ModeCount = 0;
    Config->Description = NULL;
    Config->DescriptionSize = 0;

    NewMonitor->Slot = Slot;
    NewMonitor->ConnectorIndex = Adapter->FreeConnectors[--Adapter->FreeConnectorCount];
    NewMonitor->DisplayIndex = (NewMonitor->Config.PreferredIndex < RDPIDD_MAX_MONITORS) ?
                               NewMonitor->Config.PreferredIndex : NewMonitor->ConnectorIndex;
    NewMonitor->CursorSize = (Adapter->BindCapabilities & RDPIDD_BIND_LARGE_CURSOR) ?
                             RDPIDD_LARGE_CURSOR : RDPIDD_CURSOR_SIZE;
    NewMonitor->CursorMode = (ULONG)Adapter->CursorMode;
    Adapter->Monitors[Slot] = NewMonitor;

    Status = RdpIddMonitorBuildTargetModes(NewMonitor);
    if (!NT_SUCCESS(Status))
    {
        RdpIddMonitorFree(NewMonitor);
        return Status;
    }

    RtlZeroMemory(&Info, sizeof(Info));
    Info.Size = sizeof(Info);
    Info.MonitorType = DISPLAYCONFIG_OUTPUT_TECHNOLOGY_OTHER;
    Info.ConnectorIndex = NewMonitor->ConnectorIndex;
    Info.MonitorDescription.Size = sizeof(Info.MonitorDescription);
    Info.MonitorDescription.Type = IDDCX_MONITOR_DESCRIPTION_TYPE_EDID;
    if (NewMonitor->Config.Present & RDPIDD_HAVE_DESCRIPTION)
    {
        if (NewMonitor->Config.DescriptionType == IDDCX_MONITOR_DESCRIPTION_TYPE_DISPLAYID_AND_EDID)
            Info.MonitorDescription.Type = IDDCX_MONITOR_DESCRIPTION_TYPE_DISPLAYID_AND_EDID;
        Info.MonitorDescription.DataSize = NewMonitor->Config.DescriptionSize;
        Info.MonitorDescription.pData = NewMonitor->Config.Description;
    }
    CoCreateGuid(&Info.MonitorContainerId);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, RDPIDD_MONITOR_CONTEXT);
    Attributes.EvtCleanupCallback = RdpIddEvtMonitorCleanup;

    In.ObjectAttributes = &Attributes;
    In.pMonitorInfo = &Info;

    Status = IddCxMonitorCreate(Adapter->AdapterObject, &In, &Out);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("RdpIdd: IddCxMonitorCreate failed (0x%08lx)\n", Status);
        RdpIddMonitorFree(NewMonitor);
        return Status;
    }

    NewMonitor->MonitorObject = Out.MonitorObject;
    RdpIddGetMonitorContext(Out.MonitorObject)->Monitor = NewMonitor;

    RtlZeroMemory(&Arrival, sizeof(Arrival));
    Status = IddCxMonitorArrival(Out.MonitorObject, &Arrival);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("RdpIdd: IddCxMonitorArrival failed (0x%08lx)\n", Status);
        WdfObjectDelete(Out.MonitorObject);
        return Status;
    }

    NewMonitor->OsAdapterLuid = Arrival.OsAdapterLuid;
    NewMonitor->OsTargetId = Arrival.OsTargetId;
    NewMonitor->Arrived = TRUE;

    DPRINT1("RdpIdd: monitor arrived, connector %lu, %lux%lu at (%ld,%ld), target %lu\n",
            NewMonitor->ConnectorIndex,
            NewMonitor->Config.Placement.Width,
            NewMonitor->Config.Placement.Height,
            NewMonitor->Config.Placement.Left,
            NewMonitor->Config.Placement.Top,
            Arrival.OsTargetId);

    *Monitor = NewMonitor;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Stops frame processing and reports the monitor gone. The monitor is freed by its cleanup callback.
 */
VOID
RdpIddMonitorRemove(
    _In_ PRDPIDD_MONITOR Monitor)
{
    PRDPIDD_SWAPCHAIN SwapChain;
    IDDCX_MONITOR MonitorObject = Monitor->MonitorObject;
    NTSTATUS Status;

    EnterCriticalSection(&Monitor->Lock);
    Monitor->Departing = TRUE;
    SwapChain = Monitor->SwapChain;
    Monitor->SwapChain = NULL;
    LeaveCriticalSection(&Monitor->Lock);

    if (SwapChain != NULL)
        RdpIddSwapChainDestroy(SwapChain);

    DPRINT1("RdpIdd: monitor on connector %lu departing\n", Monitor->ConnectorIndex);

    if (MonitorObject == NULL)
    {
        RdpIddMonitorFree(Monitor);
        return;
    }

    Status = STATUS_UNSUCCESSFUL;
    if (Monitor->Arrived)
    {
        Status = IddCxMonitorDeparture(MonitorObject);
        if (!NT_SUCCESS(Status))
            DPRINT1("RdpIdd: IddCxMonitorDeparture failed (0x%08lx)\n", Status);
    }

    /* Departure deletes the monitor object, anything else is deleted here */
    if (!NT_SUCCESS(Status))
        WdfObjectDelete(MonitorObject);
}

/* Records the cursor mode. Cursor shapes belong to the encoding processor, which is not implemented. */
VOID
RdpIddMonitorSetCursorMode(
    _In_ PRDPIDD_MONITOR Monitor,
    _In_ ULONG Mode)
{
    EnterCriticalSection(&Monitor->Lock);
    Monitor->CursorMode = Mode;
    LeaveCriticalSection(&Monitor->Lock);

    DPRINT("RdpIdd: connector %lu cursor mode %lu, size %lu\n", Monitor->ConnectorIndex, Mode, Monitor->CursorSize);
}

static
PRDPIDD_MONITOR
RdpIddMonitorFromObject(
    _In_ IDDCX_MONITOR MonitorObject)
{
    return RdpIddGetMonitorContext(MonitorObject)->Monitor;
}

NTSTATUS
NTAPI
RdpIddEvtParseMonitorDescription2(
    _In_ const IDARG_IN_PARSEMONITORDESCRIPTION2 *pInArgs,
    _Out_ IDARG_OUT_PARSEMONITORDESCRIPTION *pOutArgs)
{
    const IDDCX_MONITOR_DESCRIPTION *Description = &pInArgs->MonitorDescription;
    PRDPIDD_EDID_MODE Modes;
    IDDCX_MONITOR_MODE2 *Out;
    DISPLAYCONFIG_VIDEO_SIGNAL_INFO *Signal;
    ULONG Count = 0;
    ULONG Preferred = NO_PREFERRED_MODE;
    ULONG Index;
    NTSTATUS Status;

    if (Description->Type == IDDCX_MONITOR_DESCRIPTION_TYPE_DISPLAYID_AND_EDID)
        return RdpIddStatusFromHr(E_UNEXPECTED);

    if (pInArgs->MonitorModeBufferInputCount == 0)
    {
        Status = RdpIddEdidReadModes((const UCHAR *)Description->pData, Description->DataSize,
                                     NULL, 0, &Count, &Preferred);
        if ((Status != STATUS_BUFFER_TOO_SMALL && Status != STATUS_BUFFER_OVERFLOW) || Count == 0)
            return Status;
    }
    else
    {
        Modes = (PRDPIDD_EDID_MODE)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                             pInArgs->MonitorModeBufferInputCount * sizeof(*Modes));
        if (Modes == NULL)
            return STATUS_NO_MEMORY;

        Status = RdpIddEdidReadModes((const UCHAR *)Description->pData, Description->DataSize,
                                     Modes, pInArgs->MonitorModeBufferInputCount, &Count, &Preferred);
        if (NT_SUCCESS(Status) && Count > pInArgs->MonitorModeBufferInputCount)
            Status = STATUS_BUFFER_OVERFLOW;

        if (!NT_SUCCESS(Status))
        {
            HeapFree(GetProcessHeap(), 0, Modes);
            return Status;
        }

        for (Index = 0; Index < Count; Index++)
        {
            Out = &pInArgs->pMonitorModes[Index];
            Signal = &Out->MonitorVideoSignalInfo;

            RtlZeroMemory(Out, sizeof(*Out));
            Out->Size = sizeof(*Out);
            Out->Origin = IDDCX_MONITOR_MODE_ORIGIN_MONITORDESCRIPTOR;
            Signal->pixelRate = Modes[Index].PixelRate;
            Signal->hSyncFreq = Modes[Index].HSync;
            Signal->vSyncFreq = Modes[Index].VSync;
            Signal->activeSize.cx = Modes[Index].Width;
            Signal->activeSize.cy = Modes[Index].Height;
            Signal->totalSize = Signal->activeSize;
            Signal->videoStandard = 1;
            Signal->scanLineOrdering = DISPLAYCONFIG_SCANLINE_ORDERING_PROGRESSIVE;
            Out->BitsPerComponent.Rgb = IDDCX_BITS_PER_COMPONENT_8 | IDDCX_BITS_PER_COMPONENT_10;
        }

        HeapFree(GetProcessHeap(), 0, Modes);
    }

    pOutArgs->MonitorModeBufferOutputCount = Count;
    pOutArgs->PreferredMonitorModeIdx = Preferred;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
RdpIddEvtMonitorGetDefaultModes(
    _In_ IDDCX_MONITOR MonitorObject,
    _In_ const IDARG_IN_GETDEFAULTDESCRIPTIONMODES *pInArgs,
    _Out_ IDARG_OUT_GETDEFAULTDESCRIPTIONMODES *pOutArgs)
{
    PRDPIDD_MONITOR Monitor = RdpIddMonitorFromObject(MonitorObject);
    IDDCX_MONITOR_MODE *Mode;
    ULONG Index;

    if (Monitor == NULL)
        return STATUS_SUCCESS;

    EnterCriticalSection(&Monitor->Lock);

    if (pInArgs->DefaultMonitorModeBufferInputCount == 0)
    {
        pOutArgs->DefaultMonitorModeBufferOutputCount = Monitor->TargetModeCount;
    }
    else
    {
        pOutArgs->DefaultMonitorModeBufferOutputCount = 0;
        if (pInArgs->DefaultMonitorModeBufferInputCount == Monitor->TargetModeCount)
        {
            for (Index = 0; Index < Monitor->TargetModeCount; Index++)
            {
                Mode = &pInArgs->pDefaultMonitorModes[Index];
                Mode->Size = sizeof(*Mode);
                Mode->Origin = IDDCX_MONITOR_MODE_ORIGIN_DRIVER;
                Mode->MonitorVideoSignalInfo = Monitor->TargetModes[Index].TargetVideoSignalInfo.targetVideoSignalInfo;
                Mode->MonitorVideoSignalInfo.videoStandard &= ~RDPIDD_SIGNAL_DIVIDER;
            }
            pOutArgs->DefaultMonitorModeBufferOutputCount = Monitor->TargetModeCount;
        }
        pOutArgs->PreferredMonitorModeIdx = 0;
    }

    LeaveCriticalSection(&Monitor->Lock);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
RdpIddEvtMonitorQueryTargetModes2(
    _In_ IDDCX_MONITOR MonitorObject,
    _In_ const IDARG_IN_QUERYTARGETMODES2 *pInArgs,
    _Out_ IDARG_OUT_QUERYTARGETMODES *pOutArgs)
{
    PRDPIDD_MONITOR Monitor = RdpIddMonitorFromObject(MonitorObject);

    if (Monitor == NULL)
        return STATUS_SUCCESS;

    EnterCriticalSection(&Monitor->Lock);

    if (pInArgs->TargetModeBufferInputCount == 0)
    {
        pOutArgs->TargetModeBufferOutputCount = Monitor->TargetModeCount;
    }
    else if (pInArgs->TargetModeBufferInputCount == Monitor->TargetModeCount)
    {
        RtlCopyMemory(pInArgs->pTargetModes, Monitor->TargetModes,
                      Monitor->TargetModeCount * sizeof(*Monitor->TargetModes));
        pOutArgs->TargetModeBufferOutputCount = Monitor->TargetModeCount;
    }
    else
    {
        pOutArgs->TargetModeBufferOutputCount = 0;
    }

    LeaveCriticalSection(&Monitor->Lock);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
RdpIddEvtMonitorSetGammaRamp(
    _In_ IDDCX_MONITOR MonitorObject,
    _In_ const IDARG_IN_SET_GAMMARAMP *pInArgs)
{
    UNREFERENCED_PARAMETER(MonitorObject);
    UNREFERENCED_PARAMETER(pInArgs);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
RdpIddEvtMonitorSetDefaultHdrMetaData(
    _In_ IDDCX_MONITOR MonitorObject,
    _In_ const IDARG_IN_MONITOR_SET_DEFAULT_HDR_METADATA *pInArgs)
{
    UNREFERENCED_PARAMETER(MonitorObject);
    UNREFERENCED_PARAMETER(pInArgs);
    return STATUS_SUCCESS;
}

/* Output protection is not offered on remote monitors */

NTSTATUS
NTAPI
RdpIddEvtOpmGetCertificateSize(
    _In_ IDDCX_ADAPTER AdapterObject,
    _In_ const IDARG_IN_OPM_GET_CERTIFICATE_SIZE *pInArgs,
    _Out_ IDARG_OUT_OPM_GET_CERTIFICATE_SIZE *pOutArgs)
{
    UNREFERENCED_PARAMETER(AdapterObject);
    UNREFERENCED_PARAMETER(pInArgs);
    UNREFERENCED_PARAMETER(pOutArgs);
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
NTAPI
RdpIddEvtOpmGetCertificate(
    _In_ IDDCX_ADAPTER AdapterObject,
    _In_ const IDARG_IN_OPM_GET_CERTIFICATE *pInArgs)
{
    UNREFERENCED_PARAMETER(AdapterObject);
    UNREFERENCED_PARAMETER(pInArgs);
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
NTAPI
RdpIddEvtOpmCreateProtectedOutput(
    _In_ IDDCX_MONITOR MonitorObject,
    _In_ IDDCX_OPMCTX OpmCxtObject,
    _In_ const IDARG_IN_OPM_CREATE_PROTECTED_OUTPUT *pInArgs)
{
    UNREFERENCED_PARAMETER(MonitorObject);
    UNREFERENCED_PARAMETER(OpmCxtObject);
    UNREFERENCED_PARAMETER(pInArgs);
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
NTAPI
RdpIddEvtOpmGetRandomNumber(
    _In_ IDDCX_OPMCTX OpmCxtObject,
    _Out_ IDARG_OUT_OPM_GET_RANDOM_NUMBER *pOutArgs)
{
    UNREFERENCED_PARAMETER(OpmCxtObject);
    UNREFERENCED_PARAMETER(pOutArgs);
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
NTAPI
RdpIddEvtOpmSetSigningKey(
    _In_ IDDCX_OPMCTX OpmCxtObject,
    _In_ const IDARG_IN_OPM_SET_SIGNING_KEY_AND_SEQUENCE_NUMBERS *pInArgs)
{
    UNREFERENCED_PARAMETER(OpmCxtObject);
    UNREFERENCED_PARAMETER(pInArgs);
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
NTAPI
RdpIddEvtOpmGetInformation(
    _In_ IDDCX_OPMCTX OpmCxtObject,
    _In_ const IDARG_IN_OPM_GET_INFOMATION *pInArgs,
    _Out_ IDARG_OUT_OPM_GET_INFOMATION *pOutArgs)
{
    UNREFERENCED_PARAMETER(OpmCxtObject);
    UNREFERENCED_PARAMETER(pInArgs);
    UNREFERENCED_PARAMETER(pOutArgs);
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
NTAPI
RdpIddEvtOpmConfigureProtectedOutput(
    _In_ IDDCX_OPMCTX OpmCxtObject,
    _In_ const IDARG_IN_OPM_CONFIGURE_PROTECTED_OUTPUT *pInArgs)
{
    UNREFERENCED_PARAMETER(OpmCxtObject);
    UNREFERENCED_PARAMETER(pInArgs);
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
NTAPI
RdpIddEvtOpmDestroyProtectedOutput(
    _In_ IDDCX_OPMCTX OpmCxtObject)
{
    UNREFERENCED_PARAMETER(OpmCxtObject);
    return STATUS_NOT_SUPPORTED;
}
