/*
 * PROJECT:     ReactOS User Account Control
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Request block AppInfo hands to consent.exe
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/*
 * AppInfo starts "consent.exe <AppInfo pid> <block size> <block address>".
 * consent.exe reads the block out of AppInfo, duplicates the handles it names,
 * and on approval puts a handle to the elevated token into AppInfo and writes
 * its value to ResultToken. It exits with 0 on approval, or with a Win32 error.
 */

/* What the prompt asks for */
#define UAC_PROMPT_SILENT               1
#define UAC_PROMPT_CONSENT              2
#define UAC_PROMPT_CREDENTIALS          3

/* UAC_PROMPT_REQUEST Flags */
#define UAC_PROMPT_FLAG_SECURE_DESKTOP  0x00000001

typedef struct _UAC_PROMPT_REQUEST
{
    ULONG Size;
    ULONG PromptKind;
    ULONG Flags;
    ULONG Reason;
    ULONG64 ParentWindow;
    ULONG64 CallerToken;
    ULONG64 ResultToken;
    ULONG ExecutablePathOffset;
    ULONG CommandLineOffset;
} UAC_PROMPT_REQUEST, *PUAC_PROMPT_REQUEST;

/* Longest block consent.exe accepts */
#define UAC_PROMPT_MAX_REQUEST          0x30000
