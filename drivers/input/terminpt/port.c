/*
 * PROJECT:     ReactOS Remote Desktop Input Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Keyboard and mouse port side, as seen by kbdclass and mouclass
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "terminpt.h"

#define NDEBUG
#include <debug.h>

/* Scan codes of the lock keys and the light each one drives */
static const INDICATOR_LIST TermInptLedTranslation[TERMINPT_LED_TRANSLATIONS] =
{
    { 0x3A, KEYBOARD_CAPS_LOCK_ON },
    { 0x45, KEYBOARD_NUM_LOCK_ON },
    { 0x46, KEYBOARD_SCROLL_LOCK_ON }
};

/** @brief The keyboard a remote client is assumed to have, an enhanced 101 key one. */
static
VOID
TermInptFillKeyboardAttributes(
    _Out_ PKEYBOARD_ATTRIBUTES Attributes)
{
    RtlZeroMemory(Attributes, sizeof(*Attributes));
    Attributes->KeyboardIdentifier.Type = 0x51;
    Attributes->KeyboardIdentifier.Subtype = 0;
    Attributes->KeyboardMode = 1;
    Attributes->NumberOfFunctionKeys = 12;
    Attributes->NumberOfIndicators = 3;
    Attributes->NumberOfKeysTotal = 101;
    Attributes->InputDataQueueLength = 100;
    Attributes->KeyRepeatMinimum.Rate = 2;
    Attributes->KeyRepeatMinimum.Delay = 250;
    Attributes->KeyRepeatMaximum.Rate = 30;
    Attributes->KeyRepeatMaximum.Delay = 1000;
}

/**
 * @brief Records the lights the session asked for. When injected input changed them, the
 *        waiting indicator request gets them, or they are kept until one arrives.
 */
static
VOID
TermInptSetIndicators(
    _Inout_ PTERMINPT_PORT Port,
    _In_ PKEYBOARD_INDICATOR_PARAMETERS Parameters)
{
    PTERMINPT_INDICATORS Indicators;
    PIRP Waiter;
    KIRQL OldIrql;

    if (Port->IndicatorFlags == (Parameters->LedFlags & TERMINPT_LED_MASK))
        return;

    Port->IndicatorUnitId = Parameters->UnitId;
    Port->IndicatorFlags = Parameters->LedFlags & TERMINPT_LED_MASK;

    /* Lights the session changed on its own do not travel back to the client */
    if (!(Parameters->LedFlags & KEYBOARD_LED_INJECTED))
        return;

    KeAcquireSpinLock(&Port->IndicatorLock, &OldIrql);
    Port->IndicatorReady = TRUE;
    Waiter = Port->IndicatorWaiter;
    if (Waiter != NULL)
    {
        if (IoSetCancelRoutine(Waiter, NULL) != NULL)
        {
            Indicators = Waiter->AssociatedIrp.SystemBuffer;
            Indicators->UnitId = Port->IndicatorUnitId;
            Indicators->LedFlags = Port->IndicatorFlags;
            Waiter->IoStatus.Status = STATUS_SUCCESS;
            Port->IndicatorWaiter = NULL;
            Port->IndicatorReady = FALSE;
        }
        else
        {
            /* Being canceled, the cancel routine completes it */
            Waiter = NULL;
        }
    }
    KeReleaseSpinLock(&Port->IndicatorLock, OldIrql);

    if (Waiter != NULL)
    {
        Waiter->IoStatus.Information = sizeof(TERMINPT_INDICATORS);
        IoCompleteRequest(Waiter, IO_NO_INCREMENT);
    }
}

/** @brief Takes the class driver callback. A port serves one class device only. */
static
NTSTATUS
TermInptConnectClass(
    _Inout_ PTERMINPT_PORT Port,
    _In_ PIO_STACK_LOCATION Stack,
    _In_ BOOLEAN Keyboard)
{
    if (Port->Connect.ClassService != NULL)
        return STATUS_SHARING_VIOLATION;

    if (Stack->Parameters.DeviceIoControl.InputBufferLength < sizeof(CONNECT_DATA))
        return STATUS_INVALID_PARAMETER;

    if (Keyboard)
        InterlockedIncrement(&TermInptGlobals.Keyboards);
    else
        InterlockedIncrement(&TermInptGlobals.Mice);

    Port->IsKeyboard = Keyboard;
    Port->Connect = *(PCONNECT_DATA)Stack->Parameters.DeviceIoControl.Type3InputBuffer;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
TermInptInternalDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PVOID Buffer = Irp->AssociatedIrp.SystemBuffer;
    ULONG OutputLength = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    PKEYBOARD_INDICATOR_TRANSLATION Translation;
    PKEYBOARD_TYPEMATIC_PARAMETERS Typematic;
    PKEYBOARD_INDICATOR_PARAMETERS Indicators;
    PMOUSE_ATTRIBUTES MouseAttributes;
    PTERMINPT_PORT Port;
    NTSTATUS Status = STATUS_SUCCESS;

    if (DeviceObject == TermInptGlobals.ControlDevice)
    {
        Irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    Port = DeviceObject->DeviceExtension;
    Irp->IoStatus.Information = 0;

    Status = IoAcquireRemoveLock(&Port->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
    {
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    switch (Stack->Parameters.DeviceIoControl.IoControlCode)
    {
        case IOCTL_INTERNAL_KEYBOARD_CONNECT:
            Status = TermInptConnectClass(Port, Stack, TRUE);
            break;

        case IOCTL_INTERNAL_MOUSE_CONNECT:
            Status = TermInptConnectClass(Port, Stack, FALSE);
            break;

        case IOCTL_INTERNAL_KEYBOARD_DISCONNECT:
        case IOCTL_INTERNAL_MOUSE_DISCONNECT:
            Status = STATUS_NOT_IMPLEMENTED;
            break;

        case IOCTL_KEYBOARD_QUERY_ATTRIBUTES:
            if (OutputLength < sizeof(KEYBOARD_ATTRIBUTES))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            TermInptFillKeyboardAttributes(Buffer);
            Irp->IoStatus.Information = sizeof(KEYBOARD_ATTRIBUTES);
            break;

        case IOCTL_KEYBOARD_SET_TYPEMATIC:
            /* Repeat is generated by the client */
            break;

        case IOCTL_KEYBOARD_SET_INDICATORS:
            if (Stack->Parameters.DeviceIoControl.InputBufferLength <
                sizeof(KEYBOARD_INDICATOR_PARAMETERS))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            TermInptSetIndicators(Port, Buffer);
            break;

        case IOCTL_KEYBOARD_QUERY_TYPEMATIC:
            if (OutputLength < sizeof(KEYBOARD_TYPEMATIC_PARAMETERS))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            Typematic = Buffer;
            Typematic->Rate = 30;
            Typematic->Delay = 250;
            Irp->IoStatus.Information = sizeof(KEYBOARD_TYPEMATIC_PARAMETERS);
            break;

        case IOCTL_KEYBOARD_QUERY_INDICATORS:
            if (OutputLength < sizeof(KEYBOARD_INDICATOR_PARAMETERS))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            Indicators = Buffer;
            Indicators->UnitId = 0;
            Indicators->LedFlags = 0;
            Irp->IoStatus.Information = sizeof(KEYBOARD_INDICATOR_PARAMETERS);
            break;

        case IOCTL_KEYBOARD_QUERY_INDICATOR_TRANSLATION:
            if (OutputLength < FIELD_OFFSET(KEYBOARD_INDICATOR_TRANSLATION, IndicatorList) +
                               sizeof(TermInptLedTranslation))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            Translation = Buffer;
            Translation->NumberOfIndicatorKeys = TERMINPT_LED_TRANSLATIONS;
            RtlCopyMemory(Translation->IndicatorList,
                          TermInptLedTranslation,
                          sizeof(TermInptLedTranslation));
            Irp->IoStatus.Information = FIELD_OFFSET(KEYBOARD_INDICATOR_TRANSLATION, IndicatorList) +
                                        sizeof(TermInptLedTranslation);
            break;

        case IOCTL_MOUSE_QUERY_ATTRIBUTES:
            if (OutputLength < sizeof(MOUSE_ATTRIBUTES))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            MouseAttributes = Buffer;
            MouseAttributes->MouseIdentifier = MOUSE_I8042_HARDWARE;
            MouseAttributes->NumberOfButtons = 2;
            MouseAttributes->SampleRate = 60;
            MouseAttributes->InputDataQueueLength = 0;
            Irp->IoStatus.Information = sizeof(MOUSE_ATTRIBUTES);
            break;

        case TERMINPT_I8042_CONTROLLER_WRITE:
            /* There is no 8042 controller behind this port */
            Status = STATUS_NOT_SUPPORTED;
            break;

        default:
            Status = STATUS_INVALID_DEVICE_REQUEST;
            break;
    }

    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    IoReleaseRemoveLock(&Port->RemoveLock, Irp);
    return Status;
}

/** @brief kbdclass and mouclass open the port when someone opens the class device. */
NTSTATUS
NTAPI
TermInptPortCreate(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PTERMINPT_PORT Port = DeviceObject->DeviceExtension;
    NTSTATUS Status;

    PAGED_CODE();

    Status = IoAcquireRemoveLock(&Port->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
    {
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    if (Port->Connect.ClassService != NULL)
        InterlockedIncrement(&Port->Opens);
    else
        Status = STATUS_INVALID_DEVICE_STATE;

    Irp->IoStatus.Information = 0;
    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    IoReleaseRemoveLock(&Port->RemoveLock, Irp);
    return Status;
}

NTSTATUS
NTAPI
TermInptPortClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PTERMINPT_PORT Port = DeviceObject->DeviceExtension;

    InterlockedDecrement(&Port->Opens);

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/** @brief The one device request a port answers, a power class query the keyboard reports 0 to. */
NTSTATUS
NTAPI
TermInptPortDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PTERMINPT_PORT Port = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status;

    PAGED_CODE();

    Irp->IoStatus.Information = 0;
    Status = IoAcquireRemoveLock(&Port->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
    {
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    Status = STATUS_INVALID_DEVICE_REQUEST;
    if (Port->Started && Port->IsKeyboard &&
        Stack->Parameters.DeviceIoControl.IoControlCode == TERMINPT_KEYBOARD_POWER_QUERY)
    {
        if (Stack->Parameters.DeviceIoControl.OutputBufferLength >= sizeof(ULONG))
        {
            *(PULONG)Irp->AssociatedIrp.SystemBuffer = 0;
            Status = STATUS_SUCCESS;
        }
        else
        {
            Status = STATUS_INVALID_BUFFER_SIZE;
        }
        Irp->IoStatus.Information = sizeof(ULONG);
    }

    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    IoReleaseRemoveLock(&Port->RemoveLock, Irp);
    return Status;
}

/**
 * @brief Feeds packets to the class driver. Nothing goes up while no class device is open,
 *        a full class queue is retried every millisecond until it took everything.
 */
static
VOID
TermInptFeedClass(
    _In_ PTERMINPT_PORT Port,
    _In_ PUCHAR Data,
    _In_ ULONG Count,
    _In_ ULONG PacketSize)
{
    PSERVICE_CALLBACK_ROUTINE Service;
    LARGE_INTEGER Pause;
    PUCHAR End = Data + (SIZE_T)Count * PacketSize;
    ULONG Taken;
    KIRQL OldIrql;

    if (Port->Opens == 0)
        return;

    Service = (PSERVICE_CALLBACK_ROUTINE)Port->Connect.ClassService;
    Pause.QuadPart = -10 * 1000;

    while (Data < End)
    {
        Taken = 0;
        KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);
        Service(Port->Connect.ClassDeviceObject, Data, End, &Taken);
        KeLowerIrql(OldIrql);

        if (Taken >= (ULONG)((End - Data) / PacketSize))
            break;

        Data += (SIZE_T)Taken * PacketSize;
        KeDelayExecutionThread(KernelMode, FALSE, &Pause);
    }
}

VOID
NTAPI
TermInptInjectKeyboard(
    _In_ PTERMINPT_PORT Port,
    _In_reads_(Count) PKEYBOARD_INPUT_DATA Data,
    _In_ ULONG Count)
{
    TermInptFeedClass(Port, (PUCHAR)Data, Count, sizeof(*Data));
}

VOID
NTAPI
TermInptInjectMouse(
    _In_ PTERMINPT_PORT Port,
    _In_reads_(Count) PMOUSE_INPUT_DATA Data,
    _In_ ULONG Count)
{
    TermInptFeedClass(Port, (PUCHAR)Data, Count, sizeof(*Data));
}

static
VOID
NTAPI
TermInptCancelIndicatorWait(
    _Inout_ PDEVICE_OBJECT DeviceObject,
    _Inout_ _IRQL_uses_cancel_ PIRP Irp)
{
    PFILE_OBJECT FileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;
    PTERMINPT_PORT Port;
    KIRQL OldIrql;

    UNREFERENCED_PARAMETER(DeviceObject);

    IoReleaseCancelSpinLock(Irp->CancelIrql);

    if (FileObject != NULL && FileObject->FsContext2 != NULL)
    {
        Port = FileObject->FsContext2;
        KeAcquireSpinLock(&Port->IndicatorLock, &OldIrql);
        if (Port->IndicatorWaiter == Irp)
            Port->IndicatorWaiter = NULL;
        KeReleaseSpinLock(&Port->IndicatorLock, OldIrql);
    }

    Irp->IoStatus.Information = 0;
    Irp->IoStatus.Status = STATUS_CANCELLED;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

/**
 * @brief Returns lights changed by injected input. Without a change, the request waits for
 *        one; only one request may wait.
 *
 * @return STATUS_PENDING when the request was queued or already completed as canceled.
 */
NTSTATUS
NTAPI
TermInptWaitIndicators(
    _In_ PTERMINPT_PORT Port,
    _Out_ PTERMINPT_INDICATORS Indicators,
    _Inout_ PIRP Irp)
{
    NTSTATUS Status = STATUS_SUCCESS;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Port->IndicatorLock, &OldIrql);

    if (Port->IndicatorReady)
    {
        Indicators->UnitId = Port->IndicatorUnitId;
        Indicators->LedFlags = Port->IndicatorFlags;
        Port->IndicatorReady = FALSE;
        Irp->IoStatus.Information = sizeof(*Indicators);
    }
    else if (Port->IndicatorWaiter != NULL)
    {
        Status = STATUS_ALREADY_COMMITTED;
    }
    else
    {
        Port->IndicatorWaiter = Irp;
        IoMarkIrpPending(Irp);
        IoSetCancelRoutine(Irp, TermInptCancelIndicatorWait);
        if (Irp->Cancel && IoSetCancelRoutine(Irp, NULL) != NULL)
        {
            Port->IndicatorWaiter = NULL;
            KeReleaseSpinLock(&Port->IndicatorLock, OldIrql);
            Irp->IoStatus.Information = 0;
            Irp->IoStatus.Status = STATUS_CANCELLED;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return STATUS_PENDING;
        }
        Status = STATUS_PENDING;
    }

    KeReleaseSpinLock(&Port->IndicatorLock, OldIrql);
    return Status;
}
