/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     SmFx hierarchical state machine engine
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <ntddk.h>
#include <smfx.h>

namespace SmFx
{

/* Reads as "SmFx" in pool dumps */
static const ULONG SmFxDefaultPoolTag = 'xFmS';
static const uint8_t SmFxDefaultStackSize = 16;
static const ULONG SmFxQueueCapacity = 16;
static const uint8_t SmFxNoLevel = 0xFF;

template<typename E>
static
inline
uint32_t
SmFxBits(
    _In_ E Value)
{
    return static_cast<uint32_t>(Value);
}

/** Pool allocated engine instance. The owning StateMachineEngine only keeps a pointer to it. */
struct StateMachineEngine::MachineRuntime
{
    /** Which thread, if any, currently drives the machine. */
    enum class RunState : uint8_t
    {
        Uninitialized = 0,
        Idle,
        Running,
        WorkerQueued,
        TimerWait,
        Finished,
    };

    enum class StepKind : uint8_t
    {
        None = 0,
        Unhandled,
        External,
        Internal,
        Deferred,
        Pop,
        Push,
    };

    /** A resolved handler for one event, or a pending push. */
    struct STEP
    {
        StepKind Kind;
        EventIndex Event;
        uint8_t Level;
        union
        {
            const EXTERNAL_TRANSITION* External;
            const INTERNAL_TRANSITION* Internal;
            const POP_TRANSITION* Pop;
            const SUBMACHINE_SPECIFICATION* Submachine;
        };
    };

    enum class StepResult : uint8_t
    {
        Done,
        EnterTop,
        NeedWorker,
        WaitTimer,
    };

    enum class QueueResult : uint8_t
    {
        Added,
        Moved,
        Dropped,
        Full,
    };

    STATE_MACHINE_ENGINE_CONFIG Config;
    const STATE_MACHINE_SPECIFICATION* Spec;
    StateMachineEngine* Engine;
    ULONG PoolTag;
    KSPIN_LOCK Lock;
    KIRQL LockIrql;
    RunState Ownership;
    PIO_WORKITEM WorkItem;
    StateIndex* Stack;
    uint8_t StackCapacity;
    uint8_t Depth;
    bool IsTopExited;
    bool IsOnWorker;
    KIRQL RunIrql;
    EventIndex TimerFiredEvent;
    STEP Resume;
    EventIndex Queue[SmFxQueueCapacity];
    ULONG QueueHead;
    ULONG QueueCount;

    static IO_WORKITEM_ROUTINE WorkerRoutine;

    void
    AcquireLock();

    void
    ReleaseLock();

    const STATE_SPECIFICATION&
    StateAt(
        _In_ StateIndex Index) const;

    StateIndex
    TopState() const;

    EventId
    IdOfEvent(
        _In_ EventIndex Event) const;

    StateId
    IdOfState(
        _In_ StateIndex Index) const;

    void
    LogTransition(
        _In_ TransitionType Type,
        _In_ StateIndex Source,
        _In_ EventIndex Event,
        _In_ StateIndex Target);

    void
    ReportException(
        _In_ MachineException Exception,
        _In_ EventIndex Event,
        _In_ StateIndex Index);

    void
    FindHandler(
        _In_ EventIndex Event,
        _Out_ STEP* Step) const;

    bool
    MustDefer(
        _In_ uint32_t Flags) const;

    bool
    ExitTop(
        _In_ const STEP& Cause);

    StepResult
    UnwindTo(
        _In_ const STEP& Step);

    StepResult
    RunStep(
        _Inout_ STEP* Step);

    StepResult
    RunPop(
        _Inout_ STEP* Step);

    StepResult
    RunPush(
        _In_ const STEP& Step);

    StepResult
    EnterTop();

    ULONG
    QueueSlot(
        _In_ ULONG Position) const;

    bool
    FindQueued(
        _In_ EventIndex Event,
        _Out_ ULONG* Position) const;

    void
    RemoveQueued(
        _In_ ULONG Position);

    bool
    AppendQueued(
        _In_ EventIndex Event);

    QueueResult
    AddEvent(
        _In_ EventIndex Event);

    bool
    TakeNext(
        _Out_ STEP* Step);

    bool
    TakeQueued(
        _In_ EventIndex Event);

    void
    PurgeQueued(
        _In_ const EventIndex* List,
        _In_ StateIndex PurgingState);

    void
    Drain(
        _In_ bool ResumeFirst);

    void
    Settle(
        _In_ StepResult Result);

    void
    Post(
        _In_ EventIndex Event);

    void
    Start();

    void
    Teardown(
        _In_ bool Notify);
};

typedef StateMachineEngine::MachineRuntime SMFX_RUNTIME;

/** Returns the slot array entry for one slot type, or nullptr if the state lacks it. */
static
const void*
SmFxFindSlot(
    _In_ const STATE_SPECIFICATION& State,
    _In_ StateSlotType Type)
{
    uint32_t Mask = SmFxBits(State.Slots);
    uint32_t Bit = SmFxBits(Type);
    ULONG Position = 0;

    if ((Mask & Bit) == 0)
        return nullptr;

    for (uint32_t Lower = 1; Lower < Bit; Lower <<= 1)
    {
        if ((Mask & Lower) != 0)
            Position++;
    }

    return State.SlotArray[Position];
}

/** Searches a zero terminated transition table for an event. */
template<typename T>
static
const T*
SmFxFindEntry(
    _In_opt_ const void* Table,
    _In_ EventIndex Event)
{
    const T* Entry = static_cast<const T*>(Table);

    if (Entry == nullptr)
        return nullptr;

    for (; Entry->Event != 0; Entry++)
    {
        if (Entry->Event == Event)
            return Entry;
    }

    return nullptr;
}

static
bool
SmFxListHasEvent(
    _In_opt_ const EventIndex* List,
    _In_ EventIndex Event)
{
    if (List == nullptr)
        return false;

    for (; *List != 0; List++)
    {
        if (*List == Event)
            return true;
    }

    return false;
}

void
SMFX_RUNTIME::AcquireLock()
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&Lock, &OldIrql);
    LockIrql = OldIrql;
}

void
SMFX_RUNTIME::ReleaseLock()
{
    KeReleaseSpinLock(&Lock, LockIrql);
}

const STATE_SPECIFICATION&
SMFX_RUNTIME::StateAt(
    _In_ StateIndex Index) const
{
    return Spec->StateTable[Index];
}

StateIndex
SMFX_RUNTIME::TopState() const
{
    if (Depth == 0)
        return 0;

    return Stack[Depth - 1];
}

EventId
SMFX_RUNTIME::IdOfEvent(
    _In_ EventIndex Event) const
{
    if (Event == 0)
        return 0;

    return Spec->EventTable[Event].Id;
}

StateId
SMFX_RUNTIME::IdOfState(
    _In_ StateIndex Index) const
{
    if (Index == 0)
        return 0;

    return Spec->StateTable[Index].Id;
}

void
SMFX_RUNTIME::LogTransition(
    _In_ TransitionType Type,
    _In_ StateIndex Source,
    _In_ EventIndex Event,
    _In_ StateIndex Target)
{
    if (Config.logTransitionCallback == nullptr)
        return;

    Config.logTransitionCallback(Config.context,
                                 Type,
                                 IdOfState(Source),
                                 IdOfEvent(Event),
                                 IdOfState(Target));
}

void
SMFX_RUNTIME::ReportException(
    _In_ MachineException Exception,
    _In_ EventIndex Event,
    _In_ StateIndex Index)
{
    if (Config.logExceptionCallback == nullptr)
        return;

    Config.logExceptionCallback(Config.context, Exception, IdOfEvent(Event), IdOfState(Index));
}

/**
 * Walks the stack from the top state down. Each state is checked for external, internal,
 * deferred and pop entries in that order. A Sync state ends the walk.
 */
void
SMFX_RUNTIME::FindHandler(
    _In_ EventIndex Event,
    _Out_ STEP* Step) const
{
    RtlZeroMemory(Step, sizeof(*Step));
    Step->Kind = StepKind::Unhandled;
    Step->Event = Event;
    Step->Level = SmFxNoLevel;

    for (ULONG Level = Depth; Level > 0; Level--)
    {
        const STATE_SPECIFICATION& State = StateAt(Stack[Level - 1]);
        const EXTERNAL_TRANSITION* External;
        const INTERNAL_TRANSITION* Internal;
        const POP_TRANSITION* Pop;
        const void* Deferred;

        External = SmFxFindEntry<EXTERNAL_TRANSITION>(
            SmFxFindSlot(State, StateSlotType::ExternalTransitions), Event);
        if (External != nullptr)
        {
            Step->Kind = StepKind::External;
            Step->Level = static_cast<uint8_t>(Level - 1);
            Step->External = External;
            return;
        }

        Internal = SmFxFindEntry<INTERNAL_TRANSITION>(
            SmFxFindSlot(State, StateSlotType::InternalTransitions), Event);
        if (Internal != nullptr)
        {
            Step->Kind = StepKind::Internal;
            Step->Level = static_cast<uint8_t>(Level - 1);
            Step->Internal = Internal;
            return;
        }

        Deferred = SmFxFindSlot(State, StateSlotType::DeferredEvents);
        if (SmFxListHasEvent(static_cast<const EventIndex*>(Deferred), Event))
        {
            Step->Kind = StepKind::Deferred;
            Step->Level = static_cast<uint8_t>(Level - 1);
            return;
        }

        Pop = SmFxFindEntry<POP_TRANSITION>(
            SmFxFindSlot(State, StateSlotType::PopTransitions), Event);
        if (Pop != nullptr)
        {
            Step->Kind = StepKind::Pop;
            Step->Level = static_cast<uint8_t>(Level - 1);
            Step->Pop = Pop;
            return;
        }

        if (State.Type == StateType::Sync)
            return;
    }
}

/** True when the flags cannot be honored on the thread that is running the machine. */
bool
SMFX_RUNTIME::MustDefer(
    _In_ uint32_t Flags) const
{
    bool IsNeeded = false;

    if ((Flags & SmFxBits(StateFlags::RequiresDedicatedThread)) != 0 && !IsOnWorker)
        IsNeeded = true;

    if ((Flags & SmFxBits(StateFlags::RequiresPassiveLevel)) != 0 && RunIrql != PASSIVE_LEVEL)
        IsNeeded = true;

    if (IsNeeded && WorkItem == nullptr)
    {
        /* The generator only clears isWorkerRequired when no state has these flags */
        ASSERT(WorkItem != nullptr);
        return false;
    }

    return IsNeeded;
}

/**
 * Runs the stop timer operation of the top state once per visit. Returns false when the
 * timer could not be stopped and the engine has to wait for its fired event first.
 */
bool
SMFX_RUNTIME::ExitTop(
    _In_ const STEP& Cause)
{
    const STOP_TIMER_ON_EXIT_DETAILS* Details;

    if (IsTopExited)
        return true;

    IsTopExited = true;

    Details = static_cast<const STOP_TIMER_ON_EXIT_DETAILS*>(
        SmFxFindSlot(StateAt(TopState()), StateSlotType::StopTimerOnExit));
    if (Details == nullptr || Details->TimerFiredEvent == Cause.Event)
        return true;

    if (Details->StopTimer(Config.context) == StopTimerResult::Stopped)
        return true;

    Resume = Cause;
    TimerFiredEvent = Details->TimerFiredEvent;
    return false;
}

/** Pops every state above the level that owns the handler. */
SMFX_RUNTIME::StepResult
SMFX_RUNTIME::UnwindTo(
    _In_ const STEP& Step)
{
    while (Depth > Step.Level + 1u)
    {
        StateIndex Caller = (Depth > 1) ? Stack[Depth - 2] : 0;

        if (!ExitTop(Step))
            return StepResult::WaitTimer;

        LogTransition(TransitionType::ImplicitPop, TopState(), Step.Event, Caller);
        Depth--;
        Stack[Depth] = 0;
        IsTopExited = false;
    }

    return StepResult::Done;
}

SMFX_RUNTIME::StepResult
SMFX_RUNTIME::RunStep(
    _Inout_ STEP* Step)
{
    StepResult Result;
    StateIndex Target;

    switch (Step->Kind)
    {
        case StepKind::Unhandled:
            ReportException(MachineException::UnhandledEvent, Step->Event, TopState());
            return StepResult::Done;

        case StepKind::External:
        {
            Result = UnwindTo(*Step);
            if (Result != StepResult::Done)
                return Result;

            if (!ExitTop(*Step))
                return StepResult::WaitTimer;

            Target = Step->External->Target;
            if (MustDefer(SmFxBits(StateAt(Target).Flags)))
            {
                Resume = *Step;
                return StepResult::NeedWorker;
            }

            LogTransition(TransitionType::External, TopState(), Step->Event, Target);
            Stack[Depth - 1] = Target;
            IsTopExited = false;
            return StepResult::EnterTop;
        }

        case StepKind::Internal:
        {
            /* Internal handlers at a lower level leave the states above them untouched */
            if (Step->Internal->Action == nullptr)
            {
                LogTransition(TransitionType::Ignored,
                              TopState(),
                              Step->Event,
                              Stack[Step->Level]);
                return StepResult::Done;
            }

            if (MustDefer(SmFxBits(Step->Internal->Flags)))
            {
                Resume = *Step;
                return StepResult::NeedWorker;
            }

            LogTransition(TransitionType::Internal, TopState(), Step->Event, Stack[Step->Level]);
            Step->Internal->Action(Config.context);
            return StepResult::Done;
        }

        case StepKind::Pop:
            return RunPop(Step);

        case StepKind::Push:
            return RunPush(*Step);

        default:
            return StepResult::Done;
    }
}

/**
 * Leaves the submachine owning the pop entry and hands the return event to the caller.
 * A return event that pops again keeps unwinding, a deferred one counts as unhandled.
 */
SMFX_RUNTIME::StepResult
SMFX_RUNTIME::RunPop(
    _Inout_ STEP* Step)
{
    for (;;)
    {
        StepResult Result;
        StateIndex Source;
        StateIndex Caller;
        EventIndex ReturnEvent;

        Result = UnwindTo(*Step);
        if (Result != StepResult::Done)
            return Result;

        if (!ExitTop(*Step))
            return StepResult::WaitTimer;

        Source = TopState();
        Caller = (Depth > 1) ? Stack[Depth - 2] : 0;
        LogTransition(TransitionType::Pop, Source, Step->Event, Caller);

        Depth--;
        Stack[Depth] = 0;
        IsTopExited = false;

        ReturnEvent = Step->Pop->ReturnEvent;
        FindHandler(ReturnEvent, Step);
        if (Step->Kind == StepKind::Pop)
            continue;

        /* Popping the root submachine ends the machine */
        if (Depth == 0)
            return StepResult::Done;

        if (Step->Kind == StepKind::Deferred)
            Step->Kind = StepKind::Unhandled;

        return RunStep(Step);
    }
}

SMFX_RUNTIME::StepResult
SMFX_RUNTIME::RunPush(
    _In_ const STEP& Step)
{
    StateIndex Target = Step.Submachine->InitialState;

    if (Depth == StackCapacity)
    {
        ReportException(MachineException::StackOverflow, 0, TopState());
        return StepResult::Done;
    }

    if (MustDefer(SmFxBits(StateAt(Target).Flags)))
    {
        Resume = Step;
        return StepResult::NeedWorker;
    }

    LogTransition(TransitionType::Push, TopState(), 0, Target);
    Stack[Depth] = Target;
    Depth++;
    IsTopExited = false;
    return StepResult::EnterTop;
}

/**
 * Runs the entry function of the top state and follows it. Sync states continue with the
 * returned event, Call states push their submachine and Async states wait for the queue.
 */
SMFX_RUNTIME::StepResult
SMFX_RUNTIME::EnterTop()
{
    for (;;)
    {
        StateIndex Top = TopState();
        const STATE_SPECIFICATION& State = StateAt(Top);
        const void* Entry;
        const void* Purge;
        EventIndex Event = 0;
        StepResult Result;
        STEP Step;

        Entry = SmFxFindSlot(State, StateSlotType::EntryFunction);
        if (Entry != nullptr)
            Event = reinterpret_cast<StateEntryFunction*>(const_cast<void*>(Entry))(Config.context);
        else if (State.Type == StateType::Sync)
            Event = Spec->DefaultSyncEvent;

        Purge = SmFxFindSlot(State, StateSlotType::PurgeEvents);
        if (Purge != nullptr)
            PurgeQueued(static_cast<const EventIndex*>(Purge), Top);

        if (State.Type == StateType::Sync)
        {
            FindHandler(Event, &Step);
        }
        else if (State.Type == StateType::Call)
        {
            RtlZeroMemory(&Step, sizeof(Step));
            Step.Kind = StepKind::Push;
            Step.Level = static_cast<uint8_t>(Depth - 1);
            Step.Submachine = &Spec->SubmachineTable[State.Submachine];
        }
        else
        {
            return StepResult::Done;
        }

        Result = RunStep(&Step);
        if (Result != StepResult::EnterTop)
            return Result;
    }
}

ULONG
SMFX_RUNTIME::QueueSlot(
    _In_ ULONG Position) const
{
    return (QueueHead + Position) % SmFxQueueCapacity;
}

bool
SMFX_RUNTIME::FindQueued(
    _In_ EventIndex Event,
    _Out_ ULONG* Position) const
{
    for (ULONG Index = 0; Index < QueueCount; Index++)
    {
        if (Queue[QueueSlot(Index)] == Event)
        {
            *Position = Index;
            return true;
        }
    }

    *Position = 0;
    return false;
}

void
SMFX_RUNTIME::RemoveQueued(
    _In_ ULONG Position)
{
    for (ULONG Index = Position; Index + 1 < QueueCount; Index++)
        Queue[QueueSlot(Index)] = Queue[QueueSlot(Index + 1)];

    QueueCount--;
}

bool
SMFX_RUNTIME::AppendQueued(
    _In_ EventIndex Event)
{
    if (QueueCount == SmFxQueueCapacity)
        return false;

    Queue[QueueSlot(QueueCount)] = Event;
    QueueCount++;
    return true;
}

/** Applies the queueing disposition of the event. Lock held. */
SMFX_RUNTIME::QueueResult
SMFX_RUNTIME::AddEvent(
    _In_ EventIndex Event)
{
    ULONG Position;

    switch (Spec->EventTable[Event].Disposition)
    {
        case EventQueueingDisposition::Unlimited:
            break;

        case EventQueueingDisposition::AtMostOneMoveToTail:
        {
            if (FindQueued(Event, &Position))
            {
                RemoveQueued(Position);
                AppendQueued(Event);
                return QueueResult::Moved;
            }
            break;
        }

        case EventQueueingDisposition::AtMostOneDropNew:
        {
            if (FindQueued(Event, &Position))
                return QueueResult::Dropped;
            break;
        }

        default:
            return QueueResult::Dropped;
    }

    if (!AppendQueued(Event))
        return QueueResult::Full;

    return QueueResult::Added;
}

/** Removes the oldest event the current states do not defer. Lock held. */
bool
SMFX_RUNTIME::TakeNext(
    _Out_ STEP* Step)
{
    for (ULONG Position = 0; Position < QueueCount; Position++)
    {
        FindHandler(Queue[QueueSlot(Position)], Step);
        if (Step->Kind != StepKind::Deferred)
        {
            RemoveQueued(Position);
            return true;
        }
    }

    RtlZeroMemory(Step, sizeof(*Step));
    return false;
}

bool
SMFX_RUNTIME::TakeQueued(
    _In_ EventIndex Event)
{
    ULONG Position;

    if (!FindQueued(Event, &Position))
        return false;

    RemoveQueued(Position);
    return true;
}

void
SMFX_RUNTIME::PurgeQueued(
    _In_ const EventIndex* List,
    _In_ StateIndex PurgingState)
{
    EventIndex Purged[SmFxQueueCapacity];
    ULONG PurgedCount = 0;
    ULONG Position = 0;

    AcquireLock();

    while (Position < QueueCount)
    {
        EventIndex Queued = Queue[QueueSlot(Position)];

        if (SmFxListHasEvent(List, Queued))
        {
            Purged[PurgedCount] = Queued;
            PurgedCount++;
            RemoveQueued(Position);
        }
        else
        {
            Position++;
        }
    }

    ReleaseLock();

    for (ULONG Index = 0; Index < PurgedCount; Index++)
        LogTransition(TransitionType::Purge, PurgingState, Purged[Index], 0);
}

/**
 * Runs the machine until it has nothing left to do on this thread. Called with the lock held
 * by the thread that owns the engine, returns with the lock released.
 */
void
SMFX_RUNTIME::Drain(
    _In_ bool ResumeFirst)
{
    Ownership = RunState::Running;

    for (;;)
    {
        StepResult Result;
        STEP Step;

        if (ResumeFirst)
        {
            Step = Resume;
            ResumeFirst = false;
        }
        else if (!TakeNext(&Step))
        {
            Settle(StepResult::Done);
            return;
        }

        ReleaseLock();

        Result = RunStep(&Step);
        if (Result == StepResult::EnterTop)
            Result = EnterTop();

        AcquireLock();

        /* The fired event may have been queued while the stop was in progress */
        if (Result == StepResult::WaitTimer && TakeQueued(TimerFiredEvent))
        {
            TimerFiredEvent = 0;
            ResumeFirst = true;
            continue;
        }

        if (Result != StepResult::Done)
        {
            Settle(Result);
            return;
        }
    }
}

/** Gives up ownership of the engine. Lock held on entry, released on return. */
void
SMFX_RUNTIME::Settle(
    _In_ StepResult Result)
{
    PIO_WORKITEM Worker = WorkItem;

    if (Result == StepResult::NeedWorker)
    {
        Ownership = RunState::WorkerQueued;
        ReleaseLock();
        IoQueueWorkItem(Worker, WorkerRoutine, DelayedWorkQueue, this);
        return;
    }

    if (Result == StepResult::WaitTimer)
    {
        Ownership = RunState::TimerWait;
        ReleaseLock();
        return;
    }

    if (Depth != 0)
    {
        Ownership = RunState::Idle;
        ReleaseLock();
        return;
    }

    Ownership = RunState::Finished;
    ReleaseLock();
    Teardown(true);
}

void
SMFX_RUNTIME::Post(
    _In_ EventIndex Event)
{
    EvtLogEventEnqueueFunc* LogEnqueue;
    EvtLogMachineExceptionFunc* LogException;
    QueueResult Queued = QueueResult::Dropped;
    bool IsTimerResume = false;
    bool IsStarting = false;
    void* Context;
    EventId Id;

    AcquireLock();

    switch (Ownership)
    {
        case RunState::TimerWait:
        {
            if (Event != 0 && Event == TimerFiredEvent)
            {
                TimerFiredEvent = 0;
                IsTimerResume = true;
                IsStarting = true;
                break;
            }
            Queued = AddEvent(Event);
            break;
        }

        case RunState::Idle:
        {
            Queued = AddEvent(Event);
            IsStarting = (Queued == QueueResult::Added);
            break;
        }

        case RunState::Running:
        case RunState::WorkerQueued:
        {
            Queued = AddEvent(Event);
            break;
        }

        default:
        {
            ReleaseLock();
            return;
        }
    }

    /* Copy what the callbacks need, another owner may free the engine once the lock drops */
    LogEnqueue = Config.logEventEnqueueCallback;
    LogException = Config.logExceptionCallback;
    Context = Config.context;
    Id = IdOfEvent(Event);

    if (!IsStarting)
    {
        ReleaseLock();

        if (Queued == QueueResult::Added && LogEnqueue != nullptr)
            LogEnqueue(Context, Id);

        if (Queued == QueueResult::Full && LogException != nullptr)
            LogException(Context, MachineException::EventQueueOverflow, Id, 0);

        return;
    }

    /* Claim the engine for this thread before the lock drops for the enqueue callback */
    Ownership = RunState::Running;
    RunIrql = LockIrql;
    IsOnWorker = false;
    ReleaseLock();

    if (LogEnqueue != nullptr)
        LogEnqueue(Context, Id);

    AcquireLock();
    Drain(IsTimerResume);
}

/** Pushes the root submachine on the calling thread. */
void
SMFX_RUNTIME::Start()
{
    AcquireLock();

    RunIrql = LockIrql;
    IsOnWorker = false;

    RtlZeroMemory(&Resume, sizeof(Resume));
    Resume.Kind = StepKind::Push;
    Resume.Level = 0;
    Resume.Submachine = &Spec->SubmachineTable[Spec->RootSubmachine];

    Drain(true);
}

/** Frees the instance. With Notify set the owner learns about it as the very last step. */
void
SMFX_RUNTIME::Teardown(
    _In_ bool Notify)
{
    EvtMachineDestroyedFunc* Destroyed = Config.machineDestroyedCallback;
    void* Context = Config.context;
    ULONG Tag = PoolTag;

    /* Let a racing enqueue that still holds the lock leave first */
    AcquireLock();
    Ownership = RunState::Finished;
    ReleaseLock();

    if (Engine != nullptr)
        Engine->Runtime = nullptr;

    if (WorkItem != nullptr)
        IoFreeWorkItem(WorkItem);

    if (Stack != nullptr)
        ExFreePoolWithTag(Stack, Tag);

    ExFreePoolWithTag(this, Tag);

    if (Notify && Destroyed != nullptr)
        Destroyed(Context);
}

/** Work item continuation. The worker counts as the dedicated thread and runs at PASSIVE. */
VOID
NTAPI
SMFX_RUNTIME::WorkerRoutine(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_opt_ PVOID Context)
{
    SMFX_RUNTIME* Runtime = static_cast<SMFX_RUNTIME*>(Context);

    UNREFERENCED_PARAMETER(DeviceObject);

    Runtime->AcquireLock();
    Runtime->RunIrql = Runtime->LockIrql;
    Runtime->IsOnWorker = true;
    Runtime->Drain(true);
}

StateMachineEngine::~StateMachineEngine()
{
    if (Runtime != nullptr)
        Runtime->Teardown(false);
}

_Must_inspect_result_
_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
StateMachineEngine::Initialize(
    _In_ const STATE_MACHINE_ENGINE_CONFIG& Config)
{
    MachineRuntime* NewRuntime;
    uint8_t StackCapacity;
    ULONG Tag;

    if (Runtime != nullptr)
        return STATUS_INVALID_DEVICE_STATE;

    if (Config.machineSpec == nullptr)
        return STATUS_INVALID_PARAMETER;

    if (Config.isWorkerRequired && Config.deviceObject == nullptr)
        return STATUS_INVALID_PARAMETER;

    Tag = (Config.poolTag != 0) ? Config.poolTag : SmFxDefaultPoolTag;
    StackCapacity = (Config.stackSize != 0) ? Config.stackSize : SmFxDefaultStackSize;

    NewRuntime = static_cast<MachineRuntime*>(
        ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(*NewRuntime), Tag));
    if (NewRuntime == nullptr)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(NewRuntime, sizeof(*NewRuntime));
    NewRuntime->Config = Config;
    NewRuntime->Spec = Config.machineSpec;
    NewRuntime->Engine = this;
    NewRuntime->PoolTag = Tag;
    NewRuntime->StackCapacity = StackCapacity;
    KeInitializeSpinLock(&NewRuntime->Lock);

    NewRuntime->Stack = static_cast<StateIndex*>(
        ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(*NewRuntime->Stack) * StackCapacity, Tag));
    if (NewRuntime->Stack == nullptr)
        goto Failure;

    RtlZeroMemory(NewRuntime->Stack, sizeof(*NewRuntime->Stack) * StackCapacity);

    if (Config.isWorkerRequired)
    {
        NewRuntime->WorkItem = IoAllocateWorkItem(Config.deviceObject);
        if (NewRuntime->WorkItem == nullptr)
            goto Failure;
    }

    /* The first run may already destroy the machine, so nothing below touches the instance */
    Runtime = NewRuntime;
    NewRuntime->Start();
    return STATUS_SUCCESS;

Failure:
    if (NewRuntime->Stack != nullptr)
        ExFreePoolWithTag(NewRuntime->Stack, Tag);

    ExFreePoolWithTag(NewRuntime, Tag);
    return STATUS_INSUFFICIENT_RESOURCES;
}

bool
StateMachineEngine::IsInitialized() const
{
    return Runtime != nullptr;
}

_IRQL_requires_max_(DISPATCH_LEVEL)
void
StateMachineEngine::EnqueueEvent(
    _In_ EventIndex Event)
{
    MachineRuntime* Current = Runtime;

    if (Current == nullptr)
        return;

    Current->Post(Event);
}

} // namespace SmFx
