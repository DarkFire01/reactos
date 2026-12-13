/*
 * PROJECT:     ReactOS CTF Monitor
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Hosting the text input service in the user session
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/* Bit set in the input service flags when the service runs in this session */
#define CTFMON_INPUT_SERVICE_ENABLED 0x100

DWORD
GetInputServiceFlags(VOID);

HANDLE
StartInputService(
    _In_ DWORD dwFlags);

BOOL
InputServiceFailed(
    _In_ HANDLE hThread);

VOID
StopInputService(
    _In_opt_ HANDLE hThread);
