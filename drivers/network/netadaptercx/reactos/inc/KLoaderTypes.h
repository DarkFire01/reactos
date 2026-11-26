/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Module loader types, used to reach the execution context module
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

DECLARE_HANDLE(KLOADER_MODULE_REFERENCE);

typedef struct _KLOADER_DISPATCH_TABLE
{
    SIZE_T Size;
    PVOID Functions[1];
} KLOADER_DISPATCH_TABLE;

typedef struct _KLOADER_REFERENCE_MODULE_CONFIG
{
    SIZE_T Size;
    GUID ModuleID;
    PVOID Context;
} KLOADER_REFERENCE_MODULE_CONFIG;
