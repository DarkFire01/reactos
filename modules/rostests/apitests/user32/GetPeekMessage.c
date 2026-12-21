/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Test for GetMessage/PeekMessage
 * PROGRAMMERS:     Thomas Faber <thomas.faber@reactos.org>
 */

#include "precomp.h"

void Test_GetMessage(HWND hWnd)
{
    MSG msg;

    SetLastError(DNS_ERROR_RCODE_NXRRSET);

    ok(GetMessage(&msg, hWnd, 0, 0) == -1, "\n");
    ok(GetLastError() == ERROR_INVALID_WINDOW_HANDLE, "GetLastError() = %lu\n", GetLastError());
}

void Test_PeekMessage(HWND hWnd)
{
    MSG msg;

    SetLastError(DNS_ERROR_RCODE_NXRRSET);

    ok(PeekMessage(&msg, hWnd, 0, 0, PM_NOREMOVE) == 0, "\n");
    ok(GetLastError() == ERROR_INVALID_WINDOW_HANDLE, "GetLastError() = %lu\n", GetLastError());
}

static
BOOL
WaitForTimer(
    _In_ HWND Window,
    _In_ UINT_PTR Id)
{
    DWORD Start = GetTickCount();

    if (!SetTimer(Window, Id, USER_TIMER_MINIMUM, NULL))
        return FALSE;

    do
    {
        MsgWaitForMultipleObjectsEx(0, NULL, 50, QS_TIMER, MWMO_INPUTAVAILABLE);
        if (HIWORD(GetQueueStatus(QS_TIMER)) & QS_TIMER)
            return TRUE;
    } while (GetTickCount() - Start < 2000);

    return FALSE;
}

static
VOID
TestTimerWake(VOID)
{
    HWND Window;
    MSG Msg = {0};
    DWORD Status;

    Window = CreateWindowW(L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL);
    ok(Window != NULL, "Failed to create a timer window\n");
    if (!Window)
        return;

    ok(WaitForTimer(Window, 1), "Timer did not become ready\n");
    ok(SetTimer(Window, 5, 60000, NULL) != 0, "Failed to create second timer\n");
    ok(KillTimer(Window, 5), "Failed to cancel second timer\n");
    ok_hex(HIWORD(GetQueueStatus(QS_TIMER)), QS_TIMER);
    ok(KillTimer(Window, 1), "Failed to cancel ready timer\n");
    ok_hex(GetQueueStatus(QS_TIMER), 0);
    ok(!PeekMessageW(&Msg, Window, WM_TIMER, WM_TIMER, PM_REMOVE), "Canceled timer delivered\n");

    ok(WaitForTimer(Window, 2), "Timer did not become ready\n");
    ok(SetTimer(Window, 2, 60000, NULL) != 0, "Failed to restart timer\n");
    ok_hex(GetQueueStatus(QS_TIMER), 0);
    ok(!PeekMessageW(&Msg, Window, WM_TIMER, WM_TIMER, PM_REMOVE), "Old expiration delivered\n");
    ok(KillTimer(Window, 2), "Failed to cancel restarted timer\n");

    ok(WaitForTimer(Window, 3), "Timer did not become ready\n");
    ok(PeekMessageW(&Msg, Window, WM_TIMER, WM_TIMER, PM_NOREMOVE), "Missing timer message\n");
    ok(KillTimer(Window, 3), "Failed to cancel timer after peek\n");
    ok(PeekMessageW(&Msg, Window, WM_TIMER, WM_TIMER, PM_REMOVE), "Lost queued timer message\n");
    ok_int(Msg.wParam, 3);

    ok(WaitForTimer(Window, 4), "Timer did not become ready\n");
    ok(DestroyWindow(Window), "Failed to destroy timer window\n");
    ok_hex(GetQueueStatus(QS_TIMER), 0);
    Status = MsgWaitForMultipleObjectsEx(0, NULL, 0, QS_TIMER, MWMO_INPUTAVAILABLE);
    ok_hex(Status, WAIT_TIMEOUT);
}

static
VOID
TestQuitWake(VOID)
{
    MSG Msg = {0};
    DWORD Result, Error;
    HANDLE Handles[MAXIMUM_WAIT_OBJECTS] = {0};

    PostQuitMessage(42);
    PostQuitMessage(43);
    SetLastError(0);
    Result = MsgWaitForMultipleObjectsEx(ARRAYSIZE(Handles), Handles, 0, QS_POSTMESSAGE, MWMO_INPUTAVAILABLE);
    Error = GetLastError();
    ok_hex(Result, WAIT_FAILED);
    ok_int(Error, ERROR_INVALID_PARAMETER);
    ok(PeekMessageW(&Msg, NULL, WM_QUIT, WM_QUIT, PM_REMOVE), "Missing quit message\n");
    ok_int(Msg.message, WM_QUIT);
    ok_int(Msg.wParam, 43);
    ok(!PeekMessageW(&Msg, NULL, WM_QUIT, WM_QUIT, PM_REMOVE), "Duplicate quit message\n");
    Result = MsgWaitForMultipleObjectsEx(0, NULL, 0, QS_POSTMESSAGE, MWMO_INPUTAVAILABLE);
    ok_hex(Result, WAIT_TIMEOUT);
}

START_TEST(GetPeekMessage)
{
    HWND hWnd = CreateWindowExW(0, L"EDIT", L"miau", 0, CW_USEDEFAULT, CW_USEDEFAULT,
        CW_USEDEFAULT, CW_USEDEFAULT, NULL, NULL, GetModuleHandle(NULL), NULL);
    ok(hWnd != INVALID_HANDLE_VALUE, "\n");
    /* make sure we pass an invalid handle to GetMessage/PeekMessage */
    ok(DestroyWindow(hWnd), "\n");

    Test_GetMessage(hWnd);
    Test_PeekMessage(hWnd);
    TestTimerWake();
    TestQuitWake();
}
