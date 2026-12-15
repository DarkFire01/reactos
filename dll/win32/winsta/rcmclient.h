/*
 * PROJECT:     ReactOS winsta.dll
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Calls into the Remote Connection Manager (TermService)
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/* Listeners show up as sessions with ids from here on */
#define WINSTA_LISTENER_ID_BASE 0x10000

DWORD
LsmCheckServer(
    _In_opt_ HANDLE hServer);

HRESULT
RcmQueryClientData(
    _In_opt_ HANDLE hServer,
    _In_ ULONG SessionId,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length,
    _Out_ PULONG ReturnLength);

HRESULT
RcmQueryRemoteAddress(
    _In_opt_ HANDLE hServer,
    _In_ ULONG SessionId,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length,
    _Out_ PULONG ReturnLength);

HRESULT
RcmEnumerateListeners(
    _In_opt_ HANDLE hServer,
    _Outptr_result_buffer_maybenull_(*Count) PSESSIONIDW *Listeners,
    _Out_ PULONG Count);

HRESULT
RcmFindListener(
    _In_opt_ HANDLE hServer,
    _In_ ULONG ListenerId,
    _Out_ PSESSIONIDW Listener);
