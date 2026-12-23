/*
 * PROJECT:     ReactOS Thread Pool Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The private thread pools behind work items, timers and signal notifiers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "threadpoolwinrt.hpp"

namespace
{
    /* One pool per work item priority, indexed by priority + 1 */
    const ULONG PoolCount = 3;

    SRWLOCK PoolLock = SRWLOCK_INIT;
    PTP_POOL Pools[PoolCount];

    /* Keeps the multithreaded apartment alive while any pool exists, so pool threads can use it */
    CO_MTA_USAGE_COOKIE MtaCookie;
    BOOLEAN MtaHeld;

    /* Thread priority of the threads of a pool */
    int
    ThreadPriorityOf(
        _In_ wst::WorkItemPriority Priority)
    {
        if (Priority == wst::WorkItemPriority_Low)
            return THREAD_PRIORITY_LOWEST;
        if (Priority == wst::WorkItemPriority_High)
            return THREAD_PRIORITY_HIGHEST;
        return THREAD_PRIORITY_NORMAL;
    }

    HRESULT
    LastErrorResult(VOID)
    {
        const DWORD Error = GetLastError();
        return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
    }
}

HRESULT
TpwBindPool(
    _In_ wst::WorkItemPriority Priority,
    _Out_ PTP_CALLBACK_ENVIRON Environment)
{
    const ULONG Slot = static_cast<ULONG>(Priority + 1);
    PTP_POOL Pool;

    /* A version 3 environment as the inline SDK helpers build it, which these headers lack */
    ZeroMemory(Environment, sizeof(*Environment));
    Environment->Version = 3;
    Environment->CallbackPriority = TP_CALLBACK_PRIORITY_NORMAL;
    Environment->Size = sizeof(*Environment);
    if (Slot >= PoolCount)
        return E_INVALIDARG;

    AcquireSRWLockShared(&PoolLock);
    Pool = Pools[Slot];
    ReleaseSRWLockShared(&PoolLock);

    if (!Pool)
    {
        AcquireSRWLockExclusive(&PoolLock);
        Pool = Pools[Slot];
        if (!Pool)
        {
            HRESULT Status = S_OK;

            if (!MtaHeld)
            {
                Status = CoIncrementMTAUsage(&MtaCookie);
                MtaHeld = SUCCEEDED(Status);
            }
            if (SUCCEEDED(Status))
            {
                Pool = CreateThreadpool(nullptr);
                if (!Pool)
                    Status = LastErrorResult();
            }
            if (FAILED(Status))
            {
                ReleaseSRWLockExclusive(&PoolLock);
                return Status;
            }
            Pools[Slot] = Pool;
        }
        ReleaseSRWLockExclusive(&PoolLock);
    }

    Environment->Pool = Pool;
    return S_OK;
}

VOID
TpwEnterPool(
    _In_ wst::WorkItemPriority Priority)
{
    if (Priority != wst::WorkItemPriority_Normal)
        SetThreadPriority(GetCurrentThread(), ThreadPriorityOf(Priority));
}

BOOLEAN
TpwReleasePools(VOID)
{
    PTP_POOL Closing[PoolCount];
    CO_MTA_USAGE_COOKIE Cookie = nullptr;

    AcquireSRWLockExclusive(&PoolLock);
    if (rt::CanUnloadNow() != S_OK)
    {
        ReleaseSRWLockExclusive(&PoolLock);
        return FALSE;
    }
    for (ULONG Index = 0; Index < PoolCount; Index++)
    {
        Closing[Index] = Pools[Index];
        Pools[Index] = nullptr;
    }
    if (MtaHeld)
    {
        Cookie = MtaCookie;
        MtaHeld = FALSE;
    }
    ReleaseSRWLockExclusive(&PoolLock);

    for (PTP_POOL Pool : Closing)
    {
        if (Pool)
            CloseThreadpool(Pool);
    }
    if (Cookie)
        CoDecrementMTAUsage(Cookie);
    return TRUE;
}
