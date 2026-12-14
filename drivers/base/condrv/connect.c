/*
 * PROJECT:     ReactOS Console Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Client connections to a console server
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "condrvp.h"

#define NDEBUG
#include <debug.h>

/* Lives until the server answers a connect message */
typedef struct _CONDRV_CONNECT_REQUEST
{
    PCONDRV_CONNECTION Connection;
    CD_CONNECTION_INFORMATION Info;
} CONDRV_CONNECT_REQUEST, *PCONDRV_CONNECT_REQUEST;

/*
 * Lives until the server answers the connect message of a shared kernel
 * connection. The completion routine holds it, and so does anyone cancelling
 * the message, so the IRP outlives both. It keeps a server reference.
 */
typedef struct _CONDRV_KERNEL_REQUEST
{
    PCONDRV_SERVER Server;
    PCONDRV_CONNECTION Connection;
    PIRP Irp;
    volatile LONG Holders;
} CONDRV_KERNEL_REQUEST, *PCONDRV_KERNEL_REQUEST;

static DRIVER_CANCEL ConDrvCancelKernelWaiter;

/**
 * @brief Unlinks a connection from its server and frees it.
 */
VOID
ConDrvDeleteConnection(
    _In_ PCONDRV_CONNECTION Connection)
{
    PCONDRV_SERVER Server = Connection->Server;
    BOOLEAN Region;

    if (Server != NULL)
    {
        Region = ConDrvAcquireLock(&Server->Lock, TRUE);
        ConDrvUnlinkEntry(&Connection->ServerLink);
        ConDrvReleaseLock(&Server->Lock, TRUE, Region);

        ConDrvReleaseServer(Server);
    }

    if (Connection->Process != NULL)
        ObDereferenceObject(Connection->Process);

    ExFreePoolWithTag(Connection, 0);
}

/**
 * @brief Runs once the server answered a connect message.
 *
 * On success the connection joins the server, otherwise it is freed and the
 * file object no longer points at it.
 */
static
NTSTATUS
NTAPI
ConDrvConnectionAnswered(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_opt_ PVOID Context)
{
    PCONDRV_CONNECT_REQUEST Request = Context;
    PCONDRV_CONNECTION Connection = Request->Connection;
    PCONDRV_SERVER Server = Connection->Server;
    PFILE_OBJECT FileObject;
    BOOLEAN Region;

    UNREFERENCED_PARAMETER(DeviceObject);

    ConDrvReferenceServer(Server);

    if (!NT_SUCCESS(Irp->IoStatus.Status))
    {
        /* Kernel connections have no file object of their own yet */
        FileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;
        if (FileObject != NULL)
            FileObject->FsContext = NULL;

        ConDrvDeleteConnection(Connection);
    }
    else
    {
        if (Irp->IoStatus.Information == sizeof(Request->Info))
            Connection->Info = Request->Info;

        Region = ConDrvAcquireLock(&Server->Lock, TRUE);
        InsertTailList(&Server->Connections, &Connection->ServerLink);
        ConDrvReleaseLock(&Server->Lock, TRUE, Region);
    }

    ExFreePoolWithTag(Request, 0);

    if (Irp->PendingReturned)
        IoMarkIrpPending(Irp);

    ConDrvReleaseServer(Server);
    return STATUS_SUCCESS;
}

/**
 * @brief Creates a connection object and sends the connect message to the server.
 *
 * @param[out] Slot
 * Receives the new connection as soon as it exists.
 *
 * @return STATUS_PENDING once the message is queued.
 */
NTSTATUS
ConDrvStartConnection(
    _Inout_ PIRP Irp,
    _In_ PCONDRV_SERVER Server,
    _Out_ PVOID *Slot)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PCONDRV_CONNECT_REQUEST Request = NULL;
    PCONDRV_CONNECTION Connection;
    PMDL ServerData = NULL;
    PMDL Answer = NULL;
    PEPROCESS Process;
    HANDLE ThreadId = NULL;
    POOL_FLAGS Flags;
    BOOLEAN SystemProcess;
    NTSTATUS Status;

    Process = ConDrvRequestorProcess(Irp);
    if (Process == NULL)
        return STATUS_INVALID_CID;

    if (Irp->Tail.Overlay.Thread != NULL)
        ThreadId = PsGetThreadId(Irp->Tail.Overlay.Thread);

    /* Whatever the client put in the "server" attribute goes to the server as is */
    Status = ConDrvDescribeEa(Irp, CD_SERVER_EA_NAME, &ServerData);
    if (!NT_SUCCESS(Status))
        return Status;

    SystemProcess = PsIsSystemProcess(Process);

    Flags = (KeGetCurrentIrql() > APC_LEVEL) ? POOL_FLAG_NON_PAGED : POOL_FLAG_PAGED;
    if (!SystemProcess)
        Flags |= POOL_FLAG_USE_QUOTA;

    Connection = ExAllocatePool2(Flags, sizeof(*Connection), CONDRV_TAG_CONNECTION);
    if (Connection == NULL)
    {
        ConDrvFreeMdlChain(ServerData);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory(Connection, sizeof(*Connection));
    Connection->Kind = ConDrvConnectionObject;
    InitializeListHead(&Connection->ServerLink);
    Connection->Server = Server;
    ConDrvReferenceServer(Server);
    Connection->Process = Process;
    ObReferenceObject(Process);
    *Slot = Connection;

    /* The first client to connect from outside the system decides who else may */
    if ((Server->SecurityDescriptor == NULL) && !PsIsSystemProcess(Process))
    {
        Status = ConDrvAssignServerSecurity(&Server->SecurityDescriptor,
                                            Stack->Parameters.Create.SecurityContext->AccessState);
        if (!NT_SUCCESS(Status))
            goto Failed;
    }

    Flags = POOL_FLAG_NON_PAGED;
    if (!PsIsSystemProcess(Process))
        Flags |= POOL_FLAG_USE_QUOTA;

    Request = ExAllocatePool2(Flags, sizeof(*Request), CONDRV_TAG_CONTEXT);
    if (Request == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Failed;
    }

    Request->Connection = Connection;

    Answer = IoAllocateMdl(&Request->Info, sizeof(Request->Info), FALSE, TRUE, NULL);
    if (Answer == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Failed;
    }

    MmBuildMdlForNonPagedPool(Answer);

    IoSetCompletionRoutine(Irp, ConDrvConnectionAnswered, Request, TRUE, TRUE, TRUE);
    ConDrvPrepareIo(Irp,
                    &Server->Queue,
                    CONSOLE_IO_CONNECT,
                    HandleToULong(PsGetProcessId(Process)),
                    (ULONG_PTR)ThreadId,
                    ServerData,
                    Answer);

    Status = ConDrvQueueIo(Irp, NULL);
    if (NT_SUCCESS(Status))
        return STATUS_PENDING;

Failed:
    ConDrvDeleteConnection(Connection);

    if (Request != NULL)
        ExFreePoolWithTag(Request, 0);

    ConDrvFreeMdlChain(ServerData);
    ConDrvFreeMdlChain(Answer);
    return Status;
}

/**
 * @brief Gets the connection a file object stands for if it belongs to a process.
 */
static
PCONDRV_CONNECTION
ConDrvConnectionOfFile(
    _In_opt_ PFILE_OBJECT FileObject,
    _In_ PEPROCESS Process)
{
    PCONDRV_CONNECTION Connection;

    Connection = ConDrvFileObjectContext(FileObject, ConDrvConnectionObject);
    if ((Connection == NULL) || (Connection->Process != Process))
        return NULL;

    return Connection;
}

/**
 * @brief Reads the console handle out of the process parameters. The caller is attached.
 */
static
HANDLE
ConDrvReadConsoleHandle(
    _In_ PEPROCESS Process)
{
    PRTL_USER_PROCESS_PARAMETERS Parameters;
#ifdef _WIN64
    ULONG_PTR Peb32;
    ULONG_PTR Parameters32;

    /* WoW64 processes keep their own 32 bit parameter block */
    Peb32 = (ULONG_PTR)PsGetProcessWow64Process(Process);
    if (Peb32 != 0)
    {
        Parameters32 = *(PULONG)(Peb32 + CONDRV_PEB32_PARAMETERS_OFFSET);
        ProbeForRead((PVOID)Parameters32, CONDRV_PROCESS_PARAMETERS32_SIZE, sizeof(ULONG));
        return ULongToHandle(*(PULONG)(Parameters32 + CONDRV_PARAMETERS32_CONSOLE_OFFSET));
    }
#endif

    Parameters = ((PPEB)PsGetProcessPeb(Process))->ProcessParameters;
    ProbeForRead(Parameters, CONDRV_PROCESS_PARAMETERS_SIZE, sizeof(ULONG));
    return Parameters->ConsoleHandle;
}

/**
 * @brief Finds the connection a process uses for its console.
 *
 * A connection the create request is relative to wins. Otherwise the console
 * handle in the process parameters must refer to a connection of that process.
 *
 * @param[out] File
 * Receives a referenced file object for the connection.
 */
NTSTATUS
ConDrvFindProcessConnection(
    _Out_ PFILE_OBJECT *File,
    _Out_ PCONDRV_CONNECTION *Connection,
    _In_opt_ PIRP Irp,
    _In_ PEPROCESS Process)
{
    PFILE_OBJECT Related;
    PFILE_OBJECT Object = NULL;
    PCONDRV_CONNECTION Found;
    KAPC_STATE ApcState;
    HANDLE Handle = NULL;
    NTSTATUS Status = STATUS_SUCCESS;

    if (Irp != NULL)
    {
        Related = IoGetCurrentIrpStackLocation(Irp)->FileObject->RelatedFileObject;
        Found = ConDrvConnectionOfFile(Related, Process);
        if (Found != NULL)
        {
            ObReferenceObject(Related);
            *Connection = Found;
            *File = Related;
            return STATUS_SUCCESS;
        }
    }

    if (PsIsSystemProcess(Process))
        return STATUS_NOT_SUPPORTED;

    Status = PsAcquireProcessExitSynchronization(Process);
    if (!NT_SUCCESS(Status))
        return Status;

    KeStackAttachProcess((PKPROCESS)Process, &ApcState);

    _SEH2_TRY
    {
        Handle = ConDrvReadConsoleHandle(Process);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (NT_SUCCESS(Status))
    {
        Status = ObReferenceObjectByHandle(Handle,
                                           0,
                                           *IoFileObjectType,
                                           UserMode,
                                           (PVOID *)&Object,
                                           NULL);
    }

    KeUnstackDetachProcess(&ApcState);
    PsReleaseProcessExitSynchronization(Process);

    if (!NT_SUCCESS(Status))
        return Status;

    Found = ConDrvConnectionOfFile(Object, Process);
    if (Found == NULL)
    {
        ObDereferenceObject(Object);
        return STATUS_UNSUCCESSFUL;
    }

    *Connection = Found;
    *File = Object;
    return STATUS_SUCCESS;
}

/**
 * @brief Resolves the server another process is attached to.
 *
 * @param[in] ProcessId
 * The process, or (HANDLE)-1 for the parent of the requestor.
 *
 * @param[out] Server
 * Receives a referenced server.
 */
static
NTSTATUS
ConDrvFindAttachServer(
    _Out_ PCONDRV_SERVER *Server,
    _In_ PIRP Irp,
    _In_ HANDLE ProcessId)
{
    OBJECT_ATTRIBUTES Attributes;
    CLIENT_ID ClientId;
    HANDLE ProcessHandle = NULL;
    PEPROCESS Requestor;
    PEPROCESS Target = NULL;
    PFILE_OBJECT File = NULL;
    PCONDRV_CONNECTION Connection = NULL;
    NTSTATUS Status;

    Requestor = ConDrvRequestorProcess(Irp);
    if (Requestor == NULL)
        return STATUS_INVALID_CID;

    ClientId.UniqueThread = NULL;
    if (ProcessId == (HANDLE)-1)
        ClientId.UniqueProcess = PsGetProcessInheritedFromUniqueProcessId(Requestor);
    else
        ClientId.UniqueProcess = ProcessId;

    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE | OBJ_FORCE_ACCESS_CHECK, NULL, NULL);

    Status = ZwOpenProcess(&ProcessHandle, PROCESS_QUERY_LIMITED_INFORMATION, &Attributes, &ClientId);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ObReferenceObjectByHandle(ProcessHandle,
                                       PROCESS_QUERY_LIMITED_INFORMATION,
                                       NULL,
                                       KernelMode,
                                       (PVOID *)&Target,
                                       NULL);
    ZwClose(ProcessHandle);

    if (!NT_SUCCESS(Status))
        return Status;

    /* Consoles do not cross sessions unless the system asks */
    if ((PsGetProcessSessionId(Target) != PsGetProcessSessionId(Requestor)) &&
        !PsIsSystemProcess(Requestor))
    {
        ObDereferenceObject(Target);
        return STATUS_ACCESS_DENIED;
    }

    Status = ConDrvFindProcessConnection(&File, &Connection, Irp, Target);
    ObDereferenceObject(Target);

    if (!NT_SUCCESS(Status))
        return Status;

    *Server = Connection->Server;
    ConDrvReferenceServer(Connection->Server);
    ObDereferenceObject(File);
    return STATUS_SUCCESS;
}

/**
 * @brief Gets the process id of an "attach" extended attribute.
 * @return FALSE when the attribute is absent.
 */
static
BOOLEAN
ConDrvGetAttachEa(
    _In_ PIRP Irp,
    _Out_ PNTSTATUS Status,
    _Out_ PHANDLE ProcessId)
{
    PFILE_FULL_EA_INFORMATION Ea;

    Ea = ConDrvFindEa(Irp->AssociatedIrp.SystemBuffer, CD_ATTACH_EA_NAME);
    if (Ea == NULL)
        return FALSE;

    if (Ea->EaValueLength != sizeof(CD_ATTACH_INFORMATION64))
    {
        *Status = STATUS_INVALID_PARAMETER;
        return TRUE;
    }

    *ProcessId = (HANDLE)(ULONG_PTR)*(ULONG64 UNALIGNED *)&Ea->EaName[Ea->EaNameLength + 1];
    *Status = STATUS_SUCCESS;
    return TRUE;
}

/**
 * @brief Handles \Connect opens.
 *
 * With an "attach" attribute the caller joins the console of another
 * process, relative to a reference handle it joins that server, and with
 * neither the console broker picks the server.
 */
NTSTATUS
ConDrvOpenConnect(
    _Inout_ PIRP Irp,
    _In_ ULONG Parameter)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PACCESS_STATE AccessState = Stack->Parameters.Create.SecurityContext->AccessState;
    PFILE_OBJECT Related = Stack->FileObject->RelatedFileObject;
    PCONDRV_REFERENCE Reference;
    PCONDRV_SERVER Server = NULL;
    KPROCESSOR_MODE AccessMode;
    HANDLE ProcessId = NULL;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Parameter);

    if (ConDrvGetAttachEa(Irp, &Status, &ProcessId))
    {
        if (!NT_SUCCESS(Status))
            return ConDrvFinishIrp(Irp, Status, 0);

        Status = ConDrvFindAttachServer(&Server, Irp, ProcessId);
        if (!NT_SUCCESS(Status))
            return ConDrvFinishIrp(Irp, Status, 0);

        AccessMode = (Stack->Flags & SL_FORCE_ACCESS_CHECK) ? UserMode : Irp->RequestorMode;

        Status = ConDrvCheckServerAccess(Server, &AccessState->SubjectSecurityContext, AccessMode);
        if (NT_SUCCESS(Status))
            Status = ConDrvStartConnection(Irp, Server, &Stack->FileObject->FsContext);

        ConDrvReleaseServer(Server);

        if (NT_SUCCESS(Status))
            return Status;

        return ConDrvFinishIrp(Irp, Status, 0);
    }

    if (Related == NULL)
        return ConDrvStartBrokerConnection(Irp);

    Reference = ConDrvFileObjectContext(Related, ConDrvReferenceObject);
    if ((Reference == NULL) || (Reference->Server == NULL))
        return ConDrvFinishIrp(Irp, STATUS_INVALID_HANDLE, 0);

    Status = ConDrvStartConnection(Irp, Reference->Server, &Stack->FileObject->FsContext);
    if (NT_SUCCESS(Status))
        return Status;

    return ConDrvFinishIrp(Irp, Status, 0);
}

/* Frees the private IRP that carries the shared connect message */
static
VOID
ConDrvFreeKernelIrp(
    _Inout_ PIRP *Irp)
{
    PIRP Packet = *Irp;

    *Irp = NULL;
    if (Packet == NULL)
        return;

    if (Packet->AssociatedIrp.SystemBuffer != NULL)
        ExFreePoolWithTag(Packet->AssociatedIrp.SystemBuffer, 0);

    IoFreeIrp(Packet);
}

/**
 * @brief Drops a hold on a kernel connect request. The last hold frees it.
 */
static
VOID
ConDrvPutKernelRequest(
    _In_ PCONDRV_KERNEL_REQUEST Request)
{
    PCONDRV_SERVER Server = Request->Server;

    if (InterlockedDecrement(&Request->Holders) != 0)
        return;

    ConDrvFreeKernelIrp(&Request->Irp);
    ExFreePoolWithTag(Request, 0);
    ConDrvReleaseServer(Server);
}

/**
 * @brief Picks the connect message to cancel once no kernel open is left.
 *
 * The kernel lock is held. The caller cancels the IRP after dropping the lock
 * and then puts the returned request.
 */
static
PCONDRV_KERNEL_REQUEST
ConDrvClaimKernelAbort(
    _In_ PCONDRV_SERVER Server)
{
    PCONDRV_KERNEL_REQUEST Request = Server->KernelRequest;

    if ((Server->KernelUsers != 0) || (Request == NULL))
        return NULL;

    InterlockedIncrement(&Request->Holders);
    return Request;
}

/**
 * @brief Moves every kernel open waiting for the shared connection to a
 *        private list. The kernel lock is held.
 */
static
VOID
ConDrvTakeKernelWaiters(
    _In_ PCONDRV_SERVER Server,
    _In_ NTSTATUS Status,
    _Out_ PLIST_ENTRY Ready)
{
    PLIST_ENTRY Entry = Server->KernelWaiters.Flink;
    PIRP Irp;

    InitializeListHead(Ready);

    while (Entry != &Server->KernelWaiters)
    {
        Irp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
        Entry = Entry->Flink;

        /* A waiter whose cancel routine already runs takes itself off the list */
        if (IoSetCancelRoutine(Irp, NULL) == NULL)
            continue;

        if (!NT_SUCCESS(Status))
            Server->KernelUsers--;

        RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
        InsertTailList(Ready, &Irp->Tail.Overlay.ListEntry);
    }
}

/**
 * @brief Completes one parked kernel open and drops the server reference it held.
 */
static
VOID
ConDrvFinishKernelWaiter(
    _In_ PCONDRV_SERVER Server,
    _Inout_ PIRP Irp,
    _In_ NTSTATUS Status,
    _In_opt_ PCONDRV_CONNECTION Connection)
{
    InitializeListHead(&Irp->Tail.Overlay.ListEntry);
    IoSkipCurrentIrpStackLocation(Irp);

    if (NT_SUCCESS(Status))
        IoGetCurrentIrpStackLocation(Irp)->FileObject->FsContext = Connection;

    IoMarkIrpPending(Irp);
    ConDrvFinishIrp(Irp, Status, 0);
    ConDrvReleaseServer(Server);
}

/**
 * @brief Completes the kernel opens taken by ConDrvTakeKernelWaiters.
 */
static
VOID
ConDrvFinishKernelWaiters(
    _In_ PCONDRV_SERVER Server,
    _Inout_ PLIST_ENTRY Ready,
    _In_ NTSTATUS Status,
    _In_opt_ PCONDRV_CONNECTION Connection)
{
    PLIST_ENTRY Entry;

    while (!IsListEmpty(Ready))
    {
        Entry = RemoveHeadList(Ready);
        ConDrvFinishKernelWaiter(Server,
                                 CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry),
                                 Status,
                                 Connection);
    }
}

/**
 * @brief Disconnects a shared kernel connection that no open uses and frees it.
 */
static
VOID
ConDrvRetireKernelConnection(
    _In_ PCONDRV_CONNECTION Connection)
{
    PIRP Message;

    Message = ConDrvAllocateMessageIrp(NULL);
    if (Message != NULL)
    {
        ConDrvPrepareIo(Message,
                        &Connection->Server->Queue,
                        CONSOLE_IO_DISCONNECT,
                        Connection->Info.Process,
                        0,
                        NULL,
                        NULL);
        if (!NT_SUCCESS(ConDrvQueueIo(Message, NULL)))
            IoFreeIrp(Message);
    }

    ConDrvDeleteConnection(Connection);
}

/**
 * @brief Runs when the server answered the shared kernel connect message.
 *
 * Waiters are completed after the kernel lock is dropped. A connection that
 * arrives after every open gave up is disconnected again.
 */
static
NTSTATUS
NTAPI
ConDrvKernelConnectionAnswered(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_opt_ PVOID Context)
{
    PCONDRV_KERNEL_REQUEST Request = Context;
    PCONDRV_SERVER Server = Request->Server;
    NTSTATUS Status = Irp->IoStatus.Status;
    PCONDRV_CONNECTION Orphan = NULL;
    LIST_ENTRY Ready;
    BOOLEAN Region;

    UNREFERENCED_PARAMETER(DeviceObject);

    InitializeListHead(&Ready);
    Region = ConDrvAcquireLock(&Server->KernelLock, TRUE);

    if ((Server->KernelRequest == Request) && (Server->KernelUsers != 0))
    {
        Server->KernelRequest = NULL;
        Server->KernelConnection = NT_SUCCESS(Status) ? Request->Connection : NULL;
        ConDrvTakeKernelWaiters(Server, Status, &Ready);
    }
    else
    {
        if (Server->KernelRequest == Request)
            Server->KernelRequest = NULL;

        if (NT_SUCCESS(Status))
            Orphan = Request->Connection;
    }

    ConDrvReleaseLock(&Server->KernelLock, TRUE, Region);

    ConDrvFinishKernelWaiters(Server, &Ready, Status, Request->Connection);

    if (Orphan != NULL)
        ConDrvRetireKernelConnection(Orphan);

    ConDrvPutKernelRequest(Request);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/**
 * @brief Builds the IRP that connects on behalf of every waiting kernel open.
 *
 * It copies the parameters and extended attributes of the create request
 * that started the connection.
 */
static
NTSTATUS
ConDrvBuildKernelIrp(
    _In_ PIRP CreateIrp,
    _In_ PIO_STACK_LOCATION CreateStack,
    _In_ PCONDRV_KERNEL_REQUEST Request,
    _Out_ PIRP *KernelIrp)
{
    ULONG EaLength = CreateStack->Parameters.Create.EaLength;
    PIO_STACK_LOCATION Stack;
    PIRP Irp;

    *KernelIrp = NULL;

    Irp = IoAllocateIrp(ConDrvGlobals.DeviceObject->StackSize + 1, FALSE);
    if (Irp == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Irp->AssociatedIrp.SystemBuffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, EaLength, CONDRV_TAG_CONTEXT);
    if (Irp->AssociatedIrp.SystemBuffer == NULL)
    {
        ConDrvFreeKernelIrp(&Irp);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlCopyMemory(Irp->AssociatedIrp.SystemBuffer, CreateIrp->AssociatedIrp.SystemBuffer, EaLength);
    Irp->RequestorMode = KernelMode;
    Irp->Tail.Overlay.Thread = PsGetCurrentThread();

    IoSetCompletionRoutine(Irp, ConDrvKernelConnectionAnswered, Request, TRUE, TRUE, TRUE);
    IoSetNextIrpStackLocation(Irp);

    Stack = IoGetCurrentIrpStackLocation(Irp);
    Stack->Parameters.Create = CreateStack->Parameters.Create;

    *KernelIrp = Irp;
    return STATUS_SUCCESS;
}

/**
 * @brief Handles \KernelConnect opens from kernel mode.
 *
 * All kernel opens for one console share a single connection. The first open
 * connects it while later opens wait in the server until it is ready. Every
 * parked open keeps the server reference it was found with.
 */
NTSTATUS
ConDrvOpenKernelConnect(
    _Inout_ PIRP Irp,
    _In_ ULONG Parameter)
{
    PIO_STACK_LOCATION CreateStack = IoGetCurrentIrpStackLocation(Irp);
    PCONDRV_KERNEL_REQUEST Request = NULL;
    PCONDRV_KERNEL_REQUEST Abort = NULL;
    PCONDRV_CONNECTION Orphan = NULL;
    PCONDRV_SERVER Server = NULL;
    PIRP KernelIrp = NULL;
    HANDLE ProcessId = NULL;
    LIST_ENTRY Ready;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Parameter);

    if (Irp->RequestorMode != KernelMode)
        return ConDrvFinishIrp(Irp, STATUS_ACCESS_DENIED, 0);

    if (!ConDrvGetAttachEa(Irp, &Status, &ProcessId))
        Status = STATUS_INVALID_PARAMETER;

    if (NT_SUCCESS(Status))
        Status = ConDrvFindAttachServer(&Server, Irp, ProcessId);

    if (!NT_SUCCESS(Status))
        return ConDrvFinishIrp(Irp, Status, 0);

    InitializeListHead(&Ready);

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusiveEx(&Server->KernelLock, 0);

    if (Server->KernelConnection != NULL)
    {
        Server->KernelUsers++;
        CreateStack->FileObject->FsContext = Server->KernelConnection;
        Status = STATUS_SUCCESS;
        goto Done;
    }

    /* Park the open below its own stack location until the connection exists */
    IoSetNextIrpStackLocation(Irp);
    IoGetCurrentIrpStackLocation(Irp)->Parameters.Others.Argument1 = Server;
    IoSetCancelRoutine(Irp, ConDrvCancelKernelWaiter);

    if (Irp->Cancel && (IoSetCancelRoutine(Irp, NULL) != NULL))
    {
        IoSkipCurrentIrpStackLocation(Irp);
        Status = STATUS_CANCELLED;
        goto Done;
    }

    InsertTailList(&Server->KernelWaiters, &Irp->Tail.Overlay.ListEntry);
    IoMarkIrpPending(Irp);

    /* The first waiter holds one extra use while it sets the connection up */
    Server->KernelUsers++;
    if (Server->KernelUsers != 1)
    {
        ExReleasePushLockExclusiveEx(&Server->KernelLock, 0);
        KeLeaveCriticalRegion();
        return STATUS_PENDING;
    }
    Server->KernelUsers = 2;

    ExReleasePushLockExclusiveEx(&Server->KernelLock, 0);
    KeLeaveCriticalRegion();

    Request = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*Request), CONDRV_TAG_CONTEXT);
    if (Request == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
    }
    else
    {
        Request->Server = Server;
        Request->Connection = NULL;
        Request->Irp = NULL;
        Request->Holders = 1;
        ConDrvReferenceServer(Server);

        Status = ConDrvBuildKernelIrp(Irp, CreateStack, Request, &KernelIrp);
        Request->Irp = KernelIrp;
    }

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusiveEx(&Server->KernelLock, 0);

    if (NT_SUCCESS(Status))
    {
        /* Every waiter went away meanwhile */
        if (IsListEmpty(&Server->KernelWaiters))
        {
            Server->KernelUsers--;
            Status = STATUS_CANCELLED;
            goto Unlock;
        }

        Server->KernelRequest = Request;

        ExReleasePushLockExclusiveEx(&Server->KernelLock, 0);
        KeLeaveCriticalRegion();

        /* From here on the completion routine owns the request */
        Status = ConDrvStartConnection(KernelIrp, Server, (PVOID *)&Request->Connection);
        if (NT_SUCCESS(Status))
            Request = NULL;

        KeEnterCriticalRegion();
        ExAcquirePushLockExclusiveEx(&Server->KernelLock, 0);
    }

    /* Drop the extra use of the initiator */
    Server->KernelUsers--;
    if (!NT_SUCCESS(Status))
    {
        if ((Request != NULL) && (Server->KernelRequest == Request))
            Server->KernelRequest = NULL;

        ConDrvTakeKernelWaiters(Server, Status, &Ready);
    }
    else if (Server->KernelUsers == 0)
    {
        /* Every waiter was cancelled while the message was being sent */
        Abort = ConDrvClaimKernelAbort(Server);
        if ((Abort == NULL) && (Server->KernelConnection != NULL))
        {
            Orphan = Server->KernelConnection;
            Server->KernelConnection = NULL;
        }
    }

Unlock:
    ExReleasePushLockExclusiveEx(&Server->KernelLock, 0);
    KeLeaveCriticalRegion();

    ConDrvFinishKernelWaiters(Server, &Ready, Status, NULL);

    if (Abort != NULL)
    {
        IoCancelIrp(Abort->Irp);
        ConDrvPutKernelRequest(Abort);
    }

    if (Orphan != NULL)
        ConDrvRetireKernelConnection(Orphan);

    if (Request != NULL)
        ConDrvPutKernelRequest(Request);

    /* The initiator is parked and gets completed from the waiter list */
    return STATUS_PENDING;

Done:
    ExReleasePushLockExclusiveEx(&Server->KernelLock, 0);
    KeLeaveCriticalRegion();

    ConDrvReleaseServer(Server);
    return ConDrvFinishIrp(Irp, Status, 0);
}

/**
 * @brief Cancel routine of a kernel open waiting for the shared connection.
 *
 * Completes the cancelled open and cancels the connect message once nobody
 * waits for it any more.
 */
static
VOID
NTAPI
ConDrvCancelKernelWaiter(
    _Inout_ PDEVICE_OBJECT DeviceObject,
    _Inout_ _IRQL_uses_cancel_ PIRP Irp)
{
    PCONDRV_SERVER Server = IoGetCurrentIrpStackLocation(Irp)->Parameters.Others.Argument1;
    PCONDRV_KERNEL_REQUEST Abort;

    UNREFERENCED_PARAMETER(DeviceObject);

    IoReleaseCancelSpinLock(Irp->CancelIrql);

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusiveEx(&Server->KernelLock, 0);

    Server->KernelUsers--;
    ConDrvUnlinkEntry(&Irp->Tail.Overlay.ListEntry);
    Abort = ConDrvClaimKernelAbort(Server);

    ExReleasePushLockExclusiveEx(&Server->KernelLock, 0);
    KeLeaveCriticalRegion();

    /* The abort hold keeps its own server reference */
    if (Abort != NULL)
    {
        IoCancelIrp(Abort->Irp);
        ConDrvPutKernelRequest(Abort);
    }

    ConDrvFinishKernelWaiter(Server, Irp, STATUS_CANCELLED, NULL);
}

/**
 * @brief Handles IOCTL_CONDRV_ISSUE_USER_IO on a connection.
 *
 * The request names the client handle the message is for, or none for the
 * connection itself.
 */
NTSTATUS
ConDrvConnectionIoctl(
    _In_ PCONDRV_CONNECTION Connection,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PCD_USER_DEFINED_IO Request;
    PFILE_OBJECT ClientFile = NULL;
    PCONDRV_CLIENT Client;
    KAPC_STATE ApcState;
    PEPROCESS Requestor;
    NTSTATUS Status;

    if (Stack->Parameters.DeviceIoControl.IoControlCode != IOCTL_CONDRV_ISSUE_USER_IO)
        return ConDrvFinishIrp(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);

    if (!(Stack->FileObject->Flags & FO_SYNCHRONOUS_IO))
        return ConDrvFinishIrp(Irp, STATUS_INVALID_PARAMETER, 0);

    Requestor = ConDrvRequestorProcess(Irp);
    if (Requestor == NULL)
        return ConDrvFinishIrp(Irp, STATUS_INVALID_CID, 0);

    if (Requestor != Connection->Process)
        return ConDrvFinishIrp(Irp, STATUS_INVALID_HANDLE, 0);

    if (Stack->Parameters.DeviceIoControl.InputBufferLength < FIELD_OFFSET(CD_USER_DEFINED_IO, Buffers))
        return ConDrvFinishIrp(Irp, STATUS_INVALID_BUFFER_SIZE, 0);

    Request = Irp->AssociatedIrp.SystemBuffer;
    if (Request->Client == NULL)
    {
        Status = ConDrvSubmitUserIo(Connection->Server, NULL, Irp, Connection->Info.Process, 0);
        if (NT_SUCCESS(Status))
            return Status;

        return ConDrvFinishIrp(Irp, Status, 0);
    }

    /* The handle belongs to the requestor, look it up in its handle table */
    KeStackAttachProcess((PKPROCESS)Requestor, &ApcState);
    Status = ObReferenceObjectByHandle(Request->Client,
                                       0,
                                       *IoFileObjectType,
                                       UserMode,
                                       (PVOID *)&ClientFile,
                                       NULL);
    KeUnstackDetachProcess(&ApcState);

    if (!NT_SUCCESS(Status))
        return ConDrvFinishIrp(Irp, Status, 0);

    Client = ConDrvFileObjectContext(ClientFile, ConDrvClientObject);
    if (Client == NULL)
    {
        ObDereferenceObject(ClientFile);
        return ConDrvFinishIrp(Irp, STATUS_INVALID_HANDLE, 0);
    }

    Status = ConDrvClientUserIo(Client, Irp);
    ObDereferenceObject(ClientFile);
    return Status;
}

/**
 * @brief Handles IOCTL_CONDRV_GET_SERVER_PID on a connection.
 */
BOOLEAN
ConDrvConnectionFastIoctl(
    _In_ PCONDRV_CONNECTION Connection,
    _In_opt_ PVOID InputBuffer,
    _In_ ULONG InputLength,
    _In_opt_ PVOID OutputBuffer,
    _In_ ULONG OutputLength,
    _In_ ULONG IoControlCode,
    _Out_ PIO_STATUS_BLOCK IoStatus)
{
    NTSTATUS Status = STATUS_SUCCESS;

    UNREFERENCED_PARAMETER(InputBuffer);
    UNREFERENCED_PARAMETER(InputLength);

    IoStatus->Information = 0;

    if (IoControlCode != IOCTL_CONDRV_GET_SERVER_PID)
        return FALSE;

    if (OutputLength != sizeof(ULONG64))
    {
        IoStatus->Status = STATUS_INVALID_BUFFER_SIZE;
        return TRUE;
    }

    _SEH2_TRY
    {
        if (ExGetPreviousMode() != KernelMode)
            ProbeForWrite(OutputBuffer, sizeof(ULONG64), sizeof(ULONG));

        *(PULONG64)OutputBuffer = (ULONG64)(ULONG_PTR)Connection->Server->ServerProcessId;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    IoStatus->Status = Status;
    return TRUE;
}

/**
 * @brief Tells the server a connection went away, then frees it.
 *
 * Handles to the shared kernel connection only drop their use until the
 * last one closes.
 */
NTSTATUS
ConDrvConnectionClose(
    _In_ PCONDRV_CONNECTION Connection,
    _Inout_ PIRP Irp)
{
    PCONDRV_SERVER Server = Connection->Server;
    PIRP Message;
    NTSTATUS Status;

    if (Server != NULL)
    {
        KeEnterCriticalRegion();
        ExAcquirePushLockExclusiveEx(&Server->KernelLock, 0);

        if (Server->KernelConnection == Connection)
        {
            Server->KernelUsers--;
            if (Server->KernelUsers != 0)
            {
                ExReleasePushLockExclusiveEx(&Server->KernelLock, 0);
                KeLeaveCriticalRegion();
                return ConDrvFinishIrp(Irp, STATUS_SUCCESS, 0);
            }

            Server->KernelConnection = NULL;
        }

        ExReleasePushLockExclusiveEx(&Server->KernelLock, 0);
        KeLeaveCriticalRegion();
    }

    /* Without memory for a new IRP the close request itself carries the message */
    Message = ConDrvAllocateMessageIrp(Irp);
    ConDrvPrepareIo(Message, &Server->Queue, CONSOLE_IO_DISCONNECT, Connection->Info.Process, 0, NULL, NULL);
    Status = ConDrvQueueIo(Message, NULL);

    ConDrvDeleteConnection(Connection);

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
