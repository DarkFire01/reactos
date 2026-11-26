/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     IO work item bound to a member function
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <wil/resource.h>

/**
 * @brief
 * Work item that calls TObject::Method. Queueing while one is pending does
 * nothing, the pending run covers the request.
 */
template<typename TObject, VOID (TObject::*Method)(VOID), typename TIoObject>
class IoWorkItem
{
public:
    explicit
    IoWorkItem(
        _In_ TObject *Context) : m_context(Context)
    {
    }

    NTSTATUS
    Initialize(
        _In_ TIoObject *IoObject)
    {
        /* IoAllocateWorkItem takes driver objects as well as device objects */
        m_workitem.reset(IoAllocateWorkItem(reinterpret_cast<PDEVICE_OBJECT>(IoObject)));
        return m_workitem ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
    }

    VOID
    Queue(VOID)
    {
        if (InterlockedCompareExchange(&m_queued, 1, 0) == 0)
            IoQueueWorkItem(m_workitem.get(), CallbackThunk, NormalWorkQueue, this);
    }

private:
    static
    VOID
    NTAPI
    CallbackThunk(
        _In_ PDEVICE_OBJECT DeviceObject,
        _In_opt_ PVOID Context)
    {
        IoWorkItem *workItem = static_cast<IoWorkItem *>(Context);

        UNREFERENCED_PARAMETER(DeviceObject);

        InterlockedExchange(&workItem->m_queued, 0);
        (workItem->m_context->*Method)();
    }

    wil::unique_any<PIO_WORKITEM, decltype(&::IoFreeWorkItem), &::IoFreeWorkItem> m_workitem;
    TObject *m_context;
    LONG volatile m_queued = 0;
};
