/*
 * PROJECT:     ReactOS Core Messaging
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Private declarations shared by the CoreUI session, its endpoints and DispatcherQueue
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <winuser.h>
#include <objbase.h>
#include <roapi.h>
#include <roerrorapi.h>

#include <algorithm>
#include <atomic>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "cmabi.hpp"

namespace cm
{
    /* Which binary layout a caller was built against */
    enum class Gen : UCHAR
    {
        V1,
        V2
    };

    /* Status codes the session reports */
    constexpr HRESULT
    Result(
        _In_ ULONG Code)
    {
        return static_cast<HRESULT>(0x87B20800u | Code);
    }

    enum : ULONG
    {
        RAccessDenied = 1,
        RAlreadyInLoop = 2,
        RDuplicate = 3,
        RWrongThread = 4,
        RInvalidDestination = 5,
        RInvalidHandle = 6,
        RNoBoundPort = 7,
        RNotInLoop = 8,
        RNotFound = 9,
        ROutOfResources = 10,
        RProtocol = 12,
        RTooManyWaits = 13,
        RNotOwner = 14,
        RBadCustomId = 18,
        RCannotImpersonate = 23
    };

    inline constexpr HRESULT E_CM_GONE_V2 = static_cast<HRESULT>(0x87B10201);
    inline constexpr HRESULT E_CM_GONE_V1 = static_cast<HRESULT>(0x87B10001);
    inline constexpr HRESULT E_CM_INVALIDOP_V2 = static_cast<HRESULT>(0x87B10202);
    inline constexpr HRESULT E_CM_INVALIDOP_V1 = static_cast<HRESULT>(0x87B10002);
    inline constexpr HRESULT E_CM_CLR_INVALIDOP = static_cast<HRESULT>(0x80131509);

    inline HRESULT
    InvalidOperation(
        _In_ Gen Layout)
    {
        return Layout == Gen::V1 ? E_CM_INVALIDOP_V1 : E_CM_INVALIDOP_V2;
    }

    inline HRESULT
    ObjectGone(
        _In_ Gen Layout)
    {
        return Layout == Gen::V1 ? E_CM_GONE_V1 : E_CM_GONE_V2;
    }

    /* Ends the process the way Windows does when a contract is broken */
    [[noreturn]] void FailFast(_In_ HRESULT Status);

    /* Fails fast when a client callback reports failure */
    inline void
    CheckCallback(
        _In_ HRESULT Status)
    {
        if (FAILED(Status))
            FailFast(Status);
    }

    /* Picks the layout for the module that called an export */
    Gen CallerGeneration(_In_ void *ReturnAddress);

    /* UTC time in 100 ns ticks */
    ULONGLONG UtcNow();

    /* Dispatcher levels, lowest first; higher levels always run first */
    enum Level : ULONG
    {
        LDormant = 0,
        LIdleWait = 1,
        LOffThreadWait = 2,
        LSendLow = 3,
        LLow = 4,
        LSendNormal = 5,
        LSyncOutput = 6,
        LNormal = 7,
        LSyncInput = 8,
        LReceiveNormal = 9,
        LReceiveDeferredNormal = 10,
        LTimeouts = 11,
        LSendHigh = 12,
        LHigh = 13,
        LReceiveHigh = 14,
        LReceiveDeferredHigh = 15,
        LCompletions = 16,
        LevelCount = 17
    };

    inline constexpr ULONG FullMask = 0x1FFFE;
    inline constexpr ULONG SendMask = (1u << LSendLow) | (1u << LSendNormal) | (1u << LSendHigh);

    /* Public priorities: Dormant, Low, SynchronizeOutput, Normal, High */
    inline constexpr UINT32 PriorityNormal = 3;
    inline constexpr UINT32 PriorityHigh = 4;

    bool PriorityValid(_In_ UINT32 Priority);
    ULONG PriorityToLevel(_In_ UINT32 Priority);
    UINT32 LevelToPriority(_In_ ULONG Value);

    /* Run modes of the loop */
    enum : UINT32
    {
        RunUntilExit = 1,
        RunAllIfPresent = 2,
        RunToIdle = 3,
        RunSendOnly = 4,
        RunFlushAtShutdown = 5
    };

    /* CoreUICreateEx flags */
    enum : ULONG
    {
        CreateNoWindow = 0x1,
        CreateFreeThreaded = 0x2,
        CreateManual = 0x4
    };

    /* Exit options of RunUntilExitFlag */
    enum : UINT32
    {
        ExitUrgentOnFlag = 0x1,
        ExitHonorExit = 0x2,
        ExitPropagate = 0x4
    };

    /* Count the locks a thread holds; a dispatch it sends to its own window waits for the last release */
    void ThreadLockEntered();
    void ThreadLockLeft();

    class Lock
    {
    public:
        Lock() { InitializeCriticalSection(&m_Section); }
        ~Lock() { DeleteCriticalSection(&m_Section); }
        Lock(const Lock &) = delete;
        Lock &operator=(const Lock &) = delete;

        void
        Enter()
        {
            EnterCriticalSection(&m_Section);
            ThreadLockEntered();
        }

        void
        Leave()
        {
            LeaveCriticalSection(&m_Section);
            ThreadLockLeft();
        }

    private:
        CRITICAL_SECTION m_Section;
    };

    class Hold
    {
    public:
        explicit Hold(
            _In_ Lock &Target) : m_Target(&Target)
        {
            m_Target->Enter();
        }

        ~Hold()
        {
            if (m_Target)
                m_Target->Leave();
        }

        void
        Release()
        {
            if (m_Target)
                m_Target->Leave();
            m_Target = nullptr;
        }

        Hold(const Hold &) = delete;
        Hold &operator=(const Hold &) = delete;

    private:
        Lock *m_Target;
    };

    /* Leaves a lock for a scope, so callbacks never run under it */
    class Unhold
    {
    public:
        explicit Unhold(
            _In_ Lock &Target) : m_Target(Target)
        {
            m_Target.Leave();
        }

        ~Unhold() { m_Target.Enter(); }

        Unhold(const Unhold &) = delete;
        Unhold &operator=(const Unhold &) = delete;

    private:
        Lock &m_Target;
    };

    /* Intrusive reference counting for internal objects */
    class Shared
    {
    public:
        Shared() = default;
        Shared(const Shared &) = delete;
        Shared &operator=(const Shared &) = delete;

        ULONG AddRef() { return static_cast<ULONG>(InterlockedIncrement(&m_Refs)); }

        ULONG
        Release()
        {
            const LONG Left = InterlockedDecrement(&m_Refs);
            if (Left == 0)
                delete this;
            return static_cast<ULONG>(Left);
        }

    protected:
        virtual ~Shared() = default;

    private:
        volatile LONG m_Refs = 1;
    };

    template <class T>
    class Ref
    {
    public:
        Ref() = default;
        Ref(std::nullptr_t) {}

        Ref(
            _In_opt_ T *Pointer) : m_Pointer(Pointer)
        {
            if (m_Pointer)
                m_Pointer->AddRef();
        }

        Ref(const Ref &Other) : Ref(Other.m_Pointer) {}
        Ref(Ref &&Other) noexcept : m_Pointer(std::exchange(Other.m_Pointer, nullptr)) {}
        ~Ref() { Reset(); }

        Ref &
        operator=(
            Ref Other)
        {
            std::swap(m_Pointer, Other.m_Pointer);
            return *this;
        }

        static Ref
        Adopt(
            _In_opt_ T *Pointer)
        {
            Ref Made;
            Made.m_Pointer = Pointer;
            return Made;
        }

        void
        Reset()
        {
            if (T *Old = std::exchange(m_Pointer, nullptr))
                Old->Release();
        }

        T *Detach() { return std::exchange(m_Pointer, nullptr); }
        T *Get() const { return m_Pointer; }
        T *operator->() const { return m_Pointer; }
        explicit operator bool() const { return m_Pointer != nullptr; }

    private:
        T *m_Pointer = nullptr;
    };

    class Context;
    class Endpoint;
    class Port;
    class Timer;
    class Link;

    /*
     * Something the dispatcher runs at a level, round robin with the others there. Run is called
     * with the context lock held and leaves it around client callbacks; it returns true while the
     * item still has work.
     */
    class Work
    {
    public:
        virtual ~Work() = default;
        virtual bool Run(_In_ Context *Owner) = 0;

        /* The item was canceled while it ran */
        virtual void Canceled(_In_ Context *Owner) { UNREFERENCED_PARAMETER(Owner); }

        /* Keeps the owner of the item alive while it is queued or running */
        virtual void Pin() {}
        virtual void Unpin() {}

    private:
        friend class Context;
        Work *m_Next = nullptr;
        Work *m_Prev = nullptr;
        ULONG m_Level = LDormant;
        bool m_Queued = false;
        bool m_CancelAsked = false;
    };

    /* Calls DeferInvoke and internal code posted at one level, run FIFO */
    class DeferredWork final : public Work
    {
    public:
        bool Run(_In_ Context *Owner) override;
        std::deque<std::function<HRESULT()>> Calls;
    };

    /* Reply slot of SendAndReceive, completed after the receiver handled the message */
    class PingReply final : public Shared
    {
    public:
        PingReply() { Done = CreateEventW(nullptr, TRUE, FALSE, nullptr); }
        ~PingReply() override { if (Done) CloseHandle(Done); }

        void
        Complete(
            _In_ HRESULT Code)
        {
            Status = Code;
            if (Finish)
                Finish(this);
            SetEvent(Done);
        }

        HANDLE Done = nullptr;
        HRESULT Status = S_OK;
        bool Answered = false;
        bool PingOnly = false;
        UINT32 SenderThread = 0;
        std::vector<BYTE> Result;

        /* Transport hook that ships the answer back to another process */
        std::function<void(PingReply *)> Finish;
    };

    /* Inbound message on its way to an endpoint of this context */
    struct Packet
    {
        UINT64 Target = 0;
        UINT32 SenderProcess = 0;
        UINT32 SenderThread = 0;
        GUID Partition = {};
        bool Indirect = false;
        Ref<Port> Arrival;
        Ref<PingReply> Ping;
        std::vector<BYTE> Data;
    };

    class InboxWork final : public Work
    {
    public:
        bool Run(_In_ Context *Owner) override;
        std::deque<Packet> Packets;
    };

    /* Outbound message waiting for the next flush */
    struct Outbound
    {
        UINT64 Target = 0;
        UINT32 Priority = PriorityNormal;
        std::vector<BYTE> Data;
    };

    class SendWork final : public Work
    {
    public:
        bool Run(_In_ Context *Owner) override;
    };

    class TimeoutWork final : public Work
    {
    public:
        bool Run(_In_ Context *Owner) override;
    };

    /* A handle the loop watches for a client */
    struct WaitEntry
    {
        HANDLE Handle = nullptr;
        std::function<HRESULT(ULONG, HANDLE)> Callback;
        PTP_WAIT Pool = nullptr;
        Context *Owner = nullptr;
        ULONG Level = LCompletions;
        bool Removed = false;
        bool Inline = false;
        DWORD InlineThread = 0;
    };

    /* Sender of the message being delivered right now */
    struct CurrentSender
    {
        bool Valid = false;
        SENDER Info = {};
        Ref<Port> Arrival;
        Ref<PingReply> Ping;
    };

    /* Identity table entry */
    struct Slot
    {
        USHORT Unique = 0;
        UCHAR Kind = 0;
        Ref<Endpoint> Target;
        UINT64 Thunk = 0;
    };

    enum : UCHAR
    {
        SlotFree = 0,
        SlotEndpoint = 1,
        SlotThunk = 2,
        SlotReserved = 3
    };

    /* Handle layout: index, uniqueness, remote flag and link */
    inline constexpr UINT64 IdentityMask = 0x1FFFFFFFFFFFull;
    inline constexpr UINT64 RemoteFlag = 0x200000000000ull;
    inline constexpr ULONG LinkShift = 46;
    inline constexpr ULONG SlotLimit = 0x200000;
    inline constexpr ULONG SlotLimitV1 = 4096;
    inline constexpr ULONG LinkLimit = 0x40000;

    inline ULONG HandleIndex(_In_ UINT64 Handle) { return static_cast<ULONG>(Handle & 0x1FFFFF); }
    inline USHORT HandleUnique(_In_ UINT64 Handle) { return static_cast<USHORT>((Handle >> 21) & 0xFFFF); }
    inline ULONG HandleLink(_In_ UINT64 Handle) { return static_cast<ULONG>(Handle >> LinkShift); }

    inline UINT64
    MakeHandle(
        _In_ ULONG Index,
        _In_ USHORT Unique,
        _In_ ULONG LinkId)
    {
        return static_cast<UINT64>(Index) | (static_cast<UINT64>(Unique) << 21) | (static_cast<UINT64>(LinkId) << LinkShift);
    }

    /* 14393 handles pack the same fields in 32 bits */
    UINT32 HandleToV1(_In_ UINT64 Handle);
    UINT64 HandleFromV1(_In_ UINT32 Handle);
    void RouteToV1(_In_ const ROUTE &Route, _Out_ ROUTE_V1 *Out);
    void RouteFromV1(_In_ const ROUTE_V1 &Route, _Out_ ROUTE *Out);

    /*
     * A thread's CoreUI state: its event loop, dispatcher, timers, waits, identities and the
     * sessions handed out for it. It lives until the thread ends; the free-threaded context lives
     * for the process. Unless noted, members are called with Guard() held.
     */
    class Context final : public Shared
    {
    public:
        /* Callable without any lock */
        static Context *Current();
        static HRESULT Acquire(_In_ ULONG Flags, _Outptr_ Context **Out);
        static void ThreadDetach();
        static void ProcessDetach(_In_ bool Terminating);

        DWORD ThreadId() const { return m_ThreadId; }
        ULONG SelfLink() const { return m_SelfLink; }
        UINT64 Tag() const { return m_Tag; }
        bool FreeThreaded() const { return m_FreeThreaded; }
        bool Stopped() const { return m_Stopped; }
        bool ShuttingDown() const { return m_ShuttingDown; }
        bool OnThread() const { return GetCurrentThreadId() == m_ThreadId; }
        bool Nested() const { return m_Nested; }
        Lock &Guard() { return m_Lock; }
        Work *Running() const { return m_Running; }

        /* Dispatcher */
        void Schedule(_In_ Work *Item, _In_ ULONG Level);
        void Unschedule(_In_ Work *Item);
        void CancelCurrent(_In_opt_ Work *Item);
        void Wake(_In_ ULONG Level = LevelCount);
        bool Pending(_In_ ULONG Mask);

        /* Sends the window dispatches the owner thread asked for while it held a lock */
        void FlushUserDispatch();
        HRESULT Post(_In_ std::function<HRESULT()> Call, _In_ ULONG Level);

        /* Loop */
        HRESULT Run(_In_ UINT32 Mode, _In_ UINT32 Options, _In_opt_ const bool *Flag, _In_ Gen Layout);
        HRESULT Exit(_In_ Gen Layout);
        HRESULT UrgentExit();
        HRESULT Wait(_In_ UINT32 Count, _In_reads_opt_(Count) HANDLE *Handles, _In_ UINT32 Timeout, _In_ UINT32 Flags, _Out_opt_ ULONG *Status);
        bool IsRunning() const { return m_LoopState != 0 || m_CoreActive; }
        void AssumeActive() { m_AssumeActive = true; }
        HRESULT IgnoreWindowMessages();
        void EnableNested() { m_Nested = true; }
        void Pause();
        void Resume();
        HRESULT CheckForNewWork(_Out_ bool *Found);
        DWORD DispatchingThread() const { return m_DispatchingThread; }
        bool LoopActive() const;
        bool LoopRunning() const { return m_LoopState != 0; }
        void RegisterCompletionPort(_In_ HANDLE Port, _In_ COMPLETION_FN Callback, _In_ void *Data);
        HRESULT WaitOnOutbound(_In_ UINT32 Timeout, _Out_ bool *Done);

        /* Dispatch callback and watchdog */
        HRESULT RegisterDispatchCallback(_In_ DISPATCH_FN Callback, _In_ void *Data, _In_ int Boost);
        HRESULT UnregisterDispatchCallback(_In_ DISPATCH_FN Callback, _In_ void *Data);
        HRESULT RegisterWatchdog(_In_ WATCHDOG_FN Callback, _In_ void *Data, _In_ INT64 Timeout);
        HRESULT UnregisterWatchdog(_In_ WATCHDOG_FN Callback, _In_ void *Data);

        /* Waits; Kind follows the 14393 WaitRegistration values */
        HRESULT RegisterWait(_In_ HANDLE Handle, _In_ std::function<HRESULT(ULONG, HANDLE)> Callback, _In_ UINT32 Kind, _In_ Gen Layout);
        HRESULT UnregisterWait(_In_ HANDLE Handle);

        /* Timers */
        void ArmTimer(_In_ Timer *Item);
        void DisarmTimer(_In_ Timer *Item);
        bool FireNextTimer();

        /* DispatcherQueue link */
        void SetQueue(_In_opt_ void *Queue, _In_ bool SingleThreaded) { m_Queue = Queue; m_QueueSingleThreaded = SingleThreaded; }
        void *Queue() const { return m_Queue; }

        /* Identities and endpoints */
        HRESULT CreateEndpoint(_In_ std::function<HRESULT(const void *, int)> Handler, _In_opt_ void *Data, _In_opt_ Port *Bound, _Out_opt_ UINT64 *Out, _Out_opt_ Endpoint **Made);
        HRESULT CloseEndpoint(_In_ UINT64 Handle, _In_ UINT32 Flags);
        HRESULT CloseEndpointObject(_In_ Endpoint *Item);
        HRESULT OpenEndpoint(_In_ const ROUTE &Route, _In_ bool Raw, _Out_ UINT64 *Out);
        HRESULT EndpointInfo(_In_ UINT64 Handle, _Out_ ROUTE *Route);
        void EndpointRoute(_In_ Endpoint *Item, _Out_ ROUTE *Route);
        HRESULT EndpointPort(_In_ UINT64 Handle, _Out_ Ref<Port> *Out);
        HRESULT FindTarget(_In_ const ROUTE &Route, _Out_ UINT64 *Out);
        void CountEndpoints(_Out_ int *Used, _Out_ int *Free, _In_ Gen Layout);
        HRESULT ClaimIdentity(_In_ UINT64 Identity, _In_ std::function<HRESULT(const void *, int)> Handler, _In_opt_ void *Data, _Out_ Endpoint **Made);
        HRESULT ReserveIdentity(_Out_ UINT64 *Identity);
        void ReleaseIdentity(_In_ UINT64 Identity);
        void *EndpointData(_In_ UINT64 Identity);
        HRESULT ConnectionStatus(_In_ UINT64 Handle);
        Ref<Endpoint> LookupEndpoint(_In_ UINT64 Handle);
        UCHAR SlotKind(_In_ UINT64 Handle);

        /* Sending */
        HRESULT Send(_In_ UINT64 Handle, _In_ UINT32 Priority, _In_reads_bytes_opt_(Size) const void *Data, _In_ UINT32 Size, _In_ bool Trusted);
        HRESULT SendInPlace(_In_ UINT64 Handle, _In_ UINT32 Priority, _In_ UINT32 Size, _Outptr_opt_ void **Data, _Out_opt_ bool *NeedsFlush);
        HRESULT CancelSendInPlace(_In_ const void *Data);
        HRESULT FlushMessage(_In_ const void *Data);
        void FlushOutbound();
        HRESULT ResolveTarget(_In_ UINT64 Handle, _In_ bool Trusted, _Out_ UINT64 *Target);
        HRESULT SendAndReceive(_In_ UINT64 Handle, _In_reads_bytes_opt_(Size) const void *Data, _In_ UINT32 Size, _Out_writes_bytes_opt_(ReplySize) void *Reply, _In_ UINT32 ReplySize);
        HRESULT SetPendingPingResult(_In_reads_bytes_opt_(Size) const void *Data, _In_ UINT32 Size, _In_ Gen Layout);
        HRESULT PingAndWait(_In_ UINT64 Handle, _Out_writes_bytes_opt_(ReplySize) void *Reply, _In_ UINT32 ReplySize);
        const CurrentSender &Sender() const { return m_Sender; }

        /* Callable without the lock: queues a message for this context's thread */
        void Deliver(_In_ Packet &&Message, _In_ ULONG Level);

        /* Listeners and components */
        HRESULT AddListener(_In_ ISessionListener *Listener, _In_ Gen Layout);
        HRESULT RemoveListener(_In_ ISessionListener *Listener);
        void NotifyLinkClosed(_In_ const ROUTE &Route);
        HRESULT RegisterComponents(_In_opt_ IUnknown *Components, _In_ HANDLER_FN Handler, _In_opt_ void *Data, _Out_ Endpoint **Made);

        /* Ports and clients */
        void AddPort(_In_ Port *Item);
        void RemovePort(_In_ Port *Item);
        HRESULT DisconnectClient(_In_ UINT32 ProcessId, _In_ UINT32 ThreadId);
        HRESULT QueueDisconnect(_In_ UINT32 ProcessId, _In_ UINT32 ThreadId);

        /* Session objects handed out for each layout; the context keeps weak pointers */
        IUnknown *CachedFace(_In_ Gen Layout) const { return m_Faces[Layout == Gen::V1 ? 0 : 1]; }
        void SetCachedFace(_In_ Gen Layout, _In_opt_ IUnknown *Face) { m_Faces[Layout == Gen::V1 ? 0 : 1] = Face; }

        /* Per-session singletons other modules hang off the context */
        IUnknown *Extra(_In_ ULONG Index) const { return m_Extras[Index]; }
        void SetExtra(_In_ ULONG Index, _In_opt_ IUnknown *Object);

        HANDLE AvailableEvent() const { return m_WakeEvent; }

    private:
        friend class DeferredWork;
        friend class InboxWork;
        friend class SendWork;
        friend class TimeoutWork;
        friend class Timer;

        Context(_In_ ULONG Flags, _In_ bool FreeThreaded);
        ~Context() override;

        HRESULT Start();
        void Stop();

        void Absorb();
        Work *PickLocked(_In_ ULONG Mask);
        bool DispatchOne(_In_ ULONG Mask);
        void RunCore(_In_ ULONG Mask, _In_ bool Block);
        void RunPump();
        void BlockCore(_In_ bool Pump);
        void PumpMessages();
        void WaitWhilePaused(_In_ bool Pump);
        void DispatchFromWindow(_In_ ULONG Kind);
        void RequestUserDispatch(_In_ ULONG Level);
        void IssueUserDispatch(_In_ ULONG Kind);
        void ScheduleInputDispatch(_In_ bool ByPost);
        void UserDispatchFailed(_In_ DWORD Error);
        void ReviveUserDispatch();
        bool InputPending() const;
        bool CanExit() const { return m_LoopState == 1 && m_Mode == RunUntilExit; }
        void DoExit(_In_ bool Urgent);
        void CheckExitFlag();
        void CheckBatchGroups();
        DWORD CallDispatchCallback(_In_ bool Dispatching);
        void ArmPoolTimerLocked();
        void StartWatchdog();
        void StopWatchdog();
        HRESULT DeliverWait(_In_ std::shared_ptr<WaitEntry> Entry, _In_ ULONG Status);
        void CloseWait(_In_ std::shared_ptr<WaitEntry> Entry);
        HRESULT AllocateSlot(_Out_ ULONG *Index);
        void FreeSlot(_In_ ULONG Index);
        Slot *FindSlot(_In_ UINT64 Handle);
        void Dispatch(_In_ Packet &Message);
        HRESULT SendNow(_In_ UINT64 Target, _In_ UINT32 Priority, _In_reads_bytes_opt_(Size) const void *Data, _In_ UINT32 Size, _In_opt_ PingReply *Ping);
        void ScheduleSend(_In_ UINT32 Priority);

        static LRESULT CALLBACK WindowProc(_In_ HWND Window, _In_ UINT Message, _In_ WPARAM WParam, _In_ LPARAM LParam);
        static VOID CALLBACK PoolTimer(_Inout_ PTP_CALLBACK_INSTANCE Instance, _Inout_opt_ PVOID Data, _Inout_ PTP_TIMER Item);
        static VOID CALLBACK PoolWait(_Inout_ PTP_CALLBACK_INSTANCE Instance, _Inout_opt_ PVOID Data, _Inout_ PTP_WAIT Item, _In_ TP_WAIT_RESULT WaitResult);
        static VOID CALLBACK PoolWork(_Inout_ PTP_CALLBACK_INSTANCE Instance, _Inout_opt_ PVOID Data, _Inout_ PTP_WORK Item);
        static VOID CALLBACK WatchdogFired(_Inout_ PTP_CALLBACK_INSTANCE Instance, _Inout_opt_ PVOID Data, _Inout_ PTP_TIMER Item);

        Lock m_Lock;
        DWORD m_ThreadId = 0;
        ULONG m_Flags = 0;
        bool m_FreeThreaded = false;
        bool m_Stopped = false;
        bool m_ShuttingDown = false;
        bool m_Integration = true;
        HWND m_Window = nullptr;
        HANDLE m_WakeEvent = nullptr;
        volatile LONG m_DrainPosted = 0;

        /* Window dispatches: kinds in flight, kinds waiting for the owner to drop its locks */
        volatile LONG m_UserScheduled = 0;
        volatile LONG m_UserDue = 0;
        ULONG m_UserKind = 0;
        ULONG m_UserDepth = 0;
        ULONG m_UserDeferred = 0;
        bool m_UserAgain = false;
        bool m_UserFlushing = false;
        bool m_InputByPost = false;
        bool m_InputRetry = false;

        /* Cross-thread inbox, guarded by its own leaf lock */
        Lock m_InboxLock;
        std::deque<std::pair<Packet, ULONG>> m_Incoming;
        volatile LONG m_IncomingCount = 0;

        /* Dispatcher state */
        Work *m_Heads[LevelCount] = {};
        ULONG m_PendingMask = 0;
        Work *m_Running = nullptr;
        DeferredWork m_Deferred[LevelCount];
        InboxWork m_Inbox[LevelCount];
        SendWork m_SendWork[3];
        TimeoutWork m_TimeoutWork;

        /* Loop state */
        UINT32 m_LoopState = 0;
        UINT32 m_Mode = 0;
        UINT32 m_ExitOptions = 0;
        const bool *m_ExitFlag = nullptr;
        ULONG m_RunDepth = 0;
        bool m_Urgent = false;
        bool m_IgnoredExit = false;
        bool m_ExitedForFlag = false;
        bool m_PropagatePosted = false;
        bool m_Nested = false;
        bool m_CoreActive = false;
        bool m_AssumeActive = false;
        bool m_RecentlyActive = false;
        bool m_WaitInside = false;
        bool m_EverRan = false;
        bool m_WindowDispatch = false;
        LONG m_PauseCount = 0;
        bool m_ExitOnResume = false;
        DWORD m_DispatchingThread = 0;
        bool m_NewWork = false;

        /* Dispatch callback */
        DISPATCH_FN m_DispatchCallback = nullptr;
        void *m_DispatchData = nullptr;
        int m_Boost = 0x7FFFFFFF;
        ULONGLONG m_CallbackDue = MAXULONGLONG;

        /* Watchdog */
        WATCHDOG_FN m_Watchdog = nullptr;
        void *m_WatchdogData = nullptr;
        INT64 m_WatchdogTimeout = 0;
        PTP_TIMER m_WatchdogTimer = nullptr;

        /* Completion port of RegisterThreadCompletionHandler */
        HANDLE m_CompletionPort = nullptr;
        COMPLETION_FN m_CompletionCallback = nullptr;
        void *m_CompletionData = nullptr;

        /* Timers, ordered by due time then by arming order */
        std::map<std::pair<ULONGLONG, ULONGLONG>, Timer *> m_Timers;
        ULONGLONG m_TimerSequence = 0;
        PTP_TIMER m_PoolTimer = nullptr;

        /* Waits */
        std::vector<std::shared_ptr<WaitEntry>> m_Waits;

        /* Free-threaded drain */
        PTP_WORK m_PoolWork = nullptr;
        bool m_Draining = false;

        /* Batch groups that want a re-enable at the next yield point */
        std::vector<class Group *> m_BatchGroups;

        /* Identities */
        ULONG m_SelfLink = 0;
        UINT64 m_Tag = 0;
        std::vector<Slot> m_Slots;
        std::vector<ULONG> m_FreeSlots;
        ULONG m_UsedSlots = 0;
        USHORT m_NextUnique = 1;
        std::deque<Outbound> m_Outbound;
        const void *m_LastInPlace = nullptr;
        CurrentSender m_Sender;

        std::vector<std::pair<Ref<ISessionListener>, Gen>> m_Listeners;
        Ref<Endpoint> m_Components;
        IUnknown *m_ComponentObject = nullptr;
        std::vector<Port *> m_Ports;
        std::vector<std::pair<UINT32, UINT32>> m_Disconnects;

        IUnknown *m_Faces[2] = {};
        IUnknown *m_Extras[4] = {};
        void *m_Queue = nullptr;
        bool m_QueueSingleThreaded = false;

        friend class Group;
    };

    /* Slots of Context::Extra */
    enum : ULONG
    {
        ExtraCoalescer = 0,
        ExtraRegistrarV1 = 1,
        ExtraRegistrarV2 = 2
    };

    /* Timer of a context; ticks are 100 ns units of UTC time */
    class Timer final : public Shared
    {
    public:
        Timer(
            _In_ Context *Owner,
            _In_ std::function<HRESULT()> Callback,
            _In_ Gen Layout) : m_Owner(Owner), m_Callback(std::move(Callback)), m_Layout(Layout)
        {
            m_Order = static_cast<ULONG>(InterlockedIncrement(&Made));
        }

        HRESULT SetRelative(_In_ INT64 Delay, _In_ INT64 Period);
        HRESULT SetAbsolute(_In_ const FILETIME &Due, _In_ INT64 Period);
        void Cancel();
        bool Active() const { return m_Active; }
        bool Repeating() const { return m_Repeating; }
        void SetRepeating(_In_ bool Value) { m_Repeating = Value; }
        INT64 RepeatTicks() const { return m_RepeatTicks; }
        HRESULT SetRepeatTicks(_In_ INT64 Value);
        INT64 DelayTicks() const { return m_DelayTicks; }
        HRESULT SetDelayTicks(_In_ INT64 Value);
        Context *Owner() const { return m_Owner.Get(); }

        /* Runs the callback and arms the next period; lock held */
        void Fire();

    private:
        friend class Context;

        void CancelLocked();
        void Rearm();

        Ref<Context> m_Owner;
        std::function<HRESULT()> m_Callback;
        Gen m_Layout;
        bool m_Active = false;
        bool m_Armed = false;
        bool m_Repeating = false;
        bool m_Relative = true;
        INT64 m_RepeatTicks = 0;
        INT64 m_DelayTicks = 0;
        ULONGLONG m_Due = 0;
        ULONGLONG m_Key = 0;
        ULONG m_Generation = 0;

        /* Creation order, which is the order the loop polls timer waits in */
        ULONG m_Order = 0;
        static inline volatile LONG Made = 0;
    };

    /* Dispatch group: its handler runs while it is enabled at a priority above Dormant */
    class Group final : public Shared, public Work
    {
    public:
        Group(
            _In_ Context *Owner,
            _In_ std::function<HRESULT(bool *)> Handler,
            _In_ std::function<HRESULT()> CancelHandler,
            _In_ bool Batch) : m_Owner(Owner), m_Handler(std::move(Handler)), m_CancelHandler(std::move(CancelHandler)), m_Batch(Batch)
        {
        }

        bool Run(_In_ Context *Owner) override;
        void Canceled(_In_ Context *Owner) override;
        void Pin() override { AddRef(); }
        void Unpin() override { Release(); }

        UINT32 Priority();
        void SetPriority(_In_ UINT32 Priority);
        bool Enabled();
        void SetEnabled(_In_ bool Enabled);
        void Dispose();
        Context *Owner() const { return m_Owner.Get(); }

    private:
        friend class Context;

        void UpdateLocked();
        void SetEnabledLocked(_In_ bool Enabled);

        Ref<Context> m_Owner;
        std::function<HRESULT(bool *)> m_Handler;
        std::function<HRESULT()> m_CancelHandler;
        bool m_Batch;
        bool m_Enabled = false;
        bool m_Reenable = false;
        bool m_Disposed = false;
        ULONG m_GroupLevel = LDormant;
    };

    /* Endpoint: a handler for messages addressed to one identity of a context */
    class Endpoint final : public Shared
    {
    public:
        Endpoint(
            _In_ Context *Owner,
            _In_ std::function<HRESULT(const void *, int)> Handler,
            _In_opt_ void *Data,
            _In_opt_ Port *Bound) : m_Owner(Owner), m_Handler(std::move(Handler)), m_Port(Bound), m_Data(Data)
        {
        }

        Context *Owner() const { return m_Owner.Get(); }
        Port *Bound() const { return m_Port.Get(); }
        UINT64 Handle() const { return m_Handle; }
        bool Closed() const { return m_Closed; }
        void *Data() const { return m_Data; }

    private:
        friend class Context;

        Ref<Context> m_Owner;
        std::function<HRESULT(const void *, int)> m_Handler;
        Ref<Port> m_Port;
        void *m_Data = nullptr;
        UINT64 m_Handle = 0;
        bool m_Closed = false;
    };

    /*
     * A process-wide link a handle names in its top bits: a context of this process, or a peer
     * thread in another process reached through the transport.
     */
    class Link final : public Shared
    {
    public:
        ULONG Id = 0;
        Ref<Context> Local;
        UINT32 ProcessId = 0;
        UINT32 ThreadId = 0;
        UINT64 Tag = 0;
        GUID PortId = {};
        GUID Partition = {};
        HRESULT Status = S_OK;

        /* Link bits of the peer's own numbering */
        UINT64 PeerBase = 0;

        /* Receive port the peer's replies arrive on, for OpenPort and GetMessagePort */
        Ref<Port> Reverse;

        /* Transport connection state, owned by transport.cpp */
        Shared *Remote = nullptr;

        ~Link() override
        {
            if (Remote)
                Remote->Release();
        }
    };

    /* Process link table; callable without any context lock */
    ULONG RegisterLink(_In_ Link *Item);
    Ref<Link> FindLink(_In_ ULONG Id);
    Ref<Link> FindLinkByTag(_In_ UINT32 ProcessId, _In_ UINT64 Tag, _In_ const GUID &PortId);
    void RemoveLink(_In_ ULONG Id);

    /* Receive port endpoints bind to; cross-process peers reach them through the transport */
    class Port final : public Shared
    {
    public:
        Port(
            _In_ Context *Owner,
            _In_ UINT32 Kind) : m_Owner(Owner), m_Kind(Kind)
        {
            CoCreateGuid(&m_Id);
        }

        Context *Owner() const { return m_Owner.Get(); }
        const GUID &Id() const { return m_Id; }
        void SetId(_In_ const GUID &Id) { m_Id = Id; }
        UINT32 Kind() const { return m_Kind; }

        bool HighPriority() const { return m_High; }
        void SetHighPriority(_In_ bool Value) { m_High = Value; }
        bool OffThreadWait() const { return m_OffThread; }
        void SetOffThreadWait(_In_ bool Value) { m_OffThread = Value; }
        bool Reverse() const { return m_Reverse; }
        void SetReverse(_In_ bool Value) { m_Reverse = Value; }
        bool Disposed() const { return m_Disposed; }

        HRESULT AddListener(_In_ IPortListener *Listener);
        HRESULT RemoveListener(_In_ IPortListener *Listener);

        /* Called by the transport from any thread; listener calls are posted to the owner */
        void PeerConnected(_In_ UINT32 ProcessId, _In_ UINT32 ThreadId);
        void PeerDisconnected(_In_ UINT32 ProcessId, _In_ UINT32 ThreadId);

        /* Revokes the name and closes the listening side */
        void Close();

        /* Transport server state, owned by transport.cpp */
        Shared *Server = nullptr;

        /* Link a reverse port answers on */
        ULONG ReverseLink = 0;

        /* Name the port was published under */
        std::wstring Name;
        UINT32 NameScope = 0;

    private:
        ~Port() override;

        Ref<Context> m_Owner;
        GUID m_Id = {};
        UINT32 m_Kind = 0;
        bool m_High = false;
        bool m_OffThread = false;
        bool m_Reverse = false;
        bool m_Disposed = false;
        Lock m_ListenerLock;
        std::vector<Ref<IPortListener>> m_Listeners;
    };

    /*
     * Registrar, owned by registrar.cpp. Names map to routes kept by the CoreMessagingRegistrar
     * service, or by a test registrar a process routed itself to.
     */
    HRESULT RegistrarPublish(_In_ PCWSTR Name, _In_ UINT32 Scope, _In_ const ROUTE &Route);
    HRESULT RegistrarRevoke(_In_ PCWSTR Name, _In_ UINT32 Scope, _In_ const ROUTE &Owner);
    HRESULT RegistrarFind(_In_ PCWSTR Name, _In_ UINT32 Scope, _In_ UINT32 ProcessId, _In_ UINT32 Timeout, _Out_ ROUTE *Route);
    void RegistrarContextGone(_In_ UINT32 ThreadId, _In_ UINT64 Tag);
    HRESULT ConnectSessionRegistrar();
    HRESULT CreateRegistrarFace(_In_ Context *Owner, _In_ Gen Layout, _Outptr_ IUnknown **Out);

    /* Cross-process transport, owned by transport.cpp; callable without context locks */
    HRESULT TransportListen(_In_ Port *Item, _In_opt_ PSECURITY_DESCRIPTOR Sd);
    void TransportClose(_In_ Port *Item);
    HRESULT TransportConnect(_In_ Context *Caller, _In_ const ROUTE &Route, _Out_ Ref<Link> *Out);
    HRESULT TransportSend(_In_ Context *Caller, _In_ Link *Peer, _In_ UINT64 Target, _In_reads_bytes_opt_(Size) const void *Data, _In_ UINT32 Size, _In_opt_ PingReply *Ping);
    void TransportDisconnect(_In_ Port *Item, _In_ UINT32 ProcessId, _In_ UINT32 ThreadId);
    HRESULT TransportImpersonate(_In_ const CurrentSender &Sender);
    HRESULT TransportWaitOutbound(_In_ UINT32 Timeout, _Out_ bool *Done);
    HRESULT TransportReserveIdentity(_In_ Context *Caller, _In_ Link *Peer, _Out_ UINT64 *Identity);
    void TransportReleaseIdentity(_In_ Link *Peer, _In_ UINT64 Identity);

    /* Conversations, owned by conversation.cpp */
    enum : UINT32
    {
        JoinServer = 0,
        JoinNamedServer = 1,
        JoinClient = 2,
        JoinManualClient = 3,
        JoinEagerClient = 4,
        JoinCreateV1 = 5,
        JoinConnectV1 = 6
    };

    struct JOIN_REQUEST
    {
        UINT32 Method;
        Gen Layout;
        PCWSTR Name;
        PCWSTR ServerName;
        Port *Bound;
        SCOPE Scope;
        UINT32 Owner;
        UINT32 Style;
        UINT32 Mode;
        IUnknown *Host;
        UINT32 *PeerId;
        UINT32 *HubItem;
        UINT64 *UniqueId;
    };

    HRESULT JoinConversation(_In_ Context *Owner, _In_ const JOIN_REQUEST &Request, _Outptr_ IUnknown **Out);

    /* Disposes the conversations of a context that is shutting down; called without its lock */
    void ConversationContextGone(_In_ Context *Owner);

    /* Session objects for callers, owned by faces.cpp */
    HRESULT CreateSessionFace(_In_ Context *Owner, _In_ Gen Layout, _Outptr_ IUnknown **Out);
    bool SessionFromFace(_In_opt_ IUnknown *Face, _Out_ Context **Owner, _Out_ Gen *Layout);
    Port *PortFromFace(_In_opt_ IUnknown *Face);
    HRESULT CreatePortFace(_In_ Port *Item, _In_ Gen Layout, _Outptr_ IUnknown **Out);

    extern HINSTANCE ModuleInstance;
    extern volatile LONG SessionCreated;
    extern bool UserIntegrationDisabled;
}
