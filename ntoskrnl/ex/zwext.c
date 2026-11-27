/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Kernel mode entry points for services without a system call
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* What a memory partition reports about itself */
typedef struct _MEMORY_PARTITION_CONFIGURATION_INFORMATION
{
    ULONG Flags;
    ULONG NumaNode;
    ULONG Channel;
    ULONG NumberOfNumaNodes;
    SIZE_T ResidentAvailablePages;
    SIZE_T CommittedPages;
    SIZE_T CommitLimit;
    SIZE_T PeakCommitment;
    SIZE_T TotalNumberOfPages;
    SIZE_T AvailablePages;
    SIZE_T ZeroPages;
    SIZE_T FreePages;
    SIZE_T StandbyPages;
    SIZE_T StandbyPageCountByPriority[8];
    SIZE_T RepurposedPagesByPriority[8];
    SIZE_T MaximumCommitLimit;
    SIZE_T DonatedPagesToPartitions;
    ULONG PartitionId;
} MEMORY_PARTITION_CONFIGURATION_INFORMATION, *PMEMORY_PARTITION_CONFIGURATION_INFORMATION;

/* FUNCTIONS *****************************************************************/

/**
 * @brief Reserves or commits virtual memory with extended parameters.
 *
 * @remarks Only address requirements are understood. A highest ending address
 * becomes the matching number of zero bits, an alignment above the allocation
 * granularity or a lowest starting address is not supported.
 */
NTSTATUS
NTAPI
ZwAllocateVirtualMemoryEx(
    _In_ HANDLE ProcessHandle,
    _Inout_ PVOID *BaseAddress,
    _Inout_ PSIZE_T RegionSize,
    _In_ ULONG AllocationType,
    _In_ ULONG PageProtection,
    _Inout_updates_opt_(ExtendedParameterCount) PMEM_EXTENDED_PARAMETER ExtendedParameters,
    _In_ ULONG ExtendedParameterCount)
{
    PMEM_ADDRESS_REQUIREMENTS Requirements;
    ULONG_PTR Highest, ZeroBits = 0;
    ULONG i;

    for (i = 0; i < ExtendedParameterCount; i++)
    {
        if (ExtendedParameters[i].Type != MemExtendedParameterAddressRequirements)
            return STATUS_NOT_SUPPORTED;

        Requirements = ExtendedParameters[i].Pointer;
        if (Requirements->LowestStartingAddress ||
            (Requirements->Alignment > MM_ALLOCATION_GRANULARITY))
        {
            return STATUS_NOT_SUPPORTED;
        }

        /* Take as many zero bits as keep the allocation below the highest address */
        Highest = (ULONG_PTR)Requirements->HighestEndingAddress;
        if (Highest)
        {
            while ((MAXULONG_PTR >> ZeroBits) > Highest)
                ZeroBits++;
        }
    }

    return ZwAllocateVirtualMemory(ProcessHandle,
                                   BaseAddress,
                                   ZeroBits,
                                   RegionSize,
                                   AllocationType,
                                   PageProtection);
}

/**
 * @brief Flushes the cached data of a file.
 * @remarks Only a full flush is done, so any flags still flush everything.
 */
NTSTATUS
NTAPI
ZwFlushBuffersFileEx(
    _In_ HANDLE FileHandle,
    _In_ ULONG Flags,
    _In_reads_bytes_(ParametersSize) PVOID Parameters,
    _In_ ULONG ParametersSize,
    _Out_ PIO_STATUS_BLOCK IoStatusBlock)
{
    UNREFERENCED_PARAMETER(Flags);
    UNREFERENCED_PARAMETER(Parameters);
    UNREFERENCED_PARAMETER(ParametersSize);

    return ZwFlushBuffersFile(FileHandle, IoStatusBlock);
}

static LONG64 ExpWnfLastSequence;

/**
 * @brief
 * Creates a notification state name. The name carries its lifetime and
 * scope next to a sequence number nothing else uses.
 *
 * @remarks
 * Names are not secured and keep no type, so the type and descriptor are not used.
 */
NTSTATUS
NTAPI
ZwCreateWnfStateName(
    _Out_ PULONG64 StateName,
    _In_ ULONG NameLifetime,
    _In_ ULONG DataScope,
    _In_ BOOLEAN PersistData,
    _In_opt_ PVOID TypeId,
    _In_ ULONG MaximumStateSize,
    _In_ PSECURITY_DESCRIPTOR SecurityDescriptor)
{
    ULONG64 Sequence;

    UNREFERENCED_PARAMETER(TypeId);
    UNREFERENCED_PARAMETER(SecurityDescriptor);

    if (!StateName)
        return STATUS_INVALID_PARAMETER;

    *StateName = 0;
    if (NameLifetime > WnfTemporaryStateName ||
        DataScope > WnfDataScopeMachine ||
        MaximumStateSize > WNF_MAXIMUM_DATA_SIZE)
    {
        return STATUS_INVALID_PARAMETER;
    }

    Sequence = (ULONG64)InterlockedIncrement64(&ExpWnfLastSequence);
    *StateName = (1ULL | ((ULONG64)NameLifetime << 4) | ((ULONG64)DataScope << 6) |
                  ((ULONG64)(PersistData ? 1 : 0) << 10) | (Sequence << 11)) ^ WNF_STATE_KEY;
    return STATUS_SUCCESS;
}

/**
 * @brief Deletes a notification state name.
 */
NTSTATUS
NTAPI
ZwDeleteWnfStateName(
    _In_ PULONG64 StateName)
{
    UNREFERENCED_PARAMETER(StateName);
    return STATUS_NOT_FOUND;
}

/**
 * @brief Opens a memory partition.
 * @return STATUS_NOT_SUPPORTED, all memory belongs to the one system partition.
 */
NTSTATUS
NTAPI
ZwOpenPartition(
    _Out_ PHANDLE PartitionHandle,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ POBJECT_ATTRIBUTES ObjectAttributes)
{
    UNREFERENCED_PARAMETER(DesiredAccess);
    UNREFERENCED_PARAMETER(ObjectAttributes);

    *PartitionHandle = NULL;
    return STATUS_NOT_SUPPORTED;
}

/**
 * @brief Queries or changes a memory partition.
 */
NTSTATUS
NTAPI
ZwManagePartition(
    _In_ HANDLE TargetHandle,
    _In_opt_ HANDLE SourceHandle,
    _In_ ULONG PartitionInformationClass,
    _Inout_updates_bytes_(PartitionInformationLength) PVOID PartitionInformation,
    _In_ ULONG PartitionInformationLength)
{
    PMEMORY_PARTITION_CONFIGURATION_INFORMATION Info = PartitionInformation;

    UNREFERENCED_PARAMETER(SourceHandle);

    /* Only the system partition exists, and only its configuration can be read */
    if ((PartitionInformationClass != 0) ||
        ((TargetHandle != NtCurrentProcess()) && (TargetHandle != NULL)))
    {
        return STATUS_NOT_SUPPORTED;
    }

    if (PartitionInformationLength < sizeof(*Info))
        return STATUS_INFO_LENGTH_MISMATCH;

    RtlZeroMemory(Info, sizeof(*Info));
    Info->NumberOfNumaNodes = 1;
    Info->ResidentAvailablePages = MmResidentAvailablePages;
    Info->CommittedPages = MmTotalCommittedPages;
    Info->CommitLimit = MmTotalCommitLimit;
    Info->PeakCommitment = MmPeakCommitment;
    Info->TotalNumberOfPages = MmNumberOfPhysicalPages;
    Info->AvailablePages = MmAvailablePages;
    Info->ZeroPages = MmZeroedPageListHead.Total;
    Info->FreePages = MmFreePageListHead.Total;
    Info->StandbyPages = MmStandbyPageListHead.Total;
    Info->MaximumCommitLimit = MmTotalCommitLimit;
    Info->PartitionId = 0;

    return STATUS_SUCCESS;
}

/**
 * @brief Stops stack walks of the current thread from being queued as APCs.
 * @return The state to give EtwpReenableStackWalkApc, nothing ever queues them.
 */
ULONG
NTAPI
EtwpDisableStackWalkApc(VOID)
{
    return 0;
}

/**
 * @brief Undoes EtwpDisableStackWalkApc.
 */
VOID
NTAPI
EtwpReenableStackWalkApc(
    _In_ ULONG PreviousState)
{
    UNREFERENCED_PARAMETER(PreviousState);
}

/* mm/ARM3/procsup.c */
NTSTATUS NTAPI MmGrowKernelStackEx(IN PVOID StackPointer, IN ULONG GrowSize);

#ifdef _M_AMD64
/* ke/amd64/trap.S */
VOID NTAPI KiCallOnKernelStack(PEXPAND_STACK_CALLOUT Callout, PVOID Parameter, PVOID StackTop);

/**
 * @brief
 * Runs a callout on a freshly allocated large kernel stack. The caller's
 * frames stay where they are, only the stack limits follow the switch.
 */
static
NTSTATUS
KiExpandOnNewStack(
    _In_ PKTHREAD Thread,
    _In_ PEXPAND_STACK_CALLOUT Callout,
    _In_opt_ PVOID Parameter,
    _In_ SIZE_T Size)
{
    PVOID OldStackBase = Thread->StackBase;
    ULONG_PTR OldStackLimit = Thread->StackLimit;
    BOOLEAN OldLargeStack = Thread->LargeStack;
    PVOID NewStackBase;
    NTSTATUS Status;
    ULONG Eflags;

    NewStackBase = MmCreateKernelStack(TRUE, 0);
    if (NewStackBase == NULL)
        return STATUS_NO_MEMORY;

    Eflags = __readeflags();
    _disable();
    Thread->StackBase = NewStackBase;
    Thread->StackLimit = (ULONG_PTR)NewStackBase - KERNEL_LARGE_STACK_COMMIT;
    Thread->LargeStack = TRUE;
    __writeeflags(Eflags);

    /* Commit what was asked for up front, the callout may not be able to fault it in */
    Status = STATUS_SUCCESS;
    if (Size > KERNEL_LARGE_STACK_COMMIT)
        Status = MmGrowKernelStackEx(NewStackBase, (ULONG)Size);

    if (NT_SUCCESS(Status))
        KiCallOnKernelStack(Callout, Parameter, NewStackBase);

    Eflags = __readeflags();
    _disable();
    Thread->StackBase = OldStackBase;
    Thread->StackLimit = OldStackLimit;
    Thread->LargeStack = OldLargeStack;
    __writeeflags(Eflags);

    MmDeleteKernelStack(NewStackBase, TRUE);
    return Status;
}
#endif

/**
 * @brief
 * Calls a routine on a stack with at least a given amount of room.
 *
 * @remarks A large stack with the room reserved is grown in place. Otherwise
 * the routine runs on a new large stack, like Windows does for the threads that
 * load and start drivers.
 */
NTSTATUS
NTAPI
KeExpandKernelStackAndCalloutEx(
    _In_ PEXPAND_STACK_CALLOUT Callout,
    _In_opt_ PVOID Parameter,
    _In_ SIZE_T Size,
    _In_ BOOLEAN Wait,
    _In_opt_ PVOID Context)
{
    PKTHREAD Thread = KeGetCurrentThread();
    ULONG_PTR StackPointer = (ULONG_PTR)&Thread;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Wait);
    UNREFERENCED_PARAMETER(Context);

    if (Size > KERNEL_LARGE_STACK_SIZE - (PAGE_SIZE / 2))
        return STATUS_INVALID_PARAMETER_3;

    if (StackPointer - Thread->StackLimit >= Size)
    {
        Callout(Parameter);
        return STATUS_SUCCESS;
    }

    /* Room left in the reserved part of a large stack only needs committing */
    if (Thread->LargeStack &&
        ((ULONG_PTR)Thread->StackBase - KERNEL_LARGE_STACK_SIZE) + Size <= StackPointer)
    {
        Status = MmGrowKernelStackEx((PVOID)StackPointer, (ULONG)Size);
        if (!NT_SUCCESS(Status))
            return Status;

        Callout(Parameter);
        return STATUS_SUCCESS;
    }

#ifdef _M_AMD64
    return KiExpandOnNewStack(Thread, Callout, Parameter, Size);
#else
    Callout(Parameter);
    return STATUS_SUCCESS;
#endif
}

/**
 * @brief
 * KeExpandKernelStackAndCalloutEx with a wait allowed and no context.
 */
NTSTATUS
NTAPI
KeExpandKernelStackAndCallout(
    _In_ PEXPAND_STACK_CALLOUT Callout,
    _In_opt_ PVOID Parameter,
    _In_ SIZE_T Size)
{
    return KeExpandKernelStackAndCalloutEx(Callout, Parameter, Size, TRUE, NULL);
}

/* Memory partitions never exist, so there is no object type for them */
POBJECT_TYPE PsPartitionType = NULL;
