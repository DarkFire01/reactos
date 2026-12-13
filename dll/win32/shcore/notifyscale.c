/*
 * PROJECT:     ReactOS Shell Core
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Change notification suspension and scale factor helpers used by the shell
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <stdarg.h>

#define COBJMACROS

#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winuser.h"
#include "winreg.h"
#include "objbase.h"
#include "shellscalingapi.h"

HRESULT
WINAPI
GetScaleFactorForMonitor(
    _In_ HMONITOR Monitor,
    _Out_ DEVICE_SCALE_FACTOR *Scale);

HRESULT
WINAPI
GetScaleFactorForWindow(
    _In_opt_ HWND Window,
    _Out_ DEVICE_SCALE_FACTOR *Scale);

static const WCHAR ShScalingKey[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Scaling";

/* Thread that holds change notifications back, zero when none does */
static LONG ShSuspendedThread;

/* Monitor size override: 0 not read yet, 1 present, 2 absent */
static LONG ShMonitorSizeState;
static double ShMonitorSize;

static DEVICE_SCALE_FACTOR ShLegacyScaleOverride = DEVICE_SCALE_FACTOR_INVALID;

/* Legacy modern apps snap to these scales once the monitor reaches the threshold */
static const UINT ShLegacyThresholds[] = { 129, 178 };
static const DEVICE_SCALE_FACTOR ShLegacyScales[] = { SCALE_140_PERCENT, SCALE_180_PERCENT };

typedef struct _SH_CORE_WINDOW_INTEROP SH_CORE_WINDOW_INTEROP, *PSH_CORE_WINDOW_INTEROP;

typedef struct _SH_CORE_WINDOW_INTEROP_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(PSH_CORE_WINDOW_INTEROP This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(PSH_CORE_WINDOW_INTEROP This);
    ULONG (STDMETHODCALLTYPE *Release)(PSH_CORE_WINDOW_INTEROP This);
    HRESULT (STDMETHODCALLTYPE *GetWindowHandle)(PSH_CORE_WINDOW_INTEROP This, HWND *Window);
} SH_CORE_WINDOW_INTEROP_VTBL;

struct _SH_CORE_WINDOW_INTEROP
{
    const SH_CORE_WINDOW_INTEROP_VTBL *lpVtbl;
};

/* ICoreWindowInterop */
static const IID ShIidCoreWindowInterop =
    { 0x45d64a29, 0xa63e, 0x4cb6, { 0xb4, 0x98, 0x57, 0x81, 0xd2, 0x98, 0xcb, 0x4f } };

/**
 * @brief
 * Holds back shell change notifications sent from the calling thread.
 * Only one thread may do so at a time.
 */
BOOL
WINAPI
SuspendSHNotify(VOID)
{
    return InterlockedCompareExchange(&ShSuspendedThread, (LONG)GetCurrentThreadId(), 0) == 0;
}

/**
 * @brief
 * Ends a suspension started by SuspendSHNotify on the same thread.
 */
BOOL
WINAPI
ResumeSHNotify(VOID)
{
    LONG ThreadId = (LONG)GetCurrentThreadId();

    return InterlockedCompareExchange(&ShSuspendedThread, 0, ThreadId) == ThreadId;
}

BOOL
WINAPI
IsNotifySuspended(VOID)
{
    return ShSuspendedThread == (LONG)GetCurrentThreadId();
}

/**
 * @brief
 * Maps a rectangle in 100 percent units to physical pixels. The origin uses
 * one scale and the extent another.
 */
VOID
WINAPI
PhysicalRectFromRelativeRectWithScales(
    _In_ INT OriginScale,
    _In_ INT ExtentScale,
    _In_ const RECT *Relative,
    _Out_ RECT *Physical)
{
    LONG Width = Relative->right - Relative->left;
    LONG Height = Relative->bottom - Relative->top;

    Physical->left = MulDiv(Relative->left, OriginScale, 100);
    Physical->top = MulDiv(Relative->top, OriginScale, 100);
    Physical->right = Physical->left + MulDiv(Width, ExtentScale, 100);
    Physical->bottom = Physical->top + MulDiv(Height, ExtentScale, 100);
}

/**
 * @brief
 * Reverse of PhysicalRectFromRelativeRectWithScales.
 */
VOID
WINAPI
RelativeRectFromPhysicalRectWithScales(
    _In_ INT OriginScale,
    _In_ INT ExtentScale,
    _In_ const RECT *Physical,
    _Out_ RECT *Relative)
{
    LONG Width = Physical->right - Physical->left;
    LONG Height = Physical->bottom - Physical->top;

    Relative->left = MulDiv(Physical->left, 100, OriginScale);
    Relative->top = MulDiv(Physical->top, 100, OriginScale);
    Relative->right = Relative->left + MulDiv(Width, 100, ExtentScale);
    Relative->bottom = Relative->top + MulDiv(Height, 100, ExtentScale);
}

/* Decimal text to a number; anything that does not parse reads as zero */
static
double
ShParseDecimal(
    _In_z_ PCWSTR Text)
{
    double Value = 0.0;
    double Scale = 1.0;
    BOOL Negative = FALSE;
    INT Exponent = 0;
    BOOL ExponentNegative = FALSE;

    while (*Text == L' ' || *Text == L'\t')
        Text++;
    if (*Text == L'-' || *Text == L'+')
        Negative = (*Text++ == L'-');

    for (; *Text >= L'0' && *Text <= L'9'; Text++)
        Value = Value * 10.0 + (*Text - L'0');

    if (*Text == L'.')
    {
        for (Text++; *Text >= L'0' && *Text <= L'9'; Text++)
        {
            Scale /= 10.0;
            Value += (*Text - L'0') * Scale;
        }
    }

    if (*Text == L'e' || *Text == L'E')
    {
        Text++;
        if (*Text == L'-' || *Text == L'+')
            ExponentNegative = (*Text++ == L'-');
        for (; *Text >= L'0' && *Text <= L'9' && Exponent < 400; Text++)
            Exponent = Exponent * 10 + (*Text - L'0');
        for (; Exponent > 0; Exponent--)
            Value = ExponentNegative ? Value / 10.0 : Value * 10.0;
    }

    return Negative ? -Value : Value;
}

/**
 * @brief
 * Reads the monitor diagonal configured under the Scaling key, once per process.
 *
 * @return TRUE when a positive size is configured.
 */
BOOL
WINAPI
GetMonitorSizeOverride(
    _Out_ double *Size)
{
    WCHAR Text[260];
    DWORD Bytes = sizeof(Text);
    double Value = 0.0;
    LONG State = ShMonitorSizeState;

    if (State)
    {
        *Size = ShMonitorSize;
        return State == 1;
    }

    if (RegGetValueW(HKEY_LOCAL_MACHINE, ShScalingKey, L"MonitorSize", RRF_RT_REG_SZ,
                     NULL, Text, &Bytes) == ERROR_SUCCESS)
    {
        Value = ShParseDecimal(Text);

        /* An overflow to infinity counts as no override */
        if (Value > 1.7976931348623157e308 || Value < -1.7976931348623157e308)
            Value = 0.0;
    }

    ShMonitorSize = Value;
    State = (Value > 0.0) ? 1 : 2;
    ShMonitorSizeState = State;

    *Size = Value;
    return State == 1;
}

/**
 * @brief
 * Scale a legacy modern app gets for a given monitor scale. The Scaling key
 * may force one value for every monitor.
 */
DEVICE_SCALE_FACTOR
WINAPI
GetLegacyModernScaleFactor(
    _In_ UINT MonitorScale)
{
    DEVICE_SCALE_FACTOR Result;
    DWORD Bytes;
    UINT Index;

    if (ShLegacyScaleOverride == DEVICE_SCALE_FACTOR_INVALID)
    {
        Bytes = sizeof(ShLegacyScaleOverride);
        RegGetValueW(HKEY_LOCAL_MACHINE, ShScalingKey, L"LegacyAppScaleFactor",
                     RRF_RT_REG_DWORD | RRF_RT_REG_BINARY | RRF_ZEROONFAILURE,
                     NULL, &ShLegacyScaleOverride, &Bytes);
    }

    if (ShLegacyScaleOverride != DEVICE_SCALE_FACTOR_INVALID)
        return ShLegacyScaleOverride;

    Result = SCALE_100_PERCENT;
    for (Index = 0; Index < ARRAYSIZE(ShLegacyThresholds); Index++)
    {
        if (MonitorScale >= ShLegacyThresholds[Index])
            Result = ShLegacyScales[Index];
    }
    return Result;
}

/**
 * @brief
 * Monitor scale computed fresh, bypassing any cached value.
 */
HRESULT
WINAPI
GetScaleFactorForMonitor_Uncached(
    _In_ HMONITOR Monitor,
    _Out_ DEVICE_SCALE_FACTOR *Scale)
{
    return GetScaleFactorForMonitor(Monitor, Scale);
}

/**
 * @brief
 * Scale of the window that hosts a CoreWindow.
 */
HRESULT
WINAPI
GetScaleFactorForCoreWindow(
    _In_opt_ IUnknown *CoreWindow,
    _Out_ DEVICE_SCALE_FACTOR *Scale)
{
    PSH_CORE_WINDOW_INTEROP Interop = NULL;
    HWND Window = NULL;
    HRESULT Status = S_OK;

    *Scale = SCALE_100_PERCENT;

    if (CoreWindow)
    {
        Status = IUnknown_QueryInterface(CoreWindow, &ShIidCoreWindowInterop, (void **)&Interop);
        if (SUCCEEDED(Status))
        {
            Status = Interop->lpVtbl->GetWindowHandle(Interop, &Window);
            Interop->lpVtbl->Release(Interop);
        }
    }

    if (FAILED(Status))
        return Status;
    return GetScaleFactorForWindow(Window, Scale);
}

/* EOF */
