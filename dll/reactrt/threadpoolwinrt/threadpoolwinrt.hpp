/*
 * PROJECT:     ReactOS Thread Pool Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of threadpoolwinrt.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <objbase.h>
#include <roapi.h>
#include <roerrorapi.h>
#include <winstring.h>

#include <windows.foundation.h>

#include <atomic>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>

namespace wf = ABI::Windows::Foundation;

/* Windows.System.Threading as the ABI lays it out */
namespace ABI::Windows::System::Threading
{
    enum WorkItemPriority : int
    {
        WorkItemPriority_Low = -1,
        WorkItemPriority_Normal = 0,
        WorkItemPriority_High = 1
    };

    enum WorkItemOptions : unsigned int
    {
        WorkItemOptions_None = 0,
        WorkItemOptions_TimeSliced = 0x1
    };

    struct IThreadPoolTimer;

    struct __declspec(uuid("34ed19fa-8384-4eb9-8209-fb5094eeec35")) __declspec(novtable) ITimerDestroyedHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IThreadPoolTimer *Timer) = 0;
    };

    struct __declspec(uuid("faaea667-fbeb-49cb-adb2-71184c556e43")) __declspec(novtable) ITimerElapsedHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IThreadPoolTimer *Timer) = 0;
    };

    struct __declspec(uuid("1d1a8b8b-fa66-414f-9cbd-b65fc99d17fa")) __declspec(novtable) IWorkItemHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(wf::IAsyncAction *Operation) = 0;
    };

    struct __declspec(uuid("b6bf67dd-84bd-44f8-ac1c-93ebcb9dba91")) __declspec(novtable) IThreadPoolStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE RunAsync(IWorkItemHandler *Handler, wf::IAsyncAction **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE RunWithPriorityAsync(IWorkItemHandler *Handler, WorkItemPriority Priority,
                                                               wf::IAsyncAction **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE RunWithPriorityAndOptionsAsync(IWorkItemHandler *Handler, WorkItemPriority Priority,
                                                                         WorkItemOptions Options,
                                                                         wf::IAsyncAction **Operation) = 0;
    };

    struct __declspec(uuid("594ebe78-55ea-4a88-a50d-3402ae1f9cf2")) __declspec(novtable) IThreadPoolTimer : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Period(wf::TimeSpan *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Delay(wf::TimeSpan *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE Cancel() = 0;
    };

    struct __declspec(uuid("1a8a9d02-e482-461b-b8c7-8efad1cce590")) __declspec(novtable) IThreadPoolTimerStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreatePeriodicTimer(ITimerElapsedHandler *Handler, wf::TimeSpan Period,
                                                              IThreadPoolTimer **Timer) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateTimer(ITimerElapsedHandler *Handler, wf::TimeSpan Delay,
                                                      IThreadPoolTimer **Timer) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreatePeriodicTimerWithCompletion(ITimerElapsedHandler *Handler, wf::TimeSpan Period,
                                                                            ITimerDestroyedHandler *Destroyed,
                                                                            IThreadPoolTimer **Timer) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateTimerWithCompletion(ITimerElapsedHandler *Handler, wf::TimeSpan Delay,
                                                                    ITimerDestroyedHandler *Destroyed,
                                                                    IThreadPoolTimer **Timer) = 0;
    };
}

namespace ABI::Windows::System::Threading::Core
{
    struct ISignalNotifier;

    struct __declspec(uuid("923c402e-4721-440e-9dda-55b6f2e07710")) __declspec(novtable) ISignalHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(ISignalNotifier *Notifier, boolean TimedOut) = 0;
    };

    struct __declspec(uuid("b6daa9fc-bc5b-401a-a8b2-6e754d14daa6")) __declspec(novtable) IPreallocatedWorkItem : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE RunAsync(wf::IAsyncAction **Operation) = 0;
    };

    struct __declspec(uuid("e3d32b45-dfea-469b-82c5-f6e3cefdeafb")) __declspec(novtable) IPreallocatedWorkItemFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateWorkItem(IWorkItemHandler *Handler, IPreallocatedWorkItem **WorkItem) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateWorkItemWithPriority(IWorkItemHandler *Handler, WorkItemPriority Priority,
                                                                     IPreallocatedWorkItem **WorkItem) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateWorkItemWithPriorityAndOptions(IWorkItemHandler *Handler,
                                                                               WorkItemPriority Priority,
                                                                               WorkItemOptions Options,
                                                                               IPreallocatedWorkItem **WorkItem) = 0;
    };

    struct __declspec(uuid("14285e06-63a7-4713-b6d9-62f64b56fb8b")) __declspec(novtable) ISignalNotifier : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Enable() = 0;
        virtual HRESULT STDMETHODCALLTYPE Terminate() = 0;
    };

    struct __declspec(uuid("1c4e4566-8400-46d3-a115-7d0c0dfc9f62")) __declspec(novtable) ISignalNotifierStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE AttachToEvent(HSTRING Name, ISignalHandler *Handler, ISignalNotifier **Notifier) = 0;
        virtual HRESULT STDMETHODCALLTYPE AttachToEventWithTimeout(HSTRING Name, ISignalHandler *Handler, wf::TimeSpan Timeout,
                                                                   ISignalNotifier **Notifier) = 0;
        virtual HRESULT STDMETHODCALLTYPE AttachToSemaphore(HSTRING Name, ISignalHandler *Handler,
                                                            ISignalNotifier **Notifier) = 0;
        virtual HRESULT STDMETHODCALLTYPE AttachToSemaphoreWithTimeout(HSTRING Name, ISignalHandler *Handler,
                                                                       wf::TimeSpan Timeout,
                                                                       ISignalNotifier **Notifier) = 0;
    };
}

namespace wst = ABI::Windows::System::Threading;

/* combase exports it but the SDK headers here do not declare it */
extern "C" HRESULT WINAPI SetRestrictedErrorInfo(_In_opt_ IRestrictedErrorInfo *Info);

/**
 * @brief
 * Keeps a delegate the way the thread pool calls it from any thread: as is when it is agile,
 * otherwise through an agile reference made on the caller's apartment.
 */
template <class Interface>
class TpwDelegate
{
public:
    /* E_POINTER for a null delegate */
    HRESULT
    Set(
        _In_opt_ Interface *Delegate)
    {
        rt::ComPtr<IUnknown> Agile;

        Reset();
        if (!Delegate)
            return E_POINTER;

        const HRESULT Status = Delegate->QueryInterface(IID_IAgileObject, Agile.PutVoid());
        if (SUCCEEDED(Status))
        {
            m_Direct = Delegate;
            return S_OK;
        }
        if (Status != E_NOINTERFACE)
            return Status;
        return RoGetAgileReference(AGILEREFERENCE_DEFAULT, __uuidof(Interface), Delegate, m_Reference.Put());
    }

    /* A usable reference on this thread, or NULL when nothing is kept */
    HRESULT
    Get(
        _Outptr_result_maybenull_ Interface **Delegate) const
    {
        *Delegate = nullptr;
        if (m_Direct)
            return m_Direct.CopyTo(Delegate);
        if (m_Reference)
            return m_Reference->Resolve(__uuidof(Interface), reinterpret_cast<void **>(Delegate));
        return S_OK;
    }

    void
    Reset()
    {
        m_Direct.Reset();
        m_Reference.Reset();
    }

    bool Empty() const { return !m_Direct && !m_Reference; }

    /* Moves what is kept into Other, leaving this empty */
    void
    MoveTo(
        _Inout_ TpwDelegate &Other)
    {
        Other.m_Direct = std::move(m_Direct);
        Other.m_Reference = std::move(m_Reference);
        m_Direct.Reset();
        m_Reference.Reset();
    }

private:
    rt::ComPtr<Interface> m_Direct;
    rt::ComPtr<IAgileReference> m_Reference;
};

/* The module's pool for a priority, made on first use; fills Environment to bind callbacks to it */
HRESULT
TpwBindPool(
    _In_ wst::WorkItemPriority Priority,
    _Out_ PTP_CALLBACK_ENVIRON Environment);

/* Gives the calling pool thread the base priority of its pool */
VOID
TpwEnterPool(
    _In_ wst::WorkItemPriority Priority);

/* Lets go of the pools once nothing of the module is alive */
BOOLEAN
TpwReleasePools(VOID);

/* An action that runs Handler once started; Start posts it right away */
HRESULT
TpwCreateWorkItem(
    _In_opt_ wst::IWorkItemHandler *Handler,
    _In_ wst::WorkItemPriority Priority,
    _In_ wst::WorkItemOptions Options,
    _In_ BOOLEAN Start,
    _Outptr_ wf::IAsyncAction **Action);

/* Posts an action made with Start FALSE */
HRESULT
TpwStartWorkItem(
    _In_ wf::IAsyncAction *Action);

/* Factories, one per activatable class */
HRESULT TpwCreateThreadPoolFactory(IActivationFactory **Factory) noexcept;
HRESULT TpwCreateTimerFactory(IActivationFactory **Factory) noexcept;
HRESULT TpwCreatePreallocatedFactory(IActivationFactory **Factory) noexcept;
HRESULT TpwCreateSignalNotifierFactory(IActivationFactory **Factory) noexcept;
