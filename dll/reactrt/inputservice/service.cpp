/*
 * PROJECT:     ReactOS Input Service
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Entry points of InputService.dll, for ctfmon's input service thread and for svchost
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "inputservice.hpp"

#include <locale.h>
#include <stdlib.h>

namespace
{
    HANDLE IsvProcessorHandle;
    DWORD IsvProcessorThreadId;

    SERVICE_STATUS_HANDLE IsvStatusHandle;
    SERVICE_STATUS IsvStatus;
    DWORD IsvCheckPoint = 1;
    HANDLE IsvStopEvent;
    HANDLE IsvStopWait;

    /* "SystemFlags:" followed by the flags in hex, as ctfmon passes them */
    ULONG
    IsvSystemFlags(
        _In_ DWORD ArgumentCount,
        _In_reads_(ArgumentCount) LPWSTR *Arguments)
    {
        static const WCHAR Prefix[] = L"SystemFlags:";
        const INT PrefixLength = ARRAYSIZE(Prefix) - 1;
        ULONG Flags = 0;

        for (DWORD Index = 1; Index < ArgumentCount; Index++)
        {
            PCWSTR Argument = Arguments[Index];

            if (!Argument || lstrlenW(Argument) <= PrefixLength)
                continue;
            if (CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, Argument, PrefixLength, Prefix, PrefixLength) == CSTR_EQUAL)
                Flags = wcstoul(Argument + PrefixLength, nullptr, 16);
        }
        return Flags;
    }

    HRESULT
    IsvUpdateStatus(
        _In_ DWORD State,
        _In_ DWORD ExitCode,
        _In_ DWORD WaitHint)
    {
        IsvStatus.dwCurrentState = State;
        IsvStatus.dwWin32ExitCode = ExitCode;
        IsvStatus.dwWaitHint = WaitHint;
        IsvStatus.dwControlsAccepted = (State != SERVICE_START_PENDING) ? SERVICE_ACCEPT_STOP : 0;
        if (State == SERVICE_RUNNING || State == SERVICE_STOPPED)
        {
            IsvStatus.dwCheckPoint = 0;
        }
        else
        {
            IsvStatus.dwCheckPoint = IsvCheckPoint;
            IsvCheckPoint += 1;
        }
        return SetServiceStatus(IsvStatusHandle, &IsvStatus) ? S_OK : E_UNEXPECTED;
    }

    DWORD
    WINAPI
    IsvServiceHandler(
        _In_ DWORD Control,
        _In_ DWORD EventType,
        _In_opt_ LPVOID EventData,
        _In_opt_ LPVOID Context)
    {
        UNREFERENCED_PARAMETER(EventType);
        UNREFERENCED_PARAMETER(EventData);
        UNREFERENCED_PARAMETER(Context);

        if (Control == SERVICE_CONTROL_STOP)
        {
            IsvUpdateStatus(SERVICE_STOP_PENDING, NO_ERROR, 1000);
            if (IsvStopEvent)
                SetEvent(IsvStopEvent);
        }
        return NO_ERROR;
    }
}

extern "C"
HRESULT
WINAPI
UninitializeService(VOID);

/* Runs once the stop event is set */
static
VOID
CALLBACK
IsvStopService(
    _In_opt_ PVOID Context,
    _In_ BOOLEAN TimedOut)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(TimedOut);

    IsvUpdateStatus(SERVICE_STOP_PENDING, NO_ERROR, 1000);
    const HRESULT Status = UninitializeService();
    if (IsvStopEvent)
    {
        CloseHandle(IsvStopEvent);
        IsvStopEvent = nullptr;
    }
    IsvStopWait = nullptr;
    IsvUpdateStatus(SERVICE_STOPPED, static_cast<DWORD>(Status), 0);
}

extern "C"
BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    UNREFERENCED_PARAMETER(Instance);
    UNREFERENCED_PARAMETER(Reason);
    UNREFERENCED_PARAMETER(Reserved);

    return TRUE;
}

/*
 * Starts the key event processor on a thread of its own and returns once it runs. The processor thread
 * gets the priority of the process's foreground work, as Windows raises it.
 */
extern "C"
HRESULT
WINAPI
InitializeService(
    _In_ DWORD ArgumentCount,
    _In_reads_(ArgumentCount) LPWSTR *Arguments)
{
    ISV_PROCESSOR_START Start = {};
    DWORD PriorityClass;
    INT Priority;

    if (IsvProcessorHandle)
        return S_OK;

    Start.SystemFlags = (Arguments && ArgumentCount > 1) ? IsvSystemFlags(ArgumentCount, Arguments) : 0;
    Start.Ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!Start.Ready)
        return E_UNEXPECTED;

    _wsetlocale(LC_ALL, L"");

    IsvProcessorHandle = CreateThread(nullptr, 0, IsvProcessorThread, &Start, 0, &IsvProcessorThreadId);
    if (!IsvProcessorHandle || WaitForSingleObject(Start.Ready, INFINITE) != WAIT_OBJECT_0)
    {
        CloseHandle(Start.Ready);
        return E_UNEXPECTED;
    }
    CloseHandle(Start.Ready);

    if (FAILED(Start.Status))
    {
        WaitForSingleObject(IsvProcessorHandle, INFINITE);
        CloseHandle(IsvProcessorHandle);
        IsvProcessorHandle = nullptr;
        IsvProcessorThreadId = 0;
        return Start.Status;
    }

    PriorityClass = GetPriorityClass(GetCurrentProcess());
    Priority = GetThreadPriority(IsvProcessorHandle);
    if (PriorityClass == NORMAL_PRIORITY_CLASS && Priority < THREAD_PRIORITY_HIGHEST)
        SetThreadPriority(IsvProcessorHandle, THREAD_PRIORITY_HIGHEST);
    else if (PriorityClass == ABOVE_NORMAL_PRIORITY_CLASS && Priority < THREAD_PRIORITY_NORMAL)
        SetThreadPriority(IsvProcessorHandle, THREAD_PRIORITY_NORMAL);
    return S_OK;
}

extern "C"
HRESULT
WINAPI
UninitializeService(VOID)
{
    if (IsvProcessorHandle)
    {
        if (IsvStopProcessor(IsvProcessorThreadId))
            WaitForSingleObject(IsvProcessorHandle, INFINITE);
        CloseHandle(IsvProcessorHandle);
        IsvProcessorHandle = nullptr;
        IsvProcessorThreadId = 0;
    }
    return S_OK;
}

/* Service entry for a svchost group; the service name is the first argument */
extern "C"
VOID
WINAPI
ServiceMain(
    _In_ DWORD ArgumentCount,
    _In_reads_(ArgumentCount) LPWSTR *Arguments)
{
    BOOLEAN Initialized = FALSE;
    HRESULT Status;

    if (!ArgumentCount || !Arguments)
        return;

    ZeroMemory(&IsvStatus, sizeof(IsvStatus));
    IsvStatus.dwServiceType = SERVICE_WIN32_SHARE_PROCESS;
    IsvStatusHandle = RegisterServiceCtrlHandlerExW(Arguments[0], IsvServiceHandler, nullptr);
    if (!IsvStatusHandle)
        return;

    IsvUpdateStatus(SERVICE_START_PENDING, NO_ERROR, 1000);
    Status = InitializeService(ArgumentCount, Arguments);
    if (SUCCEEDED(Status))
    {
        Initialized = TRUE;
        IsvStopEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!IsvStopEvent)
            Status = E_UNEXPECTED;
        else if (!RegisterWaitForSingleObject(&IsvStopWait, IsvStopEvent, IsvStopService, nullptr, INFINITE, WT_EXECUTEONLYONCE))
            Status = HRESULT_FROM_WIN32(GetLastError());
    }

    if (SUCCEEDED(Status))
    {
        IsvUpdateStatus(SERVICE_RUNNING, NO_ERROR, 0);
        return;
    }

    if (IsvStopEvent)
    {
        CloseHandle(IsvStopEvent);
        IsvStopEvent = nullptr;
    }
    if (Initialized)
        UninitializeService();
    IsvUpdateStatus(SERVICE_STOPPED, static_cast<DWORD>(Status), 0);
}
