/*
 * PROJECT:     ReactOS Core Messaging
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Binary interface of the CoreUI message session, in its 14393 and 26100 layouts
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <unknwn.h>

/*
 * Both layouts answer the same interface IDs, so a caller gets the layout its own build expects.
 * Every method has its own name: MSVC orders overloaded virtuals in reverse, which would scramble
 * the slots.
 */

namespace cm
{
    /* 26100 routing record of an endpoint */
    struct ROUTE
    {
        UINT32 ProcessId;
        UINT32 ThreadId;
        UINT64 Identity;
        UINT64 ContextTag;
        GUID PortId;
    };
    static_assert(sizeof(ROUTE) == 40);

    /* 14393 routing record */
    struct ROUTE_V1
    {
        UINT32 ProcessId;
        UINT32 ThreadId;
        UINT32 Identity;
        GUID PortId;
    };
    static_assert(sizeof(ROUTE_V1) == 28);

    struct SENDER
    {
        GUID Partition;
        UINT32 ProcessId;
        UINT32 ThreadId;
        BOOLEAN Indirect;
    };
    static_assert(sizeof(SENDER) == 28);

    struct SENDER_V1
    {
        UINT32 ProcessId;
        UINT32 ThreadId;
        BOOLEAN Indirect;
    };
    static_assert(sizeof(SENDER_V1) == 12);

    /* Scope of a published name or conversation */
    struct SCOPE
    {
        UINT64 Value;
        UINT32 Kind;
    };
    static_assert(sizeof(SCOPE) == 16);

    struct ID_RESERVATION
    {
        UINT32 Count;
        UINT32 RequiredBits;
        UINT32 FixedMask;
        UINT32 IndexMask;
    };

    struct WINDOW_PROPERTY
    {
        INT32 Id;
        UINT32 Value;
    };

    struct WINDOW_INFO
    {
        UINT32 Size;
        UINT32 Fields;
        UINT32 ProcessId;
        UINT32 ThreadId;
    };

    using ACTION_FN = HRESULT (STDMETHODCALLTYPE *)(void *Context);
    using BATCH_FN = HRESULT (STDMETHODCALLTYPE *)(void *Context, bool *Reenable);
    using HANDLER_FN = HRESULT (STDMETHODCALLTYPE *)(void *Context, const void *Message, int Length);
    using WAIT_FN = HRESULT (STDMETHODCALLTYPE *)(void *Context, ULONG Status, HANDLE Handle);
    using DISPATCH_FN = HRESULT (STDMETHODCALLTYPE *)(void *Context, bool Dispatching, FILETIME *Time);
    using COMPLETION_FN = HRESULT (STDMETHODCALLTYPE *)(void *Context, void *Key, void *Overlapped);
    using WATCHDOG_FN = HRESULT (STDMETHODCALLTYPE *)(void *Context, UINT32 ThreadId);
    using COALESCED_FN = HRESULT (STDMETHODCALLTYPE *)(void *Context, INT64 Cookie);
    using ITEM_ENUM_FN = HRESULT (STDMETHODCALLTYPE *)(void *Context, UINT32 Peer, UINT32 Item, const void *Data);

    /* Interface IDs, shared by both layouts */
    inline constexpr GUID IID_Session = { 0x4b2edab9, 0x129b, 0x4733, { 0xbe, 0x15, 0x35, 0x68, 0x53, 0xd5, 0x5a, 0xce } };
    inline constexpr GUID IID_SessionPrivate = { 0xbbba0bd0, 0x9e1a, 0x4ce1, { 0x82, 0x3e, 0x18, 0x11, 0x1b, 0x3d, 0x08, 0x37 } };
    inline constexpr GUID IID_SessionPrivate2 = { 0x84b02fd3, 0xb2e6, 0x4824, { 0xba, 0x70, 0x2d, 0xb6, 0x5a, 0x64, 0x22, 0xfe } };
    inline constexpr GUID IID_SessionStable = { 0x710a0204, 0x4683, 0x4f67, { 0x9c, 0x69, 0x43, 0x2a, 0xf5, 0xba, 0x36, 0x83 } };
    inline constexpr GUID IID_SessionFeatures = { 0xda3f325f, 0xb84e, 0x456a, { 0xab, 0x0a, 0x54, 0x8f, 0xf2, 0x73, 0xcb, 0xec } };
    inline constexpr GUID IID_Loop = { 0x50e345cc, 0xb3ef, 0x4d17, { 0x89, 0x2d, 0xd4, 0xcf, 0xbf, 0xcc, 0x69, 0xfe } };
    inline constexpr GUID IID_LoopStable = { 0x85f3ae32, 0x0f08, 0x46a3, { 0xbb, 0x5b, 0x9f, 0x55, 0x56, 0x88, 0x33, 0x1b } };
    inline constexpr GUID IID_Registrar = { 0x37a94c05, 0x1aa6, 0x4cea, { 0x90, 0x49, 0x08, 0x3b, 0xba, 0x05, 0x5c, 0xec } };
    inline constexpr GUID IID_Info = { 0x1bf477b7, 0x489c, 0x4960, { 0xb5, 0x67, 0x25, 0xa6, 0x14, 0xea, 0xa8, 0x1a } };
    inline constexpr GUID IID_Port = { 0xfcd9d50d, 0x0902, 0x4a2d, { 0xac, 0x94, 0xb9, 0x5c, 0x33, 0x16, 0xf6, 0xa0 } };
    inline constexpr GUID IID_Group = { 0x29109d5a, 0x4857, 0x4602, { 0xb3, 0x68, 0x71, 0xc5, 0xdb, 0x02, 0x9b, 0xf3 } };
    inline constexpr GUID IID_GroupStable = { 0x550c78cf, 0xe9cb, 0x4566, { 0xb0, 0xa3, 0xe2, 0x2c, 0x34, 0xa6, 0x5d, 0x41 } };
    inline constexpr GUID IID_Timer = { 0xc1ec8110, 0xb65d, 0x4d06, { 0xaf, 0x1d, 0x29, 0xd7, 0x36, 0x3f, 0x3d, 0x47 } };
    inline constexpr GUID IID_Conversation = { 0xf5da6aa2, 0xbfb5, 0x4292, { 0xb8, 0x2b, 0xc9, 0x65, 0xe1, 0x8e, 0xa8, 0x21 } };
    inline constexpr GUID IID_ConversationServer = { 0x5e648581, 0x8bf0, 0x4f2a, { 0x9f, 0x51, 0x28, 0xd0, 0x9a, 0x22, 0x02, 0xd6 } };
    inline constexpr GUID IID_ConversationHost = { 0x6dfae6da, 0x7941, 0x4c1e, { 0xa5, 0x65, 0xc1, 0x81, 0x61, 0xb3, 0x00, 0x18 } };
    inline constexpr GUID IID_ConversationBouncer = { 0x8a2fc306, 0xf225, 0x47dd, { 0xa4, 0xa4, 0x6c, 0x28, 0x64, 0x6d, 0xe4, 0xa3 } };
    inline constexpr GUID IID_ConversationBouncee = { 0x50dd0f92, 0x4e85, 0x4345, { 0xaa, 0xa4, 0xf2, 0x1c, 0xba, 0xa9, 0x03, 0xc5 } };
    inline constexpr GUID IID_QueueInterop = { 0x8dfddcea, 0x6bfd, 0x4323, { 0x83, 0x2b, 0x17, 0x58, 0x1d, 0x16, 0xac, 0x52 } };
    inline constexpr GUID IID_SessionListener = { 0xf0f77e2a, 0xb6ed, 0x480b, { 0x8c, 0x7f, 0x0d, 0xef, 0x1d, 0x18, 0x89, 0xa3 } };
    inline constexpr GUID IID_Coalescer = { 0x8d1b6757, 0x89a7, 0x4467, { 0x9d, 0x19, 0x62, 0xe8, 0xa5, 0xa1, 0xb8, 0x88 } };
    inline constexpr GUID IID_Stream = { 0xd7479a4e, 0xf21a, 0x46d9, { 0x87, 0xee, 0x22, 0x63, 0x5f, 0x9f, 0x07, 0xac } };
    inline constexpr GUID IID_SystemWindowIds = { 0x6daabb48, 0xddb6, 0x4e48, { 0xbd, 0x58, 0xaa, 0xc9, 0xb8, 0x3c, 0xc5, 0xb0 } };
    inline constexpr GUID IID_ClientWindowIds = { 0xc6da2c02, 0xa1c0, 0x4085, { 0x8f, 0x54, 0x1b, 0x7d, 0x7e, 0x77, 0x58, 0x93 } };
    inline constexpr GUID IID_WindowValidator = { 0x13fa8867, 0xd7e4, 0x4546, { 0x82, 0xdb, 0xc6, 0xf4, 0xdc, 0x88, 0x15, 0x80 } };
    inline constexpr GUID IID_CallSendHost = { 0x205d9071, 0xdb4b, 0x45a5, { 0xae, 0xdd, 0x06, 0x41, 0x48, 0x7b, 0x8e, 0x95 } };
    inline constexpr GUID IID_CallReceiveHost = { 0x07ab7121, 0x8053, 0x46c0, { 0x90, 0x3f, 0x99, 0xf2, 0x87, 0xf9, 0x45, 0x1e } };

    /* Callback interfaces the caller implements */

    struct ISessionListener : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE ConnectionCreated(const void *Route) = 0;
        virtual HRESULT STDMETHODCALLTYPE ConnectionClosed(const void *Route) = 0;
    };

    struct IPortListener : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE PeerConnected(UINT32 ProcessId, UINT32 ThreadId, bool *Accept) = 0;
        virtual HRESULT STDMETHODCALLTYPE PeerDisconnected(UINT32 ProcessId, UINT32 ThreadId) = 0;
    };

    struct IConversationHostV1 : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE ItemMessage(void *ItemData, const void *Payload, UINT32 Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE PeerConnected(UINT32 RemoteInfo, UINT32 PeerId, UINT32 HubItemId, void **HubItemData) = 0;
        virtual HRESULT STDMETHODCALLTYPE PeerDisconnected(UINT32 PeerId, void *HubItemData, BOOL Broken) = 0;
        virtual HRESULT STDMETHODCALLTYPE IdFreed(UINT32 PeerId, UINT32 ItemId, void *ItemData) = 0;
    };

    struct IConversationHost : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE ItemMessage(UINT32 PeerId, UINT32 ItemId, void *ItemData, const void *Payload, UINT32 Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE PeerConnected(UINT32 RemoteInfo, UINT32 PeerId, UINT32 HubItemId, void **HubItemData) = 0;
        virtual HRESULT STDMETHODCALLTYPE PeerDisconnected(UINT32 PeerId, void *HubItemData, BOOL Broken) = 0;
        virtual HRESULT STDMETHODCALLTYPE IdFreed(UINT32 PeerId, UINT32 ItemId, void *ItemData) = 0;
        virtual HRESULT STDMETHODCALLTYPE PortConnectionFailed(HRESULT Status, UINT32 Info1, UINT32 Info2, UINT32 ServerPeerId) = 0;
    };

    struct IConversationBouncer : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE PeerRequestsConnect(UINT32 PeerId, UINT32 *DenyReason, void **Message) = 0;
    };

    struct IConversationBouncee : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE ConnectionDenied(UINT32 PeerId, UINT32 Reason, void *Message) = 0;
    };

    /* 26100 interfaces */

    struct IRegistrar;
    struct IInfo;
    struct ILoop;
    struct IPort;
    struct IGroup;
    struct ITimer;
    struct ISessionPrivate;
    struct IConversation;

    struct ISession : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetMessageRegistrar(IRegistrar **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMessageInfo(IInfo **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMessageLoopExtensions(ILoop **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreatePortOfKind(PSECURITY_DESCRIPTOR Sd, PCWSTR Name, UINT32 Kind, const void *Blob, UINT32 BlobSize, IPort **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreatePortNamed(PSECURITY_DESCRIPTOR Sd, PCWSTR Name, IPort **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreatePort(PSECURITY_DESCRIPTOR Sd, IPort **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE OpenPortInScope(PCWSTR Name, UINT32 Scope, IPort **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE OpenPort(PCWSTR Name, IPort **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateBatchGroup(BATCH_FN Run, void *RunContext, ACTION_FN Cancel, void *CancelContext, IGroup **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateGroup(ACTION_FN Run, void *RunContext, ACTION_FN Cancel, void *CancelContext, IGroup **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateEndpointOnPort(HANDLER_FN Handler, void *Context, IPort *Port, UINT64 *Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateEndpoint(HANDLER_FN Handler, void *Context, UINT64 *Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE OpenEndpoint(const ROUTE *Route, UINT64 *Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMessagePort(UINT64 Endpoint, IPort **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetEndpointInfo(UINT64 Endpoint, ROUTE *Route) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateTimer(ACTION_FN Callback, void *Context, ITimer **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE DeferInvoke(ACTION_FN Callback, void *Context, UINT32 Priority) = 0;
        virtual HRESULT STDMETHODCALLTYPE CloseEndpointWithFlags(UINT64 Endpoint, UINT32 Flags) = 0;
        virtual HRESULT STDMETHODCALLTYPE CloseEndpoint(UINT64 Endpoint) = 0;
        virtual HRESULT STDMETHODCALLTYPE SendWithPriority(UINT64 Endpoint, UINT32 Priority, const void *Data, UINT32 Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE Send(UINT64 Endpoint, const void *Data, UINT32 Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE SendInPlaceWithPriority(UINT64 Endpoint, UINT32 Priority, UINT32 Size, void **Data) = 0;
        virtual HRESULT STDMETHODCALLTYPE SendInPlace(UINT64 Endpoint, UINT32 Size, void **Data) = 0;
        virtual HRESULT STDMETHODCALLTYPE CancelSendInPlace(const void *Data) = 0;
        virtual HRESULT STDMETHODCALLTYPE DisconnectPartitionClient(const GUID *Partition, UINT32 ProcessId, UINT32 ThreadId) = 0;
        virtual HRESULT STDMETHODCALLTYPE DisconnectClient(UINT32 ProcessId, UINT32 ThreadId) = 0;
        virtual HRESULT STDMETHODCALLTYPE Run() = 0;
        virtual HRESULT STDMETHODCALLTYPE Exit() = 0;
        virtual HRESULT STDMETHODCALLTYPE RegisterDispatchCallbackBoosted(DISPATCH_FN Callback, void *Context, int ThreadPriority) = 0;
        virtual HRESULT STDMETHODCALLTYPE RegisterDispatchCallback(DISPATCH_FN Callback, void *Context) = 0;
        virtual HRESULT STDMETHODCALLTYPE UnregisterDispatchCallback(DISPATCH_FN Callback, void *Context) = 0;
        virtual HRESULT STDMETHODCALLTYPE RegisterWait(HANDLE Handle, WAIT_FN Callback, void *Context) = 0;
        virtual HRESULT STDMETHODCALLTYPE UnregisterWait(HANDLE Handle) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetPrivateInterfaceForCoreUIComponents(ISessionPrivate **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE JoinConversationAsNamedServer(PCWSTR Name, PCWSTR ServerName, IPort *Port, SCOPE Scope, UINT32 Owner, UINT32 Style, UINT32 Mode, IConversationHost *Host, UINT32 *PeerId, IConversation **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE JoinConversationAsServer(PCWSTR Name, IPort *Port, SCOPE Scope, UINT32 Owner, UINT32 Style, UINT32 Mode, IConversationHost *Host, UINT32 *PeerId, IConversation **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE JoinConversationAsClient(PCWSTR Name, SCOPE Scope, IConversationHost *Host, UINT32 *PeerId, IConversation **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE JoinConversationAsManualClient(PCWSTR Name, SCOPE Scope, IConversationHost *Host, UINT32 *PeerId, UINT64 *UniqueId, IConversation **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE ImpersonateCaller() = 0;
        virtual HRESULT STDMETHODCALLTYPE JoinConversationAsEagerClient(PCWSTR Name, PCWSTR ServerName, SCOPE Scope, UINT32 Owner, UINT32 Style, UINT32 Mode, IConversationHost *Host, UINT32 *PeerId, UINT64 *UniqueId, IConversation **Out) = 0;
    };

    struct ILoop : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Run(UINT32 Mode) = 0;
        virtual HRESULT STDMETHODCALLTYPE Wait(UINT32 Count, HANDLE *Handles, UINT32 Timeout, UINT32 Flags, ULONG *Status) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetIsRunning(bool *Running) = 0;
        virtual HRESULT STDMETHODCALLTYPE UrgentExit() = 0;
        virtual HRESULT STDMETHODCALLTYPE AssumeLoopActive() = 0;
        virtual HRESULT STDMETHODCALLTYPE RegisterThreadCompletionHandler(HANDLE Port, COMPLETION_FN Callback, void *Context) = 0;
        virtual HRESULT STDMETHODCALLTYPE DeferWindowMessageDispatch(bool Defer) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetThreadID(UINT32 *ThreadId) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetDispatchingThreadID(UINT32 *ThreadId) = 0;
        virtual HRESULT STDMETHODCALLTYPE PauseNewDispatch() = 0;
        virtual HRESULT STDMETHODCALLTYPE ResumeDispatch() = 0;
        virtual HRESULT STDMETHODCALLTYPE WaitOnOutboundMessages(UINT32 Timeout, bool *Done) = 0;
        virtual HRESULT STDMETHODCALLTYPE RunUntilExitFlag(UINT32 Options, const bool *Flag) = 0;
        virtual HRESULT STDMETHODCALLTYPE EnableNestedDispatch() = 0;
    };

    struct ITimer : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetIsActive(bool *Active) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetIsRepeating(bool *Repeating) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetIsRepeating(bool Repeating) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetRepeatingTicks(INT64 *Ticks) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetRepeatingTicks(INT64 Ticks) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetRelativeDelayTicks(INT64 *Ticks) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetRelativeDelayTicks(INT64 Ticks) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetRelative(INT64 Delay, INT64 Period) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetAbsolute(FILETIME *Due, INT64 Period) = 0;
        virtual HRESULT STDMETHODCALLTYPE Cancel() = 0;
    };

    /* Same layout for IMessageGroup and its stable twin */
    struct IGroup : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetPriority(UINT32 *Priority) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetPriority(UINT32 Priority) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetEnabled(bool *Enabled) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetEnabled(bool Enabled) = 0;
    };

    struct IRegistrar : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE FindEndpoint(PCWSTR Name, UINT32 Scope, UINT64 *Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE FindProcessEndpoint(PCWSTR Name, UINT32 ProcessId, UINT64 *Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE PublishEndpoint(PCWSTR Name, UINT64 Endpoint, UINT32 Scope) = 0;
        virtual HRESULT STDMETHODCALLTYPE RevokeEndpoint(PCWSTR Name, UINT32 Scope) = 0;
        virtual HRESULT STDMETHODCALLTYPE FindEndpointInfo(PCWSTR Name, UINT32 Scope, ROUTE *Route) = 0;
        virtual HRESULT STDMETHODCALLTYPE FindProcessEndpointTimeout(PCWSTR Name, UINT32 ProcessId, UINT32 Timeout, UINT64 *Out) = 0;
    };

    struct IInfo : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetCurrentSenderInfo(SENDER *Sender) = 0;
    };

    struct IPort : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetReceivesHighPriorityMessages(bool *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetReceivesHighPriorityMessages(bool Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE AddListener(IPortListener *Listener) = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveListener(IPortListener *Listener) = 0;
    };

    struct ISessionPrivate : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE RegisterCoreUIComponents(void *Components, HANDLER_FN Handler, void *Context, void **Endpoint) = 0;
        virtual HRESULT STDMETHODCALLTYPE AddListener(ISessionListener *Listener) = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveListener(ISessionListener *Listener) = 0;
        virtual HRESULT STDMETHODCALLTYPE SendAndReceive(UINT64 Endpoint, const void *Data, UINT32 Size, void *Reply, UINT32 ReplySize) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetPendingPingResult(const void *Data, UINT32 Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE FlushImmediately(UINT64 Endpoint) = 0;
        virtual HRESULT STDMETHODCALLTYPE Send(UINT64 Endpoint, UINT32 Priority, const void *Data, UINT32 Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE AllocateMessage(UINT64 Endpoint, UINT32 Priority, UINT32 Size, bool *NeedsFlush, void **Data) = 0;
        virtual HRESULT STDMETHODCALLTYPE FlushMessage(const void *Data) = 0;
        virtual HRESULT STDMETHODCALLTYPE AllocateRemoteEndpoint(const ROUTE *Peer, ROUTE *Route, UINT64 *Control, UINT64 *Endpoint) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateEndpoint(HANDLER_FN Handler, void *Context, IPort *Port, void **Endpoint) = 0;
        virtual HRESULT STDMETHODCALLTYPE ClaimRemoteEndpoint(const ROUTE *Route, ROUTE *Peer, HANDLER_FN Handler, void *Context, void **Endpoint) = 0;
        virtual HRESULT STDMETHODCALLTYPE CloseEndpoint(void *Endpoint) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetEndpoint(void *Endpoint, UINT64 *Handle) = 0;
        virtual HRESULT STDMETHODCALLTYPE NotifyRemoteEndpointFreed(UINT64 Endpoint, const ROUTE *Route) = 0;
        virtual HRESULT STDMETHODCALLTYPE EstablishConnection(const ROUTE *Route, UINT64 *Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetConnectionStatus(UINT64 Endpoint, HRESULT *Status) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMessagePort(UINT64 Endpoint, IPort **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetEndpointInfo(UINT64 Endpoint, ROUTE *Route) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetRoutingInfo(void *Endpoint, ROUTE *Route) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetEndpointData(UINT64 Identity, void **Data) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetTargetEndpoint(const ROUTE *Route, UINT64 *Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE QueryEndpointCounts(int *Used, int *Free) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsReversePort(IPort *Port, bool *Reverse) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMessageAvailableEvent(HANDLE *Event) = 0;
    };

    struct IConversation : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE AllocateItemForPeer(UINT32 Peer, const void *Data, UINT32 *Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE AllocateItemForPeerWithCustomID(UINT32 Peer, UINT32 Item, const void *Data) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetItemData(UINT32 Peer, UINT32 Item, const void *Data) = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveItem(UINT32 Peer, UINT32 Item, bool Ack, void **Data) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetItem(UINT32 Peer, UINT32 Item, void **Data) = 0;
        virtual HRESULT STDMETHODCALLTYPE Send(UINT32 Peer, UINT32 Item, const void *Data, UINT32 Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE EnumerateItems(UINT32 Peer, bool Own, bool Hub, ITEM_ENUM_FN Callback, void *Context) = 0;
        virtual HRESULT STDMETHODCALLTYPE FlushItemDeletion(UINT32 Peer, UINT32 Item, bool Ack) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetDeferMessageDelivery(bool *Defer) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetDeferMessageDelivery(bool Defer) = 0;
        virtual HRESULT STDMETHODCALLTYPE ReserveCustomIDSpace(UINT32 Count, ID_RESERVATION *Reservation) = 0;
        virtual HRESULT STDMETHODCALLTYPE SkipBatchingAndFlushNow(UINT32 Peer) = 0;
    };

    struct IConversationServer : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE AttachPartitionClient(UINT64 UniqueId, const GUID *Partition, UINT32 ClientPeer, UINT32 *PeerId) = 0;
        virtual HRESULT STDMETHODCALLTYPE AttachClient(UINT64 UniqueId, UINT32 ClientPeer, UINT32 *PeerId) = 0;
    };

    struct ISessionStable : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetMessageLoopExtensions(IUnknown **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateGroup(ACTION_FN Run, void *RunContext, ACTION_FN Cancel, void *CancelContext, IGroup **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE DeferInvoke(ACTION_FN Callback, void *Context, UINT32 Priority) = 0;
        virtual HRESULT STDMETHODCALLTYPE RegisterWait(HANDLE Handle, WAIT_FN Callback, void *Context) = 0;
        virtual HRESULT STDMETHODCALLTYPE UnregisterWait(HANDLE Handle) = 0;
    };

    struct ILoopStable : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetThreadID(UINT32 *ThreadId) = 0;
        virtual HRESULT STDMETHODCALLTYPE PauseNewDispatch() = 0;
        virtual HRESULT STDMETHODCALLTYPE ResumeDispatch() = 0;
    };

    struct IFeatures : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetSupportedFeatures(UINT32 *Features) = 0;
    };

    struct IQueueInterop : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE SetDispatcherQueue(void *Queue, bool SingleThreaded) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetDispatcherQueue(void **Queue) = 0;
        virtual HRESULT STDMETHODCALLTYPE TryDeferInvoke(ACTION_FN Callback, void *Context, UINT32 Priority, bool OnlyIfRunning, bool *Posted) = 0;
        virtual HRESULT STDMETHODCALLTYPE Exit() = 0;
    };

    /* 14393 interfaces */

    struct IRegistrarV1;
    struct IInfoV1;
    struct ILoopV1;
    struct IPortV1;
    struct ITimerV1;
    struct ISessionPrivateV1;
    struct IConversationV1;
    struct ICoalescerV1;

    struct ISessionV1 : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetMessageRegistrar(IRegistrarV1 **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMessageInfo(IInfoV1 **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMessageLoopExtensions(ILoopV1 **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreatePortNamed(PSECURITY_DESCRIPTOR Sd, PCWSTR Name, IPortV1 **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreatePort(PSECURITY_DESCRIPTOR Sd, IPortV1 **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE OpenPort(PCWSTR Name, IPortV1 **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateGroup(ACTION_FN Run, void *RunContext, ACTION_FN Cancel, void *CancelContext, IGroup **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateEndpointOnPort(HANDLER_FN Handler, void *Context, IPortV1 *Port, UINT32 *Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateEndpoint(HANDLER_FN Handler, void *Context, UINT32 *Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE OpenEndpoint(ROUTE_V1 *Route, UINT32 *Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMessagePort(UINT32 Endpoint, IPortV1 **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetEndpointInfo(UINT32 Endpoint, ROUTE_V1 *Route) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateTimer(ACTION_FN Callback, void *Context, ITimerV1 **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE DeferInvoke(ACTION_FN Callback, void *Context, UINT32 Priority) = 0;
        virtual HRESULT STDMETHODCALLTYPE CloseEndpointWithFlags(UINT32 Endpoint, UINT32 Flags) = 0;
        virtual HRESULT STDMETHODCALLTYPE CloseEndpoint(UINT32 Endpoint) = 0;
        virtual HRESULT STDMETHODCALLTYPE SendWithPriority(UINT32 Endpoint, UINT32 Priority, void *Data, UINT32 Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE Send(UINT32 Endpoint, void *Data, UINT32 Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE SendInPlaceWithPriority(UINT32 Endpoint, UINT32 Priority, UINT32 Size, void **Data) = 0;
        virtual HRESULT STDMETHODCALLTYPE SendInPlace(UINT32 Endpoint, UINT32 Size, void **Data) = 0;
        virtual HRESULT STDMETHODCALLTYPE CancelSendInPlace(void *Data) = 0;
        virtual HRESULT STDMETHODCALLTYPE SendResource(UINT32 Endpoint, void *Data, UINT32 Size, ACTION_FN Release, void *ReleaseContext, UINT32 *Resource) = 0;
        virtual HRESULT STDMETHODCALLTYPE OpenResource(UINT32 Resource, void **Data, UINT32 *Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE CloseResource(UINT32 Resource) = 0;
        virtual HRESULT STDMETHODCALLTYPE DisconnectClient(UINT32 ProcessId, UINT32 ThreadId) = 0;
        virtual HRESULT STDMETHODCALLTYPE Run() = 0;
        virtual HRESULT STDMETHODCALLTYPE Exit() = 0;
        virtual HRESULT STDMETHODCALLTYPE RegisterDispatchCallbackBoosted(DISPATCH_FN Callback, void *Context, int ThreadPriority) = 0;
        virtual HRESULT STDMETHODCALLTYPE RegisterDispatchCallback(DISPATCH_FN Callback, void *Context) = 0;
        virtual HRESULT STDMETHODCALLTYPE UnregisterDispatchCallback(DISPATCH_FN Callback, void *Context) = 0;
        virtual HRESULT STDMETHODCALLTYPE RegisterWait(HANDLE Handle, WAIT_FN Callback, void *Context) = 0;
        virtual HRESULT STDMETHODCALLTYPE RegisterWaitOfKind(UINT32 Kind, HANDLE Handle, WAIT_FN Callback, void *Context) = 0;
        virtual HRESULT STDMETHODCALLTYPE UnregisterWait(HANDLE Handle) = 0;
        virtual HRESULT STDMETHODCALLTYPE UnregisterWaitOfKind(UINT32 Kind, HANDLE Handle) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetPrivateInterfaceForCoreUIComponents(ISessionPrivateV1 **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateConversation(PCWSTR Name, IPortV1 *Port, UINT32 Owner, UINT32 Restart, UINT32 Mode, IConversationHostV1 *Host, IConversationV1 **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE ConnectToConversation(PCWSTR Name, IConversationHostV1 *Host, UINT32 *PeerId, UINT32 *HubItem, IConversationV1 **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateTimerCoalescer(ICoalescerV1 **Out) = 0;
    };

    struct ILoopV1 : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Run(UINT32 Mode) = 0;
        virtual HRESULT STDMETHODCALLTYPE IgnoreWindowMessages() = 0;
        virtual HRESULT STDMETHODCALLTYPE RegisterDispatchWatchdog(WATCHDOG_FN Callback, void *Context, INT64 Timeout) = 0;
        virtual HRESULT STDMETHODCALLTYPE UnregisterDispatchWatchdog(WATCHDOG_FN Callback, void *Context) = 0;
        virtual HRESULT STDMETHODCALLTYPE Wait(UINT32 Count, HANDLE *Handles, UINT32 Timeout, UINT32 Flags, ULONG *Status) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetIsRunning(bool *Running) = 0;
        virtual HRESULT STDMETHODCALLTYPE UrgentExit() = 0;
        virtual HRESULT STDMETHODCALLTYPE CheckForNewWork(bool *Work) = 0;
        virtual HRESULT STDMETHODCALLTYPE AssumeLoopActive() = 0;
    };

    struct ITimerV1 : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetIsActive(bool *Active) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetRelative(INT64 Delay, INT64 Period) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetAbsolute(FILETIME *Due, INT64 Period) = 0;
        virtual HRESULT STDMETHODCALLTYPE Cancel() = 0;
    };

    struct IRegistrarV1 : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE FindEndpoint(PCWSTR Name, UINT32 Scope, UINT32 *Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE FindProcessEndpoint(PCWSTR Name, UINT32 ProcessId, UINT32 *Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE PublishEndpoint(PCWSTR Name, UINT32 Endpoint, UINT32 Scope) = 0;
        virtual HRESULT STDMETHODCALLTYPE RevokeEndpoint(PCWSTR Name, UINT32 Scope) = 0;
        virtual HRESULT STDMETHODCALLTYPE FindEndpointInfo(PCWSTR Name, UINT32 Scope, ROUTE_V1 *Route) = 0;
        virtual HRESULT STDMETHODCALLTYPE FindProcessEndpointTimeout(PCWSTR Name, UINT32 ProcessId, UINT32 Timeout, UINT32 *Out) = 0;
    };

    struct IInfoV1 : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetCurrentSenderInfo(SENDER_V1 *Sender) = 0;
    };

    struct IPortV1 : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetAllowOffThreadWait(bool *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetAllowOffThreadWait(bool Value) = 0;
    };

    struct ISessionPrivateV1 : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE RegisterCoreUIComponents(void *Components, HANDLER_FN Handler, void *Context, void **Endpoint) = 0;
        virtual HRESULT STDMETHODCALLTYPE AddListener(ISessionListener *Listener) = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveListener(ISessionListener *Listener) = 0;
        virtual HRESULT STDMETHODCALLTYPE PingAndWait(UINT32 Endpoint, void *Reply, UINT32 ReplySize) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetPendingPingResult(void *Data, UINT32 Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE FlushImmediately(UINT32 Endpoint) = 0;
        virtual HRESULT STDMETHODCALLTYPE Send(UINT32 Endpoint, UINT32 Priority, void *Data, UINT32 Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE AllocateMessage(UINT32 Endpoint, UINT32 Priority, UINT32 Size, bool *NeedsFlush, void **Data) = 0;
        virtual HRESULT STDMETHODCALLTYPE FlushMessage(void *Data) = 0;
        virtual HRESULT STDMETHODCALLTYPE AllocateRemoteEndpoint(ROUTE_V1 *Peer, ROUTE_V1 *Route, UINT32 *Control, UINT32 *Endpoint) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateEndpoint(HANDLER_FN Handler, void *Context, IPortV1 *Port, void **Endpoint) = 0;
        virtual HRESULT STDMETHODCALLTYPE ClaimRemoteEndpoint(ROUTE_V1 *Route, ROUTE_V1 *Peer, HANDLER_FN Handler, void *Context, void **Endpoint) = 0;
        virtual HRESULT STDMETHODCALLTYPE CloseEndpoint(void *Endpoint) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetEndpoint(void *Endpoint, UINT32 *Handle) = 0;
        virtual HRESULT STDMETHODCALLTYPE NotifyRemoteEndpointFreed(UINT32 Endpoint, ROUTE_V1 *Route) = 0;
        virtual HRESULT STDMETHODCALLTYPE EstablishConnection(ROUTE_V1 *Route, UINT32 *Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetConnectionStatus(UINT32 Endpoint, HRESULT *Status) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMessagePort(UINT32 Endpoint, IPortV1 **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetEndpointInfo(UINT32 Endpoint, ROUTE_V1 *Route) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetRoutingInfo(void *Endpoint, ROUTE_V1 *Route) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetEndpointData(UINT32 Identity, void **Data) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetTargetEndpoint(ROUTE_V1 *Route, UINT32 *Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE QueryEndpointCounts(int *Used, int *Free) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateConversation(PCWSTR Name, SCOPE Scope, IPortV1 *Port, UINT32 Owner, UINT32 Restart, UINT32 Mode, IConversationHostV1 *Host, IConversationV1 **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE ConnectToConversation(PCWSTR Name, SCOPE Scope, IConversationHostV1 *Host, UINT32 *PeerId, UINT32 *HubItem, IConversationV1 **Out) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsReversePort(IPortV1 *Port, bool *Reverse) = 0;
    };

    struct IConversationV1 : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE AllocateItemForPeer(UINT32 Peer, void *Data, UINT32 *Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetItemData(UINT32 Peer, UINT32 Item, void *Data) = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveItem(UINT32 Peer, UINT32 Item, bool Ack, void **Data) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetItem(UINT32 Peer, UINT32 Item, void **Data) = 0;
        virtual HRESULT STDMETHODCALLTYPE Send(UINT32 Peer, UINT32 Item, void *Data, UINT32 Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE EnumerateItems(UINT32 Peer, ITEM_ENUM_FN Callback, void *Context) = 0;
        virtual HRESULT STDMETHODCALLTYPE FlushItemDeletion(UINT32 Peer, UINT32 Item, bool Ack) = 0;
    };

    struct IConversationServerV1 : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE AttachClient(UINT32 First, UINT32 Second) = 0;
    };

    struct ICoalescerV1 : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Register(UINT32 Interval, COALESCED_FN Callback, void *Context, INT64 *Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE Cancel(INT64 Cookie) = 0;
    };

    struct IStream64 : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Send(UINT64 Endpoint, const void *Data, UINT32 Size) = 0;
    };

    struct IStream32 : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Send(UINT32 Endpoint, void *Data, UINT32 Size) = 0;
    };

    struct ISystemWindowIdsV1 : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE AllocateWindowID(UINT32 ProcessId, UINT32 ThreadId, int Count, WINDOW_PROPERTY *Properties, UINT32 *Id) = 0;
        virtual HRESULT STDMETHODCALLTYPE FreeWindowID(UINT32 Id) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetWindowIDInfo(UINT32 Id, WINDOW_INFO *Info) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetWindowIDProperties(UINT32 Id, int Count, WINDOW_PROPERTY *Properties, UINT32 *Found) = 0;
    };

    struct IClientWindowIdsV1 : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetIDLayout(UINT64 *Layout) = 0;
        virtual HRESULT STDMETHODCALLTYPE AllocateWindowID(int Count, WINDOW_PROPERTY *Properties, UINT32 *Id) = 0;
        virtual HRESULT STDMETHODCALLTYPE FreeWindowID(UINT32 Id) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetWindowIDInfo(UINT32 Id, WINDOW_INFO *Info) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetWindowIDProperties(UINT32 Id, int Count, WINDOW_PROPERTY *Properties, UINT32 *Found) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetWindowIDProperties(UINT32 Id, int Count, WINDOW_PROPERTY *Properties) = 0;
        virtual HRESULT STDMETHODCALLTYPE ClearWindowIDProperties(UINT32 Id, int Count, WINDOW_PROPERTY *Properties) = 0;
    };

    struct IWindowValidatorV1 : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE ValidateWindowId(UINT32 Id) = 0;
        virtual HRESULT STDMETHODCALLTYPE ValidateWindowIdAndOwner(UINT32 Id, UINT32 ProcessId) = 0;
    };
}
