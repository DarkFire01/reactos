/*
 * PROJECT:     ReactOS Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Popup placement and minimize rectangles the shell asks for
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserWinpos);

#ifndef TPM_WORKAREA
#define TPM_WORKAREA            0x00010000
#endif

/* Flags CalculatePopupWindowPosition accepts */
#define POPUP_VALID_FLAGS       0x0001FDFF

/* Marks a placement asked for by CalculatePopupWindowPosition rather than by a menu */
#define POPUP_FROM_CALCULATE    0x00020000

/* Sides of the excluded rectangle a popup may move to */
#define POPUP_TRY_LEFT          0
#define POPUP_TRY_ABOVE         1
#define POPUP_TRY_RIGHT         2
#define POPUP_TRY_BELOW         3
#define POPUP_TRY_IN_PLACE      4

/**
 * @brief
 * Tries a popup position, moved next to one side of the excluded rectangle.
 *
 * @return
 * TRUE when the popup fits the work area that way and stays clear of the excluded rectangle.
 */
static
BOOL
IntTryPopupPosition(
    _In_ ULONG Side,
    _In_ LONG x,
    _In_ LONG y,
    _In_ LONG cx,
    _In_ LONG cy,
    _In_ const RECTL *Exclude,
    _In_ const RECTL *Work,
    _Out_ PPOINT Pos)
{
    RECTL Popup, Overlap;

    switch (Side)
    {
        case POPUP_TRY_LEFT:
            x = Exclude->left - cx;
            if (x < Work->left)
                return FALSE;
            break;

        case POPUP_TRY_ABOVE:
            y = Exclude->top - cy;
            if (y < Work->top)
                return FALSE;
            break;

        case POPUP_TRY_RIGHT:
            x = Exclude->right;
            if (x + cx > Work->right)
                return FALSE;
            break;

        case POPUP_TRY_BELOW:
            y = Exclude->bottom;
            if (y + cy > Work->bottom)
                return FALSE;
            break;
    }

    Pos->x = x;
    Pos->y = y;
    Popup.left = x;
    Popup.top = y;
    Popup.right = x + cx;
    Popup.bottom = y + cy;
    return !RECTL_bIntersectRect(&Overlap, &Popup, Exclude);
}

/**
 * @brief
 * Keeps a popup on its monitor and out of the excluded rectangle.
 *
 * @return
 * The position, each coordinate cut to 16 bits the way Windows packs it.
 */
static
POINT
IntFindBestPopupPosition(
    _In_ LONG x,
    _In_ LONG y,
    _In_ LONG cx,
    _In_ LONG cy,
    _In_opt_ const RECTL *ExcludeRect,
    _In_ UINT Flags,
    _In_ PMONITOR Monitor,
    _In_ POINT Anchor)
{
    RECTL Bounds, Work, Exclude;
    ULONG Order[4], First, Index;
    POINT Pos;

    Work = *(PRECTL)&Monitor->rcWork;
    if ((Flags & TPM_WORKAREA) || RECTL_bPointInRect(&Work, Anchor.x, Anchor.y))
        Bounds = Work;
    else
        Bounds = *(PRECTL)&Monitor->rcMonitor;

    if (ExcludeRect)
    {
        RECTL_bIntersectRect(&Exclude, ExcludeRect, &Bounds);
    }
    else
    {
        Exclude.left = Exclude.right = x;
        Exclude.top = Exclude.bottom = y;
    }

    /* Pull the popup back onto the monitor */
    if (x + cx > Bounds.right)
        x = Bounds.right - cx;
    if (x < Bounds.left)
        x = Bounds.left;
    if ((Flags & TPM_RIGHTALIGN) && x + cx > Bounds.right)
        x = Bounds.right - cx;

    if (y + cy > Bounds.bottom)
    {
        if ((Flags & (TPM_VCENTERALIGN | POPUP_FROM_CALCULATE)) || y - cy < Bounds.top || y >= Bounds.bottom)
            y = Bounds.bottom - cy;
        else
            y -= cy;
    }
    if (y < Bounds.top)
        y = Bounds.top;
    if ((Flags & TPM_BOTTOMALIGN) && (Flags & POPUP_FROM_CALCULATE) && y + cy > Bounds.bottom)
        y = Bounds.bottom - cy;

    if (!IntTryPopupPosition(POPUP_TRY_IN_PLACE, x, y, cx, cy, &Exclude, &Work, &Pos))
    {
        /* The preferred axis goes first, each side in the order the alignment hints at */
        First = (Flags & TPM_VERTICAL) ? 2 : 0;
        Order[First] = (Flags & TPM_RIGHTALIGN) ? POPUP_TRY_LEFT : POPUP_TRY_RIGHT;
        Order[First + 1] = POPUP_TRY_RIGHT - Order[First];
        Order[2 - First] = (Flags & TPM_BOTTOMALIGN) ? POPUP_TRY_ABOVE : POPUP_TRY_BELOW;
        Order[3 - First] = (POPUP_TRY_ABOVE + POPUP_TRY_BELOW) - Order[2 - First];

        Pos.x = x;
        Pos.y = y;
        for (Index = 0; Index < ARRAYSIZE(Order); Index++)
        {
            POINT Tried;

            if (IntTryPopupPosition(Order[Index], x, y, cx, cy, &Exclude, &Work, &Tried))
            {
                Pos = Tried;
                break;
            }
        }
    }

    Pos.x = (SHORT)Pos.x;
    Pos.y = (SHORT)Pos.y;
    return Pos;
}

/**
 * @brief
 * Places a popup of a given size at an anchor point, keeping it on screen and clear of an
 * excluded rectangle.
 */
BOOL
APIENTRY
NtUserCalculatePopupWindowPosition(
    _In_ const POINT *pAnchor,
    _In_ const SIZE *pWindowSize,
    _In_ UINT uFlags,
    _In_opt_ RECT *pExcludeRect,
    _Out_ RECT *pPopupWindowPosition)
{
    POINT Anchor, Pos;
    SIZE Size;
    RECTL Exclude, Result;
    PMONITOR Monitor;
    LONG x, y;
    BOOL Ret = FALSE;

    UserEnterShared();

    if (uFlags & ~POPUP_VALID_FLAGS)
    {
        EngSetLastError(ERROR_INVALID_FLAGS);
        goto Exit;
    }
    if (!pPopupWindowPosition)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    _SEH2_TRY
    {
        if (pExcludeRect)
        {
            ProbeForRead(pExcludeRect, sizeof(Exclude), sizeof(ULONG));
            Exclude = *(PRECTL)pExcludeRect;
        }
        ProbeForRead(pWindowSize, sizeof(Size), sizeof(ULONG));
        Size = *pWindowSize;
        ProbeForRead(pAnchor, sizeof(Anchor), sizeof(ULONG));
        Anchor = *pAnchor;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        _SEH2_YIELD(goto Exit);
    }
    _SEH2_END;

    if (Size.cx < 0 || Size.cy < 0)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    Monitor = UserMonitorFromPoint(Anchor, MONITOR_DEFAULTTONEAREST);
    if (!Monitor)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    x = Anchor.x;
    y = Anchor.y;
    if (uFlags & TPM_CENTERALIGN)
        x -= Size.cx / 2;
    else if (uFlags & TPM_RIGHTALIGN)
        x -= Size.cx;
    if (uFlags & TPM_VCENTERALIGN)
        y -= Size.cy / 2;
    else if (uFlags & TPM_BOTTOMALIGN)
        y -= Size.cy;

    Pos = IntFindBestPopupPosition(x,
                                   y,
                                   Size.cx,
                                   Size.cy,
                                   pExcludeRect ? &Exclude : NULL,
                                   uFlags | POPUP_FROM_CALCULATE,
                                   Monitor,
                                   Anchor);

    Result.left = Pos.x;
    Result.top = Pos.y;
    Result.right = Pos.x + Size.cx;
    Result.bottom = Pos.y + Size.cy;

    _SEH2_TRY
    {
        ProbeForWrite(pPopupWindowPosition, sizeof(Result), sizeof(ULONG));
        *(PRECTL)pPopupWindowPosition = Result;
        Ret = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
    }
    _SEH2_END;

Exit:
    UserLeave();
    return Ret;
}

/* Whether a Windows 3.1 style window shows on the taskbar */
static
BOOL
IntIsLegacyTrayWindow(
    _In_ PWND Window)
{
    PWND Owner = Window->spwndOwner;

    if (!Owner)
        return TRUE;
    if (Owner->state2 & WNDS2_WIN40COMPAT)
        return FALSE;
    if (Owner->ExStyle & WS_EX_TOOLWINDOW)
        return TRUE;
    return !(Owner->style & WS_VISIBLE);
}

/* Whether the taskbar shows a button for the window, so the shell knows its minimize spot */
static
BOOL
IntIsTrayWindow(
    _In_ PWND Window)
{
    PDESKTOP Desktop = Window->head.rpdesk;

    if (!Desktop)
        return FALSE;
    if (!ISITHOOKED(WH_SHELL) && IsListEmpty(&Desktop->ShellHookWindows))
        return FALSE;
    if (!IntIsTopLevelWindow(Window))
        return FALSE;

    if (Window->ExStyle & WS_EX_APPWINDOW)
        return TRUE;
    if (Window->ExStyle & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE))
        return FALSE;

    if (Window->state2 & WNDS2_WIN40COMPAT)
    {
        if (!Window->spwndOwner)
            return TRUE;
        if (Window->spwndOwner->state2 & WNDS2_WIN40COMPAT)
            return FALSE;
    }

    if ((Window->state2 & WNDS2_FULLSCREEN) ||
        ((Window->style & (WS_SYSMENU | WS_MINIMIZEBOX)) &&
         ((Window->style & WS_CAPTION) || (Window->style & WS_MINIMIZE))))
    {
        return IntIsLegacyTrayWindow(Window);
    }
    return FALSE;
}

/* Asks the shell hook and the shell's windows where the window's taskbar button is */
static
BOOL
co_IntSendMinRectMessages(
    _In_ PWND Window,
    _Inout_ PRECT Rect)
{
    HWND hWnd = UserHMGetHandle(Window);
    HWND *List, *Cursor;
    ULONG_PTR Result;
    BOOL Ret = FALSE;

    if (ISITHOOKED(WH_SHELL))
    {
        co_HOOK_CallHooks(WH_SHELL, HSHELL_GETMINRECT, (WPARAM)hWnd, (LPARAM)Rect);
        Ret = TRUE;
    }

    List = UserBuildShellHookHwndList(Window->head.rpdesk);
    if (!List)
        return Ret;

    for (Cursor = List; *Cursor; Cursor++)
    {
        if (co_IntSendMessageTimeout(*Cursor,
                                     WM_KLUDGEMINRECT,
                                     (WPARAM)hWnd,
                                     (LPARAM)Rect,
                                     SMTO_NORMAL,
                                     100,
                                     &Result))
        {
            Ret = TRUE;
        }
    }

    ExFreePoolWithTag(List, USERTAG_WINDOWLIST);
    return Ret;
}

/**
 * @brief
 * The rectangle a window minimizes into: its taskbar button, or its icon position.
 */
BOOL
APIENTRY
NtUserGetWindowMinimizeRect(
    _In_ HWND hWnd,
    _Out_ LPRECT lpRect)
{
    PWND Window;
    RECT Rect = { 0, 0, 0, 0 };
    USER_REFERENCE_ENTRY Ref;
    BOOL Ret = FALSE;

    UserEnterExclusive();

    Window = UserGetWindowObject(hWnd);
    if (!Window || UserIsDesktopWindow(Window) || UserIsMessageWindow(Window))
        goto Exit;

    if (!lpRect)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    UserRefObjectCo(Window, &Ref);

    if (IntIsTrayWindow(Window))
    {
        Ret = co_IntSendMinRectMessages(Window, &Rect);
    }
    else
    {
        POINT Pos;

        if (Window->InternalPos.flags & WPF_MININIT)
            Pos = Window->InternalPos.IconPos;
        else
            WinPosFindIconPos(Window, &Pos);

        Rect.left = Pos.x;
        Rect.top = Pos.y;
        Rect.right = Pos.x + UserGetSystemMetrics(SM_CXMINIMIZED);
        Rect.bottom = Pos.y + UserGetSystemMetrics(SM_CYMINIMIZED);
        Ret = TRUE;
    }

    UserDerefObjectCo(Window);

    if (Ret)
    {
        _SEH2_TRY
        {
            ProbeForWrite(lpRect, sizeof(*lpRect), sizeof(ULONG));
            *lpRect = Rect;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            SetLastNtError(_SEH2_GetExceptionCode());
            Ret = FALSE;
        }
        _SEH2_END;
    }

Exit:
    UserLeave();
    return Ret;
}
