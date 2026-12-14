/*
 * PROJECT:     ReactOS NT User-Mode DLL
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Cloud file placeholder compatibility mode
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include <ntdll.h>

#define NDEBUG
#include <debug.h>

/* GLOBALS ********************************************************************/

#define PHCM_HIGHEST_MODE       3
#define PHCM_INVALID_PARAMETER  ((CHAR)-1)
#define PHCM_NO_TEB             ((CHAR)-2)
#define PHCM_NO_PEB             ((CHAR)-3)

/* The process mode lives past the end of our PEB definition, in the zeroed PEB page */
#ifdef _WIN64
#define PEB_PLACEHOLDER_MODE_OFFSET 0x7B0
#else
#define PEB_PLACEHOLDER_MODE_OFFSET 0x468
#endif

/* FUNCTIONS ******************************************************************/

static
PCHAR
RtlpProcessPlaceholderMode(VOID)
{
    PPEB Peb = NtCurrentPeb();

    if (!Peb)
        return NULL;

    return (PCHAR)Peb + PEB_PLACEHOLDER_MODE_OFFSET;
}

CHAR
NTAPI
RtlQueryProcessPlaceholderCompatibilityMode(VOID)
{
    PCHAR Mode = RtlpProcessPlaceholderMode();

    return Mode ? *Mode : PHCM_NO_PEB;
}

CHAR
NTAPI
RtlSetProcessPlaceholderCompatibilityMode(
    _In_ CHAR Mode)
{
    PCHAR Current;
    CHAR Previous;

    if ((UCHAR)Mode > PHCM_HIGHEST_MODE)
        return PHCM_INVALID_PARAMETER;

    Current = RtlpProcessPlaceholderMode();
    if (!Current)
        return PHCM_NO_PEB;

    Previous = *Current;
    *Current = Mode;
    return Previous;
}

CHAR
NTAPI
RtlQueryThreadPlaceholderCompatibilityMode(VOID)
{
    PTEB Teb = NtCurrentTeb();

    return Teb ? Teb->PlaceholderCompatibilityMode : PHCM_NO_TEB;
}

CHAR
NTAPI
RtlSetThreadPlaceholderCompatibilityMode(
    _In_ CHAR Mode)
{
    PTEB Teb;
    CHAR Previous;

    if ((UCHAR)Mode > PHCM_HIGHEST_MODE)
        return PHCM_INVALID_PARAMETER;

    Teb = NtCurrentTeb();
    if (!Teb)
        return PHCM_NO_TEB;

    Previous = Teb->PlaceholderCompatibilityMode;
    Teb->PlaceholderCompatibilityMode = Mode;
    return Previous;
}
