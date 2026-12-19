/*
 * PROJECT:     ReactOS Indirect Display Kernel-Mode Driver
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Driver entry, adapter lifetime and adapter level DDIs
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "indirectkmd.h"

#define NDEBUG
#include <debug.h>

typedef NTSTATUS (APIENTRY *PIKMD_INDICATE_CONNECTOR_CHANGE)(HANDLE DeviceHandle);

static PDRIVER_OBJECT IkmdDriverObject;
static UNICODE_STRING IkmdRegistryPath;

DRIVER_INITIALIZE DriverEntry;

PIKMD_DEVICE
NTAPI
IkmdDeviceFromContext(
    _In_opt_ PVOID Context)
{
    PIKMD_DEVICE Device = (PIKMD_DEVICE)Context;

    if (!Device || Device->Signature != IKMD_SIGNATURE)
        return NULL;

    return Device;
}

NTSTATUS
NTAPI
IkmdCopyFromUser(
    _Out_writes_bytes_(Length) PVOID Destination,
    _In_ ULONG Length,
    _In_ PVOID Source)
{
    NTSTATUS Status = STATUS_SUCCESS;

    _SEH2_TRY
    {
        RtlCopyMemory(Destination, Source, Length);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

NTSTATUS
NTAPI
IkmdCopyToUser(
    _In_reads_bytes_(Length) PVOID Source,
    _In_ ULONG Length,
    _Out_ PVOID Destination)
{
    NTSTATUS Status = STATUS_SUCCESS;

    _SEH2_TRY
    {
        ProbeForWrite(Destination, Length, 1);
        RtlCopyMemory(Destination, Source, Length);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

static
NTSTATUS
IkmdAllocString(
    _Out_ PUNICODE_STRING String,
    _In_ USHORT Length)
{
    String->Length = 0;
    String->MaximumLength = (USHORT)((Length + 1) * sizeof(WCHAR));
    String->Buffer = ExAllocatePool2(POOL_FLAG_PAGED, String->MaximumLength, IKMD_TAG);
    if (!String->Buffer)
    {
        String->MaximumLength = 0;
        return STATUS_NO_MEMORY;
    }

    String->Buffer[0] = UNICODE_NULL;
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
IkmdInterfaceNop(
    _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
}

VOID
NTAPI
IkmdSourcePowerOff(
    _In_ PIKMD_DEVICE Device,
    _Inout_ PIKMD_SOURCE Source)
{
    NTSTATUS Status;

    if (!Source->PoweredOn || (!Source->RenderAdapter.LowPart && !Source->RenderAdapter.HighPart))
        return;

    if (Device->Idd.DisableRenderD3Requests)
    {
        Status = Device->Idd.DisableRenderD3Requests(Device->Idd.Context, FALSE, Source->RenderAdapter);
        if (!NT_SUCCESS(Status))
            DPRINT1("Releasing render adapter D3 block failed 0x%lx\n", Status);
    }

    Source->PoweredOn = 0;
}

VOID
NTAPI
IkmdSourcePowerOn(
    _In_ PIKMD_DEVICE Device,
    _Inout_ PIKMD_SOURCE Source)
{
    NTSTATUS Status;

    if (Source->PoweredOn || (!Source->RenderAdapter.LowPart && !Source->RenderAdapter.HighPart))
        return;

    if (Device->Idd.DisableRenderD3Requests)
    {
        Status = Device->Idd.DisableRenderD3Requests(Device->Idd.Context, TRUE, Source->RenderAdapter);
        if (!NT_SUCCESS(Status))
            DPRINT1("Blocking render adapter D3 failed 0x%lx\n", Status);
    }

    Source->PoweredOn = 1;
}

NTSTATUS
NTAPI
IkmdQueueConnectionChange(
    _In_ PIKMD_DEVICE Device,
    _In_ ULONG ChildUid,
    _Inout_ PIKMD_TARGET Target)
{
    PIKMD_CONNECTION_EVENT Event;

    Event = ExAllocateFromPagedLookasideList(&Device->ChangeLookaside);
    if (!Event)
        return STATUS_NO_MEMORY;

    RtlZeroMemory(&Event->Change, sizeof(Event->Change));
    Event->Change.ConnectionChangeId = Target->ChangeId++;
    Event->Change.TargetId = ChildUid;
    Event->Change.ConnectionStatus = Target->Connected ? IKMD_MONITOR_CONNECTED : IKMD_MONITOR_DISCONNECTED;
    Event->Change.LinkTargetType = Target->OutputTechnology;

    InsertTailList(&Device->ChangeList, &Event->ListEntry);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
IkmdIndicateConnectorChange(
    _In_ PIKMD_DEVICE Device)
{
    PIKMD_INDICATE_CONNECTOR_CHANGE Indicate;

    Indicate = (PIKMD_INDICATE_CONNECTOR_CHANGE)Device->Dxgkrnl.DxgkCbIndicateConnectorChange;
    if (!Indicate)
        return STATUS_NOT_SUPPORTED;

    return Indicate(Device->Dxgkrnl.DeviceHandle);
}

VOID
NTAPI
IkmdCleanupTarget(
    _Inout_ PIKMD_TARGET Target)
{
    if (Target->Edid)
        ExFreePoolWithTag(Target->Edid, IKMD_TAG);
    Target->Edid = NULL;
    Target->EdidSize = 0;

    if (Target->DisplayId)
        ExFreePoolWithTag(Target->DisplayId, IKMD_TAG);
    Target->DisplayId = NULL;
    Target->DisplayIdSize = 0;

    if (Target->Modes)
        ExFreePoolWithTag(Target->Modes, IKMD_TAG);
    Target->Modes = NULL;
    Target->ModeCount = 0;

    if (Target->LastGamma)
        ExFreePoolWithTag(Target->LastGamma, IKMD_TAG);
    Target->LastGamma = NULL;

    Target->Connected = 0;

    if (Target->ModeChangeEvent)
    {
        ObDereferenceObject(Target->ModeChangeEvent);
        Target->ModeChangeEvent = NULL;
    }

    if (Target->VirtualMonitor.Name.Buffer)
        ExFreePoolWithTag(Target->VirtualMonitor.Name.Buffer, IKMD_TAG);
    RtlZeroMemory(&Target->VirtualMonitor, sizeof(Target->VirtualMonitor));
}

VOID
NTAPI
IkmdUpdateMinBandwidth(
    _Inout_ PIKMD_TARGET Target)
{
    ULONG i;

    Target->MinBandwidth = IKMD_NO_BANDWIDTH;

    if (Target->Modes)
    {
        for (i = 0; i < Target->ModeCount; i++)
        {
            if (Target->Modes[i].TargetMode && Target->Modes[i].Bandwidth < Target->MinBandwidth)
                Target->MinBandwidth = Target->Modes[i].Bandwidth;
        }
    }

    if (Target->MinBandwidth == IKMD_NO_BANDWIDTH)
        Target->MinBandwidth = 0;
}

static
NTSTATUS
IkmdReadDeviceProperty(
    _In_ PDEVICE_OBJECT Pdo,
    _In_ CONST DEVPROPKEY *Key,
    _In_ DEVPROPTYPE ExpectedType,
    _In_ ULONG Size,
    _Out_writes_bytes_(Size) PVOID Data)
{
    DEVPROPTYPE Type = 0;
    ULONG Required = 0;
    NTSTATUS Status;

    Status = IoGetDevicePropertyData(Pdo, Key, 0, 0, Size, Data, &Required, &Type);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Type != ExpectedType || Required != Size)
        return STATUS_UNSUCCESSFUL;

    return STATUS_SUCCESS;
}

static
NTSTATUS
APIENTRY
IkmdDdiAddDevice(
    _In_ PDEVICE_OBJECT PhysicalDeviceObject,
    _Outptr_ PVOID *MiniportDeviceContext)
{
    PIKMD_DEVICE Device;
    LUID TerminalLuid = {0};
    ULONG SessionId = 0;
    GUID ActivityId = {0};

    PAGED_CODE();

    if (!PhysicalDeviceObject || !MiniportDeviceContext)
        return STATUS_INVALID_PARAMETER;

    *MiniportDeviceContext = NULL;

    /* A session bound adapter carries all three properties or none */
    if (NT_SUCCESS(IkmdReadDeviceProperty(PhysicalDeviceObject,
                                          &DEVPKEY_IKMD_TerminalLuid,
                                          DEVPROP_TYPEMOD_ARRAY | DEVPROP_TYPE_BYTE,
                                          sizeof(TerminalLuid),
                                          &TerminalLuid)))
    {
        if (!NT_SUCCESS(IkmdReadDeviceProperty(PhysicalDeviceObject,
                                               &DEVPKEY_IKMD_SessionId,
                                               DEVPROP_TYPE_UINT32,
                                               sizeof(SessionId),
                                               &SessionId)))
        {
            return STATUS_UNSUCCESSFUL;
        }

        if (!NT_SUCCESS(IkmdReadDeviceProperty(PhysicalDeviceObject,
                                               &DEVPKEY_IKMD_ActivityId,
                                               DEVPROP_TYPEMOD_ARRAY | DEVPROP_TYPE_BYTE,
                                               sizeof(ActivityId),
                                               &ActivityId)))
        {
            return STATUS_UNSUCCESSFUL;
        }
    }
    else
    {
        TerminalLuid.LowPart = 0;
        TerminalLuid.HighPart = 0;
    }

    Device = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*Device), IKMD_TAG);
    if (!Device)
        return STATUS_NO_MEMORY;

    Device->Signature = IKMD_SIGNATURE;
    Device->Mode = IKMD_MODE_MIRACAST;
    Device->PhysicalDeviceObject = PhysicalDeviceObject;
    Device->Caps0 = TRUE;
    Device->Caps1 = TRUE;
    Device->NumOutputs = 1;
    Device->TerminalLuid = TerminalLuid;
    Device->SessionId = SessionId;
    Device->ActivityId = ActivityId;
    Device->CapsMode = 2;
    Device->TimeoutDefault = IKMD_TIMEOUT_DEFAULT;
    Device->TimeoutI2c = IKMD_TIMEOUT_I2C;
    Device->TimeoutOpm = IKMD_TIMEOUT_OPM;
    Device->TimeoutDiag = IKMD_TIMEOUT_DIAG;
    ExInitializeResourceLite(&Device->Lock);
    ExInitializeResourceLite(&Device->MessageLock);

    *MiniportDeviceContext = Device;
    return STATUS_SUCCESS;
}

static
VOID
IkmdFreeArrays(
    _Inout_ PIKMD_DEVICE Device)
{
    ULONG i;

    if (Device->Sources)
    {
        for (i = 0; i < Device->AllocatedOutputs; i++)
        {
            if (Device->Sources[i].ShapeBuffer)
                ExFreePoolWithTag(Device->Sources[i].ShapeBuffer, IKMD_TAG);
        }
        ExFreePoolWithTag(Device->Sources, IKMD_TAG);
        Device->Sources = NULL;
    }

    if (Device->Targets)
    {
        for (i = 0; i < Device->AllocatedOutputs; i++)
        {
            if (Device->Targets[i].LastGamma)
                ExFreePoolWithTag(Device->Targets[i].LastGamma, IKMD_TAG);
            if (Device->Targets[i].Modes)
                ExFreePoolWithTag(Device->Targets[i].Modes, IKMD_TAG);
            if (Device->Targets[i].DisplayId)
                ExFreePoolWithTag(Device->Targets[i].DisplayId, IKMD_TAG);
            if (Device->Targets[i].Edid)
                ExFreePoolWithTag(Device->Targets[i].Edid, IKMD_TAG);
        }
        ExFreePoolWithTag(Device->Targets, IKMD_TAG);
        Device->Targets = NULL;
    }

    Device->AllocatedOutputs = 0;
}

static
NTSTATUS
APIENTRY
IkmdDdiRemoveDevice(
    _In_ PVOID MiniportDeviceContext)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(MiniportDeviceContext);

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    ExDeleteResourceLite(&Device->MessageLock);
    ExDeleteResourceLite(&Device->Lock);
    IkmdFreeArrays(Device);
    ExFreePoolWithTag(Device, IKMD_TAG);
    return STATUS_SUCCESS;
}

static
VOID
APIENTRY
IkmdDdiUnload(VOID)
{
    PAGED_CODE();

    if (IkmdRegistryPath.Buffer)
    {
        ExFreePoolWithTag(IkmdRegistryPath.Buffer, IKMD_TAG);
        RtlZeroMemory(&IkmdRegistryPath, sizeof(IkmdRegistryPath));
    }
}

static
NTSTATUS
APIENTRY
IkmdDdiStartDevice(
    _In_ PVOID MiniportDeviceContext,
    _In_ PDXGK_START_INFO DxgkStartInfo,
    _In_ PDXGKRNL_INTERFACE DxgkInterface,
    _Out_ PULONG NumberOfVideoPresentSources,
    _Out_ PULONG NumberOfChildren)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(MiniportDeviceContext);
    PIKMD_SOURCE Sources;
    PIKMD_TARGET Targets;
    ULONG Count;
    ULONG CopySize;
    ULONG i;
    NTSTATUS Status;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    if (!DxgkStartInfo || !DxgkInterface || !NumberOfVideoPresentSources || !NumberOfChildren)
        return STATUS_INVALID_PARAMETER;

    ExEnterCriticalRegionAndAcquireResourceExclusive(&Device->Lock);

    Device->Idd.Size = sizeof(Device->Idd);
    Device->Idd.Version = 1;
    Status = DxgkInterface->DxgkCbQueryServices(DxgkInterface->DeviceHandle,
                                                IKMD_DXGK_SERVICES_IDD,
                                                (PINTERFACE)&Device->Idd);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("IDD services unavailable 0x%lx\n", Status);
        goto Exit;
    }

    IkmdFreeArrays(Device);

    Count = Device->NumOutputs;
    Sources = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*Sources) * Count, IKMD_TAG);
    Targets = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*Targets) * Count, IKMD_TAG);
    if (!Sources || !Targets)
    {
        if (Sources)
            ExFreePoolWithTag(Sources, IKMD_TAG);
        if (Targets)
            ExFreePoolWithTag(Targets, IKMD_TAG);
        Status = STATUS_NO_MEMORY;
        goto Exit;
    }

    for (i = 0; i < Count; i++)
    {
        Sources[i].HasMode = 0;
        ExInitializeFastMutex(&Sources[i].CursorLock);

        Targets[i].SourceId = D3DDDI_ID_UNINITIALIZED;
        Targets[i].ChangeId = 1;
        Targets[i].SdrWhiteLevel = IKMD_DEFAULT_SDR_WHITE_LEVEL;
        Targets[i].WideColorSpace = 0;
        Targets[i].HighColorSpace = 0;
        Targets[i].DitheringSupport = 0;
    }

    Device->Sources = Sources;
    Device->Targets = Targets;
    Device->AllocatedOutputs = Count;

    ExInitializePagedLookasideList(&Device->ChangeLookaside,
                                   NULL,
                                   NULL,
                                   POOL_NX_ALLOCATION,
                                   sizeof(IKMD_CONNECTION_EVENT),
                                   IKMD_TAG,
                                   0);
    InitializeListHead(&Device->ChangeList);
    Device->LookasideReady = TRUE;

    Device->StartInfo = *DxgkStartInfo;

    CopySize = min(DxgkInterface->Size, sizeof(Device->DxgkrnlRaw));
    if (CopySize < sizeof(Device->DxgkrnlRaw))
        DPRINT1("dxgkrnl interface is 0x%lx bytes, expected 0x%lx\n", CopySize, (ULONG)sizeof(Device->DxgkrnlRaw));
    RtlZeroMemory(Device->DxgkrnlRaw, sizeof(Device->DxgkrnlRaw));
    RtlCopyMemory(Device->DxgkrnlRaw, DxgkInterface, CopySize);

    *NumberOfVideoPresentSources = Device->NumOutputs;
    *NumberOfChildren = Device->NumOutputs;

    Status = IoRegisterDeviceInterface(Device->PhysicalDeviceObject,
                                       &GUID_IKMD_INDIRECT_DISPLAY_ARRIVAL,
                                       NULL,
                                       &Device->InterfaceName);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Registering the arrival interface failed 0x%lx\n", Status);
        goto Exit;
    }

    Status = IoSetDeviceInterfacePropertyData(&Device->InterfaceName,
                                              &DEVPKEY_IKMD_TerminalLuid,
                                              0,
                                              0,
                                              DEVPROP_TYPEMOD_ARRAY | DEVPROP_TYPE_BYTE,
                                              sizeof(Device->TerminalLuid),
                                              &Device->TerminalLuid);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Tagging the arrival interface failed 0x%lx\n", Status);
        goto Exit;
    }

    Device->Started = TRUE;

Exit:
    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return Status;
}

static
NTSTATUS
APIENTRY
IkmdDdiStopDevice(
    _In_ PVOID MiniportDeviceContext)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(MiniportDeviceContext);
    PIKMD_SOURCE Source;
    PLIST_ENTRY Entry;
    ULONG i;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    ExEnterCriticalRegionAndAcquireResourceExclusive(&Device->Lock);

    if (Device->InterfaceName.Buffer)
    {
        IoSetDeviceInterfaceState(&Device->InterfaceName, FALSE);
        RtlFreeUnicodeString(&Device->InterfaceName);
        RtlZeroMemory(&Device->InterfaceName, sizeof(Device->InterfaceName));
    }

    if (Device->LookasideReady)
    {
        while (!IsListEmpty(&Device->ChangeList))
        {
            Entry = RemoveHeadList(&Device->ChangeList);
            ExFreeToPagedLookasideList(&Device->ChangeLookaside, Entry);
        }
        ExDeletePagedLookasideList(&Device->ChangeLookaside);
        Device->LookasideReady = FALSE;
    }

    for (i = 0; i < Device->AllocatedOutputs; i++)
    {
        Source = &Device->Sources[i];

        IkmdSourcePowerOff(Device, Source);
        Source->RenderAdapter.LowPart = 0;
        Source->RenderAdapter.HighPart = 0;
        Source->SwapChain = NULL;

        ExAcquireFastMutex(&Source->CursorLock);
        if (Source->CursorEvent)
        {
            ObDereferenceObject(Source->CursorEvent);
            Source->CursorEvent = NULL;
        }
        if (Source->ShapeBuffer)
            ExFreePoolWithTag(Source->ShapeBuffer, IKMD_TAG);
        Source->ShapeBuffer = NULL;
        Source->ShapeBufferSize = 0;
        RtlZeroMemory(&Source->Shape, sizeof(Source->Shape));
        RtlZeroMemory(&Source->Position, sizeof(Source->Position));
        ExReleaseFastMutex(&Source->CursorLock);
    }

    for (i = 0; i < Device->AllocatedOutputs; i++)
    {
        Device->Targets[i].SourceId = D3DDDI_ID_UNINITIALIZED;
        IkmdCleanupTarget(&Device->Targets[i]);
    }

    if (Device->HostProcess)
    {
        ObDereferenceObject(Device->HostProcess);
        Device->HostProcess = NULL;
    }

    Device->Started = FALSE;

    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return STATUS_SUCCESS;
}

static
NTSTATUS
APIENTRY
IkmdDdiDispatchIoRequest(
    _In_ PVOID MiniportDeviceContext,
    _In_ ULONG VidPnSourceId,
    _In_ PVIDEO_REQUEST_PACKET VideoRequestPacket)
{
    UNREFERENCED_PARAMETER(VidPnSourceId);

    PAGED_CODE();

    if (!IkmdDeviceFromContext(MiniportDeviceContext))
        return STATUS_INVALID_PARAMETER;

    return VideoRequestPacket ? STATUS_NOT_IMPLEMENTED : STATUS_INVALID_PARAMETER;
}

static
BOOLEAN
APIENTRY
IkmdDdiInterruptRoutine(
    _In_ PVOID MiniportDeviceContext,
    _In_ ULONG MessageNumber)
{
    UNREFERENCED_PARAMETER(MiniportDeviceContext);
    UNREFERENCED_PARAMETER(MessageNumber);
    return FALSE;
}

static
VOID
APIENTRY
IkmdDdiResetDevice(
    _In_ PVOID MiniportDeviceContext)
{
    UNREFERENCED_PARAMETER(MiniportDeviceContext);
}

static
NTSTATUS
APIENTRY
IkmdDdiQueryChildRelations(
    _In_ PVOID MiniportDeviceContext,
    _Inout_updates_bytes_(ChildRelationsSize) PDXGK_CHILD_DESCRIPTOR ChildRelations,
    _In_ ULONG ChildRelationsSize)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(MiniportDeviceContext);
    ULONG i;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    ExEnterCriticalRegionAndAcquireResourceShared(&Device->Lock);

    if (!ChildRelations || ChildRelationsSize < sizeof(*ChildRelations) * Device->NumOutputs)
    {
        ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < Device->NumOutputs; i++)
    {
        ChildRelations[i].ChildDeviceType = TypeVideoOutput;
        ChildRelations[i].AcpiUid = 0;
        ChildRelations[i].ChildUid = IKMD_CHILD_UID_BASE + i;
        ChildRelations[i].ChildCapabilities.Type.VideoOutput.SupportsSdtvModes = FALSE;
        ChildRelations[i].ChildCapabilities.Type.VideoOutput.MonitorOrientationAwareness = D3DKMDT_MOA_NONE;

        if (Device->Mode == IKMD_MODE_MIRACAST && i == 0)
            ChildRelations[i].ChildCapabilities.Type.VideoOutput.InterfaceTechnology = D3DKMDT_VOT_MIRACAST;
        else if (Device->Mode == IKMD_MODE_VIRTUAL)
            ChildRelations[i].ChildCapabilities.Type.VideoOutput.InterfaceTechnology = IKMD_VOT_INDIRECT_VIRTUAL;
        else
            ChildRelations[i].ChildCapabilities.Type.VideoOutput.InterfaceTechnology = D3DKMDT_VOT_INDIRECT_WIRED;

        ChildRelations[i].ChildCapabilities.HpdAwareness = HpdAwarenessInterruptible;
    }

    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return STATUS_SUCCESS;
}

static
NTSTATUS
APIENTRY
IkmdDdiQueryChildStatus(
    _In_ PVOID MiniportDeviceContext,
    _Inout_ PDXGK_CHILD_STATUS ChildStatus,
    _In_ BOOLEAN NonDestructiveOnly)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(MiniportDeviceContext);
    PIKMD_TARGET Target;
    ULONG Index;
    NTSTATUS Status = STATUS_SUCCESS;

    UNREFERENCED_PARAMETER(NonDestructiveOnly);

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    ExEnterCriticalRegionAndAcquireResourceShared(&Device->Lock);

    if (!ChildStatus)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    Index = ChildStatus->ChildUid - IKMD_CHILD_UID_BASE;
    if (Index >= Device->NumOutputs)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    Target = &Device->Targets[Index];

    if (ChildStatus->Type == StatusMiracastConnection)
    {
        ChildStatus->Miracast.Connected = (BOOLEAN)Target->Connected;
        ChildStatus->Miracast.MiracastMonitorType = Target->OutputTechnology;
    }
    else if (ChildStatus->Type == StatusConnection)
    {
        ChildStatus->HotPlug.Connected = (BOOLEAN)Target->Connected;
    }
    else
    {
        Status = STATUS_NOT_SUPPORTED;
    }

Exit:
    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return Status;
}

static
NTSTATUS
APIENTRY
IkmdDdiQueryDeviceDescriptor(
    _In_ PVOID MiniportDeviceContext,
    _In_ ULONG ChildUid,
    _Inout_ PDXGK_DEVICE_DESCRIPTOR DeviceDescriptor)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(MiniportDeviceContext);
    PIKMD_TARGET Target;
    ULONG Index;
    ULONG Length;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    if (!DeviceDescriptor || !DeviceDescriptor->DescriptorBuffer)
        return STATUS_INVALID_PARAMETER;

    ExEnterCriticalRegionAndAcquireResourceShared(&Device->Lock);

    Index = ChildUid - IKMD_CHILD_UID_BASE;
    if (Index >= Device->NumOutputs)
    {
        ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
        return STATUS_INVALID_PARAMETER;
    }

    Target = &Device->Targets[Index];

    if (!Target->Connected)
    {
        Status = STATUS_NOT_SUPPORTED;
    }
    else if (!Target->EdidSize)
    {
        Status = STATUS_MONITOR_NO_DESCRIPTOR;
    }
    else if (DeviceDescriptor->DescriptorOffset >= Target->EdidSize)
    {
        Status = STATUS_MONITOR_NO_MORE_DESCRIPTOR_DATA;
    }
    else
    {
        Length = min(Target->EdidSize - DeviceDescriptor->DescriptorOffset, DeviceDescriptor->DescriptorLength);
        RtlCopyMemory(DeviceDescriptor->DescriptorBuffer,
                      (PUCHAR)Target->Edid + DeviceDescriptor->DescriptorOffset,
                      Length);
    }

    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return Status;
}

static
NTSTATUS
APIENTRY
IkmdDdiGetChildContainerId(
    _In_ PVOID MiniportDeviceContext,
    _In_ ULONG ChildUid,
    _Inout_ PDXGK_CHILD_CONTAINER_ID ContainerId)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(MiniportDeviceContext);
    PIKMD_TARGET Target;
    ULONG Index;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    ExEnterCriticalRegionAndAcquireResourceExclusive(&Device->Lock);

    Index = ChildUid - IKMD_CHILD_UID_BASE;
    if (Index >= Device->NumOutputs)
    {
        ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
        return STATUS_INVALID_PARAMETER;
    }

    Target = &Device->Targets[Index];
    if (Target->HasContainerId)
    {
        ContainerId->ContainerId = Target->ContainerId;
    }
    else
    {
        /* Remember what dxgkrnl generated so later queries stay stable */
        Target->ContainerId = ContainerId->ContainerId;
        Status = STATUS_MONITOR_NO_DESCRIPTOR;
    }

    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return Status;
}

static
NTSTATUS
APIENTRY
IkmdDdiQueryAdapterInfo(
    _In_ CONST HANDLE hAdapter,
    _In_ CONST IKMD_QUERYADAPTERINFO *Args)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(hAdapter);
    PIKMD_DRIVERCAPS_HEAD Caps;
    PIKMD_DISPLAYID_DESCRIPTOR Descriptor;
    PIKMD_TARGET Target;
    PULONG Extension;
    ULONG Index;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    ExEnterCriticalRegionAndAcquireResourceShared(&Device->Lock);

    if (!Args)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    switch (Args->Type)
    {
        case DXGKQAITYPE_DRIVERCAPS:
        {
            if (Args->OutputDataSize < IKMD_DRIVERCAPS_MIN_SIZE)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            Caps = (PIKMD_DRIVERCAPS_HEAD)Args->pOutputData;
            RtlZeroMemory(Caps, Args->OutputDataSize);

            Caps->HighestAcceptableAddress.QuadPart = -1;
            Caps->MaxPointerWidth = Device->RemoteSession ? 512 : 256;
            Caps->MaxPointerHeight = Caps->MaxPointerWidth;
            Caps->PointerCaps |= IKMD_POINTER_MONOCHROME | IKMD_POINTER_COLOR | IKMD_POINTER_MASKED_COLOR;
            Caps->ColorTransformCaps = Device->GammaSupport ? IKMD_TRANSFORM_GAMMA_RGB256 : 0;
            if (Device->HdrSupport)
                Caps->ColorTransformCaps |= IKMD_TRANSFORM_MATRIX_3X4_ALL;

            *(PULONG)((PUCHAR)Caps + IKMD_DRIVERCAPS_WDDMVERSION) = IKMD_WDDM_VERSION;
            break;
        }

        case DXGKQAITYPE_DISPLAY_DRIVERCAPS_EXTENSION:
        {
            if (Args->OutputDataSize < sizeof(ULONG))
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            Extension = (PULONG)Args->pOutputData;
            RtlZeroMemory(Extension, Args->OutputDataSize);

            *Extension |= IKMD_CAPSEXT_VIRTUAL_MODE;
            if (Device->HdrSupport)
            {
                *Extension |= IKMD_CAPSEXT_HDR_FP16;
                if (!Device->RemoteSession)
                    *Extension |= IKMD_CAPSEXT_HDR10_METADATA;
            }
            break;
        }

        case DXGKQAITYPE_DISPLAYID_DESCRIPTOR:
        {
            if (Args->OutputDataSize < sizeof(*Descriptor) || Args->InputDataSize < sizeof(ULONG))
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            Descriptor = (PIKMD_DISPLAYID_DESCRIPTOR)Args->pOutputData;
            Index = *(PULONG)Args->pInputData - IKMD_CHILD_UID_BASE;
            if (Index >= Device->NumOutputs)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            Target = &Device->Targets[Index];
            if (!Target->DisplayIdSize)
            {
                Status = STATUS_MONITOR_NO_DESCRIPTOR;
                break;
            }

            if (Descriptor->Size < Target->DisplayIdSize)
            {
                Descriptor->Size = Target->DisplayIdSize;
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }

            RtlCopyMemory(Descriptor->Buffer, Target->DisplayId, Target->DisplayIdSize);
            break;
        }

        default:
            Status = STATUS_NOT_SUPPORTED;
            break;
    }

Exit:
    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return Status;
}

static
NTSTATUS
APIENTRY
IkmdDdiEscape(
    _In_ CONST HANDLE hAdapter,
    _In_ CONST DXGKARG_ESCAPE *Escape)
{
    UNREFERENCED_PARAMETER(Escape);

    PAGED_CODE();

    if (!IkmdDeviceFromContext(hAdapter))
        return STATUS_INVALID_PARAMETER;

    return STATUS_SUCCESS;
}

static
NTSTATUS
APIENTRY
IkmdDdiSetPalette(
    _In_ CONST HANDLE hAdapter,
    _In_ CONST DXGKARG_SETPALETTE *SetPalette)
{
    PAGED_CODE();

    if (!IkmdDeviceFromContext(hAdapter))
        return STATUS_INVALID_PARAMETER;

    return SetPalette ? STATUS_NOT_SUPPORTED : STATUS_INVALID_PARAMETER;
}

static
NTSTATUS
APIENTRY
IkmdDdiPresentDisplayOnly(
    _In_ CONST HANDLE hAdapter,
    _In_ CONST IKMD_PRESENT_DISPLAYONLY *Present)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(hAdapter);

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    /* IddCx delivers frames through its swapchain; this path only validates */
    if (!Present ||
        Present->VidPnSourceId >= Device->NumOutputs ||
        Present->BytesPerPixel != 4 ||
        (Present->NumMoves && !Present->pMoves) ||
        (Present->NumDirtyRects && !Present->pDirtyRect))
    {
        return STATUS_INVALID_PARAMETER;
    }

    return STATUS_SUCCESS;
}

static
NTSTATUS
APIENTRY
IkmdDdiSetPowerState(
    _In_ PVOID MiniportDeviceContext,
    _In_ ULONG DeviceUid,
    _In_ DEVICE_POWER_STATE DevicePowerState,
    _In_ POWER_ACTION ActionType)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(MiniportDeviceContext);
    IKMD_KMSG_POWER Message;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    ExEnterCriticalRegionAndAcquireResourceShared(&Device->Lock);

    if (DeviceUid == DISPLAY_ADAPTER_HW_ID)
        goto Exit;

    if (DeviceUid - IKMD_CHILD_UID_BASE >= Device->NumOutputs)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    if (Device->Mode == IKMD_MODE_WIRED || (Device->MiracastActive && Device->MiracastMonitorConnected))
    {
        RtlZeroMemory(&Message, sizeof(Message));
        Message.Header.Type = IkmdKMsgSetPowerState;
        Message.Uid = DeviceUid - IKMD_POWER_UID_BASE;
        Message.DevicePowerState = DevicePowerState;
        Message.ActionType = ActionType;
        Status = IkmdSendMessage(Device, sizeof(Message), &Message, 0, NULL, NULL, NULL, NULL);
        if (NT_SUCCESS(Status))
            Status = STATUS_SUCCESS;
    }

Exit:
    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return Status;
}

static
NTSTATUS
NTAPI
IkmdIddSetPreStartPrivateData(
    _In_ PVOID Context,
    _In_ ULONG DataSize,
    _In_reads_bytes_(DataSize) CONST VOID *Data)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    CONST IKMD_PRESTART_DATA *PreStart = Data;
    BOOLEAN HasTerminal;
    BOOLEAN Flag;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    if (DataSize != IKMD_PRESTART_DATA_SIZE)
        return STATUS_SUCCESS;

    ExEnterCriticalRegionAndAcquireResourceExclusive(&Device->Lock);

    /* A remote session adapter must be bound to a terminal and the other way round */
    HasTerminal = (Device->TerminalLuid.LowPart || Device->TerminalLuid.HighPart);
    if ((PreStart->RemoteSession != 0) != HasTerminal)
        goto Invalid;

    if (PreStart->MiracastAdapter)
    {
        Device->Mode = IKMD_MODE_MIRACAST;
    }
    else if (PreStart->VirtualMonitorAdapter)
    {
        Device->Mode = IKMD_MODE_VIRTUAL;

        if (!NT_SUCCESS(IkmdReadDeviceProperty(Device->PhysicalDeviceObject,
                                               &DEVPKEY_IKMD_VirtualMonitorDevice,
                                               DEVPROP_TYPE_BOOLEAN,
                                               sizeof(Flag),
                                               &Flag)))
        {
            goto Invalid;
        }

        if (NT_SUCCESS(IkmdReadDeviceProperty(Device->PhysicalDeviceObject,
                                              &DEVPKEY_IKMD_VirtualMonitorLowRights,
                                              DEVPROP_TYPE_BOOLEAN,
                                              sizeof(Flag),
                                              &Flag)))
        {
            Device->LowRights = (Flag != 0);
        }
    }
    else
    {
        Device->Mode = IKMD_MODE_WIRED;
    }

    if (Device->Mode == IKMD_MODE_VIRTUAL)
        Device->CapsMode = 0;
    else
        Device->CapsMode = (PreStart->CapsMode != 0) + 1;

    if (PreStart->NumOutputs < 1 || PreStart->NumOutputs > IKMD_MAX_OUTPUTS)
        goto Invalid;

    Device->NumOutputs = PreStart->NumOutputs;
    Device->Caps0 = (PreStart->DisplayCaps0 != 0);
    Device->Caps1 = (PreStart->DisplayCaps1 != 0);
    Device->Caps2 = (PreStart->DisplayCaps2 != 0);
    Device->Caps3 = (PreStart->DisplayCaps3 != 0);
    Device->GammaSupport = (PreStart->GammaSupport != 0);
    Device->I2cSupport = (PreStart->I2cSupport != 0);
    Device->MaxBandwidth = PreStart->MaxBandwidth;
    Device->Caps4 = (PreStart->DisplayCaps4 != 0);
    Device->RemoteSession = (PreStart->RemoteSession != 0);
    Device->Caps5 = (PreStart->DisplayCaps5 != 0);
    Device->HidePointerOnToggle = (PreStart->HidePointerOnToggle != 0);
    Device->ExtraPointerUpdates = (PreStart->ExtraPointerUpdates != 0);
    Device->HdrSupport = (PreStart->HdrSupport != 0);
    Device->AtomicI2cSupport = (PreStart->AtomicI2cSupport != 0);

    DPRINT1("START_ADAPTER mode %lu outputs %lu session %lu\n",
            Device->Mode,
            Device->NumOutputs,
            Device->SessionId);

    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return STATUS_SUCCESS;

Invalid:
    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return STATUS_INVALID_PARAMETER;
}

static
VOID
NTAPI
IkmdStartCompleted(
    _In_ PVOID Context,
    _In_ PIO_STATUS_BLOCK IoStatus)
{
    PIKMD_DEVICE Device = (PIKMD_DEVICE)Context;
    HANDLE Handle = NULL;
    PKEVENT ReadyEvent;
    NTSTATUS Status;

    PAGED_CODE();

    ExEnterCriticalRegionAndAcquireResourceExclusive(&Device->Lock);

    if (!NT_SUCCESS(IoStatus->Status))
    {
        DPRINT1("IddCx rejected start completion 0x%lx\n", IoStatus->Status);
        goto Exit;
    }

    if (!Device->Started)
        goto Exit;

    Status = PsLookupProcessByProcessId(ULongToHandle(Device->StartReply.ProcessId), &Device->HostProcess);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("IddCx host %lu not found 0x%lx\n", Device->StartReply.ProcessId, Status);
        goto Exit;
    }

    /* Pull the host's ready event into the system handle table */
    Status = ObDuplicateObject(Device->HostProcess,
                               Device->StartReply.ReadyEvent,
                               PsInitialSystemProcess,
                               &Handle,
                               0,
                               OBJ_KERNEL_HANDLE,
                               DUPLICATE_SAME_ACCESS,
                               KernelMode);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Duplicating the ready event failed 0x%lx\n", Status);
        goto Exit;
    }

    Status = ObReferenceObjectByHandle(Handle,
                                       EVENT_QUERY_STATE | EVENT_MODIFY_STATE,
                                       *ExEventObjectType,
                                       KernelMode,
                                       (PVOID *)&ReadyEvent,
                                       NULL);
    if (!NT_SUCCESS(Status))
    {
        ObCloseHandle(Handle, KernelMode);
        DPRINT1("Referencing the ready event failed 0x%lx\n", Status);
        goto Exit;
    }

    Device->ChannelReady = TRUE;
    DPRINT1("IddCx host %lu ready\n", Device->StartReply.ProcessId);
    KeSetEvent(ReadyEvent, IO_NO_INCREMENT, FALSE);
    ObDereferenceObject(ReadyEvent);
    ObCloseHandle(Handle, KernelMode);

    Status = IoSetDeviceInterfaceState(&Device->InterfaceName, TRUE);
    if (!NT_SUCCESS(Status))
        DPRINT1("Enabling the arrival interface failed 0x%lx\n", Status);

Exit:
    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
}

static
NTSTATUS
NTAPI
IkmdIddPostStartDevice(
    _In_ PVOID Context,
    _In_ NTSTATUS StartStatus)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    IKMD_KMSG_START_COMPLETE Message;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    if (Device->Mode == IKMD_MODE_VIRTUAL)
        return STATUS_SUCCESS;

    RtlZeroMemory(&Message, sizeof(Message));
    Message.Header.Type = IkmdKMsgStartComplete;
    Message.Status = StartStatus;
    Message.AdapterLuid = Device->StartInfo.AdapterLuid;
    Message.TerminalLuid = Device->TerminalLuid;
    Message.ActivityId = Device->ActivityId;
    Message.SessionId = Device->SessionId;

    return IkmdSendMessage(Device,
                           sizeof(Message),
                           &Message,
                           sizeof(Device->StartReply),
                           &Device->StartReply,
                           IkmdStartCompleted,
                           Device,
                           NULL);
}

static CONST IKMD_IDD_INTERFACE IkmdIddInterface =
{
    { sizeof(IKMD_IDD_INTERFACE), 3, NULL, IkmdInterfaceNop, IkmdInterfaceNop },
    IkmdIddSetSwapChainHandle,
    IkmdIddGetOpmMftContext,
    IkmdIddSetPreStartPrivateData,
    IkmdIddReceiveMessage,
    IkmdIddPostStartDevice,
    IkmdIddTerminateOutput,
    IkmdIddGetDisplayCaps,
    IkmdIddGetRenderAdapter,
    IkmdIddGetVirtualMonitorInfo,
    IkmdIddGetPhysicalSizeOverride
};

static CONST IKMD_MIRACAST_INTERFACE IkmdMiracastInterface =
{
    { sizeof(IKMD_MIRACAST_INTERFACE), 1, NULL, IkmdInterfaceNop, IkmdInterfaceNop },
    IkmdMiracastQueryCaps,
    IkmdMiracastCreateContext,
    IkmdMiracastIoControl,
    IkmdMiracastDestroyContext
};

static CONST IKMD_OPM_INTERFACE IkmdOpmInterface =
{
    { sizeof(IKMD_OPM_INTERFACE), 1, NULL, IkmdInterfaceNop, IkmdInterfaceNop },
    IkmdOpmGetCertificateSize,
    IkmdOpmGetCertificate,
    IkmdOpmCreateProtectedOutput,
    IkmdOpmGetRandomNumber,
    IkmdOpmSetSigningKey,
    IkmdOpmGetInformation,
    IkmdOpmGetCoppInformation,
    IkmdOpmConfigure,
    IkmdOpmDestroyProtectedOutput
};

static CONST IKMD_I2C_INTERFACE IkmdI2cInterface =
{
    { sizeof(IKMD_I2C_INTERFACE), 1, NULL, IkmdInterfaceNop, IkmdInterfaceNop },
    IkmdI2cTransmit,
    IkmdI2cReceive
};

static CONST IKMD_I2C2_INTERFACE IkmdI2c2Interface =
{
    { sizeof(IKMD_I2C2_INTERFACE), 2, NULL, IkmdInterfaceNop, IkmdInterfaceNop },
    IkmdI2cTransmit,
    IkmdI2cReceive,
    IkmdI2cTransmitReceive
};

static CONST IKMD_DOD_EXTENDED_INTERFACE IkmdDodExtendedInterface =
{
    { sizeof(IKMD_DOD_EXTENDED_INTERFACE), 1, NULL, IkmdInterfaceNop, IkmdInterfaceNop },
    IkmdDodUpdateMonitorLinkInfo,
    IkmdDodSetTimingsFromVidPn,
    IkmdDodDisplayDetectControl,
    IkmdDodQueryConnectionChange,
    IkmdDodSetTargetAdjustedColorimetry,
    IkmdDodSetTargetGamma
};

static
NTSTATUS
APIENTRY
IkmdDdiQueryInterface(
    _In_ PVOID MiniportDeviceContext,
    _Inout_ PQUERY_INTERFACE QueryInterface)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(MiniportDeviceContext);
    CONST GUID *Type;
    CONST VOID *Table;
    ULONG TableSize;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    if (!QueryInterface || !QueryInterface->InterfaceType)
        return STATUS_INVALID_PARAMETER;

    Type = QueryInterface->InterfaceType;

    if (IsEqualGUID(Type, &GUID_DEVINTERFACE_MIRACAST_DISPLAY) &&
        QueryInterface->Size >= sizeof(IkmdMiracastInterface) &&
        QueryInterface->Version == IkmdMiracastInterface.Head.Version)
    {
        Table = &IkmdMiracastInterface;
        TableSize = sizeof(IkmdMiracastInterface);
    }
    else if (IsEqualGUID(Type, &GUID_IKMD_INDIRECT_DISP_KMD) &&
             QueryInterface->Size >= sizeof(IkmdIddInterface) &&
             QueryInterface->Version == IkmdIddInterface.Head.Version)
    {
        Table = &IkmdIddInterface;
        TableSize = sizeof(IkmdIddInterface);
    }
    else if (IsEqualGUID(Type, &GUID_DEVINTERFACE_OPM) &&
             QueryInterface->Size == sizeof(IkmdOpmInterface) &&
             QueryInterface->Version == IkmdOpmInterface.Head.Version)
    {
        Table = &IkmdOpmInterface;
        TableSize = sizeof(IkmdOpmInterface);
    }
    else if (IsEqualGUID(Type, &GUID_DEVINTERFACE_I2C) &&
             QueryInterface->Size == sizeof(IkmdI2cInterface) &&
             QueryInterface->Version == IkmdI2cInterface.Head.Version)
    {
        Table = &IkmdI2cInterface;
        TableSize = sizeof(IkmdI2cInterface);
    }
    else if (IsEqualGUID(Type, &GUID_IKMD_DOD_EXTENDED) &&
             QueryInterface->Size >= sizeof(IkmdDodExtendedInterface) &&
             QueryInterface->Version == IkmdDodExtendedInterface.Head.Version)
    {
        Table = &IkmdDodExtendedInterface;
        TableSize = sizeof(IkmdDodExtendedInterface);
    }
    else if (IsEqualGUID(Type, &GUID_IKMD_I2C_VERSION_2) &&
             QueryInterface->Size == sizeof(IkmdI2c2Interface) &&
             QueryInterface->Version == IkmdI2c2Interface.Head.Version)
    {
        Table = &IkmdI2c2Interface;
        TableSize = sizeof(IkmdI2c2Interface);
    }
    else
    {
        return STATUS_NOT_SUPPORTED;
    }

    RtlCopyMemory(QueryInterface->Interface, Table, TableSize);
    QueryInterface->Interface->Context = Device;
    return STATUS_SUCCESS;
}

static
NTSTATUS
APIENTRY
IkmdDdiSystemDisplayEnable(
    _In_ PVOID MiniportDeviceContext,
    _In_ D3DDDI_VIDEO_PRESENT_TARGET_ID TargetId,
    _In_ PDXGKARG_SYSTEM_DISPLAY_ENABLE_FLAGS Flags,
    _Out_ UINT *Width,
    _Out_ UINT *Height,
    _Out_ D3DDDIFORMAT *ColorFormat)
{
    UNREFERENCED_PARAMETER(MiniportDeviceContext);
    UNREFERENCED_PARAMETER(TargetId);
    UNREFERENCED_PARAMETER(Flags);
    UNREFERENCED_PARAMETER(Width);
    UNREFERENCED_PARAMETER(Height);
    UNREFERENCED_PARAMETER(ColorFormat);
    return STATUS_NOT_SUPPORTED;
}

static
VOID
APIENTRY
IkmdDdiSystemDisplayWrite(
    _In_ PVOID MiniportDeviceContext,
    _In_reads_bytes_(SourceHeight * SourceStride) PVOID Source,
    _In_ UINT SourceWidth,
    _In_ UINT SourceHeight,
    _In_ UINT SourceStride,
    _In_ UINT PositionX,
    _In_ UINT PositionY)
{
    UNREFERENCED_PARAMETER(MiniportDeviceContext);
    UNREFERENCED_PARAMETER(Source);
    UNREFERENCED_PARAMETER(SourceWidth);
    UNREFERENCED_PARAMETER(SourceHeight);
    UNREFERENCED_PARAMETER(SourceStride);
    UNREFERENCED_PARAMETER(PositionX);
    UNREFERENCED_PARAMETER(PositionY);
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    KMDDOD_INITIALIZATION_DATA InitData;
    NTSTATUS Status;

    if (!DriverObject || !RegistryPath)
        return STATUS_INVALID_PARAMETER;

    IkmdDriverObject = DriverObject;

    Status = IkmdAllocString(&IkmdRegistryPath, RegistryPath->Length);
    if (!NT_SUCCESS(Status))
        return Status;
    RtlCopyUnicodeString(&IkmdRegistryPath, RegistryPath);

    RtlZeroMemory(&InitData, sizeof(InitData));
    InitData.Version = IKMD_INIT_VERSION;
    InitData.DxgkDdiAddDevice = (PDXGKDDI_ADD_DEVICE)IkmdDdiAddDevice;
    InitData.DxgkDdiStartDevice = (PDXGKDDI_START_DEVICE)IkmdDdiStartDevice;
    InitData.DxgkDdiStopDevice = (PDXGKDDI_STOP_DEVICE)IkmdDdiStopDevice;
    InitData.DxgkDdiRemoveDevice = (PDXGKDDI_REMOVE_DEVICE)IkmdDdiRemoveDevice;
    InitData.DxgkDdiDispatchIoRequest = (PDXGKDDI_DISPATCH_IO_REQUEST)IkmdDdiDispatchIoRequest;
    InitData.DxgkDdiQueryChildRelations = (PDXGKDDI_QUERY_CHILD_RELATIONS)IkmdDdiQueryChildRelations;
    InitData.DxgkDdiQueryChildStatus = (PDXGKDDI_QUERY_CHILD_STATUS)IkmdDdiQueryChildStatus;
    InitData.DxgkDdiQueryDeviceDescriptor = (PDXGKDDI_QUERY_DEVICE_DESCRIPTOR)IkmdDdiQueryDeviceDescriptor;
    InitData.DxgkDdiGetChildContainerId = (PDXGKDDI_GET_CHILD_CONTAINER_ID)IkmdDdiGetChildContainerId;
    InitData.DxgkDdiSetPowerState = (PDXGKDDI_SET_POWER_STATE)IkmdDdiSetPowerState;
    InitData.DxgkDdiResetDevice = (PDXGKDDI_RESET_DEVICE)IkmdDdiResetDevice;
    InitData.DxgkDdiUnload = (PDXGKDDI_UNLOAD)IkmdDdiUnload;
    InitData.DxgkDdiQueryInterface = (PDXGKDDI_QUERY_INTERFACE)IkmdDdiQueryInterface;
    InitData.DxgkDdiEscape = (PDXGKDDI_ESCAPE)IkmdDdiEscape;
    InitData.DxgkDdiQueryAdapterInfo = (PDXGKDDI_QUERYADAPTERINFO)IkmdDdiQueryAdapterInfo;
    InitData.DxgkDdiSetPalette = (PDXGKDDI_SETPALETTE)IkmdDdiSetPalette;
    InitData.DxgkDdiSetPointerShape = (PDXGKDDI_SETPOINTERSHAPE)IkmdDdiSetPointerShape;
    InitData.DxgkDdiSetPointerPosition = (PDXGKDDI_SETPOINTERPOSITION)IkmdDdiSetPointerPosition;
    InitData.DxgkDdiInterruptRoutine = (PDXGKDDI_INTERRUPT_ROUTINE)IkmdDdiInterruptRoutine;
    InitData.DxgkDdiDpcRoutine = (PDXGKDDI_DPC_ROUTINE)IkmdDdiResetDevice;
    InitData.DxgkDdiPresentDisplayOnly = (PDXGKDDI_PRESENTDISPLAYONLY)IkmdDdiPresentDisplayOnly;
    InitData.DxgkDdiSystemDisplayEnable = (PDXGKDDI_SYSTEM_DISPLAY_ENABLE)IkmdDdiSystemDisplayEnable;
    InitData.DxgkDdiSystemDisplayWrite = (PDXGKDDI_SYSTEM_DISPLAY_WRITE)IkmdDdiSystemDisplayWrite;
    InitData.DxgkDdiIsSupportedVidPn = (PDXGKDDI_ISSUPPORTEDVIDPN)IkmdDdiIsSupportedVidPn;
    InitData.DxgkDdiRecommendFunctionalVidPn = (PDXGKDDI_RECOMMENDFUNCTIONALVIDPN)IkmdDdiRecommendFunctionalVidPn;
    InitData.DxgkDdiEnumVidPnCofuncModality = (PDXGKDDI_ENUMVIDPNCOFUNCMODALITY)IkmdDdiEnumVidPnCofuncModality;
    InitData.DxgkDdiSetVidPnSourceVisibility = (PDXGKDDI_SETVIDPNSOURCEVISIBILITY)IkmdDdiSetVidPnSourceVisibility;
    InitData.DxgkDdiUpdateActiveVidPnPresentPath = (PDXGKDDI_UPDATEACTIVEVIDPNPRESENTPATH)IkmdDdiUpdateActiveVidPnPresentPath;
    InitData.DxgkDdiRecommendMonitorModes = (PDXGKDDI_RECOMMENDMONITORMODES)IkmdDdiRecommendMonitorModes;
    InitData.DxgkDdiQueryVidPnHWCapability = (PDXGKDDI_QUERYVIDPNHWCAPABILITY)IkmdDdiQueryVidPnHWCapability;

    Status = IkmdInitializeDisplayOnlyDriver(DriverObject, RegistryPath, &InitData);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(IkmdRegistryPath.Buffer, IKMD_TAG);
        RtlZeroMemory(&IkmdRegistryPath, sizeof(IkmdRegistryPath));
    }

    return Status;
}
