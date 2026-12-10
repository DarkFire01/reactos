/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Waiters that pull messages off the host's server ports
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "hostp.h"

/* Threadpool waiter */

class HostPoolWaiter : public HostWaiter
{
public:
    HostPoolWaiter() :
        m_Pool(NULL),
        m_Wait(NULL),
        m_Object(NULL),
        m_Callback(NULL),
        m_Context(NULL),
        m_Listener(NULL),
        m_ShuttingDown(FALSE)
    {
        ZeroMemory(&m_Environment, sizeof(m_Environment));
        m_Environment.Version = 3;
        m_Environment.CallbackPriority = TP_CALLBACK_PRIORITY_NORMAL;
        m_Environment.Size = sizeof(m_Environment);
    }

    ~HostPoolWaiter() override
    {
        if (m_Pool != NULL)
            CloseThreadpool(m_Pool);
    }

    HRESULT
    Initialize(VOID)
    {
        m_Pool = CreateThreadpool(NULL);
        if (m_Pool == NULL)
            return HRESULT_FROM_WIN32(GetLastError());

        m_Environment.Pool = m_Pool;
        return S_OK;
    }

    HRESULT
    WaitOnHandle(
        _In_ HANDLE Object,
        _In_ PFN_HOST_WAIT_CALLBACK Callback,
        _In_ PVOID Context,
        _In_ IUMDFLPCConnPortInterface *Listener) override
    {
        m_Object = Object;
        m_Callback = Callback;
        m_Context = Context;
        m_Listener = Listener;

        m_Wait = CreateThreadpoolWait(WaitSignaled, this, &m_Environment);
        if (m_Wait == NULL)
            return HRESULT_FROM_WIN32(GetLastError());

        SetThreadpoolWait(m_Wait, m_Object, NULL);
        return S_OK;
    }

    /* Drains running callbacks before and after the wait is disarmed */
    VOID
    StopWaitingOnHandle(VOID) override
    {
        if (m_Wait == NULL)
            return;

        m_ShuttingDown = TRUE;
        WaitForThreadpoolWaitCallbacks(m_Wait, FALSE);
        SetThreadpoolWait(m_Wait, NULL, NULL);
        WaitForThreadpoolWaitCallbacks(m_Wait, FALSE);
        CloseThreadpoolWait(m_Wait);
        m_Wait = NULL;
    }

    HRESULT
    SetMinimumThreadCount(
        _In_ ULONG Count) override
    {
        HOST_VERIFY_INTERNAL("m_Pool should not be NULL", m_Pool != NULL);

        if (!SetThreadpoolThreadMinimum(m_Pool, Count))
            return HRESULT_FROM_WIN32(GetLastError());

        return S_OK;
    }

    VOID
    SetMaximumThreadCount(
        _In_ ULONG Count) override
    {
        HOST_VERIFY_INTERNAL("m_Pool should not be NULL", m_Pool != NULL);
        SetThreadpoolThreadMaximum(m_Pool, Count);
    }

private:
    /* Rearms first so another thread can take the next message while this one works */
    static
    VOID
    NTAPI
    WaitSignaled(
        _Inout_ PTP_CALLBACK_INSTANCE Instance,
        _Inout_opt_ PVOID Parameter,
        _Inout_ PTP_WAIT Wait,
        _In_ TP_WAIT_RESULT WaitResult)
    {
        HostPoolWaiter *Waiter = (HostPoolWaiter *)Parameter;
        HRESULT Result;

        UNREFERENCED_PARAMETER(Instance);
        UNREFERENCED_PARAMETER(Wait);
        UNREFERENCED_PARAMETER(WaitResult);

        if (!Waiter->m_ShuttingDown)
            SetThreadpoolWait(Waiter->m_Wait, Waiter->m_Object, NULL);

        Result = CoInitializeEx(NULL, COINIT_MULTITHREADED);
        if (FAILED(Result))
        {
            HOST_TRACE("WUDFHost: CoInitializeEx on a port thread failed %#lx\n", Result);
            return;
        }

        Waiter->m_Callback(Waiter->m_Context, Waiter->m_Listener);
        CoUninitialize();
    }

    PTP_POOL m_Pool;
    TP_CALLBACK_ENVIRON m_Environment;
    PTP_WAIT m_Wait;
    HANDLE m_Object;
    PFN_HOST_WAIT_CALLBACK m_Callback;
    PVOID m_Context;
    IUMDFLPCConnPortInterface *m_Listener;
    volatile BOOL m_ShuttingDown;
};

HRESULT
NTAPI
HostCreatePoolWaiter(
    _In_ ULONG MaximumThreads,
    _Out_ HostWaiter **Waiter)
{
    HostPoolWaiter *Created;
    HRESULT Result;

    Created = new HostPoolWaiter();
    if (Created == NULL)
    {
        HOST_TRACE("WUDFHost: no memory for a port waiter\n");
        return E_OUTOFMEMORY;
    }

    Result = Created->Initialize();
    if (SUCCEEDED(Result))
    {
        if (MaximumThreads != 0)
            Created->SetMaximumThreadCount(MaximumThreads);

        Result = Created->SetMinimumThreadCount(1);
    }

    if (FAILED(Result))
    {
        delete Created;
        return Result;
    }

    *Waiter = Created;
    return S_OK;
}

/* Dedicated thread waiter, used before Windows 8 */

class HostThreadWaiter : public HostWaiter
{
public:
    HostThreadWaiter(
        _In_ ULONG ThreadCount) :
        m_Callback(NULL),
        m_Context(NULL),
        m_Object(NULL),
        m_Listener(NULL),
        m_StopEvent(NULL),
        m_ThreadCount(ThreadCount),
        m_Threads(NULL)
    {
    }

    ~HostThreadWaiter() override
    {
        ULONG Index;

        if (m_StopEvent != NULL)
            CloseHandle(m_StopEvent);

        if (m_Threads == NULL)
            return;

        for (Index = 0; Index < m_ThreadCount; Index++)
        {
            if (m_Threads[Index] != NULL)
                CloseHandle(m_Threads[Index]);
        }

        delete[] m_Threads;
    }

    HRESULT
    WaitOnHandle(
        _In_ HANDLE Object,
        _In_ PFN_HOST_WAIT_CALLBACK Callback,
        _In_ PVOID Context,
        _In_ IUMDFLPCConnPortInterface *Listener) override
    {
        ULONG Index;
        DWORD Error;

        m_StopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (m_StopEvent == NULL)
            return HRESULT_FROM_WIN32(GetLastError());

        m_Threads = new HANDLE[m_ThreadCount];
        if (m_Threads == NULL)
        {
            HOST_TRACE("WUDFHost: no memory for port threads\n");
            return E_OUTOFMEMORY;
        }

        ZeroMemory(m_Threads, m_ThreadCount * sizeof(*m_Threads));

        m_Callback = Callback;
        m_Listener = Listener;
        m_Context = Context;
        m_Object = Object;

        for (Index = 0; Index < m_ThreadCount; Index++)
        {
            m_Threads[Index] = CreateThread(NULL, 0, ThreadStart, this, 0, NULL);
            if (m_Threads[Index] == NULL)
            {
                Error = GetLastError();
                HOST_TRACE("WUDFHost: starting a port thread failed %lu\n", Error);

                if (Index != 0)
                    StopWaitingOnHandle();

                return HRESULT_FROM_WIN32(Error);
            }
        }

        return S_OK;
    }

    VOID
    StopWaitingOnHandle(VOID) override
    {
        ULONG Index;

        if (m_StopEvent == NULL)
            return;

        if (!SetEvent(m_StopEvent))
        {
            HOST_VERIFY_INTERNAL("SetEvent m_ThreadsStoppingEvent failed", FALSE);
            return;
        }

        if (m_Threads == NULL)
            return;

        for (Index = 0; Index < m_ThreadCount; Index++)
        {
            if (m_Threads[Index] == NULL)
                continue;

            HOST_VERIFY_INTERNAL("WaitForSingleObject m_Threads failed",
                                 WaitForSingleObject(m_Threads[Index], INFINITE) == WAIT_OBJECT_0);
        }
    }

    /* The thread count is fixed when the waiter is created */
    HRESULT
    SetMinimumThreadCount(
        _In_ ULONG Count) override
    {
        UNREFERENCED_PARAMETER(Count);
        return S_OK;
    }

    VOID
    SetMaximumThreadCount(
        _In_ ULONG Count) override
    {
        UNREFERENCED_PARAMETER(Count);
    }

private:
    static
    DWORD
    WINAPI
    ThreadStart(
        _In_ PVOID Parameter)
    {
        HostThreadWaiter *Waiter = (HostThreadWaiter *)Parameter;
        HRESULT Result;

        Result = CoInitializeEx(NULL, COINIT_MULTITHREADED);
        if (FAILED(Result))
        {
            HOST_TRACE("WUDFHost: CoInitializeEx on a port thread failed %#lx\n", Result);
            return (DWORD)Result;
        }

        Waiter->Run();
        CoUninitialize();
        return 0;
    }

    VOID
    Run(VOID)
    {
        HANDLE Objects[2];
        DWORD Wait;

        Objects[0] = m_StopEvent;
        Objects[1] = m_Object;

        for (;;)
        {
            Wait = WaitForMultipleObjectsEx(RTL_NUMBER_OF(Objects), Objects, FALSE, INFINITE, FALSE);
            if (Wait == WAIT_OBJECT_0)
                return;

            if (Wait == WAIT_OBJECT_0 + 1)
            {
                m_Callback(m_Context, m_Listener);
                continue;
            }

            if (Wait == WAIT_FAILED)
            {
                HOST_VERIFY_INTERNAL("WaitForMultipleObjects wait failed", FALSE);
                return;
            }

            HOST_VERIFY_INTERNAL("Unexpected return from WaitForMultipleObjects", FALSE);
        }
    }

    PFN_HOST_WAIT_CALLBACK m_Callback;
    PVOID m_Context;
    HANDLE m_Object;
    IUMDFLPCConnPortInterface *m_Listener;
    HANDLE m_StopEvent;
    ULONG m_ThreadCount;
    PHANDLE m_Threads;
};

HRESULT
NTAPI
HostCreateThreadWaiter(
    _In_ ULONG ThreadCount,
    _Out_ HostWaiter **Waiter)
{
    HostThreadWaiter *Created;

    Created = new HostThreadWaiter(ThreadCount);
    if (Created == NULL)
    {
        HOST_TRACE("WUDFHost: no memory for a port waiter\n");
        return E_OUTOFMEMORY;
    }

    *Waiter = Created;
    return S_OK;
}
