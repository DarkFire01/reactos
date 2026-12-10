/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     PnP and power requests reflected to the host
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "hostp.h"

/* Requests the framework sees; filled in with the device stack work (C6) */
static
VOID
NTAPI
HostPnpToFramework(
    _In_ PHOST_LPC_REQUEST Request)
{
    HostReplyStatus(Request, STATUS_NOT_IMPLEMENTED);
}

/* Requests the host completes on its own (C6) */
static
VOID
NTAPI
HostPnpDefault(
    _In_ PHOST_LPC_REQUEST Request)
{
    HostReplyStatus(Request, STATUS_NOT_IMPLEMENTED);
}

/*
 * Which minor codes reach the framework and which ones change the device state.
 * State changing requests are serialized on the SystemEvent port by the reflector.
 */
VOID
HostPortServer::InitializePnpTables(VOID)
{
    static const UCHAR FrameworkPnp[] =
    {
        IRP_MN_START_DEVICE,
        IRP_MN_QUERY_REMOVE_DEVICE,
        IRP_MN_REMOVE_DEVICE,
        IRP_MN_CANCEL_REMOVE_DEVICE,
        IRP_MN_STOP_DEVICE,
        IRP_MN_QUERY_STOP_DEVICE,
        IRP_MN_CANCEL_STOP_DEVICE,
        IRP_MN_QUERY_CAPABILITIES,
        IRP_MN_QUERY_PNP_DEVICE_STATE,
        IRP_MN_SURPRISE_REMOVAL,
    };
    static const UCHAR StateChangingPnp[] =
    {
        IRP_MN_START_DEVICE,
        IRP_MN_QUERY_REMOVE_DEVICE,
        IRP_MN_REMOVE_DEVICE,
        IRP_MN_CANCEL_REMOVE_DEVICE,
        IRP_MN_STOP_DEVICE,
        IRP_MN_QUERY_STOP_DEVICE,
        IRP_MN_CANCEL_STOP_DEVICE,
        IRP_MN_EJECT,
        IRP_MN_QUERY_PNP_DEVICE_STATE,
        IRP_MN_SURPRISE_REMOVAL,
    };
    static const UCHAR FrameworkPower[] =
    {
        IRP_MN_WAIT_WAKE,
        IRP_MN_SET_POWER,
        IRP_MN_QUERY_POWER,
    };
    ULONG Index;

    for (Index = 0; Index < HOST_PNP_MINOR_COUNT; Index++)
    {
        m_PnpHandlers[Index] = HostPnpDefault;
        m_PnpStateChanging[Index] = FALSE;
    }

    for (Index = 0; Index < HOST_POWER_MINOR_COUNT; Index++)
    {
        m_PowerHandlers[Index] = HostPnpDefault;
        m_PowerStateChanging[Index] = FALSE;
    }

    for (Index = 0; Index < RTL_NUMBER_OF(FrameworkPnp); Index++)
        m_PnpHandlers[FrameworkPnp[Index]] = HostPnpToFramework;

    for (Index = 0; Index < RTL_NUMBER_OF(StateChangingPnp); Index++)
        m_PnpStateChanging[StateChangingPnp[Index]] = TRUE;

    for (Index = 0; Index < RTL_NUMBER_OF(FrameworkPower); Index++)
        m_PowerHandlers[FrameworkPower[Index]] = HostPnpToFramework;

    m_PowerStateChanging[IRP_MN_SET_POWER] = TRUE;
}

/* WudfMsg_IRP: routed through the tables above once device stacks exist (C6) */
VOID
HostPortServer::OnPnpPowerIrp(
    _In_ PHOST_LPC_REQUEST Request)
{
    HostReplyStatus(Request, STATUS_NOT_IMPLEMENTED);
}

/* WudfMsg_IRP_Completion: the lower stack finished a request the host forwarded (C6) */
VOID
HostPortServer::OnIrpCompletion(
    _In_ PHOST_LPC_REQUEST Request)
{
    HostReplyStatus(Request, STATUS_NOT_IMPLEMENTED);
}

/* WudfMsg_POWER_IRP_COMPLETE: a power request the driver asked for completed (D5) */
VOID
HostPortServer::OnPowerIrpComplete(
    _In_ PHOST_LPC_REQUEST Request)
{
    HostReplyStatus(Request, STATUS_NOT_IMPLEMENTED);
}
