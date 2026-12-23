/*
 * PROJECT:     ReactOS Interaction Context Engine
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Manipulation tracking, inertia and the animated mouse wheel
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "ninput.h"

#define NI_EPSILON               2.220446049250313e-16
#define NI_TWO_PI                6.283185307179586
#define NI_RAILS_RADIUS          270.0f
#define NI_RAILS_HALF_ANGLE      0.3926991f
#define NI_HISTORY_MAX_AGE       250
#define NI_HISTORY_SHORT_AGE     100
#define NI_HISTORY_KEEP          5
#define NI_FRAME_INTERVAL        50
#define NI_ROTATION_DECEL        1.5e-5
#define NI_EXPANSION_MIN_RADIUS  1.0
#define NI_WHEEL_DURATION        250
#define NI_WHEEL_NOTCH           120.0f

#define NI_RAILS_UNDECIDED       0
#define NI_RAILS_FREE            1
#define NI_RAILS_HORIZONTAL      2
#define NI_RAILS_VERTICAL        3

static
FLOAT
NiLength(
    _In_ FLOAT X,
    _In_ FLOAT Y)
{
    return sqrtf(X * X + Y * Y);
}

/** @brief Signed angle that turns the first vector onto the second, positive clockwise on screen. */
static
double
NiTurn(
    _In_ FLOAT FromX,
    _In_ FLOAT FromY,
    _In_ FLOAT ToX,
    _In_ FLOAT ToY)
{
    double Angle;

    if ((FromX == 0.0f && FromY == 0.0f) || (ToX == 0.0f && ToY == 0.0f))
        return 0.0;

    Angle = (double)atan2f(ToY, ToX) - (double)atan2f(FromY, FromX);
    if (Angle > NI_PI)
        Angle -= NI_TWO_PI;
    if (Angle < -NI_PI)
        Angle += NI_TWO_PI;
    return Angle;
}

static
NI_MANIP_SAMPLE *
NiSampleAt(
    _In_ PNI_MANIP Manip,
    _In_ ULONG Index)
{
    return &Manip->History[(Manip->HistoryHead + Index) % NI_MANIP_HISTORY];
}

static
VOID
NiHistoryDropOldest(
    _Inout_ PNI_MANIP Manip)
{
    Manip->HistoryHead = (Manip->HistoryHead + 1) % NI_MANIP_HISTORY;
    Manip->HistoryCount -= 1;
}

/** @brief Ages out old samples and collapses exact repeats, keeping the history short and recent. */
static
VOID
NiHistoryPrune(
    _Inout_ PNI_MANIP Manip,
    _In_ ULONG Now)
{
    NI_MANIP_SAMPLE Kept[NI_MANIP_HISTORY];
    ULONG KeptCount = 0;
    ULONG Index;

    while (Manip->HistoryCount && (LONG)(Now - NiSampleAt(Manip, 0)->Time) > NI_HISTORY_MAX_AGE)
        NiHistoryDropOldest(Manip);

    if (Manip->HistoryCount > NI_HISTORY_KEEP)
    {
        for (Index = 0; Index < Manip->HistoryCount; Index++)
        {
            NI_MANIP_SAMPLE *Sample = NiSampleAt(Manip, Index);

            if (Index + 1 < Manip->HistoryCount &&
                !memcmp(Sample, NiSampleAt(Manip, Index + 1), sizeof(*Sample)))
            {
                continue;
            }

            Kept[KeptCount] = *Sample;
            KeptCount++;
        }

        Manip->HistoryHead = 0;
        Manip->HistoryCount = KeptCount;
        CopyMemory(Manip->History, Kept, KeptCount * sizeof(Kept[0]));
    }

    while (Manip->HistoryCount > NI_HISTORY_KEEP &&
           (LONG)(Now - NiSampleAt(Manip, 0)->Time) > NI_HISTORY_SHORT_AGE)
    {
        NiHistoryDropOldest(Manip);
    }
}

static
VOID
NiHistoryPush(
    _Inout_ PNI_MANIP Manip,
    _In_ const FLOAT *Values,
    _In_ ULONG Time)
{
    NI_MANIP_SAMPLE *Slot;
    ULONG Index;

    if (!Manip->HistoryCount)
    {
        Slot = NiSampleAt(Manip, 0);
        ZeroMemory(Slot, sizeof(*Slot));
        Slot->Time = Manip->LastTime;
        Manip->HistoryCount = 1;
    }

    if (Manip->HistoryCount >= NI_MANIP_HISTORY)
        NiHistoryPrune(Manip, Time);

    for (Index = Manip->HistoryCount; Index > 0; Index -= 1)
    {
        Slot = NiSampleAt(Manip, Index - 1);
        if ((LONG)(Slot->Time - Manip->LastQueued) > 0)
            Slot->Time = Manip->LastQueued;
    }

    if (Manip->HistoryCount >= NI_MANIP_HISTORY)
        NiHistoryDropOldest(Manip);

    Slot = NiSampleAt(Manip, Manip->HistoryCount);
    CopyMemory(Slot->Value, Values, sizeof(Slot->Value));
    Slot->Time = Time;
    Manip->HistoryCount += 1;

    if (Manip->HistoryCount > 1 &&
        (LONG)(Time - Manip->LastQueued) > 0 &&
        Time - Manip->LastQueued < Manip->MinInterval)
    {
        Manip->MinInterval = Time - Manip->LastQueued;
    }
    Manip->LastQueued = Time;
}

/**
 * @brief Linearly weighted moving average of the recent per frame deltas, newest weighted most.
 *
 * Samples sharing a timestamp are spread evenly up to the next distinct timestamp.
 */
static
VOID
NiManipVelocity(
    _Inout_ PNI_MANIP Manip,
    _Out_ MANIPULATION_VELOCITY *Velocity)
{
    double Sum[4] = { 0.0, 0.0, 0.0, 0.0 };
    ULONG Weight = 1;
    ULONG Previous = 0;
    ULONG Index;
    ULONG Next;
    ULONG Scan;
    ULONG Step;
    ULONG Elapsed;
    FLOAT Reference;
    FLOAT Turn;
    FLOAT Factor;
    double Scale;
    NI_MANIP_SAMPLE *Sample;

    ZeroMemory(Velocity, sizeof(*Velocity));
    NiHistoryPrune(Manip, Manip->LastTime);
    if (Manip->HistoryCount <= 1)
        return;

    Reference = NiSampleAt(Manip, 0)->Value[3];
    for (Index = 0; Index < Manip->HistoryCount; Index++)
    {
        Sample = NiSampleAt(Manip, Index);
        Turn = Sample->Value[3];
        if (fabsf(Reference - Turn) > fabsf(Reference - (Turn + (FLOAT)NI_TWO_PI)))
            Turn += (FLOAT)NI_TWO_PI;
        else if (fabsf(Reference - Turn) > fabsf(Reference - (Turn - (FLOAT)NI_TWO_PI)))
            Turn -= (FLOAT)NI_TWO_PI;

        if (Index == 0)
        {
            Previous = Sample->Time;
            continue;
        }

        Elapsed = Sample->Time - Previous;
        if (!Elapsed)
        {
            for (Scan = Index + 1; Scan < Manip->HistoryCount; Scan++)
            {
                if (NiSampleAt(Manip, Scan)->Time != Previous)
                    break;
            }

            Next = (Scan < Manip->HistoryCount) ? NiSampleAt(Manip, Scan)->Time : Previous + Manip->MinInterval;
            Step = (Next - Previous) / (Scan - Index + 1);
            if (!Step)
                continue;

            for (Next = Index; Next < Scan; Next++)
                NiSampleAt(Manip, Next)->Time = Previous + Step * (Next - Index + 1);
            Elapsed = Step;
        }

        Factor = (FLOAT)Weight / (FLOAT)Elapsed;
        Sum[0] += Sample->Value[0] * Factor;
        Sum[1] += Sample->Value[1] * Factor;
        Sum[2] += Sample->Value[2] * Factor;
        Sum[3] += Turn * Factor;
        Previous = Sample->Time;
        Weight++;
    }

    if (Weight <= 1)
        return;

    Scale = 2.0 / ((double)Weight * (double)(Weight - 1));
    Velocity->velocityX = (FLOAT)(Sum[0] * Scale);
    Velocity->velocityY = (FLOAT)(Sum[1] * Scale);
    Velocity->velocityExpansion = (FLOAT)(Sum[2] * Scale);
    Velocity->velocityAngular = (FLOAT)(Sum[3] * Scale);
}

static
BOOLEAN
NiManipPinned(
    _In_ const NI_MANIP *Manip)
{
    return !(Manip->Axes & (NI_AXIS_TX | NI_AXIS_TY)) && Manip->PivotRadius >= 0.0f;
}

static
VOID
NiManipCentroid(
    _In_ const NI_MANIP *Manip,
    _Out_ FLOAT *X,
    _Out_ FLOAT *Y)
{
    FLOAT SumX = 0.0f;
    FLOAT SumY = 0.0f;
    ULONG Index;

    for (Index = 0; Index < Manip->ContactCount; Index++)
    {
        SumX += Manip->Contacts[Index].X;
        SumY += Manip->Contacts[Index].Y;
    }

    *X = Manip->ContactCount ? SumX / (FLOAT)Manip->ContactCount : 0.0f;
    *Y = Manip->ContactCount ? SumY / (FLOAT)Manip->ContactCount : 0.0f;
}

/** @brief Re-anchors every contact against the current centroid so joins and lifts cause no jump. */
static
VOID
NiManipRebase(
    _Inout_ PNI_MANIP Manip)
{
    ULONG Index;
    BOOLEAN Pinned = NiManipPinned(Manip);

    NiManipCentroid(Manip, &Manip->CenterX, &Manip->CenterY);
    for (Index = 0; Index < Manip->ContactCount; Index++)
    {
        NI_MANIP_CONTACT *Contact = &Manip->Contacts[Index];

        Contact->CenterVecX = Contact->X - Manip->CenterX;
        Contact->CenterVecY = Contact->Y - Manip->CenterY;
        Contact->PivotVecX = Pinned ? Contact->X - Manip->PivotX : 0.0f;
        Contact->PivotVecY = Pinned ? Contact->Y - Manip->PivotY : 0.0f;
    }
}

static
LONG
NiManipFind(
    _In_ const NI_MANIP *Manip,
    _In_ UINT32 Id)
{
    ULONG Index;

    for (Index = 0; Index < Manip->ContactCount; Index++)
    {
        if (Manip->Contacts[Index].Id == Id)
            return (LONG)Index;
    }
    return -1;
}

/** @brief Folds one complete frame of contact motion into the running transform. */
static
VOID
NiManipFrame(
    _Inout_ PNI_MANIP Manip,
    _In_ ULONG Time)
{
    FLOAT CenterX;
    FLOAT CenterY;
    FLOAT Values[4];
    FLOAT Scale = 1.0f;
    FLOAT Expansion = 0.0f;
    double Rotation = 0.0;
    BOOLEAN Pinned = NiManipPinned(Manip);
    ULONG Index;

    NiManipCentroid(Manip, &CenterX, &CenterY);

    if (Manip->ContactCount == 1 && (Manip->Axes & NI_AXIS_ROTATE) && Manip->PivotRadius >= 0.0f)
    {
        FLOAT FromX = Manip->CenterX - Manip->PivotX;
        FLOAT FromY = Manip->CenterY - Manip->PivotY;
        double Factor = 1.0;

        if (!Pinned && Manip->PivotRadius >= 1.0f)
        {
            Factor = pow(NiLength(FromX, FromY) / Manip->PivotRadius, 4.0);
            if (Factor > 1.0)
                Factor = 1.0;
        }

        Rotation = NiTurn(FromX, FromY, CenterX - Manip->PivotX, CenterY - Manip->PivotY) * Factor;
    }
    else if (Manip->ContactCount >= 2 && (Manip->Axes & (NI_AXIS_SCALE | NI_AXIS_ROTATE)))
    {
        double TurnSum = 0.0;
        FLOAT OldSum = 0.0f;
        FLOAT NewSum = 0.0f;
        ULONG Turns = 0;
        ULONG Scales = 0;

        for (Index = 0; Index < Manip->ContactCount; Index++)
        {
            NI_MANIP_CONTACT *Contact = &Manip->Contacts[Index];
            FLOAT NewX = Contact->X - CenterX;
            FLOAT NewY = Contact->Y - CenterY;
            FLOAT OldLength = NiLength(Contact->CenterVecX, Contact->CenterVecY);
            FLOAT NewLength = NiLength(NewX, NewY);
            FLOAT PivotX = Contact->X - Manip->PivotX;
            FLOAT PivotY = Contact->Y - Manip->PivotY;

            if (OldLength >= Manip->MinRadius && NewLength >= Manip->MinRadius)
            {
                OldSum += OldLength;
                NewSum += NewLength;
                if (Manip->Axes & NI_AXIS_ROTATE)
                {
                    double Turn = Pinned ?
                        NiTurn(Contact->PivotVecX, Contact->PivotVecY, PivotX, PivotY) :
                        NiTurn(Contact->CenterVecX, Contact->CenterVecY, NewX, NewY);

                    if (!_isnan(Turn))
                        TurnSum += Turn;
                    Turns++;
                }
                if (Manip->Axes & NI_AXIS_SCALE)
                    Scales++;
            }

            Contact->CenterVecX = NewX;
            Contact->CenterVecY = NewY;
            if (Pinned)
            {
                Contact->PivotVecX = PivotX;
                Contact->PivotVecY = PivotY;
            }
        }

        if (Turns)
        {
            Rotation = TurnSum / (double)Turns;
            Manip->LastRadius = NewSum / (FLOAT)Turns;
        }

        if (Scales && OldSum > 0.0f)
        {
            Scale = NewSum / OldSum;
            Expansion = (NewSum - OldSum) / (FLOAT)Scales;
            Manip->LastRadius = NewSum / (FLOAT)Scales;
        }
    }

    Values[0] = (Manip->Axes & NI_AXIS_TX) ? CenterX - Manip->CenterX : 0.0f;
    Values[1] = (Manip->Axes & NI_AXIS_TY) ? CenterY - Manip->CenterY : 0.0f;
    Values[2] = Expansion;
    Values[3] = (FLOAT)Rotation;
    NiHistoryPush(Manip, Values, Time);

    Manip->CumX += Values[0];
    Manip->CumY += Values[1];
    Manip->CumScale *= Scale;
    Manip->CumExpansion += Expansion;
    Manip->CumRotation += Values[3];
    Manip->CenterX = CenterX;
    Manip->CenterY = CenterY;
    Manip->LastTime = Time;
}

static
BOOLEAN
NiManipActive(
    _In_ const NI_MANIP *Manip)
{
    return Manip->Allowed && !Manip->BelowThreshold;
}

static
VOID
NiManipDecideRails(
    _Inout_ PNI_MANIP Manip)
{
    FLOAT DeltaX = Manip->CenterX - Manip->RailsOriginX;
    FLOAT DeltaY = Manip->CenterY - Manip->RailsOriginY;
    FLOAT Angle;
    FLOAT Half;

    if (DeltaX * DeltaX + DeltaY * DeltaY < NI_RAILS_RADIUS * NI_RAILS_RADIUS)
        return;

    Angle = fabsf(atan2f(DeltaY, DeltaX));
    if (Angle > (FLOAT)(NI_PI / 2.0))
        Angle = (FLOAT)NI_PI - Angle;

    if (!Manip->RailsForced)
        Half = NI_RAILS_HALF_ANGLE;
    else if (Manip->RailsX && Manip->RailsY)
        Half = (FLOAT)(NI_PI / 4.0);
    else
        Half = (FLOAT)(NI_PI / 2.0);

    if (Manip->RailsX && Half >= Angle)
        Manip->RailsState = NI_RAILS_HORIZONTAL;
    else if (Manip->RailsY && Angle >= (FLOAT)(NI_PI / 2.0) - Half)
        Manip->RailsState = NI_RAILS_VERTICAL;
    else
        Manip->RailsState = NI_RAILS_FREE;

    /* The locked axis returns to the origin unless exact mode keeps what was already moved. */
    Manip->LockedX = Manip->Exact ? Manip->CumX : 0.0f;
    Manip->LockedY = Manip->Exact ? Manip->CumY : 0.0f;
}

/** @brief Builds the reported result for the current state, applying rails and the start dead zone. */
static
BOOLEAN
NiManipReport(
    _Inout_ PNI_MANIP Manip,
    _In_ ULONG Phase,
    _In_ FLOAT X,
    _In_ FLOAT Y)
{
    PNI_MANIP_RESULT Result = &Manip->Result;
    MANIPULATION_TRANSFORM Cumulative;
    MANIPULATION_TRANSFORM Previous = Result->Cumulative;
    MANIPULATION_VELOCITY Velocity;

    if (!NiManipActive(Manip))
        return FALSE;

    if (Phase == NI_PHASE_COMPLETED && Manip->FirstReport)
        return FALSE;

    if (Manip->RailsState == NI_RAILS_UNDECIDED)
        NiManipDecideRails(Manip);

    Cumulative.translationX = Manip->CumX;
    Cumulative.translationY = Manip->CumY;
    Cumulative.scale = Manip->CumScale;
    Cumulative.expansion = Manip->CumExpansion;
    Cumulative.rotation = Manip->CumRotation;

    if (Manip->RailsState == NI_RAILS_HORIZONTAL)
    {
        Cumulative.translationY = Manip->LockedY;
        Y = Manip->RailsOriginY;
    }
    else if (Manip->RailsState == NI_RAILS_VERTICAL)
    {
        Cumulative.translationX = Manip->LockedX;
        X = Manip->RailsOriginX;
    }

    NiManipVelocity(Manip, &Velocity);
    if (Manip->RailsState == NI_RAILS_HORIZONTAL)
        Velocity.velocityY = 0.0f;
    else if (Manip->RailsState == NI_RAILS_VERTICAL)
        Velocity.velocityX = 0.0f;

    if (Manip->FirstReport)
    {
        FLOAT Length = NiLength(Cumulative.translationX, Cumulative.translationY);

        if (Length >= Manip->StartThreshold && Length > 0.0f)
        {
            Manip->DeadX = Cumulative.translationX * Manip->StartThreshold / Length;
            Manip->DeadY = Cumulative.translationY * Manip->StartThreshold / Length;
        }
        else
        {
            Manip->DeadX = Cumulative.translationX;
            Manip->DeadY = Cumulative.translationY;
        }

        Cumulative.translationX -= Manip->DeadX;
        Cumulative.translationY -= Manip->DeadY;
        Result->Delta = Cumulative;
        Phase = NI_PHASE_STARTED;
        Manip->FirstReport = FALSE;
    }
    else
    {
        Cumulative.translationX -= Manip->DeadX;
        Cumulative.translationY -= Manip->DeadY;
        Result->Delta.translationX = Cumulative.translationX - Previous.translationX;
        Result->Delta.translationY = Cumulative.translationY - Previous.translationY;
        Result->Delta.scale = (Previous.scale != 0.0f) ? Cumulative.scale / Previous.scale : 1.0f;
        Result->Delta.expansion = Cumulative.expansion - Previous.expansion;
        Result->Delta.rotation = Cumulative.rotation - Previous.rotation;
    }

    Result->Phase = Phase;
    Result->X = X;
    Result->Y = Y;
    Result->Cumulative = Cumulative;
    Result->Velocity = Velocity;
    if (Manip->RailsState == NI_RAILS_UNDECIDED)
        Result->Rails = MANIPULATION_RAILS_STATE_UNDECIDED;
    else if (Manip->RailsState == NI_RAILS_FREE)
        Result->Rails = MANIPULATION_RAILS_STATE_FREE;
    else
        Result->Rails = MANIPULATION_RAILS_STATE_RAILED;

    Manip->Reported = TRUE;
    return TRUE;
}

/**
 * @brief Clears the tracker for a new interaction.
 * @param StartThreshold Distance a contact must travel before output begins.
 * @param MinRadius Smallest contact distance from the centroid that counts toward scale and rotation.
 */
VOID
NiManipReset(
    _Out_ PNI_MANIP Manip,
    _In_ FLOAT StartThreshold,
    _In_ FLOAT MinRadius)
{
    ULONG Axes = Manip->Axes;
    BOOLEAN RailsX = Manip->RailsX;
    BOOLEAN RailsY = Manip->RailsY;
    BOOLEAN RailsMulti = Manip->RailsMulti;
    BOOLEAN RailsForced = Manip->RailsForced;
    BOOLEAN Exact = Manip->Exact;
    BOOLEAN MultiPan = Manip->MultiPan;

    ZeroMemory(Manip, sizeof(*Manip));
    Manip->Axes = Axes;
    Manip->RailsX = RailsX;
    Manip->RailsY = RailsY;
    Manip->RailsMulti = RailsMulti;
    Manip->RailsForced = RailsForced;
    Manip->Exact = Exact;
    Manip->MultiPan = MultiPan;
    Manip->MinInterval = NI_FRAME_INTERVAL;
    Manip->CumScale = 1.0f;
    Manip->PivotRadius = -1.0f;
    Manip->StartThreshold = StartThreshold;
    Manip->MinRadius = MinRadius;
    Manip->BelowThreshold = TRUE;
    Manip->Result.Cumulative.scale = 1.0f;
    Manip->Result.Delta.scale = 1.0f;
}

/**
 * @brief Applies the public manipulation configuration bits to the tracker.
 */
VOID
NiManipConfigure(
    _Inout_ PNI_MANIP Manip,
    _In_ ULONG Manipulation)
{
    Manip->Axes = 0;
    if (Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_X)
        Manip->Axes |= NI_AXIS_TX;
    if (Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_Y)
        Manip->Axes |= NI_AXIS_TY;
    if (Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_SCALING)
        Manip->Axes |= NI_AXIS_SCALE;
    if (Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_ROTATION)
        Manip->Axes |= NI_AXIS_ROTATE;

    Manip->RailsX = (Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_RAILS_X) != 0;
    Manip->RailsY = (Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_RAILS_Y) != 0;
    Manip->Exact = (Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_EXACT) != 0;
    Manip->MultiPan = (Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_MULTIPLE_FINGER_PANNING) != 0;
    Manip->RailsMulti = Manip->MultiPan && !Manip->Exact;
    Manip->RailsForced = (Manipulation & 0x80000000) != 0;
}

/**
 * @brief Sets the pivot used for single contact rotation. A negative radius disables it.
 */
VOID
NiManipSetPivot(
    _Inout_ PNI_MANIP Manip,
    _In_ FLOAT X,
    _In_ FLOAT Y,
    _In_ FLOAT Radius)
{
    Manip->PivotRadius = Radius;
    Manip->PivotX = X;
    Manip->PivotY = Y;
}

BOOLEAN
NiManipContactDown(
    _Inout_ PNI_MANIP Manip,
    _In_ UINT32 Id,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ ULONG Time,
    _In_ BOOLEAN Allowed)
{
    NI_MANIP_CONTACT *Contact;
    LONG Index;

    if (Allowed)
        Manip->Allowed = TRUE;

    if (!Manip->Started)
    {
        Manip->HistoryCount = 0;
        Manip->HistoryHead = 0;
        Manip->MinInterval = NI_FRAME_INTERVAL;
        Manip->CumX = Manip->CumY = 0.0f;
        Manip->CumScale = 1.0f;
        Manip->CumExpansion = Manip->CumRotation = 0.0f;
        Manip->LastTime = Time;
        Manip->LastQueued = Time;
    }

    Index = NiManipFind(Manip, Id);
    if (Index < 0)
    {
        if (Manip->ContactCount >= NI_MANIP_MAX_CONTACTS)
            return FALSE;
        Index = (LONG)Manip->ContactCount;
        Manip->ContactCount += 1;
    }

    Contact = &Manip->Contacts[Index];
    ZeroMemory(Contact, sizeof(*Contact));
    Contact->Id = Id;
    Contact->DownX = Contact->X = (FLOAT)X;
    Contact->DownY = Contact->Y = (FLOAT)Y;

    NiManipRebase(Manip);
    Manip->LastTime = Time;

    if (!Manip->Started)
    {
        Manip->Started = TRUE;
        Manip->FirstReport = TRUE;
        Manip->RailsState = NI_RAILS_FREE;
        Manip->LockedX = Manip->LockedY = 0.0f;
        if ((Manip->RailsMulti || Manip->ContactCount <= 1) && (Manip->RailsX || Manip->RailsY))
        {
            Manip->RailsState = NI_RAILS_UNDECIDED;
            Manip->RailsOriginX = Manip->CenterX;
            Manip->RailsOriginY = Manip->CenterY;
        }
    }

    return FALSE;
}

BOOLEAN
NiManipContactMove(
    _Inout_ PNI_MANIP Manip,
    _In_ UINT32 Id,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ ULONG Time,
    _In_ BOOLEAN Allowed)
{
    NI_MANIP_CONTACT *Contact;
    LONG Index = NiManipFind(Manip, Id);
    BOOLEAN WasMoved;
    BOOLEAN Complete = TRUE;
    FLOAT PreviousX = Manip->CenterX;
    FLOAT PreviousY = Manip->CenterY;
    ULONG Scan;

    if (Allowed)
        Manip->Allowed = TRUE;

    if (Index < 0)
        return FALSE;

    Contact = &Manip->Contacts[Index];
    if (Manip->BelowThreshold &&
        NiLength(Contact->DownX - (FLOAT)X, Contact->DownY - (FLOAT)Y) > Manip->StartThreshold)
    {
        Manip->BelowThreshold = FALSE;
    }

    Contact->X = (FLOAT)X;
    Contact->Y = (FLOAT)Y;
    WasMoved = Contact->Moved;
    Contact->Moved = TRUE;

    if (!WasMoved)
    {
        for (Scan = 0; Scan < Manip->ContactCount; Scan++)
        {
            if (!Manip->Contacts[Scan].Moved)
            {
                Complete = FALSE;
                break;
            }
        }
    }

    if (!Complete)
        return FALSE;

    for (Scan = 0; Scan < Manip->ContactCount; Scan++)
        Manip->Contacts[Scan].Moved = FALSE;

    NiManipFrame(Manip, Time);
    return NiManipReport(Manip, NI_PHASE_DELTA, PreviousX, PreviousY);
}

BOOLEAN
NiManipContactUp(
    _Inout_ PNI_MANIP Manip,
    _In_ UINT32 Id,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ ULONG Time,
    _In_ BOOLEAN Allowed)
{
    LONG Index = NiManipFind(Manip, Id);
    BOOLEAN Reported = FALSE;

    UNREFERENCED_PARAMETER(X);
    UNREFERENCED_PARAMETER(Y);

    if (Allowed)
        Manip->Allowed = TRUE;

    if (Index < 0)
        return FALSE;

    if ((ULONG)Index + 1 < Manip->ContactCount)
    {
        MoveMemory(&Manip->Contacts[Index],
                   &Manip->Contacts[Index + 1],
                   (Manip->ContactCount - Index - 1) * sizeof(Manip->Contacts[0]));
    }
    Manip->ContactCount -= 1;

    if ((LONG)(Time - Manip->LastTime) > 0)
        Manip->LastTime = Time;

    if (!Manip->ContactCount)
    {
        if (Manip->Started)
            Reported = NiManipReport(Manip, NI_PHASE_COMPLETED, Manip->CenterX, Manip->CenterY);
        Manip->Started = FALSE;
        return Reported;
    }

    NiManipRebase(Manip);
    return FALSE;
}

/**
 * @brief Ends the manipulation as if every contact lifted.
 */
BOOLEAN
NiManipStop(
    _Inout_ PNI_MANIP Manip,
    _In_ ULONG Time)
{
    BOOLEAN Reported = FALSE;

    if (Manip->Started)
    {
        if ((LONG)(Time - Manip->LastTime) > 0)
            Manip->LastTime = Time;
        Reported = NiManipReport(Manip, NI_PHASE_COMPLETED, Manip->CenterX, Manip->CenterY);
    }

    Manip->Started = FALSE;
    Manip->ContactCount = 0;
    return Reported;
}

BOOLEAN
NiManipInProgress(
    _In_ const NI_MANIP *Manip)
{
    return Manip->Started && NiManipActive(Manip) && !Manip->FirstReport;
}

/**
 * @brief Current manipulation radius used as the expansion origin for inertia.
 */
FLOAT
NiManipRadius(
    _In_ const NI_MANIP *Manip)
{
    const NI_MANIP_RESULT *Result = &Manip->Result;
    FLOAT Radius;

    if (Manip->LastRadius > 0.0f)
        return Manip->LastRadius;

    if (Result->Phase != NI_PHASE_NONE &&
        Result->Cumulative.expansion != 0.0f &&
        Result->Cumulative.scale != 1.0f)
    {
        Radius = Result->Cumulative.scale * Result->Cumulative.expansion / (Result->Cumulative.scale - 1.0f);
        if (Radius > 0.0f)
            return Radius;
    }

    return 10000.0f;
}

/**
 * @brief Turns a processor result into engine outputs, bracketing start and completion.
 * @return Number of outputs written.
 */
ULONG
NiManipOutputs(
    _In_ const NI_MANIP_RESULT *Result,
    _In_ BOOLEAN Inertia,
    _Out_writes_(2) PNI_OUTPUT Outputs)
{
    ULONG Rails = 0;
    ULONG Count = 0;
    NI_OUTPUT Body;

    if (Result->Rails == MANIPULATION_RAILS_STATE_FREE)
        Rails = NI_OF_FREE;
    else if (Result->Rails == MANIPULATION_RAILS_STATE_RAILED)
        Rails = NI_OF_RAILED;

    ZeroMemory(&Body, sizeof(Body));
    Body.Kind = NI_OUT_MANIPULATION;
    Body.X = Result->X;
    Body.Y = Result->Y;
    Body.Delta = Result->Delta;
    Body.Cumulative = Result->Cumulative;
    Body.Velocity = Result->Velocity;

    switch (Result->Phase)
    {
        case NI_PHASE_STARTED:
            if (Inertia)
            {
                Body.Flags = NI_OF_INERTIA | Rails;
                Outputs[Count] = Body;
                Count++;
                break;
            }
            ZeroMemory(&Outputs[Count], sizeof(Outputs[Count]));
            Outputs[Count].Kind = NI_OUT_GROUP;
            Outputs[Count].Flags = NI_OF_BEGIN;
            Outputs[Count].X = Result->X;
            Outputs[Count].Y = Result->Y;
            Count++;
            Body.Flags = NI_OF_BEGIN | Rails;
            Outputs[Count] = Body;
            Count++;
            break;

        case NI_PHASE_DELTA:
            Body.Flags = (Inertia ? NI_OF_INERTIA : 0) | Rails;
            Outputs[Count] = Body;
            Count++;
            break;

        case NI_PHASE_COMPLETED:
            Body.Flags = NI_OF_END | (Inertia ? NI_OF_INERTIA : 0) | Rails;
            Outputs[Count] = Body;
            Count++;
            ZeroMemory(&Outputs[Count], sizeof(Outputs[Count]));
            Outputs[Count].Kind = NI_OUT_GROUP;
            Outputs[Count].Flags = NI_OF_END;
            Outputs[Count].X = Result->X;
            Outputs[Count].Y = Result->Y;
            Count++;
            break;
    }

    return Count;
}

/* Constant deceleration motion. */

static
double
NiSign(
    _In_ double Value)
{
    return (Value < 0.0) ? -1.0 : 1.0;
}

static
double
NiMotionPosition(
    _In_ const NI_MOTION *Motion,
    _In_ double Time)
{
    double Speed = fabs(Motion->Velocity);

    return NiSign(Motion->Velocity) * (Speed - Motion->Deceleration * Time / 2.0) * Time;
}

static
double
NiMotionSpeed(
    _In_ const NI_MOTION *Motion,
    _In_ double Time)
{
    double Speed = fabs(Motion->Velocity);

    return NiSign(Motion->Velocity) * (Speed - Motion->Deceleration * Time);
}

/**
 * @brief Prepares one inertia axis.
 * @param Parameter Positive desired displacement, negative deceleration, zero to leave the axis still.
 */
static
VOID
NiMotionPrepare(
    _Out_ NI_MOTION *Motion,
    _In_ double Velocity,
    _In_ double Parameter,
    _In_ double Origin,
    _In_ double Minimum)
{
    double Speed = fabs(Velocity);

    ZeroMemory(Motion, sizeof(*Motion));
    Motion->Origin = Origin;
    Motion->Current = Origin;
    Motion->Minimum = Minimum;

    if (Parameter == 0.0 || _isnan(Velocity))
        return;

    Motion->Active = TRUE;
    Motion->Velocity = Velocity;

    if (Speed <= NI_EPSILON)
        return;

    if (Parameter > 0.0)
    {
        double Distance = (Parameter <= NI_EPSILON) ? 0.0 : Parameter;

        Motion->Duration = 2.0 * fabs(Distance / Velocity);
        if (Motion->Duration <= NI_EPSILON)
        {
            Motion->Duration = 0.0;
            Motion->Deceleration = HUGE_VAL;
        }
        else
        {
            Motion->Deceleration = Speed / Motion->Duration;
        }
        Motion->Displacement = NiSign(Velocity) * Distance;
    }
    else
    {
        double Deceleration = -Parameter;

        if (Deceleration <= NI_EPSILON)
        {
            Motion->Deceleration = 0.0;
            Motion->Duration = HUGE_VAL;
            Motion->Displacement = NiSign(Velocity) * HUGE_VAL;
        }
        else
        {
            Motion->Deceleration = Deceleration;
            Motion->Duration = Speed / Deceleration;
            Motion->Displacement = NiSign(Velocity) * Velocity * Velocity / (2.0 * Deceleration);
        }
    }

    /* Stop at the lower bound instead of moving past it. */
    if (Origin + Motion->Displacement < Minimum && Motion->Deceleration > NI_EPSILON)
    {
        double Reach = fabs(Minimum - Origin);
        double Root = Speed * Speed - 2.0 * Motion->Deceleration * Reach;

        if (Root < 0.0)
            Root = 0.0;
        Motion->Duration = (Speed - sqrt(Root)) / Motion->Deceleration;
        Motion->Displacement = Minimum - Origin;
    }
}

static
BOOLEAN
NiMotionAdvance(
    _Inout_ NI_MOTION *Motion,
    _In_ double Elapsed,
    _Out_ double *Delta)
{
    double Value;

    *Delta = 0.0;
    if (!Motion->Active || Motion->Done)
        return FALSE;

    if (Elapsed >= Motion->Duration)
    {
        Value = Motion->Origin + Motion->Displacement;
        if (Value < Motion->Minimum)
            Value = Motion->Minimum;
        Motion->Done = TRUE;
    }
    else
    {
        Value = Motion->Origin + NiMotionPosition(Motion, Elapsed);
    }

    *Delta = Value - Motion->Current;
    Motion->Current = Value;
    return !Motion->Done;
}

static
VOID
NiInertiaVelocity(
    _Inout_ PNI_INERTIA Inertia,
    _In_ double Elapsed)
{
    FLOAT *Targets[4];
    ULONG Axis;

    Targets[0] = &Inertia->Velocity.velocityX;
    Targets[1] = &Inertia->Velocity.velocityY;
    Targets[2] = &Inertia->Velocity.velocityAngular;
    Targets[3] = &Inertia->Velocity.velocityExpansion;

    for (Axis = 0; Axis < 4; Axis++)
    {
        NI_MOTION *Motion = &Inertia->Axis[Axis];

        if (!Motion->Active || Motion->Done || Elapsed < Motion->Start)
            *Targets[Axis] = 0.0f;
        else
            *Targets[Axis] = (FLOAT)NiMotionSpeed(Motion, Elapsed - Motion->Start);
    }
}

static
VOID
NiInertiaFill(
    _In_ const NI_INERTIA *Inertia,
    _In_ ULONG Phase,
    _Out_ PNI_MANIP_RESULT Result)
{
    Result->Phase = Phase;
    Result->Rails = Inertia->Rails;
    Result->X = Inertia->X;
    Result->Y = Inertia->Y;
    Result->Delta = Inertia->Delta;
    Result->Cumulative = Inertia->Cumulative;
    Result->Velocity = Inertia->Velocity;
}

/**
 * @brief Starts inertia from the final manipulation result.
 * @param Request Per dimension request for translation, rotation and expansion. Zero disables a dimension.
 * @return TRUE when at least one dimension still has motion left.
 */
BOOLEAN
NiInertiaStart(
    _Out_ PNI_INERTIA Inertia,
    _In_ const NI_MANIP_RESULT *Result,
    _In_ FLOAT Radius,
    _In_ ULONG Manipulation,
    _In_ const NI_INERTIA_REQUEST *Request,
    _In_ double TranslationDefault,
    _In_ ULONG Time)
{
    double Translation = 0.0;
    double Rotation = 0.0;
    double Expansion = 0.0;
    double VelocityX = Result->Velocity.velocityX;
    double VelocityY = Result->Velocity.velocityY;
    double ParameterX;
    double ParameterY;
    double Speed;
    ULONG Axis;
    BOOLEAN Moving = FALSE;

    ZeroMemory(Inertia, sizeof(*Inertia));

    if (Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_INERTIA)
        Translation = Request->Value[0] ? Request->Value[0] : -TranslationDefault;
    if (Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_ROTATION_INERTIA)
        Rotation = Request->Value[1] ? Request->Value[1] : -NI_ROTATION_DECEL;
    if (Manipulation & INTERACTION_CONFIGURATION_FLAG_MANIPULATION_SCALING_INERTIA)
        Expansion = Request->Value[2] ? Request->Value[2] : -TranslationDefault;

    /* Split the translation request between the axes along the release direction. */
    ParameterX = ParameterY = 0.0;
    if (fabs(VelocityX) <= NI_EPSILON || fabs(VelocityY) <= NI_EPSILON)
    {
        ParameterX = (fabs(VelocityX) > NI_EPSILON) ? Translation : 0.0;
        ParameterY = (fabs(VelocityY) > NI_EPSILON) ? Translation : 0.0;
    }
    else
    {
        Speed = sqrt(VelocityX * VelocityX + VelocityY * VelocityY);
        ParameterX = Translation * fabs(VelocityX) / Speed;
        ParameterY = Translation * fabs(VelocityY) / Speed;
    }

    if (Translation != 0.0 && ParameterX == 0.0)
        ParameterX = Translation;
    if (Translation != 0.0 && ParameterY == 0.0)
        ParameterY = Translation;

    NiMotionPrepare(&Inertia->Axis[0], VelocityX, ParameterX, 0.0, -HUGE_VAL);
    NiMotionPrepare(&Inertia->Axis[1], VelocityY, ParameterY, 0.0, -HUGE_VAL);
    NiMotionPrepare(&Inertia->Axis[2], Result->Velocity.velocityAngular, Rotation, 0.0, -HUGE_VAL);
    NiMotionPrepare(&Inertia->Axis[3],
                    Result->Velocity.velocityExpansion,
                    Expansion,
                    (Radius > 1.0f) ? Radius : 1.0,
                    NI_EXPANSION_MIN_RADIUS);

    for (Axis = 0; Axis < 4; Axis++)
    {
        if (Inertia->Axis[Axis].Active && Inertia->Axis[Axis].Duration > 0.0)
            Moving = TRUE;
    }

    if (!Moving)
        return FALSE;

    Inertia->Running = TRUE;
    Inertia->Rails = Result->Rails;
    Inertia->StartTime = Time;
    Inertia->LastTime = Time;
    Inertia->X = Result->X;
    Inertia->Y = Result->Y;
    Inertia->Radius = Inertia->Axis[3].Origin;
    Inertia->Cumulative = Result->Cumulative;
    Inertia->Delta.scale = 1.0f;
    NiInertiaVelocity(Inertia, 0.0);
    return TRUE;
}

/**
 * @brief Pins the timer clock to the inertia clock the first time it is used.
 */
VOID
NiInertiaAlign(
    _Inout_ PNI_INERTIA Inertia,
    _In_ ULONG TimerTime)
{
    if (Inertia->OffsetSet)
        return;

    Inertia->TimerOffset = (LONG)(Inertia->LastTime - TimerTime);
    Inertia->OffsetSet = TRUE;
}

static
BOOLEAN
NiInertiaEvaluate(
    _Inout_ PNI_INERTIA Inertia,
    _In_ ULONG Time,
    _In_ BOOLEAN Stop,
    _Out_ PNI_MANIP_RESULT Result)
{
    double Elapsed = (double)(LONG)(Time - Inertia->StartTime);
    double Delta[4];
    double OldRadius = Inertia->Axis[3].Current;
    BOOLEAN Running = FALSE;
    ULONG Axis;

    for (Axis = 0; Axis < 4; Axis++)
    {
        double Local = Elapsed - Inertia->Axis[Axis].Start;

        if (NiMotionAdvance(&Inertia->Axis[Axis], (Local < 0.0) ? 0.0 : Local, &Delta[Axis]))
            Running = TRUE;
    }

    if (Stop || Elapsed < 0.0)
        Running = FALSE;

    Inertia->Delta.translationX = (FLOAT)Delta[0];
    Inertia->Delta.translationY = (FLOAT)Delta[1];
    Inertia->Delta.rotation = (FLOAT)Delta[2];
    Inertia->Delta.expansion = (FLOAT)Delta[3];
    Inertia->Delta.scale = (OldRadius > 0.0) ? (FLOAT)(Inertia->Axis[3].Current / OldRadius) : 1.0f;

    Inertia->Cumulative.translationX += Inertia->Delta.translationX;
    Inertia->Cumulative.translationY += Inertia->Delta.translationY;
    Inertia->Cumulative.rotation += Inertia->Delta.rotation;
    Inertia->Cumulative.expansion += Inertia->Delta.expansion;
    Inertia->Cumulative.scale *= Inertia->Delta.scale;
    Inertia->X += Inertia->Delta.translationX;
    Inertia->Y += Inertia->Delta.translationY;
    Inertia->LastTime = Time;

    if (Running)
    {
        NiInertiaVelocity(Inertia, Elapsed);
        NiInertiaFill(Inertia, NI_PHASE_DELTA, Result);
        return TRUE;
    }

    Inertia->Running = FALSE;
    ZeroMemory(&Inertia->Delta, sizeof(Inertia->Delta));
    Inertia->Delta.scale = 1.0f;
    ZeroMemory(&Inertia->Velocity, sizeof(Inertia->Velocity));
    NiInertiaFill(Inertia, NI_PHASE_COMPLETED, Result);
    return FALSE;
}

/**
 * @brief Advances inertia to the timer time.
 * @return TRUE while inertia keeps running.
 */
BOOLEAN
NiInertiaTick(
    _Inout_ PNI_INERTIA Inertia,
    _In_ ULONG TimerTime,
    _Out_ PNI_MANIP_RESULT Result)
{
    NiInertiaAlign(Inertia, TimerTime);
    return NiInertiaEvaluate(Inertia, TimerTime + (ULONG)Inertia->TimerOffset, FALSE, Result);
}

/**
 * @brief Stops inertia where it is and produces the completing result.
 */
VOID
NiInertiaStop(
    _Inout_ PNI_INERTIA Inertia,
    _Out_ PNI_MANIP_RESULT Result)
{
    NiInertiaEvaluate(Inertia, Inertia->LastTime, TRUE, Result);
}

/**
 * @brief Restarts the axes of one dimension from their current position and speed with a new request.
 * @param Dimension 0 translation, 1 rotation, 2 expansion.
 * @param Parameter Positive desired displacement or negative deceleration.
 */
VOID
NiInertiaRetarget(
    _Inout_ PNI_INERTIA Inertia,
    _In_ ULONG Dimension,
    _In_ FLOAT Parameter)
{
    double Elapsed = (double)(LONG)(Inertia->LastTime - Inertia->StartTime);
    double Speed[2] = { 0.0, 0.0 };
    double Split[2];
    double Length;
    ULONG First = (Dimension == 0) ? 0 : Dimension + 1;
    ULONG Last = (Dimension == 0) ? 1 : First;
    ULONG Axis;

    if (!Inertia->Running || Dimension > 2)
        return;

    for (Axis = First; Axis <= Last; Axis++)
    {
        NI_MOTION *Motion = &Inertia->Axis[Axis];

        if (Motion->Active && !Motion->Done && Elapsed >= Motion->Start)
            Speed[Axis - First] = NiMotionSpeed(Motion, Elapsed - Motion->Start);
    }

    Split[0] = Split[1] = Parameter;
    Length = sqrt(Speed[0] * Speed[0] + Speed[1] * Speed[1]);
    if (Dimension == 0 && fabs(Speed[0]) > NI_EPSILON && fabs(Speed[1]) > NI_EPSILON)
    {
        Split[0] = Parameter * fabs(Speed[0]) / Length;
        Split[1] = Parameter * fabs(Speed[1]) / Length;
    }

    for (Axis = First; Axis <= Last; Axis++)
    {
        NI_MOTION *Motion = &Inertia->Axis[Axis];

        if (!Motion->Active || Motion->Done)
            continue;
        NiMotionPrepare(Motion, Speed[Axis - First], Split[Axis - First], Motion->Current, Motion->Minimum);
        Motion->Start = Elapsed;
    }
}

static
double
NiMotionRemaining(
    _In_ const NI_MOTION *Motion)
{
    double Remaining;

    if (!Motion->Active)
        return 0.0;

    Remaining = Motion->Origin + Motion->Displacement - Motion->Current;
    if (_isnan(Remaining) || !_finite(Remaining))
        return 0.0;
    return Remaining;
}

static
UINT32
NiMotionTimeLeft(
    _In_ const NI_MOTION *Motion)
{
    double Left;

    if (!Motion->Active || fabs(Motion->Velocity) <= NI_EPSILON || !_finite(Motion->Duration))
        return 0;

    Left = 2.0 * fabs(NiMotionRemaining(Motion)) * Motion->Duration / fabs(Motion->Velocity);
    if (Left < 0.0)
        Left = 0.0;
    return (UINT32)ceil(sqrt(Left));
}

/**
 * @brief Predicts where inertia will come to rest and how long each dimension still runs.
 */
VOID
NiInertiaGetEnd(
    _In_ const NI_INERTIA *Inertia,
    _Out_opt_ MANIPULATION_TRANSFORM *Remaining,
    _Out_opt_ UINT32 *TranslationTime,
    _Out_opt_ UINT32 *RotationTime,
    _Out_opt_ UINT32 *ExpansionTime)
{
    UINT32 TimeX = NiMotionTimeLeft(&Inertia->Axis[0]);
    UINT32 TimeY = NiMotionTimeLeft(&Inertia->Axis[1]);

    if (Remaining)
    {
        const NI_MOTION *Radius = &Inertia->Axis[3];
        double Scale = 1.0;

        Remaining->translationX = (FLOAT)NiMotionRemaining(&Inertia->Axis[0]);
        Remaining->translationY = (FLOAT)NiMotionRemaining(&Inertia->Axis[1]);
        Remaining->rotation = (FLOAT)NiMotionRemaining(&Inertia->Axis[2]);
        Remaining->expansion = (FLOAT)NiMotionRemaining(Radius);
        if (Radius->Active && fabs(Radius->Current) > NI_EPSILON)
        {
            Scale = (Radius->Origin + Radius->Displacement) / Radius->Current;
            if (_isnan(Scale) || !_finite(Scale))
                Scale = 1.0;
        }
        Remaining->scale = (FLOAT)Scale;
    }

    if (TranslationTime)
        *TranslationTime = max(TimeX, TimeY);
    if (RotationTime)
        *RotationTime = NiMotionTimeLeft(&Inertia->Axis[2]);
    if (ExpansionTime)
        *ExpansionTime = NiMotionTimeLeft(&Inertia->Axis[3]);
}

/* Mouse wheel animation. */

static
double
NiCubic(
    _In_reads_(4) const double *Coefficients,
    _In_ double T)
{
    return ((Coefficients[0] * T + Coefficients[1]) * T + Coefficients[2]) * T + Coefficients[3];
}

static
double
NiCubicSlope(
    _In_reads_(4) const double *Coefficients,
    _In_ double T)
{
    return (3.0 * Coefficients[0] * T + 2.0 * Coefficients[1]) * T + Coefficients[2];
}

/**
 * @brief Evaluates the easing curve at progress X, returning its height and slope.
 */
static
VOID
NiBezierEvaluate(
    _In_reads_(8) const double *Bezier,
    _In_ double X,
    _Out_ double *Y,
    _Out_ double *Slope)
{
    double T = X;
    double Low = 0.0;
    double High = 1.0;
    double Error;
    double Derivative;
    double SlopeX;
    double SlopeY;
    ULONG Round;
    ULONG Index;
    BOOLEAN AllZero = TRUE;

    for (Index = 0; Index < 8; Index++)
    {
        if (Bezier[Index] != 0.0)
            AllZero = FALSE;
    }

    if (AllZero)
    {
        *Y = 0.0;
        *Slope = 0.0;
        return;
    }

    for (Round = 0; Round < 100 && High - Low > 1e-6; Round++)
    {
        Error = NiCubic(Bezier, T) - X;
        if (fabs(Error) < 1e-6)
            break;

        if (Error > 0.0)
            High = T;
        else
            Low = T;

        Derivative = NiCubicSlope(Bezier, T);
        if (fabs(Error) * 1e-6 < fabs(Derivative) &&
            T - Error / Derivative >= Low &&
            T - Error / Derivative <= High)
        {
            T -= Error / Derivative;
        }
        else
        {
            T = (Low + High) / 2.0;
        }
    }

    *Y = NiCubic(Bezier + 4, T);
    SlopeX = NiCubicSlope(Bezier, T);
    SlopeY = NiCubicSlope(Bezier + 4, T);
    if (fabs(SlopeY) <= 1e-9 && SlopeX <= 1e-9)
    {
        SlopeX = 1.0;
        SlopeY = 1.0;
    }

    *Slope = SlopeY / max(1e-4, SlopeX);
    if (*Slope > 10000.0)
        *Slope = 10000.0;
    if (*Slope < -10000.0)
        *Slope = -10000.0;
}

static
FLOAT
NiWheelExpansion(
    _In_ const NI_WHEEL *Wheel,
    _In_ const NI_PARAMS *Params)
{
    if (Wheel->Direction == 0)
        return (FLOAT)(Wheel->CharY * (double)NI_HIMETRIC_PER_INCH / (double)Params->DpiY);
    return (FLOAT)(Wheel->CharX * (double)NI_HIMETRIC_PER_INCH / (double)Params->DpiX);
}

static
double
NiWheelStartRadius(
    _In_ const NI_WHEEL *Wheel,
    _In_ const NI_PARAMS *Params)
{
    double Expansion = NiWheelExpansion(Wheel, Params);
    double Step;
    double Notches;
    double Growth;

    if (Expansion == 0.0)
        return 0.0;

    Step = (FLOAT)(Wheel->DeltaScale - 1.0f);
    if (Step == 0.0)
        return 0.0;

    Notches = Wheel->Total / Expansion;
    Growth = pow(Step + 1.0, Notches) - 1.0;
    if (Growth == 0.0)
        return Expansion / Step;
    return Expansion * Notches / Growth;
}

/**
 * @brief Queues wheel motion and rebuilds the easing curve so the animation stays continuous.
 * @param Mode 0 translate, 1 scale, 2 rotate.
 * @param Direction 0 vertical, 1 horizontal.
 */
HRESULT
NiWheelProcess(
    _Inout_ PNI_WHEEL Wheel,
    _In_ const NI_PARAMS *Params,
    _In_ ULONG Time,
    _In_ LONG Delta,
    _In_ ULONG Mode,
    _In_ ULONG Direction,
    _In_ BOOLEAN Horizontal)
{
    double Amount;
    BOOLEAN Running;
    LONG Notch;
    LONG Count;
    FLOAT Speed;
    FLOAT Ratio;
    FLOAT ControlX;
    FLOAT ControlY;

    switch (Mode)
    {
        case 0:
            Count = Horizontal ? Params->WheelChars : Params->WheelLines;
            if (Direction == 0)
            {
                Amount = (Count == -1) ? Wheel->PageY : (FLOAT)Count * Wheel->CharY;
                Amount = Amount * NI_HIMETRIC_PER_INCH / (double)Params->DpiY;
            }
            else if (Direction == 1)
            {
                Amount = (Count == -1) ? Wheel->PageX : (FLOAT)Count * Wheel->CharX;
                Amount = Amount * NI_HIMETRIC_PER_INCH / (double)Params->DpiX;
            }
            else
            {
                return E_UNEXPECTED;
            }
            break;

        case 1:
            if (Direction > 1)
                return E_UNEXPECTED;
            Wheel->Direction = Direction;
            Amount = NiWheelExpansion(Wheel, Params);
            break;

        case 2:
            Amount = Wheel->DeltaRotation;
            break;

        default:
            return E_INVALIDARG;
    }

    if (Amount == 0.0)
        return S_OK;

    Running = NiWheelRunning(Wheel);
    if (Wheel->Mode != Mode || Wheel->Direction != Direction)
    {
        Running = FALSE;
        Wheel->Remaining = 0.0f;
        Wheel->Mode = Mode;
        Wheel->Direction = Direction;
    }

    Notch = (Direction == 1) ? -Delta : Delta;
    Wheel->LastTime = Time;
    Wheel->Start = Time;
    Wheel->Step = 0.0f;
    Wheel->End = Time + NI_WHEEL_DURATION;
    Wheel->Remaining = (FLOAT)((FLOAT)Notch * Amount) / NI_WHEEL_NOTCH + Wheel->Remaining;
    Wheel->Total = Wheel->Remaining;
    if (!Running)
        Wheel->Velocity = (Wheel->Remaining + Wheel->Remaining) / (FLOAT)NI_WHEEL_DURATION;

    if (Wheel->Remaining == 0.0f)
    {
        ZeroMemory(Wheel->Bezier, sizeof(Wheel->Bezier));
        return S_OK;
    }

    Speed = Wheel->Velocity;
    if (Speed / Wheel->Remaining < 0.0f)
    {
        Speed = (Wheel->Remaining + Wheel->Remaining) / (FLOAT)NI_WHEEL_DURATION;
        Wheel->Velocity = Speed;
    }

    Ratio = Speed * (FLOAT)NI_WHEEL_DURATION / Wheel->Remaining;
    if (fabsf(Ratio * 0.25f) >= 1.0f)
    {
        ControlX = 1.0f / fabsf(Ratio);
        ControlY = (Ratio < 0.0f) ? -1.0f : 1.0f;
    }
    else
    {
        ControlX = 0.25f;
        ControlY = Ratio * 0.25f;
    }

    Wheel->Bezier[0] = ControlX * 3.0f - 0.5f;
    Wheel->Bezier[1] = 1.5f - ControlX * 6.0f;
    Wheel->Bezier[2] = ControlX * 3.0f;
    Wheel->Bezier[3] = 0.0;
    Wheel->Bezier[4] = ControlY * 3.0f - 2.0f;
    Wheel->Bezier[5] = 3.0f - ControlY * 6.0f;
    Wheel->Bezier[6] = ControlY * 3.0f;
    Wheel->Bezier[7] = 0.0;
    return S_OK;
}

/**
 * @brief Moves the wheel animation to Time, recording the step taken since the last call.
 */
HRESULT
NiWheelAdvance(
    _Inout_ PNI_WHEEL Wheel,
    _In_ ULONG Time)
{
    FLOAT Remaining = 0.0f;
    FLOAT Velocity = 0.0f;
    ULONG Last = Wheel->End;
    double Height;
    double Slope;
    FLOAT Span;

    if ((LONG)(Time - Wheel->Start) < 0)
        return NI_E_OUT_OF_ORDER;

    if ((LONG)(Time - Wheel->End) < 0)
    {
        Span = (FLOAT)(Wheel->End - Wheel->Start);
        NiBezierEvaluate(Wheel->Bezier, (FLOAT)(LONG)(Time - Wheel->Start) / Span, &Height, &Slope);
        if (Height > 1.0)
            Height = 1.0;
        Remaining = (FLOAT)(1.0 - Height) * Wheel->Total;
        Velocity = (FLOAT)(Wheel->Total * Slope) / Span;
        Last = Time;
    }

    Wheel->LastTime = Last;
    Wheel->Step = Wheel->Remaining - Remaining;
    Wheel->Remaining = Remaining;
    Wheel->Velocity = Velocity;
    return S_OK;
}

/**
 * @brief Expresses the last wheel step as a manipulation transform and velocity.
 */
HRESULT
NiWheelResult(
    _In_ const NI_WHEEL *Wheel,
    _In_ const NI_PARAMS *Params,
    _Out_ MANIPULATION_TRANSFORM *Transform,
    _Out_ MANIPULATION_VELOCITY *Velocity)
{
    double StartRadius;
    FLOAT Denominator;

    ZeroMemory(Transform, sizeof(*Transform));
    ZeroMemory(Velocity, sizeof(*Velocity));
    Transform->scale = 1.0f;

    switch (Wheel->Mode)
    {
        case 0:
            if (Wheel->Direction == 0)
            {
                Transform->translationY = Wheel->Step;
                Velocity->velocityY = Wheel->Velocity;
            }
            else if (Wheel->Direction == 1)
            {
                Transform->translationX = Wheel->Step;
                Velocity->velocityX = Wheel->Velocity;
            }
            else
            {
                return E_UNEXPECTED;
            }
            return S_OK;

        case 1:
            StartRadius = NiWheelStartRadius(Wheel, Params);
            if (StartRadius == 0.0)
                return E_FAIL;
            Denominator = (FLOAT)(Wheel->Total + StartRadius - Wheel->Remaining - Wheel->Step);
            if (Denominator == 0.0f)
                return E_FAIL;
            Velocity->velocityExpansion = Wheel->Velocity;
            Transform->expansion = Wheel->Step;
            Transform->scale = Wheel->Step / Denominator + 1.0f;
            return S_OK;

        case 2:
            Transform->rotation = Wheel->Step;
            Velocity->velocityAngular = Wheel->Velocity;
            return S_OK;
    }

    return E_UNEXPECTED;
}

BOOLEAN
NiWheelRunning(
    _In_ const NI_WHEEL *Wheel)
{
    return Wheel->Remaining != 0.0f;
}
