/*
 * PROJECT:     ReactOS Core Messaging
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Window ID managers and validator of the 14393 build
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "registrar.hpp"
#include "faces.hpp"

/*
 * An ID is a slot index (bits 0..11), a reuse counter (bits 12..20) and a group number with
 * bit 9 set (bits 22..31), so every ID has bit 31 set.
 */

namespace cm
{
    namespace
    {
        constexpr ULONG GroupLimit = 512;
        constexpr ULONG GroupSlots = 4096;
        constexpr ULONG ProcessQuota = 1000;
        constexpr UINT32 GroupFlag = 0x200;
        constexpr UINT64 IdLayout = 0x00090000000C000Aull;
        constexpr UINT32 InfoSize = sizeof(WINDOW_INFO);
        constexpr UINT32 InfoFields = 3;

        struct WINDOW_SLOT
        {
            UINT32 Thread;
            UINT32 Process;
            UINT32 Mask;
            UINT32 Value;
            USHORT Unique;
            bool Used;
        };

        struct WINDOW_GROUP
        {
            std::vector<WINDOW_SLOT> Slots;
            ULONG Used = 0;
            ULONG Hint = 0;
        };

        struct WINDOW_STORE
        {
            std::map<ULONG, WINDOW_GROUP> Groups;
            std::map<UINT32, ULONG> Counts;
        };

        SRWLOCK WindowLock = SRWLOCK_INIT;
        WINDOW_STORE *Windows;

        void
        Protocol(
            _Out_ REG_REPLY *Reply,
            _In_ UINT32 Code)
        {
            Reply->Status = Result(RProtocol);
            Reply->Protocol = Code;
        }

        /* WindowLock held */
        WINDOW_SLOT *
        LookupSlot(
            _In_ UINT32 Id)
        {
            const ULONG Group = (Id >> 22) & (GroupLimit - 1);
            const ULONG Index = Id & (GroupSlots - 1);
            const USHORT Unique = static_cast<USHORT>((Id >> 12) & 0x1FF);

            auto Found = Windows->Groups.find(Group);
            if (Found == Windows->Groups.end())
                return nullptr;
            WINDOW_SLOT &Slot = Found->second.Slots[Index];
            if (!Slot.Used || Slot.Unique != Unique)
                return nullptr;
            return &Slot;
        }

        void
        ReleaseCount(
            _In_ UINT32 ProcessId)
        {
            auto Count = Windows->Counts.find(ProcessId);
            if (Count == Windows->Counts.end())
                return;
            if (Count->second > 1)
                Count->second -= 1;
            else
                Windows->Counts.erase(Count);
        }

        /* Frees one ID; the group goes away once empty, unless it is the last one */
        void
        FreeId(
            _In_ UINT32 Id)
        {
            const ULONG Group = (Id >> 22) & (GroupLimit - 1);
            auto Found = Windows->Groups.find(Group);
            WINDOW_SLOT &Slot = Found->second.Slots[Id & (GroupSlots - 1)];

            ReleaseCount(Slot.Process);
            Slot.Used = false;
            Slot.Mask = 0;
            Slot.Value = 0;
            Slot.Process = 0;
            Slot.Thread = 0;
            Found->second.Used -= 1;
            if (!Found->second.Used && Windows->Groups.size() > 1)
                Windows->Groups.erase(Found);
        }

        HRESULT
        AllocateId(
            _In_ UINT32 ProcessId,
            _In_ UINT32 ThreadId,
            _Out_ UINT32 *Id)
        {
            ULONG Group = GroupLimit;
            for (const auto &Entry : Windows->Groups)
            {
                if (Entry.second.Used < GroupSlots)
                {
                    Group = Entry.first;
                    break;
                }
            }

            /* A new group is only taken once all the others are full */
            if (Group == GroupLimit)
            {
                for (ULONG Candidate = 0; Candidate < GroupLimit; Candidate += 1)
                {
                    if (!Windows->Groups.count(Candidate))
                    {
                        Group = Candidate;
                        break;
                    }
                }
                if (Group == GroupLimit)
                    return Result(ROutOfResources);
                Windows->Groups[Group].Slots.resize(GroupSlots);
            }

            WINDOW_GROUP &Owner = Windows->Groups[Group];
            for (ULONG Step = 0; Step < GroupSlots; Step += 1)
            {
                const ULONG Index = (Owner.Hint + Step) % GroupSlots;
                WINDOW_SLOT &Slot = Owner.Slots[Index];
                if (Slot.Used)
                    continue;

                Slot.Used = true;
                Slot.Unique = static_cast<USHORT>((Slot.Unique + 1) & 0x1FF);
                Slot.Process = ProcessId;
                Slot.Thread = ThreadId;
                Slot.Mask = 0;
                Slot.Value = 0;
                Owner.Used += 1;
                Owner.Hint = (Index + 1) % GroupSlots;
                Windows->Counts[ProcessId] += 1;
                *Id = Index | (static_cast<UINT32>(Slot.Unique) << 12) | ((GroupFlag | Group) << 22);
                return S_OK;
            }
            return Result(ROutOfResources);
        }

        /* Frees every ID that matches; ThreadId 0 takes all of the process */
        void
        DropIds(
            _In_ UINT32 ProcessId,
            _In_ UINT32 ThreadId)
        {
            SlimHold Guard(WindowLock);
            if (!Windows)
                return;

            std::vector<UINT32> Gone;
            for (const auto &Entry : Windows->Groups)
            {
                for (ULONG Index = 0; Index < GroupSlots; Index += 1)
                {
                    const WINDOW_SLOT &Slot = Entry.second.Slots[Index];
                    if (Slot.Used && Slot.Process == ProcessId && (!ThreadId || Slot.Thread == ThreadId))
                        Gone.push_back(Index | (static_cast<UINT32>(Slot.Unique) << 12) | ((GroupFlag | Entry.first) << 22));
                }
            }
            for (UINT32 Id : Gone)
                FreeId(Id);
        }

        /* Count rules of a property list, checked in the caller's process */
        HRESULT
        CheckProperties(
            _In_ int Count,
            _In_reads_opt_(Count) const WINDOW_PROPERTY *Properties,
            _In_ bool AllowNone,
            _In_ int Limit)
        {
            if (Count < 0 || Count > Limit || (!Count && !AllowNone))
                return E_INVALIDARG;
            if (Count && !Properties)
                return E_POINTER;
            for (int Index = 0; Index < Count; Index += 1)
            {
                if (Properties[Index].Id != 0)
                    return E_INVALIDARG;
            }
            return S_OK;
        }

        HRESULT
        WindowCall(
            _In_ UINT32 Op,
            _In_ UINT32 Flags,
            _In_ UINT32 ProcessId,
            _In_ UINT32 ThreadId,
            _In_ UINT32 Id,
            _In_ int Count,
            _In_reads_opt_(Count) const WINDOW_PROPERTY *Properties,
            _Out_ REG_REPLY *Reply)
        {
            REG_REQUEST *Request = static_cast<REG_REQUEST *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(REG_REQUEST)));
            if (!Request)
                FailFast(E_OUTOFMEMORY);
            Request->Op = Op;
            Request->Flags = Flags;
            Request->ProcessId = ProcessId;
            Request->ThreadId = ThreadId;
            Request->WindowId = Id;
            Request->Count = Count;
            if (Count > 0 && Properties)
                CopyMemory(Request->Properties, Properties, Count * sizeof(*Properties));
            RegistrarCall(Request, Reply);
            HeapFree(GetProcessHeap(), 0, Request);
            return Reply->Status;
        }

        HRESULT
        ReadProperties(
            _In_ UINT32 Flags,
            _In_ UINT32 Id,
            _In_ int Count,
            _Inout_updates_opt_(Count) WINDOW_PROPERTY *Properties,
            _Out_opt_ UINT32 *Found)
        {
            if (!Found)
                return E_POINTER;
            *Found = 0;
            HRESULT Status = CheckProperties(Count, Properties, false, PropertyLimit);
            if (FAILED(Status))
                return Status;

            REG_REPLY Reply;
            Status = WindowCall(RegWindowGet, Flags, 0, 0, Id, Count, Properties, &Reply);
            if (FAILED(Status))
                return Status;
            for (int Index = 0; Index < Count; Index += 1)
            {
                if (Reply.Found & (1u << Index))
                    Properties[Index].Value = Reply.Properties[Index].Value;
            }
            *Found = Reply.Found;
            return S_OK;
        }

        HRESULT
        ReadInfo(
            _In_ UINT32 Flags,
            _In_ UINT32 Id,
            _Inout_opt_ WINDOW_INFO *Info)
        {
            if (!Info)
                return E_POINTER;
            if (Info->Size != InfoSize)
                return E_INVALIDARG;

            REG_REPLY Reply;
            HRESULT Status = WindowCall(RegWindowInfo, Flags, 0, 0, Id, 0, nullptr, &Reply);
            if (SUCCEEDED(Status))
                *Info = Reply.Info;
            return Status;
        }

        /* Manager a client process uses for its own windows */
        class ClientWindowIds final : public IClientWindowIdsV1, private FaceRefs
        {
        public:
            explicit ClientWindowIds(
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
                if (!IsEqualIID(Iid, IID_IUnknown) && !IsEqualIID(Iid, IID_ClientWindowIds))
                    return E_NOINTERFACE;
                *Out = static_cast<IClientWindowIdsV1 *>(this);
                AddRef();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            GetIDLayout(
                _Out_ UINT64 *Layout) override
            {
                if (!Layout)
                    return E_POINTER;
                *Layout = IdLayout;
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            AllocateWindowID(
                _In_ int Count,
                _In_reads_opt_(Count) WINDOW_PROPERTY *Properties,
                _Out_ UINT32 *Id) override
            {
                if (!Id)
                    return E_POINTER;
                *Id = 0;
                HRESULT Status = CheckProperties(Count, Properties, true, 1);
                if (FAILED(Status))
                    return Status;

                REG_REPLY Reply;
                Status = WindowCall(RegWindowAllocate, 0, 0, m_Owner->ThreadId(), 0, Count, Properties, &Reply);
                if (Status == Result(ROutOfResources))
                    return E_CM_CLR_INVALIDOP;
                if (SUCCEEDED(Status))
                    *Id = Reply.Value;
                return Status;
            }

            HRESULT STDMETHODCALLTYPE
            FreeWindowID(
                _In_ UINT32 Id) override
            {
                REG_REPLY Reply;
                return WindowCall(RegWindowFree, 0, 0, 0, Id, 0, nullptr, &Reply);
            }

            HRESULT STDMETHODCALLTYPE
            GetWindowIDInfo(
                _In_ UINT32 Id,
                _Inout_ WINDOW_INFO *Info) override
            {
                return ReadInfo(0, Id, Info);
            }

            HRESULT STDMETHODCALLTYPE
            GetWindowIDProperties(
                _In_ UINT32 Id,
                _In_ int Count,
                _Inout_updates_(Count) WINDOW_PROPERTY *Properties,
                _Out_ UINT32 *Found) override
            {
                return ReadProperties(0, Id, Count, Properties, Found);
            }

            HRESULT STDMETHODCALLTYPE
            SetWindowIDProperties(
                _In_ UINT32 Id,
                _In_ int Count,
                _In_reads_(Count) WINDOW_PROPERTY *Properties) override
            {
                return Change(RegWindowSet, Id, Count, Properties);
            }

            HRESULT STDMETHODCALLTYPE
            ClearWindowIDProperties(
                _In_ UINT32 Id,
                _In_ int Count,
                _In_reads_(Count) WINDOW_PROPERTY *Properties) override
            {
                return Change(RegWindowClear, Id, Count, Properties);
            }

        private:
            ~ClientWindowIds() override = default;

            HRESULT
            Change(
                _In_ UINT32 Op,
                _In_ UINT32 Id,
                _In_ int Count,
                _In_reads_opt_(Count) WINDOW_PROPERTY *Properties)
            {
                HRESULT Status = CheckProperties(Count, Properties, false, 1);
                if (FAILED(Status))
                    return Status;
                REG_REPLY Reply;
                return WindowCall(Op, 0, 0, 0, Id, Count, Properties, &Reply);
            }

            Ref<Context> m_Owner;
        };

        /* Manager the window system uses for any process */
        class SystemWindowIds final : public ISystemWindowIdsV1, private FaceRefs
        {
        public:
            CM_REFCOUNT

            HRESULT STDMETHODCALLTYPE
            QueryInterface(
                _In_ REFIID Iid,
                _Outptr_ void **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                if (!IsEqualIID(Iid, IID_IUnknown) && !IsEqualIID(Iid, IID_SystemWindowIds))
                    return E_NOINTERFACE;
                *Out = static_cast<ISystemWindowIdsV1 *>(this);
                AddRef();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            AllocateWindowID(
                _In_ UINT32 ProcessId,
                _In_ UINT32 ThreadId,
                _In_ int Count,
                _In_reads_opt_(Count) WINDOW_PROPERTY *Properties,
                _Out_ UINT32 *Id) override
            {
                if (!Id)
                    return E_POINTER;
                *Id = 0;
                HRESULT Status = CheckProperties(Count, Properties, true, 1);
                if (FAILED(Status))
                    return Status;

                REG_REPLY Reply;
                Status = WindowCall(RegWindowAllocate, RegFlagSystemManager, ProcessId, ThreadId, 0, Count, Properties, &Reply);
                if (FAILED(Status))
                    return E_CM_CLR_INVALIDOP;
                *Id = Reply.Value;
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            FreeWindowID(
                _In_ UINT32 Id) override
            {
                REG_REPLY Reply;
                return WindowCall(RegWindowFree, RegFlagSystemManager, 0, 0, Id, 0, nullptr, &Reply);
            }

            HRESULT STDMETHODCALLTYPE
            GetWindowIDInfo(
                _In_ UINT32 Id,
                _Inout_ WINDOW_INFO *Info) override
            {
                return ReadInfo(RegFlagSystemManager, Id, Info);
            }

            HRESULT STDMETHODCALLTYPE
            GetWindowIDProperties(
                _In_ UINT32 Id,
                _In_ int Count,
                _Inout_updates_(Count) WINDOW_PROPERTY *Properties,
                _Out_ UINT32 *Found) override
            {
                return ReadProperties(RegFlagSystemManager, Id, Count, Properties, Found);
            }

        private:
            ~SystemWindowIds() override = default;
        };

        class WindowValidator final : public IWindowValidatorV1, private FaceRefs
        {
        public:
            CM_REFCOUNT

            HRESULT STDMETHODCALLTYPE
            QueryInterface(
                _In_ REFIID Iid,
                _Outptr_ void **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                if (!IsEqualIID(Iid, IID_IUnknown) && !IsEqualIID(Iid, IID_WindowValidator))
                    return E_NOINTERFACE;
                *Out = static_cast<IWindowValidatorV1 *>(this);
                AddRef();
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE
            ValidateWindowId(
                _In_ UINT32 Id) override
            {
                REG_REPLY Reply;
                return WindowCall(RegWindowValidate, 0, 0, 0, Id, 0, nullptr, &Reply);
            }

            HRESULT STDMETHODCALLTYPE
            ValidateWindowIdAndOwner(
                _In_ UINT32 Id,
                _In_ UINT32 ProcessId) override
            {
                REG_REPLY Reply;
                return WindowCall(RegWindowValidate, RegFlagCheckOwner, ProcessId, 0, Id, 0, nullptr, &Reply);
            }

        private:
            ~WindowValidator() override = default;
        };

        /* Managers handed out per context, so each thread gets the same object back */
        struct CACHED_MANAGERS
        {
            UINT64 Tag;
            IUnknown *Client;
            IUnknown *System;
        };

        SRWLOCK CacheLock = SRWLOCK_INIT;
        std::vector<CACHED_MANAGERS> *Cache;

        HRESULT
        CachedManager(
            _In_ bool System,
            _Outptr_ IUnknown **Out)
        {
            Context *Current = Context::Current();
            if (!Current)
                return E_CM_CLR_INVALIDOP;
            Ref<Context> Owner(Current);
            const UINT64 Tag = Owner->Tag();

            SlimHold Guard(CacheLock);
            if (!Cache)
                Cache = new (std::nothrow) std::vector<CACHED_MANAGERS>();
            if (!Cache)
                return E_OUTOFMEMORY;

            CACHED_MANAGERS *Entry = nullptr;
            for (auto &Item : *Cache)
            {
                if (Item.Tag == Tag)
                {
                    Entry = &Item;
                    break;
                }
            }
            if (!Entry)
            {
                Cache->push_back(CACHED_MANAGERS{ Tag, nullptr, nullptr });
                Entry = &Cache->back();
            }

            IUnknown *&Slot = System ? Entry->System : Entry->Client;
            if (!Slot)
            {
                if (System)
                    Slot = static_cast<ISystemWindowIdsV1 *>(new (std::nothrow) SystemWindowIds());
                else
                    Slot = static_cast<IClientWindowIdsV1 *>(new (std::nothrow) ClientWindowIds(Owner.Get()));
                if (!Slot)
                    return E_OUTOFMEMORY;
            }
            Slot->AddRef();
            *Out = Slot;
            return S_OK;
        }
    }

    void
    WindowStoreRun(
        _In_ const REG_REQUEST &Request,
        _In_ const REG_CALLER &Caller,
        _Inout_ REG_REPLY *Reply)
    {
        const bool System = (Request.Flags & RegFlagSystemManager) != 0;

        SlimHold Guard(WindowLock);
        if (!Windows)
            Windows = new (std::nothrow) WINDOW_STORE();
        if (!Windows)
        {
            Reply->Status = E_OUTOFMEMORY;
            return;
        }

        if (Request.Op == RegWindowAllocate)
        {
            if (Request.Count < 0 || Request.Count > 1)
            {
                Protocol(Reply, ProtocolManyProperties);
                return;
            }
            if (Request.Count == 1 && Request.Properties[0].Id != 0)
            {
                Protocol(Reply, ProtocolBadProperty);
                return;
            }

            const UINT32 ProcessId = System ? Request.ProcessId : Caller.ProcessId;
            auto Count = Windows->Counts.find(ProcessId);
            if (Count != Windows->Counts.end() && Count->second >= ProcessQuota)
            {
                Protocol(Reply, ProtocolWindowLimit);
                return;
            }

            UINT32 Id;
            Reply->Status = AllocateId(ProcessId, Request.ThreadId, &Id);
            if (FAILED(Reply->Status))
                return;
            if (Request.Count == 1)
            {
                WINDOW_SLOT *Slot = LookupSlot(Id);
                Slot->Value = Request.Properties[0].Value;
                Slot->Mask |= 1;
            }
            Reply->Value = Id;
            return;
        }

        if (!(Request.WindowId & 0x80000000))
        {
            if (Request.Op == RegWindowValidate)
                Reply->Status = Result(RInvalidHandle);
            else
                Protocol(Reply, ProtocolBadWindowId);
            return;
        }

        if (Request.Op == RegWindowGet || Request.Op == RegWindowSet || Request.Op == RegWindowClear)
        {
            const int Limit = Request.Op == RegWindowGet ? static_cast<int>(PropertyLimit) : 1;
            if (Request.Count < 1)
            {
                Protocol(Reply, ProtocolNoProperty);
                return;
            }
            if (Request.Count > Limit)
            {
                Protocol(Reply, ProtocolManyProperties);
                return;
            }
            for (int Index = 0; Index < Request.Count; Index += 1)
            {
                if (Request.Properties[Index].Id != 0)
                {
                    Protocol(Reply, ProtocolBadProperty);
                    return;
                }
            }
        }

        WINDOW_SLOT *Slot = LookupSlot(Request.WindowId);
        if (!Slot)
        {
            Reply->Status = Result(RInvalidHandle);
            return;
        }

        switch (Request.Op)
        {
            case RegWindowFree:
                if (!System && Slot->Process != Caller.ProcessId)
                {
                    Reply->Status = Result(RNotOwner);
                    return;
                }
                FreeId(Request.WindowId);
                return;

            case RegWindowInfo:
                Reply->Info.Size = InfoSize;
                Reply->Info.Fields = InfoFields;
                Reply->Info.ProcessId = Slot->Process;
                Reply->Info.ThreadId = Slot->Thread;
                return;

            case RegWindowGet:
                for (int Index = 0; Index < Request.Count; Index += 1)
                {
                    if (Slot->Mask & (1u << Request.Properties[Index].Id))
                    {
                        Reply->Properties[Index].Value = Slot->Value;
                        Reply->Found |= 1u << Index;
                    }
                }
                return;

            case RegWindowSet:
            case RegWindowClear:
                if (Slot->Process != Caller.ProcessId)
                {
                    Reply->Status = Result(RNotOwner);
                    return;
                }
                if (Request.Op == RegWindowSet)
                {
                    Slot->Value = Request.Properties[0].Value;
                    Slot->Mask |= 1;
                }
                else
                {
                    Slot->Value = 0;
                    Slot->Mask &= ~1u;
                }
                return;

            case RegWindowValidate:
                if ((Request.Flags & RegFlagCheckOwner) && Slot->Process != Request.ProcessId)
                    Reply->Status = Result(RNotOwner);
                return;
        }
        Protocol(Reply, ProtocolBadWindowId);
    }

    void
    WindowStoreThreadGone(
        _In_ UINT32 ProcessId,
        _In_ UINT32 ThreadId)
    {
        if (ThreadId)
            DropIds(ProcessId, ThreadId);
    }

    void
    WindowStoreProcessGone(
        _In_ UINT32 ProcessId)
    {
        DropIds(ProcessId, 0);
    }

    void
    WindowContextGone(
        _In_ UINT64 Tag)
    {
        CACHED_MANAGERS Gone = {};
        {
            SlimHold Guard(CacheLock);
            if (!Cache)
                return;
            for (auto Entry = Cache->begin(); Entry != Cache->end(); ++Entry)
            {
                if (Entry->Tag == Tag)
                {
                    Gone = *Entry;
                    Cache->erase(Entry);
                    break;
                }
            }
        }
        if (Gone.Client)
            Gone.Client->Release();
        if (Gone.System)
            Gone.System->Release();
    }
}

using namespace cm;

extern "C"
HRESULT
WINAPI
CoreUICreateClientWindowIDManager(
    _Outptr_ IUnknown **Out)
{
    if (!Out)
        return E_POINTER;
    *Out = nullptr;
    return CachedManager(false, Out);
}

extern "C"
HRESULT
WINAPI
CoreUICreateSystemWindowIDManager(
    _Outptr_ IUnknown **Out)
{
    if (!Out)
        return E_POINTER;
    *Out = nullptr;
    return CachedManager(true, Out);
}

extern "C"
HRESULT
WINAPI
CoreUICreateWindowValidator(
    _Outptr_ IUnknown **Out)
{
    if (!Out)
        return E_POINTER;
    *Out = nullptr;

    WindowValidator *Made = new (std::nothrow) WindowValidator();
    if (!Made)
        return E_OUTOFMEMORY;
    HRESULT Status = Made->QueryInterface(IID_WindowValidator, reinterpret_cast<void **>(Out));
    Made->Release();
    return Status;
}
