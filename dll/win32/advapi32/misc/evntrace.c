/*
 * PROJECT:     ReactOS system libraries
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     advapi32.dll Event tracing stubs
 * COPYRIGHT:   Copyright 2017 Mark Jansen (mark.jansen@reactos.org)
 */

#include <advapi32.h>
#include <wmistr.h>
#include <evntrace.h>
#include <ndk/kefuncs.h>

/*
 * The provider side of event tracing arrived in Vista, and EventSetInformation
 * with it in Windows 8, so <evntprov.h> hides those declarations at the WINVER
 * this module is built for. We are the ones exporting them, so ask for them,
 * and for the definitions rather than the imports.
 */
#undef WINVER
#define WINVER _WIN32_WINNT_WIN8
#define _EVNT_SOURCE_
#include <evntprov.h>

WINE_DEFAULT_DEBUG_CHANNEL(advapi);


TRACEHANDLE
WINAPI
OpenTraceA(IN PEVENT_TRACE_LOGFILEA Logfile)
{
    UNIMPLEMENTED;
    SetLastError(ERROR_ACCESS_DENIED);
    return INVALID_PROCESSTRACE_HANDLE;
}

TRACEHANDLE
WINAPI
OpenTraceW(IN PEVENT_TRACE_LOGFILEW Logfile)
{
    UNIMPLEMENTED;
    SetLastError(ERROR_ACCESS_DENIED);
    return INVALID_PROCESSTRACE_HANDLE;
}

ULONG
WINAPI
ProcessTrace(IN PTRACEHANDLE HandleArray,
             IN ULONG HandleCount,
             IN LPFILETIME StartTime,
             IN LPFILETIME EndTime)
{
    UNIMPLEMENTED;
    return ERROR_NOACCESS;
}

static
ULONG
EtwpCheckTraceProperties(
    _In_opt_ PEVENT_TRACE_PROPERTIES Properties)
{
    if (!Properties)
        return ERROR_INVALID_PARAMETER;

    if (Properties->Wnode.BufferSize < sizeof(EVENT_TRACE_PROPERTIES))
        return ERROR_BAD_LENGTH;

    return ERROR_SUCCESS;
}

/*
 * The provider side of event tracing. There is no session to trace to here, so
 * these do what Windows does when nobody is listening: registration succeeds,
 * the provider is never enabled, and writing an event is quietly dropped.
 *
 * They cannot be forwarded to ntdll's EtwEventRegister and friends, the way the
 * consumer side is, because those are stub entries that raise when called, and
 * a provider registers as it starts up. Failing here is not an option either:
 * callers treat it as fatal.
 */

ULONG
EVNTAPI
EventRegister(
    _In_ LPCGUID ProviderId,
    _In_opt_ PENABLECALLBACK EnableCallback,
    _In_opt_ PVOID CallbackContext,
    _Out_ PREGHANDLE RegHandle)
{
    UNREFERENCED_PARAMETER(ProviderId);
    UNREFERENCED_PARAMETER(EnableCallback);
    UNREFERENCED_PARAMETER(CallbackContext);

    if (RegHandle == NULL)
        return ERROR_INVALID_PARAMETER;

    /* No session, so nothing to hand back but a handle that does nothing */
    *RegHandle = 0;
    return ERROR_SUCCESS;
}

ULONG
EVNTAPI
EventUnregister(
    _In_ REGHANDLE RegHandle)
{
    UNREFERENCED_PARAMETER(RegHandle);
    return ERROR_SUCCESS;
}

ULONG
EVNTAPI
EventSetInformation(
    _In_ REGHANDLE RegHandle,
    _In_ EVENT_INFO_CLASS InformationClass,
    _In_reads_bytes_(InformationLength) PVOID EventInformation,
    _In_ ULONG InformationLength)
{
    UNREFERENCED_PARAMETER(RegHandle);

    if (EventInformation == NULL && InformationLength != 0)
        return ERROR_INVALID_PARAMETER;

    switch (InformationClass)
    {
        case EventProviderBinaryTrackInfo:
        case EventProviderSetTraits:
        case EventProviderUseDescriptorType:
            /* All of these describe the provider to a session, which is
               where the description would be read back. There is no session,
               so there is nothing to tell and nothing to keep. A caller
               registers its traits as it starts up and treats a failure here
               as fatal, so take them. */
            return ERROR_SUCCESS;

        default:
            return ERROR_INVALID_PARAMETER;
    }
}

BOOLEAN
EVNTAPI
EventEnabled(
    _In_ REGHANDLE RegHandle,
    _In_ PCEVENT_DESCRIPTOR EventDescriptor)
{
    UNREFERENCED_PARAMETER(RegHandle);
    UNREFERENCED_PARAMETER(EventDescriptor);

    /* Nothing is collecting, so no event is worth building */
    return FALSE;
}

ULONG
EVNTAPI
EventWrite(
    _In_ REGHANDLE RegHandle,
    _In_ PCEVENT_DESCRIPTOR EventDescriptor,
    _In_ ULONG UserDataCount,
    _In_reads_opt_(UserDataCount) PEVENT_DATA_DESCRIPTOR UserData)
{
    UNREFERENCED_PARAMETER(RegHandle);
    UNREFERENCED_PARAMETER(UserDataCount);
    UNREFERENCED_PARAMETER(UserData);

    if (EventDescriptor == NULL)
        return ERROR_INVALID_PARAMETER;

    return ERROR_SUCCESS;
}

/**
 * @brief
 * Starts an event tracing session.
 *
 * @return
 * ERROR_ACCESS_DENIED for valid parameters, as no trace session can be
 * started here.
 */
static
ULONG
EtwpStartTrace(
    _Out_opt_ PTRACEHANDLE SessionHandle,
    _In_ BOOL HasSessionName,
    _In_opt_ PEVENT_TRACE_PROPERTIES Properties)
{
    ULONG Error;

    if (!SessionHandle || !HasSessionName)
        return ERROR_INVALID_PARAMETER;

    Error = EtwpCheckTraceProperties(Properties);
    if (Error != ERROR_SUCCESS)
        return Error;

    *SessionHandle = 0;
    return ERROR_ACCESS_DENIED;
}

/**
 * @brief
 * Queries, updates, flushes or stops an event tracing session.
 *
 * @return
 * ERROR_WMI_INSTANCE_NOT_FOUND for valid parameters, as no trace session
 * exists here.
 */
static
ULONG
EtwpControlTrace(
    _In_opt_ PEVENT_TRACE_PROPERTIES Properties,
    _In_ ULONG ControlCode)
{
    ULONG Error;

    if (ControlCode != EVENT_TRACE_CONTROL_QUERY &&
        ControlCode != EVENT_TRACE_CONTROL_STOP &&
        ControlCode != EVENT_TRACE_CONTROL_UPDATE &&
        ControlCode != EVENT_TRACE_CONTROL_FLUSH)
    {
        return ERROR_INVALID_PARAMETER;
    }

    Error = EtwpCheckTraceProperties(Properties);
    if (Error != ERROR_SUCCESS)
        return Error;

    return ERROR_WMI_INSTANCE_NOT_FOUND;
}

ULONG
WINAPI
StartTraceW(
    _Out_ PTRACEHANDLE SessionHandle,
    _In_ LPCWSTR SessionName,
    _Inout_ PEVENT_TRACE_PROPERTIES Properties)
{
    return EtwpStartTrace(SessionHandle, SessionName != NULL, Properties);
}

ULONG
WINAPI
StartTraceA(
    _Out_ PTRACEHANDLE SessionHandle,
    _In_ LPCSTR SessionName,
    _Inout_ PEVENT_TRACE_PROPERTIES Properties)
{
    return EtwpStartTrace(SessionHandle, SessionName != NULL, Properties);
}

ULONG
WINAPI
ControlTraceW(
    _In_ TRACEHANDLE SessionHandle,
    _In_opt_ LPCWSTR SessionName,
    _Inout_ PEVENT_TRACE_PROPERTIES Properties,
    _In_ ULONG ControlCode)
{
    UNREFERENCED_PARAMETER(SessionHandle);
    UNREFERENCED_PARAMETER(SessionName);

    return EtwpControlTrace(Properties, ControlCode);
}

ULONG
WINAPI
ControlTraceA(
    _In_ TRACEHANDLE SessionHandle,
    _In_opt_ LPCSTR SessionName,
    _Inout_ PEVENT_TRACE_PROPERTIES Properties,
    _In_ ULONG ControlCode)
{
    UNREFERENCED_PARAMETER(SessionHandle);
    UNREFERENCED_PARAMETER(SessionName);

    return EtwpControlTrace(Properties, ControlCode);
}

ULONG
WINAPI
StopTraceW(
    _In_ TRACEHANDLE SessionHandle,
    _In_opt_ LPCWSTR SessionName,
    _Out_ PEVENT_TRACE_PROPERTIES Properties)
{
    return ControlTraceW(SessionHandle, SessionName, Properties, EVENT_TRACE_CONTROL_STOP);
}

ULONG
WINAPI
StopTraceA(
    _In_ TRACEHANDLE SessionHandle,
    _In_opt_ LPCSTR SessionName,
    _Out_ PEVENT_TRACE_PROPERTIES Properties)
{
    return ControlTraceA(SessionHandle, SessionName, Properties, EVENT_TRACE_CONTROL_STOP);
}

ULONG
WINAPI
QueryTraceW(
    _In_ TRACEHANDLE SessionHandle,
    _In_opt_ LPCWSTR SessionName,
    _Inout_ PEVENT_TRACE_PROPERTIES Properties)
{
    return ControlTraceW(SessionHandle, SessionName, Properties, EVENT_TRACE_CONTROL_QUERY);
}

ULONG
WINAPI
QueryTraceA(
    _In_ TRACEHANDLE SessionHandle,
    _In_opt_ LPCSTR SessionName,
    _Inout_ PEVENT_TRACE_PROPERTIES Properties)
{
    return ControlTraceA(SessionHandle, SessionName, Properties, EVENT_TRACE_CONTROL_QUERY);
}

ULONG
WINAPI
FlushTraceW(
    _In_ TRACEHANDLE SessionHandle,
    _In_opt_ LPCWSTR SessionName,
    _Inout_ PEVENT_TRACE_PROPERTIES Properties)
{
    return ControlTraceW(SessionHandle, SessionName, Properties, EVENT_TRACE_CONTROL_FLUSH);
}

ULONG
WINAPI
FlushTraceA(
    _In_ TRACEHANDLE SessionHandle,
    _In_opt_ LPCSTR SessionName,
    _Inout_ PEVENT_TRACE_PROPERTIES Properties)
{
    return ControlTraceA(SessionHandle, SessionName, Properties, EVENT_TRACE_CONTROL_FLUSH);
}

ULONG
EVNTAPI
EventWriteTransfer(
    _In_ REGHANDLE RegHandle,
    _In_ PCEVENT_DESCRIPTOR EventDescriptor,
    _In_opt_ LPCGUID ActivityId,
    _In_opt_ LPCGUID RelatedActivityId,
    _In_ ULONG UserDataCount,
    _In_reads_opt_(UserDataCount) PEVENT_DATA_DESCRIPTOR UserData)
{
    /* The activity and the one it relates to only mean something to a session
       reading the events back, and there is none, so this is EventWrite with
       two more arguments to ignore. */
    UNREFERENCED_PARAMETER(ActivityId);
    UNREFERENCED_PARAMETER(RelatedActivityId);

    return EventWrite(RegHandle, EventDescriptor, UserDataCount, UserData);
}


/*
 * The rest of the provider surface. These arrived alongside the ones above and
 * are reached through api-ms-win-eventing-provider-l1-1-0, which names the
 * whole set - an apiset resolves to one module, so a set that is only half
 * exported here leaves the other half unresolvable no matter which module the
 * table points at.
 *
 * They answer the way the others do: there is no session, so nothing is
 * enabled and nothing is written, and every caller is told so truthfully.
 */

/*
 * An activity id has to be unique within the trace and nothing more - no
 * session ever reads these back here. RPC's UuidCreate would be the usual
 * source, but advapi32 does not import rpcrt4 and should not start over this,
 * so the id is built from the clock and a per-process counter.
 */
static
VOID
EtwpMakeActivityId(
    _Out_ LPGUID ActivityId)
{
    static LONG Sequence = 0;
    FILETIME Now;
    ULARGE_INTEGER Time;
    ULONG Seed;

    GetSystemTimeAsFileTime(&Now);
    Time.LowPart = Now.dwLowDateTime;
    Time.HighPart = Now.dwHighDateTime;

    Seed = Time.LowPart ^ GetCurrentThreadId();

    ActivityId->Data1 = Time.LowPart;
    ActivityId->Data2 = (USHORT)(Time.HighPart & 0xFFFF);
    ActivityId->Data3 = (USHORT)(InterlockedIncrement(&Sequence) & 0xFFFF);
    *(PULONG)&ActivityId->Data4[0] = RtlRandom(&Seed);
    *(PULONG)&ActivityId->Data4[4] = RtlRandom(&Seed);
}

ULONG
EVNTAPI
EventActivityIdControl(
    _In_ ULONG ControlCode,
    _Inout_ LPGUID ActivityId)
{
    if (ActivityId == NULL)
        return ERROR_INVALID_PARAMETER;

    switch (ControlCode)
    {
        case EVENT_ACTIVITY_CTRL_GET_ID:
        case EVENT_ACTIVITY_CTRL_CREATE_ID:
        case EVENT_ACTIVITY_CTRL_GET_SET_ID:
        case EVENT_ACTIVITY_CTRL_CREATE_SET_ID:
            /*
             * An activity id only has to be unique, not meaningful, and a
             * caller that asks for one and is refused often gives up on
             * tracing altogether. Handing back a fresh GUID costs nothing and
             * is what a caller does with the answer anyway - tags events that
             * nothing here collects.
             */
            if (ControlCode != EVENT_ACTIVITY_CTRL_SET_ID)
                EtwpMakeActivityId(ActivityId);
            return ERROR_SUCCESS;

        case EVENT_ACTIVITY_CTRL_SET_ID:
            return ERROR_SUCCESS;

        default:
            return ERROR_INVALID_PARAMETER;
    }
}

BOOLEAN
EVNTAPI
EventProviderEnabled(
    _In_ REGHANDLE RegHandle,
    _In_ UCHAR Level,
    _In_ ULONGLONG Keyword)
{
    UNREFERENCED_PARAMETER(RegHandle);
    UNREFERENCED_PARAMETER(Level);
    UNREFERENCED_PARAMETER(Keyword);

    /* Nothing is collecting, so no level or keyword is ever enabled */
    return FALSE;
}

ULONG
EVNTAPI
EventWriteEx(
    _In_ REGHANDLE RegHandle,
    _In_ PCEVENT_DESCRIPTOR EventDescriptor,
    _In_ ULONG64 Filter,
    _In_ ULONG Flags,
    _In_opt_ LPCGUID ActivityId,
    _In_opt_ LPCGUID RelatedActivityId,
    _In_ ULONG UserDataCount,
    _In_reads_opt_(UserDataCount) PEVENT_DATA_DESCRIPTOR UserData)
{
    UNREFERENCED_PARAMETER(Filter);
    UNREFERENCED_PARAMETER(Flags);

    return EventWriteTransfer(RegHandle, EventDescriptor, ActivityId,
                              RelatedActivityId, UserDataCount, UserData);
}

ULONG
EVNTAPI
EventWriteString(
    _In_ REGHANDLE RegHandle,
    _In_ UCHAR Level,
    _In_ ULONGLONG Keyword,
    _In_ PCWSTR String)
{
    UNREFERENCED_PARAMETER(RegHandle);
    UNREFERENCED_PARAMETER(Level);
    UNREFERENCED_PARAMETER(Keyword);

    if (String == NULL)
        return ERROR_INVALID_PARAMETER;

    return ERROR_SUCCESS;
}

/*
 * The controller side. EnableTraceEx2 is how a session turns a provider on,
 * and CloseTrace ends a consumer session opened by OpenTrace - which here
 * always fails, so there is never a handle to close.
 */
ULONG
WINAPI
EnableTraceEx2(
    _In_ TRACEHANDLE TraceHandle,
    _In_ LPCGUID ProviderId,
    _In_ ULONG ControlCode,
    _In_ UCHAR Level,
    _In_ ULONGLONG MatchAnyKeyword,
    _In_ ULONGLONG MatchAllKeyword,
    _In_ ULONG Timeout,
    _In_opt_ PVOID EnableParameters)
{
    UNREFERENCED_PARAMETER(Level);
    UNREFERENCED_PARAMETER(MatchAnyKeyword);
    UNREFERENCED_PARAMETER(MatchAllKeyword);
    UNREFERENCED_PARAMETER(Timeout);
    UNREFERENCED_PARAMETER(EnableParameters);

    if (ProviderId == NULL)
        return ERROR_INVALID_PARAMETER;

    if (ControlCode != EVENT_CONTROL_CODE_DISABLE_PROVIDER &&
        ControlCode != EVENT_CONTROL_CODE_ENABLE_PROVIDER &&
        ControlCode != EVENT_CONTROL_CODE_CAPTURE_STATE)
    {
        return ERROR_INVALID_PARAMETER;
    }

    /*
     * There is no session behind the handle, so say so rather than reporting
     * that a provider was enabled. A caller that gets this back stops trying;
     * one that is told ERROR_SUCCESS waits for events that never arrive.
     */
    if (TraceHandle == 0)
        return ERROR_INVALID_HANDLE;

    return ERROR_WMI_INSTANCE_NOT_FOUND;
}

ULONG
WINAPI
CloseTrace(
    _In_ TRACEHANDLE TraceHandle)
{
    /* OpenTrace never hands out a handle, so there is never one to close */
    UNREFERENCED_PARAMETER(TraceHandle);

    return ERROR_INVALID_HANDLE;
}

/*
 * Arguments are checked as Windows checks them, then a request bound for a
 * session gets the answer Windows gives for a session that does not exist.
 * ReactOS has no performance counters, so the counter limit is zero.
 */

/* Size of the enable flags of a session: eight groups of 32 flags */
#define ETWP_ENABLE_FLAGS_SIZE (8 * sizeof(ULONG))

/* Size of the TraceInfoReserved15 request */
#define ETWP_RESERVED15_SIZE 16

/* Limits of event lists, in CLASSIC_EVENT_ID entries */
#define ETWP_MAX_STACK_TRACING_EVENTS 256
#define ETWP_MAX_PMC_EVENTS 4
#define ETWP_MAX_CONTEXT_REGISTER_EVENTS 8

/* Most LBR events a session can filter on */
#define ETWP_MAX_LBR_EVENTS 4

/* Periodic capture state limits reported by TracePeriodicCaptureStateInfo */
#define ETWP_MIN_CAPTURE_STATE_SECONDS 5
#define ETWP_MAX_CAPTURE_STATE_PROVIDERS 16

static
ULONG
EtwpProfileStatusToError(
    _In_ NTSTATUS Status)
{
    if (NT_SUCCESS(Status))
        return ERROR_SUCCESS;

    return RtlNtStatusToDosError(Status);
}

ULONG
WMIAPI
TraceQueryInformation(
    _In_ TRACEHANDLE SessionHandle,
    _In_ TRACE_INFO_CLASS InformationClass,
    _Out_writes_bytes_(InformationLength) PVOID TraceInformation,
    _In_ ULONG InformationLength,
    _Out_opt_ PULONG ReturnLength)
{
    PTRACE_PROFILE_INTERVAL Interval;
    PTRACE_VERSION_INFO Version;
    PTRACE_PERIODIC_CAPTURE_STATE_INFO Capture;

    switch (InformationClass)
    {
        case TraceSystemTraceEnableFlagsInfo:
            if (ReturnLength)
                *ReturnLength = ETWP_ENABLE_FLAGS_SIZE;

            if (InformationLength < ETWP_ENABLE_FLAGS_SIZE)
                return ERROR_BAD_LENGTH;

            return ERROR_WMI_INSTANCE_NOT_FOUND;

        case TraceSampledProfileIntervalInfo:
            if (SessionHandle)
                return ERROR_INVALID_PARAMETER;

            if (ReturnLength)
                *ReturnLength = sizeof(*Interval);

            if (InformationLength != sizeof(*Interval))
                return ERROR_BAD_LENGTH;

            Interval = TraceInformation;
            return EtwpProfileStatusToError(NtQueryIntervalProfile((KPROFILE_SOURCE)Interval->Source,
                                                                   &Interval->Interval));

        case TraceProfileSourceConfigInfo:
        case TraceProfileSourceListInfo:
            if (SessionHandle)
                return ERROR_INVALID_PARAMETER;

            /* The kernel keeps no profile source table to report */
            if (ReturnLength)
                *ReturnLength = 0;

            return ERROR_NOT_SUPPORTED;

        case TraceVersionInfo:
            if (SessionHandle)
                return ERROR_INVALID_PARAMETER;

            if (ReturnLength)
                *ReturnLength = sizeof(*Version);

            if (InformationLength != sizeof(*Version))
                return ERROR_BAD_LENGTH;

            /* Only the version is written; Reserved is left as the caller had it */
            Version = TraceInformation;
            Version->EtwTraceProcessingVersion = 1;
            return ERROR_SUCCESS;

        case TraceDisallowListQuery:
            if (ReturnLength)
                *ReturnLength = InformationLength;

            return ERROR_INVALID_PARAMETER;

        case TraceInfoReserved15:
            if (InformationLength != ETWP_RESERVED15_SIZE)
                return ERROR_BAD_LENGTH;

            if (ReturnLength)
                *ReturnLength = InformationLength;

            return ERROR_INVALID_PARAMETER;

        case TracePeriodicCaptureStateInfo:
            if (!InformationLength || !TraceInformation)
                return ERROR_INVALID_PARAMETER;

            if (InformationLength < sizeof(*Capture))
                return ERROR_INCORRECT_SIZE;

            if (ReturnLength)
                *ReturnLength = sizeof(*Capture);

            Capture = TraceInformation;
            RtlZeroMemory(Capture, sizeof(*Capture));
            Capture->CaptureStateFrequencyInSeconds = ETWP_MIN_CAPTURE_STATE_SECONDS;
            Capture->ProviderCount = ETWP_MAX_CAPTURE_STATE_PROVIDERS;
            return ERROR_SUCCESS;

        case TraceMaxPmcCounterQuery:
            if (!TraceInformation || InformationLength != sizeof(ULONG))
                return ERROR_INVALID_PARAMETER;

            *(PULONG)TraceInformation = 0;
            if (ReturnLength)
                *ReturnLength = sizeof(ULONG);

            return ERROR_SUCCESS;

        case TraceStreamCount:
            if (!TraceInformation || InformationLength != sizeof(ULONG))
                return ERROR_INVALID_PARAMETER;

            if (ReturnLength)
                *ReturnLength = 0;

            return ERROR_INVALID_PARAMETER;

        case TracePmcCounterOwners:
            if (SessionHandle || !TraceInformation || InformationLength < sizeof(ULONG64))
                return ERROR_INVALID_PARAMETER;

            if (ReturnLength)
                *ReturnLength = 0;

            return ERROR_NOT_SUPPORTED;

        case TracePmcSessionInformation:
            if (SessionHandle)
                return ERROR_INVALID_PARAMETER;

            /* No session has counters enabled, so the list is empty */
            if (ReturnLength)
                *ReturnLength = 0;

            return ERROR_SUCCESS;

        default:
            return ERROR_NOT_SUPPORTED;
    }
}

ULONG
WMIAPI
TraceSetInformation(
    _In_ TRACEHANDLE SessionHandle,
    _In_ TRACE_INFO_CLASS InformationClass,
    _In_reads_bytes_(InformationLength) PVOID TraceInformation,
    _In_ ULONG InformationLength)
{
    PTRACE_PROFILE_INTERVAL Interval;
    PTRACE_PERIODIC_CAPTURE_STATE_INFO Capture;
    ULONG Count;
    ULONG Limit;

    switch (InformationClass)
    {
        case TraceStackTracingInfo:
        case TracePmcEventListInfo:
            if (InformationLength % sizeof(CLASSIC_EVENT_ID))
                return ERROR_INCORRECT_SIZE;

            Count = InformationLength / sizeof(CLASSIC_EVENT_ID);
            Limit = (InformationClass == TraceStackTracingInfo) ? ETWP_MAX_STACK_TRACING_EVENTS :
                                                                  ETWP_MAX_PMC_EVENTS;
            if (Count > Limit)
                return ERROR_INCORRECT_SIZE;

            if (Count && !TraceInformation)
                return ERROR_INVALID_PARAMETER;

            return ERROR_WMI_INSTANCE_NOT_FOUND;

        case TraceSystemTraceEnableFlagsInfo:
            if (InformationLength > ETWP_ENABLE_FLAGS_SIZE || (InformationLength % sizeof(ULONG)))
                return ERROR_INVALID_PARAMETER;

            return ERROR_WMI_INSTANCE_NOT_FOUND;

        case TraceSampledProfileIntervalInfo:
            if (SessionHandle)
                return ERROR_INVALID_PARAMETER;

            if (InformationLength != sizeof(*Interval))
                return ERROR_BAD_LENGTH;

            Interval = TraceInformation;
            return EtwpProfileStatusToError(NtSetIntervalProfile(Interval->Interval,
                                                                 (KPROFILE_SOURCE)Interval->Source));

        case TraceProfileSourceConfigInfo:
        case TracePmcCounterListInfo:
        case TraceLbrEventListInfo:
            /* Counter lists are bounded by the counters there are, which is none */
            Limit = (InformationClass == TraceLbrEventListInfo) ? ETWP_MAX_LBR_EVENTS : 0;

            if (InformationLength % sizeof(ULONG))
                return ERROR_INCORRECT_SIZE;

            Count = InformationLength / sizeof(ULONG);
            if (Count > Limit)
                return ERROR_INCORRECT_SIZE;

            if (!Count || !TraceInformation)
                return ERROR_INVALID_PARAMETER;

            return ERROR_WMI_INSTANCE_NOT_FOUND;

        case TraceSetDisallowList:
            if (InformationLength && !TraceInformation)
                return ERROR_INVALID_PARAMETER;

            if (InformationLength % sizeof(GUID))
                return ERROR_INCORRECT_SIZE;

            return ERROR_INVALID_PARAMETER;

        case TraceInfoReserved15:
            if (InformationLength != ETWP_RESERVED15_SIZE || !TraceInformation)
                return ERROR_INVALID_PARAMETER;

            /* Windows writes the logger ID over the first ULONG before sending it */
            *(PULONG)TraceInformation = (USHORT)SessionHandle;
            return ERROR_INVALID_PARAMETER;

        case TracePeriodicCaptureStateListInfo:
            Capture = TraceInformation;
            if (!InformationLength != !Capture)
                return ERROR_INVALID_PARAMETER;

            /* An empty list clears the setting of a session, and there is none */
            if (!InformationLength)
                return ERROR_INVALID_PARAMETER;

            if (InformationLength < sizeof(*Capture))
                return ERROR_INCORRECT_SIZE;

            if (!Capture->ProviderCount != !Capture->CaptureStateFrequencyInSeconds ||
                Capture->CaptureStateFrequencyInSeconds < ETWP_MIN_CAPTURE_STATE_SECONDS ||
                Capture->ProviderCount > ETWP_MAX_CAPTURE_STATE_PROVIDERS)
            {
                return ERROR_INVALID_PARAMETER;
            }

            if (InformationLength - sizeof(*Capture) != Capture->ProviderCount * sizeof(GUID))
                return ERROR_INCORRECT_SIZE;

            return ERROR_INVALID_PARAMETER;

        case TraceProviderBinaryTracking:
            /* A bad argument and a missing session get the same answer */
            return ERROR_INVALID_PARAMETER;

        case TraceLbrConfigurationInfo:
            if (InformationLength != sizeof(ULONG))
                return ERROR_INVALID_PARAMETER;

            return ERROR_WMI_INSTANCE_NOT_FOUND;

        case TraceStackCachingInfo:
        case TraceUnifiedStackCachingInfo:
            if (!TraceInformation || InformationLength != sizeof(TRACE_STACK_CACHING_INFO))
                return ERROR_INVALID_PARAMETER;

            return ERROR_NOT_SUPPORTED;

        case TraceContextRegisterInfo:
            /* Two ULONGs of register types, then the events */
            if (InformationLength < 2 * sizeof(ULONG))
                return ERROR_INCORRECT_SIZE;

            InformationLength -= 2 * sizeof(ULONG);
            if (InformationLength % sizeof(CLASSIC_EVENT_ID))
                return ERROR_INCORRECT_SIZE;

            Count = InformationLength / sizeof(CLASSIC_EVENT_ID);
            if (Count > ETWP_MAX_CONTEXT_REGISTER_EVENTS)
                return ERROR_INCORRECT_SIZE;

            if (Count && !TraceInformation)
                return ERROR_INVALID_PARAMETER;

            return ERROR_WMI_INSTANCE_NOT_FOUND;

        default:
            return ERROR_NOT_SUPPORTED;
    }
}

/* EOF */
