/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     File and I/O requests reflected to the host
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "hostp.h"

/* Pending requests live in g_IrpTable; the I/O round trip comes with D3 */

VOID
HostPortServer::OnCreate(
    _In_ PHOST_LPC_REQUEST Request)
{
    HostReplyStatus(Request, STATUS_NOT_IMPLEMENTED);
}

VOID
HostPortServer::OnCloseOrCleanup(
    _In_ PHOST_LPC_REQUEST Request)
{
    HostReplyStatus(Request, STATUS_NOT_IMPLEMENTED);
}

/* READ, WRITE, IOCONTROL, FLUSH and the file information requests */
VOID
HostPortServer::OnIo(
    _In_ PHOST_LPC_REQUEST Request)
{
    HostReplyStatus(Request, STATUS_NOT_IMPLEMENTED);
}

/* An unknown request tells the reflector to retry the cancel later */
VOID
HostPortServer::OnCancel(
    _In_ PHOST_LPC_REQUEST Request)
{
    WUDFMESSAGE_REPLY_HEADER Reply;

    /* Requests join g_IrpTable with D3; until then no lookup can match */
    Reply.NtStatus = STATUS_RETRY;
    Request->Port->FastReply(Request->MessageId, &Reply, sizeof(Reply));
}
