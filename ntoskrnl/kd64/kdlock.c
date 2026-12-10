/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            ntoskrnl/kd64/kdlock.c
 * PURPOSE:         KD64 Port Lock and Breakin Support
 * PROGRAMMERS:     Alex Ionescu (alex.ionescu@reactos.org)
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* GLOBALS *******************************************************************/

/* Longest one debugger entry waits for the port, and the step it waits in */
#define KD_PORT_WAIT_LIMIT_US   2000000
#define KD_PORT_WAIT_STEP_US    10

/* Set once a wait ran out, so a port that stays held costs one wait, not one per entry */
BOOLEAN KdpPortWaitExpired;

/* PRIVATE FUNCTIONS *********************************************************/

VOID
NTAPI
KdpPortLock(VOID)
{
    /* Acquire the lock */
    KiAcquireSpinLock(&KdpDebuggerLock);
}

VOID
NTAPI
KdpPortUnlock(VOID)
{
    /* Release the lock */
    KiReleaseSpinLock(&KdpDebuggerLock);
}

/**
 * @brief
 * Checks whether the current thread already holds the debugger port.
 *
 * @return
 * TRUE when it does. Only checked builds record the holder, so free builds
 * always answer FALSE.
 */
BOOLEAN
NTAPI
KdpIsPortHeldByCaller(VOID)
{
#if DBG
    return *(volatile KSPIN_LOCK *)&KdpDebuggerLock == ((KSPIN_LOCK)KeGetCurrentThread() | 1);
#else
    return FALSE;
#endif
}

/**
 * @brief
 * Waits for the processor holding the debugger port to give it back.
 *
 * @param[in,out] Waited
 * Microseconds this debugger entry has waited so far; updated.
 *
 * @return
 * TRUE when the port is free, FALSE when the entry ran out of time.
 */
BOOLEAN
NTAPI
KdpWaitForPortRelease(
    _Inout_ PULONG Waited)
{
    while (*(volatile KSPIN_LOCK *)&KdpDebuggerLock != 0)
    {
        if (*Waited >= KD_PORT_WAIT_LIMIT_US)
            return FALSE;

        KeStallExecutionProcessor(KD_PORT_WAIT_STEP_US);
        *Waited += KD_PORT_WAIT_STEP_US;
    }

    return TRUE;
}

BOOLEAN
NTAPI
KdpPollBreakInWithPortLock(VOID)
{
    BOOLEAN DoBreak = FALSE;

    /* First make sure that KD is enabled */
    if (KdDebuggerEnabled)
    {
        /* Check if a CTRL-C is in the queue */
        if (KdpContext.KdpControlCPending)
        {
            /* Set it and prepare for break */
            DoBreak = TRUE;
            KdpContext.KdpControlCPending = FALSE;
        }
        else
        {
            /* Now get a packet */
            if (KdReceivePacket(PACKET_TYPE_KD_POLL_BREAKIN,
                                NULL,
                                NULL,
                                NULL,
                                NULL) == KdPacketReceived)
            {
                /* Successful breakin */
                DoBreak = TRUE;
            }
        }
    }

    /* Tell the caller to do a break */
    return DoBreak;
}

/* PUBLIC FUNCTIONS **********************************************************/

/*
 * @implemented
 */
BOOLEAN
NTAPI
KdPollBreakIn(VOID)
{
    BOOLEAN DoBreak = FALSE, Enable;

    /* First make sure that KD is enabled */
    if (KdDebuggerEnabled)
    {
        /* Disable interrupts */
        Enable = KeDisableInterrupts();

        /* Check if a CTRL-C is in the queue */
        if (KdpContext.KdpControlCPending)
        {
            /* Set it and prepare for break */
            KdpControlCPressed = TRUE;
            DoBreak = TRUE;
            KdpContext.KdpControlCPending = FALSE;
        }
        else
        {
            KIRQL OldIrql;
            /* Try to acquire the lock */
            KeRaiseIrql(HIGH_LEVEL, &OldIrql);
            if (KeTryToAcquireSpinLockAtDpcLevel(&KdpDebuggerLock))
            {
                /* Now get a packet */
                if (KdReceivePacket(PACKET_TYPE_KD_POLL_BREAKIN,
                                    NULL,
                                    NULL,
                                    NULL,
                                    NULL) == KdPacketReceived)
                {
                    /* Successful breakin */
                    DoBreak = TRUE;
                    KdpControlCPressed = TRUE;
                }

                /* Let go of the port */
                KdpPortUnlock();
            }
            KeLowerIrql(OldIrql);
        }

        /* Re-enable interrupts */
        KeRestoreInterrupts(Enable);
    }

    /* Tell the caller to do a break */
    return DoBreak;
}
