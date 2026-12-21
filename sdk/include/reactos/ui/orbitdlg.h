/*
 * PROJECT:     ReactOS
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     Orbit colors shared by the shell and common item dialogs
 */

#pragma once

#include <appdark.h>
#include <uxtheme.h>

namespace OrbitDialog
{
const COLORREF Paper = RGB(255, 255, 255);
const COLORREF Panel = RGB(234, 244, 250);
const COLORREF Rule = RGB(166, 198, 219);
const COLORREF Text = RGB(11, 43, 70);

inline
BOOL
Active(VOID)
{
    WCHAR path[MAX_PATH];
    HIGHCONTRASTW contrast = {sizeof(contrast)};
    return IsThemeActive() && !AppDarkIsActive() &&
           SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
           !(contrast.dwFlags & HCF_HIGHCONTRASTON) &&
           SUCCEEDED(GetCurrentThemeName(path, ARRAYSIZE(path), NULL, 0, NULL, 0)) &&
           !lstrcmpiW(PathFindFileNameW(path), L"Orbit.msstyles");
}

inline
HBRUSH
Brush(
    _In_ HDC Dc,
    _In_ COLORREF Color)
{
    SetDCBrushColor(Dc, Color);
    SetBkColor(Dc, Color);
    SetBkMode(Dc, TRANSPARENT);
    SetTextColor(Dc, Text);
    return (HBRUSH)GetStockObject(DC_BRUSH);
}

inline
void
Footer(
    _In_ HDC Dc,
    _In_ RECT Rect,
    _In_ int Top)
{
    Rect.top = Top;
    FillRect(Dc, &Rect, Brush(Dc, Panel));
    Rect.bottom = Top + 1;
    FillRect(Dc, &Rect, Brush(Dc, Rule));
}
}
