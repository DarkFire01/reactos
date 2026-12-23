/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.Core.CoreDispatcher on the Win32 message queue of its thread
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"
#include <rt/async.hpp>

/* The message dispatcher hook and core async interfaces of combase and Windows.UI, listed by GetIids only */
const IID IID_CwDispatcherMessageHook = { 0xf5f84c8f, 0xcfd0, 0x4cd6, { 0xb6, 0x6b, 0xc5, 0xd2, 0x6f, 0xf1, 0x68, 0x9d } };
const IID IID_CwCoreAsyncInfo = { 0xa5122520, 0xcdcf, 0x4732, { 0xaa, 0x55, 0x2b, 0x72, 0xec, 0xa3, 0x87, 0x5c } };

template <>
struct rt::InterfaceName<wf::IAsyncAction>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncAction";
};

template <>
struct rt::InterfaceName<wf::IAsyncOperation<bool>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation<bool>";
};

/* Messages that count as input when deciding whether an item may run before them */
#define CW_QS_INPUT_MESSAGES 0x1C07

namespace
{
    DWORD DispatcherSlot = TLS_OUT_OF_INDEXES;
    INIT_ONCE DispatcherSlotOnce = INIT_ONCE_STATIC_INIT;

    BOOL
    CALLBACK
    AllocateSlot(
        _Inout_ PINIT_ONCE Once,
        _Inout_opt_ PVOID Parameter,
        _Outptr_opt_result_maybenull_ PVOID *Context)
    {
        UNREFERENCED_PARAMETER(Once);
        UNREFERENCED_PARAMETER(Parameter);
        UNREFERENCED_PARAMETER(Context);

        DispatcherSlot = TlsAlloc();
        return DispatcherSlot != TLS_OUT_OF_INDEXES;
    }

    /* The part of a dispatcher's async object the queue drives */
    class QueuedWork
    {
    public:
        virtual ~QueuedWork() = default;

        /* False when the work was canceled before its turn */
        virtual bool Begin() noexcept = 0;
        virtual void End(HRESULT Result) noexcept = 0;
        virtual void Finish(bool Value) noexcept = 0;
        virtual void Fire() noexcept = 0;
        virtual IUnknown *Unknown() noexcept = 0;
    };

    enum class WorkState
    {
        Queued,
        Running,
        Completed,
        Canceled,
        Error,
        Closed
    };

    template <class Interface>
    struct WorkTraits;

    template <>
    struct WorkTraits<wf::IAsyncAction>
    {
        using Handler = wf::IAsyncActionCompletedHandler;
    };

    template <>
    struct WorkTraits<wf::IAsyncOperation<bool>>
    {
        using Handler = wf::IAsyncOperationCompletedHandler<bool>;
    };

    /* GetResults of each shape, which the work object answers through Results */
    template <class Interface, class Derived>
    struct WorkResults;

    template <class Derived>
    struct WorkResults<wf::IAsyncAction, Derived> : wf::IAsyncAction
    {
        using RtInterface = wf::IAsyncAction;

        STDMETHODIMP
        GetResults() override
        {
            return static_cast<Derived *>(this)->Results(nullptr);
        }
    };

    template <class Derived>
    struct WorkResults<wf::IAsyncOperation<bool>, Derived> : wf::IAsyncOperation<bool>
    {
        using RtInterface = wf::IAsyncOperation<bool>;

        STDMETHODIMP
        GetResults(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            return static_cast<Derived *>(this)->Results(Value);
        }
    };

    /*
     * What RunAsync and TryRunAsync hand out. Cancel before the item's turn keeps it from running, the
     * completed handler fires once on the dispatcher thread, and Close is refused while it is pending.
     */
    template <class Interface>
    class DispatcherWork final : public rt::Object<DispatcherWork<Interface>, WorkResults<Interface, DispatcherWork<Interface>>, wf::IAsyncInfo>,
                                 public QueuedWork
    {
        using Handler = typename WorkTraits<Interface>::Handler;

    public:
        static const wchar_t *ClassName() { return rt::InterfaceName<Interface>::Value; }

        static std::span<const IID>
        IidList() noexcept
        {
            static const IID List[] = { IID_CwCoreAsyncInfo, __uuidof(IWeakReferenceSource), __uuidof(Interface), __uuidof(wf::IAsyncInfo) };
            return List;
        }

        explicit DispatcherWork(
            UINT32 Id) noexcept : m_Id(Id)
        {
        }

        IUnknown *Unknown() noexcept override { return this->Identity(); }

        bool
        Begin() noexcept override
        {
            std::scoped_lock Lock(m_Lock);
            if (m_State != WorkState::Queued)
                return false;
            m_State = WorkState::Running;
            return true;
        }

        void
        End(
            HRESULT Result) noexcept override
        {
            std::scoped_lock Lock(m_Lock);
            if (m_State != WorkState::Running && m_State != WorkState::Queued)
                return;
            if (FAILED(Result))
            {
                m_State = WorkState::Error;
                m_Error = Result;
            }
            else
            {
                m_State = WorkState::Completed;
            }
        }

        void
        Finish(
            bool Value) noexcept override
        {
            std::scoped_lock Lock(m_Lock);
            m_Value = Value;
        }

        /* Calls the completed handler once the work reached an end state */
        void
        Fire() noexcept override
        {
            rt::ComPtr<Handler> Callback;
            wf::AsyncStatus Status;
            {
                std::scoped_lock Lock(m_Lock);
                if (m_Fired || !m_Handler || !IsDone())
                    return;
                m_Fired = true;
                Callback = m_Handler;
                Status = PublicStatus();
            }
            Callback->Invoke(this, Status);
        }

        STDMETHODIMP
        put_Completed(
            Handler *Callback) override
        {
            {
                std::scoped_lock Lock(m_Lock);
                if (m_State == WorkState::Closed)
                    return E_ILLEGAL_METHOD_CALL;
                if (m_Assigned)
                    return E_ILLEGAL_DELEGATE_ASSIGNMENT;
                m_Assigned = true;
                m_Handler = Callback;
            }
            Fire();
            return S_OK;
        }

        STDMETHODIMP
        get_Completed(
            Handler **Callback) override
        {
            if (!Callback)
                return E_POINTER;
            *Callback = nullptr;
            std::scoped_lock Lock(m_Lock);
            if (m_State == WorkState::Closed)
                return E_ILLEGAL_METHOD_CALL;
            return m_Handler.CopyTo(Callback);
        }

        STDMETHODIMP
        get_Id(
            UINT32 *Id) override
        {
            if (!Id)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            if (m_State == WorkState::Closed)
                return E_ILLEGAL_METHOD_CALL;
            *Id = m_Id;
            return S_OK;
        }

        STDMETHODIMP
        get_Status(
            wf::AsyncStatus *Status) override
        {
            if (!Status)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            if (m_State == WorkState::Closed)
                return E_ILLEGAL_METHOD_CALL;
            *Status = PublicStatus();
            return S_OK;
        }

        STDMETHODIMP
        get_ErrorCode(
            HRESULT *Error) override
        {
            if (!Error)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            if (m_State == WorkState::Closed)
                return E_ILLEGAL_METHOD_CALL;
            *Error = m_State == WorkState::Error ? m_Error : S_OK;
            return S_OK;
        }

        STDMETHODIMP
        Cancel() override
        {
            std::scoped_lock Lock(m_Lock);
            if (m_State == WorkState::Closed)
                return E_ILLEGAL_METHOD_CALL;
            if (m_State == WorkState::Queued)
                m_State = WorkState::Canceled;
            return S_OK;
        }

        STDMETHODIMP
        Close() override
        {
            std::scoped_lock Lock(m_Lock);
            if (m_State == WorkState::Queued || m_State == WorkState::Running)
                return E_ILLEGAL_STATE_CHANGE;
            m_State = WorkState::Closed;
            m_Handler.Reset();
            return S_OK;
        }

        HRESULT
        Results(
            _Out_opt_ boolean *Value) noexcept
        {
            std::scoped_lock Lock(m_Lock);
            if (Value)
                *Value = FALSE;
            const HRESULT Status = ResultStatus();
            if (SUCCEEDED(Status) && Value)
                *Value = m_Value;
            return Status;
        }

    private:
        bool IsDone() const noexcept { return m_State == WorkState::Completed || m_State == WorkState::Canceled || m_State == WorkState::Error; }

        wf::AsyncStatus
        PublicStatus() const noexcept
        {
            switch (m_State)
            {
                case WorkState::Completed:
                    return wf::AsyncStatus_Completed;
                case WorkState::Canceled:
                    return wf::AsyncStatus_Canceled;
                case WorkState::Error:
                    return wf::AsyncStatus_Error;
                default:
                    return wf::AsyncStatus_Started;
            }
        }

        HRESULT
        ResultStatus() const noexcept
        {
            if (m_State == WorkState::Completed)
                return S_OK;
            if (m_State == WorkState::Error)
                return m_Error;
            return E_ILLEGAL_METHOD_CALL;
        }

        std::mutex m_Lock;
        const UINT32 m_Id;
        WorkState m_State = WorkState::Queued;
        HRESULT m_Error = S_OK;
        bool m_Value = false;
        bool m_Assigned = false;
        bool m_Fired = false;
        rt::ComPtr<Handler> m_Handler;
    };

    /* An item waiting for its turn */
    struct DispatcherItem
    {
        UINT32 Id = 0;
        INT32 Priority = wuc::CoreDispatcherPriority_Normal;
        DWORD Queued = 0;
        rt::ComPtr<wuc::IDispatchedHandler> Callback;
        rt::ComPtr<wuc::IIdleDispatchedHandler> IdleCallback;
        rt::ComPtr<IUnknown> Keep;
        QueuedWork *Work = nullptr;
    };

    using AcceleratorHandler = wf::ITypedEventHandler<wuc::CoreDispatcher *, wuc::AcceleratorKeyEventArgs *>;

    /* CoreMessaging's DispatcherQueueOptions */
    enum QUEUE_THREAD_KIND
    {
        QueueOnCurrentThread = 2
    };

    enum QUEUE_APARTMENT
    {
        QueueNoApartment = 0
    };

    typedef struct _QUEUE_OPTIONS
    {
        DWORD Size;
        QUEUE_THREAD_KIND ThreadKind;
        QUEUE_APARTMENT Apartment;
    } QUEUE_OPTIONS;

    typedef HRESULT (WINAPI *PFN_GET_THREAD_QUEUE)(ws::IDispatcherQueue **Queue);
    typedef HRESULT (WINAPI *PFN_MAKE_QUEUE_CONTROLLER)(QUEUE_OPTIONS Options, ws::IDispatcherQueueController **Controller);

    /* Leaves the failure of a dispatched callback as the thread's error info; the work object reports it too */
    void
    RecordFailure(
        _In_ HRESULT Error) noexcept
    {
        RoOriginateError(Error, nullptr);
    }
}

class CoreDispatcher final : public rt::Object<CoreDispatcher, wuc::ICoreDispatcher, wuc::ICoreDispatcherWithTaskPriority, wuc::ICoreDispatcher2, wuc::ICoreAcceleratorKeys>
{
public:
    static const wchar_t *ClassName() { return L"Windows.UI.Core.CoreDispatcher"; }

    static std::span<const IID>
    IidList() noexcept
    {
        static const IID List[] = { __uuidof(wuc::ICoreDispatcher), __uuidof(IWeakReferenceSource), __uuidof(wuc::ICoreDispatcherWithTaskPriority),
                                    __uuidof(wuc::ICoreDispatcher2), __uuidof(wuc::ICoreAcceleratorKeys), IID_CwDispatcherMessageHook };
        return List;
    }

    CoreDispatcher() noexcept : m_ThreadId(GetCurrentThreadId()), m_Wake(CreateEventW(nullptr, FALSE, FALSE, nullptr))
    {
    }

    ~CoreDispatcher()
    {
        if (m_Wake)
            CloseHandle(m_Wake);
    }

    bool OnThread() const noexcept { return GetCurrentThreadId() == m_ThreadId; }

    /* Takes the thread's DispatcherQueue, or makes one with a controller of its own */
    void
    AttachQueue() noexcept
    {
        const HMODULE Messaging = LoadLibraryW(L"CoreMessaging.dll");
        if (!Messaging)
            return;

        auto GetQueue = (PFN_GET_THREAD_QUEUE)GetProcAddress(Messaging, "GetDispatcherQueueForCurrentThread");
        auto MakeController = (PFN_MAKE_QUEUE_CONTROLLER)GetProcAddress(Messaging, "CreateDispatcherQueueController");
        if (GetQueue && SUCCEEDED(GetQueue(m_Queue.Put())) && m_Queue)
            return;
        if (!MakeController)
            return;

        const QUEUE_OPTIONS Options = { sizeof(Options), QueueOnCurrentThread, QueueNoApartment };
        if (SUCCEEDED(MakeController(Options, m_QueueController.Put())))
            m_QueueController->get_DispatcherQueue(m_Queue.Put());
    }

    HRESULT
    GetQueue(
        _Outptr_result_maybenull_ ws::IDispatcherQueue **Queue) noexcept
    {
        return m_Queue.CopyTo(Queue);
    }

    void SetWindowPolicy() noexcept { m_WindowPolicy = true; }

    /* Accepts no more work and lets a ProcessEvents loop return */
    void
    Terminate() noexcept
    {
        if (m_Terminated.exchange(true))
            return;
        PostQuit();
    }

    BOOL
    DispatchAccelerator(
        _In_ const MSG &Message)
    {
        rt::ComPtr<wuc::IAcceleratorKeyEventArgs> Args;
        if (m_Accelerators.Empty() || FAILED(CwCreateAcceleratorKeyEventArgs(Message, Args.Put())))
            return FALSE;
        m_Accelerators.Invoke(static_cast<wuc::ICoreDispatcher *>(this), Args.Get());
        return CwArgsHandled(Args.Get());
    }

    /* ICoreDispatcher */
    STDMETHODIMP
    get_HasThreadAccess(
        boolean *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = OnThread();
        return S_OK;
    }

    STDMETHODIMP
    ProcessEvents(
        wuc::CoreProcessEventsOption Options) override
    {
        if (!OnThread())
            return Fail(RPC_E_WRONG_THREAD);

        if (InterlockedIncrement(&m_ProcessEventsDepth) > 1)
        {
            InterlockedDecrement(&m_ProcessEventsDepth);
            return Fail(E_UNEXPECTED);
        }

        if (!m_PumpReported)
        {
            CHAR Text[96];

            m_PumpReported = true;
            wsprintfA(Text, "windows.ui: dispatcher of thread %lu processing events, option %d\n", m_ThreadId, Options);
            OutputDebugStringA(Text);
        }

        switch (Options)
        {
            case wuc::CoreProcessEventsOption_ProcessOneIfPresent:
                Pump(false, nullptr, nullptr);
                break;
            case wuc::CoreProcessEventsOption_ProcessAllIfPresent:
                Pump(true, nullptr, nullptr);
                break;
            case wuc::CoreProcessEventsOption_ProcessOneAndAllPending:
            case wuc::CoreProcessEventsOption_ProcessUntilQuit:
                m_Quit = false;
                WaitAndPump(Options == wuc::CoreProcessEventsOption_ProcessOneAndAllPending);
                break;
            default:
                break;
        }

        InterlockedDecrement(&m_ProcessEventsDepth);
        return S_OK;
    }

    STDMETHODIMP
    RunAsync(
        wuc::CoreDispatcherPriority Priority,
        wuc::IDispatchedHandler *Callback,
        wf::IAsyncAction **Action) override
    {
        if (!Action)
            return E_POINTER;
        *Action = nullptr;
        if (Priority < wuc::CoreDispatcherPriority_Low || Priority > wuc::CoreDispatcherPriority_High)
            return Fail(E_INVALIDARG);
        return Queue<wf::IAsyncAction>(Priority, Callback, nullptr, Action);
    }

    STDMETHODIMP
    RunIdleAsync(
        wuc::IIdleDispatchedHandler *Callback,
        wf::IAsyncAction **Action) override
    {
        if (!Action)
            return E_POINTER;
        *Action = nullptr;
        return Queue<wf::IAsyncAction>(wuc::CoreDispatcherPriority_Idle, nullptr, Callback, Action);
    }

    /* ICoreDispatcher2 */
    STDMETHODIMP
    TryRunAsync(
        wuc::CoreDispatcherPriority Priority,
        wuc::IDispatchedHandler *Callback,
        IInspectable **Operation) override
    {
        if (!Operation)
            return E_POINTER;
        *Operation = nullptr;
        if (Priority < wuc::CoreDispatcherPriority_Low || Priority > wuc::CoreDispatcherPriority_High)
            return Fail(E_INVALIDARG);
        return Queue<wf::IAsyncOperation<bool>>(Priority, Callback, nullptr, reinterpret_cast<wf::IAsyncOperation<bool> **>(Operation));
    }

    STDMETHODIMP
    TryRunIdleAsync(
        wuc::IIdleDispatchedHandler *Callback,
        IInspectable **Operation) override
    {
        if (!Operation)
            return E_POINTER;
        *Operation = nullptr;
        return Queue<wf::IAsyncOperation<bool>>(wuc::CoreDispatcherPriority_Idle, nullptr, Callback,
                                                reinterpret_cast<wf::IAsyncOperation<bool> **>(Operation));
    }

    /* ICoreDispatcherWithTaskPriority */
    STDMETHODIMP
    get_CurrentPriority(
        wuc::CoreDispatcherPriority *Value) override
    {
        if (!OnThread())
            return Fail(RPC_E_WRONG_THREAD);
        if (!Value)
            return E_POINTER;
        *Value = (wuc::CoreDispatcherPriority)m_CurrentPriority;
        return S_OK;
    }

    STDMETHODIMP
    put_CurrentPriority(
        wuc::CoreDispatcherPriority Value) override
    {
        if (!OnThread())
            return Fail(RPC_E_WRONG_THREAD);
        if (Value < wuc::CoreDispatcherPriority_Idle || Value > wuc::CoreDispatcherPriority_High)
            return Fail(E_INVALIDARG);
        m_CurrentPriority = Value;
        return S_OK;
    }

    STDMETHODIMP
    ShouldYield(
        boolean *Value) override
    {
        return ShouldYieldToPriority((wuc::CoreDispatcherPriority)m_CurrentPriority, Value);
    }

    /* Work at or above Priority is waiting: a sent message counts as high, any other message as normal */
    STDMETHODIMP
    ShouldYieldToPriority(
        wuc::CoreDispatcherPriority Priority,
        boolean *Value) override
    {
        if (!OnThread())
            return Fail(RPC_E_WRONG_THREAD);
        if (Priority < wuc::CoreDispatcherPriority_Idle || Priority > wuc::CoreDispatcherPriority_High)
            return Fail(E_INVALIDARG);
        if (!Value)
            return E_POINTER;

        INT32 Waiting = wuc::CoreDispatcherPriority_Idle;
        bool Pending = false;
        const DWORD Status = GetQueueStatus(QS_ALLINPUT);
        if (Status)
        {
            Pending = true;
            Waiting = HIWORD(Status) & QS_SENDMESSAGE ? wuc::CoreDispatcherPriority_High : wuc::CoreDispatcherPriority_Normal;
        }
        {
            std::scoped_lock Lock(m_Lock);
            if (!m_Items.empty())
            {
                Pending = true;
                Waiting = std::max(Waiting, m_Items.front().Priority);
            }
        }
        *Value = Pending && Waiting >= Priority;
        return S_OK;
    }

    /* A CoreWindow's dispatcher keeps running until its window closes */
    STDMETHODIMP
    StopProcessEvents() override
    {
        if (!m_WindowPolicy)
            PostQuit();
        return S_OK;
    }

    /* ICoreAcceleratorKeys */
    STDMETHODIMP
    add_AcceleratorKeyActivated(
        AcceleratorHandler *Handler,
        EventRegistrationToken *Token) override
    {
        return m_Accelerators.Add(Handler, Token);
    }

    STDMETHODIMP
    remove_AcceleratorKeyActivated(
        EventRegistrationToken Token) override
    {
        return m_Accelerators.Remove(Token);
    }

private:
    static HRESULT
    Fail(
        _In_ HRESULT Error)
    {
        RoOriginateError(Error, nullptr);
        return Error;
    }

    void
    PostQuit() noexcept
    {
        if (OnThread())
            PostQuitMessage(0);
        else
            PostThreadMessageW(m_ThreadId, WM_QUIT, 0, 0);
    }

    UINT32
    NextId() noexcept
    {
        UINT32 Id = ++m_NextId;
        if (!Id)
            Id = ++m_NextId;
        return Id;
    }

    template <class Interface>
    HRESULT
    Queue(
        _In_ INT32 Priority,
        _In_opt_ wuc::IDispatchedHandler *Callback,
        _In_opt_ wuc::IIdleDispatchedHandler *IdleCallback,
        _Outptr_ Interface **Result)
    {
        IUnknown *Given = Callback ? static_cast<IUnknown *>(Callback) : static_cast<IUnknown *>(IdleCallback);
        rt::ComPtr<IAgileObject> Agile;

        /* Only agile callbacks are accepted, since they run on the dispatcher thread */
        if (!Given || FAILED(Given->QueryInterface(IID_IAgileObject, Agile.PutVoid())))
            return Fail(E_INVALIDARG);

        const UINT32 Id = NextId();
        auto Work = rt::Adopt(new (std::nothrow) DispatcherWork<Interface>(Id));
        if (!Work)
            return E_OUTOFMEMORY;

        /* A shut down dispatcher completes the work at once without running it */
        if (m_Terminated)
        {
            Work->End(S_OK);
            Work->Finish(false);
            *Result = Work.Detach();
            return S_OK;
        }

        rt::ComPtr<ws::IDispatcherQueueHandler> Handler;
        if (m_Queue)
        {
            /* Desktop hosts can pump Win32 messages without calling ProcessEvents. */
            Handler = rt::MakeDelegate<ws::IDispatcherQueueHandler>([Id]() -> HRESULT {
                auto Dispatcher = static_cast<CoreDispatcher *>(TlsGetValue(DispatcherSlot));
                if (Dispatcher)
                    Dispatcher->DispatchPosted(Id);
                return S_OK;
            });
            if (!Handler)
                return E_OUTOFMEMORY;
        }

        DispatcherItem Item;
        Item.Id = Id;
        Item.Priority = Priority;
        Item.Queued = GetTickCount();
        Item.Callback = Callback;
        Item.IdleCallback = IdleCallback;
        Item.Keep = Work->Unknown();
        Item.Work = Work.Get();

        try
        {
            std::scoped_lock Lock(m_Lock);
            auto Where = m_Items.begin();
            while (Where != m_Items.end() && Where->Priority >= Priority)
                ++Where;
            const bool Head = Where == m_Items.begin();
            m_Items.insert(Where, std::move(Item));
            if (Head && Priority == wuc::CoreDispatcherPriority_Normal)
                m_NormalQueued = m_Items.front().Queued;
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }

        SetEvent(m_Wake);
        if (Handler)
        {
            ws::DispatcherQueuePriority Level = ws::DispatcherQueuePriority_Normal;
            if (Priority == wuc::CoreDispatcherPriority_High)
                Level = ws::DispatcherQueuePriority_High;
            else if (Priority < wuc::CoreDispatcherPriority_Normal)
                Level = ws::DispatcherQueuePriority_Low;

            boolean Accepted;
            m_Queue->TryEnqueueWithPriority(Level, Handler.Get(), &Accepted);
        }
        *Result = Work.Detach();
        return S_OK;
    }

    void
    DispatchPosted(
        _In_ UINT32 Id)
    {
        DispatcherItem Item;
        {
            std::scoped_lock Lock(m_Lock);
            auto Where = std::find_if(m_Items.begin(), m_Items.end(),
                                      [Id](const DispatcherItem &Entry) { return Entry.Id == Id; });
            /* ProcessEvents may already have taken this item. */
            if (Where == m_Items.end())
                return;
            Item = std::move(*Where);
            m_Items.erase(Where);
            UpdateNormalTime();
        }

        const INT32 Previous = m_CurrentPriority;
        RunItem(Item);
        m_CurrentPriority = Previous;
    }

    void
    UpdateNormalTime() noexcept
    {
        if (!m_Items.empty() && m_Items.front().Priority == wuc::CoreDispatcherPriority_Normal)
            m_NormalQueued = m_Items.front().Queued;
        else
            m_NormalQueued = 0;
    }

    bool
    HasItems() noexcept
    {
        std::scoped_lock Lock(m_Lock);
        return !m_Items.empty();
    }

    INT32
    HeadPriority() noexcept
    {
        std::scoped_lock Lock(m_Lock);
        return m_Items.empty() ? wuc::CoreDispatcherPriority_Idle : m_Items.front().Priority;
    }

    /* The lowest priority an item needs to run ahead of what is waiting in the message queue */
    INT32
    RunThreshold(
        _In_ DWORD Status) noexcept
    {
        MSG Waiting;

        if (!PeekMessageW(&Waiting, nullptr, 0, 0, PM_NOREMOVE))
            return wuc::CoreDispatcherPriority_Idle;
        if (!(HIWORD(Status) & CW_QS_INPUT_MESSAGES))
            return wuc::CoreDispatcherPriority_Low;

        /* Input older than the first normal item goes first */
        std::scoped_lock Lock(m_Lock);
        if (m_NormalQueued && m_NormalQueued > Waiting.time)
            return wuc::CoreDispatcherPriority_High;
        return wuc::CoreDispatcherPriority_Normal;
    }

    /* Runs items while they outrank the messages waiting; a sent message always goes first */
    void
    RunItems()
    {
        for (;;)
        {
            const DWORD Status = GetQueueStatus(QS_ALLINPUT);
            if (HIWORD(Status) & QS_SENDMESSAGE)
                break;

            const INT32 Threshold = RunThreshold(Status);
            DispatcherItem Item;
            {
                std::scoped_lock Lock(m_Lock);
                if (m_Items.empty() || m_Items.front().Priority < Threshold)
                    break;
                Item = std::move(m_Items.front());
                m_Items.pop_front();
                UpdateNormalTime();
            }
            RunItem(Item);
        }
    }

    void
    RunItem(
        _Inout_ DispatcherItem &Item)
    {
        m_CurrentPriority = Item.Priority;
        if (Item.Work->Begin())
        {
            HRESULT Result;
            if (Item.IdleCallback)
            {
                rt::ComPtr<wuc::IIdleDispatchedHandlerArgs> Args;
                Result = CwCreateIdleDispatchedHandlerArgs(Args.Put());
                if (SUCCEEDED(Result))
                {
                    Result = Item.IdleCallback->Invoke(Args.Get());
                    CwExpireIdleArgs(Args.Get());
                }
            }
            else
            {
                Result = Item.Callback->Invoke();
            }
            Item.Work->Finish(SUCCEEDED(Result));
            Item.Work->End(Result);
            Item.Work->Fire();
            if (FAILED(Result))
                RecordFailure(Result);
            return;
        }
        Item.Work->Fire();
    }

    /*
     * One pass over the queue. All keeps going until nothing is left; otherwise one message is handled
     * with the items around it. Key messages go through AcceleratorKeyActivated first.
     */
    bool
    Pump(
        _In_ bool All,
        _Out_opt_ bool *SawMessage,
        _Out_opt_ bool *RanItems)
    {
        bool Stop = !All;
        bool Saw = false;
        bool Ran = false;
        MSG Message;

        for (;;)
        {
            if (HasItems())
            {
                if (HeadPriority() == wuc::CoreDispatcherPriority_High)
                {
                    m_CurrentPriority = wuc::CoreDispatcherPriority_High;
                    PeekMessageW(&Message, nullptr, 0, 0, PM_NOREMOVE);
                }
                Ran = true;
                RunItems();
            }

            m_CurrentPriority = wuc::CoreDispatcherPriority_High;
            if (HIWORD(GetQueueStatus(QS_SENDMESSAGE)) & QS_SENDMESSAGE)
                Saw = true;

            if (PeekMessageW(&Message, nullptr, 0, 0, PM_REMOVE))
            {
                Saw = true;
                if (Message.message == WM_QUIT)
                {
                    m_Quit = true;
                    Stop = true;
                }
                else
                {
                    m_CurrentPriority = wuc::CoreDispatcherPriority_Normal;
                    BOOL Handled = FALSE;
                    if (Message.message >= WM_KEYFIRST && Message.message <= WM_UNICHAR)
                        Handled = DispatchAccelerator(Message);
                    if (!Handled)
                    {
                        TranslateMessage(&Message);
                        DispatchMessageW(&Message);
                    }
                    if (m_Quit)
                        Stop = true;
                }
                if (HasItems())
                    RunItems();
                if (Stop)
                    break;
                continue;
            }

            if (!HasItems())
            {
                Stop = m_Quit;
                break;
            }
            Ran = true;
            RunItems();
            if (Stop)
                break;
        }

        if (!Saw && !Ran)
            m_CurrentPriority = wuc::CoreDispatcherPriority_Normal;
        if (SawMessage)
            *SawMessage = Saw;
        if (RanItems)
            *RanItems = Ran;
        m_CurrentPriority = wuc::CoreDispatcherPriority_Idle;
        return Stop;
    }

    /* Once returns after one round, waiting first only when the round found nothing to do */
    void
    WaitAndPump(
        _In_ bool Once)
    {
        const bool HadItems = HasItems();

        for (;;)
        {
            bool Saw = false;
            bool Ran = false;
            if (Pump(true, &Saw, &Ran))
                return;

            bool Busy = true;
            if (!Saw)
            {
                if (!Ran)
                    SleepEx(0, TRUE);
                Busy = HadItems;
            }
            if (!Once || !Busy)
                MsgWaitForMultipleObjectsEx(1, &m_Wake, INFINITE, QS_ALLINPUT, MWMO_ALERTABLE | MWMO_INPUTAVAILABLE);
            if (Once)
                return;
        }
    }

    const DWORD m_ThreadId;
    HANDLE m_Wake;
    std::mutex m_Lock;
    std::deque<DispatcherItem> m_Items;
    DWORD m_NormalQueued = 0;
    INT32 m_CurrentPriority = wuc::CoreDispatcherPriority_Normal;
    bool m_Quit = false;
    bool m_WindowPolicy = false;
    bool m_PumpReported = false;
    std::atomic<bool> m_Terminated{ false };
    LONG m_ProcessEventsDepth = 0;
    std::atomic<UINT32> m_NextId{ 0 };
    rt::EventSource<AcceleratorHandler> m_Accelerators{ rt::EventWrap::Direct };
    rt::ComPtr<ws::IDispatcherQueueController> m_QueueController;
    rt::ComPtr<ws::IDispatcherQueue> m_Queue;
};

namespace
{
    /* CoreDispatcher is reached through a window, never activated */
    class CoreDispatcherFactory final : public rt::ActivationFactory<CoreDispatcherFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.CoreDispatcher"; }
    };
}

HRESULT
CwGetThreadDispatcher(
    _Outptr_ wuc::ICoreDispatcher **Dispatcher) noexcept
{
    *Dispatcher = nullptr;
    if (!InitOnceExecuteOnce(&DispatcherSlotOnce, AllocateSlot, nullptr, nullptr))
        return E_OUTOFMEMORY;

    auto Existing = static_cast<CoreDispatcher *>(TlsGetValue(DispatcherSlot));
    if (!Existing)
    {
        Existing = new (std::nothrow) CoreDispatcher();
        if (!Existing)
            return E_OUTOFMEMORY;
        Existing->AttachQueue();

        /* The thread keeps this reference until it ends */
        TlsSetValue(DispatcherSlot, Existing);
    }
    Existing->AddRef();
    *Dispatcher = Existing;
    return S_OK;
}

void
CwThreadDetach(VOID) noexcept
{
    if (DispatcherSlot == TLS_OUT_OF_INDEXES)
        return;
    auto Existing = static_cast<CoreDispatcher *>(TlsGetValue(DispatcherSlot));
    if (!Existing)
        return;
    TlsSetValue(DispatcherSlot, nullptr);
    Existing->Release();
}

CoreDispatcher *
CwDispatcherObject(
    _In_ wuc::ICoreDispatcher *Dispatcher) noexcept
{
    return static_cast<CoreDispatcher *>(Dispatcher);
}

BOOL
CwDispatchAccelerator(
    _In_ CoreDispatcher *Dispatcher,
    _In_ const MSG *Message)
{
    return Dispatcher->DispatchAccelerator(*Message);
}

HRESULT
CwDispatcherQueue(
    _In_ CoreDispatcher *Dispatcher,
    _Outptr_result_maybenull_ ws::IDispatcherQueue **Queue) noexcept
{
    return Dispatcher->GetQueue(Queue);
}

void
CwSetWindowPolicy(
    _In_ CoreDispatcher *Dispatcher) noexcept
{
    Dispatcher->SetWindowPolicy();
}

void
CwTerminateDispatcher(
    _In_ CoreDispatcher *Dispatcher) noexcept
{
    Dispatcher->Terminate();
}

HRESULT
CwCreateCoreDispatcherFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CoreDispatcherFactory>(Factory);
}
