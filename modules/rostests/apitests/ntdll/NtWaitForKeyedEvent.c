/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later
 * PURPOSE:     Keyed event timeout and release races
 */

#include "precomp.h"

static HANDLE KeyedEvent;
static HANDLE StartEvent;

static
DWORD
WINAPI
RunKeyedEventRace(
    _In_opt_ PVOID Parameter)
{
    LARGE_INTEGER Timeout;
    DWORD Index, Matches = 0;
    NTSTATUS Status;

    Timeout.QuadPart = 0;
    if (WaitForSingleObject(StartEvent, INFINITE) != WAIT_OBJECT_0)
        return MAXDWORD;

    for (Index = 0; Index < 50000; Index++)
    {
        if (Parameter)
            Status = NtReleaseKeyedEvent(KeyedEvent, &KeyedEvent, FALSE, &Timeout);
        else
            Status = NtWaitForKeyedEvent(KeyedEvent, &KeyedEvent, FALSE, &Timeout);

        if (Status == STATUS_SUCCESS)
            Matches++;
        else if (Status != STATUS_TIMEOUT)
            return MAXDWORD;
    }

    return Matches;
}

START_TEST(NtWaitForKeyedEvent)
{
    OBJECT_ATTRIBUTES Attributes;
    HANDLE Threads[2] = { NULL, NULL };
    DWORD Waits = MAXDWORD, Releases = MAXDWORD, Index;
    NTSTATUS Status;

    InitializeObjectAttributes(&Attributes, NULL, 0, NULL, NULL);
    Status = NtCreateKeyedEvent(&KeyedEvent, KEYEDEVENT_ALL_ACCESS, &Attributes, 0);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    StartEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    ok(StartEvent != NULL, "CreateEvent failed: %lu\n", GetLastError());
    if (StartEvent)
    {
        Threads[0] = CreateThread(NULL, 0, RunKeyedEventRace, NULL, 0, NULL);
        Threads[1] = CreateThread(NULL, 0, RunKeyedEventRace, &KeyedEvent, 0, NULL);
        ok(Threads[0] && Threads[1], "Failed to start worker threads\n");
        SetEvent(StartEvent);
        for (Index = 0; Index < RTL_NUMBER_OF(Threads); Index++)
        {
            if (Threads[Index])
                WaitForSingleObject(Threads[Index], INFINITE);
        }

        if (Threads[0] && Threads[1])
        {
            GetExitCodeThread(Threads[0], &Waits);
            GetExitCodeThread(Threads[1], &Releases);
            ok(Waits != MAXDWORD && Releases != MAXDWORD, "Unexpected keyed event status\n");

            /* A timeout can win on either side, but a match must count on both. */
            ok(Waits == Releases, "%lu waits succeeded for %lu releases\n", Waits, Releases);
            trace("%lu successful pairs\n", Waits);
        }

        for (Index = 0; Index < RTL_NUMBER_OF(Threads); Index++)
        {
            if (Threads[Index])
                CloseHandle(Threads[Index]);
        }
        CloseHandle(StartEvent);
    }
    NtClose(KeyedEvent);
}
