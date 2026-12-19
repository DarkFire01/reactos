/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later
 * PURPOSE:     Last thread changes during ExitThread
 */

#include "precomp.h"

static HANDLE ReleasePeer;

static
DWORD
WINAPI
WaitForRelease(
    _In_opt_ PVOID Parameter)
{
    UNREFERENCED_PARAMETER(Parameter);
    return WaitForSingleObject(ReleasePeer, 10000);
}

static
VOID
WINAPI
LeaveLastThread(
    _In_ PVOID Peer)
{
    if (!SetEvent(ReleasePeer) || WaitForSingleObject(Peer, 5000) != WAIT_OBJECT_0)
        ExitProcess(2);
}

START_TEST(ExitThread)
{
    DWORD (WINAPI *Alloc)(PFLS_CALLBACK_FUNCTION);
    BOOL (WINAPI *SetValue)(DWORD, PVOID);
    HMODULE Kernel = GetModuleHandleW(L"kernel32.dll");
    WCHAR Path[MAX_PATH];
    WCHAR Command[] = L"kernel32_apitest.exe ExitThread child";
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    DWORD Code, Length;
    char **Args;

    Alloc = (void *)GetProcAddress(Kernel, "FlsAlloc");
    SetValue = (void *)GetProcAddress(Kernel, "FlsSetValue");
    if (!Alloc || !SetValue)
    {
        skip("FLS is unavailable\n");
        return;
    }

    if (winetest_get_mainargs(&Args) == 3 && !strcmp(Args[2], "child"))
    {
        DWORD Slot = Alloc(LeaveLastThread);
        HANDLE Peer;

        ReleasePeer = CreateEventW(NULL, FALSE, FALSE, NULL);
        if (!ReleasePeer || Slot == FLS_OUT_OF_INDEXES)
            ExitProcess(3);
        Peer = CreateThread(NULL, 0, WaitForRelease, NULL, 0, NULL);
        if (!Peer || !SetValue(Slot, Peer))
            ExitProcess(4);
        ExitThread(42);
    }

    Length = GetModuleFileNameW(NULL, Path, ARRAYSIZE(Path));
    if (!Length || Length >= ARRAYSIZE(Path) ||
        !CreateProcessW(Path, Command, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Process))
    {
        ok(0, "Could not start child, error %lu\n", GetLastError());
        return;
    }

    CloseHandle(Process.hThread);
    if (WaitForSingleObject(Process.hProcess, 15000) == WAIT_OBJECT_0)
    {
        Code = 0;
        ok(GetExitCodeProcess(Process.hProcess, &Code), "GetExitCodeProcess failed\n");
        ok(Code == 42, "Expected 42, got %#lx\n", Code);
    }
    else
    {
        ok(0, "Child did not exit\n");
        TerminateProcess(Process.hProcess, 1);
    }
    CloseHandle(Process.hProcess);
}
