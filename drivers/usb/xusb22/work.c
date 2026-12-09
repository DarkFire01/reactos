/*
 * PROJECT:     ReactOS Game Controller Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Periodic work of the headset and Play & Charge objects
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "xusb22.h"

#define NDEBUG
#include <debug.h>

typedef struct _XUSB_WORK_CONTEXT
{
    PXUSB_WORK Work;
} XUSB_WORK_CONTEXT, *PXUSB_WORK_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(XUSB_WORK_CONTEXT, XusbWorkContextGet)

static EVT_WDF_TIMER XusbWorkTick;
static EVT_WDF_WORKITEM XusbWorkRun;

static
BOOLEAN
NTAPI
XusbWorkIdle(
    _In_ PXUSB_WORK Work)
{
    ULONG Index;

    for (Index = 0; Index < XUSB_WORK_ENTRIES; Index++)
    {
        if (Work->Entries[Index].Client != NULL)
            return FALSE;
    }

    return TRUE;
}

/**
 * @brief
 * The 10 ms tick only hands off to the work item, and never queues it twice.
 */
static
VOID
NTAPI
XusbWorkTick(
    _In_ WDFTIMER Timer)
{
    PXUSB_WORK Work = XusbWorkContextGet(Timer)->Work;
    BOOLEAN Enqueue = FALSE;
    KIRQL Irql;

    KeAcquireSpinLock(&Work->Lock, &Irql);
    if (!Work->Queued)
    {
        Work->Queued = TRUE;
        Enqueue = TRUE;
    }
    KeReleaseSpinLock(&Work->Lock, Irql);

    if (Enqueue)
        WdfWorkItemEnqueue(Work->Item);
}

/**
 * @brief
 * Counts every entry down by one tick and runs the ones that just wrapped, outside
 * the lock and from a snapshot, so routines may add and remove work.
 */
static
VOID
NTAPI
XusbWorkRun(
    _In_ WDFWORKITEM Item)
{
    PXUSB_WORK Work = XusbWorkContextGet(Item)->Work;
    PXUSB_WORK_ENTRY Entry;
    ULONG Index;
    KIRQL Irql;

    KeAcquireSpinLock(&Work->Lock, &Irql);
    for (Index = 0; Index < XUSB_WORK_ENTRIES; Index++)
    {
        Entry = &Work->Entries[Index];
        if (Entry->Client == NULL)
            continue;

        Entry->Countdown -= 1;
        if (Entry->Countdown == 0)
            Entry->Countdown = Entry->Period;
    }
    RtlCopyMemory(Work->Due, Work->Entries, sizeof(Work->Due));
    KeReleaseSpinLock(&Work->Lock, Irql);

    for (Index = 0; Index < XUSB_WORK_ENTRIES; Index++)
    {
        Entry = &Work->Due[Index];
        if (Entry->Client != NULL && Entry->Countdown == Entry->Period)
            Entry->Routine(Entry->Client, Entry->Id);

        Entry->Client = NULL;
    }

    KeAcquireSpinLock(&Work->Lock, &Irql);
    Work->Queued = FALSE;
    KeReleaseSpinLock(&Work->Lock, Irql);
}

NTSTATUS
NTAPI
XusbWorkCreate(
    _In_ PXUSB_BUS Bus)
{
    PXUSB_WORK Work = &Bus->Work;
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDF_WORKITEM_CONFIG ItemConfig;
    WDF_TIMER_CONFIG TimerConfig;
    NTSTATUS Status;

    RtlZeroMemory(Work, sizeof(*Work));
    KeInitializeSpinLock(&Work->Lock);

    WDF_WORKITEM_CONFIG_INIT(&ItemConfig, XusbWorkRun);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, XUSB_WORK_CONTEXT);
    Attributes.ParentObject = Bus->Device;
    Status = WdfWorkItemCreate(&ItemConfig, &Attributes, &Work->Item);
    if (!NT_SUCCESS(Status))
        return Status;

    XusbWorkContextGet(Work->Item)->Work = Work;

    WDF_TIMER_CONFIG_INIT_PERIODIC(&TimerConfig, XusbWorkTick, XUSB_WORK_TICK_MS);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, XUSB_WORK_CONTEXT);
    Attributes.ParentObject = Bus->Device;
    Status = WdfTimerCreate(&TimerConfig, &Attributes, &Work->Timer);
    if (!NT_SUCCESS(Status))
        return Status;

    XusbWorkContextGet(Work->Timer)->Work = Work;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Schedules Routine every Period ticks. A client and ID pair that is already there
 * counts as added. Fails only when every entry is taken.
 */
BOOLEAN
NTAPI
XusbWorkAdd(
    _In_ PXUSB_WORK Work,
    _In_ PVOID Client,
    _In_ PXUSB_WORK_ROUTINE Routine,
    _In_ UCHAR Id,
    _In_ UCHAR Period)
{
    PXUSB_WORK_ENTRY Entry;
    PXUSB_WORK_ENTRY Free = NULL;
    BOOLEAN WasIdle = TRUE;
    BOOLEAN Added = FALSE;
    ULONG Index;
    KIRQL Irql;

    KeAcquireSpinLock(&Work->Lock, &Irql);

    for (Index = 0; Index < XUSB_WORK_ENTRIES; Index++)
    {
        Entry = &Work->Entries[Index];
        if (Entry->Client == NULL)
        {
            if (Free == NULL)
                Free = Entry;
            continue;
        }

        WasIdle = FALSE;
        if (Entry->Client == Client && Entry->Id == Id)
        {
            KeReleaseSpinLock(&Work->Lock, Irql);
            return TRUE;
        }
    }

    if (Free != NULL)
    {
        Free->Client = Client;
        Free->Routine = Routine;
        Free->Id = Id;
        Free->Period = Period;
        Free->Countdown = Period;
        Added = TRUE;

        if (WasIdle && !Work->Halted)
            WdfTimerStart(Work->Timer, 0);
    }

    KeReleaseSpinLock(&Work->Lock, Irql);
    return Added;
}

BOOLEAN
NTAPI
XusbWorkRemove(
    _In_ PXUSB_WORK Work,
    _In_ PVOID Client,
    _In_ UCHAR Id)
{
    PXUSB_WORK_ENTRY Entry;
    BOOLEAN Removed = FALSE;
    ULONG Index;
    KIRQL Irql;

    KeAcquireSpinLock(&Work->Lock, &Irql);

    for (Index = 0; Index < XUSB_WORK_ENTRIES; Index++)
    {
        Entry = &Work->Entries[Index];
        if (Entry->Client == Client && Entry->Id == Id)
        {
            RtlZeroMemory(Entry, sizeof(*Entry));
            Removed = TRUE;
        }
    }

    /* The timer stops with the last entry; a stop request never waits */
    if (Removed && !Work->Halted && XusbWorkIdle(Work))
        WdfTimerStop(Work->Timer, FALSE);

    KeReleaseSpinLock(&Work->Lock, Irql);
    return Removed;
}

/**
 * @brief
 * Restarts the tick after D0 entry if anything is scheduled.
 */
VOID
NTAPI
XusbWorkResume(
    _In_ PXUSB_WORK Work)
{
    KIRQL Irql;

    KeAcquireSpinLock(&Work->Lock, &Irql);
    if (!Work->Halted && !XusbWorkIdle(Work))
        WdfTimerStart(Work->Timer, 0);
    KeReleaseSpinLock(&Work->Lock, Irql);
}

VOID
NTAPI
XusbWorkPause(
    _In_ PXUSB_WORK Work)
{
    WdfTimerStop(Work->Timer, FALSE);
}

/**
 * @brief
 * The device is gone: the tick stops for good, entries stay but never run again.
 */
VOID
NTAPI
XusbWorkHalt(
    _In_ PXUSB_WORK Work)
{
    KIRQL Irql;

    KeAcquireSpinLock(&Work->Lock, &Irql);
    Work->Halted = TRUE;
    WdfTimerStop(Work->Timer, FALSE);
    KeReleaseSpinLock(&Work->Lock, Irql);
}

/**
 * @brief
 * Waits until no routine runs any more, so the clients can be freed.
 */
VOID
NTAPI
XusbWorkFlush(
    _In_ PXUSB_WORK Work)
{
    PAGED_CODE();

    XusbWorkHalt(Work);
    WdfTimerStop(Work->Timer, TRUE);
    WdfWorkItemFlush(Work->Item);
}
