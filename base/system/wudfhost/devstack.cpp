/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Device stack messages from the reflector
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "hostp.h"

/*
 * Device stacks live in g_DeviceStackTable. CREATE_DEVICE_STACK and ADD_DEVICE
 * come with the first round trip (C5), the IWudfDeviceStack2 object with D2.
 */

VOID
HostPortServer::OnCreateDeviceStack(
    _In_ PHOST_LPC_REQUEST Request)
{
    HostReplyStatus(Request, STATUS_NOT_IMPLEMENTED);
}

VOID
HostPortServer::OnAddDevice(
    _In_ PHOST_LPC_REQUEST Request)
{
    HostReplyStatus(Request, STATUS_NOT_IMPLEMENTED);
}

VOID
HostPortServer::OnCloseDeviceStack(
    _In_ PHOST_LPC_REQUEST Request)
{
    HostReplyStatus(Request, STATUS_NOT_IMPLEMENTED);
}

/* USB idle, remote interfaces, target notifications, QUERY_ID, WMI power data and PoFx (D5) */
VOID
HostPortServer::OnDeviceNotification(
    _In_ PHOST_LPC_REQUEST Request)
{
    HostReplyStatus(Request, STATUS_NOT_IMPLEMENTED);
}
