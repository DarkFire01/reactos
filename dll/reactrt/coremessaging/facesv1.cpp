/*
 * PROJECT:     ReactOS Core Messaging
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     CoreUI session objects in the 14393 layout
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "faces.hpp"

namespace cm
{
    namespace
    {
        /* Resources shared with SendResource; odd ids name in-process copies */
        struct Resource
        {
            std::vector<BYTE> Data;
            LONG Opens = 0;
            HANDLE Section = nullptr;
            void *View = nullptr;
            UINT32 Size = 0;
        };

        Lock *ResourceGuard;
        std::map<UINT32, Resource> *Resources;
        UINT32 NextResource = 1;
        volatile LONG CookieCounter;

        bool
        WaitKindValid(
            _In_ UINT32 Kind)
        {
            return Kind == 0 || Kind == 1 || Kind == 3;
        }

        /* Timer coalescer */

        class CoalescerFace final : public ICoalescerV1, private FaceRefs
        {
        public:
            explicit CoalescerFace(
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
                if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_Coalescer))
                {
                    *Out = static_cast<ICoalescerV1 *>(this);
                    AddRef();
                    return S_OK;
                }
                return E_NOINTERFACE;
            }

            HRESULT STDMETHODCALLTYPE
            Register(
                _In_ UINT32 Interval,
                _In_ COALESCED_FN Callback,
                _In_opt_ void *Data,
                _Out_ INT64 *Cookie) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                const UINT32 Serial = static_cast<UINT32>(InterlockedIncrement(&CookieCounter));
                const INT64 Made = static_cast<INT64>((static_cast<UINT64>(Interval) << 32) | Serial);

                Bucket &Target = m_Buckets[Interval];
                if (!Target.Clock)
                {
                    /* The coalescer lives as long as the session; its timers stop first */
                    CoalescerFace *Self = this;
                    Target.Clock = Ref<Timer>::Adopt(new Timer(m_Owner.Get(), [Self, Interval]() { return Self->Fire(Interval); }, Gen::V1));
                }
                Target.Pending.push_back({ Made, Callback, Data, false });
                if (!Target.Clock->Active())
                    Target.Clock->SetRelative(static_cast<INT64>(Interval) * 10000, 0);
                *Cookie = Made;
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            Cancel(
                _In_ INT64 Cookie) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                auto Found = m_Buckets.find(static_cast<UINT32>(static_cast<UINT64>(Cookie) >> 32));
                if (Found == m_Buckets.end())
                    FailFast(E_INVALIDARG);

                Bucket &Target = Found->second;
                for (auto Item = Target.Pending.begin(); Item != Target.Pending.end(); ++Item)
                {
                    if (Item->Cookie == Cookie)
                    {
                        Target.Pending.erase(Item);
                        if (Target.Pending.empty() && Target.Clock)
                            Target.Clock->Cancel();
                        return S_OK;
                    }
                }
                for (auto &Item : Target.Firing)
                {
                    if (Item.Cookie == Cookie && !Item.Canceled)
                    {
                        Item.Canceled = true;
                        return S_OK;
                    }
                }
                FailFast(E_INVALIDARG);
            }

        private:
            struct Entry
            {
                INT64 Cookie;
                COALESCED_FN Callback;
                void *Data;
                bool Canceled;
            };

            struct Bucket
            {
                Ref<Timer> Clock;
                std::vector<Entry> Pending;
                std::vector<Entry> Firing;
            };

            ~CoalescerFace() override
            {
                for (auto &Item : m_Buckets)
                {
                    if (Item.second.Clock)
                        Item.second.Clock->Cancel();
                }
            }

            HRESULT
            Fire(
                _In_ UINT32 Interval)
            {
                Hold Guard(m_Owner->Guard());
                Bucket &Target = m_Buckets[Interval];
                Target.Firing.swap(Target.Pending);
                for (size_t Index = 0; Index < Target.Firing.size(); Index += 1)
                {
                    const Entry Item = Target.Firing[Index];
                    if (Target.Firing[Index].Canceled)
                        continue;
                    Target.Firing[Index].Canceled = true;
                    HRESULT Status;
                    {
                        Unhold Open(m_Owner->Guard());
                        Status = Item.Callback(Item.Data, Item.Cookie);
                    }
                    CheckCallback(Status);
                }
                Target.Firing.clear();
                return S_OK;
            }

            Ref<Context> m_Owner;
            std::map<UINT32, Bucket> m_Buckets;
        };

        /* Loop extensions */

        class LoopFaceV1 final : public ILoopV1, private FaceRefs
        {
        public:
            explicit LoopFaceV1(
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
                {
                    *Out = static_cast<ILoopV1 *>(this);
                    AddRef();
                    return S_OK;
                }
                return E_NOINTERFACE;
            }

            HRESULT STDMETHODCALLTYPE
            Run(
                _In_ UINT32 Mode) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->Run(Mode, ExitHonorExit, nullptr, Gen::V1);
            }

            HRESULT STDMETHODCALLTYPE
            IgnoreWindowMessages() override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->IgnoreWindowMessages();
            }

            HRESULT STDMETHODCALLTYPE
            RegisterDispatchWatchdog(
                _In_ WATCHDOG_FN Callback,
                _In_opt_ void *Data,
                _In_ INT64 Timeout) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->RegisterWatchdog(Callback, Data, Timeout);
            }

            HRESULT STDMETHODCALLTYPE
            UnregisterDispatchWatchdog(
                _In_ WATCHDOG_FN Callback,
                _In_opt_ void *Data) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->UnregisterWatchdog(Callback, Data);
            }

            HRESULT STDMETHODCALLTYPE
            Wait(
                _In_ UINT32 Count,
                _In_reads_opt_(Count) HANDLE *Handles,
                _In_ UINT32 Timeout,
                _In_ UINT32 Flags,
                _Out_opt_ ULONG *Status) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->Wait(Count, Handles, Timeout, Flags, Status);
            }

            HRESULT STDMETHODCALLTYPE
            GetIsRunning(
                _Out_opt_ bool *Running) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                if (Running)
                    *Running = m_Owner->IsRunning();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            UrgentExit() override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->UrgentExit();
            }

            HRESULT STDMETHODCALLTYPE
            CheckForNewWork(
                _Out_ bool *Found) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->CheckForNewWork(Found);
            }

            HRESULT STDMETHODCALLTYPE
            AssumeLoopActive() override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                m_Owner->AssumeActive();
                return S_OK;
            }

        private:
            Ref<Context> m_Owner;
        };

        /* Private interface for CoreUIComponents */

        class PrivateFaceV1 final : public ISessionPrivateV1, private FaceRefs
        {
        public:
            explicit PrivateFaceV1(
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
                if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_SessionPrivate))
                {
                    *Out = static_cast<ISessionPrivateV1 *>(this);
                    AddRef();
                    return S_OK;
                }
                if (IsEqualIID(Iid, IID_SessionPrivate2))
                    return E_NOINTERFACE;
                return SessionInterface(m_Owner.Get(), Gen::V1, Iid, Out);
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
                CM_ENTER(m_Owner.Get(), Gen::V1);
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
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->AddListener(Listener, Gen::V1);
            }

            HRESULT STDMETHODCALLTYPE
            RemoveListener(
                _In_ ISessionListener *Listener) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->RemoveListener(Listener);
            }

            HRESULT STDMETHODCALLTYPE
            PingAndWait(
                _In_ UINT32 Handle,
                _Out_writes_bytes_opt_(ReplySize) void *Reply,
                _In_ UINT32 ReplySize) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->PingAndWait(HandleFromV1(Handle), Reply, ReplySize);
            }

            HRESULT STDMETHODCALLTYPE
            SetPendingPingResult(
                _In_reads_bytes_opt_(Size) void *Data,
                _In_ UINT32 Size) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->SetPendingPingResult(Data, Size, Gen::V1);
            }

            HRESULT STDMETHODCALLTYPE
            FlushImmediately(
                _In_ UINT32 Handle) override
            {
                UNREFERENCED_PARAMETER(Handle);
                CM_ENTER(m_Owner.Get(), Gen::V1);
                m_Owner->FlushOutbound();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            Send(
                _In_ UINT32 Handle,
                _In_ UINT32 Priority,
                _In_reads_bytes_opt_(Size) void *Data,
                _In_ UINT32 Size) override
            {
                UNREFERENCED_PARAMETER(Priority);
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->Send(HandleFromV1(Handle), PriorityNormal, Data, Size, true);
            }

            HRESULT STDMETHODCALLTYPE
            AllocateMessage(
                _In_ UINT32 Handle,
                _In_ UINT32 Priority,
                _In_ UINT32 Size,
                _Out_ bool *NeedsFlush,
                _Outptr_opt_ void **Data) override
            {
                UNREFERENCED_PARAMETER(Priority);
                if (!NeedsFlush)
                    return E_POINTER;
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->SendInPlace(HandleFromV1(Handle), PriorityNormal, Size, Data, NeedsFlush);
            }

            HRESULT STDMETHODCALLTYPE
            FlushMessage(
                _In_ void *Data) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->FlushMessage(Data);
            }

            HRESULT STDMETHODCALLTYPE
            AllocateRemoteEndpoint(
                _In_ ROUTE_V1 *Peer,
                _Out_ ROUTE_V1 *Route,
                _Out_ UINT32 *Control,
                _Out_ UINT32 *Handle) override
            {
                ZeroMemory(Route, sizeof(*Route));
                *Control = 0;
                *Handle = 0;
                CM_ENTER(m_Owner.Get(), Gen::V1);
                ROUTE Wide;
                ROUTE Made;
                UINT64 WideControl;
                UINT64 WideHandle;
                RouteFromV1(*Peer, &Wide);
                HRESULT Status = AllocateRemote(m_Owner.Get(), Wide, &Made, &WideControl, &WideHandle);
                if (FAILED(Status))
                    return Status;
                RouteToV1(Made, Route);
                *Control = HandleToV1(WideControl);
                *Handle = HandleToV1(WideHandle);
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            CreateEndpoint(
                _In_ HANDLER_FN Handler,
                _In_opt_ void *Data,
                _In_opt_ IPortV1 *Bound,
                _Outptr_opt_ void **Made) override
            {
                if (!Handler)
                    return E_POINTER;
                Port *Target = PortFromFace(Bound);
                if (Bound && !Target)
                    FailFast(E_INVALIDARG);
                CM_ENTER(m_Owner.Get(), Gen::V1);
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
                _In_ ROUTE_V1 *Route,
                _In_ ROUTE_V1 *Peer,
                _In_ HANDLER_FN Handler,
                _In_opt_ void *Data,
                _Outptr_ void **Made) override
            {
                if (!Route || !Peer || !Handler || !Made || !Route->Identity)
                    return E_POINTER;
                *Made = nullptr;
                CM_ENTER(m_Owner.Get(), Gen::V1);
                ROUTE WideRoute;
                ROUTE WidePeer;
                RouteFromV1(*Route, &WideRoute);
                RouteFromV1(*Peer, &WidePeer);
                Endpoint *Item;
                HRESULT Status = ClaimRemote(m_Owner.Get(), WideRoute, WidePeer, Handler, Data, &Item);
                if (SUCCEEDED(Status))
                    *Made = Item;
                return Status;
            }

            HRESULT STDMETHODCALLTYPE
            CloseEndpoint(
                _In_ void *Item) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->CloseEndpointObject(static_cast<Endpoint *>(Item));
            }

            HRESULT STDMETHODCALLTYPE
            GetEndpoint(
                _In_ void *Item,
                _Out_ UINT32 *Handle) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                Endpoint *Target = static_cast<Endpoint *>(Item);
                if (!Target || Target->Owner() != m_Owner.Get() || Target->Closed())
                    return Result(RInvalidHandle);
                *Handle = HandleToV1(Target->Handle());
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            NotifyRemoteEndpointFreed(
                _In_ UINT32 Handle,
                _In_ ROUTE_V1 *Route) override
            {
                if (!Route)
                    return E_POINTER;
                CM_ENTER(m_Owner.Get(), Gen::V1);
                ROUTE Wide;
                RouteFromV1(*Route, &Wide);
                return FreeRemote(m_Owner.Get(), HandleFromV1(Handle), Wide);
            }

            HRESULT STDMETHODCALLTYPE
            EstablishConnection(
                _In_ ROUTE_V1 *Route,
                _Out_ UINT32 *Out) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                ROUTE Wide;
                UINT64 Handle;
                RouteFromV1(*Route, &Wide);
                HRESULT Status = m_Owner->OpenEndpoint(Wide, true, &Handle);
                *Out = SUCCEEDED(Status) ? HandleToV1(Handle) : 0;
                return Status;
            }

            HRESULT STDMETHODCALLTYPE
            GetConnectionStatus(
                _In_ UINT32 Handle,
                _Out_ HRESULT *Status) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                *Status = m_Owner->ConnectionStatus(HandleFromV1(Handle));
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            GetMessagePort(
                _In_ UINT32 Handle,
                _Outptr_ IPortV1 **Out) override
            {
                *Out = nullptr;
                CM_ENTER(m_Owner.Get(), Gen::V1);
                Ref<Port> Found;
                if (FAILED(m_Owner->EndpointPort(HandleFromV1(Handle), &Found)))
                    FailFast(Result(RInvalidHandle));
                if (!Found)
                    return S_OK;
                return CreatePortFace(Found.Get(), Gen::V1, reinterpret_cast<IUnknown **>(Out));
            }

            HRESULT STDMETHODCALLTYPE
            GetEndpointInfo(
                _In_ UINT32 Handle,
                _Out_opt_ ROUTE_V1 *Route) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                ROUTE Found;
                if (FAILED(m_Owner->EndpointInfo(HandleFromV1(Handle), &Found)))
                    FailFast(Result(RInvalidHandle));
                if (Route)
                    RouteToV1(Found, Route);
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            GetRoutingInfo(
                _In_ void *Item,
                _Out_ ROUTE_V1 *Route) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                Endpoint *Target = static_cast<Endpoint *>(Item);
                if (!Target || Target->Owner() != m_Owner.Get() || Target->Closed())
                    return Result(RInvalidHandle);
                ROUTE Wide;
                m_Owner->EndpointRoute(Target, &Wide);
                RouteToV1(Wide, Route);
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            GetEndpointData(
                _In_ UINT32 Identity,
                _Outptr_result_maybenull_ void **Data) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                *Data = m_Owner->EndpointData(HandleFromV1(Identity));
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            GetTargetEndpoint(
                _In_ ROUTE_V1 *Route,
                _Out_ UINT32 *Out) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                ROUTE Wide;
                UINT64 Handle;
                RouteFromV1(*Route, &Wide);
                HRESULT Status = m_Owner->FindTarget(Wide, &Handle);
                *Out = HandleToV1(Handle);
                return Status;
            }

            HRESULT STDMETHODCALLTYPE
            QueryEndpointCounts(
                _Out_ int *Used,
                _Out_ int *Free) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                m_Owner->CountEndpoints(Used, Free, Gen::V1);
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            CreateConversation(
                _In_ PCWSTR Name,
                _In_ SCOPE Scope,
                _In_opt_ IPortV1 *Bound,
                _In_ UINT32 Owner,
                _In_ UINT32 Restart,
                _In_ UINT32 Mode,
                _In_ IConversationHostV1 *Host,
                _Outptr_ IConversationV1 **Out) override
            {
                JOIN_REQUEST Request = { JoinCreateV1, Gen::V1, Name, nullptr, PortFromFace(Bound), Scope, Owner, Restart, Mode, Host, nullptr, nullptr, nullptr };
                if (Bound && !Request.Bound)
                    FailFast(E_INVALIDARG);
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return JoinConversation(m_Owner.Get(), Request, reinterpret_cast<IUnknown **>(Out));
            }

            HRESULT STDMETHODCALLTYPE
            ConnectToConversation(
                _In_ PCWSTR Name,
                _In_ SCOPE Scope,
                _In_ IConversationHostV1 *Host,
                _Out_opt_ UINT32 *PeerId,
                _Out_opt_ UINT32 *HubItem,
                _Outptr_ IConversationV1 **Out) override
            {
                JOIN_REQUEST Request = { JoinConnectV1, Gen::V1, Name, nullptr, nullptr, Scope, 0, 0, 0, Host, PeerId, HubItem, nullptr };
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return JoinConversation(m_Owner.Get(), Request, reinterpret_cast<IUnknown **>(Out));
            }

            HRESULT STDMETHODCALLTYPE
            IsReversePort(
                _In_ IPortV1 *Item,
                _Out_ bool *Reverse) override
            {
                Port *Target = PortFromFace(Item);
                if (!Target)
                    FailFast(E_INVALIDARG);
                *Reverse = Target->Reverse();
                return S_OK;
            }

        private:
            Ref<Context> m_Owner;
        };

        /* The session */

        class SessionFaceV1 final : public ISessionV1, private FaceRefs
        {
        public:
            explicit SessionFaceV1(
                _In_ Context *Owner) : m_Owner(Owner)
            {
                m_Impl.Owner = Owner;
                m_Impl.Layout = Gen::V1;
            }

            ULONG STDMETHODCALLTYPE AddRef() override { return AddRefCore(); }

            ULONG STDMETHODCALLTYPE
            Release() override
            {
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
                {
                    *Out = static_cast<ISessionV1 *>(this);
                    AddRef();
                    return S_OK;
                }
                if (IsEqualIID(Iid, IID_SessionPrivate))
                    return SessionInterface(m_Owner.Get(), Gen::V1, Iid, Out);
                return E_NOINTERFACE;
            }

            HRESULT STDMETHODCALLTYPE
            GetMessageRegistrar(
                _Outptr_ IRegistrarV1 **Out) override
            {
                *Out = nullptr;
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return CreateRegistrarFace(m_Owner.Get(), Gen::V1, reinterpret_cast<IUnknown **>(Out));
            }

            HRESULT STDMETHODCALLTYPE
            GetMessageInfo(
                _Outptr_ IInfoV1 **Out) override
            {
                *Out = nullptr;
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return CreateInfoFace(m_Owner.Get(), Gen::V1, reinterpret_cast<IUnknown **>(Out));
            }

            HRESULT STDMETHODCALLTYPE
            GetMessageLoopExtensions(
                _Outptr_ ILoopV1 **Out) override
            {
                *Out = nullptr;
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return CreateLoopFace(m_Owner.Get(), Gen::V1, reinterpret_cast<IUnknown **>(Out));
            }

            HRESULT STDMETHODCALLTYPE
            CreatePortNamed(
                _In_opt_ PSECURITY_DESCRIPTOR Sd,
                _In_opt_ PCWSTR Name,
                _Outptr_ IPortV1 **Out) override
            {
                *Out = nullptr;
                CM_ENTER(m_Owner.Get(), Gen::V1);
                Ref<Port> Made;
                HRESULT Status = MakePort(m_Owner.Get(), Sd, Name, 0, &Made);
                if (FAILED(Status))
                    return Status;
                return CreatePortFace(Made.Get(), Gen::V1, reinterpret_cast<IUnknown **>(Out));
            }

            HRESULT STDMETHODCALLTYPE
            CreatePort(
                _In_opt_ PSECURITY_DESCRIPTOR Sd,
                _Outptr_ IPortV1 **Out) override
            {
                return CreatePortNamed(Sd, nullptr, Out);
            }

            HRESULT STDMETHODCALLTYPE
            OpenPort(
                _In_ PCWSTR Name,
                _Outptr_ IPortV1 **Out) override
            {
                *Out = nullptr;
                if (!Name || !*Name)
                    return E_POINTER;
                CM_ENTER(m_Owner.Get(), Gen::V1);
                Ref<Port> Found;
                HRESULT Status = OpenNamedPort(m_Owner.Get(), Name, 1, &Found);
                if (FAILED(Status) || !Found)
                    return Status;
                return CreatePortFace(Found.Get(), Gen::V1, reinterpret_cast<IUnknown **>(Out));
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
                CM_ENTER(m_Owner.Get(), Gen::V1);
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
                _In_opt_ IPortV1 *Bound,
                _Out_opt_ UINT32 *Out) override
            {
                if (Out)
                    *Out = 0;
                if (!Handler)
                    return E_POINTER;
                Port *Target = PortFromFace(Bound);
                if (Bound && !Target)
                    FailFast(E_INVALIDARG);
                CM_ENTER(m_Owner.Get(), Gen::V1);
                UINT64 Handle;
                HRESULT Status = m_Owner->CreateEndpoint([Handler, Data](const void *Message, int Length)
                {
                    return Handler(Data, Message, Length);
                }, Data, Target, &Handle, nullptr);
                if (SUCCEEDED(Status) && Out)
                    *Out = HandleToV1(Handle);
                return Status;
            }

            HRESULT STDMETHODCALLTYPE
            CreateEndpoint(
                _In_ HANDLER_FN Handler,
                _In_opt_ void *Data,
                _Out_opt_ UINT32 *Out) override
            {
                return CreateEndpointOnPort(Handler, Data, nullptr, Out);
            }

            HRESULT STDMETHODCALLTYPE
            OpenEndpoint(
                _In_ ROUTE_V1 *Route,
                _Out_opt_ UINT32 *Out) override
            {
                if (Out)
                    *Out = 0;
                if (!Route)
                    return E_POINTER;
                CM_ENTER(m_Owner.Get(), Gen::V1);
                ROUTE Wide;
                UINT64 Handle;
                RouteFromV1(*Route, &Wide);
                HRESULT Status = m_Owner->OpenEndpoint(Wide, false, &Handle);
                if (SUCCEEDED(Status) && Out)
                    *Out = HandleToV1(Handle);
                return Status;
            }

            HRESULT STDMETHODCALLTYPE
            GetMessagePort(
                _In_ UINT32 Handle,
                _Outptr_ IPortV1 **Out) override
            {
                *Out = nullptr;
                CM_ENTER(m_Owner.Get(), Gen::V1);
                Ref<Port> Found;
                HRESULT Status = m_Owner->EndpointPort(HandleFromV1(Handle), &Found);
                if (FAILED(Status) || !Found)
                    return Status;
                return CreatePortFace(Found.Get(), Gen::V1, reinterpret_cast<IUnknown **>(Out));
            }

            HRESULT STDMETHODCALLTYPE
            GetEndpointInfo(
                _In_ UINT32 Handle,
                _Out_opt_ ROUTE_V1 *Route) override
            {
                if (Route)
                    ZeroMemory(Route, sizeof(*Route));
                CM_ENTER(m_Owner.Get(), Gen::V1);
                ROUTE Found;
                HRESULT Status = m_Owner->EndpointInfo(HandleFromV1(Handle), &Found);
                if (SUCCEEDED(Status) && Route)
                    RouteToV1(Found, Route);
                return Status;
            }

            HRESULT STDMETHODCALLTYPE
            CreateTimer(
                _In_ ACTION_FN Callback,
                _In_opt_ void *Data,
                _Outptr_ ITimerV1 **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                if (!Callback)
                    return E_POINTER;
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return CreateTimerFace(m_Owner.Get(), Gen::V1, Callback, Data, reinterpret_cast<IUnknown **>(Out));
            }

            HRESULT STDMETHODCALLTYPE
            DeferInvoke(
                _In_ ACTION_FN Callback,
                _In_opt_ void *Data,
                _In_ UINT32 Priority) override
            {
                if (!Callback)
                    return E_POINTER;
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->Post([Callback, Data]() { return Callback(Data); }, PriorityToLevel(Priority));
            }

            HRESULT STDMETHODCALLTYPE
            CloseEndpointWithFlags(
                _In_ UINT32 Handle,
                _In_ UINT32 Flags) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->CloseEndpoint(HandleFromV1(Handle), Flags);
            }

            HRESULT STDMETHODCALLTYPE
            CloseEndpoint(
                _In_ UINT32 Handle) override
            {
                return CloseEndpointWithFlags(Handle, 0);
            }

            HRESULT STDMETHODCALLTYPE
            SendWithPriority(
                _In_ UINT32 Handle,
                _In_ UINT32 Priority,
                _In_reads_bytes_opt_(Size) void *Data,
                _In_ UINT32 Size) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->Send(HandleFromV1(Handle), Priority, Data, Size, false);
            }

            HRESULT STDMETHODCALLTYPE
            Send(
                _In_ UINT32 Handle,
                _In_reads_bytes_opt_(Size) void *Data,
                _In_ UINT32 Size) override
            {
                return SendWithPriority(Handle, PriorityNormal, Data, Size);
            }

            HRESULT STDMETHODCALLTYPE
            SendInPlaceWithPriority(
                _In_ UINT32 Handle,
                _In_ UINT32 Priority,
                _In_ UINT32 Size,
                _Outptr_opt_ void **Data) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->SendInPlace(HandleFromV1(Handle), Priority, Size, Data, nullptr);
            }

            HRESULT STDMETHODCALLTYPE
            SendInPlace(
                _In_ UINT32 Handle,
                _In_ UINT32 Size,
                _Outptr_opt_ void **Data) override
            {
                return SendInPlaceWithPriority(Handle, PriorityNormal, Size, Data);
            }

            HRESULT STDMETHODCALLTYPE
            CancelSendInPlace(
                _In_ void *Data) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->CancelSendInPlace(Data);
            }

            HRESULT STDMETHODCALLTYPE
            SendResource(
                _In_ UINT32 Handle,
                _In_reads_bytes_(Size) void *Data,
                _In_ UINT32 Size,
                _In_opt_ ACTION_FN OnRelease,
                _In_opt_ void *ReleaseContext,
                _Out_ UINT32 *Made) override
            {
                if (!Handle)
                    return Result(RInvalidDestination);
                if (!Data)
                    return E_POINTER;
                CM_ENTER(m_Owner.Get(), Gen::V1);
                UINT64 Target;
                HRESULT Status = m_Owner->ResolveTarget(HandleFromV1(Handle), false, &Target);
                if (FAILED(Status))
                    return Status;
                Ref<Link> Peer = FindLink(HandleLink(Target));
                if (!Peer)
                    return Result(RInvalidDestination);

                UINT32 Id;
                if (Peer->Local)
                {
                    Hold Guard(*ResourceGuard);
                    Id = (NextResource << 1) | 1;
                    NextResource += 1;
                    Resource &Entry = (*Resources)[Id];
                    const BYTE *Bytes = static_cast<const BYTE *>(Data);
                    Entry.Data.assign(Bytes, Bytes + Size);
                    Entry.Size = Size;
                }
                else
                {
                    if (!m_Owner->LoopActive())
                        return Result(RNotInLoop);
                    Status = ShareAcrossProcesses(Peer->ProcessId, Data, Size, &Id);
                    if (FAILED(Status))
                        return Status;
                }

                if (OnRelease)
                {
                    Unhold Open(m_Owner->Guard());
                    CheckCallback(OnRelease(ReleaseContext));
                }
                *Made = Id;
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            OpenResource(
                _In_ UINT32 Id,
                _Outptr_ void **Data,
                _Out_ UINT32 *Size) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                Hold Guard(*ResourceGuard);
                auto Found = Resources->find(Id);
                if (Found == Resources->end())
                {
                    if (Id & 1)
                        return Result(RInvalidHandle);

                    /* A section handle another process duplicated into this one */
                    HANDLE Section = ULongToHandle(Id);
                    void *View = MapViewOfFile(Section, FILE_MAP_READ, 0, 0, 0);
                    if (!View)
                        return Result(RInvalidHandle);
                    Resource &Entry = (*Resources)[Id];
                    Entry.Section = Section;
                    Entry.View = View;
                    Entry.Size = *static_cast<UINT32 *>(View);
                    Found = Resources->find(Id);
                }

                Resource &Entry = Found->second;
                Entry.Opens += 1;
                *Data = Entry.View ? static_cast<BYTE *>(Entry.View) + sizeof(UINT32) : Entry.Data.data();
                *Size = Entry.Size;
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            CloseResource(
                _In_ UINT32 Id) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                Hold Guard(*ResourceGuard);
                auto Found = Resources->find(Id);
                if (Found == Resources->end())
                    return Result(RInvalidHandle);
                Resource &Entry = Found->second;
                Entry.Opens -= 1;
                if (Entry.Opens > 0)
                    return S_OK;
                if (Entry.View)
                    UnmapViewOfFile(Entry.View);
                if (Entry.Section)
                    CloseHandle(Entry.Section);
                Resources->erase(Found);
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            DisconnectClient(
                _In_ UINT32 ProcessId,
                _In_ UINT32 ThreadId) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->DisconnectClient(ProcessId, ThreadId);
            }

            HRESULT STDMETHODCALLTYPE
            Run() override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->Run(RunUntilExit, ExitHonorExit, nullptr, Gen::V1);
            }

            HRESULT STDMETHODCALLTYPE
            Exit() override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->Exit(Gen::V1);
            }

            HRESULT STDMETHODCALLTYPE
            RegisterDispatchCallbackBoosted(
                _In_ DISPATCH_FN Callback,
                _In_opt_ void *Data,
                _In_ int ThreadPriority) override
            {
                if (!Callback)
                    return E_POINTER;
                if (ThreadPriority == 0x10000 || ThreadPriority == 0x20000 || ThreadPriority == 0x7FFFFFFF)
                    return E_INVALIDARG;
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->RegisterDispatchCallback(Callback, Data, ThreadPriority);
            }

            HRESULT STDMETHODCALLTYPE
            RegisterDispatchCallback(
                _In_ DISPATCH_FN Callback,
                _In_opt_ void *Data) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->RegisterDispatchCallback(Callback, Data, 0x7FFFFFFF);
            }

            HRESULT STDMETHODCALLTYPE
            UnregisterDispatchCallback(
                _In_ DISPATCH_FN Callback,
                _In_opt_ void *Data) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->UnregisterDispatchCallback(Callback, Data);
            }

            HRESULT STDMETHODCALLTYPE
            RegisterWait(
                _In_ HANDLE Handle,
                _In_ WAIT_FN Callback,
                _In_opt_ void *Data) override
            {
                return RegisterWaitOfKind(0, Handle, Callback, Data);
            }

            HRESULT STDMETHODCALLTYPE
            RegisterWaitOfKind(
                _In_ UINT32 Kind,
                _In_ HANDLE Handle,
                _In_ WAIT_FN Callback,
                _In_opt_ void *Data) override
            {
                if (!WaitKindValid(Kind))
                    return E_INVALIDARG;
                if (!Callback)
                    return E_POINTER;
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->RegisterWait(Handle, [Callback, Data](ULONG Status, HANDLE Signaled)
                {
                    return Callback(Data, Status, Signaled);
                }, Kind, Gen::V1);
            }

            HRESULT STDMETHODCALLTYPE
            UnregisterWait(
                _In_ HANDLE Handle) override
            {
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return m_Owner->UnregisterWait(Handle);
            }

            HRESULT STDMETHODCALLTYPE
            UnregisterWaitOfKind(
                _In_ UINT32 Kind,
                _In_ HANDLE Handle) override
            {
                if (!WaitKindValid(Kind))
                    return E_INVALIDARG;
                return UnregisterWait(Handle);
            }

            HRESULT STDMETHODCALLTYPE
            GetPrivateInterfaceForCoreUIComponents(
                _Outptr_ ISessionPrivateV1 **Out) override
            {
                *Out = nullptr;
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return CreatePrivateFace(m_Owner.Get(), Gen::V1, reinterpret_cast<IUnknown **>(Out));
            }

            HRESULT STDMETHODCALLTYPE
            CreateConversation(
                _In_ PCWSTR Name,
                _In_opt_ IPortV1 *Bound,
                _In_ UINT32 Owner,
                _In_ UINT32 Restart,
                _In_ UINT32 Mode,
                _In_ IConversationHostV1 *Host,
                _Outptr_ IConversationV1 **Out) override
            {
                const SCOPE Default = { 0, 0xFFFFFFFF };
                JOIN_REQUEST Request = { JoinCreateV1, Gen::V1, Name, nullptr, PortFromFace(Bound), Default, Owner, Restart, Mode, Host, nullptr, nullptr, nullptr };
                if (Bound && !Request.Bound)
                    FailFast(E_INVALIDARG);
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return JoinConversation(m_Owner.Get(), Request, reinterpret_cast<IUnknown **>(Out));
            }

            HRESULT STDMETHODCALLTYPE
            ConnectToConversation(
                _In_ PCWSTR Name,
                _In_ IConversationHostV1 *Host,
                _Out_opt_ UINT32 *PeerId,
                _Out_opt_ UINT32 *HubItem,
                _Outptr_ IConversationV1 **Out) override
            {
                const SCOPE Default = { 0, 0xFFFFFFFF };
                JOIN_REQUEST Request = { JoinConnectV1, Gen::V1, Name, nullptr, nullptr, Default, 0, 0, 0, Host, PeerId, HubItem, nullptr };
                CM_ENTER(m_Owner.Get(), Gen::V1);
                return JoinConversation(m_Owner.Get(), Request, reinterpret_cast<IUnknown **>(Out));
            }

            HRESULT STDMETHODCALLTYPE
            CreateTimerCoalescer(
                _Outptr_ ICoalescerV1 **Out) override
            {
                *Out = nullptr;
                CM_ENTER(m_Owner.Get(), Gen::V1);
                IUnknown *Existing = m_Owner->Extra(ExtraCoalescer);
                if (!Existing)
                {
                    ICoalescerV1 *Made;
                    HRESULT Status = CreateCoalescerFace(m_Owner.Get(), &Made);
                    if (FAILED(Status))
                        return Status;
                    m_Owner->SetExtra(ExtraCoalescer, Made);
                    *Out = Made;
                    return S_OK;
                }
                Existing->AddRef();
                *Out = static_cast<ICoalescerV1 *>(Existing);
                return S_OK;
            }

        private:
            ~SessionFaceV1() override
            {
                if (m_Owner->CachedFace(Gen::V1) == static_cast<ISessionV1 *>(this))
                    m_Owner->SetCachedFace(Gen::V1, nullptr);
            }

            static HRESULT
            ShareAcrossProcesses(
                _In_ UINT32 ProcessId,
                _In_reads_bytes_(Size) const void *Data,
                _In_ UINT32 Size,
                _Out_ UINT32 *Id)
            {
                HANDLE Section = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, Size + sizeof(UINT32), nullptr);
                if (!Section)
                    return HRESULT_FROM_WIN32(GetLastError());
                void *View = MapViewOfFile(Section, FILE_MAP_WRITE, 0, 0, 0);
                if (!View)
                {
                    CloseHandle(Section);
                    return HRESULT_FROM_WIN32(GetLastError());
                }
                *static_cast<UINT32 *>(View) = Size;
                CopyMemory(static_cast<BYTE *>(View) + sizeof(UINT32), Data, Size);
                UnmapViewOfFile(View);

                HANDLE Process = OpenProcess(PROCESS_DUP_HANDLE, FALSE, ProcessId);
                HANDLE Remote = nullptr;
                BOOL Shared = Process && DuplicateHandle(GetCurrentProcess(), Section, Process, &Remote, FILE_MAP_READ, FALSE, DUPLICATE_CLOSE_SOURCE);
                if (Process)
                    CloseHandle(Process);
                if (!Shared)
                {
                    CloseHandle(Section);
                    return Result(RAccessDenied);
                }
                *Id = HandleToULong(Remote);
                return S_OK;
            }

            Ref<Context> m_Owner;
            SessionImpl m_Impl;
        };
    }

    HRESULT
    CreateSessionFaceV1(
        _In_ Context *Owner,
        _Outptr_ IUnknown **Out)
    {
        SessionFaceV1 *Made = new (std::nothrow) SessionFaceV1(Owner);
        if (!Made)
            return E_OUTOFMEMORY;
        IUnknown *Face = static_cast<ISessionV1 *>(Made);
        Owner->SetCachedFace(Gen::V1, Face);
        *Out = Face;
        return S_OK;
    }

    HRESULT
    CreateLoopFaceV1(
        _In_ Context *Owner,
        _Outptr_ IUnknown **Out)
    {
        LoopFaceV1 *Made = new (std::nothrow) LoopFaceV1(Owner);
        if (!Made)
            return E_OUTOFMEMORY;
        *Out = Made;
        return S_OK;
    }

    HRESULT
    CreatePrivateFaceV1(
        _In_ Context *Owner,
        _Outptr_ IUnknown **Out)
    {
        PrivateFaceV1 *Made = new (std::nothrow) PrivateFaceV1(Owner);
        if (!Made)
            return E_OUTOFMEMORY;
        *Out = Made;
        return S_OK;
    }

    HRESULT
    CreateCoalescerFace(
        _In_ Context *Owner,
        _Outptr_ ICoalescerV1 **Out)
    {
        CoalescerFace *Made = new (std::nothrow) CoalescerFace(Owner);
        if (!Made)
            return E_OUTOFMEMORY;
        *Out = Made;
        return S_OK;
    }

    void
    FacesProcessAttach()
    {
        ResourceGuard = new Lock();
        Resources = new std::map<UINT32, Resource>();
    }
}
