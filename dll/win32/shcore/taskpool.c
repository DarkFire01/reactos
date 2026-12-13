/*
 * PROJECT:     ReactOS Shell Core
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     COM task pool
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <stdarg.h>

#define COBJMACROS

#include "windef.h"
#include "winbase.h"
#include "objbase.h"

/* Task apartments, as callers pass them */
#define SHTP_APARTMENT_MTA            0
#define SHTP_APARTMENT_STA            1
#define SHTP_APARTMENT_CALLER         2
#define SHTP_APARTMENT_ANY            3
#define SHTP_APARTMENT_INLINE         4
#define SHTP_APARTMENT_STA_ALIAS      5
#define SHTP_APARTMENT_INLINE_IF_MTA  6

/* Task options */
#define SHTP_OPTION_MATCH_MASK        0x0000000B
#define SHTP_OPTION_RAISE_PRIORITY    0x00000060
#define SHTP_OPTION_REUSE_CURRENT     0x00000080
#define SHTP_OPTION_PRIORITY_MASK     0x0000F000

#define SHTP_PRIORITY_IDLE            0x2000
#define SHTP_PRIORITY_LOWEST          0x3000
#define SHTP_PRIORITY_BELOW_NORMAL    0x4000
#define SHTP_PRIORITY_NORMAL          0x5000
#define SHTP_PRIORITY_ABOVE_NORMAL    0x6000
#define SHTP_PRIORITY_HIGHEST         0x7000
#define SHTP_PRIORITY_TIME_CRITICAL   0x8000

typedef struct _SHTP_TASK SHTP_TASK, *PSHTP_TASK;

typedef struct _SHTP_TASK_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(PSHTP_TASK This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(PSHTP_TASK This);
    ULONG (STDMETHODCALLTYPE *Release)(PSHTP_TASK This);
    HRESULT (STDMETHODCALLTYPE *Run)(PSHTP_TASK This);
} SHTP_TASK_VTBL;

struct _SHTP_TASK
{
    const SHTP_TASK_VTBL *lpVtbl;
};

typedef struct _SHTP_WORK
{
    PSHTP_TASK Task;
    ULONG Apartment;
    ULONG Options;
    HANDLE Timer;
} SHTP_WORK, *PSHTP_WORK;

/* Set on pool threads while they run a task */
typedef struct _SHTP_THREAD_STATE
{
    ULONG Apartment;
    ULONG Options;
} SHTP_THREAD_STATE;

static DWORD ShtpThreadSlot = TLS_OUT_OF_INDEXES;
static INIT_ONCE ShtpSlotOnce = INIT_ONCE_STATIC_INIT;

static
BOOL
CALLBACK
ShtpAllocateSlot(
    _Inout_ PINIT_ONCE InitOnce,
    _Inout_opt_ PVOID Parameter,
    _Outptr_opt_result_maybenull_ PVOID *Context)
{
    UNREFERENCED_PARAMETER(InitOnce);
    UNREFERENCED_PARAMETER(Parameter);
    UNREFERENCED_PARAMETER(Context);

    ShtpThreadSlot = TlsAlloc();
    return TRUE;
}

static
SHTP_THREAD_STATE *
ShtpCurrentThreadState(VOID)
{
    InitOnceExecuteOnce(&ShtpSlotOnce, ShtpAllocateSlot, NULL, NULL);
    if (ShtpThreadSlot == TLS_OUT_OF_INDEXES)
        return NULL;
    return TlsGetValue(ShtpThreadSlot);
}

static
ULONG
ShtpPriorityOfCurrentThread(VOID)
{
    switch (GetThreadPriority(GetCurrentThread()))
    {
        case THREAD_PRIORITY_IDLE:          return SHTP_PRIORITY_IDLE;
        case THREAD_PRIORITY_LOWEST:        return SHTP_PRIORITY_LOWEST;
        case THREAD_PRIORITY_BELOW_NORMAL:  return SHTP_PRIORITY_BELOW_NORMAL;
        case THREAD_PRIORITY_NORMAL:        return SHTP_PRIORITY_NORMAL;
        case THREAD_PRIORITY_ABOVE_NORMAL:  return SHTP_PRIORITY_ABOVE_NORMAL;
        case THREAD_PRIORITY_HIGHEST:       return SHTP_PRIORITY_HIGHEST;
        case THREAD_PRIORITY_TIME_CRITICAL: return SHTP_PRIORITY_TIME_CRITICAL;
        default:                            return 0;
    }
}

static
int
ShtpThreadPriorityFromOptions(
    _In_ ULONG Options)
{
    switch (Options & SHTP_OPTION_PRIORITY_MASK)
    {
        case SHTP_PRIORITY_IDLE:          return THREAD_PRIORITY_IDLE;
        case SHTP_PRIORITY_LOWEST:        return THREAD_PRIORITY_LOWEST;
        case SHTP_PRIORITY_BELOW_NORMAL:  return THREAD_PRIORITY_BELOW_NORMAL;
        case SHTP_PRIORITY_ABOVE_NORMAL:  return THREAD_PRIORITY_ABOVE_NORMAL;
        case SHTP_PRIORITY_HIGHEST:       return THREAD_PRIORITY_HIGHEST;
        case SHTP_PRIORITY_TIME_CRITICAL: return THREAD_PRIORITY_TIME_CRITICAL;
        default:                        return THREAD_PRIORITY_NORMAL;
    }
}

/**
 * @brief
 * Without a priority the task inherits the caller's, never below normal. With
 * one, the raise option lifts it to the caller's when that is higher.
 */
static
ULONG
ShtpInheritPriority(
    _In_ ULONG Options)
{
    ULONG Requested = Options & SHTP_OPTION_PRIORITY_MASK;
    ULONG Current = ShtpPriorityOfCurrentThread();

    if (!Requested)
        return (Options & ~SHTP_OPTION_PRIORITY_MASK) | max(Current, SHTP_PRIORITY_NORMAL);

    if (!(Options & SHTP_OPTION_RAISE_PRIORITY))
        return Options;

    return (Options & ~SHTP_OPTION_PRIORITY_MASK) | max(Requested, Current);
}

static
VOID
ShtpRunInline(
    _In_ PSHTP_TASK Task)
{
    Task->lpVtbl->Run(Task);
}

static
VOID
ShtpExecute(
    _In_ PSHTP_WORK Work)
{
    SHTP_THREAD_STATE State;
    SHTP_THREAD_STATE *Previous;
    HRESULT ComStatus;
    int OldPriority;

    ComStatus = CoInitializeEx(NULL, Work->Apartment == SHTP_APARTMENT_STA ? COINIT_APARTMENTTHREADED : COINIT_MULTITHREADED);

    OldPriority = GetThreadPriority(GetCurrentThread());
    SetThreadPriority(GetCurrentThread(), ShtpThreadPriorityFromOptions(Work->Options));

    State.Apartment = Work->Apartment;
    State.Options = Work->Options;
    Previous = ShtpCurrentThreadState();
    if (ShtpThreadSlot != TLS_OUT_OF_INDEXES)
        TlsSetValue(ShtpThreadSlot, &State);

    Work->Task->lpVtbl->Run(Work->Task);
    Work->Task->lpVtbl->Release(Work->Task);

    if (ShtpThreadSlot != TLS_OUT_OF_INDEXES)
        TlsSetValue(ShtpThreadSlot, Previous);
    SetThreadPriority(GetCurrentThread(), OldPriority);

    if (SUCCEEDED(ComStatus))
        CoUninitialize();

    HeapFree(GetProcessHeap(), 0, Work);
}

static
DWORD
WINAPI
ShtpWorkerRoutine(
    _In_ LPVOID Parameter)
{
    ShtpExecute(Parameter);
    return 0;
}

static
HRESULT
ShtpDispatch(
    _In_ PSHTP_WORK Work)
{
    HANDLE Thread;

    /* Single threaded apartments get a thread of their own */
    if (Work->Apartment == SHTP_APARTMENT_STA)
    {
        Thread = CreateThread(NULL, 0, ShtpWorkerRoutine, Work, 0, NULL);
        if (!Thread)
            return HRESULT_FROM_WIN32(GetLastError());
        CloseHandle(Thread);
        return S_OK;
    }

    if (!QueueUserWorkItem(ShtpWorkerRoutine, Work, WT_EXECUTELONGFUNCTION))
        return HRESULT_FROM_WIN32(GetLastError());
    return S_OK;
}

static
VOID
CALLBACK
ShtpTimerRoutine(
    _In_ PVOID Parameter,
    _In_ BOOLEAN TimerFired)
{
    PSHTP_WORK Work = Parameter;
    HANDLE Timer = Work->Timer;

    UNREFERENCED_PARAMETER(TimerFired);

    Work->Timer = NULL;
    if (FAILED(ShtpDispatch(Work)))
        ShtpExecute(Work);

    DeleteTimerQueueTimer(NULL, Timer, NULL);
}

/**
 * @brief
 * Queues a task to run on a pool thread in the given apartment, optionally
 * after a delay.
 *
 * @param[in] Apartment
 * Apartment the task runs in.
 *
 * @param[in] Options
 * Task options, including the thread priority.
 *
 * @param[in] Context
 * Task group context.
 *
 * @param[in] DelayMs
 * Time to wait before running the task, or 0.
 *
 * @param[in] Task
 * The task. The pool holds a reference until the task has run.
 *
 * @param[out] DelayedTask
 * Receives NULL.
 */
HRESULT
WINAPI
SHTaskPoolQueueTask(
    _In_ ULONG Apartment,
    _In_ ULONG Options,
    _In_ ULONG Context,
    _In_ ULONG DelayMs,
    _In_ PSHTP_TASK Task,
    _Out_opt_ IUnknown **DelayedTask)
{
    APTTYPEQUALIFIER Qualifier = APTTYPEQUALIFIER_NONE;
    APTTYPE Type = APTTYPE_STA;
    SHTP_THREAD_STATE *State;
    PSHTP_WORK Work;
    ULONG Requested;
    ULONG Target;
    HRESULT Status;

    UNREFERENCED_PARAMETER(Context);

    if (DelayedTask)
        *DelayedTask = NULL;

    if (!Task)
        return E_OUTOFMEMORY;

    switch (Apartment)
    {
        case SHTP_APARTMENT_STA_ALIAS:
            Requested = SHTP_APARTMENT_STA;
            break;

        case SHTP_APARTMENT_INLINE:
            ShtpRunInline(Task);
            return S_OK;

        case SHTP_APARTMENT_INLINE_IF_MTA:
            if (SUCCEEDED(CoGetApartmentType(&Type, &Qualifier)) &&
                Type != APTTYPE_STA && Type != APTTYPE_MAINSTA)
            {
                ShtpRunInline(Task);
                return S_OK;
            }
            Requested = SHTP_APARTMENT_MTA;
            break;

        default:
            Requested = Apartment;
            break;
    }

    /* A pool thread already running a matching task can take this one too */
    if (Options & SHTP_OPTION_REUSE_CURRENT)
    {
        State = ShtpCurrentThreadState();
        if (State &&
            (Requested == SHTP_APARTMENT_ANY || Requested == State->Apartment) &&
            (Options & SHTP_OPTION_MATCH_MASK) == (State->Options & SHTP_OPTION_MATCH_MASK))
        {
            ShtpRunInline(Task);
            return S_OK;
        }
    }

    Options = ShtpInheritPriority(Options);

    Target = Requested;
    if (Requested == SHTP_APARTMENT_ANY)
    {
        Target = SHTP_APARTMENT_MTA;
    }
    else if (Requested == SHTP_APARTMENT_CALLER)
    {
        Target = SHTP_APARTMENT_MTA;
        Status = CoGetApartmentType(&Type, &Qualifier);
        if (FAILED(Status))
            return Status;
        if (Type != APTTYPE_STA && Type != APTTYPE_MAINSTA && Type != APTTYPE_MTA && Type != APTTYPE_NA)
            return E_UNEXPECTED;
    }

    Work = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Work));
    if (!Work)
        return E_OUTOFMEMORY;

    Task->lpVtbl->AddRef(Task);
    Work->Task = Task;
    Work->Apartment = Target;
    Work->Options = Options;

    if (DelayMs)
    {
        if (CreateTimerQueueTimer(&Work->Timer, NULL, ShtpTimerRoutine, Work, DelayMs, 0, WT_EXECUTEONLYONCE))
            return S_OK;
        Status = HRESULT_FROM_WIN32(GetLastError());
    }
    else
    {
        Status = ShtpDispatch(Work);
        if (SUCCEEDED(Status))
            return S_OK;
    }

    Task->lpVtbl->Release(Task);
    HeapFree(GetProcessHeap(), 0, Work);
    return Status;
}

/* EOF */
