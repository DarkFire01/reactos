/*
 * PROJECT:     ReactOS Core Messaging
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Cross-process transport between CoreUI threads over ALPC
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "transport.hpp"

#include <sddl.h>
#include <strsafe.h>

/*
 * Each receive port is an ALPC connection port named after its process, thread and port id.
 * One pump thread drains every port of the process through a completion port, which keeps each
 * connection in order; large messages travel as chunks.
 */

namespace cm
{
    namespace
    {
        enum : UINT32
        {
            FrameData = 1,
            FrameAnswer = 2,
            FrameReserve = 3,
            FrameRelease = 4
        };

        enum : UINT32
        {
            FrameMore = 0x1,
            FramePingOnly = 0x2
        };

        /* Header in front of every datagram */
        struct FRAME
        {
            UINT32 Kind;
            UINT32 Flags;
            UINT64 Target;
            UINT32 Thread;
            UINT32 Sequence;
            UINT32 Total;
            HRESULT Status;
        };

        /* Connection request; the server answers in the same buffer */
        struct HELLO
        {
            UINT32 Thread;
            UINT32 TargetThread;
            UINT64 Tag;
            UINT64 Base;
            GUID Reverse;
            GUID TargetPort;
            HRESULT Status;
            UINT32 Reserved;
            UINT64 TargetTag;
            UINT64 TargetBase;
        };

        constexpr ULONG ChunkLimit = AlpcMessageLimit - sizeof(PORT_MESSAGE) - sizeof(FRAME);
        constexpr UINT32 PayloadLimit = 0x4FFFB0;
        constexpr LONGLONG ConnectTimeout = -100000000LL;
        constexpr ULONG DrainLimit = 4096;

        struct WIRE_MESSAGE
        {
            PORT_MESSAGE Header;
            FRAME Frame;
            BYTE Data[ChunkLimit];
        };

        struct HELLO_MESSAGE
        {
            PORT_MESSAGE Header;
            HELLO Hello;
        };

        struct CONTEXT_ATTRIBUTES
        {
            ALPC_MESSAGE_ATTRIBUTES Head;
            ALPC_CONTEXT_ATTR Context;
        };

        /* An ALPC port the pump receives on */
        class Receiver : public Shared
        {
        public:
            virtual void Receive(_In_ PPORT_MESSAGE Message, _In_opt_ PVOID PortContext) = 0;

            HANDLE Handle = nullptr;
            ULONG_PTR Key = 0;
            bool IsListener = false;
        };

        /* One ALPC connection: a client port, or a server communication port */
        class Channel final : public Receiver
        {
        public:
            void Receive(_In_ PPORT_MESSAGE Message, _In_opt_ PVOID PortContext) override;

            /* Disconnects the peer and closes the port handle */
            void
            Close()
            {
                Hold Guard(SendLock);
                if (Handle)
                {
                    NtAlpcDisconnectPort(Handle, 0);
                    NtClose(Handle);
                    Handle = nullptr;
                }
            }

            UINT32 PeerProcess = 0;
            UINT32 PeerThread = 0;
            UINT64 PeerTag = 0;
            UINT64 PeerBase = 0;
            GUID PeerReverse = {};
            bool ServerSide = false;

            /* Context the channel works for: the connecting context, or the listening port's owner */
            Ref<Context> Owner;

            /* Link that sends over this channel, 0 while none */
            volatile LONG LinkId = 0;

            Lock SendLock;
            Lock StateLock;
            bool Dead = false;
            UINT32 NextSequence = 0;
            std::map<UINT32, Ref<PingReply>> Pings;

            /* Chunks of the message being reassembled; pump thread only */
            std::vector<BYTE> Partial;

        private:
            ~Channel() override
            {
                if (Handle)
                    NtClose(Handle);
            }
        };

        /* Listening side of a receive port */
        class Listener final : public Receiver
        {
        public:
            Listener() { IsListener = true; }

            void Receive(_In_ PPORT_MESSAGE Message, _In_opt_ PVOID PortContext) override;

            /* Takes a reference on the port unless it is already being destroyed; Guard held */
            Ref<Port>
            TakePortLocked()
            {
                if (Closed || !Item)
                    return nullptr;
                if (Item->AddRef() == 1)
                {
                    /* The count already hit zero and the destructor waits on Guard; leave it be */
                    return nullptr;
                }
                return Ref<Port>::Adopt(Item);
            }

            Lock Guard;
            Port *Item = nullptr;
            bool Closed = false;
            std::map<ULONG_PTR, Ref<Channel>> Clients;

        private:
            ~Listener() override
            {
                if (Handle)
                    NtClose(Handle);
            }
        };

        struct PUMP
        {
            HANDLE Completion = nullptr;
            std::map<ULONG_PTR, Ref<Receiver>> Receivers;
            std::vector<Ref<Link>> Outbound;
        };

        SRWLOCK PumpLock = SRWLOCK_INIT;
        PUMP *Pump;
        volatile LONG KeyCounter;

        /* Per-thread connection bound set by FindProcessEndpointTimeout */
        INIT_ONCE TimeoutOnce = INIT_ONCE_STATIC_INIT;
        DWORD TimeoutSlot = TLS_OUT_OF_INDEXES;

        BOOL
        CALLBACK
        MakeTimeoutSlot(
            _Inout_ PINIT_ONCE Once,
            _Inout_opt_ PVOID Parameter,
            _Out_opt_ PVOID *Context)
        {
            UNREFERENCED_PARAMETER(Once);
            UNREFERENCED_PARAMETER(Parameter);
            UNREFERENCED_PARAMETER(Context);
            TimeoutSlot = TlsAlloc();
            return TRUE;
        }

        /* Takes the bound the calling thread set for this connection, if any */
        UINT32
        TakeConnectTimeout()
        {
            InitOnceExecuteOnce(&TimeoutOnce, MakeTimeoutSlot, nullptr, nullptr);
            if (TimeoutSlot == TLS_OUT_OF_INDEXES)
                return 0;
            const UINT32 Value = static_cast<UINT32>(reinterpret_cast<ULONG_PTR>(TlsGetValue(TimeoutSlot)));
            TlsSetValue(TimeoutSlot, nullptr);
            return Value;
        }

        ULONG_PTR
        NewKey()
        {
            return static_cast<ULONG_PTR>(static_cast<ULONG>(InterlockedIncrement(&KeyCounter)));
        }

        /* Result a connection that never completed reports */
        constexpr ULONG RConnectTimeout = 16;

        HRESULT
        FromNtStatus(
            _In_ NTSTATUS Status)
        {
            if (Status == STATUS_ACCESS_DENIED)
                return Result(RAccessDenied);
            if (Status == STATUS_TIMEOUT)
                return Result(RConnectTimeout);
            return Result(RInvalidDestination);
        }

        constexpr WCHAR SharedObjectDirectory[] = L"\\BaseNamedObjects";

        /*
         * Directory a token's named objects live in: an AppContainer has its own under the session,
         * named by its SID or, for a child container, by its parent SID and the last four sub-authorities.
         */
        void
        ObjectDirectoryOf(
            _In_opt_ HANDLE Token,
            _Out_writes_(Count) PWSTR Buffer,
            _In_ size_t Count)
        {
            BYTE Container[sizeof(TOKEN_APPCONTAINER_INFORMATION) + SECURITY_MAX_SID_SIZE];
            BYTE ParentBuffer[SECURITY_MAX_SID_SIZE];
            PSID Parent = ParentBuffer;
            DWORD IsContainer = 0;
            DWORD SessionId = 0;
            DWORD Length;
            PWSTR Text = nullptr;

            StringCchCopyW(Buffer, Count, SharedObjectDirectory);
            if (!Token ||
                !GetTokenInformation(Token, TokenIsAppContainer, &IsContainer, sizeof(IsContainer), &Length) ||
                !IsContainer ||
                !GetTokenInformation(Token, TokenSessionId, &SessionId, sizeof(SessionId), &Length) ||
                !GetTokenInformation(Token, TokenAppContainerSid, Container, sizeof(Container), &Length))
            {
                return;
            }

            PSID Sid = reinterpret_cast<TOKEN_APPCONTAINER_INFORMATION *>(Container)->TokenAppContainer;
            if (!Sid)
                return;

            const UCHAR RidCount = *GetSidSubAuthorityCount(Sid);
            if (RidCount == SECURITY_CHILD_PACKAGE_RID_COUNT)
            {
                /* The parent is the child SID cut back to the package RIDs */
                SID_IDENTIFIER_AUTHORITY Authority = SECURITY_APP_PACKAGE_AUTHORITY;
                if (!InitializeSid(Parent, &Authority, SECURITY_PARENT_PACKAGE_RID_COUNT))
                    return;
                for (UCHAR Index = 0; Index < SECURITY_PARENT_PACKAGE_RID_COUNT; Index += 1)
                    *GetSidSubAuthority(Parent, Index) = *GetSidSubAuthority(Sid, Index);
                if (!ConvertSidToStringSidW(Parent, &Text))
                    return;
                StringCchPrintfW(Buffer, Count, L"\\Sessions\\%lu\\AppContainerNamedObjects\\%ls\\%lu-%lu-%lu-%lu",
                                 SessionId, Text, *GetSidSubAuthority(Sid, 8), *GetSidSubAuthority(Sid, 9),
                                 *GetSidSubAuthority(Sid, 10), *GetSidSubAuthority(Sid, 11));
            }
            else
            {
                if (!ConvertSidToStringSidW(Sid, &Text))
                    return;
                StringCchPrintfW(Buffer, Count, L"\\Sessions\\%lu\\AppContainerNamedObjects\\%ls", SessionId, Text);
            }
            LocalFree(Text);
        }

        INIT_ONCE OwnDirectoryOnce = INIT_ONCE_STATIC_INIT;
        WCHAR OwnDirectory[MAX_PATH];

        BOOL
        CALLBACK
        FindOwnDirectory(
            _Inout_ PINIT_ONCE Once,
            _Inout_opt_ PVOID Parameter,
            _Out_opt_ PVOID *Context)
        {
            HANDLE Token = nullptr;

            UNREFERENCED_PARAMETER(Once);
            UNREFERENCED_PARAMETER(Parameter);
            UNREFERENCED_PARAMETER(Context);
            if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
                Token = nullptr;
            ObjectDirectoryOf(Token, OwnDirectory, ARRAYSIZE(OwnDirectory));
            if (Token)
                CloseHandle(Token);
            return TRUE;
        }

        /* Ports are named in their owner's directory; a peer we cannot inspect is taken to share ours */
        void
        PortDirectoryOf(
            _In_ UINT32 ProcessId,
            _Out_writes_(Count) PWSTR Buffer,
            _In_ size_t Count)
        {
            InitOnceExecuteOnce(&OwnDirectoryOnce, FindOwnDirectory, nullptr, nullptr);
            if (ProcessId == GetCurrentProcessId())
            {
                StringCchCopyW(Buffer, Count, OwnDirectory);
                return;
            }

            HANDLE Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, ProcessId);
            HANDLE Token = nullptr;
            if (Process && OpenProcessToken(Process, TOKEN_QUERY, &Token))
            {
                ObjectDirectoryOf(Token, Buffer, Count);
                CloseHandle(Token);
            }
            else
            {
                StringCchCopyW(Buffer, Count, SharedObjectDirectory);
            }
            if (Process)
                CloseHandle(Process);
        }

        void
        FormatPortName(
            _In_ UINT32 ProcessId,
            _In_ UINT32 ThreadId,
            _In_ const GUID &Id,
            _Out_writes_(Count) PWSTR Buffer,
            _In_ size_t Count)
        {
            WCHAR Directory[MAX_PATH];

            PortDirectoryOf(ProcessId, Directory, ARRAYSIZE(Directory));
            StringCchPrintfW(Buffer,
                             Count,
                             L"%ls\\[CoreUI]-PID(%u)-TID(%u) %08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                             Directory,
                             ProcessId,
                             ThreadId,
                             Id.Data1,
                             Id.Data2,
                             Id.Data3,
                             Id.Data4[0],
                             Id.Data4[1],
                             Id.Data4[2],
                             Id.Data4[3],
                             Id.Data4[4],
                             Id.Data4[5],
                             Id.Data4[6],
                             Id.Data4[7]);
        }

        void
        DrainReceiver(
            _In_ Receiver *Item,
            _Inout_updates_bytes_(AlpcMaxMessage) BYTE *Buffer)
        {
            for (ULONG Count = 0; Count < DrainLimit; Count += 1)
            {
                CONTEXT_ATTRIBUTES Attributes;
                SIZE_T Required;
                if (!NT_SUCCESS(AlpcInitializeMessageAttribute(ALPC_MESSAGE_CONTEXT_ATTRIBUTE, &Attributes.Head, sizeof(Attributes), &Required)))
                    return;

                SIZE_T Length = AlpcMaxMessage;
                LARGE_INTEGER Zero;
                Zero.QuadPart = 0;
                NTSTATUS Status = NtAlpcSendWaitReceivePort(Item->Handle,
                                                            0,
                                                            nullptr,
                                                            nullptr,
                                                            reinterpret_cast<PPORT_MESSAGE>(Buffer),
                                                            &Length,
                                                            &Attributes.Head,
                                                            &Zero);
                if (Status != STATUS_SUCCESS)
                    return;

                PVOID PortContext = nullptr;
                if (Attributes.Head.ValidAttributes & ALPC_MESSAGE_CONTEXT_ATTRIBUTE)
                {
                    PALPC_CONTEXT_ATTR Found = static_cast<PALPC_CONTEXT_ATTR>(AlpcGetMessageAttribute(&Attributes.Head, ALPC_MESSAGE_CONTEXT_ATTRIBUTE));
                    if (Found)
                        PortContext = Found->PortContext;
                }
                Item->Receive(reinterpret_cast<PPORT_MESSAGE>(Buffer), PortContext);
            }
        }

        DWORD
        WINAPI
        PumpMain(
            _In_ LPVOID Parameter)
        {
            HANDLE Completion = static_cast<HANDLE>(Parameter);
            BYTE *Buffer = new (std::nothrow) BYTE[AlpcMaxMessage];
            if (!Buffer)
                FailFast(E_OUTOFMEMORY);

            for (;;)
            {
                DWORD Bytes;
                ULONG_PTR Key;
                LPOVERLAPPED Overlapped;
                if (!GetQueuedCompletionStatus(Completion, &Bytes, &Key, &Overlapped, INFINITE) && !Overlapped)
                    continue;

                Ref<Receiver> Item;
                {
                    SlimHold Guard(PumpLock);
                    auto Found = Pump->Receivers.find(Key);
                    if (Found != Pump->Receivers.end())
                        Item = Found->second;
                }
                if (Item)
                    DrainReceiver(Item.Get(), Buffer);
            }
        }

        HRESULT
        StartPump()
        {
            SlimHold Guard(PumpLock);
            if (Pump)
                return S_OK;

            PUMP *Made = new (std::nothrow) PUMP();
            if (!Made)
                return E_OUTOFMEMORY;
            Made->Completion = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1);
            if (!Made->Completion)
            {
                delete Made;
                return HRESULT_FROM_WIN32(GetLastError());
            }

            /* The pump thread runs module code for the rest of the process */
            HMODULE Self;
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                               reinterpret_cast<LPCWSTR>(ModuleInstance),
                               &Self);

            HANDLE Thread = CreateThread(nullptr, 0, PumpMain, Made->Completion, 0, nullptr);
            if (!Thread)
            {
                CloseHandle(Made->Completion);
                delete Made;
                return HRESULT_FROM_WIN32(GetLastError());
            }
            CloseHandle(Thread);
            Pump = Made;
            return S_OK;
        }

        /* Ties a port to the pump; messages queued before this still get a packet each */
        HRESULT
        AttachReceiver(
            _In_ Receiver *Item)
        {
            Item->Key = NewKey();
            {
                SlimHold Guard(PumpLock);
                Pump->Receivers.emplace(Item->Key, Ref<Receiver>(Item));
            }

            ALPC_PORT_ASSOCIATE_COMPLETION_PORT Association;
            Association.CompletionKey = reinterpret_cast<PVOID>(Item->Key);
            Association.CompletionPort = Pump->Completion;
            NTSTATUS Status = NtAlpcSetInformation(Item->Handle, AlpcAssociateCompletionPortInformation, &Association, sizeof(Association));
            if (!NT_SUCCESS(Status))
            {
                Ref<Receiver> Gone;
                SlimHold Guard(PumpLock);
                auto Found = Pump->Receivers.find(Item->Key);
                if (Found != Pump->Receivers.end())
                {
                    Gone = std::move(Found->second);
                    Pump->Receivers.erase(Found);
                }
                return HRESULT_FROM_NT(Status);
            }
            return S_OK;
        }

        Ref<Receiver>
        DetachReceiver(
            _In_ Receiver *Item)
        {
            Ref<Receiver> Gone;
            SlimHold Guard(PumpLock);
            if (!Pump)
                return nullptr;
            auto Found = Pump->Receivers.find(Item->Key);
            if (Found != Pump->Receivers.end() && Found->second.Get() == Item)
            {
                Gone = std::move(Found->second);
                Pump->Receivers.erase(Found);
            }
            return Gone;
        }

        HRESULT
        SendFrame(
            _In_ Channel *Wire,
            _In_ const FRAME &Frame,
            _In_reads_bytes_opt_(Size) const void *Data,
            _In_ UINT32 Size)
        {
            WIRE_MESSAGE *Out = static_cast<WIRE_MESSAGE *>(HeapAlloc(GetProcessHeap(), 0, sizeof(WIRE_MESSAGE)));
            if (!Out)
                return E_OUTOFMEMORY;

            HRESULT Status = S_OK;
            {
                Hold Guard(Wire->SendLock);
                const BYTE *Bytes = static_cast<const BYTE *>(Data);
                UINT32 Offset = 0;
                do
                {
                    if (!Wire->Handle)
                    {
                        Status = Result(RInvalidDestination);
                        break;
                    }

                    const UINT32 Chunk = std::min<UINT32>(Size - Offset, ChunkLimit);
                    ZeroMemory(&Out->Header, sizeof(Out->Header));
                    Out->Frame = Frame;
                    Out->Frame.Total = Size;
                    if (Offset + Chunk < Size)
                        Out->Frame.Flags |= FrameMore;
                    if (Chunk)
                        CopyMemory(Out->Data, Bytes + Offset, Chunk);
                    Out->Header.u1.s1.DataLength = static_cast<CSHORT>(sizeof(FRAME) + Chunk);
                    Out->Header.u1.s1.TotalLength = static_cast<CSHORT>(sizeof(PORT_MESSAGE) + sizeof(FRAME) + Chunk);

                    NTSTATUS Sent = NtAlpcSendWaitReceivePort(Wire->Handle,
                                                              ALPC_MSGFLG_RELEASE_MESSAGE,
                                                              &Out->Header,
                                                              nullptr,
                                                              nullptr,
                                                              nullptr,
                                                              nullptr,
                                                              nullptr);
                    if (!NT_SUCCESS(Sent))
                    {
                        Status = Result(RInvalidDestination);
                        break;
                    }
                    Offset += Chunk;
                } while (Offset < Size);
            }

            HeapFree(GetProcessHeap(), 0, Out);
            return Status;
        }

        /* Queues a reply slot; the answer frame carries the same sequence */
        HRESULT
        AddPending(
            _In_ Channel *Wire,
            _In_ PingReply *Ping,
            _Out_ UINT32 *Sequence)
        {
            Hold Guard(Wire->StateLock);
            if (Wire->Dead)
                return Result(RInvalidDestination);
            Wire->NextSequence += 1;
            if (!Wire->NextSequence)
                Wire->NextSequence = 1;
            *Sequence = Wire->NextSequence;
            Wire->Pings[*Sequence] = Ref<PingReply>(Ping);
            return S_OK;
        }

        Ref<PingReply>
        TakePending(
            _In_ Channel *Wire,
            _In_ UINT32 Sequence)
        {
            Hold Guard(Wire->StateLock);
            auto Found = Wire->Pings.find(Sequence);
            if (Found == Wire->Pings.end())
                return nullptr;
            Ref<PingReply> Taken = std::move(Found->second);
            Wire->Pings.erase(Found);
            return Taken;
        }

        /* Tells the owner a link closed; its reply port is let go on the owner's thread */
        void
        PostLinkClosed(
            _In_ Context *Owner,
            _In_ const ROUTE &Route,
            _In_ Ref<Link> Peer)
        {
            Ref<Context> Self(Owner);
            Hold Guard(Owner->Guard());
            if (Owner->Stopped())
            {
                Peer->Reverse.Reset();
                return;
            }
            Owner->Post([Self, Route, Peer]()
            {
                Hold Inner(Self->Guard());
                Peer->Reverse.Reset();
                if (!Self->Stopped())
                    Self->NotifyLinkClosed(Route);
                return S_OK;
            }, LNormal);
        }

        /* Marks a channel dead, fails what waits on it and retires its link */
        void
        LoseChannel(
            _In_ Channel *Wire)
        {
            std::map<UINT32, Ref<PingReply>> Waiting;
            {
                Hold Guard(Wire->StateLock);
                if (Wire->Dead)
                    return;
                Wire->Dead = true;
                Waiting.swap(Wire->Pings);
            }
            for (auto &Entry : Waiting)
                Entry.second->Complete(Result(RInvalidDestination));

            const ULONG LinkId = static_cast<ULONG>(InterlockedExchange(&Wire->LinkId, 0));
            Ref<Link> Peer = LinkId ? FindLink(LinkId) : nullptr;
            if (Peer && Peer->Remote == Wire)
            {
                Peer->Status = Result(RInvalidDestination);
                ROUTE Route = {};
                Route.ProcessId = Peer->ProcessId;
                Route.ThreadId = Peer->ThreadId;
                Route.ContextTag = Peer->Tag;
                Route.PortId = Peer->PortId;
                RemoveLink(Peer->Id);

                Ref<Link> Dropped;
                {
                    SlimHold Guard(PumpLock);
                    auto &List = Pump->Outbound;
                    for (auto Entry = List.begin(); Entry != List.end(); ++Entry)
                    {
                        if (Entry->Get() == Peer.Get())
                        {
                            Dropped = std::move(*Entry);
                            List.erase(Entry);
                            break;
                        }
                    }
                }

                if (Wire->Owner)
                    PostLinkClosed(Wire->Owner.Get(), Route, Peer);
                else
                    Peer->Reverse.Reset();
            }
        }

        void
        DeliverFrame(
            _In_ Channel *Wire,
            _In_ const FRAME &Frame,
            _In_ UINT32 SenderProcess,
            _In_ Ref<Port> Arrival,
            _Inout_ std::vector<BYTE> &Body)
        {
            Ref<PingReply> Ping;
            if (Frame.Sequence)
            {
                Ping = Ref<PingReply>::Adopt(new (std::nothrow) PingReply());
                if (!Ping || !Ping->Done)
                    return;
                Ping->PingOnly = (Frame.Flags & FramePingOnly) != 0;
                Ping->SenderThread = Frame.Thread;

                Ref<Channel> Back(Wire);
                const UINT32 Sequence = Frame.Sequence;
                bool Sent = false;
                Ping->Finish = [Back, Sequence, Sent](PingReply *Reply) mutable
                {
                    if (Sent)
                        return;
                    Sent = true;
                    FRAME Answer = {};
                    Answer.Kind = FrameAnswer;
                    Answer.Sequence = Sequence;
                    Answer.Status = Reply->Status;
                    SendFrame(Back.Get(),
                              Answer,
                              Reply->Result.empty() ? nullptr : Reply->Result.data(),
                              static_cast<UINT32>(Reply->Result.size()));
                };
            }

            Ref<Link> Target = FindLink(HandleLink(Frame.Target));
            if (!Target || !Target->Local || Target->Local.Get() != Wire->Owner.Get() || !Arrival)
            {
                if (Ping)
                    Ping->Complete(Result(RInvalidDestination));
                return;
            }

            Packet Message;
            Message.Target = Frame.Target;
            Message.SenderProcess = SenderProcess;
            Message.SenderThread = Frame.Thread;
            Message.Ping = std::move(Ping);
            Message.Data = std::move(Body);
            const ULONG Level = Arrival->HighPriority() ? LReceiveHigh : LReceiveNormal;
            Message.Arrival = std::move(Arrival);
            Target->Local->Deliver(std::move(Message), Level);
        }

        void
        ReserveFor(
            _In_ Channel *Wire,
            _In_ const FRAME &Frame)
        {
            HRESULT Status = Result(RInvalidDestination);
            UINT64 Identity = 0;

            Ref<Link> Target = FindLink(HandleLink(Frame.Target));
            if (Target && Target->Local && Target->Local.Get() == Wire->Owner.Get())
            {
                Hold Guard(Target->Local->Guard());
                if (!Target->Local->Stopped())
                    Status = Target->Local->ReserveIdentity(&Identity);
            }

            FRAME Answer = {};
            Answer.Kind = FrameAnswer;
            Answer.Sequence = Frame.Sequence;
            Answer.Status = Status;
            SendFrame(Wire, Answer, &Identity, sizeof(Identity));
        }

        void
        ReleaseFor(
            _In_ Channel *Wire,
            _In_ const FRAME &Frame)
        {
            Ref<Link> Target = FindLink(HandleLink(Frame.Target));
            if (!Target || !Target->Local || Target->Local.Get() != Wire->Owner.Get())
                return;
            Hold Guard(Target->Local->Guard());
            if (!Target->Local->Stopped())
                Target->Local->ReleaseIdentity(Frame.Target);
        }

        /* Handles one datagram; Arrival is the port the message counts as received on */
        void
        Inbound(
            _In_ Channel *Wire,
            _In_ PPORT_MESSAGE Message,
            _In_ Ref<Port> Arrival)
        {
            const USHORT DataLength = static_cast<USHORT>(Message->u1.s1.DataLength);
            if (DataLength < sizeof(FRAME))
                return;

            const FRAME *Frame = reinterpret_cast<const FRAME *>(Message + 1);
            const BYTE *Chunk = reinterpret_cast<const BYTE *>(Frame + 1);
            const UINT32 ChunkSize = DataLength - sizeof(FRAME);
            if (Frame->Total > PayloadLimit)
                return;

            if (Frame->Flags & FrameMore)
            {
                if (Wire->Partial.size() + ChunkSize > Frame->Total)
                {
                    Wire->Partial.clear();
                    return;
                }
                Wire->Partial.insert(Wire->Partial.end(), Chunk, Chunk + ChunkSize);
                return;
            }

            std::vector<BYTE> Body = std::move(Wire->Partial);
            Wire->Partial.clear();
            Body.insert(Body.end(), Chunk, Chunk + ChunkSize);
            if (Body.size() != Frame->Total)
                return;

            const UINT32 SenderProcess = static_cast<UINT32>(reinterpret_cast<ULONG_PTR>(Message->ClientId.UniqueProcess));
            switch (Frame->Kind)
            {
                case FrameData:
                    DeliverFrame(Wire, *Frame, SenderProcess, std::move(Arrival), Body);
                    break;

                case FrameAnswer:
                {
                    Ref<PingReply> Waiting = TakePending(Wire, Frame->Sequence);
                    if (Waiting)
                    {
                        Waiting->Result = std::move(Body);
                        Waiting->Complete(Frame->Status);
                    }
                    break;
                }

                case FrameReserve:
                    ReserveFor(Wire, *Frame);
                    break;

                case FrameRelease:
                    ReleaseFor(Wire, *Frame);
                    break;
            }
        }

        void
        Channel::Receive(
            _In_ PPORT_MESSAGE Message,
            _In_opt_ PVOID PortContext)
        {
            UNREFERENCED_PARAMETER(PortContext);

            switch (Message->u2.s2.Type & 0xFF)
            {
                case LPC_DATAGRAM:
                {
                    Ref<Port> Arrival;
                    Ref<Link> Peer = FindLink(static_cast<ULONG>(LinkId));
                    if (Peer && Peer->Remote == this)
                        Arrival = Peer->Reverse;
                    Inbound(this, Message, std::move(Arrival));
                    break;
                }

                case LPC_PORT_CLOSED:
                case LPC_CLIENT_DIED:
                {
                    Ref<Receiver> Self = DetachReceiver(this);
                    LoseChannel(this);
                    break;
                }
            }
        }

        void
        Accept(
            _In_ Listener *Owner,
            _In_ PPORT_MESSAGE Message)
        {
            HELLO_MESSAGE Reply = {};
            bool Allow = Message->u1.s1.DataLength == sizeof(HELLO);
            if (Allow)
                CopyMemory(&Reply, Message, sizeof(Reply));
            else
                CopyMemory(&Reply.Header, Message, sizeof(Reply.Header));

            Ref<Port> Item;
            {
                Hold Guard(Owner->Guard);
                Item = Owner->TakePortLocked();
            }

            const UINT32 ProcessId = static_cast<UINT32>(reinterpret_cast<ULONG_PTR>(Message->ClientId.UniqueProcess));
            Context *Host = Item ? Item->Owner() : nullptr;
            if (!Host || Host->Stopped() || !ProcessId ||
                Reply.Hello.TargetThread != Host->ThreadId() || !IsEqualGUID(Reply.Hello.TargetPort, Item->Id()))
            {
                Allow = false;
            }

            Ref<Channel> Made;
            if (Allow)
            {
                Made = Ref<Channel>::Adopt(new (std::nothrow) Channel());
                if (!Made)
                    Allow = false;
            }

            ULONG_PTR Key = 0;
            if (Allow)
            {
                Key = NewKey();
                Made->Key = Key;
                Made->ServerSide = true;
                Made->Owner = Ref<Context>(Host);
                Made->PeerProcess = ProcessId;
                Made->PeerThread = Reply.Hello.Thread;
                Made->PeerTag = Reply.Hello.Tag;
                Made->PeerBase = Reply.Hello.Base;
                Made->PeerReverse = Reply.Hello.Reverse;

                Reply.Hello.Status = S_OK;
                Reply.Hello.TargetTag = Host->Tag();
                Reply.Hello.TargetBase = static_cast<UINT64>(Host->SelfLink()) << LinkShift;
            }
            else if (Reply.Header.u1.s1.DataLength != sizeof(HELLO))
            {
                Reply.Header.u1.s1.DataLength = 0;
                Reply.Header.u1.s1.TotalLength = sizeof(PORT_MESSAGE);
            }

            ALPC_PORT_ATTRIBUTES Attributes;
            FillPortAttributes(&Attributes, ALPC_PORFLG_ALLOW_IMPERSONATION);
            HANDLE Comm = nullptr;
            NTSTATUS Status = NtAlpcAcceptConnectPort(&Comm,
                                                      Owner->Handle,
                                                      0,
                                                      nullptr,
                                                      &Attributes,
                                                      reinterpret_cast<PVOID>(Key),
                                                      &Reply.Header,
                                                      nullptr,
                                                      Allow ? TRUE : FALSE);
            if (!Allow)
                return;
            if (!NT_SUCCESS(Status))
                return;

            Made->Handle = Comm;
            {
                Hold Guard(Owner->Guard);
                if (!Owner->Closed)
                {
                    Owner->Clients.emplace(Key, Made);
                    Comm = nullptr;
                }
            }
            if (Comm)
            {
                Made->Close();
                return;
            }

            Item->PeerConnected(Made->PeerProcess, Made->PeerThread);
        }

        void
        Listener::Receive(
            _In_ PPORT_MESSAGE Message,
            _In_opt_ PVOID PortContext)
        {
            const ULONG_PTR From = reinterpret_cast<ULONG_PTR>(PortContext);

            switch (Message->u2.s2.Type & 0xFF)
            {
                case LPC_CONNECTION_REQUEST:
                    Accept(this, Message);
                    break;

                case LPC_DATAGRAM:
                {
                    Ref<Channel> Wire;
                    Ref<Port> Arrival;
                    {
                        Hold Inner(Guard);
                        auto Found = Clients.find(From);
                        if (Found != Clients.end())
                        {
                            Wire = Found->second;
                            Arrival = TakePortLocked();
                        }
                    }
                    if (Wire)
                        Inbound(Wire.Get(), Message, std::move(Arrival));
                    break;
                }

                case LPC_PORT_CLOSED:
                case LPC_CLIENT_DIED:
                {
                    Ref<Channel> Wire;
                    Ref<Port> Item;
                    {
                        Hold Inner(Guard);
                        auto Found = Clients.find(From);
                        if (Found != Clients.end())
                        {
                            Wire = std::move(Found->second);
                            Clients.erase(Found);
                            Item = TakePortLocked();
                        }
                    }
                    if (!Wire)
                        break;
                    LoseChannel(Wire.Get());
                    Wire->Close();
                    if (Item)
                        Item->PeerDisconnected(Wire->PeerProcess, Wire->PeerThread);
                    break;
                }
            }
        }

        Listener *
        ListenerOf(
            _In_opt_ Port *Item)
        {
            return Item ? static_cast<Listener *>(Item->Server) : nullptr;
        }

        Channel *
        ChannelOf(
            _In_opt_ Link *Peer)
        {
            return Peer ? static_cast<Channel *>(Peer->Remote) : nullptr;
        }

        /* A reply route into a client of one of the caller's own ports */
        HRESULT
        ConnectReverse(
            _In_ Context *Caller,
            _In_ const ROUTE &Route,
            _Out_ Ref<Link> *Out,
            _Out_ bool *Found)
        {
            Ref<Channel> Wire;
            Ref<Port> Item;
            *Found = false;

            {
                SlimHold Guard(PumpLock);
                for (const auto &Entry : Pump->Receivers)
                {
                    if (!Entry.second->IsListener)
                        continue;
                    Listener *Owner = static_cast<Listener *>(Entry.second.Get());
                    Hold Inner(Owner->Guard);
                    if (Owner->Closed || !Owner->Item || Owner->Item->Owner() != Caller)
                        continue;
                    for (const auto &Client : Owner->Clients)
                    {
                        Channel *Candidate = Client.second.Get();
                        if (Candidate->PeerProcess == Route.ProcessId &&
                            IsEqualGUID(Candidate->PeerReverse, Route.PortId) &&
                            (!Route.ThreadId || Candidate->PeerThread == Route.ThreadId))
                        {
                            Wire = Client.second;
                            Item = Owner->TakePortLocked();
                            break;
                        }
                    }
                    if (Wire)
                        break;
                }
            }

            if (!Wire)
                return S_OK;
            *Found = true;

            const ULONG Existing = static_cast<ULONG>(Wire->LinkId);
            if (Existing)
            {
                Ref<Link> Peer = FindLink(Existing);
                if (Peer && Peer->Remote == Wire.Get())
                {
                    *Out = std::move(Peer);
                    return S_OK;
                }
            }

            {
                Hold Guard(Wire->StateLock);
                if (Wire->Dead)
                    return Result(RInvalidDestination);
            }

            Ref<Link> Made = Ref<Link>::Adopt(new (std::nothrow) Link());
            if (!Made)
                return E_OUTOFMEMORY;
            Made->ProcessId = Wire->PeerProcess;
            Made->ThreadId = Wire->PeerThread;
            Made->Tag = Wire->PeerTag;
            Made->PortId = Wire->PeerReverse;
            Made->PeerBase = Wire->PeerBase;
            Made->Status = S_OK;
            Made->Reverse = std::move(Item);
            Wire->AddRef();
            Made->Remote = Wire.Get();
            if (!RegisterLink(Made.Get()))
                return Result(ROutOfResources);

            if (InterlockedCompareExchange(&Wire->LinkId, static_cast<LONG>(Made->Id), 0) != 0)
            {
                /* Another thread won; use its link */
                RemoveLink(Made->Id);
                Ref<Link> Peer = FindLink(static_cast<ULONG>(Wire->LinkId));
                if (!Peer)
                    return Result(RInvalidDestination);
                *Out = std::move(Peer);
                return S_OK;
            }
            *Out = std::move(Made);
            return S_OK;
        }

        Ref<Link>
        FindOutbound(
            _In_ Context *Caller,
            _In_ const ROUTE &Route)
        {
            SlimHold Guard(PumpLock);
            for (const auto &Peer : Pump->Outbound)
            {
                Channel *Wire = ChannelOf(Peer.Get());
                if (Wire && Wire->Owner.Get() == Caller && !Wire->Dead &&
                    Peer->ProcessId == Route.ProcessId && Peer->ThreadId == Route.ThreadId &&
                    IsEqualGUID(Peer->PortId, Route.PortId) && SUCCEEDED(Peer->Status))
                {
                    return Peer;
                }
            }
            return nullptr;
        }
    }

    HRESULT
    TransportListen(
        _In_ Port *Item,
        _In_opt_ PSECURITY_DESCRIPTOR Sd)
    {
        if (!Item)
            return E_POINTER;
        if (Item->Server)
            return S_OK;

        HRESULT Status = StartPump();
        if (FAILED(Status))
            return Status;

        WCHAR Name[MAX_PATH + 96];
        FormatPortName(GetCurrentProcessId(), Item->Owner()->ThreadId(), Item->Id(), Name, ARRAYSIZE(Name));
        UNICODE_STRING Text;
        RtlInitUnicodeString(&Text, Name);
        OBJECT_ATTRIBUTES Object;
        InitializeObjectAttributes(&Object, &Text, 0, nullptr, Sd);
        ALPC_PORT_ATTRIBUTES Attributes;
        FillPortAttributes(&Attributes, ALPC_PORFLG_ALLOW_IMPERSONATION | ALPC_PORFLG_ALLOW_LPC_REQUESTS);

        HANDLE Handle;
        NTSTATUS Created = NtAlpcCreatePort(&Handle, &Object, &Attributes);
        if (!NT_SUCCESS(Created))
            return Created == STATUS_ACCESS_DENIED ? E_ACCESSDENIED : HRESULT_FROM_NT(Created);

        Listener *Made = new (std::nothrow) Listener();
        if (!Made)
        {
            NtClose(Handle);
            return E_OUTOFMEMORY;
        }
        Made->Handle = Handle;
        Made->Item = Item;

        Status = AttachReceiver(Made);
        if (FAILED(Status))
        {
            Made->Release();
            return Status;
        }
        Item->Server = Made;
        return S_OK;
    }

    void
    TransportClose(
        _In_ Port *Item)
    {
        Listener *Owner = ListenerOf(Item);
        if (!Owner)
            return;

        std::map<ULONG_PTR, Ref<Channel>> Clients;
        {
            Hold Guard(Owner->Guard);
            if (Owner->Closed)
                return;
            Owner->Closed = true;
            Owner->Item = nullptr;
            Clients.swap(Owner->Clients);
        }

        Ref<Receiver> Detached = DetachReceiver(Owner);
        for (auto &Entry : Clients)
        {
            LoseChannel(Entry.second.Get());
            Entry.second->Close();
        }
    }

    HRESULT
    TransportConnect(
        _In_ Context *Caller,
        _In_ const ROUTE &Route,
        _Out_ Ref<Link> *Out)
    {
        *Out = nullptr;
        const UINT32 Bound = TakeConnectTimeout();
        if (!Caller)
            return E_POINTER;
        if (!Route.ProcessId || Route.ProcessId == GetCurrentProcessId() || IsEqualGUID(Route.PortId, GUID_NULL))
            return Result(RInvalidDestination);

        HRESULT Status = StartPump();
        if (FAILED(Status))
            return Status;

        Ref<Link> Existing = FindOutbound(Caller, Route);
        if (Existing)
        {
            *Out = std::move(Existing);
            return S_OK;
        }

        bool Reverse;
        Status = ConnectReverse(Caller, Route, Out, &Reverse);
        if (Reverse || FAILED(Status))
            return Status;

        /* The receive port the peer's replies arrive on */
        Port *Raw = new (std::nothrow) Port(Caller, 0);
        if (!Raw)
            return E_OUTOFMEMORY;
        Ref<Port> Answers = Ref<Port>::Adopt(Raw);
        Raw->SetReverse(true);
        {
            Hold Guard(Caller->Guard());
            if (Caller->Stopped())
                return Result(RInvalidDestination);
            Caller->AddPort(Raw);
        }

        HELLO_MESSAGE Request = {};
        Request.Header.u1.s1.DataLength = sizeof(HELLO);
        Request.Header.u1.s1.TotalLength = sizeof(HELLO_MESSAGE);
        Request.Hello.Thread = Caller->ThreadId();
        Request.Hello.TargetThread = Route.ThreadId;
        Request.Hello.Tag = Caller->Tag();
        Request.Hello.Base = static_cast<UINT64>(Caller->SelfLink()) << LinkShift;
        Request.Hello.Reverse = Raw->Id();
        Request.Hello.TargetPort = Route.PortId;
        Request.Hello.Status = Result(RInvalidDestination);

        WCHAR Name[MAX_PATH + 96];
        FormatPortName(Route.ProcessId, Route.ThreadId, Route.PortId, Name, ARRAYSIZE(Name));
        UNICODE_STRING Text;
        RtlInitUnicodeString(&Text, Name);
        OBJECT_ATTRIBUTES Object;
        InitializeObjectAttributes(&Object, nullptr, 0, nullptr, nullptr);
        ALPC_PORT_ATTRIBUTES Attributes;
        FillPortAttributes(&Attributes, ALPC_PORFLG_ALLOW_IMPERSONATION | ALPC_PORFLG_ALLOW_LPC_REQUESTS);
        LARGE_INTEGER Timeout;
        Timeout.QuadPart = Bound ? -static_cast<LONGLONG>(Bound) * 10000 : ConnectTimeout;
        SIZE_T Length = sizeof(Request);

        HANDLE Handle = nullptr;
        NTSTATUS Connected = NtAlpcConnectPort(&Handle,
                                               &Text,
                                               &Object,
                                               &Attributes,
                                               ALPC_SYNC_CONNECTION,
                                               nullptr,
                                               &Request.Header,
                                               &Length,
                                               nullptr,
                                               nullptr,
                                               &Timeout);
        if (Connected != STATUS_SUCCESS || !Handle)
        {
            if (Handle)
                NtClose(Handle);
            return FromNtStatus(Connected);
        }
        if (Length < sizeof(Request) || FAILED(Request.Hello.Status))
        {
            NtClose(Handle);
            return Length < sizeof(Request) ? Result(RInvalidDestination) : Request.Hello.Status;
        }

        Ref<Channel> Wire = Ref<Channel>::Adopt(new (std::nothrow) Channel());
        Ref<Link> Made = Ref<Link>::Adopt(new (std::nothrow) Link());
        if (!Wire || !Made)
        {
            NtClose(Handle);
            return E_OUTOFMEMORY;
        }
        Wire->Handle = Handle;
        Wire->Owner = Ref<Context>(Caller);
        Wire->PeerProcess = Route.ProcessId;
        Wire->PeerThread = Route.ThreadId;
        Wire->PeerTag = Request.Hello.TargetTag;
        Wire->PeerBase = Request.Hello.TargetBase;
        Wire->PeerReverse = Route.PortId;

        Made->ProcessId = Route.ProcessId;
        Made->ThreadId = Route.ThreadId;
        Made->Tag = Request.Hello.TargetTag;
        Made->PortId = Route.PortId;
        Made->PeerBase = Request.Hello.TargetBase;
        Made->Status = S_OK;
        Made->Reverse = Answers;
        Wire->AddRef();
        Made->Remote = Wire.Get();
        if (!RegisterLink(Made.Get()))
            return Result(ROutOfResources);
        Wire->LinkId = static_cast<LONG>(Made->Id);
        Raw->ReverseLink = Made->Id;

        Status = AttachReceiver(Wire.Get());
        if (FAILED(Status))
        {
            RemoveLink(Made->Id);
            return Result(RInvalidDestination);
        }
        {
            SlimHold Guard(PumpLock);
            Pump->Outbound.push_back(Made);
        }
        *Out = std::move(Made);
        return S_OK;
    }

    HRESULT
    TransportSend(
        _In_ Context *Caller,
        _In_ Link *Peer,
        _In_ UINT64 Target,
        _In_reads_bytes_opt_(Size) const void *Data,
        _In_ UINT32 Size,
        _In_opt_ PingReply *Ping)
    {
        Channel *Wire = ChannelOf(Peer);
        if (!Wire)
            return Result(RInvalidDestination);
        if (Size > PayloadLimit)
            return Result(RProtocol);
        if (!Data && Size)
            return E_POINTER;

        FRAME Frame = {};
        Frame.Kind = FrameData;
        Frame.Target = (Target & IdentityMask & ~RemoteFlag) | Peer->PeerBase;
        Frame.Thread = Caller ? Caller->ThreadId() : GetCurrentThreadId();
        if (Ping)
        {
            HRESULT Status = AddPending(Wire, Ping, &Frame.Sequence);
            if (FAILED(Status))
                return Status;
            if (Ping->PingOnly)
                Frame.Flags |= FramePingOnly;
        }

        HRESULT Status = SendFrame(Wire, Frame, Data, Size);
        if (FAILED(Status) && Ping)
            TakePending(Wire, Frame.Sequence);
        return Status;
    }

    void
    TransportDisconnect(
        _In_ Port *Item,
        _In_ UINT32 ProcessId,
        _In_ UINT32 ThreadId)
    {
        if (Item && Item->Reverse())
        {
            /* A reply port: drop the owner's connections to that server */
            std::vector<Ref<Link>> Servers;
            {
                SlimHold Guard(PumpLock);
                if (!Pump)
                    return;
                auto &List = Pump->Outbound;
                for (auto Entry = List.begin(); Entry != List.end();)
                {
                    Channel *Wire = ChannelOf(Entry->Get());
                    if (Wire && Wire->Owner.Get() == Item->Owner() && Wire->PeerProcess == ProcessId &&
                        (!ThreadId || Wire->PeerThread == ThreadId))
                    {
                        Servers.push_back(std::move(*Entry));
                        Entry = List.erase(Entry);
                    }
                    else
                    {
                        ++Entry;
                    }
                }
            }
            for (const auto &Peer : Servers)
            {
                Channel *Wire = ChannelOf(Peer.Get());
                Ref<Receiver> Detached = DetachReceiver(Wire);
                LoseChannel(Wire);
                Wire->Close();
            }
            return;
        }

        Listener *Owner = ListenerOf(Item);
        if (!Owner)
            return;

        std::vector<Ref<Channel>> Gone;
        {
            Hold Guard(Owner->Guard);
            for (auto Entry = Owner->Clients.begin(); Entry != Owner->Clients.end();)
            {
                Channel *Wire = Entry->second.Get();
                if (Wire->PeerProcess == ProcessId && (!ThreadId || Wire->PeerThread == ThreadId))
                {
                    Gone.push_back(std::move(Entry->second));
                    Entry = Owner->Clients.erase(Entry);
                }
                else
                {
                    ++Entry;
                }
            }
        }

        for (const auto &Wire : Gone)
        {
            LoseChannel(Wire.Get());
            Wire->Close();
            Item->PeerDisconnected(Wire->PeerProcess, Wire->PeerThread);
        }
    }

    HRESULT
    TransportImpersonate(
        _In_ const CurrentSender &Sender)
    {
        if (!Sender.Valid || !Sender.Arrival || Sender.Info.Indirect || !Sender.Info.ProcessId)
            return Result(RCannotImpersonate);

        Port *Arrival = Sender.Arrival.Get();
        Ref<Channel> Wire;
        if (Listener *Owner = ListenerOf(Arrival))
        {
            Hold Guard(Owner->Guard);
            for (const auto &Entry : Owner->Clients)
            {
                if (Entry.second->PeerProcess == Sender.Info.ProcessId && Entry.second->PeerThread == Sender.Info.ThreadId)
                {
                    Wire = Entry.second;
                    break;
                }
            }
        }
        else if (Arrival->Reverse())
        {
            Ref<Link> Peer = FindLink(Arrival->ReverseLink);
            if (Peer && ChannelOf(Peer.Get()))
                Wire = Ref<Channel>(ChannelOf(Peer.Get()));
        }
        if (!Wire)
            return Result(RCannotImpersonate);

        Hold Guard(Wire->SendLock);
        if (!Wire->Handle || !NT_SUCCESS(NtAlpcImpersonateClientOfPort(Wire->Handle, nullptr, nullptr)))
            return Result(RCannotImpersonate);
        return S_OK;
    }

    HRESULT
    TransportWaitOutbound(
        _In_ UINT32 Timeout,
        _Out_ bool *Done)
    {
        UNREFERENCED_PARAMETER(Timeout);

        /* Datagrams are queued on the peer's port by the time the send returns */
        *Done = true;
        return S_OK;
    }

    HRESULT
    TransportReserveIdentity(
        _In_ Context *Caller,
        _In_ Link *Peer,
        _Out_ UINT64 *Identity)
    {
        *Identity = 0;
        Channel *Wire = ChannelOf(Peer);
        if (!Wire)
            return Result(RInvalidDestination);

        Ref<PingReply> Waiting = Ref<PingReply>::Adopt(new (std::nothrow) PingReply());
        if (!Waiting || !Waiting->Done)
            return E_OUTOFMEMORY;

        FRAME Frame = {};
        Frame.Kind = FrameReserve;
        Frame.Target = Peer->PeerBase;
        Frame.Thread = Caller ? Caller->ThreadId() : GetCurrentThreadId();
        HRESULT Status = AddPending(Wire, Waiting.Get(), &Frame.Sequence);
        if (FAILED(Status))
            return Status;
        Status = SendFrame(Wire, Frame, nullptr, 0);
        if (FAILED(Status))
        {
            TakePending(Wire, Frame.Sequence);
            return Status;
        }

        WaitForSingleObject(Waiting->Done, INFINITE);
        if (FAILED(Waiting->Status))
            return Waiting->Status;
        if (Waiting->Result.size() < sizeof(*Identity))
            return Result(RProtocol);
        CopyMemory(Identity, Waiting->Result.data(), sizeof(*Identity));
        return S_OK;
    }

    void
    TransportReleaseIdentity(
        _In_ Link *Peer,
        _In_ UINT64 Identity)
    {
        Channel *Wire = ChannelOf(Peer);
        if (!Wire)
            return;

        FRAME Frame = {};
        Frame.Kind = FrameRelease;
        Frame.Target = Identity;
        Frame.Thread = GetCurrentThreadId();
        SendFrame(Wire, Frame, nullptr, 0);
    }

    void
    TransportSetConnectTimeout(
        _In_ UINT32 Milliseconds)
    {
        InitOnceExecuteOnce(&TimeoutOnce, MakeTimeoutSlot, nullptr, nullptr);
        if (TimeoutSlot != TLS_OUT_OF_INDEXES)
            TlsSetValue(TimeoutSlot, reinterpret_cast<PVOID>(static_cast<ULONG_PTR>(Milliseconds)));
    }

    void
    TransportContextGone(
        _In_ UINT64 Tag)
    {
        std::vector<Ref<Link>> Outbound;
        std::vector<Ref<Channel>> Accepted;

        {
            SlimHold Guard(PumpLock);
            if (!Pump)
                return;

            auto &List = Pump->Outbound;
            for (auto Entry = List.begin(); Entry != List.end();)
            {
                Channel *Wire = ChannelOf(Entry->Get());
                if (Wire && Wire->Owner && Wire->Owner->Tag() == Tag)
                {
                    Outbound.push_back(std::move(*Entry));
                    Entry = List.erase(Entry);
                }
                else
                {
                    ++Entry;
                }
            }

            for (const auto &Entry : Pump->Receivers)
            {
                if (!Entry.second->IsListener)
                    continue;
                Listener *Owner = static_cast<Listener *>(Entry.second.Get());
                Hold Inner(Owner->Guard);
                for (const auto &Client : Owner->Clients)
                {
                    if (Client.second->Owner && Client.second->Owner->Tag() == Tag && Client.second->LinkId)
                        Accepted.push_back(Client.second);
                }
            }
        }

        for (const auto &Peer : Outbound)
        {
            Channel *Wire = ChannelOf(Peer.Get());
            Ref<Receiver> Detached = DetachReceiver(Wire);
            LoseChannel(Wire);
        }

        /* Replies into clients of the context's ports stop; the clients stay connected */
        for (const auto &Wire : Accepted)
        {
            const ULONG LinkId = static_cast<ULONG>(InterlockedExchange(&Wire->LinkId, 0));
            Ref<Link> Peer = LinkId ? FindLink(LinkId) : nullptr;
            if (Peer && Peer->Remote == Wire.Get())
            {
                Peer->Status = Result(RInvalidDestination);
                RemoveLink(LinkId);
                Peer->Reverse.Reset();
            }
        }
    }
}
