/*
 * PROJECT:     ReactOS Console Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Console input, output and screen buffer handles
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "condrvp.h"

#define NDEBUG
#include <debug.h>

/* Name of the extended attribute whose value follows a create object message */
#define CONDRV_CREATE_OBJECT_EA_NAME    ""

/* Lives until the server answers a create object message */
typedef struct _CONDRV_CREATE_REQUEST
{
    PCONDRV_CLIENT Client;
    CD_CREATE_OBJECT_INFORMATION Info;
} CONDRV_CREATE_REQUEST, *PCONDRV_CREATE_REQUEST;

static
PCONDRV_CLIENT
ConDrvAllocateClient(VOID)
{
    PCONDRV_CLIENT Client;

    Client = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(*Client), CONDRV_TAG_CLIENT);
    if (Client == NULL)
        return NULL;

    RtlZeroMemory(Client, sizeof(*Client));
    Client->Kind = ConDrvClientObject;
    return Client;
}

static
VOID
ConDrvFreeClient(
    _In_ PCONDRV_CLIENT Client)
{
    if (Client->Server != NULL)
        ConDrvReleaseServer(Client->Server);

    if (Client->InputEvent != NULL)
        ObDereferenceObject(Client->InputEvent);

    ExFreePoolWithTag(Client, 0);
}

/* Makes a client the context of its file object, which waits on the input event */
static
VOID
ConDrvBindClient(
    _In_ PFILE_OBJECT FileObject,
    _In_ PCONDRV_CLIENT Client)
{
    FileObject->FsContext = Client;
    FileObject->FsContext2 = Client->InputEvent;
    FileObject->Flags |= FO_INDIRECT_WAIT_OBJECT;
}

/* Gets the input event of a server with a reference, or NULL before the server set one */
static
PKEVENT
ConDrvGetInputEvent(
    _In_ PCONDRV_SERVER Server,
    _In_ BOOLEAN Reference)
{
    PKEVENT Event;

    KeEnterCriticalRegion();
    ExAcquirePushLockSharedEx(&Server->Lock, 0);

    Event = Server->InputEvent;
    if ((Event != NULL) && Reference)
        ObReferenceObject(Event);

    ExReleasePushLockSharedEx(&Server->Lock, 0);
    KeLeaveCriticalRegion();

    return Event;
}

/**
 * @brief Translates the access a client asks for into generic rights for the server.
 */
static
NTSTATUS
ConDrvTranslateClientAccess(
    _In_ ACCESS_MASK DesiredAccess,
    _Out_ PACCESS_MASK Generic)
{
    ACCESS_MASK Result = 0;

    if ((DesiredAccess & FILE_GENERIC_READ) == FILE_GENERIC_READ)
        Result |= GENERIC_READ;

    if ((DesiredAccess & FILE_GENERIC_WRITE) == FILE_GENERIC_WRITE)
        Result |= GENERIC_WRITE;

    if (DesiredAccess & CONDRV_CLIENT_ACCESS_DENIED_MASK)
        return STATUS_ACCESS_DENIED;

    if ((DesiredAccess & FILE_GENERIC_EXECUTE) == FILE_GENERIC_EXECUTE)
        Result |= GENERIC_EXECUTE;

    *Generic = Result;
    return STATUS_SUCCESS;
}

/**
 * @brief Handles \Input and \Output opens.
 *
 * These stand for the current input or output of the console the caller is
 * attached to, or of the server they are opened relative to.
 */
NTSTATUS
ConDrvOpenDefaultClient(
    _Inout_ PIRP Irp,
    _In_ ULONG Parameter)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PFILE_OBJECT Related = Stack->FileObject->RelatedFileObject;
    PCONDRV_CONNECTION Connection = NULL;
    PFILE_OBJECT File = NULL;
    PCONDRV_SERVER Server;
    PCONDRV_CLIENT Client;
    PEPROCESS Requestor;
    PKEVENT Event;

    Requestor = ConDrvRequestorProcess(Irp);
    if (Requestor == NULL)
        return ConDrvFinishIrp(Irp, STATUS_INVALID_CID, 0);

    if (Stack->Parameters.Create.SecurityContext->DesiredAccess & CONDRV_CLIENT_ACCESS_DENIED_MASK)
        return ConDrvFinishIrp(Irp, STATUS_ACCESS_DENIED, 0);

    Server = ConDrvFileObjectContext(Related, ConDrvServerObject);
    if (Server != NULL)
    {
        File = Related;
        ObReferenceObject(File);
    }
    else
    {
        if (!NT_SUCCESS(ConDrvFindProcessConnection(&File, &Connection, Irp, Requestor)))
            return ConDrvFinishIrp(Irp, STATUS_INVALID_HANDLE, 0);

        Server = Connection->Server;
    }

    Event = ConDrvGetInputEvent(Server, TRUE);
    if (Event == NULL)
    {
        ObDereferenceObject(File);
        return ConDrvFinishIrp(Irp, STATUS_INVALID_DEVICE_STATE, 0);
    }

    Client = ConDrvAllocateClient();
    if (Client == NULL)
    {
        ObDereferenceObject(File);
        ObDereferenceObject(Event);
        return ConDrvFinishIrp(Irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    }

    Client->Object = Parameter;
    Client->InputEvent = Event;

    /* Kernel clients use the shared connection of the server rather than their own */
    if ((Connection != NULL) && PsIsSystemProcess(Connection->Process))
    {
        Client->Flags = CONDRV_CLIENT_KERNEL_CONNECTION;
        Client->Server = Server;
        ConDrvReferenceServer(Server);
    }

    ConDrvBindClient(Stack->FileObject, Client);
    ObDereferenceObject(File);
    return ConDrvFinishIrp(Irp, STATUS_SUCCESS, 0);
}

/**
 * @brief Runs once the server answered a create object message.
 *
 * The server hands back its handle for the new object as the information.
 */
static
NTSTATUS
NTAPI
ConDrvClientCreated(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_opt_ PVOID Context)
{
    PCONDRV_CREATE_REQUEST Request = Context;
    PCONDRV_CLIENT Client = Request->Client;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (!NT_SUCCESS(Irp->IoStatus.Status))
    {
        ConDrvFreeClient(Client);
    }
    else
    {
        Client->Object = Irp->IoStatus.Information;
        Irp->IoStatus.Information = FILE_CREATED;
    }

    ExFreePoolWithTag(Request, 0);

    if (Irp->PendingReturned)
        IoMarkIrpPending(Irp);

    return STATUS_SUCCESS;
}

/**
 * @brief Handles \Console, \CurrentIn, \CurrentOut and \ScreenBuffer opens.
 *
 * The server creates an object of its own for these and the client keeps
 * the handle it answers with.
 */
NTSTATUS
ConDrvOpenClient(
    _Inout_ PIRP Irp,
    _In_ ULONG Parameter)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PCONDRV_CREATE_REQUEST Request = NULL;
    PCONDRV_CONNECTION Connection = NULL;
    PCONDRV_CLIENT Client = NULL;
    PFILE_OBJECT File = NULL;
    PMDL Message = NULL;
    PMDL Extra = NULL;
    PEPROCESS Requestor;
    PKEVENT Event;
    NTSTATUS Status;

    Requestor = ConDrvRequestorProcess(Irp);
    if (Requestor == NULL)
    {
        Status = STATUS_INVALID_CID;
        goto Failed;
    }

    Request = ExAllocatePool2(POOL_FLAG_NON_PAGED | POOL_FLAG_USE_QUOTA, sizeof(*Request), CONDRV_TAG_CONTEXT);
    if (Request == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Failed;
    }

    Status = ConDrvFindProcessConnection(&File, &Connection, Irp, Requestor);
    if (!NT_SUCCESS(Status))
        goto Failed;

    Event = ConDrvGetInputEvent(Connection->Server, FALSE);
    if (Event == NULL)
    {
        Status = STATUS_INVALID_DEVICE_STATE;
        goto Failed;
    }

    Request->Info.ObjectType = Parameter;
    if (Parameter == CD_IO_OBJECT_TYPE_NEW_OUTPUT)
        Request->Info.ShareMode = Stack->Parameters.Create.ShareAccess;
    else
        Request->Info.ShareMode = FILE_SHARE_READ | FILE_SHARE_WRITE;

    Status = ConDrvTranslateClientAccess(Stack->Parameters.Create.SecurityContext->DesiredAccess,
                                         &Request->Info.DesiredAccess);
    if (!NT_SUCCESS(Status))
        goto Failed;

    Message = IoAllocateMdl(&Request->Info, sizeof(Request->Info), FALSE, TRUE, NULL);
    if (Message == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Failed;
    }

    MmBuildMdlForNonPagedPool(Message);

    Status = ConDrvDescribeEa(Irp, CONDRV_CREATE_OBJECT_EA_NAME, &Extra);
    if (!NT_SUCCESS(Status))
        goto Failed;

    Message->Next = Extra;

    Client = ConDrvAllocateClient();
    if (Client == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Failed;
    }

    Request->Client = Client;
    Client->Server = Connection->Server;
    ConDrvReferenceServer(Connection->Server);
    Client->InputEvent = Event;
    ObReferenceObject(Event);

    Client->Flags = CONDRV_CLIENT_SERVER_OBJECT;
    if (PsIsSystemProcess(Connection->Process))
        Client->Flags |= CONDRV_CLIENT_KERNEL_CONNECTION;

    ConDrvBindClient(Stack->FileObject, Client);

    IoSetCompletionRoutine(Irp, ConDrvClientCreated, Request, TRUE, TRUE, TRUE);
    ConDrvPrepareIo(Irp,
                    &Connection->Server->Queue,
                    CONSOLE_IO_CREATE_OBJECT,
                    Connection->Info.Process,
                    Parameter,
                    Message,
                    NULL);

    Status = ConDrvQueueIo(Irp, NULL);
    if (NT_SUCCESS(Status))
    {
        ObDereferenceObject(File);
        return STATUS_PENDING;
    }

Failed:
    ConDrvFreeMdlChain(Message);

    if (File != NULL)
        ObDereferenceObject(File);

    if (Request != NULL)
        ExFreePoolWithTag(Request, 0);

    if (Client != NULL)
        ConDrvFreeClient(Client);

    return ConDrvFinishIrp(Irp, Status, 0);
}

/**
 * @brief Works out which server, process and object a client message goes to.
 *
 * @param[out] Target
 * Its File member, when set, holds a referenced connection file object.
 */
static
NTSTATUS
ConDrvResolveClient(
    _In_ PCONDRV_CLIENT Client,
    _In_ PIRP Irp,
    _Out_ PCONDRV_TARGET Target)
{
    PCONDRV_CONNECTION Connection = NULL;
    PFILE_OBJECT File = NULL;
    PEPROCESS Requestor;
    NTSTATUS Status;

    Target->File = NULL;

    if (Client->Flags & CONDRV_CLIENT_KERNEL_CONNECTION)
    {
        Connection = Client->Server->KernelConnection;
        if (Connection == NULL)
            return STATUS_INVALID_HANDLE;
    }
    else
    {
        Requestor = IoGetRequestorProcess(Irp);
        if (Requestor == NULL)
            return STATUS_INVALID_CID;

        Status = ConDrvFindProcessConnection(&File, &Connection, NULL, Requestor);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    /* A handle made for one console is no good on another */
    if ((Client->Server != NULL) && (Client->Server != Connection->Server))
    {
        if (File != NULL)
            ObDereferenceObject(File);

        return STATUS_INVALID_HANDLE;
    }

    Target->Server = Connection->Server;
    Target->Process = Connection->Info.Process;
    Target->File = File;

    if (Client->Flags & CONDRV_CLIENT_SERVER_OBJECT)
        Target->Object = Client->Object;
    else if (Client->Object == CD_IO_OBJECT_TYPE_CURRENT_INPUT)
        Target->Object = Connection->Info.Input;
    else
        Target->Object = Connection->Info.Output;

    return STATUS_SUCCESS;
}

/**
 * @brief Queues a raw client message and completes the IRP if that fails.
 */
static
NTSTATUS
ConDrvSendClientMessage(
    _In_ PCONDRV_CLIENT Client,
    _Inout_ PIRP Irp,
    _In_ UCHAR Function,
    _In_opt_ PMDL InputMdl,
    _In_opt_ PMDL OutputMdl)
{
    CONDRV_TARGET Target;
    NTSTATUS Status;

    Status = ConDrvResolveClient(Client, Irp, &Target);
    if (NT_SUCCESS(Status))
    {
        ConDrvPrepareIo(Irp, &Target.Server->Queue, Function, Target.Process, Target.Object, InputMdl, OutputMdl);

        /* The message keeps the connection file referenced until it completes */
        Status = ConDrvQueueIo(Irp, Target.File);
        if (NT_SUCCESS(Status))
            return STATUS_PENDING;

        if (Target.File != NULL)
            ObDereferenceObject(Target.File);
    }

    return ConDrvFinishIrp(Irp, Status, 0);
}

NTSTATUS
ConDrvClientRead(
    _In_ PCONDRV_CLIENT Client,
    _Inout_ PIRP Irp)
{
    return ConDrvSendClientMessage(Client, Irp, CONSOLE_IO_RAW_READ, NULL, Irp->MdlAddress);
}

NTSTATUS
ConDrvClientWrite(
    _In_ PCONDRV_CLIENT Client,
    _Inout_ PIRP Irp)
{
    return ConDrvSendClientMessage(Client, Irp, CONSOLE_IO_RAW_WRITE, Irp->MdlAddress, NULL);
}

NTSTATUS
ConDrvClientFlush(
    _In_ PCONDRV_CLIENT Client,
    _Inout_ PIRP Irp)
{
    return ConDrvSendClientMessage(Client, Irp, CONSOLE_IO_RAW_FLUSH, NULL, NULL);
}

/**
 * @brief Sends a user defined message described by IOCTL_CONDRV_ISSUE_USER_IO.
 *
 * Locks the caller buffers listed in the request. The IRP is not completed
 * on failure.
 *
 * @return STATUS_PENDING once the message is queued.
 */
NTSTATUS
ConDrvSubmitUserIo(
    _In_ PCONDRV_SERVER Server,
    _In_opt_ PFILE_OBJECT File,
    _Inout_ PIRP Irp,
    _In_ ULONG_PTR Process,
    _In_ ULONG_PTR Object)
{
    PCD_USER_DEFINED_IO Request = Irp->AssociatedIrp.SystemBuffer;
    ULONG Length = IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.InputBufferLength;
    PMDL InputChain = NULL;
    PMDL OutputChain = NULL;
    PEPROCESS Requestor;
    ULONG Count;
    NTSTATUS Status;

    /* The buffers are locked in the context of the caller */
    Requestor = ConDrvRequestorProcess(Irp);
    if ((Requestor != PsGetCurrentProcess()) && !PsIsSystemProcess(Requestor))
        return STATUS_INVALID_PARAMETER;

    if (Length < FIELD_OFFSET(CD_USER_DEFINED_IO, Buffers))
        return STATUS_INVALID_BUFFER_SIZE;

    Count = Request->InputCount + Request->OutputCount;
    if ((Count < Request->InputCount) || (Count > (MAXULONG / sizeof(CD_IO_BUFFER)) - 1))
        return STATUS_INTEGER_OVERFLOW;

    if (Length < (Count + 1) * sizeof(CD_IO_BUFFER))
        return STATUS_INVALID_BUFFER_SIZE;

    Status = ConDrvLockBuffers(&InputChain,
                               Request->Buffers,
                               Request->InputCount,
                               Irp->RequestorMode,
                               IoReadAccess);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ConDrvLockBuffers(&OutputChain,
                               &Request->Buffers[Request->InputCount],
                               Request->OutputCount,
                               Irp->RequestorMode,
                               IoWriteAccess);
    if (!NT_SUCCESS(Status))
    {
        ConDrvFreeMdlChain(InputChain);
        return Status;
    }

    ConDrvPrepareIo(Irp, &Server->Queue, CONSOLE_IO_USER_DEFINED, Process, Object, InputChain, OutputChain);

    Status = ConDrvQueueIo(Irp, File);
    if (!NT_SUCCESS(Status))
    {
        ConDrvFreeMdlChain(InputChain);
        ConDrvFreeMdlChain(OutputChain);
        return Status;
    }

    return STATUS_PENDING;
}

/**
 * @brief Sends a user defined message for a client object. Completes the IRP on failure.
 */
NTSTATUS
ConDrvClientUserIo(
    _In_ PCONDRV_CLIENT Client,
    _Inout_ PIRP Irp)
{
    CONDRV_TARGET Target;
    NTSTATUS Status;

    Status = ConDrvResolveClient(Client, Irp, &Target);
    if (NT_SUCCESS(Status))
    {
        Status = ConDrvSubmitUserIo(Target.Server, Target.File, Irp, Target.Process, Target.Object);
        if (NT_SUCCESS(Status))
            return Status;

        if (Target.File != NULL)
            ObDereferenceObject(Target.File);
    }

    return ConDrvFinishIrp(Irp, Status, 0);
}

NTSTATUS
ConDrvClientIoctl(
    _In_ PCONDRV_CLIENT Client,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);

    if (Stack->Parameters.DeviceIoControl.IoControlCode != IOCTL_CONDRV_ISSUE_USER_IO)
        return ConDrvFinishIrp(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);

    if (!(Stack->FileObject->Flags & FO_SYNCHRONOUS_IO))
        return ConDrvFinishIrp(Irp, STATUS_INVALID_PARAMETER, 0);

    return ConDrvClientUserIo(Client, Irp);
}

/**
 * @brief Tells the server to drop its object for a client handle, then frees the client.
 */
NTSTATUS
ConDrvClientClose(
    _In_ PCONDRV_CLIENT Client,
    _Inout_ PIRP Irp)
{
    PIRP Message;
    NTSTATUS Status;

    if (!(Client->Flags & CONDRV_CLIENT_SERVER_OBJECT))
    {
        ConDrvFreeClient(Client);
        return ConDrvFinishIrp(Irp, STATUS_SUCCESS, 0);
    }

    /* Without memory for a new IRP the close request itself carries the message */
    Message = ConDrvAllocateMessageIrp(Irp);
    ConDrvPrepareIo(Message, &Client->Server->Queue, CONSOLE_IO_CLOSE_OBJECT, 0, Client->Object, NULL, NULL);
    Status = ConDrvQueueIo(Message, NULL);

    ConDrvFreeClient(Client);

    if (Message == Irp)
    {
        if (NT_SUCCESS(Status))
            return STATUS_PENDING;
    }
    else if (!NT_SUCCESS(Status))
    {
        IoFreeIrp(Message);
    }

    return ConDrvFinishIrp(Irp, STATUS_SUCCESS, 0);
}
