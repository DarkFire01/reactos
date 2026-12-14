/*
 * PROJECT:     ReactOS Console Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Console server and reference objects
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "condrvp.h"

#include <ntstrsafe.h>

#define NDEBUG
#include <debug.h>

/* Rights a client needs on the server security descriptor to attach */
#define CONDRV_ATTACH_ACCESS    FILE_GENERIC_READ

/**
 * @brief Allocates a server and puts it on the global server list.
 */
static
NTSTATUS
ConDrvCreateServerObject(
    _Out_ PCONDRV_SERVER *Server)
{
    PCONDRV_SERVER NewServer;
    BOOLEAN Region;

    NewServer = ExAllocatePool2(POOL_FLAG_PAGED | POOL_FLAG_USE_QUOTA,
                                sizeof(*NewServer),
                                CONDRV_TAG_SERVER);
    if (NewServer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(NewServer, sizeof(*NewServer));
    NewServer->Kind = ConDrvServerObject;
    NewServer->References = 1;
    InitializeListHead(&NewServer->Connections);
    InitializeListHead(&NewServer->KernelWaiters);
    ConDrvInitializeQueue(&NewServer->Queue, &NewServer->Lock);

    Region = ConDrvAcquireLock(&ConDrvGlobals.ServerListLock, TRUE);
    InsertTailList(&ConDrvGlobals.ServerList, &NewServer->GlobalLink);
    ConDrvReleaseLock(&ConDrvGlobals.ServerListLock, TRUE, Region);

    *Server = NewServer;
    return STATUS_SUCCESS;
}

/**
 * @brief Takes a reference on a server.
 */
VOID
ConDrvReferenceServer(
    _In_ PCONDRV_SERVER Server)
{
    InterlockedIncrement64(&Server->References);
}

/**
 * @brief Drops a server reference.
 *
 * When only one reference is left the message queue is torn down, so pending
 * client requests fail before the last holder goes away.
 */
VOID
ConDrvReleaseServer(
    _In_ PCONDRV_SERVER Server)
{
    LONG64 Current = Server->References;
    LONG64 Previous;
    LONG64 Wanted;
    BOOLEAN Region;

    for (;;)
    {
        Previous = Current;
        Wanted = Previous - 1;

        if (Previous == 2)
            Wanted |= CONDRV_SERVER_RUNDOWN;

        Current = InterlockedCompareExchange64(&Server->References, Wanted, Previous);
        if (Current == Previous)
            break;
    }

    if (Previous == 2)
    {
        ConDrvDisconnectQueue(&Server->Queue);

        /* Clearing the bit tells whether someone dropped the last reference meanwhile */
        Previous = InterlockedExchangeAdd64(&Server->References, CONDRV_SERVER_RUNDOWN);
        Previous = (Previous & ~CONDRV_SERVER_RUNDOWN) + 1;
    }

    if (Previous != 1)
        return;

    Region = ConDrvAcquireLock(&ConDrvGlobals.ServerListLock, TRUE);
    RemoveEntryList(&Server->GlobalLink);
    ConDrvReleaseLock(&ConDrvGlobals.ServerListLock, TRUE, Region);

    if (Server->SecurityDescriptor != NULL)
        ObDereferenceSecurityDescriptor(Server->SecurityDescriptor, 1);

    if (Server->InputEvent != NULL)
        ObDereferenceObject(Server->InputEvent);

    ExFreePoolWithTag(Server, 0);
}

/**
 * @brief Builds the security descriptor of a server from the creator context.
 */
NTSTATUS
ConDrvAssignServerSecurity(
    _Out_ PSECURITY_DESCRIPTOR *Descriptor,
    _In_ PACCESS_STATE AccessState)
{
    PSECURITY_DESCRIPTOR Assigned = NULL;
    PSECURITY_DESCRIPTOR Cached = NULL;
    NTSTATUS Status;

    Status = SeAssignSecurityEx(NULL,
                                AccessState->SecurityDescriptor,
                                &Assigned,
                                NULL,
                                FALSE,
                                SEF_MACL_VALID_FLAGS,
                                &AccessState->SubjectSecurityContext,
                                (PGENERIC_MAPPING)&ConDrvGenericMapping,
                                PagedPool);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ObLogSecurityDescriptor(Assigned, &Cached, 1);
    SeDeassignSecurity(&Assigned);

    if (!NT_SUCCESS(Status))
        return Status;

    *Descriptor = Cached;
    return STATUS_SUCCESS;
}

/**
 * @brief Checks whether a subject may attach to a server.
 *
 * A server that allows UIAccess also lets in any caller whose token has it.
 */
NTSTATUS
ConDrvCheckServerAccess(
    _In_ PCONDRV_SERVER Server,
    _In_ PSECURITY_SUBJECT_CONTEXT Subject,
    _In_ KPROCESSOR_MODE AccessMode)
{
    ACCESS_MASK Granted = 0;
    NTSTATUS AccessStatus = STATUS_SUCCESS;
    PACCESS_TOKEN Token;
    PVOID Information = NULL;

    KeEnterCriticalRegion();
    ExAcquirePushLockSharedEx(&Server->Lock, 0);

    if (SeAccessCheck(Server->SecurityDescriptor,
                      Subject,
                      FALSE,
                      CONDRV_ATTACH_ACCESS,
                      0,
                      NULL,
                      (PGENERIC_MAPPING)&ConDrvGenericMapping,
                      AccessMode,
                      &Granted,
                      &AccessStatus))
    {
        AccessStatus = STATUS_SUCCESS;
    }
    else if (Server->Flags & CONDRV_SERVER_ALLOW_UIACCESS)
    {
        Token = (Subject->ClientToken != NULL) ? Subject->ClientToken : Subject->PrimaryToken;

        /* TokenUIAccess hands the value back in the pointer itself */
        if (NT_SUCCESS(SeQueryInformationToken(Token, TokenUIAccess, &Information)) &&
            (PtrToUlong(Information) != 0))
        {
            AccessStatus = STATUS_SUCCESS;
        }
    }

    ExReleasePushLockSharedEx(&Server->Lock, 0);
    KeLeaveCriticalRegion();

    return AccessStatus;
}

/**
 * @brief Handles IOCTL_CONDRV_SET_SERVER_INFORMATION.
 *
 * Records the server process and the event it signals when input arrives.
 * This can only happen once per server.
 */
static
NTSTATUS
ConDrvSetServerInformation(
    _In_ PCONDRV_SERVER Server,
    _In_ KPROCESSOR_MODE PreviousMode,
    _In_reads_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    CD_IO_SERVER_INFORMATION Information;
    PKEVENT Event = NULL;
    NTSTATUS Status = STATUS_SUCCESS;

    if (Length != sizeof(Information))
        return STATUS_INVALID_BUFFER_SIZE;

    if (PreviousMode != KernelMode)
    {
        _SEH2_TRY
        {
            ProbeForRead(Buffer, sizeof(Information), sizeof(ULONG));
            Information = *(PCD_IO_SERVER_INFORMATION)Buffer;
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
        Information = *(PCD_IO_SERVER_INFORMATION)Buffer;
    }

    Status = ObReferenceObjectByHandle(Information.InputAvailableEvent,
                                       SYNCHRONIZE,
                                       *ExEventObjectType,
                                       PreviousMode,
                                       (PVOID *)&Event,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusiveEx(&Server->Lock, 0);

    if (Server->ServerProcessId != NULL)
    {
        Status = STATUS_INVALID_DEVICE_STATE;
        ObDereferenceObject(Event);
    }
    else
    {
        Server->ServerProcessId = PsGetCurrentProcessId();
        Server->InputEvent = Event;
    }

    ExReleasePushLockExclusiveEx(&Server->Lock, 0);
    KeLeaveCriticalRegion();

    return Status;
}

/* Attribute list handed to ZwCreateUserProcess for the console host */
typedef struct _CONDRV_LAUNCH_ATTRIBUTES
{
    SIZE_T TotalLength;
    PS_ATTRIBUTE Attributes[3];
} CONDRV_LAUNCH_ATTRIBUTES;

/**
 * @brief Starts the console host for a server the caller created.
 *
 * Conhost runs suspended until its command line carries a handle to this
 * server, then it is resumed.
 */
static
NTSTATUS
ConDrvStartServerProcess(
    _In_ PCONDRV_SERVER Server,
    _In_ PRTL_USER_PROCESS_PARAMETERS Params,
    _In_ BOOLEAN ForceV1)
{
    static const WCHAR ImagePath[] = L"\\SystemRoot\\System32\\Conhost.exe";
    PEPROCESS Current = PsGetCurrentProcess();
    PEPROCESS Child = NULL;
    PACCESS_TOKEN Token;
    HANDLE TokenHandle = NULL, ParentHandle = NULL;
    HANDLE ProcessHandle = NULL, ThreadHandle = NULL, ServerHandle;
    OBJECT_ATTRIBUTES ProcessAttributes, ThreadAttributes;
    PS_CREATE_INFO CreateInfo;
    CONDRV_LAUNCH_ATTRIBUTES Attributes;
    PRTL_USER_PROCESS_PARAMETERS ChildParams;
    ULONG DebugFlags = 0;
    BOOLEAN RestoreDebugFlags = FALSE;
    BOOLEAN ExitSynchronized = FALSE;
    KAPC_STATE ApcState;
    BOOLEAN Attached = FALSE;
    NTSTATUS Status;

    Token = PsReferencePrimaryToken(Current);
    Status = ObOpenObjectByPointer(Token,
                                   OBJ_KERNEL_HANDLE,
                                   NULL,
                                   TOKEN_ASSIGN_PRIMARY | TOKEN_DUPLICATE | TOKEN_QUERY,
                                   NULL,
                                   KernelMode,
                                   &TokenHandle);
    PsDereferencePrimaryToken(Token);
    if (!NT_SUCCESS(Status))
    {
        TokenHandle = NULL;
        goto Exit;
    }

    Status = ObOpenObjectByPointer(Current,
                                   OBJ_KERNEL_HANDLE,
                                   NULL,
                                   PROCESS_QUERY_LIMITED_INFORMATION,
                                   NULL,
                                   KernelMode,
                                   &ParentHandle);
    if (!NT_SUCCESS(Status))
    {
        ParentHandle = NULL;
        goto Exit;
    }

    /* A WoW64 caller marked as debugged would hand that to the host */
    if (PsGetProcessWow64Process(Current) != NULL &&
        NT_SUCCESS(ZwQueryInformationProcess(NtCurrentProcess(),
                                             ProcessDebugFlags,
                                             &DebugFlags,
                                             sizeof(DebugFlags),
                                             NULL)) &&
        DebugFlags == 1)
    {
        DebugFlags = 0;
        ZwSetInformationProcess(NtCurrentProcess(),
                                ProcessDebugFlags,
                                &DebugFlags,
                                sizeof(DebugFlags));
        RestoreDebugFlags = TRUE;
    }

    InitializeObjectAttributes(&ProcessAttributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    InitializeObjectAttributes(&ThreadAttributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);

    RtlZeroMemory(&CreateInfo, sizeof(CreateInfo));
    CreateInfo.Size = sizeof(CreateInfo);

    RtlZeroMemory(&Attributes, sizeof(Attributes));
    Attributes.TotalLength = sizeof(Attributes);
    Attributes.Attributes[0].Attribute = PS_ATTRIBUTE_IMAGE_NAME;
    Attributes.Attributes[0].Size = sizeof(ImagePath) - sizeof(UNICODE_NULL);
    Attributes.Attributes[0].ValuePtr = (PVOID)ImagePath;
    Attributes.Attributes[1].Attribute = PS_ATTRIBUTE_TOKEN;
    Attributes.Attributes[1].Size = sizeof(HANDLE);
    Attributes.Attributes[1].Value = (ULONG_PTR)TokenHandle;
    Attributes.Attributes[2].Attribute = PS_ATTRIBUTE_PARENT_PROCESS;
    Attributes.Attributes[2].Size = sizeof(HANDLE);
    Attributes.Attributes[2].Value = (ULONG_PTR)ParentHandle;

    Status = ZwCreateUserProcess(&ProcessHandle,
                                 &ThreadHandle,
                                 MAXIMUM_ALLOWED,
                                 MAXIMUM_ALLOWED,
                                 &ProcessAttributes,
                                 &ThreadAttributes,
                                 PROCESS_CREATE_FLAGS_AUXILIARY_PROCESS,
                                 THREAD_CREATE_FLAGS_CREATE_SUSPENDED,
                                 Params,
                                 &CreateInfo,
                                 (PPS_ATTRIBUTE_LIST)&Attributes);

    if (RestoreDebugFlags)
    {
        DebugFlags = 1;
        ZwSetInformationProcess(NtCurrentProcess(),
                                ProcessDebugFlags,
                                &DebugFlags,
                                sizeof(DebugFlags));
    }

    if (!NT_SUCCESS(Status))
    {
        ProcessHandle = NULL;
        goto Exit;
    }
    ZwClose(ThreadHandle);

    Status = ObReferenceObjectByHandle(ProcessHandle,
                                       0,
                                       *PsProcessType,
                                       KernelMode,
                                       (PVOID*)&Child,
                                       NULL);
    if (!NT_SUCCESS(Status))
    {
        Child = NULL;
        goto Exit;
    }

    Status = PsAcquireProcessExitSynchronization(Child);
    if (!NT_SUCCESS(Status))
        goto Exit;
    ExitSynchronized = TRUE;

    KeStackAttachProcess((PKPROCESS)Child, &ApcState);
    Attached = TRUE;

    /* The host learns its server from a handle in its own table */
    Status = ObOpenObjectByPointer(Server->FileObject,
                                   0,
                                   NULL,
                                   GENERIC_ALL,
                                   *IoFileObjectType,
                                   UserMode,
                                   &ServerHandle);
    if (!NT_SUCCESS(Status))
        goto Exit;

    Status = RtlStringCbPrintfW(Params->CommandLine.Buffer,
                                Params->CommandLine.MaximumLength,
                                L"%wZ 0x%x%ls",
                                &Params->ImagePathName,
                                HandleToULong(ServerHandle),
                                ForceV1 ? L" -ForceV1" : L"");
    if (!NT_SUCCESS(Status))
        goto Exit;
    RtlInitUnicodeString(&Params->CommandLine, Params->CommandLine.Buffer);

    _SEH2_TRY
    {
        ChildParams = ((PPEB)PsGetProcessPeb(Child))->ProcessParameters;
        ProbeForWrite(ChildParams, CONDRV_PROCESS_PARAMETERS_SIZE, sizeof(ULONG));
        ProbeForWrite(ChildParams->CommandLine.Buffer,
                      Params->CommandLine.MaximumLength,
                      sizeof(UCHAR));
        RtlCopyMemory(ChildParams->CommandLine.Buffer,
                      Params->CommandLine.Buffer,
                      Params->CommandLine.MaximumLength);
        ChildParams->CommandLine.Length = Params->CommandLine.Length;
        ChildParams->CommandLine.MaximumLength = Params->CommandLine.MaximumLength;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (NT_SUCCESS(Status))
        Status = PsResumeProcess(Child);

Exit:
    if (TokenHandle != NULL)
        ZwClose(TokenHandle);
    if (ParentHandle != NULL)
        ZwClose(ParentHandle);
    if (Attached)
        KeUnstackDetachProcess(&ApcState);
    if (ExitSynchronized)
        PsReleaseProcessExitSynchronization(Child);
    if (ProcessHandle != NULL)
    {
        if (!NT_SUCCESS(Status))
            ZwTerminateProcess(ProcessHandle, Status);
        ZwClose(ProcessHandle);
    }
    if (Child != NULL)
        ObDereferenceObject(Child);

    return Status;
}

/**
 * @brief Handles IOCTL_CONDRV_LAUNCH_SERVER.
 *
 * The input is the user mode parameter block for \SystemRoot\System32\Conhost.exe.
 */
static
NTSTATUS
ConDrvLaunchServer(
    _In_ PCONDRV_SERVER Server,
    _In_ KPROCESSOR_MODE PreviousMode,
    _In_opt_ PVOID Buffer)
{
    PRTL_USER_PROCESS_PARAMETERS Params;
    BOOLEAN ForceV1;
    NTSTATUS Status;

    if (PreviousMode != UserMode)
        return STATUS_NOT_SUPPORTED;

    /* NTVDM only works with the old console host */
    ForceV1 = (_stricmp(PsGetProcessImageFileName(PsGetCurrentProcess()), "ntvdm.exe") == 0);

    Status = PsCaptureUserProcessParameters(&Params, Buffer);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ConDrvStartServerProcess(Server, Params, ForceV1);

    ExFreePoolWithTag(Params, 0);
    return Status;
}

/**
 * @brief Handles \Server opens.
 *
 * The first extended attribute, if any, must be a CD_CREATE_SERVER. With a
 * broker handle in it the new server answers that broker request.
 */
NTSTATUS
ConDrvOpenServer(
    _Inout_ PIRP Irp,
    _In_ ULONG Parameter)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PFILE_FULL_EA_INFORMATION Ea = Irp->AssociatedIrp.SystemBuffer;
    CD_CREATE_SERVER Create = { 0 };
    PCONDRV_SERVER Server = NULL;
    PEPROCESS Requestor;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Parameter);

    Requestor = ConDrvRequestorProcess(Irp);
    if (Requestor == NULL)
        return ConDrvFinishIrp(Irp, STATUS_INVALID_CID, 0);

    if (Ea != NULL)
    {
        if (Ea->EaValueLength != sizeof(Create))
            return ConDrvFinishIrp(Irp, STATUS_INVALID_BUFFER_SIZE, 0);

        RtlCopyMemory(&Create, &Ea->EaName[Ea->EaNameLength + 1], sizeof(Create));
    }

    Status = ConDrvCreateServerObject(&Server);
    if (NT_SUCCESS(Status))
    {
        Server->FileObject = Stack->FileObject;
        Stack->FileObject->FsContext = Server;

        if (Create.BrokerHandle != NULL)
        {
            Status = ConDrvHandServerToBroker(Create.BrokerHandle, &Create.BrokerRequest, Server, Requestor);
        }
        else
        {
            Status = ConDrvAssignServerSecurity(&Server->SecurityDescriptor,
                                                Stack->Parameters.Create.SecurityContext->AccessState);
        }
    }

    if (NT_SUCCESS(Status))
        return ConDrvFinishIrp(Irp, STATUS_SUCCESS, 0);

    if (Server != NULL)
        ConDrvReleaseServer(Server);

    return ConDrvFinishIrp(Irp, Status, 0);
}

/**
 * @brief Server control requests that need an IRP. Only IOCTL_CONDRV_READ_IO can pend.
 */
NTSTATUS
ConDrvServerIoctl(
    _In_ PCONDRV_SERVER Server,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);

    if (Stack->Parameters.DeviceIoControl.IoControlCode != IOCTL_CONDRV_READ_IO)
        return ConDrvFinishIrp(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);

    return ConDrvWaitForIo(&Server->Queue, Irp);
}

/**
 * @brief Server control requests that complete without an IRP.
 *
 * IOCTL_CONDRV_READ_IO may carry the completion of the previous message,
 * which is done here before the read itself goes down the IRP path.
 */
BOOLEAN
ConDrvServerFastIoctl(
    _In_ PCONDRV_SERVER Server,
    _In_opt_ PVOID InputBuffer,
    _In_ ULONG InputLength,
    _In_opt_ PVOID OutputBuffer,
    _In_ ULONG OutputLength,
    _In_ ULONG IoControlCode,
    _Out_ PIO_STATUS_BLOCK IoStatus)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();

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

            ConDrvCompleteIo(&Server->Queue, PreviousMode, InputBuffer, InputLength);
            return FALSE;

        case IOCTL_CONDRV_COMPLETE_IO:
            IoStatus->Status = ConDrvCompleteIo(&Server->Queue, PreviousMode, InputBuffer, InputLength);
            return TRUE;

        case IOCTL_CONDRV_READ_INPUT:
            IoStatus->Status = ConDrvReadInput(&Server->Queue,
                                               PreviousMode,
                                               InputBuffer,
                                               InputLength,
                                               &IoStatus->Information);
            return TRUE;

        case IOCTL_CONDRV_WRITE_OUTPUT:
            IoStatus->Status = ConDrvWriteOutput(&Server->Queue,
                                                 PreviousMode,
                                                 InputBuffer,
                                                 InputLength,
                                                 &IoStatus->Information);
            return TRUE;

        case IOCTL_CONDRV_DISCONNECT_PIPE:
            ConDrvDisconnectQueue(&Server->Queue);
            IoStatus->Status = STATUS_SUCCESS;
            return TRUE;

        case IOCTL_CONDRV_SET_SERVER_INFORMATION:
            IoStatus->Status = ConDrvSetServerInformation(Server, PreviousMode, InputBuffer, InputLength);
            return TRUE;

        case IOCTL_CONDRV_ALLOW_VIA_UIACCESS:
            KeEnterCriticalRegion();
            ExAcquirePushLockExclusiveEx(&Server->Lock, 0);
            Server->Flags |= CONDRV_SERVER_ALLOW_UIACCESS;
            ExReleasePushLockExclusiveEx(&Server->Lock, 0);
            KeLeaveCriticalRegion();
            IoStatus->Status = STATUS_SUCCESS;
            return TRUE;

        case IOCTL_CONDRV_LAUNCH_SERVER:
            IoStatus->Status = ConDrvLaunchServer(Server, PreviousMode, InputBuffer);
            return TRUE;

        default:
            return FALSE;
    }
}

/**
 * @brief The server handle is gone, so every pending client request fails.
 */
NTSTATUS
ConDrvServerCleanup(
    _In_ PCONDRV_SERVER Server,
    _Inout_ PIRP Irp)
{
    ConDrvDisconnectQueue(&Server->Queue);
    return ConDrvFinishIrp(Irp, STATUS_SUCCESS, 0);
}

NTSTATUS
ConDrvServerClose(
    _In_ PCONDRV_SERVER Server,
    _Inout_ PIRP Irp)
{
    ConDrvReleaseServer(Server);
    return ConDrvFinishIrp(Irp, STATUS_SUCCESS, 0);
}

NTSTATUS
ConDrvServerQuerySecurity(
    _In_ PCONDRV_SERVER Server,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    SECURITY_INFORMATION Information = Stack->Parameters.QuerySecurity.SecurityInformation;
    ULONG Length = Stack->Parameters.QuerySecurity.Length;
    NTSTATUS Status;

    KeEnterCriticalRegion();
    ExAcquirePushLockSharedEx(&Server->Lock, 0);
    Status = SeQuerySecurityDescriptorInfo(&Information,
                                           Irp->UserBuffer,
                                           &Length,
                                           &Server->SecurityDescriptor);
    ExReleasePushLockSharedEx(&Server->Lock, 0);
    KeLeaveCriticalRegion();

    /* The caller learns the size it needs from the overflow status */
    if (Status == STATUS_BUFFER_TOO_SMALL)
        Status = STATUS_BUFFER_OVERFLOW;

    return ConDrvFinishIrp(Irp, Status, Length);
}

NTSTATUS
ConDrvServerSetSecurity(
    _In_ PCONDRV_SERVER Server,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    SECURITY_INFORMATION Information = Stack->Parameters.SetSecurity.SecurityInformation;
    PSECURITY_DESCRIPTOR Descriptor;
    PSECURITY_DESCRIPTOR Cached = NULL;
    NTSTATUS Status;

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusiveEx(&Server->Lock, 0);

    /* The routine replaces Descriptor with a new pool copy holding the merged result */
    Descriptor = Server->SecurityDescriptor;
    Status = SeSetSecurityDescriptorInfo(NULL,
                                         &Information,
                                         Stack->Parameters.SetSecurity.SecurityDescriptor,
                                         &Descriptor,
                                         PagedPool,
                                         (PGENERIC_MAPPING)&ConDrvGenericMapping);
    if (NT_SUCCESS(Status))
    {
        Status = ObLogSecurityDescriptor(Descriptor, &Cached, 1);
        ExFreePoolWithTag(Descriptor, 0);

        if (NT_SUCCESS(Status))
        {
            ObDereferenceSecurityDescriptor(Server->SecurityDescriptor, 1);
            Server->SecurityDescriptor = Cached;
        }
    }

    ExReleasePushLockExclusiveEx(&Server->Lock, 0);
    KeLeaveCriticalRegion();

    return ConDrvFinishIrp(Irp, Status, 0);
}

/**
 * @brief Handles \Reference opens relative to a server or a connection.
 *
 * The new handle keeps the server alive without being a client of it.
 */
NTSTATUS
ConDrvOpenReference(
    _Inout_ PIRP Irp,
    _In_ ULONG Parameter)
{
    PFILE_OBJECT FileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;
    PFILE_OBJECT Related = FileObject->RelatedFileObject;
    CONDRV_OBJECT_KIND *Target;
    PCONDRV_REFERENCE Reference;
    PCONDRV_SERVER Server;

    UNREFERENCED_PARAMETER(Parameter);

    if ((Related == NULL) ||
        (Related->DeviceObject != ConDrvGlobals.DeviceObject) ||
        (Related->FsContext == NULL))
    {
        return ConDrvFinishIrp(Irp, STATUS_INVALID_HANDLE, 0);
    }

    Target = Related->FsContext;
    if (*Target == ConDrvServerObject)
        Server = (PCONDRV_SERVER)Target;
    else if (*Target == ConDrvConnectionObject)
        Server = ((PCONDRV_CONNECTION)Target)->Server;
    else
        return ConDrvFinishIrp(Irp, STATUS_OBJECT_TYPE_MISMATCH, 0);

    Reference = ExAllocatePool2(POOL_FLAG_PAGED | POOL_FLAG_USE_QUOTA,
                                sizeof(*Reference),
                                CONDRV_TAG_REFERENCE);
    if (Reference == NULL)
        return ConDrvFinishIrp(Irp, STATUS_INSUFFICIENT_RESOURCES, 0);

    Reference->Kind = ConDrvReferenceObject;
    Reference->Server = Server;
    ConDrvReferenceServer(Server);

    FileObject->FsContext = Reference;
    return ConDrvFinishIrp(Irp, STATUS_SUCCESS, 0);
}

NTSTATUS
ConDrvReferenceClose(
    _In_ PCONDRV_REFERENCE Reference,
    _Inout_ PIRP Irp)
{
    ConDrvReleaseServer(Reference->Server);
    ExFreePoolWithTag(Reference, 0);
    return ConDrvFinishIrp(Irp, STATUS_SUCCESS, 0);
}
