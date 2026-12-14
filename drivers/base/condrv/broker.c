/*
 * PROJECT:     ReactOS Console Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Console broker that picks servers for new consoles
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "condrvp.h"

#define NDEBUG
#include <debug.h>

/* Tells user mode whether a console broker runs */
static
VOID
ConDrvPublishBroker(
    _In_ BOOLEAN Present)
{
    ULONG Value = CONDRV_SHARED_BROKER_BIT;

    Value |= Present ? CONDRV_SHARED_FLAG_SET : CONDRV_SHARED_FLAG_CLEAR;
    RtlSetSystemGlobalData(CONDRV_GLOBAL_CONSOLE_FLAGS, &Value, sizeof(Value));
}

/* Checks the creator holds SeTcbPrivilege */
static
BOOLEAN
ConDrvHasTcbPrivilege(
    _In_ PIRP Irp)
{
    PACCESS_STATE AccessState = IoGetCurrentIrpStackLocation(Irp)->Parameters.Create.SecurityContext->AccessState;
    PRIVILEGE_SET Privileges;

    Privileges.PrivilegeCount = 1;
    Privileges.Control = PRIVILEGE_SET_ALL_NECESSARY;
    Privileges.Privilege[0].Luid = SeExports->SeTcbPrivilege;
    Privileges.Privilege[0].Attributes = 0;

    return SePrivilegeCheck(&Privileges, &AccessState->SubjectSecurityContext, Irp->RequestorMode);
}

/**
 * @brief Drops a broker reference and frees the broker with the last one.
 */
static
VOID
ConDrvReleaseBroker(
    _In_ PCONDRV_BROKER Broker)
{
    BOOLEAN Region;

    if (InterlockedDecrement64(&Broker->References) > 0)
        return;

    Region = ConDrvAcquireLock(&ConDrvGlobals.BrokerListLock, TRUE);

    RemoveEntryList(&Broker->GlobalLink);
    if (IsListEmpty(&ConDrvGlobals.BrokerList))
        ConDrvPublishBroker(FALSE);

    ConDrvReleaseLock(&ConDrvGlobals.BrokerListLock, TRUE, Region);

    if (Broker->Silo != NULL)
        ObDereferenceObjectWithTag(Broker->Silo, CONDRV_TAG_SILO);

    ExFreePoolWithTag(Broker, 0);
}

/**
 * @brief Finds the broker of the current server silo and references it.
 */
static
PCONDRV_BROKER
ConDrvFindBroker(VOID)
{
    PVOID Silo = PsGetCurrentServerSilo();
    PCONDRV_BROKER Found = NULL;
    PCONDRV_BROKER Broker;
    PLIST_ENTRY Entry;
    LONG64 Count;

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusiveEx(&ConDrvGlobals.BrokerListLock, 0);

    for (Entry = ConDrvGlobals.BrokerList.Flink;
         (Entry != &ConDrvGlobals.BrokerList) && (Found == NULL);
         Entry = Entry->Flink)
    {
        Broker = CONTAINING_RECORD(Entry, CONDRV_BROKER, GlobalLink);
        if (Broker->Silo != Silo)
            continue;

        /* A broker on its way out cannot be picked up again */
        for (Count = Broker->References; Count != 0; Count = Broker->References)
        {
            if (InterlockedCompareExchange64(&Broker->References, Count + 1, Count) == Count)
            {
                Found = Broker;
                break;
            }
        }
    }

    ExReleasePushLockExclusiveEx(&ConDrvGlobals.BrokerListLock, 0);
    KeLeaveCriticalRegion();

    return Found;
}

/**
 * @brief Handles \Broker opens. Only TCB holders may act as broker.
 */
NTSTATUS
ConDrvOpenBroker(
    _Inout_ PIRP Irp,
    _In_ ULONG Parameter)
{
    PCONDRV_BROKER Broker;
    BOOLEAN Region;

    UNREFERENCED_PARAMETER(Parameter);

    if (!ConDrvHasTcbPrivilege(Irp))
        return ConDrvFinishIrp(Irp, STATUS_PRIVILEGE_NOT_HELD, 0);

    Broker = ExAllocatePool2(POOL_FLAG_PAGED | POOL_FLAG_USE_QUOTA, sizeof(*Broker), CONDRV_TAG_BROKER);
    if (Broker == NULL)
        return ConDrvFinishIrp(Irp, STATUS_INSUFFICIENT_RESOURCES, 0);

    RtlZeroMemory(Broker, sizeof(*Broker));
    Broker->Kind = ConDrvBrokerObject;
    Broker->References = 1;
    ConDrvInitializeQueue(&Broker->Queue, &Broker->Lock);

    Broker->Silo = PsGetCurrentServerSilo();
    if (Broker->Silo != NULL)
        ObReferenceObjectWithTag(Broker->Silo, CONDRV_TAG_SILO);

    Region = ConDrvAcquireLock(&ConDrvGlobals.BrokerListLock, TRUE);

    if (IsListEmpty(&ConDrvGlobals.BrokerList))
        ConDrvPublishBroker(TRUE);

    InsertHeadList(&ConDrvGlobals.BrokerList, &Broker->GlobalLink);

    ConDrvReleaseLock(&ConDrvGlobals.BrokerListLock, TRUE, Region);

    IoGetCurrentIrpStackLocation(Irp)->FileObject->FsContext = Broker;
    return ConDrvFinishIrp(Irp, STATUS_SUCCESS, 0);
}

/**
 * @brief Runs once the broker answered a connect message.
 *
 * The answer names the server, and the open goes on as a connection to it.
 */
static
NTSTATUS
NTAPI
ConDrvBrokerAnswered(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_opt_ PVOID Context)
{
    PCONDRV_SERVER Server;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(DeviceObject);

    ConDrvReleaseBroker(Context);

    if (Irp->PendingReturned)
        IoMarkIrpPending(Irp);

    if (!NT_SUCCESS(Irp->IoStatus.Status))
        return STATUS_SUCCESS;

    Server = (PCONDRV_SERVER)Irp->IoStatus.Information;
    Status = ConDrvStartConnection(Irp, Server, &IoGetCurrentIrpStackLocation(Irp)->FileObject->FsContext);
    ConDrvReleaseServer(Server);

    if (!NT_SUCCESS(Status))
    {
        Irp->IoStatus.Information = 0;
        Irp->IoStatus.Status = Status;
        return STATUS_SUCCESS;
    }

    /* The open now waits for the server instead */
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/**
 * @brief Handles \Connect opens with nothing to attach to by asking the broker.
 */
NTSTATUS
ConDrvStartBrokerConnection(
    _Inout_ PIRP Irp)
{
    PCONDRV_BROKER Broker;
    PEPROCESS Requestor;
    HANDLE ThreadId = NULL;
    PMDL ClientData = NULL;
    NTSTATUS Status;

    Requestor = ConDrvRequestorProcess(Irp);
    if (Requestor == NULL)
        return ConDrvFinishIrp(Irp, STATUS_INVALID_CID, 0);

    if (Irp->Tail.Overlay.Thread != NULL)
        ThreadId = PsGetThreadId(Irp->Tail.Overlay.Thread);

    Broker = ConDrvFindBroker();
    if (Broker == NULL)
        return ConDrvFinishIrp(Irp, STATUS_SERVER_DISABLED, 0);

    Status = ConDrvDescribeEa(Irp, CD_BROKER_EA_NAME, &ClientData);
    if (NT_SUCCESS(Status))
    {
        IoSetCompletionRoutine(Irp, ConDrvBrokerAnswered, Broker, TRUE, TRUE, TRUE);
        ConDrvPrepareIo(Irp,
                        &Broker->Queue,
                        CONSOLE_IO_CONNECT,
                        HandleToULong(PsGetProcessId(Requestor)),
                        (ULONG_PTR)ThreadId,
                        ClientData,
                        NULL);

        Status = ConDrvQueueIo(Irp, NULL);
        if (NT_SUCCESS(Status))
            return STATUS_PENDING;
    }

    ConDrvReleaseBroker(Broker);
    ConDrvFreeMdlChain(ClientData);
    return ConDrvFinishIrp(Irp, Status, 0);
}

/**
 * @brief Answers a broker connect message with a server that was opened for it.
 *
 * @param[in] BrokerHandle
 * Broker handle of the process that created the server.
 */
NTSTATUS
ConDrvHandServerToBroker(
    _In_ HANDLE BrokerHandle,
    _In_ PLUID Request,
    _In_ PCONDRV_SERVER Server,
    _In_ PEPROCESS Process)
{
    CD_IO_COMPLETE Completion;
    PFILE_OBJECT File = NULL;
    PCONDRV_BROKER Broker;
    KAPC_STATE ApcState;
    NTSTATUS Status;

    KeStackAttachProcess((PKPROCESS)Process, &ApcState);
    Status = ObReferenceObjectByHandle(BrokerHandle, 0, *IoFileObjectType, UserMode, (PVOID *)&File, NULL);
    KeUnstackDetachProcess(&ApcState);

    if (!NT_SUCCESS(Status))
        return Status;

    Broker = ConDrvFileObjectContext(File, ConDrvBrokerObject);
    if (Broker == NULL)
    {
        ObDereferenceObject(File);
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(&Completion, sizeof(Completion));
    Completion.Identifier = *Request;
    Completion.IoStatus.Status = STATUS_SUCCESS;
    Completion.IoStatus.Information = (ULONG_PTR)Server;

    /* The connect message carries this reference to its completion routine */
    ConDrvReferenceServer(Server);
    Status = ConDrvCompleteIo(&Broker->Queue, KernelMode, &Completion, sizeof(Completion));
    ObDereferenceObject(File);

    if (!NT_SUCCESS(Status))
    {
        ConDrvReleaseServer(Server);
        return Status;
    }

    return STATUS_SUCCESS;
}

/**
 * @brief Completes a broker message. A successful answer carries a server handle.
 */
static
NTSTATUS
ConDrvCompleteBrokerIo(
    _In_ PCONDRV_BROKER Broker,
    _In_ KPROCESSOR_MODE PreviousMode,
    _In_reads_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    CD_IO_COMPLETE Completion;
    PCONDRV_SERVER Server;
    PFILE_OBJECT File = NULL;
    NTSTATUS Status = STATUS_SUCCESS;

    if (Length != sizeof(Completion))
        return STATUS_INVALID_BUFFER_SIZE;

    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForRead(Buffer, sizeof(Completion), sizeof(ULONG));
            Completion = *(PCD_IO_COMPLETE)Buffer;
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

    /* Brokers never write into the client buffers */
    RtlZeroMemory(&Completion.Write, sizeof(Completion.Write));

    if (!NT_SUCCESS(Completion.IoStatus.Status))
        return ConDrvCompleteIo(&Broker->Queue, KernelMode, &Completion, sizeof(Completion));

    Status = ObReferenceObjectByHandle((HANDLE)Completion.IoStatus.Information,
                                       0,
                                       *IoFileObjectType,
                                       PreviousMode,
                                       (PVOID *)&File,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Server = ConDrvFileObjectContext(File, ConDrvServerObject);
    if (Server == NULL)
    {
        ObDereferenceObject(File);
        return STATUS_INVALID_PARAMETER;
    }

    Completion.IoStatus.Information = (ULONG_PTR)Server;
    ConDrvReferenceServer(Server);

    Status = ConDrvCompleteIo(&Broker->Queue, KernelMode, &Completion, sizeof(Completion));
    ObDereferenceObject(File);

    if (!NT_SUCCESS(Status))
    {
        ConDrvReleaseServer(Server);
        return Status;
    }

    return STATUS_SUCCESS;
}

NTSTATUS
ConDrvBrokerIoctl(
    _In_ PCONDRV_BROKER Broker,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);

    if (Stack->Parameters.DeviceIoControl.IoControlCode != IOCTL_CONDRV_READ_IO)
        return ConDrvFinishIrp(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);

    return ConDrvWaitForIo(&Broker->Queue, Irp);
}

/**
 * @brief Broker control requests that complete without an IRP.
 */
BOOLEAN
ConDrvBrokerFastIoctl(
    _In_ PCONDRV_BROKER Broker,
    _In_opt_ PVOID InputBuffer,
    _In_ ULONG InputLength,
    _In_opt_ PVOID OutputBuffer,
    _In_ ULONG OutputLength,
    _In_ ULONG IoControlCode,
    _Out_ PIO_STATUS_BLOCK IoStatus)
{
    UNREFERENCED_PARAMETER(OutputBuffer);
    UNREFERENCED_PARAMETER(OutputLength);

    IoStatus->Information = 0;

    switch (IoControlCode)
    {
        case IOCTL_CONDRV_READ_IO:
            if (InputLength == 0)
                return FALSE;

            if (InputLength != sizeof(CD_IO_COMPLETE))
            {
                IoStatus->Status = STATUS_INVALID_BUFFER_SIZE;
                return TRUE;
            }

            ConDrvCompleteBrokerIo(Broker, ExGetPreviousMode(), InputBuffer, InputLength);
            return FALSE;

        case IOCTL_CONDRV_COMPLETE_IO:
            IoStatus->Status = ConDrvCompleteBrokerIo(Broker, ExGetPreviousMode(), InputBuffer, InputLength);
            return TRUE;

        case IOCTL_CONDRV_READ_INPUT:
            IoStatus->Status = ConDrvReadInput(&Broker->Queue,
                                               ExGetPreviousMode(),
                                               InputBuffer,
                                               InputLength,
                                               &IoStatus->Information);
            return TRUE;

        case IOCTL_CONDRV_DISCONNECT_PIPE:
            ConDrvDisconnectQueue(&Broker->Queue);
            IoStatus->Status = STATUS_SUCCESS;
            return TRUE;

        default:
            return FALSE;
    }
}

NTSTATUS
ConDrvBrokerCleanup(
    _In_ PCONDRV_BROKER Broker,
    _Inout_ PIRP Irp)
{
    ConDrvDisconnectQueue(&Broker->Queue);
    return ConDrvFinishIrp(Irp, STATUS_SUCCESS, 0);
}

NTSTATUS
ConDrvBrokerClose(
    _In_ PCONDRV_BROKER Broker,
    _Inout_ PIRP Irp)
{
    ConDrvReleaseBroker(Broker);
    return ConDrvFinishIrp(Irp, STATUS_SUCCESS, 0);
}
