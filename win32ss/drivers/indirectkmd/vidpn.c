/*
 * PROJECT:     ReactOS Indirect Display Kernel-Mode Driver
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     VidPN, mode enumeration and timing DDIs
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "indirectkmd.h"

#define NDEBUG
#include <debug.h>

#define IKMD_ROTATION_IDENTITY_OFFSET0  0x11

static
NTSTATUS
IkmdTopologyInit(
    _In_ PIKMD_DEVICE Device,
    _In_ D3DKMDT_HVIDPN hVidPn,
    _Out_ PIKMD_TOPOLOGY Topology)
{
    NTSTATUS Status;

    RtlZeroMemory(Topology, sizeof(*Topology));
    Topology->hVidPn = hVidPn;

    Status = Device->Dxgkrnl.DxgkCbQueryVidPnInterface(hVidPn, DXGK_VIDPN_INTERFACE_VERSION_V1, &Topology->VidPn);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = Topology->VidPn->pfnGetTopology(hVidPn, &Topology->hTopology, &Topology->Topology);
    return NT_SUCCESS(Status) ? STATUS_SUCCESS : Status;
}

static
VOID
IkmdWalkBegin(
    _Out_ PIKMD_PATH_WALK Walk,
    _In_ PIKMD_TOPOLOGY Topology)
{
    RtlZeroMemory(Walk, sizeof(*Walk));
    Walk->Owner = Topology;

    Walk->Status = Topology->Topology->pfnAcquireFirstPathInfo(Topology->hTopology, &Walk->Path);
    if (Walk->Status == STATUS_GRAPHICS_NO_MORE_ELEMENTS_IN_DATASET)
        Walk->Status = STATUS_SUCCESS;
}

static
NTSTATUS
IkmdWalkReleaseModes(
    _Inout_ PIKMD_PATH_WALK Walk,
    _In_ BOOLEAN Source,
    _In_ BOOLEAN Target)
{
    PIKMD_TOPOLOGY Topology = Walk->Owner;

    if (Source && Walk->PinnedSource)
    {
        Walk->SourceModeSet->pfnReleaseModeInfo(Walk->hSourceModeSet, Walk->PinnedSource);
        Walk->PinnedSource = NULL;
    }

    if (Target)
    {
        if (Walk->PinnedTarget)
        {
            Walk->TargetModeSet->pfnReleaseModeInfo(Walk->hTargetModeSet, Walk->PinnedTarget);
            Walk->PinnedTarget = NULL;
        }

        if (Walk->hTargetModeSet)
        {
            Topology->VidPn->pfnReleaseTargetModeSet(Topology->hVidPn, Walk->hTargetModeSet);
            Walk->hTargetModeSet = NULL;
        }
    }

    if (Source && Walk->hSourceModeSet)
    {
        Topology->VidPn->pfnReleaseSourceModeSet(Topology->hVidPn, Walk->hSourceModeSet);
        Walk->hSourceModeSet = NULL;
    }

    return Walk->Status;
}

static
NTSTATUS
IkmdWalkAcquireModes(
    _Inout_ PIKMD_PATH_WALK Walk)
{
    PIKMD_TOPOLOGY Topology = Walk->Owner;

    Walk->Status = Topology->VidPn->pfnAcquireSourceModeSet(Topology->hVidPn,
                                                            Walk->Path->VidPnSourceId,
                                                            &Walk->hSourceModeSet,
                                                            &Walk->SourceModeSet);
    if (!NT_SUCCESS(Walk->Status))
        return Walk->Status;

    Walk->Status = Walk->SourceModeSet->pfnAcquirePinnedModeInfo(Walk->hSourceModeSet, &Walk->PinnedSource);
    if (!NT_SUCCESS(Walk->Status))
        return Walk->Status;

    Walk->Status = Topology->VidPn->pfnAcquireTargetModeSet(Topology->hVidPn,
                                                            Walk->Path->VidPnTargetId,
                                                            &Walk->hTargetModeSet,
                                                            &Walk->TargetModeSet);
    if (!NT_SUCCESS(Walk->Status))
        return Walk->Status;

    Walk->Status = Walk->TargetModeSet->pfnAcquirePinnedModeInfo(Walk->hTargetModeSet, &Walk->PinnedTarget);
    return Walk->Status;
}

static
VOID
IkmdWalkNext(
    _Inout_ PIKMD_PATH_WALK Walk)
{
    PIKMD_TOPOLOGY Topology = Walk->Owner;

    if (!NT_SUCCESS(Walk->Status) || !NT_SUCCESS(IkmdWalkReleaseModes(Walk, TRUE, TRUE)))
        return;

    Walk->PreviousPath = Walk->Path;
    Walk->Path = NULL;

    Walk->Status = Topology->Topology->pfnAcquireNextPathInfo(Topology->hTopology, Walk->PreviousPath, &Walk->Path);
    if (!NT_SUCCESS(Walk->Status))
        return;

    Topology->Topology->pfnReleasePathInfo(Topology->hTopology, Walk->PreviousPath);
    Walk->PreviousPath = NULL;

    if (Walk->Status == STATUS_GRAPHICS_NO_MORE_ELEMENTS_IN_DATASET)
        Walk->Status = STATUS_SUCCESS;
}

static
VOID
IkmdWalkEnd(
    _Inout_ PIKMD_PATH_WALK Walk)
{
    PIKMD_TOPOLOGY Topology = Walk->Owner;

    IkmdWalkReleaseModes(Walk, TRUE, TRUE);

    if (Walk->Path)
    {
        Topology->Topology->pfnReleasePathInfo(Topology->hTopology, Walk->Path);
        Walk->Path = NULL;
    }

    if (Walk->PreviousPath)
    {
        Topology->Topology->pfnReleasePathInfo(Topology->hTopology, Walk->PreviousPath);
        Walk->PreviousPath = NULL;
    }
}

static
PIKMD_TARGET
IkmdTargetFromId(
    _In_ PIKMD_DEVICE Device,
    _In_ D3DDDI_VIDEO_PRESENT_TARGET_ID TargetId)
{
    ULONG Index = TargetId - IKMD_CHILD_UID_BASE;

    if (Index >= Device->NumOutputs)
        return NULL;

    return &Device->Targets[Index];
}

/* Sums the bandwidth of every path; unpinned ends contribute their cheapest mode separately */
static
NTSTATUS
IkmdComputeVidPnBandwidth(
    _In_ PIKMD_DEVICE Device,
    _In_ PIKMD_TOPOLOGY Topology,
    _Out_ PULONGLONG Total,
    _Out_ PULONGLONG UnpinnedSources,
    _Out_ PULONGLONG UnpinnedTargets)
{
    IKMD_PATH_WALK Walk;
    PIKMD_TARGET Target;
    ULONGLONG Bandwidth;
    NTSTATUS Status = STATUS_SUCCESS;

    *Total = 0;
    *UnpinnedSources = 0;
    *UnpinnedTargets = 0;

    IkmdWalkBegin(&Walk, Topology);

    while (NT_SUCCESS(Walk.Status) && Walk.Path)
    {
        Target = IkmdTargetFromId(Device, Walk.Path->VidPnTargetId);
        if (!Target || !NT_SUCCESS(IkmdWalkAcquireModes(&Walk)))
            goto Next;

        Bandwidth = 0;

        if (Walk.PinnedSource)
        {
            if (Walk.PinnedSource->Id >= Target->ModeCount)
                goto Next;
            Bandwidth = Target->Modes[Walk.PinnedSource->Id].Bandwidth;
        }
        else
        {
            *UnpinnedSources += Target->MinBandwidth;
        }

        if (Walk.PinnedTarget)
        {
            if (Walk.PinnedTarget->Id >= Target->ModeCount)
                goto Next;
            Bandwidth = Target->Modes[Walk.PinnedTarget->Id].Bandwidth;
        }
        else
        {
            *UnpinnedTargets += Target->MinBandwidth;
        }

        *Total += Bandwidth;

Next:
        IkmdWalkNext(&Walk);
        Status = Walk.Status;
    }

    IkmdWalkEnd(&Walk);
    return Status;
}

static
NTSTATUS
IkmdAddSourceMode(
    _In_ CONST DXGK_VIDPNSOURCEMODESET_INTERFACE *ModeSet,
    _In_ D3DKMDT_HVIDPNSOURCEMODESET hModeSet,
    _In_ CONST IKMD_MODE *Mode,
    _In_ ULONG ModeId,
    _In_ BOOLEAN Hdr)
{
    D3DKMDT_VIDPN_SOURCE_MODE *NewMode = NULL;
    D3DKMDT_GRAPHICS_RENDERING_FORMAT *Format;
    NTSTATUS Status;

    Status = ModeSet->pfnCreateNewModeInfo(hModeSet, &NewMode);
    if (!NT_SUCCESS(Status))
        return Status;

    NewMode->Id = ModeId;
    NewMode->Type = D3DKMDT_RMT_GRAPHICS;

    Format = &NewMode->Format.Graphics;
    Format->PrimSurfSize = Mode->ActiveSize;
    Format->VisibleRegionSize = Format->PrimSurfSize;
    Format->Stride = Mode->ActiveSize.cx * (Hdr ? 8 : 4);
    Format->PixelFormat = Hdr ? D3DDDIFMT_A16B16G16R16F : D3DDDIFMT_A8R8G8B8;
    Format->ColorBasis = D3DKMDT_CB_SCRGB;
    Format->PixelValueAccessMode = D3DKMDT_PVAM_DIRECT;

    Status = ModeSet->pfnAddMode(hModeSet, NewMode);
    if (!NT_SUCCESS(Status))
    {
        ModeSet->pfnReleaseModeInfo(hModeSet, NewMode);
        if (Status != STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET)
            return Status;
    }

    return STATUS_SUCCESS;
}

static
VOID
IkmdFillSignalInfo(
    _Out_ D3DKMDT_VIDEO_SIGNAL_INFO *Signal,
    _In_ CONST IKMD_MODE *Mode)
{
    Signal->VideoStandard = D3DKMDT_VSS_OTHER;
    Signal->TotalSize = Mode->TotalSize;
    Signal->ActiveSize = Mode->ActiveSize;
    Signal->VSyncFreq = Mode->VSyncFreq;
    Signal->HSyncFreq = Mode->HSyncFreq;
    Signal->PixelRate = (SIZE_T)Mode->PixelRate;
}

static
NTSTATUS
IkmdAddTargetMode(
    _In_ CONST DXGK_VIDPNTARGETMODESET_INTERFACE *ModeSet,
    _In_ D3DKMDT_HVIDPNTARGETMODESET hModeSet,
    _In_ CONST IKMD_MODE *Mode,
    _In_ ULONG ModeId)
{
    D3DKMDT_VIDPN_TARGET_MODE *NewMode = NULL;
    NTSTATUS Status;

    Status = ModeSet->pfnCreateNewModeInfo(hModeSet, &NewMode);
    if (!NT_SUCCESS(Status))
        return Status;

    NewMode->Id = ModeId;
    IkmdFillSignalInfo(&NewMode->VideoSignalInfo, Mode);
    NewMode->VideoSignalInfo.ScanLineOrdering = D3DDDI_VSSLO_PROGRESSIVE;
    NewMode->VideoSignalInfo.AdditionalSignalInfo.VSyncFreqDivider = Mode->VSyncFreqDivider;
    *(PULONG)&NewMode->WireFormatAndPreference = Mode->WireFormatAndPreference;

    Status = ModeSet->pfnAddMode(hModeSet, NewMode);
    if (!NT_SUCCESS(Status))
    {
        ModeSet->pfnReleaseModeInfo(hModeSet, NewMode);
        return (Status == STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET) ? STATUS_SUCCESS : Status;
    }

    return STATUS_SUCCESS;
}

static
BOOLEAN
IkmdTargetModeKnown(
    _In_ CONST D3DKMDT_VIDPN_TARGET_MODE *Pinned,
    _In_ CONST IKMD_TARGET *Target)
{
    CONST D3DKMDT_VIDEO_SIGNAL_INFO *Signal = &Pinned->VideoSignalInfo;
    CONST IKMD_MODE *Mode;
    ULONG i;

    for (i = 0; i < Target->ModeCount; i++)
    {
        Mode = &Target->Modes[i];
        if (Mode->TotalSize.cx == Signal->TotalSize.cx &&
            Mode->TotalSize.cy == Signal->TotalSize.cy &&
            Mode->ActiveSize.cx == Signal->ActiveSize.cx &&
            Mode->ActiveSize.cy == Signal->ActiveSize.cy &&
            Mode->VSyncFreq.Numerator == Signal->VSyncFreq.Numerator &&
            Mode->VSyncFreq.Denominator == Signal->VSyncFreq.Denominator &&
            Mode->HSyncFreq.Numerator == Signal->HSyncFreq.Numerator &&
            Mode->HSyncFreq.Denominator == Signal->HSyncFreq.Denominator &&
            Mode->PixelRate == Signal->PixelRate &&
            Mode->VSyncFreqDivider == Signal->AdditionalSignalInfo.VSyncFreqDivider)
        {
            return TRUE;
        }
    }

    return FALSE;
}

/* Replaces the source mode set of an unpinned source with every mode that fits the budget */
static
NTSTATUS
IkmdRebuildSourceModes(
    _Inout_ PIKMD_PATH_WALK Walk,
    _In_ PIKMD_TARGET Target,
    _In_ ULONGLONG Budget)
{
    PIKMD_TOPOLOGY Topology = Walk->Owner;
    BOOLEAN Hdr = Target->WideColorSpace || Target->HighColorSpace;
    ULONG ModeId = 0;
    ULONG i;
    NTSTATUS Status;

    if (!NT_SUCCESS(IkmdWalkReleaseModes(Walk, TRUE, FALSE)))
        return Walk->Status;

    Walk->Status = Topology->VidPn->pfnCreateNewSourceModeSet(Topology->hVidPn,
                                                              Walk->Path->VidPnSourceId,
                                                              &Walk->hSourceModeSet,
                                                              &Walk->SourceModeSet);
    if (!NT_SUCCESS(Walk->Status))
        return Walk->Status;

    for (i = 0; i < Target->ModeCount; i++)
    {
        if (!Target->Modes[i].TargetMode || Target->Modes[i].Bandwidth > Budget)
            continue;

        Status = IkmdAddSourceMode(Walk->SourceModeSet, Walk->hSourceModeSet, &Target->Modes[i], ModeId, FALSE);
        if (!NT_SUCCESS(Status))
            return Status;
        ModeId++;

        if (Hdr)
        {
            Status = IkmdAddSourceMode(Walk->SourceModeSet, Walk->hSourceModeSet, &Target->Modes[i], ModeId, TRUE);
            if (!NT_SUCCESS(Status))
                return Status;
            ModeId++;
        }
    }

    if (ModeId == 0)
        return STATUS_UNSUCCESSFUL;

    Walk->Status = Topology->VidPn->pfnAssignSourceModeSet(Topology->hVidPn,
                                                           Walk->Path->VidPnSourceId,
                                                           Walk->hSourceModeSet);
    if (!NT_SUCCESS(Walk->Status))
        return Walk->Status;

    /* The VidPN owns the set now */
    Walk->hSourceModeSet = NULL;
    return STATUS_SUCCESS;
}

/* Replaces the target mode set of an unpinned target, honoring a pinned source size */
static
NTSTATUS
IkmdRebuildTargetModes(
    _Inout_ PIKMD_PATH_WALK Walk,
    _In_ PIKMD_TARGET Target,
    _In_ ULONGLONG Budget)
{
    PIKMD_TOPOLOGY Topology = Walk->Owner;
    CONST D3DKMDT_GRAPHICS_RENDERING_FORMAT *Pinned = NULL;
    ULONGLONG SourceBandwidth = 0;
    ULONG Added = 0;
    ULONG i;

    if (!NT_SUCCESS(IkmdWalkReleaseModes(Walk, FALSE, TRUE)))
        return Walk->Status;

    Walk->Status = Topology->VidPn->pfnCreateNewTargetModeSet(Topology->hVidPn,
                                                              Walk->Path->VidPnTargetId,
                                                              &Walk->hTargetModeSet,
                                                              &Walk->TargetModeSet);
    if (!NT_SUCCESS(Walk->Status))
        return Walk->Status;

    if (Walk->PinnedSource)
    {
        Pinned = &Walk->PinnedSource->Format.Graphics;
        if (Walk->PinnedSource->Id < Target->ModeCount)
            SourceBandwidth = Target->Modes[Walk->PinnedSource->Id].Bandwidth;
    }

    for (i = 0; i < Target->ModeCount; i++)
    {
        if (!Target->Modes[i].TargetMode)
            continue;

        if (Pinned &&
            (Pinned->PrimSurfSize.cx != Target->Modes[i].ActiveSize.cx ||
             Pinned->PrimSurfSize.cy != Target->Modes[i].ActiveSize.cy))
        {
            continue;
        }

        if (Target->Modes[i].Bandwidth > SourceBandwidth + Budget)
            continue;

        if (!NT_SUCCESS(IkmdAddTargetMode(Walk->TargetModeSet, Walk->hTargetModeSet, &Target->Modes[i], i)))
            break;
        Added++;
    }

    if (Added == 0)
        return STATUS_UNSUCCESSFUL;

    Walk->Status = Topology->VidPn->pfnAssignTargetModeSet(Topology->hVidPn,
                                                           Walk->Path->VidPnTargetId,
                                                           Walk->hTargetModeSet);
    if (!NT_SUCCESS(Walk->Status))
        return Walk->Status;

    Walk->hTargetModeSet = NULL;
    return STATUS_SUCCESS;
}

NTSTATUS
APIENTRY
IkmdDdiEnumVidPnCofuncModality(
    _In_ CONST HANDLE hAdapter,
    _In_ CONST DXGKARG_ENUMVIDPNCOFUNCMODALITY *CONST Args)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(hAdapter);
    IKMD_TOPOLOGY Topology;
    IKMD_PATH_WALK Walk;
    D3DKMDT_VIDPN_PRESENT_PATH Path;
    PIKMD_TARGET Target;
    ULONGLONG Total, SourceSum, TargetSum, Remaining;
    ULONGLONG SourceBudget, TargetBudget;
    BOOLEAN SourceUnpinned, TargetUnpinned, Update;
    NTSTATUS Status;

    PAGED_CODE();

    if (!Device || !Args)
        return STATUS_INVALID_PARAMETER;

    ExEnterCriticalRegionAndAcquireResourceShared(&Device->Lock);

    Status = IkmdTopologyInit(Device, Args->hConstrainingVidPn, &Topology);
    if (!NT_SUCCESS(Status))
        goto Exit;

    Status = IkmdComputeVidPnBandwidth(Device, &Topology, &Total, &SourceSum, &TargetSum);
    if (!NT_SUCCESS(Status))
        goto Exit;

    if (Total > Device->MaxBandwidth)
    {
        Status = STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
        goto Exit;
    }

    Remaining = Device->MaxBandwidth - Total;

    IkmdWalkBegin(&Walk, &Topology);
    Status = Walk.Status;

    while (NT_SUCCESS(Walk.Status) && Walk.Path)
    {
        Target = IkmdTargetFromId(Device, Walk.Path->VidPnTargetId);
        if (!Target || !Target->Connected)
        {
            Status = STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
            break;
        }

        Status = IkmdWalkAcquireModes(&Walk);
        if (!NT_SUCCESS(Status))
            break;

        SourceUnpinned = (Walk.PinnedSource == NULL);
        TargetUnpinned = (Walk.PinnedTarget == NULL);
        SourceBudget = SourceUnpinned ? Remaining + Target->MinBandwidth - SourceSum : 0;
        TargetBudget = TargetUnpinned ? Remaining + Target->MinBandwidth - TargetSum : 0;

        if (SourceUnpinned &&
            !(Args->EnumPivotType == D3DKMDT_EPT_VIDPNSOURCE &&
              Args->EnumPivot.VidPnSourceId == Walk.Path->VidPnSourceId))
        {
            Status = IkmdRebuildSourceModes(&Walk, Target, SourceBudget);
            if (!NT_SUCCESS(Status))
                break;
        }

        if (TargetUnpinned &&
            !(Args->EnumPivotType == D3DKMDT_EPT_VIDPNTARGET &&
              Args->EnumPivot.VidPnTargetId == Walk.Path->VidPnTargetId))
        {
            Status = IkmdRebuildTargetModes(&Walk, Target, TargetBudget);
            if (!NT_SUCCESS(Status))
                break;
        }

        Status = IkmdWalkReleaseModes(&Walk, TRUE, TRUE);
        if (!NT_SUCCESS(Status))
            break;

        if (SourceUnpinned)
            SourceSum -= Target->MinBandwidth;
        if (TargetUnpinned)
            TargetSum -= Target->MinBandwidth;

        /* Offer identity scaling and rotation for anything the OS left open */
        Path = *Walk.Path;
        Update = FALSE;

        if (!(Args->EnumPivotType == D3DKMDT_EPT_SCALING &&
              Args->EnumPivot.VidPnSourceId == Path.VidPnSourceId &&
              Args->EnumPivot.VidPnTargetId == Path.VidPnTargetId) &&
            Path.ContentTransformation.Scaling == D3DKMDT_VPPS_UNPINNED)
        {
            RtlZeroMemory(&Path.ContentTransformation.ScalingSupport, sizeof(Path.ContentTransformation.ScalingSupport));
            Path.ContentTransformation.ScalingSupport.Identity = 1;
            Update = TRUE;
        }

        if ((Args->EnumPivotType == D3DKMDT_EPT_ROTATION ||
             Args->EnumPivot.VidPnSourceId != Path.VidPnSourceId ||
             Args->EnumPivot.VidPnTargetId != Path.VidPnTargetId) &&
            Path.ContentTransformation.Rotation == D3DKMDT_VPPR_UNPINNED)
        {
            *(PULONG)&Path.ContentTransformation.RotationSupport = IKMD_ROTATION_IDENTITY_OFFSET0;
            Update = TRUE;
        }

        if (Update)
        {
            Status = Topology.Topology->pfnUpdatePathSupportInfo(Topology.hTopology, &Path);
            if (!NT_SUCCESS(Status))
                break;
        }

        IkmdWalkNext(&Walk);
        Status = Walk.Status;
    }

    IkmdWalkEnd(&Walk);

Exit:
    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return Status;
}

NTSTATUS
APIENTRY
IkmdDdiIsSupportedVidPn(
    _In_ CONST HANDLE hAdapter,
    _Inout_ DXGKARG_ISSUPPORTEDVIDPN *Args)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(hAdapter);
    IKMD_TOPOLOGY Topology;
    ULONGLONG Total, SourceSum, TargetSum;
    D3DDDI_VIDEO_PRESENT_SOURCE_ID SourceId;
    SIZE_T PathCount;
    ULONG i;
    NTSTATUS Status;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    ExEnterCriticalRegionAndAcquireResourceShared(&Device->Lock);

    if (!Args)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    Status = IkmdTopologyInit(Device, Args->hDesiredVidPn, &Topology);
    if (!NT_SUCCESS(Status))
        goto Exit;

    /* Cloning is not supported: each source drives at most one path */
    for (i = 0; i < Device->NumOutputs; i++)
    {
        PathCount = 0;
        Status = Topology.Topology->pfnGetNumPathsFromSource(Topology.hTopology, i, &PathCount);
        if (Status == STATUS_GRAPHICS_SOURCE_NOT_IN_TOPOLOGY)
            continue;
        if (!NT_SUCCESS(Status))
            goto Exit;

        if (PathCount > 1)
        {
            Args->IsVidPnSupported = FALSE;
            Status = STATUS_SUCCESS;
            goto Exit;
        }
    }

    for (i = 0; i < Device->NumOutputs; i++)
    {
        SourceId = 0;
        Status = Topology.Topology->pfnGetPathSourceFromTarget(Topology.hTopology, IKMD_CHILD_UID_BASE + i, &SourceId);
        if (!NT_SUCCESS(Status))
            goto Exit;
    }

    Status = IkmdComputeVidPnBandwidth(Device, &Topology, &Total, &SourceSum, &TargetSum);
    if (NT_SUCCESS(Status))
        Args->IsVidPnSupported = (Total <= Device->MaxBandwidth);

Exit:
    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return Status;
}

NTSTATUS
APIENTRY
IkmdDdiRecommendFunctionalVidPn(
    _In_ CONST HANDLE hAdapter,
    _In_ CONST DXGKARG_RECOMMENDFUNCTIONALVIDPN *CONST Args)
{
    UNREFERENCED_PARAMETER(hAdapter);

    PAGED_CODE();

    if (!Args)
        return STATUS_INVALID_PARAMETER;

    return STATUS_GRAPHICS_NO_RECOMMENDED_FUNCTIONAL_VIDPN;
}

NTSTATUS
APIENTRY
IkmdDdiRecommendMonitorModes(
    _In_ CONST HANDLE hAdapter,
    _In_ CONST DXGKARG_RECOMMENDMONITORMODES *CONST Args)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(hAdapter);
    CONST DXGK_MONITORSOURCEMODESET_INTERFACE *ModeSet;
    D3DKMDT_MONITOR_SOURCE_MODE *NewMode;
    PIKMD_TARGET Target;
    PIKMD_MODE Mode;
    ULONG i;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    ExEnterCriticalRegionAndAcquireResourceShared(&Device->Lock);

    /* Miracast adapters only describe their first target */
    if (!Args ||
        !Args->pMonitorSourceModeSetInterface ||
        (Device->Mode == IKMD_MODE_MIRACAST && Args->VideoPresentTargetId != IKMD_CHILD_UID_BASE))
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    Target = IkmdTargetFromId(Device, Args->VideoPresentTargetId);
    if (!Target)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    ModeSet = Args->pMonitorSourceModeSetInterface;

    for (i = 0; i < Target->ModeCount; i++)
    {
        Mode = &Target->Modes[i];
        if (!Mode->MonitorMode)
            continue;

        NewMode = NULL;
        Status = ModeSet->pfnCreateNewModeInfo(Args->hMonitorSourceModeSet, &NewMode);
        if (!NT_SUCCESS(Status))
            goto Exit;

        IkmdFillSignalInfo(&NewMode->VideoSignalInfo, Mode);
        NewMode->VideoSignalInfo.ScanLineOrdering = D3DDDI_VSSLO_PROGRESSIVE;
        NewMode->Origin = D3DKMDT_MCO_DRIVER;
        NewMode->ColorBasis = D3DKMDT_CB_SRGB;
        NewMode->ColorCoeffDynamicRanges.FirstChannel = 8;
        NewMode->ColorCoeffDynamicRanges.SecondChannel = 8;
        NewMode->ColorCoeffDynamicRanges.ThirdChannel = 8;
        NewMode->ColorCoeffDynamicRanges.FourthChannel = 8;
        NewMode->Preference = Mode->MonitorPreferred ? D3DKMDT_MP_PREFERRED : D3DKMDT_MP_NOTPREFERRED;

        /* A duplicate or rejected mode is not fatal */
        if (!NT_SUCCESS(ModeSet->pfnAddMode(Args->hMonitorSourceModeSet, NewMode)))
            ModeSet->pfnReleaseModeInfo(Args->hMonitorSourceModeSet, NewMode);
    }

    Status = STATUS_SUCCESS;

Exit:
    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return Status;
}

NTSTATUS
APIENTRY
IkmdDdiQueryVidPnHWCapability(
    _In_ CONST HANDLE hAdapter,
    _Inout_ DXGKARG_QUERYVIDPNHWCAPABILITY *Args)
{
    UNREFERENCED_PARAMETER(hAdapter);

    PAGED_CODE();

    Args->VidPnHWCaps.DriverRotation = 1;
    Args->VidPnHWCaps.DriverScaling = 1;
    Args->VidPnHWCaps.DriverCloning = 1;
    Args->VidPnHWCaps.DriverColorConvert = 1;
    Args->VidPnHWCaps.DriverLinkedAdapaterOutput = 1;
    Args->VidPnHWCaps.DriverRemoteDisplay = 1;
    return STATUS_SUCCESS;
}

NTSTATUS
APIENTRY
IkmdDdiSetVidPnSourceVisibility(
    _In_ CONST HANDLE hAdapter,
    _In_ CONST DXGKARG_SETVIDPNSOURCEVISIBILITY *Args)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(hAdapter);
    IKMD_KMSG_VISIBILITY Message;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    ExEnterCriticalRegionAndAcquireResourceExclusive(&Device->Lock);

    if (!Args || Args->VidPnSourceId >= Device->NumOutputs)
    {
        ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
        return STATUS_INVALID_PARAMETER;
    }

    Device->Sources[Args->VidPnSourceId].Visible = Args->Visible;

    if (Device->ChannelReady)
    {
        RtlZeroMemory(&Message, sizeof(Message));
        Message.Header.Type = IkmdKMsgSetSourceVisibility;
        Message.SourceIndex = Args->VidPnSourceId;
        Message.Visible = Args->Visible;
        Status = IkmdSendMessage(Device, sizeof(Message), &Message, 0, NULL, NULL, NULL, NULL);
        if (NT_SUCCESS(Status))
            Status = STATUS_SUCCESS;
    }

    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return Status;
}

static
NTSTATUS
IkmdBuildGammaMessage(
    _In_ ULONG TargetIndex,
    _In_ CONST D3DKMDT_GAMMA_RAMP *Ramp,
    _Out_ PIKMD_KMSG_GAMMA *Message)
{
    PIKMD_KMSG_GAMMA Gamma;
    SIZE_T Bytes = 0;

    *Message = NULL;

    if (Ramp->Type == D3DDDI_GAMMARAMP_RGB256x3x16)
    {
        if (Ramp->DataSize < IKMD_GAMMA_RGB256_SIZE)
            return STATUS_INVALID_PARAMETER;
        Bytes = IKMD_GAMMA_RGB256_SIZE;
    }
    else if (Ramp->Type == D3DDDI_GAMMARAMP_MATRIX_3x4)
    {
        if (Ramp->DataSize < IKMD_GAMMA_DATA_SIZE)
            return STATUS_INVALID_PARAMETER;
        Bytes = IKMD_GAMMA_DATA_SIZE;
    }

    Gamma = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(*Gamma), IKMD_TAG);
    if (!Gamma)
        return STATUS_NO_MEMORY;

    Gamma->Header.Type = IkmdKMsgSetGammaRamp;
    Gamma->TargetIndex = TargetIndex;
    Gamma->RampType = Ramp->Type;
    if (Bytes)
        RtlCopyMemory(Gamma->Data, Ramp->Data.pRgb256x3x16, Bytes);

    *Message = Gamma;
    return STATUS_SUCCESS;
}

NTSTATUS
APIENTRY
IkmdDdiUpdateActiveVidPnPresentPath(
    _In_ CONST HANDLE hAdapter,
    _In_ CONST DXGKARG_UPDATEACTIVEVIDPNPRESENTPATH *CONST Args)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(hAdapter);
    CONST D3DKMDT_GAMMA_RAMP *Ramp;
    PIKMD_KMSG_GAMMA Message;
    NTSTATUS Status;

    PAGED_CODE();

    if (!Device || !Args)
        return STATUS_INVALID_PARAMETER;

    Ramp = &Args->VidPnPresentPathInfo.GammaRamp;
    if (Ramp->Type != D3DDDI_GAMMARAMP_DEFAULT && Ramp->Type != D3DDDI_GAMMARAMP_RGB256x3x16)
        return STATUS_NOT_SUPPORTED;

    if (!Device->ChannelReady || !Device->GammaSupport)
        return STATUS_SUCCESS;

    Message = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(*Message), IKMD_TAG);
    if (!Message)
        return STATUS_NO_MEMORY;

    Message->Header.Type = IkmdKMsgSetGammaRamp;
    Message->TargetIndex = Args->VidPnPresentPathInfo.VidPnTargetId - IKMD_CHILD_UID_BASE;
    Message->RampType = Ramp->Type;

    /* A short RGB ramp is forwarded without data */
    if (Ramp->Type == D3DDDI_GAMMARAMP_RGB256x3x16 && Ramp->DataSize >= IKMD_GAMMA_RGB256_SIZE)
        RtlCopyMemory(Message->Data, Ramp->Data.pRgb256x3x16, IKMD_GAMMA_RGB256_SIZE);

    Status = IkmdSendMessage(Device, sizeof(*Message), Message, 0, NULL, NULL, NULL, NULL);
    ExFreePoolWithTag(Message, IKMD_TAG);

    return NT_SUCCESS(Status) ? STATUS_SUCCESS : Status;
}

NTSTATUS
NTAPI
IkmdDodUpdateMonitorLinkInfo(
    _In_ PVOID Context,
    _Inout_ PIKMD_UPDATEMONITORLINKINFO Args)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    PIKMD_TARGET Target;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    Target = IkmdTargetFromId(Device, Args->VideoPresentTargetId);
    if (!Target)
        return STATUS_INVALID_PARAMETER;

    Args->Capabilities = 0;
    if (Target->WideColorSpace & 1)
        Args->Capabilities |= IKMD_LINK_WIDE_COLOR;
    if (Target->HighColorSpace & 1)
        Args->Capabilities |= IKMD_LINK_HIGH_COLOR;
    Args->DitheringSupport = Target->DitheringSupport;
    return STATUS_SUCCESS;
}

static
VOID
IkmdResetCommitState(
    _In_ PIKMD_DEVICE Device)
{
    PIKMD_SOURCE Source;
    ULONG i;

    for (i = 0; i < Device->NumOutputs; i++)
    {
        Source = &Device->Sources[i];
        Source->HasMode = 0;
        IkmdSourcePowerOff(Device, Source);
        Source->SwapChain = NULL;
        RtlZeroMemory(&Source->RenderAdapter, sizeof(Source->RenderAdapter));
        RtlZeroMemory(&Source->Mode, sizeof(Source->Mode));
    }

    for (i = 0; i < Device->NumOutputs; i++)
        Device->Targets[i].SourceId = D3DDDI_ID_UNINITIALIZED;
}

/* Copies the pinned source mode of an active path into the source state */
static
NTSTATUS
IkmdCommitSourceMode(
    _In_ PIKMD_TOPOLOGY Topology,
    _In_ D3DDDI_VIDEO_PRESENT_SOURCE_ID SourceId,
    _Inout_ PIKMD_SOURCE Source)
{
    D3DKMDT_HVIDPNSOURCEMODESET hModeSet = NULL;
    CONST DXGK_VIDPNSOURCEMODESET_INTERFACE *ModeSet = NULL;
    CONST D3DKMDT_VIDPN_SOURCE_MODE *Pinned = NULL;
    NTSTATUS Status, ReleaseStatus;

    Status = Topology->VidPn->pfnAcquireSourceModeSet(Topology->hVidPn, SourceId, &hModeSet, &ModeSet);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ModeSet->pfnAcquirePinnedModeInfo(hModeSet, &Pinned);
    if (NT_SUCCESS(Status))
    {
        if (Pinned)
        {
            Source->Mode = *Pinned;
            Status = ModeSet->pfnReleaseModeInfo(hModeSet, Pinned);
        }
    }

    ReleaseStatus = Topology->VidPn->pfnReleaseSourceModeSet(Topology->hVidPn, hModeSet);
    if (NT_SUCCESS(Status))
        Status = ReleaseStatus;

    if (NT_SUCCESS(Status))
        Source->HasMode = 1;

    return Status;
}

/* Copies the pinned target mode, which must be one IddCx reported */
static
NTSTATUS
IkmdCommitTargetMode(
    _In_ PIKMD_TOPOLOGY Topology,
    _In_ D3DDDI_VIDEO_PRESENT_TARGET_ID TargetId,
    _Inout_ PIKMD_TARGET Target)
{
    D3DKMDT_HVIDPNTARGETMODESET hModeSet = NULL;
    CONST DXGK_VIDPNTARGETMODESET_INTERFACE *ModeSet = NULL;
    CONST D3DKMDT_VIDPN_TARGET_MODE *Pinned = NULL;
    NTSTATUS Status, ReleaseStatus;

    Status = Topology->VidPn->pfnAcquireTargetModeSet(Topology->hVidPn, TargetId, &hModeSet, &ModeSet);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ModeSet->pfnAcquirePinnedModeInfo(hModeSet, &Pinned);
    if (NT_SUCCESS(Status) && Pinned)
    {
        if (!IkmdTargetModeKnown(Pinned, Target))
        {
            ModeSet->pfnReleaseModeInfo(hModeSet, Pinned);
            Topology->VidPn->pfnReleaseTargetModeSet(Topology->hVidPn, hModeSet);
            return STATUS_INVALID_PARAMETER;
        }

        Target->Mode = *Pinned;
        Status = ModeSet->pfnReleaseModeInfo(hModeSet, Pinned);
    }

    ReleaseStatus = Topology->VidPn->pfnReleaseTargetModeSet(Topology->hVidPn, hModeSet);
    if (NT_SUCCESS(Status))
        Status = ReleaseStatus;

    return Status;
}

NTSTATUS
NTAPI
IkmdDodSetTimingsFromVidPn(
    _In_ PVOID Context,
    _Inout_ PIKMD_SETTIMINGSFROMVIDPN Args)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    IKMD_TOPOLOGY Topology;
    PIKMD_SET_TIMING_PATH_INFO PathInfo;
    PIKMD_KMSG_COMMIT Message = NULL;
    PIKMD_COMMIT_ENTRY Entry;
    PIKMD_TARGET Target;
    D3DDDI_VIDEO_PRESENT_SOURCE_ID SourceId;
    ULONG MessageSize = 0;
    ULONG Index;
    ULONG i;
    BOOLEAN Changed;
    NTSTATUS Status;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    ExEnterCriticalRegionAndAcquireResourceExclusive(&Device->Lock);

    if (!Args)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    IkmdResetCommitState(Device);

    Status = IkmdTopologyInit(Device, Args->hFunctionalVidPn, &Topology);
    if (!NT_SUCCESS(Status))
        goto Exit;

    if (Device->ChannelReady)
    {
        MessageSize = FIELD_OFFSET(IKMD_KMSG_COMMIT, Entries) + sizeof(IKMD_COMMIT_ENTRY) * Args->PathCount;
        Message = ExAllocatePool2(POOL_FLAG_PAGED, MessageSize, IKMD_MSG_TAG);
        if (!Message)
        {
            Status = STATUS_NO_MEMORY;
            goto Exit;
        }

        Message->Header.Type = IkmdKMsgCommitModes;
        Message->PathCount = Args->PathCount;
    }

    for (i = 0; i < Args->PathCount; i++)
    {
        PathInfo = &Args->pSetTimingPathInfo[i];
        Index = PathInfo->VidPnTargetId - IKMD_CHILD_UID_BASE;
        if (Index >= Device->NumOutputs)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Exit;
        }

        Target = &Device->Targets[Index];
        SourceId = D3DDDI_ID_UNINITIALIZED;

        if (PathInfo->InputFlags & IKMD_PATH_ACTIVE)
        {
            Status = Topology.Topology->pfnGetPathSourceFromTarget(Topology.hTopology,
                                                                   PathInfo->VidPnTargetId,
                                                                   &SourceId);
            if (!NT_SUCCESS(Status))
                goto Exit;
        }

        Changed = (PathInfo->InputFlags & IKMD_PATH_UPDATES_MASK) || Target->SourceId != SourceId;
        Target->SourceId = SourceId;

        if (SourceId != D3DDDI_ID_UNINITIALIZED)
        {
            if (SourceId >= Device->NumOutputs)
            {
                Status = STATUS_INVALID_PARAMETER;
                goto Exit;
            }

            Status = IkmdCommitSourceMode(&Topology, SourceId, &Device->Sources[SourceId]);
            if (!NT_SUCCESS(Status))
                goto Exit;

            Status = IkmdCommitTargetMode(&Topology, PathInfo->VidPnTargetId, Target);
            if (!NT_SUCCESS(Status))
                goto Exit;

            /* Let a virtual monitor owner know its mode moved */
            if (Target->ModeChangeEvent)
            {
                KeSetEvent(Target->ModeChangeEvent, IO_NO_INCREMENT, FALSE);
                ObDereferenceObject(Target->ModeChangeEvent);
                Target->ModeChangeEvent = NULL;
            }
        }

        PathInfo->TargetState.TargetId = PathInfo->VidPnTargetId;
        PathInfo->TargetState.ConnectionChangeId = Target->ChangeId++;
        PathInfo->TargetState.ConnectionStatus = IKMD_LINK_CONFIG_SUCCEEDED;

        if (Message)
        {
            Entry = &Message->Entries[i];
            Entry->TargetIndex = Index;
            Entry->Changed = Changed;
            Entry->SourceId = Target->SourceId;
            Entry->SignalInfo = Target->Mode.VideoSignalInfo;
            Entry->OutputColorSpace = PathInfo->OutputColorSpace;
            Entry->WireFormat = PathInfo->SelectedWireFormat;
        }
    }

    if (Message)
    {
        if (!NT_SUCCESS(IkmdSendMessage(Device, MessageSize, Message, 0, NULL, NULL, NULL, NULL)))
            DPRINT1("Commit message to IddCx failed\n");
        Status = STATUS_SUCCESS;
    }

Exit:
    if (Message)
        ExFreePoolWithTag(Message, IKMD_MSG_TAG);

    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return Status;
}

NTSTATUS
NTAPI
IkmdDodDisplayDetectControl(
    _In_ PVOID Context,
    _In_ PIKMD_DISPLAYDETECTCONTROL Args)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    ULONG Index;
    ULONG i;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    ExEnterCriticalRegionAndAcquireResourceShared(&Device->Lock);

    switch (Args->Type)
    {
        case IKMD_DDC_POLLONE:
            if (!Device->HpdEnabled)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            Index = Args->TargetId - IKMD_CHILD_UID_BASE;
            if (Index >= Device->NumOutputs)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            Status = IkmdQueueConnectionChange(Device, Args->TargetId, &Device->Targets[Index]);
            if (NT_SUCCESS(Status))
                Status = IkmdIndicateConnectorChange(Device);
            break;

        case IKMD_DDC_POLLALL:
            if (!Device->HpdEnabled)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            for (i = 0; i < Device->NumOutputs; i++)
            {
                Status = IkmdQueueConnectionChange(Device, IKMD_CHILD_UID_BASE + i, &Device->Targets[i]);
                if (!NT_SUCCESS(Status))
                    break;
            }

            if (NT_SUCCESS(Status))
                Status = IkmdIndicateConnectorChange(Device);
            break;

        case IKMD_DDC_ENABLEHPD:
            Device->HpdEnabled = TRUE;

            /* Report anything that queued up while detection was off */
            if (!IsListEmpty(&Device->ChangeList))
                Status = IkmdIndicateConnectorChange(Device);
            break;

        case IKMD_DDC_DISABLEHPD:
            Device->HpdEnabled = FALSE;
            break;

        default:
            Status = STATUS_INVALID_PARAMETER;
            break;
    }

    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return Status;
}

NTSTATUS
NTAPI
IkmdDodQueryConnectionChange(
    _In_ PVOID Context,
    _Out_ PIKMD_CONNECTION_CHANGE Change)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    PIKMD_CONNECTION_EVENT Event;
    PLIST_ENTRY Entry;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    ExEnterCriticalRegionAndAcquireResourceShared(&Device->Lock);

    if (IsListEmpty(&Device->ChangeList))
    {
        ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
        return IKMD_NO_CONNECTION_CHANGE;
    }

    Entry = RemoveHeadList(&Device->ChangeList);
    Event = CONTAINING_RECORD(Entry, IKMD_CONNECTION_EVENT, ListEntry);
    *Change = Event->Change;
    ExFreeToPagedLookasideList(&Device->ChangeLookaside, Event);

    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
IkmdDodSetTargetAdjustedColorimetry(
    _In_ PVOID Context,
    _In_ PIKMD_SETTARGETADJUSTEDCOLORIMETRY2 Args)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    PIKMD_TARGET Target;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    ExEnterCriticalRegionAndAcquireResourceShared(&Device->Lock);

    Target = IkmdTargetFromId(Device, Args->TargetId);
    if (Target)
        Target->SdrWhiteLevel = Args->SdrWhiteLevel;
    else
        Status = STATUS_INVALID_PARAMETER;

    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return Status;
}

NTSTATUS
NTAPI
IkmdDodSetTargetGamma(
    _In_ PVOID Context,
    _In_ CONST IKMD_SETTARGETGAMMA *Args)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    PIKMD_KMSG_GAMMA Message;
    PIKMD_TARGET Target;
    ULONG Index;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    ExEnterCriticalRegionAndAcquireResourceExclusive(&Device->Lock);

    if (!Args)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    switch (Args->GammaRamp.Type)
    {
        case D3DDDI_GAMMARAMP_DEFAULT:
        case D3DDDI_GAMMARAMP_RGB256x3x16:
            break;

        case D3DDDI_GAMMARAMP_MATRIX_3x4:
            if (!Device->HdrSupport)
                Status = STATUS_NOT_SUPPORTED;
            break;

        default:
            Status = STATUS_NOT_SUPPORTED;
            break;
    }

    if (!NT_SUCCESS(Status))
        goto Exit;

    /* Nothing to forward when the host takes neither ramps nor HDR matrices */
    if (!Device->ChannelReady || (!Device->HdrSupport && !Device->GammaSupport))
        goto Exit;

    Index = Args->TargetId - IKMD_CHILD_UID_BASE;
    if (Index >= Device->NumOutputs)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    Target = &Device->Targets[Index];

    if (Args->GammaRamp.Type == D3DDDI_GAMMARAMP_MATRIX_3x4)
    {
        if (Args->GammaRamp.DataSize < IKMD_GAMMA_DATA_SIZE)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Exit;
        }

        /* Skip a matrix identical to the one the host already has */
        if (Target->LastGamma &&
            Target->LastGamma->RampType == D3DDDI_GAMMARAMP_MATRIX_3x4 &&
            RtlEqualMemory(Target->LastGamma->Data, Args->GammaRamp.Data.p3x4, IKMD_GAMMA_DATA_SIZE))
        {
            goto Exit;
        }
    }

    Status = IkmdBuildGammaMessage(Index, &Args->GammaRamp, &Message);
    if (!NT_SUCCESS(Status))
        goto Exit;

    Status = IkmdSendMessage(Device, sizeof(*Message), Message, 0, NULL, NULL, NULL, NULL);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Message, IKMD_TAG);
        goto Exit;
    }

    if (Target->LastGamma)
        ExFreePoolWithTag(Target->LastGamma, IKMD_TAG);

    /* Only matrices are remembered for duplicate detection */
    if (Args->GammaRamp.Type == D3DDDI_GAMMARAMP_MATRIX_3x4)
    {
        Target->LastGamma = Message;
    }
    else
    {
        Target->LastGamma = NULL;
        ExFreePoolWithTag(Message, IKMD_TAG);
    }

    Status = STATUS_SUCCESS;

Exit:
    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return Status;
}
