/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Stack locations, completion walk and status of host IRPs
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "hostp.h"

static LONG64 HostLastIrpId;

/**
 * @brief Turns the HRESULT an IRP carries back into the NTSTATUS the reflector sees.
 */
NTSTATUS
NTAPI
HostNtStatusFromHr(
    _In_ HRESULT Result)
{
    if (Result == S_OK)
        return STATUS_SUCCESS;

    if (Result == E_INVALIDARG)
        return STATUS_INVALID_PARAMETER;

    /* Customer codes pass as they are, NT codes lose the facility bit */
    if (Result & 0x20000000)
        return (NTSTATUS)Result;

    if (Result & FACILITY_NT_BIT)
        return (NTSTATUS)(Result & ~FACILITY_NT_BIT);

    if (HRESULT_FACILITY(Result) == FACILITY_WIN32)
    {
        if (HRESULT_CODE(Result) == ERROR_OPERATION_ABORTED)
            return STATUS_CANCELLED;

        return (NTSTATUS)(0x80070000 | HRESULT_CODE(Result));
    }

    switch (Result)
    {
        case E_NOTIMPL:
            return STATUS_NOT_IMPLEMENTED;
        case E_NOINTERFACE:
            return STATUS_NOINTERFACE;
        case E_POINTER:
            return STATUS_INVALID_PARAMETER;
        default:
            break;
    }

    return FAILED(Result) ? STATUS_UNSUCCESSFUL : STATUS_SUCCESS;
}

HostIrpCore::HostIrpCore() :
    m_References(1),
    m_InTable(FALSE),
    m_Stack(NULL),
    m_Owner(NULL),
    m_CurrentDevice(NULL),
    m_Locations(NULL),
    m_LocationCount(0),
    m_Current(0),
    m_StatusHr(S_OK),
    m_Information(0),
    m_PendingReturned(FALSE),
    m_Canceled(FALSE),
    m_CompletionPass(FALSE),
    m_CanImpersonate(FALSE),
    m_CancelRoutine(NULL),
    m_CsqContext(NULL),
    m_Id(0),
    m_RequestId(0),
    m_RequestorProcessId(0),
    m_Port(NULL),
    m_MessageId(0),
    m_CompletionPort(NULL),
    m_CompletionMessageId(0),
    m_HavePortMessage(FALSE)
{
    InitializeListHead(&m_TableLink.Entry);
    m_TableLink.Owner = this;
    InitializeListHead(&m_QueueLink.Entry);
    m_QueueLink.Owner = this;
    ZeroMemory(m_DriverContext, sizeof(m_DriverContext));
    ZeroMemory(&m_PortMessage, sizeof(m_PortMessage));
}

HostIrpCore::~HostIrpCore()
{
    HOST_VERIFY_INTERNAL("IRP freed while still in the IRP table", !m_InTable);

    delete[] m_Locations;

    if (m_CompletionPort != NULL)
        m_CompletionPort->Release();
    if (m_Port != NULL)
        m_Port->Release();
    if (m_Owner != NULL)
        m_Owner->Release();
    if (m_Stack != NULL)
        m_Stack->Release();
}

/**
 * @brief Sets up one location per host device plus the kernel location below them.
 */
HRESULT
HostIrpCore::InitializeCore(
    _In_ HostStackObject *Stack,
    _In_opt_ IWudfDevice *Owner,
    _In_ ULONG StackSize,
    _In_opt_ IUMDFLPCPortInterface *Port,
    _In_ ULONG MessageId,
    _In_opt_ PPORT_MESSAGE PortMessage)
{
    m_LocationCount = StackSize + 1;
    m_Locations = new HOST_IRP_LOCATION[m_LocationCount];
    if (m_Locations == NULL)
        return E_OUTOFMEMORY;

    ZeroMemory(m_Locations, m_LocationCount * sizeof(*m_Locations));
    m_Current = m_LocationCount;

    m_Stack = Stack;
    m_Stack->AddRef();

    m_Owner = Owner;
    if (m_Owner != NULL)
        m_Owner->AddRef();

    m_Port = Port;
    if (m_Port != NULL)
        m_Port->AddRef();
    m_MessageId = MessageId;

    if (PortMessage != NULL)
    {
        m_PortMessage = *PortMessage;
        m_HavePortMessage = TRUE;
    }

    m_Id = (ULONG64)InterlockedIncrement64(&HostLastIrpId);
    return S_OK;
}

ULONG
HostIrpCore::Reference(VOID)
{
    return (ULONG)InterlockedIncrement(&m_References);
}

ULONG
HostIrpCore::Dereference(VOID)
{
    LONG Count = InterlockedDecrement(&m_References);

    if (Count == 0)
        delete this;

    return (ULONG)Count;
}

/* The table holds a reference until the request leaves the host for good */
VOID
HostIrpCore::InsertInTable(VOID)
{
    Reference();
    g_IrpTable.Lock();
    InsertTailList(&g_IrpTable.m_Head, &m_TableLink.Entry);
    m_InTable = TRUE;
    g_IrpTable.Unlock();
}

VOID
HostIrpCore::RemoveFromTable(VOID)
{
    BOOLEAN Removed = FALSE;

    g_IrpTable.Lock();
    if (m_InTable)
    {
        RemoveEntryList(&m_TableLink.Entry);
        InitializeListHead(&m_TableLink.Entry);
        m_InTable = FALSE;
        Removed = TRUE;
    }
    g_IrpTable.Unlock();

    if (Removed)
        Dereference();
}

/* Routines still waiting at or above the current location */
BOOLEAN
HostIrpCore::HasCompletionRoutines(VOID)
{
    ULONG Index;

    for (Index = m_Current; Index < m_LocationCount; Index++)
    {
        if (m_Locations[Index].Routine != NULL)
            return TRUE;
    }

    return FALSE;
}

/* A completion message gets its own reply; the first port stays referenced until the IRP goes */
VOID
HostIrpCore::SetCompletionTarget(
    _In_ IUMDFLPCPortInterface *Port,
    _In_ ULONG MessageId)
{
    Port->AddRef();
    if (m_CompletionPort != NULL)
        m_CompletionPort->Release();

    m_CompletionPort = Port;
    m_CompletionMessageId = MessageId;
    m_CompletionPass = TRUE;
}

VOID
HostIrpCore::SendReply(
    _In_reads_bytes_(BodyCb) PVOID Body,
    _In_ ULONG BodyCb)
{
    if (m_CompletionPass)
        m_CompletionPort->FastReply(m_CompletionMessageId, Body, BodyCb);
    else if (m_Port != NULL)
        m_Port->FastReply(m_MessageId, Body, BodyCb);
}

VOID
HostIrpCore::CoreForward(VOID)
{
    IWudfDevice *Next = NULL;

    if (m_CurrentDevice != NULL)
        Next = m_CurrentDevice->GetAttachedDevice();

    CoreForwardEx(Next);
}

/**
 * @brief Moves to the next lower location; a NULL device means the request leaves the host.
 */
VOID
HostIrpCore::CoreForwardEx(
    _In_opt_ IWudfDevice *Device)
{
    HOST_VERIFY_INTERNAL("IRP forwarded past its last stack location", m_Current > 0);
    if (m_Current == 0)
        return;

    Reference();

    m_Current--;
    m_Locations[m_Current].Device = Device;
    m_CurrentDevice = Device;

    if (Device != NULL)
        DispatchToDevice(Device);
    else
        LeaveHost();

    Dereference();
}

/**
 * @brief Runs completion routines from the current location upward.
 * A routine that returns STATUS_MORE_PROCESSING_REQUIRED stops the walk until the
 * driver completes the request again.
 */
VOID
HostIrpCore::CoreComplete(VOID)
{
    PHOST_IRP_LOCATION Location;
    PFN_WUDF_COMPLETION_ROUTINE Routine;
    PVOID Context;
    IWudfDevice *Device;
    NTSTATUS Status;

    Reference();

    while (m_Current < m_LocationCount)
    {
        Location = &m_Locations[m_Current];
        Routine = Location->Routine;
        Context = Location->Context;
        m_PendingReturned = Location->Pending;

        ZeroMemory(Location, sizeof(*Location));
        ClearLocationParameters(m_Current);
        m_Current++;

        if (Routine == NULL)
        {
            if (m_PendingReturned)
                CoreMarkPending();
            continue;
        }

        Device = (m_Current < m_LocationCount) ? m_Locations[m_Current].Device : m_Owner;
        m_CurrentDevice = Device;

        Status = Routine(Device, Self(), Context);
        if (Status == STATUS_MORE_PROCESSING_REQUIRED)
        {
            Dereference();
            return;
        }
    }

    RemoveFromTable();
    ReplyCompleted();
    Dereference();
}

VOID
HostIrpCore::CoreSetCompletionRoutine(
    _In_opt_ PFN_WUDF_COMPLETION_ROUTINE Routine,
    _In_opt_ PVOID Context)
{
    HOST_VERIFY_INTERNAL("No next stack location for a completion routine", m_Current > 0);
    if (m_Current == 0)
        return;

    m_Locations[m_Current - 1].Routine = Routine;
    m_Locations[m_Current - 1].Context = Context;
}

VOID
HostIrpCore::CoreCopyToNext(VOID)
{
    PHOST_IRP_LOCATION Next;

    HOST_VERIFY_INTERNAL("No next stack location to copy to", m_Current > 0 && m_Current <= m_LocationCount);
    if (m_Current == 0 || m_Current > m_LocationCount)
        return;

    Next = &m_Locations[m_Current - 1];
    Next->Routine = NULL;
    Next->Context = NULL;
    Next->Pending = FALSE;

    if (m_Current < m_LocationCount)
        CopyLocationParameters(m_Current, m_Current - 1);
}

VOID
HostIrpCore::CoreSkip(VOID)
{
    HOST_VERIFY_INTERNAL("Skipped past the top stack location", m_Current < m_LocationCount);
    if (m_Current < m_LocationCount)
        m_Current++;
}

VOID
HostIrpCore::CoreSetNext(VOID)
{
    HOST_VERIFY_INTERNAL("No next stack location to move to", m_Current > 0);
    if (m_Current > 0)
        m_Current--;
}

VOID
HostIrpCore::CoreClearNext(VOID)
{
    if (m_Current == 0)
        return;

    ZeroMemory(&m_Locations[m_Current - 1], sizeof(m_Locations[0]));
    ClearLocationParameters(m_Current - 1);
}

VOID
HostIrpCore::CoreMarkPending(VOID)
{
    if (m_Current < m_LocationCount)
        m_Locations[m_Current].Pending = TRUE;
}

PFN_WUDF_CANCEL_ROUTINE
HostIrpCore::CoreSetCancelRoutine(
    _In_opt_ PFN_WUDF_CANCEL_ROUTINE Routine)
{
    return (PFN_WUDF_CANCEL_ROUTINE)InterlockedExchangePointer((PVOID *)&m_CancelRoutine, (PVOID)Routine);
}

/* The routine that owns the IRP at cancel time runs once */
BOOL
HostIrpCore::CoreCancel(VOID)
{
    PFN_WUDF_CANCEL_ROUTINE Routine;

    m_Canceled = TRUE;

    Routine = (PFN_WUDF_CANCEL_ROUTINE)InterlockedExchangePointer((PVOID *)&m_CancelRoutine, NULL);
    if (Routine == NULL)
        return FALSE;

    Routine(m_CurrentDevice, Self());
    return TRUE;
}

/* Impersonation needs the request message that is still waiting for its reply */
HRESULT
HostIrpCore::CoreImpersonate(
    _In_ SECURITY_IMPERSONATION_LEVEL Level)
{
    NTSTATUS Status;

    if (!m_CanImpersonate || m_Port == NULL || !m_HavePortMessage)
    {
        HOST_VERIFY_INTERNAL("Invalid operation", FALSE);
        return HRESULT_FROM_NT(STATUS_INVALID_DEVICE_REQUEST);
    }

    Status = m_Port->ImpersonateClient(Level, &m_PortMessage);
    if (!NT_SUCCESS(Status))
    {
        HOST_TRACE("WUDFHost: impersonating the requestor of IRP %I64u failed 0x%lx\n", m_Id, Status);
        return HRESULT_FROM_NT(Status);
    }

    return S_OK;
}

/**
 * @brief Finds the IRP a completion context names and references it.
 */
HostIrpCore *
NTAPI
HostReferenceIrp(
    _In_opt_ IRP_COMPLETION_CONTEXT Context)
{
    PLIST_ENTRY Entry;
    PHOST_IRP_LINK Link;
    HostIrpCore *Found = NULL;

    if (Context == NULL)
        return NULL;

    g_IrpTable.Lock();
    for (Entry = g_IrpTable.m_Head.Flink; Entry != &g_IrpTable.m_Head; Entry = Entry->Flink)
    {
        Link = CONTAINING_RECORD(Entry, HOST_IRP_LINK, Entry);
        if ((IRP_COMPLETION_CONTEXT)Link->Owner == Context)
        {
            Found = Link->Owner;
            Found->Reference();
            break;
        }
    }
    g_IrpTable.Unlock();

    return Found;
}

/**
 * @brief Finds the reflected request a cancel message names and references it.
 */
HostIrpCore *
NTAPI
HostReferenceIrpByRequest(
    _In_ ULONG64 RequestId)
{
    PLIST_ENTRY Entry;
    PHOST_IRP_LINK Link;
    HostIrpCore *Found = NULL;

    if (RequestId == 0)
        return NULL;

    g_IrpTable.Lock();
    for (Entry = g_IrpTable.m_Head.Flink; Entry != &g_IrpTable.m_Head; Entry = Entry->Flink)
    {
        Link = CONTAINING_RECORD(Entry, HOST_IRP_LINK, Entry);
        if (Link->Owner->RequestId() == RequestId)
        {
            Found = Link->Owner;
            Found->Reference();
            break;
        }
    }
    g_IrpTable.Unlock();

    return Found;
}

IWudfIrp *
NTAPI
HostIrpFromQueueEntry(
    _In_ PLIST_ENTRY Entry)
{
    return CONTAINING_RECORD(Entry, HOST_IRP_LINK, Entry)->Owner->Self();
}
