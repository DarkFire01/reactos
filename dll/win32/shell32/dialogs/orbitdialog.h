/*
 * PROJECT:     ReactOS Shell
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     Content and command area for the Orbit shell dialogs
 */

#pragma once

#include <ui/orbitdlg.h>

namespace OrbitDialog
{
static
int
ControlTop(
    _In_ HWND Dialog,
    _In_ HWND Child)
{
    RECT rect;
    if (!GetWindowRect(Child, &rect))
        return 0;
    MapWindowPoints(NULL, Dialog, (POINT *)&rect, 2);
    return rect.top;
}

static
LRESULT
CALLBACK
ShellProc(
    _In_ HWND Window,
    _In_ UINT Message,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam,
    _In_ UINT_PTR Id,
    _In_ DWORD_PTR Enabled)
{
    if (Message == WM_NCDESTROY)
        RemoveWindowSubclass(Window, ShellProc, Id);
    else if (Message == WM_THEMECHANGED || Message == WM_SETTINGCHANGE)
    {
        SetWindowSubclass(Window, ShellProc, Id, Active());
        InvalidateRect(Window, NULL, TRUE);
    }
    else if (Enabled && (Message == WM_ERASEBKGND || Message == WM_CTLCOLORSTATIC || Message == WM_CTLCOLORBTN))
    {
        HDC dc = (HDC)WParam;
        RECT gap = {0, 0, 0, 5};
        MapDialogRect(Window, &gap);
        int footer = ControlTop(Window, GetDlgItem(Window, IDOK)) - gap.bottom;
        if (Message == WM_ERASEBKGND)
        {
            RECT client;
            GetClientRect(Window, &client);
            int saved = SaveDC(dc);
            FillRect(dc, &client, Brush(dc, Paper));
            Footer(dc, client, footer);
            RestoreDC(dc, saved);
            return TRUE;
        }
        int y = ControlTop(Window, (HWND)LParam);
        return (LRESULT)Brush(dc, y >= footer ? Panel : Paper);
    }
    return DefSubclassProc(Window, Message, WParam, LParam);
}

static
void
Attach(
    _In_ HWND Window)
{
    SetWindowSubclass(Window, ShellProc, 0, Active());
}
}
