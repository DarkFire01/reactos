/*
 * PROJECT:     ReactOS Shell
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     Per-user file and protocol handlers
 */
#pragma once

BOOL
SH32_GetUserChoice(
    _In_ PCWSTR Name,
    _In_ BOOL Protocol,
    _Out_writes_(Capacity) PWSTR Handler,
    _In_ UINT Capacity);

HRESULT
SH32_SetUserChoice(
    _In_ PCWSTR Name,
    _In_ BOOL Protocol,
    _In_ PCWSTR Handler);
