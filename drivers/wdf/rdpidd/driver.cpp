/*
 * PROJECT:     ReactOS Remote Desktop Indirect Display Driver
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Driver entry, device setup, file objects and the control queue
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "rdpiddp.h"

/* Command codes each control code may carry */
static const ULONG RdpIddDirectCommands[] =
{
    RDPIDD_CMD_BIND, RDPIDD_CMD_LOAD_ENCODER, RDPIDD_CMD_FORCE_BUGCHECK, RDPIDD_CMD_FRAME_DUMP,
    RDPIDD_CMD_START_PROCESSOR, RDPIDD_CMD_STOP_PROCESSOR, RDPIDD_CMD_OPEN_FILE_CHANNEL,
    RDPIDD_CMD_QUERY_VERSION, RDPIDD_CMD_UNLOAD_ENCODER, RDPIDD_CMD_UNBIND,
    RDPIDD_CMD_PEEK_FILE_CHANNEL, RDPIDD_CMD_SET_PROPERTIES, RDPIDD_CMD_LIMIT_ENCODER_ACCESS
};

static const ULONG RdpIddDeferredCommands[] =
{
    RDPIDD_CMD_SET_CURSOR_MODE, RDPIDD_CMD_SET_MONITORS, RDPIDD_CMD_SET_REENCODE_COUNT,
    RDPIDD_CMD_RAIL_FRAME_MARKER, RDPIDD_CMD_RAIL_SURFACE_UPDATE, RDPIDD_CMD_RAIL_PASSTHROUGH
};

static EVT_WDF_DRIVER_DEVICE_ADD RdpIddEvtDeviceAdd;
static EVT_WDF_DEVICE_PREPARE_HARDWARE RdpIddEvtPrepareHardware;
static EVT_WDF_DEVICE_RELEASE_HARDWARE RdpIddEvtReleaseHardware;
static EVT_WDF_DEVICE_FILE_CREATE RdpIddEvtFileCreate;
static EVT_WDF_FILE_CLOSE RdpIddEvtFileClose;
static EVT_WDF_REQUEST_IMPERSONATE RdpIddEvtCheckCaller;
static EVT_WDF_OBJECT_CONTEXT_CLEANUP RdpIddEvtDeviceCleanup;
static EVT_WDF_IO_QUEUE_IO_READ RdpIddEvtIoRead;
static EVT_WDF_IO_QUEUE_IO_WRITE RdpIddEvtIoWrite;

/* HRESULTs with a fixed NTSTATUS counterpart */
static const struct
{
    ULONG Result;
    ULONG Status;
} RdpIddStatusMap[] =
{
    { 0x80004005, 0xC0000001 }, { 0x80070001, 0xC0000002 }, { 0x80070002, 0xC0000034 },
    { 0x80070003, 0xC000003A }, { 0x8007000E, 0xC0000017 }, { 0x80070057, 0xC000000D },
    { 0x80070070, 0xC000007F }, { 0x8007007A, 0xC0000023 }, { 0x8007007B, 0xC0000033 },
    { 0x8007007E, 0xC0000135 }, { 0x800700EA, 0x80000005 }, { 0x80070216, 0xC0000095 },
    { 0x8007023E, 0xC0000025 }, { 0x80070246, 0xC0000161 }, { 0x80070247, 0xC0000163 },
    { 0x80070272, 0xC0000273 }, { 0x8007047E, 0xC0000059 }, { 0x8007050C, 0xC000042B },
    { 0x8007054F, 0xC00000E5 }, { 0x800705B9, 0xC000A083 }
};

/**
 * @brief
 * Converts an HRESULT to the NTSTATUS a request completes with.
 */
NTSTATUS
RdpIddStatusFromHr(
    _In_ HRESULT Result)
{
    ULONG Value = (ULONG)Result;
    ULONG Index;

    if (Value == 0)
        return STATUS_SUCCESS;

    for (Index = 0; Index < ARRAYSIZE(RdpIddStatusMap); Index++)
    {
        if (RdpIddStatusMap[Index].Result == Value)
            return (NTSTATUS)RdpIddStatusMap[Index].Status;
    }

    if (Value & FACILITY_NT_BIT)
        return (NTSTATUS)(Value & ~FACILITY_NT_BIT);

    if (HRESULT_FACILITY(Value) == FACILITY_WIN32)
        return (Value & 0xFFFF) ? (NTSTATUS)(0xC0070000 | (Value & 0xFFFF)) : STATUS_SUCCESS;

    if (HRESULT_FACILITY(Value) == FACILITY_SECURITY)
        return ((LONG)Value > 0) ? (NTSTATUS)(0xC0090000 | (Value & 0xFFFF)) : (NTSTATUS)Value;

    return STATUS_INTERNAL_ERROR;
}

/**
 * @brief
 * Decides whether the opener may send privileged commands.
 *
 * Runs while impersonating the opener. A remote session only trusts the
 * TermService service SID, the console session trusts Administrators.
 */
static
VOID
NTAPI
STDCALL
RdpIddEvtCheckCaller(
    _In_ WDFREQUEST Request,
    _In_opt_ PVOID Context)
{
    SID_IDENTIFIER_AUTHORITY NtAuthority = SECURITY_NT_AUTHORITY;
    PRDPIDD_DEVICE_CONTEXT DeviceContext = (PRDPIDD_DEVICE_CONTEXT)Context;
    PRDPIDD_FILE_CONTEXT File;
    PSID Sid = NULL;
    BOOL Member = FALSE;
    BOOL Built;

    File = RdpIddGetFileContext(WdfRequestGetFileObject(Request));

    if (DeviceContext->Adapter->ConsoleMode)
    {
        Built = AllocateAndInitializeSid(&NtAuthority, 2,
                                         SECURITY_BUILTIN_DOMAIN_RID,
                                         DOMAIN_ALIAS_RID_ADMINS,
                                         0, 0, 0, 0, 0, 0, &Sid);
    }
    else
    {
        /* NT SERVICE\TermService */
        Built = AllocateAndInitializeSid(&NtAuthority, 6,
                                         SECURITY_SERVICE_ID_BASE_RID,
                                         446051430, 1559341753, 4161941529UL,
                                         1950928533, 810483104,
                                         0, 0, &Sid);
    }

    if (Built)
    {
        if (!CheckTokenMembership(NULL, Sid, &Member))
            Member = FALSE;
        FreeSid(Sid);
    }

    File->Privileged = Member ? TRUE : FALSE;
}

static
VOID
NTAPI
RdpIddEvtFileCreate(
    _In_ WDFDEVICE Device,
    _In_ WDFREQUEST Request,
    _In_ WDFFILEOBJECT FileObject)
{
    PRDPIDD_DEVICE_CONTEXT DeviceContext = RdpIddGetDeviceContext(Device);
    PRDPIDD_FILE_CONTEXT File = RdpIddGetFileContext(FileObject);
    NTSTATUS Status;

    File->RailLockHeld = FALSE;
    File->ProcessId = WdfRequestGetRequestorProcessId(Request);

    if (WdfRequestGetRequestorMode(Request) != UserMode || File->ProcessId != 4)
    {
        Status = WdfRequestImpersonate(Request,
                                       SecurityIdentification,
                                       RdpIddEvtCheckCaller,
                                       DeviceContext);
        if (!NT_SUCCESS(Status))
            DPRINT1("RdpIdd: cannot impersonate process %lu (0x%08lx)\n", File->ProcessId, Status);
    }

    WdfRequestComplete(Request, STATUS_SUCCESS);
}

static
VOID
NTAPI
RdpIddEvtFileClose(
    _In_ WDFFILEOBJECT FileObject)
{
    PRDPIDD_DEVICE_CONTEXT DeviceContext;

    DeviceContext = RdpIddGetDeviceContext(WdfFileObjectGetDevice(FileObject));
    RdpIddAdapterFileClosed(DeviceContext->Adapter, RdpIddGetFileContext(FileObject));
}

/* Read and write requests have no meaning for this device */
static
VOID
NTAPI
RdpIddEvtIoRead(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t Length)
{
    UNREFERENCED_PARAMETER(Queue);
    UNREFERENCED_PARAMETER(Length);

    WdfRequestComplete(Request, STATUS_NOT_SUPPORTED);
}

static
VOID
NTAPI
RdpIddEvtIoWrite(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t Length)
{
    UNREFERENCED_PARAMETER(Queue);
    UNREFERENCED_PARAMETER(Length);

    WdfRequestComplete(Request, STATUS_NOT_SUPPORTED);
}

static
BOOLEAN
RdpIddFindCommand(
    _In_reads_(Count) const ULONG *List,
    _In_ ULONG Count,
    _In_ ULONG Command)
{
    ULONG Index;

    for (Index = 0; Index < Count; Index++)
    {
        if (List[Index] == Command)
            return TRUE;
    }

    return FALSE;
}

/**
 * @brief
 * Retrieves the buffers of one control request and runs it.
 */
static
VOID
RdpIddProcessRequest(
    _In_ WDFDEVICE Device,
    _In_ WDFREQUEST Request)
{
    PRDPIDD_DEVICE_CONTEXT DeviceContext = RdpIddGetDeviceContext(Device);
    WDF_REQUEST_PARAMETERS Parameters;
    PRDPIDD_FILE_CONTEXT File;
    RDPIDD_IO Io;
    ULONG Code;
    ULONG Command;
    BOOLEAN Known;
    NTSTATUS Status;

    RtlZeroMemory(&Io, sizeof(Io));
    WDF_REQUEST_PARAMETERS_INIT(&Parameters);
    WdfRequestGetParameters(Request, &Parameters);

    if (Parameters.Type != WdfRequestTypeDeviceControl)
    {
        WdfRequestComplete(Request, STATUS_BAD_DATA);
        return;
    }

    Code = Parameters.Parameters.DeviceIoControl.IoControlCode;

    if (Parameters.Parameters.DeviceIoControl.OutputBufferLength != 0)
    {
        Status = WdfRequestRetrieveOutputBuffer(Request,
                                                Parameters.Parameters.DeviceIoControl.OutputBufferLength,
                                                &Io.Output,
                                                &Io.OutputLength);
        if (!NT_SUCCESS(Status))
        {
            WdfRequestComplete(Request, Status);
            return;
        }
    }

    File = RdpIddGetFileContext(WdfRequestGetFileObject(Request));

    if (Code == IOCTL_RDPIDD_COMMAND || Code == IOCTL_RDPIDD_DEFERRED_COMMAND)
    {
        Status = WdfRequestRetrieveInputBuffer(Request,
                                               sizeof(RDPIDD_CMD_HEADER),
                                               &Io.Input,
                                               &Io.InputLength);
        if (!NT_SUCCESS(Status))
        {
            WdfRequestComplete(Request, Status);
            return;
        }

        Command = ((PRDPIDD_CMD_HEADER)Io.Input)->Command;
        if (Code == IOCTL_RDPIDD_COMMAND)
            Known = RdpIddFindCommand(RdpIddDirectCommands, ARRAYSIZE(RdpIddDirectCommands), Command);
        else
            Known = RdpIddFindCommand(RdpIddDeferredCommands, ARRAYSIZE(RdpIddDeferredCommands), Command);

        if (!Known)
        {
            DPRINT1("RdpIdd: command 0x%lx is not valid for control code 0x%08lx\n", Command, Code);
            WdfRequestComplete(Request, STATUS_NOT_SUPPORTED);
            return;
        }

        Status = RdpIddAdapterCommand(DeviceContext->Adapter, File, &Io);
    }
    else
    {
        Status = WdfRequestRetrieveInputBuffer(Request,
                                               Parameters.Parameters.DeviceIoControl.InputBufferLength,
                                               &Io.Input,
                                               &Io.InputLength);
        if (!NT_SUCCESS(Status))
        {
            WdfRequestComplete(Request, Status);
            return;
        }

        Status = RdpIddAdapterEncoderRequest(DeviceContext->Adapter, Code, &Io);
    }

    if (NT_SUCCESS(Status))
        WdfRequestCompleteWithInformation(Request, Status, Io.Information);
    else
        WdfRequestComplete(Request, Status);
}

/* Runs requests parked while the encoding processor was not ready */
static
VOID
RdpIddDrainPending(
    _In_ WDFDEVICE Device)
{
    PRDPIDD_DEVICE_CONTEXT DeviceContext = RdpIddGetDeviceContext(Device);
    WDFREQUEST Request;

    DeviceContext->HasPending = FALSE;

    while (NT_SUCCESS(WdfIoQueueRetrieveNextRequest(DeviceContext->PendingQueue, &Request)))
        RdpIddProcessRequest(Device, Request);
}

VOID
NTAPI
RdpIddEvtDeviceIoControl(
    _In_ WDFDEVICE Device,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputBufferLength,
    _In_ size_t InputBufferLength,
    _In_ ULONG IoControlCode)
{
    PRDPIDD_DEVICE_CONTEXT DeviceContext = RdpIddGetDeviceContext(Device);
    BOOLEAN Immediate;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(InputBufferLength);

    AcquireSRWLockShared(&DeviceContext->RundownLock);

    if (!DeviceContext->Running)
    {
        ReleaseSRWLockShared(&DeviceContext->RundownLock);
        DPRINT1("RdpIdd: device no longer takes control code 0x%08lx\n", IoControlCode);
        WdfRequestComplete(Request, STATUS_INVALID_DEVICE_STATE);
        return;
    }

    if (IoControlCode != IOCTL_RDPIDD_COMMAND &&
        IoControlCode != IOCTL_RDPIDD_DEFERRED_COMMAND &&
        IoControlCode != IOCTL_RDPIDD_ENCODER_REQUEST &&
        IoControlCode != IOCTL_RDPIDD_DEFERRED_ENCODER_REQUEST)
    {
        ReleaseSRWLockShared(&DeviceContext->RundownLock);
        DPRINT1("RdpIdd: unsupported control code 0x%08lx\n", IoControlCode);
        WdfRequestComplete(Request, STATUS_NOT_SUPPORTED);
        return;
    }

    Immediate = (IoControlCode == IOCTL_RDPIDD_COMMAND ||
                 IoControlCode == IOCTL_RDPIDD_ENCODER_REQUEST);

    EnterCriticalSection(&DeviceContext->QueueLock);

    if (Immediate || RdpIddAdapterIsReady(DeviceContext->Adapter))
    {
        RdpIddProcessRequest(Device, Request);

        if (DeviceContext->HasPending && RdpIddAdapterIsReady(DeviceContext->Adapter))
            RdpIddDrainPending(Device);
    }
    else
    {
        DeviceContext->HasPending = TRUE;
        Status = WdfRequestForwardToIoQueue(Request, DeviceContext->PendingQueue);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("RdpIdd: cannot park control code 0x%08lx (0x%08lx)\n", IoControlCode, Status);
            WdfRequestComplete(Request, Status);
        }
    }

    LeaveCriticalSection(&DeviceContext->QueueLock);
    ReleaseSRWLockShared(&DeviceContext->RundownLock);
}

static
NTSTATUS
RdpIddCreateQueues(
    _In_ WDFDEVICE Device)
{
    PRDPIDD_DEVICE_CONTEXT DeviceContext = RdpIddGetDeviceContext(Device);
    WDF_IO_QUEUE_CONFIG QueueConfig;
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDFQUEUE DefaultQueue;
    NTSTATUS Status;

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&QueueConfig, WdfIoQueueDispatchParallel);
    QueueConfig.PowerManaged = WdfFalse;
    QueueConfig.EvtIoRead = RdpIddEvtIoRead;
    QueueConfig.EvtIoWrite = RdpIddEvtIoWrite;

    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.SynchronizationScope = WdfSynchronizationScopeQueue;

    Status = WdfIoQueueCreate(Device, &QueueConfig, &Attributes, &DefaultQueue);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = WdfDeviceConfigureRequestDispatching(Device, DefaultQueue, WdfRequestTypeRead);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = WdfDeviceConfigureRequestDispatching(Device, DefaultQueue, WdfRequestTypeWrite);
    if (!NT_SUCCESS(Status))
        return Status;

    WDF_IO_QUEUE_CONFIG_INIT(&QueueConfig, WdfIoQueueDispatchManual);
    return WdfIoQueueCreate(Device, &QueueConfig, WDF_NO_OBJECT_ATTRIBUTES, &DeviceContext->PendingQueue);
}

static
NTSTATUS
NTAPI
RdpIddEvtPrepareHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesRaw,
    _In_ WDFCMRESLIST ResourcesTranslated)
{
    PRDPIDD_DEVICE_CONTEXT DeviceContext = RdpIddGetDeviceContext(Device);
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(ResourcesRaw);
    UNREFERENCED_PARAMETER(ResourcesTranslated);

    Status = RdpIddAdapterStart(DeviceContext->Adapter);
    if (!NT_SUCCESS(Status))
        DPRINT1("RdpIdd: adapter start failed (0x%08lx)\n", Status);

    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
RdpIddEvtReleaseHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesTranslated)
{
    PRDPIDD_DEVICE_CONTEXT DeviceContext = RdpIddGetDeviceContext(Device);

    UNREFERENCED_PARAMETER(ResourcesTranslated);

    AcquireSRWLockExclusive(&DeviceContext->RundownLock);
    DeviceContext->Running = FALSE;
    ReleaseSRWLockExclusive(&DeviceContext->RundownLock);

    RdpIddAdapterStop(DeviceContext->Adapter);

    if (DeviceContext->PendingQueue != NULL)
    {
        WdfIoQueuePurge(DeviceContext->PendingQueue, NULL, NULL);
        DeviceContext->PendingQueue = NULL;
    }

    return STATUS_SUCCESS;
}

static
VOID
NTAPI
RdpIddEvtDeviceCleanup(
    _In_ WDFOBJECT Object)
{
    PRDPIDD_DEVICE_CONTEXT DeviceContext = RdpIddGetDeviceContext(Object);

    if (DeviceContext->Adapter != NULL)
    {
        RdpIddAdapterDestroy(DeviceContext->Adapter);
        DeviceContext->Adapter = NULL;
    }

    if (DeviceContext->QueueLockReady)
    {
        DeleteCriticalSection(&DeviceContext->QueueLock);
        DeviceContext->QueueLockReady = FALSE;
    }
}

/**
 * @brief
 * Configures IddCx for this device, creates it and starts the class extension.
 */
static
NTSTATUS
RdpIddCreateDevice(
    _Inout_ PWDFDEVICE_INIT DeviceInit)
{
    IDD_CX_CLIENT_CONFIG Config;
    WDF_IO_TYPE_CONFIG IoConfig;
    WDF_OBJECT_ATTRIBUTES Attributes;
    PRDPIDD_DEVICE_CONTEXT DeviceContext;
    WDFDEVICE Device;
    NTSTATUS Status;

    IDD_CX_CLIENT_CONFIG_INIT(&Config);
    Config.EvtIddCxDeviceIoControl = RdpIddEvtDeviceIoControl;
    Config.EvtIddCxAdapterInitFinished = RdpIddEvtAdapterInitFinished;
    Config.EvtIddCxAdapterCommitModes2 = RdpIddEvtAdapterCommitModes2;
    Config.EvtIddCxAdapterQueryTargetInfo = RdpIddEvtAdapterQueryTargetInfo;
    Config.EvtIddCxParseMonitorDescription2 = RdpIddEvtParseMonitorDescription2;
    Config.EvtIddCxMonitorGetDefaultDescriptionModes = RdpIddEvtMonitorGetDefaultModes;
    Config.EvtIddCxMonitorQueryTargetModes2 = RdpIddEvtMonitorQueryTargetModes2;
    Config.EvtIddCxMonitorAssignSwapChain = RdpIddEvtMonitorAssignSwapChain;
    Config.EvtIddCxMonitorUnassignSwapChain = RdpIddEvtMonitorUnassignSwapChain;
    Config.EvtIddCxMonitorSetGammaRamp = RdpIddEvtMonitorSetGammaRamp;
    Config.EvtIddCxMonitorSetDefaultHdrMetaData = RdpIddEvtMonitorSetDefaultHdrMetaData;
    Config.EvtIddCxMonitorOPMGetCertificateSize = RdpIddEvtOpmGetCertificateSize;
    Config.EvtIddCxMonitorOPMGetCertificate = RdpIddEvtOpmGetCertificate;
    Config.EvtIddCxMonitorOPMCreateProtectedOutput = RdpIddEvtOpmCreateProtectedOutput;
    Config.EvtIddCxMonitorOPMGetRandomNumber = RdpIddEvtOpmGetRandomNumber;
    Config.EvtIddCxMonitorOPMSetSigningKeyAndSequenceNumbers = RdpIddEvtOpmSetSigningKey;
    Config.EvtIddCxMonitorOPMGetInformation = RdpIddEvtOpmGetInformation;
    Config.EvtIddCxMonitorOPMConfigureProtectedOutput = RdpIddEvtOpmConfigureProtectedOutput;
    Config.EvtIddCxMonitorOPMDestroyProtectedOutput = RdpIddEvtOpmDestroyProtectedOutput;

    Status = IddCxDeviceInitConfig(DeviceInit, &Config);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("RdpIdd: IddCxDeviceInitConfig failed (0x%08lx)\n", Status);
        return Status;
    }

    WDF_IO_TYPE_CONFIG_INIT(&IoConfig);
    IoConfig.ReadWriteIoType = WdfDeviceIoDirect;
    IoConfig.DeviceControlIoType = WdfDeviceIoBuffered;
    WdfDeviceInitSetIoTypeEx(DeviceInit, &IoConfig);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, RDPIDD_DEVICE_CONTEXT);
    Attributes.EvtCleanupCallback = RdpIddEvtDeviceCleanup;

    Status = WdfDeviceCreate(&DeviceInit, &Attributes, &Device);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("RdpIdd: WdfDeviceCreate failed (0x%08lx)\n", Status);
        return Status;
    }

    DeviceContext = RdpIddGetDeviceContext(Device);
    InitializeSRWLock(&DeviceContext->RundownLock);
    InitializeCriticalSection(&DeviceContext->QueueLock);
    DeviceContext->QueueLockReady = TRUE;
    DeviceContext->Running = TRUE;

    Status = RdpIddAdapterCreate(Device, &DeviceContext->Adapter);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("RdpIdd: adapter setup failed (0x%08lx)\n", Status);
        return Status;
    }

    Status = RdpIddCreateQueues(Device);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("RdpIdd: queue setup failed (0x%08lx)\n", Status);
        return Status;
    }

    Status = IddCxDeviceInitialize(Device);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("RdpIdd: IddCxDeviceInitialize failed (0x%08lx)\n", Status);
        return Status;
    }

    DPRINT1("RdpIdd: device added, session %lu\n", DeviceContext->Adapter->SessionId);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
RdpIddEvtDeviceAdd(
    _In_ WDFDRIVER Driver,
    _Inout_ PWDFDEVICE_INIT DeviceInit)
{
    WDF_PNPPOWER_EVENT_CALLBACKS PnpCallbacks;
    WDF_FILEOBJECT_CONFIG FileConfig;
    WDF_OBJECT_ATTRIBUTES FileAttributes;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Driver);

    DPRINT1("RdpIdd: EvtDeviceAdd\n");

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&PnpCallbacks);
    PnpCallbacks.EvtDevicePrepareHardware = RdpIddEvtPrepareHardware;
    PnpCallbacks.EvtDeviceReleaseHardware = RdpIddEvtReleaseHardware;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &PnpCallbacks);

    WDF_FILEOBJECT_CONFIG_INIT(&FileConfig, RdpIddEvtFileCreate, RdpIddEvtFileClose, WDF_NO_EVENT_CALLBACK);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&FileAttributes, RDPIDD_FILE_CONTEXT);
    FileAttributes.SynchronizationScope = WdfSynchronizationScopeDevice;
    WdfDeviceInitSetFileObjectConfig(DeviceInit, &FileConfig, &FileAttributes);

    /* A failed device stays without an adapter; the add itself always succeeds */
    Status = RdpIddCreateDevice(DeviceInit);
    if (!NT_SUCCESS(Status))
        DPRINT1("RdpIdd: device setup failed (0x%08lx)\n", Status);

    return STATUS_SUCCESS;
}

EXTERN_C
NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG Config;
    WDF_OBJECT_ATTRIBUTES Attributes;
    NTSTATUS Status;

    DPRINT1("RdpIdd: DriverEntry\n");

    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    WDF_DRIVER_CONFIG_INIT(&Config, RdpIddEvtDeviceAdd);

    Status = WdfDriverCreate(DriverObject, RegistryPath, &Attributes, &Config, WDF_NO_HANDLE);
    if (!NT_SUCCESS(Status))
        DPRINT1("RdpIdd: WdfDriverCreate failed (0x%08lx)\n", Status);

    return Status;
}
