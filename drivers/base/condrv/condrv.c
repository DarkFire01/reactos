/*
 * PROJECT:     ReactOS Console Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Driver entry, IRP routing and shared helpers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "condrvp.h"

#define NDEBUG
#include <debug.h>

CONDRV_GLOBALS ConDrvGlobals;

/* Same rights as the file generic mapping */
const GENERIC_MAPPING ConDrvGenericMapping =
{
    FILE_GENERIC_READ,
    FILE_GENERIC_WRITE,
    FILE_GENERIC_EXECUTE,
    FILE_ALL_ACCESS
};

typedef
NTSTATUS
(*PCONDRV_OPEN_ROUTINE)(
    _Inout_ PIRP Irp,
    _In_ ULONG Parameter);

typedef struct _CONDRV_NAMESPACE_ENTRY
{
    UNICODE_STRING Name;
    PCONDRV_OPEN_ROUTINE Open;
    ULONG Parameter;
} CONDRV_NAMESPACE_ENTRY;

/* Every name the device understands and what opening it creates */
static const CONDRV_NAMESPACE_ENTRY ConDrvNamespace[] =
{
    { RTL_CONSTANT_STRING(DD_CONDRV_CONNECT_NAME_U), ConDrvOpenConnect, 0 },
    { RTL_CONSTANT_STRING(DD_CONDRV_KERNEL_CONNECT_NAME_U), ConDrvOpenKernelConnect, 0 },
    { RTL_CONSTANT_STRING(DD_CONDRV_REFERENCE_NAME_U), ConDrvOpenReference, 0 },
    { RTL_CONSTANT_STRING(DD_CONDRV_INPUT_NAME_U), ConDrvOpenDefaultClient, CD_IO_OBJECT_TYPE_CURRENT_INPUT },
    { RTL_CONSTANT_STRING(DD_CONDRV_OUTPUT_NAME_U), ConDrvOpenDefaultClient, CD_IO_OBJECT_TYPE_CURRENT_OUTPUT },
    { RTL_CONSTANT_STRING(DD_CONDRV_SERVER_NAME_U), ConDrvOpenServer, 0 },
    { RTL_CONSTANT_STRING(DD_CONDRV_CONSOLE_NAME_U), ConDrvOpenClient, CD_IO_OBJECT_TYPE_GENERIC },
    { RTL_CONSTANT_STRING(DD_CONDRV_CURRENT_IN_NAME_U), ConDrvOpenClient, CD_IO_OBJECT_TYPE_CURRENT_INPUT },
    { RTL_CONSTANT_STRING(DD_CONDRV_CURRENT_OUT_NAME_U), ConDrvOpenClient, CD_IO_OBJECT_TYPE_CURRENT_OUTPUT },
    { RTL_CONSTANT_STRING(DD_CONDRV_SCREEN_BUFFER_NAME_U), ConDrvOpenClient, CD_IO_OBJECT_TYPE_NEW_OUTPUT },
    { RTL_CONSTANT_STRING(DD_CONDRV_BROKER_NAME_U), ConDrvOpenBroker, 0 },
    { RTL_CONSTANT_STRING(DD_CONDRV_DISPLAY_NAME_U), ConDrvOpenDisplay, 0 }
};

DRIVER_INITIALIZE DriverEntry;
static DRIVER_UNLOAD ConDrvUnload;
static DRIVER_DISPATCH ConDrvDispatchCreate;
static DRIVER_DISPATCH ConDrvDispatchRead;
static DRIVER_DISPATCH ConDrvDispatchWrite;
static DRIVER_DISPATCH ConDrvDispatchFlush;
static DRIVER_DISPATCH ConDrvDispatchDeviceControl;
static DRIVER_DISPATCH ConDrvDispatchCleanup;
static DRIVER_DISPATCH ConDrvDispatchClose;
static DRIVER_DISPATCH ConDrvDispatchQuerySecurity;
static DRIVER_DISPATCH ConDrvDispatchSetSecurity;
static FAST_IO_DEVICE_CONTROL ConDrvFastIoDeviceControl;

static FAST_IO_DISPATCH ConDrvFastIoDispatch =
{
    sizeof(FAST_IO_DISPATCH),
    NULL,                       /* FastIoCheckIfPossible */
    NULL,                       /* FastIoRead */
    NULL,                       /* FastIoWrite */
    NULL,                       /* FastIoQueryBasicInfo */
    NULL,                       /* FastIoQueryStandardInfo */
    NULL,                       /* FastIoLock */
    NULL,                       /* FastIoUnlockSingle */
    NULL,                       /* FastIoUnlockAll */
    NULL,                       /* FastIoUnlockAllByKey */
    ConDrvFastIoDeviceControl
};

/**
 * @brief Enters a critical region when the IRQL allows it and takes a push lock.
 * @return TRUE when a critical region was entered.
 */
BOOLEAN
ConDrvAcquireLock(
    _In_ PCONDRV_PUSH_LOCK Lock,
    _In_ BOOLEAN Exclusive)
{
    BOOLEAN Entered = FALSE;

    if (KeGetCurrentIrql() <= APC_LEVEL)
    {
        KeEnterCriticalRegion();
        Entered = TRUE;
    }

    if (Exclusive)
        ExAcquirePushLockExclusiveEx(Lock, 0);
    else
        ExAcquirePushLockSharedEx(Lock, 0);

    return Entered;
}

/**
 * @brief Drops a push lock taken by ConDrvAcquireLock.
 */
VOID
ConDrvReleaseLock(
    _In_ PCONDRV_PUSH_LOCK Lock,
    _In_ BOOLEAN Exclusive,
    _In_ BOOLEAN LeaveRegion)
{
    if (Exclusive)
        ExReleasePushLockExclusiveEx(Lock, 0);
    else
        ExReleasePushLockSharedEx(Lock, 0);

    if (LeaveRegion)
        KeLeaveCriticalRegion();
}

/**
 * @brief Completes an IRP the driver owns and hands back its status.
 */
NTSTATUS
ConDrvFinishIrp(
    _Inout_ PIRP Irp,
    _In_ NTSTATUS Status,
    _In_ ULONG_PTR Information)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/**
 * @brief Gets the process a request is made for. Kernel requests belong to the system.
 */
PEPROCESS
ConDrvRequestorProcess(
    _In_ PIRP Irp)
{
    if (Irp->RequestorMode != UserMode)
        return PsInitialSystemProcess;

    return IoGetRequestorProcess(Irp);
}

/**
 * @brief Looks an extended attribute up by name in a create EA buffer.
 */
PFILE_FULL_EA_INFORMATION
ConDrvFindEa(
    _In_opt_ PVOID EaBuffer,
    _In_z_ PCSTR Name)
{
    PFILE_FULL_EA_INFORMATION Ea = EaBuffer;

    while (Ea != NULL)
    {
        if (_stricmp(Ea->EaName, Name) == 0)
            return Ea;

        if (Ea->NextEntryOffset == 0)
            break;

        Ea = (PFILE_FULL_EA_INFORMATION)((PUCHAR)Ea + Ea->NextEntryOffset);
    }

    return NULL;
}

/**
 * @brief Builds an MDL over the value of a create extended attribute.
 *
 * @param[out] Mdl
 * Receives the MDL, or NULL when the attribute is absent.
 */
NTSTATUS
ConDrvDescribeEa(
    _In_ PIRP Irp,
    _In_z_ PCSTR Name,
    _Out_ PMDL *Mdl)
{
    PFILE_FULL_EA_INFORMATION Ea;
    PMDL ValueMdl;

    *Mdl = NULL;

    Ea = ConDrvFindEa(Irp->AssociatedIrp.SystemBuffer, Name);
    if (Ea == NULL)
        return STATUS_SUCCESS;

    ValueMdl = IoAllocateMdl(&Ea->EaName[Ea->EaNameLength + 1],
                             Ea->EaValueLength,
                             FALSE,
                             TRUE,
                             NULL);
    if (ValueMdl == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    MmBuildMdlForNonPagedPool(ValueMdl);
    *Mdl = ValueMdl;
    return STATUS_SUCCESS;
}

/**
 * @brief Gets the driver object behind a file object when it is of the wanted kind.
 */
PVOID
ConDrvFileObjectContext(
    _In_opt_ PFILE_OBJECT FileObject,
    _In_ CONDRV_OBJECT_KIND Kind)
{
    CONDRV_OBJECT_KIND *Context;

    if ((FileObject == NULL) || (FileObject->DeviceObject != ConDrvGlobals.DeviceObject))
        return NULL;

    Context = FileObject->FsContext;
    if ((Context == NULL) || (*Context != Kind))
        return NULL;

    return Context;
}

/**
 * @brief Frees a message IRP the driver allocated once the server is done with it.
 */
NTSTATUS
NTAPI
ConDrvFreeMessageIrp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_opt_ PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Context);

    IoFreeIrp(Irp);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/**
 * @brief Allocates an IRP that carries a close or disconnect message on its own.
 * @return The new IRP, or FallbackIrp when no memory is left.
 */
PIRP
ConDrvAllocateMessageIrp(
    _In_ PIRP FallbackIrp)
{
    PIRP Irp;

    Irp = IoAllocateIrp(ConDrvGlobals.DeviceObject->StackSize, FALSE);
    if (Irp == NULL)
        return FallbackIrp;

    IoSetCompletionRoutine(Irp, ConDrvFreeMessageIrp, NULL, TRUE, TRUE, TRUE);
    return Irp;
}

/* Gets the object a request was sent to, or NULL for a file the driver never set up */
static
CONDRV_OBJECT_KIND *
ConDrvIrpObject(
    _In_ PIRP Irp)
{
    PFILE_OBJECT FileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;
    CONDRV_OBJECT_KIND *Context;

    if (FileObject == NULL)
        return NULL;

    Context = FileObject->FsContext;
    if ((Context == NULL) || (*Context == 0))
        return NULL;

    return Context;
}

static
NTSTATUS
NTAPI
ConDrvDispatchCreate(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PFILE_OBJECT FileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;
    ULONG Index;

    UNREFERENCED_PARAMETER(DeviceObject);

    for (Index = 0; Index < RTL_NUMBER_OF(ConDrvNamespace); Index++)
    {
        if (RtlCompareUnicodeString(&FileObject->FileName, &ConDrvNamespace[Index].Name, TRUE) == 0)
            return ConDrvNamespace[Index].Open(Irp, ConDrvNamespace[Index].Parameter);
    }

    return ConDrvFinishIrp(Irp, STATUS_NOT_FOUND, 0);
}

static
NTSTATUS
NTAPI
ConDrvDispatchRead(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    CONDRV_OBJECT_KIND *Object = ConDrvIrpObject(Irp);

    UNREFERENCED_PARAMETER(DeviceObject);

    if (Object == NULL)
        return ConDrvFinishIrp(Irp, STATUS_INVALID_PARAMETER, 0);

    if (*Object == ConDrvClientObject)
        return ConDrvClientRead((PCONDRV_CLIENT)Object, Irp);

    return ConDrvFinishIrp(Irp, STATUS_NOT_SUPPORTED, 0);
}

static
NTSTATUS
NTAPI
ConDrvDispatchWrite(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    CONDRV_OBJECT_KIND *Object = ConDrvIrpObject(Irp);

    UNREFERENCED_PARAMETER(DeviceObject);

    if (Object == NULL)
        return ConDrvFinishIrp(Irp, STATUS_INVALID_PARAMETER, 0);

    if (*Object == ConDrvClientObject)
        return ConDrvClientWrite((PCONDRV_CLIENT)Object, Irp);

    return ConDrvFinishIrp(Irp, STATUS_NOT_SUPPORTED, 0);
}

static
NTSTATUS
NTAPI
ConDrvDispatchFlush(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    CONDRV_OBJECT_KIND *Object = ConDrvIrpObject(Irp);

    UNREFERENCED_PARAMETER(DeviceObject);

    if (Object == NULL)
        return ConDrvFinishIrp(Irp, STATUS_INVALID_PARAMETER, 0);

    if (*Object == ConDrvClientObject)
        return ConDrvClientFlush((PCONDRV_CLIENT)Object, Irp);

    return ConDrvFinishIrp(Irp, STATUS_NOT_SUPPORTED, 0);
}

static
NTSTATUS
NTAPI
ConDrvDispatchDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    CONDRV_OBJECT_KIND *Object = ConDrvIrpObject(Irp);

    UNREFERENCED_PARAMETER(DeviceObject);

    if (Object == NULL)
        return ConDrvFinishIrp(Irp, STATUS_INVALID_PARAMETER, 0);

    switch (*Object)
    {
        case ConDrvServerObject:
            return ConDrvServerIoctl((PCONDRV_SERVER)Object, Irp);

        case ConDrvConnectionObject:
            return ConDrvConnectionIoctl((PCONDRV_CONNECTION)Object, Irp);

        case ConDrvClientObject:
            return ConDrvClientIoctl((PCONDRV_CLIENT)Object, Irp);

        case ConDrvBrokerObject:
            return ConDrvBrokerIoctl((PCONDRV_BROKER)Object, Irp);

        default:
            return ConDrvFinishIrp(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);
    }
}

static
NTSTATUS
NTAPI
ConDrvDispatchCleanup(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    CONDRV_OBJECT_KIND *Object = ConDrvIrpObject(Irp);

    UNREFERENCED_PARAMETER(DeviceObject);

    if (Object == NULL)
        return ConDrvFinishIrp(Irp, STATUS_INVALID_PARAMETER, 0);

    if (*Object == ConDrvServerObject)
        return ConDrvServerCleanup((PCONDRV_SERVER)Object, Irp);

    if (*Object == ConDrvBrokerObject)
        return ConDrvBrokerCleanup((PCONDRV_BROKER)Object, Irp);

    return ConDrvFinishIrp(Irp, STATUS_SUCCESS, 0);
}

static
NTSTATUS
NTAPI
ConDrvDispatchClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    CONDRV_OBJECT_KIND *Object = ConDrvIrpObject(Irp);

    UNREFERENCED_PARAMETER(DeviceObject);

    if (Object == NULL)
        return ConDrvFinishIrp(Irp, STATUS_INVALID_PARAMETER, 0);

    switch (*Object)
    {
        case ConDrvServerObject:
            return ConDrvServerClose((PCONDRV_SERVER)Object, Irp);

        case ConDrvConnectionObject:
            return ConDrvConnectionClose((PCONDRV_CONNECTION)Object, Irp);

        case ConDrvClientObject:
            return ConDrvClientClose((PCONDRV_CLIENT)Object, Irp);

        case ConDrvReferenceObject:
            return ConDrvReferenceClose((PCONDRV_REFERENCE)Object, Irp);

        case ConDrvBrokerObject:
            return ConDrvBrokerClose((PCONDRV_BROKER)Object, Irp);

        case ConDrvDisplayObject:
            return ConDrvDisplayClose((PCONDRV_DISPLAY)Object, Irp);

        default:
            return ConDrvFinishIrp(Irp, STATUS_SUCCESS, 0);
    }
}

static
NTSTATUS
NTAPI
ConDrvDispatchQuerySecurity(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    CONDRV_OBJECT_KIND *Object = ConDrvIrpObject(Irp);

    UNREFERENCED_PARAMETER(DeviceObject);

    if (Object == NULL)
        return ConDrvFinishIrp(Irp, STATUS_INVALID_PARAMETER, 0);

    if (*Object == ConDrvServerObject)
        return ConDrvServerQuerySecurity((PCONDRV_SERVER)Object, Irp);

    return ConDrvFinishIrp(Irp, STATUS_NOT_SUPPORTED, 0);
}

static
NTSTATUS
NTAPI
ConDrvDispatchSetSecurity(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    CONDRV_OBJECT_KIND *Object = ConDrvIrpObject(Irp);

    UNREFERENCED_PARAMETER(DeviceObject);

    if (Object == NULL)
        return ConDrvFinishIrp(Irp, STATUS_INVALID_PARAMETER, 0);

    if (*Object == ConDrvServerObject)
        return ConDrvServerSetSecurity((PCONDRV_SERVER)Object, Irp);

    return ConDrvFinishIrp(Irp, STATUS_NOT_SUPPORTED, 0);
}

/**
 * @brief Fast path for the METHOD_NEITHER server, connection, broker and display controls.
 * @return FALSE to let the I/O manager build an IRP instead.
 */
static
BOOLEAN
NTAPI
ConDrvFastIoDeviceControl(
    _In_ PFILE_OBJECT FileObject,
    _In_ BOOLEAN Wait,
    _In_opt_ PVOID InputBuffer,
    _In_ ULONG InputBufferLength,
    _Out_opt_ PVOID OutputBuffer,
    _In_ ULONG OutputBufferLength,
    _In_ ULONG IoControlCode,
    _Out_ PIO_STATUS_BLOCK IoStatus,
    _In_ PDEVICE_OBJECT DeviceObject)
{
    CONDRV_OBJECT_KIND *Object = NULL;

    UNREFERENCED_PARAMETER(Wait);
    UNREFERENCED_PARAMETER(DeviceObject);

    if (FileObject != NULL)
        Object = FileObject->FsContext;

    if ((Object == NULL) || (*Object == 0))
    {
        IoStatus->Information = 0;
        IoStatus->Status = STATUS_INVALID_PARAMETER;
        return TRUE;
    }

    switch (*Object)
    {
        case ConDrvServerObject:
            return ConDrvServerFastIoctl((PCONDRV_SERVER)Object,
                                         InputBuffer,
                                         InputBufferLength,
                                         OutputBuffer,
                                         OutputBufferLength,
                                         IoControlCode,
                                         IoStatus);

        case ConDrvConnectionObject:
            return ConDrvConnectionFastIoctl((PCONDRV_CONNECTION)Object,
                                             InputBuffer,
                                             InputBufferLength,
                                             OutputBuffer,
                                             OutputBufferLength,
                                             IoControlCode,
                                             IoStatus);

        case ConDrvBrokerObject:
            return ConDrvBrokerFastIoctl((PCONDRV_BROKER)Object,
                                         InputBuffer,
                                         InputBufferLength,
                                         OutputBuffer,
                                         OutputBufferLength,
                                         IoControlCode,
                                         IoStatus);

        case ConDrvDisplayObject:
            return ConDrvDisplayFastIoctl((PCONDRV_DISPLAY)Object,
                                          InputBuffer,
                                          InputBufferLength,
                                          OutputBuffer,
                                          OutputBufferLength,
                                          IoControlCode,
                                          IoStatus);

        default:
            return FALSE;
    }
}

static
VOID
NTAPI
ConDrvUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    IoDeleteDevice(DriverObject->DeviceObject);
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING DeviceName = RTL_CONSTANT_STRING(DD_CONDRV_DEVICE_NAME_U);
    PDEVICE_OBJECT DeviceObject = NULL;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(RegistryPath);

    ExInitializePushLock(&ConDrvGlobals.BrokerListLock);
    InitializeListHead(&ConDrvGlobals.BrokerList);
    ExInitializePushLock(&ConDrvGlobals.ServerListLock);
    InitializeListHead(&ConDrvGlobals.ServerList);
    RtlRunOnceInitialize(&ConDrvGlobals.DisplayOnce);

    DriverObject->FastIoDispatch = &ConDrvFastIoDispatch;
    DriverObject->DriverUnload = ConDrvUnload;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = ConDrvDispatchCreate;
    DriverObject->MajorFunction[IRP_MJ_WRITE] = ConDrvDispatchWrite;
    DriverObject->MajorFunction[IRP_MJ_READ] = ConDrvDispatchRead;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = ConDrvDispatchCleanup;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = ConDrvDispatchClose;
    DriverObject->MajorFunction[IRP_MJ_SET_SECURITY] = ConDrvDispatchSetSecurity;
    DriverObject->MajorFunction[IRP_MJ_FLUSH_BUFFERS] = ConDrvDispatchFlush;
    DriverObject->MajorFunction[IRP_MJ_QUERY_SECURITY] = ConDrvDispatchQuerySecurity;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = ConDrvDispatchDeviceControl;

    Status = IoCreateDevice(DriverObject,
                            0,
                            &DeviceName,
                            FILE_DEVICE_CONSOLE,
                            FILE_DEVICE_ALLOW_APPCONTAINER_TRAVERSAL,
                            FALSE,
                            &DeviceObject);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to create the console device, status 0x%lx\n", Status);
        return Status;
    }

    ConDrvGlobals.DeviceObject = DeviceObject;

    /* Every message borrows the stack location below the one the request arrives in */
    DeviceObject->StackSize = 2;
    DeviceObject->Flags |= DO_DIRECT_IO;
    DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;

    return STATUS_SUCCESS;
}
