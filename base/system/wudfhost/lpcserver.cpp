/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Server ports the reflector and the driver manager connect to
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "hostp.h"

typedef struct _HOST_PORT_INFO
{
    PCSTR Label;
    ULONG WaiterThreads;
} HOST_PORT_INFO;

/* Indexed by HOST_PORT_KIND */
static const HOST_PORT_INFO HostPortInfo[HostPortCount] =
{
    { "io", 2 },
    { "io cancel", 1 },
    { "system", 1 },
    { "non state changing", 1 },
};

/* Each port has its own IUMDFLPC, so a signal only drains that port */
static
VOID
NTAPI
HostPortSignaled(
    _In_ PVOID Context,
    _In_ IUMDFLPCConnPortInterface *Listener)
{
    UNREFERENCED_PARAMETER(Listener);
    ((IUMDFLPC *)Context)->RetrieveMessage();
}

HostPortServer::HostPortServer() :
    m_ExitEvent(NULL)
{
    ZeroMemory(m_Channels, sizeof(m_Channels));
    InitializePnpTables();
}

HostPortServer::~HostPortServer()
{
    ULONG Index;

    for (Index = 0; Index < HostPortCount; Index++)
    {
        if (m_Channels[Index].Waiter == NULL)
            continue;

        m_Channels[Index].Waiter->StopWaitingOnHandle();
        delete m_Channels[Index].Waiter;
        m_Channels[Index].Waiter = NULL;
    }

    for (Index = 0; Index < HostPortCount; Index++)
    {
        if (m_Channels[Index].Listener == NULL)
            continue;

        m_Channels[Index].Listener->MarkForDelete();
        m_Channels[Index].Listener->Release();
        m_Channels[Index].Listener = NULL;
    }

    for (Index = 0; Index < HostPortCount; Index++)
    {
        if (m_Channels[Index].Lpc == NULL)
            continue;

        m_Channels[Index].Lpc->Release();
        m_Channels[Index].Lpc = NULL;
    }

    if (m_ExitEvent != NULL)
        CloseHandle(m_ExitEvent);
}

HRESULT
HostPortServer::Create(
    _Out_ HostPortServer **Server)
{
    *Server = new HostPortServer();
    if (*Server == NULL)
    {
        HOST_TRACE("WUDFHost: no memory for the port server\n");
        return E_OUTOFMEMORY;
    }

    return S_OK;
}

HRESULT
HostPortServer::CreateChannel(
    _In_ HOST_PORT_KIND Kind,
    _In_ ULONG MaximumThreads)
{
    PORT_CHANNEL *Channel = &m_Channels[Kind];
    IUMDFLPC *Lpc = NULL;
    NTSTATUS Status;
    HRESULT Result;

    Status = g_LpcFactory->WdfGetLpc(&Lpc, WdfComponentHost, NULL);
    if (!NT_SUCCESS(Status))
    {
        HOST_TRACE("WUDFHost: no LPC object for the %s port %#lx\n", HostPortInfo[Kind].Label, Status);
        HOST_VERIFY_INTERNAL("lpc should be NULL", Lpc == NULL);
        return HRESULT_FROM_NT(Status);
    }

    if (HostIsWin8OrLater())
        Result = HostCreatePoolWaiter(MaximumThreads, &Channel->Waiter);
    else
        Result = HostCreateThreadWaiter(HostPortInfo[Kind].WaiterThreads, &Channel->Waiter);

    if (FAILED(Result))
    {
        Lpc->Release();
        return Result;
    }

    Channel->Lpc = Lpc;
    return S_OK;
}

/* The transport checks peers itself, so the process id check is bypassed */
HRESULT
HostPortServer::ListenOnChannel(
    _In_ HOST_PORT_KIND Kind,
    _In_opt_ PCWSTR PortName,
    _In_opt_ PSID *Sids,
    _In_ ULONG SidCount)
{
    PORT_CHANNEL *Channel = &m_Channels[Kind];
    IUMDFLPCConnPortInterface *Listener;

    Listener = Channel->Lpc->Listen(PortName, this, Sids, SidCount, TRUE, WUDF_LPC_MAX_MESSAGE_LENGTH);
    Channel->Listener = Listener;
    if (Listener == NULL)
    {
        HOST_TRACE("WUDFHost: listening on the %s port %S failed\n", HostPortInfo[Kind].Label, PortName);
        return E_FAIL;
    }

    return Channel->Waiter->WaitOnHandle(Listener->GetPortHandle(), HostPortSignaled, Channel->Lpc, Listener);
}

HRESULT
HostPortServer::CreateExitEvent(VOID)
{
    m_ExitEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (m_ExitEvent == NULL)
        return HRESULT_FROM_WIN32(GetLastError());

    return S_OK;
}

/*
 * SystemEvent opens last and is the only port a LocalSystem user mode client
 * may use: once the driver manager connects to it, all four ports exist.
 */
HRESULT
HostPortServer::Start(
    _In_ const HOST_COMMAND_LINE *CommandLine)
{
    PSID SystemSid = NULL;
    ULONG MaximumThreads;
    ULONG Index;
    HRESULT Result;

    MaximumThreads = HostReadDwordSetting(CommandLine->HostGuid, L"MaxThreadpoolThreadCount", 0);

    for (Index = 0; Index < HostPortCount; Index++)
    {
        Result = CreateChannel((HOST_PORT_KIND)Index, MaximumThreads);
        if (FAILED(Result))
            goto Exit;
    }

    if (!ConvertStringSidToSidW(L"SY", &SystemSid))
    {
        Result = HRESULT_FROM_WIN32(GetLastError());
        HOST_TRACE("WUDFHost: no SID for SY %#lx\n", Result);
        goto Exit;
    }

    Result = ListenOnChannel(HostPortIo, CommandLine->IoEventPortName, NULL, 0);
    if (FAILED(Result))
        goto Exit;

    Result = ListenOnChannel(HostPortIoCancel, CommandLine->IoCancelEventPortName, NULL, 0);
    if (FAILED(Result))
        goto Exit;

    Result = ListenOnChannel(HostPortNonStateChanging, CommandLine->NonStateChangingEventPortName, NULL, 0);
    if (FAILED(Result))
        goto Exit;

    Result = CreateExitEvent();
    if (FAILED(Result))
        goto Exit;

    Result = ListenOnChannel(HostPortSystem, CommandLine->SystemEventPortName, &SystemSid, 1);

Exit:
    if (SystemSid != NULL)
        LocalFree(SystemSid);

    return Result;
}

HRESULT
HostPortServer::WaitForExit(VOID)
{
    if (WaitForSingleObject(m_ExitEvent, INFINITE) != WAIT_OBJECT_0)
    {
        HOST_TRACE("WUDFHost: waiting for the exit event failed %lu\n", GetLastError());
        return HRESULT_FROM_WIN32(GetLastError());
    }

    return S_OK;
}

/* Drivers older than UMDF 1.11 get a fixed number of port threads */
HRESULT
HostPortServer::UseStaticThreadCounts(VOID)
{
    HostWaiter *Waiter;
    ULONG Count;
    ULONG Index;
    HRESULT Result;

    for (Index = 0; Index < HostPortCount; Index++)
    {
        Waiter = m_Channels[Index].Waiter;
        Count = HostPortInfo[Index].WaiterThreads;

        Waiter->SetMaximumThreadCount(Count);
        Result = Waiter->SetMinimumThreadCount(Count);
        if (FAILED(Result))
            return Result;
    }

    return S_OK;
}

/* Device stacks outlive a single port; this only reports what is left */
VOID
STDMETHODCALLTYPE
HostPortServer::PortIsClosed(
    _In_ IUMDFLPCCommPortInterface *Port)
{
    PLIST_ENTRY Entry;
    ULONG Remaining = 0;

    UNREFERENCED_PARAMETER(Port);

    g_DeviceStackTable.Lock();
    for (Entry = g_DeviceStackTable.m_Head.Flink; Entry != &g_DeviceStackTable.m_Head; Entry = Entry->Flink)
        Remaining += 1;
    g_DeviceStackTable.Unlock();

    if (Remaining != 0)
        HOST_TRACE("WUDFHost: port closed with %lu device stacks left\n", Remaining);
}

/* The listener already filtered the peer, every connection is accepted */
NTSTATUS
STDMETHODCALLTYPE
HostPortServer::PortIsConnected(
    _In_ IUMDFLPCConnPortInterface *Listener,
    _In_ IUMDFLPCCommPortInterface *Port,
    _In_opt_ PVOID ConnectionData,
    _In_ MODE RequestorMode)
{
    UNREFERENCED_PARAMETER(Listener);
    UNREFERENCED_PARAMETER(Port);
    UNREFERENCED_PARAMETER(ConnectionData);
    UNREFERENCED_PARAMETER(RequestorMode);

    return STATUS_SUCCESS;
}

VOID
STDMETHODCALLTYPE
HostPortServer::Message(
    _In_ IUMDFLPCPortInterface *Port,
    _In_ PPORT_MESSAGE Message,
    _In_ MODE RequestorMode,
    _In_ ULONG MessageId,
    _In_ PVOID Body,
    _In_ USHORT BodyCb,
    _In_opt_ PVOID ViewBase,
    _In_ SIZE_T ViewSize)
{
    HOST_LPC_REQUEST Request;

    Request.Port = Port;
    Request.PortMessage = Message;
    Request.RequestorMode = RequestorMode;
    Request.MessageId = MessageId;
    Request.Body = (PWUDFMESSAGE_HEADER)Body;
    Request.BodyCb = BodyCb;
    Request.ViewBase = ViewBase;
    Request.ViewSize = ViewSize;

    switch (Request.Body->Message)
    {
        case WudfMsg_IRP:
            OnPnpPowerIrp(&Request);
            break;

        case WudfMsg_IRP_Completion:
            OnIrpCompletion(&Request);
            break;

        case WudfMsg_CREATE_DEVICE_STACK:
            OnCreateDeviceStack(&Request);
            break;

        case WudfMsg_ADD_DEVICE:
            OnAddDevice(&Request);
            break;

        case WudfMsg_CREATE:
            OnCreate(&Request);
            break;

        case WudfMsg_CLOSE:
        case WudfMsg_CLEANUP:
            OnCloseOrCleanup(&Request);
            break;

        case WudfMsg_READ:
        case WudfMsg_WRITE:
        case WudfMsg_IOCONTROL:
        case WudfMsg_FLUSH:
        case WudfMsg_QUERY_INFORMATION_FILE:
        case WudfMsg_SET_INFORMATION_FILE:
            OnIo(&Request);
            break;

        case WudfMsg_Cancel:
            OnCancel(&Request);
            break;

        case WudfMsg_POWER_IRP_COMPLETE:
            OnPowerIrpComplete(&Request);
            break;

        case WudfMsg_CLOSE_DEVICE_STACK:
            OnCloseDeviceStack(&Request);
            break;

        case WudfMsg_USB_SS_EVENT:
        case WudfMsg_REMOTE_INTERFACE_ARRIVAL:
        case WudfMsg_REMOTE_INTERFACE_REMOVAL:
        case WudfMsg_TARGET_DEVICE_NOTIFICATION:
        case WudfMsg_TRANSPORT_QUERY_ID:
        case WudfMsg_WMI_POWER_DATA:
        case WudfMsg_POFX_EVENT:
            OnDeviceNotification(&Request);
            break;

        /* Custom_Event only carries the UMDF DMA feature, which kb does not have */
        default:
            CommonMessage(&Request);
            break;
    }
}

/* ExitProcess stops the host; anything else that gets here is not supported */
VOID
HostPortServer::CommonMessage(
    _In_ PHOST_LPC_REQUEST Request)
{
    if (Request->Body->Message != WudfMsg_ExitProcess)
    {
        HOST_TRACE("WUDFHost: unsupported message %u\n", Request->Body->Message);
        HostReplyStatus(Request, STATUS_NOT_SUPPORTED);
        return;
    }

    HostReplyStatus(Request, STATUS_SUCCESS);
    SetEvent(m_ExitEvent);
}

/* Answers with a reply that holds only a status */
VOID
NTAPI
HostReplyStatus(
    _In_ PHOST_LPC_REQUEST Request,
    _In_ NTSTATUS Status)
{
    IUMDFLPCReply *Reply = NULL;
    PWUDFMESSAGE_REPLY_HEADER Body;

    if (!NT_SUCCESS(g_LpcFactory->WdfGetLpcReply(&Reply, Request->Port, sizeof(*Body), Request->MessageId, TRUE)))
        return;

    Body = (PWUDFMESSAGE_REPLY_HEADER)Reply->MessageBody(sizeof(*Body));
    Body->NtStatus = Status;
    Reply->Reply(0, NULL);
    Reply->Release();
}
