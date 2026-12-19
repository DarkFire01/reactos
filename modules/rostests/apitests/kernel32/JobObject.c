/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Tests for the job object UI restrictions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"

#ifndef EXTENDED_STARTUPINFO_PRESENT
#define EXTENDED_STARTUPINFO_PRESENT 0x00080000
#endif

/*
 * Chromium 109, sandbox/win/src/job.cc. The JobLevel cases there fall through
 * into each other, so each level takes the flags of the ones below it too:
 * kLockdown adds the four here to kLimitedUser's, which comes to all eight.
 */
#define JOB_LIMITEDUSER_UI (JOB_OBJECT_UILIMIT_DISPLAYSETTINGS | \
                            JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS| \
                            JOB_OBJECT_UILIMIT_DESKTOP         | \
                            JOB_OBJECT_UILIMIT_EXITWINDOWS)

#define JOB_LOCKDOWN_UI (JOB_LIMITEDUSER_UI                 | \
                         JOB_OBJECT_UILIMIT_WRITECLIPBOARD  | \
                         JOB_OBJECT_UILIMIT_READCLIPBOARD   | \
                         JOB_OBJECT_UILIMIT_HANDLES         | \
                         JOB_OBJECT_UILIMIT_GLOBALATOMS)

static const ULONG SingleRestrictions[] =
{
    JOB_OBJECT_UILIMIT_HANDLES,
    JOB_OBJECT_UILIMIT_READCLIPBOARD,
    JOB_OBJECT_UILIMIT_WRITECLIPBOARD,
    JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS,
    JOB_OBJECT_UILIMIT_DISPLAYSETTINGS,
    JOB_OBJECT_UILIMIT_GLOBALATOMS,
    JOB_OBJECT_UILIMIT_DESKTOP,
    JOB_OBJECT_UILIMIT_EXITWINDOWS,
};

static
BOOL
SetRestrictions(
    _In_ HANDLE hJob,
    _In_ ULONG Restrictions)
{
    JOBOBJECT_BASIC_UI_RESTRICTIONS Info;

    Info.UIRestrictionsClass = Restrictions;
    return SetInformationJobObject(hJob,
                                   JobObjectBasicUIRestrictions,
                                   &Info,
                                   sizeof(Info));
}

static
void
test_RoundTrip(void)
{
    JOBOBJECT_BASIC_UI_RESTRICTIONS Info;
    HANDLE hJob;
    DWORD Returned;
    BOOL Success;
    ULONG i;

    hJob = CreateJobObjectW(NULL, NULL);
    ok(hJob != NULL, "CreateJobObject failed with %lu\n", GetLastError());
    if (hJob == NULL)
        return;

    /* A fresh job restricts nothing */
    memset(&Info, 0xAA, sizeof(Info));
    Returned = 0;
    SetLastError(0xDEADBEEF);
    Success = QueryInformationJobObject(hJob,
                                        JobObjectBasicUIRestrictions,
                                        &Info,
                                        sizeof(Info),
                                        &Returned);
    ok(Success != FALSE, "QueryInformationJobObject failed with %lu\n", GetLastError());
    ok_long(Info.UIRestrictionsClass, 0);
    ok_long(Returned, sizeof(Info));

    /* Every flag on its own, so one mistake cannot hide behind the others */
    for (i = 0; i < _countof(SingleRestrictions); i++)
    {
        SetLastError(0xDEADBEEF);
        Success = SetRestrictions(hJob, SingleRestrictions[i]);
        ok(Success != FALSE, "Setting 0x%lx failed with %lu\n",
           SingleRestrictions[i], GetLastError());
        if (Success == FALSE)
        {
            /* Everything below only means something once it is set */
            skip("0x%lx could not be set\n", SingleRestrictions[i]);
            continue;
        }

        memset(&Info, 0xAA, sizeof(Info));
        Returned = 0;
        Success = QueryInformationJobObject(hJob,
                                            JobObjectBasicUIRestrictions,
                                            &Info,
                                            sizeof(Info),
                                            &Returned);
        ok(Success != FALSE, "Querying 0x%lx failed with %lu\n",
           SingleRestrictions[i], GetLastError());
        if (Success == FALSE)
        {
            skip("0x%lx could not be queried\n", SingleRestrictions[i]);
        }
        else
        {
            ok_long(Info.UIRestrictionsClass, SingleRestrictions[i]);
            ok_long(Returned, sizeof(Info));
        }

        /* Back to nothing, which drops the per-job state win32k keeps */
        SetLastError(0xDEADBEEF);
        Success = SetRestrictions(hJob, 0);
        ok(Success != FALSE, "Clearing 0x%lx failed with %lu\n",
           SingleRestrictions[i], GetLastError());
        if (Success == FALSE)
        {
            /* The job stays restricted, so the round after this one would be
               starting from the wrong place */
            skip("0x%lx could not be cleared\n", SingleRestrictions[i]);
            continue;
        }

        memset(&Info, 0xAA, sizeof(Info));
        Success = QueryInformationJobObject(hJob,
                                            JobObjectBasicUIRestrictions,
                                            &Info,
                                            sizeof(Info),
                                            NULL);
        ok(Success != FALSE, "QueryInformationJobObject failed with %lu\n", GetLastError());
        if (Success != FALSE)
            ok_long(Info.UIRestrictionsClass, 0);
    }

    /* All of them at once */
    SetLastError(0xDEADBEEF);
    Success = SetRestrictions(hJob, JOB_OBJECT_UILIMIT_ALL);
    ok(Success != FALSE, "Setting JOB_OBJECT_UILIMIT_ALL failed with %lu\n", GetLastError());

    memset(&Info, 0xAA, sizeof(Info));
    Success = QueryInformationJobObject(hJob,
                                        JobObjectBasicUIRestrictions,
                                        &Info,
                                        sizeof(Info),
                                        NULL);
    ok(Success != FALSE, "QueryInformationJobObject failed with %lu\n", GetLastError());
    ok_long(Info.UIRestrictionsClass, JOB_OBJECT_UILIMIT_ALL);

    /* Setting the same value twice is not an error */
    SetLastError(0xDEADBEEF);
    Success = SetRestrictions(hJob, JOB_OBJECT_UILIMIT_ALL);
    ok(Success != FALSE, "Setting the same restrictions again failed with %lu\n",
       GetLastError());

    /* Close it while still restricted, to exercise the delete path */
    CloseHandle(hJob);
}

static
void
test_InvalidParameters(void)
{
    JOBOBJECT_BASIC_UI_RESTRICTIONS Info;
    HANDLE hJob;
    DWORD Returned;
    BOOL Success;

    hJob = CreateJobObjectW(NULL, NULL);
    ok(hJob != NULL, "CreateJobObject failed with %lu\n", GetLastError());
    if (hJob == NULL)
        return;

    /* Undefined bits must be rejected, and must not be stored */
    SetLastError(0xDEADBEEF);
    Success = SetRestrictions(hJob, 0xDEAD0000);
    ok(Success == FALSE, "Setting undefined restrictions succeeded\n");
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xDEADBEEF);
    Success = SetRestrictions(hJob, JOB_OBJECT_UILIMIT_ALL | 0x100);
    ok(Success == FALSE, "Setting one undefined bit succeeded\n");
    ok_err(ERROR_INVALID_PARAMETER);

    memset(&Info, 0xAA, sizeof(Info));
    Success = QueryInformationJobObject(hJob,
                                        JobObjectBasicUIRestrictions,
                                        &Info,
                                        sizeof(Info),
                                        NULL);
    ok(Success != FALSE, "QueryInformationJobObject failed with %lu\n", GetLastError());
    ok_long(Info.UIRestrictionsClass, 0);

    /* The class is fixed length in both directions */
    Info.UIRestrictionsClass = JOB_OBJECT_UILIMIT_HANDLES;
    SetLastError(0xDEADBEEF);
    Success = SetInformationJobObject(hJob,
                                      JobObjectBasicUIRestrictions,
                                      &Info,
                                      sizeof(Info) - 1);
    ok(Success == FALSE, "SetInformationJobObject with a short buffer succeeded\n");
    ok_err(ERROR_BAD_LENGTH);

    SetLastError(0xDEADBEEF);
    Success = SetInformationJobObject(hJob,
                                      JobObjectBasicUIRestrictions,
                                      &Info,
                                      sizeof(Info) + 1);
    ok(Success == FALSE, "SetInformationJobObject with a long buffer succeeded\n");
    ok_err(ERROR_BAD_LENGTH);

    Returned = 0;
    SetLastError(0xDEADBEEF);
    Success = QueryInformationJobObject(hJob,
                                        JobObjectBasicUIRestrictions,
                                        &Info,
                                        sizeof(Info) - 1,
                                        &Returned);
    ok(Success == FALSE, "QueryInformationJobObject with a short buffer succeeded\n");
    ok_err(ERROR_BAD_LENGTH);

    /* An inaccessible buffer must be reported, not raised */
    SetLastError(0xDEADBEEF);
    Success = SetInformationJobObject(hJob,
                                      JobObjectBasicUIRestrictions,
                                      NULL,
                                      sizeof(Info));
    ok(Success == FALSE, "SetInformationJobObject with a NULL buffer succeeded\n");
    ok_err(ERROR_NOACCESS);

    CloseHandle(hJob);
}

/* A handle without JOB_OBJECT_SET_ATTRIBUTES may not change the restrictions */
static
void
test_Access(void)
{
    JOBOBJECT_BASIC_UI_RESTRICTIONS Info;
    HANDLE hJob, hQueryOnly;
    BOOL Success;

    hJob = CreateJobObjectW(NULL, NULL);
    ok(hJob != NULL, "CreateJobObject failed with %lu\n", GetLastError());
    if (hJob == NULL)
        return;

    hQueryOnly = NULL;
    Success = DuplicateHandle(GetCurrentProcess(),
                              hJob,
                              GetCurrentProcess(),
                              &hQueryOnly,
                              JOB_OBJECT_QUERY,
                              FALSE,
                              0);
    ok(Success != FALSE, "DuplicateHandle failed with %lu\n", GetLastError());
    if (Success)
    {
        SetLastError(0xDEADBEEF);
        Success = SetRestrictions(hQueryOnly, JOB_OBJECT_UILIMIT_HANDLES);
        ok(Success == FALSE, "Setting restrictions through a query handle succeeded\n");
        ok_err(ERROR_ACCESS_DENIED);

        memset(&Info, 0xAA, sizeof(Info));
        Success = QueryInformationJobObject(hQueryOnly,
                                            JobObjectBasicUIRestrictions,
                                            &Info,
                                            sizeof(Info),
                                            NULL);
        ok(Success != FALSE, "QueryInformationJobObject failed with %lu\n", GetLastError());
        ok_long(Info.UIRestrictionsClass, 0);

        CloseHandle(hQueryOnly);
    }

    CloseHandle(hJob);
}

/*
 * The two policies the Chromium sandbox builds, in the order it builds them.
 * The GPU one excepts every UI restriction away again, which has to end up
 * clearing them rather than failing.
 */
static
void
test_SandboxPolicies(void)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION ExtendedLimit;
    JOBOBJECT_BASIC_UI_RESTRICTIONS Info;
    HANDLE hJob;
    BOOL Success;

    /* sandbox::Job::Init(JOB_LOCKDOWN) */
    hJob = CreateJobObjectW(NULL, NULL);
    ok(hJob != NULL, "CreateJobObject failed with %lu\n", GetLastError());
    if (hJob == NULL)
        return;

    memset(&ExtendedLimit, 0, sizeof(ExtendedLimit));
    ExtendedLimit.BasicLimitInformation.LimitFlags =
        JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION |
        JOB_OBJECT_LIMIT_ACTIVE_PROCESS |
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    ExtendedLimit.BasicLimitInformation.ActiveProcessLimit = 1;

    SetLastError(0xDEADBEEF);
    Success = SetInformationJobObject(hJob,
                                      JobObjectExtendedLimitInformation,
                                      &ExtendedLimit,
                                      sizeof(ExtendedLimit));
    ok(Success != FALSE, "Setting the lockdown limits failed with %lu\n", GetLastError());

    SetLastError(0xDEADBEEF);
    Success = SetRestrictions(hJob, JOB_LOCKDOWN_UI);
    ok(Success != FALSE, "Setting the lockdown restrictions failed with %lu\n",
       GetLastError());

    memset(&Info, 0xAA, sizeof(Info));
    Success = QueryInformationJobObject(hJob,
                                        JobObjectBasicUIRestrictions,
                                        &Info,
                                        sizeof(Info),
                                        NULL);
    ok(Success != FALSE, "QueryInformationJobObject failed with %lu\n", GetLastError());
    ok_long(Info.UIRestrictionsClass, JOB_LOCKDOWN_UI);

    CloseHandle(hJob);

    /* Job::Init(JobLevel::kLimitedUser), which does not take kLockdown's four */
    hJob = CreateJobObjectW(NULL, NULL);
    ok(hJob != NULL, "CreateJobObject failed with %lu\n", GetLastError());
    if (hJob == NULL)
        return;

    memset(&ExtendedLimit, 0, sizeof(ExtendedLimit));
    ExtendedLimit.BasicLimitInformation.LimitFlags =
        JOB_OBJECT_LIMIT_ACTIVE_PROCESS |
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    ExtendedLimit.BasicLimitInformation.ActiveProcessLimit = 1;

    SetLastError(0xDEADBEEF);
    Success = SetInformationJobObject(hJob,
                                      JobObjectExtendedLimitInformation,
                                      &ExtendedLimit,
                                      sizeof(ExtendedLimit));
    ok(Success != FALSE, "Setting the limited user limits failed with %lu\n", GetLastError());

    SetLastError(0xDEADBEEF);
    Success = SetRestrictions(hJob, JOB_LIMITEDUSER_UI);
    ok(Success != FALSE, "Setting the limited user restrictions failed with %lu\n",
       GetLastError());

    memset(&Info, 0xAA, sizeof(Info));
    Success = QueryInformationJobObject(hJob,
                                        JobObjectBasicUIRestrictions,
                                        &Info,
                                        sizeof(Info),
                                        NULL);
    ok(Success != FALSE, "QueryInformationJobObject failed with %lu\n", GetLastError());
    ok_long(Info.UIRestrictionsClass, JOB_LIMITEDUSER_UI);

    CloseHandle(hJob);

    /*
     * job.cc applies the caller's exceptions as
     * jbur.UIRestrictionsClass &= ~ui_exceptions before its single
     * SetInformationJobObject, so a delegate that excepts everything away asks
     * for a mask of zero. That has to be accepted, not refused.
     */
    hJob = CreateJobObjectW(NULL, NULL);
    ok(hJob != NULL, "CreateJobObject failed with %lu\n", GetLastError());
    if (hJob == NULL)
        return;

    SetLastError(0xDEADBEEF);
    Success = SetRestrictions(hJob, JOB_LOCKDOWN_UI & ~JOB_OBJECT_UILIMIT_ALL);
    ok(Success != FALSE, "Excepting every restriction away failed with %lu\n",
       GetLastError());

    memset(&Info, 0xAA, sizeof(Info));
    Success = QueryInformationJobObject(hJob,
                                        JobObjectBasicUIRestrictions,
                                        &Info,
                                        sizeof(Info),
                                        NULL);
    ok(Success != FALSE, "QueryInformationJobObject failed with %lu\n", GetLastError());
    ok_long(Info.UIRestrictionsClass, 0);

    CloseHandle(hJob);
}

static
void
test_JobCommit(
    _In_ HANDLE Job,
    _In_ HANDLE Process)
{
    ULONGLONG Before[5] = {0}, First[5] = {0}, Second[5] = {0};
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits = {0};
    PVOID Address;
    DWORD Size;

    ok(QueryInformationJobObject(Job, JobObjectMemoryUsageInformation, Before, sizeof(Before), &Size),
       "Cannot query initial commit\n");
    ok_long(Size, sizeof(Before));
    Address = VirtualAllocEx(Process, NULL, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    ok(Address != NULL, "Cannot allocate in job, error %lu\n", GetLastError());
    if (!Address)
        return;
    ok(QueryInformationJobObject(Job, JobObjectMemoryUsageInformation, First, sizeof(First), NULL),
       "Cannot query private commit\n");
    ok(First[0] >= Before[0] + 0x10000, "Missing private commit\n");

    Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_JOB_MEMORY;
    Limits.JobMemoryLimit = (SIZE_T)First[0];
    ok(SetInformationJobObject(Job, JobObjectExtendedLimitInformation, &Limits, sizeof(Limits)),
       "Cannot limit ancestor commit\n");
    ok(VirtualAllocEx(Process, Address, 0x10000, MEM_COMMIT, PAGE_READWRITE) == Address,
       "Recommit failed at the limit, error %lu\n", GetLastError());
    ok(QueryInformationJobObject(Job, JobObjectMemoryUsageInformation, Second, sizeof(Second), NULL),
       "Cannot query recommit\n");
    ok(Second[0] == First[0], "Double charge on recommit\n");
    ok(SetInformationJobObject(Job, JobObjectClearPeakJobMemoryUsed, NULL, 0),
       "Cannot clear peak usage\n");
    ok(QueryInformationJobObject(Job, JobObjectMemoryUsageInformation, Second, sizeof(Second), NULL),
       "Cannot query cleared peak\n");
    ok(!Second[1] && Second[0] == First[0], "Incorrect usage after clearing peak\n");
    ok(VirtualFreeEx(Process, Address, 0, MEM_RELEASE), "Cannot free test memory\n");
    ok(QueryInformationJobObject(Job, JobObjectMemoryUsageInformation, Second, sizeof(Second), NULL),
       "Cannot query released commit\n");
    ok(Second[0] + 0x10000 <= First[0], "Commit not returned to ancestor\n");
    Limits.BasicLimitInformation.LimitFlags = 0;
    ok(SetInformationJobObject(Job, JobObjectExtendedLimitInformation, &Limits, sizeof(Limits)),
       "Cannot clear memory limit\n");
}

static
void
test_NestedJobs(
    _In_ BOOL TerminateJob)
{
    STARTUPINFOW Startup = {sizeof(Startup)};
    PROCESS_INFORMATION Child;
    WCHAR Path[MAX_PATH];
    HANDLE Jobs[2], Port;
    JOBOBJECT_ASSOCIATE_COMPLETION_PORT Association;
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION Accounting;
    JOBOBJECT_BASIC_UI_RESTRICTIONS Ui = {JOB_OBJECT_UILIMIT_HANDLES | JOB_OBJECT_UILIMIT_GLOBALATOMS};
    JOBOBJECT_END_OF_JOB_TIME_INFORMATION Action = {1};
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Extended = {0};
    DWORD i, Message, Count[2] = {0}, MemoryPackets = 0;
    ULONG_PTR Key;
    LPOVERLAPPED Value;
    BOOL Member;

    if (!GetModuleFileNameW(NULL, Path, ARRAYSIZE(Path)) ||
        !CreateProcessW(Path, NULL, NULL, NULL, FALSE, CREATE_SUSPENDED,
                        NULL, NULL, &Startup, &Child))
    {
        skip("Cannot start child, error %lu\n", GetLastError());
        return;
    }

    Port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 1);
    Jobs[0] = CreateJobObjectW(NULL, NULL);
    Jobs[1] = CreateJobObjectW(NULL, NULL);
    if (!Port || !Jobs[0] || !Jobs[1])
    {
        ok(0, "Cannot create jobs or port, error %lu\n", GetLastError());
        goto Cleanup;
    }

    Extended.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    ok(SetInformationJobObject(Jobs[0], JobObjectExtendedLimitInformation,
                               &Extended, sizeof(Extended)), "Cannot block assignment\n");
    ok(!AssignProcessToJobObject(Jobs[0], Child.hProcess), "Exceeded active limit\n");
    ok_long(WaitForSingleObject(Child.hProcess, 100), WAIT_TIMEOUT);
    Extended.BasicLimitInformation.ActiveProcessLimit = 1;
    ok(SetInformationJobObject(Jobs[0], JobObjectExtendedLimitInformation,
                               &Extended, sizeof(Extended)), "Cannot allow assignment\n");

    ok(SetInformationJobObject(Jobs[1], JobObjectEndOfJobTimeInformation,
                               &Action, sizeof(Action)), "Cannot set time action\n");
    Action.EndOfJobTimeAction = 0;
    ok(QueryInformationJobObject(Jobs[1], JobObjectEndOfJobTimeInformation,
                                 &Action, sizeof(Action), NULL), "Cannot query time action\n");
    ok_long(Action.EndOfJobTimeAction, 1);
    ok(SetInformationJobObject(Jobs[1], JobObjectBasicUIRestrictions, &Ui, sizeof(Ui)),
       "Cannot set child UI limits\n");
    for (i = 0; i < 2; i++)
    {
        if (!AssignProcessToJobObject(Jobs[i], Child.hProcess))
        {
            ok(0, "Assignment %lu failed, error %lu\n", i, GetLastError());
            goto Cleanup;
        }
    }

    if (!TerminateJob)
        test_JobCommit(Jobs[0], Child.hProcess);

    for (i = 0; i < 2; i++)
    {
        Member = FALSE;
        ok(IsProcessInJob(Child.hProcess, Jobs[i], &Member) && Member, "Missing job %lu\n", i);
        ok(QueryInformationJobObject(Jobs[i], JobObjectBasicAccountingInformation,
                                     &Accounting, sizeof(Accounting), NULL) &&
           Accounting.ActiveProcesses == 1, "Wrong count for job %lu\n", i);
        Association.CompletionKey = UlongToPtr(i + 1);
        Association.CompletionPort = Port;
        ok(SetInformationJobObject(Jobs[i], JobObjectAssociateCompletionPortInformation,
                                   &Association, sizeof(Association)), "Cannot associate port\n");
    }

    ok(!SetInformationJobObject(Jobs[0], JobObjectBasicUIRestrictions, &Ui, sizeof(Ui)),
       "Two UI providers accepted\n");
    ok(AssignProcessToJobObject(Jobs[0], Child.hProcess), "Ancestor reassignment failed\n");
    if (TerminateJob)
    {
        Extended.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY;
        Extended.ProcessMemoryLimit = 4096;
        ok(SetInformationJobObject(Jobs[1], JobObjectExtendedLimitInformation,
                                   &Extended, sizeof(Extended)), "Cannot limit child commit\n");
        for (i = 0; i < 2; i++)
        {
            PVOID Address = VirtualAllocEx(Child.hProcess, NULL, 0x10000,
                                           MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
            ok(!Address, "Child exceeded process commit limit\n");
            if (Address)
                VirtualFreeEx(Child.hProcess, Address, 0, MEM_RELEASE);
        }
        ok(TerminateJobObject(Jobs[0], 0), "Parent termination failed\n");
    }
    else
        ok(TerminateProcess(Child.hProcess, 0), "Process termination failed\n");
    ok_long(WaitForSingleObject(Child.hProcess, 5000), WAIT_OBJECT_0);
    for (i = 0; i < (TerminateJob ? 5u : 6u); i++)
    {
        if (!GetQueuedCompletionStatus(Port, &Message, &Key, &Value, 5000))
        {
            ok(0, "Missing packet %lu\n", i);
            break;
        }
        if (Key < 1 || Key > 2)
        {
            ok(0, "Unexpected completion key\n");
            break;
        }
        if (Message == JOB_OBJECT_MSG_PROCESS_MEMORY_LIMIT)
        {
            ok_long(Key, 2);
            ok_long(PtrToUlong(Value), Child.dwProcessId);
            MemoryPackets++;
            continue;
        }
        switch (Count[Key - 1]++)
        {
            case 0:
                ok_long(Message, JOB_OBJECT_MSG_NEW_PROCESS);
                break;
            case 1:
                ok_long(Message, TerminateJob ? JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO : JOB_OBJECT_MSG_EXIT_PROCESS);
                break;
            case 2:
                ok_long(Message, JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO);
                break;
        }
        ok_long(PtrToUlong(Value), Message == JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO ? 0 : Child.dwProcessId);
    }
    ok_long(MemoryPackets, TerminateJob ? 1 : 0);
    ok_long(Count[0], TerminateJob ? 2 : 3);
    ok_long(Count[1], TerminateJob ? 2 : 3);

Cleanup:
    TerminateProcess(Child.hProcess, 0);
    CloseHandle(Child.hThread);
    CloseHandle(Child.hProcess);
    if (Jobs[0])
        CloseHandle(Jobs[0]);
    if (Jobs[1])
        CloseHandle(Jobs[1]);
    if (Port)
        CloseHandle(Port);
}

static
void
test_JobStartup(
    _In_ PCWSTR Path,
    _Inout_ LPSTARTUPINFOEXW Startup,
    _In_ HANDLE Job)
{
    SID_IDENTIFIER_AUTHORITY Authority = {SECURITY_MANDATORY_LABEL_AUTHORITY};
    TOKEN_MANDATORY_LABEL Label = {0};
    HANDLE Source = NULL, Primary = NULL, Initial = NULL, Applied = NULL;
    PROCESS_INFORMATION Child = {0};
    WCHAR Command[] = L"kernel32_apitest.exe JobObject startup";
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits;
    JOBOBJECT_ASSOCIATE_COMPLETION_PORT Association;
    SECURITY_IMPERSONATION_LEVEL Level;
    DWORD Length, ExitCode;
    BOOL Started = FALSE;

    Label.Label.Attributes = SE_GROUP_INTEGRITY;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE |
                          TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT, &Source) ||
        !CreateRestrictedToken(Source, DISABLE_MAX_PRIVILEGE, 0, NULL, 0, NULL, 0, NULL, &Primary) ||
        !AllocateAndInitializeSid(&Authority, 1, SECURITY_MANDATORY_LOW_RID,
                                  0, 0, 0, 0, 0, 0, 0, &Label.Label.Sid) ||
        !SetTokenInformation(Primary, TokenIntegrityLevel, &Label,
                             sizeof(Label) + GetLengthSid(Label.Label.Sid)) ||
        !DuplicateTokenEx(Primary, TOKEN_QUERY | TOKEN_IMPERSONATE, NULL,
                          SecurityImpersonation, TokenImpersonation, &Initial))
    {
        ok(0, "Cannot prepare low integrity tokens, error %lu\n", GetLastError());
        goto Cleanup;
    }

    if (!CreateProcessAsUserW(Primary, Path, Command, NULL, NULL, FALSE,
                              CREATE_SUSPENDED | DETACHED_PROCESS | EXTENDED_STARTUPINFO_PRESENT,
                              NULL, NULL, &Startup->StartupInfo, &Child))
    {
        ok(0, "Cannot start restricted job member, error %lu\n", GetLastError());
        goto Cleanup;
    }
    Started = TRUE;
    if (!SetThreadToken(&Child.hThread, Initial) ||
        !OpenThreadToken(Child.hThread, TOKEN_QUERY, TRUE, &Applied) ||
        !GetTokenInformation(Applied, TokenImpersonationLevel, &Level, sizeof(Level), &Length))
    {
        ok(0, "Cannot set or read initial thread token, error %lu\n", GetLastError());
        goto Cleanup;
    }
    ok_long(Level, SecurityImpersonation);

    if (!QueryInformationJobObject(Job, JobObjectExtendedLimitInformation, &Limits, sizeof(Limits), NULL))
    {
        ok(0, "Cannot read startup limits, error %lu\n", GetLastError());
        goto Cleanup;
    }
    Limits.BasicLimitInformation.ActiveProcessLimit = 0;
    ok(SetInformationJobObject(Job, JobObjectExtendedLimitInformation, &Limits, sizeof(Limits)),
       "Cannot lower the job limit, error %lu\n", GetLastError());

    Association.CompletionKey = Job;
    Association.CompletionPort = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 1);
    ok(Association.CompletionPort != NULL, "Cannot create port, error %lu\n", GetLastError());
    if (Association.CompletionPort)
    {
        ok(SetInformationJobObject(Job, JobObjectAssociateCompletionPortInformation,
                                   &Association, sizeof(Association)), "Cannot set port, error %lu\n", GetLastError());
        CloseHandle(Association.CompletionPort);
    }
    ok_long(ResumeThread(Child.hThread), 1);
    if (WaitForSingleObject(Child.hProcess, 30000) == WAIT_OBJECT_0)
    {
        Started = FALSE;
        if (GetExitCodeProcess(Child.hProcess, &ExitCode))
            ok(ExitCode == 42, "Restricted child exit status 0x%08lx\n", ExitCode);
        else
            ok(0, "Cannot read child status, error %lu\n", GetLastError());
    }
    else
        ok(0, "Restricted child did not exit\n");

Cleanup:
    if (Started)
        TerminateProcess(Child.hProcess, 1);
    if (Child.hThread)
        CloseHandle(Child.hThread);
    if (Child.hProcess)
        CloseHandle(Child.hProcess);
    if (Applied)
        CloseHandle(Applied);
    if (Initial)
        CloseHandle(Initial);
    if (Label.Label.Sid)
        FreeSid(Label.Label.Sid);
    if (Primary)
        CloseHandle(Primary);
    if (Source)
        CloseHandle(Source);
}

static
void
test_JobList(
    _In_ BOOL RunChild)
{
    STARTUPINFOEXW Startup = {0};
    PROCESS_INFORMATION Child, Extra;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits = {0};
    WCHAR Path[MAX_PATH];
    HANDLE Jobs[2];
    SIZE_T Size = 0;
    BOOL Member;
    DWORD i;
    HMODULE Kernel = GetModuleHandleW(L"kernel32.dll");
    BOOL (WINAPI *Initialize)(LPPROC_THREAD_ATTRIBUTE_LIST, DWORD, DWORD, PSIZE_T);
    BOOL (WINAPI *Update)(LPPROC_THREAD_ATTRIBUTE_LIST, DWORD, DWORD_PTR, PVOID, SIZE_T, PVOID, PSIZE_T);
    VOID (WINAPI *Delete)(LPPROC_THREAD_ATTRIBUTE_LIST);

    Initialize = (PVOID)GetProcAddress(Kernel, "InitializeProcThreadAttributeList");
    Update = (PVOID)GetProcAddress(Kernel, "UpdateProcThreadAttribute");
    Delete = (PVOID)GetProcAddress(Kernel, "DeleteProcThreadAttributeList");
    if (!Initialize || !Update || !Delete)
    {
        skip("No extended startup information\n");
        return;
    }
    Initialize(NULL, 1, 0, &Size);
    Startup.StartupInfo.cb = sizeof(Startup);
    Startup.lpAttributeList = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Startup.lpAttributeList)
        return;

    if (!Initialize(Startup.lpAttributeList, 1, 0, &Size))
    {
        ok(0, "Cannot initialize attributes, error %lu\n", GetLastError());
        HeapFree(GetProcessHeap(), 0, Startup.lpAttributeList);
        return;
    }

    Jobs[0] = CreateJobObjectW(NULL, NULL);
    Jobs[1] = CreateJobObjectW(NULL, NULL);
    Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (Jobs[0])
        ok(SetInformationJobObject(Jobs[0], JobObjectExtendedLimitInformation, &Limits, sizeof(Limits)),
           "Cannot set parent kill on close\n");
    if (Jobs[1])
    {
        Limits.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_ACTIVE_PROCESS |
                                                  JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
        Limits.BasicLimitInformation.ActiveProcessLimit = 1;
        ok(SetInformationJobObject(Jobs[1], JobObjectExtendedLimitInformation, &Limits, sizeof(Limits)),
           "Cannot set child limits\n");
        ok(SetRestrictions(Jobs[1], JOB_LOCKDOWN_UI), "Cannot set child UI limits\n");
    }
    if (!Jobs[0] || !Jobs[1] || !GetModuleFileNameW(NULL, Path, ARRAYSIZE(Path)) ||
        !Update(Startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
                Jobs, sizeof(Jobs), NULL, NULL))
        ok(0, "Cannot prepare job list, error %lu\n", GetLastError());
    else if (RunChild)
        test_JobStartup(Path, &Startup, Jobs[1]);
    else if (CreateProcessW(Path, NULL, NULL, NULL, FALSE,
                            CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT,
                            NULL, NULL, &Startup.StartupInfo, &Child))
    {
        for (i = 0; i < 2; i++)
        {
            Member = FALSE;
            ok(IsProcessInJob(Child.hProcess, Jobs[i], &Member) && Member,
               "Missing creation job %lu\n", i);
        }
        ok(QueryInformationJobObject(Jobs[1], JobObjectExtendedLimitInformation,
                                     &Limits, sizeof(Limits), NULL), "Cannot read child limits\n");
        Limits.BasicLimitInformation.ActiveProcessLimit = 0;
        ok(SetInformationJobObject(Jobs[1], JobObjectExtendedLimitInformation, &Limits, sizeof(Limits)),
           "Cannot lock the child job\n");
        ok_long(WaitForSingleObject(Child.hProcess, 0), WAIT_TIMEOUT);
        if (CreateProcessW(Path, NULL, NULL, NULL, FALSE,
                           CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT,
                           NULL, NULL, &Startup.StartupInfo, &Extra))
        {
            ok(0, "Second child exceeded the active process limit\n");
            TerminateProcess(Extra.hProcess, 0);
            CloseHandle(Extra.hThread);
            CloseHandle(Extra.hProcess);
        }
        else
            ok_err(ERROR_NOT_ENOUGH_QUOTA);

        CloseHandle(Jobs[0]);
        Jobs[0] = NULL;
        if (WaitForSingleObject(Child.hProcess, 5000) != WAIT_OBJECT_0)
        {
            ok(0, "Child survived parent job close\n");
            TerminateProcess(Child.hProcess, 0);
        }
        CloseHandle(Child.hThread);
        CloseHandle(Child.hProcess);
    }
    else
        ok(0, "Job list creation failed, error %lu\n", GetLastError());

    Delete(Startup.lpAttributeList);
    HeapFree(GetProcessHeap(), 0, Startup.lpAttributeList);
    if (Jobs[0])
        CloseHandle(Jobs[0]);
    if (Jobs[1])
        CloseHandle(Jobs[1]);
}

static
void
test_JobLimits(void)
{
    JOBOBJECT_NOTIFICATION_LIMIT_INFORMATION Limits = {0};
    JOBOBJECT_LIMIT_VIOLATION_INFORMATION Violation = {0};
    JOBOBJECT_CPU_RATE_CONTROL_INFORMATION Cpu = {0};
#ifdef _WIN64
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Extended = {0};
#endif
    HANDLE Job = CreateJobObjectW(NULL, NULL);
    DWORD Filter = 0;

    ok(Job != NULL, "Cannot create job\n");
    if (!Job)
        return;
    ok(QueryInformationJobObject(Job, JobObjectCompletionFilter, &Filter, sizeof(Filter), NULL),
       "Cannot query completion filter\n");
    ok_long(Filter, 0x3FFE);
    Filter = 1;
    ok(!SetInformationJobObject(Job, JobObjectCompletionFilter, &Filter, sizeof(Filter)),
       "Accepted reserved completion bit\n");

    Limits.LimitFlags = JOB_OBJECT_LIMIT_JOB_MEMORY;
    Limits.JobMemoryLimit = 0x200001;
    ok(SetInformationJobObject(Job, JobObjectNotificationLimitInformation, &Limits, sizeof(Limits)),
       "Cannot set notification limit\n");
    ok(QueryInformationJobObject(Job, JobObjectLimitViolationInformation, &Violation,
                                 sizeof(Violation), NULL), "Cannot query violations\n");
    ok_long(Violation.LimitFlags, JOB_OBJECT_LIMIT_JOB_MEMORY);
    ok_long(Violation.ViolationLimitFlags, 0);
    ok(Violation.JobMemoryLimit == 0x200000, "Wrong notification threshold\n");

    Cpu.ControlFlags = JOB_OBJECT_CPU_RATE_CONTROL_ENABLE | JOB_OBJECT_CPU_RATE_CONTROL_HARD_CAP;
    Cpu.CpuRate = 10001;
    ok(!SetInformationJobObject(Job, JobObjectCpuRateControlInformation, &Cpu, sizeof(Cpu)),
       "Accepted excessive CPU rate\n");
    Cpu.CpuRate = 5000;
    ok(SetInformationJobObject(Job, JobObjectCpuRateControlInformation, &Cpu, sizeof(Cpu)),
       "Cannot set CPU rate\n");
    Cpu.CpuRate = 0;
    ok(QueryInformationJobObject(Job, JobObjectCpuRateControlInformation, &Cpu, sizeof(Cpu), NULL),
       "Cannot query CPU rate\n");
    ok_long(Cpu.CpuRate, 5000);
#ifdef _WIN64
    Extended.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY;
    Extended.ProcessMemoryLimit = 1ULL << 40;
    ok(SetInformationJobObject(Job, JobObjectExtendedLimitInformation, &Extended, sizeof(Extended)),
       "Cannot set 1 TB process limit\n");
    Extended.ProcessMemoryLimit = 0;
    ok(QueryInformationJobObject(Job, JobObjectExtendedLimitInformation, &Extended, sizeof(Extended), NULL),
       "Cannot query 1 TB process limit\n");
    ok(Extended.ProcessMemoryLimit == (1ULL << 40), "Truncated process limit\n");
#endif
    CloseHandle(Job);
}

static
void
test_JobControls(void)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits = {0};
    JOBOBJECT_NOTIFICATION_LIMIT_INFORMATION_2 Notify = {0};
    DWORD Freeze[4] = {1, 1}, Priority[2] = {1, 2};
    ULONGLONG Legacy[7] = {0}, Violation[11] = {0};
    DWORD Identity[9] = {0}, Silo[4] = {0};
    DWORD Telemetry[4] = {0x2345, 0x6789, 0x1234, 0x4567};
    HANDLE Job = CreateJobObjectW(NULL, NULL);
    ULONG i;

    ok(Job != NULL, "Cannot create control job\n");
    if (!Job)
        return;

    ok(SetInformationJobObject(Job, JobObjectFreezeInformation, Freeze, sizeof(Freeze)),
       "Cannot freeze job\n");
    ok(!SetInformationJobObject(Job, JobObjectFreezeInformation, Freeze, sizeof(Freeze)),
       "Repeated freeze succeeded\n");
    ok(QueryInformationJobObject(Job, JobObjectFreezeInformation, Freeze, sizeof(Freeze), NULL),
       "Cannot query job freeze\n");
    ok_long(Freeze[0], 7);
    ok_long(Freeze[1], 1);
    Freeze[0] = 1;
    Freeze[1] = 0;
    ok(SetInformationJobObject(Job, JobObjectFreezeInformation, Freeze, sizeof(Freeze)),
       "Cannot thaw job\n");

    Legacy[3] = 4096;
    Legacy[4] = 8192;
    Legacy[6] = JOB_OBJECT_LIMIT_JOB_MEMORY_LOW | JOB_OBJECT_LIMIT_JOB_MEMORY;
    ok(SetInformationJobObject(Job, JobObjectNotificationLimitInformation, Legacy, sizeof(Legacy)),
       "Cannot set legacy memory thresholds\n");
    ok(QueryInformationJobObject(Job, JobObjectLimitViolationInformation, Violation,
                                 sizeof(Violation), NULL), "Cannot read legacy thresholds\n");
    ok(Violation[8] == 4096 && Violation[9] == 8192, "Wrong legacy thresholds\n");
    ok(QueryInformationJobObject(Job, JobObjectNotificationLimitInformation2, &Notify, sizeof(Notify), NULL),
       "Cannot convert legacy memory thresholds\n");
    ok(Notify.JobLowMemoryLimit == 4096 && Notify.JobHighMemoryLimit == 8192,
       "Wrong converted thresholds\n");
    ZeroMemory(&Notify, sizeof(Notify));
    Notify.LimitFlags = JOB_OBJECT_LIMIT_IO_RATE_CONTROL | JOB_OBJECT_LIMIT_NET_RATE_CONTROL;
    Notify.IoRateControlTolerance = 1;
    Notify.IoRateControlToleranceInterval = 2;
    Notify.NetRateControlTolerance = 3;
    Notify.NetRateControlToleranceInterval = 1;
    ok(SetInformationJobObject(Job, JobObjectNotificationLimitInformation2, &Notify, sizeof(Notify)),
       "Cannot set notification limits\n");
    ZeroMemory(&Notify, sizeof(Notify));
    ok(QueryInformationJobObject(Job, JobObjectNotificationLimitInformation2, &Notify, sizeof(Notify), NULL),
       "Cannot query notification limits\n");
    ok_long(Notify.IoRateControlToleranceInterval, 2);
    ok_long(Notify.NetRateControlTolerance, 3);

    ok(SetInformationJobObject(Job, JobObjectPagePriorityLimit, Priority, sizeof(Priority)),
       "Cannot set page priority\n");
    Priority[1] = 0;
    ok(!SetInformationJobObject(Job, JobObjectPagePriorityLimit, Priority, sizeof(Priority)),
       "Page priority zero succeeded\n");
    ok(QueryInformationJobObject(Job, JobObjectPagePriorityLimit, Priority, sizeof(Priority), NULL),
       "Cannot query page priority\n");
    ok_long(Priority[1], 2);
    ok(SetInformationJobObject(Job, JobObjectContainerTelemetryId, Telemetry, sizeof(Telemetry)),
       "Cannot set telemetry ID\n");
    ok(!SetInformationJobObject(Job, JobObjectContainerTelemetryId, Telemetry, sizeof(Telemetry)),
       "Replaced telemetry ID\n");
    ok(QueryInformationJobObject(Job, JobObjectContainerId, Identity, sizeof(Identity), NULL),
       "Cannot query container identity\n");
    ok(!memcmp(Identity + 4, Telemetry, sizeof(Telemetry)), "Wrong telemetry ID\n");
    ok(TerminateJobObject(Job, 0), "Cannot terminate empty job\n");
    ok_long(WaitForSingleObject(Job, 0), WAIT_OBJECT_0);
    ok(SetInformationJobObject(Job, JobObjectClearEvent, NULL, 0), "Cannot clear job event\n");
    ok_long(WaitForSingleObject(Job, 0), WAIT_TIMEOUT);
    CloseHandle(Job);

    Job = CreateJobObjectW(NULL, NULL);
    if (!Job)
        return;
    ok(!SetInformationJobObject(Job, JobObjectCreateSilo, NULL, 0), "Created silo without kill on close\n");
    Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    ok(SetInformationJobObject(Job, JobObjectExtendedLimitInformation, &Limits, sizeof(Limits)),
       "Cannot set kill on close\n");
    ok(SetInformationJobObject(Job, JobObjectCreateSilo, NULL, 0), "Cannot create application silo\n");
    ok(QueryInformationJobObject(Job, JobObjectSiloBasicInformation, Silo, sizeof(Silo), NULL),
       "Cannot query silo\n");
    ok(Silo[0] != 0, "Missing silo ID\n");
    CloseHandle(Job);

    for (i = 0; i < 16; i++)
    {
        Job = CreateJobObjectW(NULL, NULL);
        if (!Job)
            break;
        ok(SetRestrictions(Job, JOB_OBJECT_UILIMIT_GLOBALATOMS), "Cannot enable private atoms\n");
        ok(SetRestrictions(Job, 0), "Cannot clear private atoms\n");
        ok(SetRestrictions(Job, JOB_LOCKDOWN_UI), "Cannot restore private atoms\n");
        ok(CloseHandle(Job), "Job close failed\n");
    }
}

static
void
test_LastHandleAtExit(void)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits = {0};
    STARTUPINFOW Startup = {sizeof(Startup)};
    PROCESS_INFORMATION Child;
    WCHAR Shell[MAX_PATH], Command[] = L"cmd.exe /d /c exit 37";
    HANDLE Job, ChildJob;
    DWORD Length, Wait, ExitCode;
    BOOL Success;

    Length = GetSystemDirectoryW(Shell, ARRAYSIZE(Shell));
    if (!Length || Length >= ARRAYSIZE(Shell) ||
        FAILED(StringCchCatW(Shell, ARRAYSIZE(Shell), L"\\cmd.exe")))
    {
        skip("Could not locate cmd.exe\n");
        return;
    }

    Job = CreateJobObjectW(NULL, NULL);
    ok(Job != NULL, "CreateJobObject failed with %lu\n", GetLastError());
    if (!Job)
        return;

    Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    Success = SetInformationJobObject(Job, JobObjectExtendedLimitInformation, &Limits, sizeof(Limits));
    ok(Success, "SetInformationJobObject failed with %lu\n", GetLastError());
    if (!Success)
        goto Cleanup;

    Success = CreateProcessW(Shell, Command, NULL, NULL, FALSE, CREATE_SUSPENDED,
                             NULL, NULL, &Startup, &Child);
    ok(Success, "CreateProcess failed with %lu\n", GetLastError());
    if (!Success)
        goto Cleanup;

    /* Give the child the last handle before it runs. */
    Success = AssignProcessToJobObject(Job, Child.hProcess) &&
              DuplicateHandle(GetCurrentProcess(), Job, Child.hProcess, &ChildJob,
                              0, FALSE, DUPLICATE_SAME_ACCESS);
    ok(Success, "Job assignment failed with %lu\n", GetLastError());
    CloseHandle(Job);
    Job = NULL;
    if (Success)
    {
        Success = ResumeThread(Child.hThread) != (DWORD)-1;
        ok(Success, "ResumeThread failed with %lu\n", GetLastError());
    }
    if (!Success)
        TerminateProcess(Child.hProcess, 1);

    Wait = WaitForSingleObject(Child.hProcess, 15000);
    ok(Wait == WAIT_OBJECT_0, "Wait returned %lu\n", Wait);
    if (Wait != WAIT_OBJECT_0)
        TerminateProcess(Child.hProcess, 1);
    else if (Success)
    {
        Success = GetExitCodeProcess(Child.hProcess, &ExitCode);
        ok(Success, "GetExitCodeProcess failed with %lu\n", GetLastError());
        if (Success)
            ok(ExitCode == 37, "Unexpected child exit code %lu\n", ExitCode);
    }
    CloseHandle(Child.hThread);
    CloseHandle(Child.hProcess);

Cleanup:
    if (Job)
        CloseHandle(Job);
}

START_TEST(JobObject)
{
    char **Arguments;

    if (winetest_get_mainargs(&Arguments) == 3 && !strcmp(Arguments[2], "startup"))
        ExitProcess(42);

    test_RoundTrip();
    test_InvalidParameters();
    test_Access();
    test_SandboxPolicies();
    test_NestedJobs(TRUE);
    test_NestedJobs(FALSE);
    test_JobList(FALSE);
    test_JobList(TRUE);
    test_JobLimits();
    test_JobControls();
    test_LastHandleAtExit();
}
