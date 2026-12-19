/*
 * PROJECT: ReactOS API tests
 * LICENSE: GPL-2.0-or-later
 * PURPOSE: Thread execution state transitions and isolation
 */

#include "precomp.h"

static
DWORD
WINAPI
PowerThread(
    _In_opt_ PVOID Parameter)
{
    EXECUTION_STATE Previous;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Parameter);
    Status = NtSetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED, &Previous);
    if (!NT_SUCCESS(Status))
        return Status;
    return Previous;
}

START_TEST(NtSetThreadExecutionState)
{
    static const struct
    {
        EXECUTION_STATE Flags;
        NTSTATUS Status;
        EXECUTION_STATE Previous;
    } Cases[] =
    {
        { 0, STATUS_SUCCESS, ES_CONTINUOUS },
        { ES_DISPLAY_REQUIRED, STATUS_SUCCESS, ES_CONTINUOUS },
        { ES_USER_PRESENT, STATUS_INVALID_PARAMETER, 0 },
        { ES_AWAYMODE_REQUIRED, STATUS_INVALID_PARAMETER, 0 },
        { 0x100, STATUS_INVALID_PARAMETER, 0 },
        { ES_CONTINUOUS | ES_SYSTEM_REQUIRED, STATUS_SUCCESS, ES_CONTINUOUS },
        { ES_CONTINUOUS | ES_USER_PRESENT, STATUS_INVALID_PARAMETER, 0 },
        { ES_DISPLAY_REQUIRED, STATUS_SUCCESS, ES_CONTINUOUS | ES_SYSTEM_REQUIRED },
        { 0, STATUS_SUCCESS, ES_CONTINUOUS | ES_SYSTEM_REQUIRED },
        { ES_CONTINUOUS | ES_SYSTEM_REQUIRED, STATUS_SUCCESS, ES_CONTINUOUS | ES_SYSTEM_REQUIRED },
        { ES_CONTINUOUS | ES_DISPLAY_REQUIRED, STATUS_SUCCESS, ES_CONTINUOUS | ES_SYSTEM_REQUIRED },
        { ES_CONTINUOUS | ES_AWAYMODE_REQUIRED, STATUS_SUCCESS, ES_CONTINUOUS | ES_DISPLAY_REQUIRED },
        { ES_CONTINUOUS, STATUS_SUCCESS, ES_CONTINUOUS | ES_AWAYMODE_REQUIRED },
        { ES_CONTINUOUS | ES_SYSTEM_REQUIRED, STATUS_SUCCESS, ES_CONTINUOUS }
    };
    EXECUTION_STATE Previous, Initial, State[2];
    HANDLE Thread;
    NTSTATUS Status;
    DWORD ExitCode, Wait;
    ULONG i;

    Status = NtSetThreadExecutionState(ES_CONTINUOUS, &Initial);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    for (i = 0; i < RTL_NUMBER_OF(Cases); i++)
    {
        Previous = 0xdeadbeef;
        Status = NtSetThreadExecutionState(Cases[i].Flags, &Previous);
        ok_hex(Status, Cases[i].Status);
        ok_hex(Previous, NT_SUCCESS(Cases[i].Status) ? Cases[i].Previous : 0xdeadbeef);
    }

    Status = NtSetThreadExecutionState(ES_CONTINUOUS, NULL);
    ok_hex(Status, STATUS_ACCESS_VIOLATION);

    State[0] = State[1] = 0xdeadbeef;
    Status = NtPowerInformation(SystemExecutionState, NULL, 0, NULL, 0);
    ok_hex(Status, STATUS_INVALID_PARAMETER);
    Status = NtPowerInformation(SystemExecutionState, NULL, 0, State, sizeof(*State) - 1);
    ok_hex(Status, STATUS_BUFFER_TOO_SMALL);
    ok_hex(State[0], 0xdeadbeef);
    Status = NtPowerInformation(SystemExecutionState, NULL, 0, State, sizeof(State));
    ok_hex(Status, STATUS_SUCCESS);
    ok_hex(State[0] & ~ES_DISPLAY_REQUIRED, ES_SYSTEM_REQUIRED);
    ok_hex(State[1], 0xdeadbeef);

    Status = NtSetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED, &Previous);
    ok_hex(Status, STATUS_SUCCESS);
    ok_hex(Previous, ES_CONTINUOUS | ES_SYSTEM_REQUIRED);
    Status = NtPowerInformation(SystemExecutionState, NULL, 0, State, sizeof(*State));
    ok_hex(Status, STATUS_SUCCESS);
    ok_hex(State[0], ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);
    Status = NtSetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED, &Previous);
    ok_hex(Status, STATUS_SUCCESS);
    ok_hex(Previous, ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);

    Thread = CreateThread(NULL, 0, PowerThread, NULL, 0, NULL);
    ok(Thread != NULL, "CreateThread failed with %lu\n", GetLastError());
    if (Thread)
    {
        Wait = WaitForSingleObject(Thread, 10000);
        ok_hex(Wait, WAIT_OBJECT_0);
        if (Wait == WAIT_OBJECT_0)
        {
            ExitCode = 0;
            ok(GetExitCodeThread(Thread, &ExitCode), "GetExitCodeThread failed\n");
            ok_hex(ExitCode, ES_CONTINUOUS);
        }
        CloseHandle(Thread);
    }

    Status = NtPowerInformation(SystemExecutionState, NULL, 0, State, sizeof(*State));
    ok_hex(Status, STATUS_SUCCESS);
    ok_hex(State[0] & ~ES_DISPLAY_REQUIRED, ES_SYSTEM_REQUIRED);
    Status = NtSetThreadExecutionState(Initial, &Previous);
    ok_hex(Status, STATUS_SUCCESS);
    ok_hex(Previous, ES_CONTINUOUS | ES_SYSTEM_REQUIRED);
}
