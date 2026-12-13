/*
 * PROJECT:     ReactOS Kernel32
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     GetStringScripts and VerifyScripts
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <k32.h>
#include "scripttable.h"

#define NDEBUG
#include <debug.h>

/* Every script entry is four letters and a semicolon */
#define SCRIPT_ENTRY_CCH 5

static
UCHAR
ScriptFromCodePoint(
    _In_ ULONG CodePoint)
{
    LONG Low = 0;
    LONG High = (LONG)RTL_NUMBER_OF(ScriptRanges) - 1;
    LONG Middle;

    while (Low <= High)
    {
        Middle = Low + (High - Low) / 2;

        if (CodePoint < ScriptRanges[Middle].First)
            High = Middle - 1;
        else if (CodePoint > ScriptRanges[Middle].Last)
            Low = Middle + 1;
        else
            return ScriptRanges[Middle].Script;
    }

    return SCRIPT_UNKNOWN;
}

int
WINAPI
GetStringScripts(
    _In_ DWORD dwFlags,
    _In_ LPCWSTR lpString,
    _In_ int cchString,
    _Out_writes_opt_(cchScripts) LPWSTR lpScripts,
    _In_ int cchScripts)
{
    BOOLEAN Present[SCRIPT_COUNT];
    LPCWSTR Current;
    LPWSTR Out;
    ULONG CodePoint;
    int Pending;
    int Space;
    int Count;
    int Script;
    int Copy;

    if (dwFlags & ~GSS_ALLOW_INHERITED_COMMON)
    {
        SetLastError(ERROR_INVALID_FLAGS);
        return 0;
    }

    if (lpString == NULL ||
        cchString < -1 ||
        cchScripts < 0 ||
        (cchScripts > 0 && lpScripts == NULL))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }

    RtlZeroMemory(Present, sizeof(Present));

    /* A count of -1 means the string runs to its terminator */
    Current = lpString;
    Pending = cchString;
    while ((Pending == -1) ? (*Current != UNICODE_NULL) : (Pending > 0))
    {
        CodePoint = *Current;

        if (IS_HIGH_SURROGATE(CodePoint) &&
            (Pending == -1 || Pending > 1) &&
            IS_LOW_SURROGATE(Current[1]))
        {
            CodePoint = 0x10000 + ((CodePoint - HIGH_SURROGATE_START) << 10) +
                        (Current[1] - LOW_SURROGATE_START);
            Current++;
            if (Pending != -1)
                Pending--;
        }

        Present[ScriptFromCodePoint(CodePoint)] = TRUE;

        Current++;
        if (Pending != -1)
            Pending--;
    }

    if (!(dwFlags & GSS_ALLOW_INHERITED_COMMON))
    {
        Present[SCRIPT_COMMON] = FALSE;
        Present[SCRIPT_INHERITED] = FALSE;
    }

    Count = 0;
    for (Script = 0; Script < SCRIPT_COUNT; Script++)
    {
        if (Present[Script])
            Count++;
    }

    if (lpScripts != NULL && cchScripts != 0)
    {
        Out = lpScripts;
        Space = cchScripts;

        for (Script = 0; Script < SCRIPT_COUNT; Script++)
        {
            if (!Present[Script])
                continue;

            /* A short buffer keeps the truncated, terminated prefix */
            if (Space < SCRIPT_ENTRY_CCH)
            {
                if (Space > 0)
                {
                    Copy = Space - 1;
                    RtlCopyMemory(Out, ScriptCodes[Script], Copy * sizeof(*Out));
                    Out[Copy] = UNICODE_NULL;
                }

                SetLastError(ERROR_INSUFFICIENT_BUFFER);
                return 0;
            }

            RtlCopyMemory(Out, ScriptCodes[Script], (SCRIPT_ENTRY_CCH - 1) * sizeof(*Out));
            Out += SCRIPT_ENTRY_CCH - 1;
            Space -= SCRIPT_ENTRY_CCH - 1;

            if (Space > 0)
            {
                *Out++ = L';';
                Space--;
            }
        }

        if (Space < 1)
        {
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
            return 0;
        }

        *Out = UNICODE_NULL;
    }

    return Count * SCRIPT_ENTRY_CCH + 1;
}

static
BOOLEAN
IsScriptEntry(
    _In_reads_(SCRIPT_ENTRY_CCH) LPCWSTR Entry)
{
    int Index;

    if (Entry[0] < L'A' || Entry[0] > L'Z')
        return FALSE;

    for (Index = 1; Index < SCRIPT_ENTRY_CCH - 1; Index++)
    {
        if (Entry[Index] < L'a' || Entry[Index] > L'z')
            return FALSE;
    }

    return Entry[SCRIPT_ENTRY_CCH - 1] == L';';
}

static
BOOLEAN
IsWellFormedScriptList(
    _In_reads_(Length) LPCWSTR List,
    _In_ int Length)
{
    while (Length >= SCRIPT_ENTRY_CCH)
    {
        if (!IsScriptEntry(List))
            return FALSE;

        List += SCRIPT_ENTRY_CCH;
        Length -= SCRIPT_ENTRY_CCH;
    }

    return Length == 0;
}

static
BOOLEAN
ScriptListContains(
    _In_reads_(Length) LPCWSTR List,
    _In_ int Length,
    _In_reads_(SCRIPT_ENTRY_CCH) LPCWSTR Entry)
{
    int Offset;

    for (Offset = 0; Offset < Length; Offset += SCRIPT_ENTRY_CCH)
    {
        if (RtlEqualMemory(List + Offset, Entry, SCRIPT_ENTRY_CCH * sizeof(*Entry)))
            return TRUE;
    }

    return FALSE;
}

BOOL
WINAPI
VerifyScripts(
    _In_ DWORD dwFlags,
    _In_ LPCWSTR lpLocaleScripts,
    _In_ int cchLocaleScripts,
    _In_ LPCWSTR lpTestScripts,
    _In_ int cchTestScripts)
{
    int LocaleLength;
    int TestLength;

    if (dwFlags & ~VS_ALLOW_LATIN)
    {
        SetLastError(ERROR_INVALID_FLAGS);
        return FALSE;
    }

    if (lpLocaleScripts == NULL ||
        cchLocaleScripts < -1 ||
        lpTestScripts == NULL ||
        cchTestScripts < -1)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    LocaleLength = (cchLocaleScripts == -1) ? (int)wcslen(lpLocaleScripts) : cchLocaleScripts;
    TestLength = (cchTestScripts == -1) ? (int)wcslen(lpTestScripts) : cchTestScripts;

    /* A counted string may include its terminator */
    if (LocaleLength > 0 && lpLocaleScripts[LocaleLength - 1] == UNICODE_NULL)
        LocaleLength--;
    if (TestLength > 0 && lpTestScripts[TestLength - 1] == UNICODE_NULL)
        TestLength--;

    if (!IsWellFormedScriptList(lpLocaleScripts, LocaleLength))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    for (; TestLength >= SCRIPT_ENTRY_CCH; lpTestScripts += SCRIPT_ENTRY_CCH, TestLength -= SCRIPT_ENTRY_CCH)
    {
        if ((dwFlags & VS_ALLOW_LATIN) &&
            RtlEqualMemory(lpTestScripts, L"Latn;", SCRIPT_ENTRY_CCH * sizeof(WCHAR)))
        {
            continue;
        }

        if (!ScriptListContains(lpLocaleScripts, LocaleLength, lpTestScripts))
        {
            /* Not a match, but a malformed remainder is still a parameter error */
            if (!IsWellFormedScriptList(lpTestScripts, TestLength))
            {
                SetLastError(ERROR_INVALID_PARAMETER);
                return FALSE;
            }

            SetLastError(ERROR_SUCCESS);
            return FALSE;
        }
    }

    if (TestLength > 0)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    return TRUE;
}
