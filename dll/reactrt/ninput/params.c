/*
 * PROJECT:     ReactOS Interaction Context Engine
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Recognizer thresholds and the system settings they come from
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "ninput.h"

#ifndef SPI_GETWHEELSCROLLCHARS
#define SPI_GETWHEELSCROLLCHARS 0x006C
#endif

#ifndef SPI_GETTOUCHPREDICTIONPARAMETERS
#define SPI_GETTOUCHPREDICTIONPARAMETERS 0x009C
#endif

/* Private touch and pen setting blocks win32k hands out through SystemParametersInfo. */
#define NI_SPI_TOUCH_BLOCK       0x0092
#define NI_SPI_PEN_BLOCK         0x0094
#define NI_SPI_PEN_MODE_BLOCK    0x0096

#define NI_TOUCH_BLOCK_COUNT     17
#define NI_PEN_BLOCK_COUNT       10
#define NI_PEN_MODE_BLOCK_COUNT  7

/* Slots of the touch block. */
#define NI_TB_PANNING            0
#define NI_TB_INERTIA            1
#define NI_TB_FRICTION           3
#define NI_TB_TAP_DISTANCE       5
#define NI_TB_TAP_TIME           6
#define NI_TB_HOLD_DELAY         9
#define NI_TB_HOLD_MODE          10
#define NI_TB_MOBILE_INERTIA     11
#define NI_TB_MIN_VELOCITY       12
#define NI_TB_THUMB_FLICK        13

/* Slots of the pen block. */
#define NI_PB_SPLASH             0
#define NI_PB_TAP_DISTANCE       1
#define NI_PB_TAP_TIME           2
#define NI_PB_WAIT               4
#define NI_PB_HOLD               5
#define NI_PB_FLICK_MODE         6
#define NI_PB_FLICK_TOLERANCE    7

/* Slots of the pen mode block. */
#define NI_PMB_HOLD_MODE         1
#define NI_PMB_RIGHT_CLICK       6

#define NI_UNSET                 ((DWORD)-1)

#define NI_TAP_THRESHOLD_MIN     270
#define NI_TAP_THRESHOLD_MAX     500

typedef BOOL (WINAPI *PFN_GET_POINTER_DEVICE_RECTS)(HANDLE, RECT *, RECT *);

/** @brief Raw values gathered from the system before any of them is applied. */
typedef struct _NI_OS_SETTINGS
{
    DWORD Touch[NI_TOUCH_BLOCK_COUNT];
    DWORD Pen[NI_PEN_BLOCK_COUNT];
    DWORD PenMode[NI_PEN_MODE_BLOCK_COUNT];
    UINT WheelChars;
    UINT WheelLines;
    UINT Prediction[4];
} NI_OS_SETTINGS;

static
LONG
NiReadTapThreshold(VOID)
{
    HKEY Key;
    DWORD Value = 0;
    DWORD Size = sizeof(Value);
    DWORD Type = 0;
    LONG Result = NI_TAP_THRESHOLD_MIN;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"Software\\Microsoft\\Wisp\\Touch",
                      0,
                      KEY_READ,
                      &Key) != ERROR_SUCCESS)
    {
        return Result;
    }

    if (RegQueryValueExW(Key, L"TapThreshold", NULL, &Type, (LPBYTE)&Value, &Size) == ERROR_SUCCESS &&
        Type == REG_DWORD &&
        Value >= NI_TAP_THRESHOLD_MIN &&
        Value <= NI_TAP_THRESHOLD_MAX)
    {
        Result = (LONG)Value;
    }

    RegCloseKey(Key);
    return Result;
}

static
BOOLEAN
NiHasIntegratedPen(VOID)
{
    PFN_GET_POINTER_DEVICES GetDevices;
    NI_POINTER_DEVICE_INFO *Devices;
    UINT32 Count = 0;
    UINT32 Index;
    BOOLEAN Found = FALSE;

    GetDevices = (PFN_GET_POINTER_DEVICES)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetPointerDevices");
    if (!GetDevices || !GetDevices(&Count, NULL) || !Count)
        return FALSE;

    Devices = HeapAlloc(GetProcessHeap(), 0, Count * sizeof(*Devices));
    if (!Devices)
        return FALSE;

    if (GetDevices(&Count, Devices))
    {
        for (Index = 0; Index < Count && !Found; Index++)
            Found = (Devices[Index].pointerDeviceType == NI_DEVICE_INTEGRATED_PEN);
    }

    HeapFree(GetProcessHeap(), 0, Devices);
    return Found;
}

static INIT_ONCE NiPalmOnce = INIT_ONCE_STATIC_INIT;
static LONG NiPalmConfiguration;
static LONG NiPalmDuration = 250;

/**
 * @brief Reads the palm delay settings once per process.
 *
 * Without a setting of 1 or 2 the delay is turned off unless a built in pen is present.
 */
static
BOOL
CALLBACK
NiReadPalmDelay(
    _Inout_ PINIT_ONCE Once,
    _In_opt_ PVOID Parameter,
    _Out_opt_ PVOID *Context)
{
    HKEY Key;
    DWORD Value;
    DWORD Size;

    UNREFERENCED_PARAMETER(Once);
    UNREFERENCED_PARAMETER(Parameter);
    UNREFERENCED_PARAMETER(Context);

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"SOFTWARE\\Microsoft\\Palm",
                      0,
                      KEY_READ | KEY_WOW64_64KEY,
                      &Key) == ERROR_SUCCESS)
    {
        Value = 0;
        Size = sizeof(Value);
        if (RegQueryValueExW(Key, L"DelayManipulationConfiguration", NULL, NULL, (LPBYTE)&Value, &Size) == ERROR_SUCCESS)
            NiPalmConfiguration = (LONG)Value;

        Size = sizeof(Value);
        if (RegQueryValueExW(Key, L"DelayManipulationDuration", NULL, NULL, (LPBYTE)&Value, &Size) == ERROR_SUCCESS)
            NiPalmDuration = (LONG)min(Value, 500);

        RegCloseKey(Key);
    }

    if (NiPalmConfiguration != 1 && NiPalmConfiguration != 2 && !NiHasIntegratedPen())
        NiPalmConfiguration = 1;
    return TRUE;
}

static
VOID
NiTouchDefaults(
    _Out_ PNI_TOUCH_PARAMS Touch,
    _In_ LONG TapThreshold)
{
    Touch->TapMin = 1;
    Touch->TapMax = NI_UNLIMITED;
    Touch->HoldMin = 1;
    Touch->HoldMax = NI_UNLIMITED;
    Touch->HoldRadius = TapThreshold;
    Touch->DragRadius = TapThreshold;
    Touch->HoldDelay = 500;
    Touch->TranslationMin = 1;
    Touch->TranslationMax = NI_UNLIMITED;
}

/** @brief Rebuilds the pen double tap limits after the distance or time changed. */
static
VOID
NiPenTapLimits(
    _Inout_ PNI_PARAMS Params)
{
    Params->PenTaps.MaxDuration = 300;
    Params->PenTaps.MaxBox = 170;
    Params->PenTaps.MaxGap = Params->PenDoubleTapTime;
    Params->PenTaps.MaxDistance = 10 * Params->PenDoubleTapDistanceTenths;
}

/**
 * @brief Fills every threshold with the defaults used before system settings are read.
 */
VOID
NiParamsInitialize(
    _Out_ PNI_PARAMS Params)
{
    LONG TapThreshold = NiReadTapThreshold();

    ZeroMemory(Params, sizeof(*Params));

    Params->PenBarrelRightClick = 1;
    Params->PenHoldRadiusTenths = 10;
    Params->PenSettleTime = 100;
    Params->PenHoldVisualDelay = 300;
    Params->PenLongHoldTime = 2300;
    Params->PenDoubleClickTime = 560;
    Params->PenDoubleTapDistanceTenths = 20;
    Params->PenDoubleTapTime = 300;
    Params->PenMode = 1;
    Params->PenFlickMode = 1;
    Params->PenFlickTolerance = 50;
    NiPenTapLimits(Params);

    NiTouchDefaults(&Params->Touch, TapThreshold);
    NiTouchDefaults(&Params->Touchpad, TapThreshold);

    Params->TouchTaps.MaxDuration = 300;
    Params->TouchTaps.MaxBox = 200;
    Params->TouchTaps.MaxGap = 300;
    Params->TouchTaps.MaxDistance = 450;
    Params->TouchHoldMode = 1;
    Params->InertiaEnabled = 1;
    Params->ThumbFlick = 1;
    Params->TouchpadFriction = 50.0;
    Params->TouchpadEnabled = 1;
    Params->PredictionLatency = 8;
    Params->PredictionSampleTime = 8;
    Params->PredictionHwTimestamp = 1;
    Params->DelayConfiguration = 0;
    Params->DelayDuration = 250;

    Params->DragCx = 4;
    Params->DragCy = 4;
    Params->DoubleClickCx = 4;
    Params->DoubleClickCy = 4;
    Params->DoubleClickTime = 500;
    Params->WheelChars = 3;
    Params->WheelLines = 3;
    Params->DpiX = 96;
    Params->DpiY = 96;
    Params->Friction = 50.0;
}

static
LONG
NiRoundToInt(
    _In_ double Value)
{
    return (LONG)((Value < 0.0) ? Value - 0.5 : Value + 0.5);
}

/** @brief Maps a 0 to 100 percentage onto two linear segments that meet at the midpoint. */
static
double
NiPercentCurve(
    _In_ DWORD Percent,
    _In_ double Base,
    _In_ double LowSpan,
    _In_ double Middle,
    _In_ double HighSpan)
{
    double Fraction = (double)Percent / 100.0;

    if (Fraction <= 0.5)
        return Base + LowSpan * (2.0 * Fraction);
    return Middle + HighSpan * (2.0 * Fraction - 1.0);
}

/** @brief Stores a value when it is unset (the default is used) or inside the allowed range. */
static
VOID
NiStoreRanged(
    _Out_ LONG *Target,
    _In_ DWORD Value,
    _In_ LONG Default,
    _In_ LONG Minimum,
    _In_ LONG Maximum)
{
    if (Value == NI_UNSET)
        *Target = Default;
    else if ((LONG)Value >= Minimum && (LONG)Value <= Maximum)
        *Target = (LONG)Value;
}

static
LONG
NiUnsetOr(
    _In_ DWORD Value,
    _In_ LONG Default)
{
    return (Value == NI_UNSET) ? Default : (LONG)Value;
}

/** @brief Queries every setting the recognizers need; nothing is kept unless all of them succeed. */
static
BOOLEAN
NiQueryOsSettings(
    _Out_ NI_OS_SETTINGS *Settings)
{
    ZeroMemory(Settings, sizeof(*Settings));

    if (!SystemParametersInfoW(NI_SPI_TOUCH_BLOCK, sizeof(Settings->Touch), Settings->Touch, 0))
        return FALSE;
    if (!SystemParametersInfoW(NI_SPI_PEN_BLOCK, sizeof(Settings->Pen), Settings->Pen, 0))
        return FALSE;
    if (!SystemParametersInfoW(NI_SPI_PEN_MODE_BLOCK, sizeof(Settings->PenMode), Settings->PenMode, 0))
        return FALSE;
    if (!SystemParametersInfoW(SPI_GETWHEELSCROLLCHARS, 0, &Settings->WheelChars, 0))
        return FALSE;
    if (!SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &Settings->WheelLines, 0))
        return FALSE;

    Settings->Prediction[0] = sizeof(Settings->Prediction);
    return SystemParametersInfoW(SPI_GETTOUCHPREDICTIONPARAMETERS,
                                 sizeof(Settings->Prediction),
                                 Settings->Prediction,
                                 0) != FALSE;
}

static
VOID
NiReadResolution(
    _Out_ LONG *DpiX,
    _Out_ LONG *DpiY)
{
    PFN_GET_POINTER_DEVICE_RECTS GetRects;
    RECT DeviceRect;
    RECT DisplayRect;
    HDC Dc;

    *DpiX = 96;
    *DpiY = 96;

    GetRects = (PFN_GET_POINTER_DEVICE_RECTS)GetProcAddress(GetModuleHandleW(L"user32.dll"),
                                                            "GetPointerDeviceRects");
    ZeroMemory(&DeviceRect, sizeof(DeviceRect));
    ZeroMemory(&DisplayRect, sizeof(DisplayRect));
    if (GetRects && GetRects((HANDLE)(LONG_PTR)-1, &DeviceRect, &DisplayRect))
    {
        *DpiX = MulDiv(DisplayRect.right - DisplayRect.left, NI_HIMETRIC_PER_INCH, DeviceRect.right);
        *DpiY = MulDiv(DisplayRect.bottom - DisplayRect.top, NI_HIMETRIC_PER_INCH, DeviceRect.bottom);
        return;
    }

    Dc = GetDC(NULL);
    if (Dc)
    {
        *DpiX = GetDeviceCaps(Dc, LOGPIXELSX);
        *DpiY = GetDeviceCaps(Dc, LOGPIXELSY);
        ReleaseDC(NULL, Dc);
    }
}

/**
 * @brief Refreshes the thresholds from the running system.
 *
 * The touch, pen, wheel and prediction settings are all queried first; if any query fails the
 * current values stay untouched. Out of range values are skipped one by one.
 */
VOID
NiParamsReadSystem(
    _Inout_ PNI_PARAMS Params)
{
    NI_OS_SETTINGS Os;
    UINT DoubleClickTime;
    LONG DpiX;
    LONG DpiY;
    DWORD Value;

    InitOnceExecuteOnce(&NiPalmOnce, NiReadPalmDelay, NULL, NULL);
    Params->DelayConfiguration = NiPalmConfiguration;
    Params->DelayDuration = NiPalmDuration;

    if (!NiQueryOsSettings(&Os))
        return;

    DoubleClickTime = GetDoubleClickTime();
    NiReadResolution(&DpiX, &DpiY);

    /* Settings that bypass the public parameter table */
    NiStoreRanged(&Params->PenSettleTime, Os.Pen[NI_PB_SPLASH], 100, 20, 100);
    Params->PenDoubleClickTime = (LONG)DoubleClickTime + 30;
    if (DpiX)
        Params->DpiX = DpiX;
    if (DpiY)
        Params->DpiY = DpiY;

    /* Pen */
    NiStoreRanged(&Params->PenBarrelRightClick, Os.PenMode[NI_PMB_RIGHT_CLICK], 1, 0, 2);
    NiStoreRanged(&Params->PenMode, Os.PenMode[NI_PMB_HOLD_MODE], 1, 1, 3);
    NiStoreRanged(&Params->PenHoldVisualDelay, Os.Pen[NI_PB_WAIT], 300, 100, 1500);
    NiStoreRanged(&Params->PenLongHoldTime, Os.Pen[NI_PB_HOLD], 2300, 600, 4500);
    NiStoreRanged(&Params->PenDoubleTapDistanceTenths, Os.Pen[NI_PB_TAP_DISTANCE], 20, 3, 50);
    NiPenTapLimits(Params);
    NiStoreRanged(&Params->PenDoubleTapTime, Os.Pen[NI_PB_TAP_TIME], 300, 100, 2000);
    NiPenTapLimits(Params);
    NiStoreRanged(&Params->PenFlickMode, Os.Pen[NI_PB_FLICK_MODE], 1, 0, 2);
    NiStoreRanged(&Params->PenFlickTolerance, Os.Pen[NI_PB_FLICK_TOLERANCE], 50, 0, 100);

    /* Touch */
    Params->TouchHoldMode = NiUnsetOr(Os.Touch[NI_TB_HOLD_MODE], 1);

    Value = Os.Touch[NI_TB_HOLD_DELAY];
    if (Value == NI_UNSET)
        Value = 50;
    if (Value <= 100)
        Params->Touch.HoldDelay = NiRoundToInt(NiPercentCurve(Value, 300.0, 200.0, 500.0, 1000.0));

    Value = Os.Touch[NI_TB_TAP_DISTANCE];
    if (Value == NI_UNSET)
        Value = 50;
    if (Value <= 100)
        Params->TouchTaps.MaxDistance = 10 * NiRoundToInt(NiPercentCurve(Value, 31.0, 14.0, 45.0, 13.0));

    /* A higher setting allows a shorter gap, so the curve runs on the complement */
    Value = Os.Touch[NI_TB_TAP_TIME];
    if (Value == NI_UNSET)
        Value = 50;
    if (Value <= 100)
        Params->TouchTaps.MaxGap = NiRoundToInt(NiPercentCurve(100 - Value, 210.0, 90.0, 300.0, 90.0));

    Params->Friction = (double)NiUnsetOr(Os.Touch[NI_TB_FRICTION], 50);
    Params->InertiaEnabled = NiUnsetOr(Os.Touch[NI_TB_INERTIA], 1);

    /* The block reports panning as enabled, the engine keeps the inverse */
    Value = Os.Touch[NI_TB_PANNING];
    Params->PanningDisabled = (Value == NI_UNSET) ? 0 : (Value == 0);

    Params->MobileInertia = NiUnsetOr(Os.Touch[NI_TB_MOBILE_INERTIA], 0);
    Value = Os.Touch[NI_TB_MIN_VELOCITY];
    if (Value == NI_UNSET || Value == 0)
        Params->MinimumVelocity = 0.0;
    else
        Params->MinimumVelocity = (double)Value / 100000.0 * 40000.0 / 800.0;
    Params->ThumbFlick = NiUnsetOr(Os.Touch[NI_TB_THUMB_FLICK], 1);

    /* Mouse metrics and wheel */
    Params->DragCx = GetSystemMetrics(SM_CXDRAG);
    Params->DragCy = GetSystemMetrics(SM_CYDRAG);
    Params->DoubleClickCx = GetSystemMetrics(SM_CXDOUBLECLK);
    Params->DoubleClickCy = GetSystemMetrics(SM_CYDOUBLECLK);
    Params->DoubleClickTime = (LONG)DoubleClickTime;
    Params->WheelChars = (LONG)Os.WheelChars;
    Params->WheelLines = (LONG)Os.WheelLines;

    /* Touchpad */
    Params->TouchpadFriction = (double)NiUnsetOr(Os.Touch[NI_TB_FRICTION], 50);
    Params->TouchpadEnabled = 1;

    /* Prediction falls back to fixed values for each field left unset */
    Params->PredictionLatency = NiUnsetOr(Os.Prediction[1], 8);
    Params->PredictionSampleTime = NiUnsetOr(Os.Prediction[2], 8);
    Params->PredictionHwTimestamp = NiUnsetOr(Os.Prediction[3], 1);
}

/**
 * @brief Default translation and expansion deceleration in HIMETRIC per square millisecond.
 *
 * The friction percentage maps to a factor between 1 and 10, which is then scaled down by 100.
 */
double
NiFrictionDeceleration(
    _In_ const NI_PARAMS *Params)
{
    double Fraction = Params->Friction / 100.0;
    double Factor;

    if (Fraction > 0.5)
        Factor = 3.0 * (2.0 * Fraction - 1.0) + 7.0;
    else
        Factor = 12.0 * Fraction + 1.0;

    return floor(Factor + 0.5) / 100.0;
}
