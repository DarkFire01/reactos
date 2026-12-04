/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            ntoskrnl/ke/thrdschd.c
 * PURPOSE:         Kernel Thread Scheduler (Affinity, Priority, Scheduling)
 * PROGRAMMERS:     Alex Ionescu (alex.ionescu@reactos.org)
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* GLOBALS *******************************************************************/

KAFFINITY KiIdleSummary;
KAFFINITY KiIdleSMTSummary;

/* FUNCTIONS *****************************************************************/

#ifdef CONFIG_SMP
/**
 * @brief Locks the PRCBs of two processors in address order.
 */
static
VOID
KiAcquirePrcbLockPair(
    _In_ PKPRCB Prcb,
    _In_ PKPRCB OtherPrcb)
{
    if (Prcb < OtherPrcb)
    {
        KiAcquirePrcbLock(Prcb);
        KiAcquirePrcbLock(OtherPrcb);
    }
    else
    {
        KiAcquirePrcbLock(OtherPrcb);
        KiAcquirePrcbLock(Prcb);
    }
}

/**
 * @brief Takes the highest priority thread allowed to run on Prcb from the ready
 * queues of OtherPrcb. Both PRCB locks are held.
 */
static
PKTHREAD
KiTakeReadyThreadFrom(
    _In_ PKPRCB Prcb,
    _In_ PKPRCB OtherPrcb)
{
    PLIST_ENTRY ListHead, ListEntry;
    PKTHREAD Thread;
    ULONG Summary;
    ULONG Priority;
    ULONG Budget = 64;

    Summary = OtherPrcb->ReadySummary;
    while (Summary && Budget)
    {
        BitScanReverse(&Priority, Summary);
        Summary &= ~PRIORITY_MASK(Priority);

        ListHead = &OtherPrcb->DispatcherReadyListHead[Priority];
        for (ListEntry = ListHead->Flink;
             (ListEntry != ListHead) && Budget;
             ListEntry = ListEntry->Flink, Budget--)
        {
            Thread = CONTAINING_RECORD(ListEntry, KTHREAD, WaitListEntry);
            if (!(Thread->Affinity & Prcb->SetMember))
                continue;

            ASSERT(Thread->State == Ready);
            ASSERT(Thread->NextProcessor == OtherPrcb->Number);

            if (RemoveEntryList(&Thread->WaitListEntry))
                OtherPrcb->ReadySummary ^= PRIORITY_MASK(Priority);

            Thread->NextProcessor = Prcb->Number;
            return Thread;
        }
    }

    return NULL;
}

/**
 * @brief Looks for work on the ready queues of the busy processors once a
 * processor runs out of its own.
 *
 * @param[in] Prcb
 * PRCB of the current processor. Its lock is not held on entry.
 *
 * @return The thread to run, with the PRCB lock held, or NULL with it released.
 * A thread another processor handed over meanwhile is taken off NextThread.
 */
static
PKTHREAD
KiSearchOtherReadyQueues(
    _In_ PKPRCB Prcb)
{
    PKPRCB OtherPrcb;
    PKTHREAD Thread;
    KAFFINITY Busy;
    ULONG Index, Number;

    for (Index = 1; Index < (ULONG)KeNumberProcessors; Index++)
    {
        /* Start after this processor so the searches spread over the others */
        Number = (Prcb->Number + Index) % KeNumberProcessors;
        OtherPrcb = KiProcessorBlock[Number];
        if (!OtherPrcb)
            continue;

        Busy = KeActiveProcessors & ~*(volatile KAFFINITY *)&KiIdleSummary;
        if (!(Busy & OtherPrcb->SetMember) || !OtherPrcb->ReadySummary)
            continue;

        KiAcquirePrcbLockPair(Prcb, OtherPrcb);

        Thread = Prcb->NextThread;
        if (Thread)
        {
            Prcb->NextThread = NULL;
            KiReleasePrcbLock(OtherPrcb);
            return Thread;
        }

        Thread = KiTakeReadyThreadFrom(Prcb, OtherPrcb);
        KiReleasePrcbLock(OtherPrcb);
        if (Thread)
            return Thread;

        KiReleasePrcbLock(Prcb);
    }

    return NULL;
}
#endif // CONFIG_SMP

/**
 * @brief Runs from the idle loop when the idle thread was picked without looking
 * for work elsewhere. A thread found here is left on standby.
 *
 * @return The standby thread, or NULL when the processor stays idle.
 */
PKTHREAD
FASTCALL
KiIdleSchedule(
    _In_ PKPRCB Prcb)
{
    PKTHREAD Thread;
    KIRQL OldIrql;

    KeRaiseIrql(SYNCH_LEVEL, &OldIrql);
    KiAcquirePrcbLock(Prcb);
    Prcb->IdleSchedule = FALSE;

    if (Prcb->NextThread == Prcb->IdleThread)
        Prcb->NextThread = NULL;

    Thread = Prcb->NextThread;
    if (!Thread)
    {
        Thread = KiSelectReadyThread(0, Prcb);
#ifdef CONFIG_SMP
        if (!Thread)
        {
            KiReleasePrcbLock(Prcb);
            Thread = KiSearchOtherReadyQueues(Prcb);
            if (!Thread)
            {
                KeLowerIrql(OldIrql);
                return NULL;
            }
        }
#endif
        if (Thread)
        {
            Thread->State = Standby;
            Prcb->NextThread = Thread;
        }
    }

    KiReleasePrcbLock(Prcb);
    KeLowerIrql(OldIrql);
    return Thread;
}

VOID
FASTCALL
KiProcessDeferredReadyList(IN PKPRCB Prcb)
{
    PSINGLE_LIST_ENTRY ListEntry;
    PKTHREAD Thread;

    /* Make sure there is something on the ready list */
    ASSERT(Prcb->DeferredReadyListHead.Next != NULL);

    /* Get the first entry and clear the list */
    ListEntry = Prcb->DeferredReadyListHead.Next;
    Prcb->DeferredReadyListHead.Next = NULL;

    /* Start processing loop */
    do
    {
        /* Get the thread and advance to the next entry */
        Thread = CONTAINING_RECORD(ListEntry, KTHREAD, SwapListEntry);
        ListEntry = ListEntry->Next;

        /* Make the thread ready */
        KiDeferredReadyThread(Thread);
    } while (ListEntry != NULL);

    /* Make sure the ready list is still empty */
    ASSERT(Prcb->DeferredReadyListHead.Next == NULL);
}

VOID
FASTCALL
KiQueueReadyThread(IN PKTHREAD Thread,
                   IN PKPRCB Prcb)
{
    /* Call the macro. We keep the API for compatibility with ASM code */
    KxQueueReadyThread(Thread, Prcb);
}

#ifdef CONFIG_SMP
ULONG
NTAPI
KiFindIdealProcessor(
    _In_ KAFFINITY ProcessorSet,
    _In_ UCHAR OriginalIdealProcessor)
{
    PKPRCB OriginalIdealPrcb;
    KAFFINITY NodeMask;
    ULONG Processor;

    /* Check if we can use the original ideal processor */
    if (ProcessorSet & AFFINITY_MASK(OriginalIdealProcessor))
    {
        /* We can, so use it */
        return OriginalIdealProcessor;
    }

    /* Only use active processors */
    ProcessorSet &= KeActiveProcessors;

    /* Get the original ideal PRCB */
    OriginalIdealPrcb = KiProcessorBlock[OriginalIdealProcessor];

    /* Check if we can use the original node */
    NodeMask = OriginalIdealPrcb->ParentNode->ProcessorMask & ProcessorSet;
    if (NodeMask)
    {
        /* Use the node set instead */
        ProcessorSet = NodeMask;
    }

    /* Calculate the ideal CPU from the affinity set */
    BitScanReverseAffinity(&Processor, ProcessorSet);
    return Processor;
}

/**
 * @brief Tells if a processor can take a thread without preempting anything.
 * The caller holds the PRCB lock, the idle summary alone can be stale.
 */
static
BOOLEAN
KiIsProcessorAvailable(
    _In_ PKPRCB Prcb)
{
    if (!(*(volatile KAFFINITY *)&KiIdleSummary & Prcb->SetMember))
        return FALSE;

    /* A processor switching to its idle thread is as good as idle */
    if (Prcb->NextThread)
        return (Prcb->NextThread == Prcb->IdleThread);

    return (Prcb->CurrentThread == Prcb->IdleThread);
}

/**
 * @brief Picks the next idle processor to try for a thread.
 */
static
ULONG
KiPickIdleProcessor(
    _In_ PKTHREAD Thread,
    _In_ KAFFINITY IdleSet,
    _In_ ULONG LastProcessor)
{
    KAFFINITY IdleCoreSet;
    ULONG Processor;

    ASSERT(IdleSet != 0);

    if (IdleSet & AFFINITY_MASK(Thread->IdealProcessor))
        return Thread->IdealProcessor;

    /* A core with every sibling idle runs the thread without sharing its execution units */
    IdleCoreSet = IdleSet & *(volatile KAFFINITY *)&KiIdleSMTSummary;
    if (IdleCoreSet != 0)
        IdleSet = IdleCoreSet;

    /* The processor it last ran on may still hold its cache lines */
    if (IdleSet & AFFINITY_MASK(LastProcessor))
        return LastProcessor;

    if (IdleSet & AFFINITY_MASK(KeGetCurrentProcessorNumber()))
        return KeGetCurrentProcessorNumber();

    NT_VERIFY(BitScanForwardAffinity(&Processor, IdleSet));
    return Processor;
}

/**
 * Selects the target processor for a deferred ready thread.
 *
 * @param Thread
 *     The thread to be scheduled.
 *
 * @param SearchOtherProcessors
 *     Specifies whether to search other processors for immediate execution.
 *
 * @return The PRCB of the selected processor.
 *
 * @pre The caller holds the thread lock.
 *
 * @post The returned PRCB lock is held.
 */
static
PKPRCB
KiSelectNextProcessor(
    _In_ PKTHREAD Thread,
    _In_ BOOLEAN SearchOtherProcessors)
{
    KAFFINITY Candidates;
    KAFFINITY IdleSet;
    KAFFINITY ProcessorSet;
    ULONG Processor;
    ULONG IdealProcessor;
    ULONG LastProcessor;
    PKPRCB Prcb;
    PKPRCB PreferredPrcb;
    PKTHREAD ScheduledThread;
    KPRIORITY Priority;

    Priority = Thread->Priority;
    IdealProcessor = Thread->IdealProcessor;

    /* Limit the search to active processors within the thread's affinity */
    Candidates = Thread->Affinity & KeActiveProcessors;
    ASSERT(Candidates != 0);

    /* Other processors change the summary without a lock, so it is read once */
    IdleSet = Candidates & *(volatile KAFFINITY *)&KiIdleSummary;

    /* Skip the search if no alternative processor can be considered */
    if (!SearchOtherProcessors || ((Candidates & (Candidates - 1)) == 0))
    {
        KAFFINITY PreferredSet = IdleSet ? IdleSet : Candidates;

        /* Try idle processors first and prefer the ideal processor within that set */
        if (PreferredSet & AFFINITY_MASK(IdealProcessor))
        {
            Processor = IdealProcessor;
        }
        else
        {
            NT_VERIFY(BitScanForwardAffinity(&Processor, PreferredSet));
        }

        Prcb = KiProcessorBlock[Processor];

        KiAcquirePrcbLock(Prcb);
        return Prcb;
    }

    /* NextProcessor is the processor selected the last time this thread was readied */
    LastProcessor = Thread->NextProcessor;

    /* Search the idle set, starting with the ideal processor if present */
    while (IdleSet)
    {
        Processor = KiPickIdleProcessor(Thread, IdleSet, LastProcessor);
        IdleSet &= ~AFFINITY_MASK(Processor);

        Prcb = KiProcessorBlock[Processor];
        KiAcquirePrcbLock(Prcb);

        /* A processor may still be marked idle after a thread has been selected to run on it */
        if (KiIsProcessorAvailable(Prcb) &&
            (Priority > Prcb->IdleThread->Priority))
        {
            return Prcb;
        }

        KiReleasePrcbLock(Prcb);
    }

    /*
     * No available idle processor was found. Try the ideal processor
     * before searching the remaining processors for a preemption candidate.
     */
    if (Candidates & AFFINITY_MASK(IdealProcessor))
    {
        Processor = IdealProcessor;
    }
    else if (Candidates & AFFINITY_MASK(LastProcessor))
    {
        Processor = LastProcessor;
    }
    else
    {
        NT_VERIFY(BitScanForwardAffinity(&Processor, Candidates));
    }

    PreferredPrcb = KiProcessorBlock[Processor];
    KiAcquirePrcbLock(PreferredPrcb);

    /*
     * Compare against the standby thread if one has already been selected,
     * otherwise use the running thread
     */
    ScheduledThread = PreferredPrcb->NextThread ?
                      PreferredPrcb->NextThread : PreferredPrcb->CurrentThread;
    if (Priority > ScheduledThread->Priority)
    {
        return PreferredPrcb;
    }

    KiReleasePrcbLock(PreferredPrcb);

    /* Look for a preemption candidate on the remaining eligible processors */
    ProcessorSet = Candidates & ~PreferredPrcb->SetMember;
    while (ProcessorSet)
    {
        NT_VERIFY(BitScanForwardAffinity(&Processor, ProcessorSet));
        ProcessorSet &= ~AFFINITY_MASK(Processor);

        Prcb = KiProcessorBlock[Processor];
        KiAcquirePrcbLock(Prcb);

        ScheduledThread = Prcb->NextThread ?
                          Prcb->NextThread : Prcb->CurrentThread;
        if (Priority > ScheduledThread->Priority)
        {
            return Prcb;
        }

        KiReleasePrcbLock(Prcb);
    }

    /*
     * No suitable preemption candidate was found. Return the preferred
     * processor and let the caller make the scheduling decision under
     * the PRCB lock.
     */
    KiAcquirePrcbLock(PreferredPrcb);
    return PreferredPrcb;
}
#endif

VOID
FASTCALL
KiDeferredReadyThread(IN PKTHREAD Thread)
{
    PKPRCB Prcb;
    BOOLEAN Preempted;
    ULONG Processor;
    KPRIORITY OldPriority;
    PKTHREAD NextThread;
#ifdef CONFIG_SMP
    BOOLEAN SearchOtherProcessors;
#endif

    /* Sanity checks */
    ASSERT(Thread->State == DeferredReady);
    ASSERT((Thread->Priority >= 0) && (Thread->Priority <= HIGH_PRIORITY));

    /* Keep priority and affinity fixed until NextProcessor and State are set */
    KiAcquireThreadLock(Thread);

#ifdef CONFIG_SMP
    /* Only look for another processor when a waiting thread becomes ready */
    SearchOtherProcessors = Thread->AdjustReason != AdjustNone;
#endif

    /* Check if we have any adjusts to do */
    if (Thread->AdjustReason == AdjustBoost)
    {
        /* Check if the priority is low enough to qualify for boosting */
        if ((Thread->Priority <= Thread->AdjustIncrement) &&
            (Thread->Priority < (LOW_REALTIME_PRIORITY - 3)) &&
            !(Thread->DisableBoost))
        {
            /* Calculate the new priority based on the adjust increment */
            OldPriority = min(Thread->AdjustIncrement + 1,
                              LOW_REALTIME_PRIORITY - 3);

            /* Make sure we're not decreasing outside of the priority range */
            ASSERT((Thread->PriorityDecrement >= 0) &&
                   (Thread->PriorityDecrement <= Thread->Priority));

            /* Calculate the new priority decrement based on the boost */
            Thread->PriorityDecrement += ((SCHAR)OldPriority - Thread->Priority);

            /* Again verify that this decrement is valid */
            ASSERT((Thread->PriorityDecrement >= 0) &&
                   (Thread->PriorityDecrement <= OldPriority));

            /* Set the new priority */
            Thread->Priority = (SCHAR)OldPriority;
        }

        /* We need 4 quanta, make sure we have them, then decrease by one */
        if (Thread->Quantum < 4) Thread->Quantum = 4;
        Thread->Quantum--;

        /* Make sure the priority is still valid */
        ASSERT((Thread->Priority >= 0) && (Thread->Priority <= HIGH_PRIORITY));

        Thread->AdjustReason = AdjustNone;
    }
    else if (Thread->AdjustReason == AdjustUnwait)
    {
        /* Check if this is a real-time thread */
        if (Thread->Priority < LOW_REALTIME_PRIORITY)
        {
            /* It's not real time, but is it time critical? */
            if (Thread->BasePriority >= (LOW_REALTIME_PRIORITY - 2))
            {
                /* It is, so simply reset its quantum */
                Thread->Quantum = Thread->QuantumReset;
            }
            else
            {
                /* Has the priority been adjusted previously? */
                if (!(Thread->PriorityDecrement) && (Thread->AdjustIncrement))
                {
                    /* Yes, reset its quantum */
                    Thread->Quantum = Thread->QuantumReset;
                }

                /* Wait code already handles quantum adjustment during APCs */
                if (Thread->WaitStatus != STATUS_KERNEL_APC)
                {
                    /* Decrease the quantum by one and check if we're out */
                    if (--Thread->Quantum <= 0)
                    {
                        /* We are, reset the quantum and get a new priority */
                        Thread->Quantum = Thread->QuantumReset;
                        Thread->Priority = KiComputeNewPriority(Thread, 1);
                    }
                }
            }

            /* Now check if we have no decrement and boosts are enabled */
            if (!(Thread->PriorityDecrement) && !(Thread->DisableBoost))
            {
                /* Make sure we have an increment */
                ASSERT(Thread->AdjustIncrement >= 0);

                /* Calculate the new priority after the increment */
                OldPriority = Thread->BasePriority + Thread->AdjustIncrement;

                /* Check if this is a foreground process */
                if (CONTAINING_RECORD(Thread->ApcState.Process, EPROCESS, Pcb)->
                    Vm.Flags.MemoryPriority == MEMORY_PRIORITY_FOREGROUND)
                {
                    /* Apply the foreground boost */
                    OldPriority += PsPrioritySeparation;
                }

                /* Check if this new priority is higher */
                if (OldPriority > Thread->Priority)
                {
                    /* Make sure we don't go into the real time range */
                    if (OldPriority >= LOW_REALTIME_PRIORITY)
                    {
                        /* Normalize it back down one notch */
                        OldPriority = LOW_REALTIME_PRIORITY - 1;
                    }

                    /* Check if the priority is higher then the boosted base */
                    if (OldPriority > (Thread->BasePriority +
                                       Thread->AdjustIncrement))
                    {
                        /* Setup a priority decrement to nullify the boost  */
                        Thread->PriorityDecrement = ((SCHAR)OldPriority -
                                                    Thread->BasePriority -
                                                    Thread->AdjustIncrement);
                    }

                    /* Make sure that the priority decrement is valid */
                    ASSERT((Thread->PriorityDecrement >= 0) &&
                           (Thread->PriorityDecrement <= OldPriority));

                    /* Set this new priority */
                    Thread->Priority = (SCHAR)OldPriority;
                }
            }
        }
        else
        {
            /* It's a real-time thread, so just reset its quantum */
            Thread->Quantum = Thread->QuantumReset;
        }

        /* Make sure the priority makes sense */
        ASSERT((Thread->Priority >= 0) && (Thread->Priority <= HIGH_PRIORITY));

        Thread->AdjustReason = AdjustNone;
    }

    /* Clear thread preemption status and save current values */
    Preempted = Thread->Preempted;
    OldPriority = Thread->Priority;
    Thread->Preempted = FALSE;

    /* Select and lock the target processor */
#ifdef CONFIG_SMP
    Prcb = KiSelectNextProcessor(Thread, SearchOtherProcessors);
#else
    Prcb = KiProcessorBlock[0];
    KiAcquirePrcbLock(Prcb);
#endif

    Processor = Prcb->Number;
    Thread->NextProcessor = Processor;

#ifndef CONFIG_SMP
    /* Check if we have an idle summary */
    if (KiIdleSummary)
    {
        /* Clear it and set this thread as the next one */
        KiIdleSummary = 0;
        Thread->State = Standby;
        Prcb->NextThread = Thread;

        /* Release the locks before the thread can run */
        KiReleaseThreadLock(Thread);
        KiReleasePrcbLock(Prcb);
        return;
    }
#endif // !CONFIG_SMP

    /* Get the next scheduled thread */
    NextThread = Prcb->NextThread;
    if (NextThread)
    {
        /* Sanity check */
        ASSERT(NextThread->State == Standby);
        ASSERT(NextThread != KeGetCurrentThread());

        /* The idle thread on standby is never readied, the processor just gets this one */
        if (NextThread == Prcb->IdleThread)
        {
            Thread->State = Standby;
            Prcb->NextThread = Thread;
            Prcb->IdleSchedule = FALSE;
#ifdef CONFIG_SMP
            KiClearProcessorIdle(Prcb);
#endif
            KiReleaseThreadLock(Thread);
            KiReleasePrcbLock(Prcb);

            if (KeGetCurrentProcessorNumber() != Processor)
                KiIpiSend(AFFINITY_MASK(Processor), IPI_DPC);
            return;
        }

        /* Check if priority changed */
        if (OldPriority > NextThread->Priority)
        {
            /* Preempt the thread */
            NextThread->Preempted = TRUE;

            /* Put this one as the next one */
            Thread->State = Standby;
            Prcb->NextThread = Thread;

            /* Set it in deferred ready mode */
            NextThread->State = DeferredReady;
            NextThread->DeferredProcessor = Prcb->Number;
            KiReleaseThreadLock(Thread);
            KiReleasePrcbLock(Prcb);
            KiDeferredReadyThread(NextThread);
            return;
        }
    }
    else
    {
        /* Set the next thread as the current thread */
        NextThread = Prcb->CurrentThread;
        if (OldPriority > NextThread->Priority)
        {
            /* Preempt it if it's already running */
            if (NextThread->State == Running) NextThread->Preempted = TRUE;

            /* Set the thread on standby and as the next thread */
            Thread->State = Standby;
            ASSERT(Prcb->NextThread != Thread);
            Prcb->NextThread = Thread;

#ifdef CONFIG_SMP
            /* Take an idle processor out of the idle set so no other thread is aimed at it */
            if (NextThread == Prcb->IdleThread)
            {
                Prcb->IdleSchedule = FALSE;
                KiClearProcessorIdle(Prcb);
            }
#endif

            /* Release the locks before the thread can run */
            KiReleaseThreadLock(Thread);
            KiReleasePrcbLock(Prcb);

            /* Check if we're running on another CPU */
            if (KeGetCurrentProcessorNumber() != Processor)
            {
                /* We are, send an IPI */
                KiIpiSend(AFFINITY_MASK(Processor), IPI_DPC);
            }
            return;
        }
    }

    /* Sanity check */
    ASSERT((OldPriority >= 0) && (OldPriority <= HIGH_PRIORITY));

    /* Set this thread as ready */
    Thread->State = Ready;
    Thread->WaitTime = KeTickCount.LowPart;

    /* Insert this thread in the appropriate order */
    Preempted ? InsertHeadList(&Prcb->DispatcherReadyListHead[OldPriority],
                               &Thread->WaitListEntry) :
                InsertTailList(&Prcb->DispatcherReadyListHead[OldPriority],
                               &Thread->WaitListEntry);

    /* Update the ready summary */
    Prcb->ReadySummary |= PRIORITY_MASK(OldPriority);

    /* Sanity check */
    ASSERT(OldPriority == Thread->Priority);

    KiReleaseThreadLock(Thread);
    KiReleasePrcbLock(Prcb);
}

PKTHREAD
FASTCALL
KiSelectNextThread(IN PKPRCB Prcb)
{
    PKTHREAD Thread;

    /* Select a ready thread */
    Thread = KiSelectReadyThread(0, Prcb);
    if (!Thread)
    {
        /* Didn't find any, get the current idle thread */
        Thread = Prcb->IdleThread;

        /* The idle loop looks at the other processors before it settles */
        KiSetProcessorIdle(Prcb);
        Prcb->IdleSchedule = TRUE;
    }

    /* Sanity checks and return the thread */
    ASSERT(Thread != NULL);
    //ASSERT((Thread->BasePriority == 0) || (Thread->Priority != 0));
    return Thread;
}

LONG_PTR
FASTCALL
KiSwapThread(IN PKTHREAD CurrentThread,
             IN PKPRCB Prcb)
{
    BOOLEAN ApcState = FALSE;
    KIRQL WaitIrql;
    LONG_PTR WaitStatus;
    PKTHREAD NextThread;
    ASSERT(KeGetCurrentIrql() >= DISPATCH_LEVEL);

    /* Acquire the PRCB lock */
    KiAcquirePrcbLock(Prcb);

    /* Get the next thread */
    NextThread = Prcb->NextThread;
    if (NextThread)
    {
        ASSERT(NextThread->State == Standby);

        /* Already got a thread, set it up */
        Prcb->NextThread = NULL;
        Prcb->CurrentThread = NextThread;
        NextThread->State = Running;
    }
    else
    {
        /* Try to find a ready thread */
        NextThread = KiSelectReadyThread(0, Prcb);
#ifdef CONFIG_SMP
        if (!NextThread)
        {
            /* Pull work queued on a busy processor before going idle */
            KiReleasePrcbLock(Prcb);
            NextThread = KiSearchOtherReadyQueues(Prcb);
            if (!NextThread)
            {
                /* The queues may have changed while the lock was dropped */
                KiAcquirePrcbLock(Prcb);
                NextThread = Prcb->NextThread;
                if (NextThread)
                    Prcb->NextThread = NULL;
                else
                    NextThread = KiSelectReadyThread(0, Prcb);
            }
        }
#endif
        if (NextThread)
        {
            /* Switch to it */
            Prcb->CurrentThread = NextThread;
            NextThread->State = Running;
        }
        else
        {
            /* Set the idle summary */
            KiSetProcessorIdle(Prcb);

            /* Schedule the idle thread */
            NextThread = Prcb->IdleThread;
            ASSERT(NextThread != CurrentThread);
            Prcb->CurrentThread = NextThread;
            NextThread->State = Running;
        }
    }

#ifdef CONFIG_SMP
    /*
     * Waiting here for a thread another processor is still switching away from can deadlock,
     * since that processor may be waiting for this thread. The idle thread runs it once it is free.
     */
    if ((NextThread != CurrentThread) &&
        (NextThread != Prcb->IdleThread) &&
        (*(volatile BOOLEAN *)&NextThread->SwapBusy))
    {
        ASSERT(Prcb->NextThread == NULL);
        NextThread->State = Standby;
        Prcb->NextThread = NextThread;

        NextThread = Prcb->IdleThread;
        Prcb->CurrentThread = NextThread;
        NextThread->State = Running;
    }
#endif

    /* Sanity check and release the PRCB */
    ASSERT(CurrentThread != Prcb->IdleThread);
    KiReleasePrcbLock(Prcb);

    /* Save the wait IRQL */
    WaitIrql = CurrentThread->WaitIrql;

    /* A wait satisfied before the thread left the processor readies it again, so it is the next thread */
    if (NextThread == CurrentThread)
    {
        /* Unset SwapBusy */
        CurrentThread->SwapBusy = FALSE;

        /* Check for pending APCs */
        if ((NextThread->ApcState.KernelApcPending) &&
            (NextThread->SpecialApcDisable == FALSE) &&
            (WaitIrql == PASSIVE_LEVEL))
        {
            ApcState = TRUE;
        }
    }
    else
    {
        /* Swap contexts */
        ApcState = KiSwapContext(WaitIrql, CurrentThread);
    }

    /* Get the wait status */
    WaitStatus = CurrentThread->WaitStatus;

    /* Check if we need to deliver APCs */
    if (ApcState)
    {
        /* Lower to APC_LEVEL */
        KeLowerIrql(APC_LEVEL);

        /* Deliver APCs */
        KiDeliverApc(KernelMode, NULL, NULL);
        ASSERT(WaitIrql == 0);
    }

    /* Lower IRQL back to what it was and return the wait status */
    KeLowerIrql(WaitIrql);
    return WaitStatus;
}

VOID
NTAPI
KiReadyThread(IN PKTHREAD Thread)
{
    IN PKPROCESS Process = Thread->ApcState.Process;

    /* Check if the process is paged out */
    if (Process->State != ProcessInMemory)
    {
        /* We don't page out processes in ROS */
        ASSERT(FALSE);
    }
    else if (!Thread->KernelStackResident)
    {
        /* Increase the stack count */
        ASSERT(Process->StackCount != MAXULONG_PTR);
        Process->StackCount++;

        /* Set the thread to transition */
        ASSERT(Thread->State != Transition);
        Thread->State = Transition;

        /* The stack is always resident in ROS */
        ASSERT(FALSE);
    }
    else
    {
        /* Insert the thread on the deferred ready list */
        KiInsertDeferredReadyList(Thread);
    }
}

VOID
NTAPI
KiAdjustQuantumThread(IN PKTHREAD Thread)
{
    PKPRCB Prcb = KeGetCurrentPrcb();
    PKTHREAD NextThread;

    /* Acquire thread and PRCB lock */
    KiAcquireThreadLock(Thread);
    KiAcquirePrcbLock(Prcb);

    /* Don't adjust for RT threads */
    if ((Thread->Priority < LOW_REALTIME_PRIORITY) &&
        (Thread->BasePriority < (LOW_REALTIME_PRIORITY - 2)))
    {
        /* Decrease Quantum by one and see if we've ran out */
        if (--Thread->Quantum <= 0)
        {
            /* Return quantum */
            Thread->Quantum = Thread->QuantumReset;

            /* Calculate new Priority */
            Thread->Priority = KiComputeNewPriority(Thread, 1);

            /* Check if there's no next thread scheduled */
            if (!Prcb->NextThread)
            {
                /* Select a ready thread and check if we found one */
                NextThread = KiSelectReadyThread(Thread->Priority, Prcb);
                if (NextThread)
                {
                    /* Set it on standby and switch to it */
                    NextThread->State = Standby;
                    Prcb->NextThread = NextThread;
                }
            }
            else
            {
                /* This thread can be preempted again */
                Thread->Preempted = FALSE;
            }
        }
    }

    /* Release locks */
    KiReleasePrcbLock(Prcb);
    KiReleaseThreadLock(Thread);
    KiExitDispatcher(Thread->WaitIrql, 0);
}

/* Threads knocked out of the real-time range, shown on the bug check screen */
KI_REALTIME_DROP KiRealTimeDrops[4];
ULONG KiRealTimeDropCount;

static
VOID
KiRecordRealTimeDrop(
    _In_ PKTHREAD Thread,
    _In_ KPRIORITY Priority)
{
    PKI_REALTIME_DROP Drop = &KiRealTimeDrops[KiRealTimeDropCount++ % RTL_NUMBER_OF(KiRealTimeDrops)];
    ULONG_PTR Frame;
    ULONG Count = 0;

    RtlZeroMemory(Drop, sizeof(*Drop));
    Drop->Thread = Thread;
    Drop->From = Thread->Priority;
    Drop->To = Priority;

#ifdef _M_ARM64
    Frame = (ULONG_PTR)__getReg(29);
    while (Count < RTL_NUMBER_OF(Drop->Frames) && Frame && !(Frame & 0xF) && MmIsAddressValid((PVOID)Frame))
    {
        Drop->Frames[Count++] = ((PVOID *)Frame)[1];
        if (((PULONG_PTR)Frame)[0] <= Frame)
            break;
        Frame = ((PULONG_PTR)Frame)[0];
    }
#else
    UNREFERENCED_PARAMETER(Frame);
    UNREFERENCED_PARAMETER(Count);
    RtlCaptureStackBackTrace(0, RTL_NUMBER_OF(Drop->Frames), Drop->Frames, NULL);
#endif
}

VOID
FASTCALL
KiSetPriorityThread(IN PKTHREAD Thread,
                    IN KPRIORITY Priority)
{
    PKPRCB Prcb;
    ULONG Processor;
    BOOLEAN RequestInterrupt = FALSE;
    KPRIORITY OldPriority;
    PKTHREAD NewThread;
    KTHREAD_STATE State;
    ASSERT((Priority >= 0) && (Priority <= HIGH_PRIORITY));

    if (Thread->Priority >= LOW_REALTIME_PRIORITY && Priority < LOW_REALTIME_PRIORITY)
        KiRecordRealTimeDrop(Thread, Priority);

    /* Check if priority changed */
    if (Thread->Priority != Priority)
    {
        /* Loop priority setting in case we need to start over */
        for (;;)
        {
            /* Read the state once, it can change under PRCB lock. Volatile keeps the compiler from reading it again */
            State = (KTHREAD_STATE)*(volatile UCHAR *)&Thread->State;

            /* Choose action based on thread's state */
            if (State == Ready)
            {
                /* Make sure we're not on the ready queue */
                if (!Thread->ProcessReadyQueue)
                {
                    /* Get the PRCB for the thread and lock it */
                    Processor = Thread->NextProcessor;
                    Prcb = KiProcessorBlock[Processor];
                    KiAcquirePrcbLock(Prcb);

                    /* Make sure the thread is still ready and on this CPU */
                    if ((Thread->State == Ready) &&
                        (Thread->NextProcessor == Prcb->Number))
                    {
                        /* Sanity check */
                        ASSERT((Prcb->ReadySummary &
                                PRIORITY_MASK(Thread->Priority)));

                        /* Remove it from the current queue */
                        if (RemoveEntryList(&Thread->WaitListEntry))
                        {
                            /* Update the ready summary */
                            Prcb->ReadySummary ^= PRIORITY_MASK(Thread->
                                                                Priority);
                        }

                        /* Update priority */
                        Thread->Priority = (SCHAR)Priority;

                        /* Re-insert it at its current priority */
                        KiInsertDeferredReadyList(Thread);

                        /* Release the PRCB Lock */
                        KiReleasePrcbLock(Prcb);
                    }
                    else
                    {
                        /* Release the lock and loop again */
                        KiReleasePrcbLock(Prcb);
                        continue;
                    }
                }
                else
                {
                    /* It's already on the ready queue, just update priority */
                    Thread->Priority = (SCHAR)Priority;
                }
            }
            else if (State == Standby)
            {
                /* Get the PRCB for the thread and lock it */
                Processor = Thread->NextProcessor;
                Prcb = KiProcessorBlock[Processor];
                KiAcquirePrcbLock(Prcb);

                /* Check if we're still the next thread to run */
                if (Thread == Prcb->NextThread)
                {
                    /* Get the old priority and update ours */
                    OldPriority = Thread->Priority;
                    Thread->Priority = (SCHAR)Priority;

                    /* Check if there was a change */
                    if (Priority < OldPriority)
                    {
                        /* Find a new thread */
                        NewThread = KiSelectReadyThread(Priority + 1, Prcb);
                        if (NewThread)
                        {
                            /* Found a new one, set it on standby */
                            NewThread->State = Standby;
                            Prcb->NextThread = NewThread;

                            /* Dispatch our thread */
                            KiInsertDeferredReadyList(Thread);
                        }
                    }

                    /* Release the PRCB lock */
                    KiReleasePrcbLock(Prcb);
                }
                else
                {
                    /* Release the lock and try again */
                    KiReleasePrcbLock(Prcb);
                    continue;
                }
            }
            else if (State == Running)
            {
                /* Get the PRCB for the thread and lock it */
                Processor = Thread->NextProcessor;
                Prcb = KiProcessorBlock[Processor];
                KiAcquirePrcbLock(Prcb);

                /* Check if we're still the current thread running */
                if (Thread == Prcb->CurrentThread)
                {
                    /* Get the old priority and update ours */
                    OldPriority = Thread->Priority;
                    Thread->Priority = (SCHAR)Priority;

                    /* Check if there was a change and there's no new thread */
                    if ((Priority < OldPriority) && !(Prcb->NextThread))
                    {
                        /* Find a new thread */
                        NewThread = KiSelectReadyThread(Priority + 1, Prcb);
                        if (NewThread)
                        {
                            /* Found a new one, set it on standby */
                            NewThread->State = Standby;
                            Prcb->NextThread = NewThread;

                            /* Request an interrupt */
                            RequestInterrupt = TRUE;
                        }
                    }

                    /* Release the lock and check if we need an interrupt */
                    KiReleasePrcbLock(Prcb);
                    if (RequestInterrupt)
                    {
                        /* Check if we're running on another CPU */
                        if (KeGetCurrentProcessorNumber() != Processor)
                        {
                            /* We are, send an IPI */
                            KiIpiSend(AFFINITY_MASK(Processor), IPI_DPC);
                        }
                    }
                }
                else
                {
                    /* Thread changed, release lock and restart */
                    KiReleasePrcbLock(Prcb);
                    continue;
                }
            }
            else
            {
                /* Any other state, just change priority */
                Thread->Priority = (SCHAR)Priority;
            }

            /* If we got here, then thread state was consistent, so bail out */
            break;
        }
    }
}

#ifdef CONFIG_SMP
static
VOID
KiUpdateEffectiveAffinityThread(
    _In_ PKTHREAD Thread)
{
    PKPRCB Prcb;

    /* Acquire the thread lock */
    KiAcquireThreadLock(Thread);

    /* An idle processor can take a ready thread off this queue until its PRCB is locked */
    for (;;)
    {
        Prcb = KiProcessorBlock[Thread->NextProcessor];
        KiAcquirePrcbLock(Prcb);
        if (Thread->NextProcessor == Prcb->Number)
            break;

        KiReleasePrcbLock(Prcb);
    }

    /* Set the thread's affinity and ideal processor */
    Thread->Affinity = Thread->UserAffinity;
    Thread->IdealProcessor = Thread->UserIdealProcessor;

    /* Check if the affinity doesn't match with the current processor */
    if ((Prcb->SetMember & Thread->Affinity) == 0)
    {
        if (Thread->State == Running)
        {
            /* Check if there is the next thread is selected already */
            if (Prcb->NextThread == NULL)
            {
                /* It is not, select a new thread and set it on standby */
                Prcb->NextThread = KiSelectNextThread(Prcb);
                Prcb->NextThread->State = Standby;
            }

            /* Check if the thread is running on a different processor */
            if (Prcb != KeGetCurrentPrcb())
            {
                /* It is, send an IPI */
                KiIpiSend(AFFINITY_MASK(Thread->NextProcessor), IPI_DPC);
            }
        }
        else if (Thread->State == Standby)
        {
            /* Select a new thread and set it on standby */
            Prcb->NextThread = KiSelectNextThread(Prcb);
            Prcb->NextThread->State = Standby;

            /* Insert the thread back into the ready list */
            KiInsertDeferredReadyList(Thread);
        }
        else if (Thread->State == Ready)
        {
            /* Remove it from the list */
            if (RemoveEntryList(&Thread->WaitListEntry))
            {
                /* The list is empty now, reset the ready summary */
                Prcb->ReadySummary &= ~PRIORITY_MASK(Thread->Priority);
            }

            /* Insert the thread back into the ready list */
            KiInsertDeferredReadyList(Thread);
        }
    }

    KiReleasePrcbLock(Prcb);
    KiReleaseThreadLock(Thread);
}
#endif // CONFIG_SMP

KAFFINITY
FASTCALL
KiSetAffinityThread(IN PKTHREAD Thread,
                    IN KAFFINITY Affinity)
{
    KAFFINITY OldAffinity;

    /* Get the current affinity */
    OldAffinity = Thread->UserAffinity;

    /* Make sure that the affinity is valid */
    if (((Affinity & Thread->ApcState.Process->Affinity) != (Affinity)) ||
        (!Affinity))
    {
        /* Bugcheck the system */
        KeBugCheck(INVALID_AFFINITY_SET);
    }

    /* Update the new affinity */
    Thread->UserAffinity = Affinity;

#ifdef CONFIG_SMP
    /* Check if system affinity is not active */
    if (!Thread->SystemAffinityActive)
    {
        /* Calculate the new ideal processor from the affinity set */
        Thread->UserIdealProcessor =
            KiFindIdealProcessor(Affinity, Thread->UserIdealProcessor);

        /* Update the effective affinity */
        KiUpdateEffectiveAffinityThread(Thread);
    }
#endif

    /* Return the old affinity */
    return OldAffinity;
}

//
// This macro exists because NtYieldExecution locklessly attempts to read from
// the KPRCB's ready summary, and the usual way of going through KeGetCurrentPrcb
// would require getting fs:1C first (or gs), and then doing another dereference.
// In an attempt to minimize the amount of instructions and potential race/tear
// that could happen, Windows seems to define this as a macro that directly acceses
// the ready summary through a single fs: read by going through the KPCR's PrcbData.
//
// See http://research.microsoft.com/en-us/collaboration/global/asia-pacific/programs/trk_case4_process-thread_management.pdf (DEAD_LINK)
//
// We need this per-arch because sometimes it's Prcb and sometimes PrcbData, and
// because on x86 it's FS, and on x64 it's GS (not sure what it is on ARM/PPC).
//
#ifdef _M_IX86
#define KiGetCurrentReadySummary() __readfsdword(FIELD_OFFSET(KIPCR, PrcbData.ReadySummary))
#elif _M_AMD64
#define KiGetCurrentReadySummary() __readgsdword(FIELD_OFFSET(KIPCR, Prcb.ReadySummary))
#else
#define KiGetCurrentReadySummary() KeGetCurrentPrcb()->ReadySummary
#endif

/*
 * @implemented
 */
NTSTATUS
NTAPI
NtYieldExecution(VOID)
{
    NTSTATUS Status;
    KIRQL OldIrql;
    PKPRCB Prcb;
    PKTHREAD Thread, NextThread;

    /* NB: No instructions (other than entry code) should preceed this line */

    /* Fail if there's no ready summary */
    if (!KiGetCurrentReadySummary()) return STATUS_NO_YIELD_PERFORMED;

    /* Now get the current thread, set the status... */
    Status = STATUS_NO_YIELD_PERFORMED;
    Thread = KeGetCurrentThread();

    /* Raise IRQL to synch and get the KPRCB now */
    OldIrql = KeRaiseIrqlToSynchLevel();
    Prcb = KeGetCurrentPrcb();

    /* Now check if there's still a ready summary */
    if (Prcb->ReadySummary)
    {
        /* Acquire thread and PRCB lock */
        KiAcquireThreadLock(Thread);
        KiAcquirePrcbLock(Prcb);

        /* Find a new thread to run if none was selected */
        if (!Prcb->NextThread) Prcb->NextThread = KiSelectReadyThread(1, Prcb);

        /* Make sure we still have a next thread to schedule */
        NextThread = Prcb->NextThread;
        if (NextThread)
        {
            /* Reset quantum and recalculate priority */
            Thread->Quantum = Thread->QuantumReset;
            Thread->Priority = KiComputeNewPriority(Thread, 1);

            /* Release the thread lock */
            KiReleaseThreadLock(Thread);

            /* Set context swap busy */
            KiSetThreadSwapBusy(Thread);

            /* Set the new thread as running */
            Prcb->NextThread = NULL;
            Prcb->CurrentThread = NextThread;
            NextThread->State = Running;

            /* Setup a yield wait and queue the thread */
            Thread->WaitReason = WrYieldExecution;
            KxQueueReadyThread(Thread, Prcb);

            /* Make it wait at APC_LEVEL */
            Thread->WaitIrql = APC_LEVEL;

            /* Sanity check */
            ASSERT(OldIrql <= DISPATCH_LEVEL);

            /* Swap to new thread */
            KiSwapContext(APC_LEVEL, Thread);
            Status = STATUS_SUCCESS;
        }
        else
        {
            /* Release the PRCB and thread lock */
            KiReleasePrcbLock(Prcb);
            KiReleaseThreadLock(Thread);
        }
    }

    /* Lower IRQL and return */
    KeLowerIrql(OldIrql);
    return Status;
}
