/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            ntoskrnl/ps/process.c
 * PURPOSE:         Process Manager: Process Management
 * PROGRAMMERS:     Alex Ionescu (alex.ionescu@reactos.org)
 *                  Thomas Weidenmueller (w3seek@reactos.org
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* GLOBALS *******************************************************************/

extern ULONG PsMinimumWorkingSet, PsMaximumWorkingSet;

POBJECT_TYPE PsProcessType = NULL;

LIST_ENTRY PsActiveProcessHead;
EX_PUSH_LOCK PspActiveProcessLock;

LARGE_INTEGER ShortPsLockDelay;

ULONG PsRawPrioritySeparation;
ULONG PsPrioritySeparation;
CHAR PspForegroundQuantum[3];

/* Fixed quantum table */
CHAR PspFixedQuantums[6] =
{
    /* Short quantums */
    3 * KE_DEFAULT_THREAD_QUANTUM, /* Level 1 */
    3 * KE_DEFAULT_THREAD_QUANTUM, /* Level 2 */
    3 * KE_DEFAULT_THREAD_QUANTUM, /* Level 3 */

    /* Long quantums */
    6 * KE_DEFAULT_THREAD_QUANTUM, /* Level 1 */
    6 * KE_DEFAULT_THREAD_QUANTUM, /* Level 2 */
    6 * KE_DEFAULT_THREAD_QUANTUM  /* Level 3 */
};

/* Variable quantum table */
CHAR PspVariableQuantums[6] =
{
    /* Short quantums */
    1 * KE_DEFAULT_THREAD_QUANTUM, /* Level 1 */
    2 * KE_DEFAULT_THREAD_QUANTUM, /* Level 2 */
    3 * KE_DEFAULT_THREAD_QUANTUM, /* Level 3 */

    /* Long quantums */
    2 * KE_DEFAULT_THREAD_QUANTUM, /* Level 1 */
    4 * KE_DEFAULT_THREAD_QUANTUM, /* Level 2 */
    6 * KE_DEFAULT_THREAD_QUANTUM  /* Level 3 */
};

/* Priority table */
KPRIORITY PspPriorityTable[PROCESS_PRIORITY_CLASS_ABOVE_NORMAL + 1] =
{
    8,
    4,
    8,
    13,
    24,
    6,
    10
};

/* PRIVATE FUNCTIONS *********************************************************/

PETHREAD
NTAPI
PsGetNextProcessThread(IN PEPROCESS Process,
                       IN PETHREAD Thread OPTIONAL)
{
    PETHREAD FoundThread = NULL;
    PLIST_ENTRY ListHead, Entry;
    PAGED_CODE();
    PSTRACE(PS_PROCESS_DEBUG,
            "Process: %p Thread: %p\n", Process, Thread);

    /* Lock the process */
    KeEnterCriticalRegion();
    ExAcquirePushLockShared(&Process->ProcessLock);

    /* Check if we're already starting somewhere */
    if (Thread)
    {
        /* Start where we left off */
        Entry = Thread->ThreadListEntry.Flink;
    }
    else
    {
        /* Start at the beginning */
        Entry = Process->ThreadListHead.Flink;
    }

    /* Set the list head and start looping */
    ListHead = &Process->ThreadListHead;
    while (ListHead != Entry)
    {
        /* Get the Thread */
        FoundThread = CONTAINING_RECORD(Entry, ETHREAD, ThreadListEntry);

        /* Safe reference the thread */
        if (ObReferenceObjectSafe(FoundThread)) break;

        /* Nothing found, keep looping */
        FoundThread = NULL;
        Entry = Entry->Flink;
    }

    /* Unlock the process */
    ExReleasePushLockShared(&Process->ProcessLock);
    KeLeaveCriticalRegion();

    /* Check if we had a starting thread, and dereference it */
    if (Thread) ObDereferenceObject(Thread);

    /* Return what we found */
    return FoundThread;
}

static
PEPROCESS
NTAPI
PsGetNextProcessEx(_In_opt_ PEPROCESS OldProcess, _In_ BOOLEAN Reverse)
{
    PLIST_ENTRY Entry;
    PEPROCESS FoundProcess = NULL;
    PAGED_CODE();
    PSTRACE(PS_PROCESS_DEBUG, "Process: %p\n", OldProcess);

    /* Acquire the Active Process Lock */
    KeEnterCriticalRegion();
    ExAcquirePushLockShared(&PspActiveProcessLock);

    /* Check if we're already starting somewhere */
    if (OldProcess)
    {
        /* Start where we left off and move to the next/previous process */
        Entry = Reverse ? OldProcess->ActiveProcessLinks.Blink :
                          OldProcess->ActiveProcessLinks.Flink;
    }
    else
    {
        /* Start at the beginning (or end) */
        Entry = Reverse ? PsActiveProcessHead.Blink :
                          PsActiveProcessHead.Flink;
    }

    /* Loop the process list */
    while (Entry != &PsActiveProcessHead)
    {
        /* Get the process */
        FoundProcess = CONTAINING_RECORD(Entry, EPROCESS, ActiveProcessLinks);

        /* The list also holds processes whose initial handle is being created. */
        if ((ReadULongAcquire(&FoundProcess->Flags) & PSF_PROCESS_INSERTED_BIT) &&
            ObReferenceObjectSafe(FoundProcess))
            break;

        /* Nothing found, keep trying */
        FoundProcess = NULL;
        Entry = Reverse ? Entry->Blink : Entry->Flink;
    }

    /* Release the lock */
    ExReleasePushLockShared(&PspActiveProcessLock);
    KeLeaveCriticalRegion();

    /* Dereference the Process we had referenced earlier */
    if (OldProcess) ObDereferenceObject(OldProcess);
    return FoundProcess;
}

PEPROCESS
NTAPI
PsGetNextProcess(_In_opt_ PEPROCESS OldProcess)
{
    return PsGetNextProcessEx(OldProcess, FALSE);
}

UCHAR
NTAPI
PspJobPriorityClass(
    _In_opt_ PEJOB Job,
    _In_ UCHAR RequestedClass)
{
    UCHAR Limit = PROCESS_PRIORITY_CLASS_INVALID;

    for (; Job; Job = Job->ParentJob)
    {
        if ((Job->LimitFlags & JOB_OBJECT_LIMIT_PRIORITY_CLASS) &&
            (!Limit || PspPriorityTable[Job->PriorityClass] < PspPriorityTable[Limit]))
            Limit = Job->PriorityClass;
    }
    return Limit ? Limit : RequestedClass;
}

/**
 * Computes the quantum for a process.
 *
 * @pre PspActiveProcessLock must be held by the caller.
 */
static
UCHAR
PspComputeQuantum(_In_ PEPROCESS Process,
                  _In_ BOOLEAN Foreground)
{
    if (Process->PriorityClass == PROCESS_PRIORITY_CLASS_IDLE)
    {
        return KE_DEFAULT_THREAD_QUANTUM;
    }

    if (Process->Job && PspUseJobSchedulingClasses)
    {
        PEJOB Job;
        ULONG Class = PSP_JOB_SCHEDULING_CLASSES;

        for (Job = Process->Job; Job; Job = Job->ParentJob)
        {
            if (Job->LimitFlags & JOB_OBJECT_LIMIT_SCHEDULING_CLASS)
                Class = min(Class, Job->SchedulingClass);
        }
        if (Class == PSP_JOB_SCHEDULING_CLASSES)
            Class = PSP_JOB_SCHEDULING_CLASS_DEFAULT;
        return PspJobSchedulingClasses[Class];
    }

    return PspForegroundQuantum[Foreground ? PsPrioritySeparation : 0];
}

KPRIORITY
NTAPI
PspComputeQuantumAndPriority(IN PEPROCESS Process,
                             IN PSPROCESSPRIORITYMODE Mode,
                             OUT PUCHAR Quantum)
{
    UCHAR MemoryPriority;
    PAGED_CODE();
    PSTRACE(PS_PROCESS_DEBUG, "Process: %p Mode: %lx\n", Process, Mode);

    /* Check if this is a foreground process */
    if (Mode == PsProcessPriorityForeground)
    {
        /* Set the memory priority */
        MemoryPriority = MEMORY_PRIORITY_FOREGROUND;
    }
    else
    {
        /* Set the background memory priority */
        MemoryPriority = MEMORY_PRIORITY_BACKGROUND;
    }

    /* Make sure that the process mode isn't spinning */
    if (Mode != PsProcessPrioritySpinning)
    {
        /* Set the priority */
        MmSetMemoryPriorityProcess(Process, MemoryPriority);
    }

    /* Synchronize with quantum table changes */
    KeEnterCriticalRegion();
    ExAcquirePushLockShared(&PspActiveProcessLock);

    *Quantum = PspComputeQuantum(Process, Mode == PsProcessPriorityForeground);

    ExReleasePushLockShared(&PspActiveProcessLock);
    KeLeaveCriticalRegion();

    /* Return priority */
    return PspPriorityTable[Process->PriorityClass];
}

VOID
NTAPI
PsChangeQuantumTable(IN BOOLEAN Immediate,
                     IN ULONG PrioritySeparation)
{
    PEPROCESS Process = NULL;
    ULONG Separation;
    UCHAR Quantum;
    PCHAR QuantumTable;
    PAGED_CODE();
    PSTRACE(PS_PROCESS_DEBUG,
            "%lx PrioritySeparation: %lx\n", Immediate, PrioritySeparation);

    Separation = PspPrioritySeparationFromMask(PrioritySeparation);
    if (Separation == 3)
    {
        Separation = 2;
    }

    /* Update the quantum configuration */
    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&PspActiveProcessLock);

    /* Get the quantum table to use */
    if (PspQuantumTypeFromMask(PrioritySeparation) == PSP_VARIABLE_QUANTUMS)
    {
        /* Use a variable table */
        QuantumTable = PspVariableQuantums;
    }
    else if (PspQuantumTypeFromMask(PrioritySeparation) == PSP_FIXED_QUANTUMS)
    {
        /* Use fixed table */
        QuantumTable = PspFixedQuantums;
    }
    else
    {
        /* Use default for the type of system we're on */
        QuantumTable = MmIsThisAnNtAsSystem() ? PspFixedQuantums : PspVariableQuantums;
    }

    /* Now check if we should use long or short */
    if (PspQuantumLengthFromMask(PrioritySeparation) == PSP_LONG_QUANTUMS)
    {
        /* Use long quantums */
        QuantumTable += 3;
    }
    else if (PspQuantumLengthFromMask(PrioritySeparation) == PSP_SHORT_QUANTUMS)
    {
        /* Keep existing table */
        NOTHING;
    }
    else
    {
        /* Use default for the type of system we're on */
        QuantumTable += MmIsThisAnNtAsSystem() ? 3 : 0;
    }

    /* Check if we're using long fixed quantums */
    if (QuantumTable == &PspFixedQuantums[3])
    {
        /* Use Job scheduling classes */
         PspUseJobSchedulingClasses = TRUE;
    }
    else
    {
        /* Otherwise, we don't */
        PspUseJobSchedulingClasses = FALSE;
    }

    /* Copy the selected table into the Foreground Quantum table */
    RtlCopyMemory(PspForegroundQuantum,
                  QuantumTable,
                  sizeof(PspForegroundQuantum));

    PsPrioritySeparation = Separation;

    ExReleasePushLockExclusive(&PspActiveProcessLock);
    KeLeaveCriticalRegion();

    /* Check if we should apply these changes real-time */
    if (Immediate)
    {
        /* We are...loop every process */
        Process = PsGetNextProcess(Process);
        while (Process)
        {
            /* Synchronize with process priority changes */
            KeEnterCriticalRegion();
            ExAcquirePushLockExclusive(&Process->ProcessLock);

            ExAcquirePushLockShared(&PspActiveProcessLock);

            Quantum = PspComputeQuantum(Process,
                                        Process->Vm.Flags.MemoryPriority != MEMORY_PRIORITY_BACKGROUND);

            ExReleasePushLockShared(&PspActiveProcessLock);

            /* Now set the quantum */
            KeSetQuantumProcess(&Process->Pcb, Quantum);
            ExReleasePushLockExclusive(&Process->ProcessLock);
            KeLeaveCriticalRegion();

            /* Get the next process */
            Process = PsGetNextProcess(Process);
        }
    }
}

/**
 * @brief Builds a process from already referenced objects.
 *
 * SectionObject, DebugObject and ExceptionPortObject references are consumed
 * on every path. Parent stays owned by the caller. On success the handle is
 * stored in the kernel variable ProcessHandle and, when requested, a
 * referenced pointer to the new process is returned.
 */
NTSTATUS
NTAPI
PspCreateProcessCore(
    _Out_ PHANDLE ProcessHandle,
    _In_ ACCESS_MASK DesiredAccess,
    _In_opt_ POBJECT_ATTRIBUTES ObjectAttributes,
    _In_opt_ PEPROCESS Parent,
    _In_ ULONG Flags,
    _In_opt_ PSECTION SectionObject,
    _In_opt_ PDEBUG_OBJECT DebugObject,
    _In_opt_ PVOID ExceptionPortObject,
    _In_opt_ PACCESS_TOKEN BaseToken,
    _In_ ULONG ChildPolicy,
    _In_reads_opt_(InheritCount) PHANDLE InheritHandles,
    _In_ ULONG InheritCount,
    _Outptr_opt_ PEPROCESS *CreatedProcess,
    _Out_opt_ PBOOLEAN SecuredAsSelf)
{
    HANDLE hProcess;
    PEPROCESS Process;
    BOOLEAN HasImage = (SectionObject != NULL);
    NTSTATUS Status, AccessStatus, NotifyStatus;
    ULONG_PTR DirectoryTableBase[2] = {0,0};
    KAFFINITY Affinity;
    HANDLE_TABLE_ENTRY CidEntry;
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PEPROCESS CurrentProcess = PsGetCurrentProcess();
    ULONG MinWs, MaxWs;
    ACCESS_STATE LocalAccessState;
    PACCESS_STATE AccessState = &LocalAccessState;
    AUX_ACCESS_DATA AuxData;
    UCHAR Quantum;
    BOOLEAN Result, SdAllocated;
    PSECURITY_DESCRIPTOR SecurityDescriptor;
    SECURITY_SUBJECT_CONTEXT SubjectContext;
    BOOLEAN NeedsPeb = FALSE;
    BOOLEAN OwnSecurity = FALSE;
    PEPROCESS AccessSubject;
    INITIAL_PEB InitialPeb;

    PAGED_CODE();

    PSTRACE(PS_PROCESS_DEBUG,
            "ProcessHandle: %p Parent: %p\n", ProcessHandle, Parent);

    if (CreatedProcess)
        *CreatedProcess = NULL;

    /* Inherit the parent affinity, or use every processor for the boot process */
    Affinity = Parent ? Parent->Pcb.Affinity : KeActiveProcessors;

    /* Save working set data */
    MinWs = PsMinimumWorkingSet;
    MaxWs = PsMaximumWorkingSet;

    /* Create the Object */
    Status = ObCreateObject(PreviousMode,
                            PsProcessType,
                            ObjectAttributes,
                            PreviousMode,
                            NULL,
                            sizeof(EPROCESS),
                            0,
                            0,
                            (PVOID*)&Process);
    if (!NT_SUCCESS(Status))
    {
        if (SectionObject)
            ObDereferenceObject(SectionObject);
        if (DebugObject)
            ObDereferenceObject(DebugObject);
        if (ExceptionPortObject)
            ObDereferenceObject(ExceptionPortObject);
        return Status;
    }

    /* Clean up the Object */
    RtlZeroMemory(Process, sizeof(EPROCESS));

    /* The process owns these references from here on */
    Process->SectionObject = SectionObject;
    Process->DebugPort = DebugObject;
    Process->ExceptionPort = ExceptionPortObject;

    /* Initialize pushlock and rundown protection */
    ExInitializeRundownProtection(&Process->RundownProtect);
    Process->ProcessLock.Value = 0;

    /* Setup the Thread List Head */
    InitializeListHead(&Process->ThreadListHead);

    /* Initialize the job process list entry */
    InitializeListHead(&Process->JobLinks);

    /* Set up the Quota Block from the Parent */
    PspInheritQuota(Process, Parent);

    /* Set up Dos Device Map from the Parent */
    ObInheritDeviceMap(Parent, Process);

    /* Check if we have a parent */
    if (Parent)
    {
        /* Inherit PID and hard-error processing */
        Process->InheritedFromUniqueProcessId = Parent->UniqueProcessId;
        Process->DefaultHardErrorProcessing = Parent->DefaultHardErrorProcessing;
    }
    else
    {
        /* Use default hard-error processing */
        Process->DefaultHardErrorProcessing = SEM_FAILCRITICALERRORS;
    }

    /* Without an image section, clone the parent's */
    if (!HasImage)
    {
        /* Is the parent the initial process?
         * Check for NULL also, as at initialization PsInitialSystemProcess is NULL */
        if (Parent != PsInitialSystemProcess && (Parent != NULL))
        {
            /* It's not, so acquire the process rundown */
            if (ExAcquireRundownProtection(&Parent->RundownProtect))
            {
                /* If the parent has a section, use it */
                SectionObject = Parent->SectionObject;
                if (SectionObject) ObReferenceObject(SectionObject);

                /* Release process rundown */
                ExReleaseRundownProtection(&Parent->RundownProtect);
            }

            /* If we don't have a section object */
            if (!SectionObject)
            {
                /* Then the process is in termination, so fail */
                Status = STATUS_PROCESS_IS_TERMINATING;
                goto CleanupWithRef;
            }
        }
    }

    /* Save the pointer to the section object */
    Process->SectionObject = SectionObject;

    /* Check for the debug port */
    if (DebugObject)
    {
        /* Check if the caller doesn't want the debug stuff inherited */
        if (Flags & PROCESS_CREATE_FLAGS_NO_DEBUG_INHERIT)
        {
            /* Set the process flag */
            InterlockedOr((PLONG)&Process->Flags, PSF_NO_DEBUG_INHERIT_BIT);
        }
    }
    else
    {
        /* Do we have a parent? Copy his debug port */
        if (Parent) DbgkCopyProcessDebugPort(Process, Parent);
    }

    /* Set default exit code */
    Process->ExitStatus = STATUS_PENDING;

    /* Check if this is the initial process being built */
    if (Parent)
    {
        PVOID Session = NULL;
        KAPC_STATE ApcState;
        ULONG SessionId;

        /* The address space inherits the attached process's session. */
        if (BaseToken)
        {
            Status = SeQuerySessionIdToken(BaseToken, &SessionId);
            if (!NT_SUCCESS(Status))
                goto CleanupWithRef;

            if (SessionId != MmGetSessionId(CurrentProcess))
            {
                if (!SeSinglePrivilegeCheck(SeAssignPrimaryTokenPrivilege, PreviousMode))
                {
                    Status = STATUS_PRIVILEGE_NOT_HELD;
                    goto CleanupWithRef;
                }

                Session = MmGetSessionById(SessionId);
                if (!Session)
                {
                    Status = STATUS_INVALID_PARAMETER;
                    goto CleanupWithRef;
                }

                Status = MmAttachSession(Session, &ApcState);
                if (!NT_SUCCESS(Status))
                {
                    MmQuitNextSession(Session);
                    goto CleanupWithRef;
                }
            }
        }

        Result = MmCreateProcessAddressSpace(MinWs, Process, DirectoryTableBase);
        if (Session)
        {
            MmDetachSession(Session, &ApcState);
            MmQuitNextSession(Session);
        }
        if (!Result)
        {
            /* Failed */
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto CleanupWithRef;
        }
    }
    else
    {
        /* Otherwise, we are the boot process, we're already semi-initialized */
        Process->ObjectTable = CurrentProcess->ObjectTable;
        Status = MmInitializeHandBuiltProcess(Process, DirectoryTableBase);
        if (!NT_SUCCESS(Status)) goto CleanupWithRef;
    }

    /* We now have an address space */
    InterlockedOr((PLONG)&Process->Flags, PSF_HAS_ADDRESS_SPACE_BIT);

    /* Set the maximum WS */
    Process->Vm.MaximumWorkingSetSize = MaxWs;

    /* Now initialize the Kernel Process */
    KeInitializeProcess(&Process->Pcb,
                        PROCESS_PRIORITY_NORMAL,
                        Affinity,
                        DirectoryTableBase,
                        BooleanFlagOn(Process->DefaultHardErrorProcessing,
                                      SEM_NOALIGNMENTFAULTEXCEPT));

    /* Duplicate Parent Token */
    Status = PspInitializeProcessSecurity(Process, Parent, BaseToken, ChildPolicy, &OwnSecurity);
    if (!NT_SUCCESS(Status)) goto CleanupWithRef;

    /* Set default priority class */
    Process->PriorityClass = PROCESS_PRIORITY_CLASS_NORMAL;

    /* Check if we have a parent */
    if (Parent)
    {
        /* Check our priority class */
        if (Parent->PriorityClass == PROCESS_PRIORITY_CLASS_IDLE ||
            Parent->PriorityClass == PROCESS_PRIORITY_CLASS_BELOW_NORMAL)
        {
            /* Normalize it */
            Process->PriorityClass = Parent->PriorityClass;
        }

        /* Initialize object manager for the process */
        Status = ObInitProcess(Flags & PROCESS_CREATE_FLAGS_INHERIT_HANDLES ?
                               Parent : NULL,
                               Process,
                               InheritHandles,
                               InheritCount);
        if (!NT_SUCCESS(Status)) goto CleanupWithRef;
    }
    else
    {
        /* Do the second part of the boot process memory setup */
        Status = MmInitializeHandBuiltProcess2(Process);
        if (!NT_SUCCESS(Status)) goto CleanupWithRef;
    }

    /* Set success for now */
    Status = STATUS_SUCCESS;

    /* Check if this is a real user-mode process */
    if (HasImage)
    {
        /* Initialize the address space */
        Status = MmInitializeProcessAddressSpace(Process,
                                                 NULL,
                                                 SectionObject,
                                                 &Flags,
                                                 &Process->
                                                 SeAuditProcessCreationInfo.
                                                 ImageFileName);
        if (!NT_SUCCESS(Status)) goto CleanupWithRef;

        //
        // We need a PEB
        //
        NeedsPeb = TRUE;
    }
    else if (Parent)
    {
        /* Check if this is a child of the system process */
        if (Parent != PsInitialSystemProcess)
        {
            //
            // We need a PEB
            //
            NeedsPeb = TRUE;

            /* This is a clone! */
            ASSERTMSG("No support for cloning yet\n", FALSE);
        }
        else
        {
            /* This is the initial system process */
            Flags &= ~PROCESS_CREATE_FLAGS_LARGE_PAGES;
            Status = MmInitializeProcessAddressSpace(Process,
                                                     NULL,
                                                     NULL,
                                                     &Flags,
                                                     NULL);
            if (!NT_SUCCESS(Status)) goto CleanupWithRef;

            /* Create a dummy image file name */
            Process->SeAuditProcessCreationInfo.ImageFileName =
                ExAllocatePoolWithTag(PagedPool,
                                      sizeof(OBJECT_NAME_INFORMATION),
                                      TAG_SEPA);
            if (!Process->SeAuditProcessCreationInfo.ImageFileName)
            {
                /* Fail */
                Status = STATUS_INSUFFICIENT_RESOURCES;
                goto CleanupWithRef;
            }

            /* Zero it out */
            RtlZeroMemory(Process->SeAuditProcessCreationInfo.ImageFileName,
                          sizeof(OBJECT_NAME_INFORMATION));
        }
    }

#if MI_TRACE_PFNS
    /* Copy the process name now that we have it */
    memcpy(MiGetPfnEntry(Process->Pcb.DirectoryTableBase[0] >> PAGE_SHIFT)->ProcessName, Process->ImageFileName, 16);
    if (Process->Pcb.DirectoryTableBase[1]) memcpy(MiGetPfnEntry(Process->Pcb.DirectoryTableBase[1] >> PAGE_SHIFT)->ProcessName, Process->ImageFileName, 16);
    if (Process->WorkingSetPage) memcpy(MiGetPfnEntry(Process->WorkingSetPage)->ProcessName, Process->ImageFileName, 16);
#endif

    /* Check if we have a section object and map the system DLL */
    if (SectionObject) PspMapSystemDll(Process, NULL, FALSE);

    /* Set scheduling parameters before the process can be opened by PID */
    Process->Pcb.BasePriority =
        (SCHAR)PspComputeQuantumAndPriority(Process,
                                            PsProcessPriorityBackground,
                                            &Quantum);
    Process->Pcb.QuantumReset = Quantum;

    /* Create a handle for the Process */
    CidEntry.Object = Process;
    CidEntry.GrantedAccess = 0;
    Process->UniqueProcessId = ExCreateHandle(PspCidTable, &CidEntry);
    if (!Process->UniqueProcessId)
    {
        /* Fail */
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto CleanupWithRef;
    }

    /* Set the handle table PID */
    Process->ObjectTable->UniqueProcessId = Process->UniqueProcessId;

    /* Check if we need to audit */
    if (SeDetailedAuditingWithToken(NULL)) SeAuditProcessCreate(Process);

    if (Parent && Parent->Job)
    {
        PEJOB Leaf = Parent->Job;
        PEJOB Job = Leaf;
        BOOLEAN Breakaway = BooleanFlagOn(Flags, PROCESS_CREATE_FLAGS_BREAKAWAY);

        while (Job)
        {
            if (!FlagOn(Job->LimitFlags, JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK) &&
                !(Breakaway && FlagOn(Job->LimitFlags, JOB_OBJECT_LIMIT_BREAKAWAY_OK)))
            {
                if (Breakaway && Job == Leaf)
                {
                    Status = STATUS_ACCESS_DENIED;
                    goto CleanupWithRef;
                }

                Status = PspAssignProcessToJob(Process, Job);
                if (!NT_SUCCESS(Status))
                    goto CleanupWithRef;
                break;
            }
            Job = Job->ParentJob;
        }
    }

    /* Create PEB only for User-Mode Processes */
    if ((Parent) && (NeedsPeb))
    {
        //
        // Set up the initial PEB
        //
        RtlZeroMemory(&InitialPeb, sizeof(INITIAL_PEB));
        InitialPeb.Mutant = (HANDLE)-1;
        InitialPeb.ImageUsesLargePages = 0; // FIXME: Not yet supported

        //
        // Create it only if we have an image section
        //
        if (HasImage)
        {
            //
            // Create it
            //
            Status = MmCreatePeb(Process, &InitialPeb, &Process->Peb);
            if (!NT_SUCCESS(Status)) goto CleanupWithRef;
        }
        else
        {
            //
            // We have to clone it
            //
            ASSERTMSG("No support for cloning yet\n", FALSE);
        }

    }

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&Process->ProcessLock);

    /*
     * Account for quantum table changes and inherited job scheduling
     * (under the active process lock so that the new process doesn't
     *  miss a quantum table update)
     */
    ExAcquirePushLockExclusive(&PspActiveProcessLock);

    Quantum = PspComputeQuantum(Process,
                                 Process->Vm.Flags.MemoryPriority != MEMORY_PRIORITY_BACKGROUND);
    KeSetQuantumProcess(&Process->Pcb, Quantum);
    InsertTailList(&PsActiveProcessHead, &Process->ActiveProcessLinks);

    ExReleasePushLockExclusive(&PspActiveProcessLock);

    ExReleasePushLockExclusive(&Process->ProcessLock);
    KeLeaveCriticalRegion();

    /*
     * The handle is granted as the system for children of the system process,
     * as the new process when it got a token of its own, else as the creator.
     */
    if (Parent && Parent == PsInitialSystemProcess)
        AccessSubject = Parent;
    else if (OwnSecurity)
        AccessSubject = Process;
    else
        AccessSubject = CurrentProcess;

    /* Create an access state, without the creator's impersonation */
    Status = SeCreateAccessStateEx(NULL,
                                   AccessSubject,
                                   &LocalAccessState,
                                   &AuxData,
                                   DesiredAccess,
                                   &PsProcessType->TypeInfo.GenericMapping);
    if (!NT_SUCCESS(Status)) goto CleanupWithRef;

    /* Insert the Process into the Object Directory */
    Status = ObInsertObject(Process,
                            AccessState,
                            DesiredAccess,
                            1,
                            NULL,
                            &hProcess);

    /* Free the access state */
    if (AccessState) SeDeleteAccessState(AccessState);

    /* Cleanup on failure */
    if (!NT_SUCCESS(Status)) goto Cleanup;

    /* Check if we have a parent other then the initial system process */
    Process->GrantedAccess = PROCESS_TERMINATE;
    if ((Parent) && (Parent != PsInitialSystemProcess))
    {
        /* Get the process's SD */
        Status = ObGetObjectSecurity(Process,
                                     &SecurityDescriptor,
                                     &SdAllocated);
        if (!NT_SUCCESS(Status))
        {
            /* We failed, close the handle and clean up */
            ObCloseHandle(hProcess, PreviousMode);
            goto CleanupWithRef;
        }

        /* Create the subject context */
        SubjectContext.ProcessAuditId = Process;
        SubjectContext.PrimaryToken = PsReferencePrimaryToken(Process);
        SubjectContext.ClientToken = NULL;

        /* Do the access check */
        Result = SeAccessCheck(SecurityDescriptor,
                               &SubjectContext,
                               FALSE,
                               MAXIMUM_ALLOWED,
                               0,
                               NULL,
                               &PsProcessType->TypeInfo.GenericMapping,
                               PreviousMode,
                               &Process->GrantedAccess,
                               &AccessStatus);

        /* Dereference the token and let go the SD */
        ObFastDereferenceObject(&Process->Token,
                                SubjectContext.PrimaryToken);
        ObReleaseObjectSecurity(SecurityDescriptor, SdAllocated);

        /* Remove access if it failed */
        if (!Result) Process->GrantedAccess = 0;

        /* Give the process some basic access */
        Process->GrantedAccess |= (PROCESS_VM_OPERATION |
                                   PROCESS_VM_READ |
                                   PROCESS_VM_WRITE |
                                   PROCESS_QUERY_INFORMATION |
                                   PROCESS_QUERY_LIMITED_INFORMATION |
                                   PROCESS_TERMINATE |
                                   PROCESS_CREATE_THREAD |
                                   PROCESS_DUP_HANDLE |
                                   PROCESS_CREATE_PROCESS |
                                   PROCESS_SET_INFORMATION |
                                   STANDARD_RIGHTS_ALL |
                                   PROCESS_SET_QUOTA);
    }
    else
    {
        /* Set full granted access */
        Process->GrantedAccess = PSP_PROCESS_ALL_ACCESS;
    }

    /* Set the Creation Time */
    KeQuerySystemTime(&Process->CreateTime);

    /* Publish the process before callbacks can look it up, after the first handle and access mask exist. */
    PspSetProcessFlag(Process, PSF_PROCESS_INSERTED_BIT);

    /* Run the Notification Routines, any of which may refuse the process */
    NotifyStatus = PspRunCreateProcessNotifyRoutines(Process, TRUE);
    if (!NT_SUCCESS(NotifyStatus))
    {
        ObCloseHandle(hProcess, PreviousMode);
        PsTerminateProcess(Process, NotifyStatus);
        Status = NotifyStatus;
        goto CleanupWithRef;
    }

    /* If 12 processes have been created, enough of user-mode is ready */
    if (++ProcessCount == 12) Ki386PerfEnd();

    *ProcessHandle = hProcess;
    if (SecuredAsSelf)
        *SecuredAsSelf = (AccessSubject == Process);
    if (CreatedProcess)
    {
        ObReferenceObject(Process);
        *CreatedProcess = Process;
    }

CleanupWithRef:
    /*
     * Dereference the process. For failures, kills the process and does
     * cleanup present in PspDeleteProcess. For success, kills the extra
     * reference added by ObInsertObject.
     */
    ObDereferenceObject(Process);

Cleanup:
    /* Return status to caller */
    return Status;
}

NTSTATUS
NTAPI
PspCreateProcess(
    _Out_ PHANDLE ProcessHandle,
    _In_ ACCESS_MASK DesiredAccess,
    _In_opt_ POBJECT_ATTRIBUTES ObjectAttributes,
    _In_opt_ HANDLE ParentProcess,
    _In_ ULONG Flags,
    _In_opt_ HANDLE SectionHandle,
    _In_opt_ HANDLE DebugPort,
    _In_opt_ HANDLE ExceptionPort,
    _In_ BOOLEAN InJob)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PETHREAD CurrentThread = PsGetCurrentThread();
    PEPROCESS Parent = NULL, Process;
    PSECTION SectionObject = NULL;
    PDEBUG_OBJECT DebugObject = NULL;
    PVOID ExceptionPortObject = NULL;
    HANDLE hProcess;
    NTSTATUS Status;

    PAGED_CODE();

    /* Validate flags, a session of its own is only possible through this path */
    if (Flags & ~(PROCESS_CREATE_FLAGS_LEGAL_MASK | PROCESS_CREATE_FLAGS_CREATE_SESSION))
        return STATUS_INVALID_PARAMETER;

    /* Only the session leader or a caller holding the load driver privilege starts a session */
    if ((Flags & PROCESS_CREATE_FLAGS_CREATE_SESSION) &&
        !MmIsSessionLeaderProcess(PsGetCurrentProcess()))
    {
        SEP_ACQUIRED_PRIVILEGE Acquired;
        BOOLEAN Allowed;
        BOOLEAN Enabled = FALSE;

        /* The privilege is enabled only for the check, the caller's token stays as it was */
        if (PreviousMode != KernelMode)
            Enabled = NT_SUCCESS(SepAcquirePrivilege(SeLoadDriverPrivilege, &Acquired));

        Allowed = SeSinglePrivilegeCheck(SeLoadDriverPrivilege, PreviousMode);

        if (Enabled)
            SepReleasePrivilege(&Acquired);

        if (!Allowed)
            return STATUS_PRIVILEGE_NOT_HELD;
    }

    if (ParentProcess)
    {
        Status = ObReferenceObjectByHandle(ParentProcess,
                                           PROCESS_CREATE_PROCESS,
                                           PsProcessType,
                                           PreviousMode,
                                           (PVOID*)&Parent,
                                           NULL);
        if (!NT_SUCCESS(Status)) return Status;

        /* A process that must stay in a job needs a parent with one */
        if ((InJob) && (!Parent->Job))
        {
            ObDereferenceObject(Parent);
            return STATUS_INVALID_PARAMETER;
        }
    }

    if (SectionHandle)
    {
        Status = ObReferenceObjectByHandle(SectionHandle,
                                           SECTION_MAP_EXECUTE,
                                           MmSectionObjectType,
                                           PreviousMode,
                                           (PVOID*)&SectionObject,
                                           NULL);
        if (!NT_SUCCESS(Status)) goto Quit;
    }

    if (DebugPort)
    {
        Status = ObReferenceObjectByHandle(DebugPort,
                                           DEBUG_OBJECT_ADD_REMOVE_PROCESS,
                                           DbgkDebugObjectType,
                                           PreviousMode,
                                           (PVOID*)&DebugObject,
                                           NULL);
        if (!NT_SUCCESS(Status)) goto Quit;
    }

    if (ExceptionPort)
    {
        Status = ObReferenceObjectByHandle(ExceptionPort,
                                           PORT_ALL_ACCESS,
                                           LpcPortObjectType,
                                           PreviousMode,
                                           &ExceptionPortObject,
                                           NULL);
        if (!NT_SUCCESS(Status)) goto Quit;
    }

    /* The core consumes the section, debug and exception port references */
    Status = PspCreateProcessCore(&hProcess,
                                  DesiredAccess,
                                  ObjectAttributes,
                                  Parent,
                                  Flags,
                                  SectionObject,
                                  DebugObject,
                                  ExceptionPortObject,
                                  NULL,
                                  0,
                                  NULL,
                                  0,
                                  &Process,
                                  NULL);
    SectionObject = NULL;
    DebugObject = NULL;
    ExceptionPortObject = NULL;
    if (!NT_SUCCESS(Status)) goto Quit;

    /* Protect against bad user-mode pointer */
    _SEH2_TRY
    {
        /* Hacky way of returning the PEB to the user-mode creator */
        if ((Process->Peb) && (CurrentThread->Tcb.Teb))
        {
            CurrentThread->Tcb.Teb->NtTib.ArbitraryUserPointer = Process->Peb;
        }

        /* Save the process handle */
        *ProcessHandle = hProcess;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    ObDereferenceObject(Process);

Quit:
    if (ExceptionPortObject)
        ObDereferenceObject(ExceptionPortObject);
    if (DebugObject)
        ObDereferenceObject(DebugObject);
    if (SectionObject)
        ObDereferenceObject(SectionObject);
    if (Parent)
        ObDereferenceObject(Parent);
    return Status;
}

/* PUBLIC FUNCTIONS **********************************************************/

/*
 * @implemented
 */
NTSTATUS
NTAPI
PsCreateSystemProcess(OUT PHANDLE ProcessHandle,
                      IN ACCESS_MASK DesiredAccess,
                      IN POBJECT_ATTRIBUTES ObjectAttributes)
{
    /* Call the internal API */
    return PspCreateProcess(ProcessHandle,
                            DesiredAccess,
                            ObjectAttributes,
                            NULL,
                            0,
                            NULL,
                            NULL,
                            NULL,
                            FALSE);
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
PsLookupProcessByProcessId(IN HANDLE ProcessId,
                           OUT PEPROCESS *Process)
{
    PHANDLE_TABLE_ENTRY CidEntry;
    PEPROCESS FoundProcess;
    NTSTATUS Status = STATUS_INVALID_PARAMETER;
    PAGED_CODE();
    PSTRACE(PS_PROCESS_DEBUG, "ProcessId: %p\n", ProcessId);
    KeEnterCriticalRegion();

    /* Get the CID Handle Entry */
    CidEntry = ExMapHandleToPointer(PspCidTable, ProcessId);
    if (CidEntry)
    {
        /* Get the Process */
        FoundProcess = CidEntry->Object;

        /* A reserved PID alone does not make the process available for opens. */
        if (FoundProcess->Pcb.Header.Type == ProcessObject &&
            (ReadULongAcquire(&FoundProcess->Flags) & PSF_PROCESS_INSERTED_BIT))
        {
            /* Safe Reference and return it */
            if (ObReferenceObjectSafe(FoundProcess))
            {
                *Process = FoundProcess;
                Status = STATUS_SUCCESS;
            }
        }

        /* Unlock the Entry */
        ExUnlockHandleTableEntry(PspCidTable, CidEntry);
    }

    /* Return to caller */
    KeLeaveCriticalRegion();
    return Status;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
PsLookupProcessThreadByCid(IN PCLIENT_ID Cid,
                           OUT PEPROCESS *Process OPTIONAL,
                           OUT PETHREAD *Thread)
{
    PHANDLE_TABLE_ENTRY CidEntry;
    PETHREAD FoundThread;
    NTSTATUS Status = STATUS_INVALID_CID;
    PAGED_CODE();
    PSTRACE(PS_PROCESS_DEBUG, "Cid: %p\n", Cid);
    KeEnterCriticalRegion();

    /* Get the CID Handle Entry */
    CidEntry = ExMapHandleToPointer(PspCidTable, Cid->UniqueThread);
    if (CidEntry)
    {
        /* Get the Process */
        FoundThread = CidEntry->Object;

        /* Make sure it's really a thread and this process' */
        if ((FoundThread->Tcb.Header.Type == ThreadObject) &&
            (FoundThread->Cid.UniqueProcess == Cid->UniqueProcess))
        {
            /* Safe Reference and return it */
            if (ObReferenceObjectSafe(FoundThread))
            {
                *Thread = FoundThread;
                Status = STATUS_SUCCESS;

                /* Check if we should return the Process too */
                if (Process)
                {
                    /* Return it and reference it */
                    *Process = FoundThread->ThreadsProcess;
                    ObReferenceObject(*Process);
                }
            }
        }

        /* Unlock the Entry */
        ExUnlockHandleTableEntry(PspCidTable, CidEntry);
    }

    /* Return to caller */
    KeLeaveCriticalRegion();
    return Status;
}

/*
 * @implemented
 */
LARGE_INTEGER
NTAPI
PsGetProcessExitTime(VOID)
{
    return PsGetCurrentProcess()->ExitTime;
}

/*
 * @implemented
 */
LONGLONG
NTAPI
PsGetProcessCreateTimeQuadPart(PEPROCESS Process)
{
    return Process->CreateTime.QuadPart;
}

/*
 * @implemented
 */
PVOID
NTAPI
PsGetProcessDebugPort(PEPROCESS Process)
{
    return Process->DebugPort;
}

/*
 * @implemented
 */
BOOLEAN
NTAPI
PsGetProcessExitProcessCalled(PEPROCESS Process)
{
    return (BOOLEAN)Process->ProcessExiting;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
PsGetProcessExitStatus(PEPROCESS Process)
{
    return Process->ExitStatus;
}

/*
 * @implemented
 */
HANDLE
NTAPI
PsGetProcessId(PEPROCESS Process)
{
    return (HANDLE)Process->UniqueProcessId;
}

/*
 * @implemented
 */
LPSTR
NTAPI
PsGetProcessImageFileName(PEPROCESS Process)
{
    return (LPSTR)Process->ImageFileName;
}

/*
 * @implemented
 */
HANDLE
NTAPI
PsGetProcessInheritedFromUniqueProcessId(PEPROCESS Process)
{
    return Process->InheritedFromUniqueProcessId;
}

/*
 * @implemented
 */
PEJOB
NTAPI
PsGetProcessJob(PEPROCESS Process)
{
    return Process->Job;
}

/*
 * @implemented
 */
PPEB
NTAPI
PsGetProcessPeb(PEPROCESS Process)
{
    return Process->Peb;
}

/*
 * @implemented
 */
ULONG
NTAPI
PsGetProcessPriorityClass(PEPROCESS Process)
{
    return Process->PriorityClass;
}

/*
 * @implemented
 */
HANDLE
NTAPI
PsGetCurrentProcessId(VOID)
{
    return (HANDLE)PsGetCurrentProcess()->UniqueProcessId;
}

/*
 * @implemented
 */
ULONG
NTAPI
PsGetCurrentProcessSessionId(VOID)
{
    return MmGetSessionId(PsGetCurrentProcess());
}

/*
 * @implemented
 */
PVOID
NTAPI
PsGetProcessSectionBaseAddress(PEPROCESS Process)
{
    return Process->SectionBaseAddress;
}

/*
 * @implemented
 */
PVOID
NTAPI
PsGetProcessSecurityPort(PEPROCESS Process)
{
    return Process->SecurityPort;
}

/*
 * @implemented
 */
ULONG
NTAPI
PsGetProcessSessionId(IN PEPROCESS Process)
{
    return MmGetSessionId(Process);
}

/*
 * @implemented
 */
ULONG
NTAPI
PsGetProcessSessionIdEx(IN PEPROCESS Process)
{
    return MmGetSessionIdEx(Process);
}

/*
 * @implemented
 */
PVOID
NTAPI
PsGetCurrentProcessWin32Process(VOID)
{
    return PsGetCurrentProcess()->Win32Process;
}

/*
 * @implemented
 */
PVOID
NTAPI
PsGetProcessWin32Process(PEPROCESS Process)
{
    return Process->Win32Process;
}

/**
 * @brief
 * Returns the DirectX graphics kernel state of a process.
 *
 * @param[in] Process
 * The process to query.
 *
 * @return
 * The pointer last stored with PsSetProcessDxgProcess(), or NULL.
 */
PVOID
NTAPI
PsGetProcessDxgProcess(
    _In_ PEPROCESS Process)
{
    return Process->DxgProcess;
}

/**
 * @brief
 * Stores the DirectX graphics kernel state of a process.
 *
 * @param[in] Process
 * The process to update.
 *
 * @param[in] DxgProcess
 * The new state. The caller serializes updates.
 */
VOID
NTAPI
PsSetProcessDxgProcess(
    _In_ PEPROCESS Process,
    _In_opt_ PVOID DxgProcess)
{
    Process->DxgProcess = DxgProcess;
}

#ifdef _WIN64
/**
 * @brief
 * Returns the WOW64 state of a process.
 *
 * @param[in] Process
 * The process to query.
 *
 * @return
 * The WOW64 state, or NULL for a native process.
 */
PVOID
NTAPI
PsGetProcessWow64Process(
    _In_ PEPROCESS Process)
{
    return Process->Wow64Process;
}
#endif

/* The machine a process runs natively, the one a process without WoW64 reports */
#if defined(_M_ARM64)
#define PSP_NATIVE_MACHINE IMAGE_FILE_MACHINE_ARM64
#elif defined(_M_AMD64)
#define PSP_NATIVE_MACHINE IMAGE_FILE_MACHINE_AMD64
#else
#define PSP_NATIVE_MACHINE IMAGE_FILE_MACHINE_I386
#endif

/**
 * @brief
 * Returns the machine type of the image a process runs.
 *
 * @remarks
 * ReactOS starts only native processes, so this is the native machine.
 */
USHORT
NTAPI
PsGetProcessMachine(
    _In_ PEPROCESS Process)
{
    UNREFERENCED_PARAMETER(Process);
    return PSP_NATIVE_MACHINE;
}

/**
 * @brief
 * Returns the machine a WoW64 process emulates, or the native machine for any other process.
 */
USHORT
NTAPI
PsWow64GetProcessMachine(
    _In_ PEPROCESS Process)
{
#ifdef _WIN64
    /* The only WoW64 layer ReactOS has runs 32-bit x86 code */
    if (Process->Wow64Process)
        return IMAGE_FILE_MACHINE_I386;
#else
    UNREFERENCED_PARAMETER(Process);
#endif
    return PSP_NATIVE_MACHINE;
}

/**
 * @brief
 * Tells whether a process is protected.
 *
 * @param[in] Process
 * The process to query.
 *
 * @return
 * FALSE. Processes do not carry a protection level.
 */
BOOLEAN
NTAPI
PsIsProtectedProcess(
    _In_ PEPROCESS Process)
{
    UNREFERENCED_PARAMETER(Process);
    return FALSE;
}

/**
 * @brief
 * Tells whether a process is a protected process light.
 *
 * @param[in] Process
 * The process to query.
 *
 * @return
 * FALSE. Processes do not carry a protection level.
 */
BOOLEAN
NTAPI
PsIsProtectedProcessLight(
    _In_ PEPROCESS Process)
{
    UNREFERENCED_PARAMETER(Process);
    return FALSE;
}

/**
 * @brief
 * Tells whether a process gave up its commit charge while frozen.
 *
 * @param[in] Process
 * The process to query.
 *
 * @return
 * FALSE. Processes never relinquish their commit charge.
 */
BOOLEAN
NTAPI
PsIsProcessCommitRelinquished(
    _In_ PEPROCESS Process)
{
    UNREFERENCED_PARAMETER(Process);
    return FALSE;
}

/*
 * @implemented
 */
PVOID
NTAPI
PsGetProcessWin32WindowStation(PEPROCESS Process)
{
    return Process->Win32WindowStation;
}

/*
 * @implemented
 */
BOOLEAN
NTAPI
PsIsProcessBeingDebugged(PEPROCESS Process)
{
    return Process->DebugPort != NULL;
}

/*
 * @implemented
 */
BOOLEAN
NTAPI
PsIsSystemProcess(IN PEPROCESS Process)
{
    /* Return if this is the System Process */
    return Process == PsInitialSystemProcess;
}

/*
 * @implemented
 */
VOID
NTAPI
PsSetProcessPriorityClass(PEPROCESS Process,
                          ULONG PriorityClass)
{
    Process->PriorityClass = (UCHAR)PriorityClass;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
PsSetProcessSecurityPort(PEPROCESS Process,
                         PVOID SecurityPort)
{
    Process->SecurityPort = SecurityPort;
    return STATUS_SUCCESS;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
PsSetProcessWin32Process(
    _Inout_ PEPROCESS Process,
    _In_opt_ PVOID Win32Process,
    _In_opt_ PVOID OldWin32Process)
{
    NTSTATUS Status;

    /* Assume success */
    Status = STATUS_SUCCESS;

    /* Lock the process */
    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&Process->ProcessLock);

    /* Check if we set a new win32 process */
    if (Win32Process != NULL)
    {
        /* Check if the process is in the right state */
        if (((Process->Flags & PSF_PROCESS_DELETE_BIT) == 0) &&
            (Process->Win32Process == NULL))
        {
            /* Set the new win32 process */
            Process->Win32Process = Win32Process;
        }
        else
        {
            /* Otherwise fail */
            Status = STATUS_PROCESS_IS_TERMINATING;
        }
    }
    else
    {
        /* Reset the win32 process, did the caller specify the correct old value? */
        if (Process->Win32Process == OldWin32Process)
        {
            /* Yes, so reset the win32 process to NULL */
            Process->Win32Process = NULL;
        }
        else
        {
            /* Otherwise fail */
            Status = STATUS_UNSUCCESSFUL;
        }
    }

    /* Unlock the process */
    ExReleasePushLockExclusive(&Process->ProcessLock);
    KeLeaveCriticalRegion();

    return Status;
}

/*
 * @implemented
 */
VOID
NTAPI
PsSetProcessWindowStation(PEPROCESS Process,
                          PVOID WindowStation)
{
    Process->Win32WindowStation = WindowStation;
}

/**
 * Updates the process base priority and quantum according to its
 * priority class and scheduling mode.
 *
 * @pre The caller must hold ProcessLock exclusively.
 */
VOID
NTAPI
PspSetProcessPriorityAndQuantum(_In_ PEPROCESS Process,
                                _In_ PSPROCESSPRIORITYMODE Mode)
{
    UCHAR Quantum;
    ULONG Priority;
    PSTRACE(PS_PROCESS_DEBUG, "Process: %p Mode: %lx\n", Process, Mode);

    /* Compute quantum and priority */
    Priority = PspComputeQuantumAndPriority(Process, Mode, &Quantum);

    /* Set them */
    KeSetPriorityAndQuantumProcess(&Process->Pcb, Priority, Quantum);
}

/**
 * Sets the process base priority, quantum and memory priority
 * according to its priority class and scheduling mode.
 *
 * @param Process
 *     Pointer to the process whose scheduling parameters are to be updated.
 *
 * @param Mode
 *     Specifies the foreground, background or spinning scheduling mode.
 *
 * @pre The caller must _not_ hold ProcessLock.
 */
VOID
NTAPI
PsSetProcessPriorityByClass(IN PEPROCESS Process,
                            IN PSPROCESSPRIORITYMODE Mode)
{
    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&Process->ProcessLock);

    PspSetProcessPriorityAndQuantum(Process, Mode);

    ExReleasePushLockExclusive(&Process->ProcessLock);
    KeLeaveCriticalRegion();
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
NtCreateProcessEx(OUT PHANDLE ProcessHandle,
                  IN ACCESS_MASK DesiredAccess,
                  IN POBJECT_ATTRIBUTES ObjectAttributes OPTIONAL,
                  IN HANDLE ParentProcess,
                  IN ULONG Flags,
                  IN HANDLE SectionHandle OPTIONAL,
                  IN HANDLE DebugPort OPTIONAL,
                  IN HANDLE ExceptionPort OPTIONAL,
                  IN BOOLEAN InJob)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    NTSTATUS Status;
    PAGED_CODE();
    PSTRACE(PS_PROCESS_DEBUG,
            "ParentProcess: %p Flags: %lx\n", ParentProcess, Flags);

    /* Check if we came from user mode */
    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            /* Probe process handle */
            ProbeForWriteHandle(ProcessHandle);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Return the exception code */
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }

    /* Make sure there's a parent process */
    if (!ParentProcess)
    {
        /* Can't create System Processes like this */
        Status = STATUS_INVALID_PARAMETER;
    }
    else
    {
        /* Create a user Process */
        Status = PspCreateProcess(ProcessHandle,
                                  DesiredAccess,
                                  ObjectAttributes,
                                  ParentProcess,
                                  Flags,
                                  SectionHandle,
                                  DebugPort,
                                  ExceptionPort,
                                  InJob);
    }

    /* Return Status */
    return Status;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
NtCreateProcess(OUT PHANDLE ProcessHandle,
                IN ACCESS_MASK DesiredAccess,
                IN POBJECT_ATTRIBUTES ObjectAttributes OPTIONAL,
                IN HANDLE ParentProcess,
                IN BOOLEAN InheritObjectTable,
                IN HANDLE SectionHandle OPTIONAL,
                IN HANDLE DebugPort OPTIONAL,
                IN HANDLE ExceptionPort OPTIONAL)
{
    ULONG Flags = 0;
    PSTRACE(PS_PROCESS_DEBUG,
            "Parent: %p Attributes: %p\n", ParentProcess, ObjectAttributes);

    /* Set new-style flags */
    if ((ULONG_PTR)SectionHandle & 1) Flags |= PROCESS_CREATE_FLAGS_BREAKAWAY;
    if ((ULONG_PTR)DebugPort & 1) Flags |= PROCESS_CREATE_FLAGS_NO_DEBUG_INHERIT;
    if (InheritObjectTable) Flags |= PROCESS_CREATE_FLAGS_INHERIT_HANDLES;

    /* Call the new API */
    return NtCreateProcessEx(ProcessHandle,
                             DesiredAccess,
                             ObjectAttributes,
                             ParentProcess,
                             Flags,
                             SectionHandle,
                             DebugPort,
                             ExceptionPort,
                             FALSE);
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
NtOpenProcess(OUT PHANDLE ProcessHandle,
              IN ACCESS_MASK DesiredAccess,
              IN POBJECT_ATTRIBUTES ObjectAttributes,
              IN PCLIENT_ID ClientId)
{
    KPROCESSOR_MODE PreviousMode = KeGetPreviousMode();
    CLIENT_ID SafeClientId;
    ULONG Attributes = 0;
    HANDLE hProcess;
    BOOLEAN HasObjectName = FALSE;
    PETHREAD Thread = NULL;
    PEPROCESS Process = NULL;
    NTSTATUS Status;
    ACCESS_STATE AccessState;
    AUX_ACCESS_DATA AuxData;
    PAGED_CODE();
    PSTRACE(PS_PROCESS_DEBUG,
            "ClientId: %p Attributes: %p\n", ClientId, ObjectAttributes);

    /* Check if we were called from user mode */
    if (PreviousMode != KernelMode)
    {
        /* Enter SEH for probing */
        _SEH2_TRY
        {
            /* Probe the thread handle */
            ProbeForWriteHandle(ProcessHandle);

            /* Check for a CID structure */
            if (ClientId)
            {
                /* Probe and capture it */
                ProbeForRead(ClientId, sizeof(CLIENT_ID), sizeof(ULONG));
                SafeClientId = *ClientId;
                ClientId = &SafeClientId;
            }

            /*
             * Just probe the object attributes structure, don't capture it
             * completely. This is done later if necessary
             */
            ProbeForRead(ObjectAttributes,
                         sizeof(OBJECT_ATTRIBUTES),
                         sizeof(ULONG));
            HasObjectName = (ObjectAttributes->ObjectName != NULL);

            /* Validate user attributes */
            Attributes = ObpValidateAttributes(ObjectAttributes->Attributes, PreviousMode);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Return the exception code */
            _SEH2_YIELD(return _SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }
    else
    {
        /* Otherwise just get the data directly */
        HasObjectName = (ObjectAttributes->ObjectName != NULL);

        /* Still have to sanitize attributes */
        Attributes = ObpValidateAttributes(ObjectAttributes->Attributes, PreviousMode);
    }

    /* Can't pass both, fail */
    if ((HasObjectName) && (ClientId)) return STATUS_INVALID_PARAMETER_MIX;

    /* Create an access state */
    Status = SeCreateAccessState(&AccessState,
                                 &AuxData,
                                 DesiredAccess,
                                 &PsProcessType->TypeInfo.GenericMapping);
    if (!NT_SUCCESS(Status)) return Status;

    /* Check if this is a debugger */
    if (SeSinglePrivilegeCheck(SeDebugPrivilege, PreviousMode))
    {
        /* Did he want full access? */
        if (AccessState.RemainingDesiredAccess & MAXIMUM_ALLOWED)
        {
            /* Give it to him */
            AccessState.PreviouslyGrantedAccess |= PSP_PROCESS_ALL_ACCESS;
        }
        else
        {
            /* Otherwise just give every other access he could want */
            AccessState.PreviouslyGrantedAccess |=
                AccessState.RemainingDesiredAccess;
        }

        /* The caller desires nothing else now */
        AccessState.RemainingDesiredAccess = 0;
    }

    /* Open by name if one was given */
    if (HasObjectName)
    {
        /* Open it */
        Status = ObOpenObjectByName(ObjectAttributes,
                                    PsProcessType,
                                    PreviousMode,
                                    &AccessState,
                                    0,
                                    NULL,
                                    &hProcess);

        /* Get rid of the access state */
        SeDeleteAccessState(&AccessState);
    }
    else if (ClientId)
    {
        /* Open by Thread ID */
        if (ClientId->UniqueThread)
        {
            /* Get the Process */
            Status = PsLookupProcessThreadByCid(ClientId, &Process, &Thread);
        }
        else
        {
            /* Get the Process */
            Status = PsLookupProcessByProcessId(ClientId->UniqueProcess,
                                                &Process);
        }

        /* Check if we didn't find anything */
        if (!NT_SUCCESS(Status))
        {
            /* Get rid of the access state and return */
            SeDeleteAccessState(&AccessState);
            return Status;
        }

        /* Open the Process Object */
        Status = ObOpenObjectByPointer(Process,
                                       Attributes,
                                       &AccessState,
                                       0,
                                       PsProcessType,
                                       PreviousMode,
                                       &hProcess);

        /* Delete the access state */
        SeDeleteAccessState(&AccessState);

        /* Dereference the thread if we used it */
        if (Thread) ObDereferenceObject(Thread);

        /* Dereference the Process */
        ObDereferenceObject(Process);
    }
    else
    {
        /* neither an object name nor a client id was passed */
        return STATUS_INVALID_PARAMETER_MIX;
    }

    /* Check for success */
    if (NT_SUCCESS(Status))
    {
        /* Use SEH for write back */
        _SEH2_TRY
        {
            /* Write back the handle */
            *ProcessHandle = hProcess;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Get the exception code */
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    /* Return status */
    return Status;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
ULONG64
PsQueryTotalCycleTimeProcess(
    _Inout_ PEPROCESS Process,
    _Out_ PULONG64 CycleTimeStamp)
{
    ULONG64 CurrentCycleTime, TotalCycleTime;
    KIRQL OldIrql;

    /* Raise IRQL, so we stay on the same processor */
    OldIrql = KeRaiseIrqlToDpcLevel();

#ifdef CONFIG_SMP
    // FIXME should send an IPI to all processors running this process to update
    // their cycle times.
#endif

    /* Get the current cycle time */
    CurrentCycleTime = KxQueryProcessorCycleTime();

    /* Get the process' cycle time */
    TotalCycleTime = Process->CycleTime;

    /* Check if this is the current process */
    if (Process == PsGetCurrentProcess())
    {
        /* Add the additional cycle time from the current thread */
        TotalCycleTime += CurrentCycleTime - KeGetCurrentPrcb()->StartCycles;
    }

    /* Lower IRQL */
    KeLowerIrql(OldIrql);

    /* Return the current cycle time as the time stamp */
    if (CycleTimeStamp)
    {
        *CycleTimeStamp = CurrentCycleTime;
    }

    /* Return the total cycle time */
    return TotalCycleTime;
}

NTSTATUS
NTAPI
NtGetNextProcess(
    _In_opt_ HANDLE ProcessHandle,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ ULONG HandleAttributes,
    _In_ ULONG Flags,
    _Out_ PHANDLE NewProcessHandle)
{
    KPROCESSOR_MODE PreviousMode = KeGetPreviousMode();
    PEPROCESS Process, NextProcess;
    HANDLE NextProcessHandle;
    BOOLEAN Reverse = FALSE;
    NTSTATUS Status;
    PAGED_CODE();

    /* Enter SEH for probing */
    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
            ProbeForWriteHandle(NewProcessHandle);
        *NewProcessHandle = NULL;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        DPRINT1("Exception while accessing NewProcessHandle\n");
        return _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    /* Only allowed flag is PROCESS_GET_NEXT_FLAGS_PREVIOUS_PROCESS */
    if (Flags & ~PROCESS_GET_NEXT_FLAGS_PREVIOUS_PROCESS)
    {
        DPRINT1("Invalid flags %lx\n", Flags);
        return STATUS_INVALID_PARAMETER;
    }

    Reverse = BooleanFlagOn(Flags, PROCESS_GET_NEXT_FLAGS_PREVIOUS_PROCESS);

    /* Validate handle attributes */
    HandleAttributes = ObpValidateAttributes(HandleAttributes, PreviousMode);

    /* Check if the user passed a process handle */
    if (ProcessHandle != NULL)
    {
        /* Reference the processs */
        Status = ObReferenceObjectByHandle(ProcessHandle,
                                           PROCESS_QUERY_INFORMATION,
                                           PsProcessType,
                                           PreviousMode,
                                           (PVOID*)&Process,
                                           NULL);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Failed to reference process handle 0x%p\n", ProcessHandle);
            return Status;
        }
    }
    else
    {
        Process = NULL;
    }

    /* Get the next process (this will dereference the previous process) */
    NextProcess = PsGetNextProcessEx(Process, Reverse);

    /* Fail, if no process was found */
    if (NextProcess == NULL)
    {
        return STATUS_NO_MORE_ENTRIES;
    }

    /* Open the process object */
    Status = ObOpenObjectByPointer(NextProcess,
                                   HandleAttributes,
                                   NULL,
                                   DesiredAccess,
                                   PsProcessType,
                                   PreviousMode,
                                   &NextProcessHandle);

    /* Dereference the next process */
    ObDereferenceObject(NextProcess);

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to open next process object\n");
        return Status;
    }

    /* Return the new process handle */
    _SEH2_TRY
    {
        *NewProcessHandle = NextProcessHandle;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        DPRINT1("Exception while accessing NewProcessHandle\n");
        ObCloseHandle(NextProcessHandle, PreviousMode);
        return _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
NtGetNextThread(
    _In_ HANDLE ProcessHandle,
    _In_opt_ HANDLE ThreadHandle,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ ULONG HandleAttributes,
    _In_opt_ _Reserved_ ULONG Flags,
    _Out_ PHANDLE NewThreadHandle)
{
    KPROCESSOR_MODE PreviousMode = KeGetPreviousMode();
    PEPROCESS Process;
    PETHREAD Thread, NextThread;
    HANDLE NextThreadHandle;
    NTSTATUS Status;
    PAGED_CODE();

    /* Enter SEH for probing */
    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
            ProbeForWriteHandle(NewThreadHandle);
        *NewThreadHandle = NULL;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        DPRINT1("Exception while accessing NewThreadHandle\n");
        return _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    /* Flags is reserved and must be 0 */
    if (Flags != 0)
    {
        DPRINT1("Warning: NtGetNextThread Flags %lx\n", Flags);
        return STATUS_INVALID_PARAMETER;
    }

    /* Validate handle attributes */
    HandleAttributes = ObpValidateAttributes(HandleAttributes, PreviousMode);

    /* Reference the processs */
    Status = ObReferenceObjectByHandle(ProcessHandle,
                                       PROCESS_QUERY_INFORMATION,
                                       PsProcessType,
                                       PreviousMode,
                                       (PVOID*)&Process,
                                       NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to reference process handle 0x%p\n", ProcessHandle);
        return Status;
    }

    /* Check if the user passed a thread handle */
    if (ThreadHandle != NULL)
    {
        /* Reference the thread */
        Status = ObReferenceObjectByHandle(ThreadHandle,
                                           THREAD_QUERY_LIMITED_INFORMATION,
                                           PsThreadType,
                                           PreviousMode,
                                           (PVOID*)&Thread,
                                           NULL);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Failed to reference thread handle 0x%p\n", ThreadHandle);
            ObDereferenceObject(Process);
            return Status;
        }
    }
    else
    {
        Thread = NULL;
    }

    /* Get the next thread (this will dereference the previous thread) */
    NextThread = PsGetNextProcessThread(Process, Thread);

    /* Dereference the process */
    ObDereferenceObject(Process);

    /* Fail, if no thread was found */
    if (NextThread == NULL)
    {
        return STATUS_NO_MORE_ENTRIES;
    }

    /* Open the Thread Object */
    Status = ObOpenObjectByPointer(NextThread,
                                   HandleAttributes,
                                   NULL,
                                   DesiredAccess,
                                   PsThreadType,
                                   PreviousMode,
                                   &NextThreadHandle);

    /* Dereference the next thread */
    ObDereferenceObject(NextThread);

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to open next thread object\n");
        return Status;
    }

    /* Return the new thread handle */
    _SEH2_TRY
    {
        *NewThreadHandle = NextThreadHandle;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        DPRINT1("Exception while accessing NewThreadHandle\n");
        ObCloseHandle(NextThreadHandle, PreviousMode);
        return _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return STATUS_SUCCESS;
}

/* EOF */
