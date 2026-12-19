/*
 * PROJECT:     ReactOS Remote Desktop Input Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Control device the RDP stack injects input through, and the session lists
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "terminpt.h"

#define NDEBUG
#include <debug.h>

/* NT SERVICE\TermService */
static const ULONG TermInptServiceRids[] =
{
    SECURITY_SERVICE_ID_BASE_RID,
    446051430U, 1559341753U, 4161941529U, 1950928533U, 810483104U
};

#ifdef ALLOC_PRAGMA
#pragma alloc_text(PAGE, TermInptCreate)
#pragma alloc_text(PAGE, TermInptClose)
#pragma alloc_text(PAGE, TermInptDeviceControl)
#endif

/** @brief Only the Remote Desktop service may open the control device. */
static
NTSTATUS
TermInptIsCallerTermService(
    _Out_ PBOOLEAN IsTermService)
{
    SID_IDENTIFIER_AUTHORITY NtAuthority = SECURITY_NT_AUTHORITY;
    UCHAR Count = (UCHAR)RTL_NUMBER_OF(TermInptServiceRids);
    PSID Sid;
    UCHAR i;
    NTSTATUS Status;

    *IsTermService = FALSE;

    Sid = ExAllocatePoolWithTag(PagedPool, RtlLengthRequiredSid(Count), TERMINPT_TAG);
    if (Sid == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlInitializeSid(Sid, &NtAuthority, Count);
    for (i = 0; i < Count; i++)
        *RtlSubAuthoritySid(Sid, i) = TermInptServiceRids[i];

    Status = RtlCheckTokenMembership(NULL, Sid, IsTermService);
    ExFreePoolWithTag(Sid, TERMINPT_TAG);
    return Status;
}

/** @brief Finds a session entry. Called with the global lock held. */
static
PTERMINPT_SESSION
TermInptFindSession(
    _In_ ULONG SessionId)
{
    PTERMINPT_SESSION Session;
    PLIST_ENTRY Entry;

    for (Entry = TermInptGlobals.Sessions.Flink;
         Entry != &TermInptGlobals.Sessions;
         Entry = Entry->Flink)
    {
        Session = CONTAINING_RECORD(Entry, TERMINPT_SESSION, Link);
        if (Session->SessionId == SessionId)
            return Session;
    }

    return NULL;
}

/** @brief Adds a started port to the list of its session, creating the entry on first use. */
NTSTATUS
NTAPI
TermInptJoinSession(
    _In_ ULONG SessionId,
    _Inout_ PTERMINPT_PORT Port)
{
    PTERMINPT_SESSION Session;

    KeAcquireGuardedMutex(&TermInptGlobals.Lock);

    Session = TermInptFindSession(SessionId);
    if (Session != NULL)
    {
        Session->References++;
    }
    else
    {
        Session = ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Session), TERMINPT_TAG);
        if (Session == NULL)
        {
            KeReleaseGuardedMutex(&TermInptGlobals.Lock);
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        Session->SessionId = SessionId;
        Session->References = 1;
        KeInitializeGuardedMutex(&Session->Lock);
        InitializeListHead(&Session->Ports);
        InsertTailList(&TermInptGlobals.Sessions, &Session->Link);
    }

    KeReleaseGuardedMutex(&TermInptGlobals.Lock);

    Port->Session = Session;
    KeAcquireGuardedMutex(&Session->Lock);
    InsertTailList(&Session->Ports, &Port->SessionEntry);
    KeReleaseGuardedMutex(&Session->Lock);
    return STATUS_SUCCESS;
}

/** @brief Takes a removed port off its session, the last port frees the session entry. */
VOID
NTAPI
TermInptLeaveSession(
    _Inout_ PTERMINPT_PORT Port)
{
    PTERMINPT_SESSION Session = Port->Session;
    BOOLEAN WasListed = FALSE;

    if (Session == NULL)
        return;

    KeAcquireGuardedMutex(&Session->Lock);
    if (Port->Session != NULL)
    {
        Port->Session = NULL;
        RemoveEntryList(&Port->SessionEntry);
        WasListed = TRUE;
    }
    KeReleaseGuardedMutex(&Session->Lock);

    if (!WasListed)
        return;

    KeAcquireGuardedMutex(&TermInptGlobals.Lock);
    if (--Session->References == 0)
    {
        RemoveEntryList(&Session->Link);
        ExFreePoolWithTag(Session, TERMINPT_TAG);
    }
    KeReleaseGuardedMutex(&TermInptGlobals.Lock);
}

/** @brief Finds the port of a session by PDO name. Called with the session lock held. */
static
PTERMINPT_PORT
TermInptFindPort(
    _In_ PTERMINPT_SESSION Session,
    _In_ PCUNICODE_STRING PdoName)
{
    PTERMINPT_PORT Port;
    PLIST_ENTRY Entry;

    for (Entry = Session->Ports.Flink; Entry != &Session->Ports; Entry = Entry->Flink)
    {
        Port = CONTAINING_RECORD(Entry, TERMINPT_PORT, SessionEntry);
        if (RtlEqualUnicodeString(&Port->PdoName, PdoName, TRUE))
            return Port;
    }

    return NULL;
}

/**
 * @brief Binds an open of "\<session id>\<PDO name>" to that port of that session.
 *
 * @return STATUS_DEVICE_NOT_CONNECTED when the session has no such port, or the port is
 *         about to go away.
 */
static
NTSTATUS
TermInptOpenPort(
    _Inout_ PFILE_OBJECT FileObject)
{
    UNICODE_STRING Remaining, SessionText, PdoName;
    PTERMINPT_SESSION Session;
    PTERMINPT_PORT Port;
    ULONG SessionId = 0;
    USHORT Chars, Split;
    NTSTATUS Status;

    Remaining = FileObject->FileName;
    Chars = Remaining.Length / sizeof(WCHAR);
    if (Chars == 0 || Remaining.Buffer[0] != OBJ_NAME_PATH_SEPARATOR)
        return STATUS_INVALID_PARAMETER;

    SessionText.Buffer = Remaining.Buffer + 1;
    SessionText.Length = (Chars - 1) * sizeof(WCHAR);
    SessionText.MaximumLength = SessionText.Length;

    /* The conversion stops at the separator after the number */
    Status = RtlUnicodeStringToInteger(&SessionText, 10, &SessionId);
    if (!NT_SUCCESS(Status))
        return Status;

    for (Split = 1; Split < Chars; Split++)
    {
        if (Remaining.Buffer[Split] == OBJ_NAME_PATH_SEPARATOR)
            break;
    }
    if (Split >= Chars)
        return STATUS_INVALID_PARAMETER;

    PdoName.Buffer = Remaining.Buffer + Split;
    PdoName.Length = (Chars - Split) * sizeof(WCHAR);
    PdoName.MaximumLength = PdoName.Length;

    Status = STATUS_DEVICE_NOT_CONNECTED;
    KeAcquireGuardedMutex(&TermInptGlobals.Lock);

    Session = TermInptFindSession(SessionId);
    if (Session != NULL)
    {
        KeAcquireGuardedMutex(&Session->Lock);
        Port = TermInptFindPort(Session, &PdoName);
        if (Port != NULL && !Port->Leaving)
        {
            FileObject->FsContext = NULL;
            FileObject->FsContext2 = Port;
            ObReferenceObject(Port->Self);
            Status = STATUS_SUCCESS;
        }
        KeReleaseGuardedMutex(&Session->Lock);
    }

    KeReleaseGuardedMutex(&TermInptGlobals.Lock);
    return Status;
}

NTSTATUS
NTAPI
TermInptCreate(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    BOOLEAN IsTermService;
    NTSTATUS Status;

    PAGED_CODE();

    if (DeviceObject != TermInptGlobals.ControlDevice)
        return TermInptPortCreate(DeviceObject, Irp);

    Status = TermInptIsCallerTermService(&IsTermService);
    if (NT_SUCCESS(Status))
    {
        if (IsTermService)
            Status = TermInptOpenPort(Stack->FileObject);
        else
            Status = STATUS_ACCESS_DENIED;
    }

    Irp->IoStatus.Information = 0;
    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

NTSTATUS
NTAPI
TermInptClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PFILE_OBJECT FileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;
    PTERMINPT_PORT Port;

    PAGED_CODE();

    if (DeviceObject != TermInptGlobals.ControlDevice)
        return TermInptPortClose(DeviceObject, Irp);

    Port = FileObject->FsContext2;
    if (Port != NULL)
    {
        FileObject->FsContext2 = NULL;
        ObDereferenceObject(Port->Self);
    }

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/**
 * @brief Opens the class device stacked on the port for win32k, in the calling process.
 *        The open is session aware, the stack belongs to the remote session.
 */
static
NTSTATUS
TermInptOpenForWin32k(
    _In_ PTERMINPT_PORT Port,
    _Out_ PHANDLE Handle)
{
    OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING NoName = RTL_CONSTANT_STRING(L"");
    IO_STATUS_BLOCK IoStatus;
    HANDLE PdoHandle;
    NTSTATUS Status;

    *Handle = NULL;

    Status = ObOpenObjectByPointer(Port->Pdo,
                                   OBJ_KERNEL_HANDLE,
                                   NULL,
                                   GENERIC_READ,
                                   NULL,
                                   KernelMode,
                                   &PdoHandle);
    if (!NT_SUCCESS(Status))
        return Status;

    InitializeObjectAttributes(&Attributes, &NoName, 0, PdoHandle, NULL);
    Status = ZwOpenFile(Handle,
                        GENERIC_READ,
                        &Attributes,
                        &IoStatus,
                        0,
                        FILE_DIRECTORY_FILE | FILE_SESSION_AWARE);
    ZwClose(PdoHandle);
    return Status;
}

NTSTATUS
NTAPI
TermInptDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG InputLength = Stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG OutputLength = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID Buffer = Irp->AssociatedIrp.SystemBuffer;
    PTERMINPT_SESSION Session;
    PTERMINPT_PORT Port;
    ULONG RequestorSession = 0;
    HANDLE Handle;
    NTSTATUS Status;

    PAGED_CODE();

    Irp->IoStatus.Information = 0;

    if (DeviceObject != TermInptGlobals.ControlDevice)
        return TermInptPortDeviceControl(DeviceObject, Irp);

    Port = Stack->FileObject->FsContext2;
    if (Port == NULL)
    {
        Status = STATUS_INVALID_DEVICE_REQUEST;
        goto Complete;
    }

    /* The session lock keeps the port listed while the request runs */
    Status = IoAcquireRemoveLock(&Port->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
    {
        Status = STATUS_DEVICE_NOT_CONNECTED;
        goto Complete;
    }

    Session = Port->Session;
    if (Session == NULL)
    {
        IoReleaseRemoveLock(&Port->RemoveLock, Irp);
        Status = STATUS_DEVICE_NOT_CONNECTED;
        goto Complete;
    }

    KeAcquireGuardedMutex(&Session->Lock);
    IoReleaseRemoveLock(&Port->RemoveLock, Irp);

    switch (Stack->Parameters.DeviceIoControl.IoControlCode)
    {
        case IOCTL_TERMINPT_KEYBOARD_INPUT:
            if (Buffer == NULL || (InputLength % sizeof(KEYBOARD_INPUT_DATA)) != 0)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }
            TermInptInjectKeyboard(Port, Buffer, InputLength / sizeof(KEYBOARD_INPUT_DATA));
            Status = STATUS_SUCCESS;
            break;

        case IOCTL_TERMINPT_MOUSE_INPUT:
            if (Buffer == NULL || (InputLength % sizeof(MOUSE_INPUT_DATA)) != 0)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }
            TermInptInjectMouse(Port, Buffer, InputLength / sizeof(MOUSE_INPUT_DATA));
            Status = STATUS_SUCCESS;
            break;

        case IOCTL_TERMINPT_GET_WIN32K_HANDLE:
            Status = IoGetRequestorSessionId(Irp, &RequestorSession);
            if (!NT_SUCCESS(Status))
                break;

            if (OutputLength != sizeof(HANDLE))
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            if (RequestorSession != PsGetServerSiloServiceSessionId(PsGetCurrentServerSilo()))
            {
                Status = STATUS_ACCESS_DENIED;
                break;
            }

            /* The open goes through the class driver, which must not run under the lock */
            KeReleaseGuardedMutex(&Session->Lock);
            Status = TermInptOpenForWin32k(Port, &Handle);
            KeAcquireGuardedMutex(&Session->Lock);

            if (NT_SUCCESS(Status))
            {
                *(PHANDLE)Buffer = Handle;
                Irp->IoStatus.Information = sizeof(HANDLE);
            }
            break;

        case IOCTL_TERMINPT_WAIT_INDICATORS:
            if (Buffer == NULL || OutputLength != sizeof(TERMINPT_INDICATORS))
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }
            Status = TermInptWaitIndicators(Port, Buffer, Irp);
            break;

        default:
            Status = STATUS_INVALID_DEVICE_REQUEST;
            break;
    }

    KeReleaseGuardedMutex(&Session->Lock);

    if (Status == STATUS_PENDING)
        return Status;

Complete:
    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}
