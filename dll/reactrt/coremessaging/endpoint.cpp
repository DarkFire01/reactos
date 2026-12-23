/*
 * PROJECT:     ReactOS Core Messaging
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Endpoint identities, links, receive ports and message delivery
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "cmcore.hpp"

namespace cm
{
    namespace
    {
        Lock *LinkGuard;
        std::vector<Ref<Link>> *Links;

        constexpr USHORT UniqueWrap = 0x1FF;

        void
        ZeroRoute(
            _Out_ ROUTE *Route)
        {
            ZeroMemory(Route, sizeof(*Route));
        }
    }

    /* Handle conversions for the 14393 layout */

    UINT32
    HandleToV1(
        _In_ UINT64 Handle)
    {
        if (!Handle)
            return 0;
        return (HandleIndex(Handle) & 0xFFF) |
               (static_cast<UINT32>(HandleUnique(Handle) & UniqueWrap) << 12) |
               ((Handle & RemoteFlag) ? (1u << 21) : 0) |
               ((HandleLink(Handle) & 0x3FF) << 22);
    }

    UINT64
    HandleFromV1(
        _In_ UINT32 Handle)
    {
        if (!Handle)
            return 0;
        UINT64 Wide = MakeHandle(Handle & 0xFFF, static_cast<USHORT>((Handle >> 12) & UniqueWrap), Handle >> 22);
        if (Handle & (1u << 21))
            Wide |= RemoteFlag;
        return Wide;
    }

    void
    RouteToV1(
        _In_ const ROUTE &Route,
        _Out_ ROUTE_V1 *Out)
    {
        Out->ProcessId = Route.ProcessId;
        Out->ThreadId = Route.ThreadId;
        Out->Identity = HandleToV1(Route.Identity);
        Out->PortId = Route.PortId;
    }

    void
    RouteFromV1(
        _In_ const ROUTE_V1 &Route,
        _Out_ ROUTE *Out)
    {
        Out->ProcessId = Route.ProcessId;
        Out->ThreadId = Route.ThreadId;
        Out->Identity = HandleFromV1(Route.Identity);
        Out->ContextTag = 0;
        Out->PortId = Route.PortId;
    }

    /* Process link table */

    ULONG
    RegisterLink(
        _In_ Link *Item)
    {
        Hold Guard(*LinkGuard);
        for (ULONG Index = 1; Index < Links->size(); Index += 1)
        {
            if (!(*Links)[Index])
            {
                Item->Id = Index;
                (*Links)[Index] = Ref<Link>(Item);
                return Index;
            }
        }
        if (Links->size() >= LinkLimit)
            return 0;
        if (Links->empty())
            Links->emplace_back();
        Item->Id = static_cast<ULONG>(Links->size());
        Links->emplace_back(Item);
        return Item->Id;
    }

    Ref<Link>
    FindLink(
        _In_ ULONG Id)
    {
        Hold Guard(*LinkGuard);
        if (Id == 0 || Id >= Links->size())
            return nullptr;
        return (*Links)[Id];
    }

    Ref<Link>
    FindLinkByTag(
        _In_ UINT32 ProcessId,
        _In_ UINT64 Tag,
        _In_ const GUID &PortId)
    {
        Hold Guard(*LinkGuard);
        for (const auto &Item : *Links)
        {
            if (Item && Item->ProcessId == ProcessId && Item->Tag == Tag && IsEqualGUID(Item->PortId, PortId))
                return Item;
        }
        return nullptr;
    }

    void
    RemoveLink(
        _In_ ULONG Id)
    {
        Ref<Link> Gone;
        Hold Guard(*LinkGuard);
        if (Id && Id < Links->size())
            Gone = std::move((*Links)[Id]);
        Guard.Release();
        if (Gone)
            Gone->Local.Reset();
    }

    /* Identity table */

    HRESULT
    Context::AllocateSlot(
        _Out_ ULONG *Index)
    {
        ULONG Chosen;

        if (!m_FreeSlots.empty())
        {
            Chosen = m_FreeSlots.back();
            m_FreeSlots.pop_back();
        }
        else
        {
            if (m_Slots.empty())
                m_Slots.emplace_back();
            if (m_Slots.size() >= SlotLimit)
                return Result(ROutOfResources);
            Chosen = static_cast<ULONG>(m_Slots.size());
            m_Slots.emplace_back();
        }

        Slot &Entry = m_Slots[Chosen];
        Entry.Unique = static_cast<USHORT>((Entry.Unique % UniqueWrap) + 1);
        Entry.Kind = SlotReserved;
        m_UsedSlots += 1;
        *Index = Chosen;
        return S_OK;
    }

    void
    Context::FreeSlot(
        _In_ ULONG Index)
    {
        Slot &Entry = m_Slots[Index];
        Ref<Endpoint> Target = std::move(Entry.Target);
        Entry.Kind = SlotFree;
        Entry.Thunk = 0;
        m_FreeSlots.push_back(Index);
        m_UsedSlots -= 1;
    }

    Slot *
    Context::FindSlot(
        _In_ UINT64 Handle)
    {
        const ULONG Index = HandleIndex(Handle);
        if (Index == 0 || Index >= m_Slots.size())
            return nullptr;
        Slot &Entry = m_Slots[Index];
        if (Entry.Kind == SlotFree || Entry.Unique != HandleUnique(Handle))
            return nullptr;
        return &Entry;
    }

    Ref<Endpoint>
    Context::LookupEndpoint(
        _In_ UINT64 Handle)
    {
        Slot *Entry = FindSlot(Handle);
        if (!Entry || Entry->Kind != SlotEndpoint)
            return nullptr;
        return Entry->Target;
    }

    UCHAR
    Context::SlotKind(
        _In_ UINT64 Handle)
    {
        Slot *Entry = FindSlot(Handle);
        return Entry ? Entry->Kind : SlotFree;
    }

    HRESULT
    Context::CreateEndpoint(
        _In_ std::function<HRESULT(const void *, int)> Handler,
        _In_opt_ void *Data,
        _In_opt_ Port *Bound,
        _Out_opt_ UINT64 *Out,
        _Out_opt_ Endpoint **Made)
    {
        ULONG Index;
        HRESULT Status;

        if (m_Stopped)
            FailFast(E_CM_GONE_V2);

        Status = AllocateSlot(&Index);
        if (FAILED(Status))
            return Status;

        Endpoint *Item = new (std::nothrow) Endpoint(this, std::move(Handler), Data, Bound);
        if (!Item)
        {
            FreeSlot(Index);
            return E_OUTOFMEMORY;
        }

        Slot &Entry = m_Slots[Index];
        Item->m_Handle = MakeHandle(Index, Entry.Unique, m_SelfLink);
        Entry.Kind = SlotEndpoint;
        Entry.Target = Ref<Endpoint>::Adopt(Item);
        if (Out)
            *Out = Item->m_Handle;
        if (Made)
            *Made = Item;
        return S_OK;
    }

    HRESULT
    Context::ReserveIdentity(
        _Out_ UINT64 *Identity)
    {
        ULONG Index;
        HRESULT Status = AllocateSlot(&Index);
        if (FAILED(Status))
            return Status;
        *Identity = MakeHandle(Index, m_Slots[Index].Unique, m_SelfLink);
        return S_OK;
    }

    void
    Context::ReleaseIdentity(
        _In_ UINT64 Identity)
    {
        Slot *Entry = FindSlot(Identity);
        if (Entry && Entry->Kind == SlotReserved)
            FreeSlot(HandleIndex(Identity));
    }

    HRESULT
    Context::ClaimIdentity(
        _In_ UINT64 Identity,
        _In_ std::function<HRESULT(const void *, int)> Handler,
        _In_opt_ void *Data,
        _Out_ Endpoint **Made)
    {
        Slot *Entry = FindSlot(Identity);
        if (!Entry || Entry->Kind != SlotReserved)
            return E_INVALIDARG;

        Endpoint *Item = new (std::nothrow) Endpoint(this, std::move(Handler), Data, nullptr);
        if (!Item)
            return E_OUTOFMEMORY;
        Item->m_Handle = MakeHandle(HandleIndex(Identity), Entry->Unique, m_SelfLink);
        Entry->Kind = SlotEndpoint;
        Entry->Target = Ref<Endpoint>::Adopt(Item);
        *Made = Item;
        return S_OK;
    }

    HRESULT
    Context::CloseEndpoint(
        _In_ UINT64 Handle,
        _In_ UINT32 Flags)
    {
        if (m_Stopped)
            FailFast(E_CM_GONE_V2);

        /* The handle is read in the caller's own numbering whatever link it names */
        Slot *Entry = FindSlot(Handle);
        if (!Entry || Entry->Kind == SlotReserved)
            return Result(RInvalidHandle);
        if (!OnThread() && !(Flags & 1) && LoopRunning())
            FailFast(Result(RWrongThread));

        if (Entry->Kind == SlotEndpoint)
        {
            if (Entry->Target->m_Closed)
                return Result(RInvalidHandle);
            Entry->Target->m_Closed = true;
        }
        FreeSlot(HandleIndex(Handle));
        return S_OK;
    }

    HRESULT
    Context::CloseEndpointObject(
        _In_ Endpoint *Item)
    {
        if (!Item)
            FailFast(E_POINTER);
        if (Item->Owner() != this || Item->m_Closed)
            return Result(RInvalidHandle);
        Slot *Entry = FindSlot(Item->m_Handle);
        if (!Entry || Entry->Target.Get() != Item)
            return Result(RInvalidHandle);
        Item->m_Closed = true;
        FreeSlot(HandleIndex(Item->m_Handle));
        return S_OK;
    }

    HRESULT
    Context::OpenEndpoint(
        _In_ const ROUTE &Route,
        _In_ bool Raw,
        _Out_ UINT64 *Out)
    {
        const UINT32 Self = GetCurrentProcessId();
        UINT64 Target;

        *Out = 0;
        if (Route.ProcessId != Self && IsEqualGUID(Route.PortId, GUID_NULL))
            return Result(RInvalidDestination);

        if (Route.ProcessId == Self)
        {
            Ref<Link> Peer = FindLink(HandleLink(Route.Identity));
            if (!Peer || !Peer->Local || Peer->Local->ThreadId() != Route.ThreadId)
                return Result(RInvalidDestination);
            Target = Route.Identity & ~RemoteFlag;
        }
        else
        {
            Ref<Link> Peer;
            HRESULT Status;
            {
                Unhold Open(m_Lock);
                Status = TransportConnect(this, Route, &Peer);
            }
            if (FAILED(Status))
                return Status;
            if (FAILED(Peer->Status))
                return Peer->Status;
            Target = (Route.Identity & IdentityMask & ~RemoteFlag) | (static_cast<UINT64>(Peer->Id) << LinkShift);
        }

        if (Raw)
        {
            *Out = Target;
            return S_OK;
        }

        ULONG Index;
        HRESULT Status = AllocateSlot(&Index);
        if (FAILED(Status))
            return Status;
        Slot &Entry = m_Slots[Index];
        Entry.Kind = SlotThunk;
        Entry.Thunk = Target;
        *Out = MakeHandle(Index, Entry.Unique, m_SelfLink);
        return S_OK;
    }

    void
    Context::EndpointRoute(
        _In_ Endpoint *Item,
        _Out_ ROUTE *Route)
    {
        Route->ProcessId = GetCurrentProcessId();
        Route->ThreadId = m_ThreadId;
        Route->Identity = Item->m_Handle;
        Route->ContextTag = m_Tag;
        Route->PortId = Item->m_Port ? Item->m_Port->Id() : GUID_NULL;
    }

    HRESULT
    Context::EndpointInfo(
        _In_ UINT64 Handle,
        _Out_ ROUTE *Route)
    {
        ZeroRoute(Route);
        if (!Handle)
            return Result(RInvalidHandle);

        UINT64 Target = Handle;
        if (HandleLink(Handle) == m_SelfLink)
        {
            Slot *Entry = FindSlot(Handle);
            if (!Entry || Entry->Kind == SlotReserved)
                return Result(RInvalidHandle);
            if (Entry->Kind == SlotEndpoint)
            {
                EndpointRoute(Entry->Target.Get(), Route);
                return S_OK;
            }
            Target = Entry->Thunk;
        }

        Ref<Link> Peer = FindLink(HandleLink(Target));
        if (!Peer)
            return Result(RInvalidHandle);
        Route->ProcessId = Peer->ProcessId;
        Route->ThreadId = Peer->ThreadId;
        Route->ContextTag = Peer->Tag;
        Route->PortId = Peer->PortId;
        if (Peer->Local)
            Route->Identity = Target;
        else
            Route->Identity = (Target & IdentityMask & ~RemoteFlag) | Peer->PeerBase;
        return S_OK;
    }

    HRESULT
    Context::EndpointPort(
        _In_ UINT64 Handle,
        _Out_ Ref<Port> *Out)
    {
        *Out = nullptr;
        UINT64 Target = Handle;
        if (HandleLink(Handle) == m_SelfLink)
        {
            Slot *Entry = FindSlot(Handle);
            if (!Entry || Entry->Kind == SlotReserved)
                return Result(RInvalidHandle);
            if (Entry->Kind == SlotEndpoint)
            {
                *Out = Entry->Target->m_Port;
                return S_OK;
            }
            Target = Entry->Thunk;
        }

        Ref<Link> Peer = FindLink(HandleLink(Target));
        if (!Peer)
            return Result(RInvalidHandle);
        *Out = Peer->Reverse;
        return S_OK;
    }

    HRESULT
    Context::FindTarget(
        _In_ const ROUTE &Route,
        _Out_ UINT64 *Out)
    {
        *Out = 0;
        if (Route.ProcessId == GetCurrentProcessId())
        {
            Ref<Link> Peer = FindLink(HandleLink(Route.Identity));
            if (Peer && Peer->Local && Peer->Local->ThreadId() == Route.ThreadId)
                *Out = Route.Identity & ~RemoteFlag;
            return S_OK;
        }

        Ref<Link> Peer = FindLinkByTag(Route.ProcessId, Route.ContextTag, Route.PortId);
        if (!Peer)
            Peer = FindLinkByTag(Route.ProcessId, Route.ContextTag, GUID_NULL);
        if (Peer)
            *Out = (Route.Identity & IdentityMask & ~RemoteFlag) | (static_cast<UINT64>(Peer->Id) << LinkShift);
        return S_OK;
    }

    void
    Context::CountEndpoints(
        _Out_ int *Used,
        _Out_ int *Free,
        _In_ Gen Layout)
    {
        const ULONG Limit = Layout == Gen::V1 ? SlotLimitV1 : SlotLimit;
        if (Used)
            *Used = static_cast<int>(m_UsedSlots);
        if (Free)
            *Free = static_cast<int>(Limit) - static_cast<int>(m_UsedSlots);
    }

    void *
    Context::EndpointData(
        _In_ UINT64 Identity)
    {
        if (!Identity)
            return nullptr;
        Ref<Endpoint> Item = LookupEndpoint(Identity);
        return Item ? Item->m_Data : nullptr;
    }

    HRESULT
    Context::ConnectionStatus(
        _In_ UINT64 Handle)
    {
        if (!Handle)
            return Result(RInvalidDestination);

        UINT64 Target = Handle;
        if (HandleLink(Handle) == m_SelfLink)
        {
            Slot *Entry = FindSlot(Handle);
            if (!Entry)
                return Result(RInvalidDestination);
            if (Entry->Kind != SlotThunk)
                return S_OK;
            Target = Entry->Thunk;
        }
        Ref<Link> Peer = FindLink(HandleLink(Target));
        if (!Peer)
            return Result(RInvalidDestination);
        return Peer->Status;
    }

    /* Sending */

    HRESULT
    Context::ResolveTarget(
        _In_ UINT64 Handle,
        _In_ bool Trusted,
        _Out_ UINT64 *Target)
    {
        *Target = 0;
        if (HandleLink(Handle) == m_SelfLink)
        {
            Slot *Entry = FindSlot(Handle);
            if (Entry && Entry->Kind == SlotThunk)
            {
                *Target = Entry->Thunk;
                return S_OK;
            }
            if (Entry && Entry->Kind == SlotEndpoint)
            {
                *Target = Handle;
                return S_OK;
            }
        }
        else
        {
            Ref<Link> Peer = FindLink(HandleLink(Handle));
            if (Peer && (Trusted || (Peer->Local && !(Handle & RemoteFlag))))
            {
                *Target = Handle;
                return S_OK;
            }
        }

        if (Trusted)
            FailFast(Result(RInvalidHandle));
        return Result(RInvalidHandle);
    }

    void
    Context::ScheduleSend(
        _In_ UINT32 Priority)
    {
        if (Priority == PriorityHigh)
            Schedule(&m_SendWork[2], LSendHigh);
        else if (Priority <= 1)
            Schedule(&m_SendWork[0], LSendLow);
        else
            Schedule(&m_SendWork[1], LSendNormal);
    }

    HRESULT
    Context::SendNow(
        _In_ UINT64 Target,
        _In_ UINT32 Priority,
        _In_reads_bytes_opt_(Size) const void *Data,
        _In_ UINT32 Size,
        _In_opt_ PingReply *Ping)
    {
        Ref<Link> Peer = FindLink(HandleLink(Target));
        if (!Peer)
            return Result(RInvalidDestination);

        if (Peer->Local)
        {
            Packet Message;
            Message.Target = Target;
            Message.SenderProcess = GetCurrentProcessId();
            Message.SenderThread = m_ThreadId;
            Message.Ping = Ref<PingReply>(Ping);
            if (Size)
            {
                const BYTE *Bytes = static_cast<const BYTE *>(Data);
                Message.Data.assign(Bytes, Bytes + Size);
            }
            Peer->Local->Deliver(std::move(Message), Priority == 0 ? LLow : PriorityToLevel(Priority));
            return S_OK;
        }

        if (FAILED(Peer->Status))
            return Peer->Status;
        return TransportSend(this, Peer.Get(), Target, Data, Size, Ping);
    }

    HRESULT
    Context::Send(
        _In_ UINT64 Handle,
        _In_ UINT32 Priority,
        _In_reads_bytes_opt_(Size) const void *Data,
        _In_ UINT32 Size,
        _In_ bool Trusted)
    {
        UINT64 Target;
        HRESULT Status;

        if (!Handle)
            return Result(RInvalidDestination);
        if (!Data && Size)
            return E_POINTER;
        if (!PriorityValid(Priority))
            FailFast(E_INVALIDARG);

        Status = ResolveTarget(Handle, Trusted, &Target);
        if (FAILED(Status))
            return Status;

        if (Priority == PriorityHigh || !LoopActive())
            return SendNow(Target, Priority, Data, Size, nullptr);

        Outbound Message;
        Message.Target = Target;
        Message.Priority = Priority;
        if (Size)
        {
            const BYTE *Bytes = static_cast<const BYTE *>(Data);
            Message.Data.assign(Bytes, Bytes + Size);
        }
        m_Outbound.push_back(std::move(Message));
        ScheduleSend(Priority);
        return S_OK;
    }

    HRESULT
    Context::SendInPlace(
        _In_ UINT64 Handle,
        _In_ UINT32 Priority,
        _In_ UINT32 Size,
        _Outptr_opt_ void **Data,
        _Out_opt_ bool *NeedsFlush)
    {
        UINT64 Target;
        HRESULT Status;

        if (Data)
            *Data = nullptr;
        if (!Handle)
            return Result(RInvalidDestination);
        if (!OnThread())
            FailFast(Result(RWrongThread));
        if (!PriorityValid(Priority))
            FailFast(E_INVALIDARG);

        Status = ResolveTarget(Handle, NeedsFlush != nullptr, &Target);
        if (FAILED(Status))
            return Status;

        m_Outbound.emplace_back();
        Outbound &Message = m_Outbound.back();
        Message.Target = Target;
        Message.Priority = Priority;
        Message.Data.reserve(Size ? Size : 1);
        Message.Data.resize(Size, 0);
        m_LastInPlace = Message.Data.data();

        if (NeedsFlush)
            *NeedsFlush = !LoopActive();
        if (!NeedsFlush || !*NeedsFlush)
            ScheduleSend(Priority);
        if (Data)
            *Data = Message.Data.data();
        return S_OK;
    }

    HRESULT
    Context::CancelSendInPlace(
        _In_ const void *Data)
    {
        if (!Data)
            return E_POINTER;
        if (!OnThread())
            FailFast(Result(RWrongThread));
        if (Data != m_LastInPlace)
            return E_INVALIDARG;
        if (m_Outbound.empty() || m_Outbound.back().Data.data() != Data)
            FailFast(E_UNEXPECTED);
        m_Outbound.pop_back();
        m_LastInPlace = nullptr;
        return S_OK;
    }

    HRESULT
    Context::FlushMessage(
        _In_ const void *Data)
    {
        if (!Data || Data != m_LastInPlace || m_Outbound.empty() || m_Outbound.back().Data.data() != Data)
            FailFast(E_INVALIDARG);

        Outbound Message = std::move(m_Outbound.back());
        m_Outbound.pop_back();
        m_LastInPlace = nullptr;
        return SendNow(Message.Target, Message.Priority, Message.Data.data(), static_cast<UINT32>(Message.Data.size()), nullptr);
    }

    void
    Context::FlushOutbound()
    {
        if (m_Outbound.empty())
            return;

        std::deque<Outbound> Taken;
        Taken.swap(m_Outbound);
        m_LastInPlace = nullptr;
        for (auto &Message : Taken)
            SendNow(Message.Target, Message.Priority, Message.Data.data(), static_cast<UINT32>(Message.Data.size()), nullptr);
    }

    HRESULT
    Context::SendAndReceive(
        _In_ UINT64 Handle,
        _In_reads_bytes_opt_(Size) const void *Data,
        _In_ UINT32 Size,
        _Out_writes_bytes_opt_(ReplySize) void *Reply,
        _In_ UINT32 ReplySize)
    {
        UINT64 Target;
        HRESULT Status;

        if (!Handle)
            return Result(RInvalidDestination);
        if (!Data && Size)
            return E_POINTER;

        Status = ResolveTarget(Handle, true, &Target);
        if (FAILED(Status))
            return Status;
        Status = ConnectionStatus(Handle);
        if (FAILED(Status))
            return Result(RInvalidDestination);

        Ref<Link> Peer = FindLink(HandleLink(Target));
        if (Peer && Peer->Local.Get() == this)
            FailFast(E_CM_INVALIDOP_V2);

        FlushOutbound();

        Ref<PingReply> Ping = Ref<PingReply>::Adopt(new (std::nothrow) PingReply());
        if (!Ping || !Ping->Done)
            return E_OUTOFMEMORY;
        Ping->SenderThread = m_ThreadId;

        Status = SendNow(Target, PriorityNormal, Data, Size, Ping.Get());
        if (FAILED(Status))
            return Status;

        {
            Unhold Open(m_Lock);
            WaitForSingleObject(Ping->Done, INFINITE);
        }
        if (FAILED(Ping->Status))
            return Ping->Status;

        if (Reply && ReplySize)
        {
            ZeroMemory(Reply, ReplySize);
            CopyMemory(Reply, Ping->Result.data(), std::min<size_t>(ReplySize, Ping->Result.size()));
        }
        return S_OK;
    }

    HRESULT
    Context::PingAndWait(
        _In_ UINT64 Handle,
        _Out_writes_bytes_opt_(ReplySize) void *Reply,
        _In_ UINT32 ReplySize)
    {
        UINT64 Target;
        HRESULT Status;

        if (!Handle)
            return Result(RInvalidDestination);
        Status = ResolveTarget(Handle, true, &Target);
        if (FAILED(Status))
            return Status;

        Ref<Link> Peer = FindLink(HandleLink(Target));
        if (Peer && Peer->Local.Get() == this)
            FailFast(E_CM_CLR_INVALIDOP);

        FlushOutbound();

        Ref<PingReply> Ping = Ref<PingReply>::Adopt(new (std::nothrow) PingReply());
        if (!Ping || !Ping->Done)
            return E_OUTOFMEMORY;
        Ping->SenderThread = m_ThreadId;
        Ping->PingOnly = true;

        Status = SendNow(Target, PriorityNormal, nullptr, 0, Ping.Get());
        if (FAILED(Status))
            return Status;
        {
            Unhold Open(m_Lock);
            WaitForSingleObject(Ping->Done, INFINITE);
        }
        if (FAILED(Ping->Status))
            return Ping->Status;
        if (Reply && ReplySize)
        {
            ZeroMemory(Reply, ReplySize);
            CopyMemory(Reply, Ping->Result.data(), std::min<size_t>(ReplySize, Ping->Result.size()));
        }
        return S_OK;
    }

    HRESULT
    Context::SetPendingPingResult(
        _In_reads_bytes_opt_(Size) const void *Data,
        _In_ UINT32 Size,
        _In_ Gen Layout)
    {
        const bool Remote = m_Sender.Valid && (m_Sender.Info.ProcessId != GetCurrentProcessId() || m_Sender.Info.Indirect);

        if (!m_Sender.Valid || !m_Sender.Ping || m_Sender.Ping->Answered)
        {
            if (Remote)
                return Result(RProtocol);
            FailFast(InvalidOperation(Layout));
        }
        if (!Remote && m_Sender.Info.ThreadId == m_ThreadId)
        {
            if (Layout == Gen::V1)
                return E_CM_CLR_INVALIDOP;
            FailFast(E_CM_INVALIDOP_V2);
        }
        if (Remote && Size + 88 >= 0xFFFF)
            return Result(RProtocol);
        if (!Data && Size)
            return E_POINTER;

        const BYTE *Bytes = static_cast<const BYTE *>(Data);
        m_Sender.Ping->Result.assign(Bytes, Bytes + Size);
        m_Sender.Ping->Answered = true;
        return S_OK;
    }

    /* Receiving */

    void
    Context::Deliver(
        _In_ Packet &&Message,
        _In_ ULONG Level)
    {
        {
            Hold Guard(m_InboxLock);
            if (m_Stopped)
            {
                if (Message.Ping)
                    Message.Ping->Complete(Result(RInvalidDestination));
                return;
            }
            m_Incoming.emplace_back(std::move(Message), Level);
            InterlockedIncrement(&m_IncomingCount);
        }
        Wake(Level);
    }

    bool
    InboxWork::Run(
        _In_ Context *Owner)
    {
        if (Packets.empty())
            return false;
        Packet Message = std::move(Packets.front());
        Packets.pop_front();
        Owner->Dispatch(Message);
        return !Packets.empty();
    }

    void
    Context::Dispatch(
        _In_ Packet &Message)
    {
        if (Message.Ping && Message.Ping->PingOnly)
        {
            Message.Ping->Complete(S_OK);
            return;
        }

        /* A ping queued behind this message is the one SetPendingPingResult answers */
        if (!Message.Ping)
        {
            Absorb();
            for (ULONG Index = 0; Index < LevelCount && !Message.Ping; Index += 1)
            {
                for (const Packet &Later : m_Inbox[Index].Packets)
                {
                    if (Later.Ping && Later.Ping->PingOnly && !Later.Ping->Answered &&
                        Later.SenderProcess == Message.SenderProcess && Later.SenderThread == Message.SenderThread)
                    {
                        Message.Ping = Later.Ping;
                        break;
                    }
                }
            }
        }

        Ref<Endpoint> Target = LookupEndpoint(Message.Target);
        if (!Target || Target->m_Closed)
        {
            /* Messages to closed identities are dropped; a ping still gets its answer */
            if (Message.Ping)
                Message.Ping->Complete(S_OK);
            return;
        }

        /*
         * Another process may only reach endpoints bound to the port its message came in on, or
         * the components endpoint. Anything else is a protocol violation and costs every
         * connection to the sending process.
         */
        const bool Foreign = Message.SenderProcess != GetCurrentProcessId() || Message.Indirect;
        if (Foreign && Target->m_Port.Get() != Message.Arrival.Get() && Target.Get() != m_Components.Get())
        {
            if (Message.Ping)
                Message.Ping->Complete(Result(RProtocol));
            if (Message.SenderProcess != GetCurrentProcessId())
                QueueDisconnect(Message.SenderProcess, 0);
            return;
        }

        CurrentSender Saved = std::move(m_Sender);
        m_Sender = CurrentSender();
        m_Sender.Valid = true;
        m_Sender.Info.Partition = Message.Partition;
        m_Sender.Info.ProcessId = Message.Indirect ? 0 : Message.SenderProcess;
        m_Sender.Info.ThreadId = Message.SenderThread;
        m_Sender.Info.Indirect = Message.Indirect;
        m_Sender.Arrival = Message.Arrival;
        m_Sender.Ping = Message.Ping;

        HRESULT Status;
        {
            Unhold Open(m_Lock);
            Status = Target->m_Handler(Message.Data.empty() ? nullptr : Message.Data.data(), static_cast<int>(Message.Data.size()));
        }

        Ref<PingReply> Ping = std::move(m_Sender.Ping);
        m_Sender = std::move(Saved);
        if (Ping && !Ping->PingOnly)
            Ping->Complete(S_OK);
        CheckCallback(Status);
    }

    /* Listeners and components */

    HRESULT
    Context::AddListener(
        _In_ ISessionListener *Listener,
        _In_ Gen Layout)
    {
        if (!Listener)
            return E_POINTER;
        for (const auto &Entry : m_Listeners)
        {
            if (Entry.first.Get() == Listener)
                return E_INVALIDARG;
        }
        m_Listeners.emplace_back(Ref<ISessionListener>(Listener), Layout);
        return S_OK;
    }

    HRESULT
    Context::RemoveListener(
        _In_ ISessionListener *Listener)
    {
        if (!Listener)
            return E_POINTER;
        for (auto Entry = m_Listeners.begin(); Entry != m_Listeners.end(); ++Entry)
        {
            if (Entry->first.Get() == Listener)
            {
                m_Listeners.erase(Entry);
                return S_OK;
            }
        }
        return E_INVALIDARG;
    }

    void
    Context::NotifyLinkClosed(
        _In_ const ROUTE &Route)
    {
        auto Snapshot = m_Listeners;
        ROUTE_V1 Narrow;
        RouteToV1(Route, &Narrow);

        Unhold Open(m_Lock);
        for (const auto &Entry : Snapshot)
        {
            const void *Shape = Entry.second == Gen::V1 ? static_cast<const void *>(&Narrow) : static_cast<const void *>(&Route);
            CheckCallback(Entry.first->ConnectionClosed(Shape));
        }
    }

    HRESULT
    Context::RegisterComponents(
        _In_opt_ IUnknown *Components,
        _In_ HANDLER_FN Handler,
        _In_opt_ void *Data,
        _Out_ Endpoint **Made)
    {
        *Made = nullptr;
        if (m_Components || m_ComponentObject)
            FailFast(E_CM_INVALIDOP_V2);
        if (!Handler)
            return E_POINTER;

        Endpoint *Item;
        HRESULT Status = CreateEndpoint([Handler, Data](const void *Message, int Length)
        {
            return Handler(Data, Message, Length);
        }, Data, nullptr, nullptr, &Item);
        if (FAILED(Status))
            return Status;

        if (Components)
            Components->AddRef();
        m_ComponentObject = Components;
        m_Components = Ref<Endpoint>(Item);
        *Made = Item;
        return S_OK;
    }

    /* Ports and clients */

    void
    Context::AddPort(
        _In_ Port *Item)
    {
        m_Ports.push_back(Item);
    }

    void
    Context::RemovePort(
        _In_ Port *Item)
    {
        m_Ports.erase(std::remove(m_Ports.begin(), m_Ports.end(), Item), m_Ports.end());
    }

    HRESULT
    Context::DisconnectClient(
        _In_ UINT32 ProcessId,
        _In_ UINT32 ThreadId)
    {
        if (ProcessId == GetCurrentProcessId())
            FailFast(E_INVALIDARG);
        if (m_Stopped)
            FailFast(E_CM_GONE_V2);
        if (ProcessId == 0)
            return S_OK;
        return QueueDisconnect(ProcessId, ThreadId);
    }

    HRESULT
    Context::QueueDisconnect(
        _In_ UINT32 ProcessId,
        _In_ UINT32 ThreadId)
    {
        const bool First = m_Disconnects.empty();
        m_Disconnects.emplace_back(ProcessId, ThreadId);
        if (!First)
            return S_OK;

        Ref<Context> Self(this);
        return Post([Self]()
        {
            std::vector<std::pair<UINT32, UINT32>> Clients;
            std::vector<Ref<Port>> Ports;
            {
                Hold Guard(Self->m_Lock);
                Clients.swap(Self->m_Disconnects);
                for (Port *Item : Self->m_Ports)
                    Ports.emplace_back(Item);
            }
            for (const auto &Client : Clients)
            {
                for (const auto &Item : Ports)
                    TransportDisconnect(Item.Get(), Client.first, Client.second);
            }
            return S_OK;
        }, LHigh);
    }

    HRESULT
    Port::AddListener(
        _In_ IPortListener *Listener)
    {
        if (!Listener)
            return E_POINTER;
        Hold Guard(m_ListenerLock);
        for (const auto &Entry : m_Listeners)
        {
            if (Entry.Get() == Listener)
                return E_INVALIDARG;
        }
        m_Listeners.emplace_back(Listener);
        return S_OK;
    }

    HRESULT
    Port::RemoveListener(
        _In_ IPortListener *Listener)
    {
        if (!Listener)
            return E_POINTER;
        Hold Guard(m_ListenerLock);
        for (auto Entry = m_Listeners.begin(); Entry != m_Listeners.end(); ++Entry)
        {
            if (Entry->Get() == Listener)
            {
                m_Listeners.erase(Entry);
                return S_OK;
            }
        }
        return E_INVALIDARG;
    }

    void
    Port::PeerConnected(
        _In_ UINT32 ProcessId,
        _In_ UINT32 ThreadId)
    {
        {
            Hold Guard(m_ListenerLock);
            if (m_Listeners.empty() || m_Disposed)
                return;
        }

        Ref<Port> Self(this);
        Hold Guard(m_Owner->Guard());
        m_Owner->Post([Self, ProcessId, ThreadId]()
        {
            std::vector<Ref<IPortListener>> Snapshot;
            {
                Hold Guard(Self->m_ListenerLock);
                if (Self->m_Disposed)
                    return S_OK;
                Snapshot = Self->m_Listeners;
            }
            bool Accepted = true;
            for (const auto &Listener : Snapshot)
            {
                bool Accept = false;
                CheckCallback(Listener->PeerConnected(ProcessId, ThreadId, &Accept));
                if (!Accept)
                    Accepted = false;
            }
            if (!Accepted)
                TransportDisconnect(Self.Get(), ProcessId, 0);
            return S_OK;
        }, LNormal);
    }

    void
    Port::PeerDisconnected(
        _In_ UINT32 ProcessId,
        _In_ UINT32 ThreadId)
    {
        {
            Hold Guard(m_ListenerLock);
            if (m_Listeners.empty() || m_Disposed)
                return;
        }

        Ref<Port> Self(this);
        Hold Guard(m_Owner->Guard());
        m_Owner->Post([Self, ProcessId, ThreadId]()
        {
            std::vector<Ref<IPortListener>> Snapshot;
            {
                Hold Guard(Self->m_ListenerLock);
                if (Self->m_Disposed)
                    return S_OK;
                Snapshot = Self->m_Listeners;
            }
            for (const auto &Listener : Snapshot)
                CheckCallback(Listener->PeerDisconnected(ProcessId, ThreadId));
            return S_OK;
        }, LNormal);
    }

    Port::~Port()
    {
        Close();
        {
            Hold Guard(m_Owner->Guard());
            m_Owner->RemovePort(this);
        }
        if (Server)
            Server->Release();
    }

    void
    Port::Close()
    {
        {
            Hold Guard(m_ListenerLock);
            if (m_Disposed)
                return;
            m_Disposed = true;
            m_Listeners.clear();
        }
        if (!Name.empty())
        {
            ROUTE Owner = {};
            Owner.ProcessId = GetCurrentProcessId();
            Owner.ThreadId = m_Owner->ThreadId();
            Owner.ContextTag = m_Owner->Tag();
            Owner.PortId = m_Id;
            RegistrarRevoke(Name.c_str(), NameScope, Owner);
        }
        TransportClose(this);
    }

    /* Module hooks */

    void
    EndpointProcessAttach()
    {
        LinkGuard = new Lock();
        Links = new std::vector<Ref<Link>>();
    }
}
