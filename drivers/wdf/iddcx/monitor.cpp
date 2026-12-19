/*
 * PROJECT:     ReactOS Indirect Display Driver Class Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Monitor objects, mode collection and connect messages
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "iddcxp.h"

/* Signal limits with the raised refresh rate ceilings */
#define IDD_MIN_PIXEL_RATE 1000000ULL
#define IDD_MAX_PIXEL_RATE 20000000000ULL
#define IDD_MIN_HSYNC_HZ 1000ULL
#define IDD_MAX_HSYNC_HZ 25000000ULL
#define IDD_MIN_VSYNC_HZ 5ULL
#define IDD_MAX_VSYNC_HZ 5000ULL

#define IDD_VIDEO_STANDARD_OTHER 255
#define IDD_VIDEO_STANDARD_LAST 31

C_ASSERT(sizeof(IDD_USER_MODE) == 72);
C_ASSERT(sizeof(IDD_USER_MONITOR_CONNECT) == 88);
C_ASSERT(sizeof(IDD_USER_MONITOR_DISCONNECT) == 12);
C_ASSERT(sizeof(IDD_USER_TARGET_INFO) == 20);

static
PVOID
IddAlloc(
    _In_ SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

static
VOID
IddFree(
    _In_opt_ PVOID Buffer)
{
    if (Buffer != NULL)
        HeapFree(GetProcessHeap(), 0, Buffer);
}

static
ULONG
IddPackBitsPerComponent(
    _In_ const IDDCX_WIRE_BITS_PER_COMPONENT *Bpc)
{
    ULONG Packed;

    Packed = (ULONG)Bpc->Rgb & 0x3F;
    Packed |= ((ULONG)Bpc->YCbCr444 & 0x3F) << 6;
    Packed |= ((ULONG)Bpc->YCbCr422 & 0x3F) << 12;
    Packed |= ((ULONG)Bpc->YCbCr420 & 0x3F) << 18;
    return Packed << 2;
}

static
VOID
IddSetDefaultBitsPerComponent(
    _Out_ IDDCX_WIRE_BITS_PER_COMPONENT *Bpc)
{
    Bpc->Rgb = IDDCX_BITS_PER_COMPONENT_8;
    Bpc->YCbCr444 = IDDCX_BITS_PER_COMPONENT_NONE;
    Bpc->YCbCr422 = IDDCX_BITS_PER_COMPONENT_NONE;
    Bpc->YCbCr420 = IDDCX_BITS_PER_COMPONENT_NONE;
}

static
BOOLEAN
IddIsRateInRange(
    _In_ const DISPLAYCONFIG_RATIONAL *Rate,
    _In_ ULONGLONG Low,
    _In_ ULONGLONG High)
{
    ULONGLONG Numerator = Rate->Numerator;
    ULONGLONG Denominator = Rate->Denominator;

    return Numerator >= Low * Denominator && Numerator <= High * Denominator;
}

/**
 * @brief
 * Checks one video signal the client reported. Monitor modes must not set a
 * vsync divider, target modes must.
 */
static
NTSTATUS
IddValidateSignalInfo(
    _In_ const DISPLAYCONFIG_VIDEO_SIGNAL_INFO *Signal,
    _In_ BOOLEAN MonitorMode,
    _In_ BOOLEAN RemoteAdapter)
{
    ULONG Standard;
    ULONG Divider;

    if (Signal->pixelRate < IDD_MIN_PIXEL_RATE || Signal->pixelRate > IDD_MAX_PIXEL_RATE)
        return STATUS_INVALID_PARAMETER;

    if (!IddIsRateInRange(&Signal->hSyncFreq, IDD_MIN_HSYNC_HZ, IDD_MAX_HSYNC_HZ) ||
        !IddIsRateInRange(&Signal->vSyncFreq, IDD_MIN_VSYNC_HZ, IDD_MAX_VSYNC_HZ))
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (Signal->AdditionalSignalInfo.reserved != 0)
        return STATUS_INVALID_PARAMETER;

    Divider = Signal->AdditionalSignalInfo.vSyncFreqDivider;
    if (MonitorMode ? (Divider != 0) : (Divider == 0))
        return STATUS_INVALID_PARAMETER;

    if (Signal->scanLineOrdering == DISPLAYCONFIG_SCANLINE_ORDERING_UNSPECIFIED ||
        Signal->scanLineOrdering > DISPLAYCONFIG_SCANLINE_ORDERING_INTERLACED_LOWERFIELDFIRST)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (!MonitorMode && RemoteAdapter &&
        Signal->scanLineOrdering != DISPLAYCONFIG_SCANLINE_ORDERING_PROGRESSIVE)
    {
        IDD_ERROR("IddCx: remote adapter target modes must be progressive\n");
        return STATUS_INVALID_PARAMETER;
    }

    Standard = Signal->AdditionalSignalInfo.videoStandard;
    if ((Standard == 0 || Standard > IDD_VIDEO_STANDARD_LAST) && Standard != IDD_VIDEO_STANDARD_OTHER)
        return STATUS_INVALID_PARAMETER;

    return STATUS_SUCCESS;
}

static
NTSTATUS
IddValidateBitsPerComponent(
    _In_ const IDDCX_WIRE_BITS_PER_COMPONENT *Bpc,
    _In_ BOOLEAN CanProcessFp16)
{
    ULONG Combined = (ULONG)Bpc->Rgb | (ULONG)Bpc->YCbCr444 | (ULONG)Bpc->YCbCr422 | (ULONG)Bpc->YCbCr420;

    if ((Combined & ~0x3FUL) != 0 || Combined == 0)
        return STATUS_INVALID_PARAMETER;

    if (!CanProcessFp16 &&
        (Bpc->Rgb != IDDCX_BITS_PER_COMPONENT_8 ||
         Bpc->YCbCr444 != IDDCX_BITS_PER_COMPONENT_NONE ||
         Bpc->YCbCr422 != IDDCX_BITS_PER_COMPONENT_NONE ||
         Bpc->YCbCr420 != IDDCX_BITS_PER_COMPONENT_NONE))
    {
        IDD_ERROR("IddCx: wire formats other than 8 bit RGB need FP16 support\n");
        return STATUS_INVALID_PARAMETER;
    }

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Walks DisplayID sections from the start of a blob.
 *
 * @return TRUE when the blob is exactly one complete DisplayID structure.
 * ValidBytes receives the length of the sections that checked out.
 */
static
BOOLEAN
IddScanDisplayId(
    _In_reads_bytes_opt_(Size) const UCHAR *Data,
    _In_ ULONG Size,
    _Out_ PULONG ValidBytes)
{
    ULONG Offset = 0;
    ULONG Sections = 0;
    ULONG Extensions = 0;
    UCHAR ProductType = 0;

    *ValidBytes = 0;
    if (Data == NULL || Size == 0)
        return FALSE;

    while (Size - Offset > 3)
    {
        const UCHAR *Section = Data + Offset;
        ULONG Remaining = Size - Offset;
        ULONG Payload = Section[1];
        ULONG SectionSize = Payload + 5;
        UCHAR Type = Section[2] & 0x0F;
        UCHAR Version = Section[0] >> 4;
        UCHAR Sum = 0;
        ULONG i;

        if (SectionSize > Remaining)
            return FALSE;

        if ((Version != 1 && Version != 2) || (Type == 0 && Section[3] != 0) || Payload > 0xFB)
            return FALSE;

        for (i = 0; i < SectionSize; i++)
            Sum += Section[i];
        if (Sum != 0)
            return FALSE;

        if (Sections == 0)
        {
            Extensions = Section[3];
            ProductType = Type;
        }
        else if (Type != 0 && Type != ProductType)
        {
            return FALSE;
        }

        Sections++;
        Offset += SectionSize;
        *ValidBytes = Offset;
    }

    return Sections == Extensions + 1;
}

static
NTSTATUS
IddGetPhysicalSize(
    _In_ PIDD_MONITOR Monitor)
{
    const IDD_CX_CLIENT_CONFIG *Config = &Monitor->Adapter->Device->Config;
    IDARG_OUT_MONITORGETPHYSICALSIZE Size;
    NTSTATUS Status;

    if (Config->EvtIddCxMonitorGetPhysicalSize == NULL)
        return STATUS_SUCCESS;

    RtlZeroMemory(&Size, sizeof(Size));
    Status = Config->EvtIddCxMonitorGetPhysicalSize(Monitor->Object, &Size);
    if (!NT_SUCCESS(Status))
    {
        IDD_ERROR("IddCx: monitor %p GetPhysicalSize failed 0x%lx\n", Monitor, Status);
        return Status;
    }

    if ((Size.PhysicalWidth == 0) != (Size.PhysicalHeight == 0))
        return STATUS_INVALID_PARAMETER;

    Monitor->PhysicalWidth = Size.PhysicalWidth;
    Monitor->PhysicalHeight = Size.PhysicalHeight;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Takes V1 monitor modes from the client and stores them as MODE2 entries
 * with 8 bit RGB on the wire.
 */
static
NTSTATUS
IddStoreMonitorModesV1(
    _In_ PIDD_MONITOR Monitor,
    _In_reads_(Count) const IDDCX_MONITOR_MODE *Modes,
    _In_ ULONG Count)
{
    IDDCX_MONITOR_MODE2 *Converted;
    ULONG i;

    Converted = (IDDCX_MONITOR_MODE2 *)IddAlloc(Count * sizeof(*Converted));
    if (Converted == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    for (i = 0; i < Count; i++)
    {
        Converted[i].Size = sizeof(Converted[i]);
        Converted[i].Origin = Modes[i].Origin;
        Converted[i].MonitorVideoSignalInfo = Modes[i].MonitorVideoSignalInfo;
        IddSetDefaultBitsPerComponent(&Converted[i].BitsPerComponent);
    }

    Monitor->MonitorModes = Converted;
    Monitor->MonitorModeCount = Count;
    return STATUS_SUCCESS;
}

static
NTSTATUS
IddParseDescription(
    _In_ PIDD_MONITOR Monitor,
    _In_ const IDDCX_MONITOR_DESCRIPTION *Description)
{
    const IDD_CX_CLIENT_CONFIG *Config = &Monitor->Adapter->Device->Config;
    IDARG_OUT_PARSEMONITORDESCRIPTION Out;
    IDDCX_MONITOR_MODE *ModesV1;
    ULONG Count;
    NTSTATUS Status;

    if (Config->EvtIddCxParseMonitorDescription2 != NULL)
    {
        IDARG_IN_PARSEMONITORDESCRIPTION2 In;
        IDDCX_MONITOR_MODE2 *Modes;

        RtlZeroMemory(&In, sizeof(In));
        RtlZeroMemory(&Out, sizeof(Out));
        In.MonitorDescription = *Description;
        Status = Config->EvtIddCxParseMonitorDescription2(&In, &Out);
        if (!NT_SUCCESS(Status))
            return Status;

        Count = Out.MonitorModeBufferOutputCount;
        if (Count == 0)
        {
            IDD_ERROR("IddCx: ParseMonitorDescription2 returned no modes\n");
            return STATUS_INVALID_PARAMETER;
        }

        Modes = (IDDCX_MONITOR_MODE2 *)IddAlloc(Count * sizeof(*Modes));
        if (Modes == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        In.MonitorModeBufferInputCount = Count;
        In.pMonitorModes = Modes;
        Status = Config->EvtIddCxParseMonitorDescription2(&In, &Out);
        if (!NT_SUCCESS(Status) || Out.MonitorModeBufferOutputCount > Count)
        {
            IddFree(Modes);
            return NT_SUCCESS(Status) ? STATUS_INVALID_PARAMETER : Status;
        }

        Monitor->MonitorModes = Modes;
        Monitor->MonitorModeCount = Out.MonitorModeBufferOutputCount;
        Monitor->PreferredMonitorMode = Out.PreferredMonitorModeIdx;
        return STATUS_SUCCESS;
    }

    IDARG_IN_PARSEMONITORDESCRIPTION In;

    RtlZeroMemory(&In, sizeof(In));
    RtlZeroMemory(&Out, sizeof(Out));
    In.MonitorDescription = *Description;
    Status = Config->EvtIddCxParseMonitorDescription(&In, &Out);
    if (!NT_SUCCESS(Status))
        return Status;

    Count = Out.MonitorModeBufferOutputCount;
    if (Count == 0)
    {
        IDD_ERROR("IddCx: ParseMonitorDescription returned no modes\n");
        return STATUS_INVALID_PARAMETER;
    }

    ModesV1 = (IDDCX_MONITOR_MODE *)IddAlloc(Count * sizeof(*ModesV1));
    if (ModesV1 == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    In.MonitorModeBufferInputCount = Count;
    In.pMonitorModes = ModesV1;
    Status = Config->EvtIddCxParseMonitorDescription(&In, &Out);
    if (NT_SUCCESS(Status) && Out.MonitorModeBufferOutputCount > Count)
        Status = STATUS_INVALID_PARAMETER;

    if (NT_SUCCESS(Status))
    {
        Status = IddStoreMonitorModesV1(Monitor, ModesV1, Out.MonitorModeBufferOutputCount);
        if (NT_SUCCESS(Status))
            Monitor->PreferredMonitorMode = Out.PreferredMonitorModeIdx;
    }

    IddFree(ModesV1);
    return Status;
}

static
NTSTATUS
IddGetDefaultModes(
    _In_ PIDD_MONITOR Monitor)
{
    const IDD_CX_CLIENT_CONFIG *Config = &Monitor->Adapter->Device->Config;
    IDARG_IN_GETDEFAULTDESCRIPTIONMODES In;
    IDARG_OUT_GETDEFAULTDESCRIPTIONMODES Out;
    IDDCX_MONITOR_MODE *Modes;
    ULONG Count;
    NTSTATUS Status;

    RtlZeroMemory(&In, sizeof(In));
    RtlZeroMemory(&Out, sizeof(Out));
    Status = Config->EvtIddCxMonitorGetDefaultDescriptionModes(Monitor->Object, &In, &Out);
    if (!NT_SUCCESS(Status))
        return Status;

    Count = Out.DefaultMonitorModeBufferOutputCount;
    if (Count == 0)
    {
        IDD_ERROR("IddCx: GetDefaultDescriptionModes returned no modes\n");
        return STATUS_INVALID_PARAMETER;
    }

    Modes = (IDDCX_MONITOR_MODE *)IddAlloc(Count * sizeof(*Modes));
    if (Modes == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    In.DefaultMonitorModeBufferInputCount = Count;
    In.pDefaultMonitorModes = Modes;
    Status = Config->EvtIddCxMonitorGetDefaultDescriptionModes(Monitor->Object, &In, &Out);
    if (NT_SUCCESS(Status) && Out.DefaultMonitorModeBufferOutputCount > Count)
        Status = STATUS_INVALID_PARAMETER;

    if (NT_SUCCESS(Status))
    {
        Status = IddStoreMonitorModesV1(Monitor, Modes, Out.DefaultMonitorModeBufferOutputCount);
        if (NT_SUCCESS(Status))
            Monitor->PreferredMonitorMode = Out.PreferredMonitorModeIdx;
    }

    IddFree(Modes);
    return Status;
}

static
NTSTATUS
IddQueryMonitorModes(
    _In_ PIDD_MONITOR Monitor)
{
    IDDCX_MONITOR_DESCRIPTION Description;
    NTSTATUS Status;

    Monitor->PreferredMonitorMode = NO_PREFERRED_MODE;

    if (Monitor->DescriptionSize != 0)
    {
        Description.Size = sizeof(Description);
        Description.Type = Monitor->DescriptionType;
        Description.DataSize = Monitor->DescriptionSize;
        Description.pData = Monitor->Description;
        return IddParseDescription(Monitor, &Description);
    }

    Status = IddGetDefaultModes(Monitor);
    if (!NT_SUCCESS(Status))
        return Status;

    return IddGetPhysicalSize(Monitor);
}

static
NTSTATUS
IddQueryTargetModes(
    _In_ PIDD_MONITOR Monitor)
{
    const IDD_CX_CLIENT_CONFIG *Config = &Monitor->Adapter->Device->Config;
    IDDCX_MONITOR_DESCRIPTION Description;
    IDARG_OUT_QUERYTARGETMODES Out;
    IDDCX_TARGET_MODE2 *Modes;
    IDDCX_TARGET_MODE *ModesV1;
    ULONG Count;
    ULONG i;
    NTSTATUS Status;

    Description.Size = sizeof(Description);
    Description.Type = Monitor->DescriptionType;
    Description.DataSize = Monitor->DescriptionSize;
    Description.pData = Monitor->Description;

    if (Config->EvtIddCxMonitorQueryTargetModes2 != NULL)
    {
        IDARG_IN_QUERYTARGETMODES2 In;

        RtlZeroMemory(&In, sizeof(In));
        RtlZeroMemory(&Out, sizeof(Out));
        In.MonitorDescription = Description;
        Status = Config->EvtIddCxMonitorQueryTargetModes2(Monitor->Object, &In, &Out);
        if (!NT_SUCCESS(Status))
            return Status;

        Count = Out.TargetModeBufferOutputCount;
        if (Count == 0)
            return STATUS_INVALID_PARAMETER;

        Modes = (IDDCX_TARGET_MODE2 *)IddAlloc(Count * sizeof(*Modes));
        if (Modes == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        In.TargetModeBufferInputCount = Count;
        In.pTargetModes = Modes;
        Status = Config->EvtIddCxMonitorQueryTargetModes2(Monitor->Object, &In, &Out);
        if (!NT_SUCCESS(Status) || Out.TargetModeBufferOutputCount > Count)
        {
            IddFree(Modes);
            return NT_SUCCESS(Status) ? STATUS_INVALID_PARAMETER : Status;
        }

        Monitor->TargetModes = Modes;
        Monitor->TargetModeCount = Out.TargetModeBufferOutputCount;
        return STATUS_SUCCESS;
    }

    IDARG_IN_QUERYTARGETMODES In;

    RtlZeroMemory(&In, sizeof(In));
    RtlZeroMemory(&Out, sizeof(Out));
    In.MonitorDescription = Description;
    Status = Config->EvtIddCxMonitorQueryTargetModes(Monitor->Object, &In, &Out);
    if (!NT_SUCCESS(Status))
        return Status;

    Count = Out.TargetModeBufferOutputCount;
    if (Count == 0)
        return STATUS_INVALID_PARAMETER;

    ModesV1 = (IDDCX_TARGET_MODE *)IddAlloc(Count * sizeof(*ModesV1));
    Modes = (IDDCX_TARGET_MODE2 *)IddAlloc(Count * sizeof(*Modes));
    if (ModesV1 == NULL || Modes == NULL)
    {
        IddFree(ModesV1);
        IddFree(Modes);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    In.TargetModeBufferInputCount = Count;
    In.pTargetModes = ModesV1;
    Status = Config->EvtIddCxMonitorQueryTargetModes(Monitor->Object, &In, &Out);
    if (NT_SUCCESS(Status) && Out.TargetModeBufferOutputCount > Count)
        Status = STATUS_INVALID_PARAMETER;

    if (!NT_SUCCESS(Status))
    {
        IddFree(ModesV1);
        IddFree(Modes);
        return Status;
    }

    Count = Out.TargetModeBufferOutputCount;
    for (i = 0; i < Count; i++)
    {
        Modes[i].Size = sizeof(Modes[i]);
        Modes[i].TargetVideoSignalInfo = ModesV1[i].TargetVideoSignalInfo;
        Modes[i].RequiredBandwidth = ModesV1[i].RequiredBandwidth;
        IddSetDefaultBitsPerComponent(&Modes[i].BitsPerComponent);
    }

    IddFree(ModesV1);
    Monitor->TargetModes = Modes;
    Monitor->TargetModeCount = Count;
    return STATUS_SUCCESS;
}

static
VOID
IddFillUserMode(
    _Out_ PIDD_USER_MODE Mode,
    _In_ const DISPLAYCONFIG_VIDEO_SIGNAL_INFO *Signal,
    _In_ const IDDCX_WIRE_BITS_PER_COMPONENT *Bpc)
{
    RtlZeroMemory(Mode, sizeof(*Mode));
    Mode->TotalSize = Signal->totalSize;
    Mode->ActiveSize = Signal->activeSize;
    Mode->VSyncFreq = Signal->vSyncFreq;
    Mode->HSyncFreq = Signal->hSyncFreq;
    Mode->PixelRate = Signal->pixelRate;
    Mode->VSyncFreqDivider = Signal->AdditionalSignalInfo.vSyncFreqDivider;
    Mode->PackedBitsPerComponent = IddPackBitsPerComponent(Bpc);
}

/**
 * @brief
 * Builds the mode list dxgkrnl gets on connect: monitor modes first, then
 * target modes. Mode queries run once per monitor and are cached.
 */
static
NTSTATUS
IddCollateModes(
    _In_ PIDD_MONITOR Monitor,
    _Outptr_result_buffer_(*Count) PIDD_USER_MODE *Modes,
    _Out_ PULONG Count)
{
    PIDD_ADAPTER Adapter = Monitor->Adapter;
    BOOLEAN Remote = (Adapter->Flags & IDDCX_ADAPTER_FLAGS_REMOTE_SESSION_DRIVER) != 0;
    BOOLEAN Fp16 = (Adapter->Flags & IDDCX_ADAPTER_FLAGS_CAN_PROCESS_FP16) != 0;
    BOOLEAN MonitorModes = !(Adapter->Flags & IDDCX_ADAPTER_FLAGS_REMOTE_ALL_TARGET_MODES_MONITOR_COMPATIBLE);
    PIDD_USER_MODE List;
    ULONG Total;
    ULONG Next = 0;
    ULONG i;
    NTSTATUS Status;

    *Modes = NULL;
    *Count = 0;

    if (MonitorModes && Monitor->MonitorModeCount == 0)
    {
        Status = IddQueryMonitorModes(Monitor);
        if (!NT_SUCCESS(Status))
            return Status;

        if (Monitor->MonitorModeCount == 0)
            return STATUS_INVALID_PARAMETER;
    }

    if (Monitor->TargetModeCount == 0)
    {
        Status = IddQueryTargetModes(Monitor);
        if (!NT_SUCCESS(Status))
            return Status;

        if (Monitor->TargetModeCount == 0)
        {
            IDD_ERROR("IddCx: monitor %p reported no target modes\n", Monitor);
            return STATUS_INVALID_PARAMETER;
        }
    }

    Total = Monitor->TargetModeCount + (MonitorModes ? Monitor->MonitorModeCount : 0);
    List = (PIDD_USER_MODE)IddAlloc(Total * sizeof(*List));
    if (List == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    for (i = 0; MonitorModes && i < Monitor->MonitorModeCount; i++)
    {
        const IDDCX_MONITOR_MODE2 *Mode = &Monitor->MonitorModes[i];

        if (Mode->Size != sizeof(*Mode) ||
            (Mode->Origin != IDDCX_MONITOR_MODE_ORIGIN_MONITORDESCRIPTOR &&
             Mode->Origin != IDDCX_MONITOR_MODE_ORIGIN_DRIVER))
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Fail;
        }

        Status = IddValidateSignalInfo(&Mode->MonitorVideoSignalInfo, TRUE, Remote);
        if (NT_SUCCESS(Status))
            Status = IddValidateBitsPerComponent(&Mode->BitsPerComponent, Fp16);
        if (!NT_SUCCESS(Status))
        {
            IDD_ERROR("IddCx: monitor %p mode %lu is not valid\n", Monitor, i);
            goto Fail;
        }

        IddFillUserMode(&List[Next], &Mode->MonitorVideoSignalInfo, &Mode->BitsPerComponent);
        List[Next].FromMonitor = TRUE;
        List[Next].Preferred = (i == Monitor->PreferredMonitorMode);
        Next++;
    }

    for (i = 0; i < Monitor->TargetModeCount; i++)
    {
        const IDDCX_TARGET_MODE2 *Mode = &Monitor->TargetModes[i];

        if (Mode->Size != sizeof(*Mode))
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Fail;
        }

        Status = IddValidateSignalInfo(&Mode->TargetVideoSignalInfo.targetVideoSignalInfo, FALSE, Remote);
        if (NT_SUCCESS(Status))
            Status = IddValidateBitsPerComponent(&Mode->BitsPerComponent, Fp16);
        if (!NT_SUCCESS(Status))
        {
            IDD_ERROR("IddCx: monitor %p target mode %lu is not valid\n", Monitor, i);
            goto Fail;
        }

        IddFillUserMode(&List[Next], &Mode->TargetVideoSignalInfo.targetVideoSignalInfo, &Mode->BitsPerComponent);
        List[Next].FromTarget = TRUE;
        List[Next].RequiredBandwidth = Mode->RequiredBandwidth;
        Next++;
    }

    *Modes = List;
    *Count = Next;
    return STATUS_SUCCESS;

Fail:
    IddFree(List);
    return Status;
}

/**
 * @brief
 * Asks the client for target color caps once per connector on FP16 adapters
 * and forwards them to the miniport.
 */
static
NTSTATUS
IddQueryTargetInfoIfNeeded(
    _In_ PIDD_ADAPTER Adapter,
    _In_ ULONG ConnectorIndex)
{
    const IDD_CX_CLIENT_CONFIG *Config = &Adapter->Device->Config;
    IDARG_IN_QUERYTARGET_INFO In;
    IDARG_OUT_QUERYTARGET_INFO Out;
    IDD_USER_TARGET_INFO Message;
    NTSTATUS Status;

    if (!(Adapter->Flags & IDDCX_ADAPTER_FLAGS_CAN_PROCESS_FP16) ||
        (Adapter->TargetInfoQueried & (1UL << ConnectorIndex)))
    {
        return STATUS_SUCCESS;
    }

    In.ConnectorIndex = ConnectorIndex;
    RtlZeroMemory(&Out, sizeof(Out));
    Status = Config->EvtIddCxAdapterQueryTargetInfo(Adapter->Object, &In, &Out);
    if (!NT_SUCCESS(Status))
    {
        IDD_ERROR("IddCx: QueryTargetInfo for connector %lu failed 0x%lx\n", ConnectorIndex, Status);
        return Status;
    }

    Adapter->TargetInfoQueried |= (1UL << ConnectorIndex);

    Message.Type = IddUserTargetInfo;
    Message.TargetIndex = ConnectorIndex;
    Message.WideColorSpace = (Out.TargetCaps & IDDCX_TARGET_CAPS_WIDE_COLOR_SPACE) != 0;
    Message.HighColorSpace = (Out.TargetCaps & IDDCX_TARGET_CAPS_HIGH_COLOR_SPACE) != 0;
    Message.PackedDitheringSupport = IddPackBitsPerComponent(&Out.DitheringSupport);
    return IddAdapterSendUserMessage(Adapter, sizeof(Message), &Message, 0, NULL, IddEscapeUserMessage, NULL);
}

static
NTSTATUS
IddMonitorConnect(
    _In_ PIDD_MONITOR Monitor)
{
    IDD_USER_MONITOR_CONNECT Connect;
    PIDD_USER_MODE Modes;
    ULONG ModeCount;
    ULONG Payload;
    NTSTATUS Status;

    Status = IddQueryTargetInfoIfNeeded(Monitor->Adapter, Monitor->ConnectorIndex);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlZeroMemory(&Connect, sizeof(Connect));
    Connect.Type = IddUserMonitorConnect;
    Connect.TargetIndex = Monitor->ConnectorIndex;
    Connect.MonitorType = (ULONG)Monitor->MonitorType;
    Connect.Connected = 1;
    Connect.ContainerId = Monitor->ContainerId;

    switch (Monitor->DescriptionType)
    {
        case IDDCX_MONITOR_DESCRIPTION_TYPE_EDID:
            Connect.Edid = Monitor->Description;
            Connect.EdidSize = Monitor->DescriptionSize;
            break;

        case IDDCX_MONITOR_DESCRIPTION_TYPE_DISPLAYID_AND_EDID:
            /* A blob that is all DisplayID leaves no room for the EDID */
            if (IddScanDisplayId(Monitor->Description, Monitor->DescriptionSize, &Payload))
            {
                IDD_ERROR("IddCx: monitor %p has no EDID after its DisplayID\n", Monitor);
                return STATUS_MONITOR_NO_DESCRIPTOR;
            }

            if (!IddScanDisplayId(Monitor->Description, Payload, &Payload))
                return STATUS_MONITOR_INVALID_DESCRIPTOR_CHECKSUM;

            Connect.DisplayId = Monitor->Description;
            Connect.DisplayIdSize = Payload;
            Connect.Edid = Monitor->Description + Payload;
            Connect.EdidSize = Monitor->DescriptionSize - Payload;
            break;

        case IDDCX_MONITOR_DESCRIPTION_TYPE_DISPLAYID:
            if (!IddScanDisplayId(Monitor->Description, Monitor->DescriptionSize, &Payload))
                return STATUS_MONITOR_NO_DESCRIPTOR;

            if (Payload != Monitor->DescriptionSize)
                return STATUS_MONITOR_INVALID_DESCRIPTOR_CHECKSUM;

            Connect.DisplayId = Monitor->Description;
            Connect.DisplayIdSize = Payload;
            break;

        default:
            return STATUS_MONITOR_NO_DESCRIPTOR;
    }

    Status = IddCollateModes(Monitor, &Modes, &ModeCount);
    if (!NT_SUCCESS(Status))
        return Status;

    if (ModeCount > IDD_MAX_COLLATED_MODES)
    {
        IDD_ERROR("IddCx: monitor %p has %lu modes, the limit is %u\n", Monitor, ModeCount, IDD_MAX_COLLATED_MODES);
        IddFree(Modes);
        return STATUS_NOT_SUPPORTED;
    }

    Connect.PhysicalWidth = Monitor->PhysicalWidth;
    Connect.PhysicalHeight = Monitor->PhysicalHeight;
    Connect.ModeCount = ModeCount;
    Connect.Modes = Modes;

    Status = IddAdapterSendUserMessage(Monitor->Adapter,
                                       sizeof(Connect),
                                       &Connect,
                                       0,
                                       NULL,
                                       IddEscapeUserMessage,
                                       NULL);
    if (!NT_SUCCESS(Status))
        IDD_ERROR("IddCx: monitor %p connect message failed 0x%lx\n", Monitor, Status);

    IddFree(Modes);
    return Status;
}

static
NTSTATUS
IddMonitorDisconnect(
    _In_ PIDD_MONITOR Monitor)
{
    IDD_USER_MONITOR_DISCONNECT Disconnect;

    Disconnect.Type = IddUserMonitorDisconnect;
    Disconnect.TargetIndex = Monitor->ConnectorIndex;
    Disconnect.Reserved = MAXULONG;
    return IddAdapterSendUserMessage(Monitor->Adapter,
                                     sizeof(Disconnect),
                                     &Disconnect,
                                     0,
                                     NULL,
                                     IddEscapeUserMessage,
                                     NULL);
}

static
VOID
IddRemoveMonitor(
    _In_ PIDD_MONITOR Monitor)
{
    PIDD_ADAPTER Adapter = Monitor->Adapter;

    AcquireSRWLockExclusive(&Adapter->MonitorLock);
    if (Adapter->Monitors[Monitor->ConnectorIndex] == Monitor)
        Adapter->Monitors[Monitor->ConnectorIndex] = NULL;
    ReleaseSRWLockExclusive(&Adapter->MonitorLock);
}

PIDD_MONITOR
IddAdapterFindMonitor(
    _In_ PIDD_ADAPTER Adapter,
    _In_ ULONG ConnectorIndex)
{
    PIDD_MONITOR Monitor;

    if (ConnectorIndex >= IDD_MAX_MONITORS)
        return NULL;

    AcquireSRWLockShared(&Adapter->MonitorLock);
    Monitor = Adapter->Monitors[ConnectorIndex];
    ReleaseSRWLockShared(&Adapter->MonitorLock);
    return Monitor;
}

static
NTSTATUS
IddValidateMonitorInfo(
    _In_ const IDDCX_MONITOR_INFO *Info,
    _In_ ULONG MaxMonitors,
    _In_ BOOLEAN AllowDisplayIdOnly)
{
    const IDDCX_MONITOR_DESCRIPTION *Description = &Info->MonitorDescription;
    ULONG MaxType = AllowDisplayIdOnly ? IDDCX_MONITOR_DESCRIPTION_TYPE_DISPLAYID
                                       : IDDCX_MONITOR_DESCRIPTION_TYPE_DISPLAYID_AND_EDID;
    static const GUID ZeroGuid = { 0 };

    if (Info->Size != sizeof(*Info) || Description->Size != sizeof(*Description))
        return STATUS_INVALID_PARAMETER;

    if (Description->Type == IDDCX_MONITOR_DESCRIPTION_TYPE_UNINITIALIZED || (ULONG)Description->Type > MaxType)
    {
        IDD_ERROR("IddCx: monitor description type %u is not valid\n", Description->Type);
        return STATUS_INVALID_PARAMETER;
    }

    if ((Description->pData == NULL) != (Description->DataSize == 0))
        return STATUS_INVALID_PARAMETER;

    if ((LONG)Info->MonitorType > DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INDIRECT_WIRED)
        return STATUS_INVALID_PARAMETER;

    if (IsEqualGUID(Info->MonitorContainerId, ZeroGuid))
    {
        IDD_ERROR("IddCx: monitor container ID must not be zero\n");
        return STATUS_INVALID_PARAMETER;
    }

    if (Info->ConnectorIndex >= MaxMonitors)
    {
        IDD_ERROR("IddCx: connector %u is past MaxMonitorsSupported %lu\n", Info->ConnectorIndex, MaxMonitors);
        return STATUS_INVALID_PARAMETER;
    }

    if (Description->DataSize > IDD_MAX_DESCRIPTION_SIZE)
        return STATUS_INVALID_PARAMETER;

    return STATUS_SUCCESS;
}

static
VOID
NTAPI
IddEvtMonitorCleanup(
    _In_ WDFOBJECT Object)
{
    PIDD_MONITOR Monitor = IddGetMonitor(Object);

    if (Monitor != NULL && Monitor->Adapter != NULL)
        IddRemoveMonitor(Monitor);
}

static
VOID
NTAPI
IddEvtMonitorDestroy(
    _In_ WDFOBJECT Object)
{
    PIDD_MONITOR Monitor = IddGetMonitor(Object);

    if (Monitor == NULL)
        return;

    IddFree(Monitor->Description);
    IddFree(Monitor->MonitorModes);
    IddFree(Monitor->TargetModes);
    Monitor->Description = NULL;
    Monitor->MonitorModes = NULL;
    Monitor->TargetModes = NULL;
}

static
NTSTATUS
IddMonitorInit(
    _In_ PIDD_MONITOR Monitor,
    _In_ IDDCX_MONITOR Object,
    _In_ PIDD_ADAPTER Adapter,
    _In_ const IDDCX_MONITOR_INFO *Info)
{
    const IDDCX_MONITOR_DESCRIPTION *Description = &Info->MonitorDescription;

    Monitor->Object = Object;
    Monitor->Adapter = Adapter;
    Monitor->ConnectorIndex = Info->ConnectorIndex;
    Monitor->MonitorType = Info->MonitorType;
    Monitor->ContainerId = Info->MonitorContainerId;
    Monitor->DescriptionType = Description->Type;
    Monitor->DescriptionSize = Description->DataSize;
    Monitor->PreferredMonitorMode = NO_PREFERRED_MODE;

    if (Description->pData == NULL)
        return STATUS_SUCCESS;

    /* The client may free its descriptor once create returns */
    Monitor->Description = (PUCHAR)IddAlloc(Description->DataSize);
    if (Monitor->Description == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlCopyMemory(Monitor->Description, Description->pData, Description->DataSize);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
IddCxMonitorCreateImpl(
    _In_ PIDD_DRIVER_GLOBALS DriverGlobals,
    _In_ IDDCX_ADAPTER AdapterObject,
    _In_ const IDARG_IN_MONITORCREATE *pInArgs,
    _Out_ IDARG_OUT_MONITORCREATE *pOutArgs)
{
    WDF_OBJECT_ATTRIBUTES Attributes;
    PIDD_ADAPTER Adapter;
    PIDD_MONITOR Monitor;
    BOOLEAN AllowDisplayIdOnly;
    WDFOBJECT Object;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(DriverGlobals);

    Adapter = (AdapterObject != NULL) ? IddGetAdapter(AdapterObject) : NULL;
    if (Adapter == NULL || pInArgs == NULL || pInArgs->pMonitorInfo == NULL || pOutArgs == NULL)
    {
        IDD_ERROR("IddCx: MonitorCreate called with adapter %p and bad arguments\n", AdapterObject);
        return STATUS_INVALID_PARAMETER;
    }

    Status = IddAdapterValidateState(Adapter, FALSE);
    if (!NT_SUCCESS(Status))
        return Status;

    AllowDisplayIdOnly = (IddOsFeatureFlags & IDD_OS_FLAG_DISPLAY_ID_ONLY) &&
                         (Adapter->Device->ClientMajor > 1 || Adapter->Device->ClientMinor >= 11);

    Status = IddValidateMonitorInfo(pInArgs->pMonitorInfo, Adapter->MaxMonitors, AllowDisplayIdOnly);
    if (!NT_SUCCESS(Status))
        return Status;

    if (pInArgs->ObjectAttributes != NULL)
        Attributes = *pInArgs->ObjectAttributes;
    else
        WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.ParentObject = AdapterObject;

    Status = WdfObjectCreate(&Attributes, &Object);
    if (!NT_SUCCESS(Status))
        return Status;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, IDD_MONITOR);
    Attributes.EvtCleanupCallback = IddEvtMonitorCleanup;
    Attributes.EvtDestroyCallback = IddEvtMonitorDestroy;
    Status = WdfObjectAllocateContext(Object, &Attributes, (PVOID *)&Monitor);
    if (NT_SUCCESS(Status))
        Status = IddMonitorInit(Monitor, (IDDCX_MONITOR)Object, Adapter, pInArgs->pMonitorInfo);

    if (!NT_SUCCESS(Status))
    {
        WdfObjectDelete(Object);
        return Status;
    }

    pOutArgs->MonitorObject = (IDDCX_MONITOR)Object;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
IddCxMonitorArrivalImpl(
    _In_ PIDD_DRIVER_GLOBALS DriverGlobals,
    _In_ IDDCX_MONITOR MonitorObject,
    _Out_ IDARG_OUT_MONITORARRIVAL *pOutArgs)
{
    PIDD_MONITOR Monitor;
    PIDD_ADAPTER Adapter;
    WDFDEVICE Device;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(DriverGlobals);

    Monitor = (MonitorObject != NULL) ? IddGetMonitor(MonitorObject) : NULL;
    if (Monitor == NULL || pOutArgs == NULL)
        return STATUS_INVALID_PARAMETER;

    Adapter = Monitor->Adapter;
    Device = Adapter->Device->Device;

    WdfObjectAcquireLock(Device);

    if (IddAdapterFindMonitor(Adapter, Monitor->ConnectorIndex) != NULL)
    {
        WdfObjectReleaseLock(Device);
        IDD_ERROR("IddCx: connector %lu already has a monitor\n", Monitor->ConnectorIndex);
        return STATUS_INVALID_PARAMETER;
    }

    /* The monitor stays listed even if the connect message fails */
    AcquireSRWLockExclusive(&Adapter->MonitorLock);
    Adapter->Monitors[Monitor->ConnectorIndex] = Monitor;
    ReleaseSRWLockExclusive(&Adapter->MonitorLock);

    Status = IddMonitorConnect(Monitor);

    WdfObjectReleaseLock(Device);

    if (!NT_SUCCESS(Status))
        return Status;

    pOutArgs->OsAdapterLuid = Adapter->AdapterLuid;
    pOutArgs->OsTargetId = Monitor->ConnectorIndex + IDD_OS_TARGET_BASE;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
IddCxMonitorDepartureImpl(
    _In_ PIDD_DRIVER_GLOBALS DriverGlobals,
    _In_ IDDCX_MONITOR MonitorObject)
{
    PIDD_MONITOR Monitor;
    WDFDEVICE Device;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(DriverGlobals);

    Monitor = (MonitorObject != NULL) ? IddGetMonitor(MonitorObject) : NULL;
    if (Monitor == NULL)
        return STATUS_INVALID_PARAMETER;

    Device = Monitor->Adapter->Device->Device;
    WdfObjectAcquireLock(Device);

    if (Monitor->Adapter->State != IddAdapterStopped)
    {
        Status = IddMonitorDisconnect(Monitor);
        if (!NT_SUCCESS(Status))
        {
            WdfObjectReleaseLock(Device);
            IDD_ERROR("IddCx: monitor %p disconnect message failed 0x%lx\n", Monitor, Status);
            return Status;
        }
    }

    IddRemoveMonitor(Monitor);
    WdfObjectReleaseLock(Device);

    WdfObjectDelete(MonitorObject);
    return STATUS_SUCCESS;
}
