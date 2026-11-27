/*
 * PROJECT:     ReactOS CRT library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Cube root of a float
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <math.h>

/* The msvcrt math.h predates C99 and does not declare it */
_Check_return_
double
__cdecl
cbrt(
    _In_ double x);

/**
 * @brief
 * Returns the real cube root of a float, keeping its sign.
 *
 * @remarks
 * The double root has far more precision than a float holds, so rounding it is exact enough.
 */
_Check_return_
float
__cdecl
cbrtf(
    _In_ float x)
{
    return (float)cbrt((double)x);
}
