/*
 * PROJECT:     ReactOS user32.dll
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Window management calls the Windows 10 shell makes
 */

#include <user32.h>
#include <userdpi.h>

UINT WINAPI GetDpiForSystem(VOID);
UINT WINAPI GetDpiForWindow(_In_ HWND hwnd);

/* EnablePerMonitorDialogScaling turns this on for the process */
BOOL gfPerMonitorDialogScaling = FALSE;

/*
 * @implemented
 */
BOOL
WINAPI
RegisterWindowArrangementCallout(
    _In_ HWND hWnd,
    _In_ BOOL bRegister)
{
    return (BOOL)NtUserCallHwndParam(hWnd, (DWORD_PTR)bRegister, HWNDPARAM_ROUTINE_REGISTERWINDOWARRANGEMENTCALLOUT);
}

/*
 * @implemented
 */
BOOL
WINAPI
EnableShellWindowManagementBehavior(
    _In_ DWORD dwMask,
    _In_ DWORD dwValues)
{
    return (BOOL)NtUserCallTwoParam(dwMask, dwValues, TWOPARAM_ROUTINE_ENABLESHELLWINDOWMANAGEMENTBEHAVIOR);
}

/*
 * @implemented
 */
HWND
WINAPI
GetModernAppWindow(
    _In_ HWND hWnd)
{
    return (HWND)NtUserCallHwnd(hWnd, HWND_ROUTINE_GETMODERNAPPWINDOW);
}

/*
 * @implemented
 */
BOOL
WINAPI
GetWindowTrackInfoAsync(
    _In_ HWND hWnd)
{
    return NtUserCallHwndLock(hWnd, HWNDLOCK_ROUTINE_GETWINDOWTRACKINFOASYNC);
}

/*
 * @implemented
 */
BOOL
WINAPI
EnablePerMonitorMenuScaling(VOID)
{
    return (BOOL)NtUserCallNoParam(NOPARAM_ROUTINE_ENABLEPERMONITORMENUSCALING);
}

/*
 * @implemented
 */
BOOL
WINAPI
EnablePerMonitorDialogScaling(VOID)
{
    gfPerMonitorDialogScaling = TRUE;
    return TRUE;
}

/* Reads one of the shell's window flags */
static
BOOL
IntGetShellFlag(
    _In_ HWND hWnd,
    _In_ ULONG Flag)
{
    PWND pWnd = ValidateHwnd(hWnd);

    if (!pWnd)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    return (pWnd->ShellFlags & Flag) != 0;
}

/*
 * @implemented
 */
BOOL
WINAPI
IsShellFrameWindow(
    _In_ HWND hWnd)
{
    return IntGetShellFlag(hWnd, WNDSF_SHELLFRAME);
}

/*
 * @implemented
 */
BOOL
WINAPI
IsShellManagedWindow(
    _In_ HWND hWnd)
{
    return IntGetShellFlag(hWnd, WNDSF_SHELLMANAGED);
}

/**
 * @brief
 * The resolution a window's contents are laid out for, as seen by its own awareness.
 */
UINT
WINAPI
GetWindowDPI(
    _In_ HWND hWnd)
{
    PWND pWnd = hWnd ? ValidateHwnd(hWnd) : NULL;

    if (!pWnd)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }

    switch (pWnd->DpiAwareness)
    {
        case USER_DPI_UNAWARE:
        case USER_DPI_UNAWARE_GDISCALED:
            return USER_DEFAULT_SCREEN_DPI;

        case USER_DPI_SYSTEM_AWARE:
            return GetDpiForSystem();

        case USER_DPI_PER_MONITOR_AWARE:
        case USER_DPI_PER_MONITOR_AWARE_V2:
            if (NtUserIsChildWindowDpiMessageEnabled(hWnd))
                return GetDpiForWindow(hWnd);
            return GetDpiForSystem();
    }
    return 0;
}

/*
 * @implemented
 */
BOOL
WINAPI
IsThreadDesktopComposited(VOID)
{
    /* A thread that cannot become a GUI thread has nothing drawn uncomposited */
    if (!NtCurrentTeb()->Win32ThreadInfo && !NtUserGetThreadState(THREADSTATE_GETTHREADINFO))
        return TRUE;

    return (BOOL)NtUserGetThreadState(THREADSTATE_DESKTOPCOMPOSITED);
}
