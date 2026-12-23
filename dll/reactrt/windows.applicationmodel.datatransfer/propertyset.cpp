/*
 * PROJECT:     ReactOS Windows.ApplicationModel.DataTransfer
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     DataPackagePropertySet and DataPackagePropertySetView
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "datatransfer.hpp"

namespace
{
    using DtValueMap = wfc::IMap<HSTRING, IInspectable *>;
    using DtValueMapView = wfc::IMapView<HSTRING, IInspectable *>;
    using DtValuePair = wfc::IKeyValuePair<HSTRING, IInspectable *>;
    using DtValueIterable = wfc::IIterable<DtValuePair *>;
    using DtValueIterator = wfc::IIterator<DtValuePair *>;

    /* Keys the properties are kept under, as Windows names them */
    const wchar_t DtKeyTitle[] = L"Title";
    const wchar_t DtKeyDescription[] = L"Description";
    const wchar_t DtKeyThumbnail[] = L"Thumbnail";
    const wchar_t DtKeyFileTypes[] = L"FileTypes";
    const wchar_t DtKeyApplicationName[] = L"Application";
    const wchar_t DtKeyListingUri[] = L"Windows.Foundation.Uri";
    const wchar_t DtKeyWebLink[] = L"ContentSourceWebLink";
    const wchar_t DtKeyApplicationLink[] = L"ContentSourceApplicationLink";
    const wchar_t DtKeyFamilyName[] = L"PackageFamilyName";
    const wchar_t DtKeyLogo[] = L"Logo";
    const wchar_t DtKeyLogoColor[] = L"LogoBackgroundColor";
    const wchar_t DtKeyEnterpriseId[] = L"EnterpriseId";
    const wchar_t DtKeyActivity[] = L"ContentSourceUserActivity";
    const wchar_t DtKeyRoaming[] = L"IsFromRoamingClipboard";

    HRESULT
    DtPropertyValues(
        _COM_Outptr_ wf::IPropertyValueStatics **Statics)
    {
        const rt::StringReference Name(L"Windows.Foundation.PropertyValue");

        return RoGetActivationFactory(Name.Get(), __uuidof(wf::IPropertyValueStatics), reinterpret_cast<void **>(Statics));
    }

    /*
     * Windows.UI.Color travels as four bytes A, R, G, B. The map keeps it as one UInt32 with alpha in
     * the top byte, then blue, green and red.
     */
    UINT32
    DtColorToStored(
        _In_ UINT32 Color)
    {
        const UINT32 A = Color & 0xFF;
        const UINT32 R = (Color >> 8) & 0xFF;
        const UINT32 G = (Color >> 16) & 0xFF;
        const UINT32 B = (Color >> 24) & 0xFF;

        return (A << 24) | (B << 16) | (G << 8) | R;
    }

    UINT32
    DtColorFromStored(
        _In_ UINT32 Stored)
    {
        const UINT32 A = (Stored >> 24) & 0xFF;
        const UINT32 B = (Stored >> 16) & 0xFF;
        const UINT32 G = (Stored >> 8) & 0xFF;
        const UINT32 R = Stored & 0xFF;

        return A | (R << 8) | (G << 16) | (B << 24);
    }

    class DtPropertySet final
        : public rt::Object<DtPropertySet,
                            wadt::IDataPackagePropertySet,
                            DtValueMap,
                            DtValueIterable,
                            wadt::IDataPackagePropertySet2,
                            wadt::IDataPackagePropertySet3,
                            wadt::IDataPackagePropertySet4>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.DataTransfer.DataPackagePropertySet"; }

        HRESULT
        Initialize()
        {
            const rt::StringReference Name(L"Windows.Foundation.Collections.PropertySet");
            rt::ComPtr<IInspectable> Instance;
            HRESULT Status;

            Status = RoActivateInstance(Name.Get(), Instance.Put());
            if (SUCCEEDED(Status))
                Status = Instance.As(m_Map);
            if (SUCCEEDED(Status))
                Status = Instance.As(m_Iterable);
            return Status;
        }

        /* A missing property reads as null */
        VOID
        Find(
            _In_ const wchar_t *Key,
            _Out_ rt::ComPtr<IInspectable> &Value)
        {
            const rt::StringReference Name(Key);

            if (FAILED(m_Map->Lookup(Name.Get(), Value.Put())))
                Value.Reset();
        }

        HRESULT
        GetText(
            _In_ const wchar_t *Key,
            _Out_ HSTRING *Text)
        {
            rt::ComPtr<IInspectable> Value;
            rt::ComPtr<wf::IPropertyValue> Property;
            HRESULT Status;

            if (!Text)
                return E_POINTER;
            *Text = nullptr;
            Find(Key, Value);
            if (!Value)
                return S_OK;
            Status = Value.As(Property);
            if (SUCCEEDED(Status))
                Status = Property->GetString(Text);
            return Status;
        }

        HRESULT
        PutText(
            _In_ const wchar_t *Key,
            _In_opt_ HSTRING Text)
        {
            rt::ComPtr<wf::IPropertyValueStatics> Statics;
            rt::ComPtr<IInspectable> Value;

            if (SUCCEEDED(DtPropertyValues(Statics.Put())))
                Statics->CreateString(Text, Value.Put());
            return PutObject(Key, Value.Get());
        }

        template <class I>
        HRESULT
        GetObject(
            _In_ const wchar_t *Key,
            _Out_ I **Object)
        {
            rt::ComPtr<IInspectable> Value;

            if (!Object)
                return E_POINTER;
            *Object = nullptr;
            Find(Key, Value);
            if (!Value)
                return S_OK;
            return Value->QueryInterface(__uuidof(I), reinterpret_cast<void **>(Object));
        }

        HRESULT
        PutObject(
            _In_ const wchar_t *Key,
            _In_opt_ IUnknown *Object)
        {
            const rt::StringReference Name(Key);
            rt::ComPtr<IInspectable> Value;
            boolean Replaced = FALSE;

            if (Object)
                Object->QueryInterface(__uuidof(IInspectable), Value.PutVoid());
            return m_Map->Insert(Name.Get(), Value.Get(), &Replaced);
        }

        /* IDataPackagePropertySet */
        STDMETHODIMP get_Title(_Out_ HSTRING *Value) override { return GetText(DtKeyTitle, Value); }
        STDMETHODIMP put_Title(_In_opt_ HSTRING Value) override { return PutText(DtKeyTitle, Value); }
        STDMETHODIMP get_Description(_Out_ HSTRING *Value) override { return GetText(DtKeyDescription, Value); }
        STDMETHODIMP put_Description(_In_opt_ HSTRING Value) override { return PutText(DtKeyDescription, Value); }

        STDMETHODIMP
        get_Thumbnail(
            _Out_ wss::IRandomAccessStreamReference **Value) override
        {
            return GetObject(DtKeyThumbnail, Value);
        }

        STDMETHODIMP
        put_Thumbnail(
            _In_opt_ wss::IRandomAccessStreamReference *Value) override
        {
            return PutObject(DtKeyThumbnail, Value);
        }

        /* The list is made on first use and stays in the map, so changes to it are kept */
        STDMETHODIMP
        get_FileTypes(
            _Out_ wfc::IVector<HSTRING> **Value) override
        {
            rt::ComPtr<IInspectable> Existing;
            rt::ComPtr<wfc::IVector<HSTRING>> Fresh;
            HRESULT Status;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            Find(DtKeyFileTypes, Existing);
            if (Existing)
                return Existing->QueryInterface(__uuidof(wfc::IVector<HSTRING>), reinterpret_cast<void **>(Value));
            Status = DtCreateStringVector({}, Fresh.Put());
            if (SUCCEEDED(Status))
                Status = PutObject(DtKeyFileTypes, Fresh.Get());
            if (SUCCEEDED(Status))
                *Value = Fresh.Detach();
            return Status;
        }

        STDMETHODIMP get_ApplicationName(_Out_ HSTRING *Value) override { return GetText(DtKeyApplicationName, Value); }
        STDMETHODIMP put_ApplicationName(_In_opt_ HSTRING Value) override { return PutText(DtKeyApplicationName, Value); }

        STDMETHODIMP
        get_ApplicationListingUri(
            _Out_ wf::IUriRuntimeClass **Value) override
        {
            return GetObject(DtKeyListingUri, Value);
        }

        STDMETHODIMP
        put_ApplicationListingUri(
            _In_opt_ wf::IUriRuntimeClass *Value) override
        {
            return PutObject(DtKeyListingUri, Value);
        }

        /* IDataPackagePropertySet2 */
        STDMETHODIMP
        get_ContentSourceWebLink(
            _Out_ wf::IUriRuntimeClass **Value) override
        {
            return GetObject(DtKeyWebLink, Value);
        }

        STDMETHODIMP
        put_ContentSourceWebLink(
            _In_opt_ wf::IUriRuntimeClass *Value) override
        {
            return PutObject(DtKeyWebLink, Value);
        }

        STDMETHODIMP
        get_ContentSourceApplicationLink(
            _Out_ wf::IUriRuntimeClass **Value) override
        {
            return GetObject(DtKeyApplicationLink, Value);
        }

        STDMETHODIMP
        put_ContentSourceApplicationLink(
            _In_opt_ wf::IUriRuntimeClass *Value) override
        {
            return PutObject(DtKeyApplicationLink, Value);
        }

        STDMETHODIMP get_PackageFamilyName(_Out_ HSTRING *Value) override { return GetText(DtKeyFamilyName, Value); }
        STDMETHODIMP put_PackageFamilyName(_In_opt_ HSTRING Value) override { return PutText(DtKeyFamilyName, Value); }

        STDMETHODIMP
        get_Square30x30Logo(
            _Out_ wss::IRandomAccessStreamReference **Value) override
        {
            return GetObject(DtKeyLogo, Value);
        }

        STDMETHODIMP
        put_Square30x30Logo(
            _In_opt_ wss::IRandomAccessStreamReference *Value) override
        {
            return PutObject(DtKeyLogo, Value);
        }

        STDMETHODIMP
        get_LogoBackgroundColor(
            _Out_ UINT32 *Value) override
        {
            rt::ComPtr<IInspectable> Found;
            rt::ComPtr<wf::IPropertyValue> Property;
            UINT32 Stored = 0;

            if (!Value)
                return E_POINTER;
            Find(DtKeyLogoColor, Found);
            if (Found && SUCCEEDED(Found.As(Property)))
                Property->GetUInt32(&Stored);
            *Value = DtColorFromStored(Stored);
            return S_OK;
        }

        STDMETHODIMP
        put_LogoBackgroundColor(
            _In_ UINT32 Value) override
        {
            rt::ComPtr<wf::IPropertyValueStatics> Statics;
            rt::ComPtr<IInspectable> Boxed;

            if (SUCCEEDED(DtPropertyValues(Statics.Put())))
                Statics->CreateUInt32(DtColorToStored(Value), Boxed.Put());
            return PutObject(DtKeyLogoColor, Boxed.Get());
        }

        /* IDataPackagePropertySet3 and 4 */
        STDMETHODIMP get_EnterpriseId(_Out_ HSTRING *Value) override { return GetText(DtKeyEnterpriseId, Value); }
        STDMETHODIMP put_EnterpriseId(_In_opt_ HSTRING Value) override { return PutText(DtKeyEnterpriseId, Value); }
        STDMETHODIMP get_ContentSourceUserActivityJson(_Out_ HSTRING *Value) override { return GetText(DtKeyActivity, Value); }
        STDMETHODIMP put_ContentSourceUserActivityJson(_In_opt_ HSTRING Value) override { return PutText(DtKeyActivity, Value); }

        HRESULT
        GetRoaming(
            _Out_ boolean *Value)
        {
            rt::ComPtr<IInspectable> Found;
            rt::ComPtr<wf::IPropertyValue> Property;

            if (!Value)
                return E_POINTER;
            *Value = FALSE;
            Find(DtKeyRoaming, Found);
            if (Found && SUCCEEDED(Found.As(Property)))
                Property->GetBoolean(Value);
            return S_OK;
        }

        /* IMap<String, Object> and IIterable, kept by a PropertySet */
        STDMETHODIMP
        Lookup(
            _In_opt_ HSTRING Key,
            _Out_ IInspectable **Value) override
        {
            return m_Map->Lookup(Key, Value);
        }

        STDMETHODIMP
        get_Size(
            _Out_ UINT32 *Size) override
        {
            return m_Map->get_Size(Size);
        }

        STDMETHODIMP
        HasKey(
            _In_opt_ HSTRING Key,
            _Out_ boolean *Found) override
        {
            return m_Map->HasKey(Key, Found);
        }

        STDMETHODIMP
        GetView(
            _Out_ DtValueMapView **View) override
        {
            return m_Map->GetView(View);
        }

        STDMETHODIMP
        Insert(
            _In_opt_ HSTRING Key,
            _In_opt_ IInspectable *Value,
            _Out_ boolean *Replaced) override
        {
            return m_Map->Insert(Key, Value, Replaced);
        }

        STDMETHODIMP
        Remove(
            _In_opt_ HSTRING Key) override
        {
            return m_Map->Remove(Key);
        }

        STDMETHODIMP
        Clear() override
        {
            return m_Map->Clear();
        }

        STDMETHODIMP
        First(
            _Out_ DtValueIterator **Iterator) override
        {
            return m_Iterable->First(Iterator);
        }

    private:
        rt::ComPtr<DtValueMap> m_Map;
        rt::ComPtr<DtValueIterable> m_Iterable;
    };

    /* A read-only face of a package's property set */
    class DtPropertySetView final
        : public rt::Object<DtPropertySetView,
                            wadt::IDataPackagePropertySetView,
                            wadt::IDataPackagePropertySetView2,
                            wadt::IDataPackagePropertySetView3,
                            wadt::IDataPackagePropertySetView4,
                            wadt::IDataPackagePropertySetView5,
                            DtValueMapView,
                            DtValueIterable>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.DataTransfer.DataPackagePropertySetView"; }

        explicit DtPropertySetView(
            _In_ DtPropertySet *Set) : m_Set(Set)
        {
        }

        STDMETHODIMP get_Title(_Out_ HSTRING *Value) override { return m_Set->get_Title(Value); }
        STDMETHODIMP get_Description(_Out_ HSTRING *Value) override { return m_Set->get_Description(Value); }

        STDMETHODIMP
        get_Thumbnail(
            _Out_ wss::IRandomAccessStreamReference **Value) override
        {
            return m_Set->get_Thumbnail(Value);
        }

        STDMETHODIMP
        get_FileTypes(
            _Out_ wfc::IVectorView<HSTRING> **Value) override
        {
            rt::ComPtr<wfc::IVector<HSTRING>> Types;
            HRESULT Status;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            Status = m_Set->get_FileTypes(Types.Put());
            if (SUCCEEDED(Status))
                Status = Types->GetView(Value);
            return Status;
        }

        STDMETHODIMP get_ApplicationName(_Out_ HSTRING *Value) override { return m_Set->get_ApplicationName(Value); }

        STDMETHODIMP
        get_ApplicationListingUri(
            _Out_ wf::IUriRuntimeClass **Value) override
        {
            return m_Set->get_ApplicationListingUri(Value);
        }

        STDMETHODIMP get_PackageFamilyName(_Out_ HSTRING *Value) override { return m_Set->get_PackageFamilyName(Value); }

        STDMETHODIMP
        get_ContentSourceWebLink(
            _Out_ wf::IUriRuntimeClass **Value) override
        {
            return m_Set->get_ContentSourceWebLink(Value);
        }

        STDMETHODIMP
        get_ContentSourceApplicationLink(
            _Out_ wf::IUriRuntimeClass **Value) override
        {
            return m_Set->get_ContentSourceApplicationLink(Value);
        }

        STDMETHODIMP
        get_Square30x30Logo(
            _Out_ wss::IRandomAccessStreamReference **Value) override
        {
            return m_Set->get_Square30x30Logo(Value);
        }

        STDMETHODIMP get_LogoBackgroundColor(_Out_ UINT32 *Value) override { return m_Set->get_LogoBackgroundColor(Value); }
        STDMETHODIMP get_EnterpriseId(_Out_ HSTRING *Value) override { return m_Set->get_EnterpriseId(Value); }
        STDMETHODIMP get_ContentSourceUserActivityJson(_Out_ HSTRING *Value) override { return m_Set->get_ContentSourceUserActivityJson(Value); }
        STDMETHODIMP get_IsFromRoamingClipboard(_Out_ boolean *Value) override { return m_Set->GetRoaming(Value); }

        STDMETHODIMP
        Lookup(
            _In_opt_ HSTRING Key,
            _Out_ IInspectable **Value) override
        {
            return m_Set->Lookup(Key, Value);
        }

        STDMETHODIMP
        get_Size(
            _Out_ UINT32 *Size) override
        {
            return m_Set->get_Size(Size);
        }

        STDMETHODIMP
        HasKey(
            _In_opt_ HSTRING Key,
            _Out_ boolean *Found) override
        {
            return m_Set->HasKey(Key, Found);
        }

        STDMETHODIMP
        Split(
            _Out_ DtValueMapView **First,
            _Out_ DtValueMapView **Second) override
        {
            if (!First || !Second)
                return E_POINTER;
            *First = nullptr;
            *Second = nullptr;
            return S_OK;
        }

        STDMETHODIMP
        First(
            _Out_ DtValueIterator **Iterator) override
        {
            return m_Set->First(Iterator);
        }

    private:
        rt::ComPtr<DtPropertySet> m_Set;
    };
}

HRESULT
DtCreatePropertySet(
    _COM_Outptr_ wadt::IDataPackagePropertySet **Set)
{
    rt::ComPtr<DtPropertySet> Made = rt::Make<DtPropertySet>();
    HRESULT Status;

    *Set = nullptr;
    if (!Made)
        return E_OUTOFMEMORY;
    Status = Made->Initialize();
    if (FAILED(Status))
        return Status;
    *Set = Made.Detach();
    return S_OK;
}

HRESULT
DtCreatePropertySetView(
    _In_ wadt::IDataPackagePropertySet *Set,
    _COM_Outptr_ wadt::IDataPackagePropertySetView **View)
{
    return rt::MakeAs<wadt::IDataPackagePropertySetView>(new (std::nothrow) DtPropertySetView(static_cast<DtPropertySet *>(Set)), View);
}
