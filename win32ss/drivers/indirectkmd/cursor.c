/*
 * PROJECT:     ReactOS Indirect Display Kernel-Mode Driver
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Hardware cursor forwarding to the IddCx host
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "indirectkmd.h"

#define NDEBUG
#include <debug.h>

static
ULONG
IkmdShapeBytes(
    _In_ ULONG Flags,
    _In_ ULONG Pitch,
    _In_ ULONG Height)
{
    ULONG Bytes = Pitch * Height;

    /* Monochrome shapes carry an AND mask and an XOR mask */
    if (Flags & IKMD_POINTER_MONOCHROME)
        Bytes *= 2;

    return Bytes;
}

NTSTATUS
APIENTRY
IkmdDdiSetPointerPosition(
    _In_ CONST HANDLE hAdapter,
    _In_ CONST IKMD_POINTER_POSITION *Position)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(hAdapter);
    PIKMD_SOURCE Source;
    BOOLEAN Always;
    ULONG WasVisible;
    ULONG IsVisible;
    NTSTATUS Status = STATUS_SUCCESS;

    if (!Device || !Position || Position->VidPnSourceId >= Device->NumOutputs)
        return STATUS_INVALID_PARAMETER;

    Source = &Device->Sources[Position->VidPnSourceId];
    ExAcquireFastMutex(&Source->CursorLock);

    if (!Source->CursorEnabled)
    {
        if (Position->Flags & IKMD_POSITION_VISIBLE)
            Status = STATUS_NOT_SUPPORTED;
        goto Exit;
    }

    WasVisible = Source->Position.Flags & IKMD_POSITION_VISIBLE;
    IsVisible = Position->Flags & IKMD_POSITION_VISIBLE;

    /* Remote sessions only care about visibility toggles unless told otherwise */
    Always = Device->ExtraPointerUpdates ||
             !Device->RemoteSession ||
             (Position->Flags & IKMD_POSITION_PROCEDURAL);

    if (!Always && WasVisible == IsVisible)
        goto Exit;

    Source->Position = *Position;
    Source->CursorVisible = (Always || WasVisible == IsVisible) ? 1 : 0;

    if (Device->HidePointerOnToggle &&
        Device->RemoteSession &&
        !(Position->Flags & IKMD_POSITION_PROCEDURAL) &&
        WasVisible != IsVisible)
    {
        Source->Position.X = IKMD_HIDDEN_POINTER_COORD;
        Source->Position.Y = IKMD_HIDDEN_POINTER_COORD;
    }

    Source->PositionId++;
    if (Source->CursorEvent)
        KeSetEvent(Source->CursorEvent, IO_NO_INCREMENT, FALSE);

Exit:
    ExReleaseFastMutex(&Source->CursorLock);
    return Status;
}

NTSTATUS
APIENTRY
IkmdDdiSetPointerShape(
    _In_ CONST HANDLE hAdapter,
    _In_ CONST IKMD_POINTER_SHAPE *Shape)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(hAdapter);
    PIKMD_SOURCE Source;
    BOOLEAN Supported;
    ULONG Bytes;
    NTSTATUS Status = STATUS_SUCCESS;

    if (!Device || !Shape || Shape->VidPnSourceId >= Device->NumOutputs)
        return STATUS_INVALID_PARAMETER;

    Source = &Device->Sources[Shape->VidPnSourceId];
    ExAcquireFastMutex(&Source->CursorLock);

    Supported = ((Shape->Flags & IKMD_POINTER_COLOR) && Source->CursorColor) ||
                ((Shape->Flags & IKMD_POINTER_MASKED_COLOR) && Source->CursorMaskedColor) ||
                ((Shape->Flags & IKMD_POINTER_MONOCHROME) && Source->CursorMonochrome);

    if (!Source->CursorEnabled ||
        !Supported ||
        Shape->Width > Source->CursorMaxWidth ||
        Shape->Height > Source->CursorMaxHeight)
    {
        Status = STATUS_NOT_SUPPORTED;
        goto Exit;
    }

    Bytes = IkmdShapeBytes(Shape->Flags, Shape->Pitch, Shape->Height);

    /* Keep the old buffer when it is large enough */
    if (!Source->ShapeBuffer || Source->ShapeBufferSize < Bytes)
    {
        if (Source->ShapeBuffer)
            ExFreePoolWithTag(Source->ShapeBuffer, IKMD_TAG);

        Source->ShapeBufferSize = 0;
        Source->ShapeBuffer = ExAllocatePool2(POOL_FLAG_PAGED, Bytes, IKMD_TAG);
        if (!Source->ShapeBuffer)
        {
            Status = STATUS_NO_MEMORY;
            goto Exit;
        }

        Source->ShapeBufferSize = Bytes;
    }

    RtlCopyMemory(Source->ShapeBuffer, Shape->pPixels, Bytes);

    Source->Shape = *Shape;
    Source->Shape.pPixels = Source->ShapeBuffer;
    Source->ShapeId++;

    if (Source->CursorEvent)
        KeSetEvent(Source->CursorEvent, IO_NO_INCREMENT, FALSE);

Exit:
    ExReleaseFastMutex(&Source->CursorLock);
    return Status;
}

NTSTATUS
NTAPI
IkmdHandleSetupCursor(
    _In_ PIKMD_DEVICE Device,
    _In_ CONST IKMD_UREQ_SETUP_CURSOR *Request)
{
    PIKMD_SOURCE Source;
    PKEVENT Event = NULL;
    NTSTATUS Status = STATUS_SUCCESS;

    if (Request->SourceIndex >= Device->NumOutputs)
        return STATUS_INVALID_PARAMETER;

    Source = &Device->Sources[Request->SourceIndex];

    if (Request->CursorEvent)
    {
        Status = ObReferenceObjectByHandle(Request->CursorEvent,
                                           SYNCHRONIZE,
                                           *ExEventObjectType,
                                           UserMode,
                                           (PVOID *)&Event,
                                           NULL);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    ExAcquireFastMutex(&Source->CursorLock);

    if (Source->CursorEvent)
        ObDereferenceObject(Source->CursorEvent);

    Source->CursorEvent = Event;

    /* Wake the host so it picks up the new setup */
    if (Event)
        KeSetEvent(Event, IO_NO_INCREMENT, FALSE);

    Source->CursorEnabled = Request->Enabled;
    Source->CursorColor = Request->ColorSupported;
    Source->CursorMaskedColor = Request->MaskedColorSupported;
    Source->CursorMonochrome = Request->MonochromeSupported;
    Source->CursorMaxWidth = Request->MaxWidth;
    Source->CursorMaxHeight = Request->MaxHeight;

    if (Device->Idd.NotifyCursorSupportChange)
    {
        Device->Idd.NotifyCursorSupportChange(Device->Idd.Context,
                                              Request->SourceIndex,
                                              Device->RemoteSession != FALSE,
                                              Request->NotifyArgument != 0);
    }

    ExReleaseFastMutex(&Source->CursorLock);
    return Status;
}

NTSTATUS
NTAPI
IkmdHandleQueryCursor(
    _In_ PIKMD_DEVICE Device,
    _In_ CONST IKMD_UREQ_QUERY_CURSOR *Request,
    _Out_ PIKMD_UREQ_QUERY_CURSOR_OUT Reply)
{
    PIKMD_TARGET Target;
    PIKMD_SOURCE Source;
    ULONG Bytes;
    NTSTATUS Status = STATUS_SUCCESS;

    if (Request->TargetIndex >= Device->NumOutputs)
        return STATUS_INVALID_PARAMETER;

    Target = &Device->Targets[Request->TargetIndex];
    if (Target->SourceId == D3DDDI_ID_UNINITIALIZED)
        return STATUS_GRAPHICS_PATH_NOT_IN_TOPOLOGY;

    Source = &Device->Sources[Target->SourceId];
    RtlZeroMemory(Reply, sizeof(*Reply));

    ExAcquireFastMutex(&Source->CursorLock);

    Reply->X = Source->Position.X;
    Reply->Y = Source->Position.Y;
    Reply->PositionFlags = Source->Position.Flags;
    Reply->PositionId = Source->PositionId;
    Reply->Visible = Source->CursorVisible;
    Reply->ShapeFlags = Source->Shape.Flags;
    Reply->ShapeWidth = Source->Shape.Width;
    Reply->ShapeHeight = Source->Shape.Height;
    Reply->ShapePitch = Source->Shape.Pitch;
    Reply->ShapeId = Source->ShapeId;
    Reply->XHot = Source->Shape.XHot;
    Reply->YHot = Source->Shape.YHot;
    Reply->SdrWhiteLevel = Target->SdrWhiteLevel;

    /* Only ship the pixels when the host has an older shape */
    if (Request->LastShapeId != Source->ShapeId)
    {
        Bytes = IkmdShapeBytes(Source->Shape.Flags, Source->Shape.Pitch, Source->Shape.Height);
        if (Bytes)
        {
            if (!Source->ShapeBuffer || !Request->ShapeBuffer || Request->ShapeBufferSize < Bytes)
                Status = STATUS_BUFFER_TOO_SMALL;
            else
                Status = IkmdCopyToUser(Source->ShapeBuffer, Bytes, Request->ShapeBuffer);
        }
    }

    ExReleaseFastMutex(&Source->CursorLock);
    return NT_SUCCESS(Status) ? STATUS_SUCCESS : Status;
}
