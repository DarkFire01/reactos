/*
 * PROJECT:     ReactOS Network Power Dependency Broker
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Keeps the system out of low power while a network driver asks for it
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * There is one broker per system, every caller of NpdBrokerInitialize shares
 * it. An acquire holds the system active for a number of milliseconds, a new
 * acquire while held restarts the timeout. ReactOS has no power dependency
 * coordinator, so holding the system active needs nothing but the bookkeeping.
 */

#include <ntifs.h>

#define TAG_NPD                     'rBpP'

#define NPD_TIMEOUT_DEFAULT         ((ULONG)-1)
#define NPD_TIMEOUT_SHORT           ((ULONG)-2)
#define NPD_TIMEOUT_LONG            ((ULONG)-3)
#define NPD_TIMEOUT_MINIMUM_MS      500
#define NPD_TIMEOUT_DEFAULT_MS      3000
#define NPD_TIMEOUT_MAXIMUM_MS      30000

/* Returned when an acquire only extended an activation already held */
#define NPD_STATUS_ALREADY_HELD     ((NTSTATUS)0x00000080L)

typedef struct _NPD_BROKER
{
    ULONG References;
    BOOLEAN Held;
    BOOLEAN CancelWaiting;
    KTIMER Timer;
    KDPC Dpc;
    WORK_QUEUE_ITEM WorkItem;
    KEVENT TimerDone;
} NPD_BROKER, *PNPD_BROKER;

static PERESOURCE NpdApiLock;
static PERESOURCE NpdBrokerLock;
static PNPD_BROKER NpdBroker;

static
VOID
NpdpLock(
    _In_ PERESOURCE Resource)
{
    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(Resource, TRUE);
}

static
VOID
NpdpUnlock(
    _In_ PERESOURCE Resource)
{
    ExReleaseResourceLite(Resource);
    KeLeaveCriticalRegion();
}

/**
 * @brief Stops the timeout timer. When it already fired, waits for its work item.
 * @remarks Called with the broker lock held, the lock is dropped during the wait.
 */
static
VOID
NpdpCancelTimeout(
    _In_ PNPD_BROKER Broker)
{
    if (KeCancelTimer(&Broker->Timer))
        return;

    Broker->CancelWaiting = TRUE;
    NpdpUnlock(NpdBrokerLock);
    KeWaitForSingleObject(&Broker->TimerDone, Executive, KernelMode, FALSE, NULL);
    NpdpLock(NpdBrokerLock);
    Broker->CancelWaiting = FALSE;
}

static
VOID
NTAPI
NpdpTimeoutWorker(
    _In_ PVOID Context)
{
    PNPD_BROKER Broker = Context;

    NpdpLock(NpdBrokerLock);

    /* Somebody is replacing or ending the activation, let it go on */
    if (Broker->CancelWaiting)
        KeSetEvent(&Broker->TimerDone, IO_NO_INCREMENT, FALSE);
    else
        Broker->Held = FALSE;

    NpdpUnlock(NpdBrokerLock);
}

static
VOID
NTAPI
NpdpTimeoutDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID SystemArgument1,
    _In_opt_ PVOID SystemArgument2)
{
    PNPD_BROKER Broker = Context;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    if (Broker)
        ExQueueWorkItem(&Broker->WorkItem, CriticalWorkQueue);
}

static
NTSTATUS
NpdpLookup(
    _In_opt_ HANDLE Handle,
    _Out_ PNPD_BROKER *Broker)
{
    PNPD_BROKER Current = InterlockedCompareExchangePointer((PVOID *)&NpdBroker, NULL, NULL);

    if (!Current || (HANDLE)Current != Handle)
        return STATUS_INVALID_HANDLE;

    *Broker = Current;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NpdpReference(
    _Out_ PHANDLE Handle)
{
    PNPD_BROKER Broker;
    NTSTATUS Status = STATUS_SUCCESS;

    NpdpLock(NpdBrokerLock);

    Broker = NpdBroker;
    if (!Broker)
    {
        Broker = ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Broker), TAG_NPD);
        if (!Broker)
        {
            Status = STATUS_NO_MEMORY;
            goto Quit;
        }

        KeInitializeTimerEx(&Broker->Timer, SynchronizationTimer);
        KeInitializeDpc(&Broker->Dpc, NpdpTimeoutDpc, Broker);
        KeInitializeEvent(&Broker->TimerDone, SynchronizationEvent, FALSE);
        ExInitializeWorkItem(&Broker->WorkItem, NpdpTimeoutWorker, Broker);
        NpdBroker = Broker;
    }

    Broker->References++;
    *Handle = (HANDLE)Broker;

Quit:
    NpdpUnlock(NpdBrokerLock);
    return Status;
}

static
VOID
NpdpDereference(
    _In_ PNPD_BROKER Broker)
{
    NpdpLock(NpdBrokerLock);

    if (NpdBroker && --NpdBroker->References == 0)
    {
        if (Broker->Held)
        {
            NpdpCancelTimeout(Broker);
            Broker->Held = FALSE;
        }

        ExFreePoolWithTag(Broker, TAG_NPD);
        NpdBroker = NULL;
    }

    NpdpUnlock(NpdBrokerLock);
}

static
NTSTATUS
NpdpAcquire(
    _In_ PNPD_BROKER Broker,
    _In_ ULONG TimeoutMs)
{
    LARGE_INTEGER DueTime;
    NTSTATUS Status = STATUS_SUCCESS;

    NpdpLock(NpdBrokerLock);

    if (!NpdBroker)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Quit;
    }

    if (Broker->Held)
    {
        NpdpCancelTimeout(Broker);
        Status = NPD_STATUS_ALREADY_HELD;
    }
    else
    {
        Broker->Held = TRUE;
    }

    DueTime.QuadPart = -10000LL * TimeoutMs;
    KeSetTimerEx(&Broker->Timer, DueTime, 0, &Broker->Dpc);

Quit:
    NpdpUnlock(NpdBrokerLock);
    return Status;
}

/**
 * @brief Opens the broker. Every caller shares the one broker of the system.
 *
 * @param[in] Flags
 * Must be zero.
 *
 * @return STATUS_NOT_IMPLEMENTED for nonzero flags, STATUS_INVALID_HANDLE without a handle.
 */
NTSTATUS
NTAPI
NpdBrokerInitialize(
    _In_ ULONG Flags,
    _Out_ PHANDLE Handle)
{
    NTSTATUS Status;

    NpdpLock(NpdApiLock);

    if (Flags)
        Status = STATUS_NOT_IMPLEMENTED;
    else if (!Handle)
        Status = STATUS_INVALID_HANDLE;
    else
        Status = NpdpReference(Handle);

    NpdpUnlock(NpdApiLock);
    return Status;
}

/**
 * @brief Closes a handle from NpdBrokerInitialize. The last close ends any activation.
 */
NTSTATUS
NTAPI
NpdBrokerUninitialize(
    _In_ HANDLE Handle)
{
    PNPD_BROKER Broker;
    NTSTATUS Status;

    NpdpLock(NpdApiLock);

    Status = NpdpLookup(Handle, &Broker);
    if (NT_SUCCESS(Status))
        NpdpDereference(Broker);

    NpdpUnlock(NpdApiLock);
    return Status;
}

/**
 * @brief Keeps the system active for a while.
 *
 * @param[in] TimeoutMs
 * 500 to 30000 milliseconds, or (ULONG)-1 for 3 seconds, (ULONG)-2 for 500
 * milliseconds and (ULONG)-3 for 30 seconds.
 *
 * @return
 * STATUS_SUCCESS when the activation started, 0x80 when one was held and its
 * timeout restarted.
 */
NTSTATUS
NTAPI
NpdBrokerAcquireWithTimeout(
    _In_ HANDLE Handle,
    _In_ ULONG TimeoutMs)
{
    PNPD_BROKER Broker;
    NTSTATUS Status;

    NpdpLock(NpdApiLock);

    if (TimeoutMs == NPD_TIMEOUT_LONG)
        TimeoutMs = NPD_TIMEOUT_MAXIMUM_MS;
    else if (TimeoutMs == NPD_TIMEOUT_SHORT)
        TimeoutMs = NPD_TIMEOUT_MINIMUM_MS;
    else if (TimeoutMs == NPD_TIMEOUT_DEFAULT)
        TimeoutMs = NPD_TIMEOUT_DEFAULT_MS;

    if (TimeoutMs < NPD_TIMEOUT_MINIMUM_MS || TimeoutMs > NPD_TIMEOUT_MAXIMUM_MS)
    {
        Status = STATUS_INVALID_PARAMETER;
    }
    else
    {
        Status = NpdpLookup(Handle, &Broker);
        if (NT_SUCCESS(Status))
            Status = NpdpAcquire(Broker, TimeoutMs);
    }

    NpdpUnlock(NpdApiLock);
    return Status;
}

static
PERESOURCE
NpdpCreateResource(VOID)
{
    PERESOURCE Resource;

    Resource = ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Resource), TAG_NPD);
    if (Resource && !NT_SUCCESS(ExInitializeResourceLite(Resource)))
    {
        ExFreePoolWithTag(Resource, TAG_NPD);
        Resource = NULL;
    }

    return Resource;
}

static
VOID
NpdpDeleteResource(
    _In_opt_ PERESOURCE Resource)
{
    if (!Resource)
        return;

    ExDeleteResourceLite(Resource);
    ExFreePoolWithTag(Resource, TAG_NPD);
}

NTSTATUS
NTAPI
DllInitialize(
    _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    if (NpdApiLock)
        return STATUS_SUCCESS;

    NpdApiLock = NpdpCreateResource();
    NpdBrokerLock = NpdpCreateResource();
    if (!NpdApiLock || !NpdBrokerLock)
    {
        NpdpDeleteResource(NpdApiLock);
        NpdpDeleteResource(NpdBrokerLock);
        NpdApiLock = NpdBrokerLock = NULL;
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
DllUnload(VOID)
{
    NpdpDeleteResource(NpdApiLock);
    NpdpDeleteResource(NpdBrokerLock);
    NpdApiLock = NpdBrokerLock = NULL;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(DriverObject);

    return DllInitialize(RegistryPath);
}
