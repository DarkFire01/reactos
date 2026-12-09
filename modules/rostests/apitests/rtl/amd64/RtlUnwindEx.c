/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Tests for x64 collided unwinds and nested exceptions
 */

#include <rtltests.h>
#include <pseh/pseh2.h>

#define THROW_CODE          0xE0C0FFE1
#define COLLIDE_CODE        0xE0C0FFE2
#define UNWIND_CODE         0xE0C0FFE3
#define NESTED_FIRST_CODE   0xE0C0FFE4
#define NESTED_SECOND_CODE  0xE0C0FFE5

#define RETURN_MARKER       0x0000000012345678ULL
#define RDX_MARKER          0x5A5A00C0FFEE5A5AULL
#define NOT_RETURNED        0xDEADDEADDEADDEADULL

#define LANDING_OFFSET      0x0C
#define TRAMPOLINE_OFFSET   0x20
#define UNWIND_INFO_OFFSET  0x40
#define FUNCTION_OFFSET     0x60

typedef enum _UNWIND_TEST_MODE
{
    ModeUnwindFromHandler,
    ModeRaiseFromHandler
} UNWIND_TEST_MODE;

typedef ULONG64 (*PDYN_FUNCTION)(VOID (*Callback)(VOID));

/* Calls the callback in rcx, the landing pad returns rdx */
static const UCHAR DynCode[] =
{
    0x48, 0x83, 0xEC, 0x28, /* sub rsp, 28h */
    0xFF, 0xD1,             /* call rcx */
    0x90,                   /* nop */
    0x48, 0x83, 0xC4, 0x28, /* add rsp, 28h */
    0xC3,                   /* ret */
    0x48, 0x89, 0xD0,       /* mov rax, rdx */
    0x48, 0x83, 0xC4, 0x28, /* add rsp, 28h */
    0xC3                    /* ret */
};

/* Version 1, EHANDLER | UHANDLER, UWOP_ALLOC_SMALL 28h, handler RVA */
static const UCHAR DynUnwindInfo[] =
{
    0x19, 0x04, 0x01, 0x00,
    0x04, 0x42, 0x00, 0x00,
    TRAMPOLINE_OFFSET, 0x00, 0x00, 0x00
};

static PDYN_FUNCTION g_DynFunction;
static ULONG64 g_LandingIp;
static UNWIND_TEST_MODE g_Mode;
static EXCEPTION_RECORD g_UnwindRecord;
static CONTEXT g_UnwindContext;

static ULONG g_TargetCalls;
static ULONG g_TargetFlags;
static ULONG g_MissingTargetCalls;
static ULONG g_CollideCalls;
static ULONG g_CollideFlags;
static ULONG g_ThrowerCollideFilters;
static BOOLEAN g_TargetIpMatches;
static BOOLEAN g_ContextMatches;
static BOOLEAN g_FrameMatches;
static BOOLEAN g_RaxMatches;

static
VOID
StartUnwindToFrame(
    _In_ PVOID EstablisherFrame,
    _In_ PCONTEXT ContextRecord,
    _In_ PDISPATCHER_CONTEXT DispatcherContext)
{
    RtlZeroMemory(&g_UnwindRecord, sizeof(g_UnwindRecord));
    g_UnwindRecord.ExceptionCode = UNWIND_CODE;

    RtlUnwindEx(EstablisherFrame,
                (PVOID)g_LandingIp,
                &g_UnwindRecord,
                (PVOID)RETURN_MARKER,
                ContextRecord,
                DispatcherContext->HistoryTable);

    ok(FALSE, "RtlUnwindEx returned\n");
}

static
EXCEPTION_DISPOSITION
NTAPI
DynHandler(
    _Inout_ PEXCEPTION_RECORD ExceptionRecord,
    _In_ PVOID EstablisherFrame,
    _Inout_ PCONTEXT ContextRecord,
    _Inout_ PDISPATCHER_CONTEXT DispatcherContext)
{
    EXCEPTION_RECORD Record;
    ULONG Flags = ExceptionRecord->ExceptionFlags;

    if (ExceptionRecord->ExceptionCode == UNWIND_CODE)
    {
        /* Without the target flag a GCC style handler would unwind again */
        if (!(Flags & EXCEPTION_TARGET_UNWIND))
        {
            g_MissingTargetCalls++;
            return ExceptionContinueSearch;
        }

        g_TargetCalls++;
        g_TargetFlags = Flags;
        g_TargetIpMatches = (DispatcherContext->TargetIp == g_LandingIp);
        g_ContextMatches = (DispatcherContext->ContextRecord == ContextRecord);
        g_FrameMatches = (DispatcherContext->EstablisherFrame == (ULONG64)EstablisherFrame);
        g_RaxMatches = (ContextRecord->Rax == RETURN_MARKER);

        DispatcherContext->ContextRecord->Rdx = RDX_MARKER;
        return ExceptionContinueSearch;
    }

    if (ExceptionRecord->ExceptionCode == COLLIDE_CODE)
    {
        g_CollideCalls++;
        g_CollideFlags = Flags;
        g_FrameMatches = (DispatcherContext->EstablisherFrame == (ULONG64)EstablisherFrame);
        StartUnwindToFrame(EstablisherFrame, ContextRecord, DispatcherContext);
        return ExceptionContinueSearch;
    }

    /* The first unwind runs this frame's termination handler */
    if ((ExceptionRecord->ExceptionCode == THROW_CODE) && (Flags & EXCEPTION_UNWINDING))
    {
        if (g_Mode == ModeUnwindFromHandler)
        {
            StartUnwindToFrame(EstablisherFrame, &g_UnwindContext, DispatcherContext);
        }
        else
        {
            RtlZeroMemory(&Record, sizeof(Record));
            Record.ExceptionCode = COLLIDE_CODE;
            Record.ExceptionFlags = EXCEPTION_NONCONTINUABLE;
            RtlRaiseException(&Record);
        }
    }

    return ExceptionContinueSearch;
}

static
LONG
ThrowerFilter(
    _In_ PEXCEPTION_POINTERS Pointers)
{
    if (Pointers->ExceptionRecord->ExceptionCode == COLLIDE_CODE)
        g_ThrowerCollideFilters++;

    return EXCEPTION_CONTINUE_SEARCH;
}

static
VOID
Thrower(VOID)
{
    EXCEPTION_RECORD Record;

    RtlZeroMemory(&Record, sizeof(Record));
    Record.ExceptionCode = THROW_CODE;

    _SEH2_TRY
    {
        RtlRaiseException(&Record);
    }
    _SEH2_EXCEPT(ThrowerFilter(_SEH2_GetExceptionInformation()))
    {
    }
    _SEH2_END;
}

static
ULONG64
RunDynFunction(
    _In_ UNWIND_TEST_MODE Mode)
{
    ULONG64 Result = NOT_RETURNED;

    g_Mode = Mode;
    g_TargetCalls = 0;
    g_TargetFlags = 0;
    g_MissingTargetCalls = 0;
    g_CollideCalls = 0;
    g_CollideFlags = 0;
    g_ThrowerCollideFilters = 0;
    g_TargetIpMatches = FALSE;
    g_ContextMatches = FALSE;
    g_FrameMatches = FALSE;
    g_RaxMatches = FALSE;

    _SEH2_TRY
    {
        Result = g_DynFunction(Thrower);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        ok(FALSE, "Exception 0x%lx reached the outer handler\n", _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    return Result;
}

static
VOID
TestUnwindFromHandler(VOID)
{
    ULONG64 Result;

    Result = RunDynFunction(ModeUnwindFromHandler);

    ok(Result == RDX_MARKER, "Result = 0x%I64x\n", Result);
    ok(g_MissingTargetCalls == 0, "g_MissingTargetCalls = %lu\n", g_MissingTargetCalls);
    ok(g_TargetCalls == 1, "g_TargetCalls = %lu\n", g_TargetCalls);
    ok(g_TargetFlags == (EXCEPTION_UNWINDING | EXCEPTION_TARGET_UNWIND | EXCEPTION_COLLIDED_UNWIND),
       "g_TargetFlags = 0x%lx\n", g_TargetFlags);
    ok(g_TargetIpMatches, "TargetIp was not kept\n");
    ok(g_ContextMatches, "DispatcherContext->ContextRecord differs from ContextRecord\n");
    ok(g_FrameMatches, "EstablisherFrame differs\n");
    ok(g_RaxMatches, "Rax does not hold the return value\n");
}

static
VOID
TestRaiseFromHandler(VOID)
{
    ULONG64 Result;

    Result = RunDynFunction(ModeRaiseFromHandler);

    ok(Result == RDX_MARKER, "Result = 0x%I64x\n", Result);
    ok(g_CollideCalls == 1, "g_CollideCalls = %lu\n", g_CollideCalls);
    ok((g_CollideFlags & ~EXCEPTION_SOFTWARE_ORIGINATE) == EXCEPTION_NONCONTINUABLE,
       "g_CollideFlags = 0x%lx\n", g_CollideFlags);
    ok(g_ThrowerCollideFilters == 0, "g_ThrowerCollideFilters = %lu\n", g_ThrowerCollideFilters);
    ok(g_MissingTargetCalls == 0, "g_MissingTargetCalls = %lu\n", g_MissingTargetCalls);
    ok(g_TargetCalls == 1, "g_TargetCalls = %lu\n", g_TargetCalls);
    ok(g_TargetFlags == (EXCEPTION_UNWINDING | EXCEPTION_TARGET_UNWIND | EXCEPTION_COLLIDED_UNWIND),
       "g_TargetFlags = 0x%lx\n", g_TargetFlags);
    ok(g_TargetIpMatches, "TargetIp was not kept\n");
    ok(g_ContextMatches, "DispatcherContext->ContextRecord differs from ContextRecord\n");
}

static ULONG g_InnerSecondFlags;
static ULONG g_OuterSecondFlags;
static BOOLEAN g_InnerSawSecond;
static BOOLEAN g_OuterSawSecond;

static
LONG
NestedInnerFilter(
    _In_ PEXCEPTION_POINTERS Pointers)
{
    EXCEPTION_RECORD Record;
    PEXCEPTION_RECORD ExceptionRecord = Pointers->ExceptionRecord;

    if (ExceptionRecord->ExceptionCode == NESTED_FIRST_CODE)
    {
        RtlZeroMemory(&Record, sizeof(Record));
        Record.ExceptionCode = NESTED_SECOND_CODE;
        RtlRaiseException(&Record);
    }
    else if (ExceptionRecord->ExceptionCode == NESTED_SECOND_CODE)
    {
        g_InnerSawSecond = TRUE;
        g_InnerSecondFlags = ExceptionRecord->ExceptionFlags;
    }

    return EXCEPTION_CONTINUE_SEARCH;
}

static
VOID
NestedInner(VOID)
{
    EXCEPTION_RECORD Record;

    RtlZeroMemory(&Record, sizeof(Record));
    Record.ExceptionCode = NESTED_FIRST_CODE;

    _SEH2_TRY
    {
        RtlRaiseException(&Record);
    }
    _SEH2_EXCEPT(NestedInnerFilter(_SEH2_GetExceptionInformation()))
    {
    }
    _SEH2_END;
}

static
LONG
NestedOuterFilter(
    _In_ PEXCEPTION_POINTERS Pointers)
{
    PEXCEPTION_RECORD ExceptionRecord = Pointers->ExceptionRecord;

    if (ExceptionRecord->ExceptionCode != NESTED_SECOND_CODE)
        return EXCEPTION_CONTINUE_SEARCH;

    g_OuterSawSecond = TRUE;
    g_OuterSecondFlags = ExceptionRecord->ExceptionFlags;
    return EXCEPTION_EXECUTE_HANDLER;
}

static
VOID
TestNestedException(VOID)
{
    BOOLEAN Caught = FALSE;

    _SEH2_TRY
    {
        NestedInner();
    }
    _SEH2_EXCEPT(NestedOuterFilter(_SEH2_GetExceptionInformation()))
    {
        Caught = TRUE;
    }
    _SEH2_END;

    ok(Caught, "Second exception was not caught\n");
    ok(g_InnerSawSecond, "Inner filter did not see the second exception\n");
    ok(g_InnerSecondFlags & EXCEPTION_NESTED_CALL, "g_InnerSecondFlags = 0x%lx\n", g_InnerSecondFlags);
    ok(g_OuterSawSecond, "Outer filter did not see the second exception\n");
    ok(!(g_OuterSecondFlags & EXCEPTION_NESTED_CALL), "g_OuterSecondFlags = 0x%lx\n", g_OuterSecondFlags);
}

START_TEST(RtlUnwindEx)
{
    PRUNTIME_FUNCTION FunctionTable;
    PUCHAR Base;

    Base = VirtualAlloc(NULL, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    if (Base == NULL)
    {
        skip("VirtualAlloc failed\n");
        return;
    }

    /* The handler RVA has to stay inside the block, so jump to DynHandler */
    RtlCopyMemory(Base, DynCode, sizeof(DynCode));
    Base[TRAMPOLINE_OFFSET] = 0x48;
    Base[TRAMPOLINE_OFFSET + 1] = 0xB8;
    *(PULONG64)(Base + TRAMPOLINE_OFFSET + 2) = (ULONG64)DynHandler;
    Base[TRAMPOLINE_OFFSET + 10] = 0xFF;
    Base[TRAMPOLINE_OFFSET + 11] = 0xE0;
    RtlCopyMemory(Base + UNWIND_INFO_OFFSET, DynUnwindInfo, sizeof(DynUnwindInfo));

    FunctionTable = (PRUNTIME_FUNCTION)(Base + FUNCTION_OFFSET);
    FunctionTable->BeginAddress = 0;
    FunctionTable->EndAddress = sizeof(DynCode);
    FunctionTable->UnwindData = UNWIND_INFO_OFFSET;

    if (!RtlAddFunctionTable(FunctionTable, 1, (ULONG64)Base))
    {
        skip("RtlAddFunctionTable failed\n");
        VirtualFree(Base, 0, MEM_RELEASE);
        return;
    }

    g_DynFunction = (PDYN_FUNCTION)Base;
    g_LandingIp = (ULONG64)Base + LANDING_OFFSET;

    TestUnwindFromHandler();
    TestRaiseFromHandler();
    TestNestedException();

    RtlDeleteFunctionTable(FunctionTable);
    VirtualFree(Base, 0, MEM_RELEASE);
}
