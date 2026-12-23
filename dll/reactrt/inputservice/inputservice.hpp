/*
 * PROJECT:     ReactOS Input Service
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of InputService.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <winsvc.h>
#include <objbase.h>

#include <new>

#include <textinputserver.hpp>

/* What InitializeService hands the processor thread; Ready is set once the processor runs or failed */
struct ISV_PROCESSOR_START
{
    ULONG SystemFlags;
    HANDLE Ready;
    HRESULT Status;
};

/* Thread routine of the key event processor, which owns the text input server */
DWORD
WINAPI
IsvProcessorThread(
    _In_ PVOID Parameter);

/* Asks a running processor thread to end; FALSE when there is none */
BOOLEAN
IsvStopProcessor(
    _In_ DWORD ThreadId);
