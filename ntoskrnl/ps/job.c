/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Core functions for managing Job Objects, a kernel mechanism
 *              for managing multiple processes as a single unit.
 * COPYRIGHT:   Copyright 2004-2012 Alex Ionescu (alex@relsoft.net) (stubs)
 *              Copyright 2004-2005 Thomas Weidenmueller <w3seek@reactos.com>
 *              Copyright 2015-2016 Samuel Serapión Vega <encoded@reactos.org>
 *              Copyright 2017 Mark Jansen <mark.jansen@reactos.org>
 *              Copyright 2018 Pierre Schweitzer <pierre@reactos.org>
 *              Copyright 2022 Timo Kreuzer <timo.kreuzer@reactos.org>
 *              Copyright 2024-2026 Gleb Surikov <glebs.surikovs@gmail.com>
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* GLOBALS *******************************************************************/

POBJECT_TYPE PsJobType = NULL;

LIST_ENTRY PsJobListHead;
static FAST_MUTEX PsJobListLock;
static ERESOURCE PspJobHierarchyLock;
static EX_PUSH_LOCK PspJobCommitLock;
static WORK_QUEUE_ITEM PspJobWork;
static LONG PspJobWorkPending;
static LONG PspNextJobId;
static KTIMER PspRateTimer;
static KDPC PspRateDpc;
static BOOLEAN PspRateTimerReady;

static
VOID
NTAPI
PspJobLimitWorker(
    _In_opt_ PVOID Context);

static
NTSTATUS
PspQueryJobBasicAccountingInfo(
    _In_ PEJOB Job,
    _Out_ PJOBOBJECT_BASIC_AND_IO_ACCOUNTING_INFORMATION BasicAndIo);

#define JOB_OBJECT_LIMIT_JOB_READ_BYTES  0x00010000
#define JOB_OBJECT_LIMIT_JOB_WRITE_BYTES 0x00020000
#define JOB_OBJECT_LIMIT_RATE_CONTROL    0x00040000
#define JOB_OBJECT_LIMIT_IO_RATE_CONTROL  0x00080000
#define JOB_OBJECT_LIMIT_NET_RATE_CONTROL 0x00100000
#define JOB_OBJECT_LIMIT_JOB_MEMORY_TOTAL 0x00200000
#define JOB_OBJECT_LIMIT_JOB_MEMORY_LOW  0x00008000
#define JOB_OBJECT_CPU_RATE_CONTROL_ENABLE       0x1
#define JOB_OBJECT_CPU_RATE_CONTROL_WEIGHT_BASED 0x2
#define JOB_OBJECT_CPU_RATE_CONTROL_HARD_CAP     0x4
#define JOB_OBJECT_CPU_RATE_CONTROL_MIN_MAX_RATE 0x10

typedef struct _PSP_JOB_MEMBER
{
    LIST_ENTRY JobEntry;
    LIST_ENTRY ProcessEntry;
    PEPROCESS Process;
    PEJOB Job;
} PSP_JOB_MEMBER, *PPSP_JOB_MEMBER;

static
BOOLEAN
PspJobContains(
    _In_ PEJOB Job,
    _In_opt_ PEJOB Leaf)
{
    for (; Leaf; Leaf = Leaf->ParentJob)
    {
        if (Leaf == Job)
            return TRUE;
    }
    return FALSE;
}

BOOLEAN PspUseJobSchedulingClasses;

CHAR PspJobSchedulingClasses[PSP_JOB_SCHEDULING_CLASSES] =
{
    1 * KE_DEFAULT_THREAD_QUANTUM,
    2 * KE_DEFAULT_THREAD_QUANTUM,
    3 * KE_DEFAULT_THREAD_QUANTUM,
    4 * KE_DEFAULT_THREAD_QUANTUM,
    5 * KE_DEFAULT_THREAD_QUANTUM,
    6 * KE_DEFAULT_THREAD_QUANTUM,
    7 * KE_DEFAULT_THREAD_QUANTUM,
    8 * KE_DEFAULT_THREAD_QUANTUM,
    9 * KE_DEFAULT_THREAD_QUANTUM,
    10 * KE_DEFAULT_THREAD_QUANTUM
};

GENERIC_MAPPING PspJobMapping =
{
    STANDARD_RIGHTS_READ | JOB_OBJECT_QUERY,

    STANDARD_RIGHTS_WRITE | JOB_OBJECT_ASSIGN_PROCESS |
    JOB_OBJECT_SET_ATTRIBUTES | JOB_OBJECT_TERMINATE,

    STANDARD_RIGHTS_EXECUTE | SYNCHRONIZE,

    JOB_OBJECT_ALL_ACCESS
};

ULONG PspJobInfoLengths[] =
{
    0x0,
    sizeof(JOBOBJECT_BASIC_ACCOUNTING_INFORMATION),
    sizeof(JOBOBJECT_BASIC_LIMIT_INFORMATION),
    sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST),
    sizeof(JOBOBJECT_BASIC_UI_RESTRICTIONS),
    sizeof(JOBOBJECT_SECURITY_LIMIT_INFORMATION),
    sizeof(JOBOBJECT_END_OF_JOB_TIME_INFORMATION),
    sizeof(JOBOBJECT_ASSOCIATE_COMPLETION_PORT),
    sizeof(JOBOBJECT_BASIC_AND_IO_ACCOUNTING_INFORMATION),
    sizeof(JOBOBJECT_EXTENDED_LIMIT_INFORMATION),
    sizeof(ULONG),
    sizeof(USHORT),
    48,
    80,
    sizeof(GROUP_AFFINITY),
    sizeof(JOBOBJECT_CPU_RATE_CONTROL_INFORMATION),
    sizeof(ULONG),
    sizeof(ULONGLONG), /* Completion counter */
    4 * sizeof(ULONG),
    432, /* Extended accounting */
    40, /* Wake information */
    sizeof(BOOLEAN),
    sizeof(BOOLEAN),
    sizeof(BOOLEAN),
    sizeof(ULONGLONG),
    0, /* Clear event */
    sizeof(ULONGLONG),
    0, /* Clear peak commit */
    2 * sizeof(ULONGLONG),
    sizeof(ULONGLONG),
    sizeof(GUID),
    144, /* I/O rate control */
    16, /* Network rate control */
    sizeof(JOBOBJECT_NOTIFICATION_LIMIT_INFORMATION_2),
    sizeof(JOBOBJECT_LIMIT_VIOLATION_INFORMATION_2),
    0, /* Create silo */
    16,
    sizeof(UNICODE_STRING),
    40,
    624,
    2 * sizeof(HANDLE),
    sizeof(ULONG),
    72, /* I/O attribution */
    sizeof(BOOLEAN),
    sizeof(GUID),
    sizeof(UNICODE_STRING),
    sizeof(ULONGLONG),
    sizeof(BOOLEAN),
    2 * sizeof(ULONG),
    2 * sizeof(ULONG),
    52, /* Server silo diagnostics */
    2 * sizeof(ULONGLONG)
};

C_ASSERT(RTL_NUMBER_OF(PspJobInfoLengths) == MaxJobObjectInfoClass);

static
ULONG
PspJobInformationAlignment(
    _In_ JOBOBJECTINFOCLASS Class)
{
    if (PspJobInfoLengths[Class] == sizeof(BOOLEAN) && Class != JobObjectMemoryPartitionInformation)
        return sizeof(BOOLEAN);
    if (Class == JobObjectGroupInformation)
        return sizeof(USHORT);
    if (Class == JobObjectAssociateCompletionPortInformation ||
        Class == JobObjectSiloRootDirectory || Class == JobObjectSiloSystemRoot)
        return sizeof(HANDLE);
    return sizeof(ULONG);
}

static
BOOLEAN
PspValidJobInfoSize(
    _In_ JOBOBJECTINFOCLASS Class,
    _In_ ULONG Length,
    _In_ BOOLEAN Set)
{
    if (Set)
    {
        if (Class == JobObjectMemoryPartitionInformation)
            return Length == sizeof(HANDLE);
        if (Class == JobObjectWakeInformation || Class == JobObjectContainerId)
            return Length == 0;
        if (Class == JobObjectIoRateControlInformation)
            return Length == 48 || Length == 96 || Length == 144;
    }

    if (Length == PspJobInfoLengths[Class])
        return TRUE;
    switch (Class)
    {
        case JobObjectExtendedLimitInformation:
            return Length == sizeof(JOBOBJECT_EXTENDED_LIMIT_INFORMATION) + sizeof(SIZE_T);
        case JobObjectNotificationLimitInformation:
            return Length == 56;
        case JobObjectLimitViolationInformation:
            return !Set && Length == 88;
        case JobObjectExtendedAccountingInformation:
            return !Set && (Length == 448 || Length == 464);
        case JobObjectWakeInformation:
            return Length == 64;
        case JobObjectMemoryUsageInformation:
            return !Set && Length == 40;
        case JobObjectContainerId:
            return Length == 2 * sizeof(GUID) + sizeof(ULONG);
        case JobObjectServerSiloBasicInformation:
            return !Set && Length == 32;
        case JobObjectSiloRootDirectory:
        case JobObjectIoRateControlInformation:
            return !Set && Length > PspJobInfoLengths[Class];
        case JobObjectSecurityLimitInformation:
        case JobObjectBasicProcessIdList:
            return !Set && Length >= PspJobInfoLengths[Class];
        case JobObjectGroupInformation:
            return Length >= sizeof(USHORT);
        case JobObjectGroupInformationEx:
            return !Set || !(Length % sizeof(GROUP_AFFINITY));
        default:
            return FALSE;
    }
}

/* DATA TYPE DEFINITIONS *****************************************************/

/*!
 * Context structure used to pass the job object and exit status to
 * the process termination callback.
 *
 * @param[in] Job
 *     A pointer to the job object.
 *
 * @param[in] ExitStatus
 *     The exit status to be used for all terminated processes.
 */
typedef struct PSP_TERMINATE_PROCESS_CONTEXT
{
    PEJOB Job;
    NTSTATUS ExitStatus;
} PSP_TERMINATE_PROCESS_CONTEXT, *PPSP_TERMINATE_PROCESS_CONTEXT;

/*!
 * Context structure used to collect process IDs for a job object.
 *
 * @param[in, out] ProcessIdList
 *     A pointer to the output process identifier list.
 *
 * @param[in, out] NextProcessId
 *     A pointer to the next output array entry.
 *
 * @param[in, out] RemainingLength
 *     The number of bytes remaining in the output array.
 */
typedef struct PSP_QUERY_JOB_PROCESS_ID_CONTEXT
{
    PJOBOBJECT_BASIC_PROCESS_ID_LIST ProcessIdList;
    PULONG_PTR NextProcessId;
    SIZE_T RemainingLength;
} PSP_QUERY_JOB_PROCESS_ID_CONTEXT, *PPSP_QUERY_JOB_PROCESS_ID_CONTEXT;

/* FUNCTIONS *****************************************************************/

static
VOID
NTAPI
PspJobRateTick(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID Argument1,
    _In_opt_ PVOID Argument2)
{
    PspCheckJobLimits();
}

CODE_SEG("INIT")
VOID
NTAPI
PspInitializeJobStructures(VOID)
{
    InitializeListHead(&PsJobListHead);
    ExInitializeFastMutex(&PsJobListLock);
    ExInitializeResourceLite(&PspJobHierarchyLock);
    ExInitializeWorkItem(&PspJobWork, PspJobLimitWorker, NULL);
    KeInitializeTimer(&PspRateTimer);
    KeInitializeDpc(&PspRateDpc, PspJobRateTick, NULL);
    PspRateTimerReady = TRUE;
}

/*!
 * Returns the next process directly assigned to a job while the job lock is
 * held.
 *
 * @param[in] Job
 *     A pointer to the job object being enumerated.
 *
 * @param[in, optional] PreviousProcess
 *     A pointer to the process after which enumeration should
 *     continue, or NULL to return the first process.
 *
 * @return
 *     A pointer to the next assigned process, or NULL if enumeration has completed.
 *
 * @remarks
 *     The caller must hold the job lock shared or exclusive.
 *
 *     Neither PreviousProcess nor the returned process is referenced by this
 *     function. The caller must ensure that PreviousProcess remains linked to
 *     the job and that direct job membership isn't modified during the
 *     enumeration.
 */
static
PEPROCESS
PspGetNextProcessInJobLocked(
    _In_ PEJOB Job,
    _In_opt_ PEPROCESS PreviousProcess
)
{
    PLIST_ENTRY Entry;
    PEPROCESS Process;

    ASSERT(ExIsResourceAcquiredSharedLite(&Job->JobLock) != 0 ||
           ExIsResourceAcquiredExclusiveLite(&Job->JobLock) != 0);

    Entry = Job->ProcessListHead.Flink;
    if (PreviousProcess)
    {
        PLIST_ENTRY Link;

        /* Memberships are prepended and persist until process deletion. */
        for (Link = PreviousProcess->JobLinks.Flink;
             Link != &PreviousProcess->JobLinks;
             Link = Link->Flink)
        {
            PPSP_JOB_MEMBER Member = CONTAINING_RECORD(Link, PSP_JOB_MEMBER, ProcessEntry);
            if (Member->Job == Job)
            {
                Entry = Member->JobEntry.Flink;
                break;
            }
        }
        ASSERT(Link != &PreviousProcess->JobLinks);
    }

    /* Check if enumeration has completed */
    if (Entry == &Job->ProcessListHead)
    {
        return NULL;
    }

    ASSERT(Entry->Flink != NULL);
    ASSERT(Entry->Blink != NULL);
    ASSERT(Entry->Flink->Blink == Entry);
    ASSERT(Entry->Blink->Flink == Entry);

    Process = CONTAINING_RECORD(Entry, PSP_JOB_MEMBER, JobEntry)->Process;
    ASSERT(PspJobContains(Job, Process->Job));
    return Process;
}

/*!
 * Returns the next referenced process directly assigned to a job.
 *
 * @param[in] Job
 *     A pointer to the job object being enumerated.
 *
 * @param[in, optional] PreviousProcess
 *     A referenced process returned by the previous call, or NULL to start
 *     enumeration. When non-NULL, its reference is consumed by this function,
 *     regardless of whether another process is returned.
 *
 * @return
 *     A referenced pointer to the next process, or NULL if enumeration has
 *     completed.
 *
 * @remarks
 *     The returned reference must either be passed to the next call or
 *     released with ObDereferenceObject().
 *
 *     The job lock is not held when this function returns.
 *
 *     This relies on job membership remaining fixed until process object deletion.
 *     The reference to PreviousProcess therefore keeps its JobLinks valid until
 *     the next process has been selected.
 */
static
PEPROCESS
PspGetNextProcessInJob(
    _In_ PEJOB Job,
    _In_opt_ PEPROCESS PreviousProcess
)
{
    PEPROCESS Candidate;
    PEPROCESS NextProcess = NULL;

    ExEnterCriticalRegionAndAcquireResourceShared(&Job->JobLock);

    Candidate = PreviousProcess;

    while ((Candidate = PspGetNextProcessInJobLocked(Job, Candidate)) != NULL)
    {
        /*
         * Skip processes whose deletion has begun. JobLinks remains valid
         * while the job lock is held, allowing enumeration to continue.
         */
        if (ObReferenceObjectSafe(Candidate))
        {
            NextProcess = Candidate;
            break;
        }
    }

    ExReleaseResourceAndLeaveCriticalRegion(&Job->JobLock);

    /*
     * This must occur after releasing the job lock. The dereference can invoke
     * the process delete procedure, which removes JobLinks under the same lock.
     */
    if (PreviousProcess != NULL)
    {
        ObDereferenceObject(PreviousProcess);
    }

    return NextProcess;
}

/*!
 * Enumerates all processes currently associated with the specified job object
 * and invokes a callback for each process.
 *
 * @param[in] Job
 *     A pointer to the job object whose processes are to be enumerated.
 *
 * @param[in] Callback
 *     A pointer to the callback invoked for each referenced process.
 *
 * @param[in, optional] Context
 *     An optional context pointer passed to the callback.
 *
 * @return
 *     STATUS_SUCCESS if every callback succeeds. Otherwise, the first
 *     unsuccessful callback status is returned.
 *
 * @remarks
 *     Enumeration stops when a callback returns an unsuccessful status.
 *
 *     The callback is invoked _without_ the job lock held.
 */
NTSTATUS
NTAPI
PspEnumerateProcessesInJob(
    _In_ PEJOB Job,
    _In_ PJOB_ENUMERATOR_CALLBACK Callback,
    _In_opt_ PVOID Context
)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PEPROCESS Process;

    /* Iterate through all processes in the job */
    for (Process = PspGetNextProcessInJob(Job, NULL);
         Process != NULL;
         Process = PspGetNextProcessInJob(Job, Process))
    {
        Status = Callback(Process, Context);
        if (!NT_SUCCESS(Status))
        {
            /*
             * On successful iteration, PspGetNextProcessInJob consumes
             * this reference. On failure, it must be released explicitly.
             */
            ObDereferenceObject(Process);
            break;
        }
    }

    return Status;
}

/*!
 * Enumerates all assigned processes while the caller holds the job
 * lock and invokes a callback for each process.
 *
 * @param[in] Job
 *     A pointer to the job object whose processes are to be enumerated.
 *
 * @param[in] Callback
 *     A pointer to the callback invoked for each process.
 *
 * @param[in, optional] Context
 *     An optional context pointer passed to the callback.
 *
 * @return
 *     STATUS_SUCCESS if every callback succeeds. Otherwise, the first
 *     unsuccessful callback status is returned.
 *
 * @remarks
 *     Enumeration stops when a callback returns an unsuccessful status.
 *
 *     The caller must hold the job lock shared or exclusive.
 *
 *     The callback must not release or recursively acquire the job lock,
 *     modify job membership, dereference the process object, or retain
 *     the process pointer after returning.
 */
static
NTSTATUS
PspEnumerateProcessesInJobLocked(
    _In_ PEJOB Job,
    _In_ PJOB_ENUMERATOR_CALLBACK Callback,
    _In_opt_ PVOID Context
)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PEPROCESS Process;

    ASSERT(ExIsResourceAcquiredSharedLite(&Job->JobLock) != 0 ||
           ExIsResourceAcquiredExclusiveLite(&Job->JobLock) != 0);

    /* Iterate through all processes in the job */
    for (Process = PspGetNextProcessInJobLocked(Job, NULL);
         Process != NULL;
         Process = PspGetNextProcessInJobLocked(Job, Process))
    {
        Status = Callback(Process, Context);
        if (!NT_SUCCESS(Status))
            break;
    }

    return Status;
}

/*!
 * Queues a message to a job's completion port.
 *
 * @param[in] Job
 *     A pointer to the job receiving the notification.
 *
 * @param[in] Message
 *     The job notification message (JOB_OBJECT_MSG_*).
 *
 * @param[in, optional] CompletionValue
 *     The message specific completion value.
 *
 * @param[in] Quota
 *     Specifies whether the completion packet is charged as quota.
 *
 * @return
 *     STATUS_SUCCESS if the message was queued successfully.
 *     Otherwise, an appropriate NTSTATUS error code.
 *
 * @remarks
 *     The caller must hold the job lock shared or exclusive.
 *     The caller must ensure that the job has an associated completion port.
 */
NTSTATUS
NTAPI
PspSendJobMessageLocked(
    _In_ PEJOB Job,
    _In_ ULONG Message,
    _In_opt_ PVOID CompletionValue,
    _In_ BOOLEAN Quota
)
{
    ASSERT(Job->CompletionPort != NULL);

    ASSERT(ExIsResourceAcquiredSharedLite(&Job->JobLock) != 0 ||
           ExIsResourceAcquiredExclusiveLite(&Job->JobLock) != 0);

    if (!FlagOn(Job->CompletionFilter, 1UL << Message))
        return STATUS_SUCCESS;

    return IoSetIoCompletion(Job->CompletionPort,
                             Job->CompletionKey,
                             CompletionValue,
                             STATUS_SUCCESS,
                             Message,
                             Quota);
}

static
VOID
PspCheckJobCommitThreshold(
    _Inout_ PEJOB Job,
    _In_ BOOLEAN Increase)
{
    ULONGLONG Bytes = (ULONGLONG)Job->CurrentJobMemoryUsed << PAGE_SHIFT;
    ULONG Flag;

    if (Job->NotificationLimits.LimitFlags & JOB_OBJECT_LIMIT_JOB_MEMORY_TOTAL)
        Bytes += (ULONGLONG)Job->SharedPages << PAGE_SHIFT;
    if (Increase && Job->NotificationLimits.JobHighMemoryLimit &&
        Bytes > Job->NotificationLimits.JobHighMemoryLimit)
        Flag = JOB_OBJECT_LIMIT_JOB_MEMORY;
    else if (!Increase && Job->NotificationLimits.JobLowMemoryLimit &&
             Bytes < Job->NotificationLimits.JobLowMemoryLimit)
        Flag = JOB_OBJECT_LIMIT_JOB_MEMORY_LOW;
    else
        return;

    if (!InterlockedOr((PLONG)&Job->ViolationFlags, Flag) && Job->CompletionPort &&
        (Job->CompletionFilter & (1UL << JOB_OBJECT_MSG_NOTIFICATION_LIMIT)))
        IoSetIoCompletion(Job->CompletionPort, Job->CompletionKey, NULL,
                          STATUS_SUCCESS, JOB_OBJECT_MSG_NOTIFICATION_LIMIT, FALSE);
}

static
VOID
PspAddJobCommit(
    _In_ PEJOB Job,
    _In_ SIZE_T Pages,
    _In_ SIZE_T ProcessPages)
{
    Job->CurrentJobMemoryUsed += Pages;
    Job->PeakJobMemoryUsed = max(Job->PeakJobMemoryUsed, Job->CurrentJobMemoryUsed);
    Job->PeakProcessMemoryUsed = max(Job->PeakProcessMemoryUsed, ProcessPages);
    PspCheckJobCommitThreshold(Job, TRUE);
}

BOOLEAN
NTAPI
PspChargeJobSharedCommit(
    _In_opt_ PEJOB Job,
    _In_ SIZE_T Pages)
{
    PEJOB Current;

    if (!Job || !Pages)
        return TRUE;

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&PspJobCommitLock);
    for (Current = Job; Current; Current = Current->ParentJob)
    {
        if (Current->TotalMemoryLimit &&
            Current->CurrentJobMemoryUsed + Current->SharedPages + Pages > Current->TotalMemoryLimit)
            break;
    }
    if (!Current)
    {
        for (Current = Job; Current; Current = Current->ParentJob)
        {
            Current->SharedPages += Pages;
            PspCheckJobCommitThreshold(Current, TRUE);
        }
    }
    else if (Current->CompletionPort &&
             (Current->CompletionFilter & (1UL << JOB_OBJECT_MSG_JOB_MEMORY_LIMIT)))
    {
        IoSetIoCompletion(Current->CompletionPort, Current->CompletionKey,
                          PsGetCurrentProcessId(), STATUS_SUCCESS, JOB_OBJECT_MSG_JOB_MEMORY_LIMIT, FALSE);
    }
    ExReleasePushLockExclusive(&PspJobCommitLock);
    KeLeaveCriticalRegion();
    return Current == NULL;
}

VOID
NTAPI
PspReturnJobSharedCommit(
    _In_ PEJOB Job,
    _In_ SIZE_T Pages)
{
    PEJOB Current;

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&PspJobCommitLock);
    for (Current = Job; Current; Current = Current->ParentJob)
    {
        ASSERT(Current->SharedPages >= Pages);
        Current->SharedPages -= Pages;
        PspCheckJobCommitThreshold(Current, FALSE);
    }
    ExReleasePushLockExclusive(&PspJobCommitLock);
    KeLeaveCriticalRegion();
}

/* Mm holds the address creation lock. Do not acquire JobLock on this path. */
BOOLEAN
NTAPI
PspChargeProcessCommit(
    _In_ PEPROCESS Process,
    _In_ SIZE_T Pages)
{
    PEJOB Job;
    ULONG Message = 0;
    SIZE_T Total;

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&PspJobCommitLock);
    Total = Process->CommitCharge + Pages;
    for (Job = Process->Job; Job; Job = Job->ParentJob)
    {
        if (FlagOn(Job->LimitFlags, JOB_OBJECT_LIMIT_PROCESS_MEMORY) &&
            Total > Job->ProcessMemoryLimit)
        {
            Message = JOB_OBJECT_MSG_PROCESS_MEMORY_LIMIT;
            break;
        }
        if ((Job->JobMemoryLimit && Job->CurrentJobMemoryUsed + Pages > Job->JobMemoryLimit) ||
            (Job->TotalMemoryLimit && Job->CurrentJobMemoryUsed + Job->SharedPages + Pages > Job->TotalMemoryLimit))
        {
            Message = JOB_OBJECT_MSG_JOB_MEMORY_LIMIT;
            break;
        }
    }

    if (Message)
    {
        if (Job->CompletionPort && Process->UniqueProcessId &&
            FlagOn(Job->CompletionFilter, 1UL << Message) &&
            !(InterlockedOr((PLONG)&Process->JobStatus, PSP_JOB_MEMORY_REPORTED) & PSP_JOB_MEMORY_REPORTED))
        {
            IoSetIoCompletion(Job->CompletionPort, Job->CompletionKey,
                              Process->UniqueProcessId, STATUS_SUCCESS, Message, FALSE);
        }
    }
    else
    {
        Process->CommitCharge = Total;
        Process->CommitChargePeak = max(Process->CommitChargePeak, Total);
        for (Job = Process->Job; Job; Job = Job->ParentJob)
            PspAddJobCommit(Job, Pages, Total);
    }
    ExReleasePushLockExclusive(&PspJobCommitLock);
    KeLeaveCriticalRegion();
    return Message == 0;
}

VOID
NTAPI
PspReturnProcessCommit(
    _In_ PEPROCESS Process,
    _In_ SIZE_T Pages)
{
    PEJOB Job;

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&PspJobCommitLock);
    Process->CommitCharge -= Pages;
    for (Job = Process->Job; Job; Job = Job->ParentJob)
    {
        Job->CurrentJobMemoryUsed -= Pages;
        PspCheckJobCommitThreshold(Job, FALSE);
    }
    ExReleasePushLockExclusive(&PspJobCommitLock);
    KeLeaveCriticalRegion();
}

static
NTSTATUS
NTAPI
PspApplyJobFreeze(
    _In_ PEPROCESS Process,
    _In_opt_ PVOID Context)
{
    PEJOB Job;

    if (!FlagOn(Process->JobStatus, PSP_JOB_NOT_REALLY_ACTIVE))
    {
        for (Job = Process->Job; Job; Job = Job->ParentJob)
        {
            if (Job->Frozen || Job->RateLimited)
                break;
        }
        KeSetJobFreeze(&Process->Pcb, Job != NULL);
    }
    return STATUS_SUCCESS;
}

static
NTSTATUS
PspChangeJobFreeze(
    _Inout_ PEJOB Job,
    _In_reads_(4) PULONG Input)
{
    NTSTATUS Status = STATUS_SUCCESS;
    BOOLEAN Freeze = !!(Input[1] & 0xff);
    BOOLEAN FreezeTime = !!(Input[0] & 8);
    BOOLEAN Swap = !!(Input[1] & 0xff00);

    ExAcquireResourceExclusiveLite(&PspJobHierarchyLock, TRUE);
    ExAcquireResourceExclusiveLite(&Job->JobLock, TRUE);
    switch (Input[0])
    {
        case 1:
        case 9:
            if (Freeze == Job->Frozen || (!Freeze && FreezeTime != Job->FreezeTime))
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }
            Job->Frozen = Freeze;
            Job->FreezeTime = !Freeze || FreezeTime;
            PspEnumerateProcessesInJobLocked(Job, PspApplyJobFreeze, NULL);
            break;
        case 2:
            Job->WakeFilter[0] = Input[2];
            Job->WakeFilter[1] = Input[3];
            break;
        case 4:
            if (Swap == Job->SwapRequested || (Swap && !Job->Frozen))
                Status = STATUS_INVALID_PARAMETER;
            else
                Job->SwapRequested = Swap;
            break;
        default:
            Status = STATUS_INVALID_PARAMETER;
            break;
    }
    ExReleaseResourceLite(&Job->JobLock);
    ExReleaseResourceLite(&PspJobHierarchyLock);
    return Status;
}

static
NTSTATUS
NTAPI
PspApplyProcessJobLimits(
    _In_ PEPROCESS Process,
    _In_opt_ PVOID Context)
{
    PEJOB Job;
    KAFFINITY Mask = KeActiveProcessors;
    SIZE_T Minimum = 0, Maximum = SIZE_T_MAX;
    KAPC_STATE ApcState;
    ULONG Flags = 0;

    if (!ExAcquireRundownProtection(&Process->RundownProtect))
        return STATUS_SUCCESS;

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&Process->ProcessLock);
    for (Job = Process->Job; Job; Job = Job->ParentJob)
    {
        Flags |= Job->LimitFlags;
        if (Job->LimitFlags & JOB_OBJECT_LIMIT_WORKINGSET)
        {
            Minimum = max(Minimum, Job->MinimumWorkingSetSize);
            Maximum = min(Maximum, Job->MaximumWorkingSetSize);
        }
        if (Job->LimitFlags & JOB_OBJECT_LIMIT_AFFINITY)
            Mask &= Job->Affinity;
    }
    if ((Flags & JOB_OBJECT_LIMIT_AFFINITY) && Mask)
        KeSetAffinityProcess(&Process->Pcb, Mask);
    if (Flags & (JOB_OBJECT_LIMIT_PRIORITY_CLASS | JOB_OBJECT_LIMIT_SCHEDULING_CLASS))
    {
        Process->PriorityClass = PspJobPriorityClass(Process->Job, Process->PriorityClass);
        PspSetProcessPriorityAndQuantum(Process, PsProcessPrioritySpinning);
    }
    ExReleasePushLockExclusive(&Process->ProcessLock);
    KeLeaveCriticalRegion();

    if (Minimum && Maximum)
    {
        KeStackAttachProcess(&Process->Pcb, &ApcState);
        KeEnterGuardedRegion();
        MmAdjustWorkingSetSize(min(Minimum, Maximum), Maximum, 0, TRUE);
        KeLeaveGuardedRegion();
        KeUnstackDetachProcess(&ApcState);
    }
    ExReleaseRundownProtection(&Process->RundownProtect);
    return STATUS_SUCCESS;
}

/*!
 * Assigns a process to a job object.
 
 * @param[in] Process
 *     Pointer to the process to be assigned to the job.
 *
 * @param[in] Job
 *     Pointer to the job object to which the process is to be assigned.
 *
 * @returns
 *     STATUS_SUCCESS if the process is successfully assigned to the job.
 *     An appropriate NTSTATUS error code otherwise.
 */
NTSTATUS
NTAPI
PspAssignProcessToJob(
    _In_ PEPROCESS Process,
    _In_ PEJOB Job
)
{
    NTSTATUS Status = STATUS_SUCCESS;
    NTSTATUS CalloutStatus = STATUS_SUCCESS;
    PEJOB Previous, Current, Provider = NULL;
    PPSP_JOB_MEMBER Member;
    LIST_ENTRY Pending;
    BOOLEAN Attach = FALSE;
    ULONG Depth = 1;
    KAFFINITY Affinity = KeActiveProcessors;

    if (!ExAcquireRundownProtection(&Process->RundownProtect))
        return STATUS_PROCESS_IS_TERMINATING;

    InitializeListHead(&Pending);
    ExEnterCriticalRegionAndAcquireResourceExclusive(&PspJobHierarchyLock);
    Previous = Process->Job;
    if (PspJobContains(Job, Previous))
        goto Exit;

    if (FlagOn(Process->JobStatus, PSP_JOB_NOT_REALLY_ACTIVE))
    {
        Status = STATUS_PROCESS_IS_TERMINATING;
        goto Exit;
    }

    if (Previous && !PspJobContains(Previous, Job))
    {
        if (Job->ParentJob || Job->TotalProcesses)
        {
            Status = STATUS_ACCESS_DENIED;
            goto Exit;
        }
        Attach = TRUE;
    }

    /* Lock new memberships from the leaf up until all checks pass. */
    for (Current = Job; Current != Previous; Current = Current->ParentJob)
    {
        Member = ExAllocatePoolWithTag(PagedPool, sizeof(*Member), TAG_EJOB);
        if (!Member)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Exit;
        }

        Member->Process = Process;
        Member->Job = Current;
        InsertTailList(&Pending, &Member->ProcessEntry);
        ExAcquireResourceExclusiveLite(&Current->JobLock, TRUE);
        if (Current->UIRestrictionsClass)
            Provider = Current;
        if (Current->LimitFlags & JOB_OBJECT_LIMIT_AFFINITY)
            Affinity &= Current->Affinity;

        if (FlagOn(Current->JobFlags, PSP_JOB_TERMINATING) ||
            (FlagOn(Current->JobFlags, PSP_JOB_CLOSE_DONE) &&
             FlagOn(Current->LimitFlags, JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE)))
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Exit;
        }

        if (FlagOn(Current->LimitFlags, JOB_OBJECT_LIMIT_ACTIVE_PROCESS) &&
            Current->ActiveProcesses >= Current->ActiveProcessLimit)
        {
            if (Current->CompletionPort)
                PspSendJobMessageLocked(Current, JOB_OBJECT_MSG_ACTIVE_PROCESS_LIMIT, NULL, TRUE);
            Status = STATUS_QUOTA_EXCEEDED;
            goto Exit;
        }
        if (Attach)
            break;
    }

    for (Current = Previous; Current; Current = Current->ParentJob)
    {
        if (Attach && ++Depth > 100)
        {
            Status = STATUS_NOT_SUPPORTED;
            goto Exit;
        }
        if (FlagOn(Current->JobFlags, PSP_JOB_TERMINATING) ||
            (FlagOn(Current->JobFlags, PSP_JOB_CLOSE_DONE) &&
             FlagOn(Current->LimitFlags, JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE)))
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Exit;
        }
        if (Current->LimitFlags & JOB_OBJECT_LIMIT_AFFINITY)
            Affinity &= Current->Affinity;
        if (Provider && Current->UIRestrictionsClass)
        {
            Status = STATUS_NOT_SUPPORTED;
            goto Exit;
        }
    }

    if (!Affinity)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    /* The old process reference becomes the child job's parent reference. */
    if (Attach)
    {
        Job->ParentJob = Previous;
        if (Provider)
        {
            for (Current = Previous; Current; Current = Current->ParentJob)
                InterlockedIncrement(&Current->RestrictedDescendants);
        }
    }
    ObReferenceObject(Job);
    ExAcquirePushLockExclusive(&PspJobCommitLock);
    for (Current = Job; Current != Previous; Current = Current->ParentJob)
    {
        PspAddJobCommit(Current, Process->CommitCharge, Process->CommitCharge);
    }
    InterlockedExchangePointer((PVOID *)&Process->Job, Job);
    ExReleasePushLockExclusive(&PspJobCommitLock);

    while (!IsListEmpty(&Pending))
    {
        PLIST_ENTRY Entry = RemoveTailList(&Pending);
        Member = CONTAINING_RECORD(Entry, PSP_JOB_MEMBER, ProcessEntry);
        Current = Member->Job;
        InsertHeadList(&Process->JobLinks, &Member->ProcessEntry);
        InsertTailList(&Current->ProcessListHead, &Member->JobEntry);
        Current->TotalProcesses++;
        Current->ActiveProcesses++;
        Current->RateStart = 0;
        if (Current->CompletionPort && Process->UniqueProcessId)
            PspSendJobMessageLocked(Current, JOB_OBJECT_MSG_NEW_PROCESS, Process->UniqueProcessId, FALSE);
        ExReleaseResourceLite(&Current->JobLock);
    }

    PspApplyJobFreeze(Process, NULL);
    if (Previous && !Attach)
        ObDereferenceObject(Previous);

    if (Provider && Process->Win32Process)
    {
        ExAcquireResourceExclusiveLite(&Provider->JobLock, TRUE);
        CalloutStatus = PspInvokeW32JobCallout(Provider,
                                               PsW32JobCalloutAddProcess,
                                               Process->Win32Process);
        ExReleaseResourceLite(&Provider->JobLock);
    }

Exit:
    while (!IsListEmpty(&Pending))
    {
        PLIST_ENTRY Entry = RemoveTailList(&Pending);
        Member = CONTAINING_RECORD(Entry, PSP_JOB_MEMBER, ProcessEntry);
        ExReleaseResourceLite(&Member->Job->JobLock);
        ExFreePoolWithTag(Member, TAG_EJOB);
    }
    ExReleaseResourceAndLeaveCriticalRegion(&PspJobHierarchyLock);
    if (NT_SUCCESS(Status))
    {
        PspApplyProcessJobLimits(Process, NULL);
        for (Current = Job; Current; Current = Current->ParentJob)
        {
            if (Current->CpuLimits.ControlFlags || Current->CycleLimit)
            {
                PspCheckJobLimits();
                break;
            }
        }
    }
    ExReleaseRundownProtection(&Process->RundownProtect);

    /* A process without its required UI restrictions cannot run. */
    if (!NT_SUCCESS(CalloutStatus))
    {
        DPRINT1("Failed to apply the UI restrictions of job %p to process %p: 0x%lx\n",
                Job, Process, CalloutStatus);

        (VOID)PsTerminateProcess(Process, CalloutStatus);
        Status = CalloutStatus;
    }

    return Status;
}

static
ULONG
PspJobExitMessage(
    _In_ NTSTATUS Status)
{
    switch (Status)
    {
        case STATUS_GUARD_PAGE_VIOLATION:
        case STATUS_DATATYPE_MISALIGNMENT:
        case STATUS_SINGLE_STEP:
        case STATUS_ACCESS_VIOLATION:
        case STATUS_IN_PAGE_ERROR:
        case STATUS_ILLEGAL_INSTRUCTION:
        case STATUS_NONCONTINUABLE_EXCEPTION:
        case STATUS_INVALID_DISPOSITION:
        case STATUS_ARRAY_BOUNDS_EXCEEDED:
        case STATUS_FLOAT_DENORMAL_OPERAND:
        case STATUS_FLOAT_DIVIDE_BY_ZERO:
        case STATUS_FLOAT_INEXACT_RESULT:
        case STATUS_FLOAT_INVALID_OPERATION:
        case STATUS_FLOAT_OVERFLOW:
        case STATUS_FLOAT_STACK_CHECK:
        case STATUS_FLOAT_UNDERFLOW:
        case STATUS_INTEGER_DIVIDE_BY_ZERO:
        case STATUS_INTEGER_OVERFLOW:
        case STATUS_PRIVILEGED_INSTRUCTION:
        case STATUS_STACK_OVERFLOW:
        case STATUS_BREAKPOINT:
        case STATUS_CONTROL_C_EXIT:
            return JOB_OBJECT_MSG_ABNORMAL_EXIT_PROCESS;
        default:
            return JOB_OBJECT_MSG_EXIT_PROCESS;
    }
}

static
VOID
PspDeactivateJobMember(
    _In_ PEPROCESS Process,
    _In_ BOOLEAN ReportExit)
{
    PEJOB Job;

    ExEnterCriticalRegionAndAcquireResourceShared(&PspJobHierarchyLock);
    if (!FlagOn(InterlockedOr((PLONG)&Process->JobStatus, PSP_JOB_NOT_REALLY_ACTIVE),
                PSP_JOB_NOT_REALLY_ACTIVE))
    {
        if (Process->JobStatus & PSP_JOB_EXIT_SUPPRESSED)
            ReportExit = FALSE;

        /* Queue all exit packets before any active count reaches zero. */
        for (Job = Process->Job; Job; Job = Job->ParentJob)
        {
            ExAcquireResourceExclusiveLite(&Job->JobLock, TRUE);
            if (ReportExit && Job->CompletionPort && Process->UniqueProcessId)
            {
                PspSendJobMessageLocked(Job, PspJobExitMessage(Process->ExitStatus),
                                        Process->UniqueProcessId, FALSE);
            }
        }
        for (Job = Process->Job; Job; Job = Job->ParentJob)
        {
            ASSERT(Job->ActiveProcesses);
            Job->ActiveProcesses -= 1;
            if (!Job->ActiveProcesses && Job->CompletionPort)
                PspSendJobMessageLocked(Job, JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO, NULL, FALSE);
            ExReleaseResourceLite(&Job->JobLock);
        }
    }
    ExReleaseResourceAndLeaveCriticalRegion(&PspJobHierarchyLock);
}

VOID
NTAPI
PspExitProcessFromJob(
    _In_ PEPROCESS Process)
{
    PspDeactivateJobMember(Process, TRUE);
}

VOID
NTAPI
PspRemoveProcessFromJob(
    _In_ PEPROCESS Process)
{
    PROCESS_VALUES Values;
    PLIST_ENTRY Entry;

    KeQueryValuesProcess(&Process->Pcb, &Values);
    for (Entry = Process->JobLinks.Flink; Entry != &Process->JobLinks; Entry = Entry->Flink)
    {
        PPSP_JOB_MEMBER Member = CONTAINING_RECORD(Entry, PSP_JOB_MEMBER, ProcessEntry);
        PEJOB Job = Member->Job;

        ExEnterCriticalRegionAndAcquireResourceExclusive(&Job->JobLock);
        RemoveEntryList(&Member->JobEntry);
        Job->TotalCycles += Process->CycleTime;
        Job->TotalPageFaultCount += Process->Vm.PageFaultCount;
        Job->TotalUserTime.QuadPart += Values.TotalUserTime.QuadPart;
        Job->TotalKernelTime.QuadPart += Values.TotalKernelTime.QuadPart;
        Job->ThisPeriodTotalUserTime.QuadPart += Values.TotalUserTime.QuadPart;
        Job->ThisPeriodTotalKernelTime.QuadPart += Values.TotalKernelTime.QuadPart;
        Job->ReadOperationCount += Values.IoInfo.ReadOperationCount;
        Job->WriteOperationCount += Values.IoInfo.WriteOperationCount;
        Job->OtherOperationCount += Values.IoInfo.OtherOperationCount;
        Job->ReadTransferCount += Values.IoInfo.ReadTransferCount;
        Job->WriteTransferCount += Values.IoInfo.WriteTransferCount;
        Job->OtherTransferCount += Values.IoInfo.OtherTransferCount;
        ExReleaseResourceAndLeaveCriticalRegion(&Job->JobLock);
    }

    /* An ancestor enumerator may still be walking the process links. */
    while (!IsListEmpty(&Process->JobLinks))
    {
        Entry = RemoveHeadList(&Process->JobLinks);
        ExFreePoolWithTag(CONTAINING_RECORD(Entry, PSP_JOB_MEMBER, ProcessEntry), TAG_EJOB);
    }
}

/*!
 * Callback function to terminate a process and update the job's
 * active process counter.
 *
 * @param[in] Process
 *     A pointer to the process object to be terminated.
 *
 * @param[in] Context
 *     A pointer to a PSP_TERMINATE_PROCESS_CONTEXT structure.
 *
 * @returns
 *     STATUS_SUCCESS.
 *
 * @remark
 *     The callback is invoked _without_ the job lock held. Process carries the
 *     reference acquired by the job enumerator for the duration of the call.
 */
static
NTSTATUS
NTAPI
PspTerminateProcessCallback(
    _In_ PEPROCESS Process,
    _In_ PVOID Context
)
{
    PPSP_TERMINATE_PROCESS_CONTEXT TerminateContext = Context;

    if (!(InterlockedOr((PLONG)&Process->JobStatus, PSP_JOB_EXIT_SUPPRESSED) &
          (PSP_JOB_NOT_REALLY_ACTIVE | PSP_JOB_EXIT_SUPPRESSED)))
    {
        NTSTATUS Status = PsTerminateProcess(Process, TerminateContext->ExitStatus);

        if (NT_SUCCESS(Status) || Status == STATUS_NOTHING_TO_TERMINATE)
            PspDeactivateJobMember(Process, FALSE);
        else
            InterlockedAnd((PLONG)&Process->JobStatus, ~PSP_JOB_EXIT_SUPPRESSED);
    }
    return STATUS_SUCCESS;
}

/*!
 * Terminates all processes currently associated with the specified job object.
 *
 * @param[in] Job
 *     A pointer to the job object to be terminated.
 *
 * @param[in] ExitStatus
 *     The exit status to be used for all terminated processes.
 *
 * @returns
 *     STATUS_SUCCESS if the job object was successfully terminated.
 *     Otherwise, an appropriate NTSTATUS error code.
 */
NTSTATUS
NTAPI
PspTerminateJobObject(
    _In_ PEJOB Job,
    _In_ NTSTATUS ExitStatus
)
{
    NTSTATUS Status;
    LONG PreviousFlags;
    PSP_TERMINATE_PROCESS_CONTEXT Context;

    ExEnterCriticalRegionAndAcquireResourceExclusive(&PspJobHierarchyLock);
    PreviousFlags = InterlockedOr((PLONG)&Job->JobFlags, PSP_JOB_TERMINATING);
    ExReleaseResourceAndLeaveCriticalRegion(&PspJobHierarchyLock);

    /* Termination is idempotent, another caller already owns the traversal */
    if (PreviousFlags & PSP_JOB_TERMINATING)
    {
        return STATUS_SUCCESS;
    }

    Context.Job = Job;
    Context.ExitStatus = ExitStatus;

    Status = PspEnumerateProcessesInJob(Job,
                                        PspTerminateProcessCallback,
                                        &Context);

    /* The termination callback always returns STATUS_SUCCESS because
       per-process termination failures are handled locally */
    ASSERT(NT_SUCCESS(Status));

    if (!Job->ActiveProcesses)
        KeSetEvent(&Job->Event, IO_NO_INCREMENT, FALSE);
    InterlockedAnd((PLONG)&Job->JobFlags, ~PSP_JOB_TERMINATING);

    return Status;
}

/*!
 * Handles the closing of a job object.
 *
 * @param[in] Process
 *     Unused.
 *
 * @param[in] ObjectBody
 *     A pointer to the job object being closed.
 *
 * @param[in] GrantedAccess
 *     Unused.
 *
 * @param[in] ProcessHandleCount
 *     Unused.
 *
 * @param[in] SystemHandleCount
 *     The number of system handles currently open for the job object.
 *
 * @remark
 *     This function terminates the job if the
 *     JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE flag is set.
 */
VOID
NTAPI
PspCloseJob(
    _In_ PEPROCESS Process,
    _In_ PVOID ObjectBody,
    _In_ ACCESS_MASK GrantedAccess,
    _In_ ULONG_PTR ProcessHandleCount,
    _In_ ULONG_PTR SystemHandleCount
)
{
    NTSTATUS Status;
    PEJOB Job = (PEJOB)ObjectBody;
    PVOID CompletionPort = NULL;

    PAGED_CODE();

    UNREFERENCED_PARAMETER(Process);
    UNREFERENCED_PARAMETER(GrantedAccess);
    UNREFERENCED_PARAMETER(ProcessHandleCount);

    /* Proceed only when the last handle is left */
    if (SystemHandleCount > 1)
        return;

    /* Flag the job as closed */
    InterlockedOr((PLONG)&Job->JobFlags, PSP_JOB_CLOSE_DONE);

    ExEnterCriticalRegionAndAcquireResourceExclusive(&Job->JobLock);

    /* If the job is set to kill on close, terminate all associated processes */
    if (FlagOn(Job->LimitFlags, JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE))
    {
        /* Keep the completion port associated during termination so that
           final job messages can still be delivered */
        ExReleaseResourceAndLeaveCriticalRegion(&Job->JobLock);

        Status = PspTerminateJobObject(Job, STATUS_SUCCESS);
        ASSERT(NT_SUCCESS(Status));

        ExEnterCriticalRegionAndAcquireResourceExclusive(&Job->JobLock);
    }

    ExAcquirePushLockExclusive(&PspJobCommitLock);
    CompletionPort = Job->CompletionPort;
    Job->CompletionPort = NULL;
    Job->CompletionKey = NULL;
    ExReleasePushLockExclusive(&PspJobCommitLock);

    ExReleaseResourceAndLeaveCriticalRegion(&Job->JobLock);

    if (CompletionPort)
    {
        ObDereferenceObject(CompletionPort);
    }
}

/*!
 * Deletes the specified job object and cleans up associated resources.
 *
 * @param[in] ObjectBody
 *     A pointer to the job object to be deleted.
 */
VOID
NTAPI
PspDeleteJob(_In_ PVOID ObjectBody)
{
    PEJOB Job = (PEJOB)ObjectBody;

    PAGED_CODE();

    if (Job->ParentJob)
    {
        PEJOB Parent;

        if (Job->UIRestrictionsClass)
        {
            for (Parent = Job->ParentJob; Parent; Parent = Parent->ParentJob)
                InterlockedDecrement(&Parent->RestrictedDescendants);
        }
        ObDereferenceObjectDeferDelete(Job->ParentJob);
    }

    /* Let win32k tear down any per-job state it keeps for UI restrictions */
    if (Job->UIRestrictionsClass != 0)
    {
        (VOID)PspInvokeW32JobCallout(Job, PsW32JobCalloutTerminate, NULL);
        Job->UIRestrictionsClass = 0;
    }

    if (Job->JobAtomTable)
        RtlDestroyAtomTable(Job->JobAtomTable);

    Job->LimitFlags = 0;

    /* Remove the reference to the completion port if associated */
    if (Job->CompletionPort)
    {
        ObDereferenceObject(Job->CompletionPort);
        Job->CompletionPort = NULL;
    }

    /* Unlink the job object under lock */
    ExAcquireFastMutex(&PsJobListLock);

    ASSERT(!IsListEmpty(&Job->JobLinks));
    RemoveEntryList(&Job->JobLinks);

    ExReleaseFastMutex(&PsJobListLock);

    /* Delete the resource associated with the job object */
    ExDeleteResource(&Job->JobLock);
}

/*!
 * Helper function to set limit information for a job object,
 * either basic or extended limits.
 *
 * @param[in] Job
 *     The job object being modified.
 *
 * @param[in] ExtendedLimit
 *     A pointer to the structure containing the limit information to be set.
 *
 * @param[in] IsExtendedLimit
 *     A boolean value indicating whether the limit information is extended.
 *
 * @returns
 *     STATUS_SUCCESS if the job limits are successfully set.
 *     Otherwise, an appropriate NTSTATUS error code.
 */
static
NTSTATUS
PspSetJobLimitsBasicOrExtended(
    _In_ PEJOB Job,
    _In_ PJOBOBJECT_EXTENDED_LIMIT_INFORMATION ExtendedLimit,
    _In_ BOOLEAN IsExtendedLimit,
    _In_ SIZE_T TotalMemoryLimit)
{
    PJOBOBJECT_BASIC_LIMIT_INFORMATION Basic = &ExtendedLimit->BasicLimitInformation;
    ULONG Flags = Basic->LimitFlags;
    ULONG Allowed = IsExtendedLimit ? PSP_JOB_EXTENDED_LIMIT_VALID_FLAGS |
                                     JOB_OBJECT_LIMIT_JOB_MEMORY_TOTAL :
                                     PSP_JOB_BASIC_LIMIT_VALID_FLAGS;
    ULONG Priority = (Flags & JOB_OBJECT_LIMIT_PRIORITY_CLASS) ? Basic->PriorityClass : 0;
    ULONG Scheduling = (Flags & JOB_OBJECT_LIMIT_SCHEDULING_CLASS) ?
                       Basic->SchedulingClass : PSP_JOB_SCHEDULING_CLASS_DEFAULT;
    KPROCESSOR_MODE Mode = ExGetPreviousMode();
    JOBOBJECT_BASIC_AND_IO_ACCOUNTING_INFORMATION Accounting;

    ASSERT(KeAreAllApcsDisabled());
    if ((Flags & ~Allowed) ||
        ((Flags & JOB_OBJECT_LIMIT_JOB_TIME) &&
         ((Flags & JOB_OBJECT_LIMIT_PRESERVE_JOB_TIME) || !Basic->PerJobUserTimeLimit.QuadPart)) ||
        ((Flags & JOB_OBJECT_LIMIT_PROCESS_TIME) && !Basic->PerProcessUserTimeLimit.QuadPart) ||
        ((Flags & JOB_OBJECT_LIMIT_PROCESS_MEMORY) && ExtendedLimit->ProcessMemoryLimit < PAGE_SIZE) ||
        ((Flags & JOB_OBJECT_LIMIT_JOB_MEMORY) && ExtendedLimit->JobMemoryLimit < PAGE_SIZE) ||
        ((Flags & JOB_OBJECT_LIMIT_JOB_MEMORY_TOTAL) && TotalMemoryLimit < PAGE_SIZE) ||
        ((Flags & JOB_OBJECT_LIMIT_AFFINITY) && (!Basic->Affinity || (Basic->Affinity & ~KeActiveProcessors))) ||
        Priority > PROCESS_PRIORITY_CLASS_ABOVE_NORMAL || Scheduling >= PSP_JOB_SCHEDULING_CLASSES)
        return STATUS_INVALID_PARAMETER;

    if ((Priority == PROCESS_PRIORITY_CLASS_HIGH || Priority == PROCESS_PRIORITY_CLASS_REALTIME ||
         Scheduling > PSP_JOB_SCHEDULING_CLASS_DEFAULT) &&
        !SeCheckPrivilegedObject(SeIncreaseBasePriorityPrivilege, Job, JOB_OBJECT_SET_ATTRIBUTES, Mode))
        return STATUS_PRIVILEGE_NOT_HELD;

    if (Flags & JOB_OBJECT_LIMIT_WORKINGSET)
    {
        if (Basic->MinimumWorkingSetSize < 20 * PAGE_SIZE ||
            Basic->MinimumWorkingSetSize > Basic->MaximumWorkingSetSize ||
            Basic->MinimumWorkingSetSize == SIZE_T_MAX)
            return STATUS_INVALID_PARAMETER;
        if (!SeSinglePrivilegeCheck(SeIncreaseQuotaPrivilege, Mode))
            return STATUS_PRIVILEGE_NOT_HELD;
    }

    ExAcquireResourceExclusiveLite(&Job->JobLock, TRUE);
    if (Flags & JOB_OBJECT_LIMIT_PRESERVE_JOB_TIME)
    {
        Flags &= ~JOB_OBJECT_LIMIT_PRESERVE_JOB_TIME;
        Flags |= Job->LimitFlags & JOB_OBJECT_LIMIT_JOB_TIME;
    }
    else if (Flags & JOB_OBJECT_LIMIT_JOB_TIME)
    {
        PspQueryJobBasicAccountingInfo(Job, &Accounting);
        Job->UserTimeBase = Accounting.BasicInfo.TotalUserTime;
        Job->KernelTimeBase = Accounting.BasicInfo.TotalKernelTime;
        Job->PerJobUserTimeLimit = Basic->PerJobUserTimeLimit;
        KeClearEvent(&Job->Event);
    }
    else
        Job->PerJobUserTimeLimit.QuadPart = 0;

    Job->MinimumWorkingSetSize = (Flags & JOB_OBJECT_LIMIT_WORKINGSET) ? Basic->MinimumWorkingSetSize : 0;
    Job->MaximumWorkingSetSize = (Flags & JOB_OBJECT_LIMIT_WORKINGSET) ? Basic->MaximumWorkingSetSize : 0;
    Job->PerProcessUserTimeLimit.QuadPart = (Flags & JOB_OBJECT_LIMIT_PROCESS_TIME) ?
                                           Basic->PerProcessUserTimeLimit.QuadPart : 0;
    Job->ActiveProcessLimit = (Flags & JOB_OBJECT_LIMIT_ACTIVE_PROCESS) ? Basic->ActiveProcessLimit : 0;
    Job->PriorityClass = (UCHAR)Priority;
    Job->SchedulingClass = Scheduling;
    if (Flags & JOB_OBJECT_LIMIT_AFFINITY)
        Job->Affinity = Basic->Affinity;

    ExAcquirePushLockExclusive(&PspJobCommitLock);
    if (IsExtendedLimit)
    {
        Job->ProcessMemoryLimit = (Flags & JOB_OBJECT_LIMIT_PROCESS_MEMORY) ?
                                  ExtendedLimit->ProcessMemoryLimit >> PAGE_SHIFT : 0;
        Job->JobMemoryLimit = (Flags & JOB_OBJECT_LIMIT_JOB_MEMORY) ?
                              ExtendedLimit->JobMemoryLimit >> PAGE_SHIFT : 0;
        Job->TotalMemoryLimit = (Flags & JOB_OBJECT_LIMIT_JOB_MEMORY_TOTAL) ?
                                TotalMemoryLimit >> PAGE_SHIFT : 0;
    }
    else
        Flags |= Job->LimitFlags & ~PSP_JOB_BASIC_LIMIT_VALID_FLAGS;
    Job->LimitFlags = Flags;
    ExReleasePushLockExclusive(&PspJobCommitLock);
    ExReleaseResourceLite(&Job->JobLock);
    return STATUS_SUCCESS;
}

/*!
 * Queues an initial new-process notification for a process already assigned
 * to a job.
 *
 * @param[in] Process
 *     A borrowed pointer to the process being notified.
 *
 * @param[in] Context
 *     A pointer to the job associated with the completion port.
 *
 * @return
 *     STATUS_SUCCESS.
 *
 * @remarks
 *     The callback is invoked while the job lock is held exclusively.
 *     Notification failures are recorded for diagnostic purposes and do not
 *     undo the completion port association.
 */
static
NTSTATUS
NTAPI
PspAssociateCompletionPortCallback(
    _In_ PEPROCESS Process,
    _In_ PVOID Context)
{
    PEJOB Job;

    Job = (PEJOB)Context;

    ASSERT(PspJobContains(Job, Process->Job));
    ASSERT(Job->CompletionPort != NULL);

    ASSERT(ExIsResourceAcquiredExclusiveLite(&Job->JobLock) != 0);

    /* Ensure the process is active and has a valid unique process ID */
    if (!FlagOn(Process->JobStatus, PSP_JOB_NOT_REALLY_ACTIVE) &&
        Process->UniqueProcessId)
    {
        (VOID)PspSendJobMessageLocked(Job,
                                      JOB_OBJECT_MSG_NEW_PROCESS,
                                      Process->UniqueProcessId,
                                      FALSE);
    }

    return STATUS_SUCCESS;
}

/*!
 * Associates an I/O completion port with a job object and enumerates its
 * processes to propagate the association.
 *
 * @param[in] Job
 *     A pointer to the job object to which the I/O completion port will be
 *     associated.
 *
 * @param[in] AssociateCpInfo
 *     A structure containing information used to associate a completion port
 *     with a job (the handle of the I/O completion port and the key).
 *
 * @return
 *     STATUS_SUCCESS if the completion port was associated with the job.
 *     Otherwise, an appropriate NTSTATUS error code.
 *
 * @remarks
 *     Once the completion port is installed, failure to queue an initial
 *     process notification is recorded diagnostically and does not undo the
 *     association.
 */
static
NTSTATUS
PspAssociateCompletionPortWithJob(
    _In_ PEJOB Job,
    _In_ PJOBOBJECT_ASSOCIATE_COMPLETION_PORT AssociateCpInfo
)
{
    NTSTATUS Status;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    HANDLE IoCompletion;

    ASSERT(KeAreAllApcsDisabled());

    if (!AssociateCpInfo->CompletionPort)
    {
        return STATUS_INVALID_PARAMETER;
    }

    Status = ObReferenceObjectByHandle(AssociateCpInfo->CompletionPort,
                                       IO_COMPLETION_MODIFY_STATE,
                                       IoCompletionType,
                                       PreviousMode,
                                       &IoCompletion,
                                       NULL);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    ExAcquireResourceExclusiveLite(&Job->JobLock, TRUE);

    /* Check if the job already has a completion port or is in a final state */
    if (Job->CompletionPort || FlagOn(Job->JobFlags, PSP_JOB_CLOSE_DONE))
    {
        ExReleaseResourceLite(&Job->JobLock);
        ObDereferenceObject(IoCompletion);
        return STATUS_INVALID_PARAMETER;
    }

    ExAcquirePushLockExclusive(&PspJobCommitLock);
    Job->CompletionKey = AssociateCpInfo->CompletionKey;
    Job->CompletionPort = IoCompletion;
    ExReleasePushLockExclusive(&PspJobCommitLock);

    /* Inform all processes in the job about the association
       N.B. Assignment is serialized by JobLock; a process is therefore covered
       either by this enumeration or by the normal assignment path */
    Status = PspEnumerateProcessesInJobLocked(Job,
                                              PspAssociateCompletionPortCallback,
                                              Job);

    ASSERT(NT_SUCCESS(Status));

    ExReleaseResourceLite(&Job->JobLock);

    /* The completion port association is committed at this point. Initial process
       notifications are best-effort and a failure to queue one must not turn
       a successful association into a failure. */
    return STATUS_SUCCESS;
}

/*!
 * Collects accounting information, such as total user time, kernel time, page
 * fault counts, and I/O operations, for the given job object.
 *
 * @param[in] Job
 *     Pointer to the job object whose accounting information is being queried.
 *
 * @param[out] BasicAndIo
 *     Pointer to a structure that will be filled with basic accounting and
 *     I/O information about the job.
 *
 * @return
 *     STATUS_SUCCESS on success.
 *     Otherwise, an appropriate NTSTATUS error code.
 */
static
NTSTATUS
PspQueryJobBasicAccountingInfo(
    _In_ PEJOB Job,
    _Out_ PJOBOBJECT_BASIC_AND_IO_ACCOUNTING_INFORMATION BasicAndIo
)
{
    PLIST_ENTRY NextEntry;
    PROCESS_VALUES Values;

    /* Zero the basic accounting information */
    RtlZeroMemory(&BasicAndIo->BasicInfo, sizeof(BasicAndIo->BasicInfo));

    /* Lock the job object */
    ExEnterCriticalRegionAndAcquireResourceShared(&Job->JobLock);

    /* Initialize with job's accumulated accounting data */
    BasicAndIo->BasicInfo.TotalUserTime.QuadPart = Job->TotalUserTime.QuadPart;
    BasicAndIo->BasicInfo.TotalKernelTime.QuadPart = Job->TotalKernelTime.QuadPart;
    BasicAndIo->BasicInfo.ThisPeriodTotalUserTime.QuadPart = Job->ThisPeriodTotalUserTime.QuadPart;
    BasicAndIo->BasicInfo.ThisPeriodTotalKernelTime.QuadPart = Job->ThisPeriodTotalKernelTime.QuadPart;
    BasicAndIo->BasicInfo.TotalPageFaultCount = Job->TotalPageFaultCount;
    BasicAndIo->BasicInfo.TotalProcesses = Job->TotalProcesses;
    BasicAndIo->BasicInfo.ActiveProcesses = Job->ActiveProcesses;
    BasicAndIo->BasicInfo.TotalTerminatedProcesses = Job->TotalTerminatedProcesses;

    /* Set I/O info (even though it may not be returned in some cases) */
    BasicAndIo->IoInfo.ReadOperationCount = Job->ReadOperationCount;
    BasicAndIo->IoInfo.WriteOperationCount = Job->WriteOperationCount;
    BasicAndIo->IoInfo.OtherOperationCount = Job->OtherOperationCount;
    BasicAndIo->IoInfo.ReadTransferCount = Job->ReadTransferCount;
    BasicAndIo->IoInfo.WriteTransferCount = Job->WriteTransferCount;
    BasicAndIo->IoInfo.OtherTransferCount = Job->OtherTransferCount;

    /* Sum up accounting data for each active process in the job */
    for (NextEntry = Job->ProcessListHead.Flink;
         NextEntry != &Job->ProcessListHead;
         NextEntry = NextEntry->Flink)
    {
        PEPROCESS Process = CONTAINING_RECORD(NextEntry, PSP_JOB_MEMBER, JobEntry)->Process;

        /* Skip folded accounting processes */
        if (!FlagOn(Process->JobStatus, PSP_JOB_ACCOUNTING_FOLDED))
        {
            KeQueryValuesProcess(&Process->Pcb, &Values);

            /* Accumulate user and kernel times, and I/O counts */
            BasicAndIo->BasicInfo.TotalPageFaultCount += Process->Vm.PageFaultCount;
            BasicAndIo->BasicInfo.ThisPeriodTotalUserTime.QuadPart += Values.TotalUserTime.QuadPart;
            BasicAndIo->BasicInfo.ThisPeriodTotalKernelTime.QuadPart += Values.TotalKernelTime.QuadPart;
            BasicAndIo->BasicInfo.TotalUserTime.QuadPart += Values.TotalUserTime.QuadPart;
            BasicAndIo->BasicInfo.TotalKernelTime.QuadPart += Values.TotalKernelTime.QuadPart;
            BasicAndIo->IoInfo.ReadOperationCount += Values.IoInfo.ReadOperationCount;
            BasicAndIo->IoInfo.WriteOperationCount += Values.IoInfo.WriteOperationCount;
            BasicAndIo->IoInfo.OtherOperationCount += Values.IoInfo.OtherOperationCount;
            BasicAndIo->IoInfo.ReadTransferCount += Values.IoInfo.ReadTransferCount;
            BasicAndIo->IoInfo.WriteTransferCount += Values.IoInfo.WriteTransferCount;
            BasicAndIo->IoInfo.OtherTransferCount += Values.IoInfo.OtherTransferCount;
        }
    }

    BasicAndIo->BasicInfo.ThisPeriodTotalUserTime.QuadPart -= Job->UserTimeBase.QuadPart;
    BasicAndIo->BasicInfo.ThisPeriodTotalKernelTime.QuadPart -= Job->KernelTimeBase.QuadPart;
    ExReleaseResourceAndLeaveCriticalRegion(&Job->JobLock);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
PspCheckProcessTime(
    _In_ PEPROCESS Process,
    _In_ PVOID Context)
{
    PEJOB Job = Context;
    PROCESS_VALUES Values;
    BOOLEAN Expired = FALSE;

    KeQueryValuesProcess(&Process->Pcb, &Values);
    ExEnterCriticalRegionAndAcquireResourceExclusive(&Job->JobLock);
    if (!FlagOn(Process->JobStatus, PSP_JOB_NOT_REALLY_ACTIVE) &&
        FlagOn(Job->LimitFlags, JOB_OBJECT_LIMIT_PROCESS_TIME) &&
        (ULONGLONG)Values.TotalUserTime.QuadPart > (ULONGLONG)Job->PerProcessUserTimeLimit.QuadPart)
    {
        Expired = TRUE;
        Job->TotalTerminatedProcesses++;
        if (Job->CompletionPort)
            PspSendJobMessageLocked(Job, JOB_OBJECT_MSG_END_OF_PROCESS_TIME,
                                    Process->UniqueProcessId, FALSE);
    }
    ExReleaseResourceAndLeaveCriticalRegion(&Job->JobLock);
    if (Expired)
    {
        PSP_TERMINATE_PROCESS_CONTEXT Terminate = {Job, STATUS_QUOTA_EXCEEDED};

        PspTerminateProcessCallback(Process, &Terminate);
    }
    return STATUS_SUCCESS;
}

static
ULONGLONG
PspReadJobCycles(
    _In_ PEJOB Job)
{
    ULONGLONG Cycles = Job->TotalCycles;
    PLIST_ENTRY Entry;
    PEPROCESS Process;

    for (Entry = Job->ProcessListHead.Flink; Entry != &Job->ProcessListHead; Entry = Entry->Flink)
    {
        Process = CONTAINING_RECORD(Entry, PSP_JOB_MEMBER, JobEntry)->Process;
        Cycles += Process->CycleTime;
    }
    return Cycles;
}

static
VOID
PspUpdateJobRate(
    _Inout_ PEJOB Job,
    _In_ ULONGLONG CpuTime)
{
    ULONGLONG Now = KeQueryInterruptTime();
    ULONG Flags = Job->CpuLimits.ControlFlags;
    ULONG Rate = 0;
    BOOLEAN Limit;
    LONGLONG Budget;

    if (Flags & JOB_OBJECT_CPU_RATE_CONTROL_HARD_CAP)
        Rate = Job->CpuLimits.CpuRate;
    else if (Flags & JOB_OBJECT_CPU_RATE_CONTROL_MIN_MAX_RATE)
        Rate = Job->CpuLimits.CpuRate >> 16;

    /* Carry excess processor time forward, without banking idle time. */
    if (Rate && Job->ActiveProcesses && Job->RateStart && CpuTime >= Job->RateTime)
    {
        Budget = (Now - Job->RateStart) * KeNumberProcessors * Rate / 10000;
        Job->RateDebt += (LONGLONG)(CpuTime - Job->RateTime) - Budget;
        Job->RateDebt = max(Job->RateDebt, 0);
    }
    else
        Job->RateDebt = 0;

    Job->RateStart = Job->ActiveProcesses ? Now : 0;
    Job->RateTime = CpuTime;
    Limit = Job->RateDebt > 0 && Rate < 10000;
    if (Limit != Job->RateLimited)
    {
        Job->RateLimited = Limit;
        PspEnumerateProcessesInJobLocked(Job, PspApplyJobFreeze, NULL);
    }
}

static
VOID
PspEvaluateJobLimits(
    _In_ PEJOB Job)
{
    JOBOBJECT_BASIC_AND_IO_ACCOUNTING_INFORMATION Usage;
    JOBOBJECT_NOTIFICATION_LIMIT_INFORMATION_2 *Limits = &Job->NotificationLimits;
    BOOLEAN Terminate = FALSE;
    ULONG Violations = 0;
    ULONGLONG Memory;

    ExEnterCriticalRegionAndAcquireResourceExclusive(&PspJobHierarchyLock);
    ExAcquireResourceExclusiveLite(&Job->JobLock, TRUE);
    PspQueryJobBasicAccountingInfo(Job, &Usage);
    if (Job->CpuLimits.ControlFlags || Job->RateLimited)
        PspUpdateJobRate(Job, Usage.BasicInfo.TotalUserTime.QuadPart + Usage.BasicInfo.TotalKernelTime.QuadPart);
    if (Job->CycleLimit && PspReadJobCycles(Job) >= Job->CycleLimit)
    {
        Job->CycleLimit = 0;
        if (Job->CompletionPort)
            PspSendJobMessageLocked(Job, JOB_OBJECT_MSG_JOB_CYCLE_TIME_LIMIT, NULL, FALSE);
    }
    Memory = (ULONGLONG)Job->CurrentJobMemoryUsed << PAGE_SHIFT;
    if (Limits->LimitFlags & JOB_OBJECT_LIMIT_JOB_MEMORY_TOTAL)
        Memory += (ULONGLONG)Job->SharedPages << PAGE_SHIFT;
    if (Limits->IoReadBytesLimit && Usage.IoInfo.ReadTransferCount >= Limits->IoReadBytesLimit)
        Violations |= JOB_OBJECT_LIMIT_JOB_READ_BYTES;
    if (Limits->IoWriteBytesLimit && Usage.IoInfo.WriteTransferCount >= Limits->IoWriteBytesLimit)
        Violations |= JOB_OBJECT_LIMIT_JOB_WRITE_BYTES;
    if (Limits->PerJobUserTimeLimit.QuadPart &&
        Usage.BasicInfo.TotalUserTime.QuadPart >= Limits->PerJobUserTimeLimit.QuadPart)
        Violations |= JOB_OBJECT_LIMIT_JOB_TIME;
    if (Limits->JobHighMemoryLimit && Memory > Limits->JobHighMemoryLimit)
        Violations |= JOB_OBJECT_LIMIT_JOB_MEMORY;
    if (Limits->JobLowMemoryLimit && Memory < Limits->JobLowMemoryLimit)
        Violations |= JOB_OBJECT_LIMIT_JOB_MEMORY_LOW;
    if (Violations && !InterlockedOr((PLONG)&Job->ViolationFlags, Violations) && Job->CompletionPort)
        PspSendJobMessageLocked(Job, JOB_OBJECT_MSG_NOTIFICATION_LIMIT, NULL, FALSE);

    if ((Job->LimitFlags & JOB_OBJECT_LIMIT_JOB_TIME) &&
        (ULONGLONG)(Usage.BasicInfo.TotalUserTime.QuadPart - Job->UserTimeBase.QuadPart) >
        (ULONGLONG)Job->PerJobUserTimeLimit.QuadPart)
    {
        if (!Job->EndOfJobTimeAction || !Job->CompletionPort ||
            !(Job->CompletionFilter & (1UL << JOB_OBJECT_MSG_END_OF_JOB_TIME)))
            Terminate = TRUE;
        else if (NT_SUCCESS(PspSendJobMessageLocked(Job, JOB_OBJECT_MSG_END_OF_JOB_TIME, NULL, FALSE)))
        {
            Job->LimitFlags &= ~JOB_OBJECT_LIMIT_JOB_TIME;
            Job->PerJobUserTimeLimit.QuadPart = 0;
        }
    }
    ExReleaseResourceLite(&Job->JobLock);
    ExReleaseResourceAndLeaveCriticalRegion(&PspJobHierarchyLock);

    if (Terminate)
    {
        PspTerminateJobObject(Job, STATUS_QUOTA_EXCEEDED);
        ExEnterCriticalRegionAndAcquireResourceShared(&Job->JobLock);
        if (!Job->ActiveProcesses && Job->CompletionPort && !Job->EndOfJobTimeAction)
            PspSendJobMessageLocked(Job, JOB_OBJECT_MSG_END_OF_JOB_TIME, NULL, FALSE);
        ExReleaseResourceAndLeaveCriticalRegion(&Job->JobLock);
    }
    else if (Job->LimitFlags & JOB_OBJECT_LIMIT_PROCESS_TIME)
        PspEnumerateProcessesInJob(Job, PspCheckProcessTime, Job);
}

static
VOID
NTAPI
PspJobLimitWorker(
    _In_opt_ PVOID Context)
{
    PLIST_ENTRY Entry;
    PEJOB Job, Previous = NULL;
    BOOLEAN RateTimer = FALSE;
    LARGE_INTEGER DueTime;

    ExAcquireFastMutex(&PsJobListLock);
    Entry = PsJobListHead.Flink;
    while (Entry != &PsJobListHead)
    {
        Job = CONTAINING_RECORD(Entry, EJOB, JobLinks);
        Entry = Entry->Flink;
        if ((!Job->ActiveProcesses && !Job->RateLimited) ||
            (!(Job->LimitFlags & (JOB_OBJECT_LIMIT_PROCESS_TIME | JOB_OBJECT_LIMIT_JOB_TIME)) &&
             !Job->NotificationLimits.LimitFlags && !Job->CycleLimit && !Job->RateLimited &&
             !(Job->CpuLimits.ControlFlags & (JOB_OBJECT_CPU_RATE_CONTROL_HARD_CAP |
                                               JOB_OBJECT_CPU_RATE_CONTROL_MIN_MAX_RATE))) ||
            !ObReferenceObjectSafe(Job))
            continue;

        ExReleaseFastMutex(&PsJobListLock);
        if (Previous)
            ObDereferenceObject(Previous);
        PspEvaluateJobLimits(Job);
        if (Job->CycleLimit || Job->RateLimited ||
            (Job->CpuLimits.ControlFlags & (JOB_OBJECT_CPU_RATE_CONTROL_HARD_CAP |
                                            JOB_OBJECT_CPU_RATE_CONTROL_MIN_MAX_RATE)))
            RateTimer = TRUE;
        Previous = Job;
        ExAcquireFastMutex(&PsJobListLock);
        Entry = Job->JobLinks.Flink;
    }
    ExReleaseFastMutex(&PsJobListLock);
    if (Previous)
        ObDereferenceObject(Previous);
    InterlockedExchange(&PspJobWorkPending, 0);
    if (RateTimer)
    {
        DueTime.QuadPart = -(LONGLONG)KeMaximumIncrement;
        KeSetTimer(&PspRateTimer, DueTime, &PspRateDpc);
    }
}

VOID
NTAPI
PspCheckJobLimits(VOID)
{
    if (PspRateTimerReady && !IsListEmpty(&PsJobListHead) &&
        !InterlockedCompareExchange(&PspJobWorkPending, 1, 0))
        ExQueueWorkItem(&PspJobWork, DelayedWorkQueue);
}

/*!
 * Retrieves basic or extended limit information for a job object.
 *
 * @param[in] Job
 *     Pointer to the job object whose limit information is being queried.
 *
 * @param[in] Extended
 *     A boolean value indicating whether extended limit information is being
 *     requested or only basic limit information.
 *
 * @param[out] ExtendedLimit
 *     Pointer to a structure that will be filled with basic or extended limit
 *     information about the job.
 *
 * @return
 *     STATUS_SUCCESS on success.
 *     Otherwise, an appropriate NTSTATUS error code.
 */
static
NTSTATUS
PspQueryJobLimitInformation(
    _In_ PEJOB Job,
    _In_ BOOLEAN Extended,
    _Out_ PJOBOBJECT_EXTENDED_LIMIT_INFORMATION ExtendedLimit
)
{
    PKTHREAD CurrentThread = KeGetCurrentThread();

    /* Lock the job object */
    KeEnterGuardedRegionThread(CurrentThread);
    ExAcquireResourceSharedLite(&Job->JobLock, TRUE);

    RtlZeroMemory(ExtendedLimit, sizeof(*ExtendedLimit));
    /* Copy basic limit information */
    ExtendedLimit->BasicLimitInformation.LimitFlags = Job->LimitFlags;
    ExtendedLimit->BasicLimitInformation.MinimumWorkingSetSize = Job->MinimumWorkingSetSize;
    ExtendedLimit->BasicLimitInformation.MaximumWorkingSetSize = Job->MaximumWorkingSetSize;
    ExtendedLimit->BasicLimitInformation.ActiveProcessLimit = Job->ActiveProcessLimit;
    ExtendedLimit->BasicLimitInformation.PriorityClass = Job->PriorityClass;
    ExtendedLimit->BasicLimitInformation.SchedulingClass = Job->SchedulingClass;
    ExtendedLimit->BasicLimitInformation.Affinity = Job->Affinity;
    ExtendedLimit->BasicLimitInformation.PerProcessUserTimeLimit.QuadPart = Job->PerProcessUserTimeLimit.QuadPart;
    ExtendedLimit->BasicLimitInformation.PerJobUserTimeLimit.QuadPart = Job->PerJobUserTimeLimit.QuadPart;

    /* If extended limits are requested, include memory limits */
    if (Extended)
    {
        ExAcquirePushLockShared(&PspJobCommitLock);

        ExtendedLimit->ProcessMemoryLimit = (SIZE_T)Job->ProcessMemoryLimit << PAGE_SHIFT;
        ExtendedLimit->JobMemoryLimit = (SIZE_T)Job->JobMemoryLimit << PAGE_SHIFT;
        ExtendedLimit->PeakProcessMemoryUsed = (SIZE_T)Job->PeakProcessMemoryUsed << PAGE_SHIFT;
        ExtendedLimit->PeakJobMemoryUsed = (SIZE_T)Job->PeakJobMemoryUsed << PAGE_SHIFT;

        ExReleasePushLockShared(&PspJobCommitLock);

        /* Zero out IoInfo to avoid kernel memory leaks */
        RtlZeroMemory(&ExtendedLimit->IoInfo, sizeof(ExtendedLimit->IoInfo));
    }

    /* Release the job lock */
    ExReleaseResourceLite(&Job->JobLock);
    KeLeaveGuardedRegionThread(CurrentThread);

    return STATUS_SUCCESS;
}

/*!
 * Reports the commit of a job and the limit placed on it.
 *
 * @param[in] Job
 *     The job to report on.
 *
 * @param[out] MemoryInfo
 *     Receives the commit of the job's processes, its peak and the job memory limit, in bytes.
 */
VOID
NTAPI
PspQueryJobMemoryUsage(
    _In_ PEJOB Job,
    _Out_ PPROCESS_JOB_MEMORY_INFO MemoryInfo)
{
    PKTHREAD CurrentThread = KeGetCurrentThread();
    RtlZeroMemory(MemoryInfo, sizeof(*MemoryInfo));
    KeEnterGuardedRegionThread(CurrentThread);
    ExAcquirePushLockShared(&PspJobCommitLock);
    if (Job->LimitFlags & JOB_OBJECT_LIMIT_JOB_MEMORY)
        MemoryInfo->PrivateCommitLimit = (ULONGLONG)Job->JobMemoryLimit << PAGE_SHIFT;
    MemoryInfo->PrivateCommitUsage = (ULONGLONG)Job->CurrentJobMemoryUsed << PAGE_SHIFT;
    MemoryInfo->PeakPrivateCommitUsage = (ULONGLONG)Job->PeakJobMemoryUsed << PAGE_SHIFT;
    ExReleasePushLockShared(&PspJobCommitLock);
    KeLeaveGuardedRegionThread(CurrentThread);
}

/*!
 * Callback function used to collect the process IDs for all active processes
 * in a job object.
 *
 * @param[in] Process
 *     A pointer to the process whose ID is being added to the process list.
 *
 * @param[in, out] Context
 *     A pointer to the context structure that tracks the process ID collection.
 *     This context holds the list of process IDs, the length of the buffer,
 *     and the status of the collection operation.
 *
 * @return
 *     STATUS_SUCCESS on successful collection of the process ID.
 *     Otherwise, an appropriate NTSTATUS error code if the buffer is
 *     insufficient or another error occurs.
 */
static
NTSTATUS
NTAPI
PspQueryJobProcessIdListCallback(
    _In_ PEPROCESS Process,
    _Inout_ PVOID Context
)
{
    PPSP_QUERY_JOB_PROCESS_ID_CONTEXT QueryContext = (PPSP_QUERY_JOB_PROCESS_ID_CONTEXT)Context;

    /* Skip processes that are not really active */
    if (FlagOn(Process->JobStatus, PSP_JOB_NOT_REALLY_ACTIVE))
    {
        /* Continue to the next process */
        return STATUS_SUCCESS;
    }

    /* An active process may be linked before its process identifier has been
       assigned - such a process is not representable in this information class */
    if (Process->UniqueProcessId == NULL)
    {
        ASSERT(QueryContext->ProcessIdList->NumberOfAssignedProcesses != 0);

        QueryContext->ProcessIdList->NumberOfAssignedProcesses--;

        return STATUS_SUCCESS;
    }

    if (QueryContext->RemainingLength < sizeof(ULONG_PTR))
    {
        return STATUS_BUFFER_OVERFLOW;
    }

    *QueryContext->NextProcessId++ = (ULONG_PTR)Process->UniqueProcessId;

    QueryContext->RemainingLength -= sizeof(ULONG_PTR);

    QueryContext->ProcessIdList->NumberOfProcessIdsInList++;

    return STATUS_SUCCESS;
}

/*!
 * Collects a list of process IDs for all processes associated with a job.
 *
 * @param[in] Job
 *     Pointer to the job object whose process IDs are being queried.
 *
 * @param[out] ProcIdList
 *     Pointer to a structure that will be filled with the list of process IDs
 *     and information about the number of assigned and returned process IDs.
 *
 * @param[in] JobInformationLength
 *     Specifies the size, in bytes, of the buffer that will receive the process
 *     ID list.
 *
 * @param[out] ReturnRequiredLength
 *     Pointer to a variable that receives the size, in bytes, of the
 *     information written to the buffer. If there is a buffer overflow, the
 *     required size is returned.
 *
 * @return
 *     STATUS_SUCCESS on success.
 *     STATUS_BUFFER_OVERFLOW if the buffer is too small to hold all IDs.
 *     Otherwise, an appropriate NTSTATUS error code.
 */
static
NTSTATUS
PspQueryJobProcessIdList(
    _In_ PEJOB Job,
    _Out_writes_bytes_(JobInformationLength) PJOBOBJECT_BASIC_PROCESS_ID_LIST ProcIdList,
    _In_ ULONG JobInformationLength,
    _Out_ PULONG ReturnRequiredLength
)
{
    NTSTATUS Status;
    PSP_QUERY_JOB_PROCESS_ID_CONTEXT QueryContext;

    /* Check if the buffer provided is large enough to hold at least the
       fixed portion of JOBOBJECT_BASIC_PROCESS_ID_LIST */
    if (JobInformationLength < sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST))
    {
        return STATUS_INFO_LENGTH_MISMATCH;
    }

    QueryContext.ProcessIdList = ProcIdList;
    QueryContext.NextProcessId = &ProcIdList->ProcessIdList[0];
    QueryContext.RemainingLength = JobInformationLength - FIELD_OFFSET(JOBOBJECT_BASIC_PROCESS_ID_LIST,
                                                                       ProcessIdList);

    Status = STATUS_SUCCESS;

    ExEnterCriticalRegionAndAcquireResourceShared(&Job->JobLock);

    _SEH2_TRY
    {
        ProcIdList->NumberOfAssignedProcesses = Job->ActiveProcesses;
        ProcIdList->NumberOfProcessIdsInList = 0;

        Status = PspEnumerateProcessesInJobLocked(Job,
                                                  PspQueryJobProcessIdListCallback,
                                                  &QueryContext);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    ExReleaseResourceAndLeaveCriticalRegion(&Job->JobLock);

    if (NT_SUCCESS(Status) || Status == STATUS_BUFFER_OVERFLOW)
    {
        /* Report the bytes actually written */
        *ReturnRequiredLength = (ULONG)(JobInformationLength - QueryContext.RemainingLength);
    }
    else
    {
        *ReturnRequiredLength = 0;
    }

    return Status;
}

/*
 * @implemented
 */
PVOID
NTAPI
PsGetJobLock(PEJOB Job)
{
    ASSERT(Job);
    return (PVOID)&Job->JobLock;
}

/*
 * @implemented
 */
ULONG
NTAPI
PsGetJobSessionId(PEJOB Job)
{
    ASSERT(Job);
    return Job->SessionId;
}

/*
 * @implemented
 */
ULONG
NTAPI
PsGetJobUIRestrictionsClass(PEJOB Job)
{
    ASSERT(Job);
    return Job->UIRestrictionsClass;
}

/*
 * @implemented
 */
VOID
NTAPI
PsSetJobUIRestrictionsClass(
    PEJOB Job,
    ULONG UIRestrictionsClass
)
{
    ASSERT(Job);
    (void)InterlockedExchangeUL(&Job->UIRestrictionsClass, UIRestrictionsClass);
}

/*!
 * Invokes the win32k job callout, if win32k has registered one.
 *
 * @param[in] Job
 *     A pointer to the job object the callout applies to.
 *
 * @param[in] CalloutType
 *     The operation win32k is being asked to perform.
 *
 * @param[in, optional] Data
 *     Class specific data. For PsW32JobCalloutSetInformation this is the new
 *     UI restrictions class, for PsW32JobCalloutAddProcess the W32PROCESS of
 *     the process being added to the job.
 *
 * @returns
 *     The status returned by win32k, or STATUS_SUCCESS when no callout has
 *     been registered (i.e. the win32 subsystem is not loaded yet).
 *
 * @remarks
 *     Win32k lives in session space, so the callout runs attached to the session
 *     of the job. A job whose session is gone has nothing left in win32k.
 */
NTSTATUS
NTAPI
PspInvokeW32JobCallout(
    _In_ PEJOB Job,
    _In_ PSW32JOBCALLOUTTYPE CalloutType,
    _In_opt_ PVOID Data
)
{
    WIN32_JOBCALLOUT_PARAMETERS Parameters;
    PVOID SessionEntry = NULL;
    KAPC_STATE ApcState;
    NTSTATUS Status;

    /* Nothing to do if win32k has not registered a callout */
    if (PspW32JobCallout == NULL)
    {
        return STATUS_SUCCESS;
    }

    Parameters.Job = Job;
    Parameters.CalloutType = CalloutType;
    Parameters.Data = Data;

    if (!PsGetCurrentProcess()->ProcessInSession ||
        (PsGetCurrentProcessSessionId() != Job->SessionId))
    {
        SessionEntry = MmGetSessionById(Job->SessionId);
        if (SessionEntry == NULL)
            return STATUS_SUCCESS;

        Status = MmAttachSession(SessionEntry, &ApcState);
        if (!NT_SUCCESS(Status))
        {
            MmQuitNextSession(SessionEntry);
            return Status;
        }
    }

    Status = PspW32JobCallout(&Parameters);

    if (SessionEntry != NULL)
    {
        MmDetachSession(SessionEntry, &ApcState);
        MmQuitNextSession(SessionEntry);
    }

    return Status;
}

/*!
 * Applies a new basic UI restrictions class to a job object.
 *
 * @param[in] Job
 *     A pointer to the job object being modified.
 *
 * @param[in] UIRestrictionsClass
 *     The new set of JOB_OBJECT_UILIMIT_* flags.
 *
 * @returns
 *     STATUS_SUCCESS if the restrictions were applied.
 *     STATUS_INVALID_PARAMETER if unknown restriction flags were given.
 *     An appropriate NTSTATUS error code otherwise.
 *
 * @remarks
 *     The restrictions are only stored once win32k has accepted them, as it
 *     may fail to allocate the per-job state it needs to enforce them.
 */
static
NTSTATUS
PspSetJobUIRestrictions(
    _In_ PEJOB Job,
    _In_ ULONG UIRestrictionsClass
)
{
    NTSTATUS Status = STATUS_SUCCESS;

    /* Reject restrictions we do not know about */
    if (UIRestrictionsClass & ~JOB_OBJECT_UILIMIT_ALL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    ExEnterCriticalRegionAndAcquireResourceExclusive(&Job->JobLock);

    if (UIRestrictionsClass && !Job->UIRestrictionsClass)
    {
        PEJOB Parent = Job->ParentJob;

        while (Parent && !Parent->UIRestrictionsClass)
            Parent = Parent->ParentJob;
        if (Parent || Job->RestrictedDescendants)
        {
            ExReleaseResourceAndLeaveCriticalRegion(&Job->JobLock);
            return STATUS_NOT_SUPPORTED;
        }
    }

    if (FlagOn(UIRestrictionsClass, JOB_OBJECT_UILIMIT_GLOBALATOMS) && !Job->JobAtomTable)
    {
        PRTL_ATOM_TABLE Table = NULL;

        Status = RtlCreateAtomTable(37, &Table);
        if (!NT_SUCCESS(Status))
        {
            ExReleaseResourceAndLeaveCriticalRegion(&Job->JobLock);
            return Status;
        }
        Job->JobAtomTable = Table;
    }

    /* Only bother win32k if something actually changes */
    if (Job->UIRestrictionsClass != UIRestrictionsClass)
    {
        Status = PspInvokeW32JobCallout(Job,
                                        PsW32JobCalloutSetInformation,
                                        UlongToPtr(UIRestrictionsClass));
        if (NT_SUCCESS(Status))
        {
            PEJOB Parent;
            LONG Change = (UIRestrictionsClass != 0) - (Job->UIRestrictionsClass != 0);

            for (Parent = Job->ParentJob; Parent; Parent = Parent->ParentJob)
                InterlockedExchangeAdd(&Parent->RestrictedDescendants, Change);
            Job->UIRestrictionsClass = UIRestrictionsClass;
        }
    }

    ExReleaseResourceAndLeaveCriticalRegion(&Job->JobLock);

    return Status;
}

/*!
 * Creates a job object.
 *
 * @param[out] JobHandle
 *     A pointer to a handle that will receive the handle of the created job object.
 *
 * @param[in] DesiredAccess
 *     Specifies the desired access rights for the job object.
 *
 * @param[in, optional] ObjectAttributes
 *     An optional pointer to an object attributes block
 *
 * @returns
 *     STATUS_SUCCESS if the job object is successfully created.
 *     An appropriate NTSTATUS error code otherwise.
 */
NTSTATUS
NTAPI
NtCreateJobObject(
    _Out_ PHANDLE JobHandle,
    _In_ ACCESS_MASK DesiredAccess,
    _In_opt_ POBJECT_ATTRIBUTES ObjectAttributes
)
{
    HANDLE Handle;
    PEJOB Job;
    KPROCESSOR_MODE PreviousMode;
    PEPROCESS CurrentProcess;
    NTSTATUS Status;

    PAGED_CODE();

    PreviousMode = ExGetPreviousMode();
    CurrentProcess = PsGetCurrentProcess();

    /* Check for valid buffers */
    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForWriteHandle(JobHandle);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            return _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    /* Create the job object */
    Status = ObCreateObject(PreviousMode,
                            PsJobType,
                            ObjectAttributes,
                            PreviousMode,
                            NULL,
                            sizeof(EJOB),
                            0,
                            0,
                            (PVOID *)&Job);

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to create job object, Status 0x%08lx\n", Status);
        return Status;
    }

    /* Initialize the job object */

    RtlZeroMemory(Job, sizeof(*Job));

    Job->CompletionFilter = 0x3FFE;
    Job->JobId = InterlockedExchangeAdd(&PspNextJobId, 4) + 4;
    Job->IoPriorityLimit = 5;
    Job->PagePriorityLimit = 8;
    Job->FreezeTime = TRUE;
    InitializeListHead(&Job->JobSetLinks);
    InitializeListHead(&Job->ProcessListHead);

    /* Make sure that early destruction doesn't attempt to remove
       the object from the list before it even gets added */
    InitializeListHead(&Job->JobLinks);

    /* Inherit the session ID from the caller */
    Job->SessionId = PsGetProcessSessionId(CurrentProcess);

    /* Initialize the job lock */
    (VOID)ExInitializeResource(&Job->JobLock);

    /* Initialize the event object within the job */
    KeInitializeEvent(&Job->Event, NotificationEvent, FALSE);

    /* Set the scheduling class */
    Job->SchedulingClass = PSP_JOB_SCHEDULING_CLASS_DEFAULT;

    /* Link the object into the global job list */
    ExAcquireFastMutex(&PsJobListLock);
    InsertTailList(&PsJobListHead, &Job->JobLinks);
    ExReleaseFastMutex(&PsJobListLock);

    Status = ExUuidCreate(&Job->ContainerId);
    if (!NT_SUCCESS(Status))
    {
        LARGE_INTEGER Time;

        KeQuerySystemTime(&Time);
        RtlCopyMemory(&Job->ContainerId, &Time, sizeof(Time));
        Job->ContainerId.Data1 = Job->JobId;
        Job->ContainerId.Data3 = (Job->ContainerId.Data3 & 0xfff) | 0x1000;
        Job->ContainerId.Data4[0] = 0x80;
    }

    /* Insert the job object into the object table  */
    Status = ObInsertObject(Job,
                            NULL,
                            DesiredAccess,
                            0,
                            NULL,
                            &Handle);

    if (NT_SUCCESS(Status))
    {
        /* Pass the handle back to the caller */
        _SEH2_TRY
        {
            *JobHandle = Handle;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
            ObCloseHandle(Handle, PreviousMode);
        }
        _SEH2_END;
    }

    return Status;
}

NTSTATUS
NTAPI
NtCreateJobSet(
    _In_ ULONG NumJob,
    _In_reads_(NumJob) PJOB_SET_ARRAY UserJobSet,
    _In_ ULONG Flags)
{
    return STATUS_NOT_SUPPORTED;
}

/*!
 * Opens a handle to an existing job object.
 *
 * @param JobHandle
 *     A pointer to a handle that will receive the handle of the created job
 *     object.
 *
 * @param DesiredAccess
 *     Specifies the desired access rights for the job object.
 *
 * @param ObjectAttributes
 *     Pointer to the OBJECT_ATTRIBUTES structure specifying the object name and
 *     attributes.
 *
 * @returns
 *     STATUS_SUCCESS if the job object is successfully created.
 *     An appropriate NTSTATUS error code otherwise.
 */
NTSTATUS
NTAPI
NtOpenJobObject(
    _Out_ PHANDLE JobHandle,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ POBJECT_ATTRIBUTES ObjectAttributes
)
{
    KPROCESSOR_MODE PreviousMode;
    HANDLE Handle;
    NTSTATUS Status;

    PAGED_CODE();

    PreviousMode = ExGetPreviousMode();

    /* Check for valid buffers */
    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForWriteHandle(JobHandle);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    Status = ObOpenObjectByName(ObjectAttributes,
                                PsJobType,
                                PreviousMode,
                                NULL,
                                DesiredAccess,
                                NULL,
                                &Handle);
    if (NT_SUCCESS(Status))
    {
        _SEH2_TRY
        {
            *JobHandle = Handle;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
            ObCloseHandle(Handle, PreviousMode);
        }
        _SEH2_END;
    }

    return Status;
}

/*!
 * Assigns a process to a job object.
 *
 * @param[in] JobHandle
 *     Handle to the job object.
 *
 * @param[in] ProcessHandle
 *     Handle to the process to be assigned.
 *
 * @returns
 *     STATUS_SUCCESS if the process is successfully assigned to the job.
 *     An appropriate NTSTATUS error code otherwise.
 */
NTSTATUS
NTAPI
NtAssignProcessToJobObject(
    _In_ HANDLE JobHandle,
    _In_ HANDLE ProcessHandle
)
{
    PEPROCESS Process;
    PEJOB Job;
    KPROCESSOR_MODE PreviousMode;
    ULONG SessionId;
    NTSTATUS Status;

    PAGED_CODE();

    PreviousMode = ExGetPreviousMode();

    /* Reference the job. JOB_OBJECT_ASSIGN_PROCESS rights are required
       for assignment */
    Status = ObReferenceObjectByHandle(JobHandle,
                                       JOB_OBJECT_ASSIGN_PROCESS,
                                       PsJobType,
                                       PreviousMode,
                                       (PVOID *)&Job,
                                       NULL);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    /* Reference the process. The handle must have the PROCESS_SET_QUOTA and 
       PROCESS_TERMINATE access rights. */
    Status = ObReferenceObjectByHandle(ProcessHandle,
                                       PROCESS_SET_QUOTA | PROCESS_TERMINATE,
                                       PsProcessType,
                                       PreviousMode,
                                       (PVOID *)&Process,
                                       NULL);
    if (!NT_SUCCESS(Status))
    {
        ObDereferenceObject(Job);
        return Status;
    }

    /* Get the session ID - it must match the process and the job creator */
    SessionId = PsGetProcessSessionId(Process);

    if (SessionId != Job->SessionId)
    {
        ObDereferenceObject(Job);
        ObDereferenceObject(Process);
        return STATUS_ACCESS_DENIED;
    }

    Status = PspAssignProcessToJob(Process, Job);

    ObDereferenceObject(Job);
    ObDereferenceObject(Process);

    return Status;
}

/*!
 * Determines if a specified process is associated with a specified or any job.
 *
 * @param[in] ProcessHandle
 *     A handle to the process being queried.
 *
 * @param[in, optional] JobHandle
 *     An optional handle to the job object being compared. If NULL,
 *     the function checks if the process is associated with any job.
 *
 * @returns
 *     STATUS_PROCESS_IN_JOB if the process is in the job or any job (when
 *     JobHandle is NULL).
 *     STATUS_PROCESS_NOT_IN_JOB if the process is not in the job or any job.
 *     Otherwise, an appropriate NTSTATUS error code.
 */
NTSTATUS
NTAPI
NtIsProcessInJob(
    _In_ HANDLE ProcessHandle,
    _In_opt_ HANDLE JobHandle
)
{
    KPROCESSOR_MODE PreviousMode;
    PEPROCESS Process;
    PEJOB JobObjectFromHandle;
    NTSTATUS Status;

    PreviousMode = ExGetPreviousMode();

    PAGED_CODE();

    /* Check if the process handle is the current process */
    if (ProcessHandle == NtCurrentProcess())
    {
        /* If so, directly use the current process object */
        Process = PsGetCurrentProcess();
    }
    else
    {
        Status = ObReferenceObjectByHandle(ProcessHandle,
                                           PROCESS_QUERY_LIMITED_INFORMATION,
                                           PsProcessType,
                                           PreviousMode,
                                           (PVOID *)&Process,
                                           NULL);
        if (Status == STATUS_ACCESS_DENIED)
        {
            Status = ObReferenceObjectByHandle(ProcessHandle,
                                               PROCESS_QUERY_INFORMATION,
                                               PsProcessType,
                                               PreviousMode,
                                               (PVOID *)&Process,
                                               NULL);
        }
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (!JobHandle)
        Status = Process->Job ? STATUS_PROCESS_IN_JOB : STATUS_PROCESS_NOT_IN_JOB;
    else
    {
        Status = ObReferenceObjectByHandle(JobHandle,
                                           JOB_OBJECT_QUERY,
                                           PsJobType,
                                           PreviousMode,
                                           (PVOID *)&JobObjectFromHandle,
                                           NULL);
        if (NT_SUCCESS(Status))
        {
            Status = PspJobContains(JobObjectFromHandle, Process->Job) ?
                     STATUS_PROCESS_IN_JOB : STATUS_PROCESS_NOT_IN_JOB;
            ObDereferenceObject(JobObjectFromHandle);
        }
    }

    /* Dereference the process object if it was referenced */
    if (ProcessHandle != NtCurrentProcess())
    {
        ObDereferenceObject(Process);
    }

    return Status;
}

/*!
 * Terminates all processes currently associated with the specified job object.
 *
 * @param[in] JobHandle
 *     A handle to the job object to be terminated.
 *
 * @param[in] ExitStatus
 *     The exit status to be used for all terminated processes.
 *
 * @returns
 *     STATUS_SUCCESS if the job object was successfully terminated.
 *     Otherwise, an appropriate NTSTATUS error code.
 */
NTSTATUS
NTAPI
NtTerminateJobObject(
    _In_ HANDLE JobHandle,
    _In_ NTSTATUS ExitStatus
)
{
    KPROCESSOR_MODE PreviousMode;
    PEJOB Job;
    NTSTATUS Status;

    PAGED_CODE();

    PreviousMode = ExGetPreviousMode();

    Status = ObReferenceObjectByHandle(JobHandle,
                                       JOB_OBJECT_TERMINATE,
                                       PsJobType,
                                       PreviousMode,
                                       (PVOID *)&Job,
                                       NULL);
    if (NT_SUCCESS(Status))
    {
        Status = PspTerminateJobObject(Job, ExitStatus);
        ObDereferenceObject(Job);
    }

    return Status;
}

/*!
 * Retrieves information about a job object based on the requested information
 * class.
 *
 * @param[in, optional] JobHandle
 *     Handle to the job object for which information is being queried. The
 *     handle must have the JOB_OBJECT_QUERY access right. If NULL, the current
 *     process' job is used.
 *
 * @param[in] JobInformationClass
 *     Specifies the type of information to query.
 *
 * @param[out] JobInformation
 *     Pointer to a buffer that receives the requested job object information.
 *
 * @param[in] JobInformationLength
 *     Specifies the size, in bytes, of the JobInformation buffer.
 *
 * @param[out, optional] ReturnLength
 *     Pointer to a variable that receives the size, in bytes, of the
 *     information written to the JobInformation buffer. Specify NULL to not
 *     receive this information.
 *
 * @return
 *     STATUS_SUCCESS on success.
 *     Otherwise, an appropriate NTSTATUS error code.
 *
 * @remarks
 *     Not fully implemented. The function currently does not support all
 *     information classes.
 */
NTSTATUS
NTAPI
NtQueryInformationJobObject(
    _In_opt_ HANDLE JobHandle,
    _In_ JOBOBJECTINFOCLASS JobInformationClass,
    _Out_writes_bytes_(JobInformationLength) PVOID JobInformation,
    _In_ ULONG JobInformationLength,
    _Out_opt_ PULONG ReturnLength
)
{
    PEJOB Job;
    NTSTATUS Status = STATUS_SUCCESS;
    BOOLEAN NoOutput;
    union
    {
        struct
        {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits;
            SIZE_T TotalMemoryLimit;
        } Extended;
        struct
        {
            GUID Container;
            GUID Telemetry;
            ULONG Id;
        } Identity;
        ULONG Words[156];
        ULONGLONG Values[78];
    } Output;
    PVOID JobInfoBuffer = &Output;
    ULONG Scalar;
    JOBOBJECT_NOTIFICATION_LIMIT_INFORMATION_2 Limits;
    JOBOBJECT_LIMIT_VIOLATION_INFORMATION_2 Violation;
    JOBOBJECT_CPU_RATE_CONTROL_INFORMATION Cpu;
    GROUP_AFFINITY Group = {0};
    PKTHREAD CurrentThread;
    KPROCESSOR_MODE PreviousMode;
    JOBOBJECT_BASIC_AND_IO_ACCOUNTING_INFORMATION BasicAndIo;
    JOBOBJECT_BASIC_UI_RESTRICTIONS UiRestrictions;
    ULONG RequiredLength, RequiredAlign, ReturnRequiredLength;

    PAGED_CODE();

    CurrentThread  = KeGetCurrentThread();

    /* Validate that JobInformationClass is in the expected range */
    if (JobInformationClass >= MaxJobObjectInfoClass ||
        JobInformationClass < JobObjectBasicAccountingInformation)
    {
        return STATUS_INVALID_INFO_CLASS;
    }

    /* Determine the required length and alignment for the class */
    RequiredLength = PspJobInfoLengths[JobInformationClass];
    RequiredAlign = PspJobInformationAlignment(JobInformationClass);
    ReturnRequiredLength = RequiredLength;

    if (!PspValidJobInfoSize(JobInformationClass, JobInformationLength, FALSE))
        return STATUS_INFO_LENGTH_MISMATCH;

    if (JobInformationClass == JobObjectSecurityLimitInformation)
        ReturnRequiredLength = JobInformationLength;
    if (JobInformationClass != JobObjectBasicProcessIdList &&
        JobInformationClass != JobObjectSecurityLimitInformation &&
        JobInformationClass != JobObjectGroupInformation &&
        JobInformationClass != JobObjectGroupInformationEx &&
        JobInformationClass != JobObjectSiloRootDirectory &&
        JobInformationClass != JobObjectIoRateControlInformation)
        ReturnRequiredLength = RequiredLength = JobInformationLength;

    PreviousMode = ExGetPreviousMode();

    /* If the request is coming from user mode, probe the user buffer */
    if (PreviousMode != KernelMode)
    {
        ASSERT(RequiredAlign == 1 ||
               RequiredAlign == 2 ||
               RequiredAlign == 4 ||
               RequiredAlign == 8 ||
               RequiredAlign == 16);

        _SEH2_TRY
        {
            /* Probe the buffer */
            if (JobInformation != NULL)
            {
                ProbeForWrite(JobInformation, JobInformationLength, RequiredAlign);
            }

            /* Probe the return length if required */
            if (ReturnLength != NULL)
            {
                ProbeForWriteUlong(ReturnLength);
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    /* If a job handle was provided, use it */
    if (JobHandle != NULL)
    {
        Status = ObReferenceObjectByHandle(JobHandle,
                                           JOB_OBJECT_QUERY,
                                           PsJobType,
                                           PreviousMode,
                                           (PVOID *)&Job,
                                           NULL);
        if (!NT_SUCCESS(Status))
        {
            return Status;
        }
    }
    /* Otherwise, get our current process' job, if any */
    else
    {
        PEPROCESS CurrentProcess;

        CurrentProcess = (PEPROCESS)CurrentThread->ApcState.Process;
        Job = CurrentProcess->Job;
        if (Job == NULL)
        {
            return STATUS_ACCESS_DENIED;
        }

        ObReferenceObject(Job);
    }

    RtlZeroMemory(&Output, sizeof(Output));
    NoOutput = FALSE;

    switch (JobInformationClass)
    {
    case JobObjectBasicAccountingInformation:
    case JobObjectBasicAndIoAccountingInformation:
    {
        Status = PspQueryJobBasicAccountingInfo(Job, &BasicAndIo);
        JobInfoBuffer = &BasicAndIo;
        break;
    }
    case JobObjectBasicLimitInformation:
    case JobObjectExtendedLimitInformation:
    {
        Status = PspQueryJobLimitInformation(Job,
                                             JobInformationClass == JobObjectExtendedLimitInformation,
                                             &Output.Extended.Limits);
        Output.Extended.TotalMemoryLimit = Job->TotalMemoryLimit << PAGE_SHIFT;
        break;
    }
    case JobObjectBasicProcessIdList:
    {
        Status = PspQueryJobProcessIdList(Job,
                                          (PJOBOBJECT_BASIC_PROCESS_ID_LIST)JobInformation,
                                          JobInformationLength,
                                          &ReturnRequiredLength);

        /* No need to copy data as it's directly filled in the helper */
        NoOutput = TRUE;
        break;
    }
    case JobObjectBasicUIRestrictions:
    {
        UiRestrictions.UIRestrictionsClass = Job->UIRestrictionsClass;
        JobInfoBuffer = &UiRestrictions;
        break;
    }
    case JobObjectSecurityLimitInformation:
        break;
    case JobObjectGroupInformation:
    case JobObjectGroupInformationEx:
        if (JobInformationLength % RequiredLength)
        {
            ReturnRequiredLength = JobInformationLength;
            Status = STATUS_INVALID_PARAMETER;
            break;
        }
        if (JobInformationClass == JobObjectGroupInformation && !(Job->LimitFlags & JOB_OBJECT_LIMIT_AFFINITY))
            ReturnRequiredLength = RequiredLength = 0;
        if (JobInformationLength < RequiredLength)
            Status = STATUS_BUFFER_TOO_SMALL;
        Group.Mask = (Job->LimitFlags & JOB_OBJECT_LIMIT_AFFINITY) ? Job->Affinity : KeActiveProcessors;
        JobInfoBuffer = JobInformationClass == JobObjectGroupInformation ?
                        (PVOID)&Group.Group : (PVOID)&Group;
        break;
    case JobObjectMemoryUsageInformation:
        KeEnterCriticalRegion();
        ExAcquirePushLockShared(&PspJobCommitLock);
        Output.Values[0] = (ULONGLONG)Job->CurrentJobMemoryUsed << PAGE_SHIFT;
        Output.Values[1] = (ULONGLONG)Job->PeakJobMemoryUsed << PAGE_SHIFT;
        Output.Values[2] = (ULONGLONG)Job->SharedPages << PAGE_SHIFT;
        ExReleasePushLockShared(&PspJobCommitLock);
        KeLeaveCriticalRegion();
        break;
    case JobObjectNotificationLimitInformation:
    case JobObjectNotificationLimitInformation2:
    case JobObjectLimitViolationInformation:
    case JobObjectLimitViolationInformation2:
    case JobObjectCpuRateControlInformation:
        ExEnterCriticalRegionAndAcquireResourceShared(&Job->JobLock);
        Limits = Job->NotificationLimits;
        Cpu = Job->CpuLimits;
        ExReleaseResourceAndLeaveCriticalRegion(&Job->JobLock);

        if (JobInformationClass == JobObjectCpuRateControlInformation)
            JobInfoBuffer = &Cpu;
        else if (JobInformationClass == JobObjectNotificationLimitInformation ||
                 JobInformationClass == JobObjectNotificationLimitInformation2)
        {
            if (JobInformationClass == JobObjectNotificationLimitInformation2)
                JobInfoBuffer = &Limits;
            else
            {
                RtlCopyMemory(&Output, &Limits, 3 * sizeof(ULONGLONG));
                if (RequiredLength == 56)
                {
                    Output.Values[3] = Limits.JobLowMemoryLimit;
                    Output.Values[4] = Limits.JobHighMemoryLimit;
                    Output.Words[10] = Limits.RateControlTolerance;
                    Output.Words[11] = Limits.RateControlToleranceInterval;
                    Output.Words[12] = Limits.LimitFlags & ~(JOB_OBJECT_LIMIT_IO_RATE_CONTROL |
                                                            JOB_OBJECT_LIMIT_NET_RATE_CONTROL);
                }
                else
                {
                    Output.Values[3] = Limits.JobHighMemoryLimit;
                    Output.Words[8] = Limits.RateControlTolerance;
                    Output.Words[9] = Limits.RateControlToleranceInterval;
                    Output.Words[10] = Limits.LimitFlags & (JOB_OBJECT_LIMIT_JOB_READ_BYTES |
                                       JOB_OBJECT_LIMIT_JOB_WRITE_BYTES | JOB_OBJECT_LIMIT_JOB_TIME |
                                       JOB_OBJECT_LIMIT_JOB_MEMORY | JOB_OBJECT_LIMIT_RATE_CONTROL);
                }
            }
        }
        else
        {
            RtlZeroMemory(&Violation, sizeof(Violation));
            PspQueryJobBasicAccountingInfo(Job, &BasicAndIo);
            Violation.LimitFlags = Limits.LimitFlags;
            Violation.ViolationLimitFlags = InterlockedExchangeUL(&Job->ViolationFlags, 0);
            Violation.IoReadBytes = BasicAndIo.IoInfo.ReadTransferCount;
            Violation.IoWriteBytes = BasicAndIo.IoInfo.WriteTransferCount;
            Violation.PerJobUserTime = BasicAndIo.BasicInfo.TotalUserTime;
            Violation.JobMemory = (ULONGLONG)Job->CurrentJobMemoryUsed << PAGE_SHIFT;
            if (Limits.LimitFlags & JOB_OBJECT_LIMIT_JOB_MEMORY_TOTAL)
                Violation.JobMemory += (ULONGLONG)Job->SharedPages << PAGE_SHIFT;
            Violation.IoReadBytesLimit = Limits.IoReadBytesLimit;
            Violation.IoWriteBytesLimit = Limits.IoWriteBytesLimit;
            Violation.PerJobUserTimeLimit = Limits.PerJobUserTimeLimit;
            Violation.JobHighMemoryLimit = Limits.JobHighMemoryLimit;
            Violation.JobLowMemoryLimit = Limits.JobLowMemoryLimit;
            Violation.RateControlToleranceLimit = Limits.RateControlTolerance;
            Violation.IoRateControlToleranceLimit = Limits.IoRateControlTolerance;
            Violation.NetRateControlToleranceLimit = Limits.NetRateControlTolerance;
            if (JobInformationClass == JobObjectLimitViolationInformation2)
                JobInfoBuffer = &Violation;
            else
            {
                Violation.LimitFlags &= ~(JOB_OBJECT_LIMIT_IO_RATE_CONTROL | JOB_OBJECT_LIMIT_NET_RATE_CONTROL);
                if (RequiredLength == 80)
                    Violation.LimitFlags &= ~(JOB_OBJECT_LIMIT_JOB_MEMORY_LOW | JOB_OBJECT_LIMIT_JOB_MEMORY_TOTAL);
                Violation.ViolationLimitFlags &= Violation.LimitFlags;
                RtlCopyMemory(&Output, &Violation, 80);
                if (RequiredLength == 88)
                {
                    Output.Values[8] = Violation.JobLowMemoryLimit;
                    Output.Values[9] = Violation.JobHighMemoryLimit;
                    Output.Words[20] = Violation.RateControlTolerance;
                    Output.Words[21] = Violation.RateControlToleranceLimit;
                }
            }
        }
        break;
    case JobObjectEndOfJobTimeInformation:
    case JobObjectJobSetInformation:
    case JobObjectCompletionFilter:
        if (JobInformationClass == JobObjectCompletionFilter)
            Scalar = Job->CompletionFilter;
        else if (JobInformationClass == JobObjectJobSetInformation)
            Scalar = Job->MemberLevel;
        else
            Scalar = Job->EndOfJobTimeAction;
        JobInfoBuffer = &Scalar;
        break;
    case JobObjectSharedCommit:
        Output.Values[0] = Job->SharedPages;
        break;
    case JobObjectCompletionCounter:
    case JobObjectInterferenceInformation:
    case JobObjectMemoryPartitionInformation:
    case JobObjectNetworkAccountingInformation:
        break;
    case JobObjectExtendedAccountingInformation:
        ExEnterCriticalRegionAndAcquireResourceShared(&Job->JobLock);
        PspQueryJobBasicAccountingInfo(Job, &BasicAndIo);
        RtlCopyMemory(&Output, &BasicAndIo, sizeof(BasicAndIo));
        Output.Values[18] = PspReadJobCycles(Job);
        ExReleaseResourceAndLeaveCriticalRegion(&Job->JobLock);
        break;
    case JobObjectFreezeInformation:
        ExEnterCriticalRegionAndAcquireResourceShared(&Job->JobLock);
        Output.Words[0] = Job->FreezeTime ? 15 : 7;
        Output.Words[1] = Job->Frozen | (Job->SwapRequested << 8);
        Output.Words[2] = Job->WakeFilter[0];
        Output.Words[3] = Job->WakeFilter[1];
        ExReleaseResourceAndLeaveCriticalRegion(&Job->JobLock);
        break;
    case JobObjectWakeInformation:
        RtlCopyMemory(&Output, &Job->ContainerId, sizeof(ULONGLONG));
        break;
    case JobObjectBackgroundInformation:
        Output.Words[0] = Job->Background;
        break;
    case JobObjectContainerId:
    case JobObjectContainerTelemetryId:
        ExEnterCriticalRegionAndAcquireResourceShared(&Job->JobLock);
        Output.Identity.Container = JobInformationClass == JobObjectContainerId ?
                                    Job->ContainerId : Job->TelemetryId;
        Output.Identity.Telemetry = Job->TelemetryId;
        Output.Identity.Id = Job->JobId;
        ExReleaseResourceAndLeaveCriticalRegion(&Job->JobLock);
        break;
    case JobObjectIoRateControlInformation:
        Status = STATUS_NOT_IMPLEMENTED;
        break;
    case JobObjectNetRateControlInformation:
        ExEnterCriticalRegionAndAcquireResourceShared(&Job->JobLock);
        Output.Values[0] = Job->NetworkBandwidth;
        Output.Words[2] = Job->NetworkFlags;
        Output.Words[3] = Job->DscpTag;
        ExReleaseResourceAndLeaveCriticalRegion(&Job->JobLock);
        break;
    case JobObjectSiloBasicInformation:
        if (!Job->AppSilo)
            Status = STATUS_JOB_NO_CONTAINER;
        else
        {
            PEJOB Parent = Job->ParentJob;

            while (Parent && !Parent->AppSilo)
                Parent = Parent->ParentJob;
            Output.Words[0] = Job->JobId;
            Output.Words[1] = Parent ? Parent->JobId : 0;
            Output.Words[2] = Job->ActiveProcesses;
        }
        break;
    case JobObjectSiloRootDirectory:
    {
        PEJOB Parent = Job;

        while (Parent && !Parent->AppSilo)
            Parent = Parent->ParentJob;
        ReturnRequiredLength = JobInformationLength;
        Status = Parent ? STATUS_NOT_FOUND : STATUS_JOB_NO_CONTAINER;
        break;
    }
    case JobObjectServerSiloBasicInformation:
    case JobObjectServerSiloDiagnosticInformation:
        Status = STATUS_JOB_NO_CONTAINER;
        break;
    case JobObjectServerSiloUserSharedData:
        Output.Words[6] = MAXULONG;
        break;
    case JobObjectIoAttribution:
        ExEnterCriticalRegionAndAcquireResourceShared(&Job->JobLock);
        if (!Job->IoAttribution)
            Status = STATUS_NOT_FOUND;
        else
        {
            PspQueryJobBasicAccountingInfo(Job, &BasicAndIo);
            Output.Values[1] = BasicAndIo.IoInfo.ReadOperationCount - Job->IoBase.ReadOperationCount;
            Output.Values[4] = BasicAndIo.IoInfo.ReadTransferCount - Job->IoBase.ReadTransferCount;
            Output.Values[5] = BasicAndIo.IoInfo.WriteOperationCount - Job->IoBase.WriteOperationCount;
            Output.Values[8] = BasicAndIo.IoInfo.WriteTransferCount - Job->IoBase.WriteTransferCount;
        }
        ExReleaseResourceAndLeaveCriticalRegion(&Job->JobLock);
        break;
    case JobObjectEnergyTrackingState:
        Output.Values[0] = Job->EnergyTracking;
        break;
    case JobObjectThreadImpersonationInformation:
        Output.Words[0] = Job->RestrictImpersonation;
        break;
    case JobObjectIoPriorityLimit:
    case JobObjectPagePriorityLimit:
        if (JobInformationClass == JobObjectIoPriorityLimit)
        {
            Output.Words[1] = Job->IoPriorityLimit;
            Output.Words[0] = Output.Words[1] < 5;
        }
        else
        {
            Output.Words[1] = Job->PagePriorityLimit;
            Output.Words[0] = Output.Words[1] < 8;
        }
        break;
    case JobObjectSchedulingRankBiasInformation:
    case JobObjectTimerVirtualizationInformation:
    case JobObjectCycleTimeNotification:
    case JobObjectClearEvent:
    case JobObjectClearPeakJobMemoryUsed:
    case JobObjectCreateSilo:
    case JobObjectServerSiloInitialize:
    case JobObjectServerSiloRunningState:
    case JobObjectSiloSystemRoot:
    case JobObjectAssociateCompletionPortInformation:
        Status = STATUS_INVALID_INFO_CLASS;
        break;
    default:
        Status = STATUS_INVALID_INFO_CLASS;
        break;
    }

    /* Job is no longer required */
    ObDereferenceObject(Job);

    if (NT_SUCCESS(Status) || ReturnLength)
    {
        _SEH2_TRY
        {
            /* If we have anything to copy, do it */
            if (NT_SUCCESS(Status) && !NoOutput && RequiredLength)
            {
                RtlCopyMemory(JobInformation, JobInfoBuffer, RequiredLength);
            }

            /* And return length if asked */
            if (ReturnLength != NULL)
            {
                *ReturnLength = ReturnRequiredLength;
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    return Status;
}

/*!
 * Sets the information for a job object, updating the specified job object
 * limits.
 *
 * This function is called to modify various job object limits, including basic
 * limits, extended limits, security limits, and other job-specific settings.
 *
 * @param[in] JobHandle
 *     A handle to the job object that is being modified. The handle must have
 *     the JOB_OBJECT_SET_ATTRIBUTES access right.
 *
 * @param[in] JobInformationClass
 *     The class of information to set. This determines the structure and
 *     content of the JobInformation parameter.
 *
 * @param[in] JobInformation
 *     A pointer to a buffer that contains the information to be set. The type
 *     and content of the buffer depend on the value of JobInformationClass.
 *
 * @param[in] JobInformationLength
 *     The size of the buffer pointed to by JobInformation, in bytes.
 *
 * @return
 *     STATUS_SUCCESS on success.
 *     Otherwise, an appropriate NTSTATUS error code.
 *
 * @remarks
 *     Not fully implemented. The function currently does not support all
 *     information classes.
 */
NTSTATUS
NTAPI
NtSetInformationJobObject(
    _In_ HANDLE JobHandle,
    _In_ JOBOBJECTINFOCLASS JobInformationClass,
    _In_reads_bytes_(JobInformationLength) PVOID JobInformation,
    _In_ ULONG JobInformationLength
)
{
    PEJOB Job;
    NTSTATUS Status;
    PKTHREAD CurrentThread;
    ACCESS_MASK DesiredAccess;
    KPROCESSOR_MODE PreviousMode;
    ULONG RequiredLength, RequiredAlign;

    PAGED_CODE();

    CurrentThread = KeGetCurrentThread();

    /* Validate that JobInformationClass is in the expected range */
    if (JobInformationClass >= MaxJobObjectInfoClass ||
        JobInformationClass < JobObjectBasicAccountingInformation)
    {
        return STATUS_INVALID_INFO_CLASS;
    }

    /* Determine the required length and alignment for the class */
    RequiredLength = PspJobInfoLengths[JobInformationClass];
    RequiredAlign = PspJobInformationAlignment(JobInformationClass);

    PreviousMode = ExGetPreviousMode();

    /* If the request is coming from user mode, probe the user buffer */
    if (PreviousMode != KernelMode)
    {
        ASSERT(RequiredAlign == 1 ||
               RequiredAlign == 2 ||
               RequiredAlign == 4 ||
               RequiredAlign == 8 ||
               RequiredAlign == 16);

        _SEH2_TRY
        {
            /* Probe out buffer for read */
            if (JobInformationLength != 0)
            {
                ProbeForRead(JobInformation, JobInformationLength, RequiredAlign);
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    if (!PspValidJobInfoSize(JobInformationClass, JobInformationLength, TRUE))
        return STATUS_INFO_LENGTH_MISMATCH;

    DesiredAccess = JobInformationClass == JobObjectSecurityLimitInformation ?
                    JOB_OBJECT_SET_SECURITY_ATTRIBUTES : JOB_OBJECT_SET_ATTRIBUTES;

    Status = ObReferenceObjectByHandle(JobHandle,
                                       DesiredAccess,
                                       PsJobType,
                                       PreviousMode,
                                       (PVOID *)&Job,
                                       NULL);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    /* And set the information.
     *
     * N.B. Disable APC delivery for the set operation. The handlers below may
     * acquire locks using unsafe variants which expect the caller to have
     * already established this state.
     */

    KeEnterGuardedRegionThread(CurrentThread);

    switch (JobInformationClass)
    {
    case JobObjectBasicLimitInformation:
    case JobObjectExtendedLimitInformation:
    {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION ExtendedLimit;
        SIZE_T TotalMemoryLimit = 0;
        BOOLEAN IsExtendedLimit = JobInformationClass == JobObjectExtendedLimitInformation;

        _SEH2_TRY
        {
            /* If asking for extending limits */
            if (IsExtendedLimit)
            {
                ExtendedLimit = *(PJOBOBJECT_EXTENDED_LIMIT_INFORMATION)JobInformation;
                if (JobInformationLength == sizeof(ExtendedLimit) + sizeof(SIZE_T))
                    TotalMemoryLimit = *(PSIZE_T)((PUCHAR)JobInformation + sizeof(ExtendedLimit));
            }
            else
            {
                RtlZeroMemory(&ExtendedLimit, sizeof(ExtendedLimit));
                ExtendedLimit.BasicLimitInformation =
                    *(PJOBOBJECT_BASIC_LIMIT_INFORMATION)JobInformation;
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
            goto Exit;
        }
        _SEH2_END;

        Status = PspSetJobLimitsBasicOrExtended(Job,
                                                &ExtendedLimit,
                                                IsExtendedLimit,
                                                TotalMemoryLimit);
        if (NT_SUCCESS(Status))
            PspEnumerateProcessesInJob(Job, PspApplyProcessJobLimits, NULL);
        goto Exit;
    }
    case JobObjectAssociateCompletionPortInformation:
    {
        JOBOBJECT_ASSOCIATE_COMPLETION_PORT AssociateCpInfo;

        _SEH2_TRY
        {
            RtlCopyMemory(&AssociateCpInfo,
                          JobInformation,
                          sizeof(AssociateCpInfo));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
            break;
        }
        _SEH2_END;

        Status = PspAssociateCompletionPortWithJob(Job, &AssociateCpInfo);
        break;
    }
    case JobObjectBasicUIRestrictions:
    {
        JOBOBJECT_BASIC_UI_RESTRICTIONS UiRestrictions;

        _SEH2_TRY
        {
            UiRestrictions = *(PJOBOBJECT_BASIC_UI_RESTRICTIONS)JobInformation;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
            goto Exit;
        }
        _SEH2_END;

        ExAcquireResourceExclusiveLite(&PspJobHierarchyLock, TRUE);
        Status = PspSetJobUIRestrictions(Job, UiRestrictions.UIRestrictionsClass);
        ExReleaseResourceLite(&PspJobHierarchyLock);
        break;
    }
    case JobObjectGroupInformation:
    case JobObjectGroupInformationEx:
    {
        GROUP_AFFINITY Group = {0};

        if (JobInformationClass == JobObjectGroupInformation && JobInformationLength != sizeof(USHORT))
        {
            Status = STATUS_INVALID_PARAMETER;
            break;
        }
        _SEH2_TRY
        {
            if (JobInformationClass == JobObjectGroupInformation)
            {
                Group.Group = *(PUSHORT)JobInformation;
                Group.Mask = KeActiveProcessors;
            }
            else
            {
                ULONG i;
                GROUP_AFFINITY Entry;

                for (i = 0; i < JobInformationLength / sizeof(Entry); i++)
                {
                    RtlCopyMemory(&Entry, (PGROUP_AFFINITY)JobInformation + i, sizeof(Entry));
                    if (Entry.Group || (Entry.Mask && Group.Mask))
                    {
                        Status = STATUS_INVALID_PARAMETER;
                        break;
                    }
                    Group.Mask |= Entry.Mask;
                }
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
            goto Exit;
        }
        _SEH2_END;

        if (!NT_SUCCESS(Status) || Group.Group || (Group.Mask & ~KeActiveProcessors))
        {
            Status = STATUS_INVALID_PARAMETER;
            break;
        }
        ExAcquireResourceExclusiveLite(&Job->JobLock, TRUE);
        Job->Affinity = Group.Mask;
        if (Group.Mask)
            Job->LimitFlags |= JOB_OBJECT_LIMIT_AFFINITY;
        else
            Job->LimitFlags &= ~JOB_OBJECT_LIMIT_AFFINITY;
        ExReleaseResourceLite(&Job->JobLock);
        PspEnumerateProcessesInJob(Job, PspApplyProcessJobLimits, NULL);
        break;
    }
    case JobObjectCpuRateControlInformation:
    {
        JOBOBJECT_CPU_RATE_CONTROL_INFORMATION Cpu;
        ULONG Flags, Rate;

        _SEH2_TRY
        {
            RtlCopyMemory(&Cpu, JobInformation, sizeof(Cpu));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
            goto Exit;
        }
        _SEH2_END;

        Flags = Cpu.ControlFlags;
        Rate = Cpu.CpuRate;
        ExAcquireResourceExclusiveLite(&PspJobHierarchyLock, TRUE);
        ExAcquireResourceExclusiveLite(&Job->JobLock, TRUE);
        if (!Flags && !Rate && Job->CpuLimits.ControlFlags)
            Job->CpuLimits = Cpu;
        else if (!(Flags & JOB_OBJECT_CPU_RATE_CONTROL_ENABLE) || (Flags & ~0x1FUL) || !Rate)
            Status = STATUS_INVALID_PARAMETER;
        else if (Flags & JOB_OBJECT_CPU_RATE_CONTROL_MIN_MAX_RATE)
        {
            if ((Flags & (JOB_OBJECT_CPU_RATE_CONTROL_WEIGHT_BASED | JOB_OBJECT_CPU_RATE_CONTROL_HARD_CAP)) ||
                !(USHORT)Rate || (USHORT)Rate > (Rate >> 16) || (Rate >> 16) > 10000)
                Status = STATUS_INVALID_PARAMETER;
            else
                Job->CpuLimits = Cpu;
        }
        else if (Rate > 10000 ||
                 ((Flags & JOB_OBJECT_CPU_RATE_CONTROL_WEIGHT_BASED) &&
                  (Rate > 9 || (Flags & JOB_OBJECT_CPU_RATE_CONTROL_HARD_CAP))))
            Status = STATUS_INVALID_PARAMETER;
        else
            Job->CpuLimits = Cpu;
        if (NT_SUCCESS(Status))
        {
            Job->RateStart = 0;
            Job->RateDebt = 0;
            Job->RankBias = FALSE;
            if (Job->RateLimited)
            {
                Job->RateLimited = FALSE;
                PspEnumerateProcessesInJobLocked(Job, PspApplyJobFreeze, NULL);
            }
            if (!Flags)
                Job->CycleLimit = 0;
        }
        ExReleaseResourceLite(&Job->JobLock);
        ExReleaseResourceLite(&PspJobHierarchyLock);
        if (NT_SUCCESS(Status) && Flags)
            PspCheckJobLimits();
        break;
    }
    case JobObjectNotificationLimitInformation:
    case JobObjectNotificationLimitInformation2:
    {
        JOBOBJECT_NOTIFICATION_LIMIT_INFORMATION_2 Input = {0}, Limits = {0};
        ULONG Flags, Allowed;

        _SEH2_TRY
        {
            if (JobInformationClass == JobObjectNotificationLimitInformation && JobInformationLength == 56)
            {
                ULONGLONG Data[7];

                RtlCopyMemory(Data, JobInformation, sizeof(Data));
                RtlCopyMemory(&Input, Data, 3 * sizeof(ULONGLONG));
                Input.JobLowMemoryLimit = Data[3];
                Input.JobHighMemoryLimit = Data[4];
                Input.RateControlTolerance = (ULONG)Data[5];
                Input.RateControlToleranceInterval = Data[5] >> 32;
                Input.LimitFlags = (ULONG)Data[6];
            }
            else
                RtlCopyMemory(&Input, JobInformation, RequiredLength);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
            goto Exit;
        }
        _SEH2_END;

        Flags = Input.LimitFlags;
        Allowed = JOB_OBJECT_LIMIT_JOB_READ_BYTES | JOB_OBJECT_LIMIT_JOB_WRITE_BYTES |
                  JOB_OBJECT_LIMIT_JOB_TIME | JOB_OBJECT_LIMIT_JOB_MEMORY |
                  JOB_OBJECT_LIMIT_RATE_CONTROL;
        if (JobInformationClass == JobObjectNotificationLimitInformation2)
            Allowed |= JOB_OBJECT_LIMIT_JOB_MEMORY_LOW | JOB_OBJECT_LIMIT_IO_RATE_CONTROL |
                       JOB_OBJECT_LIMIT_NET_RATE_CONTROL;
        else if (JobInformationLength == 56)
            Allowed |= JOB_OBJECT_LIMIT_JOB_MEMORY_LOW | JOB_OBJECT_LIMIT_JOB_MEMORY_TOTAL;
        if ((Flags & ~Allowed) ||
            ((Flags & JOB_OBJECT_LIMIT_JOB_READ_BYTES) && !Input.IoReadBytesLimit) ||
            ((Flags & JOB_OBJECT_LIMIT_JOB_WRITE_BYTES) && !Input.IoWriteBytesLimit) ||
            ((Flags & JOB_OBJECT_LIMIT_JOB_TIME) && Input.PerJobUserTimeLimit.QuadPart <= 0) ||
            ((Flags & JOB_OBJECT_LIMIT_JOB_MEMORY) && Input.JobHighMemoryLimit < PAGE_SIZE) ||
            ((Flags & JOB_OBJECT_LIMIT_JOB_MEMORY_LOW) && Input.JobLowMemoryLimit < PAGE_SIZE) ||
            ((Flags & JOB_OBJECT_LIMIT_JOB_MEMORY_LOW) && (Flags & JOB_OBJECT_LIMIT_JOB_MEMORY) &&
             Input.JobLowMemoryLimit > Input.JobHighMemoryLimit) ||
            ((Flags & JOB_OBJECT_LIMIT_IO_RATE_CONTROL) &&
             (Input.IoRateControlTolerance - 1 > 2 || Input.IoRateControlToleranceInterval - 1 > 2)) ||
            ((Flags & JOB_OBJECT_LIMIT_NET_RATE_CONTROL) &&
             (Input.NetRateControlTolerance - 1 > 2 || Input.NetRateControlToleranceInterval - 1 > 2)) ||
            ((Flags & JOB_OBJECT_LIMIT_RATE_CONTROL) &&
             (Input.RateControlTolerance - 1 > 2 || Input.RateControlToleranceInterval - 1 > 2)))
        {
            Status = STATUS_INVALID_PARAMETER;
            break;
        }
        Limits.LimitFlags = Flags;
        if (Flags & JOB_OBJECT_LIMIT_JOB_READ_BYTES)
            Limits.IoReadBytesLimit = Input.IoReadBytesLimit;
        if (Flags & JOB_OBJECT_LIMIT_JOB_WRITE_BYTES)
            Limits.IoWriteBytesLimit = Input.IoWriteBytesLimit;
        if (Flags & JOB_OBJECT_LIMIT_JOB_TIME)
            Limits.PerJobUserTimeLimit = Input.PerJobUserTimeLimit;
        if (Flags & JOB_OBJECT_LIMIT_JOB_MEMORY)
            Limits.JobHighMemoryLimit = Input.JobHighMemoryLimit & ~((ULONGLONG)PAGE_SIZE - 1);
        if (Flags & JOB_OBJECT_LIMIT_JOB_MEMORY_LOW)
            Limits.JobLowMemoryLimit = Input.JobLowMemoryLimit & ~((ULONGLONG)PAGE_SIZE - 1);
        if (Flags & JOB_OBJECT_LIMIT_RATE_CONTROL)
        {
            Limits.RateControlTolerance = Input.RateControlTolerance;
            Limits.RateControlToleranceInterval = Input.RateControlToleranceInterval;
        }
        if (Flags & JOB_OBJECT_LIMIT_IO_RATE_CONTROL)
        {
            Limits.IoRateControlTolerance = Input.IoRateControlTolerance;
            Limits.IoRateControlToleranceInterval = Input.IoRateControlToleranceInterval;
        }
        if (Flags & JOB_OBJECT_LIMIT_NET_RATE_CONTROL)
        {
            Limits.NetRateControlTolerance = Input.NetRateControlTolerance;
            Limits.NetRateControlToleranceInterval = Input.NetRateControlToleranceInterval;
        }
        ExAcquireResourceExclusiveLite(&Job->JobLock, TRUE);
        ExAcquirePushLockExclusive(&PspJobCommitLock);
        Job->NotificationLimits = Limits;
        Job->ViolationFlags = 0;
        PspCheckJobCommitThreshold(Job, TRUE);
        PspCheckJobCommitThreshold(Job, FALSE);
        ExReleasePushLockExclusive(&PspJobCommitLock);
        ExReleaseResourceLite(&Job->JobLock);
        break;
    }
    case JobObjectEndOfJobTimeInformation:
    case JobObjectCompletionFilter:
    {
        ULONG Value;

        _SEH2_TRY
        {
            Value = *(PULONG)JobInformation;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
            goto Exit;
        }
        _SEH2_END;

        if (JobInformationClass == JobObjectCompletionFilter)
        {
            if (Value & ~0x3FFEUL)
                Status = STATUS_INVALID_PARAMETER;
            else
                InterlockedExchangeUL(&Job->CompletionFilter, Value);
        }
        else if (Value > 1)
            Status = STATUS_INVALID_PARAMETER;
        else
            InterlockedExchangeUL(&Job->EndOfJobTimeAction, Value);
        break;
    }
    case JobObjectClearEvent:
        KeClearEvent(&Job->Event);
        break;
    case JobObjectClearPeakJobMemoryUsed:
        ExAcquirePushLockExclusive(&PspJobCommitLock);
        Job->PeakJobMemoryUsed = 0;
        ExReleasePushLockExclusive(&PspJobCommitLock);
        break;
    case JobObjectCreateSilo:
        ExAcquireResourceExclusiveLite(&PspJobHierarchyLock, TRUE);
        ExAcquireResourceExclusiveLite(&Job->JobLock, TRUE);
        if (Job->AppSilo)
            Status = STATUS_CONTAINER_ASSIGNED;
        else if (!(Job->LimitFlags & JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE))
            Status = STATUS_INVALID_PARAMETER;
        else if (Job->ActiveProcesses)
            Status = STATUS_JOB_NOT_EMPTY;
        else
            Job->AppSilo = TRUE;
        ExReleaseResourceLite(&Job->JobLock);
        ExReleaseResourceLite(&PspJobHierarchyLock);
        break;
    case JobObjectServerSiloInitialize:
    case JobObjectSiloRootDirectory:
        Status = SeSinglePrivilegeCheck(SeTcbPrivilege, PreviousMode) ?
                 STATUS_NOT_SUPPORTED : STATUS_PRIVILEGE_NOT_HELD;
        break;
    case JobObjectServerSiloRunningState:
        Status = STATUS_INVALID_PARAMETER;
        break;
    case JobObjectSiloSystemRoot:
        Status = Job->AppSilo ? STATUS_INVALID_PARAMETER : STATUS_JOB_NO_CONTAINER;
        break;
    case JobObjectFreezeInformation:
    case JobObjectBackgroundInformation:
    case JobObjectSchedulingRankBiasInformation:
    case JobObjectTimerVirtualizationInformation:
    case JobObjectCycleTimeNotification:
    case JobObjectContainerTelemetryId:
    case JobObjectIoAttribution:
    case JobObjectIoPriorityLimit:
    case JobObjectPagePriorityLimit:
    case JobObjectEnergyTrackingState:
    case JobObjectThreadImpersonationInformation:
    case JobObjectMemoryPartitionInformation:
    case JobObjectIoRateControlInformation:
    case JobObjectNetRateControlInformation:
    {
        union
        {
            ULONGLONG Values[18];
            ULONG Words[36];
            GUID Id;
            HANDLE Partition;
        } Input = {0};
        GUID Empty = {0};
        ULONG Flags, Value;

        if (JobInformationLength > sizeof(Input))
        {
            Status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }
        _SEH2_TRY
        {
            RtlCopyMemory(&Input, JobInformation, JobInformationLength);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
            goto Exit;
        }
        _SEH2_END;

        Flags = Input.Words[0];
        Value = Input.Words[1];
        if (JobInformationClass == JobObjectFreezeInformation)
        {
            Status = PspChangeJobFreeze(Job, Input.Words);
            break;
        }

        ExAcquireResourceExclusiveLite(&Job->JobLock, TRUE);
        switch (JobInformationClass)
        {
            case JobObjectBackgroundInformation:
                if (Job->Background == !!Flags)
                    Status = STATUS_INVALID_PARAMETER;
                else
                    Job->Background = !!Flags;
                break;
            case JobObjectSchedulingRankBiasInformation:
                if (!Job->CpuLimits.ControlFlags || Job->RankBias == !!Flags)
                    Status = STATUS_INVALID_PARAMETER;
                else if (Job->CpuLimits.ControlFlags & (JOB_OBJECT_CPU_RATE_CONTROL_HARD_CAP |
                                                       JOB_OBJECT_CPU_RATE_CONTROL_MIN_MAX_RATE))
                    Status = STATUS_NOT_SUPPORTED;
                else
                    Job->RankBias = !!Flags;
                break;
            case JobObjectCycleTimeNotification:
                if (!Job->CpuLimits.ControlFlags)
                    Status = STATUS_INVALID_PARAMETER;
                else
                    Job->CycleLimit = Input.Values[0];
                break;
            case JobObjectTimerVirtualizationInformation:
                if (Flags != 1)
                    Status = STATUS_INVALID_PARAMETER;
                else
                    Job->VirtualizeTimers = TRUE;
                break;
            case JobObjectContainerTelemetryId:
                if (!RtlEqualMemory(&Job->TelemetryId, &Empty, sizeof(Empty)))
                    Status = STATUS_ALREADY_COMMITTED;
                else
                    Job->TelemetryId = Input.Id;
                break;
            case JobObjectIoAttribution:
                if (!Flags || Flags > 3)
                    Status = STATUS_INVALID_PARAMETER;
                else
                {
                    JOBOBJECT_BASIC_AND_IO_ACCOUNTING_INFORMATION Usage;

                    if ((Flags & 1) && (!Job->IoAttribution || (Flags & 2)))
                    {
                        PspQueryJobBasicAccountingInfo(Job, &Usage);
                        Job->IoBase = Usage.IoInfo;
                    }
                    Job->IoAttribution = !!(Flags & 1);
                }
                break;
            case JobObjectIoPriorityLimit:
                if (Flags > 1 || (Flags && Value >= 5))
                    Status = STATUS_INVALID_PARAMETER;
                else
                    Job->IoPriorityLimit = Flags ? Value : 5;
                break;
            case JobObjectPagePriorityLimit:
                if (Flags > 1 || (Flags && (!Value || Value >= 8)))
                    Status = STATUS_INVALID_PARAMETER;
                else
                    Job->PagePriorityLimit = Flags ? Value : 8;
                break;
            case JobObjectThreadImpersonationInformation:
                if (Flags != 1)
                    Status = STATUS_INVALID_PARAMETER;
                else if (!SeSinglePrivilegeCheck(SeTcbPrivilege, PreviousMode))
                    Status = STATUS_PRIVILEGE_NOT_HELD;
                else if (!Job->AppSilo)
                    Status = STATUS_ACCESS_DENIED;
                else
                    Status = STATUS_NOT_SUPPORTED;
                break;
            case JobObjectEnergyTrackingState:
            {
                SECURITY_SUBJECT_CONTEXT Subject;

                if ((Flags & ~12UL) || (Value & ~Flags))
                {
                    Status = STATUS_INVALID_PARAMETER;
                    break;
                }
                SeCaptureSubjectContext(&Subject);
                if (PreviousMode == KernelMode || SeTokenIsAdmin(SeQuerySubjectContextToken(&Subject)))
                    Job->EnergyTracking = Input.Values[0];
                else
                    Status = STATUS_ACCESS_DENIED;
                SeReleaseSubjectContext(&Subject);
                break;
            }
            case JobObjectMemoryPartitionInformation:
                Status = Input.Partition ? STATUS_NOT_SUPPORTED : STATUS_INVALID_HANDLE;
                break;
            case JobObjectIoRateControlInformation:
                if (Input.Words[9] & ~0xfUL)
                    Status = STATUS_INVALID_PARAMETER;
                else if (Input.Words[9] & 1)
                    Status = STATUS_NOT_SUPPORTED;
                break;
            case JobObjectNetRateControlInformation:
                Flags = Input.Words[2];
                Value = (UCHAR)Input.Words[3];
                if ((Flags & ~7UL) || ((Flags & 1) && !(Flags & 6)) ||
                    ((Flags & 4) && Value > 63) || (!(Flags & 1) && !Job->NetworkFlags))
                    Status = STATUS_INVALID_PARAMETER;
                else
                {
                    Job->NetworkFlags = (Flags & 1) ? Flags : 0;
                    Job->NetworkBandwidth = (Job->NetworkFlags & 2) ? Input.Values[0] : 0;
                    Job->DscpTag = (Job->NetworkFlags & 4) ? (UCHAR)Value : 0;
                }
                break;
            default:
                Status = STATUS_INVALID_INFO_CLASS;
                break;
        }
        ExReleaseResourceLite(&Job->JobLock);
        if (NT_SUCCESS(Status) && JobInformationClass == JobObjectCycleTimeNotification)
            PspCheckJobLimits();
        break;
    }
    case JobObjectSecurityLimitInformation:
        Status = STATUS_NOT_SUPPORTED;
        break;
    default:
        Status = STATUS_INVALID_INFO_CLASS;
        break;
    }

Exit:
    KeLeaveGuardedRegionThread(CurrentThread);

    ObDereferenceObject(Job);

    return Status;
}

/* EOF */
