/*
 * PROJECT:     ReactOS WiFiCx
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WDI messages to the client as WIFIREQUESTs, and its indications back
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wificxp.h"

#define NDEBUG
#include <debug.h>

/**
 * @brief
 * The upper edge transport: wraps a WDI request in a WIFIREQUEST and gives
 * it to the client's EvtWifiDeviceSendCommand.
 */
_Use_decl_annotations_
VOID
NTAPI
WxSendRequest(
    PWDI_ADAPTER Ue,
    PWDI_REQUEST Request)
{
    PWX_DEVICE WxDevice = CONTAINING_RECORD(Ue, WX_DEVICE, Ue);
    WDF_OBJECT_ATTRIBUTES Attributes;
    PWX_REQUEST Context;
    WDFOBJECT Handle;
    NTSTATUS Status;

    if (!WxDevice->Config.SendCommand)
    {
        WdiCompleteRequest(Request, NDIS_STATUS_NOT_SUPPORTED, 0, 0);
        return;
    }

    /* No parent: deleting the device must not pull a request out from under the client */
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, WX_REQUEST);

    Status = WdfObjectCreate(&Attributes, &Handle);
    if (!NT_SUCCESS(Status))
    {
        WdiCompleteRequest(Request, NDIS_STATUS_RESOURCES, 0, 0);
        return;
    }

    Context = WxGetRequest(Handle);
    Context->Device = WxDevice;
    Context->Request = Request;
    Context->MessageId = Request->MessageId;
    Context->Buffer = Request->Buffer;
    Context->InputLength = Request->InputLength;
    Context->OutputLength = Request->BufferLength;

    DPRINT1("WDI message %u to the client, %lu in, %lu out\n",
            Context->MessageId, Context->InputLength, Context->OutputLength);

    WxDevice->Config.SendCommand(WxDevice->Device, (WIFIREQUEST)Handle);
}

/**
 * @brief
 * Ends a WIFIREQUEST the client finished, handing its result to the
 * waiting upper edge.
 */
_Use_decl_annotations_
VOID
NTAPI
WxCompleteRequest(
    WIFIREQUEST Request,
    NTSTATUS Status,
    ULONG BytesWritten)
{
    PWX_REQUEST Context = WxGetRequest(Request);
    NDIS_STATUS NdisStatus = NdisConvertNtStatusToNdisStatus(Status);
    ULONG BytesNeeded = 0;

    DPRINT1("WDI message %u completed by the client 0x%lx, %lu written, %lu needed\n",
            Context->MessageId, Status, BytesWritten, Context->BytesNeeded);

    /* A success without even a WDI header is never handed on; the sender times it out */
    if (NT_SUCCESS(Status) && BytesWritten < sizeof(WDI_MESSAGE_HEADER))
    {
        DPRINT1("WDI message %u answered with %lu bytes, dropped\n", Context->MessageId, BytesWritten);
        WdiDropRequest(Context->Request);
        WdfObjectDelete(Request);
        return;
    }

    /* Only a short buffer says how much it needed, and both kinds read as an overflow */
    if (NdisStatus == NDIS_STATUS_BUFFER_OVERFLOW || NdisStatus == NDIS_STATUS_BUFFER_TOO_SHORT)
    {
        NdisStatus = NDIS_STATUS_BUFFER_OVERFLOW;
        BytesNeeded = Context->BytesNeeded;
    }

    WdiCompleteRequest(Context->Request,
                       NdisStatus,
                       min(BytesWritten, Context->OutputLength),
                       BytesNeeded);
    WdfObjectDelete(Request);
}

_Use_decl_annotations_
VOID
NTAPI
WxReceiveIndication(
    PWX_DEVICE WxDevice,
    UINT16 MessageId,
    WDFMEMORY Data)
{
    size_t Length = 0;
    PVOID Buffer;

    Buffer = WdfMemoryGetBuffer(Data, &Length);
    WdiReceiveIndication(&WxDevice->Ue, MessageId, Buffer, (ULONG)min(Length, (size_t)MAXULONG));
}
