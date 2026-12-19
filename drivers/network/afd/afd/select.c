/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS kernel
 * FILE:             drivers/net/afd/afd/select.c
 * PURPOSE:          Ancillary functions driver
 * PROGRAMMER:       Art Yerkes (ayerkes@speakeasy.net)
 * UPDATE HISTORY:
 * 20040708 Created
 */

#include "afd.h"

C_ASSERT(FIELD_OFFSET(AFD_POLL_INFO, Handles) == 16);
C_ASSERT(FIELD_OFFSET(AFD_POLL_INFO, Exclusive) == 12);

typedef struct _AFD_ACTIVE_POLL
{
    LIST_ENTRY ListEntry;
    PIRP Irp;
    PAFD_DEVICE_EXTENSION DeviceExt;
    KDPC TimeoutDpc;
    KTIMER Timer;
    LONG References;
    BOOLEAN Pending;
    PFILE_OBJECT Files[ANYSIZE_ARRAY];
} AFD_ACTIVE_POLL, *PAFD_ACTIVE_POLL;

static
VOID
AfdReleasePoll(
    _In_ PAFD_ACTIVE_POLL Poll)
{
    if (InterlockedDecrement(&Poll->References) == 0)
        ExFreePoolWithTag(Poll, TAG_AFD_ACTIVE_POLL);
}

static
BOOLEAN
AfdCheckPoll(
    _In_ PAFD_ACTIVE_POLL Poll)
{
    PAFD_POLL_INFO Request = Poll->Irp->AssociatedIrp.SystemBuffer;
    BOOLEAN Ready = FALSE;
    ULONG i;

    ASSERT(KeGetCurrentIrql() == DISPATCH_LEVEL);
    for (i = 0; i < Request->HandleCount; i++)
    {
        PAFD_FCB Fcb = Poll->Files[i]->FsContext;

        Request->Handles[i].Status = Request->Handles[i].Events & Fcb->PollState;
        if (Request->Handles[i].Status)
            Ready = TRUE;
    }

    return Ready;
}

static
VOID
AfdCompletePoll(
    _In_ PAFD_ACTIVE_POLL Poll,
    _In_ NTSTATUS Status)
{
    PIRP Irp = Poll->Irp;
    PAFD_POLL_INFO Request = Irp->AssociatedIrp.SystemBuffer;
    ULONG i;

    for (i = 0; i < Request->HandleCount; i++)
    {
        PAFD_HANDLE Entry = &Request->Handles[i];

        Entry->Events = Status == STATUS_SUCCESS ? Entry->Status : 0;
        Entry->Status = STATUS_SUCCESS;
        ObDereferenceObject(Poll->Files[i]);
    }

    Irp->Tail.Overlay.DriverContext[0] = NULL;
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = NT_SUCCESS(Status) ?
        FIELD_OFFSET(AFD_POLL_INFO, Handles) + Request->HandleCount * sizeof(AFD_HANDLE) : 0;
    AfdReleasePoll(Poll);
    IoCompleteRequest(Irp, IO_NETWORK_INCREMENT);
}

/* Only the owner of the cancel routine can remove a pending poll. */
static
VOID
AfdRemovePollLocked(
    _In_ PAFD_ACTIVE_POLL Poll)
{
    RemoveEntryList(&Poll->ListEntry);
    Poll->Pending = FALSE;
    if (KeCancelTimer(&Poll->Timer))
        AfdReleasePoll(Poll);
}

static DRIVER_CANCEL AfdCancelPoll;
static
VOID
NTAPI
AfdCancelPoll(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PAFD_ACTIVE_POLL Poll = Irp->Tail.Overlay.DriverContext[0];
    PAFD_DEVICE_EXTENSION DeviceExt = DeviceObject->DeviceExtension;
    KIRQL OldIrql;

    IoReleaseCancelSpinLock(Irp->CancelIrql);
    KeAcquireSpinLock(&DeviceExt->Lock, &OldIrql);
    AfdRemovePollLocked(Poll);
    KeReleaseSpinLock(&DeviceExt->Lock, OldIrql);
    AfdCompletePoll(Poll, STATUS_CANCELLED);
}

static KDEFERRED_ROUTINE AfdPollTimeout;
static
VOID
NTAPI
AfdPollTimeout(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID DeferredContext,
    _In_opt_ PVOID SystemArgument1,
    _In_opt_ PVOID SystemArgument2)
{
    PAFD_ACTIVE_POLL Poll = DeferredContext;
    PAFD_DEVICE_EXTENSION DeviceExt = Poll->DeviceExt;
    BOOLEAN Complete = FALSE;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    KeAcquireSpinLockAtDpcLevel(&DeviceExt->Lock);
    if (Poll->Pending && IoSetCancelRoutine(Poll->Irp, NULL))
    {
        AfdRemovePollLocked(Poll);
        Complete = TRUE;
    }
    KeReleaseSpinLockFromDpcLevel(&DeviceExt->Lock);

    if (Complete)
        AfdCompletePoll(Poll, STATUS_TIMEOUT);
    AfdReleasePoll(Poll);
}

static
VOID
AfdFinishPolls(
    _Inout_ PLIST_ENTRY Completed,
    _In_ NTSTATUS Status)
{
    while (!IsListEmpty(Completed))
    {
        PLIST_ENTRY Entry = RemoveHeadList(Completed);
        AfdCompletePoll(CONTAINING_RECORD(Entry, AFD_ACTIVE_POLL, ListEntry), Status);
    }
}

VOID
KillSelectsForFCB(
    _In_ PAFD_DEVICE_EXTENSION DeviceExt,
    _In_ PFILE_OBJECT FileObject,
    _In_ BOOLEAN OnlyExclusive)
{
    LIST_ENTRY Completed;
    PLIST_ENTRY Entry;
    KIRQL OldIrql;
    ULONG i;

    InitializeListHead(&Completed);
    KeAcquireSpinLock(&DeviceExt->Lock, &OldIrql);
    Entry = DeviceExt->Polls.Flink;
    while (Entry != &DeviceExt->Polls)
    {
        PAFD_ACTIVE_POLL Poll = CONTAINING_RECORD(Entry, AFD_ACTIVE_POLL, ListEntry);
        PAFD_POLL_INFO Request = Poll->Irp->AssociatedIrp.SystemBuffer;
        Entry = Entry->Flink;
        if (OnlyExclusive && !Request->Exclusive)
            continue;

        for (i = 0; i < Request->HandleCount; i++)
        {
            if (Poll->Files[i] != FileObject)
                continue;

            if (IoSetCancelRoutine(Poll->Irp, NULL))
            {
                AfdRemovePollLocked(Poll);
                InsertTailList(&Completed, &Poll->ListEntry);
            }
            break;
        }
    }
    KeReleaseSpinLock(&DeviceExt->Lock, OldIrql);
    AfdFinishPolls(&Completed, STATUS_CANCELLED);
}

NTSTATUS
NTAPI
AfdSelect(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp,
    _In_ PIO_STACK_LOCATION IrpSp)
{
    PAFD_DEVICE_EXTENSION DeviceExt = DeviceObject->DeviceExtension;
    PAFD_POLL_INFO Request = Irp->AssociatedIrp.SystemBuffer;
    ULONG InputSize = IrpSp->Parameters.DeviceIoControl.InputBufferLength;
    ULONG OutputSize = IrpSp->Parameters.DeviceIoControl.OutputBufferLength;
    const ULONG HeaderSize = FIELD_OFFSET(AFD_POLL_INFO, Handles);
    PAFD_ACTIVE_POLL Poll;
    NTSTATUS Status;
    KIRQL OldIrql;
    ULONG i;

    if (!Request || InputSize < HeaderSize || OutputSize < InputSize ||
        !Request->HandleCount ||
        Request->HandleCount > (InputSize - HeaderSize) / sizeof(AFD_HANDLE))
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Fail;
    }

    Poll = ExAllocatePoolWithTag(NonPagedPool,
                                 FIELD_OFFSET(AFD_ACTIVE_POLL, Files) +
                                 Request->HandleCount * sizeof(PFILE_OBJECT),
                                 TAG_AFD_ACTIVE_POLL);
    if (!Poll)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Fail;
    }

    for (i = 0; i < Request->HandleCount; i++)
    {
        Status = ObReferenceObjectByHandle((HANDLE)Request->Handles[i].Handle,
                                           0,
                                           *IoFileObjectType,
                                           Irp->RequestorMode,
                                           (PVOID *)&Poll->Files[i],
                                           NULL);
        if (!NT_SUCCESS(Status))
            goto ReleaseFiles;
        if (Poll->Files[i]->DeviceObject != DeviceObject || !Poll->Files[i]->FsContext)
        {
            ObDereferenceObject(Poll->Files[i]);
            Status = STATUS_INVALID_HANDLE;
            goto ReleaseFiles;
        }
    }

    if (Request->Exclusive)
    {
        for (i = 0; i < Request->HandleCount; i++)
            KillSelectsForFCB(DeviceExt, Poll->Files[i], TRUE);
    }

    Poll->Irp = Irp;
    Poll->DeviceExt = DeviceExt;
    Poll->References = 1;
    KeAcquireSpinLock(&DeviceExt->Lock, &OldIrql);
    if (AfdCheckPoll(Poll))
        Status = STATUS_SUCCESS;
    else if (Request->Timeout.QuadPart == 0)
        Status = STATUS_TIMEOUT;
    else
    {
        /* The timer holds its own reference until canceled or dispatched. */
        Poll->References++;
        Poll->Pending = TRUE;
        KeInitializeTimer(&Poll->Timer);
        KeInitializeDpc(&Poll->TimeoutDpc, AfdPollTimeout, Poll);
        InsertTailList(&DeviceExt->Polls, &Poll->ListEntry);
        KeSetTimer(&Poll->Timer, Request->Timeout, &Poll->TimeoutDpc);

        Irp->Tail.Overlay.DriverContext[0] = Poll;
        IoMarkIrpPending(Irp);
        IoSetCancelRoutine(Irp, AfdCancelPoll);
        if (Irp->Cancel && IoSetCancelRoutine(Irp, NULL))
        {
            AfdRemovePollLocked(Poll);
            KeReleaseSpinLock(&DeviceExt->Lock, OldIrql);
            AfdCompletePoll(Poll, STATUS_CANCELLED);
            return STATUS_PENDING;
        }
        KeReleaseSpinLock(&DeviceExt->Lock, OldIrql);
        return STATUS_PENDING;
    }

    KeReleaseSpinLock(&DeviceExt->Lock, OldIrql);
    AfdCompletePoll(Poll, Status);
    return Status;

ReleaseFiles:
    while (i > 0)
    {
        i -= 1;
        ObDereferenceObject(Poll->Files[i]);
    }
    ExFreePoolWithTag(Poll, TAG_AFD_ACTIVE_POLL);
Fail:
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

NTSTATUS NTAPI
AfdEventSelect( PDEVICE_OBJECT DeviceObject, PIRP Irp,
                PIO_STACK_LOCATION IrpSp ) {
    PFILE_OBJECT FileObject = IrpSp->FileObject;
    NTSTATUS Status = STATUS_NO_MEMORY;
    PAFD_EVENT_SELECT_INFO EventSelectInfo =
        (PAFD_EVENT_SELECT_INFO)LockRequest( Irp, IrpSp, FALSE, NULL );
    PAFD_FCB FCB = FileObject->FsContext;

    UNREFERENCED_PARAMETER(DeviceObject);

    if( !SocketAcquireStateLock( FCB ) ) {
        return LostSocket( Irp );
    }

    if ( !EventSelectInfo ) {
         return UnlockAndMaybeComplete( FCB, STATUS_NO_MEMORY, Irp,
                                        0 );
    }
    AFD_DbgPrint(MID_TRACE,("Called (Event %p Triggers %u)\n",
                            EventSelectInfo->EventObject,
                            EventSelectInfo->Events));

    if( FCB->EventSelect ) ObDereferenceObject( FCB->EventSelect );
    FCB->EventSelect = NULL;

    if( EventSelectInfo->EventObject && EventSelectInfo->Events ) {
        Status = ObReferenceObjectByHandle( (PVOID)EventSelectInfo->
                                            EventObject,
                                            EVENT_ALL_ACCESS,
                                            *ExEventObjectType,
                                            UserMode,
                                            (PVOID *)&FCB->EventSelect,
                                            NULL );

        if( !NT_SUCCESS(Status) )
        {
            AFD_DbgPrint(MIN_TRACE,("Failed reference event (0x%x)\n", Status));
            FCB->EventSelect = NULL;
        }
        else
            FCB->EventSelectTriggers = EventSelectInfo->Events;
    } else {
        FCB->EventSelect = NULL;
        FCB->EventSelectTriggers = 0;
        Status = STATUS_SUCCESS;
    }

    if((FCB->EventSelect) &&
       (FCB->PollState & (FCB->EventSelectTriggers & ~FCB->EventSelectDisabled)))
    {
        AFD_DbgPrint(MID_TRACE,("Setting event %p\n", FCB->EventSelect));

        /* Set the application's event */
        KeSetEvent( FCB->EventSelect, IO_NETWORK_INCREMENT, FALSE );
    }

    AFD_DbgPrint(MID_TRACE,("Returning %x\n", Status));

    return UnlockAndMaybeComplete( FCB, Status, Irp,
                                   0 );
}

NTSTATUS NTAPI
AfdEnumEvents( PDEVICE_OBJECT DeviceObject, PIRP Irp,
               PIO_STACK_LOCATION IrpSp ) {
    PFILE_OBJECT FileObject = IrpSp->FileObject;
    PAFD_ENUM_NETWORK_EVENTS_INFO EnumReq =
        (PAFD_ENUM_NETWORK_EVENTS_INFO)LockRequest( Irp, IrpSp, TRUE, NULL );
    PAFD_FCB FCB = FileObject->FsContext;
    PKEVENT UserEvent;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(DeviceObject);

    AFD_DbgPrint(MID_TRACE,("Called (FCB %p)\n", FCB));

    if( !SocketAcquireStateLock( FCB ) ) {
        return LostSocket( Irp );
    }

    if ( !EnumReq ) {
         return UnlockAndMaybeComplete( FCB, STATUS_NO_MEMORY, Irp, 0 );
    }

    /* An event may optionally be provided for us to clear */
    if (EnumReq->Event != NULL)
    {
        Status = ObReferenceObjectByHandle(EnumReq->Event,
                                           EVENT_ALL_ACCESS,
                                           *ExEventObjectType,
                                           UserMode,
                                           (PVOID *)&UserEvent,
                                           NULL);
        if (!NT_SUCCESS(Status))
        {
            AFD_DbgPrint(MIN_TRACE,("Unable to reference event %x\n", Status));
            return UnlockAndMaybeComplete(FCB, Status, Irp, 0);
        }

        /* Clear the event */
        KeClearEvent(UserEvent);
        ObDereferenceObject(UserEvent);
    }

    /* Copy the poll state, masking out disabled events */
    EnumReq->PollEvents = (FCB->PollState & ~FCB->EventSelectDisabled);
    RtlCopyMemory( EnumReq->EventStatus,
                   FCB->PollStatus,
                   sizeof(EnumReq->EventStatus) );

    /* Disable the events that triggered the select until the reenabling function is called */
    FCB->EventSelectDisabled |= (FCB->PollState & FCB->EventSelectTriggers);

    return UnlockAndMaybeComplete( FCB, STATUS_SUCCESS, Irp, 0 );
}

VOID
PollReeval(
    _In_ PAFD_DEVICE_EXTENSION DeviceExt,
    _In_ PFILE_OBJECT FileObject)
{
    LIST_ENTRY Completed;
    PLIST_ENTRY Entry;
    PAFD_FCB Fcb = FileObject->FsContext;
    KIRQL OldIrql;

    if (!Fcb)
        return;

    InitializeListHead(&Completed);
    KeAcquireSpinLock(&DeviceExt->Lock, &OldIrql);
    Entry = DeviceExt->Polls.Flink;
    while (Entry != &DeviceExt->Polls)
    {
        PAFD_ACTIVE_POLL Poll = CONTAINING_RECORD(Entry, AFD_ACTIVE_POLL, ListEntry);
        Entry = Entry->Flink;
        if (AfdCheckPoll(Poll) && IoSetCancelRoutine(Poll->Irp, NULL))
        {
            AfdRemovePollLocked(Poll);
            InsertTailList(&Completed, &Poll->ListEntry);
        }
    }
    KeReleaseSpinLock(&DeviceExt->Lock, OldIrql);
    AfdFinishPolls(&Completed, STATUS_SUCCESS);

    if (Fcb->EventSelect &&
        (Fcb->PollState & Fcb->EventSelectTriggers & ~Fcb->EventSelectDisabled))
    {
        KeSetEvent(Fcb->EventSelect, IO_NETWORK_INCREMENT, FALSE);
    }
}
