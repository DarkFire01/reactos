/*
 * PROJECT:     ReactOS Indirect Display Driver Class Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Device setup and the kernel message queue
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "iddcxp.h"

#define IDD_CONFIG_SIZE_1_0 160
#define IDD_CONFIG_SIZE_1_4 168
#define IDD_CONFIG_SIZE_1_10 208

/**
 * @brief
 * Returns the IDD_CX_CLIENT_CONFIG size a client of the given minor version passes, or 0
 * for a minor that was never released.
 */
static
ULONG
IddExpectedConfigSize(
    _In_ ULONG Minor)
{
    switch (Minor)
    {
        case 0:
        case 2:
        case 3:
            return IDD_CONFIG_SIZE_1_0;

        case 4:
        case 6:
        case 7:
        case 8:
        case 9:
            return IDD_CONFIG_SIZE_1_4;

        case 10:
            return IDD_CONFIG_SIZE_1_10;

        case 1:
        case 5:
            return 0;

        default:
            return sizeof(IDD_CX_CLIENT_CONFIG);
    }
}

static
NTSTATUS
IddValidateClientConfig(
    _In_ PIDD_CLIENT Client,
    _In_ const IDD_CX_CLIENT_CONFIG *Config)
{
    ULONG Expected;
    ULONG OpmCount;

    if (Client->Major != IDD_CX_MAJOR)
        return STATUS_INVALID_PARAMETER;

    Expected = IddExpectedConfigSize(Client->Minor);
    if (Expected == 0 || Config->Size != Expected)
    {
        IDD_ERROR("IddCx: IDD_CX_CLIENT_CONFIG size %lu, expected %lu\n", Config->Size, Expected);
        return STATUS_INVALID_PARAMETER;
    }

    /* Before 1.10 these callbacks had no alternatives */
    if (Client->Minor < 10)
    {
        if (Config->EvtIddCxParseMonitorDescription == NULL ||
            Config->EvtIddCxAdapterInitFinished == NULL ||
            Config->EvtIddCxAdapterCommitModes == NULL ||
            Config->EvtIddCxMonitorGetDefaultDescriptionModes == NULL ||
            Config->EvtIddCxMonitorQueryTargetModes == NULL ||
            Config->EvtIddCxMonitorAssignSwapChain == NULL ||
            Config->EvtIddCxMonitorUnassignSwapChain == NULL)
        {
            IDD_ERROR("IddCx: a required client callback is missing\n");
            return STATUS_INVALID_PARAMETER;
        }
    }

    OpmCount = (Config->EvtIddCxMonitorOPMGetCertificateSize != NULL) +
               (Config->EvtIddCxMonitorOPMGetCertificate != NULL) +
               (Config->EvtIddCxMonitorOPMCreateProtectedOutput != NULL) +
               (Config->EvtIddCxMonitorOPMGetRandomNumber != NULL) +
               (Config->EvtIddCxMonitorOPMSetSigningKeyAndSequenceNumbers != NULL) +
               (Config->EvtIddCxMonitorOPMGetInformation != NULL) +
               (Config->EvtIddCxMonitorOPMConfigureProtectedOutput != NULL) +
               (Config->EvtIddCxMonitorOPMDestroyProtectedOutput != NULL);
    if (OpmCount != 0 && OpmCount != 8)
    {
        IDD_ERROR("IddCx: OPM callbacks must be supplied together\n");
        return STATUS_INVALID_PARAMETER;
    }

    if ((Config->EvtIddCxMonitorI2CTransmit == NULL) != (Config->EvtIddCxMonitorI2CReceive == NULL))
    {
        IDD_ERROR("IddCx: I2C transmit and receive must be supplied together\n");
        return STATUS_INVALID_PARAMETER;
    }

    return STATUS_SUCCESS;
}

static
PIDD_DEVICE
IddDeviceFromWdf(
    _In_ WDFDEVICE Device)
{
    return IddGetDevice(Device);
}

static
NTSTATUS
NTAPI
IddEvtCxPreReleaseHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesTranslated)
{
    PIDD_DEVICE IddDevice = IddDeviceFromWdf(Device);

    UNREFERENCED_PARAMETER(ResourcesTranslated);

    if (IddDevice == NULL)
    {
        IDD_ERROR("IddCx: release hardware on an unknown device %p\n", Device);
        return STATUS_SUCCESS;
    }

    if (IddDevice->Adapter != NULL)
        IddAdapterStop(IddDevice->Adapter);

    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
IddEvtCxPostReleaseHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesTranslated)
{
    PIDD_DEVICE IddDevice = IddDeviceFromWdf(Device);

    UNREFERENCED_PARAMETER(ResourcesTranslated);

    if (IddDevice != NULL)
        IddDevice->Adapter = NULL;

    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
IddCxDeviceInitConfigImpl(
    _In_ PIDD_DRIVER_GLOBALS DriverGlobals,
    _Inout_ PWDFDEVICE_INIT DeviceInit,
    _In_ const IDD_CX_CLIENT_CONFIG *Config)
{
    PIDD_CLIENT Client = IddClientFromGlobals(DriverGlobals);
    IDD_CX_PNPPOWER_CALLBACKS Callbacks;
    PWDFCXDEVICE_INIT CxInit;
    NTSTATUS Status;

    if (Client == NULL || Config == NULL)
        return STATUS_INVALID_PARAMETER;

    Status = IddValidateClientConfig(Client, Config);
    if (!NT_SUCCESS(Status))
        return Status;

    CxInit = ((PFN_IDD_WDFCXDEVICEINITALLOCATE)WdfFunctions[WdfCxDeviceInitAllocateTableIndex])(
        WdfDriverGlobals, DeviceInit);
    if (CxInit == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(&Callbacks, sizeof(Callbacks));
    Callbacks.Size = sizeof(Callbacks);
    Callbacks.EvtCxDevicePreReleaseHardware = IddEvtCxPreReleaseHardware;
    Callbacks.EvtCxDevicePostReleaseHardware = IddEvtCxPostReleaseHardware;
    ((PFN_IDD_WDFCXDEVICEINITSETPNPPOWEREVENTCALLBACKS)
        WdfFunctions[WdfCxDeviceInitSetPnpPowerEventCallbacksTableIndex])(WdfDriverGlobals, CxInit, &Callbacks);

    RtlZeroMemory(&Client->Config, sizeof(Client->Config));
    RtlCopyMemory(&Client->Config, Config, min(Config->Size, (ULONG)sizeof(Client->Config)));
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
IddCxDeviceInitOpmModeImpl(
    _In_ PIDD_DRIVER_GLOBALS DriverGlobals,
    _Inout_ PWDFDEVICE_INIT DeviceInit,
    _In_ const ULONG *OpmMode)
{
    PIDD_CLIENT Client = IddClientFromGlobals(DriverGlobals);

    UNREFERENCED_PARAMETER(DeviceInit);

    if (Client == NULL || OpmMode == NULL)
        return STATUS_INVALID_PARAMETER;

    Client->OpmMode = *OpmMode;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Runs one kernel message whose sequence is the expected one.
 */
static
NTSTATUS
IddProcessKernelRequest(
    _In_ PIDD_DEVICE IddDevice,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputLength,
    _In_ size_t InputLength,
    _Out_ PULONG BytesWritten)
{
    PIDD_KERNEL_HEADER Header;
    PVOID Input = NULL;
    PVOID Output = NULL;
    NTSTATUS Status;

    *BytesWritten = 0;

    Status = WdfRequestRetrieveInputBuffer(Request, sizeof(*Header), (PVOID *)&Header, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Header->Sequence != IddDevice->ExpectedSequence)
    {
        IDD_ERROR("IddCx: kernel message sequence %lu, expected %lu\n",
                  Header->Sequence, IddDevice->ExpectedSequence);
        return STATUS_INVALID_PARAMETER;
    }

    IddDevice->ExpectedSequence++;

    if (IddDevice->Adapter == NULL)
        return STATUS_NOT_SUPPORTED;

    if (WdfRequestGetRequestorMode(Request) == UserMode)
        return STATUS_ACCESS_DENIED;

    if (InputLength > MAXULONG || OutputLength > MAXULONG)
        return STATUS_INVALID_PARAMETER;

    if (InputLength != 0)
    {
        Status = WdfRequestRetrieveInputBuffer(Request, InputLength, &Input, NULL);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (OutputLength != 0)
    {
        Status = WdfRequestRetrieveOutputBuffer(Request, OutputLength, &Output, NULL);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (Input == NULL)
        return STATUS_INVALID_PARAMETER;

    return IddAdapterHandleKernelMessage(IddDevice->Adapter,
                                         (ULONG)InputLength,
                                         Input,
                                         (ULONG)OutputLength,
                                         Output,
                                         BytesWritten);
}

static
VOID
IddCompleteKernelRequest(
    _In_ WDFREQUEST Request,
    _In_ NTSTATUS Status,
    _In_ ULONG BytesWritten)
{
    if (!NT_SUCCESS(Status))
        WdfRequestComplete(Request, Status);
    else
        WdfRequestCompleteWithInformation(Request, Status, BytesWritten);
}

/**
 * @brief
 * Takes the parked request carrying a given sequence off the pending queue.
 *
 * @return
 * The request, or NULL if no parked request carries that sequence.
 */
static
WDFREQUEST
IddTakePendingRequest(
    _In_ PIDD_DEVICE IddDevice,
    _In_ ULONG Sequence)
{
    PIDD_REQUEST_SEQUENCE Context;
    WDFREQUEST Previous = NULL;
    WDFREQUEST Found;
    WDFREQUEST Taken;
    NTSTATUS Status;

    for (;;)
    {
        Status = WdfIoQueueFindRequest(IddDevice->PendingQueue, Previous, NULL, NULL, &Found);
        if (Previous != NULL)
            WdfObjectDereference(Previous);

        if (Status == STATUS_NOT_FOUND)
        {
            /* The previous request left the queue; scan again from the start */
            Previous = NULL;
            continue;
        }

        if (!NT_SUCCESS(Status))
            return NULL;

        Context = IddGetRequestSequence(Found);
        if (Context == NULL)
        {
            IDD_ERROR("IddCx: parked request %p has no sequence\n", Found);
            WdfObjectDereference(Found);
            return NULL;
        }

        if (Context->Sequence == Sequence)
        {
            Status = WdfIoQueueRetrieveFoundRequest(IddDevice->PendingQueue, Found, &Taken);
            WdfObjectDereference(Found);

            if (Status == STATUS_NOT_FOUND)
            {
                Previous = NULL;
                continue;
            }

            return NT_SUCCESS(Status) ? Taken : NULL;
        }

        Previous = Found;
    }
}

static
VOID
IddDrainPendingRequests(
    _In_ PIDD_DEVICE IddDevice)
{
    WDF_REQUEST_PARAMETERS Parameters;
    WDFREQUEST Request;
    ULONG BytesWritten;
    NTSTATUS Status;

    while ((Request = IddTakePendingRequest(IddDevice, IddDevice->ExpectedSequence)) != NULL)
    {
        WDF_REQUEST_PARAMETERS_INIT(&Parameters);
        WdfRequestGetParameters(Request, &Parameters);

        Status = IddProcessKernelRequest(IddDevice,
                                         Request,
                                         Parameters.Parameters.DeviceIoControl.OutputBufferLength,
                                         Parameters.Parameters.DeviceIoControl.InputBufferLength,
                                         &BytesWritten);
        IddCompleteKernelRequest(Request, Status, BytesWritten);
    }
}

/**
 * @brief
 * Parks a kernel message that arrived ahead of its turn.
 */
static
NTSTATUS
IddParkKernelRequest(
    _In_ PIDD_DEVICE IddDevice,
    _In_ WDFREQUEST Request,
    _In_ ULONG Sequence)
{
    WDF_OBJECT_ATTRIBUTES Attributes;
    PIDD_REQUEST_SEQUENCE Context;
    ULONG Parked = 0;
    NTSTATUS Status;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, IDD_REQUEST_SEQUENCE);
    Status = WdfObjectAllocateContext(Request, &Attributes, (PVOID *)&Context);
    if (!NT_SUCCESS(Status))
        return Status;

    Context->Sequence = Sequence;

    WdfIoQueueGetState(IddDevice->PendingQueue, &Parked, NULL);
    if (Parked >= IDD_KERNEL_MAX_PENDING)
    {
        IDD_ERROR("IddCx: too many kernel messages ahead of sequence %lu\n", IddDevice->ExpectedSequence);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    return WdfRequestForwardToIoQueue(Request, IddDevice->PendingQueue);
}

static
VOID
IddHandleKernelIoctl(
    _In_ PIDD_DEVICE IddDevice,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputLength,
    _In_ size_t InputLength)
{
    PIDD_KERNEL_HEADER Header;
    ULONG BytesWritten = 0;
    NTSTATUS Status;

    if (IddDevice->Adapter == NULL)
    {
        WdfRequestComplete(Request, STATUS_NOT_SUPPORTED);
        return;
    }

    if (WdfRequestGetRequestorMode(Request) == UserMode)
    {
        WdfRequestComplete(Request, STATUS_ACCESS_DENIED);
        return;
    }

    if (InputLength > MAXULONG || OutputLength > MAXULONG)
    {
        WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
        return;
    }

    Status = WdfRequestRetrieveInputBuffer(Request, sizeof(*Header), (PVOID *)&Header, NULL);
    if (!NT_SUCCESS(Status))
    {
        WdfRequestComplete(Request, Status);
        return;
    }

    if (Header->Sequence != IddDevice->ExpectedSequence)
    {
        Status = IddParkKernelRequest(IddDevice, Request, Header->Sequence);
        if (!NT_SUCCESS(Status))
            WdfRequestComplete(Request, Status);
        return;
    }

    Status = IddProcessKernelRequest(IddDevice, Request, OutputLength, InputLength, &BytesWritten);
    IddDrainPendingRequests(IddDevice);
    IddCompleteKernelRequest(Request, Status, BytesWritten);
}

static
VOID
NTAPI
IddEvtIoDeviceControl(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputBufferLength,
    _In_ size_t InputBufferLength,
    _In_ ULONG IoControlCode)
{
    WDFDEVICE Device = WdfIoQueueGetDevice(Queue);
    PIDD_DEVICE IddDevice = IddDeviceFromWdf(Device);

    if (IddDevice == NULL)
    {
        WdfRequestComplete(Request, STATUS_INVALID_DEVICE_STATE);
        return;
    }

    if (IoControlCode == IOCTL_IDD_KERNEL_MESSAGE)
    {
        IddHandleKernelIoctl(IddDevice, Request, OutputBufferLength, InputBufferLength);
        return;
    }

    if (IddDevice->Config.EvtIddCxDeviceIoControl == NULL)
    {
        WdfRequestComplete(Request, STATUS_NOT_SUPPORTED);
        return;
    }

    IddDevice->Config.EvtIddCxDeviceIoControl(Device,
                                              Request,
                                              OutputBufferLength,
                                              InputBufferLength,
                                              IoControlCode);
}

static
VOID
NTAPI
IddEvtDeviceContextCleanup(
    _In_ WDFOBJECT Object)
{
    UNREFERENCED_PARAMETER(Object);
}

NTSTATUS
NTAPI
IddCxDeviceInitializeImpl(
    _In_ PIDD_DRIVER_GLOBALS DriverGlobals,
    _In_ WDFDEVICE Device)
{
    PIDD_CLIENT Client = IddClientFromGlobals(DriverGlobals);
    WDF_DEVICE_PROPERTY_DATA PropertyData;
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDF_IO_QUEUE_CONFIG QueueConfig;
    IDD_DEVICE_PROPERTY Property;
    PIDD_DEVICE IddDevice;
    NTSTATUS Status;

    if (Client == NULL)
        return STATUS_INVALID_PARAMETER;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, IDD_DEVICE);
    Attributes.EvtCleanupCallback = IddEvtDeviceContextCleanup;
    Status = WdfObjectAllocateContext(Device, &Attributes, (PVOID *)&IddDevice);
    if (!NT_SUCCESS(Status))
    {
        IDD_ERROR("IddCx: device context allocation failed 0x%lx\n", Status);
        return Status;
    }

    /* Mark the devnode as an indirect display until the adapter fills in the details */
    WDF_DEVICE_PROPERTY_DATA_INIT(&PropertyData, &DEVPKEY_IndirectDisplay);
    RtlZeroMemory(&Property, sizeof(Property));
    Status = WdfDeviceAssignProperty(Device, &PropertyData, DEVPROP_TYPE_BINARY, sizeof(Property), &Property);
    if (!NT_SUCCESS(Status))
    {
        IDD_ERROR("IddCx: DEVPKEY_IndirectDisplay could not be set 0x%lx\n", Status);
        return Status;
    }

    IddDevice->Device = Device;
    IddDevice->Client = Client;
    IddDevice->ClientMajor = Client->Major;
    IddDevice->ClientMinor = Client->Minor;
    IddDevice->Config = Client->Config;
    IddDevice->OpmMode = Client->OpmMode;
    IddDevice->ExpectedSequence = 1;

    WDF_IO_QUEUE_CONFIG_INIT(&QueueConfig, WdfIoQueueDispatchSequential);
    QueueConfig.PowerManaged = WdfFalse;
    QueueConfig.EvtIoDeviceControl = IddEvtIoDeviceControl;
    Status = WdfIoQueueCreate(Device, &QueueConfig, WDF_NO_OBJECT_ATTRIBUTES, &IddDevice->IoctlQueue);
    if (!NT_SUCCESS(Status))
    {
        IDD_ERROR("IddCx: IOCTL queue creation failed 0x%lx\n", Status);
        return Status;
    }

    WDF_IO_QUEUE_CONFIG_INIT(&QueueConfig, WdfIoQueueDispatchManual);
    QueueConfig.PowerManaged = WdfFalse;
    Status = WdfIoQueueCreate(Device, &QueueConfig, WDF_NO_OBJECT_ATTRIBUTES, &IddDevice->PendingQueue);
    if (!NT_SUCCESS(Status))
    {
        IDD_ERROR("IddCx: pending queue creation failed 0x%lx\n", Status);
        return Status;
    }

    Status = WdfDeviceConfigureRequestDispatching(Device, IddDevice->IoctlQueue, WdfRequestTypeDeviceControl);
    if (!NT_SUCCESS(Status))
        IDD_ERROR("IddCx: IOCTL dispatching failed 0x%lx\n", Status);

    return Status;
}
