/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     SmFx hierarchical state machine engine interface
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * The generated NetAdapterCx state machine headers describe each machine as constant tables
 * and drive them through SmFx::StateMachineEngine. Kernel mode only.
 *
 * Model:
 * - A machine is a stack of active states. The bottom entry belongs to the root submachine,
 *   every Call state pushes the initial state of its submachine on top of itself.
 * - Events go through a bounded FIFO queue and are handled one at a time by whichever thread
 *   currently owns the engine. An enqueue on an idle engine runs it on the calling thread.
 * - Handlers are searched from the top of the stack downward. Within a state the order is
 *   external, internal, deferred, pop. The search stops at a Sync state.
 * - States that require PASSIVE_LEVEL or a dedicated thread make the engine continue on its
 *   work item when the running thread cannot satisfy that.
 * - Popping the last state ends the machine, frees the engine and calls EvtMachineDestroyed.
 */

#pragma once

#include <stdint.h>

/* The generated facades only pass the device object and pool tag through in kernel mode */
#ifndef _KERNEL_MODE
#error SmFx is kernel mode only, define _KERNEL_MODE
#endif

#define SMFX_VER 2

namespace SmFx
{

typedef uint16_t EventIndex;
typedef uint16_t EventId;
typedef uint16_t StateIndex;
typedef uint16_t StateId;
typedef uint8_t SubmachineIndex;

/** One entry of a state slot array: an entry function or a pointer to a slot table. */
typedef const void* StateSlot;

/** Slot bits. The slot array of a state holds one entry per set bit, in bit order. */
enum class StateSlotType : uint16_t
{
    None = 0x0000,
    EntryFunction = 0x0001,
    ExternalTransitions = 0x0002,
    InternalTransitions = 0x0004,
    DeferredEvents = 0x0008,
    PopTransitions = 0x0010,
    PurgeEvents = 0x0020,
    StopTimerOnExit = 0x0040,
};

enum class StateType : uint8_t
{
    Invalid = 0,
    Sync = 1,
    Async = 2,
    Call = 3,
};

enum class StateFlags : uint8_t
{
    None = 0x00,
    RequiresPassiveLevel = 0x01,
    RequiresDedicatedThread = 0x02,
};

enum class InternalTransitionFlags : uint8_t
{
    None = 0x00,
    RequiresPassiveLevel = 0x01,
    RequiresDedicatedThread = 0x02,
};

/** How an enqueue treats an event that is already waiting in the queue. */
enum class EventQueueingDisposition : uint8_t
{
    Invalid = 0,
    Unlimited = 1,
    AtMostOneMoveToTail = 2,
    AtMostOneDropNew = 3,
};

enum class MachineException
{
    None = 0,
    UnhandledEvent = 1,
    EventQueueOverflow = 2,
    StackOverflow = 3,
};

enum class TransitionType
{
    Invalid = 0,
    External = 1,
    Internal = 2,
    Pop = 3,
    ImplicitPop = 4,
    Push = 5,
    Ignored = 6,
    Purge = 7,
};

/** Result of a stop timer operation run when leaving a state. */
enum class StopTimerResult
{
    Invalid = 0,
    Stopped = 1,
    FiredEventPending = 2,
};

typedef
_IRQL_requires_max_(DISPATCH_LEVEL)
EventIndex
StateEntryFunction(
    _In_ void* Context);

typedef
_IRQL_requires_max_(DISPATCH_LEVEL)
void
InternalTransitionAction(
    _In_ void* Context);

typedef
_IRQL_requires_max_(DISPATCH_LEVEL)
StopTimerResult
StopTimerFunction(
    _In_ void* Context);

typedef
_IRQL_requires_max_(DISPATCH_LEVEL)
void
EvtLogMachineExceptionFunc(
    _In_ void* Context,
    _In_ MachineException Exception,
    _In_ EventId RelevantEvent,
    _In_ StateId RelevantState);

typedef
_IRQL_requires_max_(DISPATCH_LEVEL)
void
EvtLogEventEnqueueFunc(
    _In_ void* Context,
    _In_ EventId RelevantEvent);

typedef
_IRQL_requires_max_(DISPATCH_LEVEL)
void
EvtLogTransitionFunc(
    _In_ void* Context,
    _In_ TransitionType Type,
    _In_ StateId SourceState,
    _In_ EventId ProcessedEvent,
    _In_ StateId TargetState);

typedef
_IRQL_requires_max_(DISPATCH_LEVEL)
void
EvtMachineDestroyedFunc(
    _In_ void* Context);

/** Indexed by EventIndex. Entry 0 is unused. */
struct EVENT_SPECIFICATION
{
    EventId Id;
    EventQueueingDisposition Disposition;
};

/** Tables end with an entry whose event index is 0. */
struct EXTERNAL_TRANSITION
{
    EventIndex Event;
    StateIndex Target;
};

/** A null action means the event is consumed and ignored. */
struct INTERNAL_TRANSITION
{
    EventIndex Event;
    InternalTransitionFlags Flags;
    InternalTransitionAction* Action;
};

/** Leaves the submachine and hands ReturnEvent to the calling state. */
struct POP_TRANSITION
{
    EventIndex Event;
    EventIndex ReturnEvent;
};

struct STOP_TIMER_ON_EXIT_DETAILS
{
    EventIndex TimerFiredEvent;
    StopTimerFunction* StopTimer;
};

/** Indexed by SubmachineIndex. Entry 0 is unused. */
struct SUBMACHINE_SPECIFICATION
{
    StateIndex InitialState;
};

/** Indexed by StateIndex. Entry 0 is unused. */
struct STATE_SPECIFICATION
{
    StateId Id;
    StateFlags Flags;
    StateType Type;
    StateSlotType Slots;
    SubmachineIndex Submachine;
    const StateSlot* SlotArray;
};

struct STATE_MACHINE_SPECIFICATION
{
    SubmachineIndex RootSubmachine;
    EventIndex DefaultSyncEvent;
    const SUBMACHINE_SPECIFICATION* SubmachineTable;
    const EVENT_SPECIFICATION* EventTable;
    const STATE_SPECIFICATION* StateTable;
};

/* Field names are fixed by the generated Initialize facade */
struct STATE_MACHINE_ENGINE_CONFIG
{
    const STATE_MACHINE_SPECIFICATION* machineSpec;
    void* context;
    PDEVICE_OBJECT deviceObject;
    uint32_t poolTag;
    EvtLogMachineExceptionFunc* logExceptionCallback;
    EvtLogEventEnqueueFunc* logEventEnqueueCallback;
    EvtLogTransitionFunc* logTransitionCallback;
    EvtMachineDestroyedFunc* machineDestroyedCallback;
    bool isWorkerRequired;
    uint8_t stackSize;
};

class StateMachineEngine
{
public:

    /** Opaque engine instance, defined by smfx.cpp. */
    struct MachineRuntime;

    StateMachineEngine() = default;

    /* The engine outlives its owner until the machine ends, a worker may still hold it */
    ~StateMachineEngine() = default;

    StateMachineEngine(
        _In_ const StateMachineEngine& Other) = delete;

    StateMachineEngine&
    operator=(
        _In_ const StateMachineEngine& Other) = delete;

    /**
     * Allocates the engine and runs the initial transition into the root submachine.
     * State machine operations can run before this returns.
     */
    _Must_inspect_result_
    _IRQL_requires_max_(DISPATCH_LEVEL)
    NTSTATUS
    Initialize(
        _In_ const STATE_MACHINE_ENGINE_CONFIG& Config);

    /** False before Initialize and after the machine has been destroyed. */
    bool
    IsInitialized() const;

    _IRQL_requires_max_(DISPATCH_LEVEL)
    void
    EnqueueEvent(
        _In_ EventIndex Event);

private:

    MachineRuntime* Runtime = nullptr;
};

} // namespace SmFx
