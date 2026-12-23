/*
 * PROJECT:     ReactOS Modern Resource Technology
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.ApplicationModel.Resources.Core.ResourceContext
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "runtime.hpp"

using MrmStringPair = wfc::IKeyValuePair<HSTRING, HSTRING>;
using MrmStringMapView = wfc::IMapView<HSTRING, HSTRING>;

#define MRM_NAME(Interface, Text)                                                                                           \
    template <>                                                                                                             \
    struct rt::InterfaceName<Interface>                                                                                     \
    {                                                                                                                       \
        static constexpr const wchar_t *Value = Text;                                                                       \
    };

MRM_NAME(MrmStringPair, L"Windows.Foundation.Collections.IKeyValuePair`2<String, String>")
MRM_NAME(wfc::IIterator<MrmStringPair *>, L"Windows.Foundation.Collections.IIterator`1<Windows.Foundation.Collections.IKeyValuePair`2<String, String>>")
MRM_NAME(wfc::IIterable<MrmStringPair *>, L"Windows.Foundation.Collections.IIterable`1<Windows.Foundation.Collections.IKeyValuePair`2<String, String>>")
MRM_NAME(MrmStringMapView, L"Windows.Foundation.Collections.IMapView`2<String, String>")
MRM_NAME(wfc::IMapChangedEventArgs<HSTRING>, L"Windows.Foundation.Collections.IMapChangedEventArgs`1<String>")

#undef MRM_NAME

namespace
{
    /* The QualifierValues map of a context */
    class QualifierMap final : public rt::Object<QualifierMap, wfc::IObservableMap<HSTRING, HSTRING>, wfc::IMap<HSTRING, HSTRING>,
                                                 wfc::IIterable<MrmStringPair *>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.Resources.Core.ResourceQualifierObservableMap"; }

        QualifierMap() : m_Map(true, rt::EventWrap::AgileReference)
        {
        }

        HRESULT
        Fill(
            _In_ const MRM_CONTEXT &Context,
            _In_opt_ const std::wstring_view *Only)
        {
            for (UINT Kind = 0; Kind < MrmQualifierCount; Kind++)
            {
                if (Only && !MrmEqual(*Only, MrmQualifierName(Kind)))
                    continue;
                boolean Replaced;
                const HRESULT Status = m_Map.Insert(this, rt::StringReference(MrmQualifierName(Kind)).Get(),
                                                    rt::StringReference(Context.Values[Kind]).Get(), &Replaced);
                if (FAILED(Status))
                    return Status;
            }
            return S_OK;
        }

        /* A qualifier the runtime does not know reads as empty */
        STDMETHODIMP
        Lookup(
            HSTRING Key,
            HSTRING *Value) override
        {
            const HRESULT Status = m_Map.Lookup(Key, Value);
            if (Status == E_BOUNDS && MrmQualifierFromName(rt::View(Key)) < 0)
                return S_OK;
            return Status;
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
            wfc::IMapView<HSTRING, HSTRING> **View) override
        {
            return m_Map.GetView(View);
        }

        /* Unknown qualifiers and values a qualifier cannot take are dropped without an error */
        STDMETHODIMP
        Insert(
            HSTRING Key,
            HSTRING Value,
            boolean *Replaced) override
        {
            if (!Replaced)
                return E_POINTER;
            *Replaced = FALSE;
            MRM_CONTEXT Check;
            if (FAILED(MrmSetContextValue(Check, rt::View(Key), rt::View(Value))))
                return S_OK;
            return m_Map.Insert(this, Key, Value, Replaced);
        }

        /* Every qualifier always has a value */
        STDMETHODIMP
        Remove(
            HSTRING Key) override
        {
            UNREFERENCED_PARAMETER(Key);
            return E_ACCESSDENIED;
        }

        STDMETHODIMP
        Clear() override
        {
            return E_ACCESSDENIED;
        }

        STDMETHODIMP
        First(
            wfc::IIterator<MrmStringPair *> **Iterator) override
        {
            return m_Map.First(Iterator);
        }

        STDMETHODIMP
        add_MapChanged(
            wfc::IMapChangedEventHandler<HSTRING, HSTRING> *Handler,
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
        rt::ObservableMap<HSTRING, HSTRING> m_Map;
    };

    /* Iterator over a list of strings */
    class StringIterator final : public rt::Object<StringIterator, wfc::IIterator<HSTRING>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IIterator`1<String>"; }

        explicit StringIterator(
            std::shared_ptr<const std::vector<std::wstring>> Items) noexcept : m_Items(std::move(Items))
        {
        }

        STDMETHODIMP
        get_Current(
            HSTRING *Current) override
        {
            if (!Current)
                return E_POINTER;
            *Current = nullptr;
            if (m_Index >= m_Items->size())
                return E_BOUNDS;
            return rt::MakeString((*m_Items)[m_Index], Current);
        }

        STDMETHODIMP
        get_HasCurrent(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Index < m_Items->size();
            return S_OK;
        }

        STDMETHODIMP
        MoveNext(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            if (m_Index < m_Items->size())
                m_Index++;
            *Value = m_Index < m_Items->size();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Capacity,
            HSTRING *Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;
            while (*Actual < Capacity && m_Index < m_Items->size())
            {
                const HRESULT Status = rt::MakeString((*m_Items)[m_Index], &Items[*Actual]);
                if (FAILED(Status))
                    return Status;
                m_Index++;
                *Actual += 1;
            }
            return S_OK;
        }

    private:
        std::shared_ptr<const std::vector<std::wstring>> m_Items;
        size_t m_Index = 0;
    };

    /* The Languages view of a context */
    class StringView final : public rt::Object<StringView, wfc::IVectorView<HSTRING>, wfc::IIterable<HSTRING>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.Resources.Core.ResourceContextLanguagesVectorView"; }

        explicit StringView(
            std::shared_ptr<const std::vector<std::wstring>> Items) noexcept : m_Items(std::move(Items))
        {
        }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            HSTRING *Item) override
        {
            if (!Item)
                return E_POINTER;
            *Item = nullptr;
            if (Index >= m_Items->size())
                return E_BOUNDS;
            return rt::MakeString((*m_Items)[Index], Item);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = static_cast<UINT32>(m_Items->size());
            return S_OK;
        }

        STDMETHODIMP
        IndexOf(
            HSTRING Value,
            UINT32 *Index,
            boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;
            for (size_t Position = 0; Position < m_Items->size(); Position++)
            {
                if ((*m_Items)[Position] == rt::View(Value))
                {
                    *Index = static_cast<UINT32>(Position);
                    *Found = TRUE;
                    break;
                }
            }
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Start,
            UINT32 Capacity,
            HSTRING *Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;
            if (Start > m_Items->size())
                return E_BOUNDS;
            for (size_t Position = Start; Position < m_Items->size() && *Actual < Capacity; Position++)
            {
                const HRESULT Status = rt::MakeString((*m_Items)[Position], &Items[*Actual]);
                if (FAILED(Status))
                    return Status;
                *Actual += 1;
            }
            return S_OK;
        }

        STDMETHODIMP
        First(
            wfc::IIterator<HSTRING> **Iterator) override
        {
            return rt::MakeAs<wfc::IIterator<HSTRING>>(new (std::nothrow) StringIterator(m_Items), Iterator);
        }

    private:
        std::shared_ptr<const std::vector<std::wstring>> m_Items;
    };

    /* Calls Each for every string of an iterable */
    template <class Callback>
    HRESULT
    ForEachString(
        _In_ wfc::IIterable<HSTRING> *Strings,
        _In_ Callback Each)
    {
        if (!Strings)
            return E_POINTER;
        rt::ComPtr<wfc::IIterator<HSTRING>> Cursor;
        HRESULT Status = Strings->First(Cursor.Put());
        if (FAILED(Status))
            return Status;

        boolean More = FALSE;
        Status = Cursor->get_HasCurrent(&More);
        while (SUCCEEDED(Status) && More)
        {
            rt::String Name;
            Status = Cursor->get_Current(Name.Put());
            if (SUCCEEDED(Status))
                Status = Each(Name.View());
            if (SUCCEEDED(Status))
                Status = Cursor->MoveNext(&More);
        }
        return Status;
    }

    class ResourceContext final : public rt::Object<ResourceContext, arc::IResourceContext>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.Resources.Core.ResourceContext"; }

        HRESULT
        Initialize(
            _In_ const MRM_CONTEXT &Context) noexcept
        {
            try
            {
                m_Values = rt::Make<QualifierMap>();
                if (!m_Values)
                    return E_OUTOFMEMORY;
                return m_Values->Fill(Context, nullptr);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        get_QualifierValues(
            wfc::IObservableMap<HSTRING, HSTRING> **Value) override
        {
            return rt::ComPtr<wfc::IObservableMap<HSTRING, HSTRING>>(m_Values.Get()).CopyTo(Value);
        }

        STDMETHODIMP
        Reset() override
        {
            try
            {
                MRM_CONTEXT Defaults;
                MrmGetDefaultContext(Defaults);
                return m_Values->Fill(Defaults, nullptr);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        ResetQualifierValues(
            wfc::IIterable<HSTRING> *Names) override
        {
            try
            {
                MRM_CONTEXT Defaults;
                MrmGetDefaultContext(Defaults);
                return ForEachString(Names, [&](std::wstring_view Name)
                {
                    if (MrmQualifierFromName(Name) < 0)
                        return MrmError(ERROR_NOT_FOUND);
                    return m_Values->Fill(Defaults, &Name);
                });
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        OverrideToMatch(
            wfc::IIterable<arc::ResourceQualifier *> *Qualifiers) override
        {
            UNREFERENCED_PARAMETER(Qualifiers);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        Clone(
            arc::IResourceContext **Copy) override
        {
            if (!Copy)
                return E_POINTER;
            *Copy = nullptr;
            try
            {
                MRM_CONTEXT Values;
                const HRESULT Status = MrmReadContext(this, Values);
                if (FAILED(Status))
                    return Status;
                return MrmCreateContext(Values, Copy);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        get_Languages(
            wfc::IVectorView<HSTRING> **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            try
            {
                rt::String List;
                const HRESULT Status = m_Values->Lookup(rt::StringReference(L"Language").Get(), List.Put());
                if (FAILED(Status))
                    return Status;

                auto Items = std::make_shared<std::vector<std::wstring>>();
                std::wstring_view Text = List.View();
                while (!Text.empty())
                {
                    const size_t End = Text.find(L';');
                    if (End)
                        Items->emplace_back(Text.substr(0, End));
                    if (End == std::wstring_view::npos)
                        break;
                    Text.remove_prefix(End + 1);
                }
                return rt::MakeAs<wfc::IVectorView<HSTRING>>(new (std::nothrow) StringView(std::move(Items)), Value);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        put_Languages(
            wfc::IVectorView<HSTRING> *Languages) override
        {
            if (!Languages)
                return E_INVALIDARG;
            try
            {
                UINT32 Count = 0;
                HRESULT Status = Languages->get_Size(&Count);
                std::wstring Joined;
                for (UINT32 Index = 0; SUCCEEDED(Status) && Index < Count; Index++)
                {
                    rt::String Language;
                    Status = Languages->GetAt(Index, Language.Put());
                    if (SUCCEEDED(Status))
                    {
                        if (!Joined.empty())
                            Joined += L';';
                        Joined += Language.View();
                    }
                }
                if (FAILED(Status))
                    return Status;
                boolean Replaced;
                return m_Values->Insert(rt::StringReference(L"Language").Get(), rt::StringReference(Joined).Get(), &Replaced);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

    private:
        rt::ComPtr<QualifierMap> m_Values;
    };

    class ContextFactory final : public rt::ActivationFactory<ContextFactory, arc::IResourceContextStatics, arc::IResourceContextStatics2,
                                                              arc::IResourceContextStatics3, arc::IResourceContextStatics4>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.Resources.Core.ResourceContext"; }

        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;
            try
            {
                MRM_CONTEXT Defaults;
                MrmGetDefaultContext(Defaults);
                rt::ComPtr<arc::IResourceContext> Context;
                const HRESULT Status = MrmCreateContext(Defaults, Context.Put());
                if (FAILED(Status))
                    return Status;
                *Instance = Context.Detach();
                return S_OK;
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        CreateMatchingContext(
            wfc::IIterable<arc::ResourceQualifier *> *Qualifiers,
            arc::IResourceContext **Context) override
        {
            UNREFERENCED_PARAMETER(Qualifiers);
            if (Context)
                *Context = nullptr;
            return E_NOTIMPL;
        }

        STDMETHODIMP
        GetForCurrentView(
            arc::IResourceContext **Context) override
        {
            if (!Context)
                return E_POINTER;
            *Context = nullptr;
            const HRESULT Status = MrmCheckCurrentView();
            if (FAILED(Status))
                return Status;
            return GetForViewIndependentUse(Context);
        }

        STDMETHODIMP
        SetGlobalQualifierValue(
            HSTRING Key,
            HSTRING Value) override
        {
            try
            {
                return MrmSetGlobalValue(rt::View(Key), rt::View(Value));
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        ResetGlobalQualifierValues() override
        {
            MrmResetGlobalValue(nullptr);
            return S_OK;
        }

        STDMETHODIMP
        ResetGlobalQualifierValuesForSpecifiedQualifiers(
            wfc::IIterable<HSTRING> *Names) override
        {
            try
            {
                return ForEachString(Names, [](std::wstring_view Name)
                {
                    MrmResetGlobalValue(&Name);
                    return S_OK;
                });
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        GetForViewIndependentUse(
            arc::IResourceContext **Context) override
        {
            if (!Context)
                return E_POINTER;
            *Context = nullptr;
            try
            {
                MRM_CONTEXT Defaults;
                MrmGetDefaultContext(Defaults);
                return MrmCreateContext(Defaults, Context);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        /* Persisting a value for the whole machine is not supported */
        STDMETHODIMP
        SetGlobalQualifierValueWithPersistence(
            HSTRING Key,
            HSTRING Value,
            arc::ResourceQualifierPersistence Persistence) override
        {
            if (Persistence != arc::ResourceQualifierPersistence_None)
                return E_NOTIMPL;
            return SetGlobalQualifierValue(Key, Value);
        }

        STDMETHODIMP
        GetForUIContext(
            ABI::Windows::UI::IUIContext *UiContext,
            arc::IResourceContext **Context) override
        {
            UNREFERENCED_PARAMETER(UiContext);
            if (Context)
                *Context = nullptr;
            return E_NOTIMPL;
        }
    };
}

HRESULT
MrmCreateContext(
    _In_ const MRM_CONTEXT &Context,
    _Outptr_ arc::IResourceContext **Created)
{
    if (!Created)
        return E_POINTER;
    *Created = nullptr;
    rt::ComPtr<ResourceContext> Object = rt::Make<ResourceContext>();
    if (!Object)
        return E_OUTOFMEMORY;
    const HRESULT Status = Object->Initialize(Context);
    if (FAILED(Status))
        return Status;
    *Created = Object.Detach();
    return S_OK;
}

HRESULT
MrmReadContext(
    _In_opt_ arc::IResourceContext *Source,
    _Out_ MRM_CONTEXT &Context)
{
    MrmGetDefaultContext(Context);
    if (!Source)
        return S_OK;

    rt::ComPtr<wfc::IObservableMap<HSTRING, HSTRING>> Values;
    HRESULT Status = Source->get_QualifierValues(Values.Put());
    if (FAILED(Status))
        return Status;
    rt::ComPtr<wfc::IMap<HSTRING, HSTRING>> Map;
    Status = Values.As(Map);
    if (FAILED(Status))
        return Status;

    for (UINT Kind = 0; Kind < MrmQualifierCount; Kind++)
    {
        rt::String Value;
        if (SUCCEEDED(Map->Lookup(rt::StringReference(MrmQualifierName(Kind)).Get(), Value.Put())))
            Context.Values[Kind] = Value.View();
        else
            Context.Values[Kind].clear();
    }
    return S_OK;
}

HRESULT
MrmCreateResourceContextFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<ContextFactory>(Factory);
}
