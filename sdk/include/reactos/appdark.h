/*
 * PROJECT:     ReactOS
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Dark mode opt in shared by the inbox applications
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Opts the process into dark mode. Call once before the first window.
 * @return FALSE when uxtheme has no dark mode support; the other calls then do nothing.
 */
BOOL
WINAPI
AppDarkInitialize(VOID);

/** @brief TRUE when the process opted into dark mode, by this library or by SetPreferredAppMode. */
BOOL
WINAPI
AppDarkIsAppOptedIn(VOID);

/**
 * @brief Lets a modal dialog follow the user's mode even in a process that did not opt in.
 * @return The previous app mode for AppDarkRestoreAppMode, or -1 when unsupported.
 */
LONG
WINAPI
AppDarkAllowForModal(VOID);

/** @brief Puts back the app mode AppDarkAllowForModal replaced. */
VOID
WINAPI
AppDarkRestoreAppMode(
    _In_ LONG lPrevMode);

/** @brief TRUE when opted in windows should draw dark right now. */
BOOL
WINAPI
AppDarkIsActive(VOID);

/**
 * @brief Opts a top level window or dialog and all its children in.
 * The title bar, dialog colors and standard control themes follow the mode from then on.
 */
VOID
WINAPI
AppDarkAttachWindow(
    _In_ HWND hwnd);

/** @brief Re-applies list and tree view colors after new children were created. */
VOID
WINAPI
AppDarkRefreshWindow(
    _In_ HWND hwnd);

/**
 * @brief Handles WM_SETTINGCHANGE for an attached window.
 * @return TRUE when the message announced a light or dark switch.
 */
BOOL
WINAPI
AppDarkOnSettingChange(
    _In_ HWND hwnd,
    _In_ LPARAM lParam);

/**
 * @brief WM_CTLCOLOR* answer for a window that is not a dialog.
 * @return The brush to return, or NULL in light mode so the message goes to DefWindowProc.
 */
HBRUSH
WINAPI
AppDarkOnCtlColor(
    _In_ UINT uMsg,
    _In_ HDC hdc);

/**
 * @brief One call for a window procedure: handles WM_SETTINGCHANGE and WM_CTLCOLOR*.
 * @return TRUE when *plResult holds the answer and the message is done.
 */
BOOL
WINAPI
AppDarkHandleMessage(
    _In_ HWND hwnd,
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam,
    _Out_ LRESULT* plResult);

/** @brief GetSysColor that answers with the dark palette while dark mode is active. */
COLORREF
WINAPI
AppDarkGetSysColor(
    _In_ INT nIndex);

/** @brief GetSysColorBrush counterpart of AppDarkGetSysColor; the brush must not be deleted. */
HBRUSH
WINAPI
AppDarkGetSysColorBrush(
    _In_ INT nIndex);

#ifdef __cplusplus
}
#endif
