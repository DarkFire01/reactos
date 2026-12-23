/*
 * PROJECT:     ReactOS Windows Runtime Types
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     PropertySet, ValueSet, StringMap and RoCreateNonAgilePropertySet
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wintypes.hpp"

namespace wfc = ABI::Windows::Foundation::Collections;

using WtPair = wfc::IKeyValuePair<HSTRING, IInspectable *>;
using WtStringPair = wfc::IKeyValuePair<HSTRING, HSTRING>;
using WtObjectView = wfc::IMapView<HSTRING, IInspectable *>;
using WtStringView = wfc::IMapView<HSTRING, HSTRING>;

#define RTWT_NAME(Interface, Text)                                                                                          \
    template <>                                                                                                             \
    struct rt::InterfaceName<Interface>                                                                                     \
    {                                                                                                                       \
        static constexpr const wchar_t *Value = Text;                                                                       \
    };

RTWT_NAME(WtPair, L"Windows.Foundation.Collections.IKeyValuePair`2<String, Object>")
RTWT_NAME(wfc::IIterator<WtPair *>, L"Windows.Foundation.Collections.IIterator`1<Windows.Foundation.Collections.IKeyValuePair`2<String, Object>>")
RTWT_NAME(wfc::IIterable<WtPair *>, L"Windows.Foundation.Collections.IIterable`1<Windows.Foundation.Collections.IKeyValuePair`2<String, Object>>")
RTWT_NAME(WtObjectView, L"Windows.Foundation.Collections.IMapView`2<String, Object>")
RTWT_NAME(wfc::IMapChangedEventArgs<HSTRING>, L"Windows.Foundation.Collections.IMapChangedEventArgs`1<String>")
RTWT_NAME(WtStringPair, L"Windows.Foundation.Collections.IKeyValuePair`2<String, String>")
RTWT_NAME(wfc::IIterator<WtStringPair *>, L"Windows.Foundation.Collections.IIterator`1<Windows.Foundation.Collections.IKeyValuePair`2<String, String>>")
RTWT_NAME(wfc::IIterable<WtStringPair *>, L"Windows.Foundation.Collections.IIterable`1<Windows.Foundation.Collections.IKeyValuePair`2<String, String>>")
RTWT_NAME(WtStringView, L"Windows.Foundation.Collections.IMapView`2<String, String>")

#undef RTWT_NAME

namespace
{
    /* IMap, IIterable and IObservableMap of a map class, forwarded to its ObservableMap */
    template <class Derived, class V, class... Extra>
    class MapClass : public rt::Object<Derived, wfc::IMap<HSTRING, V>, wfc::IIterable<wfc::IKeyValuePair<HSTRING, V> *>,
                                       wfc::IObservableMap<HSTRING, V>, Extra...>
    {
        using Pair = wfc::IKeyValuePair<HSTRING, V>;

    public:
        explicit MapClass(
            bool IsAgile = true,
            rt::EventWrap Wrap = rt::EventWrap::GlobalTable) : m_Map(IsAgile, Wrap)
        {
        }

        bool Agile() const noexcept { return m_Map.Agile(); }

        STDMETHODIMP
        Lookup(
            HSTRING Key,
            V *Value) override
        {
            return m_Map.Lookup(Key, Value);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            return m_Map.Size(Size);
        }

        STDMETHODIMP
        HasKey(
            HSTRING Key,
            boolean *Found) override
        {
            return m_Map.HasKey(Key, Found);
        }

        STDMETHODIMP
        GetView(
            wfc::IMapView<HSTRING, V> **View) override
        {
            return m_Map.GetView(View);
        }

        STDMETHODIMP
        Insert(
            HSTRING Key,
            V Value,
            boolean *Replaced) override
        {
            if constexpr (requires(Derived &Self) { Self.Admit(Value); })
            {
                if (Replaced)
                    *Replaced = FALSE;
                const HRESULT Status = static_cast<Derived *>(this)->Admit(Value);
                if (FAILED(Status))
                    return Status;
            }
            return m_Map.Insert(this, Key, Value, Replaced);
        }

        STDMETHODIMP
        Remove(
            HSTRING Key) override
        {
            return m_Map.Remove(this, Key);
        }

        STDMETHODIMP
        Clear() override
        {
            return m_Map.Clear(this);
        }

        STDMETHODIMP
        First(
            wfc::IIterator<Pair *> **Iterator) override
        {
            return m_Map.First(Iterator);
        }

        STDMETHODIMP
        add_MapChanged(
            wfc::IMapChangedEventHandler<HSTRING, V> *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Map.AddChanged(Handler, Token);
        }

        STDMETHODIMP
        remove_MapChanged(
            EventRegistrationToken Token) override
        {
            return m_Map.RemoveChanged(Token);
        }

    private:
        rt::ObservableMap<HSTRING, V> m_Map;
    };

    class PropertySet final : public MapClass<PropertySet, IInspectable *, wfc::IPropertySet>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.PropertySet"; }
    };

    /* The set RoCreateNonAgilePropertySet makes; it has no class of its own and is bound to its apartment */
    class NonAgilePropertySet final : public MapClass<NonAgilePropertySet, IInspectable *, wfc::IPropertySet>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IPropertySet"; }

        NonAgilePropertySet() : MapClass(false)
        {
        }
    };

    /* A property set that only takes values the serializer can carry */
    class ValueSet final : public MapClass<ValueSet, IInspectable *, wfc::IPropertySet>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.ValueSet"; }

        HRESULT
        Admit(
            IInspectable *Value)
        {
            return WtIsSerializable(Value) ? S_OK : HRESULT_FROM_WIN32(ERROR_UNSUPPORTED_TYPE);
        }
    };

    /* Its handlers are held through agile references rather than the global interface table */
    class StringMap final : public MapClass<StringMap, HSTRING>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.StringMap"; }

        StringMap() : MapClass(true, rt::EventWrap::AgileReference)
        {
        }
    };

    template <class Class>
    class MapFactory final : public rt::ActivationFactory<MapFactory<Class>>
    {
    public:
        static const wchar_t *ClassName() { return Class::ClassName(); }

        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            return rt::MakeAs<IInspectable>(new (std::nothrow) Class(), Instance);
        }
    };
}

HRESULT
WtCreatePropertySetFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<MapFactory<PropertySet>>(Factory);
}

HRESULT
WtCreateValueSetFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<MapFactory<ValueSet>>(Factory);
}

HRESULT
WtCreateStringMapFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<MapFactory<StringMap>>(Factory);
}

HRESULT
WtCreatePropertySet(
    _Outptr_ wfc::IPropertySet **Set) noexcept
{
    return rt::MakeAs<wfc::IPropertySet>(new (std::nothrow) PropertySet(), Set);
}

HRESULT
WtCreateValueSet(
    _Outptr_ wfc::IPropertySet **Set) noexcept
{
    return rt::MakeAs<wfc::IPropertySet>(new (std::nothrow) ValueSet(), Set);
}

extern "C"
HRESULT
WINAPI
RoCreateNonAgilePropertySet(
    _Outptr_ wfc::IPropertySet **Result)
{
    if (!Result)
        return E_POINTER;
    return rt::MakeAs<wfc::IPropertySet>(new (std::nothrow) NonAgilePropertySet(), Result);
}
