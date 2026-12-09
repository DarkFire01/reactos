/*
 * PROJECT:     ReactOS Game Controller Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Xbox peripherals USB transport: configuration, pipes and sends
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "dc1ctrl.h"

#define NDEBUG
#include <debug.h>

#define DCC_ENDPOINT_ISOCHRONOUS  1
#define DCC_ENDPOINT_INTERRUPT    3

/* Interrupt endpoints polled faster than this are not used for data */
#define DCC_MIN_DATA_INTERVAL  2

/** What one alternate setting offers. */
typedef struct _DCC_SETTING_INFO
{
    BOOLEAN HasIsochronous;
    BOOLEAN HasInterrupt;
    BOOLEAN TooFast;
    BOOLEAN HasInterruptIn;
    UCHAR InInterval;
} DCC_SETTING_INFO, *PDCC_SETTING_INFO;

static EVT_WDF_REQUEST_COMPLETION_ROUTINE DccEvtWriteComplete;
static EVT_WDF_REQUEST_COMPLETION_ROUTINE DccEvtResetComplete;

/**
 * @brief
 * Looks at the endpoints of one alternate setting. Returns FALSE if the setting
 * does not exist.
 */
static
BOOLEAN
NTAPI
DccInspectSetting(
    _In_ PUSB_CONFIGURATION_DESCRIPTOR Config,
    _In_ UCHAR InterfaceNumber,
    _In_ UCHAR Setting,
    _Out_ PDCC_SETTING_INFO Info)
{
    PUSB_INTERFACE_DESCRIPTOR Interface;
    PUSB_ENDPOINT_DESCRIPTOR Endpoint;
    PUCHAR End = (PUCHAR)Config + Config->wTotalLength;
    PUCHAR Cursor;
    UCHAR Found = 0;

    RtlZeroMemory(Info, sizeof(*Info));

    Interface = USBD_ParseConfigurationDescriptorEx(Config, Config, InterfaceNumber, Setting, -1, -1, -1);
    if (Interface == NULL)
        return FALSE;

    Cursor = (PUCHAR)Interface + Interface->bLength;
    while (Found < Interface->bNumEndpoints && Cursor + sizeof(USB_COMMON_DESCRIPTOR) <= End)
    {
        PUSB_COMMON_DESCRIPTOR Common = (PUSB_COMMON_DESCRIPTOR)Cursor;

        if (Common->bLength == 0 || Common->bDescriptorType == USB_INTERFACE_DESCRIPTOR_TYPE)
            break;

        if (Common->bDescriptorType == USB_ENDPOINT_DESCRIPTOR_TYPE &&
            Cursor + sizeof(USB_ENDPOINT_DESCRIPTOR) <= End)
        {
            Endpoint = (PUSB_ENDPOINT_DESCRIPTOR)Cursor;
            Found += 1;

            switch (Endpoint->bmAttributes & USB_ENDPOINT_TYPE_MASK)
            {
                case DCC_ENDPOINT_ISOCHRONOUS:
                    Info->HasIsochronous = TRUE;
                    break;

                case DCC_ENDPOINT_INTERRUPT:
                    Info->HasInterrupt = TRUE;
                    if (Endpoint->bInterval < DCC_MIN_DATA_INTERVAL)
                    {
                        Info->TooFast = TRUE;
                    }
                    else if (USB_ENDPOINT_DIRECTION_IN(Endpoint->bEndpointAddress))
                    {
                        Info->HasInterruptIn = TRUE;
                        Info->InInterval = Endpoint->bInterval;
                    }
                    break;
            }
        }

        Cursor += Common->bLength;
    }

    return TRUE;
}

/**
 * @brief
 * Records an interrupt setting. Of two, the one with the shorter interval becomes
 * the fast setting; a single one is the slow setting.
 */
static
VOID
NTAPI
DccRecordDataSetting(
    _Inout_ PDCC_LAYOUT Layout,
    _Inout_ PUCHAR First,
    _Inout_ PUCHAR FirstInterval,
    _In_ UCHAR Setting,
    _In_ UCHAR Interval,
    _Inout_ PUCHAR Fast,
    _Inout_ PUCHAR Slow)
{
    if (*First == DCC_NO_SETTING)
    {
        *First = Setting;
        *FirstInterval = Interval;
        *Slow = Setting;
        Layout->SlowInterval = Interval;
        return;
    }

    if (*FirstInterval >= Interval)
    {
        *Fast = Setting;
        *Slow = *First;
        Layout->FastInterval = Interval;
        Layout->SlowInterval = *FirstInterval;
    }
    else
    {
        *Fast = *First;
        *Slow = Setting;
        Layout->FastInterval = *FirstInterval;
        Layout->SlowInterval = Interval;
    }
}

/**
 * @brief
 * Walks every interface and alternate setting to find the audio interface, with its
 * streaming and zero bandwidth settings, and the data interface with up to two
 * interrupt settings.
 */
static
VOID
NTAPI
DccScanLayout(
    _In_ PDCC_DEVICE Context,
    _In_ PUSB_CONFIGURATION_DESCRIPTOR Config)
{
    PDCC_LAYOUT Layout = &Context->Layout;
    DCC_SETTING_INFO Info;
    UCHAR InterfaceNumber;
    UCHAR Setting;

    RtlZeroMemory(Layout, sizeof(*Layout));

    for (InterfaceNumber = 0; InterfaceNumber < Context->InterfaceCount; InterfaceNumber++)
    {
        UCHAR Streaming = DCC_NO_SETTING;
        UCHAR Quiet = DCC_NO_SETTING;
        UCHAR First = DCC_NO_SETTING;
        UCHAR FirstInterval = 0;
        UCHAR Fast = DCC_NO_SETTING;
        UCHAR Slow = DCC_NO_SETTING;

        for (Setting = 0; Setting != DCC_NO_SETTING; Setting++)
        {
            if (!DccInspectSetting(Config, InterfaceNumber, Setting, &Info))
                break;

            if (Info.HasIsochronous)
            {
                Streaming = Setting;
                continue;
            }

            if (!Info.HasInterrupt)
            {
                Quiet = Setting;
                continue;
            }

            if (Info.TooFast || !Info.HasInterruptIn)
                continue;

            DccRecordDataSetting(Layout, &First, &FirstInterval, Setting, Info.InInterval, &Fast, &Slow);
        }

        if (Streaming != DCC_NO_SETTING && Quiet != DCC_NO_SETTING)
        {
            Layout->AudioInterface = InterfaceNumber;
            Layout->AudioSetting = Streaming;
            Layout->QuietSetting = Quiet;
            Layout->AudioFound = TRUE;
        }

        if (Fast != DCC_NO_SETTING || Slow != DCC_NO_SETTING)
        {
            Layout->DataInterface = InterfaceNumber;
            Layout->FastSetting = Fast;
            Layout->SlowSetting = Slow;
            Layout->DataFound = TRUE;
        }
    }
}

/**
 * @brief
 * Selects the configuration. A single interface device takes setting 0. Otherwise
 * the audio interface starts at zero bandwidth and the data interface uses its fast
 * setting when it has one.
 */
static
NTSTATUS
NTAPI
DccSelectInterfaces(
    _In_ PDCC_DEVICE Context)
{
    WDF_USB_DEVICE_SELECT_CONFIG_PARAMS Params;
    WDF_USB_INTERFACE_SETTING_PAIR Pairs[DCC_MAX_INTERFACES];
    PDCC_LAYOUT Layout = &Context->Layout;
    UCHAR Index;

    Context->IntervalMode = (Layout->DataFound && Layout->FastSetting != DCC_NO_SETTING) ?
                            DCC_INTERVAL_SINGLE : DCC_INTERVAL_NONE;

    if (Context->InterfaceCount <= 1)
    {
        WDF_USB_DEVICE_SELECT_CONFIG_PARAMS_INIT_SINGLE_INTERFACE(&Params);
        return WdfUsbTargetDeviceSelectConfig(Context->UsbDevice, WDF_NO_OBJECT_ATTRIBUTES, &Params);
    }

    if (!Layout->DataFound || Layout->SlowSetting == DCC_NO_SETTING)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    for (Index = 0; Index < Context->InterfaceCount; Index++)
    {
        Pairs[Index].UsbInterface = WdfUsbTargetDeviceGetInterface(Context->UsbDevice, Index);
        Pairs[Index].SettingIndex = 0;

        if (Layout->AudioFound && Index == Layout->AudioInterface)
        {
            Pairs[Index].SettingIndex = Layout->QuietSetting;
        }
        else if (Index == Layout->DataInterface && Layout->FastSetting != DCC_NO_SETTING)
        {
            Pairs[Index].SettingIndex = Layout->FastSetting;
            Context->IntervalMode = DCC_INTERVAL_FAST;
        }
    }

    WDF_USB_DEVICE_SELECT_CONFIG_PARAMS_INIT_MULTIPLE_INTERFACES(&Params, Context->InterfaceCount, Pairs);
    return WdfUsbTargetDeviceSelectConfig(Context->UsbDevice, WDF_NO_OBJECT_ATTRIBUTES, &Params);
}

/**
 * @brief
 * Takes the first interrupt IN and the first interrupt OUT pipe of the selected
 * configuration. Isochronous pipes belong to audio and are left alone.
 */
static
NTSTATUS
NTAPI
DccFindPipes(
    _In_ PDCC_DEVICE Context)
{
    WDF_USB_PIPE_INFORMATION Info;
    WDFUSBINTERFACE Interface;
    WDFUSBPIPE Pipe;
    UCHAR InterfaceIndex;
    UCHAR PipeCount;
    UCHAR PipeIndex;

    Context->InPipe = NULL;
    Context->OutPipe = NULL;

    for (InterfaceIndex = 0; InterfaceIndex < Context->InterfaceCount; InterfaceIndex++)
    {
        Interface = WdfUsbTargetDeviceGetInterface(Context->UsbDevice, InterfaceIndex);
        if (Interface == NULL)
            continue;

        PipeCount = WdfUsbInterfaceGetNumConfiguredPipes(Interface);
        for (PipeIndex = 0; PipeIndex < PipeCount; PipeIndex++)
        {
            WDF_USB_PIPE_INFORMATION_INIT(&Info);
            Pipe = WdfUsbInterfaceGetConfiguredPipe(Interface, PipeIndex, &Info);
            if (Pipe == NULL)
                continue;

            WdfUsbTargetPipeSetNoMaximumPacketSizeCheck(Pipe);

            if (Info.PipeType != WdfUsbPipeTypeInterrupt)
                continue;

            if (WdfUsbTargetPipeIsInEndpoint(Pipe) && Context->InPipe == NULL)
            {
                Context->InPipe = Pipe;
                Context->InPacketSize = Info.MaximumPacketSize;
            }
            else if (WdfUsbTargetPipeIsOutEndpoint(Pipe) && Context->OutPipe == NULL)
            {
                Context->OutPipe = Pipe;
            }
        }
    }

    if (Context->InPipe == NULL || Context->OutPipe == NULL)
        return STATUS_INVALID_DEVICE_STATE;

    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
DccCreateWriteRequest(
    _In_ PDCC_DEVICE Context)
{
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDF_WORKITEM_CONFIG WorkConfig;
    NTSTATUS Status;

    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.ParentObject = Context->Device;

    Status = WdfRequestCreate(&Attributes,
                              WdfUsbTargetPipeGetIoTarget(Context->OutPipe),
                              &Context->WriteRequest);
    if (!NT_SUCCESS(Status))
        return Status;

    WDF_WORKITEM_CONFIG_INIT(&WorkConfig, DccResetWritePipeWork);
    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.ParentObject = Context->Device;

    return WdfWorkItemCreate(&WorkConfig, &Attributes, &Context->ResetWork);
}

static
NTSTATUS
NTAPI
DccConfigureReader(
    _In_ PDCC_DEVICE Context)
{
    WDF_USB_CONTINUOUS_READER_CONFIG Config;

    WDF_USB_CONTINUOUS_READER_CONFIG_INIT(&Config, DccEvtReadComplete, Context, Context->InPacketSize);
    Config.NumPendingReads = DCC_PENDING_READS;

    return WdfUsbTargetPipeConfigContinuousReader(Context->InPipe, &Config);
}

/**
 * @brief
 * Reads the configuration, picks the interfaces and pipes, and sets up the reader
 * and the write request. Runs once from prepare hardware.
 */
NTSTATUS
NTAPI
DccConfigureUsbDevice(
    _In_ PDCC_DEVICE Context)
{
    WDF_USB_DEVICE_INFORMATION Information;
    PUSB_CONFIGURATION_DESCRIPTOR Config;
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDFMEMORY Memory;
    USHORT Size = 0;
    NTSTATUS Status;

    if (Context->UsbDevice == NULL)
    {
        Status = WdfUsbTargetDeviceCreate(Context->Device, WDF_NO_OBJECT_ATTRIBUTES, &Context->UsbDevice);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    Status = WdfUsbTargetDeviceRetrieveConfigDescriptor(Context->UsbDevice, NULL, &Size);
    if (Status != STATUS_BUFFER_TOO_SMALL)
        return NT_SUCCESS(Status) ? STATUS_DEVICE_CONFIGURATION_ERROR : Status;

    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.ParentObject = Context->UsbDevice;
    Status = WdfMemoryCreate(&Attributes, NonPagedPoolNx, DCC_POOL_TAG, Size, &Memory, (PVOID *)&Config);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = WdfUsbTargetDeviceRetrieveConfigDescriptor(Context->UsbDevice, Config, &Size);
    if (!NT_SUCCESS(Status))
        return Status;

    WDF_USB_DEVICE_INFORMATION_INIT(&Information);
    WdfUsbTargetDeviceRetrieveInformation(Context->UsbDevice, &Information);
    Context->UsbVersion = Information.UsbdVersionInformation.Supported_USB_Version;
    Context->Configured = TRUE;

    Context->InterfaceCount = WdfUsbTargetDeviceGetNumInterfaces(Context->UsbDevice);
    if (Context->InterfaceCount > DCC_MAX_INTERFACES)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    DccScanLayout(Context, Config);

    Status = DccSelectInterfaces(Context);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = DccFindPipes(Context);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = DccCreateWriteRequest(Context);
    if (!NT_SUCCESS(Status))
        return Status;

    return DccConfigureReader(Context);
}

NTSTATUS
NTAPI
DccStartPipes(
    _In_ PDCC_DEVICE Context)
{
    NTSTATUS Status;

    if (Context->InPipe != NULL)
    {
        Status = WdfIoTargetStart(WdfUsbTargetPipeGetIoTarget(Context->InPipe));
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (Context->OutPipe == NULL)
        return STATUS_SUCCESS;

    return WdfIoTargetStart(WdfUsbTargetPipeGetIoTarget(Context->OutPipe));
}

VOID
NTAPI
DccStopPipes(
    _In_ PDCC_DEVICE Context)
{
    if (Context->InPipe != NULL)
        WdfIoTargetStop(WdfUsbTargetPipeGetIoTarget(Context->InPipe), WdfIoTargetCancelSentIo);

    if (Context->OutPipe != NULL)
        WdfIoTargetStop(WdfUsbTargetPipeGetIoTarget(Context->OutPipe), WdfIoTargetCancelSentIo);
}

/**
 * @brief
 * Finishes the send in flight and signals a power down waiting for it.
 */
static
VOID
NTAPI
DccCompleteSend(
    _In_ PDCC_DEVICE Context,
    _In_ NTSTATUS Status)
{
    WDF_REQUEST_REUSE_PARAMS Reuse;
    WDFREQUEST Request = Context->CurrentSend;

    Context->CurrentSend = NULL;

    WDF_REQUEST_REUSE_PARAMS_INIT(&Reuse, WDF_REQUEST_REUSE_NO_FLAGS, STATUS_SUCCESS);
    WdfRequestReuse(Context->WriteRequest, &Reuse);

    if (Request == NULL)
        return;

    WdfRequestCompleteWithInformation(Request, Status, 0);

    if (InterlockedCompareExchangePointer((PVOID *)&Context->PowerOffSend, NULL, Request) == Request)
    {
        KeSetEvent(&Context->PowerOffSent, IO_NO_INCREMENT, FALSE);
    }
}

static
VOID
NTAPI
DccEvtWriteComplete(
    _In_ WDFREQUEST Request,
    _In_ WDFIOTARGET Target,
    _In_ PWDF_REQUEST_COMPLETION_PARAMS Params,
    _In_ WDFCONTEXT Owner)
{
    PDCC_DEVICE Context = Owner;

    UNREFERENCED_PARAMETER(Request);
    UNREFERENCED_PARAMETER(Target);

    if (NT_SUCCESS(Params->IoStatus.Status))
    {
        DccCompleteSend(Context, Params->IoStatus.Status);
        return;
    }

    /* The pipe is reset first; the send fails once that is done */
    Context->WriteFailure = Params->IoStatus.Status;
    WdfWorkItemEnqueue(Context->ResetWork);
}

static
VOID
NTAPI
DccEvtResetComplete(
    _In_ WDFREQUEST Request,
    _In_ WDFIOTARGET Target,
    _In_ PWDF_REQUEST_COMPLETION_PARAMS Params,
    _In_ WDFCONTEXT Owner)
{
    PDCC_DEVICE Context = Owner;

    UNREFERENCED_PARAMETER(Request);
    UNREFERENCED_PARAMETER(Target);
    UNREFERENCED_PARAMETER(Params);

    DccCompleteSend(Context, Context->WriteFailure);
}

VOID
NTAPI
DccResetWritePipeWork(
    _In_ WDFWORKITEM WorkItem)
{
    PDCC_DEVICE Context = DccDeviceGet(WdfWorkItemGetParentObject(WorkItem));
    WDF_REQUEST_REUSE_PARAMS Reuse;
    WDFIOTARGET Target = WdfUsbTargetPipeGetIoTarget(Context->OutPipe);

    WDF_REQUEST_REUSE_PARAMS_INIT(&Reuse, WDF_REQUEST_REUSE_NO_FLAGS, STATUS_SUCCESS);
    if (NT_SUCCESS(WdfRequestReuse(Context->WriteRequest, &Reuse)) &&
        NT_SUCCESS(WdfUsbTargetPipeFormatRequestForReset(Context->OutPipe, Context->WriteRequest)))
    {
        WdfRequestSetCompletionRoutine(Context->WriteRequest, DccEvtResetComplete, Context);
        if (WdfRequestSend(Context->WriteRequest, Target, WDF_NO_SEND_OPTIONS))
            return;
    }

    DccCompleteSend(Context, Context->WriteFailure);
}

/**
 * @brief
 * Validates one message behind its link header and writes it to the data pipe.
 * Returns STATUS_PENDING once the write is on its way.
 */
NTSTATUS
NTAPI
DccProcessSendRequest(
    _In_ PDCC_DEVICE Context,
    _In_ WDFREQUEST Request)
{
    WDF_REQUEST_SEND_OPTIONS Options;
    WDFMEMORY_OFFSET Offset;
    WDFMEMORY Memory;
    PUCHAR Buffer;
    PUCHAR Message;
    size_t Length;
    ULONG Total;
    NTSTATUS Status;

    Status = WdfRequestRetrieveInputMemory(Request, &Memory);
    if (!NT_SUCCESS(Status))
        return Status;

    Buffer = WdfMemoryGetBuffer(Memory, &Length);
    if (Length < DCC_MIN_SEND || Length < DCC_LINK_HEADER)
        return STATUS_BUFFER_TOO_SMALL;

    Message = Buffer + DCC_LINK_HEADER;
    Total = DccMessageLength(Message, Length - DCC_LINK_HEADER);
    if (Total == 0)
        return STATUS_INVALID_BUFFER_SIZE;

    /* No firmware updater and no isochronous audio here */
    if ((Message[0] >> 5) == DCC_LEGACY_UPDATE_CLASS || Message[0] == DCC_AUDIO_COMMAND)
        return STATUS_NOT_SUPPORTED;

    /* While powering down, remember the message that switches the device off */
    if (Context->IoState == DCC_IO_SUSPENDING &&
        Message[0] == DCC_SET_STATE_COMMAND &&
        (Message[1] & DCC_SYSTEM_FLAG) &&
        Total > 4 && Message[Total - 1] == 1)
    {
        InterlockedCompareExchangePointer((PVOID *)&Context->PowerOffSend, Request, NULL);
    }

    Offset.BufferOffset = DCC_LINK_HEADER;
    Offset.BufferLength = Length - DCC_LINK_HEADER;
    Status = WdfUsbTargetPipeFormatRequestForWrite(Context->OutPipe, Context->WriteRequest, Memory, &Offset);
    if (!NT_SUCCESS(Status))
        return Status;

    WdfRequestSetCompletionRoutine(Context->WriteRequest, DccEvtWriteComplete, Context);
    Context->CurrentSend = Request;

    WDF_REQUEST_SEND_OPTIONS_INIT(&Options, 0);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&Options, WDF_REL_TIMEOUT_IN_MS(DCC_SEND_TIMEOUT_MS));

    if (WdfRequestSend(Context->WriteRequest, WdfUsbTargetPipeGetIoTarget(Context->OutPipe), &Options))
        return STATUS_PENDING;

    Status = WdfRequestGetStatus(Context->WriteRequest);
    Context->CurrentSend = NULL;
    InterlockedCompareExchangePointer((PVOID *)&Context->PowerOffSend, NULL, Request);

    {
        WDF_REQUEST_REUSE_PARAMS Reuse;

        WDF_REQUEST_REUSE_PARAMS_INIT(&Reuse, WDF_REQUEST_REUSE_NO_FLAGS, STATUS_SUCCESS);
        WdfRequestReuse(Context->WriteRequest, &Reuse);
    }

    return Status;
}
