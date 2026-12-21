/*
 * PROJECT:     ReactOS Shell
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     Shell popup bitmap callbacks
 */

#pragma once

static inline VOID
ShellMeasureMenuIcon(
    _Inout_ MEASUREITEMSTRUCT *Measure)
{
    Measure->itemWidth = max(Measure->itemWidth, (UINT)GetSystemMetrics(SM_CXSMICON));
    Measure->itemHeight = max(Measure->itemHeight, (UINT)GetSystemMetrics(SM_CYSMICON));
}

static inline VOID
ShellDrawMenuIcon(
    _In_ const DRAWITEMSTRUCT *Draw,
    _In_ HICON Icon)
{
    const RECT& rc = Draw->rcItem;
    INT cx = GetSystemMetrics(SM_CXSMICON);
    INT cy = GetSystemMetrics(SM_CYSMICON);
    INT x = rc.left + max(0, (rc.right - rc.left - cx) / 2);
    INT y = rc.top + max(0, (rc.bottom - rc.top - cy) / 2);

    DrawIconEx(Draw->hDC, x, y, Icon, cx, cy, 0, NULL, DI_NORMAL);
}
