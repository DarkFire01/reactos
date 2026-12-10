/*
 * PROJECT:     ReactOS WDI upper edge
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WDI commands down to the miniport and indications up from it
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wdiwifi.h"

#define NDEBUG
#include <debug.h>

/* A response too big for its buffer is retried with what the miniport asked for */
#define WDI_MAX_RESIZES                     2

/* Event log code for a command or task the device never answered */
#define WDI_ERROR_CODE_COMMAND_HUNG         0xC000138A

/* First value of that entry: what stopped answering */
#define WDI_HANG_COMMAND                    1
#define WDI_HANG_TASK                       2

_Use_decl_annotations_
VOID
NTAPI
WdiInitializeCommands(
    PWDI_ADAPTER Adapter)
{
    KeInitializeEvent(&Adapter->CommandLock, SynchronizationEvent, TRUE);
    KeInitializeEvent(&Adapter->TaskLockout, SynchronizationEvent, TRUE);
    KeInitializeSpinLock(&Adapter->TaskLock);
    KeInitializeEvent(&Adapter->TaskDone, NotificationEvent, FALSE);
    Adapter->NextTransactionId = 0;
    Adapter->HungCommands = 0;
}

_Use_decl_annotations_
VOID
NTAPI
WdiFreeMessage(
    PWDI_MESSAGE Message)
{
    if (Message->Buffer != NULL)
        ExFreePoolWithTag(Message->Buffer, WDI_TAG);

    RtlZeroMemory(Message, sizeof(*Message));
}

static
UINT32
WdiNextTransactionId(
    _In_ PWDI_ADAPTER Adapter)
{
    LONG Id;

    /* Zero marks unsolicited indications */
    do
    {
        Id = InterlockedIncrement(&Adapter->NextTransactionId);
    } while (Id == 0);

    return (UINT32)Id;
}

static
PWDI_REQUEST
WdiBuildRequest(
    _In_ PWDI_ADAPTER Adapter,
    _In_ UINT16 MessageId,
    _In_ WDI_PORT_ID PortId,
    _In_ UINT32 TransactionId,
    _In_reads_bytes_(TlvLength) const UCHAR *Tlvs,
    _In_ ULONG TlvLength,
    _In_ ULONG OutputLength)
{
    PWDI_MESSAGE_HEADER Header;
    PWDI_REQUEST Request;

    Request = ExAllocatePoolWithTag(NonPagedPool, FIELD_OFFSET(WDI_REQUEST, Buffer[OutputLength]), WDI_TAG);
    if (Request == NULL)
        return NULL;

    RtlZeroMemory(Request, FIELD_OFFSET(WDI_REQUEST, Buffer[sizeof(*Header)]));
    Request->Adapter = Adapter;
    Request->State = WDI_REQUEST_PENDING;
    Request->MessageId = MessageId;
    Request->InputLength = sizeof(*Header) + TlvLength;
    Request->BufferLength = OutputLength;
    KeInitializeEvent(&Request->Done, NotificationEvent, FALSE);

    Header = (PWDI_MESSAGE_HEADER)Request->Buffer;
    Header->PortId = PortId;
    Header->TransactionId = TransactionId;
    if (TlvLength != 0)
        RtlCopyMemory(Header + 1, Tlvs, TlvLength);

    return Request;
}

/**
 * @brief
 * Finishes a request the transport sent, waking its sender.
 *
 * @param[in] Request
 * The request.
 *
 * @param[in] Status
 * How the device took it.
 *
 * @param[in] BytesWritten
 * The response length in the request buffer.
 *
 * @param[in] BytesNeeded
 * What the response needs when the buffer was short.
 */
_Use_decl_annotations_
VOID
NTAPI
WdiCompleteRequest(
    PWDI_REQUEST Request,
    NDIS_STATUS Status,
    ULONG BytesWritten,
    ULONG BytesNeeded)
{
    Request->Status = Status;
    Request->BytesWritten = BytesWritten;
    Request->BytesNeeded = BytesNeeded;
    if (InterlockedCompareExchange(&Request->State, WDI_REQUEST_COMPLETED, WDI_REQUEST_PENDING) == WDI_REQUEST_ABANDONED)
    {
        /* Whoever sent it stopped waiting, so nobody else frees it */
        ExFreePoolWithTag(Request, WDI_TAG);
        return;
    }

    KeSetEvent(&Request->Done, IO_NO_INCREMENT, FALSE);
}

/**
 * @brief
 * Gives up on a request the transport will never finish. Its sender is not
 * woken; it times the request out and frees it then.
 */
_Use_decl_annotations_
VOID
NTAPI
WdiDropRequest(
    PWDI_REQUEST Request)
{
    if (InterlockedCompareExchange(&Request->State, WDI_REQUEST_DROPPED, WDI_REQUEST_PENDING) == WDI_REQUEST_ABANDONED)
        ExFreePoolWithTag(Request, WDI_TAG);
}

/* Logs a command or task that never came back. The count stays up until the adapter goes */
static
VOID
WdiNoteHang(
    _In_ PWDI_ADAPTER Adapter,
    _In_ ULONG Kind,
    _In_ UINT16 MessageId)
{
    NdisWriteErrorLogEntry(Adapter->MiniportAdapterHandle, WDI_ERROR_CODE_COMMAND_HUNG, 2, Kind, MessageId);
    InterlockedIncrement(&Adapter->HungCommands);
}

/* What a device that hung once is no longer asked to do */
static
BOOLEAN
WdiRefusedAfterHang(
    _In_ UINT16 MessageId)
{
    switch (MessageId)
    {
        case WDI_TASK_SCAN:
        case WDI_TASK_CONNECT:
        case WDI_TASK_CREATE_PORT:
        case WDI_SET_CONNECTION_QUALITY:
        case WDI_GET_BSS_ENTRY_LIST:
            return TRUE;

        default:
            return FALSE;
    }
}

static
VOID
WdiArmTask(
    _In_ PWDI_ADAPTER Adapter,
    _In_ BOOLEAN Arm,
    _In_ UINT32 TransactionId,
    _In_ WDI_PORT_ID PortId)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&Adapter->TaskLock, &OldIrql);
    Adapter->TaskArmed = Arm;
    Adapter->TaskTransactionId = TransactionId;
    Adapter->TaskPortId = PortId;
    if (Arm)
        KeClearEvent(&Adapter->TaskDone);
    KeReleaseSpinLock(&Adapter->TaskLock, OldIrql);

    if (!Arm)
        WdiFreeMessage(&Adapter->TaskResult);
}

static
BOOLEAN
WdiWait(
    _In_ PKEVENT Event,
    _In_ ULONG Milliseconds)
{
    LARGE_INTEGER Timeout;

    Timeout.QuadPart = -10000LL * Milliseconds;
    return KeWaitForSingleObject(Event, Executive, KernelMode, FALSE, &Timeout) == STATUS_SUCCESS;
}

static
NDIS_STATUS
WdiCopyMessage(
    _Out_ PWDI_MESSAGE Message,
    _In_ UINT16 MessageId,
    _In_reads_bytes_(Length) const VOID *Buffer,
    _In_ ULONG Length)
{
    Message->Buffer = ExAllocatePoolWithTag(NonPagedPool, Length, WDI_TAG);
    if (Message->Buffer == NULL)
        return NDIS_STATUS_RESOURCES;

    RtlCopyMemory(Message->Buffer, Buffer, Length);
    Message->MessageId = MessageId;
    Message->Length = Length;
    return NDIS_STATUS_SUCCESS;
}

/**
 * @brief
 * Sends one WDI message through the adapter's transport and waits for its
 * response. A task also waits for the indication with its transaction id,
 * which ends it.
 *
 * @param[in] Adapter
 * The adapter.
 *
 * @param[in] MessageId
 * The WDI message.
 *
 * @param[in] PortId
 * The port it is for, or WDI_PORT_ID_ADAPTER.
 *
 * @param[in] Tlvs
 * The message's TLVs, following the header the channel fills in.
 *
 * @param[in] TlvLength
 * Their length.
 *
 * @param[in] Task
 * Whether the message is a task.
 *
 * @param[out] Result
 * The response, or for a task its completion indication, header first.
 * The caller frees it with WdiFreeMessage.
 *
 * @return
 * How the message went: the transport status when that failed, otherwise
 * the status in the response or completion header.
 */
_Use_decl_annotations_
NDIS_STATUS
NTAPI
WdiSendCommand(
    PWDI_ADAPTER Adapter,
    UINT16 MessageId,
    WDI_PORT_ID PortId,
    const UCHAR *Tlvs,
    ULONG TlvLength,
    BOOLEAN Task,
    PWDI_MESSAGE Result)
{
    PWDI_MESSAGE_HEADER Header;
    PWDI_REQUEST Request;
    NDIS_STATUS Status;
    UINT32 TransactionId;
    ULONG OutputLength;
    ULONG Written;
    ULONG Resizes = 0;
    BOOLEAN HoldingDevice;
    LONG Prior;

    PAGED_CODE();

    if (Result != NULL)
        RtlZeroMemory(Result, sizeof(*Result));

    if (Adapter->ShutDown != 0)
        return STATUS_UNSUCCESSFUL;

    if (Adapter->HungCommands != 0 && WdiRefusedAfterHang(MessageId))
    {
        DPRINT1("WDI message %u refused, %ld commands hung\n", MessageId, Adapter->HungCommands);
        return NDIS_STATUS_DEVICE_FAILED;
    }

    if (Task)
        KeWaitForSingleObject(&Adapter->TaskLockout, Executive, KernelMode, FALSE, NULL);

    KeWaitForSingleObject(&Adapter->CommandLock, Executive, KernelMode, FALSE, NULL);
    HoldingDevice = TRUE;

    OutputLength = max((ULONG)sizeof(WDI_MESSAGE_HEADER) + TlvLength, WDI_MIN_RESPONSE_LENGTH);

    if (TlvLength != 0)
        WdiLogTlvs(Task ? "TLVs sent with WDI task" : "TLVs sent with WDI message", MessageId, Tlvs, TlvLength);

    for (;;)
    {
        TransactionId = WdiNextTransactionId(Adapter);
        Request = WdiBuildRequest(Adapter, MessageId, PortId, TransactionId, Tlvs, TlvLength, OutputLength);
        if (Request == NULL)
        {
            Status = NDIS_STATUS_RESOURCES;
            goto Done;
        }

        /* The ending indication can come before the OID completes */
        if (Task)
            WdiArmTask(Adapter, TRUE, TransactionId, PortId);

        DPRINT1("Sending WDI %s %u, port %u, transaction %lu, %lu TLV bytes, %lu output bytes\n",
                Task ? "task" : "message", MessageId, PortId, TransactionId, TlvLength, OutputLength);

        Adapter->SendRequest(Adapter, Request);

        if (!WdiWait(&Request->Done, Adapter->CommandTimeout))
        {
            /* A dropped request is the sender's to free; an abandoned one, the transport's */
            Prior = InterlockedCompareExchange(&Request->State, WDI_REQUEST_ABANDONED, WDI_REQUEST_PENDING);
            if (Prior == WDI_REQUEST_PENDING || Prior == WDI_REQUEST_DROPPED)
            {
                DPRINT1("WDI message %u timed out after %lu ms\n", MessageId, Adapter->CommandTimeout);
                WdiNoteHang(Adapter, WDI_HANG_COMMAND, MessageId);
                if (Prior == WDI_REQUEST_DROPPED)
                    ExFreePoolWithTag(Request, WDI_TAG);
                WdiArmTask(Adapter, FALSE, 0, 0);
                Status = NDIS_STATUS_DEVICE_FAILED;
                goto Done;
            }
        }

        Status = Request->Status;
        DPRINT1("WDI message %u completed 0x%x, %lu written, %lu needed\n",
                MessageId, Status, Request->BytesWritten, Request->BytesNeeded);
        if ((Status == NDIS_STATUS_BUFFER_OVERFLOW ||
             Status == NDIS_STATUS_INVALID_LENGTH ||
             Status == NDIS_STATUS_BUFFER_TOO_SHORT) &&
            Request->BytesNeeded > OutputLength &&
            Resizes++ < WDI_MAX_RESIZES)
        {
            OutputLength = Request->BytesNeeded;
            ExFreePoolWithTag(Request, WDI_TAG);
            WdiArmTask(Adapter, FALSE, 0, 0);
            continue;
        }

        break;
    }

    /* A failed OID leaves just the header, with the OID status in it */
    Header = (PWDI_MESSAGE_HEADER)Request->Buffer;
    if (Status != NDIS_STATUS_SUCCESS)
    {
        Header->Status = Status;
        Written = sizeof(*Header);
    }
    else
    {
        Written = min(Request->BytesWritten, Request->BufferLength);
        if (Written < sizeof(*Header))
        {
            DPRINT1("WDI message %u answered with %lu bytes\n", MessageId, Written);
            Status = NDIS_STATUS_INVALID_LENGTH;
        }
        else
        {
            Status = Header->Status;
            if (Written > sizeof(*Header))
            {
                WdiLogTlvs("TLVs returned for WDI message", MessageId,
                           Request->Buffer + sizeof(*Header), Written - sizeof(*Header));
            }
        }
    }

    if (Status != NDIS_STATUS_SUCCESS || !Task)
    {
        if (Task)
            WdiArmTask(Adapter, FALSE, 0, 0);

        if (Result != NULL && Written >= sizeof(*Header))
        {
            NDIS_STATUS CopyStatus = WdiCopyMessage(Result, MessageId, Request->Buffer, Written);
            if (Status == NDIS_STATUS_SUCCESS)
                Status = CopyStatus;
        }

        ExFreePoolWithTag(Request, WDI_TAG);
        goto Done;
    }

    ExFreePoolWithTag(Request, WDI_TAG);

    /* The device took the task; other commands, a cancel among them, may go while it runs */
    KeSetEvent(&Adapter->CommandLock, IO_NO_INCREMENT, FALSE);
    HoldingDevice = FALSE;

    if (!WdiWait(&Adapter->TaskDone, Adapter->TaskTimeout))
    {
        DPRINT1("WDI task %u did not finish in %lu ms\n", MessageId, Adapter->TaskTimeout);
        WdiNoteHang(Adapter, WDI_HANG_TASK, MessageId);
        WdiArmTask(Adapter, FALSE, 0, 0);
        Status = NDIS_STATUS_DEVICE_FAILED;
        goto Done;
    }

    /* The indication handler disarmed the task and left its copy behind */
    Header = (PWDI_MESSAGE_HEADER)Adapter->TaskResult.Buffer;
    if (Header == NULL)
    {
        Status = NDIS_STATUS_RESOURCES;
        goto Done;
    }

    Status = Header->Status;
    if (Result != NULL)
        *Result = Adapter->TaskResult;
    else
        WdiFreeMessage(&Adapter->TaskResult);
    RtlZeroMemory(&Adapter->TaskResult, sizeof(Adapter->TaskResult));

Done:
    if (Status != NDIS_STATUS_SUCCESS)
        DPRINT1("WDI message %u failed (0x%x)\n", MessageId, Status);

    if (HoldingDevice)
        KeSetEvent(&Adapter->CommandLock, IO_NO_INCREMENT, FALSE);
    if (Task)
        KeSetEvent(&Adapter->TaskLockout, IO_NO_INCREMENT, FALSE);
    return Status;
}

/* Tells the protocols the 802.11 link came up or went down, the way the
   Native WiFi side turns a connection into an Ethernet-style link state */
static
VOID
NTAPI
WdiIndicateLinkState(
    _In_ PWDI_ADAPTER Adapter,
    _In_ BOOLEAN Connected)
{
    NDIS_LINK_STATE LinkState;
    NDIS_STATUS_INDICATION Indication;

    /* No adapter yet to report the link on */
    if (Adapter->MiniportAdapterHandle == NULL)
        return;

    RtlZeroMemory(&LinkState, sizeof(LinkState));
    LinkState.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    LinkState.Header.Revision = NDIS_LINK_STATE_REVISION_1;
    LinkState.Header.Size = NDIS_SIZEOF_LINK_STATE_REVISION_1;
    LinkState.MediaConnectState = Connected ? MediaConnectStateConnected : MediaConnectStateDisconnected;
    LinkState.MediaDuplexState = MediaDuplexStateFull;
    LinkState.XmitLinkSpeed = Connected ? 1000ULL * Adapter->Caps.MaxTxRate : NDIS_LINK_SPEED_UNKNOWN;
    LinkState.RcvLinkSpeed = Connected ? 1000ULL * Adapter->Caps.MaxRxRate : NDIS_LINK_SPEED_UNKNOWN;

    RtlZeroMemory(&Indication, sizeof(Indication));
    Indication.Header.Type = NDIS_OBJECT_TYPE_STATUS_INDICATION;
    Indication.Header.Revision = NDIS_STATUS_INDICATION_REVISION_1;
    Indication.Header.Size = NDIS_SIZEOF_STATUS_INDICATION_REVISION_1;
    Indication.SourceHandle = Adapter->MiniportAdapterHandle;
    Indication.StatusCode = NDIS_STATUS_LINK_STATE;
    Indication.StatusBuffer = &LinkState;
    Indication.StatusBufferSize = sizeof(LinkState);

    NdisMIndicateStatusEx(Adapter->MiniportAdapterHandle, &Indication);
}

/**
 * @brief
 * Takes a WDI indication from the device. The one ending the pending
 * task is copied for its sender; the rest are not acted on yet.
 *
 * @param[in] Adapter
 * The adapter.
 *
 * @param[in] MessageId
 * The indication.
 *
 * @param[in] Buffer
 * A WDI header and the TLVs after it.
 *
 * @param[in] Length
 * The buffer length.
 */
_Use_decl_annotations_
VOID
NTAPI
WdiReceiveIndication(
    PWDI_ADAPTER Adapter,
    UINT16 MessageId,
    PVOID Buffer,
    ULONG Length)
{
    PWDI_MESSAGE_HEADER Header = Buffer;
    BOOLEAN Ends = FALSE;
    BOOLEAN HardwareOn;
    BOOLEAN SoftwareOn;
    KIRQL OldIrql;

    if (Length < sizeof(*Header) || Header == NULL)
    {
        DPRINT1("WDI indication %u with %lu bytes dropped\n", MessageId, Length);
        return;
    }

    if (MessageId == WDI_INDICATION_BSS_ENTRY_LIST)
        WdiRecordBssList(Adapter, (const UCHAR *)(Header + 1), Length - sizeof(*Header));

    /* Scans are not asked of a radio that is off */
    if (MessageId == WDI_INDICATION_RADIO_STATUS &&
        WdiParseRadioStatus((const UCHAR *)(Header + 1), Length - sizeof(*Header), &HardwareOn, &SoftwareOn))
    {
        DPRINT1("WLAN radio hardware %s software %s\n", HardwareOn ? "on" : "off", SoftwareOn ? "on" : "off");
        Adapter->Caps.HardwareRadioOn = HardwareOn;
        Adapter->Caps.SoftwareRadioOn = SoftwareOn;
    }

    /* A finished connection or a disconnection moves the reported link state */
    if (MessageId == WDI_INDICATION_CONNECT_COMPLETE)
        WdiIndicateLinkState(Adapter, TRUE);
    else if (MessageId == WDI_INDICATION_DISASSOCIATION)
        WdiIndicateLinkState(Adapter, FALSE);

    KeAcquireSpinLock(&Adapter->TaskLock, &OldIrql);
    if (Adapter->TaskArmed &&
        Header->TransactionId == Adapter->TaskTransactionId &&
        Header->PortId == Adapter->TaskPortId)
    {
        /* Without a copy the sender still hears the task ended, and fails it */
        Adapter->TaskArmed = FALSE;
        Ends = TRUE;
        WdiCopyMessage(&Adapter->TaskResult, MessageId, Buffer, Length);
        KeSetEvent(&Adapter->TaskDone, IO_NO_INCREMENT, FALSE);
    }
    KeReleaseSpinLock(&Adapter->TaskLock, OldIrql);

    if (Ends)
    {
        DPRINT1("WDI indication %u ends the task, port %u, transaction %lu, status 0x%x, %lu bytes\n",
                MessageId, Header->PortId, Header->TransactionId, Header->Status, Length);
    }
    else if (MessageId != WDI_INDICATION_BSS_ENTRY_LIST)
    {
        DPRINT1("Unsolicited WDI indication %u, port %u, transaction %lu, status 0x%x, %lu bytes\n",
                MessageId, Header->PortId, Header->TransactionId, Header->Status, Length);
    }

    /* BSS lists are summed up by the scan instead */
    if (MessageId != WDI_INDICATION_BSS_ENTRY_LIST && Length > sizeof(*Header))
        WdiLogTlvs("TLVs of WDI indication", MessageId, (const UCHAR *)(Header + 1), Length - sizeof(*Header));
}

/* An NDIS status indication carries the message id in its code and the message in its buffer */
_Use_decl_annotations_
VOID
NTAPI
WdiIndication(
    PWDI_ADAPTER Adapter,
    PNDIS_STATUS_INDICATION StatusIndication)
{
    WdiReceiveIndication(Adapter,
                         (UINT16)StatusIndication->StatusCode,
                         StatusIndication->StatusBuffer,
                         StatusIndication->StatusBufferSize);
}
