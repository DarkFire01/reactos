/*
 * PROJECT:     ReactOS Core Messaging
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     CoreUI session objects in the 26100 layout, and objects both layouts share
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "faces.hpp"

namespace cm
{
    HRESULT CreateSessionFaceV1(_In_ Context *Owner, _Outptr_ IUnknown **Out);

    namespace
    {
        bool
        BoostRejected(
            _In_ int Priority)
        {
            return Priority == 0x10000 || Priority == 0x20000 || Priority == 0x7FFFFFFF;
        }

        /* Timer */

        class TimerFace final : public ITimer, public ITimerV1, private FaceRefs
        {
        public:
            TimerFace(
                _In_ Timer *Item,
                _In_ Gen Layout) : m_Timer(Item), m_Layout(Layout)
            {
            }

            CM_REFCOUNT

            HRESULT STDMETHODCALLTYPE
            QueryInterface(
                _In_ REFIID Iid,
                _Outptr_ void **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_Timer))
                {
                    *Out = m_Layout == Gen::V1 ? static_cast<void *>(static_cast<ITimerV1 *>(this)) : static_cast<void *>(static_cast<ITimer *>(this));
                    AddRef();
                    return S_OK;
                }
                return E_NOINTERFACE;
            }

            HRESULT STDMETHODCALLTYPE
            GetIsActive(
                _Out_opt_ bool *Active) override
            {
                CM_ENTER(m_Timer->Owner(), m_Layout);
                if (Active)
                    *Active = m_Timer->Active();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            GetIsRepeating(
                _Out_opt_ bool *Repeating) override
            {
                CM_ENTER(m_Timer->Owner(), m_Layout);
                if (Repeating)
                    *Repeating = m_Timer->Repeating();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            SetIsRepeating(
                _In_ bool Repeating) override
            {
                CM_ENTER(m_Timer->Owner(), m_Layout);
                m_Timer->SetRepeating(Repeating);
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            GetRepeatingTicks(
                _Out_opt_ INT64 *Ticks) override
            {
                CM_ENTER(m_Timer->Owner(), m_Layout);
                if (Ticks)
                    *Ticks = m_Timer->RepeatTicks();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            SetRepeatingTicks(
                _In_ INT64 Ticks) override
            {
                CM_ENTER(m_Timer->Owner(), m_Layout);
                return m_Timer->SetRepeatTicks(Ticks);
            }

            HRESULT STDMETHODCALLTYPE
            GetRelativeDelayTicks(
                _Out_opt_ INT64 *Ticks) override
            {
                CM_ENTER(m_Timer->Owner(), m_Layout);
                if (Ticks)
                    *Ticks = m_Timer->DelayTicks();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            SetRelativeDelayTicks(
                _In_ INT64 Ticks) override
            {
                CM_ENTER(m_Timer->Owner(), m_Layout);
                return m_Timer->SetDelayTicks(Ticks);
            }

            HRESULT STDMETHODCALLTYPE
            SetRelative(
                _In_ INT64 Delay,
                _In_ INT64 Period) override
            {
                if (m_Timer->Owner()->Stopped())
                    return ObjectGone(m_Layout);
                return m_Timer->SetRelative(Delay, Period);
            }

            HRESULT STDMETHODCALLTYPE
            SetAbsolute(
                _In_ FILETIME *Due,
                _In_ INT64 Period) override
            {
                if (m_Timer->Owner()->Stopped())
                    return ObjectGone(m_Layout);
                return m_Timer->SetAbsolute(*Due, Period);
            }

            HRESULT STDMETHODCALLTYPE
            Cancel() override
            {
                if (m_Timer->Owner()->Stopped())
                    return ObjectGone(m_Layout);
                m_Timer->Cancel();
                return S_OK;
            }

        private:
            ~TimerFace() override
            {
                m_Timer->Cancel();
            }

            Ref<Timer> m_Timer;
            Gen m_Layout;
        };

        /* Dispatch group; the same layout serves IMessageGroup and IMessageGroupStable */

        class GroupFace final : public IGroup, private FaceRefs
        {
        public:
            explicit GroupFace(
                _In_ Group *Item) : m_Group(Item)
            {
            }

            CM_REFCOUNT

            HRESULT STDMETHODCALLTYPE
            QueryInterface(
                _In_ REFIID Iid,
                _Outptr_ void **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_Group) || IsEqualIID(Iid, IID_GroupStable))
                {
                    *Out = static_cast<IGroup *>(this);
                    AddRef();
                    return S_OK;
                }
                return E_NOINTERFACE;
            }

            HRESULT STDMETHODCALLTYPE
            GetPriority(
                _Out_ UINT32 *Priority) override
            {
                if (!Priority)
                    return E_POINTER;
                if (m_Group->Owner()->Stopped())
                    return E_CM_GONE_V2;
                *Priority = m_Group->Priority();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            SetPriority(
                _In_ UINT32 Priority) override
            {
                if (m_Group->Owner()->Stopped())
                    return E_CM_GONE_V2;
                m_Group->SetPriority(Priority);
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            GetEnabled(
                _Out_ bool *Enabled) override
            {
                if (!Enabled)
                    return E_POINTER;
                if (m_Group->Owner()->Stopped())
                    return E_CM_GONE_V2;
                *Enabled = m_Group->Enabled();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            SetEnabled(
                _In_ bool Enabled) override
            {
                if (m_Group->Owner()->Stopped())
                    return E_CM_GONE_V2;
                m_Group->SetEnabled(Enabled);
                return S_OK;
            }

        private:
            ~GroupFace() override
            {
                m_Group->Dispose();
            }

            Ref<Group> m_Group;
        };

        /* Sender information */

        class InfoFace final : public IInfo, public IInfoV1, private FaceRefs
        {
        public:
            InfoFace(
                _In_ Context *Owner,
                _In_ Gen Layout) : m_Owner(Owner), m_Layout(Layout)
            {
            }

            CM_REFCOUNT

            HRESULT STDMETHODCALLTYPE
            QueryInterface(
                _In_ REFIID Iid,
                _Outptr_ void **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_Info))
                {
                    *Out = m_Layout == Gen::V1 ? static_cast<void *>(static_cast<IInfoV1 *>(this)) : static_cast<void *>(static_cast<IInfo *>(this));
                    AddRef();
                    return S_OK;
                }
                return E_NOINTERFACE;
            }

            HRESULT STDMETHODCALLTYPE
            GetCurrentSenderInfo(
                _Out_opt_ SENDER *Sender) override
            {
                CM_ENTER(m_Owner.Get(), m_Layout);
                if (Sender)
                    ZeroMemory(Sender, sizeof(*Sender));
                if (!m_Owner->IsRunning() && !m_Owner->Running())
                    return Result(RNotInLoop);
                if (Sender)
                    *Sender = m_Owner->Sender().Info;
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            GetCurrentSenderInfo(
                _Out_opt_ SENDER_V1 *Sender) override
            {
                CM_ENTER(m_Owner.Get(), m_Layout);
                if (Sender)
                    ZeroMemory(Sender, sizeof(*Sender));
                if (!m_Owner->IsRunning() && !m_Owner->Running())
                    return Result(RNotInLoop);
                if (Sender)
                {
                    const SENDER &Info = m_Owner->Sender().Info;
                    Sender->ProcessId = Info.ProcessId;
                    Sender->ThreadId = Info.ThreadId;
                    Sender->Indirect = Info.Indirect;
                }
                return S_OK;
            }

        private:
            Ref<Context> m_Owner;
            Gen m_Layout;
        };

        /* Receive port */

        class PortFace final : public IPort, public IPortV1, private FaceRefs
        {
        public:
            PortFace(
                _In_ Port *Item,
                _In_ Gen Layout) : m_Port(Item), m_Layout(Layout)
            {
            }

            CM_REFCOUNT

            HRESULT STDMETHODCALLTYPE
            QueryInterface(
                _In_ REFIID Iid,
                _Outptr_ void **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                if (IsEqualIID(Iid, IID_PortImpl))
                {
                    *Out = m_Port.Get();
                    return S_OK;
                }
                if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_Port))
                {
                    *Out = m_Layout == Gen::V1 ? static_cast<void *>(static_cast<IPortV1 *>(this)) : static_cast<void *>(static_cast<IPort *>(this));
                    AddRef();
                    return S_OK;
                }
                return E_NOINTERFACE;
            }

            HRESULT STDMETHODCALLTYPE
            GetReceivesHighPriorityMessages(
                _Out_opt_ bool *Value) override
            {
                CM_ENTER(m_Port->Owner(), m_Layout);
                if (Value)
                    *Value = m_Port->HighPriority();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            SetReceivesHighPriorityMessages(
                _In_ bool Value) override
            {
                CM_ENTER(m_Port->Owner(), m_Layout);
                m_Port->SetHighPriority(Value);
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            AddListener(
                _In_ IPortListener *Listener) override
            {
                if (m_Port->Owner()->Stopped())
                    return ObjectGone(m_Layout);
                return m_Port->AddListener(Listener);
            }

            HRESULT STDMETHODCALLTYPE
            RemoveListener(
                _In_ IPortListener *Listener) override
            {
                if (m_Port->Owner()->Stopped())
                    return ObjectGone(m_Layout);
                return m_Port->RemoveListener(Listener);
            }

            HRESULT STDMETHODCALLTYPE
            GetAllowOffThreadWait(
                _Out_opt_ bool *Value) override
            {
                CM_ENTER(m_Port->Owner(), m_Layout);
                if (Value)
                    *Value = m_Port->OffThreadWait();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            SetAllowOffThreadWait(
                _In_ bool Value) override
            {
                CM_ENTER(m_Port->Owner(), m_Layout);
                m_Port->SetOffThreadWait(Value);
                return S_OK;
            }

        private:
            Ref<Port> m_Port;
            Gen m_Layout;
        };

        /* Loop extensions */

        class LoopFace final : public ILoop, public ILoopStable, private FaceRefs
        {
        public:
            explicit LoopFace(
                _In_ Context *Owner) : m_Owner(Owner)
            {
            }

            CM_REFCOUNT

            HRESULT STDMETHODCALLTYPE
            QueryInterface(
                _In_ REFIID Iid,
                _Outptr_ void **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_Loop))
                    *Out = static_cast<ILoop *>(this);
                else if (IsEqualIID(Iid, IID_LoopStable))
                    *Out = static_cast<ILoopStable *>(this);
                else
                    return E_NOINTERFACE;
                AddRef();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            Run(
                _In_ UINT32 Mode) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->Run(Mode, ExitHonorExit, nullptr, Gen::V2);
            }

            HRESULT STDMETHODCALLTYPE
            Wait(
                _In_ UINT32 Count,
                _In_reads_opt_(Count) HANDLE *Handles,
                _In_ UINT32 Timeout,
                _In_ UINT32 Flags,
                _Out_opt_ ULONG *Status) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->Wait(Count, Handles, Timeout, Flags, Status);
            }

            HRESULT STDMETHODCALLTYPE
            GetIsRunning(
                _Out_opt_ bool *Running) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                if (Running)
                    *Running = m_Owner->IsRunning();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            UrgentExit() override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->UrgentExit();
            }

            HRESULT STDMETHODCALLTYPE
            AssumeLoopActive() override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                m_Owner->AssumeActive();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            RegisterThreadCompletionHandler(
                _In_ HANDLE Port,
                _In_ COMPLETION_FN Callback,
                _In_opt_ void *Data) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                m_Owner->RegisterCompletionPort(Port, Callback, Data);
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            DeferWindowMessageDispatch(
                _In_ bool Defer) override
            {
                UNREFERENCED_PARAMETER(Defer);
                return E_NOTIMPL;
            }

            HRESULT STDMETHODCALLTYPE
            GetThreadID(
                _Out_opt_ UINT32 *ThreadId) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                if (ThreadId)
                    *ThreadId = m_Owner->ThreadId();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            GetDispatchingThreadID(
                _Out_opt_ UINT32 *ThreadId) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                if (ThreadId)
                    *ThreadId = m_Owner->DispatchingThread();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            PauseNewDispatch() override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                m_Owner->Pause();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            ResumeDispatch() override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                m_Owner->Resume();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            WaitOnOutboundMessages(
                _In_ UINT32 Timeout,
                _Out_ bool *Done) override
            {
                if (!Done)
                    return E_POINTER;
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->WaitOnOutbound(Timeout, Done);
            }

            HRESULT STDMETHODCALLTYPE
            RunUntilExitFlag(
                _In_ UINT32 Options,
                _In_opt_ const bool *Flag) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->Run(RunUntilExit, Options, Flag, Gen::V2);
            }

            HRESULT STDMETHODCALLTYPE
            EnableNestedDispatch() override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                m_Owner->EnableNested();
                return S_OK;
            }

        private:
            Ref<Context> m_Owner;
        };

        /* Private interface for CoreUIComponents */

        class PrivateFace final : public ISessionPrivate, private FaceRefs
        {
        public:
            explicit PrivateFace(
                _In_ Context *Owner) : m_Owner(Owner)
            {
            }

            CM_REFCOUNT

            HRESULT STDMETHODCALLTYPE
            QueryInterface(
                _In_ REFIID Iid,
                _Outptr_ void **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_SessionPrivate) || IsEqualIID(Iid, IID_SessionPrivate2))
                {
                    *Out = static_cast<ISessionPrivate *>(this);
                    AddRef();
                    return S_OK;
                }

                /* Windows hands out the session object itself, so its interfaces answer here too */
                return SessionInterface(m_Owner.Get(), Gen::V2, Iid, Out);
            }

            HRESULT STDMETHODCALLTYPE
            RegisterCoreUIComponents(
                _In_opt_ void *Components,
                _In_ HANDLER_FN Handler,
                _In_opt_ void *Data,
                _Outptr_opt_ void **Made) override
            {
                if (Made)
                    *Made = nullptr;
                CM_ENTER(m_Owner.Get(), Gen::V2);
                Endpoint *Item;
                HRESULT Status = m_Owner->RegisterComponents(static_cast<IUnknown *>(Components), Handler, Data, &Item);
                if (SUCCEEDED(Status) && Made)
                    *Made = Item;
                return Status;
            }

            HRESULT STDMETHODCALLTYPE
            AddListener(
                _In_ ISessionListener *Listener) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->AddListener(Listener, Gen::V2);
            }

            HRESULT STDMETHODCALLTYPE
            RemoveListener(
                _In_ ISessionListener *Listener) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->RemoveListener(Listener);
            }

            HRESULT STDMETHODCALLTYPE
            SendAndReceive(
                _In_ UINT64 Handle,
                _In_reads_bytes_opt_(Size) const void *Data,
                _In_ UINT32 Size,
                _Out_writes_bytes_opt_(ReplySize) void *Reply,
                _In_ UINT32 ReplySize) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->SendAndReceive(Handle, Data, Size, Reply, ReplySize);
            }

            HRESULT STDMETHODCALLTYPE
            SetPendingPingResult(
                _In_reads_bytes_opt_(Size) const void *Data,
                _In_ UINT32 Size) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->SetPendingPingResult(Data, Size, Gen::V2);
            }

            HRESULT STDMETHODCALLTYPE
            FlushImmediately(
                _In_ UINT64 Handle) override
            {
                UNREFERENCED_PARAMETER(Handle);
                CM_ENTER(m_Owner.Get(), Gen::V2);
                m_Owner->FlushOutbound();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            Send(
                _In_ UINT64 Handle,
                _In_ UINT32 Priority,
                _In_reads_bytes_opt_(Size) const void *Data,
                _In_ UINT32 Size) override
            {
                UNREFERENCED_PARAMETER(Priority);
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->Send(Handle, PriorityNormal, Data, Size, true);
            }

            HRESULT STDMETHODCALLTYPE
            AllocateMessage(
                _In_ UINT64 Handle,
                _In_ UINT32 Priority,
                _In_ UINT32 Size,
                _Out_ bool *NeedsFlush,
                _Outptr_opt_ void **Data) override
            {
                UNREFERENCED_PARAMETER(Priority);
                if (!NeedsFlush)
                    return E_POINTER;
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->SendInPlace(Handle, PriorityNormal, Size, Data, NeedsFlush);
            }

            HRESULT STDMETHODCALLTYPE
            FlushMessage(
                _In_ const void *Data) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->FlushMessage(Data);
            }

            HRESULT STDMETHODCALLTYPE
            AllocateRemoteEndpoint(
                _In_ const ROUTE *Peer,
                _Out_ ROUTE *Route,
                _Out_ UINT64 *Control,
                _Out_ UINT64 *Handle) override
            {
                ZeroMemory(Route, sizeof(*Route));
                *Control = 0;
                *Handle = 0;
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return AllocateRemote(m_Owner.Get(), *Peer, Route, Control, Handle);
            }

            HRESULT STDMETHODCALLTYPE
            CreateEndpoint(
                _In_ HANDLER_FN Handler,
                _In_opt_ void *Data,
                _In_opt_ IPort *Bound,
                _Outptr_opt_ void **Made) override
            {
                if (!Handler)
                    return E_POINTER;
                Port *Target = PortFromFace(Bound);
                if (Bound && !Target)
                    FailFast(E_INVALIDARG);
                CM_ENTER(m_Owner.Get(), Gen::V2);
                Endpoint *Item;
                HRESULT Status = m_Owner->CreateEndpoint([Handler, Data](const void *Message, int Length)
                {
                    return Handler(Data, Message, Length);
                }, Data, Target, nullptr, &Item);
                if (SUCCEEDED(Status) && Made)
                    *Made = Item;
                return Status;
            }

            HRESULT STDMETHODCALLTYPE
            ClaimRemoteEndpoint(
                _In_ const ROUTE *Route,
                _In_ ROUTE *Peer,
                _In_ HANDLER_FN Handler,
                _In_opt_ void *Data,
                _Outptr_ void **Made) override
            {
                if (!Route || !Peer || !Handler || !Made || !Route->Identity)
                    return E_POINTER;
                *Made = nullptr;
                CM_ENTER(m_Owner.Get(), Gen::V2);
                Endpoint *Item;
                HRESULT Status = ClaimRemote(m_Owner.Get(), *Route, *Peer, Handler, Data, &Item);
                if (SUCCEEDED(Status))
                    *Made = Item;
                return Status;
            }

            HRESULT STDMETHODCALLTYPE
            CloseEndpoint(
                _In_ void *Item) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->CloseEndpointObject(static_cast<Endpoint *>(Item));
            }

            HRESULT STDMETHODCALLTYPE
            GetEndpoint(
                _In_ void *Item,
                _Out_ UINT64 *Handle) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                Endpoint *Target = static_cast<Endpoint *>(Item);
                if (!Target || Target->Owner() != m_Owner.Get() || Target->Closed())
                    return Result(RInvalidHandle);
                *Handle = Target->Handle();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            NotifyRemoteEndpointFreed(
                _In_ UINT64 Handle,
                _In_ const ROUTE *Route) override
            {
                if (!Route)
                    return E_POINTER;
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return FreeRemote(m_Owner.Get(), Handle, *Route);
            }

            HRESULT STDMETHODCALLTYPE
            EstablishConnection(
                _In_ const ROUTE *Route,
                _Out_ UINT64 *Out) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->OpenEndpoint(*Route, true, Out);
            }

            HRESULT STDMETHODCALLTYPE
            GetConnectionStatus(
                _In_ UINT64 Handle,
                _Out_ HRESULT *Status) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                *Status = m_Owner->ConnectionStatus(Handle);
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            GetMessagePort(
                _In_ UINT64 Handle,
                _Outptr_ IPort **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                CM_ENTER(m_Owner.Get(), Gen::V2);
                Ref<Port> Found;
                if (FAILED(m_Owner->EndpointPort(Handle, &Found)))
                    FailFast(Result(RInvalidHandle));
                if (!Found)
                    return S_OK;
                return CreatePortFace(Found.Get(), Gen::V2, reinterpret_cast<IUnknown **>(Out));
            }

            HRESULT STDMETHODCALLTYPE
            GetEndpointInfo(
                _In_ UINT64 Handle,
                _Out_opt_ ROUTE *Route) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                ROUTE Found;
                if (FAILED(m_Owner->EndpointInfo(Handle, &Found)))
                    FailFast(Result(RInvalidHandle));
                if (Route)
                    *Route = Found;
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            GetRoutingInfo(
                _In_ void *Item,
                _Out_ ROUTE *Route) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                Endpoint *Target = static_cast<Endpoint *>(Item);
                if (!Target || Target->Owner() != m_Owner.Get() || Target->Closed())
                    return Result(RInvalidHandle);
                m_Owner->EndpointRoute(Target, Route);
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            GetEndpointData(
                _In_ UINT64 Identity,
                _Outptr_result_maybenull_ void **Data) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                *Data = m_Owner->EndpointData(Identity);
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            GetTargetEndpoint(
                _In_ const ROUTE *Route,
                _Out_ UINT64 *Out) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->FindTarget(*Route, Out);
            }

            HRESULT STDMETHODCALLTYPE
            QueryEndpointCounts(
                _Out_opt_ int *Used,
                _Out_opt_ int *Free) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                m_Owner->CountEndpoints(Used, Free, Gen::V2);
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            IsReversePort(
                _In_ IPort *Item,
                _Out_ bool *Reverse) override
            {
                Port *Target = PortFromFace(Item);
                if (!Target)
                    FailFast(E_INVALIDARG);
                *Reverse = Target->Reverse();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            GetMessageAvailableEvent(
                _Out_ HANDLE *Event) override
            {
                if (!Event)
                    return E_POINTER;
                *Event = nullptr;
                CM_ENTER(m_Owner.Get(), Gen::V2);
                if (!DuplicateHandle(GetCurrentProcess(), m_Owner->AvailableEvent(), GetCurrentProcess(), Event, 0, FALSE, DUPLICATE_SAME_ACCESS))
                    return HRESULT_FROM_WIN32(GetLastError());
                return S_OK;
            }

        private:
            Ref<Context> m_Owner;
        };

        /* IMessageSession::Exit and the queue interop Exit share a name and a signature */

        struct SessionExitSlot : ISession
        {
            virtual HRESULT ExitLoop() = 0;
            HRESULT STDMETHODCALLTYPE Exit() final { return ExitLoop(); }
        };

        struct QueueExitSlot : IQueueInterop
        {
            HRESULT STDMETHODCALLTYPE Exit() final { FailFast(E_NOTIMPL); }
        };

        /* The session */

        class SessionFace final : public SessionExitSlot, public ISessionStable, public IFeatures, public QueueExitSlot, private FaceRefs
        {
        public:
            explicit SessionFace(
                _In_ Context *Owner) : m_Owner(Owner)
            {
                m_Impl.Owner = Owner;
                m_Impl.Layout = Gen::V2;
            }

            ULONG STDMETHODCALLTYPE AddRef() override { return AddRefCore(); }

            ULONG STDMETHODCALLTYPE
            Release() override
            {
                /* The context hands this object out again until its last reference goes */
                Ref<Context> Keep = m_Owner;
                Hold Guard(Keep->Guard());
                return ReleaseCore();
            }

            HRESULT STDMETHODCALLTYPE
            QueryInterface(
                _In_ REFIID Iid,
                _Outptr_ void **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                if (IsEqualIID(Iid, IID_SessionImpl))
                {
                    *Out = &m_Impl;
                    return S_OK;
                }
                if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_Session))
                    *Out = static_cast<ISession *>(this);
                else if (IsEqualIID(Iid, IID_SessionStable))
                    *Out = static_cast<ISessionStable *>(this);
                else if (IsEqualIID(Iid, IID_SessionFeatures))
                    *Out = static_cast<IFeatures *>(this);
                else if (IsEqualIID(Iid, IID_QueueInterop))
                    *Out = static_cast<IQueueInterop *>(this);
                else if (IsEqualIID(Iid, IID_SessionPrivate) || IsEqualIID(Iid, IID_SessionPrivate2))
                    return SessionInterface(m_Owner.Get(), Gen::V2, Iid, Out);
                else
                    return E_NOINTERFACE;
                AddRef();
                return S_OK;
            }

            /* IMessageSession */

            HRESULT STDMETHODCALLTYPE
            GetMessageRegistrar(
                _Outptr_ IRegistrar **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return CreateRegistrarFace(m_Owner.Get(), Gen::V2, reinterpret_cast<IUnknown **>(Out));
            }

            HRESULT STDMETHODCALLTYPE
            GetMessageInfo(
                _Outptr_ IInfo **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return CreateInfoFace(m_Owner.Get(), Gen::V2, reinterpret_cast<IUnknown **>(Out));
            }

            HRESULT STDMETHODCALLTYPE
            GetMessageLoopExtensions(
                _Outptr_ ILoop **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return CreateLoopFace(m_Owner.Get(), Gen::V2, reinterpret_cast<IUnknown **>(Out));
            }

            HRESULT STDMETHODCALLTYPE
            CreatePortOfKind(
                _In_opt_ PSECURITY_DESCRIPTOR Sd,
                _In_opt_ PCWSTR Name,
                _In_ UINT32 Kind,
                _In_reads_bytes_opt_(BlobSize) const void *Blob,
                _In_ UINT32 BlobSize,
                _Outptr_ IPort **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                if (Kind == 0 ? (Blob || BlobSize) : (Kind != 1 || !Blob || BlobSize != 16))
                    return E_INVALIDARG;
                CM_ENTER(m_Owner.Get(), Gen::V2);
                Ref<Port> Made;
                HRESULT Status = MakePort(m_Owner.Get(), Sd, Name, Kind, &Made);
                if (FAILED(Status))
                    return Status;
                return CreatePortFace(Made.Get(), Gen::V2, reinterpret_cast<IUnknown **>(Out));
            }

            HRESULT STDMETHODCALLTYPE
            CreatePortNamed(
                _In_opt_ PSECURITY_DESCRIPTOR Sd,
                _In_opt_ PCWSTR Name,
                _Outptr_ IPort **Out) override
            {
                return CreatePortOfKind(Sd, Name, 0, nullptr, 0, Out);
            }

            HRESULT STDMETHODCALLTYPE
            CreatePort(
                _In_opt_ PSECURITY_DESCRIPTOR Sd,
                _Outptr_ IPort **Out) override
            {
                return CreatePortOfKind(Sd, nullptr, 0, nullptr, 0, Out);
            }

            HRESULT STDMETHODCALLTYPE
            OpenPortInScope(
                _In_ PCWSTR Name,
                _In_ UINT32 Scope,
                _Outptr_ IPort **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                if (!Name || !*Name)
                    return E_POINTER;
                if (Scope != 1 && Scope != 5)
                    return E_INVALIDARG;
                CM_ENTER(m_Owner.Get(), Gen::V2);
                Ref<Port> Found;
                HRESULT Status = OpenNamedPort(m_Owner.Get(), Name, Scope, &Found);
                if (FAILED(Status) || !Found)
                    return Status;
                return CreatePortFace(Found.Get(), Gen::V2, reinterpret_cast<IUnknown **>(Out));
            }

            HRESULT STDMETHODCALLTYPE
            OpenPort(
                _In_ PCWSTR Name,
                _Outptr_ IPort **Out) override
            {
                return OpenPortInScope(Name, 1, Out);
            }

            HRESULT STDMETHODCALLTYPE
            CreateBatchGroup(
                _In_ BATCH_FN Run,
                _In_opt_ void *RunContext,
                _In_ ACTION_FN Cancel,
                _In_opt_ void *CancelContext,
                _Outptr_ IGroup **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                if (!Run || !Cancel)
                    return E_POINTER;
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return CreateGroupFace(m_Owner.Get(),
                                       [Run, RunContext](bool *Reenable) { return Run(RunContext, Reenable); },
                                       [Cancel, CancelContext]() { return Cancel(CancelContext); },
                                       true,
                                       Out);
            }

            HRESULT STDMETHODCALLTYPE
            CreateGroup(
                _In_ ACTION_FN Run,
                _In_opt_ void *RunContext,
                _In_ ACTION_FN Cancel,
                _In_opt_ void *CancelContext,
                _Outptr_ IGroup **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                if (!Run || !Cancel)
                    return E_POINTER;
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return CreateGroupFace(m_Owner.Get(),
                                       [Run, RunContext](bool *) { return Run(RunContext); },
                                       [Cancel, CancelContext]() { return Cancel(CancelContext); },
                                       false,
                                       Out);
            }

            HRESULT STDMETHODCALLTYPE
            CreateEndpointOnPort(
                _In_ HANDLER_FN Handler,
                _In_opt_ void *Data,
                _In_opt_ IPort *Bound,
                _Out_opt_ UINT64 *Out) override
            {
                if (Out)
                    *Out = 0;
                if (!Handler)
                    return E_POINTER;
                Port *Target = PortFromFace(Bound);
                if (Bound && !Target)
                    FailFast(E_INVALIDARG);
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->CreateEndpoint([Handler, Data](const void *Message, int Length)
                {
                    return Handler(Data, Message, Length);
                }, Data, Target, Out, nullptr);
            }

            HRESULT STDMETHODCALLTYPE
            CreateEndpoint(
                _In_ HANDLER_FN Handler,
                _In_opt_ void *Data,
                _Out_opt_ UINT64 *Out) override
            {
                return CreateEndpointOnPort(Handler, Data, nullptr, Out);
            }

            HRESULT STDMETHODCALLTYPE
            OpenEndpoint(
                _In_ const ROUTE *Route,
                _Out_opt_ UINT64 *Out) override
            {
                if (Out)
                    *Out = 0;
                if (!Route)
                    return E_POINTER;
                CM_ENTER(m_Owner.Get(), Gen::V2);
                UINT64 Handle;
                HRESULT Status = m_Owner->OpenEndpoint(*Route, false, &Handle);
                if (SUCCEEDED(Status) && Out)
                    *Out = Handle;
                return Status;
            }

            HRESULT STDMETHODCALLTYPE
            GetMessagePort(
                _In_ UINT64 Handle,
                _Outptr_ IPort **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                CM_ENTER(m_Owner.Get(), Gen::V2);
                Ref<Port> Found;
                HRESULT Status = m_Owner->EndpointPort(Handle, &Found);
                if (FAILED(Status) || !Found)
                    return Status;
                return CreatePortFace(Found.Get(), Gen::V2, reinterpret_cast<IUnknown **>(Out));
            }

            HRESULT STDMETHODCALLTYPE
            GetEndpointInfo(
                _In_ UINT64 Handle,
                _Out_opt_ ROUTE *Route) override
            {
                if (Route)
                    ZeroMemory(Route, sizeof(*Route));
                CM_ENTER(m_Owner.Get(), Gen::V2);
                ROUTE Found;
                HRESULT Status = m_Owner->EndpointInfo(Handle, &Found);
                if (SUCCEEDED(Status) && Route)
                    *Route = Found;
                return Status;
            }

            HRESULT STDMETHODCALLTYPE
            CreateTimer(
                _In_ ACTION_FN Callback,
                _In_opt_ void *Data,
                _Outptr_ ITimer **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                if (!Callback)
                    return E_POINTER;
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return CreateTimerFace(m_Owner.Get(), Gen::V2, Callback, Data, reinterpret_cast<IUnknown **>(Out));
            }

            HRESULT STDMETHODCALLTYPE
            DeferInvoke(
                _In_ ACTION_FN Callback,
                _In_opt_ void *Data,
                _In_ UINT32 Priority) override
            {
                if (!Callback)
                    return E_POINTER;
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->Post([Callback, Data]() { return Callback(Data); }, PriorityToLevel(Priority));
            }

            HRESULT STDMETHODCALLTYPE
            CloseEndpointWithFlags(
                _In_ UINT64 Handle,
                _In_ UINT32 Flags) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->CloseEndpoint(Handle, Flags);
            }

            HRESULT STDMETHODCALLTYPE
            CloseEndpoint(
                _In_ UINT64 Handle) override
            {
                return CloseEndpointWithFlags(Handle, 0);
            }

            HRESULT STDMETHODCALLTYPE
            SendWithPriority(
                _In_ UINT64 Handle,
                _In_ UINT32 Priority,
                _In_reads_bytes_opt_(Size) const void *Data,
                _In_ UINT32 Size) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->Send(Handle, Priority, Data, Size, false);
            }

            HRESULT STDMETHODCALLTYPE
            Send(
                _In_ UINT64 Handle,
                _In_reads_bytes_opt_(Size) const void *Data,
                _In_ UINT32 Size) override
            {
                return SendWithPriority(Handle, PriorityNormal, Data, Size);
            }

            HRESULT STDMETHODCALLTYPE
            SendInPlaceWithPriority(
                _In_ UINT64 Handle,
                _In_ UINT32 Priority,
                _In_ UINT32 Size,
                _Outptr_opt_ void **Data) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->SendInPlace(Handle, Priority, Size, Data, nullptr);
            }

            HRESULT STDMETHODCALLTYPE
            SendInPlace(
                _In_ UINT64 Handle,
                _In_ UINT32 Size,
                _Outptr_opt_ void **Data) override
            {
                return SendInPlaceWithPriority(Handle, PriorityNormal, Size, Data);
            }

            HRESULT STDMETHODCALLTYPE
            CancelSendInPlace(
                _In_ const void *Data) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->CancelSendInPlace(Data);
            }

            HRESULT STDMETHODCALLTYPE
            DisconnectPartitionClient(
                _In_ const GUID *Partition,
                _In_ UINT32 ProcessId,
                _In_ UINT32 ThreadId) override
            {
                UNREFERENCED_PARAMETER(ProcessId);
                UNREFERENCED_PARAMETER(ThreadId);
                if (!Partition)
                    return E_POINTER;
                return E_NOTIMPL;
            }

            HRESULT STDMETHODCALLTYPE
            DisconnectClient(
                _In_ UINT32 ProcessId,
                _In_ UINT32 ThreadId) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->DisconnectClient(ProcessId, ThreadId);
            }

            HRESULT STDMETHODCALLTYPE
            Run() override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->Run(RunUntilExit, ExitHonorExit, nullptr, Gen::V2);
            }

            HRESULT
            ExitLoop() override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->Exit(Gen::V2);
            }

            HRESULT STDMETHODCALLTYPE
            RegisterDispatchCallbackBoosted(
                _In_ DISPATCH_FN Callback,
                _In_opt_ void *Data,
                _In_ int ThreadPriority) override
            {
                if (!Callback)
                    return E_POINTER;
                if (BoostRejected(ThreadPriority))
                    return E_INVALIDARG;
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->RegisterDispatchCallback(Callback, Data, ThreadPriority);
            }

            HRESULT STDMETHODCALLTYPE
            RegisterDispatchCallback(
                _In_ DISPATCH_FN Callback,
                _In_opt_ void *Data) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->RegisterDispatchCallback(Callback, Data, 0x7FFFFFFF);
            }

            HRESULT STDMETHODCALLTYPE
            UnregisterDispatchCallback(
                _In_ DISPATCH_FN Callback,
                _In_opt_ void *Data) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->UnregisterDispatchCallback(Callback, Data);
            }

            HRESULT STDMETHODCALLTYPE
            RegisterWait(
                _In_ HANDLE Handle,
                _In_ WAIT_FN Callback,
                _In_opt_ void *Data) override
            {
                if (!Callback)
                    return E_POINTER;
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->RegisterWait(Handle, [Callback, Data](ULONG Status, HANDLE Signaled)
                {
                    return Callback(Data, Status, Signaled);
                }, 0, Gen::V2);
            }

            HRESULT STDMETHODCALLTYPE
            UnregisterWait(
                _In_ HANDLE Handle) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return m_Owner->UnregisterWait(Handle);
            }

            HRESULT STDMETHODCALLTYPE
            GetPrivateInterfaceForCoreUIComponents(
                _Outptr_ ISessionPrivate **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return CreatePrivateFace(m_Owner.Get(), Gen::V2, reinterpret_cast<IUnknown **>(Out));
            }

            HRESULT STDMETHODCALLTYPE
            JoinConversationAsNamedServer(
                _In_ PCWSTR Name,
                _In_opt_ PCWSTR ServerName,
                _In_opt_ IPort *Bound,
                _In_ SCOPE Scope,
                _In_ UINT32 Owner,
                _In_ UINT32 Style,
                _In_ UINT32 Mode,
                _In_ IConversationHost *Host,
                _Out_opt_ UINT32 *PeerId,
                _Outptr_ IConversation **Out) override
            {
                JOIN_REQUEST Request = { JoinNamedServer, Gen::V2, Name, ServerName, PortFromFace(Bound), Scope, Owner, Style, Mode, Host, PeerId, nullptr, nullptr };
                return Join(Request, Bound, Out);
            }

            HRESULT STDMETHODCALLTYPE
            JoinConversationAsServer(
                _In_ PCWSTR Name,
                _In_opt_ IPort *Bound,
                _In_ SCOPE Scope,
                _In_ UINT32 Owner,
                _In_ UINT32 Style,
                _In_ UINT32 Mode,
                _In_ IConversationHost *Host,
                _Out_opt_ UINT32 *PeerId,
                _Outptr_ IConversation **Out) override
            {
                JOIN_REQUEST Request = { JoinServer, Gen::V2, Name, nullptr, PortFromFace(Bound), Scope, Owner, Style, Mode, Host, PeerId, nullptr, nullptr };
                return Join(Request, Bound, Out);
            }

            HRESULT STDMETHODCALLTYPE
            JoinConversationAsClient(
                _In_ PCWSTR Name,
                _In_ SCOPE Scope,
                _In_ IConversationHost *Host,
                _Out_opt_ UINT32 *PeerId,
                _Outptr_ IConversation **Out) override
            {
                JOIN_REQUEST Request = { JoinClient, Gen::V2, Name, nullptr, nullptr, Scope, 0, 0, 0, Host, PeerId, nullptr, nullptr };
                return Join(Request, nullptr, Out);
            }

            HRESULT STDMETHODCALLTYPE
            JoinConversationAsManualClient(
                _In_ PCWSTR Name,
                _In_ SCOPE Scope,
                _In_ IConversationHost *Host,
                _Out_opt_ UINT32 *PeerId,
                _Out_opt_ UINT64 *UniqueId,
                _Outptr_ IConversation **Out) override
            {
                JOIN_REQUEST Request = { JoinManualClient, Gen::V2, Name, nullptr, nullptr, Scope, 0, 0, 0, Host, PeerId, nullptr, UniqueId };
                return Join(Request, nullptr, Out);
            }

            HRESULT STDMETHODCALLTYPE
            ImpersonateCaller() override
            {
                CurrentSender Sender;
                {
                    CM_ENTER(m_Owner.Get(), Gen::V2);
                    const CurrentSender &Now = m_Owner->Sender();
                    if (!Now.Valid || (Now.Info.ProcessId == GetCurrentProcessId() && !Now.Info.Indirect))
                        return Result(RCannotImpersonate);
                    Sender.Valid = Now.Valid;
                    Sender.Info = Now.Info;
                    Sender.Arrival = Now.Arrival;
                }
                return TransportImpersonate(Sender);
            }

            HRESULT STDMETHODCALLTYPE
            JoinConversationAsEagerClient(
                _In_ PCWSTR Name,
                _In_opt_ PCWSTR ServerName,
                _In_ SCOPE Scope,
                _In_ UINT32 Owner,
                _In_ UINT32 Style,
                _In_ UINT32 Mode,
                _In_ IConversationHost *Host,
                _Out_opt_ UINT32 *PeerId,
                _Out_opt_ UINT64 *UniqueId,
                _Outptr_ IConversation **Out) override
            {
                JOIN_REQUEST Request = { JoinEagerClient, Gen::V2, Name, ServerName, nullptr, Scope, Owner, Style, Mode, Host, PeerId, nullptr, UniqueId };
                return Join(Request, nullptr, Out);
            }

            /* IMessageSessionStable */

            HRESULT STDMETHODCALLTYPE
            GetMessageLoopExtensions(
                _Outptr_ IUnknown **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                IUnknown *Loop;
                HRESULT Status;
                {
                    CM_ENTER(m_Owner.Get(), Gen::V2);
                    Status = CreateLoopFace(m_Owner.Get(), Gen::V2, &Loop);
                }
                if (FAILED(Status))
                    return Status;
                Status = Loop->QueryInterface(IID_LoopStable, reinterpret_cast<void **>(Out));
                Loop->Release();
                return Status;
            }

            /* IMessageSessionFeatures */

            HRESULT STDMETHODCALLTYPE
            GetSupportedFeatures(
                _Out_opt_ UINT32 *Features) override
            {
                if (Features)
                    *Features = 5;
                return S_OK;
            }

            /* IDispatcherQueueInterop */

            HRESULT STDMETHODCALLTYPE
            SetDispatcherQueue(
                _In_opt_ void *Queue,
                _In_ bool SingleThreaded) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V2);
                m_Owner->SetQueue(Queue, SingleThreaded);
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            GetDispatcherQueue(
                _Outptr_result_maybenull_ void **Queue) override
            {
                if (!Queue)
                    return E_POINTER;
                CM_ENTER(m_Owner.Get(), Gen::V2);
                *Queue = m_Owner->Queue();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            TryDeferInvoke(
                _In_ ACTION_FN Callback,
                _In_opt_ void *Data,
                _In_ UINT32 Priority,
                _In_ bool OnlyIfRunning,
                _Out_ bool *Posted) override
            {
                if (!Posted)
                    return E_POINTER;
                *Posted = false;
                {
                    CM_ENTER(m_Owner.Get(), Gen::V2);
                    if (OnlyIfRunning && !m_Owner->LoopRunning())
                        return S_OK;
                }
                HRESULT Status = DeferInvoke(Callback, Data, Priority);
                if (SUCCEEDED(Status))
                    *Posted = true;
                return Status;
            }

        private:
            ~SessionFace() override
            {
                if (m_Owner->CachedFace(Gen::V2) == static_cast<ISession *>(this))
                    m_Owner->SetCachedFace(Gen::V2, nullptr);
            }

            HRESULT
            Join(
                _In_ JOIN_REQUEST &Request,
                _In_opt_ IUnknown *Bound,
                _Outptr_ IConversation **Out)
            {
                /* Only the eager client may leave the conversation out */
                if (!Out && Request.Method != JoinEagerClient)
                    return E_POINTER;
                if (Out)
                    *Out = nullptr;
                if (Bound && !Request.Bound)
                    FailFast(E_INVALIDARG);
                CM_ENTER(m_Owner.Get(), Gen::V2);
                return JoinConversation(m_Owner.Get(), Request, reinterpret_cast<IUnknown **>(Out));
            }

            Ref<Context> m_Owner;
            SessionImpl m_Impl;
        };
    }

    HRESULT
    CreateSessionFace(
        _In_ Context *Owner,
        _In_ Gen Layout,
        _Outptr_ IUnknown **Out)
    {
        *Out = nullptr;
        if (IUnknown *Cached = Owner->CachedFace(Layout))
        {
            Cached->AddRef();
            *Out = Cached;
            return S_OK;
        }

        if (Layout == Gen::V1)
            return CreateSessionFaceV1(Owner, Out);

        SessionFace *Made = new (std::nothrow) SessionFace(Owner);
        if (!Made)
            return E_OUTOFMEMORY;
        IUnknown *Face = static_cast<ISession *>(Made);
        Owner->SetCachedFace(Gen::V2, Face);
        *Out = Face;
        return S_OK;
    }

    HRESULT
    SessionInterface(
        _In_ Context *Owner,
        _In_ Gen Layout,
        _In_ REFIID Iid,
        _Outptr_ void **Out)
    {
        IUnknown *Face = nullptr;
        HRESULT Status;
        const bool Private = IsEqualIID(Iid, IID_SessionPrivate) || IsEqualIID(Iid, IID_SessionPrivate2);

        *Out = nullptr;
        if (IsEqualIID(Iid, IID_SessionImpl))
            return E_NOINTERFACE;
        {
            Hold Guard(Owner->Guard());
            if (Owner->Stopped())
                return E_NOINTERFACE;
            Status = Private ? CreatePrivateFace(Owner, Layout, &Face) : CreateSessionFace(Owner, Layout, &Face);
        }
        if (FAILED(Status))
            return E_NOINTERFACE;
        Status = Face->QueryInterface(Iid, Out);
        Face->Release();
        return Status;
    }

    bool
    SessionFromFace(
        _In_opt_ IUnknown *Face,
        _Out_ Context **Owner,
        _Out_ Gen *Layout)
    {
        SessionImpl *Impl = nullptr;

        *Owner = nullptr;
        *Layout = Gen::V2;
        if (!Face || FAILED(Face->QueryInterface(IID_SessionImpl, reinterpret_cast<void **>(&Impl))) || !Impl)
            return false;
        *Owner = Impl->Owner;
        *Layout = Impl->Layout;
        return true;
    }

    Port *
    PortFromFace(
        _In_opt_ IUnknown *Face)
    {
        Port *Item = nullptr;
        if (!Face || FAILED(Face->QueryInterface(IID_PortImpl, reinterpret_cast<void **>(&Item))))
            return nullptr;
        return Item;
    }

    HRESULT
    CreatePortFace(
        _In_ Port *Item,
        _In_ Gen Layout,
        _Outptr_ IUnknown **Out)
    {
        PortFace *Made = new (std::nothrow) PortFace(Item, Layout);
        if (!Made)
            return E_OUTOFMEMORY;
        *Out = Layout == Gen::V1 ? static_cast<IUnknown *>(static_cast<IPortV1 *>(Made)) : static_cast<IUnknown *>(static_cast<IPort *>(Made));
        return S_OK;
    }

    HRESULT
    CreateLoopFace(
        _In_ Context *Owner,
        _In_ Gen Layout,
        _Outptr_ IUnknown **Out);

    HRESULT
    CreateInfoFace(
        _In_ Context *Owner,
        _In_ Gen Layout,
        _Outptr_ IUnknown **Out)
    {
        InfoFace *Made = new (std::nothrow) InfoFace(Owner, Layout);
        if (!Made)
            return E_OUTOFMEMORY;
        *Out = Layout == Gen::V1 ? static_cast<IUnknown *>(static_cast<IInfoV1 *>(Made)) : static_cast<IUnknown *>(static_cast<IInfo *>(Made));
        return S_OK;
    }

    HRESULT
    CreateTimerFace(
        _In_ Context *Owner,
        _In_ Gen Layout,
        _In_ ACTION_FN Callback,
        _In_opt_ void *Data,
        _Outptr_ IUnknown **Out)
    {
        Timer *Item = new (std::nothrow) Timer(Owner, [Callback, Data]() { return Callback(Data); }, Layout);
        if (!Item)
            return E_OUTOFMEMORY;
        TimerFace *Made = new (std::nothrow) TimerFace(Item, Layout);
        Item->Release();
        if (!Made)
            return E_OUTOFMEMORY;
        *Out = Layout == Gen::V1 ? static_cast<IUnknown *>(static_cast<ITimerV1 *>(Made)) : static_cast<IUnknown *>(static_cast<ITimer *>(Made));
        return S_OK;
    }

    HRESULT
    CreateGroupFace(
        _In_ Context *Owner,
        _In_ std::function<HRESULT(bool *)> Handler,
        _In_ std::function<HRESULT()> CancelHandler,
        _In_ bool Batch,
        _Outptr_ IGroup **Out)
    {
        Group *Item = new (std::nothrow) Group(Owner, std::move(Handler), std::move(CancelHandler), Batch);
        if (!Item)
            return E_OUTOFMEMORY;
        GroupFace *Made = new (std::nothrow) GroupFace(Item);
        Item->Release();
        if (!Made)
            return E_OUTOFMEMORY;
        *Out = Made;
        return S_OK;
    }

    HRESULT CreateLoopFaceV1(_In_ Context *Owner, _Outptr_ IUnknown **Out);
    HRESULT CreatePrivateFaceV1(_In_ Context *Owner, _Outptr_ IUnknown **Out);

    HRESULT
    CreateLoopFace(
        _In_ Context *Owner,
        _In_ Gen Layout,
        _Outptr_ IUnknown **Out)
    {
        if (Layout == Gen::V1)
            return CreateLoopFaceV1(Owner, Out);
        LoopFace *Made = new (std::nothrow) LoopFace(Owner);
        if (!Made)
            return E_OUTOFMEMORY;
        *Out = static_cast<ILoop *>(Made);
        return S_OK;
    }

    HRESULT
    CreatePrivateFace(
        _In_ Context *Owner,
        _In_ Gen Layout,
        _Outptr_ IUnknown **Out)
    {
        if (Layout == Gen::V1)
            return CreatePrivateFaceV1(Owner, Out);
        PrivateFace *Made = new (std::nothrow) PrivateFace(Owner);
        if (!Made)
            return E_OUTOFMEMORY;
        *Out = Made;
        return S_OK;
    }

    /* Ports */

    HRESULT
    MakePort(
        _In_ Context *Owner,
        _In_opt_ PSECURITY_DESCRIPTOR Sd,
        _In_opt_ PCWSTR Name,
        _In_ UINT32 Kind,
        _Out_ Ref<Port> *Out)
    {
        HRESULT Status;

        *Out = nullptr;
        Port *Raw = new (std::nothrow) Port(Owner, Kind);
        if (!Raw)
            return E_OUTOFMEMORY;
        Ref<Port> Item = Ref<Port>::Adopt(Raw);
        Owner->AddPort(Raw);

        {
            Unhold Open(Owner->Guard());
            Status = TransportListen(Raw, Sd);
        }
        if (FAILED(Status))
            return Status;

        if (Name && *Name)
        {
            ROUTE Route = {};
            Route.ProcessId = GetCurrentProcessId();
            Route.ThreadId = Owner->ThreadId();
            Route.ContextTag = Owner->Tag();
            Route.PortId = Raw->Id();
            const UINT32 Scope = Kind == 1 ? 5 : 1;
            {
                Unhold Open(Owner->Guard());
                Status = RegistrarPublish(Name, Scope, Route);
            }
            if (FAILED(Status))
                return Status;
            Raw->Name = Name;
            Raw->NameScope = Scope;
        }

        *Out = std::move(Item);
        return S_OK;
    }

    HRESULT
    OpenNamedPort(
        _In_ Context *Owner,
        _In_ PCWSTR Name,
        _In_ UINT32 Scope,
        _Out_ Ref<Port> *Out)
    {
        ROUTE Route;
        HRESULT Status;

        *Out = nullptr;
        {
            Unhold Open(Owner->Guard());
            Status = RegistrarFind(Name, Scope, 0, 0, &Route);
        }
        if (FAILED(Status))
            return Status;

        Ref<Link> Peer;
        if (Route.ProcessId == GetCurrentProcessId())
        {
            Peer = FindLinkByTag(Route.ProcessId, Route.ContextTag, GUID_NULL);
            if (!Peer)
                return Result(RInvalidDestination);
        }
        else
        {
            {
                Unhold Open(Owner->Guard());
                Status = TransportConnect(Owner, Route, &Peer);
            }
            if (FAILED(Status))
                return Status;
            if (FAILED(Peer->Status))
                return Peer->Status;
            if (Peer->Reverse)
            {
                *Out = Peer->Reverse;
                return S_OK;
            }
        }

        Port *Raw = new (std::nothrow) Port(Owner, 0);
        if (!Raw)
            return E_OUTOFMEMORY;
        Ref<Port> Made = Ref<Port>::Adopt(Raw);
        Raw->SetReverse(true);
        Raw->ReverseLink = Peer->Id;
        Owner->AddPort(Raw);
        if (!Peer->Local)
            Peer->Reverse = Made;
        *Out = std::move(Made);
        return S_OK;
    }

    /* Remote identities */

    HRESULT
    AllocateRemote(
        _In_ Context *Owner,
        _In_ const ROUTE &Peer,
        _Out_ ROUTE *Route,
        _Out_ UINT64 *Control,
        _Out_ UINT64 *Handle)
    {
        UINT64 Identity = 0;
        HRESULT Status;
        Ref<Link> Target;

        *Control = 0;
        *Handle = 0;
        if (Peer.ProcessId == GetCurrentProcessId())
        {
            Target = FindLink(HandleLink(Peer.Identity));
            if (!Target || !Target->Local)
                return Result(RInvalidDestination);
            Ref<Context> Other = Target->Local;
            Unhold Open(Owner->Guard());
            Hold Guard(Other->Guard());
            Status = Other->ReserveIdentity(&Identity);
        }
        else
        {
            Unhold Open(Owner->Guard());
            Status = TransportConnect(Owner, Peer, &Target);
            if (SUCCEEDED(Status))
                Status = TransportReserveIdentity(Owner, Target.Get(), &Identity);
        }
        if (FAILED(Status))
            return Status;

        *Route = Peer;
        Route->Identity = (Identity & IdentityMask) | (Target->Local ? (static_cast<UINT64>(Target->Id) << LinkShift) : Target->PeerBase);
        *Handle = (Identity & IdentityMask) | RemoteFlag | (static_cast<UINT64>(Target->Id) << LinkShift);
        return S_OK;
    }

    HRESULT
    FreeRemote(
        _In_ Context *Owner,
        _In_ UINT64 Handle,
        _In_ const ROUTE &Route)
    {
        UNREFERENCED_PARAMETER(Handle);

        if (Route.ProcessId == GetCurrentProcessId())
        {
            Ref<Link> Target = FindLink(HandleLink(Route.Identity));
            if (!Target || !Target->Local)
                return Result(RInvalidDestination);
            Ref<Context> Other = Target->Local;
            Unhold Open(Owner->Guard());
            Hold Guard(Other->Guard());
            Other->ReleaseIdentity(Route.Identity);
            return S_OK;
        }

        Ref<Link> Target = FindLink(HandleLink(Handle));
        if (!Target)
            return Result(RInvalidDestination);
        Unhold Open(Owner->Guard());
        TransportReleaseIdentity(Target.Get(), Route.Identity);
        return S_OK;
    }

    HRESULT
    ClaimRemote(
        _In_ Context *Owner,
        _In_ const ROUTE &Route,
        _In_ const ROUTE &Peer,
        _In_ HANDLER_FN Handler,
        _In_opt_ void *Data,
        _Out_ Endpoint **Made)
    {
        *Made = nullptr;
        if (Route.ProcessId != GetCurrentProcessId() || Route.ThreadId != Owner->ThreadId())
            return E_INVALIDARG;

        if (Peer.ProcessId == GetCurrentProcessId())
        {
            Ref<Link> Target = FindLink(HandleLink(Peer.Identity));
            if (!Target || !Target->Local)
                return E_INVALIDARG;
        }
        else
        {
            if (IsEqualGUID(Peer.PortId, GUID_NULL))
                return E_INVALIDARG;
            UINT64 Existing;
            Owner->FindTarget(Peer, &Existing);
            if (!Existing)
                return E_INVALIDARG;
        }

        return Owner->ClaimIdentity(Route.Identity, [Handler, Data](const void *Message, int Length)
        {
            return Handler(Data, Message, Length);
        }, Data, Made);
    }
}
