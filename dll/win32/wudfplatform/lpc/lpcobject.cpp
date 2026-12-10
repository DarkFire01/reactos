/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Lifetime and list handling shared by the transport objects
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "lpcp.h"

/* Objects with a parent are kept alive by it; roots get an event to wait on */
LpcObject::LpcObject(
    _In_ PCWSTR Name,
    _In_opt_ LpcObject *Parent) :
    m_Status(STATUS_SUCCESS),
    m_Lock(NULL),
    m_Parent(NULL),
    m_Next(NULL),
    m_SerialNumber(MAXULONG),
    m_WaitingForRelease(FALSE),
    m_Released(NULL),
    m_Name(NULL),
    m_Retired(FALSE),
    m_References(1)
{
    NTSTATUS Status = STATUS_SUCCESS;
    SIZE_T NameCch = 0;

    if (!g_LibraryPlatform->AllocateLock(&m_Lock) || m_Lock == NULL)
    {
        m_Lock = NULL;
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }

    if (Name == NULL || FAILED(StringCchLengthW(Name, STRSAFE_MAX_CCH, &NameCch)))
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    m_Name = new WCHAR[NameCch + 1];
    if (m_Name == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Exit;
    }

    if (Parent == NULL)
    {
        if (!g_LibraryPlatform->AllocateEvent(NotificationEvent, &m_Released) || m_Released == NULL)
        {
            m_Released = NULL;
            Status = STATUS_NO_MEMORY;
            goto Exit;
        }
    }

    if (FAILED(StringCchCopyW(m_Name, NameCch + 1, Name)))
    {
        Status = STATUS_INTERNAL_ERROR;
        goto Exit;
    }

    m_Parent = Parent;
    if (Parent != NULL)
        Parent->AddRefObject();

Exit:
    SetStatus(Status);
}

LpcObject::~LpcObject()
{
    delete[] m_Name;
    m_Name = NULL;

    if (m_Parent != NULL)
    {
        m_Parent->ReleaseObject();
        m_Parent = NULL;
    }

    if (!NT_SUCCESS(m_Status) && m_Released != NULL && !m_WaitingForRelease)
    {
        m_Released->Release();
        m_Released = NULL;
    }
    else if (NT_SUCCESS(m_Status))
    {
        VERIFY_STATIC("release wait must have a event", (m_Released != NULL) == (m_WaitingForRelease != FALSE));
    }

    /* Wakes ReleaseAndWait, which owns the event from here on */
    if (m_Released != NULL)
        m_Released->Set();

    VERIFY_STATIC("deleting object with non-zero refCount", m_References == 0);

    if (m_Lock != NULL)
    {
        m_Lock->Release();
        m_Lock = NULL;
    }
}

VOID
LpcObject::SetStatus(
    _In_ NTSTATUS Status)
{
    VERIFY_STATIC("constructor already failed\n", NT_SUCCESS(m_Status) || m_Status == Status);
    m_Status = Status;
}

ULONG
LpcObject::AddRefObject(VOID)
{
    return (ULONG)InterlockedIncrement(&m_References);
}

ULONG
LpcObject::ReleaseObject(VOID)
{
    LONG Count = InterlockedDecrement(&m_References);

    VERIFY_STATIC("double release object", Count != -1);

    if (Count == 0)
        delete this;

    return (ULONG)Count;
}

VOID
LpcObject::Retire(VOID)
{
    m_Retired = TRUE;
}

/* Drops the caller's reference and blocks until the object is really gone */
VOID
LpcObject::ReleaseAndWait(VOID)
{
    IUMDFEvent *Released = m_Released;

    if (m_Status != STATUS_NO_MEMORY && m_Status != STATUS_INSUFFICIENT_RESOURCES)
        VERIFY_STATIC("ReleaseWait() must have a event", Released != NULL);

    VERIFY_STATIC("already in release wait", !m_WaitingForRelease);

    m_WaitingForRelease = TRUE;
    ReleaseObject();

    if (Released == NULL)
        return;

    if (!Released->Wait(LPC_RELEASE_WAIT_MS))
        VERIFY_STATIC("object release wait failed", FALSE);

    Released->Release();
}

LpcList::LpcList() :
    LpcObject(L"ListObjectNoName", NULL),
    m_NextSerial(1),
    m_First(NULL)
{
}

LpcList::~LpcList()
{
    VERIFY_STATIC("list still holds objects at teardown", m_First == NULL);
}

VOID
LpcList::PushLocked(
    _In_ LpcObject *Object)
{
    Object->m_Next = m_First;
    Object->m_SerialNumber = m_NextSerial++;
    m_First = Object;
}

VOID
LpcList::Push(
    _In_ LpcObject *Object)
{
    LockObject();
    PushLocked(Object);
    UnlockObject();
}

/* Returns TRUE when the list is empty afterwards */
BOOLEAN
LpcList::Unlink(
    _In_ LpcObject *Object,
    _Out_opt_ PBOOLEAN Found)
{
    LpcObject **Link;
    BOOLEAN Removed = FALSE;
    BOOLEAN Empty;

    LockObject();

    for (Link = &m_First; *Link != NULL; Link = &(*Link)->m_Next)
    {
        if (*Link != Object)
            continue;

        *Link = Object->m_Next;
        Object->m_Next = NULL;
        Removed = TRUE;
        break;
    }

    if (Found != NULL)
        *Found = Removed;
    else
        VERIFY_STATIC("expected object not found in list", Removed);

    Empty = (m_First == NULL);
    UnlockObject();

    return Empty;
}

/* Leaves the list locked whether or not something was found */
LpcObject *
LpcList::FirstLiveLocked(VOID)
{
    LpcObject *Object;

    LockObject();

    for (Object = m_First; Object != NULL; Object = Object->m_Next)
    {
        if (!Object->m_Retired)
            break;
    }

    return Object;
}

LpcPort *
LpcFindPortByHandle(
    _In_ LpcList *List,
    _In_ HANDLE Handle)
{
    LpcObject *Object;
    LpcPort *Port = NULL;

    List->LockObject();

    for (Object = List->m_First; Object != NULL; Object = Object->m_Next)
    {
        Port = static_cast<LpcPort *>(Object);
        if (Port->m_Handle != NULL && Port->m_Handle == Handle && !Port->m_Retired)
            break;

        Port = NULL;
    }

    if (Port != NULL)
        Port->AddRefObject();

    List->UnlockObject();
    return Port;
}

LpcCommPort *
LpcCreateCommPort(
    _In_ LpcList *List,
    _In_ PLPC_PORT_SETUP Setup,
    _Out_opt_ NTSTATUS *Status)
{
    NTSTATUS Result = STATUS_INSUFFICIENT_RESOURCES;
    LpcCommPort *Port;

    Port = new LpcCommPort(Setup, List);
    if (Port != NULL)
    {
        Result = Port->m_Status;
        if (!NT_SUCCESS(Result))
        {
            Port->Retire();
            Port->ReleaseObject();
            Port = NULL;
        }
    }

    if (Status != NULL)
        *Status = Result;

    return Port;
}
