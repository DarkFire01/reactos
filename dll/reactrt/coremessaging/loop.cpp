/*
 * PROJECT:     ReactOS Core Messaging
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Per-thread event loop, dispatcher, timers, waits and dispatch groups
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "cmcore.hpp"

#include <intrin.h>

extern "C"
DECLSPEC_NORETURN
VOID
WINAPI
RaiseFailFastException(
    _In_opt_ PEXCEPTION_RECORD ExceptionRecord,
    _In_opt_ PCONTEXT ContextRecord,
    _In_ DWORD Flags);

namespace cm
{
    namespace
    {
        constexpr ULONG_PTR WakeKey = 0;
        constexpr ULONGLONG MaxFileTime = 2650467743999999999ull;
        const WCHAR AdapterClass[] = L"SystemUserAdapterWindowClass";

        DWORD ContextSlot = TLS_OUT_OF_INDEXES;
        Lock *ProcessGuard;
        Context *FreeContext;
        ATOM AdapterAtom;
        volatile LONG64 TagCounter;

        ULONG
        HighestBit(
            _In_ ULONG Mask)
        {
            unsigned long Index;
            _BitScanReverse(&Index, Mask);
            return Index;
        }

        void
        TicksToFileTime(
            _In_ ULONGLONG Ticks,
            _Out_ FILETIME *Out)
        {
            Out->dwLowDateTime = static_cast<DWORD>(Ticks);
            Out->dwHighDateTime = static_cast<DWORD>(Ticks >> 32);
        }

        ULONGLONG
        FileTimeToTicks(
            _In_ const FILETIME &Value)
        {
            return (static_cast<ULONGLONG>(Value.dwHighDateTime) << 32) | Value.dwLowDateTime;
        }

        /* Levels that run ahead of the thread's window messages */
        constexpr ULONG AheadOfInput = FullMask & ~((1u << LSyncInput) - 1);

        /* The adapter window's message; the word parameter says why it came */
        constexpr UINT AdapterMessage = 0x60;
        constexpr UINT_PTR BackupTimer = 1;
        constexpr UINT BackupIdle = 0x7FFFFFFF;

        enum : WPARAM
        {
            AdapterInputReady = 0,
            AdapterCompletions = 1,
            AdapterPostFailed = 2,
            AdapterHeadFault = 3,
            AdapterNodeFault = 4,
            AdapterDispatch = 5,
            AdapterInputRetry = 6,
            AdapterInputSend = 7,
            AdapterBadContext = 8
        };

        /* How a dispatch reaches the window, least urgent first */
        enum : ULONG
        {
            UserTimer = 1,
            UserInput = 3,
            UserPosted = 4,
            UserSent = 5
        };

        typedef DWORD (WINAPI *NOTIFY_FN)(HWND Window);
        typedef DWORD (WINAPI *QUEUE_STATUS_FN)(UINT Flags);

        /* user32 exports these by ordinal only */
        NOTIFY_FN DispatchNotification;
        QUEUE_STATUS_FN QueueStatusReadonly;
        DWORD HeldSlot = TLS_OUT_OF_INDEXES;

        /* Sent messages run ahead of posted ones, posted ones ahead of input, and timers last */
        ULONG
        UserKindFor(
            _In_ ULONG Level)
        {
            if (Level > LReceiveDeferredNormal)
                return UserSent;
            if (Level > LSyncOutput)
                return UserPosted;
            if (Level > LIdleWait)
                return UserInput;
            return UserTimer;
        }

        /* The most urgent level queued; with nothing queued a dispatch counts as urgent */
        ULONG
        UrgentLevel(
            _In_ ULONG Mask)
        {
            const ULONG Queued = Mask & FullMask;
            return Queued ? HighestBit(Queued) : static_cast<ULONG>(LCompletions);
        }

        /* True when a dispatch of this kind leaves work at this level to a later one */
        bool
        UserYields(
            _In_ ULONG Kind,
            _In_ ULONG Level)
        {
            if (Level <= LOffThreadWait)
                return false;
            if (Kind == UserSent)
                return Level <= LReceiveDeferredNormal;
            if (Kind == UserPosted)
                return Level <= LSyncOutput;
            return false;
        }

        /* Reads the queue bits without clearing the change bits when user32 allows it */
        DWORD
        PeekQueueStatus(
            _In_ UINT Flags)
        {
            if (QueueStatusReadonly)
                return QueueStatusReadonly(Flags);
            return GetQueueStatus(Flags);
        }

        /*
         * Work below SynchronizeInput yields to sent and posted messages. Input, paint and timer
         * messages come after the dispatch anyway, so yielding to them could never let them run.
         */
        bool
        MessagesQueued()
        {
            return HIWORD(PeekQueueStatus(QS_SENDMESSAGE | QS_POSTMESSAGE | QS_ALLPOSTMESSAGE)) != 0;
        }

        void
        ArmBackupTimer(
            _In_ HWND Window,
            _In_ UINT Elapse)
        {
            if (SetTimer(Window, BackupTimer, Elapse, nullptr))
                return;
            const DWORD Error = GetLastError();
            if (Error != ERROR_INVALID_WINDOW_HANDLE)
                FailFast(Error ? HRESULT_FROM_WIN32(Error) : E_UNEXPECTED);
        }

        bool
        ThreadHoldsLocks()
        {
            if (HeldSlot == TLS_OUT_OF_INDEXES)
                return false;
            const DWORD Saved = GetLastError();
            const bool Held = TlsGetValue(HeldSlot) != nullptr;
            SetLastError(Saved);
            return Held;
        }
    }

    void
    ThreadLockEntered()
    {
        if (HeldSlot == TLS_OUT_OF_INDEXES)
            return;
        const DWORD Saved = GetLastError();
        const ULONG_PTR Depth = reinterpret_cast<ULONG_PTR>(TlsGetValue(HeldSlot));
        TlsSetValue(HeldSlot, reinterpret_cast<void *>(Depth + 1));
        SetLastError(Saved);
    }

    void
    ThreadLockLeft()
    {
        if (HeldSlot == TLS_OUT_OF_INDEXES)
            return;
        const DWORD Saved = GetLastError();
        const ULONG_PTR Depth = reinterpret_cast<ULONG_PTR>(TlsGetValue(HeldSlot)) - 1;
        TlsSetValue(HeldSlot, reinterpret_cast<void *>(Depth));
        if (Depth == 0)
        {
            Context *Own = Context::Current();
            if (Own)
                Own->FlushUserDispatch();
        }
        SetLastError(Saved);
    }

    void
    FailFast(
        _In_ HRESULT Status)
    {
        EXCEPTION_RECORD Record = {};
        Record.ExceptionCode = static_cast<DWORD>(Status);
        Record.ExceptionFlags = EXCEPTION_NONCONTINUABLE;
        Record.ExceptionAddress = _ReturnAddress();
        RaiseFailFastException(&Record, nullptr, 0);
        __fastfail(FAST_FAIL_FATAL_APP_EXIT);
    }

    ULONGLONG
    UtcNow()
    {
        FILETIME Now;
        GetSystemTimeAsFileTime(&Now);
        return FileTimeToTicks(Now);
    }

    bool
    PriorityValid(
        _In_ UINT32 Priority)
    {
        return Priority <= PriorityHigh;
    }

    ULONG
    PriorityToLevel(
        _In_ UINT32 Priority)
    {
        static const ULONG Levels[] = { LDormant, LLow, LSyncOutput, LNormal, LHigh };

        if (!PriorityValid(Priority))
            FailFast(E_INVALIDARG);
        return Levels[Priority];
    }

    UINT32
    LevelToPriority(
        _In_ ULONG Value)
    {
        switch (Value)
        {
            case LDormant:
                return 0;
            case LLow:
                return 1;
            case LSyncOutput:
                return 2;
            case LNormal:
                return 3;
            case LHigh:
                return 4;
        }
        FailFast(E_UNEXPECTED);
    }

    /* Context lifetime */

    Context::Context(
        _In_ ULONG Flags,
        _In_ bool IsFreeThreaded) : m_Flags(Flags), m_FreeThreaded(IsFreeThreaded)
    {
        m_ThreadId = IsFreeThreaded ? 0 : GetCurrentThreadId();
        m_Integration = !IsFreeThreaded && !(Flags & (CreateNoWindow | CreateManual)) && !UserIntegrationDisabled;
        m_AssumeActive = (Flags & CreateManual) != 0;
        m_Tag = (static_cast<UINT64>(GetCurrentProcessId()) << 32) | static_cast<UINT32>(InterlockedIncrement64(&TagCounter));
    }

    Context::~Context()
    {
        if (m_WakeEvent)
            CloseHandle(m_WakeEvent);
    }

    Context *
    Context::Current()
    {
        if (ContextSlot == TLS_OUT_OF_INDEXES)
            return nullptr;
        return static_cast<Context *>(TlsGetValue(ContextSlot));
    }

    HRESULT
    Context::Acquire(
        _In_ ULONG Flags,
        _Outptr_ Context **Out)
    {
        HRESULT Status;

        *Out = nullptr;
        if (Flags & CreateFreeThreaded)
        {
            Hold Guard(*ProcessGuard);
            if (!FreeContext)
            {
                Context *Made = new (std::nothrow) Context(Flags, true);
                if (!Made)
                    return E_OUTOFMEMORY;
                Status = Made->Start();
                if (FAILED(Status))
                {
                    Made->Stop();
                    Made->Release();
                    return Status;
                }
                FreeContext = Made;
            }
            FreeContext->AddRef();
            *Out = FreeContext;
            return S_OK;
        }

        Context *Existing = Current();
        if (Existing)
        {
            Existing->AddRef();
            *Out = Existing;
            return S_OK;
        }

        Context *Made = new (std::nothrow) Context(Flags, false);
        if (!Made)
            return E_OUTOFMEMORY;
        Status = Made->Start();
        if (FAILED(Status))
        {
            Made->Stop();
            Made->Release();
            return Status;
        }

        /* The thread slot keeps one reference until the thread ends */
        TlsSetValue(ContextSlot, Made);
        Made->AddRef();
        *Out = Made;
        return S_OK;
    }

    void
    Context::ThreadDetach()
    {
        Context *Item = Current();
        if (!Item)
            return;
        TlsSetValue(ContextSlot, nullptr);
        Item->Stop();
        Item->Release();
    }

    void
    Context::ProcessDetach(
        _In_ bool Terminating)
    {
        if (Terminating)
            return;

        ThreadDetach();
        if (FreeContext)
        {
            FreeContext->Stop();
            FreeContext->Release();
            FreeContext = nullptr;
        }
    }

    HRESULT
    Context::Start()
    {
        m_WakeEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!m_WakeEvent)
            return HRESULT_FROM_WIN32(GetLastError());

        m_PoolTimer = CreateThreadpoolTimer(PoolTimer, this, nullptr);
        if (!m_PoolTimer)
            return E_OUTOFMEMORY;

        if (m_FreeThreaded)
        {
            m_PoolWork = CreateThreadpoolWork(PoolWork, this, nullptr);
            if (!m_PoolWork)
                return E_OUTOFMEMORY;
        }

        Link *Self = new (std::nothrow) Link();
        if (!Self)
            return E_OUTOFMEMORY;
        Self->Local = Ref<Context>(this);
        Self->ProcessId = GetCurrentProcessId();
        Self->ThreadId = m_ThreadId;
        Self->Tag = m_Tag;
        m_SelfLink = RegisterLink(Self);
        Self->Release();
        if (!m_SelfLink)
            return Result(ROutOfResources);

        if (m_Integration)
        {
            {
                Hold Guard(*ProcessGuard);
                if (!AdapterAtom)
                {
                    WNDCLASSEXW Class = {};
                    Class.cbSize = sizeof(Class);
                    Class.lpfnWndProc = WindowProc;
                    Class.hInstance = ModuleInstance;
                    Class.lpszClassName = AdapterClass;
                    AdapterAtom = RegisterClassExW(&Class);
                }
            }
            m_Window = CreateWindowExW(0, AdapterClass, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, ModuleInstance, nullptr);
            if (m_Window)
            {
                SetWindowLongPtrW(m_Window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));

                /* The long timer is the dispatch of last resort */
                ArmBackupTimer(m_Window, BackupIdle);
            }
            else
            {
                m_Integration = false;
            }
        }

        return S_OK;
    }

    void
    Context::Stop()
    {
        std::vector<std::shared_ptr<WaitEntry>> Waits;
        std::vector<Slot> Slots;
        std::vector<std::pair<Ref<ISessionListener>, Gen>> Listeners;
        Ref<Endpoint> Components;
        IUnknown *ComponentObject;
        IUnknown *Extras[4];

        {
            Hold Guard(m_Lock);
            if (m_Stopped)
                return;
        }

        /* Conversations still own endpoints and may tell peers they left */
        ConversationContextGone(this);

        {
            Hold Guard(m_Lock);
            if (m_Stopped)
                return;
            m_Stopped = true;

            while (!m_Timers.empty())
                DisarmTimer(m_Timers.begin()->second);
            for (ULONG Index = 0; Index < LevelCount; Index += 1)
            {
                while (m_Heads[Index])
                    Unschedule(m_Heads[Index]);
                m_Deferred[Index].Calls.clear();
                m_Inbox[Index].Packets.clear();
            }
            m_Outbound.clear();
            m_BatchGroups.clear();
            Waits.swap(m_Waits);
            Slots.swap(m_Slots);
            m_FreeSlots.clear();
            m_Ports.clear();
            Listeners.swap(m_Listeners);
            Components = std::move(m_Components);
            ComponentObject = std::exchange(m_ComponentObject, nullptr);
            for (ULONG Index = 0; Index < ARRAYSIZE(m_Extras); Index += 1)
                Extras[Index] = std::exchange(m_Extras[Index], nullptr);
        }

        {
            Hold Guard(m_InboxLock);
            m_Incoming.clear();
        }

        for (auto &Entry : Waits)
        {
            Entry->Removed = true;
            CloseWait(Entry);
        }
        Slots.clear();
        Components.Reset();
        if (ComponentObject)
            ComponentObject->Release();
        for (IUnknown *Item : Extras)
        {
            if (Item)
                Item->Release();
        }

        if (m_PoolTimer)
        {
            SetThreadpoolTimer(m_PoolTimer, nullptr, 0, 0);
            WaitForThreadpoolTimerCallbacks(m_PoolTimer, TRUE);
            CloseThreadpoolTimer(m_PoolTimer);
            m_PoolTimer = nullptr;
        }
        if (m_WatchdogTimer)
        {
            SetThreadpoolTimer(m_WatchdogTimer, nullptr, 0, 0);
            WaitForThreadpoolTimerCallbacks(m_WatchdogTimer, TRUE);
            CloseThreadpoolTimer(m_WatchdogTimer);
            m_WatchdogTimer = nullptr;
        }
        if (m_PoolWork)
        {
            WaitForThreadpoolWorkCallbacks(m_PoolWork, TRUE);
            CloseThreadpoolWork(m_PoolWork);
            m_PoolWork = nullptr;
        }
        if (m_Window)
        {
            SetWindowLongPtrW(m_Window, GWLP_USERDATA, 0);
            if (OnThread())
                DestroyWindow(m_Window);
            else
                PostMessageW(m_Window, WM_CLOSE, 0, 0);
            m_Window = nullptr;
        }

        RegistrarContextGone(m_ThreadId, m_Tag);
        RemoveLink(m_SelfLink);
    }

    void
    Context::SetExtra(
        _In_ ULONG Index,
        _In_opt_ IUnknown *Object)
    {
        if (Object)
            Object->AddRef();
        if (IUnknown *Old = std::exchange(m_Extras[Index], Object))
            Old->Release();
    }

    /* Dispatcher */

    void
    Context::Schedule(
        _In_ Work *Item,
        _In_ ULONG Level)
    {
        if (m_Stopped)
            return;

        if (Item->m_Queued && Item->m_Level == Level)
            return;

        /* One pin belongs to the queue; moving between levels keeps it */
        Item->Pin();
        Unschedule(Item);

        Work *&Head = m_Heads[Level];
        if (Head)
        {
            Item->m_Next = Head;
            Item->m_Prev = Head->m_Prev;
            Head->m_Prev->m_Next = Item;
            Head->m_Prev = Item;
        }
        else
        {
            Item->m_Next = Item;
            Item->m_Prev = Item;
            Head = Item;
        }
        Item->m_Level = Level;
        Item->m_Queued = true;
        m_PendingMask |= 1u << Level;
        m_NewWork = true;
        if (Level != LDormant)
            Wake();
    }

    void
    Context::Unschedule(
        _In_ Work *Item)
    {
        if (!Item->m_Queued)
            return;

        Work *&Head = m_Heads[Item->m_Level];
        if (Item->m_Next == Item)
        {
            Head = nullptr;
            m_PendingMask &= ~(1u << Item->m_Level);
        }
        else
        {
            Item->m_Prev->m_Next = Item->m_Next;
            Item->m_Next->m_Prev = Item->m_Prev;
            if (Head == Item)
                Head = Item->m_Next;
        }
        Item->m_Next = nullptr;
        Item->m_Prev = nullptr;
        Item->m_Queued = false;
        Item->Unpin();
    }

    void
    Context::CancelCurrent(
        _In_opt_ Work *Item)
    {
        Work *Current = m_Running;
        if (!Current || (Item && Current != Item) || Current->m_CancelAsked)
            return;

        /* The cancel handler runs right away, once per dispatch */
        Current->m_CancelAsked = true;
        Current->Canceled(this);
    }

    void
    Context::Wake(
        _In_ ULONG Level)
    {
        if (m_FreeThreaded)
        {
            if (m_PoolWork && InterlockedExchange(&m_DrainPosted, 1) == 0)
                SubmitThreadpoolWork(m_PoolWork);
            return;
        }

        SetEvent(m_WakeEvent);
        if (m_CompletionPort)
            PostQueuedCompletionStatus(m_CompletionPort, 0, WakeKey, nullptr);
        if (!m_Window)
            return;

        /* The most urgent work queued picks the way */
        ULONG Top = UrgentLevel(m_PendingMask);
        if (Level < LevelCount && (Level > Top || !(m_PendingMask & FullMask)))
            Top = Level;
        RequestUserDispatch(Top);
    }

    void
    Context::RequestUserDispatch(
        _In_ ULONG Level)
    {
        if (!m_Window || m_Stopped)
            return;

        /* A loop already running on the owner thread finds the work; it asks again when it ends */
        if (OnThread() && (m_UserDepth || m_RunDepth))
        {
            m_UserAgain = true;
            return;
        }

        /* One dispatch of each kind is in flight at a time; timers are never merged */
        const ULONG Kind = UserKindFor(Level);
        if (Kind != UserTimer && (InterlockedOr(&m_UserScheduled, 1L << Kind) & (1L << Kind)))
            return;
        if (Kind == UserInput && OnThread() && m_UserKind == UserInput)
            m_InputByPost = true;

        /* The owner sends to itself synchronously, so that waits until it lets go of every lock */
        if (OnThread() && ThreadHoldsLocks() && Current() == this)
        {
            InterlockedOr(&m_UserDue, 1L << Kind);
            return;
        }
        IssueUserDispatch(Kind);
    }

    void
    Context::IssueUserDispatch(
        _In_ ULONG Kind)
    {
        HWND Window = m_Window;
        if (!Window)
            return;

        switch (Kind)
        {
            case UserSent:
                if (!SendMessageCallbackW(Window, AdapterMessage, AdapterDispatch, UserSent, nullptr, 1))
                    UserDispatchFailed(GetLastError());
                break;

            case UserPosted:
                if (!PostMessageW(Window, AdapterMessage, AdapterDispatch, UserPosted))
                    UserDispatchFailed(GetLastError());
                break;

            case UserInput:
                ScheduleInputDispatch(OnThread() && std::exchange(m_InputByPost, false));
                break;

            default:
                ArmBackupTimer(Window, 0);
                break;
        }
    }

    void
    Context::ScheduleInputDispatch(
        _In_ bool ByPost)
    {
        HWND Window = m_Window;
        if (!Window)
            return;

        /* While input is being served, the next notification is asked for behind the posted messages */
        if (ByPost)
        {
            if (!PostMessageW(Window, AdapterMessage, AdapterInputRetry, 0))
                UserDispatchFailed(GetLastError());
            m_InputRetry = true;
            return;
        }

        /* A user32 without notifications takes a posted message in its place */
        if (!DispatchNotification)
        {
            if (!PostMessageW(Window, AdapterMessage, AdapterDispatch, UserInput))
                UserDispatchFailed(GetLastError());
            return;
        }

        SetLastError(ERROR_SUCCESS);
        const DWORD Way = DispatchNotification(Window);
        if (Way == 0)
        {
            UserDispatchFailed(GetLastError());
            return;
        }

        /* Refused across integrity levels: a sent message asks again from the window's own thread */
        if (Way == 1)
        {
            if (!SendMessageCallbackW(Window, AdapterMessage, AdapterInputSend, 0, nullptr, 1))
                UserDispatchFailed(GetLastError());
            return;
        }
        if (Way != 2)
            FailFast(E_UNEXPECTED);

        /* The timer covers a notification that never arrives */
        ArmBackupTimer(Window, 0);
    }

    void
    Context::UserDispatchFailed(
        _In_ DWORD Error)
    {
        /* A window that is gone needs nothing; a full queue falls back to the timer */
        if (Error == ERROR_INVALID_WINDOW_HANDLE)
            return;
        if (Error != ERROR_NOT_ENOUGH_QUOTA)
            FailFast(Error ? HRESULT_FROM_WIN32(Error) : E_UNEXPECTED);

        HWND Window = m_Window;
        if (Window)
            ArmBackupTimer(Window, 0);
    }

    void
    Context::FlushUserDispatch()
    {
        if (!m_UserDue || m_Stopped || m_UserFlushing || !OnThread())
            return;

        Ref<Context> Keep(this);
        m_UserFlushing = true;
        for (;;)
        {
            const LONG Due = InterlockedExchange(&m_UserDue, 0);
            if (!Due || m_Stopped)
                break;

            /* Most urgent first */
            for (ULONG Kind = UserSent; Kind >= UserTimer; Kind -= 1)
            {
                if (Due & (1L << Kind))
                    IssueUserDispatch(Kind);
            }
        }
        m_UserFlushing = false;
    }

    void
    Context::ReviveUserDispatch()
    {
        if (!m_UserAgain || m_UserDepth || m_RunDepth)
            return;
        m_UserAgain = false;
        if (Pending(FullMask))
            RequestUserDispatch(UrgentLevel(m_PendingMask));
    }

    void
    Context::Absorb()
    {
        if (InterlockedCompareExchange(&m_IncomingCount, 0, 0) == 0)
            return;

        std::deque<std::pair<Packet, ULONG>> Taken;
        {
            Hold Guard(m_InboxLock);
            Taken.swap(m_Incoming);
            InterlockedExchange(&m_IncomingCount, 0);
        }
        for (auto &Entry : Taken)
        {
            m_Inbox[Entry.second].Packets.push_back(std::move(Entry.first));
            Schedule(&m_Inbox[Entry.second], Entry.second);
        }
    }

    bool
    Context::Pending(
        _In_ ULONG Mask)
    {
        Absorb();
        return (m_PendingMask & Mask & FullMask) != 0;
    }

    HRESULT
    Context::Post(
        _In_ std::function<HRESULT()> Call,
        _In_ ULONG Level)
    {
        if (m_Stopped)
            return E_CM_GONE_V2;
        m_Deferred[Level].Calls.push_back(std::move(Call));
        Schedule(&m_Deferred[Level], Level);
        return S_OK;
    }

    Work *
    Context::PickLocked(
        _In_ ULONG Mask)
    {
        Absorb();

        const ULONG Ready = m_PendingMask & Mask & FullMask;
        if (!Ready)
            return nullptr;

        const ULONG Top = HighestBit(Ready);
        Work *Item = m_Heads[Top];

        /* Round robin: the item moves behind its peers at this level */
        m_Heads[Top] = Item->m_Next;
        return Item;
    }

    bool
    Context::DispatchOne(
        _In_ ULONG Mask)
    {
        if (m_PauseCount || m_Stopped)
            return false;

        Work *Item = PickLocked(Mask);
        if (!Item)
            return false;

        Work *Outer = m_Running;
        Item->Pin();
        m_Running = Item;
        StartWatchdog();

        bool More = Item->Run(this);
        Item->m_CancelAsked = false;
        if (!More)
            Unschedule(Item);

        m_Running = Outer;
        Item->Unpin();
        FlushOutbound();
        return true;
    }

    bool
    DeferredWork::Run(
        _In_ Context *Owner)
    {
        const ULONG Level = static_cast<ULONG>(this - Owner->m_Deferred);
        const ULONG Above = FullMask & ~((2u << Level) - 1);

        /* One dispatch drains the level, yielding between calls to higher work or window input */
        while (!Calls.empty())
        {
            std::function<HRESULT()> Call = std::move(Calls.front());
            Calls.pop_front();
            HRESULT Status;
            {
                Unhold Open(Owner->Guard());
                Status = Call();
            }
            CheckCallback(Status);

            if (Owner->m_Urgent || Owner->m_PauseCount || Owner->m_Stopped)
                break;
            if (Owner->Pending(Above))
                break;
            if (Owner->m_WindowDispatch && Level < LSyncInput && MessagesQueued())
                break;
        }
        return !Calls.empty();
    }

    bool
    SendWork::Run(
        _In_ Context *Owner)
    {
        Owner->FlushOutbound();
        return false;
    }

    bool
    TimeoutWork::Run(
        _In_ Context *Owner)
    {
        return Owner->FireNextTimer();
    }

    /* Loop */

    bool
    Context::InputPending() const
    {
        if (!m_Integration)
            return false;
        return HIWORD(PeekQueueStatus(QS_INPUT)) != 0;
    }

    bool
    Context::LoopActive() const
    {
        return m_Running != nullptr || m_LoopState != 0 || m_CoreActive || m_AssumeActive || m_RecentlyActive;
    }

    HRESULT
    Context::Run(
        _In_ UINT32 Mode,
        _In_ UINT32 Options,
        _In_opt_ const bool *Flag,
        _In_ Gen Layout)
    {
        if (m_Stopped)
            return ObjectGone(Layout);
        if (!OnThread())
            return Result(RWrongThread);
        if (Mode < RunUntilExit || Mode > RunFlushAtShutdown)
            return E_INVALIDARG;
        if (IsRunning() && (Layout == Gen::V1 || !m_Nested))
            return Result(RAlreadyInLoop);
        if (m_PauseCount)
            return S_OK;

        const UINT32 OuterState = m_LoopState;
        const UINT32 OuterMode = m_Mode;
        const UINT32 OuterOptions = m_ExitOptions;
        const bool *OuterFlag = m_ExitFlag;
        const bool OuterUrgent = m_Urgent;
        const bool OuterForFlag = m_ExitedForFlag;
        const bool OuterIgnored = m_IgnoredExit;

        m_LoopState = 1;
        m_Mode = Mode;
        m_ExitOptions = Options;
        m_ExitFlag = Flag;
        m_Urgent = false;
        m_ExitedForFlag = false;
        m_IgnoredExit = false;
        m_EverRan = true;
        m_RunDepth += 1;
        m_DispatchingThread = m_ThreadId;

        switch (Mode)
        {
            case RunSendOnly:
                RunCore(SendMask, false);
                break;

            case RunFlushAtShutdown:
                m_LoopState = 2;
                RunCore(FullMask, false);
                break;

            case RunUntilExit:
                if (m_Integration)
                    RunPump();
                else
                    RunCore(FullMask, true);
                break;

            default:
                if (m_Integration)
                    RunPump();
                else
                    RunCore(FullMask, false);
                break;
        }

        FlushOutbound();
        StopWatchdog();

        /* The loop consumed the wake; a later Wait only ends for new work */
        if (!Pending(FullMask))
            ResetEvent(m_WakeEvent);

        const bool Propagate = Mode == RunUntilExit && (Options & ExitPropagate) && (!m_ExitedForFlag || m_IgnoredExit);

        m_LoopState = OuterState;
        m_Mode = OuterMode;
        m_ExitOptions = OuterOptions;
        m_ExitFlag = OuterFlag;
        m_Urgent = OuterUrgent;
        m_ExitedForFlag = OuterForFlag;
        m_IgnoredExit = OuterIgnored;
        m_RunDepth -= 1;
        if (m_RunDepth == 0)
        {
            m_RecentlyActive = Mode == RunToIdle || Mode == RunSendOnly;
            m_DispatchingThread = 0;
        }

        /* Like Windows, a loop run until exit hands what is left back to the window */
        if (Mode == RunUntilExit && m_Integration)
            m_UserAgain = true;
        ReviveUserDispatch();

        if (Propagate && !m_PropagatePosted)
        {
            m_PropagatePosted = true;
            Ref<Context> Self(this);
            Post([Self]()
            {
                Hold Guard(Self->m_Lock);
                Self->m_PropagatePosted = false;
                if (Self->CanExit())
                    Self->DoExit(false);
                return S_OK;
            }, LSyncOutput);
        }
        return S_OK;
    }

    void
    Context::CheckExitFlag()
    {
        if (!m_ExitFlag || !*m_ExitFlag || !CanExit())
            return;
        m_ExitedForFlag = true;
        DoExit((m_ExitOptions & ExitUrgentOnFlag) != 0);
    }

    void
    Context::RunCore(
        _In_ ULONG Mask,
        _In_ bool Block)
    {
        const bool OuterCore = m_CoreActive;
        m_CoreActive = true;

        for (;;)
        {
            if (m_Urgent || m_Stopped)
                break;
            if (m_PauseCount)
            {
                if (!Block)
                    break;
                WaitWhilePaused(false);
                continue;
            }

            CheckExitFlag();
            if (m_DispatchCallback && m_CallbackDue <= UtcNow())
                CallDispatchCallback(true);

            if (DispatchOne(Mask))
                continue;

            if (!Block || m_LoopState != 1)
                break;

            CheckBatchGroups();
            ResetEvent(m_WakeEvent);
            if (Pending(Mask) || m_Urgent || m_LoopState != 1)
                continue;
            BlockCore(false);
        }

        m_CoreActive = OuterCore;
    }

    void
    Context::RunPump()
    {
        for (;;)
        {
            if (m_Urgent || m_Stopped)
                break;
            if (m_PauseCount)
            {
                WaitWhilePaused(true);
                continue;
            }

            CheckExitFlag();
            if (m_LoopState != 1 && !Pending(FullMask))
                break;
            if (m_DispatchCallback && m_CallbackDue <= UtcNow())
                CallDispatchCallback(true);

            /* Work above Normal goes ahead of the queue */
            if (DispatchOne(AheadOfInput))
                continue;

            /* One message at a time; the wake message carries Normal work in its place */
            BOOL Got;
            {
                Unhold Open(m_Lock);
                MSG Message;
                Got = PeekMessageW(&Message, nullptr, 0, 0, PM_REMOVE);
                if (Got)
                {
                    /* WM_QUIT is dispatched like any other message; only Exit ends the loop */
                    TranslateMessage(&Message);
                    DispatchMessageW(&Message);
                }
            }
            if (Got)
                continue;

            /* The queue is empty, so the rest may run */
            if (DispatchOne(FullMask) || m_LoopState != 1)
                continue;
            if (m_Mode != RunUntilExit)
                break;

            CheckBatchGroups();
            ResetEvent(m_WakeEvent);
            if (Pending(FullMask) || m_Urgent || m_LoopState != 1)
                continue;
            BlockCore(true);
        }
    }

    void
    Context::PumpMessages()
    {
        Unhold Open(m_Lock);
        MSG Message;
        ULONG Count = 0;

        /* WM_QUIT is dispatched like any other message; only Exit ends the loop */
        while (Count < 64 && PeekMessageW(&Message, nullptr, 0, 0, PM_REMOVE))
        {
            Count += 1;
            TranslateMessage(&Message);
            DispatchMessageW(&Message);
        }
    }

    void
    Context::BlockCore(
        _In_ bool Pump)
    {
        DWORD Timeout = INFINITE;

        StopWatchdog();
        if (m_DispatchCallback)
            Timeout = CallDispatchCallback(false);

        const HANDLE Thread = GetCurrentThread();
        const int OldPriority = GetThreadPriority(Thread);
        const bool Boosted = m_DispatchCallback && m_Boost != 0x7FFFFFFF && m_Boost > OldPriority;
        if (Boosted)
            SetThreadPriority(Thread, m_Boost);

        {
            Unhold Open(m_Lock);
            if (m_CompletionPort)
            {
                OVERLAPPED_ENTRY Entries[16];
                ULONG Count = 0;
                if (GetQueuedCompletionStatusEx(m_CompletionPort, Entries, ARRAYSIZE(Entries), &Count, Timeout, FALSE))
                {
                    for (ULONG Index = 0; Index < Count; Index += 1)
                    {
                        if (Entries[Index].lpCompletionKey == WakeKey && !Entries[Index].lpOverlapped)
                            continue;
                        CheckCallback(m_CompletionCallback(m_CompletionData,
                                                           reinterpret_cast<void *>(Entries[Index].lpCompletionKey),
                                                           Entries[Index].lpOverlapped));
                    }
                }
            }
            else if (Pump)
            {
                MsgWaitForMultipleObjectsEx(1, &m_WakeEvent, Timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            }
            else
            {
                WaitForSingleObjectEx(m_WakeEvent, Timeout, FALSE);
            }
        }

        if (Boosted)
            SetThreadPriority(Thread, OldPriority);
        if (m_DispatchCallback)
            CallDispatchCallback(true);
    }

    void
    Context::WaitWhilePaused(
        _In_ bool Pump)
    {
        while (m_PauseCount && !m_Stopped && !m_Urgent)
        {
            ResetEvent(m_WakeEvent);
            if (!m_PauseCount)
                break;
            {
                Unhold Open(m_Lock);
                if (Pump)
                    MsgWaitForMultipleObjectsEx(1, &m_WakeEvent, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                else
                    WaitForSingleObject(m_WakeEvent, INFINITE);
            }
            if (Pump)
                PumpMessages();
        }
    }

    void
    Context::DispatchFromWindow(
        _In_ ULONG Kind)
    {
        Hold Guard(m_Lock);

        if (Kind != UserTimer)
            InterlockedAnd(&m_UserScheduled, ~(1L << Kind));

        /* Inside a drain already: that drain asks again when it ends */
        if (m_UserDepth)
        {
            m_UserAgain = true;
            return;
        }

        /* A more urgent dispatch is on its way and does the work */
        const ULONG Floor = Kind == UserTimer ? UserPosted : Kind;
        if (static_cast<ULONG>(m_UserScheduled) & (~0u << (Floor + 1)))
            return;

        if (m_PauseCount)
        {
            m_UserDeferred |= 1u << Kind;
            return;
        }
        if (m_Stopped || m_WaitInside || m_Urgent || (m_Running && !m_Nested))
        {
            m_UserAgain = true;
            return;
        }

        /*
         * A sent dispatch runs ahead of posted messages and a posted one ahead of input; work
         * below what this kind may run goes out again by its own kind. Below Normal the first
         * item runs and the rest waits for the queue to drain.
         */
        ResetEvent(m_WakeEvent);
        m_UserKind = Kind;
        m_UserDepth += 1;
        const bool Outer = m_WindowDispatch;
        ULONG Left = LevelCount;
        bool Served = false;
        m_WindowDispatch = true;
        for (ULONG Budget = 0; Budget < 64; Budget += 1)
        {
            CheckExitFlag();
            if (m_Urgent || m_PauseCount || m_Stopped || !Pending(FullMask))
                break;
            const ULONG Top = HighestBit(m_PendingMask & FullMask);
            if (UserYields(Kind, Top))
            {
                Left = Top;
                break;
            }
            if (Top < LSyncInput)
            {
                if ((Served || Top <= LLow) && MessagesQueued())
                    break;
                Served = true;
            }
            if (!DispatchOne(FullMask))
                break;
        }
        FlushOutbound();
        m_WindowDispatch = Outer;
        m_UserDepth -= 1;

        /* A timer that beat the input notification keeps firing until the notification lands */
        if (Kind == UserTimer && (m_UserScheduled & (1L << UserInput)) && m_Window)
            ArmBackupTimer(m_Window, 0);

        /* Posted messages that were already waiting get a posted dispatch behind them */
        if ((Kind == UserInput || Kind == UserSent) && QueueStatusReadonly)
        {
            const DWORD Status = QueueStatusReadonly(QS_POSTMESSAGE);
            if ((HIWORD(Status) & QS_POSTMESSAGE) && !(LOWORD(Status) & QS_POSTMESSAGE))
            {
                InterlockedAnd(&m_UserScheduled, ~(1L << UserPosted));
                RequestUserDispatch(LReceiveDeferredNormal);
            }
        }

        if (Left != LevelCount)
            RequestUserDispatch(Left);
        if (std::exchange(m_UserAgain, false) || Pending(FullMask))
            RequestUserDispatch(UrgentLevel(m_PendingMask));
        m_UserKind = 0;
    }

    LRESULT CALLBACK
    Context::WindowProc(
        _In_ HWND Window,
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        Context *Owner = reinterpret_cast<Context *>(GetWindowLongPtrW(Window, GWLP_USERDATA));
        Ref<Context> Keep(Owner);

        switch (Message)
        {
            case AdapterMessage:
                if (!Owner)
                    return 0;
                switch (WParam)
                {
                    case AdapterInputReady:
                        ArmBackupTimer(Window, BackupIdle);
                        Owner->DispatchFromWindow(UserInput);
                        break;

                    case AdapterCompletions:
                        Owner->DispatchFromWindow(UserPosted);
                        break;

                    case AdapterPostFailed:
                        Owner->UserDispatchFailed(ERROR_NOT_ENOUGH_QUOTA);
                        break;

                    /* win32k could not hand over completions; this thread can not go on */
                    case AdapterHeadFault:
                    case AdapterNodeFault:
                    case AdapterBadContext:
                        FailFast(E_UNEXPECTED);
                        break;

                    case AdapterDispatch:
                        if (LParam == UserInput || LParam == UserPosted || LParam == UserSent)
                            Owner->DispatchFromWindow(static_cast<ULONG>(LParam));
                        break;

                    case AdapterInputRetry:
                        if (std::exchange(Owner->m_InputRetry, false))
                            Owner->ScheduleInputDispatch(false);
                        break;

                    case AdapterInputSend:
                        Owner->ScheduleInputDispatch(false);
                        break;
                }
                return 0;

            case WM_TIMER:
                if (!Owner)
                    return 0;
                ArmBackupTimer(Window, BackupIdle);
                Owner->DispatchFromWindow(UserTimer);
                return 0;

            case WM_DESTROY:
                return 0;

            case WM_CLOSE:
                DestroyWindow(Window);
                return 0;
        }
        return DefWindowProcW(Window, Message, WParam, LParam);
    }

    void
    Context::DoExit(
        _In_ bool Urgent)
    {
        m_LoopState = 2;
        if (!m_Nested)
            m_AssumeActive = false;
        if (Urgent)
        {
            m_Urgent = true;
            CancelCurrent(nullptr);
        }
        Wake();
    }

    HRESULT
    Context::Exit(
        _In_ Gen Layout)
    {
        if (Layout == Gen::V1 && !CanExit())
            return Result(RNotInLoop);

        if (!(m_ExitOptions & ExitHonorExit))
        {
            m_IgnoredExit = true;
            return S_OK;
        }
        if (!CanExit())
            return Result(RNotInLoop);

        if (m_PauseCount)
        {
            m_ExitOnResume = true;
            return S_OK;
        }
        DoExit(false);
        return S_OK;
    }

    HRESULT
    Context::UrgentExit()
    {
        if (!CanExit())
            return Result(RNotInLoop);
        DoExit(true);
        return S_OK;
    }

    HRESULT
    Context::Wait(
        _In_ UINT32 Count,
        _In_reads_opt_(Count) HANDLE *Handles,
        _In_ UINT32 Timeout,
        _In_ UINT32 Flags,
        _Out_opt_ ULONG *Status)
    {
        HANDLE All[MAXIMUM_WAIT_OBJECTS];
        DWORD Woke;

        if (!OnThread())
            return Result(RWrongThread);
        if (IsRunning() && !m_Nested)
            return Result(RAlreadyInLoop);
        if (m_WaitInside)
            return Result(RAlreadyInLoop);
        if (Count + 1 > MAXIMUM_WAIT_OBJECTS)
            return Result(RTooManyWaits);
        if (Count && !Handles)
            return E_POINTER;

        m_RecentlyActive = true;
        if (!(Flags & 0x2))
        {
            CheckBatchGroups();
            if (Pending(FullMask) || InputPending())
            {
                ResetEvent(m_WakeEvent);
                if (Status)
                    *Status = Count;
                return S_OK;
            }
        }

        for (UINT32 Index = 0; Index < Count; Index += 1)
            All[Index] = Handles[Index];
        All[Count] = m_WakeEvent;

        DWORD Limit = Timeout;
        bool Capped = false;
        if (m_DispatchCallback)
        {
            const DWORD Wanted = CallDispatchCallback(false);
            if (Wanted < Limit)
            {
                Limit = Wanted;
                Capped = true;
            }
        }

        /* The wake event stays as the last wake left it; queued work alone does not end the wait */
        m_WaitInside = true;
        {
            Unhold Open(m_Lock);
            const BOOL Alertable = (Flags & 0x1) != 0;
            if (m_Integration)
            {
                DWORD WaitFlags = Alertable ? MWMO_ALERTABLE : 0;
                if (!(Flags & 0x2))
                    WaitFlags |= MWMO_INPUTAVAILABLE;
                Woke = MsgWaitForMultipleObjectsEx(Count + 1, All, Limit, 0x1CFF, WaitFlags);
            }
            else
            {
                Woke = WaitForMultipleObjectsEx(Count + 1, All, FALSE, Limit, Alertable);
            }
        }
        m_WaitInside = false;
        ReviveUserDispatch();

        if (Woke == WAIT_OBJECT_0 + Count || Woke == WAIT_ABANDONED_0 + Count || Woke == WAIT_OBJECT_0 + Count + 1)
            Woke = Count;
        else if (Woke == WAIT_TIMEOUT && Capped)
            Woke = Count;

        if (m_DispatchCallback)
            CallDispatchCallback(true);
        if (Status)
            *Status = Woke;
        return S_OK;
    }

    HRESULT
    Context::IgnoreWindowMessages()
    {
        if (m_EverRan)
            FailFast(E_CM_INVALIDOP_V1);
        m_Integration = false;
        if (m_Window)
        {
            SetWindowLongPtrW(m_Window, GWLP_USERDATA, 0);
            DestroyWindow(m_Window);
            m_Window = nullptr;
        }
        return S_OK;
    }

    void
    Context::Pause()
    {
        m_PauseCount += 1;
        if (m_PauseCount == 1 && m_CoreActive)
            CancelCurrent(nullptr);
    }

    void
    Context::Resume()
    {
        if (m_PauseCount == 0)
            FailFast(E_CM_INVALIDOP_V2);
        m_PauseCount -= 1;
        if (m_PauseCount)
            return;
        if (m_ExitOnResume)
        {
            m_ExitOnResume = false;
            if (CanExit())
                DoExit(false);
        }

        /* Dispatches that came while paused go out again at the level of their kind */
        const ULONG Deferred = std::exchange(m_UserDeferred, 0u);
        if (Deferred & (1u << UserPosted))
            RequestUserDispatch(LReceiveDeferredNormal);
        if (Deferred & (1u << UserSent))
            RequestUserDispatch(LCompletions);
        if (Deferred & (1u << UserInput))
            RequestUserDispatch(LSyncOutput);
        Wake();
    }

    HRESULT
    Context::CheckForNewWork(
        _Out_ bool *Found)
    {
        if (!IsRunning())
            return Result(RNotInLoop);
        *Found = m_NewWork || Pending(FullMask);
        m_NewWork = false;
        return S_OK;
    }

    void
    Context::RegisterCompletionPort(
        _In_ HANDLE Port,
        _In_ COMPLETION_FN Callback,
        _In_ void *Data)
    {
        if (m_Integration || !Port || Port == INVALID_HANDLE_VALUE || !Callback || m_CompletionPort)
            FailFast(E_CM_INVALIDOP_V2);
        m_CompletionPort = Port;
        m_CompletionCallback = Callback;
        m_CompletionData = Data;
    }

    HRESULT
    Context::WaitOnOutbound(
        _In_ UINT32 Timeout,
        _Out_ bool *Done)
    {
        FlushOutbound();
        Unhold Open(m_Lock);

        /* The caller's flag reports a timeout, so it is clear once everything was received */
        bool Received = false;
        const HRESULT Status = TransportWaitOutbound(Timeout, &Received);
        *Done = !Received;
        return Status;
    }

    /* Dispatch callback and watchdog */

    HRESULT
    Context::RegisterDispatchCallback(
        _In_ DISPATCH_FN Callback,
        _In_ void *Data,
        _In_ int Boost)
    {
        if (!Callback)
            return E_POINTER;
        if (m_FreeThreaded)
            FailFast(E_CM_INVALIDOP_V2);
        if (m_DispatchCallback)
            return E_INVALIDARG;
        m_DispatchCallback = Callback;
        m_DispatchData = Data;
        m_Boost = Boost;
        m_CallbackDue = UtcNow();
        Wake();
        return S_OK;
    }

    HRESULT
    Context::UnregisterDispatchCallback(
        _In_ DISPATCH_FN Callback,
        _In_ void *Data)
    {
        if (!Callback)
            return E_POINTER;
        if (m_DispatchCallback != Callback || m_DispatchData != Data)
            return E_INVALIDARG;
        m_DispatchCallback = nullptr;
        m_DispatchData = nullptr;
        m_CallbackDue = MAXULONGLONG;
        m_Boost = 0x7FFFFFFF;
        return S_OK;
    }

    DWORD
    Context::CallDispatchCallback(
        _In_ bool Dispatching)
    {
        DISPATCH_FN Callback = m_DispatchCallback;
        void *Data = m_DispatchData;
        const ULONGLONG Before = UtcNow();
        FILETIME Time;
        HRESULT Status;

        TicksToFileTime(Before, &Time);
        {
            Unhold Open(m_Lock);
            Status = Callback(Data, Dispatching, &Time);
        }
        CheckCallback(Status);

        /* The callback may have unregistered itself */
        if (m_DispatchCallback != Callback)
            return INFINITE;

        const ULONGLONG After = FileTimeToTicks(Time);
        if (!Dispatching)
        {
            if (After > Before)
            {
                m_CallbackDue = After;
                const ULONGLONG Millis = (After - Before + 9999) / 10000;
                return Millis >= INFINITE ? INFINITE - 1 : static_cast<DWORD>(Millis);
            }
            m_CallbackDue = MAXULONGLONG;
            return INFINITE;
        }

        if (After + 1 == Before)
            m_CallbackDue = 0;
        else if (After > Before)
            m_CallbackDue = After;
        else
            m_CallbackDue = MAXULONGLONG;
        return INFINITE;
    }

    HRESULT
    Context::RegisterWatchdog(
        _In_ WATCHDOG_FN Callback,
        _In_ void *Data,
        _In_ INT64 Timeout)
    {
        if (!Callback)
            return E_POINTER;
        if (Timeout < 0 || m_Watchdog)
            return E_INVALIDARG;
        if (!m_WatchdogTimer)
        {
            m_WatchdogTimer = CreateThreadpoolTimer(WatchdogFired, this, nullptr);
            if (!m_WatchdogTimer)
                return E_OUTOFMEMORY;
        }
        m_Watchdog = Callback;
        m_WatchdogData = Data;
        m_WatchdogTimeout = Timeout;
        return S_OK;
    }

    HRESULT
    Context::UnregisterWatchdog(
        _In_ WATCHDOG_FN Callback,
        _In_ void *Data)
    {
        if (!Callback)
            return E_POINTER;
        if (m_Watchdog != Callback || m_WatchdogData != Data)
            return E_INVALIDARG;
        m_Watchdog = nullptr;
        m_WatchdogData = nullptr;
        StopWatchdog();
        return S_OK;
    }

    void
    Context::StartWatchdog()
    {
        if (!m_Watchdog || !m_WatchdogTimer)
            return;
        FILETIME Due;
        const LONGLONG Relative = -m_WatchdogTimeout;
        Due.dwLowDateTime = static_cast<DWORD>(Relative);
        Due.dwHighDateTime = static_cast<DWORD>(static_cast<ULONGLONG>(Relative) >> 32);
        SetThreadpoolTimer(m_WatchdogTimer, &Due, 0, 200);
    }

    void
    Context::StopWatchdog()
    {
        if (m_WatchdogTimer)
            SetThreadpoolTimer(m_WatchdogTimer, nullptr, 0, 0);
    }

    VOID CALLBACK
    Context::WatchdogFired(
        _Inout_ PTP_CALLBACK_INSTANCE Instance,
        _Inout_opt_ PVOID Data,
        _Inout_ PTP_TIMER Item)
    {
        UNREFERENCED_PARAMETER(Instance);
        UNREFERENCED_PARAMETER(Item);

        Context *Owner = static_cast<Context *>(Data);
        WATCHDOG_FN Callback;
        void *CallbackData;
        {
            Hold Guard(Owner->m_Lock);
            Callback = Owner->m_Watchdog;
            CallbackData = Owner->m_WatchdogData;
        }
        if (Callback)
            Callback(CallbackData, Owner->m_ThreadId);
    }

    /* Timers */

    void
    Context::ArmTimer(
        _In_ Timer *Item)
    {
        if (Item->m_Armed || m_Stopped)
            return;
        Item->AddRef();
        Item->m_Armed = true;
        m_TimerSequence += 1;
        Item->m_Key = m_TimerSequence;
        m_Timers.emplace(std::make_pair(Item->m_Due, Item->m_Key), Item);
        ArmPoolTimerLocked();
    }

    void
    Context::DisarmTimer(
        _In_ Timer *Item)
    {
        if (!Item->m_Armed)
            return;
        m_Timers.erase(std::make_pair(Item->m_Due, Item->m_Key));
        Item->m_Armed = false;
        ArmPoolTimerLocked();
        Item->Release();
    }

    void
    Context::ArmPoolTimerLocked()
    {
        if (!m_PoolTimer)
            return;
        if (m_Timers.empty())
        {
            SetThreadpoolTimer(m_PoolTimer, nullptr, 0, 0);
            return;
        }

        const ULONGLONG Due = m_Timers.begin()->first.first;
        if (Due <= UtcNow())
        {
            /* The next event poll notices it; that poll runs ahead of Low work */
            if (m_TimeoutWork.m_Queued && m_TimeoutWork.m_Level == LTimeouts)
                return;
            Schedule(&m_TimeoutWork, LLow);
            if (m_TimeoutWork.m_Queued)
                m_Heads[LLow] = &m_TimeoutWork;
            return;
        }
        FILETIME When;
        TicksToFileTime(Due, &When);
        SetThreadpoolTimer(m_PoolTimer, &When, 0, 0);
    }

    VOID CALLBACK
    Context::PoolTimer(
        _Inout_ PTP_CALLBACK_INSTANCE Instance,
        _Inout_opt_ PVOID Data,
        _Inout_ PTP_TIMER Item)
    {
        UNREFERENCED_PARAMETER(Instance);
        UNREFERENCED_PARAMETER(Item);

        Context *Owner = static_cast<Context *>(Data);
        Hold Guard(Owner->m_Lock);
        if (!Owner->m_Stopped)
            Owner->ArmPoolTimerLocked();
    }

    bool
    Context::FireNextTimer()
    {
        const ULONGLONG Now = UtcNow();

        /* Picked at Low, this is the event poll; the timers it notices run at the timeout level */
        if (m_TimeoutWork.m_Level != LTimeouts)
        {
            /* A relative timer is due when noticed; waits are polled in the order timers were made */
            std::vector<Timer *> Noticed;
            for (const auto &Entry : m_Timers)
            {
                if (Entry.first.first > Now)
                    break;
                if (Entry.second->m_Relative)
                    Noticed.push_back(Entry.second);
            }
            std::sort(Noticed.begin(), Noticed.end(), [](Timer *Left, Timer *Right) { return Left->m_Order < Right->m_Order; });
            for (Timer *Due : Noticed)
            {
                m_Timers.erase(std::make_pair(Due->m_Due, Due->m_Key));
                m_TimerSequence += 1;
                Due->m_Due = Now;
                Due->m_Key = m_TimerSequence;
                m_Timers.emplace(std::make_pair(Due->m_Due, Due->m_Key), Due);
            }

            if (m_Timers.empty() || m_Timers.begin()->first.first > Now)
            {
                ArmPoolTimerLocked();
                return false;
            }
            Schedule(&m_TimeoutWork, LTimeouts);
            return true;
        }

        if (m_Timers.empty() || m_Timers.begin()->first.first > Now)
        {
            Unschedule(&m_TimeoutWork);
            ArmPoolTimerLocked();
            return m_TimeoutWork.m_Queued;
        }

        /* Every expired timer fires in this dispatch unless the loop is canceled or paused */
        for (;;)
        {
            Timer *Item = m_Timers.begin()->second;
            m_Timers.erase(m_Timers.begin());
            Item->m_Armed = false;

            /* The reference the timer list held now belongs to this call */
            Ref<Timer> Keep = Ref<Timer>::Adopt(Item);
            Item->Fire();

            const bool More = !m_Timers.empty() && m_Timers.begin()->first.first <= UtcNow();
            if (More && (m_Urgent || m_PauseCount || m_Stopped))
                return true;
            if (!More)
                break;
        }

        Unschedule(&m_TimeoutWork);
        ArmPoolTimerLocked();
        return m_TimeoutWork.m_Queued;
    }

    void
    Timer::Fire()
    {
        Context *Owner = m_Owner.Get();
        const ULONG Generation = m_Generation;
        const bool Early = Owner->Nested();
        auto Repeats = [this]() { return m_Layout == Gen::V1 ? m_RepeatTicks > 0 : (m_RepeatTicks != 0 || m_Repeating); };

        m_Active = false;
        if (Early && Repeats())
            Rearm();

        HRESULT Status;
        {
            Unhold Open(Owner->Guard());
            Status = m_Callback();
        }
        CheckCallback(Status);

        /* The repeat settings are read again: the callback may have changed them */
        if (!Early && m_Generation == Generation && !m_Active && !Owner->Stopped() && Repeats())
            Rearm();
    }

    void
    Timer::Rearm()
    {
        const ULONGLONG Now = UtcNow();

        if (m_Relative)
        {
            m_Due = Now + static_cast<ULONGLONG>(m_RepeatTicks);
        }
        else
        {
            m_Due += static_cast<ULONGLONG>(m_RepeatTicks);
            if (m_Due < Now)
            {
                if (m_RepeatTicks == 0)
                    FailFast(HRESULT_FROM_NT(STATUS_INTEGER_DIVIDE_BY_ZERO));
                const ULONGLONG Period = static_cast<ULONGLONG>(m_RepeatTicks);
                m_Due += ((Now - m_Due) / Period) * Period;
            }
        }
        m_Active = true;
        m_Owner->ArmTimer(this);
    }

    void
    Timer::CancelLocked()
    {
        m_Generation += 1;
        m_Active = false;
        m_Owner->DisarmTimer(this);
    }

    void
    Timer::Cancel()
    {
        Hold Guard(m_Owner->Guard());
        CancelLocked();
    }

    HRESULT
    Timer::SetRelative(
        _In_ INT64 Delay,
        _In_ INT64 Period)
    {
        if (Delay < 0 || Period < 0)
            return E_INVALIDARG;

        Hold Guard(m_Owner->Guard());
        CancelLocked();
        m_Relative = true;
        m_DelayTicks = Delay ? Delay : Period;
        m_RepeatTicks = Period;
        m_Due = UtcNow() + static_cast<ULONGLONG>(m_DelayTicks);
        m_Active = true;
        m_Owner->ArmTimer(this);
        return S_OK;
    }

    HRESULT
    Timer::SetAbsolute(
        _In_ const FILETIME &Due,
        _In_ INT64 Period)
    {
        const ULONGLONG When = FileTimeToTicks(Due);
        if (When > MaxFileTime)
            FailFast(E_INVALIDARG);
        if (Period < 0)
            Period = 0;

        Hold Guard(m_Owner->Guard());
        CancelLocked();
        m_Relative = false;
        m_DelayTicks = 0;
        m_RepeatTicks = Period;
        m_Due = When;
        m_Active = true;
        m_Owner->ArmTimer(this);
        return S_OK;
    }

    HRESULT
    Timer::SetRepeatTicks(
        _In_ INT64 Value)
    {
        if (Value < 0)
            return E_INVALIDARG;
        m_RepeatTicks = Value;
        return S_OK;
    }

    HRESULT
    Timer::SetDelayTicks(
        _In_ INT64 Value)
    {
        if (Value < 0)
            return E_INVALIDARG;
        m_DelayTicks = Value;
        return S_OK;
    }

    /* Waits */

    HRESULT
    Context::RegisterWait(
        _In_ HANDLE Handle,
        _In_ std::function<HRESULT(ULONG, HANDLE)> Callback,
        _In_ UINT32 Kind,
        _In_ Gen Layout)
    {
        DWORD HandleFlags;

        if (!Handle || Handle == INVALID_HANDLE_VALUE || !GetHandleInformation(Handle, &HandleFlags))
            return Result(RInvalidHandle);
        for (const auto &Entry : m_Waits)
        {
            if (Entry->Handle == Handle)
                return Result(RDuplicate);
        }
        if (Layout == Gen::V1 && m_Waits.size() >= MAXIMUM_WAIT_OBJECTS - 1)
            return Result(RTooManyWaits);

        auto Entry = std::make_shared<WaitEntry>();
        Entry->Handle = Handle;
        Entry->Callback = std::move(Callback);
        Entry->Owner = this;
        Entry->Inline = Kind == 3;

        /* 14393 delivers off-thread waits low and already signaled ones high */
        Entry->Level = Layout == Gen::V1 && (Kind == 1 || m_Integration) ? LOffThreadWait : LCompletions;
        Entry->Pool = CreateThreadpoolWait(PoolWait, Entry.get(), nullptr);
        if (!Entry->Pool)
            return E_OUTOFMEMORY;

        m_Waits.push_back(Entry);
        const DWORD Now = Layout == Gen::V1 && Entry->Level == LOffThreadWait ? WaitForSingleObject(Handle, 0) : WAIT_TIMEOUT;
        if (Now != WAIT_TIMEOUT)
        {
            const ULONG Status = Now == WAIT_OBJECT_0 ? 0 : (Now == WAIT_ABANDONED ? 0x80 : 0xFFFFFFFF);
            Ref<Context> Self(this);
            Post([Self, Entry, Status]() { return Self->DeliverWait(Entry, Status); }, LHigh);
            return S_OK;
        }
        SetThreadpoolWait(Entry->Pool, Handle, nullptr);
        return S_OK;
    }

    HRESULT
    Context::UnregisterWait(
        _In_ HANDLE Handle)
    {
        for (auto Item = m_Waits.begin(); Item != m_Waits.end(); ++Item)
        {
            if ((*Item)->Handle != Handle)
                continue;
            std::shared_ptr<WaitEntry> Entry = *Item;
            m_Waits.erase(Item);
            Entry->Removed = true;
            Unhold Open(m_Lock);
            CloseWait(Entry);
            return S_OK;
        }
        return Result(RNotFound);
    }

    void
    Context::CloseWait(
        _In_ std::shared_ptr<WaitEntry> Entry)
    {
        PTP_WAIT Pool = std::exchange(Entry->Pool, nullptr);
        if (!Pool)
            return;
        SetThreadpoolWait(Pool, nullptr, nullptr);

        /* An inline callback unregistering itself cannot wait for its own completion */
        if (Entry->InlineThread != GetCurrentThreadId())
            WaitForThreadpoolWaitCallbacks(Pool, TRUE);
        CloseThreadpoolWait(Pool);
    }

    VOID CALLBACK
    Context::PoolWait(
        _Inout_ PTP_CALLBACK_INSTANCE Instance,
        _Inout_opt_ PVOID Data,
        _Inout_ PTP_WAIT Item,
        _In_ TP_WAIT_RESULT WaitResult)
    {
        UNREFERENCED_PARAMETER(Instance);

        WaitEntry *Raw = static_cast<WaitEntry *>(Data);
        Context *Owner = Raw->Owner;
        const ULONG Status = WaitResult == WAIT_OBJECT_0 ? 0 : (WaitResult == WAIT_ABANDONED ? 0x80 : 0xFFFFFFFF);

        std::shared_ptr<WaitEntry> Entry;
        {
            Hold Guard(Owner->m_Lock);
            if (Raw->Removed || Owner->m_Stopped)
                return;
            for (const auto &Candidate : Owner->m_Waits)
            {
                if (Candidate.get() == Raw)
                {
                    Entry = Candidate;
                    break;
                }
            }
            if (!Entry)
                return;

            if (!Entry->Inline)
            {
                Ref<Context> Self(Owner);
                Owner->Post([Self, Entry, Status]() { return Self->DeliverWait(Entry, Status); }, Entry->Level);
                return;
            }
        }

        /* WaitRegistration 3 runs the callback right here and re-arms */
        Entry->InlineThread = GetCurrentThreadId();
        CheckCallback(Entry->Callback(0, Entry->Handle));
        Entry->InlineThread = 0;

        Hold Guard(Owner->m_Lock);
        if (!Entry->Removed && Entry->Pool)
            SetThreadpoolWait(Item, Entry->Handle, nullptr);
    }

    HRESULT
    Context::DeliverWait(
        _In_ std::shared_ptr<WaitEntry> Entry,
        _In_ ULONG Status)
    {
        Hold Guard(m_Lock);
        if (Entry->Removed || m_Stopped)
            return S_OK;

        const bool Rearm = Status == 0;
        if (Rearm && m_Nested && Entry->Pool)
            SetThreadpoolWait(Entry->Pool, Entry->Handle, nullptr);

        HRESULT Result;
        {
            Unhold Open(m_Lock);
            Result = Entry->Callback(Status, Entry->Handle);
        }
        CheckCallback(Result);

        if (Entry->Removed)
            return S_OK;
        if (!Rearm)
            UnregisterWait(Entry->Handle);
        else if (!m_Nested && Entry->Pool)
            SetThreadpoolWait(Entry->Pool, Entry->Handle, nullptr);
        return S_OK;
    }

    /* Free-threaded context */

    VOID CALLBACK
    Context::PoolWork(
        _Inout_ PTP_CALLBACK_INSTANCE Instance,
        _Inout_opt_ PVOID Data,
        _Inout_ PTP_WORK Item)
    {
        UNREFERENCED_PARAMETER(Instance);
        UNREFERENCED_PARAMETER(Item);

        Context *Owner = static_cast<Context *>(Data);
        Hold Guard(Owner->m_Lock);
        InterlockedExchange(&Owner->m_DrainPosted, 0);
        if (Owner->m_Draining)
            return;
        Owner->m_Draining = true;
        while (Owner->DispatchOne(FullMask))
        {
        }
        Owner->FlushOutbound();
        Owner->m_Draining = false;
    }

    /* Groups */

    void
    Context::CheckBatchGroups()
    {
        std::vector<Group *> Ready;
        for (Group *Item : m_BatchGroups)
        {
            if (Item->m_Reenable)
                Ready.push_back(Item);
        }
        for (Group *Item : Ready)
        {
            Item->m_Reenable = false;
            Item->SetEnabledLocked(true);
        }
    }

    bool
    Group::Run(
        _In_ Context *Owner)
    {
        HRESULT Status;
        {
            Unhold Open(Owner->Guard());
            Status = m_Handler(&m_Reenable);
        }
        CheckCallback(Status);
        return m_Enabled && m_GroupLevel != LDormant && !m_Disposed;
    }

    void
    Group::Canceled(
        _In_ Context *Owner)
    {
        HRESULT Status;
        {
            Unhold Open(Owner->Guard());
            Status = m_CancelHandler();
        }
        CheckCallback(Status);
    }

    UINT32
    Group::Priority()
    {
        Hold Guard(m_Owner->Guard());
        return LevelToPriority(m_GroupLevel);
    }

    void
    Group::SetPriority(
        _In_ UINT32 Value)
    {
        const ULONG Level = PriorityToLevel(Value);
        Hold Guard(m_Owner->Guard());
        m_GroupLevel = Level;
        UpdateLocked();
    }

    bool
    Group::Enabled()
    {
        Hold Guard(m_Owner->Guard());
        return m_Enabled;
    }

    void
    Group::SetEnabled(
        _In_ bool Value)
    {
        Hold Guard(m_Owner->Guard());
        SetEnabledLocked(Value);
    }

    void
    Group::SetEnabledLocked(
        _In_ bool Value)
    {
        if (m_Enabled == Value)
            return;
        m_Enabled = Value;
        UpdateLocked();
        if (!Value)
            m_Owner->CancelCurrent(this);
    }

    void
    Group::UpdateLocked()
    {
        Context *Owner = m_Owner.Get();

        if (m_Batch && !m_Disposed)
        {
            auto &List = Owner->m_BatchGroups;
            if (std::find(List.begin(), List.end(), this) == List.end())
                List.push_back(this);
        }
        if (m_Enabled && m_GroupLevel != LDormant && !m_Disposed)
            Owner->Schedule(this, m_GroupLevel);
        else
            Owner->Unschedule(this);
    }

    void
    Group::Dispose()
    {
        Hold Guard(m_Owner->Guard());
        m_Disposed = true;
        auto &List = m_Owner->m_BatchGroups;
        List.erase(std::remove(List.begin(), List.end(), this), List.end());
        m_Owner->Unschedule(this);
    }

    /* Module hooks */

    void
    LoopProcessAttach()
    {
        ContextSlot = TlsAlloc();
        HeldSlot = TlsAlloc();
        ProcessGuard = new Lock();

        HMODULE User = GetModuleHandleW(L"user32.dll");
        if (User)
        {
            DispatchNotification = reinterpret_cast<NOTIFY_FN>(GetProcAddress(User, MAKEINTRESOURCEA(2582)));
            QueueStatusReadonly = reinterpret_cast<QUEUE_STATUS_FN>(GetProcAddress(User, MAKEINTRESOURCEA(2541)));
        }
    }

    void
    LoopProcessDetach(
        _In_ bool Terminating)
    {
        Context::ProcessDetach(Terminating);
        if (Terminating)
            return;
        if (AdapterAtom)
            UnregisterClassW(AdapterClass, ModuleInstance);
        if (ContextSlot != TLS_OUT_OF_INDEXES)
            TlsFree(ContextSlot);
        ContextSlot = TLS_OUT_OF_INDEXES;
        const DWORD Held = std::exchange(HeldSlot, TLS_OUT_OF_INDEXES);
        if (Held != TLS_OUT_OF_INDEXES)
            TlsFree(Held);
    }
}
