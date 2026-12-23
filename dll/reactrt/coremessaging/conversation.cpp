/*
 * PROJECT:     ReactOS Core Messaging
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Conversations between CoreUI peers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "faces.hpp"

#include <set>
#include <unordered_map>

extern "C" HRESULT WINAPI MsgStringCreateStack(_In_opt_ PCWSTR Text, _In_ INT32 Count, _Out_ void *Storage, _Outptr_result_maybenull_ void **Out);
extern "C" VOID WINAPI MsgRelease(_In_opt_ void *Buffer);

namespace cm
{
    namespace
    {
        enum : UINT32
        {
            RoleClient = 1,
            RoleServer = 2
        };

        enum : UINT32
        {
            StyleSingle = 0,
            StylePersistent = 1,
            StyleMultiple = 2
        };

        enum : UINT32
        {
            ModeAutomatic = 0,
            ModeManual = 1
        };

        /* Scope kinds callers pass */
        enum : UINT32
        {
            ScopeNone = 0,
            ScopeSystem = 1,
            ScopeProcess = 2,
            ScopePort = 3,
            ScopeReversePort = 4,
            ScopePartition = 5,
            ScopeSession = 6,
            ScopeDefault = 0xFFFFFFFF
        };

        /* Item id layout */
        constexpr UINT32 HubIndex = 1;
        constexpr UINT32 FirstIndex = 2;  /* 1607 never hands out index 0 */
        constexpr UINT32 IndexSpace = 0x200000;
        constexpr UINT32 IndexSpaceV1 = 0x1000000;
        constexpr UINT32 IndexMask = 0x1FFFFF;
        constexpr UINT32 IndexMaskV1 = 0xFFFFFF;
        constexpr UINT32 GenerationShift = 21;
        constexpr UINT32 GenerationMask = 0x1FF;
        constexpr UINT32 LastGeneration = 510;
        constexpr UINT32 CustomGeneration = 511;
        constexpr UINT32 HubBit = 0x40000000;
        constexpr UINT32 ServerBit = 0x80000000;
        constexpr UINT32 ServerBitV1 = 0x1000000;
        constexpr UINT32 HubItemV2 = 0x200001;
        constexpr UINT32 FixedBits = 0xFFE00000;
        constexpr ULONGLONG Quarantine = 0x4000;

        constexpr UINT32 PeerSpace = 0x10000;
        constexpr UINT32 PeerSpaceV1 = 0x800000;
        constexpr size_t RecentPeerLimit = 128;

        /* Registrar status of a client that is already attached */
        constexpr ULONG RAlreadyAttached = 22;

        constexpr size_t LocatorLimit = 512;
        constexpr UINT32 PayloadLimit = 0x7FFFFF00;

        const WCHAR DefaultDenial[] = L"Your request to connect to this conversation is denied.";

        /* Messages conversation endpoints exchange */
        enum : USHORT
        {
            WireItem = 1,
            WireReserve = 2,
            WireFree = 3,
            WireFreed = 4,
            WirePeerGone = 5,
            WireDenied = 6,
            WireAccepted = 7,
            WireRequest = 8,
            WireServerJoined = 9
        };

        struct WIRE_HEADER
        {
            USHORT Method;
            USHORT Tag;
            UINT32 From;
        };
        static_assert(sizeof(WIRE_HEADER) == 8);

        /* Item message, followed by the payload */
        struct WIRE_ITEM
        {
            WIRE_HEADER Header;
            UINT32 Item;
            UINT32 Size;
        };
        static_assert(sizeof(WIRE_ITEM) == 16);

        /* ReserveItem, FreeItem, ItemFreed and PeerDisconnected */
        struct WIRE_ID
        {
            WIRE_HEADER Header;
            UINT32 Value;
            UINT32 Flag;
        };
        static_assert(sizeof(WIRE_ID) == 16);

        struct WIRE_SETTINGS
        {
            UINT32 Owner;
            UINT32 Style;
            UINT32 Mode;
            UINT32 Restart;
        };

        /* ConnectionAccepted, ClientConnectionRequested and ServerJoined */
        struct WIRE_PEER
        {
            WIRE_HEADER Header;
            UINT32 PeerId;
            UINT32 ProcessId;
            UINT64 UniqueId;
            ROUTE Route;
            WIRE_SETTINGS Settings;
            UINT32 Layout;
            UINT32 Settled;
        };
        static_assert(sizeof(WIRE_PEER) == 88);

        /* ConnectionDenied, followed by the reason text */
        struct WIRE_DENIED
        {
            WIRE_HEADER Header;
            UINT32 PeerId;
            UINT32 Reason;
            UINT32 Chars;
            UINT32 Reserved;
        };
        static_assert(sizeof(WIRE_DENIED) == 24);

        /* Where a conversation lives */
        struct PLACE
        {
            std::wstring Key;
            std::wstring Locator;
            UINT32 RegistrarScope = 0;
            UINT32 ProcessId = 0;
            bool Shared = false;
        };

        HRESULT
        LocateScope(
            _In_ const SCOPE &Scope,
            _In_ Gen Layout,
            _In_ PCWSTR Name,
            _Out_ PLACE *Out)
        {
            std::wstring Qualifier;
            const UINT32 Kind = Scope.Kind == ScopeDefault ? ScopeSystem : Scope.Kind;

            Out->Shared = true;
            Out->RegistrarScope = ScopeSystem;
            Out->ProcessId = 0;
            switch (Kind)
            {
                case ScopeNone:
                    Out->Shared = false;
                    Qualifier = L"N";
                    break;

                case ScopeSystem:
                    Qualifier = L"S";
                    break;

                case ScopeProcess:
                    Out->RegistrarScope = ScopeProcess;
                    Out->ProcessId = static_cast<UINT32>(Scope.Value);
                    Qualifier = L"P" + std::to_wstring(Out->ProcessId);
                    break;

                case ScopePort:
                case ScopeReversePort:
                {
                    Port *Bound = PortFromFace(reinterpret_cast<IUnknown *>(static_cast<ULONG_PTR>(Scope.Value)));
                    WCHAR Text[40];
                    if (!Bound)
                        return E_INVALIDARG;
                    if (!StringFromGUID2(Bound->Id(), Text, ARRAYSIZE(Text)))
                        return E_INVALIDARG;
                    Qualifier = L"G";
                    Qualifier += Text;
                    break;
                }

                case ScopePartition:
                    Out->RegistrarScope = ScopePartition;
                    Qualifier = L"H";
                    break;

                case ScopeSession:
                    Qualifier = L"U" + std::to_wstring(Scope.Value);
                    break;

                default:
                    FailFast(E_INVALIDARG);
            }

            Out->Key = Layout == Gen::V1 ? L"1|" : L"2|";
            Out->Key += Qualifier;
            Out->Key += L'|';
            Out->Key += Name;
            Out->Locator = L"CoreMessaging.Conversation\\";
            Out->Locator += Qualifier;
            Out->Locator += L'\\';
            Out->Locator += Name;
            if (Out->Locator.size() > LocatorLimit)
                Out->Shared = false;
            return S_OK;
        }

        /* Reads the characters of a heap or stack message string */
        std::wstring
        MessageText(
            _In_opt_ const void *Message)
        {
            if (!Message)
                return std::wstring();

            const UINT32 Header = *static_cast<const UINT32 *>(Message);
            const UINT32 Length = Header & 0x1FFFFFFF;
            const BYTE *Body = static_cast<const BYTE *>(Message) + 8;
            switch (Header & 0xE0000000)
            {
                case 0x40000000:
                    return std::wstring(reinterpret_cast<PCWSTR>(Body), Length);

                case 0x80000000:
                {
                    PCWSTR Chars = *reinterpret_cast<PCWSTR const *>(Body);
                    return Chars ? std::wstring(Chars, Length) : std::wstring();
                }
            }
            return std::wstring();
        }

        /* Process-wide book of conversations: members, settings and peer ids */

        struct MEMBER
        {
            UINT32 PeerId = 0;
            UINT32 Role = 0;
            UINT64 UniqueId = 0;
            UINT32 ProcessId = 0;
            ROUTE Route = {};
            std::set<UINT32> AttachedTo;
        };

        struct RECORD
        {
            bool Settled = false;
            std::wstring ServerName;
            WIRE_SETTINGS Settings = {};
            USHORT Tag = 0;
            std::vector<MEMBER> Members;
            std::set<UINT32> UsedPeers;
            std::deque<UINT32> RecentPeers;
        };

        class Conversation;

        /* Leaf lock: nothing else is taken while it is held */
        class Directory
        {
        public:
            Lock Guard;
            std::map<std::wstring, RECORD> Records;
            USHORT NextTag = 1;
            ULONG NextUnique = 1;

            /* Conversations not yet disposed, so a stopping context can end its own */
            std::vector<Conversation *> Live;

            USHORT
            TakeTag()
            {
                const USHORT Made = NextTag;
                NextTag += 1;
                if (NextTag == 0)
                    NextTag = 1;
                return Made;
            }

            UINT64
            TakeUnique()
            {
                const ULONG Made = NextUnique;
                NextUnique += 1;
                return (static_cast<UINT64>(GetCurrentProcessId()) << 32) | Made;
            }
        };

        Directory *volatile DirectoryInstance = nullptr;

        Directory &
        SharedBook()
        {
            Directory *Found = DirectoryInstance;
            if (Found)
                return *Found;

            Directory *Made = new Directory();
            Found = static_cast<Directory *>(InterlockedCompareExchangePointer(reinterpret_cast<PVOID volatile *>(&DirectoryInstance), Made, nullptr));
            if (Found)
            {
                delete Made;
                return *Found;
            }
            return *Made;
        }

        /* Lowest id that is neither used nor recently freed; recent ids come back last */
        UINT32
        TakePeerId(
            _Inout_ RECORD &Entry,
            _In_ UINT32 Limit)
        {
            for (UINT32 Id = 1; Id < Limit; Id += 1)
            {
                if (Entry.UsedPeers.count(Id))
                    continue;
                if (std::find(Entry.RecentPeers.begin(), Entry.RecentPeers.end(), Id) != Entry.RecentPeers.end())
                    continue;
                Entry.UsedPeers.insert(Id);
                return Id;
            }

            if (Entry.RecentPeers.empty())
                return 0;
            const UINT32 Id = Entry.RecentPeers.front();
            Entry.RecentPeers.pop_front();
            Entry.UsedPeers.insert(Id);
            return Id;
        }

        void
        GivePeerId(
            _Inout_ RECORD &Entry,
            _In_ UINT32 Id)
        {
            Entry.UsedPeers.erase(Id);
            Entry.RecentPeers.push_back(Id);
            if (Entry.RecentPeers.size() > RecentPeerLimit)
                Entry.RecentPeers.pop_front();
        }

        bool
        SameSettings(
            _In_ const RECORD &Entry,
            _In_ const WIRE_SETTINGS &Settings,
            _In_ const std::wstring &ServerName)
        {
            return Entry.Settings.Owner == Settings.Owner &&
                   Entry.Settings.Style == Settings.Style &&
                   Entry.Settings.Mode == Settings.Mode &&
                   Entry.Settings.Restart == Settings.Restart &&
                   Entry.ServerName == ServerName;
        }

        bool
        HasServer(
            _In_ const RECORD &Entry)
        {
            for (const MEMBER &Member : Entry.Members)
            {
                if (Member.Role == RoleServer)
                    return true;
            }
            return false;
        }

        /* Item tables */

        enum : UCHAR
        {
            ItemUnused = 0,
            ItemReserved = 1,
            ItemLive = 2,
            ItemDeleting = 3
        };

        struct ITEM_SLOT
        {
            void *Data = nullptr;
            USHORT Generation = 0;
            UCHAR State = ItemUnused;
        };

        struct ITEM_GROUP
        {
            UINT32 Peer = 0;
            UINT32 OwnerRole = 0;
            bool Hub = false;
            bool Local = false;
            bool Storage = false;
            std::unordered_map<UINT32, ITEM_SLOT> Slots;
            std::deque<std::pair<UINT32, ULONGLONG>> Freed;
            UINT32 NextFresh = FirstIndex;
        };

        struct ITEM_REF
        {
            UINT32 Index;
            UINT32 Generation;
            UINT32 OwnerRole;
            bool Hub;
        };

        struct PEER
        {
            UINT32 Id = 0;
            UINT32 ProcessId = 0;
            UINT64 UniqueId = 0;
            UINT64 Target = 0;
            ROUTE Route = {};
            bool Attached = false;
        };

        struct HELD
        {
            UINT32 ProcessId = 0;
            std::vector<BYTE> Data;
        };

        struct FREED
        {
            UINT32 Item;
            void *Data;
        };

        struct SERVER_INFO
        {
            UINT32 PeerId = 0;
            UINT32 ProcessId = 0;
            UINT64 UniqueId = 0;
            ROUTE Route = {};
        };

        UINT32
        GroupKey(
            _In_ UINT32 Peer,
            _In_ UINT32 OwnerRole,
            _In_ bool Hub)
        {
            return (Peer << 2) | (OwnerRole == RoleServer ? 2u : 0u) | (Hub ? 1u : 0u);
        }

        class LinkWatch;

        /* One side of a conversation; members are called with the context lock held */
        class Conversation final : public Shared
        {
        public:
            Conversation(
                _In_ Context *Owner,
                _In_ Gen Layout,
                _In_ UINT32 Role,
                _In_ IUnknown *Host) : m_Owner(Owner), m_Layout(Layout), m_Role(Role), m_Host(Host)
            {
                m_Host->AddRef();
            }

            Context *Owner() const { return m_Owner.Get(); }
            Gen Layout() const { return m_Layout; }
            bool IsServer() const { return m_Role == RoleServer; }
            UINT32 LocalPeer() const { return m_LocalPeer; }
            UINT32 HubItemOut() const { return m_HubOut; }
            UINT64 Unique() const { return m_UniqueId; }

            HRESULT OpenServer(_In_ const JOIN_REQUEST &Request, _In_ const PLACE &Where);
            HRESULT OpenClient(_In_ const JOIN_REQUEST &Request, _In_ const PLACE &Where);
            void Dispose();
            void ContextGone();
            void Remember();

            HRESULT Allocate(_In_ UINT32 Peer, _In_opt_ const void *Data, _Out_opt_ UINT32 *Item);
            HRESULT AllocateCustom(_In_ UINT32 Peer, _In_ UINT32 Item, _In_opt_ const void *Data);
            HRESULT SetData(_In_ UINT32 Peer, _In_ UINT32 Item, _In_opt_ const void *Data);
            HRESULT Remove(_In_ UINT32 Peer, _In_ UINT32 Item, _In_ bool Ack, _Out_opt_ void **Data);
            HRESULT Get(_In_ UINT32 Peer, _In_ UINT32 Item, _Out_opt_ void **Data);
            HRESULT SendItem(_In_ UINT32 Peer, _In_ UINT32 Item, _In_reads_bytes_opt_(Size) const void *Data, _In_ UINT32 Size);
            HRESULT Enumerate(_In_ UINT32 Peer, _In_ bool Own, _In_ bool Hub, _In_opt_ ITEM_ENUM_FN Callback, _In_opt_ void *Data);
            HRESULT EnumerateV1(_In_ UINT32 Peer, _In_opt_ ITEM_ENUM_FN Callback, _In_opt_ void *Data);
            HRESULT FlushDeletion(_In_ UINT32 Peer, _In_ UINT32 Item, _In_ bool Ack);
            HRESULT GetDefer(_Out_opt_ bool *Defer);
            HRESULT SetDefer(_In_ bool Defer);
            HRESULT ReserveCustom(_In_ UINT32 Count, _Out_opt_ ID_RESERVATION *Reservation);
            HRESULT FlushNow(_In_ UINT32 Peer);
            HRESULT AttachClient(_In_ UINT64 UniqueId, _In_ UINT32 ProcessId, _Out_ UINT32 *PeerId);
            HRESULT AttachClientV1(_In_ UINT32 PeerId, _In_ UINT32 ProcessId);

            HRESULT Receive(_In_reads_bytes_opt_(Size) const void *Data, _In_ int Size);
            void LinkClosed(_In_ const ROUTE &Route);

        private:
            ~Conversation() override = default;

            bool SelfOwns() const { return (m_Role & m_OwnerMask) != 0; }
            bool PeerOwns() const { return ((m_Role ^ 3) & m_OwnerMask) != 0; }
            UINT32 PeerRole() const { return m_Role ^ 3; }
            UINT32 PeerLimit() const { return m_Layout == Gen::V1 ? PeerSpaceV1 : PeerSpace; }
            UINT32 HubItem() const;
            bool IsHubItem(_In_ UINT32 Item) const;
            bool Split(_In_ UINT32 Item, _Out_ ITEM_REF *Out) const;
            UINT32 Compose(_In_ const ITEM_GROUP &Group, _In_ UINT32 Index, _In_ UINT32 Generation) const;

            ITEM_GROUP *FindGroup(_In_ UINT32 Peer, _In_ UINT32 OwnerRole, _In_ bool Hub);
            void EnsureGroup(_In_ UINT32 Peer, _In_ UINT32 OwnerRole, _In_ bool Hub, _In_ bool Storage);
            ITEM_SLOT *FindSlot(_In_ UINT32 Peer, _In_ UINT32 Item, _Out_opt_ ITEM_GROUP **Group);
            HRESULT Place(_Inout_ ITEM_GROUP &Group, _In_ const void *Data, _Out_ UINT32 *Item);
            void FreeIndex(_Inout_ ITEM_GROUP &Group, _In_ UINT32 Index);
            void BuildGroups(_In_ UINT32 Peer);
            void DropGroups(_In_ UINT32 Peer);
            void Propagate(_In_ const ITEM_GROUP &Group, _In_ UINT32 Item);
            void Collect(_In_ UINT32 Peer, _In_ UINT32 OwnerRole, _In_ bool Hub, _Inout_ std::vector<FREED> *Out);

            HRESULT CreateReceiver(_In_opt_ Port *Bound);
            void CloseReceiver();
            void Settle(_In_ const WIRE_SETTINGS &Settings, _In_ USHORT Tag);
            void Publish();
            void Watch();
            void LeaveDirectory();
            void ForgetLive();
            LinkWatch *Withdraw(_In_ bool Broken);
            ULONG ClaimClient(_In_ UINT32 PeerId, _In_ UINT64 UniqueId, _In_ UINT32 ProcessId, _Out_ MEMBER *Found);
            void UnclaimClient(_In_ UINT32 PeerId);

            PEER *FindPeer(_In_ UINT32 Id);
            void Stamp(_Out_ WIRE_HEADER *Out, _In_ USHORT Method);
            void Describe(_Out_ WIRE_PEER *Out, _In_ USHORT Method);
            HRESULT Transmit(_In_ UINT64 Target, _In_reads_bytes_(Size) const void *Data, _In_ UINT32 Size);
            HRESULT TransmitTo(_In_ UINT32 Peer, _In_reads_bytes_(Size) const void *Data, _In_ UINT32 Size);
            HRESULT SendId(_In_ UINT32 Peer, _In_ USHORT Method, _In_ UINT32 Value, _In_ UINT32 Flag);

            void ConnectServer(_In_ const SERVER_INFO &Server);
            void AttachPeer(_In_ UINT32 Peer);
            void Depart(_In_ UINT32 Peer, _In_ bool Notify, _In_ bool Broken);
            void ScheduleDrain();
            HRESULT Drain();
            void Process(_In_ UINT32 ProcessId, _In_reads_bytes_(Size) const BYTE *Data, _In_ UINT32 Size);
            void OnItem(_In_ const WIRE_ITEM &Message, _In_reads_bytes_opt_(Size) const BYTE *Payload, _In_ UINT32 Size);
            void OnReserve(_In_ UINT32 From, _In_ UINT32 Item);
            void OnFreed(_In_ UINT32 From, _In_ UINT32 Item);
            void OnDenied(_In_ UINT32 ProcessId, _In_ const WIRE_DENIED &Message, _In_ const std::wstring &Text);
            void OnAccepted(_In_ UINT32 ProcessId, _In_ const WIRE_PEER &Message);
            void OnRequest(_In_ const WIRE_PEER &Message);
            void OnServerJoined(_In_ const WIRE_PEER &Message);
            HRESULT DeleteMirrored(_In_ UINT32 Peer, _In_ UINT32 Item, _In_ bool Ack);

            void CallItem(_In_ UINT32 Peer, _In_ UINT32 Item, _In_opt_ void *Data, _In_reads_bytes_opt_(Size) const void *Payload, _In_ UINT32 Size);
            void CallConnected(_In_ UINT32 Remote, _In_ UINT32 Peer, _In_ UINT32 Hub, _Inout_opt_ void **HubData);
            void CallDisconnected(_In_ UINT32 Peer, _In_opt_ void *HubData, _In_ BOOL Broken);
            void CallFreed(_In_ UINT32 Peer, _In_ UINT32 Item, _In_opt_ void *Data);

            Ref<Context> m_Owner;
            Gen m_Layout;
            UINT32 m_Role;
            IUnknown *m_Host;
            LinkWatch *m_Watch = nullptr;

            std::wstring m_ServerName;
            PLACE m_Place;
            bool m_Published = false;

            bool m_Settled = false;
            UINT32 m_OwnerMask = 0;
            UINT32 m_Style = 0;
            UINT32 m_Mode = 0;
            UINT32 m_Restart = 0;
            USHORT m_Tag = 0;
            UINT32 m_LocalPeer = 0;
            UINT64 m_UniqueId = 0;
            UINT32 m_HubOut = 0;

            Ref<Endpoint> m_Receiver;
            ROUTE m_Route = {};

            std::map<UINT32, PEER> m_Peers;
            std::map<UINT32, std::shared_ptr<ITEM_GROUP>> m_Groups;
            std::shared_ptr<ITEM_GROUP> m_HubGroup;
            UINT32 m_CustomCount = 0;
            ULONGLONG m_Allocations = 0;

            bool m_Defer = false;
            bool m_Hold = false;
            bool m_DrainPosted = false;
            std::deque<HELD> m_Held;
            bool m_Withdrawn = false;
            bool m_Disposed = false;
        };

        /* Sees links into other processes close, so their peers count as broken */
        class LinkWatch final : public ISessionListener, public FaceRefs
        {
        public:
            explicit LinkWatch(
                _In_ Conversation *Target) : m_Target(Target)
            {
            }

            HRESULT STDMETHODCALLTYPE
            QueryInterface(
                _In_ REFIID Iid,
                _Outptr_ void **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                if (!IsEqualIID(Iid, IID_IUnknown) && !IsEqualIID(Iid, IID_SessionListener))
                    return E_NOINTERFACE;
                *Out = static_cast<ISessionListener *>(this);
                AddRefCore();
                return S_OK;
            }

            CM_REFCOUNT

            HRESULT STDMETHODCALLTYPE
            ConnectionCreated(
                _In_ const void *Route) override
            {
                UNREFERENCED_PARAMETER(Route);
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            ConnectionClosed(
                _In_ const void *Route) override
            {
                if (Route)
                    m_Target->LinkClosed(*static_cast<const ROUTE *>(Route));
                return S_OK;
            }

        private:
            Ref<Conversation> m_Target;
        };

        /* Item ids */

        UINT32
        Conversation::HubItem() const
        {
            if (m_Layout == Gen::V1)
                return HubIndex | ((m_OwnerMask & RoleServer) ? ServerBitV1 : 0);
            return HubItemV2 | ((m_OwnerMask & RoleServer) ? ServerBit : 0);
        }

        bool
        Conversation::IsHubItem(
            _In_ UINT32 Item) const
        {
            if (m_Layout == Gen::V1)
                return (Item & IndexMaskV1) == HubIndex;
            return (Item & ~(HubBit | ServerBit)) == HubItemV2;
        }

        bool
        Conversation::Split(
            _In_ UINT32 Item,
            _Out_ ITEM_REF *Out) const
        {
            if (m_Layout == Gen::V1)
            {
                if (Item & ~(IndexMaskV1 | ServerBitV1))
                    return false;
                Out->Index = Item & IndexMaskV1;
                Out->Generation = 0;
                Out->OwnerRole = (Item & ServerBitV1) ? RoleServer : RoleClient;
                Out->Hub = false;
                return true;
            }

            Out->Index = Item & IndexMask;
            Out->Generation = (Item >> GenerationShift) & GenerationMask;
            Out->OwnerRole = (Item & ServerBit) ? RoleServer : RoleClient;
            Out->Hub = (Item & HubBit) != 0;
            return true;
        }

        UINT32
        Conversation::Compose(
            _In_ const ITEM_GROUP &Group,
            _In_ UINT32 Index,
            _In_ UINT32 Generation) const
        {
            if (m_Layout == Gen::V1)
                return Index | (Group.OwnerRole == RoleServer ? ServerBitV1 : 0);
            return Index | (Generation << GenerationShift) | (Group.Hub ? HubBit : 0) | (Group.OwnerRole == RoleServer ? ServerBit : 0);
        }

        /* Groups and slots */

        ITEM_GROUP *
        Conversation::FindGroup(
            _In_ UINT32 Peer,
            _In_ UINT32 OwnerRole,
            _In_ bool Hub)
        {
            auto Found = m_Groups.find(GroupKey(Peer, OwnerRole, Hub));
            return Found == m_Groups.end() ? nullptr : Found->second.get();
        }

        void
        Conversation::EnsureGroup(
            _In_ UINT32 Peer,
            _In_ UINT32 OwnerRole,
            _In_ bool Hub,
            _In_ bool Storage)
        {
            std::shared_ptr<ITEM_GROUP> &Entry = m_Groups[GroupKey(Peer, OwnerRole, Hub)];
            if (Entry)
                return;

            Entry = std::make_shared<ITEM_GROUP>();
            Entry->Peer = Peer;
            Entry->OwnerRole = OwnerRole;
            Entry->Hub = Hub;
            Entry->Local = OwnerRole == m_Role;
            Entry->Storage = Storage;
            Entry->NextFresh = m_Layout == Gen::V1 ? FirstIndex : 0;
            if (Storage)
            {
                /* Index 0 is never handed out and index 1 is the hub item of the pair */
                ITEM_SLOT &HubSlot = Entry->Slots[HubIndex];
                HubSlot.Generation = m_Layout == Gen::V1 ? 0 : 1;
                HubSlot.State = ItemLive;
            }
        }

        ITEM_SLOT *
        Conversation::FindSlot(
            _In_ UINT32 Peer,
            _In_ UINT32 Item,
            _Out_opt_ ITEM_GROUP **Group)
        {
            ITEM_REF Parts;

            if (Group)
                *Group = nullptr;
            if (Peer >= PeerLimit() || !Split(Item, &Parts))
                return nullptr;

            ITEM_GROUP *Holder = FindGroup(Peer, Parts.OwnerRole, Parts.Hub);
            if (!Holder || !Holder->Storage)
                return nullptr;

            auto Found = Holder->Slots.find(Parts.Index);
            if (Found == Holder->Slots.end() || Found->second.State == ItemUnused)
                return nullptr;
            if (Found->second.Generation != Parts.Generation)
                return nullptr;
            if (Group)
                *Group = Holder;
            return &Found->second;
        }

        HRESULT
        Conversation::Place(
            _Inout_ ITEM_GROUP &Group,
            _In_ const void *Data,
            _Out_ UINT32 *Item)
        {
            const UINT32 Limit = (m_Layout == Gen::V1 ? IndexSpaceV1 : IndexSpace) - m_CustomCount;
            UINT32 Index = 0;

            for (;;)
            {
                /* A freed id waits out the quarantine unless nothing fresh is left */
                const bool Aged = !Group.Freed.empty() && Group.Freed.front().second + Quarantine <= m_Allocations;
                if (Aged || (Group.NextFresh >= Limit && !Group.Freed.empty()))
                {
                    Index = Group.Freed.front().first;
                    Group.Freed.pop_front();
                    if (Index >= Limit)
                    {
                        Group.Slots.erase(Index);
                        continue;
                    }
                    break;
                }
                if (Group.NextFresh < Limit)
                {
                    Index = Group.NextFresh;
                    Group.NextFresh += 1;
                    auto Taken = Group.Slots.find(Index);
                    if (Taken != Group.Slots.end() && Taken->second.State != ItemUnused)
                        continue;
                    break;
                }
                return Result(ROutOfResources);
            }

            ITEM_SLOT &Slot = Group.Slots[Index];
            if (m_Layout == Gen::V1)
                Slot.Generation = 0;
            else
                Slot.Generation = static_cast<USHORT>(Slot.Generation >= LastGeneration ? 1 : Slot.Generation + 1);
            Slot.Data = const_cast<void *>(Data);
            Slot.State = ItemLive;
            m_Allocations += 1;
            *Item = Compose(Group, Index, Slot.Generation);
            return S_OK;
        }

        void
        Conversation::FreeIndex(
            _Inout_ ITEM_GROUP &Group,
            _In_ UINT32 Index)
        {
            auto Found = Group.Slots.find(Index);
            if (Found == Group.Slots.end())
                return;

            /* Custom ids belong to the caller and mirrored ids to the peer */
            if (Found->second.Generation == CustomGeneration || !Group.Local)
            {
                Group.Slots.erase(Found);
                return;
            }
            Found->second.Data = nullptr;
            Found->second.State = ItemUnused;
            Group.Freed.emplace_back(Index, m_Allocations);
        }

        void
        Conversation::BuildGroups(
            _In_ UINT32 Peer)
        {
            if (m_Layout == Gen::V1)
            {
                EnsureGroup(Peer, m_Role, false, true);
                EnsureGroup(Peer, PeerRole(), false, true);
                return;
            }

            if (SelfOwns())
                EnsureGroup(Peer, m_Role, false, true);
            if (PeerOwns())
            {
                EnsureGroup(Peer, PeerRole(), false, true);
                EnsureGroup(Peer, PeerRole(), true, true);
            }
            else
            {
                EnsureGroup(Peer, PeerRole(), true, false);
            }

            /* Items for the local peer are reachable under every peer */
            if (m_HubGroup)
                m_Groups[GroupKey(Peer, m_Role, true)] = m_HubGroup;
        }

        void
        Conversation::DropGroups(
            _In_ UINT32 Peer)
        {
            for (UINT32 Bits = 0; Bits < 4; Bits += 1)
                m_Groups.erase((Peer << 2) | Bits);
        }

        /* Peers that own items too must accept an id this side handed out */
        void
        Conversation::Propagate(
            _In_ const ITEM_GROUP &Group,
            _In_ UINT32 Item)
        {
            if (!PeerOwns())
                return;

            if (Group.Hub)
            {
                for (const auto &Entry : m_Peers)
                {
                    if (Entry.second.Attached)
                        SendId(Entry.first, WireReserve, Item, 0);
                }
                return;
            }

            PEER *Target = FindPeer(Group.Peer);
            if (Target && Target->Attached)
                SendId(Group.Peer, WireReserve, Item, 0);
        }

        void
        Conversation::Collect(
            _In_ UINT32 Peer,
            _In_ UINT32 OwnerRole,
            _In_ bool Hub,
            _Inout_ std::vector<FREED> *Out)
        {
            ITEM_GROUP *Group = FindGroup(Peer, OwnerRole, Hub);
            if (!Group || !Group->Storage)
                return;

            std::vector<UINT32> Indexes;
            for (const auto &Entry : Group->Slots)
            {
                if (Entry.first != HubIndex && Entry.second.State == ItemLive)
                    Indexes.push_back(Entry.first);
            }
            std::sort(Indexes.begin(), Indexes.end());
            for (UINT32 Index : Indexes)
            {
                const ITEM_SLOT &Slot = Group->Slots[Index];
                Out->push_back({ Compose(*Group, Index, Slot.Generation), Slot.Data });
            }
        }

        /* Setup and teardown */

        HRESULT
        Conversation::CreateReceiver(
            _In_opt_ Port *Bound)
        {
            Ref<Conversation> Self(this);
            Endpoint *Made = nullptr;
            HRESULT Status = m_Owner->CreateEndpoint([Self](const void *Data, int Size)
            {
                return Self->Receive(Data, Size);
            }, nullptr, Bound, nullptr, &Made);
            if (FAILED(Status))
                return Status;

            m_Receiver = Ref<Endpoint>(Made);
            m_Owner->EndpointRoute(Made, &m_Route);
            return S_OK;
        }

        void
        Conversation::CloseReceiver()
        {
            if (!m_Receiver)
                return;
            if (!m_Owner->Stopped())
                m_Owner->CloseEndpointObject(m_Receiver.Get());
            m_Receiver.Reset();
        }

        void
        Conversation::Settle(
            _In_ const WIRE_SETTINGS &Settings,
            _In_ USHORT Tag)
        {
            if (m_Settled)
                return;

            m_Settled = true;
            m_OwnerMask = Settings.Owner;
            m_Style = Settings.Style;
            m_Mode = Settings.Mode;
            m_Restart = Settings.Restart;
            if (Tag)
                m_Tag = Tag;

            /* Items allocated for the local peer are shared with every peer */
            if (m_Layout == Gen::V2 && SelfOwns() && !m_HubGroup)
            {
                EnsureGroup(m_LocalPeer, m_Role, true, true);
                m_HubGroup = m_Groups[GroupKey(m_LocalPeer, m_Role, true)];
            }
        }

        /* Publishes the server so other processes can find it */
        void
        Conversation::Publish()
        {
            HRESULT Status;

            if (!m_Place.Shared)
                return;
            {
                Unhold Open(m_Owner->Guard());
                Status = RegistrarPublish(m_Place.Locator.c_str(), m_Place.RegistrarScope, m_Route);
            }
            if (SUCCEEDED(Status))
            {
                m_Published = true;
                return;
            }
            if (Status == Result(RDuplicate) && m_Layout == Gen::V2 && m_Style <= StylePersistent)
                FailFast(Status);
        }

        void
        Conversation::Watch()
        {
            if (!m_Place.Shared || m_Watch)
                return;

            LinkWatch *Made = new (std::nothrow) LinkWatch(this);
            if (!Made)
                return;
            if (FAILED(m_Owner->AddListener(Made, Gen::V2)))
            {
                Made->Release();
                return;
            }
            m_Watch = Made;
        }

        HRESULT
        Conversation::OpenServer(
            _In_ const JOIN_REQUEST &Request,
            _In_ const PLACE &Where)
        {
            Directory &Book = SharedBook();
            std::vector<ROUTE> Clients;
            WIRE_SETTINGS Settings;
            HRESULT Status;

            m_ServerName = (Request.ServerName && Request.ServerName[0]) ? Request.ServerName : Request.Name;
            m_Place = Where;
            Settings.Owner = Request.Owner;
            Settings.Mode = Request.Mode;
            if (m_Layout == Gen::V1)
            {
                Settings.Style = StylePersistent;
                Settings.Restart = Request.Style;
            }
            else
            {
                Settings.Style = Request.Style;
                Settings.Restart = 0;
            }

            Status = CreateReceiver(Request.Bound);
            if (FAILED(Status))
                return Status;

            {
                Hold Guard(Book.Guard);
                RECORD &Entry = Book.Records[m_Place.Key];

                /* The registrar refuses these and the server treats that as fatal */
                if (Settings.Mode >= 2)
                    FailFast(Result(RProtocol));
                if (Entry.Settled && !SameSettings(Entry, Settings, m_ServerName))
                    FailFast(Result(RProtocol));

                if (Settings.Style <= StylePersistent && HasServer(Entry))
                {
                    if (m_Layout == Gen::V2)
                        FailFast(Result(RDuplicate));
                    Guard.Release();
                    CloseReceiver();
                    return Result(RDuplicate);
                }

                const UINT32 Id = TakePeerId(Entry, PeerLimit());
                if (!Id)
                {
                    if (Entry.Members.empty())
                        Book.Records.erase(m_Place.Key);
                    Guard.Release();
                    CloseReceiver();
                    return Result(ROutOfResources);
                }

                if (!Entry.Settled)
                {
                    Entry.Settled = true;
                    Entry.Settings = Settings;
                    Entry.ServerName = m_ServerName;
                    Entry.Tag = Book.TakeTag();
                }

                m_LocalPeer = Id;
                m_UniqueId = Book.TakeUnique();
                m_Tag = Entry.Tag;
                for (const MEMBER &Member : Entry.Members)
                {
                    if (Member.Role == RoleClient)
                        Clients.push_back(Member.Route);
                }

                MEMBER Self;
                Self.PeerId = Id;
                Self.Role = RoleServer;
                Self.UniqueId = m_UniqueId;
                Self.ProcessId = GetCurrentProcessId();
                Self.Route = m_Route;
                Entry.Members.push_back(Self);
            }

            Settle(Settings, m_Tag);

            /* Clients that are already in the book hear about the new server */
            WIRE_PEER Notice;
            Describe(&Notice, WireServerJoined);
            for (const ROUTE &Client : Clients)
            {
                UINT64 Target = 0;
                if (SUCCEEDED(m_Owner->FindTarget(Client, &Target)) && Target)
                    Transmit(Target, &Notice, sizeof(Notice));
            }

            Publish();
            Watch();
            return S_OK;
        }

        HRESULT
        Conversation::OpenClient(
            _In_ const JOIN_REQUEST &Request,
            _In_ const PLACE &Where)
        {
            Directory &Book = SharedBook();
            std::vector<SERVER_INFO> Servers;
            WIRE_SETTINGS Settings = {};
            USHORT Tag = 0;
            bool Known = false;
            HRESULT Status;

            const bool Eager = Request.Method == JoinEagerClient;
            m_Place = Where;
            m_Mode = Request.Method == JoinManualClient ? ModeManual : ModeAutomatic;
            if (Eager)
            {
                m_ServerName = (Request.ServerName && Request.ServerName[0]) ? Request.ServerName : Request.Name;
                Settings.Owner = Request.Owner;
                Settings.Style = Request.Style;
                Settings.Mode = Request.Mode;
                Settings.Restart = 0;
                m_Mode = Request.Mode;
            }

            /* A server in another process is only found through the registrar */
            SERVER_INFO Remote;
            bool HaveRemote = false;
            if (m_Place.Shared && m_Place.ProcessId != GetCurrentProcessId())
            {
                bool LocalServer;
                {
                    Hold Guard(Book.Guard);
                    auto Known = Book.Records.find(m_Place.Key);
                    LocalServer = Known != Book.Records.end() && HasServer(Known->second);
                }
                if (!LocalServer)
                {
                    ROUTE Found = {};
                    {
                        Unhold Open(m_Owner->Guard());
                        Status = RegistrarFind(m_Place.Locator.c_str(), m_Place.RegistrarScope, m_Place.ProcessId, 0, &Found);
                    }
                    if (SUCCEEDED(Status) && Found.ProcessId && Found.ProcessId != GetCurrentProcessId())
                    {
                        Remote.ProcessId = Found.ProcessId;
                        Remote.Route = Found;
                        HaveRemote = true;
                    }
                }
            }

            Status = CreateReceiver(nullptr);
            if (FAILED(Status))
                return Status;

            {
                Hold Guard(Book.Guard);

                /* Only an eager client may create the conversation; others need it to exist */
                if (!Eager && !HaveRemote && Book.Records.find(m_Place.Key) == Book.Records.end())
                {
                    Guard.Release();
                    CloseReceiver();
                    return Result(RNotFound);
                }

                RECORD &Entry = Book.Records[m_Place.Key];

                if (Eager)
                {
                    if (Settings.Mode >= 2)
                        FailFast(Result(RProtocol));
                    if (Entry.Settled && !SameSettings(Entry, Settings, m_ServerName))
                        FailFast(Result(RProtocol));
                }

                const UINT32 Id = TakePeerId(Entry, PeerLimit());
                if (!Id)
                {
                    if (Entry.Members.empty())
                        Book.Records.erase(m_Place.Key);
                    Guard.Release();
                    CloseReceiver();
                    return Result(ROutOfResources);
                }

                if (Eager && !Entry.Settled)
                {
                    Entry.Settled = true;
                    Entry.Settings = Settings;
                    Entry.ServerName = m_ServerName;
                    Entry.Tag = Book.TakeTag();
                }

                m_LocalPeer = Id;
                m_UniqueId = Book.TakeUnique();
                if (Entry.Settled)
                {
                    Known = true;
                    Settings = Entry.Settings;
                    Tag = Entry.Tag;
                }

                for (const MEMBER &Member : Entry.Members)
                {
                    if (Member.Role != RoleServer)
                        continue;
                    SERVER_INFO Server;
                    Server.PeerId = Member.PeerId;
                    Server.ProcessId = Member.ProcessId;
                    Server.UniqueId = Member.UniqueId;
                    Server.Route = Member.Route;
                    Servers.push_back(Server);
                }

                MEMBER Self;
                Self.PeerId = Id;
                Self.Role = RoleClient;
                Self.UniqueId = m_UniqueId;
                Self.ProcessId = GetCurrentProcessId();
                Self.Route = m_Route;
                Entry.Members.push_back(Self);
            }

            if (Known)
                Settle(Settings, Tag);

            if (Servers.empty() && HaveRemote)
                Servers.push_back(Remote);

            for (const SERVER_INFO &Server : Servers)
                ConnectServer(Server);

            /* A manual client with no server holds its messages until one attaches it */
            if (Servers.empty() && m_Mode == ModeManual)
                m_Hold = true;

            if (m_Layout == Gen::V1 && SelfOwns() && !Servers.empty() && FindPeer(Servers.front().PeerId))
                m_HubOut = HubItem() & (IndexMaskV1 | ServerBitV1);

            Watch();
            return S_OK;
        }

        void
        Conversation::LeaveDirectory()
        {
            Directory &Book = SharedBook();
            Hold Guard(Book.Guard);

            auto Found = Book.Records.find(m_Place.Key);
            if (Found == Book.Records.end() || !m_LocalPeer)
                return;

            RECORD &Entry = Found->second;
            for (auto Member = Entry.Members.begin(); Member != Entry.Members.end();)
            {
                if (Member->PeerId == m_LocalPeer)
                {
                    Member = Entry.Members.erase(Member);
                    continue;
                }
                Member->AttachedTo.erase(m_LocalPeer);
                ++Member;
            }
            GivePeerId(Entry, m_LocalPeer);
            if (Entry.Members.empty())
                Book.Records.erase(Found);
        }

        /* Finds a client of the book and marks it attached to this server */
        ULONG
        Conversation::ClaimClient(
            _In_ UINT32 PeerId,
            _In_ UINT64 UniqueId,
            _In_ UINT32 ProcessId,
            _Out_ MEMBER *Found)
        {
            Directory &Book = SharedBook();
            Hold Guard(Book.Guard);

            auto Entry = Book.Records.find(m_Place.Key);
            if (Entry == Book.Records.end())
                return RNotFound;

            for (MEMBER &Member : Entry->second.Members)
            {
                if (Member.Role != RoleClient)
                    continue;
                if (UniqueId ? Member.UniqueId != UniqueId : Member.PeerId != PeerId)
                    continue;
                if (ProcessId && Member.ProcessId != ProcessId)
                    return RNotOwner;
                if (Member.AttachedTo.count(m_LocalPeer))
                    return RAlreadyAttached;
                Member.AttachedTo.insert(m_LocalPeer);
                *Found = Member;
                return 0;
            }
            return RNotFound;
        }

        void
        Conversation::UnclaimClient(
            _In_ UINT32 PeerId)
        {
            Directory &Book = SharedBook();
            Hold Guard(Book.Guard);

            auto Entry = Book.Records.find(m_Place.Key);
            if (Entry == Book.Records.end())
                return;
            for (MEMBER &Member : Entry->second.Members)
            {
                if (Member.PeerId == PeerId)
                    Member.AttachedTo.erase(m_LocalPeer);
            }
        }

        void
        Conversation::Remember()
        {
            Directory &Book = SharedBook();
            Hold Guard(Book.Guard);
            Book.Live.push_back(this);
        }

        void
        Conversation::ForgetLive()
        {
            Directory &Book = SharedBook();
            Hold Guard(Book.Guard);
            auto Found = std::find(Book.Live.begin(), Book.Live.end(), this);
            if (Found != Book.Live.end())
                Book.Live.erase(Found);
        }

        /* Owner lock held; leaves the book and drops every peer, once */
        LinkWatch *
        Conversation::Withdraw(
            _In_ bool Broken)
        {
            if (m_Withdrawn)
                return nullptr;
            m_Withdrawn = true;
            ForgetLive();
            LeaveDirectory();

            /* Attached peers hear that this side left; nobody gets host callbacks */
            WIRE_ID Notice = {};
            Stamp(&Notice.Header, WirePeerGone);
            Notice.Value = m_LocalPeer;
            Notice.Flag = Broken ? 1 : 0;
            for (const auto &Entry : m_Peers)
            {
                if (Entry.second.Attached && Entry.second.Target)
                    Transmit(Entry.second.Target, &Notice, sizeof(Notice));
            }

            std::vector<UINT32> Leaving;
            for (const auto &Entry : m_Peers)
                Leaving.push_back(Entry.first);
            for (UINT32 Peer : Leaving)
                Depart(Peer, false, false);

            m_Groups.clear();
            m_HubGroup.reset();
            m_Held.clear();
            CloseReceiver();

            LinkWatch *Watcher = std::exchange(m_Watch, nullptr);
            if (Watcher && !m_Owner->Stopped())
                m_Owner->RemoveListener(Watcher);
            return Watcher;
        }

        void
        Conversation::Dispose()
        {
            Ref<Conversation> Keep(this);
            IUnknown *Host;
            LinkWatch *Watcher;
            bool Revoke;
            {
                Hold Guard(m_Owner->Guard());
                if (m_Disposed)
                    return;
                m_Disposed = true;
                Watcher = Withdraw(false);
                Host = std::exchange(m_Host, nullptr);
                Revoke = std::exchange(m_Published, false);
            }

            if (Revoke)
                RegistrarRevoke(m_Place.Locator.c_str(), m_Place.RegistrarScope, m_Route);
            if (Watcher)
                Watcher->Release();
            if (Host)
                Host->Release();
        }

        /*
         * The owning thread is ending: peers see a broken link and the registration goes with the
         * thread. The host stays until the caller's last Release disposes the conversation.
         */
        void
        Conversation::ContextGone()
        {
            Ref<Conversation> Keep(this);
            LinkWatch *Watcher;
            {
                Hold Guard(m_Owner->Guard());
                if (m_Disposed)
                    return;
                Watcher = Withdraw(true);
                m_Published = false;
            }
            if (Watcher)
                Watcher->Release();
        }

        /* Peers and messages */

        PEER *
        Conversation::FindPeer(
            _In_ UINT32 Id)
        {
            auto Found = m_Peers.find(Id);
            return Found == m_Peers.end() ? nullptr : &Found->second;
        }

        void
        Conversation::Stamp(
            _Out_ WIRE_HEADER *Out,
            _In_ USHORT Method)
        {
            Out->Method = Method;
            Out->Tag = m_Tag;
            Out->From = m_LocalPeer;
        }

        void
        Conversation::Describe(
            _Out_ WIRE_PEER *Out,
            _In_ USHORT Method)
        {
            ZeroMemory(Out, sizeof(*Out));
            Stamp(&Out->Header, Method);
            Out->PeerId = m_LocalPeer;
            Out->ProcessId = GetCurrentProcessId();
            Out->UniqueId = m_UniqueId;
            Out->Route = m_Route;
            Out->Settings.Owner = m_OwnerMask;
            Out->Settings.Style = m_Style;
            Out->Settings.Mode = m_Mode;
            Out->Settings.Restart = m_Restart;
            Out->Layout = static_cast<UINT32>(m_Layout);
            Out->Settled = m_Settled ? 1 : 0;
        }

        HRESULT
        Conversation::Transmit(
            _In_ UINT64 Target,
            _In_reads_bytes_(Size) const void *Data,
            _In_ UINT32 Size)
        {
            if (!Target)
                return Result(RInvalidDestination);

            /* Only links into other processes need the trusted path */
            Ref<Link> Way = FindLink(HandleLink(Target));
            if (!Way)
                return Result(RInvalidDestination);
            return m_Owner->Send(Target, PriorityNormal, Data, Size, !Way->Local);
        }

        HRESULT
        Conversation::TransmitTo(
            _In_ UINT32 Peer,
            _In_reads_bytes_(Size) const void *Data,
            _In_ UINT32 Size)
        {
            PEER *Target = FindPeer(Peer);
            if (!Target || !Target->Target)
                return Result(RInvalidDestination);
            return Transmit(Target->Target, Data, Size);
        }

        HRESULT
        Conversation::SendId(
            _In_ UINT32 Peer,
            _In_ USHORT Method,
            _In_ UINT32 Value,
            _In_ UINT32 Flag)
        {
            WIRE_ID Message;
            Stamp(&Message.Header, Method);
            Message.Value = Value;
            Message.Flag = Flag;
            return TransmitTo(Peer, &Message, sizeof(Message));
        }

        /* Host callbacks; the context lock is left around them */

        void
        Conversation::CallItem(
            _In_ UINT32 Peer,
            _In_ UINT32 Item,
            _In_opt_ void *Data,
            _In_reads_bytes_opt_(Size) const void *Payload,
            _In_ UINT32 Size)
        {
            IUnknown *Host = m_Host;
            HRESULT Status;

            if (!Host)
                return;
            Host->AddRef();
            {
                Unhold Open(m_Owner->Guard());
                if (m_Layout == Gen::V1)
                    Status = static_cast<IConversationHostV1 *>(Host)->ItemMessage(Data, Payload, Size);
                else
                    Status = static_cast<IConversationHost *>(Host)->ItemMessage(Peer, Item, Data, Payload, Size);
                Host->Release();
            }
            CheckCallback(Status);
        }

        void
        Conversation::CallConnected(
            _In_ UINT32 Remote,
            _In_ UINT32 Peer,
            _In_ UINT32 Hub,
            _Inout_opt_ void **HubData)
        {
            IUnknown *Host = m_Host;
            HRESULT Status;

            if (!Host)
                return;
            Host->AddRef();
            {
                Unhold Open(m_Owner->Guard());
                if (m_Layout == Gen::V1)
                    Status = static_cast<IConversationHostV1 *>(Host)->PeerConnected(Remote, Peer, Hub, HubData);
                else
                    Status = static_cast<IConversationHost *>(Host)->PeerConnected(Remote, Peer, Hub, HubData);
                Host->Release();
            }
            CheckCallback(Status);
        }

        void
        Conversation::CallDisconnected(
            _In_ UINT32 Peer,
            _In_opt_ void *HubData,
            _In_ BOOL Broken)
        {
            IUnknown *Host = m_Host;
            HRESULT Status;

            if (!Host)
                return;
            Host->AddRef();
            {
                Unhold Open(m_Owner->Guard());
                if (m_Layout == Gen::V1)
                    Status = static_cast<IConversationHostV1 *>(Host)->PeerDisconnected(Peer, HubData, Broken);
                else
                    Status = static_cast<IConversationHost *>(Host)->PeerDisconnected(Peer, HubData, Broken);
                Host->Release();
            }
            CheckCallback(Status);
        }

        void
        Conversation::CallFreed(
            _In_ UINT32 Peer,
            _In_ UINT32 Item,
            _In_opt_ void *Data)
        {
            IUnknown *Host = m_Host;
            HRESULT Status;

            if (!Host)
                return;
            Host->AddRef();
            {
                Unhold Open(m_Owner->Guard());
                if (m_Layout == Gen::V1)
                    Status = static_cast<IConversationHostV1 *>(Host)->IdFreed(Peer, Item, Data);
                else
                    Status = static_cast<IConversationHost *>(Host)->IdFreed(Peer, Item, Data);
                Host->Release();
            }
            CheckCallback(Status);
        }

        /* Handshake and departure */

        void
        Conversation::ConnectServer(
            _In_ const SERVER_INFO &Server)
        {
            UINT64 Target = 0;
            HRESULT Status;

            if (m_Disposed || FindPeer(Server.PeerId))
                return;

            Status = m_Owner->OpenEndpoint(Server.Route, true, &Target);
            if (m_Disposed)
                return;
            if (FAILED(Status))
            {
                /* The host hears about it later, from the dispatcher */
                if (m_Layout == Gen::V1)
                    return;
                if (Status == Result(RAccessDenied))
                    Status = E_ACCESSDENIED;

                Ref<Conversation> Self(this);
                const UINT32 ServerPeer = Server.PeerId;
                m_Owner->Post([Self, Status, ServerPeer]() -> HRESULT
                {
                    IUnknown *Host;
                    {
                        Hold Guard(Self->m_Owner->Guard());
                        if (Self->m_Disposed || !Self->m_Host)
                            return S_OK;
                        Host = Self->m_Host;
                        Host->AddRef();
                    }
                    const HRESULT Answer = static_cast<IConversationHost *>(Host)->PortConnectionFailed(Status, 0, 0, ServerPeer);
                    Host->Release();
                    return Answer;
                }, LNormal);
                return;
            }
            if (FindPeer(Server.PeerId))
                return;

            PEER &Entry = m_Peers[Server.PeerId];
            Entry.Id = Server.PeerId;
            Entry.ProcessId = Server.ProcessId;
            Entry.UniqueId = Server.UniqueId;
            Entry.Target = Target;
            Entry.Route = Server.Route;

            /* 1607 clients hold their item groups from the start */
            if (m_Layout == Gen::V1 && m_Settled && Server.PeerId)
                BuildGroups(Server.PeerId);

            /* A manual client waits for the server to attach it, deferring only as the caller asked */
            if (m_Mode == ModeManual)
            {
                m_Hold = false;
                ScheduleDrain();
                return;
            }

            WIRE_PEER Request;
            Describe(&Request, WireRequest);
            Transmit(Target, &Request, sizeof(Request));
        }

        void
        Conversation::AttachPeer(
            _In_ UINT32 Peer)
        {
            Ref<Conversation> Keep(this);
            PEER *Entry = FindPeer(Peer);
            if (!Entry || Entry->Attached)
                return;

            /* A bouncer on the host may turn the peer away */
            IConversationBouncer *Bouncer = nullptr;
            if (m_Layout == Gen::V2 && m_Host)
                m_Host->QueryInterface(IID_ConversationBouncer, reinterpret_cast<void **>(&Bouncer));
            if (Bouncer)
            {
                const UINT32 Requester = Entry->ProcessId;
                UINT32 Reason = 0;
                void *Message = nullptr;
                HRESULT Status;
                {
                    Unhold Open(m_Owner->Guard());
                    Status = Bouncer->PeerRequestsConnect(Requester, &Reason, &Message);
                    Bouncer->Release();
                }
                CheckCallback(Status);

                if (Reason)
                {
                    const std::wstring Text = Message ? MessageText(Message) : std::wstring(DefaultDenial);
                    if (Message)
                        MsgRelease(Message);
                    if (m_Disposed)
                        return;

                    std::vector<BYTE> Packet(sizeof(WIRE_DENIED) + (Text.size() + 1) * sizeof(WCHAR));
                    WIRE_DENIED *Denied = reinterpret_cast<WIRE_DENIED *>(Packet.data());
                    Stamp(&Denied->Header, WireDenied);
                    Denied->PeerId = m_LocalPeer;
                    Denied->Reason = Reason;
                    Denied->Chars = static_cast<UINT32>(Text.size());
                    Denied->Reserved = 0;
                    CopyMemory(Denied + 1, Text.c_str(), (Text.size() + 1) * sizeof(WCHAR));
                    TransmitTo(Peer, Packet.data(), static_cast<UINT32>(Packet.size()));
                    if (m_Role == RoleServer)
                        UnclaimClient(Peer);
                    m_Peers.erase(Peer);
                    return;
                }
                if (m_Disposed)
                    return;
                Entry = FindPeer(Peer);
                if (!Entry || Entry->Attached)
                    return;
            }

            Entry->Attached = true;
            const UINT32 Remote = Entry->ProcessId;
            BuildGroups(Peer);

            UINT32 Hub = 0;
            void *HubData = nullptr;
            if (SelfOwns())
            {
                Hub = HubItem();
                ITEM_SLOT *Slot = FindSlot(Peer, Hub, nullptr);
                if (Slot)
                    HubData = Slot->Data;
            }

            if (m_Role == RoleServer)
            {
                WIRE_PEER Accepted;
                Describe(&Accepted, WireAccepted);
                TransmitTo(Peer, &Accepted, sizeof(Accepted));
            }

            /* Ids this side handed out earlier become valid on the new peer */
            if (SelfOwns() && PeerOwns())
            {
                std::vector<FREED> Existing;
                if (m_Layout == Gen::V2)
                    Collect(m_LocalPeer, m_Role, true, &Existing);
                else
                    Collect(Peer, m_Role, false, &Existing);
                for (const FREED &Item : Existing)
                    SendId(Peer, WireReserve, Item.Item, 0);
            }

            /* 1607 drops deletions that waited on a peer that was never attached */
            if (m_Layout == Gen::V1)
            {
                ITEM_GROUP *Mine = FindGroup(Peer, m_Role, false);
                if (Mine)
                {
                    std::vector<UINT32> Pending;
                    for (const auto &Slot : Mine->Slots)
                    {
                        if (Slot.second.State == ItemDeleting)
                            Pending.push_back(Slot.first);
                    }
                    for (UINT32 Index : Pending)
                        FreeIndex(*Mine, Index);
                }
            }

            CallConnected(Remote, Peer, Hub, SelfOwns() ? &HubData : nullptr);
            if (m_Disposed || !SelfOwns() || !HubData)
                return;

            ITEM_SLOT *Slot = FindSlot(Peer, Hub, nullptr);
            if (Slot)
                Slot->Data = HubData;
        }

        void
        Conversation::Depart(
            _In_ UINT32 Peer,
            _In_ bool Notify,
            _In_ bool Broken)
        {
            Ref<Conversation> Keep(this);
            PEER *Entry = FindPeer(Peer);
            if (!Entry)
                return;

            const bool Attached = Entry->Attached;
            m_Peers.erase(Peer);

            /* A server lets the book know the client may attach again */
            if (m_Role == RoleServer)
                UnclaimClient(Peer);
            else if (m_Mode == ModeManual && m_Style == StylePersistent)
                m_Hold = true;

            if (Notify && Attached)
            {
                void *HubData = nullptr;
                if (SelfOwns())
                {
                    ITEM_SLOT *Slot = FindSlot(Peer, HubItem(), nullptr);
                    if (Slot)
                        HubData = Slot->Data;
                }
                CallDisconnected(Peer, HubData, Broken ? TRUE : FALSE);

                if (!m_Disposed)
                {
                    std::vector<FREED> Freed;
                    if (SelfOwns() || m_Layout == Gen::V1)
                        Collect(Peer, m_Role, false, &Freed);
                    if (PeerOwns() || m_Layout == Gen::V1)
                    {
                        Collect(Peer, PeerRole(), false, &Freed);
                        if (m_Layout == Gen::V2)
                            Collect(Peer, PeerRole(), true, &Freed);
                    }
                    for (const FREED &Item : Freed)
                    {
                        if (m_Disposed)
                            break;
                        CallFreed(Peer, Item.Item, Item.Data);
                    }
                }
            }

            DropGroups(Peer);
        }

        void
        Conversation::LinkClosed(
            _In_ const ROUTE &Route)
        {
            Ref<Conversation> Keep(this);
            Hold Guard(m_Owner->Guard());
            std::vector<UINT32> Broken;

            if (m_Disposed || Route.ProcessId == GetCurrentProcessId())
                return;
            for (const auto &Entry : m_Peers)
            {
                if (Entry.second.ProcessId == Route.ProcessId && Entry.second.Route.ThreadId == Route.ThreadId)
                    Broken.push_back(Entry.first);
            }
            for (UINT32 Peer : Broken)
                Depart(Peer, true, true);
        }

        /* Receiving */

        HRESULT
        Conversation::Receive(
            _In_reads_bytes_opt_(Size) const void *Data,
            _In_ int Size)
        {
            Ref<Conversation> Keep(this);
            Hold Guard(m_Owner->Guard());

            if (m_Disposed || !Data || Size < static_cast<int>(sizeof(WIRE_HEADER)))
                return S_OK;

            const BYTE *Bytes = static_cast<const BYTE *>(Data);
            const UINT32 Sender = m_Owner->Sender().Info.ProcessId;
            WIRE_HEADER Top;
            CopyMemory(&Top, Bytes, sizeof(Top));

            /* News from the book is never held back; everything else keeps its order */
            if (Top.Method != WireServerJoined && (m_Defer || m_Hold || !m_Held.empty()))
            {
                HELD Entry;
                Entry.ProcessId = Sender;
                Entry.Data.assign(Bytes, Bytes + Size);
                m_Held.push_back(std::move(Entry));
                ScheduleDrain();
                return S_OK;
            }

            Process(Sender, Bytes, static_cast<UINT32>(Size));
            return S_OK;
        }

        void
        Conversation::ScheduleDrain()
        {
            if (m_DrainPosted || m_Defer || m_Hold || m_Held.empty())
                return;

            Ref<Conversation> Self(this);
            m_DrainPosted = true;
            if (FAILED(m_Owner->Post([Self]() { return Self->Drain(); }, LReceiveNormal)))
                m_DrainPosted = false;
        }

        HRESULT
        Conversation::Drain()
        {
            Ref<Conversation> Keep(this);
            Hold Guard(m_Owner->Guard());

            m_DrainPosted = false;
            while (!m_Disposed && !m_Defer && !m_Hold && !m_Held.empty())
            {
                HELD Next = std::move(m_Held.front());
                m_Held.pop_front();
                Process(Next.ProcessId, Next.Data.data(), static_cast<UINT32>(Next.Data.size()));
            }
            return S_OK;
        }

        void
        Conversation::Process(
            _In_ UINT32 ProcessId,
            _In_reads_bytes_(Size) const BYTE *Data,
            _In_ UINT32 Size)
        {
            WIRE_HEADER Top;
            CopyMemory(&Top, Data, sizeof(Top));

            switch (Top.Method)
            {
                case WireItem:
                {
                    WIRE_ITEM Message;
                    if (Size < sizeof(Message))
                        return;
                    CopyMemory(&Message, Data, sizeof(Message));
                    if (Message.Size > Size - sizeof(Message))
                        return;
                    if (m_Tag && Top.Tag && Top.Tag != m_Tag)
                        return;
                    OnItem(Message, Data + sizeof(Message), Message.Size);
                    return;
                }

                case WireReserve:
                case WireFree:
                case WireFreed:
                case WirePeerGone:
                {
                    WIRE_ID Message;
                    if (Size < sizeof(Message))
                        return;
                    CopyMemory(&Message, Data, sizeof(Message));
                    if (Top.Method == WireReserve)
                    {
                        OnReserve(Top.From, Message.Value);
                    }
                    else if (Top.Method == WireFree)
                    {
                        /* Manual conversations free mirrored ids only through FlushItemDeletion */
                        if (m_Mode == ModeManual)
                            return;
                        if (Message.Flag && m_Layout == Gen::V2 && (Message.Value & HubBit))
                            return;
                        DeleteMirrored(Top.From, Message.Value, Message.Flag != 0);
                    }
                    else if (Top.Method == WireFreed)
                    {
                        OnFreed(Top.From, Message.Value);
                    }
                    else
                    {
                        Depart(Top.From, true, Message.Flag != 0);
                    }
                    return;
                }

                case WireDenied:
                {
                    WIRE_DENIED Message;
                    if (Size < sizeof(Message))
                        return;
                    CopyMemory(&Message, Data, sizeof(Message));
                    if (Message.Chars > (Size - sizeof(Message)) / sizeof(WCHAR))
                        return;
                    std::wstring Text(Message.Chars, L'\0');
                    if (Message.Chars)
                        CopyMemory(&Text[0], Data + sizeof(Message), Message.Chars * sizeof(WCHAR));
                    OnDenied(ProcessId, Message, Text);
                    return;
                }

                case WireAccepted:
                case WireRequest:
                case WireServerJoined:
                {
                    WIRE_PEER Message;
                    if (Size < sizeof(Message))
                        return;
                    CopyMemory(&Message, Data, sizeof(Message));
                    if (Message.Layout != static_cast<UINT32>(m_Layout))
                        return;
                    if (Top.Method == WireAccepted)
                        OnAccepted(ProcessId, Message);
                    else if (Top.Method == WireRequest)
                        OnRequest(Message);
                    else
                        OnServerJoined(Message);
                    return;
                }
            }
        }

        void
        Conversation::OnItem(
            _In_ const WIRE_ITEM &Message,
            _In_reads_bytes_opt_(Size) const BYTE *Payload,
            _In_ UINT32 Size)
        {
            /* The sender's id selects the group; items without data drop their messages */
            ITEM_SLOT *Slot = FindSlot(Message.Header.From, Message.Item, nullptr);
            if (!Slot || Slot->State != ItemLive || !Slot->Data)
                return;
            CallItem(Message.Header.From, Message.Item, Slot->Data, Size ? Payload : nullptr, Size);
        }

        void
        Conversation::OnReserve(
            _In_ UINT32 From,
            _In_ UINT32 Item)
        {
            ITEM_REF Parts;

            if (!SelfOwns() || !Split(Item, &Parts) || (m_Layout == Gen::V1 && Parts.Index == 0))
                return;

            ITEM_GROUP *Group = FindGroup(From, Parts.OwnerRole, Parts.Hub);
            if (!Group || Group->Local || !Group->Storage)
                return;

            ITEM_SLOT &Slot = Group->Slots[Parts.Index];
            if (Slot.State != ItemUnused)
                return;
            Slot.Data = nullptr;
            Slot.Generation = static_cast<USHORT>(Parts.Generation);
            Slot.State = ItemReserved;
        }

        void
        Conversation::OnFreed(
            _In_ UINT32 From,
            _In_ UINT32 Item)
        {
            ITEM_GROUP *Group;
            ITEM_SLOT *Slot = FindSlot(From, Item, &Group);
            if (!Slot || !Group->Local || Slot->State != ItemDeleting)
                return;
            FreeIndex(*Group, Item & (m_Layout == Gen::V1 ? IndexMaskV1 : IndexMask));
        }

        HRESULT
        Conversation::DeleteMirrored(
            _In_ UINT32 Peer,
            _In_ UINT32 Item,
            _In_ bool Ack)
        {
            Ref<Conversation> Keep(this);
            void *Data = nullptr;
            bool Report = false;

            if (IsHubItem(Item))
                return Result(RProtocol);
            if (Ack && m_Layout == Gen::V2 && (Item & HubBit))
                return InvalidOperation(m_Layout);

            if (!SelfOwns())
            {
                if (!FindPeer(Peer))
                    return Result(RInvalidDestination);
            }
            else
            {
                ITEM_GROUP *Group;
                ITEM_SLOT *Slot = FindSlot(Peer, Item, &Group);
                if (!Slot || Group->Local)
                    return Result(RProtocol);
                Report = Slot->State == ItemLive;
                Data = Slot->Data;
                FreeIndex(*Group, Item & (m_Layout == Gen::V1 ? IndexMaskV1 : IndexMask));
            }

            if (Report && Data)
                CallFreed(Peer, Item, Data);
            if (!m_Disposed && Ack)
                SendId(Peer, WireFreed, Item, 0);
            return S_OK;
        }

        void
        Conversation::OnDenied(
            _In_ UINT32 ProcessId,
            _In_ const WIRE_DENIED &Message,
            _In_ const std::wstring &Text)
        {
            Ref<Conversation> Keep(this);
            UINT32 Key = Message.Header.From;
            PEER *Entry = FindPeer(Key);

            if (!Entry)
            {
                /* A server found through the registrar is known by its process until it answers */
                Entry = FindPeer(0);
                Key = 0;
            }
            if (!Entry || Entry->Attached)
                return;
            if (ProcessId && Entry->ProcessId != ProcessId)
                return;
            m_Peers.erase(Key);

            IConversationBouncee *Bouncee = nullptr;
            if (m_Layout == Gen::V2 && m_Host)
                m_Host->QueryInterface(IID_ConversationBouncee, reinterpret_cast<void **>(&Bouncee));
            if (!Bouncee)
            {
                if (m_Role == RoleClient)
                    FailFast(E_ACCESSDENIED);
                return;
            }

            /* The reason text goes out as a stack string that lives only for the call */
            void *Note = nullptr;
            UINT_PTR Storage[2] = {};
            MsgStringCreateStack(Text.c_str(), static_cast<INT32>(Text.size()), Storage, &Note);
            HRESULT Status;
            {
                Unhold Open(m_Owner->Guard());
                Status = Bouncee->ConnectionDenied(Message.PeerId, Message.Reason, Note);
                Bouncee->Release();
            }
            CheckCallback(Status);
        }

        void
        Conversation::OnAccepted(
            _In_ UINT32 ProcessId,
            _In_ const WIRE_PEER &Message)
        {
            const UINT32 Server = Message.PeerId;
            PEER *Entry;

            if (m_Role != RoleClient || !Server || Server >= PeerLimit())
                return;

            Entry = FindPeer(Server);
            if (!Entry)
            {
                auto Pending = m_Peers.find(0);
                if (Pending == m_Peers.end() || Pending->second.ProcessId != Message.ProcessId)
                    return;
                PEER Moved = Pending->second;
                Moved.Id = Server;
                Moved.UniqueId = Message.UniqueId;
                m_Peers.erase(Pending);
                m_Peers[Server] = Moved;
                Entry = FindPeer(Server);
            }
            if (Entry->Attached)
                return;
            if (ProcessId && Entry->ProcessId != ProcessId)
                return;

            if (!m_Settled && Message.Settled)
                Settle(Message.Settings, Message.Header.Tag);
            if (!m_Tag)
                m_Tag = Message.Header.Tag;
            if (m_Layout == Gen::V1)
                BuildGroups(Server);
            AttachPeer(Server);
        }

        void
        Conversation::OnRequest(
            _In_ const WIRE_PEER &Message)
        {
            const UINT32 Client = Message.PeerId;
            UINT64 Target = 0;

            if (m_Role != RoleServer || m_Mode == ModeManual)
                return;
            if (!Client || Client >= PeerLimit() || FindPeer(Client))
                return;

            /* A client of this process must still be in the book */
            const bool Local = Message.ProcessId == GetCurrentProcessId();
            if (Local)
            {
                MEMBER Found;
                if (ClaimClient(Client, Message.UniqueId, 0, &Found) != 0)
                    return;
            }

            if (FAILED(m_Owner->OpenEndpoint(Message.Route, true, &Target)) || m_Disposed || FindPeer(Client))
            {
                if (Local && !m_Disposed)
                    UnclaimClient(Client);
                return;
            }

            PEER &Entry = m_Peers[Client];
            Entry.Id = Client;
            Entry.ProcessId = Message.ProcessId;
            Entry.UniqueId = Message.UniqueId;
            Entry.Target = Target;
            Entry.Route = Message.Route;
            AttachPeer(Client);
        }

        void
        Conversation::OnServerJoined(
            _In_ const WIRE_PEER &Message)
        {
            if (m_Role != RoleClient || !Message.PeerId || FindPeer(Message.PeerId))
                return;

            if (!m_Settled && Message.Settled)
                Settle(Message.Settings, Message.Header.Tag);
            if (!m_Tag)
                m_Tag = Message.Header.Tag;

            /* Single servers replace the old one; 1607 only does that with the restart policy */
            if (!m_Peers.empty())
            {
                const bool Replace = m_Layout == Gen::V1 ? m_Restart == 1 : m_Style <= StylePersistent;
                if (m_Layout == Gen::V1 && !Replace)
                    return;
                if (Replace)
                {
                    std::vector<UINT32> Old;
                    for (const auto &Entry : m_Peers)
                        Old.push_back(Entry.first);
                    for (UINT32 Peer : Old)
                        Depart(Peer, true, true);
                    if (m_Disposed)
                        return;
                }
            }

            SERVER_INFO Server;
            Server.PeerId = Message.PeerId;
            Server.ProcessId = Message.ProcessId;
            Server.UniqueId = Message.UniqueId;
            Server.Route = Message.Route;
            ConnectServer(Server);
        }

        /* IConversation */

        HRESULT
        Conversation::Allocate(
            _In_ UINT32 Peer,
            _In_opt_ const void *Data,
            _Out_opt_ UINT32 *Item)
        {
            UINT32 Made;

            if (!Data)
                return E_POINTER;
            if (!SelfOwns())
                return InvalidOperation(m_Layout);

            ITEM_GROUP *Group = FindGroup(Peer, m_Role, m_Layout == Gen::V2 && Peer == m_LocalPeer);
            if (!Group || !Group->Storage)
                return Result(RInvalidDestination);

            HRESULT Status = Place(*Group, Data, &Made);
            if (FAILED(Status))
                return Status;
            if (Item)
                *Item = Made;
            Propagate(*Group, Made);
            return S_OK;
        }

        HRESULT
        Conversation::AllocateCustom(
            _In_ UINT32 Peer,
            _In_ UINT32 Item,
            _In_opt_ const void *Data)
        {
            ITEM_REF Parts;

            if (!Data)
                return E_POINTER;
            if (!SelfOwns())
                return InvalidOperation(m_Layout);
            if (Peer != m_LocalPeer)
                return Result(RInvalidDestination);
            if (((Item & ServerBit) != 0) != (m_Role == RoleServer) || !(Item & HubBit))
                return Result(RBadCustomId);
            if (!m_HubGroup)
                return Result(RInvalidDestination);

            Split(Item, &Parts);
            if (Parts.Index < IndexSpace - m_CustomCount || Parts.Generation != CustomGeneration)
                return Result(RBadCustomId);
            auto Found = m_HubGroup->Slots.find(Parts.Index);
            if (Found != m_HubGroup->Slots.end() && Found->second.State != ItemUnused)
                return Result(RBadCustomId);

            ITEM_SLOT &Slot = m_HubGroup->Slots[Parts.Index];
            Slot.Data = const_cast<void *>(Data);
            Slot.Generation = CustomGeneration;
            Slot.State = ItemLive;
            Propagate(*m_HubGroup, Item);
            return S_OK;
        }

        HRESULT
        Conversation::SetData(
            _In_ UINT32 Peer,
            _In_ UINT32 Item,
            _In_opt_ const void *Data)
        {
            ITEM_GROUP *Group;

            if (!SelfOwns())
                return InvalidOperation(m_Layout);

            ITEM_SLOT *Slot = FindSlot(Peer, Item, &Group);
            if (!Slot)
                return Result(RInvalidDestination);
            if (Group->Local ? Slot->State != ItemLive : (Slot->State != ItemLive && Slot->State != ItemReserved))
                return Result(RInvalidDestination);

            Slot->Data = const_cast<void *>(Data);
            Slot->State = ItemLive;
            return S_OK;
        }

        HRESULT
        Conversation::Remove(
            _In_ UINT32 Peer,
            _In_ UINT32 Item,
            _In_ bool Ack,
            _Out_opt_ void **Data)
        {
            ITEM_GROUP *Group;
            ITEM_REF Parts;

            if (!SelfOwns())
                return InvalidOperation(m_Layout);
            if (m_Layout == Gen::V1 && !m_Owner->OnThread())
                return E_CM_CLR_INVALIDOP;
            if (Peer >= PeerLimit() || !Split(Item, &Parts))
                return Result(RInvalidDestination);
            if (IsHubItem(Item))
                return E_INVALIDARG;
            if (m_Layout == Gen::V2 && Ack && Peer == m_LocalPeer)
                return InvalidOperation(m_Layout);

            ITEM_SLOT *Slot = FindSlot(Peer, Item, &Group);
            if (!Slot || !Group->Local || Slot->State != ItemLive)
                return Result(RInvalidDestination);

            void *Old = Slot->Data;
            bool Sent = false;
            if (m_Mode == ModeAutomatic)
            {
                if (Group->Hub)
                {
                    for (const auto &Entry : m_Peers)
                    {
                        if (Entry.second.Attached && SUCCEEDED(SendId(Entry.first, WireFree, Item, Ack ? 1 : 0)))
                            Sent = true;
                    }
                }
                else
                {
                    PEER *Target = FindPeer(Peer);
                    if (Target && Target->Attached && SUCCEEDED(SendId(Peer, WireFree, Item, Ack ? 1 : 0)))
                        Sent = true;
                }
            }

            /* With an ack the id stays taken until the peer says it is gone */
            if (Ack && Sent)
            {
                Slot->Data = nullptr;
                Slot->State = ItemDeleting;
            }
            else
            {
                FreeIndex(*Group, Parts.Index);
            }
            if (Data)
                *Data = Old;
            return S_OK;
        }

        HRESULT
        Conversation::Get(
            _In_ UINT32 Peer,
            _In_ UINT32 Item,
            _Out_opt_ void **Data)
        {
            if (!Data)
                return E_POINTER;
            *Data = nullptr;
            if (!SelfOwns())
                return InvalidOperation(m_Layout);

            ITEM_SLOT *Slot = FindSlot(Peer, Item, nullptr);
            if (!Slot || Slot->State != ItemLive)
                return Result(RInvalidDestination);
            *Data = Slot->Data;
            return S_OK;
        }

        HRESULT
        Conversation::SendItem(
            _In_ UINT32 Peer,
            _In_ UINT32 Item,
            _In_reads_bytes_opt_(Size) const void *Data,
            _In_ UINT32 Size)
        {
            ITEM_REF Parts;

            if (!Data && Size)
                return E_POINTER;
            if (Size > PayloadLimit)
                return E_INVALIDARG;
            if (Peer >= PeerLimit() || !Split(Item, &Parts))
                return Result(RInvalidDestination);
            if (!(Parts.OwnerRole & m_OwnerMask))
                return Result(RInvalidDestination);

            /* An owner checks the item and its generation before it goes out */
            if (SelfOwns())
            {
                ITEM_SLOT *Slot = FindSlot(Peer, Item, nullptr);
                if (!Slot || (Slot->State != ItemLive && Slot->State != ItemReserved))
                    return Result(RInvalidDestination);
            }

            PEER *Target = FindPeer(Peer);
            if (!Target || !Target->Attached)
                return Result(RInvalidDestination);

            std::vector<BYTE> Packet(sizeof(WIRE_ITEM) + Size);
            WIRE_ITEM *Message = reinterpret_cast<WIRE_ITEM *>(Packet.data());
            Stamp(&Message->Header, WireItem);
            Message->Item = Item;
            Message->Size = Size;
            if (Size)
                CopyMemory(Message + 1, Data, Size);
            return Transmit(Target->Target, Packet.data(), static_cast<UINT32>(Packet.size()));
        }

        HRESULT
        Conversation::Enumerate(
            _In_ UINT32 Peer,
            _In_ bool Own,
            _In_ bool Hub,
            _In_opt_ ITEM_ENUM_FN Callback,
            _In_opt_ void *Data)
        {
            Ref<Conversation> Keep(this);
            std::vector<FREED> Items;

            if (!Callback)
                return E_POINTER;
            if (Peer == m_LocalPeer && !(Own && Hub))
                return E_INVALIDARG;

            const UINT32 Role = Own ? m_Role : PeerRole();
            ITEM_GROUP *Group = FindGroup(Peer, Role, Hub);
            if (!Group || !Group->Storage)
                return E_INVALIDARG;
            Collect(Peer, Role, Hub, &Items);

            Unhold Open(m_Owner->Guard());
            for (const FREED &Item : Items)
                Callback(Data, Peer, Item.Item, Item.Data);
            return S_OK;
        }

        HRESULT
        Conversation::EnumerateV1(
            _In_ UINT32 Peer,
            _In_opt_ ITEM_ENUM_FN Callback,
            _In_opt_ void *Data)
        {
            Ref<Conversation> Keep(this);
            std::vector<FREED> Items;

            if (!Callback)
                return E_POINTER;
            if (!FindGroup(Peer, m_Role, false) || !FindGroup(Peer, PeerRole(), false))
                return Result(RInvalidDestination);
            Collect(Peer, m_Role, false, &Items);
            Collect(Peer, PeerRole(), false, &Items);

            Unhold Open(m_Owner->Guard());
            for (const FREED &Item : Items)
                Callback(Data, Peer, Item.Item, Item.Data);
            return S_OK;
        }

        HRESULT
        Conversation::FlushDeletion(
            _In_ UINT32 Peer,
            _In_ UINT32 Item,
            _In_ bool Ack)
        {
            if (m_Mode != ModeManual)
                return InvalidOperation(m_Layout);
            return DeleteMirrored(Peer, Item, Ack);
        }

        HRESULT
        Conversation::GetDefer(
            _Out_opt_ bool *Defer)
        {
            if (!Defer)
                return E_POINTER;
            *Defer = m_Defer;
            return S_OK;
        }

        HRESULT
        Conversation::SetDefer(
            _In_ bool Defer)
        {
            if (Defer == m_Defer)
                return S_OK;
            m_Defer = Defer;
            m_Hold = false;
            ScheduleDrain();
            return S_OK;
        }

        HRESULT
        Conversation::ReserveCustom(
            _In_ UINT32 Count,
            _Out_opt_ ID_RESERVATION *Reservation)
        {
            if (!Reservation)
                return E_POINTER;
            ZeroMemory(Reservation, sizeof(*Reservation));
            if (!m_HubGroup || Count >= IndexSpace)
                return InvalidOperation(m_Layout);

            /* The band that changes hands must hold no item */
            const UINT32 Low = IndexSpace - std::max(Count, m_CustomCount);
            const UINT32 High = IndexSpace - std::min(Count, m_CustomCount);
            for (const auto &Entry : m_HubGroup->Slots)
            {
                if (Entry.first >= Low && Entry.first < High && Entry.second.State != ItemUnused)
                    return InvalidOperation(m_Layout);
            }

            m_CustomCount = Count;
            Reservation->Count = Count;
            Reservation->RequiredBits = (CustomGeneration << GenerationShift) | HubBit | (m_Role == RoleServer ? ServerBit : 0);
            Reservation->FixedMask = FixedBits;
            Reservation->IndexMask = IndexMask;
            return S_OK;
        }

        HRESULT
        Conversation::FlushNow(
            _In_ UINT32 Peer)
        {
            PEER *Target = FindPeer(Peer);
            if (!Target || !Target->Attached)
                return Result(RInvalidDestination);
            m_Owner->FlushOutbound();
            return S_OK;
        }

        /* IConversationServer */

        HRESULT
        Conversation::AttachClient(
            _In_ UINT64 UniqueId,
            _In_ UINT32 ProcessId,
            _Out_ UINT32 *PeerId)
        {
            Ref<Conversation> Keep(this);
            MEMBER Found;
            UINT64 Target = 0;

            *PeerId = 0;
            if (m_Mode != ModeManual)
                return InvalidOperation(m_Layout);

            const ULONG Code = ClaimClient(0, UniqueId ? UniqueId : MAXULONGLONG, ProcessId, &Found);
            if (Code)
                return Result(Code);

            /* A client that went away in the meantime is not an error */
            if (FAILED(m_Owner->OpenEndpoint(Found.Route, true, &Target)) || FindPeer(Found.PeerId))
            {
                UnclaimClient(Found.PeerId);
                return S_OK;
            }

            PEER &Entry = m_Peers[Found.PeerId];
            Entry.Id = Found.PeerId;
            Entry.ProcessId = Found.ProcessId;
            Entry.UniqueId = Found.UniqueId;
            Entry.Target = Target;
            Entry.Route = Found.Route;
            *PeerId = Found.PeerId;
            AttachPeer(Found.PeerId);
            return S_OK;
        }

        HRESULT
        Conversation::AttachClientV1(
            _In_ UINT32 PeerId,
            _In_ UINT32 ProcessId)
        {
            Ref<Conversation> Keep(this);
            MEMBER Found;
            UINT64 Target = 0;

            if (m_Mode != ModeManual)
                return InvalidOperation(m_Layout);
            if (!PeerId || ClaimClient(PeerId, 0, ProcessId, &Found) != 0)
                return Result(RNotFound);

            if (FAILED(m_Owner->OpenEndpoint(Found.Route, true, &Target)) || FindPeer(Found.PeerId))
            {
                UnclaimClient(Found.PeerId);
                return S_OK;
            }

            PEER &Entry = m_Peers[Found.PeerId];
            Entry.Id = Found.PeerId;
            Entry.ProcessId = Found.ProcessId;
            Entry.UniqueId = Found.UniqueId;
            Entry.Target = Target;
            Entry.Route = Found.Route;
            AttachPeer(Found.PeerId);
            return S_OK;
        }

        /* COM objects handed to callers */

        class ConversationFace final : public IConversation, public IConversationServer, public FaceRefs
        {
        public:
            explicit ConversationFace(
                _In_ Conversation *Core) : m_Core(Core)
            {
            }

            HRESULT STDMETHODCALLTYPE
            QueryInterface(
                _In_ REFIID Iid,
                _Outptr_ void **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_Conversation))
                    *Out = static_cast<IConversation *>(this);
                else if (IsEqualIID(Iid, IID_ConversationServer) && m_Core->IsServer())
                    *Out = static_cast<IConversationServer *>(this);
                else
                    return E_NOINTERFACE;
                AddRefCore();
                return S_OK;
            }

            CM_REFCOUNT

            HRESULT STDMETHODCALLTYPE
            AllocateItemForPeer(
                _In_ UINT32 Peer,
                _In_opt_ const void *Data,
                _Out_opt_ UINT32 *Item) override
            {
                CM_ENTER(m_Core->Owner(), Gen::V2);
                return m_Core->Allocate(Peer, Data, Item);
            }

            HRESULT STDMETHODCALLTYPE
            AllocateItemForPeerWithCustomID(
                _In_ UINT32 Peer,
                _In_ UINT32 Item,
                _In_opt_ const void *Data) override
            {
                CM_ENTER(m_Core->Owner(), Gen::V2);
                return m_Core->AllocateCustom(Peer, Item, Data);
            }

            HRESULT STDMETHODCALLTYPE
            SetItemData(
                _In_ UINT32 Peer,
                _In_ UINT32 Item,
                _In_opt_ const void *Data) override
            {
                CM_ENTER(m_Core->Owner(), Gen::V2);
                return m_Core->SetData(Peer, Item, Data);
            }

            HRESULT STDMETHODCALLTYPE
            RemoveItem(
                _In_ UINT32 Peer,
                _In_ UINT32 Item,
                _In_ bool Ack,
                _Out_opt_ void **Data) override
            {
                CM_ENTER(m_Core->Owner(), Gen::V2);
                return m_Core->Remove(Peer, Item, Ack, Data);
            }

            HRESULT STDMETHODCALLTYPE
            GetItem(
                _In_ UINT32 Peer,
                _In_ UINT32 Item,
                _Out_ void **Data) override
            {
                CM_ENTER(m_Core->Owner(), Gen::V2);
                return m_Core->Get(Peer, Item, Data);
            }

            HRESULT STDMETHODCALLTYPE
            Send(
                _In_ UINT32 Peer,
                _In_ UINT32 Item,
                _In_reads_bytes_opt_(Size) const void *Data,
                _In_ UINT32 Size) override
            {
                CM_ENTER(m_Core->Owner(), Gen::V2);
                return m_Core->SendItem(Peer, Item, Data, Size);
            }

            HRESULT STDMETHODCALLTYPE
            EnumerateItems(
                _In_ UINT32 Peer,
                _In_ bool Own,
                _In_ bool Hub,
                _In_opt_ ITEM_ENUM_FN Callback,
                _In_opt_ void *Data) override
            {
                CM_ENTER(m_Core->Owner(), Gen::V2);
                return m_Core->Enumerate(Peer, Own, Hub, Callback, Data);
            }

            HRESULT STDMETHODCALLTYPE
            FlushItemDeletion(
                _In_ UINT32 Peer,
                _In_ UINT32 Item,
                _In_ bool Ack) override
            {
                CM_ENTER(m_Core->Owner(), Gen::V2);
                return m_Core->FlushDeletion(Peer, Item, Ack);
            }

            HRESULT STDMETHODCALLTYPE
            GetDeferMessageDelivery(
                _Out_ bool *Defer) override
            {
                CM_ENTER(m_Core->Owner(), Gen::V2);
                return m_Core->GetDefer(Defer);
            }

            HRESULT STDMETHODCALLTYPE
            SetDeferMessageDelivery(
                _In_ bool Defer) override
            {
                CM_ENTER(m_Core->Owner(), Gen::V2);
                return m_Core->SetDefer(Defer);
            }

            HRESULT STDMETHODCALLTYPE
            ReserveCustomIDSpace(
                _In_ UINT32 Count,
                _Out_ ID_RESERVATION *Reservation) override
            {
                CM_ENTER(m_Core->Owner(), Gen::V2);
                return m_Core->ReserveCustom(Count, Reservation);
            }

            HRESULT STDMETHODCALLTYPE
            SkipBatchingAndFlushNow(
                _In_ UINT32 Peer) override
            {
                CM_ENTER(m_Core->Owner(), Gen::V2);
                return m_Core->FlushNow(Peer);
            }

            HRESULT STDMETHODCALLTYPE
            AttachPartitionClient(
                _In_ UINT64 UniqueId,
                _In_ const GUID *Partition,
                _In_ UINT32 ClientPeer,
                _Out_ UINT32 *PeerId) override
            {
                if (!Partition || !PeerId)
                    return E_POINTER;
                CM_ENTER(m_Core->Owner(), Gen::V2);
                return m_Core->AttachClient(UniqueId, ClientPeer, PeerId);
            }

            HRESULT STDMETHODCALLTYPE
            AttachClient(
                _In_ UINT64 UniqueId,
                _In_ UINT32 ClientPeer,
                _Out_ UINT32 *PeerId) override
            {
                if (!PeerId)
                    return E_POINTER;
                CM_ENTER(m_Core->Owner(), Gen::V2);
                return m_Core->AttachClient(UniqueId, ClientPeer, PeerId);
            }

        private:
            ~ConversationFace() override
            {
                m_Core->Dispose();
            }

            Ref<Conversation> m_Core;
        };

        class ConversationFaceV1 final : public IConversationV1, public IConversationServerV1, public FaceRefs
        {
        public:
            explicit ConversationFaceV1(
                _In_ Conversation *Core) : m_Core(Core)
            {
            }

            HRESULT STDMETHODCALLTYPE
            QueryInterface(
                _In_ REFIID Iid,
                _Outptr_ void **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_Conversation))
                    *Out = static_cast<IConversationV1 *>(this);
                else if (IsEqualIID(Iid, IID_ConversationServer) && m_Core->IsServer())
                    *Out = static_cast<IConversationServerV1 *>(this);
                else
                    return E_NOINTERFACE;
                AddRefCore();
                return S_OK;
            }

            CM_REFCOUNT

            HRESULT STDMETHODCALLTYPE
            AllocateItemForPeer(
                _In_ UINT32 Peer,
                _In_opt_ void *Data,
                _Out_opt_ UINT32 *Item) override
            {
                CM_ENTER(m_Core->Owner(), Gen::V1);
                return m_Core->Allocate(Peer, Data, Item);
            }

            HRESULT STDMETHODCALLTYPE
            SetItemData(
                _In_ UINT32 Peer,
                _In_ UINT32 Item,
                _In_opt_ void *Data) override
            {
                CM_ENTER(m_Core->Owner(), Gen::V1);
                return m_Core->SetData(Peer, Item, Data);
            }

            HRESULT STDMETHODCALLTYPE
            RemoveItem(
                _In_ UINT32 Peer,
                _In_ UINT32 Item,
                _In_ bool Ack,
                _Out_opt_ void **Data) override
            {
                CM_ENTER(m_Core->Owner(), Gen::V1);
                return m_Core->Remove(Peer, Item, Ack, Data);
            }

            HRESULT STDMETHODCALLTYPE
            GetItem(
                _In_ UINT32 Peer,
                _In_ UINT32 Item,
                _Out_ void **Data) override
            {
                CM_ENTER(m_Core->Owner(), Gen::V1);
                return m_Core->Get(Peer, Item, Data);
            }

            HRESULT STDMETHODCALLTYPE
            Send(
                _In_ UINT32 Peer,
                _In_ UINT32 Item,
                _In_reads_bytes_opt_(Size) void *Data,
                _In_ UINT32 Size) override
            {
                CM_ENTER(m_Core->Owner(), Gen::V1);
                return m_Core->SendItem(Peer, Item, Data, Size);
            }

            HRESULT STDMETHODCALLTYPE
            EnumerateItems(
                _In_ UINT32 Peer,
                _In_opt_ ITEM_ENUM_FN Callback,
                _In_opt_ void *Data) override
            {
                CM_ENTER(m_Core->Owner(), Gen::V1);
                return m_Core->EnumerateV1(Peer, Callback, Data);
            }

            HRESULT STDMETHODCALLTYPE
            FlushItemDeletion(
                _In_ UINT32 Peer,
                _In_ UINT32 Item,
                _In_ bool Ack) override
            {
                CM_ENTER(m_Core->Owner(), Gen::V1);
                return m_Core->FlushDeletion(Peer, Item, Ack);
            }

            HRESULT STDMETHODCALLTYPE
            AttachClient(
                _In_ UINT32 First,
                _In_ UINT32 Second) override
            {
                CM_ENTER(m_Core->Owner(), Gen::V1);
                return m_Core->AttachClientV1(First, Second);
            }

        private:
            ~ConversationFaceV1() override
            {
                m_Core->Dispose();
            }

            Ref<Conversation> m_Core;
        };

        /* Join paths */

        HRESULT
        CheckJoin(
            _In_ const JOIN_REQUEST &Request,
            _In_ bool Settings)
        {
            if (!Request.Name || !Request.Name[0])
                return E_POINTER;
            if (!Request.Host)
                return E_POINTER;
            if (!Settings)
                return S_OK;
            if (!Request.Owner || (Request.Owner & ~3u))
                return E_INVALIDARG;
            if (Request.Style >= 3)
                return E_INVALIDARG;
            if (Request.Mode == ModeManual && (Request.Owner == 3 || Request.Style != StylePersistent))
                return InvalidOperation(Gen::V2);
            return S_OK;
        }

        HRESULT
        StartConversation(
            _In_ Context *Owner,
            _In_ const JOIN_REQUEST &Request,
            _In_ const PLACE &Where,
            _In_ UINT32 Role,
            _Outptr_result_maybenull_ IUnknown **Out,
            _Out_opt_ Ref<Conversation> *Made)
        {
            Conversation *Core = new (std::nothrow) Conversation(Owner, Request.Layout, Role, Request.Host);
            if (!Core)
                return E_OUTOFMEMORY;
            Ref<Conversation> Keep = Ref<Conversation>::Adopt(Core);

            HRESULT Status = Role == RoleServer ? Core->OpenServer(Request, Where) : Core->OpenClient(Request, Where);
            if (FAILED(Status))
            {
                Core->Dispose();
                return Status;
            }

            IUnknown *Face;
            if (Request.Layout == Gen::V1)
            {
                ConversationFaceV1 *Object = new (std::nothrow) ConversationFaceV1(Core);
                Face = Object ? static_cast<IConversationV1 *>(Object) : nullptr;
            }
            else
            {
                ConversationFace *Object = new (std::nothrow) ConversationFace(Core);
                Face = Object ? static_cast<IConversation *>(Object) : nullptr;
            }
            if (!Face)
            {
                Core->Dispose();
                return E_OUTOFMEMORY;
            }

            Core->Remember();
            if (Made)
                *Made = Keep;
            if (Out)
                *Out = Face;
            else
                Face->Release();
            return S_OK;
        }

        HRESULT
        JoinAsServer(
            _In_ Context *Owner,
            _In_ const JOIN_REQUEST &Request,
            _Outptr_ IUnknown **Out)
        {
            Ref<Conversation> Core;
            PLACE Where;
            HRESULT Status;

            if (!Request.PeerId || !Out)
                return E_POINTER;
            *Out = nullptr;

            Status = LocateScope(Request.Scope, Gen::V2, Request.Name ? Request.Name : L"", &Where);
            if (FAILED(Status))
                return Status;
            Status = CheckJoin(Request, true);
            if (FAILED(Status))
                return Status;

            const UINT32 Kind = Request.Scope.Kind;
            if (Request.Bound && Kind == ScopeNone)
                return E_INVALIDARG;
            if (!Request.Bound && Kind != ScopeNone)
                return E_INVALIDARG;
            if (Kind == ScopeReversePort)
                return E_INVALIDARG;
            if (Request.Bound && (Request.Bound->Kind() == 1) != (Kind == ScopePartition))
                return E_INVALIDARG;

            Status = StartConversation(Owner, Request, Where, RoleServer, Out, &Core);
            if (FAILED(Status))
                return Status;
            *Request.PeerId = Core->LocalPeer();
            return S_OK;
        }

        HRESULT
        JoinAsClient(
            _In_ Context *Owner,
            _In_ const JOIN_REQUEST &Request,
            _Outptr_result_maybenull_ IUnknown **Out)
        {
            Ref<Conversation> Core;
            PLACE Where;
            HRESULT Status;
            const bool Eager = Request.Method == JoinEagerClient;

            if (!Request.PeerId || (!Out && !Eager))
                return E_POINTER;
            if (Request.Method != JoinClient && !Request.UniqueId)
                return E_POINTER;
            if (Out)
                *Out = nullptr;
            *Request.PeerId = 0;
            if (Request.UniqueId)
                *Request.UniqueId = 0;

            if (Eager && Request.Style != StylePersistent && Request.Style != StyleMultiple)
                return E_INVALIDARG;
            Status = CheckJoin(Request, Eager);
            if (FAILED(Status))
                return Status;
            Status = LocateScope(Request.Scope, Gen::V2, Request.Name, &Where);
            if (FAILED(Status))
                return Status;

            Status = StartConversation(Owner, Request, Where, RoleClient, Out, &Core);
            if (FAILED(Status))
                return Status;
            *Request.PeerId = Core->LocalPeer();
            if (Request.UniqueId)
                *Request.UniqueId = Core->Unique();
            return S_OK;
        }

        HRESULT
        CreateV1(
            _In_ Context *Owner,
            _In_ const JOIN_REQUEST &Request,
            _Outptr_ IUnknown **Out)
        {
            PLACE Where;
            HRESULT Status;

            if (!Out)
                return E_POINTER;
            *Out = nullptr;
            if (Request.Scope.Kind == ScopeReversePort)
                return E_INVALIDARG;

            if (!Request.Name || !Request.Name[0])
                return E_POINTER;
            if (!Request.Host)
                return E_POINTER;
            if (!Request.Bound)
                return E_POINTER;
            if (!Request.Owner || (Request.Owner & ~3u))
                return E_INVALIDARG;
            if (Request.Style >= 2)
                return E_INVALIDARG;
            if (Request.Owner == 3 && Request.Mode == ModeManual)
                return InvalidOperation(Gen::V1);

            Status = LocateScope(Request.Scope, Gen::V1, Request.Name, &Where);
            if (FAILED(Status))
                return Status;
            return StartConversation(Owner, Request, Where, RoleServer, Out, nullptr);
        }

        HRESULT
        ConnectV1(
            _In_ Context *Owner,
            _In_ const JOIN_REQUEST &Request,
            _Outptr_ IUnknown **Out)
        {
            Ref<Conversation> Core;
            PLACE Where;
            HRESULT Status;

            if (!Out || !Request.PeerId || !Request.HubItem)
                return E_POINTER;
            *Out = nullptr;
            *Request.PeerId = 0;
            *Request.HubItem = 0;

            if (!Request.Name || !Request.Name[0])
                return E_POINTER;
            if (!Request.Host)
                return E_POINTER;

            Status = LocateScope(Request.Scope, Gen::V1, Request.Name, &Where);
            if (FAILED(Status))
                return Status;
            Status = StartConversation(Owner, Request, Where, RoleClient, Out, &Core);
            if (FAILED(Status))
                return Status;
            *Request.PeerId = Core->LocalPeer();
            *Request.HubItem = Core->HubItemOut();
            return S_OK;
        }
    }

    void
    ConversationContextGone(
        _In_ Context *Owner)
    {
        std::vector<Ref<Conversation>> Ending;

        /* The thread is ending: its conversations lose their peers but stay until released */
        if (!DirectoryInstance)
            return;
        {
            Directory &Book = SharedBook();
            Hold Guard(Book.Guard);
            for (Conversation *Item : Book.Live)
            {
                if (Item->Owner() == Owner)
                    Ending.emplace_back(Item);
            }
        }
        for (const Ref<Conversation> &Item : Ending)
            Item->ContextGone();
    }

    HRESULT
    JoinConversation(
        _In_ Context *Owner,
        _In_ const JOIN_REQUEST &Request,
        _Outptr_ IUnknown **Out)
    {
        switch (Request.Method)
        {
            case JoinServer:
            case JoinNamedServer:
                return JoinAsServer(Owner, Request, Out);

            case JoinClient:
            case JoinManualClient:
            case JoinEagerClient:
                return JoinAsClient(Owner, Request, Out);

            case JoinCreateV1:
                return CreateV1(Owner, Request, Out);

            case JoinConnectV1:
                return ConnectV1(Owner, Request, Out);
        }

        if (Out)
            *Out = nullptr;
        return E_INVALIDARG;
    }
}
