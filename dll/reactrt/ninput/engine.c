/*
 * PROJECT:     ReactOS Interaction Context Engine
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Digitizer routing, contact tracking and the output filters
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "ninput.h"

#define NI_ROTATION_DEFAULT_DECEL   1.5e-5f

ULONG
NiKindToSlot(
    _In_ ULONG Kind)
{
    switch (Kind)
    {
        case NI_KIND_TOUCH:
            return NI_SLOT_TOUCH;
        case NI_KIND_MOUSE:
            return NI_SLOT_MOUSE;
        case NI_KIND_PEN:
            return NI_SLOT_PEN;
        case NI_KIND_TOUCHPAD:
            return NI_SLOT_TOUCHPAD;
    }
    return NI_KIND_NONE;
}

/** @brief Signed time comparison that treats the most negative difference as positive. */
static
LONG
NiTimeDiff(
    _In_ ULONG Later,
    _In_ ULONG Earlier)
{
    LONG Diff = (LONG)(Later - Earlier);

    if (Diff == (LONG)0x80000000)
        Diff = (LONG)Later;
    return Diff;
}

static
VOID
NiSendToClient(
    _Inout_ PNI_ENGINE Engine,
    _In_ const NI_OUTPUT *Output)
{
    NiContextOutput(Engine->Sink, Output);
}

/* Grouping filter: keeps one group open per interaction and holds the closing marker back while hovering. */

VOID
NiEngineCloseGroup(
    _Inout_ PNI_ENGINE Engine)
{
    NI_OUTPUT Marker;

    if (!Engine->GroupOpen)
        return;

    ZeroMemory(&Marker, sizeof(Marker));
    Marker.Kind = NI_OUT_GROUP;
    Marker.Flags = Engine->GroupSavedFlags | NI_OF_END;
    NiSendToClient(Engine, &Marker);
    Engine->GroupOpen = FALSE;
}

static
VOID
NiGroupInput(
    _Inout_ PNI_ENGINE Engine,
    _In_ const NI_OUTPUT *Output)
{
    if (Output->Kind != NI_OUT_GROUP)
    {
        Engine->GroupInertia = (Output->Flags & NI_OF_INERTIA) != 0;
        Engine->GroupForceClose = Engine->GroupInertia ||
                                  (Output->Kind == NI_OUT_TAP && (Output->Flags & NI_OF_DOUBLE));
        NiSendToClient(Engine, Output);
        return;
    }

    if (!Engine->GroupOpen && (Output->Flags & NI_OF_BEGIN))
    {
        NiSendToClient(Engine, Output);
        Engine->GroupOpen = TRUE;
        Engine->GroupSavedFlags = Output->Flags & ~NI_OF_BEGIN;
    }

    if ((Output->Flags & NI_OF_END) && (!Engine->HoverCount || Engine->GroupForceClose))
    {
        NiSendToClient(Engine, Output);
        Engine->GroupOpen = FALSE;
    }
}

static
VOID
NiGroupFlush(
    _Inout_ PNI_ENGINE Engine)
{
    if (!Engine->HoverCount && !Engine->GroupInertia)
        NiEngineCloseGroup(Engine);
}

/* Coalescing filter: merges consecutive manipulation updates of one pass into a single output. */

static
BOOLEAN
NiSameTransform(
    _In_ const MANIPULATION_TRANSFORM *Left,
    _In_ const MANIPULATION_TRANSFORM *Right)
{
    return Left->translationX == Right->translationX &&
           Left->translationY == Right->translationY &&
           Left->scale == Right->scale &&
           Left->expansion == Right->expansion &&
           Left->rotation == Right->rotation;
}

VOID
NiEngineFlush(
    _Inout_ PNI_ENGINE Engine)
{
    PNI_OUTPUT Pending = &Engine->Pending;
    const MANIPULATION_TRANSFORM *Before = &Engine->PreviousCumulative;

    if (Engine->PendingState != 1)
        return;

    if (Pending->Kind == NI_OUT_MANIPULATION)
    {
        if (!(Pending->Flags & (NI_OF_BEGIN | NI_OF_END | NI_OF_INERTIA)) &&
            NiSameTransform(&Pending->Cumulative, Before))
        {
            return;
        }

        if (!(Pending->Flags & NI_OF_END) && Before->scale != 0.0f)
        {
            Pending->Delta.translationX = Pending->Cumulative.translationX - Before->translationX;
            Pending->Delta.translationY = Pending->Cumulative.translationY - Before->translationY;
            Pending->Delta.scale = Pending->Cumulative.scale / Before->scale;
            Pending->Delta.expansion = Pending->Cumulative.expansion - Before->expansion;
            Pending->Delta.rotation = Pending->Cumulative.rotation - Before->rotation;
        }
    }

    NiGroupInput(Engine, Pending);
    Engine->PendingState = 2;
    if (Pending->Kind == NI_OUT_MANIPULATION)
        Engine->PreviousCumulative = Pending->Cumulative;
}

static
VOID
NiCoalesceReset(
    _Inout_ PNI_ENGINE Engine)
{
    Engine->PendingState = 0;
    ZeroMemory(&Engine->Pending, sizeof(Engine->Pending));
    ZeroMemory(&Engine->PreviousCumulative, sizeof(Engine->PreviousCumulative));
    Engine->PreviousCumulative.scale = 1.0f;
}

static
VOID
NiCoalesceInput(
    _Inout_ PNI_ENGINE Engine,
    _In_ const NI_OUTPUT *Output)
{
    if (Engine->PendingState != 1 ||
        Engine->Pending.Kind != Output->Kind ||
        Engine->Pending.Flags != Output->Flags ||
        (Output->Flags & NI_OF_INERTIA) ||
        Output->Kind == 0x80000000 ||
        Output->Kind == NI_OUT_DRAG)
    {
        NiEngineFlush(Engine);
    }

    Engine->Pending = *Output;
    Engine->PendingState = 1;

    if (Output->Kind == NI_OUT_GROUP && (Output->Flags & NI_OF_END))
    {
        NiEngineFlush(Engine);
        NiCoalesceReset(Engine);
    }
}

/** @brief Queues an output from a recognizer. */
VOID
NiEngineEmit(
    _Inout_ PNI_ENGINE Engine,
    _In_ const NI_OUTPUT *Output)
{
    if (Engine->ResultCount >= NI_MAX_RESULTS)
        NiEngineDrain(Engine);

    Engine->Results[Engine->ResultCount] = *Output;
    Engine->ResultCount++;
}

/** @brief Passes every queued recognizer output through the filters. */
VOID
NiEngineDrain(
    _Inout_ PNI_ENGINE Engine)
{
    ULONG Count = Engine->ResultCount;
    ULONG Index;
    NI_OUTPUT Batch[NI_MAX_RESULTS];

    if (!Count)
        return;

    CopyMemory(Batch, Engine->Results, Count * sizeof(Batch[0]));
    Engine->ResultCount = 0;
    for (Index = 0; Index < Count; Index++)
        NiCoalesceInput(Engine, &Batch[Index]);
}

/* Per digitizer dispatch. */

static
PNI_TOUCH
NiSlotTouch(
    _In_ PNI_ENGINE Engine,
    _In_ ULONG Slot)
{
    return (Slot == NI_SLOT_TOUCHPAD) ? &Engine->Touchpad : &Engine->Touch;
}

static
BOOLEAN
NiSlotInInertia(
    _In_ PNI_ENGINE Engine,
    _In_ ULONG Slot)
{
    switch (Slot)
    {
        case NI_SLOT_MOUSE:
            return Engine->Mouse.Mode == 3 || Engine->Mouse.Mode == 4;
        case NI_SLOT_PEN:
            return Engine->Pen.InInertia;
        case NI_SLOT_TOUCH:
        case NI_SLOT_TOUCHPAD:
            return NiSlotTouch(Engine, Slot)->InInertia;
    }
    return FALSE;
}

static
ULONG
NiSlotTimeToIdle(
    _In_ PNI_ENGINE Engine,
    _In_ ULONG Slot)
{
    switch (Slot)
    {
        case NI_SLOT_MOUSE:
            return NiMouseTimeToIdle(Engine);
        case NI_SLOT_PEN:
            return NiPenTimeToIdle(Engine);
        case NI_SLOT_TOUCH:
        case NI_SLOT_TOUCHPAD:
            return NiTouchTimeToIdle(Engine, NiSlotTouch(Engine, Slot));
    }
    return 0;
}

static
VOID
NiSlotStop(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Slot,
    _In_ ULONG Time)
{
    switch (Slot)
    {
        case NI_SLOT_MOUSE:
            NiMouseStop(Engine, Time);
            break;
        case NI_SLOT_PEN:
            NiPenStop(Engine, Time);
            break;
        case NI_SLOT_TOUCH:
        case NI_SLOT_TOUCHPAD:
            NiTouchStop(Engine, NiSlotTouch(Engine, Slot), Time);
            break;
    }
}

static
VOID
NiSlotTimer(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Slot,
    _In_ ULONG Time)
{
    switch (Slot)
    {
        case NI_SLOT_MOUSE:
            NiMouseTimer(Engine, Time);
            break;
        case NI_SLOT_PEN:
            NiPenTimer(Engine, Time);
            break;
        case NI_SLOT_TOUCH:
        case NI_SLOT_TOUCHPAD:
            NiTouchTimer(Engine, NiSlotTouch(Engine, Slot), Time);
            break;
    }
}

static
VOID
NiSlotReset(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Slot)
{
    switch (Slot)
    {
        case NI_SLOT_MOUSE:
            NiMouseReset(Engine);
            break;
        case NI_SLOT_PEN:
            NiPenReset(Engine);
            break;
        case NI_SLOT_TOUCH:
        case NI_SLOT_TOUCHPAD:
            NiTouchReset(Engine, NiSlotTouch(Engine, Slot));
            break;
    }
}

static
ULONG
NiActiveSlot(
    _In_ PNI_ENGINE Engine)
{
    ULONG Slot = NiKindToSlot(Engine->CurrentKind);

    if (Slot == NI_KIND_NONE)
        Slot = NiKindToSlot(Engine->LastKind);
    return Slot;
}

/** @brief Stops the recognizer of a slot and sends what it produced. */
static
VOID
NiStopSlotAndSend(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Slot,
    _In_ ULONG Time)
{
    NiSlotStop(Engine, Slot, Time);
    NiEngineDrain(Engine);
    NiEngineFlush(Engine);
    NiEngineCloseGroup(Engine);
}

/* Configuration. */

static
VOID
NiConfigureKind(
    _Out_ PNI_KIND_CONFIG Config,
    _In_ ULONG Slot,
    _In_reads_(6) const ULONG *Enable)
{
    ULONG Manipulation = Enable[INTERACTION_ID_MANIPULATION - 1];
    ULONG Tap = Enable[INTERACTION_ID_TAP - 1];
    ULONG Secondary = Enable[INTERACTION_ID_SECONDARY_TAP - 1];
    ULONG Hold = Enable[INTERACTION_ID_HOLD - 1];
    ULONG Drag = Enable[INTERACTION_ID_DRAG - 1];
    ULONG CrossSlide = Enable[INTERACTION_ID_CROSS_SLIDE - 1];

    ZeroMemory(Config, sizeof(*Config));
    Config->Manipulation = (Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION) ?
                           (Manipulation & 0xC0000FFF) : 0;
    Config->ManipulationProcessing = (Config->Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION) != 0;

    if (Slot == NI_SLOT_TOUCHPAD)
        return;

    Config->Tap = (Tap & 1) || (Secondary & 1);
    Config->DoubleTap = (Tap & 1) && (Tap & INTERACTION_CONFIGURATION_FLAG_TAP_DOUBLE);
    Config->SecondaryTap = (Secondary & 1) != 0;
    Config->Drag = (Drag & 1) != 0;

    switch (Slot)
    {
        case NI_SLOT_PEN:
            Config->Hold = (Secondary & 1) || (Hold & 1);
            Config->HoldVisual = TRUE;
            break;

        case NI_SLOT_MOUSE:
            Config->Hold = (Hold & (INTERACTION_CONFIGURATION_FLAG_HOLD | INTERACTION_CONFIGURATION_FLAG_HOLD_MOUSE)) ==
                           (INTERACTION_CONFIGURATION_FLAG_HOLD | INTERACTION_CONFIGURATION_FLAG_HOLD_MOUSE);
            break;

        case NI_SLOT_TOUCH:
            Config->Hold = (Hold & 1) || (Secondary & 1);
            Config->HoldMultiple = (Hold & 1) && (Hold & INTERACTION_CONFIGURATION_FLAG_HOLD_MULTIPLE_FINGER);
            Config->TapMultiple = (Tap & 1) && (Tap & INTERACTION_CONFIGURATION_FLAG_TAP_MULTIPLE_FINGER);
            Config->CrossSlide = (CrossSlide & INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE) ? CrossSlide : 0;
            Config->HoldVisual = TRUE;
            if (Config->HoldMultiple || Config->TapMultiple)
                Config->ManipulationProcessing = TRUE;
            break;
    }
}

/**
 * @brief Derives the per digitizer recognizer settings from the six public configuration entries.
 */
VOID
NiEngineApplyConfiguration(
    _Inout_ PNI_ENGINE Engine,
    _In_reads_(6) const ULONG *Enable)
{
    ULONG Slot;

    for (Slot = 0; Slot < NI_SLOT_COUNT; Slot++)
        NiConfigureKind(&Engine->Config[Slot], Slot, Enable);

    NiManipConfigure(&Engine->Mouse.Manip, Engine->Config[NI_SLOT_MOUSE].Manipulation);
    NiManipConfigure(&Engine->Pen.Manip, Engine->Config[NI_SLOT_PEN].Manipulation);
    NiManipConfigure(&Engine->Touch.Manip, Engine->Config[NI_SLOT_TOUCH].Manipulation);
    NiManipConfigure(&Engine->Touchpad.Manip, Engine->Config[NI_SLOT_TOUCHPAD].Manipulation);
}

VOID
NiEngineResetInertiaRequest(
    _Inout_ PNI_ENGINE Engine)
{
    FLOAT Deceleration = (FLOAT)NiFrictionDeceleration(&Engine->Params);

    Engine->Inertia.Value[0] = -Deceleration;
    Engine->Inertia.Value[1] = -NI_ROTATION_DEFAULT_DECEL;
    Engine->Inertia.Value[2] = -Deceleration;
}

/**
 * @brief Builds the inertia request for a release, letting the context override each dimension.
 */
VOID
NiEngineInertiaRequest(
    _In_ PNI_ENGINE Engine,
    _In_ const MANIPULATION_VELOCITY *Velocity,
    _Out_ NI_INERTIA_REQUEST *Request)
{
    *Request = Engine->Inertia;
    NiContextInertiaSetup(Engine->Sink, Velocity, Request);
}

VOID
NiEngineApplyPivot(
    _Inout_ PNI_ENGINE Engine)
{
    NiManipSetPivot(&Engine->Mouse.Manip, Engine->PivotX, Engine->PivotY, Engine->PivotRadius);
    NiManipSetPivot(&Engine->Pen.Manip, Engine->PivotX, Engine->PivotY, Engine->PivotRadius);
    NiManipSetPivot(&Engine->Touch.Manip, Engine->PivotX, Engine->PivotY, Engine->PivotRadius);
    NiManipSetPivot(&Engine->Touchpad.Manip, Engine->PivotX, Engine->PivotY, Engine->PivotRadius);
}

/** @brief Scales a HIMETRIC length by the factor of the display the current input is on. */
LONG
NiScaleLength(
    _In_ const NI_ENGINE *Engine,
    _In_ LONG Value)
{
    if (!Engine->ScaleDen)
        return Value;
    return (LONG)((LONGLONG)Engine->ScaleNum * Value / Engine->ScaleDen);
}

FLOAT
NiScaleFactor(
    _In_ const NI_ENGINE *Engine)
{
    if (!Engine->ScaleDen)
        return 1.0f;
    return (FLOAT)Engine->ScaleNum / (FLOAT)Engine->ScaleDen;
}

VOID
NiEngineReset(
    _Inout_ PNI_ENGINE Engine)
{
    ULONG Slot;

    Engine->CurrentKind = NI_KIND_NONE;
    Engine->CurrentDevice = NULL;
    Engine->LastKind = NI_KIND_NONE;
    Engine->TrackedCount = 0;
    Engine->HoverCount = 0;
    Engine->ContactCount = 0;
    Engine->ResultCount = 0;
    Engine->LastInputValid = FALSE;
    Engine->LastTimerValid = FALSE;
    Engine->GroupOpen = FALSE;
    Engine->GroupInertia = FALSE;
    Engine->GroupForceClose = FALSE;
    Engine->GroupSavedFlags = 0;
    NiCoalesceReset(Engine);
    NiEngineResetInertiaRequest(Engine);

    Engine->PivotX = 0.0f;
    Engine->PivotY = 0.0f;
    Engine->PivotRadius = -1.0f;
    Engine->ScaleNum = 1;
    Engine->ScaleDen = 1;

    for (Slot = 0; Slot < NI_SLOT_COUNT; Slot++)
        NiSlotReset(Engine, Slot);
    NiEngineApplyPivot(Engine);
}

VOID
NiEngineInitialize(
    _Out_ PNI_ENGINE Engine,
    _In_ PVOID Sink)
{
    ULONG Enable[6] = { 0, 0, 0, 0, 0, 0 };

    ZeroMemory(Engine, sizeof(*Engine));
    Engine->Sink = Sink;
    Engine->Touch.Params = &Engine->Params.Touch;
    Engine->Touchpad.Params = &Engine->Params.Touchpad;
    Engine->Touchpad.Touchpad = TRUE;
    NiParamsInitialize(&Engine->Params);
    NiParamsReadSystem(&Engine->Params);

    NiConverterInit(&Engine->Mouse.Converter, Engine, &Engine->Config[NI_SLOT_MOUSE]);
    NiConverterInit(&Engine->Pen.Converter, Engine, &Engine->Config[NI_SLOT_PEN]);
    NiConverterInit(&Engine->Touch.Converter, Engine, &Engine->Config[NI_SLOT_TOUCH]);
    NiConverterInit(&Engine->Touchpad.Converter, Engine, &Engine->Config[NI_SLOT_TOUCHPAD]);

    NiEngineReset(Engine);
    NiEngineApplyConfiguration(Engine, Enable);
}

/* Contact tracking. */

static
LONG
NiFindTracked(
    _In_ PNI_ENGINE Engine,
    _In_ UINT32 Id)
{
    ULONG Index;

    for (Index = 0; Index < Engine->TrackedCount; Index++)
    {
        if (Engine->Tracked[Index].Id == Id)
            return (LONG)Index;
    }
    return -1;
}

static
VOID
NiDropTracked(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Index)
{
    if (Index + 1 < Engine->TrackedCount)
    {
        MoveMemory(&Engine->Tracked[Index],
                   &Engine->Tracked[Index + 1],
                   (Engine->TrackedCount - Index - 1) * sizeof(Engine->Tracked[0]));
    }
    Engine->TrackedCount -= 1;
}

static
VOID
NiRecountHover(
    _Inout_ PNI_ENGINE Engine)
{
    Engine->HoverCount = Engine->TrackedCount;
}

static
VOID
NiDispatchDown(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Slot,
    _In_ const NI_INPUT *Input)
{
    switch (Slot)
    {
        case NI_SLOT_MOUSE:
            NiMouseDown(Engine, Input);
            break;
        case NI_SLOT_PEN:
            NiPenDown(Engine, Input);
            break;
        default:
            NiTouchDown(Engine, NiSlotTouch(Engine, Slot), Input);
            break;
    }
}

static
VOID
NiDispatchMove(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Slot,
    _In_ const NI_INPUT *Input)
{
    switch (Slot)
    {
        case NI_SLOT_MOUSE:
            NiMouseMove(Engine, Input);
            break;
        case NI_SLOT_PEN:
            NiPenMove(Engine, Input);
            break;
        default:
            NiTouchMove(Engine, NiSlotTouch(Engine, Slot), Input);
            break;
    }
}

static
VOID
NiDispatchUp(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Slot,
    _In_ const NI_INPUT *Input)
{
    switch (Slot)
    {
        case NI_SLOT_MOUSE:
            NiMouseUp(Engine, Input);
            break;
        case NI_SLOT_PEN:
            NiPenUp(Engine, Input);
            break;
        default:
            NiTouchUp(Engine, NiSlotTouch(Engine, Slot), Input);
            break;
    }
}

/** @brief The first contact or wheel notch of a new interaction ends inertia still running on another digitizer. */
static
VOID
NiStartInteraction(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Time)
{
    ULONG Previous = NiKindToSlot(Engine->LastKind);

    if (Engine->LastKind != NI_KIND_NONE &&
        Engine->LastKind != Engine->CurrentKind &&
        Previous != NI_KIND_NONE &&
        NiSlotInInertia(Engine, Previous))
    {
        NiStopSlotAndSend(Engine, Previous, Time);
    }
}

/** @brief Turns one pointer sample into the matching down, move, up or wheel transition. */
static
HRESULT
NiUpdateContact(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Slot,
    _In_ const NI_INPUT *Input)
{
    LONG Index = NiFindTracked(Engine, Input->PointerId);
    BOOLEAN InContact = (Input->Flags & NI_IN_CONTACT) != 0;
    BOOLEAN InRange = (Input->Flags & NI_IN_RANGE) != 0;
    ULONG ContactsBefore = Engine->ContactCount;
    HRESULT Status = S_OK;
    NI_TRACKED *Entry;

    Engine->ScaleNum = Input->ScaleNum;
    Engine->ScaleDen = Input->ScaleDen;

    if (Input->Flags & NI_IN_WHEEL)
    {
        NiStartInteraction(Engine, Input->Time);
        if (Slot == NI_SLOT_MOUSE)
            Status = NiMouseWheel(Engine, Input);
    }
    else if (Index < 0)
    {
        if (InRange)
        {
            if (Engine->TrackedCount >= NI_MANIP_MAX_CONTACTS)
                return E_OUTOFMEMORY;

            Entry = &Engine->Tracked[Engine->TrackedCount];
            Engine->TrackedCount++;
            Entry->Id = Input->PointerId;
            Entry->Flags = Input->Flags;
            Entry->X = Input->X;
            Entry->Y = Input->Y;
            if (InContact)
            {
                Engine->ContactCount++;
                if (!ContactsBefore)
                    NiStartInteraction(Engine, Input->Time);
                NiDispatchDown(Engine, Slot, Input);
            }
            else
            {
                NiRecountHover(Engine);
            }
        }
        else if (!Engine->ContactCount)
        {
            Engine->CurrentKind = NI_KIND_NONE;
            Engine->CurrentDevice = NULL;
        }
    }
    else
    {
        Entry = &Engine->Tracked[Index];
        if (Entry->Flags & NI_IN_CONTACT)
        {
            if (InContact)
            {
                NiDispatchMove(Engine, Slot, Input);
            }
            else
            {
                Engine->ContactCount -= 1;
                NiDispatchUp(Engine, Slot, Input);
            }
        }
        else if (InContact)
        {
            Engine->ContactCount++;
            if (!ContactsBefore)
                NiStartInteraction(Engine, Input->Time);
            NiDispatchDown(Engine, Slot, Input);
        }

        Index = NiFindTracked(Engine, Input->PointerId);
        if (Index >= 0)
        {
            Entry = &Engine->Tracked[Index];
            Entry->Flags = Input->Flags;
            Entry->X = Input->X;
            Entry->Y = Input->Y;
            if (!InRange && !InContact)
            {
                NiDropTracked(Engine, (ULONG)Index);
                NiRecountHover(Engine);
            }
        }
    }

    if (ContactsBefore != Engine->ContactCount || (Input->Flags & NI_IN_WHEEL))
    {
        if (!Engine->ContactCount)
        {
            Engine->LastKind = Engine->CurrentKind;
            Engine->CurrentKind = NI_KIND_NONE;
            Engine->CurrentDevice = NULL;
        }
    }

    return Status;
}

/** @brief Ends whatever interaction is active, as when input is canceled. */
HRESULT
NiEngineStop(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Time)
{
    ULONG Slot = NiKindToSlot(Engine->CurrentKind);
    INTERACTION_STATE State;
    ULONG Deadline;

    if (Slot == NI_KIND_NONE)
    {
        Slot = NiKindToSlot(Engine->LastKind);
        if (Slot == NI_KIND_NONE)
            return S_OK;

        NiEngineGetState(Engine, &State, &Deadline);
        if (State != INTERACTION_STATE_IN_INTERACTION)
            return S_OK;
    }

    NiStopSlotAndSend(Engine, Slot, Time);

    Engine->CurrentKind = NI_KIND_NONE;
    Engine->CurrentDevice = NULL;
    Engine->LastKind = NI_KIND_NONE;
    Engine->TrackedCount = 0;
    Engine->HoverCount = 0;
    Engine->ContactCount = 0;
    Engine->LastInputValid = FALSE;
    Engine->LastTimerValid = FALSE;
    return S_OK;
}

/**
 * @brief Feeds a block of frames, newest first, into the recognizer for the digitizer kind.
 */
HRESULT
NiEngineInput(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Kind,
    _In_ HANDLE Device,
    _In_ UINT32 PointerCount,
    _In_ UINT32 FrameCount,
    _In_reads_(PointerCount * FrameCount) const NI_INPUT *Inputs)
{
    ULONG Slot = NiKindToSlot(Kind);
    HRESULT Status = S_OK;
    UINT32 Total = PointerCount * FrameCount;
    UINT32 Index;
    LONG Frame;
    UINT32 Pointer;
    ULONG FrameTime;
    UINT32 OnlyId;

    if (Slot == NI_KIND_NONE)
        return E_INVALIDARG;

    if (Engine->ContactCount && (Kind != Engine->CurrentKind || Device != Engine->CurrentDevice))
        return NI_E_MULTIMODAL;

    if (!Engine->ContactCount)
    {
        Engine->CurrentKind = Kind;
        Engine->CurrentDevice = Device;
    }

    for (Index = 0; Index < Total; Index++)
    {
        if (Inputs[Index].Flags & NI_IN_CANCEL)
            return NiEngineStop(Engine, Inputs[Index].Time);
    }

    if (!PointerCount || !FrameCount)
    {
        Status = E_INVALIDARG;
        goto Done;
    }

    if (!Engine->TrackedCount)
    {
        Engine->LastInputValid = FALSE;
        Engine->LastTimerValid = FALSE;
    }

    for (Frame = (LONG)FrameCount - 1; Frame >= 0; Frame -= 1)
    {
        const NI_INPUT *Row = &Inputs[(ULONG)Frame * PointerCount];

        FrameTime = Row[0].Time;
        for (Pointer = 1; Pointer < PointerCount; Pointer++)
        {
            if (NiTimeDiff(FrameTime, Row[Pointer].Time) >= 0)
                FrameTime = Row[Pointer].Time;
        }

        if (Engine->LastInputValid && NiTimeDiff(FrameTime, Engine->LastInputTime) < 0)
        {
            Status = NI_E_OUT_OF_ORDER;
            goto Done;
        }
        Engine->LastInputValid = TRUE;
        Engine->LastInputTime = FrameTime;

        for (Pointer = 1; Pointer < PointerCount; Pointer++)
        {
            if (Row[Pointer].Time != Row[0].Time)
            {
                Status = NI_E_FRAME;
                goto Done;
            }
        }
    }

    for (Frame = (LONG)FrameCount - 1; Frame >= 0 && SUCCEEDED(Status); Frame -= 1)
    {
        const NI_INPUT *Row = &Inputs[(ULONG)Frame * PointerCount];

        /* A pen only ever drives one pointer: the tracked one, or the first one seen. */
        OnlyId = (UINT32)-1;
        if (Engine->CurrentKind == NI_KIND_PEN || (Engine->CurrentKind == NI_KIND_NONE && Kind == NI_KIND_PEN))
        {
            if (Engine->TrackedCount == 1)
                OnlyId = Engine->Tracked[0].Id;
            else if (!Engine->TrackedCount)
                OnlyId = Row[0].PointerId;
        }

        for (Pointer = 0; Pointer < PointerCount && SUCCEEDED(Status); Pointer++)
        {
            NI_INPUT Sample = Row[Pointer];

            if (Engine->CurrentKind == NI_KIND_NONE)
            {
                Engine->CurrentKind = Kind;
                Engine->CurrentDevice = Device;
            }

            /* A mouse is only in range while a button holds it in contact. */
            if (Engine->CurrentKind == NI_KIND_MOUSE)
            {
                if (Sample.Flags & NI_IN_CONTACT)
                    Sample.Flags |= NI_IN_RANGE;
                else
                    Sample.Flags &= ~NI_IN_RANGE;
            }

            if (OnlyId != (UINT32)-1 && Sample.PointerId != OnlyId)
                continue;

            Status = NiUpdateContact(Engine, Slot, &Sample);
            if (SUCCEEDED(Status))
                NiEngineDrain(Engine);
            else
                Engine->ResultCount = 0;
        }
    }

Done:
    NiEngineFlush(Engine);
    NiGroupFlush(Engine);
    return Status;
}

/**
 * @brief Advances timers and inertia of the active or most recent digitizer.
 */
HRESULT
NiEngineTimer(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Time)
{
    ULONG Slot;

    if (Engine->ContactCount > 1)
        return S_OK;

    Slot = NiActiveSlot(Engine);
    if (Slot == NI_KIND_NONE)
        return S_OK;

    if (Engine->LastTimerValid && NiTimeDiff(Time, Engine->LastTimerTime) < 0)
        return NI_E_OUT_OF_ORDER;

    Engine->LastTimerValid = TRUE;
    Engine->LastTimerTime = Time;

    NiSlotTimer(Engine, Slot, Time);
    NiEngineDrain(Engine);
    NiEngineFlush(Engine);
    NiGroupFlush(Engine);
    return S_OK;
}

HRESULT
NiEngineGetState(
    _In_ PNI_ENGINE Engine,
    _Out_ INTERACTION_STATE *State,
    _Out_ ULONG *Deadline)
{
    ULONG Slot;
    ULONG Idle;

    *State = INTERACTION_STATE_IDLE;
    *Deadline = 0;

    if (NiKindToSlot(Engine->CurrentKind) != NI_KIND_NONE)
    {
        *State = INTERACTION_STATE_IN_INTERACTION;
        return S_OK;
    }

    Slot = NiKindToSlot(Engine->LastKind);
    if (Slot == NI_KIND_NONE)
        return S_OK;

    if (Engine->Config[Slot].Tap && Engine->Config[Slot].DoubleTap)
    {
        Idle = NiSlotTimeToIdle(Engine, Slot);
        if (Idle)
        {
            *State = INTERACTION_STATE_POSSIBLE_DOUBLE_TAP;
            *Deadline = Idle;
        }
    }

    if (NiSlotInInertia(Engine, Slot))
    {
        *State = INTERACTION_STATE_IN_INTERACTION;
        *Deadline = 0;
    }

    return S_OK;
}

BOOLEAN
NiEngineInInertia(
    _In_ PNI_ENGINE Engine)
{
    ULONG Slot;

    if (Engine->LastKind == NI_KIND_NONE)
        return FALSE;

    Slot = NiKindToSlot(Engine->LastKind);
    return Slot != NI_KIND_NONE && NiSlotInInertia(Engine, Slot);
}

/**
 * @brief Inertia of the active or most recent digitizer, or NULL when nothing coasts.
 */
PNI_INERTIA
NiEngineActiveInertia(
    _In_ PNI_ENGINE Engine)
{
    ULONG Slot = NiActiveSlot(Engine);

    if (Slot == NI_KIND_NONE || !NiSlotInInertia(Engine, Slot))
        return NULL;

    switch (Slot)
    {
        case NI_SLOT_MOUSE:
            return (Engine->Mouse.Mode == 4) ? &Engine->Mouse.Inertia : NULL;
        case NI_SLOT_PEN:
            return &Engine->Pen.Inertia;
        default:
            return &NiSlotTouch(Engine, Slot)->Inertia;
    }
}

/**
 * @brief Applies a changed inertia request to the inertia that is running now.
 */
VOID
NiEngineRetargetInertia(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Dimension)
{
    PNI_INERTIA Inertia = NiEngineActiveInertia(Engine);
    NI_INERTIA_REQUEST Request;

    if (!Inertia || !Inertia->Running)
        return;

    NiEngineInertiaRequest(Engine, &Inertia->Velocity, &Request);
    if (Request.Value[Dimension] != 0.0f)
        NiInertiaRetarget(Inertia, Dimension, Request.Value[Dimension]);
}

/**
 * @brief Predicts the rest of the running inertia, including the animated wheel.
 */
HRESULT
NiEngineGetInertiaEnd(
    _In_ PNI_ENGINE Engine,
    _Out_opt_ MANIPULATION_TRANSFORM *Remaining,
    _Out_opt_ UINT32 *TranslationTime,
    _Out_opt_ UINT32 *RotationTime,
    _Out_opt_ UINT32 *ExpansionTime)
{
    PNI_INERTIA Inertia;
    ULONG Slot = NiActiveSlot(Engine);
    PNI_WHEEL Wheel = &Engine->Mouse.Wheel;
    UINT32 Left;

    if (Slot == NI_SLOT_MOUSE && Engine->Mouse.Mode == 3)
    {
        Left = ((LONG)(Wheel->End - Wheel->LastTime) > 0) ? Wheel->End - Wheel->LastTime : 0;
        if (Remaining)
        {
            ZeroMemory(Remaining, sizeof(*Remaining));
            Remaining->scale = 1.0f;
            if (Wheel->Mode == 0 && Wheel->Direction == 0)
                Remaining->translationY = Wheel->Remaining;
            else if (Wheel->Mode == 0)
                Remaining->translationX = Wheel->Remaining;
            else if (Wheel->Mode == 2)
                Remaining->rotation = Wheel->Remaining;
            else
                Remaining->expansion = Wheel->Remaining;
        }
        if (TranslationTime)
            *TranslationTime = (Wheel->Mode == 0) ? Left : 0;
        if (RotationTime)
            *RotationTime = (Wheel->Mode == 2) ? Left : 0;
        if (ExpansionTime)
            *ExpansionTime = (Wheel->Mode == 1) ? Left : 0;
        return S_OK;
    }

    Inertia = NiEngineActiveInertia(Engine);
    if (!Inertia)
        return NI_E_ILLEGAL_STATE;

    NiInertiaGetEnd(Inertia, Remaining, TranslationTime, RotationTime, ExpansionTime);
    return S_OK;
}

/**
 * @brief Pins the inertia clock so the next timer call continues from Time.
 */
HRESULT
NiEngineSetInertiaInitialTime(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Time)
{
    PNI_INERTIA Inertia = NiEngineActiveInertia(Engine);

    if (!Inertia)
        return NI_E_ILLEGAL_STATE;

    NiInertiaAlign(Inertia, Time);
    return S_OK;
}

/**
 * @brief Predicted manipulation offset for the digitizer currently driving the engine.
 *
 * Only touch screens predict; every other digitizer reports an identity transform.
 */
HRESULT
NiEngineOutputPrediction(
    _In_ PNI_ENGINE Engine,
    _In_ ULONG Ahead,
    _In_ ULONG Frame,
    _Out_ MANIPULATION_TRANSFORM *Transform)
{
    ULONG Kind = Engine->CurrentKind;

    ZeroMemory(Transform, sizeof(*Transform));
    Transform->scale = 1.0f;

    if (Kind == NI_KIND_NONE)
        Kind = Engine->LastKind;
    if (Kind == NI_KIND_NONE)
        return NI_E_ILLEGAL_STATE;

    if (Kind == NI_KIND_TOUCH)
        NiTouchPredict(&Engine->Touch, Ahead, Frame, Transform);
    return S_OK;
}
