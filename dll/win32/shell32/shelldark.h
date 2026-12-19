/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Light and dark color mode helpers for the folder view and its frame
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <uxtheme.h>
#include <vssym32.h>

/* wParam of the WM_THEMECHANGED a light or dark switch sends */
#define SHELL32_THEMECHANGED_LIGHT  ((WPARAM)(LONG_PTR)-3)
#define SHELL32_THEMECHANGED_DARK   ((WPARAM)(LONG_PTR)-4)

/* lParam that goes with it */
#define SHELL32_THEMECHANGED_FLAGS  3

/* Modes SetPreferredAppMode takes */
#define SHELL32_APPMODE_DEFAULT     0
#define SHELL32_APPMODE_ALLOWDARK   1

/* uxtheme exports these by ordinal only */
EXTERN_C
VOID
WINAPI
RefreshImmersiveColorPolicyState(VOID);

EXTERN_C
BOOL
WINAPI
GetIsImmersiveColorUsingHighContrast(
    _In_ ULONG CacheMode);

EXTERN_C
BOOL
WINAPI
ShouldAppsUseDarkMode(VOID);

EXTERN_C
BOOL
WINAPI
AllowDarkModeForWindow(
    _In_ HWND hwnd,
    _In_ BOOL fAllow);

EXTERN_C
LONG
WINAPI
SetPreferredAppMode(
    _In_ LONG Mode);

EXTERN_C
BOOL
WINAPI
IsDarkModeAllowedForWindow(
    _In_opt_ HWND hwnd);

EXTERN_C
BOOL
WINAPI
IsDarkModeAllowedForApp(VOID);

/**
 * @brief Tells whether a WM_SETTINGCHANGE announces a light, dark or accent change.
 * Refreshes the cached uxtheme policy state when it does.
 */
inline
BOOL
Shell32IsColorSchemeChange(
    _In_ UINT uMsg,
    _In_ LPARAM lParam)
{
    BOOL fChange = FALSE;

    if (uMsg == WM_SETTINGCHANGE && lParam &&
        CompareStringOrdinal((PCWSTR)lParam, -1, L"ImmersiveColorSet", -1, TRUE) == CSTR_EQUAL)
    {
        RefreshImmersiveColorPolicyState();
        fChange = TRUE;
    }

    GetIsImmersiveColorUsingHighContrast(TRUE);
    return fChange;
}

/** @brief TRUE when a window opted into dark mode should draw dark. */
inline
BOOL
Shell32UsesDarkAppTheme(
    _In_ HWND hwnd)
{
    return IsDarkModeAllowedForWindow(hwnd) &&
           ShouldAppsUseDarkMode() &&
           !GetIsImmersiveColorUsingHighContrast(FALSE);
}

inline
COLORREF
Shell32ViewColor(
    _In_ HWND hwnd,
    _In_ PCWSTR pszClass,
    _In_ int iProp,
    _In_ int iSysColor)
{
    COLORREF cr;
    HTHEME hTheme = OpenThemeData(hwnd, pszClass);
    if (hTheme)
    {
        HRESULT hr = GetThemeColor(hTheme, 0, 0, iProp, &cr);
        CloseThemeData(hTheme);
        if (SUCCEEDED(hr))
        {
            COLORREF crLight = iSysColor == COLOR_WINDOWTEXT ? RGB(0, 0, 0) : RGB(255, 255, 255);
            if (cr != crLight || !Shell32UsesDarkAppTheme(hwnd))
                return cr;
        }
    }

    if (Shell32UsesDarkAppTheme(hwnd))
        return iSysColor == COLOR_WINDOWTEXT ? RGB(255, 255, 255) : RGB(25, 25, 25);
    return GetSysColor(iSysColor);
}

inline
BOOL
Shell32EraseView(
    _In_ HWND hwnd,
    _In_ HDC hdc)
{
    if (!Shell32UsesDarkAppTheme(hwnd))
        return FALSE;

    RECT rc;
    GetClientRect(hwnd, &rc);
    COLORREF cr = Shell32ViewColor(hwnd, L"Explorer::ItemsView", TMT_FILLCOLOR, COLOR_WINDOW);
    SHFillRectClr(hdc, &rc, cr);
    return TRUE;
}
