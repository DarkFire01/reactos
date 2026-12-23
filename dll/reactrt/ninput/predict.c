/*
 * PROJECT:     ReactOS Interaction Context Engine
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Touch position prediction for single finger manipulation
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "ninput.h"

/* Values are 32.32 fixed point. */
#define NI_FIX_ONE               ((LONGLONG)1 << 32)
#define NI_FIX_HALF              ((ULONGLONG)0x80000000)
#define NI_FIX_FRACTION          ((ULONGLONG)0xFFFFFFFF)
#define NI_FIX_INVALID           ((LONGLONG)0x8000000000000000ULL)

/* Smoothing weight 0.99 the predictor starts from and returns to after a restart. */
#define NI_PREDICT_ALPHA         ((LONGLONG)4252017664)

#define NI_RLS_SEED              0.001f
#define NI_RLS_FORGET_START      0.9f
#define NI_RLS_FORGET_LIMIT      0.999f
#define NI_RLS_STEP              0.001f

static
LONGLONG
NiFixFromFloat(
    _In_ FLOAT Value)
{
    return (LONGLONG)((double)Value * 4294967296.0 + 0.5);
}

static
ULONGLONG
NiFixMagnitude(
    _In_ LONGLONG Value)
{
    return (Value < 0) ? 0 - (ULONGLONG)Value : (ULONGLONG)Value;
}

/** @brief Product rounded toward negative infinity; bits past 64 are dropped. */
static
LONGLONG
NiFixMul(
    _In_ LONGLONG A,
    _In_ LONGLONG B)
{
    ULONGLONG MagA = NiFixMagnitude(A);
    ULONGLONG MagB = NiFixMagnitude(B);
    ULONGLONG LowA = MagA & NI_FIX_FRACTION;
    ULONGLONG LowB = MagB & NI_FIX_FRACTION;
    ULONGLONG HighA = MagA >> 32;
    ULONGLONG HighB = MagB >> 32;
    ULONGLONG Bottom = LowA * LowB;
    ULONGLONG CrossA = HighA * LowB;
    ULONGLONG CrossB = LowA * HighB;
    ULONGLONG Middle = (Bottom >> 32) + (CrossA & NI_FIX_FRACTION) + (CrossB & NI_FIX_FRACTION);
    ULONGLONG Top = HighA * HighB + (CrossA >> 32) + (CrossB >> 32) + (Middle >> 32);
    ULONGLONG Product = (Top << 32) | (Middle & NI_FIX_FRACTION);

    if ((A < 0) == (B < 0))
        return (LONGLONG)Product;

    /* A remainder below the kept bits pushes a negative result one step down */
    if (Bottom & NI_FIX_FRACTION)
        return (LONGLONG)~Product;
    return (LONGLONG)(0 - Product);
}

/** @brief Quotient of two fixed values, or the invalid marker when it does not fit. */
static
LONGLONG
NiFixDiv(
    _In_ LONGLONG A,
    _In_ LONGLONG B)
{
    ULONGLONG Divisor = NiFixMagnitude(B);
    ULONGLONG Upper = (ULONGLONG)(A >> 32);
    ULONGLONG Lower = (ULONGLONG)A << 32;
    ULONGLONG Remainder;
    ULONGLONG Quotient = 0;
    ULONGLONG Carry;
    ULONGLONG Sign;
    ULONGLONG Result;
    LONG Bit;

    if (A < 0)
    {
        Upper = ~Upper;
        Lower = ~Lower;
    }
    if (Upper >= Divisor)
        return NI_FIX_INVALID;

    Remainder = Upper;
    for (Bit = 63; Bit >= 0; Bit--)
    {
        Carry = Remainder >> 63;
        Remainder = (Remainder << 1) | ((Lower >> Bit) & 1);
        Quotient <<= 1;
        if (Carry || Remainder >= Divisor)
        {
            Remainder -= Divisor;
            Quotient |= 1;
        }
    }

    Sign = ((A < 0) != (B < 0)) ? ~(ULONGLONG)0 : 0;
    Result = (Quotient ^ Sign) - Sign;
    if (((Result ^ Sign) >> 63) && Result)
        return NI_FIX_INVALID;
    return (LONGLONG)Result;
}

static
VOID
NiRlsSeedCovariance(
    _Inout_ PNI_RLS Rls)
{
    ULONG Index;

    for (Index = 0; Index < 3; Index++)
        Rls->Cov[Index][Index] = Rls->Seed;
}

/** @brief Starts the filter with its forgetting factor at the start value. */
static
VOID
NiRlsSetup(
    _Out_ PNI_RLS Rls,
    _In_ LONGLONG Seed,
    _In_ LONGLONG ForgetStart,
    _In_ LONGLONG ForgetLimit,
    _In_ LONGLONG Step)
{
    ZeroMemory(Rls, sizeof(*Rls));
    Rls->Seed = Seed;
    Rls->ForgetStart = ForgetStart;
    Rls->ForgetLimit = ForgetLimit;
    Rls->Step = Step;
    Rls->Forget = ForgetStart;
    Rls->InverseForget = NiFixDiv(NI_FIX_ONE, Rls->Forget);
    NiRlsSeedCovariance(Rls);
}

/** @brief TRUE when every recent sample flips sign against the one three samples older. */
static
BOOLEAN
NiRlsOscillating(
    _In_ const NI_RLS *Rls)
{
    ULONG Index;

    for (Index = 0; Index < 3; Index++)
    {
        if (!Rls->Input[Index] || !Rls->Older[Index])
            return FALSE;
        if ((Rls->Input[Index] < 0) == (Rls->Older[Index] < 0))
            return FALSE;
    }
    return TRUE;
}

static
VOID
NiRlsPush(
    _Inout_ PNI_RLS Rls,
    _In_ LONGLONG Sample)
{
    LONGLONG Dropped = Rls->Input[2];

    Rls->Input[2] = Rls->Input[1];
    Rls->Older[2] = Rls->Older[1];
    Rls->Input[1] = Rls->Input[0];
    Rls->Older[1] = Rls->Older[0];
    Rls->Input[0] = Sample;
    Rls->Older[0] = Dropped;
}

static
LONGLONG
NiFixIdentity(
    _In_ ULONG Row,
    _In_ ULONG Column)
{
    return (Row == Column) ? NI_FIX_ONE : 0;
}

/**
 * @brief Runs one sample through the filter.
 * @param Restarted Set when oscillating input forced the filter back to its seed state.
 * @return The filter estimate for this sample.
 */
static
LONGLONG
NiRlsFilter(
    _Inout_ PNI_RLS Rls,
    _In_ LONGLONG Sample,
    _In_ LONGLONG Desired,
    _Out_ BOOLEAN *Restarted)
{
    LONGLONG Scratch[3][3];
    LONGLONG Left[3][3];
    LONGLONG Right[3][3];
    LONGLONG Column[3];
    LONGLONG InverseForget;
    LONGLONG Total;
    LONGLONG Gradient;
    ULONG Row;
    ULONG Col;
    ULONG Inner;

    *Restarted = FALSE;
    NiRlsPush(Rls, Sample);
    while (NiRlsOscillating(Rls))
    {
        NiRlsSetup(Rls, Rls->Seed, Rls->ForgetStart, Rls->ForgetLimit, Rls->Step);
        *Restarted = TRUE;
        NiRlsPush(Rls, Sample);
    }

    for (Row = 0; Row < 3; Row++)
    {
        Total = 0;
        for (Col = 0; Col < 3; Col++)
            Total += NiFixMul(Rls->Cov[Row][Col], Rls->Input[Col]);
        Rls->CovInput[Row] = Total;
    }

    Total = 0;
    for (Row = 0; Row < 3; Row++)
        Total += NiFixMul(Rls->Input[Row], Rls->CovInput[Row]);
    Rls->InverseDenominator = NiFixDiv(NI_FIX_ONE, Total + Rls->Forget);

    for (Row = 0; Row < 3; Row++)
        Rls->Gain[Row] = NiFixMul(Rls->InverseDenominator, Rls->CovInput[Row]);

    Total = 0;
    for (Row = 0; Row < 3; Row++)
        Total += NiFixMul(Rls->Weight[Row], Rls->Input[Row]);
    Rls->Estimate = Total;
    Rls->Error = Desired - Rls->Estimate;

    for (Row = 0; Row < 3; Row++)
        Rls->Weight[Row] += NiFixMul(Rls->Error, Rls->Gain[Row]);

    /* Covariance update under the previous forgetting factor, kept symmetric from its upper half */
    InverseForget = Rls->InverseForget;
    for (Row = 0; Row < 3; Row++)
    {
        for (Col = 0; Col < 3; Col++)
        {
            Scratch[Row][Col] = NiFixMul(Rls->Cov[Row][Col] - NiFixMul(Rls->Gain[Row], Rls->CovInput[Col]),
                                         InverseForget);
        }
    }
    for (Row = 0; Row < 3; Row++)
    {
        for (Col = Row; Col < 3; Col++)
        {
            Rls->Cov[Row][Col] = Scratch[Row][Col];
            Rls->Cov[Col][Row] = Scratch[Row][Col];
        }
    }

    /* Forgetting factor follows the error gradient, the step limited to the factor range */
    Total = 0;
    for (Row = 0; Row < 3; Row++)
        Total += NiFixMul(Rls->Sensitivity[Row], Rls->Input[Row]);
    Gradient = NiFixMul(Total, Rls->Error);
    if (Gradient < Rls->ForgetStart)
        Gradient = Rls->ForgetStart;
    else if (Gradient > Rls->ForgetLimit)
        Gradient = Rls->ForgetLimit;
    Rls->Forget += NiFixMul(Gradient, Rls->Step);
    Rls->InverseForget = NiFixDiv(NI_FIX_ONE, Rls->Forget);

    for (Row = 0; Row < 3; Row++)
    {
        for (Col = 0; Col < 3; Col++)
        {
            Left[Row][Col] = NiFixIdentity(Row, Col) - NiFixMul(Rls->Gain[Row], Rls->Input[Col]);
            Right[Row][Col] = NiFixIdentity(Row, Col) - NiFixMul(Rls->Input[Row], Rls->Gain[Col]);
        }
    }

    for (Row = 0; Row < 3; Row++)
    {
        for (Col = 0; Col < 3; Col++)
        {
            Total = 0;
            for (Inner = 0; Inner < 3; Inner++)
                Total += NiFixMul(Left[Row][Inner], Rls->CovSensitivity[Inner][Col]);
            Scratch[Row][Col] = Total;
        }
    }
    for (Row = 0; Row < 3; Row++)
    {
        for (Col = 0; Col < 3; Col++)
        {
            Total = 0;
            for (Inner = 0; Inner < 3; Inner++)
                Total += NiFixMul(Scratch[Row][Inner], Right[Inner][Col]);
            Total += NiFixMul(Rls->Gain[Row], Rls->Gain[Col]);
            Rls->CovSensitivity[Row][Col] = NiFixMul(Total - Rls->Cov[Row][Col], Rls->InverseForget);
        }
    }

    for (Row = 0; Row < 3; Row++)
    {
        Total = 0;
        for (Col = 0; Col < 3; Col++)
            Total += NiFixMul(Rls->CovSensitivity[Row][Col], Rls->Input[Col]);
        Column[Row] = NiFixMul(Total, Rls->Error);
    }
    for (Row = 0; Row < 3; Row++)
    {
        Total = Column[Row];
        for (Col = 0; Col < 3; Col++)
            Total += NiFixMul(Left[Row][Col], Rls->Sensitivity[Col]);
        Scratch[0][Row] = Total;
    }
    for (Row = 0; Row < 3; Row++)
        Rls->Sensitivity[Row] = Scratch[0][Row];

    return Rls->Estimate;
}

static
VOID
NiPredictAxisInit(
    _Out_ PNI_PREDICT_AXIS Axis,
    _In_ LONG Position)
{
    BOOLEAN Restarted;

    ZeroMemory(Axis, sizeof(*Axis));
    Axis->Alpha = NI_PREDICT_ALPHA;
    NiRlsSetup(&Axis->Filter,
               NiFixFromFloat(NI_RLS_SEED),
               NiFixFromFloat(NI_RLS_FORGET_START),
               NiFixFromFloat(NI_RLS_FORGET_LIMIT),
               NiFixFromFloat(NI_RLS_STEP));
    Axis->Last = (LONGLONG)Position * NI_FIX_ONE;
    Axis->Output = Axis->Last;
    NiRlsFilter(&Axis->Filter, 0, 0, &Restarted);
}

/** @brief Restarts the predictor at the point a single finger stroke begins from. */
VOID
NiPredictInit(
    _Inout_ PNI_TOUCH Touch,
    _In_ LONG X,
    _In_ LONG Y)
{
    Touch->PredictRestart = FALSE;
    NiPredictAxisInit(&Touch->Predict[0], X);
    NiPredictAxisInit(&Touch->Predict[1], Y);
}

static
LONGLONG
NiFixAbs(
    _In_ LONGLONG Value)
{
    return (Value < 0) ? -Value : Value;
}

/** @brief Moves one coordinate ahead by the prediction latency. */
static
LONG
NiPredictAxis(
    _Inout_ PNI_PREDICT_AXIS Axis,
    _In_ LONG Position,
    _In_ LONGLONG Interval,
    _In_ LONGLONG Ahead)
{
    LONGLONG Current = (LONGLONG)Position * NI_FIX_ONE;
    LONGLONG Delta = Current - Axis->Last;
    LONGLONG Rate;
    LONGLONG Speed;
    LONGLONG Change;
    LONGLONG Size;
    LONGLONG Jerk;
    LONGLONG Target;
    LONGLONG Estimate;
    LONGLONG Pull = 0;
    LONGLONG Result;
    BOOLEAN Restarted;

    Axis->Last = Current;
    if (!Delta)
        return (LONG)((ULONGLONG)(Axis->Output + NI_FIX_HALF) >> 32);

    Rate = NiFixDiv(Delta, Interval);
    Speed = (LONGLONG)(((ULONGLONG)Rate + NI_FIX_HALF) & ~NI_FIX_FRACTION);
    Change = NiFixDiv(Speed - Axis->Speed, Interval);
    Size = NiFixAbs(Change);
    if (Size > Axis->Peak)
        Axis->Peak = Size;
    if (Axis->Peak)
        Axis->Alpha = NiFixDiv(Size, Axis->Peak);
    Jerk = Size - NiFixAbs(Axis->Acceleration);
    Axis->Speed = Speed;
    Axis->Acceleration = Change;

    /* The filter learns how far the stroke travels in one latency; easing off damps the target */
    Target = NiFixMul(Rate, Ahead);
    if (Jerk < 0)
        Target = NiFixMul(Target, NI_FIX_ONE - Axis->Alpha);

    Estimate = NiRlsFilter(&Axis->Filter, Delta, Target, &Restarted);
    Axis->Smoothed = NiFixMul(Axis->Smoothed, NI_FIX_ONE - Axis->Alpha) + NiFixMul(Estimate, Axis->Alpha);

    if (Restarted)
    {
        Axis->Offset += Axis->Smoothed;
        Result = Current + Axis->Offset;
        Axis->Output = Result;
        Axis->Alpha = NI_PREDICT_ALPHA;
        Axis->Smoothed = 0;
    }
    else
    {
        /* A carried offset bleeds off by up to half of each step against it */
        if (Axis->Offset > 0 && Delta < 0)
            Pull = max(Delta / 2, -Axis->Offset);
        else if (Axis->Offset < 0 && Delta > 0)
            Pull = min(Delta / 2, -Axis->Offset);
        Axis->Offset += Pull;
        Result = Current + Axis->Smoothed + Axis->Offset;
    }

    /* The output never steps back against the direction of travel */
    if (Delta < 0)
        Result = min(Result, Axis->Output);
    else
        Result = max(Result, Axis->Output);

    Axis->Output = Result;
    return (LONG)((ULONGLONG)(Result + NI_FIX_HALF) >> 32);
}

/** @brief Replaces a touch position with where it is expected to be after the prediction latency. */
VOID
NiPredictPoint(
    _Inout_ PNI_TOUCH Touch,
    _In_ const NI_PARAMS *Params,
    _Inout_ LONG *X,
    _Inout_ LONG *Y)
{
    LONG Elapsed = (LONG)(Touch->CurrentTime - Touch->PreviousTime);
    LONGLONG Interval;
    LONGLONG Ahead;

    if (!Params->PredictionSampleTime || !Params->PredictionLatency)
        return;

    if (!Params->PredictionHwTimestamp || !Elapsed)
        Elapsed = Params->PredictionSampleTime;
    Interval = (LONGLONG)Elapsed * NI_FIX_ONE;
    Ahead = (LONGLONG)Params->PredictionLatency * NI_FIX_ONE;

    *X = NiPredictAxis(&Touch->Predict[0], *X, Interval, Ahead);
    *Y = NiPredictAxis(&Touch->Predict[1], *Y, Interval, Ahead);
}
