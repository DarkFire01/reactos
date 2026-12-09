/*
 * PROJECT:     ReactOS HID Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Virtual HID Framework driver, entry and the device under the source driver
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "vhf.h"

#define NDEBUG
#include <debug.h>

/* Interface published when vhf is the function driver */
static const GUID VhfFunctionDriverInterface =
    {0xDEC67F13, 0x71CB, 0x4E6C, {0x8C, 0x6C, 0x4B, 0xD7, 0xB2, 0x99, 0x55, 0xC0}};

/* SystemCodeIntegrityInformation answer, public in winternl.h */
typedef struct _VHF_CI_INFO
{
    ULONG Length;
    ULONG CodeIntegrityOptions;
} VHF_CI_INFO;

#define VHF_CI_INFO_CLASS     103
#define VHF_CI_TESTSIGN       0x02

NTSYSAPI
NTSTATUS
NTAPI
ZwQuerySystemInformation(
    _In_ ULONG SystemInformationClass,
    _Out_writes_bytes_(SystemInformationLength) PVOID SystemInformation,
    _In_ ULONG SystemInformationLength,
    _Out_opt_ PULONG ReturnLength);

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD VhfEvtDeviceAdd;
static EVT_WDF_DEVICE_FILE_CREATE VhfEvtFileCreate;
static EVT_WDF_FILE_CLOSE VhfEvtFileClose;
static EVT_WDF_IO_IN_CALLER_CONTEXT VhfEvtIoInCallerContext;
static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL VhfEvtIoDeviceControl;

#ifdef ALLOC_PRAGMA
#pragma alloc_text(INIT, DriverEntry)
#endif

/**
 * @brief
 * Reads a DWORD from the device hardware key. Missing keys and values read as zero.
 */
static
ULONG
NTAPI
VhfReadHwValue(
    _In_ PWDFDEVICE_INIT DeviceInit,
    _In_ PCWSTR Name)
{
    UNICODE_STRING ValueName;
    WDFKEY Key = NULL;
    ULONG Value = 0;

    RtlInitUnicodeString(&ValueName, Name);
    if (NT_SUCCESS(WdfFdoInitOpenRegistryKey(DeviceInit,
                                             PLUGPLAY_REGKEY_DEVICE,
                                             KEY_READ,
                                             WDF_NO_OBJECT_ATTRIBUTES,
                                             &Key)))
    {
        if (!NT_SUCCESS(WdfRegistryQueryULong(Key, &ValueName, &Value)))
            Value = 0;
        WdfRegistryClose(Key);
    }

    return Value;
}

static
VHF_MODE
NTAPI
VhfQueryMode(
    _In_ PWDFDEVICE_INIT DeviceInit)
{
    ULONG Mode;

    if (VhfReadHwValue(DeviceInit, L"FunctionDriverOptIn") != 0)
        return VhfModeFunction;

    Mode = VhfReadHwValue(DeviceInit, L"VhfMode");
    if (Mode > VhfModeFunction)
    {
        DPRINT1("Ignoring VhfMode %lu\n", Mode);
        return VhfModeKernelFilter;
    }

    return (VHF_MODE)Mode;
}

/**
 * @brief
 * IdleSupported only counts while test signing is on.
 */
static
BOOLEAN
NTAPI
VhfQueryIdleSupport(
    _In_ PWDFDEVICE_INIT DeviceInit)
{
    VHF_CI_INFO Info;

    if (VhfReadHwValue(DeviceInit, L"IdleSupported") == 0)
        return FALSE;

    Info.Length = sizeof(Info);
    Info.CodeIntegrityOptions = 0;
    if (!NT_SUCCESS(ZwQuerySystemInformation(VHF_CI_INFO_CLASS, &Info, sizeof(Info), NULL)))
        return FALSE;

    return (Info.CodeIntegrityOptions & VHF_CI_TESTSIGN) != 0;
}

NTSTATUS
NTAPI
VhfFindChild(
    _In_ PVHF_FDO Fdo,
    _In_ ULONG64 Handle,
    _Out_ PVHF_CHILD *Child)
{
    PLIST_ENTRY Entry;
    PVHF_CHILD Found = NULL;

    WdfSpinLockAcquire(Fdo->ChildLock);
    for (Entry = Fdo->Children.Flink; Entry != &Fdo->Children; Entry = Entry->Flink)
    {
        PVHF_CHILD Candidate = CONTAINING_RECORD(Entry, VHF_CHILD, Link);

        if ((ULONG64)(ULONG_PTR)Candidate->Device == Handle)
        {
            Found = Candidate;
            break;
        }
    }
    WdfSpinLockRelease(Fdo->ChildLock);

    *Child = Found;
    return Found ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

/**
 * @brief
 * Fetches the child named by the leading handle of a VHF request.
 */
static
NTSTATUS
NTAPI
VhfChildFromRequest(
    _In_ PVHF_FDO Fdo,
    _In_ WDFREQUEST Request,
    _In_ size_t MinLength,
    _Out_ PVOID *Input,
    _Out_ PVHF_CHILD *Child)
{
    NTSTATUS Status;

    *Child = NULL;
    Status = WdfRequestRetrieveInputBuffer(Request, MinLength, Input, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    return VhfFindChild(Fdo, *(PULONG64)*Input, Child);
}

static
NTSTATUS
NTAPI
VhfCreateChild(
    _In_ PVHF_FDO Fdo,
    _In_ WDFREQUEST Request)
{
    PVHFW_CREATE_OUT Output;
    PVHFW_CREATE_IN Input;
    WDFFILEOBJECT FileObject;
    WDFDEVICE ChildDevice = NULL;
    PVHF_CHILD Child;
    size_t InputLength;
    NTSTATUS Status;

    /* Newest layout first, then the two older ones */
    Status = WdfRequestRetrieveInputBuffer(Request, sizeof(*Input), (PVOID *)&Input, &InputLength);
    if (Status == STATUS_BUFFER_TOO_SMALL)
    {
        Status = WdfRequestRetrieveInputBuffer(Request,
                                               VHFW_CREATE_IN_NO_HWIDS,
                                               (PVOID *)&Input,
                                               &InputLength);
    }
    if (Status == STATUS_BUFFER_TOO_SMALL)
    {
        Status = WdfRequestRetrieveInputBuffer(Request,
                                               VHFW_CREATE_IN_BASE,
                                               (PVOID *)&Input,
                                               &InputLength);
    }
    if (!NT_SUCCESS(Status))
        return Status;

    Status = WdfRequestRetrieveOutputBuffer(Request, sizeof(*Output), (PVOID *)&Output, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    FileObject = WdfRequestGetFileObject(Request);
    if (FileObject)
        VhfFileGet(FileObject)->MadeChild = TRUE;

    Status = VhfChildCreate(Fdo,
                            FileObject,
                            Input,
                            InputLength,
                            WdfRequestGetRequestorMode(Request),
                            WdfRequestIsFrom32BitProcess(Request),
                            &ChildDevice);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Child creation failed 0x%08lx\n", Status);
        return Status;
    }

    Child = VhfChildGet(ChildDevice);
    WdfSpinLockAcquire(Fdo->ChildLock);
    InsertTailList(&Fdo->Children, &Child->Link);
    WdfSpinLockRelease(Fdo->ChildLock);

    Output->Device = (ULONG64)(ULONG_PTR)ChildDevice;
    Output->MaxReportLength = VhfChildMaxReportLength(Child);
    WdfRequestSetInformation(Request, sizeof(*Output));
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
VhfDeleteChild(
    _In_ PVHF_FDO Fdo,
    _In_ WDFREQUEST Request)
{
    WDFDEVICE Target;
    WDFDEVICE Next = NULL;
    PVHF_CHILD Child;
    PVOID Input;
    NTSTATUS Status;

    Status = VhfChildFromRequest(Fdo, Request, sizeof(ULONG64), &Input, &Child);
    if (!NT_SUCCESS(Status))
        return Status;

    Target = Child->Device;
    WdfFdoLockStaticChildListForIteration(Fdo->Device);
    while ((Next = WdfFdoRetrieveNextStaticChild(Fdo->Device, Next, WdfRetrieveAllChildren)) != NULL)
    {
        if (Next == Target)
        {
            Status = WdfPdoMarkMissing(Target);
            break;
        }
    }
    WdfFdoUnlockStaticChildListFromIteration(Fdo->Device);

    if (!Next)
        Status = STATUS_NO_SUCH_DEVICE;

    return Status;
}

/**
 * @brief
 * Kernel filter mode refuses user mode senders that have a handle.
 */
static
NTSTATUS
NTAPI
VhfCheckSender(
    _In_ PVHF_FDO Fdo,
    _In_ WDFREQUEST Request)
{
    if (Fdo->Mode == VhfModeKernelFilter &&
        WdfRequestGetRequestorMode(Request) == UserMode &&
        WdfRequestGetFileObject(Request) != NULL)
    {
        return STATUS_ACCESS_DENIED;
    }

    return STATUS_SUCCESS;
}

static
BOOLEAN
NTAPI
VhfIsClientCode(
    _In_ ULONG IoControlCode)
{
    switch (IoControlCode)
    {
        case IOCTL_VHFW_RESERVED:
        case IOCTL_VHFW_CREATE:
        case IOCTL_VHFW_DELETE:
        case IOCTL_VHFW_WAIT_READ_SLOT:
        case IOCTL_VHFW_SUBMIT_REPORT:
        case IOCTL_VHFW_WAIT_OPERATION:
        case IOCTL_VHFW_FINISH_OPERATION:
            return TRUE;
        default:
            return FALSE;
    }
}

/**
 * @brief
 * Client requests that carry caller buffers are served here, before they reach a queue.
 */
static
VOID
NTAPI
VhfEvtIoInCallerContext(
    _In_ WDFDEVICE Device,
    _In_ WDFREQUEST Request)
{
    PVHF_FDO Fdo = VhfFdoGet(Device);
    WDF_REQUEST_PARAMETERS Params;
    PVHF_CHILD Child;
    PVOID Input;
    NTSTATUS Status;
    ULONG Code;

    WDF_REQUEST_PARAMETERS_INIT(&Params);
    WdfRequestGetParameters(Request, &Params);
    Code = Params.Parameters.DeviceIoControl.IoControlCode;

    if (Params.Type != WdfRequestTypeDeviceControl)
        goto Enqueue;

    if (VhfIsClientCode(Code))
    {
        Status = VhfCheckSender(Fdo, Request);
        if (!NT_SUCCESS(Status))
            goto Complete;
    }

    switch (Code)
    {
        case IOCTL_VHFW_RESERVED:
            Status = STATUS_NOT_IMPLEMENTED;
            goto Complete;

        case IOCTL_VHFW_CREATE:
            if (KeGetCurrentIrql() != PASSIVE_LEVEL)
            {
                Status = STATUS_INVALID_PARAMETER;
                goto Complete;
            }
            Status = VhfCreateChild(Fdo, Request);
            break;

        case IOCTL_VHFW_DELETE:
            Status = VhfDeleteChild(Fdo, Request);
            break;

        case IOCTL_VHFW_SUBMIT_REPORT:
            Status = VhfChildFromRequest(Fdo, Request, sizeof(VHFW_SUBMIT_IN), &Input, &Child);
            if (NT_SUCCESS(Status))
                Status = VhfReadLoopSubmit(&Child->Read, Request, Input);
            break;

        case IOCTL_VHFW_WAIT_OPERATION:
            Status = VhfChildFromRequest(Fdo, Request, sizeof(ULONG64), &Input, &Child);
            if (NT_SUCCESS(Status))
                Status = VhfPullLoopWait(&Child->Pull, Request, TRUE);
            break;

        case IOCTL_VHFW_FINISH_OPERATION:
            Status = VhfChildFromRequest(Fdo, Request, sizeof(VHFW_FINISH_IN), &Input, &Child);
            if (NT_SUCCESS(Status))
                Status = VhfPullLoopFinish(&Child->Pull, Request, Input);
            break;

        default:
            goto Enqueue;
    }

    if (Status == STATUS_PENDING)
        goto Enqueue;

Complete:
    WdfRequestComplete(Request, Status);
    return;

Enqueue:
    Status = WdfDeviceEnqueueRequest(Device, Request);
    if (!NT_SUCCESS(Status))
    {
        /* A wait mapped its buffer above */
        if (VhfWaiterGet(Request)->Mdl)
        {
            MmUnlockPages(VhfWaiterGet(Request)->Mdl);
            IoFreeMdl(VhfWaiterGet(Request)->Mdl);
            VhfWaiterGet(Request)->Mdl = NULL;
        }
        WdfRequestComplete(Request, Status);
    }
}

static
VOID
NTAPI
VhfEvtIoDeviceControl(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputBufferLength,
    _In_ size_t InputBufferLength,
    _In_ ULONG IoControlCode)
{
    WDFDEVICE Device = WdfIoQueueGetDevice(Queue);
    PVHF_FDO Fdo = VhfFdoGet(Device);
    WDF_REQUEST_SEND_OPTIONS Options;
    PVHF_CHILD Child;
    PVOID Input;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(InputBufferLength);

    switch (IoControlCode)
    {
        /* These never get past the caller context callback */
        case IOCTL_VHFW_CREATE:
        case IOCTL_VHFW_DELETE:
        case IOCTL_VHFW_SUBMIT_REPORT:
        case IOCTL_VHFW_FINISH_OPERATION:
            Status = STATUS_INTERNAL_ERROR;
            break;

        case IOCTL_VHFW_WAIT_READ_SLOT:
            Status = VhfChildFromRequest(Fdo, Request, sizeof(ULONG64), &Input, &Child);
            if (NT_SUCCESS(Status))
                Status = VhfReadLoopWait(&Child->Read, Request);
            break;

        case IOCTL_VHFW_WAIT_OPERATION:
            Status = VhfChildFromRequest(Fdo, Request, sizeof(ULONG64), &Input, &Child);
            if (NT_SUCCESS(Status))
                Status = VhfPullLoopWait(&Child->Pull, Request, FALSE);
            break;

        case IOCTL_VHFW_RESET_DONE:
            Status = VhfChildResetDone(Fdo, Request);
            break;

        case IOCTL_VHFW_QUERY_POWER:
            if (!Fdo->IdleSupported)
                goto Forward;
            Status = VhfChildQueryPower(Fdo, Request);
            break;

        case IOCTL_VHFW_WAKE_STATUS:
            if (!Fdo->IdleSupported)
                goto Forward;
            Status = VhfChildWakeStatus(Fdo, Request);
            break;

        default:
            goto Forward;
    }

    if (Status != STATUS_PENDING)
        WdfRequestComplete(Request, Status);
    return;

Forward:
    WDF_REQUEST_SEND_OPTIONS_INIT(&Options, WDF_REQUEST_SEND_OPTION_SEND_AND_FORGET);
    if (!WdfRequestSend(Request, WdfDeviceGetIoTarget(Device), &Options))
        WdfRequestComplete(Request, WdfRequestGetStatus(Request));
}

/**
 * @brief
 * In UMDF filter mode only the UMDF host may open the device.
 */
static
VOID
NTAPI
VhfEvtFileCreate(
    _In_ WDFDEVICE Device,
    _In_ WDFREQUEST Request,
    _In_ WDFFILEOBJECT FileObject)
{
    PIO_STACK_LOCATION Stack;
    NTSTATUS Status = STATUS_SUCCESS;
    PIRP Irp;

    UNREFERENCED_PARAMETER(FileObject);

    if (VhfFdoGet(Device)->Mode == VhfModeUmdfFilter)
    {
        Irp = WdfRequestWdmGetIrp(Request);
        Stack = IoGetCurrentIrpStackLocation(Irp);
        if ((Irp->RequestorMode == UserMode || (Stack->Flags & SL_FORCE_ACCESS_CHECK)) &&
            !(Irp->Flags & IRP_UM_DRIVER_INITIATED_IO))
        {
            Status = STATUS_ACCESS_DENIED;
        }
    }

    WdfRequestComplete(Request, Status);
}

/**
 * @brief
 * Children made through a handle go away when it closes.
 */
static
VOID
NTAPI
VhfEvtFileClose(
    _In_ WDFFILEOBJECT FileObject)
{
    WDFDEVICE Device;
    WDFDEVICE Next = NULL;
    NTSTATUS Status;

    if (!VhfFileGet(FileObject)->MadeChild)
        return;

    Device = WdfFileObjectGetDevice(FileObject);
    WdfFdoLockStaticChildListForIteration(Device);
    while ((Next = WdfFdoRetrieveNextStaticChild(Device, Next, WdfRetrieveAllChildren)) != NULL)
    {
        if (VhfChildGet(Next)->Owner != FileObject)
            continue;

        Status = WdfPdoMarkMissing(Next);
        if (!NT_SUCCESS(Status))
            DPRINT1("WdfPdoMarkMissing failed 0x%08lx\n", Status);
    }
    WdfFdoUnlockStaticChildListFromIteration(Device);
}

static
NTSTATUS
NTAPI
VhfEvtDeviceAdd(
    _In_ WDFDRIVER Driver,
    _Inout_ PWDFDEVICE_INIT DeviceInit)
{
    WDF_OBJECT_ATTRIBUTES RequestAttributes;
    WDF_OBJECT_ATTRIBUTES DeviceAttributes;
    WDF_OBJECT_ATTRIBUTES FileAttributes;
    WDF_OBJECT_ATTRIBUTES LockAttributes;
    WDF_FILEOBJECT_CONFIG FileConfig;
    WDF_IO_QUEUE_CONFIG QueueConfig;
    BOOLEAN IdleSupported;
    WDFDEVICE Device;
    VHF_MODE Mode;
    PVHF_FDO Fdo;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Driver);

    Mode = VhfQueryMode(DeviceInit);
    if (Mode != VhfModeFunction)
        WdfFdoInitSetFilter(DeviceInit);

    IdleSupported = VhfQueryIdleSupport(DeviceInit);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&RequestAttributes, VHF_WAITER);
    WdfDeviceInitSetRequestAttributes(DeviceInit, &RequestAttributes);
    WdfDeviceInitSetIoInCallerContextCallback(DeviceInit, VhfEvtIoInCallerContext);

    if (Mode == VhfModeKernelFilter)
    {
        WDF_FILEOBJECT_CONFIG_INIT(&FileConfig, NULL, VhfEvtFileClose, NULL);
    }
    else
    {
        WDF_FILEOBJECT_CONFIG_INIT(&FileConfig, VhfEvtFileCreate, VhfEvtFileClose, NULL);
        FileConfig.AutoForwardCleanupClose = (Mode == VhfModeUmdfFilter) ? WdfFalse : WdfUseDefault;
    }
    FileConfig.FileObjectClass = WdfFileObjectWdfCanUseFsContext | WdfFileObjectCanBeOptional;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&FileAttributes, VHF_FILE);
    WdfDeviceInitSetFileObjectConfig(DeviceInit, &FileConfig, &FileAttributes);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&DeviceAttributes, VHF_FDO);
    Status = WdfDeviceCreate(&DeviceInit, &DeviceAttributes, &Device);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WdfDeviceCreate failed 0x%08lx\n", Status);
        return Status;
    }

    Fdo = VhfFdoGet(Device);
    Fdo->Device = Device;
    Fdo->Mode = Mode;
    Fdo->IdleSupported = IdleSupported;
    InitializeListHead(&Fdo->Children);

    WDF_OBJECT_ATTRIBUTES_INIT(&LockAttributes);
    LockAttributes.ParentObject = Device;
    Status = WdfSpinLockCreate(&LockAttributes, &Fdo->ChildLock);
    if (!NT_SUCCESS(Status))
        return Status;

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&QueueConfig, WdfIoQueueDispatchParallel);
    QueueConfig.EvtIoDeviceControl = VhfEvtIoDeviceControl;
    Status = WdfIoQueueCreate(Device, &QueueConfig, WDF_NO_OBJECT_ATTRIBUTES, &Fdo->Queue);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Mode == VhfModeFunction)
        Status = WdfDeviceCreateDeviceInterface(Device, &VhfFunctionDriverInterface, NULL);

    return Status;
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG Config;

    WDF_DRIVER_CONFIG_INIT(&Config, VhfEvtDeviceAdd);
    Config.DriverPoolTag = VHF_TAG;

    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &Config, WDF_NO_HANDLE);
}
