/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     PnP and power requests reflected to the host
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "hostp.h"

/**
 * @brief Answers a request with no driver behind it: owned requests succeed, the rest keep their status.
 * Everything goes on down the kernel stack.
 */
static
VOID
NTAPI
HostPnpDefault(
    _In_ PHOST_LPC_REQUEST Request)
{
    PWUDFMESSAGE_IRP Irp = (PWUDFMESSAGE_IRP)Request->Body;
    WUDFMESSAGE_IRP_REPLY Reply;
    BOOLEAN ForceSuccess;
    BOOLEAN WantCompletion;

    WantCompletion = WudfHostDefaultHandling(Irp->MajorCode, Irp->MinorCode, &ForceSuccess);

    ZeroMemory(&Reply, sizeof(Reply));
    Reply.Header.NtStatus = ForceSuccess ? STATUS_SUCCESS : Irp->IoStatus.Status;
    Reply.Information = (ULONG64)Irp->IoStatus.Information;
    Reply.Parameters = Irp->Parameters;
    Reply.IrpHandling = IRP_HANDLING__FORWARD;
    if (WantCompletion)
        Reply.CompletionContext = (IRP_COMPLETION_CONTEXT)Irp->DevnodeContext;

    HOST_TRACE("WUDFHost: IRP 0x%x/0x%x for %p: 0x%lx, forward%s\n",
               Irp->MajorCode,
               Irp->MinorCode,
               Irp->DevnodeContext,
               Reply.Header.NtStatus,
               WantCompletion ? " and call back" : "");

    Request->Port->FastReply(Request->MessageId, &Reply, sizeof(Reply));
}

/* Requests the framework sees; until D2 brings the framework they get the default answer */
static
VOID
NTAPI
HostPnpToFramework(
    _In_ PHOST_LPC_REQUEST Request)
{
    HostPnpDefault(Request);
}

/* A stack that is not ready, or not known at all, lets the request pass untouched */
static
VOID
NTAPI
HostPnpPassThrough(
    _In_ PHOST_LPC_REQUEST Request)
{
    WUDFMESSAGE_IRP_REPLY Reply;

    ZeroMemory(&Reply, sizeof(Reply));
    Reply.Header.NtStatus = STATUS_SUCCESS;
    Reply.IrpHandling = IRP_HANDLING__FORWARD;
    Request->Port->FastReply(Request->MessageId, &Reply, sizeof(Reply));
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

/* WudfMsg_IRP: one PnP or power request of a device stack */
VOID
HostPortServer::OnPnpPowerIrp(
    _In_ PHOST_LPC_REQUEST Request)
{
    PWUDFMESSAGE_IRP Irp = (PWUDFMESSAGE_IRP)Request->Body;
    PFN_HOST_PNP_HANDLER Handler = HostPnpDefault;

    if (!HostIsDeviceStackAdded(Irp->DevnodeContext))
    {
        HOST_TRACE("WUDFHost: IRP 0x%x/0x%x for stack %p passes through\n", Irp->MajorCode, Irp->MinorCode, Irp->DevnodeContext);
        HostPnpPassThrough(Request);
        return;
    }

    if (Irp->MajorCode == IRP_MJ_PNP && Irp->MinorCode < HOST_PNP_MINOR_COUNT)
        Handler = m_PnpHandlers[Irp->MinorCode];
    else if (Irp->MajorCode == IRP_MJ_POWER && Irp->MinorCode < HOST_POWER_MINOR_COUNT)
        Handler = m_PowerHandlers[Irp->MinorCode];

    Handler(Request);
}

/* WudfMsg_IRP_Completion: the lower stack finished a request the host asked to see again */
VOID
HostPortServer::OnIrpCompletion(
    _In_ PHOST_LPC_REQUEST Request)
{
    PWUDFMESSAGE_IRP_COMPLETION Done = (PWUDFMESSAGE_IRP_COMPLETION)Request->Body;
    WUDFMESSAGE_IRP_COMPLETION_REPLY Reply;

    /* Without a driver the lower stack has the last word */
    ZeroMemory(&Reply, sizeof(Reply));
    Reply.Header.NtStatus = Done->IoStatus.Status;
    Reply.Information = (ULONG64)Done->IoStatus.Information;
    Reply.Parameters = Done->Parameters;

    HOST_TRACE("WUDFHost: IRP completion for %p: 0x%lx\n", Done->CompletionContext, Reply.Header.NtStatus);

    Request->Port->FastReply(Request->MessageId, &Reply, sizeof(Reply));
}

/* WudfMsg_POWER_IRP_COMPLETE: a power request the driver asked for completed (D5) */
VOID
HostPortServer::OnPowerIrpComplete(
    _In_ PHOST_LPC_REQUEST Request)
{
    HostReplyStatus(Request, STATUS_NOT_IMPLEMENTED);
}
