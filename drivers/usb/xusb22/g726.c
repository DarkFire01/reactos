/*
 * PROJECT:     ReactOS Game Controller Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     G.726 32 kbit/s ADPCM codec used by the headset
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "xusb22.h"

/* Reference floating format: sign at bit 10, exponent in bits 6 to 9, mantissa below */
#define XUSB_G726_NEGATIVE  (-1024)
#define XUSB_G726_ONE       0x20

/* Inverse quantizer, scale factor and speed control tables, by code magnitude */
static const SHORT XusbG726Log[8] = { -2048, 4, 135, 213, 273, 323, 373, 425 };
static const SHORT XusbG726Scale[8] = { -12, 18, 41, 64, 112, 198, 355, 1122 };
static const SHORT XusbG726Speed[8] = { 0, 0, 0, 512, 512, 512, 1536, 3584 };

/* Upper bounds of quantizer intervals 1 to 6 */
static const SHORT XusbG726Steps[6] = { 80, 178, 246, 300, 349, 400 };

/**
 * @brief
 * Number of significant bits of a 16 bit value, the sign bit not counted.
 */
static
LONG
NTAPI
XusbG726Bits(
    _In_ USHORT Value)
{
    USHORT Sign = (Value & 0x8000) ? 0x7FFF : 0;
    USHORT Bits = (Value ^ Sign) & 0x7FFF;
    LONG Count = 0;

    while (Bits != 0)
    {
        Count += 1;
        Bits >>= 1;
    }

    return Count;
}

/**
 * @brief
 * Packs a magnitude into the reference floating format.
 */
static
SHORT
NTAPI
XusbG726Float(
    _In_ LONG Magnitude,
    _In_ BOOLEAN Negative)
{
    LONG Exponent = XusbG726Bits((USHORT)Magnitude);
    LONG Mantissa;

    if (Exponent <= 6)
        Mantissa = Magnitude << (6 - Exponent);
    else
        Mantissa = Magnitude >> (Exponent - 6);

    return (SHORT)((Mantissa | XUSB_G726_ONE) + (Exponent << 6) + (Negative ? XUSB_G726_NEGATIVE : 0));
}

/**
 * @brief
 * Multiplies a predictor coefficient by a value in floating format.
 */
static
SHORT
NTAPI
XusbG726Product(
    _In_ SHORT Coefficient,
    _In_ SHORT Value)
{
    LONG Magnitude = Coefficient >> 2;
    LONG Exponent = 0;
    LONG Mantissa;
    LONG Scaled;
    LONG Shift;
    LONG Result;
    LONG Bits;

    if (Coefficient < 0)
        Magnitude = (-Magnitude) & 0x1FFF;

    for (Bits = Magnitude; Bits != 0; Bits >>= 1)
        Exponent += 1;

    Mantissa = (Magnitude != 0) ? (Magnitude << 6) >> Exponent : 32;

    Shift = Exponent + ((Value >> 6) & 0xF);
    Scaled = ((Mantissa * (Value & 0x3F) + 48) >> 4) << 7;

    if (Shift > 26)
        Result = (Scaled << (Shift - 26)) & 0x7FFF;
    else
        Result = Scaled >> (26 - Shift);

    if ((((Value >> 10) ^ (Coefficient >> 15)) & 1) != 0)
        Result = -Result;

    return (SHORT)Result;
}

VOID
NTAPI
XusbG726Reset(
    _Out_ PXUSB_G726 State)
{
    ULONG Index;

    RtlZeroMemory(State, sizeof(*State));

    for (Index = 0; Index < RTL_NUMBER_OF(State->Dq); Index++)
        State->Dq[Index] = XUSB_G726_ONE;

    State->Sr[0] = XUSB_G726_ONE;
    State->Sr[1] = XUSB_G726_ONE;
    State->Yu = 544;
    State->Yl = 544 << 6;
}

/**
 * @brief
 * Quantizes the prediction error into a 4 bit code.
 */
static
UCHAR
NTAPI
XusbG726Quantize(
    _In_ LONG Error,
    _In_ LONG Step)
{
    LONG Magnitude = (Error < 0) ? -Error : Error;
    LONG Exponent = XusbG726Bits((USHORT)(Magnitude | 1)) - 1;
    LONG Fraction;
    LONG Level;
    UCHAR Code;
    ULONG Index;

    if (Exponent <= 7)
        Fraction = Magnitude << (7 - Exponent);
    else
        Fraction = Magnitude >> (Exponent - 7);

    Level = (Fraction & 0x7F) + (Exponent << 7) - (Step >> 2);

    if (Level < -124)
        return 15;

    /* Past the last interval only up to 2047; the original keeps 1 above that */
    Code = 7;
    for (Index = 0; Index < RTL_NUMBER_OF(XusbG726Steps); Index++)
    {
        if (Level < XusbG726Steps[Index])
        {
            Code = (UCHAR)(Index + 1);
            break;
        }
    }

    if (Code == 7 && Level >= 2048)
        Code = 1;

    if (Error < 0)
        Code = (UCHAR)(~Code & 0xF);

    return Code;
}

/**
 * @brief
 * One codec step. Encoding passes the input sample and gets the code back in Code;
 * decoding passes the code and gets the reconstructed sample.
 */
static
SHORT
NTAPI
XusbG726Step(
    _Inout_ PXUSB_G726 State,
    _In_ BOOLEAN Decode,
    _In_ SHORT Input,
    _Inout_ PUCHAR Code)
{
    LONG Zeros = 0;
    LONG Estimate;
    LONG ZeroEstimate;
    LONG Speed;
    LONG Floor;
    LONG Step;
    LONG Log;
    LONG Exponent;
    LONG Mantissa;
    LONG Delta;
    LONG Threshold;
    LONG Scale;
    LONG Signal;
    LONG Partial;
    LONG Pole;
    LONG Gain;
    LONG Limit;
    LONG Difference;
    LONG Target;
    SHORT NewDq;
    SHORT OldPk0 = State->Pk[0];
    SHORT OldPk1 = State->Pk[1];
    BOOLEAN Negative;
    BOOLEAN Reset;
    UCHAR Magnitude;
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(State->B); Index++)
        Zeros += XusbG726Product(State->B[Index], State->Dq[Index]);

    Pole = XusbG726Product(State->A[0], State->Sr[0]) + XusbG726Product(State->A[1], State->Sr[1]);
    Estimate = (SHORT)(Zeros + Pole) >> 1;
    ZeroEstimate = (SHORT)Zeros >> 1;

    /* Step size: a blend of the fast and slow scale factors */
    Speed = (State->Ap >= 256) ? 64 : (State->Ap >> 2);
    Floor = State->Yl >> 6;
    Delta = State->Yu - Floor;
    if (Delta >= 0)
        Step = Floor + ((Speed * Delta) >> 6);
    else
        Step = Floor - ((Speed * -Delta) >> 6);

    if (!Decode)
        *Code = XusbG726Quantize(Input - Estimate, Step);

    Negative = (*Code & 0x8) != 0;
    Magnitude = Negative ? (UCHAR)(*Code ^ 0xF) : *Code;

    /* Inverse quantizer */
    Log = (SHORT)(XusbG726Log[Magnitude] + (Step >> 2));
    Exponent = (Log >> 7) & 0xF;
    Mantissa = (Log & 0x7F) + 128;
    if (Log < 0)
        Delta = 0;
    else if (Exponent >= 7)
        Delta = Mantissa << (Exponent - 7);
    else
        Delta = Mantissa >> (7 - Exponent);

    /* Transition detector; the limit kicks in one exponent earlier than the ITU text */
    Exponent = Floor >> 9;
    Threshold = ((Floor >> 4) & 0x1F) + 32;
    if (Exponent < 0)
        Threshold >>= -Exponent;
    else if (Exponent > 8)
        Threshold = 31 << 9;
    else
        Threshold <<= Exponent;

    Reset = (Delta > (SHORT)((Threshold + (Threshold >> 1)) >> 1)) && State->Td == 1;

    /* Scale factor adaptation */
    Scale = Step + ((32 * XusbG726Scale[Magnitude] - Step) >> 5);
    if (Scale < 544)
        Scale = 544;
    else if (Scale >= 5120)
        Scale = 5120;

    State->Yu = (SHORT)Scale;
    State->Yl += (SHORT)(Scale + ((-State->Yl) >> 6));

    NewDq = XusbG726Float(Delta, Negative);

    Signal = (SHORT)(Negative ? Estimate - Delta : Estimate + Delta);
    Partial = (SHORT)(Signal + ZeroEstimate - Estimate);

    /* Sixth order zero predictor */
    for (Index = 0; Index < RTL_NUMBER_OF(State->B); Index++)
    {
        Gain = State->B[Index] >> 8;
        if (Delta != 0)
        {
            if (((State->Dq[Index] ^ (Negative ? XUSB_G726_NEGATIVE : 0)) & 0x8000) == 0)
                Gain -= 128;
            else
                Gain += 128;
        }

        State->B[Index] = Reset ? 0 : (SHORT)(State->B[Index] - Gain);
    }

    for (Index = RTL_NUMBER_OF(State->Dq) - 1; Index > 0; Index -= 1)
        State->Dq[Index] = State->Dq[Index - 1];
    State->Dq[0] = NewDq;

    State->Sr[1] = State->Sr[0];
    State->Sr[0] = XusbG726Float((Signal < 0) ? -Signal : Signal, Signal < 0);

    State->Pk[1] = OldPk0;
    State->Pk[0] = (SHORT)Partial;

    /* Second order pole predictor */
    Limit = State->A[0];
    if (Limit < -8191)
        Limit = -8191;
    else if (Limit >= 8191)
        Limit = 8191;

    Gain = (((SHORT)(Partial ^ OldPk1)) < 0) ? -4096 : 4096;
    Gain = (((SHORT)(Partial ^ OldPk0)) < 0) ? Gain + Limit : Gain - Limit;

    Target = State->A[1] - (State->A[1] >> 7);
    if (Partial != 0)
        Target += Gain >> 5;

    if (Target < -12288)
        Target = -12288;
    else if (Target >= 12288)
        Target = 12288;

    Gain = State->A[0] >> 8;
    if (Partial != 0)
        Gain += (((SHORT)(Partial ^ OldPk0)) < 0) ? 192 : -192;

    Limit = State->A[0] - Gain;
    if (Limit < Target - 15360)
        Limit = Target - 15360;
    if (Limit > 15360 - Target)
        Limit = 15360 - Target;

    State->A[1] = Reset ? 0 : (SHORT)Target;
    State->A[0] = Reset ? 0 : (SHORT)Limit;
    State->Td = (!Reset && Target < -11776) ? 1 : 0;

    /* Adaptation speed control */
    State->Dms = (SHORT)(State->Dms + ((SHORT)(XusbG726Speed[Magnitude] - State->Dms) >> 5));
    State->Dml = (SHORT)(State->Dml + ((SHORT)(4 * XusbG726Speed[Magnitude] - State->Dml) >> 7));

    Difference = (SHORT)(4 * State->Dms - State->Dml);
    if (Difference < 0)
        Difference = -Difference;

    if (Difference < (State->Dml >> 3) && Step >= 1536 && Target >= -11776)
        Target = 0;
    else
        Target = 512;

    if (Reset)
        State->Ap = 256;
    else
        State->Ap = (SHORT)(State->Ap + ((SHORT)(Target - State->Ap) >> 4));

    return (SHORT)Signal;
}

SHORT
NTAPI
XusbG726Decode(
    _Inout_ PXUSB_G726 State,
    _In_ UCHAR Code)
{
    UCHAR Value = Code & 0xF;

    return XusbG726Step(State, TRUE, 0, &Value);
}

UCHAR
NTAPI
XusbG726Encode(
    _Inout_ PXUSB_G726 State,
    _In_ SHORT Input)
{
    UCHAR Code = 0;

    XusbG726Step(State, FALSE, Input, &Code);
    return Code;
}
