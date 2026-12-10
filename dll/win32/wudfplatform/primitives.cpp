/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Locks, events, semaphores, timers and I/O helpers handed out by the platform
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "platformp.h"

PlatformLock::PlatformLock(
    _In_ PlatformCore *Owner) :
    PlatformObject<IUMDFLock>(Owner),
    m_Ready(FALSE)
{
}

PlatformLock::~PlatformLock()
{
    if (m_Ready)
    {
        DeleteCriticalSection(&m_Section);
        m_Ready = FALSE;
    }
}

BOOL
PlatformLock::Initialize(VOID)
{
    if (!InitializeCriticalSectionAndSpinCount(&m_Section, 0))
        return FALSE;

    m_Ready = TRUE;
    return TRUE;
}

HRESULT
STDMETHODCALLTYPE
PlatformLock::QueryInterface(
    _In_ REFIID Iid,
    _Out_ PVOID *Object)
{
    return QueryOwn(Iid, IID_IUMDFLock, Object);
}

VOID
STDMETHODCALLTYPE
PlatformLock::Lock(VOID)
{
    EnterCriticalSection(&m_Section);
}

BOOLEAN
STDMETHODCALLTYPE
PlatformLock::TryLock(VOID)
{
    return TryEnterCriticalSection(&m_Section) != FALSE;
}

VOID
STDMETHODCALLTYPE
PlatformLock::Unlock(VOID)
{
    LeaveCriticalSection(&m_Section);
}

PlatformEvent::PlatformEvent(
    _In_ PlatformCore *Owner) :
    PlatformObject<IUMDFEvent>(Owner),
    m_Handle(NULL)
{
}

PlatformEvent::~PlatformEvent()
{
    if (m_Handle != NULL)
    {
        CloseHandle(m_Handle);
        m_Handle = NULL;
    }
}

BOOL
PlatformEvent::Initialize(
    _In_ EVENT_TYPE Type)
{
    m_Handle = CreateEventW(NULL, Type == NotificationEvent, FALSE, NULL);
    if (m_Handle != NULL)
        return TRUE;

    /* A failed create without an error code is not treated as a failure */
    return SUCCEEDED(HresultFromLastError());
}

HRESULT
STDMETHODCALLTYPE
PlatformEvent::QueryInterface(
    _In_ REFIID Iid,
    _Out_ PVOID *Object)
{
    return QueryOwn(Iid, IID_IUMDFEvent, Object);
}

VOID
STDMETHODCALLTYPE
PlatformEvent::Set(VOID)
{
    SetEvent(m_Handle);
}

VOID
STDMETHODCALLTYPE
PlatformEvent::Clear(VOID)
{
    ResetEvent(m_Handle);
}

BOOLEAN
STDMETHODCALLTYPE
PlatformEvent::Wait(
    _In_ ULONG Milliseconds)
{
    DWORD Result = WaitForSingleObject(m_Handle, Milliseconds);

    VERIFY_EXTERNAL(m_Owner, WdfErrorClass_LostReference, "Object release wait failed",
                    Result == WAIT_OBJECT_0 || Result == WAIT_TIMEOUT);

    return Result == WAIT_OBJECT_0;
}

HANDLE
STDMETHODCALLTYPE
PlatformEvent::GetHandle(VOID)
{
    return m_Handle;
}

PlatformSemaphore::PlatformSemaphore(
    _In_ PlatformCore *Owner) :
    PlatformObject<IUMDFSemaphore>(Owner),
    m_Handle(NULL)
{
}

PlatformSemaphore::~PlatformSemaphore()
{
    if (m_Handle != NULL)
    {
        CloseHandle(m_Handle);
        m_Handle = NULL;
    }
}

HRESULT
PlatformSemaphore::Initialize(VOID)
{
    m_Handle = CreateSemaphoreExW(NULL, 0, MAXLONG, NULL, 0, SEMAPHORE_ALL_ACCESS);
    if (m_Handle == NULL)
        return HresultFromLastError();

    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
PlatformSemaphore::QueryInterface(
    _In_ REFIID Iid,
    _Out_ PVOID *Object)
{
    return QueryOwn(Iid, IID_IUMDFSemaphore, Object);
}

VOID
STDMETHODCALLTYPE
PlatformSemaphore::Signal(VOID)
{
    BOOL Released = ReleaseSemaphore(m_Handle, 1, NULL);

    VERIFY_INTERNAL(m_Owner, "Error releasing semaphore", Released);
}

VOID
STDMETHODCALLTYPE
PlatformSemaphore::Wait(VOID)
{
    DWORD Result = WaitForSingleObject(m_Handle, INFINITE);

    VERIFY_INTERNAL(m_Owner, "Error waiting for semaphore", Result == WAIT_OBJECT_0);
}

HANDLE
STDMETHODCALLTYPE
PlatformSemaphore::GetHandle(VOID)
{
    return m_Handle;
}

PlatformTimer::PlatformTimer(
    _In_ PlatformCore *Owner) :
    PlatformObject<IUMDFTimer>(Owner),
    m_Handle(NULL),
    m_Callback(NULL),
    m_Context(NULL)
{
}

PlatformTimer::~PlatformTimer()
{
    if (m_Handle != NULL)
    {
        CloseHandle(m_Handle);
        m_Handle = NULL;
    }
}

HRESULT
PlatformTimer::Initialize(VOID)
{
    m_Handle = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_MANUAL_RESET, TIMER_ALL_ACCESS);
    if (m_Handle == NULL)
        return HresultFromLastError();

    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
PlatformTimer::QueryInterface(
    _In_ REFIID Iid,
    _Out_ PVOID *Object)
{
    return QueryOwn(Iid, IID_IUMDFTimer, Object);
}

/* Runs as a user APC on the thread that armed the timer */
VOID
CALLBACK
PlatformTimer::ApcRoutine(
    _In_opt_ PVOID Argument,
    _In_ DWORD Low,
    _In_ DWORD High)
{
    PlatformTimer *Timer = (PlatformTimer *)Argument;

    UNREFERENCED_PARAMETER(Low);
    UNREFERENCED_PARAMETER(High);

    Timer->m_Callback(Timer->m_Context);
}

BOOLEAN
STDMETHODCALLTYPE
PlatformTimer::Set(
    _In_ LARGE_INTEGER DueTime,
    _In_ LONG Period,
    _In_ PFN_WUDF_TIMER_CALLBACK Callback,
    _In_opt_ PVOID Context)
{
    m_Callback = Callback;
    m_Context = Context;

    return SetWaitableTimer(m_Handle, &DueTime, Period, PlatformTimer::ApcRoutine, this, FALSE) != FALSE;
}

BOOLEAN
STDMETHODCALLTYPE
PlatformTimer::Cancel(VOID)
{
    return CancelWaitableTimer(m_Handle) != FALSE;
}

PlatformIo::PlatformIo() :
    PlatformObject<IUMDFPlatformIo>(NULL)
{
}

HRESULT
STDMETHODCALLTYPE
PlatformIo::QueryInterface(
    _In_ REFIID Iid,
    _Out_ PVOID *Object)
{
    return QueryOwn(Iid, IID_IUMDFPlatformIo, Object);
}

BOOL
STDMETHODCALLTYPE
PlatformIo::CancelIoEx(
    _In_ PCWSTR Caller,
    _In_ HANDLE File,
    _In_opt_ LPOVERLAPPED Overlapped)
{
    UNREFERENCED_PARAMETER(Caller);

    return ::CancelIoEx(File, Overlapped);
}

BOOL
STDMETHODCALLTYPE
PlatformIo::CancelSynchronousIo(
    _In_ PCWSTR Caller,
    _In_ HANDLE Thread)
{
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Caller);

    RtlZeroMemory(&IoStatus, sizeof(IoStatus));
    Status = NtCancelSynchronousIoFile(Thread, NULL, &IoStatus);
    if (NT_SUCCESS(Status))
        return TRUE;

    SetLastError(RtlNtStatusToDosError(Status));
    return FALSE;
}

BOOL
STDMETHODCALLTYPE
PlatformCore::AllocateLock(
    _Out_ IUMDFLock **Lock)
{
    PlatformLock *Created = new PlatformLock(this);

    if (Created == NULL)
        return FALSE;

    if (!Created->Initialize() && FAILED(HresultFromLastError()))
    {
        Created->Release();
        return FALSE;
    }

    *Lock = Created;
    return TRUE;
}

BOOL
STDMETHODCALLTYPE
PlatformCore::AllocateEvent(
    _In_ EVENT_TYPE Type,
    _Out_ IUMDFEvent **Event)
{
    PlatformEvent *Created = new PlatformEvent(this);

    if (Created == NULL)
        return FALSE;

    if (!Created->Initialize(Type))
    {
        Created->Release();
        return FALSE;
    }

    *Event = Created;
    return TRUE;
}

BOOL
STDMETHODCALLTYPE
PlatformCore::AllocateSemaphore(
    _Out_ IUMDFSemaphore **Semaphore)
{
    PlatformSemaphore *Created = new PlatformSemaphore(this);

    if (Created == NULL)
        return FALSE;

    if (FAILED(Created->Initialize()))
    {
        Created->Release();
        return FALSE;
    }

    *Semaphore = Created;
    return TRUE;
}

BOOL
STDMETHODCALLTYPE
PlatformCore::CreateTimer(
    _Out_ IUMDFTimer **Timer)
{
    PlatformTimer *Created = new PlatformTimer(this);

    if (Created == NULL)
        return FALSE;

    if (FAILED(Created->Initialize()))
    {
        Created->Release();
        return FALSE;
    }

    *Timer = Created;
    return TRUE;
}
