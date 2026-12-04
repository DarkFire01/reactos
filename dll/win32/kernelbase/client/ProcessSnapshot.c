/*
 * PROJECT:     ReactOS Kernel32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Process snapshot (Pss) API
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * A snapshot is one block of virtual memory in the process that owns it.
 * Records inside it refer to their strings and contexts by offset, so the
 * block can be copied to another process as is. VA cloning is not supported.
 */

#include <k32.h>
#include <processsnapshot.h>
#if defined(_M_IX86) || defined(_M_AMD64)
#include <intrin.h>
#endif

#define NDEBUG
#include <debug.h>

#define SNAPSHOT_SIGNATURE      'pSsP'
#define WALK_MARKER_SIGNATURE   'wSsP'

#define SNAPSHOT_HAVE_VA_SPACE  0x00000001
#define SNAPSHOT_HAVE_HANDLES   0x00000002
#define SNAPSHOT_HAVE_THREADS   0x00000004

#define SNAPSHOT_VALID_FLAGS    0xF8007FFF
#define SNAPSHOT_SCRATCH_SIZE   ((ULONG)(sizeof(OBJECT_NAME_INFORMATION) + 0x10000))
#define SNAPSHOT_MAX_STRING     (MAXUSHORT - sizeof(UNICODE_NULL))

/* Not listed in the NDK process information classes yet */
static const PROCESSINFOCLASS SnapProcessHandleTable = (PROCESSINFOCLASS)58;

typedef enum _SNAPSHOT_PART
{
    SnapPartRegions,
    SnapPartHandles,
    SnapPartThreads,
    SnapPartThreadNames,
    SnapPartContexts,
    SnapPartStrings,
    SnapPartMax
} SNAPSHOT_PART;

typedef struct _SNAPSHOT_BLOCK
{
    ULONG Signature;
    ULONG Contents;
    SIZE_T Size;
    ULONG RegionCount;
    ULONG HandleCount;
    ULONG ThreadCount;
    ULONG ContextLength;
    ULONG ContextStride;
    SIZE_T PartOffset[SnapPartMax];
    PSS_PROCESS_INFORMATION Process;
    PSS_PERFORMANCE_COUNTERS Performance;
} SNAPSHOT_BLOCK, *PSNAPSHOT_BLOCK;

typedef struct _SNAPSHOT_BUFFER
{
    PUCHAR Data;
    SIZE_T Length;
    SIZE_T Capacity;
} SNAPSHOT_BUFFER, *PSNAPSHOT_BUFFER;

typedef struct _SNAPSHOT_CAPTURE
{
    HANDLE ProcessHandle;
    ULONG CaptureFlags;
    ULONG ThreadContextFlags;
    ULONG Contents;
    ULONG ContextCount;
    PVOID Scratch;
    SNAPSHOT_BUFFER Parts[SnapPartMax];
    PSS_PROCESS_INFORMATION Process;
    PSS_PERFORMANCE_COUNTERS Performance;
} SNAPSHOT_CAPTURE, *PSNAPSHOT_CAPTURE;

typedef struct _SNAPSHOT_TIMER
{
    ULONG64 Cycles;
    LARGE_INTEGER Counter;
} SNAPSHOT_TIMER, *PSNAPSHOT_TIMER;

typedef struct _SNAPSHOT_WALK_MARKER
{
    ULONG Signature;
    ULONG_PTR Position;
    PSS_ALLOCATOR Allocator;
} SNAPSHOT_WALK_MARKER, *PSNAPSHOT_WALK_MARKER;

typedef struct _SNAPSHOT_TYPE_NAME
{
    PCWSTR Name;
    PSS_OBJECT_TYPE Type;
} SNAPSHOT_TYPE_NAME;

static const SNAPSHOT_TYPE_NAME SnapTypeNames[] =
{
    { L"Process", PSS_OBJECT_TYPE_PROCESS },
    { L"Thread", PSS_OBJECT_TYPE_THREAD },
    { L"Mutant", PSS_OBJECT_TYPE_MUTANT },
    { L"Event", PSS_OBJECT_TYPE_EVENT },
    { L"Section", PSS_OBJECT_TYPE_SECTION },
    { L"Semaphore", PSS_OBJECT_TYPE_SEMAPHORE }
};

/* Indexed by PSS_QUERY_INFORMATION_CLASS */
static const DWORD SnapQueryLength[] =
{
    sizeof(PSS_PROCESS_INFORMATION),
    sizeof(PSS_VA_CLONE_INFORMATION),
    sizeof(PSS_AUXILIARY_PAGES_INFORMATION),
    sizeof(PSS_VA_SPACE_INFORMATION),
    sizeof(PSS_HANDLE_INFORMATION),
    sizeof(PSS_THREAD_INFORMATION),
    sizeof(PSS_HANDLE_TRACE_INFORMATION),
    sizeof(PSS_PERFORMANCE_COUNTERS)
};

/* Indexed by PSS_WALK_INFORMATION_CLASS */
static const DWORD SnapWalkLength[] =
{
    sizeof(PSS_AUXILIARY_PAGE_ENTRY),
    sizeof(PSS_VA_SPACE_ENTRY),
    sizeof(PSS_HANDLE_ENTRY),
    sizeof(PSS_THREAD_ENTRY),
    sizeof(PSS_THREAD_NAME)
};

static
PVOID
WINAPI
SnapDefaultAlloc(
    _In_ PVOID Context,
    _In_ DWORD Size)
{
    UNREFERENCED_PARAMETER(Context);
    return RtlAllocateHeap(RtlGetProcessHeap(), 0, Size);
}

static
VOID
WINAPI
SnapDefaultFree(
    _In_ PVOID Context,
    _In_opt_ PVOID Address)
{
    UNREFERENCED_PARAMETER(Context);
    if (Address)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Address);
}

static const PSS_ALLOCATOR SnapDefaultAllocator =
{
    NULL,
    SnapDefaultAlloc,
    SnapDefaultFree
};

static
ULONG64
NTAPI
SnapReadCycles(VOID)
{
#if defined(_M_IX86) || defined(_M_AMD64)
    return __rdtsc();
#else
    return 0;
#endif
}

static
VOID
NTAPI
SnapTimerStart(
    _Out_ PSNAPSHOT_TIMER Timer)
{
    Timer->Cycles = SnapReadCycles();
    NtQueryPerformanceCounter(&Timer->Counter, NULL);
}

static
VOID
NTAPI
SnapTimerStop(
    _In_ PSNAPSHOT_TIMER Timer,
    _Out_ PUINT64 Cycles,
    _Out_ PUINT64 Period)
{
    LARGE_INTEGER Counter, Frequency;

    *Cycles = SnapReadCycles() - Timer->Cycles;
    NtQueryPerformanceCounter(&Counter, &Frequency);

    if (Frequency.QuadPart)
        *Period = ((Counter.QuadPart - Timer->Counter.QuadPart) * PSS_PERF_RESOLUTION) / Frequency.QuadPart;
    else
        *Period = 0;
}

static
VOID
NTAPI
SnapToFileTime(
    _Out_ LPFILETIME FileTime,
    _In_ PLARGE_INTEGER Time)
{
    FileTime->dwLowDateTime = Time->LowPart;
    FileTime->dwHighDateTime = (DWORD)Time->HighPart;
}

static
PVOID
NTAPI
SnapReserve(
    _Inout_ PSNAPSHOT_BUFFER Buffer,
    _In_ SIZE_T Length)
{
    SIZE_T Needed = Buffer->Length + Length;
    SIZE_T Capacity;
    PVOID Data;
    PVOID Result;

    if (Needed > Buffer->Capacity)
    {
        Capacity = max(Buffer->Capacity * 2, PAGE_SIZE);
        while (Capacity < Needed)
            Capacity *= 2;

        if (Buffer->Data)
            Data = RtlReAllocateHeap(RtlGetProcessHeap(), 0, Buffer->Data, Capacity);
        else
            Data = RtlAllocateHeap(RtlGetProcessHeap(), 0, Capacity);
        if (!Data)
            return NULL;

        Buffer->Data = Data;
        Buffer->Capacity = Capacity;
    }

    Result = Buffer->Data + Buffer->Length;
    RtlZeroMemory(Result, Length);
    Buffer->Length = Needed;
    return Result;
}

static
BOOLEAN
NTAPI
SnapAppend(
    _Inout_ PSNAPSHOT_BUFFER Buffer,
    _In_reads_bytes_(Length) PVOID Data,
    _In_ SIZE_T Length)
{
    PVOID Target = SnapReserve(Buffer, Length);

    if (!Target)
        return FALSE;

    RtlCopyMemory(Target, Data, Length);
    return TRUE;
}

/* Copies a string into the pool with a terminator and returns its pool offset */
static
BOOLEAN
NTAPI
SnapAddString(
    _Inout_ PSNAPSHOT_CAPTURE Capture,
    _In_ PCUNICODE_STRING String,
    _Out_ PUSHORT Length,
    _Out_ PSIZE_T Offset)
{
    PSNAPSHOT_BUFFER Strings = &Capture->Parts[SnapPartStrings];
    USHORT Copied = (USHORT)(min(String->Length, SNAPSHOT_MAX_STRING) & ~1);
    PVOID Target;

    *Offset = Strings->Length;
    Target = SnapReserve(Strings, Copied + sizeof(UNICODE_NULL));
    if (!Target)
        return FALSE;

    RtlCopyMemory(Target, String->Buffer, Copied);
    *Length = Copied;
    return TRUE;
}

static
PVOID
NTAPI
SnapPart(
    _In_ PSNAPSHOT_BLOCK Block,
    _In_ SNAPSHOT_PART Part)
{
    return (PUCHAR)Block + Block->PartOffset[Part];
}

static
PCWSTR
NTAPI
SnapString(
    _In_ PSNAPSHOT_BLOCK Block,
    _In_ SIZE_T Length,
    _In_opt_ const void *Offset)
{
    if (!Length)
        return NULL;

    return (PCWSTR)((PUCHAR)SnapPart(Block, SnapPartStrings) + (ULONG_PTR)Offset);
}

static
PSNAPSHOT_BLOCK
NTAPI
SnapValidateBlock(
    _In_ HPSS SnapshotHandle)
{
    PSNAPSHOT_BLOCK Block = (PSNAPSHOT_BLOCK)SnapshotHandle;
    ULONG Signature;

    _SEH2_TRY
    {
        Signature = Block->Signature;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Signature = 0;
    }
    _SEH2_END;

    if (Signature != SNAPSHOT_SIGNATURE)
        RtlRaiseStatus(STATUS_INVALID_HANDLE);

    return Block;
}

static
PSNAPSHOT_WALK_MARKER
NTAPI
SnapValidateMarker(
    _In_ HPSSWALK WalkMarkerHandle)
{
    PSNAPSHOT_WALK_MARKER Marker = (PSNAPSHOT_WALK_MARKER)WalkMarkerHandle;
    ULONG Signature;

    _SEH2_TRY
    {
        Signature = Marker->Signature;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Signature = 0;
    }
    _SEH2_END;

    if (Signature != WALK_MARKER_SIGNATURE)
        RtlRaiseStatus(STATUS_INVALID_HANDLE);

    return Marker;
}

/* Pseudo handles always pass, so do handles the check cannot query */
static
BOOLEAN
NTAPI
SnapHasAccess(
    _In_ HANDLE ProcessHandle,
    _In_ ACCESS_MASK Access)
{
    OBJECT_BASIC_INFORMATION BasicInfo;
    NTSTATUS Status;

    if (ProcessHandle == NtCurrentProcess())
        return TRUE;

    Status = NtQueryObject(ProcessHandle,
                           ObjectBasicInformation,
                           &BasicInfo,
                           sizeof(BasicInfo),
                           NULL);
    if (!NT_SUCCESS(Status))
        return TRUE;

    return (BasicInfo.GrantedAccess & Access) == Access;
}

static
DWORD
NTAPI
SnapProcessFlags(
    _In_ HANDLE ProcessHandle,
    _In_ NTSTATUS ExitStatus)
{
    ULONG_PTR Wow64Peb = 0;
    DWORD Flags = PSS_PROCESS_FLAGS_NONE;
    NTSTATUS Status;

    Status = NtQueryInformationProcess(ProcessHandle,
                                       ProcessWow64Information,
                                       &Wow64Peb,
                                       sizeof(Wow64Peb),
                                       NULL);
    if (NT_SUCCESS(Status) && Wow64Peb)
        Flags |= PSS_PROCESS_FLAGS_WOW64;

    /* Windows reports a process that already exited with this bit */
    if (ExitStatus != STATUS_PENDING)
        Flags |= PSS_PROCESS_FLAGS_RESERVED_03;

    return Flags;
}

static
DWORD
NTAPI
SnapPriorityClass(
    _In_ HANDLE ProcessHandle)
{
    PROCESS_PRIORITY_CLASS DECLSPEC_ALIGN(4) Priority;
    NTSTATUS Status;

    Status = NtQueryInformationProcess(ProcessHandle,
                                       ProcessPriorityClass,
                                       &Priority,
                                       sizeof(Priority),
                                       NULL);
    if (!NT_SUCCESS(Status))
        return 0;

    switch (Priority.PriorityClass)
    {
        case PROCESS_PRIORITY_CLASS_IDLE:
            return IDLE_PRIORITY_CLASS;
        case PROCESS_PRIORITY_CLASS_BELOW_NORMAL:
            return BELOW_NORMAL_PRIORITY_CLASS;
        case PROCESS_PRIORITY_CLASS_ABOVE_NORMAL:
            return ABOVE_NORMAL_PRIORITY_CLASS;
        case PROCESS_PRIORITY_CLASS_HIGH:
            return HIGH_PRIORITY_CLASS;
        case PROCESS_PRIORITY_CLASS_REALTIME:
            return REALTIME_PRIORITY_CLASS;
        default:
            return NORMAL_PRIORITY_CLASS;
    }
}

static
DWORD
NTAPI
SnapCaptureProcess(
    _Inout_ PSNAPSHOT_CAPTURE Capture)
{
    PSS_PROCESS_INFORMATION *Info = &Capture->Process;
    PROCESS_BASIC_INFORMATION BasicInfo;
    KERNEL_USER_TIMES Times;
    VM_COUNTERS_EX Counters;
    PUNICODE_STRING ImagePath;
    ULONG ExecuteFlags;
    SIZE_T Chars;
    NTSTATUS Status;

    Status = NtQueryInformationProcess(Capture->ProcessHandle,
                                       ProcessBasicInformation,
                                       &BasicInfo,
                                       sizeof(BasicInfo),
                                       NULL);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);

    Info->ExitStatus = BasicInfo.ExitStatus;
    Info->PebBaseAddress = BasicInfo.PebBaseAddress;
    Info->AffinityMask = BasicInfo.AffinityMask;
    Info->BasePriority = BasicInfo.BasePriority;
    Info->ProcessId = (DWORD)BasicInfo.UniqueProcessId;
    Info->ParentProcessId = (DWORD)BasicInfo.InheritedFromUniqueProcessId;
    Info->Flags = SnapProcessFlags(Capture->ProcessHandle, BasicInfo.ExitStatus);

    Status = NtQueryInformationProcess(Capture->ProcessHandle,
                                       ProcessTimes,
                                       &Times,
                                       sizeof(Times),
                                       NULL);
    if (NT_SUCCESS(Status))
    {
        SnapToFileTime(&Info->CreateTime, &Times.CreateTime);
        SnapToFileTime(&Info->ExitTime, &Times.ExitTime);
        SnapToFileTime(&Info->KernelTime, &Times.KernelTime);
        SnapToFileTime(&Info->UserTime, &Times.UserTime);
    }

    Info->PriorityClass = SnapPriorityClass(Capture->ProcessHandle);

    Status = NtQueryInformationProcess(Capture->ProcessHandle,
                                       ProcessVmCounters,
                                       &Counters,
                                       sizeof(Counters),
                                       NULL);
    if (NT_SUCCESS(Status))
    {
        Info->PeakVirtualSize = Counters.PeakVirtualSize;
        Info->VirtualSize = Counters.VirtualSize;
        Info->PageFaultCount = Counters.PageFaultCount;
        Info->PeakWorkingSetSize = Counters.PeakWorkingSetSize;
        Info->WorkingSetSize = Counters.WorkingSetSize;
        Info->QuotaPeakPagedPoolUsage = Counters.QuotaPeakPagedPoolUsage;
        Info->QuotaPagedPoolUsage = Counters.QuotaPagedPoolUsage;
        Info->QuotaPeakNonPagedPoolUsage = Counters.QuotaPeakNonPagedPoolUsage;
        Info->QuotaNonPagedPoolUsage = Counters.QuotaNonPagedPoolUsage;
        Info->PagefileUsage = Counters.PagefileUsage;
        Info->PeakPagefileUsage = Counters.PeakPagefileUsage;
        Info->PrivateUsage = Counters.PrivateUsage;
    }

    Status = NtQueryInformationProcess(Capture->ProcessHandle,
                                       ProcessExecuteFlags,
                                       &ExecuteFlags,
                                       sizeof(ExecuteFlags),
                                       NULL);
    if (NT_SUCCESS(Status))
        Info->ExecuteFlags = ExecuteFlags;

    /* Windows only fills the image path when the caller passes the pseudo handle */
    if (Capture->ProcessHandle == NtCurrentProcess())
    {
        ImagePath = &NtCurrentPeb()->ProcessParameters->ImagePathName;
        Chars = min(ImagePath->Length / sizeof(WCHAR), RTL_NUMBER_OF(Info->ImageFileName) - 1);
        RtlCopyMemory(Info->ImageFileName, ImagePath->Buffer, Chars * sizeof(WCHAR));
        Info->ImageFileName[Chars] = UNICODE_NULL;
    }

    return ERROR_SUCCESS;
}

static
VOID
NTAPI
SnapReadImageHeaders(
    _In_ HANDLE ProcessHandle,
    _In_ PVOID ImageBase,
    _Inout_ PSS_VA_SPACE_ENTRY *Entry)
{
    IMAGE_DOS_HEADER DosHeader;
    union
    {
        IMAGE_NT_HEADERS32 Headers32;
        IMAGE_NT_HEADERS64 Headers64;
    } Nt;
    NTSTATUS Status;

    Status = NtReadVirtualMemory(ProcessHandle,
                                 ImageBase,
                                 &DosHeader,
                                 sizeof(DosHeader),
                                 NULL);
    if (!NT_SUCCESS(Status) || DosHeader.e_magic != IMAGE_DOS_SIGNATURE)
        return;

    Status = NtReadVirtualMemory(ProcessHandle,
                                 (PUCHAR)ImageBase + DosHeader.e_lfanew,
                                 &Nt,
                                 sizeof(Nt),
                                 NULL);
    if (!NT_SUCCESS(Status) || Nt.Headers32.Signature != IMAGE_NT_SIGNATURE)
        return;

    Entry->TimeDateStamp = Nt.Headers32.FileHeader.TimeDateStamp;

    if (Nt.Headers32.OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC)
    {
        Entry->SizeOfImage = Nt.Headers32.OptionalHeader.SizeOfImage;
        Entry->ImageBase = ULongToPtr(Nt.Headers32.OptionalHeader.ImageBase);
        Entry->CheckSum = Nt.Headers32.OptionalHeader.CheckSum;
    }
    else if (Nt.Headers64.OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC)
    {
        Entry->SizeOfImage = Nt.Headers64.OptionalHeader.SizeOfImage;
        Entry->ImageBase = (PVOID)(ULONG_PTR)Nt.Headers64.OptionalHeader.ImageBase;
        Entry->CheckSum = Nt.Headers64.OptionalHeader.CheckSum;
    }
}

/* Fills the image and file name fields for a mapped or image region */
static
BOOLEAN
NTAPI
SnapCaptureSection(
    _Inout_ PSNAPSHOT_CAPTURE Capture,
    _In_ PMEMORY_BASIC_INFORMATION Region,
    _Inout_ PSS_VA_SPACE_ENTRY *Entry)
{
    PMEMORY_SECTION_NAME SectionName = Capture->Scratch;
    SIZE_T Offset;
    USHORT Length;
    NTSTATUS Status;

    if (Region->Type == MEM_IMAGE)
        SnapReadImageHeaders(Capture->ProcessHandle, Region->AllocationBase, Entry);

    Status = NtQueryVirtualMemory(Capture->ProcessHandle,
                                  Region->BaseAddress,
                                  MemorySectionName,
                                  SectionName,
                                  SNAPSHOT_SCRATCH_SIZE,
                                  NULL);
    if (!NT_SUCCESS(Status) || !SectionName->SectionFileName.Length)
        return TRUE;

    if (!SnapAddString(Capture, &SectionName->SectionFileName, &Length, &Offset))
        return FALSE;

    Entry->MappedFileNameLength = (WORD)(Length + sizeof(UNICODE_NULL));
    Entry->MappedFileName = (PCWSTR)Offset;
    return TRUE;
}

static
DWORD
NTAPI
SnapCaptureVaSpace(
    _Inout_ PSNAPSHOT_CAPTURE Capture)
{
    PSNAPSHOT_BUFFER Regions = &Capture->Parts[SnapPartRegions];
    BOOLEAN WantSections = !!(Capture->CaptureFlags & PSS_CAPTURE_VA_SPACE_SECTION_INFORMATION);
    MEMORY_BASIC_INFORMATION Region;
    PSS_VA_SPACE_ENTRY Section = { 0 };
    PSS_VA_SPACE_ENTRY Entry;
    PVOID SectionBase = NULL;
    ULONG_PTR Address = 0;
    ULONG_PTR Next;
    NTSTATUS Status;

    for (;;)
    {
        Status = NtQueryVirtualMemory(Capture->ProcessHandle,
                                      (PVOID)Address,
                                      MemoryBasicInformation,
                                      &Region,
                                      sizeof(Region),
                                      NULL);
        if (!NT_SUCCESS(Status))
            break;

        RtlZeroMemory(&Entry, sizeof(Entry));
        Entry.BaseAddress = Region.BaseAddress;
        Entry.AllocationBase = Region.AllocationBase;
        Entry.AllocationProtect = Region.AllocationProtect;
        Entry.RegionSize = Region.RegionSize;
        Entry.State = Region.State;
        Entry.Protect = Region.Protect;
        Entry.Type = Region.Type;

        if (WantSections && (Region.Type == MEM_IMAGE || Region.Type == MEM_MAPPED))
        {
            /* Every region of one view shares the same header and file name */
            if (Region.AllocationBase != SectionBase)
            {
                RtlZeroMemory(&Section, sizeof(Section));
                if (!SnapCaptureSection(Capture, &Region, &Section))
                    return ERROR_NOT_ENOUGH_MEMORY;
                SectionBase = Region.AllocationBase;
            }

            Entry.TimeDateStamp = Section.TimeDateStamp;
            Entry.SizeOfImage = Section.SizeOfImage;
            Entry.ImageBase = Section.ImageBase;
            Entry.CheckSum = Section.CheckSum;
            Entry.MappedFileNameLength = Section.MappedFileNameLength;
            Entry.MappedFileName = Section.MappedFileName;
        }

        if (!SnapAppend(Regions, &Entry, sizeof(Entry)))
            return ERROR_NOT_ENOUGH_MEMORY;

        Next = (ULONG_PTR)Region.BaseAddress + Region.RegionSize;
        if (Next <= Address)
            break;
        Address = Next;
    }

    if (!Regions->Length)
        return RtlNtStatusToDosError(Status);

    Capture->Contents |= SNAPSHOT_HAVE_VA_SPACE;
    return ERROR_SUCCESS;
}

/* Fallback for kernels without the handle table class, filtered by process ID */
static
NTSTATUS
NTAPI
SnapListSystemHandles(
    _In_ PSNAPSHOT_CAPTURE Capture,
    _Out_ PULONG *Values,
    _Out_ PULONG Count)
{
    PSYSTEM_HANDLE_INFORMATION_EX Info = NULL;
    ULONG Length = 0x10000;
    ULONG_PTR Index;
    PULONG List;
    ULONG Found = 0;
    NTSTATUS Status;

    for (;;)
    {
        Info = RtlAllocateHeap(RtlGetProcessHeap(), 0, Length);
        if (!Info)
            return STATUS_NO_MEMORY;

        Status = NtQuerySystemInformation(SystemExtendedHandleInformation, Info, Length, NULL);
        if (Status != STATUS_INFO_LENGTH_MISMATCH)
            break;

        RtlFreeHeap(RtlGetProcessHeap(), 0, Info);
        Length *= 2;
    }

    if (!NT_SUCCESS(Status))
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, Info);
        return Status;
    }

    List = RtlAllocateHeap(RtlGetProcessHeap(), 0, (Info->NumberOfHandles + 1) * sizeof(ULONG));
    if (!List)
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, Info);
        return STATUS_NO_MEMORY;
    }

    for (Index = 0; Index < Info->NumberOfHandles; Index++)
    {
        if (Info->Handles[Index].UniqueProcessId == Capture->Process.ProcessId)
            List[Found++] = (ULONG)Info->Handles[Index].HandleValue;
    }

    RtlFreeHeap(RtlGetProcessHeap(), 0, Info);
    *Values = List;
    *Count = Found;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
SnapListHandles(
    _In_ PSNAPSHOT_CAPTURE Capture,
    _Out_ PULONG *Values,
    _Out_ PULONG Count)
{
    ULONG Capacity = 256;
    ULONG ReturnLength;
    PULONG List;
    NTSTATUS Status;

    for (;;)
    {
        List = RtlAllocateHeap(RtlGetProcessHeap(), 0, Capacity * sizeof(ULONG));
        if (!List)
            return STATUS_NO_MEMORY;

        ReturnLength = 0;
        Status = NtQueryInformationProcess(Capture->ProcessHandle,
                                           SnapProcessHandleTable,
                                           List,
                                           Capacity * sizeof(ULONG),
                                           &ReturnLength);

        /* A full buffer may mean more handles are left */
        if (NT_SUCCESS(Status) && ReturnLength < Capacity * sizeof(ULONG))
            break;

        RtlFreeHeap(RtlGetProcessHeap(), 0, List);

        if (Status == STATUS_INVALID_INFO_CLASS || Status == STATUS_NOT_IMPLEMENTED)
            return SnapListSystemHandles(Capture, Values, Count);

        if (!NT_SUCCESS(Status) && Status != STATUS_INFO_LENGTH_MISMATCH)
            return Status;

        Capacity *= 2;
    }

    *Values = List;
    *Count = ReturnLength / sizeof(ULONG);
    return STATUS_SUCCESS;
}

static
PSS_OBJECT_TYPE
NTAPI
SnapClassifyType(
    _In_ PCUNICODE_STRING TypeName)
{
    UNICODE_STRING Name;
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(SnapTypeNames); Index++)
    {
        RtlInitUnicodeString(&Name, SnapTypeNames[Index].Name);
        if (RtlEqualUnicodeString(TypeName, &Name, FALSE))
            return SnapTypeNames[Index].Type;
    }

    return PSS_OBJECT_TYPE_UNKNOWN;
}

static
BOOLEAN
NTAPI
SnapQueryTypeSpecific(
    _In_ HANDLE Object,
    _In_ PSS_OBJECT_TYPE Type,
    _Inout_ PSS_HANDLE_ENTRY *Entry)
{
    NTSTATUS Status;

    switch (Type)
    {
        case PSS_OBJECT_TYPE_PROCESS:
        {
            PROCESS_BASIC_INFORMATION Basic;

            Status = NtQueryInformationProcess(Object,
                                               ProcessBasicInformation,
                                               &Basic,
                                               sizeof(Basic),
                                               NULL);
            if (!NT_SUCCESS(Status))
                return FALSE;

            Entry->TypeSpecificInformation.Process.ExitStatus = Basic.ExitStatus;
            Entry->TypeSpecificInformation.Process.PebBaseAddress = Basic.PebBaseAddress;
            Entry->TypeSpecificInformation.Process.AffinityMask = Basic.AffinityMask;
            Entry->TypeSpecificInformation.Process.BasePriority = Basic.BasePriority;
            Entry->TypeSpecificInformation.Process.ProcessId = (DWORD)Basic.UniqueProcessId;
            Entry->TypeSpecificInformation.Process.ParentProcessId = (DWORD)Basic.InheritedFromUniqueProcessId;
            Entry->TypeSpecificInformation.Process.Flags = SnapProcessFlags(Object, Basic.ExitStatus);
            return TRUE;
        }

        case PSS_OBJECT_TYPE_THREAD:
        {
            THREAD_BASIC_INFORMATION Basic;
            PVOID StartAddress;

            Status = NtQueryInformationThread(Object,
                                              ThreadBasicInformation,
                                              &Basic,
                                              sizeof(Basic),
                                              NULL);
            if (!NT_SUCCESS(Status))
                return FALSE;

            Status = NtQueryInformationThread(Object,
                                              ThreadQuerySetWin32StartAddress,
                                              &StartAddress,
                                              sizeof(StartAddress),
                                              NULL);
            if (!NT_SUCCESS(Status))
                return FALSE;

            Entry->TypeSpecificInformation.Thread.ExitStatus = Basic.ExitStatus;
            Entry->TypeSpecificInformation.Thread.TebBaseAddress = Basic.TebBaseAddress;
            Entry->TypeSpecificInformation.Thread.ProcessId = HandleToUlong(Basic.ClientId.UniqueProcess);
            Entry->TypeSpecificInformation.Thread.ThreadId = HandleToUlong(Basic.ClientId.UniqueThread);
            Entry->TypeSpecificInformation.Thread.AffinityMask = Basic.AffinityMask;
            Entry->TypeSpecificInformation.Thread.Priority = Basic.Priority;
            Entry->TypeSpecificInformation.Thread.BasePriority = Basic.BasePriority;
            Entry->TypeSpecificInformation.Thread.Win32StartAddress = StartAddress;
            return TRUE;
        }

        case PSS_OBJECT_TYPE_MUTANT:
        {
            MUTANT_BASIC_INFORMATION Basic;
            MUTANT_OWNER_INFORMATION Owner;

            Status = NtQueryMutant(Object,
                                   MutantBasicInformation,
                                   &Basic,
                                   sizeof(Basic),
                                   NULL);
            if (!NT_SUCCESS(Status))
                return FALSE;

            Entry->TypeSpecificInformation.Mutant.CurrentCount = Basic.CurrentCount;
            Entry->TypeSpecificInformation.Mutant.Abandoned = Basic.AbandonedState;

            /* The owner is optional, not every kernel answers it */
            Status = NtQueryMutant(Object,
                                   MutantOwnerInformation,
                                   &Owner,
                                   sizeof(Owner),
                                   NULL);
            if (NT_SUCCESS(Status))
            {
                Entry->TypeSpecificInformation.Mutant.OwnerProcessId = HandleToUlong(Owner.ClientId.UniqueProcess);
                Entry->TypeSpecificInformation.Mutant.OwnerThreadId = HandleToUlong(Owner.ClientId.UniqueThread);
            }
            return TRUE;
        }

        case PSS_OBJECT_TYPE_EVENT:
        {
            EVENT_BASIC_INFORMATION Basic;

            Status = NtQueryEvent(Object,
                                  EventBasicInformation,
                                  &Basic,
                                  sizeof(Basic),
                                  NULL);
            if (!NT_SUCCESS(Status))
                return FALSE;

            Entry->TypeSpecificInformation.Event.ManualReset = (Basic.EventType == NotificationEvent);
            Entry->TypeSpecificInformation.Event.Signaled = (Basic.EventState != 0);
            return TRUE;
        }

        case PSS_OBJECT_TYPE_SECTION:
        {
            SECTION_BASIC_INFORMATION Basic;

            Status = NtQuerySection(Object,
                                    SectionBasicInformation,
                                    &Basic,
                                    sizeof(Basic),
                                    NULL);
            if (!NT_SUCCESS(Status))
                return FALSE;

            Entry->TypeSpecificInformation.Section.BaseAddress = Basic.BaseAddress;
            Entry->TypeSpecificInformation.Section.AllocationAttributes = Basic.Attributes;
            Entry->TypeSpecificInformation.Section.MaximumSize = Basic.Size;
            return TRUE;
        }

        case PSS_OBJECT_TYPE_SEMAPHORE:
        {
            SEMAPHORE_BASIC_INFORMATION Basic;

            Status = NtQuerySemaphore(Object,
                                      SemaphoreBasicInformation,
                                      &Basic,
                                      sizeof(Basic),
                                      NULL);
            if (!NT_SUCCESS(Status))
                return FALSE;

            Entry->TypeSpecificInformation.Semaphore.CurrentCount = Basic.CurrentCount;
            Entry->TypeSpecificInformation.Semaphore.MaximumCount = Basic.MaximumCount;
            return TRUE;
        }

        default:
            return FALSE;
    }
}

static
DWORD
NTAPI
SnapCaptureHandle(
    _Inout_ PSNAPSHOT_CAPTURE Capture,
    _In_ HANDLE Handle,
    _In_ PLARGE_INTEGER CaptureTime)
{
    POBJECT_TYPE_INFORMATION TypeInfo = Capture->Scratch;
    POBJECT_NAME_INFORMATION NameInfo = Capture->Scratch;
    OBJECT_BASIC_INFORMATION BasicInfo;
    PSS_OBJECT_TYPE ObjectType = PSS_OBJECT_TYPE_UNKNOWN;
    PSS_HANDLE_ENTRY Entry;
    UNICODE_STRING FileType;
    BOOLEAN IsFile = FALSE;
    HANDLE Object;
    SIZE_T Offset;
    USHORT Length;
    NTSTATUS Status;

    RtlZeroMemory(&Entry, sizeof(Entry));
    Entry.Handle = Handle;
    SnapToFileTime(&Entry.CaptureTime, CaptureTime);

    /* Handles that cannot be duplicated, such as ETW registrations, keep no details */
    Status = NtDuplicateObject(Capture->ProcessHandle,
                               Handle,
                               NtCurrentProcess(),
                               &Object,
                               0,
                               0,
                               DUPLICATE_SAME_ACCESS);
    if (!NT_SUCCESS(Status))
        goto Append;

    Status = NtQueryObject(Object,
                           ObjectTypeInformation,
                           TypeInfo,
                           SNAPSHOT_SCRATCH_SIZE,
                           NULL);
    if (NT_SUCCESS(Status))
    {
        RtlInitUnicodeString(&FileType, L"File");
        IsFile = RtlEqualUnicodeString(&TypeInfo->TypeName, &FileType, FALSE);
        ObjectType = SnapClassifyType(&TypeInfo->TypeName);

        if (!SnapAddString(Capture, &TypeInfo->TypeName, &Length, &Offset))
            goto NoMemory;

        Entry.Flags |= PSS_HANDLE_HAVE_TYPE;
        Entry.TypeNameLength = (WORD)(Length + sizeof(UNICODE_NULL));
        Entry.TypeName = (PCWSTR)Offset;
    }

    if (Capture->CaptureFlags & PSS_CAPTURE_HANDLE_BASIC_INFORMATION)
    {
        Status = NtQueryObject(Object,
                               ObjectBasicInformation,
                               &BasicInfo,
                               sizeof(BasicInfo),
                               NULL);
        if (NT_SUCCESS(Status))
        {
            Entry.Flags |= PSS_HANDLE_HAVE_BASIC_INFORMATION;
            Entry.Attributes = BasicInfo.Attributes;
            Entry.GrantedAccess = BasicInfo.GrantedAccess;
            Entry.HandleCount = BasicInfo.HandleCount;
            Entry.PointerCount = BasicInfo.PointerCount;
            Entry.PagedPoolCharge = BasicInfo.PagedPoolCharge;
            Entry.NonPagedPoolCharge = BasicInfo.NonPagedPoolCharge;
            SnapToFileTime(&Entry.CreationTime, &BasicInfo.CreationTime);
        }
    }

    /* File names are skipped like Windows does, a pipe query can block */
    if ((Capture->CaptureFlags & PSS_CAPTURE_HANDLE_NAME_INFORMATION) &&
        (Entry.Flags & PSS_HANDLE_HAVE_TYPE) && !IsFile)
    {
        Status = NtQueryObject(Object,
                               ObjectNameInformation,
                               NameInfo,
                               SNAPSHOT_SCRATCH_SIZE,
                               NULL);
        if (NT_SUCCESS(Status) && NameInfo->Name.Length)
        {
            if (!SnapAddString(Capture, &NameInfo->Name, &Length, &Offset))
                goto NoMemory;

            Entry.Flags |= PSS_HANDLE_HAVE_NAME;
            Entry.ObjectNameLength = (WORD)(Length + sizeof(UNICODE_NULL));
            Entry.ObjectName = (PCWSTR)Offset;
        }
    }

    /* The object type is only reported along with its type specific data */
    if ((Capture->CaptureFlags & PSS_CAPTURE_HANDLE_TYPE_SPECIFIC_INFORMATION) &&
        ObjectType != PSS_OBJECT_TYPE_UNKNOWN &&
        SnapQueryTypeSpecific(Object, ObjectType, &Entry))
    {
        Entry.Flags |= PSS_HANDLE_HAVE_TYPE_SPECIFIC_INFORMATION;
        Entry.ObjectType = ObjectType;
    }

    NtClose(Object);

Append:
    if (!SnapAppend(&Capture->Parts[SnapPartHandles], &Entry, sizeof(Entry)))
        return ERROR_NOT_ENOUGH_MEMORY;

    return ERROR_SUCCESS;

NoMemory:
    NtClose(Object);
    return ERROR_NOT_ENOUGH_MEMORY;
}

static
DWORD
NTAPI
SnapCaptureHandles(
    _Inout_ PSNAPSHOT_CAPTURE Capture)
{
    LARGE_INTEGER CaptureTime;
    PULONG Values;
    ULONG Count;
    ULONG Index;
    DWORD Error = ERROR_SUCCESS;
    NTSTATUS Status;

    Status = SnapListHandles(Capture, &Values, &Count);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);

    NtQuerySystemTime(&CaptureTime);

    for (Index = 0; Index < Count && Error == ERROR_SUCCESS; Index++)
        Error = SnapCaptureHandle(Capture, ULongToHandle(Values[Index]), &CaptureTime);

    RtlFreeHeap(RtlGetProcessHeap(), 0, Values);

    if (Error == ERROR_SUCCESS)
        Capture->Contents |= SNAPSHOT_HAVE_HANDLES;

    return Error;
}

static
BOOLEAN
NTAPI
SnapCaptureContext(
    _Inout_ PSNAPSHOT_CAPTURE Capture,
    _In_ HANDLE Thread,
    _In_ BOOLEAN IsCurrent,
    _Inout_ PSS_THREAD_ENTRY *Entry,
    _Inout_ PULONG SuspendCount,
    _Inout_ PBOOLEAN HaveSuspendCount)
{
    CONTEXT Context;
    PVOID Slot;
    ULONG PreviousCount;
    BOOLEAN Suspended = FALSE;
    NTSTATUS Status;

    RtlZeroMemory(&Context, sizeof(Context));
    Context.ContextFlags = Capture->ThreadContextFlags;

    if (IsCurrent)
    {
        Status = NtGetContextThread(NtCurrentThread(), &Context);
    }
    else
    {
        Suspended = NT_SUCCESS(NtSuspendThread(Thread, &PreviousCount));
        Status = NtGetContextThread(Thread, &Context);
        if (Suspended)
        {
            NtResumeThread(Thread, NULL);
            if (!*HaveSuspendCount)
            {
                *SuspendCount = PreviousCount;
                *HaveSuspendCount = TRUE;
            }
        }
    }

    if (!NT_SUCCESS(Status))
        return TRUE;

    Slot = SnapReserve(&Capture->Parts[SnapPartContexts], ALIGN_UP_BY(sizeof(Context), 16));
    if (!Slot)
        return FALSE;

    RtlCopyMemory(Slot, &Context, sizeof(Context));
    Entry->SizeOfContextRecord = sizeof(Context);
    Entry->ContextRecord = (PCONTEXT)(ULONG_PTR)Capture->ContextCount++;
    return TRUE;
}

static
DWORD
NTAPI
SnapCaptureThread(
    _Inout_ PSNAPSHOT_CAPTURE Capture,
    _In_ HANDLE Thread)
{
    PTHREAD_NAME_INFORMATION NameInfo = Capture->Scratch;
    THREAD_BASIC_INFORMATION Basic;
    KERNEL_USER_TIMES Times;
    LARGE_INTEGER CaptureTime;
    PSS_THREAD_ENTRY Entry;
    PSS_THREAD_NAME Name;
    PVOID StartAddress;
    ULONG SuspendCount = 0;
    BOOLEAN HaveSuspendCount;
    BOOLEAN HaveBasic;
    SIZE_T Offset;
    USHORT Length;
    NTSTATUS Status;

    RtlZeroMemory(&Entry, sizeof(Entry));
    RtlZeroMemory(&Name, sizeof(Name));

    NtQuerySystemTime(&CaptureTime);
    SnapToFileTime(&Entry.CaptureTime, &CaptureTime);

    Status = NtQueryInformationThread(Thread,
                                      ThreadBasicInformation,
                                      &Basic,
                                      sizeof(Basic),
                                      NULL);
    HaveBasic = NT_SUCCESS(Status);
    if (HaveBasic)
    {
        Entry.ExitStatus = Basic.ExitStatus;
        Entry.TebBaseAddress = Basic.TebBaseAddress;
        Entry.ProcessId = HandleToUlong(Basic.ClientId.UniqueProcess);
        Entry.ThreadId = HandleToUlong(Basic.ClientId.UniqueThread);
        Entry.AffinityMask = Basic.AffinityMask;
        Entry.Priority = Basic.Priority;
        Entry.BasePriority = Basic.BasePriority;
        if (Basic.ExitStatus != STATUS_PENDING)
            Entry.Flags |= PSS_THREAD_FLAGS_TERMINATED;
    }

    Status = NtQueryInformationThread(Thread,
                                      ThreadTimes,
                                      &Times,
                                      sizeof(Times),
                                      NULL);
    if (NT_SUCCESS(Status))
    {
        SnapToFileTime(&Entry.CreateTime, &Times.CreateTime);
        SnapToFileTime(&Entry.ExitTime, &Times.ExitTime);
        SnapToFileTime(&Entry.KernelTime, &Times.KernelTime);
        SnapToFileTime(&Entry.UserTime, &Times.UserTime);
    }

    Status = NtQueryInformationThread(Thread,
                                      ThreadQuerySetWin32StartAddress,
                                      &StartAddress,
                                      sizeof(StartAddress),
                                      NULL);
    if (NT_SUCCESS(Status))
        Entry.Win32StartAddress = StartAddress;

    Status = NtQueryInformationThread(Thread,
                                      ThreadSuspendCount,
                                      &SuspendCount,
                                      sizeof(SuspendCount),
                                      NULL);
    HaveSuspendCount = NT_SUCCESS(Status);

    /* Without the thread ID there is no telling whether suspending it would hang us */
    if ((Capture->CaptureFlags & PSS_CAPTURE_THREAD_CONTEXT) && HaveBasic)
    {
        if (!SnapCaptureContext(Capture,
                                Thread,
                                Basic.ClientId.UniqueThread == NtCurrentTeb()->ClientId.UniqueThread,
                                &Entry,
                                &SuspendCount,
                                &HaveSuspendCount))
        {
            return ERROR_NOT_ENOUGH_MEMORY;
        }
    }

    if (HaveSuspendCount)
        Entry.SuspendCount = (WORD)SuspendCount;

    Status = NtQueryInformationThread(Thread,
                                      ThreadNameInformation,
                                      NameInfo,
                                      SNAPSHOT_SCRATCH_SIZE,
                                      NULL);
    if (NT_SUCCESS(Status) && NameInfo->ThreadName.Length)
    {
        if (!SnapAddString(Capture, &NameInfo->ThreadName, &Length, &Offset))
            return ERROR_NOT_ENOUGH_MEMORY;

        Name.ThreadNameSize = Length;
        Name.ThreadName = (PCWSTR)Offset;
    }

    if (!SnapAppend(&Capture->Parts[SnapPartThreads], &Entry, sizeof(Entry)) ||
        !SnapAppend(&Capture->Parts[SnapPartThreadNames], &Name, sizeof(Name)))
    {
        return ERROR_NOT_ENOUGH_MEMORY;
    }

    return ERROR_SUCCESS;
}

static
DWORD
NTAPI
SnapCaptureThreads(
    _Inout_ PSNAPSHOT_CAPTURE Capture)
{
    ACCESS_MASK Access = THREAD_QUERY_INFORMATION;
    HANDLE Thread = NULL;
    HANDLE Next;
    DWORD Error = ERROR_SUCCESS;
    NTSTATUS Status;

    if (Capture->CaptureFlags & PSS_CAPTURE_THREAD_CONTEXT)
        Access |= THREAD_GET_CONTEXT | THREAD_SUSPEND_RESUME;

    for (;;)
    {
        Status = NtGetNextThread(Capture->ProcessHandle, Thread, Access, 0, 0, &Next);

        /* A thread we may not fully open is still listed with what can be read */
        if (Status == STATUS_ACCESS_DENIED)
        {
            Status = NtGetNextThread(Capture->ProcessHandle,
                                     Thread,
                                     THREAD_QUERY_LIMITED_INFORMATION,
                                     0,
                                     0,
                                     &Next);
        }

        if (Thread)
            NtClose(Thread);
        Thread = NULL;

        if (!NT_SUCCESS(Status))
            break;

        Thread = Next;
        Error = SnapCaptureThread(Capture, Thread);
        if (Error != ERROR_SUCCESS)
            break;
    }

    if (Thread)
        NtClose(Thread);

    if (Error != ERROR_SUCCESS)
        return Error;

    if (Status != STATUS_NO_MORE_ENTRIES && !Capture->Parts[SnapPartThreads].Length)
        return RtlNtStatusToDosError(Status);

    Capture->Contents |= SNAPSHOT_HAVE_THREADS;
    return ERROR_SUCCESS;
}

static
DWORD
NTAPI
SnapBuildBlock(
    _In_ PSNAPSHOT_CAPTURE Capture,
    _Out_ PSNAPSHOT_BLOCK *Result)
{
    SIZE_T PartOffset[SnapPartMax];
    PSNAPSHOT_BLOCK Block = NULL;
    SIZE_T RegionSize;
    SIZE_T Size;
    ULONG Part;
    NTSTATUS Status;

    Size = sizeof(SNAPSHOT_BLOCK);
    for (Part = 0; Part < SnapPartMax; Part++)
    {
        PartOffset[Part] = ALIGN_UP_BY(Size, 16);
        Size = PartOffset[Part] + Capture->Parts[Part].Length;
    }

    RegionSize = Size;
    Status = NtAllocateVirtualMemory(NtCurrentProcess(),
                                     (PVOID*)&Block,
                                     0,
                                     &RegionSize,
                                     MEM_RESERVE | MEM_COMMIT,
                                     PAGE_READWRITE);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);

    Block->Signature = SNAPSHOT_SIGNATURE;
    Block->Contents = Capture->Contents;
    Block->Size = Size;
    Block->RegionCount = (ULONG)(Capture->Parts[SnapPartRegions].Length / sizeof(PSS_VA_SPACE_ENTRY));
    Block->HandleCount = (ULONG)(Capture->Parts[SnapPartHandles].Length / sizeof(PSS_HANDLE_ENTRY));
    Block->ThreadCount = (ULONG)(Capture->Parts[SnapPartThreads].Length / sizeof(PSS_THREAD_ENTRY));
    Block->ContextStride = (ULONG)ALIGN_UP_BY(sizeof(CONTEXT), 16);
    if (Capture->CaptureFlags & PSS_CAPTURE_THREAD_CONTEXT)
        Block->ContextLength = (ULONG)sizeof(CONTEXT);
    Block->Process = Capture->Process;
    Block->Performance = Capture->Performance;

    for (Part = 0; Part < SnapPartMax; Part++)
    {
        Block->PartOffset[Part] = PartOffset[Part];
        if (Capture->Parts[Part].Length)
            RtlCopyMemory(SnapPart(Block, Part), Capture->Parts[Part].Data, Capture->Parts[Part].Length);
    }

    *Result = Block;
    return ERROR_SUCCESS;
}

static
DWORD
NTAPI
SnapReleaseBlock(
    _In_ HANDLE ProcessHandle,
    _In_ HPSS SnapshotHandle)
{
    PVOID Base = SnapshotHandle;
    SIZE_T Size = 0;
    ULONG Signature;
    NTSTATUS Status;

    if (ProcessHandle == NtCurrentProcess())
    {
        SnapValidateBlock(SnapshotHandle);
    }
    else
    {
        Status = NtReadVirtualMemory(ProcessHandle,
                                     SnapshotHandle,
                                     &Signature,
                                     sizeof(Signature),
                                     NULL);
        if (!NT_SUCCESS(Status))
            return RtlNtStatusToDosError(Status);

        if (Signature != SNAPSHOT_SIGNATURE)
            return ERROR_INVALID_HANDLE;
    }

    Status = NtFreeVirtualMemory(ProcessHandle, &Base, &Size, MEM_RELEASE);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);

    return ERROR_SUCCESS;
}

_Success_(return == ERROR_SUCCESS)
DWORD
WINAPI
PssCaptureSnapshot(
    _In_ HANDLE ProcessHandle,
    _In_ PSS_CAPTURE_FLAGS CaptureFlags,
    _In_opt_ DWORD ThreadContextFlags,
    _Out_ HPSS *SnapshotHandle)
{
    PSS_PERFORMANCE_COUNTERS Performance;
    SNAPSHOT_CAPTURE Capture;
    SNAPSHOT_TIMER Total;
    SNAPSHOT_TIMER Phase;
    PSNAPSHOT_BLOCK Block = NULL;
    DWORD Error;
    ULONG Part;

    *SnapshotHandle = NULL;

    if (CaptureFlags & ~SNAPSHOT_VALID_FLAGS)
        return ERROR_INVALID_PARAMETER;

    if ((CaptureFlags & PSS_CREATE_BREAKAWAY_OPTIONAL) && !(CaptureFlags & PSS_CREATE_BREAKAWAY))
        return ERROR_INVALID_PARAMETER;

    /* Cloning the address space needs fork support from the kernel */
    if (CaptureFlags & PSS_CAPTURE_VA_CLONE)
        return ERROR_NOT_SUPPORTED;

    RtlZeroMemory(&Capture, sizeof(Capture));
    RtlZeroMemory(&Performance, sizeof(Performance));
    Capture.ProcessHandle = ProcessHandle;
    Capture.CaptureFlags = CaptureFlags;
    Capture.ThreadContextFlags = ThreadContextFlags;
#ifdef CONTEXT_XSTATE
    /* Extended state is not captured, only the base context */
    Capture.ThreadContextFlags &= ~(CONTEXT_XSTATE & ~CONTEXT_CONTROL);
#endif

    Capture.Scratch = RtlAllocateHeap(RtlGetProcessHeap(), 0, SNAPSHOT_SCRATCH_SIZE);
    if (!Capture.Scratch)
        return ERROR_NOT_ENOUGH_MEMORY;

    SnapTimerStart(&Total);

    Error = SnapCaptureProcess(&Capture);

    if (Error == ERROR_SUCCESS && (CaptureFlags & PSS_CAPTURE_VA_SPACE))
    {
        SnapTimerStart(&Phase);
        Error = SnapCaptureVaSpace(&Capture);
        SnapTimerStop(&Phase, &Performance.VaSpaceCycleCount, &Performance.VaSpaceWallClockPeriod);
    }

    if (Error == ERROR_SUCCESS && (CaptureFlags & PSS_CAPTURE_HANDLES))
    {
        SnapTimerStart(&Phase);
        Error = SnapCaptureHandles(&Capture);
        SnapTimerStop(&Phase, &Performance.HandlesCycleCount, &Performance.HandlesWallClockPeriod);
    }

    if (Error == ERROR_SUCCESS && (CaptureFlags & PSS_CAPTURE_THREADS))
    {
        SnapTimerStart(&Phase);
        Error = SnapCaptureThreads(&Capture);
        SnapTimerStop(&Phase, &Performance.ThreadsCycleCount, &Performance.ThreadsWallClockPeriod);
    }

    SnapTimerStop(&Total, &Performance.TotalCycleCount, &Performance.TotalWallClockPeriod);
    if (CaptureFlags & PSS_CREATE_MEASURE_PERFORMANCE)
        Capture.Performance = Performance;

    if (Error == ERROR_SUCCESS)
        Error = SnapBuildBlock(&Capture, &Block);

    if (Error == ERROR_SUCCESS)
        *SnapshotHandle = (HPSS)Block;

    for (Part = 0; Part < SnapPartMax; Part++)
    {
        if (Capture.Parts[Part].Data)
            RtlFreeHeap(RtlGetProcessHeap(), 0, Capture.Parts[Part].Data);
    }
    RtlFreeHeap(RtlGetProcessHeap(), 0, Capture.Scratch);

    return Error;
}

_Success_(return == ERROR_SUCCESS)
DWORD
WINAPI
PssDuplicateSnapshot(
    _In_ HANDLE SourceProcessHandle,
    _In_ HPSS SnapshotHandle,
    _In_ HANDLE TargetProcessHandle,
    _Out_ HPSS *TargetSnapshotHandle,
    _In_opt_ PSS_DUPLICATE_FLAGS Flags)
{
    PSNAPSHOT_BLOCK Source = NULL;
    PSNAPSHOT_BLOCK Copy = NULL;
    SNAPSHOT_BLOCK Header;
    PVOID Target = NULL;
    SIZE_T RegionSize;
    SIZE_T Size;
    DWORD Error = ERROR_SUCCESS;
    NTSTATUS Status;

    *TargetSnapshotHandle = NULL;

    if (!SnapshotHandle)
        return ERROR_INVALID_HANDLE;

    if (!SnapHasAccess(SourceProcessHandle, PROCESS_DUP_HANDLE) ||
        !SnapHasAccess(TargetProcessHandle, PROCESS_DUP_HANDLE))
    {
        return ERROR_ACCESS_DENIED;
    }

    if (SourceProcessHandle == NtCurrentProcess())
    {
        Source = SnapValidateBlock(SnapshotHandle);
        Size = Source->Size;
    }
    else
    {
        Status = NtReadVirtualMemory(SourceProcessHandle,
                                     SnapshotHandle,
                                     &Header,
                                     sizeof(Header),
                                     NULL);
        if (!NT_SUCCESS(Status))
            return RtlNtStatusToDosError(Status);

        if (Header.Signature != SNAPSHOT_SIGNATURE || Header.Size < sizeof(Header))
            return ERROR_INVALID_HANDLE;

        Size = Header.Size;
        Copy = RtlAllocateHeap(RtlGetProcessHeap(), 0, Size);
        if (!Copy)
            return ERROR_NOT_ENOUGH_MEMORY;

        Status = NtReadVirtualMemory(SourceProcessHandle, SnapshotHandle, Copy, Size, NULL);
        if (!NT_SUCCESS(Status))
        {
            Error = RtlNtStatusToDosError(Status);
            goto Cleanup;
        }
        Source = Copy;
    }

    RegionSize = Size;
    Status = NtAllocateVirtualMemory(TargetProcessHandle,
                                     &Target,
                                     0,
                                     &RegionSize,
                                     MEM_RESERVE | MEM_COMMIT,
                                     PAGE_READWRITE);
    if (!NT_SUCCESS(Status))
    {
        Error = RtlNtStatusToDosError(Status);
        goto Cleanup;
    }

    Status = NtWriteVirtualMemory(TargetProcessHandle, Target, Source, Size, NULL);
    if (!NT_SUCCESS(Status))
    {
        RegionSize = 0;
        NtFreeVirtualMemory(TargetProcessHandle, &Target, &RegionSize, MEM_RELEASE);
        Error = RtlNtStatusToDosError(Status);
        goto Cleanup;
    }

    /* Windows reports success even when the source cannot be released */
    if (Flags & PSS_DUPLICATE_CLOSE_SOURCE)
        SnapReleaseBlock(SourceProcessHandle, SnapshotHandle);

    *TargetSnapshotHandle = (HPSS)Target;

Cleanup:
    if (Copy)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Copy);

    return Error;
}

_Success_(return == ERROR_SUCCESS)
DWORD
WINAPI
PssFreeSnapshot(
    _In_ HANDLE ProcessHandle,
    _In_ HPSS SnapshotHandle)
{
    if (!SnapshotHandle)
        return ERROR_INVALID_HANDLE;

    return SnapReleaseBlock(ProcessHandle, SnapshotHandle);
}

_Success_(return == ERROR_SUCCESS)
DWORD
WINAPI
PssQuerySnapshot(
    _In_ HPSS SnapshotHandle,
    _In_ PSS_QUERY_INFORMATION_CLASS InformationClass,
    _Out_writes_bytes_(BufferLength) void *Buffer,
    _In_ DWORD BufferLength)
{
    PSNAPSHOT_BLOCK Block;

    if (!SnapshotHandle)
        return ERROR_INVALID_HANDLE;

    Block = SnapValidateBlock(SnapshotHandle);

    if ((ULONG)InformationClass >= RTL_NUMBER_OF(SnapQueryLength))
        return ERROR_INVALID_PARAMETER;

    if (BufferLength != SnapQueryLength[InformationClass])
        return ERROR_BAD_LENGTH;

    switch (InformationClass)
    {
        case PSS_QUERY_PROCESS_INFORMATION:
            RtlCopyMemory(Buffer, &Block->Process, sizeof(Block->Process));
            return ERROR_SUCCESS;

        case PSS_QUERY_VA_SPACE_INFORMATION:
            if (!(Block->Contents & SNAPSHOT_HAVE_VA_SPACE))
                return ERROR_NOT_FOUND;
            ((PSS_VA_SPACE_INFORMATION*)Buffer)->RegionCount = Block->RegionCount;
            return ERROR_SUCCESS;

        case PSS_QUERY_HANDLE_INFORMATION:
            if (!(Block->Contents & SNAPSHOT_HAVE_HANDLES))
                return ERROR_NOT_FOUND;
            ((PSS_HANDLE_INFORMATION*)Buffer)->HandlesCaptured = Block->HandleCount;
            return ERROR_SUCCESS;

        case PSS_QUERY_THREAD_INFORMATION:
            if (!(Block->Contents & SNAPSHOT_HAVE_THREADS))
                return ERROR_NOT_FOUND;
            ((PSS_THREAD_INFORMATION*)Buffer)->ThreadsCaptured = Block->ThreadCount;
            ((PSS_THREAD_INFORMATION*)Buffer)->ContextLength = Block->ContextLength;
            return ERROR_SUCCESS;

        case PSS_QUERY_PERFORMANCE_COUNTERS:
            RtlCopyMemory(Buffer, &Block->Performance, sizeof(Block->Performance));
            return ERROR_SUCCESS;

        /* VA clones, auxiliary pages and handle traces are never captured */
        default:
            return ERROR_NOT_FOUND;
    }
}

_Success_(return == ERROR_SUCCESS)
DWORD
WINAPI
PssWalkSnapshot(
    _In_ HPSS SnapshotHandle,
    _In_ PSS_WALK_INFORMATION_CLASS InformationClass,
    _In_ HPSSWALK WalkMarkerHandle,
    _Out_writes_bytes_opt_(BufferLength) void *Buffer,
    _In_ DWORD BufferLength)
{
    PSNAPSHOT_WALK_MARKER Marker = (PSNAPSHOT_WALK_MARKER)WalkMarkerHandle;
    PSNAPSHOT_BLOCK Block;
    ULONG Count;
    ULONG Index;

    if (!SnapshotHandle)
        return ERROR_INVALID_HANDLE;

    Block = SnapValidateBlock(SnapshotHandle);

    if ((ULONG)InformationClass >= RTL_NUMBER_OF(SnapWalkLength))
        return ERROR_INVALID_PARAMETER;

    /* Windows skips the length check when no buffer is given */
    if (Buffer && BufferLength != SnapWalkLength[InformationClass])
        return ERROR_BAD_LENGTH;

    switch (InformationClass)
    {
        case PSS_WALK_VA_SPACE:
            if (!(Block->Contents & SNAPSHOT_HAVE_VA_SPACE))
                return ERROR_NOT_FOUND;
            Count = Block->RegionCount;
            break;

        case PSS_WALK_HANDLES:
            if (!(Block->Contents & SNAPSHOT_HAVE_HANDLES))
                return ERROR_NOT_FOUND;
            Count = Block->HandleCount;
            break;

        case PSS_WALK_THREADS:
        case PSS_WALK_THREAD_NAME:
            if (!(Block->Contents & SNAPSHOT_HAVE_THREADS))
                return ERROR_NOT_FOUND;
            Count = Block->ThreadCount;
            break;

        default:
            return ERROR_NOT_FOUND;
    }

    /* Like Windows, the walk only rejects a missing marker */
    if (!Marker)
        return ERROR_INVALID_HANDLE;

    if (Marker->Position >= Count)
        return ERROR_NO_MORE_ITEMS;

    Index = (ULONG)Marker->Position;

    switch (InformationClass)
    {
        case PSS_WALK_VA_SPACE:
        {
            PSS_VA_SPACE_ENTRY *Entry = Buffer;

            *Entry = ((PSS_VA_SPACE_ENTRY*)SnapPart(Block, SnapPartRegions))[Index];
            Entry->MappedFileName = SnapString(Block, Entry->MappedFileNameLength, Entry->MappedFileName);
            break;
        }

        case PSS_WALK_HANDLES:
        {
            PSS_HANDLE_ENTRY *Entry = Buffer;

            *Entry = ((PSS_HANDLE_ENTRY*)SnapPart(Block, SnapPartHandles))[Index];
            Entry->TypeName = SnapString(Block, Entry->TypeNameLength, Entry->TypeName);
            Entry->ObjectName = SnapString(Block, Entry->ObjectNameLength, Entry->ObjectName);
            break;
        }

        case PSS_WALK_THREADS:
        {
            PSS_THREAD_ENTRY *Entry = Buffer;

            *Entry = ((PSS_THREAD_ENTRY*)SnapPart(Block, SnapPartThreads))[Index];
            if (Entry->SizeOfContextRecord)
            {
                Entry->ContextRecord = (PCONTEXT)((PUCHAR)SnapPart(Block, SnapPartContexts) +
                                                  (ULONG_PTR)Entry->ContextRecord * Block->ContextStride);
            }
            else
            {
                Entry->ContextRecord = NULL;
            }
            break;
        }

        default:
        {
            PSS_THREAD_NAME *Entry = Buffer;

            *Entry = ((PSS_THREAD_NAME*)SnapPart(Block, SnapPartThreadNames))[Index];
            Entry->ThreadName = SnapString(Block, Entry->ThreadNameSize, Entry->ThreadName);
            break;
        }
    }

    Marker->Position++;
    return ERROR_SUCCESS;
}

_Success_(return == ERROR_SUCCESS)
DWORD
WINAPI
PssWalkMarkerCreate(
    _In_opt_ PSS_ALLOCATOR const *Allocator,
    _Out_ HPSSWALK *WalkMarkerHandle)
{
    PSNAPSHOT_WALK_MARKER Marker;

    if (!Allocator)
        Allocator = &SnapDefaultAllocator;

    *WalkMarkerHandle = NULL;

    Marker = Allocator->AllocRoutine(Allocator->Context, sizeof(*Marker));
    if (!Marker)
        return ERROR_NOT_ENOUGH_MEMORY;

    Marker->Signature = WALK_MARKER_SIGNATURE;
    Marker->Position = 0;
    Marker->Allocator = *Allocator;

    *WalkMarkerHandle = (HPSSWALK)Marker;
    return ERROR_SUCCESS;
}

_Success_(return == ERROR_SUCCESS)
DWORD
WINAPI
PssWalkMarkerFree(
    _In_ HPSSWALK WalkMarkerHandle)
{
    PSNAPSHOT_WALK_MARKER Marker;
    PSS_ALLOCATOR Allocator;

    if (!WalkMarkerHandle)
        return ERROR_INVALID_HANDLE;

    Marker = SnapValidateMarker(WalkMarkerHandle);
    Allocator = Marker->Allocator;
    Marker->Signature = 0;

    Allocator.FreeRoutine(Allocator.Context, Marker);
    return ERROR_SUCCESS;
}

_Success_(return == ERROR_SUCCESS)
DWORD
WINAPI
PssWalkMarkerGetPosition(
    _In_ HPSSWALK WalkMarkerHandle,
    _Out_ ULONG_PTR *Position)
{
    if (!WalkMarkerHandle)
        return ERROR_INVALID_HANDLE;

    *Position = SnapValidateMarker(WalkMarkerHandle)->Position;
    return ERROR_SUCCESS;
}

_Success_(return == ERROR_SUCCESS)
DWORD
WINAPI
PssWalkMarkerSetPosition(
    _In_ HPSSWALK WalkMarkerHandle,
    _In_ ULONG_PTR Position)
{
    if (!WalkMarkerHandle)
        return ERROR_INVALID_HANDLE;

    SnapValidateMarker(WalkMarkerHandle)->Position = Position;
    return ERROR_SUCCESS;
}

_Success_(return == ERROR_SUCCESS)
DWORD
WINAPI
PssWalkMarkerSeekToBeginning(
    _In_ HPSSWALK WalkMarkerHandle)
{
    if (!WalkMarkerHandle)
        return ERROR_INVALID_HANDLE;

    SnapValidateMarker(WalkMarkerHandle)->Position = 0;
    return ERROR_SUCCESS;
}
