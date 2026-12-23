/*
 * PROJECT:     ReactOS Application Model Core
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Application state change notifications
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"
#include <appnotify.h>

/*
 * There is no process state manager, so a process is never quiesced and
 * registered routines are never called.
 */
struct _APPSTATE_REGISTRATION
{
    PAPPSTATE_CHANGE_ROUTINE Routine;
    PVOID Context;
};

extern "C"
ULONG
NTAPI
RegisterAppStateChangeNotification(
    _In_ PAPPSTATE_CHANGE_ROUTINE Routine,
    _In_opt_ PVOID Context,
    _Out_ PAPPSTATE_REGISTRATION *Registration)
{
    PAPPSTATE_REGISTRATION Entry;

    Entry = static_cast<PAPPSTATE_REGISTRATION>(HeapAlloc(GetProcessHeap(), 0, sizeof(*Entry)));
    if (!Entry)
        return ERROR_NOT_ENOUGH_MEMORY;

    Entry->Routine = Routine;
    Entry->Context = Context;
    *Registration = Entry;
    return ERROR_SUCCESS;
}

extern "C"
VOID
NTAPI
UnregisterAppStateChangeNotification(
    _Inout_ PAPPSTATE_REGISTRATION Registration)
{
    HeapFree(GetProcessHeap(), 0, Registration);
}
