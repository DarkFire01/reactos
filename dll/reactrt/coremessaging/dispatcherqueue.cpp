/*
 * PROJECT:     ReactOS Core Messaging
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.System.DispatcherQueue on top of the thread's CoreUI session
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "cmcore.hpp"

#include <winstring.h>
#include <windows.foundation.h>
#include <windows.system.h>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>
#include <rt/event.hpp>
#include <rt/async.hpp>

/* What CreateDispatcherQueueController takes, as the Windows SDK declares it */
enum DISPATCHERQUEUE_THREAD_APARTMENTTYPE
{
    DQTAT_COM_NONE = 0,
    DQTAT_COM_ASTA = 1,
    DQTAT_COM_STA = 2
};

enum DISPATCHERQUEUE_THREAD_TYPE
{
    DQTYPE_THREAD_DEDICATED = 1,
    DQTYPE_THREAD_CURRENT = 2
};

struct DispatcherQueueOptions
{
    DWORD dwSize;
    DISPATCHERQUEUE_THREAD_TYPE threadType;
    DISPATCHERQUEUE_THREAD_APARTMENTTYPE apartmentType;
};

namespace cm
{
    namespace
    {
        namespace wf = ABI::Windows::Foundation;
        namespace ws = ABI::Windows::System;

        using StartingHandler = wf::ITypedEventHandler<ws::DispatcherQueue *, ws::DispatcherQueueShutdownStartingEventArgs *>;
        using CompletedHandler = wf::ITypedEventHandler<ws::DispatcherQueue *, IInspectable *>;
        using TickHandler = wf::ITypedEventHandler<ws::DispatcherQueueTimer *, IInspectable *>;

        /* Session priorities the queue posts at */
        constexpr UINT32 QueueLow = 1;
        constexpr UINT32 QueueNormal = 3;
        constexpr UINT32 QueueHigh = 4;

        /* Partner interface that hands out the queue's CoreUI session */
        struct __declspec(uuid("1574672c-d483-40de-a90a-83923881cb6e")) __declspec(novtable) IQueuePartner : IUnknown
        {
            virtual HRESULT STDMETHODCALLTYPE GetMessageSession(ISession **Session) = 0;
        };

        /* Ids of shutdown actions, process wide, the first one is 1 */
        volatile LONG ActionIds;

        void
        MustSucceed(
            _In_ HRESULT Status)
        {
            if (FAILED(Status))
                FailFast(Status);
        }

        /* Fails fast unless the session only reports that its thread has ended */
        void
        MustSucceedOrGone(
            _In_ HRESULT Status)
        {
            if (FAILED(Status) && Status != E_CM_GONE_V2)
                FailFast(Status);
        }

        HRESULT
        Originate(
            _In_ HRESULT Status,
            _In_ PCWSTR Message)
        {
            const rt::StringReference Text(Message);
            RoOriginateError(Status, Text.Get());
            return Status;
        }

        /* A handler result that means the handler's apartment or process is gone */
        bool
        HandlerGone(
            _In_ HRESULT Status)
        {
            return Status == RPC_E_DISCONNECTED || Status == HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE) ||
                   Status == JSCRIPT_E_CANTEXECUTE || Status == RPC_E_SERVER_DIED || Status == RPC_E_SERVER_DIED_DNE;
        }

        /*
         * Handlers of one event, fired in registration order from a snapshot. A handler that is gone
         * is dropped; other failures do not stop the others.
         */
        template <class Handler>
        class HandlerList
        {
        public:
            HRESULT
            Add(
                _In_ Handler *Callback,
                _Out_ EventRegistrationToken *Token)
            {
                if (!Callback)
                    return E_INVALIDARG;
                if (!Token)
                    return E_POINTER;
                Token->value = 0;

                Entry Item;
                rt::ComPtr<IAgileObject> Agile;
                if (SUCCEEDED(Callback->QueryInterface(IID_IAgileObject, Agile.PutVoid())))
                {
                    Item.Direct = Callback;
                }
                else
                {
                    const HRESULT Status = RoGetAgileReference(AGILEREFERENCE_DEFAULT, __uuidof(Handler), Callback, Item.Shared.Put());
                    if (FAILED(Status))
                        return Status;
                }
                Item.Token = rt::NextEventToken.fetch_add(1);

                Hold Guard(m_Lock);
                try
                {
                    m_Entries.push_back(Item);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
                Token->value = Item.Token;
                return S_OK;
            }

            HRESULT
            Remove(
                _In_ EventRegistrationToken Token)
            {
                Hold Guard(m_Lock);
                for (auto Where = m_Entries.begin(); Where != m_Entries.end(); ++Where)
                {
                    if (Where->Token == Token.value)
                    {
                        m_Entries.erase(Where);
                        break;
                    }
                }
                return S_OK;
            }

            bool
            Empty()
            {
                Hold Guard(m_Lock);
                return m_Entries.empty();
            }

            template <class... Args>
            void
            Raise(
                _In_ Args... Arguments)
            {
                std::vector<Entry> Snapshot;
                {
                    Hold Guard(m_Lock);
                    try
                    {
                        Snapshot = m_Entries;
                    }
                    catch (...)
                    {
                        return;
                    }
                }

                for (Entry &Item : Snapshot)
                {
                    rt::ComPtr<Handler> Target = Item.Direct;
                    HRESULT Status = S_OK;
                    if (!Target)
                        Status = Item.Shared->Resolve(__uuidof(Handler), Target.PutVoid());
                    if (SUCCEEDED(Status) && Target)
                        Status = Target->Invoke(Arguments...);
                    if (HandlerGone(Status))
                        Remove(EventRegistrationToken{ Item.Token });
                }
            }

        private:
            struct Entry
            {
                INT64 Token = 0;
                rt::ComPtr<Handler> Direct;
                rt::ComPtr<IAgileReference> Shared;
            };

            Lock m_Lock;
            std::vector<Entry> m_Entries;
        };

        class Queue;
        class Controller;
        class QueueTimer;

        /* IAsyncAction of ShutdownQueueAsync; completes on the queue's thread once it has shut down */
        class ShutdownAction final : public rt::Object<ShutdownAction, wf::IAsyncAction, wf::IAsyncInfo>
        {
        public:
            static constexpr ULONG WeakReferenceSlot = 1;
            static const wchar_t *ClassName() { return L"Windows.Foundation.IAsyncAction"; }

            explicit ShutdownAction(
                _In_ UINT32 Id) noexcept : m_Id(Id)
            {
            }

            void
            Finish()
            {
                {
                    Hold Guard(m_Lock);
                    if (m_Status == wf::AsyncStatus_Started)
                        m_Status = wf::AsyncStatus_Completed;
                }
                Fire();
            }

            STDMETHODIMP
            put_Completed(
                _In_opt_ wf::IAsyncActionCompletedHandler *Handler) override
            {
                bool Done;
                {
                    Hold Guard(m_Lock);
                    if (m_Closed)
                        return E_ILLEGAL_METHOD_CALL;
                    if (m_Assigned)
                        return E_ILLEGAL_DELEGATE_ASSIGNMENT;
                    m_Assigned = true;
                    if (Handler)
                    {
                        rt::ComPtr<IAgileObject> Agile;
                        if (SUCCEEDED(Handler->QueryInterface(IID_IAgileObject, Agile.PutVoid())))
                        {
                            m_Direct = Handler;
                        }
                        else
                        {
                            const HRESULT Status = RoGetAgileReference(AGILEREFERENCE_DEFAULT,
                                                                       __uuidof(wf::IAsyncActionCompletedHandler),
                                                                       Handler,
                                                                       m_Shared.Put());
                            if (FAILED(Status))
                                return Status;
                        }
                    }
                    Done = m_Status != wf::AsyncStatus_Started;
                }
                if (Done)
                    Fire();
                return S_OK;
            }

            STDMETHODIMP
            get_Completed(
                _Outptr_result_maybenull_ wf::IAsyncActionCompletedHandler **Handler) override
            {
                if (!Handler)
                    return E_POINTER;
                *Handler = nullptr;

                rt::ComPtr<IAgileReference> Shared;
                {
                    Hold Guard(m_Lock);
                    if (m_Closed)
                        return E_ILLEGAL_METHOD_CALL;
                    if (m_Direct)
                        return m_Direct.CopyTo(Handler);
                    Shared = m_Shared;
                }
                if (!Shared)
                    return S_OK;
                return Shared->Resolve(__uuidof(wf::IAsyncActionCompletedHandler), reinterpret_cast<void **>(Handler));
            }

            /* The action carries no error of its own, so only a closed action fails */
            STDMETHODIMP
            GetResults() override
            {
                Hold Guard(m_Lock);
                return m_Closed ? E_ILLEGAL_METHOD_CALL : S_OK;
            }

            STDMETHODIMP
            get_Id(
                _Out_ UINT32 *Id) override
            {
                if (!Id)
                    return E_POINTER;
                Hold Guard(m_Lock);
                if (m_Closed)
                    return E_ILLEGAL_METHOD_CALL;
                *Id = m_Id;
                return S_OK;
            }

            STDMETHODIMP
            get_Status(
                _Out_ wf::AsyncStatus *Status) override
            {
                if (!Status)
                    return E_POINTER;
                Hold Guard(m_Lock);
                if (m_Closed)
                    return E_ILLEGAL_METHOD_CALL;
                *Status = m_Status;
                return S_OK;
            }

            STDMETHODIMP
            get_ErrorCode(
                _Out_ HRESULT *Error) override
            {
                if (!Error)
                    return E_POINTER;
                Hold Guard(m_Lock);
                if (m_Closed)
                    return E_ILLEGAL_METHOD_CALL;
                *Error = S_OK;
                return S_OK;
            }

            /* The queue goes on shutting down; only the action reports Canceled right away */
            STDMETHODIMP
            Cancel() override
            {
                {
                    Hold Guard(m_Lock);
                    if (m_Closed || m_Status != wf::AsyncStatus_Started)
                        return S_OK;
                    m_Status = wf::AsyncStatus_Canceled;
                }
                Fire();
                return S_OK;
            }

            STDMETHODIMP
            Close() override
            {
                Hold Guard(m_Lock);
                if (m_Closed)
                    return S_OK;
                if (m_Status == wf::AsyncStatus_Started)
                    return E_ILLEGAL_STATE_CHANGE;
                m_Closed = true;
                return S_OK;
            }

        private:
            /* Calls the completed handler once, with the status at that time */
            void
            Fire()
            {
                rt::ComPtr<wf::IAsyncActionCompletedHandler> Target;
                rt::ComPtr<IAgileReference> Shared;
                wf::AsyncStatus Status;
                {
                    Hold Guard(m_Lock);
                    if (m_Fired || (!m_Direct && !m_Shared))
                        return;
                    m_Fired = true;
                    Target = m_Direct;
                    Shared = m_Shared;
                    Status = m_Status;
                }
                if (!Target)
                    Shared->Resolve(__uuidof(wf::IAsyncActionCompletedHandler), Target.PutVoid());
                if (Target)
                    Target->Invoke(static_cast<wf::IAsyncAction *>(this), Status);
            }

            Lock m_Lock;
            UINT32 m_Id;
            wf::AsyncStatus m_Status = wf::AsyncStatus_Started;
            bool m_Closed = false;
            bool m_Assigned = false;
            bool m_Fired = false;
            rt::ComPtr<wf::IAsyncActionCompletedHandler> m_Direct;
            rt::ComPtr<IAgileReference> m_Shared;
        };

        enum class QueueState : UCHAR
        {
            Running,
            ShutdownPosted,
            StartingRaised,
            Ended
        };

        /*
         * The queue of one thread. Its items and timers are work of the thread's CoreUI session, and the
         * session points back at it without a reference.
         */
        class Queue final : public rt::Object<Queue, ws::IDispatcherQueue, ws::IDispatcherQueue2, IQueuePartner>
        {
        public:
            static constexpr ULONG WeakReferenceSlot = 1;
            static const wchar_t *ClassName() { return L"Windows.System.DispatcherQueue"; }

            HRESULT Attach(_In_ bool SingleThreaded, _In_opt_ Controller *Owner);
            void FinalRelease();

            /* IDispatcherQueue */
            STDMETHODIMP CreateTimer(_Outptr_ ws::IDispatcherQueueTimer **Result) override;

            STDMETHODIMP
            TryEnqueue(
                _In_ ws::IDispatcherQueueHandler *Callback,
                _Out_ boolean *Result) override
            {
                return TryEnqueueWithPriority(ws::DispatcherQueuePriority_Normal, Callback, Result);
            }

            STDMETHODIMP TryEnqueueWithPriority(_In_ ws::DispatcherQueuePriority Priority, _In_ ws::IDispatcherQueueHandler *Callback, _Out_ boolean *Result) override;

            STDMETHODIMP
            add_ShutdownStarting(
                _In_ StartingHandler *Handler,
                _Out_ EventRegistrationToken *Token) override
            {
                return m_Starting.Add(Handler, Token);
            }

            STDMETHODIMP
            remove_ShutdownStarting(
                _In_ EventRegistrationToken Token) override
            {
                return m_Starting.Remove(Token);
            }

            STDMETHODIMP
            add_ShutdownCompleted(
                _In_ CompletedHandler *Handler,
                _Out_ EventRegistrationToken *Token) override
            {
                return m_Completed.Add(Handler, Token);
            }

            STDMETHODIMP
            remove_ShutdownCompleted(
                _In_ EventRegistrationToken Token) override
            {
                return m_Completed.Remove(Token);
            }

            /* IDispatcherQueue2 */
            STDMETHODIMP
            get_HasThreadAccess(
                _Out_ boolean *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = GetCurrentThreadId() == m_ThreadId;
                return S_OK;
            }

            /* IQueuePartner */
            HRESULT STDMETHODCALLTYPE
            GetMessageSession(
                _Outptr_ ISession **Session) override
            {
                if (!Session)
                    return E_POINTER;
                return m_Session.CopyTo(Session);
            }

            void StartShutdown();
            void DeferralsDone();
            void RunDedicated(_In_ void *Ready);

            Lock &Guard() { return m_Lock; }
            QueueState State() const { return m_State; }
            ISession *Session() const { return m_Session.Get(); }
            void ForgetController() { m_Controller = nullptr; }
            void Unlink(_In_ QueueTimer *Item);

            static rt::ComPtr<Queue> ForCurrentThread();

        private:
            static HRESULT STDMETHODCALLTYPE RunItem(_In_ void *Data);
            static HRESULT STDMETHODCALLTYPE StartingStage(_In_ void *Data);
            static HRESULT STDMETHODCALLTYPE Drained(_In_ void *Data);

            bool Post(_In_ ACTION_FN Callback, _In_ void *Data, _In_ UINT32 Priority);
            void RaiseStarting();
            void CompleteShutdown();
            void CancelTimersLocked();
            void Detach();

            Lock m_Lock;
            rt::ComPtr<ISession> m_Session;
            rt::ComPtr<IQueueInterop> m_Interop;
            Context *m_Context = nullptr;
            DWORD m_ThreadId = 0;
            Controller *m_Controller = nullptr;
            QueueState m_State = QueueState::Running;
            bool m_ExitRequested = false;
            ULONG m_DedicatedDepth = 0;
            std::vector<QueueTimer *> m_Timers;
            HandlerList<StartingHandler> m_Starting;
            HandlerList<CompletedHandler> m_Completed;
        };

        /* Arguments of ShutdownStarting; the shutdown goes on once the raise and every deferral are done */
        class StartingArgs final : public rt::Object<StartingArgs, ws::IDispatcherQueueShutdownStartingEventArgs>
        {
        public:
            static const wchar_t *ClassName() { return L"Windows.System.DispatcherQueueShutdownStartingEventArgs"; }

            explicit StartingArgs(
                _In_ Queue *Owner) noexcept : m_Owner(Owner)
            {
            }

            STDMETHODIMP GetDeferral(_Outptr_ wf::IDeferral **Result) override;

            HRESULT DeferralComplete();
            void RaiseFinished();

        private:
            Lock m_Lock;
            rt::ComPtr<Queue> m_Owner;
            bool m_Finished = false;
            ULONG m_Pending = 0;
        };

        /* A queue timer is a session timer; it ticks on the queue's thread */
        class QueueTimer final : public rt::Object<QueueTimer, ws::IDispatcherQueueTimer>
        {
        public:
            static const wchar_t *ClassName() { return L"Windows.System.DispatcherQueueTimer"; }

            ~QueueTimer() override;

            HRESULT Attach(_In_ Queue *Owner);
            void CancelForShutdown();

            STDMETHODIMP
            get_Interval(
                _Out_ wf::TimeSpan *Value) override
            {
                if (!Value)
                    return E_POINTER;
                Value->Duration = m_Interval.load();
                return S_OK;
            }

            STDMETHODIMP put_Interval(_In_ wf::TimeSpan Value) override;

            STDMETHODIMP
            get_IsRunning(
                _Out_ boolean *Value) override
            {
                if (!Value)
                    return E_POINTER;
                bool Active = false;
                HRESULT Status = E_CM_GONE_V2;
                if (m_Timer)
                    Status = m_Timer->GetIsActive(&Active);
                if (Status == E_CM_GONE_V2)
                    Active = m_Armed.load();
                else
                    MustSucceed(Status);
                *Value = Active;
                return S_OK;
            }

            STDMETHODIMP
            get_IsRepeating(
                _Out_ boolean *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = m_Repeating.load();
                return S_OK;
            }

            STDMETHODIMP put_IsRepeating(_In_ boolean Value) override;
            STDMETHODIMP Start() override;
            STDMETHODIMP Stop() override;

            STDMETHODIMP
            add_Tick(
                _In_ TickHandler *Handler,
                _Out_ EventRegistrationToken *Token) override
            {
                if (!Handler)
                    return E_INVALIDARG;
                rt::ComPtr<IAgileObject> Agile;
                if (FAILED(Handler->QueryInterface(IID_IAgileObject, Agile.PutVoid())))
                    return Originate(RO_E_MUST_BE_AGILE, L"IDispatcherQueueTimerTickEventHandler MUST be Agile");
                return m_Tick.Add(Handler, Token);
            }

            STDMETHODIMP
            remove_Tick(
                _In_ EventRegistrationToken Token) override
            {
                return m_Tick.Remove(Token);
            }

        private:
            static HRESULT STDMETHODCALLTYPE Tick(_In_ void *Data);

            /* The session timer calls back through a weak reference, so a dying timer never ticks */
            rt::ComPtr<Queue> m_Queue;
            rt::ComPtr<IWeakReference> m_Self;
            rt::ComPtr<ITimer> m_Timer;
            std::atomic<INT64> m_Interval{ 0 };
            std::atomic<bool> m_Repeating{ true };
            std::atomic<bool> m_Armed{ false };
            HandlerList<TickHandler> m_Tick;
        };

        class Controller final : public rt::Object<Controller, ws::IDispatcherQueueController>
        {
        public:
            static const wchar_t *ClassName() { return L"Windows.System.DispatcherQueueController"; }

            ~Controller() override
            {
                if (m_Queue)
                    m_Queue->ForgetController();
            }

            static HRESULT Create(_In_ bool SingleThreaded, _Out_ rt::ComPtr<Controller> &Made);

            STDMETHODIMP
            get_DispatcherQueue(
                _Outptr_ ws::IDispatcherQueue **Value) override
            {
                if (!Value)
                    return Originate(E_POINTER, L"Out parameter (DispatcherQueue) is null.");
                *Value = m_Queue.Get();
                m_Queue->AddRef();
                return S_OK;
            }

            STDMETHODIMP ShutdownQueueAsync(_Outptr_ wf::IAsyncAction **Operation) override;

            Queue *Owned() const { return m_Queue.Get(); }
            ShutdownAction *Action() const { return m_Action.Get(); }

        private:
            rt::ComPtr<Queue> m_Queue;
            rt::ComPtr<ShutdownAction> m_Action;
        };

        /* Joins or makes the calling thread's CoreUI session, as CoreUICreateEx(0) does */
        HRESULT
        OpenThreadSession(
            _Out_ rt::ComPtr<ISession> &Session)
        {
            Context *Owner;
            HRESULT Status = Context::Acquire(0, &Owner);
            if (FAILED(Status))
                return Status;

            IUnknown *Face = nullptr;
            {
                Hold Guard(Owner->Guard());
                Status = CreateSessionFace(Owner, Gen::V2, &Face);
            }
            Owner->Release();
            if (FAILED(Status))
                return Status;
            InterlockedExchange(&SessionCreated, 1);

            Status = Face->QueryInterface(IID_Session, Session.PutVoid());
            Face->Release();
            return Status;
        }

        /* Queue methods */

        rt::ComPtr<Queue>
        Queue::ForCurrentThread()
        {
            rt::ComPtr<Queue> Found;
            Context *Owner = Context::Current();
            if (!Owner)
                return Found;

            /* Looking up and taking the reference under the session lock keeps a dying queue from being handed out */
            Hold Guard(Owner->Guard());
            if (Owner->Stopped())
                return Found;

            IUnknown *Face = nullptr;
            MustSucceed(CreateSessionFace(Owner, Gen::V2, &Face));
            rt::ComPtr<IQueueInterop> Interop;
            const HRESULT Status = Face->QueryInterface(IID_QueueInterop, Interop.PutVoid());
            Face->Release();
            MustSucceed(Status);

            void *Raw = nullptr;
            MustSucceed(Interop->GetDispatcherQueue(&Raw));
            if (Raw)
                Found = static_cast<Queue *>(static_cast<ws::IDispatcherQueue *>(Raw));
            return Found;
        }

        HRESULT
        Queue::Attach(
            _In_ bool SingleThreaded,
            _In_opt_ Controller *Owner)
        {
            if (ForCurrentThread())
                return Originate(RPC_E_WRONG_THREAD, L"DispatcherQueue already exists.");

            HRESULT Status = OpenThreadSession(m_Session);
            if (FAILED(Status))
                return Status;
            MustSucceed(m_Session->QueryInterface(IID_QueueInterop, m_Interop.PutVoid()));

            Gen Layout;
            SessionFromFace(m_Session.Get(), &m_Context, &Layout);
            MustSucceed(m_Interop->SetDispatcherQueue(static_cast<ws::IDispatcherQueue *>(this), SingleThreaded));
            m_ThreadId = GetCurrentThreadId();
            m_Controller = Owner;
            return S_OK;
        }

        /* Unhooks the session unless it already points at a newer queue */
        void
        Queue::Detach()
        {
            if (!m_Interop || !m_Context)
                return;

            Hold Guard(m_Context->Guard());
            void *Raw = nullptr;
            if (SUCCEEDED(m_Interop->GetDispatcherQueue(&Raw)) && Raw == static_cast<ws::IDispatcherQueue *>(this))
                m_Interop->SetDispatcherQueue(nullptr, false);
        }

        void
        Queue::FinalRelease()
        {
            Detach();
        }

        /* False when the session's thread has ended; such a session takes the call and drops it */
        bool
        Queue::Post(
            _In_ ACTION_FN Callback,
            _In_ void *Data,
            _In_ UINT32 Priority)
        {
            const HRESULT Status = m_Session->DeferInvoke(Callback, Data, Priority);
            if (Status == E_CM_GONE_V2)
                return false;
            MustSucceed(Status);
            return true;
        }

        STDMETHODIMP
        Queue::TryEnqueueWithPriority(
            _In_ ws::DispatcherQueuePriority Priority,
            _In_ ws::IDispatcherQueueHandler *Callback,
            _Out_ boolean *Result)
        {
            if (!Result)
                return E_POINTER;
            *Result = FALSE;
            if (!Callback)
                return Originate(E_POINTER, L"handler callback parameter is null");

            rt::ComPtr<IAgileObject> Agile;
            if (FAILED(Callback->QueryInterface(IID_IAgileObject, Agile.PutVoid())))
                return Originate(RO_E_MUST_BE_AGILE, L"IDispatcherQueueHandler must be agile.");

            UINT32 Mapped;
            switch (Priority)
            {
                case ws::DispatcherQueuePriority_Low:
                    Mapped = QueueLow;
                    break;
                case ws::DispatcherQueuePriority_Normal:
                    Mapped = QueueNormal;
                    break;
                case ws::DispatcherQueuePriority_High:
                    Mapped = QueueHigh;
                    break;
                default:
                    return Originate(E_INVALIDARG, L"Invalid DispatcherQueuePriority.");
            }

            Hold Guard(m_Lock);
            if (m_State == QueueState::Ended)
                return S_OK;

            /* Once exit is asked for, only a loop that is still draining takes more */
            Callback->AddRef();
            bool Posted = false;
            const HRESULT Status = m_Interop->TryDeferInvoke(RunItem, Callback, Mapped, m_ExitRequested, &Posted);
            if (Status == E_CM_GONE_V2)
            {
                Callback->Release();
                *Result = TRUE;
                return S_OK;
            }
            MustSucceed(Status);
            if (!Posted)
                Callback->Release();
            *Result = Posted;
            return S_OK;
        }

        /* A failing item ends the process */
        HRESULT
        STDMETHODCALLTYPE
        Queue::RunItem(
            _In_ void *Data)
        {
            ws::IDispatcherQueueHandler *Callback = static_cast<ws::IDispatcherQueueHandler *>(Data);
            const HRESULT Status = Callback->Invoke();
            if (FAILED(Status))
                FailFast(Status);
            Callback->Release();
            return S_OK;
        }

        STDMETHODIMP
        Queue::CreateTimer(
            _Outptr_ ws::IDispatcherQueueTimer **Result)
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;

            rt::ComPtr<QueueTimer> Made = rt::Make<QueueTimer>();
            if (!Made)
                return E_OUTOFMEMORY;
            const HRESULT Status = Made->Attach(this);
            if (FAILED(Status))
                return Status;

            {
                Hold Guard(m_Lock);
                if (m_State != QueueState::Ended)
                {
                    try
                    {
                        m_Timers.push_back(Made.Get());
                    }
                    catch (...)
                    {
                        return E_OUTOFMEMORY;
                    }
                }
            }
            *Result = Made.Detach();
            return S_OK;
        }

        void
        Queue::Unlink(
            _In_ QueueTimer *Item)
        {
            auto Where = std::find(m_Timers.begin(), m_Timers.end(), Item);
            if (Where != m_Timers.end())
                m_Timers.erase(Where);
        }

        void
        Queue::CancelTimersLocked()
        {
            for (QueueTimer *Item : m_Timers)
                Item->CancelForShutdown();
            m_Timers.clear();
        }

        /* Queue lock held; the controller took its reference for the shutdown */
        void
        Queue::StartShutdown()
        {
            if (!m_Controller || m_State != QueueState::Running)
                FailFast(E_UNEXPECTED);

            m_State = QueueState::ShutdownPosted;
            AddRef();
            if (!Post(StartingStage, this, QueueHigh))
                Release();
        }

        HRESULT
        STDMETHODCALLTYPE
        Queue::StartingStage(
            _In_ void *Data)
        {
            Queue *Self = static_cast<Queue *>(Data);
            Self->RaiseStarting();
            Self->Release();
            return S_OK;
        }

        void
        Queue::RaiseStarting()
        {
            if (m_State != QueueState::ShutdownPosted)
                FailFast(E_UNEXPECTED);

            rt::ComPtr<StartingArgs> Args = rt::Make<StartingArgs>(this);
            if (!Args)
                FailFast(E_OUTOFMEMORY);
            m_Starting.Raise(static_cast<ws::IDispatcherQueue *>(this), static_cast<ws::IDispatcherQueueShutdownStartingEventArgs *>(Args.Get()));
            m_State = QueueState::StartingRaised;
            Args->RaiseFinished();
        }

        /*
         * Every ShutdownStarting deferral is done, on whatever thread finished the last one. A queue
         * pumped by its owner stops taking items now and drains what it has. A dedicated loop is not
         * woken; it sees the exit flag the next time it runs, drains and returns.
         */
        void
        Queue::DeferralsDone()
        {
            if (m_State != QueueState::StartingRaised)
                FailFast(E_UNEXPECTED);

            Hold Guard(m_Lock);
            m_ExitRequested = true;
            if (m_DedicatedDepth == 0)
            {
                m_State = QueueState::Ended;
                CancelTimersLocked();
                AddRef();
                if (!Post(Drained, this, QueueLow))
                    Release();
            }
        }

        HRESULT
        STDMETHODCALLTYPE
        Queue::Drained(
            _In_ void *Data)
        {
            Queue *Self = static_cast<Queue *>(Data);
            Self->CompleteShutdown();
            Self->Release();
            return S_OK;
        }

        /* On the queue's thread: ShutdownCompleted, then the action, then the session lets go */
        void
        Queue::CompleteShutdown()
        {
            {
                Hold Guard(m_Lock);
                if (m_State != QueueState::Ended)
                {
                    m_State = QueueState::Ended;
                    CancelTimersLocked();
                }
            }

            m_Completed.Raise(static_cast<ws::IDispatcherQueue *>(this), static_cast<IInspectable *>(nullptr));

            Controller *Owner = m_Controller;
            ShutdownAction *Action = Owner ? Owner->Action() : nullptr;
            if (Action)
                Action->Finish();
            Detach();
            if (Action)
                Owner->Release();
        }

        HRESULT
        STDMETHODCALLTYPE
        SignalReady(
            _In_ void *Data)
        {
            SetEvent(*static_cast<HANDLE *>(Data));
            return S_OK;
        }

        /* Runs the dedicated thread's loop until shutdown asks it to exit */
        void
        Queue::RunDedicated(
            _In_ void *Ready)
        {
            MustSucceed(m_Session->DeferInvoke(SignalReady, Ready, QueueHigh));

            rt::ComPtr<ILoop> Loop;
            MustSucceed(m_Session->GetMessageLoopExtensions(Loop.Put()));
            {
                Hold Guard(m_Lock);
                m_DedicatedDepth += 1;
            }
            MustSucceed(Loop->RunUntilExitFlag(0, &m_ExitRequested));
            {
                Hold Guard(m_Lock);
                m_DedicatedDepth -= 1;
            }
            CompleteShutdown();
        }

        /* StartingArgs methods */

        STDMETHODIMP
        StartingArgs::GetDeferral(
            _Outptr_ wf::IDeferral **Result)
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;

            Hold Guard(m_Lock);
            if (m_Finished)
            {
                RoOriginateError(E_ILLEGAL_METHOD_CALL, nullptr);
                return E_ILLEGAL_METHOD_CALL;
            }

            rt::ComPtr<wf::IDeferralFactory> Factory;
            const rt::StringReference Name(L"Windows.Foundation.Deferral");
            HRESULT Status = RoGetActivationFactory(Name.Get(), __uuidof(wf::IDeferralFactory), Factory.PutVoid());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<StartingArgs> Self(this);
            rt::ComPtr<wf::IDeferralCompletedHandler> Done = rt::MakeDelegate<wf::IDeferralCompletedHandler>([Self]() -> HRESULT
            {
                return Self->DeferralComplete();
            });
            if (!Done)
                return E_OUTOFMEMORY;

            Status = Factory->Create(Done.Get(), Result);
            if (FAILED(Status))
                return Status;
            m_Pending += 1;
            return S_OK;
        }

        HRESULT
        StartingArgs::DeferralComplete()
        {
            bool Last;
            {
                Hold Guard(m_Lock);
                if (m_Pending == 0)
                {
                    RoOriginateError(E_ILLEGAL_METHOD_CALL, nullptr);
                    return E_ILLEGAL_METHOD_CALL;
                }
                m_Pending -= 1;
                Last = m_Finished && m_Pending == 0;
            }
            if (Last)
                m_Owner->DeferralsDone();
            return S_OK;
        }

        void
        StartingArgs::RaiseFinished()
        {
            bool None;
            {
                Hold Guard(m_Lock);
                m_Finished = true;
                None = m_Pending == 0;
            }
            if (None)
                m_Owner->DeferralsDone();
        }

        /* QueueTimer methods */

        HRESULT
        QueueTimer::Attach(
            _In_ Queue *Owner)
        {
            m_Queue = Owner;
            HRESULT Status = GetWeakReference(m_Self.Put());
            if (FAILED(Status))
                return Status;

            /* A session whose thread has ended gives no timer; such a timer never runs */
            Status = Owner->Session()->CreateTimer(Tick, m_Self.Get(), m_Timer.Put());
            if (Status == E_CM_GONE_V2)
                return S_OK;
            if (FAILED(Status))
                return Status;
            return m_Timer->SetIsRepeating(true);
        }

        QueueTimer::~QueueTimer()
        {
            if (m_Queue)
            {
                Hold Guard(m_Queue->Guard());
                if (m_Queue->State() != QueueState::Ended)
                    m_Queue->Unlink(this);
            }
            m_Timer.Reset();
            m_Self.Reset();
        }

        void
        QueueTimer::CancelForShutdown()
        {
            m_Armed.store(false);
            if (m_Timer)
                MustSucceedOrGone(m_Timer->Cancel());
        }

        /* Sets the first delay and the period; a running timer keeps the tick it already has */
        STDMETHODIMP
        QueueTimer::put_Interval(
            _In_ wf::TimeSpan Value)
        {
            if (Value.Duration < 0)
                return E_INVALIDARG;
            m_Interval.store(Value.Duration);
            if (!m_Timer)
                return S_OK;

            HRESULT Status = m_Timer->SetRelativeDelayTicks(Value.Duration);
            if (SUCCEEDED(Status))
                Status = m_Timer->SetRepeatingTicks(Value.Duration);
            return Status == E_CM_GONE_V2 ? S_OK : Status;
        }

        /* Takes effect at the next Start */
        STDMETHODIMP
        QueueTimer::put_IsRepeating(
            _In_ boolean Value)
        {
            m_Repeating.store(Value != FALSE);
            if (!m_Timer)
                return S_OK;
            const HRESULT Status = m_Timer->SetIsRepeating(Value != FALSE);
            return Status == E_CM_GONE_V2 ? S_OK : Status;
        }

        /* Arms the timer again from now; a queue that has shut down ignores it */
        STDMETHODIMP
        QueueTimer::Start()
        {
            Hold Guard(m_Queue->Guard());
            if (m_Queue->State() == QueueState::Ended)
                return S_OK;

            /* On a session whose thread has ended the timer only counts as running */
            HRESULT Status = E_CM_GONE_V2;
            if (m_Timer)
            {
                const INT64 Delay = m_Interval.load();
                Status = m_Timer->SetRelative(Delay, m_Repeating.load() ? Delay : 0);
            }
            if (Status != E_CM_GONE_V2)
                return Status;
            m_Armed.store(true);
            return S_OK;
        }

        STDMETHODIMP
        QueueTimer::Stop()
        {
            m_Armed.store(false);
            if (m_Timer)
                MustSucceedOrGone(m_Timer->Cancel());
            return S_OK;
        }

        HRESULT
        STDMETHODCALLTYPE
        QueueTimer::Tick(
            _In_ void *Data)
        {
            rt::ComPtr<IInspectable> Strong;
            if (FAILED(static_cast<IWeakReference *>(Data)->Resolve(__uuidof(ws::IDispatcherQueueTimer), Strong.Put())) || !Strong)
                return S_OK;

            QueueTimer *Self = static_cast<QueueTimer *>(reinterpret_cast<ws::IDispatcherQueueTimer *>(Strong.Get()));
            if (!Self->m_Tick.Empty())
                Self->m_Tick.Raise(static_cast<ws::IDispatcherQueueTimer *>(Self), static_cast<IInspectable *>(nullptr));
            return S_OK;
        }

        /* Controller methods */

        HRESULT
        Controller::Create(
            _In_ bool SingleThreaded,
            _Out_ rt::ComPtr<Controller> &Made)
        {
            Made = rt::Make<Controller>();
            if (!Made)
                return E_OUTOFMEMORY;

            rt::ComPtr<Queue> Owned = rt::Make<Queue>();
            if (!Owned)
                return E_OUTOFMEMORY;
            const HRESULT Status = Owned->Attach(SingleThreaded, Made.Get());
            if (FAILED(Status))
            {
                Made.Reset();
                return Status;
            }
            Made->m_Queue = Owned;
            return S_OK;
        }

        /*
         * Any thread may ask, once; the action completes on the queue's thread. A failed call lets go
         * of the action in flight, which then never completes.
         */
        STDMETHODIMP
        Controller::ShutdownQueueAsync(
            _Outptr_ wf::IAsyncAction **Operation)
        {
            Hold Guard(m_Queue->Guard());
            if (!Operation)
            {
                m_Action.Reset();
                return Originate(E_POINTER, L"Out parameter (IAsyncAction) is null.");
            }
            *Operation = nullptr;
            if (m_Queue->State() != QueueState::Running)
            {
                m_Action.Reset();
                return Originate(E_UNEXPECTED, L"Cannot shut down again as it is already in progress.");
            }

            rt::ComPtr<ShutdownAction> Made = rt::Make<ShutdownAction>(static_cast<UINT32>(InterlockedIncrement(&ActionIds)));
            if (!Made)
                FailFast(E_OUTOFMEMORY);
            m_Action = Made;
            *Operation = static_cast<wf::IAsyncAction *>(Made.Detach());

            AddRef();
            m_Queue->StartShutdown();
            return S_OK;
        }

        /* Dedicated threads */

        struct DedicatedStart
        {
            HANDLE Ready;
            DISPATCHERQUEUE_THREAD_APARTMENTTYPE Apartment;
            Controller *Made;
        };

        DWORD
        WINAPI
        DedicatedThread(
            _In_ PVOID Parameter)
        {
            DedicatedStart *Start = static_cast<DedicatedStart *>(Parameter);
            const bool SingleThreaded = Start->Apartment == DQTAT_COM_ASTA;

            HRESULT Status;
            if (SingleThreaded)
                Status = RoInitialize(RO_INIT_SINGLETHREADED);
            else if (Start->Apartment == DQTAT_COM_STA)
                Status = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            else
                Status = E_UNEXPECTED;
            MustSucceed(Status);

            rt::ComPtr<Controller> Made;
            MustSucceed(Controller::Create(SingleThreaded, Made));
            Made->AddRef();
            Start->Made = Made.Get();
            rt::ComPtr<Queue> Owned(Made->Owned());

            /* The creator returns once the loop runs its first item; Start is gone after that */
            Owned->RunDedicated(&Start->Ready);

            if (SingleThreaded)
                RoUninitialize();
            else
                CoUninitialize();
            return 0;
        }

        HRESULT
        CreateDedicated(
            _In_ DISPATCHERQUEUE_THREAD_APARTMENTTYPE Apartment,
            _Outptr_ ws::IDispatcherQueueController **Result)
        {
            if (Apartment != DQTAT_COM_ASTA && Apartment != DQTAT_COM_STA)
                return E_INVALIDARG;

            DedicatedStart Start = {};
            Start.Apartment = Apartment;
            Start.Ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!Start.Ready)
                FailFast(HRESULT_FROM_WIN32(GetLastError()));
            HANDLE Thread = CreateThread(nullptr, 0, DedicatedThread, &Start, 0, nullptr);
            if (!Thread)
                FailFast(HRESULT_FROM_WIN32(GetLastError()));

            HANDLE Waits[2] = { Start.Ready, Thread };
            const DWORD Woke = WaitForMultipleObjects(ARRAYSIZE(Waits), Waits, FALSE, INFINITE);
            if (Woke == WAIT_OBJECT_0 + 1)
                FailFast(E_UNEXPECTED);
            else if (Woke != WAIT_OBJECT_0)
                FailFast(HRESULT_FROM_WIN32(GetLastError()));

            if (!CloseHandle(Start.Ready) || !CloseHandle(Thread))
                FailFast(HRESULT_FROM_WIN32(GetLastError()));

            /* The reference the thread left in Start goes to the caller */
            *Result = Start.Made;
            return S_OK;
        }

        HRESULT
        CreateForCurrentThread(
            _Outptr_ ws::IDispatcherQueueController **Result)
        {
            *Result = nullptr;
            if (Queue::ForCurrentThread())
                return Originate(RPC_E_WRONG_THREAD, L"DispatcherQueueController is already created on this thread.");

            rt::ComPtr<Controller> Made;
            MustSucceed(Controller::Create(false, Made));
            *Result = Made.Detach();
            return S_OK;
        }

        /* Activation factories */

        class QueueStatics final : public rt::ActivationFactory<QueueStatics, ws::IDispatcherQueueStatics>
        {
        public:
            static const wchar_t *ClassName() { return L"Windows.System.DispatcherQueue"; }

            /* A thread without a queue gets S_OK and null */
            STDMETHODIMP
            GetForCurrentThread(
                _Outptr_result_maybenull_ ws::IDispatcherQueue **Result) override
            {
                if (!Result)
                    return Originate(E_POINTER, L"Out parameter (DispatcherQueue) is null");
                *Result = Queue::ForCurrentThread().Detach();
                return S_OK;
            }
        };

        class ControllerStatics final : public rt::ActivationFactory<ControllerStatics, ws::IDispatcherQueueControllerStatics>
        {
        public:
            static const wchar_t *ClassName() { return L"Windows.System.DispatcherQueueController"; }

            STDMETHODIMP
            CreateOnDedicatedThread(
                _Outptr_ ws::IDispatcherQueueController **Result) override
            {
                if (!Result)
                    return Originate(E_POINTER, L"Out parameter (DispatcherQueueController) is null.");
                MustSucceed(CreateDedicated(DQTAT_COM_ASTA, Result));
                return S_OK;
            }
        };

        HRESULT
        CreateQueueFactory(
            _Outptr_ IActivationFactory **Factory) noexcept
        {
            return rt::CreateFactory<QueueStatics>(Factory);
        }

        HRESULT
        CreateControllerFactory(
            _Outptr_ IActivationFactory **Factory) noexcept
        {
            return rt::CreateFactory<ControllerStatics>(Factory);
        }

        const rt::ClassEntry QueueClasses[] = {
            { L"Windows.System.DispatcherQueue", CreateQueueFactory },
            { L"Windows.System.DispatcherQueueController", CreateControllerFactory },
        };
    }
}

extern "C"
HRESULT
WINAPI
CreateDispatcherQueueController(
    _In_ DispatcherQueueOptions Options,
    _Outptr_ ABI::Windows::System::IDispatcherQueueController **Controller)
{
    if (!Controller)
        return cm::Originate(E_POINTER, L"Out parameter (DispatcherQueueController) is null.");
    if (Options.dwSize != sizeof(Options))
        return cm::Originate(E_INVALIDARG, L"options dwSize should match the size of the struct.");

    HRESULT Status;
    switch (Options.threadType)
    {
        case DQTYPE_THREAD_DEDICATED:
            Status = cm::CreateDedicated(Options.apartmentType, Controller);
            break;
        case DQTYPE_THREAD_CURRENT:
            Status = cm::CreateForCurrentThread(Controller);
            break;
        default:
            return cm::Originate(E_INVALIDARG, L"Invalid options threadType.");
    }
    return FAILED(Status) ? Status : S_OK;
}

/* Returns the thread's queue, making one without a controller if it has none */
extern "C"
HRESULT
WINAPI
CreateDispatcherQueueForCurrentThread(
    _Outptr_ ABI::Windows::System::IDispatcherQueue **Result)
{
    if (!Result)
        cm::FailFast(E_POINTER);
    *Result = nullptr;

    rt::ComPtr<cm::Queue> Found = cm::Queue::ForCurrentThread();
    if (!Found)
    {
        Found = rt::Make<cm::Queue>();
        if (!Found)
            cm::FailFast(E_OUTOFMEMORY);
        cm::MustSucceed(Found->Attach(false, nullptr));
    }
    *Result = Found.Detach();
    return S_OK;
}

extern "C"
HRESULT
WINAPI
GetDispatcherQueueForCurrentThread(
    _Outptr_result_maybenull_ void **Result)
{
    if (!Result)
        return E_POINTER;
    *Result = static_cast<ABI::Windows::System::IDispatcherQueue *>(cm::Queue::ForCurrentThread().Detach());
    return S_OK;
}

void
DqProcessAttach(
    _In_ HINSTANCE Instance)
{
    UNREFERENCED_PARAMETER(Instance);
}

extern "C"
HRESULT
WINAPI
DllGetActivationFactory(
    _In_ HSTRING ClassId,
    _Outptr_ IActivationFactory **Factory)
{
    return rt::GetActivationFactory(cm::QueueClasses, ClassId, Factory);
}

extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    return rt::CanUnloadNow();
}
