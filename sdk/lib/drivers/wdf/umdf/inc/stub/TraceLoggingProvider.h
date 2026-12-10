/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     TraceLogging no-op shims, events are dropped
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

typedef struct _TLG_PROVIDER_STUB
{
    BOOLEAN Enabled;
} TLG_PROVIDER_STUB;

typedef const TLG_PROVIDER_STUB *TraceLoggingHProvider;

#define TRACELOGGING_DECLARE_PROVIDER(Handle) \
    extern const TraceLoggingHProvider Handle

#define TRACELOGGING_DEFINE_PROVIDER(Handle, Name, Guid, ...) \
    static const TLG_PROVIDER_STUB Handle##_Storage = { FALSE }; \
    extern const TraceLoggingHProvider Handle = &Handle##_Storage

#define TraceLoggingRegister(Handle) ((void)(Handle), (HRESULT)0)
#define TraceLoggingUnregister(Handle) ((void)(Handle))
#define TraceLoggingProviderEnabled(Handle, Level, Keyword) ((Handle)->Enabled)
#define TraceLoggingWrite(Handle, Name, ...) ((void)(Handle))
#define TraceLoggingOptionMicrosoftTelemetry()
