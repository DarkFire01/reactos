/*
 * PROJECT:     ReactOS Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Base classes for runtime objects and activation factories
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>
#include <new>
#include <span>
#include <type_traits>
#include <utility>
#include <objbase.h>
#include <inspectable.h>
#include <activation.h>
#include <weakreference.h>
#include <rt/comptr.hpp>
#include <rt/string.hpp>

namespace rt
{
    /* Objects alive in this module, for DllCanUnloadNow */
    inline std::atomic<long> ObjectCount{ 0 };

    class WeakBlock;

    /*
     * Reference count word of an object. Until someone asks for a weak reference it is the plain strong
     * count; after that it holds a tagged pointer to a WeakBlock that owns the strong count, so a weak
     * reference never touches the object's memory once the object is gone.
     */
    class ReferenceCount
    {
    public:
        static constexpr std::uintptr_t BlockTag = std::uintptr_t(1) << (sizeof(std::uintptr_t) * 8 - 1);

        std::uint32_t AddRef() noexcept;
        std::uint32_t Release() noexcept;
        WeakBlock *Block(IInspectable *Owner) noexcept;

        ~ReferenceCount();

    private:
        static bool IsBlock(std::uintptr_t Value) noexcept { return (Value & BlockTag) != 0; }
        static WeakBlock *Decode(std::uintptr_t Value) noexcept { return reinterpret_cast<WeakBlock *>(Value << 1); }
        static std::uintptr_t Encode(WeakBlock *Block) noexcept { return (reinterpret_cast<std::uintptr_t>(Block) >> 1) | BlockTag; }

        std::atomic<std::uintptr_t> m_Value{ 1 };
    };

    class WeakBlock final : public IWeakReference
    {
    public:
        WeakBlock(
            IInspectable *Owner,
            std::uint32_t Strong) noexcept : m_Owner(Owner), m_Strong(Strong)
        {
        }

        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, __uuidof(IWeakReference)) || IsEqualIID(Iid, IID_IAgileObject))
            {
                *Object = static_cast<IWeakReference *>(this);
                AddRef();
                return S_OK;
            }
            *Object = nullptr;
            return E_NOINTERFACE;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return m_Weak.fetch_add(1) + 1; }

        STDMETHODIMP_(ULONG)
        Release() override
        {
            const std::uint32_t Remaining = m_Weak.fetch_sub(1) - 1;
            if (Remaining == 0)
                delete this;
            return Remaining;
        }

        /* A strong reference only while the object still has one, so a dying object is never revived */
        STDMETHODIMP
        Resolve(
            REFIID Iid,
            IInspectable **Object) override
        {
            if (!Object)
                return E_POINTER;
            *Object = nullptr;

            std::uint32_t Count = m_Strong.load();
            while (Count != 0)
            {
                if (m_Strong.compare_exchange_weak(Count, Count + 1))
                {
                    const HRESULT Result = m_Owner->QueryInterface(Iid, reinterpret_cast<void **>(Object));
                    m_Owner->Release();
                    return Result;
                }
            }
            return S_OK;
        }

        std::uint32_t AddStrong() noexcept { return m_Strong.fetch_add(1) + 1; }
        void SetStrong(std::uint32_t Count) noexcept { m_Strong.store(Count); }
        std::uint32_t ReleaseStrong() noexcept { return m_Strong.fetch_sub(1) - 1; }

    private:
        IInspectable *m_Owner;
        std::atomic<std::uint32_t> m_Strong;
        /* One weak reference belongs to the object itself, dropped when it is destroyed */
        std::atomic<std::uint32_t> m_Weak{ 1 };
    };

    inline std::uint32_t
    ReferenceCount::AddRef() noexcept
    {
        std::uintptr_t Value = m_Value.load();

        for (;;)
        {
            if (IsBlock(Value))
                return Decode(Value)->AddStrong();
            if (m_Value.compare_exchange_weak(Value, Value + 1))
                return static_cast<std::uint32_t>(Value + 1);
        }
    }

    inline std::uint32_t
    ReferenceCount::Release() noexcept
    {
        std::uintptr_t Value = m_Value.load();

        for (;;)
        {
            if (IsBlock(Value))
                return Decode(Value)->ReleaseStrong();
            if (m_Value.compare_exchange_weak(Value, Value - 1))
                return static_cast<std::uint32_t>(Value - 1);
        }
    }

    /* Moves the strong count into a new block the first time a weak reference is wanted */
    inline WeakBlock *
    ReferenceCount::Block(
        IInspectable *Owner) noexcept
    {
        std::uintptr_t Value = m_Value.load();

        if (IsBlock(Value))
            return Decode(Value);

        WeakBlock *Created = new (std::nothrow) WeakBlock(Owner, static_cast<std::uint32_t>(Value));
        if (!Created)
            return nullptr;

        for (;;)
        {
            if (IsBlock(Value))
            {
                Created->Release();
                return Decode(Value);
            }
            Created->SetStrong(static_cast<std::uint32_t>(Value));
            if (m_Value.compare_exchange_weak(Value, Encode(Created)))
                return Created;
        }
    }

    inline ReferenceCount::~ReferenceCount()
    {
        const std::uintptr_t Value = m_Value.load();
        if (IsBlock(Value))
            Decode(Value)->Release();
    }

    /* Runtime class names of generic instances; specialize for each instance a module hands out */
    template <class Interface>
    struct InterfaceName;

    template <class T, class... Rest>
    struct FirstOf
    {
        using Type = T;
    };

    /* An entry of an interface list is an interface, or a mixin implementing one and naming it as RtInterface */
    template <class T>
    struct InterfaceOf
    {
        using Type = T;
    };

    template <class T>
        requires requires { typename T::RtInterface; }
    struct InterfaceOf<T>
    {
        using Type = typename T::RtInterface;
    };

    template <class T>
    using InterfaceOfT = typename InterfaceOf<T>::Type;

    /* An interface QueryInterface answers but GetIids does not list, such as IBufferByteAccess */
    template <class I>
    struct Cloaked : I
    {
        using RtInterface = I;
        static constexpr bool RtCloaked = true;
    };

    template <class T>
    inline constexpr bool IsCloaked = requires { T::RtCloaked; };

    /* Logs the first ask this module cannot answer for each interface, leaving out COM's own probes */
    inline void
    TraceMissingInterface(
        _In_ std::wstring_view Name,
        _In_ REFIID Iid) noexcept
    {
        static constexpr BYTE ComTail[8] = { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 };
        static constexpr IID NoMarshal = { 0xecc8691b, 0xc1db, 0x4dc0, { 0x85, 0x5e, 0x65, 0xf6, 0xc5, 0x51, 0xaf, 0x49 } };
        static constexpr IID NoReentrancy = { 0x0a299774, 0x3e4e, 0xfc42, { 0x1d, 0x9d, 0x72, 0xce, 0xe1, 0x05, 0xca, 0x57 } };
        static SRWLOCK Lock = SRWLOCK_INIT;
        static IID Reported[64];
        static ULONG Count;
        WCHAR Text[160];
        size_t Length;
        bool Seen = false;

        if ((Iid.Data2 == 0 && Iid.Data3 == 0 && memcmp(Iid.Data4, ComTail, sizeof(ComTail)) == 0) ||
            IsEqualIID(Iid, IID_IAgileObject) || IsEqualIID(Iid, NoMarshal) || IsEqualIID(Iid, NoReentrancy))
        {
            return;
        }

        AcquireSRWLockExclusive(&Lock);
        for (ULONG Index = 0; Index < Count && !Seen; Index++)
            Seen = IsEqualIID(Reported[Index], Iid);
        if (!Seen && Count < ARRAYSIZE(Reported))
            Reported[Count++] = Iid;
        else
            Seen = true;
        ReleaseSRWLockExclusive(&Lock);
        if (Seen)
            return;

        Length = Name.copy(Text + 4, ARRAYSIZE(Text) - 4 - 48);
        memcpy(Text, L"rt: ", 4 * sizeof(*Text));
        memcpy(Text + 4 + Length, L" has no ", 8 * sizeof(*Text));
        Length += 12;
        Length += StringFromGUID2(Iid, Text + Length, 39) - 1;
        Text[Length++] = L'\n';
        Text[Length] = UNICODE_NULL;
        OutputDebugStringW(Text);
    }

    /* Hands out a CoTaskMemAlloc copy of an IID list for GetIids */
    inline HRESULT
    CopyIids(
        std::span<const IID> List,
        ULONG *Count,
        IID **Iids) noexcept
    {
        *Count = 0;
        *Iids = static_cast<IID *>(CoTaskMemAlloc((List.empty() ? 1 : List.size()) * sizeof(IID)));
        if (!*Iids)
            return E_OUTOFMEMORY;
        for (size_t Index = 0; Index < List.size(); Index++)
            (*Iids)[Index] = List[Index];
        *Count = static_cast<ULONG>(List.size());
        return S_OK;
    }

    /*
     * Base for runtime classes. Derived names its runtime class with a static ClassName(), may add
     * interfaces in QueryExtra, and may set WeakReferences to false. WeakReferenceSlot is where
     * GetIids lists IWeakReferenceSource, unless Derived gives the whole list with a static IidList().
     * Objects are agile through the free-threaded marshaler unless an interface entry is IMarshal.
     */
    template <class Derived, class... Interfaces>
    class Object : public Interfaces..., public IWeakReferenceSource
    {
        using Primary = typename FirstOf<Interfaces...>::Type;

    public:
        static constexpr bool WeakReferences = true;
        static constexpr ULONG WeakReferenceSlot = sizeof...(Interfaces);

        Object() noexcept
        {
            ObjectCount.fetch_add(1);
        }

        virtual ~Object()
        {
            if (IUnknown *Marshaler = m_Marshaler.load())
                Marshaler->Release();
            ObjectCount.fetch_sub(1);
        }

        Object(const Object &) = delete;
        Object &operator=(const Object &) = delete;

        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;

            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, __uuidof(IInspectable)) || (IsEqualIID(Iid, IID_IAgileObject) && IsAgile()))
            {
                *Result = static_cast<Primary *>(this);
            }
            else if (IsEqualIID(Iid, __uuidof(IWeakReferenceSource)) && Derived::WeakReferences)
            {
                *Result = static_cast<IWeakReferenceSource *>(this);
            }
            else if (!((IsEqualIID(Iid, __uuidof(InterfaceOfT<Interfaces>))
                            ? (*Result = static_cast<InterfaceOfT<Interfaces> *>(static_cast<Interfaces *>(this)), true)
                            : false) ||
                       ...))
            {
                HRESULT Status = E_NOINTERFACE;

                if (IsEqualIID(Iid, IID_IMarshal) && IsAgile())
                    return QueryMarshaler(Iid, Result);
                if constexpr (requires(Derived &Self) { Self.QueryExtra(Iid, Result); })
                    Status = static_cast<Derived *>(this)->QueryExtra(Iid, Result);
                if (Status == E_NOINTERFACE)
                {
                    if constexpr (requires { Derived::ClassName(); })
                        TraceMissingInterface(Derived::ClassName(), Iid);
                    else
                        TraceMissingInterface(L"factory", Iid);
                }
                return Status;
            }
            AddRef();
            return S_OK;
        }

        /* The object's IInspectable, unambiguous among its interfaces */
        IInspectable *Identity() noexcept { return static_cast<Primary *>(this); }

        STDMETHODIMP_(ULONG) AddRef() override { return m_References.AddRef(); }

        STDMETHODIMP_(ULONG)
        Release() override
        {
            const std::uint32_t Remaining = m_References.Release();
            if (Remaining != 0)
                return Remaining;

            /* Derived may run code that hands out references to itself before it goes away */
            if constexpr (requires(Derived &Self) { Self.FinalRelease(); })
            {
                m_References.AddRef();
                static_cast<Derived *>(this)->FinalRelease();
                if (m_References.Release() != 0)
                    return 0;
            }
            delete static_cast<Derived *>(this);
            return 0;
        }

        STDMETHODIMP
        GetIids(
            ULONG *Count,
            IID **Iids) override
        {
            if (!Count || !Iids)
                return E_POINTER;

            if constexpr (requires { Derived::IidList(); })
            {
                return CopyIids(Derived::IidList(), Count, Iids);
            }
            else
            {
                /* Cloaked interfaces are left out; IWeakReferenceSource goes at WeakReferenceSlot among the rest */
                static constexpr IID All[] = { __uuidof(InterfaceOfT<Interfaces>)... };
                static constexpr bool Hidden[] = { IsCloaked<Interfaces>... };
                IID List[ARRAYSIZE(All) + 1];
                ULONG Total = 0;

                for (ULONG Index = 0; Index < ARRAYSIZE(All); Index++)
                {
                    if (Derived::WeakReferences && Total == Derived::WeakReferenceSlot)
                        List[Total++] = __uuidof(IWeakReferenceSource);
                    if (!Hidden[Index])
                        List[Total++] = All[Index];
                }
                if (Derived::WeakReferences && Total <= Derived::WeakReferenceSlot)
                    List[Total++] = __uuidof(IWeakReferenceSource);
                return CopyIids(std::span<const IID>(List, Total), Count, Iids);
            }
        }

        STDMETHODIMP
        GetRuntimeClassName(
            HSTRING *ClassName) override
        {
            return MakeString(Derived::ClassName(), ClassName);
        }

        STDMETHODIMP
        GetTrustLevel(
            TrustLevel *Level) override
        {
            if (!Level)
                return E_POINTER;
            *Level = BaseTrust;
            return S_OK;
        }

        STDMETHODIMP
        GetWeakReference(
            IWeakReference **Reference) override
        {
            if (!Reference)
                return E_POINTER;

            WeakBlock *Block = m_References.Block(static_cast<Primary *>(this));
            if (!Block)
                return E_OUTOFMEMORY;
            Block->AddRef();
            *Reference = Block;
            return S_OK;
        }

    private:
        /* Derived may answer Agile() false, which hides IAgileObject and the free-threaded marshaler */
        bool
        IsAgile() noexcept
        {
            if constexpr (requires(Derived &Self) { Self.Agile(); })
                return static_cast<Derived *>(this)->Agile();
            else
                return true;
        }

        HRESULT
        QueryMarshaler(
            REFIID Iid,
            void **Result) noexcept
        {
            IUnknown *Marshaler = m_Marshaler.load();

            if (!Marshaler)
            {
                IUnknown *Created;
                const HRESULT Status = CoCreateFreeThreadedMarshaler(static_cast<Primary *>(this), &Created);
                if (FAILED(Status))
                    return Status;
                if (m_Marshaler.compare_exchange_strong(Marshaler, Created))
                    Marshaler = Created;
                else
                    Created->Release();
            }
            return Marshaler->QueryInterface(Iid, Result);
        }

        ReferenceCount m_References;
        std::atomic<IUnknown *> m_Marshaler{ nullptr };
    };

    /* Factory base; Derived implements ActivateInstance when the class can be activated */
    template <class Derived, class... Statics>
    class ActivationFactory : public Object<Derived, IActivationFactory, Statics...>
    {
    public:
        static constexpr bool WeakReferences = false;

        /* Factories have no class name of their own */
        STDMETHODIMP
        GetRuntimeClassName(
            HSTRING *ClassName) override
        {
            if (!ClassName)
                return E_POINTER;
            *ClassName = nullptr;
            return E_ILLEGAL_METHOD_CALL;
        }

        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;
            return E_NOTIMPL;
        }
    };

    /* Builds an object, returning E_OUTOFMEMORY instead of throwing */
    template <class T, class... Args>
    ComPtr<T>
    Make(
        Args &&...Arguments) noexcept
    {
        return Adopt(new (std::nothrow) T(std::forward<Args>(Arguments)...));
    }

    template <class Interface, class T>
    HRESULT
    MakeAs(
        T *Created,
        Interface **Out) noexcept
    {
        if (!Out)
        {
            if (Created)
                Created->Release();
            return E_POINTER;
        }
        if (!Created)
        {
            *Out = nullptr;
            return E_OUTOFMEMORY;
        }
        if constexpr (std::is_same_v<Interface, IInspectable> || std::is_same_v<Interface, IUnknown>)
            *Out = Created->Identity();
        else
            *Out = static_cast<Interface *>(Created);
        return S_OK;
    }
}
