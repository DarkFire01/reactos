/*
 * PROJECT:     ReactOS Interaction Context Engine
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Interaction context objects and the exported API
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "ninput.h"

#define NI_UNITS_HIMETRIC        0
#define NI_UNITS_SCREEN          1
#define NI_STACK_INPUTS          32
#define NI_DEVICE_CACHE          8
#define NI_UNSET                 FLT_MAX

typedef BOOL (WINAPI *PFN_GET_POINTER_DEVICE_RECTS)(HANDLE, RECT *, RECT *);
typedef BOOL (WINAPI *PFN_GET_HIMETRIC_SCALE_FACTOR)(HANDLE, POINT, UINT *, UINT *);

/* user32 exports GetHimetricScaleFactorFromPixelLocation by ordinal only. */
#define NI_HIMETRIC_SCALE_ORDINAL 2560

typedef struct _NI_DEVICE
{
    HANDLE Device;
    ULONG Kind;
    RECT DeviceRect;
    RECT DisplayRect;
    BOOLEAN Fallback;
} NI_DEVICE;

typedef struct _NI_RANGE
{
    UINT32 Id;
    ULONG Start;
    ULONG Count;
} NI_RANGE;

/** @brief View over either a POINTER_INFO or a POINTER_TYPE_INFO array. */
typedef struct _NI_PACKETS
{
    BOOLEAN Typed;
    const VOID *Base;
} NI_PACKETS;

/** @brief Speed dependent gain for touchpad panning, started fresh with every interaction. */
typedef struct _NI_TOUCHPAD_SCALE
{
    BOOLEAN Active;
    BOOLEAN Primed;
    NI_OUTPUT LastInput;
    NI_OUTPUT LastOutput;
    MANIPULATION_TRANSFORM LastCumulative;
} NI_TOUCHPAD_SCALE;

#define NI_TOUCHPAD_FAST_SPEED   200.0f
#define NI_TOUCHPAD_MAX_GAIN     5.0f
#define NI_TOUCHPAD_MIN_GAIN     1.0f
#define NI_TOUCHPAD_SPEED_SCALE  10.0f

typedef struct _NI_CONTEXT
{
    NI_ENGINE Engine;
    BOOLEAN InCallback;
    BOOLEAN InInput;
    ULONG Units;
    ULONG Feedback;
    ULONG Filter;
    ULONG Enable[6];
    INTERACTION_CONTEXT_OUTPUT_CALLBACK Callback;
    INTERACTION_CONTEXT_OUTPUT_CALLBACK2 Callback2;
    PVOID ClientData;
    UINT32 *Allowed;
    ULONG AllowedCount;
    ULONG AllowedCapacity;
    BOOLEAN BufferActive;
    UINT32 BufferFrameId;
    ULONG BufferRows;
    ULONG BufferPointers;
    NI_RANGE BufferRange[NI_MANIP_MAX_CONTACTS];
    NI_POINTER_TYPE_INFO *BufferData;
    ULONG BufferUsed;
    ULONG BufferCapacity;
    BOOLEAN DeviceValid;
    NI_DEVICE Device;
    NI_DEVICE Cache[NI_DEVICE_CACHE];
    ULONG CacheCount;
    UINT32 ContactIds[NI_MANIP_MAX_CONTACTS];
    ULONG ContactCount;
    ULONG PeakCount;
    ULONG BeginCount;
    FLOAT DesiredInertia[3];
    FLOAT PivotX;
    FLOAT PivotY;
    FLOAT PivotRadius;
    BOOLEAN PivotPending;
    FLOAT HoldRadius;
    BOOLEAN HoldPending;
    FLOAT Cross[CROSS_SLIDE_THRESHOLD_COUNT];
    BOOLEAN CrossPending;
    LONG LogPixelsX;
    LONG LogPixelsY;
    LARGE_INTEGER Frequency;
    NI_TOUCHPAD_SCALE TouchpadScale;
    UINT32 LastPointerId;
    UINT32 FeedbackId;
} NI_CONTEXT, *PNI_CONTEXT;

static PFN_GET_POINTER_DEVICE_RECTS NiGetPointerDeviceRects;
static PFN_GET_HIMETRIC_SCALE_FACTOR NiGetHimetricScaleFactor;
static HANDLE NiHeap;

static
PVOID
NiAlloc(
    _In_ SIZE_T Size)
{
    return HeapAlloc(NiHeap, HEAP_ZERO_MEMORY, Size);
}

static
VOID
NiFree(
    _In_opt_ PVOID Block)
{
    if (Block)
        HeapFree(NiHeap, 0, Block);
}

/* Time. */

static
ULONG
NiQpcToMs(
    _In_ PNI_CONTEXT Context,
    _In_ UINT64 Counter,
    _In_ ULONG Fallback)
{
    UINT64 Frequency = (UINT64)Context->Frequency.QuadPart;

    if (!Frequency)
        return Fallback;
    return (ULONG)(((Counter / Frequency) * 1000000 + (Counter % Frequency) * 1000000 / Frequency) / 1000);
}

static
ULONG
NiNow(
    _In_ PNI_CONTEXT Context)
{
    LARGE_INTEGER Counter;

    if (Context->Frequency.QuadPart && QueryPerformanceCounter(&Counter))
        return NiQpcToMs(Context, (UINT64)Counter.QuadPart, 0);
    return GetTickCount();
}

static
ULONG
NiPacketTime(
    _In_ PNI_CONTEXT Context,
    _In_ const POINTER_INFO *Info)
{
    return NiQpcToMs(Context, Info->PerformanceCount, Info->dwTime);
}

/* Packet arrays. */

static
const POINTER_INFO *
NiPacketAt(
    _In_ const NI_PACKETS *Packets,
    _In_ ULONG Index)
{
    if (Packets->Typed)
        return &((const NI_POINTER_TYPE_INFO *)Packets->Base)[Index].Info.touchInfo.pointerInfo;
    return &((const POINTER_INFO *)Packets->Base)[Index];
}

static
POINTER_INPUT_TYPE
NiPacketType(
    _In_ const POINTER_INFO *Info)
{
    return Info->pointerType & 0x7FFFFFFF;
}

static
BOOLEAN
NiConsistentFrame(
    _In_ const POINTER_INFO *First,
    _In_ const POINTER_INFO *Second)
{
    return First->frameId == Second->frameId &&
           First->sourceDevice == Second->sourceDevice &&
           NiPacketType(First) == NiPacketType(Second) &&
           First->PerformanceCount == Second->PerformanceCount &&
           First->dwTime == Second->dwTime;
}

static
LONG
NiTimeOrder(
    _In_ ULONG Later,
    _In_ ULONG Earlier)
{
    LONG Diff = (LONG)(Later - Earlier);

    if (Diff == (LONG)0x80000000)
        Diff = (LONG)Later;
    return Diff;
}

static
LONGLONG
NiCounterOrder(
    _In_ UINT64 Later,
    _In_ UINT64 Earlier)
{
    LONGLONG Diff = (LONGLONG)(Later - Earlier);

    if (Diff == (LONGLONG)0x8000000000000000ULL)
        Diff = (LONGLONG)Later;
    return Diff;
}

/** @brief Checks that two samples of one pointer are an older and a newer sample of the same stream. */
static
BOOLEAN
NiHistoryPair(
    _In_ const POINTER_INFO *Newer,
    _In_ const POINTER_INFO *Older)
{
    return NiPacketType(Newer) == NiPacketType(Older) &&
           Newer->pointerId == Older->pointerId &&
           Newer->frameId != Older->frameId &&
           Newer->sourceDevice == Older->sourceDevice &&
           NiTimeOrder(Newer->dwTime, Older->dwTime) >= 0 &&
           NiCounterOrder(Newer->PerformanceCount, Older->PerformanceCount) >= 0;
}

/* Pointer filter. */

static
BOOLEAN
NiFindAllowed(
    _In_ PNI_CONTEXT Context,
    _In_ UINT32 Id,
    _Out_ ULONG *Position)
{
    LONG Low = 0;
    LONG High = (LONG)Context->AllowedCount - 1;
    LONG Middle;

    while (Low <= High)
    {
        Middle = (Low + High) / 2;
        if (Context->Allowed[Middle] == Id)
        {
            *Position = (ULONG)Middle;
            return TRUE;
        }
        if (Context->Allowed[Middle] < Id)
            Low = Middle + 1;
        else
            High = Middle - 1;
    }

    *Position = (ULONG)Low;
    return FALSE;
}

static
BOOLEAN
NiPasses(
    _In_ PNI_CONTEXT Context,
    _In_ UINT32 Id)
{
    ULONG Position;

    if (!Context->Filter)
        return TRUE;
    return NiFindAllowed(Context, Id, &Position);
}

/* Device geometry. */

static
ULONG
NiKindFromType(
    _In_ POINTER_INPUT_TYPE Type)
{
    switch (Type)
    {
        case PT_MOUSE:
            return NI_KIND_MOUSE;
        case PT_TOUCH:
            return NI_KIND_TOUCH;
        case PT_PEN:
            return NI_KIND_PEN;
        case PT_TOUCHPAD:
            return NI_KIND_TOUCHPAD;
    }
    return NI_KIND_NONE;
}

static
VOID
NiRefreshLogPixels(
    _Inout_ PNI_CONTEXT Context)
{
    HDC Screen = GetDC(NULL);

    if (!Screen)
        return;
    Context->LogPixelsX = GetDeviceCaps(Screen, LOGPIXELSX);
    Context->LogPixelsY = GetDeviceCaps(Screen, LOGPIXELSY);
    ReleaseDC(NULL, Screen);
}

/**
 * @brief Maps a digitizer to the screen. Without device rectangles from user32 the virtual screen
 *        stands in, with HIMETRIC derived from the logical DPI.
 */
static
HRESULT
NiQueryDevice(
    _Inout_ PNI_CONTEXT Context,
    _In_ const POINTER_INFO *Info,
    _Out_ NI_DEVICE *Device)
{
    ULONG Index;
    ULONG Kind = NiKindFromType(NiPacketType(Info));
    LONG DpiX;
    LONG DpiY;

    for (Index = 0; Index < Context->CacheCount; Index++)
    {
        if (Context->Cache[Index].Device == Info->sourceDevice)
        {
            *Device = Context->Cache[Index];
            return S_OK;
        }
    }

    if (Kind == NI_KIND_NONE)
        return NI_E_DEVICE_INFO;

    ZeroMemory(Device, sizeof(*Device));
    Device->Device = Info->sourceDevice;
    Device->Kind = Kind;

    if (!NiGetPointerDeviceRects ||
        !NiGetPointerDeviceRects(Info->sourceDevice, &Device->DeviceRect, &Device->DisplayRect) ||
        Device->DeviceRect.left == Device->DeviceRect.right ||
        Device->DeviceRect.top == Device->DeviceRect.bottom ||
        Device->DisplayRect.left == Device->DisplayRect.right ||
        Device->DisplayRect.top == Device->DisplayRect.bottom)
    {
        NiRefreshLogPixels(Context);
        DpiX = max(Context->LogPixelsX, 1);
        DpiY = max(Context->LogPixelsY, 1);
        Device->Fallback = TRUE;
        Device->DisplayRect.left = GetSystemMetrics(SM_XVIRTUALSCREEN);
        Device->DisplayRect.top = GetSystemMetrics(SM_YVIRTUALSCREEN);
        Device->DisplayRect.right = Device->DisplayRect.left + max(GetSystemMetrics(SM_CXVIRTUALSCREEN), 1);
        Device->DisplayRect.bottom = Device->DisplayRect.top + max(GetSystemMetrics(SM_CYVIRTUALSCREEN), 1);
        Device->DeviceRect.left = MulDiv(Device->DisplayRect.left, NI_HIMETRIC_PER_INCH, DpiX);
        Device->DeviceRect.top = MulDiv(Device->DisplayRect.top, NI_HIMETRIC_PER_INCH, DpiY);
        Device->DeviceRect.right = MulDiv(Device->DisplayRect.right, NI_HIMETRIC_PER_INCH, DpiX);
        Device->DeviceRect.bottom = MulDiv(Device->DisplayRect.bottom, NI_HIMETRIC_PER_INCH, DpiY);
    }

    if (Context->CacheCount < NI_DEVICE_CACHE)
    {
        Context->Cache[Context->CacheCount] = *Device;
        Context->CacheCount++;
    }
    return S_OK;
}

static
BOOLEAN
NiDeviceUsable(
    _In_ const NI_DEVICE *Device)
{
    return Device->DeviceRect.left != Device->DeviceRect.right &&
           Device->DeviceRect.top != Device->DeviceRect.bottom &&
           Device->DisplayRect.left != Device->DisplayRect.right &&
           Device->DisplayRect.top != Device->DisplayRect.bottom;
}

static
FLOAT
NiDeviceWidth(
    _In_ const NI_DEVICE *Device)
{
    return (FLOAT)(Device->DeviceRect.right - Device->DeviceRect.left);
}

static
FLOAT
NiDeviceHeight(
    _In_ const NI_DEVICE *Device)
{
    return (FLOAT)(Device->DeviceRect.bottom - Device->DeviceRect.top);
}

static
FLOAT
NiDisplayWidth(
    _In_ const NI_DEVICE *Device)
{
    return (FLOAT)(Device->DisplayRect.right - Device->DisplayRect.left);
}

static
FLOAT
NiDisplayHeight(
    _In_ const NI_DEVICE *Device)
{
    return (FLOAT)(Device->DisplayRect.bottom - Device->DisplayRect.top);
}

/** @brief Converts a screen length into HIMETRIC using the mean of both axis ratios. */
static
FLOAT
NiLengthToDevice(
    _In_ const NI_DEVICE *Device,
    _In_ FLOAT Length)
{
    return (NiDeviceHeight(Device) * Length / NiDisplayHeight(Device) +
            NiDeviceWidth(Device) * Length / NiDisplayWidth(Device)) * 0.5f;
}

static
FLOAT
NiLengthToScreen(
    _In_ const NI_DEVICE *Device,
    _In_ FLOAT Length)
{
    return (NiDisplayHeight(Device) * Length / NiDeviceHeight(Device) +
            NiDisplayWidth(Device) * Length / NiDeviceWidth(Device)) * 0.5f;
}

/* Context parameters that follow the measurement units. */

static
VOID
NiApplyPivot(
    _Inout_ PNI_CONTEXT Context)
{
    PNI_ENGINE Engine = &Context->Engine;
    const NI_DEVICE *Device = &Context->Device;
    FLOAT Radius = Context->PivotRadius;

    if (Context->Units == NI_UNITS_SCREEN)
    {
        if (!NiDeviceUsable(Device))
            return;

        Engine->PivotX = (Context->PivotX - (FLOAT)Device->DisplayRect.left) * NiDeviceWidth(Device) /
                         NiDisplayWidth(Device) + (FLOAT)Device->DeviceRect.left;
        Engine->PivotY = (Context->PivotY - (FLOAT)Device->DisplayRect.top) * NiDeviceHeight(Device) /
                         NiDisplayHeight(Device) + (FLOAT)Device->DeviceRect.top;
        if (Radius > 0.0f)
        {
            Radius = NiLengthToDevice(Device, Radius);
            if (Radius < 1.0f)
                Radius = 1.0f;
        }
        else if (Radius < 0.0f)
        {
            Radius = -1.0f;
        }
        else
        {
            Radius = 0.0f;
        }
    }
    else
    {
        Engine->PivotX = Context->PivotX;
        Engine->PivotY = Context->PivotY;
    }

    Engine->PivotRadius = Radius;
    NiEngineApplyPivot(Engine);
    Context->PivotPending = FALSE;
}

static
VOID
NiApplyHoldRadius(
    _Inout_ PNI_CONTEXT Context)
{
    PNI_PARAMS Params = &Context->Engine.Params;
    FLOAT Radius = Context->HoldRadius;
    LONG Tenths;

    if (Radius == NI_UNSET)
    {
        Context->HoldPending = FALSE;
        return;
    }

    if (Context->Units == NI_UNITS_SCREEN)
    {
        if (!NiDeviceUsable(&Context->Device))
            return;
        Radius = (Radius <= 0.0f) ? 0.0f : NiLengthToDevice(&Context->Device, Radius);
        if (Radius > 0.0f && Radius < 1.0f)
            Radius = 1.0f;
    }

    Params->Touch.HoldRadius = Params->Touch.DragRadius = (LONG)Radius;
    Params->Touchpad.HoldRadius = Params->Touchpad.DragRadius = (LONG)Radius;
    Tenths = (LONG)Radius / 10;
    if (Tenths >= 5 && Tenths <= 100)
        Params->PenHoldRadiusTenths = Tenths;
    Context->HoldPending = FALSE;
}

static
VOID
NiApplyCrossSlide(
    _Inout_ PNI_CONTEXT Context)
{
    PNI_TOUCH Touch = &Context->Engine.Touch;
    const NI_DEVICE *Device = &Context->Device;
    FLOAT Thresholds[CROSS_SLIDE_THRESHOLD_COUNT];
    BOOLEAN Horizontal = (Context->Enable[INTERACTION_ID_CROSS_SLIDE - 1] & INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_HORIZONTAL) != 0;
    ULONG Index;

    if (Context->Units == NI_UNITS_SCREEN && !NiDeviceUsable(Device))
        return;

    CopyMemory(Thresholds, Touch->CrossThreshold, sizeof(Thresholds));
    for (Index = 0; Index < CROSS_SLIDE_THRESHOLD_COUNT; Index++)
    {
        FLOAT Value = Context->Cross[Index];

        if (Value == NI_UNSET)
            continue;
        if (Context->Units == NI_UNITS_SCREEN)
        {
            if (Horizontal)
                Value = NiDeviceWidth(Device) * Value / NiDisplayWidth(Device);
            else
                Value = NiDeviceHeight(Device) * Value / NiDisplayHeight(Device);
        }
        Thresholds[Index] = Value;
    }

    NiTouchSetCrossSlide(Touch, Thresholds);
    Context->CrossPending = FALSE;
}

/** @brief Lets the client's inertia requests, in its own units, replace the engine defaults. */
VOID
NiContextInertiaSetup(
    _In_ PVOID Sink,
    _In_ const MANIPULATION_VELOCITY *Velocity,
    _Inout_ NI_INERTIA_REQUEST *Request)
{
    PNI_CONTEXT Context = (PNI_CONTEXT)Sink;
    const NI_DEVICE *Device = &Context->Device;
    FLOAT Value;
    FLOAT ScreenX;
    FLOAT ScreenY;
    FLOAT Length;
    FLOAT UnitX;
    FLOAT UnitY;

    if (!NiDeviceUsable(Device))
        return;

    Value = Context->DesiredInertia[0];
    if (Value != 0.0f)
    {
        if (Context->Units == NI_UNITS_SCREEN)
        {
            ScreenX = NiDisplayWidth(Device) * Velocity->velocityX / NiDeviceWidth(Device);
            ScreenY = NiDisplayHeight(Device) * Velocity->velocityY / NiDeviceHeight(Device);
            Length = sqrtf(ScreenX * ScreenX + ScreenY * ScreenY);
            if (Length > 0.0f)
            {
                UnitX = ScreenX / Length * Value * NiDeviceWidth(Device) / NiDisplayWidth(Device);
                UnitY = ScreenY / Length * Value * NiDeviceHeight(Device) / NiDisplayHeight(Device);
                Value = sqrtf(UnitX * UnitX + UnitY * UnitY) * ((Value < 0.0f) ? -1.0f : 1.0f);
            }
            else
            {
                Value = NiLengthToDevice(Device, Value);
            }
        }
        Request->Value[0] = Value;
    }

    if (Context->DesiredInertia[1] != 0.0f)
        Request->Value[1] = Context->DesiredInertia[1];

    Value = Context->DesiredInertia[2];
    if (Value != 0.0f)
    {
        if (Context->Units == NI_UNITS_SCREEN)
            Value = NiLengthToDevice(Device, Value);
        Request->Value[2] = Value;
    }
}

/* Output. */

static
VOID
NiTransformOutput(
    _In_ const NI_DEVICE *Device,
    _Inout_ PNI_OUTPUT Output)
{
    FLOAT ScaleX = NiDisplayWidth(Device) / NiDeviceWidth(Device);
    FLOAT ScaleY = NiDisplayHeight(Device) / NiDeviceHeight(Device);
    FLOAT Mean = (ScaleX + ScaleY) * 0.5f;

    Output->X = (Output->X - (FLOAT)Device->DeviceRect.left) * ScaleX + (FLOAT)Device->DisplayRect.left;
    Output->Y = (Output->Y - (FLOAT)Device->DeviceRect.top) * ScaleY + (FLOAT)Device->DisplayRect.top;
    Output->Delta.translationX *= ScaleX;
    Output->Delta.translationY *= ScaleY;
    Output->Delta.expansion *= Mean;
    Output->Cumulative.translationX *= ScaleX;
    Output->Cumulative.translationY *= ScaleY;
    Output->Cumulative.expansion *= Mean;
    Output->Velocity.velocityX *= ScaleX;
    Output->Velocity.velocityY *= ScaleY;
    Output->Velocity.velocityExpansion *= Mean;
}

static
POINTER_INPUT_TYPE
NiInputType(
    _In_ ULONG Kind)
{
    switch (Kind)
    {
        case NI_KIND_TOUCHPAD:
            return PT_TOUCHPAD;
        case NI_KIND_PEN:
            return PT_PEN;
        case NI_KIND_MOUSE:
            return PT_MOUSE;
        case NI_KIND_TOUCH:
            return PT_TOUCH;
    }
    return PT_POINTER;
}

/**
 * @brief Converts an engine output into the public form.
 * @return FALSE when the output has no public counterpart.
 */
static
BOOLEAN
NiConvertOutput(
    _In_ ULONG Kind,
    _In_ const NI_OUTPUT *Output,
    _Out_ INTERACTION_CONTEXT_OUTPUT *Public)
{
    ZeroMemory(Public, sizeof(*Public));
    Public->inputType = NiInputType(Kind);
    Public->interactionFlags = Output->Flags & (INTERACTION_FLAG_BEGIN | INTERACTION_FLAG_END |
                                                INTERACTION_FLAG_CANCEL | INTERACTION_FLAG_INERTIA);
    Public->x = Output->X;
    Public->y = Output->Y;

    switch (Output->Kind)
    {
        case NI_OUT_MANIPULATION:
            Public->interactionId = INTERACTION_ID_MANIPULATION;
            Public->arguments.manipulation.delta = Output->Delta;
            Public->arguments.manipulation.cumulative = Output->Cumulative;
            Public->arguments.manipulation.velocity = Output->Velocity;
            if (Output->Flags & NI_OF_RAILED)
                Public->arguments.manipulation.railsState = MANIPULATION_RAILS_STATE_RAILED;
            else if (Output->Flags & NI_OF_FREE)
                Public->arguments.manipulation.railsState = MANIPULATION_RAILS_STATE_FREE;
            else
                Public->arguments.manipulation.railsState = MANIPULATION_RAILS_STATE_UNDECIDED;

            if (!(Output->Flags & NI_OF_INERTIA) && (Output->Flags & NI_OF_END))
            {
                ZeroMemory(&Public->arguments.manipulation.delta, sizeof(Public->arguments.manipulation.delta));
                Public->arguments.manipulation.delta.scale = 1.0f;
            }
            return TRUE;

        case NI_OUT_HOLD:
            Public->interactionId = INTERACTION_ID_HOLD;
            return TRUE;

        case NI_OUT_TAP:
            if (Output->Flags & NI_OF_SECONDARY)
            {
                Public->interactionId = INTERACTION_ID_SECONDARY_TAP;
            }
            else
            {
                Public->interactionId = INTERACTION_ID_TAP;
                Public->arguments.tap.count = (Output->Flags & NI_OF_DOUBLE) ? 2 : 1;
            }
            return TRUE;

        case NI_OUT_DRAG:
            if (Kind == NI_KIND_TOUCH)
                return FALSE;
            Public->interactionId = INTERACTION_ID_DRAG;
            return TRUE;

        case NI_OUT_CROSS_SLIDE:
            Public->interactionId = INTERACTION_ID_CROSS_SLIDE;
            if (Output->Flags & NI_OF_CS_SELECT)
                Public->arguments.crossSlide.flags |= CROSS_SLIDE_FLAGS_SELECT;
            if (Output->Flags & NI_OF_CS_SPEED_BUMP)
                Public->arguments.crossSlide.flags |= CROSS_SLIDE_FLAGS_SPEED_BUMP;
            if (Output->Flags & NI_OF_CS_REARRANGE)
                Public->arguments.crossSlide.flags |= CROSS_SLIDE_FLAGS_REARRANGE;
            return TRUE;
    }

    return FALSE;
}

static
FLOAT
NiTouchpadGain(
    _In_ FLOAT Value,
    _In_ FLOAT Speed)
{
    if (Speed > NI_TOUCHPAD_FAST_SPEED)
        return Value * NI_TOUCHPAD_MAX_GAIN;
    return ((NI_TOUCHPAD_MAX_GAIN - NI_TOUCHPAD_MIN_GAIN) * (Speed / NI_TOUCHPAD_FAST_SPEED) + NI_TOUCHPAD_MIN_GAIN) * Value;
}

/**
 * @brief Scales touchpad panning by finger speed and drops rotation.
 * @return FALSE when the update repeats the previous one and is not delivered.
 */
static
BOOLEAN
NiTouchpadScaleOutput(
    _Inout_ NI_TOUCHPAD_SCALE *Scale,
    _Inout_ PNI_OUTPUT Output)
{
    NI_OUTPUT Input = *Output;
    FLOAT SpeedX;
    FLOAT SpeedY;
    FLOAT DeltaX;
    FLOAT DeltaY;

    if (!Scale->Active || Output->Kind != NI_OUT_MANIPULATION)
        return TRUE;

    if (Scale->Primed)
    {
        SpeedX = fabsf(Input.Velocity.velocityX) * NI_TOUCHPAD_SPEED_SCALE;
        SpeedY = fabsf(Input.Velocity.velocityY) * NI_TOUCHPAD_SPEED_SCALE;
        DeltaX = NiTouchpadGain(Input.Delta.translationX, SpeedX);
        DeltaY = NiTouchpadGain(Input.Delta.translationY, SpeedY);

        Output->X = Scale->LastOutput.X + NiTouchpadGain(Input.X - Scale->LastInput.X, SpeedX);
        Output->Y = Scale->LastOutput.Y + NiTouchpadGain(Input.Y - Scale->LastInput.Y, SpeedY);
        Output->Delta.translationX = DeltaX;
        Output->Delta.translationY = DeltaY;
        Output->Cumulative.translationX = Scale->LastOutput.Cumulative.translationX + DeltaX;
        Output->Cumulative.translationY = Scale->LastOutput.Cumulative.translationY + DeltaY;
        Output->Velocity.velocityX = NiTouchpadGain(Input.Velocity.velocityX, SpeedX);
        Output->Velocity.velocityY = NiTouchpadGain(Input.Velocity.velocityY, SpeedY);
    }
    Scale->Primed = TRUE;

    Output->Delta.rotation = 0.0f;
    Output->Cumulative.rotation = 0.0f;
    Output->Velocity.velocityAngular = 0.0f;
    Scale->LastInput = Input;
    Scale->LastOutput = *Output;

    if (!(Output->Flags & (NI_OF_BEGIN | NI_OF_END | NI_OF_INERTIA)) &&
        Output->Cumulative.translationX == Scale->LastCumulative.translationX &&
        Output->Cumulative.translationY == Scale->LastCumulative.translationY &&
        Output->Cumulative.scale == Scale->LastCumulative.scale &&
        Output->Cumulative.expansion == Scale->LastCumulative.expansion &&
        Output->Cumulative.rotation == Scale->LastCumulative.rotation)
    {
        return FALSE;
    }
    Scale->LastCumulative = Output->Cumulative;
    return TRUE;
}

/* Visual feedback drawn by the compositor for taps and holds. */

typedef HRESULT (WINAPI *PFN_DWM_RENDER_GESTURE)(UINT, UINT, const DWORD *, const POINT *);

#define NI_GT_PEN_TAP            0
#define NI_GT_PEN_DOUBLETAP      1
#define NI_GT_PEN_RIGHTTAP       2
#define NI_GT_PEN_PRESSANDHOLD   3
#define NI_GT_PEN_HOLDABORT      4
#define NI_GT_TOUCH_TAP          5
#define NI_GT_TOUCH_DOUBLETAP    6
#define NI_GT_TOUCH_RIGHTTAP     7
#define NI_GT_TOUCH_PRESSANDHOLD 8
#define NI_GT_TOUCH_HOLDABORT    9

#define NI_FB_TAP                0x01
#define NI_FB_DOUBLE_TAP         0x02
#define NI_FB_HOLD_VISUAL        0x08
#define NI_FB_SECONDARY_TAP      0x10

static INIT_ONCE NiFeedbackOnce = INIT_ONCE_STATIC_INIT;
static PFN_DWM_RENDER_GESTURE NiDwmRenderGesture;
static ULONG NiTouchVisualization;
static ULONG NiPenVisualization;

static
BOOL
CALLBACK
NiLoadFeedback(
    _Inout_ PINIT_ONCE Once,
    _In_opt_ PVOID Parameter,
    _Out_opt_ PVOID *Context)
{
    HMODULE Dwm;
    ULONG Value;

    UNREFERENCED_PARAMETER(Once);
    UNREFERENCED_PARAMETER(Parameter);
    UNREFERENCED_PARAMETER(Context);

    Value = 0;
    if (SystemParametersInfoW(SPI_GETGESTUREVISUALIZATION, 0, &Value, 0))
        NiTouchVisualization = Value & 0x1F;

    /* Pen feedback for double tap, hold visual and secondary tap is always on */
    Value = 0;
    if (SystemParametersInfoW(SPI_GETPENVISUALIZATION, 0, &Value, 0))
        NiPenVisualization = (Value & 0x3) | 0x1C;

    Dwm = LoadLibraryW(L"dwmapi.dll");
    if (Dwm)
        NiDwmRenderGesture = (PFN_DWM_RENDER_GESTURE)GetProcAddress(Dwm, "DwmRenderGesture");
    return TRUE;
}

/** @brief Feedback categories the user enabled for the digitizer kind, or 0 when feedback is off. */
static
ULONG
NiFeedbackFlags(
    _In_ PNI_CONTEXT Context,
    _In_ ULONG Kind)
{
    if (!Context->Feedback)
        return 0;

    InitOnceExecuteOnce(&NiFeedbackOnce, NiLoadFeedback, NULL, NULL);
    if (Kind == NI_KIND_TOUCH)
        return NiTouchVisualization;
    if (Kind == NI_KIND_PEN)
        return NiPenVisualization;
    return 0;
}

/** @brief Asks the compositor to draw tap or hold feedback for an output in screen coordinates. */
static
VOID
NiSendFeedback(
    _In_ PNI_CONTEXT Context,
    _In_ ULONG Kind,
    _In_ const NI_OUTPUT *Output)
{
    BOOLEAN Touch = (Kind == NI_KIND_TOUCH);
    DWORD PointerId = Context->LastPointerId;
    UINT Type;
    POINT Point;

    if (Kind != NI_KIND_TOUCH && Kind != NI_KIND_PEN)
        return;

    switch (Output->Kind)
    {
        case NI_OUT_HOLD:
            if (Touch && (Output->Flags & NI_OF_BEGIN))
            {
                Context->FeedbackId = PointerId;
                Type = NI_GT_TOUCH_PRESSANDHOLD;
            }
            else if (Output->Flags & NI_OF_END)
            {
                PointerId = Context->FeedbackId;
                Type = Touch ? NI_GT_TOUCH_HOLDABORT : NI_GT_PEN_HOLDABORT;
            }
            else
            {
                return;
            }
            break;

        case NI_OUT_TAP:
            if (Output->Flags & NI_OF_DOUBLE)
                Type = Touch ? NI_GT_TOUCH_DOUBLETAP : NI_GT_PEN_DOUBLETAP;
            else if (Output->Flags & NI_OF_SECONDARY)
                Type = Touch ? NI_GT_TOUCH_RIGHTTAP : NI_GT_PEN_RIGHTTAP;
            else
                Type = Touch ? NI_GT_TOUCH_TAP : NI_GT_PEN_TAP;
            break;

        case NI_OUT_HOLD_VISUAL:
            if (Touch)
                return;
            if (Output->Flags & NI_OF_BEGIN)
            {
                Context->FeedbackId = PointerId;
                Type = NI_GT_PEN_PRESSANDHOLD;
            }
            else if ((Output->Flags & (NI_OF_END | NI_OF_CANCEL)) == (NI_OF_END | NI_OF_CANCEL))
            {
                PointerId = Context->FeedbackId;
                Type = NI_GT_PEN_HOLDABORT;
            }
            else
            {
                return;
            }
            break;

        default:
            return;
    }

    if (!NiDwmRenderGesture)
        return;
    Point.x = (LONG)floorf(Output->X);
    Point.y = (LONG)floorf(Output->Y);
    NiDwmRenderGesture(Type, 1, &PointerId, &Point);
}

/** @brief Gates feedback by the categories the user enabled, then sends it. */
static
VOID
NiOutputFeedback(
    _In_ PNI_CONTEXT Context,
    _In_ ULONG Kind,
    _In_ const NI_OUTPUT *Output)
{
    ULONG Flags = NiFeedbackFlags(Context, Kind);
    ULONG Needed;
    NI_OUTPUT Screen;

    switch (Output->Kind)
    {
        case NI_OUT_TAP:
            if (Output->Flags & NI_OF_DOUBLE)
                Needed = NI_FB_DOUBLE_TAP;
            else if (Output->Flags & NI_OF_SECONDARY)
                Needed = NI_FB_SECONDARY_TAP;
            else
                Needed = NI_FB_TAP;
            break;

        case NI_OUT_HOLD:
            Needed = 0;
            break;

        case NI_OUT_HOLD_VISUAL:
            Needed = NI_FB_HOLD_VISUAL;
            break;

        default:
            return;
    }

    if (Needed && !(Flags & Needed))
        return;

    Screen = *Output;
    if (Context->Units != NI_UNITS_SCREEN)
    {
        if (!NiDeviceUsable(&Context->Device))
            return;
        NiTransformOutput(&Context->Device, &Screen);
    }
    NiSendFeedback(Context, Kind, &Screen);
}

/**
 * @brief Final stage of the engine: unit conversion, configuration gating and the client callback.
 */
VOID
NiContextOutput(
    _In_ PVOID Sink,
    _In_ const NI_OUTPUT *Output)
{
    PNI_CONTEXT Context = (PNI_CONTEXT)Sink;
    INTERACTION_CONTEXT_OUTPUT Public;
    INTERACTION_CONTEXT_OUTPUT2 Public2;
    NI_OUTPUT Local = *Output;
    ULONG Current = Context->ContactCount;
    ULONG Count = Current;
    ULONG Kind = Context->Device.Kind;

    if (!Context->Callback && !Context->Callback2)
        return;
    if (!NiTouchpadScaleOutput(&Context->TouchpadScale, &Local))
        return;

    if (Output->Kind == NI_OUT_TAP)
    {
        Current = Context->PeakCount;
        Count = Current;
    }
    else if (Output->Kind == NI_OUT_MANIPULATION || Output->Kind == NI_OUT_HOLD)
    {
        if (Output->Flags & NI_OF_BEGIN)
            Context->BeginCount = Current;
        else
            Count = Context->BeginCount;
    }

    if (Context->Units == NI_UNITS_SCREEN)
    {
        if (!NiDeviceUsable(&Context->Device))
            return;
        NiTransformOutput(&Context->Device, &Local);
    }

    /* The hold animation only drives feedback and never reaches the client */
    if (Output->Kind == NI_OUT_HOLD_VISUAL)
    {
        if (NiKindToSlot(Kind) < NI_SLOT_COUNT && Context->Engine.Config[NiKindToSlot(Kind)].HoldVisual)
            NiOutputFeedback(Context, Kind, &Local);
        return;
    }

    if (!NiConvertOutput(Kind, &Local, &Public))
        return;
    if (!(Context->Enable[Public.interactionId - 1] & 1))
        return;
    NiOutputFeedback(Context, Kind, &Local);

    Context->InCallback = TRUE;
    if (Context->Callback)
        Context->Callback(Context->ClientData, &Public);
    if (Context->Callback2)
    {
        Public2.interactionId = Public.interactionId;
        Public2.interactionFlags = Public.interactionFlags;
        Public2.inputType = Public.inputType;
        Public2.contactCount = Count;
        Public2.currentContactCount = Current;
        Public2.x = Public.x;
        Public2.y = Public.y;
        Public2.arguments = Public.arguments;
        Context->Callback2(Context->ClientData, &Public2);
    }
    Context->InCallback = FALSE;

    if ((Output->Flags & NI_OF_INERTIA) && Context->InInput)
        NiEngineSetInertiaInitialTime(&Context->Engine, NiNow(Context));
}

BOOLEAN
NiContextHasInput(
    _In_ PVOID Sink)
{
    return ((PNI_CONTEXT)Sink)->InInput;
}

/* Interaction bookkeeping. */

static
VOID
NiForgetDevice(
    _Inout_ PNI_CONTEXT Context)
{
    Context->DeviceValid = FALSE;
    ZeroMemory(&Context->Device, sizeof(Context->Device));
    Context->Device.Kind = NI_KIND_NONE;
}

static
VOID
NiResetDesired(
    _Inout_ PNI_CONTEXT Context)
{
    ULONG Index;

    Context->PivotX = 0.0f;
    Context->PivotY = 0.0f;
    Context->PivotRadius = -1.0f;
    Context->PivotPending = FALSE;
    Context->HoldRadius = NI_UNSET;
    Context->HoldPending = FALSE;
    for (Index = 0; Index < CROSS_SLIDE_THRESHOLD_COUNT; Index++)
        Context->Cross[Index] = NI_UNSET;
    Context->CrossPending = FALSE;
}

static
VOID
NiBufferReset(
    _Inout_ PNI_CONTEXT Context)
{
    Context->BufferActive = FALSE;
    Context->BufferFrameId = 0;
    Context->BufferRows = 0;
    Context->BufferPointers = 0;
    Context->BufferUsed = 0;
}

/** @brief Forgets the device once the interaction, including any inertia, is over. */
static
VOID
NiCleanupOnInteractionEnd(
    _Inout_ PNI_CONTEXT Context,
    _In_ BOOLEAN HadContacts)
{
    INTERACTION_STATE State;
    ULONG Deadline;

    if (Context->ContactCount || !Context->DeviceValid)
        return;

    NiEngineGetState(&Context->Engine, &State, &Deadline);
    if (State == INTERACTION_STATE_IN_INTERACTION)
        return;

    NiForgetDevice(Context);
    if (HadContacts)
        NiResetDesired(Context);
}

static
HRESULT
NiContextStop(
    _Inout_ PNI_CONTEXT Context,
    _In_ ULONG Time)
{
    HRESULT Status = NiEngineStop(&Context->Engine, Time);

    NiBufferReset(Context);
    Context->ContactCount = 0;
    Context->PeakCount = 0;
    Context->BeginCount = 0;
    Context->CacheCount = 0;
    NiForgetDevice(Context);
    NiResetDesired(Context);
    return Status;
}

static
VOID
NiTrackContact(
    _Inout_ PNI_CONTEXT Context,
    _In_ const POINTER_INFO *Info)
{
    ULONG Index;
    BOOLEAN InContact = (Info->pointerFlags & POINTER_FLAG_INCONTACT) != 0;

    for (Index = 0; Index < Context->ContactCount; Index++)
    {
        if (Context->ContactIds[Index] == Info->pointerId)
            break;
    }

    if (Index < Context->ContactCount)
    {
        if (!InContact)
        {
            Context->ContactIds[Index] = Context->ContactIds[Context->ContactCount - 1];
            Context->ContactCount -= 1;
            if (!Context->ContactCount)
                Context->CacheCount = 0;
        }
        return;
    }

    if (InContact && Context->ContactCount < NI_MANIP_MAX_CONTACTS)
    {
        if (!Context->ContactCount)
        {
            Context->PeakCount = 0;
            ZeroMemory(&Context->TouchpadScale, sizeof(Context->TouchpadScale));
            Context->TouchpadScale.Active = (Info->pointerType == PT_TOUCHPAD);
            Context->TouchpadScale.LastCumulative.scale = 1.0f;
        }
        Context->ContactIds[Context->ContactCount] = Info->pointerId;
        Context->ContactCount++;
        Context->PeakCount = max(Context->PeakCount, Context->ContactCount);
    }
}

static
LONG
NiScaleRational(
    _In_ LONG Value,
    _In_ LONG Num,
    _In_ LONG Den)
{
    if (!Den)
        return Value;
    return (LONG)((LONGLONG)Num * Value / Den);
}

/**
 * @brief Likelihood that a touch at this device position comes from a thumb holding the device.
 * @return Score in (0, 1], or a negative value when the point is too far from either side edge.
 */
static
FLOAT
NiThumbScore(
    _In_ const RECT *Rect,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ LONG Num,
    _In_ LONG Den)
{
    BOOLEAN Portrait = (Rect->right - Rect->left) < (Rect->bottom - Rect->top);
    LONGLONG RestX = NiScaleRational(Portrait ? 1700 : 2800, Num, Den);
    LONGLONG RestY = NiScaleRational(Portrait ? 6900 : 4500, Num, Den);
    LONGLONG Reach = NiScaleRational(5000, Num, Den);
    LONGLONG Edge = min((LONGLONG)X - Rect->left, (LONGLONG)Rect->right - X);
    LONGLONG OffX;
    LONGLONG OffY;

    if (Edge > NiScaleRational(8000, Num, Den))
        return -1.0f;

    /* Distance from the resting spot of a thumb near the bottom of the nearer side edge */
    OffX = Edge - RestX;
    OffY = (LONGLONG)Rect->bottom - Y - RestY;
    return 0.25f / max(0.25f, (FLOAT)(OffX * OffX + OffY * OffY) / (FLOAT)(Reach * Reach));
}

static
VOID
NiConvertInput(
    _In_ PNI_CONTEXT Context,
    _In_ const POINTER_INFO *Info,
    _Out_ PNI_INPUT Input)
{
    const NI_DEVICE *Device = &Context->Device;
    const RECT *Rect;
    LONGLONG Width;
    LONGLONG Height;
    LONG DeviceX;
    LONG DeviceY;
    FLOAT Score;
    LONG DpiX;
    LONG DpiY;

    ZeroMemory(Input, sizeof(*Input));
    Context->LastPointerId = Info->pointerId;
    Input->PointerId = Info->pointerId;
    if (Info->pointerFlags & POINTER_FLAG_INCONTACT)
        Input->Flags = NI_IN_RANGE | NI_IN_CONTACT;
    if (Info->pointerFlags & POINTER_FLAG_SECONDBUTTON)
        Input->Flags |= NI_IN_BUTTON;
    if (Info->pointerFlags & POINTER_FLAG_WHEEL)
        Input->Flags |= NI_IN_WHEEL;
    if (Info->pointerFlags & POINTER_FLAG_HWHEEL)
        Input->Flags |= NI_IN_WHEEL | NI_IN_HWHEEL;
    if (Info->dwKeyStates & MK_CONTROL)
        Input->Flags |= (Info->dwKeyStates & MK_SHIFT) ? NI_IN_CTRL_SHIFT : NI_IN_CTRL;

    if (Device->Fallback)
    {
        DpiX = max(Context->LogPixelsX, 1);
        DpiY = max(Context->LogPixelsY, 1);
        Input->X = MulDiv(Info->ptPixelLocationRaw.x, NI_HIMETRIC_PER_INCH, DpiX);
        Input->Y = MulDiv(Info->ptPixelLocationRaw.y, NI_HIMETRIC_PER_INCH, DpiY);
    }
    else
    {
        Input->X = Info->ptHimetricLocationRaw.x;
        Input->Y = Info->ptHimetricLocationRaw.y;
    }

    Input->Time = NiPacketTime(Context, Info);
    Input->Data = (LONG)Info->InputData;

    /* HIMETRIC thresholds follow the scale of the display under the pointer */
    Input->ScaleNum = 1;
    Input->ScaleDen = 1;
    if (NiGetHimetricScaleFactor)
    {
        NiGetHimetricScaleFactor(Info->sourceDevice,
                                 Info->ptPixelLocationRaw,
                                 (UINT *)&Input->ScaleNum,
                                 (UINT *)&Input->ScaleDen);
    }

    /* Thumb flick scoring only applies to touch screens up to 20 inches across */
    if (Info->pointerType == PT_TOUCH && Context->Engine.Params.ThumbFlick)
    {
        Rect = &Device->DeviceRect;
        Width = (LONGLONG)Rect->right - Rect->left;
        Height = (LONGLONG)Rect->bottom - Rect->top;
        if (Width * Width + Height * Height <= 2580640000LL && NiDeviceUsable(Device))
        {
            DeviceX = (LONG)((FLOAT)(((FLOAT)Info->ptPixelLocationRaw.x - (double)Device->DisplayRect.left) * (FLOAT)Width) /
                             (FLOAT)(Device->DisplayRect.right - Device->DisplayRect.left) +
                             (FLOAT)Rect->left);
            DeviceY = (LONG)((FLOAT)(((FLOAT)Info->ptPixelLocationRaw.y - (double)Device->DisplayRect.top) * (FLOAT)Height) /
                             (FLOAT)(Device->DisplayRect.bottom - Device->DisplayRect.top) +
                             (FLOAT)Rect->top);
            Score = NiThumbScore(Rect, DeviceX, DeviceY, Input->ScaleNum, Input->ScaleDen);
            if (Score >= 0.0f)
            {
                Input->Flags |= NI_IN_THUMB;
                Input->ThumbScore = Score;
            }
        }
    }
}

/**
 * @brief Validates a block of frames and runs it through the engine.
 * @param Rows Samples per pointer, newest first.
 * @param Pointers Pointers per frame.
 */
static
HRESULT
NiProcessFrames(
    _Inout_ PNI_CONTEXT Context,
    _In_ ULONG Rows,
    _In_ ULONG Pointers,
    _In_ const NI_PACKETS *Packets)
{
    ULONG Total = Rows * Pointers;
    ULONG Row;
    ULONG Column;
    ULONG Index;
    ULONG Passing = 0;
    ULONG Used = 0;
    BOOLEAN HadContacts;
    HRESULT Status = S_OK;
    NI_INPUT Stack[NI_STACK_INPUTS];
    PNI_INPUT Inputs = Stack;
    const POINTER_INFO *Info;

    if (!Total)
        return S_OK;

    for (Row = 0; Row < Rows; Row++)
    {
        for (Column = 0; Column < Pointers; Column++)
        {
            Info = NiPacketAt(Packets, Row * Pointers + Column);
            if ((!(Info->pointerFlags & POINTER_FLAG_INRANGE) && (Info->pointerFlags & POINTER_FLAG_INCONTACT)) ||
                !Info->sourceDevice ||
                Info->pointerId == 0 ||
                Info->pointerId == 0xFFFFFFFF)
            {
                return NI_E_PACKET;
            }

            if (Row == 0)
            {
                for (Index = 0; Index < Column; Index++)
                {
                    if (NiPacketAt(Packets, Index)->pointerId == Info->pointerId)
                        return NI_E_FRAME;
                }
            }
            else
            {
                for (Index = 0; Index < Pointers; Index++)
                {
                    if (NiPacketAt(Packets, Index)->pointerId == Info->pointerId)
                        break;
                }
                if (Index == Pointers)
                    return NI_E_HISTORY;
            }

            if (Column && !NiConsistentFrame(NiPacketAt(Packets, Row * Pointers), Info))
                return NI_E_FRAME;
        }
    }

    for (Column = 0; Column < Pointers; Column++)
    {
        if (NiPasses(Context, NiPacketAt(Packets, Column)->pointerId))
            Passing++;
    }
    if (!Passing)
        return S_OK;

    for (Index = 0; Index < Total; Index++)
    {
        Info = NiPacketAt(Packets, Index);
        if ((Info->pointerFlags & (POINTER_FLAG_CANCELED | POINTER_FLAG_CAPTURECHANGED)) &&
            NiPasses(Context, Info->pointerId))
        {
            return NiContextStop(Context, NiPacketTime(Context, Info));
        }
    }

    HadContacts = Context->ContactCount != 0;

    Status = NiQueryDevice(Context, NiPacketAt(Packets, 0), &Context->Device);
    if (FAILED(Status))
        return Status;
    Context->DeviceValid = TRUE;

    if (Context->PivotPending)
        NiApplyPivot(Context);
    if (Context->HoldPending)
        NiApplyHoldRadius(Context);
    if (Context->CrossPending)
        NiApplyCrossSlide(Context);

    for (Index = Total; Index > 0; Index -= 1)
    {
        Info = NiPacketAt(Packets, Index - 1);
        if (NiPasses(Context, Info->pointerId))
            NiTrackContact(Context, Info);
    }

    if (Passing * Rows > NI_STACK_INPUTS)
    {
        Inputs = NiAlloc(Passing * Rows * sizeof(*Inputs));
        if (!Inputs)
            return E_OUTOFMEMORY;
    }

    for (Index = 0; Index < Total; Index++)
    {
        Info = NiPacketAt(Packets, Index);
        if (!NiPasses(Context, Info->pointerId))
            continue;
        NiConvertInput(Context, Info, &Inputs[Used]);
        Used++;
    }

    Context->InInput = TRUE;
    Status = NiEngineInput(&Context->Engine, Context->Device.Kind, Context->Device.Device, Passing, Rows, Inputs);
    Context->InInput = FALSE;

    if (Inputs != Stack)
        NiFree(Inputs);

    if (SUCCEEDED(Status))
        NiCleanupOnInteractionEnd(Context, HadContacts);
    return Status;
}

static
BOOLEAN
NiBufferReserve(
    _Inout_ PNI_CONTEXT Context,
    _In_ ULONG Needed)
{
    NI_POINTER_TYPE_INFO *Grown;
    ULONG Capacity;

    if (Needed <= Context->BufferCapacity)
        return TRUE;

    Capacity = max(Needed, Context->BufferCapacity * 2);
    Capacity = max(Capacity, 16);
    Grown = NiAlloc(Capacity * sizeof(*Grown));
    if (!Grown)
        return FALSE;

    if (Context->BufferData)
    {
        CopyMemory(Grown, Context->BufferData, Context->BufferUsed * sizeof(*Grown));
        NiFree(Context->BufferData);
    }
    Context->BufferData = Grown;
    Context->BufferCapacity = Capacity;
    return TRUE;
}

/**
 * @brief Adds one pointer's history to the frame under construction.
 * @param Flush Set when the packets belong to a newer frame and the buffer must be processed first.
 */
static
HRESULT
NiBufferAdd(
    _Inout_ PNI_CONTEXT Context,
    _In_ ULONG Count,
    _In_ const NI_PACKETS *Packets,
    _Out_ BOOLEAN *Flush)
{
    const POINTER_INFO *First = NiPacketAt(Packets, 0);
    const POINTER_INFO *Stored;
    ULONG Index;
    BOOLEAN Matches;
    NI_POINTER_TYPE_INFO *Slot;
    NI_RANGE *Range;

    *Flush = FALSE;

    if (Context->BufferActive)
    {
        if (Context->BufferFrameId != First->frameId)
        {
            *Flush = TRUE;
            return S_OK;
        }

        for (Index = 0; Index < Context->BufferPointers; Index++)
        {
            if (Context->BufferRange[Index].Id == First->pointerId)
                return NI_E_FRAME;
        }

        Stored = &Context->BufferData[0].Info.touchInfo.pointerInfo;
        if (!NiConsistentFrame(Stored, First))
            return NI_E_FRAME;

        Matches = (Context->BufferRows == Count && Count == Context->BufferRange[0].Count);
        for (Index = 1; Matches && Index < Count; Index++)
        {
            Stored = &Context->BufferData[Context->BufferRange[0].Start + Index].Info.touchInfo.pointerInfo;
            Matches = NiConsistentFrame(Stored, NiPacketAt(Packets, Index));
        }
        if (!Matches)
        {
            Count = 1;
            Context->BufferRows = 1;
        }
    }
    else
    {
        Context->BufferActive = TRUE;
        Context->BufferFrameId = First->frameId;
        Context->BufferRows = Count;
        Context->BufferPointers = 0;
        Context->BufferUsed = 0;
    }

    if (Context->BufferPointers >= NI_MANIP_MAX_CONTACTS || !NiBufferReserve(Context, Context->BufferUsed + Count))
    {
        if (!Context->BufferPointers)
            NiBufferReset(Context);
        return E_OUTOFMEMORY;
    }

    Range = &Context->BufferRange[Context->BufferPointers];
    Range->Id = First->pointerId;
    Range->Start = Context->BufferUsed;
    Range->Count = Count;

    for (Index = 0; Index < Count; Index++)
    {
        Slot = &Context->BufferData[Context->BufferUsed + Index];
        if (Packets->Typed)
        {
            *Slot = ((const NI_POINTER_TYPE_INFO *)Packets->Base)[Index];
        }
        else
        {
            ZeroMemory(Slot, sizeof(*Slot));
            Slot->type = NiPacketType(NiPacketAt(Packets, Index));
            Slot->Info.touchInfo.pointerInfo = *NiPacketAt(Packets, Index);
        }
    }

    Context->BufferUsed += Count;
    Context->BufferPointers++;
    return S_OK;
}

static
HRESULT
NiProcessBuffer(
    _Inout_ PNI_CONTEXT Context)
{
    ULONG Rows = Context->BufferRows;
    ULONG Pointers = Context->BufferPointers;
    ULONG Row;
    ULONG Column;
    NI_POINTER_TYPE_INFO *Frames;
    NI_PACKETS Packets;
    HRESULT Status;

    if (!Rows || !Pointers)
        return S_OK;

    Frames = NiAlloc(Rows * Pointers * sizeof(*Frames));
    if (!Frames)
    {
        NiBufferReset(Context);
        return E_OUTOFMEMORY;
    }

    for (Row = 0; Row < Rows; Row++)
    {
        for (Column = 0; Column < Pointers; Column++)
            Frames[Row * Pointers + Column] = Context->BufferData[Context->BufferRange[Column].Start + Row];
    }

    Packets.Typed = TRUE;
    Packets.Base = Frames;
    Status = NiProcessFrames(Context, Rows, Pointers, &Packets);
    NiBufferReset(Context);
    NiFree(Frames);
    return Status;
}

static
HRESULT
NiBufferPackets(
    _Inout_ PNI_CONTEXT Context,
    _In_ ULONG Count,
    _In_ const NI_PACKETS *Packets)
{
    ULONG Index;
    BOOLEAN Flush;
    HRESULT Status;

    if (!Count)
        return E_INVALIDARG;
    if (Context->InCallback)
        return NI_E_REENTRANCY;

    for (Index = 1; Index < Count; Index++)
    {
        const POINTER_INFO *Older = NiPacketAt(Packets, Index);
        const POINTER_INFO *Newer = NiPacketAt(Packets, Index - 1);

        if (NiPacketType(Older) != NiPacketType(NiPacketAt(Packets, 0)) ||
            Older->pointerId != NiPacketAt(Packets, 0)->pointerId ||
            Older->frameId == Newer->frameId ||
            Older->sourceDevice != NiPacketAt(Packets, 0)->sourceDevice ||
            NiTimeOrder(Newer->dwTime, Older->dwTime) < 0 ||
            NiCounterOrder(Newer->PerformanceCount, Older->PerformanceCount) < 0)
        {
            return NI_E_HISTORY;
        }
    }

    Status = NiBufferAdd(Context, Count, Packets, &Flush);
    if (SUCCEEDED(Status) && Flush)
    {
        Status = NiProcessBuffer(Context);
        if (SUCCEEDED(Status))
            Status = NiBufferAdd(Context, Count, Packets, &Flush);
    }
    return Status;
}

static
HRESULT
NiProcessPointerFrames(
    _Inout_ PNI_CONTEXT Context,
    _In_ UINT32 Rows,
    _In_ UINT32 Pointers,
    _In_ const NI_PACKETS *Packets)
{
    ULONG Row;
    ULONG Column;

    if (!Rows || !Pointers)
        return E_INVALIDARG;
    if (Context->InCallback)
        return NI_E_REENTRANCY;

    for (Row = 1; Row < Rows; Row++)
    {
        for (Column = 0; Column < Pointers; Column++)
        {
            if (!NiHistoryPair(NiPacketAt(Packets, (Row - 1) * Pointers + Column),
                               NiPacketAt(Packets, Row * Pointers + Column)))
            {
                return NI_E_HISTORY;
            }
        }
    }

    return NiProcessFrames(Context, Rows, Pointers, Packets);
}

/* Lifetime. */

static
HRESULT
NiSetConfiguration(
    _Inout_ PNI_CONTEXT Context,
    _In_ UINT32 Count,
    _In_reads_(Count) const INTERACTION_CONTEXT_CONFIGURATION *Configuration)
{
    UINT32 Index;

    if (Context->ContactCount || Context->BufferActive)
        return NI_E_ILLEGAL_STATE;

    for (Index = 0; Index < Count; Index++)
    {
        if ((ULONG)Configuration[Index].interactionId - 1 > 5)
            return E_INVALIDARG;
    }

    for (Index = 0; Index < Count; Index++)
        Context->Enable[Configuration[Index].interactionId - 1] = Configuration[Index].enable;

    NiEngineApplyConfiguration(&Context->Engine, Context->Enable);
    if (Context->Cross[0] != NI_UNSET || Context->Cross[1] != NI_UNSET ||
        Context->Cross[2] != NI_UNSET || Context->Cross[3] != NI_UNSET)
    {
        Context->CrossPending = TRUE;
    }
    return S_OK;
}

static
HRESULT
NiContextReset(
    _Inout_ PNI_CONTEXT Context)
{
    INTERACTION_CONTEXT_CONFIGURATION Defaults[6];
    ULONG Index;

    Context->Units = NI_UNITS_SCREEN;
    Context->Feedback = 1;
    Context->Filter = 1;
    if (!Context->Callback2)
    {
        Context->Callback = NULL;
        Context->ClientData = NULL;
    }

    NiBufferReset(Context);
    Context->ContactCount = 0;
    Context->PeakCount = 0;
    Context->BeginCount = 0;
    Context->CacheCount = 0;
    NiForgetDevice(Context);
    for (Index = 0; Index < 3; Index++)
        Context->DesiredInertia[Index] = 0.0f;
    NiResetDesired(Context);

    NiEngineReset(&Context->Engine);

    for (Index = 0; Index < 6; Index++)
    {
        Defaults[Index].interactionId = (INTERACTION_ID)(Index + 1);
        Defaults[Index].enable = INTERACTION_CONFIGURATION_FLAG_NONE;
        Context->Enable[Index] = 0;
    }
    return NiSetConfiguration(Context, 6, Defaults);
}

static
PNI_CONTEXT
NiFromHandle(
    _In_opt_ HINTERACTIONCONTEXT Handle)
{
    return (PNI_CONTEXT)Handle;
}

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_ LPVOID Reserved)
{
    HMODULE User32;

    UNREFERENCED_PARAMETER(Instance);
    UNREFERENCED_PARAMETER(Reserved);

    if (Reason == DLL_PROCESS_ATTACH)
    {
        NiHeap = GetProcessHeap();
        User32 = GetModuleHandleW(L"user32.dll");
        if (User32)
        {
            NiGetPointerDeviceRects = (PFN_GET_POINTER_DEVICE_RECTS)GetProcAddress(User32, "GetPointerDeviceRects");
            NiGetHimetricScaleFactor = (PFN_GET_HIMETRIC_SCALE_FACTOR)GetProcAddress(User32,
                                                                                      MAKEINTRESOURCEA(NI_HIMETRIC_SCALE_ORDINAL));
        }
    }
    return TRUE;
}

HRESULT
WINAPI
CreateInteractionContext(
    _Out_ HINTERACTIONCONTEXT *InteractionContext)
{
    PNI_CONTEXT Context;
    HRESULT Status;

    if (!InteractionContext)
        return E_POINTER;

    *InteractionContext = NULL;
    Context = NiAlloc(sizeof(*Context));
    if (!Context)
        return E_OUTOFMEMORY;

    QueryPerformanceFrequency(&Context->Frequency);
    NiRefreshLogPixels(Context);
    NiEngineInitialize(&Context->Engine, Context);

    Status = NiContextReset(Context);
    if (FAILED(Status))
    {
        NiFree(Context);
        return Status;
    }

    *InteractionContext = (HINTERACTIONCONTEXT)Context;
    return S_OK;
}

HRESULT
WINAPI
DestroyInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);

    if (!Context)
        return E_HANDLE;
    if (Context->InCallback)
        return NI_E_REENTRANCY;

    NiFree(Context->Allowed);
    NiFree(Context->BufferData);
    NiFree(Context);
    return S_OK;
}

HRESULT
WINAPI
ResetInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);

    if (!Context)
        return E_HANDLE;
    if (Context->InCallback)
        return NI_E_REENTRANCY;
    return NiContextReset(Context);
}

HRESULT
WINAPI
RegisterOutputCallbackInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ INTERACTION_CONTEXT_OUTPUT_CALLBACK OutputCallback,
    _In_opt_ PVOID ClientData)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);

    if (!Context)
        return E_HANDLE;
    if (!OutputCallback)
        return E_POINTER;
    if (Context->InCallback)
        return NI_E_REENTRANCY;
    if (Context->Callback2)
        return NI_S_OTHER_CALLBACK;

    Context->Callback = OutputCallback;
    Context->ClientData = ClientData;
    return S_OK;
}

HRESULT
WINAPI
RegisterOutputCallbackInteractionContext2(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ INTERACTION_CONTEXT_OUTPUT_CALLBACK2 OutputCallback,
    _In_opt_ PVOID ClientData)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);

    if (!Context)
        return E_HANDLE;
    if (!OutputCallback)
        return E_POINTER;
    if (Context->InCallback)
        return NI_E_REENTRANCY;
    if (Context->Callback)
        return NI_S_OTHER_CALLBACK;

    Context->Callback2 = OutputCallback;
    Context->ClientData = ClientData;
    return S_OK;
}

HRESULT
WINAPI
SetInteractionConfigurationInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ UINT32 ConfigurationCount,
    _In_reads_(ConfigurationCount) const INTERACTION_CONTEXT_CONFIGURATION *Configuration)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);
    UINT32 Index;

    if (!Context)
        return E_HANDLE;
    if (!ConfigurationCount)
        return E_INVALIDARG;
    if (!Configuration)
        return E_POINTER;
    if (Context->InCallback)
        return NI_E_REENTRANCY;

    for (Index = 0; Index < ConfigurationCount; Index++)
    {
        if ((ULONG)Configuration[Index].interactionId - 1 > 5)
            return E_INVALIDARG;
    }

    return NiSetConfiguration(Context, ConfigurationCount, Configuration);
}

HRESULT
WINAPI
GetInteractionConfigurationInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ UINT32 ConfigurationCount,
    _Inout_updates_(ConfigurationCount) INTERACTION_CONTEXT_CONFIGURATION *Configuration)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);
    UINT32 Index;

    if (!Context)
        return E_HANDLE;
    if (!ConfigurationCount)
        return E_INVALIDARG;
    if (!Configuration)
        return E_POINTER;

    for (Index = 0; Index < ConfigurationCount; Index++)
    {
        if ((ULONG)Configuration[Index].interactionId - 1 > 5)
            return E_INVALIDARG;
    }

    for (Index = 0; Index < ConfigurationCount; Index++)
        Configuration[Index].enable = Context->Enable[Configuration[Index].interactionId - 1];
    return S_OK;
}

HRESULT
WINAPI
SetPropertyInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ INTERACTION_CONTEXT_PROPERTY Property,
    _In_ UINT32 Value)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);
    ULONG Index;

    if (!Context)
        return E_HANDLE;
    if (Context->ContactCount || Context->BufferActive)
        return NI_E_ILLEGAL_STATE;

    switch (Property)
    {
        case INTERACTION_CONTEXT_PROPERTY_MEASUREMENT_UNITS:
            if (Value > 1)
                return E_INVALIDARG;
            if (Context->Units != Value)
            {
                for (Index = 0; Index < 3; Index++)
                    Context->DesiredInertia[Index] = 0.0f;
                Context->PivotX = Context->PivotY = 0.0f;
                Context->PivotRadius = -1.0f;
                Context->PivotPending = FALSE;
                NiEngineResetInertiaRequest(&Context->Engine);
            }
            Context->Units = Value;
            return S_OK;

        case INTERACTION_CONTEXT_PROPERTY_INTERACTION_UI_FEEDBACK:
            if (Value > 1)
                return E_INVALIDARG;
            Context->Feedback = Value;
            return S_OK;

        case INTERACTION_CONTEXT_PROPERTY_FILTER_POINTERS:
            if (Value > 1)
                return E_INVALIDARG;
            Context->Filter = Value;
            return S_OK;
    }

    return E_INVALIDARG;
}

HRESULT
WINAPI
GetPropertyInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ INTERACTION_CONTEXT_PROPERTY Property,
    _Out_ UINT32 *Value)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);

    if (!Context)
        return E_HANDLE;
    if (!Value)
        return E_POINTER;

    switch (Property)
    {
        case INTERACTION_CONTEXT_PROPERTY_MEASUREMENT_UNITS:
            *Value = Context->Units;
            return S_OK;
        case INTERACTION_CONTEXT_PROPERTY_INTERACTION_UI_FEEDBACK:
            *Value = Context->Feedback;
            return S_OK;
        case INTERACTION_CONTEXT_PROPERTY_FILTER_POINTERS:
            *Value = Context->Filter;
            return S_OK;
    }

    return E_INVALIDARG;
}

static
BOOLEAN
NiInInertia(
    _In_ PNI_CONTEXT Context)
{
    INTERACTION_STATE State;
    ULONG Deadline;

    if (!Context->DeviceValid || Context->ContactCount)
        return FALSE;

    NiEngineGetState(&Context->Engine, &State, &Deadline);
    return State == INTERACTION_STATE_IN_INTERACTION;
}

HRESULT
WINAPI
SetInertiaParameterInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ INERTIA_PARAMETER InertiaParameter,
    _In_ float Value)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);
    ULONG Dimension;
    BOOLEAN Displacement;

    if (!Context)
        return E_HANDLE;

    switch (InertiaParameter)
    {
        case INERTIA_PARAMETER_TRANSLATION_DECELERATION:
        case INERTIA_PARAMETER_TRANSLATION_DISPLACEMENT:
            Dimension = 0;
            break;
        case INERTIA_PARAMETER_ROTATION_DECELERATION:
        case INERTIA_PARAMETER_ROTATION_ANGLE:
            Dimension = 1;
            break;
        case INERTIA_PARAMETER_EXPANSION_DECELERATION:
        case INERTIA_PARAMETER_EXPANSION_EXPANSION:
            Dimension = 2;
            break;
        default:
            return E_INVALIDARG;
    }

    if (_isnan(Value) || Value <= 0.0f)
        return E_INVALIDARG;

    /* FLT_MAX clears the dimension back to the default */
    if (Value == FLT_MAX)
    {
        Context->DesiredInertia[Dimension] = 0.0f;
        return S_OK;
    }

    Displacement = (InertiaParameter == INERTIA_PARAMETER_TRANSLATION_DISPLACEMENT ||
                    InertiaParameter == INERTIA_PARAMETER_ROTATION_ANGLE ||
                    InertiaParameter == INERTIA_PARAMETER_EXPANSION_EXPANSION);
    Context->DesiredInertia[Dimension] = Displacement ? Value : -Value;

    /* A change made while inertia runs takes over from where the motion is now */
    if (!Context->InCallback && NiInInertia(Context))
        NiEngineRetargetInertia(&Context->Engine, Dimension);
    return S_OK;
}

HRESULT
WINAPI
GetInertiaParameterInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ INERTIA_PARAMETER InertiaParameter,
    _Out_ float *Value)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);
    ULONG Dimension;
    BOOLEAN Displacement;
    FLOAT Stored;

    if (!Context)
        return E_HANDLE;
    if (!Value)
        return E_POINTER;
    if (!NiInInertia(Context))
        return NI_E_ILLEGAL_STATE;

    switch (InertiaParameter)
    {
        case INERTIA_PARAMETER_TRANSLATION_DECELERATION:
        case INERTIA_PARAMETER_TRANSLATION_DISPLACEMENT:
            Dimension = 0;
            break;
        case INERTIA_PARAMETER_ROTATION_DECELERATION:
        case INERTIA_PARAMETER_ROTATION_ANGLE:
            Dimension = 1;
            break;
        case INERTIA_PARAMETER_EXPANSION_DECELERATION:
        case INERTIA_PARAMETER_EXPANSION_EXPANSION:
            Dimension = 2;
            break;
        default:
            return E_INVALIDARG;
    }

    Displacement = (InertiaParameter == INERTIA_PARAMETER_TRANSLATION_DISPLACEMENT ||
                    InertiaParameter == INERTIA_PARAMETER_ROTATION_ANGLE ||
                    InertiaParameter == INERTIA_PARAMETER_EXPANSION_EXPANSION);

    Stored = Context->DesiredInertia[Dimension];
    if (Stored == 0.0f)
    {
        Stored = Context->Engine.Inertia.Value[Dimension];
        if (Dimension != 1 && Context->Units == NI_UNITS_SCREEN && NiDeviceUsable(&Context->Device))
            Stored = NiLengthToScreen(&Context->Device, Stored);
    }

    if ((Stored > 0.0f) != Displacement)
        *Value = NI_UNSET;
    else
        *Value = fabsf(Stored);
    return S_OK;
}

HRESULT
WINAPI
SetCrossSlideParametersInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ UINT32 ParameterCount,
    _In_reads_(ParameterCount) const CROSS_SLIDE_PARAMETER *CrossSlideParameters)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);
    UINT32 Index;

    if (!Context)
        return E_HANDLE;
    if (!CrossSlideParameters)
        return E_POINTER;
    if (Context->DeviceValid)
        return NI_E_ILLEGAL_STATE;
    if (ParameterCount > CROSS_SLIDE_THRESHOLD_COUNT)
        return E_INVALIDARG;

    for (Index = 0; Index < ParameterCount; Index++)
    {
        if ((ULONG)CrossSlideParameters[Index].threshold >= CROSS_SLIDE_THRESHOLD_COUNT ||
            _isnan(CrossSlideParameters[Index].distance) ||
            CrossSlideParameters[Index].distance < 0.0f)
        {
            return E_INVALIDARG;
        }
    }

    for (Index = 0; Index < ParameterCount; Index++)
        Context->Cross[CrossSlideParameters[Index].threshold] = CrossSlideParameters[Index].distance;
    Context->CrossPending = TRUE;
    return S_OK;
}

HRESULT
WINAPI
GetCrossSlideParameterInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ CROSS_SLIDE_THRESHOLD Threshold,
    _Out_ float *Distance)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);

    if (!Context)
        return E_HANDLE;
    if (!Distance)
        return E_POINTER;
    if ((ULONG)Threshold >= CROSS_SLIDE_THRESHOLD_COUNT)
        return E_INVALIDARG;

    if (Context->Cross[Threshold] != NI_UNSET)
        *Distance = Context->Cross[Threshold];
    else
        *Distance = Context->Engine.Touch.CrossThreshold[Threshold];
    return S_OK;
}

HRESULT
WINAPI
SetMouseWheelParameterInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ MOUSE_WHEEL_PARAMETER Parameter,
    _In_ float Value)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);

    if (!Context)
        return E_HANDLE;
    if ((ULONG)Parameter - 1 > 5)
        return E_INVALIDARG;

    NiRefreshLogPixels(Context);
    if (Context->LogPixelsX <= 0 || Context->LogPixelsY <= 0)
        return E_UNEXPECTED;

    if (Context->Units == NI_UNITS_HIMETRIC)
    {
        if (Parameter == MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_X || Parameter == MOUSE_WHEEL_PARAMETER_PAGE_TRANSLATION_X)
            Value = Value * (FLOAT)Context->LogPixelsX / (FLOAT)NI_HIMETRIC_PER_INCH;
        else if (Parameter == MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_Y || Parameter == MOUSE_WHEEL_PARAMETER_PAGE_TRANSLATION_Y)
            Value = Value * (FLOAT)Context->LogPixelsY / (FLOAT)NI_HIMETRIC_PER_INCH;
    }

    return NiMouseSetWheelParameter(&Context->Engine, Parameter, Value);
}

HRESULT
WINAPI
GetMouseWheelParameterInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ MOUSE_WHEEL_PARAMETER Parameter,
    _Out_ float *Value)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);
    HRESULT Status;

    if (!Context)
        return E_HANDLE;
    if (!Value)
        return E_POINTER;
    if ((ULONG)Parameter - 1 > 5)
        return E_INVALIDARG;

    Status = NiMouseGetWheelParameter(&Context->Engine, Parameter, Value);
    if (FAILED(Status))
        return Status;

    NiRefreshLogPixels(Context);
    if (Context->LogPixelsX <= 0 || Context->LogPixelsY <= 0)
        return E_UNEXPECTED;

    if (Context->Units == NI_UNITS_HIMETRIC)
    {
        if (Parameter == MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_X || Parameter == MOUSE_WHEEL_PARAMETER_PAGE_TRANSLATION_X)
            *Value = *Value * (FLOAT)NI_HIMETRIC_PER_INCH / (FLOAT)Context->LogPixelsX;
        else if (Parameter == MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_Y || Parameter == MOUSE_WHEEL_PARAMETER_PAGE_TRANSLATION_Y)
            *Value = *Value * (FLOAT)NI_HIMETRIC_PER_INCH / (FLOAT)Context->LogPixelsY;
    }
    return S_OK;
}

HRESULT
WINAPI
SetHoldParameterInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ HOLD_PARAMETER Parameter,
    _In_ float Value)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);
    PNI_PARAMS Params;

    if (!Context)
        return E_HANDLE;
    if (Context->DeviceValid)
        return NI_E_ILLEGAL_STATE;

    Params = &Context->Engine.Params;
    switch (Parameter)
    {
        case HOLD_PARAMETER_MIN_CONTACT_COUNT:
            Params->Touch.HoldMin = (LONG)(Value + 0.5f);
            return S_OK;

        case HOLD_PARAMETER_MAX_CONTACT_COUNT:
            Params->Touch.HoldMax = (LONG)(Value + 0.5f);
            return S_OK;

        case HOLD_PARAMETER_THRESHOLD_RADIUS:
            if (_isnan(Value) || Value < 0.0f)
                return E_INVALIDARG;
            Context->HoldRadius = Value;
            Context->HoldPending = TRUE;
            if (Context->Units == NI_UNITS_HIMETRIC)
                NiApplyHoldRadius(Context);
            return S_OK;

        case HOLD_PARAMETER_THRESHOLD_START_DELAY:
            Params->Touch.HoldDelay = (LONG)Value;

            /* The pen keeps its own hold delay and ignores values outside 100 to 5000 */
            if ((LONG)Value == -1)
                Params->PenHoldVisualDelay = 300;
            else if ((ULONG)(LONG)Value >= 100 && (ULONG)(LONG)Value <= 5000)
                Params->PenHoldVisualDelay = (LONG)Value;
            return S_OK;
    }

    return E_INVALIDARG;
}

HRESULT
WINAPI
GetHoldParameterInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ HOLD_PARAMETER Parameter,
    _Out_ float *Value)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);
    PNI_PARAMS Params;

    if (!Context)
        return E_HANDLE;
    if (!Value)
        return E_POINTER;

    Params = &Context->Engine.Params;
    switch (Parameter)
    {
        case HOLD_PARAMETER_MIN_CONTACT_COUNT:
            *Value = (FLOAT)Params->Touch.HoldMin;
            return S_OK;

        case HOLD_PARAMETER_MAX_CONTACT_COUNT:
            *Value = (FLOAT)Params->Touch.HoldMax;
            return S_OK;

        case HOLD_PARAMETER_THRESHOLD_RADIUS:
            if (Context->HoldRadius != NI_UNSET)
                *Value = Context->HoldRadius;
            else if (Context->Units == NI_UNITS_SCREEN && NiDeviceUsable(&Context->Device))
                *Value = NiLengthToScreen(&Context->Device, (FLOAT)Params->Touch.HoldRadius);
            else
                *Value = (FLOAT)Params->Touch.HoldRadius;
            return S_OK;

        case HOLD_PARAMETER_THRESHOLD_START_DELAY:
            *Value = (FLOAT)Params->Touch.HoldDelay;
            return S_OK;
    }

    return E_INVALIDARG;
}

HRESULT
WINAPI
SetTapParameterInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ TAP_PARAMETER Parameter,
    _In_ float Value)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);

    if (!Context)
        return E_HANDLE;
    if (Context->DeviceValid)
        return NI_E_ILLEGAL_STATE;

    switch (Parameter)
    {
        case TAP_PARAMETER_MIN_CONTACT_COUNT:
            Context->Engine.Params.Touch.TapMin = (LONG)(Value + 0.5f);
            return S_OK;
        case TAP_PARAMETER_MAX_CONTACT_COUNT:
            Context->Engine.Params.Touch.TapMax = (LONG)(Value + 0.5f);
            return S_OK;
    }

    return E_INVALIDARG;
}

HRESULT
WINAPI
GetTapParameterInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ TAP_PARAMETER Parameter,
    _Out_ float *Value)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);

    if (!Context)
        return E_HANDLE;
    if (!Value)
        return E_POINTER;

    switch (Parameter)
    {
        case TAP_PARAMETER_MIN_CONTACT_COUNT:
            *Value = (FLOAT)Context->Engine.Params.Touch.TapMin;
            return S_OK;
        case TAP_PARAMETER_MAX_CONTACT_COUNT:
            *Value = (FLOAT)Context->Engine.Params.Touch.TapMax;
            return S_OK;
    }

    return E_INVALIDARG;
}

HRESULT
WINAPI
SetTranslationParameterInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ TRANSLATION_PARAMETER Parameter,
    _In_ float Value)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);
    PNI_PARAMS Params;

    if (!Context)
        return E_HANDLE;
    if (Context->DeviceValid)
        return NI_E_ILLEGAL_STATE;

    Params = &Context->Engine.Params;
    switch (Parameter)
    {
        case TRANSLATION_PARAMETER_MIN_CONTACT_COUNT:
            Params->Touch.TranslationMin = Params->Touchpad.TranslationMin = (LONG)(Value + 0.5f);
            return S_OK;
        case TRANSLATION_PARAMETER_MAX_CONTACT_COUNT:
            Params->Touch.TranslationMax = Params->Touchpad.TranslationMax = (LONG)(Value + 0.5f);
            return S_OK;
    }

    return E_INVALIDARG;
}

HRESULT
WINAPI
GetTranslationParameterInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ TRANSLATION_PARAMETER Parameter,
    _Out_ float *Value)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);

    if (!Context)
        return E_HANDLE;
    if (!Value)
        return E_POINTER;

    switch (Parameter)
    {
        case TRANSLATION_PARAMETER_MIN_CONTACT_COUNT:
            *Value = (FLOAT)Context->Engine.Params.Touch.TranslationMin;
            return S_OK;
        case TRANSLATION_PARAMETER_MAX_CONTACT_COUNT:
            *Value = (FLOAT)Context->Engine.Params.Touch.TranslationMax;
            return S_OK;
    }

    return E_INVALIDARG;
}

HRESULT
WINAPI
SetPivotInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ float X,
    _In_ float Y,
    _In_ float Radius)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);

    if (!Context)
        return E_HANDLE;
    if (_isnan(X) || _isnan(Y) || _isnan(Radius))
        return E_INVALIDARG;

    Context->PivotX = X;
    Context->PivotY = Y;
    Context->PivotRadius = (Radius < 0.0f) ? -1.0f : Radius;
    Context->PivotPending = TRUE;
    if (Context->DeviceValid || Context->Units == NI_UNITS_HIMETRIC)
        NiApplyPivot(Context);
    return S_OK;
}

HRESULT
WINAPI
StopInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);

    if (!Context)
        return E_HANDLE;
    if (Context->InCallback)
        return NI_E_REENTRANCY;
    return NiContextStop(Context, NiNow(Context));
}

HRESULT
WINAPI
StopWithTimeInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ UINT64 Microseconds)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);

    if (!Context)
        return E_HANDLE;
    if (Context->InCallback)
        return NI_E_REENTRANCY;
    return NiContextStop(Context, (ULONG)(Microseconds / 1000));
}

static
HRESULT
NiContextProcessInertia(
    _Inout_ PNI_CONTEXT Context,
    _In_ ULONG Time)
{
    HRESULT Status = NiEngineTimer(&Context->Engine, Time);

    if (SUCCEEDED(Status))
        NiCleanupOnInteractionEnd(Context, TRUE);
    return Status;
}

HRESULT
WINAPI
ProcessInertiaInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);

    if (!Context)
        return E_HANDLE;
    if (Context->InCallback)
        return NI_E_REENTRANCY;
    return NiContextProcessInertia(Context, NiNow(Context));
}

HRESULT
WINAPI
ProcessInertiaWithTimeInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ UINT64 Microseconds)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);

    if (!Context)
        return E_HANDLE;
    if (Context->InCallback)
        return NI_E_REENTRANCY;
    return NiContextProcessInertia(Context, (ULONG)(Microseconds / 1000));
}

HRESULT
WINAPI
GetStateInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_opt_ const POINTER_INFO *PointerInfo,
    _Out_ INTERACTION_STATE *State)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);
    ULONG Deadline;
    HRESULT Status;

    if (!Context)
        return E_HANDLE;
    if (!State)
        return E_POINTER;

    Status = NiEngineGetState(&Context->Engine, State, &Deadline);
    if (FAILED(Status))
        return Status;

    if (PointerInfo && *State == INTERACTION_STATE_POSSIBLE_DOUBLE_TAP &&
        NiTimeOrder(Deadline, NiPacketTime(Context, PointerInfo)) < 0)
    {
        *State = INTERACTION_STATE_IDLE;
    }
    return S_OK;
}

HRESULT
WINAPI
AddPointerInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ UINT32 PointerId)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);
    ULONG Position;
    UINT32 *Grown;
    ULONG Capacity;

    if (!Context)
        return E_HANDLE;
    if (Context->InCallback)
        return NI_E_REENTRANCY;
    if (NiFindAllowed(Context, PointerId, &Position))
        return E_INVALIDARG;

    if (Context->AllowedCount == Context->AllowedCapacity)
    {
        Capacity = max(Context->AllowedCapacity * 2, 8);
        Grown = NiAlloc(Capacity * sizeof(*Grown));
        if (!Grown)
            return E_OUTOFMEMORY;
        if (Context->Allowed)
        {
            CopyMemory(Grown, Context->Allowed, Context->AllowedCount * sizeof(*Grown));
            NiFree(Context->Allowed);
        }
        Context->Allowed = Grown;
        Context->AllowedCapacity = Capacity;
    }

    MoveMemory(&Context->Allowed[Position + 1],
               &Context->Allowed[Position],
               (Context->AllowedCount - Position) * sizeof(Context->Allowed[0]));
    Context->Allowed[Position] = PointerId;
    Context->AllowedCount++;
    return S_OK;
}

HRESULT
WINAPI
RemovePointerInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ UINT32 PointerId)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);
    ULONG Position;

    if (!Context)
        return E_HANDLE;
    if (Context->InCallback)
        return NI_E_REENTRANCY;
    if (!NiFindAllowed(Context, PointerId, &Position))
        return E_INVALIDARG;

    MoveMemory(&Context->Allowed[Position],
               &Context->Allowed[Position + 1],
               (Context->AllowedCount - Position - 1) * sizeof(Context->Allowed[0]));
    Context->AllowedCount -= 1;
    return S_OK;
}

HRESULT
WINAPI
ProcessPointerFramesInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ UINT32 EntriesCount,
    _In_ UINT32 PointerCount,
    _In_reads_(EntriesCount * PointerCount) const POINTER_INFO *PointerInfo)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);
    NI_PACKETS Packets;

    if (!Context)
        return E_HANDLE;
    if (!PointerInfo)
        return E_INVALIDARG;

    Packets.Typed = FALSE;
    Packets.Base = PointerInfo;
    return NiProcessPointerFrames(Context, EntriesCount, PointerCount, &Packets);
}

HRESULT
WINAPI
ProcessPointerFramesInteractionContext2(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ UINT32 EntriesCount,
    _In_ UINT32 PointerCount,
    _In_reads_(EntriesCount * PointerCount) const NI_POINTER_TYPE_INFO *PointerTypeInfo)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);
    NI_PACKETS Packets;

    if (!Context)
        return E_HANDLE;
    if (!PointerTypeInfo)
        return E_INVALIDARG;

    Packets.Typed = TRUE;
    Packets.Base = PointerTypeInfo;
    return NiProcessPointerFrames(Context, EntriesCount, PointerCount, &Packets);
}

HRESULT
WINAPI
BufferPointerPacketsInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ UINT32 EntriesCount,
    _In_reads_(EntriesCount) const POINTER_INFO *PointerInfo)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);
    NI_PACKETS Packets;

    if (!Context)
        return E_HANDLE;
    if (!PointerInfo)
        return E_INVALIDARG;

    Packets.Typed = FALSE;
    Packets.Base = PointerInfo;
    return NiBufferPackets(Context, EntriesCount, &Packets);
}

HRESULT
WINAPI
BufferPointerPacketsInteractionContext2(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ UINT32 EntriesCount,
    _In_reads_(EntriesCount) const NI_POINTER_TYPE_INFO *PointerTypeInfo)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);
    NI_PACKETS Packets;

    if (!Context)
        return E_HANDLE;
    if (!PointerTypeInfo)
        return E_INVALIDARG;

    Packets.Typed = TRUE;
    Packets.Base = PointerTypeInfo;
    return NiBufferPackets(Context, EntriesCount, &Packets);
}

HRESULT
WINAPI
ProcessBufferedPacketsInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);

    if (!Context)
        return E_HANDLE;
    if (Context->InCallback)
        return NI_E_REENTRANCY;
    return NiProcessBuffer(Context);
}

/* Private exports used by the platform. */

HRESULT
WINAPI
GetInertiaEndInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _Out_opt_ MANIPULATION_TRANSFORM *Remaining,
    _Out_opt_ UINT32 *TranslationTime,
    _Out_opt_ UINT32 *RotationTime,
    _Out_opt_ UINT32 *ExpansionTime)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);
    NI_OUTPUT Converted;
    HRESULT Status;

    if (!Context)
        return E_HANDLE;
    if (!NiInInertia(Context))
        return NI_E_ILLEGAL_STATE;

    ZeroMemory(&Converted, sizeof(Converted));
    Status = NiEngineGetInertiaEnd(&Context->Engine, &Converted.Cumulative, TranslationTime, RotationTime, ExpansionTime);
    if (FAILED(Status))
        return Status;

    if (Context->Units == NI_UNITS_SCREEN && NiDeviceUsable(&Context->Device))
    {
        Converted.X = (FLOAT)Context->Device.DeviceRect.left;
        Converted.Y = (FLOAT)Context->Device.DeviceRect.top;
        NiTransformOutput(&Context->Device, &Converted);
    }

    if (Remaining)
        *Remaining = Converted.Cumulative;
    return S_OK;
}

HRESULT
WINAPI
SetInertiaInitialTimeInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ UINT64 Microseconds)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);

    if (!Context)
        return E_HANDLE;
    if (!NiInInertia(Context))
        return NI_E_ILLEGAL_STATE;
    return NiEngineSetInertiaInitialTime(&Context->Engine, (ULONG)(Microseconds / 1000));
}

/**
 * @brief Maps an output between a device rectangle and a display rectangle, as the context does for screen units.
 */
HRESULT
WINAPI
TransformOutputInteractionContext(
    _In_ const RECT *DeviceRect,
    _In_ const RECT *DisplayRect,
    _In_ const INTERACTION_CONTEXT_OUTPUT *Input,
    _Out_ INTERACTION_CONTEXT_OUTPUT *Output)
{
    NI_DEVICE Device;
    NI_OUTPUT Local;

    if (!DeviceRect || !DisplayRect || !Input || !Output)
        return E_POINTER;

    ZeroMemory(&Device, sizeof(Device));
    Device.DeviceRect = *DeviceRect;
    Device.DisplayRect = *DisplayRect;
    if (!NiDeviceUsable(&Device))
        return E_INVALIDARG;

    *Output = *Input;
    if (Input->interactionId != INTERACTION_ID_MANIPULATION)
    {
        Output->x = (Input->x - (FLOAT)DeviceRect->left) * NiDisplayWidth(&Device) / NiDeviceWidth(&Device) +
                    (FLOAT)DisplayRect->left;
        Output->y = (Input->y - (FLOAT)DeviceRect->top) * NiDisplayHeight(&Device) / NiDeviceHeight(&Device) +
                    (FLOAT)DisplayRect->top;
        return S_OK;
    }

    ZeroMemory(&Local, sizeof(Local));
    Local.X = Input->x;
    Local.Y = Input->y;
    Local.Delta = Input->arguments.manipulation.delta;
    Local.Cumulative = Input->arguments.manipulation.cumulative;
    Local.Velocity = Input->arguments.manipulation.velocity;
    NiTransformOutput(&Device, &Local);
    Output->x = Local.X;
    Output->y = Local.Y;
    Output->arguments.manipulation.delta = Local.Delta;
    Output->arguments.manipulation.cumulative = Local.Cumulative;
    Output->arguments.manipulation.velocity = Local.Velocity;
    return S_OK;
}

/**
 * @brief Predicts where the current manipulation will be when the next frame shows.
 * @param Frequency Counts per second of the three timestamps.
 * @param InputTime Timestamp of the input the outputs were produced from.
 * @param FrameTime Timestamp of the previous frame.
 * @param Now Timestamp the prediction is made for.
 *
 * Only valid from inside the output callback.
 */
HRESULT
WINAPI
OutputPredictionInteractionContext(
    _In_ HINTERACTIONCONTEXT InteractionContext,
    _In_ UINT64 Frequency,
    _In_ UINT64 InputTime,
    _In_ UINT64 FrameTime,
    _In_ UINT64 Now,
    _Out_ MANIPULATION_TRANSFORM *Transform)
{
    PNI_CONTEXT Context = NiFromHandle(InteractionContext);
    const NI_DEVICE *Device;
    MANIPULATION_TRANSFORM Predicted;
    FLOAT ScaleX;
    FLOAT ScaleY;
    HRESULT Status;

    if (!Context)
        return E_HANDLE;
    if (!Transform)
        return E_POINTER;
    if (!Frequency || Now < InputTime || Now < FrameTime)
        return E_INVALIDARG;
    if (!Context->InCallback && !Context->InInput)
        return NI_E_ILLEGAL_STATE;

    Status = NiEngineOutputPrediction(&Context->Engine,
                                      (ULONG)(1000 * (Now - InputTime) / Frequency),
                                      (ULONG)(1000 * (Now - FrameTime) / Frequency),
                                      &Predicted);
    if (FAILED(Status))
        return Status;

    if (Context->Units != NI_UNITS_SCREEN)
    {
        *Transform = Predicted;
        return S_OK;
    }

    Device = &Context->Device;
    if (!NiDeviceUsable(Device))
        return E_UNEXPECTED;

    ScaleX = NiDisplayWidth(Device) / NiDeviceWidth(Device);
    ScaleY = NiDisplayHeight(Device) / NiDeviceHeight(Device);
    Transform->translationX = Predicted.translationX * ScaleX;
    Transform->translationY = Predicted.translationY * ScaleY;
    Transform->scale = Predicted.scale;
    Transform->expansion = (Predicted.expansion * ScaleY + Predicted.expansion * ScaleX) * 0.5f;
    Transform->rotation = Predicted.rotation;
    return S_OK;
}

/** @brief Downlevel input configuration is accepted and ignored. */
HRESULT
WINAPI
ConfigureDownlevelInput(
    _In_opt_ PVOID Configuration)
{
    UNREFERENCED_PARAMETER(Configuration);
    return S_OK;
}

/** @brief Default pointer message handling is left to the window procedure. */
LRESULT
WINAPI
DefaultInputHandler(
    _In_ HWND Window,
    _In_ UINT Message,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam)
{
    UNREFERENCED_PARAMETER(Window);
    UNREFERENCED_PARAMETER(Message);
    UNREFERENCED_PARAMETER(WParam);
    UNREFERENCED_PARAMETER(LParam);
    return 0;
}
