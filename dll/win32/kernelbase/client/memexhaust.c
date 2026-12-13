/*
 * PROJECT:     ReactOS Kernel32
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     Fail fast on commit exhaustion
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <k32.h>

#define NDEBUG
#include <debug.h>

VOID
WINAPI
RaiseFailFastException(
    _In_opt_ PEXCEPTION_RECORD pExceptionRecord,
    _In_opt_ PCONTEXT pContextRecord,
    _In_ DWORD dwFlags);

/* Job limit flag that selects the total memory limit over the job memory limit */
#define KB_JOB_LIMIT_TOTAL_MEMORY   0x00200000

/* Bit in the extended basic information flags set for background processes */
#define KB_PROCESS_FLAG_BACKGROUND  0x00000020

typedef struct _KB_JOB_LIMITS
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Extended;
    SIZE_T JobTotalMemoryLimit;
} KB_JOB_LIMITS;

typedef struct _KB_JOB_MEMORY_USAGE
{
    ULONG64 JobMemory;
    ULONG64 PeakJobMemoryUsed;
    ULONG64 JobUsedMemory;
    ULONG64 Reserved[2];
} KB_JOB_MEMORY_USAGE;

typedef struct _KB_PROCESS_BASIC_EX
{
    SIZE_T Size;
    PROCESS_BASIC_INFORMATION BasicInfo;
    ULONG Flags;
} KB_PROCESS_BASIC_EX;

typedef struct _KB_VM_COUNTERS
{
    VM_COUNTERS_EX Counters;
    SIZE_T PrivateWorkingSetSize;
    SIZE_T SharedCommitUsage;
} KB_VM_COUNTERS;

/**
 * @brief
 * Raises a fail fast STATUS_FATAL_MEMORY_EXHAUSTION that records the failed size,
 * the commit charged to the job or process, the job limit and whether the process
 * runs in the background.
 */
VOID
WINAPI
TerminateProcessOnMemoryExhaustion(
    _In_ SIZE_T FailedAllocationSize)
{
    KB_JOB_LIMITS Limits;
    KB_JOB_MEMORY_USAGE Usage;
    KB_VM_COUNTERS Vm;
    KB_PROCESS_BASIC_EX Basic;
    EXCEPTION_RECORD Record;
    ULONG_PTR JobLimit = 0;
    ULONG_PTR CommitUsed = 0;
    ULONG_PTR CommitSecondary = 0;
    ULONG Background = 0;
    ULONG Length = 0;

    RtlZeroMemory(&Limits, sizeof(Limits));
    RtlZeroMemory(&Usage, sizeof(Usage));
    RtlZeroMemory(&Vm, sizeof(Vm));
    RtlZeroMemory(&Basic, sizeof(Basic));

    if (NT_SUCCESS(NtQueryInformationJobObject(NULL,
                                               JobObjectExtendedLimitInformation,
                                               &Limits,
                                               sizeof(Limits),
                                               &Length)))
    {
        if (Limits.Extended.BasicLimitInformation.LimitFlags & KB_JOB_LIMIT_TOTAL_MEMORY)
            JobLimit = Limits.JobTotalMemoryLimit;
        else
            JobLimit = Limits.Extended.JobMemoryLimit;
    }

    /* Charge the job when there is one, the process otherwise */
    if (NT_SUCCESS(NtQueryInformationJobObject(NULL,
                                               (JOBOBJECTINFOCLASS)28,
                                               &Usage,
                                               sizeof(Usage),
                                               &Length)))
    {
        CommitUsed = (ULONG_PTR)Usage.JobMemory;
        CommitSecondary = (ULONG_PTR)Usage.JobUsedMemory;
    }
    else if (NT_SUCCESS(NtQueryInformationProcess(NtCurrentProcess(),
                                                  ProcessVmCounters,
                                                  &Vm,
                                                  sizeof(Vm),
                                                  &Length)))
    {
        CommitUsed = Vm.Counters.PagefileUsage;
        CommitSecondary = Vm.SharedCommitUsage;
    }

    if (NT_SUCCESS(NtQueryInformationProcess(NtCurrentProcess(),
                                             ProcessBasicInformation,
                                             &Basic,
                                             sizeof(Basic),
                                             &Length)))
    {
        Background = (Basic.Flags & KB_PROCESS_FLAG_BACKGROUND) ? 1 : 0;
    }

    RtlZeroMemory(&Record, sizeof(Record));
    Record.ExceptionCode = STATUS_FATAL_MEMORY_EXHAUSTION;
    Record.ExceptionAddress = _ReturnAddress();
    Record.NumberParameters = 5;
    Record.ExceptionInformation[0] = FailedAllocationSize;
    Record.ExceptionInformation[1] = CommitUsed;
    Record.ExceptionInformation[2] = CommitSecondary;
    Record.ExceptionInformation[3] = JobLimit;
    Record.ExceptionInformation[4] = Background;

    RaiseFailFastException(&Record, NULL, 0);
}

/* EOF */
