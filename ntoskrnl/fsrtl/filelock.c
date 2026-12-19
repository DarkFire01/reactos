/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            ntoskrnl/fsrtl/filelock.c
 * PURPOSE:         File Locking implementation for File System Drivers
 * PROGRAMMERS:     Alex Ionescu (alex.ionescu@reactos.org)
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* GLOBALS *******************************************************************/

PAGED_LOOKASIDE_LIST FsRtlFileLockLookasideList;

typedef struct _LOCK_RANGE
{
    union
    {
        RTL_SPLAY_LINKS Links;
        LIST_ENTRY RemovedEntry;
    };
    FILE_LOCK_INFO Lock;
} LOCK_RANGE, *PLOCK_RANGE;

typedef struct _LOCK_INFORMATION
{
    FAST_MUTEX Mutex;
    PRTL_SPLAY_LINKS Exclusive;
    PRTL_SPLAY_LINKS Other;
    IO_CSQ Csq;
    KSPIN_LOCK CsqLock;
    LIST_ENTRY CsqList;
    PCOMPLETE_LOCK_IRP_ROUTINE Complete;
    volatile LONG Generation;
} LOCK_INFORMATION, *PLOCK_INFORMATION;

typedef struct _LOCK_OWNER
{
    PFILE_OBJECT FileObject;
    PEPROCESS Process;
    ULONG Key;
    BOOLEAN MatchKey;
} LOCK_OWNER, *PLOCK_OWNER;

static
NTSTATUS
NTAPI
LockCompleteIrp(
    _In_opt_ PCOMPLETE_LOCK_IRP_ROUTINE Complete,
    _In_opt_ PVOID Context,
    _Inout_ PIRP Irp,
    _In_ NTSTATUS Status)
{
    Irp->IoStatus.Information = 0;
    Irp->IoStatus.Status = Status;
    if (Complete)
        return Complete(Context, Irp);

    FsRtlCompleteRequest(Irp, Status);
    return Status;
}

static
NTSTATUS
NTAPI
LockInsertIrpEx(
    _In_ PIO_CSQ Csq,
    _Inout_ PIRP Irp,
    _In_opt_ PVOID InsertContext)
{
    PLOCK_INFORMATION Info = CONTAINING_RECORD(Csq, LOCK_INFORMATION, Csq);

    /* An unlock between the conflict check and insertion requires a new check. */
    if (Irp->IoStatus.Information != (ULONG)Info->Generation)
        return STATUS_RETRY;

    InsertTailList(&Info->CsqList, &Irp->Tail.Overlay.ListEntry);
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
LockRemoveIrp(
    _In_ PIO_CSQ Csq,
    _Inout_ PIRP Irp)
{
    RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
}

static
PIRP
NTAPI
LockPeekNextIrp(
    _In_ PIO_CSQ Csq,
    _In_opt_ PIRP Irp,
    _In_opt_ PVOID PeekContext)
{
    PLOCK_INFORMATION Info = CONTAINING_RECORD(Csq, LOCK_INFORMATION, Csq);
    PLOCK_OWNER Owner = PeekContext;
    PLIST_ENTRY Link;
    PIO_STACK_LOCATION Stack;

    Link = Irp ? Irp->Tail.Overlay.ListEntry.Flink : Info->CsqList.Flink;
    for (; Link != &Info->CsqList; Link = Link->Flink)
    {
        Irp = CONTAINING_RECORD(Link, IRP, Tail.Overlay.ListEntry);
        if (!Owner)
            return Irp;

        if (!Owner->FileObject)
        {
            if (Irp->IoStatus.Information != (ULONG)Info->Generation)
                return Irp;
            continue;
        }

        Stack = IoGetCurrentIrpStackLocation(Irp);
        if (Stack->FileObject == Owner->FileObject &&
            IoGetRequestorProcess(Irp) == Owner->Process &&
            (!Owner->MatchKey || Stack->Parameters.LockControl.Key == Owner->Key))
        {
            return Irp;
        }
    }
    return NULL;
}

static
VOID
NTAPI
LockAcquireQueueLock(
    _In_ PIO_CSQ Csq,
    _Out_ PKIRQL Irql)
{
    PLOCK_INFORMATION Info = CONTAINING_RECORD(Csq, LOCK_INFORMATION, Csq);
    KeAcquireSpinLock(&Info->CsqLock, Irql);
}

static
VOID
NTAPI
LockReleaseQueueLock(
    _In_ PIO_CSQ Csq,
    _In_ KIRQL Irql)
{
    PLOCK_INFORMATION Info = CONTAINING_RECORD(Csq, LOCK_INFORMATION, Csq);
    KeReleaseSpinLock(&Info->CsqLock, Irql);
}

static
VOID
NTAPI
LockCompleteCanceledIrp(
    _In_ PIO_CSQ Csq,
    _Inout_ PIRP Irp)
{
    PLOCK_INFORMATION Info = CONTAINING_RECORD(Csq, LOCK_INFORMATION, Csq);
    LockCompleteIrp(Info->Complete, Irp->Tail.Overlay.DriverContext[0], Irp, STATUS_CANCELLED);
}

static
PLOCK_INFORMATION
NTAPI
LockInitializeTable(
    _Inout_ PFILE_LOCK FileLock)
{
    PLOCK_INFORMATION Info, Existing;

    Info = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Info), TAG_FLOCK);
    if (!Info)
        return NULL;

    RtlZeroMemory(Info, sizeof(*Info));
    ExInitializeFastMutex(&Info->Mutex);
    Info->Complete = FileLock->CompleteLockIrpRoutine;
    KeInitializeSpinLock(&Info->CsqLock);
    InitializeListHead(&Info->CsqList);
    IoCsqInitializeEx(&Info->Csq,
                      LockInsertIrpEx,
                      LockRemoveIrp,
                      LockPeekNextIrp,
                      LockAcquireQueueLock,
                      LockReleaseQueueLock,
                      LockCompleteCanceledIrp);

    Existing = InterlockedCompareExchangePointer(&FileLock->LockInformation, Info, NULL);
    if (!Existing)
        return Info;

    ExFreePoolWithTag(Info, TAG_FLOCK);
    return Existing;
}

static
BOOLEAN
NTAPI
LockSetRange(
    _Out_ PFILE_LOCK_INFO Lock,
    _In_ PFILE_OBJECT FileObject,
    _In_ PLARGE_INTEGER Offset,
    _In_ PLARGE_INTEGER Length,
    _In_ PVOID Process,
    _In_ ULONG Key,
    _In_ BOOLEAN Exclusive)
{
    ULONGLONG Start = Offset->QuadPart;
    ULONGLONG End = Start + Length->QuadPart - 1;

    Lock->StartingByte = *Offset;
    Lock->Length = *Length;
    Lock->EndingByte.QuadPart = End;
    Lock->FileObject = FileObject;
    Lock->ProcessId = Process;
    Lock->Key = Key;
    Lock->ExclusiveLock = !!Exclusive;
    return !Length->QuadPart || End >= Start;
}

static
PRTL_SPLAY_LINKS *
NTAPI
LockRoot(
    _In_ PLOCK_INFORMATION Info,
    _In_ PFILE_LOCK_INFO Lock)
{
    if (Lock->ExclusiveLock && Lock->Length.QuadPart)
        return &Info->Exclusive;
    return &Info->Other;
}

static
PLOCK_RANGE
NTAPI
LockNode(
    _In_opt_ PRTL_SPLAY_LINKS Links)
{
    return Links ? CONTAINING_RECORD(Links, LOCK_RANGE, Links) : NULL;
}

static
PLOCK_RANGE
NTAPI
LockFirst(
    _In_opt_ PRTL_SPLAY_LINKS Root)
{
    if (!Root)
        return NULL;

    while (RtlLeftChild(Root))
        Root = RtlLeftChild(Root);
    return LockNode(Root);
}

static
PLOCK_RANGE
NTAPI
LockNext(
    _In_ PLOCK_RANGE Range)
{
    return LockNode(RtlRealSuccessor(&Range->Links));
}

static
NTSTATUS
NTAPI
LockInsertRange(
    _Inout_ PLOCK_INFORMATION Info,
    _In_ PFILE_LOCK_INFO Lock)
{
    PRTL_SPLAY_LINKS *Root = LockRoot(Info, Lock);
    PRTL_SPLAY_LINKS Parent = *Root;
    PLOCK_RANGE Range;

    Range = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Range), TAG_RANGE);
    if (!Range)
        return STATUS_INSUFFICIENT_RESOURCES;

    Range->Lock = *Lock;
    RtlInitializeSplayLinks(&Range->Links);
    while (Parent)
    {
        if ((ULONGLONG)Lock->StartingByte.QuadPart <
            (ULONGLONG)LockNode(Parent)->Lock.StartingByte.QuadPart)
        {
            if (!RtlLeftChild(Parent))
            {
                RtlInsertAsLeftChild(Parent, &Range->Links);
                break;
            }
            Parent = RtlLeftChild(Parent);
        }
        else
        {
            if (!RtlRightChild(Parent))
            {
                RtlInsertAsRightChild(Parent, &Range->Links);
                break;
            }
            Parent = RtlRightChild(Parent);
        }
    }

    *Root = RtlSplay(&Range->Links);
    return STATUS_SUCCESS;
}

/* Nonempty exclusive ranges cannot overlap and are also ordered by end. */
static
PLOCK_RANGE
NTAPI
LockFindExclusive(
    _Inout_ PLOCK_INFORMATION Info,
    _In_ ULONGLONG Offset)
{
    PRTL_SPLAY_LINKS Link = Info->Exclusive;
    PRTL_SPLAY_LINKS First = NULL;

    while (Link)
    {
        if ((ULONGLONG)LockNode(Link)->Lock.EndingByte.QuadPart < Offset)
            Link = RtlRightChild(Link);
        else
        {
            First = Link;
            Link = RtlLeftChild(Link);
        }
    }

    if (First)
        Info->Exclusive = RtlSplay(First);
    return LockNode(First);
}

static
BOOLEAN
NTAPI
LockAllowsAccess(
    _Inout_ PLOCK_INFORMATION Info,
    _In_ PFILE_LOCK_INFO Request,
    _In_ BOOLEAN Acquiring)
{
    ULONGLONG Start = Request->StartingByte.QuadPart;
    ULONGLONG End = Request->EndingByte.QuadPart;
    PLOCK_RANGE Range;
    PFILE_LOCK_INFO Held;

    for (Range = LockFindExclusive(Info, Start);
         Range && (ULONGLONG)Range->Lock.StartingByte.QuadPart <= End;
         Range = LockNext(Range))
    {
        Held = &Range->Lock;
        if ((Acquiring && Request->ExclusiveLock) ||
            Held->FileObject != Request->FileObject ||
            Held->ProcessId != Request->ProcessId ||
            Held->Key != Request->Key)
        {
            return FALSE;
        }
    }

    for (Range = LockFirst(Info->Other);
         Range && (ULONGLONG)Range->Lock.StartingByte.QuadPart <= End;
         Range = LockNext(Range))
    {
        Held = &Range->Lock;
        if ((ULONGLONG)Held->EndingByte.QuadPart < Start ||
            (!Held->Length.QuadPart && !Request->Length.QuadPart))
        {
            continue;
        }

        if (!Held->ExclusiveLock)
        {
            if (Request->ExclusiveLock)
                return FALSE;
        }
        else if ((Acquiring && Request->ExclusiveLock) ||
                 Held->FileObject != Request->FileObject ||
                 Held->ProcessId != Request->ProcessId ||
                 Held->Key != Request->Key)
        {
            return FALSE;
        }
    }
    return TRUE;
}

static
PLOCK_RANGE
NTAPI
LockEnumerate(
    _In_ PLOCK_INFORMATION Info,
    _In_opt_ PLOCK_RANGE Previous)
{
    PLOCK_RANGE Next;

    if (!Previous)
        Next = LockFirst(Info->Exclusive);
    else
    {
        Next = LockNext(Previous);
        if (!Next && LockRoot(Info, &Previous->Lock) == &Info->Other)
            return NULL;
    }
    return Next ? Next : LockFirst(Info->Other);
}

PFILE_LOCK_INFO
NTAPI
FsRtlGetNextFileLock(
    _In_ PFILE_LOCK FileLock,
    _In_ BOOLEAN Restart)
{
    PLOCK_INFORMATION Info = ReadPointerAcquire(&FileLock->LockInformation);
    PLOCK_RANGE Range;
    PFILE_LOCK_INFO Result = NULL;

    if (!Info)
        return NULL;

    ExAcquireFastMutex(&Info->Mutex);
    Range = Restart ? LockEnumerate(Info, NULL) : FileLock->LastReturnedLock;
    if (Range)
    {
        FileLock->LastReturnedLockInfo = Range->Lock;
        FileLock->LastReturnedLock = LockEnumerate(Info, Range);
        Result = &FileLock->LastReturnedLockInfo;
    }
    ExReleaseFastMutex(&Info->Mutex);
    return Result;
}

static
VOID
NTAPI
LockRetryWaiters(
    _Inout_ PFILE_LOCK FileLock,
    _Inout_ PLOCK_INFORMATION Info)
{
    LOCK_OWNER Retry = {0};
    PIRP Irp;

    while ((Irp = IoCsqRemoveNextIrp(&Info->Csq, &Retry)))
        FsRtlProcessFileLock(FileLock, Irp, Irp->Tail.Overlay.DriverContext[0]);
}

static
VOID
NTAPI
LockDetach(
    _Inout_ PFILE_LOCK FileLock,
    _Inout_ PLOCK_INFORMATION Info,
    _Inout_ PLOCK_RANGE Range)
{
    PRTL_SPLAY_LINKS *Root = LockRoot(Info, &Range->Lock);

    if (FileLock->LastReturnedLock == Range)
        FileLock->LastReturnedLock = LockEnumerate(Info, Range);
    *Root = RtlDelete(&Range->Links);
    FileLock->FastIoIsQuestionable = (Info->Exclusive || Info->Other);
}

static
NTSTATUS
NTAPI
LockRemoveSingle(
    _Inout_ PFILE_LOCK FileLock,
    _Inout_ PLOCK_INFORMATION Info,
    _In_ PFILE_LOCK_INFO Request,
    _In_opt_ PVOID Context,
    _In_ BOOLEAN Rollback)
{
    PLOCK_RANGE Range = NULL;
    PFILE_LOCK_INFO Held;
    ULONG Pass;

    ExAcquireFastMutex(&Info->Mutex);
    for (Pass = 0; Pass < 2; Pass++)
    {
        if (Pass == 0)
            Range = LockFindExclusive(Info, Request->StartingByte.QuadPart);
        else
            Range = LockFirst(Info->Other);

        for (; Range; Range = LockNext(Range))
        {
            Held = &Range->Lock;
            if ((ULONGLONG)Held->StartingByte.QuadPart > (ULONGLONG)Request->StartingByte.QuadPart)
                break;

            if (Held->StartingByte.QuadPart == Request->StartingByte.QuadPart &&
                Held->Length.QuadPart == Request->Length.QuadPart &&
                Held->Key == Request->Key &&
                Held->FileObject == Request->FileObject &&
                Held->ProcessId == Request->ProcessId &&
                (!Rollback || Held->ExclusiveLock == Request->ExclusiveLock))
            {
                LockDetach(FileLock, Info, Range);
                InterlockedIncrement(&Info->Generation);
                ExReleaseFastMutex(&Info->Mutex);

                if (!Rollback && FileLock->UnlockRoutine)
                    FileLock->UnlockRoutine(Context, Held);
                ExFreePoolWithTag(Range, TAG_RANGE);
                LockRetryWaiters(FileLock, Info);
                return STATUS_SUCCESS;
            }
        }
    }

    ExReleaseFastMutex(&Info->Mutex);
    return STATUS_RANGE_NOT_LOCKED;
}

BOOLEAN
NTAPI
FsRtlPrivateLock(
    _In_ PFILE_LOCK FileLock,
    _In_ PFILE_OBJECT FileObject,
    _In_ PLARGE_INTEGER FileOffset,
    _In_ PLARGE_INTEGER Length,
    _In_ PEPROCESS Process,
    _In_ ULONG Key,
    _In_ BOOLEAN FailImmediately,
    _In_ BOOLEAN ExclusiveLock,
    _Out_ PIO_STATUS_BLOCK IoStatus,
    _In_opt_ PIRP Irp,
    _In_opt_ PVOID Context,
    _In_ BOOLEAN AlreadySynchronized)
{
    PLOCK_INFORMATION Info = ReadPointerAcquire(&FileLock->LockInformation);
    FILE_LOCK_INFO Request;
    NTSTATUS Status;
    ULONG Generation;
    PIO_STACK_LOCATION Stack;
    UCHAR Control;

    IoStatus->Information = 0;
    if (!LockSetRange(&Request, FileObject, FileOffset, Length, Process, Key, ExclusiveLock))
    {
        Status = STATUS_INVALID_LOCK_RANGE;
        goto Complete;
    }

    if (!Info)
    {
        Info = LockInitializeTable(FileLock);
        if (!Info)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Complete;
        }
    }

    for (;;)
    {
        ExAcquireFastMutex(&Info->Mutex);
        if (LockAllowsAccess(Info, &Request, TRUE))
        {
            Status = LockInsertRange(Info, &Request);
            if (NT_SUCCESS(Status))
                FileLock->FastIoIsQuestionable = TRUE;
            ExReleaseFastMutex(&Info->Mutex);
            break;
        }

        Generation = Info->Generation;
        ExReleaseFastMutex(&Info->Mutex);
        if (FailImmediately)
        {
            Status = STATUS_LOCK_NOT_GRANTED;
            break;
        }

        IoStatus->Status = STATUS_PENDING;
        if (!Irp)
            return FALSE;

        Stack = IoGetCurrentIrpStackLocation(Irp);
        Control = Stack->Control;
        Irp->Tail.Overlay.DriverContext[0] = Context;
        Irp->IoStatus.Information = Generation;
        Status = IoCsqInsertIrpEx(&Info->Csq, Irp, NULL, NULL);
        if (NT_SUCCESS(Status))
            return TRUE;

        /* The CSQ marks the IRP pending even if its insertion is rejected. */
        Stack->Control = Control;
        Irp->Tail.Overlay.DriverContext[3] = NULL;
        if (Status != STATUS_RETRY)
            break;
    }

Complete:
    IoStatus->Status = Status;
    if (Irp)
    {
        ObReferenceObject(FileObject);
        IoStatus->Status = LockCompleteIrp(FileLock->CompleteLockIrpRoutine, Context, Irp, Status);
        if (!NT_SUCCESS(IoStatus->Status) && NT_SUCCESS(Status))
            LockRemoveSingle(FileLock, Info, &Request, Context, TRUE);
        ObDereferenceObject(FileObject);
    }
    return TRUE;
}

static
BOOLEAN
NTAPI
LockCheckAccess(
    _In_ PFILE_LOCK FileLock,
    _In_ PLARGE_INTEGER FileOffset,
    _In_ PLARGE_INTEGER Length,
    _In_ ULONG Key,
    _In_ PFILE_OBJECT FileObject,
    _In_ PVOID Process,
    _In_ BOOLEAN Write)
{
    PLOCK_INFORMATION Info = ReadPointerAcquire(&FileLock->LockInformation);
    FILE_LOCK_INFO Request;
    BOOLEAN Allowed;

    if (!Info || !Length->QuadPart)
        return TRUE;

    if (!LockSetRange(&Request, FileObject, FileOffset, Length, Process, Key, Write))
        return FALSE;

    ExAcquireFastMutex(&Info->Mutex);
    Allowed = LockAllowsAccess(Info, &Request, FALSE);
    ExReleaseFastMutex(&Info->Mutex);
    return Allowed;
}

BOOLEAN
NTAPI
FsRtlFastCheckLockForRead(
    _In_ PFILE_LOCK FileLock,
    _In_ PLARGE_INTEGER FileOffset,
    _In_ PLARGE_INTEGER Length,
    _In_ ULONG Key,
    _In_ PFILE_OBJECT FileObject,
    _In_ PVOID Process)
{
    return LockCheckAccess(FileLock, FileOffset, Length, Key, FileObject, Process, FALSE);
}

BOOLEAN
NTAPI
FsRtlFastCheckLockForWrite(
    _In_ PFILE_LOCK FileLock,
    _In_ PLARGE_INTEGER FileOffset,
    _In_ PLARGE_INTEGER Length,
    _In_ ULONG Key,
    _In_ PFILE_OBJECT FileObject,
    _In_ PVOID Process)
{
    return LockCheckAccess(FileLock, FileOffset, Length, Key, FileObject, Process, TRUE);
}

BOOLEAN
NTAPI
FsRtlCheckLockForReadAccess(
    _In_ PFILE_LOCK FileLock,
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    LARGE_INTEGER Length;

    Length.QuadPart = Stack->Parameters.Read.Length;
    return FsRtlFastCheckLockForRead(FileLock,
                                     &Stack->Parameters.Read.ByteOffset,
                                     &Length,
                                     Stack->Parameters.Read.Key,
                                     Stack->FileObject,
                                     IoGetRequestorProcess(Irp));
}

BOOLEAN
NTAPI
FsRtlCheckLockForWriteAccess(
    _In_ PFILE_LOCK FileLock,
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    LARGE_INTEGER Length;

    Length.QuadPart = Stack->Parameters.Write.Length;
    return FsRtlFastCheckLockForWrite(FileLock,
                                      &Stack->Parameters.Write.ByteOffset,
                                      &Length,
                                      Stack->Parameters.Write.Key,
                                      Stack->FileObject,
                                      IoGetRequestorProcess(Irp));
}

NTSTATUS
NTAPI
FsRtlFastUnlockSingle(
    _In_ PFILE_LOCK FileLock,
    _In_ PFILE_OBJECT FileObject,
    _In_ PLARGE_INTEGER FileOffset,
    _In_ PLARGE_INTEGER Length,
    _In_ PEPROCESS Process,
    _In_ ULONG Key,
    _In_opt_ PVOID Context,
    _In_ BOOLEAN AlreadySynchronized)
{
    PLOCK_INFORMATION Info = ReadPointerAcquire(&FileLock->LockInformation);
    FILE_LOCK_INFO Request;

    if (!Info)
        return STATUS_RANGE_NOT_LOCKED;

    if (!LockSetRange(&Request, FileObject, FileOffset, Length, Process, Key, FALSE))
        return STATUS_INVALID_LOCK_RANGE;

    return LockRemoveSingle(FileLock, Info, &Request, Context, FALSE);
}

static
NTSTATUS
NTAPI
LockRemoveAll(
    _Inout_ PFILE_LOCK FileLock,
    _In_ PLOCK_OWNER Owner,
    _In_opt_ PVOID Context)
{
    PLOCK_INFORMATION Info = ReadPointerAcquire(&FileLock->LockInformation);
    PLOCK_RANGE Range, Next;
    LIST_ENTRY Removed;
    PIRP Irp;

    if (!Info)
        return STATUS_RANGE_NOT_LOCKED;

    InitializeListHead(&Removed);
    ExAcquireFastMutex(&Info->Mutex);
    for (Range = LockEnumerate(Info, NULL); Range; Range = Next)
    {
        Next = LockEnumerate(Info, Range);
        if (Range->Lock.FileObject != Owner->FileObject ||
            Range->Lock.ProcessId != Owner->Process ||
            (Owner->MatchKey && Range->Lock.Key != Owner->Key))
        {
            continue;
        }

        LockDetach(FileLock, Info, Range);
        InsertTailList(&Removed, &Range->RemovedEntry);
    }

    if (!IsListEmpty(&Removed))
        InterlockedIncrement(&Info->Generation);
    ExReleaseFastMutex(&Info->Mutex);

    while ((Irp = IoCsqRemoveNextIrp(&Info->Csq, Owner)))
        LockCompleteIrp(Info->Complete, Irp->Tail.Overlay.DriverContext[0], Irp, STATUS_RANGE_NOT_LOCKED);

    if (!IsListEmpty(&Removed))
    {
        while (!IsListEmpty(&Removed))
        {
            PLIST_ENTRY Entry = RemoveHeadList(&Removed);
            Range = CONTAINING_RECORD(Entry, LOCK_RANGE, RemovedEntry);
            if (FileLock->UnlockRoutine)
                FileLock->UnlockRoutine(Context, &Range->Lock);
            ExFreePoolWithTag(Range, TAG_RANGE);
        }
        LockRetryWaiters(FileLock, Info);
    }
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
FsRtlFastUnlockAll(
    _In_ PFILE_LOCK FileLock,
    _In_ PFILE_OBJECT FileObject,
    _In_ PEPROCESS Process,
    _In_opt_ PVOID Context)
{
    LOCK_OWNER Owner = {FileObject, Process, 0, FALSE};

    return LockRemoveAll(FileLock, &Owner, Context);
}

NTSTATUS
NTAPI
FsRtlFastUnlockAllByKey(
    _In_ PFILE_LOCK FileLock,
    _In_ PFILE_OBJECT FileObject,
    _In_ PEPROCESS Process,
    _In_ ULONG Key,
    _In_opt_ PVOID Context)
{
    LOCK_OWNER Owner = {FileObject, Process, Key, TRUE};

    return LockRemoveAll(FileLock, &Owner, Context);
}

NTSTATUS
NTAPI
FsRtlProcessFileLock(IN PFILE_LOCK FileLock,
                     IN PIRP Irp,
                     IN PVOID Context OPTIONAL)
{
    PIO_STACK_LOCATION IoStackLocation;
    IO_STATUS_BLOCK IoStatusBlock;

    /* Get the I/O Stack location */
    IoStackLocation = IoGetCurrentIrpStackLocation(Irp);
    ASSERT(IoStackLocation->MajorFunction == IRP_MJ_LOCK_CONTROL);

    /* Clear the I/O status block and check what function this is */
    IoStatusBlock.Information = 0;

    DPRINT("FsRtlProcessFileLock(%wZ, MinorFunction %x)\n",
           &IoStackLocation->FileObject->FileName,
           IoStackLocation->MinorFunction);

    switch(IoStackLocation->MinorFunction)
    {
        /* A lock */
    case IRP_MN_LOCK:
    {
        /* Call the private lock routine */
        BOOLEAN Result = FsRtlPrivateLock(FileLock,
                                          IoStackLocation->FileObject,
                                          &IoStackLocation->Parameters.LockControl.ByteOffset,
                                          IoStackLocation->Parameters.LockControl.Length,
                                          IoGetRequestorProcess(Irp),
                                          IoStackLocation->Parameters.LockControl.Key,
                                          IoStackLocation->Flags & SL_FAIL_IMMEDIATELY,
                                          IoStackLocation->Flags & SL_EXCLUSIVE_LOCK,
                                          &IoStatusBlock,
                                          Irp,
                                          Context,
                                          FALSE);
        NT_ASSERT(Result);
        (void)Result;
        return IoStatusBlock.Status;
    }
        /* A single unlock */
    case IRP_MN_UNLOCK_SINGLE:

        /* Call fast unlock */
        IoStatusBlock.Status =
            FsRtlFastUnlockSingle(FileLock,
                                  IoStackLocation->FileObject,
                                  &IoStackLocation->Parameters.LockControl.
                                  ByteOffset,
                                  IoStackLocation->Parameters.LockControl.
                                  Length,
                                  IoGetRequestorProcess(Irp),
                                  IoStackLocation->Parameters.LockControl.
                                  Key,
                                  Context,
                                  FALSE);
        break;

        /* Total unlock */
    case IRP_MN_UNLOCK_ALL:

        /* Do a fast unlock */
        IoStatusBlock.Status = FsRtlFastUnlockAll(FileLock,
                                                  IoStackLocation->
                                                  FileObject,
                                                  IoGetRequestorProcess(Irp),
                                                  Context);
        break;

        /* Unlock by key */
    case IRP_MN_UNLOCK_ALL_BY_KEY:

        /* Do it */
        IoStatusBlock.Status =
            FsRtlFastUnlockAllByKey(FileLock,
                                    IoStackLocation->FileObject,
                                    IoGetRequestorProcess(Irp),
                                    IoStackLocation->Parameters.
                                    LockControl.Key,
                                    Context);
        break;

        /* Invalid request */
    default:

        /* Complete it */
        FsRtlCompleteRequest(Irp, STATUS_INVALID_DEVICE_REQUEST);
        IoStatusBlock.Status = STATUS_INVALID_DEVICE_REQUEST;
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    /* Return the status */
    DPRINT("Lock IRP %p %x\n", Irp, IoStatusBlock.Status);
    return LockCompleteIrp(FileLock->CompleteLockIrpRoutine, Context, Irp, IoStatusBlock.Status);
}

/*
 * @implemented
 */
VOID
NTAPI
FsRtlInitializeFileLock (IN PFILE_LOCK FileLock,
                         IN PCOMPLETE_LOCK_IRP_ROUTINE CompleteLockIrpRoutine OPTIONAL,
                         IN PUNLOCK_ROUTINE UnlockRoutine OPTIONAL)
{
    /* Setup the lock */
    RtlZeroMemory(FileLock, sizeof(*FileLock));
    FileLock->FastIoIsQuestionable = FALSE;
    FileLock->CompleteLockIrpRoutine = CompleteLockIrpRoutine;
    FileLock->UnlockRoutine = UnlockRoutine;
    FileLock->LockInformation = NULL;
}

/*
 * @implemented
 */
VOID
NTAPI
FsRtlUninitializeFileLock(
    _Inout_ PFILE_LOCK FileLock)
{
    PLOCK_INFORMATION Info = ReadPointerAcquire(&FileLock->LockInformation);
    PLOCK_RANGE Range;
    PIRP Irp;

    if (!Info)
        return;

    while ((Range = LockEnumerate(Info, NULL)))
    {
        LockDetach(FileLock, Info, Range);
        ExFreePoolWithTag(Range, TAG_RANGE);
    }

    FileLock->LockInformation = NULL;
    while ((Irp = IoCsqRemoveNextIrp(&Info->Csq, NULL)))
        LockCompleteIrp(Info->Complete, Irp->Tail.Overlay.DriverContext[0], Irp, STATUS_RANGE_NOT_LOCKED);

    ExFreePoolWithTag(Info, TAG_FLOCK);
}

PFILE_LOCK
NTAPI
FsRtlAllocateFileLock(IN PCOMPLETE_LOCK_IRP_ROUTINE CompleteLockIrpRoutine OPTIONAL,
                      IN PUNLOCK_ROUTINE UnlockRoutine OPTIONAL)
{
    PFILE_LOCK FileLock;

    /* Try to allocate it */
    FileLock = ExAllocateFromPagedLookasideList(&FsRtlFileLockLookasideList);
    if (FileLock)
    {
        /* Initialize it */
        FsRtlInitializeFileLock(FileLock,
                                CompleteLockIrpRoutine,
                                UnlockRoutine);
    }

    /* Return the lock */
    return FileLock;
}

/*
 * @implemented
 */
VOID
NTAPI
FsRtlFreeFileLock(IN PFILE_LOCK FileLock)
{
    /* Uninitialize and free the lock */
    FsRtlUninitializeFileLock(FileLock);
    ExFreeToPagedLookasideList(&FsRtlFileLockLookasideList, FileLock);
}
