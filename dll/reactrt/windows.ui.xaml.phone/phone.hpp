/*
 * PROJECT:     ReactOS Windows.UI.Xaml.Phone
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of the picker flyouts and the looping selector
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <algorithm>
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <vector>
#include <roapi.h>
#include <roerrorapi.h>
#include <rt/async.hpp>
#include <rt/comptr.hpp>
#include <rt/event.hpp>
#include <rt/module.hpp>
#include <rt/object.hpp>
#include <rt/string.hpp>
#include "xamlabi.hpp"
#include "../windows.globalization/abi.hpp"
#include "resource.h"



namespace wg = ABI::Windows::Globalization;
namespace wgd = ABI::Windows::Globalization::DateTimeFormatting;

/* IAsyncOperation<Int32> and its handler, which the shared IDL does not declare */
namespace ABI::Windows::Foundation
{
    template <>
    struct __declspec(uuid("d60cae9d-88cb-59f1-8576-3fba44796be8")) __declspec(novtable) IAsyncOperationCompletedHandler<INT32>
        : IAsyncOperationCompletedHandler_impl<INT32>
    {
    };

    template <>
    struct __declspec(uuid("968b9665-06ed-5774-8f53-8edeabd5f7b5")) __declspec(novtable) IAsyncOperation<INT32> : IAsyncOperation_impl<INT32>
    {
    };

    template <>
    struct __declspec(uuid("5525c1f1-3891-5fb5-80b0-36e70da59ff4")) __declspec(novtable) IReference<wuxc::ListPickerFlyoutSelectionMode>
        : IReference_impl<wuxc::ListPickerFlyoutSelectionMode>
    {
    };
}

namespace rt
{
    template <>
    struct InterfaceName<wf::IAsyncOperation<wf::IReference<wf::TimeSpan> *>>
    {
        static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Foundation.IReference`1<Windows.Foundation.TimeSpan>>";
    };

    template <>
    struct InterfaceName<wf::IAsyncOperation<wf::IReference<wf::DateTime> *>>
    {
        static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Foundation.IReference`1<Windows.Foundation.DateTime>>";
    };

    template <>
    struct InterfaceName<wf::IAsyncOperation<wfc::IVectorView<IInspectable *> *>>
    {
        static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Foundation.Collections.IVectorView`1<Object>>";
    };

    template <>
    struct InterfaceName<wf::IAsyncOperation<bool>>
    {
        static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Boolean>";
    };

    template <>
    struct InterfaceName<wf::IAsyncOperation<INT32>>
    {
        static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Int32>";
    };
}

namespace phone
{
    /* Module handle, for the string table */
    extern HINSTANCE Instance;

    /* Ticks of 100 ns in a minute */
    constexpr INT64 TicksPerMinute = 600000000;

    /*
     * Repeatable delegate around a callable. Event handlers here capture the raw owner, so the owner
     * removes them before it goes away.
     */
    template <class Interface, class Function, class Member = decltype(&Interface::Invoke)>
    class Callback;

    template <class Interface, class Function, class Owner, class... Args>
    class Callback<Interface, Function, HRESULT (STDMETHODCALLTYPE Owner::*)(Args...)> final : public Interface
    {
    public:
        explicit Callback(
            Function Callable) : m_Callable(std::move(Callable))
        {
            rt::ObjectCount.fetch_add(1);
        }

        ~Callback()
        {
            rt::ObjectCount.fetch_sub(1);
        }

        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, __uuidof(Interface)) || IsEqualIID(Iid, IID_IAgileObject))
            {
                *Object = static_cast<Interface *>(this);
                AddRef();
                return S_OK;
            }
            *Object = nullptr;
            return E_NOINTERFACE;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return ++m_References; }

        STDMETHODIMP_(ULONG)
        Release() override
        {
            const ULONG Remaining = --m_References;
            if (Remaining == 0)
                delete this;
            return Remaining;
        }

        STDMETHODIMP
        Invoke(
            Args... Arguments) override
        {
            return m_Callable(Arguments...);
        }

    private:
        std::atomic<ULONG> m_References{ 1 };
        Function m_Callable;
    };

    template <class Interface, class Function>
    rt::ComPtr<Interface>
    MakeCallback(
        Function &&Callable) noexcept
    {
        try
        {
            return rt::Adopt<Interface>(new (std::nothrow) Callback<Interface, std::decay_t<Function>>(std::forward<Function>(Callable)));
        }
        catch (...)
        {
            return nullptr;
        }
    }

    /*
     * Base of a class built on top of a Windows.UI.Xaml class through composition. The object may itself
     * be composed by an outer object; then IUnknown calls go to that outer and Identity() is the inner
     * half the outer holds. Interfaces this class does not implement are answered by the XAML base.
     * Derived names its class with ClassName() and builds the base in Initialize().
     */
    template <class Derived, class... Interfaces>
    class Composable : public Interfaces...
    {
        using Primary = typename rt::FirstOf<Interfaces...>::Type;

        class NonDelegating final : public IInspectable
        {
        public:
            explicit NonDelegating(
                Composable *Owner) noexcept : m_Owner(Owner)
            {
            }

            STDMETHODIMP
            QueryInterface(
                REFIID Iid,
                void **Result) override
            {
                return m_Owner->QueryOwn(Iid, Result);
            }

            STDMETHODIMP_(ULONG) AddRef() override { return ++m_References; }

            STDMETHODIMP_(ULONG)
            Release() override
            {
                const ULONG Remaining = --m_References;
                if (Remaining == 0)
                {
                    /* Keeps calls made while tearing down from destroying the object twice */
                    m_References = 1;
                    delete static_cast<Derived *>(m_Owner);
                }
                return Remaining;
            }

            STDMETHODIMP
            GetIids(
                ULONG *Count,
                IID **Iids) override
            {
                return m_Owner->OwnIids(Count, Iids);
            }

            STDMETHODIMP
            GetRuntimeClassName(
                HSTRING *ClassName) override
            {
                return rt::MakeString(Derived::ClassName(), ClassName);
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

        private:
            Composable *m_Owner;
            std::atomic<ULONG> m_References{ 1 };
        };

    public:
        Composable() noexcept : m_Identity(this), m_Outer(&m_Identity)
        {
            rt::ObjectCount.fetch_add(1);
        }

        virtual ~Composable()
        {
            m_Base.Reset();
            rt::ObjectCount.fetch_sub(1);
        }

        Composable(const Composable &) = delete;
        Composable &operator=(const Composable &) = delete;

        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Result) override
        {
            return m_Outer->QueryInterface(Iid, Result);
        }

        STDMETHODIMP_(ULONG) AddRef() override { return m_Outer->AddRef(); }
        STDMETHODIMP_(ULONG) Release() override { return m_Outer->Release(); }

        STDMETHODIMP
        GetIids(
            ULONG *Count,
            IID **Iids) override
        {
            return m_Outer->GetIids(Count, Iids);
        }

        STDMETHODIMP
        GetRuntimeClassName(
            HSTRING *ClassName) override
        {
            return m_Outer->GetRuntimeClassName(ClassName);
        }

        STDMETHODIMP
        GetTrustLevel(
            TrustLevel *Level) override
        {
            return m_Outer->GetTrustLevel(Level);
        }

        /* The non-delegating inner, or the object's own identity when nothing composes it */
        IInspectable *Identity() noexcept { return &m_Identity; }

        /* The controlling object, which XAML calls back for overrides */
        IInspectable *Outer() const noexcept { return m_Outer; }

        /*
         * Builds an instance of Derived, composed by Outer when one is given. On success Instance holds
         * the requested interface and Inner, for a composed object, the non-delegating half.
         */
        template <class Interface, class... Args>
        static HRESULT
        Create(
            _In_opt_ IInspectable *OuterObject,
            _Outptr_opt_result_maybenull_ IInspectable **Inner,
            _COM_Outptr_ Interface **Instance,
            Args &&...Arguments)
        {
            if (Inner)
                *Inner = nullptr;
            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;
            if (OuterObject && !Inner)
                return E_INVALIDARG;

            Derived *Created = new (std::nothrow) Derived(std::forward<Args>(Arguments)...);
            if (!Created)
                return E_OUTOFMEMORY;
            if (OuterObject)
                Created->m_Outer = OuterObject;

            const HRESULT Status = Created->Initialize();
            if (FAILED(Status))
            {
                Created->m_Identity.Release();
                return Status;
            }

            Interface *Result = static_cast<Interface *>(Created);
            if (OuterObject)
            {
                *Inner = &Created->m_Identity;
                Result->AddRef();
            }
            *Instance = Result;
            return S_OK;
        }

    protected:
        /* Builds the XAML base through its composable factory, with this object as the controlling outer */
        template <class Factory, class Result>
        HRESULT
        ComposeBase(
            _In_z_ PCWSTR BaseClass)
        {
            rt::ComPtr<Factory> Activation;
            HRESULT Status = RoGetActivationFactory(rt::StringReference(BaseClass).Get(), __uuidof(Factory), Activation.PutVoid());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<Result> Instance;
            Status = Activation->CreateInstance(m_Outer, m_Base.Put(), Instance.Put());
            if (FAILED(Status))
                return Status;
            return m_Base ? S_OK : E_UNEXPECTED;
        }

    public:
        /* An interface of the XAML base itself, for calling the base behavior of an override */
        template <class Interface>
        rt::ComPtr<Interface>
        Base() const noexcept
        {
            rt::ComPtr<Interface> Result;
            if (m_Base)
                m_Base->QueryInterface(__uuidof(Interface), Result.PutVoid());
            return Result;
        }

        /* An interface of the whole object, as callers see it */
        template <class Interface>
        rt::ComPtr<Interface>
        Self() noexcept
        {
            rt::ComPtr<Interface> Result;
            m_Outer->QueryInterface(__uuidof(Interface), Result.PutVoid());
            return Result;
        }

    private:
        HRESULT
        QueryOwn(
            REFIID Iid,
            void **Result)
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;

            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, __uuidof(IInspectable)))
            {
                *Result = &m_Identity;
                m_Identity.AddRef();
                return S_OK;
            }

            const bool Found = ((IsEqualIID(Iid, __uuidof(rt::InterfaceOfT<Interfaces>))
                                     ? (*Result = static_cast<rt::InterfaceOfT<Interfaces> *>(static_cast<Interfaces *>(this)), true)
                                     : false) ||
                                ...);
            if (Found)
            {
                static_cast<IUnknown *>(*Result)->AddRef();
                return S_OK;
            }

            if constexpr (requires(Derived &Self) { Self.QueryExtra(Iid, Result); })
            {
                if (SUCCEEDED(static_cast<Derived *>(this)->QueryExtra(Iid, Result)))
                    return S_OK;
            }

            if (m_Base)
                return m_Base->QueryInterface(Iid, Result);
            return E_NOINTERFACE;
        }

        /* Own interfaces first, then those of the XAML base */
        HRESULT
        OwnIids(
            ULONG *Count,
            IID **Iids)
        {
            if (!Count || !Iids)
                return E_POINTER;

            static constexpr IID Own[] = { __uuidof(rt::InterfaceOfT<Interfaces>)... };
            ULONG BaseCount = 0;
            IID *BaseIids = nullptr;
            if (m_Base)
                m_Base->GetIids(&BaseCount, &BaseIids);

            std::vector<IID> All;
            try
            {
                All.assign(std::begin(Own), std::end(Own));
                All.insert(All.end(), BaseIids, BaseIids + BaseCount);
            }
            catch (...)
            {
                CoTaskMemFree(BaseIids);
                return E_OUTOFMEMORY;
            }
            CoTaskMemFree(BaseIids);
            return rt::CopyIids(All, Count, Iids);
        }

        NonDelegating m_Identity;
        IInspectable *m_Outer;

    protected:
        /* Non-delegating inner of the XAML base */
        rt::ComPtr<IInspectable> m_Base;
    };

    /* Objects that are not composed; they stay in the apartment that made them */
    template <class Derived, class... Interfaces>
    class Plain : public rt::Object<Derived, Interfaces...>
    {
    public:
        bool Agile() const noexcept { return false; }
    };

    /* Vector of objects, the list type of the pickers and the looping selector */
    class ObjectVector final
        : public rt::Object<ObjectVector, wfc::IVector<IInspectable *>, wfc::IIterable<IInspectable *>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IVector`1<Object>"; }

        STDMETHODIMP GetAt(_In_ UINT32 Index, _Outptr_result_maybenull_ IInspectable **Item) override;
        STDMETHODIMP get_Size(_Out_ UINT32 *Size) override;
        STDMETHODIMP GetView(_COM_Outptr_ wfc::IVectorView<IInspectable *> **View) override;
        STDMETHODIMP IndexOf(_In_opt_ IInspectable *Item, _Out_ UINT32 *Index, _Out_ boolean *Found) override;
        STDMETHODIMP SetAt(_In_ UINT32 Index, _In_opt_ IInspectable *Item) override;
        STDMETHODIMP InsertAt(_In_ UINT32 Index, _In_opt_ IInspectable *Item) override;
        STDMETHODIMP RemoveAt(_In_ UINT32 Index) override;
        STDMETHODIMP Append(_In_opt_ IInspectable *Item) override;
        STDMETHODIMP RemoveAtEnd() override;
        STDMETHODIMP Clear() override;
        STDMETHODIMP GetMany(_In_ UINT32 Start, _In_ UINT32 Capacity, _Out_writes_to_(Capacity, *Actual) IInspectable **Items, _Out_ UINT32 *Actual) override;
        STDMETHODIMP ReplaceAll(_In_ UINT32 Count, _In_reads_(Count) IInspectable **Items) override;
        STDMETHODIMP First(_COM_Outptr_ wfc::IIterator<IInspectable *> **Iterator) override;

        /* Copies the current items, for views and iterators that must not see later changes */
        HRESULT Snapshot(_Out_ std::vector<rt::ComPtr<IInspectable>> &Items);

    private:
        std::mutex m_Lock;
        std::vector<rt::ComPtr<IInspectable>> m_Items;
    };

    /* Read-only view over a fixed list of objects */
    class ObjectView final
        : public rt::Object<ObjectView, wfc::IVectorView<IInspectable *>, wfc::IIterable<IInspectable *>>
    {
    public:
        explicit ObjectView(
            std::vector<rt::ComPtr<IInspectable>> &&Items) noexcept : m_Items(std::move(Items))
        {
        }

        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IVectorView`1<Object>"; }

        STDMETHODIMP GetAt(_In_ UINT32 Index, _Outptr_result_maybenull_ IInspectable **Item) override;
        STDMETHODIMP get_Size(_Out_ UINT32 *Size) override;
        STDMETHODIMP IndexOf(_In_opt_ IInspectable *Item, _Out_ UINT32 *Index, _Out_ boolean *Found) override;
        STDMETHODIMP GetMany(_In_ UINT32 Start, _In_ UINT32 Capacity, _Out_writes_to_(Capacity, *Actual) IInspectable **Items, _Out_ UINT32 *Actual) override;
        STDMETHODIMP First(_COM_Outptr_ wfc::IIterator<IInspectable *> **Iterator) override;

    private:
        std::vector<rt::ComPtr<IInspectable>> m_Items;
    };

    /* Activation helpers */
    template <class Interface>
    HRESULT
    GetStatics(
        _In_z_ PCWSTR ClassName,
        _Out_ rt::ComPtr<Interface> &Statics)
    {
        return RoGetActivationFactory(rt::StringReference(ClassName).Get(), __uuidof(Interface), Statics.PutVoid());
    }

    template <class Interface>
    HRESULT
    Activate(
        _In_z_ PCWSTR ClassName,
        _Out_ rt::ComPtr<Interface> &Instance)
    {
        rt::ComPtr<IInspectable> Created;
        HRESULT Status = RoActivateInstance(rt::StringReference(ClassName).Get(), Created.Put());
        if (FAILED(Status))
            return Status;
        return Created.As(Instance);
    }

    /* Boxing through Windows.Foundation.PropertyValue */
    HRESULT BoxInt32(_In_ INT32 Value, _COM_Outptr_ IInspectable **Boxed);
    HRESULT BoxDouble(_In_ DOUBLE Value, _COM_Outptr_ IInspectable **Boxed);
    HRESULT BoxBoolean(_In_ bool Value, _COM_Outptr_ IInspectable **Boxed);
    HRESULT BoxString(_In_opt_ HSTRING Value, _COM_Outptr_ IInspectable **Boxed);
    HRESULT BoxDateTime(_In_ wf::DateTime Value, _COM_Outptr_ IInspectable **Boxed);
    HRESULT BoxTimeSpan(_In_ wf::TimeSpan Value, _COM_Outptr_ IInspectable **Boxed);
    HRESULT BoxPoint(_In_ wf::Point Value, _COM_Outptr_ IInspectable **Boxed);
    HRESULT BoxRect(_In_ wf::Rect Value, _COM_Outptr_ IInspectable **Boxed);
    HRESULT BoxSelectionMode(_In_ wuxc::ListPickerFlyoutSelectionMode Value, _COM_Outptr_ IInspectable **Boxed);

    HRESULT UnboxString(_In_opt_ IInspectable *Boxed, _Outptr_result_maybenull_ HSTRING *Value);
    HRESULT UnboxInt32(_In_opt_ IInspectable *Boxed, _Out_ INT32 *Value);
    HRESULT UnboxDouble(_In_opt_ IInspectable *Boxed, _Out_ DOUBLE *Value);
    HRESULT UnboxBoolean(_In_opt_ IInspectable *Boxed, _Out_ boolean *Value);
    HRESULT UnboxDateTime(_In_opt_ IInspectable *Boxed, _Out_ wf::DateTime *Value);
    HRESULT UnboxTimeSpan(_In_opt_ IInspectable *Boxed, _Out_ wf::TimeSpan *Value);
    HRESULT UnboxSelectionMode(_In_opt_ IInspectable *Boxed, _Out_ wuxc::ListPickerFlyoutSelectionMode *Value);

    /* Dependency properties */
    HRESULT
    RegisterProperty(
        _In_z_ PCWSTR Name,
        _In_z_ PCWSTR PropertyType,
        _In_z_ PCWSTR OwnerType,
        _In_ bool Attached,
        _In_opt_ IInspectable *DefaultValue,
        _In_opt_ wux::IPropertyChangedCallback *Changed,
        _Out_ rt::ComPtr<wux::IDependencyProperty> &Property);

    HRESULT GetPropertyValue(_In_ IInspectable *Object, _In_ wux::IDependencyProperty *Property, _COM_Outptr_result_maybenull_ IInspectable **Value);
    HRESULT SetPropertyValue(_In_ IInspectable *Object, _In_ wux::IDependencyProperty *Property, _In_opt_ IInspectable *Value);

    /* Strings and settings */
    HRESULT LoadPhoneString(_In_ UINT Id, _Out_ HSTRING *Value);
    HRESULT OriginateWithString(_In_ HRESULT Error, _In_ UINT Id);
    bool IsPhoneBlueApp();
    bool IsLegacyApp();

    /* Keyboard modifiers held on the current window, as VirtualKeyModifiers bits */
    HRESULT GetKeyboardModifiers(_Out_ UINT32 *Modifiers);
    HRESULT GetLastInputDevice(_Out_ wuxi::LastInputDeviceType *Device);

    /* Light dismiss and sound settings a picker passes on to its flyout */
    HRESULT GetEffectiveSoundMode(_In_ wux::IDependencyObject *Element, _Out_ wux::ElementSoundMode *Mode);
    HRESULT RequestInteractionSound(_In_ wux::ElementSoundKind Kind, _In_ wux::IDependencyObject *Element);
    HRESULT GetPickerTitle(_In_ wux::IDependencyObject *Element, _In_ UINT DefaultId, _Out_ HSTRING *Title);

    template <class Interface>
    HRESULT
    GetTemplatePart(
        _In_ wuxc::IControlProtected *Control,
        _In_z_ PCWSTR Name,
        _Out_ rt::ComPtr<Interface> &Part)
    {
        Part.Reset();
        rt::ComPtr<wux::IDependencyObject> Child;
        const HRESULT Status = Control->GetTemplateChild(rt::StringReference(Name).Get(), Child.Put());
        if (FAILED(Status) || !Child)
            return Status;
        Part = Child.TryAs<Interface>();
        return S_OK;
    }

    HRESULT SetDefaultStyleKey(_In_ wuxc::IControlProtected *Control, _In_z_ PCWSTR TypeName);
    HRESULT LookupResource(_In_ wux::IFrameworkElement *Element, _In_z_ PCWSTR Key, _COM_Outptr_result_maybenull_ IInspectable **Value);
    HRESULT LookupApplicationResource(_In_z_ PCWSTR Key, _COM_Outptr_ IInspectable **Value);

    /* Automation name from the string table and automation id of an element */
    HRESULT SetAutomationName(_In_ IInspectable *Element, _In_ UINT Id);
    HRESULT SetAutomationId(_In_ IInspectable *Element, _In_z_ PCWSTR Id);

    /* Moves focus between up to three picker columns with the left and right keys */
    HRESULT
    MoveColumnFocus(
        _In_ wuxi::IKeyRoutedEventArgs *Args,
        _In_opt_ wuxc::IControl *First,
        _In_opt_ wuxc::IControl *Second,
        _In_opt_ wuxc::IControl *Third,
        _In_opt_ wux::IFrameworkElement *Panel);

    /* Placement of a date or time flyout so its selected row sits over the picker */
    HRESULT
    CalculateDateTimePlacement(
        _In_ wux::IFrameworkElement *Target,
        _In_ wuxc::IControl *Presenter,
        _Out_ wf::Point *Position);

    HRESULT
    CalculateFlyoutPlacement(
        _In_ wuxcp::IFlyoutBase *Flyout,
        _In_ bool AllowFallbacks,
        _In_ const wf::Rect &Target,
        _In_ const wf::Size &Size,
        _In_ const wf::Rect &Container,
        _Inout_ wuxcp::FlyoutPlacementMode *Mode,
        _Out_ wf::Rect *Result);

    /* Calendars and formatters in the user's languages */
    HRESULT
    GetCalendarLanguages(
        _Out_ rt::ComPtr<wfc::IIterable<HSTRING>> &Languages);

    HRESULT
    CreateClockCalendar(
        _In_opt_ HSTRING CalendarSystem,
        _In_opt_ HSTRING Clock,
        _Out_ rt::ComPtr<wg::ICalendar> &Calendar);

    HRESULT
    CreateUserCalendar(
        _In_opt_ HSTRING CalendarSystem,
        _Out_ rt::ComPtr<wg::ICalendar> &Calendar);

    /*
     * Formatter for a template that keeps the language and region it resolves to. A calendar or
     * clock given here replaces the resolved one.
     */
    HRESULT
    CreateContextFormatter(
        _In_ HSTRING Template,
        _In_opt_ HSTRING CalendarOverride,
        _In_opt_ HSTRING ClockOverride,
        _Out_ rt::ComPtr<wgd::IDateTimeFormatter> &Formatter);

    /*
     * Accept and dismiss buttons, keyboard confirmation and placement of an open date or time
     * flyout. The flyout owns this object and calls Close before the handlers could outlive it.
     */
    class DateTimeFlyoutChrome
    {
    public:
        using ConfirmFunction = std::function<HRESULT()>;

        /* On desktop the flyout covers the picker exactly */
        static HRESULT
        FitPresenter(
            _In_ wux::IFrameworkElement *Target,
            _In_ IInspectable *Presenter);

        HRESULT
        Open(
            _In_ wuxcp::IFlyoutBase *Flyout,
            _In_opt_ wux::IFrameworkElement *Target,
            _In_ IInspectable *Presenter,
            _In_ ConfirmFunction Confirm);

        HRESULT Close();

    private:
        HRESULT
        OnKeyDown(
            _In_opt_ wuxi::IKeyRoutedEventArgs *Args);

        ConfirmFunction m_Confirm;
        wuxcp::IFlyoutBase *m_Flyout = nullptr;
        rt::ComPtr<wuxcp::IButtonBase> m_AcceptButton;
        rt::ComPtr<wuxcp::IButtonBase> m_DismissButton;
        rt::ComPtr<wux::IUIElement> m_KeyElement;
        EventRegistrationToken m_AcceptToken{};
        EventRegistrationToken m_DismissToken{};
        EventRegistrationToken m_KeyToken{};
    };

    /*
     * The single ShowAtAsync operation a flyout can have in flight. It is started when the flyout is
     * closed, possibly after the current close finishes, and completes when the flyout closes again.
     */
    template <class Interface>
    class FlyoutOperation
    {
        using Result = typename rt::AsyncTraits<Interface>::Result;

        enum class State
        {
            Closed,
            Open,
            Closing
        };

    public:
        using DefaultFunction = Result (*)();

        HRESULT
        Initialize(
            _In_ wuxcp::IFlyoutBase *Flyout,
            _In_ DefaultFunction Default)
        {
            m_Flyout = Flyout;
            m_Default = Default;

            auto Opening = MakeCallback<wf::IEventHandler<IInspectable *>>([this](IInspectable *, IInspectable *) -> HRESULT {
                m_State = State::Open;
                return S_OK;
            });
            auto Closed = MakeCallback<wf::IEventHandler<IInspectable *>>([this](IInspectable *, IInspectable *) -> HRESULT {
                return OnClosed();
            });
            if (!Opening || !Closed)
                return E_OUTOFMEMORY;

            HRESULT Status = Flyout->add_Opening(Opening.Get(), &m_OpeningToken);
            if (SUCCEEDED(Status))
                Status = Flyout->add_Closed(Closed.Get(), &m_ClosedToken);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<ws::IDispatcherQueueStatics> Queues;
            Status = GetStatics(L"Windows.System.DispatcherQueue", Queues);
            if (SUCCEEDED(Status))
                Status = Queues->GetForCurrentThread(m_Queue.Put());
            return Status;
        }

        /* Drops the flyout without touching it; the flyout is going away with its owner */
        void
        Detach()
        {
            m_Flyout = nullptr;
        }

        HRESULT
        Start(
            _In_ wux::IFrameworkElement *Target,
            _COM_Outptr_ Interface **Operation)
        {
            *Operation = nullptr;
            if (m_Operation)
                return OriginateWithString(E_ASYNC_OPERATION_NOT_STARTED, IDS_PHONE_ASYNC_BUSY);
            if (m_State == State::Open)
                return OriginateWithString(E_ASYNC_OPERATION_NOT_STARTED, IDS_PHONE_ASYNC_OPEN);

            auto Created = rt::Make<rt::AsyncOperation<Interface>>();
            if (!Created)
                return E_OUTOFMEMORY;

            m_Operation = Created;
            m_Target = Target;
            m_Pending = true;

            if (m_State == State::Closed)
            {
                const HRESULT Status = QueueDeferredStart();
                if (FAILED(Status))
                {
                    m_Operation.Reset();
                    m_Target.Reset();
                    m_Pending = false;
                    return Status;
                }
            }
            *Operation = static_cast<Interface *>(Created.Detach());
            return S_OK;
        }

        /* Completes the operation in flight with a result, unless a show is still waiting for it */
        void
        Complete(
            _In_ Result Value)
        {
            if (m_State == State::Open)
                m_State = State::Closing;
            if (!m_Operation)
                return;
            if (m_Pending && !IsCanceled())
                return;

            m_Pending = false;
            auto Operation = std::move(m_Operation);
            m_Operation.Reset();
            if (IsCanceled(Operation.Get()))
                Operation->ReportCanceled();
            else
                Operation->Complete(Value);
        }

    private:
        bool
        IsCanceled(
            _In_opt_ rt::AsyncOperation<Interface> *Operation = nullptr)
        {
            if (!Operation)
                Operation = m_Operation.Get();
            wf::AsyncStatus Status = wf::AsyncStatus_Started;
            return Operation && SUCCEEDED(Operation->get_Status(&Status)) && Status == wf::AsyncStatus_Canceled;
        }

        HRESULT
        QueueDeferredStart()
        {
            if (!m_Queue)
                return E_UNEXPECTED;

            auto Work = MakeCallback<ws::IDispatcherQueueHandler>([this]() -> HRESULT {
                return StartDeferred();
            });
            if (!Work)
                return E_OUTOFMEMORY;

            boolean Queued = FALSE;
            const HRESULT Status = m_Queue->TryEnqueue(Work.Get(), &Queued);
            if (FAILED(Status))
                return Status;
            return Queued ? S_OK : E_UNEXPECTED;
        }

        HRESULT
        StartDeferred()
        {
            HRESULT Status = S_OK;

            if (m_State != State::Closed || !m_Operation)
                return S_OK;

            if (IsCanceled())
            {
                m_Pending = false;
                Complete(m_Default());
            }
            else if (m_Flyout)
            {
                Status = m_Flyout->ShowAt(m_Target.Get());
            }
            m_Pending = false;
            m_Target.Reset();
            return Status;
        }

        HRESULT
        OnClosed()
        {
            m_State = State::Closing;
            if (m_Operation)
            {
                if (!m_Pending || IsCanceled())
                    Complete(m_Default());
                else
                    QueueDeferredStart();
            }
            m_State = State::Closed;
            return S_OK;
        }

        wuxcp::IFlyoutBase *m_Flyout = nullptr;
        DefaultFunction m_Default = nullptr;
        State m_State = State::Closed;
        bool m_Pending = false;
        rt::ComPtr<rt::AsyncOperation<Interface>> m_Operation;
        rt::ComPtr<wux::IFrameworkElement> m_Target;
        rt::ComPtr<ws::IDispatcherQueue> m_Queue;
        EventRegistrationToken m_OpeningToken{};
        EventRegistrationToken m_ClosedToken{};
    };

    /* Padding that keeps a presenter's content inside the part of its area left uncovered */
    wux::Thickness
    ComputePresenterPadding(
        _In_ const wf::Rect &ContentArea,
        _In_ const wf::Rect &VisibleArea);

    using BackgroundGetter = std::function<rt::ComPtr<wuxc::IBorder>()>;

    /* Pads the presenter background whenever the flyout reports a covered content area */
    HRESULT
    WatchOccludedContentArea(
        _In_ IInspectable *Flyout,
        _In_ BackgroundGetter Background);

    /* Raises a presenter and gives it a theme shadow, as IsDefaultShadowEnabled asks */
    HRESULT
    ApplyPresenterElevation(
        _In_ IInspectable *Presenter,
        _In_opt_ wuxc::IBorder *Background);

    /* Shared setup of every picker flyout on top of its FlyoutBase */
    HRESULT InitializePickerFlyoutBase(_In_ wuxcp::IFlyoutBase *Flyout);
    HRESULT EnsurePickerFlyoutBaseProperties();
    extern rt::ComPtr<wux::IDependencyProperty> PickerTitleProperty;

    /* UI Automation helpers */
    HRESULT CreatePeerForElement(_In_ wux::IUIElement *Element, _COM_Outptr_result_maybenull_ wuxap::IAutomationPeer **Peer);
    HRESULT RaiseAutomationEventIfListener(_In_ wux::IUIElement *Element, _In_ wuxap::AutomationEvents Event);
    HRESULT RaiseAutomationPropertyChanged(_In_ wux::IUIElement *Element, _In_ wuxa::IAutomationProperty *Property, _In_opt_ IInspectable *OldValue, _In_opt_ IInspectable *NewValue, _In_ bool OnlyWithListener);
    HRESULT SetAutomationFocusIfListener(_In_ wux::IUIElement *Element);
    HRESULT GetAutomationPlainText(_In_ IInspectable *Item, _Outptr_result_maybenull_ HSTRING *Text);
    HRESULT CopyAutomationProperties(_In_ wux::IDependencyObject *Source, _In_ wux::IDependencyObject *Target);

    /* What the looping selector peers ask of the selector */
    class LoopingSelectorAutomation
    {
    public:
        virtual HRESULT AutomationGetContainerPeer(_In_opt_ IInspectable *Item, _COM_Outptr_result_maybenull_ wuxap::ILoopingSelectorItemAutomationPeer **Peer) = 0;
        virtual HRESULT AutomationGetScrollPercent(_Out_ DOUBLE *Percent) = 0;
        virtual HRESULT AutomationGetScrollViewSize(_Out_ DOUBLE *Size) = 0;
        virtual HRESULT AutomationScroll(_In_ wuxa::ScrollAmount Amount) = 0;
        virtual HRESULT AutomationSetScrollPercent(_In_ DOUBLE Percent) = 0;
        virtual HRESULT AutomationScrollToVisualIndex(_In_ INT32 Visual, _In_ bool ForceSelection) = 0;
        virtual HRESULT AutomationToggleExpanded() = 0;
        virtual HRESULT AutomationTryGetSelectionPeer(_COM_Outptr_result_maybenull_ wuxap::IAutomationPeer **Peer) = 0;
        virtual HRESULT AutomationTryScrollItemIntoView(_In_opt_ IInspectable *Item) = 0;
        virtual HRESULT AutomationRealizeItem(_In_ UINT32 Index) = 0;
        virtual bool AutomationIsCollapsed() const = 0;
        virtual INT32 AutomationItemCount() const = 0;
    };

    /* What the row peers ask of a looping selector row */
    class LoopingSelectorItemAutomation
    {
    public:
        virtual wuxcp::ILoopingSelector *AutomationParent() const = 0;
        virtual INT32 AutomationVisualIndex() const = 0;
        virtual HRESULT AutomationGetIsSelected(_Out_ boolean *Selected) = 0;
    };

    LoopingSelectorAutomation *SelectorAutomationFrom(_In_ wuxcp::ILoopingSelector *Selector);
    LoopingSelectorItemAutomation *ItemAutomationFrom(_In_ wuxcp::ILoopingSelectorItem *Item);

    /* Peers of the looping selector, its rows and the picker presenters */
    HRESULT CreateLoopingSelectorAutomationPeer(_In_ wuxcp::ILoopingSelector *Owner, _COM_Outptr_ wuxap::IAutomationPeer **Peer);
    HRESULT ClearLoopingSelectorPeerMap(_In_ wuxap::ILoopingSelectorAutomationPeer *Peer);
    HRESULT CreateLoopingSelectorItemAutomationPeer(_In_ wuxcp::ILoopingSelectorItem *Owner, _COM_Outptr_ wuxap::IAutomationPeer **Peer);
    HRESULT RefreshLoopingSelectorItemPeer(_In_ wuxap::ILoopingSelectorItemAutomationPeer *Peer, _In_ INT32 Index);

    enum class PresenterPeerKind
    {
        DatePicker,
        TimePicker,
        ListPicker,
        Picker
    };

    HRESULT CreatePresenterAutomationPeer(_In_ PresenterPeerKind Kind, _In_ IInspectable *Owner, _COM_Outptr_ wuxap::IAutomationPeer **Peer);

    /* Class factories */
    HRESULT CreatePickerFlyoutBaseFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreateTimePickerFlyoutFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreateTimePickerFlyoutPresenterFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreateTimePickedEventArgsFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreateDatePickerFlyoutFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreateDatePickerFlyoutPresenterFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreateDatePickerFlyoutItemFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreateDatePickedEventArgsFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreateListPickerFlyoutFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreateItemsPickedEventArgsFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreateLoopingSelectorFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreatePickerFlyoutFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreatePickerFlyoutPresenterFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreatePickerConfirmedEventArgsFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreateListPickerFlyoutPresenterFactory(_COM_Outptr_ IActivationFactory **Factory);

    /* Pivot */
    HRESULT CreatePivotFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreatePivotItemFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreatePivotItemEventArgsFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreatePivotHeaderItemFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreatePivotHeaderPanelFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreatePivotPanelFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreatePivotAutomationPeerFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreatePivotItemAutomationPeerFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreatePivotItemDataAutomationPeerFactory(_COM_Outptr_ IActivationFactory **Factory);

    /* Navigation transitions and jump list converters */
    HRESULT CreateCommonNavigationTransitionInfoFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreateContinuumNavigationTransitionInfoFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreateDrillInNavigationTransitionInfoFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreateEntranceNavigationTransitionInfoFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreateNavigationThemeTransitionFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreateSlideNavigationTransitionInfoFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreateSuppressNavigationTransitionInfoFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreateJumpListItemBackgroundConverterFactory(_COM_Outptr_ IActivationFactory **Factory);
    HRESULT CreateJumpListItemForegroundConverterFactory(_COM_Outptr_ IActivationFactory **Factory);

    /* Object creation used across files */
    HRESULT CreateTimePickerFlyout(_COM_Outptr_ wuxc::ITimePickerFlyout **Flyout);
    HRESULT CreateDatePickerFlyout(_COM_Outptr_ wuxc::IDatePickerFlyout **Flyout);
    HRESULT CreateListPickerFlyout(_COM_Outptr_ wuxc::IListPickerFlyout **Flyout);
    HRESULT CreateLoopingSelector(_COM_Outptr_ wuxcp::ILoopingSelector **Selector);
    HRESULT CreateDatePickerFlyoutItem(_COM_Outptr_ wuxc::IDatePickerFlyoutItem **Item);
    HRESULT StartListPickerSelection(_In_ wuxc::IListPickerFlyout *Flyout, _In_ wux::IFrameworkElement *Target, _COM_Outptr_ IInspectable **Operation);
}

#include "overrides.hpp"
