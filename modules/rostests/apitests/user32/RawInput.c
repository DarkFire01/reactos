/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later
 * PURPOSE:     Raw mouse registration and delivery to a worker thread
 */

#include "precomp.h"

static
VOID
TestQueueWait(VOID)
{
    HANDLE Event;
    DWORD Status;
    MSG Msg;

    Event = CreateEventW(NULL, TRUE, TRUE, NULL);
    ok(Event != NULL, "CreateEvent failed with %lu\n", GetLastError());
    if (!Event)
        return;

    /* A completed wait must leave previously reported input in the queue. */
    PeekMessageW(&Msg, NULL, 0, 0, PM_NOREMOVE);
    ok(PostThreadMessageW(GetCurrentThreadId(), WM_APP, 0, 0), "PostThreadMessage failed\n");
    Status = GetQueueStatus(QS_POSTMESSAGE);
    ok_long(HIWORD(Status), QS_POSTMESSAGE);
    ok_long(MsgWaitForMultipleObjects(1, &Event, FALSE, 1000, QS_POSTMESSAGE), WAIT_OBJECT_0);
    Status = GetQueueStatus(QS_POSTMESSAGE);
    ok_long(HIWORD(Status), QS_POSTMESSAGE);
    ok(PeekMessageW(&Msg, NULL, WM_APP, WM_APP, PM_REMOVE), "Missing posted message\n");
    CloseHandle(Event);
}

static
VOID
TestRegistrationScope(VOID)
{
    WCHAR Path[MAX_PATH], Command[] = L"user32_apitest.exe RawInput child";
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Child;
    RAWINPUTDEVICE Device = { 1, 2, 0, NULL };
    RAWINPUTDEVICE Registered;
    UINT Count = 1;
    DWORD Result;

    Device.hwndTarget = CreateWindowW(L"Message", NULL, 0, 0, 0, 0, 0,
                                      HWND_MESSAGE, NULL, NULL, NULL);
    ok(Device.hwndTarget != NULL, "CreateWindow failed with %lu\n", GetLastError());
    if (!Device.hwndTarget)
        return;

    ok(RegisterRawInputDevices(&Device, 1, sizeof(Device)), "Registration failed with %lu\n", GetLastError());
    if (GetModuleFileNameW(NULL, Path, _countof(Path)) &&
        CreateProcessW(Path, Command, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Child))
    {
        CloseHandle(Child.hThread);
        ok_int(WaitForSingleObject(Child.hProcess, 10000), WAIT_OBJECT_0);
        if (GetExitCodeProcess(Child.hProcess, &Result))
            ok_long(Result, 0);
        else
            ok(0, "GetExitCodeProcess failed with %lu\n", GetLastError());
        CloseHandle(Child.hProcess);
    }
    else
    {
        skip("Could not start child process, error %lu\n", GetLastError());
    }

    Result = GetRegisteredRawInputDevices(&Registered, &Count, sizeof(Registered));
    ok_long(Result, 1);
    if (Result == 1)
        ok_ptr(Registered.hwndTarget, Device.hwndTarget);

    DestroyWindow(Device.hwndTarget);
    Device.hwndTarget = NULL;
    Device.dwFlags = RIDEV_REMOVE;
    ok(RegisterRawInputDevices(&Device, 1, sizeof(Device)), "Removal failed with %lu\n", GetLastError());
    ok_long(GetRegisteredRawInputDevices(NULL, &Count, sizeof(Device)), 0);
    ok_long(Count, 0);
}

static
DWORD
WINAPI
ReadMouse(
    _In_ LPVOID Parameter)
{
    RAWINPUTDEVICE Device = { 1, 2, 0, NULL };
    RAWINPUT Packets[16];
    HWND Target;
    DWORD Start, Wait;
    UINT Count, Size, i;
    BOOL Moved = FALSE;

    Target = CreateWindowW(L"Message", NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL);
    ok(Target != NULL, "CreateWindow failed with %lu\n", GetLastError());
    if (!Target)
        return 1;

    Device.hwndTarget = Target;
    if (!RegisterRawInputDevices(&Device, 1, sizeof(Device)))
    {
        ok(0, "Registration failed with %lu\n", GetLastError());
        DestroyWindow(Target);
        return 1;
    }

    ok_ptr(GetForegroundWindow(), Parameter);
    trace("Move the mouse over the foreground window\n");
    Start = GetTickCount();
    while (!Moved && GetTickCount() - Start < 10000)
    {
        if (!(HIWORD(GetQueueStatus(QS_RAWINPUT)) & QS_RAWINPUT))
        {
            Wait = MsgWaitForMultipleObjects(0, NULL, FALSE, 500, QS_RAWINPUT);
            if (Wait == WAIT_TIMEOUT)
                continue;
            ok_long(Wait, WAIT_OBJECT_0);
            if (Wait != WAIT_OBJECT_0)
                break;
        }

        Size = sizeof(Packets);
        Count = GetRawInputBuffer(Packets, &Size, sizeof(RAWINPUTHEADER));
        ok(Count <= _countof(Packets), "Unexpected packet count %u\n", Count);
        if (Count > _countof(Packets))
            break;

        for (i = 0; i < Count; i++)
        {
            const RAWINPUT *Packet = &Packets[i];
            ok_long(Packet->header.dwType, RIM_TYPEMOUSE);
            ok_long(Packet->header.wParam, RIM_INPUT);
            if (!(Packet->data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) &&
                (Packet->data.mouse.lLastX || Packet->data.mouse.lLastY))
            {
                Moved = TRUE;
            }
        }
    }

    Device.hwndTarget = NULL;
    Device.dwFlags = RIDEV_REMOVE;
    ok(RegisterRawInputDevices(&Device, 1, sizeof(Device)), "Removal failed with %lu\n", GetLastError());
    DestroyWindow(Target);
    return Moved ? 0 : 1;
}

static
VOID
TestMouseWorker(VOID)
{
    HWND Window;
    HANDLE Worker;
    DWORD Result;
    MSG Msg;

    Window = CreateWindowW(L"STATIC", L"Move the mouse", WS_VISIBLE | WS_OVERLAPPEDWINDOW,
                           CW_USEDEFAULT, CW_USEDEFAULT, 400, 240, NULL, NULL, NULL, NULL);
    if (!Window || !SetForegroundWindow(Window))
    {
        skip("Cannot obtain foreground focus\n");
        if (Window)
            DestroyWindow(Window);
        return;
    }

    Worker = CreateThread(NULL, 0, ReadMouse, Window, 0, NULL);
    ok(Worker != NULL, "CreateThread failed with %lu\n", GetLastError());
    if (Worker)
    {
        while (MsgWaitForMultipleObjects(1, &Worker, FALSE, 15000, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
        {
            while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
                DispatchMessageW(&Msg);
        }
        ok(GetExitCodeThread(Worker, &Result) && Result == 0, "No relative mouse movement received\n");
        CloseHandle(Worker);
    }
    DestroyWindow(Window);
}

START_TEST(RawInput)
{
    char **Argv;
    int Argc = winetest_get_mainargs(&Argv);

    if (Argc >= 3 && !strcmp(Argv[2], "child"))
    {
        RAWINPUTDEVICE Device = { 1, 2, 0, NULL };
        UINT Count = 0;

        ok_long(GetRegisteredRawInputDevices(NULL, &Count, sizeof(Device)), 0);
        ok_long(Count, 0);
        ok(RegisterRawInputDevices(&Device, 1, sizeof(Device)), "Child registration failed with %lu\n", GetLastError());
        return;
    }

    TestQueueWait();
    TestRegistrationScope();

    /* Run with "RawInput mouse" and a relative mouse device. */
    if (Argc >= 3 && !strcmp(Argv[2], "mouse"))
        TestMouseWorker();
}
