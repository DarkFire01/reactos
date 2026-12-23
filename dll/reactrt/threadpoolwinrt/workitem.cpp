/*
 * PROJECT:     ReactOS Thread Pool Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Work items: Windows.System.Threading.ThreadPool and Core.PreallocatedWorkItem
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "threadpoolwinrt.hpp"

namespace
{
    /* Ids handed to work items, shared by the whole process like the async ids of Windows */
    std::atomic<UINT32> NextActionId{ 0 };

    /* Life of an action as IAsyncInfo reports it, with the two states it never shows */
    enum class ActionState : LONG
    {
        Created = -1,
        Started = wf::AsyncStatus_Started,
        Completed = wf::AsyncStatus_Completed,
        Canceled = wf::AsyncStatus_Canceled,
        Error = wf::AsyncStatus_Error,
        Closed = 4
    };

    /* Where the handler is: not yet posted, waiting, running, dropped by Cancel, or let go by Close */
    enum class RunStage : LONG
    {
        Idle,
        Queued,
        Running,
        Dropped,
        Released
    };

    /*
     * The IAsyncAction a work item hands out. The handler runs once on a pool thread, or on a thread of
     * its own for time sliced items; a Cancel that comes before it runs drops it and completes right away.
     */
    class WorkItem final : public rt::Object<WorkItem, wf::IAsyncAction, wf::IAsyncInfo>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return L"Windows.Foundation.IAsyncAction"; }

        WorkItem() noexcept
        {
            InitializeSRWLock(&m_Lock);
        }

        ~WorkItem()
        {
            Shutdown();
        }

        HRESULT
        Initialize(
            _In_opt_ wst::IWorkItemHandler *Handler,
            _In_ wst::WorkItemPriority Priority,
            _In_ wst::WorkItemOptions Options)
        {
            if (Priority < wst::WorkItemPriority_Low || Priority > wst::WorkItemPriority_High || !Handler)
                return E_INVALIDARG;

            m_Id = ++NextActionId;
            if (m_Id == 0)
                return E_INVALIDARG;

            HRESULT Status = m_Handler.Set(Handler);
            if (FAILED(Status))
                return Status;

            m_Priority = Priority;
            m_Options = Options;
            if (Options & wst::WorkItemOptions_TimeSliced)
                return CreateOwnThread();

            TP_CALLBACK_ENVIRON Environment;
            Status = TpwBindPool(Priority, &Environment);
            if (FAILED(Status))
                return Status;
            m_Work = CreateThreadpoolWork(PoolCallback, this, &Environment);
            if (!m_Work)
                return HRESULT_FROM_WIN32(GetLastError());
            return S_OK;
        }

        /* Moves Created to Started and posts the handler */
        HRESULT
        Start()
        {
            if (!MoveTo(ActionState::Started))
            {
                RoOriginateError(E_ILLEGAL_STATE_CHANGE, nullptr);
                return E_ILLEGAL_STATE_CHANGE;
            }

            m_Stage.store(RunStage::Queued);
            AddRef();
            if (m_Options & wst::WorkItemOptions_TimeSliced)
                ResumeThread(m_Thread);
            else
                SubmitThreadpoolWork(m_Work);
            return S_OK;
        }

        /* IAsyncAction */
        STDMETHODIMP
        put_Completed(
            wf::IAsyncActionCompletedHandler *Handler) override
        {
            TpwDelegate<wf::IAsyncActionCompletedHandler> Kept;

            HRESULT Status = UsableForDelegates();
            if (FAILED(Status))
                return Status;
            Status = Kept.Set(Handler);
            if (FAILED(Status))
                return Status;

            AcquireSRWLockExclusive(&m_Lock);
            const bool Taken = m_Assigned;
            if (!Taken)
            {
                Kept.MoveTo(m_Completed);
                m_Assigned = true;
            }
            ReleaseSRWLockExclusive(&m_Lock);

            if (Taken)
            {
                RoOriginateError(E_ILLEGAL_DELEGATE_ASSIGNMENT, nullptr);
                return E_ILLEGAL_DELEGATE_ASSIGNMENT;
            }

            /* Work that already ended reports to the handler right away */
            const ActionState Current = State();
            if (Current != ActionState::Created && Current != ActionState::Started)
                FireCompletion();
            return S_OK;
        }

        STDMETHODIMP
        get_Completed(
            wf::IAsyncActionCompletedHandler **Handler) override
        {
            if (!Handler)
                return E_POINTER;
            *Handler = nullptr;

            HRESULT Status = UsableForDelegates();
            if (FAILED(Status))
                return Status;
            AcquireSRWLockExclusive(&m_Lock);
            Status = m_Completed.Get(Handler);
            ReleaseSRWLockExclusive(&m_Lock);
            return Status;
        }

        STDMETHODIMP
        GetResults() override
        {
            const ActionState Current = State();

            if (Current == ActionState::Error)
                return StoredError();
            if (Current == ActionState::Completed)
                return S_OK;
            RoOriginateError(E_ILLEGAL_METHOD_CALL, nullptr);
            return E_ILLEGAL_METHOD_CALL;
        }

        /* IAsyncInfo */
        STDMETHODIMP
        get_Id(
            UINT32 *Id) override
        {
            if (!Id)
                return E_POINTER;
            *Id = m_Id;
            return UsableForInfo();
        }

        STDMETHODIMP
        get_Status(
            wf::AsyncStatus *Status) override
        {
            if (!Status)
                return E_POINTER;
            *Status = static_cast<wf::AsyncStatus>(State());
            return UsableForInfo();
        }

        STDMETHODIMP
        get_ErrorCode(
            HRESULT *Error) override
        {
            if (!Error)
                return E_POINTER;

            const HRESULT Status = UsableForInfo();
            *Error = SUCCEEDED(Status) ? (State() == ActionState::Error ? StoredError() : S_OK) : Status;
            return Status;
        }

        STDMETHODIMP
        Cancel() override
        {
            if (!MoveTo(ActionState::Canceled))
                return S_OK;

            /* Handler not picked up yet: drop it and complete now, the pool callback finds nothing to run */
            RunStage Expected = RunStage::Queued;
            if (m_Stage.compare_exchange_strong(Expected, RunStage::Dropped))
            {
                m_Handler.Reset();
                FireCompletion();
            }
            return S_OK;
        }

        STDMETHODIMP
        Close() override
        {
            if (MoveTo(ActionState::Closed))
            {
                Shutdown();
                return S_OK;
            }
            if (State() == ActionState::Closed)
                return S_OK;
            RoOriginateError(E_ILLEGAL_STATE_CHANGE, nullptr);
            return E_ILLEGAL_STATE_CHANGE;
        }

    private:
        static VOID
        CALLBACK
        PoolCallback(
            _Inout_ PTP_CALLBACK_INSTANCE Instance,
            _Inout_opt_ PVOID Context,
            _Inout_ PTP_WORK Work)
        {
            WorkItem *Self = static_cast<WorkItem *>(Context);

            UNREFERENCED_PARAMETER(Instance);
            UNREFERENCED_PARAMETER(Work);

            TpwEnterPool(Self->m_Priority);
            Self->Run();
            Self->Release();
        }

        /* Time sliced items get a thread of their own in the multithreaded apartment */
        static DWORD
        WINAPI
        ThreadMain(
            _In_ LPVOID Context)
        {
            WorkItem *Self = static_cast<WorkItem *>(Context);
            const HRESULT Joined = RoInitialize(RO_INIT_MULTITHREADED);

            Self->Run();
            Self->Release();
            if (SUCCEEDED(Joined))
                RoUninitialize();
            return 0;
        }

        HRESULT
        CreateOwnThread()
        {
            HANDLE Thread = CreateThread(nullptr, 0, ThreadMain, this, CREATE_SUSPENDED, nullptr);
            if (!Thread)
                return HRESULT_FROM_WIN32(GetLastError());

            int Priority = THREAD_PRIORITY_NORMAL;
            if (m_Priority == wst::WorkItemPriority_Low)
                Priority = THREAD_PRIORITY_LOWEST;
            else if (m_Priority == wst::WorkItemPriority_High)
                Priority = THREAD_PRIORITY_HIGHEST;

            if (!SetThreadPriority(Thread, Priority))
            {
                const HRESULT Status = HRESULT_FROM_WIN32(GetLastError());
                TerminateThread(Thread, 0);
                CloseHandle(Thread);
                return Status;
            }
            m_Thread = Thread;
            return S_OK;
        }

        /* Runs the handler unless Cancel or Close got to it first, then reports how it went */
        void
        Run()
        {
            RunStage Expected = RunStage::Queued;
            if (!m_Stage.compare_exchange_strong(Expected, RunStage::Running))
                return;

            TpwDelegate<wst::IWorkItemHandler> Taken;
            rt::ComPtr<wst::IWorkItemHandler> Handler;
            m_Handler.MoveTo(Taken);
            HRESULT Status = Taken.Get(Handler.Put());
            if (SUCCEEDED(Status))
                Status = Handler->Invoke(static_cast<wf::IAsyncAction *>(this));
            Handler.Reset();
            Taken.Reset();

            if (FAILED(Status))
                FailWith(Status);
            else
                MoveTo(ActionState::Completed);
            FireCompletion();
        }

        /* Calls the completed handler at most once, with the state as it stood when called */
        void
        FireCompletion()
        {
            const ActionState Current = State();
            TpwDelegate<wf::IAsyncActionCompletedHandler> Taken;

            AcquireSRWLockExclusive(&m_Lock);
            m_Completed.MoveTo(Taken);
            ReleaseSRWLockExclusive(&m_Lock);
            if (Taken.Empty())
                return;

            rt::ComPtr<wf::IAsyncActionCompletedHandler> Handler;
            if (SUCCEEDED(Taken.Get(Handler.Put())) && Handler)
                Handler->Invoke(static_cast<wf::IAsyncAction *>(this), static_cast<wf::AsyncStatus>(Current));
        }

        /* Only the first error is kept; it is shown once the action has moved to Error */
        void
        FailWith(
            _In_ HRESULT Error)
        {
            HRESULT Expected = S_OK;
            if (!m_Error.compare_exchange_strong(Expected, Error))
                return;
            GetRestrictedErrorInfo(m_ErrorInfo.Put());
            MoveTo(ActionState::Error);
        }

        HRESULT
        StoredError()
        {
            if (m_ErrorInfo)
                SetRestrictedErrorInfo(m_ErrorInfo.Get());
            return m_Error.load();
        }

        ActionState State() const { return m_State.load(); }

        /* The transitions IAsyncInfo allows; Closed may follow any end state, itself included */
        bool
        MoveTo(
            _In_ ActionState Target)
        {
            ActionState Current = State();

            switch (Target)
            {
                case ActionState::Started:
                    if (Current != ActionState::Created)
                        return false;
                    break;
                case ActionState::Completed:
                case ActionState::Canceled:
                case ActionState::Error:
                    if (Current != ActionState::Started)
                        return false;
                    break;
                case ActionState::Closed:
                    if (Current == ActionState::Created || Current == ActionState::Started)
                        return false;
                    break;
                default:
                    return false;
            }
            return m_State.compare_exchange_strong(Current, Target);
        }

        HRESULT
        UsableForDelegates()
        {
            if (State() != ActionState::Closed)
                return S_OK;
            RoOriginateError(E_ILLEGAL_METHOD_CALL, nullptr);
            return E_ILLEGAL_METHOD_CALL;
        }

        HRESULT
        UsableForInfo()
        {
            const ActionState Current = State();

            if (Current == ActionState::Closed)
            {
                RoOriginateError(E_ILLEGAL_METHOD_CALL, nullptr);
                return E_ILLEGAL_METHOD_CALL;
            }
            if (Current == ActionState::Created)
                return E_ASYNC_OPERATION_NOT_STARTED;
            return S_OK;
        }

        /* Frees the thread or pool work and, when the handler never ran, both delegates */
        void
        Shutdown()
        {
            const RunStage Previous = m_Stage.exchange(RunStage::Released);
            if (Previous == RunStage::Released)
                return;

            if (m_Thread)
            {
                /* A thread never resumed has not touched the item */
                if (Previous == RunStage::Idle)
                    TerminateThread(m_Thread, 0);
                CloseHandle(m_Thread);
                m_Thread = nullptr;
            }
            if (m_Work)
            {
                CloseThreadpoolWork(m_Work);
                m_Work = nullptr;
            }

            if (Previous == RunStage::Idle || Previous == RunStage::Queued)
            {
                m_Handler.Reset();
                AcquireSRWLockExclusive(&m_Lock);
                m_Completed.Reset();
                ReleaseSRWLockExclusive(&m_Lock);
            }
        }

        std::atomic<ActionState> m_State{ ActionState::Created };
        std::atomic<RunStage> m_Stage{ RunStage::Idle };
        std::atomic<HRESULT> m_Error{ S_OK };
        rt::ComPtr<IRestrictedErrorInfo> m_ErrorInfo;
        UINT32 m_Id = 0;
        wst::WorkItemPriority m_Priority = wst::WorkItemPriority_Normal;
        wst::WorkItemOptions m_Options = wst::WorkItemOptions_None;
        TpwDelegate<wst::IWorkItemHandler> m_Handler;
        SRWLOCK m_Lock;
        TpwDelegate<wf::IAsyncActionCompletedHandler> m_Completed;
        bool m_Assigned = false;
        PTP_WORK m_Work = nullptr;
        HANDLE m_Thread = nullptr;
    };

    class ThreadPoolFactory final : public rt::ActivationFactory<ThreadPoolFactory, wst::IThreadPoolStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.System.Threading.ThreadPool"; }

        STDMETHODIMP
        RunAsync(
            wst::IWorkItemHandler *Handler,
            wf::IAsyncAction **Operation) override
        {
            return TpwCreateWorkItem(Handler, wst::WorkItemPriority_Normal, wst::WorkItemOptions_None, TRUE, Operation);
        }

        STDMETHODIMP
        RunWithPriorityAsync(
            wst::IWorkItemHandler *Handler,
            wst::WorkItemPriority Priority,
            wf::IAsyncAction **Operation) override
        {
            return TpwCreateWorkItem(Handler, Priority, wst::WorkItemOptions_None, TRUE, Operation);
        }

        STDMETHODIMP
        RunWithPriorityAndOptionsAsync(
            wst::IWorkItemHandler *Handler,
            wst::WorkItemPriority Priority,
            wst::WorkItemOptions Options,
            wf::IAsyncAction **Operation) override
        {
            return TpwCreateWorkItem(Handler, Priority, Options, TRUE, Operation);
        }
    };

    /* A work item made up front so that running it later cannot fail for want of resources */
    class PreallocatedWorkItem final : public rt::Object<PreallocatedWorkItem, wst::Core::IPreallocatedWorkItem>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return L"Windows.System.Threading.Core.PreallocatedWorkItem"; }

        HRESULT
        Initialize(
            _In_opt_ wst::IWorkItemHandler *Handler,
            _In_ wst::WorkItemPriority Priority,
            _In_ wst::WorkItemOptions Options)
        {
            return TpwCreateWorkItem(Handler, Priority, Options, FALSE, m_Action.Put());
        }

        /* Runs only once; the item gives its action away to the caller */
        STDMETHODIMP
        RunAsync(
            wf::IAsyncAction **Operation) override
        {
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (m_Used.exchange(true))
                return E_ILLEGAL_METHOD_CALL;

            rt::ComPtr<wf::IAsyncAction> Action = std::move(m_Action);
            m_Action.Reset();
            TpwStartWorkItem(Action.Get());
            *Operation = Action.Detach();
            return S_OK;
        }

    private:
        std::atomic<bool> m_Used{ false };
        rt::ComPtr<wf::IAsyncAction> m_Action;
    };

    class PreallocatedFactory final : public rt::ActivationFactory<PreallocatedFactory, wst::Core::IPreallocatedWorkItemFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.System.Threading.Core.PreallocatedWorkItem"; }

        STDMETHODIMP
        CreateWorkItem(
            wst::IWorkItemHandler *Handler,
            wst::Core::IPreallocatedWorkItem **WorkItem) override
        {
            return Make(Handler, wst::WorkItemPriority_Normal, wst::WorkItemOptions_None, WorkItem);
        }

        STDMETHODIMP
        CreateWorkItemWithPriority(
            wst::IWorkItemHandler *Handler,
            wst::WorkItemPriority Priority,
            wst::Core::IPreallocatedWorkItem **WorkItem) override
        {
            return Make(Handler, Priority, wst::WorkItemOptions_None, WorkItem);
        }

        STDMETHODIMP
        CreateWorkItemWithPriorityAndOptions(
            wst::IWorkItemHandler *Handler,
            wst::WorkItemPriority Priority,
            wst::WorkItemOptions Options,
            wst::Core::IPreallocatedWorkItem **WorkItem) override
        {
            return Make(Handler, Priority, Options, WorkItem);
        }

    private:
        static HRESULT
        Make(
            _In_opt_ wst::IWorkItemHandler *Handler,
            _In_ wst::WorkItemPriority Priority,
            _In_ wst::WorkItemOptions Options,
            _Outptr_ wst::Core::IPreallocatedWorkItem **WorkItem)
        {
            if (!WorkItem)
                return E_POINTER;
            *WorkItem = nullptr;

            rt::ComPtr<PreallocatedWorkItem> Item = rt::Make<PreallocatedWorkItem>();
            if (!Item)
                return E_OUTOFMEMORY;
            const HRESULT Status = Item->Initialize(Handler, Priority, Options);
            if (FAILED(Status))
                return Status;
            *WorkItem = Item.Detach();
            return S_OK;
        }
    };
}

HRESULT
TpwCreateWorkItem(
    _In_opt_ wst::IWorkItemHandler *Handler,
    _In_ wst::WorkItemPriority Priority,
    _In_ wst::WorkItemOptions Options,
    _In_ BOOLEAN Start,
    _Outptr_ wf::IAsyncAction **Action)
{
    if (!Action)
        return E_POINTER;
    *Action = nullptr;

    rt::ComPtr<WorkItem> Item = rt::Make<WorkItem>();
    if (!Item)
        return E_OUTOFMEMORY;

    HRESULT Status = Item->Initialize(Handler, Priority, Options);
    if (SUCCEEDED(Status) && Start)
        Status = Item->Start();
    if (FAILED(Status))
        return Status;
    *Action = Item.Detach();
    return S_OK;
}

HRESULT
TpwStartWorkItem(
    _In_ wf::IAsyncAction *Action)
{
    return static_cast<WorkItem *>(Action)->Start();
}

HRESULT
TpwCreateThreadPoolFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<ThreadPoolFactory>(Factory);
}

HRESULT
TpwCreatePreallocatedFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<PreallocatedFactory>(Factory);
}
