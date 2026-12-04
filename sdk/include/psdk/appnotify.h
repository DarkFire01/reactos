/*
 * PROJECT:     ReactOS SDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Application state change notifications
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef
VOID
(CALLBACK *PAPPSTATE_CHANGE_ROUTINE)(
    _In_ BOOLEAN Quiesced,
    _In_opt_ PVOID Context);

typedef struct _APPSTATE_REGISTRATION *PAPPSTATE_REGISTRATION;

ULONG
NTAPI
RegisterAppStateChangeNotification(
    _In_ PAPPSTATE_CHANGE_ROUTINE Routine,
    _In_opt_ PVOID Context,
    _Out_ PAPPSTATE_REGISTRATION *Registration);

VOID
NTAPI
UnregisterAppStateChangeNotification(
    _Inout_ PAPPSTATE_REGISTRATION Registration);

#ifdef __cplusplus
}
#endif
