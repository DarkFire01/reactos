/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     TraceLogging provider stand-in, events are dropped
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

typedef struct _TLG_PROVIDER
{
    ULONG Registered;
} TLG_PROVIDER, *PTLG_PROVIDER;

typedef const TLG_PROVIDER *TraceLoggingHProvider;

#define TRACELOGGING_DECLARE_PROVIDER(Handle) \
    extern TraceLoggingHProvider const Handle

#define TRACELOGGING_DEFINE_PROVIDER(Handle, Name, Guid, ...) \
    static TLG_PROVIDER Handle##_Storage; \
    extern TraceLoggingHProvider const Handle = &Handle##_Storage

FORCEINLINE
NTSTATUS
TraceLoggingRegister(
    _In_ TraceLoggingHProvider Provider)
{
    UNREFERENCED_PARAMETER(Provider);
    return STATUS_SUCCESS;
}

FORCEINLINE
VOID
TraceLoggingUnregister(
    _In_ TraceLoggingHProvider Provider)
{
    UNREFERENCED_PARAMETER(Provider);
}

#define TraceLoggingWrite(Provider, EventName, ...) ((void)(Provider))
