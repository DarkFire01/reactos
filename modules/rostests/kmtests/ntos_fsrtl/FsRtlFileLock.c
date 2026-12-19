/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later
 * PURPOSE:     Byte range locks on multiple opens of a file
 */

#include <kmt_test.h>

typedef struct _LOCK_TEST
{
    FILE_LOCK Lock;
    KEVENT Start;
    FILE_OBJECT Files[4];
    LONG Failures;
} LOCK_TEST, *PLOCK_TEST;

typedef struct _LOCK_THREAD
{
    PLOCK_TEST Test;
    ULONG Index;
} LOCK_THREAD, *PLOCK_THREAD;

static
NTSTATUS
NTAPI
AcquireRange(
    _Inout_ PFILE_LOCK Lock,
    _In_ PFILE_OBJECT File,
    _In_ LARGE_INTEGER Start,
    _In_ LARGE_INTEGER Length,
    _In_ ULONG Key,
    _In_ BOOLEAN Exclusive)
{
    IO_STATUS_BLOCK IoStatus;

    if (!FsRtlFastLock(Lock, File, &Start, &Length, PsGetCurrentProcess(), Key,
                       TRUE, Exclusive, &IoStatus, NULL, FALSE))
    {
        return STATUS_UNSUCCESSFUL;
    }
    return IoStatus.Status;
}

static
VOID
NTAPI
ExerciseLocks(
    _In_ PVOID Context)
{
    PLOCK_THREAD Worker = Context;
    PLOCK_TEST Test = Worker->Test;
    PFILE_LOCK Lock = &Test->Lock;
    PFILE_OBJECT File = &Test->Files[Worker->Index];
    PEPROCESS Process = PsGetCurrentProcess();
    LARGE_INTEGER Shared, Exclusive, Length;
    ULONG i;

    Shared.QuadPart = 0x80;
    Exclusive.QuadPart = 0x100 + Worker->Index;
    Length.QuadPart = 1;
    KeWaitForSingleObject(&Test->Start, Executive, KernelMode, FALSE, NULL);
    for (i = 0; i < 1000; i++)
    {
        if (AcquireRange(Lock, File, Shared, Length, 0, FALSE) != STATUS_SUCCESS ||
            AcquireRange(Lock, File, Exclusive, Length, 0, TRUE) != STATUS_SUCCESS ||
            !FsRtlFastCheckLockForRead(Lock, &Shared, &Length, 0, File, Process) ||
            FsRtlFastCheckLockForWrite(Lock, &Shared, &Length, 0, File, Process) ||
            !FsRtlFastCheckLockForWrite(Lock, &Exclusive, &Length, 0, File, Process) ||
            FsRtlFastCheckLockForRead(Lock, &Exclusive, &Length, 1, File, Process) ||
            FsRtlFastUnlockAll(Lock, File, Process, NULL) != STATUS_SUCCESS)
        {
            InterlockedIncrement(&Test->Failures);
            break;
        }
    }
}

typedef struct _LOCK_COMPLETION
{
    NTSTATUS Status;
    ULONG Count;
} LOCK_COMPLETION, *PLOCK_COMPLETION;

static
NTSTATUS
NTAPI
CompleteLock(
    _In_ PVOID Context,
    _In_ PIRP Irp)
{
    PLOCK_COMPLETION Completion = Context;

    Completion->Status = Irp->IoStatus.Status;
    Completion->Count++;
    return Completion->Status;
}

static
VOID
NTAPI
TestLockWaiters(
    _In_ PFILE_OBJECT Blocker)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\Null");
    PFILE_OBJECT File;
    PDEVICE_OBJECT Device;
    PEPROCESS Process = PsGetCurrentProcess();
    PIRP Irp;
    PIO_STACK_LOCATION Stack;
    LOCK_COMPLETION Completion;
    LARGE_INTEGER Start, Length;
    FILE_LOCK Lock;
    NTSTATUS Status;
    ULONG i;

    Status = IoGetDeviceObjectPointer(&Name, FILE_READ_ATTRIBUTES, &File, &Device);
    if (skip(NT_SUCCESS(Status), "Cannot open null device, status %lx\n", Status))
        return;

    Start.QuadPart = 0x80;
    Length.QuadPart = 1;
    FsRtlInitializeFileLock(&Lock, CompleteLock, NULL);
    for (i = 0; i < 3; i++)
    {
        Irp = IoAllocateIrp(1, FALSE);
        if (skip(Irp != NULL, "Unable to allocate a lock request\n"))
            break;
        IoSetNextIrpStackLocation(Irp);
        Irp->Tail.Overlay.Thread = PsGetCurrentThread();
        Stack = IoGetCurrentIrpStackLocation(Irp);
        Stack->FileObject = File;
        Stack->MajorFunction = IRP_MJ_LOCK_CONTROL;
        Stack->MinorFunction = IRP_MN_LOCK;
        Stack->Flags = SL_EXCLUSIVE_LOCK;
        Stack->Parameters.LockControl.Length = &Length;
        Stack->Parameters.LockControl.ByteOffset = Start;
        Stack->Parameters.LockControl.Key = 2;
        Completion.Count = 0;
        Completion.Status = STATUS_PENDING;
        ok_eq_hex(AcquireRange(&Lock, Blocker, Start, Length, 1, TRUE), STATUS_SUCCESS);
        Status = FsRtlProcessFileLock(&Lock, Irp, &Completion);
        ok_eq_hex(Status, STATUS_PENDING);
        ok_eq_ulong(Completion.Count, 0);
        if (i == 1)
            IoCancelIrp(Irp);
        if (i == 2)
            ok_eq_hex(FsRtlFastUnlockAllByKey(&Lock, File, Process, 2, NULL), STATUS_SUCCESS);
        ok_eq_hex(FsRtlFastUnlockAll(&Lock, Blocker, Process, NULL), STATUS_SUCCESS);
        ok_eq_ulong(Completion.Count, 1);
        if (i == 0)
        {
            ok_eq_hex(Completion.Status, STATUS_SUCCESS);
            ok_eq_hex(FsRtlFastUnlockSingle(&Lock, File, &Start, &Length, Process, 2, NULL, FALSE),
                      STATUS_SUCCESS);
        }
        else
        {
            ok_eq_hex(Completion.Status, i == 1 ? STATUS_CANCELLED : STATUS_RANGE_NOT_LOCKED);
        }
        if (Completion.Count == 0)
            IoCancelIrp(Irp);
        IoFreeIrp(Irp);
    }
    FsRtlUninitializeFileLock(&Lock);
    ObDereferenceObject(File);
}

START_TEST(FsRtlFileLock)
{
    LOCK_TEST Test = {0};
    LOCK_THREAD Workers[RTL_NUMBER_OF(Test.Files)];
    PKTHREAD Threads[RTL_NUMBER_OF(Test.Files)];
    PFILE_LOCK Lock = &Test.Lock;
    PFILE_OBJECT First = &Test.Files[0], Second = &Test.Files[1];
    PEPROCESS Process = PsGetCurrentProcess();
    PFILE_LOCK_INFO Entry;
    LARGE_INTEGER Start, Length, Other, Span;
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(Test.Files); i++)
    {
        Test.Files[i].Type = IO_TYPE_FILE;
        Test.Files[i].Size = sizeof(Test.Files[i]);
    }

    FsRtlInitializeFileLock(Lock, NULL, NULL);
    KeInitializeEvent(&Test.Start, NotificationEvent, FALSE);
    for (i = 0; i < RTL_NUMBER_OF(Workers); i++)
    {
        Workers[i].Test = &Test;
        Workers[i].Index = i;
        Threads[i] = KmtStartThread(ExerciseLocks, &Workers[i]);
    }
    KeSetEvent(&Test.Start, IO_NO_INCREMENT, FALSE);
    for (i = 0; i < RTL_NUMBER_OF(Workers); i++)
        KmtFinishThread(Threads[i], NULL);
    ok_eq_long(Test.Failures, 0);
    ok(!FsRtlAreThereCurrentFileLocks(Lock), "Locks leaked after concurrent cleanup\n");

    Start.QuadPart = 128;
    Length.QuadPart = 4;
    Other.QuadPart = 132;
    Span.QuadPart = 8;
    ok_eq_hex(AcquireRange(Lock, First, Start, Length, 1, TRUE), STATUS_SUCCESS);
    ok_eq_hex(AcquireRange(Lock, Second, Start, Length, 1, TRUE), STATUS_LOCK_NOT_GRANTED);
    ok_eq_hex(AcquireRange(Lock, Second, Other, Length, 1, TRUE), STATUS_SUCCESS);
    ok(!FsRtlFastCheckLockForRead(Lock, &Start, &Span, 1, First, Process), "Read spans another owner\n");
    ok_eq_hex(FsRtlFastUnlockSingle(Lock, Second, &Start, &Length, Process, 1, NULL, FALSE),
              STATUS_RANGE_NOT_LOCKED);
    ok_eq_hex(FsRtlFastUnlockAll(Lock, First, Process, NULL), STATUS_SUCCESS);
    Entry = FsRtlGetNextFileLock(Lock, TRUE);
    if (ok(Entry != NULL, "Second open lost its lock\n"))
    {
        ok_eq_pointer(Entry->FileObject, Second);
        ok_eq_longlong(Entry->Length.QuadPart, 4);
        ok_eq_longlong(Entry->EndingByte.QuadPart, 135);
    }
    ok_eq_pointer(FsRtlGetNextFileLock(Lock, FALSE), NULL);
    ok_eq_hex(FsRtlFastUnlockAll(Lock, Second, Process, NULL), STATUS_SUCCESS);

    ok_eq_hex(AcquireRange(Lock, First, Start, Span, 1, FALSE), STATUS_SUCCESS);
    ok_eq_hex(AcquireRange(Lock, First, Other, Length, 2, FALSE), STATUS_SUCCESS);
    ok_eq_hex(AcquireRange(Lock, Second, Start, Length, 1, FALSE), STATUS_SUCCESS);
    ok_eq_hex(FsRtlFastUnlockAllByKey(Lock, First, Process, 1, NULL), STATUS_SUCCESS);
    ok(!FsRtlFastCheckLockForWrite(Lock, &Start, &Length, 1, First, Process), "Lost other open\n");
    ok(!FsRtlFastCheckLockForWrite(Lock, &Other, &Length, 2, First, Process), "Lost other key\n");
    ok_eq_hex(FsRtlFastUnlockAll(Lock, Second, Process, NULL), STATUS_SUCCESS);
    ok(FsRtlFastCheckLockForWrite(Lock, &Start, &Length, 1, First, Process), "Stale shared lock\n");
    ok_eq_hex(FsRtlFastUnlockSingle(Lock, First, &Other, &Length, Process, 2, NULL, FALSE), STATUS_SUCCESS);
    ok(!FsRtlAreThereCurrentFileLocks(Lock), "File still has locks\n");
    FsRtlUninitializeFileLock(Lock);
    TestLockWaiters(First);
}
