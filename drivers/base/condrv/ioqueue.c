/*
 * PROJECT:     ReactOS Console Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Message queue between console clients and their server
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "condrvp.h"

#define NDEBUG
#include <debug.h>

static DRIVER_CANCEL ConDrvCancelQueuedIo;
static DRIVER_CANCEL ConDrvCancelWaitingRead;

/* Maps a locked buffer into system space, or returns NULL */
static
PVOID
ConDrvMapMdl(
    _In_ PMDL Mdl)
{
    return MmGetSystemAddressForMdlSafe(Mdl, CONDRV_MAPPING_PRIORITY);
}

/* Unlocks and frees every MDL of a chain except the one the IRP owns */
static
VOID
ConDrvReleaseMessageBuffers(
    _In_ PIRP Irp,
    _In_opt_ PMDL Chain)
{
    if ((Chain != NULL) && (Chain != Irp->MdlAddress))
        ConDrvFreeMdlChain(Chain);
}

/* Adds up the bytes described by a chain of MDLs */
static
ULONG
ConDrvChainLength(
    _In_opt_ PMDL Mdl)
{
    ULONG Length = 0;

    for (; Mdl != NULL; Mdl = Mdl->Next)
        Length += MmGetMdlByteCount(Mdl);

    return Length;
}

/**
 * @brief Maps every MDL of a chain and checks the total size fits in a ULONG.
 */
static
NTSTATUS
ConDrvMapChain(
    _In_opt_ PMDL Mdl)
{
    ULONG Total = 0;
    ULONG Count;

    for (; Mdl != NULL; Mdl = Mdl->Next)
    {
        if (ConDrvMapMdl(Mdl) == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        Count = MmGetMdlByteCount(Mdl);
        if (Total + Count < Count)
            return STATUS_INTEGER_OVERFLOW;

        Total += Count;
    }

    return STATUS_SUCCESS;
}

/* Gets the active list a message with this identifier lives in */
static
PLIST_ENTRY
ConDrvActiveList(
    _In_ PCONDRV_IO_QUEUE Queue,
    _In_ PLUID Identifier)
{
    return &Queue->ActiveIoList[Identifier->LowPart % CONDRV_ACTIVE_LISTS];
}

/**
 * @brief Finds a message the server has already read. The queue lock must be held.
 */
static
PIRP
ConDrvFindActiveIo(
    _In_ PCONDRV_IO_QUEUE Queue,
    _In_ PLUID Identifier)
{
    PLIST_ENTRY Head = ConDrvActiveList(Queue, Identifier);
    PLIST_ENTRY Entry;
    PIRP Irp;

    for (Entry = Head->Flink; Entry != Head; Entry = Entry->Flink)
    {
        Irp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
        if ((ConDrvIrpIdentifier(Irp)->LowPart == Identifier->LowPart) &&
            (ConDrvIrpIdentifier(Irp)->HighPart == Identifier->HighPart))
        {
            return Irp;
        }
    }

    return NULL;
}

/**
 * @brief Takes a message off its list before it gets completed.
 *
 * @return
 * TRUE when the caller owns the IRP now. FALSE when its cancel routine
 * already runs and will complete it.
 */
static
BOOLEAN
ConDrvDetachIo(
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    UCHAR Function = Stack->MinorFunction;

    RemoveEntryList(&Irp->Tail.Overlay.ListEntry);

    /* Disconnect and close messages are never cancelable */
    if ((Function != CONSOLE_IO_DISCONNECT) &&
        (Function != CONSOLE_IO_CLOSE_OBJECT) &&
        (IoSetCancelRoutine(Irp, NULL) == NULL))
    {
        InitializeListHead(&Irp->Tail.Overlay.ListEntry);
        return FALSE;
    }

    ConDrvReleaseMessageBuffers(Irp, ConDrvIoOutput(Stack));
    ConDrvReleaseMessageBuffers(Irp, ConDrvIoInput(Stack));
    return TRUE;
}

/**
 * @brief Copies message input out of the client buffers.
 *
 * @param[out] Transferred
 * Optionally receives how many bytes were copied.
 */
static
NTSTATUS
ConDrvCopyFromInput(
    _In_ PIRP Irp,
    _In_ PCD_IO_BUFFER_DESCRIPTOR Request,
    _Out_opt_ PULONG_PTR Transferred)
{
    PMDL Mdl = ConDrvIoInput(IoGetCurrentIrpStackLocation(Irp));
    PUCHAR Target = Request->Data;
    ULONG Remaining = Request->Size;
    ULONG Skip = Request->Offset;
    ULONG Chunk;
    PUCHAR Source;
    NTSTATUS Status = STATUS_SUCCESS;

    /* Skip whole buffers the offset reaches past */
    while ((Mdl != NULL) && (Skip != 0) && (Skip >= MmGetMdlByteCount(Mdl)))
    {
        Skip -= MmGetMdlByteCount(Mdl);
        Mdl = Mdl->Next;
    }

    _SEH2_TRY
    {
        for (; (Mdl != NULL) && (Remaining != 0); Mdl = Mdl->Next)
        {
            Chunk = min(Remaining, MmGetMdlByteCount(Mdl) - Skip);

            Source = ConDrvMapMdl(Mdl);
            if (Source == NULL)
                break;

            RtlMoveMemory(Target, Source + Skip, Chunk);
            Target += Chunk;
            Remaining -= Chunk;
            Skip = 0;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (NT_SUCCESS(Status) && (Transferred != NULL))
        *Transferred = Target - (PUCHAR)Request->Data;

    return Status;
}

/**
 * @brief Copies server data into the client buffers of a message.
 */
static
NTSTATUS
ConDrvCopyToOutput(
    _In_ PIRP Irp,
    _In_ PCD_IO_BUFFER_DESCRIPTOR Request,
    _Out_opt_ PULONG_PTR Transferred)
{
    PMDL Mdl = ConDrvIoOutput(IoGetCurrentIrpStackLocation(Irp));
    PUCHAR Source = Request->Data;
    ULONG Remaining = Request->Size;
    ULONG Skip = Request->Offset;
    ULONG Chunk;
    PUCHAR Target;
    NTSTATUS Status = STATUS_SUCCESS;

    while ((Mdl != NULL) && (Skip != 0) && (Skip >= MmGetMdlByteCount(Mdl)))
    {
        Skip -= MmGetMdlByteCount(Mdl);
        Mdl = Mdl->Next;
    }

    _SEH2_TRY
    {
        for (; (Mdl != NULL) && (Remaining != 0); Mdl = Mdl->Next)
        {
            Chunk = min(Remaining, MmGetMdlByteCount(Mdl) - Skip);

            Target = ConDrvMapMdl(Mdl);
            if (Target == NULL)
                break;

            RtlMoveMemory(Target + Skip, Source, Chunk);
            Source += Chunk;
            Remaining -= Chunk;
            Skip = 0;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (NT_SUCCESS(Status) && (Transferred != NULL))
        *Transferred = Source - (PUCHAR)Request->Data;

    return Status;
}

/**
 * @brief Hands the oldest new message to a server read request.
 *
 * The queue lock must be held. The read IRP is completed on success, and on
 * failure only when CompleteOnError is set.
 */
static
NTSTATUS
ConDrvDeliverIo(
    _In_ PCONDRV_IO_QUEUE Queue,
    _Inout_ PIRP ReadIrp,
    _In_ BOOLEAN CompleteOnError)
{
    PIO_STACK_LOCATION ReadStack = IoGetCurrentIrpStackLocation(ReadIrp);
    ULONG Room = ReadStack->Parameters.DeviceIoControl.OutputBufferLength - sizeof(CD_IO_DESCRIPTOR);
    PCD_IO_DESCRIPTOR Descriptor;
    CD_IO_BUFFER_DESCRIPTOR Copy;
    PIO_STACK_LOCATION Stack;
    ULONG_PTR Copied;
    PIRP Irp;
    NTSTATUS Status;

    Descriptor = ConDrvMapMdl(ReadIrp->MdlAddress);
    if (Descriptor == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Failed;
    }

    Irp = CONTAINING_RECORD(Queue->NewIoList.Flink, IRP, Tail.Overlay.ListEntry);
    Stack = IoGetCurrentIrpStackLocation(Irp);

    Descriptor->Identifier = *ConDrvIrpIdentifier(Irp);
    Descriptor->Process = ConDrvIrpProcess(Irp);
    Descriptor->Object = ConDrvIoObject(Stack);
    Descriptor->Function = Stack->MinorFunction;
    Descriptor->InputSize = ConDrvChainLength(ConDrvIoInput(Stack));
    Descriptor->OutputSize = ConDrvChainLength(ConDrvIoOutput(Stack));
    Descriptor->Reserved = 0;

    /* As much input as fits goes right behind the descriptor */
    Copied = min(Descriptor->InputSize, Room);
    if (Copied != 0)
    {
        Copy.Data = Descriptor + 1;
        Copy.Size = (ULONG)Copied;
        Copy.Offset = 0;

        Status = ConDrvCopyFromInput(Irp, &Copy, &Copied);
        if (!NT_SUCCESS(Status))
            goto Failed;
    }

    RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
    InsertHeadList(ConDrvActiveList(Queue, ConDrvIrpIdentifier(Irp)), &Irp->Tail.Overlay.ListEntry);

    ConDrvFinishIrp(ReadIrp, STATUS_SUCCESS, Copied + sizeof(*Descriptor));
    return STATUS_SUCCESS;

Failed:
    if (CompleteOnError)
        ConDrvFinishIrp(ReadIrp, Status, 0);

    return Status;
}

/**
 * @brief Gives a message back to its sender and drops the file reference it held.
 */
VOID
ConDrvFinishIo(
    _Inout_ PIRP Irp,
    _In_ NTSTATUS Status,
    _In_ ULONG_PTR Information)
{
    PFILE_OBJECT File = ConDrvIrpFile(Irp);

    ConDrvIrpFile(Irp) = NULL;
    ConDrvFinishIrp(Irp, Status, Information);

    if (File != NULL)
        ObDereferenceObject(File);
}

/**
 * @brief Frees a chain of MDLs, unlocking the ones that were locked.
 */
VOID
ConDrvFreeMdlChain(
    _In_opt_ PMDL Mdl)
{
    PMDL Next;

    while (Mdl != NULL)
    {
        Next = Mdl->Next;

        if (Mdl->MdlFlags & MDL_PAGES_LOCKED)
            MmUnlockPages(Mdl);

        IoFreeMdl(Mdl);
        Mdl = Next;
    }
}

/**
 * @brief Describes a set of caller buffers with a chain of locked MDLs.
 */
NTSTATUS
ConDrvLockBuffers(
    _Out_ PMDL *Chain,
    _In_reads_(Count) PCD_IO_BUFFER Buffers,
    _In_ ULONG Count,
    _In_ KPROCESSOR_MODE AccessMode,
    _In_ LOCK_OPERATION Operation)
{
    PMDL Head = NULL;
    PMDL *Tail = &Head;
    PVOID Address;
    PMDL Mdl;
    ULONG Index;
    NTSTATUS Status = STATUS_SUCCESS;

    for (Index = 0; Index < Count; Index++)
    {
        if (Buffers[Index].Size == 0)
            continue;

        Address = Buffers[Index].Buffer;
#ifdef _WIN64
        /* 32 bit callers only fill the low half of the pointer */
        if ((AccessMode != KernelMode) && (PsGetProcessWow64Process(PsGetCurrentProcess()) != NULL))
            Address = ULongToPtr(PtrToUlong(Address));
#endif

        Mdl = IoAllocateMdl(Address, Buffers[Index].Size, FALSE, TRUE, NULL);
        if (Mdl == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }

        _SEH2_TRY
        {
            MmProbeAndLockPages(Mdl, AccessMode, Operation);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;

        if (!NT_SUCCESS(Status))
        {
            IoFreeMdl(Mdl);
            break;
        }

        *Tail = Mdl;
        Tail = &Mdl->Next;
    }

    if (!NT_SUCCESS(Status))
    {
        ConDrvFreeMdlChain(Head);
        return Status;
    }

    *Chain = Head;
    return STATUS_SUCCESS;
}

/**
 * @brief Sets up an empty queue that starts out connected.
 */
VOID
ConDrvInitializeQueue(
    _Out_ PCONDRV_IO_QUEUE Queue,
    _In_ PCONDRV_PUSH_LOCK Lock)
{
    ULONG Index;

    Queue->Lock = Lock;
    Queue->Connected = TRUE;
    Queue->ReadIrp = NULL;
    InitializeListHead(&Queue->NewIoList);

    for (Index = 0; Index < CONDRV_ACTIVE_LISTS; Index++)
        InitializeListHead(&Queue->ActiveIoList[Index]);
}

/**
 * @brief Describes a message in the stack location below the current one.
 */
VOID
ConDrvPrepareIo(
    _Inout_ PIRP Irp,
    _In_ PCONDRV_IO_QUEUE Queue,
    _In_ UCHAR Function,
    _In_ ULONG_PTR Process,
    _In_ ULONG_PTR Object,
    _In_opt_ PMDL InputMdl,
    _In_opt_ PMDL OutputMdl)
{
    PIO_STACK_LOCATION Next = IoGetNextIrpStackLocation(Irp);

    Next->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
    Next->MinorFunction = Function;
    Next->Parameters.Others.Argument1 = Queue;
    Next->Parameters.Others.Argument2 = (PVOID)Object;
    Next->Parameters.Others.Argument3 = InputMdl;
    Next->Parameters.Others.Argument4 = OutputMdl;

    ConDrvIrpProcess(Irp) = Process;
    ConDrvIrpFile(Irp) = NULL;
    ZwAllocateLocallyUniqueId(ConDrvIrpIdentifier(Irp));
}

/**
 * @brief Queues a message prepared by ConDrvPrepareIo for the server.
 *
 * @param[in] File
 * File the message is sent on. It stays referenced until the message completes.
 *
 * @return STATUS_SUCCESS when the IRP is queued and marked pending.
 */
NTSTATUS
ConDrvQueueIo(
    _Inout_ PIRP Irp,
    _In_opt_ PFILE_OBJECT File)
{
    PIO_STACK_LOCATION Next = IoGetNextIrpStackLocation(Irp);
    PCONDRV_IO_QUEUE Queue = ConDrvIoQueue(Next);
    UCHAR Function = Next->MinorFunction;
    BOOLEAN Region;
    PIRP ReadIrp;
    NTSTATUS Status;

    Region = ConDrvAcquireLock(Queue->Lock, TRUE);

    /* Output first, then input, so a bad chain fails before anything is queued */
    Status = ConDrvMapChain(ConDrvIoOutput(Next));
    if (NT_SUCCESS(Status))
        Status = ConDrvMapChain(ConDrvIoInput(Next));

    if (NT_SUCCESS(Status) && !Queue->Connected)
        Status = STATUS_PIPE_DISCONNECTED;

    if (NT_SUCCESS(Status))
    {
        IoSetNextIrpStackLocation(Irp);

        if ((Function != CONSOLE_IO_DISCONNECT) && (Function != CONSOLE_IO_CLOSE_OBJECT))
        {
            ConDrvIrpFile(Irp) = File;
            IoSetCancelRoutine(Irp, ConDrvCancelQueuedIo);

            if (Irp->Cancel && (IoSetCancelRoutine(Irp, NULL) != NULL))
            {
                IoSkipCurrentIrpStackLocation(Irp);
                Status = STATUS_CANCELLED;
            }
        }
    }

    if (NT_SUCCESS(Status))
    {
        InsertTailList(&Queue->NewIoList, &Irp->Tail.Overlay.ListEntry);

        /* Wake a server that already waits for work */
        ReadIrp = Queue->ReadIrp;
        if ((ReadIrp != NULL) && (IoSetCancelRoutine(ReadIrp, NULL) != NULL))
        {
            ConDrvDeliverIo(Queue, ReadIrp, TRUE);
            Queue->ReadIrp = NULL;
        }

        IoMarkIrpPending(Irp);
    }

    ConDrvReleaseLock(Queue->Lock, TRUE, Region);

    if (!NT_SUCCESS(Status) && (ConDrvIrpFile(Irp) == File))
        ConDrvIrpFile(Irp) = NULL;

    return Status;
}

/**
 * @brief Handles IOCTL_CONDRV_READ_IO sent as an IRP.
 *
 * Completes the request with the next message, or parks it until one arrives.
 */
NTSTATUS
ConDrvWaitForIo(
    _In_ PCONDRV_IO_QUEUE Queue,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status;

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusiveEx(Queue->Lock, 0);

    if (Stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(CD_IO_DESCRIPTOR))
    {
        Status = STATUS_BUFFER_TOO_SMALL;
    }
    else if (!Queue->Connected)
    {
        Status = STATUS_PIPE_DISCONNECTED;
    }
    else if (!IsListEmpty(&Queue->NewIoList))
    {
        Status = ConDrvDeliverIo(Queue, Irp, FALSE);
        ExReleasePushLockExclusiveEx(Queue->Lock, 0);
        KeLeaveCriticalRegion();

        if (!NT_SUCCESS(Status))
            ConDrvFinishIrp(Irp, Status, 0);

        return Status;
    }
    else
    {
        ConDrvIrpOwner(Irp) = Queue;
        IoSetCancelRoutine(Irp, ConDrvCancelWaitingRead);

        if (Irp->Cancel && (IoSetCancelRoutine(Irp, NULL) != NULL))
        {
            Status = STATUS_CANCELLED;
        }
        else
        {
            /* Only one read waits at a time, a newer one takes its place */
            Queue->ReadIrp = Irp;
            IoMarkIrpPending(Irp);

            ExReleasePushLockExclusiveEx(Queue->Lock, 0);
            KeLeaveCriticalRegion();
            return STATUS_PENDING;
        }
    }

    ExReleasePushLockExclusiveEx(Queue->Lock, 0);
    KeLeaveCriticalRegion();

    return ConDrvFinishIrp(Irp, Status, 0);
}

/**
 * @brief Handles IOCTL_CONDRV_COMPLETE_IO: finishes a message the server has read.
 */
NTSTATUS
ConDrvCompleteIo(
    _In_ PCONDRV_IO_QUEUE Queue,
    _In_ KPROCESSOR_MODE PreviousMode,
    _In_reads_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    CD_IO_COMPLETE Completion;
    NTSTATUS IoStatus;
    ULONG_PTR Information;
    NTSTATUS Status = STATUS_SUCCESS;
    PIRP Irp;

    if (Length != sizeof(Completion))
        return STATUS_INVALID_BUFFER_SIZE;

    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForRead(Buffer, sizeof(Completion), sizeof(ULONG));
            Completion = *(PCD_IO_COMPLETE)Buffer;

            if (Completion.Write.Size != 0)
                ProbeForRead(Completion.Write.Data, Completion.Write.Size, sizeof(UCHAR));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;

        if (!NT_SUCCESS(Status))
            return Status;
    }
    else
    {
        Completion = *(PCD_IO_COMPLETE)Buffer;
    }

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusiveEx(Queue->Lock, 0);

    Irp = ConDrvFindActiveIo(Queue, &Completion.Identifier);
    if (Irp != NULL)
    {
        IoStatus = Completion.IoStatus.Status;
        Information = Completion.IoStatus.Information;

        if (Completion.Write.Size != 0)
        {
            Status = ConDrvCopyToOutput(Irp, &Completion.Write, NULL);
            if (!NT_SUCCESS(Status))
            {
                IoStatus = Status;
                Information = 0;
            }
        }

        if (!ConDrvDetachIo(Irp))
            Irp = NULL;
    }

    ExReleasePushLockExclusiveEx(Queue->Lock, 0);
    KeLeaveCriticalRegion();

    if (Irp == NULL)
        return STATUS_CANCELLED;

    ConDrvFinishIo(Irp, IoStatus, Information);
    return STATUS_SUCCESS;
}

/**
 * @brief Handles IOCTL_CONDRV_READ_INPUT: copies message input to the server.
 */
NTSTATUS
ConDrvReadInput(
    _In_ PCONDRV_IO_QUEUE Queue,
    _In_ KPROCESSOR_MODE PreviousMode,
    _In_reads_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length,
    _Out_opt_ PULONG_PTR Transferred)
{
    CD_IO_OPERATION Operation;
    NTSTATUS Status = STATUS_SUCCESS;
    PIRP Irp;

    if (Length != sizeof(Operation))
        return STATUS_INVALID_BUFFER_SIZE;

    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForRead(Buffer, sizeof(Operation), sizeof(ULONG));
            Operation = *(PCD_IO_OPERATION)Buffer;
            ProbeForWrite(Operation.Buffer.Data, Operation.Buffer.Size, sizeof(UCHAR));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;

        if (!NT_SUCCESS(Status))
            return Status;
    }
    else
    {
        Operation = *(PCD_IO_OPERATION)Buffer;
    }

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusiveEx(Queue->Lock, 0);

    Irp = ConDrvFindActiveIo(Queue, &Operation.Identifier);
    if (Irp != NULL)
        Status = ConDrvCopyFromInput(Irp, &Operation.Buffer, Transferred);
    else
        Status = STATUS_CANCELLED;

    ExReleasePushLockExclusiveEx(Queue->Lock, 0);
    KeLeaveCriticalRegion();

    return Status;
}

/**
 * @brief Handles IOCTL_CONDRV_WRITE_OUTPUT: copies server data to the client.
 */
NTSTATUS
ConDrvWriteOutput(
    _In_ PCONDRV_IO_QUEUE Queue,
    _In_ KPROCESSOR_MODE PreviousMode,
    _In_reads_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length,
    _Out_opt_ PULONG_PTR Transferred)
{
    CD_IO_OPERATION Operation;
    NTSTATUS Status = STATUS_SUCCESS;
    PIRP Irp;

    if (Length != sizeof(Operation))
        return STATUS_INVALID_BUFFER_SIZE;

    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForRead(Buffer, sizeof(Operation), sizeof(ULONG));
            Operation = *(PCD_IO_OPERATION)Buffer;
            ProbeForRead(Operation.Buffer.Data, Operation.Buffer.Size, sizeof(UCHAR));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;

        if (!NT_SUCCESS(Status))
            return Status;
    }
    else
    {
        Operation = *(PCD_IO_OPERATION)Buffer;
    }

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusiveEx(Queue->Lock, 0);

    Irp = ConDrvFindActiveIo(Queue, &Operation.Identifier);
    if (Irp != NULL)
        Status = ConDrvCopyToOutput(Irp, &Operation.Buffer, Transferred);
    else
        Status = STATUS_CANCELLED;

    ExReleasePushLockExclusiveEx(Queue->Lock, 0);
    KeLeaveCriticalRegion();

    return Status;
}

/**
 * @brief Stops a queue and fails every message in it with STATUS_PIPE_DISCONNECTED.
 */
VOID
ConDrvDisconnectQueue(
    _In_ PCONDRV_IO_QUEUE Queue)
{
    LIST_ENTRY Failed;
    PLIST_ENTRY Entry;
    PIRP ReadIrp = NULL;
    PIRP Irp;
    BOOLEAN Region;
    ULONG Index;

    InitializeListHead(&Failed);

    Region = ConDrvAcquireLock(Queue->Lock, TRUE);

    Queue->Connected = FALSE;

    if ((Queue->ReadIrp != NULL) && (IoSetCancelRoutine(Queue->ReadIrp, NULL) != NULL))
    {
        ReadIrp = Queue->ReadIrp;
        Queue->ReadIrp = NULL;
    }

    /* Messages the server has seen go first, then the ones it never read */
    for (Index = 0; Index <= CONDRV_ACTIVE_LISTS; Index++)
    {
        PLIST_ENTRY Head = (Index < CONDRV_ACTIVE_LISTS) ? &Queue->ActiveIoList[Index] : &Queue->NewIoList;

        while (!IsListEmpty(Head))
        {
            Irp = CONTAINING_RECORD(Head->Flink, IRP, Tail.Overlay.ListEntry);
            if (ConDrvDetachIo(Irp))
                InsertTailList(&Failed, &Irp->Tail.Overlay.ListEntry);
        }
    }

    ConDrvReleaseLock(Queue->Lock, TRUE, Region);

    if (ReadIrp != NULL)
        ConDrvFinishIrp(ReadIrp, STATUS_PIPE_DISCONNECTED, 0);

    while (!IsListEmpty(&Failed))
    {
        Entry = RemoveHeadList(&Failed);
        Irp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
        ConDrvFinishIo(Irp, STATUS_PIPE_DISCONNECTED, 0);
    }
}

static
VOID
NTAPI
ConDrvCancelQueuedIo(
    _Inout_ PDEVICE_OBJECT DeviceObject,
    _Inout_ _IRQL_uses_cancel_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PCONDRV_IO_QUEUE Queue = ConDrvIoQueue(Stack);
    BOOLEAN Region;

    UNREFERENCED_PARAMETER(DeviceObject);

    IoReleaseCancelSpinLock(Irp->CancelIrql);

    Region = ConDrvAcquireLock(Queue->Lock, TRUE);
    ConDrvUnlinkEntry(&Irp->Tail.Overlay.ListEntry);
    ConDrvReleaseMessageBuffers(Irp, ConDrvIoInput(Stack));
    ConDrvReleaseMessageBuffers(Irp, ConDrvIoOutput(Stack));
    ConDrvReleaseLock(Queue->Lock, TRUE, Region);

    ConDrvFinishIo(Irp, STATUS_CANCELLED, 0);
}

static
VOID
NTAPI
ConDrvCancelWaitingRead(
    _Inout_ PDEVICE_OBJECT DeviceObject,
    _Inout_ _IRQL_uses_cancel_ PIRP Irp)
{
    PCONDRV_IO_QUEUE Queue = ConDrvIrpOwner(Irp);
    BOOLEAN Region;

    UNREFERENCED_PARAMETER(DeviceObject);

    IoReleaseCancelSpinLock(Irp->CancelIrql);

    Region = ConDrvAcquireLock(Queue->Lock, TRUE);
    Queue->ReadIrp = NULL;
    ConDrvReleaseLock(Queue->Lock, TRUE, Region);

    ConDrvFinishIrp(Irp, STATUS_CANCELLED, 0);
}
