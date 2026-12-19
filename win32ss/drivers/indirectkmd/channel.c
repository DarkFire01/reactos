/*
 * PROJECT:     ReactOS Indirect Display Kernel-Mode Driver
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Message channel with the IddCx user-mode framework
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "indirectkmd.h"

#define NDEBUG
#include <debug.h>

/* Shared between a synchronous sender and the completion; whoever drops the last reference frees it */
typedef struct _IKMD_SYNC_WAIT
{
    KEVENT Event;
    NTSTATUS Status;
    LONG References;
} IKMD_SYNC_WAIT, *PIKMD_SYNC_WAIT;

static
VOID
IkmdReleaseSyncWait(
    _In_ PIKMD_SYNC_WAIT Wait)
{
    LONG Count = InterlockedDecrement(&Wait->References);

    ASSERT(Count >= 0);
    if (Count == 0)
        ExFreePoolWithTag(Wait, IKMD_TAG);
}

static
VOID
NTAPI
IkmdSyncCompletion(
    _In_ PVOID Context,
    _In_ PIO_STATUS_BLOCK IoStatus)
{
    PIKMD_SYNC_WAIT Wait = (PIKMD_SYNC_WAIT)Context;

    Wait->Status = IoStatus->Status;
    KeSetEvent(&Wait->Event, IO_NO_INCREMENT, FALSE);
    IkmdReleaseSyncWait(Wait);
}

NTSTATUS
NTAPI
IkmdSendMessage(
    _In_ PIKMD_DEVICE Device,
    _In_ ULONG InputSize,
    _Inout_updates_bytes_(InputSize) PVOID Input,
    _In_ ULONG OutputSize,
    _Out_writes_bytes_opt_(OutputSize) PVOID Output,
    _In_opt_ PIKMD_SEND_COMPLETION Completion,
    _In_opt_ PVOID CompletionContext,
    _Out_opt_ PLONG Sent)
{
    LONG LocalSent = 0;
    PLONG SentFlag;
    NTSTATUS Status;

    PAGED_CODE();

    if (!Device->Idd.SendMessage)
        return STATUS_NOT_SUPPORTED;

    /* Sequence numbers let IddCx replay messages in the order they were issued */
    ExEnterCriticalRegionAndAcquireResourceExclusive(&Device->MessageLock);

    if (InputSize < sizeof(IKMD_MSG_HEADER) || !Input)
    {
        Status = STATUS_INVALID_PARAMETER;
    }
    else
    {
        SentFlag = Sent ? Sent : &LocalSent;

        Device->MessageSequence++;
        ((PIKMD_MSG_HEADER)Input)->Sequence = Device->MessageSequence;
        DPRINT1("Message to IddCx type %lu sequence %lu\n",
                ((PIKMD_MSG_HEADER)Input)->Type,
                ((PIKMD_MSG_HEADER)Input)->Sequence);

        Status = Device->Idd.SendMessage(Device->Idd.Context,
                                         InputSize,
                                         Input,
                                         OutputSize,
                                         Output,
                                         Completion,
                                         CompletionContext,
                                         SentFlag);
        if (!NT_SUCCESS(Status) && !*SentFlag)
            Device->MessageSequence--;
    }

    ExReleaseResourceAndLeaveCriticalRegion(&Device->MessageLock);
    return Status;
}

NTSTATUS
NTAPI
IkmdSendSyncMessage(
    _In_ PIKMD_DEVICE Device,
    _In_ ULONG InputSize,
    _Inout_updates_bytes_(InputSize) PVOID Input,
    _In_ ULONG OutputSize,
    _Out_writes_bytes_opt_(OutputSize) PVOID Output,
    _In_ ULONG TimeoutSeconds)
{
    PIKMD_SYNC_WAIT Wait;
    LARGE_INTEGER Timeout;
    LONG Sent = 0;
    NTSTATUS Status;

    PAGED_CODE();

    /* User mode may call back into the driver while answering */
    if (ExIsResourceAcquiredExclusiveLite(&Device->Lock) || ExIsResourceAcquiredSharedLite(&Device->Lock))
        return STATUS_INVALID_DEVICE_STATE;

    Wait = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*Wait), IKMD_TAG);
    if (!Wait)
        return STATUS_NO_MEMORY;

    Wait->Status = STATUS_SUCCESS;
    Wait->References = 2;
    KeInitializeEvent(&Wait->Event, NotificationEvent, FALSE);

    Status = IkmdSendMessage(Device, InputSize, Input, OutputSize, Output, IkmdSyncCompletion, Wait, &Sent);
    if (NT_SUCCESS(Status))
    {
        if (Status == STATUS_PENDING)
        {
            Timeout.QuadPart = -10000000LL * TimeoutSeconds;
            if (KeWaitForSingleObject(&Wait->Event, Executive, KernelMode, FALSE, &Timeout) != STATUS_SUCCESS)
                Status = STATUS_REQUEST_ABORTED;
            else
                Status = Wait->Status;
        }
    }
    else if (!Sent)
    {
        /* The completion will never run, drop its reference too */
        IkmdReleaseSyncWait(Wait);
    }

    IkmdReleaseSyncWait(Wait);
    return Status;
}

static
NTSTATUS
IkmdHandleMonitorConnect(
    _In_ PIKMD_DEVICE Device,
    _In_ CONST IKMD_UREQ_MONITOR_CONNECT *Request,
    _In_opt_ CONST IKMD_UREQ_VIRTUAL_MONITOR *Virtual)
{
    PIKMD_TARGET Target;
    ULONG Index = Request->TargetIndex;
    PVOID Buffer;
    PWSTR Name;
    NTSTATUS Status;

    if (Index >= Device->NumOutputs)
        return STATUS_INVALID_PARAMETER;

    if ((Request->EdidSize != 0) != (Request->Edid != NULL) || Request->EdidSize > IKMD_MAX_EDID_SIZE)
        return STATUS_INVALID_PARAMETER;

    if ((Request->DisplayIdSize != 0) != (Request->DisplayId != NULL))
        return STATUS_INVALID_PARAMETER;

    if (!Request->Modes || Request->ModeCount < 1 || Request->ModeCount > IKMD_MAX_MODES)
        return STATUS_INVALID_PARAMETER;

    /* Virtual monitors describe themselves through modes only */
    if (Virtual && (Request->HasContainerId || Request->DisplayIdSize || Request->EdidSize))
        return STATUS_ACCESS_DENIED;

    Target = &Device->Targets[Index];

    if (Target->Connected)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (Target->EdidSize < Request->EdidSize)
    {
        if (Target->Edid)
        {
            ExFreePoolWithTag(Target->Edid, IKMD_TAG);
            Target->Edid = NULL;
            Target->EdidSize = 0;
        }

        Target->Edid = ExAllocatePool2(POOL_FLAG_PAGED, Request->EdidSize, IKMD_TAG);
        if (!Target->Edid)
        {
            Status = STATUS_NO_MEMORY;
            goto Cleanup;
        }
    }

    Target->EdidSize = Request->EdidSize;
    if (Request->EdidSize)
    {
        Status = IkmdCopyFromUser(Target->Edid, Request->EdidSize, Request->Edid);
        if (!NT_SUCCESS(Status))
            goto Cleanup;
    }

    if (Target->DisplayId)
    {
        ExFreePoolWithTag(Target->DisplayId, IKMD_TAG);
        Target->DisplayId = NULL;
        Target->DisplayIdSize = 0;
    }

    if (Request->DisplayId)
    {
        Target->DisplayId = ExAllocatePool2(POOL_FLAG_PAGED, Request->DisplayIdSize, IKMD_TAG);
        if (!Target->DisplayId)
        {
            Status = STATUS_NO_MEMORY;
            goto Cleanup;
        }

        Target->DisplayIdSize = Request->DisplayIdSize;
        Status = IkmdCopyFromUser(Target->DisplayId, Request->DisplayIdSize, Request->DisplayId);
        if (!NT_SUCCESS(Status))
            goto Cleanup;
    }

    if (Target->Modes)
    {
        ExFreePoolWithTag(Target->Modes, IKMD_TAG);
        Target->Modes = NULL;
        Target->ModeCount = 0;
    }

    Target->Modes = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(IKMD_MODE) * Request->ModeCount, IKMD_TAG);
    if (!Target->Modes)
    {
        Status = STATUS_NO_MEMORY;
        goto Cleanup;
    }

    Target->ModeCount = Request->ModeCount;
    Status = IkmdCopyFromUser(Target->Modes, sizeof(IKMD_MODE) * Request->ModeCount, Request->Modes);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    Target->ModeChangeEvent = NULL;
    RtlZeroMemory(&Target->VirtualMonitor, sizeof(Target->VirtualMonitor));
    Target->PhysicalWidth = Request->PhysicalWidth;
    Target->PhysicalHeight = Request->PhysicalHeight;

    if (Virtual)
    {
        if (Virtual->ModeChangeEvent)
        {
            Status = ObReferenceObjectByHandle(Virtual->ModeChangeEvent,
                                               EVENT_ALL_ACCESS,
                                               *ExEventObjectType,
                                               UserMode,
                                               (PVOID *)&Target->ModeChangeEvent,
                                               NULL);
            if (!NT_SUCCESS(Status))
            {
                Target->ModeChangeEvent = NULL;
                goto Cleanup;
            }
        }

        Target->VirtualMonitor.Value = Virtual->Value;

        if (Virtual->Kind > 2)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Cleanup;
        }

        Target->VirtualMonitor.Kind = Virtual->Kind;
        if (Virtual->Kind != 2 && Device->LowRights)
        {
            Status = STATUS_ACCESS_DENIED;
            goto Cleanup;
        }

        Buffer = ExAllocatePool2(POOL_FLAG_PAGED, IKMD_VMON_NAME_BYTES, IKMD_TAG);
        if (!Buffer)
        {
            Status = STATUS_NO_MEMORY;
            goto Cleanup;
        }

        Status = IkmdCopyFromUser(Buffer, IKMD_VMON_NAME_BYTES, Virtual->Name);
        if (!NT_SUCCESS(Status))
        {
            ExFreePoolWithTag(Buffer, IKMD_TAG);
            goto Cleanup;
        }

        Name = (PWSTR)Buffer;
        Name[IKMD_VMON_NAME_BYTES / sizeof(WCHAR) - 1] = UNICODE_NULL;
        RtlInitUnicodeString(&Target->VirtualMonitor.Name, Name);
    }

    IkmdUpdateMinBandwidth(Target);
    Target->Connected = 1;
    Target->OutputTechnology = Request->OutputTechnology;

    if (Device->Mode == IKMD_MODE_MIRACAST && Index == 0)
        Device->MiracastMonitorConnected = TRUE;

    Target->HasContainerId = Request->HasContainerId;
    if (Request->HasContainerId)
        Target->ContainerId = Request->ContainerId;

    Status = IkmdQueueConnectionChange(Device, IKMD_CHILD_UID_BASE + Index, Target);
    if (NT_SUCCESS(Status))
    {
        DPRINT1("Monitor connected on target %lu with %lu modes\n", Index, Request->ModeCount);
        if (Device->HpdEnabled && !NT_SUCCESS(IkmdIndicateConnectorChange(Device)))
            DPRINT1("Connector change indication failed\n");
        return Status;
    }

Cleanup:
    IkmdCleanupTarget(Target);
    if (Device->Mode == IKMD_MODE_MIRACAST && Index == 0)
        Device->MiracastMonitorConnected = FALSE;
    return Status;
}

NTSTATUS
NTAPI
IkmdHandleMonitorDisconnect(
    _In_ PIKMD_DEVICE Device,
    _In_ ULONG TargetIndex)
{
    PIKMD_TARGET Target;

    if (TargetIndex >= Device->NumOutputs)
        return STATUS_INVALID_PARAMETER;

    Target = &Device->Targets[TargetIndex];
    if (!Target->Connected)
        return STATUS_SUCCESS;

    IkmdCleanupTarget(Target);

    if (Device->Mode == IKMD_MODE_MIRACAST && TargetIndex == 0)
        Device->MiracastMonitorConnected = FALSE;

    if (NT_SUCCESS(IkmdQueueConnectionChange(Device, IKMD_CHILD_UID_BASE + TargetIndex, Target)) &&
        Device->HpdEnabled &&
        !NT_SUCCESS(IkmdIndicateConnectorChange(Device)))
    {
        DPRINT1("Connector change indication failed\n");
    }

    return STATUS_SUCCESS;
}

static
NTSTATUS
IkmdHandleMonitorUpdate(
    _In_ PIKMD_DEVICE Device,
    _In_ CONST IKMD_UREQ_MONITOR_UPDATE *Request)
{
    PIKMD_TARGET Target;
    NTSTATUS Status;

    if (Request->TargetIndex >= Device->NumOutputs)
        return STATUS_INVALID_PARAMETER;

    if (!Request->Modes || Request->ModeCount < 1 || Request->ModeCount > IKMD_MAX_MODES)
        return STATUS_INVALID_PARAMETER;

    Target = &Device->Targets[Request->TargetIndex];
    if (!Target->Connected)
        return STATUS_INVALID_PARAMETER;

    if (Target->Modes)
    {
        ExFreePoolWithTag(Target->Modes, IKMD_TAG);
        Target->Modes = NULL;
        Target->ModeCount = 0;
    }

    Target->Modes = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(IKMD_MODE) * Request->ModeCount, IKMD_TAG);
    if (!Target->Modes)
        return STATUS_NO_MEMORY;

    Target->ModeCount = Request->ModeCount;
    Status = IkmdCopyFromUser(Target->Modes, sizeof(IKMD_MODE) * Request->ModeCount, Request->Modes);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Target->Modes, IKMD_TAG);
        Target->Modes = NULL;
        Target->ModeCount = 0;
        return Status;
    }

    IkmdUpdateMinBandwidth(Target);

    /* Remote sessions pick the new modes up on their own */
    if (!Device->RemoteSession)
        Status = Device->Idd.ForceDisplaySwitch(Device->Idd.Context);

    return Status;
}

static
NTSTATUS
IkmdHandleDiagDump(
    _In_ PIKMD_DEVICE Device,
    _In_ BOOLEAN Exclusive)
{
    PIKMD_KMSG_DIAG Message;
    ULONG Size;
    ULONG i;
    NTSTATUS Status;

    Size = sizeof(IKMD_DIAG_ENTRY) * (Device->NumOutputs + 1);
    Message = ExAllocatePool2(POOL_FLAG_PAGED, Size, IKMD_MSG_TAG);
    if (!Message)
        return STATUS_NO_MEMORY;

    Message->Header.Type = IkmdKMsgDiagDump;
    Message->Mode = Device->Mode;
    Message->MaxBandwidth = Device->MaxBandwidth;
    Message->Count = Device->NumOutputs;

    for (i = 0; i < Device->NumOutputs; i++)
    {
        Message->Entries[i].SourceId = Device->Targets[i].SourceId;
        Message->Entries[i].Connected = Device->Targets[i].Connected;
        Message->Entries[i].MinBandwidth = Device->Targets[i].MinBandwidth;
        Message->Entries[i].ChildUid = IKMD_CHILD_UID_BASE + i;
        Message->Entries[i].SwapChain = Device->Sources[i].SwapChain;
    }

    /* The synchronous send refuses to run with the adapter lock held */
    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    Status = IkmdSendSyncMessage(Device, Size, Message, 0, NULL, Device->TimeoutDiag);
    if (Exclusive)
        ExEnterCriticalRegionAndAcquireResourceExclusive(&Device->Lock);
    else
        ExEnterCriticalRegionAndAcquireResourceShared(&Device->Lock);

    ExFreePoolWithTag(Message, IKMD_MSG_TAG);
    return Status;
}

NTSTATUS
NTAPI
IkmdIddReceiveMessage(
    _In_ PVOID Context,
    _In_ ULONG InputSize,
    _In_reads_bytes_(InputSize) PVOID Input,
    _In_ ULONG OutputSize,
    _Out_writes_bytes_opt_(OutputSize) PVOID Output,
    _Out_ PULONG OutputWritten)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    BOOLEAN Exclusive;
    BOOLEAN CheckProcess;
    ULONG Type;
    ULONG Written = 0;
    ULONG Index;
    NTSTATUS Status;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    if (!Input || !OutputWritten)
        return STATUS_INVALID_PARAMETER;

    if (InputSize < sizeof(ULONG))
        return STATUS_BUFFER_TOO_SMALL;

    Type = *(PULONG)Input;

    switch (Type)
    {
        case IkmdUReqMonitorConnect:
        case IkmdUReqMonitorDisconnect:
        case IkmdUReqSetOpmContext:
        case IkmdUReqMonitorUpdate:
        case IkmdUReqSetMaxBandwidth:
        case IkmdUReqVirtualMonitorConnect:
        case IkmdUReqVirtualMonitorDisconnect:
            Exclusive = TRUE;
            break;

        default:
            Exclusive = FALSE;
            break;
    }

    /* Diagnostics and virtual monitors may come from outside the IddCx host */
    CheckProcess = (Type != IkmdUReqDiagDump &&
                    Type != IkmdUReqVirtualMonitorConnect &&
                    Type != IkmdUReqVirtualMonitorDisconnect);

    if (Exclusive)
        ExEnterCriticalRegionAndAcquireResourceExclusive(&Device->Lock);
    else
        ExEnterCriticalRegionAndAcquireResourceShared(&Device->Lock);

    if (!Device->ChannelReady && Device->Mode != IKMD_MODE_VIRTUAL)
    {
        ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
        return STATUS_NOT_SUPPORTED;
    }

    if (CheckProcess && Device->HostProcess != PsGetCurrentProcess())
    {
        ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
        return STATUS_ACCESS_DENIED;
    }

    switch (Type)
    {
        case IkmdUReqMonitorConnect:
            if (InputSize < sizeof(IKMD_UREQ_MONITOR_CONNECT))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            Status = IkmdHandleMonitorConnect(Device, Input, NULL);
            break;

        case IkmdUReqVirtualMonitorConnect:
            if (InputSize < sizeof(IKMD_UREQ_VIRTUAL_CONNECT))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            Status = IkmdHandleMonitorConnect(Device,
                                              &((IKMD_UREQ_VIRTUAL_CONNECT *)Input)->Connect,
                                              &((IKMD_UREQ_VIRTUAL_CONNECT *)Input)->Virtual);
            break;

        case IkmdUReqMonitorDisconnect:
        case IkmdUReqVirtualMonitorDisconnect:
            if (InputSize < sizeof(IKMD_UREQ_MONITOR_DISCONNECT))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            Status = IkmdHandleMonitorDisconnect(Device, ((PIKMD_UREQ_MONITOR_DISCONNECT)Input)->TargetIndex);
            break;

        case IkmdUReqSetupCursor:
            if (InputSize < sizeof(IKMD_UREQ_SETUP_CURSOR))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            Status = IkmdHandleSetupCursor(Device, Input);
            break;

        case IkmdUReqQueryCursor:
            if (InputSize < sizeof(IKMD_UREQ_QUERY_CURSOR) || OutputSize < sizeof(IKMD_UREQ_QUERY_CURSOR_OUT))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            Status = IkmdHandleQueryCursor(Device, Input, Output);
            Written = sizeof(IKMD_UREQ_QUERY_CURSOR_OUT);
            break;

        case IkmdUReqSetOpmContext:
            if (InputSize < sizeof(IKMD_UREQ_SET_OPM_CONTEXT))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            Index = ((PIKMD_UREQ_SET_OPM_CONTEXT)Input)->TargetIndex;
            if (Index >= Device->NumOutputs)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }
            Device->Targets[Index].OpmContext = ((PIKMD_UREQ_SET_OPM_CONTEXT)Input)->Context;
            Status = STATUS_SUCCESS;
            break;

        case IkmdUReqMonitorUpdate:
            if (InputSize < sizeof(IKMD_UREQ_MONITOR_UPDATE))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            Status = IkmdHandleMonitorUpdate(Device, Input);
            break;

        case IkmdUReqSetMaxBandwidth:
            if (InputSize < sizeof(IKMD_UREQ_SET_MAX_BANDWIDTH))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            Device->MaxBandwidth = ((PIKMD_UREQ_SET_MAX_BANDWIDTH)Input)->MaxBandwidth;
            Status = Device->Idd.ForceDisplaySwitch(Device->Idd.Context);
            break;

        case IkmdUReqSetSrmList:
            if (InputSize < sizeof(IKMD_UREQ_SRM))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            Status = IkmdHandleSetSrmList(Device, Input);
            break;

        case IkmdUReqGetSrmListVersion:
            if (InputSize < sizeof(IKMD_UREQ_SRM) || OutputSize < sizeof(ULONG))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            Status = IkmdHandleGetSrmListVersion(Device, Input, Output);
            Written = sizeof(ULONG);
            break;

        case IkmdUReqSetLinkInfo:
        {
            PIKMD_UREQ_LINK_INFO Link = Input;

            if (InputSize < sizeof(IKMD_UREQ_LINK_INFO))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            if (Link->TargetIndex >= Device->NumOutputs)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }
            Device->Targets[Link->TargetIndex].WideColorSpace = Link->WideColorSpace;
            Device->Targets[Link->TargetIndex].HighColorSpace = Link->HighColorSpace;
            Device->Targets[Link->TargetIndex].DitheringSupport = Link->DitheringSupport;
            Status = STATUS_SUCCESS;
            break;
        }

        case IkmdUReqDiagDump:
            Status = IkmdHandleDiagDump(Device, Exclusive);
            break;

        default:
            Status = STATUS_INVALID_PARAMETER;
            break;
    }

    *OutputWritten = Written;
    if (!NT_SUCCESS(Status))
        DPRINT("Request %lu failed 0x%lx\n", Type, Status);

    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return Status;
}

NTSTATUS
NTAPI
IkmdIddSetSwapChainHandle(
    _In_ PVOID Context,
    _In_ ULONG SourceIndex,
    _In_opt_ HANDLE SwapChain,
    _In_ LUID RenderAdapter)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    PIKMD_SOURCE Source;
    IKMD_KMSG_SWAPCHAIN Message;
    NTSTATUS Status;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    ExEnterCriticalRegionAndAcquireResourceExclusive(&Device->Lock);

    if (!Device->ChannelReady || !Device->HostProcess)
    {
        Status = STATUS_NOT_SUPPORTED;
        goto Exit;
    }

    if (SourceIndex >= Device->NumOutputs)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    Source = &Device->Sources[SourceIndex];
    if (!Source->HasMode)
    {
        Status = STATUS_GRAPHICS_VIDPN_SOURCE_IN_USE;
        goto Exit;
    }

    RtlZeroMemory(&Message, sizeof(Message));
    Message.Header.Type = IkmdKMsgSetSwapChain;
    Message.SourceIndex = SourceIndex;
    Message.RenderAdapter = RenderAdapter;

    /* Hand the IddCx host its own handle to the swapchain */
    if (SwapChain)
    {
        Status = ObDuplicateObject(PsGetCurrentProcess(),
                                   SwapChain,
                                   Device->HostProcess,
                                   &Message.SwapChain,
                                   GENERIC_READ,
                                   0,
                                   0,
                                   UserMode);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Duplicating swapchain for IddCx failed 0x%lx\n", Status);
            goto Exit;
        }
    }

    Status = IkmdSendMessage(Device, sizeof(Message), &Message, 0, NULL, NULL, NULL, NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Sending swapchain failed 0x%lx\n", Status);
        goto Exit;
    }

    if (Source->RenderAdapter.LowPart != RenderAdapter.LowPart ||
        Source->RenderAdapter.HighPart != RenderAdapter.HighPart)
    {
        IkmdSourcePowerOff(Device, Source);
    }

    Source->SwapChain = SwapChain;
    Source->RenderAdapter = RenderAdapter;
    if (SwapChain)
        IkmdSourcePowerOn(Device, Source);

    Status = STATUS_SUCCESS;

Exit:
    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return Status;
}

NTSTATUS
NTAPI
IkmdIddTerminateOutput(
    _In_ PVOID Context,
    _In_ ULONG SourceIndex)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    IKMD_KMSG_TERMINATE Message;
    NTSTATUS Status;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    ExEnterCriticalRegionAndAcquireResourceExclusive(&Device->Lock);

    if (Device->Mode != IKMD_MODE_MIRACAST)
    {
        RtlZeroMemory(&Message, sizeof(Message));
        Message.Header.Type = IkmdKMsgTerminateOutput;
        Message.SourceIndex = SourceIndex;
        Status = IkmdSendMessage(Device, sizeof(Message), &Message, 0, NULL, NULL, NULL, NULL);
    }
    else
    {
        Status = STATUS_NOT_SUPPORTED;
    }

    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return Status;
}

NTSTATUS
NTAPI
IkmdIddGetDisplayCaps(
    _In_ PVOID Context,
    _Out_ PIKMD_IDD_DISPLAY_CAPS Caps)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    Caps->Caps0 = Device->Caps0;
    Caps->Caps1 = Device->Caps1;
    Caps->Caps2 = Device->Caps2;
    Caps->Caps3 = Device->Caps3;
    Caps->CapsMode = Device->CapsMode;
    Caps->TerminalLuid = Device->TerminalLuid;
    Caps->SessionId = Device->SessionId;
    Caps->Caps4 = Device->Caps4;
    Caps->Caps5 = Device->Caps5;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
IkmdIddGetRenderAdapter(
    _In_ PVOID Context,
    _In_ ULONG SourceIndex,
    _Out_ PLUID RenderAdapter)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    ExEnterCriticalRegionAndAcquireResourceShared(&Device->Lock);

    if (SourceIndex < Device->NumOutputs)
        *RenderAdapter = Device->Sources[SourceIndex].RenderAdapter;
    else
        Status = STATUS_INVALID_PARAMETER;

    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return Status;
}

NTSTATUS
NTAPI
IkmdIddGetVirtualMonitorInfo(
    _In_ PVOID Context,
    _In_ ULONG ChildUid,
    _Out_ PIKMD_IDD_VIRTUAL_MONITOR_INFO Info)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    ULONG Index = ChildUid - IKMD_CHILD_UID_BASE;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    ExEnterCriticalRegionAndAcquireResourceShared(&Device->Lock);

    if (Device->Mode != IKMD_MODE_VIRTUAL || Index >= Device->NumOutputs)
        Status = STATUS_INVALID_PARAMETER;
    else
        *Info = Device->Targets[Index].VirtualMonitor;

    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return Status;
}

NTSTATUS
NTAPI
IkmdIddGetPhysicalSizeOverride(
    _In_ PVOID Context,
    _In_ ULONG ChildUid,
    _Out_ PULONG Width,
    _Out_ PULONG Height)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    ULONG Index = ChildUid - IKMD_CHILD_UID_BASE;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    ExEnterCriticalRegionAndAcquireResourceShared(&Device->Lock);

    if (Index < Device->NumOutputs)
    {
        *Width = Device->Targets[Index].PhysicalWidth;
        *Height = Device->Targets[Index].PhysicalHeight;
    }
    else
    {
        Status = STATUS_INVALID_PARAMETER;
    }

    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return Status;
}
