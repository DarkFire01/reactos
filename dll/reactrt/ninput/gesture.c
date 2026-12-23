/*
 * PROJECT:     ReactOS Interaction Context Engine
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Tap, hold, drag and manipulation recognizers for mouse, pen and touch
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "ninput.h"

#define NI_MOUSE_HOLD_TIME       1000
#define NI_MOUSE_IDLE            0
#define NI_MOUSE_HELD            1
#define NI_MOUSE_DOWN            2
#define NI_MOUSE_DRAG            3
#define NI_MOUSE_DOUBLE          4

#define NI_MODE_NONE             0
#define NI_MODE_LEFT             1
#define NI_MODE_RIGHT            2
#define NI_MODE_WHEEL            3
#define NI_MODE_INERTIA          4

#define NI_STROKE_NORMAL         0
#define NI_STROKE_DRAG_NOW       1
#define NI_STROKE_HOLD_END       4

#define NI_TOUCH_IDLE            0
#define NI_TOUCH_PRESSED         17
#define NI_TOUCH_MOVING          34

#define NI_TF_HOLD_END           0x02
#define NI_TF_NO_MANIP           0x04
#define NI_TF_DOUBLE             0x08
#define NI_TF_NO_HOLD            0x10

#define NI_CROSS_NONE            0
#define NI_CROSS_START           1
#define NI_CROSS_MIDDLE          2
#define NI_CROSS_REARRANGE       3

#define NI_CROSS_DAMPING         0.15f

#define NI_INERTIA_FLAGS         (INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_INERTIA | \
                                  INTERACTION_CONFIGURATION_FLAG_MANIPULATION_ROTATION_INERTIA | \
                                  INTERACTION_CONFIGURATION_FLAG_MANIPULATION_SCALING_INERTIA)

static
LONG
NiAbs(
    _In_ LONG Value)
{
    return (Value < 0) ? -Value : Value;
}

static
double
NiDistance(
    _In_ LONG X1,
    _In_ LONG Y1,
    _In_ LONG X2,
    _In_ LONG Y2)
{
    double DeltaX = (double)X1 - (double)X2;
    double DeltaY = (double)Y1 - (double)Y2;

    return sqrt(DeltaX * DeltaX + DeltaY * DeltaY);
}

static
LONG
NiHimetric(
    _In_ LONG Pixels,
    _In_ LONG Dpi)
{
    return (LONG)((ULONG)(NI_HIMETRIC_PER_INCH * Pixels) / (ULONG)max(Dpi, 1));
}

/* Recognizer event converter. */

VOID
NiConverterInit(
    _Out_ PNI_CONVERTER Converter,
    _In_ PNI_ENGINE Engine,
    _In_ PNI_KIND_CONFIG Config)
{
    ZeroMemory(Converter, sizeof(*Converter));
    Converter->Engine = Engine;
    Converter->Config = Config;
}

static
BOOLEAN
NiConverterIsTouch(
    _In_ PNI_CONVERTER Converter)
{
    return Converter == &Converter->Engine->Touch.Converter ||
           Converter == &Converter->Engine->Touchpad.Converter;
}

static
VOID
NiConverterEmit(
    _Inout_ PNI_CONVERTER Converter,
    _In_ ULONG Kind,
    _In_ ULONG Flags,
    _In_ LONG X,
    _In_ LONG Y)
{
    NI_OUTPUT Output;

    ZeroMemory(&Output, sizeof(Output));
    Output.Kind = Kind;
    Output.Flags = Flags;
    Output.X = (FLOAT)X;
    Output.Y = (FLOAT)Y;
    Output.Delta.scale = 1.0f;
    Output.Cumulative.scale = 1.0f;
    NiEngineEmit(Converter->Engine, &Output);
}

/** @brief Opens a group, reusing a group that was just closed instead of starting a new one. */
static
VOID
NiConverterBegin(
    _Inout_ PNI_CONVERTER Converter,
    _In_ LONG X,
    _In_ LONG Y)
{
    PNI_ENGINE Engine = Converter->Engine;

    if (Engine->ResultCount &&
        Engine->Results[Engine->ResultCount - 1].Kind == NI_OUT_GROUP &&
        (Engine->Results[Engine->ResultCount - 1].Flags & NI_OF_END))
    {
        Engine->ResultCount -= 1;
    }
    else
    {
        NiConverterEmit(Converter, NI_OUT_GROUP, NI_OF_BEGIN, X, Y);
    }
    Converter->GroupOpen = TRUE;
}

static
VOID
NiConverterEnd(
    _Inout_ PNI_CONVERTER Converter,
    _In_ LONG X,
    _In_ LONG Y)
{
    NiConverterEmit(Converter, NI_OUT_GROUP, NI_OF_END, X, Y);
    Converter->GroupOpen = FALSE;
}

/** @brief Ends a running hold or drag without closing the group. */
static
VOID
NiConverterFinishCurrent(
    _Inout_ PNI_CONVERTER Converter,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ BOOLEAN Cancel)
{
    ULONG Flags = NI_OF_END | (Cancel ? NI_OF_CANCEL : 0);
    ULONG Current = Converter->Current;

    if (Current == NI_OUT_HOLD)
        NiConverterEmit(Converter, NI_OUT_HOLD, Flags, X, Y);
    else if (Current == NI_OUT_DRAG)
        NiConverterEmit(Converter, NI_OUT_DRAG, Flags | (Converter->RightDrag ? NI_OF_SECONDARY : 0), X, Y);
    else if (Current == NI_OUT_HOLD_VISUAL)
        NiConverterEmit(Converter, NI_OUT_HOLD_VISUAL, Flags, X, Y);

    Converter->Current = 0;
    Converter->RightDrag = FALSE;

    /* The hold animation owns its group, so ending it closes the group too */
    if (Current == NI_OUT_HOLD_VISUAL && Converter->GroupOpen)
        NiConverterEnd(Converter, X, Y);
}

/**
 * @brief Turns a recognizer event into bracketed tap, hold and drag outputs.
 */
VOID
NiConverterProcess(
    _Inout_ PNI_CONVERTER Converter,
    _In_ ULONG Event,
    _In_ LONG X,
    _In_ LONG Y)
{
    PNI_KIND_CONFIG Config = Converter->Config;
    BOOLEAN Touch = NiConverterIsTouch(Converter);
    ULONG Flags;

    switch (Event)
    {
        case NI_EV_NONE:
            /* A move while dragging reports the drag position */
            if (Converter->Current == NI_OUT_DRAG && Config->Drag && !Touch)
                NiConverterEmit(Converter, NI_OUT_DRAG, 0, X, Y);
            break;

        case NI_EV_DOWN_BEGIN:
        case NI_EV_HOLD_VISUAL:
            if (Converter->Current)
            {
                NiConverterFinishCurrent(Converter, X, Y, TRUE);
                if (Converter->GroupOpen)
                    NiConverterEnd(Converter, X, Y);
            }
            if (Event == NI_EV_HOLD_VISUAL && Config->HoldVisual)
            {
                NiConverterBegin(Converter, X, Y);
                NiConverterEmit(Converter, NI_OUT_HOLD_VISUAL, NI_OF_BEGIN, X, Y);
                Converter->Current = NI_OUT_HOLD_VISUAL;
            }
            break;

        case NI_EV_HOLD_TIMEOUT:
            if (Converter->Current != NI_OUT_HOLD || !Config->Hold)
                break;
            NiConverterFinishCurrent(Converter, X, Y, FALSE);
            NiConverterEnd(Converter, X, Y);
            break;

        case NI_EV_TAP:
        case NI_EV_DOUBLE_TAP:
        case NI_EV_SECONDARY_TAP:
            if (Converter->Current)
                NiConverterFinishCurrent(Converter, X, Y, Converter->Current != NI_OUT_HOLD);

            Flags = NI_OF_BEGIN | NI_OF_END;
            if (Event == NI_EV_DOUBLE_TAP)
                Flags |= NI_OF_DOUBLE;
            if (Event == NI_EV_SECONDARY_TAP && Config->SecondaryTap)
                Flags |= NI_OF_SECONDARY;

            if (Config->Tap)
            {
                NiConverterBegin(Converter, X, Y);
                NiConverterEmit(Converter, NI_OUT_TAP, Flags, X, Y);
                NiConverterEnd(Converter, X, Y);
            }
            else if (Converter->GroupOpen)
            {
                NiConverterEnd(Converter, X, Y);
            }
            break;

        case NI_EV_HOLD_ENTER:
            /* The hold animation finishes normally once the hold itself starts */
            if (Converter->Current == NI_OUT_HOLD_VISUAL)
                NiConverterFinishCurrent(Converter, X, Y, FALSE);
            if (!Config->Hold || Converter->Current == NI_OUT_HOLD)
                break;
            NiConverterBegin(Converter, X, Y);
            NiConverterEmit(Converter, NI_OUT_HOLD, NI_OF_BEGIN, X, Y);
            Converter->Current = NI_OUT_HOLD;
            break;

        case NI_EV_HOLD_LEAVE:
        case NI_EV_HOLD_CANCEL:
            if (Converter->Current == NI_OUT_HOLD_VISUAL && Event == NI_EV_HOLD_CANCEL)
            {
                NiConverterFinishCurrent(Converter, X, Y, TRUE);
                break;
            }
            if (Converter->Current != NI_OUT_HOLD && Converter->Current != NI_OUT_DRAG)
                break;
            NiConverterFinishCurrent(Converter, X, Y, Event == NI_EV_HOLD_CANCEL);
            NiConverterEnd(Converter, X, Y);
            break;

        case NI_EV_DRAG:
        case NI_EV_RIGHT_DRAG:
            if (Converter->Current == NI_OUT_HOLD || Converter->Current == NI_OUT_HOLD_VISUAL)
            {
                /* The cancelled hold closes its group; a drag that follows reopens it */
                NiConverterFinishCurrent(Converter, X, Y, TRUE);
                if (Converter->GroupOpen)
                    NiConverterEnd(Converter, X, Y);
            }
            if (!Config->Drag || Touch || Converter->Current == NI_OUT_DRAG)
                break;
            if (!Converter->GroupOpen)
                NiConverterBegin(Converter, X, Y);
            Converter->RightDrag = (Event == NI_EV_RIGHT_DRAG);
            NiConverterEmit(Converter, NI_OUT_DRAG, NI_OF_BEGIN | (Converter->RightDrag ? NI_OF_SECONDARY : 0), X, Y);
            Converter->Current = NI_OUT_DRAG;
            break;

        case NI_EV_DRAG_END:
            if (Converter->Current != NI_OUT_DRAG)
                break;
            NiConverterFinishCurrent(Converter, X, Y, FALSE);
            NiConverterEnd(Converter, X, Y);
            break;

        case NI_EV_DRAG_TAP:
        case NI_EV_RIGHT_DRAG_TAP:
            if (Converter->Current == NI_OUT_HOLD || Converter->Current == NI_OUT_HOLD_VISUAL)
                NiConverterFinishCurrent(Converter, X, Y, TRUE);
            if (!Config->Drag || Touch)
            {
                if (Converter->GroupOpen)
                    NiConverterEnd(Converter, X, Y);
                break;
            }
            NiConverterBegin(Converter, X, Y);
            NiConverterEmit(Converter,
                            NI_OUT_DRAG,
                            NI_OF_BEGIN | NI_OF_END | ((Event == NI_EV_RIGHT_DRAG_TAP) ? NI_OF_SECONDARY : 0),
                            X,
                            Y);
            NiConverterEnd(Converter, X, Y);
            break;
    }
}

/** @brief Cancels a running hold or drag and closes the open group. */
VOID
NiConverterStop(
    _Inout_ PNI_CONVERTER Converter,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ BOOLEAN Cancel)
{
    if (Converter->Current)
        NiConverterFinishCurrent(Converter, X, Y, Cancel);
    if (Converter->GroupOpen)
        NiConverterEnd(Converter, X, Y);
}

/* Manipulation and inertia output shared by every recognizer. */

VOID
NiEmitManipulation(
    _Inout_ PNI_ENGINE Engine,
    _In_ const NI_MANIP_RESULT *Result,
    _In_ BOOLEAN Inertia)
{
    NI_OUTPUT Outputs[2];
    ULONG Count = NiManipOutputs(Result, Inertia, Outputs);
    ULONG Index;

    for (Index = 0; Index < Count; Index++)
        NiEngineEmit(Engine, &Outputs[Index]);
}

/**
 * @brief Starts inertia after a manipulation completes, or emits the completion when nothing coasts.
 * @return TRUE when inertia started.
 */
static
BOOLEAN
NiFinishManipulation(
    _Inout_ PNI_ENGINE Engine,
    _In_ PNI_MANIP Manip,
    _In_ const NI_MANIP_RESULT *Result,
    _Out_ PNI_INERTIA Inertia,
    _In_ ULONG Manipulation,
    _In_ ULONG Time)
{
    NI_INERTIA_REQUEST Request;
    NI_MANIP_RESULT Start;

    if (Manipulation & NI_INERTIA_FLAGS)
    {
        NiEngineInertiaRequest(Engine, &Result->Velocity, &Request);
        if (NiInertiaStart(Inertia,
                           Result,
                           NiManipRadius(Manip),
                           Manipulation,
                           &Request,
                           NiFrictionDeceleration(&Engine->Params),
                           Time))
        {
            Start = *Result;
            Start.Phase = NI_PHASE_STARTED;
            ZeroMemory(&Start.Delta, sizeof(Start.Delta));
            Start.Delta.scale = 1.0f;
            Start.Velocity = Inertia->Velocity;
            NiEmitManipulation(Engine, &Start, TRUE);
            return TRUE;
        }
    }

    NiEmitManipulation(Engine, Result, FALSE);
    return FALSE;
}

static
BOOLEAN
NiTickInertia(
    _Inout_ PNI_ENGINE Engine,
    _Inout_ PNI_INERTIA Inertia,
    _In_ ULONG Time)
{
    NI_MANIP_RESULT Result;
    BOOLEAN Running = NiInertiaTick(Inertia, Time, &Result);

    NiEmitManipulation(Engine, &Result, TRUE);
    return Running;
}

static
VOID
NiStopInertia(
    _Inout_ PNI_ENGINE Engine,
    _Inout_ PNI_INERTIA Inertia)
{
    NI_MANIP_RESULT Result;

    NiInertiaStop(Inertia, &Result);
    NiEmitManipulation(Engine, &Result, TRUE);
}

/* Tap history for double tap recognition. */

static
VOID
NiTapsDown(
    _Inout_ PNI_TAPS Taps,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ ULONG Time)
{
    Taps->Tracking = TRUE;
    Taps->DownTime = Time;
    Taps->Left = Taps->Right = X;
    Taps->Top = Taps->Bottom = Y;
}

static
VOID
NiTapsMove(
    _Inout_ PNI_TAPS Taps,
    _In_ LONG X,
    _In_ LONG Y)
{
    if (!Taps->Tracking)
        return;

    Taps->Left = min(Taps->Left, X);
    Taps->Right = max(Taps->Right, X);
    Taps->Top = min(Taps->Top, Y);
    Taps->Bottom = max(Taps->Bottom, Y);
}

/** @brief Records the end of a contact; only a plain tap can start a double tap. */
static
VOID
NiTapsUp(
    _Inout_ PNI_TAPS Taps,
    _In_ ULONG Time,
    _In_ BOOLEAN WasTap,
    _In_ BOOLEAN WasDouble)
{
    Taps->Tracking = FALSE;
    Taps->UpTime = Time;
    Taps->LastWasTap = WasTap && !Taps->WasDouble && !WasDouble;
    Taps->WasDouble = WasDouble;
}

static
BOOLEAN
NiTapsIsDouble(
    _In_ const NI_TAPS *Taps,
    _In_ const NI_TAP_LIMITS *Limits,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ ULONG Time)
{
    LONG OutsideX = 0;
    LONG OutsideY = 0;

    if (!Taps->LastWasTap)
        return FALSE;
    if ((LONG)(Taps->UpTime - Taps->DownTime) > Limits->MaxDuration)
        return FALSE;
    if ((LONG)(Time - Taps->UpTime) > Limits->MaxGap)
        return FALSE;
    if (Taps->Right - Taps->Left > Limits->MaxBox || Taps->Bottom - Taps->Top > Limits->MaxBox)
        return FALSE;

    if (X < Taps->Left)
        OutsideX = Taps->Left - X;
    else if (X > Taps->Right)
        OutsideX = X - Taps->Right;
    if (Y < Taps->Top)
        OutsideY = Taps->Top - Y;
    else if (Y > Taps->Bottom)
        OutsideY = Y - Taps->Bottom;

    return OutsideX <= Limits->MaxDistance && OutsideY <= Limits->MaxDistance;
}

/* Mouse. */

static
LONG
NiMouseDragX(
    _In_ PNI_ENGINE Engine)
{
    return NiHimetric(Engine->Params.DragCx, Engine->Params.DpiX);
}

static
LONG
NiMouseDragY(
    _In_ PNI_ENGINE Engine)
{
    return NiHimetric(Engine->Params.DragCy, Engine->Params.DpiY);
}

static
BOOLEAN
NiMouseIsDrag(
    _In_ PNI_ENGINE Engine,
    _In_ LONG X,
    _In_ LONG Y)
{
    PNI_MOUSE Mouse = &Engine->Mouse;
    LONG DragX = NiScaleLength(Engine, NiMouseDragX(Engine));
    LONG DragY = NiScaleLength(Engine, NiMouseDragY(Engine));

    return X > Mouse->DownX + DragX || X < Mouse->DownX - DragX ||
           Y > Mouse->DownY + DragY || Y < Mouse->DownY - DragY;
}

static
BOOLEAN
NiEventIsDrag(
    _In_ ULONG Event)
{
    return Event == NI_EV_DRAG || Event == NI_EV_RIGHT_DRAG ||
           Event == NI_EV_DRAG_TAP || Event == NI_EV_RIGHT_DRAG_TAP;
}

/** @brief Right button strokes report the secondary forms of tap and drag. */
static
ULONG
NiMouseRightEvent(
    _In_ PNI_ENGINE Engine,
    _In_ ULONG Event)
{
    switch (Event)
    {
        case NI_EV_TAP:
            return Engine->Config[NI_SLOT_MOUSE].SecondaryTap ? NI_EV_SECONDARY_TAP : NI_EV_NONE;
        case NI_EV_DRAG:
            return NI_EV_RIGHT_DRAG;
        case NI_EV_DRAG_TAP:
            return NI_EV_RIGHT_DRAG_TAP;
    }
    return Event;
}

static
BOOLEAN
NiMouseManipulates(
    _In_ PNI_ENGINE Engine)
{
    PNI_KIND_CONFIG Config = &Engine->Config[NI_SLOT_MOUSE];

    return Config->ManipulationProcessing && !Config->Drag;
}

/** @brief Sends a mouse event through the converter and keeps the click history current. */
static
VOID
NiMouseOutput(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Event,
    _In_ LONG X,
    _In_ LONG Y)
{
    PNI_MOUSE Mouse = &Engine->Mouse;

    if (Mouse->Mode == NI_MODE_RIGHT)
        Event = NiMouseRightEvent(Engine, Event);

    if (Event == NI_EV_TAP)
        Mouse->PreviousWasTap = TRUE;

    if (Event != NI_EV_NONE)
        NiConverterProcess(&Mouse->Converter, Event, X, Y);
}

/** @brief Finishes the open wheel sequence with an identity step. */
static
VOID
NiWheelSequenceEnd(
    _Inout_ PNI_ENGINE Engine)
{
    PNI_WHEEL Wheel = &Engine->Mouse.Wheel;
    NI_OUTPUT Output;

    if (!Wheel->SequenceOpen)
        return;

    ZeroMemory(&Output, sizeof(Output));
    Output.Kind = NI_OUT_MANIPULATION;
    Output.Flags = NI_OF_END | NI_OF_FREE | (Wheel->SequenceInertia ? NI_OF_INERTIA : 0);
    Output.X = Wheel->SeqX;
    Output.Y = Wheel->SeqY;
    Output.Delta.scale = 1.0f;
    Output.Cumulative = Wheel->SeqCumulative;
    NiEngineEmit(Engine, &Output);

    ZeroMemory(&Output, sizeof(Output));
    Output.Kind = NI_OUT_GROUP;
    Output.Flags = NI_OF_END;
    Output.X = Wheel->SeqX;
    Output.Y = Wheel->SeqY;
    NiEngineEmit(Engine, &Output);
    Wheel->SequenceOpen = FALSE;
}

static
VOID
NiWheelSequenceUpdate(
    _Inout_ PNI_ENGINE Engine,
    _In_ const MANIPULATION_TRANSFORM *Step,
    _In_ const MANIPULATION_VELOCITY *Velocity)
{
    PNI_WHEEL Wheel = &Engine->Mouse.Wheel;
    NI_OUTPUT Output;

    if (!Wheel->SequenceOpen)
        return;

    Wheel->SeqCumulative.translationX += Step->translationX;
    Wheel->SeqCumulative.translationY += Step->translationY;
    Wheel->SeqCumulative.scale *= Step->scale;
    Wheel->SeqCumulative.expansion += Step->expansion;
    Wheel->SeqCumulative.rotation += Step->rotation;

    ZeroMemory(&Output, sizeof(Output));
    Output.Kind = NI_OUT_MANIPULATION;
    Output.Flags = NI_OF_FREE | (Wheel->SequenceInertia ? NI_OF_INERTIA : 0);
    Output.X = Wheel->SeqX;
    Output.Y = Wheel->SeqY;
    Output.Delta = *Step;
    Output.Cumulative = Wheel->SeqCumulative;
    Output.Velocity = *Velocity;
    NiEngineEmit(Engine, &Output);
}

static
VOID
NiWheelSequenceBegin(
    _Inout_ PNI_ENGINE Engine,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ BOOLEAN Inertia)
{
    PNI_WHEEL Wheel = &Engine->Mouse.Wheel;
    NI_OUTPUT Output;

    Wheel->SequenceOpen = TRUE;
    Wheel->SequenceInertia = Inertia;
    Wheel->SeqX = (FLOAT)X;
    Wheel->SeqY = (FLOAT)Y;
    ZeroMemory(&Wheel->SeqCumulative, sizeof(Wheel->SeqCumulative));
    Wheel->SeqCumulative.scale = 1.0f;

    ZeroMemory(&Output, sizeof(Output));
    Output.Kind = NI_OUT_GROUP;
    Output.Flags = NI_OF_BEGIN;
    Output.X = Wheel->SeqX;
    Output.Y = Wheel->SeqY;
    NiEngineEmit(Engine, &Output);

    Output.Kind = NI_OUT_MANIPULATION;
    Output.Flags = NI_OF_BEGIN | (Inertia ? NI_OF_INERTIA : 0);
    Output.Delta.scale = 1.0f;
    Output.Cumulative.scale = 1.0f;
    NiEngineEmit(Engine, &Output);
}

/** @brief Advances the wheel animation and reports the step taken. */
static
VOID
NiWheelStep(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Time)
{
    PNI_WHEEL Wheel = &Engine->Mouse.Wheel;
    MANIPULATION_TRANSFORM Step;
    MANIPULATION_VELOCITY Velocity;

    if (FAILED(NiWheelAdvance(Wheel, Time)))
        return;
    if (SUCCEEDED(NiWheelResult(Wheel, &Engine->Params, &Step, &Velocity)))
        NiWheelSequenceUpdate(Engine, &Step, &Velocity);
}

static
VOID
NiMouseClearWheel(
    _Inout_ PNI_MOUSE Mouse)
{
    PNI_WHEEL Wheel = &Mouse->Wheel;

    Wheel->Mode = 0;
    Wheel->Direction = 0;
    ZeroMemory(Wheel->Bezier, sizeof(Wheel->Bezier));
    Wheel->Total = 0.0f;
    Wheel->Start = 0;
    Wheel->Remaining = 0.0f;
    Wheel->LastTime = 0;
    Wheel->End = 0;
    Wheel->Step = 0.0f;
    Wheel->Velocity = 0.0f;
}

VOID
NiMouseReset(
    _Inout_ PNI_ENGINE Engine)
{
    PNI_MOUSE Mouse = &Engine->Mouse;
    PNI_WHEEL Wheel = &Mouse->Wheel;

    Mouse->Converter.Current = 0;
    Mouse->Converter.GroupOpen = FALSE;
    Mouse->Converter.RightDrag = FALSE;
    NiManipReset(&Mouse->Manip, 0.0f, 0.0f);
    ZeroMemory(&Mouse->Inertia, sizeof(Mouse->Inertia));
    NiMouseClearWheel(Mouse);
    Wheel->SequenceOpen = FALSE;
    if (Wheel->CharX == 0.0f)
    {
        Wheel->CharX = 16.0f;
        Wheel->CharY = 16.0f;
        Wheel->DeltaScale = 1.1f;
        Wheel->DeltaRotation = 0.2617994f;
        Wheel->PageX = 16.0f;
        Wheel->PageY = 16.0f;
    }

    Mouse->PointerId = (UINT32)-1;
    Mouse->Mode = NI_MODE_NONE;
    Mouse->State = NI_MOUSE_IDLE;
    Mouse->Stroke = NI_STROKE_NORMAL;
    Mouse->PreviousWasTap = FALSE;
    Mouse->ManipReported = FALSE;
}

VOID
NiMouseDown(
    _Inout_ PNI_ENGINE Engine,
    _In_ const NI_INPUT *Input)
{
    PNI_MOUSE Mouse = &Engine->Mouse;
    PNI_KIND_CONFIG Config = &Engine->Config[NI_SLOT_MOUSE];
    BOOLEAN Right = (Input->Flags & NI_IN_BUTTON) != 0;
    BOOLEAN Double = FALSE;
    BOOLEAN NoHold;
    LONG DragX;
    LONG DragY;
    LONG BoxX;
    LONG BoxY;

    if (Mouse->PointerId != (UINT32)-1)
        return;

    if (Mouse->Mode == NI_MODE_INERTIA)
    {
        NiStopInertia(Engine, &Mouse->Inertia);
        Mouse->Mode = NI_MODE_NONE;
    }

    if (Mouse->Mode == NI_MODE_WHEEL)
    {
        MANIPULATION_TRANSFORM Identity;
        MANIPULATION_VELOCITY Still;

        ZeroMemory(&Identity, sizeof(Identity));
        Identity.scale = 1.0f;
        ZeroMemory(&Still, sizeof(Still));
        NiWheelSequenceUpdate(Engine, &Identity, &Still);
        NiWheelSequenceEnd(Engine);
        NiMouseClearWheel(Mouse);
        Mouse->Mode = NI_MODE_NONE;
    }

    Mouse->PointerId = Input->PointerId;
    Mouse->Mode = Right ? NI_MODE_RIGHT : NI_MODE_LEFT;

    if (Mouse->PreviousWasTap)
    {
        BoxX = NiScaleLength(Engine, NiHimetric(Engine->Params.DoubleClickCx, Engine->Params.DpiX)) / 2;
        BoxY = NiScaleLength(Engine, NiHimetric(Engine->Params.DoubleClickCy, Engine->Params.DpiY)) / 2;
        Double = NiAbs(Input->X - Mouse->LastClickX) <= BoxX &&
                 NiAbs(Input->Y - Mouse->LastClickY) <= BoxY &&
                 (LONG)(Input->Time - (Mouse->LastClickTime + Engine->Params.DoubleClickTime)) <= 0;
    }
    Mouse->PreviousWasTap = FALSE;
    if (!Double)
    {
        Mouse->LastClickX = Input->X;
        Mouse->LastClickY = Input->Y;
        Mouse->LastClickTime = Input->Time;
    }

    Mouse->DownX = Input->X;
    Mouse->DownY = Input->Y;
    Mouse->DownTime = Input->Time;
    Mouse->Stroke = NI_STROKE_NORMAL;
    Mouse->State = NI_MOUSE_DOWN;

    NoHold = !Config->Hold || Right;
    if (NoHold && !Config->Tap)
    {
        Mouse->Stroke = NI_STROKE_DRAG_NOW;
    }
    else if ((!Double || !Config->DoubleTap || !Config->Tap || Right) && !NoHold && !Config->SecondaryTap)
    {
        Mouse->Stroke = NI_STROKE_HOLD_END;
    }

    DragX = NiMouseDragX(Engine);
    DragY = NiMouseDragY(Engine);
    NiManipReset(&Mouse->Manip,
                 (FLOAT)min(DragX, DragY),
                 (FLOAT)(2.0 * sqrt((double)DragX * DragX + (double)DragY * DragY)));
    NiManipSetPivot(&Mouse->Manip, Engine->PivotX, Engine->PivotY, Engine->PivotRadius);
    Mouse->ManipReported = FALSE;

    if (Mouse->Stroke == NI_STROKE_DRAG_NOW)
    {
        Mouse->State = NI_MOUSE_DRAG;
        NiMouseOutput(Engine, NI_EV_DRAG, Input->X, Input->Y);
    }
    else if (Double && Config->DoubleTap && Config->Tap && !Right)
    {
        Mouse->State = NI_MOUSE_DOUBLE;
        NiMouseOutput(Engine, NI_EV_DOUBLE_TAP, Input->X, Input->Y);
    }

    if (NiMouseManipulates(Engine))
        NiManipContactDown(&Mouse->Manip, Input->PointerId, Input->X, Input->Y, Input->Time, Mouse->State == NI_MOUSE_DRAG);
}

VOID
NiMouseMove(
    _Inout_ PNI_ENGINE Engine,
    _In_ const NI_INPUT *Input)
{
    PNI_MOUSE Mouse = &Engine->Mouse;
    ULONG Event = NI_EV_NONE;
    LONG X = Input->X;
    LONG Y = Input->Y;

    if (Input->PointerId != Mouse->PointerId || Mouse->Mode == NI_MODE_WHEEL)
        return;

    switch (Mouse->State)
    {
        case NI_MOUSE_DOWN:
            if (NiMouseIsDrag(Engine, X, Y))
            {
                Event = NI_EV_DRAG;
                Mouse->State = NI_MOUSE_DRAG;
            }
            else if ((LONG)(Input->Time - (Mouse->DownTime + NI_MOUSE_HOLD_TIME)) >= 0 &&
                     Mouse->Mode != NI_MODE_RIGHT)
            {
                Event = NI_EV_HOLD_ENTER;
                X = Mouse->DownX;
                Y = Mouse->DownY;
                Mouse->State = NI_MOUSE_HELD;
            }
            break;

        case NI_MOUSE_HELD:
            if (NiMouseIsDrag(Engine, X, Y))
            {
                Event = NI_EV_RIGHT_DRAG;
                Mouse->State = NI_MOUSE_DRAG;
            }
            break;
    }

    if (Mouse->Mode == NI_MODE_RIGHT)
        Event = NiMouseRightEvent(Engine, Event);

    if (NiMouseManipulates(Engine) &&
        NiManipContactMove(&Mouse->Manip, Input->PointerId, Input->X, Input->Y, Input->Time, NiEventIsDrag(Event)))
    {
        if (Event != NI_EV_NONE)
            NiConverterProcess(&Mouse->Converter, Event, X, Y);
        NiEmitManipulation(Engine, &Mouse->Manip.Result, FALSE);
        Mouse->ManipReported = TRUE;
        return;
    }

    if (Event != NI_EV_NONE)
        NiConverterProcess(&Mouse->Converter, Event, X, Y);
}

VOID
NiMouseUp(
    _Inout_ PNI_ENGINE Engine,
    _In_ const NI_INPUT *Input)
{
    PNI_MOUSE Mouse = &Engine->Mouse;
    ULONG Event = NI_EV_NONE;
    LONG X = Input->X;
    LONG Y = Input->Y;
    BOOLEAN Drag;

    if (Input->PointerId != Mouse->PointerId)
        return;

    switch (Mouse->State)
    {
        case NI_MOUSE_HELD:
            if (NiMouseIsDrag(Engine, X, Y))
            {
                Event = NI_EV_RIGHT_DRAG_TAP;
            }
            else
            {
                Event = (Mouse->Stroke == NI_STROKE_HOLD_END) ? NI_EV_HOLD_LEAVE : NI_EV_SECONDARY_TAP;
                X = Mouse->DownX;
                Y = Mouse->DownY;
            }
            break;

        case NI_MOUSE_DOWN:
            Drag = NiMouseIsDrag(Engine, X, Y);
            if (!Drag)
            {
                X = Mouse->DownX;
                Y = Mouse->DownY;
            }
            Event = Drag ? NI_EV_DRAG_TAP : NI_EV_TAP;
            break;

        case NI_MOUSE_DRAG:
            Event = NI_EV_DRAG_END;
            break;
    }

    Mouse->State = NI_MOUSE_IDLE;
    Mouse->PointerId = (UINT32)-1;

    if (Mouse->Mode == NI_MODE_RIGHT)
        Event = NiMouseRightEvent(Engine, Event);

    if (Event == NI_EV_TAP)
        Mouse->PreviousWasTap = TRUE;
    if (Event != NI_EV_NONE)
        NiConverterProcess(&Mouse->Converter, Event, X, Y);

    Mouse->Mode = NI_MODE_NONE;
    if (NiMouseManipulates(Engine) &&
        NiManipContactUp(&Mouse->Manip, Input->PointerId, Input->X, Input->Y, Input->Time, NiEventIsDrag(Event)))
    {
        if (NiFinishManipulation(Engine,
                                 &Mouse->Manip,
                                 &Mouse->Manip.Result,
                                 &Mouse->Inertia,
                                 Engine->Config[NI_SLOT_MOUSE].Manipulation,
                                 Input->Time))
        {
            Mouse->Mode = NI_MODE_INERTIA;
        }
    }
}

/**
 * @brief Starts or extends the animated wheel scroll, zoom or rotation for one notch.
 */
HRESULT
NiMouseWheel(
    _Inout_ PNI_ENGINE Engine,
    _In_ const NI_INPUT *Input)
{
    PNI_MOUSE Mouse = &Engine->Mouse;
    PNI_WHEEL Wheel = &Mouse->Wheel;
    ULONG Manipulation = Engine->Config[NI_SLOT_MOUSE].Manipulation;
    BOOLEAN On = (Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION) != 0;
    BOOLEAN TxOn = On && (Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_X);
    BOOLEAN TyOn = On && (Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_Y);
    BOOLEAN ScaleOn = On && (Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_SCALING);
    BOOLEAN RotateOn = On && (Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_ROTATION);
    BOOLEAN Horizontal = (Input->Flags & NI_IN_HWHEEL) != 0;
    BOOLEAN Inertia = FALSE;
    BOOLEAN Handle = FALSE;
    ULONG Modifier = Input->Flags & (NI_IN_HWHEEL | NI_IN_CTRL | NI_IN_CTRL_SHIFT);
    ULONG Mode = 0;
    ULONG Direction = 0;
    LONG Sign = 1;
    HRESULT Status;

    if (Mouse->PointerId != (UINT32)-1)
        return S_OK;

    switch (Modifier)
    {
        case 0:
            if (TyOn)
            {
                Handle = TRUE;
            }
            else if (TxOn)
            {
                Handle = TRUE;
                Direction = 1;
                Sign = -1;
            }
            Inertia = (Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_INERTIA) != 0;
            break;

        case NI_IN_HWHEEL:
            if (TxOn)
            {
                Handle = TRUE;
                Direction = 1;
            }
            else if (TyOn)
            {
                Handle = TRUE;
                Sign = -1;
            }
            Inertia = (Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_INERTIA) != 0;
            break;

        case NI_IN_CTRL:
            if (ScaleOn)
            {
                Handle = TRUE;
                Mode = 1;
                if (TxOn && !TyOn)
                {
                    Direction = 1;
                    Sign = -1;
                }
            }
            Inertia = (Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_SCALING_INERTIA) != 0;
            break;

        case NI_IN_CTRL | NI_IN_HWHEEL:
            if (ScaleOn)
            {
                Handle = TRUE;
                Mode = 1;
                if (TxOn || !TyOn)
                    Direction = 1;
                else
                    Sign = -1;
            }
            Inertia = (Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_SCALING_INERTIA) != 0;
            break;

        case NI_IN_CTRL_SHIFT:
        case NI_IN_CTRL_SHIFT | NI_IN_HWHEEL:
            if (RotateOn)
            {
                Handle = TRUE;
                Mode = 2;
                Direction = Horizontal ? 1 : 0;
            }
            Inertia = (Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_ROTATION_INERTIA) != 0;
            break;

        default:
            return E_INVALIDARG;
    }

    if (!Handle)
        return S_OK;

    if (Mouse->Mode == NI_MODE_INERTIA)
    {
        NiStopInertia(Engine, &Mouse->Inertia);
        Mouse->Mode = NI_MODE_NONE;
    }

    if (Mouse->Mode != NI_MODE_NONE && Mouse->Mode != NI_MODE_WHEEL)
        return S_OK;

    if (Mouse->Mode == NI_MODE_WHEEL)
    {
        NiWheelStep(Engine, Input->Time);
        NiWheelSequenceEnd(Engine);
    }

    Status = NiWheelProcess(Wheel, &Engine->Params, Input->Time, Input->Data * Sign, Mode, Direction, Horizontal);
    if (FAILED(Status))
        return Status;

    if (!NiWheelRunning(Wheel))
    {
        Mouse->Mode = NI_MODE_NONE;
        return S_OK;
    }

    if (!Wheel->SequenceOpen)
        NiWheelSequenceBegin(Engine, Input->X, Input->Y, Inertia);
    Mouse->Mode = NI_MODE_WHEEL;
    return S_OK;
}

VOID
NiMouseTimer(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Time)
{
    PNI_MOUSE Mouse = &Engine->Mouse;

    if (Mouse->Mode == NI_MODE_WHEEL)
    {
        NiWheelStep(Engine, Time);
        if (!NiWheelRunning(&Mouse->Wheel))
        {
            NiWheelSequenceEnd(Engine);
            Mouse->Mode = NI_MODE_NONE;
        }
    }
    else if (Mouse->Mode == NI_MODE_INERTIA)
    {
        if (!NiTickInertia(Engine, &Mouse->Inertia, Time))
            Mouse->Mode = NI_MODE_NONE;
    }
}

VOID
NiMouseStop(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Time)
{
    PNI_MOUSE Mouse = &Engine->Mouse;

    if (Mouse->Mode == NI_MODE_WHEEL)
    {
        NiWheelStep(Engine, Time);
        NiWheelSequenceEnd(Engine);
        NiMouseClearWheel(Mouse);
    }
    else if (Mouse->Mode == NI_MODE_INERTIA)
    {
        NiStopInertia(Engine, &Mouse->Inertia);
    }
    else if (Mouse->Manip.Started && NiManipStop(&Mouse->Manip, Time))
    {
        NiEmitManipulation(Engine, &Mouse->Manip.Result, FALSE);
    }

    NiConverterStop(&Mouse->Converter, Mouse->DownX, Mouse->DownY, TRUE);
    Mouse->PointerId = (UINT32)-1;
    Mouse->Mode = NI_MODE_NONE;
    Mouse->State = NI_MOUSE_IDLE;
    Mouse->PreviousWasTap = FALSE;
}

ULONG
NiMouseTimeToIdle(
    _In_ PNI_ENGINE Engine)
{
    PNI_MOUSE Mouse = &Engine->Mouse;

    if (!Mouse->PreviousWasTap)
        return 0;
    return Mouse->LastClickTime + (ULONG)Engine->Params.DoubleClickTime;
}

HRESULT
NiMouseSetWheelParameter(
    _Inout_ PNI_ENGINE Engine,
    _In_ MOUSE_WHEEL_PARAMETER Parameter,
    _In_ FLOAT Value)
{
    PNI_WHEEL Wheel = &Engine->Mouse.Wheel;

    if (_isnan(Value))
        return E_INVALIDARG;

    switch (Parameter)
    {
        case MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_X:
            if (Value < 0.0f)
                return E_INVALIDARG;
            Wheel->CharX = Value;
            break;
        case MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_Y:
            if (Value < 0.0f)
                return E_INVALIDARG;
            Wheel->CharY = Value;
            break;
        case MOUSE_WHEEL_PARAMETER_DELTA_SCALE:
            if (Value <= 0.0f)
                return E_INVALIDARG;
            Wheel->DeltaScale = Value;
            break;
        case MOUSE_WHEEL_PARAMETER_DELTA_ROTATION:
            Wheel->DeltaRotation = Value;
            break;
        case MOUSE_WHEEL_PARAMETER_PAGE_TRANSLATION_X:
            if (Value < 0.0f)
                return E_INVALIDARG;
            Wheel->PageX = Value;
            break;
        case MOUSE_WHEEL_PARAMETER_PAGE_TRANSLATION_Y:
            if (Value < 0.0f)
                return E_INVALIDARG;
            Wheel->PageY = Value;
            break;
        default:
            return E_INVALIDARG;
    }
    return S_OK;
}

HRESULT
NiMouseGetWheelParameter(
    _In_ PNI_ENGINE Engine,
    _In_ MOUSE_WHEEL_PARAMETER Parameter,
    _Out_ FLOAT *Value)
{
    PNI_WHEEL Wheel = &Engine->Mouse.Wheel;

    switch (Parameter)
    {
        case MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_X:
            *Value = Wheel->CharX;
            break;
        case MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_Y:
            *Value = Wheel->CharY;
            break;
        case MOUSE_WHEEL_PARAMETER_DELTA_SCALE:
            *Value = Wheel->DeltaScale;
            break;
        case MOUSE_WHEEL_PARAMETER_DELTA_ROTATION:
            *Value = Wheel->DeltaRotation;
            break;
        case MOUSE_WHEEL_PARAMETER_PAGE_TRANSLATION_X:
            *Value = Wheel->PageX;
            break;
        case MOUSE_WHEEL_PARAMETER_PAGE_TRANSLATION_Y:
            *Value = Wheel->PageY;
            break;
        default:
            return E_INVALIDARG;
    }
    return S_OK;
}

/* Pen. */

#define NI_PEN_IDLE              0
#define NI_PEN_PRESSED           1
#define NI_PEN_SETTLED           2
#define NI_PEN_HOLD_VISUAL       3
#define NI_PEN_HELD              4
#define NI_PEN_LONG_HOLD         5
#define NI_PEN_DRAGGING          6
#define NI_PEN_TAPPED            7
#define NI_PEN_RESTING           8
#define NI_PEN_DOUBLE            9

#define NI_PEN_MODE_NONE         0
#define NI_PEN_MODE_NORMAL       1
#define NI_PEN_MODE_BARREL       2
#define NI_PEN_MODE_DOUBLE       3

/* Sizes in tenths of a millimeter and millisecond timeouts of the pen recognizer. */
#define NI_PEN_DOWN_SLOP         50
#define NI_PEN_PATH_LIMIT        40
#define NI_PEN_HOLD_SETTLE       300
#define NI_PEN_LONG_HOLD_WAIT    500
#define NI_PEN_TAP_WINDOW        800

#define NI_PEN_HOLD_MODE_OFF     3

/* Tap history with the timing and box rules of a pen double tap. */

static
VOID
NiPenTapsClearBox(
    _Inout_ PNI_TAPS Taps)
{
    Taps->Left = MAXLONG;
    Taps->Top = MAXLONG;
    Taps->Right = MINLONG;
    Taps->Bottom = MINLONG;
}

static
VOID
NiPenTapsPacket(
    _Inout_ PNI_TAPS Taps,
    _In_ LONG X,
    _In_ LONG Y)
{
    if (!Taps->Tracking)
        return;

    Taps->Left = min(Taps->Left, X);
    Taps->Top = min(Taps->Top, Y);
    Taps->Right = max(Taps->Right, X);
    Taps->Bottom = max(Taps->Bottom, Y);
}

/** @brief TRUE when the finished stroke was short and small enough to start a double tap. */
static
BOOLEAN
NiPenTapsQualifies(
    _In_ const NI_TAPS *Taps,
    _In_ const NI_TAP_LIMITS *Limits)
{
    if (!Taps->LastWasTap)
        return FALSE;
    if ((LONG)(Taps->UpTime - Taps->DownTime) > Limits->MaxDuration)
        return FALSE;
    return Taps->Right - Taps->Left <= Limits->MaxBox && Taps->Bottom - Taps->Top <= Limits->MaxBox;
}

static
BOOLEAN
NiPenTapsIsDouble(
    _Inout_ PNI_TAPS Taps,
    _In_ const NI_TAP_LIMITS *Limits,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ ULONG Time)
{
    LONG OutsideX;
    LONG OutsideY;

    if (!NiPenTapsQualifies(Taps, Limits) || (LONG)(Time - Taps->UpTime) > Limits->MaxGap)
        return FALSE;

    OutsideX = (X < Taps->Left) ? Taps->Left - X : max(X - Taps->Right, 0);
    OutsideY = (Y < Taps->Top) ? Taps->Top - Y : max(Y - Taps->Bottom, 0);
    if (OutsideX > Limits->MaxDistance || OutsideY > Limits->MaxDistance)
        return FALSE;

    Taps->LastWasTap = FALSE;
    Taps->WasDouble = TRUE;
    return TRUE;
}

static
VOID
NiPenTapsDown(
    _Inout_ PNI_TAPS Taps,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ ULONG Time)
{
    Taps->Tracking = TRUE;
    Taps->DownTime = Time;
    NiPenTapsClearBox(Taps);
    NiPenTapsPacket(Taps, X, Y);
}

/** @brief Ends a stroke; the stroke that completed a double tap cannot start another one. */
static
VOID
NiPenTapsUp(
    _Inout_ PNI_TAPS Taps,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ ULONG Time)
{
    NiPenTapsPacket(Taps, X, Y);
    Taps->UpTime = Time;
    if (Taps->WasDouble)
    {
        NiPenTapsClearBox(Taps);
        Taps->LastWasTap = FALSE;
        Taps->Tracking = FALSE;
        Taps->WasDouble = FALSE;
    }
    else
    {
        Taps->LastWasTap = TRUE;
        Taps->Tracking = FALSE;
    }
}

static
VOID
NiPenTapsReset(
    _Inout_ PNI_TAPS Taps)
{
    Taps->LastWasTap = FALSE;
    Taps->Tracking = FALSE;
    Taps->WasDouble = FALSE;
    NiPenTapsClearBox(Taps);
}

/* Pen recognizer. */

static
BOOLEAN
NiPenHoldAllowed(
    _In_ PNI_ENGINE Engine)
{
    return Engine->Config[NI_SLOT_PEN].Hold && Engine->Params.PenMode != NI_PEN_HOLD_MODE_OFF;
}

/**
 * @brief Flicks need the flick mode on, no barrel button and a configuration that allows them.
 *
 * The interaction context always turns the flick interaction off for the pen, so a pen stroke
 * there is never held back as a possible flick.
 */
static
BOOLEAN
NiPenFlickAllowed(
    _In_ PNI_ENGINE Engine)
{
    PNI_PEN Pen = &Engine->Pen;

    return Engine->Params.PenFlickMode != 0 && !Pen->FlicksBlocked && !Pen->Barrel;
}

static
BOOLEAN
NiPenInSlop(
    _In_ PNI_PEN Pen)
{
    return Pen->Current.x >= Pen->Slop.left && Pen->Current.x < Pen->Slop.right &&
           Pen->Current.y >= Pen->Slop.top && Pen->Current.y < Pen->Slop.bottom;
}

/** @brief HIMETRIC length of a pen size given in tenths of a millimeter, scaled for the display. */
static
LONG
NiPenLength(
    _In_ const NI_ENGINE *Engine,
    _In_ LONG Tenths)
{
    return 10 * NiScaleLength(Engine, Tenths);
}

static
VOID
NiPenSetSlop(
    _Inout_ PNI_PEN Pen,
    _In_ POINT Center,
    _In_ LONG Half)
{
    Pen->Slop.left = Center.x - Half;
    Pen->Slop.top = Center.y - Half;
    Pen->Slop.right = Center.x + Half;
    Pen->Slop.bottom = Center.y + Half;
}

/** @brief Queues an event, choosing the point it reports from the stroke history. */
static
VOID
NiPenPost(
    _Inout_ PNI_PEN Pen,
    _In_ ULONG Event,
    _In_ POINT Point)
{
    POINT Reported = Point;
    NI_PEN_EVENT *Slot;

    switch (Event)
    {
        case NI_EV_DOWN:
        case NI_EV_DOWN_BEGIN:
            Pen->AnchorMoved = FALSE;
            Pen->Anchor = Point;
            break;

        case NI_EV_TAP:
            Reported = Pen->Anchor;
            Pen->AnchorMoved = FALSE;
            Pen->TapPoint = Reported;
            break;

        case NI_EV_DOUBLE_TAP:
        case NI_EV_SILENT_DRAG:
            Reported = Pen->TapPoint;
            Pen->Anchor = Pen->TapPoint;
            break;

        case NI_EV_SECONDARY_TAP:
        case NI_EV_RIGHT_DRAG:
        case NI_EV_DRAG_TAP:
            Reported = Pen->Anchor;
            break;

        case NI_EV_DRAG:
            if (!Pen->AnchorMoved)
                Reported = Pen->Anchor;
            Pen->TapPoint = Pen->Anchor;
            Pen->AnchorMoved = FALSE;
            break;

        case NI_EV_HOLD_TIMEOUT:
            Reported = Pen->Anchor;
            Pen->Anchor = Point;
            Pen->AnchorMoved = TRUE;
            break;

        case NI_EV_DRAG_END:
            Pen->AnchorMoved = FALSE;
            break;
    }

    Slot = &Pen->Queue[(Pen->QueueHead + Pen->QueueCount) % NI_PEN_QUEUE];
    Slot->Event = Event;
    Slot->Point = Reported;
    Pen->QueueCount++;
}

/**
 * @brief Sends the queued events through the converter, or drops them once a manipulation
 *        result is ready; a manipulation also ends whatever the converter was running.
 */
static
VOID
NiPenOutput(
    _Inout_ PNI_ENGINE Engine,
    _In_ BOOLEAN Manipulated,
    _In_ BOOLEAN Inertia)
{
    PNI_PEN Pen = &Engine->Pen;
    NI_PEN_EVENT Event;

    if (Manipulated)
    {
        NiConverterStop(&Pen->Converter, (LONG)Pen->Manip.Result.X, (LONG)Pen->Manip.Result.Y, TRUE);
        Pen->QueueCount = 0;
        Pen->QueueHead = 0;
        NiEmitManipulation(Engine, &Pen->Manip.Result, Inertia);
        return;
    }

    while (Pen->QueueCount)
    {
        Event = Pen->Queue[Pen->QueueHead];
        Pen->QueueHead = (Pen->QueueHead + 1) % NI_PEN_QUEUE;
        Pen->QueueCount--;
        NiConverterProcess(&Pen->Converter, Event.Event, Event.Point.x, Event.Point.y);
    }
}

static
VOID
NiPenResetState(
    _Inout_ PNI_PEN Pen)
{
    Pen->State = NI_PEN_IDLE;
    Pen->Mode = NI_PEN_MODE_NONE;
    Pen->StateTime = 0;
    Pen->Path = 0;
    Pen->QueueCount = 0;
    Pen->QueueHead = 0;
    NiPenTapsReset(&Pen->Taps);
}

static
VOID
NiPenLogicDown(
    _Inout_ PNI_ENGINE Engine,
    _In_ const NI_INPUT *Input)
{
    PNI_PEN Pen = &Engine->Pen;
    PNI_KIND_CONFIG Config = &Engine->Config[NI_SLOT_PEN];
    BOOLEAN BarrelPressed = (Input->Flags & NI_IN_BUTTON) != 0;
    POINT Point;
    BOOLEAN Double;
    UCHAR Previous = Pen->State;

    Point.x = Input->X;
    Point.y = Input->Y;
    Pen->SlopCentered = FALSE;

    Double = NiPenTapsIsDouble(&Pen->Taps, &Engine->Params.PenTaps, Point.x, Point.y, Input->Time);
    NiPenTapsDown(&Pen->Taps, Point.x, Point.y, Input->Time);

    /* A new stroke is only taken from rest or from the double tap window */
    if (Previous != NI_PEN_IDLE && Previous != NI_PEN_TAPPED)
        return;

    if (Engine->Params.PenBarrelRightClick && BarrelPressed)
        Pen->Barrel = TRUE;

    /* The interaction context never configures the flick interaction for the pen */
    Pen->FlicksBlocked = TRUE;

    if (Engine->Params.PenBarrelRightClick && BarrelPressed)
    {
        Pen->Down = Point;
        NiPenSetSlop(Pen, Point, NiPenLength(Engine, NI_PEN_DOWN_SLOP));
        Pen->State = NI_PEN_PRESSED;
        Pen->Mode = NI_PEN_MODE_BARREL;
        NiPenPost(Pen, NI_EV_DOWN, Point);
        return;
    }

    if (Previous == NI_PEN_TAPPED && Double && Config->DoubleTap)
    {
        NiPenPost(Pen, NI_EV_DOUBLE_TAP, Point);
        Pen->State = NI_PEN_DOUBLE;
        Pen->Mode = NI_PEN_MODE_DOUBLE;
        return;
    }

    NiPenPost(Pen,
              (!NiPenHoldAllowed(Engine) && !NiPenFlickAllowed(Engine)) ? NI_EV_DOWN_BEGIN : NI_EV_DOWN,
              Point);
    Pen->Down = Point;
    Pen->Current = Point;
    NiPenSetSlop(Pen, Point, NiPenLength(Engine, NI_PEN_DOWN_SLOP));
    Pen->Path = 0;
    Pen->StateTime = Input->Time;
    Pen->State = NI_PEN_PRESSED;
    Pen->Mode = NI_PEN_MODE_NORMAL;
}

/** @brief Leaves the hold path for a drag, reported as a right drag after a hold started. */
static
VOID
NiPenStartDrag(
    _Inout_ PNI_PEN Pen,
    _In_ ULONG Event,
    _In_ POINT Point,
    _In_ UCHAR Mode)
{
    NiPenPost(Pen, Event, Point);
    Pen->State = NI_PEN_DRAGGING;
    Pen->Mode = Mode;
}

static
VOID
NiPenLogicMove(
    _Inout_ PNI_ENGINE Engine,
    _In_ const NI_INPUT *Input)
{
    PNI_PEN Pen = &Engine->Pen;
    const NI_PARAMS *Params = &Engine->Params;
    BOOLEAN HoldAllowed = TRUE;
    ULONG Elapsed;
    POINT Point;
    LONG DeltaX;
    LONG DeltaY;

    Point.x = Input->X;
    Point.y = Input->Y;

    NiPenTapsPacket(&Pen->Taps, Point.x, Point.y);

    if ((Pen->State == NI_PEN_SETTLED || Pen->State == NI_PEN_HOLD_VISUAL || Pen->State == NI_PEN_HELD) &&
        !NiPenHoldAllowed(Engine))
    {
        HoldAllowed = FALSE;
    }

    Pen->Previous = Pen->Current;
    Pen->Current = Point;
    if (Pen->State == NI_PEN_SETTLED || Pen->State == NI_PEN_HOLD_VISUAL || Pen->State == NI_PEN_RESTING)
    {
        DeltaX = Pen->Current.x - Pen->Previous.x;
        DeltaY = Pen->Current.y - Pen->Previous.y;
        Pen->Path += (LONG)sqrt((double)(DeltaY * DeltaY + DeltaX * DeltaX));
    }

    for (;;)
    {
        Elapsed = Input->Time - Pen->StateTime;

        switch (Pen->State)
        {
            case NI_PEN_DRAGGING:
                NiPenPost(Pen, NI_EV_NONE, Point);
                return;

            case NI_PEN_PRESSED:
                if (!NiPenInSlop(Pen))
                {
                    NiPenStartDrag(Pen,
                                   (Pen->Mode == NI_PEN_MODE_NORMAL) ? NI_EV_DRAG : NI_EV_RIGHT_DRAG,
                                   Point,
                                   Pen->Mode);
                    return;
                }
                if (Elapsed < (ULONG)Params->PenSettleTime)
                    return;

                /* Once settled the slop shrinks to the hold radius around where the pen rests */
                if (!Pen->SlopCentered)
                {
                    NiPenSetSlop(Pen, Pen->Current, NiPenLength(Engine, Params->PenHoldRadiusTenths));
                    Pen->SlopCentered = TRUE;
                }
                if (Pen->Mode == NI_PEN_MODE_BARREL)
                    return;
                if (!NiPenHoldAllowed(Engine))
                {
                    NiPenPost(Pen, NI_EV_SILENT_MOVE, Point);
                    Pen->State = NI_PEN_RESTING;
                    Pen->Mode = NI_PEN_MODE_NORMAL;
                    return;
                }
                Pen->State = NI_PEN_SETTLED;
                Pen->StateTime = Input->Time;
                continue;

            case NI_PEN_SETTLED:
                if (!NiPenInSlop(Pen) || Pen->Path > NiPenLength(Engine, NI_PEN_PATH_LIMIT))
                {
                    NiPenStartDrag(Pen, NI_EV_DRAG, Point, NI_PEN_MODE_NORMAL);
                    return;
                }
                if (!HoldAllowed)
                {
                    NiPenPost(Pen, NI_EV_SILENT_MOVE, Point);
                    Pen->State = NI_PEN_RESTING;
                    Pen->Mode = NI_PEN_MODE_NORMAL;
                    return;
                }
                if (Elapsed < (ULONG)Params->PenHoldVisualDelay)
                    return;
                NiPenPost(Pen, NI_EV_HOLD_VISUAL, Point);
                Pen->State = NI_PEN_HOLD_VISUAL;
                Pen->StateTime = Input->Time;
                continue;

            case NI_PEN_HOLD_VISUAL:
                if (!NiPenInSlop(Pen) || Pen->Path > NiPenLength(Engine, NI_PEN_PATH_LIMIT) || !HoldAllowed)
                {
                    NiPenStartDrag(Pen, NI_EV_DRAG, Point, NI_PEN_MODE_NORMAL);
                    return;
                }
                if (Elapsed >= NI_PEN_HOLD_SETTLE)
                {
                    NiPenPost(Pen, NI_EV_HOLD_ENTER, Point);
                    Pen->State = NI_PEN_HELD;
                    Pen->StateTime = Input->Time;
                }
                return;

            case NI_PEN_HELD:
                if (!NiPenInSlop(Pen) || !HoldAllowed)
                {
                    NiPenStartDrag(Pen, NI_EV_RIGHT_DRAG, Point, NI_PEN_MODE_NONE);
                    return;
                }
                if (Elapsed < (ULONG)Params->PenLongHoldTime)
                    return;
                Pen->State = NI_PEN_LONG_HOLD;
                Pen->StateTime = Input->Time;
                continue;

            case NI_PEN_LONG_HOLD:
                if (!NiPenInSlop(Pen))
                {
                    NiPenStartDrag(Pen, NI_EV_RIGHT_DRAG, Point, NI_PEN_MODE_NONE);
                    return;
                }
                if (Elapsed >= NI_PEN_LONG_HOLD_WAIT)
                {
                    NiPenPost(Pen, NI_EV_HOLD_TIMEOUT, Point);
                    Pen->State = NI_PEN_RESTING;
                }
                return;

            case NI_PEN_TAPPED:
                if (Elapsed >= NI_PEN_TAP_WINDOW)
                    Pen->State = NI_PEN_IDLE;
                return;

            case NI_PEN_RESTING:
                if (!NiPenInSlop(Pen) || Pen->Path > NiPenLength(Engine, NI_PEN_PATH_LIMIT))
                    NiPenStartDrag(Pen, NI_EV_DRAG, Point, NI_PEN_MODE_NORMAL);
                return;

            default:
                return;
        }
    }
}

static
VOID
NiPenLogicUp(
    _Inout_ PNI_ENGINE Engine,
    _In_ const NI_INPUT *Input)
{
    PNI_PEN Pen = &Engine->Pen;
    POINT Point;

    Point.x = Input->X;
    Point.y = Input->Y;
    NiPenTapsUp(&Pen->Taps, Point.x, Point.y, Input->Time);

    switch (Pen->State)
    {
        case NI_PEN_PRESSED:
        case NI_PEN_SETTLED:
        case NI_PEN_HOLD_VISUAL:
            if (Pen->Mode != NI_PEN_MODE_NORMAL)
            {
                NiPenPost(Pen, NI_EV_SECONDARY_TAP, Point);
                break;
            }
            /* A plain stroke that stayed put is a tap and opens the double tap window */
            NiPenPost(Pen, NI_EV_TAP, Point);
            Pen->State = NI_PEN_TAPPED;
            Pen->StateTime = Input->Time;
            return;

        case NI_PEN_RESTING:
            NiPenPost(Pen, NI_EV_TAP, Point);
            Pen->State = NI_PEN_TAPPED;
            Pen->StateTime = Input->Time;
            return;

        case NI_PEN_HELD:
        case NI_PEN_LONG_HOLD:
            NiPenPost(Pen, Engine->Config[NI_SLOT_PEN].SecondaryTap ? NI_EV_SECONDARY_TAP : NI_EV_HOLD_LEAVE, Point);
            break;

        case NI_PEN_DRAGGING:
            NiPenPost(Pen, NI_EV_DRAG_END, Point);
            break;

        case NI_PEN_DOUBLE:
            break;

        default:
            return;
    }

    Pen->State = NI_PEN_IDLE;
}

static
BOOLEAN
NiPenManipulates(
    _In_ PNI_ENGINE Engine)
{
    PNI_KIND_CONFIG Config = &Engine->Config[NI_SLOT_PEN];

    return Config->ManipulationProcessing && !Config->Drag;
}

static
VOID
NiPenResetManip(
    _Inout_ PNI_ENGINE Engine)
{
    PNI_PEN Pen = &Engine->Pen;
    FLOAT Threshold = (FLOAT)(10 * Engine->Params.PenHoldRadiusTenths);

    NiManipReset(&Pen->Manip, Threshold, Threshold * 2.0f);
    NiManipSetPivot(&Pen->Manip, Engine->PivotX, Engine->PivotY, Engine->PivotRadius);
}

VOID
NiPenReset(
    _Inout_ PNI_ENGINE Engine)
{
    PNI_PEN Pen = &Engine->Pen;

    Pen->Converter.Current = 0;
    Pen->Converter.GroupOpen = FALSE;
    Pen->Converter.RightDrag = FALSE;
    NiPenResetManip(Engine);
    ZeroMemory(&Pen->Inertia, sizeof(Pen->Inertia));
    NiPenResetState(Pen);
    Pen->PointerId = (UINT32)-1;
    Pen->InInertia = FALSE;
    Pen->Barrel = FALSE;
    Pen->FlicksBlocked = TRUE;
    Pen->SlopCentered = FALSE;
    Pen->AnchorMoved = FALSE;
}

VOID
NiPenDown(
    _Inout_ PNI_ENGINE Engine,
    _In_ const NI_INPUT *Input)
{
    PNI_PEN Pen = &Engine->Pen;
    BOOLEAN Manipulated = FALSE;

    if (Pen->PointerId == (UINT32)-1)
        Pen->PointerId = Input->PointerId;
    else if (Pen->PointerId != Input->PointerId)
        return;

    if (Pen->InInertia)
    {
        NiStopInertia(Engine, &Pen->Inertia);
        Pen->InInertia = FALSE;
    }

    NiPenLogicDown(Engine, Input);
    NiPenResetManip(Engine);

    if (NiPenManipulates(Engine))
    {
        Manipulated = NiManipContactDown(&Pen->Manip,
                                         Input->PointerId,
                                         Input->X,
                                         Input->Y,
                                         Input->Time,
                                         Pen->State == NI_PEN_DRAGGING);
    }
    NiPenOutput(Engine, Manipulated, FALSE);
}

VOID
NiPenMove(
    _Inout_ PNI_ENGINE Engine,
    _In_ const NI_INPUT *Input)
{
    PNI_PEN Pen = &Engine->Pen;
    BOOLEAN Manipulated = FALSE;

    if (Input->PointerId != Pen->PointerId)
        return;

    NiPenLogicMove(Engine, Input);
    if (NiPenManipulates(Engine))
    {
        Manipulated = NiManipContactMove(&Pen->Manip,
                                         Input->PointerId,
                                         Input->X,
                                         Input->Y,
                                         Input->Time,
                                         Pen->State == NI_PEN_DRAGGING);
    }
    NiPenOutput(Engine, Manipulated, FALSE);
}

VOID
NiPenUp(
    _Inout_ PNI_ENGINE Engine,
    _In_ const NI_INPUT *Input)
{
    PNI_PEN Pen = &Engine->Pen;
    PNI_KIND_CONFIG Config = &Engine->Config[NI_SLOT_PEN];
    BOOLEAN Dragging = (Pen->State == NI_PEN_DRAGGING);

    if (Input->PointerId != Pen->PointerId)
        return;

    NiPenLogicUp(Engine, Input);

    if (NiPenManipulates(Engine) &&
        NiManipContactUp(&Pen->Manip, Input->PointerId, Input->X, Input->Y, Input->Time, Dragging))
    {
        /* The completion replaces any tap or drag end the stroke produced */
        NiConverterStop(&Pen->Converter, (LONG)Pen->Manip.Result.X, (LONG)Pen->Manip.Result.Y, TRUE);
        Pen->QueueCount = 0;
        Pen->QueueHead = 0;
        Pen->InInertia = NiFinishManipulation(Engine, &Pen->Manip, &Pen->Manip.Result, &Pen->Inertia, Config->Manipulation, Input->Time);
    }
    else
    {
        NiPenOutput(Engine, FALSE, FALSE);
    }

    Pen->PointerId = (UINT32)-1;
}

/** @brief Only a coasting manipulation runs on the timer; pen holds advance with packets. */
VOID
NiPenTimer(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Time)
{
    PNI_PEN Pen = &Engine->Pen;

    if (Pen->InInertia)
        Pen->InInertia = NiTickInertia(Engine, &Pen->Inertia, Time);
}

VOID
NiPenStop(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Time)
{
    PNI_PEN Pen = &Engine->Pen;

    if (Pen->InInertia)
        NiStopInertia(Engine, &Pen->Inertia);
    else if (Pen->Manip.Started && NiManipStop(&Pen->Manip, Time))
        NiEmitManipulation(Engine, &Pen->Manip.Result, FALSE);
    else
        NiConverterStop(&Pen->Converter, Pen->Current.x, Pen->Current.y, FALSE);

    NiPenResetState(Pen);
    Pen->InInertia = FALSE;
    Pen->PointerId = (UINT32)-1;
}

ULONG
NiPenTimeToIdle(
    _In_ PNI_ENGINE Engine)
{
    PNI_PEN Pen = &Engine->Pen;

    if (!NiPenTapsQualifies(&Pen->Taps, &Engine->Params.PenTaps))
        return 0;
    return Pen->Taps.UpTime + (ULONG)Engine->Params.PenTaps.MaxGap;
}

/* Touch and touchpad. */

static
LONG
NiTouchFind(
    _In_ PNI_TOUCH Touch,
    _In_ UINT32 Id)
{
    ULONG Index;

    for (Index = 0; Index < Touch->ContactCount; Index++)
    {
        if (Touch->Contacts[Index].Id == Id)
            return (LONG)Index;
    }
    return -1;
}

static
PNI_KIND_CONFIG
NiTouchConfig(
    _In_ PNI_ENGINE Engine,
    _In_ PNI_TOUCH Touch)
{
    return &Engine->Config[Touch->Touchpad ? NI_SLOT_TOUCHPAD : NI_SLOT_TOUCH];
}

/* Release velocity shaping, panning smoothing, output prediction and palm delay for touch. */

#define NI_THUMB_WINDOW          500
#define NI_THUMB_MIN_SCORE       0.375f
#define NI_THUMB_MIN_COSINE      0.70710677f
#define NI_THUMB_PEAK_DECAY      0.0051293294f
#define NI_QUICK_FLICK_TIME      150
#define NI_SMOOTH_MAX_IDLE       1
#define NI_SMOOTH_OVERSHOOT      150.0f
#define NI_SMOOTH_LAG            100.0f
#define NI_SMOOTH_GAIN_SCALE     1e-5f
#define NI_SMOOTH_GAIN_MIN       0.003f
#define NI_SMOOTH_GAIN_MAX       0.2f
#define NI_SMOOTH_IDLE_SPEED     3.5f
#define NI_SMOOTH_FAST_SPEED     8.5f

/* HIMETRIC travel that turns a resting two finger gesture into a manipulation. */
#define NI_PROMOTE_TOUCH         350
#define NI_PROMOTE_TOUCHPAD      100

/** @brief Shaping only runs for touch screens without exact manipulation. */
static
BOOLEAN
NiTouchShapes(
    _In_ PNI_KIND_CONFIG Config,
    _In_ PNI_TOUCH Touch)
{
    return !Touch->Touchpad && !(Config->Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_EXACT);
}

static
BOOLEAN
NiTouchAllowsX(
    _In_ PNI_KIND_CONFIG Config)
{
    return (Config->Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_X) != 0;
}

static
BOOLEAN
NiTouchAllowsY(
    _In_ PNI_KIND_CONFIG Config)
{
    return (Config->Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_Y) != 0;
}

static
VOID
NiThumbReset(
    _Out_ PNI_THUMB Thumb)
{
    ZeroMemory(Thumb, sizeof(*Thumb));
    Thumb->Enabled = TRUE;
    Thumb->AxisCosine = 1.0f;
}

/** @brief Locks the stroke to one axis when only one translation axis is available. */
static
VOID
NiThumbSetAxis(
    _Inout_ PNI_THUMB Thumb,
    _In_ BOOLEAN AllowX,
    _In_ BOOLEAN AllowY)
{
    if (!Thumb->Enabled || Thumb->Axis != NI_THUMB_AXIS_NONE || AllowX == AllowY)
        return;
    Thumb->Axis = AllowX ? NI_THUMB_AXIS_X : NI_THUMB_AXIS_Y;
}

/** @brief Folds one contact sample into the running thumb score. */
static
VOID
NiThumbUpdate(
    _Inout_ PNI_THUMB Thumb,
    _In_ const NI_INPUT *Input,
    _In_ ULONG Count,
    _In_ BOOLEAN Manipulating)
{
    FLOAT Sample = 0.0f;
    LONGLONG FromFirstX;
    LONGLONG FromFirstY;
    LONGLONG LengthSquared;
    LONGLONG Along;

    if (!Thumb->Enabled)
        return;

    if (Input->ThumbScore >= 0.0f)
        Sample = min(Input->ThumbScore, 1.0f);

    if (!(Input->Flags & NI_IN_THUMB) || Count != 1)
    {
        Thumb->Enabled = FALSE;
        return;
    }

    if (!Thumb->Samples)
    {
        Thumb->First.x = Input->X;
        Thumb->First.y = Input->Y;
        Thumb->FirstTime = Input->Time;
        Thumb->LastTime = Input->Time;
        Thumb->DecayTime = Input->Time;
        Thumb->Samples = 1;
        Thumb->Score = Sample;
        return;
    }

    if (Input->Time - Thumb->FirstTime >= NI_THUMB_WINDOW || Thumb->Samples == MAXLONG)
    {
        Thumb->Enabled = FALSE;
        return;
    }

    if (Thumb->Axis != NI_THUMB_AXIS_NONE)
    {
        FromFirstX = (LONGLONG)Input->X - Thumb->First.x;
        FromFirstY = (LONGLONG)Input->Y - Thumb->First.y;

        /* Only forward progress counts; a reversal while manipulating rules out a flick */
        if (FromFirstX * ((LONGLONG)Input->X - Thumb->Last.x) + FromFirstY * ((LONGLONG)Input->Y - Thumb->Last.y) >= 0)
        {
            LengthSquared = FromFirstX * FromFirstX + FromFirstY * FromFirstY;
            if (LengthSquared > 0)
            {
                Along = (Thumb->Axis == NI_THUMB_AXIS_X) ? FromFirstX : FromFirstY;
                Thumb->AxisCosine = (FLOAT)((double)(Along < 0 ? -Along : Along) / sqrt((double)LengthSquared));
                Sample *= Thumb->AxisCosine;
            }
        }
        else if (Manipulating)
        {
            Thumb->Enabled = FALSE;
        }
    }

    Thumb->Last.x = Input->X;
    Thumb->Last.y = Input->Y;
    Thumb->LastTime = Input->Time;
    Thumb->Score = ((FLOAT)Thumb->Samples * Thumb->Score + Sample) / (FLOAT)(Thumb->Samples + 1);
    Thumb->Samples++;
}

static
BOOLEAN
NiThumbDetected(
    _In_ const NI_THUMB *Thumb)
{
    return Thumb->Enabled && Thumb->Axis != NI_THUMB_AXIS_NONE && Thumb->Score > NI_THUMB_MIN_SCORE;
}

/** @brief Squared speed with the off axis part credited back to the flick axis. */
static
FLOAT
NiThumbAxisSpeed(
    _In_ const NI_THUMB *Thumb,
    _In_ const MANIPULATION_VELOCITY *Velocity)
{
    FLOAT Cosine = max(Thumb->AxisCosine, NI_THUMB_MIN_COSINE);
    FLOAT AlongX = Velocity->velocityX / Cosine;
    FLOAT AlongY = Velocity->velocityY / Cosine;

    return AlongX * AlongX + AlongY * AlongY;
}

/** @brief Tracks the decaying peak speed of the stroke and settles the axis once rails lock. */
static
VOID
NiThumbTrackPeak(
    _Inout_ PNI_THUMB Thumb,
    _In_ const NI_MANIP_RESULT *Result)
{
    FLOAT Keep;
    FLOAT Speed;

    if (!Thumb->Enabled)
        return;

    Keep = max(0.0f, 1.0f - (FLOAT)(Thumb->LastTime - Thumb->DecayTime) * NI_THUMB_PEAK_DECAY);
    Thumb->PeakSpeed *= Keep * Keep;
    Thumb->DecayTime = Thumb->LastTime;

    Speed = NiThumbAxisSpeed(Thumb, &Result->Velocity);
    if (Speed > Thumb->PeakSpeed)
        Thumb->PeakSpeed = Speed;

    if (Result->Rails == MANIPULATION_RAILS_STATE_RAILED && Thumb->Axis == NI_THUMB_AXIS_NONE)
        NiThumbSetAxis(Thumb, Result->Velocity.velocityX != 0.0f, Result->Velocity.velocityY != 0.0f);
}

/** @brief Raises a detected thumb flick to at least its peak speed along the flick axis. */
static
VOID
NiThumbBoost(
    _In_ const NI_THUMB *Thumb,
    _Inout_ MANIPULATION_VELOCITY *Velocity)
{
    FLOAT Speed;
    FLOAT Factor;

    if (!NiThumbDetected(Thumb))
        return;

    Speed = Velocity->velocityX * Velocity->velocityX + Velocity->velocityY * Velocity->velocityY;
    if (Speed == 0.0f)
        return;

    Factor = sqrtf(max(Thumb->PeakSpeed, NiThumbAxisSpeed(Thumb, Velocity)) / Speed);
    Velocity->velocityX *= Factor;
    Velocity->velocityY *= Factor;
}

static
VOID
NiQuickFlickReset(
    _Out_ PNI_QUICK_FLICK Flick)
{
    Flick->Active = TRUE;
    Flick->Primed = TRUE;
}

/** @brief Records the first and last distinct points of a stroke that is still short enough. */
static
VOID
NiQuickFlickUpdate(
    _Inout_ PNI_TOUCH Touch,
    _In_ const NI_INPUT *Input)
{
    PNI_QUICK_FLICK Flick = &Touch->QuickFlick;

    if (!Flick->Active)
        return;

    if ((ULONG)Touch->Params->TranslationMin > 1 || Touch->ContactCount > 1)
    {
        Flick->Active = FALSE;
        return;
    }

    if (Flick->Primed)
    {
        Flick->Primed = FALSE;
        Flick->PreviousTime = Touch->PreviousTime;
        Flick->First.x = Flick->Last.x = Input->X;
        Flick->First.y = Flick->Last.y = Input->Y;
        Flick->FirstTime = Flick->LastTime = Input->Time;
    }

    if (Input->Time - Touch->FirstDownTime >= NI_QUICK_FLICK_TIME)
    {
        Flick->Active = FALSE;
        return;
    }

    if (Flick->Last.x != Input->X || Flick->Last.y != Input->Y)
    {
        Flick->Last.x = Input->X;
        Flick->Last.y = Input->Y;
        Flick->LastTime = Input->Time;
    }
}

static
BOOLEAN
NiQuickFlickDetected(
    _In_ PNI_TOUCH Touch)
{
    return Touch->QuickFlick.Active &&
           !Touch->ContactCount &&
           (ULONG)(Touch->LiftTime - Touch->FirstDownTime) < NI_QUICK_FLICK_TIME;
}

/** @brief Rebuilds the release velocity from the end points of the stroke. */
static
VOID
NiQuickFlickVelocity(
    _In_ PNI_TOUCH Touch,
    _In_ PNI_KIND_CONFIG Config,
    _In_ const NI_MANIP_RESULT *Result,
    _Out_ MANIPULATION_VELOCITY *Velocity)
{
    const NI_QUICK_FLICK *Flick = &Touch->QuickFlick;
    ULONG Span = Flick->LastTime - Flick->FirstTime;
    LONG StartX = Flick->First.x;
    LONG StartY = Flick->First.y;
    BOOLEAN Railed = (Result->Rails == MANIPULATION_RAILS_STATE_RAILED);

    *Velocity = Result->Velocity;

    if (!Span || (Flick->First.x == Flick->Last.x && Flick->First.y == Flick->Last.y))
    {
        Span = Flick->LastTime - Flick->PreviousTime;
        StartX = Touch->Vector[0].StartX;
        StartY = Touch->Vector[0].StartY;
        if (!Span)
            return;
    }

    if (NiTouchAllowsX(Config) && (!Railed || Result->Velocity.velocityX != 0.0f))
        Velocity->velocityX = (FLOAT)(Flick->Last.x - StartX) / (FLOAT)Span;
    if (NiTouchAllowsY(Config) && (!Railed || Result->Velocity.velocityY != 0.0f))
        Velocity->velocityY = (FLOAT)(Flick->Last.y - StartY) / (FLOAT)Span;
}

/** @brief Steps the smoothed output toward the input while following the average speed. */
static
FLOAT
NiSmoothCorrect(
    _In_ const NI_SMOOTH_AXIS *Axis,
    _In_ FLOAT Cumulative,
    _In_ FLOAT Delta,
    _In_ ULONG Span,
    _In_ FLOAT Keep,
    _In_ FLOAT Scale)
{
    FLOAT Overshoot = NI_SMOOTH_OVERSHOOT * Scale;
    FLOAT Lag = NI_SMOOTH_LAG * Scale;
    FLOAT Step;
    FLOAT Error;
    FLOAT Nudge;

    Step = (Cumulative - Axis->Output) * Axis->Gain + Keep * Axis->AverageSpeed * (FLOAT)Span;
    Error = Axis->Output + Step - Cumulative;

    /* Too far off the input in the direction of travel: take the raw delta */
    if ((Axis->Direction > 0 && Error < -Overshoot) || (Axis->Direction < 0 && Error > Overshoot))
    {
        Step = Delta;
        Error = Axis->Output + Delta - Cumulative;
    }

    if (Error != 0.0f)
    {
        Nudge = min(5.0f, fabsf((FLOAT)Span * Axis->AverageSpeed) * 0.005f) * Scale;
        Step += (Error > 0.0f) ? -Nudge : Nudge;
        Error = Axis->Output + Step - Cumulative;
    }

    /* Never move against the direction of travel and never trail the input by more than the lag */
    if ((Step > 0.0f && Axis->Direction < 0) || (Step < 0.0f && Axis->Direction > 0))
        return 0.0f;
    if (Axis->Direction > 0 && Error > Lag)
        return max(0.0f, Lag + Cumulative - Axis->Output);
    if (Axis->Direction < 0 && Error < -Lag)
        return min(0.0f, Cumulative - Lag - Axis->Output);
    return Step;
}

static
VOID
NiSmoothUpdate(
    _Inout_ PNI_SMOOTH_AXIS Axis,
    _Inout_ FLOAT *Cumulative,
    _Inout_ FLOAT *Delta,
    _In_ FLOAT Velocity,
    _In_ ULONG Time,
    _In_ FLOAT Scale)
{
    FLOAT Step = *Delta;
    FLOAT Error = Axis->Output + *Delta - *Cumulative;
    FLOAT Speed;
    FLOAT Keep;
    ULONG Span;

    if (Axis->Restart)
    {
        Axis->Restart = FALSE;
        Axis->Output = *Cumulative;
        Axis->AverageSpeed = Velocity;
        Axis->Direction = 0;
        Axis->IdleCount = 0;
        Axis->Gain = 1.0f;
        Axis->LastTime = Time;
        return;
    }

    if (Time > Axis->LastTime)
    {
        Span = Time - Axis->LastTime;
        Speed = *Delta / (FLOAT)Span;
        if (Speed == 0.0f)
        {
            Axis->IdleCount++;
        }
        else
        {
            Axis->IdleCount = 0;
            Axis->Direction = (Speed > 0.0f) ? 1 : -1;
        }

        Keep = 1.0f - Axis->Gain;
        Axis->AverageSpeed = Axis->Gain * Speed + Keep * Axis->AverageSpeed;

        /* Pauses, stops after a fast stroke and fast motion pass through unsmoothed */
        if (Axis->IdleCount <= NI_SMOOTH_MAX_IDLE &&
            !(Speed == 0.0f && NI_SMOOTH_IDLE_SPEED * Scale <= fabsf(Axis->AverageSpeed)) &&
            NI_SMOOTH_FAST_SPEED * Scale > fabsf(Speed))
        {
            Step = NiSmoothCorrect(Axis, *Cumulative, *Delta, Span, Keep, Scale);
            Error = Axis->Output + Step - *Cumulative;
        }
    }

    Axis->Output += Step;
    Axis->Gain = max(NI_SMOOTH_GAIN_MIN, min(Error * NI_SMOOTH_GAIN_SCALE * Error, NI_SMOOTH_GAIN_MAX));
    Axis->LastTime = Time;
    *Cumulative = Axis->Output;
    *Delta = Step;
}

/** @brief Smooths single finger panning; a second finger hands control back to the raw values. */
static
VOID
NiTouchSmooth(
    _Inout_ PNI_TOUCH Touch,
    _In_ PNI_KIND_CONFIG Config,
    _Inout_ PNI_MANIP_RESULT Result,
    _In_ ULONG Time,
    _In_ FLOAT Scale)
{
    if (Touch->ContactCount > 1)
    {
        Touch->SmoothArmed = FALSE;
        return;
    }

    if (!Touch->SmoothArmed)
    {
        Touch->Smooth[0].Restart = TRUE;
        Touch->Smooth[1].Restart = TRUE;
        Touch->SmoothArmed = TRUE;
    }

    if (NiTouchAllowsX(Config))
    {
        if (Touch->ContactCount)
        {
            NiSmoothUpdate(&Touch->Smooth[0],
                           &Result->Cumulative.translationX,
                           &Result->Delta.translationX,
                           Result->Velocity.velocityX,
                           Time,
                           Scale);
        }
        else
        {
            Result->Cumulative.translationX = Touch->Smooth[0].Output;
            Result->Delta.translationX = 0.0f;
        }
    }

    if (NiTouchAllowsY(Config))
    {
        if (Touch->ContactCount)
        {
            NiSmoothUpdate(&Touch->Smooth[1],
                           &Result->Cumulative.translationY,
                           &Result->Delta.translationY,
                           Result->Velocity.velocityY,
                           Time,
                           Scale);
        }
        else
        {
            Result->Cumulative.translationY = Touch->Smooth[1].Output;
            Result->Delta.translationY = 0.0f;
        }
    }
}

static
VOID
NiPredictorInput(
    _Inout_ PNI_PREDICTOR Predictor,
    _In_ ULONG Time,
    _In_ const MANIPULATION_VELOCITY *Velocity)
{
    ULONG Elapsed;
    double Interval = 0.0;
    FLOAT RawX;
    FLOAT RawY;

    if (!Predictor->Samples)
    {
        ZeroMemory(Predictor, sizeof(*Predictor));
        Predictor->Samples = 1;
        Predictor->LastTime = Time;
        Predictor->VelocityX = Predictor->PreviousVelocityX = Velocity->velocityX;
        Predictor->VelocityY = Predictor->PreviousVelocityY = Velocity->velocityY;
    }

    if (Predictor->LastTime >= Time)
        return;

    if (Predictor->Samples != MAXLONG)
    {
        Elapsed = Time - Predictor->LastTime + Predictor->Elapsed;
        if (Elapsed > Predictor->Elapsed)
        {
            Predictor->Elapsed = Elapsed;
            Predictor->Samples++;
        }
    }
    if (Predictor->Samples > 1)
        Interval = (double)Predictor->Elapsed / (double)(Predictor->Samples - 1);

    Predictor->VelocityX = Predictor->PreviousVelocityX * 0.5f + Velocity->velocityX * 0.5f;
    Predictor->VelocityY = Velocity->velocityY * 0.5f + Predictor->PreviousVelocityY * 0.5f;

    /* Acceleration needs enough history to be trusted */
    if (Interval > 0.0 && Predictor->Elapsed > 600)
    {
        RawX = (FLOAT)((Velocity->velocityX - Predictor->PreviousVelocityX) / Interval);
        RawY = (FLOAT)((Velocity->velocityY - Predictor->PreviousVelocityY) / Interval);
        Predictor->AccelerationX = Predictor->PreviousAccelerationX * 0.25f + RawX * 0.75f;
        Predictor->AccelerationY = RawY * 0.75f + Predictor->PreviousAccelerationY * 0.25f;
        Predictor->PreviousAccelerationX = RawX;
        Predictor->PreviousAccelerationY = RawY;
    }

    Predictor->LastTime = Time;
    Predictor->PreviousVelocityX = Velocity->velocityX;
    Predictor->PreviousVelocityY = Velocity->velocityY;
    Predictor->Coasting = FALSE;
}

static
VOID
NiPredictorInertia(
    _Inout_ PNI_PREDICTOR Predictor,
    _In_ ULONG Time,
    _In_ const MANIPULATION_VELOCITY *Velocity,
    _In_ FLOAT AccelerationX,
    _In_ FLOAT AccelerationY)
{
    if (Predictor->LastTime >= Time)
        return;

    Predictor->PreviousVelocityX = Predictor->VelocityX;
    Predictor->PreviousVelocityY = Predictor->VelocityY;
    Predictor->PreviousAccelerationX = Predictor->AccelerationX;
    Predictor->PreviousAccelerationY = Predictor->AccelerationY;
    Predictor->VelocityX = Velocity->velocityX;
    Predictor->VelocityY = Velocity->velocityY;
    Predictor->AccelerationX = AccelerationX;
    Predictor->AccelerationY = AccelerationY;
    Predictor->LastTime = Time;
    Predictor->Coasting = TRUE;
}

/** @brief Fades prediction in over the first samples and out as the frame grows stale. */
static
FLOAT
NiPredictorDamping(
    _In_ const NI_PREDICTOR *Predictor,
    _In_ ULONG Ahead,
    _In_ ULONG Frame)
{
    FLOAT Fade = 0.0f;

    if (Predictor->Elapsed <= 20)
        return 0.0f;
    if (Predictor->Elapsed <= 300)
        return (FLOAT)(LONG)(Predictor->Elapsed - 20) / 280.0f * 0.6f;
    if (Ahead >= 2 * Frame)
        return 0.6f;
    if (2 * Frame > Frame)
        Fade = (FLOAT)(LONG)(2 * Frame - Ahead) / (FLOAT)Frame;
    return Fade * 0.099999964f + 0.6f;
}

static
FLOAT
NiPredictorAxis(
    _In_ BOOLEAN Coasting,
    _In_ FLOAT Velocity,
    _In_ FLOAT Acceleration,
    _In_ ULONG Ahead)
{
    ULONG Steps = Ahead;
    LONG Stop;

    /* While coasting the motion stops once the deceleration uses up the velocity */
    if (Coasting && Acceleration != 0.0f)
    {
        Stop = (LONG)floorf(fabsf(Velocity / Acceleration));
        if (Ahead > (ULONG)Stop)
            Steps = (ULONG)Stop;
    }

    return (FLOAT)Steps * Acceleration * (FLOAT)Steps * 0.5f + (FLOAT)Steps * Velocity;
}

VOID
NiTouchPredict(
    _In_ PNI_TOUCH Touch,
    _In_ ULONG Ahead,
    _In_ ULONG Frame,
    _Out_ MANIPULATION_TRANSFORM *Transform)
{
    const NI_PREDICTOR *Predictor = &Touch->Predictor;
    FLOAT Damping;

    ZeroMemory(Transform, sizeof(*Transform));
    Transform->scale = 1.0f;
    if (Touch->Touchpad)
        return;

    Transform->translationX = NiPredictorAxis(Predictor->Coasting, Predictor->VelocityX, Predictor->AccelerationX, Ahead);
    Transform->translationY = NiPredictorAxis(Predictor->Coasting, Predictor->VelocityY, Predictor->AccelerationY, Ahead);
    if (!Predictor->Coasting)
    {
        Damping = NiPredictorDamping(Predictor, Ahead, Frame);
        Transform->translationX *= Damping;
        Transform->translationY *= Damping;
    }
}

/** @brief Effective inertia acceleration along one axis: opposes the initial motion until it stops. */
static
FLOAT
NiInertiaAcceleration(
    _In_ const NI_MOTION *Motion)
{
    if (Motion->Done)
        return 0.0f;
    return (FLOAT)((Motion->Velocity > 0.0) ? -Motion->Deceleration : Motion->Deceleration);
}

static
VOID
NiDelayReset(
    _Inout_ PNI_TOUCH Touch,
    _In_ const NI_PARAMS *Params)
{
    ZeroMemory(&Touch->Delay, sizeof(Touch->Delay));
    Touch->Delay.Active = (Params->DelayConfiguration != 1);
}

/**
 * @brief Palm delay gate for one manipulation result.
 * @return FALSE while the manipulation is held back.
 */
static
BOOLEAN
NiDelayAllows(
    _Inout_ PNI_ENGINE Engine,
    _Inout_ PNI_TOUCH Touch,
    _Inout_ PNI_MANIP_RESULT Result,
    _In_ ULONG Time)
{
    PNI_DELAY Delay = &Touch->Delay;
    NI_MANIP_RESULT Start;

    /*
     * One finger that left the drag radius is not a palm. A second finger
     * starts the timer; anything else keeps waiting.
     */
    if (Delay->Active && !Delay->Started && Result->Phase != NI_PHASE_NONE)
    {
        if (Touch->ContactCount == 1)
        {
            if (!Touch->Manip.BelowThreshold)
                Delay->Active = FALSE;
        }
        else if (Touch->ContactCount == 2)
        {
            Delay->Started = TRUE;
            Delay->StartTime = Time;
        }
    }

    if (Delay->Active && Delay->Started && !Delay->Released)
        Delay->Released = (Time - Delay->StartTime >= (ULONG)Engine->Params.DelayDuration);
    if (Delay->Active && !Delay->Released)
    {
        if (Result->Phase == NI_PHASE_STARTED)
            Delay->Withheld = TRUE;
        return FALSE;
    }

    /* The start that was held back goes out with the first released result */
    if (Delay->Withheld)
    {
        Delay->Withheld = FALSE;
        if (Result->Phase == NI_PHASE_DELTA)
        {
            Result->Phase = NI_PHASE_STARTED;
        }
        else if (Result->Phase == NI_PHASE_COMPLETED)
        {
            Start = *Result;
            Start.Phase = NI_PHASE_STARTED;
            NiEmitManipulation(Engine, &Start, FALSE);
        }
    }
    return TRUE;
}

static
VOID
NiPivotReset(
    _Out_ PNI_PIVOT Pivot)
{
    ZeroMemory(Pivot, sizeof(*Pivot));
    Pivot->SumValid = TRUE;
}

/**
 * @brief Folds a resting point into the pivot. The pivot is the mean of the points
 *        until the unsigned sums overflow, then the center of their bounding box.
 */
static
VOID
NiPivotAdd(
    _Inout_ PNI_PIVOT Pivot,
    _In_ LONG X,
    _In_ LONG Y)
{
    ULONG Width;
    ULONG Height;
    ULONG Sum;
    BOOLEAN Overflow;

    if (Pivot->Count + 1 < Pivot->Count)
        return;
    Pivot->Count++;

    if (Pivot->Count == 1)
    {
        Pivot->X = Pivot->MinX = Pivot->MaxX = X;
        Pivot->Y = Pivot->MinY = Pivot->MaxY = Y;
        Pivot->SumX = (ULONG)X;
        Pivot->SumY = (ULONG)Y;
        return;
    }

    Pivot->MaxX = max(Pivot->MaxX, X);
    Pivot->MinX = min(Pivot->MinX, X);
    Pivot->MaxY = max(Pivot->MaxY, Y);
    Pivot->MinY = min(Pivot->MinY, Y);

    if (Pivot->SumValid)
    {
        Sum = Pivot->SumX + (ULONG)X;
        Overflow = (Sum < Pivot->SumX);
        Pivot->SumX = Overflow ? (ULONG)-1 : Sum;
        if (!Overflow)
        {
            Sum = Pivot->SumY + (ULONG)Y;
            Overflow = (Sum < Pivot->SumY);
            Pivot->SumY = Overflow ? (ULONG)-1 : Sum;
        }
        if (!Overflow)
        {
            if (Pivot->SumX)
                Pivot->X = (LONG)(Pivot->SumX / Pivot->Count);
            if (Pivot->SumY)
                Pivot->Y = (LONG)(Pivot->SumY / Pivot->Count);
            return;
        }
    }

    Pivot->SumValid = FALSE;
    Width = (ULONG)Pivot->MaxX - (ULONG)Pivot->MinX;
    Height = (ULONG)Pivot->MaxY - (ULONG)Pivot->MinY;
    if (Width)
        Pivot->X = (LONG)((ULONG)Pivot->MinX + (Width >> 1));
    if (Height)
        Pivot->Y = (LONG)((ULONG)Pivot->MinY + (Height >> 1));
}

/** @brief Starts a gesture vector at a resting finger. */
static
VOID
NiTouchStartVector(
    _Out_ NI_TOUCH_VECTOR *Vector,
    _In_ UINT32 Id,
    _In_ LONG X,
    _In_ LONG Y)
{
    Vector->Valid = TRUE;
    Vector->Resting = TRUE;
    Vector->Id = Id;
    Vector->StartX = X;
    Vector->StartY = Y;
    NiPivotReset(&Vector->Pivot);
    NiPivotAdd(&Vector->Pivot, X, Y);
}

/** @brief Restarts the gesture vector from where its finger is now. */
static
VOID
NiTouchReuseVector(
    _Inout_ PNI_TOUCH Touch,
    _Inout_ NI_TOUCH_VECTOR *Vector)
{
    LONG Index = NiTouchFind(Touch, Vector->Id);

    if (Index < 0)
        return;
    NiTouchStartVector(Vector, Vector->Id, Touch->Contacts[Index].X, Touch->Contacts[Index].Y);
}

/** @brief Adds a move of a resting vector finger to its pivot. */
static
VOID
NiTouchVectorMove(
    _Inout_ PNI_TOUCH Touch,
    _In_ UINT32 Id,
    _In_ LONG X,
    _In_ LONG Y)
{
    ULONG Index;

    for (Index = 0; Index < ARRAYSIZE(Touch->Vector); Index++)
    {
        NI_TOUCH_VECTOR *Vector = &Touch->Vector[Index];

        if (Vector->Valid && Vector->Resting && Vector->Id == Id)
            NiPivotAdd(&Vector->Pivot, X, Y);
    }
}

/** @brief Rebases the gesture vectors after one of their fingers lifts. */
static
VOID
NiTouchVectorsUp(
    _Inout_ PNI_TOUCH Touch,
    _In_ UINT32 Id)
{
    if (Touch->Vector[1].Valid && Touch->Vector[1].Id == Id)
    {
        Touch->Vector[1].Valid = FALSE;
        NiTouchReuseVector(Touch, &Touch->Vector[0]);
    }
    else if (Touch->Vector[0].Valid && Touch->Vector[0].Id == Id)
    {
        Touch->Vector[0] = Touch->Vector[1];
        Touch->Vector[1].Valid = FALSE;
        NiTouchReuseVector(Touch, &Touch->Vector[0]);
    }
}

VOID
NiTouchReset(
    _Inout_ PNI_ENGINE Engine,
    _Inout_ PNI_TOUCH Touch)
{
    FLOAT Threshold = (FLOAT)Touch->Params->DragRadius;

    Touch->Converter.Current = 0;
    Touch->Converter.GroupOpen = FALSE;
    Touch->Converter.RightDrag = FALSE;
    NiManipReset(&Touch->Manip, Threshold, Threshold * 2.0f);
    ZeroMemory(&Touch->Inertia, sizeof(Touch->Inertia));
    ZeroMemory(&Touch->Taps, sizeof(Touch->Taps));
    Touch->ContactCount = 0;
    Touch->PeakCount = 0;
    Touch->PrimaryId = (UINT32)-1;
    Touch->PrimaryState = NI_TOUCH_IDLE;
    Touch->PrimaryFlags = 0;
    Touch->PrimaryHeld = FALSE;
    Touch->GestureMode = FALSE;
    Touch->InInertia = FALSE;
    Touch->MultiHoldSent = FALSE;
    Touch->TranslationLatched = FALSE;
    Touch->MultiMode = FALSE;
    Touch->MultiTapArmed = FALSE;
    Touch->LatestCount = 0;
    Touch->CrossPhase = NI_CROSS_NONE;
    ZeroMemory(Touch->Vector, sizeof(Touch->Vector));
    Touch->Promoted = FALSE;
    Touch->LiftCaptured = FALSE;
    Touch->PredictRestart = FALSE;
    NiThumbReset(&Touch->Thumb);
    ZeroMemory(&Touch->QuickFlick, sizeof(Touch->QuickFlick));
    NiQuickFlickReset(&Touch->QuickFlick);
    Touch->SmoothArmed = FALSE;
    ZeroMemory(Touch->Smooth, sizeof(Touch->Smooth));
    ZeroMemory(&Touch->Predictor, sizeof(Touch->Predictor));
    NiDelayReset(Touch, &Engine->Params);
    Touch->CurrentTime = 0;
    Touch->PreviousTime = 0;
    Touch->LiftTime = 0;
    if (Touch->CrossThreshold[0] == 0.0f)
    {
        Touch->CrossThreshold[CROSS_SLIDE_THRESHOLD_SELECT_START] = 605.0f;
        Touch->CrossThreshold[CROSS_SLIDE_THRESHOLD_SPEED_BUMP_START] = 605.0f;
        Touch->CrossThreshold[CROSS_SLIDE_THRESHOLD_SPEED_BUMP_END] = 3965.0f;
        Touch->CrossThreshold[CROSS_SLIDE_THRESHOLD_REARRANGE_START] = 3965.0f;
    }
}

/* Cross slide. Positions are worked in a frame whose y axis runs along the slide direction. */

static
VOID
NiCrossToSpace(
    _In_ PNI_TOUCH Touch,
    _In_ BOOLEAN Horizontal,
    _In_ LONG X,
    _In_ LONG Y,
    _Out_ LONG *Across,
    _Out_ LONG *Along)
{
    LONG DeltaX = X - (LONG)Touch->CrossOriginX;
    LONG DeltaY = Y - (LONG)Touch->CrossOriginY;

    *Across = Horizontal ? DeltaY : DeltaX;
    *Along = Horizontal ? DeltaX : DeltaY;
    if (Touch->CrossNegative)
        *Along = -*Along;
}

static
VOID
NiCrossFromSpace(
    _In_ PNI_TOUCH Touch,
    _In_ BOOLEAN Horizontal,
    _In_ LONG Across,
    _In_ LONG Along,
    _Out_ LONG *X,
    _Out_ LONG *Y)
{
    if (Touch->CrossNegative)
        Along = -Along;
    *X = (Horizontal ? Along : Across) + (LONG)Touch->CrossOriginX;
    *Y = (Horizontal ? Across : Along) + (LONG)Touch->CrossOriginY;
}

static
VOID
NiCrossInit(
    _Inout_ PNI_TOUCH Touch,
    _In_ ULONG Flags,
    _In_ BOOLEAN ResetJump)
{
    Touch->CrossPhase = NI_CROSS_START;
    if (Flags & INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_SELECT)
        Touch->CrossDeadZone = Touch->CrossThreshold[CROSS_SLIDE_THRESHOLD_SELECT_START];
    else if (Flags & INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_SPEED_BUMP)
        Touch->CrossDeadZone = Touch->CrossThreshold[CROSS_SLIDE_THRESHOLD_SPEED_BUMP_START];
    else if (Flags & INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_REARRANGE)
        Touch->CrossDeadZone = Touch->CrossThreshold[CROSS_SLIDE_THRESHOLD_REARRANGE_START];
    else
        Touch->CrossDeadZone = FLT_MAX;

    Touch->CrossOriginX = (FLOAT)Touch->CrossStartX;
    Touch->CrossOriginY = (FLOAT)Touch->CrossStartY;
    Touch->CrossNegative = FALSE;
    Touch->CrossEscaped = FALSE;
    Touch->CrossLatch = 0.0f;
    if (ResetJump)
        Touch->CrossJumpX = 0.0f;
}

/** @brief Moves to another cross slide phase when the point has reached it. */
static
BOOLEAN
NiCrossTransition(
    _Inout_ PNI_TOUCH Touch,
    _In_ ULONG Flags,
    _In_ ULONG Target,
    _In_ LONG Across,
    _In_ LONG Along,
    _Out_ ULONG *Result)
{
    const BOOLEAN Select = (Flags & INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_SELECT) != 0;
    const BOOLEAN Bump = (Flags & INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_SPEED_BUMP) != 0;
    const BOOLEAN Rearrange = (Flags & INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_REARRANGE) != 0;
    const FLOAT Low = Touch->CrossThreshold[Select ? CROSS_SLIDE_THRESHOLD_SELECT_START : CROSS_SLIDE_THRESHOLD_SPEED_BUMP_START];
    const FLOAT High = Touch->CrossThreshold[Rearrange ? CROSS_SLIDE_THRESHOLD_REARRANGE_START : CROSS_SLIDE_THRESHOLD_SPEED_BUMP_END];
    const FLOAT Width = High - Low;
    const BOOLEAN Inside = (FLOAT)Across > -Width && (FLOAT)Across < Width && Along >= 0 && (FLOAT)Along < Width;

    *Result = 0;
    switch (Target)
    {
        case NI_CROSS_START:
            if (Along >= 0)
                return FALSE;
            Touch->CrossPhase = NI_CROSS_START;
            return TRUE;

        case NI_CROSS_MIDDLE:
            if (!Select && !Bump)
                return FALSE;
            if (!Inside && (Rearrange || Along < 0))
                return FALSE;
            *Result = (Bump ? CROSS_SLIDE_FLAGS_SPEED_BUMP : 0) | (Select ? CROSS_SLIDE_FLAGS_SELECT : 0);
            Touch->CrossPhase = NI_CROSS_MIDDLE;
            return TRUE;

        case NI_CROSS_REARRANGE:
            if (!Rearrange || Along < 0)
                return FALSE;
            if ((Select || Bump) && Inside)
                return FALSE;
            *Result = CROSS_SLIDE_FLAGS_REARRANGE;
            Touch->CrossPhase = NI_CROSS_REARRANGE;
            return TRUE;
    }
    return FALSE;
}

/** @brief The reported position for a point in slide space, damped in the speed bump. */
static
VOID
NiCrossReported(
    _Inout_ PNI_TOUCH Touch,
    _In_ ULONG Flags,
    _In_ LONG Across,
    _In_ LONG Along,
    _Out_ LONG *OutAcross,
    _Out_ LONG *OutAlong)
{
    const BOOLEAN Bump = (Flags & INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_SPEED_BUMP) != 0;
    const BOOLEAN Rearrange = (Flags & INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_REARRANGE) != 0;
    FLOAT Band;
    FLOAT Top;
    LONG Side;

    switch (Touch->CrossPhase)
    {
        case NI_CROSS_START:
            *OutAcross = (LONG)Touch->CrossSide;
            *OutAlong = Along;
            return;

        case NI_CROSS_REARRANGE:
            *OutAcross = Across;
            *OutAlong = Along;
            return;

        case NI_CROSS_MIDDLE:
            break;

        default:
            *OutAcross = Across;
            *OutAlong = Along;
            return;
    }

    /* Sideways motion stays pinned until it leaves a band a tenth of the rearrange distance wide */
    Band = (Touch->CrossThreshold[CROSS_SLIDE_THRESHOLD_REARRANGE_START] - Touch->CrossDeadZone) * 0.1f;
    Side = 0;
    if (Rearrange && (Touch->CrossEscaped || (FLOAT)Across <= -Band || (FLOAT)Across >= Band))
    {
        Touch->CrossEscaped = TRUE;
        if (Touch->CrossLatch == 0.0f)
            Touch->CrossLatch = (Across > 0) ? -Band : Band;
        Side = Across + (LONG)Touch->CrossLatch;
    }

    *OutAlong = Along;
    if (Bump)
    {
        Side = (LONG)((FLOAT)Side * NI_CROSS_DAMPING);
        *OutAlong = (LONG)((FLOAT)Along * NI_CROSS_DAMPING);
    }
    *OutAcross = Side + (LONG)Touch->CrossSide;

    if (Bump && !Rearrange)
    {
        Top = Touch->CrossThreshold[CROSS_SLIDE_THRESHOLD_SPEED_BUMP_END] - Touch->CrossDeadZone;
        if ((FLOAT)Along > Top)
            *OutAlong = (LONG)(Top * NI_CROSS_DAMPING);
    }
}

static
VOID
NiCrossEmit(
    _Inout_ PNI_TOUCH Touch,
    _In_ ULONG Flags,
    _In_ LONG Across,
    _In_ LONG Along,
    _In_ ULONG OutputFlags,
    _In_ ULONG SlideFlags)
{
    const BOOLEAN Horizontal = (Flags & INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_HORIZONTAL) != 0;
    LONG X;
    LONG Y;

    NiCrossReported(Touch, Flags, Across, Along, &Across, &Along);
    NiCrossFromSpace(Touch, Horizontal, Across, Along, &X, &Y);

    /* Take back the distance the finger covered before the slide was recognized */
    if (Touch->CrossPhase == NI_CROSS_START || Touch->CrossPhase == NI_CROSS_MIDDLE)
    {
        if (Horizontal)
            X -= (LONG)Touch->CrossJumpX;
        else
            Y -= (LONG)Touch->CrossJumpX;
    }

    if (SlideFlags & CROSS_SLIDE_FLAGS_SELECT)
        OutputFlags |= NI_OF_CS_SELECT;
    if (SlideFlags & CROSS_SLIDE_FLAGS_SPEED_BUMP)
        OutputFlags |= NI_OF_CS_SPEED_BUMP;
    if (SlideFlags & CROSS_SLIDE_FLAGS_REARRANGE)
        OutputFlags |= NI_OF_CS_REARRANGE;
    NiConverterEmit(&Touch->Converter, NI_OUT_CROSS_SLIDE, OutputFlags, X, Y);
}

/** @brief TRUE when a primary move that left the drag radius runs within 30 degrees of the slide axis. */
static
BOOLEAN
NiCrossDetect(
    _In_ PNI_TOUCH Touch,
    _In_ ULONG Flags,
    _In_ LONG X,
    _In_ LONG Y)
{
    FLOAT DeltaX = fabsf((FLOAT)(X - Touch->CrossStartX));
    FLOAT DeltaY = fabsf((FLOAT)(Y - Touch->CrossStartY));
    FLOAT Across = (Flags & INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_HORIZONTAL) ? DeltaY : DeltaX;
    FLOAT Along = (Flags & INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_HORIZONTAL) ? DeltaX : DeltaY;

    return Across * 0.8660254f < Along * 0.5f;
}

static
VOID
NiCrossStart(
    _Inout_ PNI_TOUCH Touch,
    _In_ ULONG Flags,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ LONG Radius)
{
    const BOOLEAN Horizontal = (Flags & INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_HORIZONTAL) != 0;
    LONG DeltaX = X - Touch->CrossStartX;
    LONG DeltaY = Y - Touch->CrossStartY;
    double Distance = sqrt((double)DeltaX * DeltaX + (double)DeltaY * DeltaY);
    double Along = Horizontal ? DeltaX : DeltaY;
    double Threshold = (double)Radius;

    NiCrossInit(Touch, Flags, TRUE);
    Touch->CrossSide = 0.0f;
    if (!(Flags & INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_EXACT))
        Touch->CrossJumpX = (FLOAT)((Distance >= Threshold) ? Along * Threshold / Distance : Along);

    if (Horizontal)
        Y = Touch->CrossStartY;
    else
        X = Touch->CrossStartX;
    if (Horizontal)
        X -= (LONG)Touch->CrossJumpX;
    else
        Y -= (LONG)Touch->CrossJumpX;

    NiConverterBegin(&Touch->Converter, X, Y);
    NiConverterEmit(&Touch->Converter, NI_OUT_CROSS_SLIDE, NI_OF_BEGIN, X, Y);
}

static
VOID
NiCrossUpdate(
    _Inout_ PNI_TOUCH Touch,
    _In_ ULONG Flags,
    _In_ LONG X,
    _In_ LONG Y)
{
    const BOOLEAN Horizontal = (Flags & INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_HORIZONTAL) != 0;
    ULONG Result = 0;
    BOOLEAN Restart = FALSE;
    LONG Across;
    LONG Along;
    LONG StartAcross;
    LONG StartAlong;
    LONG OriginX;
    LONG OriginY;

    NiCrossToSpace(Touch, Horizontal, X, Y, &Across, &Along);
    switch (Touch->CrossPhase)
    {
        case NI_CROSS_START:
            if (Touch->CrossDeadZone > fabsf((FLOAT)Along))
                break;

            /* Past the dead zone the frame moves to its edge and faces the way the finger went */
            NiCrossFromSpace(Touch, Horizontal, 0, (Along < 0) ? -(LONG)Touch->CrossDeadZone : (LONG)Touch->CrossDeadZone, &OriginX, &OriginY);
            Touch->CrossOriginX = (FLOAT)OriginX;
            Touch->CrossOriginY = (FLOAT)OriginY;
            Touch->CrossNegative = (Along < 0);
            NiCrossToSpace(Touch, Horizontal, X, Y, &Across, &Along);
            NiCrossToSpace(Touch, Horizontal, Touch->CrossStartX, Touch->CrossStartY, &StartAcross, &StartAlong);
            Touch->CrossSide = (FLOAT)StartAcross;
            if (!NiCrossTransition(Touch, Flags, NI_CROSS_REARRANGE, Across, Along, &Result))
                NiCrossTransition(Touch, Flags, NI_CROSS_MIDDLE, Across, Along, &Result);
            break;

        case NI_CROSS_MIDDLE:
            if (!NiCrossTransition(Touch, Flags, NI_CROSS_REARRANGE, Across, Along, &Result) &&
                !NiCrossTransition(Touch, Flags, NI_CROSS_START, Across, Along, &Result))
            {
                if (Flags & INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_SPEED_BUMP)
                    Result |= CROSS_SLIDE_FLAGS_SPEED_BUMP;
                if (Flags & INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_SELECT)
                    Result |= CROSS_SLIDE_FLAGS_SELECT;
            }
            Restart = (Touch->CrossPhase == NI_CROSS_START);
            break;

        case NI_CROSS_REARRANGE:
            Result = CROSS_SLIDE_FLAGS_REARRANGE;
            break;
    }

    NiCrossEmit(Touch, Flags, Across, Along, 0, Result);
    if (Restart)
        NiCrossInit(Touch, Flags, FALSE);
}

static
VOID
NiCrossEnd(
    _Inout_ PNI_TOUCH Touch,
    _In_ ULONG Flags,
    _In_ LONG X,
    _In_ LONG Y)
{
    ULONG Result = 0;
    LONG Across;
    LONG Along;

    NiCrossToSpace(Touch, (Flags & INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_HORIZONTAL) != 0, X, Y, &Across, &Along);
    if (Touch->CrossPhase == NI_CROSS_MIDDLE)
    {
        if (Flags & INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_SELECT)
            Result |= CROSS_SLIDE_FLAGS_SELECT;
        if (Flags & INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_SPEED_BUMP)
            Result |= CROSS_SLIDE_FLAGS_SPEED_BUMP;
    }
    else if (Touch->CrossPhase == NI_CROSS_REARRANGE)
        Result = CROSS_SLIDE_FLAGS_REARRANGE;

    NiCrossEmit(Touch, Flags, Across, Along, NI_OF_END, Result);
    NiConverterEnd(&Touch->Converter, X, Y);
    Touch->CrossPhase = NI_CROSS_NONE;
}

static
BOOLEAN
NiTouchCountIn(
    _In_ ULONG Count,
    _In_ LONG Minimum,
    _In_ LONG Maximum)
{
    return Count >= (ULONG)Minimum && Count <= (ULONG)Maximum;
}

/** @brief TRUE while every contact is still inside the drag radius of where it went down. */
static
BOOLEAN
NiTouchStationary(
    _In_ PNI_ENGINE Engine,
    _In_ PNI_TOUCH Touch)
{
    LONG Radius = NiScaleLength(Engine, Touch->Params->DragRadius);
    ULONG Index;

    for (Index = 0; Index < Touch->ContactCount; Index++)
    {
        const NI_TOUCH_CONTACT *Contact = &Touch->Contacts[Index];

        if (NiDistance(Contact->X, Contact->Y, Contact->DownX, Contact->DownY) + 0.5 >= Radius)
            return FALSE;
    }
    return TRUE;
}

/** @brief Translation only manipulation with a contact count range that is not the default. */
static
BOOLEAN
NiTouchTranslationLimited(
    _In_ PNI_KIND_CONFIG Config,
    _In_ PNI_TOUCH Touch)
{
    const ULONG Translation = INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_X |
                              INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_Y;
    const ULONG Other = INTERACTION_CONFIGURATION_FLAG_MANIPULATION_ROTATION |
                        INTERACTION_CONFIGURATION_FLAG_MANIPULATION_SCALING;

    if ((Config->Manipulation & Other) || !(Config->Manipulation & Translation))
        return FALSE;
    return Touch->Params->TranslationMin != 1 || Touch->Params->TranslationMax != NI_UNLIMITED;
}

static
BOOLEAN
NiTouchManipAllowed(
    _In_ PNI_ENGINE Engine,
    _Inout_ PNI_TOUCH Touch)
{
    PNI_KIND_CONFIG Config = NiTouchConfig(Engine, Touch);
    BOOLEAN Limited;

    if (!Touch->GestureMode && Touch->PrimaryState != NI_TOUCH_MOVING)
        return FALSE;
    if (Touch->CrossPhase != NI_CROSS_NONE)
        return FALSE;
    if (Touch->GestureMode && !Touch->Promoted && !Touch->Touchpad)
        return FALSE;

    Limited = NiTouchTranslationLimited(Config, Touch);
    if (!Limited && !Touch->Touchpad && !Config->HoldMultiple && !Config->TapMultiple)
        return TRUE;
    if (Touch->TranslationLatched)
        return TRUE;

    /* A delayed start waits for the contacts to leave the stationary radius */
    if (NiTouchStationary(Engine, Touch))
        return FALSE;
    if (Limited && !NiTouchCountIn(Touch->ContactCount, Touch->Params->TranslationMin, Touch->Params->TranslationMax))
        return FALSE;
    Touch->TranslationLatched = TRUE;
    return TRUE;
}

/** @brief Multiple finger point: halfway between the start points of the two gesture vectors. */
static
VOID
NiTouchUpdateMultiPoint(
    _Inout_ PNI_TOUCH Touch)
{
    const NI_TOUCH_VECTOR *First = &Touch->Vector[0];
    const NI_TOUCH_VECTOR *Second = &Touch->Vector[1];

    if (!First->Valid || !Second->Valid)
        return;
    Touch->MultiX = First->StartX + (Second->StartX - First->StartX) / 2;
    Touch->MultiY = First->StartY + (Second->StartY - First->StartY) / 2;
}

/** @brief Advances the touch clock that quick flick measures against. */
static
VOID
NiTouchClock(
    _Inout_ PNI_TOUCH Touch,
    _In_ ULONG Time)
{
    Touch->PreviousTime = Touch->CurrentTime;
    Touch->CurrentTime = Time;
}

/** @brief Multiple finger hold: starts once the fingers rest long enough, cancels once they move. */
static
VOID
NiTouchCheckMultiHold(
    _Inout_ PNI_ENGINE Engine,
    _Inout_ PNI_TOUCH Touch,
    _In_ ULONG Time)
{
    PNI_KIND_CONFIG Config = NiTouchConfig(Engine, Touch);
    BOOLEAN Stationary = NiTouchStationary(Engine, Touch);

    if (Touch->MultiHoldSent && !Stationary)
    {
        Touch->MultiHoldSent = FALSE;
        NiConverterProcess(&Touch->Converter, NI_EV_HOLD_CANCEL, Touch->MultiX, Touch->MultiY);
        return;
    }

    if (!Touch->MultiMode || !Config->HoldMultiple || Touch->MultiHoldSent || !Stationary)
        return;
    if (Touch->ContactCount < 2 ||
        !NiTouchCountIn(Touch->ContactCount, Touch->Params->HoldMin, Touch->Params->HoldMax))
    {
        return;
    }
    if ((LONG)(Time - Touch->MultiHoldStart) <= Touch->Params->HoldDelay)
        return;

    Touch->MultiHoldSent = TRUE;
    NiConverterProcess(&Touch->Converter, NI_EV_HOLD_ENTER, Touch->MultiX, Touch->MultiY);
}

/** @brief TRUE while a touch screen runs the manipulation that position prediction feeds. */
static
BOOLEAN
NiTouchPredicts(
    _In_ PNI_TOUCH Touch)
{
    if (Touch->Touchpad || Touch->CrossPhase != NI_CROSS_NONE)
        return FALSE;
    if (Touch->GestureMode)
        return Touch->Promoted;
    return Touch->PrimaryState == NI_TOUCH_MOVING && !(Touch->PrimaryFlags & NI_TF_DOUBLE);
}

/**
 * @brief Promotes a resting two finger gesture once either finger travels far enough.
 *        The finger that moved becomes the primary vector.
 */
static
BOOLEAN
NiTouchPromote(
    _In_ PNI_ENGINE Engine,
    _Inout_ PNI_TOUCH Touch,
    _In_ const NI_INPUT *Input)
{
    NI_TOUCH_VECTOR *Mover = &Touch->Vector[0];
    NI_TOUCH_VECTOR Swap;
    LONG Travel;

    if (Mover->Id != Input->PointerId && Touch->Vector[1].Valid && Touch->Vector[1].Id == Input->PointerId)
        Mover = &Touch->Vector[1];

    Travel = (LONG)(NiDistance(Input->X, Input->Y, Mover->StartX, Mover->StartY) + 0.5);
    if (Travel < NiScaleLength(Engine, Touch->Touchpad ? NI_PROMOTE_TOUCHPAD : NI_PROMOTE_TOUCH))
        return FALSE;

    if (Mover != &Touch->Vector[0])
    {
        Swap = Touch->Vector[0];
        Touch->Vector[0] = Touch->Vector[1];
        Touch->Vector[1] = Swap;
    }
    Touch->Vector[0].Resting = FALSE;
    Touch->Promoted = TRUE;
    Touch->MultiTapArmed = FALSE;
    return TRUE;
}

VOID
NiTouchDown(
    _Inout_ PNI_ENGINE Engine,
    _Inout_ PNI_TOUCH Touch,
    _In_ const NI_INPUT *Input)
{
    PNI_KIND_CONFIG Config = NiTouchConfig(Engine, Touch);
    NI_TOUCH_CONTACT *Contact;
    NI_TAP_LIMITS TapLimits;
    FLOAT Threshold;

    NI_MANIP_RESULT Shaped;
    BOOLEAN Shapes = NiTouchShapes(Config, Touch);

    if (NiTouchFind(Touch, Input->PointerId) >= 0 || Touch->ContactCount >= NI_MANIP_MAX_CONTACTS)
        return;

    NiTouchClock(Touch, Input->Time);

    if (!Touch->ContactCount)
    {
        if (Touch->InInertia)
        {
            NiStopInertia(Engine, &Touch->Inertia);
            Touch->InInertia = FALSE;
        }

        Threshold = (FLOAT)Touch->Params->DragRadius;
        NiManipReset(&Touch->Manip, Threshold, Threshold * 2.0f);
        NiManipSetPivot(&Touch->Manip, Engine->PivotX, Engine->PivotY, Engine->PivotRadius);
        Touch->PeakCount = 0;
        Touch->GestureMode = FALSE;
        Touch->MultiMode = FALSE;
        Touch->MultiTapArmed = FALSE;
        Touch->MultiHoldSent = FALSE;
        Touch->TranslationLatched = FALSE;
        Touch->FirstDownTime = Input->Time;
        Touch->PrimaryId = Input->PointerId;
        Touch->PrimaryHeld = FALSE;
        Touch->PointX = Input->X;
        Touch->PointY = Input->Y;
        Touch->CrossPhase = NI_CROSS_NONE;
        Touch->CrossStartX = Input->X;
        Touch->CrossStartY = Input->Y;
        NiTouchStartVector(&Touch->Vector[0], Input->PointerId, Input->X, Input->Y);
        Touch->Vector[1].Valid = FALSE;
        Touch->Promoted = FALSE;
        Touch->LiftCaptured = FALSE;
        if (!Touch->Touchpad)
            NiPredictInit(Touch, Input->X, Input->Y);
        Touch->SmoothArmed = FALSE;
        ZeroMemory(&Touch->Predictor, sizeof(Touch->Predictor));
        NiQuickFlickReset(&Touch->QuickFlick);
        NiDelayReset(Touch, &Engine->Params);
        NiThumbReset(&Touch->Thumb);
        if (!Shapes || (!NiTouchAllowsX(Config) && !NiTouchAllowsY(Config)))
            Touch->Thumb.Enabled = FALSE;
        else
            NiThumbSetAxis(&Touch->Thumb, NiTouchAllowsX(Config), NiTouchAllowsY(Config));
        Touch->PrimaryFlags = 0;
        if (!Config->SecondaryTap)
            Touch->PrimaryFlags |= NI_TF_HOLD_END;
        if (!Config->Hold && !Config->SecondaryTap)
            Touch->PrimaryFlags |= NI_TF_NO_HOLD;
        if (!Config->Manipulation)
            Touch->PrimaryFlags |= NI_TF_NO_MANIP;

        Touch->PrimaryState = NI_TOUCH_PRESSED;
        TapLimits = Engine->Params.TouchTaps;
        TapLimits.MaxBox = NiScaleLength(Engine, TapLimits.MaxBox);
        TapLimits.MaxDistance = NiScaleLength(Engine, TapLimits.MaxDistance);
        if (!Touch->Touchpad &&
            Config->DoubleTap &&
            NiTapsIsDouble(&Touch->Taps, &TapLimits, Input->X, Input->Y, Input->Time))
        {
            Touch->PrimaryFlags |= NI_TF_DOUBLE;
            Touch->PrimaryState = NI_TOUCH_MOVING;
            NiConverterProcess(&Touch->Converter, NI_EV_DOUBLE_TAP, Input->X, Input->Y);
        }
        NiTapsDown(&Touch->Taps, Input->X, Input->Y, Input->Time);
    }
    else if (!Touch->GestureMode && Touch->CrossPhase == NI_CROSS_NONE)
    {
        /* A second finger turns the interaction into a gesture: single finger tap and hold stop. */
        Touch->GestureMode = TRUE;

        /* A finger that already pans keeps going; a resting one waits for promotion */
        Touch->Promoted = (Touch->PrimaryState == NI_TOUCH_MOVING && !(Touch->PrimaryFlags & NI_TF_DOUBLE));
        if (Touch->Converter.Current == NI_OUT_HOLD)
            NiConverterFinishCurrent(&Touch->Converter, Touch->PointX, Touch->PointY, TRUE);
        Touch->PrimaryState = NI_TOUCH_IDLE;
        Touch->Taps.Tracking = FALSE;
        Touch->Taps.LastWasTap = FALSE;
    }

    Contact = &Touch->Contacts[Touch->ContactCount];
    Touch->ContactCount++;
    Touch->PeakCount = max(Touch->PeakCount, Touch->ContactCount);
    Contact->Id = Input->PointerId;
    Contact->DownX = Contact->X = Input->X;
    Contact->DownY = Contact->Y = Input->Y;
    Contact->DownTime = Input->Time;
    Touch->LatestCount = Touch->ContactCount;

    /* The second finger down becomes the secondary gesture vector */
    if (Touch->ContactCount == 2 && Touch->Vector[0].Valid && !Touch->Vector[1].Valid)
        NiTouchStartVector(&Touch->Vector[1], Input->PointerId, Input->X, Input->Y);

    /* A third finger promotes a resting gesture */
    if (Touch->ContactCount >= 3 && Touch->GestureMode)
        Touch->Promoted = TRUE;

    /* Two fingers enter multiple finger mode on a touch screen, a touchpad needs three */
    if (Touch->ContactCount >= 3 || (Touch->ContactCount == 2 && !Touch->Touchpad))
        Touch->MultiMode = TRUE;

    if (Touch->ContactCount > 1)
    {
        NiTouchUpdateMultiPoint(Touch);
        if (Touch->MultiMode && Config->HoldMultiple && !Touch->MultiHoldSent)
            Touch->MultiHoldStart = Input->Time;
        Touch->MultiTapArmed = Touch->MultiMode &&
                               Config->TapMultiple &&
                               NiTouchCountIn(Touch->ContactCount, Touch->Params->TapMin, Touch->Params->TapMax) &&
                               NiTouchStationary(Engine, Touch);
    }

    if (Shapes)
        NiThumbUpdate(&Touch->Thumb, Input, Touch->ContactCount, Touch->Manip.Started);

    if (Config->ManipulationProcessing &&
        NiManipContactDown(&Touch->Manip, Input->PointerId, Input->X, Input->Y, Input->Time, NiTouchManipAllowed(Engine, Touch)))
    {
        Shaped = Touch->Manip.Result;
        if (Shapes)
        {
            NiTouchSmooth(Touch, Config, &Shaped, Input->Time, NiScaleFactor(Engine));
            NiQuickFlickUpdate(Touch, Input);
        }
        if (!Touch->Touchpad)
            NiPredictorInput(&Touch->Predictor, Input->Time, &Shaped.Velocity);
    }
}

static
VOID
NiTouchCheckHold(
    _Inout_ PNI_ENGINE Engine,
    _Inout_ PNI_TOUCH Touch,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ ULONG Time)
{
    LONG Index = NiTouchFind(Touch, Touch->PrimaryId);
    NI_TOUCH_CONTACT *Contact;

    if (Index < 0 || Touch->GestureMode || Touch->PrimaryState != NI_TOUCH_PRESSED)
        return;
    if ((Touch->PrimaryFlags & NI_TF_NO_HOLD) || Touch->PrimaryHeld || Touch->Touchpad)
        return;

    Contact = &Touch->Contacts[Index];
    if (NiDistance(X, Y, Contact->DownX, Contact->DownY) < NiScaleLength(Engine, Touch->Params->HoldRadius) &&
        (LONG)(Time - Contact->DownTime) >= Touch->Params->HoldDelay)
    {
        Touch->PrimaryHeld = TRUE;
        NiConverterProcess(&Touch->Converter, NI_EV_HOLD_ENTER, Contact->DownX, Contact->DownY);
    }
}

VOID
NiTouchMove(
    _Inout_ PNI_ENGINE Engine,
    _Inout_ PNI_TOUCH Touch,
    _In_ const NI_INPUT *Input)
{
    PNI_KIND_CONFIG Config = NiTouchConfig(Engine, Touch);
    LONG Index = NiTouchFind(Touch, Input->PointerId);
    NI_TOUCH_CONTACT *Contact;
    ULONG Event = NI_EV_NONE;
    double Distance;
    LONG Limit;
    NI_MANIP_RESULT Shaped;
    NI_INPUT Sample;
    BOOLEAN Shapes = NiTouchShapes(Config, Touch);

    if (Index < 0)
        return;

    NiTouchClock(Touch, Input->Time);
    Contact = &Touch->Contacts[Index];
    Contact->X = Input->X;
    Contact->Y = Input->Y;

    /* Resting points build the vector pivots until a finger travels far enough to promote the gesture */
    if (!Touch->GestureMode || Touch->Promoted || Touch->ContactCount != 2 || !NiTouchPromote(Engine, Touch, Input))
        NiTouchVectorMove(Touch, Input->PointerId, Input->X, Input->Y);

    if (!Touch->GestureMode && Input->PointerId == Touch->PrimaryId)
    {
        Touch->PointX = Input->X;
        Touch->PointY = Input->Y;
        NiTapsMove(&Touch->Taps, Input->X, Input->Y);

        if (Touch->CrossPhase != NI_CROSS_NONE)
            NiCrossUpdate(Touch, Config->CrossSlide, Input->X, Input->Y);
        else if (Touch->PrimaryState == NI_TOUCH_PRESSED)
        {
            Distance = NiDistance(Input->X, Input->Y, Contact->DownX, Contact->DownY);
            Limit = (Touch->PrimaryFlags & NI_TF_NO_HOLD) ? Touch->Params->DragRadius : Touch->Params->HoldRadius;
            Limit = NiScaleLength(Engine, Limit);
            if (Distance >= Limit)
            {
                if (Touch->PrimaryHeld)
                    Event = (Touch->PrimaryFlags & NI_TF_NO_MANIP) ? NI_EV_HOLD_CANCEL : NI_EV_RIGHT_DRAG;
                else
                    Event = (Touch->PrimaryFlags & NI_TF_DOUBLE) ? NI_EV_SILENT_DRAG : NI_EV_DRAG;
                if (Config->CrossSlide &&
                    !Touch->PrimaryHeld &&
                    !Touch->Touchpad &&
                    Touch->ContactCount == 1 &&
                    NiCrossDetect(Touch, Config->CrossSlide, Input->X, Input->Y))
                {
                    NiCrossStart(Touch, Config->CrossSlide, Input->X, Input->Y, NiScaleLength(Engine, Touch->Params->DragRadius));
                    Event = NI_EV_NONE;
                }
                Touch->PrimaryState = NI_TOUCH_MOVING;
                Touch->PrimaryHeld = FALSE;
                Touch->Vector[0].Resting = FALSE;
            }
            else
            {
                NiTouchCheckHold(Engine, Touch, Input->X, Input->Y, Input->Time);
            }
        }
    }

    if (Event != NI_EV_NONE && Event != NI_EV_SILENT_DRAG)
        NiConverterProcess(&Touch->Converter, Event, Input->X, Input->Y);

    if (Touch->ContactCount > 1)
    {
        if (Touch->MultiTapArmed &&
            ((ULONG)Touch->ContactCount > (ULONG)Touch->Params->TapMax ||
             !NiTouchStationary(Engine, Touch) ||
             Touch->Manip.Started ||
             Touch->MultiHoldSent))
        {
            Touch->MultiTapArmed = FALSE;
        }
        NiTouchCheckMultiHold(Engine, Touch, Input->Time);
    }

    /* A single panning finger feeds the manipulation from where it is predicted to be */
    Sample = *Input;
    if (NiTouchPredicts(Touch))
    {
        if (Touch->PredictRestart)
            NiPredictInit(Touch, Input->X, Input->Y);
        if (!(Input->Flags & NI_IN_CTRL_SHIFT) && Touch->ContactCount == 1)
            NiPredictPoint(Touch, &Engine->Params, &Sample.X, &Sample.Y);
    }

    if (Shapes)
        NiThumbUpdate(&Touch->Thumb, &Sample, Touch->ContactCount, Touch->Manip.Started);

    if (Config->ManipulationProcessing &&
        NiManipContactMove(&Touch->Manip, Input->PointerId, Sample.X, Sample.Y, Input->Time, NiTouchManipAllowed(Engine, Touch)))
    {
        Shaped = Touch->Manip.Result;
        if (Shapes)
        {
            NiTouchSmooth(Touch, Config, &Shaped, Input->Time, NiScaleFactor(Engine));
            NiQuickFlickUpdate(Touch, Input);
        }
        if (!Touch->Touchpad && Touch->Manip.Started)
            NiPredictorInput(&Touch->Predictor, Input->Time, &Shaped.Velocity);
        if (Shapes)
            NiThumbTrackPeak(&Touch->Thumb, &Shaped);

        if (Config->Manipulation && NiDelayAllows(Engine, Touch, &Shaped, Input->Time))
            NiEmitManipulation(Engine, &Shaped, FALSE);
    }
}

VOID
NiTouchUp(
    _Inout_ PNI_ENGINE Engine,
    _Inout_ PNI_TOUCH Touch,
    _In_ const NI_INPUT *Input)
{
    PNI_KIND_CONFIG Config = NiTouchConfig(Engine, Touch);
    LONG Index = NiTouchFind(Touch, Input->PointerId);
    ULONG Event = NI_EV_NONE;
    BOOLEAN Tap = FALSE;
    LONG X = Input->X;
    LONG Y = Input->Y;
    LONG TapX;
    LONG TapY;
    const NI_TOUCH_VECTOR *Lifted;
    NI_MANIP_RESULT Shaped;
    BOOLEAN Shapes = NiTouchShapes(Config, Touch);

    if (Index < 0)
        return;

    NiTouchClock(Touch, Input->Time);

    /* A lift while two fingers still decide on a gesture marks the quick flick window */
    if (Touch->ContactCount == 2 && !Touch->Manip.Started && NiTouchStationary(Engine, Touch))
        Touch->LiftTime = Input->Time;

    if (!Touch->GestureMode && Input->PointerId == Touch->PrimaryId)
    {
        switch (Touch->PrimaryState)
        {
            case NI_TOUCH_IDLE:
                Event = NI_EV_HOLD_CANCEL;
                break;

            case NI_TOUCH_PRESSED:
                if (Touch->PrimaryHeld)
                {
                    Event = (Touch->PrimaryFlags & NI_TF_HOLD_END) ? NI_EV_HOLD_LEAVE : NI_EV_SECONDARY_TAP;
                }
                else
                {
                    Event = NI_EV_TAP;
                    Tap = TRUE;
                }
                X = Touch->Contacts[Index].DownX;
                Y = Touch->Contacts[Index].DownY;
                break;

            case NI_TOUCH_MOVING:
                if (Touch->CrossPhase != NI_CROSS_NONE)
                    NiCrossEnd(Touch, Config->CrossSlide, Input->X, Input->Y);
                else if (!(Touch->PrimaryFlags & NI_TF_DOUBLE))
                    Event = NI_EV_DRAG_END;
                break;
        }

        NiTapsUp(&Touch->Taps, Input->Time, Tap, (Touch->PrimaryFlags & NI_TF_DOUBLE) != 0);
        Touch->PrimaryState = NI_TOUCH_IDLE;
        Touch->PrimaryHeld = FALSE;
    }

    if (Touch->Touchpad && Event != NI_EV_HOLD_CANCEL)
        Event = NI_EV_NONE;

    if (Event != NI_EV_NONE)
        NiConverterProcess(&Touch->Converter, Event, X, Y);

    if ((ULONG)Index + 1 < Touch->ContactCount)
    {
        MoveMemory(&Touch->Contacts[Index],
                   &Touch->Contacts[Index + 1],
                   (Touch->ContactCount - Index - 1) * sizeof(Touch->Contacts[0]));
    }
    Touch->ContactCount -= 1;
    if (Touch->ContactCount == 1 && NiTouchPredicts(Touch))
        Touch->PredictRestart = TRUE;

    /* A multiple finger tap lands between the resting centers of the last two fingers */
    TapX = Touch->MultiX;
    TapY = Touch->MultiY;
    if (Touch->ContactCount == 1 && Touch->MultiTapArmed)
    {
        Lifted = (Touch->Vector[0].Id == Input->PointerId) ? &Touch->Vector[0] : &Touch->Vector[1];
        Touch->LiftedX = Lifted->Pivot.X;
        Touch->LiftedY = Lifted->Pivot.Y;
        Touch->LiftCaptured = Lifted->Valid;
    }
    else if (!Touch->ContactCount && Touch->LiftCaptured && Touch->Vector[0].Valid)
    {
        TapX = Touch->Vector[0].Pivot.X + (Touch->LiftedX - Touch->Vector[0].Pivot.X) / 2;
        TapY = Touch->Vector[0].Pivot.Y + (Touch->LiftedY - Touch->Vector[0].Pivot.Y) / 2;
    }
    NiTouchVectorsUp(Touch, Input->PointerId);

    if (Config->ManipulationProcessing &&
        NiManipContactUp(&Touch->Manip, Input->PointerId, Input->X, Input->Y, Input->Time, NiTouchManipAllowed(Engine, Touch)))
    {
        Shaped = Touch->Manip.Result;
        if (Shapes)
        {
            NiTouchSmooth(Touch, Config, &Shaped, Input->Time, NiScaleFactor(Engine));
            NiQuickFlickUpdate(Touch, Input);
            if (NiQuickFlickDetected(Touch))
                NiQuickFlickVelocity(Touch, Config, &Touch->Manip.Result, &Shaped.Velocity);
            if (!Touch->ContactCount)
                NiQuickFlickReset(&Touch->QuickFlick);
            NiThumbBoost(&Touch->Thumb, &Shaped.Velocity);
        }
        if (!Touch->Touchpad)
            NiPredictorInput(&Touch->Predictor, Input->Time, &Shaped.Velocity);

        if (Config->Manipulation && NiDelayAllows(Engine, Touch, &Shaped, Input->Time))
        {
            Touch->InInertia = NiFinishManipulation(Engine,
                                                    &Touch->Manip,
                                                    &Shaped,
                                                    &Touch->Inertia,
                                                    Config->Manipulation,
                                                    Input->Time);
        }
        if (Shaped.Phase == NI_PHASE_COMPLETED)
            NiDelayReset(Touch, &Engine->Params);
    }

    if (Touch->ContactCount > 1)
        NiTouchUpdateMultiPoint(Touch);

    if (!Touch->ContactCount)
    {
        /* The last finger up ends a multiple finger hold or completes a multiple finger tap */
        if (Touch->MultiHoldSent)
            NiConverterProcess(&Touch->Converter, NI_EV_HOLD_LEAVE, Touch->MultiX, Touch->MultiY);
        else if (Touch->MultiTapArmed && !Touch->Manip.Started && !Touch->InInertia)
            NiConverterProcess(&Touch->Converter, NI_EV_TAP, TapX, TapY);
        Touch->MultiHoldSent = FALSE;
        Touch->MultiTapArmed = FALSE;
        Touch->LiftCaptured = FALSE;
        Touch->MultiMode = FALSE;

        if (Touch->Converter.GroupOpen && Touch->Converter.Current == 0 && !Touch->InInertia)
            NiConverterEnd(&Touch->Converter, X, Y);
        Touch->GestureMode = FALSE;
        Touch->PrimaryId = (UINT32)-1;
    }
}

VOID
NiTouchTimer(
    _Inout_ PNI_ENGINE Engine,
    _Inout_ PNI_TOUCH Touch,
    _In_ ULONG Time)
{
    PNI_INERTIA Inertia = &Touch->Inertia;

    if (Touch->ContactCount)
    {
        NiTouchCheckHold(Engine, Touch, Touch->PointX, Touch->PointY, Time);
    }
    else if (Touch->InInertia)
    {
        Touch->InInertia = NiTickInertia(Engine, Inertia, Time);
        if (!Touch->Touchpad)
        {
            NiPredictorInertia(&Touch->Predictor,
                               Inertia->OffsetSet ? Time + (ULONG)Inertia->TimerOffset : Time,
                               &Inertia->Velocity,
                               NiInertiaAcceleration(&Inertia->Axis[0]),
                               NiInertiaAcceleration(&Inertia->Axis[1]));
        }
    }
}

VOID
NiTouchStop(
    _Inout_ PNI_ENGINE Engine,
    _Inout_ PNI_TOUCH Touch,
    _In_ ULONG Time)
{
    if (Touch->InInertia)
        NiStopInertia(Engine, &Touch->Inertia);
    else if (Touch->Manip.Started && NiManipStop(&Touch->Manip, Time) &&
             NiDelayAllows(Engine, Touch, &Touch->Manip.Result, Time))
    {
        NiEmitManipulation(Engine, &Touch->Manip.Result, FALSE);
    }
    NiDelayReset(Touch, &Engine->Params);

    if (Touch->CrossPhase != NI_CROSS_NONE)
        NiCrossEnd(Touch, NiTouchConfig(Engine, Touch)->CrossSlide, Touch->PointX, Touch->PointY);
    NiConverterStop(&Touch->Converter, Touch->PointX, Touch->PointY, TRUE);
    Touch->InInertia = FALSE;
    Touch->ContactCount = 0;
    Touch->GestureMode = FALSE;
    Touch->MultiMode = FALSE;
    Touch->MultiTapArmed = FALSE;
    Touch->MultiHoldSent = FALSE;
    Touch->PrimaryId = (UINT32)-1;
    Touch->PrimaryState = NI_TOUCH_IDLE;
    Touch->PrimaryHeld = FALSE;
    Touch->Taps.LastWasTap = FALSE;
}

ULONG
NiTouchTimeToIdle(
    _In_ PNI_ENGINE Engine,
    _In_ PNI_TOUCH Touch)
{
    if (!Touch->Taps.LastWasTap)
        return 0;
    return Touch->Taps.UpTime + (ULONG)Engine->Params.TouchTaps.MaxGap;
}

/**
 * @brief Stores the cross slide thresholds, which must not decrease from one to the next.
 */
HRESULT
NiTouchSetCrossSlide(
    _Inout_ PNI_TOUCH Touch,
    _In_reads_(4) const FLOAT *Thresholds)
{
    ULONG Index;

    for (Index = 0; Index < CROSS_SLIDE_THRESHOLD_COUNT; Index++)
    {
        if (_isnan(Thresholds[Index]) || Thresholds[Index] < 0.0f)
            return E_INVALIDARG;
        if (Index && Thresholds[Index] < Thresholds[Index - 1])
            return E_INVALIDARG;
    }

    CopyMemory(Touch->CrossThreshold, Thresholds, sizeof(Touch->CrossThreshold));
    return S_OK;
}
