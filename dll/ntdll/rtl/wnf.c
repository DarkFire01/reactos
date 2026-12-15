/*
 * PROJECT:     ReactOS NT User-Mode DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows Notification Facility user mode subscriptions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * The kernel keeps one subscription per state name and process. Every user
 * subscription hangs off the name it watches. A threadpool wait fetches what
 * the kernel delivers and a threadpool timer runs callbacks that asked to be
 * called again later.
 */

/* INCLUDES *******************************************************************/

#include <ntdll.h>

#define NDEBUG
#include <debug.h>

/* Threadpool exports, implemented in sdk/lib/rtl/wine/threadpool.c */
NTSTATUS
NTAPI
TpAllocWait(
    _Out_ PTP_WAIT *Wait,
    _In_ PTP_WAIT_CALLBACK Callback,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID Environment);

BOOLEAN
NTAPI
TpSetWaitEx(
    _In_ PTP_WAIT Wait,
    _In_opt_ HANDLE Handle,
    _In_opt_ PLARGE_INTEGER Timeout,
    _Reserved_ PVOID Reserved);

VOID
NTAPI
TpReleaseWait(
    _In_ PTP_WAIT Wait);

NTSTATUS
NTAPI
TpAllocTimer(
    _Out_ PTP_TIMER *Timer,
    _In_ PTP_TIMER_CALLBACK Callback,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID Environment);

BOOLEAN
NTAPI
TpSetTimerEx(
    _In_ PTP_TIMER Timer,
    _In_opt_ PLARGE_INTEGER DueTime,
    _In_ LONG Period,
    _In_ LONG WindowLength);

VOID
NTAPI
TpReleaseTimer(
    _In_ PTP_TIMER Timer);

BOOL
NTAPI
RtlQueryUnbiasedInterruptTime(
    _Out_ PULONGLONG Time);

/* DATA ***********************************************************************/

/* Subscription kinds */
#define RTLP_WNF_META_SUBSCRIPTION      0x1
#define RTLP_WNF_DATA_SUBSCRIPTION      0x4

#define RTLP_WNF_EVENT_BITS             5
#define RTLP_WNF_DATA_EVENTS            (WNF_EVENT_DATA_CHANGED | WNF_EVENT_NAME_DESTROYED)
#define RTLP_WNF_META_EVENTS            (WNF_EVENT_SUBSCRIBERS_PRESENT | WNF_EVENT_NO_SUBSCRIBERS | WNF_EVENT_QUIESCENT)

/* Retry delays in milliseconds */
#define RTLP_WNF_NO_MEMORY_DELAY        500
#define RTLP_WNF_RETRY_DELAY            1000
#define RTLP_WNF_MAXIMUM_DELAY          3600000

/* A retry due within 50 ms counts as due now, in 100 ns units */
#define RTLP_WNF_RETRY_SLACK            500000

/* Delivery is fetched again after five seconds when the kernel failed */
#define RTLP_WNF_FETCH_DELAY            (-50000000LL)

#define RTLP_WNF_DESCRIPTOR_SIZE        (sizeof(WNF_DELIVERY_DESCRIPTOR) + WNF_MAXIMUM_DATA_SIZE)

typedef struct _RTLP_WNF_GROUP
{
    LIST_ENTRY Link;
    RTL_SRWLOCK Lock;
    LONG References;
    ULONG GroupId;
} RTLP_WNF_GROUP, *PRTLP_WNF_GROUP;

typedef enum _RTLP_WNF_NAME_STATE
{
    RtlpWnfNameIdle,
    RtlpWnfNameDispatching,
    RtlpWnfNameRetryPending
} RTLP_WNF_NAME_STATE;

typedef struct _RTLP_WNF_NAME
{
    RTL_BALANCED_NODE Node;
    WNF_STATE_NAME StateName;
    ULONG64 KernelId;
    WNF_CHANGE_STAMP ChangeStamp;
    RTL_SRWLOCK Lock;
    LIST_ENTRY Subscriptions;
    LONG References;
    ULONG EventCounts[RTLP_WNF_EVENT_BITS];
    RTLP_WNF_NAME_STATE State;
    PWNF_DELIVERY_DESCRIPTOR Pending;
    ULONGLONG RetryTime;
} RTLP_WNF_NAME, *PRTLP_WNF_NAME;

typedef struct _RTLP_WNF_SUBSCRIPTION
{
    LIST_ENTRY Link;
    PRTLP_WNF_NAME Name;
    LONG References;
    union
    {
        PWNF_USER_CALLBACK DataCallback;
        PWNF_META_NOTIFICATION_CALLBACK MetaCallback;
    };
    PVOID CallbackContext;
    PVOID SubProcessTag;
    WNF_CHANGE_STAMP ChangeStamp;
    ULONG Kind;
    ULONG EventMask;
    BOOLEAN Unsubscribed;
    BOOLEAN Deferred;
    BOOLEAN SkipMeta;
    BOOLEAN RetryPending;
    PRTLP_WNF_GROUP Group;
    volatile LONG *Released;
    PWNF_SUBSCRIPTION_COMPLETION_CALLBACK CompletionCallback;
    PVOID CompletionContext;
    ULONG CallbackThreadId;
    ULONG RetryCount;
    ULONG RetryDelay;
    WNF_CHANGE_STAMP RetryChangeStamp;
    ULONGLONG RetryTime;
} RTLP_WNF_SUBSCRIPTION, *PRTLP_WNF_SUBSCRIPTION;

typedef struct _RTLP_WNF_META_WAIT
{
    ULONG Events;
    HANDLE Event;
    LONG Signaled;
} RTLP_WNF_META_WAIT, *PRTLP_WNF_META_WAIT;

static RTL_RUN_ONCE RtlpWnfInitOnce = RTL_RUN_ONCE_INIT;
static RTL_SRWLOCK RtlpWnfLock = RTL_SRWLOCK_INIT;
static RTL_RB_TREE RtlpWnfNames;
static RTL_SRWLOCK RtlpWnfGroupLock = RTL_SRWLOCK_INIT;
static LIST_ENTRY RtlpWnfGroups = { &RtlpWnfGroups, &RtlpWnfGroups };
static PTP_TIMER RtlpWnfRetryTimer;
static LONG RtlpWnfRetryTimerArmed;
static LONG RtlpWnfLastGroupId;

/* PRIVATE FUNCTIONS **********************************************************/

static
ULONGLONG
RtlpWnfCurrentTime(VOID)
{
    ULONGLONG Time;

    RtlQueryUnbiasedInterruptTime(&Time);
    return Time;
}

static
ULONG
RtlpWnfCurrentThreadId(VOID)
{
    return HandleToUlong(NtCurrentTeb()->ClientId.UniqueThread);
}

/* True when Stamp is past Seen, a Seen of 0 means nothing was seen yet */
static
BOOLEAN
RtlpWnfIsNewerStamp(
    _In_ WNF_CHANGE_STAMP Stamp,
    _In_ WNF_CHANGE_STAMP Seen)
{
    return (Seen == 0 || (LONG)(Stamp - Seen) > 0);
}

static
PRTLP_WNF_GROUP
RtlpWnfReferenceGroup(
    _In_ ULONG GroupId)
{
    PRTLP_WNF_GROUP Group, NewGroup;
    PLIST_ENTRY Entry;

    RtlAcquireSRWLockShared(&RtlpWnfGroupLock);
    for (Entry = RtlpWnfGroups.Flink; Entry != &RtlpWnfGroups; Entry = Entry->Flink)
    {
        Group = CONTAINING_RECORD(Entry, RTLP_WNF_GROUP, Link);
        if (Group->GroupId == GroupId)
        {
            InterlockedIncrement(&Group->References);
            RtlReleaseSRWLockShared(&RtlpWnfGroupLock);
            return Group;
        }
    }
    RtlReleaseSRWLockShared(&RtlpWnfGroupLock);

    NewGroup = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*NewGroup));
    if (!NewGroup)
        return NULL;

    RtlInitializeSRWLock(&NewGroup->Lock);
    NewGroup->GroupId = GroupId;
    NewGroup->References = 1;

    /* Someone may have added the group while the lock was dropped */
    RtlAcquireSRWLockExclusive(&RtlpWnfGroupLock);
    for (Entry = RtlpWnfGroups.Flink; Entry != &RtlpWnfGroups; Entry = Entry->Flink)
    {
        Group = CONTAINING_RECORD(Entry, RTLP_WNF_GROUP, Link);
        if (Group->GroupId == GroupId)
        {
            InterlockedIncrement(&Group->References);
            RtlReleaseSRWLockExclusive(&RtlpWnfGroupLock);
            RtlFreeHeap(RtlGetProcessHeap(), 0, NewGroup);
            return Group;
        }
    }

    InsertTailList(&RtlpWnfGroups, &NewGroup->Link);
    RtlReleaseSRWLockExclusive(&RtlpWnfGroupLock);
    return NewGroup;
}

static
VOID
RtlpWnfDereferenceGroup(
    _In_ PRTLP_WNF_GROUP Group)
{
    RtlAcquireSRWLockExclusive(&RtlpWnfGroupLock);
    if (InterlockedDecrement(&Group->References))
    {
        RtlReleaseSRWLockExclusive(&RtlpWnfGroupLock);
        return;
    }

    RemoveEntryList(&Group->Link);
    RtlReleaseSRWLockExclusive(&RtlpWnfGroupLock);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Group);
}

static
ULONG64
RtlpWnfNameKey(
    _In_ const WNF_STATE_NAME *StateName)
{
    ULONG64 Key;

    RtlCopyMemory(&Key, StateName, sizeof(Key));
    return Key;
}

/**
 * @brief
 * Looks a state name up in the tree. The caller holds the global lock.
 * @return The entry, or NULL with the slot a new entry would go in.
 */
static
PRTLP_WNF_NAME
RtlpWnfSearchName(
    _In_ const WNF_STATE_NAME *StateName,
    _Out_opt_ PRTL_BALANCED_NODE *Parent,
    _Out_opt_ PBOOLEAN Right)
{
    PRTL_BALANCED_NODE Node = RtlpWnfNames.Root;
    PRTL_BALANCED_NODE Last = NULL;
    BOOLEAN GoRight = FALSE;
    ULONG64 Key = RtlpWnfNameKey(StateName);
    ULONG64 NodeKey;

    while (Node)
    {
        NodeKey = RtlpWnfNameKey(&CONTAINING_RECORD(Node, RTLP_WNF_NAME, Node)->StateName);
        if (Key == NodeKey)
            return CONTAINING_RECORD(Node, RTLP_WNF_NAME, Node);

        Last = Node;
        GoRight = Key > NodeKey;
        Node = GoRight ? Node->Right : Node->Left;
    }

    if (Parent)
        *Parent = Last;
    if (Right)
        *Right = GoRight;
    return NULL;
}

/* Caller holds the global lock */
static
PRTLP_WNF_NAME
RtlpWnfFindName(
    _In_ const WNF_STATE_NAME *StateName)
{
    return RtlpWnfSearchName(StateName, NULL, NULL);
}

/* In order walk of the tree, the caller holds the global lock */
static
PRTLP_WNF_NAME
RtlpWnfNextName(
    _In_opt_ PRTLP_WNF_NAME Name)
{
    PRTL_BALANCED_NODE Node;
    PRTL_BALANCED_NODE Parent;

    if (!Name)
    {
        Node = RtlpWnfNames.Min;
        return Node ? CONTAINING_RECORD(Node, RTLP_WNF_NAME, Node) : NULL;
    }

    Node = &Name->Node;
    if (Node->Right)
    {
        Node = Node->Right;
        while (Node->Left)
            Node = Node->Left;
        return CONTAINING_RECORD(Node, RTLP_WNF_NAME, Node);
    }

    for (;;)
    {
        Parent = RTL_BALANCED_NODE_GET_PARENT_POINTER(Node);
        if (!Parent)
            return NULL;
        if (Parent->Left == Node)
            return CONTAINING_RECORD(Parent, RTLP_WNF_NAME, Node);
        Node = Parent;
    }
}

/**
 * @brief
 * Finds the entry of a state name or creates it, and takes a reference.
 */
static
NTSTATUS
RtlpWnfReferenceName(
    _In_ const WNF_STATE_NAME *StateName,
    _In_opt_ PCWNF_TYPE_ID TypeId,
    _Out_ PRTLP_WNF_NAME *Result)
{
    PRTLP_WNF_NAME Name, NewName;
    PRTL_BALANCED_NODE Parent;
    BOOLEAN Right;

    /* Typed state names are not checked on this side */
    if (TypeId)
        return STATUS_INVALID_PARAMETER;

    RtlAcquireSRWLockShared(&RtlpWnfLock);
    Name = RtlpWnfFindName(StateName);
    if (Name)
    {
        InterlockedIncrement(&Name->References);
        RtlReleaseSRWLockShared(&RtlpWnfLock);
        *Result = Name;
        return STATUS_SUCCESS;
    }
    RtlReleaseSRWLockShared(&RtlpWnfLock);

    NewName = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*NewName));
    if (!NewName)
        return STATUS_NO_MEMORY;

    NewName->StateName = *StateName;
    NewName->References = 1;
    NewName->State = RtlpWnfNameIdle;
    RtlInitializeSRWLock(&NewName->Lock);
    InitializeListHead(&NewName->Subscriptions);

    RtlAcquireSRWLockExclusive(&RtlpWnfLock);
    Name = RtlpWnfSearchName(StateName, &Parent, &Right);
    if (Name)
    {
        InterlockedIncrement(&Name->References);
        RtlReleaseSRWLockExclusive(&RtlpWnfLock);
        RtlFreeHeap(RtlGetProcessHeap(), 0, NewName);
        *Result = Name;
        return STATUS_SUCCESS;
    }

    RtlRbInsertNodeEx(&RtlpWnfNames, Parent, Right, &NewName->Node);
    RtlReleaseSRWLockExclusive(&RtlpWnfLock);

    *Result = NewName;
    return STATUS_SUCCESS;
}

/* The kernel subscription goes away with the last reference */
static
VOID
RtlpWnfDereferenceName(
    _In_ PRTLP_WNF_NAME Name)
{
    RtlAcquireSRWLockExclusive(&RtlpWnfLock);
    RtlAcquireSRWLockExclusive(&Name->Lock);

    if (InterlockedDecrement(&Name->References))
    {
        RtlReleaseSRWLockExclusive(&Name->Lock);
        RtlReleaseSRWLockExclusive(&RtlpWnfLock);
        return;
    }

    NtUnsubscribeWnfStateChange(&Name->StateName);
    RtlRbRemoveNode(&RtlpWnfNames, &Name->Node);

    RtlReleaseSRWLockExclusive(&Name->Lock);
    RtlReleaseSRWLockExclusive(&RtlpWnfLock);

    if (Name->Pending)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Name->Pending);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Name);
}

/**
 * @brief
 * Counts the events of a subscription in or out of its name.
 *
 * @return
 * The events at least one subscription of the name still wants, which is
 * what the kernel subscription asks for.
 */
static
ULONG
RtlpWnfCountEvents(
    _Inout_ PRTLP_WNF_NAME Name,
    _In_ ULONG EventMask,
    _In_ BOOLEAN Add)
{
    ULONG Index, Wanted = 0;

    for (Index = 0; Index < RTLP_WNF_EVENT_BITS; Index++)
    {
        if (EventMask & (1 << Index))
        {
            if (Add)
                Name->EventCounts[Index] += 1;
            else
                Name->EventCounts[Index] -= 1;
        }

        if (Name->EventCounts[Index])
            Wanted |= (1 << Index);
    }

    return Wanted;
}

/**
 * @brief
 * Drops a reference to a subscription. The last one unlinks and frees it.
 *
 * @remarks
 * Caller holds the name lock. A completion callback handed back must be
 * called by the caller.
 */
static
VOID
RtlpWnfReleaseSubscription(
    _In_ PRTLP_WNF_SUBSCRIPTION Subscription,
    _Out_ PWNF_SUBSCRIPTION_COMPLETION_CALLBACK *Completion,
    _Out_ PVOID *CompletionContext)
{
    volatile LONG *Released;

    *Completion = NULL;
    *CompletionContext = NULL;

    if (InterlockedDecrement(&Subscription->References))
        return;

    if (Subscription->Group)
        RtlpWnfDereferenceGroup(Subscription->Group);

    RemoveEntryList(&Subscription->Link);

    Released = Subscription->Released;
    *Completion = Subscription->CompletionCallback;
    *CompletionContext = Subscription->CompletionContext;
    RtlFreeHeap(RtlGetProcessHeap(), 0, Subscription);

    /* Wake RtlUnsubscribeWnfNotificationWaitForCompletion */
    if (Released)
    {
        InterlockedExchange((PLONG)Released, TRUE);
        RtlWakeAddressAll((PVOID)Released);
    }
}

/**
 * @brief
 * Adds a subscription to its name and brings the kernel subscription in line.
 */
static
NTSTATUS
RtlpWnfLinkSubscription(
    _In_ PRTLP_WNF_NAME Name,
    _In_ PRTLP_WNF_SUBSCRIPTION Subscription)
{
    PRTLP_WNF_SUBSCRIPTION Other;
    WNF_CHANGE_STAMP Lowest;
    PLIST_ENTRY Entry;
    ULONG64 KernelId = 0;
    ULONG Wanted;
    NTSTATUS Status;

    RtlAcquireSRWLockExclusive(&RtlpWnfLock);
    RtlAcquireSRWLockExclusive(&Name->Lock);

    InsertTailList(&Name->Subscriptions, &Subscription->Link);
    Subscription->Name = Name;

    /* Meta events of a delivery already running are not for a newcomer */
    if (Name->State == RtlpWnfNameDispatching && (Subscription->EventMask & ~RTLP_WNF_DATA_EVENTS))
        Subscription->SkipMeta = TRUE;

    Wanted = RtlpWnfCountEvents(Name, Subscription->EventMask, TRUE);

    /* The kernel starts from the oldest stamp a subscription has seen */
    Lowest = Subscription->ChangeStamp;
    if (Name->ChangeStamp < Lowest)
    {
        for (Entry = Name->Subscriptions.Flink; Entry != &Name->Subscriptions; Entry = Entry->Flink)
        {
            Other = CONTAINING_RECORD(Entry, RTLP_WNF_SUBSCRIPTION, Link);
            if (Other->ChangeStamp < Lowest)
                Lowest = Other->ChangeStamp;
        }
    }
    Name->ChangeStamp = Lowest;

    Status = NtSubscribeWnfStateChange(&Name->StateName, Name->ChangeStamp, Wanted, &KernelId);
    if (NT_SUCCESS(Status))
        Name->KernelId = KernelId;

    RtlReleaseSRWLockExclusive(&Name->Lock);
    RtlReleaseSRWLockExclusive(&RtlpWnfLock);
    return Status;
}

/**
 * @brief
 * Ends a subscription without waiting for a callback that runs for it.
 *
 * @return
 * STATUS_UNSUCCESSFUL when the subscription was already ended.
 */
static
NTSTATUS
RtlpWnfUnsubscribe(
    _In_ PRTLP_WNF_SUBSCRIPTION Subscription)
{
    PWNF_SUBSCRIPTION_COMPLETION_CALLBACK Completion;
    PRTLP_WNF_NAME Name = Subscription->Name;
    NTSTATUS Status = STATUS_SUCCESS;
    PVOID CompletionContext;
    ULONG64 KernelId = 0;
    ULONG Wanted;

    RtlAcquireSRWLockExclusive(&RtlpWnfLock);
    RtlAcquireSRWLockExclusive(&Name->Lock);

    if (Subscription->Unsubscribed)
    {
        RtlReleaseSRWLockExclusive(&Name->Lock);
        RtlReleaseSRWLockExclusive(&RtlpWnfLock);
        return STATUS_UNSUCCESSFUL;
    }

    Subscription->Unsubscribed = TRUE;
    Wanted = RtlpWnfCountEvents(Name, Subscription->EventMask, FALSE);

    if (Name->KernelId)
    {
        Status = NtSubscribeWnfStateChange(&Name->StateName, Name->ChangeStamp, Wanted, &KernelId);
        if (NT_SUCCESS(Status))
            Name->KernelId = KernelId;
        else if (Status == STATUS_TOO_LATE || Status == STATUS_OBJECT_NAME_NOT_FOUND)
            Status = STATUS_SUCCESS;
    }

    RtlpWnfReleaseSubscription(Subscription, &Completion, &CompletionContext);

    RtlReleaseSRWLockExclusive(&Name->Lock);
    RtlReleaseSRWLockExclusive(&RtlpWnfLock);

    if (Completion)
        Completion(CompletionContext);

    RtlpWnfDereferenceName(Name);
    return Status;
}

/**
 * @brief
 * Plans the next call of a callback that returned STATUS_RETRY or
 * STATUS_NO_MEMORY. Running out of memory backs off twice as long each time.
 */
static
VOID
RtlpWnfScheduleRetry(
    _Inout_ PRTLP_WNF_SUBSCRIPTION Subscription,
    _In_ NTSTATUS Status,
    _In_ WNF_CHANGE_STAMP ChangeStamp)
{
    if (Subscription->RetryChangeStamp < ChangeStamp)
    {
        Subscription->RetryCount = 0;
        Subscription->RetryChangeStamp = ChangeStamp;
    }

    if (Status == STATUS_NO_MEMORY)
    {
        if (!Subscription->RetryCount)
            Subscription->RetryDelay = RTLP_WNF_NO_MEMORY_DELAY;
        else
            Subscription->RetryDelay = min(Subscription->RetryDelay * 2, RTLP_WNF_MAXIMUM_DELAY);
    }
    else
    {
        Subscription->RetryDelay = RTLP_WNF_RETRY_DELAY;
    }

    Subscription->RetryCount += 1;
    Subscription->RetryPending = TRUE;
    Subscription->RetryTime = RtlpWnfCurrentTime() + (ULONGLONG)Subscription->RetryDelay * 10000;
}

/* Caller holds the name lock */
static
VOID
RtlpWnfUpdateNameRetryTime(
    _Inout_ PRTLP_WNF_NAME Name)
{
    PRTLP_WNF_SUBSCRIPTION Subscription;
    ULONGLONG Earliest = 0;
    PLIST_ENTRY Entry;

    for (Entry = Name->Subscriptions.Flink; Entry != &Name->Subscriptions; Entry = Entry->Flink)
    {
        Subscription = CONTAINING_RECORD(Entry, RTLP_WNF_SUBSCRIPTION, Link);
        if (!(Subscription->Kind & RTLP_WNF_DATA_SUBSCRIPTION) || !Subscription->RetryPending)
            continue;

        if (!Earliest || Subscription->RetryTime < Earliest)
            Earliest = Subscription->RetryTime;
    }

    Name->RetryTime = Earliest;
}

/**
 * @brief
 * Arms the retry timer for the earliest name waiting for a retry, unless
 * it is armed already.
 */
static
VOID
RtlpWnfArmRetryTimer(VOID)
{
    LARGE_INTEGER DueTime;
    ULONGLONG Earliest = 0, Now;
    BOOLEAN Found = FALSE;
    PRTLP_WNF_NAME Name;

    RtlAcquireSRWLockShared(&RtlpWnfLock);

    for (Name = RtlpWnfNextName(NULL); Name; Name = RtlpWnfNextName(Name))
    {
        RtlAcquireSRWLockShared(&Name->Lock);
        if (Name->State == RtlpWnfNameRetryPending && (!Earliest || Name->RetryTime < Earliest))
        {
            Earliest = Name->RetryTime;
            Found = TRUE;
        }
        RtlReleaseSRWLockShared(&Name->Lock);
    }

    if (Found && !InterlockedCompareExchange(&RtlpWnfRetryTimerArmed, TRUE, FALSE))
    {
        Now = RtlpWnfCurrentTime();
        DueTime.QuadPart = -(LONGLONG)((Now <= Earliest) ? (Earliest - Now) : RTLP_WNF_RETRY_SLACK);
        TpSetTimerEx(RtlpWnfRetryTimer, &DueTime, 0, 50);
    }

    RtlReleaseSRWLockShared(&RtlpWnfLock);
}

/**
 * @brief
 * Tells whether a delivery is for a subscription right now.
 */
static
BOOLEAN
RtlpWnfWantsDelivery(
    _In_ PRTLP_WNF_SUBSCRIPTION Subscription,
    _In_ PWNF_DELIVERY_DESCRIPTOR Descriptor,
    _In_ ULONG Events,
    _In_ ULONGLONG Now)
{
    BOOLEAN Wanted;

    if (Subscription->Unsubscribed || !Events)
        return FALSE;

    Wanted = ((Events & WNF_EVENT_DATA_CHANGED) &&
              RtlpWnfIsNewerStamp(Descriptor->ChangeStamp, Subscription->ChangeStamp));

    if ((Events & ~WNF_EVENT_DATA_CHANGED) && !Subscription->SkipMeta)
        Wanted = TRUE;

    if (Events & WNF_EVENT_NAME_DESTROYED)
        Wanted = TRUE;

    if (!Wanted)
        return FALSE;

    /* A callback that asked to be called again waits for its time or for newer data */
    if (Subscription->RetryPending &&
        Now < Subscription->RetryTime &&
        Subscription->RetryChangeStamp &&
        (LONG)(Descriptor->ChangeStamp - Subscription->RetryChangeStamp) <= 0)
    {
        return FALSE;
    }

    return TRUE;
}

/**
 * @brief
 * Calls the callback of a subscription for the events of a delivery.
 *
 * @return
 * What the data callback returned, or STATUS_SUCCESS when no data callback
 * ran last.
 */
static
NTSTATUS
RtlpWnfInvokeCallback(
    _In_ PRTLP_WNF_SUBSCRIPTION Subscription,
    _In_ PWNF_DELIVERY_DESCRIPTOR Descriptor,
    _In_ ULONG Events)
{
    WNF_STATE_NAME StateName = Subscription->Name->StateName;
    PTEB Teb = NtCurrentTeb();
    NTSTATUS Status = STATUS_SUCCESS;
    PVOID SavedTag;

    SavedTag = Teb->SubProcessTag;
    Teb->SubProcessTag = Subscription->SubProcessTag;

    if (Events & WNF_EVENT_DATA_CHANGED)
    {
        Status = Subscription->DataCallback(StateName,
                                            Descriptor->ChangeStamp,
                                            NULL,
                                            Subscription->CallbackContext,
                                            (PUCHAR)Descriptor + Descriptor->StateDataOffset,
                                            Descriptor->StateDataSize);
    }

    /* A data subscription that failed on the last data does not hear about the end */
    if ((Events & WNF_EVENT_NAME_DESTROYED) &&
        (NT_SUCCESS(Status) || !(Subscription->Kind & RTLP_WNF_DATA_SUBSCRIPTION)))
    {
        Subscription->DataCallback(StateName, 0, NULL, Subscription->CallbackContext, NULL, 0);
        Status = STATUS_SUCCESS;
    }

    if (Events & ~RTLP_WNF_DATA_EVENTS)
    {
        Subscription->MetaCallback(StateName, Subscription->CallbackContext, Events);
        Status = STATUS_SUCCESS;
    }

    Teb->SubProcessTag = SavedTag;
    return Status;
}

/**
 * @brief
 * Runs the subscriptions of a name for one delivery.
 *
 * @param[in] DeferredOnly
 * FALSE for the first pass, which skips a subscription whose serialization
 * group is busy. TRUE for the second pass, which waits for those.
 *
 * @return
 * TRUE when a callback asked to be called again.
 */
static
BOOLEAN
RtlpWnfRunSubscriptions(
    _In_ PWNF_DELIVERY_DESCRIPTOR Descriptor,
    _In_ PRTLP_WNF_NAME Name,
    _In_ BOOLEAN DeferredOnly)
{
    PWNF_SUBSCRIPTION_COMPLETION_CALLBACK Completion;
    PRTLP_WNF_SUBSCRIPTION Subscription;
    BOOLEAN RetryScheduled = FALSE;
    PRTLP_WNF_GROUP Group;
    PVOID CompletionContext;
    PLIST_ENTRY Entry;
    BOOLEAN Called;
    NTSTATUS Status;
    ULONG Events;

    RtlAcquireSRWLockExclusive(&Name->Lock);

    Entry = Name->Subscriptions.Flink;
    while (Entry != &Name->Subscriptions)
    {
        Subscription = CONTAINING_RECORD(Entry, RTLP_WNF_SUBSCRIPTION, Link);
        InterlockedIncrement(&Subscription->References);

        Events = Subscription->EventMask & Descriptor->EventMask;
        if (!RtlpWnfWantsDelivery(Subscription,
                                  Descriptor,
                                  Events,
                                  RtlpWnfCurrentTime() + RTLP_WNF_RETRY_SLACK) ||
            (DeferredOnly && !Subscription->Deferred))
        {
            goto Next;
        }

        Subscription->CallbackThreadId = RtlpWnfCurrentThreadId();
        RtlReleaseSRWLockExclusive(&Name->Lock);

        Group = Subscription->Group;
        if (Group)
        {
            if (DeferredOnly)
            {
                RtlAcquireSRWLockExclusive(&Group->Lock);
            }
            else if (!RtlTryAcquireSRWLockExclusive(&Group->Lock))
            {
                /* The group is in a callback elsewhere, come back in the second pass */
                RtlAcquireSRWLockExclusive(&Name->Lock);
                Subscription->Deferred = TRUE;
                Subscription->CallbackThreadId = 0;
                goto Next;
            }
        }

        Called = FALSE;
        Status = STATUS_SUCCESS;
        if (!Subscription->Unsubscribed)
        {
            Called = TRUE;
            Status = RtlpWnfInvokeCallback(Subscription, Descriptor, Events);
        }

        if (Group)
            RtlReleaseSRWLockExclusive(&Group->Lock);

        RtlAcquireSRWLockExclusive(&Name->Lock);

        if (Called)
        {
            if (Status == STATUS_RETRY || Status == STATUS_NO_MEMORY)
            {
                if (Subscription->Kind & RTLP_WNF_DATA_SUBSCRIPTION)
                {
                    RetryScheduled = TRUE;
                    RtlpWnfScheduleRetry(Subscription, Status, Descriptor->ChangeStamp);
                }
            }
            else
            {
                if (RtlpWnfIsNewerStamp(Descriptor->ChangeStamp, Subscription->ChangeStamp))
                    Subscription->ChangeStamp = Descriptor->ChangeStamp;

                if (Subscription->RetryCount)
                {
                    Subscription->RetryTime = 0;
                    Subscription->RetryPending = FALSE;
                    Subscription->RetryCount = 0;
                    Subscription->RetryDelay = 0;
                    Subscription->RetryChangeStamp = 0;
                }
            }
        }

        Subscription->Deferred = FALSE;
        Subscription->CallbackThreadId = 0;

Next:
        Entry = Entry->Flink;
        RtlpWnfReleaseSubscription(Subscription, &Completion, &CompletionContext);
        if (Completion)
            Completion(CompletionContext);
    }

    RtlReleaseSRWLockExclusive(&Name->Lock);
    return RetryScheduled;
}

/**
 * @brief
 * Hands a delivery to the subscriptions of its name and completes it.
 *
 * @param[in] IsRetry
 * TRUE when the retry timer hands back a delivery a callback asked for again.
 *
 * @param[out] FreeDescriptor
 * FALSE when the descriptor was kept for later.
 *
 * @param[out] RetryScheduled
 * TRUE when the retry timer must be armed.
 *
 * @remarks
 * A delivery that arrives while the name is busy is kept and run right
 * after, only the newest one is kept.
 */
static
VOID
RtlpWnfDispatch(
    _In_ PWNF_DELIVERY_DESCRIPTOR Descriptor,
    _In_ BOOLEAN IsRetry,
    _Out_ PBOOLEAN FreeDescriptor,
    _Out_ PBOOLEAN RetryScheduled)
{
    PWNF_DELIVERY_DESCRIPTOR Current = Descriptor, Owned = NULL;
    PRTLP_WNF_SUBSCRIPTION Subscription;
    PRTLP_WNF_NAME Name;
    PLIST_ENTRY Entry;

    *FreeDescriptor = TRUE;
    *RetryScheduled = FALSE;

    RtlAcquireSRWLockShared(&RtlpWnfLock);

    Name = RtlpWnfFindName(&Descriptor->StateName);
    if (!Name || Name->KernelId != Descriptor->SubscriptionId)
    {
        RtlReleaseSRWLockShared(&RtlpWnfLock);
        return;
    }

    RtlAcquireSRWLockExclusive(&Name->Lock);

    if (Name->State == RtlpWnfNameDispatching)
    {
        if (!IsRetry)
        {
            if (Name->Pending)
                RtlFreeHeap(RtlGetProcessHeap(), 0, Name->Pending);
            Name->Pending = Descriptor;
            *FreeDescriptor = FALSE;
        }

        RtlReleaseSRWLockExclusive(&Name->Lock);
        RtlReleaseSRWLockShared(&RtlpWnfLock);
        return;
    }

    if (Name->State == RtlpWnfNameRetryPending)
    {
        if (IsRetry)
        {
            RtlReleaseSRWLockExclusive(&Name->Lock);
            RtlReleaseSRWLockShared(&RtlpWnfLock);
            return;
        }

        /* Newer data replaces the one waiting for a retry */
        RtlFreeHeap(RtlGetProcessHeap(), 0, Name->Pending);
        Name->Pending = NULL;
    }

    Name->State = RtlpWnfNameDispatching;
    InterlockedIncrement(&Name->References);

    RtlReleaseSRWLockExclusive(&Name->Lock);
    RtlReleaseSRWLockShared(&RtlpWnfLock);

    for (;;)
    {
        if (RtlpWnfRunSubscriptions(Current, Name, FALSE))
            *RetryScheduled = TRUE;
        if (RtlpWnfRunSubscriptions(Current, Name, TRUE))
            *RetryScheduled = TRUE;

        RtlAcquireSRWLockExclusive(&Name->Lock);

        for (Entry = Name->Subscriptions.Flink; Entry != &Name->Subscriptions; Entry = Entry->Flink)
        {
            Subscription = CONTAINING_RECORD(Entry, RTLP_WNF_SUBSCRIPTION, Link);
            Subscription->SkipMeta = FALSE;
        }

        if (!Name->Pending)
            break;

        Current = Name->Pending;
        Name->Pending = NULL;
        RtlReleaseSRWLockExclusive(&Name->Lock);

        if (Owned)
            RtlFreeHeap(RtlGetProcessHeap(), 0, Owned);
        Owned = Current;
        *RetryScheduled = FALSE;
    }

    if (*RetryScheduled)
    {
        /* Keep the delivery for the retry timer */
        Name->Pending = Current;
        Name->State = RtlpWnfNameRetryPending;
        if (Current == Owned)
            Owned = NULL;
        else
            *FreeDescriptor = FALSE;

        RtlpWnfUpdateNameRetryTime(Name);
    }
    else
    {
        Name->State = RtlpWnfNameIdle;
        if (RtlpWnfIsNewerStamp(Current->ChangeStamp, Name->ChangeStamp))
            Name->ChangeStamp = Current->ChangeStamp;
    }

    NtGetCompleteWnfStateSubscription(&Current->StateName,
                                      &Current->SubscriptionId,
                                      Current->EventMask,
                                      *RetryScheduled ? STATUS_RETRY : STATUS_SUCCESS,
                                      NULL,
                                      0);

    RtlReleaseSRWLockExclusive(&Name->Lock);
    RtlpWnfDereferenceName(Name);

    if (Owned)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Owned);
}

/**
 * @brief
 * Runs when the kernel signals the notification event of the process.
 * Fetches deliveries until the kernel has none left.
 */
static
VOID
NTAPI
RtlpWnfNotificationCallback(
    _Inout_ PTP_CALLBACK_INSTANCE Instance,
    _Inout_opt_ PVOID Context,
    _Inout_ PTP_WAIT Wait,
    _In_ TP_WAIT_RESULT WaitResult)
{
    PWNF_DELIVERY_DESCRIPTOR Descriptor = NULL;
    BOOLEAN FreeDescriptor, RetryScheduled;
    LARGE_INTEGER Timeout;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Instance);
    UNREFERENCED_PARAMETER(WaitResult);

    if (!RtlpWnfRetryTimer)
        return;

    TpSetWaitEx(Wait, Context, NULL, NULL);

    for (;;)
    {
        if (!Descriptor)
        {
            Descriptor = RtlAllocateHeap(RtlGetProcessHeap(), 0, RTLP_WNF_DESCRIPTOR_SIZE);
            if (!Descriptor)
                break;
        }

        Status = NtGetCompleteWnfStateSubscription(NULL, NULL, 0, 0, Descriptor, RTLP_WNF_DESCRIPTOR_SIZE);
        if (!NT_SUCCESS(Status))
        {
            RtlFreeHeap(RtlGetProcessHeap(), 0, Descriptor);
            if (Status == STATUS_NO_MORE_ENTRIES)
                return;
            break;
        }

        RtlpWnfDispatch(Descriptor, FALSE, &FreeDescriptor, &RetryScheduled);
        if (RetryScheduled)
            RtlpWnfArmRetryTimer();
        if (!FreeDescriptor)
            Descriptor = NULL;
    }

    Timeout.QuadPart = RTLP_WNF_FETCH_DELAY;
    TpSetWaitEx(Wait, Context, &Timeout, NULL);
}

/**
 * @brief
 * Hands the kept deliveries whose retry time has come back to their names.
 */
static
VOID
NTAPI
RtlpWnfRetryTimerCallback(
    _Inout_ PTP_CALLBACK_INSTANCE Instance,
    _Inout_opt_ PVOID Context,
    _Inout_ PTP_TIMER Timer)
{
    PWNF_DELIVERY_DESCRIPTOR Descriptor;
    BOOLEAN FreeDescriptor, RetryScheduled;
    PRTLP_WNF_NAME Name;
    ULONGLONG Now;

    UNREFERENCED_PARAMETER(Instance);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Timer);

    InterlockedExchange(&RtlpWnfRetryTimerArmed, FALSE);

    for (;;)
    {
        Descriptor = NULL;
        Now = RtlpWnfCurrentTime() + RTLP_WNF_RETRY_SLACK;

        RtlAcquireSRWLockShared(&RtlpWnfLock);
        for (Name = RtlpWnfNextName(NULL); Name; Name = RtlpWnfNextName(Name))
        {
            RtlAcquireSRWLockExclusive(&Name->Lock);
            if (Name->State == RtlpWnfNameRetryPending && Now >= Name->RetryTime)
            {
                Descriptor = Name->Pending;
                Name->Pending = NULL;
                Name->State = RtlpWnfNameIdle;
                RtlReleaseSRWLockExclusive(&Name->Lock);
                break;
            }
            RtlReleaseSRWLockExclusive(&Name->Lock);
        }
        RtlReleaseSRWLockShared(&RtlpWnfLock);

        if (!Descriptor)
            break;

        RtlpWnfDispatch(Descriptor, TRUE, &FreeDescriptor, &RetryScheduled);
        if (FreeDescriptor)
            RtlFreeHeap(RtlGetProcessHeap(), 0, Descriptor);
    }

    RtlpWnfArmRetryTimer();
}

/**
 * @brief
 * Creates the retry timer and hands the kernel the event it signals when
 * deliveries are waiting.
 */
static
ULONG
NTAPI
RtlpWnfInitialize(
    _Inout_ PRTL_RUN_ONCE RunOnce,
    _Inout_opt_ PVOID Parameter,
    _Inout_opt_ PVOID *Context)
{
    PTP_TIMER Timer = NULL;
    PTP_WAIT Wait = NULL;
    HANDLE Event = NULL;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(RunOnce);
    UNREFERENCED_PARAMETER(Parameter);
    UNREFERENCED_PARAMETER(Context);

    Status = TpAllocTimer(&Timer, RtlpWnfRetryTimerCallback, NULL, NULL);
    if (!NT_SUCCESS(Status))
        return FALSE;

    Status = NtCreateEvent(&Event, EVENT_ALL_ACCESS, NULL, SynchronizationEvent, FALSE);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Status = TpAllocWait(&Wait, RtlpWnfNotificationCallback, Event, NULL);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Status = NtSetWnfProcessNotificationEvent(Event);
    if (!NT_SUCCESS(Status))
        goto Fail;

    RtlpWnfRetryTimer = Timer;
    TpSetWaitEx(Wait, Event, NULL, NULL);
    return TRUE;

Fail:
    if (Wait)
        TpReleaseWait(Wait);
    if (Event)
        NtClose(Event);
    TpReleaseTimer(Timer);
    return FALSE;
}

/**
 * @brief
 * Common part of the data and meta subscriptions.
 */
static
NTSTATUS
RtlpWnfSubscribe(
    _Outptr_ PVOID *Subscription,
    _In_ WNF_STATE_NAME StateName,
    _In_ WNF_CHANGE_STAMP ChangeStamp,
    _In_ PWNF_USER_CALLBACK Callback,
    _In_opt_ PVOID CallbackContext,
    _In_opt_ PCWNF_TYPE_ID TypeId,
    _In_opt_ ULONG SerializationGroup,
    _In_ ULONG Kind,
    _In_ ULONG EventMask)
{
    PRTLP_WNF_SUBSCRIPTION NewSubscription;
    PRTLP_WNF_GROUP Group = NULL;
    PRTLP_WNF_NAME Name;
    NTSTATUS Status;

    if (LdrpShutdownInProgress)
        return STATUS_PROCESS_IS_TERMINATING;

    Status = RtlRunOnceExecuteOnce(&RtlpWnfInitOnce, RtlpWnfInitialize, NULL, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    if (SerializationGroup)
    {
        Group = RtlpWnfReferenceGroup(SerializationGroup);
        if (!Group)
            return STATUS_NO_MEMORY;
    }

    NewSubscription = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*NewSubscription));
    if (!NewSubscription)
    {
        Status = STATUS_NO_MEMORY;
        goto Fail;
    }

    NewSubscription->References = 1;
    NewSubscription->DataCallback = Callback;
    NewSubscription->CallbackContext = CallbackContext;
    NewSubscription->SubProcessTag = NtCurrentTeb()->SubProcessTag;
    NewSubscription->ChangeStamp = ChangeStamp;
    NewSubscription->Kind = Kind;
    NewSubscription->EventMask = EventMask;
    NewSubscription->Group = Group;

    Status = RtlpWnfReferenceName(&StateName, TypeId, &Name);
    if (!NT_SUCCESS(Status))
        goto Fail;

    /* From here on the subscription owns the group and the name reference */
    *Subscription = NewSubscription;
    Status = RtlpWnfLinkSubscription(Name, NewSubscription);
    if (!NT_SUCCESS(Status))
    {
        *Subscription = NULL;
        RtlUnsubscribeWnfNotificationWaitForCompletion(NewSubscription);
    }

    return Status;

Fail:
    if (NewSubscription)
        RtlFreeHeap(RtlGetProcessHeap(), 0, NewSubscription);
    if (Group)
        RtlpWnfDereferenceGroup(Group);
    return Status;
}

/* The first meta event wakes RtlWaitForWnfMetaNotification */
static
NTSTATUS
NTAPI
RtlpWnfMetaWaitCallback(
    _In_ WNF_STATE_NAME StateName,
    _In_opt_ PVOID CallbackContext,
    _In_ ULONG Events)
{
    PRTLP_WNF_META_WAIT MetaWait = CallbackContext;

    UNREFERENCED_PARAMETER(StateName);

    if (!InterlockedExchange(&MetaWait->Signaled, TRUE))
    {
        MetaWait->Events = Events;
        NtSetEvent(MetaWait->Event, NULL);
    }

    return STATUS_SUCCESS;
}

/* PUBLIC FUNCTIONS ***********************************************************/

/**
 * @brief
 * Calls back whenever data newer than the given change stamp is published
 * under a state name, and once when the name is deleted.
 *
 * @param[in] ChangeStamp
 * The change stamp the caller has seen. With 0 the current data, if any, is
 * delivered right after subscribing.
 *
 * @param[in] TypeId
 * Typed state names are not supported, it must be NULL.
 *
 * @param[in] SerializationGroup
 * Callbacks of subscriptions in the same group never run at the same time.
 * 0 for none.
 *
 * @remarks
 * A callback returning STATUS_RETRY or STATUS_NO_MEMORY is called again
 * with the same data later.
 */
NTSTATUS
NTAPI
RtlSubscribeWnfStateChangeNotification(
    _Outptr_ PVOID *Subscription,
    _In_ WNF_STATE_NAME StateName,
    _In_ WNF_CHANGE_STAMP ChangeStamp,
    _In_ PWNF_USER_CALLBACK Callback,
    _In_opt_ PVOID CallbackContext,
    _In_opt_ PCWNF_TYPE_ID TypeId,
    _In_opt_ ULONG SerializationGroup)
{
    return RtlpWnfSubscribe(Subscription,
                            StateName,
                            ChangeStamp,
                            Callback,
                            CallbackContext,
                            TypeId,
                            SerializationGroup,
                            RTLP_WNF_DATA_SUBSCRIPTION,
                            RTLP_WNF_DATA_EVENTS);
}

/**
 * @brief
 * Calls back when a state name gains its first subscriber, loses its last
 * one or becomes quiescent.
 *
 * @param[in] Events
 * WNF_EVENT_SUBSCRIBERS_PRESENT, WNF_EVENT_NO_SUBSCRIBERS and
 * WNF_EVENT_QUIESCENT in any combination.
 */
NTSTATUS
NTAPI
RtlRegisterForWnfMetaNotification(
    _Outptr_ PVOID *Subscription,
    _In_ WNF_STATE_NAME StateName,
    _In_ ULONG Events,
    _In_ PWNF_META_NOTIFICATION_CALLBACK Callback,
    _In_opt_ PVOID CallbackContext)
{
    *Subscription = NULL;

    if (!Events || (Events & RTLP_WNF_DATA_EVENTS))
        return STATUS_INVALID_PARAMETER;

    return RtlpWnfSubscribe(Subscription,
                            StateName,
                            MAXULONG,
                            (PWNF_USER_CALLBACK)Callback,
                            CallbackContext,
                            NULL,
                            0,
                            RTLP_WNF_META_SUBSCRIPTION,
                            Events);
}

/**
 * @brief
 * Ends a subscription.
 *
 * @return
 * STATUS_UNSUCCESSFUL when the subscription was already ended.
 *
 * @remarks
 * Waits for a running callback of the subscription to return, unless it is
 * called from that callback or a completion callback was set.
 */
NTSTATUS
NTAPI
RtlUnsubscribeWnfStateChangeNotification(
    _In_ PVOID Subscription)
{
    PRTLP_WNF_SUBSCRIPTION UserSubscription = Subscription;

    if (UserSubscription->Released ||
        UserSubscription->CompletionCallback ||
        UserSubscription->CallbackThreadId == RtlpWnfCurrentThreadId())
    {
        return RtlpWnfUnsubscribe(UserSubscription);
    }

    return RtlUnsubscribeWnfNotificationWaitForCompletion(Subscription);
}

/**
 * @brief
 * Ends a subscription and waits until it is gone.
 *
 * @remarks
 * Calling it from a callback of the same subscription is a fatal error. The
 * wait is skipped once the process shuts down.
 */
NTSTATUS
NTAPI
RtlUnsubscribeWnfNotificationWaitForCompletion(
    _In_ PVOID Subscription)
{
    PRTLP_WNF_SUBSCRIPTION UserSubscription = Subscription;
    volatile LONG Released = FALSE;
    LONG Pending = FALSE;

    if (UserSubscription->CallbackThreadId == RtlpWnfCurrentThreadId())
        RtlFailFast(FAST_FAIL_INVALID_ARG);

    UserSubscription->Released = &Released;
    RtlUnsubscribeWnfStateChangeNotification(Subscription);

    while (!LdrpShutdownInProgress && !Released)
        RtlWaitOnAddress(&Released, &Pending, sizeof(Released), NULL);

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Ends a subscription without waiting. The completion callback runs once the
 * subscription is gone.
 *
 * @return
 * STATUS_ALREADY_REGISTERED when a completion callback is set already.
 */
NTSTATUS
NTAPI
RtlUnsubscribeWnfNotificationWithCompletionCallback(
    _In_ PVOID Subscription,
    _In_ PWNF_SUBSCRIPTION_COMPLETION_CALLBACK Callback,
    _In_opt_ PVOID CallbackContext)
{
    PRTLP_WNF_SUBSCRIPTION UserSubscription = Subscription;

    if (UserSubscription->CompletionCallback)
        return STATUS_ALREADY_REGISTERED;

    UserSubscription->CompletionCallback = Callback;
    UserSubscription->CompletionContext = CallbackContext;
    return RtlUnsubscribeWnfStateChangeNotification(Subscription);
}

/**
 * @brief
 * Waits until a state name gains a subscriber, loses its last one or
 * becomes quiescent.
 *
 * @param[in] Milliseconds
 * How long to wait.
 *
 * @param[out] DeliveredEvents
 * The events that ended the wait.
 *
 * @return
 * STATUS_TIMEOUT when none of the events came in time.
 */
NTSTATUS
NTAPI
RtlWaitForWnfMetaNotification(
    _In_ WNF_STATE_NAME StateName,
    _In_ ULONG Events,
    _In_ ULONG Milliseconds,
    _Reserved_ PVOID Reserved,
    _Out_ PULONG DeliveredEvents)
{
    RTLP_WNF_META_WAIT MetaWait = { 0 };
    PVOID Subscription = NULL;
    LARGE_INTEGER Timeout;
    ULONG Present, Found;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Reserved);

    *DeliveredEvents = 0;
    if (Events & ~RTLP_WNF_META_EVENTS)
        return STATUS_INVALID_PARAMETER;

    /* Check, subscribe, then check again so no change slips in between */
    for (;;)
    {
        Found = 0;

        if (Events & WNF_EVENT_QUIESCENT)
        {
            Status = NtQueryWnfStateNameInformation(&StateName,
                                                    WnfInfoIsQuiescent,
                                                    NULL,
                                                    &Present,
                                                    sizeof(Present));
            if (!NT_SUCCESS(Status))
                goto Quit;
            if (Present)
                Found |= WNF_EVENT_QUIESCENT;
        }

        if (Events & (WNF_EVENT_SUBSCRIBERS_PRESENT | WNF_EVENT_NO_SUBSCRIBERS))
        {
            Status = NtQueryWnfStateNameInformation(&StateName,
                                                    WnfInfoSubscribersPresent,
                                                    NULL,
                                                    &Present,
                                                    sizeof(Present));
            if (!NT_SUCCESS(Status))
                goto Quit;
            if (Present)
                Found |= (Events & WNF_EVENT_SUBSCRIBERS_PRESENT);
            else
                Found |= (Events & WNF_EVENT_NO_SUBSCRIBERS);
        }

        if (Found)
        {
            *DeliveredEvents = Found;
            Status = STATUS_SUCCESS;
            goto Quit;
        }

        if (Subscription)
            break;

        Status = NtCreateEvent(&MetaWait.Event, EVENT_ALL_ACCESS, NULL, NotificationEvent, FALSE);
        if (!NT_SUCCESS(Status))
            goto Quit;

        Status = RtlRegisterForWnfMetaNotification(&Subscription,
                                                   StateName,
                                                   Events,
                                                   RtlpWnfMetaWaitCallback,
                                                   &MetaWait);
        if (!NT_SUCCESS(Status))
            goto Quit;
    }

    Timeout.QuadPart = -10000LL * Milliseconds;
    Status = NtWaitForSingleObject(MetaWait.Event, FALSE, &Timeout);
    if (Status == STATUS_SUCCESS)
        *DeliveredEvents = MetaWait.Events;

Quit:
    if (Subscription)
        RtlUnsubscribeWnfNotificationWaitForCompletion(Subscription);
    if (MetaWait.Event)
        NtClose(MetaWait.Event);
    return Status;
}

/**
 * @brief
 * Asks whether a state name has subscribers, is quiescent or exists.
 */
NTSTATUS
NTAPI
RtlQueryWnfMetaNotification(
    _In_ PCWNF_STATE_NAME StateName,
    _In_ WNF_STATE_NAME_INFORMATION NameInfoClass,
    _In_opt_ const VOID *ExplicitScope,
    _Out_writes_bytes_(InfoBufferSize) PVOID InfoBuffer,
    _In_ ULONG InfoBufferSize)
{
    return NtQueryWnfStateNameInformation(StateName, NameInfoClass, ExplicitScope, InfoBuffer, InfoBufferSize);
}

/**
 * @brief
 * Hands out a serialization group number nobody else got, never 0.
 */
ULONG
NTAPI
RtlAllocateWnfSerializationGroup(VOID)
{
    LONG GroupId;

    do
    {
        GroupId = InterlockedIncrement(&RtlpWnfLastGroupId);
    } while (!GroupId);

    return (ULONG)GroupId;
}

BOOLEAN
NTAPI
RtlEqualWnfChangeStamps(
    _In_ WNF_CHANGE_STAMP ChangeStamp1,
    _In_ WNF_CHANGE_STAMP ChangeStamp2)
{
    return (ChangeStamp1 == ChangeStamp2);
}

/**
 * @brief
 * Publishes new data under a state name.
 *
 * @param[in] ExplicitScope
 * The scope instance to publish to, NULL for the caller's own.
 */
NTSTATUS
NTAPI
RtlPublishWnfStateData(
    _In_ WNF_STATE_NAME StateName,
    _In_opt_ PCWNF_TYPE_ID TypeId,
    _In_reads_bytes_opt_(Length) const VOID *Buffer,
    _In_opt_ ULONG Length,
    _In_opt_ const VOID *ExplicitScope)
{
    return NtUpdateWnfStateData(&StateName, Buffer, Length, TypeId, ExplicitScope, 0, FALSE);
}

/**
 * @brief
 * Publishes new data only if the current data still has the given stamp.
 *
 * @return
 * STATUS_UNSUCCESSFUL when the data changed in the meantime.
 */
NTSTATUS
NTAPI
RtlTestAndPublishWnfStateData(
    _In_ WNF_STATE_NAME StateName,
    _In_opt_ PCWNF_TYPE_ID TypeId,
    _In_reads_bytes_opt_(Length) const VOID *Buffer,
    _In_opt_ ULONG Length,
    _In_opt_ const VOID *ExplicitScope,
    _In_ WNF_CHANGE_STAMP MatchingChangeStamp)
{
    return NtUpdateWnfStateData(&StateName, Buffer, Length, TypeId, ExplicitScope, MatchingChangeStamp, TRUE);
}

/**
 * @brief
 * Reads the current data of a state name in a given scope and hands it to
 * a callback on the calling thread.
 *
 * @return
 * The status of the query when it fails, otherwise what the callback returns.
 */
NTSTATUS
NTAPI
RtlQueryWnfStateDataWithExplicitScope(
    _Out_ PWNF_CHANGE_STAMP ChangeStamp,
    _In_ WNF_STATE_NAME StateName,
    _In_opt_ const VOID *ExplicitScope,
    _In_ PWNF_USER_CALLBACK Callback,
    _In_opt_ PVOID CallbackContext,
    _In_opt_ PWNF_TYPE_ID TypeId)
{
    UCHAR Data[WNF_MAXIMUM_DATA_SIZE];
    ULONG Size = sizeof(Data);
    WNF_CHANGE_STAMP Stamp = 0;
    NTSTATUS Status;

    Status = NtQueryWnfStateData(&StateName, TypeId, ExplicitScope, &Stamp, Data, &Size);
    if (!NT_SUCCESS(Status))
        return Status;

    *ChangeStamp = Stamp;
    return Callback(StateName, Stamp, TypeId, CallbackContext, Data, Size);
}

/**
 * @brief
 * Reads the current data of a state name and hands it to a callback on the
 * calling thread.
 */
NTSTATUS
NTAPI
RtlQueryWnfStateData(
    _Out_ PWNF_CHANGE_STAMP ChangeStamp,
    _In_ WNF_STATE_NAME StateName,
    _In_ PWNF_USER_CALLBACK Callback,
    _In_opt_ PVOID CallbackContext,
    _In_opt_ PWNF_TYPE_ID TypeId)
{
    return RtlQueryWnfStateDataWithExplicitScope(ChangeStamp, StateName, NULL, Callback, CallbackContext, TypeId);
}

/**
 * @brief
 * Unloads a DLL that a WNF callback kept loaded.
 */
NTSTATUS
NTAPI
RtlWnfDllUnloadCallback(
    _In_ PVOID DllBase)
{
    return LdrUnloadDll(DllBase);
}

/* EOF */
