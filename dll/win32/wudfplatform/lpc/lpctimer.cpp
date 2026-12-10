/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     One second tick that drives request timeouts
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "lpcp.h"

LpcTimerPacket::LpcTimerPacket(
    _In_ PFN_WUDF_PERIODIC_CALLBACK Callback,
    _In_opt_ PVOID Context) :
    m_Generation(0),
    m_Next(NULL),
    m_Callback(Callback),
    m_Context(Context),
    m_References(1)
{
}

ULONG
STDMETHODCALLTYPE
LpcTimerPacket::AddRef(VOID)
{
    return (ULONG)InterlockedIncrement(&m_References);
}

ULONG
STDMETHODCALLTYPE
LpcTimerPacket::Release(VOID)
{
    LONG Count = InterlockedDecrement(&m_References);

    VERIFY_STATIC("double release object", Count != -1);

    if (Count == 0)
        delete this;

    return (ULONG)Count;
}

NTSTATUS
STDMETHODCALLTYPE
LpcTimerPacket::QueryInterface(
    _In_ REFIID Iid,
    _Out_ PVOID *Object)
{
    if (IsEqualIID(Iid, IID_IUMDFUnknown))
    {
        *Object = this;
        return STATUS_SUCCESS;
    }

    *Object = NULL;
    return STATUS_NOINTERFACE;
}

/* The platform timer fires once after the period and then every second */
LpcPeriodicTimer::LpcPeriodicTimer(
    _In_ ULONG PeriodSeconds) :
    m_Status(STATUS_SUCCESS),
    m_Lock(NULL),
    m_References(1),
    m_Generation(0),
    m_Packets(NULL),
    m_Timer(NULL),
    m_Idle(NULL),
    m_PeriodMs(0)
{
    m_FirstDue.QuadPart = 0;

    if (!g_LibraryPlatform->AllocateLock(&m_Lock) || m_Lock == NULL)
    {
        m_Lock = NULL;
        m_Status = STATUS_INSUFFICIENT_RESOURCES;
        return;
    }

    if (!g_LibraryPlatform->CreateTimer(&m_Timer) || m_Timer == NULL)
    {
        m_Timer = NULL;
        m_Status = STATUS_UNSUCCESSFUL;
        return;
    }

    if (!g_LibraryPlatform->AllocateEvent(NotificationEvent, &m_Idle) || m_Idle == NULL)
    {
        m_Idle = NULL;
        m_Status = STATUS_NO_MEMORY;
        return;
    }

    m_Idle->Set();
    m_FirstDue = g_LibraryPlatform->ConvertSecondsToTimerUnit(PeriodSeconds);
    m_PeriodMs = g_LibraryPlatform->ConvertSecondsToTimerPeriodUnit(1);
}

LpcPeriodicTimer::~LpcPeriodicTimer()
{
    if (m_Idle != NULL)
        m_Idle->Release();

    if (m_Timer != NULL)
        m_Timer->Release();

    if (m_Lock != NULL)
        m_Lock->Release();
}

ULONG
STDMETHODCALLTYPE
LpcPeriodicTimer::AddRef(VOID)
{
    return (ULONG)InterlockedIncrement(&m_References);
}

ULONG
STDMETHODCALLTYPE
LpcPeriodicTimer::Release(VOID)
{
    LONG Count = InterlockedDecrement(&m_References);

    VERIFY_STATIC("double release object", Count != -1);

    if (Count == 0)
        delete this;

    return (ULONG)Count;
}

NTSTATUS
STDMETHODCALLTYPE
LpcPeriodicTimer::QueryInterface(
    _In_ REFIID Iid,
    _Out_ PVOID *Object)
{
    if (IsEqualIID(Iid, IID_IUMDFUnknown))
    {
        *Object = this;
        return STATUS_SUCCESS;
    }

    *Object = NULL;
    return STATUS_NOINTERFACE;
}

VOID
STDMETHODCALLTYPE
LpcPeriodicTimer::MarkForDelete(VOID)
{
}

/* Arms the platform timer when the first packet goes in */
VOID
STDMETHODCALLTYPE
LpcPeriodicTimer::InstallCallbackPacket(
    _In_ IUMDFPeriodicTimerCallbackPacket *Packet)
{
    LpcTimerPacket *Entry = static_cast<LpcTimerPacket *>(Packet);

    m_Lock->Lock();

    if (m_Packets == NULL)
        m_Timer->Set(m_FirstDue, m_PeriodMs, LpcPeriodicTimer::Expired, this);

    /* A packet installed mid tick waits for the next one */
    Entry->m_Generation = m_Generation;
    Entry->m_Next = m_Packets;
    m_Packets = Entry;

    m_Lock->Unlock();
}

VOID
STDMETHODCALLTYPE
LpcPeriodicTimer::UninstallCallbackPacket(
    _In_ IUMDFPeriodicTimerCallbackPacket *Packet)
{
    LpcTimerPacket *Entry = static_cast<LpcTimerPacket *>(Packet);
    LpcTimerPacket **Link;

    m_Lock->Lock();

    for (Link = &m_Packets; *Link != NULL; Link = &(*Link)->m_Next)
    {
        if (*Link == Entry)
        {
            *Link = Entry->m_Next;
            break;
        }
    }

    Entry->m_Next = NULL;

    if (m_Packets == NULL)
        m_Timer->Cancel();

    m_Lock->Unlock();
}

VOID
STDMETHODCALLTYPE
LpcPeriodicTimer::FlushQueuedCallbackPacket(VOID)
{
    m_Idle->Wait(INFINITE);
}

VOID
NTAPI
LpcPeriodicTimer::Expired(
    _In_opt_ PVOID Context)
{
    static_cast<LpcPeriodicTimer *>(Context)->RunPackets();
}

/* Calls each packet once per tick, dropping the lock around every callback */
VOID
LpcPeriodicTimer::RunPackets(VOID)
{
    PFN_WUDF_PERIODIC_CALLBACK Callback;
    LpcTimerPacket *Entry;
    PVOID Context;

    m_Generation++;

    for (;;)
    {
        Callback = NULL;
        Context = NULL;

        m_Lock->Lock();

        for (Entry = m_Packets; Entry != NULL; Entry = Entry->m_Next)
        {
            if (Entry->m_Generation >= m_Generation)
                continue;

            Callback = Entry->m_Callback;
            Context = Entry->m_Context;
            Entry->m_Generation = m_Generation;
            break;
        }

        m_Lock->Unlock();

        if (Callback == NULL)
            break;

        Callback(Context);
    }

    m_Idle->Set();
}
