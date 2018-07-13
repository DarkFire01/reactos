/*
 * PROJECT:     ReactOS Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Scheduler stress tool, reports a heartbeat and stalled threads to the kernel debugger
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

ULONG
__cdecl
DbgPrint(
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...);

#define SS_MAX_SLOTS        320
#define SS_STALL_SECONDS    120
#define SS_BEAT_SECONDS     5

typedef enum _SS_KIND
{
    SsPingPong,
    SsSemaphore,
    SsMutex,
    SsMultiWait,
    SsApcWait,
    SsApcQueue,
    SsYield,
    SsSpin,
    SsTimer,
    SsLock,
    SsChurn,
    SsGui,
    SsSetter,
    SsProducer,
    SsChaos,
    SsProcess,
    SsQuery,
    SsToggle,
    SsFlash,
    SsKindCount
} SS_KIND;

static const char *SsKindName[SsKindCount] =
{
    "pingpong", "semaphore", "mutex", "multiwait", "apcwait", "apcqueue", "yield", "spin",
    "timer", "lock", "churn", "gui", "setter", "producer", "chaos", "process",
    "query", "toggle", "flash"
};

typedef struct _SS_SLOT
{
    HANDLE Thread;
    DWORD Tid;
    SS_KIND Kind;
    ULONG Index;
    volatile LONG Progress;
    LONG Queued;
    LONG LastProgress;
    ULONG QuietBeats;
    BOOL Reported;
    BOOL Chaos;
} SS_SLOT, *PSS_SLOT;

typedef struct _SS_PAIR
{
    HANDLE Ping;
    HANDLE Pong;
} SS_PAIR, *PSS_PAIR;

static SS_SLOT SsSlots[SS_MAX_SLOTS];
static volatile LONG SsSlotCount;
static ULONG SsCpuCount;
static DWORD_PTR SsProcessMask;
static BOOL SsRealTime;
static BOOL SsChild;
static const char *SsRole = "main";

static HANDLE SsSemaphoreHandle;
static HANDLE SsMutexHandle;
static HANDLE SsMultiEvents[6];
static HANDLE SsNeverEvent;
static CRITICAL_SECTION SsCritSec;
static SRWLOCK SsSrwLock = SRWLOCK_INIT;
static volatile LONG SsShared;
static volatile LONG SsChurnThreads;
static volatile LONG SsProcesses;
static volatile LONG SsQueryBad;
static volatile LONG SsQueryFaults;
static PUCHAR SsFaultBuffer;

#define SS_QUERY_BUFFER     (1024 * 1024)
#define SS_FAULT_PAGES      64
#define SS_INFO_MISMATCH    ((LONG)0xC0000004)
#define SS_ACCESS_VIOLATION ((LONG)0xC0000005)

LONG
NTAPI
NtQuerySystemInformation(
    _In_ ULONG SystemInformationClass,
    _Out_writes_bytes_opt_(Length) PVOID SystemInformation,
    _In_ ULONG Length,
    _Out_opt_ PULONG ReturnLength);

typedef struct _SS_QUERY_THREAD
{
    LARGE_INTEGER Times[3];
    ULONG WaitTime;
    PVOID StartAddress;
    HANDLE UniqueProcess;
    HANDLE UniqueThread;
    LONG Priority;
    LONG BasePriority;
    ULONG ContextSwitches;
    ULONG ThreadState;
    ULONG WaitReason;
} SS_QUERY_THREAD, *PSS_QUERY_THREAD;

typedef struct _SS_QUERY_PROCESS
{
    ULONG NextEntryOffset;
    ULONG NumberOfThreads;
    UCHAR Reserved1[0x30];
    USHORT NameLength;
    USHORT NameMaximumLength;
    PWSTR NameBuffer;
    LONG BasePriority;
    HANDLE UniqueProcessId;
    UCHAR Reserved2[0xA8];
} SS_QUERY_PROCESS, *PSS_QUERY_PROCESS;

typedef char SsQueryThreadSize[(sizeof(SS_QUERY_THREAD) == 0x50) ? 1 : -1];
typedef char SsQueryProcessSize[(sizeof(SS_QUERY_PROCESS) == 0x100) ? 1 : -1];

#pragma function(memset)
void *
__cdecl
memset(
    _Out_writes_bytes_all_(Count) void *Dest,
    _In_ int Value,
    _In_ size_t Count)
{
    unsigned char *Ptr = Dest;

    while (Count--)
        *Ptr++ = (unsigned char)Value;
    return Dest;
}

static
ULONG
SsRandom(
    _Inout_ PULONG State)
{
    ULONG Value = *State;

    Value ^= Value << 13;
    Value ^= Value >> 17;
    Value ^= Value << 5;
    *State = Value;
    return Value;
}

static
VOID
SsPrint(
    _In_z_ _Printf_format_string_ const char *Format,
    ...)
{
    char Buffer[512];
    char Line[600];
    va_list Args;

    va_start(Args, Format);
    wvsprintfA(Buffer, Format, Args);
    va_end(Args);
    wsprintfA(Line, "SCHEDSTRESS %s %lu: %s\n", SsRole, GetCurrentProcessId(), Buffer);

    /* Straight to the debugger, the heap may be blocked behind the address space lock */
    DbgPrint("%s", Line);
}

static
VOID
SsSpinMicroseconds(
    _In_ ULONG Microseconds)
{
    LARGE_INTEGER Frequency, Start, Now;
    LONGLONG Ticks;

    QueryPerformanceFrequency(&Frequency);
    QueryPerformanceCounter(&Start);
    Ticks = (Frequency.QuadPart * Microseconds) / 1000000;
    do
    {
        YieldProcessor();
        QueryPerformanceCounter(&Now);
    } while ((Now.QuadPart - Start.QuadPart) < Ticks);
}

static
VOID
SsBump(
    _Inout_ PSS_SLOT Slot)
{
    InterlockedIncrement(&Slot->Progress);
}

/* Real time threads block now and then so they cannot starve the rest of the system */
static
VOID
SsPace(
    _Inout_ PULONG Seed)
{
    if (SsRealTime && !(SsRandom(Seed) % 8))
        Sleep(1);
}

static
DWORD
WINAPI
SsPingPongThread(
    _In_ LPVOID Context)
{
    PSS_SLOT Slot = Context;
    PSS_PAIR Pair = (PSS_PAIR)Slot->Thread;
    ULONG Seed = GetCurrentThreadId() * 2654435761u;
    HANDLE Mine, Other;

    /* The pair pointer is parked in Thread until the real handle is stored */
    Slot->Thread = NULL;
    Mine = (Slot->Index & 1) ? Pair->Pong : Pair->Ping;
    Other = (Slot->Index & 1) ? Pair->Ping : Pair->Pong;

    for (;;)
    {
        if (!(Slot->Index & 1))
            SetEvent(Other);
        WaitForSingleObject(Mine, INFINITE);
        if (Slot->Index & 1)
            SetEvent(Other);
        SsBump(Slot);
        SsPace(&Seed);
    }
}

static
DWORD
WINAPI
SsSemaphoreThread(
    _In_ LPVOID Context)
{
    PSS_SLOT Slot = Context;

    for (;;)
    {
        WaitForSingleObject(SsSemaphoreHandle, INFINITE);
        SsBump(Slot);
    }
}

static
DWORD
WINAPI
SsProducerThread(
    _In_ LPVOID Context)
{
    PSS_SLOT Slot = Context;
    ULONG Seed = GetCurrentThreadId() * 2654435761u;

    for (;;)
    {
        ReleaseSemaphore(SsSemaphoreHandle, 1 + (SsRandom(&Seed) % 4), NULL);
        SetEvent(SsMultiEvents[SsRandom(&Seed) % RTL_NUMBER_OF(SsMultiEvents)]);
        if (SsRandom(&Seed) % 4)
            Sleep(0);
        else
            SwitchToThread();
        SsBump(Slot);
    }
}

static
DWORD
WINAPI
SsMutexThread(
    _In_ LPVOID Context)
{
    PSS_SLOT Slot = Context;
    ULONG Seed = GetCurrentThreadId() * 2654435761u;

    for (;;)
    {
        WaitForSingleObject(SsMutexHandle, INFINITE);
        SsShared++;
        if (!(SsRandom(&Seed) % 8))
            SsSpinMicroseconds(20);
        ReleaseMutex(SsMutexHandle);
        SsBump(Slot);
        SsPace(&Seed);
    }
}

static
DWORD
WINAPI
SsMultiWaitThread(
    _In_ LPVOID Context)
{
    PSS_SLOT Slot = Context;
    ULONG Seed = GetCurrentThreadId() * 2654435761u;
    ULONG Count;
    BOOL WaitAll;

    for (;;)
    {
        Count = 2 + (SsRandom(&Seed) % (RTL_NUMBER_OF(SsMultiEvents) - 1));
        WaitAll = !(SsRandom(&Seed) % 3);
        WaitForMultipleObjects(Count, SsMultiEvents, WaitAll, WaitAll ? 20 : 1 + (SsRandom(&Seed) % 50));
        SsBump(Slot);
    }
}

static
VOID
CALLBACK
SsApcRoutine(
    _In_ ULONG_PTR Parameter)
{
    SsBump((PSS_SLOT)Parameter);
}

static
DWORD
WINAPI
SsApcWaitThread(
    _In_ LPVOID Context)
{
    PSS_SLOT Slot = Context;

    for (;;)
    {
        if (Slot->Index & 1)
            SleepEx(INFINITE, TRUE);
        else
            WaitForSingleObjectEx(SsNeverEvent, INFINITE, TRUE);
    }
}

static
DWORD
WINAPI
SsApcQueueThread(
    _In_ LPVOID Context)
{
    PSS_SLOT Slot = Context;
    ULONG Seed = GetCurrentThreadId() * 2654435761u;
    LONG Index, Count;

    for (;;)
    {
        Count = SsSlotCount;
        for (Index = 0; Index < Count; Index++)
        {
            /* Keep at most a few APCs queued to a thread that is not getting to run */
            if ((SsSlots[Index].Kind != SsApcWait) || !SsSlots[Index].Thread)
                continue;
            if ((SsSlots[Index].Queued - SsSlots[Index].Progress) > 4)
                continue;
            if (QueueUserAPC(SsApcRoutine, SsSlots[Index].Thread, (ULONG_PTR)&SsSlots[Index]))
                SsSlots[Index].Queued++;
        }
        Sleep(SsRandom(&Seed) % 3);
        SsBump(Slot);
    }
}

static
DWORD
WINAPI
SsYieldThread(
    _In_ LPVOID Context)
{
    PSS_SLOT Slot = Context;
    ULONG Seed = GetCurrentThreadId() * 2654435761u;

    for (;;)
    {
        switch (SsRandom(&Seed) % 5)
        {
            case 0: Sleep(0); break;
            case 1: SwitchToThread(); break;
            case 2: Sleep(1); break;
            case 3: SleepEx(0, TRUE); break;
            default: SsSpinMicroseconds(50); break;
        }
        SsBump(Slot);
        SsPace(&Seed);
    }
}

static
DWORD
WINAPI
SsSpinThread(
    _In_ LPVOID Context)
{
    PSS_SLOT Slot = Context;
    ULONG Seed = GetCurrentThreadId() * 2654435761u;

    for (;;)
    {
        SsSpinMicroseconds(500 + (SsRandom(&Seed) % 6000));
        Sleep(SsRandom(&Seed) % 3);
        SsBump(Slot);
    }
}

static
VOID
CALLBACK
SsTimerApc(
    _In_opt_ LPVOID Context,
    _In_ DWORD Low,
    _In_ DWORD High)
{
    UNREFERENCED_PARAMETER(Low);
    UNREFERENCED_PARAMETER(High);
    SsBump((PSS_SLOT)Context);
}

static
DWORD
WINAPI
SsTimerThread(
    _In_ LPVOID Context)
{
    PSS_SLOT Slot = Context;
    ULONG Seed = GetCurrentThreadId() * 2654435761u;
    LARGE_INTEGER Due;
    HANDLE Timer;

    Timer = CreateWaitableTimerW(NULL, FALSE, NULL);
    for (;;)
    {
        Due.QuadPart = -(LONGLONG)(5000 + (SsRandom(&Seed) % 30000));
        if (Slot->Index & 1)
        {
            SetWaitableTimer(Timer, &Due, 0, SsTimerApc, Slot, FALSE);
            SleepEx(INFINITE, TRUE);
        }
        else
        {
            SetWaitableTimer(Timer, &Due, 1 + (SsRandom(&Seed) % 4), NULL, NULL, FALSE);
            WaitForSingleObject(Timer, INFINITE);
            WaitForSingleObject(Timer, INFINITE);
            CancelWaitableTimer(Timer);
            SsBump(Slot);
        }
    }
}

static
DWORD
WINAPI
SsLockThread(
    _In_ LPVOID Context)
{
    PSS_SLOT Slot = Context;
    ULONG Seed = GetCurrentThreadId() * 2654435761u;

    for (;;)
    {
        switch (SsRandom(&Seed) % 3)
        {
            case 0:
                EnterCriticalSection(&SsCritSec);
                SsShared++;
                SsSpinMicroseconds(5);
                LeaveCriticalSection(&SsCritSec);
                break;
            case 1:
                AcquireSRWLockExclusive(&SsSrwLock);
                SsShared++;
                SsSpinMicroseconds(5);
                ReleaseSRWLockExclusive(&SsSrwLock);
                break;
            default:
                AcquireSRWLockShared(&SsSrwLock);
                SsSpinMicroseconds(5);
                ReleaseSRWLockShared(&SsSrwLock);
                break;
        }
        SsBump(Slot);
    }
}

static
VOID
SsGuiWork(
    _In_ ULONG Seed)
{
    MSG Message;
    HWND Window;
    HDC Dc;

    Window = CreateWindowExW(0, L"STATIC", L"ss", WS_POPUP, 0, 0, 16, 16, HWND_MESSAGE, NULL, NULL, NULL);
    if (Window)
    {
        PostMessageW(Window, WM_USER, 0, 0);
        while (PeekMessageW(&Message, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Message);
        DestroyWindow(Window);
    }

    if (Seed & 1)
    {
        Dc = GetDC(NULL);
        if (Dc)
        {
            PatBlt(Dc, (int)(Seed % 64), 0, 4, 4, DSTINVERT);
            PatBlt(Dc, (int)(Seed % 64), 0, 4, 4, DSTINVERT);
            ReleaseDC(NULL, Dc);
        }
    }
    else
    {
        GetSystemMetrics(SM_CXSCREEN);
    }
}

static
DWORD
WINAPI
SsShortThread(
    _In_ LPVOID Context)
{
    ULONG Seed = (ULONG)(ULONG_PTR)Context | 1;

    switch (Seed % 4)
    {
        case 0:
            SsGuiWork(Seed);
            break;
        case 1:
            Sleep(Seed % 3);
            break;
        case 2:
            SwitchToThread();
            WaitForSingleObject(SsMutexHandle, 5);
            break;
        default:
            SsSpinMicroseconds(Seed % 300);
            break;
    }
    InterlockedIncrement(&SsChurnThreads);
    return 0;
}

static
DWORD
WINAPI
SsChurnThread(
    _In_ LPVOID Context)
{
    PSS_SLOT Slot = Context;
    ULONG Seed = GetCurrentThreadId() * 2654435761u;
    HANDLE Threads[8];
    ULONG Index, Count;
    DWORD Flags;

    for (;;)
    {
        Count = 0;
        for (Index = 0; Index < RTL_NUMBER_OF(Threads); Index++)
        {
            Flags = (SsRandom(&Seed) % 3) ? 0 : CREATE_SUSPENDED;
            Threads[Count] = CreateThread(NULL, 0, SsShortThread, (LPVOID)(ULONG_PTR)SsRandom(&Seed), Flags, NULL);
            if (!Threads[Count])
                continue;

            if (Flags & CREATE_SUSPENDED)
            {
                SetThreadPriority(Threads[Count], (int)(SsRandom(&Seed) % 5) - 2);
                ResumeThread(Threads[Count]);
            }
            Count++;
        }

        if (Count)
        {
            WaitForMultipleObjects(Count, Threads, TRUE, INFINITE);
            for (Index = 0; Index < Count; Index++)
                CloseHandle(Threads[Index]);
        }
        SsBump(Slot);
    }
}

static
LRESULT
CALLBACK
SsWindowProc(
    _In_ HWND Window,
    _In_ UINT Message,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam)
{
    PAINTSTRUCT Paint;
    HDC Dc;
    PSS_SLOT Slot;
    RECT Rect;

    switch (Message)
    {
        case WM_TIMER:
            Slot = (PSS_SLOT)GetWindowLongPtrW(Window, GWLP_USERDATA);
            if (Slot)
                SsBump(Slot);
            InvalidateRect(Window, NULL, FALSE);
            return 0;

        case WM_PAINT:
            Dc = BeginPaint(Window, &Paint);
            GetClientRect(Window, &Rect);
            Slot = (PSS_SLOT)GetWindowLongPtrW(Window, GWLP_USERDATA);
            FillRect(Dc, &Rect, (HBRUSH)(ULONG_PTR)(1 + ((Slot ? Slot->Progress : 0) % 20)));
            EndPaint(Window, &Paint);
            return 0;
    }

    return DefWindowProcW(Window, Message, WParam, LParam);
}

static
DWORD
WINAPI
SsGuiThread(
    _In_ LPVOID Context)
{
    PSS_SLOT Slot = Context;
    WNDCLASSW Class;
    HWND Window;
    MSG Message;

    memset(&Class, 0, sizeof(Class));
    Class.lpfnWndProc = SsWindowProc;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = L"SchedStressWindow";
    Class.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    RegisterClassW(&Class);

    Window = CreateWindowExW(WS_EX_TOOLWINDOW, L"SchedStressWindow", L"schedstress", WS_POPUP | WS_VISIBLE,
                             16 + (int)(Slot->Index * 40), 16, 32, 32, NULL, NULL, Class.hInstance, NULL);
    if (!Window)
    {
        SsPrint("gui window failed %lu", GetLastError());
        for (;;)
        {
            SsGuiWork(Slot->Progress);
            Sleep(10);
            SsBump(Slot);
        }
    }

    SetWindowLongPtrW(Window, GWLP_USERDATA, (LONG_PTR)Slot);
    SetTimer(Window, 1, 10, NULL);
    while (GetMessageW(&Message, NULL, 0, 0) > 0)
    {
        TranslateMessage(&Message);
        DispatchMessageW(&Message);
    }
    return 0;
}

static
int
SsPickPriority(
    _Inout_ PULONG Seed)
{
    static const int Levels[] =
    {
        THREAD_PRIORITY_IDLE, THREAD_PRIORITY_LOWEST, THREAD_PRIORITY_BELOW_NORMAL, THREAD_PRIORITY_NORMAL,
        THREAD_PRIORITY_ABOVE_NORMAL, THREAD_PRIORITY_HIGHEST, THREAD_PRIORITY_TIME_CRITICAL,
        -7, -6, -5, -4, -3, 3, 4, 5, 6
    };
    ULONG Count = SsRealTime ? RTL_NUMBER_OF(Levels) : 7;

    return Levels[SsRandom(Seed) % Count];
}

static
DWORD_PTR
SsPickAffinity(
    _Inout_ PULONG Seed)
{
    DWORD_PTR Mask;

    do
    {
        Mask = (DWORD_PTR)SsRandom(Seed) & SsProcessMask;
        if (SsRandom(Seed) & 1)
            Mask &= (DWORD_PTR)SsRandom(Seed);
    } while (!Mask);

    return Mask;
}

static
DWORD
WINAPI
SsChaosThread(
    _In_ LPVOID Context)
{
    static const DWORD Classes[] =
    {
        NORMAL_PRIORITY_CLASS, ABOVE_NORMAL_PRIORITY_CLASS, BELOW_NORMAL_PRIORITY_CLASS, HIGH_PRIORITY_CLASS
    };
    PSS_SLOT Slot = Context;
    PSS_SLOT Target;
    ULONG Seed = GetCurrentThreadId() * 2654435761u;
    ULONG Action;
    LONG Count;

    for (;;)
    {
        Count = SsSlotCount;
        Target = &SsSlots[SsRandom(&Seed) % Count];
        if (Target->Chaos && Target->Thread)
        {
            Action = SsRandom(&Seed) % 100;
            if (Action < 35)
            {
                SetThreadPriority(Target->Thread, SsPickPriority(&Seed));
            }
            else if (Action < 60)
            {
                SetThreadAffinityMask(Target->Thread, (SsRandom(&Seed) % 4) ? SsPickAffinity(&Seed) : SsProcessMask);
            }
            else if (Action < 75)
            {
                SetThreadIdealProcessor(Target->Thread, SsRandom(&Seed) % SsCpuCount);
            }
            else if (Action < 85)
            {
                SetThreadPriorityBoost(Target->Thread, SsRandom(&Seed) & 1);
            }
            else if (Action < 95)
            {
                if (SuspendThread(Target->Thread) != (DWORD)-1)
                    ResumeThread(Target->Thread);
            }
            else
            {
                /* A process affinity change would also pin the heartbeat and chaos threads, so only the class changes */
                if (SsRealTime)
                    SetPriorityClass(GetCurrentProcess(), (SsRandom(&Seed) & 1) ? REALTIME_PRIORITY_CLASS : HIGH_PRIORITY_CLASS);
                else
                    SetPriorityClass(GetCurrentProcess(), Classes[SsRandom(&Seed) % RTL_NUMBER_OF(Classes)]);
            }
        }

        if (SsRandom(&Seed) % 8)
            SsSpinMicroseconds(100);
        else
            Sleep(SsRandom(&Seed) % 2);
        SsBump(Slot);
    }
}

static
DWORD
WINAPI
SsProcessThread(
    _In_ LPVOID Context)
{
    PSS_SLOT Slot = Context;
    WCHAR Path[MAX_PATH];
    WCHAR CommandLine[MAX_PATH + 16];
    STARTUPINFOW Startup;
    PROCESS_INFORMATION Info;

    GetModuleFileNameW(NULL, Path, RTL_NUMBER_OF(Path));
    for (;;)
    {
        wsprintfW(CommandLine, L"\"%s\" child", Path);
        memset(&Startup, 0, sizeof(Startup));
        Startup.cb = sizeof(Startup);
        if (CreateProcessW(Path, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Info))
        {
            if (WaitForSingleObject(Info.hProcess, 60000) != WAIT_OBJECT_0)
                SsPrint("STALL child process %lu did not exit", Info.dwProcessId);
            CloseHandle(Info.hThread);
            CloseHandle(Info.hProcess);
            InterlockedIncrement(&SsProcesses);
        }
        Sleep(500);
        SsBump(Slot);
    }
}

static
VOID
SsQueryReport(
    _In_z_ const char *Reason,
    _In_ ULONG Class,
    _In_ ULONG_PTR Value)
{
    /* Keep the log readable when the same defect repeats */
    if (InterlockedIncrement(&SsQueryBad) <= 32)
        SsPrint("QUERYBAD class %lu %s 0x%Ix", Class, Reason, Value);
}

static
BOOL
SsIsStressImage(
    _In_ PSS_QUERY_PROCESS Entry)
{
    static const WCHAR Name[] = L"schedstress.exe";
    ULONG Index;

    if (Entry->NameLength != sizeof(Name) - sizeof(WCHAR))
        return FALSE;
    for (Index = 0; Index < RTL_NUMBER_OF(Name) - 1; Index++)
    {
        if ((Entry->NameBuffer[Index] | 0x20) != (Name[Index] | 0x20))
            return FALSE;
    }
    return TRUE;
}

static
VOID
SsPokeProcess(
    _In_ DWORD ProcessId,
    _In_ BOOL Stress,
    _Inout_ PULONG Seed)
{
    static const DWORD Classes[] =
    {
        NORMAL_PRIORITY_CLASS, ABOVE_NORMAL_PRIORITY_CLASS, BELOW_NORMAL_PRIORITY_CLASS,
        HIGH_PRIORITY_CLASS, IDLE_PRIORITY_CLASS
    };
    FILETIME Times[4];
    HANDLE Process;

    Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | (Stress ? PROCESS_SET_INFORMATION : 0), FALSE, ProcessId);
    if (!Process)
        return;

    GetProcessTimes(Process, &Times[0], &Times[1], &Times[2], &Times[3]);
    GetPriorityClass(Process);
    if (Stress && !(SsRandom(Seed) % 4))
        SetPriorityClass(Process, Classes[SsRandom(Seed) % RTL_NUMBER_OF(Classes)]);
    CloseHandle(Process);
}

/* Walks a process snapshot and checks that every entry and thread array stays inside the returned data */
static
ULONG
SsCheckSnapshot(
    _In_reads_bytes_(Length) PUCHAR Buffer,
    _In_ ULONG Length,
    _In_ ULONG Class,
    _Inout_ PULONG Seed)
{
    ULONG ThreadSize = (Class == 57) ? 0x88 : sizeof(SS_QUERY_THREAD);
    ULONG Offset = 0, Entries = 0, Index, Needed;
    PSS_QUERY_PROCESS Entry;
    PSS_QUERY_THREAD Thread;
    BOOL FoundSelf = FALSE;
    DWORD Self = GetCurrentProcessId();
    PUCHAR Name;

    for (;;)
    {
        if ((Offset + sizeof(*Entry)) > Length)
        {
            SsQueryReport("entry past end", Class, Offset);
            return Entries;
        }

        Entry = (PSS_QUERY_PROCESS)(Buffer + Offset);
        Needed = sizeof(*Entry) + Entry->NumberOfThreads * ThreadSize;
        if ((Offset + Needed) > Length)
        {
            SsQueryReport("threads past end", Class, Entry->NumberOfThreads);
            return Entries;
        }
        if (Entry->NextEntryOffset && (Entry->NextEntryOffset < Needed))
        {
            SsQueryReport("entry overlaps next", Class, Entry->NextEntryOffset);
            return Entries;
        }

        Name = (PUCHAR)Entry->NameBuffer;
        if (Name && ((Name < (PUCHAR)Entry + Needed) || ((Name + Entry->NameMaximumLength) > (Buffer + Length)) ||
                     (Entry->NameLength > Entry->NameMaximumLength)))
        {
            SsQueryReport("bad image name", Class, (ULONG_PTR)Name);
        }

        if (Entry->UniqueProcessId)
        {
            for (Index = 0; Index < Entry->NumberOfThreads; Index++)
            {
                Thread = (PSS_QUERY_THREAD)((PUCHAR)(Entry + 1) + Index * ThreadSize);
                if (Thread->UniqueProcess != Entry->UniqueProcessId)
                {
                    SsQueryReport("thread from another process", Class, (ULONG_PTR)Thread->UniqueThread);
                    break;
                }
                if ((Thread->Priority < 0) || (Thread->Priority > 31) || (Thread->ThreadState > 9))
                {
                    SsQueryReport("thread fields", Class, ((ULONG_PTR)Thread->Priority << 8) | Thread->ThreadState);
                    break;
                }
            }
        }

        if ((DWORD)(ULONG_PTR)Entry->UniqueProcessId == Self)
        {
            FoundSelf = TRUE;
            if (Entry->NumberOfThreads < 8)
                SsQueryReport("too few own threads", Class, Entry->NumberOfThreads);
        }
        else if (Entry->UniqueProcessId && Name && !(SsRandom(Seed) % 4))
        {
            SsPokeProcess((DWORD)(ULONG_PTR)Entry->UniqueProcessId, SsIsStressImage(Entry), Seed);
        }

        Entries++;
        if (!Entry->NextEntryOffset)
            break;
        Offset += Entry->NextEntryOffset;
    }

    if (!FoundSelf)
        SsQueryReport("own process missing", Class, Entries);
    return Entries;
}

static
DWORD
WINAPI
SsQueryThread(
    _In_ LPVOID Context)
{
    PSS_SLOT Slot = Context;
    ULONG Seed = GetCurrentThreadId() * 2654435761u;
    ULONG Class, Size, Returned, Mode;
    PUCHAR Buffer;
    LONG Status;

    Buffer = VirtualAlloc(NULL, SS_QUERY_BUFFER, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!Buffer)
    {
        SsPrint("query buffer failed %lu", GetLastError());
        return 0;
    }

    for (;;)
    {
        Mode = SsRandom(&Seed) % 16;
        Class = (SsRandom(&Seed) & 1) ? 57 : 5;
        Returned = 0;

        if (Mode < 9)
        {
            Status = NtQuerySystemInformation(Class, Buffer, SS_QUERY_BUFFER, &Returned);
            if (Status < 0)
                SsQueryReport("full query failed", Class, (ULONG)Status);
            else if (Returned > SS_QUERY_BUFFER)
                SsQueryReport("returned past buffer", Class, Returned);
            else
                SsCheckSnapshot(Buffer, Returned, Class, &Seed);
        }
        else if (Mode < 13)
        {
            /* Too small on purpose, the required size must come back larger */
            Size = SsRandom(&Seed) % 0x4000;
            Status = NtQuerySystemInformation(Class, Buffer, Size, &Returned);
            if (Status != SS_INFO_MISMATCH)
                SsQueryReport("short query status", Class, (ULONG)Status);
            else if (Returned <= Size)
                SsQueryReport("short query size", Class, Returned);
        }
        else if (SsFaultBuffer)
        {
            /* The toggle thread flips pages of this buffer, so the copy can fault with the process locked */
            Status = NtQuerySystemInformation(Class, SsFaultBuffer, SS_FAULT_PAGES * 4096, &Returned);
            if ((Status < 0) && (Status != SS_ACCESS_VIOLATION) && (Status != SS_INFO_MISMATCH))
                SsQueryReport("fault query status", Class, (ULONG)Status);
            if (Status == SS_ACCESS_VIOLATION)
                InterlockedIncrement(&SsQueryFaults);
        }

        if (!(SsRandom(&Seed) % 4))
            Sleep(SsRandom(&Seed) % 2);
        SsBump(Slot);
    }
}

static
DWORD
WINAPI
SsToggleThread(
    _In_ LPVOID Context)
{
    PSS_SLOT Slot = Context;
    ULONG Seed = GetCurrentThreadId() * 2654435761u;
    DWORD Old;
    ULONG Page;

    for (;;)
    {
        Page = 1 + SsRandom(&Seed) % (SS_FAULT_PAGES - 1);
        VirtualProtect(SsFaultBuffer + Page * 4096, 4096, PAGE_NOACCESS, &Old);
        SsSpinMicroseconds(SsRandom(&Seed) % 200);
        VirtualProtect(SsFaultBuffer + Page * 4096, 4096, PAGE_READWRITE, &Old);
        if (SsRandom(&Seed) % 4)
            SsSpinMicroseconds(SsRandom(&Seed) % 200);
        else
            Sleep(0);
        SsBump(Slot);
    }
}

/* Processes that start threads and exit at once, so snapshots race with process teardown */
static
DWORD
WINAPI
SsFlashThread(
    _In_ LPVOID Context)
{
    PSS_SLOT Slot = Context;
    ULONG Seed = GetCurrentThreadId() * 2654435761u;
    WCHAR Path[MAX_PATH];
    WCHAR CommandLine[MAX_PATH + 16];
    STARTUPINFOW Startup;
    PROCESS_INFORMATION Info;

    GetModuleFileNameW(NULL, Path, RTL_NUMBER_OF(Path));
    for (;;)
    {
        wsprintfW(CommandLine, L"\"%s\" flash", Path);
        memset(&Startup, 0, sizeof(Startup));
        Startup.cb = sizeof(Startup);
        if (CreateProcessW(Path, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Info))
        {
            if (!(SsRandom(&Seed) % 4))
                TerminateProcess(Info.hProcess, 1);
            if (WaitForSingleObject(Info.hProcess, 60000) != WAIT_OBJECT_0)
                SsPrint("STALL flash process %lu did not exit", Info.dwProcessId);
            CloseHandle(Info.hThread);
            CloseHandle(Info.hProcess);
            InterlockedIncrement(&SsProcesses);
        }
        Sleep(SsRandom(&Seed) % 50);
        SsBump(Slot);
    }
}

static
PSS_SLOT
SsStart(
    _In_ SS_KIND Kind,
    _In_ LPTHREAD_START_ROUTINE Routine,
    _In_ ULONG Index,
    _In_ BOOL Chaos,
    _In_opt_ PVOID Extra)
{
    PSS_SLOT Slot;
    HANDLE Thread;
    LONG Number;

    Number = SsSlotCount;
    if (Number >= SS_MAX_SLOTS)
        return NULL;

    Slot = &SsSlots[Number];
    Slot->Kind = Kind;
    Slot->Index = Index;
    Slot->Chaos = Chaos;
    Slot->Thread = Extra;

    Thread = CreateThread(NULL, 0, Routine, Slot, CREATE_SUSPENDED, &Slot->Tid);
    if (!Thread)
    {
        SsPrint("CreateThread failed %lu", GetLastError());
        return NULL;
    }

    InterlockedIncrement(&SsSlotCount);
    ResumeThread(Thread);
    while (Extra && *(PVOID volatile *)&Slot->Thread)
        Sleep(0);
    Slot->Thread = Thread;
    return Slot;
}

static
VOID
SsStartPairs(
    _In_ ULONG Count,
    _In_ BOOL Chaos)
{
    PSS_PAIR Pair;
    ULONG Index;

    for (Index = 0; Index < Count; Index++)
    {
        Pair = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Pair));
        Pair->Ping = CreateEventW(NULL, FALSE, FALSE, NULL);
        Pair->Pong = CreateEventW(NULL, FALSE, FALSE, NULL);
        SsStart(SsPingPong, SsPingPongThread, Index * 2, Chaos, Pair);
        SsStart(SsPingPong, SsPingPongThread, Index * 2 + 1, Chaos, Pair);
    }
}

static
VOID
SsCheckSlots(
    _In_ ULONG Seconds)
{
    LONG Index, Count = SsSlotCount;
    LONG Progress;
    PSS_SLOT Slot;

    for (Index = 0; Index < Count; Index++)
    {
        Slot = &SsSlots[Index];
        Progress = Slot->Progress;
        if (Progress != Slot->LastProgress)
        {
            Slot->LastProgress = Progress;
            Slot->QuietBeats = 0;
            Slot->Reported = FALSE;
            continue;
        }

        Slot->QuietBeats++;
        if (!Slot->Reported && (Slot->QuietBeats * SS_BEAT_SECONDS >= SS_STALL_SECONDS))
        {
            Slot->Reported = TRUE;
            SsPrint("STALL slot %ld %s.%lu tid %lu progress %ld quiet %lus at %lus",
                    Index, SsKindName[Slot->Kind], Slot->Index, Slot->Tid, Progress,
                    Slot->QuietBeats * SS_BEAT_SECONDS, Seconds);
        }
    }
}

static
VOID
SsHeartbeat(
    _In_ ULONG RunSeconds)
{
    ULONG Totals[SsKindCount];
    LARGE_INTEGER Frequency, Start, Now;
    LONGLONG NextBeat;
    ULONG Seconds;
    LONG Index;

    /* The counter keeps real time when a loaded VM lets the guest clock fall behind */
    QueryPerformanceFrequency(&Frequency);
    QueryPerformanceCounter(&Start);
    NextBeat = Frequency.QuadPart * SS_BEAT_SECONDS;

    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    for (;;)
    {
        do
        {
            Sleep(50);
            QueryPerformanceCounter(&Now);
        } while ((Now.QuadPart - Start.QuadPart) < NextBeat);
        NextBeat += Frequency.QuadPart * SS_BEAT_SECONDS;
        Seconds = (ULONG)((Now.QuadPart - Start.QuadPart) / Frequency.QuadPart);
        if (RunSeconds && (Seconds >= RunSeconds))
            ExitProcess(0);

        memset(Totals, 0, sizeof(Totals));
        for (Index = 0; Index < SsSlotCount; Index++)
            Totals[SsSlots[Index].Kind] += (ULONG)SsSlots[Index].Progress;

        if (!SsChild)
        {
            SsPrint("hb %lu pp %lu sem %lu mtx %lu mw %lu apc %lu yld %lu spin %lu tmr %lu lock %lu churn %lu/%lu gui %lu chaos %lu proc %lu qry %lu/%lu/%lu tgl %lu",
                    Seconds, Totals[SsPingPong], Totals[SsSemaphore], Totals[SsMutex], Totals[SsMultiWait],
                    Totals[SsApcWait], Totals[SsYield], Totals[SsSpin], Totals[SsTimer], Totals[SsLock],
                    Totals[SsChurn], SsChurnThreads, Totals[SsGui], Totals[SsChaos], SsProcesses,
                    Totals[SsQuery], SsQueryFaults, SsQueryBad, Totals[SsToggle]);
        }
        SsCheckSlots(Seconds);
    }
}

static
VOID
SsLaunchRealTime(VOID)
{
    WCHAR Path[MAX_PATH];
    WCHAR CommandLine[MAX_PATH + 16];
    STARTUPINFOW Startup;
    PROCESS_INFORMATION Info;

    GetModuleFileNameW(NULL, Path, RTL_NUMBER_OF(Path));
    wsprintfW(CommandLine, L"\"%s\" rt", Path);
    memset(&Startup, 0, sizeof(Startup));
    Startup.cb = sizeof(Startup);
    if (CreateProcessW(Path, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Info))
    {
        CloseHandle(Info.hThread);
        CloseHandle(Info.hProcess);
    }
    else
    {
        SsPrint("rt child failed %lu", GetLastError());
    }
}

static
BOOL
SsHasArgument(
    _In_z_ LPCWSTR CommandLine,
    _In_z_ LPCWSTR Argument)
{
    LPCWSTR Scan, A, B;

    for (Scan = CommandLine; *Scan; Scan++)
    {
        for (A = Scan, B = Argument; *B && (*A == *B); A++, B++);
        if (!*B && (!*A || (*A == L' ')) && (Scan > CommandLine) && (Scan[-1] == L' '))
            return TRUE;
    }
    return FALSE;
}

VOID
WINAPI
SsEntry(VOID)
{
    DWORD_PTR SystemMask;
    SYSTEM_INFO Info;
    LPCWSTR CommandLine = GetCommandLineW();
    ULONG Index, Cpus;

    GetSystemInfo(&Info);
    SsCpuCount = Info.dwNumberOfProcessors;
    GetProcessAffinityMask(GetCurrentProcess(), &SsProcessMask, &SystemMask);
    Cpus = SsCpuCount;

    SsRealTime = SsHasArgument(CommandLine, L"rt");
    SsChild = SsHasArgument(CommandLine, L"child");
    if (SsRealTime)
        SsRole = "rt";
    else if (SsChild)
        SsRole = "child";

    InitializeCriticalSection(&SsCritSec);
    SsSemaphoreHandle = CreateSemaphoreW(NULL, 0, 0x10000, NULL);
    SsMutexHandle = CreateMutexW(NULL, FALSE, NULL);
    SsNeverEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    for (Index = 0; Index < RTL_NUMBER_OF(SsMultiEvents); Index++)
        SsMultiEvents[Index] = CreateEventW(NULL, Index & 1, FALSE, NULL);

    if (SsHasArgument(CommandLine, L"flash"))
    {
        CreateThread(NULL, 0, SsShortThread, (LPVOID)(ULONG_PTR)GetCurrentProcessId(), 0, NULL);
        CreateThread(NULL, 0, SsShortThread, (LPVOID)(ULONG_PTR)GetTickCount(), 0, NULL);
        ExitProcess(0);
    }

    if (SsChild)
    {
        SsStartPairs(2, TRUE);
        SsStart(SsYield, SsYieldThread, 0, TRUE, NULL);
        SsStart(SsChurn, SsChurnThread, 0, TRUE, NULL);
        SsStart(SsChaos, SsChaosThread, 0, FALSE, NULL);
        SsHeartbeat(2);
    }

    if (SsRealTime)
    {
        if (!SetPriorityClass(GetCurrentProcess(), REALTIME_PRIORITY_CLASS))
            SsPrint("realtime class failed %lu", GetLastError());
        SsStartPairs(Cpus / 2, TRUE);
        SsStart(SsYield, SsYieldThread, 0, TRUE, NULL);
        SsStart(SsYield, SsYieldThread, 1, TRUE, NULL);
        SsStart(SsTimer, SsTimerThread, 0, TRUE, NULL);
        SsStart(SsTimer, SsTimerThread, 1, TRUE, NULL);
        SsStart(SsMutex, SsMutexThread, 0, TRUE, NULL);
        SsStart(SsMutex, SsMutexThread, 1, TRUE, NULL);
        SsStart(SsChaos, SsChaosThread, 0, FALSE, NULL);
        SsPrint("started %ld threads on %lu processors", SsSlotCount, Cpus);
        SsHeartbeat(0);
    }

    SsStartPairs(Cpus * 2, TRUE);
    for (Index = 0; Index < Cpus; Index++)
    {
        SsStart(SsSemaphore, SsSemaphoreThread, Index, TRUE, NULL);
        SsStart(SsMultiWait, SsMultiWaitThread, Index, TRUE, NULL);
        SsStart(SsApcWait, SsApcWaitThread, Index, TRUE, NULL);
        SsStart(SsYield, SsYieldThread, Index, TRUE, NULL);
        SsStart(SsSpin, SsSpinThread, Index, TRUE, NULL);
        SsStart(SsTimer, SsTimerThread, Index, TRUE, NULL);
        SsStart(SsLock, SsLockThread, Index, TRUE, NULL);
    }
    for (Index = 0; Index < 4; Index++)
    {
        SsStart(SsMutex, SsMutexThread, Index, TRUE, NULL);
        SsStart(SsChurn, SsChurnThread, Index, TRUE, NULL);
        SsStart(SsGui, SsGuiThread, Index, TRUE, NULL);
    }
    SsStart(SsProducer, SsProducerThread, 0, TRUE, NULL);
    SsStart(SsProducer, SsProducerThread, 1, TRUE, NULL);
    SsStart(SsApcQueue, SsApcQueueThread, 0, TRUE, NULL);
    SsStart(SsApcQueue, SsApcQueueThread, 1, FALSE, NULL);
    SsStart(SsChaos, SsChaosThread, 0, FALSE, NULL);
    SsStart(SsChaos, SsChaosThread, 1, FALSE, NULL);
    SsStart(SsProcess, SsProcessThread, 0, FALSE, NULL);

    SsFaultBuffer = VirtualAlloc(NULL, SS_FAULT_PAGES * 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    for (Index = 0; Index < 4; Index++)
        SsStart(SsQuery, SsQueryThread, Index, TRUE, NULL);
    if (SsFaultBuffer)
        SsStart(SsToggle, SsToggleThread, 0, TRUE, NULL);
    SsStart(SsFlash, SsFlashThread, 0, FALSE, NULL);
    SsStart(SsFlash, SsFlashThread, 1, FALSE, NULL);

    for (Index = 0; Index < (ULONG)SsSlotCount; Index++)
        SsPrint("slot %lu %s.%lu tid %lu", Index, SsKindName[SsSlots[Index].Kind], SsSlots[Index].Index, SsSlots[Index].Tid);
    SsPrint("started %ld threads on %lu processors", SsSlotCount, Cpus);

    SsLaunchRealTime();
    SsHeartbeat(0);
}
