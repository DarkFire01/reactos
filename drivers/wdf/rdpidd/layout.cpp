/*
 * PROJECT:     ReactOS Remote Desktop Indirect Display Driver
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Monitor layout requests from the remote desktop stack
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "rdpiddp.h"

#define RDPIDD_MIN_SCALE    100
#define RDPIDD_MAX_SCALE    500

/* Display config errors that retrying cannot fix */
#define RDPIDD_STATUS_PATH_IN_TOPOLOGY  ((NTSTATUS)0xC01E0313L)
#define RDPIDD_STATUS_PATH_NOT_IN_USE   ((NTSTATUS)0xC01E0638L)

#define RDPIDD_CONFIG_RETRIES   5

/* One parsed monitor entry of a layout request */
typedef struct _RDPIDD_LAYOUT_ENTRY
{
    ULONG Action;
    RDPIDD_CONFIG Config;
} RDPIDD_LAYOUT_ENTRY, *PRDPIDD_LAYOUT_ENTRY;

typedef struct _RDPIDD_LAYOUT
{
    ULONG Count;
    ULONG Capacity;
    PRDPIDD_LAYOUT_ENTRY Entries;
} RDPIDD_LAYOUT, *PRDPIDD_LAYOUT;

VOID
RdpIddConfigFree(
    _Inout_ PRDPIDD_CONFIG Config)
{
    if (Config->Modes != NULL)
        HeapFree(GetProcessHeap(), 0, Config->Modes);

    if (Config->Description != NULL)
        HeapFree(GetProcessHeap(), 0, Config->Description);

    Config->Modes = NULL;
    Config->ModeCount = 0;
    Config->Description = NULL;
    Config->DescriptionSize = 0;
}

static
VOID
RdpIddLayoutFree(
    _Inout_ PRDPIDD_LAYOUT Layout)
{
    ULONG Index;

    for (Index = 0; Index < Layout->Count; Index++)
        RdpIddConfigFree(&Layout->Entries[Index].Config);

    if (Layout->Entries != NULL)
        HeapFree(GetProcessHeap(), 0, Layout->Entries);

    RtlZeroMemory(Layout, sizeof(*Layout));
}

static
PRDPIDD_LAYOUT_ENTRY
RdpIddLayoutAppend(
    _Inout_ PRDPIDD_LAYOUT Layout)
{
    PRDPIDD_LAYOUT_ENTRY Entries;
    ULONG Capacity;

    if (Layout->Count == Layout->Capacity)
    {
        Capacity = Layout->Capacity ? Layout->Capacity * 2 : 4;
        if (Layout->Entries == NULL)
            Entries = (PRDPIDD_LAYOUT_ENTRY)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Capacity * sizeof(*Entries));
        else
            Entries = (PRDPIDD_LAYOUT_ENTRY)HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Layout->Entries,
                                                        Capacity * sizeof(*Entries));
        if (Entries == NULL)
            return NULL;

        Layout->Entries = Entries;
        Layout->Capacity = Capacity;
    }

    return &Layout->Entries[Layout->Count++];
}

static
PRDPIDD_MONITOR
RdpIddFindMonitor(
    _In_ PRDPIDD_ADAPTER Adapter,
    _In_reads_(16) const UCHAR *MonitorId)
{
    ULONG Index;

    for (Index = 0; Index < RDPIDD_MAX_MONITORS; Index++)
    {
        if (Adapter->Monitors[Index] != NULL &&
            RtlEqualMemory(Adapter->Monitors[Index]->Config.MonitorId, MonitorId, 16))
        {
            return Adapter->Monitors[Index];
        }
    }

    return NULL;
}

static
NTSTATUS
RdpIddAppendMode(
    _Inout_ PRDPIDD_CONFIG Config,
    _In_ const RDPIDD_FIELD_MODE_DATA *Mode)
{
    PRDPIDD_FIELD_MODE_DATA Modes;
    SIZE_T Size = (Config->ModeCount + 1) * sizeof(*Modes);

    if (Config->Modes == NULL)
        Modes = (PRDPIDD_FIELD_MODE_DATA)HeapAlloc(GetProcessHeap(), 0, Size);
    else
        Modes = (PRDPIDD_FIELD_MODE_DATA)HeapReAlloc(GetProcessHeap(), 0, Config->Modes, Size);
    if (Modes == NULL)
        return STATUS_NO_MEMORY;

    Modes[Config->ModeCount++] = *Mode;
    Config->Modes = Modes;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Reads the fields that follow one monitor entry into a config.
 */
static
NTSTATUS
RdpIddParseFields(
    _In_ const RDPIDD_MONITOR_ENTRY *Entry,
    _Inout_ PRDPIDD_CONFIG Config)
{
    const RDPIDD_MONITOR_FIELD *Field;
    const RDPIDD_FIELD_DESCRIPTION_DATA *Description;
    ULONG Remaining = Entry->Size - sizeof(*Entry);
    ULONG DataSize;
    NTSTATUS Status;

    if (Remaining == 0)
        return STATUS_SUCCESS;

    if (Entry->Action == RDPIDD_MONITOR_REMOVE)
        return STATUS_INVALID_PARAMETER;

    if (Remaining < sizeof(*Field))
        return STATUS_BUFFER_TOO_SMALL;

    Field = (const RDPIDD_MONITOR_FIELD *)(Entry + 1);
    for (;;)
    {
        if (Field->Size > Remaining)
            return STATUS_BUFFER_TOO_SMALL;

        switch (Field->Type)
        {
            case RDPIDD_FIELD_MODE:
                if (Field->Size != sizeof(RDPIDD_FIELD_MODE_DATA))
                    return STATUS_BUFFER_TOO_SMALL;
                Status = RdpIddAppendMode(Config, (const RDPIDD_FIELD_MODE_DATA *)Field);
                if (!NT_SUCCESS(Status))
                    return Status;
                Config->Present |= RDPIDD_HAVE_MODES;
                break;

            case RDPIDD_FIELD_PLACEMENT:
                if (Field->Size != sizeof(Config->Placement))
                    return STATUS_BUFFER_TOO_SMALL;
                RtlCopyMemory(&Config->Placement, Field, sizeof(Config->Placement));
                Config->PathFlags |= IDDCX_DISPLAYCONFIGPATH2_FLAGS_MODE_VALID;
                Config->Present |= RDPIDD_HAVE_PLACEMENT;
                break;

            case RDPIDD_FIELD_SCALE:
                if (Field->Size != sizeof(Config->Scale))
                    return STATUS_BUFFER_TOO_SMALL;
                RtlCopyMemory(&Config->Scale, Field, sizeof(Config->Scale));
                Config->PathFlags |= IDDCX_DISPLAYCONFIGPATH2_FLAGS_MONITOR_SCALE_FACTOR_VALID;
                Config->Present |= RDPIDD_HAVE_SCALE;
                break;

            case RDPIDD_FIELD_PHYSICAL_SIZE:
                if (Entry->Action == RDPIDD_MONITOR_UPDATE)
                    return STATUS_INVALID_PARAMETER;
                if (Field->Size != sizeof(Config->Physical))
                    return STATUS_BUFFER_TOO_SMALL;
                RtlCopyMemory(&Config->Physical, Field, sizeof(Config->Physical));
                Config->PathFlags |= IDDCX_DISPLAYCONFIGPATH2_FLAGS_MONITOR_PHYSICAL_SIZE_VALID;
                Config->Present |= RDPIDD_HAVE_PHYSICAL;
                break;

            case RDPIDD_FIELD_COLORIMETRY:
                if (Field->Size != sizeof(Config->Colorimetry))
                    return STATUS_BUFFER_TOO_SMALL;
                RtlCopyMemory(&Config->Colorimetry, Field, sizeof(Config->Colorimetry));
                Config->PathFlags |= IDDCX_DISPLAYCONFIGPATH2_FLAGS_MONITOR_COLORIMETRY_VALID;
                Config->Present |= RDPIDD_HAVE_COLORIMETRY;
                break;

            case RDPIDD_FIELD_SDR_WHITE:
                if (Field->Size != sizeof(Config->SdrWhite))
                    return STATUS_BUFFER_TOO_SMALL;
                RtlCopyMemory(&Config->SdrWhite, Field, sizeof(Config->SdrWhite));
                Config->PathFlags |= IDDCX_DISPLAYCONFIGPATH2_FLAGS_MONITOR_SDRWHITELEVEL_VALID;
                Config->Present |= RDPIDD_HAVE_SDR_WHITE;
                break;

            case RDPIDD_FIELD_DESCRIPTION:
                if (Entry->Action == RDPIDD_MONITOR_UPDATE)
                    return STATUS_INVALID_PARAMETER;
                if (Field->Size <= sizeof(*Description))
                    return STATUS_BUFFER_TOO_SMALL;

                Description = (const RDPIDD_FIELD_DESCRIPTION_DATA *)Field;
                DataSize = Field->Size - sizeof(*Description);
                if (DataSize > RDPIDD_MAX_DESCRIPTION_SIZE)
                    return STATUS_INVALID_PARAMETER;

                if (Config->Description != NULL)
                    HeapFree(GetProcessHeap(), 0, Config->Description);
                Config->Description = (PUCHAR)HeapAlloc(GetProcessHeap(), 0, DataSize);
                if (Config->Description == NULL)
                {
                    Config->DescriptionSize = 0;
                    return STATUS_NO_MEMORY;
                }

                RtlCopyMemory(Config->Description, Description + 1, DataSize);
                Config->DescriptionSize = DataSize;
                Config->DescriptionType = Description->DescriptionType;
                Config->Present |= RDPIDD_HAVE_DESCRIPTION;
                break;

            case RDPIDD_FIELD_CONTAINER:
                if (Entry->Action == RDPIDD_MONITOR_UPDATE)
                    return STATUS_INVALID_PARAMETER;
                if (Field->Size != sizeof(Config->Container))
                    return STATUS_BUFFER_TOO_SMALL;
                RtlCopyMemory(&Config->Container, Field, sizeof(Config->Container));
                Config->Present |= RDPIDD_HAVE_CONTAINER;
                break;

            default:
                return STATUS_INVALID_PARAMETER;
        }

        Remaining -= Field->Size;
        if (Remaining == 0)
            return STATUS_SUCCESS;

        if (Remaining < sizeof(*Field))
            return STATUS_BUFFER_TOO_SMALL;

        Field = (const RDPIDD_MONITOR_FIELD *)((const UCHAR *)Field + Field->Size);
    }
}

/* Fills DescriptionBits from the monitor description */
static
NTSTATUS
RdpIddReadDescriptionBits(
    _Inout_ PRDPIDD_CONFIG Config)
{
    if (Config->DescriptionType == IDDCX_MONITOR_DESCRIPTION_TYPE_EDID)
        return RdpIddEdidReadColorDepths(Config->Description, Config->DescriptionSize, &Config->DescriptionBits);

    if (Config->DescriptionType == IDDCX_MONITOR_DESCRIPTION_TYPE_DISPLAYID_AND_EDID)
    {
        /* DisplayID colorimetry blocks are not parsed yet, report plain 8 bit RGB */
        RtlZeroMemory(&Config->DescriptionBits, sizeof(Config->DescriptionBits));
        Config->DescriptionBits.Rgb = IDDCX_BITS_PER_COMPONENT_8;
        return STATUS_SUCCESS;
    }

    return STATUS_INVALID_PARAMETER;
}

/* Clamps values the remote side may send out of range */
static
VOID
RdpIddFixConfig(
    _Inout_ PRDPIDD_CONFIG Config)
{
    PRDPIDD_FIELD_PLACEMENT_DATA Placement = &Config->Placement;

    if (Config->Present & RDPIDD_HAVE_PLACEMENT)
    {
        if (Placement->Width < RDPIDD_MIN_RESOLUTION)
            Placement->Width = RDPIDD_MIN_RESOLUTION;

        if (Placement->Height < RDPIDD_MIN_RESOLUTION)
            Placement->Height = RDPIDD_MIN_RESOLUTION;

        switch (Placement->Orientation)
        {
            case 0:
            case 90:
            case 180:
            case 270:
                break;

            default:
                Placement->Orientation = 0;
                break;
        }

        if (Config->RefreshOverride != 0)
        {
            Placement->RefreshNumerator = Config->RefreshOverride;
            Placement->RefreshDenominator = 1;
        }
        else if (Placement->RefreshNumerator == 0 || Placement->RefreshDenominator == 0)
        {
            Placement->RefreshNumerator = RDPIDD_DEFAULT_REFRESH;
            Placement->RefreshDenominator = 1;
        }

        if (Placement->VSyncDivider == 0)
            Placement->VSyncDivider = 1;
    }

    if ((Config->Present & RDPIDD_HAVE_PHYSICAL) &&
        (Config->Physical.WidthMm == 0 || Config->Physical.HeightMm == 0))
    {
        Config->Physical.WidthMm = 0;
        Config->Physical.HeightMm = 0;
    }

    if ((Config->Present & RDPIDD_HAVE_SCALE) &&
        (Config->Scale.ScaleFactor < RDPIDD_MIN_SCALE || Config->Scale.ScaleFactor > RDPIDD_MAX_SCALE))
    {
        Config->Scale.ScaleFactor = RDPIDD_MIN_SCALE;
    }
}

static
NTSTATUS
RdpIddBuildConfig(
    _In_ PRDPIDD_ADAPTER Adapter,
    _In_ const RDPIDD_MONITOR_ENTRY *Entry,
    _Out_ PRDPIDD_CONFIG Config)
{
    static const UCHAR ZeroPrefix[12] = { 0 };
    NTSTATUS Status;

    RtlZeroMemory(Config, sizeof(*Config));
    Config->RefreshOverride = (Adapter->SessionKind != RDPIDD_SESSION_CONTAINER) ? Adapter->RefreshRate : 0;
    Config->PreferredIndex = MAXULONG;
    RtlCopyMemory(Config->MonitorId, Entry->MonitorId, sizeof(Config->MonitorId));

    if (RtlEqualMemory(Entry->MonitorId, ZeroPrefix, sizeof(ZeroPrefix)))
        RtlCopyMemory(&Config->PreferredIndex, &Entry->MonitorId[12], sizeof(Config->PreferredIndex));

    Status = RdpIddParseFields(Entry, Config);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Config->Present & RDPIDD_HAVE_DESCRIPTION)
    {
        Status = RdpIddReadDescriptionBits(Config);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    RdpIddFixConfig(Config);
    return STATUS_SUCCESS;
}

/* Fields the new config lacks are taken from the old one */
static
NTSTATUS
RdpIddMergeConfig(
    _Inout_ PRDPIDD_CONFIG Config,
    _In_ const RDPIDD_CONFIG *Old)
{
    ULONG Missing = Old->Present & ~Config->Present;

    if (Missing & RDPIDD_HAVE_MODES)
    {
        Config->Modes = (PRDPIDD_FIELD_MODE_DATA)HeapAlloc(GetProcessHeap(), 0, Old->ModeCount * sizeof(*Old->Modes));
        if (Config->Modes == NULL)
            return STATUS_NO_MEMORY;
        RtlCopyMemory(Config->Modes, Old->Modes, Old->ModeCount * sizeof(*Old->Modes));
        Config->ModeCount = Old->ModeCount;
    }

    if (Missing & RDPIDD_HAVE_PLACEMENT)
        Config->Placement = Old->Placement;

    if (Missing & RDPIDD_HAVE_SCALE)
        Config->Scale = Old->Scale;

    if (Missing & RDPIDD_HAVE_PHYSICAL)
        Config->Physical = Old->Physical;

    if (Missing & RDPIDD_HAVE_COLORIMETRY)
        Config->Colorimetry = Old->Colorimetry;

    if (Missing & RDPIDD_HAVE_SDR_WHITE)
        Config->SdrWhite = Old->SdrWhite;

    if (Missing & RDPIDD_HAVE_DESCRIPTION)
    {
        Config->Description = (PUCHAR)HeapAlloc(GetProcessHeap(), 0, Old->DescriptionSize);
        if (Config->Description == NULL)
            return STATUS_NO_MEMORY;
        RtlCopyMemory(Config->Description, Old->Description, Old->DescriptionSize);
        Config->DescriptionSize = Old->DescriptionSize;
        Config->DescriptionType = Old->DescriptionType;
    }

    if (Missing & RDPIDD_HAVE_CONTAINER)
        Config->Container = Old->Container;

    Config->Present |= Missing;
    return STATUS_SUCCESS;
}

/* Marks the path data a full desktop change has to resend */
static
VOID
RdpIddMarkPathUpdate(
    _Inout_ PRDPIDD_CONFIG Config)
{
    switch (Config->Placement.ColorMode)
    {
        case IDDCX_DISPLAYCONFIG_MONITOR_COLORMODE_SDR:
            Config->PathFlags |= IDDCX_DISPLAYCONFIGPATH2_FLAGS_MODE_VALID;
            break;

        case IDDCX_DISPLAYCONFIG_MONITOR_COLORMODE_SDRWCG:
        case IDDCX_DISPLAYCONFIG_MONITOR_COLORMODE_HDR10:
            if (Config->Present & RDPIDD_HAVE_COLORIMETRY)
                Config->PathFlags |= IDDCX_DISPLAYCONFIGPATH2_FLAGS_MONITOR_COLORIMETRY_VALID;
            if (Config->Present & RDPIDD_HAVE_SDR_WHITE)
                Config->PathFlags |= IDDCX_DISPLAYCONFIGPATH2_FLAGS_MONITOR_SDRWHITELEVEL_VALID;
            Config->PathFlags |= IDDCX_DISPLAYCONFIGPATH2_FLAGS_MODE_VALID;
            break;

        default:
            break;
    }
}

static
IDDCX_BITS_PER_COMPONENT
RdpIddBits(
    _In_ ULONG Bits)
{
    return (IDDCX_BITS_PER_COMPONENT)(Bits & 0x3F);
}

/* Turns a monitor config into the path handed to IddCx, consuming its path flags */
static
VOID
RdpIddBuildPath(
    _Inout_ PRDPIDD_MONITOR Monitor,
    _Out_ IDDCX_DISPLAYCONFIGPATH2 *Path)
{
    PRDPIDD_CONFIG Config = &Monitor->Config;
    const RDPIDD_FIELD_PLACEMENT_DATA *Placement = &Config->Placement;
    const RDPIDD_FIELD_COLORIMETRY_DATA *Color = &Config->Colorimetry;
    IDDCX_DISPLAYCONFIG_MONITOR_COLORIMETRY *Out = &Path->MonitorColorimetry;
    UINT Flags;

    RtlZeroMemory(Path, sizeof(*Path));
    Path->Size = sizeof(*Path);
    Path->MonitorObject = Monitor->MonitorObject;
    Path->Flags = (IDDCX_DISPLAYCONFIGPATH2_FLAGS)Config->PathFlags;
    Config->PathFlags = 0;

    if (Path->Flags & IDDCX_DISPLAYCONFIGPATH2_FLAGS_MODE_VALID)
    {
        Path->Mode.Position.x = Placement->Left;
        Path->Mode.Position.y = Placement->Top;
        Path->Mode.Resolution.cx = Placement->Width;
        Path->Mode.Resolution.cy = Placement->Height;

        Path->Mode.Rotation = DISPLAYCONFIG_ROTATION_IDENTITY;
        if (Placement->Flags & RDPIDD_PLACEMENT_HAS_ORIENTATION)
        {
            if (Placement->Orientation == 90)
                Path->Mode.Rotation = DISPLAYCONFIG_ROTATION_ROTATE90;
            else if (Placement->Orientation == 180)
                Path->Mode.Rotation = DISPLAYCONFIG_ROTATION_ROTATE180;
            else if (Placement->Orientation == 270)
                Path->Mode.Rotation = DISPLAYCONFIG_ROTATION_ROTATE270;
        }

        Path->Mode.RefreshRate.Numerator = Placement->RefreshNumerator;
        Path->Mode.RefreshRate.Denominator = Placement->RefreshDenominator;
        Path->Mode.VSyncFreqDivider = Placement->VSyncDivider;

        if (Placement->ColorMode >= IDDCX_DISPLAYCONFIG_MONITOR_COLORMODE_SDR &&
            Placement->ColorMode <= IDDCX_DISPLAYCONFIG_MONITOR_COLORMODE_HDR10)
        {
            Path->Mode.MonitorColorMode = (IDDCX_DISPLAYCONFIG_MONITOR_COLORMODE)Placement->ColorMode;
        }
    }

    if (Path->Flags & IDDCX_DISPLAYCONFIGPATH2_FLAGS_MONITOR_SCALE_FACTOR_VALID)
        Path->MonitorScaleFactor = Config->Scale.ScaleFactor;

    if (Path->Flags & IDDCX_DISPLAYCONFIGPATH2_FLAGS_MONITOR_PHYSICAL_SIZE_VALID)
    {
        Path->MonitorPhysicalSize.cx = Config->Physical.WidthMm;
        Path->MonitorPhysicalSize.cy = Config->Physical.HeightMm;
    }

    if (Path->Flags & IDDCX_DISPLAYCONFIGPATH2_FLAGS_MONITOR_COLORIMETRY_VALID)
    {
        Out->RedPoint.cx = Color->RedX;
        Out->RedPoint.cy = Color->RedY;
        Out->GreenPoint.cx = Color->GreenX;
        Out->GreenPoint.cy = Color->GreenY;
        Out->BluePoint.cx = Color->BlueX;
        Out->BluePoint.cy = Color->BlueY;
        Out->WhitePoint.cx = Color->WhiteX;
        Out->WhitePoint.cy = Color->WhiteY;
        Out->MinLuminance = Color->MinLuminance;
        Out->MaxLuminance = Color->MaxLuminance;
        Out->MaxFullFrameLuminance = Color->MaxFullFrameLuminance;
        Out->BitsPerComponent.Rgb = RdpIddBits(Color->BitsRgb);
        Out->BitsPerComponent.YCbCr444 = RdpIddBits(Color->BitsYCbCr444);
        Out->BitsPerComponent.YCbCr422 = RdpIddBits(Color->BitsYCbCr422);
        Out->BitsPerComponent.YCbCr420 = RdpIddBits(Color->BitsYCbCr420);

        Flags = Color->Flags & (IDDCX_DISPLAYCONFIG_MONITOR_COLORIMETRY_FLAGS_BT2020YCC |
                                IDDCX_DISPLAYCONFIG_MONITOR_COLORIMETRY_FLAGS_BT2020RGB |
                                IDDCX_DISPLAYCONFIG_MONITOR_COLORIMETRY_FLAGS_ST2084);
        Out->Flags = (IDDCX_DISPLAYCONFIG_MONITOR_COLORIMETRY_FLAGS)Flags;
    }

    if (Path->Flags & IDDCX_DISPLAYCONFIGPATH2_FLAGS_MONITOR_SDRWHITELEVEL_VALID)
        Path->MonitorSdrWhiteLevel = Config->SdrWhite.Value;
}

/**
 * @brief
 * Hands the paths to IddCx, retrying errors that may clear up.
 */
static
NTSTATUS
RdpIddCommitPaths(
    _In_ PRDPIDD_ADAPTER Adapter,
    _In_reads_(Count) IDDCX_DISPLAYCONFIGPATH2 *Paths,
    _In_ ULONG Count)
{
    IDARG_IN_ADAPTERDISPLAYCONFIGUPDATE2 In;
    NTSTATUS Status;
    ULONG Attempt;

    In.PathCount = Count;
    In.pPaths = Paths;

    for (Attempt = 1; Attempt <= RDPIDD_CONFIG_RETRIES; Attempt++)
    {
        Status = RdpIddStatusFromHr(IddCxAdapterDisplayConfigUpdate2(Adapter->AdapterObject, &In));
        if (NT_SUCCESS(Status))
        {
            DPRINT1("RdpIdd: display config of %lu paths applied on attempt %lu\n", Count, Attempt);
            return STATUS_SUCCESS;
        }

        if (Status == RDPIDD_STATUS_PATH_IN_TOPOLOGY ||
            Status == RDPIDD_STATUS_PATH_NOT_IN_USE ||
            Status == STATUS_INVALID_PARAMETER)
        {
            DPRINT1("RdpIdd: display config update failed (0x%08lx)\n", Status);
            return Status;
        }

        DPRINT1("RdpIdd: display config attempt %lu failed (0x%08lx)\n", Attempt, Status);
        if (Attempt < RDPIDD_CONFIG_RETRIES)
            Sleep(Attempt * 1000);
    }

    RdpIddAdapterReportCritical(Adapter, 1, 1);
    return STATUS_SUCCESS;
}

static
NTSTATUS
RdpIddUpdateDisplayConfig(
    _In_ PRDPIDD_ADAPTER Adapter,
    _In_reads_(Count) PRDPIDD_MONITOR *Monitors,
    _In_ ULONG Count)
{
    IDDCX_DISPLAYCONFIGPATH2 *Paths;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Index;

    if (Count == 0)
        return STATUS_SUCCESS;

    Paths = (IDDCX_DISPLAYCONFIGPATH2 *)HeapAlloc(GetProcessHeap(), 0, Count * sizeof(*Paths));
    if (Paths == NULL)
        return STATUS_NO_MEMORY;

    for (Index = 0; Index < Count; Index++)
    {
        EnterCriticalSection(&Monitors[Index]->Lock);
        RdpIddBuildPath(Monitors[Index], &Paths[Index]);
        LeaveCriticalSection(&Monitors[Index]->Lock);
    }

    if (!Adapter->ConsoleMode)
        Status = RdpIddCommitPaths(Adapter, Paths, Count);

    HeapFree(GetProcessHeap(), 0, Paths);
    return Status;
}

static
NTSTATUS
RdpIddUpdateModes(
    _Inout_ PRDPIDD_MONITOR Monitor)
{
    IDARG_IN_UPDATEMODES2 In;
    NTSTATUS Status;

    Status = RdpIddMonitorBuildTargetModes(Monitor);
    if (!NT_SUCCESS(Status))
        return Status;

    In.Reason = IDDCX_UPDATE_REASON_OTHER;
    In.TargetModeCount = Monitor->TargetModeCount;
    In.pTargetModes = Monitor->TargetModes;

    Status = IddCxMonitorUpdateModes2(Monitor->MonitorObject, &In);
    if (!NT_SUCCESS(Status))
        DPRINT1("RdpIdd: IddCxMonitorUpdateModes2 failed (0x%08lx)\n", Status);

    return Status;
}

static
VOID
RdpIddSetDesktop(
    _Inout_ PRDPIDD_ADAPTER Adapter)
{
    const RDPIDD_FIELD_PLACEMENT_DATA *Placement;
    RECT Desktop = { 0, 0, 0, 0 };
    ULONG Index;

    for (Index = 0; Index < RDPIDD_MAX_MONITORS; Index++)
    {
        if (Adapter->Monitors[Index] == NULL)
            continue;

        Placement = &Adapter->Monitors[Index]->Config.Placement;
        Desktop.left = min(Desktop.left, Placement->Left);
        Desktop.top = min(Desktop.top, Placement->Top);
        Desktop.right = max(Desktop.right, (LONG)(Placement->Left + Placement->Width));
        Desktop.bottom = max(Desktop.bottom, (LONG)(Placement->Top + Placement->Height));

        RdpIddMarkPathUpdate(&Adapter->Monitors[Index]->Config);
    }

    Adapter->Desktop = Desktop;
    DPRINT1("RdpIdd: virtual desktop (%ld,%ld)-(%ld,%ld)\n",
            Desktop.left, Desktop.top, Desktop.right, Desktop.bottom);
}

/**
 * @brief
 * Applies changed configs to their monitors and pushes the display config to IddCx.
 */
static
NTSTATUS
RdpIddUpdateMonitors(
    _Inout_ PRDPIDD_ADAPTER Adapter,
    _Inout_ PRDPIDD_LAYOUT Layout,
    _In_ BOOLEAN DesktopChanging)
{
    PRDPIDD_MONITOR Changed[RDPIDD_MAX_MONITORS];
    PRDPIDD_LAYOUT_ENTRY Entry;
    PRDPIDD_MONITOR Monitor;
    RDPIDD_CONFIG Old;
    ULONG ChangedCount = 0;
    ULONG Index;
    ULONG Slot;
    NTSTATUS Status;

    for (Index = 0; Index < Layout->Count; Index++)
    {
        Entry = &Layout->Entries[Index];
        if (Entry->Action == RDPIDD_MONITOR_REMOVE)
            continue;

        Monitor = RdpIddFindMonitor(Adapter, Entry->Config.MonitorId);
        if (Monitor == NULL)
            return RdpIddStatusFromHr(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));

        /* A monitor added by this request already holds this config */
        if (Entry->Action == RDPIDD_MONITOR_UPDATE)
        {
            Status = RdpIddMergeConfig(&Entry->Config, &Monitor->Config);
            if (!NT_SUCCESS(Status))
                return Status;

            EnterCriticalSection(&Monitor->Lock);
            Old = Monitor->Config;
            Monitor->Config = Entry->Config;
            LeaveCriticalSection(&Monitor->Lock);

            RtlZeroMemory(&Entry->Config, sizeof(Entry->Config));
            RdpIddConfigFree(&Old);
        }

        if (DesktopChanging)
        {
            if (Monitor->Config.Placement.Flags & RDPIDD_PLACEMENT_MODES_CHANGED)
                RdpIddUpdateModes(Monitor);
        }
        else
        {
            for (Slot = 0; Slot < ChangedCount; Slot++)
            {
                if (Changed[Slot] == Monitor)
                    break;
            }

            if (Slot == ChangedCount && ChangedCount < RDPIDD_MAX_MONITORS)
                Changed[ChangedCount++] = Monitor;
        }
    }

    if (DesktopChanging)
    {
        RdpIddSetDesktop(Adapter);

        for (Index = 0; Index < RDPIDD_MAX_MONITORS; Index++)
        {
            if (Adapter->Monitors[Index] != NULL)
                Changed[ChangedCount++] = Adapter->Monitors[Index];
        }
    }

    Status = RdpIddUpdateDisplayConfig(Adapter, Changed, ChangedCount);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Seam: the encoding processor would pick up the new monitor set here */
    DPRINT1("RdpIdd: %lu monitors updated for the encoder\n", ChangedCount);
    return STATUS_SUCCESS;
}

static
NTSTATUS
RdpIddAddMonitors(
    _Inout_ PRDPIDD_ADAPTER Adapter,
    _Inout_ PRDPIDD_LAYOUT Layout)
{
    PRDPIDD_MONITOR Monitor;
    ULONG Adds = 0;
    ULONG Index;
    NTSTATUS Status;

    for (Index = 0; Index < Layout->Count; Index++)
    {
        if (Layout->Entries[Index].Action == RDPIDD_MONITOR_ADD)
            Adds++;
    }

    if (Adds > Adapter->FreeConnectorCount)
        return RdpIddStatusFromHr(E_UNEXPECTED);

    for (Index = 0; Index < Layout->Count; Index++)
    {
        if (Layout->Entries[Index].Action != RDPIDD_MONITOR_ADD)
            continue;

        Status = RdpIddMonitorCreate(Adapter, &Layout->Entries[Index].Config, &Monitor);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Handles RDPIDD_CMD_SET_MONITORS, the client's monitor layout.
 */
NTSTATUS
RdpIddSetMonitors(
    _In_ PRDPIDD_ADAPTER Adapter,
    _In_ PRDPIDD_IO Io)
{
    PRDPIDD_SET_MONITORS_REQUEST Request = (PRDPIDD_SET_MONITORS_REQUEST)Io->Input;
    PRDPIDD_SET_MONITORS_REPLY Reply;
    const RDPIDD_MONITOR_ENTRY *Entry;
    PRDPIDD_LAYOUT_ENTRY Parsed;
    PRDPIDD_MONITOR Monitor;
    RDPIDD_LAYOUT Layout;
    BOOLEAN Incremental;
    BOOLEAN DesktopChanging = FALSE;
    ULONG Remaining;
    ULONG Index;
    NTSTATUS Status;

    if (Io->InputLength < sizeof(*Request) || Io->InputLength < Request->Header.Size)
        return STATUS_BUFFER_TOO_SMALL;

    if (Io->OutputLength != 0 && Io->OutputLength < sizeof(*Reply))
        return STATUS_BUFFER_TOO_SMALL;

    Io->Information = Io->OutputLength ? sizeof(*Reply) : 0;

    if (Request->Header.Size < sizeof(*Request) + sizeof(*Entry))
        return STATUS_BUFFER_TOO_SMALL;

    RtlZeroMemory(&Layout, sizeof(Layout));
    Incremental = (Request->LayoutKind == RDPIDD_LAYOUT_CHANGES);
    Remaining = Request->Header.Size - sizeof(*Request);
    Entry = (const RDPIDD_MONITOR_ENTRY *)(Request + 1);

    while (Remaining != 0)
    {
        if (Remaining < sizeof(*Entry) || Entry->Size < sizeof(*Entry) || Entry->Size > Remaining)
        {
            Status = STATUS_BUFFER_TOO_SMALL;
            goto Exit;
        }

        Parsed = RdpIddLayoutAppend(&Layout);
        if (Parsed == NULL)
        {
            Status = STATUS_NO_MEMORY;
            goto Exit;
        }

        Parsed->Action = Entry->Action;
        Status = RdpIddBuildConfig(Adapter, Entry, &Parsed->Config);
        if (!NT_SUCCESS(Status))
            goto Exit;

        switch (Entry->Action)
        {
            case RDPIDD_MONITOR_ADD:
                if (Incremental && RdpIddFindMonitor(Adapter, Entry->MonitorId) != NULL)
                {
                    Status = RdpIddStatusFromHr(E_UNEXPECTED);
                    goto Exit;
                }
                DesktopChanging = TRUE;
                break;

            case RDPIDD_MONITOR_UPDATE:
                if (!Incremental)
                {
                    Status = RdpIddStatusFromHr(E_UNEXPECTED);
                    goto Exit;
                }
                if (RdpIddFindMonitor(Adapter, Entry->MonitorId) == NULL)
                {
                    Status = RdpIddStatusFromHr(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
                    goto Exit;
                }
                if (Parsed->Config.Present & RDPIDD_HAVE_PLACEMENT)
                    DesktopChanging = TRUE;
                break;

            case RDPIDD_MONITOR_REMOVE:
                if (!Incremental)
                {
                    Status = RdpIddStatusFromHr(E_UNEXPECTED);
                    goto Exit;
                }
                if (RdpIddFindMonitor(Adapter, Entry->MonitorId) == NULL)
                {
                    Status = RdpIddStatusFromHr(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
                    goto Exit;
                }
                DesktopChanging = TRUE;
                break;

            default:
                Status = STATUS_INVALID_PARAMETER;
                goto Exit;
        }

        Remaining -= Entry->Size;
        Entry = (const RDPIDD_MONITOR_ENTRY *)((const UCHAR *)Entry + Entry->Size);
    }

    DPRINT1("RdpIdd: layout kind %lu with %lu entries\n", Request->LayoutKind, Layout.Count);

    if (Request->LayoutKind == RDPIDD_LAYOUT_FULL)
    {
        RdpIddRemoveAllMonitors(Adapter);

        if (Request->RenderAdapter.LowPart != 0 || Request->RenderAdapter.HighPart != 0)
        {
            Adapter->RenderLuid = Request->RenderAdapter;
            RdpIddAdapterSetRenderAdapter(Adapter);
        }
    }
    else if (Request->LayoutKind == RDPIDD_LAYOUT_CHANGES)
    {
        for (Index = 0; Index < Layout.Count; Index++)
        {
            if (Layout.Entries[Index].Action != RDPIDD_MONITOR_REMOVE)
                continue;

            Monitor = RdpIddFindMonitor(Adapter, Layout.Entries[Index].Config.MonitorId);
            if (Monitor != NULL)
                RdpIddMonitorRemove(Monitor);
        }
    }
    else
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    Status = RdpIddAddMonitors(Adapter, &Layout);
    if (!NT_SUCCESS(Status))
        goto Exit;

    Status = RdpIddUpdateMonitors(Adapter, &Layout, DesktopChanging);
    if (!NT_SUCCESS(Status))
        goto Exit;

    if (Io->OutputLength != 0)
    {
        Reply = (PRDPIDD_SET_MONITORS_REPLY)Io->Output;
        Reply->Size = sizeof(*Reply);
        Reply->Desktop = Adapter->Desktop;
    }

Exit:
    RdpIddLayoutFree(&Layout);
    return Status;
}

VOID
RdpIddRemoveAllMonitors(
    _In_ PRDPIDD_ADAPTER Adapter)
{
    ULONG Index;

    for (Index = 0; Index < RDPIDD_MAX_MONITORS; Index++)
    {
        if (Adapter->Monitors[Index] != NULL)
            RdpIddMonitorRemove(Adapter->Monitors[Index]);
    }
}
