/*
 * PROJECT:     ReactOS CRT library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Cube root
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <math.h>
#include <stdint.h>
#include <string.h>

/**
 * @brief
 * Returns the real cube root of a value, keeping its sign.
 *
 * @param[in] x
 * The value.
 *
 * @return
 * The cube root. Zero, infinity and NaN come back unchanged.
 */
_Check_return_
double
__cdecl
cbrt(
    _In_ double x)
{
    uint64_t Bits;
    uint64_t Sign;
    uint32_t High;
    double Value;
    double Guess;
    double Cube;
    double Scale = 1.0;
    int Pass;

    memcpy(&Bits, &x, sizeof(Bits));
    Sign = Bits & 0x8000000000000000ULL;
    Bits &= ~0x8000000000000000ULL;

    /* Zero, infinity and NaN are their own cube roots */
    if (Bits == 0 || Bits >= 0x7FF0000000000000ULL)
        return x;

    memcpy(&Value, &Bits, sizeof(Value));

    /* A subnormal gets lifted by 2^54 first, which takes 2^18 off the root */
    if (Bits < 0x0010000000000000ULL)
    {
        Value *= 18014398509481984.0;
        Scale = 1.0 / 262144.0;
        memcpy(&Bits, &Value, sizeof(Bits));
    }

    /* Dividing the biased exponent by three gives a root within a few percent */
    High = (uint32_t)(Bits >> 32);
    Bits = (uint64_t)(High / 3 + 715094163U) << 32;
    memcpy(&Guess, &Bits, sizeof(Guess));

    /* Each Halley step triples the correct bits */
    for (Pass = 0; Pass < 3; Pass++)
    {
        Cube = Guess * Guess * Guess;
        Guess = Guess * (Cube + 2.0 * Value) / (2.0 * Cube + Value);
    }

    Guess *= Scale;

    memcpy(&Bits, &Guess, sizeof(Bits));
    Bits |= Sign;
    memcpy(&Guess, &Bits, sizeof(Guess));
    return Guess;
}
