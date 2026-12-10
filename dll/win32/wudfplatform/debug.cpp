/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Debugger checks, driver stop and the unhandled exception path
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "platformp.h"

/* Swappable process hooks, stored encoded */
static struct
{
    PVOID PreDriverStop;
    PVOID TerminateProcess;
    PVOID IsUserDebuggerPresent;
    PVOID IsKernelDebuggerPresent;
    PVOID UserBreakpoint;
    PVOID KernelBreakpoint;
    HANDLE WerSwitch;
} g_Hooks;

static PVOID g_ErrorReportCheckModule;
static PVOID g_ErrorReportBuildLogList;

static
BOOL
NTAPI
DefaultPreDriverStop(VOID)
{
    return TRUE;
}

static
BOOL
NTAPI
DefaultUserDebuggerCheck(VOID)
{
    return IsDebuggerPresent();
}

/* Counts the kernel debugger only when it is enabled and connected */
static
BOOL
NTAPI
DefaultKernelDebuggerCheck(VOID)
{
    SYSTEM_KERNEL_DEBUGGER_INFORMATION Info;

    RtlZeroMemory(&Info, sizeof(Info));
    if (!NT_SUCCESS(NtQuerySystemInformation(SystemKernelDebuggerInformation,
                                             &Info,
                                             sizeof(Info),
                                             NULL)))
    {
        return FALSE;
    }

    return (Info.KernelDebuggerEnabled == TRUE && Info.KernelDebuggerNotPresent == FALSE);
}

static
VOID
NTAPI
DefaultUserBreakpoint(VOID)
{
    DebugBreak();
}

static
VOID
NTAPI
DefaultKernelBreakpoint(VOID)
{
    DbgBreakPoint();
}

static
BOOL
WINAPI
DefaultTerminateProcess(
    _In_ HANDLE Process,
    _In_ UINT ExitCode)
{
    return TerminateProcess(Process, ExitCode);
}

static
VOID
ResetWerSwitch(VOID)
{
    if (g_Hooks.WerSwitch != NULL)
    {
        CloseHandle(g_Hooks.WerSwitch);
        g_Hooks.WerSwitch = NULL;
    }
}

BOOLEAN
PlatformTestingWerReportIsEnabled(VOID)
{
    HANDLE Switch;

    if (!g_PauseWatsonReportAllowed)
        return TRUE;

    /* A test that holds the named event open has paused report submission */
    Switch = OpenEventW(SYNCHRONIZE, FALSE, WUDF_TESTING_EVENT_NAME);
    if (Switch == NULL)
        return TRUE;

    CloseHandle(Switch);
    return FALSE;
}

BOOL
PlatformCallPreDriverStop(VOID)
{
    PFN_WUDF_PRE_DRIVER_STOP Routine = (PFN_WUDF_PRE_DRIVER_STOP)DecodePointer(g_Hooks.PreDriverStop);

    return Routine();
}

VOID
PlatformTerminate(
    _In_ WDF_HOST_EXIT_CODE ExitCode)
{
    PFN_WUDF_TERMINATE_PROCESS Routine = (PFN_WUDF_TERMINATE_PROCESS)DecodePointer(g_Hooks.TerminateProcess);

    Routine(GetCurrentProcess(), (UINT)ExitCode);
}

BOOL
NTAPI
WudfIsKdIgnoringUmExceptions(VOID)
{
    UCHAR Flags = 0;

    if (!NT_SUCCESS(NtQuerySystemInformation(SystemKernelDebuggerFlags, &Flags, sizeof(Flags), NULL)))
        return FALSE;

    return Flags;
}

/* Breaks into whichever debugger is around; the caller then ends the process */
BOOLEAN
PlatformStopBreakpoint(VOID)
{
    if (WudfIsUserDebuggerPresent())
    {
        WudfDebugBreakPoint(WudfPlatformUserBreakin);
        return TRUE;
    }

    if (WudfIsKernelDebuggerPresent())
    {
        if (!WudfIsKdIgnoringUmExceptions())
        {
            WudfDebugBreakPoint(WudfPlatformKernelBreakin);
            return TRUE;
        }

        UmdfDbgPrint("**** UMDF: NoUMEx setting detected, will not break into kernel debugger.\n");
    }

    return TRUE;
}

VOID
PlatformStopTail(
    _In_ WDF_HOST_EXIT_CODE ExitCode)
{
    if (PlatformStopBreakpoint())
        PlatformTerminate(ExitCode);
}

VOID
PlatformCore::StopProcess(
    _In_ WdfDriverStopType Kind,
    _In_ ULONG64 Code,
    _In_opt_ PCWSTR Location,
    _In_opt_ PCSTR Message,
    _In_opt_ PCONTEXT Context,
    _In_opt_ PSTR ActiveDriver)
{
    WDF_HOST_EXIT_CODE ExitCode = WdfHostExit_InternalDriverStopReported;
    PCWSTR KindName;

    UNREFERENCED_PARAMETER(ActiveDriver);

    KindName = ((ULONG)Kind < WdfDriverStopTypeMax) ? g_ErrorTypeNames[Kind] : L"(Unrecognized)";

    UmdfDbgPrint("\n**** WUDF DriverStop - %S error %#I64x\n**** in %S\n**** %S:\n%s, Context Record: .cxr 0x%p\n\n",
                 KindName,
                 Code,
                 ComponentName(m_Process.Component),
                 Location,
                 (Message != NULL) ? Message : "",
                 Context);

    FlushAllTraceSessions();

    if (m_DebugModeCount != 0 || PlatformCallPreDriverStop() != TRUE)
    {
        PlatformStopTail(ExitCode);
        return;
    }

    WaitForSingleObject(g_DriverStopLock, INFINITE);

    if (PlatformStopBreakpoint())
    {
        DumpHardwareIdList(m_Process.HardwareIdListFileName);

        /* Windows Error Reporting is not available here, so the report always fails */
        if (!g_SecureMode && PlatformTestingWerReportIsEnabled())
            ExitCode = WdfHostExit_InternalDriverStopReportFailed;

        PlatformTerminate(ExitCode);
    }

    ReleaseSemaphore(g_DriverStopLock, 1, NULL);
}

LONG
PlatformCore::HandleUnhandledException(
    _In_ PEXCEPTION_POINTERS Exception)
{
    PEXCEPTION_RECORD Record = Exception->ExceptionRecord;
    WDF_HOST_EXIT_CODE ExitCode = WdfHostExit_InternalDriverStopReported;
    ULONG Index;

    UmdfDbgPrint("\n**** WUDF Unhandled Exception %#x @ %p, Exception Record: .exr 0x%p, Context Record: .cxr 0x%p ****\n\n",
                 Record->ExceptionCode,
                 Record->ExceptionAddress,
                 Record,
                 Exception->ContextRecord);

    /* Heap corruption and pools that opted out of reporting only get the break */
    if (Record->ExceptionCode == STATUS_HEAP_CORRUPTION ||
        (m_PoolOptions != NULL &&
         m_PoolOptions->UnhandledExceptionMode == WdfHostUnhandledExceptionModeNoWer))
    {
        PlatformStopBreakpoint();
        return EXCEPTION_CONTINUE_SEARCH;
    }

    for (Index = 0; Index < Record->NumberParameters; Index++)
        UmdfDbgPrint("    Parameter %d: %p\n", Index, (PVOID)Record->ExceptionInformation[Index]);

    if (m_ExceptionFilterActive)
    {
        UmdfDbgPrint("\nWUDF Unhandled Exception Filter raised an exception, causing the exception handler to be called again. Submitting a minimal WER report\n\n");

        if (PlatformTestingWerReportIsEnabled())
        {
            UmdfDbgPrint("\nFailed to submit a WER report. HRESULT = %d\n", E_NOTIMPL);
            ExitCode = WdfHostExit_InternalDriverStopReportFailed;
        }

        PlatformStopBreakpoint();
        PlatformTerminate(ExitCode);
    }
    else
    {
        m_ExceptionFilterActive = TRUE;
    }

    FlushAllTraceSessions();

    if (m_DebugModeCount != 0 || PlatformCallPreDriverStop() != TRUE)
    {
        PlatformStopTail(ExitCode);
    }
    else
    {
        WaitForSingleObject(g_DriverStopLock, INFINITE);

        if (PlatformStopBreakpoint())
        {
            if (m_Process.HardwareIdListFileName != NULL)
                DumpHardwareIdList(m_Process.HardwareIdListFileName);

            if (PlatformTestingWerReportIsEnabled())
                ExitCode = WdfHostExit_InternalDriverStopReportFailed;

            PlatformTerminate(ExitCode);
        }

        ReleaseSemaphore(g_DriverStopLock, 1, NULL);
    }

    m_ExceptionFilterActive = FALSE;
    return EXCEPTION_CONTINUE_EXECUTION;
}

LONG
WINAPI
PlatformCore::UnhandledExceptionFilter(
    _In_ PEXCEPTION_POINTERS Exception)
{
    return g_CorePlatform->HandleUnhandledException(Exception);
}

VOID
STDMETHODCALLTYPE
PlatformCore::UmdfDriverStop(
    _In_ WdfDriverStopType Kind,
    _In_ ULONG64 Code,
    _In_opt_ PCWSTR Location,
    _In_opt_ PCSTR Message,
    _In_opt_ PCONTEXT Context)
{
    StopProcess(Kind, Code, Location, Message, Context, NULL);
}

VOID
STDMETHODCALLTYPE
PlatformCore::UmdfDriverStopWithActiveDriver(
    _In_ WdfDriverStopType Kind,
    _In_ ULONG64 Code,
    _In_opt_ PCWSTR Location,
    _In_opt_ PCSTR Message,
    _In_opt_ PCONTEXT Context,
    _In_opt_ PSTR ActiveDriver)
{
    StopProcess(Kind, Code, Location, Message, Context, ActiveDriver);
}

BOOL
STDMETHODCALLTYPE
PlatformCore::IsUserDebuggerPresent(VOID)
{
    return WudfIsUserDebuggerPresent();
}

BOOL
STDMETHODCALLTYPE
PlatformCore::IsKernelDebuggerPresent(VOID)
{
    return WudfIsKernelDebuggerPresent();
}

BOOL
STDMETHODCALLTYPE
PlatformCore::IsAnyDebuggerPresent(VOID)
{
    return WudfIsAnyDebuggerPresent();
}

VOID
STDMETHODCALLTYPE
PlatformCore::DebugBreakPoint(
    _In_ WudfBreakPointType Type)
{
    WudfDebugBreakPoint(Type);
}

VOID
STDMETHODCALLTYPE
PlatformCore::WaitForDebugger(
    _In_ ULONG Seconds,
    _In_ WudfDebuggerType Type)
{
    WudfWaitForDebugger(Seconds, Type);
}

extern "C"
{

BOOL
NTAPI
WudfIsUserDebuggerPresent(VOID)
{
    PFN_WUDF_DEBUGGER_CHECK Routine = (PFN_WUDF_DEBUGGER_CHECK)DecodePointer(g_Hooks.IsUserDebuggerPresent);

    return Routine();
}

BOOL
NTAPI
WudfIsKernelDebuggerPresent(VOID)
{
    PFN_WUDF_DEBUGGER_CHECK Routine = (PFN_WUDF_DEBUGGER_CHECK)DecodePointer(g_Hooks.IsKernelDebuggerPresent);

    return Routine();
}

BOOL
NTAPI
WudfIsAnyDebuggerPresent(VOID)
{
    BOOL Present = WudfIsUserDebuggerPresent();

    if (!Present)
        Present = WudfIsKernelDebuggerPresent();

    return Present;
}

VOID
NTAPI
WudfDebugBreakPoint(
    _In_ WudfBreakPointType Type)
{
    PFN_WUDF_BREAKPOINT Routine;

    if ((Type & WudfPlatformUserBreakin) && WudfIsUserDebuggerPresent() == TRUE)
    {
        Routine = (PFN_WUDF_BREAKPOINT)DecodePointer(g_Hooks.UserBreakpoint);
        Routine();
        return;
    }

    if ((Type & WudfPlatformKernelBreakin) && WudfIsKernelDebuggerPresent() == TRUE)
    {
        Routine = (PFN_WUDF_BREAKPOINT)DecodePointer(g_Hooks.KernelBreakpoint);
        Routine();
    }
}

VOID
NTAPI
WudfWaitForDebugger(
    _In_ ULONG TimeoutSeconds,
    _In_ WudfDebuggerType Type)
{
    ULONG Remaining = TimeoutSeconds;

    UmdfDbgPrint("UMDF: Waiting %d seconds for debugger to attach.\n", TimeoutSeconds);

    do
    {
        if (WudfIsUserDebuggerPresent() == TRUE)
        {
            UmdfDbgPrint("UMDF: User-mode debugger found - breaking in.\n");
            WudfDebugBreakPoint(WudfPlatformUserBreakin);
            return;
        }

        if (Remaining == 0)
            break;

        Sleep(1000);
        Remaining -= 1;
    } while (Remaining != 0);

    UmdfDbgPrint("UMDF: No user-mode debugger found.\n");

    if (Type != WudfPlatformUserOrKernelDebugger)
        return;

    if (WudfIsKernelDebuggerPresent() == TRUE)
    {
        UmdfDbgPrint("Breaking into kernel debugger.\n");
        WudfDebugBreakPoint(WudfPlatformKernelBreakin);
        return;
    }

    UmdfDbgPrint("UMDF: No kernel-mode debugger found.\n");
}

LONG
NTAPI
PlatformUnhandledExceptionFilter(
    _In_ PEXCEPTION_POINTERS Exception)
{
    return PlatformCore::UnhandledExceptionFilter(Exception);
}

/* Writing a dump needs Windows Error Reporting, which this system does not have */
BOOLEAN
NTAPI
PlatformSimulateUnhandledException(
    _In_ PCWSTR FullMinidumpPath)
{
    UNREFERENCED_PARAMETER(FullMinidumpPath);

    UmdfDbgPrint("\nFailed to generate a simulated minidump. HRESULT = %d\n", E_NOTIMPL);
    return FALSE;
}

VOID
NTAPI
SetPlatformErrorReportingCallbacks(
    _In_opt_ PVOID CheckModule,
    _In_opt_ PVOID BuildLogList)
{
    g_ErrorReportCheckModule = CheckModule;
    g_ErrorReportBuildLogList = BuildLogList;
}

VOID
NTAPI
SetPlatformTestingCallbacks(
    _In_ PWUDF_PLATFORM_TESTING_CALLBACKS Callbacks)
{
    if (Callbacks->PreDriverStop != NULL)
        g_Hooks.PreDriverStop = EncodePointer((PVOID)Callbacks->PreDriverStop);

    if (Callbacks->TerminateProcess != NULL)
        g_Hooks.TerminateProcess = EncodePointer((PVOID)Callbacks->TerminateProcess);

    if (Callbacks->IsUserDebuggerPresent != NULL)
        g_Hooks.IsUserDebuggerPresent = EncodePointer((PVOID)Callbacks->IsUserDebuggerPresent);

    if (Callbacks->IsKernelDebuggerPresent != NULL)
        g_Hooks.IsKernelDebuggerPresent = EncodePointer((PVOID)Callbacks->IsKernelDebuggerPresent);

    if (Callbacks->UserBreakpoint != NULL)
        g_Hooks.UserBreakpoint = EncodePointer((PVOID)Callbacks->UserBreakpoint);

    if (Callbacks->KernelBreakpoint != NULL)
        g_Hooks.KernelBreakpoint = EncodePointer((PVOID)Callbacks->KernelBreakpoint);

    ResetWerSwitch();

    /* Holding this named event open is how a test pauses report submission */
    if (!Callbacks->SubmitWerReport)
        g_Hooks.WerSwitch = CreateEventW(NULL, FALSE, FALSE, WUDF_TESTING_EVENT_NAME);
}

VOID
NTAPI
ClearPlatformTestingCallbacks(VOID)
{
    g_Hooks.PreDriverStop = EncodePointer((PVOID)DefaultPreDriverStop);
    g_Hooks.TerminateProcess = EncodePointer((PVOID)DefaultTerminateProcess);
    g_Hooks.IsUserDebuggerPresent = EncodePointer((PVOID)DefaultUserDebuggerCheck);
    g_Hooks.IsKernelDebuggerPresent = EncodePointer((PVOID)DefaultKernelDebuggerCheck);
    g_Hooks.UserBreakpoint = EncodePointer((PVOID)DefaultUserBreakpoint);
    g_Hooks.KernelBreakpoint = EncodePointer((PVOID)DefaultKernelBreakpoint);

    ResetWerSwitch();
}

}
