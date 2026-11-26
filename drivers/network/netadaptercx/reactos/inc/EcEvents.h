/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Execution context ETW events, ReactOS logs none
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

template<typename... TArgs>
FORCEINLINE
ULONG
NetCxEcEventSink(
    _In_ TArgs const &...)
{
    return 0;
}

#define EventRegisterMicrosoft_Windows_Network_ExecutionContext() NetCxEcEventSink(0)
#define EventUnregisterMicrosoft_Windows_Network_ExecutionContext() NetCxEcEventSink(0)
#define EventWriteDispatcherInsertActiveList(...) NetCxEcEventSink(__VA_ARGS__)
#define EventWriteDispatcherInsertReadyList(...) NetCxEcEventSink(__VA_ARGS__)
#define EventWriteDispatcherRemoveActiveList(...) NetCxEcEventSink(__VA_ARGS__)
#define EventWriteDispatcherRemoveReadyList(...) NetCxEcEventSink(__VA_ARGS__)
#define EventWriteDispatcherStateChange(...) NetCxEcEventSink(__VA_ARGS__)
#define EventWriteExecutionContextStateChange(...) NetCxEcEventSink(__VA_ARGS__)
#define EventWriteExecutionTimeExceededWarning(...) NetCxEcEventSink(__VA_ARGS__)
